#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sci {
struct Launch {
    std::string shell;
    std::vector<std::string> args;
    std::filesystem::path cwd;
    int cols = 80, rows = 24;
};
using Output = std::function<void(std::string_view)>;
class Pty {
  public:
    virtual ~Pty() = default;
    virtual void write(std::string_view) = 0;
    virtual void resize(int, int) = 0;
    virtual int pid() const = 0;
    std::string shell;
    static std::unique_ptr<Pty> open(const Launch &, Output, std::function<void()> finished);
#ifdef _WIN32
    static const char *conptyProvider();
#endif
};
} // namespace sci
