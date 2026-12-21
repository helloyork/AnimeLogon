// CSS tokens and values for the style module (css.h): the tokenizer, and reading lengths, colours,
// angles, times, gradients, shadows and timing functions from a value's tokens.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cwctype>

#include "css_internal.h"

namespace animelogon::css {

// --- Length, Color, Timing -------------------------------------------------------------------

bool Length::HasPercent() const {
    if (pct != 0.0f) return true;
    if (!calc) return false;
    std::vector<const Calc *> todo{calc.get()};
    while (!todo.empty()) {
        const Calc *n = todo.back();
        todo.pop_back();
        if (n->op == Calc::Op::Value && !n->isNumber && n->value.pct != 0.0f) return true;
        for (const auto &a : n->args) todo.push_back(a.get());
    }
    return false;
}

namespace {

float Resolve(const Calc &n, float em, float basis, float width, float height, bool *number) {
    *number = n.isNumber;
    switch (n.op) {
        case Calc::Op::Value:
            return n.isNumber ? n.number : n.value.Px(em, basis, width, height);
        case Calc::Op::Add:
        case Calc::Op::Sub:
        case Calc::Op::Mul:
        case Calc::Op::Div: {
            bool na = false, nb = false;
            const float a = Resolve(*n.args[0], em, basis, width, height, &na);
            const float b = Resolve(*n.args[1], em, basis, width, height, &nb);
            *number = na && nb;
            if (n.op == Calc::Op::Add) return a + b;
            if (n.op == Calc::Op::Sub) return a - b;
            if (n.op == Calc::Op::Mul) return a * b;
            return b != 0.0f ? a / b : 0.0f;
        }
        case Calc::Op::Min:
        case Calc::Op::Max: {
            float best = 0.0f;
            for (size_t i = 0; i < n.args.size(); ++i) {
                bool k = false;
                const float v = Resolve(*n.args[i], em, basis, width, height, &k);
                if (i == 0) *number = k;
                best = i == 0 ? v : n.op == Calc::Op::Min ? std::min(best, v) : std::max(best, v);
            }
            return best;
        }
        case Calc::Op::Clamp: {
            bool k = false;
            const float lo = Resolve(*n.args[0], em, basis, width, height, &k);
            const float v = Resolve(*n.args[1], em, basis, width, height, &k);
            const float hi = Resolve(*n.args[2], em, basis, width, height, &k);
            *number = k;
            return std::max(lo, std::min(v, hi));
        }
    }
    return 0.0f;
}

}  // namespace

float Length::Px(float em, float basis, float width, float height) const {
    if (kind != Kind::Value) return 0.0f;
    const float small = std::min(width, height), large = std::max(width, height);
    float v = rem * em + pct * basis / 100.0f + vw * width / 100.0f + vh * height / 100.0f + vmin * small / 100.0f +
              vmax * large / 100.0f;
    if (calc) {
        bool number = false;
        v += Resolve(*calc, em, basis, width, height, &number);
    }
    // Always a number: a length worked out past what a float holds comes to nothing, rather than to an
    // infinity that whoever lays out or draws with it would have to expect.
    return std::isfinite(v) ? v : 0.0f;
}

namespace {

bool SameCalc(const std::shared_ptr<const Calc> &a, const std::shared_ptr<const Calc> &b) {
    if (a == b) return true;
    if (!a || !b) return false;
    if (a->op != b->op || a->isNumber != b->isNumber || a->number != b->number || a->value != b->value ||
        a->args.size() != b->args.size())
        return false;
    for (size_t i = 0; i < a->args.size(); ++i)
        if (!SameCalc(a->args[i], b->args[i])) return false;
    return true;
}

}  // namespace

bool operator==(const Length &a, const Length &b) {
    return a.kind == b.kind && a.rem == b.rem && a.pct == b.pct && a.vw == b.vw && a.vh == b.vh && a.vmin == b.vmin &&
           a.vmax == b.vmax && SameCalc(a.calc, b.calc);
}

uint32_t Color::Argb() const {
    auto byte = [](float v) { return (uint32_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
    return byte(a) << 24 | byte(r) << 16 | byte(g) << 8 | byte(b);
}

bool operator==(const Color &a, const Color &b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

float Timing::At(float t) const {
    t = std::clamp(t, 0.0f, 1.0f);
    if (kind == Kind::Steps) {
        // CSS Easing: the step the time is in, over as many jumps as the position makes.
        const int jumps = jump == Jump::None ? steps - 1 : jump == Jump::Both ? steps + 1 : steps;
        if (jumps <= 0) return t;
        float step = std::floor(t * steps);
        if (jump == Jump::Start || jump == Jump::Both) step += 1.0f;
        return std::min(step, (float)jumps) / jumps;
    }
    if (x1 == y1 && x2 == y2) return t;  // linear
    // The curve's x(s) solved for t by Newton's method, falling back to bisection, then y(s).
    auto bez = [](float s, float p1, float p2) {
        const float u = 1.0f - s;
        return 3.0f * u * u * s * p1 + 3.0f * u * s * s * p2 + s * s * s;
    };
    auto slope = [](float s, float p1, float p2) {
        const float u = 1.0f - s;
        return 3.0f * u * u * p1 + 6.0f * u * s * (p2 - p1) + 3.0f * s * s * (1.0f - p2);
    };
    float s = t;
    for (int i = 0; i < 8; ++i) {
        const float x = bez(s, x1, x2) - t;
        if (std::fabs(x) < 1e-5f) return bez(s, y1, y2);
        const float d = slope(s, x1, x2);
        if (std::fabs(d) < 1e-6f) break;
        s -= x / d;
    }
    float lo = 0.0f, hi = 1.0f;
    s = t;
    for (int i = 0; i < 40; ++i) {
        const float x = bez(s, x1, x2);
        if (std::fabs(x - t) < 1e-5f) break;
        if (x < t) lo = s;
        else hi = s;
        s = (lo + hi) / 2.0f;
    }
    return bez(s, y1, y2);
}

namespace detail {

// --- tokenizer -------------------------------------------------------------------------------

namespace {

bool IsSpace(wchar_t c) { return c == L' ' || c == L'\t' || c == L'\n' || c == L'\r' || c == L'\f'; }
bool IsDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }
bool IsHex(wchar_t c) { return IsDigit(c) || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'); }
bool IsNameStart(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_' || c >= 0x80; }
bool IsName(wchar_t c) { return IsNameStart(c) || IsDigit(c) || c == L'-'; }

}  // namespace

std::vector<Token> Tokenize(std::wstring_view s, int line) {
    std::vector<Token> out;
    size_t i = 0;
    auto at = [&](size_t k) -> wchar_t { return i + k < s.size() ? s[i + k] : L'\0'; };
    auto validEscape = [&](size_t k) { return at(k) == L'\\' && at(k + 1) != L'\n' && at(k + 1) != L'\0'; };
    auto startsName = [&](size_t k) {
        const wchar_t c = at(k);
        if (IsNameStart(c) || validEscape(k)) return true;
        if (c == L'-') return IsNameStart(at(k + 1)) || at(k + 1) == L'-' || validEscape(k + 1);
        return false;
    };
    auto startsNumber = [&](size_t k) {
        const wchar_t c = at(k);
        if (IsDigit(c)) return true;
        if (c == L'.') return IsDigit(at(k + 1));
        if (c == L'+' || c == L'-') return IsDigit(at(k + 1)) || (at(k + 1) == L'.' && IsDigit(at(k + 2)));
        return false;
    };
    auto escape = [&]() -> wchar_t {
        ++i;  // the backslash
        if (IsHex(at(0))) {
            unsigned v = 0;
            for (int n = 0; n < 6 && IsHex(at(0)); ++n, ++i) v = v * 16 + (IsDigit(at(0)) ? at(0) - L'0' : (std::towlower(at(0)) - L'a' + 10));
            if (IsSpace(at(0))) ++i;
            return v == 0 || v > 0xFFFF || (v >= 0xD800 && v <= 0xDFFF) ? 0xFFFD : (wchar_t)v;
        }
        return s[i++];
    };
    auto name = [&]() {
        std::wstring n;
        while (i < s.size()) {
            if (IsName(at(0))) n += s[i++];
            else if (validEscape(0)) n += escape();
            else break;
        }
        return n;
    };
    while (i < s.size()) {
        const size_t start = i;
        const wchar_t c = s[i];
        Token t;
        t.line = line;
        if (c == L'/' && at(1) == L'*') {
            const size_t end = s.find(L"*/", i + 2);
            const size_t stop = end == std::wstring_view::npos ? s.size() : end + 2;
            line += (int)std::count(s.begin() + i, s.begin() + stop, L'\n');
            i = stop;
            continue;
        }
        if (IsSpace(c)) {
            while (i < s.size() && IsSpace(s[i])) {
                if (s[i] == L'\n') ++line;
                ++i;
            }
            t.type = Token::Type::Whitespace;
            t.text = L" ";
            out.push_back(std::move(t));
            continue;
        }
        if (c == kPlaceholder) {
            t.type = Token::Type::Placeholder;
            t.text = std::wstring(1, c);
            ++i;
            out.push_back(std::move(t));
            continue;
        }
        if (c == L'"' || c == L'\'') {
            ++i;
            t.type = Token::Type::String;
            while (true) {
                if (i >= s.size()) break;
                const wchar_t d = s[i];
                if (d == c) {
                    ++i;
                    break;
                }
                if (d == L'\n') {
                    t.type = Token::Type::Bad;
                    break;
                }
                if (d == L'\\') {
                    if (at(1) == L'\n') {
                        i += 2;
                        ++line;
                    } else if (at(1) == L'\0') {
                        ++i;
                    } else {
                        t.text += escape();
                    }
                    continue;
                }
                t.text += d;
                ++i;
            }
            out.push_back(std::move(t));
            continue;
        }
        if (c == L'#' && (IsName(at(1)) || validEscape(1))) {
            ++i;
            t.hashId = startsName(0);
            t.type = Token::Type::Hash;
            t.text = name();
            out.push_back(std::move(t));
            continue;
        }
        if (startsNumber(0)) {
            std::wstring digits;
            bool integer = true;
            if (c == L'+' || c == L'-') digits += s[i++];
            while (IsDigit(at(0))) digits += s[i++];
            if (at(0) == L'.' && IsDigit(at(1))) {
                integer = false;
                digits += s[i++];
                while (IsDigit(at(0))) digits += s[i++];
            }
            if ((at(0) == L'e' || at(0) == L'E') &&
                (IsDigit(at(1)) || ((at(1) == L'+' || at(1) == L'-') && IsDigit(at(2))))) {
                integer = false;
                digits += s[i++];
                if (at(0) == L'+' || at(0) == L'-') digits += s[i++];
                while (IsDigit(at(0))) digits += s[i++];
            }
            // As large as a float holds and no larger: a numeral past that would read as infinity, and what is
            // worked out from infinity is soon no number at all.
            t.number = std::clamp(std::wcstod(digits.c_str(), nullptr), -(double)FLT_MAX, (double)FLT_MAX);
            t.integer = integer;
            if (startsName(0)) {
                t.type = Token::Type::Dimension;
                t.text = name();
            } else if (at(0) == L'%') {
                ++i;
                t.type = Token::Type::Percentage;
            } else {
                t.type = Token::Type::Number;
            }
            out.push_back(std::move(t));
            continue;
        }
        if (startsName(0)) {
            t.text = name();
            if (at(0) == L'(') {
                ++i;
                t.type = Token::Type::Function;
                // url(...) without quotes holds its address as it is, up to ')'.
                if (Same(t.text, L"url")) {
                    size_t k = i;
                    while (k < s.size() && IsSpace(s[k])) ++k;
                    if (k < s.size() && s[k] != L'"' && s[k] != L'\'') {
                        out.push_back(t);
                        Token address;
                        address.line = line;
                        address.type = Token::Type::String;
                        const size_t close = s.find(L')', k);
                        const size_t end = close == std::wstring_view::npos ? s.size() : close;
                        address.text = std::wstring(s.substr(k, end - k));
                        while (!address.text.empty() && IsSpace(address.text.back())) address.text.pop_back();
                        if (close == std::wstring_view::npos || address.text.find_first_of(L" \t\n\"'(") != std::wstring::npos)
                            address.type = Token::Type::Bad;
                        out.push_back(std::move(address));
                        i = end;
                        if (i < s.size()) {
                            Token closing;
                            closing.line = line;
                            closing.type = Token::Type::CloseParen;
                            closing.text = L")";
                            out.push_back(std::move(closing));
                            ++i;
                        }
                        continue;
                    }
                }
            } else {
                t.type = Token::Type::Ident;
            }
            out.push_back(std::move(t));
            continue;
        }
        if (c == L'@' && startsName(1)) {
            ++i;
            t.type = Token::Type::AtKeyword;
            t.text = name();
            out.push_back(std::move(t));
            continue;
        }
        ++i;
        switch (c) {
            case L'(': t.type = Token::Type::OpenParen; break;
            case L')': t.type = Token::Type::CloseParen; break;
            case L'[': t.type = Token::Type::OpenSquare; break;
            case L']': t.type = Token::Type::CloseSquare; break;
            case L'{': t.type = Token::Type::OpenCurly; break;
            case L'}': t.type = Token::Type::CloseCurly; break;
            case L',': t.type = Token::Type::Comma; break;
            case L':': t.type = Token::Type::Colon; break;
            case L';': t.type = Token::Type::Semicolon; break;
            default: t.type = Token::Type::Delim; break;
        }
        t.text = std::wstring(s.substr(start, 1));
        out.push_back(std::move(t));
    }
    return out;
}

std::wstring Serialize(const std::vector<Token> &tokens, size_t from, size_t to) {
    std::wstring out;
    auto number = [](double v) {
        wchar_t buffer[64];
        swprintf(buffer, 64, L"%.9g", v);
        return std::wstring(buffer);
    };
    for (size_t i = from; i < to && i < tokens.size(); ++i) {
        const Token &t = tokens[i];
        switch (t.type) {
            case Token::Type::Ident: out += t.text; break;
            case Token::Type::Function: out += t.text + L"("; break;
            case Token::Type::AtKeyword: out += L"@" + t.text; break;
            case Token::Type::Hash: out += L"#" + t.text; break;
            case Token::Type::String: {
                out += L'"';
                for (wchar_t c : t.text) {
                    if (c == L'"' || c == L'\\') out += L'\\';
                    out += c;
                }
                out += L'"';
                break;
            }
            case Token::Type::Number: out += number(t.number); break;
            case Token::Type::Percentage: out += number(t.number) + L"%"; break;
            case Token::Type::Dimension: out += number(t.number) + t.text; break;
            case Token::Type::Whitespace: out += L' '; break;
            default: out += t.text; break;
        }
    }
    return out;
}

bool Same(std::wstring_view a, const wchar_t *b) {
    size_t i = 0;
    for (; i < a.size() && b[i]; ++i) {
        wchar_t x = a[i], y = b[i];
        if (x >= L'A' && x <= L'Z') x += 32;
        if (y >= L'A' && y <= L'Z') y += 32;
        if (x != y) return false;
    }
    return i == a.size() && !b[i];
}

// --- lengths -----------------------------------------------------------------------------------

Length Scaled(const Length &l, float k) {
    Length out = l;
    out.rem *= k;
    out.pct *= k;
    out.vw *= k;
    out.vh *= k;
    out.vmin *= k;
    out.vmax *= k;
    if (l.calc) {
        auto n = std::make_shared<Calc>();
        n->op = Calc::Op::Mul;
        n->args.push_back(l.calc);
        auto f = std::make_shared<Calc>();
        f->isNumber = true;
        f->number = k;
        n->args.push_back(f);
        out.calc = n;
    }
    return out;
}

Length Sum(const Length &a, const Length &b) {
    Length out;
    out.rem = a.rem + b.rem;
    out.pct = a.pct + b.pct;
    out.vw = a.vw + b.vw;
    out.vh = a.vh + b.vh;
    out.vmin = a.vmin + b.vmin;
    out.vmax = a.vmax + b.vmax;
    if (a.calc && b.calc) {
        auto n = std::make_shared<Calc>();
        n->op = Calc::Op::Add;
        n->args = {a.calc, b.calc};
        out.calc = n;
    } else {
        out.calc = a.calc ? a.calc : b.calc;
    }
    return out;
}

namespace {

// Takes the steps of working `n` out from `*left`, those of the trees its lengths hold included, and says whether
// there were enough. It goes no deeper than the steps it is given, whatever the tree.
bool Spend(const Calc &n, int *left) {
    if (--*left < 0) return false;
    if (n.op == Calc::Op::Value) return n.isNumber || !n.value.calc || Spend(*n.value.calc, left);
    for (const auto &a : n.args)
        if (!Spend(*a, left)) return false;
    return true;
}

}  // namespace

// --- the cursor -----------------------------------------------------------------------------------

bool Values::Kept(const Length &l) {
    if (!l.calc) return true;
    int left = kMaxCalcSteps;
    return Spend(*l.calc, &left) ||
           Fail(L"the length takes too many steps to work out: each em of a font size written as min(), max() or clamp() holds all of it");
}

void Values::SkipSpace() {
    while (pos_ < end_ && t_[pos_].type == Token::Type::Whitespace) ++pos_;
}

bool Values::AtEnd() {
    SkipSpace();
    return pos_ >= end_;
}

const Token *Values::Peek() {
    SkipSpace();
    return pos_ < end_ ? &t_[pos_] : nullptr;
}

const Token *Values::Next() {
    const Token *t = Peek();
    if (t) ++pos_;
    return t;
}

bool Values::Comma() {
    const Token *t = Peek();
    if (!t || t->type != Token::Type::Comma) return false;
    ++pos_;
    return true;
}

bool Values::Slash() {
    const Token *t = Peek();
    if (!t || t->type != Token::Type::Delim || t->text != L"/") return false;
    ++pos_;
    return true;
}

bool Values::Ident(std::wstring *out) {
    const Token *t = Peek();
    if (!t || t->type != Token::Type::Ident) return false;
    *out = t->text;
    ++pos_;
    return true;
}

bool Values::Keyword(const wchar_t *word) {
    const Token *t = Peek();
    if (!t || t->type != Token::Type::Ident || !Same(t->text, word)) return false;
    ++pos_;
    return true;
}

size_t Values::Closing(size_t open) const {
    int depth = 0;
    for (size_t i = open; i < end_; ++i) {
        const Token::Type type = t_[i].type;
        if (type == Token::Type::Function || type == Token::Type::OpenParen) ++depth;
        else if (type == Token::Type::CloseParen && --depth == 0) return i;
    }
    return end_;
}

bool Values::String(std::wstring *out) {
    const Token *t = Peek();
    if (!t || t->type != Token::Type::String) return false;
    *out = t->text;
    ++pos_;
    return true;
}

// calc(), min(), max() and clamp(): + and - between products, * and / between values.
bool Values::CalcValue(size_t end, std::shared_ptr<const css::Calc> *out, bool *isNumber) {
    // One level deeper for as long as this value is being read, whichever way it is left.
    struct Level {
        int &depth;
        explicit Level(int &d) : depth(d) { ++depth; }
        ~Level() { --depth; }
    } level(calcDepth_);
    SkipSpace();
    if (pos_ >= end) return Fail(L"calc() is missing a value");
    const Token &t = t_[pos_];
    // Parentheses and functions count toward how deep it goes, everything else toward how many values it holds.
    if (t.type == Token::Type::OpenParen || t.type == Token::Type::Function) {
        if (calcDepth_ > kMaxCalcDepth) return Fail(L"calc() nests too deeply");
    } else if (++calcValues_ > kMaxCalcValues) {
        return Fail(L"calc() holds too many values");
    }
    auto node = std::make_shared<css::Calc>();
    if (t.type == Token::Type::OpenParen) {
        const size_t close = Closing(pos_);
        ++pos_;
        if (!CalcSum(close, out, isNumber)) return false;
        SkipSpace();
        if (pos_ != close) return Fail(L"calc(): ')' is expected");
        ++pos_;
        return true;
    }
    if (t.type == Token::Type::Function) {
        const size_t close = Closing(pos_);
        if (close >= end) return Fail(L"calc(): a function is not closed");
        if (Same(t.text, L"calc")) {
            ++pos_;
            if (!CalcSum(close, out, isNumber)) return false;
            SkipSpace();
            if (pos_ != close) return Fail(L"calc(): ')' is expected");
            ++pos_;
            return true;
        }
        const bool min = Same(t.text, L"min"), max = Same(t.text, L"max"), clamp = Same(t.text, L"clamp");
        if (!min && !max && !clamp) return Fail(t.text + L"() cannot be used in calc()");
        ++pos_;
        node->op = min ? css::Calc::Op::Min : max ? css::Calc::Op::Max : css::Calc::Op::Clamp;
        bool first = true;
        while (true) {
            std::shared_ptr<const css::Calc> arg;
            bool number = false;
            if (!CalcSum(close, &arg, &number)) return false;
            if (first) *isNumber = number;
            else if (number != *isNumber) return Fail(t.text + L"() mixes numbers and lengths");
            first = false;
            node->args.push_back(arg);
            SkipSpace();
            if (pos_ < close && t_[pos_].type == Token::Type::Comma) {
                ++pos_;
                continue;
            }
            break;
        }
        if (pos_ != close) return Fail(t.text + L"(): ',' or ')' is expected");
        ++pos_;
        if (clamp && node->args.size() != 3) return Fail(L"clamp() takes three values");
        *out = node;
        return true;
    }
    if (t.type == Token::Type::Number) {
        ++pos_;
        node->isNumber = true;
        node->number = (float)t.number;
        *isNumber = true;
        *out = node;
        return true;
    }
    if (t.type == Token::Type::Dimension || t.type == Token::Type::Percentage) {
        Values one(t_, pos_, pos_ + 1, c_);
        Length l;
        if (!one.LengthValue(&l)) return Fail(one.why());
        ++pos_;
        node->value = l;
        *isNumber = false;
        *out = node;
        return true;
    }
    return Fail(L"calc() takes numbers, lengths and percentages");
}

bool Values::CalcProduct(size_t end, std::shared_ptr<const css::Calc> *out, bool *isNumber) {
    if (!CalcValue(end, out, isNumber)) return false;
    while (true) {
        // The space before a + or - is the sum's to see, so it is left where it is unless a * or /
        // follows it.
        const size_t before = pos_;
        SkipSpace();
        if (pos_ >= end || t_[pos_].type != Token::Type::Delim || (t_[pos_].text != L"*" && t_[pos_].text != L"/")) {
            pos_ = before;
            return true;
        }
        const bool divide = t_[pos_].text == L"/";
        ++pos_;
        std::shared_ptr<const css::Calc> right;
        bool number = false;
        if (!CalcValue(end, &right, &number)) return false;
        if (divide && !number) return Fail(L"calc() divides only by a number");
        if (!divide && !number && !*isNumber) return Fail(L"calc() multiplies a length only by a number");
        if (divide && number && right->op == css::Calc::Op::Value && right->number == 0.0f) return Fail(L"calc() divides by zero");
        auto node = std::make_shared<css::Calc>();
        node->op = divide ? css::Calc::Op::Div : css::Calc::Op::Mul;
        node->args = {*out, right};
        *isNumber = *isNumber && number;
        *out = node;
    }
}

bool Values::CalcSum(size_t end, std::shared_ptr<const css::Calc> *out, bool *isNumber) {
    if (!CalcProduct(end, out, isNumber)) return false;
    while (true) {
        const size_t before = pos_;
        SkipSpace();
        const bool spaced = pos_ > before;
        if (pos_ >= end) return true;
        const Token &t = t_[pos_];
        if (t.type != Token::Type::Delim || (t.text != L"+" && t.text != L"-")) {
            if ((t.type == Token::Type::Number || t.type == Token::Type::Dimension || t.type == Token::Type::Percentage) &&
                spaced && t.number < 0)
                return Fail(L"calc() needs spaces around + and -");
            return true;
        }
        if (!spaced || pos_ + 1 >= end || t_[pos_ + 1].type != Token::Type::Whitespace) return Fail(L"calc() needs spaces around + and -");
        const bool minus = t.text == L"-";
        ++pos_;
        std::shared_ptr<const css::Calc> right;
        bool number = false;
        if (!CalcProduct(end, &right, &number)) return false;
        if (number != *isNumber) return Fail(L"calc() adds a number to a length");
        auto node = std::make_shared<css::Calc>();
        node->op = minus ? css::Calc::Op::Sub : css::Calc::Op::Add;
        node->args = {*out, right};
        *out = node;
    }
}

namespace {

// Whether a calc() tree gives a plain number rather than a length.
bool IsNumberTree(const Calc &n) {
    if (n.op == Calc::Op::Value) return n.isNumber;
    if (n.op == Calc::Op::Mul) return IsNumberTree(*n.args[0]) && IsNumberTree(*n.args[1]);
    if (n.op == Calc::Op::Div || n.op == Calc::Op::Add || n.op == Calc::Op::Sub) return IsNumberTree(*n.args[0]) && IsNumberTree(*n.args[1]);
    for (const auto &a : n.args)
        if (!IsNumberTree(*a)) return false;
    return true;
}

// Folds `n`, a tree whose leaves are known to be numbers or lengths, scaling a length by a number
// on whichever side the number is.
bool FoldTyped(const Calc &n, bool isNumber, Length *length, float *number) {
    switch (n.op) {
        case Calc::Op::Value:
            if (n.isNumber) *number = n.number;
            else *length = n.value;
            return !n.value.calc;
        case Calc::Op::Add:
        case Calc::Op::Sub: {
            Length a, b;
            float x = 0, y = 0;
            if (!FoldTyped(*n.args[0], isNumber, &a, &x) || !FoldTyped(*n.args[1], isNumber, &b, &y)) return false;
            *number = n.op == Calc::Op::Add ? x + y : x - y;
            *length = Sum(a, n.op == Calc::Op::Add ? b : Scaled(b, -1.0f));
            return true;
        }
        case Calc::Op::Mul:
        case Calc::Op::Div: {
            const bool ln = IsNumberTree(*n.args[0]), rn = IsNumberTree(*n.args[1]);
            Length a, b;
            float x = 0, y = 0;
            if (!FoldTyped(*n.args[0], ln, &a, &x) || !FoldTyped(*n.args[1], rn, &b, &y)) return false;
            if (n.op == Calc::Op::Div) {
                if (y == 0.0f) return false;
                *number = x / y;
                *length = Scaled(a, 1.0f / y);
                return true;
            }
            *number = x * y;
            *length = ln ? Scaled(b, x) : Scaled(a, y);
            return true;
        }
        default:
            return false;
    }
}

}  // namespace

bool Values::Calc(std::shared_ptr<const css::Calc> *out, bool *isNumber) {
    calcDepth_ = 0, calcValues_ = 0;
    return CalcValue(end_, out, isNumber);
}

bool Values::Number(float *out) {
    const Token *t = Peek();
    if (!t) return false;
    if (t->type == Token::Type::Number) {
        *out = (float)t->number;
        ++pos_;
        return true;
    }
    if (t->type == Token::Type::Function && (Same(t->text, L"calc") || Same(t->text, L"min") || Same(t->text, L"max") || Same(t->text, L"clamp"))) {
        const size_t start = pos_;
        std::shared_ptr<const css::Calc> tree;
        bool number = false;
        if (!Calc(&tree, &number)) return false;
        if (!number) {
            pos_ = start;
            return Fail(L"a number is expected");
        }
        bool k = false;
        *out = Resolve(*tree, 0, 0, 0, 0, &k);
        if (!std::isfinite(*out)) {
            pos_ = start;
            return Fail(L"calc() here comes to no number");
        }
        return true;
    }
    return false;
}

bool Values::Integer(int *out) {
    const Token *t = Peek();
    if (!t || t->type != Token::Type::Number || !t->integer) return false;
    *out = (int)std::clamp(t->number, -1e9, 1e9);
    ++pos_;
    return true;
}

bool Values::Percent(float *out) {
    const Token *t = Peek();
    if (!t || t->type != Token::Type::Percentage) return false;
    *out = (float)t->number;
    ++pos_;
    return true;
}

bool Values::NumberOrPercent(float *out) {
    float p = 0;
    if (Percent(&p)) return *out = p / 100.0f, true;
    return Number(out);
}

bool Values::LengthValue(Length *out, bool percent, bool negative) {
    const Token *t = Peek();
    if (!t) return Fail(L"a length is missing");
    Length l;
    if (t->type == Token::Type::Number) {
        if (t->number != 0.0) return Fail(L"a length needs a unit, such as 0.5em");
        ++pos_;
        *out = l;
        return true;
    }
    if (t->type == Token::Type::Percentage) {
        if (!percent) return Fail(L"this takes a length, not a percentage");
        if (!negative && t->number < 0) return Fail(L"this cannot be negative");
        l.pct = (float)t->number;
        ++pos_;
        *out = l;
        return true;
    }
    if (t->type == Token::Type::Dimension) {
        const float n = (float)t->number;
        const std::wstring &u = t->text;
        if (!negative && n < 0) return Fail(L"this cannot be negative");
        if (Same(u, L"em")) l = Scaled(c_.fontSize, n);
        else if (Same(u, L"rem")) l.rem = n;
        else if (Same(u, L"px")) l.rem = n / 16.0f;
        else if (Same(u, L"pt")) l.rem = n * 4.0f / 3.0f / 16.0f;
        else if (Same(u, L"pc")) l.rem = n;
        else if (Same(u, L"in")) l.rem = n * 6.0f;
        else if (Same(u, L"cm")) l.rem = n * 96.0f / 2.54f / 16.0f;
        else if (Same(u, L"mm")) l.rem = n * 96.0f / 25.4f / 16.0f;
        else if (Same(u, L"q")) l.rem = n * 96.0f / 101.6f / 16.0f;
        else if (Same(u, L"vw")) l.vw = n;
        else if (Same(u, L"vh")) l.vh = n;
        else if (Same(u, L"vmin")) l.vmin = n;
        else if (Same(u, L"vmax")) l.vmax = n;
        else return Fail(L"the unit " + u + L" is not supported: use em, rem, px, % or vw/vh");
        if (!Kept(l)) return false;
        ++pos_;
        *out = l;
        return true;
    }
    if (t->type == Token::Type::Function && (Same(t->text, L"calc") || Same(t->text, L"min") || Same(t->text, L"max") || Same(t->text, L"clamp"))) {
        std::shared_ptr<const css::Calc> tree;
        bool number = false;
        if (!Calc(&tree, &number)) return false;
        Length folded;
        float k = 0;
        if (number) {
            bool unused = false;
            if (Resolve(*tree, 0, 0, 0, 0, &unused) != 0.0f) return Fail(L"calc() here gives a length, not a number");
            *out = l;
            return true;
        }
        if (FoldTyped(*tree, false, &folded, &k)) {
            if (!percent && folded.pct != 0.0f) return Fail(L"this takes a length, not a percentage");
            *out = folded;
            return true;
        }
        l.calc = tree;
        if (!Kept(l)) return false;
        if (!percent && l.HasPercent()) return Fail(L"this takes a length, not a percentage");
        *out = l;
        return true;
    }
    return Fail(L"a length is expected");
}

bool Values::Angle(float *degrees, bool zero) {
    const Token *t = Peek();
    if (!t) return false;
    if (t->type == Token::Type::Number && zero && t->number == 0.0) {
        ++pos_;
        return *degrees = 0.0f, true;
    }
    if (t->type != Token::Type::Dimension) return false;
    const float n = (float)t->number;
    if (Same(t->text, L"deg")) *degrees = n;
    else if (Same(t->text, L"grad")) *degrees = n * 0.9f;
    else if (Same(t->text, L"rad")) *degrees = n * 180.0f / 3.14159265f;
    else if (Same(t->text, L"turn")) *degrees = n * 360.0f;
    else return false;
    ++pos_;
    return true;
}

bool Values::Time(float *seconds) {
    const Token *t = Peek();
    if (!t || t->type != Token::Type::Dimension) return false;
    if (Same(t->text, L"s")) *seconds = (float)t->number;
    else if (Same(t->text, L"ms")) *seconds = (float)t->number / 1000.0f;
    else return false;
    ++pos_;
    return true;
}

// --- colours -----------------------------------------------------------------------------------

namespace {

struct Named {
    const wchar_t *name;
    uint32_t rgb;
};
// CSS Color 4's named colours.
const Named kNamed[] = {
    {L"aliceblue", 0xF0F8FF}, {L"antiquewhite", 0xFAEBD7}, {L"aqua", 0x00FFFF}, {L"aquamarine", 0x7FFFD4},
    {L"azure", 0xF0FFFF}, {L"beige", 0xF5F5DC}, {L"bisque", 0xFFE4C4}, {L"black", 0x000000},
    {L"blanchedalmond", 0xFFEBCD}, {L"blue", 0x0000FF}, {L"blueviolet", 0x8A2BE2}, {L"brown", 0xA52A2A},
    {L"burlywood", 0xDEB887}, {L"cadetblue", 0x5F9EA0}, {L"chartreuse", 0x7FFF00}, {L"chocolate", 0xD2691E},
    {L"coral", 0xFF7F50}, {L"cornflowerblue", 0x6495ED}, {L"cornsilk", 0xFFF8DC}, {L"crimson", 0xDC143C},
    {L"cyan", 0x00FFFF}, {L"darkblue", 0x00008B}, {L"darkcyan", 0x008B8B}, {L"darkgoldenrod", 0xB8860B},
    {L"darkgray", 0xA9A9A9}, {L"darkgreen", 0x006400}, {L"darkgrey", 0xA9A9A9}, {L"darkkhaki", 0xBDB76B},
    {L"darkmagenta", 0x8B008B}, {L"darkolivegreen", 0x556B2F}, {L"darkorange", 0xFF8C00}, {L"darkorchid", 0x9932CC},
    {L"darkred", 0x8B0000}, {L"darksalmon", 0xE9967A}, {L"darkseagreen", 0x8FBC8F}, {L"darkslateblue", 0x483D8B},
    {L"darkslategray", 0x2F4F4F}, {L"darkslategrey", 0x2F4F4F}, {L"darkturquoise", 0x00CED1}, {L"darkviolet", 0x9400D3},
    {L"deeppink", 0xFF1493}, {L"deepskyblue", 0x00BFFF}, {L"dimgray", 0x696969}, {L"dimgrey", 0x696969},
    {L"dodgerblue", 0x1E90FF}, {L"firebrick", 0xB22222}, {L"floralwhite", 0xFFFAF0}, {L"forestgreen", 0x228B22},
    {L"fuchsia", 0xFF00FF}, {L"gainsboro", 0xDCDCDC}, {L"ghostwhite", 0xF8F8FF}, {L"gold", 0xFFD700},
    {L"goldenrod", 0xDAA520}, {L"gray", 0x808080}, {L"green", 0x008000}, {L"greenyellow", 0xADFF2F},
    {L"grey", 0x808080}, {L"honeydew", 0xF0FFF0}, {L"hotpink", 0xFF69B4}, {L"indianred", 0xCD5C5C},
    {L"indigo", 0x4B0082}, {L"ivory", 0xFFFFF0}, {L"khaki", 0xF0E68C}, {L"lavender", 0xE6E6FA},
    {L"lavenderblush", 0xFFF0F5}, {L"lawngreen", 0x7CFC00}, {L"lemonchiffon", 0xFFFACD}, {L"lightblue", 0xADD8E6},
    {L"lightcoral", 0xF08080}, {L"lightcyan", 0xE0FFFF}, {L"lightgoldenrodyellow", 0xFAFAD2}, {L"lightgray", 0xD3D3D3},
    {L"lightgreen", 0x90EE90}, {L"lightgrey", 0xD3D3D3}, {L"lightpink", 0xFFB6C1}, {L"lightsalmon", 0xFFA07A},
    {L"lightseagreen", 0x20B2AA}, {L"lightskyblue", 0x87CEFA}, {L"lightslategray", 0x778899}, {L"lightslategrey", 0x778899},
    {L"lightsteelblue", 0xB0C4DE}, {L"lightyellow", 0xFFFFE0}, {L"lime", 0x00FF00}, {L"limegreen", 0x32CD32},
    {L"linen", 0xFAF0E6}, {L"magenta", 0xFF00FF}, {L"maroon", 0x800000}, {L"mediumaquamarine", 0x66CDAA},
    {L"mediumblue", 0x0000CD}, {L"mediumorchid", 0xBA55D3}, {L"mediumpurple", 0x9370DB}, {L"mediumseagreen", 0x3CB371},
    {L"mediumslateblue", 0x7B68EE}, {L"mediumspringgreen", 0x00FA9A}, {L"mediumturquoise", 0x48D1CC}, {L"mediumvioletred", 0xC71585},
    {L"midnightblue", 0x191970}, {L"mintcream", 0xF5FFFA}, {L"mistyrose", 0xFFE4E1}, {L"moccasin", 0xFFE4B5},
    {L"navajowhite", 0xFFDEAD}, {L"navy", 0x000080}, {L"oldlace", 0xFDF5E6}, {L"olive", 0x808000},
    {L"olivedrab", 0x6B8E23}, {L"orange", 0xFFA500}, {L"orangered", 0xFF4500}, {L"orchid", 0xDA70D6},
    {L"palegoldenrod", 0xEEE8AA}, {L"palegreen", 0x98FB98}, {L"paleturquoise", 0xAFEEEE}, {L"palevioletred", 0xDB7093},
    {L"papayawhip", 0xFFEFD5}, {L"peachpuff", 0xFFDAB9}, {L"peru", 0xCD853F}, {L"pink", 0xFFC0CB},
    {L"plum", 0xDDA0DD}, {L"powderblue", 0xB0E0E6}, {L"purple", 0x800080}, {L"rebeccapurple", 0x663399},
    {L"red", 0xFF0000}, {L"rosybrown", 0xBC8F8F}, {L"royalblue", 0x4169E1}, {L"saddlebrown", 0x8B4513},
    {L"salmon", 0xFA8072}, {L"sandybrown", 0xF4A460}, {L"seagreen", 0x2E8B57}, {L"seashell", 0xFFF5EE},
    {L"sienna", 0xA0522D}, {L"silver", 0xC0C0C0}, {L"skyblue", 0x87CEEB}, {L"slateblue", 0x6A5ACD},
    {L"slategray", 0x708090}, {L"slategrey", 0x708090}, {L"snow", 0xFFFAFA}, {L"springgreen", 0x00FF7F},
    {L"steelblue", 0x4682B4}, {L"tan", 0xD2B48C}, {L"teal", 0x008080}, {L"thistle", 0xD8BFD8},
    {L"tomato", 0xFF6347}, {L"turquoise", 0x40E0D0}, {L"violet", 0xEE82EE}, {L"wheat", 0xF5DEB3},
    {L"white", 0xFFFFFF}, {L"whitesmoke", 0xF5F5F5}, {L"yellow", 0xFFFF00}, {L"yellowgreen", 0x9ACD32},
};

float Hue(float p, float q, float t) {
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.0f / 6) return p + (q - p) * 6 * t;
    if (t < 1.0f / 2) return q;
    if (t < 2.0f / 3) return p + (q - p) * (2.0f / 3 - t) * 6;
    return p;
}

}  // namespace

bool NamedColor(std::wstring_view name, Color *out) {
    if (Same(name, L"transparent")) return *out = Color{}, true;
    for (const Named &n : kNamed) {
        if (Same(name, n.name)) {
            *out = Color::Rgba(((n.rgb >> 16) & 0xFF) / 255.0f, ((n.rgb >> 8) & 0xFF) / 255.0f, (n.rgb & 0xFF) / 255.0f);
            return true;
        }
    }
    return false;
}

// rgb(r g b / a) or rgb(r, g, b, a): numbers 0..255 or percentages, alpha a share or a percentage.
bool Values::Rgb(size_t end, Color *out) {
    Values in(t_, pos_, end, c_);
    float v[4] = {0, 0, 0, 1};
    bool percent = false, legacy = false;
    for (int i = 0; i < 3; ++i) {
        if (i > 0) {
            if (in.Comma()) {
                if (i == 1) legacy = true;
                else if (!legacy) return Fail(L"rgb() mixes commas and spaces");
            } else if (legacy) {
                return Fail(L"rgb(): ',' is expected");
            }
        }
        float p = 0;
        if (in.Percent(&p)) {
            if (i > 0 && !percent) return Fail(L"rgb() mixes numbers and percentages");
            percent = true;
            v[i] = p / 100.0f;
        } else if (in.Number(&p)) {
            if (percent) return Fail(L"rgb() mixes numbers and percentages");
            v[i] = p / 255.0f;
        } else {
            return Fail(L"rgb() takes three numbers or percentages");
        }
    }
    if (legacy ? in.Comma() : in.Slash()) {
        if (!in.NumberOrPercent(&v[3])) return Fail(L"rgb(): the alpha is a number or a percentage");
    }
    if (!in.AtEnd()) return Fail(L"rgb() takes three values and an alpha");
    *out = Color::Rgba(std::clamp(v[0], 0.0f, 1.0f), std::clamp(v[1], 0.0f, 1.0f), std::clamp(v[2], 0.0f, 1.0f),
                       std::clamp(v[3], 0.0f, 1.0f));
    return true;
}

bool Values::Hsl(size_t end, Color *out) {
    Values in(t_, pos_, end, c_);
    float h = 0, s = 0, l = 0, a = 1;
    if (!in.Angle(&h, true) && !in.Number(&h)) return Fail(L"hsl() starts with a hue");
    const bool legacy = in.Comma();
    if (!in.Percent(&s)) return Fail(L"hsl(): saturation is a percentage");
    if (legacy && !in.Comma()) return Fail(L"hsl(): ',' is expected");
    if (!in.Percent(&l)) return Fail(L"hsl(): lightness is a percentage");
    if (legacy ? in.Comma() : in.Slash()) {
        if (!in.NumberOrPercent(&a)) return Fail(L"hsl(): the alpha is a number or a percentage");
    }
    if (!in.AtEnd()) return Fail(L"hsl() takes a hue, a saturation, a lightness and an alpha");
    h = std::fmod(std::fmod(h, 360.0f) + 360.0f, 360.0f) / 360.0f;
    s = std::clamp(s / 100.0f, 0.0f, 1.0f);
    l = std::clamp(l / 100.0f, 0.0f, 1.0f);
    const float q = l < 0.5f ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
    *out = Color::Rgba(Hue(p, q, h + 1.0f / 3), Hue(p, q, h), Hue(p, q, h - 1.0f / 3), std::clamp(a, 0.0f, 1.0f));
    return true;
}

// color-mix(in srgb, a [p], b [q]): the two mixed in sRGB with their alpha premultiplied.
bool Values::Mix(size_t end, Color *out) {
    Values in(t_, pos_, end, c_);
    // A colour mixed from mixed colours is read one inside the other, so how many may be is bounded.
    in.mixDepth_ = mixDepth_ + 1;
    if (in.mixDepth_ > kMaxMixDepth) return Fail(L"color-mix() nests too deeply");
    if (!in.Keyword(L"in")) return Fail(L"color-mix() starts with in srgb");
    if (!in.Keyword(L"srgb")) return Fail(L"color-mix() mixes in srgb only");
    if (!in.Comma()) return Fail(L"color-mix(in srgb, ...): ',' is expected");
    Color c[2];
    float p[2] = {-1, -1};
    for (int i = 0; i < 2; ++i) {
        if (i == 1 && !in.Comma()) return Fail(L"color-mix() takes two colours");
        bool current = false;
        float share = 0;
        const bool before = in.Percent(&share);
        if (!in.ColorValue(&c[i], &current)) return Fail(in.why().empty() ? L"color-mix() takes two colours" : in.why());
        if (current) return Fail(L"color-mix() cannot mix currentColor: give the colour, or a var() holding it");
        if (before || in.Percent(&share)) p[i] = share / 100.0f;
    }
    if (!in.AtEnd()) return Fail(L"color-mix() takes two colours");
    if (p[0] < 0 && p[1] < 0) p[0] = p[1] = 0.5f;
    else if (p[0] < 0) p[0] = 1 - p[1];
    else if (p[1] < 0) p[1] = 1 - p[0];
    const float total = p[0] + p[1];
    if (total <= 0) return Fail(L"color-mix(): the shares add up to nothing");
    const float scale = std::min(total, 1.0f);
    const float w0 = p[0] / total, w1 = p[1] / total;
    const float a = c[0].a * w0 + c[1].a * w1;
    Color m;
    if (a > 0) {
        m.r = (c[0].r * c[0].a * w0 + c[1].r * c[1].a * w1) / a;
        m.g = (c[0].g * c[0].a * w0 + c[1].g * c[1].a * w1) / a;
        m.b = (c[0].b * c[0].a * w0 + c[1].b * c[1].a * w1) / a;
    }
    m.a = a * scale;
    *out = m;
    return true;
}

bool Values::ColorValue(Color *out, bool *current) {
    *current = false;
    const Token *t = Peek();
    if (!t) return Fail(L"a colour is missing");
    if (t->type == Token::Type::Hash) {
        const std::wstring &h = t->text;
        auto hex = [](wchar_t c) { return c <= L'9' ? c - L'0' : (std::towlower(c) - L'a' + 10); };
        if (!std::all_of(h.begin(), h.end(), IsHex)) return Fail(L"#" + h + L" is not a colour");
        float v[4] = {0, 0, 0, 1};
        if (h.size() == 3 || h.size() == 4) {
            for (size_t i = 0; i < h.size(); ++i) v[i] = hex(h[i]) * 17 / 255.0f;
        } else if (h.size() == 6 || h.size() == 8) {
            for (size_t i = 0; i < h.size() / 2; ++i) v[i] = (hex(h[2 * i]) * 16 + hex(h[2 * i + 1])) / 255.0f;
        } else {
            return Fail(L"#" + h + L" is not a colour: #rgb, #rgba, #rrggbb or #rrggbbaa");
        }
        ++pos_;
        *out = Color::Rgba(v[0], v[1], v[2], v[3]);
        return true;
    }
    if (t->type == Token::Type::Ident) {
        if (Same(t->text, L"currentcolor")) {
            ++pos_;
            *current = true;
            return true;
        }
        if (!NamedColor(t->text, out)) return Fail(t->text + L" is not a colour");
        ++pos_;
        return true;
    }
    if (t->type == Token::Type::Function) {
        const size_t open = pos_, close = Closing(open);
        if (close >= end_) return Fail(t->text + L"() is not closed");
        const std::wstring name = t->text;
        pos_ = open + 1;
        bool ok;
        if (Same(name, L"rgb") || Same(name, L"rgba")) ok = Rgb(close, out);
        else if (Same(name, L"hsl") || Same(name, L"hsla")) ok = Hsl(close, out);
        else if (Same(name, L"color-mix")) ok = Mix(close, out);
        else ok = Fail(name + L"() is not a colour function AnimeLogon reads: use #hex, rgb(), hsl() or color-mix()");
        pos_ = close + 1;
        return ok;
    }
    return Fail(L"a colour is expected");
}

// --- images ------------------------------------------------------------------------------------

// A position: one or two values, keywords or lengths, or four (edges with offsets).
bool PositionValue(Values &v, Length *x, Length *y) {
    struct Part {
        int axis = 0;  // 0 either (center or a length), 1 horizontal keyword, 2 vertical keyword
        Length offset;
        bool keyword = false, far = false, center = false;
    };
    std::vector<Part> parts;
    while (parts.size() < 4) {
        const size_t save = v.pos();
        Part p;
        if (v.Keyword(L"left")) p.axis = 1, p.keyword = true;
        else if (v.Keyword(L"right")) p.axis = 1, p.keyword = true, p.far = true;
        else if (v.Keyword(L"top")) p.axis = 2, p.keyword = true;
        else if (v.Keyword(L"bottom")) p.axis = 2, p.keyword = true, p.far = true;
        else if (v.Keyword(L"center")) p.keyword = true, p.center = true;
        else {
            const Token *t = v.Peek();
            if (!t || !(t->type == Token::Type::Dimension || t->type == Token::Type::Percentage ||
                        (t->type == Token::Type::Number && t->number == 0) || t->type == Token::Type::Function))
                break;
            if (!v.LengthValue(&p.offset)) {
                v.Seek(save);
                break;
            }
        }
        parts.push_back(p);
    }
    if (parts.empty()) return v.Fail(L"a position is expected");
    auto at = [](const Part &p) {
        if (p.center) return Length::Pct(50);
        if (p.keyword) return Length::Pct(p.far ? 100.0f : 0.0f);
        return p.offset;
    };
    if (parts.size() == 1) {
        const Part &p = parts[0];
        if (p.axis == 2) *x = Length::Pct(50), *y = at(p);
        else *x = at(p), *y = Length::Pct(50);
        return true;
    }
    if (parts.size() == 2) {
        Part a = parts[0], b = parts[1];
        if (a.axis == 2 || b.axis == 1) std::swap(a, b);
        if (a.axis == 2 || b.axis == 1) return v.Fail(L"a position has one horizontal and one vertical value");
        *x = at(a);
        *y = at(b);
        return true;
    }
    if (parts.size() == 4) {
        // keyword offset keyword offset: offsets from those edges.
        auto edge = [&](const Part &k, const Part &o, Length *out) {
            if (!k.keyword || k.center || o.keyword) return false;
            *out = k.far ? Sum(Length::Pct(100), Scaled(o.offset, -1)) : o.offset;
            return true;
        };
        Part k1 = parts[0], o1 = parts[1], k2 = parts[2], o2 = parts[3];
        if (k1.axis == 2) std::swap(k1, k2), std::swap(o1, o2);
        if (k1.axis != 1 || k2.axis != 2 || !edge(k1, o1, x) || !edge(k2, o2, y)) return v.Fail(L"a four-value position is: left 1em top 2em");
        return true;
    }
    return v.Fail(L"a position takes one, two or four values");
}


bool Values::StopList(css::Gradient *out, bool angles, size_t end) {
    Values in(t_, pos_, end, c_);
    bool needColor = true;
    while (true) {
        ColorStop stop;
        bool current = false;
        const size_t save = in.pos();
        if (in.ColorValue(&stop.color, &current)) {
            if (current) return Fail(L"a gradient's colours cannot be currentColor: give the colour, or a var() holding it");
            auto position = [&](ColorStop *s) {
                float deg = 0;
                if (angles && in.Angle(&deg, false)) return s->degrees = deg, true;
                const Token *t = in.Peek();
                if (!t || t->type == Token::Type::Comma) return false;
                Length l;
                if (!in.LengthValue(&l)) return false;
                s->at = l;
                return true;
            };
            position(&stop);
            out->stops.push_back(stop);
            ColorStop second = stop;
            second.at.reset();
            second.degrees.reset();
            if (position(&second)) out->stops.push_back(second);
            needColor = false;
        } else {
            in.Seek(save);
            if (needColor) return Fail(in.why().empty() ? L"a gradient needs colour stops" : in.why());
            ColorStop hint;
            hint.hint = true;
            Length l;
            float deg = 0;
            if (angles && in.Angle(&deg, false)) hint.degrees = deg;
            else if (in.LengthValue(&l)) hint.at = l;
            else return Fail(L"a gradient's stop is a colour with its position");
            out->stops.push_back(hint);
            needColor = true;
        }
        if (in.AtEnd()) break;
        if (!in.Comma()) return Fail(L"a gradient's stops are apart by commas");
    }
    if (needColor) return Fail(L"a gradient ends with a colour");
    size_t colors = 0;
    for (const ColorStop &s : out->stops)
        if (!s.hint) ++colors;
    if (colors < 1) return Fail(L"a gradient needs colour stops");
    return true;
}

bool Values::GradientValue(const Token &function, css::Gradient *out) {
    std::wstring name = function.text;
    for (wchar_t &c : name) c = (wchar_t)std::towlower(c);
    if (name.rfind(L"repeating-", 0) == 0) {
        out->repeating = true;
        name = name.substr(10);
    }
    const size_t open = pos_, close = Closing(open);
    if (close >= end_) return Fail(function.text + L"() is not closed");
    Values in(t_, open + 1, close, c_);
    if (name == L"linear-gradient") {
        out->kind = css::Gradient::Kind::Linear;
        float deg = 0;
        if (in.Angle(&deg, false)) {
            out->angle = deg;
            if (!in.Comma()) return Fail(L"linear-gradient(): ',' after the angle");
        } else if (in.Keyword(L"to")) {
            for (int i = 0; i < 2; ++i) {
                if (in.Keyword(L"left")) out->cornerX = -1;
                else if (in.Keyword(L"right")) out->cornerX = 1;
                else if (in.Keyword(L"top")) out->cornerY = -1;
                else if (in.Keyword(L"bottom")) out->cornerY = 1;
                else if (i == 0) return Fail(L"linear-gradient(to ...) names a side or a corner");
            }
            if (out->cornerX && !out->cornerY) out->angle = out->cornerX > 0 ? 90.0f : 270.0f, out->cornerX = 0;
            else if (out->cornerY && !out->cornerX) out->angle = out->cornerY > 0 ? 180.0f : 0.0f, out->cornerY = 0;
            if (!in.Comma()) return Fail(L"linear-gradient(): ',' after the direction");
        }
    } else if (name == L"radial-gradient") {
        out->kind = css::Gradient::Kind::Radial;
        bool any = false;
        for (int i = 0; i < 3; ++i) {
            if (in.Keyword(L"circle")) out->circle = true, any = true;
            else if (in.Keyword(L"ellipse")) out->circle = false, any = true;
            else if (in.Keyword(L"closest-side")) out->extent = css::Gradient::Extent::ClosestSide, any = true;
            else if (in.Keyword(L"farthest-side")) out->extent = css::Gradient::Extent::FarthestSide, any = true;
            else if (in.Keyword(L"closest-corner")) out->extent = css::Gradient::Extent::ClosestCorner, any = true;
            else if (in.Keyword(L"farthest-corner")) out->extent = css::Gradient::Extent::FarthestCorner, any = true;
            else {
                const Token *t = in.Peek();
                if (t && (t->type == Token::Type::Dimension || t->type == Token::Type::Percentage)) {
                    Length a;
                    if (!in.LengthValue(&a, true, false)) return Fail(in.why());
                    out->extent = css::Gradient::Extent::Explicit;
                    out->radiusX = out->radiusY = a;
                    const Token *u = in.Peek();
                    if (u && (u->type == Token::Type::Dimension || u->type == Token::Type::Percentage)) {
                        if (!in.LengthValue(&out->radiusY, true, false)) return Fail(in.why());
                    } else {
                        out->circle = true;
                    }
                    any = true;
                }
            }
        }
        if (in.Keyword(L"at")) {
            if (!PositionValue(in, &out->atX, &out->atY)) return Fail(in.why());
            any = true;
        }
        if (any && !in.Comma()) return Fail(L"radial-gradient(): ',' after the shape");
    } else if (name == L"conic-gradient") {
        out->kind = css::Gradient::Kind::Conic;
        out->angle = 0.0f;
        bool any = false;
        if (in.Keyword(L"from")) {
            if (!in.Angle(&out->angle)) return Fail(L"conic-gradient(from ...) takes an angle");
            any = true;
        }
        if (in.Keyword(L"at")) {
            if (!PositionValue(in, &out->atX, &out->atY)) return Fail(in.why());
            any = true;
        }
        if (any && !in.Comma()) return Fail(L"conic-gradient(): ',' after from and at");
    } else {
        return Fail(function.text + L"() is not supported: use linear-gradient, radial-gradient or conic-gradient");
    }
    pos_ = in.pos();
    if (!StopList(out, out->kind == css::Gradient::Kind::Conic, close)) return false;
    pos_ = close + 1;
    return true;
}

bool Values::ImageValue(Image *out) {
    *out = Image{};
    if (Keyword(L"none")) return true;
    const Token *t = Peek();
    if (!t || t->type != Token::Type::Function) return Fail(L"an image is none, a gradient or url(assets/...)");
    if (Same(t->text, L"url")) {
        const size_t close = Closing(pos_);
        Values in(t_, pos_ + 1, close, c_);
        std::wstring address;
        if (!in.String(&address) || !in.AtEnd()) return Fail(L"url() holds an address: url(assets/stripes.png)");
        // A picture of the component's assets; at import, one expression whose value names the picture
        // (an asset, or a picture from data); computed, a picture from data that an expression of the
        // markup gave (Sources::pictures), never one the sheet writes out.
        const bool asset = address.rfind(L"assets/", 0) == 0 && address.find(L"..") == std::wstring::npos &&
                           address.find(L'\\') == std::wstring::npos;
        const bool expression = c_.import && address.size() == 1 && address[0] == kPlaceholder;
        const bool given = c_.pictures && c_.pictures->count(address);
        if (!asset && !expression && !given)
            return Fail(L"url() names a picture of the component's assets, url(assets/stripes.png), or holds one expression that "
                        L"gives a picture from data, url({Media.cover}); a picture from data is never written out");
        out->kind = Image::Kind::Url;
        out->url = address;
        pos_ = close + 1;
        return true;
    }
    const Token function = *t;
    out->kind = Image::Kind::Gradient;
    return GradientValue(function, &out->gradient);
}

// --- shadows and timing ---------------------------------------------------------------------

bool Values::ShadowValue(Shadow *out, bool box) {
    *out = Shadow{};
    // A token a length starts with: a dimension, a plain 0, or calc() and its kin.
    auto startsLength = [](const Token *t) {
        if (!t) return false;
        if (t->type == Token::Type::Dimension || t->type == Token::Type::Number) return true;
        return t->type == Token::Type::Function &&
               (Same(t->text, L"calc") || Same(t->text, L"min") || Same(t->text, L"max") || Same(t->text, L"clamp"));
    };
    bool lengths = false, color = false;
    while (!AtEnd()) {
        const Token *t = Peek();
        if (t->type == Token::Type::Comma || t->type == Token::Type::CloseParen) break;
        if (box && !out->inset && Keyword(L"inset")) {
            out->inset = true;
            continue;
        }
        if (!lengths && startsLength(t)) {
            Length *slots[] = {&out->x, &out->y, &out->blur, &out->spread};
            int n = 0;
            while (n < (box ? 4 : 3) && startsLength(Peek())) {
                if (!LengthValue(slots[n], false, n != 2)) return false;
                ++n;
            }
            if (n < 2) return Fail(L"a shadow needs two lengths: its offsets");
            lengths = true;
            continue;
        }
        if (!color) {
            bool current = false;
            if (!ColorValue(&out->color, &current)) return false;
            out->currentColor = current;
            color = true;
            continue;
        }
        return Fail(L"a shadow is offsets, blur, spread and a colour");
    }
    if (!lengths) return Fail(L"a shadow needs two lengths: its offsets");
    return true;
}

bool Values::TimingValue(Timing *out) {
    *out = Timing{};
    if (Keyword(L"linear")) return out->x1 = 0, out->y1 = 0, out->x2 = 1, out->y2 = 1, true;
    if (Keyword(L"ease")) return true;
    if (Keyword(L"ease-in")) return out->x1 = 0.42f, out->y1 = 0, out->x2 = 1, out->y2 = 1, true;
    if (Keyword(L"ease-out")) return out->x1 = 0, out->y1 = 0, out->x2 = 0.58f, out->y2 = 1, true;
    if (Keyword(L"ease-in-out")) return out->x1 = 0.42f, out->y1 = 0, out->x2 = 0.58f, out->y2 = 1, true;
    if (Keyword(L"step-start")) return out->kind = Timing::Kind::Steps, out->steps = 1, out->jump = Timing::Jump::Start, true;
    if (Keyword(L"step-end")) return out->kind = Timing::Kind::Steps, out->steps = 1, out->jump = Timing::Jump::End, true;
    const Token *t = Peek();
    if (!t || t->type != Token::Type::Function) return false;
    const size_t close = Closing(pos_);
    Values in(t_, pos_ + 1, close, c_);
    if (Same(t->text, L"cubic-bezier")) {
        float v[4];
        for (int i = 0; i < 4; ++i) {
            if (i > 0 && !in.Comma()) return Fail(L"cubic-bezier() takes four numbers");
            if (!in.Number(&v[i])) return Fail(L"cubic-bezier() takes four numbers");
        }
        if (!in.AtEnd()) return Fail(L"cubic-bezier() takes four numbers");
        if (v[0] < 0 || v[0] > 1 || v[2] < 0 || v[2] > 1) return Fail(L"cubic-bezier(): x values are from 0 to 1");
        out->x1 = v[0], out->y1 = v[1], out->x2 = v[2], out->y2 = v[3];
    } else if (Same(t->text, L"steps")) {
        out->kind = Timing::Kind::Steps;
        if (!in.Integer(&out->steps) || out->steps < 1) return Fail(L"steps() takes a whole number of steps");
        if (in.Comma()) {
            if (in.Keyword(L"jump-start") || in.Keyword(L"start")) out->jump = Timing::Jump::Start;
            else if (in.Keyword(L"jump-end") || in.Keyword(L"end")) out->jump = Timing::Jump::End;
            else if (in.Keyword(L"jump-none")) out->jump = Timing::Jump::None;
            else if (in.Keyword(L"jump-both")) out->jump = Timing::Jump::Both;
            else return Fail(L"steps(): the position is jump-start, jump-end, jump-none or jump-both");
        }
        if (out->jump == Timing::Jump::None && out->steps < 2) return Fail(L"steps(n, jump-none) needs two steps or more");
        if (!in.AtEnd()) return Fail(L"steps() takes a number and a position");
    } else {
        return false;
    }
    pos_ = close + 1;
    return true;
}

}  // namespace detail
}  // namespace animelogon::css
