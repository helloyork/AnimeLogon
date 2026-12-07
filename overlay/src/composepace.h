// When the compositor's next frame begins, which the screen's loop turns by: it wakes just after
// each one, so the picture it draws is ready for the one after.
#pragma once

#include <cmath>

namespace composepace {

// Seconds until the compositor begins its next frame. `estimate` is how far off DirectComposition
// puts its next frame (DCOMPOSITION_FRAME_STATISTICS::nextEstimatedFrameTime), `frame` how long one
// frame lasts.
//
// The estimate is when the frame put together next will have been composed, not when it begins: from
// just after one frame begins it is nearly two frames off. Slept through as it stands it is reached
// only every other frame, and a loop that turns by it shows half of what the display can. The
// frames are evenly spaced, so the next one to begin is what is left over of whole frames.
inline double UntilNext(double estimate, double frame) {
    if (!(frame > 0.0) || !(estimate > 0.0)) return estimate;
    const double left = std::fmod(estimate, frame);
    return left > 0.0 ? left : frame;
}

}  // namespace composepace
