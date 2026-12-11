// Telling a wallpaper that stopped from a machine that did. A scene that shows no new frame for two
// seconds, or a plugin's engine for five, is stopped and counted as a failed lock (wallhealth.h). But
// when the whole machine stops for a few seconds -- a virtual machine's host taking a screenshot of a
// screen the size of a wall, firmware or a graphics driver holding every thread -- nothing draws and
// nothing looks: the lock screen's loop, which turns several times a second whether or not anything is
// drawn, next turns only when the machine is back, and finds that seconds went by since the turn before.
// That time is no wallpaper's doing. As the watchdog does after such a gap (watchdog.h), the count of
// time without a frame starts again from the turn after it.
//
// No threads and no clock of its own, so it is tested directly.
#pragma once

#include <windows.h>

namespace stallclock {

// The longest a turn of the lock screen's loop takes on a machine that runs: it waits a frame of the
// compositor's, at most a quarter of a second with the display off, and then does its work. A gap
// four times that between two turns is the machine, or at least this process, stopped in between.
constexpr ULONGLONG kAwayMs = 1000;

class Looks {
public:
    // A look at `now`, while what is looked at is expected to show new frames. True when it came
    // more than kAwayMs after the one before: whatever went without a frame meanwhile starts its
    // count again from `now`. `gapMs` (if given) then says how long the gap was, for the log.
    bool After(ULONGLONG now, ULONGLONG *gapMs = nullptr) {
        const bool away = last_ != 0 && now > last_ && now - last_ > kAwayMs;
        if (away && gapMs) *gapMs = now - last_;
        last_ = now;
        return away;
    }
    // Nothing is expected meanwhile (the display is dark, the wallpaper held still, the screen not
    // up): the next look is not measured against this one.
    void Forget() { last_ = 0; }

private:
    ULONGLONG last_ = 0;
};

}  // namespace stallclock
