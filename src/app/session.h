#pragma once
#include "term/pty.h"
#include "term/screen.h"
#include <atomic>
#include <mutex>

namespace sci {
struct Session {
    explicit Session(const Launch &, int scrollback, const std::function<void()> &wake);
    ~Session();
    void send(std::string_view);
    void fit(int cols, int rows);
    std::mutex mutex;
    Screen screen;
    std::atomic_bool dirty = true, ended = false;
    std::filesystem::path directory;
    uint64_t seenScroll = 0;
    int offset = 0, fileOffset = 0;
    bool selected = false, dragging = false, mouseCaptured = false;
    int anchorX = 0, anchorY = 0, focusX = 0, focusY = 0;
    std::unique_ptr<Pty> pty;

  private:
    void flushReplies();
};
} // namespace sci
