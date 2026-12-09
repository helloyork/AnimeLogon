// Where the video sits on a display: the mapping from a window pixel to video UV.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "animelogon/placement.h"
#include "animelogon/settings.h"

namespace layout {

struct Mapping {
    float scaleX = 0, scaleY = 0;
    float offsetX = 0, offsetY = 0;
};

// `canvas` is what the video is fitted to (one display, or the bounds of all of them for
// spanning); `window` is the display this window covers. Both in desktop pixels. Fill crops around
// the theme's focal point `focus` (placement.h); in the middle, by the same arithmetic as before
// there were focal points, so that a theme without one is drawn, and baked, exactly as it was.
inline Mapping Map(int videoW, int videoH, const RECT &canvas, const RECT &window, animelogon::Scaling scaling,
                   animelogon::Focus focus = {}) {
    Mapping m;
    const float cw = (float)(canvas.right - canvas.left), ch = (float)(canvas.bottom - canvas.top);
    if (videoW <= 0 || videoH <= 0 || cw <= 0 || ch <= 0) return m;
    float w = cw, h = ch;
    if (scaling != animelogon::Scaling::Stretch) {
        const float sx = cw / (float)videoW, sy = ch / (float)videoH;
        const float s = scaling == animelogon::Scaling::Fill ? std::max(sx, sy) : std::min(sx, sy);
        w = (float)videoW * s;
        h = (float)videoH * s;
    }
    const bool fill = scaling == animelogon::Scaling::Fill;
    // The video's top-left corner, relative to the window.
    const float left = (float)(canvas.left - window.left) + animelogon::placement::Offset(cw, w, fill ? focus.x : 0.5f);
    const float top = (float)(canvas.top - window.top) + animelogon::placement::Offset(ch, h, fill ? focus.y : 0.5f);
    m.scaleX = 1.0f / w;
    m.scaleY = 1.0f / h;
    m.offsetX = -left / w;
    m.offsetY = -top / h;
    return m;
}

// Which of the displays get a window: those with an area. Each window keeps the index of its own
// display, so that it is drawn with that display's picture, canvas and components even when an
// earlier one was skipped.
inline std::vector<size_t> WithArea(const std::vector<RECT> &rects) {
    std::vector<size_t> out;
    for (size_t i = 0; i < rects.size(); ++i)
        if (rects[i].right > rects[i].left && rects[i].bottom > rects[i].top) out.push_back(i);
    return out;
}

// Whether the windows over several displays are drawn into one swap chain, and how large it is: the
// box around the displays, in desktop pixels. Each window then shows its display's part of that one
// chain, and as the compositor takes every display's part of a frame from one Present, it never puts
// two displays on different frames (with a chain per window it sometimes composed between their
// Presents). Only when the windows show one picture fitted to all of them -- spanning, every
// `canvases` the same and larger than its display -- and only when it is worth it: none for one
// display, for displays that overlap (mirrored), for a box wider or taller than `maxSide` (the
// device's largest texture), or for a box more than half of which no display shows (its pixels are
// held in video memory twice over, for nothing). `rects` are the displays that get a window.
inline bool Wall(const std::vector<RECT> &rects, const std::vector<RECT> &canvases, LONG maxSide, RECT *box) {
    if (rects.size() < 2 || canvases.size() != rects.size()) return false;
    RECT all = rects.front();
    double shown = 0.0;
    bool larger = false;
    for (size_t i = 0; i < rects.size(); ++i) {
        const RECT &r = rects[i];
        if (r.right <= r.left || r.bottom <= r.top || !EqualRect(&canvases[i], &canvases.front())) return false;
        for (size_t k = 0; k < i; ++k) {
            RECT both{};
            if (IntersectRect(&both, &r, &rects[k])) return false;
        }
        larger = larger || !EqualRect(&canvases[i], &r);
        UnionRect(&all, &all, &r);
        shown += (double)(r.right - r.left) * (double)(r.bottom - r.top);
    }
    const LONG w = all.right - all.left, h = all.bottom - all.top;
    if (!larger || w > maxSide || h > maxSide || (double)w * (double)h > 2.0 * shown) return false;
    *box = all;
    return true;
}

// How a window's content moves on its way out when woken, in the window's own pixels: grown by
// `scale` about the middle of the canvas, and moved up by `rise` of the canvas's height (-1 is the
// whole canvas up). The canvas is the display itself, or when spanning the whole wall: then every
// display of the wall grows about one point and moves the same distance, and the wall leaves as
// one picture instead of coming apart at the seams.
struct Leave {
    float scale = 1.0f;
    float centreX = 0.0f, centreY = 0.0f;  // what it grows about
    float dy = 0.0f;                       // how far it has moved down (negative: up)
};

inline Leave LeaveOf(const RECT &window, const RECT &canvas, float scale, float rise) {
    Leave l;
    l.scale = scale;
    l.centreX = (float)(canvas.left + canvas.right) / 2.0f - (float)window.left;
    l.centreY = (float)(canvas.top + canvas.bottom) / 2.0f - (float)window.top;
    const float rows = (float)(canvas.bottom - canvas.top);
    const float d = rise * rows;
    l.dy = d < 0.0f ? -std::floor(-d + 0.5f) : std::floor(d + 0.5f);
    return l;
}

}  // namespace layout
