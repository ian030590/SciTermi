#include "app/config.h"
#include "audio/output_sound.h"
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
static void testOutputSound() {
    using namespace std::chrono_literals;
    SoundTime start{}, now = start;
    TabOutputSound tab(start);
    OutputSoundGate gate;
    auto play = [&](bool printable, bool focused = true, bool alternate = false) {
        tab.output(now, printable, alternate);
        return gate.shouldPlay(tab.take(), "smart", focused ? std::optional{start} : std::nullopt, now);
    };
    tab.submitted(now);
    int sounds = 0;
    for (int i = 0; i < 100; ++i) {
        now += 100ms;
        sounds += play(true);
    }
    CHECK(sounds == 1);
    now += 2s;
    CHECK(play(true));
    now += 2s;
    CHECK(!play(true, false));
    now += 100ms;
    CHECK(!play(true));
    now += 1500ms;
    CHECK(!play(false));
    tab.submitted(now);
    now += 2s;
    CHECK(play(false));
    now += 10ms;
    tab.submitted(now);
    CHECK(!play(true));
    now += 500ms;
    CHECK(!play(true));
    tab.submitted(now);
    now += 2001ms;
    CHECK(!play(false));
    now += 1500ms;
    CHECK(play(true, true, true));
    now += 3s;
    CHECK(!play(true, true, true));
    now += 2s;
    tab.output(now, true, false);
    CHECK(!gate.shouldPlay(tab.take(), "smart", now + 1ms, now + 1ms));
    tab.output(now, false, false);
    auto events = tab.take();
    CHECK(!gate.shouldPlay(events, "off", start, now));
    CHECK(gate.shouldPlay(events, "always", std::nullopt, now));
    CHECK(!gate.shouldPlay(tab.take(), "always", start, now + 1s));
    TabOutputSound other(now);
    other.submitted(now);
    other.output(now, true, false);
    CHECK(!gate.shouldPlay(other.take(), "smart", start, now));
    now += 2s;
    other.output(now, false, false);
    CHECK(!gate.shouldPlay(other.take(), "smart", start, now));
    now += 1ms;
    other.output(now, true, false);
    CHECK(!gate.shouldPlay(other.take(), "smart", start, now));
    now += 1500ms;
    other.output(now, false, false, true);
    CHECK(!gate.shouldPlay(other.take(), "smart", start, now));
    now += 1ms;
    other.output(now, true, false);
    CHECK(gate.shouldPlay(other.take(), "smart", start, now));

    Screen screen;
    CHECK(!screen.feed("\033[?25l\r\n\033[3;"));
    CHECK(!screen.feed("4H\033]2;spinner"));
    CHECK(!screen.feed(" title\a\033Pignored text\033\\"));
    CHECK(!screen.feed("\xe4\xb8") && screen.incompleteSequence());
    CHECK(screen.feed("\xad") && !screen.incompleteSequence());
    CHECK(screen.feed("\033[1Gworking"));
}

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

static void testUnicodeCells() {
    Screen s(10, 3);
    s.feed("中文測試");
    CHECK(s.x == 8 && s.text(0, 0, 8) == "中文測試");
    CHECK(s.text(0, 1, 2) == "中");
    for (int i = 1; i < 8; i += 2)
        CHECK(s.row(0)[i].ch == 0);
    s.feed("\033[1;2HX");
    CHECK(s.x == 2 && s.text(0, 0, 8) == " X文測試");
    s.feed("\033[1;10H日");
    CHECK(s.x == 2 && s.y == 1 && s.text(1, 0, 2) == "日");
    s.feed("e\u0301\u0327");
    CHECK(s.x == 3 && s.text(1, 2, 3) == "e\u0301\u0327");
    s.feed("本\U000e0100");
    CHECK(s.x == 5 && s.text(1, 3, 5) == "本\U000e0100");
    s.feed("\033[2;2H\033[X");
    CHECK(s.text(1, 0, 3) == "  e\u0301\u0327");
    s.feed("\033[2;1H\033[@");
    CHECK(s.text(1, 3, 6) == "e\u0301\u0327本\U000e0100");
    s.feed("\033[2;5H\033[P");
    CHECK(s.text(1, 3, 6) == "e\u0301\u0327  ");
    s.feed("\033[H中文\033[1;2H\033[@");
    CHECK(s.text(0, 0, 5) == "   文");
    s.feed("\033[H中文\033[2D\033[X");
    CHECK(s.text(0, 0, 4) == "中  ");
    s.feed("\033[H中");
    s.resize(1, 3);
    CHECK(s.text(0, 0, 1) == " ");
    Screen edge(4, 1);
    edge.feed("abc日");
    CHECK(edge.x == 2 && edge.text(0, 0, 2) == "日");
    edge.feed("\033[?7l\r1234\u0301");
    CHECK(edge.text(0, 0, 4) == "1234\u0301");
    edge.feed("\rAB中\r\n");
    edge.resize(3, 1);
    CHECK(edge.text(0, 0, 3, 1) == "AB ");
    CHECK(cellWidth(0xf880) == 1);
    CHECK(cellWidth(0x1161) == 0 && cellWidth(0xd7cb) == 0 && cellWidth(0x200d) == 0);
    CHECK(!visibleMark(0x200d) && !visibleMark(0xe0100) && visibleMark(0x0301));
    CHECK(cellWidth(0x20dd) == 0 && cellWidth(0x20000) == 2 && cellWidth(0xff76) == 1);
}

#ifdef _WIN32
void testWindowsHandoff();
#endif
int main(int argc, char **argv) try {
    CHECK(argc == 2);
#ifdef _WIN32
    testWindowsHandoff();
#endif
    testWindowsArguments();
    testOutputSound();
    testUnicodeCells();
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
    Row captured;
    captured.copyPrefix(compact.row(0, 1), visible.size());
    CHECK(captured.size() == 2 && captured[1].attr.bg == (direct | 0xffffff));
    CHECK(rowText(captured, 0, 4) == "X\xcc\x81\xef\xb8\x8f   ");
    CHECK(compact.rowContent(0, 0).size() == 1 && compact.rowContent(1, 0).empty());
    CHECK(rowText(captured, 3, 5) == "  ");
    CHECK(compact.row(0, 1).size() == 2 && compact.row(0, 1).marksAt(0) == U"\u0301\ufe0f");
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
    CHECK(fs::is_regular_file(file) && config.scrollback == 5000 && config.stdoutSound == "smart");
    CHECK(Json::object().get<Settings>().stdoutSound == "smart");
    config.stdoutSound = "off";
    config.shellArgs = {"one argument", "two"};
    config.fps = 12;
    config.idleFps = 40;
    config.save(file);
    auto saved = Settings::load(file);
    CHECK(saved.shellArgs == config.shellArgs && saved.idleFps == 12 && saved.stdoutSound == "off");
    saved.stdoutSound = "invalid";
    saved.validate();
    CHECK(saved.stdoutSound == "smart");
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
