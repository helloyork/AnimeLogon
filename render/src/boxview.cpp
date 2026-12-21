// Format 2 components written with HTML elements and CSS: a panel's boxes (skin::Box) laid out and
// painted into the panel's bitmap. Blocks and flex containers are laid out by Yoga (vendor/yoga);
// the words and inline boxes of a block by DirectWrite, one paragraph per run of inline content, as
// CSS's inline formatting does; then everything is painted with Direct2D in CSS's order: shadows,
// backgrounds, borders, content, children by z-index, with opacity, filters, transforms and
// overflow clipping. What moves each frame -- spectra, scrolling words, animated images -- is drawn
// into the panel's live bitmap as for format 1 (SkinView::Draw).
#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <dwrite_3.h>
#include <yoga/Yoga.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <exception>
#include <functional>
#include <map>
#include <utility>

#include "animelogon/files.h"
#include "animelogon/hanforms.h"
#include "animelogon/log.h"
#include "animelogon/skinview.h"
#include "skinparts.h"

using Microsoft::WRL::ComPtr;

namespace animelogon {
namespace {

using css::Length;

constexpr float kHuge = 100000.0f;

D2D1_COLOR_F ColorF(const css::Color &c, float opacity = 1.0f) { return D2D1::ColorF(c.r, c.g, c.b, std::clamp(c.a * opacity, 0.0f, 1.0f)); }

// A point through a matrix.
D2D1_POINT_2F Through(const D2D1_MATRIX_3X2_F &m, D2D1_POINT_2F p) {
    return D2D1::Point2F(p.x * m._11 + p.y * m._21 + m._31, p.x * m._12 + p.y * m._22 + m._32);
}

// What a length resolves to, in pixels: `em` to the panel's font size (rem), `basis` for 100 %.
struct Units {
    float em = 16.0f;               // pixels to the panel's font size
    float width = 0, height = 0;    // the display's
    float Px(const Length &l, float basis = 0.0f) const { return l.Px(em, basis, width, height); }
};

// A box's transform about its origin (transform, translate, rotate, scale), from its place `rect` in
// the root's pixels, as CSS applies them: the transform functions from the last to the first, then
// scale, rotate and translate.
D2D1_MATRIX_3X2_F BoxTransform(const D2D1_RECT_F &rect, const css::Style &s, const Units &u) {
    if (s.transform.empty() && !s.translate && !s.rotate && !s.scale) return D2D1::IdentityMatrix();
    const float w = rect.right - rect.left, h = rect.bottom - rect.top;
    const float ox = rect.left + u.Px(s.originX, w), oy = rect.top + u.Px(s.originY, h);
    D2D1_MATRIX_3X2_F m = D2D1::Matrix3x2F::Translation(-ox, -oy);
    for (auto it = s.transform.rbegin(); it != s.transform.rend(); ++it) {
        const css::TransformFunction &f = *it;
        D2D1_MATRIX_3X2_F t = D2D1::IdentityMatrix();
        switch (f.kind) {
            case css::TransformFunction::Kind::Translate: t = D2D1::Matrix3x2F::Translation(u.Px(f.x, w), u.Px(f.y, h)); break;
            case css::TransformFunction::Kind::Scale: t = D2D1::Matrix3x2F::Scale(f.a[0], f.a[1]); break;
            case css::TransformFunction::Kind::Rotate: t = D2D1::Matrix3x2F::Rotation(f.a[0]); break;
            case css::TransformFunction::Kind::Skew: t = D2D1::Matrix3x2F::Skew(f.a[0], f.a[1]); break;
            case css::TransformFunction::Kind::Matrix: t = D2D1::Matrix3x2F(f.a[0], f.a[1], f.a[2], f.a[3], f.a[4], f.a[5]); break;
        }
        m = m * t;
    }
    if (s.scale) m = m * D2D1::Matrix3x2F::Scale(s.scale->first, s.scale->second);
    if (s.rotate) m = m * D2D1::Matrix3x2F::Rotation(*s.rotate);
    if (s.translate) m = m * D2D1::Matrix3x2F::Translation(u.Px(s.translate->first, w), u.Px(s.translate->second, h));
    return m * D2D1::Matrix3x2F::Translation(ox, oy);
}

// Each element box `b` is or holds with a key, by its key.
void Keyed(const skin::Box &b, std::map<std::wstring, const skin::Box *> *out) {
    if (b.kind != skin::Box::Kind::Element) return;
    if (!b.live.key.empty()) out->emplace(b.live.key, &b);
    for (const skin::Box &c : b.children) Keyed(c, out);
}

// A font's metrics, per pixel of its size.
struct Metrics {
    float ascent = 0.9f, descent = 0.25f, gap = 0.0f, cap = 0.7f, x = 0.5f;
    float underline = -0.1f, underlineThickness = 0.05f, strike = 0.3f, strikeThickness = 0.05f;
};

// --- drawing effects and inline objects ---------------------------------------------------------

// What a run of words is drawn with: its colour, its outline, its shadows and its decorations. Set
// on the run as DirectWrite's drawing effect and read back by the Painter.
class Ink : public IUnknown {
public:
    D2D1_COLOR_F color{};
    float strokeWidth = 0.0f;
    D2D1_COLOR_F stroke{};
    bool strokeFirst = false;
    struct Shade {
        float x, y, blur;
        D2D1_COLOR_F color;
    };
    std::vector<Shade> shadows;  // first on top, as CSS lists them
    // The inline elements around the words whose background fills their letters (background-clip:
    // text), outermost first: Fills::spans has what each paints.
    std::vector<const skin::Box *> clips;
    // The words take the gradient of the text effects in place of `color` (css::Style::inked): that of the
    // nearest inline element around them that has one, or null for the nearest block's; faded by `opacity`,
    // their inline elements'.
    bool inked = false;
    const skin::Box *letters = nullptr;
    float opacity = 1.0f;
    bool overline = false;
    D2D1_COLOR_F decoration{};
    bool decorationInked = false;  // the decorations take the words' gradient
    float thickness = 0.0f;  // 0: the font's
    float ascent = 0.0f;     // pixels, for an overline
    // visibility: hidden, which words take from the element they are in (it is inherited): they keep
    // their room in the line, and nothing of them -- letters, outline, shadows, decorations -- is
    // drawn.
    bool hidden = false;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id == __uuidof(IUnknown)) {
            *out = static_cast<IUnknown *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }

private:
    std::atomic<ULONG> refs_{1};
};

// A background that fills letters (background-clip: text): what it paints, in the panel bitmap's
// pixels, and the part of the bitmap it may cover, beyond which it is empty.
struct Fill {
    ComPtr<ID2D1Image> image;
    D2D1_RECT_F area{};
};

// The gradient of an element's text effects (skin::Box::letters) for the words in it: in the space of the
// element that `world` takes into the panel bitmap's pixels.
struct Gradated {
    ComPtr<ID2D1Brush> brush;
    D2D1_MATRIX_3X2_F world{};
};

// The backgrounds the letters being drawn are filled with, outermost first: those of the elements
// being painted, which fill every word inside them, and those of the paragraph's inline elements,
// which fill the words of their own span (Ink::clips). The Painter's drawing context.
struct Fills {
    std::vector<Fill> blocks;
    std::map<const skin::Box *, Fill> spans;
    // The gradients of the text effects, likewise: those of the elements being painted, the last the nearest,
    // and those of the paragraph's inline elements.
    std::vector<Gradated> letters;
    std::map<const skin::Box *, Gradated> spanLetters;
    // The words are drawn where they lie rather than on whole pixels: those of an element drawn apart
    // whose motion turns it, which a turned redraw would not put on whole pixels either.
    bool unsnapped = false;
    // How far, in the panel bitmap's pixels, the words are drawn from where they were laid out, which
    // the backgrounds of their inline elements (`spans`) move with: words scrolling round in their
    // room. Those of the elements around them (`blocks`) stay where their boxes are.
    D2D1_POINT_2F shift{};
};

// The box an element's background colour is cut to: its bottom layer's, as CSS says, or with no
// picture or gradient the first box background-clip names.
css::BoxEdge ColorClip(const css::Style &s, const std::vector<css::BackgroundLayer> &layers) {
    if (!layers.empty()) return layers.back().clip;
    return s.backgroundClip.empty() ? css::BoxEdge::Border : s.backgroundClip.front();
}

// Whether any of an element's background fills its letters rather than its box.
bool Lettered(const css::Style &s) {
    if (s.backgroundColor.a <= 0 && s.backgroundImage.empty()) return false;
    const std::vector<css::BackgroundLayer> layers = s.Backgrounds();
    if (s.backgroundColor.a > 0 && ColorClip(s, layers) == css::BoxEdge::Text) return true;
    return std::any_of(layers.begin(), layers.end(),
                       [](const css::BackgroundLayer &l) { return l.clip == css::BoxEdge::Text && l.image.kind != css::Image::Kind::None; });
}

// An inline box in a paragraph (inline-block, img, svg, button ...): DirectWrite lays it out as a
// character of its size; where it lands is noted for painting it there.
class Atom : public IDWriteInlineObject {
public:
    Atom(float width, float height, float baseline) : width_(width), height_(height), baseline_(baseline) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWriteInlineObject)) {
            *out = static_cast<IDWriteInlineObject *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE Draw(void *, IDWriteTextRenderer *, FLOAT, FLOAT, BOOL, BOOL, IUnknown *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS *m) override {
        *m = {width_, height_, baseline_, FALSE};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS *o) override {
        *o = {};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION *before, DWRITE_BREAK_CONDITION *after) override {
        *before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{1};
    float width_, height_, baseline_;
};

// --- the layout tree ------------------------------------------------------------------------------

struct Item;

// The words and inline boxes of a block, laid out by DirectWrite.
struct Paragraph {
    struct Run {
        UINT32 start = 0, length = 0;
        const css::Style *style = nullptr;  // of the inline box the words are in
        float opacity = 1.0f;               // the inline boxes' around them, multiplied
    };
    // An inline element's words: its background is painted behind them, and an absolutely
    // positioned element it holds is placed against them.
    struct Span {
        UINT32 start = 0, length = 0;
        const skin::Box *box = nullptr;
    };
    struct Placed {
        UINT32 at = 0;   // its character
        Item *item = nullptr;
    };
    std::wstring text;
    std::vector<Run> runs;
    std::vector<Span> spans;
    std::vector<Placed> atoms;
    const css::Style *block = nullptr;  // the block the paragraph is the inline content of
    bool lastSpace = true;              // the text so far ends where a space would collapse
    ComPtr<IDWriteTextLayout> layout;
    float laidFor = -1.0f;  // the width `layout` was made for
    float trimTop = 0.0f, trimBottom = 0.0f;
    bool marquee = false;   // its words scroll round when wider than its block
    // Where `layout` cut the words short (text-overflow: ellipsis, line-clamp): the characters of
    // `text` it holds, an ellipsis after them; npos while it holds them all.
    size_t kept = std::wstring::npos;

    // The part of the characters [start, start + length) that `layout` holds -- the part that reaches
    // where the words were cut takes the ellipsis after it too; false where it holds none of them.
    bool Kept(UINT32 start, UINT32 length, DWRITE_TEXT_RANGE *range) const {
        if (kept == std::wstring::npos) return *range = {start, length}, true;
        if (start >= kept) return false;
        *range = {start, start + length >= kept ? (UINT32)kept + 1 - start : length};
        return true;
    }
};

struct Item {
    const skin::Box *box = nullptr;  // null for the anonymous block a paragraph is
    YGNodeRef node = nullptr;
    std::unique_ptr<Paragraph> paragraph;
    std::vector<std::unique_ptr<Item>> children;  // what Yoga lays out in it, in order
    std::vector<std::unique_ptr<Item>> atoms;     // a paragraph's inline boxes, each laid out alone
    // Absolutely positioned elements placed against an inline element of the paragraph (its span).
    struct Floating {
        std::unique_ptr<Item> item;
        size_t span = 0;
    };
    std::vector<Floating> floating;
    bool positioned = false;  // relative or absolute: a containing block, and painted by z-index
    // Where it is, in pixels from the root's border box, before any transform.
    D2D1_RECT_F rect{};
    float border[4]{}, padding[4]{};  // top, right, bottom, left
    // Of a plate that is its holder (skin::Box::fits): how far in from each edge what the holder holds begins, as
    // laid out, in whole pixels: where a background cut to its padding box ends.
    float inside[4]{};
    bool reaches[4]{};  // a picture whose edge is the inside of its holder's border, on each side (Reach)
    float baseline = -1.0f;           // an inline box's, from its top; -1 for none
    float em = 16.0f;                 // a replaced element's font size, which it measures itself by
    float ratio = 0.0f;               // a replaced element's own width / height (its picture's); 0 when it has none
    bool dropped = false;             // an inline box past where its paragraph's words were cut short: not painted
    ~Item() {
        if (node) YGNodeFree(node);
    }
};

bool IsReplaced(const skin::Box &b) {
    return b.tag == L"img" || b.tag == L"svg" || b.tag == L"spectrum" || b.tag == L"chart" || b.tag == L"input";
}

bool IsInlineLevel(const skin::Box &b) {
    if (b.kind != skin::Box::Kind::Element) return true;
    if (b.style.position == css::Position::Absolute) return false;
    const css::Display d = b.style.display;
    return d == css::Display::Inline || d == css::Display::InlineBlock || d == css::Display::InlineFlex;
}

bool IsAtomic(const skin::Box &b) {
    if (b.kind != skin::Box::Kind::Element) return false;
    if (IsReplaced(b)) return true;
    const css::Display d = b.style.display;
    if (d == css::Display::InlineBlock || d == css::Display::InlineFlex) return true;
    // An inline element raised or lowered is laid out as a box of its own: DirectWrite has no
    // baseline shift.
    return d == css::Display::Inline && b.style.verticalAlign != css::VerticalAlign::Baseline;
}

// --- laying out --------------------------------------------------------------------------------

class Layout {
public:
    using FontOf = std::function<SkinView::Font(const std::wstring &)>;

    Layout(IDWriteFactory *write, FontOf font, const std::wstring &locale, const std::wstring &han, Units units,
           std::function<D2D1_SIZE_F(const skin::Box &)> natural)
        : write_(write), font_(std::move(font)), locale_(locale), han_(han), u_(units), natural_(std::move(natural)) {
        config_ = YGConfigNew();
        YGConfigSetPointScaleFactor(config_, 0.0f);
        YGConfigSetErrata(config_, YGErrataNone);
    }
    ~Layout() {
        root_.reset();
        YGConfigFree(config_);
    }

    // Lays out the panel's boxes; false when nothing reads.
    Item *Run(const skin::Box &root, float available) {
        // Yoga throws where a size it worked out is no number: styles can write lengths that are each a number
        // and together are not (a padding and a margin of percentages so large that one comes to infinity
        // and the other to its opposite). Such a panel has no layout, like one that holds nothing that reads,
        // and is not drawn; nothing above here expects an exception, which would end the program.
        try {
            root_ = Element(root, true);
            if (!root_) return nullptr;
            // A panel without a width of its own is as wide as what it holds, laid out on as few lines as
            // it takes (as an absolutely positioned box whose width is auto, at its widest): one wider
            // than the display is drawn smaller as a whole (BuildBoxes) rather than wrapped. A width it
            // writes in percent is of the room between its margins.
            const float owner = root.style.width.kind == Length::Kind::Auto || available <= 0 ? YGUndefined : available;
            YGNodeCalculateLayout(root_->node, owner, YGUndefined, YGDirectionLTR);
            // Lengths that add a percentage to something else (calc(100% - 2em)) are known only now
            // that what they are percentages of is: set them and lay out again.
            if (Resolve(*root_, nullptr)) YGNodeCalculateLayout(root_->node, owner, YGUndefined, YGDirectionLTR);
            Place(*root_, 0.0f, 0.0f);
            return root_.get();
        } catch (const std::exception &) {
            root_.reset();
            return nullptr;
        }
    }

    const Units &units() const { return u_; }
    // All that `item` and what it holds cover, through their transforms: its boxes as they are laid
    // out, words that stand out of them such as a hung AM/PM, what is placed outside them, but not
    // what painting spreads past them (shadows, blurs) nor what a box cuts off at its edges.
    D2D1_RECT_F Covered(const Item &item) const {
        D2D1_RECT_F r = D2D1::RectF(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
        Cover(item, D2D1::IdentityMatrix(), &r);
        return r;
    }
    Metrics MetricsOf(const css::Style &s);
    // The DirectWrite family and collection for a style's font-family list.
    SkinView::Font Family(const css::Style &s);
    float FontPx(const css::Style &s) const { return std::max(0.01f, u_.Px(s.fontSize)); }

private:
    friend YGSize MeasureParagraph(YGNodeConstRef, float, YGMeasureMode, float, YGMeasureMode);

    // Lengths that mix a percentage with something else, set once their basis is known.
    struct Mixed {
        Item *item;
        int what;  // 0 width, 1 height, 2 min-width, 3 min-height, 4 max-width, 5 max-height; an edge (Edge)
        Length length;
    };

    void SetLength(YGNodeRef n, Item *item, int what, const Length &l, bool autoOk) {
        auto set = [&](float v) {
            switch (what) {
                case 0: YGNodeStyleSetWidth(n, v); break;
                case 1: YGNodeStyleSetHeight(n, v); break;
                case 2: YGNodeStyleSetMinWidth(n, v); break;
                case 3: YGNodeStyleSetMinHeight(n, v); break;
                case 4: YGNodeStyleSetMaxWidth(n, v); break;
                case 5: YGNodeStyleSetMaxHeight(n, v); break;
            }
        };
        auto percent = [&](float v) {
            switch (what) {
                case 0: YGNodeStyleSetWidthPercent(n, v); break;
                case 1: YGNodeStyleSetHeightPercent(n, v); break;
                case 2: YGNodeStyleSetMinWidthPercent(n, v); break;
                case 3: YGNodeStyleSetMinHeightPercent(n, v); break;
                case 4: YGNodeStyleSetMaxWidthPercent(n, v); break;
                case 5: YGNodeStyleSetMaxHeightPercent(n, v); break;
            }
        };
        if (l.kind != Length::Kind::Value) {
            if (autoOk && what == 0) YGNodeStyleSetWidthAuto(n);
            if (autoOk && what == 1) YGNodeStyleSetHeightAuto(n);
            return;
        }
        if (!l.HasPercent()) return set(u_.Px(l));
        if (!l.calc && l.rem == 0 && l.vw == 0 && l.vh == 0 && l.vmin == 0 && l.vmax == 0) return percent(l.pct);
        mixed_.push_back({item, what, l});
        percent(l.pct);  // near enough for the first pass
    }

    // A margin, inset or padding (`what` kEdgeMargin, kEdgeInset or kEdgePadding plus its side,
    // top, right, bottom, left); one that adds a percentage to something else is set again once its
    // basis is laid out (Resolve).
    template <class SetPoint, class SetPercent, class SetAuto>
    void Edge(Item *item, int what, const Length &l, SetPoint point, SetPercent percent, SetAuto automatic) {
        if (l.kind == Length::Kind::Auto) return automatic();
        if (l.kind != Length::Kind::Value) return point(0.0f);
        if (!l.HasPercent()) return point(u_.Px(l));
        if (!l.calc && l.rem == 0 && l.vw == 0 && l.vh == 0 && l.vmin == 0 && l.vmax == 0) return percent(l.pct);
        mixed_.push_back({item, what, l});
        point(u_.Px(l, 0.0f));  // the rest of it, for the first pass
    }
    static constexpr int kEdgeMargin = 6, kEdgeInset = 10, kEdgePadding = 14;

    static YGAlign AlignOf(css::Align a, YGAlign normal) {
        switch (a) {
            case css::Align::Auto: return YGAlignAuto;
            case css::Align::Normal: return normal;
            case css::Align::Stretch: return YGAlignStretch;
            case css::Align::Start: return YGAlignFlexStart;
            case css::Align::End: return YGAlignFlexEnd;
            case css::Align::Center: return YGAlignCenter;
            case css::Align::Baseline:
            case css::Align::LastBaseline: return YGAlignBaseline;
            case css::Align::SpaceBetween: return YGAlignSpaceBetween;
            case css::Align::SpaceAround: return YGAlignSpaceAround;
            case css::Align::SpaceEvenly: return YGAlignSpaceEvenly;
        }
        return normal;
    }

    void Style(Item &item, const css::Style &s, bool top) {
        YGNodeRef n = item.node;
        const bool flex = s.display == css::Display::Flex || s.display == css::Display::InlineFlex;
        if (flex) {
            YGNodeStyleSetFlexDirection(n, s.flexDirection == css::FlexDirection::Row          ? YGFlexDirectionRow
                                           : s.flexDirection == css::FlexDirection::RowReverse ? YGFlexDirectionRowReverse
                                           : s.flexDirection == css::FlexDirection::Column     ? YGFlexDirectionColumn
                                                                                                : YGFlexDirectionColumnReverse);
            YGNodeStyleSetFlexWrap(n, s.flexWrap == css::FlexWrap::Wrap ? YGWrapWrap : s.flexWrap == css::FlexWrap::WrapReverse ? YGWrapWrapReverse : YGWrapNoWrap);
            YGJustify j = YGJustifyFlexStart;
            switch (s.justifyContent) {
                case css::Align::End: j = YGJustifyFlexEnd; break;
                case css::Align::Center: j = YGJustifyCenter; break;
                case css::Align::SpaceBetween: j = YGJustifySpaceBetween; break;
                case css::Align::SpaceAround: j = YGJustifySpaceAround; break;
                case css::Align::SpaceEvenly: j = YGJustifySpaceEvenly; break;
                default: break;
            }
            YGNodeStyleSetJustifyContent(n, j);
            YGNodeStyleSetAlignItems(n, AlignOf(s.alignItems, YGAlignStretch));
            YGNodeStyleSetAlignContent(n, AlignOf(s.alignContent, YGAlignStretch));
        } else {
            // A block: what it holds one under another, as wide as it is.
            YGNodeStyleSetFlexDirection(n, YGFlexDirectionColumn);
            YGNodeStyleSetAlignItems(n, YGAlignStretch);
            YGNodeStyleSetJustifyContent(n, YGJustifyFlexStart);
        }
        item.positioned = top || s.position != css::Position::Static;
        YGNodeStyleSetPositionType(n, top ? YGPositionTypeRelative
                                          : s.position == css::Position::Absolute ? YGPositionTypeAbsolute
                                          : s.position == css::Position::Relative ? YGPositionTypeRelative
                                                                                  : YGPositionTypeStatic);
        YGNodeStyleSetBoxSizing(n, s.boxSizing == css::BoxSizing::BorderBox ? YGBoxSizingBorderBox : YGBoxSizingContentBox);
        SetLength(n, &item, 0, s.width, true);
        SetLength(n, &item, 1, s.height, true);
        SetLength(n, &item, 2, s.minWidth, false);
        SetLength(n, &item, 3, s.minHeight, false);
        SetLength(n, &item, 4, s.maxWidth, false);
        SetLength(n, &item, 5, s.maxHeight, false);
        // aspect-ratio sizes a side left auto; with a width and a height both written it does nothing,
        // as in CSS (Yoga would have it change one of them).
        if (s.aspectRatio > 0 && !(s.width.kind == css::Length::Kind::Value && s.height.kind == css::Length::Kind::Value))
            YGNodeStyleSetAspectRatio(n, s.aspectRatio);
        static const YGEdge kEdges[] = {YGEdgeTop, YGEdgeRight, YGEdgeBottom, YGEdgeLeft};
        for (int i = 0; i < 4; ++i) {
            const YGEdge e = kEdges[i];
            // A panel is placed by its anchor: its own margin and insets place nothing.
            if (!top) {
                Edge(&item, kEdgeMargin + i, s.margin[i], [&](float v) { YGNodeStyleSetMargin(n, e, v); },
                     [&](float v) { YGNodeStyleSetMarginPercent(n, e, v); }, [&] { YGNodeStyleSetMarginAuto(n, e); });
                if (s.position != css::Position::Static)
                    Edge(&item, kEdgeInset + i, s.inset[i], [&](float v) { YGNodeStyleSetPosition(n, e, v); },
                         [&](float v) { YGNodeStyleSetPositionPercent(n, e, v); }, [&] { YGNodeStyleSetPositionAuto(n, e); });
            }
            Edge(&item, kEdgePadding + i, s.padding[i], [&](float v) { YGNodeStyleSetPadding(n, e, v); },
                 [&](float v) { YGNodeStyleSetPaddingPercent(n, e, v); }, [] {});
            YGNodeStyleSetBorder(n, e, u_.Px(s.borderWidth[i]));
        }
        auto gap = [&](const Length &l, YGGutter g) {
            if (l.kind != Length::Kind::Value) return;
            if (l.pct != 0 && !l.calc && l.rem == 0) YGNodeStyleSetGapPercent(n, g, l.pct);
            else YGNodeStyleSetGap(n, g, u_.Px(l));
        };
        gap(s.rowGap, YGGutterRow);
        gap(s.columnGap, YGGutterColumn);
        YGNodeStyleSetFlexGrow(n, s.flexGrow);
        YGNodeStyleSetFlexShrink(n, s.flexShrink);
        if (s.flexBasis.kind == Length::Kind::Value) {
            if (s.flexBasis.pct != 0 && !s.flexBasis.calc && s.flexBasis.rem == 0) YGNodeStyleSetFlexBasisPercent(n, s.flexBasis.pct);
            else YGNodeStyleSetFlexBasis(n, u_.Px(s.flexBasis));
        } else {
            YGNodeStyleSetFlexBasisAuto(n);
        }
        YGNodeStyleSetAlignSelf(n, AlignOf(s.alignSelf, YGAlignAuto));
        if (s.overflowX != css::Overflow::Visible || s.overflowY != css::Overflow::Visible) YGNodeStyleSetOverflow(n, YGOverflowHidden);
    }

    // Sets lengths that mix percentages with other units, now that their bases are laid out;
    // true when any was.
    bool Resolve(Item &, Item *) {
        bool any = false;
        static const YGEdge kSides[] = {YGEdgeTop, YGEdgeRight, YGEdgeBottom, YGEdgeLeft};
        for (const Mixed &m : mixed_) {
            YGNodeRef parent = YGNodeGetParent(m.item->node);
            // Widths and heights are of the parent's content box, as are margins and padding (all
            // four of the width); insets of its padding box, the top and bottom of its height.
            const bool edge = m.what >= kEdgeMargin;
            const int side = edge ? (m.what - kEdgeMargin) % 4 : 0;
            const bool horizontal = edge ? (m.what < kEdgeInset || m.what >= kEdgePadding || side % 2 == 1) : m.what % 2 == 0;
            const bool inset = m.what >= kEdgeInset && m.what < kEdgePadding;
            float basis = 0.0f;
            if (parent) {
                const float padding = inset ? 0.0f
                                    : horizontal ? YGNodeLayoutGetPadding(parent, YGEdgeLeft) + YGNodeLayoutGetPadding(parent, YGEdgeRight)
                                                 : YGNodeLayoutGetPadding(parent, YGEdgeTop) + YGNodeLayoutGetPadding(parent, YGEdgeBottom);
                basis = horizontal ? YGNodeLayoutGetWidth(parent) - padding - YGNodeLayoutGetBorder(parent, YGEdgeLeft) - YGNodeLayoutGetBorder(parent, YGEdgeRight)
                                   : YGNodeLayoutGetHeight(parent) - padding - YGNodeLayoutGetBorder(parent, YGEdgeTop) - YGNodeLayoutGetBorder(parent, YGEdgeBottom);
            } else {
                basis = horizontal ? u_.width : u_.height;
            }
            const float px = m.length.Px(u_.em, basis, u_.width, u_.height), v = std::max(0.0f, px);
            YGNodeRef n = m.item->node;
            switch (m.what) {
                case 0: YGNodeStyleSetWidth(n, v); break;
                case 1: YGNodeStyleSetHeight(n, v); break;
                case 2: YGNodeStyleSetMinWidth(n, v); break;
                case 3: YGNodeStyleSetMinHeight(n, v); break;
                case 4: YGNodeStyleSetMaxWidth(n, v); break;
                case 5: YGNodeStyleSetMaxHeight(n, v); break;
                default:
                    if (m.what < kEdgeInset) YGNodeStyleSetMargin(n, kSides[side], px);
                    else if (m.what < kEdgePadding) YGNodeStyleSetPosition(n, kSides[side], px);
                    else YGNodeStyleSetPadding(n, kSides[side], v);
                    break;
            }
            any = true;
        }
        mixed_.clear();
        return any;
    }

    // Where each item is, from what Yoga computed, in pixels from the root's border box.
    void Place(Item &item, float x, float y) {
        YGNodeRef n = item.node;
        // Its edges on whole pixels, as browsers paint boxes: a thin bar is one sharp row rather
        // than two faint ones. What it holds is placed from where Yoga put it, unrounded.
        item.rect = D2D1::RectF(std::round(x), std::round(y), std::round(x + YGNodeLayoutGetWidth(n)), std::round(y + YGNodeLayoutGetHeight(n)));
        static const YGEdge kEdges[] = {YGEdgeTop, YGEdgeRight, YGEdgeBottom, YGEdgeLeft};
        for (int i = 0; i < 4; ++i) {
            item.border[i] = YGNodeLayoutGetBorder(n, kEdges[i]);
            item.padding[i] = YGNodeLayoutGetPadding(n, kEdges[i]);
        }
        for (auto &c : item.children) {
            Place(*c, x + YGNodeLayoutGetLeft(c->node), y + YGNodeLayoutGetTop(c->node));
            if (c->box && c->box->tag == L"img") Reach(item, *c);
        }
        if (item.paragraph) PlaceInline(item);
        Enclose(item);
    }

    // Widens the plates of `item` that enclose what it holds (skin::Box::encloses) to take in what stands out
    // beside it, such as a hung AM/PM, and makes those that are `item` itself (::fits) as large as it is, its border
    // with it. Nothing else moves.
    void Enclose(Item &item) {
        for (auto &c : item.children) {
            if (!c->box || !c->box->fits) continue;
            const D2D1_RECT_F was = c->rect, &to = item.rect;
            c->rect = to;
            const float inside[4] = {was.top - to.top, to.right - was.right, to.bottom - was.bottom, was.left - to.left};
            std::copy(inside, inside + 4, c->inside);
            for (auto &picture : c->children) {
                picture->rect.left += to.left - was.left, picture->rect.top += to.top - was.top;
                picture->rect.right += to.right - was.right, picture->rect.bottom += to.bottom - was.bottom;
            }
        }
        auto encloses = [](const std::unique_ptr<Item> &c) { return c->box && c->box->encloses; };
        if (std::none_of(item.children.begin(), item.children.end(), encloses)) return;
        float left = item.rect.left, right = item.rect.right;
        for (const auto &c : item.children)
            if (!encloses(c)) Extent(*c, D2D1::IdentityMatrix(), &left, &right);
        for (auto &c : item.children) {
            if (!encloses(c)) continue;
            Widen(*c, item.rect.left - left, right - item.rect.right);
            for (auto &picture : c->children) Widen(*picture, item.rect.left - left, right - item.rect.right);
        }
    }
    static void Widen(Item &item, float left, float right) { item.rect.left -= std::ceil(left), item.rect.right += std::ceil(right); }

    // How far `item` and what it holds reach to the left and the right, through their transforms.
    void Extent(const Item &item, const D2D1_MATRIX_3X2_F &outer, float *left, float *right) const {
        if (item.dropped || (item.box && item.box->style.display == css::Display::None)) return;
        const D2D1_MATRIX_3X2_F through = item.box ? BoxTransform(item.rect, item.box->style, u_) * outer : outer;
        const D2D1::Matrix3x2F &world = *D2D1::Matrix3x2F::ReinterpretBaseType(&through);
        for (const D2D1_POINT_2F corner : {D2D1::Point2F(item.rect.left, item.rect.top), D2D1::Point2F(item.rect.right, item.rect.top),
                                           D2D1::Point2F(item.rect.left, item.rect.bottom), D2D1::Point2F(item.rect.right, item.rect.bottom)}) {
            const D2D1_POINT_2F at = world.TransformPoint(corner);
            *left = std::min(*left, at.x), *right = std::max(*right, at.x);
        }
        if (item.box && item.box->style.overflowX != css::Overflow::Visible) return;
        for (const auto &c : item.children) Extent(*c, world, left, right);
        for (const auto &a : item.atoms) Extent(*a, world, left, right);
        for (const Item::Floating &f : item.floating) Extent(*f.item, world, left, right);
    }

    // The same in both directions, into `r`; what a box cuts off at its edges is not followed.
    void Cover(const Item &item, const D2D1_MATRIX_3X2_F &outer, D2D1_RECT_F *r) const {
        if (item.dropped || (item.box && item.box->style.display == css::Display::None)) return;
        const D2D1_MATRIX_3X2_F through = item.box ? BoxTransform(item.rect, item.box->style, u_) * outer : outer;
        const D2D1::Matrix3x2F &world = *D2D1::Matrix3x2F::ReinterpretBaseType(&through);
        for (const D2D1_POINT_2F corner : {D2D1::Point2F(item.rect.left, item.rect.top), D2D1::Point2F(item.rect.right, item.rect.top),
                                           D2D1::Point2F(item.rect.left, item.rect.bottom), D2D1::Point2F(item.rect.right, item.rect.bottom)}) {
            const D2D1_POINT_2F at = world.TransformPoint(corner);
            *r = D2D1::RectF(std::min(r->left, at.x), std::min(r->top, at.y), std::max(r->right, at.x), std::max(r->bottom, at.y));
        }
        if (item.box && (item.box->style.overflowX != css::Overflow::Visible || item.box->style.overflowY != css::Overflow::Visible)) return;
        for (const auto &c : item.children) Cover(*c, world, r);
        for (const auto &a : item.atoms) Cover(*a, world, r);
        for (const Item::Floating &f : item.floating) Cover(*f.item, world, r);
    }

    // A picture laid out to the inside of the border of the box that holds it ends where that edge is
    // painted. The border is as wide as it is written, so its inside is rarely on a whole pixel: the
    // picture's own edge, moved to one, left a line of the box's background beside the border.
    static void Reach(const Item &holder, Item &picture) {
        const float left = YGNodeLayoutGetLeft(picture.node), top = YGNodeLayoutGetTop(picture.node);
        const float from[4] = {top, YGNodeLayoutGetWidth(holder.node) - left - YGNodeLayoutGetWidth(picture.node),
                               YGNodeLayoutGetHeight(holder.node) - top - YGNodeLayoutGetHeight(picture.node), left};
        const D2D1_RECT_F &r = holder.rect;
        const float edge[4] = {r.top + holder.border[0], r.right - holder.border[1], r.bottom - holder.border[2], r.left + holder.border[3]};
        float *const own[4] = {&picture.rect.top, &picture.rect.right, &picture.rect.bottom, &picture.rect.left};
        for (int i = 0; i < 4; ++i) {
            picture.reaches[i] = holder.border[i] > 0.0f && std::fabs(from[i] - holder.border[i]) < 0.02f;
            if (picture.reaches[i]) *own[i] = edge[i];
        }
    }

    // A paragraph's inline boxes, where its final layout put them, and the absolutely positioned
    // elements placed against its spans.
    void PlaceInline(Item &item) {
        Paragraph &p = *item.paragraph;
        const float width = item.rect.right - item.rect.left;
        Lay(p, width);
        if (!p.layout) return;
        const float originX = item.rect.left, originY = item.rect.top - p.trimTop;
        for (const Paragraph::Placed &a : p.atoms) {
            Item &atom = *a.item;
            // Past where the words were cut short it is not there.
            atom.dropped = p.kept != std::wstring::npos && a.at >= p.kept;
            if (atom.dropped) continue;
            DWRITE_HIT_TEST_METRICS hit{};
            FLOAT px = 0, py = 0;
            if (FAILED(p.layout->HitTestTextPosition(a.at, FALSE, &px, &py, &hit))) continue;
            // The atom stands where DirectWrite put its character: its top is the line's top plus
            // whatever its baseline leaves above. DirectWrite holds its margin box: laid out alone, its
            // own offset is its margin, and for one positioned relatively its insets too.
            Place(atom, originX + hit.left + YGNodeLayoutGetLeft(atom.node), originY + hit.top + YGNodeLayoutGetTop(atom.node));
        }
        for (Item::Floating &f : item.floating) {
            if (f.span >= p.spans.size()) continue;
            const Paragraph::Span &span = p.spans[f.span];
            D2D1_RECT_F box = SpanRect(p, span);
            box = D2D1::RectF(originX + box.left, originY + box.top, originX + box.right, originY + box.bottom);
            Item &abs = *f.item;
            YGNodeCalculateLayout(abs.node, YGUndefined, YGUndefined, YGDirectionLTR);
            const css::Style &s = abs.box->style;
            const float w = YGNodeLayoutGetWidth(abs.node), h = YGNodeLayoutGetHeight(abs.node);
            const float bw = box.right - box.left, bh = box.bottom - box.top;
            float x = box.left, yy = box.top;
            if (s.inset[3].kind == Length::Kind::Value) x = box.left + u_.Px(s.inset[3], bw) + u_.Px(s.margin[3], bw);
            else if (s.inset[1].kind == Length::Kind::Value) x = box.right - u_.Px(s.inset[1], bw) - w - u_.Px(s.margin[1], bw);
            if (s.inset[0].kind == Length::Kind::Value) yy = box.top + u_.Px(s.inset[0], bh) + u_.Px(s.margin[0], bh);
            else if (s.inset[2].kind == Length::Kind::Value) yy = box.bottom - u_.Px(s.inset[2], bh) - h - u_.Px(s.margin[2], bh);
            Place(abs, x, yy);
        }
    }

public:
    // Where a span's words are in the paragraph's layout: the box around all its lines.
    static D2D1_RECT_F SpanRect(const Paragraph &p, const Paragraph::Span &span) {
        D2D1_RECT_F box = D2D1::RectF(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
        UINT32 count = 0;
        DWRITE_TEXT_RANGE range{};
        if (p.Kept(span.start, span.length, &range)) p.layout->HitTestTextRange(range.startPosition, range.length, 0, 0, nullptr, 0, &count);
        std::vector<DWRITE_HIT_TEST_METRICS> hits(count);
        if (count && SUCCEEDED(p.layout->HitTestTextRange(range.startPosition, range.length, 0, 0, hits.data(), count, &count)))
            for (const auto &h : hits)
                box = D2D1::RectF(std::min(box.left, h.left), std::min(box.top, h.top), std::max(box.right, h.left + h.width),
                                  std::max(box.bottom, h.top + h.height));
        if (box.left > box.right) box = D2D1::RectF(0, 0, 0, 0);
        return box;
    }

    // The paragraph laid out `width` pixels wide (kHuge: as wide as its words), unless it already is.
    // Words that do not fit in a block that cuts them short with an ellipsis are laid out again as
    // their first `cut` characters and the ellipsis.
    void Lay(Paragraph &p, float width, size_t cut = std::wstring::npos);
    // text-box-trim of the paragraph as laid out: what of its first line's room above and its last
    // line's room below the words is left off (Paragraph::trimTop, trimBottom).
    void Trim(Paragraph &p);

private:
    // --- the tree ---

    std::unique_ptr<Item> Element(const skin::Box &b, bool top) {
        auto item = std::make_unique<Item>();
        item->box = &b;
        item->node = YGNodeNewWithConfig(config_);
        Style(*item, b.style, top);
        if (IsReplaced(b)) {
            YGNodeSetContext(item->node, item.get());
            item->em = FontPx(b.style);
            const D2D1_SIZE_F natural = natural_(b);
            if (natural.width > 0 && natural.height > 0) item->ratio = natural.width / natural.height;
            // Its own proportions size only a side left auto, as in CSS. Given to Yoga as an aspect
            // ratio, they would win over a width and a height both written: a flex container works
            // its cross size out of the main size and the ratio, so that a 4:3 box in a row became
            // as tall as it was wide for a square picture.
            const bool sized = b.style.width.kind == css::Length::Kind::Value && b.style.height.kind == css::Length::Kind::Value;
            if (!sized && b.style.aspectRatio <= 0 && item->ratio > 0) YGNodeStyleSetAspectRatio(item->node, item->ratio);
            YGNodeSetMeasureFunc(item->node, &Layout::MeasureReplaced);
            return item;
        }
        const bool flex = b.style.display == css::Display::Flex || b.style.display == css::Display::InlineFlex;
        std::vector<std::unique_ptr<Item>> kids;
        std::unique_ptr<Paragraph> words;
        std::vector<std::unique_ptr<Item>> atoms;
        std::vector<Item::Floating> floating;
        auto flush = [&]() {
            if (!words) return;
            // Trailing collapsible space ends nowhere.
            if (!words->text.empty() && words->text.back() == L' ' && words->block->whiteSpace != css::WhiteSpace::Pre &&
                words->block->whiteSpace != css::WhiteSpace::PreWrap) {
                words->text.pop_back();
                for (auto &r : words->runs) r.length = std::min(r.length, (UINT32)words->text.size() - std::min<UINT32>(r.start, (UINT32)words->text.size()));
                for (auto &s : words->spans) s.length = std::min(s.length, (UINT32)words->text.size() - std::min<UINT32>(s.start, (UINT32)words->text.size()));
            }
            if (words->text.empty() && atoms.empty() && floating.empty()) {
                words.reset();
                return;
            }
            auto anon = std::make_unique<Item>();
            anon->node = YGNodeNewWithConfig(config_);
            YGNodeStyleSetFlexDirection(anon->node, YGFlexDirectionColumn);
            YGNodeStyleSetPositionType(anon->node, YGPositionTypeStatic);
            YGNodeStyleSetFlexShrink(anon->node, 1.0f);
            anon->paragraph = std::move(words);
            anon->paragraph->marquee = b.style.textOverflow == css::TextOverflow::Marquee;
            anon->atoms = std::move(atoms);
            anon->floating = std::move(floating);
            YGNodeSetContext(anon->node, anon.get());
            YGNodeSetMeasureFunc(anon->node, &Layout::MeasureWords);
            YGNodeSetBaselineFunc(anon->node, &Layout::BaselineWords);
            YGNodeSetContext(anon->node, new Hook{this, anon.get()});
            hooks_.emplace_back(static_cast<Hook *>(YGNodeGetContext(anon->node)));
            kids.push_back(std::move(anon));
            words.reset();
            atoms.clear();
            floating.clear();
        };
        auto paragraph = [&]() -> Paragraph & {
            if (!words) {
                words = std::make_unique<Paragraph>();
                words->block = &b.style;
            }
            return *words;
        };
        for (const skin::Box &c : b.children) {
            if (c.kind == skin::Box::Kind::Element && c.style.position == css::Position::Absolute) {
                kids.push_back(Element(c, false));
                continue;
            }
            if (!flex && IsInlineLevel(c)) {
                Collect(c, paragraph(), &atoms, &floating, b, -1);
                continue;
            }
            if (flex && c.kind != skin::Box::Kind::Element) {
                // Words straight in a flex container are an anonymous flex item of their own.
                if (c.kind == skin::Box::Kind::Text) {
                    bool blank = true;
                    for (wchar_t ch : c.text) blank = blank && iswspace(ch);
                    if (blank) continue;
                }
                Collect(c, paragraph(), &atoms, &floating, b, -1);
                continue;
            }
            flush();
            kids.push_back(Element(c, false));
        }
        flush();
        // Flex items in their order (order), the rest as written.
        if (flex)
            std::stable_sort(kids.begin(), kids.end(), [](const std::unique_ptr<Item> &x, const std::unique_ptr<Item> &y) {
                return (x->box ? x->box->style.order : 0) < (y->box ? y->box->style.order : 0);
            });
        for (auto &k : kids) {
            YGNodeInsertChild(item->node, k->node, YGNodeGetChildCount(item->node));
            item->children.push_back(std::move(k));
        }
        return item;
    }

    // Adds `c`, inline content of the block `owner`, to the paragraph `p`: words as CSS's
    // white-space says, inline elements as spans of them, inline boxes as atoms. `span` is the
    // innermost positioned inline element the words are in (its index in p.spans), -1 for none.
    void Collect(const skin::Box &c, Paragraph &p, std::vector<std::unique_ptr<Item>> *atoms, std::vector<Item::Floating> *floating,
                 const skin::Box &owner, int span, float opacity = 1.0f) {
        if (c.kind == skin::Box::Kind::Break) {
            p.text += L' ';
            p.lastSpace = true;
            return;
        }
        if (c.kind == skin::Box::Kind::Text) {
            const css::Style &s = c.style;
            const bool keep = s.whiteSpace == css::WhiteSpace::Pre || s.whiteSpace == css::WhiteSpace::PreWrap;
            const bool lines = keep || s.whiteSpace == css::WhiteSpace::PreLine;
            const UINT32 start = (UINT32)p.text.size();
            bool capital = p.lastSpace;
            for (wchar_t ch : c.text) {
                if (ch == L'\r') continue;
                if (ch == L'\n' && lines) {
                    p.text += L' ';
                    p.lastSpace = true;
                    continue;
                }
                if (ch == L' ' || ch == L'\t' || ch == L'\n') {
                    if (keep) {
                        p.text += ch == L'\t' ? L"    " : L" ";
                        continue;
                    }
                    if (!p.lastSpace) p.text += L' ';
                    p.lastSpace = true;
                    capital = true;
                    continue;
                }
                wchar_t out = ch;
                if (s.textTransform == css::TextTransform::Uppercase || (s.textTransform == css::TextTransform::Capitalize && capital))
                    out = (wchar_t)towupper(ch);
                else if (s.textTransform == css::TextTransform::Lowercase)
                    out = (wchar_t)towlower(ch);
                capital = false;
                p.text += out;
                p.lastSpace = false;
            }
            if (p.text.size() > start) p.runs.push_back({start, (UINT32)p.text.size() - start, &s, opacity});
            return;
        }
        if (IsAtomic(c)) {
            auto atom = Element(c, false);
            // Laid out alone, as wide as what it holds (or the width it says).
            YGNodeCalculateLayout(atom->node, YGUndefined, YGUndefined, YGDirectionLTR);
            const UINT32 at = (UINT32)p.text.size();
            p.text += L'\xFFFC';
            p.lastSpace = false;
            p.atoms.push_back({at, atom.get()});
            p.runs.push_back({at, 1, &owner.style, opacity});
            atoms->push_back(std::move(atom));
            return;
        }
        // An inline element: a span of the paragraph, its words in its style.
        const size_t index = p.spans.size();
        p.spans.push_back({(UINT32)p.text.size(), 0, &c});
        const int inner = c.style.position == css::Position::Relative ? (int)index : span;
        for (const skin::Box &k : c.children) {
            if (k.kind == skin::Box::Kind::Element && k.style.position == css::Position::Absolute) {
                if (inner >= 0) floating->push_back({Element(k, false), (size_t)inner});
                else atoms->push_back(Element(k, false));  // placed by its own insets against the block
                continue;
            }
            Collect(k, p, atoms, floating, owner, inner, opacity * c.style.opacity);
        }
        p.spans[index].length = (UINT32)p.text.size() - p.spans[index].start;
    }

    // --- measuring ---

    struct Hook {
        Layout *layout;
        Item *item;
    };
    std::vector<std::unique_ptr<Hook>> hooks_;

    static YGSize MeasureWords(YGNodeConstRef node, float width, YGMeasureMode wm, float, YGMeasureMode) {
        Hook *h = static_cast<Hook *>(YGNodeGetContext(node));
        Paragraph &p = *h->item->paragraph;
        // A paragraph that scrolls takes the room it is given, or its words' width.
        const float max = wm == YGMeasureModeUndefined ? kHuge : width;
        h->layout->Lay(p, p.marquee ? kHuge : max);
        if (!p.layout) return {0, 0};
        DWRITE_TEXT_METRICS m{};
        p.layout->GetMetrics(&m);
        float w = m.widthIncludingTrailingWhitespace;
        if (p.marquee) w = std::min(w, max);
        if (wm == YGMeasureModeExactly) w = width;
        else if (wm == YGMeasureModeAtMost) w = std::min(w, width);
        const float hgt = std::max(0.0f, m.height - p.trimTop - p.trimBottom);
        return {std::ceil(w), hgt};
    }

    static float BaselineWords(YGNodeConstRef node, float width, float) {
        Hook *h = static_cast<Hook *>(YGNodeGetContext(node));
        Paragraph &p = *h->item->paragraph;
        h->layout->Lay(p, p.marquee ? kHuge : width);
        if (!p.layout) return 0.0f;
        DWRITE_LINE_METRICS line{};
        UINT32 count = 0;
        p.layout->GetLineMetrics(&line, 1, &count);
        return line.baseline - p.trimTop;
    }

    // How far below the top of `item`'s box (laid out) the baseline of the last line of words in it
    // is; negative when it holds none in its flow.
    static float LastBaseline(const Item &item) {
        if (item.paragraph && item.paragraph->layout) {
            const Paragraph &p = *item.paragraph;
            UINT32 count = 0;
            p.layout->GetLineMetrics(nullptr, 0, &count);
            if (!count) return -1.0f;
            std::vector<DWRITE_LINE_METRICS> lines(count);
            p.layout->GetLineMetrics(lines.data(), count, &count);
            float top = 0.0f;
            for (UINT32 i = 0; i + 1 < count; ++i) top += lines[i].height;
            return top + lines[count - 1].baseline - p.trimTop;
        }
        for (auto it = item.children.rbegin(); it != item.children.rend(); ++it) {
            const Item &c = **it;
            if (c.box && (c.box->style.position == css::Position::Absolute || c.box->style.display == css::Display::None)) continue;
            const float inner = LastBaseline(c);
            if (inner >= 0.0f) return YGNodeLayoutGetTop(c.node) + inner;
        }
        return -1.0f;
    }

    // A replaced element without a size of its own is an em tall, as wide as its proportions make it.
    static YGSize MeasureReplaced(YGNodeConstRef node, float width, YGMeasureMode wm, float height, YGMeasureMode hm) {
        Item *item = static_cast<Item *>(YGNodeGetContext(node));
        const css::Style &s = item->box->style;
        float ratio = s.aspectRatio;
        if (ratio <= 0) ratio = item->ratio;
        // A spectrum is a band four times as wide as it is tall, but a ring is round; a chart is a band.
        const bool ring = item->box->item && item->box->item->spectrum && item->box->item->audio.ring;
        if (!(ratio > 0)) ratio = (item->box->tag == L"spectrum" && !ring) || item->box->tag == L"chart" ? 4.0f : 1.0f;
        float h = hm == YGMeasureModeExactly ? height : 0.0f;
        float w = wm == YGMeasureModeExactly ? width : 0.0f;
        if (wm != YGMeasureModeExactly && hm != YGMeasureModeExactly) h = item->em, w = h * ratio;
        else if (wm == YGMeasureModeExactly && hm != YGMeasureModeExactly) h = w / ratio;
        else if (hm == YGMeasureModeExactly && wm != YGMeasureModeExactly) w = h * ratio;
        if (wm == YGMeasureModeAtMost) w = std::min(w, width);
        if (hm == YGMeasureModeAtMost) h = std::min(h, height);
        return {w, h};
    }

    IDWriteFactory *write_;
    FontOf font_;
    std::wstring locale_;
    std::wstring han_;  // the language Han characters are laid out in, where locale_ writes none (HanForms)
    Units u_;
    std::function<D2D1_SIZE_F(const skin::Box &)> natural_;
    YGConfigRef config_ = nullptr;
    std::vector<Mixed> mixed_;
    std::unique_ptr<Item> root_;
    std::map<std::wstring, Metrics> metrics_;
};

SkinView::Font Layout::Family(const css::Style &s) {
    for (const std::wstring &f : s.fontFamily) {
        if (f.empty()) continue;
        if (files::IsFileId(f) || parts::HasFamily(write_, f)) return font_(f);
        auto pick = [&](std::initializer_list<const wchar_t *> names) -> std::wstring {
            for (const wchar_t *n : names)
                if (parts::HasFamily(write_, n)) return n;
            return L"";
        };
        std::wstring generic;
        if (f == L"sans-serif" || f == L"system-ui" || f == L"ui-sans-serif" || f == L"ui-rounded") return font_(L"");
        if (f == L"serif" || f == L"ui-serif") generic = pick({L"Georgia", L"Times New Roman"});
        else if (f == L"monospace" || f == L"ui-monospace") generic = pick({L"Cascadia Mono", L"Consolas", L"Courier New"});
        else if (f == L"cursive") generic = pick({L"Segoe Script", L"Comic Sans MS"});
        else if (f == L"fantasy") generic = pick({L"Impact"});
        else if (f == L"emoji") generic = pick({L"Segoe UI Emoji"});
        else if (f == L"math") generic = pick({L"Cambria Math"});
        else if (f == L"Segoe Fluent Icons" || f == L"Segoe MDL2 Assets") return font_(f);
        if (!generic.empty()) return font_(generic);
    }
    return font_(L"");
}

Metrics Layout::MetricsOf(const css::Style &s) {
    const SkinView::Font font = Family(s);
    const std::wstring key = font.family + L"|" + std::to_wstring(s.fontWeight) + L"|" + std::to_wstring((int)s.fontStyle);
    if (const auto it = metrics_.find(key); it != metrics_.end()) return it->second;
    Metrics m;
    UINT32 index = 0;
    BOOL exists = FALSE;
    ComPtr<IDWriteFontFamily> family;
    ComPtr<IDWriteFont> face;
    if (font.collection && SUCCEEDED(font.collection->FindFamilyName(font.family.c_str(), &index, &exists)) && exists &&
        SUCCEEDED(font.collection->GetFontFamily(index, &family)) &&
        SUCCEEDED(family->GetFirstMatchingFont((DWRITE_FONT_WEIGHT)s.fontWeight, DWRITE_FONT_STRETCH_NORMAL,
                                               s.fontStyle == css::FontStyle::Normal ? DWRITE_FONT_STYLE_NORMAL : DWRITE_FONT_STYLE_ITALIC, &face))) {
        DWRITE_FONT_METRICS fm{};
        face->GetMetrics(&fm);
        const float u = std::max<float>(1.0f, fm.designUnitsPerEm);
        m.ascent = fm.ascent / u;
        m.descent = fm.descent / u;
        m.gap = fm.lineGap / u;
        m.cap = fm.capHeight / u;
        m.x = fm.xHeight / u;
        m.underline = fm.underlinePosition / u;
        m.underlineThickness = fm.underlineThickness / u;
        m.strike = fm.strikethroughPosition / u;
        m.strikeThickness = fm.strikethroughThickness / u;
    }
    metrics_.emplace(key, m);
    return m;
}

void Layout::Lay(Paragraph &p, float width, size_t cut) {
    width = std::max(1.0f, width);
    if (cut == std::wstring::npos && p.layout && std::fabs(p.laidFor - width) < 0.01f) return;
    p.layout.Reset();
    p.laidFor = width;
    const css::Style &b = *p.block;
    const SkinView::Font base = Family(b);
    const float size = FontPx(b);
    ComPtr<IDWriteTextFormat> format;
    if (FAILED(write_->CreateTextFormat(base.family.c_str(), base.collection.Get(), (DWRITE_FONT_WEIGHT)b.fontWeight,
                                        b.fontStyle == css::FontStyle::Normal ? DWRITE_FONT_STYLE_NORMAL : DWRITE_FONT_STYLE_ITALIC,
                                        DWRITE_FONT_STRETCH_NORMAL, size, locale_.c_str(), &format)))
        return;
    const bool nowrap = b.whiteSpace == css::WhiteSpace::NoWrap || b.whiteSpace == css::WhiteSpace::Pre || p.marquee;
    format->SetWordWrapping(nowrap                              ? DWRITE_WORD_WRAPPING_NO_WRAP
                            : b.wordBreak == css::WordBreak::BreakAll ? DWRITE_WORD_WRAPPING_CHARACTER
                            : b.breakAnywhere                     ? DWRITE_WORD_WRAPPING_EMERGENCY_BREAK
                            : b.wordBreak == css::WordBreak::KeepAll ? DWRITE_WORD_WRAPPING_WHOLE_WORD
                                                                     : DWRITE_WORD_WRAPPING_WRAP);
    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING;
    switch (b.textAlign) {
        case css::TextAlign::End:
        case css::TextAlign::Right: align = DWRITE_TEXT_ALIGNMENT_TRAILING; break;
        case css::TextAlign::Center: align = DWRITE_TEXT_ALIGNMENT_CENTER; break;
        case css::TextAlign::Justify: align = DWRITE_TEXT_ALIGNMENT_JUSTIFIED; break;
        default: break;
    }
    format->SetTextAlignment(align);
    const Metrics bm = MetricsOf(b);
    // line-height: CSS puts half the leading above the words and half below.
    float lineHeight = 0.0f;
    if (b.lineHeightNumber > 0) lineHeight = b.lineHeightNumber * size;
    else if (b.lineHeight.kind == Length::Kind::Value) lineHeight = u_.Px(b.lineHeight);
    if (lineHeight > 0) {
        const float content = (bm.ascent + bm.descent) * size;
        format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, lineHeight, (lineHeight - content) / 2.0f + bm.ascent * size);
    }
    // Cut short: the characters that fit, then the ellipsis, in the style of the last of them
    // (Paragraph::Kept gives the ellipsis to the run, span or decoration that reaches the cut).
    const bool cutting = cut != std::wstring::npos && cut <= p.text.size();
    const std::wstring text = cutting ? p.text.substr(0, cut) + L"\u2026" : p.text;
    p.kept = cutting ? cut : std::wstring::npos;
    if (FAILED(write_->CreateTextLayout(text.c_str(), (UINT32)text.size(), format.Get(), width, kHuge, &p.layout))) {
        p.layout.Reset();
        return;
    }
    HanForms(p.layout.Get(), text, han_);
    ComPtr<IDWriteTextLayout1> spaced;
    p.layout.As(&spaced);
    for (const Paragraph::Run &r : p.runs) {
        const css::Style &s = *r.style;
        DWRITE_TEXT_RANGE range{};
        if (!p.Kept(r.start, r.length, &range)) continue;
        const SkinView::Font f = Family(s);
        const float px = FontPx(s);
        p.layout->SetFontCollection(f.collection.Get(), range);
        p.layout->SetFontFamilyName(f.family.c_str(), range);
        p.layout->SetFontSize(px, range);
        p.layout->SetFontWeight((DWRITE_FONT_WEIGHT)s.fontWeight, range);
        p.layout->SetFontStyle(s.fontStyle == css::FontStyle::Normal ? DWRITE_FONT_STYLE_NORMAL : DWRITE_FONT_STYLE_ITALIC, range);
        if (spaced && s.letterSpacing.kind == Length::Kind::Value) spaced->SetCharacterSpacing(0.0f, u_.Px(s.letterSpacing), 0.0f, range);
        if (spaced && s.wordSpacing.kind == Length::Kind::Value)
            for (UINT32 i = range.startPosition; i < range.startPosition + range.length && i < text.size(); ++i)
                if (text[i] == L' ') spaced->SetCharacterSpacing(0.0f, u_.Px(s.wordSpacing) + u_.Px(s.letterSpacing), 0.0f, {i, 1});
        // OpenType features: font-variant-numeric's, then font-feature-settings', which win.
        std::vector<std::pair<std::wstring, int>> features = s.numericFeatures;
        for (const auto &f2 : s.featureSettings) {
            auto same = std::find_if(features.begin(), features.end(), [&](const auto &x) { return x.first == f2.first; });
            if (same != features.end()) same->second = f2.second;
            else features.push_back(f2);
        }
        if (!features.empty()) {
            ComPtr<IDWriteTypography> typography;
            if (SUCCEEDED(write_->CreateTypography(&typography))) {
                for (const auto &[tag, value] : features)
                    if (tag.size() == 4)
                        typography->AddFontFeature({(DWRITE_FONT_FEATURE_TAG)DWRITE_MAKE_OPENTYPE_TAG(tag[0], tag[1], tag[2], tag[3]), (UINT32)value});
                p.layout->SetTypography(typography.Get(), range);
            }
        }
        // Its ink: colour, outline, shadows; the decoration of the inline box it is in is set below.
        // An inline box's opacity fades its words, their outline and shadows with them.
        Ink *ink = new Ink;
        ink->hidden = s.visibility != css::Visibility::Visible;
        ink->color = ColorF(s.color, r.opacity);
        const float strokeWidth = u_.Px(s.textStrokeWidth);
        if (strokeWidth > 0) {
            ink->strokeWidth = strokeWidth;
            ink->stroke = ColorF(s.textStrokeCurrentColor ? s.color : s.textStrokeColor, r.opacity);
            ink->strokeFirst = s.paintStrokeFirst;
        }
        for (const css::Shadow &sh : s.textShadow)
            ink->shadows.push_back({u_.Px(sh.x), u_.Px(sh.y), u_.Px(sh.blur), ColorF(sh.currentColor ? s.color : sh.color, r.opacity)});
        ink->ascent = MetricsOf(s).ascent * px;
        ink->decoration = ColorF(s.color, r.opacity);
        ink->decorationInked = s.inked;
        // The inline elements whose background fills these words' letters (spans open outermost first).
        for (const Paragraph::Span &span : p.spans)
            if (span.start <= r.start && r.start + r.length <= span.start + span.length) {
                if (Lettered(span.box->style)) ink->clips.push_back(span.box);
                if (span.box->letters) ink->letters = span.box;
            }
        ink->inked = s.inked;
        ink->opacity = r.opacity;
        p.layout->SetDrawingEffect(ink, range);
        ink->Release();
    }
    // Decorations belong to the inline box that has them, and are drawn across all it holds.
    for (const Paragraph::Span &span : p.spans) {
        const css::Style &s = span.box->style;
        DWRITE_TEXT_RANGE range{};
        if ((!s.underline && !s.lineThrough && !s.overline) || !p.Kept(span.start, span.length, &range)) continue;
        if (s.underline) p.layout->SetUnderline(TRUE, range);
        if (s.lineThrough) p.layout->SetStrikethrough(TRUE, range);
        for (UINT32 i = range.startPosition; i < range.startPosition + range.length; ++i) {
            IUnknown *effect = nullptr;
            if (FAILED(p.layout->GetDrawingEffect(i, &effect, nullptr)) || !effect) continue;
            Ink *ink = static_cast<Ink *>(effect);
            ink->overline = ink->overline || s.overline;
            ink->decoration = ColorF(s.decorationCurrentColor ? s.color : s.decorationColor);
            ink->decorationInked = s.decorationCurrentColor && s.inked;
            if (s.decorationThickness.kind == Length::Kind::Value) ink->thickness = u_.Px(s.decorationThickness);
            effect->Release();
        }
    }
    if (b.underline) p.layout->SetUnderline(TRUE, {0, (UINT32)text.size()});
    if (b.lineThrough) p.layout->SetStrikethrough(TRUE, {0, (UINT32)text.size()});
    for (const Paragraph::Placed &a : p.atoms) {
        // One past where the words were cut is not laid out (its character there is the ellipsis).
        if (cutting && a.at >= cut) continue;
        Item &atom = *a.item;
        const float w = YGNodeLayoutGetWidth(atom.node), h = YGNodeLayoutGetHeight(atom.node);
        const css::Style &as = atom.box->style;
        // Where it sits on the line: its bottom on the baseline (a replaced element's, or an
        // inline box's last baseline), or as vertical-align moves it.
        // An inline-block's baseline is that of its last line of words, unless it clips what it holds
        // or has none: then, as for a replaced element, its bottom.
        float baseline = h;
        const bool clips = as.overflowX != css::Overflow::Visible || as.overflowY != css::Overflow::Visible;
        if (!IsReplaced(*atom.box) && !clips) {
            const float last = LastBaseline(atom);
            if (last >= 0.0f) baseline = last;
        }
        const float parentPx = FontPx(b);
        switch (as.verticalAlign) {
            case css::VerticalAlign::Middle: baseline = h / 2.0f + bm.x * parentPx / 2.0f; break;
            case css::VerticalAlign::Super: baseline += parentPx * 0.33f; break;
            case css::VerticalAlign::Sub: baseline -= parentPx * 0.2f; break;
            case css::VerticalAlign::TextTop: baseline = bm.ascent * parentPx; break;
            case css::VerticalAlign::TextBottom: baseline = h - bm.descent * parentPx; break;
            case css::VerticalAlign::Length: baseline += u_.Px(as.verticalShift, lineHeight > 0 ? lineHeight : size * 1.2f); break;
            default: break;
        }
        // Its margins take room on the line as its box does.
        const float ml = YGNodeLayoutGetMargin(atom.node, YGEdgeLeft), mr = YGNodeLayoutGetMargin(atom.node, YGEdgeRight);
        const float mt = YGNodeLayoutGetMargin(atom.node, YGEdgeTop), mb = YGNodeLayoutGetMargin(atom.node, YGEdgeBottom);
        Atom *object = new Atom(ml + w + mr, mt + h + mb, baseline >= h ? baseline + mt + mb : baseline + mt);
        p.layout->SetInlineObject(object, {a.at, 1});
        object->Release();
    }
    // Words on one line too long for it start where the line starts, whatever text-align says, as
    // CSS has it: what does not fit goes past its end, and words scrolling round begin at their
    // beginning.
    if (nowrap && align != DWRITE_TEXT_ALIGNMENT_LEADING) {
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(p.layout->GetMetrics(&m)) && m.widthIncludingTrailingWhitespace > width + 0.5f)
            p.layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }
    // The ellipsis's width in the style `s` of the words it would follow (the block's where null).
    auto ellipsis = [&](const css::Style *s) {
        float sign = size;
        ComPtr<IDWriteTextLayout> alone;
        if (SUCCEEDED(write_->CreateTextLayout(L"\u2026", 1, format.Get(), kHuge, kHuge, &alone))) {
            if (s) {
                const SkinView::Font f = Family(*s);
                alone->SetFontCollection(f.collection.Get(), {0, 1});
                alone->SetFontFamilyName(f.family.c_str(), {0, 1});
                alone->SetFontSize(FontPx(*s), {0, 1});
                alone->SetFontWeight((DWRITE_FONT_WEIGHT)s->fontWeight, {0, 1});
            }
            DWRITE_TEXT_METRICS am{};
            alone->GetMetrics(&am);
            sign = am.widthIncludingTrailingWhitespace;
        }
        return sign;
    };
    // Words cut short: an ellipsis where they leave a block that clips them on their one line, cut
    // where the words before it and it fit; or past its last line (line-clamp, below).
    const bool clips = b.overflowX != css::Overflow::Visible;
    if (!cutting && clips && b.textOverflow == css::TextOverflow::Ellipsis && nowrap && p.atoms.empty() && b.lineClamp <= 0) {
        DWRITE_TEXT_METRICS m{};
        p.layout->GetMetrics(&m);
        if (m.widthIncludingTrailingWhitespace > width + 0.5f) {
            const float sign = ellipsis(p.runs.empty() ? nullptr : p.runs.back().style);
            BOOL trailing = FALSE, inside = FALSE;
            DWRITE_HIT_TEST_METRICS hit{};
            size_t at = 0;
            if (SUCCEEDED(p.layout->HitTestPoint(m.left + std::max(0.0f, width - sign), 1.0f, &trailing, &inside, &hit))) at = hit.textPosition;
            // Measured from where the words begin: words too long for their line begin at its start,
            // whatever the alignment. The character under the point does not fit, nor do the
            // spaces before it.
            at = std::min(at, p.text.size());
            while (at > 0 && p.text[at - 1] == L' ') --at;
            return Lay(p, width, at);
        }
    }
    // At most line-clamp lines, cut as browsers cut -webkit-line-clamp: the lines past the last are
    // left out, and the last ends in an ellipsis after as many of its characters as fit on it beside
    // the ellipsis, the spaces before it dropped. Laid out again as those characters and the
    // ellipsis (Lay's cut): the lines before the last hold the same words, so they wrap as they did.
    if (!cutting && b.lineClamp > 0) {
        UINT32 count = 0;
        p.layout->GetLineMetrics(nullptr, 0, &count);
        if (count > (UINT32)b.lineClamp) {
            std::vector<DWRITE_LINE_METRICS> lines(count);
            p.layout->GetLineMetrics(lines.data(), count, &count);
            const UINT32 last = (UINT32)b.lineClamp - 1;
            UINT32 start = 0;
            float top = 0.0f;
            for (UINT32 i = 0; i < last; ++i) {
                start += lines[i].length;
                top += lines[i].height;
            }
            const UINT32 end = start + lines[last].length - std::min(lines[last].length, lines[last].trailingWhitespaceLength);
            // The ellipsis in the style of the last character of the line, spaced as its letters are.
            const css::Style *after = nullptr;
            for (const Paragraph::Run &r : p.runs)
                if (end > r.start && end - 1 < r.start + r.length) after = r.style;
            float sign = ellipsis(after);
            if (after && after->letterSpacing.kind == Length::Kind::Value) sign += u_.Px(after->letterSpacing);
            // How wide the line's words are: all of them fit beside the ellipsis, or those before the
            // point the ellipsis would have to start at (the character under it does not fit).
            float left = FLT_MAX, right = -FLT_MAX;
            UINT32 found = 0;
            if (end > start) p.layout->HitTestTextRange(start, end - start, 0, 0, nullptr, 0, &found);
            std::vector<DWRITE_HIT_TEST_METRICS> hits(found);
            if (found && SUCCEEDED(p.layout->HitTestTextRange(start, end - start, 0, 0, hits.data(), found, &found)))
                for (UINT32 i = 0; i < found; ++i) {
                    left = std::min(left, hits[i].left);
                    right = std::max(right, hits[i].left + hits[i].width);
                }
            size_t at = end;
            if (left <= right && right - left + sign > width + 0.5f) {
                BOOL trailing = FALSE, inside = FALSE;
                DWRITE_HIT_TEST_METRICS hit{};
                if (SUCCEEDED(p.layout->HitTestPoint(left + std::max(0.0f, width - sign), top + lines[last].height / 2.0f, &trailing, &inside, &hit)))
                    at = std::clamp<size_t>(hit.textPosition, start, end);
            }
            while (at > 0 && p.text[at - 1] == L' ') --at;
            // The characters and the ellipsis may take a little more room together than measured
            // apart (kerning, a font of its own for the ellipsis): one character fewer until the
            // ellipsis stays on the last line.
            for (int tries = 0; tries < 8; ++tries) {
                Lay(p, width, at);
                UINT32 laid = 0;
                if (p.layout) p.layout->GetLineMetrics(nullptr, 0, &laid);
                if (!p.layout || laid <= (UINT32)b.lineClamp) return;
                if (at == 0) break;
                --at;
                if (at > 0 && IS_SURROGATE_PAIR(p.text[at - 1], p.text[at])) --at;
                while (at > 0 && p.text[at - 1] == L' ') --at;
            }
            // Still more lines (nothing that fits with the ellipsis, or a font that keeps it apart):
            // what is past the last line is not drawn.
            p.layout->GetLineMetrics(nullptr, 0, &count);
            lines.resize(count);
            p.layout->GetLineMetrics(lines.data(), count, &count);
            float h = 0;
            for (UINT32 i = 0; i < (UINT32)b.lineClamp && i < count; ++i) h += lines[i].height;
            p.layout->SetMaxHeight(h + 0.5f);
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            p.layout->SetTrimming(&trimming, nullptr);
            Trim(p);
            return;
        }
    }
    Trim(p);
}

void Layout::Trim(Paragraph &p) {
    const css::Style &b = *p.block;
    const Metrics bm = MetricsOf(b);
    const float size = FontPx(b);
    // text-box-trim: the first line from the top of its capitals (or as the edge says), the last
    // to its baseline.
    p.trimTop = p.trimBottom = 0.0f;
    if (p.layout && b.textBoxTrim != css::TextBoxTrim::None) {
        UINT32 count = 0;
        p.layout->GetLineMetrics(nullptr, 0, &count);
        if (count) {
            std::vector<DWRITE_LINE_METRICS> lines(count);
            p.layout->GetLineMetrics(lines.data(), count, &count);
            if (b.textBoxTrim == css::TextBoxTrim::Start || b.textBoxTrim == css::TextBoxTrim::Both) {
                float over = bm.ascent;
                switch (b.textBoxOver) {
                    case css::TextEdge::Cap: over = bm.cap; break;
                    case css::TextEdge::Ex: over = bm.x; break;
                    case css::TextEdge::Ideographic:
                    case css::TextEdge::IdeographicInk: over = (bm.ascent + bm.descent) * 0.88f - bm.descent * 0.6f; break;
                    default: break;
                }
                p.trimTop = std::max(0.0f, lines[0].baseline - over * size);
            }
            if (b.textBoxTrim == css::TextBoxTrim::End || b.textBoxTrim == css::TextBoxTrim::Both) {
                float under = 0.0f;
                if (b.textBoxUnder == css::TextEdge::Text || b.textBoxUnder == css::TextEdge::Auto) under = bm.descent;
                if (b.textBoxUnder == css::TextEdge::Ideographic || b.textBoxUnder == css::TextEdge::IdeographicInk) under = bm.descent * 0.6f;
                const DWRITE_LINE_METRICS &last = lines[count - 1];
                float top = 0;
                for (UINT32 i = 0; i + 1 < count; ++i) top += lines[i].height;
                DWRITE_TEXT_METRICS m{};
                p.layout->GetMetrics(&m);
                p.trimBottom = std::max(0.0f, m.height - (top + last.baseline + under * size));
            }
        }
    }
}

// --- painting ------------------------------------------------------------------------------------

// Draws the words of a paragraph: glyphs filled, outlined and shadowed as their Ink says, their
// decorations, and nothing for inline objects (the boxes are painted as items).
class Painter : public IDWriteTextRenderer {
public:
    Painter(ID2D1DeviceContext *dc, ID2D1Factory *factory) : dc_(dc), factory_(factory) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWritePixelSnapping) || id == __uuidof(IDWriteTextRenderer)) {
            *out = static_cast<IDWriteTextRenderer *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void *context, BOOL *disabled) override {
        *disabled = context && static_cast<const Fills *>(context)->unsnapped;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void *, DWRITE_MATRIX *m) override {
        dc_->GetTransform(reinterpret_cast<D2D1_MATRIX_3X2_F *>(m));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void *, FLOAT *ppd) override {
        *ppd = 1.0f;
        return S_OK;
    }

    // `context` is the Fills the letters take (null for none): backgrounds painted as part of their
    // fill, over their shadows and under their colour, inside their outline unless paint-order puts
    // the outline first.
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void *context, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN *run,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION *, IUnknown *effect) override {
        const Ink *ink = effect ? static_cast<const Ink *>(effect) : nullptr;
        if (ink && ink->hidden) return S_OK;
        const D2D1_COLOR_F color = ink ? ink->color : D2D1::ColorF(1, 1, 1, 1);
        ComPtr<ID2D1PathGeometry> outline;
        auto geometry = [&]() -> ID2D1PathGeometry * {
            if (outline) return outline.Get();
            ComPtr<ID2D1PathGeometry> path;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(factory_->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return nullptr;
            run->fontFace->GetGlyphRunOutline(run->fontEmSize, run->glyphIndices, run->glyphAdvances, run->glyphOffsets, run->glyphCount,
                                              run->isSideways, run->bidiLevel % 2, sink.Get());
            sink->Close();
            outline = path;
            return outline.Get();
        };
        // Shadows, the last listed first so that the first is on top.
        if (ink)
            for (auto it = ink->shadows.rbegin(); it != ink->shadows.rend(); ++it) {
                ComPtr<ID2D1SolidColorBrush> brush;
                if (FAILED(dc_->CreateSolidColorBrush(it->color, &brush))) continue;
                if (it->blur <= 0.0f) {
                    dc_->DrawGlyphRun(D2D1::Point2F(x + it->x, y + it->y), run, brush.Get(), mode);
                    continue;
                }
                Blurred(it->blur / 2.0f, [&] { dc_->DrawGlyphRun(D2D1::Point2F(x + it->x, y + it->y), run, brush.Get(), mode); });
            }
        ComPtr<ID2D1SolidColorBrush> solid, stroke;
        dc_->CreateSolidColorBrush(color, &solid);
        ComPtr<ID2D1Brush> fill = Gradient(context, ink);
        if (!fill) fill = solid;
        auto strokeIt = [&]() {
            if (!ink || ink->strokeWidth <= 0.0f) return;
            ID2D1PathGeometry *g = geometry();
            if (!g || FAILED(dc_->CreateSolidColorBrush(ink->stroke, &stroke))) return;
            D2D1_MATRIX_3X2_F before;
            dc_->GetTransform(&before);
            dc_->SetTransform(D2D1::Matrix3x2F::Translation(x, y) * before);
            dc_->DrawGeometry(g, stroke.Get(), ink->strokeWidth, round_.Get());
            dc_->SetTransform(before);
        };
        if (ink && ink->strokeFirst) strokeIt();
        if (const Fills *fills = static_cast<const Fills *>(context)) {
            for (const Fill &f : fills->blocks) Letters(f, x, y, mode, run, D2D1::Point2F());
            if (ink)
                for (const skin::Box *box : ink->clips)
                    if (const auto it = fills->spans.find(box); it != fills->spans.end()) Letters(it->second, x, y, mode, run, fills->shift);
        }
        if (fill) dc_->DrawGlyphRun(D2D1::Point2F(x, y), run, fill.Get(), mode);
        if (!(ink && ink->strokeFirst)) strokeIt();
        if (ink && ink->overline) {
            float width = 0;
            for (UINT32 i = 0; i < run->glyphCount; ++i) width += run->glyphAdvances[i];
            const ComPtr<ID2D1Brush> line = LineBrush(context, ink);
            const float t = ink->thickness > 0 ? ink->thickness : std::max(1.0f, run->fontEmSize * 0.05f);
            if (line)
                dc_->FillRectangle(D2D1::RectF(x, y - ink->ascent, x + width, y - ink->ascent + t), line.Get());
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void *context, FLOAT x, FLOAT y, const DWRITE_UNDERLINE *u, IUnknown *effect) override {
        return Line(context, x, y + u->offset, u->width, u->thickness, effect);
    }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void *context, FLOAT x, FLOAT y, const DWRITE_STRIKETHROUGH *s, IUnknown *effect) override {
        return Line(context, x, y + s->offset, s->width, s->thickness, effect);
    }
    // An inline box (Atom) is painted as a box of its own; anything else, such as the ellipsis that
    // cuts words short, draws itself through this renderer.
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void *context, FLOAT x, FLOAT y, IDWriteInlineObject *object, BOOL sideways, BOOL rtl,
                                               IUnknown *effect) override {
        if (!object || dynamic_cast<Atom *>(object)) return S_OK;
        return object->Draw(context, this, x, y, sideways, rtl, effect);
    }

    // Draws what `draw` draws, blurred by `sigma` pixels.
    void Blurred(float sigma, const std::function<void()> &draw) {
        ComPtr<ID2D1Image> target;
        ComPtr<ID2D1CommandList> list;
        ComPtr<ID2D1Effect> blur;
        dc_->GetTarget(&target);
        if (!target || FAILED(dc_->CreateCommandList(&list)) || FAILED(dc_->CreateEffect(CLSID_D2D1GaussianBlur, &blur))) return;
        dc_->SetTarget(list.Get());
        draw();
        dc_->SetTarget(target.Get());
        if (FAILED(list->Close())) return;
        blur->SetInput(0, list.Get());
        blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, std::max(0.1f, sigma));
        D2D1_MATRIX_3X2_F before;
        dc_->GetTransform(&before);
        dc_->SetTransform(D2D1::IdentityMatrix());
        dc_->DrawImage(blur.Get());
        dc_->SetTransform(before);
    }

    ComPtr<ID2D1StrokeStyle> round_;

private:
    // Fills a glyph run with a background painted in the panel bitmap's pixels, moved by `shift` of
    // them (Fills::shift). An image brush puts the top left of the part of the image it takes at its
    // own origin: moved back there, and through the inverse of the transform the run is drawn through,
    // each pixel takes the background's own.
    void Letters(const Fill &f, float x, float y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN *run, D2D1_POINT_2F shift) {
        if (!f.image) return;
        D2D1::Matrix3x2F back;
        dc_->GetTransform(&back);
        if (!back.Invert()) return;
        const D2D1_MATRIX_3X2_F place = D2D1::Matrix3x2F::Translation(f.area.left + shift.x, f.area.top + shift.y) * back;
        ComPtr<ID2D1ImageBrush> brush;
        if (FAILED(dc_->CreateImageBrush(f.image.Get(), D2D1::ImageBrushProperties(f.area), D2D1::BrushProperties(1.0f, place), &brush))) return;
        dc_->DrawGlyphRun(D2D1::Point2F(x, y), run, brush.Get(), mode);
    }

    // The gradient of the text effects that words with `ink` are drawn with, placed for the current
    // transform; null for words that take none.
    ComPtr<ID2D1Brush> Gradient(void *context, const Ink *ink) {
        const Fills *fills = static_cast<const Fills *>(context);
        if (!fills || !ink || !ink->inked) return nullptr;
        const Gradated *g = fills->letters.empty() ? nullptr : &fills->letters.back();
        D2D1_POINT_2F shift{};
        if (const auto it = ink->letters ? fills->spanLetters.find(ink->letters) : fills->spanLetters.end(); it != fills->spanLetters.end())
            g = &it->second, shift = fills->shift;
        D2D1::Matrix3x2F back;
        dc_->GetTransform(&back);
        if (!g || !g->brush || !back.Invert()) return nullptr;
        g->brush->SetTransform(g->world * D2D1::Matrix3x2F::Translation(shift.x, shift.y) * back);
        g->brush->SetOpacity(ink->opacity);
        return g->brush;
    }

    // What a line under, over or through words with `ink` is drawn with: as the words where it has no colour
    // of its own.
    ComPtr<ID2D1Brush> LineBrush(void *context, const Ink *ink) {
        if (ink && ink->decorationInked)
            if (ComPtr<ID2D1Brush> g = Gradient(context, ink)) return g;
        ComPtr<ID2D1SolidColorBrush> brush;
        dc_->CreateSolidColorBrush(ink ? ink->decoration : D2D1::ColorF(1, 1, 1, 1), &brush);
        return brush;
    }

    HRESULT Line(void *context, float x, float y, float width, float thickness, IUnknown *effect) {
        const Ink *ink = effect ? static_cast<const Ink *>(effect) : nullptr;
        if (ink && ink->hidden) return S_OK;
        const ComPtr<ID2D1Brush> brush = LineBrush(context, ink);
        if (!brush) return S_OK;
        const float t = ink && ink->thickness > 0 ? ink->thickness : thickness;
        dc_->FillRectangle(D2D1::RectF(x, y, x + width, y + t), brush.Get());
        return S_OK;
    }

    std::atomic<ULONG> refs_{1};
    ID2D1DeviceContext *dc_;
    ID2D1Factory *factory_;
};

}  // namespace

// --- building a box panel ------------------------------------------------------------------------

namespace {

// The radii of a box's corners in pixels, horizontal and vertical, scaled down together where
// neighbours would overlap (as CSS does).
void Radii(const css::Style &s, const Units &u, float w, float h, float out[4][2]) {
    for (int i = 0; i < 4; ++i) {
        out[i][0] = std::max(0.0f, u.Px(s.radius[i][0], w));
        out[i][1] = std::max(0.0f, u.Px(s.radius[i][1], h));
    }
    float f = 1.0f;
    auto fit = [&](float sum, float side) {
        if (sum > side && sum > 0) f = std::min(f, side / sum);
    };
    fit(out[0][0] + out[1][0], w);
    fit(out[3][0] + out[2][0], w);
    fit(out[0][1] + out[3][1], h);
    fit(out[1][1] + out[2][1], h);
    for (int i = 0; i < 4; ++i) out[i][0] *= f, out[i][1] *= f;
}

// A box with rounded corners as a geometry: a rounded rectangle when the corners are alike, a path
// otherwise.
ComPtr<ID2D1Geometry> Rounded(ID2D1Factory *factory, const D2D1_RECT_F &r, const float radii[4][2]) {
    ComPtr<ID2D1Geometry> out;
    bool same = true;
    for (int i = 1; i < 4; ++i) same = same && radii[i][0] == radii[0][0] && radii[i][1] == radii[0][1];
    if (same) {
        ComPtr<ID2D1RoundedRectangleGeometry> rr;
        if (SUCCEEDED(factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(r, radii[0][0], radii[0][1]), &rr))) out = rr;
        return out;
    }
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return out;
    auto arc = [&](float x, float y, float rx, float ry) {
        if (rx > 0 && ry > 0)
            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(x, y), D2D1::SizeF(rx, ry), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        else
            sink->AddLine(D2D1::Point2F(x, y));
    };
    sink->BeginFigure(D2D1::Point2F(r.left + radii[0][0], r.top), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(r.right - radii[1][0], r.top));
    arc(r.right, r.top + radii[1][1], radii[1][0], radii[1][1]);
    sink->AddLine(D2D1::Point2F(r.right, r.bottom - radii[2][1]));
    arc(r.right - radii[2][0], r.bottom, radii[2][0], radii[2][1]);
    sink->AddLine(D2D1::Point2F(r.left + radii[3][0], r.bottom));
    arc(r.left, r.bottom - radii[3][1], radii[3][0], radii[3][1]);
    sink->AddLine(D2D1::Point2F(r.left, r.top + radii[0][1]));
    arc(r.left + radii[0][0], r.top, radii[0][0], radii[0][1]);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(sink->Close())) out = path;
    return out;
}

// The radii of an inner edge: the outer ones less what lies between.
void Inset(const float outer[4][2], const float edge[4], float out[4][2]) {
    // top-left: left, top; top-right: right, top; bottom-right: right, bottom; bottom-left: left, bottom
    const float h[4] = {edge[3], edge[1], edge[1], edge[3]}, v[4] = {edge[0], edge[0], edge[2], edge[2]};
    for (int i = 0; i < 4; ++i) out[i][0] = std::max(0.0f, outer[i][0] - h[i]), out[i][1] = std::max(0.0f, outer[i][1] - v[i]);
}

// The matrix of a CSS colour filter (Filter Effects Level 1), for Direct2D's colour matrix: 5 rows
// of 4, the last the offsets.
D2D1_MATRIX_5X4_F ColorMatrix(const css::Filter &f) {
    const float a = f.amount;
    D2D1_MATRIX_5X4_F m = D2D1::Matrix5x4F(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0);
    auto set = [&](const float r[3][3]) {
        // Direct2D multiplies row vectors: out = in * M, so the CSS matrix (column vectors) transposed.
        m = D2D1::Matrix5x4F(r[0][0], r[1][0], r[2][0], 0, r[0][1], r[1][1], r[2][1], 0, r[0][2], r[1][2], r[2][2], 0, 0, 0, 0, 1, 0, 0, 0, 0);
    };
    switch (f.kind) {
        case css::Filter::Kind::Grayscale: {
            const float k = 1 - std::min(a, 1.0f);
            const float r[3][3] = {{0.2126f + 0.7874f * k, 0.7152f - 0.7152f * k, 0.0722f - 0.0722f * k},
                                   {0.2126f - 0.2126f * k, 0.7152f + 0.2848f * k, 0.0722f - 0.0722f * k},
                                   {0.2126f - 0.2126f * k, 0.7152f - 0.7152f * k, 0.0722f + 0.9278f * k}};
            set(r);
            break;
        }
        case css::Filter::Kind::Sepia: {
            const float k = 1 - std::min(a, 1.0f);
            const float r[3][3] = {{0.393f + 0.607f * k, 0.769f - 0.769f * k, 0.189f - 0.189f * k},
                                   {0.349f - 0.349f * k, 0.686f + 0.314f * k, 0.168f - 0.168f * k},
                                   {0.272f - 0.272f * k, 0.534f - 0.534f * k, 0.131f + 0.869f * k}};
            set(r);
            break;
        }
        case css::Filter::Kind::Saturate: {
            const float s = a;
            const float r[3][3] = {{0.213f + 0.787f * s, 0.715f - 0.715f * s, 0.072f - 0.072f * s},
                                   {0.213f - 0.213f * s, 0.715f + 0.285f * s, 0.072f - 0.072f * s},
                                   {0.213f - 0.213f * s, 0.715f - 0.715f * s, 0.072f + 0.928f * s}};
            set(r);
            break;
        }
        case css::Filter::Kind::HueRotate: {
            const float rad = a * 3.14159265f / 180.0f, c = std::cos(rad), s = std::sin(rad);
            const float r[3][3] = {{0.213f + c * 0.787f - s * 0.213f, 0.715f - c * 0.715f - s * 0.715f, 0.072f - c * 0.072f + s * 0.928f},
                                   {0.213f - c * 0.213f + s * 0.143f, 0.715f + c * 0.285f + s * 0.140f, 0.072f - c * 0.072f - s * 0.283f},
                                   {0.213f - c * 0.213f - s * 0.787f, 0.715f - c * 0.715f + s * 0.715f, 0.072f + c * 0.928f + s * 0.072f}};
            set(r);
            break;
        }
        case css::Filter::Kind::Brightness: m = D2D1::Matrix5x4F(a, 0, 0, 0, 0, a, 0, 0, 0, 0, a, 0, 0, 0, 0, 1, 0, 0, 0, 0); break;
        case css::Filter::Kind::Contrast: {
            const float o = 0.5f - 0.5f * a;
            m = D2D1::Matrix5x4F(a, 0, 0, 0, 0, a, 0, 0, 0, 0, a, 0, 0, 0, 0, 1, o, o, o, 0);
            break;
        }
        case css::Filter::Kind::Invert: {
            const float k = std::min(a, 1.0f), d = 1 - 2 * k;
            m = D2D1::Matrix5x4F(d, 0, 0, 0, 0, d, 0, 0, 0, 0, d, 0, 0, 0, 0, 1, k, k, k, 0);
            break;
        }
        case css::Filter::Kind::Opacity: m = D2D1::Matrix5x4F(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, std::min(a, 1.0f), 0, 0, 0, 0); break;
        default: break;
    }
    return m;
}

}  // namespace

D2D1_BLEND_MODE parts::BlendMode(css::BlendMode mode) {
    using M = css::BlendMode;
    switch (mode) {
        case M::Multiply: return D2D1_BLEND_MODE_MULTIPLY;
        case M::Screen: return D2D1_BLEND_MODE_SCREEN;
        case M::Overlay: return D2D1_BLEND_MODE_OVERLAY;
        case M::Darken: return D2D1_BLEND_MODE_DARKEN;
        case M::Lighten: return D2D1_BLEND_MODE_LIGHTEN;
        case M::ColorDodge: return D2D1_BLEND_MODE_COLOR_DODGE;
        case M::ColorBurn: return D2D1_BLEND_MODE_COLOR_BURN;
        case M::HardLight: return D2D1_BLEND_MODE_HARD_LIGHT;
        case M::SoftLight: return D2D1_BLEND_MODE_SOFT_LIGHT;
        case M::Difference: return D2D1_BLEND_MODE_DIFFERENCE;
        case M::Exclusion: return D2D1_BLEND_MODE_EXCLUSION;
        case M::Hue: return D2D1_BLEND_MODE_HUE;
        case M::Saturation: return D2D1_BLEND_MODE_SATURATION;
        case M::Color: return D2D1_BLEND_MODE_COLOR;
        case M::Luminosity: return D2D1_BLEND_MODE_LUMINOSITY;
        default: return D2D1_BLEND_MODE_MULTIPLY;
    }
}

ComPtr<ID2D1Image> parts::Filters(ID2D1DeviceContext *dc, ID2D1Image *input, const std::vector<css::Filter> &filters,
                                  const std::function<float(const Length &)> &px, const css::Color &color,
                                  std::vector<ComPtr<ID2D1Effect>> *chain, bool hard) {
    ComPtr<ID2D1Image> image = input;
    for (const css::Filter &f : filters) {
        ComPtr<ID2D1Effect> e;
        if (f.kind == css::Filter::Kind::Blur) {
            if (FAILED(dc->CreateEffect(CLSID_D2D1GaussianBlur, &e))) continue;
            e->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, std::max(0.1f, px(f.radius)));
            if (hard) e->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
            e->SetInput(0, image.Get());
        } else if (f.kind == css::Filter::Kind::DropShadow) {
            ComPtr<ID2D1Effect> shadow, offset, over;
            if (FAILED(dc->CreateEffect(CLSID_D2D1Shadow, &shadow)) || FAILED(dc->CreateEffect(CLSID_D2D12DAffineTransform, &offset)) ||
                FAILED(dc->CreateEffect(CLSID_D2D1Composite, &over)))
                continue;
            const css::Color c = f.shadow.currentColor ? color : f.shadow.color;
            shadow->SetInput(0, image.Get());
            shadow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, std::max(0.1f, px(f.shadow.blur) / 2.0f));
            shadow->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(c.r, c.g, c.b, c.a));
            offset->SetInputEffect(0, shadow.Get());
            offset->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, D2D1::Matrix3x2F::Translation(px(f.shadow.x), px(f.shadow.y)));
            over->SetInputEffect(0, offset.Get());
            over->SetInput(1, image.Get());
            chain->push_back(shadow);
            chain->push_back(offset);
            e = over;
        } else {
            if (FAILED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &e))) continue;
            e->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, ColorMatrix(f));
            e->SetInput(0, image.Get());
        }
        chain->push_back(e);
        ComPtr<ID2D1Image> out;
        e->GetOutput(&out);
        image = out;
    }
    return image;
}

// How fast a glow of strength 1 thickens with the light it gathers.
constexpr float kGlowGain = 4.0f;
// CLSID_D2D1AlphaMask (Windows 10 1607), which the SDK hides at this _WIN32_WINNT. Before that Windows
// has no such effect, and nothing glows.
constexpr GUID kAlphaMask = {0xc80ecff0, 0x3fd5, 0x4f05, {0x83, 0x28, 0xc5, 0xd1, 0x72, 0x4b, 0x4f, 0x0a}};

// The effects a glow is worked out with, one fed to the next, kept until what they give is drawn.
struct GlowChain {
    ID2D1DeviceContext *dc;
    std::vector<ComPtr<ID2D1Effect>> kept;

    // Each of them in half floats: a wide layer of a thin line is a few levels of 255, which eight bits
    // would draw in rings once the strength multiplies them. Left to themselves they take the precision
    // of what they are given, a bitmap's eight bits.
    ComPtr<ID2D1Effect> Make(REFCLSID id) {
        ComPtr<ID2D1Effect> e;
        if (SUCCEEDED(dc->CreateEffect(id, &e))) {
            e->SetValue(D2D1_PROPERTY_PRECISION, D2D1_BUFFER_PRECISION_16BPC_FLOAT);
            kept.push_back(e);
        }
        return e;
    }
    static ComPtr<ID2D1Image> Out(ID2D1Effect *e) {
        ComPtr<ID2D1Image> o;
        e->GetOutput(&o);
        return o;
    }
    // `image` drawn into a bitmap of its own, in half floats, and that bitmap put back where `image` lies; null
    // when it cannot be (the image is empty or larger than kLargest, or Direct2D refuses), for using it as it
    // is. Direct2D keeps no effect's output: an image that several effects read is worked out again for each.
    ComPtr<ID2D1Image> Drawn(ID2D1Image *image) {
        constexpr float kLargest = 4096.0f;
        D2D1_RECT_F r{};
        float dpiX = 0.0f, dpiY = 0.0f;
        dc->GetDpi(&dpiX, &dpiY);
        if (!image || dpiX != 96.0f || dpiY != 96.0f || FAILED(dc->GetImageLocalBounds(image, &r))) return nullptr;
        const float left = std::floor(r.left), top = std::floor(r.top), width = std::ceil(r.right) - left, height = std::ceil(r.bottom) - top;
        if (!(width >= 1.0f && height >= 1.0f && width <= kLargest && height <= kLargest)) return nullptr;
        ComPtr<ID2D1Bitmap1> bitmap;
        ComPtr<ID2D1Image> target;
        const D2D1_BITMAP_PROPERTIES1 props =
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_R16G16B16A16_FLOAT, D2D1_ALPHA_MODE_PREMULTIPLIED));
        dc->GetTarget(&target);
        if (!target || FAILED(dc->CreateBitmap(D2D1::SizeU((UINT32)width, (UINT32)height), nullptr, 0, &props, &bitmap))) return nullptr;
        D2D1_MATRIX_3X2_F before;
        dc->GetTransform(&before);
        dc->SetTarget(bitmap.Get());
        dc->SetTransform(D2D1::IdentityMatrix());
        dc->Clear(D2D1::ColorF(0, 0, 0, 0));
        dc->DrawImage(image, D2D1::Point2F(-left, -top));
        dc->SetTarget(target.Get());
        dc->SetTransform(before);
        const ComPtr<ID2D1Effect> e = Make(CLSID_D2D12DAffineTransform);
        if (!e) return nullptr;
        e->SetInput(0, bitmap.Get());
        e->SetValue(D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE, D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        e->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, D2D1::Matrix3x2F::Translation(left, top));
        return Out(e.Get());
    }
    // On the colours as they are, times their alpha (D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT takes them so),
    // or on the colours themselves, what comes out of it kept between 0 and 1.
    ComPtr<ID2D1Image> Through(ID2D1Image *from, const D2D1_MATRIX_5X4_F &matrix, bool colours = false) {
        const ComPtr<ID2D1Effect> e = from ? Make(CLSID_D2D1ColorMatrix) : nullptr;
        if (!e) return nullptr;
        e->SetInput(0, from);
        e->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE, colours ? D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED : D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT);
        e->SetValue(D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT, colours ? TRUE : FALSE);
        e->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, matrix);
        return Out(e.Get());
    }
    ComPtr<ID2D1Image> Masked(ID2D1Image *from, ID2D1Image *by) {
        const ComPtr<ID2D1Effect> e = from && by ? Make(kAlphaMask) : nullptr;
        if (!e) return nullptr;
        e->SetInput(0, from);
        e->SetInput(1, by);
        return Out(e.Get());
    }
    // `a` of `from` and `b` of `and_`, added up.
    ComPtr<ID2D1Image> Sum(ID2D1Image *from, float a, ID2D1Image *and_, float b) {
        const ComPtr<ID2D1Effect> e = from && and_ ? Make(CLSID_D2D1ArithmeticComposite) : nullptr;
        if (!e) return nullptr;
        e->SetInput(0, from);
        e->SetInput(1, and_);
        e->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS, D2D1::Vector4F(0.0f, a, b, 0.0f));
        return Out(e.Get());
    }
    // `image` turned white by `amount` as a bright light looks: the brighter a colour the more, black not
    // at all. With `dense`, where it is dense: ever less as it thins, by its third power, so that round the
    // white its colour is left. Null when Direct2D refuses.
    ComPtr<ID2D1Image> Whitened(ID2D1Image *image, float amount, bool dense) {
        // What each colour lacks of white, as much of it as twice the colours' mean.
        const float h = amount, m = 2.0f / 3.0f;
        ComPtr<ID2D1Image> lacking = Through(image, D2D1::Matrix5x4F(-h, 0, 0, 0, 0, -h, 0, 0, 0, 0, -h, 0, h, h, h, 0, 0, 0, 0, 0));
        lacking = Masked(lacking.Get(), Through(image, D2D1::Matrix5x4F(0, 0, 0, m, 0, 0, 0, m, 0, 0, 0, m, 0, 0, 0, 0, 0, 0, 0, 0), true).Get());
        for (int i = 0; dense && i < 3; ++i) lacking = Masked(lacking.Get(), image);
        return Sum(image, 1.0f, lacking.Get(), 1.0f);
    }
};

// The light `input`, `faded` already, gives as `glow` says, its em `em` pixels; null when it gives none.
static ComPtr<ID2D1Image> Light(ID2D1Image *input, const skin::Glow &glow, float em, float faded, GlowChain *chain) {
    constexpr int kLayers = 4;
    if (!input || glow.strength <= 0.0f || faded <= 0.0f) return nullptr;
    faded = std::clamp(faded, 1.0f / 255.0f, 1.0f);
    ComPtr<ID2D1Image> image = input;
    auto make = [&](REFCLSID id) { return chain->Make(id); };
    auto out = [](ID2D1Effect *e) { return GlowChain::Out(e); };
    // One pass grows by at most 49 pixels on each side, and Direct2D takes seconds to minutes over a chain
    // of ten of them, hundreds of milliseconds over blurs as wide as a large component's light, and blurs
    // by no more than 250 pixels. So what reaches further is worked out on a picture `shrunk` times the
    // size, where nothing reaches more than 49. The first pass is made before that: after it nothing in
    // the picture is narrower than 99 pixels, and a thin line grows as dense as it does at full size.
    constexpr float kPass = 49.0f;
    const float grow = glow.spread * em, rest = std::max(0.0f, grow - kPass), widest = std::max(1.0f, glow.radius * em) / 3.0f;
    const float shrunk = std::min(1.0f, kPass / std::max(rest, widest));
    auto grown = [&](float by) {
        const ComPtr<ID2D1Effect> e = make(CLSID_D2D1Morphology);
        if (!e) return false;
        const UINT32 window = (UINT32)std::round(2.0f * by) + 1;
        e->SetInput(0, image.Get());
        e->SetValue(D2D1_MORPHOLOGY_PROP_MODE, D2D1_MORPHOLOGY_MODE_DILATE);
        e->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH, window);
        e->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT, window);
        image = out(e.Get());
        return true;
    };
    auto scaled = [&](const ComPtr<ID2D1Image> &from, float by) -> ComPtr<ID2D1Image> {
        const ComPtr<ID2D1Effect> e = from ? make(CLSID_D2D1Scale) : nullptr;
        if (!e) return nullptr;
        e->SetInput(0, from.Get());
        e->SetValue(D2D1_SCALE_PROP_SCALE, D2D1::Vector2F(by, by));
        e->SetValue(D2D1_SCALE_PROP_INTERPOLATION_MODE, by < 1.0f ? D2D1_SCALE_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC : D2D1_SCALE_INTERPOLATION_MODE_CUBIC);
        return out(e.Get());
    };
    if (grow >= 0.5f && !grown(std::min(grow, kPass))) return nullptr;
    if (shrunk < 1.0f) {
        image = scaled(image, shrunk);
        // Drawn once, small: each of the blurs below reads it, and would shrink the whole of the input again.
        // A ring spectrum filling a 4K display took 14 ms a frame on a fast graphics card, 5 ms drawn once.
        if (const ComPtr<ID2D1Image> drawn = chain->Drawn(image.Get())) image = drawn;
    }
    if (!image || (rest * shrunk >= 0.5f && !grown(rest * shrunk))) return nullptr;
    if (!glow.own) {
        const ComPtr<ID2D1Effect> e = make(CLSID_D2D1ColorMatrix);
        if (!e) return nullptr;
        const uint32_t c = glow.color;
        e->SetInput(0, image.Get());
        e->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX,
                    D2D1::Matrix5x4F(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ((c >> 24) & 0xFF) / 255.0f,  //
                                     ((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, (c & 0xFF) / 255.0f, 0));
        image = out(e.Get());
    }
    // The narrowest layer first. Each weighs `ratio` times the one before: below 1 the light stays by
    // what glows, above it spreads out evenly to the radius.
    const float ratio = std::pow(4.0f, 2.0f * glow.softness - 1.0f);
    float weights[kLayers], whole = 0.0f;
    for (int k = 0; k < kLayers; ++k) whole += weights[k] = std::pow(ratio, (float)k);
    whole *= faded;  // as if it were not faded: that comes last
    const float narrowest = shrunk < 1.0f ? 1.0f : 0.3f;  // soft enough to show no pixels once it is enlarged
    ComPtr<ID2D1Image> light;
    for (int k = 0; k < kLayers; ++k) {
        const ComPtr<ID2D1Effect> blur = make(CLSID_D2D1GaussianBlur);
        if (!blur) return nullptr;
        blur->SetInput(0, image.Get());
        blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_SOFT);
        blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, std::max(narrowest, widest * shrunk * std::pow(2.0f, (float)(k + 1 - kLayers))));
        if (!k) {
            light = out(blur.Get());
            continue;
        }
        light = chain->Sum(light.Get(), k == 1 ? weights[0] / whole : 1.0f, out(blur.Get()).Get(), weights[k] / whole);
        if (!light) return nullptr;
    }
    // The light thickens as 1 - e^(-gain a): towards solid but never all at once, so that a strong glow
    // has no edge where it fills up. Its colours keep to its alpha, so it is the gain, times a share of
    // it that falls from 1 as the alpha grows: the share from a table of the alpha, laid on as a mask.
    const float gain = kGlowGain * glow.strength;
    std::vector<float> share(1024);
    for (size_t i = 0; i < share.size(); ++i) {
        const float x = gain * (float)i / (float)(share.size() - 1);
        share[i] = x < 1e-4f ? 1.0f : (1.0f - std::exp(-x)) / x;
    }
    const ComPtr<ID2D1Image> alpha = chain->Through(light.Get(), D2D1::Matrix5x4F(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0));
    const ComPtr<ID2D1Effect> table = make(CLSID_D2D1TableTransfer);
    if (!alpha || !table) return nullptr;
    table->SetInput(0, alpha.Get());
    table->SetValue(D2D1_TABLETRANSFER_PROP_RED_DISABLE, TRUE);
    table->SetValue(D2D1_TABLETRANSFER_PROP_GREEN_DISABLE, TRUE);
    table->SetValue(D2D1_TABLETRANSFER_PROP_BLUE_DISABLE, TRUE);
    table->SetValue(D2D1_TABLETRANSFER_PROP_ALPHA_TABLE, (const BYTE *)share.data(), (UINT32)(share.size() * sizeof(float)));
    light = chain->Masked(light.Get(), out(table.Get()).Get());
    auto times = [&](float g) { return chain->Through(light.Get(), D2D1::Matrix5x4F(g, 0, 0, 0, 0, g, 0, 0, 0, 0, g, 0, 0, 0, 0, g, 0, 0, 0, 0)); };
    if (glow.whiten <= 0.0f) {
        light = times(gain * faded);
    } else {
        light = times(gain);
        light = chain->Whitened(light.Get(), glow.whiten, true);
        if (faded < 1.0f) light = times(faded);
    }
    return shrunk < 1.0f ? scaled(light, 1.0f / shrunk) : light;
}

void parts::DrawGlows(ID2D1DeviceContext *dc, ID2D1Image *input, const std::vector<skin::Glow> &glows, float em, float faded,
                      D2D1_POINT_2F at) {
    if (!input || glows.empty()) return;
    // From a command list of its own that draws it. Given a bitmap that a shadow has just been made from,
    // in eight bits, Direct2D works small glows out in eight bits with it, whatever the effects ask for.
    ComPtr<ID2D1Image> target;
    ComPtr<ID2D1CommandList> own;
    dc->GetTarget(&target);
    if (target && SUCCEEDED(dc->CreateCommandList(&own))) {
        D2D1_MATRIX_3X2_F before;
        dc->GetTransform(&before);
        dc->SetTarget(own.Get());
        dc->SetTransform(D2D1::IdentityMatrix());
        dc->DrawImage(input);
        dc->SetTarget(target.Get());
        dc->SetTransform(before);
        if (SUCCEEDED(own->Close())) input = own.Get();
    }
    GlowChain chain{dc, {}};
    for (const skin::Glow &glow : glows)
        if (const ComPtr<ID2D1Image> light = Light(input, glow, em, faded, &chain)) dc->DrawImage(light.Get(), at);
}

bool parts::ShowsPicture(const skin::Box &box) {
    if (box.behind) return false;
    if (box.tag == L"img") return true;
    for (const css::Image &image : box.style.backgroundImage)
        if (image.kind == css::Image::Kind::Url) return true;
    return std::any_of(box.children.begin(), box.children.end(), ShowsPicture);
}

void parts::DrawGlowing(ID2D1DeviceContext *dc, ID2D1Image *input, const std::vector<skin::Glow> &glows, bool pictures, D2D1_POINT_2F at) {
    float whiten = 0.0f;
    for (const skin::Glow &glow : glows)
        if (glow.strength > 0.0f && !pictures) whiten = std::max(whiten, glow.whiten);
    GlowChain chain{dc, {}};
    const ComPtr<ID2D1Image> white = whiten > 0.0f ? chain.Whitened(input, whiten, false) : nullptr;
    dc->DrawImage(white ? white.Get() : input, at);
}

void parts::Glowing(ID2D1DeviceContext *dc, const std::vector<skin::Glow> &glows, float em, float faded, bool pictures,
                    const std::function<void()> &draw) {
    ComPtr<ID2D1Image> target;
    ComPtr<ID2D1CommandList> list;
    dc->GetTarget(&target);
    if (glows.empty() || !target || FAILED(dc->CreateCommandList(&list))) return draw();
    D2D1_MATRIX_3X2_F before;
    dc->GetTransform(&before);
    dc->SetTarget(list.Get());
    draw();
    dc->SetTarget(target.Get());
    if (FAILED(list->Close())) return dc->SetTransform(before);
    dc->SetTransform(D2D1::IdentityMatrix());
    DrawGlows(dc, list.Get(), glows, em, faded);
    DrawGlowing(dc, list.Get(), glows, pictures);
    dc->SetTransform(before);
}

// The painter of one box panel: everything a box draws, in CSS's order, into the panel's bitmap.
class BoxPaint {
public:
    BoxPaint(ID2D1DeviceContext *dc, ID2D1Factory *factory, Layout &layout, const D2D1_MATRIX_3X2_F &base,
             std::function<ID2D1Bitmap1 *(const std::wstring &, float)> image, std::function<D2D1_SIZE_F(const std::wstring &)> natural,
             std::function<size_t(const std::wstring &)> frames)
        : dc_(dc), factory_(factory), layout_(layout), u_(layout.units()), base_(base), image_(std::move(image)),
          natural_(std::move(natural)), frames_(std::move(frames)) {
        painter_ = new Painter(dc, factory);
        factory->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                               D2D1_LINE_JOIN_ROUND),
                                   nullptr, 0, &painter_->round_);
    }
    ~BoxPaint() { painter_->Release(); }

    // What painting found that the panel needs besides its bitmap, in the bitmap's pixels.
    struct Found {
        struct Press {
            int button;
            D2D1_RECT_F rect;
        };
        std::vector<Press> presses;
        struct Slide {
            int button;
            D2D1_POINT_2F from, to;
            D2D1_POINT_2F corners[4];
        };
        std::vector<Slide> slides;
        struct Spectrum {
            D2D1_RECT_F box;  // under `world`
            skin::Text text;
            const skin::Box *source;
            D2D1_MATRIX_3X2_F world;
        };
        std::vector<Spectrum> spectra;
        struct Movie {
            D2D1_RECT_F box;  // under `world`
            skin::Text text;
            D2D1_MATRIX_3X2_F world;
        };
        std::vector<Movie> movies;
        struct Ticker {
            D2D1_RECT_F box;
            ComPtr<IDWriteTextLayout> layout;
            float width, speed;
            std::function<void(float)> paint;  // SkinView::Built::Ticker::paint
            ComPtr<ID2D1Geometry> clip;         // SkinView::Built::Ticker::clip
        };
        std::vector<Ticker> tickers;
        struct Glass {
            D2D1_ROUNDED_RECT area;  // under `world`
            std::vector<css::Filter> filters;
            skin::Lens lens;
            D2D1_MATRIX_3X2_F world;
        };
        std::vector<Glass> glasses;
    } found;

    // An element painted apart from the panel (SkinView::Built::Apart): into a command list of its
    // own, `image`, while what is painted after it goes into `above`, a bitmap of the panel's size
    // that `fresh` makes, until the next. `clean` is false when it could not be, or when it held
    // something that cannot move with it (a spectrum, scrolling words, an animated image, glass) or
    // something painted from then on blends with what is under it.
    struct Cut {
        const skin::Box *box = nullptr;
        ComPtr<ID2D1CommandList> image;
        ComPtr<ID2D1Bitmap1> above;
        bool used = false;  // anything painted into `above`
        D2D1_MATRIX_3X2_F parent{};
        D2D1_RECT_F rect{};
        bool clean = true;
        bool unsnapped = false;  // its words where they lie, not on whole pixels (Fills::unsnapped)
    };
    std::vector<Cut> cuts;
    std::vector<size_t> cutOrder;  // the cuts, in the order they were painted
    std::function<ComPtr<ID2D1Bitmap1>()> fresh;
    int blendsCut = -1;  // blends_ when the first cut was painted

    void Paint(const Item &item, const D2D1_MATRIX_3X2_F &parent, float opacity) {
        const skin::Box *b = item.box;
        if (!b) {  // an anonymous block: its words
            if (painted_) *painted_ = true;
            dc_->SetTransform(parent * base_);
            Words(item, opacity);
            for (const auto &a : item.atoms)
                if (!a->dropped) Paint(*a, parent, opacity);
            for (const auto &f : item.floating) Paint(*f.item, parent, opacity);
            return;
        }
        const css::Style &s = b->style;
        // A background cut to letters fills those of the elements in the flow alone, as CSS says.
        if (s.position == css::Position::Absolute && !fills_.blocks.empty()) {
            std::vector<Fill> outer = std::exchange(fills_.blocks, {});
            Paint(item, parent, opacity);
            fills_.blocks = std::move(outer);
            return;
        }
        if (!top_) top_ = b;
        if (pass_ != 1)
            for (size_t i = 0; i < cuts.size(); ++i)
                if (cuts[i].box == b && !cuts[i].image) return Apart(i, item, parent, opacity);
        if (painted_) *painted_ = true;
        Body(item, parent, opacity);
    }

    // Where an item is painted among its siblings: 0 positioned below the content (negative
    // z-index); 1 in the flow; 2 positioned at 0 or auto; 3 positioned above.
    static int Tier(const Item &c) {
        const skin::Box *b = c.box;
        if (!b || !c.positioned) return 1;
        return b->style.zAuto || b->style.zIndex == 0 ? 2 : b->style.zIndex < 0 ? 0 : 3;
    }

    // Which part of the panel Paint paints: 0 all of it; 1 the top box's own background and what it
    // holds below its content; 2 the rest.
    void Pass(int pass) { pass_ = pass; }

    // Whether every cut was painted apart as it should be, and nothing from the first on blended
    // with what was painted under it, which would now be in another layer.
    bool CutsClean() const {
        for (const Cut &c : cuts)
            if (!c.image || !c.clean) return false;
        return blendsCut < 0 || blends_ == blendsCut;
    }

    // The items an item paints over its own background, in CSS's order: negative z-index first, then what is in the flow,
    // then what is positioned, by z-index.
    static std::vector<const Item *> Order(const Item &item) {
        std::vector<std::pair<int, const Item *>> sorted;
        for (const auto &c : item.children) {
            if (c->box && c->box->behind) continue;
            const int tier = Tier(*c);
            sorted.push_back({tier * 1000000 + (tier == 0 || tier == 3 ? c->box->style.zIndex : 0), c.get()});
        }
        std::stable_sort(sorted.begin(), sorted.end(), [](const auto &x, const auto &y) { return x.first < y.first; });
        std::vector<const Item *> out;
        for (const auto &[k, c] : sorted) out.push_back(c);
        return out;
    }

private:
    // Paints the element of cuts[index] apart, then goes on into its `above`. Nothing is open around
    // it (SkinView::BuildBoxes made sure), so the target can change under it.
    void Apart(size_t index, const Item &item, const D2D1_MATRIX_3X2_F &parent, float opacity) {
        Cut &c = cuts[index];
        if (blendsCut < 0) blendsCut = blends_;
        c.above = fresh ? fresh() : nullptr;
        if (!c.above || FAILED(dc_->CreateCommandList(&c.image))) {
            c.clean = false;
            c.above.Reset();
            c.image.Reset();
            if (painted_) *painted_ = true;
            return Body(item, parent, opacity);
        }
        const size_t found0 = found.spectra.size() + found.movies.size() + found.tickers.size() + found.glasses.size();
        dc_->SetTarget(c.image.Get());
        fills_.unsnapped = c.unsnapped;
        Body(item, parent, opacity);
        fills_.unsnapped = false;
        dc_->SetTarget(c.above.Get());
        dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
        const size_t found1 = found.spectra.size() + found.movies.size() + found.tickers.size() + found.glasses.size();
        c.clean = SUCCEEDED(c.image->Close()) && found1 == found0;
        c.parent = parent * base_;
        c.rect = item.rect;
        cutOrder.push_back(index);
        painted_ = &c.used;
    }

    // The element and what it holds, through its transform, opacity, filters and blend.
    void Body(const Item &item, const D2D1_MATRIX_3X2_F &parent, float opacity) {
        const skin::Box *b = item.box;
        const css::Style &s = b->style;
        const D2D1_MATRIX_3X2_F world = Transform(item, s) * parent;
        const float alpha = opacity * s.opacity;
        const bool group = s.opacity < 1.0f && !Leaf(item);
        auto own = [&] {
            if (!s.filter.empty()) Filtered(s, [&] { Own(item, world, group ? 1.0f : alpha, group); });
            else Own(item, world, group ? opacity : alpha, group);
        };
        auto lit = [&] {
            if (b->glows.empty() || b->tag == L"spectrum") own();  // a spectrum glows as it moves (SkinView::Draw)
            else parts::Glowing(dc_, b->glows, u_.em, alpha, parts::ShowsPicture(*b), own);
        };
        // The top-level box's blend is the panel's, over the wallpaper (SkinView::Composite).
        if (s.blend != css::BlendMode::Normal && b != top_ && open_ == 0 && blends_ < kMaxBlends) {
            ++blends_;
            Blended(s.blend, lit);
            return;
        }
        lit();
    }

public:
    // A box without children of its own to fade together: its opacity can go on its colours.
    static bool Leaf(const Item &item) { return item.children.empty() && !item.paragraph && IsReplaced(*item.box); }

private:
    // The box's transform about its origin, from its place in the root's pixels.
    D2D1_MATRIX_3X2_F Transform(const Item &item, const css::Style &s) { return BoxTransform(item.rect, s, u_); }

    // Draws what `draw` draws through the box's filters.
    void Filtered(const css::Style &s, const std::function<void()> &draw) {
        ComPtr<ID2D1Image> target;
        ComPtr<ID2D1CommandList> list;
        dc_->GetTarget(&target);
        if (!target || FAILED(dc_->CreateCommandList(&list))) return draw();
        D2D1_MATRIX_3X2_F before;
        dc_->GetTransform(&before);
        dc_->SetTarget(list.Get());
        draw();
        dc_->SetTarget(target.Get());
        dc_->SetTransform(before);
        if (FAILED(list->Close())) return;
        std::vector<ComPtr<ID2D1Effect>> chain;
        const ComPtr<ID2D1Image> image =
            parts::Filters(dc_, list.Get(), s.filter, [&](const Length &l) { return u_.Px(l); }, s.color, &chain);
        dc_->SetTransform(D2D1::IdentityMatrix());
        dc_->DrawImage(image.Get());
        dc_->SetTransform(before);
    }

    // The box itself and what it holds.
    void Own(const Item &item, const D2D1_MATRIX_3X2_F &world, float opacity, bool group) {
        const skin::Box &b = *item.box;
        const css::Style &s = b.style;
        dc_->SetTransform(world * base_);
        if (group) dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), s.opacity), nullptr);
        open_ += group;
        const float faded = faded_;
        if (group) faded_ *= s.opacity;
        const D2D1_RECT_F &r = item.rect;
        const float w = r.right - r.left, h = r.bottom - r.top;
        float radii[4][2];
        Radii(s, u_, w, h, radii);
        const bool visible = s.visibility == css::Visibility::Visible;
        // Split in two (Pass), the top box's own background and what it holds below its content
        // (negative z-index) are one layer, the rest the other.
        const bool top = &b == top_;
        const bool own = !top || pass_ != 2;
        // A ready-made backdrop is behind all of it (skin::Box::behind).
        if (own) {
            for (const auto &c : item.children)
                if (c->box && c->box->behind) Paint(*c, world, group ? 1.0f : opacity);
            dc_->SetTransform(world * base_);
        }
        if (visible && own) {
            Shadows(item, radii, opacity, false);
            Background(item, radii, opacity);
            Shadows(item, radii, opacity, true);
        }
        const std::vector<const Item *> order = Order(item);
        // A picture that fills it to its border goes under the border's inside edge: that edge is seldom on
        // a whole pixel, and what is under both would show through where each covers a part of one.
        const bool under = visible && own && !(top && pass_ != 0) && !order.empty() && GoesUnder(item, *order[0], radii);
        if (under) Under(item, *order[0], world, radii, group ? 1.0f : opacity);
        if (visible && own) Border(item, radii, opacity);
        // What of its background is cut to letters fills those of all it holds, from here to the end
        // of it: made in every pass, as the top box's words are painted apart from its own background.
        const size_t outer = fills_.blocks.size();
        if (visible && Lettered(s))
            if (Fill f = LetterFill(item, radii, opacity); f.image) fills_.blocks.push_back(std::move(f));
        const size_t inks = fills_.letters.size();
        if (b.letters) fills_.letters.push_back({GradientBrush(*b.letters, r, 1.0f), world * base_});
        if (own && (!s.backdropFilter.empty() || b.lens)) Glass(item, world, radii);
        // A <button>, or an element with pointer events of its own (skin::Box::pointer): pressed and
        // hovered where it is drawn.
        if (b.button >= 0 && s.pointerEvents && (b.tag == L"button" || b.pointer)) Press(b.button, Bounds(world, r));
        // What it holds, cut to its padding box where it clips.
        const bool clip = s.overflowX != css::Overflow::Visible || s.overflowY != css::Overflow::Visible;
        if (clip) {
            float inner[4][2];
            Inset(radii, item.border, inner);
            D2D1_RECT_F padding = D2D1::RectF(r.left + item.border[3], r.top + item.border[0], r.right - item.border[1], r.bottom - item.border[2]);
            // overflow: clip paints as far past the padding box as overflow-clip-margin says.
            const float reach = s.overflowX == css::Overflow::Clip || s.overflowY == css::Overflow::Clip ? u_.Px(s.clipMargin) : 0.0f;
            if (reach > 0.0f) {
                padding = D2D1::RectF(padding.left - reach, padding.top - reach, padding.right + reach, padding.bottom + reach);
                for (auto &corner : inner) corner[0] = corner[0] > 0 ? corner[0] + reach : 0.0f, corner[1] = corner[1] > 0 ? corner[1] + reach : 0.0f;
            }
            const ComPtr<ID2D1Geometry> shape = Rounded(factory_, padding, inner);
            dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), shape.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 1.0f), nullptr);
            ++open_;
        }
        if (visible && (!top || pass_ != 1)) Replaced(item, world, radii, opacity);
        for (const Item *c : order) {
            if (under && c == order[0]) continue;
            if (top && pass_ != 0 && (Tier(*c) == 0) != (pass_ == 1)) continue;
            Paint(*c, world, group ? 1.0f : opacity);
        }
        dc_->SetTransform(world * base_);
        fills_.blocks.resize(outer);
        fills_.letters.resize(inks);
        if (clip) dc_->PopLayer(), --open_;
        if (group) dc_->PopLayer(), --open_;
        faded_ = faded;
    }

    // Whether `picture`, the first of what `item` holds to be painted, is a still picture that fills it to a
    // solid border, with nothing of its own (a filter, a turn, a part of it drawn apart) that the border
    // would cut otherwise. A round border cuts only where the box clips what it holds.
    bool GoesUnder(const Item &item, const Item &picture, const float radii[4][2]) const {
        if (!picture.box || picture.box->tag != L"img" || !picture.box->item) return false;
        if (std::none_of(std::begin(picture.reaches), std::end(picture.reaches), [](bool r) { return r; })) return false;
        const css::Style &s = item.box->style, &p = picture.box->style;
        if (Clips(s) && u_.Px(s.clipMargin) > 0.0f) return false;
        for (int i = 0; i < 4; ++i) {
            if (picture.reaches[i] && s.borderStyle[i] != css::BorderStyle::Solid) return false;
            if (!Clips(s) && (radii[i][0] > 0.0f || radii[i][1] > 0.0f)) return false;
        }
        if (!p.filter.empty() || !p.transform.empty() || p.translate || p.rotate || p.scale || p.blend != css::BlendMode::Normal) return false;
        if (std::any_of(cuts.begin(), cuts.end(), [&](const Cut &c) { return c.box == picture.box; })) return false;
        return frames_(picture.box->item->value) <= 1;
    }
    static bool Clips(const css::Style &s) { return s.overflowX != css::Overflow::Visible || s.overflowY != css::Overflow::Visible; }

    // How far past the inside of its holder's border on `side` a picture goes under it: to where the border
    // covers its pixels whole, when it is that wide. Under a border that can be seen through, not at all:
    // what it holds would show there.
    static float Tuck(const Item &holder, const Item &picture, int side) {
        const css::Style &s = holder.box->style;
        const float alpha = s.borderCurrentColor[side] ? s.color.a : s.borderColor[side].a;
        return picture.reaches[side] && alpha > 0.995f ? std::min(1.0f, holder.border[side]) : 0.0f;
    }

    // Paints that picture, its edges under the border (Tuck), cut to the inside of the border grown as much.
    void Under(const Item &item, const Item &picture, const D2D1_MATRIX_3X2_F &world, const float radii[4][2], float opacity) {
        const bool clip = Clips(item.box->style);
        if (clip) {
            float edges[4], inner[4][2];
            for (int i = 0; i < 4; ++i) edges[i] = item.border[i] - Tuck(item, picture, i);
            Inset(radii, edges, inner);
            const D2D1_RECT_F &r = item.rect;
            const ComPtr<ID2D1Geometry> shape = Rounded(factory_, D2D1::RectF(r.left + edges[3], r.top + edges[0], r.right - edges[1], r.bottom - edges[2]), inner);
            dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), shape.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 1.0f), nullptr);
            ++open_;
        }
        tucked_ = &picture;
        tuckedUnder_ = &item;
        Paint(picture, world, opacity);
        tucked_ = tuckedUnder_ = nullptr;
        dc_->SetTransform(world * base_);
        if (clip) dc_->PopLayer(), --open_;
    }

    // The part of a box's background cut to its letters (background-clip: text), painted as it lies
    // in the box but cut to its border box instead, into an image in the panel bitmap's pixels that
    // its letters are filled with (Painter::Letters). The box is in the current transform's space.
    Fill LetterFill(const Item &item, const float radii[4][2], float opacity) {
        Fill f;
        ComPtr<ID2D1Image> target;
        ComPtr<ID2D1CommandList> list;
        dc_->GetTarget(&target);
        if (!target || FAILED(dc_->CreateCommandList(&list))) return f;
        dc_->SetTarget(list.Get());
        Background(item, radii, opacity, true);
        dc_->SetTarget(target.Get());
        if (FAILED(list->Close())) return f;
        D2D1_MATRIX_3X2_F all;
        dc_->GetTransform(&all);
        const D2D1_RECT_F &r = item.rect;
        const D2D1_POINT_2F p[4] = {Through(all, D2D1::Point2F(r.left, r.top)), Through(all, D2D1::Point2F(r.right, r.top)),
                                    Through(all, D2D1::Point2F(r.right, r.bottom)), Through(all, D2D1::Point2F(r.left, r.bottom))};
        D2D1_RECT_F at = D2D1::RectF(p[0].x, p[0].y, p[0].x, p[0].y);
        for (const auto &q : p) at = D2D1::RectF(std::min(at.left, q.x), std::min(at.top, q.y), std::max(at.right, q.x), std::max(at.bottom, q.y));
        // A pixel more all round, empty, so that nothing beyond the box takes its edge's colour.
        f.area = D2D1::RectF(std::floor(at.left) - 1.0f, std::floor(at.top) - 1.0f, std::ceil(at.right) + 1.0f, std::ceil(at.bottom) + 1.0f);
        f.image = list;
        return f;
    }

    // Draws what `draw` draws laid over what the panel has painted under it by `mode`
    // (mix-blend-mode): drawn on its own, then blended with a copy of what is under it and put
    // back in its place. Only where nothing is open around it (a group or a clip, whose content is
    // not in the bitmap yet); elsewhere it is drawn as it is.
    void Blended(css::BlendMode mode, const std::function<void()> &draw) {
        ComPtr<ID2D1Image> target;
        dc_->GetTarget(&target);
        ComPtr<ID2D1Bitmap1> bitmap;
        ComPtr<ID2D1CommandList> list;
        if (!target || FAILED(target.As(&bitmap)) || FAILED(dc_->CreateCommandList(&list))) return draw();
        D2D1_MATRIX_3X2_F before;
        dc_->GetTransform(&before);
        dc_->SetTarget(list.Get());
        draw();
        dc_->SetTarget(target.Get());
        dc_->SetTransform(D2D1::IdentityMatrix());
        if (FAILED(list->Close())) return dc_->SetTransform(before);
        D2D1_RECT_F bounds{};
        dc_->GetImageLocalBounds(list.Get(), &bounds);
        const D2D1_SIZE_U size = bitmap->GetPixelSize();
        const D2D1_RECT_U area = D2D1::RectU((UINT32)std::clamp(std::floor(bounds.left), 0.0f, (float)size.width),
                                             (UINT32)std::clamp(std::floor(bounds.top), 0.0f, (float)size.height),
                                             (UINT32)std::clamp(std::ceil(bounds.right), 0.0f, (float)size.width),
                                             (UINT32)std::clamp(std::ceil(bounds.bottom), 0.0f, (float)size.height));
        ComPtr<ID2D1Bitmap1> under;
        ComPtr<ID2D1Effect> place, blend;
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, bitmap->GetPixelFormat());
        const D2D1_POINT_2U origin = D2D1::Point2U(0, 0);
        if (area.right <= area.left || area.bottom <= area.top || FAILED(dc_->Flush()) ||
            FAILED(dc_->CreateBitmap(D2D1::SizeU(area.right - area.left, area.bottom - area.top), nullptr, 0, &props, &under)) ||
            FAILED(under->CopyFromBitmap(&origin, bitmap.Get(), &area)) || FAILED(dc_->CreateEffect(CLSID_D2D12DAffineTransform, &place)) ||
            FAILED(dc_->CreateEffect(CLSID_D2D1Blend, &blend))) {
            dc_->DrawImage(list.Get());
            dc_->SetTransform(before);
            return;
        }
        place->SetInput(0, under.Get());
        place->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, D2D1::Matrix3x2F::Translation((float)area.left, (float)area.top));
        blend->SetInputEffect(0, place.Get());  // what is under it
        blend->SetInput(1, list.Get());         // the box
        blend->SetValue(D2D1_BLEND_PROP_MODE, parts::BlendMode(mode));
        const D2D1_RECT_F region = D2D1::RectF((float)area.left, (float)area.top, (float)area.right, (float)area.bottom);
        dc_->DrawImage(blend.Get(), D2D1::Point2F(region.left, region.top), region, D2D1_INTERPOLATION_MODE_LINEAR,
                       D2D1_COMPOSITE_MODE_SOURCE_COPY);
        dc_->SetTransform(before);
    }

    D2D1_RECT_F Bounds(const D2D1_MATRIX_3X2_F &m, const D2D1_RECT_F &r) const {
        const D2D1_MATRIX_3X2_F all = m * base_;
        const D2D1_POINT_2F p[4] = {Through(all, D2D1::Point2F(r.left, r.top)), Through(all, D2D1::Point2F(r.right, r.top)),
                                    Through(all, D2D1::Point2F(r.right, r.bottom)), Through(all, D2D1::Point2F(r.left, r.bottom))};
        D2D1_RECT_F out = D2D1::RectF(p[0].x, p[0].y, p[0].x, p[0].y);
        for (const auto &q : p) out = D2D1::RectF(std::min(out.left, q.x), std::min(out.top, q.y), std::max(out.right, q.x), std::max(out.bottom, q.y));
        return out;
    }

    void Press(int button, const D2D1_RECT_F &rect) {
        for (auto &p : found.presses)
            if (p.button == button) {
                p.rect = D2D1::RectF(std::min(p.rect.left, rect.left), std::min(p.rect.top, rect.top), std::max(p.rect.right, rect.right),
                                     std::max(p.rect.bottom, rect.bottom));
                return;
            }
        found.presses.push_back({button, rect});
    }

    // Its box as laid out, with how it is turned and moved into the bitmap's pixels, so that glass
    // under a turned box is turned with it.
    void Glass(const Item &item, const D2D1_MATRIX_3X2_F &world, const float radii[4][2]) {
        found.glasses.push_back({D2D1::RoundedRect(item.rect, radii[0][0], radii[0][1]), item.box->style.backdropFilter, item.box->lens, world * base_});
    }

    ComPtr<ID2D1Brush> Solid(const D2D1_COLOR_F &c) {
        ComPtr<ID2D1SolidColorBrush> brush;
        if (c.a <= 0.0f || FAILED(dc_->CreateSolidColorBrush(c, &brush))) return nullptr;
        return brush;
    }

    void Shadows(const Item &item, const float radii[4][2], float opacity, bool inset) {
        const css::Style &s = item.box->style;
        if (s.boxShadow.empty()) return;
        const D2D1_RECT_F &r = item.rect;
        const ComPtr<ID2D1Geometry> border = Rounded(factory_, r, radii);
        for (auto it = s.boxShadow.rbegin(); it != s.boxShadow.rend(); ++it) {
            const css::Shadow &sh = *it;
            if (sh.inset != inset) continue;
            const float x = u_.Px(sh.x), y = u_.Px(sh.y), blur = u_.Px(sh.blur), spread = u_.Px(sh.spread);
            const ComPtr<ID2D1Brush> brush = Solid(ColorF(sh.currentColor ? s.color : sh.color, opacity));
            if (!brush || !border) continue;
            float grown[4][2];
            for (int i = 0; i < 4; ++i)
                for (int k = 0; k < 2; ++k) grown[i][k] = std::max(0.0f, radii[i][k] + (inset ? -spread : spread));
            const float g = inset ? -spread : spread;
            const D2D1_RECT_F shape = D2D1::RectF(r.left - g + x, r.top - g + y, r.right + g + x, r.bottom + g + y);
            const ComPtr<ID2D1Geometry> geometry = Rounded(factory_, shape, grown);
            if (!geometry) continue;
            // An outer shadow shows only outside the box, an inset one only inside it.
            ComPtr<ID2D1PathGeometry> mask;
            ComPtr<ID2D1GeometrySink> sink;
            ComPtr<ID2D1RectangleGeometry> everything;
            if (FAILED(factory_->CreateRectangleGeometry(D2D1::RectF(-kHuge, -kHuge, kHuge, kHuge), &everything)) ||
                FAILED(factory_->CreatePathGeometry(&mask)) || FAILED(mask->Open(&sink)))
                continue;
            if (inset) border->CombineWithGeometry(everything.Get(), D2D1_COMBINE_MODE_INTERSECT, nullptr, sink.Get());
            else everything->CombineWithGeometry(border.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.Get());
            sink->Close();
            dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), mask.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 1.0f), nullptr);
            auto draw = [&] {
                if (!inset) {
                    dc_->FillGeometry(geometry.Get(), brush.Get());
                    return;
                }
                // Inset: everything around the shape, inside the box.
                ComPtr<ID2D1PathGeometry> frame;
                ComPtr<ID2D1GeometrySink> fs;
                if (FAILED(factory_->CreatePathGeometry(&frame)) || FAILED(frame->Open(&fs))) return;
                everything->CombineWithGeometry(geometry.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, fs.Get());
                fs->Close();
                dc_->FillGeometry(frame.Get(), brush.Get());
            };
            if (blur > 0.0f) painter_->Blurred(blur / 2.0f, draw);
            else draw();
            dc_->PopLayer();
        }
    }

    // A gradient's stops placed along a line `length` pixels long: positions filled in where they
    // are not written, kept in order.
    std::vector<D2D1_GRADIENT_STOP> Stops(const css::Gradient &g, float length, float opacity) {
        struct S {
            float at;
            bool known;
            css::Color color;
            bool hint;
        };
        std::vector<S> stops;
        for (const css::ColorStop &c : g.stops) {
            S s{0, false, c.color, c.hint};
            if (c.degrees) s.at = *c.degrees / 360.0f, s.known = true;
            else if (c.at) s.at = length > 0 ? u_.Px(*c.at, length) / length : 0.0f, s.known = true;
            stops.push_back(s);
        }
        // Hints: their colour is halfway between the stops around them.
        for (size_t i = 0; i < stops.size(); ++i)
            if (stops[i].hint && i > 0 && i + 1 < stops.size()) {
                const css::Color a = stops[i - 1].color, b = stops[i + 1].color;
                stops[i].color = css::Color::Rgba((a.r + b.r) / 2, (a.g + b.g) / 2, (a.b + b.b) / 2, (a.a + b.a) / 2);
            }
        std::vector<S> colors;
        for (const S &s : stops) colors.push_back(s);
        if (colors.empty()) return {};
        if (!colors.front().known) colors.front().at = 0, colors.front().known = true;
        if (!colors.back().known) colors.back().at = 1, colors.back().known = true;
        for (size_t i = 1; i < colors.size(); ++i)
            if (colors[i].known) colors[i].at = std::max(colors[i].at, colors[i - 1].at);
        for (size_t i = 1; i < colors.size(); ++i) {
            if (colors[i].known) continue;
            size_t j = i;
            while (!colors[j].known) ++j;
            const float a = colors[i - 1].at, b = colors[j].at;
            for (size_t k = i; k < j; ++k) colors[k].at = a + (b - a) * (float)(k - i + 1) / (float)(j - i + 1), colors[k].known = true;
        }
        std::vector<D2D1_GRADIENT_STOP> out;
        for (const S &s : colors) out.push_back({s.at, ColorF(s.color, opacity)});
        return out;
    }

    // A gradient as a brush over `box`.
    ComPtr<ID2D1Brush> GradientBrush(const css::Gradient &g, const D2D1_RECT_F &box, float opacity) {
        const float w = box.right - box.left, h = box.bottom - box.top;
        const D2D1_POINT_2F c = D2D1::Point2F(box.left + w / 2, box.top + h / 2);
        ComPtr<ID2D1GradientStopCollection> collection;
        if (g.kind == css::Gradient::Kind::Linear) {
            float angle = g.angle;
            if (g.cornerX || g.cornerY) angle = std::atan2(g.cornerX * h, -g.cornerY * w) * 180.0f / 3.14159265f;
            const float a = angle * 3.14159265f / 180.0f, dx = std::sin(a), dy = -std::cos(a);
            const float length = std::fabs(w * dx) + std::fabs(h * dy);
            std::vector<D2D1_GRADIENT_STOP> stops = Stops(g, length, opacity);
            if (stops.empty()) return nullptr;
            float from = 0, to = 1;
            if (g.repeating) from = stops.front().position, to = stops.back().position;
            for (auto &s : stops) s.position = to > from ? (s.position - from) / (to - from) : 0.0f;
            // Where one colour ends at the very place the next begins, a slanting edge would show as steps:
            // the two are mixed across a pixel there. One along the pixels stays as sharp as they are.
            if (!g.repeating && std::fabs(dx) > 1e-3f && std::fabs(dy) > 1e-3f)
                for (size_t i = 1; i < stops.size(); ++i) {
                    const float at = stops[i].position;
                    if (stops[i - 1].position != at) continue;
                    const float half = 0.5f / std::max(1.0f, length);
                    stops[i - 1].position -= i > 1 ? std::min(half, (at - stops[i - 2].position) / 2.0f) : half;
                    stops[i].position += i + 1 < stops.size() ? std::min(half, (stops[i + 1].position - at) / 2.0f) : half;
                }
            if (FAILED(dc_->CreateGradientStopCollection(stops.data(), (UINT32)stops.size(), D2D1_GAMMA_2_2,
                                                         g.repeating ? D2D1_EXTEND_MODE_WRAP : D2D1_EXTEND_MODE_CLAMP, &collection)))
                return nullptr;
            const D2D1_POINT_2F start = D2D1::Point2F(c.x - dx * length / 2, c.y - dy * length / 2);
            ComPtr<ID2D1LinearGradientBrush> brush;
            if (FAILED(dc_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(start.x + dx * length * from, start.y + dy * length * from),
                                                        D2D1::Point2F(start.x + dx * length * to, start.y + dy * length * to)),
                    collection.Get(), &brush)))
                return nullptr;
            return brush;
        }
        if (g.kind == css::Gradient::Kind::Radial) {
            const float cx = box.left + u_.Px(g.atX, w), cy = box.top + u_.Px(g.atY, h);
            const float l = cx - box.left, r = box.right - cx, t = cy - box.top, bt = box.bottom - cy;
            float rx = 0, ry = 0;
            switch (g.extent) {
                case css::Gradient::Extent::ClosestSide: rx = std::min(l, r), ry = std::min(t, bt); break;
                case css::Gradient::Extent::FarthestSide: rx = std::max(l, r), ry = std::max(t, bt); break;
                case css::Gradient::Extent::ClosestCorner: rx = std::min(l, r) * 1.41421356f, ry = std::min(t, bt) * 1.41421356f; break;
                case css::Gradient::Extent::FarthestCorner: rx = std::max(l, r) * 1.41421356f, ry = std::max(t, bt) * 1.41421356f; break;
                case css::Gradient::Extent::Explicit: rx = u_.Px(g.radiusX, w), ry = u_.Px(g.radiusY, h); break;
            }
            if (g.circle) {
                const float side = g.extent == css::Gradient::Extent::ClosestSide ? std::min(rx, ry)
                                   : g.extent == css::Gradient::Extent::FarthestSide ? std::max(rx, ry)
                                   : g.extent == css::Gradient::Extent::Explicit ? rx
                                   : g.extent == css::Gradient::Extent::ClosestCorner ? std::hypot(std::min(l, r), std::min(t, bt))
                                                                                       : std::hypot(std::max(l, r), std::max(t, bt));
                rx = ry = side;
            }
            std::vector<D2D1_GRADIENT_STOP> stops = Stops(g, std::max(rx, 1.0f), opacity);
            if (stops.empty() || rx <= 0 || ry <= 0) return nullptr;
            float scale = 1;
            if (g.repeating) {
                scale = std::max(0.01f, stops.back().position);
                for (auto &s : stops) s.position /= scale;
            }
            if (FAILED(dc_->CreateGradientStopCollection(stops.data(), (UINT32)stops.size(), D2D1_GAMMA_2_2,
                                                         g.repeating ? D2D1_EXTEND_MODE_WRAP : D2D1_EXTEND_MODE_CLAMP, &collection)))
                return nullptr;
            ComPtr<ID2D1RadialGradientBrush> brush;
            if (FAILED(dc_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), rx * scale, ry * scale),
                                                      collection.Get(), &brush)))
                return nullptr;
            return brush;
        }
        return nullptr;  // conic gradients are painted as wedges (Conic)
    }

    // A conic gradient filling `shape`: wedges round its centre, each its colour along the turn.
    void Conic(const css::Gradient &g, const D2D1_RECT_F &box, ID2D1Geometry *shape, float opacity) {
        const float w = box.right - box.left, h = box.bottom - box.top;
        const float cx = box.left + u_.Px(g.atX, w), cy = box.top + u_.Px(g.atY, h);
        const float reach = std::hypot(std::max(cx - box.left, box.right - cx), std::max(cy - box.top, box.bottom - cy)) + 2.0f;
        const std::vector<D2D1_GRADIENT_STOP> stops = Stops(g, 1.0f, opacity);
        if (stops.empty()) return;
        auto at = [&](float t) -> D2D1_COLOR_F {
            if (g.repeating && stops.back().position > stops.front().position) {
                const float span = stops.back().position - stops.front().position;
                t = stops.front().position + std::fmod(std::fmod(t - stops.front().position, span) + span, span);
            }
            if (t <= stops.front().position) return stops.front().color;
            for (size_t i = 1; i < stops.size(); ++i)
                if (t <= stops[i].position) {
                    const float k = stops[i].position > stops[i - 1].position ? (t - stops[i - 1].position) / (stops[i].position - stops[i - 1].position) : 1.0f;
                    const D2D1_COLOR_F a = stops[i - 1].color, b = stops[i].color;
                    return D2D1::ColorF(a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, a.a + (b.a - a.a) * k);
                }
            return stops.back().color;
        };
        dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), shape, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 1.0f), nullptr);
        const D2D1_ANTIALIAS_MODE mode = dc_->GetAntialiasMode();
        dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        const int n = 256;
        for (int i = 0; i < n; ++i) {
            const float t0 = (float)i / n, t1 = (float)(i + 1) / n;
            const float a0 = (g.angle + t0 * 360.0f) * 3.14159265f / 180.0f, a1 = (g.angle + t1 * 360.0f) * 3.14159265f / 180.0f + 0.002f;
            ComPtr<ID2D1PathGeometry> wedge;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(factory_->CreatePathGeometry(&wedge)) || FAILED(wedge->Open(&sink))) return;
            sink->BeginFigure(D2D1::Point2F(cx, cy), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx + reach * std::sin(a0), cy - reach * std::cos(a0)));
            sink->AddLine(D2D1::Point2F(cx + reach * std::sin(a1), cy - reach * std::cos(a1)));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            const ComPtr<ID2D1Brush> brush = Solid(at((t0 + t1) / 2));
            if (brush) dc_->FillGeometry(wedge.Get(), brush.Get());
        }
        dc_->SetAntialiasMode(mode);
        dc_->PopLayer();
    }

    // Its background colour and layers, each cut to the box its background-clip names; `letters`:
    // those cut to its letters instead, alone and cut to its border box (LetterFill).
    void Background(const Item &item, const float radii[4][2], float opacity, bool letters = false) {
        const css::Style &s = item.box->style;
        const D2D1_RECT_F &r = item.rect;
        auto boxOf = [&](css::BoxEdge edge, float out[4][2]) {
            if (edge == css::BoxEdge::Border || edge == css::BoxEdge::Text) {
                std::copy(&radii[0][0], &radii[0][0] + 8, &out[0][0]);
                return r;
            }
            float edges[4];
            for (int i = 0; i < 4; ++i)
                edges[i] = item.box->fits ? item.inside[i] : item.border[i] + (edge == css::BoxEdge::Content ? item.padding[i] : 0.0f);
            Inset(radii, edges, out);
            return D2D1::RectF(r.left + edges[3], r.top + edges[0], r.right - edges[1], r.bottom - edges[2]);
        };
        const std::vector<css::BackgroundLayer> layers = s.Backgrounds();
        // The colour under every layer, cut to the bottom layer's clip box.
        const css::BoxEdge colorClip = ColorClip(s, layers);
        if (s.backgroundColor.a > 0 && (colorClip == css::BoxEdge::Text) == letters) {
            float rr[4][2];
            const D2D1_RECT_F box = boxOf(colorClip, rr);
            const ComPtr<ID2D1Geometry> shape = Rounded(factory_, box, rr);
            const ComPtr<ID2D1Brush> brush = Solid(ColorF(s.backgroundColor, opacity));
            if (shape && brush) dc_->FillGeometry(shape.Get(), brush.Get());
        }
        for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
            const css::BackgroundLayer &l = *it;
            if (l.image.kind == css::Image::Kind::None || (l.clip == css::BoxEdge::Text) != letters) continue;
            float rr[4][2], ro[4][2];
            const D2D1_RECT_F clip = boxOf(l.clip, rr);
            const D2D1_RECT_F origin = boxOf(l.origin, ro);
            const ComPtr<ID2D1Geometry> shape = Rounded(factory_, clip, rr);
            if (!shape) continue;
            if (l.image.kind == css::Image::Kind::Gradient) {
                // A gradient's box is the origin box unless sized.
                D2D1_RECT_F area = origin;
                if (l.size.kind == css::BackgroundSize::Kind::Explicit) {
                    const float ow = origin.right - origin.left, oh = origin.bottom - origin.top;
                    const float gw = l.size.width.kind == Length::Kind::Value ? u_.Px(l.size.width, ow) : ow;
                    const float gh = l.size.height.kind == Length::Kind::Value ? u_.Px(l.size.height, oh) : oh;
                    const float gx = origin.left + u_.Px(l.x, ow - gw), gy = origin.top + u_.Px(l.y, oh - gh);
                    area = D2D1::RectF(gx, gy, gx + gw, gy + gh);
                }
                if (l.image.gradient.kind == css::Gradient::Kind::Conic) {
                    Conic(l.image.gradient, area, shape.Get(), opacity);
                    continue;
                }
                const ComPtr<ID2D1Brush> brush = GradientBrush(l.image.gradient, area, opacity);
                if (brush) dc_->FillGeometry(shape.Get(), brush.Get());
                continue;
            }
            // A picture of the component's: sized, placed and repeated as the layer says.
            const D2D1_SIZE_F natural = natural_(l.image.url);
            if (natural.width <= 0 || natural.height <= 0) continue;
            const float ow = origin.right - origin.left, oh = origin.bottom - origin.top;
            // A picture's own size counts its pixels as CSS px, a sixteenth of the panel's em.
            float iw = u_.em * natural.width / 16.0f, ih = u_.em * natural.height / 16.0f;
            if (l.size.kind == css::BackgroundSize::Kind::Cover || l.size.kind == css::BackgroundSize::Kind::Contain) {
                const float k = l.size.kind == css::BackgroundSize::Kind::Cover ? std::max(ow / natural.width, oh / natural.height)
                                                                                 : std::min(ow / natural.width, oh / natural.height);
                iw = natural.width * k, ih = natural.height * k;
            } else if (l.size.kind == css::BackgroundSize::Kind::Explicit) {
                const bool w = l.size.width.kind == Length::Kind::Value, h = l.size.height.kind == Length::Kind::Value;
                if (w) iw = u_.Px(l.size.width, ow);
                if (h) ih = u_.Px(l.size.height, oh);
                if (w && !h) ih = iw * natural.height / natural.width;
                if (h && !w) iw = ih * natural.width / natural.height;
            }
            if (iw <= 0 || ih <= 0) continue;
            const float x = origin.left + u_.Px(l.x, ow - iw), y = origin.top + u_.Px(l.y, oh - ih);
            // The bitmap with the pixels it is drawn with, laid over iw by ih whatever their number.
            ID2D1Bitmap1 *bitmap = image_(l.image.url, DrawnAt(iw, ih, natural));
            if (!bitmap) continue;
            const D2D1_SIZE_F made = bitmap->GetSize();
            ComPtr<ID2D1BitmapBrush1> brush;
            const D2D1_BITMAP_BRUSH_PROPERTIES1 props = D2D1::BitmapBrushProperties1(
                l.repeatX ? D2D1_EXTEND_MODE_WRAP : D2D1_EXTEND_MODE_CLAMP, l.repeatY ? D2D1_EXTEND_MODE_WRAP : D2D1_EXTEND_MODE_CLAMP,
                D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            if (FAILED(dc_->CreateBitmapBrush(bitmap, &props, nullptr, &brush))) continue;
            brush->SetOpacity(opacity);
            brush->SetTransform(D2D1::Matrix3x2F::Scale(iw / made.width, ih / made.height) * D2D1::Matrix3x2F::Translation(x, y));
            // Not repeated: only where the picture is.
            if (!l.repeatX || !l.repeatY) {
                const D2D1_RECT_F once = D2D1::RectF(l.repeatX ? clip.left : x, l.repeatY ? clip.top : y, l.repeatX ? clip.right : x + iw, l.repeatY ? clip.bottom : y + ih);
                dc_->PushAxisAlignedClip(once, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                dc_->FillGeometry(shape.Get(), brush.Get());
                dc_->PopAxisAlignedClip();
            } else {
                dc_->FillGeometry(shape.Get(), brush.Get());
            }
        }
    }

    void Border(const Item &item, const float radii[4][2], float opacity) {
        const css::Style &s = item.box->style;
        const float *bw = item.border;
        if (bw[0] <= 0 && bw[1] <= 0 && bw[2] <= 0 && bw[3] <= 0) return;
        const D2D1_RECT_F &r = item.rect;
        auto colorAt = [&](int i) { return ColorF(s.borderCurrentColor[i] ? s.color : s.borderColor[i], opacity); };
        bool uniform = true;
        for (int i = 1; i < 4; ++i)
            uniform = uniform && bw[i] == bw[0] && s.borderStyle[i] == s.borderStyle[0] && colorAt(i).r == colorAt(0).r &&
                      colorAt(i).g == colorAt(0).g && colorAt(i).b == colorAt(0).b && colorAt(i).a == colorAt(0).a;
        if (uniform) {
            const float w = bw[0];
            float mid[4][2];
            const float half[4] = {w / 2, w / 2, w / 2, w / 2};
            Inset(radii, half, mid);
            const ComPtr<ID2D1Geometry> shape = Rounded(factory_, D2D1::RectF(r.left + w / 2, r.top + w / 2, r.right - w / 2, r.bottom - w / 2), mid);
            const ComPtr<ID2D1Brush> brush = Solid(colorAt(0));
            if (!shape || !brush) return;
            ComPtr<ID2D1StrokeStyle> style;
            if (s.borderStyle[0] == css::BorderStyle::Dashed || s.borderStyle[0] == css::BorderStyle::Dotted) {
                const bool dotted = s.borderStyle[0] == css::BorderStyle::Dotted;
                const float dashes[2] = {dotted ? 0.0f : 2.0f, dotted ? 2.0f : 1.5f};
                factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(dotted ? D2D1_CAP_STYLE_ROUND : D2D1_CAP_STYLE_FLAT,
                                                                        dotted ? D2D1_CAP_STYLE_ROUND : D2D1_CAP_STYLE_FLAT,
                                                                        dotted ? D2D1_CAP_STYLE_ROUND : D2D1_CAP_STYLE_FLAT,
                                                                        D2D1_LINE_JOIN_MITER, 10.0f, D2D1_DASH_STYLE_CUSTOM),
                                            dashes, 2, &style);
            }
            dc_->DrawGeometry(shape.Get(), brush.Get(), w, style.Get());
            return;
        }
        // Sides apart: the ring between the outer and inner edges, each side's part in its colour.
        float inner[4][2];
        Inset(radii, bw, inner);
        const ComPtr<ID2D1Geometry> outer = Rounded(factory_, r, radii);
        const ComPtr<ID2D1Geometry> in = Rounded(factory_, D2D1::RectF(r.left + bw[3], r.top + bw[0], r.right - bw[1], r.bottom - bw[2]), inner);
        if (!outer || !in) return;
        ComPtr<ID2D1PathGeometry> ring;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(factory_->CreatePathGeometry(&ring)) || FAILED(ring->Open(&sink))) return;
        outer->CombineWithGeometry(in.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.Get());
        sink->Close();
        const D2D1_POINT_2F o[4] = {{r.left, r.top}, {r.right, r.top}, {r.right, r.bottom}, {r.left, r.bottom}};
        const D2D1_POINT_2F i[4] = {{r.left + bw[3], r.top + bw[0]}, {r.right - bw[1], r.top + bw[0]}, {r.right - bw[1], r.bottom - bw[2]}, {r.left + bw[3], r.bottom - bw[2]}};
        for (int side = 0; side < 4; ++side) {
            if (bw[side] <= 0 || s.borderStyle[side] == css::BorderStyle::None || s.borderStyle[side] == css::BorderStyle::Hidden) continue;
            const ComPtr<ID2D1Brush> brush = Solid(colorAt(side));
            if (!brush) continue;
            // The side's trapezoid, from its outer corners to its inner ones, a little beyond.
            const int a = side, b = (side + 1) % 4;
            ComPtr<ID2D1PathGeometry> wedge;
            ComPtr<ID2D1GeometrySink> ws;
            if (FAILED(factory_->CreatePathGeometry(&wedge)) || FAILED(wedge->Open(&ws))) continue;
            ws->BeginFigure(o[a], D2D1_FIGURE_BEGIN_FILLED);
            ws->AddLine(o[b]);
            ws->AddLine(i[b]);
            ws->AddLine(i[a]);
            ws->EndFigure(D2D1_FIGURE_END_CLOSED);
            ws->Close();
            dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), wedge.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 1.0f), nullptr);
            dc_->FillGeometry(ring.Get(), brush.Get());
            dc_->PopLayer();
        }
    }

    D2D1_RECT_F Content(const Item &item) const {
        D2D1_RECT_F r = item.rect;
        if (&item == tucked_) {
            r.top -= Tuck(*tuckedUnder_, item, 0);
            r.right += Tuck(*tuckedUnder_, item, 1);
            r.bottom += Tuck(*tuckedUnder_, item, 2);
            r.left -= Tuck(*tuckedUnder_, item, 3);
        }
        return D2D1::RectF(r.left + item.border[3] + item.padding[3], r.top + item.border[0] + item.padding[0],
                           r.right - item.border[1] - item.padding[1], r.bottom - item.border[2] - item.padding[2]);
    }

    void Replaced(const Item &item, const D2D1_MATRIX_3X2_F &world, const float radii[4][2], float opacity) {
        const skin::Box &b = *item.box;
        if (!IsReplaced(b)) return;
        const css::Style &s = b.style;
        const D2D1_RECT_F box = Content(item);
        const float w = box.right - box.left, h = box.bottom - box.top;
        if (w <= 0 || h <= 0) return;
        float inner[4][2];
        float edges[4];
        for (int i = 0; i < 4; ++i) edges[i] = item.border[i] + item.padding[i];
        Inset(radii, edges, inner);
        if (b.tag == L"img" && b.item) {
            const D2D1_SIZE_F n = natural_(b.item->value);
            if (n.width <= 0 || n.height <= 0) return;
            // object-fit and object-position, as CSS sizes and places a replaced element's picture.
            float iw = w, ih = h;
            const float contain = std::min(w / n.width, h / n.height), cover = std::max(w / n.width, h / n.height);
            switch (s.objectFit) {
                case css::ObjectFit::Contain: iw = n.width * contain, ih = n.height * contain; break;
                case css::ObjectFit::Cover: iw = n.width * cover, ih = n.height * cover; break;
                case css::ObjectFit::None: iw = u_.em * n.width / 16.0f, ih = u_.em * n.height / 16.0f; break;
                case css::ObjectFit::ScaleDown: {
                    const float k = std::min(contain, u_.em / 16.0f);
                    iw = n.width * k, ih = n.height * k;
                    break;
                }
                default: break;
            }
            const float x = box.left + u_.Px(s.objectX, w - iw), y = box.top + u_.Px(s.objectY, h - ih);
            if (frames_(b.item->value) > 1) {
                // An animated image is drawn into the live bitmap as its frames change: fitted to its
                // content box as object-fit says (centred), its corners rounded as the first's.
                skin::Text t = *b.item;
                t.live = skin::Live{};
                t.live.key = b.live.key;
                t.opacity = opacity;
                t.fit = s.objectFit == css::ObjectFit::Cover ? skin::Fit::Cover : s.objectFit == css::ObjectFit::Fill ? skin::Fit::Fill : skin::Fit::Contain;
                t.radius = inner[0][0] / std::max(1.0f, u_.em);
                t.ellipse = false;
                found.movies.push_back({box, t, world * base_});
                return;
            }
            // The bitmap with the pixels it is drawn with here (a photo's may have fewer than its own).
            ID2D1Bitmap1 *bitmap = image_(b.item->value, DrawnAt(iw, ih, n));
            if (!bitmap) return;
            const ComPtr<ID2D1Geometry> shape = Rounded(factory_, box, inner);
            if (shape) dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), shape.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 1.0f), nullptr);
            dc_->DrawBitmap(bitmap, D2D1::RectF(x, y, x + iw, y + ih), opacity, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            if (shape) dc_->PopLayer();
            return;
        }
        if (b.tag == L"chart" && b.item) {
            skin::Text t = *b.item;
            if (t.fill.empty()) t.color = s.color.Argb();
            t.opacity = opacity;
            parts::Figure(dc_, factory_, t, u_.em, box);
            return;
        }
        if (b.tag == L"spectrum" && b.item) {
            skin::Text t = *b.item;
            if (t.audio.stops.size() == 1 && t.audio.stops[0].color == 0xFFFFFFFF) t.audio.stops[0].color = s.color.Argb();
            t.opacity = opacity;
            found.spectra.push_back({box, t, &b, world * base_});
            return;
        }
        if (b.tag == L"input") {
            Range(item, world, box, opacity);
            return;
        }
        if (b.tag == L"svg" && b.svg) Svg(*b.svg, s, box, opacity);
    }

    // A range <input>: its track, filled to its value, and a round knob there, unless its
    // appearance is none; and where it is dragged.
    void Range(const Item &item, const D2D1_MATRIX_3X2_F &world, const D2D1_RECT_F &box, float opacity) {
        const skin::Box &b = *item.box;
        const css::Style &s = b.style;
        const float h = box.bottom - box.top, mid = (box.top + box.bottom) / 2;
        const float f = std::clamp(b.fraction, 0.0f, 1.0f);
        if (!s.appearanceNone) {
            const css::Color accent = s.accentAuto ? s.color : s.accentColor;
            if (s.backgroundColor.a <= 0) {
                css::Color track = s.color;
                track.a *= 0.25f;
                if (const ComPtr<ID2D1Brush> brush = Solid(ColorF(track, opacity)))
                    dc_->FillRoundedRectangle(D2D1::RoundedRect(box, h / 2, h / 2), brush.Get());
            }
            if (b.fraction >= 0)
                if (const ComPtr<ID2D1Brush> brush = Solid(ColorF(accent, opacity))) {
                    dc_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(box.left, box.top, box.left + (box.right - box.left) * f, box.bottom), h / 2, h / 2), brush.Get());
                    const float knob = h * 1.25f;
                    dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(box.left + (box.right - box.left) * f, mid), knob, knob), brush.Get());
                }
        }
        if (b.button < 0) return;
        const D2D1_MATRIX_3X2_F all = world * base_;
        Found::Slide slide;
        slide.button = b.button;
        slide.from = Through(all, D2D1::Point2F(box.left, mid));
        slide.to = Through(all, D2D1::Point2F(box.right, mid));
        const float grip = std::max(h, SkinView::kGrip * u_.Px(s.fontSize)) / 2.0f;
        slide.corners[0] = Through(all, D2D1::Point2F(box.left, mid - grip));
        slide.corners[1] = Through(all, D2D1::Point2F(box.right, mid - grip));
        slide.corners[2] = Through(all, D2D1::Point2F(box.right, mid + grip));
        slide.corners[3] = Through(all, D2D1::Point2F(box.left, mid + grip));
        found.slides.push_back(slide);
    }

    // An SVG's shapes, its viewBox fitted inside `box` (xMidYMid meet).
    void Svg(const skin::Svg &svg, const css::Style &style, const D2D1_RECT_F &box, float opacity) {
        float vx = svg.viewBox[0], vy = svg.viewBox[1], vw = svg.viewBox[2], vh = svg.viewBox[3];
        if (vw <= 0 || vh <= 0) vx = 0, vy = 0, vw = box.right - box.left, vh = box.bottom - box.top;
        const float bw = box.right - box.left, bh = box.bottom - box.top;
        const float k = std::min(bw / vw, bh / vh);
        const D2D1_MATRIX_3X2_F view = D2D1::Matrix3x2F::Translation(-vx, -vy) * D2D1::Matrix3x2F::Scale(k, k) *
                                       D2D1::Matrix3x2F::Translation(box.left + (bw - vw * k) / 2, box.top + (bh - vh * k) / 2);
        D2D1_MATRIX_3X2_F before;
        dc_->GetTransform(&before);
        for (const skin::SvgShape &shape : svg.shapes) Shape(svg, shape, view * before, opacity, style);
        dc_->SetTransform(before);
    }

    ComPtr<ID2D1Brush> PaintBrush(const skin::Svg &svg, const css::Paint &p, const css::Style &s, float alpha, ID2D1Geometry *geometry) {
        if (p.kind == css::Paint::Kind::None) return nullptr;
        if (p.kind == css::Paint::Kind::Color) return Solid(ColorF(p.color, alpha));
        if (p.kind == css::Paint::Kind::CurrentColor) return Solid(ColorF(s.color, alpha));
        const auto g = std::find_if(svg.gradients.begin(), svg.gradients.end(), [&](const skin::SvgGradient &x) { return x.id == p.url; });
        if (g == svg.gradients.end() || g->stops.empty()) return nullptr;
        // objectBoundingBox: the gradient's units are the shape's bounds.
        D2D1_RECT_F bounds{0, 0, 1, 1};
        if (!g->userSpace && geometry) geometry->GetBounds(nullptr, &bounds);
        auto at = [&](float x, float y) {
            return g->userSpace ? D2D1::Point2F(x, y) : D2D1::Point2F(bounds.left + x * (bounds.right - bounds.left), bounds.top + y * (bounds.bottom - bounds.top));
        };
        std::vector<D2D1_GRADIENT_STOP> stops;
        for (const auto &[offset, color] : g->stops) stops.push_back({offset, ColorF(color, alpha)});
        ComPtr<ID2D1GradientStopCollection> collection;
        if (FAILED(dc_->CreateGradientStopCollection(stops.data(), (UINT32)stops.size(), D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &collection))) return nullptr;
        if (!g->radial) {
            ComPtr<ID2D1LinearGradientBrush> brush;
            dc_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(at(g->x1, g->y1), at(g->x2, g->y2)), collection.Get(), &brush);
            return brush;
        }
        const D2D1_POINT_2F c = at(g->cx, g->cy), f = at(g->fx, g->fy);
        const float rx = g->userSpace ? g->r : g->r * (bounds.right - bounds.left), ry = g->userSpace ? g->r : g->r * (bounds.bottom - bounds.top);
        ComPtr<ID2D1RadialGradientBrush> brush;
        dc_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(c, D2D1::Point2F(f.x - c.x, f.y - c.y), rx, ry), collection.Get(), &brush);
        return brush;
    }

    void Shape(const skin::Svg &svg, const skin::SvgShape &shape, const D2D1_MATRIX_3X2_F &parent, float opacity, const css::Style &) {
        const css::Style &s = shape.style;
        if (s.visibility != css::Visibility::Visible && shape.kind != skin::SvgShape::Kind::Group) return;
        const D2D1_MATRIX_3X2_F m = D2D1::Matrix3x2F(shape.transform[0], shape.transform[1], shape.transform[2], shape.transform[3],
                                                     shape.transform[4], shape.transform[5]) * parent;
        const float alpha = opacity * s.opacity;
        dc_->SetTransform(m);
        if (shape.kind == skin::SvgShape::Kind::Group) {
            const bool group = s.opacity < 1.0f;
            if (group) dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), s.opacity), nullptr);
            for (const skin::SvgShape &c : shape.children) Shape(svg, c, m, group ? opacity : alpha, s);
            if (group) dc_->PopLayer();
            return;
        }
        ComPtr<ID2D1Geometry> geometry;
        bool closed = true;
        const float *a = shape.a;
        switch (shape.kind) {
            case skin::SvgShape::Kind::Circle: {
                ComPtr<ID2D1EllipseGeometry> e;
                if (a[2] > 0 && SUCCEEDED(factory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(a[0], a[1]), a[2], a[2]), &e))) geometry = e;
                break;
            }
            case skin::SvgShape::Kind::Ellipse: {
                ComPtr<ID2D1EllipseGeometry> e;
                if (a[2] > 0 && a[3] > 0 && SUCCEEDED(factory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(a[0], a[1]), a[2], a[3]), &e))) geometry = e;
                break;
            }
            case skin::SvgShape::Kind::Rect: {
                ComPtr<ID2D1RoundedRectangleGeometry> rr;
                const float rx = std::min(a[4], a[2] / 2), ry = std::min(a[5], a[3] / 2);
                if (a[2] > 0 && a[3] > 0 &&
                    SUCCEEDED(factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(D2D1::RectF(a[0], a[1], a[0] + a[2], a[1] + a[3]), rx, ry), &rr)))
                    geometry = rr;
                break;
            }
            case skin::SvgShape::Kind::Line:
            case skin::SvgShape::Kind::Polyline:
            case skin::SvgShape::Kind::Polygon: {
                std::vector<float> p = shape.points;
                if (shape.kind == skin::SvgShape::Kind::Line) p = {a[0], a[1], a[2], a[3]};
                closed = shape.kind == skin::SvgShape::Kind::Polygon;
                ComPtr<ID2D1PathGeometry> path;
                ComPtr<ID2D1GeometrySink> sink;
                if (p.size() < 4 || FAILED(factory_->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) break;
                sink->BeginFigure(D2D1::Point2F(p[0], p[1]), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                for (size_t i = 2; i + 1 < p.size(); i += 2) sink->AddLine(D2D1::Point2F(p[i], p[i + 1]));
                sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                if (SUCCEEDED(sink->Close())) geometry = path;
                break;
            }
            case skin::SvgShape::Kind::Path: {
                std::vector<skin::PathStep> steps;
                if (!skin::ParsePath(shape.d, &steps)) break;
                ComPtr<ID2D1PathGeometry> path;
                ComPtr<ID2D1GeometrySink> sink;
                if (FAILED(factory_->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) break;
                sink->SetFillMode(D2D1_FILL_MODE_WINDING);
                bool open = false;
                for (const skin::PathStep &st : steps) {
                    switch (st.kind) {
                        case skin::PathStep::Kind::Move:
                            if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
                            sink->BeginFigure(D2D1::Point2F(st.x[0], st.y[0]), D2D1_FIGURE_BEGIN_FILLED);
                            open = true;
                            break;
                        case skin::PathStep::Kind::Line:
                            if (open) sink->AddLine(D2D1::Point2F(st.x[0], st.y[0]));
                            break;
                        case skin::PathStep::Kind::Cubic:
                            if (open) sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(st.x[0], st.y[0]), D2D1::Point2F(st.x[1], st.y[1]), D2D1::Point2F(st.x[2], st.y[2])));
                            break;
                        case skin::PathStep::Kind::Close:
                            if (open) sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                            open = false;
                            break;
                    }
                }
                if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
                if (SUCCEEDED(sink->Close())) geometry = path;
                break;
            }
            default: break;
        }
        if (!geometry) return;
        if (closed)
            if (const ComPtr<ID2D1Brush> fill = PaintBrush(svg, s.fill, s, alpha * s.fillOpacity, geometry.Get()))
                dc_->FillGeometry(geometry.Get(), fill.Get());
        if (s.strokeWidth <= 0) return;
        const ComPtr<ID2D1Brush> stroke = PaintBrush(svg, s.stroke, s, alpha * s.strokeOpacity, geometry.Get());
        if (!stroke) return;
        // Dashes in stroke widths, scaled where pathLength says how long the shape counts as.
        float scale = 1.0f;
        if (shape.pathLength > 0) {
            float length = 0;
            geometry->ComputeLength(nullptr, &length);
            if (length > 0) scale = length / shape.pathLength;
        }
        std::vector<float> dashes;
        for (float d : s.dashArray) dashes.push_back(d * scale / s.strokeWidth);
        const D2D1_CAP_STYLE cap = s.lineCap == css::LineCap::Round ? D2D1_CAP_STYLE_ROUND : s.lineCap == css::LineCap::Square ? D2D1_CAP_STYLE_SQUARE : D2D1_CAP_STYLE_FLAT;
        const D2D1_LINE_JOIN join = s.lineJoin == css::LineJoin::Round ? D2D1_LINE_JOIN_ROUND : s.lineJoin == css::LineJoin::Bevel ? D2D1_LINE_JOIN_BEVEL : D2D1_LINE_JOIN_MITER;
        ComPtr<ID2D1StrokeStyle> style;
        factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(cap, cap, cap, join, 4.0f, dashes.empty() ? D2D1_DASH_STYLE_SOLID : D2D1_DASH_STYLE_CUSTOM,
                                                                s.dashOffset * scale / s.strokeWidth),
                                    dashes.empty() ? nullptr : dashes.data(), (UINT32)dashes.size(), &style);
        dc_->DrawGeometry(geometry.Get(), stroke.Get(), s.strokeWidth, style.Get());
    }

    // A paragraph's words: inline backgrounds, then the text. Words wider than their room that scroll
    // round in it are drawn each frame (SkinView::Draw) with all the same painting, their inline
    // backgrounds kept here in a command list to go round with them.
    void Words(const Item &item, float opacity) {
        const Paragraph &p = *item.paragraph;
        if (!p.layout) return;
        const D2D1_POINT_2F at = D2D1::Point2F(item.rect.left, item.rect.top - p.trimTop);
        DWRITE_TEXT_METRICS m{};
        if (p.marquee) p.layout->GetMetrics(&m);
        const bool scrolls = p.marquee && m.widthIncludingTrailingWhitespace > item.rect.right - item.rect.left + 0.5f;
        ComPtr<ID2D1Image> was;
        ComPtr<ID2D1CommandList> behind;
        if (scrolls) {
            dc_->GetTarget(&was);
            if (was && SUCCEEDED(dc_->CreateCommandList(&behind))) dc_->SetTarget(behind.Get());
            else behind.Reset();
        }
        for (const Paragraph::Span &span : p.spans) {
            if (!span.box->letters) continue;
            D2D1_RECT_F r = Layout::SpanRect(p, span);
            r = D2D1::RectF(at.x + r.left, at.y + r.top, at.x + r.right, at.y + r.bottom);
            D2D1_MATRIX_3X2_F now;
            dc_->GetTransform(&now);
            fills_.spanLetters[span.box] = {GradientBrush(*span.box->letters, r, 1.0f), now};
        }
        for (const Paragraph::Span &span : p.spans) {
            const css::Style &s = span.box->style;
            // A hidden inline element paints no background behind its words, as it paints no words.
            DWRITE_TEXT_RANGE range{};
            if (s.visibility != css::Visibility::Visible || (s.backgroundColor.a <= 0 && s.Backgrounds().empty()) ||
                !p.Kept(span.start, span.length, &range))
                continue;
            UINT32 count = 0;
            p.layout->HitTestTextRange(range.startPosition, range.length, at.x, at.y, nullptr, 0, &count);
            std::vector<DWRITE_HIT_TEST_METRICS> hits(count);
            if (!count || FAILED(p.layout->HitTestTextRange(range.startPosition, range.length, at.x, at.y, hits.data(), count, &count))) continue;
            float radii[4][2];
            // Its colour behind each line's part of it, unless the colour is cut to its letters.
            const ComPtr<ID2D1Brush> brush =
                ColorClip(s, s.Backgrounds()) == css::BoxEdge::Text ? nullptr : Solid(ColorF(s.backgroundColor, opacity));
            const float pt = u_.Px(s.padding[0]), pr = u_.Px(s.padding[1]), pb = u_.Px(s.padding[2]), pl = u_.Px(s.padding[3]);
            D2D1_RECT_F all = D2D1::RectF(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
            for (const auto &h : hits) {
                const D2D1_RECT_F r = D2D1::RectF(h.left - pl, h.top - pt, h.left + h.width + pr, h.top + h.height + pb);
                all = D2D1::RectF(std::min(all.left, r.left), std::min(all.top, r.top), std::max(all.right, r.right), std::max(all.bottom, r.bottom));
                Radii(s, u_, r.right - r.left, r.bottom - r.top, radii);
                const ComPtr<ID2D1Geometry> shape = Rounded(factory_, r, radii);
                if (shape && brush) dc_->FillGeometry(shape.Get(), brush.Get());
            }
            // What is cut to its letters fills them, laid out over all its lines as over one box.
            if (Lettered(s)) {
                Item box;
                box.box = span.box;
                box.rect = all;
                Radii(s, u_, all.right - all.left, all.bottom - all.top, radii);
                if (Fill f = LetterFill(box, radii, opacity); f.image) fills_.spans[span.box] = std::move(f);
            }
        }
        if (scrolls) {
            if (behind) {
                dc_->SetTarget(was.Get());
                if (FAILED(behind->Close())) behind.Reset();
            }
            D2D1_MATRIX_3X2_F now;
            dc_->GetTransform(&now);
            const D2D1_POINT_2F a = Through(now, D2D1::Point2F(item.rect.left, item.rect.top));
            const D2D1_POINT_2F b = Through(now, D2D1::Point2F(item.rect.right, item.rect.bottom));
            Found::Ticker ticker{D2D1::RectF(a.x, a.y - p.trimTop, b.x, b.y + p.trimBottom), p.layout, m.widthIncludingTrailingWhitespace,
                                 std::max(1.0f, u_.Px(p.block->marqueeSpeed))};
            // Turned (in a turned panel, or by CSS): the room's own outline, turned as the words are.
            if (now._12 != 0.0f || now._21 != 0.0f) {
                const D2D1_RECT_F room = D2D1::RectF(item.rect.left, item.rect.top - p.trimTop, item.rect.right, item.rect.bottom + p.trimBottom);
                ComPtr<ID2D1RectangleGeometry> shape;
                ComPtr<ID2D1TransformedGeometry> turned;
                if (SUCCEEDED(factory_->CreateRectangleGeometry(room, &shape)) &&
                    SUCCEEDED(factory_->CreateTransformedGeometry(shape.Get(), now, &turned)))
                    ticker.clip = turned;
                ticker.box = parts::Covered(room, now);
            }
            // Drawn `shift` along its line from where it was laid out: through the transform the still
            // words would be drawn through, their inline backgrounds and what fills their letters with
            // them, faded as they would be, by the groups around them too.
            const auto fills = std::make_shared<Fills>(fills_);
            const ComPtr<IDWriteTextRenderer> painter(painter_);
            ID2D1DeviceContext *dc = dc_;
            const float faded = faded_;
            ticker.paint = [dc, layout = p.layout, painter, fills, behind, now, at, opacity, faded](float shift) {
                const D2D1_POINT_2F moved = D2D1::Point2F(shift * now._11, shift * now._12);  // in the bitmap's pixels
                fills->shift = moved;
                auto fade = [&](float by) {
                    dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), by),
                                  nullptr);
                };
                if (faded < 1.0f) fade(faded);
                if (behind) {
                    dc->SetTransform(D2D1::Matrix3x2F::Translation(moved.x, moved.y));
                    dc->DrawImage(behind.Get());
                }
                dc->SetTransform(now);
                if (opacity < 1.0f) fade(opacity);
                layout->Draw(fills.get(), painter.Get(), at.x + shift, at.y);
                if (opacity < 1.0f) dc->PopLayer();
                if (faded < 1.0f) dc->PopLayer();
                dc->SetTransform(D2D1::IdentityMatrix());
            };
            found.tickers.push_back(std::move(ticker));
            fills_.spans.clear();
            fills_.spanLetters.clear();
            return;
        }
        if (opacity < 1.0f) dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), opacity), nullptr);
        p.layout->Draw(&fills_, painter_, at.x, at.y);
        if (opacity < 1.0f) dc_->PopLayer();
        fills_.spans.clear();
        fills_.spanLetters.clear();
    }

    ID2D1DeviceContext *dc_;
    ID2D1Factory *factory_;
    Layout &layout_;
    const Units &u_;
    D2D1_MATRIX_3X2_F base_;
    // An image to draw, given how large it is drawn against its own size (SkinView::Drawn): drawn to a
    // rectangle its own size (natural_) times that, which may be more than its bitmap's pixels.
    std::function<ID2D1Bitmap1 *(const std::wstring &, float)> image_;
    std::function<D2D1_SIZE_F(const std::wstring &)> natural_;  // an image's own size (SkinView::NaturalSize)
    std::function<size_t(const std::wstring &)> frames_;        // how many frames an image has
    // How large something `w` by `h` pixels here, of an image `natural` large, comes out on the target:
    // against its own size, along the side it is the larger, through the transform it is drawn with.
    float DrawnAt(float w, float h, D2D1_SIZE_F natural) const {
        D2D1_MATRIX_3X2_F m;
        dc_->GetTransform(&m);
        const float sx = std::hypot(m._11, m._12), sy = std::hypot(m._21, m._22);
        return std::max(w * sx / std::max(1.0f, natural.width), h * sy / std::max(1.0f, natural.height));
    }
    const skin::Box *top_ = nullptr;  // the panel's top-level box, painted first
    int pass_ = 0;                    // Pass
    int open_ = 0;                    // groups and clips pushed around what is being painted
    int blends_ = 0;                  // boxes blended so far
    static constexpr int kMaxBlends = 8;
    bool *painted_ = nullptr;         // set when anything is painted into the cut's `above` being painted
    float faded_ = 1.0f;              // the opacity of the groups open around what is being painted
    // The picture being painted under the border of the box that holds it, and that box (Under).
    const Item *tucked_ = nullptr, *tuckedUnder_ = nullptr;
    Fills fills_;                     // what fills the letters being painted (background-clip: text)
    Painter *painter_;
};

namespace {

// How far a box's painting may reach past its border box: shadows, filters, strokes.
float Spread(const css::Style &s, const Units &u) {
    float reach = 0;
    for (const css::Shadow &sh : s.boxShadow)
        if (!sh.inset) reach = std::max(reach, std::max(std::fabs(u.Px(sh.x)), std::fabs(u.Px(sh.y))) + u.Px(sh.blur) * 1.5f + u.Px(sh.spread));
    for (const css::Filter &f : s.filter) {
        if (f.kind == css::Filter::Kind::Blur) reach += u.Px(f.radius) * 3.0f;
        if (f.kind == css::Filter::Kind::DropShadow)
            reach += std::max(std::fabs(u.Px(f.shadow.x)), std::fabs(u.Px(f.shadow.y))) + u.Px(f.shadow.blur) * 1.5f;
    }
    for (const css::Shadow &sh : s.textShadow) reach = std::max(reach, std::max(std::fabs(u.Px(sh.x)), std::fabs(u.Px(sh.y))) + u.Px(sh.blur) * 1.5f);
    reach += u.Px(s.textStrokeWidth);
    return reach;
}

}  // namespace

namespace {

// How much larger than it is seen a tilted panel is drawn, so that its words stay sharp where
// perspective enlarges them and are not softened by being drawn once more, and larger still where its
// plane enlarges it more.
constexpr float kDense = 2.0f;
constexpr float kDenser[] = {3.0f, 4.0f, 6.0f, 8.0f};
// And how much smaller one is drawn that is too large for a bitmap at its own size: several times as long
// as an 8K display, or as large as many of them.
constexpr float kSparse = 0.5f;
// The most pixels a tilted panel's bitmap may have at all.
constexpr float kMostWhole = 64u << 20;

}  // namespace

float SkinView::Thinned(const D2D1_SIZE_F &whole) const {
    const float most = (float)dc_->GetMaximumBitmapSize() - 2.0f;
    return std::min({most / std::max(1.0f, whole.width), most / std::max(1.0f, whole.height),
                     std::sqrt(kMostWhole / std::max(1.0f, whole.width * whole.height))});
}

bool SkinView::BuildTilted(Built &built, size_t index, UINT width, UINT height) {
    // The most pixels its bitmap may have then: one larger is so large on the display that it looks the
    // same without, and is drawn at its own size.
    constexpr double kMostDense = 8u << 20;
    const skin::Panel source = built.source;
    const auto words = built.words;
    const auto draw = [&](float dense) {
        built = Built{};
        built.source = source;
        built.words = words;
        if (!BuildBoxes(built, index, (UINT)std::lround(width * dense), (UINT)std::lround(height * dense))) return false;
        built.tilted = true;
        built.dense = dense;
        return true;
    };
    if (!draw(kDense)) return false;
    // Laid on a plane by its corners, it may be seen many times as large as it is: as dense as that takes, or as
    // its bitmap may be.
    const float wanted = Dense(built, drawn_.panels[index]);
    const double pixels = (double)built.whole.width * built.whole.height;
    const float fits = kDense * Thinned(built.whole);  // the densest its bitmap can be made
    float dense = kDense;
    for (const float more : kDenser)
        if (more <= wanted && more <= fits && pixels / (kDense * kDense) * more * more <= kMostDense) dense = more;
    if (pixels > kMostDense || fits < kDense) dense = fits < 1.0f ? kSparse : 1.0f;
    if (dense != kDense && !draw(dense)) return false;
    built.wanted = wanted;
    return true;
}

float SkinView::Dense(const Built &b, const skin::Panel &panel) {
    if (!panel.plane || b.bounds.empty()) return kDense;
    const Bound &own = b.bounds.front();
    const double px = b.px, hx = own.holdX[panel.anchor % 3], hy = own.holdY[panel.anchor / 3];
    double most = 0.0;
    for (const float x : {own.rect.left, own.rect.right})
        for (const float y : {own.rect.top, own.rect.bottom}) {
            const double u = (x - hx) / px, v = (y - hy) / px;
            if (panel.plane->Depth(u, v) >= tilt::kNearestDepth) most = std::max(most, panel.plane->Enlarged(u, v));
        }
    float wanted = kDense;
    for (const float more : kDenser)
        if (most * 1.5 > wanted) wanted = more;
    return wanted;
}

bool SkinView::BuildBoxes(Built &built, size_t index, UINT width, UINT height) {
    // While what moves in the panel moves only by its transform and opacity, the elements in motion
    // are drawn apart, so that the panel is not built again for each frame of it; anything else
    // moving, or an element that cannot be drawn apart, and the panel is built as a whole.
    std::set<std::wstring> apart;
    if (apart_ && index < motion_.size())
        for (const auto &[key, moves] : motion_[index]) {
            if (moves & kMovesOther) {
                apart.clear();
                break;
            }
            apart.insert(key);
        }
    // Refused once, the same elements are not tried again until the component is evaluated again:
    // a panel that cannot have them apart is laid out once a frame, as before, not twice.
    const auto tried = refused_.find(index);
    if (!apart.empty() && tried != refused_.end() && tried->second == apart) apart.clear();
    if (!apart.empty()) {
        const skin::Panel source = built.source;
        const auto words = built.words;
        bool refused = false;
        const bool made = BuildBoxes(built, index, width, height, apart, &refused);
        if (!refused) return made;
        refused_[index] = apart;
        built = Built{};
        built.source = source;
        built.words = words;
    }
    bool refused = false;
    return BuildBoxes(built, index, width, height, {}, &refused);
}

bool SkinView::BuildBoxes(Built &built, size_t index, UINT width, UINT height, const std::set<std::wstring> &apart, bool *refused) {
    const skin::Panel &panel = drawn_.panels[index];
    // Elements drawn apart are painted at rest -- turned and moved as the panel stands without its
    // motion (skin_), at full opacity -- from a copy of the panel's boxes; they are moved and faded
    // as the panel is put together.
    std::shared_ptr<const skin::Box> tree = panel.root;  // what it is laid out and painted from
    std::map<std::wstring, const skin::Box *> still;
    if (!apart.empty()) {
        if (index >= skin_.panels.size() || !skin_.panels[index].root) return *refused = true, false;
        Keyed(*skin_.panels[index].root, &still);
        skin::Box rested = *panel.root;
        size_t found = 0;
        std::function<void(skin::Box &)> rest = [&](skin::Box &b) {
            if (b.kind != skin::Box::Kind::Element) return;
            if (apart.count(b.live.key)) {
                const auto s = still.find(b.live.key);
                if (s == still.end()) return;
                ++found;
                const css::Style &r = s->second->style;
                b.style.transform = r.transform;
                b.style.translate = r.translate;
                b.style.rotate = r.rotate;
                b.style.scale = r.scale;
                b.style.originX = r.originX;
                b.style.originY = r.originY;
                b.style.opacity = 1.0f;
            }
            for (skin::Box &c : b.children) rest(c);
        };
        rest(rested);
        if (found != apart.size()) return *refused = true, false;
        tree = std::make_shared<const skin::Box>(std::move(rested));
    }
    const skin::Box &root = *tree;
    const int column = panel.anchor % 3, row = panel.anchor / 3;
    const float w = (float)width, h = (float)height;
    const float margin = panel.margin / 100.0f * std::min(w, h);
    Units u;
    u.width = w;
    u.height = h;
    u.em = h * panel.size / 100.0f;
    auto natural = [&](const skin::Box &b) -> D2D1_SIZE_F {
        if (b.tag == L"img" && b.item) return NaturalSize(b.item->value);
        if (b.tag == L"svg" && b.svg && b.svg->viewBox[2] > 0) return D2D1::SizeF(b.svg->viewBox[2], b.svg->viewBox[3]);
        return D2D1::SizeF(0, 0);
    };
    auto font = [this](const std::wstring &name) { return FontOf(name); };
    const bool spectral = skin::Listens(panel);
    // A panel as large as its component makes it is drawn smaller to fit between its margins, as format
    // 1's are -- one that holds a spectrum within the display's width: a frame made for a wide display on
    // a narrower one, a title longer than the screen. One a theme or a person made larger than that
    // (Panel::grown) is drawn that many times as large as it would be then, so that it may run past the
    // display, up to kPanelLargest times it each way; and so may one with a spectrum once it is tilted, as
    // it is then seen shorter than it is. Across a display taller than wide every panel keeps within its
    // margins, so that a theme made on a landscape display is brought in on a portrait one.
    std::unique_ptr<Layout> layout;
    Item *laid = nullptr;
    auto lay = [&] {
        // A component's own language, where it has one, or the clock's.
        const std::wstring &language = skin_.language.empty() ? format_.locale : skin_.language;
        layout = std::make_unique<Layout>(write_.Get(), font, language, skin_.language.empty() ? han_ : han::FormsFor(language), u, natural);
        laid = layout->Run(root, w - 2.0f * margin);
        return laid != nullptr;
    };
    for (int pass = 0; pass < 3; ++pass) {
        if (!lay()) return false;
        const float wide = laid->rect.right - laid->rect.left, tall = laid->rect.bottom - laid->rect.top;
        const float room = spectral ? w : w - 2.0f * margin;
        const float between = w < h ? room : spectral && panel.Tilted() ? kPanelLargest * w : std::min(kPanelLargest * w, room * panel.grown);
        float fit = 1.0f;
        if (wide > between + 0.5f && between > 0) fit = between / wide;
        if (tall > kPanelLargest * h + 0.5f) fit = std::min(fit, kPanelLargest * h / tall);
        if (fit >= 1.0f || pass == 2) break;
        u.em *= fit;
    }
    // On a display narrower than the one it is taken to be made for, one that would reach past the
    // sides further than there, by all it covers turned, is moved in from its side and drawn smaller
    // about the point its anchor holds (PanelFit). One at least as wide as the display is placed by its
    // anchor and offsets as it is (PanelShift): a spectrum running its whole width is centred on it.
    PanelFitting fitting;
    for (int pass = 0;; ++pass) {
        const D2D1_RECT_F &b = laid->rect;
        const float hx = column == 0 ? b.left : column == 1 ? (b.left + b.right) / 2.0f : b.right;
        const float hy = row == 0 ? b.top : row == 1 ? (b.top + b.bottom) / 2.0f : b.bottom;
        const D2D1_MATRIX_3X2_F about =
            panel.rotate != 0.0f ? D2D1::Matrix3x2F::Rotation(panel.rotate, D2D1::Point2F(hx, hy)) : D2D1::IdentityMatrix();
        const D2D1_RECT_F all = parts::Covered(layout->Covered(*laid), about), own = parts::Covered(b, about);
        fitting = own.right - own.left < w ? PanelFit(column, panel.offsetX, panel.margin, hx - all.left, all.right - hx, w, h) : PanelFitting{};
        if (fitting.scale >= 1.0f || pass == 3) break;
        u.em *= fitting.scale;
        if (!lay()) return false;
    }
    // Where each element to draw apart is: in the panel's flow, not among words in a line, not in
    // another drawn apart, not in what the top box paints below its content (`under`), and with
    // nothing around it that would hold what it holds in a layer of its own -- an opacity, a filter, a
    // glow, a blend, a clip, a background cut to letters. It may not filter, glow or blend itself either, nor fade
    // while it paints several things each faded on its own -- an SVG's shapes, a chart, a range, an
    // image over a background, border or shadow of its own -- which would look otherwise faded as a
    // whole.
    std::vector<const Item *> cuts;
    if (!apart.empty()) {
        bool ok = true;
        auto around = [&](const Item &a) {
            const css::Style &s = a.box->style;
            return s.opacity >= 1.0f && s.filter.empty() && a.box->glows.empty() && (&a == laid || s.blend == css::BlendMode::Normal) &&
                   s.overflowX == css::Overflow::Visible && s.overflowY == css::Overflow::Visible && !Lettered(s);
        };
        auto single = [](const Item &a) {
            const css::Style &s = a.box->style;
            if (a.box->tag != L"img" || s.backgroundColor.a > 0.0f || !s.backgroundImage.empty() || !s.boxShadow.empty()) return false;
            for (int i = 0; i < 4; ++i)
                if (s.borderStyle[i] != css::BorderStyle::None && s.borderStyle[i] != css::BorderStyle::Hidden && !s.borderWidth[i].IsZero())
                    return false;
            return true;
        };
        std::function<void(const Item &, bool)> look = [&](const Item &it, bool clear) {
            for (const auto &c : it.children) {
                if (!c->box) continue;  // words, whose inline boxes are never drawn apart
                const bool under = &it == laid && BoxPaint::Tier(*c) == 0;
                const std::wstring &key = c->box->live.key;
                if (!apart.count(key)) {
                    look(*c, clear && !under && around(*c));
                    continue;
                }
                const css::Style &s = c->box->style;
                const auto moves = motion_[index].find(key);
                const bool fades = (moves != motion_[index].end() && (moves->second & kMovesFade)) || still.at(key)->style.opacity < 1.0f;
                if (!clear || under || !s.filter.empty() || !c->box->glows.empty() || s.blend != css::BlendMode::Normal || (BoxPaint::Leaf(*c) && !single(*c) && fades))
                    ok = false;
                cuts.push_back(c.get());  // and not what it holds: another drawn apart in it is not found
            }
        };
        look(*laid, around(*laid));
        if (!ok || cuts.size() != apart.size()) return *refused = true, false;
    }
    // How far the painting reaches past the root's box, so the bitmap holds all of it.
    D2D1_RECT_F ink = laid->rect;
    std::function<void(const Item &)> reach = [&](const Item &it) {
        float r = it.box ? Spread(it.box->style, u) : 0.0f;
        if (it.box)
            for (const skin::Glow &g : it.box->glows) r = std::max(r, std::ceil(skin::GlowReach(g) * u.em) + 1.0f);
        D2D1_RECT_F box = it.rect;
        if (it.paragraph && it.paragraph->layout) {
            DWRITE_OVERHANG_METRICS o{};
            it.paragraph->layout->GetOverhangMetrics(&o);
            box = D2D1::RectF(box.left - std::max(0.0f, o.left), box.top - std::max(0.0f, o.top), box.right + std::max(0.0f, o.right), box.bottom + std::max(0.0f, o.bottom));
            const float rr = Spread(*it.paragraph->block, u);
            box = D2D1::RectF(box.left - rr, box.top - rr, box.right + rr, box.bottom + rr);
        }
        // A transformed box may reach anywhere around it: allow for its turning, and for one drawn
        // apart, for whatever turn its motion takes it through.
        if (it.box && (!it.box->style.transform.empty() || it.box->style.rotate || it.box->style.scale || it.box->style.translate ||
                       apart.count(it.box->live.key))) {
            const float d = std::hypot(box.right - box.left, box.bottom - box.top);
            box = D2D1::RectF(box.left - d, box.top - d, box.right + d, box.bottom + d);
        }
        ink = D2D1::RectF(std::min(ink.left, box.left - r), std::min(ink.top, box.top - r), std::max(ink.right, box.right + r),
                          std::max(ink.bottom, box.bottom + r));
        for (const auto &c : it.children) reach(*c);
        for (const auto &a : it.atoms)
            if (!a->dropped) reach(*a);
        for (const auto &f : it.floating) reach(*f.item);
    };
    reach(*laid);
    // A panel turned as a whole (skin::Panel::rotate) is painted turned, so that its words are drawn
    // at their angle rather than turned once drawn; its bitmap then holds all its ink turned. It turns
    // about the point of its box its anchor holds -- a side, a corner or the middle, as the anchor is
    // -- which is where the anchor puts it: when what it holds grows or shrinks (a time whose digits
    // differ in width, a line shown or hidden), the box changes away from that point and the panel
    // stays where it is placed, as one that is not turned does.
    const D2D1_RECT_F &box = laid->rect;
    const float holdX = column == 0 ? box.left : column == 1 ? (box.left + box.right) / 2.0f : box.right;
    const float holdY = row == 0 ? box.top : row == 1 ? (box.top + box.bottom) / 2.0f : box.bottom;
    const D2D1_MATRIX_3X2_F turn =
        panel.rotate != 0.0f ? D2D1::Matrix3x2F::Rotation(panel.rotate, D2D1::Point2F(holdX, holdY)) : D2D1::IdentityMatrix();
    if (panel.rotate != 0.0f) ink = parts::Covered(ink, turn);
    float shadowReach = 0.05f;
    for (const skin::Shadow &s : panel.shadows) shadowReach = std::max(shadowReach, s.blur * 3.0f + std::max(std::fabs(s.x), std::fabs(s.y)));
    for (const skin::Glow &g : panel.glows) shadowReach = std::max(shadowReach, skin::GlowReach(g));
    const float pad = std::ceil(u.em * shadowReach) + 2.0f;
    // Keep the bitmap within reason: a box sent far away is cut.
    const float limit = std::max(w, h) * 2.0f;
    ink = D2D1::RectF(std::max(ink.left, laid->rect.left - limit), std::max(ink.top, laid->rect.top - limit),
                      std::min(ink.right, laid->rect.right + limit), std::min(ink.bottom, laid->rect.bottom + limit));

    // Where the root's box goes: its side, middle or other side at the anchor's point, which turning
    // does not move; kept on the display by all it covers, turned. `placed` is where the panel's own
    // origin lands on the display, which the bitmap's offsets below do not change.
    const D2D1_RECT_F covers = parts::Covered(box, turn);
    const float anchorX = (column == 0 ? margin : column == 1 ? w / 2.0f : w - margin) + panel.offsetX / 100.0f * w + fitting.shift;
    const float anchorY = (row == 0 ? margin : row == 1 ? h / 2.0f : h - margin) + panel.offsetY / 100.0f * h;
    D2D1_POINT_2F placed;
    {
        const float ox = std::round(pad - ink.left), oy = std::round(pad - ink.top);
        placed = D2D1::Point2F(std::floor(anchorX - (ox + holdX)) + ox, std::floor(anchorY - (oy + holdY)) + oy);
    }
    if (!panel.Tilted()) {  // one that is tilted, by what it covers as it is seen (Tilt)
        placed.x += PanelShift(placed.x + covers.left, placed.x + covers.right, w, true);
        placed.y += PanelShift(placed.y + covers.top, placed.y + covers.bottom, h, true);
    }
    // A panel larger than its display, or past its edges, has its bitmap cut to what can come onto the
    // display: the display, and around it as far as the panel's shadows and light reach in (`pad`), above it as
    // far as a rise brings it in from (0.35 em), and half the display's longer side more where the panel is
    // brought in otherwise -- a zoom, which draws it smaller, or a reflection, which mirrors what lies
    // past the edge -- or a whole side, where elements drawn apart move on their own. What it holds past
    // that is never seen, and all of it is cleared and drawn every frame if it moves: a ring of a spectrum three
    // times as high as a 4K display took as many times the memory and the time. On a display so large that this is
    // more than a bitmap can be (a little over half of it on an 8K one), it is cut as much nearer the display
    // as it has to be: a bitmap that cannot be made is a panel not drawn. A panel within all that is drawn
    // whole.
    // What of a tilted one comes onto the display is not told by where it lies flat -- one tilted far is seen
    // a fraction as long, and perspective brings in what is far off -- so it is whole, unless it is more than
    // BuildTilted could make fit.
    float border = pad;
    built.whole = D2D1::SizeF(ink.right - ink.left + 2 * pad, ink.bottom - ink.top + 2 * pad);
    if (!panel.Tilted() || Thinned(built.whole) < 1.0f) {
        // How many of its ways in are `kind`, which may play at once: the lock screen's, and its block's (or that way out).
        const auto comes = [&](skin::Enter kind) { return (int)(panel.enter == kind) + (int)(panel.live.in.kind == kind || panel.live.out.kind == kind); };
        const float sides = !apart.empty() || panel.Tilted() ? 1.0f : comes(skin::Enter::Zoom) || panel.reflection.edge != skin::Edge::None ? 0.5f : 0.0f;
        const float around = sides * std::max(w, h) + (sides > 0.0f ? pad : 0.0f);  // and `border` round that
        const float rise = 0.35f * u.em * (float)std::max(comes(skin::Enter::Rise), sides > 0.0f ? 1 : 0);
        const float most = (float)dc_->GetMaximumBitmapSize();
        auto room = [&](float side) { return std::max(0.0f, std::floor((most - side) / 2.0f) - 2.0f); };  // on each side of it
        const float across = room(w), down = room(h + rise);
        border = std::min(pad, std::floor(std::min(across, down) / 2.0f));
        const float x = std::min(around, across - border), y = std::min(around, down - border);
        const D2D1_RECT_F seen = D2D1::RectF(-placed.x - x, -placed.y - y - rise, w - placed.x + x, h - placed.y + y);
        const D2D1_RECT_F cut = D2D1::RectF(std::max(ink.left, seen.left), std::max(ink.top, seen.top), std::min(ink.right, seen.right),
                                            std::min(ink.bottom, seen.bottom));
        if (cut.right > cut.left && cut.bottom > cut.top) ink = cut;
    }
    const float offsetX = std::round(border - ink.left), offsetY = std::round(border - ink.top);
    // What the panel covers may have come out as no number, or as larger than any bitmap is: neither is made a
    // whole number of pixels, and the panel is then not drawn.
    const float wide = std::ceil(ink.right - ink.left + 2 * border), tall = std::ceil(ink.bottom - ink.top + 2 * border);
    if (!(wide >= 1.0f && wide <= 65536.0f && tall >= 1.0f && tall <= 65536.0f)) return false;
    const D2D1_SIZE_U size = D2D1::SizeU((UINT32)wide, (UINT32)tall);
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc_->CreateBitmap(size, nullptr, 0, &props, &built.text))) return false;
    const D2D1_MATRIX_3X2_F base = D2D1::Matrix3x2F::Translation(offsetX, offsetY);
    auto image = [this](const std::wstring &asset, float scale) { return Drawn(asset, scale); };
    auto own = [this](const std::wstring &asset) { return NaturalSize(asset); };
    auto frames = [this](const std::wstring &asset) { return FrameCount(asset); };
    BoxPaint paint(dc_.Get(), factory_.Get(), *layout, base, image, own, frames);
    for (const Item *c : cuts) {
        BoxPaint::Cut cut;
        cut.box = c->box;
        const auto moves = motion_[index].find(c->box->live.key);
        cut.unsnapped = moves != motion_[index].end() && (moves->second & kMovesSpin);
        paint.cuts.push_back(cut);
    }
    paint.fresh = [&]() -> ComPtr<ID2D1Bitmap1> {
        ComPtr<ID2D1Bitmap1> bitmap;
        return SUCCEEDED(dc_->CreateBitmap(size, nullptr, 0, &props, &bitmap)) ? bitmap : nullptr;
    };
    // What lies below the top box's content -- a plate or a glow behind the words -- is a layer of
    // its own, under the ready-made shadows rather than casting them, as format 1's backdrop is.
    const bool split = std::any_of(laid->children.begin(), laid->children.end(), [](const auto &c) { return BoxPaint::Tier(*c) == 0; });
    if (split && FAILED(dc_->CreateBitmap(size, nullptr, 0, &props, &built.under))) return false;
    for (int pass = split ? 1 : 0; pass <= (split ? 2 : 0); ++pass) {
        dc_->SetTarget(pass == 1 ? built.under.Get() : built.text.Get());
        dc_->BeginDraw();
        dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
        paint.Pass(pass);
        paint.Paint(*laid, turn, 1.0f);
        dc_->SetTransform(D2D1::IdentityMatrix());
        const HRESULT hr = dc_->EndDraw();
        dc_->SetTarget(nullptr);
        if (FAILED(hr)) return false;
    }
    // Each element drawn apart, in the order it was painted, with how to move it from where it was
    // painted to where it is drawn: back from its pose at rest, then on through the one it has.
    if (!apart.empty()) {
        if (!paint.CutsClean() || paint.cutOrder.size() != paint.cuts.size()) return *refused = true, false;
        for (const size_t k : paint.cutOrder) {
            const BoxPaint::Cut &c = paint.cuts[k];
            Built::Apart a;
            a.key = c.box->live.key;
            a.image = c.image;
            if (c.used) a.above = c.above;
            a.rect = c.rect;
            a.em = u.em;
            a.width = w;
            a.height = h;
            a.parent = c.parent;
            const D2D1_MATRIX_3X2_F there = BoxTransform(c.rect, c.box->style, u) * c.parent;
            D2D1::Matrix3x2F undo = *D2D1::Matrix3x2F::ReinterpretBaseType(&there);
            if (!undo.Invert()) return *refused = true, false;
            a.undo = undo;
            built.apart.push_back(std::move(a));
        }
        built.apartKeys = apart;
    }

    // The bitmap's top left: where the panel's origin lands, less where that origin is in the bitmap.
    built.at = D2D1::Point2F(placed.x - offsetX, placed.y - offsetY);
    built.px = u.em;
    const D2D1_POINT_2F o = D2D1::Point2F(built.at.x + offsetX, built.at.y + offsetY);
    const std::wstring pk = L"p" + std::to_wstring(panel.part > 0 ? panel.part : (int)index + 1);
    Bound whole{pk, D2D1::RectF(o.x + covers.left, o.y + covers.top, o.x + covers.right, o.y + covers.bottom)};
    // A turned box is said as one turned about its own middle, which is the same box moved to where
    // the middle goes when it turns about its anchor's point (SkinView::Bound::frame).
    const D2D1_POINT_2F middle = D2D1::Point2F((box.left + box.right) / 2.0f, (box.top + box.bottom) / 2.0f);
    const D2D1_POINT_2F moved = Through(turn, middle);
    const float mx = moved.x - middle.x, my = moved.y - middle.y;
    whole.frame = D2D1::RectF(o.x + box.left + mx, o.y + box.top + my, o.x + box.right + mx, o.y + box.bottom + my);
    whole.rotate = panel.rotate;
    // The points of that box an anchor holds, as if it were not turned: turned about its middle, the
    // one of its own anchor is where the anchor puts it.
    whole.holds = true;
    for (int c = 0; c < 3; ++c) {
        whole.holdX[c] = c == 0 ? whole.frame.left : c == 1 ? (whole.frame.left + whole.frame.right) / 2.0f : whole.frame.right;
        whole.holdY[c] = c == 0 ? whole.frame.top : c == 1 ? (whole.frame.top + whole.frame.bottom) / 2.0f : whole.frame.bottom;
    }
    // Its backdrop turns with it, about the same point where it is drawn.
    if (panel.rotate != 0.0f) built.turn = D2D1::Matrix3x2F::Rotation(panel.rotate, D2D1::Point2F(o.x + holdX, o.y + holdY));
    built.bounds.push_back(whole);
    // Where it can be pressed and dragged, in the target's pixels.
    for (const auto &p : paint.found.presses)
        if (p.button >= 0 && (size_t)p.button < drawn_.buttons.size())
            built.regions.push_back({drawn_.buttons[p.button],
                                     D2D1::RectF(built.at.x + p.rect.left, built.at.y + p.rect.top, built.at.x + p.rect.right, built.at.y + p.rect.bottom)});
    for (const auto &sl : paint.found.slides) {
        if (sl.button < 0 || (size_t)sl.button >= drawn_.buttons.size()) continue;
        Region r;
        r.button = drawn_.buttons[sl.button];
        r.rect = D2D1::RectF(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (const D2D1_POINT_2F &c : sl.corners)
            r.rect = D2D1::RectF(std::min(r.rect.left, built.at.x + c.x), std::min(r.rect.top, built.at.y + c.y),
                                 std::max(r.rect.right, built.at.x + c.x), std::max(r.rect.bottom, built.at.y + c.y));
        r.from = D2D1::Point2F(built.at.x + sl.from.x, built.at.y + sl.from.y);
        r.to = D2D1::Point2F(built.at.x + sl.to.x, built.at.y + sl.to.y);
        built.regions.push_back(std::move(r));
    }
    // What moves on its own: spectra (each spectra_'s by its place among the panel's, counted in
    // the order the boxes are written), scrolling words, animated images.
    std::map<const skin::Box *, size_t> order;
    std::function<void(const skin::Box &)> count = [&](const skin::Box &b) {
        for (const skin::Box &c : b.children) {
            if (c.tag == L"spectrum" && c.item) order.emplace(&c, order.size());
            count(c);
        }
    };
    count(root);
    for (const auto &sp : paint.found.spectra) {
        const auto at = order.find(sp.source);
        if (at == order.end()) continue;
        Built::Spectrum place;
        place.audio = spectra_.size();
        for (size_t k = 0; k < spectra_.size(); ++k)
            if (spectra_[k].panel == index && spectra_[k].line == kBoxLine && spectra_[k].text == at->second) place.audio = k;
        place.line = kBoxLine;
        place.text = at->second;
        place.box = sp.box;
        place.world = sp.world;
        place.own = sp.text;
        if (sp.source) place.glows = sp.source->glows;
        if (place.audio < spectra_.size() && Brushes(place, sp.text)) built.spectra.push_back(std::move(place));
    }
    for (const auto &mv : paint.found.movies) {
        Built::Movie movie;
        movie.box = mv.box;
        movie.asset = mv.text.value;
        movie.text = mv.text;
        movie.world = mv.world;
        built.movies.push_back(std::move(movie));
    }
    for (const auto &t : paint.found.tickers) {
        Built::Ticker ticker;
        ticker.box = t.box;
        ticker.layout = t.layout;
        ticker.width = t.width;
        ticker.speed = t.speed;
        ticker.paint = t.paint;
        ticker.clip = t.clip;
        ticker.keep = tree;
        built.tickers.push_back(std::move(ticker));
    }
    for (const auto &g : paint.found.glasses) {
        Built::Glass glass;
        glass.area = g.area;
        glass.turn = g.world * D2D1::Matrix3x2F::Translation(built.at.x, built.at.y);
        glass.filters = g.filters;
        glass.lens = g.lens;
        built.glasses.push_back(std::move(glass));
    }
    if ((!built.spectra.empty() || !built.tickers.empty() || !built.movies.empty()) &&
        FAILED(dc_->CreateBitmap(size, nullptr, 0, &props, &built.live))) {
        built.spectra.clear();
        built.tickers.clear();
        built.movies.clear();
        built.live.Reset();
    }
    if (std::any_of(built.spectra.begin(), built.spectra.end(), [](const Built::Spectrum &s) { return !s.glows.empty(); }))
        dc_->CreateBitmap(size, nullptr, 0, &props, &built.light);
    for (const auto &c : laid->children)
        if (c->box && c->box->mirrors) built.mirrored = D2D1::RectF(o.x + c->rect.left, o.y + c->rect.top, o.x + c->rect.right, o.y + c->rect.bottom);
    // The panel's own ready-made backdrop, behind the root's box.
    Backdrop(built, panel, o.x + box.left, o.y + box.top, o.x + box.right, o.y + box.bottom, u.em);
    return true;
}

// --- motion ---------------------------------------------------------------------------------------

namespace {

bool Fills(css::Animation::Fill fill, bool forwards) {
    return fill == css::Animation::Fill::Both || fill == (forwards ? css::Animation::Fill::Forwards : css::Animation::Fill::Backwards);
}

// How far through its keyframes a CSS animation is `t` seconds after it began (0..1, its
// direction applied), as CSS Animations computes it; false while it has no effect: before its
// delay and after its end, unless its fill holds it.
bool Progress(const css::Animation &a, double t, double *p) {
    const double duration = std::max(0.0f, a.duration), iterations = std::max(0.0f, a.iterations);
    const double elapsed = t - a.delay;
    double iteration = 0.0, progress = 0.0;
    if (elapsed < 0.0) {
        if (!Fills(a.fill, false)) return false;
    } else if (duration <= 0.0 || (std::isfinite(iterations) && elapsed >= duration * iterations)) {
        if (!Fills(a.fill, true)) return false;
        // The end of its last iteration.
        if (!std::isfinite(iterations)) {
            progress = 1.0;
        } else if (iterations > 0.0) {
            const double whole = std::floor(iterations);
            progress = iterations - whole;
            iteration = whole;
            if (progress == 0.0) progress = 1.0, iteration = whole - 1.0;
        }
    } else {
        const double x = elapsed / duration;
        iteration = std::floor(x);
        progress = x - iteration;
    }
    const bool odd = std::fmod(iteration, 2.0) == 1.0;
    using D = css::Animation::Direction;
    if (a.direction == D::Reverse || (a.direction == D::Alternate && odd) || (a.direction == D::AlternateReverse && !odd)) progress = 1.0 - progress;
    *p = progress;
    return true;
}

// The properties an animation sets, `p` of the way through its keyframes, into `style`.
void Keyframes(const skin::BoxAnimation &a, double p, css::Style *style) {
    const std::vector<skin::BoxKeyframe> &f = a.frames;
    if (f.size() < 2) return;
    size_t i = 0;
    while (i + 2 < f.size() && p > f[i + 1].offset) ++i;
    const float span = f[i + 1].offset - f[i].offset;
    const float local = span > 0.0f ? std::clamp((float)(p - f[i].offset) / span, 0.0f, 1.0f) : 1.0f;
    const float k = f[i].timing.At(local);
    for (const std::wstring &property : a.properties) css::Blend(property, f[i].style, f[i + 1].style, k, style);
}

// Whether a CSS animation started `t` seconds ago still has to go.
bool StillGoing(const css::Animation &a, double t) {
    if (a.paused) return false;
    if (!std::isfinite(a.iterations)) return a.duration > 0.0f;
    return t < a.delay + (double)std::max(0.0f, a.duration) * std::max(0.0f, a.iterations);
}

}  // namespace

void SkinView::StartTransitions(const skin::Resolved &next, double now) {
    for (const skin::Panel &p : next.panels) {
        if (!p.root) continue;
        auto same = [&](const skin::Panel &x) { return x.root && !p.live.key.empty() && x.live.key == p.live.key; };
        const auto base = std::find_if(skin_.panels.begin(), skin_.panels.end(), same);
        const auto shown = std::find_if(drawn_.panels.begin(), drawn_.panels.end(), same);
        if (base == skin_.panels.end() || shown == drawn_.panels.end()) continue;
        // What each box's style was (to see what changed) and how it is drawn now (where a
        // transition starts from, whatever motion it is in the middle of).
        std::map<std::wstring, const skin::Box *> before, drawn;
        Keyed(*base->root, &before);
        Keyed(*shown->root, &drawn);
        std::function<void(const skin::Box &)> visit = [&](const skin::Box &b) {
            if (b.kind != skin::Box::Kind::Element) return;
            for (const skin::Box &c : b.children) visit(c);
            const auto was = before.find(b.live.key);
            const auto at = drawn.find(b.live.key);
            if (b.live.key.empty() || was == before.end() || at == drawn.end()) return;
            const std::vector<css::Transition> transitions = b.style.Transitions();
            if (std::none_of(transitions.begin(), transitions.end(), [](const css::Transition &t) { return t.duration > 0.0f; })) return;
            for (const css::Transition &t : transitions) {
                if (t.duration <= 0.0f) continue;
                const std::vector<std::wstring> one{t.property};
                const std::vector<std::wstring> &names = t.property == L"all" ? css::AnimatableLonghands() : one;
                for (const std::wstring &name : names) {
                    if (!css::IsAnimatable(name)) continue;
                    const std::wstring id = b.live.key + L"|" + name;
                    const auto running = transitions_.find(id);
                    if (running != transitions_.end() && css::SameValue(name, running->second.to, b.style)) continue;  // on its way there
                    if (css::SameValue(name, was->second->style, b.style)) continue;  // unchanged
                    if (running == transitions_.end() && transitions_.size() >= kMaxTransitions) continue;
                    Running r;
                    r.from = at->second->style;
                    r.to = b.style;
                    r.start = now;
                    r.duration = t.duration;
                    r.delay = t.delay;
                    r.timing = t.timing;
                    transitions_[id] = std::move(r);
                }
            }
        };
        visit(*p.root);
    }
}

void SkinView::AnimateBoxes(skin::Panel &panel, double now, bool *gone, std::map<std::wstring, unsigned> *moved) {
    // Nothing to do for a panel none of whose boxes is in motion now: its boxes stay skin_'s.
    std::function<bool(const skin::Box &)> moving = [&](const skin::Box &b) {
        if (b.kind != skin::Box::Kind::Element) return false;
        const skin::Live &l = b.live;
        if (!b.animations.empty() || !l.motions.empty() || l.leaving >= 0.0 || arrived_.count(l.key)) return true;
        if (!l.key.empty()) {
            const auto t = transitions_.lower_bound(l.key + L"|");
            if (t != transitions_.end() && t->first.compare(0, l.key.size() + 1, l.key + L"|") == 0) return true;
        }
        return std::any_of(b.children.begin(), b.children.end(), moving);
    };
    if (!moving(*panel.root)) return;
    skin::Box root = *panel.root;
    // `before`: the style an element's parent had before its motion; `touched`: the inherited
    // properties its motion changed, which follow into what took them from it.
    std::function<void(skin::Box &, const css::Style *, const css::Style *, const std::vector<std::wstring> &, bool)> move =
        [&](skin::Box &b, const css::Style *parentBefore, const css::Style *parentAfter, const std::vector<std::wstring> &inherited, bool top) {
            std::optional<css::Style> before;
            std::vector<std::wstring> touched;
            auto keep = [&]() {
                if (!before) before = b.style;
            };
            // What it inherited from a parent in motion moves with it.
            for (const std::wstring &property : inherited)
                if (css::SameValue(property, b.style, *parentBefore)) {
                    keep();
                    css::Blend(property, *parentAfter, *parentAfter, 0.0f, &b.style);
                    touched.push_back(property);
                }
            const std::wstring &key = b.live.key;
            // Its CSS animations, then its transitions over them, as the cascade has it.
            for (const skin::BoxAnimation &a : b.animations) {
                const auto played = played_.find(key + L"|@" + a.animation.name);
                if (played == played_.end()) continue;
                Played &at = played->second;
                if (a.animation.paused && at.paused < 0.0) at.paused = now;
                if (!a.animation.paused && at.paused >= 0.0) at.start += now - at.paused, at.paused = -1.0;
                double p = 0.0;
                if (!Progress(a.animation, (at.paused >= 0.0 ? at.paused : now) - at.start, &p)) continue;
                keep();
                Keyframes(a, p, &b.style);
                touched.insert(touched.end(), a.properties.begin(), a.properties.end());
            }
            if (!key.empty()) {
                const std::wstring prefix = key + L"|";
                for (auto t = transitions_.lower_bound(prefix); t != transitions_.end() && t->first.compare(0, prefix.size(), prefix) == 0;) {
                    const Running &r = t->second;
                    const double k = (now - r.start - r.delay) / std::max(1e-3, (double)r.duration);
                    if (k >= 1.0) {
                        t = transitions_.erase(t);
                        continue;
                    }
                    const std::wstring property = t->first.substr(prefix.size());
                    keep();
                    css::Blend(property, r.from, r.to, k <= 0.0 ? 0.0f : r.timing.At((float)k), &b.style);
                    touched.push_back(property);
                    ++t;
                }
            }
            // Its way in or out; the root's is the panel's, which comes in and goes out whole.
            double k = 1.0;
            skin::Enter kind = skin::Enter::None;
            unsigned moves = 0;
            if (!top && Transit(b.live, now, &k, &kind, gone)) {
                keep();
                moves |= kMovesFade | (kind == skin::Enter::Fade ? 0u : kMovesTurn);
                const float eased = 1.0f - (float)((1.0 - k) * (1.0 - k) * (1.0 - k));
                b.style.opacity *= (float)(k * k * (3.0 - 2.0 * k));
                if (kind == skin::Enter::Rise) {
                    if (!b.style.translate) b.style.translate = std::make_pair(Length{}, Length{});
                    b.style.translate->second.rem += (1.0f - eased) * 0.35f;
                }
                if (kind == skin::Enter::Zoom) {
                    const float z = 0.9f + 0.1f * eased;
                    if (!b.style.scale) b.style.scale = std::make_pair(1.0f, 1.0f);
                    b.style.scale->first *= z;
                    b.style.scale->second *= z;
                }
            }
            // A number written as its words, easing toward each new value.
            const auto counting = std::find_if(b.live.motions.begin(), b.live.motions.end(), [](const skin::Motion &m) { return m.attribute == L"#"; });
            for (size_t i = 0; i < b.children.size(); ++i) {
                skin::Box &c = b.children[i];
                if (c.kind != skin::Box::Kind::Text || !c.counts || counting == b.live.motions.end() || key.empty()) continue;
                double v = c.number;
                const std::wstring id = key + L"|#" + std::to_wstring(i);
                EaseTo(id, *counting, now, &v, 1);
                wchar_t written[64];
                swprintf(written, 64, L"%.*f", c.decimals, v);
                c.text = written;
                if (c.text == L"-0") c.text = L"0";
                if (!eased_[id].settled) moves |= kMovesOther;  // its words change
            }
            // What moves in it: the top box's motion, and what changes its layout, its colours or its
            // words, holds its panel to being built again.
            for (const std::wstring &property : touched)
                moves |= property == L"opacity"                            ? kMovesFade
                         : property == L"rotate" || property == L"transform" ? kMovesTurn | kMovesSpin
                         : Composited(property)                              ? kMovesTurn
                                                                             : kMovesOther;
            if (moves && top) moves |= kMovesOther;
            if (moves && !key.empty()) (*moved)[key] |= moves;
            std::vector<std::wstring> passed;
            for (const std::wstring &property : touched)
                if (css::IsInherited(property) && std::find(passed.begin(), passed.end(), property) == passed.end()) passed.push_back(property);
            for (skin::Box &c : b.children) {
                if (c.kind == skin::Box::Kind::Element) {
                    move(c, before ? &*before : nullptr, &b.style, before ? passed : std::vector<std::wstring>{}, false);
                } else if (before) {
                    c.style = b.style;  // words and breaks have their element's style
                }
            }
        };
    move(root, nullptr, nullptr, {}, true);
    panel.root = std::make_shared<const skin::Box>(std::move(root));
}

bool SkinView::BoxesPlaying(double now) const {
    if (!transitions_.empty()) return true;
    bool playing = false;
    std::function<void(const skin::Box &)> visit = [&](const skin::Box &b) {
        if (playing || b.kind != skin::Box::Kind::Element) return;
        for (const skin::BoxAnimation &a : b.animations) {
            const auto played = played_.find(b.live.key + L"|@" + a.animation.name);
            if (played != played_.end() && StillGoing(a.animation, now - played->second.start)) playing = true;
        }
        for (const skin::Box &c : b.children) visit(c);
    };
    for (const skin::Panel &p : skin_.panels)
        if (p.root) visit(*p.root);
    return playing;
}

void SkinView::CarryBoxes(const skin::Panel &old, skin::Panel *next, double now, const std::set<std::wstring> &after) const {
    // What went out of `next` and goes out with a transition stays, going out, where it was.
    auto carried = [&](const skin::Live &l) {
        if (l.key.empty() || after.count(l.key)) return false;
        if (l.leaving >= 0.0) return now < l.leaving + l.out.delay + l.out.duration;
        return l.out.kind != skin::Enter::None;
    };
    std::function<bool(const skin::Box &, skin::Box &)> into = [&](const skin::Box &was, skin::Box &is) {
        bool changed = false;
        for (size_t i = 0; i < was.children.size(); ++i) {
            const skin::Box &o = was.children[i];
            if (o.kind != skin::Box::Kind::Element) continue;
            if (carried(o.live)) {
                skin::Box going = o;
                if (going.live.leaving < 0.0) going.live.leaving = now;
                is.children.insert(is.children.begin() + (ptrdiff_t)std::min(i, is.children.size()), std::move(going));
                changed = true;
                continue;
            }
            const auto same = std::find_if(is.children.begin(), is.children.end(), [&](const skin::Box &x) {
                return x.kind == skin::Box::Kind::Element && !o.live.key.empty() && x.live.key == o.live.key;
            });
            if (same != is.children.end()) changed = into(o, *same) || changed;
        }
        return changed;
    };
    skin::Box root = *next->root;
    if (into(*old.root, root)) next->root = std::make_shared<const skin::Box>(std::move(root));
}

void SkinView::PruneBoxes(skin::Panel &panel, double now) {
    auto over = [&](const skin::Box &b) {
        return b.kind == skin::Box::Kind::Element && b.live.leaving >= 0.0 && now >= b.live.leaving + b.live.out.delay + b.live.out.duration;
    };
    std::function<bool(skin::Box &)> prune = [&](skin::Box &b) {
        const size_t before = b.children.size();
        b.children.erase(std::remove_if(b.children.begin(), b.children.end(), over), b.children.end());
        bool changed = b.children.size() != before;
        for (skin::Box &c : b.children) changed = prune(c) || changed;
        return changed;
    };
    skin::Box root = *panel.root;
    if (prune(root)) panel.root = std::make_shared<const skin::Box>(std::move(root));
}

bool SkinView::Poses(const Built &b, const skin::Panel &panel, std::vector<float> *poses) const {
    poses->clear();
    if (!panel.root) return false;
    std::map<std::wstring, const skin::Box *> drawn;
    Keyed(*panel.root, &drawn);
    for (const Built::Apart &a : b.apart) {
        const auto it = drawn.find(a.key);
        if (it == drawn.end()) return false;
        Units u;
        u.em = a.em;
        u.width = a.width;
        u.height = a.height;
        D2D1_MATRIX_3X2_F m = a.undo * BoxTransform(a.rect, it->second->style, u) * a.parent;
        // Back at rest it is drawn exactly where it was painted, not a rounding error away.
        if (std::fabs(m._11 - 1.0f) < 1e-4f && std::fabs(m._12) < 1e-4f && std::fabs(m._21) < 1e-4f && std::fabs(m._22 - 1.0f) < 1e-4f &&
            std::fabs(m._31) < 1e-3f && std::fabs(m._32) < 1e-3f)
            m = D2D1::IdentityMatrix();
        poses->insert(poses->end(), {m._11, m._12, m._21, m._22, m._31, m._32, it->second->style.opacity});
    }
    return true;
}

}  // namespace animelogon
