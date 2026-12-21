// The properties the style module takes (css.h): for each, how its value is read into a Style,
// whether it is inherited and whether it can be animated. Shorthands read into all their longhands.
#include <algorithm>
#include <cmath>
#include <cwctype>

#include "css_internal.h"

namespace animelogon::css::detail {

namespace {

// What a length property takes besides a length.
enum : unsigned {
    kPercent = 1,    // percentages
    kNegative = 2,   // negative values
    kAuto = 4,       // auto
    kNone = 8,       // none
    kContent = 16,   // min-content, max-content, fit-content
    kNormal = 32,    // normal
};

bool ReadLength(Values &v, Length *out, unsigned flags) {
    if ((flags & kAuto) && v.Keyword(L"auto")) return *out = Length::Auto(), true;
    if ((flags & kNone) && v.Keyword(L"none")) return *out = Length{Length::Kind::None}, true;
    if ((flags & kNormal) && v.Keyword(L"normal")) return *out = Length{Length::Kind::Normal}, true;
    if (flags & kContent) {
        if (v.Keyword(L"min-content")) return *out = Length{Length::Kind::MinContent}, true;
        if (v.Keyword(L"max-content")) return *out = Length{Length::Kind::MaxContent}, true;
        if (v.Keyword(L"fit-content")) return *out = Length{Length::Kind::FitContent}, true;
    }
    return v.LengthValue(out, flags & kPercent, flags & kNegative);
}

template <Length Style::*F, unsigned Flags>
bool ApplyLength(Style &s, Values &v) {
    return ReadLength(v, &(s.*F), Flags) && v.End();
}

template <Length (Style::*A)[4], int I, unsigned Flags>
bool ApplyEdge(Style &s, Values &v) {
    return ReadLength(v, &(s.*A)[I], Flags) && v.End();
}

template <class T, T Style::*F>
void Copy(Style &to, const Style &from) {
    to.*F = from.*F;
}

template <class T, size_t N, T (Style::*A)[N], int I>
void CopyAt(Style &to, const Style &from) {
    (to.*A)[I] = (from.*A)[I];
}

template <class T, size_t N, T (Style::*A)[N]>
void CopyAll(Style &to, const Style &from) {
    for (size_t i = 0; i < N; ++i) (to.*A)[i] = (from.*A)[i];
}

// One to four values for top, right, bottom and left, as margin and padding take them.
template <class T, class F>
bool Four(Values &v, T (&out)[4], F read) {
    T values[4];
    int n = 0;
    while (n < 4 && !v.AtEnd()) {
        if (!read(&values[n])) return false;
        ++n;
    }
    if (n == 0) return v.Fail(L"a value is missing");
    if (!v.AtEnd()) return v.Fail(L"this takes one to four values");
    out[0] = values[0];
    out[1] = n > 1 ? values[1] : values[0];
    out[2] = n > 2 ? values[2] : values[0];
    out[3] = n > 3 ? values[3] : out[1];
    return true;
}

template <Length (Style::*A)[4], unsigned Flags>
bool ApplyFour(Style &s, Values &v) {
    Length l[4];
    if (!Four(v, l, [&](Length *out) { return ReadLength(v, out, Flags); })) return false;
    for (int i = 0; i < 4; ++i) (s.*A)[i] = l[i];
    return true;
}

// margin-inline, padding-block and the like: the two edges of one direction, writing left to
// right and top to bottom.
template <Length (Style::*A)[4], int First, int Second, unsigned Flags>
bool ApplyPair(Style &s, Values &v) {
    Length a, b;
    if (!ReadLength(v, &a, Flags)) return false;
    b = a;
    if (!v.AtEnd() && !ReadLength(v, &b, Flags)) return false;
    if (!v.End()) return false;
    (s.*A)[First] = a;
    (s.*A)[Second] = b;
    return true;
}

template <Length (Style::*A)[4], int First, int Second>
void CopyPair(Style &to, const Style &from) {
    (to.*A)[First] = (from.*A)[First];
    (to.*A)[Second] = (from.*A)[Second];
}

// A keyword property: the index of the word written, as the field's enum.
template <class E, E Style::*F, size_t N>
bool Enum(Style &s, Values &v, const wchar_t *const (&words)[N], const E (&values)[N]) {
    int i = 0;
    if (!v.OneOf(words, &i)) {
        std::wstring list;
        for (size_t k = 0; k < N; ++k) list += (k ? (k + 1 == N ? L" or " : L", ") : L"") + std::wstring(words[k]);
        return v.Fail(L"this is " + list);
    }
    s.*F = values[i];
    return v.End();
}

bool BorderWidth(Values &v, Length *out) {
    if (v.Keyword(L"thin")) return *out = Length::Rem(1.0f / 16), true;
    if (v.Keyword(L"medium")) return *out = Length::Rem(3.0f / 16), true;
    if (v.Keyword(L"thick")) return *out = Length::Rem(5.0f / 16), true;
    return v.LengthValue(out, false, false);
}

bool BorderStyleOf(Values &v, BorderStyle *out) {
    static const wchar_t *const kWords[] = {L"none", L"hidden", L"solid", L"dashed", L"dotted"};
    static const BorderStyle kValues[] = {BorderStyle::None, BorderStyle::Hidden, BorderStyle::Solid, BorderStyle::Dashed, BorderStyle::Dotted};
    int i = 0;
    if (v.OneOf(kWords, &i)) return *out = kValues[i], true;
    if (v.Keyword(L"double") || v.Keyword(L"groove") || v.Keyword(L"ridge") || v.Keyword(L"inset") || v.Keyword(L"outset"))
        return v.Fail(L"this border style is not supported: use solid, dashed or dotted");
    return false;
}

// A border shorthand's parts: width, style and colour, in any order, each at most once. What is
// left out goes back to its initial value.
bool BorderParts(Values &v, Length *width, BorderStyle *style, Color *color, bool *current) {
    *width = Length::Rem(3.0f / 16);
    *style = BorderStyle::None;
    *color = Color{};
    *current = true;
    bool w = false, s = false, c = false;
    while (!v.AtEnd()) {
        const size_t save = v.pos();
        if (!w && BorderWidth(v, width)) {
            w = true;
            continue;
        }
        v.Seek(save);
        if (!s && BorderStyleOf(v, style)) {
            s = true;
            continue;
        }
        if (!v.why().empty()) return false;
        v.Seek(save);
        if (!c && v.ColorValue(color, current)) {
            c = true;
            continue;
        }
        return v.Fail(L"a border is a width, a style and a colour");
    }
    return w || s || c || v.Fail(L"a border needs a value");
}

template <int I>
bool ApplyBorderSide(Style &s, Values &v) {
    Length width;
    BorderStyle style;
    Color color;
    bool current;
    if (!BorderParts(v, &width, &style, &color, &current)) return false;
    s.borderWidth[I] = width;
    s.borderStyle[I] = style;
    s.borderColor[I] = color;
    s.borderCurrentColor[I] = current;
    return true;
}

template <int I>
void CopyBorderSide(Style &to, const Style &from) {
    to.borderWidth[I] = from.borderWidth[I];
    to.borderStyle[I] = from.borderStyle[I];
    to.borderColor[I] = from.borderColor[I];
    to.borderCurrentColor[I] = from.borderCurrentColor[I];
}

void CopyBorder(Style &to, const Style &from) {
    CopyBorderSide<0>(to, from);
    CopyBorderSide<1>(to, from);
    CopyBorderSide<2>(to, from);
    CopyBorderSide<3>(to, from);
}

template <int I>
bool ApplyRadius(Style &s, Values &v) {
    Length h, w;
    if (!v.LengthValue(&h, true, false)) return false;
    w = h;
    if (!v.AtEnd() && !v.LengthValue(&w, true, false)) return false;
    if (!v.End()) return false;
    s.radius[I][0] = h;
    s.radius[I][1] = w;
    return true;
}

template <int I>
void CopyRadius(Style &to, const Style &from) {
    to.radius[I][0] = from.radius[I][0];
    to.radius[I][1] = from.radius[I][1];
}

bool ApplyRadii(Style &s, Values &v) {
    Length h[4], w[4];
    auto read = [&](Length (&out)[4]) {
        Length values[4];
        int n = 0;
        while (n < 4) {
            const Token *t = v.Peek();
            if (!t || (t->type == Token::Type::Delim && t->text == L"/")) break;
            if (!v.LengthValue(&values[n], true, false)) return false;
            ++n;
        }
        if (n == 0) return v.Fail(L"border-radius needs a length");
        out[0] = values[0];
        out[1] = n > 1 ? values[1] : values[0];
        out[2] = n > 2 ? values[2] : values[0];
        out[3] = n > 3 ? values[3] : out[1];
        return true;
    };
    if (!read(h)) return false;
    if (v.Slash()) {
        if (!read(w)) return false;
    } else {
        for (int i = 0; i < 4; ++i) w[i] = h[i];
    }
    if (!v.End()) return false;
    for (int i = 0; i < 4; ++i) s.radius[i][0] = h[i], s.radius[i][1] = w[i];
    return true;
}

void CopyRadii(Style &to, const Style &from) {
    for (int i = 0; i < 4; ++i) to.radius[i][0] = from.radius[i][0], to.radius[i][1] = from.radius[i][1];
}

bool OverflowOf(Values &v, Overflow *out) {
    if (v.Keyword(L"visible")) return *out = Overflow::Visible, true;
    if (v.Keyword(L"hidden")) return *out = Overflow::Hidden, true;
    if (v.Keyword(L"clip")) return *out = Overflow::Clip, true;
    if (v.Keyword(L"auto") || v.Keyword(L"scroll")) return v.Fail(L"a lock screen does not scroll: overflow is visible, hidden or clip");
    return v.Fail(L"overflow is visible, hidden or clip");
}

bool AlignOf(Values &v, Align *out, bool autoOk, bool baseline, bool distribute, bool self) {
    if (autoOk && v.Keyword(L"auto")) return *out = Align::Auto, true;
    if (v.Keyword(L"normal")) return *out = Align::Normal, true;
    if (v.Keyword(L"stretch")) return *out = Align::Stretch, true;
    if (v.Keyword(L"flex-start") || v.Keyword(L"start") || (self && (v.Keyword(L"self-start"))) || v.Keyword(L"left"))
        return *out = Align::Start, true;
    if (v.Keyword(L"flex-end") || v.Keyword(L"end") || (self && v.Keyword(L"self-end")) || v.Keyword(L"right")) return *out = Align::End, true;
    if (v.Keyword(L"center")) return *out = Align::Center, true;
    if (baseline) {
        if (v.Keyword(L"baseline")) return *out = Align::Baseline, true;
        if (v.Keyword(L"first")) return v.Keyword(L"baseline") ? (*out = Align::Baseline, true) : v.Fail(L"first baseline");
        if (v.Keyword(L"last")) return v.Keyword(L"baseline") ? (*out = Align::LastBaseline, true) : v.Fail(L"last baseline");
    }
    if (distribute) {
        if (v.Keyword(L"space-between")) return *out = Align::SpaceBetween, true;
        if (v.Keyword(L"space-around")) return *out = Align::SpaceAround, true;
        if (v.Keyword(L"space-evenly")) return *out = Align::SpaceEvenly, true;
    }
    return v.Fail(L"this alignment is not one CSS gives here");
}

bool Gap(Values &v, Length *out) { return ReadLength(v, out, kPercent | kNormal) && (out->kind != Length::Kind::Value || out->rem >= 0 || v.Fail(L"a gap cannot be negative")); }

// font-size keywords as CSS scales them from medium, which is 1rem here. em and percentages are
// of the parent's font size, whatever the element's own already is.
bool FontSize(Values &outer, Length *out) {
    static const wchar_t *const kWords[] = {L"xx-small", L"x-small", L"small", L"medium", L"large", L"x-large", L"xx-large", L"xxx-large"};
    static const float kScale[] = {3.0f / 5, 3.0f / 4, 8.0f / 9, 1.0f, 6.0f / 5, 3.0f / 2, 2.0f, 3.0f};
    int i = 0;
    if (outer.OneOf(kWords, &i)) return *out = Length::Rem(kScale[i]), true;
    const bool smaller = outer.Keyword(L"smaller");
    if (smaller || outer.Keyword(L"larger")) {
        const Length scaled = Scaled(outer.context().parentFontSize, smaller ? 1.0f / 1.2f : 1.2f);
        return outer.Kept(scaled) && (*out = scaled, true);
    }
    Context parent = outer.context();
    parent.fontSize = parent.parentFontSize;
    Values v = outer.Rest(parent);
    Length l;
    if (!v.LengthValue(&l, true, false)) return outer.Fail(v.why());
    outer.Seek(v.pos());
    if (l.pct != 0.0f) {
        const float p = l.pct;
        l.pct = 0.0f;
        l = Sum(l, Scaled(parent.parentFontSize, p / 100.0f));
    }
    if (l.HasPercent()) return outer.Fail(L"font-size: calc() with a percentage is not supported");
    if (!outer.Kept(l)) return false;
    *out = l;
    return true;
}

bool FontWeight(Values &v, int *out) {
    const int parent = v.context().parent ? v.context().parent->fontWeight : 400;
    if (v.Keyword(L"normal")) return *out = 400, true;
    if (v.Keyword(L"bold")) return *out = 700, true;
    if (v.Keyword(L"bolder")) return *out = parent < 350 ? 400 : parent < 550 ? 700 : 900, true;
    if (v.Keyword(L"lighter")) return *out = parent < 100 ? parent : parent < 550 ? 100 : parent < 750 ? 400 : 700, true;
    float n = 0;
    if (v.Number(&n)) {
        if (n < 1 || n > 1000) return v.Fail(L"font-weight is from 1 to 1000");
        return *out = (int)std::lround(n), true;
    }
    return v.Fail(L"font-weight is normal, bold, bolder, lighter or a number from 1 to 1000");
}

bool FontStyleOf(Values &v, FontStyle *out) {
    if (v.Keyword(L"normal")) return *out = FontStyle::Normal, true;
    if (v.Keyword(L"italic")) return *out = FontStyle::Italic, true;
    if (v.Keyword(L"oblique")) {
        float deg = 0;
        v.Angle(&deg, false);
        return *out = FontStyle::Oblique, true;
    }
    return false;
}

bool FontFamily(Values &v, std::vector<std::wstring> *out) {
    out->clear();
    return v.List([&] {
        std::wstring name;
        if (v.String(&name)) {
            out->push_back(name);
            return true;
        }
        std::wstring word;
        if (!v.Ident(&word)) return v.Fail(L"a font family is a name or a string");
        name = word;
        while (v.Ident(&word)) name += L" " + word;
        static const wchar_t *const kGeneric[] = {L"serif", L"sans-serif", L"monospace", L"cursive", L"fantasy", L"system-ui",
                                                  L"ui-serif", L"ui-sans-serif", L"ui-monospace", L"ui-rounded", L"emoji", L"math"};
        for (const wchar_t *g : kGeneric)
            if (Same(name, g)) name = g;
        out->push_back(name);
        return true;
    });
}

bool LineHeight(Values &v, Style &s) {
    if (v.Keyword(L"normal")) {
        s.lineHeight = Length{Length::Kind::Normal};
        s.lineHeightNumber = 0.0f;
        return true;
    }
    float n = 0;
    const size_t save = v.pos();
    if (v.Number(&n)) {
        if (n < 0) return v.Fail(L"line-height cannot be negative");
        s.lineHeight = Length{Length::Kind::Normal};
        s.lineHeightNumber = n > 0 ? n : 0.0001f;
        return true;
    }
    v.Seek(save);
    Length l;
    if (!v.LengthValue(&l, true, false)) return false;
    if (l.pct != 0.0f) {
        const float p = l.pct;
        l.pct = 0.0f;
        l = Sum(l, Scaled(v.context().fontSize, p / 100.0f));
        if (!v.Kept(l)) return false;
    }
    s.lineHeight = l;
    s.lineHeightNumber = 0.0f;
    return true;
}

bool Spacing(Values &v, Length *out) {
    if (v.Keyword(L"normal")) return *out = Length{Length::Kind::Normal}, true;
    Length l;
    if (!v.LengthValue(&l, true, true)) return false;
    if (l.pct != 0.0f) {
        const float p = l.pct;
        l.pct = 0.0f;
        l = Sum(l, Scaled(v.context().fontSize, p / 100.0f));
        if (!v.Kept(l)) return false;
    }
    *out = l;
    return true;
}

bool Shadows(Values &v, std::vector<Shadow> *out, bool box) {
    out->clear();
    if (v.Keyword(L"none")) return v.End();
    return v.List([&] {
        Shadow sh;
        if (!v.ShadowValue(&sh, box)) return false;
        out->push_back(sh);
        return true;
    }) && v.End();
}

bool Filters(Values &v, std::vector<Filter> *out) {
    out->clear();
    if (v.Keyword(L"none")) return v.End();
    while (!v.AtEnd()) {
        const Token *t = v.Peek();
        if (t->type != Token::Type::Function) return v.Fail(L"a filter is a function, such as blur(0.2em)");
        const std::wstring name = t->text;
        Filter f;
        // A function of one amount, a number or a percentage; `def` when it is left out.
        auto amount = [&](float def) -> bool {
            v.Next();
            if (v.Peek() && v.Peek()->type == Token::Type::CloseParen) {
                f.amount = def;
                v.Next();
                return true;
            }
            float a = 0;
            if (!v.NumberOrPercent(&a) || a < 0) return v.Fail(name + L"() takes a number or a percentage, not negative");
            f.amount = a;
            const Token *c = v.Next();
            return (c && c->type == Token::Type::CloseParen) || v.Fail(name + L"() takes one value");
        };
        if (Same(name, L"blur")) {
            f.kind = Filter::Kind::Blur;
            v.Next();
            if (v.Peek() && v.Peek()->type != Token::Type::CloseParen && !v.LengthValue(&f.radius, false, false)) return false;
            const Token *c = v.Next();
            if (!c || c->type != Token::Type::CloseParen) return v.Fail(L"blur() takes one length");
        } else if (Same(name, L"brightness")) {
            f.kind = Filter::Kind::Brightness;
            if (!amount(1)) return false;
        } else if (Same(name, L"contrast")) {
            f.kind = Filter::Kind::Contrast;
            if (!amount(1)) return false;
        } else if (Same(name, L"grayscale")) {
            f.kind = Filter::Kind::Grayscale;
            if (!amount(1)) return false;
            f.amount = std::min(f.amount, 1.0f);
        } else if (Same(name, L"invert")) {
            f.kind = Filter::Kind::Invert;
            if (!amount(1)) return false;
            f.amount = std::min(f.amount, 1.0f);
        } else if (Same(name, L"opacity")) {
            f.kind = Filter::Kind::Opacity;
            if (!amount(1)) return false;
            f.amount = std::min(f.amount, 1.0f);
        } else if (Same(name, L"saturate")) {
            f.kind = Filter::Kind::Saturate;
            if (!amount(1)) return false;
        } else if (Same(name, L"sepia")) {
            f.kind = Filter::Kind::Sepia;
            if (!amount(1)) return false;
            f.amount = std::min(f.amount, 1.0f);
        } else if (Same(name, L"hue-rotate")) {
            f.kind = Filter::Kind::HueRotate;
            v.Next();
            float deg = 0;
            if (v.Peek() && v.Peek()->type != Token::Type::CloseParen && !v.Angle(&deg)) return v.Fail(L"hue-rotate() takes an angle");
            f.amount = deg;
            const Token *c = v.Next();
            if (!c || c->type != Token::Type::CloseParen) return v.Fail(L"hue-rotate() takes one angle");
        } else if (Same(name, L"drop-shadow")) {
            f.kind = Filter::Kind::DropShadow;
            v.Next();
            if (!v.ShadowValue(&f.shadow, false)) return false;
            const Token *c = v.Next();
            if (!c || c->type != Token::Type::CloseParen) return v.Fail(L"drop-shadow() takes one shadow");
        } else if (Same(name, L"url")) {
            return v.Fail(L"url() filters are not supported");
        } else {
            return v.Fail(name + L"() is not a filter: blur, brightness, contrast, grayscale, hue-rotate, invert, opacity, saturate, sepia or drop-shadow");
        }
        out->push_back(f);
    }
    return !out->empty() || v.Fail(L"a filter is missing");
}

bool Transforms(Values &v, std::vector<TransformFunction> *out) {
    out->clear();
    if (v.Keyword(L"none")) return v.End();
    while (!v.AtEnd()) {
        const Token *t = v.Next();
        if (t->type != Token::Type::Function) return v.Fail(L"a transform is a function, such as rotate(30deg)");
        const std::wstring name = t->text;
        TransformFunction f;
        auto close = [&]() {
            const Token *c = v.Next();
            return (c && c->type == Token::Type::CloseParen) || v.Fail(name + L"(): ')' is expected");
        };
        // Up to `most` numbers apart by commas, at least `least`; how many were read in `count`.
        int count = 0;
        auto numbers = [&](float *a, int most, int least) {
            count = 0;
            while (count < most) {
                if (count > 0 && !v.Comma()) break;
                if (!v.Number(&a[count])) return v.Fail(name + L"() takes numbers");
                ++count;
            }
            return count >= least || v.Fail(name + L"() takes " + std::to_wstring(least) + L" numbers");
        };
        auto angles = [&](float *a, int most) {
            int n = 0;
            while (n < most) {
                if (n > 0 && !v.Comma()) break;
                if (!v.Angle(&a[n])) return v.Fail(name + L"() takes angles");
                ++n;
            }
            return n >= 1;
        };
        if (Same(name, L"translate") || Same(name, L"translatex") || Same(name, L"translatey")) {
            f.kind = TransformFunction::Kind::Translate;
            if (Same(name, L"translatey")) {
                if (!v.LengthValue(&f.y)) return false;
            } else {
                if (!v.LengthValue(&f.x)) return false;
                if (Same(name, L"translate") && v.Comma() && !v.LengthValue(&f.y)) return false;
            }
        } else if (Same(name, L"scale") || Same(name, L"scalex") || Same(name, L"scaley")) {
            f.kind = TransformFunction::Kind::Scale;
            float a[2] = {1, 1};
            if (Same(name, L"scale")) {
                if (!numbers(a, 2, 1)) return false;
                f.a[0] = a[0];
                f.a[1] = count == 1 ? a[0] : a[1];  // scale(x) scales both ways
            } else {
                if (!numbers(a, 1, 1)) return false;
                f.a[0] = Same(name, L"scalex") ? a[0] : 1;
                f.a[1] = Same(name, L"scaley") ? a[0] : 1;
            }
        } else if (Same(name, L"rotate") || Same(name, L"rotatez")) {
            f.kind = TransformFunction::Kind::Rotate;
            if (!angles(f.a, 1)) return false;
        } else if (Same(name, L"skew") || Same(name, L"skewx") || Same(name, L"skewy")) {
            f.kind = TransformFunction::Kind::Skew;
            float a[2] = {0, 0};
            if (!angles(a, Same(name, L"skew") ? 2 : 1)) return false;
            f.a[0] = Same(name, L"skewy") ? 0 : a[0];
            f.a[1] = Same(name, L"skewy") ? a[0] : a[1];
        } else if (Same(name, L"matrix")) {
            f.kind = TransformFunction::Kind::Matrix;
            if (!numbers(f.a, 6, 6)) return false;
        } else if (Same(name, L"matrix3d") || Same(name, L"translate3d") || Same(name, L"translatez") || Same(name, L"scale3d") ||
                   Same(name, L"scalez") || Same(name, L"rotate3d") || Same(name, L"rotatex") || Same(name, L"rotatey") ||
                   Same(name, L"perspective")) {
            return v.Fail(L"3D transforms are not supported");
        } else {
            return v.Fail(name + L"() is not a transform function");
        }
        if (!close()) return false;
        out->push_back(f);
    }
    return !out->empty() || v.Fail(L"a transform is missing");
}

bool PaintOf(Values &v, Paint *out) {
    if (v.Keyword(L"none")) return *out = Paint{}, true;
    const Token *t = v.Peek();
    if (t && t->type == Token::Type::Function && Same(t->text, L"url")) {
        v.Next();
        std::wstring address;
        if (!v.String(&address) || address.size() < 2 || address[0] != L'#') return v.Fail(L"url() names a gradient by its id: url(#shine)");
        const Token *c = v.Next();
        if (!c || c->type != Token::Type::CloseParen) return v.Fail(L"url(#id) takes one id");
        out->kind = Paint::Kind::Url;
        out->url = address.substr(1);
        return true;
    }
    bool current = false;
    Color c;
    if (!v.ColorValue(&c, &current)) return false;
    out->kind = current ? Paint::Kind::CurrentColor : Paint::Kind::Color;
    out->color = c;
    return true;
}

// stroke-width and the dashes: numbers in the SVG's own units (px too, which are the same there).
bool UserLength(Values &v, float *out) {
    const Token *t = v.Peek();
    if (!t) return false;
    if (t->type == Token::Type::Number) {
        *out = (float)t->number;
        v.Next();
        return true;
    }
    if (t->type == Token::Type::Dimension && Same(t->text, L"px")) {
        *out = (float)t->number;
        v.Next();
        return true;
    }
    return v.Fail(L"an SVG length is a number of its own units");
}

bool TextEdgeOf(Values &v, TextEdge *over, TextEdge *under) {
    if (v.Keyword(L"auto")) return *over = *under = TextEdge::Auto, true;
    if (v.Keyword(L"text")) *over = TextEdge::Text;
    else if (v.Keyword(L"cap")) *over = TextEdge::Cap;
    else if (v.Keyword(L"ex")) *over = TextEdge::Ex;
    else if (v.Keyword(L"ideographic")) *over = TextEdge::Ideographic;
    else if (v.Keyword(L"ideographic-ink")) *over = TextEdge::IdeographicInk;
    else return false;
    if (v.Keyword(L"text")) *under = TextEdge::Text;
    else if (v.Keyword(L"alphabetic")) *under = TextEdge::Alphabetic;
    else if (v.Keyword(L"ideographic")) *under = TextEdge::Ideographic;
    else if (v.Keyword(L"ideographic-ink")) *under = TextEdge::IdeographicInk;
    else *under = *over == TextEdge::Cap || *over == TextEdge::Ex ? TextEdge::Text : *over;
    return true;
}

bool TextBoxTrimOf(Values &v, TextBoxTrim *out) {
    if (v.Keyword(L"none")) return *out = TextBoxTrim::None, true;
    if (v.Keyword(L"trim-start")) return *out = TextBoxTrim::Start, true;
    if (v.Keyword(L"trim-end")) return *out = TextBoxTrim::End, true;
    if (v.Keyword(L"trim-both")) return *out = TextBoxTrim::Both, true;
    return false;
}

bool DecorationLine(Values &v, Style &s) {
    s.underline = s.overline = s.lineThrough = false;
    if (v.Keyword(L"none")) return true;
    bool any = false;
    while (true) {
        if (!s.underline && v.Keyword(L"underline")) s.underline = any = true;
        else if (!s.overline && v.Keyword(L"overline")) s.overline = any = true;
        else if (!s.lineThrough && v.Keyword(L"line-through")) s.lineThrough = any = true;
        else if (v.Keyword(L"blink")) return v.Fail(L"blink is not supported");
        else break;
    }
    return any;
}

bool DecorationStyle(Values &v, BorderStyle *out) {
    if (v.Keyword(L"solid")) return *out = BorderStyle::Solid, true;
    if (v.Keyword(L"dashed")) return *out = BorderStyle::Dashed, true;
    if (v.Keyword(L"dotted")) return *out = BorderStyle::Dotted, true;
    if (v.Keyword(L"double") || v.Keyword(L"wavy")) return v.Fail(L"this decoration style is not supported: use solid, dashed or dotted");
    return false;
}

bool DecorationThickness(Values &v, Length *out) {
    if (v.Keyword(L"auto") || v.Keyword(L"from-font")) return *out = Length::Auto(), true;
    Length l;
    if (!v.LengthValue(&l, true, false)) return false;
    if (l.pct != 0.0f) {
        const float p = l.pct;
        l.pct = 0.0f;
        l = Sum(l, Scaled(v.context().fontSize, p / 100.0f));
        if (!v.Kept(l)) return false;
    }
    *out = l;
    return true;
}

bool BackgroundSizeOf(Values &v, BackgroundSize *out) {
    *out = BackgroundSize{};
    if (v.Keyword(L"cover")) return out->kind = BackgroundSize::Kind::Cover, true;
    if (v.Keyword(L"contain")) return out->kind = BackgroundSize::Kind::Contain, true;
    out->kind = BackgroundSize::Kind::Explicit;
    if (!ReadLength(v, &out->width, kPercent | kAuto)) return false;
    const Token *t = v.Peek();
    if (t && t->type != Token::Type::Comma && !(t->type == Token::Type::Delim)) {
        const size_t save = v.pos();
        if (!ReadLength(v, &out->height, kPercent | kAuto)) {
            v.Seek(save);
            out->height = Length::Auto();
        }
    }
    if (out->width.kind == Length::Kind::Auto && out->height.kind == Length::Kind::Auto) out->kind = BackgroundSize::Kind::Auto;
    return true;
}

bool RepeatOf(Values &v, std::pair<bool, bool> *out) {
    if (v.Keyword(L"repeat-x")) return *out = {true, false}, true;
    if (v.Keyword(L"repeat-y")) return *out = {false, true}, true;
    auto one = [&](bool *r) {
        if (v.Keyword(L"repeat")) return *r = true, true;
        if (v.Keyword(L"no-repeat")) return *r = false, true;
        if (v.Keyword(L"space") || v.Keyword(L"round")) return v.Fail(L"background-repeat is repeat, no-repeat, repeat-x or repeat-y");
        return false;
    };
    bool x = true;
    if (!one(&x)) return false;
    bool y = x;
    const size_t save = v.pos();
    if (!one(&y)) {
        if (!v.why().empty()) return false;
        v.Seek(save);
        y = x;
    }
    *out = {x, y};
    return true;
}

// border-box, padding-box or content-box; `text` too where the box cuts the background
// (background-clip), which only cuts.
bool BoxEdgeOf(Values &v, BoxEdge *out, bool text = false) {
    if (v.Keyword(L"border-box")) return *out = BoxEdge::Border, true;
    if (v.Keyword(L"padding-box")) return *out = BoxEdge::Padding, true;
    if (v.Keyword(L"content-box")) return *out = BoxEdge::Content, true;
    if (v.Keyword(L"text")) return text ? (*out = BoxEdge::Text, true) : v.Fail(L"text is a value of background-clip, not of background-origin");
    return false;
}

bool Position2(Values &v, Length *x, Length *y) { return PositionValue(v, x, y); }

bool TransitionProperty(Values &v, std::wstring *out) {
    std::wstring name;
    if (!v.Ident(&name)) return v.Fail(L"transition-property names properties");
    for (wchar_t &c : name) c = (wchar_t)std::towlower(c);
    if (name == L"all") return *out = name, true;
    if (name.rfind(L"--", 0) == 0) return *out = name, true;
    if (!FindProperty(name)) return v.Fail(name + L" is not a property");
    *out = name;
    return true;
}

bool IterationCount(Values &v, float *out) {
    if (v.Keyword(L"infinite")) return *out = HUGE_VALF, true;
    float n = 0;
    if (!v.Number(&n) || n < 0) return v.Fail(L"animation-iteration-count is infinite or a number");
    *out = n;
    return true;
}

bool DirectionOf(Values &v, Animation::Direction *out) {
    if (v.Keyword(L"normal")) return *out = Animation::Direction::Normal, true;
    if (v.Keyword(L"reverse")) return *out = Animation::Direction::Reverse, true;
    if (v.Keyword(L"alternate")) return *out = Animation::Direction::Alternate, true;
    if (v.Keyword(L"alternate-reverse")) return *out = Animation::Direction::AlternateReverse, true;
    return false;
}

bool FillOf(Values &v, Animation::Fill *out) {
    if (v.Keyword(L"none")) return *out = Animation::Fill::None, true;
    if (v.Keyword(L"forwards")) return *out = Animation::Fill::Forwards, true;
    if (v.Keyword(L"backwards")) return *out = Animation::Fill::Backwards, true;
    if (v.Keyword(L"both")) return *out = Animation::Fill::Both, true;
    return false;
}

bool PlayStateOf(Values &v, bool *paused) {
    if (v.Keyword(L"running")) return *paused = false, true;
    if (v.Keyword(L"paused")) return *paused = true, true;
    return false;
}

bool AnimationName(Values &v, std::wstring *out) {
    std::wstring name;
    if (v.String(&name) || v.Ident(&name)) {
        if (Same(name, L"none") || Same(name, L"initial") || Same(name, L"inherit") || Same(name, L"unset") || Same(name, L"default"))
            return v.Fail(L"an animation's name cannot be " + name);
        return *out = name, true;
    }
    return false;
}

template <class T, class F>
bool ListOf(Values &v, std::vector<T> *out, F read) {
    std::vector<T> items;
    if (!v.List([&] {
            T item{};
            if (!read(&item)) return v.Fail(v.why().empty() ? L"a value of the list does not read" : v.why());
            items.push_back(item);
            return true;
        }))
        return false;
    if (!v.End()) return false;
    *out = std::move(items);
    return true;
}

bool Content(Style &s, Values &v) {
    if (v.Keyword(L"normal") || v.Keyword(L"none")) {
        s.hasContent = false;
        s.content.clear();
        return v.End();
    }
    std::wstring text, piece;
    bool any = false;
    while (v.String(&piece)) {
        text += piece;
        any = true;
    }
    if (!any) return v.Fail(L"content is a string, normal or none");
    s.hasContent = true;
    s.content = text;
    return v.End();
}

void CopyFonts(Style &to, const Style &from) {
    to.fontStyle = from.fontStyle;
    to.fontWeight = from.fontWeight;
    to.fontSize = from.fontSize;
    to.lineHeight = from.lineHeight;
    to.lineHeightNumber = from.lineHeightNumber;
    to.fontFamily = from.fontFamily;
}

void CopyBackground(Style &to, const Style &from) {
    to.backgroundColor = from.backgroundColor;
    to.backgroundImage = from.backgroundImage;
    to.backgroundSize = from.backgroundSize;
    to.backgroundPosition = from.backgroundPosition;
    to.backgroundRepeat = from.backgroundRepeat;
    to.backgroundClip = from.backgroundClip;
    to.backgroundOrigin = from.backgroundOrigin;
}

void CopyTransition(Style &to, const Style &from) {
    to.transitionProperty = from.transitionProperty;
    to.transitionDuration = from.transitionDuration;
    to.transitionDelay = from.transitionDelay;
    to.transitionTiming = from.transitionTiming;
}

void CopyAnimation(Style &to, const Style &from) {
    to.animationName = from.animationName;
    to.animationDuration = from.animationDuration;
    to.animationDelay = from.animationDelay;
    to.animationIterations = from.animationIterations;
    to.animationTiming = from.animationTiming;
    to.animationDirection = from.animationDirection;
    to.animationFill = from.animationFill;
    to.animationPaused = from.animationPaused;
}

void CopyDecoration(Style &to, const Style &from) {
    to.underline = from.underline;
    to.overline = from.overline;
    to.lineThrough = from.lineThrough;
    to.decorationStyle = from.decorationStyle;
    to.decorationColor = from.decorationColor;
    to.decorationCurrentColor = from.decorationCurrentColor;
    to.decorationThickness = from.decorationThickness;
}

void CopyFlex(Style &to, const Style &from) {
    to.flexGrow = from.flexGrow;
    to.flexShrink = from.flexShrink;
    to.flexBasis = from.flexBasis;
}

void CopyStroke(Style &to, const Style &from) {
    to.textStrokeWidth = from.textStrokeWidth;
    to.textStrokeColor = from.textStrokeColor;
    to.textStrokeCurrentColor = from.textStrokeCurrentColor;
}

void CopyTextBox(Style &to, const Style &from) {
    to.textBoxTrim = from.textBoxTrim;
    to.textBoxOver = from.textBoxOver;
    to.textBoxUnder = from.textBoxUnder;
}

template <int I>
void CopyInsetAt(Style &to, const Style &from) {
    to.inset[I] = from.inset[I];
}

std::vector<Property> Make() {
    using L = Length;
    std::vector<Property> p;
    auto add = [&](const wchar_t *name, bool inherited, bool animatable, bool (*apply)(Style &, Values &), void (*copy)(Style &, const Style &)) {
        p.push_back({name, inherited, animatable, apply, copy});
    };

    // --- box ---
    add(L"display", false, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"block", L"inline", L"inline-block", L"flex", L"inline-flex", L"none", L"contents"};
            static const Display kValues[] = {Display::Block, Display::Inline, Display::InlineBlock, Display::Flex, Display::InlineFlex, Display::None, Display::Contents};
            if (v.Keyword(L"grid") || v.Keyword(L"inline-grid")) return v.Fail(L"display: grid is not supported yet: use flex");
            if (v.Keyword(L"table") || v.Keyword(L"inline-table") || v.Keyword(L"table-row") || v.Keyword(L"table-cell") || v.Keyword(L"list-item"))
                return v.Fail(L"this display is not supported: use block or flex");
            return Enum<Display, &Style::display>(s, v, kWords, kValues);
        },
        Copy<Display, &Style::display>);
    add(L"position", false, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"static", L"relative", L"absolute"};
            static const Position kValues[] = {Position::Static, Position::Relative, Position::Absolute};
            if (v.Keyword(L"fixed") || v.Keyword(L"sticky")) return v.Fail(L"position: fixed and sticky are not supported: a panel is placed by its anchor");
            return Enum<Position, &Style::position>(s, v, kWords, kValues);
        },
        Copy<Position, &Style::position>);
    add(L"box-sizing", false, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"content-box", L"border-box"};
            static const BoxSizing kValues[] = {BoxSizing::ContentBox, BoxSizing::BorderBox};
            return Enum<BoxSizing, &Style::boxSizing>(s, v, kWords, kValues);
        },
        Copy<BoxSizing, &Style::boxSizing>);
    add(L"width", false, true, ApplyLength<&Style::width, kPercent | kAuto | kContent>, Copy<L, &Style::width>);
    add(L"height", false, true, ApplyLength<&Style::height, kPercent | kAuto | kContent>, Copy<L, &Style::height>);
    add(L"min-width", false, true, ApplyLength<&Style::minWidth, kPercent | kAuto | kContent>, Copy<L, &Style::minWidth>);
    add(L"min-height", false, true, ApplyLength<&Style::minHeight, kPercent | kAuto | kContent>, Copy<L, &Style::minHeight>);
    add(L"max-width", false, true, ApplyLength<&Style::maxWidth, kPercent | kNone | kContent>, Copy<L, &Style::maxWidth>);
    add(L"overflow-clip-margin", false, false, ApplyLength<&Style::clipMargin, 0>, Copy<L, &Style::clipMargin>);
    add(L"max-height", false, true, ApplyLength<&Style::maxHeight, kPercent | kNone | kContent>, Copy<L, &Style::maxHeight>);
    add(L"aspect-ratio", false, true,
        [](Style &s, Values &v) {
            // auto, a ratio, or both: a ratio is what a replaced element without its own uses.
            const bool automatic = v.Keyword(L"auto");
            float w = 0, h = 1;
            if (v.Number(&w)) {
                if (v.Slash() && !v.Number(&h)) return v.Fail(L"aspect-ratio is a ratio: 16 / 9");
                if (w <= 0 || h <= 0) return v.Fail(L"aspect-ratio is positive");
                if (!automatic) v.Keyword(L"auto");
                s.aspectRatio = w / h;
                return v.End();
            }
            if (!automatic) return v.Fail(L"aspect-ratio is auto or a ratio: 16 / 9");
            s.aspectRatio = 0.0f;
            return v.End();
        },
        Copy<float, &Style::aspectRatio>);
    add(L"margin-top", false, true, ApplyEdge<&Style::margin, 0, kPercent | kNegative | kAuto>, CopyAt<L, 4, &Style::margin, 0>);
    add(L"margin-right", false, true, ApplyEdge<&Style::margin, 1, kPercent | kNegative | kAuto>, CopyAt<L, 4, &Style::margin, 1>);
    add(L"margin-bottom", false, true, ApplyEdge<&Style::margin, 2, kPercent | kNegative | kAuto>, CopyAt<L, 4, &Style::margin, 2>);
    add(L"margin-left", false, true, ApplyEdge<&Style::margin, 3, kPercent | kNegative | kAuto>, CopyAt<L, 4, &Style::margin, 3>);
    add(L"margin", false, true, ApplyFour<&Style::margin, kPercent | kNegative | kAuto>, CopyAll<L, 4, &Style::margin>);
    add(L"margin-block-start", false, true, ApplyEdge<&Style::margin, 0, kPercent | kNegative | kAuto>, CopyAt<L, 4, &Style::margin, 0>);
    add(L"margin-block-end", false, true, ApplyEdge<&Style::margin, 2, kPercent | kNegative | kAuto>, CopyAt<L, 4, &Style::margin, 2>);
    add(L"margin-inline-start", false, true, ApplyEdge<&Style::margin, 3, kPercent | kNegative | kAuto>, CopyAt<L, 4, &Style::margin, 3>);
    add(L"margin-inline-end", false, true, ApplyEdge<&Style::margin, 1, kPercent | kNegative | kAuto>, CopyAt<L, 4, &Style::margin, 1>);
    add(L"margin-block", false, true, ApplyPair<&Style::margin, 0, 2, kPercent | kNegative | kAuto>, CopyPair<&Style::margin, 0, 2>);
    add(L"margin-inline", false, true, ApplyPair<&Style::margin, 3, 1, kPercent | kNegative | kAuto>, CopyPair<&Style::margin, 3, 1>);
    add(L"padding-top", false, true, ApplyEdge<&Style::padding, 0, kPercent>, CopyAt<L, 4, &Style::padding, 0>);
    add(L"padding-right", false, true, ApplyEdge<&Style::padding, 1, kPercent>, CopyAt<L, 4, &Style::padding, 1>);
    add(L"padding-bottom", false, true, ApplyEdge<&Style::padding, 2, kPercent>, CopyAt<L, 4, &Style::padding, 2>);
    add(L"padding-left", false, true, ApplyEdge<&Style::padding, 3, kPercent>, CopyAt<L, 4, &Style::padding, 3>);
    add(L"padding", false, true, ApplyFour<&Style::padding, kPercent>, CopyAll<L, 4, &Style::padding>);
    add(L"padding-block-start", false, true, ApplyEdge<&Style::padding, 0, kPercent>, CopyAt<L, 4, &Style::padding, 0>);
    add(L"padding-block-end", false, true, ApplyEdge<&Style::padding, 2, kPercent>, CopyAt<L, 4, &Style::padding, 2>);
    add(L"padding-inline-start", false, true, ApplyEdge<&Style::padding, 3, kPercent>, CopyAt<L, 4, &Style::padding, 3>);
    add(L"padding-inline-end", false, true, ApplyEdge<&Style::padding, 1, kPercent>, CopyAt<L, 4, &Style::padding, 1>);
    add(L"padding-block", false, true, ApplyPair<&Style::padding, 0, 2, kPercent>, CopyPair<&Style::padding, 0, 2>);
    add(L"padding-inline", false, true, ApplyPair<&Style::padding, 3, 1, kPercent>, CopyPair<&Style::padding, 3, 1>);
    add(L"top", false, true, ApplyEdge<&Style::inset, 0, kPercent | kNegative | kAuto>, CopyInsetAt<0>);
    add(L"right", false, true, ApplyEdge<&Style::inset, 1, kPercent | kNegative | kAuto>, CopyInsetAt<1>);
    add(L"bottom", false, true, ApplyEdge<&Style::inset, 2, kPercent | kNegative | kAuto>, CopyInsetAt<2>);
    add(L"left", false, true, ApplyEdge<&Style::inset, 3, kPercent | kNegative | kAuto>, CopyInsetAt<3>);
    add(L"inset", false, true, ApplyFour<&Style::inset, kPercent | kNegative | kAuto>, CopyAll<L, 4, &Style::inset>);
    add(L"inset-block-start", false, true, ApplyEdge<&Style::inset, 0, kPercent | kNegative | kAuto>, CopyInsetAt<0>);
    add(L"inset-block-end", false, true, ApplyEdge<&Style::inset, 2, kPercent | kNegative | kAuto>, CopyInsetAt<2>);
    add(L"inset-inline-start", false, true, ApplyEdge<&Style::inset, 3, kPercent | kNegative | kAuto>, CopyInsetAt<3>);
    add(L"inset-inline-end", false, true, ApplyEdge<&Style::inset, 1, kPercent | kNegative | kAuto>, CopyInsetAt<1>);
    add(L"inset-block", false, true, ApplyPair<&Style::inset, 0, 2, kPercent | kNegative | kAuto>, CopyPair<&Style::inset, 0, 2>);
    add(L"inset-inline", false, true, ApplyPair<&Style::inset, 3, 1, kPercent | kNegative | kAuto>, CopyPair<&Style::inset, 3, 1>);

    // --- borders ---
    add(L"border-top-width", false, true, [](Style &s, Values &v) { return BorderWidth(v, &s.borderWidth[0]) && v.End(); }, CopyAt<L, 4, &Style::borderWidth, 0>);
    add(L"border-right-width", false, true, [](Style &s, Values &v) { return BorderWidth(v, &s.borderWidth[1]) && v.End(); }, CopyAt<L, 4, &Style::borderWidth, 1>);
    add(L"border-bottom-width", false, true, [](Style &s, Values &v) { return BorderWidth(v, &s.borderWidth[2]) && v.End(); }, CopyAt<L, 4, &Style::borderWidth, 2>);
    add(L"border-left-width", false, true, [](Style &s, Values &v) { return BorderWidth(v, &s.borderWidth[3]) && v.End(); }, CopyAt<L, 4, &Style::borderWidth, 3>);
    add(L"border-width", false, true,
        [](Style &s, Values &v) {
            Length l[4];
            if (!Four(v, l, [&](Length *out) { return BorderWidth(v, out); })) return false;
            for (int i = 0; i < 4; ++i) s.borderWidth[i] = l[i];
            return true;
        },
        CopyAll<L, 4, &Style::borderWidth>);
    add(L"border-top-style", false, false, [](Style &s, Values &v) { return (BorderStyleOf(v, &s.borderStyle[0]) || v.Fail(L"a border style is none, solid, dashed or dotted")) && v.End(); }, CopyAt<BorderStyle, 4, &Style::borderStyle, 0>);
    add(L"border-right-style", false, false, [](Style &s, Values &v) { return (BorderStyleOf(v, &s.borderStyle[1]) || v.Fail(L"a border style is none, solid, dashed or dotted")) && v.End(); }, CopyAt<BorderStyle, 4, &Style::borderStyle, 1>);
    add(L"border-bottom-style", false, false, [](Style &s, Values &v) { return (BorderStyleOf(v, &s.borderStyle[2]) || v.Fail(L"a border style is none, solid, dashed or dotted")) && v.End(); }, CopyAt<BorderStyle, 4, &Style::borderStyle, 2>);
    add(L"border-left-style", false, false, [](Style &s, Values &v) { return (BorderStyleOf(v, &s.borderStyle[3]) || v.Fail(L"a border style is none, solid, dashed or dotted")) && v.End(); }, CopyAt<BorderStyle, 4, &Style::borderStyle, 3>);
    add(L"border-style", false, false,
        [](Style &s, Values &v) {
            BorderStyle b[4];
            if (!Four(v, b, [&](BorderStyle *out) { return BorderStyleOf(v, out) || v.Fail(L"a border style is none, solid, dashed or dotted"); })) return false;
            for (int i = 0; i < 4; ++i) s.borderStyle[i] = b[i];
            return true;
        },
        CopyAll<BorderStyle, 4, &Style::borderStyle>);
    add(L"border-top-color", false, true, [](Style &s, Values &v) { bool c = false; return v.ColorValue(&s.borderColor[0], &c) && v.End() && (s.borderCurrentColor[0] = c, true); }, [](Style &t, const Style &f) { t.borderColor[0] = f.borderColor[0]; t.borderCurrentColor[0] = f.borderCurrentColor[0]; });
    add(L"border-right-color", false, true, [](Style &s, Values &v) { bool c = false; return v.ColorValue(&s.borderColor[1], &c) && v.End() && (s.borderCurrentColor[1] = c, true); }, [](Style &t, const Style &f) { t.borderColor[1] = f.borderColor[1]; t.borderCurrentColor[1] = f.borderCurrentColor[1]; });
    add(L"border-bottom-color", false, true, [](Style &s, Values &v) { bool c = false; return v.ColorValue(&s.borderColor[2], &c) && v.End() && (s.borderCurrentColor[2] = c, true); }, [](Style &t, const Style &f) { t.borderColor[2] = f.borderColor[2]; t.borderCurrentColor[2] = f.borderCurrentColor[2]; });
    add(L"border-left-color", false, true, [](Style &s, Values &v) { bool c = false; return v.ColorValue(&s.borderColor[3], &c) && v.End() && (s.borderCurrentColor[3] = c, true); }, [](Style &t, const Style &f) { t.borderColor[3] = f.borderColor[3]; t.borderCurrentColor[3] = f.borderCurrentColor[3]; });
    add(L"border-color", false, true,
        [](Style &s, Values &v) {
            std::pair<Color, bool> c[4];
            if (!Four(v, c, [&](std::pair<Color, bool> *out) { return v.ColorValue(&out->first, &out->second); })) return false;
            for (int i = 0; i < 4; ++i) s.borderColor[i] = c[i].first, s.borderCurrentColor[i] = c[i].second;
            return true;
        },
        [](Style &t, const Style &f) {
            for (int i = 0; i < 4; ++i) t.borderColor[i] = f.borderColor[i], t.borderCurrentColor[i] = f.borderCurrentColor[i];
        });
    add(L"border-top", false, true, ApplyBorderSide<0>, CopyBorderSide<0>);
    add(L"border-right", false, true, ApplyBorderSide<1>, CopyBorderSide<1>);
    add(L"border-bottom", false, true, ApplyBorderSide<2>, CopyBorderSide<2>);
    add(L"border-left", false, true, ApplyBorderSide<3>, CopyBorderSide<3>);
    add(L"border", false, true,
        [](Style &s, Values &v) {
            Length width;
            BorderStyle style;
            Color color;
            bool current;
            if (!BorderParts(v, &width, &style, &color, &current)) return false;
            for (int i = 0; i < 4; ++i) s.borderWidth[i] = width, s.borderStyle[i] = style, s.borderColor[i] = color, s.borderCurrentColor[i] = current;
            return true;
        },
        CopyBorder);
    add(L"border-top-left-radius", false, true, ApplyRadius<0>, CopyRadius<0>);
    add(L"border-top-right-radius", false, true, ApplyRadius<1>, CopyRadius<1>);
    add(L"border-bottom-right-radius", false, true, ApplyRadius<2>, CopyRadius<2>);
    add(L"border-bottom-left-radius", false, true, ApplyRadius<3>, CopyRadius<3>);
    add(L"border-radius", false, true, ApplyRadii, CopyRadii);

    add(L"overflow-x", false, false, [](Style &s, Values &v) { return OverflowOf(v, &s.overflowX) && v.End(); }, Copy<Overflow, &Style::overflowX>);
    add(L"overflow-y", false, false, [](Style &s, Values &v) { return OverflowOf(v, &s.overflowY) && v.End(); }, Copy<Overflow, &Style::overflowY>);
    add(L"overflow", false, false,
        [](Style &s, Values &v) {
            Overflow x, y;
            if (!OverflowOf(v, &x)) return false;
            y = x;
            if (!v.AtEnd() && !OverflowOf(v, &y)) return false;
            if (!v.End()) return false;
            s.overflowX = x;
            s.overflowY = y;
            return true;
        },
        [](Style &t, const Style &f) {
            t.overflowX = f.overflowX;
            t.overflowY = f.overflowY;
        });
    add(L"visibility", true, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"visible", L"hidden", L"collapse"};
            static const Visibility kValues[] = {Visibility::Visible, Visibility::Hidden, Visibility::Hidden};
            return Enum<Visibility, &Style::visibility>(s, v, kWords, kValues);
        },
        Copy<Visibility, &Style::visibility>);
    add(L"z-index", false, false,
        [](Style &s, Values &v) {
            if (v.Keyword(L"auto")) {
                s.zAuto = true;
                s.zIndex = 0;
                return v.End();
            }
            int n = 0;
            if (!v.Integer(&n)) return v.Fail(L"z-index is auto or a whole number");
            s.zAuto = false;
            s.zIndex = n;
            return v.End();
        },
        [](Style &t, const Style &f) {
            t.zAuto = f.zAuto;
            t.zIndex = f.zIndex;
        });

    // --- flex ---
    add(L"flex-direction", false, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"row", L"row-reverse", L"column", L"column-reverse"};
            static const FlexDirection kValues[] = {FlexDirection::Row, FlexDirection::RowReverse, FlexDirection::Column, FlexDirection::ColumnReverse};
            return Enum<FlexDirection, &Style::flexDirection>(s, v, kWords, kValues);
        },
        Copy<FlexDirection, &Style::flexDirection>);
    add(L"flex-wrap", false, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"nowrap", L"wrap", L"wrap-reverse"};
            static const FlexWrap kValues[] = {FlexWrap::NoWrap, FlexWrap::Wrap, FlexWrap::WrapReverse};
            return Enum<FlexWrap, &Style::flexWrap>(s, v, kWords, kValues);
        },
        Copy<FlexWrap, &Style::flexWrap>);
    add(L"flex-flow", false, false,
        [](Style &s, Values &v) {
            FlexDirection d = FlexDirection::Row;
            FlexWrap w = FlexWrap::NoWrap;
            bool dir = false, wrap = false;
            while (!v.AtEnd()) {
                if (!dir && v.Keyword(L"row")) d = FlexDirection::Row, dir = true;
                else if (!dir && v.Keyword(L"row-reverse")) d = FlexDirection::RowReverse, dir = true;
                else if (!dir && v.Keyword(L"column")) d = FlexDirection::Column, dir = true;
                else if (!dir && v.Keyword(L"column-reverse")) d = FlexDirection::ColumnReverse, dir = true;
                else if (!wrap && v.Keyword(L"nowrap")) w = FlexWrap::NoWrap, wrap = true;
                else if (!wrap && v.Keyword(L"wrap")) w = FlexWrap::Wrap, wrap = true;
                else if (!wrap && v.Keyword(L"wrap-reverse")) w = FlexWrap::WrapReverse, wrap = true;
                else return v.Fail(L"flex-flow is a direction and a wrap");
            }
            if (!dir && !wrap) return v.Fail(L"flex-flow needs a value");
            s.flexDirection = d;
            s.flexWrap = w;
            return true;
        },
        [](Style &t, const Style &f) {
            t.flexDirection = f.flexDirection;
            t.flexWrap = f.flexWrap;
        });
    add(L"justify-content", false, false, [](Style &s, Values &v) { return AlignOf(v, &s.justifyContent, false, false, true, false) && v.End(); }, Copy<Align, &Style::justifyContent>);
    add(L"align-items", false, false, [](Style &s, Values &v) { return AlignOf(v, &s.alignItems, false, true, false, true) && v.End(); }, Copy<Align, &Style::alignItems>);
    add(L"align-self", false, false, [](Style &s, Values &v) { return AlignOf(v, &s.alignSelf, true, true, false, true) && v.End(); }, Copy<Align, &Style::alignSelf>);
    add(L"align-content", false, false, [](Style &s, Values &v) { return AlignOf(v, &s.alignContent, false, false, true, false) && v.End(); }, Copy<Align, &Style::alignContent>);
    add(L"place-content", false, false,
        [](Style &s, Values &v) {
            Align a, j;
            if (!AlignOf(v, &a, false, false, true, false)) return false;
            j = a;
            if (!v.AtEnd() && !AlignOf(v, &j, false, false, true, false)) return false;
            if (!v.End()) return false;
            s.alignContent = a;
            s.justifyContent = j;
            return true;
        },
        [](Style &t, const Style &f) {
            t.alignContent = f.alignContent;
            t.justifyContent = f.justifyContent;
        });
    add(L"place-items", false, false,
        [](Style &s, Values &v) {
            Align a;
            if (!AlignOf(v, &a, false, true, false, true)) return false;
            if (!v.AtEnd()) {
                Align j;
                if (!AlignOf(v, &j, false, true, false, true)) return false;
                if (j != a) return v.Fail(L"place-items: justify-items has no effect in flex layout; write one value");
            }
            if (!v.End()) return false;
            s.alignItems = a;
            return true;
        },
        Copy<Align, &Style::alignItems>);
    add(L"place-self", false, false,
        [](Style &s, Values &v) {
            Align a;
            if (!AlignOf(v, &a, true, true, false, true)) return false;
            if (!v.AtEnd()) {
                Align j;
                if (!AlignOf(v, &j, true, true, false, true)) return false;
            }
            if (!v.End()) return false;
            s.alignSelf = a;
            return true;
        },
        Copy<Align, &Style::alignSelf>);
    add(L"row-gap", false, true, [](Style &s, Values &v) { return Gap(v, &s.rowGap) && v.End(); }, Copy<L, &Style::rowGap>);
    add(L"column-gap", false, true, [](Style &s, Values &v) { return Gap(v, &s.columnGap) && v.End(); }, Copy<L, &Style::columnGap>);
    add(L"gap", false, true,
        [](Style &s, Values &v) {
            Length r, c;
            if (!Gap(v, &r)) return false;
            c = r;
            if (!v.AtEnd() && !Gap(v, &c)) return false;
            if (!v.End()) return false;
            s.rowGap = r;
            s.columnGap = c;
            return true;
        },
        [](Style &t, const Style &f) {
            t.rowGap = f.rowGap;
            t.columnGap = f.columnGap;
        });
    add(L"flex-grow", false, true,
        [](Style &s, Values &v) { return (v.Number(&s.flexGrow) && s.flexGrow >= 0) ? v.End() : v.Fail(L"flex-grow is a number, not negative"); },
        Copy<float, &Style::flexGrow>);
    add(L"flex-shrink", false, true,
        [](Style &s, Values &v) { return (v.Number(&s.flexShrink) && s.flexShrink >= 0) ? v.End() : v.Fail(L"flex-shrink is a number, not negative"); },
        Copy<float, &Style::flexShrink>);
    add(L"flex-basis", false, true,
        [](Style &s, Values &v) {
            if (v.Keyword(L"content")) return s.flexBasis = Length::Auto(), v.End();
            return ReadLength(v, &s.flexBasis, kPercent | kAuto | kContent) && v.End();
        },
        Copy<L, &Style::flexBasis>);
    add(L"flex", false, true,
        [](Style &s, Values &v) {
            if (v.Keyword(L"none")) {
                s.flexGrow = 0, s.flexShrink = 0, s.flexBasis = Length::Auto();
                return v.End();
            }
            if (v.Keyword(L"auto")) {
                s.flexGrow = 1, s.flexShrink = 1, s.flexBasis = Length::Auto();
                return v.End();
            }
            float grow = 1, shrink = 1;
            Length basis = Length::Pct(0);
            bool g = false, b = false;
            while (!v.AtEnd()) {
                const Token *t = v.Peek();
                if (!g && t->type == Token::Type::Number) {
                    v.Number(&grow);
                    g = true;
                    const Token *u = v.Peek();
                    if (u && u->type == Token::Type::Number) v.Number(&shrink);
                    continue;
                }
                if (!b) {
                    if (v.Keyword(L"content")) basis = Length::Auto();
                    else if (!ReadLength(v, &basis, kPercent | kAuto | kContent)) return v.Fail(L"flex is grow, shrink and a basis");
                    b = true;
                    continue;
                }
                return v.Fail(L"flex is grow, shrink and a basis");
            }
            if (!g && !b) return v.Fail(L"flex needs a value");
            if (grow < 0 || shrink < 0) return v.Fail(L"flex's grow and shrink are not negative");
            s.flexGrow = grow;
            s.flexShrink = shrink;
            s.flexBasis = basis;
            return true;
        },
        CopyFlex);
    add(L"order", false, false, [](Style &s, Values &v) { return v.Integer(&s.order) ? v.End() : v.Fail(L"order is a whole number"); }, Copy<int, &Style::order>);

    // --- text, inherited ---
    add(L"color", true, true,
        [](Style &s, Values &v) {
            bool current = false;
            Color c;
            if (!v.ColorValue(&c, &current) || !v.End()) return false;
            s.color = current && v.context().parent ? v.context().parent->color : current ? InitialStyle().color : c;
            s.inked = false;
            return true;
        },
        [](Style &s, const Style &from) { s.color = from.color, s.inked = from.inked; });
    add(L"font-family", true, false, [](Style &s, Values &v) { return FontFamily(v, &s.fontFamily) && v.End(); }, Copy<std::vector<std::wstring>, &Style::fontFamily>);
    add(L"font-size", true, true, [](Style &s, Values &v) { return FontSize(v, &s.fontSize) && v.End(); }, Copy<L, &Style::fontSize>);
    add(L"font-weight", true, true, [](Style &s, Values &v) { return FontWeight(v, &s.fontWeight) && v.End(); }, Copy<int, &Style::fontWeight>);
    add(L"font-style", true, false, [](Style &s, Values &v) { return (FontStyleOf(v, &s.fontStyle) || v.Fail(L"font-style is normal, italic or oblique")) && v.End(); }, Copy<FontStyle, &Style::fontStyle>);
    add(L"font-variant-numeric", true, false,
        [](Style &s, Values &v) {
            s.numericFeatures.clear();
            if (v.Keyword(L"normal")) return v.End();
            static const struct {
                const wchar_t *word, *tag;
                int group;
            } kWords[] = {{L"lining-nums", L"lnum", 0},       {L"oldstyle-nums", L"onum", 0},     {L"proportional-nums", L"pnum", 1},
                          {L"tabular-nums", L"tnum", 1},      {L"diagonal-fractions", L"frac", 2}, {L"stacked-fractions", L"afrc", 2},
                          {L"ordinal", L"ordn", 3},           {L"slashed-zero", L"zero", 4}};
            bool used[5] = {};
            while (!v.AtEnd()) {
                bool found = false;
                for (const auto &w : kWords) {
                    if (used[w.group] || !v.Keyword(w.word)) continue;
                    used[w.group] = true;
                    s.numericFeatures.emplace_back(w.tag, 1);
                    found = true;
                    break;
                }
                if (!found) return v.Fail(L"font-variant-numeric is normal, lining-nums, oldstyle-nums, proportional-nums, tabular-nums, diagonal-fractions, stacked-fractions, ordinal or slashed-zero");
            }
            return !s.numericFeatures.empty() || v.Fail(L"font-variant-numeric needs a value");
        },
        Copy<std::vector<std::pair<std::wstring, int>>, &Style::numericFeatures>);
    add(L"font-feature-settings", true, false,
        [](Style &s, Values &v) {
            s.featureSettings.clear();
            if (v.Keyword(L"normal")) return v.End();
            return v.List([&] {
                std::wstring tag;
                if (!v.String(&tag) || tag.size() != 4) return v.Fail(L"a font feature is a four-letter tag in quotes: \"tnum\"");
                int value = 1;
                if (v.Keyword(L"on")) value = 1;
                else if (v.Keyword(L"off")) value = 0;
                else if (v.Integer(&value)) {
                    if (value < 0) return v.Fail(L"a font feature's value is not negative");
                }
                s.featureSettings.emplace_back(tag, value);
                return true;
            }) && v.End();
        },
        Copy<std::vector<std::pair<std::wstring, int>>, &Style::featureSettings>);
    add(L"font", true, true,
        [](Style &s, Values &v) {
            static const wchar_t *const kSystem[] = {L"caption", L"icon", L"menu", L"message-box", L"small-caption", L"status-bar"};
            int sys = 0;
            if (v.OneOf(kSystem, &sys)) return v.Fail(L"system fonts are not supported: give the family");
            FontStyle style = FontStyle::Normal;
            int weight = 400;
            bool st = false, we = false;
            for (int i = 0; i < 4; ++i) {
                const size_t save = v.pos();
                if (v.Keyword(L"normal")) continue;
                if (!st && FontStyleOf(v, &style)) {
                    st = true;
                    continue;
                }
                if (v.Keyword(L"small-caps")) return v.Fail(L"small-caps is not supported");
                if (!we) {
                    const Token *t = v.Peek();
                    if (t && ((t->type == Token::Type::Number) || (t->type == Token::Type::Ident && (Same(t->text, L"bold") || Same(t->text, L"bolder") || Same(t->text, L"lighter"))))) {
                        if (!FontWeight(v, &weight)) return false;
                        we = true;
                        continue;
                    }
                }
                v.Seek(save);
                break;
            }
            Length size;
            if (!FontSize(v, &size)) return v.Fail(v.why().empty() ? L"font needs a size and a family: font: 600 1em \"Segoe UI\"" : v.why());
            Style lh = s;
            lh.fontSize = size;
            lh.lineHeight = Length{Length::Kind::Normal};
            lh.lineHeightNumber = 0;
            if (v.Slash()) {
                // The line height after '/' is read against the size just given.
                Context c = v.context();
                c.fontSize = size;
                Values rest = v.Rest(c);
                if (!LineHeight(rest, lh)) return v.Fail(rest.why());
                v.Seek(rest.pos());
            }
            std::vector<std::wstring> family;
            if (!FontFamily(v, &family) || !v.End()) return v.Fail(v.why().empty() ? L"font ends with a family" : v.why());
            s.fontStyle = style;
            s.fontWeight = weight;
            s.fontSize = size;
            s.lineHeight = lh.lineHeight;
            s.lineHeightNumber = lh.lineHeightNumber;
            s.fontFamily = family;
            return true;
        },
        CopyFonts);
    add(L"letter-spacing", true, true, [](Style &s, Values &v) { return Spacing(v, &s.letterSpacing) && v.End(); }, Copy<L, &Style::letterSpacing>);
    add(L"word-spacing", true, true, [](Style &s, Values &v) { return Spacing(v, &s.wordSpacing) && v.End(); }, Copy<L, &Style::wordSpacing>);
    add(L"line-height", true, true, [](Style &s, Values &v) { return LineHeight(v, s) && v.End(); },
        [](Style &t, const Style &f) {
            t.lineHeight = f.lineHeight;
            t.lineHeightNumber = f.lineHeightNumber;
        });
    add(L"text-align", true, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"start", L"end", L"left", L"right", L"center", L"justify", L"match-parent"};
            static const TextAlign kValues[] = {TextAlign::Start, TextAlign::End, TextAlign::Left, TextAlign::Right, TextAlign::Center, TextAlign::Justify, TextAlign::MatchParent};
            return Enum<TextAlign, &Style::textAlign>(s, v, kWords, kValues);
        },
        Copy<TextAlign, &Style::textAlign>);
    add(L"text-transform", true, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"none", L"uppercase", L"lowercase", L"capitalize"};
            static const TextTransform kValues[] = {TextTransform::None, TextTransform::Uppercase, TextTransform::Lowercase, TextTransform::Capitalize};
            return Enum<TextTransform, &Style::textTransform>(s, v, kWords, kValues);
        },
        Copy<TextTransform, &Style::textTransform>);
    add(L"white-space", true, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"normal", L"nowrap", L"pre", L"pre-wrap", L"pre-line"};
            static const WhiteSpace kValues[] = {WhiteSpace::Normal, WhiteSpace::NoWrap, WhiteSpace::Pre, WhiteSpace::PreWrap, WhiteSpace::PreLine};
            return Enum<WhiteSpace, &Style::whiteSpace>(s, v, kWords, kValues);
        },
        Copy<WhiteSpace, &Style::whiteSpace>);
    add(L"word-break", true, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"normal", L"break-all", L"keep-all"};
            static const WordBreak kValues[] = {WordBreak::Normal, WordBreak::BreakAll, WordBreak::KeepAll};
            return Enum<WordBreak, &Style::wordBreak>(s, v, kWords, kValues);
        },
        Copy<WordBreak, &Style::wordBreak>);
    add(L"overflow-wrap", true, false,
        [](Style &s, Values &v) {
            if (v.Keyword(L"normal")) return s.breakAnywhere = false, v.End();
            if (v.Keyword(L"anywhere") || v.Keyword(L"break-word")) return s.breakAnywhere = true, v.End();
            return v.Fail(L"overflow-wrap is normal, anywhere or break-word");
        },
        Copy<bool, &Style::breakAnywhere>);
    add(L"text-shadow", true, true, [](Style &s, Values &v) { return Shadows(v, &s.textShadow, false); }, Copy<std::vector<Shadow>, &Style::textShadow>);
    add(L"-webkit-text-stroke-width", true, true,
        [](Style &s, Values &v) { return BorderWidth(v, &s.textStrokeWidth) && v.End(); }, Copy<L, &Style::textStrokeWidth>);
    add(L"-webkit-text-stroke-color", true, true,
        [](Style &s, Values &v) {
            bool current = false;
            if (!v.ColorValue(&s.textStrokeColor, &current) || !v.End()) return false;
            s.textStrokeCurrentColor = current;
            return true;
        },
        [](Style &t, const Style &f) {
            t.textStrokeColor = f.textStrokeColor;
            t.textStrokeCurrentColor = f.textStrokeCurrentColor;
        });
    add(L"-webkit-text-stroke", true, true,
        [](Style &s, Values &v) {
            Length w;
            Color c;
            bool current = true, hw = false, hc = false;
            while (!v.AtEnd()) {
                const size_t save = v.pos();
                if (!hw && BorderWidth(v, &w)) {
                    hw = true;
                    continue;
                }
                v.Seek(save);
                if (!hc && v.ColorValue(&c, &current)) {
                    hc = true;
                    continue;
                }
                return v.Fail(L"-webkit-text-stroke is a width and a colour");
            }
            if (!hw && !hc) return v.Fail(L"-webkit-text-stroke needs a value");
            s.textStrokeWidth = hw ? w : Length{};
            s.textStrokeColor = hc ? c : Color{};
            s.textStrokeCurrentColor = hc ? current : true;
            return true;
        },
        CopyStroke);
    add(L"paint-order", true, false,
        [](Style &s, Values &v) {
            if (v.Keyword(L"normal")) return s.paintStrokeFirst = false, v.End();
            std::wstring first;
            if (!v.Ident(&first)) return v.Fail(L"paint-order is normal, or fill, stroke and markers in an order");
            std::wstring rest;
            while (v.Ident(&rest)) {
            }
            if (!Same(first, L"stroke") && !Same(first, L"fill") && !Same(first, L"markers")) return v.Fail(L"paint-order names fill, stroke and markers");
            s.paintStrokeFirst = Same(first, L"stroke");
            return v.End();
        },
        Copy<bool, &Style::paintStrokeFirst>);
    add(L"text-box-edge", true, false,
        [](Style &s, Values &v) { return (TextEdgeOf(v, &s.textBoxOver, &s.textBoxUnder) || v.Fail(L"text-box-edge is auto, or an over edge (text, cap, ex, ideographic) and an under edge (text, alphabetic, ideographic)")) && v.End(); },
        [](Style &t, const Style &f) {
            t.textBoxOver = f.textBoxOver;
            t.textBoxUnder = f.textBoxUnder;
        });
    add(L"text-box-trim", false, false,
        [](Style &s, Values &v) { return (TextBoxTrimOf(v, &s.textBoxTrim) || v.Fail(L"text-box-trim is none, trim-start, trim-end or trim-both")) && v.End(); },
        Copy<TextBoxTrim, &Style::textBoxTrim>);
    add(L"text-box", false, false,
        [](Style &s, Values &v) {
            if (v.Keyword(L"normal")) {
                s.textBoxTrim = TextBoxTrim::None;
                s.textBoxOver = s.textBoxUnder = TextEdge::Auto;
                return v.End();
            }
            TextBoxTrim trim = TextBoxTrim::Both;
            TextEdge over = TextEdge::Auto, under = TextEdge::Auto;
            bool t = false, e = false;
            while (!v.AtEnd()) {
                if (!t && TextBoxTrimOf(v, &trim)) {
                    t = true;
                    continue;
                }
                if (!e && TextEdgeOf(v, &over, &under)) {
                    e = true;
                    continue;
                }
                return v.Fail(L"text-box is normal, or a trim and an edge: text-box: trim-both cap alphabetic");
            }
            if (!t && !e) return v.Fail(L"text-box needs a value");
            s.textBoxTrim = trim;
            s.textBoxOver = over;
            s.textBoxUnder = under;
            return true;
        },
        CopyTextBox);

    // --- text, not inherited ---
    add(L"text-decoration-line", false, false, [](Style &s, Values &v) { return (DecorationLine(v, s) || v.Fail(L"text-decoration-line is none, underline, overline or line-through")) && v.End(); }, CopyDecoration);
    add(L"text-decoration-style", false, false, [](Style &s, Values &v) { return (DecorationStyle(v, &s.decorationStyle) || v.Fail(L"text-decoration-style is solid, dashed or dotted")) && v.End(); }, Copy<BorderStyle, &Style::decorationStyle>);
    add(L"text-decoration-color", false, true,
        [](Style &s, Values &v) {
            bool current = false;
            if (!v.ColorValue(&s.decorationColor, &current) || !v.End()) return false;
            s.decorationCurrentColor = current;
            return true;
        },
        [](Style &t, const Style &f) {
            t.decorationColor = f.decorationColor;
            t.decorationCurrentColor = f.decorationCurrentColor;
        });
    add(L"text-decoration-thickness", false, true, [](Style &s, Values &v) { return DecorationThickness(v, &s.decorationThickness) && v.End(); }, Copy<L, &Style::decorationThickness>);
    add(L"text-decoration", false, true,
        [](Style &s, Values &v) {
            Style d = s;
            d.underline = d.overline = d.lineThrough = false;
            d.decorationStyle = BorderStyle::Solid;
            d.decorationCurrentColor = true;
            d.decorationColor = Color{};
            d.decorationThickness = Length::Auto();
            bool line = false, style = false, color = false, thick = false;
            while (!v.AtEnd()) {
                const size_t save = v.pos();
                if (!line && DecorationLine(v, d)) {
                    line = true;
                    continue;
                }
                if (!v.why().empty()) return false;
                v.Seek(save);
                if (!style && DecorationStyle(v, &d.decorationStyle)) {
                    style = true;
                    continue;
                }
                if (!v.why().empty()) return false;
                v.Seek(save);
                bool current = false;
                if (!color && v.ColorValue(&d.decorationColor, &current)) {
                    d.decorationCurrentColor = current;
                    color = true;
                    continue;
                }
                v.Seek(save);
                if (!thick && DecorationThickness(v, &d.decorationThickness)) {
                    thick = true;
                    continue;
                }
                return v.Fail(L"text-decoration is a line, a style, a colour and a thickness");
            }
            if (!line && !style && !color && !thick) return v.Fail(L"text-decoration needs a value");
            CopyDecoration(s, d);
            return true;
        },
        CopyDecoration);
    add(L"text-overflow", false, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"clip", L"ellipsis", L"-al-marquee"};
            static const TextOverflow kValues[] = {TextOverflow::Clip, TextOverflow::Ellipsis, TextOverflow::Marquee};
            std::wstring text;
            if (v.String(&text)) return v.Fail(L"text-overflow with a string is not supported: clip, ellipsis or -al-marquee");
            return Enum<TextOverflow, &Style::textOverflow>(s, v, kWords, kValues);
        },
        Copy<TextOverflow, &Style::textOverflow>);
    add(L"-al-marquee-speed", false, true, [](Style &s, Values &v) { return v.LengthValue(&s.marqueeSpeed, false, false) && v.End(); }, Copy<L, &Style::marqueeSpeed>);
    auto clamp = [](Style &s, Values &v) {
        if (v.Keyword(L"none")) return s.lineClamp = 0, v.End();
        int n = 0;
        if (!v.Integer(&n) || n < 1) return v.Fail(L"line-clamp is none or a whole number of lines");
        s.lineClamp = std::min(n, 1000);
        return v.End();
    };
    add(L"line-clamp", false, false, clamp, Copy<int, &Style::lineClamp>);
    add(L"-webkit-line-clamp", false, false, clamp, Copy<int, &Style::lineClamp>);
    add(L"vertical-align", false, true,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"baseline", L"sub", L"super", L"text-top", L"text-bottom", L"middle", L"top", L"bottom"};
            static const VerticalAlign kValues[] = {VerticalAlign::Baseline, VerticalAlign::Sub, VerticalAlign::Super, VerticalAlign::TextTop,
                                                    VerticalAlign::TextBottom, VerticalAlign::Middle, VerticalAlign::Top, VerticalAlign::Bottom};
            int i = 0;
            if (v.OneOf(kWords, &i)) {
                s.verticalAlign = kValues[i];
                s.verticalShift = Length{};
                return v.End();
            }
            Length l;
            if (!v.LengthValue(&l)) return v.Fail(L"vertical-align is baseline, middle, top, bottom, sub, super, text-top, text-bottom or a length");
            s.verticalAlign = VerticalAlign::Length;
            s.verticalShift = l;
            return v.End();
        },
        [](Style &t, const Style &f) {
            t.verticalAlign = f.verticalAlign;
            t.verticalShift = f.verticalShift;
        });

    // --- backgrounds and effects ---
    add(L"background-color", false, true,
        [](Style &s, Values &v) {
            bool current = false;
            Color c;
            if (!v.ColorValue(&c, &current) || !v.End()) return false;
            s.backgroundColor = current ? (v.context().parent ? s.color : s.color) : c;
            return true;
        },
        Copy<Color, &Style::backgroundColor>);
    add(L"background-image", false, false,
        [](Style &s, Values &v) {
            std::vector<Image> images;
            if (!ListOf(v, &images, [&](Image *out) { return v.ImageValue(out); })) return false;
            if (images.size() == 1 && images[0].kind == Image::Kind::None) images.clear();
            s.backgroundImage = images;
            return true;
        },
        Copy<std::vector<Image>, &Style::backgroundImage>);
    add(L"background-size", false, true, [](Style &s, Values &v) { return ListOf(v, &s.backgroundSize, [&](BackgroundSize *out) { return BackgroundSizeOf(v, out); }); }, Copy<std::vector<BackgroundSize>, &Style::backgroundSize>);
    add(L"background-position", false, true,
        [](Style &s, Values &v) {
            return ListOf(v, &s.backgroundPosition, [&](std::pair<Length, Length> *out) { return Position2(v, &out->first, &out->second); });
        },
        Copy<std::vector<std::pair<Length, Length>>, &Style::backgroundPosition>);
    add(L"background-repeat", false, false, [](Style &s, Values &v) { return ListOf(v, &s.backgroundRepeat, [&](std::pair<bool, bool> *out) { return RepeatOf(v, out); }); }, Copy<std::vector<std::pair<bool, bool>>, &Style::backgroundRepeat>);
    auto clip = [](Style &s, Values &v) { return ListOf(v, &s.backgroundClip, [&](BoxEdge *out) { return BoxEdgeOf(v, out, true); }); };
    add(L"background-clip", false, false, clip, Copy<std::vector<BoxEdge>, &Style::backgroundClip>);
    // The name browsers took background-clip: text under first, which gradient text is often written with.
    add(L"-webkit-background-clip", false, false, clip, Copy<std::vector<BoxEdge>, &Style::backgroundClip>);
    add(L"background-origin", false, false, [](Style &s, Values &v) { return ListOf(v, &s.backgroundOrigin, [&](BoxEdge *out) { return BoxEdgeOf(v, out); }); }, Copy<std::vector<BoxEdge>, &Style::backgroundOrigin>);
    add(L"background", false, true,
        [](Style &s, Values &v) {
            Style b = s;
            b.backgroundColor = Color{};
            b.backgroundImage.clear();
            b.backgroundSize.clear();
            b.backgroundPosition.clear();
            b.backgroundRepeat.clear();
            b.backgroundClip.clear();
            b.backgroundOrigin.clear();
            bool colored = false;
            bool more = true;
            while (more) {
                Image image;
                BackgroundSize size;
                std::pair<Length, Length> position{Length::Pct(0), Length::Pct(0)};
                std::pair<bool, bool> repeat{true, true};
                BoxEdge boxes[2] = {BoxEdge::Padding, BoxEdge::Border};
                int nboxes = 0;
                // `text` is the clip alone; a box written with it is the origin.
                bool text = false;
                bool hi = false, hp = false, hr = false, hc = false;
                while (!v.AtEnd()) {
                    const Token *t = v.Peek();
                    if (t->type == Token::Type::Comma) break;
                    const size_t save = v.pos();
                    if (!hi && (t->type == Token::Type::Function && !Same(t->text, L"rgb") && !Same(t->text, L"rgba") && !Same(t->text, L"hsl") &&
                                !Same(t->text, L"hsla") && !Same(t->text, L"color-mix") && !Same(t->text, L"calc"))) {
                        if (!v.ImageValue(&image)) return false;
                        hi = true;
                        continue;
                    }
                    if (!hi && v.Keyword(L"none")) {
                        hi = true;
                        continue;
                    }
                    if (!hr && RepeatOf(v, &repeat)) {
                        hr = true;
                        continue;
                    }
                    if (!v.why().empty()) return false;
                    v.Seek(save);
                    if (!text && nboxes < 2 && v.Keyword(L"text")) {
                        text = true;
                        continue;
                    }
                    if (nboxes < (text ? 1 : 2) && BoxEdgeOf(v, &boxes[nboxes])) {
                        ++nboxes;
                        continue;
                    }
                    if (!v.why().empty()) return false;
                    v.Seek(save);
                    if (!hp && (t->type == Token::Type::Dimension || t->type == Token::Type::Percentage || (t->type == Token::Type::Number && t->number == 0) ||
                                (t->type == Token::Type::Ident && (Same(t->text, L"left") || Same(t->text, L"right") || Same(t->text, L"top") ||
                                                                   Same(t->text, L"bottom") || Same(t->text, L"center"))))) {
                        if (!Position2(v, &position.first, &position.second)) return false;
                        hp = true;
                        if (v.Slash() && !BackgroundSizeOf(v, &size)) return v.Fail(L"background: a size follows the position after '/'");
                        continue;
                    }
                    bool current = false;
                    Color c;
                    if (!hc && v.ColorValue(&c, &current)) {
                        b.backgroundColor = current ? s.color : c;
                        hc = colored = true;
                        continue;
                    }
                    return v.Fail(L"background is an image, a position and size, a repeat, boxes and a colour");
                }
                b.backgroundImage.push_back(image);
                b.backgroundSize.push_back(size);
                b.backgroundPosition.push_back(position);
                b.backgroundRepeat.push_back(repeat);
                b.backgroundOrigin.push_back(nboxes > 0 ? boxes[0] : BoxEdge::Padding);
                b.backgroundClip.push_back(text ? BoxEdge::Text : nboxes > 1 ? boxes[1] : nboxes == 1 ? boxes[0] : BoxEdge::Border);
                more = v.Comma();
                if (more && colored) return v.Fail(L"background: the colour goes in the last layer");
            }
            if (!v.End()) return false;
            // Layers without an image are none.
            bool anyImage = false;
            for (const Image &i : b.backgroundImage)
                if (i.kind != Image::Kind::None) anyImage = true;
            if (!anyImage) b.backgroundImage.clear();
            CopyBackground(s, b);
            return true;
        },
        CopyBackground);
    add(L"box-shadow", false, true, [](Style &s, Values &v) { return Shadows(v, &s.boxShadow, true); }, Copy<std::vector<Shadow>, &Style::boxShadow>);
    add(L"opacity", false, true,
        [](Style &s, Values &v) {
            float n = 0;
            if (!v.NumberOrPercent(&n)) return v.Fail(L"opacity is a number or a percentage");
            s.opacity = std::clamp(n, 0.0f, 1.0f);
            return v.End();
        },
        Copy<float, &Style::opacity>);
    add(L"filter", false, true, [](Style &s, Values &v) { return Filters(v, &s.filter); }, Copy<std::vector<Filter>, &Style::filter>);
    add(L"backdrop-filter", false, true, [](Style &s, Values &v) { return Filters(v, &s.backdropFilter); }, Copy<std::vector<Filter>, &Style::backdropFilter>);
    add(L"mix-blend-mode", false, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"normal",     L"multiply",   L"screen",     L"overlay",    L"darken",   L"lighten",
                                                    L"color-dodge", L"color-burn", L"hard-light", L"soft-light", L"difference", L"exclusion",
                                                    L"hue",        L"saturation", L"color",      L"luminosity"};
            static const BlendMode kValues[] = {BlendMode::Normal,     BlendMode::Multiply,  BlendMode::Screen,     BlendMode::Overlay,
                                                BlendMode::Darken,     BlendMode::Lighten,   BlendMode::ColorDodge, BlendMode::ColorBurn,
                                                BlendMode::HardLight,  BlendMode::SoftLight, BlendMode::Difference, BlendMode::Exclusion,
                                                BlendMode::Hue,        BlendMode::Saturation, BlendMode::Color,     BlendMode::Luminosity};
            return Enum<BlendMode, &Style::blend>(s, v, kWords, kValues);
        },
        Copy<BlendMode, &Style::blend>);
    add(L"isolation", false, false,
        [](Style &s, Values &v) {
            if (v.Keyword(L"auto")) return s.isolate = false, v.End();
            if (v.Keyword(L"isolate")) return s.isolate = true, v.End();
            return v.Fail(L"isolation is auto or isolate");
        },
        Copy<bool, &Style::isolate>);

    // --- transforms ---
    add(L"transform", false, true, [](Style &s, Values &v) { return Transforms(v, &s.transform); }, Copy<std::vector<TransformFunction>, &Style::transform>);
    add(L"translate", false, true,
        [](Style &s, Values &v) {
            if (v.Keyword(L"none")) return s.translate.reset(), v.End();
            Length x, y;
            if (!v.LengthValue(&x)) return false;
            if (!v.AtEnd() && !v.LengthValue(&y)) return false;
            if (!v.AtEnd()) return v.Fail(L"3D translations are not supported");
            s.translate = std::make_pair(x, y);
            return true;
        },
        Copy<std::optional<std::pair<Length, Length>>, &Style::translate>);
    add(L"rotate", false, true,
        [](Style &s, Values &v) {
            if (v.Keyword(L"none")) return s.rotate.reset(), v.End();
            float deg = 0;
            if (v.Keyword(L"z")) {
            } else if (v.Keyword(L"x") || v.Keyword(L"y")) {
                return v.Fail(L"3D rotations are not supported");
            }
            if (!v.Angle(&deg)) return v.Fail(L"rotate is none or an angle: rotate: 30deg");
            if (!v.AtEnd()) return v.Fail(L"3D rotations are not supported");
            s.rotate = deg;
            return true;
        },
        Copy<std::optional<float>, &Style::rotate>);
    add(L"scale", false, true,
        [](Style &s, Values &v) {
            if (v.Keyword(L"none")) return s.scale.reset(), v.End();
            float x = 1, y = 1;
            if (!v.NumberOrPercent(&x)) return v.Fail(L"scale is none or one or two numbers");
            y = x;
            if (!v.AtEnd() && !v.NumberOrPercent(&y)) return v.Fail(L"scale is none or one or two numbers");
            if (!v.AtEnd()) return v.Fail(L"3D scaling is not supported");
            s.scale = std::make_pair(x, y);
            return true;
        },
        Copy<std::optional<std::pair<float, float>>, &Style::scale>);
    add(L"transform-origin", false, true,
        [](Style &s, Values &v) {
            if (!Position2(v, &s.originX, &s.originY)) return false;
            if (!v.AtEnd()) return v.Fail(L"transform-origin takes a horizontal and a vertical value; 3D origins are not supported");
            return true;
        },
        [](Style &t, const Style &f) {
            t.originX = f.originX;
            t.originY = f.originY;
        });

    // --- images ---
    add(L"object-fit", false, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"fill", L"contain", L"cover", L"none", L"scale-down"};
            static const ObjectFit kValues[] = {ObjectFit::Fill, ObjectFit::Contain, ObjectFit::Cover, ObjectFit::None, ObjectFit::ScaleDown};
            return Enum<ObjectFit, &Style::objectFit>(s, v, kWords, kValues);
        },
        Copy<ObjectFit, &Style::objectFit>);
    add(L"object-position", false, true,
        [](Style &s, Values &v) { return Position2(v, &s.objectX, &s.objectY) && v.End(); },
        [](Style &t, const Style &f) {
            t.objectX = f.objectX;
            t.objectY = f.objectY;
        });

    // --- motion ---
    add(L"transition-property", false, false,
        [](Style &s, Values &v) {
            if (v.Keyword(L"none")) return s.transitionProperty.clear(), v.End();
            return ListOf(v, &s.transitionProperty, [&](std::wstring *out) { return TransitionProperty(v, out); });
        },
        Copy<std::vector<std::wstring>, &Style::transitionProperty>);
    add(L"transition-duration", false, false, [](Style &s, Values &v) { return ListOf(v, &s.transitionDuration, [&](float *out) { return v.Time(out) && (*out >= 0 || v.Fail(L"a duration is not negative")); }); }, Copy<std::vector<float>, &Style::transitionDuration>);
    add(L"transition-delay", false, false, [](Style &s, Values &v) { return ListOf(v, &s.transitionDelay, [&](float *out) { return v.Time(out); }); }, Copy<std::vector<float>, &Style::transitionDelay>);
    add(L"transition-timing-function", false, false, [](Style &s, Values &v) { return ListOf(v, &s.transitionTiming, [&](Timing *out) { return v.TimingValue(out); }); }, Copy<std::vector<Timing>, &Style::transitionTiming>);
    add(L"transition", false, false,
        [](Style &s, Values &v) {
            Style t = s;
            t.transitionProperty.clear();
            t.transitionDuration.clear();
            t.transitionDelay.clear();
            t.transitionTiming.clear();
            bool none = false;
            if (!v.List([&] {
                    std::wstring property = L"all";
                    float duration = 0, delay = 0;
                    Timing timing;
                    bool hp = false, hd = false, hl = false, ht = false;
                    while (!v.AtEnd()) {
                        const Token *k = v.Peek();
                        if (k->type == Token::Type::Comma) break;
                        float seconds = 0;
                        if (v.Time(&seconds)) {
                            if (!hd) duration = seconds, hd = true;
                            else if (!hl) delay = seconds, hl = true;
                            else return v.Fail(L"a transition has one duration and one delay");
                            continue;
                        }
                        if (!ht && v.TimingValue(&timing)) {
                            ht = true;
                            continue;
                        }
                        if (!v.why().empty()) return false;
                        if (!hp && v.Keyword(L"none")) {
                            none = hp = true;
                            continue;
                        }
                        if (!hp && TransitionProperty(v, &property)) {
                            hp = true;
                            continue;
                        }
                        return v.Fail(v.why().empty() ? L"a transition is a property, a duration, a timing function and a delay" : v.why());
                    }
                    if (duration < 0) return v.Fail(L"a duration is not negative");
                    t.transitionProperty.push_back(property);
                    t.transitionDuration.push_back(duration);
                    t.transitionDelay.push_back(delay);
                    t.transitionTiming.push_back(timing);
                    return true;
                }))
                return false;
            if (!v.End()) return false;
            if (none) {
                if (t.transitionProperty.size() > 1) return v.Fail(L"transition: none stands alone");
                t.transitionProperty.clear();
            }
            CopyTransition(s, t);
            return true;
        },
        CopyTransition);
    add(L"animation-name", false, false,
        [](Style &s, Values &v) {
            if (v.Keyword(L"none")) return s.animationName.clear(), v.End();
            return ListOf(v, &s.animationName, [&](std::wstring *out) { return AnimationName(v, out); });
        },
        Copy<std::vector<std::wstring>, &Style::animationName>);
    add(L"animation-duration", false, false, [](Style &s, Values &v) { return ListOf(v, &s.animationDuration, [&](float *out) { return v.Time(out) && (*out >= 0 || v.Fail(L"a duration is not negative")); }); }, Copy<std::vector<float>, &Style::animationDuration>);
    add(L"animation-delay", false, false, [](Style &s, Values &v) { return ListOf(v, &s.animationDelay, [&](float *out) { return v.Time(out); }); }, Copy<std::vector<float>, &Style::animationDelay>);
    add(L"animation-timing-function", false, false, [](Style &s, Values &v) { return ListOf(v, &s.animationTiming, [&](Timing *out) { return v.TimingValue(out); }); }, Copy<std::vector<Timing>, &Style::animationTiming>);
    add(L"animation-iteration-count", false, false, [](Style &s, Values &v) { return ListOf(v, &s.animationIterations, [&](float *out) { return IterationCount(v, out); }); }, Copy<std::vector<float>, &Style::animationIterations>);
    add(L"animation-direction", false, false, [](Style &s, Values &v) { return ListOf(v, &s.animationDirection, [&](Animation::Direction *out) { return DirectionOf(v, out); }); }, Copy<std::vector<Animation::Direction>, &Style::animationDirection>);
    add(L"animation-fill-mode", false, false, [](Style &s, Values &v) { return ListOf(v, &s.animationFill, [&](Animation::Fill *out) { return FillOf(v, out); }); }, Copy<std::vector<Animation::Fill>, &Style::animationFill>);
    add(L"animation-play-state", false, false,
        [](Style &s, Values &v) {
            std::vector<char> paused;
            if (!ListOf(v, &paused, [&](char *out) {
                    bool p = false;
                    if (!PlayStateOf(v, &p)) return false;
                    *out = p;
                    return true;
                }))
                return false;
            s.animationPaused.assign(paused.begin(), paused.end());
            return true;
        },
        Copy<std::vector<bool>, &Style::animationPaused>);
    add(L"animation", false, false,
        [](Style &s, Values &v) {
            Style a = s;
            a.animationName.clear();
            a.animationDuration.clear();
            a.animationDelay.clear();
            a.animationTiming.clear();
            a.animationIterations.clear();
            a.animationDirection.clear();
            a.animationFill.clear();
            a.animationPaused.clear();
            bool none = false;
            if (!v.List([&] {
                    std::wstring name;
                    float duration = 0, delay = 0, iterations = 1;
                    Timing timing;
                    Animation::Direction direction = Animation::Direction::Normal;
                    Animation::Fill fill = Animation::Fill::None;
                    bool paused = false;
                    bool hn = false, hd = false, hl = false, ht = false, hi = false, hdir = false, hf = false, hs = false;
                    while (!v.AtEnd()) {
                        const Token *k = v.Peek();
                        if (k->type == Token::Type::Comma) break;
                        float seconds = 0;
                        if (v.Time(&seconds)) {
                            if (!hd) duration = seconds, hd = true;
                            else if (!hl) delay = seconds, hl = true;
                            else return v.Fail(L"an animation has one duration and one delay");
                            continue;
                        }
                        if (!ht && v.TimingValue(&timing)) {
                            ht = true;
                            continue;
                        }
                        if (!v.why().empty()) return false;
                        if (!hi && (k->type == Token::Type::Number || (k->type == Token::Type::Ident && Same(k->text, L"infinite")))) {
                            if (!IterationCount(v, &iterations)) return false;
                            hi = true;
                            continue;
                        }
                        if (!hdir && DirectionOf(v, &direction)) {
                            hdir = true;
                            continue;
                        }
                        if (!hf && FillOf(v, &fill)) {
                            if (fill == Animation::Fill::None && !hn) {
                                // "none" is a fill mode and a name: as CSS, the first is the fill.
                            }
                            hf = true;
                            continue;
                        }
                        if (!hs && PlayStateOf(v, &paused)) {
                            hs = true;
                            continue;
                        }
                        if (!hn && AnimationName(v, &name)) {
                            hn = true;
                            continue;
                        }
                        return v.Fail(v.why().empty() ? L"an animation is a name, a duration, a timing function, a delay, a count, a direction, a fill mode and a play state" : v.why());
                    }
                    if (!hn) {
                        if (hf && fill == Animation::Fill::None) none = true;
                        else return v.Fail(L"an animation names its @keyframes");
                    }
                    if (duration < 0) return v.Fail(L"a duration is not negative");
                    if (hn) a.animationName.push_back(name);
                    a.animationDuration.push_back(duration);
                    a.animationDelay.push_back(delay);
                    a.animationTiming.push_back(timing);
                    a.animationIterations.push_back(iterations);
                    a.animationDirection.push_back(direction);
                    a.animationFill.push_back(fill);
                    a.animationPaused.push_back(paused);
                    return true;
                }))
                return false;
            if (!v.End()) return false;
            if (none && !a.animationName.empty()) return v.Fail(L"animation: none stands alone");
            CopyAnimation(s, a);
            return true;
        },
        CopyAnimation);

    // --- SVG ---
    add(L"fill", true, true, [](Style &s, Values &v) { return (PaintOf(v, &s.fill) || v.Fail(v.why().empty() ? L"fill is none, a colour or url(#id)" : v.why())) && v.End(); }, Copy<Paint, &Style::fill>);
    add(L"stroke", true, true, [](Style &s, Values &v) { return (PaintOf(v, &s.stroke) || v.Fail(v.why().empty() ? L"stroke is none, a colour or url(#id)" : v.why())) && v.End(); }, Copy<Paint, &Style::stroke>);
    add(L"fill-opacity", true, true, [](Style &s, Values &v) { float n = 0; return (v.NumberOrPercent(&n) || v.Fail(L"fill-opacity is a number")) && (s.fillOpacity = std::clamp(n, 0.0f, 1.0f), v.End()); }, Copy<float, &Style::fillOpacity>);
    add(L"stroke-opacity", true, true, [](Style &s, Values &v) { float n = 0; return (v.NumberOrPercent(&n) || v.Fail(L"stroke-opacity is a number")) && (s.strokeOpacity = std::clamp(n, 0.0f, 1.0f), v.End()); }, Copy<float, &Style::strokeOpacity>);
    add(L"stroke-width", true, true, [](Style &s, Values &v) { return UserLength(v, &s.strokeWidth) && (s.strokeWidth >= 0 || v.Fail(L"stroke-width is not negative")) && v.End(); }, Copy<float, &Style::strokeWidth>);
    add(L"stroke-dasharray", true, true,
        [](Style &s, Values &v) {
            s.dashArray.clear();
            if (v.Keyword(L"none")) return v.End();
            while (!v.AtEnd()) {
                float n = 0;
                if (!UserLength(v, &n) || n < 0) return v.Fail(L"stroke-dasharray is none or lengths, not negative");
                s.dashArray.push_back(n);
                v.Comma();
            }
            if (s.dashArray.size() % 2) {
                const std::vector<float> once = s.dashArray;
                s.dashArray.insert(s.dashArray.end(), once.begin(), once.end());
            }
            return !s.dashArray.empty() || v.Fail(L"stroke-dasharray needs a value");
        },
        Copy<std::vector<float>, &Style::dashArray>);
    add(L"stroke-dashoffset", true, true, [](Style &s, Values &v) { return UserLength(v, &s.dashOffset) && v.End(); }, Copy<float, &Style::dashOffset>);
    add(L"stroke-linecap", true, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"butt", L"round", L"square"};
            static const LineCap kValues[] = {LineCap::Butt, LineCap::Round, LineCap::Square};
            return Enum<LineCap, &Style::lineCap>(s, v, kWords, kValues);
        },
        Copy<LineCap, &Style::lineCap>);
    add(L"stroke-linejoin", true, false,
        [](Style &s, Values &v) {
            static const wchar_t *const kWords[] = {L"miter", L"round", L"bevel"};
            static const LineJoin kValues[] = {LineJoin::Miter, LineJoin::Round, LineJoin::Bevel};
            return Enum<LineJoin, &Style::lineJoin>(s, v, kWords, kValues);
        },
        Copy<LineJoin, &Style::lineJoin>);

    // --- the rest ---
    add(L"pointer-events", true, false,
        [](Style &s, Values &v) {
            if (v.Keyword(L"auto")) return s.pointerEvents = true, v.End();
            if (v.Keyword(L"none")) return s.pointerEvents = false, v.End();
            return v.Fail(L"pointer-events is auto or none");
        },
        Copy<bool, &Style::pointerEvents>);
    add(L"accent-color", true, true,
        [](Style &s, Values &v) {
            if (v.Keyword(L"auto")) return s.accentAuto = true, v.End();
            bool current = false;
            Color c;
            if (!v.ColorValue(&c, &current) || !v.End()) return false;
            s.accentAuto = false;
            s.accentColor = current ? s.color : c;
            return true;
        },
        [](Style &t, const Style &f) {
            t.accentAuto = f.accentAuto;
            t.accentColor = f.accentColor;
        });
    auto appearance = [](Style &s, Values &v) {
        if (v.Keyword(L"auto")) return s.appearanceNone = false, v.End();
        if (v.Keyword(L"none")) return s.appearanceNone = true, v.End();
        return v.Fail(L"appearance is auto or none");
    };
    add(L"appearance", false, false, appearance, Copy<bool, &Style::appearanceNone>);
    add(L"-webkit-appearance", false, false, appearance, Copy<bool, &Style::appearanceNone>);
    add(L"content", false, false, Content,
        [](Style &t, const Style &f) {
            t.hasContent = f.hasContent;
            t.content = f.content;
        });
    return p;
}

}  // namespace

const std::vector<Property> &Properties() {
    static const std::vector<Property> kProperties = Make();
    return kProperties;
}

const Property *FindProperty(std::wstring_view name) {
    for (const Property &p : Properties())
        if (Same(name, p.name)) return &p;
    return nullptr;
}

void Inherit(Style &s, const Style &p) {
    for (const Property &prop : Properties())
        if (prop.inherited) prop.copy(s, p);
    s.custom = p.custom;
}

namespace {

// Properties CSS has that this module refuses, with what to write instead.
const struct {
    const wchar_t *name, *why;
} kUnsupported[] = {
    {L"float", L"float is not supported: use flex"},
    {L"clear", L"clear is not supported: use flex"},
    {L"grid", L"grid is not supported yet: use flex"},
    {L"grid-template", L"grid is not supported yet: use flex"},
    {L"grid-template-columns", L"grid is not supported yet: use flex"},
    {L"grid-template-rows", L"grid is not supported yet: use flex"},
    {L"grid-template-areas", L"grid is not supported yet: use flex"},
    {L"grid-area", L"grid is not supported yet: use flex"},
    {L"grid-column", L"grid is not supported yet: use flex"},
    {L"grid-row", L"grid is not supported yet: use flex"},
    {L"grid-auto-flow", L"grid is not supported yet: use flex"},
    {L"grid-auto-columns", L"grid is not supported yet: use flex"},
    {L"grid-auto-rows", L"grid is not supported yet: use flex"},
    {L"justify-items", L"justify-items has no effect in flex layout"},
    {L"justify-self", L"justify-self has no effect in flex layout: use margin-left: auto"},
    {L"columns", L"multi-column layout is not supported"},
    {L"column-count", L"multi-column layout is not supported"},
    {L"column-width", L"multi-column layout is not supported"},
    {L"table-layout", L"tables are not supported: use flex"},
    {L"mask", L"masks are not supported yet: use border-radius and overflow: hidden"},
    {L"mask-image", L"masks are not supported yet: use border-radius and overflow: hidden"},
    {L"clip-path", L"clip-path is not supported yet: use border-radius and overflow: hidden"},
    {L"outline", L"outline is not supported: use border or box-shadow"},
    {L"outline-width", L"outline is not supported: use border or box-shadow"},
    {L"outline-style", L"outline is not supported: use border or box-shadow"},
    {L"outline-color", L"outline is not supported: use border or box-shadow"},
    {L"outline-offset", L"outline is not supported: use border or box-shadow"},
    {L"cursor", L"cursor is not supported: the lock screen keeps its own pointer"},
    {L"user-select", L"user-select is not supported: nothing on the lock screen is selected"},
    {L"resize", L"resize is not supported: a panel's own resize attribute says how the person may resize it"},
    {L"perspective", L"3D transforms are not supported"},
    {L"transform-style", L"3D transforms are not supported"},
    {L"backface-visibility", L"3D transforms are not supported"},
    {L"direction", L"direction is not supported"},
    {L"unicode-bidi", L"unicode-bidi is not supported"},
    {L"writing-mode", L"writing-mode is not supported"},
    {L"text-indent", L"text-indent is not supported: use padding or margin"},
    {L"text-orientation", L"text-orientation is not supported"},
    {L"hyphens", L"hyphens is not supported"},
    {L"list-style", L"lists are not supported"},
    {L"will-change", L"will-change is not needed: AnimeLogon decides what to redraw"},
    {L"contain", L"contain is not supported"},
    {L"content-visibility", L"content-visibility is not supported"},
    {L"font-variant", L"font-variant is not supported: use font-variant-numeric or font-feature-settings"},
    {L"font-stretch", L"font-stretch is not supported: name the family"},
    {L"font-kerning", L"font-kerning is not supported"},
    {L"text-rendering", L"text-rendering is not supported"},
    {L"-webkit-font-smoothing", L"font smoothing is not supported"},
    {L"-webkit-text-fill-color", L"-webkit-text-fill-color is not supported: use color (color: transparent shows a background-clip: text background alone)"},
    {L"image-rendering", L"image-rendering is not supported"},
    {L"filter-function", L"filter-function is not a property"},
    {L"text-align-last", L"text-align-last is not supported"},
    {L"text-justify", L"text-justify is not supported"},
    {L"tab-size", L"tab-size is not supported"},
    {L"caret-color", L"nothing on the lock screen takes typing"},
    {L"scroll-behavior", L"a lock screen does not scroll"},
    {L"overscroll-behavior", L"a lock screen does not scroll"},
    {L"touch-action", L"touch-action is not supported"},
    {L"transition-behavior", L"transition-behavior is not supported"},
    {L"animation-composition", L"animation-composition is not supported"},
    {L"animation-timeline", L"animation-timeline is not supported"},
    {L"border-image", L"border-image is not supported"},
    {L"border-collapse", L"tables are not supported"},
    {L"border-spacing", L"tables are not supported"},
    {L"vertical-align-last", L"vertical-align-last is not a property"},
    {L"zoom", L"zoom is not supported: use scale"},
};

}  // namespace

const wchar_t *Unsupported(std::wstring_view name) {
    for (const auto &u : kUnsupported)
        if (Same(name, u.name)) return u.why;
    return nullptr;
}

std::vector<std::pair<std::wstring, std::wstring>> UnsupportedList() {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    for (const auto &u : kUnsupported) out.emplace_back(u.name, u.why);
    return out;
}

}  // namespace animelogon::css::detail
