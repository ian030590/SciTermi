#include "dashboard.h"
#include <cstdio>

namespace sci {
void Fonts::load(const Assets &assets, float scale) {
    auto atlas = ImGui::GetIO().Fonts;
    bool staticProbe = !(ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasTextures);
    if (staticProbe)
        atlas->TexDesiredFormat = ImTextureFormat_Alpha8;
    fontLocale = preferredFontLocale();
    fallback = findCjkFonts(fontLocale);
    auto add = [&](const char *name, float size) {
        auto &base = bundled.emplace_back(mapFont(assets.root / "fonts" / name));
        if (!base.data)
            throw std::runtime_error(std::string("Cannot load font ") + name);
        ImFontConfig cfg;
        cfg.OversampleH = cfg.OversampleV = 1;
        cfg.FontDataOwnedByAtlas = false;
        std::snprintf(cfg.Name, sizeof(cfg.Name), "%s", name);
        auto font = atlas->AddFontFromMemoryTTF(base.data.get(), base.size, size, &cfg);
        if (!font)
            throw std::runtime_error(std::string("Invalid font ") + name);
        cfg.MergeMode = true;
        for (const auto &face : fallback) {
            cfg.FontNo = face.index;
            std::snprintf(cfg.Name, sizeof(cfg.Name), "%s", pathText(face.path.filename()).c_str());
            if (!atlas->AddFontFromMemoryTTF(face.data.get(), face.size, size, &cfg))
                throw std::runtime_error("Cannot merge " + pathText(face.path));
        }
        for (ImWchar ch : {0xfffd, 0x25a1, 0x3f})
            if (font->IsGlyphInFont(ch)) {
                font->FallbackChar = ch;
                break;
            }
        return font;
    };
    ui = add("rajdhani_medium.ttf", 18);
    light = add("rajdhani_light.ttf", 32);
    mono = add("fira_mono.ttf", 18);
    code = add("fira_code.ttf", 18);
    ImGui::GetStyle().FontSizeBase = ui->LegacySize;
    setDensity(scale);
    // CPU-only probes sample a fixed alpha texture. The OpenGL backend handles its own updates.
    if (staticProbe)
        atlas->Build();
}

void Fonts::setDensity(float scale) {
    if (density == scale)
        return;
    density = scale;
    // Labels shrink to fit individual panels. Share one strike per face and display density;
    // each strike can still acquire new glyphs as text arrives.
    for (auto font : {ui, light, mono, code}) {
        font->Flags &= ~ImFontFlags_LockBakedSizes;
        font->CurrentRasterizerDensity = scale;
        font->GetFontBaked(font->LegacySize, scale);
        font->Flags |= ImFontFlags_LockBakedSizes;
    }
}
} // namespace sci
