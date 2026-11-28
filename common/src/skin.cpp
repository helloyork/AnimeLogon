#include "animelogon/skin.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <set>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/clock.h"
#include "animelogon/text.h"

namespace animelogon::skin {
namespace {

const wchar_t *const kAnchors[] = {L"top-left", L"top", L"top-right", L"left", L"center",
                                   L"right", L"bottom-left", L"bottom", L"bottom-right"};
// The words each attribute that takes one of a few words may be, by its Type.
const wchar_t *const kAligns[] = {L"auto", L"left", L"center", L"right"};
const wchar_t *const kStyles[] = {L"normal", L"italic"};
const wchar_t *const kCases[] = {L"none", L"upper", L"lower"};
const wchar_t *const kBools[] = {L"true", L"false"};
const wchar_t *const kEnters[] = {L"fade", L"rise", L"zoom", L"none"};
const wchar_t *const kFigures[] = {L"proportional", L"tabular"};
const wchar_t *const kShapes[] = {L"glow", L"plate"};
const wchar_t *const kModes[] = {L"bars", L"line", L"area"};
const wchar_t *const kDirections[] = {L"up", L"down", L"both"};
const wchar_t *const kBasses[] = {L"left", L"right", L"middle"};
const wchar_t *const kGradients[] = {L"horizontal", L"vertical", L"level"};
const wchar_t *const kFigureNames[] = {L"rect", L"ellipse", L"ring", L"arc", L"line"};
enum class Type {
    Label, Anchor, Number, Align, Template, Font, Weight, Style, Color, Case, Bool, Condition, Date, Fraction, Enter,
    Figures, Shape, Count, Mode, Direction, Bass, Gradient, Stops, Asset, Figure
};

// `adjustable` attributes can be set by hand in the settings app.
struct AttributeSpec {
    const wchar_t *name;
    Type type;
    double min = 0, max = 0;
    bool adjustable = true;
};

const AttributeSpec kPanel[] = {{L"label", Type::Label, 0, 0, false}, {L"anchor", Type::Anchor},
                                {L"size", Type::Number, 1, 50},       {L"margin", Type::Number, 0, 40},
                                {L"offset-x", Type::Number, -50, 50}, {L"offset-y", Type::Number, -50, 50},
                                {L"align", Type::Align},              {L"when", Type::Condition, 0, 0, false},
                                {L"until", Type::Date, 0, 0, false}, {L"enter", Type::Enter},
                                {L"enter-delay", Type::Number, 0, 10}, {L"enter-duration", Type::Number, 0, 5},
                                {L"opacity", Type::Number, 0, 1}};
const AttributeSpec kLine[] = {{L"label", Type::Label, 0, 0, false}, {L"gap", Type::Number, -2, 4},
                               {L"when", Type::Condition, 0, 0, false}, {L"show", Type::Bool}};
const AttributeSpec kText[] = {{L"label", Type::Label, 0, 0, false}, {L"value", Type::Template, 0, 0, false},
                               {L"when", Type::Condition, 0, 0, false},
                               {L"font", Type::Font},                {L"size", Type::Number, 0.05, 4},
                               {L"weight", Type::Weight},            {L"style", Type::Style},
                               {L"color", Type::Color},              {L"opacity", Type::Number, 0, 1},
                               {L"tracking", Type::Number, -0.5, 1}, {L"space", Type::Number, 0, 4},
                               {L"case", Type::Case},                {L"hang", Type::Bool},
                               {L"show", Type::Bool},                {L"rise", Type::Number, -1, 1},
                               {L"max", Type::Number, 0, 40},        {L"figures", Type::Figures}};
const AttributeSpec kShadow[] = {{L"label", Type::Label, 0, 0, false},
                                 {L"blur", Type::Number, 0, 1},
                                 {L"opacity", Type::Number, 0, 1},
                                 {L"x", Type::Number, -1, 1},
                                 {L"y", Type::Number, -1, 1},
                                 {L"color", Type::Color}};
const AttributeSpec kBackdrop[] = {{L"label", Type::Label, 0, 0, false}, {L"opacity", Type::Number, 0, 1},
                                   {L"color", Type::Color},              {L"shape", Type::Shape},
                                   {L"radius", Type::Number, 0, 4},      {L"padding-x", Type::Number, 0, 4},
                                   {L"padding-y", Type::Number, 0, 4}};
const AttributeSpec kBar[] = {{L"label", Type::Label, 0, 0, false}, {L"value", Type::Fraction, 0, 0, false},
                              {L"when", Type::Condition, 0, 0, false}, {L"length", Type::Number, 0.2, 40},
                              {L"thickness", Type::Number, 0.02, 1},   {L"radius", Type::Number, 0, 0.5},
                              {L"color", Type::Color},                 {L"opacity", Type::Number, 0, 1},
                              {L"track", Type::Color},                 {L"track-opacity", Type::Number, 0, 1},
                              {L"space", Type::Number, 0, 4},          {L"show", Type::Bool}};
const AttributeSpec kSpectrum[] = {
    {L"label", Type::Label, 0, 0, false},   {L"when", Type::Condition, 0, 0, false},
    {L"mode", Type::Mode},                  {L"direction", Type::Direction},
    {L"bass", Type::Bass},                  {L"length", Type::Number, 0.5, 80},
    {L"height", Type::Number, 0.05, 8},     {L"bands", Type::Count, 4, 128},
    {L"gap", Type::Number, 0, 0.95},        {L"radius", Type::Number, 0, 0.5},
    {L"stroke", Type::Number, 0.005, 1},    {L"floor", Type::Number, 0, 1},
    {L"colors", Type::Stops},               {L"flow", Type::Number, 0, 60},
    {L"gradient", Type::Gradient},          {L"opacity", Type::Number, 0, 1},
    {L"idle-opacity", Type::Number, 0, 1},  {L"peak", Type::Number, 0, 1},
    {L"sensitivity", Type::Number, 0.05, 10}, {L"smoothing", Type::Number, 0, 0.99},
    {L"low", Type::Number, 10, 20000},      {L"high", Type::Number, 20, 24000},
    {L"space", Type::Number, 0, 4},         {L"show", Type::Bool}};

struct SpecList {
    const AttributeSpec *begin;
    size_t size;
};
template <size_t N>
constexpr SpecList List(const AttributeSpec (&specs)[N]) {
    return {specs, N};
}
// The attributes an element may carry, by its name.
SpecList SpecsOf(const std::wstring &element) {
    if (element == L"panel") return List(kPanel);
    if (element == L"line") return List(kLine);
    if (element == L"text") return List(kText);
    if (element == L"shadow") return List(kShadow);
    if (element == L"backdrop") return List(kBackdrop);
    if (element == L"bar") return List(kBar);
    if (element == L"spectrum") return List(kSpectrum);
    return {nullptr, 0};
}
const AttributeSpec *SpecFor(const std::wstring &element, const std::wstring &attribute) {
    const SpecList list = SpecsOf(element);
    for (size_t i = 0; i < list.size; ++i)
        if (attribute == list.begin[i].name) return &list.begin[i];
    return nullptr;
}

template <size_t N>
int IndexOf(const wchar_t *const (&names)[N], const std::wstring &value) {
    for (size_t i = 0; i < N; ++i)
        if (value == names[i]) return (int)i;
    return -1;
}

struct WordList {
    const wchar_t *const *begin;
    size_t size;
};
template <size_t N>
constexpr WordList Words(const wchar_t *const (&words)[N]) {
    return {words, N};
}
// The words an attribute of this type may be; none for a type that is not written as a word.
WordList WordsOf(Type type) {
    switch (type) {
    case Type::Anchor: return Words(kAnchors);
    case Type::Align: return Words(kAligns);
    case Type::Style: return Words(kStyles);
    case Type::Case: return Words(kCases);
    case Type::Bool: return Words(kBools);
    case Type::Enter: return Words(kEnters);
    case Type::Figures: return Words(kFigures);
    case Type::Shape: return Words(kShapes);
    case Type::Mode: return Words(kModes);
    case Type::Direction: return Words(kDirections);
    case Type::Bass: return Words(kBasses);
    case Type::Gradient: return Words(kGradients);
    case Type::Figure: return Words(kFigureNames);
    default: return {nullptr, 0};
    }
}
bool IsWordOf(Type type, const std::wstring &value) {
    const WordList words = WordsOf(type);
    for (size_t i = 0; i < words.size; ++i)
        if (value == words.begin[i]) return true;
    return false;
}

const struct {
    const wchar_t *name;
    int weight;
} kWeights[] = {{L"thin", 100},     {L"extralight", 200}, {L"light", 300}, {L"regular", 400},
                {L"medium", 500},   {L"semibold", 600},   {L"bold", 700},  {L"extrabold", 800},
                {L"black", 900}};

bool ParseNumber(const std::wstring &text, double *out) {
    if (text.empty() || text.size() > 24) return false;
    wchar_t *end = nullptr;
    const double v = std::wcstod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(v)) return false;
    *out = v;
    return true;
}

int WeightOf(const std::wstring &text) {
    for (const auto &n : kWeights)
        if (text == n.name) return n.weight;
    double v = 0;
    return ParseNumber(text, &v) && v >= 1 && v <= 999 && v == std::floor(v) ? (int)v : 0;
}

// #RRGGBB or #RRGGBBAA, as 0xAARRGGBB.
bool ParseRgba(const std::wstring &text, uint32_t *out) {
    uint32_t rgb = 0;
    if (text.size() == 7 && ParseColor(text, &rgb)) return *out = 0xFF000000u | rgb, true;
    if (text.size() != 9 || !ParseColor(text.substr(0, 7), &rgb)) return false;
    uint32_t alpha = 0;
    if (!ParseColor(L"#0000" + text.substr(7), &alpha)) return false;
    *out = (alpha << 24) | rgb;
    return true;
}

bool IsTemplate(const std::wstring &text) {
    if (text.size() > kMaxTemplate) return false;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'}') return false;
        if (text[i] != L'{') continue;
        const size_t end = text.find(L'}', i);
        if (end == std::wstring::npos || !IsDataName(text.substr(i + 1, end - i - 1))) return false;
        i = end;
    }
    return true;
}

// "{name}" for a variable that is a fraction.
bool IsFraction(const std::wstring &text) {
    if (text.size() < 3 || text.front() != L'{' || text.back() != L'}') return false;
    const data::Variable *v = data::Find(text.substr(1, text.size() - 2));
    return v && v->kind == data::Kind::Fraction;
}

bool IsLabel(const std::wstring &text, size_t limit = kMaxLabel) {
    if (text.empty() || text.size() > limit) return false;
    for (wchar_t c : text)
        if (c < 0x20 || c == 0x7F) return false;
    return true;
}

bool Check(const AttributeSpec &spec, const std::wstring &value) {
    double v = 0;
    switch (spec.type) {
    case Type::Label: return IsLabel(value);
    case Type::Anchor:
    case Type::Align:
    case Type::Style:
    case Type::Case:
    case Type::Bool:
    case Type::Enter:
    case Type::Figures:
    case Type::Shape:
    case Type::Mode:
    case Type::Direction:
    case Type::Bass:
    case Type::Figure:
    case Type::Gradient: return IsWordOf(spec.type, value);
    case Type::Asset: return alc::IsAssetPath(value);
    case Type::Number: return ParseNumber(value, &v) && v >= spec.min && v <= spec.max;
    case Type::Template: return IsTemplate(value);
    case Type::Font: return value.empty() || IsFontFamilyName(value);
    case Type::Weight: return WeightOf(value) > 0;
    case Type::Color: {
        uint32_t c = 0;
        return ParseRgba(value, &c);
    }
    case Type::Condition: {
        data::Condition c;
        return data::ParseCondition(value, &c);
    }
    case Type::Date: {
        data::Date d;
        return data::ParseDate(value, &d);
    }
    case Type::Fraction: return IsFraction(value);
    case Type::Count: return ParseNumber(value, &v) && v == std::floor(v) && v >= spec.min && v <= spec.max;
    case Type::Stops: {
        std::vector<Stop> stops;
        return ParseStops(value, &stops);
    }
    }
    return false;
}

// Whether every value `setting` can take suits the attribute.
bool Suits(const Setting &setting, const AttributeSpec &spec) {
    switch (setting.kind) {
    case SettingKind::Choice:
    case SettingKind::Toggle:
        for (const Option &o : setting.options)
            if (!Check(spec, o.value)) return false;
        return true;
    case SettingKind::Number:
        // A count takes whole numbers only, so the setting must step by them from one.
        if (spec.type == Type::Count)
            return setting.min >= spec.min && setting.max <= spec.max && setting.min == std::floor(setting.min) &&
                   setting.step == std::floor(setting.step);
        return spec.type == Type::Number && setting.min >= spec.min && setting.max <= spec.max;
    case SettingKind::Color: return spec.type == Type::Color;
    case SettingKind::Text: return false;
    case SettingKind::Font: return spec.type == Type::Font;
    case SettingKind::Date: return spec.type == Type::Date;
    case SettingKind::Colors: return spec.type == Type::Stops;
    }
    return false;
}

class Checker {
public:
    explicit Checker(Skin *skin) : skin_(skin) {}

    bool Run() {
        const xml::Element &root = skin_->document;
        if (root.name != L"component") return Fail(root, L"the root element must be <component>");
        for (const auto &[name, value] : root.attributes) {
            if (name == L"format") {
                if (value != L"1") {
                    // As theme.xml says it: a later format is one this version cannot read yet.
                    double n = 0;
                    const bool newer = ParseNumber(value, &n) && n > 1 && n == std::floor(n);
                    return Fail(root, newer ? L"format " + value + L" needs a newer AnimeLogon" : L"unsupported format " + value);
                }
            } else if (name == L"name" || name == L"author") {
                if (!IsLabel(value) && !(name == L"author" && value.empty()))
                    return Fail(root, L"a bad " + name);
                (name == L"name" ? skin_->name : skin_->author) = value;
            } else {
                return Fail(root, L"unknown attribute " + name);
            }
        }
        if (!root.Find(L"format") || skin_->name.empty()) return Fail(root, L"<" + root.name + L"> needs format and name");
        size_t panels = 0;
        bool settingsSeen = false;
        for (const xml::Element &e : root.children) {
            if (e.name == L"settings") {
                if (settingsSeen || panels) return Fail(e, L"<settings> must come once, before the panels");
                settingsSeen = true;
                if (!Settings(e)) return false;
            } else if (e.name == L"panel") {
                if (++panels > kMaxPanels) return Fail(e, L"too many panels");
                if (!Panel(e)) return false;
            } else {
                return Fail(e, L"unknown element <" + e.name + L">");
            }
        }
        if (!panels) return Fail(root, L"a skin needs a <panel>");
        return true;
    }

    const std::wstring &error() const { return error_; }

private:
    bool Fail(const xml::Element &e, const std::wstring &what) {
        if (error_.empty()) error_ = Format(L"line %d: %s", e.line, what.c_str());
        return false;
    }

    bool Settings(const xml::Element &list) {
        if (!list.attributes.empty()) return Fail(list, L"<settings> takes no attributes");
        for (const xml::Element &e : list.children) {
            if (skin_->settings.size() >= kMaxSettings) return Fail(e, L"too many settings");
            Setting s;
            if (e.name == L"choice") s.kind = SettingKind::Choice;
            else if (e.name == L"toggle") s.kind = SettingKind::Toggle;
            else if (e.name == L"number") s.kind = SettingKind::Number;
            else if (e.name == L"color") s.kind = SettingKind::Color;
            else if (e.name == L"font") s.kind = SettingKind::Font;
            else if (e.name == L"date") s.kind = SettingKind::Date;
            else if (e.name == L"colors") s.kind = SettingKind::Colors;
            else return Fail(e, L"unknown setting <" + e.name + L">");
            const std::wstring *on = nullptr, *off = nullptr, *min = nullptr, *max = nullptr, *step = nullptr;
            bool hasDefault = false;
            for (const auto &[name, value] : e.attributes) {
                if (name == L"id") s.id = value;
                else if (name == L"label") s.label = value;
                else if (name == L"detail") s.detail = value;
                else if (name == L"default") s.fallback = value, hasDefault = true;
                else if (name == L"on" && s.kind == SettingKind::Toggle) on = &value;
                else if (name == L"off" && s.kind == SettingKind::Toggle) off = &value;
                else if (name == L"min" && s.kind == SettingKind::Number) min = &value;
                else if (name == L"max" && s.kind == SettingKind::Number) max = &value;
                else if (name == L"step" && s.kind == SettingKind::Number) step = &value;
                else return Fail(e, L"unknown attribute " + name);
            }
            if (!IsSettingId(s.id)) return Fail(e, L"a bad setting id");
            // settings.ini keeps a theme's edits to one of its components under
            // theme.<theme>.<instance>.<key>, where "ref" and "visible" are the instance's own.
            if (s.id == L"ref" || s.id == L"visible") return Fail(e, L"setting id " + s.id + L" is reserved");
            if (skin_->Find(s.id)) return Fail(e, L"setting " + s.id + L" is repeated");
            if (!IsLabel(s.label)) return Fail(e, L"setting " + s.id + L" needs a label");
            if (!s.detail.empty() && !IsLabel(s.detail, kMaxDetail)) return Fail(e, L"setting " + s.id + L" has a bad detail");
            if (s.kind == SettingKind::Toggle) {
                if (!on || !off) return Fail(e, L"a toggle needs on and off");
                s.options = {{*on, L"on"}, {*off, L"off"}};
            } else if (s.kind == SettingKind::Number) {
                if (!min || !max || !ParseNumber(*min, &s.min) || !ParseNumber(*max, &s.max) || s.min >= s.max ||
                    (step && (!ParseNumber(*step, &s.step) || s.step <= 0)))
                    return Fail(e, L"a number needs min < max and a positive step");
            } else if (s.kind == SettingKind::Choice) {
                for (const xml::Element &o : e.children) {
                    const std::wstring *value = o.Find(L"value"), *label = o.Find(L"label");
                    if (o.name != L"option" || !value || !label || o.attributes.size() != 2 || !o.children.empty() ||
                        !IsLabel(*label))
                        return Fail(o, L"an option needs a value and a label");
                    if (s.options.size() >= kMaxOptions) return Fail(o, L"too many options");
                    s.options.push_back({*value, *label});
                }
                if (s.options.empty()) return Fail(e, L"a choice needs options");
            }
            if (s.kind != SettingKind::Choice && !e.children.empty()) return Fail(e, L"unexpected children");
            if (!hasDefault || !IsValue(s, s.fallback)) return Fail(e, L"setting " + s.id + L" has a bad default");
            skin_->settings.push_back(std::move(s));
        }
        return true;
    }

    template <size_t N>
    bool Attributes(const xml::Element &e, const AttributeSpec (&specs)[N]) {
        for (const auto &[name, value] : e.attributes) {
            const AttributeSpec *spec = nullptr;
            for (const AttributeSpec &s : specs)
                if (name == s.name) spec = &s;
            if (!spec) return Fail(e, L"unknown attribute " + name + L" on <" + e.name + L">");
            if (!value.empty() && value[0] == L'$' && spec->type != Type::Label) {
                const Setting *setting = skin_->Find(value.substr(1));
                if (!setting) return Fail(e, L"no setting " + value);
                if (!Suits(*setting, *spec)) return Fail(e, L"setting " + value + L" does not suit " + name);
            } else if (!Check(*spec, value)) {
                return Fail(e, L"a bad value for " + name);
            }
        }
        return true;
    }

    bool Panel(const xml::Element &panel) {
        if (!Attributes(panel, kPanel)) return false;
        size_t lines = 0, shadows = 0, backdrops = 0;
        for (const xml::Element &e : panel.children) {
            if (e.name == L"line") {
                if (++lines > kMaxLines) return Fail(e, L"too many lines");
                if (!Attributes(e, kLine)) return false;
                if (e.children.empty() || e.children.size() > kMaxTexts)
                    return Fail(e, L"a line needs 1 to 8 texts and bars");
                for (const xml::Element &t : e.children) {
                    const bool spectrum = t.name == L"spectrum";
                    if (t.name != L"text" && t.name != L"bar" && !spectrum)
                        return Fail(t, L"a line holds only <text>, <bar> and <spectrum>");
                    if (!t.children.empty()) return Fail(t, L"<" + t.name + L"> holds nothing");
                    // A spectrum shows the sound playing; it names no data.
                    if (!spectrum && !t.Find(L"value")) return Fail(t, L"<" + t.name + L"> needs a value");
                    if (spectrum ? !Attributes(t, kSpectrum) : t.name == L"text" ? !Attributes(t, kText) : !Attributes(t, kBar))
                        return false;
                }
            } else if (e.name == L"shadow" || e.name == L"backdrop") {
                if (!e.children.empty()) return Fail(e, L"<" + e.name + L"> holds nothing");
                if (e.name == L"shadow" ? ++shadows > kMaxShadows : ++backdrops > 1)
                    return Fail(e, L"too many <" + e.name + L">");
                if (e.name == L"shadow" ? !Attributes(e, kShadow) : !Attributes(e, kBackdrop)) return false;
            } else {
                return Fail(e, L"unknown element <" + e.name + L">");
            }
        }
        if (!lines) return Fail(panel, L"a panel needs a <line>");
        return true;
    }

    Skin *skin_;
    std::wstring error_;
};

// Reads attributes once their settings are applied.
class Applied {
public:
    Applied(const Skin &skin, const Values &values, const xml::Element &e, std::wstring key)
        : skin_(skin), values_(values), e_(e), key_(std::move(key)) {}

    const std::wstring *Raw(const wchar_t *name) {
        const auto adjusted = values_.find(key_ + L"." + name);
        if (adjusted != values_.end()) {
            const AttributeSpec *spec = SpecFor(e_.name, name);
            if (spec && spec->adjustable && Check(*spec, adjusted->second)) return &adjusted->second;
        }
        const std::wstring *v = e_.Find(name);
        if (!v || v->empty() || (*v)[0] != L'$') return v;
        const Setting *s = skin_.Find(v->substr(1));
        if (!s) return nullptr;
        resolved_ = ValueOf(*s, values_);
        if (s->kind == SettingKind::Toggle) resolved_ = s->options[resolved_ == L"on" ? 0 : 1].value;
        return &resolved_;
    }
    std::wstring String(const wchar_t *name, const std::wstring &fallback = {}) {
        const std::wstring *v = Raw(name);
        return v ? *v : fallback;
    }
    float Number(const wchar_t *name, float fallback) {
        double v = 0;
        const std::wstring *raw = Raw(name);
        return raw && ParseNumber(*raw, &v) ? (float)v : fallback;
    }
    uint32_t Color(const wchar_t *name, uint32_t fallback) {
        uint32_t c = 0;
        const std::wstring *raw = Raw(name);
        return raw && ParseRgba(*raw, &c) ? c : fallback;
    }

private:
    const Skin &skin_;
    const Values &values_;
    const xml::Element &e_;
    std::wstring key_;
    std::wstring resolved_;
};

// --- adjustments -------------------------------------------------------------------------

struct Offer {
    const wchar_t *element, *attribute, *label, *detail;
    Control control;
    double min, max, step;
    const wchar_t *fallback;  // when the element does not say
};

// What the settings app offers for each element, in order. Slider ranges are what is useful
// to drag through; a skin may still write any value its attribute allows.
const Offer kOffers[] = {
    {L"panel", L"anchor", L"锚点", L"组件在屏幕上的对齐位置。", Control::Choice, 0, 0, 0, L"top"},
    {L"panel", L"offset-x", L"水平偏移", L"以屏幕宽度的百分比计，正值向右。", Control::Slider, -50, 50, 0.1, L"0"},
    {L"panel", L"offset-y", L"垂直偏移", L"以屏幕高度的百分比计，正值向下。", Control::Slider, -50, 50, 0.1, L"0"},
    {L"panel", L"margin", L"边距", L"与屏幕边缘的距离，以屏幕短边的百分比计。", Control::Slider, 0, 40, 0.5, L"7"},
    {L"panel", L"size", L"大小", L"以屏幕高度的百分比计，其他文字按比例缩放。", Control::Slider, 1, 50, 0.5, L"10"},
    {L"panel", L"align", L"文字对齐", L"多行文字的对齐方式。", Control::Choice, 0, 0, 0, L"auto"},
    {L"panel", L"enter", L"效果", L"锁屏显示时组件的入场效果。", Control::Choice, 0, 0, 0, L"fade"},
    {L"panel", L"enter-delay", L"延迟", L"壁纸开始显示后，延迟多久开始入场。", Control::Slider, 0, 5, 0.05, L"0"},
    {L"panel", L"enter-duration", L"时长", L"入场动画的持续时间。", Control::Slider, 0, 3, 0.05, L"0.4"},
    {L"panel", L"opacity", L"不透明度", L"整个组件的不透明度。", Control::Slider, 0, 1, 0.01, L"1"},
    {L"text", L"show", L"显示", L"关闭后不显示该文字，也不占位。", Control::Toggle, 0, 0, 0, L"true"},
    {L"bar", L"show", L"显示", L"关闭后不显示该进度条，也不占位。", Control::Toggle, 0, 0, 0, L"true"},
    {L"spectrum", L"show", L"显示", L"关闭后不显示该频谱，也不占位。", Control::Toggle, 0, 0, 0, L"true"},
    {L"text", L"font", L"字体", L"仅列出为所有用户安装的字体。", Control::Font, 0, 0, 0, L""},
    {L"text", L"weight", L"字重", L"字体不含所选字重时，使用最接近的字重。", Control::Slider, 100, 900, 50, L"400"},
    {L"text", L"size", L"相对大小", L"相对于组件大小。", Control::Slider, 0.05, 2, 0.01, L"1"},
    {L"text", L"tracking", L"字距", L"相对于本段文字的字号。", Control::Slider, -0.2, 0.5, 0.005, L"0"},
    {L"text", L"space", L"前间距", L"与前一段文字的间距，相对于组件大小。", Control::Slider, 0, 2, 0.01, L"0"},
    {L"line", L"gap", L"行距", L"到上一行基线的距离，相对于组件大小。", Control::Slider, -1, 2, 0.01, L"0.2"},
    {L"text", L"color", L"颜色", L"", Control::Color, 0, 0, 0, L"#FFFFFF"},
    {L"text", L"opacity", L"不透明度", L"", Control::Slider, 0, 1, 0.01, L"1"},
    {L"text", L"rise", L"基线偏移", L"相对于本行基线上移的距离，负值下移；相对于组件大小。", Control::Slider, -0.5, 0.5, 0.005, L"0"},
    {L"text", L"max", L"最大宽度", L"超出时以省略号截断；为 0 时不限制。相对于组件大小。", Control::Slider, 0, 30, 0.1, L"0"},
    {L"text", L"figures", L"数字宽度", L"等宽数字在数值变化时宽度保持不变。", Control::Choice, 0, 0, 0, L"proportional"},
    {L"text", L"style", L"字形", L"", Control::Choice, 0, 0, 0, L"normal"},
    {L"text", L"case", L"大小写", L"仅作用于拉丁字母。", Control::Choice, 0, 0, 0, L"none"},
    // Offered only where the component lets a text hang (Parts).
    {L"text", L"hang", L"行内对齐", L"悬挂时，该文字不参与各行之间的对齐，对齐以其余文字为准。", Control::Choice, 0, 0, 0, L"false"},
    {L"shadow", L"opacity", L"不透明度", L"为 0 时不显示阴影。", Control::Slider, 0, 1, 0.01, L"0.3"},
    {L"shadow", L"blur", L"模糊", L"相对于组件大小。", Control::Slider, 0, 0.5, 0.005, L"0.1"},
    {L"shadow", L"x", L"水平偏移", L"相对于组件大小。", Control::Slider, -0.3, 0.3, 0.005, L"0"},
    {L"shadow", L"y", L"垂直偏移", L"相对于组件大小。", Control::Slider, -0.3, 0.3, 0.005, L"0"},
    {L"shadow", L"color", L"颜色", L"", Control::Color, 0, 0, 0, L"#000000"},
    {L"backdrop", L"opacity", L"不透明度", L"在文字下方加深背景以提高可读性；为 0 时不显示。", Control::Slider, 0, 1, 0.01, L"0"},
    {L"backdrop", L"shape", L"形状", L"柔光向四周渐隐；圆角矩形是边缘清晰的底板。", Control::Choice, 0, 0, 0, L"glow"},
    {L"backdrop", L"color", L"颜色", L"", Control::Color, 0, 0, 0, L"#000000"},
    // Offered only for a plate (the page hides them for a glow).
    {L"backdrop", L"radius", L"圆角", L"相对于组件大小。", Control::Slider, 0, 2, 0.01, L"0.35"},
    {L"backdrop", L"padding-x", L"水平内边距", L"文字到底板左右边缘的距离，相对于组件大小。", Control::Slider, 0, 3, 0.01, L"0.6"},
    {L"backdrop", L"padding-y", L"垂直内边距", L"文字到底板上下边缘的距离，相对于组件大小。", Control::Slider, 0, 3, 0.01, L"0.4"},
    {L"bar", L"length", L"长度", L"相对于组件大小。", Control::Slider, 0.5, 20, 0.1, L"6"},
    {L"bar", L"thickness", L"粗细", L"相对于组件大小。", Control::Slider, 0.02, 0.5, 0.005, L"0.12"},
    {L"bar", L"radius", L"圆角", L"0 为直角，0.5 为半圆形端点。", Control::Slider, 0, 0.5, 0.01, L"0.5"},
    {L"bar", L"space", L"前间距", L"与前一段内容的间距，相对于组件大小。", Control::Slider, 0, 2, 0.01, L"0"},
    {L"bar", L"color", L"颜色", L"已完成部分。", Control::Color, 0, 0, 0, L"#FFFFFF"},
    {L"bar", L"opacity", L"不透明度", L"", Control::Slider, 0, 1, 0.01, L"1"},
    {L"bar", L"track", L"轨道颜色", L"未完成部分。", Control::Color, 0, 0, 0, L"#FFFFFF"},
    {L"bar", L"track-opacity", L"轨道不透明度", L"为 0 时不显示轨道。", Control::Slider, 0, 1, 0.01, L"0.25"},
    {L"spectrum", L"mode", L"样式", L"柱形分别显示各频段；曲线连接各频段的顶端，填充曲线同时填充其下方的区域。", Control::Choice, 0, 0, 0, L"bars"},
    {L"spectrum", L"direction", L"方向", L"频段自基线伸展的方向；双向时自中线向两侧伸展。", Control::Choice, 0, 0, 0, L"up"},
    {L"spectrum", L"bass", L"低频位置", L"低频位于中间时，频谱左右对称。", Control::Choice, 0, 0, 0, L"left"},
    {L"spectrum", L"length", L"宽度", L"相对于组件大小；超出屏幕宽度时，与屏幕同宽。", Control::Slider, 1, 80, 0.1, L"12"},
    {L"spectrum", L"height", L"高度", L"频段可达到的最大高度，相对于组件大小。", Control::Slider, 0.1, 4, 0.01, L"1"},
    {L"spectrum", L"bands", L"频段数量", L"", Control::Slider, 4, 128, 1, L"64"},
    {L"spectrum", L"gap", L"间隔", L"相邻柱形之间的间隔，以每个频段所占宽度的比例计。", Control::Slider, 0, 0.9, 0.01, L"0.35"},
    {L"spectrum", L"radius", L"圆角", L"0 为直角，0.5 为半圆形端点。", Control::Slider, 0, 0.5, 0.01, L"0.5"},
    {L"spectrum", L"stroke", L"线宽", L"曲线的粗细，相对于组件大小。", Control::Slider, 0.01, 0.3, 0.005, L"0.06"},
    {L"spectrum", L"floor", L"最小高度", L"无声音时各频段的高度，以频谱高度的比例计。", Control::Slider, 0, 0.5, 0.005, L"0.05"},
    {L"spectrum", L"colors", L"颜色", L"渐变的各个颜色及其位置；只有一个颜色时为纯色。", Control::Colors, 0, 0, 0, L"#FFFFFF 0%"},
    {L"spectrum", L"gradient", L"渐变方向", L"水平自左向右；垂直自基线向顶端；按高度时每个柱形取其高度对应的颜色。", Control::Choice, 0, 0, 0, L"horizontal"},
    {L"spectrum", L"flow", L"颜色流动", L"颜色沿渐变方向往返一次所需的秒数；为 0 时不流动。", Control::Slider, 0, 30, 0.5, L"0"},
    {L"spectrum", L"opacity", L"不透明度", L"", Control::Slider, 0, 1, 0.01, L"1"},
    {L"spectrum", L"idle-opacity", L"无声音时的不透明度", L"相对于不透明度；为 0 时，无声音时不显示频谱。", Control::Slider, 0, 1, 0.01, L"1"},
    {L"spectrum", L"peak", L"峰值标记", L"柱形上方短暂停留后回落的标记的不透明度；为 0 时不显示。", Control::Slider, 0, 1, 0.01, L"0"},
    {L"spectrum", L"sensitivity", L"灵敏度", L"数值越大，较轻的声音也会使频段升得越高。", Control::Slider, 0.1, 5, 0.05, L"1"},
    {L"spectrum", L"smoothing", L"平滑度", L"数值越大，频段的升降越平缓。", Control::Slider, 0, 0.95, 0.01, L"0.5"},
    {L"spectrum", L"low", L"最低频率", L"以赫兹计。", Control::Slider, 20, 1000, 5, L"40"},
    {L"spectrum", L"high", L"最高频率", L"以赫兹计。", Control::Slider, 1000, 20000, 100, L"16000"},
    {L"spectrum", L"space", L"前间距", L"与前一段内容的间距，相对于组件大小。", Control::Slider, 0, 2, 0.01, L"0"},
};

std::vector<Option> OptionsOf(const std::wstring &attribute) {
    if (attribute == L"anchor")
        return {{L"top-left", L"左上"},    {L"top", L"上方居中"},       {L"top-right", L"右上"},
                {L"left", L"左侧居中"},    {L"center", L"居中"},        {L"right", L"右侧居中"},
                {L"bottom-left", L"左下"}, {L"bottom", L"下方居中"},    {L"bottom-right", L"右下"}};
    if (attribute == L"align")
        return {{L"auto", L"自动"}, {L"left", L"左对齐"}, {L"center", L"居中"}, {L"right", L"右对齐"}};
    if (attribute == L"style") return {{L"normal", L"常规"}, {L"italic", L"斜体"}};
    if (attribute == L"case") return {{L"none", L"不转换"}, {L"upper", L"全部大写"}, {L"lower", L"全部小写"}};
    if (attribute == L"hang") return {{L"true", L"悬挂"}, {L"false", L"参与对齐"}};
    if (attribute == L"enter") return {{L"fade", L"淡入"}, {L"rise", L"上移淡入"}, {L"zoom", L"缩放淡入"}, {L"none", L"无"}};
    if (attribute == L"figures") return {{L"proportional", L"比例"}, {L"tabular", L"等宽"}};
    if (attribute == L"shape") return {{L"glow", L"柔光"}, {L"plate", L"圆角矩形"}};
    if (attribute == L"mode") return {{L"bars", L"柱形"}, {L"line", L"曲线"}, {L"area", L"填充曲线"}};
    if (attribute == L"direction") return {{L"up", L"向上"}, {L"down", L"向下"}, {L"both", L"双向"}};
    if (attribute == L"bass") return {{L"left", L"左侧"}, {L"middle", L"中间"}, {L"right", L"右侧"}};
    if (attribute == L"gradient") return {{L"horizontal", L"水平"}, {L"vertical", L"垂直"}, {L"level", L"按高度"}};
    return {};
}

const Offer *OfferFor(const std::wstring &element, const std::wstring &attribute) {
    for (const Offer &o : kOffers)
        if (element == o.element && attribute == o.attribute) return &o;
    return nullptr;
}

// p1, p1.l2, p1.l2.t1, p1.s1, p1.b: the element's name, and the element itself.
const xml::Element *ElementAt(const Skin &skin, const std::wstring &key) {
    const xml::Element *at = &skin.document;
    size_t i = 0;
    while (i < key.size()) {
        size_t end = key.find(L'.', i);
        if (end == std::wstring::npos) end = key.size();
        const std::wstring step = key.substr(i, end - i);
        i = end + 1;
        if (step.empty()) return nullptr;
        const wchar_t kind = step[0];
        const wchar_t *name = kind == L'p' ? L"panel" : kind == L'l' ? L"line" : kind == L't' ? L"text"
                            : kind == L'r' ? L"bar" : kind == L'a' ? L"spectrum" : kind == L's' ? L"shadow"
                            : kind == L'b' ? L"backdrop" : nullptr;
        if (!name) return nullptr;
        size_t wanted = 1;
        if (kind == L'b') {
            if (step.size() != 1) return nullptr;
        } else {
            if (step.size() < 2 || step.size() > 3) return nullptr;
            wanted = 0;
            for (size_t k = 1; k < step.size(); ++k) {
                if (step[k] < L'0' || step[k] > L'9') return nullptr;
                wanted = wanted * 10 + (size_t)(step[k] - L'0');
            }
            if (!wanted) return nullptr;
        }
        const xml::Element *found = nullptr;
        size_t seen = 0;
        for (const xml::Element &c : at->children)
            if (c.name == name && ++seen == wanted) {
                found = &c;
                break;
            }
        if (!found) return nullptr;
        at = found;
    }
    return at == &skin.document ? nullptr : at;
}

// The element names an adjustment key can have, and which element each is: checked by shape
// alone, so settings.ini can be read before the skin is.
bool KeyShape(const std::wstring &key, std::wstring *element, std::wstring *attribute) {
    const size_t dot = key.rfind(L'.');
    if (dot == std::wstring::npos || key.size() > 64) return false;
    *attribute = key.substr(dot + 1);
    const std::wstring path = key.substr(0, dot);
    std::vector<std::wstring> steps;
    for (size_t i = 0; i <= path.size();) {
        size_t end = path.find(L'.', i);
        if (end == std::wstring::npos) end = path.size();
        steps.push_back(path.substr(i, end - i));
        i = end + 1;
    }
    auto numbered = [](const std::wstring &s, wchar_t kind) {
        if (s.size() < 2 || s.size() > 3 || s[0] != kind || s[1] == L'0') return false;
        for (size_t k = 1; k < s.size(); ++k)
            if (s[k] < L'0' || s[k] > L'9') return false;
        return true;
    };
    if (steps.empty() || !numbered(steps[0], L'p')) return false;
    if (steps.size() == 1) *element = L"panel";
    else if (steps.size() == 2 && numbered(steps[1], L'l')) *element = L"line";
    else if (steps.size() == 2 && numbered(steps[1], L's')) *element = L"shadow";
    else if (steps.size() == 2 && steps[1] == L"b") *element = L"backdrop";
    else if (steps.size() == 3 && numbered(steps[1], L'l') && numbered(steps[2], L't')) *element = L"text";
    else if (steps.size() == 3 && numbered(steps[1], L'l') && numbered(steps[2], L'r')) *element = L"bar";
    else if (steps.size() == 3 && numbered(steps[1], L'l') && numbered(steps[2], L'a')) *element = L"spectrum";
    else return false;
    const AttributeSpec *spec = SpecFor(*element, *attribute);
    return spec && spec->adjustable;
}

// What a text or bar shows, when it names exactly one piece of data: "{battery.percent}%" is 电量.
const wchar_t *DataLabel(const std::wstring &value) {
    const size_t open = value.find(L'{');
    if (open == std::wstring::npos || value.find(L'{', open + 1) != std::wstring::npos) return nullptr;
    const size_t close = value.find(L'}', open);
    if (close == std::wstring::npos) return nullptr;
    const data::Variable *v = data::Find(value.substr(open + 1, close - open - 1));
    return v && *v->label ? v->label : nullptr;
}

std::optional<data::Condition> ConditionOf(const xml::Element &e) {
    data::Condition c;
    const std::wstring *when = e.Find(L"when");
    if (!when || !data::ParseCondition(*when, &c)) return std::nullopt;
    return c;
}

// A <spectrum>'s attributes, its settings and adjustments applied.
void ReadSpectrum(Applied &a, Text *text) {
    Spectrum &s = text->audio;
    text->length = a.Number(L"length", 12.0f);
    text->radius = a.Number(L"radius", 0.5f);
    text->opacity = a.Number(L"opacity", 1.0f);
    text->space = a.Number(L"space", 0.0f);
    s.bands = (int)std::lround(a.Number(L"bands", (float)s.bands));
    s.low = a.Number(L"low", s.low);
    s.high = a.Number(L"high", s.high);
    // The bands need some range to spread over: a high frequency at or below the low one goes an
    // octave above it.
    if (s.high < s.low * 1.5f) s.high = s.low * 2.0f;
    s.sensitivity = a.Number(L"sensitivity", s.sensitivity);
    s.smoothing = a.Number(L"smoothing", s.smoothing);
    const std::wstring mode = a.String(L"mode", L"bars"), direction = a.String(L"direction", L"up");
    const std::wstring bass = a.String(L"bass", L"left"), gradient = a.String(L"gradient", L"horizontal");
    s.mode = mode == L"line" ? Mode::Line : mode == L"area" ? Mode::Area : Mode::Bars;
    s.direction = direction == L"down" ? Direction::Down : direction == L"both" ? Direction::Both : Direction::Up;
    s.bass = bass == L"right" ? Bass::Right : bass == L"middle" ? Bass::Middle : Bass::Left;
    s.gradient = gradient == L"vertical" ? Gradient::Vertical : gradient == L"level" ? Gradient::Level : Gradient::Horizontal;
    if (!ParseStops(a.String(L"colors", L"#FFFFFF 0%"), &s.stops)) s.stops = {{0.0f, 0xFFFFFFFF}};
    s.flow = a.Number(L"flow", s.flow);
    s.height = a.Number(L"height", s.height);
    s.gap = a.Number(L"gap", s.gap);
    s.floor = a.Number(L"floor", s.floor);
    s.stroke = a.Number(L"stroke", s.stroke);
    s.idleOpacity = a.Number(L"idle-opacity", s.idleOpacity);
    s.peak = a.Number(L"peak", s.peak);
}

// A panel's own attributes, its settings and adjustments applied: everything but its lines,
// shadows, backdrop and condition.
void ReadPanelOwn(Applied &a, Panel *panel) {
    const int anchor = IndexOf(kAnchors, a.String(L"anchor", L"top"));
    panel->anchor = anchor < 0 ? 1 : anchor;
    panel->size = a.Number(L"size", panel->size);
    panel->margin = a.Number(L"margin", panel->margin);
    panel->offsetX = a.Number(L"offset-x", 0.0f);
    panel->offsetY = a.Number(L"offset-y", 0.0f);
    const std::wstring align = a.String(L"align", L"auto");
    panel->align = align == L"left" ? Align::Left : align == L"center" ? Align::Center : align == L"right" ? Align::Right
                                                                                                        : Align::Auto;
    data::ParseDate(a.String(L"until"), &panel->until);
    const std::wstring enter = a.String(L"enter", L"fade");
    panel->enter = enter == L"rise" ? Enter::Rise : enter == L"zoom" ? Enter::Zoom : enter == L"none" ? Enter::None : Enter::Fade;
    panel->enterDelay = a.Number(L"enter-delay", panel->enterDelay);
    panel->enterDuration = a.Number(L"enter-duration", panel->enterDuration);
    panel->opacity = a.Number(L"opacity", panel->opacity);
}

void ReadLineOwn(Applied &a, Line *line) {
    line->gap = a.Number(L"gap", line->gap);
    line->shown = a.String(L"show", L"true") != L"false";
}

// A text, bar or spectrum's attributes but its name, condition and value: format 1 names data
// in a value, format 2 evaluates it.
void ReadTextOwn(Applied &a, const std::wstring &element, Text *text) {
    text->bar = element == L"bar";
    text->spectrum = element == L"spectrum";
    text->image = element == L"image";
    text->shape = element == L"shape";
    text->shown = a.String(L"show", L"true") != L"false";
    if (text->image) {
        text->value = a.String(L"src");
        text->size = a.Number(L"size", 1.0f);
        text->length = a.Number(L"width", 0.0f);
        text->opacity = a.Number(L"opacity", 1.0f);
        text->radius = a.Number(L"radius", 0.0f);
        text->space = a.Number(L"space", 0.0f);
        return;
    }
    if (text->shape) {
        text->figure = a.String(L"kind", L"rect");
        text->length = a.Number(L"width", 1.0f);
        text->size = a.Number(L"height", text->figure == L"line" ? 0.06f : 1.0f);
        text->color = a.Color(L"color", text->color);
        text->opacity = a.Number(L"opacity", 1.0f);
        text->stroke = a.Color(L"stroke", text->stroke);
        text->strokeWidth = a.Number(L"stroke-width", 0.0f);
        text->strokeOpacity = a.Number(L"stroke-opacity", 1.0f);
        text->radius = a.Number(L"radius", 0.0f);
        text->start = a.Number(L"start", 0.0f);
        text->sweep = a.Number(L"sweep", 360.0f);
        text->thickness = a.Number(L"thickness", 0.15f);
        text->space = a.Number(L"space", 0.0f);
        return;
    }
    if (text->spectrum) {
        ReadSpectrum(a, text);
        return;
    }
    if (text->bar) {
        text->length = a.Number(L"length", text->length);
        text->thickness = a.Number(L"thickness", text->thickness);
        text->radius = a.Number(L"radius", text->radius);
        text->color = a.Color(L"color", text->color);
        text->opacity = a.Number(L"opacity", 1.0f);
        text->track = a.Color(L"track", text->track);
        text->trackOpacity = a.Number(L"track-opacity", text->trackOpacity);
        text->space = a.Number(L"space", 0.0f);
        return;
    }
    text->font = a.String(L"font");
    text->size = a.Number(L"size", 1.0f);
    const int weight = WeightOf(a.String(L"weight", L"regular"));
    text->weight = weight ? weight : 400;
    text->italic = a.String(L"style") == L"italic";
    text->color = a.Color(L"color", text->color);
    text->opacity = a.Number(L"opacity", 1.0f);
    text->tracking = a.Number(L"tracking", 0.0f);
    text->space = a.Number(L"space", 0.0f);
    const std::wstring textCase = a.String(L"case");
    text->textCase = textCase == L"upper" ? Case::Upper : textCase == L"lower" ? Case::Lower : Case::None;
    text->hang = a.String(L"hang") == L"true";
    text->rise = a.Number(L"rise", 0.0f);
    text->max = a.Number(L"max", 0.0f);
    text->tabular = a.String(L"figures") == L"tabular";
    text->strike = a.String(L"strike") == L"true";
}

void ReadShadowOwn(Applied &a, Shadow *s) {
    s->blur = a.Number(L"blur", s->blur);
    s->opacity = a.Number(L"opacity", s->opacity);
    s->x = a.Number(L"x", 0.0f);
    s->y = a.Number(L"y", 0.0f);
    s->color = a.Color(L"color", s->color);
}

void ReadBackdropOwn(Applied &a, Panel *panel) {
    panel->backdrop = a.Number(L"opacity", 0.0f);
    panel->backdropColor = a.Color(L"color", panel->backdropColor);
    panel->backdropShape = a.String(L"shape") == L"plate" ? Shape::Plate : Shape::Glow;
    panel->backdropRadius = a.Number(L"radius", panel->backdropRadius);
    panel->backdropPaddingX = a.Number(L"padding-x", panel->backdropPaddingX);
    panel->backdropPaddingY = a.Number(L"padding-y", panel->backdropPaddingY);
}

// --- format 2 -------------------------------------------------------------------------------

// What format 1 writes that format 2 writes otherwise (skin.h).
bool LeftToFormat1(const std::wstring &element, const std::wstring &attribute) {
    return attribute == L"label" || attribute == L"when" || attribute == L"show" || attribute == L"until" ||
           (attribute == L"value" && element == L"text");
}

const AttributeSpec kStrike{L"strike", Type::Bool, 0, 0, false};
// Format 2's own elements.
const AttributeSpec kImage[] = {{L"src", Type::Asset},           {L"size", Type::Number, 0.05, 8},
                                {L"width", Type::Number, 0, 40},  {L"opacity", Type::Number, 0, 1},
                                {L"radius", Type::Number, 0, 4},  {L"space", Type::Number, 0, 4}};
const AttributeSpec kShapeElement[] = {
    {L"kind", Type::Figure},                  {L"width", Type::Number, 0.02, 40},
    {L"height", Type::Number, 0.02, 8},       {L"color", Type::Color},
    {L"opacity", Type::Number, 0, 1},         {L"stroke", Type::Color},
    {L"stroke-width", Type::Number, 0, 1},    {L"stroke-opacity", Type::Number, 0, 1},
    {L"radius", Type::Number, 0, 4},          {L"start", Type::Number, -360, 360},
    {L"sweep", Type::Number, -360, 360},      {L"thickness", Type::Number, 0.01, 4},
    {L"space", Type::Number, 0, 4}};

template <size_t N>
const AttributeSpec *Among(const AttributeSpec (&specs)[N], const std::wstring &attribute) {
    for (const AttributeSpec &s : specs)
        if (attribute == s.name) return &s;
    return nullptr;
}

const AttributeSpec *Format2Spec(const std::wstring &element, const std::wstring &attribute) {
    if (element == L"image") return Among(kImage, attribute);
    if (element == L"shape") return Among(kShapeElement, attribute);
    if (element == L"text" && attribute == L"strike") return &kStrike;
    if (LeftToFormat1(element, attribute)) return nullptr;
    return SpecFor(element, attribute);
}

const Skin &NoSkin() {
    static const Skin none;
    return none;
}

const Values &NoValues() {
    static const Values none;
    return none;
}

}  // namespace

bool TakesAttribute(const std::wstring &element, const std::wstring &attribute) {
    return Format2Spec(element, attribute) != nullptr;
}

bool IsAttributeValue(const std::wstring &element, const std::wstring &attribute, const std::wstring &value) {
    if (element == L"bar" && attribute == L"value") {
        double v = 0;
        return ParseNumber(value, &v) && v >= 0.0 && v <= 1.0;
    }
    const AttributeSpec *spec = Format2Spec(element, attribute);
    // Format 2 reads a setting in an expression, never by "$id".
    return spec && !(spec->type != Type::Label && !value.empty() && value[0] == L'$') && Check(*spec, value);
}

namespace {

// An element of `name` holding those of the evaluated attributes its format 2 element takes
// with values they can be, for Applied to read.
xml::Element Format2Element(const std::wstring &name, const Evaluated &attributes) {
    xml::Element e;
    e.name = name;
    for (const auto &[attribute, value] : attributes)
        if (IsAttributeValue(name, attribute, value)) e.attributes.emplace_back(attribute, value);
    return e;
}

}  // namespace

void ReadPanel(const Evaluated &attributes, Panel *panel) {
    const xml::Element e = Format2Element(L"panel", attributes);
    Applied a(NoSkin(), NoValues(), e, L"");
    ReadPanelOwn(a, panel);
}

void ReadLine(const Evaluated &attributes, Line *line) {
    const xml::Element e = Format2Element(L"line", attributes);
    Applied a(NoSkin(), NoValues(), e, L"");
    ReadLineOwn(a, line);
}

void ReadText(const std::wstring &element, const Evaluated &attributes, Text *text) {
    const xml::Element e = Format2Element(element, attributes);
    Applied a(NoSkin(), NoValues(), e, L"");
    ReadTextOwn(a, element, text);
}

void ReadShadow(const Evaluated &attributes, Shadow *shadow) {
    const xml::Element e = Format2Element(L"shadow", attributes);
    Applied a(NoSkin(), NoValues(), e, L"");
    ReadShadowOwn(a, shadow);
}

void ReadBackdrop(const Evaluated &attributes, Panel *panel) {
    const xml::Element e = Format2Element(L"backdrop", attributes);
    Applied a(NoSkin(), NoValues(), e, L"");
    ReadBackdropOwn(a, panel);
}


bool ParseStops(const std::wstring &text, std::vector<Stop> *out) {
    if (text.empty() || text.size() > 200) return false;
    std::vector<Stop> stops;
    for (size_t i = 0; i <= text.size();) {
        size_t end = text.find(L',', i);
        if (end == std::wstring::npos) end = text.size();
        // "#RRGGBB[AA] P%", spaces around it allowed
        std::wstring item = text.substr(i, end - i);
        i = end + 1;
        const size_t first = item.find_first_not_of(L' '), last = item.find_last_not_of(L' ');
        if (first == std::wstring::npos) return false;
        item = item.substr(first, last - first + 1);
        const size_t space = item.find(L' ');
        if (space == std::wstring::npos || item.back() != L'%') return false;
        Stop s;
        double at = 0;
        const std::wstring place = item.substr(item.find_first_not_of(L' ', space), std::wstring::npos);
        if (!ParseRgba(item.substr(0, space), &s.color) || !ParseNumber(place.substr(0, place.size() - 1), &at) || at < 0 ||
            at > 100 || (!stops.empty() && at / 100.0 < stops.back().at))
            return false;
        s.at = (float)(at / 100.0);
        stops.push_back(s);
        if (stops.size() > 8) return false;
        if (end == text.size()) break;
    }
    if (stops.empty()) return false;
    *out = std::move(stops);
    return true;
}

const Setting *Skin::Find(const std::wstring &id) const {
    for (const Setting &s : settings)
        if (s.id == id) return &s;
    return nullptr;
}

bool IsSettingId(const std::wstring &id) {
    if (id.empty() || id.size() > kMaxSettingId) return false;
    for (wchar_t c : id)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-')) return false;
    return true;
}

bool IsDataName(const std::wstring &name) {
    const data::Variable *v = data::Find(name);
    return v && v->kind == data::Kind::Text;
}

std::vector<data::Source> SourcesOf(const Skin &skin) {
    std::set<data::Source> found;
    if (skin.format2) {
        const alc::Reads reads = alc::Instance(skin.format2, {}).reads();
        if (reads.battery) found.insert(data::Source::Battery);
        if (reads.media) found.insert(data::Source::Media);
        if (reads.audio) found.insert(data::Source::Audio);
        return {found.begin(), found.end()};
    }
    auto names = [&](const std::wstring &value) {
        for (size_t i = value.find(L'{'); i != std::wstring::npos; i = value.find(L'{', i + 1)) {
            const size_t end = value.find(L'}', i);
            if (end == std::wstring::npos) break;
            if (const data::Variable *v = data::Find(value.substr(i + 1, end - i - 1))) found.insert(v->source);
        }
    };
    std::vector<const xml::Element *> pending{&skin.document};
    while (!pending.empty()) {
        const xml::Element *e = pending.back();
        pending.pop_back();
        if (const std::wstring *v = e->Find(L"value"); v && (e->name == L"text" || e->name == L"bar")) names(*v);
        if (const auto c = ConditionOf(*e)) found.insert(data::Find(c->name)->source);
        if (e->name == L"panel" && e->Find(L"until")) found.insert(data::Source::Until);
        if (e->name == L"spectrum") found.insert(data::Source::Audio);
        for (const xml::Element &c : e->children) pending.push_back(&c);
    }
    found.erase(data::Source::Clock);
    return {found.begin(), found.end()};
}

bool IsValue(const Setting &setting, const std::wstring &value) {
    double v = 0;
    uint32_t c = 0;
    switch (setting.kind) {
    case SettingKind::Choice:
        for (const Option &o : setting.options)
            if (o.value == value) return true;
        return false;
    case SettingKind::Toggle: return value == L"on" || value == L"off";
    case SettingKind::Number: return ParseNumber(value, &v) && v >= setting.min && v <= setting.max;
    case SettingKind::Color: return ParseRgba(value, &c);
    case SettingKind::Font: return value.empty() || IsFontFamilyName(value);
    case SettingKind::Date: {
        data::Date d;
        return data::ParseDate(value, &d);
    }
    case SettingKind::Colors: {
        std::vector<Stop> stops;
        return ParseStops(value, &stops);
    }
    case SettingKind::Text:
        return value.size() <= 128 && std::none_of(value.begin(), value.end(), [](wchar_t c) { return c < 0x20 || c == 0x7F; });
    }
    return false;
}

std::wstring ValueOf(const Setting &setting, const Values &values) {
    const auto it = values.find(setting.id);
    return it != values.end() && IsValue(setting, it->second) ? it->second : setting.fallback;
}

std::vector<Part> Parts(const Skin &skin) {
    std::vector<Part> parts;
    size_t panelCount = 0;
    for (const xml::Element &p : skin.document.children) panelCount += p.name == L"panel";
    auto offer = [](Part &part, const std::wstring &element, const std::wstring &key) {
        for (const Offer &o : kOffers) {
            if (element != o.element) continue;
            Adjustment a;
            a.key = key + L"." + o.attribute;
            a.label = o.label;
            a.detail = o.detail;
            a.control = o.control;
            a.min = o.min;
            a.max = o.max;
            a.step = o.step;
            a.options = OptionsOf(o.attribute);
            part.adjustments.push_back(std::move(a));
        }
    };
    size_t panels = 0;
    for (const xml::Element &p : skin.document.children) {
        if (p.name != L"panel") continue;
        const std::wstring pk = L"p" + std::to_wstring(++panels);
        const std::wstring *label = p.Find(L"label");
        Part panel{pk, label ? *label : panelCount == 1 ? L"整体" : Format(L"面板 %zu", panels), {}};
        offer(panel, L"panel", pk);
        parts.push_back(std::move(panel));
        size_t lines = 0, shadows = 0, texts = 0, bars = 0, spectra = 0;
        for (const xml::Element &e : p.children) {
            if (e.name == L"line") {
                const std::wstring lk = pk + L".l" + std::to_wstring(++lines);
                size_t t = 0, r = 0, a = 0;
                for (const xml::Element &x : e.children) {
                    const bool isBar = x.name == L"bar", isSpectrum = x.name == L"spectrum";
                    const bool first = &x == &e.children.front();
                    const std::wstring tk = lk + (isSpectrum ? L".a" + std::to_wstring(++a)
                                                  : isBar    ? L".r" + std::to_wstring(++r)
                                                             : L".t" + std::to_wstring(++t));
                    const std::wstring *own = x.Find(L"label"), *value = x.Find(L"value");
                    const wchar_t *data = value ? DataLabel(*value) : nullptr;
                    if (isSpectrum) ++spectra;
                    else if (isBar) ++bars;
                    else ++texts;
                    std::wstring called = own ? *own : data ? std::wstring(data) : L"";
                    if (called.empty())
                        called = isSpectrum ? Format(L"频谱 %zu", spectra)
                                 : isBar    ? Format(L"进度条 %zu", bars)
                                            : Format(L"文字 %zu", texts);
                    Part text{tk, called, {}};
                    offer(text, isSpectrum ? L"spectrum" : isBar ? L"bar" : L"text", tk);
                    // The line's distance from the one above goes with its first text or bar.
                    if (lines > 1 && first) offer(text, L"line", lk);
                    // Whether a text hangs beside the others (an AM/PM marker beside the numbers)
                    // is a choice only where the component offers it, by writing `hang` on it.
                    if (!x.Find(L"hang")) {
                        auto &adj = text.adjustments;
                        adj.erase(std::remove_if(adj.begin(), adj.end(),
                                                 [](const Adjustment &a) {
                                                     return a.key.size() > 5 &&
                                                            a.key.compare(a.key.size() - 5, 5, L".hang") == 0;
                                                 }),
                                  adj.end());
                    }
                    if (first) {  // and space before one only means something after another
                        auto &adj = text.adjustments;
                        adj.erase(std::remove_if(adj.begin(), adj.end(),
                                                 [](const Adjustment &a) {
                                                     return a.key.size() > 6 &&
                                                            a.key.compare(a.key.size() - 6, 6, L".space") == 0;
                                                 }),
                                  adj.end());
                    }
                    parts.push_back(std::move(text));
                }
            } else if (e.name == L"shadow") {
                const std::wstring sk = pk + L".s" + std::to_wstring(++shadows);
                const std::wstring *own = e.Find(L"label");
                Part shadow{sk, own ? *own : Format(L"阴影 %zu", shadows), {}};
                offer(shadow, L"shadow", sk);
                parts.push_back(std::move(shadow));
            } else if (e.name == L"backdrop") {
                const std::wstring *own = e.Find(L"label");
                Part backdrop{pk + L".b", own ? *own : L"背景遮罩", {}};
                offer(backdrop, L"backdrop", pk + L".b");
                parts.push_back(std::move(backdrop));
            }
        }
    }
    return parts;
}

std::wstring Effective(const Skin &skin, const Values &values, const Adjustment &adjustment) {
    const size_t dot = adjustment.key.rfind(L'.');
    const xml::Element *e = dot == std::wstring::npos ? nullptr : ElementAt(skin, adjustment.key.substr(0, dot));
    if (!e) return L"";
    const std::wstring attribute = adjustment.key.substr(dot + 1);
    const Offer *offer = OfferFor(e->name, attribute);
    Applied a(skin, values, *e, adjustment.key.substr(0, dot));
    std::wstring v = a.String(attribute.c_str(), offer ? offer->fallback : L"");
    if (attribute == L"weight") {
        const int w = WeightOf(v);
        v = std::to_wstring(w ? w : 400);
    }
    return v;
}

bool IsAdjustmentKey(const std::wstring &key) {
    std::wstring element, attribute;
    return KeyShape(key, &element, &attribute);
}

bool IsAdjustmentValue(const std::wstring &key, const std::wstring &value) {
    std::wstring element, attribute;
    if (!KeyShape(key, &element, &attribute)) return false;
    const AttributeSpec *spec = SpecFor(element, attribute);
    return spec && Check(*spec, value);
}

bool Accepts(const Skin &skin, const std::wstring &key, const std::wstring &value) {
    // A format 2 component takes values for its settings only.
    if (skin.format2) {
        const alc::Setting *setting = skin.format2->FindSetting(key);
        return setting && alc::IsValue(*setting, value);
    }
    // Setting ids never contain a dot and adjustment keys always do.
    if (const Setting *setting = skin.Find(key)) return IsValue(*setting, value);
    std::wstring element, attribute;
    if (!KeyShape(key, &element, &attribute)) return false;
    const xml::Element *e = ElementAt(skin, key.substr(0, key.rfind(L'.')));
    return e && e->name == element && IsAdjustmentValue(key, value);
}

std::vector<std::wstring> AdjustmentsOf(const Skin &skin, const std::wstring &setting) {
    std::vector<std::wstring> keys;
    for (const Part &part : Parts(skin))
        for (const Adjustment &a : part.adjustments) {
            const size_t dot = a.key.rfind(L'.');
            const xml::Element *e = ElementAt(skin, a.key.substr(0, dot));
            const std::wstring *v = e ? e->Find(a.key.substr(dot + 1).c_str()) : nullptr;
            if (v && *v == L"$" + setting) keys.push_back(a.key);
        }
    return keys;
}

Skin FromFormat2(std::shared_ptr<const alc::Component> component, const std::wstring &folder) {
    Skin s;
    s.name = component->name;
    s.author = component->author;
    for (const alc::Setting &a : component->settings) {
        Setting b;
        b.id = a.id;
        b.label = a.label;
        b.detail = a.detail;
        b.fallback = a.fallback;
        switch (a.kind) {
        case alc::SettingKind::Number:
            b.kind = SettingKind::Number;
            b.min = a.min, b.max = a.max, b.step = a.step;
            break;
        case alc::SettingKind::Toggle:
            b.kind = SettingKind::Toggle;
            b.options = {{L"true", L"on"}, {L"false", L"off"}};
            b.fallback = a.fallback == L"true" || a.fallback == L"on" ? L"on" : L"off";
            break;
        case alc::SettingKind::Choice:
            b.kind = SettingKind::Choice;
            for (const alc::Option &o : a.options) b.options.push_back({o.value, o.label});
            break;
        case alc::SettingKind::Color: b.kind = SettingKind::Color; break;
        case alc::SettingKind::Font: b.kind = SettingKind::Font; break;
        case alc::SettingKind::Text:
        case alc::SettingKind::Place: b.kind = SettingKind::Text; break;
        }
        s.settings.push_back(std::move(b));
    }
    s.format2 = std::move(component);
    s.folder = folder;
    return s;
}

bool Parse(std::string_view utf8, Skin *skin, std::wstring *error) {
    Skin parsed;
    if (!xml::Parse(utf8, &parsed.document, error)) return false;
    Checker checker(&parsed);
    if (!checker.Run()) {
        if (error) *error = checker.error();
        return false;
    }
    *skin = std::move(parsed);
    return true;
}

std::string Normalize(const Skin &skin) {
    xml::Element root = skin.document;
    root.name = L"component";
    return xml::Write(root);
}

Resolved Resolve(const Skin &skin, const Values &values) {
    if (skin.format2) {
        // Evaluated once, now, as on a lock screen with the battery and music previews show.
        SYSTEMTIME local{};
        GetLocalTime(&local);
        FILETIME ft{};
        GetSystemTimeAsFileTime(&ft);
        const uint64_t utc = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
        const data::Snapshot sample = data::Sample(utc);
        wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"en-US";
        GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
        alc::Moment moment;
        moment.local = local;
        moment.utc = utc;
        moment.data = &sample;
        moment.format = StandardFormat(locale);
        moment.locked = true;
        const std::shared_ptr<const alc::Images> images = skin.folder.empty() ? nullptr : alc::FolderImages(skin.folder);
        Resolved out = alc::Instance(skin.format2, values, images).Render(moment);
        out.images = images;
        return out;
    }
    Resolved out;
    size_t panels = 0;
    for (const xml::Element &p : skin.document.children) {
        if (p.name != L"panel") continue;
        Panel panel;
        const std::wstring pk = L"p" + std::to_wstring(++panels);
        Applied a(skin, values, p, pk);
        ReadPanelOwn(a, &panel);
        panel.when = ConditionOf(p);
        size_t lines = 0, shadows = 0;
        for (const xml::Element &e : p.children) {
            const std::wstring key = e.name == L"line"     ? pk + L".l" + std::to_wstring(++lines)
                                     : e.name == L"shadow" ? pk + L".s" + std::to_wstring(++shadows)
                                                           : pk + L".b";
            Applied c(skin, values, e, key);
            if (e.name == L"line") {
                Line line;
                ReadLineOwn(c, &line);
                line.when = ConditionOf(e);
                size_t texts = 0, bars = 0, spectra = 0;
                for (const xml::Element &t : e.children) {
                    Text text;
                    const bool bar = t.name == L"bar", spectrum = t.name == L"spectrum";
                    text.name = spectrum ? L"a" + std::to_wstring(++spectra)
                                : bar    ? L"r" + std::to_wstring(++bars)
                                         : L"t" + std::to_wstring(++texts);
                    Applied ta(skin, values, t, key + L"." + text.name);
                    ReadTextOwn(ta, t.name, &text);
                    text.when = ConditionOf(t);
                    if (!spectrum) text.value = ta.String(L"value");
                    line.texts.push_back(std::move(text));
                }
                panel.lines.push_back(std::move(line));
            } else if (e.name == L"shadow") {
                Shadow s;
                ReadShadowOwn(c, &s);
                panel.shadows.push_back(s);
            } else if (e.name == L"backdrop") {
                ReadBackdropOwn(c, &panel);
            }
        }
        out.panels.push_back(std::move(panel));
    }
    return out;
}

namespace {

bool Same(const std::optional<data::Condition> &a, const std::optional<data::Condition> &b) {
    if (a.has_value() != b.has_value()) return false;
    return !a || (a->name == b->name && a->op == b->op && a->value == b->value);
}

bool Same(const Spectrum &a, const Spectrum &b) {
    if (a.stops.size() != b.stops.size()) return false;
    for (size_t i = 0; i < a.stops.size(); ++i)
        if (a.stops[i].at != b.stops[i].at || a.stops[i].color != b.stops[i].color) return false;
    return a.bands == b.bands && a.low == b.low && a.high == b.high && a.sensitivity == b.sensitivity &&
           a.smoothing == b.smoothing && a.mode == b.mode && a.direction == b.direction && a.bass == b.bass &&
           a.height == b.height && a.gap == b.gap && a.floor == b.floor && a.stroke == b.stroke &&
           a.gradient == b.gradient && a.flow == b.flow && a.idleOpacity == b.idleOpacity && a.peak == b.peak;
}

bool Same(const Text &a, const Text &b) {
    return a.name == b.name && Same(a.when, b.when) && a.shown == b.shown && a.value == b.value && a.font == b.font &&
           a.size == b.size && a.weight == b.weight && a.italic == b.italic && a.color == b.color &&
           a.opacity == b.opacity && a.tracking == b.tracking && a.space == b.space && a.textCase == b.textCase &&
           a.hang == b.hang && a.rise == b.rise && a.max == b.max && a.tabular == b.tabular && a.bar == b.bar &&
           a.length == b.length && a.thickness == b.thickness && a.radius == b.radius && a.track == b.track &&
           a.trackOpacity == b.trackOpacity && a.spectrum == b.spectrum && (!a.spectrum || Same(a.audio, b.audio)) &&
           a.literal == b.literal && a.fraction == b.fraction && a.strike == b.strike && a.image == b.image &&
           a.shape == b.shape && a.figure == b.figure && a.stroke == b.stroke && a.strokeWidth == b.strokeWidth &&
           a.strokeOpacity == b.strokeOpacity && a.start == b.start && a.sweep == b.sweep;
}

bool Same(const Panel &a, const Panel &b) {
    if (a.lines.size() != b.lines.size() || a.shadows.size() != b.shadows.size()) return false;
    for (size_t l = 0; l < a.lines.size(); ++l) {
        const Line &x = a.lines[l], &y = b.lines[l];
        if (x.gap != y.gap || !Same(x.when, y.when) || x.shown != y.shown || x.texts.size() != y.texts.size()) return false;
        for (size_t t = 0; t < x.texts.size(); ++t)
            if (!Same(x.texts[t], y.texts[t])) return false;
    }
    for (size_t i = 0; i < a.shadows.size(); ++i) {
        const Shadow &x = a.shadows[i], &y = b.shadows[i];
        if (x.blur != y.blur || x.opacity != y.opacity || x.x != y.x || x.y != y.y || x.color != y.color) return false;
    }
    return a.anchor == b.anchor && a.size == b.size && a.margin == b.margin && a.offsetX == b.offsetX &&
           a.offsetY == b.offsetY && a.align == b.align && a.backdrop == b.backdrop &&
           a.backdropColor == b.backdropColor && a.backdropShape == b.backdropShape &&
           a.backdropRadius == b.backdropRadius && a.backdropPaddingX == b.backdropPaddingX &&
           a.backdropPaddingY == b.backdropPaddingY && a.opacity == b.opacity && Same(a.when, b.when) &&
           a.until.year == b.until.year && a.until.month == b.until.month && a.until.day == b.until.day &&
           a.enter == b.enter && a.enterDelay == b.enterDelay && a.enterDuration == b.enterDuration;
}

}  // namespace

bool operator==(const Resolved &a, const Resolved &b) {
    if (a.panels.size() != b.panels.size()) return false;
    for (size_t p = 0; p < a.panels.size(); ++p)
        if (!Same(a.panels[p], b.panels[p])) return false;
    return true;
}

bool Listens(const Resolved &skin) {
    for (const Panel &p : skin.panels)
        for (const Line &l : p.lines)
            for (const Text &t : l.texts)
                if (t.spectrum) return true;
    return false;
}

// The clock's XML may also be used under the MIT License, as in skills/animelogon-components/LICENSE,
// like the other built-in components (components.cpp), so what is made from it need not use the MPL.
std::string DefaultText() {
    return R"(<?xml version="1.0" encoding="utf-8"?>
<!-- The clock that comes with AnimeLogon. Export it from the settings app to start a component of your own. -->
<component format="1" name="时钟" author="AnimeLogon">
  <settings>
    <choice id="position" label="位置" detail="边距随分辨率自动调整。" default="top">
      <option value="top-left" label="左上"/>
      <option value="top" label="上方居中"/>
      <option value="top-right" label="右上"/>
      <option value="left" label="左侧居中"/>
      <option value="center" label="居中"/>
      <option value="right" label="右侧居中"/>
      <option value="bottom-left" label="左下"/>
      <option value="bottom" label="下方居中"/>
      <option value="bottom-right" label="右下"/>
    </choice>
    <number id="size" label="大小" detail="时间文字的字号，以屏幕高度的百分比计。" default="10" min="5" max="20" step="0.5"/>
    <font id="font" label="字体" detail="仅列出为所有用户安装的字体。" default=""/>
    <color id="color" label="颜色" default="#FFFFFF"/>
    <toggle id="shade" label="背景遮罩" detail="在时钟下方加深背景，提高在浅色壁纸上的可读性。" default="on" on="0.22" off="0"/>
  </settings>
  <panel anchor="$position" size="$size" margin="7">
    <line>
      <text value="{time}" font="$font" weight="semibold" color="$color" tracking="-0.01"/>
      <text value="{ampm}" font="$font" weight="semibold" color="$color" size="0.36" space="0.1" hang="true"/>
    </line>
    <line gap="0.2">
      <text value="{date}" font="$font" weight="semibold" color="$color" size="0.2"/>
    </line>
    <shadow label="阴影" blur="0.08" opacity="0" y="0.02"/>
    <backdrop opacity="$shade"/>
  </panel>
</component>
)";
}

const Skin &Default() {
    static const Skin skin = [] {
        Skin s;
        Parse(DefaultText(), &s, nullptr);
        return s;
    }();
    return skin;
}

std::vector<AttributeInfo> Attributes() {
    auto typeName = [](Type t) -> const wchar_t * {
        switch (t) {
        case Type::Label: return L"label";
        case Type::Number: return L"number";
        case Type::Count: return L"count";
        case Type::Template: return L"template";
        case Type::Font: return L"font";
        case Type::Weight: return L"weight";
        case Type::Color: return L"color";
        case Type::Stops: return L"colors";
        case Type::Condition: return L"condition";
        case Type::Date: return L"date";
        case Type::Fraction: return L"fraction";
        default: return L"words";
        }
    };
    std::vector<AttributeInfo> out;
    for (const wchar_t *element : {L"panel", L"line", L"text", L"bar", L"spectrum", L"shadow", L"backdrop"}) {
        const SpecList list = SpecsOf(element);
        for (size_t i = 0; i < list.size; ++i) {
            const AttributeSpec &spec = list.begin[i];
            AttributeInfo a;
            a.element = element;
            a.name = spec.name;
            a.type = typeName(spec.type);
            if (spec.type == Type::Number || spec.type == Type::Count) a.min = spec.min, a.max = spec.max;
            const WordList words = WordsOf(spec.type);
            for (size_t w = 0; w < words.size; ++w) a.words.push_back(words.begin[w]);
            if (spec.type == Type::Weight)
                for (const auto &n : kWeights) a.words.push_back(n.name);
            a.adjustable = spec.adjustable;
            // What Resolve uses when the attribute is not written is what the settings app offers
            // as its value then; a line's `show`, which it does not offer, is drawn.
            if (const Offer *offer = OfferFor(element, spec.name)) a.fallback = offer->fallback;
            else if (spec.type == Type::Bool) a.fallback = L"true";
            out.push_back(std::move(a));
        }
    }
    return out;
}

}  // namespace animelogon::skin
