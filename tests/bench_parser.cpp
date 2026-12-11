#include "term/screen.h"
#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>

int main() {
    constexpr int count = 3'000'000, history = 5000, width = 160, height = 45;
    std::string stream;
    stream.reserve(26'000'000);
    for (int n = 1; n <= count; ++n) {
        char digits[16];
        auto end = std::to_chars(digits, digits + sizeof(digits), n).ptr;
        stream.append(digits, end);
        stream += "\r\n";  // PTY output processing expands seq's newline.
    }
    sci::Screen screen(width, height, history);
    auto start = std::chrono::steady_clock::now();
    for (size_t at = 0; at < stream.size(); at += 16384)
        screen.feed(std::string_view(stream).substr(at, 16384));
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    size_t retained = screen.historyCellBytes();
    std::cout << std::fixed << std::setprecision(3) << stream.size() << " bytes / " << seconds << " s = "
              << stream.size() / seconds / 1e6 << " MB/s, " << retained << " history cell bytes, "
              << sizeof(sci::Cell) << " bytes/cell\n";
    bool content = screen.historySize() == history && screen.text(height - 2, 0, 7) == "3000000" &&
                   screen.text(0, 0, 7, history) == std::to_string(count - height - history + 2);
    return content && seconds <= 3 && retained <= history * 7 * 12 ? 0 : 1;
}
