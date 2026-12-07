// The picture keeping an even time while it follows a sound track whose position is told in steps
// (overlay/src/trackfollow.h).
#include "check.h"

#include <cmath>
#include <algorithm>

#include "trackfollow.h"

namespace {

// The track's position at `at`, as XAudio2 tells it: in steps of ten milliseconds, each a little late.
double Told(double at) { return std::floor((at - 0.0015 * (1.0 + std::sin(at * 977.0))) * 100.0) / 100.0; }

struct Shown {
    int frames = 0;         // the frames of a 60 fps video shown
    double uneven = 0.0;    // the most a turn's step differed from one of the display's frames
    double behind = 0.0;    // the most the picture was behind the track
};

// Half a minute on a 60 Hz display, the track running `drift` faster than the picture's own clock.
Shown Run(bool followed, double drift) {
    trackfollow::Follow follow;
    Shown s;
    long long shown = -1;
    double last = 0.0;
    for (int i = 60; i < 60 * 31; ++i) {
        const double own = i / 60.0 + 0.0031, track = Told(own * (1.0 + drift));
        const double t = followed ? follow.At(own, track) : track;
        const long long frame = (long long)std::floor(t * 60.0 + 0.25);
        if (frame > shown) {
            shown = frame;
            ++s.frames;
        }
        // The first second is the picture finding its place.
        if (i > 120) s.uneven = std::max(s.uneven, std::fabs(t - last - 1.0 / 60.0));
        s.behind = std::max(s.behind, track - t);
        last = t;
    }
    return s;
}

}  // namespace

TEST(APictureFollowingASoundTrackMovesOnEvenly) {
    const Shown as = Run(false, 0.0), even = Run(true, 0.0);
    CHECK(as.frames < 1600);
    CHECK(as.uneven > 0.003);
    CHECK(even.frames >= 1798);
    CHECK(even.uneven < 0.0005);
}

TEST(APictureKeepsToASoundTrackThatRunsFasterOrSlower) {
    for (double drift : {0.001, -0.001}) {
        const Shown s = Run(true, drift);
        CHECK(s.behind <= trackfollow::kWithin + 1e-9);
        CHECK(s.frames >= 1780);
    }
}

TEST(APictureStandsStillWithItsSoundTrack) {
    trackfollow::Follow follow;
    CHECK(follow.At(5.0, 5.0) == 5.0);
    // The track stops: so does the picture, where the track is.
    for (int i = 1; i < 100; ++i) CHECK(std::fabs(follow.At(5.0 + i / 60.0, 5.0) - 5.0) < 1e-9);
    // It goes on: the picture with it.
    CHECK(std::fabs(follow.At(7.0, 5.1) - 5.1) <= trackfollow::kWithin + 1e-9);
    // Without a track the picture is on its own clock again.
    follow.Let();
    CHECK(follow.At(8.0, 8.0) == 8.0);
}
