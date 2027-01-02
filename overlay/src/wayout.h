// How the logon screen looks on its way out after a wake, and on its way back over the password screen.
//
// A theme's wake transition (settings.h WakeStyle) takes the screen from covering the display, 0, to
// gone, 1. Brought back from the password screen (passwordreturn.h), it comes in by the same transition
// played backwards: what faded out fades in, what grew settles back to its size, what slid up slides down
// again, and a cut is there at once. Each look depends only on how far gone the screen is, so a wake in the
// middle of the way back turns round from where it is.
#pragma once

#include <algorithm>

#include "animelogon/settings.h"

namespace wayout {

struct Look {
    float opacity = 1.0f;
    float scale = 1.0f;  // about the middle of the display
    float rise = 0.0f;   // in heights of the display, -1 all the way up
};

// `gone`: 0 covering the display, 1 off it.
inline Look At(animelogon::WakeStyle style, float gone) {
    const float c = std::clamp(gone, 0.0f, 1.0f), smooth = c * c * (3.0f - 2.0f * c);
    Look l;
    switch (style) {
    case animelogon::WakeStyle::Zoom:
        l.opacity = 1.0f - smooth;
        l.scale = 1.0f + 0.08f * (1.0f - (1.0f - c) * (1.0f - c) * (1.0f - c));
        break;
    case animelogon::WakeStyle::Slide: l.rise = -smooth; break;
    case animelogon::WakeStyle::Cut: l.opacity = c > 0.0f ? 0.0f : 1.0f; break;
    default: l.opacity = 1.0f - c; break;
    }
    return l;
}

// How far gone a screen still is that began to come back `elapsed` seconds ago, over `seconds`.
inline float Returning(double elapsed, float seconds) {
    return seconds > 0.0f ? std::clamp(1.0f - (float)(elapsed / seconds), 0.0f, 1.0f) : 0.0f;
}

}  // namespace wayout
