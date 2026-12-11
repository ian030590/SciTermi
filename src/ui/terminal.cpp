#include "terminal.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <tuple>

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
static auto endpoints(const Session &t) {
    auto a = std::pair(t.anchorY, t.anchorX), b = std::pair(t.focusY, t.focusX);
    if (a > b)
        std::swap(a, b);
    return std::pair(a, b);
}
std::string selection(Session &t) {
    std::lock_guard lock(t.mutex);
    if (!t.selected)
        return {};
    auto [a, b] = endpoints(t);
    std::string out;
    for (int y = a.first; y <= std::min(b.first, t.screen.rows() - 1); ++y) {
        auto line = t.screen.text(y, y == a.first ? a.second : 0,
                                  y == b.first ? b.second + 1 : t.screen.cols(), t.offset);
        while (!line.empty() && line.back() == ' ')
            line.pop_back();
        if (y != a.first)
            out += '\n';
        out += line;
    }
    return out;
}
void paste(Session &t, std::string_view bytes) {
    std::lock_guard lock(t.mutex);
    std::string data;
    for (char c : bytes)
        if (c != 27 && c != 0)
            data += c;
    if (t.screen.bracketPaste)
        t.send("\033[200~" + data + "\033[201~");
    else
        t.send(data);
}
bool terminalInput(Session &t, std::span<const KeyEvent> events) {
    if (events.empty())
        return false;
    std::lock_guard lock(t.mutex);
    std::string data;
    for (auto event : events) {
        bool ctrl = event.mods & GLFW_MOD_CONTROL, alt = event.mods & GLFW_MOD_ALT,
             shift = event.mods & GLFW_MOD_SHIFT;
        if (event.text) {
            if ((!ctrl || alt) && !(event.mods & GLFW_MOD_SUPER)) {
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
                    mod == 1 ? (t.screen.appCursor ? "\033O" : "\033[") : ("\033[1;" + std::to_string(mod));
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
    if (t.screen.sgrMouse)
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
    auto cw = font->CalcTextSizeA(size, 1000, 0, "M").x;
    int w = std::clamp(int(extent.x / cw), 1, 1000), h = std::clamp(int(extent.y / size), 1, 500);
    t.fit(w, h);
    std::lock_guard guard(t.mutex);
    auto &s = t.screen;
    if (t.offset && s.scrollSerial > t.seenScroll)
        t.offset += int(std::min<uint64_t>(s.scrollSerial - t.seenScroll, s.historySize()));
    t.seenScroll = s.scrollSerial;
    t.offset = std::clamp(t.offset, 0, s.historySize());
    bool over = ImGui::IsMouseHoveringRect(pos, {pos.x + extent.x, pos.y + extent.y});
    int mx = int(std::clamp((io.MousePos.x - pos.x) / cw, 0.f, float(w - 1)));
    int my = int(std::clamp((io.MousePos.y - pos.y) / size, 0.f, float(h - 1)));
    if (input && (over || t.dragging || t.mouseCaptured)) {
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
            if (io.MouseWheel) {
                t.offset = std::clamp(t.offset + int(io.MouseWheel * 3), 0, s.historySize());
                t.selected = false;
            }
            if (ImGui::IsMouseClicked(0)) {
                t.anchorX = t.focusX = mx;
                t.anchorY = t.focusY = my;
                t.dragging = true;
                t.selected = false;
            }
            if (t.dragging) {
                t.focusX = mx;
                t.focusY = my;
                t.selected = t.anchorX != mx || t.anchorY != my;
                if (!ImGui::IsMouseDown(0))
                    t.dragging = false;
            }
        }
    }
    d->PushClipRect(pos, {pos.x + extent.x, pos.y + extent.y}, true);
    d->AddRectFilled(pos, {pos.x + extent.x, pos.y + extent.y}, colour(theme.bg));
    auto [a, b] = endpoints(t);
    static thread_local std::string run;
    for (int y = 0; y < h; ++y) {
        const auto &row = s.row(y, t.offset);
        int end = std::min(w, int(row.size()));
        if (!t.selected)
            while (end > 0) {
                auto &last = row[end - 1];
                if (last.ch != ' ' || last.mark || last.attr.bg >= 0 ||
                    (last.attr.flags & (Inverse | Underline)))
                    break;
                --end;
            }
        if (t.selected && end < w && y >= a.first && y <= b.first) {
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
                if (cell.mark)
                    utf8(run, cell.combining());
                // Wide and combining glyphs have font-dependent advances. Anchor the next run to its cell.
                if (cell.mark || cell.ch > 127 || !cell.ch)
                    break;
            } while (x < end && row[x].attr == attr && row[x].ch < 128 && row[x].ch && !row[x].mark);
            ImVec2 p{pos.x + start * cw, pos.y + y * size}, q{pos.x + x * cw, p.y + size};
            if (bg != theme.bg)
                d->AddRectFilled(p, q, colour(bg));
            if (t.selected && y >= a.first && y <= b.first) {
                int l = std::max(start, y == a.first ? a.second : 0),
                    r = std::min(x, y == b.first ? b.second + 1 : w);
                if (r > l)
                    d->AddRectFilled({pos.x + l * cw, p.y}, {pos.x + r * cw, q.y},
                                     colour(theme.selection, theme.selectionAlpha));
            }
            auto col = colour(fg, attr.flags & Dim ? 145 : 255);
            if (ink) {
                auto first = d->VtxBuffer.Size;
                d->AddText(font, size, p, col, run.data(), run.data() + run.size());
                if (attr.flags & Bold)
                    d->AddText(font, size, {p.x + .65f, p.y}, col, run.data(), run.data() + run.size());
                if (attr.flags & Italic)
                    for (int i = first; i < d->VtxBuffer.Size; ++i)
                        d->VtxBuffer[i].pos.x += (q.y - d->VtxBuffer[i].pos.y) * .16f;
            }
            if (attr.flags & Underline)
                d->AddLine({p.x, q.y - 1}, {q.x, q.y - 1}, col);
        }
    }
    bool showCursor = s.cursor && !t.offset && !t.ended;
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
