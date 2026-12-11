#include "terminal.h"
#include <GLFW/glfw3.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>

namespace sci {
ImU32 colour(int rgb, int a) { return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a); }
static int resolve(int v, int fallback, const Theme &t) {
    if (v < 0)
        return fallback;
    if (v >= direct)
        return v & 0xffffff;
    if (v < 16)
        return t.palette[v];
    if (v >= 232)
        return (8 + 10 * (v - 232)) * 0x010101;
    int n = v - 16;
    auto component = [](int a) { return a ? 55 + a * 40 : 0; };
    return (component(n / 36) << 16) | (component(n / 6 % 6) << 8) | component(n % 6);
}
std::string selection(Session &t) {
    const auto &s = t.view;
    if (!s.selected())
        return {};
    auto [a, b] = std::minmax(s.anchor, s.focus);
    std::string out;
    for (int y = a.first; y <= b.first; ++y) {
        auto line = rowText(s.rows[y], y == a.first ? a.second : 0, y == b.first ? b.second + 1 : s.cols);
        while (!line.empty() && line.back() == ' ')
            line.pop_back();
        if (y != a.first)
            out += '\n';
        out += line;
    }
    return out;
}
void paste(Session &t, std::string_view bytes) {
    bool bracket;
    {
        std::lock_guard lock(t.mutex);
        bracket = t.screen.bracketPaste;
    }
    std::string data;
    for (char c : bytes)
        if (c != 27 && c != 0)
            data += c;
    if (bracket)
        t.send("\033[200~" + data + "\033[201~");
    else
        t.send(data);
}
bool terminalInput(Session &t, std::span<const KeyEvent> events) {
    if (events.empty())
        return false;
    bool appCursor;
    {
        std::lock_guard lock(t.mutex);
        appCursor = t.screen.appCursor;
    }
    std::string data;
    for (auto event : events) {
        bool ctrl = event.mods & GLFW_MOD_CONTROL, alt = event.mods & GLFW_MOD_ALT,
             shift = event.mods & GLFW_MOD_SHIFT;
        if (event.text) {
            if (event.text >= 0x80) {
                utf8(data, event.text);
            } else if ((!ctrl || alt) && !(event.mods & GLFW_MOD_SUPER)) {
                if (alt && !ctrl)
                    data += '\033';
                utf8(data, event.text);
            }
            continue;
        }
        int key = event.key;
        if (ctrl && key == GLFW_KEY_TAB)
            continue;
        if (ctrl && shift &&
            (key == GLFW_KEY_T || key == GLFW_KEY_W || key == GLFW_KEY_K || key == GLFW_KEY_S ||
             key == GLFW_KEY_P || key == GLFW_KEY_C || key == GLFW_KEY_V || key == GLFW_KEY_F6))
            continue;
        if (ctrl && !alt && key >= GLFW_KEY_A && key <= GLFW_KEY_Z) {
            data += char(1 + key - GLFW_KEY_A);
            continue;
        }
        if (ctrl && !alt) {
            for (auto [k, ch] : {std::pair{GLFW_KEY_SPACE, 0},
                                 {GLFW_KEY_LEFT_BRACKET, 27},
                                 {GLFW_KEY_BACKSLASH, 28},
                                 {GLFW_KEY_RIGHT_BRACKET, 29},
                                 {GLFW_KEY_6, 30},
                                 {GLFW_KEY_MINUS, 31}})
                if (key == k)
                    data += char(ch);
        }
        for (auto [k, ch] : {std::pair{GLFW_KEY_UP, 'A'},
                             {GLFW_KEY_DOWN, 'B'},
                             {GLFW_KEY_RIGHT, 'C'},
                             {GLFW_KEY_LEFT, 'D'},
                             {GLFW_KEY_HOME, 'H'},
                             {GLFW_KEY_END, 'F'}})
            if (key == k) {
                int mod = 1 + int(shift) + 2 * int(alt) + 4 * int(ctrl);
                data +=
                    mod == 1 ? (appCursor ? "\033O" : "\033[") : ("\033[1;" + std::to_string(mod));
                data += ch;
            }
        for (auto [k, seq] : {std::pair{GLFW_KEY_ENTER, "\r"}, {GLFW_KEY_KP_ENTER, "\r"},
                              {GLFW_KEY_ESCAPE, "\033"},       {GLFW_KEY_TAB, "\t"},
                              {GLFW_KEY_BACKSPACE, "\177"},    {GLFW_KEY_DELETE, "\033[3~"},
                              {GLFW_KEY_INSERT, "\033[2~"},    {GLFW_KEY_PAGE_UP, "\033[5~"},
                              {GLFW_KEY_PAGE_DOWN, "\033[6~"}, {GLFW_KEY_F1, "\033OP"},
                              {GLFW_KEY_F2, "\033OQ"},         {GLFW_KEY_F3, "\033OR"},
                              {GLFW_KEY_F4, "\033OS"},         {GLFW_KEY_F5, "\033[15~"},
                              {GLFW_KEY_F6, "\033[17~"},       {GLFW_KEY_F7, "\033[18~"},
                              {GLFW_KEY_F8, "\033[19~"},       {GLFW_KEY_F9, "\033[20~"},
                              {GLFW_KEY_F10, "\033[21~"},      {GLFW_KEY_F12, "\033[24~"}})
            if (key == k)
                data += key == GLFW_KEY_TAB && shift ? "\033[Z" : seq;
    }
    if (!data.empty())
        t.send(data);
    return !data.empty();
}
static void mouse(Session &t, int button, int x, int y, bool release) {
    if (t.view.sgrMouse)
        t.pty->write("\033[<" + std::to_string(button) + ";" + std::to_string(x + 1) + ";" +
                     std::to_string(y + 1) + (release ? "m" : "M"));
    else if (x < 223 && y < 223) {
        std::string data = "\033[M";
        data += char(32 + (release ? 3 : button));
        data += char(33 + x);
        data += char(33 + y);
        t.pty->write(data);
    }
}
bool terminalView(Session &t, const Theme &theme, ImFont *font, float size, ImVec2 pos, ImVec2 extent,
                  bool input) {
    auto &io = ImGui::GetIO();
    auto *d = ImGui::GetWindowDrawList();
    auto baked = font->GetFontBaked(size);
    const float glyphScale = size / baked->Size;
    auto cw = baked->GetCharAdvance('M') * glyphScale;
    int w = std::clamp(int(extent.x / cw), 1, 1000), h = std::clamp(int(extent.y / size), 1, 500);
    if (w != t.view.cols || h != int(t.view.rows.size()))
        t.fit(w, h);
    bool over = ImGui::IsMouseHoveringRect(pos, {pos.x + extent.x, pos.y + extent.y});
    bool handleMouse = input && (over || t.dragging || t.mouseCaptured);
    t.snapshot(handleMouse ? int(io.MouseWheel * 3) : 0, io.KeyShift);
    auto &s = t.view;
    if (input && !s.offset && !t.ended) {
        auto &ime = ImGui::GetCurrentContext()->PlatformImeData;
        ime.WantTextInput = ime.WantVisible = true;
        ime.ViewportId = ImGui::GetMainViewport()->ID;
        ime.InputPos = {pos.x + s.x * cw, pos.y + s.y * size};
        ime.InputLineHeight = size;
#ifdef _WIN32
        // IMM expects client pixels. The dashboard uses logical points on scaled Windows displays.
        ime.InputPos.x *= io.DisplayFramebufferScale.x;
        ime.InputPos.y *= io.DisplayFramebufferScale.y;
        ime.InputLineHeight *= io.DisplayFramebufferScale.y;
#endif
    }
    int mx = int(std::clamp((io.MousePos.x - pos.x) / cw, 0.f, float(w - 1)));
    int my = int(std::clamp((io.MousePos.y - pos.y) / size, 0.f, float(h - 1)));
    if (handleMouse) {
        if (s.mouseMode && !io.KeyShift) {
            constexpr int buttons[] = {0, 2, 1};
            int modifiers = 8 * int(io.KeyAlt) + 16 * int(io.KeyCtrl);
            for (int i = 0; i < 3; ++i) {
                if (ImGui::IsMouseClicked(i)) {
                    t.mouseCaptured = true;
                    mouse(t, buttons[i] + modifiers, mx, my, false);
                }
                if (ImGui::IsMouseReleased(i))
                    mouse(t, buttons[i] + modifiers, mx, my, true);
                if (s.mouseMode >= 1002 && ImGui::IsMouseDown(i) && (io.MouseDelta.x || io.MouseDelta.y))
                    mouse(t, 32 + buttons[i] + modifiers, mx, my, false);
            }
            if (!ImGui::IsAnyMouseDown())
                t.mouseCaptured = false;
            if (io.MouseWheel)
                mouse(t, (io.MouseWheel > 0 ? 64 : 65) + modifiers, mx, my, false);
        } else {
            if (ImGui::IsMouseClicked(0)) {
                s.anchor = s.focus = {my, mx};
                t.dragging = true;
            }
            if (t.dragging) {
                s.focus = {my, mx};
                if (!ImGui::IsMouseDown(0))
                    t.dragging = false;
            }
        }
    }
    d->PushClipRect(pos, {pos.x + extent.x, pos.y + extent.y}, true);
    if (theme.bg != theme.panel)
        d->AddRectFilled(pos, {pos.x + extent.x, pos.y + extent.y}, colour(theme.bg));
    auto a = std::min(s.anchor, s.focus), b = std::max(s.anchor, s.focus);
    bool selected = s.selected();
    if (selected) {
        const auto &first = s.rows[a.first], &last = s.rows[b.first];
        if (a.second > 0 && size_t(a.second) < first.size() && !first[a.second].ch)
            --a.second;
        if (size_t(b.second + 1) < last.size() && !last[b.second + 1].ch)
            ++b.second;
    }
    static thread_local std::string run;
    for (int y = 0; y < h; ++y) {
        const auto &row = s.rows[y];
        int end = std::min(w, int(row.size()));
        if (!selected)
            while (end > 0) {
                auto &last = row[end - 1];
                if (last.ch != ' ' || last.hasMarks || last.attr.bg >= 0 ||
                    (last.attr.flags & (Inverse | Underline)))
                    break;
                --end;
            }
        if (selected && end < w && y >= a.first && y <= b.first) {
            int l = std::max(end, y == a.first ? a.second : 0);
            int r = y == b.first ? b.second + 1 : w;
            if (r > l)
                d->AddRectFilled({pos.x + l * cw, pos.y + y * size}, {pos.x + r * cw, pos.y + (y + 1) * size},
                                 colour(theme.selection, theme.selectionAlpha));
        }
        for (int x = 0; x < end;) {
            auto attr = row[x].attr;
            int fg = resolve(attr.fg, theme.fg, theme), bg = resolve(attr.bg, theme.bg, theme);
            if (attr.flags & Inverse)
                std::swap(fg, bg);
            int start = x;
            run.clear();
            bool ink = false;
            do {
                auto &cell = row[x++];
                if (cell.ch) {
                    utf8(run, cell.ch);
                    ink |= cell.ch != ' ';
                }
                // Wide and combining glyphs have font-dependent advances. Anchor the next run to its cell.
                if (cell.hasMarks || cell.ch > 127 || !cell.ch)
                    break;
            } while (x < end && row[x].attr == attr && row[x].ch < 128 && row[x].ch && !row[x].hasMarks);
            if (x < end && !row[x].ch)
                ++x;
            ImVec2 p{pos.x + start * cw, pos.y + y * size}, q{pos.x + x * cw, p.y + size};
            if (bg != theme.bg)
                d->AddRectFilled(p, q, colour(bg));
            if (selected && y >= a.first && y <= b.first) {
                int l = std::max(start, y == a.first ? a.second : 0),
                    r = std::min(x, y == b.first ? b.second + 1 : w);
                if (r > l)
                    d->AddRectFilled({pos.x + l * cw, p.y}, {pos.x + r * cw, q.y},
                                     colour(theme.selection, theme.selectionAlpha));
            }
            auto col = colour(fg, attr.flags & Dim ? 145 : 255);
            if (ink || row[start].hasMarks) {
                auto first = d->VtxBuffer.Size;
                ImVec2 origin = p;
                if (row[start].ch >= 128) {
                    auto glyph = baked->FindGlyph(row[start].ch);
                    origin.x = (p.x + q.x - (glyph->X0 + glyph->X1) * glyphScale) * .5f;
                }
                ImVec4 clip{p.x, p.y, q.x, q.y};
                auto cellClip = row[start].ch >= 128 || row[start].hasMarks ? &clip : nullptr;
                d->AddText(font, size, origin, col, run.data(), run.data() + run.size(), 0, cellClip);
                if (attr.flags & Bold)
                    d->AddText(font, size, {origin.x + .65f, origin.y}, col, run.data(), run.data() + run.size(), 0, cellClip);
                if (row[start].hasMarks)
                    for (char32_t mark : row.marksAt(start)) {
                        if (!visibleMark(mark))
                            continue;
                        auto glyph = baked->FindGlyphNoFallback(mark);
                        if (glyph && glyph->Visible) {
                            float at = (p.x + q.x - (glyph->X0 + glyph->X1) * glyphScale) * .5f;
                            font->RenderChar(d, size, {at, p.y}, col, mark, &clip);
                        }
                    }
                if (attr.flags & Italic)
                    for (int i = first; i < d->VtxBuffer.Size; ++i)
                        d->VtxBuffer[i].pos.x += (q.y - d->VtxBuffer[i].pos.y) * .16f;
            }
            if (attr.flags & Underline)
                d->AddLine({p.x, q.y - 1}, {q.x, q.y - 1}, col);
        }
    }
    bool showCursor = s.cursor && !s.offset && !t.ended;
    bool blinking = showCursor && s.cursorBlink;
    if (showCursor && (!blinking || !(static_cast<uint64_t>(glfwGetTime() * 2) & 1))) {
        ImVec2 p{pos.x + s.x * cw, pos.y + s.y * size};
        if (theme.cursorStyle == "underline")
            p.y += size - 2;
        d->AddRectFilled(p, {p.x + (theme.cursorStyle == "bar" ? 2 : cw), pos.y + (s.y + 1) * size},
                         colour(theme.cursor, 155));
    }
    d->PopClipRect();
    return blinking;
}
} // namespace sci
