// When the lock screen may show another theme while it is up: a time period of the rotation has begun or
// ended (rotation::TurnPeriod), and its theme takes the place of the one before on the screen itself.
//
// Nobody asked for it at that moment, so it waits until it is in nobody's way:
// - It is only for a screen somebody is signed in behind. Their agent changes the picture behind the
//   password box with it (bake.h); before anybody has signed in nothing can, and the two would differ.
// - A screen that was woken stays as it is, and so does the password screen after it. One that is covered
//   again (passwordreturn.h) changes then.
// - On a lit display nobody may be using the mouse, the keyboard or the screen, or holding anything on it,
//   and the screen is to have been up for a moment: the theme it came up with comes in first. A dark one
//   changes in the dark.
// - What somebody did on a component may live nowhere but in its script: a timer they started, a card they
//   turned. The scripts of the theme that goes end with it, so after a press on a component with a script
//   the screen is left as it is for an hour. A session unlocked meanwhile moves on at its desktop.
// - A button waiting for its component's backend gets its answer first.
#pragma once

#include <cstdint>
#include <optional>

namespace lockedturn {

constexpr uint32_t kQuietMs = 3000;
constexpr uint64_t kTouchedMs = 60 * 60 * 1000;
// What was made ready for another theme is let go of after this long without a moment to show it.
constexpr uint64_t kReadyMs = 60 * 1000;

struct Input {
    bool locked = false;   // somebody is signed in, and the session is locked
    bool woke = false;     // the screen is giving way to the password screen, or is gone
    bool busy = false;     // the displays are changing, the machine is going down, a still is being written
    bool lit = true;       // the display is on
    uint32_t idleMs = 0;   // since the last input of any kind (GetLastInputInfo)
    uint64_t upMs = 0;     // since the screen came up
    bool holding = false;  // a button, a slider or a web wallpaper is held down
    bool waiting = false;  // a button waits for its component's backend
    // Since a press last went to a component that has a script; none, when none has on this screen.
    std::optional<uint64_t> touchedMs;
};

inline bool May(const Input &in) {
    if (!in.locked || in.woke || in.busy || in.holding || in.waiting) return false;
    if (in.lit && (in.idleMs < kQuietMs || in.upMs < kQuietMs)) return false;
    return !in.touchedMs || *in.touchedMs >= kTouchedMs;
}

}  // namespace lockedturn
