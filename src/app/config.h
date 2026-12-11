#pragma once
#include <array>
#include <filesystem>
#include <map>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace sci {
namespace fs = std::filesystem;
using Json = nlohmann::json;
struct Settings {
    std::string shell, cwd, theme = "tron", keyboard = "en-US", stdoutSound = "smart";
    std::vector<std::string> shellArgs;
    bool audio = true, fullscreen = true, hideKeyboard = false, nointro = false, scanlines = false,
         glow = true;
    float audioVolume = .35f, statsInterval = 1, termFontSize = 15;
    int fps = 60, idleFps = 10, scrollback = 5000;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(Settings, shell, shellArgs, cwd, theme, keyboard, audio,
                                                audioVolume, stdoutSound, fps, idleFps, statsInterval, scrollback,
                                                fullscreen, hideKeyboard, nointro, termFontSize, scanlines,
                                                glow)
    void validate();
    static fs::path path();
    static Settings load(const fs::path &file = path());
    void save(const fs::path &file = path()) const;
};
enum class Layout { Standard, NoKeyboard, KeyboardOnly, KeyboardLeft, AdjacentMonitors, Focus };
struct Theme {
    int accent, black, panel, grey, fg, bg, cursor, globe, globeBase;
    std::array<int, 16> palette;
    std::string cursorStyle;
    Layout layout = Layout::Standard;
    int selection = 0, selectionAlpha = 80;
    bool codeFont = false;
};
struct Key {
    std::map<std::string, std::string, std::less<>> fields;
    const std::string &get(std::string_view field) const;
};
using Keyboard = std::vector<std::vector<Key>>;
struct Point {
    float x, y, z;
};
struct Assets {
    fs::path root;
    std::map<std::string, Theme> themes;
    std::map<std::string, Keyboard> layouts;
    std::vector<Point> globe;
    std::vector<std::string> boot;
    explicit Assets(fs::path dir);
    static fs::path locate();
};
inline fs::path utfPath(std::string_view s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}
std::string pathText(const fs::path &);
} // namespace sci
