#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sci {
struct SystemFont {
    std::filesystem::path path;
    std::shared_ptr<void> data;
    int size = 0, index = 0;
    std::string faceName;
};
SystemFont mapFont(const std::filesystem::path &);
std::string preferredFontLocale();
std::vector<SystemFont> findCjkFonts(std::string_view locale);
} // namespace sci
