// The ready-made groups as a placement draws them (alcrender.cpp): the CSS a <textstyle/> and a
// <texteffects/> give the elements that extend them, and the boxes a <backdrop/> is. All of it is made once,
// when the placement is, from the values in effect (alc::ReadyMadeValues).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/css.h"
#include "animelogon/skin.h"

namespace animelogon::alc {

// What a text style gives: its font, weight, size, colour and the rest. An element takes it below what the
// sheet and its own style say.
std::vector<css::Declaration> TextStyleCss(const skin::Evaluated &attributes);

// A text style's width, which cuts the words short: an inline element then is a box of its own
// (display: inline-block), the rest keep theirs.
bool CutsShort(const std::vector<css::Declaration> &textStyle);

// Text effects' outline and glow, which the words in the element inherit: a stroke painted outside the
// letters, and a shadow without an offset.
std::vector<css::Declaration> TextEffectsCss(const skin::Evaluated &attributes);

// Text effects' gradient; null while it is off. `across` says that all the words share one, over the
// element that extends the effects, rather than each text having its own.
std::shared_ptr<const css::Gradient> TextEffectsGradient(const skin::Evaluated &attributes, bool *across);

// A backdrop as boxes, absolutely positioned in the element that extends it: first those painted behind
// its own background (skin::Box::behind), then the light from the plate's top (::sheen), over whatever the
// element holds below its content. None while it shows nothing.
struct BackdropBoxes {
    std::vector<skin::Box> behind, sheen;
    // Its picture fill: the "file#..." value of the picture chosen, or empty while none is. The first of
    // `behind` then holds an <img> to show it, as its only child.
    bool pictured = false;
    std::wstring picture;
    // A panel's <backdrop/> that writes no fill and whose new settings are as they come is not these boxes but
    // the panel's own (skin::ReadBackdrop), pixel for pixel what it was when that was all there was.
    bool panels = false;
    // They are the element itself (around="element"): as large as its border box, with its corners and its
    // background-clip, and an edge as wide as its border, where it has one, until the person sets the width.
    bool itself = false, bordered = false;
};
// `filled` is Group::filled, `edge` how wide its outline is until the person says otherwise, in em.
BackdropBoxes MakeBackdrop(const skin::Evaluated &attributes, bool filled, double edge = 0.0625);

}  // namespace animelogon::alc
