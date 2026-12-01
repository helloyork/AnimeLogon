// How often what moves on its own is drawn under the frame rate caps (settings.h): a wallpaper
// video's new frames under the wallpaper's cap, what components draw moving on their own (easing,
// transitions, <animate>, animated images, scrolling words, spectra) under the components'.
//
// The two are kept apart. The players are asked for their frame at the real time on every tick, so
// they keep decoding, but between the steps of 1/cap of the wallpaper's cap the picture is held
// (player.h FrameAt `hold`): the screen drawn in between for a component, a clock's minute or
// anything else shows the video frame it showed. A video faster than the cap moves on once a step,
// to the newest frame due; one slower than it moves on as each frame comes. Components are drawn
// once a step of their own cap while any of them moves. The cap `still` is not handled here: the
// wallpaper's clock is held instead, so no new frame comes, and a component that holds still does
// not move.
#pragma once

#include <cmath>

namespace videocap {

inline long long Step(int fps, double t) { return (long long)std::floor(t * fps); }

// When a video may move on to a newer frame.
class VideoPace {
public:
    // Whether it may this tick: `fps` the wallpaper's cap now (0 or less for none), `t` the video's
    // clock. Once its clock is into a new step since a newer frame last went on show.
    bool Open(int fps, double t) const { return fps <= 0 || Step(fps, t) != step_; }
    // A newer frame went on show at `t`: the next one waits for the step after.
    void Shown(int fps, double t) {
        if (fps > 0) step_ = Step(fps, t);
    }

private:
    long long step_ = -1;
};

// When the screen is drawn for components that move on their own.
class Gate {
public:
    // Once a tick: `fps` the fastest cap among the components that move (0 or less for none), `t` a
    // clock that always runs, `moving` whether any of them moved. Whether the screen is to be drawn
    // now for them.
    bool Due(int fps, double t, bool moving) {
        if (fps <= 0) {
            waiting_ = false;
            return moving;
        }
        waiting_ = waiting_ || moving;
        return waiting_ && Step(fps, t) != step_;
    }

    // The screen was drawn at `t`, for them or for anything else: the components went with it as
    // they were, and what moves next waits for the step after.
    void Drawn(int fps, double t) {
        if (fps > 0) step_ = Step(fps, t);
        waiting_ = false;
    }

private:
    long long step_ = -1;
    bool waiting_ = false;
};

}  // namespace videocap
