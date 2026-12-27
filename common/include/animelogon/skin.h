// The component format: what is drawn over the wallpaper, declared in a small XML file whose
// root element is <component>. The code calls a component a skin. A component is structure
// (elements and their attributes) plus settings the person can adjust; the settings' values
// come from a theme and from settings.ini. Nothing in a component computes: an attribute is either a literal, or "$id"
// for the value of one of its settings, and text may name data such as {time} or
// {battery.percent} (data.h). A bar shows a fraction such as {media.progress}, a spectrum the
// sound the output device plays (spectrum.h), and a panel, line, text, bar or spectrum may be
// drawn only `when` a condition on the data holds. Beyond the
// component's own settings, any attribute that shapes how an element looks can be adjusted by
// hand, element by element; those values come from the same places.
//
// A component's structure can put any words on the screen, so it is only read from where
// administrators alone can write. Setting values and adjustments carry no free text: a
// colour, a number in range, a font, or one of a fixed set of words.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/css.h"
#include "animelogon/data.h"
#include "animelogon/expr.h"
#include "animelogon/tilt.h"
#include "animelogon/xml.h"

namespace animelogon {
struct ClockStyle;
struct RegionalFormat;
}
namespace animelogon::alc {
struct Component;
class Images;
class Instance;
}
namespace animelogon::expr {
class Value;
}

namespace animelogon::skin {

// The most a component may hold, besides the limits of the file itself (xml::Limits).
constexpr size_t kMaxSettings = 32, kMaxOptions = 32;  // settings; options of one choice
constexpr size_t kMaxPanels = 8, kMaxLines = 8;        // panels; lines of one panel
constexpr size_t kMaxTexts = 8;                        // texts, bars and spectra of one line
constexpr size_t kMaxShadows = 4;                      // shadows of one panel, besides one backdrop
constexpr size_t kMaxLabel = 40, kMaxDetail = 80;      // characters of a name or label; of a detail
constexpr size_t kMaxTemplate = 256;                   // characters of a text's value
constexpr size_t kMaxSettingId = 32;                   // characters of a setting id
// Format 2's <chart>: the most values it draws (the newest are kept), and the markers for a range
// it works out itself and for a missing value (a gap in a line).
constexpr size_t kMaxSeries = 512;
constexpr float kChartAuto = -3.0e38f, kChartGap = 3.0e38f;

// Colors: a list of colours at places along a gradient (Stop, ParseStops).
// Text: a line of words (a format 2 component's text or place setting).
// Picture: a picture the library keeps, by its id (files.h), or none (a format 2 <picture> setting).
enum class SettingKind { Choice, Toggle, Number, Color, Font, Date, Colors, Text, Picture };

struct Option {
    std::wstring value, label;
};

struct Setting {
    SettingKind kind = SettingKind::Choice;
    std::wstring id, label, detail, fallback;  // `fallback` is the default value
    std::vector<Option> options;       // Choice; a Toggle has "on" then "off"
    double min = 0, max = 100, step = 1;  // Number
    // A format 2 setting's place in its component's page and its default (alc::Setting): the group it
    // is in, the switch or the choice it is under and in which state it shows (the switch off, or the
    // option of the choice chosen), and the setting it follows.
    std::wstring group, parent, follows;
    bool whileOff = false;
    std::wstring whileOption;
    // A format 2 number's unit and whether it says None at 0, for the page (alc::Setting).
    std::wstring unit;
    bool zeroNone = false;
};

struct Skin {
    std::wstring name, author;
    std::vector<Setting> settings;
    xml::Element document;
    // A format 2 component (alc.h) in place of the document. `settings` then offers its settings
    // to the settings app in format 1's kinds (FromFormat2), while Accepts checks values by its own;
    // the logon screen evaluates it (alcrender.h), and Resolve evaluates it once, at the moment it
    // is called and with the clock settings it is given, for previews. `folder` is where it is
    // installed, for its images and its own data
    // (UsePreviewStores); a built-in component's is its data folder in the library, which holds no
    // images (components.h).
    std::shared_ptr<const alc::Component> format2;
    std::wstring folder;
    // Resolve draws a format 2 component with its Feed modules' samples (alc::SampleStore) in place
    // of its store: the component library's pictures, which show it as if it were filled in.
    bool sampled = false;
    // Resolve draws a format 2 <picture> setting with none chosen with the sample picture
    // (alc::kSamplePicture, data::SamplePhoto): the component library's card and the theme page's
    // stage, and nowhere else. A picture chosen is read from the library (files.h LoadPicture) either way.
    bool samples = false;
    // One of AnimeLogon's own components (components.h): a wallpaper's automatic colours leave its
    // card as it is (autocolor.h).
    bool builtIn = false;

    const Setting *Find(const std::wstring &id) const;
};

// Values by setting id. Missing or unusable values fall back to the setting's default.
using Values = std::map<std::wstring, std::wstring>;

// Among an instance's values, what its theme's plates are made of (theme.h Theme::material): never the
// instance's own, so under a key that no setting and no adjustment can have. A format 2 component's plates whose
// material nobody has set take it (alc::FollowsTheme); anything else passes over it.
constexpr const wchar_t *kThemeMaterial = L"@material";

// `unknown` gets whether what is wrong is an element, attribute, setting or format this version does not
// know, which a later one may.
bool Parse(std::string_view utf8, Skin *skin, std::wstring *error, bool *unknown = nullptr);
// A skin for a format 2 component installed in `folder`: its name, its settings in format 1's
// kinds (a text or a place as Text, a switch with "on" and "off", a picture as Picture), and the
// component itself.
Skin FromFormat2(std::shared_ptr<const alc::Component> component, const std::wstring &folder);
// Where previews find a format 2 component's own data: given the folder it is installed in, its
// store block (componentdata.h) as the AnimeLogon service keeps it, or null for an empty one. The
// settings app sets this; elsewhere -- the lock screen, which reads stores itself, the elevated
// helper, a preview made to be shared -- previews show an empty store. Resolve draws with it, and
// FromFormat2 adds a choice's options from the store (alc::OptionsFrom) with it.
void UsePreviewStores(std::function<std::shared_ptr<const expr::Value>(const std::wstring &folder)> source);
// The skin as it is stored: parsed and written again, so nothing unchecked survives. The root
// element is always written as <component>.
std::string Normalize(const Skin &skin);

bool IsValue(const Setting &setting, const std::wstring &value);
std::wstring ValueOf(const Setting &setting, const Values &values);
// The same, with a format 2 setting that follows another (alc::EffectiveText) taking that one's value
// while it has none of its own.
std::wstring ValueOf(const Skin &skin, const Setting &setting, const Values &values);
// The shape of a setting id. "ref" and "visible" have this shape but no component may use
// them: settings.ini gives them to the component instance itself.
bool IsSettingId(const std::wstring &id);

// --- adjusting one attribute of one element ----------------------------------------------
//
// Elements are named by where they are: p1 is the first panel, p1.l2.t1 the first text on its
// second line, p1.l2.r1 the first bar on it, p1.l2.a1 the first spectrum on it, p1.s1 its first
// shadow, p1.b its backdrop. An adjustment is stored under the
// element's name and the attribute's, as in p1.l1.t1.weight, and wins over the skin's own
// value for that attribute.

// Plane: a panel's `plane` or `reflection-plane`, set by dragging corners on the theme page.
enum class Control { Slider, Choice, Color, Font, Toggle, Colors, Picture, Text, Plane };

struct Adjustment {
    std::wstring key;  // e.g. p1.l1.t1.weight
    std::wstring label, detail;
    Control control = Control::Slider;
    double min = 0, max = 1, step = 0.01;  // Slider
    std::vector<Option> options;           // Choice
};

// One element as the settings app offers it.
struct Part {
    std::wstring key, label;  // e.g. p1.l1.t1, "时间"
    std::vector<Adjustment> adjustments;
};

std::vector<Part> Parts(const Skin &skin);
// The value an adjustment shows: adjusted by hand, from a setting, as written, or the default.
// A weight is always a number.
std::wstring Effective(const Skin &skin, const Values &values, const Adjustment &adjustment);
bool IsAdjustmentKey(const std::wstring &key);
bool IsAdjustmentValue(const std::wstring &key, const std::wstring &value);
// Whether `value` may be given for `key` in this skin: one of its settings with a value that
// setting can take, or an adjustment of an element the skin has with a value its attribute
// takes.
bool Accepts(const Skin &skin, const std::wstring &key, const std::wstring &value);
// The adjustments of attributes that take their value from `setting`.
std::vector<std::wstring> AdjustmentsOf(const Skin &skin, const std::wstring &setting);

// One setting of a format 2 ready-made group (alc::Preset): `id` is its id in the group
// (padding_x), and the rest is what the settings app offers for the attribute it is drawn as, as
// format 1 offers it for that element (a panel's enter for an animation's effect).
struct PresetField {
    std::wstring id, label, detail, fallback;
    Control control = Control::Slider;
    double min = 0, max = 1, step = 0.01;
    std::vector<Option> options;
    // How the page shows a number, as a setting's unit and zero="none" say (alc.h); empty for the
    // unit the same value has on a format 1 panel.
    std::wstring unit;
    bool zeroNone = false;
    // The field it is shown under: a switch, while it is on, or a choice, while `option` is chosen; empty for
    // one shown on its own.
    std::wstring parent, option;
};
// The fields of the ready-made group `preset` -- animation, shadow, reflection, backdrop, texteffects, textstyle,
// blend or datetime -- in the order offered, one shown under another after it; empty for any other word.
std::vector<PresetField> PresetFields(const std::wstring &preset);

// --- a component's reflection ------------------------------------------------------------
//
// A format 2 panel can be mirrored across one edge of its box, like a picture standing on glass:
// the mirror image starts at `gap` em beyond the edge, as strong as `opacity` there, and fades out
// over `length` of the panel's extent across that edge. `angle` folds it about the edge in
// perspective, as far as 75 degrees: towards the viewer (positive, like the other wall at a corner)
// or away (negative, like a floor going back); `perspective` is how much of it shows, 1 as from an
// eye 12 em away, 0 none: folded, then, it is only shorter, and its far end as wide as its near one.
// `skew` slants it, its far end to a side, by that many degrees as seen on the display, as far as 60:
// to the right, or downwards beyond a left or right edge, when positive. `blur` softens it, em. Of a panel that is turned
// (Panel::rotate), the edges are those of the box around it as it is drawn, so that it is mirrored
// straight down, up or to a side of the display and leans the other way; with `turn` they are the
// panel's own, and its reflection turns with it. A panel that names a <reflection/> ready-made group
// in its `extend` (alc.h) is drawn with that group's values. `lie`, the panel's own (`reflection-plane`,
// alc::IsPlacement), is how it lies in place of its angle, perspective and skew, a person having laid its
// far corners on something in the wallpaper; its `c` is per em.
enum class Edge { None, Bottom, Top, Left, Right };
struct Reflection {
    Edge edge = Edge::None;
    bool turn = false;
    float opacity = 0.4f, length = 0.6f, gap = 0.05f, angle = 0.0f, perspective = 1.0f, skew = 0.0f, blur = 0.0f;
    std::optional<tilt::Lie> lie;
    bool operator==(const Reflection &o) const {
        return edge == o.edge && turn == o.turn && opacity == o.opacity && length == o.length && gap == o.gap && angle == o.angle &&
               perspective == o.perspective && skew == o.skew && blur == o.blur && lie == o.lie;
    }
    bool operator!=(const Reflection &o) const { return !(*this == o); }
};
// A panel's `plane` ("none", or tilt::Plane's a b d e g h) and `reflection-plane` ("none", or tilt::Lie's
// s b c); false, and `out` unchanged, for anything else: one that is seen from behind or edge on, or so much
// larger or nearer than any corner could be dragged to. None is nothing.
bool ParsePlane(const std::wstring &text, std::optional<tilt::Plane> *out);
bool ParseLie(const std::wstring &text, std::optional<tilt::Lie> *out);
// Whether `value` may be written for that attribute: an edge is none, bottom, top, left or right;
// turn a switch's (true, false, on, off); the rest are numbers in their ranges.
bool IsReflectionValue(const std::wstring &attribute, const std::wstring &value);
// Sets one attribute of `r` from a value IsReflectionValue takes; false, and `r` unchanged, if it
// does not take it.
bool SetReflection(Reflection *r, const std::wstring &attribute, const std::wstring &value);

// --- the skin with its settings applied --------------------------------------------------

enum class Align { Auto, Left, Center, Right };
// How a panel comes in once the logon screen's wallpaper is up: fading in, rising a little while
// it fades, growing a little while it fades, or at once.
enum class Enter { Fade, Rise, Zoom, None };
enum class Case { None, Upper, Lower };
// What is drawn behind a panel: a soft glow that fades out around the ink, or a plate with
// rounded corners around it.
enum class Shape { Glow, Plate };

// How a spectrum draws its bands: as bars, as a line through their tops, or as the area under
// that line; format 2's alone, as bars split into cells or as a dot at each band's tip. Format 2
// sets them in a row or round a circle (Spectrum::ring).
enum class Mode { Bars, Line, Area, Blocks, Dots };
// Which way the bands reach from where they start: up from the bottom, down from the top, or
// both ways from the middle. In a ring, up is outwards from its inner circle and down inwards
// from its outer one.
enum class Direction { Up, Down, Both };
// Where the bass is: at the left end, at the right, or in the middle with the treble at both ends.
enum class Bass { Left, Right, Middle };
// How a spectrum's colours lie: from its left end to its right, from where the bands start to where
// they reach, or each bar in the one colour its height reads off the gradient (a line or an area,
// which has no bars, as Vertical). Format 2 also: the whole gradient over each thing drawn, however
// high it is -- a bar, a dot or the area from its foot to its top, a line across its own width.
enum class Gradient { Horizontal, Vertical, Level, Own };

// A colour at a place along a gradient, `at` from 0 to 1.
struct Stop {
    float at = 0.0f;
    uint32_t color = 0xFFFFFFFF;  // 0xAARRGGBB
};
// "#RRGGBB[AA] P%, ...": one to eight colours, each at a place from 0% to 100%, the places in
// order. The value of a Colors setting and of a spectrum's `colors`.
bool ParseStops(const std::wstring &text, std::vector<Stop> *out);

// --- format 2's motion ------------------------------------------------------------------------
//
// A format 2 element may be turned, scaled and moved where the layout puts it, without moving
// anything else; may come in and go out with a transition when a block shows or hides it; and may
// change over time, easing toward each new value of an attribute (tween, spring) or playing
// keyframes (<animate>). Format 1's elements have none of this: their `key` is empty.

// How an attribute eases toward each new value: over `seconds`, easing out, or as a spring.
struct Motion {
    std::wstring attribute;  // as written, e.g. sweep
    bool spring = false;
    float seconds = 0.3f;                  // a tween's
    float stiffness = 0.15f, damping = 0.8f;  // a spring's
};

enum class Easing { Linear, Ease, In, Out, InOut };

// <animate>: an attribute played through `values` (two or more, as the attribute is written:
// numbers or colours), evenly spaced in time, over `duration` seconds after `delay`, `repeat`
// times (0: for ever), each time forwards, or with `alternate` forwards then backwards. After the
// last time the last value holds.
struct Animation {
    std::wstring attribute;
    std::vector<std::wstring> values;
    float duration = 1.0f, delay = 0.0f;
    int repeat = 1;
    bool alternate = false;
    Easing easing = Easing::Ease;
};

// How an element comes in or goes out when a block shows or hides it, after the screen first shows
// it: faded, rising a little, or growing a little, over `duration` seconds after `delay`. `None`:
// at once.
struct Transition {
    Enter kind = Enter::None;
    float duration = 0.3f, delay = 0.0f;
};

// What a format 2 panel, line or element carries besides its look.
struct Live {
    std::wstring key;  // the same element from one evaluation to the next; empty in format 1
    float rotate = 0.0f;         // degrees, clockwise, about `origin`
    float scale = 1.0f;          // about `origin`
    float dx = 0.0f, dy = 0.0f;  // em
    // The point of its box it turns and scales about, 0..8 row by row from the top left as anchors
    // are (4: the middle); in a free panel also the point `x` and `y` put where they say.
    int origin = 4;
    float x = 0.0f, y = 0.0f;  // em from a free panel's top left; elsewhere unused
    float fade = 1.0f;         // times its opacity, while it comes in or goes out
    std::vector<Motion> motions;
    std::vector<Animation> animations;
    Transition in, out;
    // Going out: the moment (SkinView's clock, seconds) it began to, kept drawn until it is gone.
    double leaving = -1.0;

    bool Transformed() const { return rotate != 0.0f || scale != 1.0f || dx != 0.0f || dy != 0.0f; }
};

// What a format 2 panel's ink is laid over what is under it with: CSS's blend modes, in
// css::BlendMode's order (a top-level <div>'s mix-blend-mode); the earlier markup's `blend` takes
// the first four.
enum class Blend {
    Normal, Multiply, Screen, Overlay, Darken, Lighten, ColorDodge, ColorBurn, HardLight, SoftLight,
    Difference, Exclusion, Hue, Saturation, Color, Luminosity
};
// How an image fills its box: whole inside it, covering it (cut at the sides), or stretched to it.
enum class Fit { Contain, Cover, Fill };

// A <spectrum>'s own attributes. Its length, corner radius, opacity and the space before it are a
// Text's, as a bar's are.
struct Spectrum {
    int bands = 64;
    float low = 40.0f, high = 16000.0f;  // Hz
    float sensitivity = 1.0f, smoothing = 0.5f;
    Mode mode = Mode::Bars;
    Direction direction = Direction::Up;
    Bass bass = Bass::Left;
    float height = 1.0f;   // em, as far as a band reaches
    float gap = 0.35f;     // between bars, as a share of each band's part of the length
    float floor = 0.05f;   // a band at rest, as a share of the height
    float stroke = 0.06f;  // em: the width of a line
    std::vector<Stop> stops{{0.0f, 0xFFFFFFFF}};  // its colours; one is a plain colour
    Gradient gradient = Gradient::Horizontal;
    float flow = 0.0f;  // seconds for the colours to slide once along the gradient and back; 0 still
    float idleOpacity = 1.0f;  // while nothing is heard, times the opacity
    float peak = 0.0f;         // the opacity of a mark held above each bar, times the opacity
    float inner = 0.5f;        // a ring's inner circle, as a share of its outer one (its box's)
    // Format 2's own. `ring`: the bands round a circle in place of a row. `cells`: how many cells
    // `Blocks` splits a band's whole reach into. `track`: the opacity, times the opacity, of each
    // band's whole reach drawn under it (bars and dots) or of its cells not lit (blocks); 0 none.
    // `spin`: seconds a ring takes to turn once, clockwise, or anticlockwise below 0; 0 still.
    // `waves`: how many crests a ring's line (or area) has, one even wave round it whose crests all
    // swell together with how loud the whole sound is; 0 follows the bands themselves. `drift`:
    // seconds the wave takes to travel once round the ring, clockwise, or anticlockwise below 0; 0
    // still.
    bool ring = false;
    int cells = 12;
    float track = 0.0f;
    float spin = 0.0f;
    int waves = 0;
    float drift = 0.0f;
};

// A text, a bar or a spectrum: what a line holds, in order.
struct Text {
    std::wstring name;   // t1, r1, a1 ...: where it is among the line's texts, bars or spectra
    std::optional<data::Condition> when;
    bool shown = true;   // false: left out entirely, as if the line did not hold it
    std::wstring value;  // may name data: {time}, {date} ...; a bar's is one fraction
    std::wstring font;   // empty: the default
    float size = 1.0f;   // em
    int weight = 400;
    bool italic = false;
    uint32_t color = 0xFFFFFFFF;  // 0xAARRGGBB
    float opacity = 1.0f;
    float tracking = 0.0f, space = 0.0f;  // em
    Case textCase = Case::None;
    bool hang = false;  // left out when the line is aligned
    float rise = 0.0f;  // em: how far above the line's baseline it sits; negative is below
    float max = 0.0f;   // em: wider words are cut short with an ellipsis; 0 is no limit
    bool tabular = false;  // every figure as wide as the others, so numbers keep their width

    bool bar = false;  // the rest is a bar's
    float length = 6.0f, thickness = 0.12f;  // em
    float radius = 0.5f;                     // of the thickness: 0.5 rounds the ends fully
    uint32_t track = 0xFFFFFFFF;             // the part not yet filled
    float trackOpacity = 0.25f;
    // Format 2's <slider> is a bar that can be dragged (Button::binds): `bar` is set too. `thumb` is
    // the diameter in em of a round knob, in its colour, at the end of what is filled; 0: none.
    bool slider = false;
    float thumb = 0.0f;

    bool spectrum = false;  // a spectrum: `audio`, and length, radius, opacity and space
    Spectrum audio;

    // Format 2 evaluates its texts before they are drawn: `value` is then the words themselves,
    // never filled in, and a bar's fraction is `fraction` (negative: none, so nothing is drawn).
    bool literal = false;
    float fraction = -1.0f;
    bool strike = false;  // a line through the words

    // Format 2's images and shapes, laid out in the line like a bar. An image's `value` is the
    // asset it shows (assets/...), `size` its height and `length` its width in em (0: as wide as
    // its proportions make it), `radius` its corners in em; it is fitted inside that box. A
    // shape's `figure` is rect, ellipse, ring, arc or line, in a box `length` wide and `size`
    // tall; `color` and `opacity` fill it, `stroke` outlines it; a ring or an arc runs from
    // `start` degrees (0 at the top, clockwise) through `sweep`, `thickness` em wide.
    bool image = false;
    bool shape = false;
    std::wstring figure;
    uint32_t stroke = 0xFFFFFFFF;
    float strokeWidth = 0.0f, strokeOpacity = 1.0f;  // em; 0: no outline
    float start = 0.0f, sweep = 360.0f;

    // An image: how it fills its box, and whether it is cut to the ellipse inside the box. An
    // animated one plays `segment` (ParseSegment; empty: all of it) round and round, or with `loop`
    // false once, holding its last frame; it starts again when the segment changes.
    Fit fit = Fit::Contain;
    bool ellipse = false;
    std::wstring segment;
    bool loop = true;
    // A path shape (figure "path"): SVG path data, drawn from `viewbox` (x, y, width, height; all
    // zero: the path's own bounds) fitted inside the box, its proportions kept.
    std::wstring path;
    float viewbox[4]{};
    std::vector<float> dash;  // em: dash, gap, dash ... along an outline; empty: solid
    std::vector<Stop> fill;   // a gradient filling a shape in place of `color`, along `angle`
    float angle = 90.0f;      // degrees: 0 points up, 90 to the right

    // A <chart> (`chart`, with `shape` set and figure "chart"): `series`, oldest first, drawn as a
    // `plot` -- line, area or bar -- in its box, from `low` up to `high` (kChartAuto: the series'
    // own smallest and largest). It has `slots` places (0: as many as the series has values), the
    // series standing at the right so a history that is still filling grows from the right; a bar
    // leaves `gap` of its place empty, rounded by `radius` em. `smooth` curves a line through its
    // points; an area is filled at `fillOpacity` of its opacity under a line `strokeWidth` em wide.
    // A value of kChartGap breaks a line.
    bool chart = false;
    std::wstring plot;
    std::vector<float> series;
    float low = kChartAuto, high = kChartAuto;
    int slots = 0;
    float gap = 0.2f, fillOpacity = 0.3f;
    bool smooth = false;

    // Format 2 words: wrapped to `max` em on at most `lines` lines (the last cut short with an
    // ellipsis), or with `scroll` a single line wider than `max` scrolling round at `speed` em a
    // second. An outline `outline` em wide outside the letters, and a glow `glow` em around them.
    int lines = 1;
    bool scroll = false;
    float speed = 2.0f;
    float outline = 0.0f, outlineOpacity = 1.0f;
    uint32_t outlineColor = 0xFF000000;
    float glow = 0.0f, glowOpacity = 0.8f;
    uint32_t glowColor = 0xFFFFFFFF;
    // Words that are one number easing toward each new value (tween or spring around the whole of
    // them): the number, and how many decimals it is written with.
    bool counts = false;
    double number = 0.0;
    int decimals = 0;

    Live live;
    // Format 2: the <button> it is part of, by its place in Resolved::buttons; -1 for none.
    int button = -1;
};

struct Line {
    float gap = 0.2f;  // em, from the line above's baseline to the top of this line's ink
    std::optional<data::Condition> when;
    bool shown = true;
    std::vector<Text> texts;
    float opacity = 1.0f;  // format 2: of everything on the line
    // In a free panel: the line only carries one element written straight in the panel, whose own
    // x, y and origin place it.
    bool wraps = false;
    Live live;
    // In a free panel: the <button> the line is, written straight in the panel and placed by its
    // own x and y (Resolved::buttons); -1 for none.
    int button = -1;
};

struct Shadow {
    float blur = 0.1f, opacity = 0.3f, x = 0.0f, y = 0.0f;  // em
    uint32_t color = 0xFF000000;
};

// A glow (format 2's ready-made <glow/>): what glows, grown by `spread` em, blurred in layers that reach
// out to `radius` em and added up, drawn behind it in its own colours or all in `color`. `strength` is
// how dense the light is: the higher, the further out it stays near solid; 0 draws none. `softness`,
// 0 to 1: from light that stays by what glows to light spread out evenly to the radius. `whiten`, 0 to
// 1: how far it turns white where it is densest, as a bright light does.
struct Glow {
    float strength = 1.0f, radius = 0.3f, spread = 0.0f, softness = 0.5f, whiten = 0.0f;  // radius and spread in em
    bool own = true;                                      // its own colours; false: `color`
    uint32_t color = 0xFFFFFFFF;
};
constexpr size_t kMaxGlows = 4;  // glows of one panel, or of one element
// The <glow/>'s values by its attributes' names (strength, radius, softness, spread, whiten, tint, color); a value that
// is not one of them leaves that one as it was.
void ReadGlow(const std::vector<std::pair<std::wstring, std::wstring>> &attributes, Glow *glow);
bool operator==(const Glow &a, const Glow &b);
inline bool operator!=(const Glow &a, const Glow &b) { return !(a == b); }
// How far past what glows its light reaches, em: what is drawn for it must have that much room.
inline float GlowReach(const Glow &g) { return g.strength > 0.0f ? g.radius + g.spread : 0.0f; }

// --- format 2's boxes ------------------------------------------------------------------------
//
// A format 2 component written with HTML elements and CSS (alc.h) is evaluated into one tree of
// boxes for each panel: every element with its computed style (css.h), the words between them, and
// what the replaced elements show. The component renderer lays the tree out (render/boxlayout.h)
// and paints it (render/boxpaint.h).

// An SVG's drawing: its shapes in its own units (the viewBox), as evaluated.
struct SvgShape {
    enum class Kind : uint8_t { Group, Path, Circle, Ellipse, Rect, Line, Polyline, Polygon };
    Kind kind = Kind::Path;
    std::wstring d;          // Path: SVG path data
    float a[6]{};            // Circle cx cy r; Ellipse cx cy rx ry; Rect x y width height rx ry; Line x1 y1 x2 y2
    std::vector<float> points;  // Polyline, Polygon: x y x y ...
    float transform[6]{1, 0, 0, 1, 0, 0};  // its transform attribute, as a 2D matrix a b c d e f
    float pathLength = 0.0f;  // 0: the shape's own length
    css::Style style;         // fill, stroke and the rest, inherited down the SVG
    std::vector<SvgShape> children;  // Group
};
bool operator==(const SvgShape &a, const SvgShape &b);

struct SvgGradient {
    std::wstring id;
    bool radial = false;
    bool userSpace = false;  // gradientUnits="userSpaceOnUse": its coordinates are the SVG's units
    float x1 = 0, y1 = 0, x2 = 1, y2 = 0;              // linear, from (x1, y1) to (x2, y2)
    float cx = 0.5f, cy = 0.5f, r = 0.5f, fx = 0.5f, fy = 0.5f;  // radial
    std::vector<std::pair<float, css::Color>> stops;  // offset 0..1, colour with its opacity
};
bool operator==(const SvgGradient &a, const SvgGradient &b);

struct Svg {
    float viewBox[4]{};  // x y width height; all zero: none, the shapes' own bounds are used
    std::vector<SvgShape> shapes;
    std::vector<SvgGradient> gradients;
};
bool operator==(const Svg &a, const Svg &b);

// One keyframe of an animation as it applies to one element: where it is, how it moves on from
// there, and the element's style with the keyframe's declarations applied.
struct BoxKeyframe {
    float offset = 0.0f;
    css::Timing timing;
    css::Style style;
};
// An animation an element plays (css::Animation), with the properties its keyframes set.
struct BoxAnimation {
    css::Animation animation;
    std::vector<std::wstring> properties;
    std::vector<BoxKeyframe> frames;  // by offset, with 0 and 1 filled in from the element's own style
};

// How a box bends what it shows of what is under it (css::Style::backdropFilter), as a thick piece of glass
// with a bevel all round its edge does: straight through in its middle, and towards its edge from further and
// further in. In hundredths of the display's height, so that the bevels of all the glass on it are as wide; on
// a box too small for that all of it is smaller (SkinView).
struct Lens {
    float width = 0.0f;  // how far in from its edge the bevel goes; 0 for flat glass
    float bend = 0.0f;   // how far in what its very edge shows lies
    float split = 0.0f;  // how much further for red, and less far for blue, as a share of that
    explicit operator bool() const { return width > 0.0f && bend > 0.0f; }
    bool operator==(const Lens &o) const { return width == o.width && bend == o.bend && split == o.split; }
    bool operator!=(const Lens &o) const { return !(*this == o); }
};

struct Box {
    enum class Kind : uint8_t { Element, Text, Break };
    Kind kind = Kind::Element;
    // Element: div, p, span, b, strong, i, em, s, small, img, button, input, svg, spectrum, chart;
    // ::before and ::after for the boxes those make; ::backdrop, ::edge and ::sheen for those of a
    // ready-made backdrop.
    std::wstring tag;
    // Element: its computed style. Text and Break: their parent's.
    css::Style style;
    // Text: the words, white space as the markup has it (the layout treats it as white-space says).
    std::wstring text;
    std::vector<Box> children;
    // img, spectrum, chart: what they draw, read as format 2's <image>, <spectrum> and <chart> are
    // (an image's `value` is its asset or picture). Not set for other elements.
    std::optional<Text> item;
    // svg: its drawing.
    std::shared_ptr<const Svg> svg;
    // input type="range": how full it is, 0..1; negative while the value is not known.
    float fraction = -1.0f;
    // A part of a ready-made backdrop: painted before its holder's own background, and not cut by what
    // the holder clips.
    bool behind = false;
    // Of a plate: it is as much wider than its insets say, on each side, as what its holder holds stands out there.
    bool encloses = false;
    // Of a plate: it is its holder itself, as large as its border box, whatever its insets say.
    bool fits = false;
    // Of those, a plate the panel's reflection is mirrored beyond, as it is beyond the panel's own.
    bool mirrors = false;
    // Of a plate made of glass that bends what is under it.
    Lens lens;
    // The gradient that fills the words in it which take one (css::Style::inked), over its border box,
    // its end colours going on past it. Words take that of the nearest box that has one.
    std::shared_ptr<const css::Gradient> letters;
    // What it carries besides its look: its key, the attributes that ease, its way in and out.
    Live live;
    // Its <button> or <input>, by its place in Resolved::buttons; -1 for none. An element with
    // pointer events of its own (on:pointerdown and the rest) has one too, and `pointer` says so:
    // the box itself is where it is pressed and hovered, while what it holds is not part of it.
    int button = -1;
    bool pointer = false;
    // The animations it plays (animation-name), resolved against its own style.
    std::vector<BoxAnimation> animations;
    // The glows of the <glow/> ready-made groups it extends: it and all it holds glowing.
    std::vector<Glow> glows;
    // A text whose words are one number in tween() or spring(): the number, and its decimals.
    bool counts = false;
    double number = 0.0;
    int decimals = 0;
};
bool operator==(const Box &a, const Box &b);
inline bool operator!=(const Box &a, const Box &b) { return !(a == b); }
// Whether two trees of boxes are the same but for how the element boxes whose keys `apart` holds are
// turned, moved, scaled and faded (transform, translate, rotate, scale, transform-origin, opacity): a
// renderer that draws such elements apart from the rest of their panel moves them as it puts the
// panel together, so that a change in these alone changes nothing it has drawn.
bool SameBoxesApart(const Box &a, const Box &b, const std::set<std::wstring> &apart);

struct Panel {
    int anchor = 1;        // 0..8, row by row from the top left
    float size = 10.0f;    // 1 em, in percent of the display's height
    float margin = 7.0f;   // percent of the display's shorter side
    float offsetX = 0.0f, offsetY = 0.0f;  // percent of the display's width and height
    // Format 2: whether the panel is pinned to its anchor, which a person can always set
    // (alc::IsPlacement): offsetX and margin are then percent of the display's height, as its size and
    // offsetY are, so that panels pinned to one corner stand as far apart on a display of any shape.
    bool pin = false;
    Align align = Align::Auto;
    std::vector<Line> lines;
    std::vector<Shadow> shadows;
    // Format 2: its glows, from the <glow/> ready-made groups it extends, all it draws glowing.
    std::vector<Glow> glows;
    float backdrop = 0.0f;  // opacity of what is behind the panel's ink
    uint32_t backdropColor = 0xFF000000;
    Shape backdropShape = Shape::Glow;
    float backdropRadius = 0.35f;                               // em, a plate's corners
    float backdropPaddingX = 0.6f, backdropPaddingY = 0.4f;     // em, from the ink to a plate's edge
    float opacity = 1.0f;  // of everything the panel draws
    std::optional<data::Condition> when;
    data::Date until;  // what until.* counts down to
    Enter enter = Enter::Fade;
    float enterDelay = 0.0f;     // seconds after the wallpaper is up
    float enterDuration = 0.4f;  // seconds

    // Format 2. A free panel puts each of its lines where its `x` and `y` say (Live), rather than
    // one under another; its box is `width` by `height` em from its top left, or with either 0
    // what its lines cover. `glass` blurs what is under a plate backdrop, em; `blend` lays the
    // panel over what is under it.
    bool free = false;
    float width = 0.0f, height = 0.0f;
    // Format 2: degrees the whole panel is turned clockwise about the middle of its box, which a
    // person can always set (alc::IsPlacement). Its anchor and offsets place the box as if it were
    // not turned, so turning it never moves it.
    float rotate = 0.0f;
    // Format 2: how the whole panel, its reflection too, is tilted once it is turned, which a person can
    // always set (alc::IsPlacement): degrees about a level line, its top going away from the viewer when
    // positive, and about an upright one, its right going away; and how strongly that shows perspective, 1
    // as from an eye 12 em away, 0 none. It is drawn flat and seen from an eye of its own (tilt.h).
    float rotateX = 0.0f, rotateY = 0.0f, perspective = 1.0f;
    // Or, in place of those three, the plane it is seen on (tilt::Plane, about the point its anchor holds, its
    // g and h per em), which a person gives it by its four corners.
    std::optional<tilt::Plane> plane;
    bool Tilted() const { return plane || rotateX != 0.0f || rotateY != 0.0f; }
    // Format 2: seconds the panel waits, from the moment the wallpaper is up, before anything of its
    // entrance begins, which a person can always set (alc::IsPlacement): its enter-delay counts from
    // the end of it, and its CSS animations and <animate>s start then (SkinView). 0 unless set.
    float delay = 0.0f;
    // Format 2: how many times as large as the component's markup makes it a theme or a person has made
    // the panel -- by its size, and by its width where it may be resized freely. 1 when no larger. One
    // made larger may run past the display; what does not fit at its own size is drawn smaller (SkinView).
    float grown = 1.0f;
    float glass = 0.0f;
    Blend blend = Blend::Normal;
    Live live;
    // Format 2: which <panel> of the markup it came from, from 1 (alc::Component::panels), so its
    // bounds carry the key the theme page sets it by. 0: the panel's place among those drawn.
    int part = 0;
    // Format 2: its reflection, from the <reflection/> ready-made group it extends (alc.h).
    Reflection reflection;
    // Format 2 written with HTML elements and CSS: the panel's top-level <div>, its boxes and all
    // they hold. `lines` is then empty; the panel's own fields above say only where it is placed
    // (anchor, size, margin, offsets, entrance) and what its ready-made groups draw.
    std::shared_ptr<const Box> root;
};

// Format 2: what pressing a <button> does. The elements it holds say which button they are part of
// (Text::button, Line::button); where they are drawn is where it can be pressed.
// A call of the component's backend that a <button> makes when it is pressed, held or wheeled
// over (on:press={service.finish(i)}): the function after "service." and its arguments, as they were
// when the placement was last evaluated, so as the person sees it. Empty `function`: none.
// With `script`, it is a function of the component's frontend script instead (on:press={next()}),
// named as the script names it.
struct Call {
    std::wstring function;
    std::vector<expr::Value> args;
    bool script = false;
    bool operator==(const Call &o) const;
    bool operator!=(const Call &o) const { return !(*this == o); }
};

struct Button {
    std::wstring key;  // the <button>'s Live key, so the same button is known from one evaluation to the next
    // The actions (alc::IsAction) for a press, a long press and the wheel; empty for none.
    std::wstring action, longpress, wheelUp, wheelDown;
    // A <slider>: the value it sets (alc::IsBindable), empty for a button. Pressing it or dragging
    // along it sets that value from where the pointer is along it; the wheel moves it by `step`,
    // a share of its length.
    std::wstring binds;
    float step = 0.02f;
    // A sound asset (alc::IsSoundPath) played each time it does one of its actions; empty for none.
    std::wstring sound;
    // What it calls of the component's backend instead of an action, for each of the four.
    Call callPress, callLongpress, callWheelUp, callWheelDown;
    // Its pointer events, as written on any element with HTML markup (on:pointerdown, on:pointerup,
    // on:pointerenter, on:pointerleave): an action or a call each, as for the four above. A call made
    // for a pointer event is given one more argument after its own, where the pointer is on the
    // element as shares of its box: a table { x = ..., y = ... } (press.h).
    std::wstring pointerDown, pointerUp, pointerEnter, pointerLeave;
    Call callPointerDown, callPointerUp, callPointerEnter, callPointerLeave;
    // Whether a press on it is the component's rather than a wake: always for a <button> and a
    // slider; for another element with pointer events, only when it has on:pointerdown or
    // on:pointerup. One with on:pointerenter and on:pointerleave alone is hovered, never pressed.
    bool presses = true;
};

// A format 2 component's <sound> as evaluated: it plays as it comes into the component, from one
// evaluation to the next, not when the screen first shows it.
struct Sound {
    std::wstring key;    // the element's Live key, so the same sound is known from one evaluation to the next
    std::wstring asset;  // alc::IsSoundPath
    float volume = 1.0f;
    bool operator==(const Sound &o) const { return key == o.key && asset == o.asset && volume == o.volume; }
};
constexpr size_t kMaxSounds = 16;  // in one evaluation of one component

struct Resolved {
    std::vector<Panel> panels;
    std::vector<Button> buttons;
    std::vector<Sound> sounds;
    // The locale its words are in, where the component has a language of its own (<datetime/>); empty for the clock's.
    std::wstring language;
    // A format 2 component's images (alcrender.h), for the images its panels show.
    std::shared_ptr<const alc::Images> images;
    // The pictures from data its images show (alc::IsDataPicture), by the value their src has.
    std::map<std::wstring, data::Picture> pictures;
};

Resolved Resolve(const Skin &skin, const Values &values);
// The same, with a format 2 component evaluated as the logon screen evaluates it: with the clock
// settings `style`, in the signed-in person's regional format `format` as Windows has it (FormatFor
// puts it in the clock settings' language, as SkinView::Set does). What it writes of the time and
// the date, the words t() gives and Locale, and anything it picks by Time.language follow them.
// Without them, Resolve evaluates it with the clock settings as they come and this computer's own
// format: a picture that does not show the clock settings someone chose. Format 1 fills in its
// words where it is drawn, from the style and format given there, and resolves the same either way.
Resolved Resolve(const Skin &skin, const Values &values, const ClockStyle &style, const RegionalFormat &format);
// The same, with a format 2 component reading `data` in place of the made-up data previews show, and
// `user` as the name of the person signed in (Session.user): as that person's own lock screen would
// show it now -- the settings app's lock-screen preview. Format 1 reads its data where it is drawn,
// and resolves the same either way.
Resolved Resolve(const Skin &skin, const Values &values, const ClockStyle &style, const RegionalFormat &format,
                 const data::Snapshot &data, const std::wstring &user);
// A format 2 component placed with `values`, and what previews evaluate it with besides the moment,
// the data and the person: its images, its own data (its Feed modules' samples where the skin is
// `sampled`, else what UsePreviewStores gives; null when it reads none), the pictures its <picture>
// settings name, read from the library as the lock screen reads them, and whether one with none
// chosen shows the sample (the skin's `samples`, which `pictures` then holds as alc::kSamplePicture).
// Resolve evaluates one of these once; the settings app's moving previews evaluate one again and
// again (skinpreview.h LivePreview). Empty (no instance) for format 1.
struct PreviewPlacement {
    std::shared_ptr<const alc::Instance> instance;
    std::shared_ptr<const alc::Images> images;  // the instance's
    std::shared_ptr<const expr::Value> store;
    std::shared_ptr<const std::map<std::wstring, data::Picture>> pictures;
    bool samples = false;
};
PreviewPlacement PlaceForPreview(const Skin &skin, const Values &values);
bool operator==(const Resolved &a, const Resolved &b);
bool SamePanel(const Panel &a, const Panel &b);
inline bool operator!=(const Resolved &a, const Resolved &b) { return !(a == b); }
// Whether a panel holds a spectrum (in its lines, or a <spectrum> anywhere among its boxes), so the
// logon screen has to listen to its output device.
bool Listens(const Panel &panel);
bool Listens(const Resolved &skin);
// Whether a panel holds something that can move on its own, with nothing it reads changing: a CSS
// animation on one of its boxes (playing or paused: a paused one may play once what it reads
// changes), an <animate>, or words that scroll round (text-overflow: -al-marquee, a text's
// `scroll`). A picture of one moment shows such a panel stopped where that moment had it: the
// settings app draws these panels from frames instead, as the logon screen draws them. Transitions
// are not counted, as they move only when what the panel shows changes; nor are animated images,
// which a picture of one moment shows at their poster (SkinView::SetPosters).
bool MovesOnItsOwn(const Panel &panel);
// What `skin` is laid over what is under it with: its first panel's that blends. A picture of it alone
// over nothing has nothing to blend with: whoever lays that over a picture blends it there.
Blend BlendOf(const Resolved &skin);
// A blend as CSS's mix-blend-mode names it.
const wchar_t *CssName(Blend blend);
// How opaque what a panel draws behind its words is: format 1's backdrop; in a panel written with
// HTML elements, the most opaque box its top-level <div> paints below its content (positioned at a
// negative z-index), such as a plate or glow drawn by ::before.
float Backdrop(const Panel &panel);

// The data a text may name.
bool IsDataName(const std::wstring &name);
// The sources of the data the component shows or tests, besides the clock, in data::Source order.
std::vector<data::Source> SourcesOf(const Skin &skin);

// --- format 2's elements --------------------------------------------------------------------
//
// A format 2 component (alc.h) is evaluated into the same panels, lines and texts. Its panel,
// line, text, bar, spectrum, shadow and backdrop take the attributes format 1's do, written and
// read the same way, except those format 2 says otherwise: the words are inside <text>, blocks
// decide what is shown, and settings are read in expressions, so there is no label, when, show,
// until or text value; a bar's value is a number from 0 to 1; and a text may be struck through.

// Whether `element` takes `attribute` in format 2.
bool TakesAttribute(const std::wstring &element, const std::wstring &attribute);
// Whether `value` is one that attribute can be.
bool IsAttributeValue(const std::wstring &element, const std::wstring &attribute, const std::wstring &value);

// An element's attributes once evaluated, by name. Values the attribute cannot be are passed
// over, so the attribute keeps its default.
using Evaluated = std::vector<std::pair<std::wstring, std::wstring>>;
void ReadPanel(const Evaluated &attributes, Panel *panel);  // the panel's own attributes only
void ReadLine(const Evaluated &attributes, Line *line);     // the line's own attributes only
// A text, bar or spectrum (`element`), its value left to the caller.
void ReadText(const std::wstring &element, const Evaluated &attributes, Text *text);
// A <chart>'s values: numbers apart by spaces or commas, "-" for a missing one, one to kMaxSeries.
bool ParseSeries(const std::wstring &text, std::vector<float> *out);
// What part of an animated image an <image> plays (its `segment`): the whole of it (empty), a part
// it names (a Lottie animation's marker), its frames `from` to `to` counted from 0 ("12-30", or
// "4" for one), or the frames showing from `from` to `to` seconds into it ("0.5s-1.25s", or "2s").
// A value that reads as frames or seconds is taken as such, never as a name.
struct Segment {
    enum class Kind { Whole, Name, Frames, Seconds } kind = Kind::Whole;
    std::wstring name;
    double from = 0.0, to = 0.0;
};
constexpr double kMaxSegmentFrame = 99999.0, kMaxSegmentSeconds = 3600.0;
// False for a value that is none of these: a name must be alc::IsSegmentName, numbers within the
// limits above, the second no less than the first.
bool ParseSegment(const std::wstring &value, Segment *out);
void ReadShadow(const Evaluated &attributes, Shadow *shadow);
void ReadBackdrop(const Evaluated &attributes, Panel *panel);
// <animate>'s own attributes (`attribute`, `values` or `from` and `to`, `duration`, `delay`,
// `repeat`, `direction`, `easing`), evaluated, for an element of `element`. False when it has no
// attribute that element can animate, or fewer than two values that attribute can be.
bool ReadAnimation(const std::wstring &element, const Evaluated &attributes, Animation *out);
// Whether `attribute` of a format 2 `element` is drawn from a number or a colour that can ease
// (tween, spring) or be animated: 1 a number, 2 a colour, 0 neither.
int Animatable(const std::wstring &element, const std::wstring &attribute);
// The element a Text is (text, bar, spectrum, image or shape).
const wchar_t *ElementOf(const Text &text);

// The number or colour `attribute` of an element is drawn from, to ease or animate it: null when it
// is not one (Animatable). A <backdrop>'s attributes are its panel's.
float *NumberOf(Panel &panel, const std::wstring &element, const std::wstring &attribute);
float *NumberOf(Line &line, const std::wstring &attribute);
float *NumberOf(Text &text, const std::wstring &attribute);
uint32_t *ColorOf(Panel &panel, const std::wstring &element, const std::wstring &attribute);
uint32_t *ColorOf(Text &text, const std::wstring &attribute);
// One of `values` as Animatable says the attribute takes it.
bool NumberValue(const std::wstring &value, float *out);
bool ColorValue(const std::wstring &value, uint32_t *out);
// SVG path data (M L H V C S Q T A Z, absolute and relative) as the drawing commands it says, in
// absolute coordinates: move, line, cubic (three points), close. False when it does not read or
// holds more than 2048 commands.
struct PathStep {
    enum class Kind { Move, Line, Cubic, Close } kind = Kind::Move;
    float x[3]{}, y[3]{};
};
bool ParsePath(const std::wstring &data, std::vector<PathStep> *out);
// An SVG transform attribute (matrix, translate, scale, rotate with its optional centre, skewX,
// skewY, apart by spaces or commas) as one 2D matrix a b c d e f: x' = a x + c y + e,
// y' = b x + d y + f. False when it does not read.
bool ParseSvgTransform(const std::wstring &text, float out[6]);
// A list of numbers apart by spaces or commas, as SVG writes points and viewBox; false when anything
// else is in it or it holds more than `most`.
bool ParseNumbers(const std::wstring &text, std::vector<float> *out, size_t most = 4096);

// --- the format, described ---------------------------------------------------------------
//
// Every attribute each element may carry, as Parse checks it, for documentation and tools
// (parser/src/reference.cpp). Reading a component does not go through this.

struct AttributeInfo {
    std::wstring element, name;  // e.g. text, weight
    // How the value is written: number, count (a whole number), color, colors, font, weight,
    // words (one of `words`), label, template, fraction, condition or date.
    std::wstring type;
    double min = 0, max = 0;          // number, count
    std::vector<std::wstring> words;  // words; for a weight, the names it may be given by
    bool adjustable = false;          // may be adjusted element by element (p1.l1.t1.weight)
    std::wstring fallback;            // what it is when not written; empty when nothing is drawn for it
};
// Panel, line, text, bar, spectrum, shadow and backdrop, each attribute in the reader's order.
std::vector<AttributeInfo> Attributes();

}  // namespace animelogon::skin
