#pragma once
#include <chrono>
#include <optional>
#include <string_view>
#include <utility>

namespace sci {
using SoundClock = std::chrono::steady_clock;
using SoundTime = SoundClock::time_point;

struct OutputEvents {
    bool any = false;
    std::optional<SoundTime> smart;
};

class TabOutputSound {
    SoundTime lastOutput;
    std::optional<SoundTime> submission;
    OutputEvents pending;
    bool alternatePainted = false;
    bool quietPrefix = false;

  public:
    explicit TabOutputSound(SoundTime opened) : lastOutput(opened) {}
    void submitted(SoundTime now) { submission = now; }
    void output(SoundTime now, bool printable, bool alternate, bool incomplete = false) {
        using namespace std::chrono_literals;
        if (!alternate)
            alternatePainted = false;
        // A PTY read can end inside the escape prefix or UTF-8 character that starts a burst.
        bool quiet = quietPrefix || now - lastOutput >= 1500ms;
        bool response = submission && now - *submission <= 2s;
        if (response || (printable && quiet && !alternatePainted))
            pending.smart = now;
        quietPrefix = quiet && incomplete && !printable && !response;
        alternatePainted |= alternate && printable;
        submission.reset();
        pending.any = true;
        lastOutput = now;
    }
    OutputEvents take() { return std::exchange(pending, {}); }
};

class OutputSoundGate {
    std::optional<SoundTime> lastPlayed;

  public:
    bool shouldPlay(const OutputEvents &events, std::string_view mode,
                    std::optional<SoundTime> focusedSince, SoundTime now) {
        using namespace std::chrono_literals;
        if (!events.any || mode == "off")
            return false;
        bool smart = mode != "always";
        if (smart && (!events.smart || !focusedSince || *events.smart < *focusedSince))
            return false;
        if (lastPlayed && now - *lastPlayed < (smart ? 500ms : 180ms))
            return false;
        lastPlayed = now;
        return true;
    }
};
} // namespace sci
