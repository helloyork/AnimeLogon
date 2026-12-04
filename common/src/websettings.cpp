#include "animelogon/websettings.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>

#include "animelogon/files.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/xml.h"

namespace animelogon::websettings {

// --- conditions -----------------------------------------------------------------------------------

// A value as the page's script holds it, for comparing as JavaScript's == does.
struct Js {
    enum class Type { Bool, Number, String } type = Type::String;
    bool flag = false;
    double number = 0;
    std::wstring text;
};

struct Condition {
    enum class Op { Or, And, Not, Is, Equal, Unequal, Literal } op = Op::Literal;
    std::vector<std::shared_ptr<const Condition>> parts;  // Or, And: two or more; Not: one
    std::wstring id;                                      // Is, Equal, Unequal
    Js literal;                                           // Equal, Unequal, Literal
};

namespace {

using Node = std::shared_ptr<Condition>;

bool IsNumberText(std::wstring_view s) {
    size_t i = 0;
    if (i < s.size() && s[i] == L'-') ++i;
    const size_t digits = i;
    while (i < s.size() && s[i] >= L'0' && s[i] <= L'9') ++i;
    if (i == digits) return false;
    if (i < s.size() && s[i] == L'.') {
        const size_t after = ++i;
        while (i < s.size() && s[i] >= L'0' && s[i] <= L'9') ++i;
        if (i == after) return false;
    }
    return i == s.size() && s.size() <= 24;
}

double NumberOf(std::wstring_view s) { return wcstod(std::wstring(s).c_str(), nullptr); }

// JavaScript's ToNumber for the strings a setting holds: "" is 0, a number is itself, else NaN.
double ToNumber(const Js &v) {
    switch (v.type) {
    case Js::Type::Bool: return v.flag ? 1 : 0;
    case Js::Type::Number: return v.number;
    default: {
        const std::wstring_view t = Trim(v.text);
        if (t.empty()) return 0;
        return IsNumberText(t) ? NumberOf(t) : NAN;
    }
    }
}

bool Truthy(const Js &v) {
    switch (v.type) {
    case Js::Type::Bool: return v.flag;
    case Js::Type::Number: return v.number != 0 && !std::isnan(v.number);
    default: return !v.text.empty();
    }
}

// a == b as JavaScript compares booleans, numbers and strings.
bool LooselyEqual(const Js &a, const Js &b) {
    if (a.type == b.type) {
        switch (a.type) {
        case Js::Type::Bool: return a.flag == b.flag;
        case Js::Type::Number: return a.number == b.number;
        default: return a.text == b.text;
        }
    }
    return ToNumber(a) == ToNumber(b);
}

// Reads a condition: ours (ids) or Wallpaper Engine's (<name>.value, mapped to ids by `names`).
class Reader {
public:
    Reader(std::wstring_view text, const std::map<std::wstring, std::wstring> *names) : s_(text), names_(names) {}

    Node Read() {
        Node n = Or();
        Space();
        return n && at_ == s_.size() ? n : nullptr;
    }

private:
    void Space() {
        while (at_ < s_.size() && (s_[at_] == L' ' || s_[at_] == L'\t' || s_[at_] == L'\r' || s_[at_] == L'\n')) ++at_;
    }
    bool Take(std::wstring_view token) {
        Space();
        if (s_.substr(at_, token.size()) != token) return false;
        at_ += token.size();
        return true;
    }
    Node Join(Condition::Op op, std::vector<Node> parts) {
        if (parts.size() == 1) return parts[0];
        auto n = std::make_shared<Condition>();
        n->op = op;
        for (auto &p : parts) n->parts.push_back(std::move(p));
        return n;
    }
    Node Or() {
        std::vector<Node> parts;
        do {
            Node n = And();
            if (!n) return nullptr;
            parts.push_back(std::move(n));
        } while (Take(L"||"));
        return Join(Condition::Op::Or, std::move(parts));
    }
    Node And() {
        std::vector<Node> parts;
        do {
            Node n = Not();
            if (!n) return nullptr;
            parts.push_back(std::move(n));
        } while (Take(L"&&"));
        return Join(Condition::Op::And, std::move(parts));
    }
    Node Not() {
        if (++depth_ > 32) return nullptr;
        Space();
        Node out;
        if (at_ < s_.size() && s_[at_] == L'!' && s_.substr(at_, 2) != L"!=") {
            ++at_;
            Node inner = Not();
            if (inner) {
                out = std::make_shared<Condition>();
                out->op = Condition::Op::Not;
                out->parts.push_back(std::move(inner));
            }
        } else if (Take(L"(")) {
            out = Or();
            if (out && !Take(L")")) out = nullptr;
        } else {
            out = Comparison();
        }
        --depth_;
        return out;
    }
    bool Literal(Js *out) {
        Space();
        if (at_ >= s_.size()) return false;
        const wchar_t c = s_[at_];
        if (c == L'\'' || c == L'"') {
            std::wstring text;
            for (++at_; at_ < s_.size() && s_[at_] != c; ++at_) {
                wchar_t ch = s_[at_];
                if (ch == L'\\') {
                    if (++at_ >= s_.size()) return false;
                    ch = s_[at_];
                    if (ch != L'\\' && ch != L'\'' && ch != L'"') return false;
                }
                if (ch < 0x20) return false;
                text += ch;
            }
            if (at_ >= s_.size() || text.size() > kMaxText) return false;
            ++at_;
            out->type = Js::Type::String;
            out->text = std::move(text);
            return true;
        }
        const size_t start = at_;
        while (at_ < s_.size() && (iswalnum(s_[at_]) || s_[at_] == L'.' || s_[at_] == L'-' || s_[at_] == L'_' || s_[at_] == L'$')) ++at_;
        const std::wstring_view word = s_.substr(start, at_ - start);
        if (word == L"true" || word == L"false") {
            out->type = Js::Type::Bool;
            out->flag = word == L"true";
            return true;
        }
        if (IsNumberText(word)) {
            out->type = Js::Type::Number;
            out->number = NumberOf(word);
            out->text = word;  // written back as it was
            return true;
        }
        at_ = start;
        return false;
    }
    // An id of ours, or Wallpaper Engine's <name>.value, as the id it maps to.
    bool Name(std::wstring *id) {
        Space();
        const size_t start = at_;
        while (at_ < s_.size() && (iswalnum(s_[at_]) || s_[at_] == L'.' || s_[at_] == L'-' || s_[at_] == L'_' || s_[at_] == L'$')) ++at_;
        std::wstring word(s_.substr(start, at_ - start));
        if (word.empty() || word == L"true" || word == L"false" || IsNumberText(word)) {
            at_ = start;
            return false;
        }
        if (!names_) {
            if (!skin::IsSettingId(word)) return false;
            *id = std::move(word);
            return true;
        }
        constexpr std::wstring_view kValue = L".value";
        if (word.size() <= kValue.size() || word.compare(word.size() - kValue.size(), kValue.size(), kValue) != 0) return false;
        const auto it = names_->find(word.substr(0, word.size() - kValue.size()));
        if (it == names_->end()) return false;
        *id = it->second;
        return true;
    }
    Node Comparison() {
        auto n = std::make_shared<Condition>();
        if (Literal(&n->literal)) {
            n->op = Condition::Op::Literal;
            return n;
        }
        if (!Name(&n->id)) return nullptr;
        // === and !== compare as == and != do here: settings hold no values they would tell apart.
        if (Take(L"===") || Take(L"==")) n->op = Condition::Op::Equal;
        else if (Take(L"!==") || Take(L"!=")) n->op = Condition::Op::Unequal;
        else {
            n->op = Condition::Op::Is;
            return n;
        }
        return Literal(&n->literal) ? n : nullptr;
    }

    std::wstring_view s_;
    const std::map<std::wstring, std::wstring> *names_;
    size_t at_ = 0;
    int depth_ = 0;
};

std::wstring LiteralText(const Js &v) {
    switch (v.type) {
    case Js::Type::Bool: return v.flag ? L"true" : L"false";
    case Js::Type::Number: return v.text;
    default: {
        std::wstring out = L"'";
        for (wchar_t c : v.text) {
            if (c == L'\'' || c == L'\\') out += L'\\';
            out += c;
        }
        return out + L"'";
    }
    }
}

int Precedence(Condition::Op op) {
    return op == Condition::Op::Or ? 0 : op == Condition::Op::And ? 1 : 2;
}

std::wstring Print(const Condition &c) {
    switch (c.op) {
    case Condition::Op::Or:
    case Condition::Op::And: {
        std::wstring out;
        for (const auto &p : c.parts) {
            if (!out.empty()) out += c.op == Condition::Op::Or ? L" || " : L" && ";
            const bool wrap = Precedence(p->op) < Precedence(c.op);
            out += wrap ? L"(" + Print(*p) + L")" : Print(*p);
        }
        return out;
    }
    case Condition::Op::Not: {
        const Condition &p = *c.parts[0];
        const bool wrap = p.op == Condition::Op::Or || p.op == Condition::Op::And || p.op == Condition::Op::Equal ||
                          p.op == Condition::Op::Unequal;
        return L"!" + (wrap ? L"(" + Print(p) + L")" : Print(p));
    }
    case Condition::Op::Is: return c.id;
    case Condition::Op::Equal: return c.id + L" == " + LiteralText(c.literal);
    case Condition::Op::Unequal: return c.id + L" != " + LiteralText(c.literal);
    default: return LiteralText(c.literal);
    }
}

void IdsIn(const Condition &c, std::set<std::wstring> *ids) {
    if (!c.id.empty()) ids->insert(c.id);
    for (const auto &p : c.parts) IdsIn(*p, ids);
}

// --- values ---------------------------------------------------------------------------------------

bool PlainLine(std::wstring_view text, size_t max) {
    if (text.size() > max) return false;
    for (wchar_t c : text)
        if (c < 0x20 || c == 0x7F) return false;
    return true;
}

bool ParseNumber(std::wstring_view text, double *out) {
    const std::wstring_view t = Trim(text);
    if (t.empty() || t.size() != text.size() || !IsNumberText(t)) return false;
    const double v = NumberOf(t);
    if (!std::isfinite(v)) return false;
    *out = v;
    return true;
}

// The shortest text that reads back as the same number.
std::wstring Decimal(double v) {
    if (v == 0) return L"0";
    for (int digits = 1; digits <= 17; ++digits) {
        wchar_t buffer[64];
        swprintf_s(buffer, L"%.*g", digits, v);
        std::wstring s = buffer;
        if (s.find(L'e') != std::wstring::npos || s.find(L'E') != std::wstring::npos) {
            // Plain decimals only: settings.ini and conditions read no exponents.
            swprintf_s(buffer, L"%.*f", std::clamp(digits + 6, 0, 20), v);
            s = buffer;
            if (s.find(L'.') != std::wstring::npos) {
                while (!s.empty() && s.back() == L'0') s.pop_back();
                if (!s.empty() && s.back() == L'.') s.pop_back();
            }
        }
        if (wcstod(s.c_str(), nullptr) == v) return s;
    }
    return Format(L"%.17g", v);
}

bool IsColor(std::wstring_view text) {
    if (text.size() != 7 || text[0] != L'#') return false;
    for (size_t i = 1; i < 7; ++i)
        if (!iswxdigit(text[i])) return false;
    return true;
}

bool IsName(std::wstring_view name) {
    if (name.empty() || name.size() > kMaxName) return false;
    for (wchar_t c : name)
        if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_' || c == L'$'))
            return false;
    return true;
}

Js JsOf(const Setting &s, const std::wstring &value) {
    Js v;
    switch (s.kind) {
    case Kind::Toggle: v.type = Js::Type::Bool, v.flag = value == L"true"; break;
    case Kind::Number: v.type = Js::Type::Number, v.number = NumberOf(value); break;
    case Kind::Choice:
        if (s.numeric) v.type = Js::Type::Number, v.number = NumberOf(value);
        else v.text = value;
        break;
    default: v.text = value; break;
    }
    return v;
}

bool Evaluate(const Condition &c, const Document &d, const Values &values) {
    switch (c.op) {
    case Condition::Op::Or:
        for (const auto &p : c.parts)
            if (Evaluate(*p, d, values)) return true;
        return false;
    case Condition::Op::And:
        for (const auto &p : c.parts)
            if (!Evaluate(*p, d, values)) return false;
        return true;
    case Condition::Op::Not: return !Evaluate(*c.parts[0], d, values);
    case Condition::Op::Literal: return Truthy(c.literal);
    default: break;
    }
    const Setting *s = d.Find(c.id);
    if (!s) return true;  // Parse refuses this; shown rather than lost
    const Js v = JsOf(*s, ValueOf(*s, values));
    if (c.op == Condition::Op::Is) return Truthy(v);
    const bool equal = LooselyEqual(v, c.literal);
    return c.op == Condition::Op::Equal ? equal : !equal;
}

// --- reading --------------------------------------------------------------------------------------

const wchar_t *KindName(Kind k) {
    switch (k) {
    case Kind::Toggle: return L"toggle";
    case Kind::Number: return L"number";
    case Kind::Choice: return L"choice";
    case Kind::Color: return L"color";
    case Kind::Text: return L"text";
    case Kind::File: return L"file";
    default: return L"note";
    }
}

bool KindOf(std::wstring_view name, Kind *k) {
    for (Kind each : {Kind::Toggle, Kind::Number, Kind::Choice, Kind::Color, Kind::Text, Kind::File, Kind::Note})
        if (name == KindName(each)) {
            *k = each;
            return true;
        }
    return false;
}

std::wstring LabelAttribute(i18n::Lang lang) { return std::wstring(L"label.") + i18n::Tag(lang); }

class Parser {
public:
    explicit Parser(std::wstring *why) : why_(why) {}

    bool Fail(const xml::Element &e, const std::wstring &what) {
        if (why_) *why_ = Format(L"line %d: ", e.line) + what;
        return false;
    }

    // Takes the label attributes, and any of `allowed`, refusing the rest.
    bool Attributes(const xml::Element &e, std::initializer_list<const wchar_t *> allowed, Label *label) {
        for (const auto &[name, value] : e.attributes) {
            bool known = std::any_of(allowed.begin(), allowed.end(), [&](const wchar_t *a) { return name == a; });
            if (name == L"label") {
                known = true;
                label->fallback = value;
            }
            for (size_t i = 0; i < std::size(i18n::kLanguages); ++i)
                if (name == LabelAttribute(i18n::kLanguages[i])) {
                    known = true;
                    label->byLanguage[i] = value;
                }
            if (!known) return Fail(e, L"unknown attribute " + name + L" on <" + e.name + L">");
            if (name.compare(0, 5, L"label") == 0 && (value.empty() || !PlainLine(value, kMaxLabel)))
                return Fail(e, L"invalid " + name);
        }
        return true;
    }

    bool Condition(const xml::Element &e, std::wstring *when, std::shared_ptr<const websettings::Condition> *parsed) {
        const std::wstring *w = e.Find(L"when");
        if (!w) return true;
        if (w->empty() || w->size() > kMaxCondition) return Fail(e, L"invalid when");
        Node n = Reader(*w, nullptr).Read();
        if (!n) return Fail(e, L"invalid when: " + *w);
        *when = Print(*n);
        if (*when != *w) return Fail(e, L"when is not written as it reads: " + *w);
        *parsed = std::move(n);
        return true;
    }

    bool Item(const xml::Element &e, int group, Document *d) {
        Setting s;
        s.group = group;
        if (!KindOf(e.name, &s.kind)) return Fail(e, L"unknown setting <" + e.name + L">");
        if (d->settings.size() + d->groups.size() >= kMaxSettings) return Fail(e, L"too many settings");
        if (s.kind == Kind::Choice ? e.children.empty() : !e.children.empty())
            return Fail(e, s.kind == Kind::Choice ? L"a choice needs options" : L"<" + e.name + L"> holds nothing");
        bool ok = false;
        switch (s.kind) {
        case Kind::Toggle: ok = Attributes(e, {L"id", L"name", L"default", L"when"}, &s.label); break;
        case Kind::Number:
            ok = Attributes(e, {L"id", L"name", L"min", L"max", L"step", L"precision", L"default", L"when"}, &s.label);
            break;
        case Kind::Choice: ok = Attributes(e, {L"id", L"name", L"default", L"numeric", L"when"}, &s.label); break;
        case Kind::Color:
        case Kind::Text: ok = Attributes(e, {L"id", L"name", L"default", L"when"}, &s.label); break;
        case Kind::File: ok = Attributes(e, {L"id", L"name", L"accept", L"when"}, &s.label); break;
        case Kind::Note: ok = Attributes(e, {L"when"}, &s.label); break;
        }
        if (!ok || !Condition(e, &s.when, &s.condition)) return false;
        if (s.kind == Kind::Note) {
            if (s.label.empty()) return Fail(e, L"a note needs a label");
            d->settings.push_back(std::move(s));
            return true;
        }
        const std::wstring *id = e.Find(L"id"), *name = e.Find(L"name"), *def = e.Find(L"default");
        if (!id || !skin::IsSettingId(*id) || *id == L"ref" || *id == L"visible") return Fail(e, L"invalid id");
        if (!name || !IsName(*name)) return Fail(e, L"invalid name");
        if (!ids_.insert(*id).second) return Fail(e, L"repeated id " + *id);
        if (!names_.insert(*name).second) return Fail(e, L"repeated name " + *name);
        s.id = *id;
        s.name = *name;
        if (s.kind == Kind::Number) {
            double precision = 0;
            const std::wstring *min = e.Find(L"min"), *max = e.Find(L"max"), *step = e.Find(L"step"), *p = e.Find(L"precision");
            if (!min || !max || !step || !p || !ParseNumber(*min, &s.min) || !ParseNumber(*max, &s.max) ||
                !ParseNumber(*step, &s.step) || !ParseNumber(*p, &precision) || s.min >= s.max || s.step <= 0 ||
                s.step > s.max - s.min || precision < 0 || precision > 6 || precision != std::floor(precision) ||
                *min != Decimal(s.min) || *max != Decimal(s.max) || *step != Decimal(s.step))
                return Fail(e, L"invalid range");
            s.precision = (int)precision;
        }
        if (s.kind == Kind::Choice) {
            const std::wstring *numeric = e.Find(L"numeric");
            if (numeric && *numeric != L"true") return Fail(e, L"invalid numeric");
            s.numeric = numeric != nullptr;
            std::set<std::wstring> values;
            for (const xml::Element &o : e.children) {
                Option option;
                const std::wstring *value = o.Find(L"value");
                if (o.name != L"option" || !o.children.empty()) return Fail(o, L"a choice holds only options");
                if (!Attributes(o, {L"value"}, &option.label)) return false;
                if (!value || !PlainLine(*value, kMaxText)) return Fail(o, L"invalid value");
                double ignored = 0;
                if (s.numeric && (!ParseNumber(*value, &ignored) || *value != Decimal(ignored)))
                    return Fail(o, L"a numeric choice's values are numbers");
                if (!values.insert(*value).second) return Fail(o, L"repeated value " + *value);
                option.value = *value;
                s.options.push_back(std::move(option));
            }
            if (s.options.size() > kMaxOptions) return Fail(e, L"too many options");
        }
        if (s.kind == Kind::File) {
            const std::wstring *accept = e.Find(L"accept");
            if (accept && *accept != L"image" && *accept != L"video") return Fail(e, L"invalid accept");
            if (accept) s.accept = *accept;
        } else {
            if (!def || !Accepts(s, *def)) return Fail(e, L"invalid default");
            s.fallback = *def;
        }
        d->settings.push_back(std::move(s));
        return true;
    }

    bool Read(const xml::Element &root, Document *d) {
        if (root.name != L"web-settings") return Fail(root, L"the root is not <web-settings>");
        const std::wstring *format = root.Find(L"format");
        if (root.attributes.size() != 1 || !format || *format != L"1") return Fail(root, L"<web-settings> needs format=\"1\"");
        for (const xml::Element &e : root.children) {
            if (e.name != L"group") {
                if (!Item(e, -1, d)) return false;
                continue;
            }
            Group g;
            if (!Attributes(e, {L"when"}, &g.label) || !Condition(e, &g.when, &g.condition)) return false;
            if (g.label.empty() || e.children.empty()) return Fail(e, L"a group needs a label and settings");
            if (d->settings.size() + d->groups.size() >= kMaxSettings) return Fail(e, L"too many settings");
            d->groups.push_back(std::move(g));
            for (const xml::Element &c : e.children) {
                if (c.name == L"group") return Fail(c, L"groups do not nest");
                if (!Item(c, (int)d->groups.size() - 1, d)) return false;
            }
        }
        // Conditions name settings that hold a value, never their own.
        auto check = [&](const websettings::Condition *c, const std::wstring &self) {
            if (!c) return true;
            std::set<std::wstring> ids;
            IdsIn(*c, &ids);
            for (const std::wstring &id : ids) {
                const Setting *s = d->Find(id);
                if (!s || s->kind == Kind::Note || id == self) {
                    if (why_) *why_ = L"a condition names " + id + L", which it cannot depend on";
                    return false;
                }
            }
            return true;
        };
        for (const Setting &s : d->settings)
            if (!check(s.condition.get(), s.id)) return false;
        for (const Group &g : d->groups)
            if (!check(g.condition.get(), L"")) return false;
        return true;
    }

private:
    std::wstring *why_;
    std::set<std::wstring> ids_, names_;
};

void PutLabel(const Label &label, xml::Element *e) {
    if (!label.fallback.empty()) e->attributes.emplace_back(L"label", label.fallback);
    for (size_t i = 0; i < std::size(i18n::kLanguages); ++i)
        if (!label.byLanguage[i].empty()) e->attributes.emplace_back(LabelAttribute(i18n::kLanguages[i]), label.byLanguage[i]);
}

void Escape(const std::wstring &text, std::string *out) {
    *out += '"';
    for (wchar_t c : text) {
        if (c == L'"' || c == L'\\') *out += '\\', *out += (char)c;
        else if (c < 0x20) *out += ToUtf8(Format(L"\\u%04x", (unsigned)c));
        else *out += ToUtf8(std::wstring(1, c));
    }
    *out += '"';
}

}  // namespace

std::wstring NumberText(double value) { return Decimal(value); }

std::wstring Label::In(i18n::Lang lang) const {
    for (size_t i = 0; i < std::size(i18n::kLanguages); ++i)
        if (i18n::kLanguages[i] == lang && !byLanguage[i].empty()) return byLanguage[i];
    if (!fallback.empty()) return fallback;
    // Another language's rather than nothing: English first, then the others in order.
    for (i18n::Lang l : {i18n::Lang::En, i18n::Lang::ZhHans, i18n::Lang::ZhHant, i18n::Lang::Ja})
        for (size_t i = 0; i < std::size(i18n::kLanguages); ++i)
            if (i18n::kLanguages[i] == l && !byLanguage[i].empty()) return byLanguage[i];
    return L"";
}

bool Label::empty() const {
    if (!fallback.empty()) return false;
    for (const auto &l : byLanguage)
        if (!l.empty()) return false;
    return true;
}

const Setting *Document::Find(std::wstring_view id) const {
    if (id.empty()) return nullptr;
    for (const Setting &s : settings)
        if (s.id == id) return &s;
    return nullptr;
}

bool Parse(std::string_view utf8, Document *out, std::wstring *why) {
    xml::Limits limits;
    limits.bytes = kMaxBytes;
    limits.depth = 5;
    limits.elements = 1 + kMaxSettings * (1 + kMaxOptions);
    limits.value = std::max(kMaxLabel, kMaxCondition);
    xml::Element root;
    if (!xml::Parse(utf8, &root, why, limits)) return false;
    Document d;
    if (!Parser(why).Read(root, &d)) return false;
    *out = std::move(d);
    return true;
}

std::string Write(const Document &d) {
    xml::Element root{L"web-settings", {{L"format", L"1"}}, {}, 0};
    int open = -1;
    for (const Setting &s : d.settings) {
        if (s.group != open) {
            open = s.group;
            if (open >= 0) {
                const Group &g = d.groups[(size_t)open];
                xml::Element e{L"group", {}, {}, 0};
                PutLabel(g.label, &e);
                if (!g.when.empty()) e.attributes.emplace_back(L"when", g.when);
                root.children.push_back(std::move(e));
            }
        }
        xml::Element e{KindName(s.kind), {}, {}, 0};
        if (s.kind != Kind::Note) e.attributes.emplace_back(L"id", s.id), e.attributes.emplace_back(L"name", s.name);
        PutLabel(s.label, &e);
        switch (s.kind) {
        case Kind::Number:
            e.attributes.emplace_back(L"min", Decimal(s.min));
            e.attributes.emplace_back(L"max", Decimal(s.max));
            e.attributes.emplace_back(L"step", Decimal(s.step));
            e.attributes.emplace_back(L"precision", std::to_wstring(s.precision));
            break;
        case Kind::Choice:
            if (s.numeric) e.attributes.emplace_back(L"numeric", L"true");
            for (const Option &o : s.options) {
                xml::Element oe{L"option", {{L"value", o.value}}, {}, 0};
                PutLabel(o.label, &oe);
                e.children.push_back(std::move(oe));
            }
            break;
        case Kind::File:
            if (!s.accept.empty()) e.attributes.emplace_back(L"accept", s.accept);
            break;
        default: break;
        }
        if (s.kind != Kind::Note && s.kind != Kind::File) e.attributes.emplace_back(L"default", s.fallback);
        if (!s.when.empty()) e.attributes.emplace_back(L"when", s.when);
        (open >= 0 ? root.children.back().children : root.children).push_back(std::move(e));
    }
    return xml::Write(root);
}

bool Accepts(const Setting &s, const std::wstring &value) {
    switch (s.kind) {
    case Kind::Toggle: return value == L"true" || value == L"false";
    case Kind::Number: {
        double v = 0;
        // A little past the ends, for the decimals a slider rounds to.
        const double slack = (s.max - s.min) * 1e-9;
        return ParseNumber(value, &v) && v >= s.min - slack && v <= s.max + slack;
    }
    case Kind::Choice:
        return std::any_of(s.options.begin(), s.options.end(), [&](const Option &o) { return o.value == value; });
    case Kind::Color: return IsColor(value);
    case Kind::Text: return PlainLine(value, kMaxText);
    case Kind::File: return value.empty() || files::IsFileId(value);
    default: return false;
    }
}

std::wstring ValueOf(const Setting &s, const Values &values) {
    const auto it = s.id.empty() ? values.end() : values.find(s.id);
    return it != values.end() && Accepts(s, it->second) ? it->second : s.fallback;
}

bool Shown(const Document &d, const Values &values, const Setting &s) {
    if (s.condition && !Evaluate(*s.condition, d, values)) return false;
    if (s.group >= 0 && (size_t)s.group < d.groups.size()) {
        const Group &g = d.groups[(size_t)s.group];
        if (g.condition && !Evaluate(*g.condition, d, values)) return false;
    }
    return true;
}

Values Changed(const Document &d, const Values &values, std::vector<std::wstring> *rejected) {
    Values out;
    for (const auto &[id, value] : values) {
        const Setting *s = d.Find(id);
        if (!s || s->kind == Kind::Note || !Accepts(*s, value)) {
            if (rejected) rejected->push_back(id);
        } else if (value != s->fallback) {
            out[id] = value;
        }
    }
    return out;
}

Document Baked(const Document &d, const Values &values) {
    Document out = d;
    for (Setting &s : out.settings)
        if (s.kind != Kind::Note && s.kind != Kind::File) s.fallback = ValueOf(s, values);
    return out;
}

std::string Properties(const Document &d, const Values &values, FileUrl file) {
    std::string out = "{";
    for (const Setting &s : d.settings) {
        if (s.kind == Kind::Note) continue;
        if (out.size() > 1) out += ',';
        Escape(s.name, &out);
        out += ":{\"value\":";
        const std::wstring v = ValueOf(s, values);
        switch (s.kind) {
        case Kind::Toggle: out += v == L"true" ? "true" : "false"; break;
        case Kind::Number: out += ToUtf8(Decimal(NumberOf(v))); break;
        case Kind::Choice:
            if (s.numeric) out += ToUtf8(Decimal(NumberOf(v)));
            else Escape(v, &out);
            break;
        case Kind::Color: {
            const unsigned rgb = wcstoul(v.c_str() + 1, nullptr, 16);
            Escape(Format(L"%s %s %s", Decimal(((rgb >> 16) & 255) / 255.0).c_str(),
                          Decimal(((rgb >> 8) & 255) / 255.0).c_str(), Decimal((rgb & 255) / 255.0).c_str()),
                   &out);
            break;
        }
        case Kind::File: Escape(v.empty() || !file ? std::wstring() : file(v), &out); break;
        default: Escape(v, &out); break;
        }
        out += '}';
    }
    return out + "}";
}

std::wstring ConditionFrom(std::wstring_view javascript, const std::map<std::wstring, std::wstring> &ids) {
    if (javascript.size() > kMaxCondition * 4) return L"";
    Node n = Reader(javascript, &ids).Read();
    if (!n) return L"";
    std::wstring out = Print(*n);
    return out.size() <= kMaxCondition ? out : L"";
}

std::wstring IdFor(std::wstring_view name, const std::vector<std::wstring> &taken) {
    std::wstring base;
    for (wchar_t c : name) {
        if (c >= L'A' && c <= L'Z') base += (wchar_t)(c - L'A' + L'a');
        else if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9')) base += c;
        else if ((c == L'_' || c == L'-') && !base.empty() && base.back() != L'-') base += L'-';
    }
    while (!base.empty() && base.back() == L'-') base.pop_back();
    if (base.empty() || base == L"ref" || base == L"visible") base = L"property" + (base.empty() ? L"" : L"-" + base);
    base = base.substr(0, skin::kMaxSettingId - 4);
    while (!base.empty() && base.back() == L'-') base.pop_back();
    auto free = [&](const std::wstring &id) { return std::find(taken.begin(), taken.end(), id) == taken.end(); };
    if (free(base)) return base;
    for (int n = 2;; ++n) {
        const std::wstring id = base + L"-" + std::to_wstring(n);
        if (free(id)) return id;
    }
}

std::wstring ColorFrom(std::wstring_view rgb) {
    double channel[3];
    size_t at = 0;
    for (double &c : channel) {
        while (at < rgb.size() && rgb[at] == L' ') ++at;
        const size_t start = at;
        while (at < rgb.size() && rgb[at] != L' ') ++at;
        const std::wstring word(rgb.substr(start, at - start));
        wchar_t *end = nullptr;
        c = wcstod(word.c_str(), &end);
        if (word.empty() || *end || !std::isfinite(c)) return L"";
        c = std::clamp(c, 0.0, 1.0);
    }
    while (at < rgb.size() && rgb[at] == L' ') ++at;
    if (at != rgb.size()) return L"";
    return Format(L"#%02X%02X%02X", (int)std::lround(channel[0] * 255), (int)std::lround(channel[1] * 255),
                  (int)std::lround(channel[2] * 255));
}

}  // namespace animelogon::websettings
