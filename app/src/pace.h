// How pictures that follow one another reached the page: a wallpaper's frames, a panel's. The log says it once
// they have ended, so that a preview that showed few of them tells where the time went.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "animelogon/log.h"

namespace app {

class Pace {
public:
    explicit Pace(std::wstring what) : what_(std::move(what)) {}
    Pace(const Pace &) = delete;
    Pace &operator=(const Pace &) = delete;
    ~Pace() {
        // A few say nothing: a stage being resized begins again with each size.
        if (count_ < kSaid || between_ <= 0) return;
        ALOG(L"preview: %s: %u frames, the last %ux%u, %.1f a second; each %.1f ms to make, answered %.1f ms after it was asked for (%.0f at most)",
             what_.c_str(), count_, width_, height_, gaps_ * 1000 / between_, made_ / count_, waited_ / count_, longest_);
    }

    // Whether the last were of this size: those of another are told of by themselves.
    bool Of(UINT width, UINT height) const { return !count_ || (width_ == width && height_ == height); }

    // The performance counter, in milliseconds.
    static double Now() {
        static const double frequency = [] {
            LARGE_INTEGER f{};
            QueryPerformanceFrequency(&f);
            return f.QuadPart / 1000.0;
        }();
        LARGE_INTEGER c{};
        QueryPerformanceCounter(&c);
        return c.QuadPart / frequency;
    }
    // For what is drawn in steps of a `rate`-th of a second of that counter: in how many milliseconds after `asked` the
    // next step has just begun, as seen at `now`. Asked for a step's length after the last instead, one would now and
    // then be asked for within the same step, show nothing new and leave a step out.
    static int Next(double asked, double now, int rate) {
        const double step = 1000.0 / rate;
        return (int)std::ceil((std::floor(now / step) + 1) * step - asked) + 1;
    }
    // One was sent, asked for at `asked` (Now), and took `made` milliseconds off the window's thread.
    void Frame(UINT width, UINT height, double asked, double made) {
        const double now = Now();
        // Longer apart than this nothing moved, or nothing was asked for.
        if (count_ && now - last_ < 1000) between_ += now - last_, ++gaps_;
        last_ = now;
        ++count_;
        width_ = width, height_ = height;
        made_ += made;
        waited_ += now - asked;
        longest_ = std::max(longest_, now - asked);
    }

private:
    static constexpr unsigned kSaid = 60;
    std::wstring what_;
    unsigned count_ = 0, gaps_ = 0;
    UINT width_ = 0, height_ = 0;
    double last_ = 0, between_ = 0, made_ = 0, waited_ = 0, longest_ = 0;
};

}  // namespace app
