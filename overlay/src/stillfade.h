// The still of an HDR video, fading out over the video.
//
// A lock screen that is up before video.exe has opened an HDR video shows the video's still in its place
// (overlaylive.h Appearance::arriving). The still is an SDR picture, the video is brighter than SDR white on a
// display in HDR: were the video simply to take the still's place, its highlights would jump up from one frame
// to the next. So the still stays over the video's first frames and fades out, and the video comes up under it.
//
// This is how far such a fade is, moved on once for every picture the screen draws. The picture itself is the
// presenter's (Presenter::Picture::stillOver).
#pragma once

#include <algorithm>

namespace stillfade {

// How long the still takes to fade out.
constexpr double kSeconds = 0.4;

struct Fade {
    double at = -1.0;    // the moment the last picture drawn with it is first seen; -1 before any is
    double faded = 0.0;  // how much of kSeconds has gone by
    double began = 0.0;  // when it began, for the log
};

// Moves `fade` on to the picture first seen at `shownAt`: by the time since the picture before it, but by no
// more than `most` -- after a picture that came late the fade goes on from where it was, rather than jumping
// ahead. Its first picture leaves it where it is, with all of the still.
inline void Step(Fade *fade, double shownAt, double most) {
    if (fade->at >= 0.0) fade->faded += std::clamp(shownAt - fade->at, 0.0, most);
    fade->at = shownAt;
}

// Whether nothing of the still shows any longer.
inline bool Over(const Fade &fade) { return fade.faded >= kSeconds; }

// How much of the still shows over the video: 1 at first, 0 when it is over, eased at both ends.
inline float Shows(const Fade &fade) {
    const float k = std::clamp((float)(fade.faded / kSeconds), 0.0f, 1.0f);
    return 1.0f - k * k * (3.0f - 2.0f * k);
}

}  // namespace stillfade
