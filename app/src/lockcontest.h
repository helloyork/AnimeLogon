// When the agent sets the person's lock screen picture back after another program changed it
// (lockscreen.h Keeper). Some programs set their own picture again by themselves -- Wallpaper Engine's
// lock screen override does, a few seconds after each unlock -- and the screen may be locked again
// before a slow look would notice, showing their picture behind the credential screen. So it is set
// back as soon as it is seen; but a program that keeps setting its own is not fought every second:
// after kMost set-backs within kSpanMs, the next waits until kSpanMs / 2 after the last.
// No Windows calls, so it is tested directly.
#pragma once

#include <windows.h>

#include <deque>

namespace app::lockscreen {

class Contest {
public:
    static constexpr size_t kMost = 5;
    static constexpr ULONGLONG kSpanMs = 60000;

    // Whether the picture may be set back now.
    bool Allowed(ULONGLONG now) {
        Forget(now);
        return times_.size() < kMost || now - times_.back() >= kSpanMs / 2;
    }
    // It was set back at `now`.
    void SetBack(ULONGLONG now) {
        Forget(now);
        times_.push_back(now);
        while (times_.size() > kMost) times_.pop_front();
    }
    // A picture of its own was set (the overlay baked another): whatever went before does not count.
    void Reset() { times_.clear(); }

private:
    void Forget(ULONGLONG now) {
        while (!times_.empty() && now - times_.front() >= kSpanMs) times_.pop_front();
    }
    std::deque<ULONGLONG> times_;
};

}  // namespace app::lockscreen
