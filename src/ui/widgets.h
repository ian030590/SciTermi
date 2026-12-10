#pragma once
#include "dashboard.h"
#include "terminal.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sci {
struct Rect {
    float x, y, w, h;
    ImVec2 start() const { return {x, y}; }
    ImVec2 end() const { return {x + w, y + h}; }
};
struct Canvas {
    ImDrawList *d = ImGui::GetWindowDrawList();
    const Theme &theme;
    Fonts &fonts;
    explicit Canvas(const Theme &t, Fonts &f) : theme(t), fonts(f) {}
    void text(float x, float y, float size, std::string_view label, int rgb, ImFont *font = nullptr) {
        if (!label.empty())
            d->AddText(font ? font : fonts.ui, size, {x, y}, colour(rgb), label.data(),
                       label.data() + label.size());
    }
    void frame(Rect r, std::string_view label) {
        d->AddRectFilled(r.start(), r.end(), colour(theme.panel));
        d->AddRect(r.start(), r.end(), colour(theme.accent, 85));
        for (float x : {r.x, r.x + r.w})
            for (float y : {r.y, r.y + r.h}) {
                d->AddLine({x, y}, {x + (x == r.x ? 8 : -8), y}, colour(theme.accent), 2);
                d->AddLine({x, y}, {x, y + (y == r.y ? 5 : -5)}, colour(theme.accent), 2);
            }
        text(r.x + 8, r.y + 4, 14, label, theme.accent);
        d->AddLine({r.x + 8, r.y + 21}, {r.x + r.w - 8, r.y + 21}, colour(theme.accent, 70));
    }
    bool hit(Rect r, std::string_view id) {
        ImGui::SetCursorScreenPos(r.start());
        ImGui::PushID(id.data(), id.data() + id.size());
        bool clicked = ImGui::InvisibleButton("##control", {std::max(1.f, r.w), std::max(1.f, r.h)},
                                              ImGuiButtonFlags_EnableNav);
        if (ImGui::IsItemHovered() || ImGui::IsItemFocused())
            d->AddRect(r.start(), r.end(), colour(theme.accent, 180));
        ImGui::PopID();
        return clicked;
    }
    void bar(Rect r, double fraction) {
        d->AddRectFilled(r.start(), r.end(), colour(theme.grey));
        d->AddRectFilled(r.start(), {r.x + r.w * float(std::clamp(fraction, 0., 1.)), r.y + r.h},
                         colour(theme.accent));
    }
    template <size_t N>
    void graph(Rect r, const std::array<double, N> &values, size_t head, double max, int alpha) {
        std::array<ImVec2, N> line;
        size_t count = 0;
        auto draw = [&] {
            if (count == 1)
                d->AddCircleFilled(line[0], 1.4f, colour(theme.accent, alpha));
            else if (count > 1)
                d->AddPolyline(line.data(), int(count), colour(theme.accent, alpha), 0, 1.4f);
            count = 0;
        };
        for (size_t i = 0; i < N; ++i) {
            double value = values[(i + head) % N];
            if (value < 0)
                draw();
            else
                line[count++] = {r.x + r.w * i / (N - 1),
                                 r.y + r.h * (1 - float(std::clamp(value / max, 0., 1.)))};
        }
        draw();
    }
};
inline std::string amount(double n) {
    const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    int i = 0;
    while (n >= 1024 && i < 4) {
        n /= 1024;
        ++i;
    }
    char b[48];
    std::snprintf(b, sizeof(b), "%.1f %s", n, units[i]);
    return b;
}
inline std::string percent(double n) {
    if (n < 0)
        return "N/A";
    char value[32];
    std::snprintf(value, sizeof(value), "%.1f%%", n);
    return value;
}
} // namespace sci
