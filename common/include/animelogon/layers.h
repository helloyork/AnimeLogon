// Layers: irregular pieces cut out of a theme's wallpaper that stand in front of components. The
// character covers part of a ring spectrum; hills cover the foot of a bar spectrum. A theme's layers and
// its components are one stack (theme.h), drawn from the bottom up over the wallpaper W:
//   a component is drawn over what is there;
//   a layer is the wallpaper itself again, as it is at that moment, through the layer's shape s (files.h
//   Shape): what is there, D, becomes s*W + (1-s)*D.
// So a component's glass shows the wallpaper and what lies under the component, and a layer over it covers
// glass and all.
//
// The shape lies over the wallpaper's picture, not the display: it is placed, cropped, spanned and blurred
// with it, and where the picture does not reach, s is 0. Brightness is the wallpaper's alone.
//
// The logon screen does this on the graphics card (overlay/src/presenter.h), the settings app's pictures
// on the processor with what is here.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "animelogon/files.h"

namespace animelogon::layers {

constexpr int kNone = -1;

// One step of drawing a stack: the components from `first` up to but not including `last`, then this
// layer, counted from the bottom one: kNone in the last step alone.
struct Step {
    size_t first = 0, last = 0;
    int layer = kNone;
};

// The steps that draw `components` components with layers among them: over[l] is how many of the
// components lie under layer l, never fewer than under the layer before it. A layer that is not `there`
// (its shape could not be read) is left out, and so is one with no component under it, which would draw
// the wallpaper over itself. The last step is always there: alone, when no layer covers anything.
std::vector<Step> Steps(size_t components, const std::vector<size_t> &over, const std::vector<bool> &there);

// The shape over a display `width` x `height`, one byte a pixel, for a picture that lies on it at
// (`left`, `top`), `pictureW` x `pictureH` pixels large there: sampled as the logon screen's shader
// samples it, bilinear between its pixels' centres, 0 where the picture does not reach.
std::vector<uint8_t> Place(const files::Shape &shape, double left, double top, double pictureW, double pictureH, int width, int height);

// A layer over what is drawn: `drawn` and `wallpaper` B G R A, `pixels` of them; each colour of `drawn`
// becomes s*wallpaper + (1-s)*drawn. Its fourth byte is left alone.
void Cover(uint8_t *drawn, const uint8_t *wallpaper, const uint8_t *shape, size_t pixels);
// The same for components drawn over nothing, premultiplied, to be laid over the wallpaper elsewhere:
// every byte becomes (1-s) of what it was. Laid over the wallpaper, they then give what Cover gives.
void CutOut(uint8_t *premultiplied, const uint8_t *shape, size_t pixels);

}  // namespace animelogon::layers
