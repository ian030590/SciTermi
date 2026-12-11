#include "pty.h"
#include "windows_args.h"
#include "app/handoff_win.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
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
    Handle() = default;
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    HANDLE release() { return std::exchange(h, nullptr); }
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
std::string utf8(std::wstring_view value) {
    if (value.empty())
        return {};
    auto size = WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
    check(size != 0, "measure UTF-8 text");
    std::string result(size, '\0');
    check(WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), result.data(), size,
                              nullptr, nullptr) != 0, "encode UTF-8 text");
    return result;
}
struct ConptyApi {
    decltype(&CreatePseudoConsole) create = &CreatePseudoConsole;
    decltype(&ResizePseudoConsole) resize = &ResizePseudoConsole;
    decltype(&ClosePseudoConsole) close = &ClosePseudoConsole;
    HRESULT (WINAPI *pack)(HANDLE, HANDLE, HANDLE, HPCON *) = nullptr;
    HRESULT (WINAPI *release)(HPCON) = nullptr;
    HRESULT (WINAPI *showHide)(HPCON, BOOL) = nullptr;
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
        pack = reinterpret_cast<decltype(pack)>(GetProcAddress(lib, "ConptyPackPseudoConsole"));
        release = reinterpret_cast<decltype(release)>(GetProcAddress(lib, "ConptyReleasePseudoConsole"));
        showHide = reinterpret_cast<decltype(showHide)>(GetProcAddress(lib, "ConptyShowHidePseudoConsole"));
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
    bool adopted = false, firstResize = false;
    std::atomic_bool stopReading = false;
    std::thread reader, writer, watcher;
    std::condition_variable wake;
    std::mutex lock;
    bool stop = false;
    std::string queue;

  public:
    explicit WindowsPty(const Launch &l) {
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
    }
    explicit WindowsPty(HandoffConnection &&c) : adopted(true), firstResize(true) {
        id = GetProcessId(c.client);
        std::wstring image(32768, L'\0');
        DWORD size = DWORD(image.size());
        shell = "console";
        if (QueryFullProcessImageNameW(c.client, 0, image.data(), &size)) {
            image.resize(size);
            shell = utf8(std::filesystem::path(image).filename().native());
        }
        console.value = std::exchange(c.console, nullptr);
        process.h = std::exchange(c.client, nullptr);
        input.h = std::exchange(c.input, nullptr);
        output.h = std::exchange(c.output, nullptr);
    }
    void start(Output out, std::function<void()> done) {
        reader = std::thread([this, out = std::move(out), done = std::move(done)] {
            char data[outputBufferSize];
            while (!stopReading) {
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
        // An adopted console can outlive its first client. Release lets the last client produce EOF.
        if (adopted)
            return;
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
        if (watcher.joinable()) {
            SetEvent(shutdown.h);
            watcher.join();
        } else {
            if (!reader.joinable())
                output.reset();
            console.reset();
        }
        auto cancel = [](std::thread &thread) {
            // A worker can enter ReadFile/WriteFile just after a cancellation attempt.
            while (WaitForSingleObject(thread.native_handle(), 10) == WAIT_TIMEOUT)
                CancelSynchronousIo(thread.native_handle());
        };
        if (writer.joinable()) {
            cancel(writer);
            writer.join();
        }
        input.reset();
        if (reader.joinable()) {
            if (adopted) {
                stopReading = true;
                cancel(reader);
            }
            reader.join();
        }
    }
    void resize(int w, int h) override {
        std::lock_guard guard(consoleLock);
        if (console.value) {
            conpty().resize(console.value, {SHORT(w), SHORT(h)});
            if (firstResize) {
                conpty().showHide(console.value, TRUE);
                conpty().release(console.value);
                firstResize = false;
            }
        }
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
HandoffConnection::~HandoffConnection() {
    if (console) conpty().close(console);
    if (input) CloseHandle(input);
    if (output) CloseHandle(output);
    if (client) CloseHandle(client);
}
HRESULT prepareHandoff(HANDLE *in, HANDLE *out, HANDLE signal, HANDLE reference, HANDLE server, HANDLE client,
                       std::wstring_view title, std::unique_ptr<HandoffConnection> &connection) noexcept try {
    if (!in || !out)
        return E_POINTER;
    *in = *out = nullptr;
    const auto &api = conpty();
    if (!api.pack || !api.release || !api.showHide)
        return E_NOTIMPL;
    auto pending = std::make_unique<HandoffConnection>();
    pending->title = utf8(title);
    auto duplicate = [](HANDLE from, HANDLE *to, DWORD access = 0) {
        return DuplicateHandle(GetCurrentProcess(), from, GetCurrentProcess(), to, access, FALSE,
                               access ? 0 : DUPLICATE_SAME_ACCESS);
    };
    Handle sig, ref, host, peerIn, peerOut;
    check(duplicate(signal, &sig.h), "duplicate signal pipe");
    check(duplicate(reference, &ref.h), "duplicate console reference");
    check(duplicate(server, &host.h), "duplicate console host");
    if (!duplicate(client, &pending->client,
                   PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_SET_INFORMATION | SYNCHRONIZE))
        check(duplicate(client, &pending->client), "duplicate console client");
    check(CreatePipe(&peerIn.h, &pending->input, nullptr, 0), "handoff input pipe");
    check(CreatePipe(&pending->output, &peerOut.h, nullptr, outputBufferSize), "handoff output pipe");
    auto hr = api.pack(host.h, ref.h, sig.h, &pending->console);
    if (FAILED(hr))
        return hr;
    // The packed HPCON owns these three duplicates. COM takes the peer pipe ends.
    host.release();
    ref.release();
    sig.release();
    *in = peerIn.release();
    *out = peerOut.release();
    connection = std::move(pending);
    return S_OK;
} catch (const std::system_error &e) {
    return HRESULT_FROM_WIN32(e.code().value());
} catch (const std::bad_alloc &) {
    return E_OUTOFMEMORY;
} catch (...) {
    return E_FAIL;
}
const char *Pty::conptyProvider() {
    return conpty().module ? "bundled conpty.dll / OpenConsole.exe" : "system kernel32.dll";
}
std::unique_ptr<Pty> Pty::open(const Launch &l, Output out, std::function<void()> done) {
    if (l.handoff)
        return adopt(std::move(*l.handoff), std::move(out), std::move(done));
    auto pty = std::make_unique<WindowsPty>(l);
    pty->start(std::move(out), std::move(done));
    return pty;
}
std::unique_ptr<Pty> Pty::adopt(HandoffConnection &&c, Output out, std::function<void()> done) {
    auto pty = std::make_unique<WindowsPty>(std::move(c));
    pty->start(std::move(out), std::move(done));
    return pty;
}
} // namespace sci
