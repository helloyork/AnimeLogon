// When a still is drawn for a theme's changed settings (scenestills.h, pluginstills.h, webstills.h).
// Each starts a program that loads the whole wallpaper -- seconds of work, on the graphics card the
// person's desktop is drawn on -- and somebody trying out a theme's settings changes them every few
// seconds, with the theme page's own preview drawing beside it. A change on its own is drawn at once;
// one that follows another waits until the settings have been left alone. No threads or windows here,
// so it is tested directly.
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

}  // namespace stillpace
