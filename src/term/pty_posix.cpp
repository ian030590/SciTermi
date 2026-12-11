#include "pty.h"
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#ifdef __APPLE__
#include <util.h>
#include <crt_externs.h>
#else
#include <pty.h>
extern char **environ;
#endif

namespace sci {
namespace {
class UnixPty final : public Pty {
    int master = -1, notify[2]{-1, -1};
    pid_t child = -1;
    std::thread reader;
    std::atomic_bool stopping = false;
    std::mutex lock;
    std::string input;

  public:
    UnixPty(const Launch &l, Output output, std::function<void()> done) {
        const char *preferred = std::getenv("SHELL");
        shell = l.shell.empty() ? (preferred && *preferred ? preferred : "/bin/bash") : l.shell;
        if (shell.find('/') == std::string::npos) {
            std::string paths = getenv("PATH") ? getenv("PATH") : "/bin:/usr/bin";
            size_t start = 0;
            while (start <= paths.size()) {
                size_t end = paths.find(':', start);
                auto candidate = std::filesystem::path(paths.substr(start, end - start)) / shell;
                if (!access(candidate.c_str(), X_OK)) {
                    shell = candidate.string();
                    break;
                }
                if (end == std::string::npos)
                    break;
                start = end + 1;
            }
        }
        std::vector<char *> argv{shell.data()};
        for (auto &a : l.args)
            argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        std::vector<char *> env;
#ifdef __APPLE__
        auto base = *_NSGetEnviron();
#else
        auto base = environ;
#endif
        for (auto p = base; *p; ++p)
            if (strncmp(*p, "TERM=", 5) && strncmp(*p, "COLORTERM=", 10))
                env.push_back(*p);
        env.push_back(const_cast<char *>("TERM=xterm-256color"));
        env.push_back(const_cast<char *>("COLORTERM=truecolor"));
        env.push_back(nullptr);
        winsize size{};
        size.ws_col = l.cols;
        size.ws_row = l.rows;
        if (pipe(notify) < 0)
            throw std::runtime_error(strerror(errno));
        for (int f : notify) {
            fcntl(f, F_SETFD, FD_CLOEXEC);
            fcntl(f, F_SETFL, O_NONBLOCK);
        }
        child = forkpty(&master, nullptr, nullptr, &size);
        if (child == 0) {
            auto fail = [](const char *message) {
                ::write(STDERR_FILENO, message, strlen(message));
                _exit(127);
            };
            if (!l.cwd.empty() && chdir(l.cwd.c_str()) != 0)
                fail("SciTermi: cannot enter starting directory\r\n");
            execve(shell.c_str(), argv.data(), env.data());
            if (errno == EACCES || errno == EPERM)
                fail("SciTermi: permission denied starting program\r\n");
            if (errno == ENOENT)
                fail("SciTermi: program not found\r\n");
            fail("SciTermi: execve failed\r\n");
        }
        if (child < 0) {
            int err = errno;
            close(notify[0]);
            close(notify[1]);
            throw std::runtime_error(std::string("forkpty: ") + strerror(err));
        }
        fcntl(master, F_SETFD, FD_CLOEXEC);
        fcntl(master, F_SETFL, O_NONBLOCK);
        reader = std::thread([this, out = std::move(output), done = std::move(done)] {
            char buffer[16384];
            std::string pending;
            size_t pos = 0;
            while (!stopping) {
                if (pos == pending.size()) {
                    pending.clear();
                    pos = 0;
                    std::lock_guard guard(lock);
                    pending.swap(input);
                }
                pollfd fd[] = {{master, short(POLLIN | (pending.empty() ? 0 : POLLOUT)), 0},
                               {notify[0], POLLIN, 0}};
                if (poll(fd, 2, -1) < 0) {
                    if (errno == EINTR)
                        continue;
                    break;
                }
                if (fd[1].revents)
                    while (read(notify[0], buffer, sizeof(buffer)) > 0) {
                    }
                if (fd[0].revents & (POLLIN | POLLHUP | POLLERR)) {
                    size_t used = 0;
                    bool eof = false;
                    for (int reads = 0; reads < 32 && used < sizeof(buffer); ++reads) {
                        ssize_t n = read(master, buffer + used, sizeof(buffer) - used);
                        if (n > 0) {
                            used += size_t(n);
                        } else {
                            eof = n == 0 || (errno != EAGAIN && errno != EINTR);
                            break;
                        }
                    }
                    if (used)
                        out({buffer, used});
                    if (eof)
                        break;
                }
                if (fd[0].revents & POLLOUT) {
                    auto n = ::write(master, pending.data() + pos, pending.size() - pos);
                    if (n > 0)
                        pos += size_t(n);
                    else if (errno != EINTR && errno != EAGAIN)
                        break;
                }
            }
            done();
        });
    }
    ~UnixPty() override {
        stopping = true;
        ::write(notify[1], "x", 1);
        reader.join();
        close(master);
        close(notify[0]);
        close(notify[1]);
        if (waitpid(child, nullptr, WNOHANG) == 0) {
            kill(child, SIGHUP);
            for (int i = 0; i < 20; ++i) {
                if (waitpid(child, nullptr, WNOHANG) != 0)
                    return;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            kill(child, SIGKILL);
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
            }
        }
    }
    void write(std::string_view s) override {
        {
            std::lock_guard guard(lock);
            input.append(s);
        }
        ::write(notify[1], "x", 1);
    }
    int pid() const override { return child; }
    void resize(int w, int h) override {
        winsize size{};
        size.ws_col = w;
        size.ws_row = h;
        ioctl(master, TIOCSWINSZ, &size);
    }
};
} // namespace
std::unique_ptr<Pty> Pty::open(const Launch &l, Output out, std::function<void()> done) {
    return std::make_unique<UnixPty>(l, std::move(out), std::move(done));
}
} // namespace sci
