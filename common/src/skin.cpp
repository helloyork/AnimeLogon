#include "animelogon/skin.h"

#include <algorithm>
#include <functional>
#include <cmath>
#include <cwchar>
#include <mutex>
#include <set>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/clock.h"
#include "animelogon/data.h"
#include "animelogon/files.h"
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
// Format 2's spectrum: its modes (`ring` as `shape="ring"` with bars, as components written before
// `shape` was have it) and its shapes.
const wchar_t *const kRingModes[] = {L"bars", L"line", L"area", L"ring", L"blocks", L"dots"};
const wchar_t *const kSpectrumShapes[] = {L"row", L"ring"};
const wchar_t *const kDirections[] = {L"up", L"down", L"both"};
const wchar_t *const kBasses[] = {L"left", L"right", L"middle"};
const wchar_t *const kGradients[] = {L"horizontal", L"vertical", L"level"};
const wchar_t *const kFigureNames[] = {L"rect", L"ellipse", L"ring", L"arc", L"line", L"path"};
// Format 2's own.
const wchar_t *const kGradients2[] = {L"horizontal", L"vertical", L"level", L"own"};
const wchar_t *const kOverflows[] = {L"ellipsis", L"scroll"};
const wchar_t *const kFits[] = {L"contain", L"cover", L"fill"};
const wchar_t *const kMasks[] = {L"rect", L"ellipse"};
const wchar_t *const kLayouts[] = {L"flow", L"free"};
const wchar_t *const kBlends[] = {L"normal", L"multiply", L"screen", L"overlay"};
const wchar_t *const kResizes[] = {L"scale", L"none", L"free"};
const wchar_t *const kPlaybacks[] = {L"normal", L"alternate"};
const wchar_t *const kPlots[] = {L"line", L"area", L"bar"};
const wchar_t *const kEasings[] = {L"linear", L"ease", L"ease-in", L"ease-out", L"ease-in-out"};
enum class Type {
    Label, Anchor, Number, Align, Template, Font, Weight, Style, Color, Case, Bool, Condition, Date, Fraction, Enter,
    Figures, Shape, Count, Mode, Direction, Bass, Gradient, Stops, Asset, Figure,
    // format 2's own
    Overflow, Fit, Mask, Layout, Blend, Playback, Easing, Path, ViewBox, Dash, Repeat, Name, Values, Resize, Plot, Series,
    Segment, RingMode, SpectrumShape, Gradient2, Plane, Lie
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
    case Type::Overflow: return Words(kOverflows);
    case Type::Fit: return Words(kFits);
    case Type::Mask: return Words(kMasks);
    case Type::Layout: return Words(kLayouts);
    case Type::Blend: return Words(kBlends);
    case Type::Resize: return Words(kResizes);
    case Type::Playback: return Words(kPlaybacks);
    case Type::Plot: return Words(kPlots);
    case Type::Easing: return Words(kEasings);
    case Type::RingMode: return Words(kRingModes);
    case Type::SpectrumShape: return Words(kSpectrumShapes);
    case Type::Gradient2: return Words(kGradients2);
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

// Numbers apart by spaces or commas: `count` of them exactly, or with `count` 0 one to eight, none
// negative when `positive`.
bool ParseNumbers(const std::wstring &text, size_t count, bool positive, std::vector<float> *out) {
    std::vector<float> numbers;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == L' ' || text[i] == L',')) ++i;
        if (i >= text.size()) break;
        size_t end = i;
        while (end < text.size() && text[end] != L' ' && text[end] != L',') ++end;
        double v = 0;
        if (!ParseNumber(text.substr(i, end - i), &v) || std::fabs(v) > 100000.0 || (positive && v < 0)) return false;
        numbers.push_back((float)v);
        if (numbers.size() > 8) return false;
        i = end;
    }
    if (count ? numbers.size() != count : numbers.empty()) return false;
    if (out) *out = std::move(numbers);
    return true;
}

}  // namespace

bool ParsePlane(const std::wstring &text, std::optional<tilt::Plane> *out) {
    std::optional<tilt::Plane> plane;
    if (text != L"none") {
        std::vector<float> n;
        if (!ParseNumbers(text, 6, false, &n)) return false;
        plane = tilt::Plane{n[0], n[1], n[2], n[3], n[4], n[5]};
        for (int i = 0; i < 4; ++i)
            if (std::fabs(n[i]) > 100.0f) return false;
        if (std::fabs(n[4]) > 10.0f || std::fabs(n[5]) > 10.0f || plane->a * plane->e - plane->b * plane->d < 1e-4) return false;
    }
    if (out) *out = plane;
    return true;
}

bool ParseLie(const std::wstring &text, std::optional<tilt::Lie> *out) {
    std::optional<tilt::Lie> lie;
    if (text != L"none") {
        std::vector<float> n;
        if (!ParseNumbers(text, 3, false, &n) || std::fabs(n[0]) > 100.0f || n[1] < 0.001f || n[1] > 100.0f || std::fabs(n[2]) > 10.0f) return false;
        lie = tilt::Lie{n[0], n[1], n[2]};
    }
    if (out) *out = lie;
    return true;
}

bool ParseSeries(const std::wstring &text, std::vector<float> *out) {
    std::vector<float> values;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == L' ' || text[i] == L',')) ++i;
        if (i >= text.size()) break;
        size_t end = i;
        while (end < text.size() && text[end] != L' ' && text[end] != L',') ++end;
        const std::wstring word = text.substr(i, end - i);
        double v = 0;
        if (word == L"-") values.push_back(kChartGap);
        else if (ParseNumber(word, &v) && std::fabs(v) <= 1e9) values.push_back((float)v);
        else return false;
        if (values.size() > kMaxSeries) return false;
        i = end;
    }
    if (values.empty()) return false;
    if (out) *out = std::move(values);
    return true;
}

bool ParseSegment(const std::wstring &value, Segment *out) {
    Segment s;
    // One end of a range: digits for a frame, or digits with a fraction and an "s" for seconds.
    auto end = [](const std::wstring &word, bool *seconds, double *v) {
        *seconds = !word.empty() && word.back() == L's';
        const std::wstring digits = *seconds ? word.substr(0, word.size() - 1) : word;
        if (digits.empty() || digits.size() > 12 || digits.front() == L'.' || digits.back() == L'.') return false;
        size_t dots = 0;
        for (wchar_t c : digits) {
            if (c == L'.') ++dots;
            else if (c < L'0' || c > L'9') return false;
        }
        if (dots > (*seconds ? 1u : 0u)) return false;
        *v = std::wcstod(digits.c_str(), nullptr);
        return *v <= (*seconds ? kMaxSegmentSeconds : kMaxSegmentFrame);
    };
    const size_t dash = value.find(L'-');
    bool s1 = false, s2 = false;
    double a = 0.0, b = 0.0;
    const bool range = dash != std::wstring::npos && dash > 0 && end(value.substr(0, dash), &s1, &a) &&
                       end(value.substr(dash + 1), &s2, &b) && s1 == s2;
    if (range || (dash == std::wstring::npos && end(value, &s1, &a))) {
        if (!range) b = a;
        if (b < a) return false;
        s.kind = s1 ? Segment::Kind::Seconds : Segment::Kind::Frames;
        s.from = a;
        s.to = b;
    } else if (value.empty()) {
        s.kind = Segment::Kind::Whole;
    } else {
        // Anything else names a part; but something of digits, dots, dashes and "s" alone that does not
        // read as frames or seconds ("1.5", "2s-30") is a mistake, not a name.
        const bool numeric = std::all_of(value.begin(), value.end(), [](wchar_t c) {
            return (c >= L'0' && c <= L'9') || c == L'.' || c == L'-' || c == L's';
        });
        if ((numeric && std::any_of(value.begin(), value.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) ||
            !alc::IsSegmentName(value))
            return false;
        s.kind = Segment::Kind::Name;
        s.name = value;
    }
    if (out) *out = std::move(s);
    return true;
}

namespace {

bool Check(const AttributeSpec &spec, const std::wstring &value) {
    double v = 0;
    switch (spec.type) {
    case Type::Overflow:
    case Type::Fit:
    case Type::Mask:
    case Type::Layout:
    case Type::Blend:
    case Type::Resize:
    case Type::Playback:
    case Type::Plot:
    case Type::RingMode:
    case Type::SpectrumShape:
    case Type::Gradient2:
    case Type::Easing: return IsWordOf(spec.type, value);
    case Type::Series: return ParseSeries(value, nullptr);
    case Type::Segment: return ParseSegment(value, nullptr);
    case Type::Plane: return ParsePlane(value, nullptr);
    case Type::Lie: return ParseLie(value, nullptr);
    case Type::Path: {
        std::vector<PathStep> steps;
        return value.size() <= 8192 && ParsePath(value, &steps);
    }
    case Type::ViewBox: {
        std::vector<float> box;
        return ParseNumbers(value, 4, false, &box) && box[2] > 0 && box[3] > 0;
    }
    case Type::Dash: {
        std::vector<float> dash;
        return ParseNumbers(value, 0, true, &dash) && std::any_of(dash.begin(), dash.end(), [](float d) { return d > 0; });
    }
    case Type::Repeat: return value == L"forever" || (ParseNumber(value, &v) && v == std::floor(v) && v >= 1 && v <= 1000000);
    case Type::Name: return !value.empty() && value.size() <= 32;
    case Type::Values: return value.size() <= 1024;  // checked against the attribute they animate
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
    case Type::Asset: return alc::IsImagePath(value);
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
    // Format 1 has no attribute a picture suits.
    case SettingKind::Picture: return false;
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
                    return newer ? FailUnknown(root, L"format " + value + L" needs a newer AnimeLogon") : Fail(root, L"unsupported format " + value);
                }
            } else if (name == L"name" || name == L"author") {
                if (!IsLabel(value) && !(name == L"author" && value.empty()))
                    return Fail(root, L"a bad " + name);
                (name == L"name" ? skin_->name : skin_->author) = value;
            } else {
                return FailUnknown(root, L"unknown attribute " + name);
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
                return FailUnknown(e, L"unknown element <" + e.name + L">");
            }
        }
        if (!panels) return Fail(root, L"a skin needs a <panel>");
        return true;
    }

    const std::wstring &error() const { return error_; }
    bool unknown() const { return unknown_; }

private:
    bool Fail(const xml::Element &e, const std::wstring &what) {
        if (error_.empty()) error_ = Format(L"line %d: %s", e.line, what.c_str());
        return false;
    }
    bool FailUnknown(const xml::Element &e, const std::wstring &what) {
        if (error_.empty()) unknown_ = true;
        return Fail(e, what);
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
            else return FailUnknown(e, L"unknown setting <" + e.name + L">");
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
                else return FailUnknown(e, L"unknown attribute " + name);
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
            if (!spec) return FailUnknown(e, L"unknown attribute " + name + L" on <" + e.name + L">");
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
                return FailUnknown(e, L"unknown element <" + e.name + L">");
            }
        }
        if (!lines) return Fail(panel, L"a panel needs a <line>");
        return true;
    }

    Skin *skin_;
    std::wstring error_;
    bool unknown_ = false;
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
    {L"panel", L"size", L"大小", L"以屏幕高度的百分比计，其他文字按比例缩放。", Control::Slider, 1, 50, 0.1, L"10"},
    {L"panel", L"align", L"文字对齐", L"多行文字的对齐方式。", Control::Choice, 0, 0, 0, L"auto"},
    {L"panel", L"enter", L"效果", L"锁屏显示时组件的入场效果。", Control::Choice, 0, 0, 0, L"fade"},
    {L"panel", L"enter-delay", L"延迟", L"壁纸开始显示后，延迟多久开始入场。", Control::Slider, 0, 5, 0.05, L"0"},
    {L"panel", L"enter-duration", L"时长", L"入场动画的持续时间。", Control::Slider, 0, 3, 0.05, L"0.4"},
    {L"panel", L"opacity", L"不透明度", L"整个组件的不透明度。", Control::Slider, 0, 1, 0.01, L"1"},
    {L"text", L"show", L"显示", L"关闭后不显示该文字，也不占位。", Control::Toggle, 0, 0, 0, L"true"},
    {L"bar", L"show", L"显示", L"关闭后不显示该进度条，也不占位。", Control::Toggle, 0, 0, 0, L"true"},
    {L"spectrum", L"show", L"显示", L"关闭后不显示该频谱，也不占位。", Control::Toggle, 0, 0, 0, L"true"},
    {L"text", L"font", L"字体", L"列出为所有用户安装的字体和导入的字体文件。", Control::Font, 0, 0, 0, L""},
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
    {L"spectrum", L"gradient", L"颜色方向", L"水平自左向右；垂直自基线向顶端；按高度时每个柱形取其高度对应的颜色。", Control::Choice, 0, 0, 0, L"horizontal"},
    {L"spectrum", L"flow", L"颜色流动", L"颜色沿所选方向往返一次所需的秒数；为 0 时不流动。", Control::Slider, 0, 30, 0.5, L"0"},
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
    if (attribute == L"edge") return {{L"none", L"无"}, {L"bottom", L"下边"}, {L"top", L"上边"}, {L"left", L"左边"}, {L"right", L"右边"}};
    return {};
}

const Offer *OfferFor(const std::wstring &element, const std::wstring &attribute) {
    for (const Offer &o : kOffers)
        if (element == o.element && attribute == o.attribute) return &o;
    return nullptr;
}

// What a format 2 panel offers besides format 1's place and size: a free panel that lets its width
// and height change apart (resize="free") its box, 0 leaving it as large as what it holds; and every
// panel how far it is turned and how long its entrance waits (alc::IsPlacement says which a panel has).
const Offer kBoxOffers[] = {
    {L"panel", L"width", L"宽度", L"面板的宽度，以组件大小为单位；为 0 时按内容。", Control::Slider, 0, 80, 0.1, L"0"},
    {L"panel", L"height", L"高度", L"面板的高度，以组件大小为单位；为 0 时按内容。", Control::Slider, 0, 80, 0.1, L"0"},
    // Every format 2 panel can be turned, as it can be moved (alc::IsPlacement).
    {L"panel", L"rotate", L"旋转", L"绕组件中心旋转的角度，正值为顺时针。", Control::Slider, -180, 180, 1, L"0"},
    // And tilted, seen in perspective (tilt.h).
    {L"panel", L"rotate-y", L"左右倾斜", L"组件绕竖直方向倾斜的角度：正值时右侧远离观看者，负值时左侧远离。", Control::Slider, -75, 75, 1, L"0"},
    {L"panel", L"rotate-x", L"上下倾斜", L"组件绕水平方向倾斜的角度：正值时上侧远离观看者，负值时下侧远离。", Control::Slider, -75, 75, 1, L"0"},
    {L"panel", L"perspective", L"透视", L"倾斜的组件近大远小的程度；为 0 时，远端与近端同样大小。", Control::Slider, 0, 3, 0.01, L"1"},
    // Or laid on a plane by its corners, and its reflection by its far ones.
    {L"panel", L"plane", L"四角贴合", L"", Control::Plane, 0, 0, 0, L"none"},
    {L"panel", L"reflection-plane", L"倒影贴合", L"", Control::Plane, 0, 0, 0, L"none"},
    // And its entrance can wait, in hundredths of a second; the words are those of format 1's
    // enter-delay, which the interface languages already have.
    {L"panel", L"delay", L"延迟", L"壁纸开始显示后，延迟多久开始入场。", Control::Slider, 0, 60, 0.01, L"0"},
};

// A format 2 panel's place and size go as far as its attributes do (kPanel2), in place of format 1's:
// as large as several displays, and far past their edges. The words are format 1's.
const Offer kLargeOffers[] = {
    {L"panel", L"offset-x", L"水平偏移", L"以屏幕宽度的百分比计，正值向右。", Control::Slider, -500, 500, 0.1, L"0"},
    {L"panel", L"offset-y", L"垂直偏移", L"以屏幕高度的百分比计，正值向下。", Control::Slider, -500, 500, 0.1, L"0"},
    {L"panel", L"size", L"大小", L"以屏幕高度的百分比计，其他文字按比例缩放。", Control::Slider, 1, 200, 0.1, L"10"},
};

// A format 2 <reflection/> ready-made group (Reflection): the fallbacks are Reflection's own; the
// ranges are what IsReflectionValue takes.
const Offer kReflectionOffers[] = {
    {L"panel", L"edge", L"反射边", L"在面板的哪一条边外显示倒影。", Control::Choice, 0, 0, 0, L"none"},
    {L"panel", L"turn", L"随组件旋转", L"开启时，倒影与组件一起旋转；关闭时，倒影始终沿屏幕的水平或垂直方向镜像。", Control::Toggle, 0, 0, 0, L"false"},
    {L"panel", L"opacity", L"强度", L"倒影紧贴边缘处的不透明度。", Control::Slider, 0, 1, 0.01, L"0.4"},
    {L"panel", L"length", L"衰减长度", L"倒影从边缘淡出到完全消失的距离，以面板在这个方向上的尺寸为单位。", Control::Slider, 0.1, 1, 0.01, L"0.6"},
    {L"panel", L"gap", L"间距", L"倒影与边缘之间的距离，相对于组件大小。", Control::Slider, 0, 1, 0.01, L"0.05"},
    {L"panel", L"angle", L"折角", L"倒影绕边缘折起的角度：正值向观看者折起，像组件前方的地面或墙角的另一面墙；负值向后折起。", Control::Slider, -75, 75, 1, L"0"},
    {L"panel", L"perspective", L"透视", L"折起的倒影近大远小的程度；为 0 时，倒影的远端与近端同宽。", Control::Slider, 0, 3, 0.01, L"1"},
    {L"panel", L"skew", L"倾斜", L"倒影的远端向一侧偏移的角度：反射边为上边或下边时，正值向右；为左边或右边时，正值向下。", Control::Slider, -60, 60, 1, L"0"},
    {L"panel", L"blur", L"模糊", L"相对于组件大小。", Control::Slider, 0, 0.5, 0.005, L"0"},
};

// A <glow/>'s fields, as the settings app offers them.
const Offer kGlowOffers[] = {
    {L"glow", L"strength", L"强度", L"光晕的浓度；为 0 时不发光。", Control::Slider, 0, 10, 0.05, L"1"},
    {L"glow", L"radius", L"范围", L"光晕向外延伸的距离，相对于组件大小。", Control::Slider, 0.02, 2, 0.01, L"0.3"},
    {L"glow", L"softness", L"柔和度", L"数值越小，光越集中在发光的形状附近；数值越大，光越均匀地铺向整个范围。", Control::Slider, 0, 1, 0.01, L"0.5"},
    {L"glow", L"spread", L"扩展", L"模糊之前先扩大发光的形状，使光晕更浓，相对于组件大小。", Control::Slider, 0, 0.5, 0.005, L"0"},
    {L"glow", L"whiten", L"中心泛白", L"发光的内容和紧贴它的光趋于白色的程度，像霓虹灯管；为 0 时保持原色。", Control::Slider, 0, 1, 0.01, L"0"},
    {L"glow", L"tint", L"颜色", L"", Control::Choice, 0, 0, 0, L"own"},
    {L"glow", L"color", L"光晕颜色", L"整个光晕的颜色。", Control::Color, 0, 0, 0, L"#FFFFFF"},
};

const Offer *ReflectionOffer(const std::wstring &attribute) {
    for (const Offer &o : kReflectionOffers)
        if (attribute == o.attribute) return &o;
    return nullptr;
}

// A format 2 backdrop's blur, which format 1's backdrop does not have: the frosted glass under a
// plate, as far as 2 em (format-2.md, Glass and blending).
const Offer kBackdropBlur = {L"backdrop", L"blur", L"模糊", L"相对于组件大小。", Control::Slider, 0, 2, 0.01, L"0"};

// The text effects a format 2 panel gives each of its texts (<texteffects/>): a text's outline and
// glow, with a text's own defaults and ranges.
const Offer kTextEffectOffers[] = {
    {L"text", L"outline", L"描边", L"文字外侧描边的宽度，相对于组件大小；为 0 时不描边。", Control::Slider, 0, 0.5, 0.005, L"0"},
    {L"text", L"outline-color", L"描边颜色", L"", Control::Color, 0, 0, 0, L"#000000"},
    {L"text", L"outline-opacity", L"描边不透明度", L"", Control::Slider, 0, 1, 0.01, L"1"},
    {L"text", L"glow", L"外发光", L"文字四周柔光的范围，相对于组件大小；为 0 时不发光。", Control::Slider, 0, 1, 0.005, L"0"},
    {L"text", L"glow-color", L"外发光颜色", L"", Control::Color, 0, 0, 0, L"#FFFFFF"},
    {L"text", L"glow-opacity", L"外发光不透明度", L"", Control::Slider, 0, 1, 0.01, L"0.8"},
};

// What a format 2 text has of its own (<textstyle/>): the fields of a format 1 text that are about how its
// words look, with the ranges the built-in components' texts have always had.
std::vector<PresetField> TextStyleFields() {
    auto number = [](const wchar_t *id, const wchar_t *label, const wchar_t *detail, const wchar_t *fallback, double min, double max, double step,
                     const wchar_t *unit, bool none = false) {
        PresetField f;
        f.id = id, f.label = label, f.detail = detail, f.fallback = fallback;
        f.min = min, f.max = max, f.step = step, f.unit = unit, f.zeroNone = none;
        return f;
    };
    auto other = [](const wchar_t *id, const wchar_t *label, const wchar_t *detail, const wchar_t *fallback, Control control, std::vector<Option> options = {}) {
        PresetField f;
        f.id = id, f.label = label, f.detail = detail, f.fallback = fallback;
        f.control = control, f.options = std::move(options);
        return f;
    };
    return {
        other(L"font", L"字体", L"列出为所有用户安装的字体和导入的字体文件。", L"", Control::Font),
        number(L"weight", L"字重", L"字体不含所选字重时，使用最接近的字重。", L"400", 100, 900, 50, L"weight"),
        number(L"size", L"相对大小", L"相对于组件大小。", L"1", 0.05, 2, 0.01, L"times"),
        other(L"color", L"颜色", L"", L"#FFFFFF", Control::Color),
        number(L"opacity", L"不透明度", L"", L"1", 0, 1, 0.01, L"percent"),
        number(L"tracking", L"字距", L"相对于本段文字的字号。", L"0", -0.2, 0.5, 0.005, L"em"),
        number(L"rise", L"基线偏移", L"相对于本行基线上移的距离，负值下移；相对于组件大小。", L"0", -0.5, 0.5, 0.005, L"em"),
        number(L"max", L"最大宽度", L"超出时以省略号截断；为 0 时不限制。相对于组件大小。", L"0", 0, 30, 0.1, L"em", true),
        other(L"figures", L"数字宽度", L"等宽数字在数值变化时宽度保持不变。", L"proportional", Control::Choice, {{L"proportional", L"比例"}, {L"tabular", L"等宽"}}),
        other(L"style", L"字形", L"", L"normal", Control::Choice, {{L"normal", L"常规"}, {L"italic", L"斜体"}}),
        other(L"case", L"大小写", L"仅作用于拉丁字母。", L"none", Control::Choice, {{L"none", L"不转换"}, {L"upper", L"全部大写"}, {L"lower", L"全部小写"}}),
    };
}

// What a <backdrop/> has besides a format 1 panel's: how its plate is filled, its edge and its shadow. The
// defaults are a plate of one colour with neither.
std::vector<PresetField> BackdropFields(std::vector<PresetField> had) {
    auto number = [](const wchar_t *id, const wchar_t *label, const wchar_t *detail, const wchar_t *fallback, double min, double max, double step,
                     const wchar_t *unit, bool none = false, const wchar_t *option = L"") {
        PresetField f;
        f.id = id, f.label = label, f.detail = detail, f.fallback = fallback;
        f.min = min, f.max = max, f.step = step, f.unit = unit, f.zeroNone = none;
        if (*option) f.parent = L"fill", f.option = option;
        return f;
    };
    auto other = [](const wchar_t *id, const wchar_t *label, const wchar_t *detail, const wchar_t *fallback, Control control, const wchar_t *option = L"") {
        PresetField f;
        f.id = id, f.label = label, f.detail = detail, f.fallback = fallback, f.control = control;
        if (*option) f.parent = L"fill", f.option = option;
        return f;
    };
    PresetField fill = other(L"fill", L"填充",
                             L"圆角矩形底板的填充。亚克力：模糊下方画面、提高色彩饱和度，再叠上底色；通透玻璃：几乎透明的玻璃；浅色亚克力：乳白卡片；纯色：只用底色；渐变、图片：以所选颜色或图片铺满。",
                             L"color", Control::Choice);
    fill.options = {{L"acrylic", L"亚克力"}, {L"clear", L"通透玻璃"}, {L"light", L"浅色亚克力"}, {L"color", L"纯色"}, {L"gradient", L"渐变"}, {L"picture", L"图片"}};
    const std::vector<PresetField> filled = {
        fill,
        number(L"tint", L"底色浓度", L"填充为亚克力时，盖在模糊画面上的底色有多浓。", L"0.4", 0, 1, 0.01, L"percent", false, L"acrylic"),
        other(L"ink", L"浅色卡片文字颜色", L"填充为浅色亚克力时，原本跟随「颜色」的文字和图形改用这个颜色。", L"#16181D", Control::Color, L"light"),
        other(L"colors", L"渐变颜色", L"渐变的各个颜色及其位置。", L"#8FD3FF 0%, #C6B9FF 50%, #F3A6FF 100%", Control::Colors, L"gradient"),
        number(L"angle", L"渐变角度", L"0 度自下而上，90 度自左向右。", L"135", 0, 360, 1, L"degrees", false, L"gradient"),
        other(L"picture", L"图片", L"铺满底板。所选图片也会显示在开机登录界面上。", L"", Control::Picture, L"picture"),
        number(L"picture_blur", L"图片模糊", L"相对于组件大小；为 0 时不模糊。", L"0", 0, 2, 0.01, L"em", true, L"picture"),
        number(L"picture_dim", L"图片亮度", L"", L"1", 0.1, 1, 0.01, L"percent", false, L"picture"),
    };
    std::vector<PresetField> out;
    for (PresetField &f : had) {
        const bool shape = f.id == L"shape";
        // As the built-in components word and measure them.
        if (f.id == L"radius" || f.id == L"padding_x" || f.id == L"padding_y") f.unit = L"em";
        if (f.id == L"padding_x") f.detail = L"内容到底板左右边缘的距离，相对于组件大小。";
        if (f.id == L"padding_y") f.detail = L"内容到底板上下边缘的距离，相对于组件大小。";
        if (f.id == L"blur") f.detail = L"模糊底板下方的画面，像毛玻璃；只对圆角矩形起作用，为 0 时不模糊。相对于组件大小。", f.unit = L"em", f.zeroNone = true;
        out.push_back(std::move(f));
        if (shape) out.insert(out.end(), filled.begin(), filled.end());
    }
    out.push_back(number(L"saturation", L"饱和度", L"亚克力、通透玻璃和浅色亚克力时模糊画面的色彩鲜艳程度；1 为原样。", L"1.6", 1, 3, 0.05, L"times"));
    out.push_back(number(L"outline", L"描边", L"底板边缘一圈细线的浓度，像玻璃的边。", L"0", 0, 1, 0.01, L"percent"));
    out.push_back(other(L"outline_color", L"描边颜色", L"", L"#FFFFFF", Control::Color));
    out.push_back(number(L"outline_width", L"描边粗细", L"相对于组件大小。", L"0.0625", 0.005, 0.3, 0.0025, L"em"));
    out.push_back(number(L"outline_glow", L"描边发光", L"描边向外的柔光范围，颜色与描边相同；相对于组件大小，为 0 时不发光。", L"0", 0, 2, 0.01, L"em", true));
    out.push_back(number(L"drop", L"投影", L"底板下方阴影的浓度。", L"0", 0, 1, 0.01, L"percent"));
    return out;
}

// UsePreviewStores's source, and what it gives for `folder`.
std::mutex g_storesLock;
std::function<std::shared_ptr<const expr::Value>(const std::wstring &)> g_stores;

std::shared_ptr<const expr::Value> PreviewStore(const std::wstring &folder) {
    std::function<std::shared_ptr<const expr::Value>(const std::wstring &)> source;
    {
        std::lock_guard<std::mutex> hold(g_storesLock);
        source = g_stores;
    }
    return source && !folder.empty() ? source(folder) : nullptr;
}

// The picture the library keeps as `id`, for previews (files.h LoadPicture). A library file's id is
// the hash of its bytes, so a picture read once is kept, and given again while its file is there:
// the settings app draws its pictures again and again as the person edits.
bool PreviewPicture(const std::wstring &id, data::Picture *out) {
    constexpr size_t kKept = 16;  // as many as one theme names at most
    static std::mutex lock;
    static std::map<std::wstring, data::Picture> kept;
    {
        std::lock_guard<std::mutex> hold(lock);
        const auto it = kept.find(id);
        if (it != kept.end()) {
            if (GetFileAttributesW(files::PicturePath(id).c_str()) != INVALID_FILE_ATTRIBUTES) {
                *out = it->second;
                return true;
            }
            kept.erase(it);
        }
    }
    data::Picture read;
    if (!files::LoadPicture(id, &read)) return false;
    std::lock_guard<std::mutex> hold(lock);
    if (kept.size() >= kKept) kept.clear();
    kept[id] = read;
    *out = std::move(read);
    return true;
}

// This computer's own regional format, as it comes for its language.
RegionalFormat OwnFormat() {
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"en-US";
    GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
    return StandardFormat(locale);
}

// A moment as on a lock screen, now, with the battery and music the previews show: by default with
// the clock settings as they come in this computer's own format, or with the clock settings `style`
// in `format`, which is already in their language (FormatFor). With `data`, that in place of the
// made-up data, and `user` as the person signed in.
struct Sampled {
    data::Snapshot sample;
    alc::Moment moment;

    Sampled() : Sampled(ClockStyle{}, OwnFormat()) {}
    Sampled(const ClockStyle &style, const RegionalFormat &format, const data::Snapshot *data = nullptr,
            const std::wstring &user = L"") {
        SYSTEMTIME local{};
        GetLocalTime(&local);
        FILETIME ft{};
        GetSystemTimeAsFileTime(&ft);
        const uint64_t utc = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
        sample = data ? *data : data::Sample(utc);
        moment.local = local;
        moment.utc = utc;
        moment.data = &sample;
        moment.style = style;
        moment.format = format;
        moment.locked = true;
        moment.user = user;
    }
    Sampled(const Sampled &) = delete;
    Sampled &operator=(const Sampled &) = delete;
};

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
    s.mode = mode == L"line"     ? Mode::Line
             : mode == L"area"   ? Mode::Area
             : mode == L"blocks" ? Mode::Blocks
             : mode == L"dots"   ? Mode::Dots
                                 : Mode::Bars;
    // Format 2's own: round a circle, as `mode="ring"` (bars) has been since before `shape` was.
    s.ring = mode == L"ring" || a.String(L"shape", L"row") == L"ring";
    s.cells = (int)std::lround(a.Number(L"cells", (float)s.cells));
    s.track = a.Number(L"track-opacity", s.track);
    s.spin = a.Number(L"spin", s.spin);
    s.waves = (int)std::lround(a.Number(L"waves", (float)s.waves));
    s.drift = a.Number(L"drift", s.drift);
    s.direction = direction == L"down" ? Direction::Down : direction == L"both" ? Direction::Both : Direction::Up;
    s.bass = bass == L"right" ? Bass::Right : bass == L"middle" ? Bass::Middle : Bass::Left;
    s.gradient = gradient == L"vertical" ? Gradient::Vertical
                 : gradient == L"level"  ? Gradient::Level
                 : gradient == L"own"    ? Gradient::Own
                                         : Gradient::Horizontal;
    if (!ParseStops(a.String(L"colors", L"#FFFFFF 0%"), &s.stops)) s.stops = {{0.0f, 0xFFFFFFFF}};
    s.flow = a.Number(L"flow", s.flow);
    s.height = a.Number(L"height", s.height);
    s.gap = a.Number(L"gap", s.gap);
    s.floor = a.Number(L"floor", s.floor);
    s.stroke = a.Number(L"stroke", s.stroke);
    s.idleOpacity = a.Number(L"idle-opacity", s.idleOpacity);
    s.peak = a.Number(L"peak", s.peak);
    s.inner = a.Number(L"inner", s.inner);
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
    // Format 2's own; format 1 has none of these.
    panel->free = a.String(L"layout") == L"free";
    panel->width = a.Number(L"width", 0.0f);
    panel->height = a.Number(L"height", 0.0f);
    panel->rotate = a.Number(L"rotate", 0.0f);
    panel->rotateX = a.Number(L"rotate-x", 0.0f);
    panel->rotateY = a.Number(L"rotate-y", 0.0f);
    panel->perspective = a.Number(L"perspective", 1.0f);
    ParsePlane(a.String(L"plane", L"none"), &panel->plane);
    ParseLie(a.String(L"reflection-plane", L"none"), &panel->reflection.lie);
    panel->delay = a.Number(L"delay", 0.0f);
    const int blend = IndexOf(kBlends, a.String(L"blend", L"normal"));
    panel->blend = blend < 0 ? Blend::Normal : (Blend)blend;
}

// Format 2: how an element is turned, scaled and moved, and where a free panel puts it.
void ReadLive(Applied &a, Live *live) {
    live->rotate = a.Number(L"rotate", 0.0f);
    live->scale = a.Number(L"scale", 1.0f);
    live->dx = a.Number(L"dx", 0.0f);
    live->dy = a.Number(L"dy", 0.0f);
    const int origin = IndexOf(kAnchors, a.String(L"origin", L"center"));
    live->origin = origin < 0 ? 4 : origin;
    live->x = a.Number(L"x", 0.0f);
    live->y = a.Number(L"y", 0.0f);
}

void ReadLineOwn(Applied &a, Line *line) {
    line->gap = a.Number(L"gap", line->gap);
    line->shown = a.String(L"show", L"true") != L"false";
    line->opacity = a.Number(L"opacity", 1.0f);
    ReadLive(a, &line->live);
}

// A text, bar or spectrum's attributes but its name, condition and value: format 1 names data
// in a value, format 2 evaluates it.
void ReadTextOwn(Applied &a, const std::wstring &element, Text *text) {
    text->slider = element == L"slider";
    text->bar = element == L"bar" || text->slider;
    text->spectrum = element == L"spectrum";
    text->image = element == L"image";
    text->chart = element == L"chart";
    text->shape = element == L"shape" || text->chart;
    text->shown = a.String(L"show", L"true") != L"false";
    ReadLive(a, &text->live);
    if (text->chart) {
        text->figure = L"chart";
        text->plot = a.String(L"kind", L"line");
        text->series.clear();
        ParseSeries(a.String(L"values"), &text->series);
        text->length = a.Number(L"width", 4.0f);
        text->size = a.Number(L"height", 1.0f);
        text->low = a.String(L"min").empty() ? kChartAuto : a.Number(L"min", 0.0f);
        text->high = a.String(L"max").empty() ? kChartAuto : a.Number(L"max", 1.0f);
        text->slots = (int)a.Number(L"count", 0.0f);
        text->color = a.Color(L"color", text->color);
        text->opacity = a.Number(L"opacity", 1.0f);
        text->strokeWidth = a.Number(L"stroke-width", 0.06f);
        text->fillOpacity = a.Number(L"fill-opacity", 0.3f);
        text->gap = a.Number(L"gap", 0.2f);
        text->radius = a.Number(L"radius", 0.0f);
        text->smooth = a.String(L"smooth", L"false") == L"true";
        text->space = a.Number(L"space", 0.0f);
        std::vector<float> numbers;
        text->dash.clear();
        if (ParseNumbers(a.String(L"dash"), 0, true, &numbers)) text->dash = numbers;
        text->fill.clear();
        if (const std::wstring colors = a.String(L"colors"); !colors.empty() && !ParseStops(colors, &text->fill)) text->fill.clear();
        text->angle = a.Number(L"angle", 90.0f);
        return;
    }
    if (text->image) {
        text->value = a.String(L"src");
        text->size = a.Number(L"size", 1.0f);
        text->length = a.Number(L"width", 0.0f);
        text->opacity = a.Number(L"opacity", 1.0f);
        text->radius = a.Number(L"radius", 0.0f);
        text->space = a.Number(L"space", 0.0f);
        const std::wstring fit = a.String(L"fit", L"contain");
        text->fit = fit == L"cover" ? Fit::Cover : fit == L"fill" ? Fit::Fill : Fit::Contain;
        text->ellipse = a.String(L"mask") == L"ellipse";
        text->segment = a.String(L"segment");
        text->loop = a.String(L"loop", L"true") != L"false";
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
        text->path = text->figure == L"path" ? a.String(L"d") : L"";
        std::vector<float> numbers;
        if (ParseNumbers(a.String(L"viewbox"), 4, false, &numbers) && numbers[2] > 0 && numbers[3] > 0)
            std::copy(numbers.begin(), numbers.end(), text->viewbox);
        text->dash.clear();
        if (ParseNumbers(a.String(L"dash"), 0, true, &numbers)) text->dash = numbers;
        text->fill.clear();
        if (const std::wstring colors = a.String(L"colors"); !colors.empty() && !ParseStops(colors, &text->fill)) text->fill.clear();
        text->angle = a.Number(L"angle", 90.0f);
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
        text->thumb = text->slider ? a.Number(L"thumb", 0.0f) : 0.0f;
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
    text->lines = (int)std::lround(a.Number(L"lines", 1.0f));
    text->scroll = a.String(L"overflow") == L"scroll";
    text->speed = a.Number(L"scroll-speed", text->speed);
    text->outline = a.Number(L"outline", 0.0f);
    text->outlineColor = a.Color(L"outline-color", text->outlineColor);
    text->outlineOpacity = a.Number(L"outline-opacity", 1.0f);
    text->glow = a.Number(L"glow", 0.0f);
    text->glowColor = a.Color(L"glow-color", text->glowColor);
    text->glowOpacity = a.Number(L"glow-opacity", text->glowOpacity);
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
    panel->glass = a.Number(L"blur", 0.0f);  // format 2's own
}

// --- format 2 -------------------------------------------------------------------------------

// What format 1 writes that format 2 writes otherwise (skin.h).
bool LeftToFormat1(const std::wstring &element, const std::wstring &attribute) {
    return attribute == L"label" || attribute == L"when" || attribute == L"show" || attribute == L"until" ||
           (attribute == L"value" && element == L"text");
}

// Format 2's own attributes of format 1's elements.
const AttributeSpec kText2[] = {{L"strike", Type::Bool, 0, 0, false},  {L"lines", Type::Count, 1, 20},
                                {L"overflow", Type::Overflow},          {L"scroll-speed", Type::Number, 0.1, 40},
                                {L"outline", Type::Number, 0, 0.5},     {L"outline-color", Type::Color},
                                {L"outline-opacity", Type::Number, 0, 1}, {L"glow", Type::Number, 0, 1},
                                {L"glow-color", Type::Color},           {L"glow-opacity", Type::Number, 0, 1}};
const AttributeSpec kLine2[] = {{L"opacity", Type::Number, 0, 1}};
// A format 2 panel may be far larger than its display and placed far past its edges (skinview.h
// kPanelLargest): its size and offsets go further than format 1's, whose stay as they were.
const AttributeSpec kPanel2[] = {{L"size", Type::Number, 1, 200},
                                 {L"offset-x", Type::Number, -500, 500},
                                 {L"offset-y", Type::Number, -500, 500},
                                 {L"layout", Type::Layout},
                                 {L"width", Type::Number, 0, 80},
                                 {L"height", Type::Number, 0, 80},
                                 {L"rotate", Type::Number, -180, 180},
                                 {L"rotate-x", Type::Number, -75, 75},
                                 {L"rotate-y", Type::Number, -75, 75},
                                 {L"perspective", Type::Number, 0, 3},
                                 {L"plane", Type::Plane},
                                 {L"reflection-plane", Type::Lie},
                                 {L"delay", Type::Number, 0, 60},
                                 {L"blend", Type::Blend},
                                 {L"resize", Type::Resize, 0, 0, false},
                                 // What the theme page calls the panel among a component's others.
                                 {L"label", Type::Label, 0, 0, false}};
const AttributeSpec kBackdrop2[] = {{L"blur", Type::Number, 0, 2}};
// How a line or an inline element is turned, scaled and moved, and where a free panel puts it.
const AttributeSpec kTransform[] = {{L"rotate", Type::Number, -3600, 3600}, {L"scale", Type::Number, 0, 20},
                                    {L"dx", Type::Number, -40, 40},         {L"dy", Type::Number, -40, 40},
                                    {L"origin", Type::Anchor},              {L"x", Type::Number, -100, 100},
                                    {L"y", Type::Number, -100, 100}};
// Format 2's own elements.
const AttributeSpec kImage[] = {{L"src", Type::Asset},           {L"size", Type::Number, 0.05, 8},
                                {L"width", Type::Number, 0, 40},  {L"opacity", Type::Number, 0, 1},
                                {L"radius", Type::Number, 0, 4},  {L"space", Type::Number, 0, 4},
                                {L"fit", Type::Fit},              {L"mask", Type::Mask},
                                {L"segment", Type::Segment},      {L"loop", Type::Bool}};
const AttributeSpec kShapeElement[] = {
    {L"kind", Type::Figure},                  {L"width", Type::Number, 0.02, 40},
    {L"height", Type::Number, 0.02, 40},      {L"color", Type::Color},
    {L"opacity", Type::Number, 0, 1},         {L"stroke", Type::Color},
    {L"stroke-width", Type::Number, 0, 1},    {L"stroke-opacity", Type::Number, 0, 1},
    {L"radius", Type::Number, 0, 4},          {L"start", Type::Number, -3600, 3600},
    {L"sweep", Type::Number, -360, 360},      {L"thickness", Type::Number, 0.01, 4},
    {L"space", Type::Number, 0, 4},           {L"d", Type::Path},
    {L"viewbox", Type::ViewBox},              {L"dash", Type::Dash},
    {L"colors", Type::Stops},                 {L"angle", Type::Number, -360, 360}};
// A <chart>: its values and how they are drawn (skin::Text's chart).
const AttributeSpec kChart[] = {
    {L"values", Type::Series},                {L"kind", Type::Plot},
    {L"width", Type::Number, 0.1, 40},        {L"height", Type::Number, 0.05, 40},
    {L"min", Type::Number, -1e9, 1e9},        {L"max", Type::Number, -1e9, 1e9},
    {L"count", Type::Count, 1, (double)kMaxSeries}, {L"color", Type::Color},
    {L"opacity", Type::Number, 0, 1},         {L"colors", Type::Stops},
    {L"angle", Type::Number, -360, 360},      {L"stroke-width", Type::Number, 0, 1},
    {L"fill-opacity", Type::Number, 0, 1},    {L"gap", Type::Number, 0, 0.95},
    {L"radius", Type::Number, 0, 4},          {L"smooth", Type::Bool},
    {L"dash", Type::Dash},                    {L"space", Type::Number, 0, 4}};
// A <spectrum>'s own in format 2: its further modes, a row or a ring, the ring's inner circle and
// turning, the cells of `blocks`, the track under the bands, and one more way for its gradient.
const AttributeSpec kSpectrum2[] = {{L"mode", Type::RingMode},           {L"shape", Type::SpectrumShape},
                                    {L"inner", Type::Number, 0, 0.95},   {L"cells", Type::Count, 2, 64},
                                    {L"track-opacity", Type::Number, 0, 1}, {L"spin", Type::Number, -600, 600},
                                    {L"waves", Type::Count, 0, 32},       {L"drift", Type::Number, -600, 600},
                                    {L"gradient", Type::Gradient2}};
// A <slider>: a bar's look, its knob, and how far the wheel moves it.
const AttributeSpec kSlider[] = {{L"length", Type::Number, 0.2, 40},   {L"thickness", Type::Number, 0.02, 1},
                                 {L"radius", Type::Number, 0, 0.5},    {L"color", Type::Color},
                                 {L"opacity", Type::Number, 0, 1},     {L"track", Type::Color},
                                 {L"track-opacity", Type::Number, 0, 1}, {L"space", Type::Number, 0, 4},
                                 {L"thumb", Type::Number, 0, 2},       {L"step", Type::Number, 0.005, 0.5}};
const AttributeSpec kAnimate[] = {{L"attribute", Type::Name},      {L"from", Type::Values},
                                  {L"to", Type::Values},           {L"values", Type::Values},
                                  {L"duration", Type::Number, 0.01, 3600}, {L"delay", Type::Number, 0, 3600},
                                  {L"repeat", Type::Repeat},       {L"direction", Type::Playback},
                                  {L"easing", Type::Easing}};

template <size_t N>
const AttributeSpec *Among(const AttributeSpec (&specs)[N], const std::wstring &attribute) {
    for (const AttributeSpec &s : specs)
        if (attribute == s.name) return &s;
    return nullptr;
}

bool IsInlineElement(const std::wstring &element) {
    return element == L"text" || element == L"bar" || element == L"spectrum" || element == L"image" || element == L"shape" ||
           element == L"slider" || element == L"chart";
}

const AttributeSpec *Format2Spec(const std::wstring &element, const std::wstring &attribute) {
    if (element == L"animate") return Among(kAnimate, attribute);
    if (IsInlineElement(element) || element == L"line")
        if (const AttributeSpec *s = Among(kTransform, attribute)) return s;
    if (element == L"image") return Among(kImage, attribute);
    if (element == L"shape") return Among(kShapeElement, attribute);
    if (element == L"slider") return Among(kSlider, attribute);
    if (element == L"chart") return Among(kChart, attribute);
    if (element == L"spectrum")
        if (const AttributeSpec *s = Among(kSpectrum2, attribute)) return s;
    if (element == L"text")
        if (const AttributeSpec *s = Among(kText2, attribute)) return s;
    if (element == L"line")
        if (const AttributeSpec *s = Among(kLine2, attribute)) return s;
    if (element == L"panel")
        if (const AttributeSpec *s = Among(kPanel2, attribute)) return s;
    if (element == L"backdrop")
        if (const AttributeSpec *s = Among(kBackdrop2, attribute)) return s;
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

void ReadGlow(const Evaluated &attributes, Glow *glow) {
    for (const auto &[name, value] : attributes) {
        double v = 0;
        const bool number = ParseNumber(value, &v) && std::isfinite(v);
        if (name == L"strength" && number) glow->strength = (float)std::clamp(v, 0.0, 10.0);
        else if (name == L"radius" && number) glow->radius = (float)std::clamp(v, 0.02, 2.0);
        else if (name == L"softness" && number) glow->softness = (float)std::clamp(v, 0.0, 1.0);
        else if (name == L"spread" && number) glow->spread = (float)std::clamp(v, 0.0, 0.5);
        else if (name == L"whiten" && number) glow->whiten = (float)std::clamp(v, 0.0, 1.0);
        else if (name == L"tint" && (value == L"own" || value == L"color")) glow->own = value == L"own";
        else if (name == L"color") ParseRgba(value, &glow->color);
    }
}

bool operator==(const Glow &a, const Glow &b) {
    return a.strength == b.strength && a.radius == b.radius && a.softness == b.softness && a.spread == b.spread && a.whiten == b.whiten &&
           a.own == b.own && a.color == b.color;
}

void ReadBackdrop(const Evaluated &attributes, Panel *panel) {
    const xml::Element e = Format2Element(L"backdrop", attributes);
    Applied a(NoSkin(), NoValues(), e, L"");
    ReadBackdropOwn(a, panel);
}

const wchar_t *ElementOf(const Text &text) {
    return text.slider    ? L"slider"
           : text.bar      ? L"bar"
           : text.spectrum ? L"spectrum"
           : text.image    ? L"image"
           : text.chart    ? L"chart"
           : text.shape    ? L"shape"
                           : L"text";
}

float *NumberOf(Text &t, const std::wstring &a) {
    if (a == L"rotate") return &t.live.rotate;
    if (a == L"scale") return &t.live.scale;
    if (a == L"dx") return &t.live.dx;
    if (a == L"dy") return &t.live.dy;
    if (a == L"x") return &t.live.x;
    if (a == L"y") return &t.live.y;
    if (a == L"opacity") return &t.opacity;
    if (a == L"space") return &t.space;
    if (t.bar) {
        if (a == L"length") return &t.length;
        if (a == L"thickness") return &t.thickness;
        if (a == L"radius") return &t.radius;
        if (a == L"track-opacity") return &t.trackOpacity;
        if (a == L"thumb" && t.slider) return &t.thumb;
        if (a == L"value") return &t.fraction;
        return nullptr;
    }
    if (t.spectrum) {
        if (a == L"length") return &t.length;
        if (a == L"height") return &t.audio.height;
        if (a == L"idle-opacity") return &t.audio.idleOpacity;
        if (a == L"peak") return &t.audio.peak;
        return nullptr;
    }
    if (t.image) {
        if (a == L"size") return &t.size;
        if (a == L"width") return &t.length;
        if (a == L"radius") return &t.radius;
        return nullptr;
    }
    if (t.shape) {
        if (a == L"width") return &t.length;
        if (a == L"height") return &t.size;
        if (a == L"stroke-width") return &t.strokeWidth;
        if (a == L"stroke-opacity") return &t.strokeOpacity;
        if (a == L"radius") return &t.radius;
        if (a == L"start") return &t.start;
        if (a == L"sweep") return &t.sweep;
        if (a == L"thickness") return &t.thickness;
        if (a == L"angle") return &t.angle;
        return nullptr;
    }
    if (a == L"size") return &t.size;
    if (a == L"tracking") return &t.tracking;
    if (a == L"rise") return &t.rise;
    if (a == L"max") return &t.max;
    if (a == L"scroll-speed") return &t.speed;
    if (a == L"outline") return &t.outline;
    if (a == L"outline-opacity") return &t.outlineOpacity;
    if (a == L"glow") return &t.glow;
    if (a == L"glow-opacity") return &t.glowOpacity;
    return nullptr;
}

uint32_t *ColorOf(Text &t, const std::wstring &a) {
    if (t.spectrum || t.image) return nullptr;
    if (a == L"color") return &t.color;
    if (t.bar) return a == L"track" ? &t.track : nullptr;
    if (t.shape) return a == L"stroke" ? &t.stroke : nullptr;
    if (a == L"outline-color") return &t.outlineColor;
    if (a == L"glow-color") return &t.glowColor;
    return nullptr;
}

float *NumberOf(Line &l, const std::wstring &a) {
    if (a == L"gap") return &l.gap;
    if (a == L"opacity") return &l.opacity;
    if (a == L"rotate") return &l.live.rotate;
    if (a == L"scale") return &l.live.scale;
    if (a == L"dx") return &l.live.dx;
    if (a == L"dy") return &l.live.dy;
    if (a == L"x") return &l.live.x;
    if (a == L"y") return &l.live.y;
    return nullptr;
}

float *NumberOf(Panel &p, const std::wstring &element, const std::wstring &a) {
    if (element == L"backdrop") {
        if (a == L"opacity") return &p.backdrop;
        if (a == L"radius") return &p.backdropRadius;
        if (a == L"padding-x") return &p.backdropPaddingX;
        if (a == L"padding-y") return &p.backdropPaddingY;
        if (a == L"blur") return &p.glass;
        return nullptr;
    }
    if (a == L"size") return &p.size;
    if (a == L"margin") return &p.margin;
    if (a == L"offset-x") return &p.offsetX;
    if (a == L"offset-y") return &p.offsetY;
    if (a == L"opacity") return &p.opacity;
    if (a == L"width") return &p.width;
    if (a == L"height") return &p.height;
    return nullptr;
}

uint32_t *ColorOf(Panel &p, const std::wstring &element, const std::wstring &a) {
    return element == L"backdrop" && a == L"color" ? &p.backdropColor : nullptr;
}

int Animatable(const std::wstring &element, const std::wstring &attribute) {
    if (!TakesAttribute(element, attribute)) return 0;
    if (element == L"panel" || element == L"backdrop") {
        Panel p;
        return NumberOf(p, element, attribute) ? 1 : ColorOf(p, element, attribute) ? 2 : 0;
    }
    if (element == L"line") {
        Line l;
        return NumberOf(l, attribute) ? 1 : 0;
    }
    if (!IsInlineElement(element)) return 0;
    Text t;
    t.slider = element == L"slider";
    t.bar = element == L"bar" || t.slider;
    t.spectrum = element == L"spectrum";
    t.image = element == L"image";
    t.shape = element == L"shape";
    return NumberOf(t, attribute) ? 1 : ColorOf(t, attribute) ? 2 : 0;
}

bool NumberValue(const std::wstring &value, float *out) {
    double v = 0;
    if (!ParseNumber(value, &v) || std::fabs(v) > 1e6) return false;
    *out = (float)v;
    return true;
}

bool ColorValue(const std::wstring &value, uint32_t *out) { return ParseRgba(value, out); }

bool ReadAnimation(const std::wstring &element, const Evaluated &attributes, Animation *out) {
    std::map<std::wstring, std::wstring> a;
    for (const auto &[name, value] : attributes)
        if (IsAttributeValue(L"animate", name, value)) a[name] = value;
    Animation anim;
    anim.attribute = a[L"attribute"];
    const int kind = Animatable(element, anim.attribute);
    if (!kind) return false;
    auto usable = [&](const std::wstring &v) {
        float n = 0;
        uint32_t c = 0;
        return kind == 1 ? NumberValue(v, &n) : ColorValue(v, &c);
    };
    if (a.count(L"values")) {
        // "v1; v2; ...", spaces around each allowed
        const std::wstring &list = a[L"values"];
        for (size_t i = 0; i <= list.size() && anim.values.size() <= 64;) {
            size_t end = list.find(L';', i);
            if (end == std::wstring::npos) end = list.size();
            std::wstring item = list.substr(i, end - i);
            const size_t first = item.find_first_not_of(L' '), last = item.find_last_not_of(L' ');
            item = first == std::wstring::npos ? L"" : item.substr(first, last - first + 1);
            if (!usable(item)) return false;
            anim.values.push_back(item);
            i = end + 1;
        }
    } else {
        if (!a.count(L"from") || !a.count(L"to") || !usable(a[L"from"]) || !usable(a[L"to"])) return false;
        anim.values = {a[L"from"], a[L"to"]};
    }
    if (anim.values.size() < 2 || anim.values.size() > 64) return false;
    double v = 0;
    if (a.count(L"duration") && ParseNumber(a[L"duration"], &v)) anim.duration = (float)v;
    if (a.count(L"delay") && ParseNumber(a[L"delay"], &v)) anim.delay = (float)v;
    if (a.count(L"repeat")) anim.repeat = a[L"repeat"] == L"forever" ? 0 : (int)std::lround(std::wcstod(a[L"repeat"].c_str(), nullptr));
    anim.alternate = a[L"direction"] == L"alternate";
    const int easing = a.count(L"easing") ? IndexOf(kEasings, a[L"easing"]) : 1;
    anim.easing = easing < 0 ? Easing::Ease : (Easing)easing;
    *out = std::move(anim);
    return true;
}

namespace {

// Reads SVG path data: commands, each followed by its numbers (a command letter may be left out
// before more numbers of the same kind, a move's then being lines), spaces and commas between.
class PathReader {
public:
    explicit PathReader(const std::wstring &s) : s_(s) {}

    bool Read(std::vector<PathStep> *out) {
        wchar_t command = 0;
        Skip();
        while (i_ < s_.size()) {
            if (IsCommand(s_[i_])) command = s_[i_++];
            else if (!command || command == L'Z' || command == L'z') return false;
            else if (command == L'M') command = L'L';  // numbers after a move are lines
            else if (command == L'm') command = L'l';
            if (!Step(command, out)) return false;
            if (out->size() > 2048) return false;
            Skip();
        }
        return !out->empty() && out->front().kind == PathStep::Kind::Move;
    }

private:
    static bool IsCommand(wchar_t c) { return c < 128 && std::wcschr(L"MmLlHhVvCcSsQqTtAaZz", c) && c; }

    void Skip() {
        while (i_ < s_.size() && (s_[i_] == L' ' || s_[i_] == L',' || s_[i_] == L'\t' || s_[i_] == L'\n' || s_[i_] == L'\r')) ++i_;
    }

    bool Number(float *out) {
        Skip();
        const size_t start = i_;
        if (i_ < s_.size() && (s_[i_] == L'-' || s_[i_] == L'+')) ++i_;
        bool digits = false, dot = false;
        while (i_ < s_.size() && ((s_[i_] >= L'0' && s_[i_] <= L'9') || (s_[i_] == L'.' && !dot))) {
            dot = dot || s_[i_] == L'.';
            digits = digits || s_[i_] != L'.';
            ++i_;
        }
        if (digits && i_ < s_.size() && (s_[i_] == L'e' || s_[i_] == L'E')) {
            size_t j = i_ + 1;
            if (j < s_.size() && (s_[j] == L'-' || s_[j] == L'+')) ++j;
            if (j < s_.size() && s_[j] >= L'0' && s_[j] <= L'9') {
                i_ = j;
                while (i_ < s_.size() && s_[i_] >= L'0' && s_[i_] <= L'9') ++i_;
            }
        }
        if (!digits) return false;
        const double v = std::wcstod(s_.substr(start, i_ - start).c_str(), nullptr);
        if (!std::isfinite(v) || std::fabs(v) > 1e6) return false;
        *out = (float)v;
        return true;
    }

    bool Flag(bool *out) {
        Skip();
        if (i_ >= s_.size() || (s_[i_] != L'0' && s_[i_] != L'1')) return false;
        *out = s_[i_++] == L'1';
        return true;
    }

    void Cubic(std::vector<PathStep> *out, float x1, float y1, float x2, float y2, float x, float y) {
        PathStep p;
        p.kind = PathStep::Kind::Cubic;
        p.x[0] = x1, p.y[0] = y1, p.x[1] = x2, p.y[1] = y2, p.x[2] = x, p.y[2] = y;
        out->push_back(p);
        cx_ = x2, cy_ = y2, qx_ = x, qy_ = y, x_ = x, y_ = y;
    }

    void LineTo(std::vector<PathStep> *out, float x, float y) {
        PathStep p;
        p.kind = PathStep::Kind::Line;
        p.x[0] = x, p.y[0] = y;
        out->push_back(p);
        x_ = cx_ = qx_ = x, y_ = cy_ = qy_ = y;
    }

    // An elliptical arc from where the path is to (x, y), as cubic curves (SVG's endpoint form).
    void Arc(std::vector<PathStep> *out, float rx, float ry, float degrees, bool large, bool sweep, float x, float y) {
        const double pi = 3.14159265358979323846;
        const double x1 = x_, y1 = y_;
        rx = std::fabs(rx), ry = std::fabs(ry);
        if ((x1 == x && y1 == y)) return;
        if (rx == 0 || ry == 0) return LineTo(out, x, y);
        const double phi = degrees * pi / 180.0, c = std::cos(phi), s = std::sin(phi);
        const double dx = (x1 - x) / 2, dy = (y1 - y) / 2;
        const double xp = c * dx + s * dy, yp = -s * dx + c * dy;
        double lambda = (xp * xp) / ((double)rx * rx) + (yp * yp) / ((double)ry * ry);
        double rxd = rx, ryd = ry;
        if (lambda > 1) rxd *= std::sqrt(lambda), ryd *= std::sqrt(lambda);
        const double num = rxd * rxd * ryd * ryd - rxd * rxd * yp * yp - ryd * ryd * xp * xp;
        const double den = rxd * rxd * yp * yp + ryd * ryd * xp * xp;
        double k = den > 0 ? std::sqrt(std::max(0.0, num / den)) : 0.0;
        if (large == sweep) k = -k;
        const double cxp = k * rxd * yp / ryd, cyp = -k * ryd * xp / rxd;
        const double cx = c * cxp - s * cyp + (x1 + x) / 2, cy = s * cxp + c * cyp + (y1 + y) / 2;
        auto angle = [](double ux, double uy, double vx, double vy) {
            return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
        };
        const double t1 = angle(1, 0, (xp - cxp) / rxd, (yp - cyp) / ryd);
        double dt = angle((xp - cxp) / rxd, (yp - cyp) / ryd, (-xp - cxp) / rxd, (-yp - cyp) / ryd);
        if (!sweep && dt > 0) dt -= 2 * pi;
        else if (sweep && dt < 0) dt += 2 * pi;
        const int parts = (int)std::ceil(std::fabs(dt) / (pi / 2) - 1e-9);
        const double step = dt / std::max(1, parts), alpha = 4.0 / 3.0 * std::tan(step / 4);
        double t = t1;
        auto at = [&](double a, double *px, double *py, double *tx, double *ty) {
            const double ex = rxd * std::cos(a), ey = ryd * std::sin(a);
            *px = c * ex - s * ey + cx, *py = s * ex + c * ey + cy;
            const double dxa = -rxd * std::sin(a), dya = ryd * std::cos(a);
            *tx = c * dxa - s * dya, *ty = s * dxa + c * dya;
        };
        for (int n = 0; n < std::max(1, parts); ++n) {
            double ax, ay, atx, aty, bx, by, btx, bty;
            at(t, &ax, &ay, &atx, &aty);
            at(t + step, &bx, &by, &btx, &bty);
            const bool last = n + 1 == std::max(1, parts);
            Cubic(out, (float)(ax + alpha * atx), (float)(ay + alpha * aty), (float)(bx - alpha * btx), (float)(by - alpha * bty),
                  last ? x : (float)bx, last ? y : (float)by);
            t += step;
        }
    }

    bool Step(wchar_t command, std::vector<PathStep> *out) {
        const bool rel = command >= L'a';
        const float ox = rel ? x_ : 0.0f, oy = rel ? y_ : 0.0f;
        float a[7]{};
        auto numbers = [&](int n) {
            for (int k = 0; k < n; ++k)
                if (!Number(&a[k])) return false;
            return true;
        };
        switch (command) {
        case L'M':
        case L'm': {
            if (!numbers(2)) return false;
            PathStep p;
            p.kind = PathStep::Kind::Move;
            p.x[0] = a[0] + ox, p.y[0] = a[1] + oy;
            out->push_back(p);
            x_ = cx_ = qx_ = sx_ = p.x[0], y_ = cy_ = qy_ = sy_ = p.y[0];
            return true;
        }
        case L'L':
        case L'l':
            if (!numbers(2)) return false;
            LineTo(out, a[0] + ox, a[1] + oy);
            return true;
        case L'H':
        case L'h':
            if (!numbers(1)) return false;
            LineTo(out, a[0] + ox, y_);
            return true;
        case L'V':
        case L'v':
            if (!numbers(1)) return false;
            LineTo(out, x_, a[0] + oy);
            return true;
        case L'C':
        case L'c':
            if (!numbers(6)) return false;
            Cubic(out, a[0] + ox, a[1] + oy, a[2] + ox, a[3] + oy, a[4] + ox, a[5] + oy);
            return true;
        case L'S':
        case L's': {
            if (!numbers(4)) return false;
            // The first control point mirrors the last curve's second.
            const float x1 = 2 * x_ - cx_, y1 = 2 * y_ - cy_;
            Cubic(out, x1, y1, a[0] + ox, a[1] + oy, a[2] + ox, a[3] + oy);
            return true;
        }
        case L'Q':
        case L'q':
        case L'T':
        case L't': {
            float qx, qy, x, y;
            if (command == L'Q' || command == L'q') {
                if (!numbers(4)) return false;
                qx = a[0] + ox, qy = a[1] + oy, x = a[2] + ox, y = a[3] + oy;
            } else {
                if (!numbers(2)) return false;
                qx = 2 * x_ - qx_, qy = 2 * y_ - qy_, x = a[0] + ox, y = a[1] + oy;
            }
            // A quadratic curve as the cubic that draws it.
            const float x0 = x_, y0 = y_;
            Cubic(out, x0 + 2.0f / 3 * (qx - x0), y0 + 2.0f / 3 * (qy - y0), x + 2.0f / 3 * (qx - x), y + 2.0f / 3 * (qy - y), x, y);
            qx_ = qx, qy_ = qy;
            return true;
        }
        case L'A':
        case L'a': {
            bool large = false, sweep = false;
            if (!Number(&a[0]) || !Number(&a[1]) || !Number(&a[2]) || !Flag(&large) || !Flag(&sweep) || !Number(&a[3]) ||
                !Number(&a[4]))
                return false;
            Arc(out, a[0], a[1], a[2], large, sweep, a[3] + ox, a[4] + oy);
            return true;
        }
        case L'Z':
        case L'z': {
            PathStep p;
            p.kind = PathStep::Kind::Close;
            out->push_back(p);
            x_ = cx_ = qx_ = sx_, y_ = cy_ = qy_ = sy_;
            return true;
        }
        }
        return false;
    }

    const std::wstring &s_;
    size_t i_ = 0;
    float x_ = 0, y_ = 0;    // where the path is
    float sx_ = 0, sy_ = 0;  // where its figure started
    float cx_ = 0, cy_ = 0;  // the last cubic's second control point
    float qx_ = 0, qy_ = 0;  // the last quadratic's control point
};

}  // namespace

bool ParsePath(const std::wstring &data, std::vector<PathStep> *out) {
    out->clear();
    if (data.size() > 8192) return false;
    return PathReader(data).Read(out);
}

bool ParseNumbers(const std::wstring &text, std::vector<float> *out, size_t most) {
    out->clear();
    const wchar_t *p = text.c_str();
    while (true) {
        while (*p == L' ' || *p == L'\t' || *p == L'\r' || *p == L'\n' || *p == L',') ++p;
        if (!*p) return true;
        wchar_t *end = nullptr;
        const double v = std::wcstod(p, &end);
        if (end == p || !std::isfinite(v) || std::fabs(v) > 1e7 || out->size() >= most) return false;
        out->push_back((float)v);
        p = end;
    }
}

bool ParseSvgTransform(const std::wstring &text, float out[6]) {
    // Each function multiplies onto what came before it, so the first written applies last.
    double m[6] = {1, 0, 0, 1, 0, 0};
    auto times = [&](const double n[6]) {
        const double r[6] = {m[0] * n[0] + m[2] * n[1], m[1] * n[0] + m[3] * n[1], m[0] * n[2] + m[2] * n[3],
                             m[1] * n[2] + m[3] * n[3], m[0] * n[4] + m[2] * n[5] + m[4], m[1] * n[4] + m[3] * n[5] + m[5]};
        std::copy(r, r + 6, m);
    };
    size_t i = 0;
    int functions = 0;
    while (true) {
        while (i < text.size() && (iswspace(text[i]) || text[i] == L',')) ++i;
        if (i >= text.size()) break;
        size_t name = i;
        while (i < text.size() && iswalpha(text[i])) ++i;
        const std::wstring fn = text.substr(name, i - name);
        while (i < text.size() && iswspace(text[i])) ++i;
        if (fn.empty() || i >= text.size() || text[i] != L'(' || ++functions > 32) return false;
        const size_t close = text.find(L')', i);
        if (close == std::wstring::npos) return false;
        std::vector<float> a;
        if (!ParseNumbers(text.substr(i + 1, close - i - 1), &a, 6)) return false;
        i = close + 1;
        const double pi = 3.14159265358979323846;
        if (fn == L"matrix" && a.size() == 6) {
            const double n[6] = {a[0], a[1], a[2], a[3], a[4], a[5]};
            times(n);
        } else if (fn == L"translate" && (a.size() == 1 || a.size() == 2)) {
            const double n[6] = {1, 0, 0, 1, a[0], a.size() == 2 ? a[1] : 0.0};
            times(n);
        } else if (fn == L"scale" && (a.size() == 1 || a.size() == 2)) {
            const double n[6] = {a[0], 0, 0, a.size() == 2 ? a[1] : a[0], 0, 0};
            times(n);
        } else if (fn == L"rotate" && (a.size() == 1 || a.size() == 3)) {
            const double r = a[0] * pi / 180.0, c = std::cos(r), s = std::sin(r);
            const double cx = a.size() == 3 ? a[1] : 0.0, cy = a.size() == 3 ? a[2] : 0.0;
            const double to[6] = {1, 0, 0, 1, cx, cy}, turn[6] = {c, s, -s, c, 0, 0}, back[6] = {1, 0, 0, 1, -cx, -cy};
            times(to);
            times(turn);
            times(back);
        } else if (fn == L"skewX" && a.size() == 1) {
            const double n[6] = {1, 0, std::tan(a[0] * pi / 180.0), 1, 0, 0};
            times(n);
        } else if (fn == L"skewY" && a.size() == 1) {
            const double n[6] = {1, std::tan(a[0] * pi / 180.0), 0, 1, 0, 0};
            times(n);
        } else {
            return false;
        }
    }
    for (int k = 0; k < 6; ++k) out[k] = (float)m[k];
    return true;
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
            at > 100)
            return false;
        // Compared as they are kept: a place given twice, where one colour ends and the next begins, is
        // the same place both times.
        s.at = (float)(at / 100.0);
        if (!stops.empty() && s.at < stops.back().at) return false;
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
        if (reads.machine || reads.restart || reads.uptime) found.insert(data::Source::Machine);
        if (reads.network) found.insert(data::Source::Network);
        if (reads.keyboard) found.insert(data::Source::Keyboard);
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
    case SettingKind::Picture: return value.empty() || files::IsFileId(value);
    }
    return false;
}

std::wstring ValueOf(const Setting &setting, const Values &values) {
    const auto it = values.find(setting.id);
    return it != values.end() && IsValue(setting, it->second) ? it->second : setting.fallback;
}

std::wstring ValueOf(const Skin &skin, const Setting &setting, const Values &values) {
    if (!skin.format2 || setting.follows.empty()) return ValueOf(setting, values);
    const alc::Setting *own = skin.format2->FindSetting(setting.id);
    if (!own) return ValueOf(setting, values);
    std::wstring v = alc::EffectiveText(*skin.format2, values, *own);
    // A switch as the settings app shows it.
    if (setting.kind == SettingKind::Toggle) v = v == L"true" || v == L"on" ? L"on" : L"off";
    return v;
}

std::vector<Part> Parts(const Skin &skin) {
    std::vector<Part> parts;
    if (skin.format2) {
        // Where each panel is and how large, which a user can always set (alc::IsPlacement);
        // everything else is the component's to offer as settings.
        const std::vector<alc::PanelInfo> &panels = skin.format2->panels;
        for (size_t i = 0; i < panels.size(); ++i) {
            const std::wstring pk = L"p" + std::to_wstring(i + 1);
            Part part{pk, !panels[i].label.empty() ? panels[i].label : panels.size() == 1 ? L"整体" : Format(L"面板 %zu", i + 1), {}};
            auto offer = [&](const Offer &o) {
                if (std::wstring(o.element) != L"panel" || !alc::IsPlacement(*skin.format2, pk + L"." + o.attribute)) return;
                Adjustment a;
                a.key = pk + L"." + o.attribute;
                a.label = o.label;
                a.detail = o.detail;
                a.control = o.control;
                a.min = o.min;
                a.max = o.max;
                a.step = o.step;
                a.options = OptionsOf(o.attribute);
                part.adjustments.push_back(std::move(a));
            };
            for (const Offer &o : kOffers) {
                const Offer *large = std::find_if(std::begin(kLargeOffers), std::end(kLargeOffers), [&](const Offer &l) {
                    return std::wstring(o.element) == l.element && std::wstring(o.attribute) == l.attribute;
                });
                offer(large != std::end(kLargeOffers) ? *large : o);
            }
            for (const Offer &o : kBoxOffers) offer(o);
            parts.push_back(std::move(part));
        }
        return parts;
    }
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
    if (skin.format2) {
        std::wstring attribute;
        size_t panel = 0;
        if (!alc::IsPlacement(*skin.format2, adjustment.key, &panel, &attribute)) return L"";
        if (const auto set = values.find(adjustment.key); set != values.end() && IsAttributeValue(L"panel", attribute, set->second))
            return set->second;
        const Sampled now;
        const std::map<std::wstring, std::wstring> authored = alc::Instance(skin.format2, values).Authored(now.moment);
        if (const auto it = authored.find(adjustment.key); it != authored.end()) return it->second;
        // A panel not drawn now (a text with no words yet): as its markup writes it, where it does.
        const std::map<std::wstring, std::wstring> &written = skin.format2->panels[panel].written;
        if (const auto it = written.find(attribute); it != written.end() && IsAttributeValue(L"panel", attribute, it->second))
            return it->second;
        const Offer *offer = OfferFor(L"panel", attribute);
        if (!offer)
            for (const Offer &o : kBoxOffers)
                if (attribute == o.attribute) offer = &o;
        return offer ? offer->fallback : L"";
    }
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

std::vector<PresetField> PresetFields(const std::wstring &preset) {
    std::vector<PresetField> out;
    auto add = [&](const Offer &o, const std::wstring &id) {
        PresetField f;
        f.id = id;
        f.label = o.label;
        f.detail = o.detail;
        f.fallback = o.fallback;
        f.control = o.control;
        f.min = o.min;
        f.max = o.max;
        f.step = o.step;
        f.options = OptionsOf(o.attribute);
        out.push_back(std::move(f));
    };
    if (preset == L"animation") {
        add(*OfferFor(L"panel", L"enter"), L"effect");
        add(*OfferFor(L"panel", L"enter-delay"), L"delay");
        add(*OfferFor(L"panel", L"enter-duration"), L"duration");
    } else if (preset == L"shadow" || preset == L"backdrop") {
        for (const Offer &o : kOffers) {
            if (preset != o.element) continue;
            std::wstring id = o.attribute;
            std::replace(id.begin(), id.end(), L'-', L'_');
            add(o, id);
        }
        if (preset == L"backdrop") {
            add(kBackdropBlur, L"blur");
            return BackdropFields(std::move(out));
        }
    } else if (preset == L"reflection") {
        for (const Offer &o : kReflectionOffers) {
            add(o, o.attribute);
            if (out.back().id == L"perspective") out.back().unit = L"percent", out.back().zeroNone = true;
            if (out.back().id == L"skew") out.back().unit = L"degrees";
        }
    } else if (preset == L"glow") {
        for (const Offer &o : kGlowOffers) add(o, o.attribute);
        for (PresetField &f : out) {
            if (f.id == L"strength") f.zeroNone = true;
            if (f.id == L"radius" || f.id == L"spread") f.unit = L"em", f.zeroNone = f.id == L"spread";
            if (f.id == L"softness" || f.id == L"whiten") f.unit = L"percent", f.zeroNone = f.id == L"whiten";
            if (f.id == L"tint") f.options = {{L"own", L"自身颜色"}, {L"color", L"指定颜色"}};
            if (f.id == L"color") f.parent = L"tint", f.option = L"color";
        }
    } else if (preset == L"texteffects") {
        for (const Offer &o : kTextEffectOffers) {
            std::wstring id = o.attribute;
            std::replace(id.begin(), id.end(), L'-', L'_');
            add(o, id);
            // Widths in em, None while there is none; opacities as percentages.
            const bool width = id == L"outline" || id == L"glow";
            out.back().unit = width ? L"em" : o.control == Control::Slider ? L"percent" : L"";
            out.back().zeroNone = width;
        }
        PresetField gradient;
        gradient.id = L"gradient", gradient.label = L"渐变", gradient.detail = L"以渐变代替文字的颜色。", gradient.fallback = L"false";
        gradient.control = Control::Toggle;
        PresetField colors;
        colors.id = L"gradient_colors", colors.label = L"渐变颜色", colors.detail = L"渐变的各个颜色及其位置。";
        colors.fallback = L"#8FD3FF 0%, #C6B9FF 50%, #F3A6FF 100%";
        colors.control = Control::Colors, colors.parent = L"gradient";
        PresetField angle;
        angle.id = L"gradient_angle", angle.label = L"渐变角度", angle.detail = L"0 度自下而上，90 度自左向右。", angle.fallback = L"90";
        angle.min = 0, angle.max = 360, angle.step = 1, angle.unit = L"degrees", angle.parent = L"gradient";
        PresetField span;
        span.id = L"gradient_span", span.label = L"渐变范围", span.detail = L"每段文字各用一条渐变，或整个组件共用一条。", span.fallback = L"text";
        span.control = Control::Choice, span.parent = L"gradient";
        span.options = {{L"text", L"每段文字"}, {L"panel", L"整个组件"}};
        out.insert(out.end(), {gradient, colors, angle, span});
    } else if (preset == L"textstyle") {
        return TextStyleFields();
    } else if (preset == L"blend") {
        PresetField mode;
        mode.id = L"mode", mode.label = L"混合模式", mode.fallback = L"normal", mode.control = Control::Choice;
        mode.detail = L"整个组件与下方画面混合的方式。叠加、柔光、滤色适合浅色文字，正片叠底适合深色文字，差值使文字与画面反色。";
        mode.options = {{L"normal", L"正常"}, {L"overlay", L"叠加"}, {L"soft-light", L"柔光（混合）"}, {L"screen", L"滤色"}, {L"multiply", L"正片叠底"}, {L"difference", L"差值"}};
        out.push_back(mode);
    } else if (preset == L"datetime") {
        PresetField format;
        format.id = L"format", format.label = L"日期格式", format.fallback = L"auto", format.control = Control::Choice;
        format.options = {{L"auto", L"跟随时钟设置"}, {L"MM.dd", L"12.07"}, {L"M/d", L"12/7"}, {L"yyyy.MM.dd", L"2026.12.07"}, {L"EEEE", L"星期"}, {L"MMMM", L"月份"}, {L"custom", L"自定义"}};
        PresetField pattern;
        pattern.id = L"pattern", pattern.label = L"自定义格式", pattern.fallback = L"MM.dd EEE", pattern.control = Control::Text;
        pattern.detail = L"yyyy 年，MM 月，MMMM 月份名称，dd 日，EEEE 星期；单引号中的文字原样显示。";
        pattern.parent = L"format", pattern.option = L"custom";
        PresetField language;
        language.id = L"language", language.label = L"语言", language.fallback = L"auto", language.control = Control::Choice;
        language.options = {{L"auto", L"跟随时钟设置"}, {L"en", L"English"}, {L"zh-Hans", L"简体中文"}, {L"zh-Hant", L"繁體中文"}, {L"ja", L"日本語"}};
        out.insert(out.end(), {format, pattern, language});
    }
    return out;
}

bool IsReflectionValue(const std::wstring &attribute, const std::wstring &value) {
    Reflection r;
    return SetReflection(&r, attribute, value);
}

bool SetReflection(Reflection *r, const std::wstring &attribute, const std::wstring &value) {
    if (attribute == L"edge") {
        const Edge edge = value == L"none"     ? Edge::None
                          : value == L"bottom" ? Edge::Bottom
                          : value == L"top"    ? Edge::Top
                          : value == L"left"   ? Edge::Left
                          : value == L"right"  ? Edge::Right
                                               : (Edge)-1;
        if (edge == (Edge)-1) return false;
        r->edge = edge;
        return true;
    }
    if (attribute == L"turn") {
        const bool on = value == L"true" || value == L"on";
        if (!on && value != L"false" && value != L"off") return false;
        r->turn = on;
        return true;
    }
    const Offer *offer = ReflectionOffer(attribute);
    double v = 0;
    if (!offer || offer->control != Control::Slider || !ParseNumber(value, &v) || v < offer->min || v > offer->max) return false;
    float *field = attribute == L"opacity"       ? &r->opacity
                   : attribute == L"length"      ? &r->length
                   : attribute == L"gap"         ? &r->gap
                   : attribute == L"angle"       ? &r->angle
                   : attribute == L"perspective" ? &r->perspective
                   : attribute == L"skew"        ? &r->skew
                                                 : &r->blur;
    *field = (float)v;
    return true;
}

bool Accepts(const Skin &skin, const std::wstring &key, const std::wstring &value) {
    // A format 2 component takes values for its settings, and where its panels are and how large.
    if (skin.format2) {
        if (const alc::Setting *setting = skin.format2->FindSetting(key)) return alc::IsValue(*setting, value);
        std::wstring attribute;
        return alc::IsPlacement(*skin.format2, key, nullptr, &attribute) && IsAttributeValue(L"panel", attribute, value);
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
        b.group = a.group;
        b.parent = a.parent;
        b.follows = a.follows;
        b.whileOff = a.whileOff;
        b.whileOption = a.whileOption;
        b.unit = a.unit;
        b.zeroNone = a.zeroNone;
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
            // Options from the store follow, as the store is now: the person picks one of the lists
            // they keep on the Feed page.
            if (!a.from.empty())
                if (const std::shared_ptr<const expr::Value> store = PreviewStore(folder))
                    for (const alc::Option &o : alc::OptionsFrom(a, *store)) b.options.push_back({o.value, o.label});
            break;
        case alc::SettingKind::Color: b.kind = SettingKind::Color; break;
        case alc::SettingKind::Font: b.kind = SettingKind::Font; break;
        case alc::SettingKind::Date: b.kind = SettingKind::Date; break;
        case alc::SettingKind::Colors: b.kind = SettingKind::Colors; break;
        case alc::SettingKind::Picture: b.kind = SettingKind::Picture; break;
        case alc::SettingKind::Text:
        case alc::SettingKind::Place: b.kind = SettingKind::Text; break;
        }
        s.settings.push_back(std::move(b));
    }
    s.format2 = std::move(component);
    s.folder = folder;
    return s;
}

void UsePreviewStores(std::function<std::shared_ptr<const expr::Value>(const std::wstring &folder)> source) {
    std::lock_guard<std::mutex> hold(g_storesLock);
    g_stores = std::move(source);
}

bool Parse(std::string_view utf8, Skin *skin, std::wstring *error, bool *unknown) {
    Skin parsed;
    if (!xml::Parse(utf8, &parsed.document, error)) return false;
    Checker checker(&parsed);
    if (!checker.Run()) {
        if (error) *error = checker.error();
        if (unknown) *unknown = checker.unknown();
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

namespace {

// A format 2 component evaluated once, at `now`: with its images, and with its own data where it
// reads it, as previews show them.
Resolved Previewed(const Skin &skin, const Values &values, Sampled &now) {
    const PreviewPlacement placed = PlaceForPreview(skin, values);
    now.moment.store = placed.store.get();
    if (placed.pictures) now.moment.pictures = placed.pictures.get();
    now.moment.samples = placed.samples;
    Resolved out = placed.instance->Render(now.moment);
    out.images = placed.images;
    return out;
}

}  // namespace

PreviewPlacement PlaceForPreview(const Skin &skin, const Values &values) {
    PreviewPlacement out;
    if (!skin.format2) return out;
    out.images = skin.folder.empty() ? nullptr : alc::FolderImages(skin.folder);
    out.instance = std::make_shared<const alc::Instance>(skin.format2, values, out.images);
    // The component's own data, as the service keeps it, where the settings app gives it.
    out.store = !out.instance->reads().store ? nullptr
                : skin.sampled               ? std::make_shared<const expr::Value>(alc::SampleStore(skin.format2->feed))
                                             : PreviewStore(skin.folder);
    // The pictures its <picture> settings name, read from the library as the lock screen reads them;
    // where the skin shows samples, the sample for one with none chosen.
    auto pictures = std::make_shared<std::map<std::wstring, data::Picture>>();
    for (const std::wstring &id : out.instance->pictures()) {
        data::Picture p;
        if (PreviewPicture(id, &p)) (*pictures)[alc::PictureValue(id)] = std::move(p);
    }
    if (skin.samples && out.instance->unchosen()) (*pictures)[alc::kSamplePicture] = data::SamplePhoto();
    if (!pictures->empty()) out.pictures = std::move(pictures);
    out.samples = skin.samples;
    return out;
}

Resolved Resolve(const Skin &skin, const Values &values, const ClockStyle &style, const RegionalFormat &format) {
    if (!skin.format2) return Resolve(skin, values);
    // Its words are written when it is evaluated, not where it is drawn: in the clock settings'
    // style and language from the start, as the logon screen's SkinView evaluates it.
    Sampled now(style, FormatFor(format, style.locale));
    return Previewed(skin, values, now);
}

Resolved Resolve(const Skin &skin, const Values &values, const ClockStyle &style, const RegionalFormat &format,
                 const data::Snapshot &data, const std::wstring &user) {
    if (!skin.format2) return Resolve(skin, values);
    Sampled now(style, FormatFor(format, style.locale), &data, user);
    return Previewed(skin, values, now);
}

Resolved Resolve(const Skin &skin, const Values &values) {
    if (skin.format2) {
        // Evaluated once, now, as on a lock screen with the battery and music previews show.
        Sampled now;
        return Previewed(skin, values, now);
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
           a.gradient == b.gradient && a.flow == b.flow && a.idleOpacity == b.idleOpacity && a.peak == b.peak &&
           a.inner == b.inner && a.ring == b.ring && a.cells == b.cells && a.track == b.track && a.spin == b.spin &&
           a.waves == b.waves && a.drift == b.drift;
}

bool Same(const std::vector<Stop> &a, const std::vector<Stop> &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].at != b[i].at || a[i].color != b[i].color) return false;
    return true;
}

bool Same(const Live &a, const Live &b) {
    if (a.motions.size() != b.motions.size() || a.animations.size() != b.animations.size()) return false;
    for (size_t i = 0; i < a.motions.size(); ++i) {
        const Motion &x = a.motions[i], &y = b.motions[i];
        if (x.attribute != y.attribute || x.spring != y.spring || x.seconds != y.seconds || x.stiffness != y.stiffness ||
            x.damping != y.damping)
            return false;
    }
    for (size_t i = 0; i < a.animations.size(); ++i) {
        const Animation &x = a.animations[i], &y = b.animations[i];
        if (x.attribute != y.attribute || x.values != y.values || x.duration != y.duration || x.delay != y.delay ||
            x.repeat != y.repeat || x.alternate != y.alternate || x.easing != y.easing)
            return false;
    }
    return a.key == b.key && a.rotate == b.rotate && a.scale == b.scale && a.dx == b.dx && a.dy == b.dy &&
           a.origin == b.origin && a.x == b.x && a.y == b.y && a.fade == b.fade && a.in.kind == b.in.kind &&
           a.in.duration == b.in.duration && a.in.delay == b.in.delay && a.out.kind == b.out.kind &&
           a.out.duration == b.out.duration && a.out.delay == b.out.delay && a.leaving == b.leaving;
}

bool SameFormat2(const Text &a, const Text &b) {
    return a.fit == b.fit && a.ellipse == b.ellipse && a.segment == b.segment && a.loop == b.loop && a.path == b.path &&
           std::equal(a.viewbox, a.viewbox + 4, b.viewbox) &&
           a.dash == b.dash && Same(a.fill, b.fill) && a.angle == b.angle && a.lines == b.lines && a.scroll == b.scroll &&
           a.speed == b.speed && a.outline == b.outline && a.outlineOpacity == b.outlineOpacity &&
           a.outlineColor == b.outlineColor && a.glow == b.glow && a.glowOpacity == b.glowOpacity &&
           a.glowColor == b.glowColor && a.counts == b.counts && a.number == b.number && a.decimals == b.decimals &&
           a.thickness == b.thickness && Same(a.live, b.live) && a.button == b.button && a.chart == b.chart && a.plot == b.plot &&
           a.series == b.series && a.low == b.low && a.high == b.high && a.slots == b.slots && a.gap == b.gap &&
           a.fillOpacity == b.fillOpacity && a.smooth == b.smooth;
}

bool Same(const Text &a, const Text &b) {
    return SameFormat2(a, b) && a.name == b.name && Same(a.when, b.when) && a.shown == b.shown && a.value == b.value && a.font == b.font &&
           a.size == b.size && a.weight == b.weight && a.italic == b.italic && a.color == b.color &&
           a.opacity == b.opacity && a.tracking == b.tracking && a.space == b.space && a.textCase == b.textCase &&
           a.hang == b.hang && a.rise == b.rise && a.max == b.max && a.tabular == b.tabular && a.bar == b.bar &&
           a.length == b.length && a.thickness == b.thickness && a.radius == b.radius && a.track == b.track &&
           a.trackOpacity == b.trackOpacity && a.spectrum == b.spectrum && (!a.spectrum || Same(a.audio, b.audio)) &&
           a.literal == b.literal && a.fraction == b.fraction && a.strike == b.strike && a.image == b.image &&
           a.shape == b.shape && a.figure == b.figure && a.stroke == b.stroke && a.strokeWidth == b.strokeWidth &&
           a.strokeOpacity == b.strokeOpacity && a.start == b.start && a.sweep == b.sweep && a.slider == b.slider &&
           a.thumb == b.thumb;
}

bool Same(const Panel &a, const Panel &b) {
    if (a.lines.size() != b.lines.size() || a.shadows.size() != b.shadows.size() || a.glows != b.glows) return false;
    for (size_t l = 0; l < a.lines.size(); ++l) {
        const Line &x = a.lines[l], &y = b.lines[l];
        if (x.gap != y.gap || !Same(x.when, y.when) || x.shown != y.shown || x.texts.size() != y.texts.size() ||
            x.opacity != y.opacity || x.wraps != y.wraps || !Same(x.live, y.live) || x.button != y.button)
            return false;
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
           a.enter == b.enter && a.enterDelay == b.enterDelay && a.enterDuration == b.enterDuration && a.free == b.free &&
           a.width == b.width && a.height == b.height && a.rotate == b.rotate && a.rotateX == b.rotateX && a.rotateY == b.rotateY &&
           a.perspective == b.perspective && a.plane == b.plane && a.delay == b.delay && a.glass == b.glass &&
           a.blend == b.blend && Same(a.live, b.live) &&
           a.part == b.part && a.reflection == b.reflection && (a.root == b.root || (a.root && b.root && *a.root == *b.root));
}

bool Same(const css::Animation &a, const css::Animation &b) {
    return a.name == b.name && a.duration == b.duration && a.delay == b.delay && a.timing == b.timing && a.iterations == b.iterations &&
           a.direction == b.direction && a.fill == b.fill && a.paused == b.paused;
}

}  // namespace

bool operator==(const SvgShape &a, const SvgShape &b) {
    return a.kind == b.kind && a.d == b.d && std::equal(a.a, a.a + 6, b.a) && a.points == b.points &&
           std::equal(a.transform, a.transform + 6, b.transform) && a.pathLength == b.pathLength && a.style == b.style &&
           a.children == b.children;
}

bool operator==(const SvgGradient &a, const SvgGradient &b) {
    return a.id == b.id && a.radial == b.radial && a.userSpace == b.userSpace && a.x1 == b.x1 && a.y1 == b.y1 && a.x2 == b.x2 &&
           a.y2 == b.y2 && a.cx == b.cx && a.cy == b.cy && a.r == b.r && a.fx == b.fx && a.fy == b.fy && a.stops == b.stops;
}

bool operator==(const Svg &a, const Svg &b) {
    return std::equal(a.viewBox, a.viewBox + 4, b.viewBox) && a.shapes == b.shapes && a.gradients == b.gradients;
}

namespace {

// `a` and `b` the same, the boxes `apart` keys compared but for how they are turned and faded, and so
// the words and breaks straight in them, which carry their style (`within`).
bool SameBox(const Box &a, const Box &b, const std::set<std::wstring> *apart, bool within = false) {
    if (a.kind != b.kind || a.tag != b.tag || a.text != b.text || a.fraction != b.fraction || a.behind != b.behind || a.mirrors != b.mirrors || a.button != b.button ||
        a.pointer != b.pointer || a.counts != b.counts || a.number != b.number || a.decimals != b.decimals || a.children.size() != b.children.size())
        return false;
    if (a.item.has_value() != b.item.has_value() || (a.item && !Same(*a.item, *b.item))) return false;
    if (a.svg != b.svg && (!a.svg || !b.svg || !(*a.svg == *b.svg))) return false;
    if (a.letters != b.letters && (!a.letters || !b.letters || !(*a.letters == *b.letters))) return false;
    if (!Same(a.live, b.live) || a.animations.size() != b.animations.size() || a.glows != b.glows) return false;
    for (size_t i = 0; i < a.animations.size(); ++i) {
        const BoxAnimation &x = a.animations[i], &y = b.animations[i];
        if (!Same(x.animation, y.animation) || x.properties != y.properties || x.frames.size() != y.frames.size()) return false;
        for (size_t k = 0; k < x.frames.size(); ++k)
            if (x.frames[k].offset != y.frames[k].offset || !(x.frames[k].timing == y.frames[k].timing) || x.frames[k].style != y.frames[k].style)
                return false;
    }
    if (!apart) return a.style == b.style && a.children == b.children;
    const bool loose = a.kind == Box::Kind::Element ? apart->count(a.live.key) > 0 : within;
    if (loose) {
        css::Style x = a.style, y = b.style;
        for (css::Style *s : {&x, &y}) {
            s->transform.clear();
            s->translate.reset();
            s->rotate.reset();
            s->scale.reset();
            s->originX = s->originY = css::Length::Pct(50);
            s->opacity = 1.0f;
        }
        if (x != y) return false;
    } else if (a.style != b.style) {
        return false;
    }
    for (size_t i = 0; i < a.children.size(); ++i)
        if (!SameBox(a.children[i], b.children[i], apart, a.kind == Box::Kind::Element && loose)) return false;
    return true;
}

}  // namespace

bool operator==(const Box &a, const Box &b) { return SameBox(a, b, nullptr); }

bool SameBoxesApart(const Box &a, const Box &b, const std::set<std::wstring> &apart) { return SameBox(a, b, &apart); }

bool SamePanel(const Panel &a, const Panel &b) { return Same(a, b); }

bool Call::operator==(const Call &o) const {
    return function == o.function && script == o.script && args.size() == o.args.size() &&
           std::equal(args.begin(), args.end(), o.args.begin(), [](const expr::Value &x, const expr::Value &y) { return expr::Equal(x, y); });
}

bool operator==(const Resolved &a, const Resolved &b) {
    if (a.panels.size() != b.panels.size()) return false;
    for (size_t p = 0; p < a.panels.size(); ++p)
        if (!Same(a.panels[p], b.panels[p])) return false;
    return std::equal(a.buttons.begin(), a.buttons.end(), b.buttons.begin(), b.buttons.end(), [](const Button &x, const Button &y) {
        return x.key == y.key && x.action == y.action && x.longpress == y.longpress && x.wheelUp == y.wheelUp &&
               x.wheelDown == y.wheelDown && x.binds == y.binds && x.step == y.step && x.sound == y.sound && x.callPress == y.callPress &&
               x.callLongpress == y.callLongpress && x.callWheelUp == y.callWheelUp && x.callWheelDown == y.callWheelDown &&
               x.pointerDown == y.pointerDown && x.pointerUp == y.pointerUp && x.pointerEnter == y.pointerEnter &&
               x.pointerLeave == y.pointerLeave && x.callPointerDown == y.callPointerDown && x.callPointerUp == y.callPointerUp &&
               x.callPointerEnter == y.callPointerEnter && x.callPointerLeave == y.callPointerLeave && x.presses == y.presses;
    }) && a.sounds == b.sounds &&
           // A picture's value carries its id: the same values are the same pictures.
           std::equal(a.pictures.begin(), a.pictures.end(), b.pictures.begin(), b.pictures.end(),
                      [](const auto &x, const auto &y) { return x.first == y.first; });
}

bool Listens(const Panel &panel) {
    for (const Line &l : panel.lines)
        for (const Text &t : l.texts)
            if (t.spectrum) return true;
    std::function<bool(const Box &)> holds = [&](const Box &b) {
        return (b.tag == L"spectrum" && b.item) || std::any_of(b.children.begin(), b.children.end(), holds);
    };
    return panel.root && holds(*panel.root);
}

bool Listens(const Resolved &skin) {
    return std::any_of(skin.panels.begin(), skin.panels.end(), [](const Panel &p) { return Listens(p); });
}

Blend BlendOf(const Resolved &skin) {
    for (const Panel &p : skin.panels)
        if (p.blend != Blend::Normal) return p.blend;
    return Blend::Normal;
}

const wchar_t *CssName(Blend blend) {
    static const wchar_t *const kNames[] = {L"normal",      L"multiply",   L"screen",     L"overlay",    L"darken",     L"lighten",
                                            L"color-dodge", L"color-burn", L"hard-light", L"soft-light", L"difference", L"exclusion",
                                            L"hue",         L"saturation", L"color",      L"luminosity"};
    return (size_t)blend < std::size(kNames) ? kNames[(size_t)blend] : kNames[0];
}

bool MovesOnItsOwn(const Panel &panel) {
    if (!panel.live.animations.empty()) return true;
    for (const Line &l : panel.lines) {
        if (!l.live.animations.empty()) return true;
        for (const Text &t : l.texts)
            if (t.scroll || !t.live.animations.empty()) return true;
    }
    std::function<bool(const Box &)> moves = [&](const Box &b) {
        if (b.kind == Box::Kind::Element &&
            (!b.animations.empty() || !b.live.animations.empty() || b.style.textOverflow == css::TextOverflow::Marquee))
            return true;
        return std::any_of(b.children.begin(), b.children.end(), moves);
    };
    return panel.root && moves(*panel.root);
}

float Backdrop(const Panel &panel) {
    if (!panel.root) return panel.backdrop;
    float most = 0.0f;
    for (const Box &b : panel.root->children) {
        const css::Style &s = b.style;
        if (b.kind != Box::Kind::Element || s.display == css::Display::None || s.visibility != css::Visibility::Visible) continue;
        if (s.position == css::Position::Static || s.zAuto || s.zIndex >= 0) continue;
        most = std::max(most, s.opacity);
    }
    return most * panel.root->style.opacity;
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
