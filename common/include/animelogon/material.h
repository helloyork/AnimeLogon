// Materials: what a surface is made of, such as the plate behind a component (the ready-made <backdrop/>,
// alc.h): how the picture under it shows through, what is painted over that, and how its edge and its top
// catch the light. The surface's shape, its room and its shadow are its own, whatever it is made of.
//
// A material is a recipe of those parts, and the fields that only it has. Everything that has to do with
// materials is worked out from the table here: the choice a person is offered and the fields under each, the
// boxes a plate is drawn as (alcgroups.h), the colour the words over it take (alc::Recolored), and which
// fields the settings app shows. One more material is one more entry, with its words in the four languages.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/skin.h"

namespace animelogon::material {

// A number of a recipe: the surface's value for `field`, or `value` where the surface has none. Without a
// field it is always `value`. Fields are named as the surface's attributes are written: picture-blur.
struct Amount {
    const wchar_t *field = nullptr;
    double value = 0.0;
};

// What is painted over the picture under the surface.
struct Paint {
    // One colour; the gradient the fields `colors` and `angle` give; or the picture the fields `picture`,
    // `picture-blur` and `picture-dim` give, over the colour.
    enum class Kind { Color, Gradient, Picture };
    Kind kind = Kind::Color;
    // The material's own colour, as CSS writes it; null for the person's, the field `color`.
    const wchar_t *color = nullptr;
    // How much of the colour there is, from 0 to 1; without a field, the colour is as it is written.
    Amount strength;
};

// A bevel all round the surface that bends the picture under it towards the edge (skin::Lens), each as a share
// of what is usual: how far it bends, how wide the bevel is, and how far apart it draws the colours.
struct Bevel {
    Amount bend, width, split;
};

struct Material {
    const wchar_t *id = L"";     // as <backdrop fill> and the setting's value name it
    const wchar_t *label = L"";  // i18n::Label
    // Whether the picture under it shows through, blurred by the field `blur`; one that covers it has no blur.
    bool through = true;
    // Whether that picture's colours are made more vivid, by the field `saturation`; they are as they are
    // otherwise.
    bool vivid = false;
    // How much of the blur asked for it has: glass that is to be seen through has less of it.
    double soft = 1.0;
    std::optional<Bevel> bevel;
    Paint paint;
    // How much stronger than asked its outline is drawn: on a pale surface the same line shows less.
    double edge = 1.0;
    // Whether that outline is the light its bevel catches, at the top left and, fainter, at the bottom right,
    // instead of a line as strong all round.
    bool lit = false;
    // How strong the light from the top is, where the surface does not say (<backdrop sheen>).
    double sheen = 0.0;
    // The field with the colour that the words over it take in place of the one they would have; null for
    // none. A pale surface needs dark words.
    const wchar_t *ink = nullptr;
    // Whether what it shows is chosen for each surface, as a gradient's colours and a picture are: then it is none
    // that a whole theme's plates can be made of (theme.h Theme::material).
    bool chosen = false;
    // The fields that only it has, in the order offered, shown while it is chosen.
    std::vector<skin::PresetField> fields;
};

// All of them, in the order offered.
const std::vector<Material> &All();
// The material called `id`; null for none.
const Material *Find(std::wstring_view id);
// Whether a theme's plates can be made of the material called `id`.
bool ForThemes(std::wstring_view id);
// One colour, and nothing else.
const Material &Plain();
// The material called `id`, or Plain: a component may add choices of its own to its backdrop's, which it draws
// itself over a plate of one colour.
const Material &Of(std::wstring_view id);

// Which of the fields that materials share `m` makes use of: `color`, `blur` and `saturation`. The others of
// these mean nothing while it is chosen.
std::vector<std::wstring> Uses(const Material &m);

}  // namespace animelogon::material
