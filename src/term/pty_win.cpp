#include "pty.h"
#include "windows_args.h"
#include <windows.h>
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <system_error>
#include <utility>

namespace sci {
namespace {
constexpr DWORD outputBufferSize = 64 * 1024;
struct Handle {
    HANDLE h = nullptr;
    ~Handle() { reset(); }
    void reset() {
        if (h) {
            CloseHandle(h);
            h = nullptr;
        }
    }
};
void check(BOOL ok, const char *operation) {
    if (!ok)
        throw std::system_error(GetLastError(), std::system_category(), operation);
}
std::wstring wide(const std::string &text) { return std::filesystem::u8path(text).wstring(); }
struct ConptyApi {
    decltype(&CreatePseudoConsole) create = &CreatePseudoConsole;
    decltype(&ResizePseudoConsole) resize = &ResizePseudoConsole;
    decltype(&ClosePseudoConsole) close = &ClosePseudoConsole;
    HMODULE module = nullptr;

    ConptyApi() {
        std::wstring exe(32768, L'\0');
        auto n = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
        check(n && n < exe.size(), "locate SciTermi executable");
        exe.resize(n);
        auto dir = std::filesystem::path(exe).parent_path();
        auto dll = dir / L"conpty.dll";
        if (!std::filesystem::exists(dll))
            return;
        if (!std::filesystem::is_regular_file(dir / L"OpenConsole.exe"))
            throw std::runtime_error("Missing OpenConsole.exe beside conpty.dll");
        auto lib = LoadLibraryW(dll.c_str());
        check(lib != nullptr, "load app-local conpty.dll");
        auto resolve = [lib](const char *prefixed, const char *plain) {
            auto proc = GetProcAddress(lib, prefixed);
            return proc ? proc : GetProcAddress(lib, plain);
        };
        create = reinterpret_cast<decltype(create)>(resolve("ConptyCreatePseudoConsole", "CreatePseudoConsole"));
        resize = reinterpret_cast<decltype(resize)>(resolve("ConptyResizePseudoConsole", "ResizePseudoConsole"));
        close = reinterpret_cast<decltype(close)>(resolve("ConptyClosePseudoConsole", "ClosePseudoConsole"));
        if (!create || !resize || !close) {
            FreeLibrary(lib);
            throw std::runtime_error("Missing pseudoconsole exports in app-local conpty.dll");
        }
        module = lib;
    }
    ~ConptyApi() {
        if (module)
            FreeLibrary(module);
    }
};
const ConptyApi &conpty() {
    static const ConptyApi api;
    return api;
}
struct Console {
    HPCON value = nullptr;
    ~Console() { reset(); }
    void reset() {
        if (value)
            conpty().close(std::exchange(value, nullptr));
    }
};
class WindowsPty final : public Pty {
    Console console;
    Handle input, output, process, shutdown;
    std::mutex consoleLock;
    DWORD id = 0;
    std::thread reader, writer, watcher;
    std::condition_variable wake;
    std::mutex lock;
    bool stop = false;
    std::string queue;

  public:
    WindowsPty(const Launch &l, Output out, std::function<void()> done) {
        shutdown.h = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        check(shutdown.h != nullptr, "shutdown event");
        Handle readInput, writeOutput;
        check(CreatePipe(&readInput.h, &input.h, nullptr, 0), "input pipe");
        check(CreatePipe(&output.h, &writeOutput.h, nullptr, outputBufferSize), "output pipe");
        COORD size{SHORT(l.cols), SHORT(l.rows)};
        auto hr = conpty().create(size, readInput.h, writeOutput.h, 0, &console.value);
        if (FAILED(hr))
            throw std::system_error(hr, std::system_category(), "CreatePseudoConsole");
        readInput.reset();
        writeOutput.reset();
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<unsigned char> storage(bytes);
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        // Redirected parent streams can bypass ConPTY unless the child standard handles are explicitly null.
        si.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = nullptr;
        si.StartupInfo.hStdOutput = nullptr;
        si.StartupInfo.hStdError = nullptr;
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        check(InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytes), "process attributes");
        struct AttrGuard {
            LPPROC_THREAD_ATTRIBUTE_LIST ptr;
            ~AttrGuard() { DeleteProcThreadAttributeList(ptr); }
        } guard{si.lpAttributeList};
        check(UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                        console.value, sizeof(HPCON), nullptr, nullptr),
              "attach console");
        PROCESS_INFORMATION pi{};
        auto start = [&](const std::wstring &shell) {
            auto cmd = quoteWindowsArg(shell);
            for (auto &a : l.args)
                cmd += L" " + quoteWindowsArg(wide(a));
            return CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                  EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                  l.cwd.empty() ? nullptr : l.cwd.c_str(), &si.StartupInfo, &pi);
        };
        wchar_t directory[MAX_PATH]{};
        if (l.shell.empty())
            check(GetSystemDirectoryW(directory, MAX_PATH) > 0, "system directory");
        auto systemTool = [&](const wchar_t *file) {
            auto path = (std::filesystem::path(directory) / file).u8string();
            return std::string(path.begin(), path.end());
        };
        shell = l.shell.empty() ? systemTool(L"WindowsPowerShell/v1.0/powershell.exe") : l.shell;
        if (!start(wide(shell))) {
            if (!l.shell.empty())
                check(FALSE, "start shell");
            shell = systemTool(L"cmd.exe");
            check(start(wide(shell)), "start fallback shell");
        }
        process.h = pi.hProcess;
        id = pi.dwProcessId;
        CloseHandle(pi.hThread);
        reader = std::thread([this, out = std::move(out), done = std::move(done)] {
            char data[outputBufferSize];
            for (;;) {
                DWORD used = 0, count = 0, available = 0;
                do {
                    if (!ReadFile(output.h, data + used, outputBufferSize - used, &count, nullptr) || !count)
                        break;
                    used += count;
                } while (used < outputBufferSize &&
                         PeekNamedPipe(output.h, nullptr, 0, nullptr, &available, nullptr) && available);
                if (!used)
                    break;
                out({data, used});
            }
            done();
        });
        writer = std::thread([this] {
            std::string data;
            for (;;) {
                {
                    std::unique_lock guard(lock);
                    wake.wait(guard, [&] { return stop || !queue.empty(); });
                    if (stop)
                        break;
                    data.clear();
                    data.swap(queue);
                }
                for (size_t offset = 0; offset < data.size();) {
                    DWORD n = 0;
                    if (!WriteFile(input.h, data.data() + offset,
                                   DWORD(std::min<size_t>(65536, data.size() - offset)), &n, nullptr) ||
                        !n)
                        return;
                    offset += n;
                }
            }
        });
        watcher = std::thread([this] {
            HANDLE events[] = {process.h, shutdown.h};
            WaitForMultipleObjects(2, events, FALSE, INFINITE);
            // Closing ConPTY can block until its output pipe is drained.
            Console closing;
            {
                std::lock_guard guard(consoleLock);
                closing.value = std::exchange(console.value, nullptr);
            }
        });
    }
    ~WindowsPty() override {
        {
            std::lock_guard guard(lock);
            stop = true;
        }
        wake.notify_one();
        SetEvent(shutdown.h);
        watcher.join();
        CancelSynchronousIo(writer.native_handle());
        writer.join();
        input.reset();
        reader.join();
    }
    void resize(int w, int h) override {
        std::lock_guard guard(consoleLock);
        if (console.value)
            conpty().resize(console.value, {SHORT(w), SHORT(h)});
    }
    void write(std::string_view s) override {
        {
            std::lock_guard guard(lock);
            queue.append(s);
        }
        wake.notify_one();
    }
    int pid() const override { return static_cast<int>(id); }
};
} // namespace
const char *Pty::conptyProvider() {
    return conpty().module ? "bundled conpty.dll / OpenConsole.exe" : "system kernel32.dll";
}
std::unique_ptr<Pty> Pty::open(const Launch &l, Output out, std::function<void()> done) {
    return std::make_unique<WindowsPty>(l, std::move(out), std::move(done));
}
} // namespace sci
