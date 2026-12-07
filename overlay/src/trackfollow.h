// The picture's clock while it follows a sound track.
//
// How much of the track has played is known only as the sound is put together, some ten milliseconds
// at a time: read once for each of the display's frames it stands still for one and jumps for the
// next, and a 60 fps video picked by it skips and repeats frames on a 60 Hz display. So the picture
// goes by its own clock, which runs evenly, and is held to within one such step behind the track: it
// keeps to the sound however long both run, and stands still when the track does.
#pragma once

#include <algorithm>

namespace trackfollow {

// How far behind the track's position, as last told, the picture may be: more than one step of it,
// so that a step which comes late moves nothing.
constexpr double kWithin = 0.02;

class Follow {
public:
    // Once a turn: `own` the picture's own clock, `track` the track's position, in seconds. The
    // picture's time now.
    double At(double own, double track) {
        const double t = std::clamp(own + ahead_, track - kWithin, track);
        ahead_ = t - own;
        return std::max(t, 0.0);
    }
    // No track is followed: the picture's own clock it is again.
    void Let() { ahead_ = 0.0; }

private:
    double ahead_ = 0.0;  // of the picture's own clock
};

}  // namespace trackfollow
