#pragma once
#include "audio/output_sound.h"
#include "term/pty.h"
#include "term/screen.h"
#include <atomic>
#include <mutex>
#include <utility>

namespace sci {
struct TerminalSnapshot {
    std::vector<Row> rows;
    std::string title;
    int cols = 0, x = 0, y = 0, offset = 0, mouseMode = 0;
    bool cursor = false, cursorBlink = false, sgrMouse = false;
    // Selection belongs to the displayed rows. Both endpoints are (row, column).
    std::pair<int, int> anchor{}, focus{};
    bool selected() const { return anchor != focus; }
    void clearSelection() { anchor = focus; }
};

struct Session {
    explicit Session(const Launch &, int scrollback, const std::function<void()> &wake);
    ~Session();
    void send(std::string_view);
    void fit(int cols, int rows);
    void snapshot(int wheelLines, bool localMouse);
    OutputEvents takeOutputEvents();
    double floodRemaining() const;
    TerminalSnapshot view;
    std::mutex mutex;
    Screen screen;
    std::atomic_bool dirty = true, ended = false;
    std::filesystem::path directory;
    uint64_t seenScroll = 0;
    int offset = 0, fileOffset = 0;
    bool dragging = false, mouseCaptured = false;
    std::unique_ptr<Pty> pty;

  private:
    TabOutputSound outputSound{SoundClock::now()};
    bool snapshotDirty = true;
    std::atomic<int64_t> floodUntilMs{0};
    void flushReplies();
};
} // namespace sci
