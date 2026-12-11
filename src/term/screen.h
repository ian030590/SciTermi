#pragma once
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sci {
// Indexed colours occupy 0..255. True colour carries a separate tag.
constexpr int direct = 1 << 24;
enum Style { Bold = 1, Dim = 2, Italic = 4, Underline = 8, Inverse = 16 };
struct Attr {
    int32_t fg : 26 = -1;
    int32_t bg : 26 = -1;
    int32_t flags : 6 = 0;
    bool operator==(const Attr &) const = default;
};
struct Cell {
    char32_t ch : 21 = U' ';
    char32_t hasMarks : 1 = 0;
    Attr attr{};
    bool operator==(const Cell &) const = default;
};
static_assert(sizeof(Cell) <= 12);
struct Row : std::vector<Cell> {
    using std::vector<Cell>::vector;
    struct Marks { int col; std::u32string text; };
    std::vector<Marks> marks;
    void appendMark(int col, char32_t ch);
    std::u32string_view marksAt(int col) const;
    void editMarks(int col, int removed, int inserted);
    void copyPrefix(const Row &, size_t count);
};
int cellWidth(char32_t ch);
bool visibleMark(char32_t ch);
std::string rowText(const Row &, int from, int to);
void utf8(std::string &out, char32_t ch);

class Screen {
  public:
    Screen(int cols = 80, int rows = 24, int history = 5000);
    void resize(int cols, int rows);
    // True if the parser emitted text (including a completed UTF-8 sequence).
    bool feed(std::string_view bytes);
    bool incompleteSequence() const { return needed != 0 || state != Ground; }
    const Row &row(int y, int offset = 0) const;
    std::span<const Cell> rowContent(int y, int offset) const;
    std::string text(int y, int from, int to, int offset = 0) const;
    size_t historyCellBytes() const;
    int cols() const { return width; }
    int rows() const { return height; }
    int historySize() const { return alternate ? 0 : static_cast<int>(history.size()); }
    int x = 0, y = 0;
    bool cursor = true, cursorBlink = false, bracketPaste = false, appCursor = false, sgrMouse = false, alternate = false;
    int mouseMode = 0;
    uint64_t scrollSerial = 0;
    std::string title, replies;

  private:
    enum State { Ground, Escape, CSI, OSC, OSCEscape, Charset, Ignore, IgnoreEscape } state = Ground;
    int width, height, limit, top = 0, bottom, savedX = 0, savedY = 0, primaryX = 0, primaryY = 0;
    int alternateX = 0, alternateY = 0, primaryTop = 0, primaryBottom = 0;
    int needed = 0;
    char32_t code = 0, minimum = 0;
    bool wrap = true, pending = false, origin = false, insert = false, graphics = false, g1 = false,
         useG1 = false;
    char charsetTarget = '(';
    Attr attr, savedAttr, primaryAttr;
    struct Line : Row {
        using Row::Row;
        size_t used = 0;
    };
    std::deque<Line> lines, primary;
    std::deque<Row> history;
    size_t oldest = 0;
    std::vector<bool> tabs;
    std::string sequence;
    Cell blank() const { return {U' ', 0, attr}; }
    void remember(const Line &);
    void put(char32_t);
    void scroll(int count, bool down);
    void index();
    void csi(char);
    void mode(int, bool);
    void osc();
    void erase(int, int, int);
    void splitPair(Line &, int boundary);
    void insertCells(int count);
};
} // namespace sci
