// The style module (css.h): reading sheets and declarations, selectors and matching, the cascade
// with inheritance and var(), the user agent's sheet, and values in between for motion.
#include "animelogon/css.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <functional>
#include <set>
#include <unordered_map>
#include <vector>

#include "css_internal.h"

namespace animelogon::css {

using detail::Context;
using detail::Same;
using detail::Token;
using detail::Values;

// --- selectors ---------------------------------------------------------------------------------

struct PseudoClass {
    enum class Kind : uint8_t { Hover, Active, State, FirstChild, LastChild, OnlyChild, NthChild, NthLastChild, Not };
    Kind kind = Kind::Hover;
    std::wstring argument;  // State
    int a = 0, b = 0;       // NthChild, NthLastChild: an+b
    std::vector<std::shared_ptr<const Selector>> not_;
};

// One compound selector: a tag (empty for any), an id, classes and pseudo-classes.
struct Compound {
    std::wstring tag;
    std::wstring id;
    std::vector<std::wstring> classes;
    std::vector<PseudoClass> pseudos;
};

struct Selector {
    std::vector<Compound> parts;        // left to right
    std::vector<wchar_t> combinators;  // between parts: ' ' (descendant), '>' (child), '+' (next sibling), '~' (later sibling)
    Pseudo pseudo = Pseudo::None;
    Specificity specificity;
};

bool operator<(const Specificity &x, const Specificity &y) {
    if (x.a != y.a) return x.a < y.a;
    if (x.b != y.b) return x.b < y.b;
    return x.c < y.c;
}

bool Element::HasClass(std::wstring_view name) const {
    return std::find(classes.begin(), classes.end(), name) != classes.end();
}

namespace {

bool MatchCompound(const Compound &c, const Element &e);

// Matches one selector against an element, its parts from the last to the first along the
// combinators. A descendant or later-sibling combinator may try every element above or before; tried
// afresh for every way the parts after it fell, that grows exponentially with the parts (".a span
// span ... span" over deeply nested spans took seconds for one element). So what each part gives at
// each element is worked out once for the match, as is whether some element above or before one
// gives it: a match costs at most the parts times the elements it reaches.
class Matcher {
public:
    Matcher(const Selector &s, StyleBudget *budget) : s_(s), budget_(budget) {}

    // Whether the parts before part k match from `e`, where part k matched, along the combinator
    // between them.
    bool Rest(size_t k, const Element &e) {
        switch (s_.combinators[k - 1]) {
            case L'>': return e.parent && At(k - 1, *e.parent);
            case L'+': return e.previous && At(k - 1, *e.previous);
            case L'~': return Some(k - 1, e, &Element::previous, Kind::Before);
            default: return Some(k - 1, e, &Element::parent, Kind::Above);
        }
    }

private:
    enum class Kind : uint8_t { At, Above, Before };
    struct Key {
        const Element *e;
        size_t k;
        Kind kind;
        bool operator==(const Key &o) const { return e == o.e && k == o.k && kind == o.kind; }
    };
    struct Hash {
        size_t operator()(const Key &key) const {
            return std::hash<const void *>()(key.e) ^ (key.k * 0x9E3779B97F4A7C15ull) ^ ((size_t)key.kind << 7);
        }
    };

    // Whether parts 0 to k match with part k at `e`; false once the evaluation's budget is spent.
    bool At(size_t k, const Element &e) {
        const Key key{&e, k, Kind::At};
        if (const auto known = memo_.find(key); known != memo_.end()) return known->second;
        if (budget_ && !budget_->Take(1)) return false;
        const bool yes = MatchCompound(s_.parts[k], e) && (k == 0 || Rest(k, e));
        memo_[key] = yes;
        return yes;
    }

    // Whether At(k, ...) holds at some element reached from `e` by following `link` once or more:
    // some element above it, or before it among its parent's. Walked one element at a time until the
    // answer is known, which then holds for every element passed on the way.
    bool Some(size_t k, const Element &e, const Element *Element::*link, Kind kind) {
        std::vector<const Element *> passed;
        bool found = false;
        for (const Element *x = &e;;) {
            if (const auto known = memo_.find(Key{x, k, kind}); known != memo_.end()) {
                found = known->second;
                break;
            }
            passed.push_back(x);
            const Element *next = x->*link;
            if (!next) break;
            if (At(k, *next)) {
                found = true;
                break;
            }
            x = next;
        }
        for (const Element *x : passed) memo_[Key{x, k, kind}] = found;
        return found;
    }

    const Selector &s_;
    StyleBudget *budget_;
    std::unordered_map<Key, bool, Hash> memo_;
};

// Whether a whole selector matches at `e`, whatever pseudo-element it names.
bool MatchWhole(const Selector &s, const Element &e, StyleBudget *budget) {
    if (s.parts.empty() || (budget && !budget->Take(1))) return false;
    const size_t last = s.parts.size() - 1;
    if (!MatchCompound(s.parts[last], e)) return false;
    return last == 0 || Matcher(s, budget).Rest(last, e);
}

bool Nth(int a, int b, size_t index) {
    const int i = (int)index;
    if (a == 0) return i == b;
    const int d = i - b;
    return d / a >= 0 && d % a == 0;
}

bool MatchCompound(const Compound &c, const Element &e) {
    if (!c.tag.empty() && c.tag != e.tag) return false;
    if (!c.id.empty() && c.id != e.id) return false;
    for (const std::wstring &k : c.classes)
        if (!e.HasClass(k)) return false;
    for (const PseudoClass &p : c.pseudos) {
        switch (p.kind) {
            case PseudoClass::Kind::Hover:
                if (!e.hover) return false;
                break;
            case PseudoClass::Kind::Active:
                if (!e.active) return false;
                break;
            case PseudoClass::Kind::State:
                if (std::find(e.states.begin(), e.states.end(), p.argument) == e.states.end()) return false;
                break;
            case PseudoClass::Kind::FirstChild:
                if (e.index != 1) return false;
                break;
            case PseudoClass::Kind::LastChild:
                if (e.index != e.count) return false;
                break;
            case PseudoClass::Kind::OnlyChild:
                if (e.count != 1) return false;
                break;
            case PseudoClass::Kind::NthChild:
                if (!Nth(p.a, p.b, e.index)) return false;
                break;
            case PseudoClass::Kind::NthLastChild:
                if (!Nth(p.a, p.b, e.count - e.index + 1)) return false;
                break;
            case PseudoClass::Kind::Not:
                for (const auto &n : p.not_)
                    if (MatchWhole(*n, e, nullptr)) return false;  // :not() holds compound selectors alone
                break;
        }
    }
    return true;
}

}  // namespace

bool Matches(const Selector &selector, const Element &element, Pseudo pseudo, StyleBudget *budget) {
    return selector.pseudo == pseudo && MatchWhole(selector, element, budget);
}

Specificity SpecificityOf(const Selector &selector) { return selector.specificity; }
Pseudo PseudoOf(const Selector &selector) { return selector.pseudo; }

// --- reading -----------------------------------------------------------------------------------

namespace {

using Type = Token::Type;

// The elements a component may write, which type selectors may name.
bool IsElementName(const std::wstring &tag) {
    static const wchar_t *const kTags[] = {L"div",   L"span",   L"p",       L"br",     L"b",      L"strong", L"i",      L"em",
                                           L"s",     L"small",  L"img",     L"button", L"input",  L"svg",    L"path",   L"circle",
                                           L"ellipse", L"rect", L"line",    L"polyline", L"polygon", L"g",   L"spectrum", L"chart",
                                           L"defs",  L"lineargradient", L"radialgradient", L"stop"};
    std::wstring lower = tag;
    for (wchar_t &c : lower) c = (wchar_t)std::towlower(c);
    for (const wchar_t *t : kTags)
        if (lower == t) return true;
    return false;
}

// Whether `value` is one `property` takes (IsValue), read at import when `pictures` is null and
// once computed otherwise, where a url() may name the pictures from data among `pictures`.
bool ValueIn(std::wstring_view property, std::wstring_view value, const std::set<std::wstring> *pictures, std::wstring *why);

class Parser {
public:
    Parser(std::vector<Token> tokens, Error *error, const std::set<std::wstring> *pictures = nullptr)
        : t_(std::move(tokens)), error_(error), pictures_(pictures) {}

    bool Fail(int line, const std::wstring &message) {
        if (error_ && error_->message.empty()) *error_ = Error{line, message};
        return false;
    }
    int LineHere() const { return i_ < t_.size() ? t_[i_].line : (t_.empty() ? 1 : t_.back().line); }

    void SkipSpace() {
        while (i_ < t_.size() && t_[i_].type == Type::Whitespace) ++i_;
    }

    bool Sheet(css::Sheet *out) {
        while (true) {
            SkipSpace();
            if (i_ >= t_.size()) return true;
            const Token &t = t_[i_];
            if (t.type == Type::AtKeyword) {
                if (!AtRule(out)) return false;
                continue;
            }
            if (t.type == Type::CloseCurly) return Fail(t.line, L"'}' without '{'");
            Rule rule;
            rule.line = t.line;
            const size_t start = i_;
            while (i_ < t_.size() && t_[i_].type != Type::OpenCurly) {
                if (t_[i_].type == Type::Semicolon || t_[i_].type == Type::CloseCurly)
                    return Fail(t_[i_].line, L"a rule is selectors, then declarations in { }");
                ++i_;
            }
            if (i_ >= t_.size()) return Fail(rule.line, L"a rule's '{' is missing");
            if (!Selectors(start, i_, &rule.selectors)) return false;
            ++i_;
            if (!Block(&rule.declarations)) return false;
            out->rules.push_back(std::move(rule));
        }
    }

    // Declarations up to the '}' that closes the block (or the end, for a style="..." attribute).
    bool Block(std::vector<Declaration> *out, bool attribute = false) {
        while (true) {
            SkipSpace();
            if (i_ >= t_.size()) return attribute || Fail(LineHere(), L"a '}' is missing");
            const Token &t = t_[i_];
            if (t.type == Type::CloseCurly) {
                if (attribute) return Fail(t.line, L"'}' in a style attribute");
                ++i_;
                return true;
            }
            if (t.type == Type::Semicolon) {
                ++i_;
                continue;
            }
            if (t.type != Type::Ident) {
                if (t.type == Type::Delim && (t.text == L"&" || t.text == L"." || t.text == L"#" || t.text == L":"))
                    return Fail(t.line, L"nested rules are not supported: write each rule on its own");
                if (t.type == Type::Hash || t.type == Type::Colon || t.type == Type::OpenSquare)
                    return Fail(t.line, L"nested rules are not supported: write each rule on its own");
                return Fail(t.line, L"a declaration starts with a property's name");
            }
            Declaration d;
            d.line = t.line;
            d.property = t.text;
            ++i_;
            SkipSpace();
            if (i_ >= t_.size() || t_[i_].type != Type::Colon) {
                if (i_ < t_.size() && (t_[i_].type == Type::OpenCurly || t_[i_].type == Type::Ident || t_[i_].type == Type::Delim))
                    return Fail(d.line, L"nested rules are not supported: write each rule on its own");
                return Fail(d.line, L"':' is missing after " + d.property);
            }
            ++i_;
            const size_t start = i_;
            int depth = 0;
            while (i_ < t_.size()) {
                const Type k = t_[i_].type;
                if (depth == 0 && (k == Type::Semicolon || k == Type::CloseCurly)) break;
                if (k == Type::OpenCurly && depth == 0) return Fail(t_[i_].line, L"nested rules are not supported: write each rule on its own");
                if (k == Type::Function || k == Type::OpenParen || k == Type::OpenSquare || k == Type::OpenCurly) ++depth;
                else if (k == Type::CloseParen || k == Type::CloseSquare || k == Type::CloseCurly) --depth;
                if (k == Type::Bad) return Fail(t_[i_].line, L"a string or url() is not closed");
                ++i_;
            }
            size_t end = i_;
            while (end > start && t_[end - 1].type == Type::Whitespace) --end;
            // !important is refused: there is one author and one sheet, and specificity decides.
            for (size_t k = start; k + 1 < end; ++k) {
                if (t_[k].type == Type::Delim && t_[k].text == L"!") {
                    size_t n = k + 1;
                    while (n < end && t_[n].type == Type::Whitespace) ++n;
                    if (n < end && t_[n].type == Type::Ident && Same(t_[n].text, L"important"))
                        return Fail(d.line, L"!important is not supported: a more specific selector wins");
                }
            }
            size_t begin = start;
            while (begin < end && t_[begin].type == Type::Whitespace) ++begin;
            if (begin == end) return Fail(d.line, d.property + L" has no value");
            d.value = detail::Serialize(t_, begin, end);
            for (size_t k = begin; k < end; ++k)
                if (t_[k].type == Type::Placeholder) d.hasPlaceholder = true;
            std::wstring why;
            bool unknown = false;
            if (!IsProperty(d.property, &why, &unknown)) {
                const bool first = error_ && error_->message.empty();
                Fail(d.line, why);
                if (first) error_->unknown = unknown;
                return false;
            }
            if (d.property.rfind(L"--", 0) != 0) {
                std::wstring lower = d.property;
                for (wchar_t &c : lower) c = (wchar_t)std::towlower(c);
                d.property = lower;
            }
            if (!d.hasPlaceholder && !ValueIn(d.property, d.value, pictures_, &why)) return Fail(d.line, d.property + L": " + why);
            out->push_back(std::move(d));
        }
    }

private:
    bool AtRule(css::Sheet *out) {
        const Token &t = t_[i_];
        const int line = t.line;
        std::wstring name = t.text;
        for (wchar_t &c : name) c = (wchar_t)std::towlower(c);
        ++i_;
        if (name == L"keyframes" || name == L"-webkit-keyframes") return KeyframesRule(out, line);
        if (name == L"media") return Fail(line, L"@media is not supported yet");
        if (name == L"font-face") return Fail(line, L"@font-face is not supported yet: use a font setting, or a font the theme carries");
        if (name == L"import") return Fail(line, L"@import is not supported: use <import file=\"...\"/>");
        return Fail(line, L"@" + t.text + L" is not supported");
    }

    bool KeyframesRule(css::Sheet *out, int line) {
        SkipSpace();
        if (i_ >= t_.size() || (t_[i_].type != Type::Ident && t_[i_].type != Type::String)) return Fail(line, L"@keyframes names its animation");
        Keyframes k;
        k.line = line;
        k.name = t_[i_].text;
        ++i_;
        SkipSpace();
        if (i_ >= t_.size() || t_[i_].type != Type::OpenCurly) return Fail(line, L"@keyframes " + k.name + L" { ... }: '{' is missing");
        ++i_;
        while (true) {
            SkipSpace();
            if (i_ >= t_.size()) return Fail(line, L"@keyframes " + k.name + L": '}' is missing");
            if (t_[i_].type == Type::CloseCurly) {
                ++i_;
                break;
            }
            Keyframe frame;
            const int at = t_[i_].line;
            while (true) {
                SkipSpace();
                if (i_ >= t_.size()) return Fail(at, L"a keyframe's '{' is missing");
                const Token &s = t_[i_];
                if (s.type == Type::Ident && Same(s.text, L"from")) frame.offsets.push_back(0.0f);
                else if (s.type == Type::Ident && Same(s.text, L"to")) frame.offsets.push_back(1.0f);
                else if (s.type == Type::Percentage && s.number >= 0 && s.number <= 100) frame.offsets.push_back((float)s.number / 100.0f);
                else return Fail(s.line, L"a keyframe is from, to or a percentage from 0% to 100%");
                ++i_;
                SkipSpace();
                if (i_ < t_.size() && t_[i_].type == Type::Comma) {
                    ++i_;
                    continue;
                }
                break;
            }
            if (i_ >= t_.size() || t_[i_].type != Type::OpenCurly) return Fail(at, L"a keyframe's '{' is missing");
            ++i_;
            std::vector<Declaration> declarations;
            if (!Block(&declarations)) return false;
            for (Declaration &d : declarations) {
                if (d.property == L"animation-timing-function") {
                    Context context;
                    std::vector<Token> tokens = detail::Tokenize(d.value, d.line);
                    Values v(tokens, 0, tokens.size(), context);
                    Timing timing;
                    if (v.TimingValue(&timing) && v.AtEnd()) frame.timing = timing;
                    continue;
                }
                if (d.property.rfind(L"--", 0) != 0 && !IsAnimatable(d.property) &&
                    !(detail::FindProperty(d.property) && d.property != L"display"))
                    return Fail(d.line, d.property + L" cannot be animated");
                if (d.property == L"display" || d.property.rfind(L"animation", 0) == 0 || d.property.rfind(L"transition", 0) == 0)
                    return Fail(d.line, d.property + L" cannot be set in a keyframe");
                frame.declarations.push_back(std::move(d));
            }
            k.frames.push_back(std::move(frame));
        }
        if (out->FindKeyframes(k.name)) return Fail(line, L"@keyframes " + k.name + L" is written twice");
        out->keyframes.push_back(std::move(k));
        return true;
    }

    // A selector list from tokens [begin, end).
    bool Selectors(size_t begin, size_t end, std::vector<std::shared_ptr<const Selector>> *out) {
        size_t start = begin;
        int depth = 0;
        for (size_t k = begin; k <= end; ++k) {
            if (k < end) {
                const Type type = t_[k].type;
                if (type == Type::Function || type == Type::OpenParen) ++depth;
                else if (type == Type::CloseParen) --depth;
                if (!(type == Type::Comma && depth == 0)) continue;
            }
            std::shared_ptr<Selector> s;
            if (!ComplexSelector(start, k, &s, false)) return false;
            out->push_back(s);
            start = k + 1;
        }
        return true;
    }

    bool ComplexSelector(size_t begin, size_t end, std::shared_ptr<Selector> *out, bool inNot) {
        while (begin < end && t_[begin].type == Type::Whitespace) ++begin;
        while (end > begin && t_[end - 1].type == Type::Whitespace) --end;
        const int line = begin < t_.size() ? t_[begin].line : LineHere();
        if (begin == end) return Fail(line, L"a selector is missing");
        auto s = std::make_shared<Selector>();
        size_t k = begin;
        wchar_t pending = 0;
        while (k < end) {
            if (s->pseudo != Pseudo::None) return Fail(line, L"::before and ::after end a selector");
            Compound c;
            if (!CompoundSelector(k, end, &c, &s->pseudo, inNot)) return false;
            if (!s->parts.empty()) s->combinators.push_back(pending ? pending : L' ');
            s->parts.push_back(std::move(c));
            if (s->parts.size() > kMaxCompounds)
                return Fail(line, L"a selector chains at most " + std::to_wstring(kMaxCompounds) + L" compound selectors");
            pending = 0;
            bool space = false;
            while (k < end && t_[k].type == Type::Whitespace) ++k, space = true;
            if (k < end && t_[k].type == Type::Delim && (t_[k].text == L">" || t_[k].text == L"+" || t_[k].text == L"~")) {
                if (inNot) return Fail(line, L":not() takes simple selectors");
                pending = t_[k].text[0];
                ++k;
                while (k < end && t_[k].type == Type::Whitespace) ++k;
                if (k >= end) return Fail(line, std::wstring(L"a selector ends with '") + pending + L"'");
            } else if (space && k < end) {
                if (inNot) return Fail(line, L":not() takes simple selectors");
                pending = L' ';
            }
        }
        for (const Compound &c : s->parts) {
            if (!c.id.empty()) ++s->specificity.a;
            s->specificity.b += (int)c.classes.size();
            if (!c.tag.empty()) ++s->specificity.c;
            for (const PseudoClass &p : c.pseudos) {
                if (p.kind != PseudoClass::Kind::Not) {
                    ++s->specificity.b;
                    continue;
                }
                Specificity most;
                for (const auto &n : p.not_)
                    if (most < n->specificity) most = n->specificity;
                s->specificity.a += most.a;
                s->specificity.b += most.b;
                s->specificity.c += most.c;
            }
        }
        if (s->pseudo != Pseudo::None) ++s->specificity.c;
        *out = s;
        return true;
    }

    bool AnB(size_t begin, size_t end, int *a, int *b, int line) {
        // an+b as tokens: "odd", "even", a number, or n-dimensions with signs. Read from their text.
        std::wstring text;
        for (size_t k = begin; k < end; ++k) {
            const Token &t = t_[k];
            if (t.type == Type::Whitespace) continue;
            if (t.type == Type::Number) text += std::to_wstring((long long)t.number);
            else if (t.type == Type::Dimension) text += std::to_wstring((long long)t.number) + t.text;
            else if (t.type == Type::Ident || t.type == Type::Delim) text += t.text;
            else return Fail(line, L":nth-child() takes an+b, odd or even");
        }
        for (wchar_t &c : text) c = (wchar_t)std::towlower(c);
        if (text == L"odd") return *a = 2, *b = 1, true;
        if (text == L"even") return *a = 2, *b = 0, true;
        const size_t n = text.find(L'n');
        auto number = [](const std::wstring &s, int *out) {
            if (s.empty()) return false;
            size_t i = 0;
            int sign = 1;
            if (s[0] == L'+' || s[0] == L'-') sign = s[0] == L'-' ? -1 : 1, i = 1;
            if (i >= s.size()) return false;
            int v = 0;
            for (; i < s.size(); ++i) {
                if (s[i] < L'0' || s[i] > L'9') return false;
                v = v * 10 + (s[i] - L'0');
                if (v > 100000) return false;
            }
            *out = sign * v;
            return true;
        };
        if (n == std::wstring::npos) {
            *a = 0;
            return number(text, b) || Fail(line, L":nth-child() takes an+b, odd or even");
        }
        const std::wstring head = text.substr(0, n), tail = text.substr(n + 1);
        if (head.empty() || head == L"+") *a = 1;
        else if (head == L"-") *a = -1;
        else if (!number(head, a)) return Fail(line, L":nth-child() takes an+b, odd or even");
        if (tail.empty()) *b = 0;
        else if (!number(tail, b)) return Fail(line, L":nth-child() takes an+b, odd or even");
        return true;
    }

    bool CompoundSelector(size_t &k, size_t end, Compound *c, Pseudo *pseudo, bool inNot) {
        const int line = t_[k].line;
        bool any = false;
        if (t_[k].type == Type::Ident) {
            std::wstring tag = t_[k].text;
            for (wchar_t &ch : tag) ch = (wchar_t)std::towlower(ch);
            if (!IsElementName(tag)) return Fail(line, L"<" + t_[k].text + L"> is not an element a component writes");
            c->tag = tag;
            ++k;
            any = true;
        } else if (t_[k].type == Type::Delim && t_[k].text == L"*") {
            ++k;
            any = true;
        }
        while (k < end) {
            const Token &t = t_[k];
            if (t.type == Type::Hash) {
                if (!t.hashId) return Fail(line, L"#" + t.text + L" is not an id selector");
                c->id = t.text;
                ++k;
                any = true;
                continue;
            }
            if (t.type == Type::Delim && t.text == L".") {
                if (k + 1 >= end || t_[k + 1].type != Type::Ident) return Fail(line, L"'.' is followed by a class name");
                c->classes.push_back(t_[k + 1].text);
                k += 2;
                any = true;
                continue;
            }
            if (t.type == Type::OpenSquare) return Fail(line, L"attribute selectors are not supported yet: use a class");
            if (t.type == Type::Colon) {
                const bool element = k + 1 < end && t_[k + 1].type == Type::Colon;
                const size_t at = element ? k + 2 : k + 1;
                if (at >= end) return Fail(line, L"':' is followed by a pseudo-class");
                const Token &p = t_[at];
                if (p.type == Type::Ident) {
                    const std::wstring &n = p.text;
                    if (Same(n, L"before") || Same(n, L"after")) {
                        if (inNot) return Fail(line, L":not() cannot hold ::before or ::after");
                        *pseudo = Same(n, L"before") ? Pseudo::Before : Pseudo::After;
                        k = at + 1;
                        any = true;
                        if (k < end && t_[k].type != Type::Whitespace) return Fail(line, L"::before and ::after end a selector");
                        continue;
                    }
                    if (element) return Fail(line, L"::" + n + L" is not supported: only ::before and ::after");
                    PseudoClass pc;
                    if (Same(n, L"hover")) pc.kind = PseudoClass::Kind::Hover;
                    else if (Same(n, L"active")) pc.kind = PseudoClass::Kind::Active;
                    else if (Same(n, L"first-child")) pc.kind = PseudoClass::Kind::FirstChild;
                    else if (Same(n, L"last-child")) pc.kind = PseudoClass::Kind::LastChild;
                    else if (Same(n, L"only-child")) pc.kind = PseudoClass::Kind::OnlyChild;
                    else if (Same(n, L"focus") || Same(n, L"focus-visible") || Same(n, L"focus-within"))
                        return Fail(line, L":" + n + L" is never true: nothing on the lock screen takes focus");
                    else return Fail(line, L":" + n + L" is not supported");
                    c->pseudos.push_back(pc);
                    k = at + 1;
                    any = true;
                    continue;
                }
                if (p.type == Type::Function) {
                    if (element) return Fail(line, L"::" + p.text + L"() is not supported");
                    size_t close = at + 1;
                    int depth = 1;
                    while (close < end) {
                        if (t_[close].type == Type::Function || t_[close].type == Type::OpenParen) ++depth;
                        else if (t_[close].type == Type::CloseParen && --depth == 0) break;
                        ++close;
                    }
                    if (close >= end) return Fail(line, L":" + p.text + L"() is not closed");
                    PseudoClass pc;
                    if (Same(p.text, L"nth-child") || Same(p.text, L"nth-last-child")) {
                        pc.kind = Same(p.text, L"nth-child") ? PseudoClass::Kind::NthChild : PseudoClass::Kind::NthLastChild;
                        if (!AnB(at + 1, close, &pc.a, &pc.b, line)) return false;
                    } else if (Same(p.text, L"not")) {
                        if (inNot) return Fail(line, L":not() cannot hold :not()");
                        pc.kind = PseudoClass::Kind::Not;
                        size_t start = at + 1;
                        for (size_t q = at + 1; q <= close; ++q) {
                            if (q < close && t_[q].type != Type::Comma) continue;
                            std::shared_ptr<Selector> inner;
                            if (!ComplexSelector(start, q, &inner, true)) return false;
                            pc.not_.push_back(inner);
                            start = q + 1;
                        }
                    } else if (Same(p.text, L"state")) {
                        pc.kind = PseudoClass::Kind::State;
                        size_t q = at + 1;
                        while (q < close && t_[q].type == Type::Whitespace) ++q;
                        if (q >= close || t_[q].type != Type::Ident) return Fail(line, L":state() names a state: :state(pending)");
                        pc.argument = t_[q].text;
                        if (pc.argument != L"pending") return Fail(line, L":state(" + pc.argument + L") is not a state: a button has :state(pending)");
                    } else {
                        return Fail(line, L":" + p.text + L"() is not supported");
                    }
                    c->pseudos.push_back(std::move(pc));
                    k = close + 1;
                    any = true;
                    continue;
                }
                return Fail(line, L"':' is followed by a pseudo-class");
            }
            break;
        }
        if (!any) {
            const Token &t = t_[k < end ? k : end - 1];
            if (t.type == Type::Delim && t.text == L"&") return Fail(line, L"nesting with & is not supported");
            return Fail(line, L"this is not a selector a component's sheet takes");
        }
        return true;
    }

    std::vector<Token> t_;
    size_t i_ = 0;
    Error *error_;
    const std::set<std::wstring> *pictures_;  // ValueIn's
};

}  // namespace

const Keyframes *Sheet::FindKeyframes(std::wstring_view name) const {
    for (const Keyframes &k : keyframes)
        if (k.name == name) return &k;
    return nullptr;
}

bool ParseSheet(std::wstring_view text, int firstLine, Sheet *out, Error *error) {
    *out = Sheet{};
    Error e;
    Parser p(detail::Tokenize(text, firstLine), &e);
    const bool ok = p.Sheet(out);
    if (!ok && error) *error = e;
    return ok;
}

bool ParseDeclarations(std::wstring_view text, int line, std::vector<Declaration> *out, Error *error,
                       const std::set<std::wstring> *pictures) {
    out->clear();
    Error e;
    Parser p(detail::Tokenize(text, line), &e, pictures);
    const bool ok = p.Block(out, true);
    if (!ok && error) *error = e;
    return ok;
}

bool IsProperty(std::wstring_view name, std::wstring *why, bool *unknown) {
    if (name.size() > 2 && name[0] == L'-' && name[1] == L'-') {
        for (size_t i = 2; i < name.size(); ++i) {
            const wchar_t c = name[i];
            if (!(std::iswalnum(c) || c == L'-' || c == L'_')) {
                if (why) *why = std::wstring(name) + L" is not a custom property's name";
                return false;
            }
        }
        return true;
    }
    if (detail::FindProperty(name)) return true;
    const wchar_t *reason = detail::Unsupported(name);
    if (why) *why = reason ? std::wstring(reason) : std::wstring(name) + L" is not a property AnimeLogon takes";
    if (unknown) *unknown = !reason;
    return false;
}

namespace {

bool CssWide(std::wstring_view value, std::wstring *word) {
    std::wstring v(value);
    while (!v.empty() && v.back() == L' ') v.pop_back();
    while (!v.empty() && v.front() == L' ') v.erase(v.begin());
    static const wchar_t *const kWords[] = {L"inherit", L"initial", L"unset", L"revert"};
    for (const wchar_t *w : kWords)
        if (Same(v, w)) return *word = w, true;
    return false;
}

bool HasVar(std::wstring_view value) {
    std::wstring lower(value);
    for (wchar_t &c : lower) c = (wchar_t)std::towlower(c);
    return lower.find(L"var(") != std::wstring::npos;
}

bool ApplyValue(Style &s, const detail::Property &p, std::wstring_view value, const Context &context, std::wstring *why) {
    std::vector<Token> tokens = detail::Tokenize(value, 1);
    for (const Token &t : tokens)
        if (t.type == Type::Placeholder) return why && (*why = L"an expression is not filled in", false), false;
    Values v(tokens, 0, tokens.size(), context);
    if (p.apply(s, v)) return true;
    if (why) *why = v.why().empty() ? L"this is not a value it takes" : v.why();
    return false;
}

}  // namespace

namespace {

bool ValueIn(std::wstring_view property, std::wstring_view value, const std::set<std::wstring> *pictures, std::wstring *why) {
    if (property.size() > 2 && property[0] == L'-' && property[1] == L'-') return true;
    const detail::Property *p = detail::FindProperty(property);
    if (!p) return IsProperty(property, why);
    std::wstring word;
    if (CssWide(value, &word) || HasVar(value)) return true;
    Style scratch = InitialStyle();
    Context context;
    context.parent = &InitialStyle();
    context.import = !pictures;
    context.pictures = pictures;
    return ApplyValue(scratch, *p, value, context, why);
}

}  // namespace

bool IsValue(std::wstring_view property, std::wstring_view value, std::wstring *why) { return ValueIn(property, value, nullptr, why); }

std::vector<std::wstring> Urls(std::wstring_view value) {
    std::vector<std::wstring> out;
    const std::vector<Token> tokens = detail::Tokenize(value, 1);
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].type != Type::Function || !Same(tokens[i].text, L"url")) continue;
        size_t k = i + 1;
        while (k < tokens.size() && tokens[k].type == Type::Whitespace) ++k;
        if (k < tokens.size() && (tokens[k].type == Type::String || tokens[k].type == Type::Bad)) out.push_back(tokens[k].text);
    }
    return out;
}

bool IsAnimatable(std::wstring_view property) {
    const detail::Property *p = detail::FindProperty(property);
    return p && p->animatable;
}

bool IsInherited(std::wstring_view property) {
    const detail::Property *p = detail::FindProperty(property);
    return p && p->inherited;
}

bool SameValue(std::wstring_view property, const Style &a, const Style &b) {
    const detail::Property *p = detail::FindProperty(property);
    if (!p) return true;
    Style x = b;
    p->copy(x, a);
    return x == b;
}

const std::vector<std::wstring> &AnimatableLonghands() {
    static const std::vector<std::wstring> kNames = [] {
        // Shorthands set what their longhands do, and logical names are physical ones under
        // another name: each field is transitioned once, by its physical longhand.
        static const wchar_t *const kShorthands[] = {L"margin", L"padding", L"inset", L"border-width", L"border-color", L"border-top",
                                                     L"border-right", L"border-bottom", L"border-left", L"border", L"border-radius",
                                                     L"gap", L"flex", L"font", L"-webkit-text-stroke", L"text-decoration", L"background"};
        std::vector<std::wstring> out;
        for (const detail::Property &p : detail::Properties()) {
            if (!p.animatable) continue;
            const std::wstring name = p.name;
            if (name.find(L"-block") != std::wstring::npos || name.find(L"-inline") != std::wstring::npos) continue;
            if (std::any_of(std::begin(kShorthands), std::end(kShorthands), [&](const wchar_t *s) { return name == s; })) continue;
            out.push_back(name);
        }
        return out;
    }();
    return kNames;
}

std::vector<std::wstring> PropertyNames() {
    std::vector<std::wstring> out;
    for (const detail::Property &p : detail::Properties()) out.push_back(p.name);
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::pair<std::wstring, std::wstring>> RefusedProperties() { return detail::UnsupportedList(); }

// --- the cascade ---------------------------------------------------------------------------------

const Style &InitialStyle() {
    static const Style kInitial;
    return kInitial;
}

const Sheet &UserAgentSheet() {
    // What each element looks like before the component's rules, as a browser's sheet has it, but
    // with no chrome on buttons and inputs: a component draws its own.
    static const Sheet kSheet = [] {
        Sheet s;
        Error e;
        ParseSheet(L"div, p { display: block; }\n"
                   L"b, strong { font-weight: bolder; }\n"
                   L"i, em { font-style: italic; }\n"
                   L"s { text-decoration: line-through; }\n"
                   L"small { font-size: smaller; }\n"
                   L"img, svg, spectrum, chart, button, input { display: inline-block; }\n"
                   L"input { width: 6em; height: 0.6em; }\n",
                   1, &s, &e);
        return s;
    }();
    return kSheet;
}

namespace {

// A value with its var() filled in, and how many var() filling it in replaced, those met filling in
// the custom properties it reads counted too.
struct Filled {
    std::wstring text;
    int fills = 0;
};

// What var(--name) finds: a custom property it reads, its value filled in (`out`); none, so that its
// fallback stands in; or one whose value cannot be filled in, which makes the var() invalid too.
enum class Found { Value, None, Invalid };
using Reader = std::function<Found(const std::wstring &name, int depth, Filled *out)>;

// var() in `value` filled in through `read`, with fallbacks; false when one names nothing and has no
// fallback, when what it reads cannot be filled in (the custom properties refer to each other round
// in a circle, say), or when the value goes past kMaxFilled characters or kMaxFills var().
bool Substitute(const std::wstring &value, const Reader &read, Filled *out, int depth) {
    if (depth > 16 || value.size() > kMaxFilled) return false;
    std::vector<Token> t = detail::Tokenize(value, 1);
    std::wstring result;
    size_t from = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i].type != Type::Function || !Same(t[i].text, L"var")) continue;
        size_t close = i + 1;
        int level = 1;
        while (close < t.size()) {
            if (t[close].type == Type::Function || t[close].type == Type::OpenParen) ++level;
            else if (t[close].type == Type::CloseParen && --level == 0) break;
            ++close;
        }
        if (close >= t.size()) return false;
        size_t k = i + 1;
        while (k < close && t[k].type == Type::Whitespace) ++k;
        if (k >= close || t[k].type != Type::Ident || t[k].text.rfind(L"--", 0) != 0) return false;
        const std::wstring name = t[k].text;
        ++k;
        while (k < close && t[k].type == Type::Whitespace) ++k;
        if (++out->fills > kMaxFills) return false;
        Filled replacement;
        switch (read(name, depth + 1, &replacement)) {
            case Found::Value: break;
            case Found::Invalid: return false;
            case Found::None:
                if (k >= close || t[k].type != Type::Comma) return false;
                if (!Substitute(detail::Serialize(t, k + 1, close), read, &replacement, depth + 1)) return false;
                break;
        }
        if ((out->fills += replacement.fills) > kMaxFills) return false;
        result += detail::Serialize(t, from, i) + L" " + replacement.text + L" ";
        if (result.size() > kMaxFilled) return false;
        from = close + 1;
        i = close;
    }
    result += detail::Serialize(t, from, t.size());
    if (result.size() > kMaxFilled) return false;
    out->text = std::move(result);
    return true;
}

// var() reading custom properties already filled in (a style's): what one holds, written again from
// its tokens as filling it in once more gives.
Found ReadFilled(const std::map<std::wstring, std::wstring> &vars, const std::wstring &name, int depth, Filled *out) {
    const auto found = vars.find(name);
    if (found == vars.end() || found->second.empty()) return Found::None;
    const Reader again = [&](const std::wstring &n, int d, Filled *o) { return ReadFilled(vars, n, d, o); };
    return Substitute(found->second, again, out, depth) ? Found::Value : Found::Invalid;
}

// A value of a property with var() in it filled in from `vars`, already filled in (FillIn).
bool SubstituteFilled(const std::wstring &value, const std::map<std::wstring, std::wstring> &vars, std::wstring *out) {
    const Reader read = [&](const std::wstring &n, int d, Filled *o) { return ReadFilled(vars, n, d, o); };
    Filled filled;
    if (!Substitute(value, read, &filled, 0)) return false;
    *out = std::move(filled.text);
    return true;
}

// The custom properties an element has -- what it inherits, `custom` holding what it declares over
// that as written -- with var() in them filled in. Each is filled in once, those it reads first and
// once for all that read them, so that a property read many times by others costs no more; one that
// cannot be filled in, or once `budget` is spent, has no value.
std::map<std::wstring, std::wstring> FillIn(const std::map<std::wstring, std::wstring> &custom, StyleBudget *budget) {
    std::map<std::wstring, Filled> filled;
    std::set<std::wstring> invalid, busy;
    Reader read;
    read = [&](const std::wstring &name, int depth, Filled *out) {
        const auto raw = custom.find(name);
        if (raw == custom.end() || raw->second.empty()) return Found::None;
        if (const auto done = filled.find(name); done != filled.end()) return *out = done->second, Found::Value;
        // One being filled in reads itself through others: they go round in a circle.
        if (invalid.count(name) || busy.count(name)) return Found::Invalid;
        busy.insert(name);
        Filled f;
        const bool ok = Substitute(raw->second, read, &f, depth) && (!budget || budget->Take(1 + (int64_t)f.text.size() / 16));
        busy.erase(name);
        if (!ok) {
            invalid.insert(name);
            return Found::Invalid;
        }
        *out = f;
        filled.emplace(name, std::move(f));
        return Found::Value;
    };
    std::map<std::wstring, std::wstring> resolved;
    for (const auto &[name, value] : custom) {
        if (!HasVar(value)) {
            resolved[name] = value;
            continue;
        }
        Filled f;
        if (read(name, 0, &f) == Found::Value) resolved[name] = std::move(f.text);
    }
    return resolved;
}

bool IsSvgElement(const std::wstring &tag) {
    static const wchar_t *const kTags[] = {L"path", L"circle", L"ellipse", L"rect", L"line", L"polyline", L"polygon", L"g", L"svg"};
    for (const wchar_t *t : kTags)
        if (tag == t) return true;
    return false;
}

struct Item {
    const Declaration *declaration;
    int origin;  // 0 the user agent's, 1 presentation attributes, 2 the sheet, 3 the element's own
    Specificity specificity;
    size_t order;
};

}  // namespace

Style Compute(const Element &element, Pseudo pseudo, const Sources &sources, const Style *parent, bool top, int anchorColumn,
              std::vector<Error> *invalid) {
    Style s = InitialStyle();
    if (parent) detail::Inherit(s, *parent);
    if (pseudo != Pseudo::None) s.display = Display::Inline;

    std::vector<Item> items;
    size_t order = 0;
    // What styles it takes steps from the evaluation's budget (StyleBudget), the user agent's own
    // sheet aside; a declaration the budget has no steps left for does not apply.
    StyleBudget *const budget = sources.budget;
    auto applies = [&]() { return !budget || budget->Take(kDeclarationSteps); };
    auto rules = [&](const Sheet &sheet, int origin) {
        StyleBudget *const b = origin == 0 ? nullptr : budget;
        for (const Rule &r : sheet.rules) {
            Specificity best;
            bool matched = false;
            for (const auto &sel : r.selectors) {
                if (!Matches(*sel, element, pseudo, b)) continue;
                if (!matched || best < sel->specificity) best = sel->specificity;
                matched = true;
            }
            if (!matched) {
                order += r.declarations.size();
                continue;
            }
            for (const Declaration &d : r.declarations)
                if (!b || applies()) items.push_back({&d, origin, best, order++});
        }
    };
    rules(UserAgentSheet(), 0);
    if (pseudo == Pseudo::None)
        for (const Declaration &d : sources.presentation)
            if (applies()) items.push_back({&d, 1, {}, order++});
    if (sources.sheet) rules(*sources.sheet, 2);
    if (pseudo == Pseudo::None)
        for (const Declaration &d : sources.inlineStyle)
            if (applies()) items.push_back({&d, 3, {1000, 0, 0}, order++});
    std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
        if (a.origin != b.origin) return a.origin < b.origin;
        if (a.specificity < b.specificity) return true;
        if (b.specificity < a.specificity) return false;
        return a.order < b.order;
    });

    auto note = [&](const Declaration &d, const std::wstring &why) {
        if (invalid) invalid->push_back(Error{d.line, d.property + L": " + why});
    };

    // Custom properties first: what this element declares, over what it inherits, var() in them
    // filled in once all are known.
    // An element that declares none has what it inherits (Inherit), which is not copied.
    const bool declaresCustom =
        std::any_of(items.begin(), items.end(), [](const Item &it) { return it.declaration->property.rfind(L"--", 0) == 0; });
    if (declaresCustom) {
        std::map<std::wstring, std::wstring> custom = parent && parent->custom ? *parent->custom : std::map<std::wstring, std::wstring>{};
        for (const Item &it : items) {
            const Declaration &d = *it.declaration;
            if (d.property.rfind(L"--", 0) != 0) continue;
            std::wstring word;
            if (CssWide(d.value, &word)) {
                if (word == L"initial") custom.erase(d.property);
                else if (parent && parent->custom && parent->custom->count(d.property)) custom[d.property] = parent->custom->at(d.property);
                else custom.erase(d.property);
            } else {
                custom[d.property] = d.value;
            }
        }
        // All it then has takes steps, as each element that declares one keeps a map of its own.
        int64_t characters = 0;
        for (const auto &[name, value] : custom) characters += (int64_t)(name.size() + value.size());
        if (!budget || budget->Take(1 + characters / 16))
            s.custom = std::make_shared<const std::map<std::wstring, std::wstring>>(FillIn(custom, budget));
    }
    static const std::map<std::wstring, std::wstring> kNoCustom;
    const std::map<std::wstring, std::wstring> &vars = s.custom ? *s.custom : kNoCustom;

    Context context;
    context.parent = parent ? parent : &InitialStyle();
    context.parentFontSize = parent ? parent->fontSize : Length::Rem(1);
    context.fontSize = context.parentFontSize;
    context.svg = IsSvgElement(element.tag);
    context.pictures = sources.pictures;

    // A declaration's value with var() filled in; false when it does not fill in.
    auto valueOf = [&](const Declaration &d, std::wstring *out) {
        if (!HasVar(d.value)) return *out = d.value, true;
        return SubstituteFilled(d.value, vars, out) && (!budget || budget->Take((int64_t)out->size() / 16));
    };
    const Style &inheritFrom = parent ? *parent : InitialStyle();
    Style uaStyle;
    bool uaTaken = false;
    auto keyword = [&](const detail::Property &p, const std::wstring &word, int origin) {
        if (word == L"inherit") p.copy(s, inheritFrom);
        else if (word == L"initial") p.copy(s, InitialStyle());
        else if (word == L"unset") p.copy(s, p.inherited ? inheritFrom : InitialStyle());
        else if (word == L"revert") {
            if (origin == 0 || !uaTaken) p.copy(s, p.inherited ? inheritFrom : InitialStyle());
            else p.copy(s, uaStyle);
        }
    };
    auto apply = [&](const Item &it, bool quiet) {
        const Declaration &d = *it.declaration;
        const detail::Property *p = detail::FindProperty(d.property);
        if (!p) return;
        std::wstring value, word;
        if (!valueOf(d, &value)) {
            if (!quiet) note(d, L"a var() it reads has no value");
            keyword(*p, L"unset", it.origin);
            return;
        }
        if (CssWide(value, &word)) {
            keyword(*p, word, it.origin);
            return;
        }
        std::wstring why;
        if (!ApplyValue(s, *p, value, context, &why)) {
            if (!quiet) note(d, why);
            keyword(*p, L"unset", it.origin);
        }
    };

    // font-size, then color, are what other values are read against (em, currentColor): settle
    // them before the rest.
    for (const Item &it : items)
        if (it.declaration->property == L"font-size" || it.declaration->property == L"font") apply(it, true);
    const Length fontSize = s.fontSize;
    context.fontSize = fontSize;
    for (const Item &it : items)
        if (it.declaration->property == L"color") apply(it, true);
    bool alignWritten = false;
    for (size_t i = 0; i < items.size(); ++i) {
        const Item &it = items[i];
        if (!uaTaken && it.origin > 0) {
            uaStyle = s;
            uaTaken = true;
        }
        if (it.declaration->property.rfind(L"--", 0) == 0) continue;
        if (it.declaration->property == L"text-align") alignWritten = true;
        // em is the element's font size once settled, also between two declarations of it: a rule's
        // font-size is applied again here before the element's own takes its place.
        apply(it, false);
    }

    if (sources.ink == Sources::Ink::Over) s.inked = s.color.a > 0.0f;
    else if (sources.ink == Sources::Ink::Unless &&
             std::none_of(items.begin(), items.end(), [](const Item &it) { return it.origin >= 2 && it.declaration->property == L"color"; }))
        s.inked = true;

    // Computed values that depend on others.
    for (int i = 0; i < 4; ++i)
        if (s.borderStyle[i] == BorderStyle::None || s.borderStyle[i] == BorderStyle::Hidden) s.borderWidth[i] = Length{};
    if (parent && (parent->display == Display::Flex || parent->display == Display::InlineFlex) && pseudo == Pseudo::None) {
        if (s.display == Display::Inline || s.display == Display::InlineBlock) s.display = Display::Block;
        else if (s.display == Display::InlineFlex) s.display = Display::Flex;
    }
    if (s.position == Position::Absolute || top) {
        if (s.display == Display::Inline || s.display == Display::InlineBlock || s.display == Display::Contents) s.display = Display::Block;
        else if (s.display == Display::InlineFlex) s.display = Display::Flex;
    }
    if (top && !alignWritten) s.textAlign = anchorColumn == 0 ? TextAlign::Left : anchorColumn == 1 ? TextAlign::Center : TextAlign::Right;
    return s;
}

bool Apply(Style *style, const Declaration &d, const Style &parent, std::wstring *why, const std::set<std::wstring> *pictures) {
    const detail::Property *p = detail::FindProperty(d.property);
    if (!p) return why && (*why = d.property + L" is not a property", false), false;
    std::wstring value = d.value;
    if (HasVar(value)) {
        static const std::map<std::wstring, std::wstring> kNone;
        if (!SubstituteFilled(d.value, style->custom ? *style->custom : kNone, &value))
            return why && (*why = L"a var() it reads has no value", false), false;
    }
    std::wstring word;
    if (CssWide(value, &word)) {
        if (word == L"inherit" || (word == L"unset" && p->inherited)) p->copy(*style, parent);
        else p->copy(*style, InitialStyle());
        return true;
    }
    Context context;
    context.parent = &parent;
    context.parentFontSize = parent.fontSize;
    context.fontSize = d.property == L"font-size" ? parent.fontSize : style->fontSize;
    context.pictures = pictures;
    return ApplyValue(*style, *p, value, context, why);
}

// --- putting lists together ------------------------------------------------------------------------

std::vector<BackgroundLayer> Style::Backgrounds() const {
    std::vector<BackgroundLayer> layers;
    for (size_t i = 0; i < backgroundImage.size(); ++i) {
        BackgroundLayer l;
        l.image = backgroundImage[i];
        if (!backgroundSize.empty()) l.size = backgroundSize[i % backgroundSize.size()];
        if (!backgroundPosition.empty()) l.x = backgroundPosition[i % backgroundPosition.size()].first, l.y = backgroundPosition[i % backgroundPosition.size()].second;
        if (!backgroundRepeat.empty()) l.repeatX = backgroundRepeat[i % backgroundRepeat.size()].first, l.repeatY = backgroundRepeat[i % backgroundRepeat.size()].second;
        if (!backgroundClip.empty()) l.clip = backgroundClip[i % backgroundClip.size()];
        if (!backgroundOrigin.empty()) l.origin = backgroundOrigin[i % backgroundOrigin.size()];
        layers.push_back(l);
    }
    return layers;
}

std::vector<Transition> Style::Transitions() const {
    std::vector<Transition> out;
    for (size_t i = 0; i < transitionProperty.size(); ++i) {
        Transition t;
        t.property = transitionProperty[i];
        if (!transitionDuration.empty()) t.duration = transitionDuration[i % transitionDuration.size()];
        if (!transitionDelay.empty()) t.delay = transitionDelay[i % transitionDelay.size()];
        if (!transitionTiming.empty()) t.timing = transitionTiming[i % transitionTiming.size()];
        if (t.duration > 0.0f || t.delay > 0.0f) out.push_back(t);
    }
    return out;
}

std::vector<Animation> Style::Animations() const {
    std::vector<Animation> out;
    for (size_t i = 0; i < animationName.size(); ++i) {
        Animation a;
        a.name = animationName[i];
        if (!animationDuration.empty()) a.duration = animationDuration[i % animationDuration.size()];
        if (!animationDelay.empty()) a.delay = animationDelay[i % animationDelay.size()];
        if (!animationTiming.empty()) a.timing = animationTiming[i % animationTiming.size()];
        if (!animationIterations.empty()) a.iterations = animationIterations[i % animationIterations.size()];
        if (!animationDirection.empty()) a.direction = animationDirection[i % animationDirection.size()];
        if (!animationFill.empty()) a.fill = animationFill[i % animationFill.size()];
        if (!animationPaused.empty()) a.paused = animationPaused[i % animationPaused.size()];
        out.push_back(a);
    }
    return out;
}

// --- comparing ---------------------------------------------------------------------------------------

namespace {

bool SameStops(const std::vector<ColorStop> &a, const std::vector<ColorStop> &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].color != b[i].color || a[i].hint != b[i].hint || a[i].at != b[i].at || a[i].degrees != b[i].degrees) return false;
    return true;
}

}  // namespace

bool operator==(const Gradient &a, const Gradient &b) {
    return a.kind == b.kind && a.repeating == b.repeating && a.angle == b.angle && a.cornerX == b.cornerX && a.cornerY == b.cornerY &&
           a.circle == b.circle && a.extent == b.extent && a.radiusX == b.radiusX && a.radiusY == b.radiusY && a.atX == b.atX &&
           a.atY == b.atY && SameStops(a.stops, b.stops);
}
bool operator==(const Image &a, const Image &b) { return a.kind == b.kind && a.url == b.url && (a.kind != Image::Kind::Gradient || a.gradient == b.gradient); }
bool operator==(const Shadow &a, const Shadow &b) {
    return a.x == b.x && a.y == b.y && a.blur == b.blur && a.spread == b.spread && a.color == b.color && a.currentColor == b.currentColor &&
           a.inset == b.inset;
}
bool operator==(const Filter &a, const Filter &b) { return a.kind == b.kind && a.amount == b.amount && a.radius == b.radius && a.shadow == b.shadow; }
bool operator==(const TransformFunction &a, const TransformFunction &b) {
    return a.kind == b.kind && a.x == b.x && a.y == b.y && std::equal(std::begin(a.a), std::end(a.a), std::begin(b.a));
}
bool operator==(const Timing &a, const Timing &b) {
    return a.kind == b.kind && a.x1 == b.x1 && a.y1 == b.y1 && a.x2 == b.x2 && a.y2 == b.y2 && a.steps == b.steps && a.jump == b.jump;
}
bool operator==(const BackgroundSize &a, const BackgroundSize &b) { return a.kind == b.kind && a.width == b.width && a.height == b.height; }
bool operator==(const Paint &a, const Paint &b) { return a.kind == b.kind && a.color == b.color && a.url == b.url; }

bool operator==(const Style &a, const Style &b) {
    auto same4 = [](const auto &x, const auto &y) { return std::equal(std::begin(x), std::end(x), std::begin(y)); };
    for (int i = 0; i < 4; ++i)
        if (a.radius[i][0] != b.radius[i][0] || a.radius[i][1] != b.radius[i][1]) return false;
    const bool customSame = a.custom == b.custom || (a.custom && b.custom && *a.custom == *b.custom) ||
                            (!a.custom && b.custom && b.custom->empty()) || (a.custom && !b.custom && a.custom->empty());
    return a.display == b.display && a.position == b.position && a.boxSizing == b.boxSizing && a.width == b.width &&
           a.height == b.height && a.minWidth == b.minWidth && a.minHeight == b.minHeight && a.maxWidth == b.maxWidth &&
           a.maxHeight == b.maxHeight && a.aspectRatio == b.aspectRatio && same4(a.margin, b.margin) && same4(a.padding, b.padding) &&
           same4(a.inset, b.inset) && same4(a.borderWidth, b.borderWidth) && same4(a.borderStyle, b.borderStyle) &&
           same4(a.borderColor, b.borderColor) && same4(a.borderCurrentColor, b.borderCurrentColor) && a.overflowX == b.overflowX && a.clipMargin == b.clipMargin &&
           a.overflowY == b.overflowY && a.visibility == b.visibility && a.zIndex == b.zIndex && a.zAuto == b.zAuto &&
           a.flexDirection == b.flexDirection && a.flexWrap == b.flexWrap && a.justifyContent == b.justifyContent &&
           a.alignItems == b.alignItems && a.alignSelf == b.alignSelf && a.alignContent == b.alignContent && a.rowGap == b.rowGap &&
           a.columnGap == b.columnGap && a.flexGrow == b.flexGrow && a.flexShrink == b.flexShrink && a.flexBasis == b.flexBasis &&
           a.order == b.order && a.color == b.color && a.inked == b.inked && a.fontFamily == b.fontFamily && a.fontSize == b.fontSize &&
           a.fontWeight == b.fontWeight && a.fontStyle == b.fontStyle && a.numericFeatures == b.numericFeatures &&
           a.featureSettings == b.featureSettings && a.letterSpacing == b.letterSpacing && a.wordSpacing == b.wordSpacing &&
           a.lineHeight == b.lineHeight && a.lineHeightNumber == b.lineHeightNumber && a.textAlign == b.textAlign &&
           a.textTransform == b.textTransform && a.whiteSpace == b.whiteSpace && a.textShadow == b.textShadow &&
           a.textStrokeWidth == b.textStrokeWidth && a.textStrokeColor == b.textStrokeColor &&
           a.textStrokeCurrentColor == b.textStrokeCurrentColor && a.paintStrokeFirst == b.paintStrokeFirst &&
           a.textBoxOver == b.textBoxOver && a.textBoxUnder == b.textBoxUnder && a.wordBreak == b.wordBreak &&
           a.breakAnywhere == b.breakAnywhere && a.underline == b.underline && a.overline == b.overline && a.lineThrough == b.lineThrough &&
           a.decorationStyle == b.decorationStyle && a.decorationColor == b.decorationColor &&
           a.decorationCurrentColor == b.decorationCurrentColor && a.decorationThickness == b.decorationThickness &&
           a.textOverflow == b.textOverflow && a.marqueeSpeed == b.marqueeSpeed && a.lineClamp == b.lineClamp &&
           a.verticalAlign == b.verticalAlign && a.verticalShift == b.verticalShift && a.textBoxTrim == b.textBoxTrim &&
           a.backgroundColor == b.backgroundColor && a.backgroundImage == b.backgroundImage && a.backgroundSize == b.backgroundSize &&
           a.backgroundPosition == b.backgroundPosition && a.backgroundRepeat == b.backgroundRepeat &&
           a.backgroundClip == b.backgroundClip && a.backgroundOrigin == b.backgroundOrigin && a.boxShadow == b.boxShadow &&
           a.opacity == b.opacity && a.filter == b.filter && a.backdropFilter == b.backdropFilter && a.blend == b.blend &&
           a.isolate == b.isolate && a.transform == b.transform && a.translate == b.translate && a.rotate == b.rotate &&
           a.scale == b.scale && a.originX == b.originX && a.originY == b.originY && a.objectFit == b.objectFit &&
           a.objectX == b.objectX && a.objectY == b.objectY && a.transitionProperty == b.transitionProperty &&
           a.transitionDuration == b.transitionDuration && a.transitionDelay == b.transitionDelay &&
           a.transitionTiming == b.transitionTiming && a.animationName == b.animationName &&
           a.animationDuration == b.animationDuration && a.animationDelay == b.animationDelay &&
           a.animationIterations == b.animationIterations && a.animationTiming == b.animationTiming &&
           a.animationDirection == b.animationDirection && a.animationFill == b.animationFill && a.animationPaused == b.animationPaused &&
           a.fill == b.fill && a.stroke == b.stroke && a.fillOpacity == b.fillOpacity && a.strokeOpacity == b.strokeOpacity &&
           a.strokeWidth == b.strokeWidth && a.dashArray == b.dashArray && a.dashOffset == b.dashOffset && a.lineCap == b.lineCap &&
           a.lineJoin == b.lineJoin && a.pointerEvents == b.pointerEvents && a.accentColor == b.accentColor &&
           a.accentAuto == b.accentAuto && a.appearanceNone == b.appearanceNone && a.hasContent == b.hasContent &&
           a.content == b.content && customSame;
}

// --- values in between -------------------------------------------------------------------------------

namespace {

float Mix(float a, float b, float t) { return a + (b - a) * t; }

bool MixLength(const Length &a, const Length &b, float t, Length *out) {
    if (a.kind != b.kind) return false;
    if (a.kind != Length::Kind::Value) return *out = a, true;
    if (a.calc || b.calc) {
        if (a == b) return *out = a, true;
        return false;
    }
    Length l;
    l.rem = Mix(a.rem, b.rem, t);
    l.pct = Mix(a.pct, b.pct, t);
    l.vw = Mix(a.vw, b.vw, t);
    l.vh = Mix(a.vh, b.vh, t);
    l.vmin = Mix(a.vmin, b.vmin, t);
    l.vmax = Mix(a.vmax, b.vmax, t);
    *out = l;
    return true;
}

// Colours mix with their alpha premultiplied, as CSS interpolates them.
Color MixColor(const Color &a, const Color &b, float t) {
    const float alpha = Mix(a.a, b.a, t);
    Color c;
    c.a = alpha;
    if (alpha > 0) {
        c.r = Mix(a.r * a.a, b.r * b.a, t) / alpha;
        c.g = Mix(a.g * a.a, b.g * b.a, t) / alpha;
        c.b = Mix(a.b * a.a, b.b * b.a, t) / alpha;
    }
    return c;
}

bool MixShadows(const std::vector<Shadow> &a, const std::vector<Shadow> &b, float t, const Color &colorA, const Color &colorB, std::vector<Shadow> *out) {
    const size_t n = std::max(a.size(), b.size());
    std::vector<Shadow> result;
    for (size_t i = 0; i < n; ++i) {
        Shadow x = i < a.size() ? a[i] : Shadow{}, y = i < b.size() ? b[i] : Shadow{};
        if (i >= a.size()) x.inset = y.inset, x.currentColor = false, x.color = Color{};
        if (i >= b.size()) y.inset = x.inset, y.currentColor = false, y.color = Color{};
        if (x.inset != y.inset) return false;
        Shadow m;
        m.inset = x.inset;
        if (!MixLength(x.x, y.x, t, &m.x) || !MixLength(x.y, y.y, t, &m.y) || !MixLength(x.blur, y.blur, t, &m.blur) ||
            !MixLength(x.spread, y.spread, t, &m.spread))
            return false;
        m.currentColor = false;
        m.color = MixColor(x.currentColor ? colorA : x.color, y.currentColor ? colorB : y.color, t);
        result.push_back(m);
    }
    *out = std::move(result);
    return true;
}

bool MixFilters(const std::vector<Filter> &a, const std::vector<Filter> &b, float t, std::vector<Filter> *out) {
    const size_t n = std::max(a.size(), b.size());
    std::vector<Filter> result;
    for (size_t i = 0; i < n; ++i) {
        // A missing function is its own initial value, which changes nothing.
        auto initial = [](const Filter &like) {
            Filter f = like;
            switch (like.kind) {
                case Filter::Kind::Brightness:
                case Filter::Kind::Contrast:
                case Filter::Kind::Opacity:
                case Filter::Kind::Saturate: f.amount = 1.0f; break;
                case Filter::Kind::DropShadow: f.shadow = Shadow{}, f.shadow.currentColor = false; break;
                default: f.amount = 0.0f, f.radius = Length{}; break;
            }
            return f;
        };
        const Filter x = i < a.size() ? a[i] : initial(b[i]), y = i < b.size() ? b[i] : initial(a[i]);
        if (x.kind != y.kind) return false;
        Filter m = x;
        m.amount = Mix(x.amount, y.amount, t);
        if (!MixLength(x.radius, y.radius, t, &m.radius)) return false;
        if (x.kind == Filter::Kind::DropShadow) {
            std::vector<Shadow> s;
            if (!MixShadows({x.shadow}, {y.shadow}, t, Color{}, Color{}, &s)) return false;
            m.shadow = s[0];
        }
        result.push_back(m);
    }
    *out = std::move(result);
    return true;
}

bool MixTransforms(const std::vector<TransformFunction> &a, const std::vector<TransformFunction> &b, float t,
                   std::vector<TransformFunction> *out) {
    const size_t n = std::max(a.size(), b.size());
    std::vector<TransformFunction> result;
    for (size_t i = 0; i < n; ++i) {
        auto identity = [](const TransformFunction &like) {
            TransformFunction f;
            f.kind = like.kind;
            if (like.kind == TransformFunction::Kind::Scale) f.a[0] = f.a[1] = 1;
            if (like.kind == TransformFunction::Kind::Matrix) f.a[0] = f.a[3] = 1;
            return f;
        };
        const TransformFunction x = i < a.size() ? a[i] : identity(b[i]), y = i < b.size() ? b[i] : identity(a[i]);
        if (x.kind != y.kind) return false;
        TransformFunction m;
        m.kind = x.kind;
        if (!MixLength(x.x, y.x, t, &m.x) || !MixLength(x.y, y.y, t, &m.y)) return false;
        for (int k = 0; k < 6; ++k) m.a[k] = Mix(x.a[k], y.a[k], t);
        result.push_back(m);
    }
    *out = std::move(result);
    return true;
}

bool MixPaint(const Paint &a, const Paint &b, float t, const Color &ca, const Color &cb, Paint *out) {
    auto colorOf = [](const Paint &p, const Color &current, Color *c) {
        if (p.kind == Paint::Kind::Color) return *c = p.color, true;
        if (p.kind == Paint::Kind::CurrentColor) return *c = current, true;
        return false;
    };
    Color x, y;
    if (!colorOf(a, ca, &x) || !colorOf(b, cb, &y)) return false;
    out->kind = Paint::Kind::Color;
    out->color = MixColor(x, y, t);
    return true;
}

}  // namespace

bool Blend(std::wstring_view property, const Style &a, const Style &b, float t, Style *out) {
    const detail::Property *p = detail::FindProperty(property);
    if (!p) return false;
    const std::wstring name(property);
    auto discrete = [&] {
        p->copy(*out, t < 0.5f ? a : b);
        return false;
    };
    if (!p->animatable) return discrete();
    auto length = [&](Length Style::*f) { return MixLength(a.*f, b.*f, t, &(out->*f)) || discrete(); };
    auto edges = [&](Length (Style::*f)[4], int from, int to) {
        for (int i = from; i <= to; ++i)
            if (!MixLength((a.*f)[i], (b.*f)[i], t, &(out->*f)[i])) return discrete();
        return true;
    };
    auto number = [&](float Style::*f) {
        out->*f = Mix(a.*f, b.*f, t);
        return true;
    };
    auto color = [&](Color Style::*f) {
        out->*f = MixColor(a.*f, b.*f, t);
        return true;
    };
    if (name == L"width") return length(&Style::width);
    if (name == L"height") return length(&Style::height);
    if (name == L"min-width") return length(&Style::minWidth);
    if (name == L"min-height") return length(&Style::minHeight);
    if (name == L"max-width") return length(&Style::maxWidth);
    if (name == L"max-height") return length(&Style::maxHeight);
    if (name == L"aspect-ratio") return a.aspectRatio > 0 && b.aspectRatio > 0 ? number(&Style::aspectRatio) : discrete();
    static const wchar_t *const kEdges[] = {L"top", L"right", L"bottom", L"left"};
    for (int i = 0; i < 4; ++i) {
        if (name == std::wstring(L"margin-") + kEdges[i]) return edges(&Style::margin, i, i);
        if (name == std::wstring(L"padding-") + kEdges[i]) return edges(&Style::padding, i, i);
        if (name == kEdges[i]) return edges(&Style::inset, i, i);
        if (name == std::wstring(L"border-") + kEdges[i] + L"-width") return edges(&Style::borderWidth, i, i);
        if (name == std::wstring(L"border-") + kEdges[i] + L"-color") {
            out->borderColor[i] = MixColor(a.borderCurrentColor[i] ? a.color : a.borderColor[i], b.borderCurrentColor[i] ? b.color : b.borderColor[i], t);
            out->borderCurrentColor[i] = false;
            return true;
        }
    }
    if (name == L"margin") return edges(&Style::margin, 0, 3);
    if (name == L"padding") return edges(&Style::padding, 0, 3);
    if (name == L"inset") return edges(&Style::inset, 0, 3);
    if (name == L"border-width") return edges(&Style::borderWidth, 0, 3);
    if (name == L"border-color" || name == L"border" || name == L"border-top" || name == L"border-right" || name == L"border-bottom" ||
        name == L"border-left") {
        bool ok = true;
        for (int i = 0; i < 4; ++i) {
            out->borderColor[i] = MixColor(a.borderCurrentColor[i] ? a.color : a.borderColor[i], b.borderCurrentColor[i] ? b.color : b.borderColor[i], t);
            out->borderCurrentColor[i] = false;
            if (name != L"border-color") {
                if (!MixLength(a.borderWidth[i], b.borderWidth[i], t, &out->borderWidth[i])) ok = false;
                out->borderStyle[i] = t < 0.5f ? a.borderStyle[i] : b.borderStyle[i];
            }
        }
        return ok;
    }
    if (name.find(L"radius") != std::wstring::npos) {
        int from = 0, to = 3;
        if (name == L"border-top-left-radius") from = to = 0;
        else if (name == L"border-top-right-radius") from = to = 1;
        else if (name == L"border-bottom-right-radius") from = to = 2;
        else if (name == L"border-bottom-left-radius") from = to = 3;
        for (int i = from; i <= to; ++i)
            for (int k = 0; k < 2; ++k)
                if (!MixLength(a.radius[i][k], b.radius[i][k], t, &out->radius[i][k])) return discrete();
        return true;
    }
    if (name == L"row-gap") return length(&Style::rowGap);
    if (name == L"column-gap") return length(&Style::columnGap);
    if (name == L"gap") return (MixLength(a.rowGap, b.rowGap, t, &out->rowGap) && MixLength(a.columnGap, b.columnGap, t, &out->columnGap)) || discrete();
    if (name == L"flex-grow") return number(&Style::flexGrow);
    if (name == L"flex-shrink") return number(&Style::flexShrink);
    if (name == L"flex-basis") return length(&Style::flexBasis);
    if (name == L"flex") {
        number(&Style::flexGrow);
        number(&Style::flexShrink);
        return MixLength(a.flexBasis, b.flexBasis, t, &out->flexBasis) || discrete();
    }
    if (name == L"color") return color(&Style::color);
    if (name == L"font-size" || name == L"font") return length(&Style::fontSize);
    if (name == L"font-weight") {
        out->fontWeight = std::clamp((int)std::lround(Mix((float)a.fontWeight, (float)b.fontWeight, t)), 1, 1000);
        return true;
    }
    if (name == L"letter-spacing") return length(&Style::letterSpacing);
    if (name == L"word-spacing") return length(&Style::wordSpacing);
    if (name == L"line-height") {
        if (a.lineHeightNumber > 0 && b.lineHeightNumber > 0) return number(&Style::lineHeightNumber);
        if (a.lineHeightNumber == 0 && b.lineHeightNumber == 0) return length(&Style::lineHeight);
        return discrete();
    }
    if (name == L"text-shadow") return MixShadows(a.textShadow, b.textShadow, t, a.color, b.color, &out->textShadow) || discrete();
    if (name == L"box-shadow") return MixShadows(a.boxShadow, b.boxShadow, t, a.color, b.color, &out->boxShadow) || discrete();
    if (name == L"-webkit-text-stroke-width") return length(&Style::textStrokeWidth);
    if (name == L"-webkit-text-stroke-color" || name == L"-webkit-text-stroke") {
        out->textStrokeColor = MixColor(a.textStrokeCurrentColor ? a.color : a.textStrokeColor, b.textStrokeCurrentColor ? b.color : b.textStrokeColor, t);
        out->textStrokeCurrentColor = false;
        if (name == L"-webkit-text-stroke") return MixLength(a.textStrokeWidth, b.textStrokeWidth, t, &out->textStrokeWidth) || discrete();
        return true;
    }
    if (name == L"text-decoration-color" || name == L"text-decoration") {
        out->decorationColor = MixColor(a.decorationCurrentColor ? a.color : a.decorationColor, b.decorationCurrentColor ? b.color : b.decorationColor, t);
        out->decorationCurrentColor = false;
        return true;
    }
    if (name == L"text-decoration-thickness") return length(&Style::decorationThickness);
    if (name == L"-al-marquee-speed") return length(&Style::marqueeSpeed);
    if (name == L"vertical-align") {
        if (a.verticalAlign == VerticalAlign::Length && b.verticalAlign == VerticalAlign::Length) return length(&Style::verticalShift);
        return discrete();
    }
    if (name == L"background-color") return color(&Style::backgroundColor);
    if (name == L"background") {
        out->backgroundColor = MixColor(a.backgroundColor, b.backgroundColor, t);
        if (a.backgroundImage == b.backgroundImage) return true;
        return discrete();
    }
    if (name == L"background-size" || name == L"background-position") {
        if (name == L"background-position" && a.backgroundPosition.size() == b.backgroundPosition.size()) {
            out->backgroundPosition = a.backgroundPosition;
            for (size_t i = 0; i < a.backgroundPosition.size(); ++i)
                if (!MixLength(a.backgroundPosition[i].first, b.backgroundPosition[i].first, t, &out->backgroundPosition[i].first) ||
                    !MixLength(a.backgroundPosition[i].second, b.backgroundPosition[i].second, t, &out->backgroundPosition[i].second))
                    return discrete();
            return true;
        }
        if (name == L"background-size" && a.backgroundSize.size() == b.backgroundSize.size()) {
            out->backgroundSize = a.backgroundSize;
            for (size_t i = 0; i < a.backgroundSize.size(); ++i) {
                if (a.backgroundSize[i].kind != b.backgroundSize[i].kind) return discrete();
                if (!MixLength(a.backgroundSize[i].width, b.backgroundSize[i].width, t, &out->backgroundSize[i].width) ||
                    !MixLength(a.backgroundSize[i].height, b.backgroundSize[i].height, t, &out->backgroundSize[i].height))
                    return discrete();
            }
            return true;
        }
        return discrete();
    }
    if (name == L"opacity") return number(&Style::opacity);
    if (name == L"filter") return MixFilters(a.filter, b.filter, t, &out->filter) || discrete();
    if (name == L"backdrop-filter") return MixFilters(a.backdropFilter, b.backdropFilter, t, &out->backdropFilter) || discrete();
    if (name == L"transform") return MixTransforms(a.transform, b.transform, t, &out->transform) || discrete();
    if (name == L"translate") {
        const std::pair<Length, Length> zero{Length{}, Length{}};
        const auto x = a.translate.value_or(zero), y = b.translate.value_or(zero);
        std::pair<Length, Length> m;
        if (!MixLength(x.first, y.first, t, &m.first) || !MixLength(x.second, y.second, t, &m.second)) return discrete();
        out->translate = m;
        return true;
    }
    if (name == L"rotate") {
        out->rotate = Mix(a.rotate.value_or(0.0f), b.rotate.value_or(0.0f), t);
        return true;
    }
    if (name == L"scale") {
        const auto x = a.scale.value_or(std::make_pair(1.0f, 1.0f)), y = b.scale.value_or(std::make_pair(1.0f, 1.0f));
        out->scale = std::make_pair(Mix(x.first, y.first, t), Mix(x.second, y.second, t));
        return true;
    }
    if (name == L"transform-origin") return (MixLength(a.originX, b.originX, t, &out->originX) && MixLength(a.originY, b.originY, t, &out->originY)) || discrete();
    if (name == L"object-position") return (MixLength(a.objectX, b.objectX, t, &out->objectX) && MixLength(a.objectY, b.objectY, t, &out->objectY)) || discrete();
    if (name == L"fill") return MixPaint(a.fill, b.fill, t, a.color, b.color, &out->fill) || discrete();
    if (name == L"stroke") return MixPaint(a.stroke, b.stroke, t, a.color, b.color, &out->stroke) || discrete();
    if (name == L"fill-opacity") return number(&Style::fillOpacity);
    if (name == L"stroke-opacity") return number(&Style::strokeOpacity);
    if (name == L"stroke-width") return number(&Style::strokeWidth);
    if (name == L"stroke-dashoffset") return number(&Style::dashOffset);
    if (name == L"stroke-dasharray") {
        if (a.dashArray.size() != b.dashArray.size()) return discrete();
        out->dashArray = a.dashArray;
        for (size_t i = 0; i < a.dashArray.size(); ++i) out->dashArray[i] = Mix(a.dashArray[i], b.dashArray[i], t);
        return true;
    }
    if (name == L"accent-color") {
        if (a.accentAuto || b.accentAuto) return discrete();
        return color(&Style::accentColor);
    }
    return discrete();
}

}  // namespace animelogon::css
