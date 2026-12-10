#include "widgets.h"
#include <GLFW/glfw3.h>
#include <cctype>
namespace sci {
void Dashboard::drawKeyboard(ImVec2 pos, ImVec2 extent) {
    Canvas c(theme(), fonts);
    const auto &t = theme();
    Rect r{pos.x, pos.y, extent.x, extent.y};
    c.frame(r, "KEYBOARD");
    auto &layout = assets.layouts.at(settings.keyboard);
    auto &io = ImGui::GetIO();
    c.text(r.x + r.w - 90, r.y + 5, 13, settings.keyboard, t.accent);
    enum { Shift = 1, Ctrl = 2, Alt = 4, Fn = 8, Caps = 16 };
    bool shift = (virtualMods & Shift) || io.KeyShift, ctrl = (virtualMods & Ctrl) || io.KeyCtrl,
         alt = (virtualMods & Alt) || io.KeyAlt;
    float h = (r.h - 30) / layout.size();
    std::array<std::string_view, GLFW_KEY_GRAVE_ACCENT - GLFW_KEY_SPACE + 1> physical{};
    size_t pressed = 0;
    for (int code = GLFW_KEY_SPACE; code <= GLFW_KEY_GRAVE_ACCENT; ++code)
        if (glfwGetKey(window, code) == GLFW_PRESS) {
            if (auto name = glfwGetKeyName(code, 0))
                physical[pressed++] = name;
        }
    for (size_t row = 0; row < layout.size(); ++row) {
        auto &keys = layout[row];
        auto weight = [](const Key &k) {
            if (k.get("cmd") == "\b")
                return 2.f;
            if (k.get("cmd") == "\r")
                return 1.45f;
            return k.get("cmd") == " "                                                 ? 5.5f
                   : k.get("name").size() > 3 && !k.get("name").starts_with("ESCAPED") ? 1.45f
                                                                                       : 1.f;
        };
        float total = 0;
        for (auto &k : keys)
            total += weight(k);
        float unit = (r.w - 10) / total, x = r.x + 5;
        for (size_t i = 0; i < keys.size(); ++i) {
            const auto &k = keys[i];
            auto &base = k.get("cmd");
            int mod = base.starts_with("ESCAPED|-- SHIFT")  ? Shift
                      : base.starts_with("ESCAPED|-- CTRL") ? Ctrl
                      : base.starts_with("ESCAPED|-- ALT")  ? Alt
                      : base.starts_with("ESCAPED|-- FN")   ? Fn
                      : base.starts_with("ESCAPED|-- CAPS") ? Caps
                                                            : 0;
            bool upper = (virtualMods & Caps) && base.size() == 1 &&
                         std::isalpha(static_cast<unsigned char>(base.front()));
            const char *prefix = virtualMods & Fn ? "fn"
                                 : ctrl           ? "ctrl"
                                 : alt && shift   ? "altshift"
                                 : alt            ? "alt"
                                 : shift != upper ? "shift"
                                                  : "";
            auto keyValue = [&](std::string_view field) -> const std::string & {
                if (*prefix) {
                    auto &value = k.get(std::string(prefix) + "_" + std::string(field));
                    if (!value.empty())
                        return value;
                }
                return k.get(field);
            };
            auto label = std::string_view(keyValue("name"));
            if (base == "\b" && label == "BACK")
                label = "BACKSPACE";
            if (label.starts_with("ESCAPED|-- ICON: ARROW_"))
                label.remove_prefix(std::string_view("ESCAPED|-- ICON: ARROW_").size());
            if (label.empty())
                label = base == " " ? "SPACE" : "ENTER";
            bool held = (std::find(physical.begin(), physical.begin() + pressed, base) !=
                         physical.begin() + pressed) ||
                        (mod && (virtualMods & mod)) || (mod == Shift && io.KeyShift) ||
                        (mod == Ctrl && io.KeyCtrl) || (mod == Alt && io.KeyAlt);
            for (auto [cmd, key] : {std::pair{"\033", ImGuiKey_Escape},
                                    {"\r", ImGuiKey_Enter},
                                    {"\t", ImGuiKey_Tab},
                                    {"\b", ImGuiKey_Backspace},
                                    {" ", ImGuiKey_Space},
                                    {"\033OA", ImGuiKey_UpArrow},
                                    {"\033OB", ImGuiKey_DownArrow},
                                    {"\033OC", ImGuiKey_RightArrow},
                                    {"\033OD", ImGuiKey_LeftArrow}})
                if (cmd == base && ImGui::IsKeyDown(key))
                    held = true;
            float w = unit * weight(k);
            Rect key{x, r.y + 25 + row * h, w - 2, h - 2};
            c.d->AddRectFilled(key.start(), key.end(), colour(held ? t.accent : t.grey, held ? 230 : 120));
            c.d->AddRect(key.start(), key.end(), colour(t.accent, 85));
            constexpr float keyFontSize = 18.f;
            auto labelWidth = [&](std::string_view text) {
                return fonts.ui->CalcTextSizeA(keyFontSize, 1e5f, 0, text.data(), text.data() + text.size()).x;
            };
            float naturalWidth = labelWidth(label);
            if (label == "BACKSPACE" && naturalWidth > key.w - 4) {
                label = "BKSP";
                naturalWidth = labelWidth(label);
            }
            float fit = std::min(1.f, (key.w - 4) / std::max(1.f, naturalWidth));
            float size = keyFontSize * fit, textWidth = naturalWidth * fit;
            c.d->PushClipRect(key.start(), key.end(), true);
            c.text(x + std::max(2.f, (key.w - textWidth) / 2), key.y + (key.h - size) * .56f, size, label,
                   held ? t.black : t.fg);
            auto &legend = k.get("shift_name");
            if (!shift && base != "\b" && !legend.empty() && key.h > 28)
                c.text(x + 3, key.y + 1, 10, legend, t.accent);
            c.d->PopClipRect();
            ImGui::PushID(int(row * 100 + i));
            if (c.hit(key, "key")) {
                if (mod)
                    virtualMods ^= mod;
                else {
                    auto value = keyValue("cmd");
                    if (value.starts_with("ESCAPED|-- ")) {
                        static const std::map<std::string_view, char32_t> marks = {
                            {"ACUTE", 0x301},   {"BAR", 0x335},      {"BREVE", 0x306}, {"CARON", 0x30c},
                            {"CEDILLA", 0x327}, {"CIRCUM", 0x302},   {"GRAVE", 0x300}, {"IOTASUB", 0x345},
                            {"MACRON", 0x304},  {"OVERRING", 0x30a}, {"TILDE", 0x303}, {"TREMA", 0x308}};
                        auto it = marks.find(std::string_view(value).substr(11));
                        deadKey = it == marks.end() ? 0 : it->second;
                        greekKey = value.ends_with("GREEK");
                    } else {
                        if (value.size() == 3 && value.starts_with("\033O") && value[2] >= 'A' &&
                            value[2] <= 'D') {
                            std::lock_guard lock(tabs[active]->mutex);
                            if (!tabs[active]->screen.appCursor)
                                value[1] = '[';
                        }
                        if (greekKey && value.size() == 1) {
                            std::string_view latin = "abgdezhqiklmn coprstufxyw";
                            auto n = latin.find(char(std::tolower(static_cast<unsigned char>(value[0]))));
                            if (n != latin.npos) {
                                char32_t ch = U"αβγδεζηθικλμν ξοπρστυφχψω"[n];
                                if (std::isupper(static_cast<unsigned char>(value[0])))
                                    ch -= 32;
                                value.clear();
                                utf8(value, ch);
                            }
                        }
                        greekKey = false;
                        if (deadKey) {
                            utf8(value, deadKey);
                            deadKey = 0;
                        }
                        tabs[active]->send(value);
                    }
                    virtualMods &= Caps | Fn;
                }
                audio.play(base == "\r" ? "granted" : "keyboard");
            }
            ImGui::PopID();
            x += w;
        }
    }
}
} // namespace sci
