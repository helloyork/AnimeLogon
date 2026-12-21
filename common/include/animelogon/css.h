// The styles of format 2 components: CSS, as a browser reads it, for the elements a component.alc
// writes (alc.h). A component styles its elements with a <style> sheet, a style="..." attribute on
// an element, style:property={...} and class:name={...} directives, and the presentation attributes
// of SVG elements; this module reads all of them, matches selectors, cascades, inherits and computes
// each element's values. Laying the elements out and drawing them is the component renderer's
// (render/boxlayout.h, render/boxpaint.h).
//
// What is CSS here and what is not:
//   - Names, values, initial values, inheritance, selectors, specificity and shorthands are CSS's.
//     Whatever is not supported is refused where it is written, with the reason, rather than
//     ignored as a browser would: a component states what it means, and a typo is not silently
//     lost. Values computed from expressions (style="opacity: {x}") are checked as they are
//     evaluated, and one that does not read leaves its property as if it were not written.
//   - Lengths are relative to the panel they are in: rem is the panel's font size (its size, a
//     share of the display's height), px is a sixteenth of it, em the element's own font size.
//     vw, vh, vmin and vmax are the display's.
//   - Properties AnimeLogon adds start with -al-: text-overflow: -al-marquee and
//     -al-marquee-speed.
//   - A sheet holds no expressions: it is read once, when the component is imported.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace animelogon::css {

// --- values ----------------------------------------------------------------------------------

struct Calc;

// A length as an element's values hold it once computed: an amount of the panel's font size (rem;
// px, em and the absolute units become rem), a share of whatever the property takes percentages of
// (pct, 0..100 for 100 %), and shares of the display (vw, vh, vmin, vmax, each 0..100 for all of
// it). calc() of these adds up into one such length; min(), max() and clamp() keep `calc`, a tree
// resolved when the layout knows what a percentage is of.
struct Length {
    enum class Kind : uint8_t {
        Value,
        Auto,
        None,         // max-width: none, and the like
        MinContent,   // width: min-content
        MaxContent,   // width: max-content
        FitContent,   // width: fit-content
        Normal,       // gap: normal, letter-spacing: normal
    };
    Kind kind = Kind::Value;
    float rem = 0.0f, pct = 0.0f, vw = 0.0f, vh = 0.0f, vmin = 0.0f, vmax = 0.0f;
    std::shared_ptr<const Calc> calc;

    static Length Auto() { Length l; l.kind = Kind::Auto; return l; }
    static Length Rem(float v) { Length l; l.rem = v; return l; }
    static Length Pct(float v) { Length l; l.pct = v; return l; }
    bool IsValue() const { return kind == Kind::Value; }
    bool IsZero() const { return kind == Kind::Value && !calc && rem == 0 && pct == 0 && vw == 0 && vh == 0 && vmin == 0 && vmax == 0; }
    bool HasPercent() const;
    // In pixels: `em` pixels to the panel's font size, `basis` pixels for 100 %, a display `width`
    // by `height` pixels. Auto and the other keywords are 0.
    float Px(float em, float basis, float width, float height) const;
};
bool operator==(const Length &a, const Length &b);
inline bool operator!=(const Length &a, const Length &b) { return !(a == b); }

// One node of a min(), max() or clamp() (or a calc() that holds one).
struct Calc {
    enum class Op : uint8_t { Value, Add, Sub, Mul, Div, Min, Max, Clamp };
    Op op = Op::Value;
    Length value;          // Value: a length (without calc)
    float number = 0.0f;   // Value: a plain number, when `isNumber`
    bool isNumber = false;
    std::vector<std::shared_ptr<const Calc>> args;
};

// sRGB, straight alpha, each 0..1.
struct Color {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
    static Color Rgba(float r, float g, float b, float a = 1.0f) { return Color{r, g, b, a}; }
    uint32_t Argb() const;  // 0xAARRGGBB
};
bool operator==(const Color &a, const Color &b);
inline bool operator!=(const Color &a, const Color &b) { return !(a == b); }

// A colour stop of a gradient: its colour and where it is along the gradient line, a length or a
// percentage (for a conic gradient a percentage of the turn, or an angle as `degrees`); none for a
// stop placed between its neighbours. A stop of only a position is a colour hint.
struct ColorStop {
    Color color;
    bool hint = false;
    std::optional<Length> at;
    std::optional<float> degrees;
};

struct Gradient {
    enum class Kind : uint8_t { Linear, Radial, Conic };
    Kind kind = Kind::Linear;
    bool repeating = false;
    // Linear: the direction in degrees (180: to bottom), or towards a corner (`corner`, then
    // `angle` is ignored: to top right is corner 1 0 ...). Conic: where it starts, degrees.
    float angle = 180.0f;
    int cornerX = 0, cornerY = 0;  // -1 left/top, 1 right/bottom, 0 none
    // Radial: a circle or an ellipse, sized to the box by a keyword or by lengths.
    bool circle = false;
    enum class Extent : uint8_t { FarthestCorner, ClosestSide, ClosestCorner, FarthestSide, Explicit };
    Extent extent = Extent::FarthestCorner;
    Length radiusX, radiusY;
    // Radial and conic: the centre (50% 50% unless given).
    Length atX = Length::Pct(50), atY = Length::Pct(50);
    std::vector<ColorStop> stops;
};

// What an image value names: nothing, a gradient, or a picture: one of the component's assets
// (url(assets/...)), or a picture from data an expression of the markup gave (url({Media.cover}),
// whose url is then the data picture's value; Sources::pictures).
struct Image {
    enum class Kind : uint8_t { None, Gradient, Url };
    Kind kind = Kind::None;
    Gradient gradient;
    std::wstring url;
};

// A box-shadow, a text-shadow or a drop-shadow().
struct Shadow {
    Length x, y, blur, spread;
    Color color;
    bool currentColor = true;  // no colour written: the element's colour
    bool inset = false;
};

struct Filter {
    enum class Kind : uint8_t { Blur, Brightness, Contrast, Grayscale, HueRotate, Invert, Opacity, Saturate, Sepia, DropShadow };
    Kind kind = Kind::Blur;
    float amount = 0.0f;  // a share (1 for 100 %), or degrees for hue-rotate
    Length radius;        // blur
    Shadow shadow;        // drop-shadow
};

struct TransformFunction {
    enum class Kind : uint8_t { Translate, Scale, Rotate, Skew, Matrix };
    Kind kind = Kind::Translate;
    Length x, y;       // translate: lengths, percentages of the element's own box
    float a[6]{};      // scale: x y; rotate: degrees; skew: x y degrees; matrix: a b c d e f
};

// How a transition or an animation moves between values.
struct Timing {
    enum class Kind : uint8_t { CubicBezier, Steps };
    Kind kind = Kind::CubicBezier;
    float x1 = 0.25f, y1 = 0.1f, x2 = 0.25f, y2 = 1.0f;  // ease
    int steps = 1;
    enum class Jump : uint8_t { End, Start, None, Both };
    Jump jump = Jump::End;
    // Where the motion is at `t` (0..1) of its time.
    float At(float t) const;
};

struct Transition {
    std::wstring property;  // a property's name, or "all"
    float duration = 0.0f, delay = 0.0f;  // seconds
    Timing timing;
};

struct Animation {
    std::wstring name;  // @keyframes
    float duration = 0.0f, delay = 0.0f;
    Timing timing;
    float iterations = 1.0f;  // infinite: HUGE_VALF
    enum class Direction : uint8_t { Normal, Reverse, Alternate, AlternateReverse };
    Direction direction = Direction::Normal;
    enum class Fill : uint8_t { None, Forwards, Backwards, Both };
    Fill fill = Fill::None;
    bool paused = false;
};

// The box a background is cut to (background-clip) or placed against (background-origin). Text cuts
// only: the background fills the letters of the element's words and of the in-flow elements it
// holds, inside its border box, rather than the box.
enum class BoxEdge : uint8_t { Border, Padding, Content, Text };

struct BackgroundSize {
    enum class Kind : uint8_t { Auto, Cover, Contain, Explicit };
    Kind kind = Kind::Auto;
    Length width = Length::Auto(), height = Length::Auto();
};

// One layer of an element's background, as Style::Backgrounds puts its lists together.
struct BackgroundLayer {
    Image image;
    BackgroundSize size;
    Length x = Length::Pct(0), y = Length::Pct(0);
    bool repeatX = true, repeatY = true;
    BoxEdge clip = BoxEdge::Border, origin = BoxEdge::Padding;
};

// How an SVG element fills or strokes: nothing, a colour, or a gradient of its <defs> by id.
struct Paint {
    enum class Kind : uint8_t { None, Color, CurrentColor, Url };
    Kind kind = Kind::None;
    Color color;
    std::wstring url;  // the id, without '#'
};

// --- what a property is ------------------------------------------------------------------------

enum class Display : uint8_t { Block, Inline, InlineBlock, Flex, InlineFlex, None, Contents };
enum class Position : uint8_t { Static, Relative, Absolute };
enum class BoxSizing : uint8_t { ContentBox, BorderBox };
enum class Overflow : uint8_t { Visible, Hidden, Clip };
enum class Visibility : uint8_t { Visible, Hidden };
enum class FlexDirection : uint8_t { Row, RowReverse, Column, ColumnReverse };
enum class FlexWrap : uint8_t { NoWrap, Wrap, WrapReverse };
// justify-content, align-content, align-items and align-self, as the values they take.
enum class Align : uint8_t { Auto, Normal, Stretch, Start, End, Center, Baseline, LastBaseline, SpaceBetween, SpaceAround, SpaceEvenly };
enum class BorderStyle : uint8_t { None, Hidden, Solid, Dashed, Dotted };
enum class FontStyle : uint8_t { Normal, Italic, Oblique };
enum class TextAlign : uint8_t { Start, End, Left, Right, Center, Justify, MatchParent };
enum class TextTransform : uint8_t { None, Uppercase, Lowercase, Capitalize };
enum class WhiteSpace : uint8_t { Normal, NoWrap, Pre, PreWrap, PreLine };
enum class TextOverflow : uint8_t { Clip, Ellipsis, Marquee };
enum class VerticalAlign : uint8_t { Baseline, Sub, Super, TextTop, TextBottom, Middle, Top, Bottom, Length };
enum class TextBoxTrim : uint8_t { None, Start, End, Both };
enum class TextEdge : uint8_t { Auto, Text, Cap, Ex, Ideographic, IdeographicInk, Alphabetic };
enum class BlendMode : uint8_t {
    Normal, Multiply, Screen, Overlay, Darken, Lighten, ColorDodge, ColorBurn, HardLight, SoftLight,
    Difference, Exclusion, Hue, Saturation, Color, Luminosity
};
enum class ObjectFit : uint8_t { Fill, Contain, Cover, None, ScaleDown };
enum class WordBreak : uint8_t { Normal, BreakAll, KeepAll };
enum class LineCap : uint8_t { Butt, Round, Square };
enum class LineJoin : uint8_t { Miter, Round, Bevel };

// An element's values once computed: what the layout and the drawing read. Lengths are still
// lengths (Length); everything relative to the font size or to another value has been resolved,
// and inherited values have been taken from the parent.
struct Style {
    // Box
    Display display = Display::Inline;
    Position position = Position::Static;
    BoxSizing boxSizing = BoxSizing::ContentBox;
    Length width = Length::Auto(), height = Length::Auto();
    Length minWidth = Length::Auto(), minHeight = Length::Auto();
    Length maxWidth = Length{Length::Kind::None}, maxHeight = Length{Length::Kind::None};
    float aspectRatio = 0.0f;  // width / height; 0: auto
    Length margin[4], padding[4];  // top, right, bottom, left
    Length inset[4] = {Length::Auto(), Length::Auto(), Length::Auto(), Length::Auto()};
    Length borderWidth[4];
    BorderStyle borderStyle[4] = {BorderStyle::None, BorderStyle::None, BorderStyle::None, BorderStyle::None};
    Color borderColor[4];
    bool borderCurrentColor[4] = {true, true, true, true};
    Length radius[4][2];  // top-left, top-right, bottom-right, bottom-left; horizontal, vertical
    Overflow overflowX = Overflow::Visible, overflowY = Overflow::Visible;
    Length clipMargin;  // overflow-clip-margin: how far past its padding box `overflow: clip` paints
    Visibility visibility = Visibility::Visible;
    int zIndex = 0;
    bool zAuto = true;

    // Flex
    FlexDirection flexDirection = FlexDirection::Row;
    FlexWrap flexWrap = FlexWrap::NoWrap;
    Align justifyContent = Align::Normal, alignItems = Align::Normal, alignSelf = Align::Auto, alignContent = Align::Normal;
    Length rowGap = Length{Length::Kind::Normal}, columnGap = Length{Length::Kind::Normal};
    float flexGrow = 0.0f, flexShrink = 1.0f;
    Length flexBasis = Length::Auto();
    int order = 0;

    // Text (inherited)
    Color color = Color::Rgba(1, 1, 1);  // white on the wallpaper, as every component starts
    // Its words take the gradient of the text effects around them (skin::Box::letters) in place of
    // `color`: inherited with it, until a rule or a style of the component's own gives a colour
    // (Sources::ink).
    bool inked = false;
    std::vector<std::wstring> fontFamily;  // names as written; generic families as their keyword
    Length fontSize = Length::Rem(1);      // never a percentage once computed
    int fontWeight = 400;
    FontStyle fontStyle = FontStyle::Normal;
    // OpenType features by tag: font-variant-numeric's, and font-feature-settings', which win.
    std::vector<std::pair<std::wstring, int>> numericFeatures, featureSettings;
    Length letterSpacing = Length{Length::Kind::Normal}, wordSpacing = Length{Length::Kind::Normal};
    // line-height: normal (kind Normal), a number (lineHeightNumber > 0, inherited as a number),
    // or a length.
    Length lineHeight = Length{Length::Kind::Normal};
    float lineHeightNumber = 0.0f;
    TextAlign textAlign = TextAlign::Start;
    TextTransform textTransform = TextTransform::None;
    WhiteSpace whiteSpace = WhiteSpace::Normal;
    std::vector<Shadow> textShadow;
    Length textStrokeWidth;
    Color textStrokeColor;
    bool textStrokeCurrentColor = true;
    bool paintStrokeFirst = false;  // paint-order: stroke
    TextEdge textBoxOver = TextEdge::Auto, textBoxUnder = TextEdge::Auto;  // text-box-edge (inherited)
    WordBreak wordBreak = WordBreak::Normal;
    bool breakAnywhere = false;  // overflow-wrap: anywhere or break-word

    // Text (not inherited)
    bool underline = false, overline = false, lineThrough = false;
    BorderStyle decorationStyle = BorderStyle::Solid;
    Color decorationColor;
    bool decorationCurrentColor = true;
    Length decorationThickness = Length::Auto();
    TextOverflow textOverflow = TextOverflow::Clip;
    Length marqueeSpeed = Length::Rem(2);  // per second
    int lineClamp = 0;  // 0: none
    VerticalAlign verticalAlign = VerticalAlign::Baseline;
    Length verticalShift;  // VerticalAlign::Length, or a percentage of the line height
    TextBoxTrim textBoxTrim = TextBoxTrim::None;

    // Background and effects. The background's lists are as written; Backgrounds() lines them up
    // into layers, repeating the shorter lists as CSS does.
    Color backgroundColor;
    std::vector<Image> backgroundImage;  // empty: none
    std::vector<BackgroundSize> backgroundSize{BackgroundSize{}};
    std::vector<std::pair<Length, Length>> backgroundPosition{{Length::Pct(0), Length::Pct(0)}};
    std::vector<std::pair<bool, bool>> backgroundRepeat{{true, true}};
    std::vector<BoxEdge> backgroundClip{BoxEdge::Border}, backgroundOrigin{BoxEdge::Padding};
    std::vector<BackgroundLayer> Backgrounds() const;  // the first drawn on top, as CSS lists them
    std::vector<Shadow> boxShadow;
    float opacity = 1.0f;
    std::vector<Filter> filter, backdropFilter;
    BlendMode blend = BlendMode::Normal;
    bool isolate = false;

    // Transforms
    std::vector<TransformFunction> transform;
    std::optional<std::pair<Length, Length>> translate;
    std::optional<float> rotate;  // degrees
    std::optional<std::pair<float, float>> scale;
    Length originX = Length::Pct(50), originY = Length::Pct(50);

    // Images
    ObjectFit objectFit = ObjectFit::Fill;
    Length objectX = Length::Pct(50), objectY = Length::Pct(50);

    // Motion, as the longhands' lists are written; Transitions() and Animations() line them up.
    std::vector<std::wstring> transitionProperty{L"all"};
    std::vector<float> transitionDuration{0.0f}, transitionDelay{0.0f};
    std::vector<Timing> transitionTiming{Timing{}};
    std::vector<std::wstring> animationName;  // empty: none
    std::vector<float> animationDuration{0.0f}, animationDelay{0.0f}, animationIterations{1.0f};
    std::vector<Timing> animationTiming{Timing{}};
    std::vector<Animation::Direction> animationDirection{Animation::Direction::Normal};
    std::vector<Animation::Fill> animationFill{Animation::Fill::None};
    std::vector<bool> animationPaused{false};
    std::vector<Transition> Transitions() const;
    std::vector<Animation> Animations() const;

    // SVG (fill and stroke are inherited, as in SVG)
    Paint fill = Paint{Paint::Kind::Color, Color::Rgba(0, 0, 0)};
    Paint stroke;
    float fillOpacity = 1.0f, strokeOpacity = 1.0f;
    float strokeWidth = 1.0f;  // user units
    std::vector<float> dashArray;
    float dashOffset = 0.0f;
    LineCap lineCap = LineCap::Butt;
    LineJoin lineJoin = LineJoin::Miter;

    // The rest
    bool pointerEvents = true;
    Color accentColor;
    bool accentAuto = true;
    bool appearanceNone = false;
    // ::before and ::after: their words; `hasContent` false for none (no box).
    bool hasContent = false;
    std::wstring content;

    // Custom properties (--name), inherited, as their tokens' text.
    std::shared_ptr<const std::map<std::wstring, std::wstring>> custom;
};
bool operator==(const Style &a, const Style &b);
inline bool operator!=(const Style &a, const Style &b) { return !(a == b); }
bool operator==(const Gradient &a, const Gradient &b);
bool operator==(const Image &a, const Image &b);
bool operator==(const Shadow &a, const Shadow &b);
bool operator==(const Filter &a, const Filter &b);
bool operator==(const TransformFunction &a, const TransformFunction &b);
bool operator==(const Timing &a, const Timing &b);
bool operator==(const BackgroundSize &a, const BackgroundSize &b);
bool operator==(const Paint &a, const Paint &b);

// The style of an element no rule touches, as the cascade starts from for the root.
const Style &InitialStyle();

// --- sheets ------------------------------------------------------------------------------------

// Where a declaration or a rule was written: a line of the text read (from 1).
struct Error {
    int line = 0;
    std::wstring message;
    bool unknown = false;  // a property this version does not know, rather than one it refuses for a reason
};

// One declaration: a property (a longhand, a shorthand or a custom --name) and its value, as the
// text of its tokens. `placeholders` counts the expressions of a style="..." template that stand in
// the value (written as kPlaceholder), which can only be read once they are evaluated.
struct Declaration {
    std::wstring property;
    std::wstring value;
    int line = 0;
    bool hasPlaceholder = false;
};
// What stands for an expression in a style="..." attribute while it is read at import.
constexpr wchar_t kPlaceholder = 0xE000;

struct Selector;

struct Rule {
    std::vector<std::shared_ptr<const Selector>> selectors;
    std::vector<Declaration> declarations;
    int line = 0;
};

struct Keyframe {
    std::vector<float> offsets;  // 0..1, as written (from 0, to 1, percentages)
    std::vector<Declaration> declarations;
    std::optional<Timing> timing;  // animation-timing-function in the keyframe
};

struct Keyframes {
    std::wstring name;
    std::vector<Keyframe> frames;
    int line = 0;
};

struct Sheet {
    std::vector<Rule> rules;
    std::vector<Keyframes> keyframes;
    const Keyframes *FindKeyframes(std::wstring_view name) const;
};

// Reads a sheet: rules and @keyframes. `firstLine` is the line of the file the text starts on, so
// errors name the file's lines. False, with `error`, for anything not supported or not CSS.
bool ParseSheet(std::wstring_view text, int firstLine, Sheet *out, Error *error);
// Reads a declaration list (a style="..." attribute, kPlaceholder for each expression in it). With
// `pictures` it is read once its expressions are filled in: a url() may name the pictures from data
// among them (Sources::pictures), and never an expression left unfilled.
bool ParseDeclarations(std::wstring_view text, int line, std::vector<Declaration> *out, Error *error,
                       const std::set<std::wstring> *pictures = nullptr);
// Whether `name` is a property this module takes (longhand, shorthand or --custom), and why not.
bool IsProperty(std::wstring_view name, std::wstring *why = nullptr, bool *unknown = nullptr);
// Whether `value` is one `property` takes (a value holding var() is taken: it is read once
// computed). `why` says what is wrong. Read as the markup is read at import, so a url() whose
// address is one expression of a style="..." template, url(kPlaceholder), is taken: what it names
// is known once the expression is evaluated.
bool IsValue(std::wstring_view property, std::wstring_view value, std::wstring *why = nullptr);
// The addresses the url() functions of `value` name, in order, as written (quoted or not).
std::vector<std::wstring> Urls(std::wstring_view value);
// Whether the property's value can move smoothly from one value to another (transition, keyframes).
bool IsAnimatable(std::wstring_view property);
// Every property this module takes, longhands and shorthands, for the format's reference.
std::vector<std::wstring> PropertyNames();
// The properties of CSS it refuses where they are written, each with what to write instead.
std::vector<std::pair<std::wstring, std::wstring>> RefusedProperties();

// --- matching and computing ----------------------------------------------------------------------

enum class Pseudo : uint8_t { None, Before, After };

// An element as selectors see it: its tag, id and classes, where it is among its parent's element
// children (from 1), and the states it is in.
struct Element {
    std::wstring tag;
    std::wstring id;
    std::vector<std::wstring> classes;
    const Element *parent = nullptr;
    const Element *previous = nullptr;  // the element child of the same parent just before it
    size_t index = 1, count = 1;        // among its parent's element children
    bool hover = false, active = false;
    std::vector<std::wstring> states;  // :state(pending)
    bool HasClass(std::wstring_view name) const;
};

struct Specificity {
    int a = 0, b = 0, c = 0;
};
bool operator<(const Specificity &x, const Specificity &y);

// The most compound selectors one selector chains with combinators (".a > b span" is three); a sheet
// with a longer one is refused where it is written.
constexpr size_t kMaxCompounds = 16;

// The work styling the elements of one evaluation of a component may take, in steps (Sources::budget):
// - each selector of the component's sheet tried at an element, and each compound selector tried at
//   another element across a combinator, take one;
// - each declaration applied -- the sheet's, an SVG element's presentation attributes, an element's
//   own style, a keyframe's -- takes kDeclarationSteps, and each keyframe made kKeyframeSteps;
// - the custom properties an element declares take one for each 16 characters of all it then has,
//   and a value with var() filled in one for each 16 characters it holds.
// Once the steps are spent, no selector matches and no declaration applies any more in that
// evaluation: the elements left have what they inherit and the user agent's styles. Without it a
// sheet with tens of thousands of declarations over two thousand elements, or combinators that look
// at many elements for each of many (".a ~ span ~ ... ~ span" over two thousand siblings), took tens
// of seconds; now they take under a tenth of a second, and the built-in components at most about ten
// thousand steps.
constexpr int64_t kStyleSteps = 500000;
constexpr int64_t kDeclarationSteps = 8;
constexpr int64_t kKeyframeSteps = 64;
struct StyleBudget {
    int64_t left = kStyleSteps;
    // Takes `n` steps; false when fewer are left, which spends the rest.
    bool Take(int64_t n) {
        if (left < n) {
            left = 0;
            return false;
        }
        left -= n;
        return true;
    }
};

// Whether `selector` matches `element`. Each of its parts is tried at each element its combinators
// reach at most once, so a match costs at most the parts times those elements; with `budget`, the
// match and those tries take their steps from it.
bool Matches(const Selector &selector, const Element &element, Pseudo pseudo, StyleBudget *budget = nullptr);
Specificity SpecificityOf(const Selector &selector);
Pseudo PseudoOf(const Selector &selector);

// Everything that styles one element, from lowest precedence to highest after the user agent's
// own sheet: the presentation attributes of an SVG element (as declarations), the component's
// sheet, then the element's own style="..." and style: directives.
struct Sources {
    const Sheet *sheet = nullptr;
    std::vector<Declaration> presentation;
    std::vector<Declaration> inlineStyle;
    StyleBudget *budget = nullptr;  // the evaluation's, which styling the element takes from; none: no limit
    // The pictures from data (alc::IsDataPicture values) that expressions of the evaluation's
    // style="..." attributes and style: directives gave: the only addresses besides the component's
    // assets that a url() may name once computed, wherever the value came to it from (a var() among
    // them). One written out in the sheet is never among them, so a component draws only the
    // pictures from data its expressions read; none: no picture from data.
    const std::set<std::wstring> *pictures = nullptr;
    // Its words take a gradient (Style::inked) in place of their colour. Unless: not where the sheet or its
    // own style gives them one; Over: there too, as the colour is all that says how they look, but not where
    // that colour is transparent, letters drawn some other way.
    enum class Ink : uint8_t { None, Unless, Over };
    Ink ink = Ink::None;
};

// The most characters a value may hold once its var() are filled in, and the most var() filling one
// value in may replace, counting those met filling in the custom properties it reads. A value past
// either is invalid at computed-value time, as one whose var() names nothing: a property then takes
// its inherited or initial value, and a custom property has none. They keep a sheet whose values
// grow with each level of var() (each level using the one before ten times) from taking the time
// and memory of the whole evaluation.
constexpr size_t kMaxFilled = 16 * 1024;
constexpr int kMaxFills = 1024;

// How far one calc() (or min(), max(), clamp()) may go: the parentheses and functions inside one another, and the
// values in all of it. A value with a calc() past either is refused like any other the property cannot take. A
// calc() is kept as a tree and everything done with it goes as deep as the tree does, so without these a long
// enough one would use up the stack of whichever program reads the sheet.
constexpr int kMaxCalcDepth = 32;
constexpr int kMaxCalcValues = 256;
// How many steps working one length out may take, a step being a value or an operation in it. One calc() stays far
// below this by the two limits above. What takes a length past it is em: an em of a font size that is itself kept as
// a tree (a min(), max() or clamp() of what is only known once laid out) holds that whole tree, so font sizes each
// written as several em of the one above double, or more, at every level, and working the last one out would take
// longer than anyone waits. A value whose length takes more steps is refused like any other the property cannot
// take. As a tree is no taller than it has steps, this is also how deep anything done with a length goes.
constexpr int kMaxCalcSteps = 1024;
// How many color-mix() may be inside one another, for the same reason.
constexpr int kMaxMixDepth = 8;

// The element's computed style. `parent` is its parent's (null for a panel, which inherits from
// InitialStyle); `top` marks a panel, whose display is blockified and text-align follows `anchorColumn`
// (0 left, 1 centre, 2 right) unless written. `invalid`, if given, gets each declaration that did
// not read once its expressions and var() were filled in, with why.
Style Compute(const Element &element, Pseudo pseudo, const Sources &sources, const Style *parent, bool top, int anchorColumn,
              std::vector<Error> *invalid = nullptr);

// The user agent's sheet: what <button>, <p>, <b>, <i> and the rest look like before any rule.
const Sheet &UserAgentSheet();

// --- values in between ---------------------------------------------------------------------------

// A property's computed value moved `t` (0..1) of the way from `from`'s to `to`'s, into `out`:
// for transitions and keyframes. False when the two values cannot be blended (they then change at
// the halfway point, as CSS discretely animates them).
bool Blend(std::wstring_view property, const Style &from, const Style &to, float t, Style *out);
// Whether `a` and `b` have the same computed value for `property` (all its longhands', for a
// shorthand); true for a name that is not a property.
bool SameValue(std::wstring_view property, const Style &a, const Style &b);
// Whether `property` is inherited.
bool IsInherited(std::wstring_view property);
// What `transition-property: all` transitions: every animatable longhand, physical names only.
const std::vector<std::wstring> &AnimatableLonghands();
// Applies one declaration to `style` as the cascade would, over `parent`'s values (keyframes).
// `pictures` are the pictures from data its url() may name, as Sources::pictures.
bool Apply(Style *style, const Declaration &declaration, const Style &parent, std::wstring *why = nullptr,
           const std::set<std::wstring> *pictures = nullptr);

}  // namespace animelogon::css
