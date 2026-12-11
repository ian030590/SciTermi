#include "app/config.h"
#include "term/screen.h"
#include "term/windows_args.h"
#include "ui/cpu_activity.h"
#include <iostream>
#include <chrono>
#include <stdexcept>

using namespace sci;
#define CHECK(expr)                                                                                        \
    do {                                                                                                   \
        if (!(expr))                                                                                       \
            throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #expr);                     \
    } while (false)
static void testWindowsArguments() {
    for (auto token : {L"cmd.exe", L"/d", L"/c", L"echo", L"ok"})
        CHECK(quoteWindowsArg(token) == token);
    CHECK(quoteWindowsArg(L"") == L"\"\"");
    CHECK(quoteWindowsArg(L"one\ttwo") == L"\"one\ttwo\"");
    CHECK(quoteWindowsArg(LR"(C:\Program Files\shell.exe)") == LR"("C:\Program Files\shell.exe")");
    CHECK(quoteWindowsArg(LR"(C:\logs\)") == LR"(C:\logs\)");
    CHECK(quoteWindowsArg(LR"(C:\my logs\)") == LR"("C:\my logs\\")");
    CHECK(quoteWindowsArg(LR"(say "ok")") == LR"("say \"ok\"")");
    CHECK(quoteWindowsArg(LR"(a\\"b)") == LR"("a\\\\\"b")");
}

int main(int argc, char **argv) try {
    CHECK(argc == 2);
    testWindowsArguments();
    Screen s(5, 4, 2);
    s.feed("abcdef");
    CHECK(s.x == 1 && s.y == 1 && s.text(0, 0, 5) == "abcde");
    s.feed("\033[2;3H\033[38;5;198;48;2;1;2;3;1;3;4mX");
    auto cell = s.row(1)[2];
    CHECK(cell.ch == 'X' && cell.attr.fg == 198 && cell.attr.bg == (direct | 0x010203));
    CHECK(cell.attr.flags == (Bold | Italic | Underline));
    s.feed("\033[0m\033[2J\033[H\xc3");
    s.feed("\xa9\xe7\x95");
    s.feed("\x8c");
    CHECK(s.row(0)[0].ch == 0xe9 && s.row(0)[1].ch == 0x754c && s.x == 3);
    s.feed("\033[?1049hALT\033[?1049l");
    CHECK(s.x == 3 && s.row(0)[0].ch == 0xe9);
    s.feed("\033[6n");
    CHECK(s.replies == "\033[1;4R");
    s.feed("\033[?25l\033[?1h\033[?1002h\033[?1006h\033[?2004h\033]2;editor\033\\");
    CHECK(!s.cursor && s.appCursor && s.mouseMode == 1002 && s.sgrMouse && s.bracketPaste &&
          s.title == "editor");
    s.feed("\033c1\r\n2\r\n3\r\n4\033[2;3r\033[3;1H\n");
    CHECK(s.row(0)[0].ch == '1' && s.row(1)[0].ch == '3' && s.row(2)[0].ch == ' ' &&
          s.row(3)[0].ch == '4' && !s.historySize());
    s.feed("\033[r\033[4;1H\n\n\n");
    CHECK(s.historySize() == 2);
    s.feed("\033[Habcde\033[1;2H\033[2P");
    CHECK(s.text(0, 0, 5) == "ade  ");
    s.feed("\033[2@");
    CHECK(s.text(0, 0, 5) == "a  de");
    s.feed("\033[K");
    CHECK(s.text(0, 0, 5) == "a    ");
    s.feed("\033[?47h");
    s.resize(2, 2);
    s.feed("\033[?47l");
    CHECK(s.cols() == 2 && s.rows() == 2);
    s.feed("\033[?47hhi\033[?47l\033[?47h");
    CHECK(s.text(0, 0, 2) == "hi");
    s.feed("\033[?47l\033[?1049h");
    CHECK(s.text(0, 0, 2) == "  ");
    s.feed("\033c\033[38:2::255:100:1mX");
    CHECK(s.row(0)[0].attr.fg == (direct | 0xff6401));
    Screen ascii(4, 3);
    ascii.feed("\xe7\x95\x8c\rabcde");
    CHECK(ascii.text(0, 0, 4) == "abcd" && ascii.text(1, 0, 1) == "e");
    ascii.feed("\033[?7l\033[2;4H123");
    CHECK(ascii.text(1, 0, 4) == "e  3" && ascii.y == 1);
    ascii.feed("\033[?12h");
    CHECK(ascii.cursorBlink);
    ascii.feed("\033[?12l");
    CHECK(!ascii.cursorBlink);
    Screen compact(40, 2, 2);
    compact.feed("X\xcc\x81\xef\xb8\x8f\033[48;2;255;255;255m \033[0m\r\nB\r\n");
    auto visible = compact.rowContent(0, 1);
    Row captured(visible.begin(), visible.end());
    CHECK(captured.size() == 2 && captured[1].attr.bg == (direct | 0xffffff));
    CHECK(rowText(captured, 0, 4) == "X\xef\xb8\x8f   ");
    CHECK(compact.rowContent(0, 0).size() == 1 && compact.rowContent(1, 0).empty());
    CHECK(rowText(captured, 3, 5) == "  ");
    CHECK(compact.row(0, 1).size() == 2 && compact.row(0, 1)[0].combining() == 0xfe0f);
    CHECK(compact.row(0, 1)[1].attr.bg == (direct | 0xffffff));
    CHECK(compact.text(0, 2, 5, 1) == "   ");
    compact.feed("C\r\nD\r\n");
    CHECK(compact.text(0, 0, 2, 2) == "B " && compact.text(1, 0, 2, 2) == "C ");
    compact.resize(12, 1);
    CHECK(compact.historySize() == 2 && compact.text(0, 0, 1, 1) == "D");
    compact.feed("\033[3JT\xcc\x81\r\n");
    CHECK(compact.historySize() == 1 && compact.text(0, 0, 1, 1) == "T\xcc\x81");
    Screen tabs(12, 3);
    tabs.feed("a\tb\r\nline2\r\nline3");
    CHECK(tabs.row(0)[8].ch == 'b');
    tabs.feed("\033[2;1H\033[Lnew\033[2;1H\033[M");
    CHECK(tabs.text(1, 0, 5) == "line2");
    tabs.feed("\033[3;1H\n\033[2K");
    CHECK(tabs.row(0, 1)[8].ch == 'b');
    auto file = fs::current_path() /
                ("settings-test-" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove(path, ec);
        }
    } cleanup{file};
    auto config = Settings::load(file);
    CHECK(fs::is_regular_file(file) && config.scrollback == 5000);
    config.shellArgs = {"one argument", "two"};
    config.fps = 12;
    config.idleFps = 40;
    config.save(file);
    auto saved = Settings::load(file);
    CHECK(saved.shellArgs == config.shellArgs && saved.idleFps == 12);
    std::vector<CpuGraph> graphs;
    sampleCpuGraphs(graphs, std::array{0., 100., 10., 20., 30., 70., 100., 100.}, 0);
    CHECK(graphs.size() == 4 && graphs.front().label == "CORES 1-2" && graphs.back().label == "CORES 7-8");
    CHECK(graphs[0].history[0] == 50 && graphs[1].history[0] == 15 && graphs[2].history[0] == 50 &&
          graphs[3].history[0] == 100);
    std::vector<double> manyCores(65, 0.);
    manyCores.back() = 85.;
    sampleCpuGraphs(graphs, manyCores, 1);
    CHECK(graphs.front().first == 1 && graphs.back().last == 65);
    for (size_t i = 1; i < graphs.size(); ++i)
        CHECK(graphs[i].first == graphs[i - 1].last + 1);
    CHECK(graphs.back().history[0] < 0 && graphs.back().history[1] == 5.);
    sampleCpuGraphs(graphs, std::array{10., -1.}, 2);
    CHECK(graphs.size() == 2 && graphs[1].label == "CORE 2" && graphs[1].history[2] < 0);
    sampleCpuGraphs(graphs, {}, 3);
    CHECK(graphs.empty());
    Assets a(argv[1]);
    for (const char *file : {"rajdhani_medium.ttf", "rajdhani_light.ttf", "fira_mono.ttf", "fira_code.ttf",
                             "OFL-Rajdhani.txt", "OFL-Fira.txt", "OFL-FiraCode.txt"})
        CHECK(fs::file_size(a.root / "fonts" / file) > 0);
    CHECK(a.themes.size() == 21 && a.layouts.size() == 19 && !a.globe.empty());
    for (auto &[_, kb] : a.layouts) {
        CHECK(kb.size() == 5);
        for (auto &row : kb)
            CHECK(!row.empty());
    }
    CHECK(a.layouts.at("en-US")[0][0].get("cmd") == "\033" && a.themes.at("tron").accent == 0xaacfd1);
    std::cout << "Screen checks, " << a.themes.size() << " themes, " << a.layouts.size()
              << " keyboard layouts passed\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
