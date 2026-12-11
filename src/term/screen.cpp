#include "screen.h"
#include <algorithm>
#include <array>
#include <cstdlib>

namespace sci {
void Row::appendMark(int col, char32_t ch) {
    auto it = std::find_if(marks.begin(), marks.end(), [col](const Marks &m) { return m.col == col; });
    if (it == marks.end())
        it = marks.insert(it, {col, {}});
    it->text += ch;
    (*this)[col].hasMarks = 1;
}
std::u32string_view Row::marksAt(int col) const {
    for (const auto &m : marks)
        if (m.col == col)
            return m.text;
    return {};
}
void Row::editMarks(int col, int removed, int inserted) {
    for (auto &m : marks)
        if (m.col >= col)
            m.col = m.col < col + removed ? -1 : m.col + inserted - removed;
    std::erase_if(marks, [this](const Marks &m) { return size_t(m.col) >= size(); });
}
void Row::copyPrefix(const Row &src, size_t count) {
    assign(src.begin(), src.begin() + count);
    marks.clear();
    for (const auto &m : src.marks)
        if (size_t(m.col) < count)
            marks.push_back(m);
    if (count && count < src.size() && !src[count].ch) {
        back() = {};
        editMarks(int(count - 1), 1, 1);
    }
}
void utf8(std::string &s, char32_t c) {
    if (c < 128)
        s.push_back(char(c));
    else {
        int shift = c < 0x800 ? 6 : c < 0x10000 ? 12 : 18;
        s.push_back(char((shift == 6 ? 0xc0 : shift == 12 ? 0xe0 : 0xf0) | (c >> shift)));
        while (shift) {
            shift -= 6;
            s.push_back(char(0x80 | ((c >> shift) & 63)));
        }
    }
}
Screen::Screen(int w, int h, int cap)
    : width(std::max(1, w)), height(std::max(1, h)), limit(std::max(0, cap)), bottom(height - 1),
      lines(height, Line(width)), tabs(width) {
    for (int i = 8; i < width; i += 8)
        tabs[i] = true;
}
void Screen::resize(int w, int h) {
    w = std::max(1, w);
    h = std::max(1, h);
    if (width == w && height == h)
        return;
    auto fit = [&](std::deque<Line> &page, int &cy, bool keepHistory) {
        int drop = std::max(0, cy - h + 1);
        if (keepHistory && limit)
            for (int i = 0; i < drop; ++i) {
                remember(page[i]);
            }
        if (drop)
            page.erase(page.begin(), page.begin() + drop);
        cy = std::clamp(cy - drop, 0, h - 1);
        page.resize(h);
        for (auto &r : page) {
            splitPair(r, w);
            r.resize(w);
            if (!r.marks.empty())
                r.editMarks(w, 0, 0);
            r.used = std::min(r.used, r.size());
        }
    };
    fit(lines, y, !alternate);
    if (alternate) {
        fit(primary, primaryY, true);
        primaryTop = 0;
        primaryBottom = h - 1;
    } else if (!primary.empty())
        fit(primary, alternateY, false);
    alternateX = std::min(alternateX, w - 1);
    tabs.resize(w);
    for (int i = width; i < w; ++i)
        tabs[i] = (i % 8 == 0);
    width = w;
    height = h;
    x = std::min(x, w - 1);
    primaryX = std::min(primaryX, w - 1);
    top = 0;
    bottom = h - 1;
    pending = false;
}
const Row &Screen::row(int n, int offset) const {
    int index = n - std::clamp(offset, 0, historySize());
    return index < 0 ? history[(oldest + history.size() + index) % history.size()] : lines.at(index);
}
std::span<const Cell> Screen::rowContent(int n, int offset) const {
    int index = n - std::clamp(offset, 0, historySize());
    if (index >= 0) {
        const auto &line = lines.at(index);
        return {line.data(), line.used};
    }
    const auto &stored = row(n, offset);
    return {stored.data(), std::min(stored.size(), size_t(width))};
}
std::string Screen::text(int n, int from, int to, int offset) const {
    const auto &r = row(n, offset);
    to = std::min(width, to);
    if (from < to && to == width && r.size() > size_t(width) && !r[width].ch)
        return rowText(r, from, to - 1) + ' ';
    return rowText(r, from, to);
}
std::string rowText(const Row &r, int from, int to) {
    std::string result;
    if (from > 0 && from < to && size_t(from) < r.size() && !r[from].ch)
        --from;
    for (int i = std::max(0, from); i < std::min(to, int(r.size())); ++i) {
        if (r[i].ch)
            utf8(result, r[i].ch);
        if (r[i].hasMarks)
            for (char32_t ch : r.marksAt(i))
                utf8(result, ch);
    }
    int padding = to - std::max({0, from, int(r.size())});
    if (padding > 0)
        result.append(padding, ' ');
    return result;
}
size_t Screen::historyCellBytes() const {
    size_t bytes = 0;
    for (const auto &r : history)
        bytes += r.capacity() * sizeof(Cell);
    return bytes;
}
void Screen::remember(const Line &line) {
    size_t used = line.used;
    while (used && line[used - 1] == Cell{})
        --used;
    bool full = int(history.size()) == limit;
    Row &stored = full ? history[oldest] : history.emplace_back();
    if (full)
        oldest = (oldest + 1) % history.size();
    if (stored.capacity() < used || stored.capacity() > 2 * used) {
        std::vector<Cell> fresh;
        fresh.reserve(used);
        fresh.swap(stored);
    }
    stored.copyPrefix(line, used);
    ++scrollSerial;
}
void Screen::scroll(int count, bool down) {
    count = std::clamp(count, 0, bottom - top + 1);
    while (count--) {
        if (!down && top == 0 && bottom == height - 1) {
            if (!alternate && limit)
                remember(lines.front());
            Line recycled = std::move(lines.front());
            lines.pop_front();
            lines.push_back(std::move(recycled));
        } else if (down)
            std::rotate(lines.begin() + top, lines.begin() + bottom, lines.begin() + bottom + 1);
        else
            std::rotate(lines.begin() + top, lines.begin() + top + 1, lines.begin() + bottom + 1);
        auto &r = lines[down ? top : bottom];
        size_t countToClear = attr == Attr{} ? r.used : r.size();
        std::fill_n(r.begin(), countToClear, blank());
        r.marks.clear();
        r.used = attr == Attr{} ? 0 : r.size();
    }
}
void Screen::index() {
    if (y == bottom)
        scroll(1, false);
    else
        y = std::min(y + 1, height - 1);
    pending = false;
}
void Screen::put(char32_t ch) {
    int advance = cellWidth(ch);
    if (advance == 0) {
        int at = pending ? x : x - 1;
        if (at >= 0 && !lines[y][at].ch)
            --at;
        if (at >= 0) {
            lines[y].appendMark(at, ch);
            lines[y].used = std::max(lines[y].used, size_t(at + 1));
        }
        return;
    }
    if ((useG1 ? g1 : graphics) && ch >= 0x60 && ch <= 0x7e)
        ch = U"◆▒␉␌␍␊°±␤␋┘┐┌└┼⎺⎻─⎼⎽├┤┴┬│≤≥π≠£·"[ch - 0x60];
    if (wrap && (pending || (advance == 2 && width > 1 && x == width - 1))) {
        x = 0;
        index();
    }
    if (advance > width - x) {
        ch = 0xfffd;
        advance = 1;
    }
    auto &r = lines[y];
    if (insert)
        insertCells(advance);
    splitPair(r, x);
    splitPair(r, x + advance);
    if (!r.marks.empty())
        r.editMarks(x, advance, advance);
    r.used = std::max(r.used, size_t(x + advance));
    r[x] = {ch, 0, attr};
    if (advance == 2)
        r[x + 1] = {0, 0, attr};
    x += advance;
    pending = x >= width;
    x = std::min(x, width - 1);
}
void Screen::splitPair(Line &r, int boundary) {
    if (boundary > 0 && size_t(boundary) < r.size() && !r[boundary].ch) {
        if (r[boundary - 1].hasMarks)
            r.editMarks(boundary - 1, 2, 2);
        r[boundary - 1] = r[boundary] = blank();
    }
}
void Screen::insertCells(int n) {
    auto &r = lines[y];
    splitPair(r, x);
    splitPair(r, width - n);
    if (!r.marks.empty())
        r.editMarks(x, 0, n);
    std::move_backward(r.begin() + x, r.end() - n, r.end());
    std::fill_n(r.begin() + x, n, blank());
    r.used = std::min(r.size(), std::max(r.used, size_t(x)) + n);
}
void Screen::erase(int row, int first, int last) {
    auto &r = lines[row];
    if (first > 0 && !r[first].ch)
        --first;
    if (last < width && !r[last].ch)
        ++last;
    if (!r.marks.empty())
        r.editMarks(first, last - first, last - first);
    std::fill(r.begin() + first, r.begin() + last, blank());
    if (attr != Attr{})
        r.used = std::max(r.used, size_t(last));
    else if (size_t(last) >= r.used)
        r.used = std::min(r.used, size_t(first));
}
void Screen::mode(int n, bool on) {
    switch (n) {
    case 1:
        appCursor = on;
        break;
    case 6:
        origin = on;
        x = 0;
        y = on ? top : 0;
        break;
    case 7:
        wrap = on;
        break;
    case 12:
        cursorBlink = on;
        break;
    case 25:
        cursor = on;
        break;
    case 47:
    case 1047:
    case 1049:
        if (on != alternate) {
            primary.swap(lines);
            if (on) {
                primaryX = x;
                primaryY = y;
                primaryAttr = attr;
                primaryTop = top;
                primaryBottom = bottom;
                if (n == 1049 || lines.empty()) {
                    lines.assign(height, Line(width));
                    alternateX = alternateY = 0;
                }
                x = alternateX;
                y = alternateY;
                attr = {};
                top = 0;
                bottom = height - 1;
            } else {
                alternateX = x;
                alternateY = y;
                if (n != 47)
                    primary.clear();
                x = primaryX;
                y = primaryY;
                attr = primaryAttr;
                top = primaryTop;
                bottom = primaryBottom;
            }
            alternate = on;
        }
        break;
    case 1000:
    case 1002:
    case 1003:
        mouseMode = on ? n : 0;
        break;
    case 1006:
        sgrMouse = on;
        break;
    case 2004:
        bracketPaste = on;
        break;
    }
}
void Screen::csi(char command) {
    std::array<int, 64> p{};
    size_t count = 1;
    bool priv = sequence.starts_with('?');
    for (size_t i = priv ? 1 : 0; i < sequence.size(); ++i) {
        char c = sequence[i];
        if (c == ';' || c == ':') {
            if (command == 'm' && c == ':' && i + 1 < sequence.size() && sequence[i + 1] == ':')
                ++i;
            if (count == p.size())
                return;
            ++count;
        } else if (c >= '0' && c <= '9')
            p[count - 1] = std::min(65535, p[count - 1] * 10 + c - '0');
        else
            return;
    }
    int n = std::max(1, p[0]), low = origin ? top : 0, high = origin ? bottom : height - 1;
    if (command != 'm')
        pending = false;
    auto &r = lines[y];
    switch (command) {
    case 'A':
        y = std::max(low, y - n);
        break;
    case 'E':
        x = 0;
        [[fallthrough]];
    case 'B':
    case 'e':
        y = std::min(high, y + n);
        break;
    case 'F':
        x = 0;
        y = std::max(low, y - n);
        break;
    case 'C':
    case 'a':
        x = std::min(width - 1, x + n);
        break;
    case 'D':
        x = std::max(0, x - n);
        break;
    case 'G':
    case 0x60:
        x = std::min(width - 1, n - 1);
        break;
    case 'H':
    case 'f':
        x = std::clamp(p[1] - 1, 0, width - 1);
        [[fallthrough]];
    case 'd':
        y = std::clamp(low + n - 1, low, high);
        break;
    case 'J':
        if (p[0] == 0) {
            erase(y, x, width);
            for (int i = y + 1; i < height; ++i)
                erase(i, 0, width);
        }
        if (p[0] == 1) {
            for (int i = 0; i < y; ++i)
                erase(i, 0, width);
            erase(y, 0, x + 1);
        }
        if (p[0] == 2)
            for (int i = 0; i < height; ++i)
                erase(i, 0, width);
        if (p[0] == 3) {
            history.clear();
            oldest = 0;
        }
        break;
    case 'K':
        erase(y, p[0] == 0 ? x : 0, p[0] == 1 ? x + 1 : width);
        break;
    case 'X':
        erase(y, x, std::min(width, x + n));
        break;
    case '@':
        insertCells(std::min(width - x, n));
        break;
    case 'P':
        n = std::min(width - x, n);
        splitPair(r, x);
        splitPair(r, x + n);
        if (!r.marks.empty())
            r.editMarks(x, n, 0);
        std::move(r.begin() + x + n, r.end(), r.begin() + x);
        std::fill(r.end() - n, r.end(), blank());
        r.used = attr == Attr{} ? std::max(size_t(x), r.used > size_t(n) ? r.used - n : 0) : r.size();
        break;
    case 'L':
    case 'M':
        if (y >= top && y <= bottom) {
            int old = top;
            top = y;
            scroll(n, command == 'L');
            top = old;
        }
        break;
    case 'S':
    case 'T':
        scroll(n, command == 'T');
        break;
    case 'r':
        if (n - 1 < (p[1] ? p[1] : height) - 1 && (p[1] ? p[1] : height) <= height) {
            top = n - 1;
            bottom = (p[1] ? p[1] : height) - 1;
            x = 0;
            y = origin ? top : 0;
        }
        break;
    case 'h':
    case 'l':
        for (size_t i = 0; i < count; ++i) {
            if (priv)
                mode(p[i], command == 'h');
            else if (p[i] == 4)
                insert = command == 'h';
        }
        break;
    case 's':
        savedX = x;
        savedY = y;
        break;
    case 'u':
        x = std::min(width - 1, savedX);
        y = std::min(height - 1, savedY);
        break;
    case 'c':
        replies += "\033[?1;2c";
        break;
    case 'n':
        if (p[0] == 5)
            replies += "\033[0n";
        if (p[0] == 6)
            replies += std::string(priv ? "\033[?" : "\033[") + std::to_string(y - low + 1) + ";" +
                       std::to_string(x + 1) + "R";
        break;
    case 'g':
        if (p[0] == 3)
            std::fill(tabs.begin(), tabs.end(), false);
        else
            tabs[x] = false;
        break;
    case 'I':
    case 'Z':
        while (n--) {
            if (command == 'I') {
                while (x < width - 1 && !tabs[++x]) {
                }
                if (x == width - 1)
                    break;
            } else {
                while (x > 0 && !tabs[--x]) {
                }
                if (!x)
                    break;
            }
        }
        break;
    case 'm':
        for (size_t i = 0; i < count; ++i) {
            int v = p[i];
            if (v == 0)
                attr = {};
            else if (v >= 1 && v <= 4)
                attr.flags |= 1 << (v - 1);
            else if (v == 7)
                attr.flags |= Inverse;
            else if (v == 22)
                attr.flags &= ~(Bold | Dim);
            else if (v == 23)
                attr.flags &= ~Italic;
            else if (v == 24)
                attr.flags &= ~Underline;
            else if (v == 27)
                attr.flags &= ~Inverse;
            else if (v == 39)
                attr.fg = -1;
            else if (v == 49)
                attr.bg = -1;
            else if (v >= 30 && v <= 37)
                attr.fg = v - 30;
            else if (v >= 40 && v <= 47)
                attr.bg = v - 40;
            else if (v >= 90 && v <= 97)
                attr.fg = v - 90 + 8;
            else if (v >= 100 && v <= 107)
                attr.bg = v - 100 + 8;
            else if ((v == 38 || v == 48) && i + 2 < count) {
                int colour = v == 38 ? attr.fg : attr.bg;
                if (p[i + 1] == 5) {
                    colour = std::min(255, p[i + 2]);
                    i += 2;
                } else if (p[i + 1] == 2 && i + 4 < count) {
                    colour = direct | (std::min(255, p[i + 2]) << 16) | (std::min(255, p[i + 3]) << 8) |
                             std::min(255, p[i + 4]);
                    i += 4;
                }
                if (v == 38)
                    attr.fg = colour;
                else
                    attr.bg = colour;
            }
        }
        break;
    }
}
void Screen::osc() {
    if (sequence.starts_with("0;") || sequence.starts_with("2;"))
        title = sequence.substr(2);
    sequence.clear();
    state = Ground;
}
bool Screen::feed(std::string_view bytes) {
    bool printable = false;
    auto print = [&](char32_t ch) {
        put(ch);
        printable = printable || ch < 127 || (ch >= 160 && visibleMark(ch));
    };
    for (size_t i = 0; i < bytes.size(); ++i) {
        unsigned char c = bytes[i];
        if (state == Ground && !needed && c >= 32 && c < 127 && !pending && !insert &&
            !(useG1 ? g1 : graphics)) {
            auto &r = lines[y];
            printable = true;
            splitPair(r, x);
            int first = x;
            do {
                r[x++] = {c, 0, attr};
                if (x == width || i + 1 == bytes.size())
                    break;
                c = bytes[i + 1];
                if (c < 32 || c >= 127)
                    break;
                ++i;
            } while (true);
            if (!r.marks.empty())
                r.editMarks(first, x - first, x - first);
            r.used = std::max(r.used, size_t(x));
            if (x == width) {
                pending = true;
                --x;
            } else if (!r[x].ch)
                r[x] = blank();
            continue;
        }
        if (needed) {
            if ((c & 0xc0) == 0x80) {
                code = (code << 6) | (c & 63);
                if (!--needed)
                    print(code >= minimum && code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff)
                            ? code
                            : 0xfffd);
                continue;
            }
            needed = 0;
            print(0xfffd);
        }
        if (c == 24 || c == 26) {
            state = Ground;
            continue;
        }
        if (state == OSC || state == OSCEscape) {
            if (c == 7 || (state == OSCEscape && c == '\\'))
                osc();
            else if (c == 27)
                state = OSCEscape;
            else {
                if (c >= 32 && sequence.size() < 4096)
                    sequence += char(c);
                state = OSC;
            }
            continue;
        }
        if (state == Ignore || state == IgnoreEscape) {
            state = state == IgnoreEscape && c == '\\' ? Ground : c == 27 ? IgnoreEscape : Ignore;
            continue;
        }
        if (c == 27) {
            state = Escape;
            continue;
        }
        if (c < 32 || c == 127) {
            if (c == 13) {
                x = 0;
                pending = false;
            } else if (c >= 10 && c <= 12)
                index();
            else if (c == 8) {
                x = std::max(0, x - 1);
                pending = false;
            } else if (c == 9) {
                while (x < width - 1 && !tabs[++x]) {
                }
                pending = false;
            } else if (c == 14 || c == 15)
                useG1 = c == 14;
            continue;
        }
        if (state == Charset) {
            if (charsetTarget == '(')
                graphics = c == '0';
            else if (charsetTarget == ')')
                g1 = c == '0';
            state = Ground;
            continue;
        }
        if (state == Escape) {
            state = Ground;
            switch (c) {
            case '[':
                sequence.clear();
                state = CSI;
                break;
            case ']':
                sequence.clear();
                state = OSC;
                break;
            case 'P':
            case '_':
            case '^':
                state = Ignore;
                break;
            case '(':
            case ')':
            case '*':
            case '+':
            case '%':
            case '#':
                charsetTarget = c;
                state = Charset;
                break;
            case '7':
                savedX = x;
                savedY = y;
                savedAttr = attr;
                break;
            case '8':
                x = std::min(width - 1, savedX);
                y = std::min(height - 1, savedY);
                attr = savedAttr;
                pending = false;
                break;
            case 'E':
                x = 0;
                [[fallthrough]];
            case 'D':
                index();
                break;
            case 'M':
                if (y == top)
                    scroll(1, true);
                else
                    y = std::max(0, y - 1);
                pending = false;
                break;
            case 'H':
                tabs[x] = true;
                break;
            case 'c':
                *this = Screen(width, height, limit);
                break;
            }
        } else if (state == CSI) {
            if (c >= 0x40 && c <= 0x7e) {
                csi(char(c));
                state = Ground;
            } else if (sequence.size() < 1024)
                sequence += char(c);
        } else if (c < 128)
            print(c);
        else if (c >= 0xc2 && c <= 0xf4) {
            needed = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
            code = c & ((1 << (6 - needed)) - 1);
            minimum = needed == 1 ? 0x80 : needed == 2 ? 0x800 : 0x10000;
        } else
            print(0xfffd);
    }
    return printable;
}
} // namespace sci
