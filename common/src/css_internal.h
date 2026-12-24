// What the three parts of the style module share (css.h): CSS's tokens, a cursor that reads
// values from them, and the table of properties. css_values.cpp tokenizes and reads values,
// css_properties.cpp holds the properties, css.cpp reads sheets, matches selectors and cascades.
#pragma once

#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "animelogon/css.h"

namespace animelogon::css::detail {

// --- tokens (CSS Syntax Level 3, as much as a component's styles use) ----------------------------

struct Token {
    enum class Type : uint8_t {
        Ident, Function, AtKeyword, Hash, String, Number, Percentage, Dimension, Whitespace, Delim,
        Colon, Semicolon, Comma, OpenParen, CloseParen, OpenSquare, CloseSquare, OpenCurly, CloseCurly,
        Placeholder,  // kPlaceholder: an expression of a style="..." template, not yet evaluated
        Bad,          // an unterminated string or url
    };
    Type type = Type::Delim;
    std::wstring text;    // Ident, Function (without '('), AtKeyword, Hash (without the marks), String, Dimension's unit, Delim
    double number = 0.0;  // Number, Percentage, Dimension
    bool integer = false; // the number was written without a fraction or an exponent
    bool hashId = false;  // a Hash that could be an id (#name rather than #123)
    int line = 1;
};

// Tokens of `text`, comments left out. `line` is the line the text starts on.
std::vector<Token> Tokenize(std::wstring_view text, int line);
// The text tokens stand for again, as CSS would serialize them (for custom properties' values).
std::wstring Serialize(const std::vector<Token> &tokens, size_t from, size_t to);

// --- reading values ---------------------------------------------------------------------------

// What a value is read against: the element's font size (for em), and for font-size itself its
// parent's. Percentages of font-size and line-height are resolved here too.
struct Context {
    Length fontSize = Length::Rem(1);        // the element's (font-size: its parent's)
    Length parentFontSize = Length::Rem(1);
    const Style *parent = nullptr;
    bool svg = false;  // an SVG element: plain numbers are user units where lengths are taken
    // Read at import (IsValue): a url() of one expression, url(kPlaceholder), is taken as it will be
    // once filled in. Computed, it never is.
    bool import = false;
    // The pictures from data a url() may name, computed (Sources::pictures); none at import.
    const std::set<std::wstring> *pictures = nullptr;
};

// A cursor over one value's tokens (a declaration's value, or a function's arguments).
class Values {
public:
    Values(const std::vector<Token> &tokens, size_t begin, size_t end, const Context &context)
        : t_(tokens), pos_(begin), end_(end), c_(context) {}

    const Context &context() const { return c_; }
    // The rest of the value read against another context (which must outlive the cursor).
    Values Rest(const Context &context) const { return Values(t_, pos_, end_, context); }
    void SkipSpace();
    bool AtEnd();  // nothing but whitespace left
    bool End() { return AtEnd() || Fail(L"there is more than the value"); }
    const Token *Peek();  // the next token, whitespace skipped; null at the end
    const Token *Next();
    size_t pos() const { return pos_; }
    void Seek(size_t pos) { pos_ = pos; }
    bool Comma();         // a comma next: taken
    bool Slash();         // a '/' next: taken
    bool Ident(std::wstring *out);
    bool Keyword(const wchar_t *word);  // that identifier next, case-insensitively: taken
    // One of `words`, as its index.
    template <size_t N>
    bool OneOf(const wchar_t *const (&words)[N], int *index) {
        for (size_t i = 0; i < N; ++i)
            if (Keyword(words[i])) return *index = (int)i, true;
        return false;
    }
    bool Number(float *out);                  // a plain number (or calc() of numbers)
    bool Integer(int *out);
    bool NumberOrPercent(float *out);         // a number, or a percentage as a share (50% = 0.5)
    bool Percent(float *out);                 // a percentage, 0..100
    // A length or a percentage (calc() included). `percent` false refuses percentages; `negative`
    // false refuses negative values; `unitless` takes a plain number as user units (SVG) when the
    // context is an SVG element, else only 0.
    bool LengthValue(Length *out, bool percent = true, bool negative = true);
    // Whether `l` may be kept as a value: false, with the reason, for one that takes more than kMaxCalcSteps to
    // work out. LengthValue asks this of what it reads; whoever adds a font size to a length afterwards asks again.
    bool Kept(const Length &l);
    bool Angle(float *degrees, bool zero = true);  // deg, grad, rad, turn; a bare 0 when `zero`
    bool Time(float *seconds);
    bool ColorValue(Color *out, bool *current);
    bool ImageValue(Image *out);
    bool ShadowValue(Shadow *out, bool box);
    bool TimingValue(Timing *out);
    bool String(std::wstring *out);
    // A comma-separated list, each item read by `item` (which returns false for a bad item).
    template <class F>
    bool List(F item) {
        do {
            if (!item()) return false;
        } while (Comma());
        return true;
    }

    // The reason the value was refused, once something failed.
    const std::wstring &why() const { return why_; }
    bool Fail(const std::wstring &why) {
        if (why_.empty()) why_ = why;
        return false;
    }

private:
    // The calc(), min(), max() or clamp() that is next, whole. What one may hold is bounded (kMaxCalcDepth,
    // kMaxCalcValues): reading it, working it out, comparing two and letting one go all go as deep as its tree does.
    bool Calc(std::shared_ptr<const css::Calc> *out, bool *isNumber);
    bool CalcSum(size_t end, std::shared_ptr<const css::Calc> *out, bool *isNumber);
    bool CalcProduct(size_t end, std::shared_ptr<const css::Calc> *out, bool *isNumber);
    bool CalcValue(size_t end, std::shared_ptr<const css::Calc> *out, bool *isNumber);
    size_t Closing(size_t open) const;  // the index of the ')' that closes the function at `open`
    bool GradientValue(const Token &function, css::Gradient *out);
    bool StopList(css::Gradient *out, bool angles, size_t end);
    bool Rgb(size_t end, Color *out);
    bool Hsl(size_t end, Color *out);
    bool Mix(size_t end, Color *out);

    const std::vector<Token> &t_;
    size_t pos_, end_;
    const Context &c_;
    std::wstring why_;
    // In the calc() being read: how many parentheses and functions the cursor is inside, and the values met so far.
    int calcDepth_ = 0, calcValues_ = 0;
    int mixDepth_ = 0;  // how many color-mix() this cursor's value is inside (kMaxMixDepth)
};

// A position, as background-position, object-position, transform-origin and gradients' `at` take
// it: one or two values (keywords in either order, or lengths), or four (edges and offsets).
bool PositionValue(Values &v, Length *x, Length *y);
// A Length that is `scale` times `l`; the sum of two; for calc() trees, a node over them.
Length Scaled(const Length &l, float scale);
Length Sum(const Length &a, const Length &b);
// A named colour (CSS Color 4's 148 names, transparent), case-insensitive.
bool NamedColor(std::wstring_view name, Color *out);
// An identifier compared as CSS compares keywords: ASCII case-insensitively.
bool Same(std::wstring_view a, const wchar_t *b);

// --- properties -------------------------------------------------------------------------------

struct Property {
    const wchar_t *name;
    bool inherited;
    bool animatable;
    // Reads the value (the cursor holds only it) into `style`; false with the cursor's why.
    bool (*apply)(Style &style, Values &value);
    // Copies the property's fields (all its longhands', for a shorthand) from `from` to `to`.
    void (*copy)(Style &to, const Style &from);
};

const Property *FindProperty(std::wstring_view name);
const std::vector<Property> &Properties();
// The inherited properties' fields copied from `parent` to `style` (custom properties included).
void Inherit(Style &style, const Style &parent);
// A property that is not supported, with what to write instead; null for one that is not CSS at all
// or that is supported.
const wchar_t *Unsupported(std::wstring_view name);
std::vector<std::pair<std::wstring, std::wstring>> UnsupportedList();

}  // namespace animelogon::css::detail
