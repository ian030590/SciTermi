#include "dashboard.h"
#include <fstream>
namespace sci {
void Fonts::load(const Assets &assets, float scale) {
    auto &io = ImGui::GetIO();
    static const ImWchar ranges[] = {0x20,   0x24f,  0x370,  0x52f,  0x2000, 0x206f,
                                     0x2190, 0x21ff, 0x2500, 0x259f, 0,      0};
    ImFontConfig cfg;
    cfg.OversampleH = 1;
    cfg.OversampleV = 1;
    auto add = [&](const char *file, int sz) {
        auto path = assets.root / "fonts" / file;
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        auto length = in.tellg();
        if (length < 16 || length > 16000000)
            throw std::runtime_error("Invalid font " + pathText(path));
        auto data = ImGui::MemAlloc(size_t(length));
        in.seekg(0);
        if (!in.read(static_cast<char *>(data), length)) {
            ImGui::MemFree(data);
            throw std::runtime_error("Cannot read " + pathText(path));
        }
        auto f = io.Fonts->AddFontFromMemoryTTF(data, int(length), sz * scale, &cfg, ranges);
        if (!f)
            throw std::runtime_error("Cannot load " + pathText(path));
        return f;
    };
    ui = add("rajdhani_medium.ttf", 18);
    light = add("rajdhani_light.ttf", 32);
    mono = add("fira_mono.ttf", 18);
    code = add("fira_code.ttf", 18);
    if (!io.Fonts->Build())
        throw std::runtime_error("Font atlas build failed");
    io.FontGlobalScale = 1 / scale;
}
} // namespace sci
