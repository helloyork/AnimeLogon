// The colours a new theme's components start with, chosen from its wallpaper. A component's own
// defaults suit a dark picture: white words, a dark glow behind them. Over a light picture that
// glow and a dark shadow read as a grey smudge, and over a busy one the words need lifting off it.
// So when a theme is made from a wallpaper, each component's words, shadows and shade are chosen
// for what lies under each of its panels on the primary display, as the theme's fit and focal point
// place the wallpaper there (placement.h). These are the theme's own values, written into its
// theme.xml like any other: the person's changes go over them, and putting a value back brings
// back the chosen one.
//
// Only format 1 components are chosen for. A format 2 component has no settings with standard
// meanings (its colours are whatever ids it gives them) and no adjustable shadows, so it keeps its
// own look.
#pragma once

#include <windows.h>
#include <d2d1.h>

#include <functional>
#include <string>
#include <vector>

#include "animelogon/settings.h"
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/theme.h"

namespace animelogon::autocolor {

// What the wallpaper is like under one panel.
struct Region {
    // How light it is: halfway between its average relative luminance and its 90th percentile, 0
    // black to 1 white. Words are read against the light parts as much as against the average.
    float level = 0.0f;
    // How busy it is: the average difference in CIE lightness (0 to 100) between neighbouring
    // cells a sixteenth of the panel's height across. A smooth gradient is below 1; detailed art 4
    // and more.
    float detail = 0.0f;
    // Its average colour, CIE L*a*b*: what a tinted shadow takes its hue from.
    float L = 0.0f, a = 0.0f, b = 0.0f;
    bool measured = false;
};

// How the look is chosen. AnimeLogon uses the defaults; tools/skin_preview --pick can draw the
// others beside them for comparison.
struct Rules {
    // A level from which white words need help. At 0.18 white still has a contrast of 4.5:1.
    float light = 0.18f;
    // A detail from which the picture counts as busy: a dark shade under the words then stays.
    float busy = 3.5f;
    // Over a light picture, words in a deep shade of the picture's own colour instead of white.
    bool darkWords = false;
    // Shadows in a deep shade of the picture's own colour; false: neutral, nearly black.
    bool tinted = true;
};

// Where the panels are measured: a canvas `canvasW` x `canvasH` the wallpaper is fitted to (one
// display, or the bounds of all of them when spanning), and the primary display's rectangle on it.
struct Shape {
    int canvasW = 0, canvasH = 0;
    RECT display{};
};
// The primary display, and the wall of all of them when settings.ini spans the wallpaper.
Shape PrimaryShape();

// The wallpaper `frames` (the same wallpaper at moments of it, any size) as `shape`'s display
// shows them, fitted by `fit` around `focus`, measured under `box` (display pixels, the panel's
// ink) and a margin around it where its shadow and shade reach. The frames' measures are averaged.
Region Measure(const std::vector<Picture> &frames, const Shape &shape, Scaling fit, Focus focus, const D2D1_RECT_F &box);

// The values that give `skin`, as `values` resolve it, the look `rules` choose over what lies under
// each of its panels (`under`, by panel; a panel not measured is left alone). Only values that
// change something: none at all over a dark, calm picture, where the component's own look is right.
// A built-in component's card, a backdrop that blurs what is under it, is part of its look and is left
// on; a shade without a blur is taken away over a light, calm picture.
skin::Values Choose(const skin::Skin &skin, const skin::Values &values, const std::vector<Region> &under,
                    const Rules &rules = {});

// Whether Choose may give `key` a value for `skin` under `rules`: a shade toggle, a backdrop's
// opacity, a shadow's colour, opacity, blur or offset, the words' colour setting with dark words.
// What it chooses depends only on the values it does not touch, so choosing again with those alone
// gives what was chosen before.
bool Chooses(const skin::Skin &skin, const std::wstring &key, const Rules &rules = {});
// `values` without those Choose may give.
skin::Values Untouched(const skin::Skin &skin, const skin::Values &values, const Rules &rules = {});

// The two together for one component placed on `shape`'s display with `values`: where its panels
// land, what lies under each, and the values chosen for it. Empty for a format 2 component, and
// when nothing could be measured. `measured`, if given, gets what lay under each panel.
skin::Values ForComponent(SkinPreview &preview, const skin::Skin &skin, const skin::Values &values,
                          const std::vector<Picture> &frames, const Shape &shape, Scaling fit, Focus focus,
                          const Rules &rules = {}, std::vector<Region> *measured = nullptr);

// For every visible instance of `theme` that `load` finds a format 1 component for: the values
// chosen, written into its sets where it has none of its own for that key.
void ForTheme(SkinPreview &preview, theme::Theme *theme, const std::vector<Picture> &frames, const Shape &shape,
              const std::function<bool(const std::wstring &, skin::Skin *)> &load, const Rules &rules = {});

}  // namespace animelogon::autocolor
