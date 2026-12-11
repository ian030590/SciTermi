#include "session.h"
#ifdef _WIN32
#include "handoff_win.h"
#endif
#include <algorithm>
#include <chrono>
namespace sci {
static int64_t monotonicMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
double Session::floodRemaining() const {
    const auto until = floodUntilMs.load(std::memory_order_relaxed);
    return until ? .001 * std::max<int64_t>(0, until - monotonicMs()) : 0.;
}
Session::Session(const Launch &launch, int history, const std::function<void()> &wake)
    : screen(launch.cols, launch.rows, history), directory(launch.cwd) {
#ifdef _WIN32
    if (launch.handoff)
        screen.title = std::move(launch.handoff->title);
#endif
    auto child = Pty::open(
        launch,
        [this, wake, batches = 0, lastProbe = int64_t{-1}](auto bytes) mutable {
            {
                std::lock_guard guard(mutex);
                auto now = SoundClock::now();
                bool printable = screen.feed(bytes);
                outputSound.output(now, printable, screen.alternate, screen.incompleteSequence());
                snapshotDirty = true;
                flushReplies();
            }
            bool firstInFrame = !dirty.load(std::memory_order_relaxed) && !dirty.exchange(true);
            // A ConPTY host can send frequent small screen updates even during a large flood.
            ++batches;
            if (firstInFrame || batches == 4) {
                const auto now = monotonicMs();
                const int windowMs = batches > 1 || bytes.size() >= 4096 ? 100 : 40;
                if (lastProbe >= 0 && now - lastProbe < windowMs)
                    floodUntilMs.store(now + 100, std::memory_order_relaxed);
                lastProbe = now;
                batches = 0;
            }
            if (firstInFrame)
                wake();
        },
        [this, wake] {
            ended = true;
            dirty = true;
            wake();
        });
    std::lock_guard guard(mutex);
    pty = std::move(child);
    flushReplies();
}
Session::~Session() {
    // Join the reader outside its screen lock.
    std::unique_ptr<Pty> child;
    {
        std::lock_guard guard(mutex);
        child = std::move(pty);
    }
}
void Session::flushReplies() {
    if (pty && !screen.replies.empty()) {
        pty->write(screen.replies);
        screen.replies.clear();
    }
}
void Session::send(std::string_view s) {
    if (ended)
        return;
    offset = 0;
    view.clearSelection();
    if (s.find_first_of("\r\n") != s.npos) {
        std::lock_guard guard(mutex);
        outputSound.submitted(SoundClock::now());
    }
    pty->write(s);
}
OutputEvents Session::takeOutputEvents() {
    std::lock_guard guard(mutex);
    return outputSound.take();
}
void Session::fit(int w, int h) {
    {
        std::lock_guard guard(mutex);
        if (screen.cols() == w && screen.rows() == h) {
#ifdef _WIN32
            // A handoff still needs its first measured size, even when it matches the default grid.
            if (!view.cols)
                pty->resize(w, h);
#endif
            return;
        }
        screen.resize(w, h);
        snapshotDirty = true;
        dragging = false;
        view.clearSelection();
    }
    pty->resize(w, h);
}
void Session::snapshot(int wheelLines, bool localMouse) {
    std::lock_guard guard(mutex);
    int history = screen.historySize();
    if (offset && screen.scrollSerial > seenScroll)
        offset += int(std::min<uint64_t>(screen.scrollSerial - seenScroll, history));
    seenScroll = screen.scrollSerial;
    offset = std::clamp(offset, 0, history);
    if (wheelLines && (localMouse || !screen.mouseMode)) {
        offset = std::clamp(offset + wheelLines, 0, history);
        view.clearSelection();
    }
    if (!snapshotDirty && offset == view.offset)
        return;
    view.rows.resize(screen.rows());
    for (int y = 0; y < screen.rows(); ++y) {
        auto cells = screen.rowContent(y, offset);
        view.rows[y].copyPrefix(screen.row(y, offset), cells.size());
    }
    view.cols = screen.cols();
    view.title = screen.title;
    view.x = screen.x;
    view.y = screen.y;
    view.cursor = screen.cursor;
    view.cursorBlink = screen.cursorBlink;
    view.sgrMouse = screen.sgrMouse;
    view.mouseMode = screen.mouseMode;
    view.offset = offset;
    snapshotDirty = false;
}
} // namespace sci
