#pragma once
// The trial of a scene's automatic quality: a few of its frames timed when it is imported, or before it is first drawn
// where that was not done. What it finds is where the quality starts, and is kept with the scene.
#include <algorithm>
#include <cmath>
#include <functional>

namespace animelogon::scene {

// `milliseconds` a frame, the 95th percentile of those timed last; `fps` 60 lets the person's limit decide, 30 holds it
// at 30, and 0 shows the still picture.
struct Trial {
    float milliseconds = 0, scale = 1, fps = 60;
};

// `time` draws and times so many frames of the scene at a scale and gives their 95th percentile; false to stop.
// A frame over 8 ms holds the scene at 30 frames a second; over 16 ms lowers the scale until it is not, and at half the
// scale gives it up. Frames that take that long may be the PC's doing, busy for a moment with something else, rather
// than the scene's, whose quality would be kept down for good: they are timed again a little later (`wait`) and the
// shorter time counts.
inline bool RunTrial(const std::function<bool(float scale, int frames, float *milliseconds)> &time, const std::function<void()> &wait, Trial *out) {
    const auto timed = [&](int frames, float most) {
        if (!time(out->scale, frames, &out->milliseconds)) return false;
        if (out->milliseconds <= most) return true;
        wait();
        float again = 0;
        if (!time(out->scale, frames, &again)) return false;
        out->milliseconds = std::min(out->milliseconds, again);
        return true;
    };
    if (!timed(32, 8)) return false;
    if (out->milliseconds > 8) out->fps = 30;
    if (out->milliseconds > 16) out->scale = std::max(.5f, std::sqrt(16 / out->milliseconds));
    while (out->scale < 1) {
        if (!timed(16, 16)) return false;
        if (out->milliseconds <= 16) break;
        if (out->scale <= .5f) {
            out->fps = 0;
            break;
        }
        out->scale = std::max(.5f, std::min(out->scale * .8f, out->scale * std::sqrt(16 / out->milliseconds)));
    }
    return true;
}

}  // namespace animelogon::scene
