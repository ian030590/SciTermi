#include "app/handoff_win.h"
#include "term/pty.h"
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;
void require(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
};
struct Child {
    PROCESS_INFORMATION pi{};
    ~Child() {
        if (pi.hProcess) {
            TerminateProcess(pi.hProcess, 0);
            WaitForSingleObject(pi.hProcess, 5000);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
    }
};
void readPipe(HANDLE pipe, void *buffer, DWORD size) {
    auto deadline = std::chrono::steady_clock::now() + 3s;
    DWORD available = 0;
    while (true) {
        require(PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr), "handoff pipe closed");
        if (available >= size)
            break;
        require(std::chrono::steady_clock::now() < deadline, "timed out reading handoff pipe");
        std::this_thread::sleep_for(5ms);
    }
    DWORD read = 0;
    require(ReadFile(pipe, buffer, size, &read, nullptr) && read == size, "short handoff pipe read");
}
} // namespace

void testWindowsHandoff() {
    using namespace sci;
    if (std::string_view(Pty::conptyProvider()) == "system kernel32.dll") {
        std::cout << "Skipping handoff test: no bundled conpty.dll beside test binary\n";
        return;
    }
    Handle signalRead, signalWrite, reference, in, out;
    require(CreatePipe(&signalRead.value, &signalWrite.value, nullptr, 0), "create signal pipe");
    reference.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    require(reference.value != nullptr, "create console reference");
    wchar_t system[MAX_PATH];
    require(GetSystemDirectoryW(system, MAX_PATH) != 0, "find cmd.exe");
    auto cmd = std::filesystem::path(system) / L"cmd.exe";
    wchar_t args[] = L"cmd.exe /d /c exit";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    Child host;
    require(CreateProcessW(cmd.c_str(), args, nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
                           nullptr, nullptr, &si, &host.pi), "create dummy console process");
    std::unique_ptr<HandoffConnection> connection;
    auto hr = prepareHandoff(&in.value, &out.value, signalWrite.value, reference.value, host.pi.hProcess,
                             host.pi.hProcess, L"\u6e2c\u8a66", connection);
    require(SUCCEEDED(hr) && connection && connection->title == "\xe6\xb8\xac\xe8\xa9\xa6", "prepare handoff");
    CloseHandle(signalWrite.value);
    signalWrite.value = nullptr;
    std::mutex mutex;
    std::condition_variable changed;
    std::string received;
    bool finished = false;
    auto pty = Pty::adopt(std::move(*connection), [&](std::string_view bytes) {
        std::lock_guard guard(mutex);
        received.append(bytes);
        changed.notify_one();
    }, [&] {
        std::lock_guard guard(mutex);
        finished = true;
        changed.notify_one();
    });
    require(pty->pid() == int(host.pi.dwProcessId) && !_stricmp(pty->shell.c_str(), "cmd.exe"), "client identity");
    DWORD written = 0;
    require(WriteFile(out.value, "hello", 5, &written, nullptr) && written == 5, "write handoff output");
    {
        std::unique_lock lock(mutex);
        require(changed.wait_for(lock, 3s, [&] { return received == "hello"; }), "missing handoff output");
    }
    pty->write("x");
    char key;
    readPipe(in.value, &key, sizeof(key));
    require(key == 'x', "incorrect handoff input");
    pty->resize(80, 24);
    pty->resize(100, 30);
    bool shown = false, resized = false;
    for (int i = 0; i < 3; ++i) {
        unsigned short opcode;
        readPipe(signalRead.value, &opcode, sizeof(opcode));
        if (opcode == 8) {
            unsigned short size[2];
            readPipe(signalRead.value, size, sizeof(size));
            resized |= size[0] == 100 && size[1] == 30;
        } else {
            require(opcode == 1, "unexpected ConPTY signal");
            unsigned short visible;
            readPipe(signalRead.value, &visible, sizeof(visible));
            shown |= visible == 1;
        }
    }
    require(shown && resized, "missing show or resize signal");
    require(SetEvent(reference.value), "handoff closed the caller's reference");
    CloseHandle(out.value);
    out.value = nullptr;
    std::unique_lock lock(mutex);
    require(changed.wait_for(lock, 3s, [&] { return finished; }), "handoff output EOF did not end the session");
}
