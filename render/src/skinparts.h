// Drawing pieces skinview.cpp and boxview.cpp share: what format 1 and format 2's earlier markup
// draw images, shapes and charts with, which format 2's HTML elements draw them with too.
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>
#include <string>
#include <vector>

#include "animelogon/skin.h"

namespace animelogon::parts {

// An ARGB colour at `opacity`.
D2D1_COLOR_F Color(uint32_t argb, float opacity);
// Whether the fonts installed for all users have the family `family`.
bool HasFamily(IDWriteFactory *write, const std::wstring &family);
// An image in `box`, fitted as `fit` says, its corners rounded `radius` pixels or cut to the ellipse
// inside the box.
void Image(ID2D1DeviceContext *dc, ID2D1Bitmap1 *bitmap, const D2D1_RECT_F &box, float radius, float opacity, skin::Fit fit, bool ellipse);
// A shape or a chart (skin::Text's figure, chart) drawn in `box`, at `px` pixels to the em.
void Figure(ID2D1DeviceContext *dc, ID2D1Factory *factory, const skin::Text &text, float px, const D2D1_RECT_F &box);
// Direct2D's blend mode for a CSS one (not Normal).
D2D1_BLEND_MODE BlendMode(css::BlendMode mode);
// All of `r` once through `m`: the bounds of its corners.
D2D1_RECT_F Covered(const D2D1_RECT_F &r, const D2D1_MATRIX_3X2_F &m);
// A rounded rectangle through `m`, as a rectangle that lands without turning, with its corners, then
// turned `degrees` clockwise about its middle. Exact through a turn, a scale alike in both directions
// and a move; through anything else (a skew, a scale that differs across and down) the bounds it
// covers, not turned.
struct TurnedArea {
    D2D1_ROUNDED_RECT area{};
    float degrees = 0.0f;
};
TurnedArea Turned(const D2D1_ROUNDED_RECT &area, const D2D1_MATRIX_3X2_F &m);
// `input` through CSS `filters` (filter, backdrop-filter), their lengths in pixels by `px`, with
// `color` as currentColor: the result, the effects it needs kept in `chain` until it is drawn.
// With `hard`, a blur keeps the input's edges rather than fading them (what is under glass).
Microsoft::WRL::ComPtr<ID2D1Image> Filters(ID2D1DeviceContext *dc, ID2D1Image *input, const std::vector<css::Filter> &filters,
                                           const std::function<float(const css::Length &)> &px, const css::Color &color,
                                           std::vector<Microsoft::WRL::ComPtr<ID2D1Effect>> *chain, bool hard = false);
// Draws onto `dc`, at `at`, the light `input` gives as each of `glows` says, its em `em` pixels: grown by
// its spread, in its own colours or all in the glow's, blurred in layers each twice as wide as the one
// before, the widest reaching the glow's radius, and added up -- dense close by and fainter a long way
// out, as light falls off. `faded` is the opacity `input` is drawn at already: its light is as dense as
// if it were opaque, and then as faded. What glows itself is drawn over it, by the caller.
void DrawGlows(ID2D1DeviceContext *dc, ID2D1Image *input, const std::vector<skin::Glow> &glows, float em, float faded,
               D2D1_POINT_2F at = {});
// What glows itself, over its glows: as it is, or whiter by the most any of them whitens; with `pictures`
// in it, as it is, or a cover would fade to white.
void DrawGlowing(ID2D1DeviceContext *dc, ID2D1Image *input, const std::vector<skin::Glow> &glows, bool pictures, D2D1_POINT_2F at = {});
// Whether `box` or anything it holds shows a picture. What a ready-made backdrop shows does not count: it does not glow.
bool ShowsPicture(const skin::Box &box);
// What `draw` draws onto `dc`, `faded` already, with `pictures` in it or not, over its glows.
void Glowing(ID2D1DeviceContext *dc, const std::vector<skin::Glow> &glows, float em, float faded, bool pictures, const std::function<void()> &draw);

}  // namespace animelogon::parts
