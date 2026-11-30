// How often a wallpaper video's new frames are drawn under the frame rate cap (settings.h,
// `render_fps` and the like).
//
// The players are asked for their frame at the real time on every tick, so they keep decoding on
// and the frame they give is the one due; only the drawing is held back. A new frame is drawn once
// the video's clock is into a new step of 1/cap since the screen was last drawn. One that comes
// between waits for that step, and a later one stands in for it, so a video faster than the cap is
// drawn at the cap and one slower than it has every frame drawn. The cap `still` is not handled
// here: the video's clock is held instead, so no new frame comes.
#pragma once

#include <cmath>

namespace videocap {

class Gate {
public:
    // Once a tick, after the players were asked: `fps` the cap now (0 or less for none), `t` the
    // video's clock, `fresh` whether a new frame came on any display, `first` on the first one.
    // Whether the new video frames are to be drawn now.
    bool Due(int fps, double t, bool fresh, bool first) {
        if (fps <= 0) {
            waiting_ = false;
            firstWaiting_ = first;
            return fresh;
        }
        waiting_ = waiting_ || fresh;
        firstWaiting_ = firstWaiting_ || first;
        return waiting_ && Step(fps, t) != step_;
    }

    // The screen was drawn at `t`, for the video or for anything else: the newest video frames went
    // with it, and the next one waits for the step after. Whether a new frame on the first display
    // was among them, which the overlay counts.
    bool Drawn(int fps, double t) {
        const bool first = firstWaiting_;
        if (fps > 0) step_ = Step(fps, t);
        waiting_ = firstWaiting_ = false;
        return first;
    }

private:
    static long long Step(int fps, double t) { return (long long)std::floor(t * fps); }

    long long step_ = -1;
    bool waiting_ = false, firstWaiting_ = false;
};

}  // namespace videocap
