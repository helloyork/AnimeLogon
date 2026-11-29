// Where a wallpaper lies on what it is fitted to -- one display, or the bounds of all of them when
// spanning -- as its theme's fit and focal point say (settings.h Scaling, Focus). Every picture of a
// wallpaper is placed by this: the logon screen (overlay/src/layout.h), the sign-in background and
// the other displays' stills drawn from it, and the settings app's pictures (app/src/pictures.cpp).
// The settings page places the videos it plays by the same rule, in app/web/src/focus.ts.
#pragma once

#include <algorithm>

#include "animelogon/settings.h"

namespace animelogon::placement {

// How far the near edge of a picture `scaled` long lies past the near edge of a canvas `canvas`
// long, on one axis: negative where the picture starts before the canvas. A picture longer than the
// canvas -- one fill crops -- is moved so that the point `focus` of the way along it (0 its near
// edge, 1 its far edge) comes to the middle of the canvas, as near as it can without the picture
// leaving any of the canvas bare: the focal point stays in view, as near the middle as it can. At
// 0.5, and for a picture no longer than the canvas, it is centred, by exactly (canvas - scaled) / 2,
// the arithmetic every picture was placed by before there were focal points.
template <typename T>
T Offset(T canvas, T scaled, T focus) {
    const T centred = (canvas - scaled) * T(0.5);
    if (!(scaled > canvas) || focus == T(0.5)) return centred;
    return std::clamp(canvas * T(0.5) - focus * scaled, canvas - scaled, T(0));
}

struct Placed {
    double left = 0, top = 0, width = 0, height = 0;  // relative to the canvas's top-left corner
};

// A picture `width` x `height` placed on a canvas `canvasW` x `canvasH` as `fit` says: fill covers
// the canvas, scaled by the larger of the two ratios and cropped around `focus`; fit shows all of
// it, scaled by the smaller and centred, with bars; stretch covers the canvas whatever its shape.
inline Placed Place(double width, double height, double canvasW, double canvasH, Scaling fit, Focus focus = {}) {
    Placed p;
    if (width <= 0 || height <= 0 || canvasW <= 0 || canvasH <= 0) return p;
    p.width = canvasW;
    p.height = canvasH;
    if (fit != Scaling::Stretch) {
        const double sx = canvasW / width, sy = canvasH / height;
        const double s = fit == Scaling::Fill ? std::max(sx, sy) : std::min(sx, sy);
        p.width = width * s;
        p.height = height * s;
    }
    const bool fill = fit == Scaling::Fill;
    p.left = Offset(canvasW, p.width, fill ? (double)focus.x : 0.5);
    p.top = Offset(canvasH, p.height, fill ? (double)focus.y : 0.5);
    return p;
}

}  // namespace animelogon::placement
