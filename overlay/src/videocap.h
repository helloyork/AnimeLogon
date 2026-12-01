// How often what moves on its own is drawn under the frame rate cap (settings.h, `render_fps` and
// the like): a wallpaper video's new frames, a spectrum's bands and colours, a component's easing,
// transitions, <animate> and scrolling words.
//
// The players are asked for their frame at the real time on every tick, so they keep decoding on
// and the frame they give is the one due; only the drawing is held back. The screen is drawn for
// them once the clock is into a new step of 1/cap since it was last drawn. One that moves between
// waits for that step, and a later one stands in for it, so a video faster than the cap is drawn at
// the cap and one slower than it has every frame drawn. They all share the steps: drawn on their
// own clocks, a component and a video would each take the other's newest picture with it, and
// together pass the cap. The cap `still` is not handled here: the video's clock is held instead,
// so no new frame comes, and components do not move on their own.
#pragma once

#include <cmath>

namespace videocap {

class Gate {
public:
    // The clock the steps are counted on: the video's own while it runs, so a video at the cap has
    // each of its frames in a step of its own; while the wallpaper is held still, `wall`, a clock
    // that always runs, so the components still move at the cap.
    static double Clock(bool wallpaperHeld, double video, double wall) { return wallpaperHeld ? wall : video; }

    // Once a tick, after the players were asked: `fps` the cap now (0 or less for none), `t` the
    // clock (Clock), `fresh` whether a new video frame came on any display or a component moved,
    // `first` whether a new frame came on the first display. Whether the screen is to be drawn now
    // for what moves on its own.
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

    // The screen was drawn at `t`, for what moves on its own or for anything else: the newest video
    // frames and the components as they are went with it, and what moves next waits for the step
    // after. Whether a new frame on the first display was among them, which the overlay counts.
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
