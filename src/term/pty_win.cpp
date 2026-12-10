#include "pty.h"
#include <windows.h>
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <system_error>
#include <utility>

namespace sci {
namespace {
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
std::wstring quote(const std::wstring &arg) {
    std::wstring result = L"\"";
    int slash = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++slash;
            continue;
        }
        result.append(ch == L'"' ? slash * 2 + 1 : slash, L'\\');
        slash = 0;
        result += ch;
    }
    return result.append(slash * 2, L'\\') + L'"';
}
struct Console {
    HPCON value = nullptr;
    ~Console() { reset(); }
    void reset() {
        if (value)
            ClosePseudoConsole(std::exchange(value, nullptr));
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
        check(CreatePipe(&output.h, &writeOutput.h, nullptr, 0), "output pipe");
        COORD size{SHORT(l.cols), SHORT(l.rows)};
        auto hr = CreatePseudoConsole(size, readInput.h, writeOutput.h, 0, &console.value);
        if (FAILED(hr))
            throw std::system_error(hr, std::system_category(), "CreatePseudoConsole");
        readInput.reset();
        writeOutput.reset();
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<unsigned char> storage(bytes);
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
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
            auto cmd = quote(shell);
            for (auto &a : l.args)
                cmd += L" " + quote(wide(a));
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
            char data[16384];
            DWORD n;
            while (ReadFile(output.h, data, sizeof(data), &n, nullptr) && n)
                out({data, n});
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
            ResizePseudoConsole(console.value, {SHORT(w), SHORT(h)});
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
std::unique_ptr<Pty> Pty::open(const Launch &l, Output out, std::function<void()> done) {
    return std::make_unique<WindowsPty>(l, std::move(out), std::move(done));
}
} // namespace sci
