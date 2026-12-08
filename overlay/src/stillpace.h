// When a still is drawn for a theme's changed settings (scenestills.h, pluginstills.h, webstills.h).
// Each starts a program that loads the whole wallpaper -- seconds of work, on the graphics card the
// person's desktop is drawn on -- and somebody trying out a theme's settings changes them every few
// seconds, with the theme page's own preview drawing beside it. A change on its own is drawn at once;
// one that follows another waits until the settings have been left alone. None is begun while the
// display is dark, whatever it is for (Display). No threads or windows here, so it is tested directly.
#pragma once

#include <windows.h>

#include <algorithm>
#include <string>

namespace stillpace {

class Pace {
public:
    // A still wanted within this long of the change before it, or of the last one begun, is one of a run
    // of changes...
    static constexpr ULONGLONG kRunMs = 60000;
    // ...and is begun once it has been the one wanted for this long.
    static constexpr ULONGLONG kSettleMs = 10000;

    // Whether to begin `still` (its path, which its values name) now; counted as begun when so.
    bool Due(const std::wstring &still, ULONGLONG now) {
        if (still != wanted_) {
            run_ = begun_ && now - (std::max)(since_, begunAt_) < kRunMs;
            wanted_ = still;
            since_ = now;
        }
        if (run_ && now - since_ < kSettleMs) return false;
        begun_ = true;
        begunAt_ = now;
        return true;
    }

private:
    std::wstring wanted_;
    ULONGLONG since_ = 0, begunAt_ = 0;
    bool begun_ = false, run_ = false;
};

// Whether the display lets a still be begun. With the display dark nobody is about to see one, and
// drawing it would only wake the graphics card, on a laptop with its lid closed time and again. Nor is
// one begun as the display comes back on: the card is leaving its low-power state then, with the desktop
// to draw. A lock in the meantime comes up on the still there is.
class Display {
public:
    static constexpr ULONGLONG kLitMs = 20000;

    // The display as it is now, once a turn.
    void Seen(bool lit, ULONGLONG now) {
        if (lit && !lit_) {
            litAt_ = now;
            settling_ = true;
        }
        lit_ = lit;
    }
    // On, and for kLitMs if it has been dark.
    bool Ready(ULONGLONG now) {
        if (settling_ && now - litAt_ >= kLitMs) settling_ = false;
        return lit_ && !settling_;
    }

private:
    bool lit_ = true, settling_ = false;
    ULONGLONG litAt_ = 0;
};

}  // namespace stillpace
