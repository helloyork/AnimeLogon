// When the signed-in person has reached their desktop from a logon screen, and whether that screen
// still has its greeting to play (greeting.h). Kept free of Windows calls so the tests can drive it.
#pragma once

#include <cstdint>

namespace app::arrival {

constexpr uint64_t kTicksPerSecond = 10'000'000;
// A sign-in counts as reaching the desktop when the agent first looks this soon after it: the service
// starts the agent a few seconds after the sign-in, but never minutes later unless it restarted.
constexpr uint64_t kFreshSignIn = 120 * kTicksPerSecond;
// How far ahead of the clock a logon screen may say it was covered (the clock may be set back).
constexpr uint64_t kClockSlack = 60 * kTicksPerSecond;

enum class Reached { No, Unlocked, SignedIn };

// Fed the session's state at every look; says when the desktop was just reached: once each time the
// session unlocks, and at the first look if the session is unlocked and was signed in to only now.
class Rule {
public:
    // `locked`: the session's logon screen is up. `now` and `signedInAt`: UTC FILETIME ticks.
    Reached Look(bool locked, uint64_t now, uint64_t signedInAt) {
        if (first_) {
            first_ = false;
            wasLocked_ = locked;
            return !locked && signedInAt && now >= signedInAt && now - signedInAt <= kFreshSignIn ? Reached::SignedIn
                                                                                                   : Reached::No;
        }
        const bool unlocked = wasLocked_ && !locked;
        wasLocked_ = locked;
        return unlocked ? Reached::Unlocked : Reached::No;
    }

private:
    bool first_ = true;
    bool wasLocked_ = false;
};

// Whether the logon screen shown.ini names (its session and when it was covered) is one to greet for
// now: this session's own, and covered after the screen greeted last (`greeted`, kept by the agent
// across its restarts), so that each logon screen greets at most once and a screen that was never
// covered greets with nothing.
inline bool Due(uint32_t shownSession, uint64_t shownAt, uint32_t session, uint64_t greeted, uint64_t now) {
    return shownSession == session && shownAt > greeted && shownAt <= now + kClockSlack;
}

}  // namespace app::arrival
