// The agent's rules for a theme's greeting (greeting.h), kept free of Windows calls so the tests can
// drive them: when the signed-in person has reached their desktop, which theme's greeting that is, and
// what it remembers of earlier draws so that no sound comes twice in a row (animelogon/draw.h).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace app::arrival {

constexpr uint64_t kTicksPerSecond = 10'000'000;
// A sign-in counts as reaching the desktop when the agent first looks this soon after it: the service
// starts the agent a few seconds after the sign-in, but never minutes later unless it restarted.
constexpr uint64_t kFreshSignIn = 120 * kTicksPerSecond;
// How far the agent's view of when a lock began, and the clock, may be off.
constexpr uint64_t kSlack = 10 * kTicksPerSecond;

enum class Reached { No, Unlocked, SignedIn };

// Fed the session's state at every look; says when the desktop was just reached: every time the
// session unlocks, and at the first look if the session is unlocked and was signed in to only now.
class Rule {
public:
    // `locked`: the session's logon screen is up. `now` and `signedInAt`: UTC FILETIME ticks.
    Reached Look(bool locked, uint64_t now, uint64_t signedInAt) {
        if (locked && !wasLocked_) lockedAt_ = now;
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
    // When the lock just ended began, as first seen; 0 when none was seen.
    uint64_t lockedAt() const { return lockedAt_; }

private:
    bool first_ = true;
    bool wasLocked_ = false;
    uint64_t lockedAt_ = 0;
};

// Whether the logon screen shown.ini names (its session and when it was covered) is the one the
// person just came from: this session's, covered after the lock began (unlocking), or before the
// sign-in and since the machine started (signing in). Otherwise the greeting is the theme the logon
// screen shows now.
inline bool CameFrom(Reached how, uint32_t shownSession, uint64_t shownAt, uint32_t session, uint64_t lockedAt,
                     uint64_t signedInAt, uint64_t startedAt) {
    if (shownSession != session || !shownAt) return false;
    if (how == Reached::Unlocked) return lockedAt && shownAt + kSlack >= lockedAt;
    return shownAt >= startedAt && shownAt <= signedInAt + kSlack;
}

// What the agent remembers of each theme's draws, kept beside agent.log so that a restart neither
// repeats a sound nor greets twice for one sign-in. One line a theme, "<theme>|<last>|<bag>", the bag
// comma-separated, and "signed-in|<ticks>" for the sign-in greeted last.
struct Memory {
    struct Draws {
        std::wstring last;
        std::vector<std::wstring> bag;
    };
    std::map<std::wstring, Draws> themes;
    uint64_t signedIn = 0;

    static constexpr size_t kMaxThemes = 256;

    std::wstring Serialize() const {
        std::wstring out = L"signed-in|" + std::to_wstring(signedIn) + L"\n";
        for (const auto &[theme, d] : themes) {
            std::wstring bag;
            for (const std::wstring &b : d.bag) bag += (bag.empty() ? L"" : L",") + b;
            out += theme + L"|" + d.last + L"|" + bag + L"\n";
        }
        return out;
    }
    // Lines out of shape are skipped: losing what was remembered only risks one repeat.
    static Memory Parse(const std::wstring &text) {
        Memory m;
        for (size_t at = 0; at < text.size();) {
            size_t end = text.find(L'\n', at);
            if (end == std::wstring::npos) end = text.size();
            std::wstring line = text.substr(at, end - at);
            at = end + 1;
            if (!line.empty() && line.back() == L'\r') line.pop_back();
            const size_t a = line.find(L'|');
            if (a == std::wstring::npos || a == 0) continue;
            const std::wstring key = line.substr(0, a);
            if (key == L"signed-in") {
                m.signedIn = wcstoull(line.c_str() + a + 1, nullptr, 10);
                continue;
            }
            const size_t b = line.find(L'|', a + 1);
            if (b == std::wstring::npos || m.themes.size() >= kMaxThemes || key.size() > 16) continue;
            Draws d;
            d.last = line.substr(a + 1, b - a - 1);
            const std::wstring bag = line.substr(b + 1);
            for (size_t i = 0; i < bag.size();) {
                size_t comma = bag.find(L',', i);
                if (comma == std::wstring::npos) comma = bag.size();
                if (comma > i) d.bag.push_back(bag.substr(i, comma - i));
                i = comma + 1;
            }
            m.themes[key] = std::move(d);
        }
        return m;
    }
};

}  // namespace app::arrival
