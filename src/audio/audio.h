#pragma once
#include <filesystem>
#include <memory>
#include <string_view>
namespace sci {
class Audio {
    struct Bank;
    std::unique_ptr<Bank> bank;
    bool enabled = false;

  public:
    Audio();
    ~Audio();
    void configure(const std::filesystem::path &, bool on, float volume);
    bool stopIfQuiet();
    void play(std::string_view name);
    static void verify(const std::filesystem::path &);
};
} // namespace sci
