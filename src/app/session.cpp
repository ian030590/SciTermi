#include "session.h"
namespace sci {
Session::Session(const Launch &launch, int history, const std::function<void()> &wake)
    : screen(launch.cols, launch.rows, history), directory(launch.cwd) {
    auto child = Pty::open(
        launch,
        [this, wake](auto bytes) {
            {
                std::lock_guard guard(mutex);
                screen.feed(bytes);
                flushReplies();
            }
            if (!dirty.exchange(true))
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
    selected = false;
    pty->write(s);
}
void Session::fit(int w, int h) {
    {
        std::lock_guard guard(mutex);
        if (screen.cols() == w && screen.rows() == h)
            return;
        screen.resize(w, h);
        selected = false;
    }
    pty->resize(w, h);
}
} // namespace sci
