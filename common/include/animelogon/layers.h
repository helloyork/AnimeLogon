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
// A layer without a shape is a layer of the theme's scene, which covers as it is drawn at that moment. The
// scene is then divided at the layers that have components right under them (Divided), and its renderer
// gives each piece by itself, what it covers and the light it adds (scene/include/animelogon/scenepieces.h),
// to be laid over the components under it.
//
// A layer by itself (theme.h <layer own>) is what a scene's would be in a scene that stands still, kept as its
// light and what it covers (files.h Shape) beside the picture W the scene was built as, which shows everything.
// What lies under the layers is got back from W, the topmost layer taken off first: where light C lies over what
// was covered to 1-a of it, (W - C) / (1-a) was there. Whatever that is off by where a is nearly 1 is covered
// again as much, so that the layers laid back give W. Where the layer covers everything nothing tells what was
// there, and W stays: no black for a blur, or a component's glass beside the layer, to draw in.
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

// Layers by themselves as one, the lowest first: the part kept takes in theirs. False when they are none, or of
// different sizes.
bool Join(const std::vector<files::Shape> &own, files::Shape *out);

// A layer by itself over a display, as Place puts a shape there: B G R A, its light and what it covers.
std::vector<uint8_t> PlaceOwn(const files::Shape &own, double left, double top, double pictureW, double pictureH, int width, int height);
// Takes a layer by itself, placed so, off `drawn`, and lays it over: B G R A, `pixels` of them, the fourth byte of
// `drawn` left alone. One after the other they leave it as it was to a level or so.
void TakeOff(uint8_t *drawn, const uint8_t *own, size_t pixels);
void LayOver(uint8_t *drawn, const uint8_t *own, size_t pixels);

// A scene is divided at most this often, each time costing a picture as large as the display. (A plugin's picture is
// divided by its cover, which is there for every layer it can have: resolve.h DividedAt.)
constexpr size_t kMaxDivisions = 4;

// The layers a scene is divided at, from the bottom: over[l] as Steps takes it, but for every component of the
// theme, the hidden ones too, so that hiding one does not change where the others lie. Each has a component
// right under it. Of more than `most`, the topmost are kept: components further down lie right under the
// lowest of these, in front of layers that should cover them, rather than disappearing behind others.
std::vector<size_t> Divided(const std::vector<size_t> &over, size_t most = kMaxDivisions);

}  // namespace animelogon::layers
