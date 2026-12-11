#include "config.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#ifndef _WIN32
#include <unistd.h>
#endif
#include <sstream>
#include <stdexcept>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace sci {
std::string pathText(const fs::path &p) {
    auto u = p.u8string();
    return {u.begin(), u.end()};
}
fs::path Settings::path() {
#ifndef _WIN32
    auto env = [](const char *key) {
        auto p = std::getenv(key);
        return p && *p ? utfPath(p) : fs::path{};
    };
#endif
#ifdef _WIN32
    if (auto dir = _wgetenv(L"APPDATA"); dir && *dir)
        return fs::path(dir) / "SciTermi/settings.json";
#elif defined(__APPLE__)
    auto dir = env("HOME");
    if (!dir.empty())
        return dir / "Library/Application Support/SciTermi/settings.json";
#else
    auto dir = env("XDG_CONFIG_HOME");
    if (!dir.empty())
        return dir / "scitermi/settings.json";
    dir = env("HOME");
    if (!dir.empty())
        return dir / ".config/scitermi/settings.json";
#endif
    throw std::runtime_error("Cannot locate user configuration directory");
}
void Settings::validate() {
    if (stdoutSound != "always" && stdoutSound != "off" && stdoutSound != "smart")
        stdoutSound = "smart";
    fps = std::clamp(fps, 1, 240);
    idleFps = std::clamp(idleFps, 1, fps);
    statsInterval = std::clamp(statsInterval, .25f, 60.f);
    termFontSize = std::clamp(termFontSize, 8.f, 48.f);
    audioVolume = std::clamp(audioVolume, 0.f, 1.f);
    scrollback = std::clamp(scrollback, 0, 100000);
}
Settings Settings::load(const fs::path &p) {
    Settings s;
    if (!fs::exists(p)) {
        s.save(p);
        return s;
    }
    std::ifstream file(p);
    s = Json::parse(file).get<Settings>();
    s.validate();
    return s;
}
void Settings::save(const fs::path &p) const {
    fs::create_directories(p.parent_path());
    auto tmp = p;
#ifdef _WIN32
    auto pid = GetCurrentProcessId();
#else
    auto pid = getpid();
#endif
    tmp += "." + std::to_string(pid) + ".tmp";
    struct TempFile {
        fs::path path;
        ~TempFile() {
            std::error_code ec;
            fs::remove(path, ec);
        }
    } cleanup{tmp};
    {
        std::ofstream out(tmp);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << Json(*this).dump(2) << '\n';
        out.close();
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::system_error(GetLastError(), std::system_category(), "save settings");
#else
    fs::rename(tmp, p);
#endif
}
fs::path Assets::locate() {
    fs::path exe;
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (!_NSGetExecutablePath(buf.data(), &size))
        exe = fs::canonical(buf.c_str());
#elif defined(_WIN32)
    std::wstring buf(32768, L'\0');
    auto n = GetModuleFileNameW(nullptr, buf.data(), DWORD(buf.size()));
    if (n && n < buf.size())
        exe = buf.substr(0, n);
#else
    exe = fs::read_symlink("/proc/self/exe");
#endif
    auto dir = exe.parent_path();
    for (auto &p : {dir / "../Resources", dir / "assets", dir / "../share/scitermi", dir})
        if (fs::is_regular_file(p / "themes/tron.json"))
            return fs::canonical(p);
    throw std::runtime_error("Cannot locate SciTermi assets beside " + pathText(exe));
}
const std::string &Key::get(std::string_view name) const {
    static const std::string empty;
    auto it = fields.find(name);
    return it == fields.end() ? empty : it->second;
}
static int hex(const Json &j, const char *key, int fallback) {
    auto it = j.find(key);
    if (it == j.end())
        return fallback;
    auto text = it->get<std::string>();
    if (text.size() != 7 || text[0] != '#')
        throw std::runtime_error("Invalid theme colour " + text);
    return std::stoi(text.substr(1), nullptr, 16);
}
Assets::Assets(fs::path dir) : root(std::move(dir)) {
    for (auto &e : fs::directory_iterator(root / "themes"))
        if (e.path().extension() == ".json") {
            auto j = Json::parse(std::ifstream(e.path()));
            auto &c = j.at("colors");
            auto &t = j.at("terminal");
            auto &g = j.at("globe");
            Theme v{};
            v.accent = (c.at("r").get<int>() << 16) | (c.at("g").get<int>() << 8) | c.at("b").get<int>();
            v.black = hex(c, "black", 0);
            v.panel = hex(c, "light_black", 0);
            v.grey = hex(c, "grey", 0x303030);
            v.fg = hex(t, "foreground", v.accent);
            v.bg = hex(t, "background", v.panel);
            v.cursor = hex(t, "cursor", v.fg);
            v.cursorStyle = t.value("cursorStyle", "block");
            v.globe = hex(g, "marker", v.accent);
            v.globeBase = hex(g, "base", v.black);
            auto name = e.path().stem().string();
            if (name.ends_with("-notype"))
                v.layout = Layout::NoKeyboard;
            else if (name.ends_with("-fulltype"))
                v.layout = Layout::KeyboardOnly;
            else if (name.ends_with("-typeleft"))
                v.layout = Layout::KeyboardLeft;
            else if (name.ends_with("-disrupted"))
                v.layout = Layout::AdjacentMonitors;
            else if (name.ends_with("-focus"))
                v.layout = Layout::Focus;
            v.codeFont = t.value("fontFamily", "Fira Mono") == "Fira Code";
            auto selection = t.value("selection", "");
            v.selection = v.accent;
            if (selection.starts_with("#")) {
                v.selection = hex(t, "selection", v.accent);
                v.selectionAlpha = 140;
            } else {
                int red, green, blue;
                float alpha;
                if (std::sscanf(selection.c_str(), "rgba(%d,%d,%d,%f)", &red, &green, &blue, &alpha) == 4) {
                    v.selection = (red << 16) | (green << 8) | blue;
                    v.selectionAlpha = int(255 * std::clamp(alpha, 0.f, 1.f));
                }
            }
            v.palette = {0x181818, 0xd75f5f, 0x87af5f, 0xd7af5f, 0x5f87d7, 0xaf87af, 0x5fafaf, 0xd0d0d0,
                         0x707070, 0xff8787, 0xafff87, 0xffdf87, 0x87afff, 0xdfafff, 0x87dfdf, 0xffffff};
            bool filter = t.contains("colorFilter");
            for (auto &value : v.palette) {
                float r = (value >> 16) & 255, g = (value >> 8) & 255, b = value & 255;
                float luminance = .30f * r + .59f * g + .11f * b;
                float mix = filter ? .7f : .3f;
                auto channel = [&](float channel, int shift) {
                    float base = filter ? std::clamp(luminance + (luminance - channel) * 1.5f, 0.f, 255.f)
                                        : luminance;
                    return int(std::round(base * (1 - mix) + ((v.accent >> shift) & 255) * mix));
                };
                value = channel(r, 16) << 16 | channel(g, 8) << 8 | channel(b, 0);
            }
            const char *names[] = {"black", "red", "green", "yellow", "blue", "magenta", "cyan", "white"};
            for (int i = 0; i < 8; ++i) {
                v.palette[i] = hex(c, names[i], v.palette[i]);
                std::string n = names[i];
                n[0] = char(std::toupper(n[0]));
                v.palette[i + 8] =
                    hex(c, ("bright" + n).c_str(), hex(c, ("light" + n).c_str(), v.palette[i + 8]));
            }
            themes.emplace(e.path().stem().string(), v);
        }
    for (auto &e : fs::directory_iterator(root / "kb_layouts"))
        if (e.path().extension() == ".json") {
            auto j = nlohmann::ordered_json::parse(std::ifstream(e.path()));
            Keyboard kb;
            for (auto &row : j) {
                auto &keys = kb.emplace_back();
                for (auto &item : row) {
                    Key k;
                    for (auto &[field, val] : item.items()) {
                        auto value = val.get<std::string>();
                        constexpr unsigned char seq[] = {0,  27, 28, 29, 30, 31, 17, 23, 18, 18, 25,
                                                         21, 16, 1,  19, 4,  6,  26, 24, 3,  22, 2};
                        for (size_t i = 1; i < std::size(seq); ++i) {
                            auto tag = "~~~CTRLSEQ" + std::to_string(i) + "~~~";
                            auto pos = value.find(tag);
                            if (pos != std::string::npos)
                                value.replace(pos, tag.size(), 1, char(seq[i]));
                        }
                        k.fields.emplace(field, std::move(value));
                    }
                    if (!k.fields.contains("cmd") || !k.fields.contains("name"))
                        throw std::runtime_error("Incomplete key in " + e.path().string());
                    keys.push_back(std::move(k));
                }
            }
            layouts.emplace(e.path().stem().string(), std::move(kb));
        }
    // Tile boundary polygons drove the old mesh. The point renderer needs only the centres.
    auto grid = Json::parse(std::ifstream(root / "misc/grid.json"),
                            [](int depth, Json::parse_event_t event, const Json &) {
                                return !(depth == 3 && event == Json::parse_event_t::array_start);
                            });
    constexpr double radians = 3.141592653589793 / 180;
    for (auto &tile : grid.at("tiles")) {
        double lat = tile.at("lat").get<double>() * radians, lon = tile.at("lon").get<double>() * radians;
        globe.push_back({float(cos(lat) * cos(lon)), float(sin(lat)), float(cos(lat) * sin(lon))});
    }
    std::ifstream in(root / "misc/boot_log.txt");
    std::string line;
    while (std::getline(in, line))
        boot.push_back(line);
    if (boot.empty() || globe.empty() || !layouts.contains("en-US") || !themes.contains("tron"))
        throw std::runtime_error("Incomplete SciTermi assets");
}
} // namespace sci
