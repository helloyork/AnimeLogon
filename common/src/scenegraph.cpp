#include "animelogon/scenegraph.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <functional>
#include <set>
#include "animelogon/text.h"

namespace animelogon::scenegraph {
namespace {
constexpr double kPi = 3.14159265358979323846;

const wchar_t *const kAnchors[] = {L"top-left", L"top", L"top-right", L"left", L"center", L"right",
                                   L"bottom-left", L"bottom", L"bottom-right", nullptr};
const wchar_t *const kSpaces[] = {L"stage", L"screen", nullptr};
const wchar_t *const kFits[] = {L"cover", L"contain", L"stretch", nullptr};
// In the order image editors list them: those that darken, those that lighten, those that do both, then those that
// compare and those that take a colour apart. kBlendOf has what each is.
const wchar_t *const kBlends[] = {L"normal", L"darken", L"multiply", L"color-burn", L"linear-burn", L"lighten", L"screen", L"color-dodge", L"add",
                                  L"overlay", L"soft-light", L"hard-light", L"vivid-light", L"linear-light", L"difference", L"exclusion",
                                  L"hue", L"saturation", L"color", L"luminosity", nullptr};
constexpr Blend kBlendOf[] = {Blend::Normal, Blend::Darken, Blend::Multiply, Blend::ColorBurn, Blend::LinearBurn, Blend::Lighten, Blend::Screen,
                              Blend::ColorDodge, Blend::Add, Blend::Overlay, Blend::SoftLight, Blend::HardLight, Blend::VividLight,
                              Blend::LinearLight, Blend::Difference, Blend::Exclusion, Blend::Hue, Blend::Saturation, Blend::Color, Blend::Luminosity};
static_assert(std::size(kBlends) == std::size(kBlendOf) + 1);
const wchar_t *const kRepeats[] = {L"once", L"loop", L"bounce", nullptr};
const wchar_t *const kEases[] = {L"linear", L"smooth", L"in", L"out", L"step", L"bezier", L"auto", nullptr};
const wchar_t *const kGradients[] = {L"vertical", L"horizontal", nullptr};
const wchar_t *const kPresets[] = {L"rain", L"snow", L"petals", L"fireflies", L"stars", L"dust", nullptr};
const wchar_t *const kEmits[] = {L"top", L"bottom", L"left", L"right", L"point", L"line", L"area", L"mask", nullptr};
const wchar_t *const kLives[] = {L"size", L"opacity", L"color", nullptr};
const wchar_t *const kRoots[] = {L"top", L"bottom", L"left", L"right", nullptr};
const wchar_t *const kDirections[] = {L"horizontal", L"vertical", nullptr};

// Data: a number data name or a number setting's $id. Clip: a <clip>'s id. Sources: the pictures particles wear, one
// or more asset ids apart by spaces.
enum class Type { Number, Integer, Bool, Enum, Color, Colors, Pair, Range, Asset, Vector, Data, Clip, Sources, Attach };
// One attribute a kind of node or effect takes. `animated` ones can be the target of a motion.
struct Prop {
    const wchar_t *name;
    Type type;
    double lo, hi;
    const wchar_t *const *words;
    bool animated;
    const wchar_t *fallback;
};
constexpr double kBig = 1e5;

const Prop kCommon[] = {
    {L"x", Type::Number, -kBig, kBig, nullptr, true, L"0"},
    {L"y", Type::Number, -kBig, kBig, nullptr, true, L"0"},
    {L"width", Type::Number, 0, kBig, nullptr, true, L"0"},
    {L"height", Type::Number, 0, kBig, nullptr, true, L"0"},
    {L"anchor", Type::Enum, 0, 0, kAnchors, false, L"top-left"},
    {L"space", Type::Enum, 0, 0, kSpaces, false, L"stage"},
    {L"full", Type::Bool, 0, 0, nullptr, false, L"false"},
    {L"fit", Type::Enum, 0, 0, kFits, false, L"cover"},
    {L"pivot", Type::Pair, 0, 1, nullptr, false, L"0.5 0.5"},
    {L"rotation", Type::Number, -36000, 36000, nullptr, true, L"0"},
    {L"scale", Type::Number, 0, 100, nullptr, true, L"1"},
    {L"scale-x", Type::Number, 0, 100, nullptr, true, L"1"},
    {L"scale-y", Type::Number, 0, 100, nullptr, true, L"1"},
    {L"opacity", Type::Number, 0, 1, nullptr, true, L"1"},
    {L"blend", Type::Enum, 0, 0, kBlends, false, L"normal"},
    // How bright the node's light is on an HDR display, as a multiple of SDR white (Brightest).
    {L"hdr", Type::Number, 1, kMaxHdr, nullptr, true, L"1"},
    {L"depth", Type::Number, 0, 1, nullptr, false, L"1"},
    {L"mask", Type::Asset, 0, 0, nullptr, false, L""},
    {L"attach", Type::Attach, 0, 0, nullptr, false, L""},
};
const Prop kLayer[] = {
    {L"source", Type::Asset, 0, 0, nullptr, false, L""},
    {L"fps", Type::Number, 1, 60, nullptr, false, L"24"},
    {L"repeat", Type::Enum, 0, 0, kRepeats, false, L"loop"},
    {L"gap", Type::Range, 0, 3600, nullptr, false, L""},
    {L"rig", Type::Asset, 0, 0, nullptr, false, L""},
};
const Prop kBone[] = {
    {L"rotation", Type::Number, -36000, 36000, nullptr, true, L"0"},
    {L"x", Type::Number, -10, 10, nullptr, true, L"0"},
    {L"y", Type::Number, -10, 10, nullptr, true, L"0"},
    {L"scale-x", Type::Number, 0, 100, nullptr, true, L"1"},
    {L"scale-y", Type::Number, 0, 100, nullptr, true, L"1"},
};
// The time since the scene began is divided by the period and multiplied by the swings, and the seed picks
// other waves: moved by a motion, any of these would make the strand jump. The others are free to move.
const Prop kSway[] = {
    {L"strength", Type::Number, 0, 180, nullptr, true, L"12"},
    {L"period", Type::Number, 0.1, 3600, nullptr, false, L"6"},
    {L"swings", Type::Integer, 1, 64, nullptr, false, L"1"},
    {L"lag", Type::Number, 0, 4, nullptr, true, L"0.3"},
    {L"irregularity", Type::Number, 0, 1, nullptr, true, L"0.3"},
    {L"lean", Type::Number, -180, 180, nullptr, true, L"0"},
    {L"phase", Type::Number, 0, 1, nullptr, true, L"0"},
    {L"seed", Type::Integer, 0, 1000000, nullptr, false, L"0"},
};
// How much of a shape of the rig a layer shows.
const Prop kShape[] = {
    {L"weight", Type::Number, 0, 1, nullptr, true, L"0"},
};
const Prop kFill[] = {
    {L"color", Type::Color, 0, 0, nullptr, true, L"#000000"},
    {L"colors", Type::Colors, 0, 0, nullptr, false, L""},
    {L"gradient", Type::Enum, 0, 0, kGradients, false, L"vertical"},
};
const Prop kParticles[] = {
    {L"source", Type::Sources, 0, 0, nullptr, false, L""},
    {L"preset", Type::Enum, 0, 0, kPresets, false, L""},
    {L"rate", Type::Number, 0, 5000, nullptr, true, L"20"},
    {L"lifetime", Type::Number, 0.1, 60, nullptr, false, L"4"},
    {L"emit", Type::Enum, 0, 0, kEmits, false, L"top"},
    {L"speed", Type::Number, 0, 10000, nullptr, true, L"100"},
    {L"angle", Type::Number, -360, 360, nullptr, false, L"90"},
    {L"spread", Type::Number, 0, 360, nullptr, false, L"10"},
    {L"gravity", Type::Number, -10000, 10000, nullptr, false, L"0"},
    {L"wind", Type::Number, -10000, 10000, nullptr, true, L"0"},
    {L"drag", Type::Number, 0, 10, nullptr, false, L"0"},
    {L"spin", Type::Number, -3600, 3600, nullptr, false, L"0"},
    {L"size", Type::Number, 0, 2000, nullptr, true, L"16"},
    {L"size-end", Type::Number, 0, 2000, nullptr, false, L""},
    {L"opacity-end", Type::Number, 0, 1, nullptr, false, L""},
    {L"color", Type::Color, 0, 0, nullptr, true, L"#FFFFFF"},
    {L"color-end", Type::Color, 0, 0, nullptr, false, L""},
    {L"fade", Type::Number, 0, 0.5, nullptr, false, L"0.1"},
    {L"seed", Type::Integer, 0, 1000000, nullptr, false, L"1"},
    {L"max", Type::Integer, 1, (double)kMaxParticles, nullptr, false, L"2000"},
    {L"fps", Type::Number, 1, 60, nullptr, false, L"24"},
    {L"sway", Type::Number, 0, 1000, nullptr, true, L"0"},     // side-to-side drift, in points
    {L"twinkle", Type::Number, 0, 1, nullptr, true, L"0"},     // how far each particle's brightness pulses
    {L"stretch", Type::Number, 0, 1, nullptr, false, L"0"},    // drawn as a streak this many seconds of motion long
    // What each particle picks its own from: multiples of size, speed, opacity and spin, and the angle it starts at.
    // Unwritten, they are the ranges particles always had. Picked at birth, they cannot move.
    {L"size-random", Type::Pair, 0, 10, nullptr, false, L"0.7 1.3"},
    {L"speed-random", Type::Pair, 0, 10, nullptr, false, L"0.8 1.2"},
    {L"opacity-random", Type::Pair, 0, 1, nullptr, false, L"1 1"},
    {L"rotation-random", Type::Pair, -360, 360, nullptr, false, L"0 360"},
    {L"spin-random", Type::Pair, 0, 10, nullptr, false, L"0.5 1.5"},
    // How far away each is, 0 as written .. 1 four times as far (smaller, fainter, slower); and which distance is
    // sharp and how soft the others are, which can move, as a camera's focus does.
    {L"distance", Type::Pair, 0, 1, nullptr, false, L"0 0"},
    {L"focus", Type::Number, 0, 1, nullptr, true, L"0"},
    {L"defocus", Type::Number, 0, 1, nullptr, true, L"0"},
    // With emit="mask", born where this <mask> is bright, as many in a place as it is bright there.
    {L"emit-mask", Type::Asset, 0, 0, nullptr, false, L""},
    // Carried about by eddies that change with time: how far, in points; how large an eddy is, in points; how fast the
    // eddies change, a second. The scale and the speed lay the eddies out: moved, they would make every particle jump.
    {L"turbulence", Type::Number, 0, 10000, nullptr, true, L"0"},
    {L"turbulence-scale", Type::Number, 1, 100000, nullptr, false, L"200"},
    {L"turbulence-speed", Type::Number, 0, 100, nullptr, false, L"0.5"},
    // Turned about a point of the box as they age, as in a whirl: degrees a second at the point (less than 0 the other
    // way), the point as fractions of the box, and how far from it the turning is half as fast, in points. How far each
    // has turned comes from how long it has been turning: like `spin`, these cannot move.
    {L"vortex", Type::Number, -3600, 3600, nullptr, false, L"0"},
    {L"vortex-center", Type::Pair, -1, 2, nullptr, false, L"0.5 0.5"},
    {L"vortex-radius", Type::Number, 1, 100000, nullptr, false, L"300"},
};
// <over-life property>: which of a particle's values a curve over its life multiplies; and what its keys' values may be,
// by that property.
const Prop kLife[] = {
    {L"property", Type::Enum, 0, 0, kLives, false, L""},
};
const Prop kLifeValues[] = {
    {L"size", Type::Number, 0, 100, nullptr, false, L""},
    {L"opacity", Type::Number, 0, 1, nullptr, false, L""},
    {L"color", Type::Color, 0, 0, nullptr, false, L""},
};

// The timeline. <scene length> is the main timeline's length; a <clip> is a run of time keys share, or an input
// whose values the keys' `at` are; <keys> say which they follow and whether they add to the property.
const Prop kLength{L"length", Type::Number, 0.1, 3600, nullptr, false, L"12"};
const Prop kClip[] = {
    {L"length", Type::Number, 0.01, 3600, nullptr, false, L""},
    {L"repeat", Type::Enum, 0, 0, kRepeats, false, L"loop"},
    {L"delay", Type::Number, 0, 3600, nullptr, false, L"0"},
    {L"gap", Type::Range, 0, 3600, nullptr, false, L""},
    {L"seed", Type::Integer, 0, 1000000, nullptr, false, L"0"},
    {L"by", Type::Data, 0, 0, nullptr, false, L""},
    {L"smoothing", Type::Number, 0, 1, nullptr, false, L"0.5"},
};
const Prop kKeys[] = {
    {L"duration", Type::Number, 0.01, 3600, nullptr, false, L""},
    {L"repeat", Type::Enum, 0, 0, kRepeats, false, L"loop"},
    {L"delay", Type::Number, 0, 3600, nullptr, false, L"0"},
    {L"gap", Type::Range, 0, 3600, nullptr, false, L""},
    {L"clip", Type::Clip, 0, 0, nullptr, false, L""},
    {L"by", Type::Data, 0, 0, nullptr, false, L""},
    {L"smoothing", Type::Number, 0, 1, nullptr, false, L"0.5"},
    {L"add", Type::Bool, 0, 0, nullptr, false, L"false"},
    {L"weight", Type::Number, 0, 1, nullptr, true, L"1"},
};
const Prop kKey[] = {
    {L"at", Type::Number, -1e9, 1e9, nullptr, false, L""},
    {L"value", Type::Vector, 0, 0, nullptr, false, L""},
    {L"ease", Type::Enum, 0, 0, kEases, false, L"linear"},
    {L"bezier", Type::Vector, 0, 0, nullptr, false, L""},
    {L"handles", Type::Vector, 0, 0, nullptr, false, L""},
};
const Prop &KeysProp(const wchar_t *name) {
    for (const Prop &p : kKeys) if (!wcscmp(p.name, name)) return p;
    return kKeys[0];
}

// What each particle preset changes from the plain defaults; anything written on the element wins.
struct PresetValue {
    const wchar_t *preset, *name, *value;
};
const PresetValue kPresetValues[] = {
    {L"rain", L"rate", L"300"}, {L"rain", L"lifetime", L"1.2"}, {L"rain", L"speed", L"1400"}, {L"rain", L"angle", L"100"},
    {L"rain", L"spread", L"4"}, {L"rain", L"size", L"2"}, {L"rain", L"stretch", L"0.03"}, {L"rain", L"color", L"#B8CCFF99"},
    {L"rain", L"fade", L"0.05"}, {L"rain", L"max", L"1500"},
    {L"snow", L"rate", L"40"}, {L"snow", L"lifetime", L"14"}, {L"snow", L"speed", L"50"}, {L"snow", L"spread", L"30"},
    {L"snow", L"sway", L"25"}, {L"snow", L"size", L"7"}, {L"snow", L"color", L"#FFFFFFE6"}, {L"snow", L"max", L"800"},
    {L"petals", L"rate", L"12"}, {L"petals", L"lifetime", L"14"}, {L"petals", L"speed", L"70"}, {L"petals", L"angle", L"100"},
    {L"petals", L"spread", L"40"}, {L"petals", L"sway", L"45"}, {L"petals", L"spin", L"120"}, {L"petals", L"size", L"16"},
    {L"petals", L"color", L"#FFC4D6"}, {L"petals", L"max", L"600"},
    {L"fireflies", L"rate", L"4"}, {L"fireflies", L"lifetime", L"7"}, {L"fireflies", L"emit", L"area"}, {L"fireflies", L"speed", L"15"},
    {L"fireflies", L"spread", L"360"}, {L"fireflies", L"drag", L"0.4"}, {L"fireflies", L"sway", L"30"}, {L"fireflies", L"twinkle", L"0.8"},
    {L"fireflies", L"size", L"9"}, {L"fireflies", L"color", L"#FFE680"}, {L"fireflies", L"fade", L"0.2"}, {L"fireflies", L"max", L"120"},
    {L"fireflies", L"blend", L"add"},
    {L"stars", L"rate", L"60"}, {L"stars", L"lifetime", L"10"}, {L"stars", L"emit", L"area"}, {L"stars", L"speed", L"0"},
    {L"stars", L"spread", L"0"}, {L"stars", L"twinkle", L"0.9"}, {L"stars", L"size", L"4"}, {L"stars", L"fade", L"0.3"},
    {L"stars", L"max", L"800"}, {L"stars", L"blend", L"add"},
    {L"dust", L"rate", L"15"}, {L"dust", L"lifetime", L"10"}, {L"dust", L"emit", L"area"}, {L"dust", L"speed", L"6"},
    {L"dust", L"spread", L"360"}, {L"dust", L"sway", L"12"}, {L"dust", L"twinkle", L"0.3"}, {L"dust", L"size", L"3"},
    {L"dust", L"color", L"#FFF4E080"}, {L"dust", L"fade", L"0.25"}, {L"dust", L"max", L"300"}, {L"dust", L"blend", L"add"},
};
const wchar_t *PresetDefault(const std::wstring &preset, const wchar_t *name) {
    for (const auto &v : kPresetValues)
        if (preset == v.preset && !wcscmp(name, v.name)) return v.value;
    return nullptr;
}

// What every effect takes, the built-in ones and authors' shaders: how much of it shows over the picture before it.
const Prop kEffect[] = {
    {L"mix", Type::Number, 0, 1, nullptr, true, L"1"},
};
struct EffectSpec {
    const wchar_t *type;
    std::vector<Prop> props;
};
// Our own effects. Time-driven ones animate by themselves; every number and color can also be
// the target of a motion.
const std::vector<EffectSpec> &Effects() {
    static const std::vector<EffectSpec> specs = {
        {L"bend", {{L"strength", Type::Number, 0, 1, nullptr, true, L"0.5"}, {L"period", Type::Number, 0.1, 60, nullptr, true, L"3"},
                   {L"root", Type::Enum, 0, 0, kRoots, false, L"top"}, {L"waves", Type::Number, 0, 4, nullptr, true, L"0.25"}}},
        {L"breathe", {{L"amount", Type::Number, 0, 0.2, nullptr, true, L"0.01"}, {L"period", Type::Number, 0.1, 60, nullptr, true, L"4"},
                      {L"pivot", Type::Pair, 0, 1, nullptr, false, L"0.5 1"}}},
        {L"wave", {{L"amplitude", Type::Number, 0, 0.2, nullptr, true, L"0.01"}, {L"length", Type::Number, 0.01, 2, nullptr, true, L"0.2"},
                   {L"period", Type::Number, 0.1, 60, nullptr, true, L"2"}, {L"direction", Type::Enum, 0, 0, kDirections, false, L"horizontal"}}},
        {L"rings", {{L"center", Type::Pair, 0, 1, nullptr, false, L"0.5 0.5"}, {L"amplitude", Type::Number, 0, 0.1, nullptr, true, L"0.01"},
                    {L"length", Type::Number, 0.01, 1, nullptr, true, L"0.1"}, {L"speed", Type::Number, 0, 10, nullptr, true, L"1"}}},
        {L"flow", {{L"direction", Type::Number, -360, 360, nullptr, false, L"90"}, {L"speed", Type::Number, 0, 10, nullptr, true, L"0.2"},
                   {L"amount", Type::Number, 0, 0.2, nullptr, true, L"0.02"}}},
        // The speed multiplies the time, and the others lay out the pattern of ripples: moved by a motion, they
        // would make it jump.
        {L"water", {{L"horizon", Type::Pair, -1, 2, nullptr, false, L"0.5 0.5"}, {L"strength", Type::Number, 0, 1, nullptr, true, L"0.5"},
                    {L"size", Type::Number, 0.1, 10, nullptr, false, L"1"}, {L"speed", Type::Number, 0, 10, nullptr, false, L"1"},
                    {L"direction", Type::Number, -360, 360, nullptr, false, L"60"}, {L"glints", Type::Number, 0, 1, nullptr, true, L"0.5"}}},
        {L"pan", {{L"speed-x", Type::Number, -10, 10, nullptr, true, L"0"}, {L"speed-y", Type::Number, -10, 10, nullptr, true, L"0"}}},
        {L"jitter", {{L"amount", Type::Number, 0, 0.1, nullptr, true, L"0.005"}, {L"rate", Type::Number, 0.1, 60, nullptr, true, L"12"}}},
        {L"glow", {{L"strength", Type::Number, 0, 4, nullptr, true, L"1"}, {L"radius", Type::Number, 0, 1, nullptr, true, L"0.02"},
                   {L"threshold", Type::Number, 0, 1, nullptr, true, L"0.6"}, {L"color", Type::Color, 0, 0, nullptr, true, L"#FFFFFF"}}},
        {L"rays", {{L"center", Type::Pair, 0, 1, nullptr, false, L"0.5 0"}, {L"strength", Type::Number, 0, 4, nullptr, true, L"1"},
                   {L"length", Type::Number, 0, 1, nullptr, true, L"0.5"}, {L"color", Type::Color, 0, 0, nullptr, true, L"#FFFFFF"}}},
        {L"sheen", {{L"angle", Type::Number, -360, 360, nullptr, false, L"30"}, {L"width", Type::Number, 0, 1, nullptr, true, L"0.15"},
                    {L"period", Type::Number, 0.1, 60, nullptr, true, L"4"}, {L"strength", Type::Number, 0, 4, nullptr, true, L"1"},
                    {L"color", Type::Color, 0, 0, nullptr, true, L"#FFFFFF"}}},
        {L"flicker", {{L"amount", Type::Number, 0, 1, nullptr, true, L"0.3"}, {L"rate", Type::Number, 0.1, 30, nullptr, true, L"3"}}},
        {L"grade", {{L"brightness", Type::Number, -1, 1, nullptr, true, L"0"}, {L"contrast", Type::Number, 0, 3, nullptr, true, L"1"},
                    {L"saturation", Type::Number, 0, 3, nullptr, true, L"1"}, {L"temperature", Type::Number, -1, 1, nullptr, true, L"0"}}},
        {L"tint", {{L"color", Type::Color, 0, 0, nullptr, true, L"#FFFFFF"}, {L"amount", Type::Number, 0, 1, nullptr, true, L"1"}}},
        {L"blur", {{L"radius", Type::Number, 0, 0.1, nullptr, true, L"0.01"}}},
        {L"haze", {{L"amount", Type::Number, 0, 0.05, nullptr, true, L"0.005"}, {L"scale", Type::Number, 0.01, 1, nullptr, true, L"0.1"},
                   {L"speed", Type::Number, 0, 10, nullptr, true, L"1"}}},
        {L"split", {{L"amount", Type::Number, 0, 0.02, nullptr, true, L"0.002"}, {L"angle", Type::Number, -360, 360, nullptr, true, L"0"}}},
        {L"grain", {{L"amount", Type::Number, 0, 1, nullptr, true, L"0.1"}, {L"size", Type::Number, 0.5, 4, nullptr, true, L"1"}}},
    };
    return specs;
}
// Effects whose look changes from frame to frame without any motion.
bool TimeDriven(const std::wstring &type) {
    for (const wchar_t *t : {L"bend", L"breathe", L"wave", L"rings", L"flow", L"water", L"pan", L"jitter", L"sheen", L"flicker", L"haze", L"grain"})
        if (type == t) return true;
    return false;
}
const EffectSpec *FindEffect(const std::wstring &type) {
    for (const auto &s : Effects()) if (type == s.type) return &s;
    return nullptr;
}

struct DataName { const wchar_t *name; const wchar_t *const *words; };
const wchar_t *const kPeriods[] = {L"dawn", L"day", L"dusk", L"night", nullptr};
const wchar_t *const kSeasons[] = {L"spring", L"summer", L"autumn", L"winter", nullptr};
const wchar_t *const kBatteryStates[] = {L"none", L"charging", L"discharging", L"plugged", nullptr};
const wchar_t *const kPowerSources[] = {L"none", L"battery", L"mains", nullptr};
const wchar_t *const kMediaStates[] = {L"none", L"playing", L"paused", nullptr};
// Data a scene can read. Numbers (words == nullptr) can drive a property; states can be compared.
const DataName kData[] = {
    {L"time", nullptr}, {L"clock.day", nullptr}, {L"wake", nullptr}, {L"battery.level", nullptr},
    {L"media.progress", nullptr}, {L"date.month", nullptr}, {L"audio.level", nullptr}, {L"audio.bass", nullptr},
    {L"audio.mid", nullptr}, {L"audio.treble", nullptr},
    {L"clock.period", kPeriods}, {L"date.season", kSeasons}, {L"battery.state", kBatteryStates},
    {L"power.source", kPowerSources}, {L"media.state", kMediaStates},
};
const DataName *FindData(std::wstring_view name) {
    for (const auto &d : kData) if (name == d.name) return &d;
    return nullptr;
}
bool InWords(const wchar_t *const *words, std::wstring_view w) {
    for (; words && *words; ++words) if (w == *words) return true;
    return false;
}
int IndexOf(const wchar_t *const *words, std::wstring_view w) {
    for (int i = 0; words && words[i]; ++i) if (w == words[i]) return i;
    return -1;
}

bool Number(std::wstring_view s, double *n) {
    if (s.empty() || s.size() > 32) return false;
    const std::wstring copy(s);
    wchar_t *end = nullptr;
    *n = wcstod(copy.c_str(), &end);
    return end == copy.c_str() + copy.size() && std::isfinite(*n) && std::abs(*n) <= 1e9 &&
           (iswdigit(copy[0]) || copy[0] == L'-' || copy[0] == L'.');
}
std::vector<std::wstring> Words(std::wstring_view s) {
    std::vector<std::wstring> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == L' ') ++i;
        size_t j = i;
        while (j < s.size() && s[j] != L' ') ++j;
        if (j > i) out.emplace_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}
bool Color(std::wstring_view s) {
    if ((s.size() != 7 && s.size() != 9) || s[0] != L'#') return false;
    for (size_t i = 1; i < s.size(); ++i) if (!iswxdigit(s[i])) return false;
    return true;
}
bool Stops(std::wstring_view s) {
    if (s.empty() || s.size() > 200) return false;
    double last = -1;
    size_t count = 0, start = 0;
    while (start <= s.size()) {
        size_t end = s.find(L',', start);
        if (end == std::wstring_view::npos) end = s.size();
        const auto w = Words(s.substr(start, end - start));
        double at = 0;
        if (w.size() != 2 || !Color(w[0]) || w[1].size() < 2 || w[1].back() != L'%' ||
            !Number(std::wstring_view(w[1]).substr(0, w[1].size() - 1), &at) || at < 0 || at > 100 || at < last || ++count > 8)
            return false;
        last = at;
        if (end == s.size()) break;
        start = end + 1;
    }
    return count > 0;
}
bool Label(const std::wstring &s, size_t most) {
    if (s.empty() || s.size() > most) return false;
    for (wchar_t c : s) if (c < 32 || c == 127) return false;
    return true;
}
bool IsId(std::wstring_view s) {
    if (s.empty() || s.size() > 32) return false;
    for (wchar_t c : s) if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-')) return false;
    return s.front() != L'-' && s.back() != L'-';
}
bool Ends(std::wstring_view s, std::wstring_view suffix) {
    if (s.size() < suffix.size()) return false;
    for (size_t i = 0; i < suffix.size(); ++i)
        if (towlower(s[s.size() - suffix.size() + i]) != suffix[i]) return false;
    return true;
}
bool DeviceName(std::wstring_view stem) {
    std::wstring s;
    for (wchar_t c : stem) s += (wchar_t)towlower(c);
    if (s == L"con" || s == L"prn" || s == L"aux" || s == L"nul") return true;
    return s.size() == 4 && (s.rfind(L"com", 0) == 0 || s.rfind(L"lpt", 0) == 0) && s[3] >= L'1' && s[3] <= L'9';
}
// A file inside a package: up to four segments of letters, digits, '.', '_' and '-'; no segment
// starts with a dot, so no "..", no drive letters, no device names.
bool PackagePath(std::wstring_view path) {
    if (path.empty() || path.size() > 128) return false;
    size_t segments = 0, start = 0;
    while (start <= path.size()) {
        size_t end = path.find(L'/', start);
        if (end == std::wstring_view::npos) end = path.size();
        const auto seg = path.substr(start, end - start);
        if (seg.empty() || seg.size() > 64 || seg[0] == L'.' || ++segments > 4) return false;
        for (wchar_t c : seg)
            if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'.' || c == L'_' || c == L'-'))
                return false;
        if (DeviceName(seg.substr(0, seg.find(L'.')))) return false;
        if (end == path.size()) break;
        start = end + 1;
    }
    return true;
}
bool PackageExtension(AssetKind kind, std::wstring_view f) {
    switch (kind) {
    // A .tex is a picture already turned into a texture, as a scene exported from the library has it.
    case AssetKind::Image: case AssetKind::Mask: case AssetKind::Frames:
        return Ends(f, L".png") || Ends(f, L".jpg") || Ends(f, L".jpeg") || Ends(f, L".tex");
    case AssetKind::Video: return Ends(f, L".mp4") || Ends(f, L".mov") || Ends(f, L".mkv") || Ends(f, L".webm");
    case AssetKind::Lottie: return Ends(f, L".json");
    case AssetKind::Sound: return Ends(f, L".wav") || Ends(f, L".mp3") || Ends(f, L".m4a") || Ends(f, L".flac");
    case AssetKind::Rig: return Ends(f, L".rig");
    default: return Ends(f, L".hlsl");
    }
}
std::wstring StoredName(const Asset &a, size_t frame) {
    switch (a.kind) {
    case AssetKind::Image: case AssetKind::Mask: return L"textures/" + a.id + L".tex";
    case AssetKind::Frames: return L"textures/" + a.id + L"-" + std::to_wstring(frame) + L".tex";
    case AssetKind::Video: return L"video.mp4";
    case AssetKind::Lottie: return L"lottie/" + a.id + L".json";
    case AssetKind::Sound: return L"sounds/" + a.id + L".wav";
    case AssetKind::Rig: return L"rigs/" + a.id + L".rig";
    default: return L"shaders/" + a.id + L".hlsl";
    }
}

uint32_t Hash(uint32_t a, uint32_t b) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2));
    h ^= h >> 16; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16;
    return h;
}
double Unit(uint32_t seed, long long k) { return Hash(seed, (uint32_t)(k * 2654435761u)) / 4294967296.0; }

// A parsed `when`: a data name or a $setting, optionally compared with a word or value.
struct Condition {
    bool negate = false, setting = false;
    std::wstring name;
    int op = 0;  // 0: has a value / is on, 1: equals, 2: differs
    std::wstring word;
};
bool SplitCondition(const std::wstring &s, Condition *c) {
    if (s.empty() || s.size() > 96) return false;
    std::wstring rest = s;
    const size_t ne = rest.find(L"!="), eq = rest.find(L'=');
    if (ne != std::wstring::npos) { c->op = 2; c->word = rest.substr(ne + 2); rest = rest.substr(0, ne); }
    else if (eq != std::wstring::npos) { c->op = 1; c->word = rest.substr(eq + 1); rest = rest.substr(0, eq); }
    if (!rest.empty() && rest[0] == L'!') {
        if (c->op) return false;
        c->negate = true; rest = rest.substr(1);
    }
    if (!rest.empty() && rest[0] == L'$') { c->setting = true; rest = rest.substr(1); }
    c->name = rest;
    return !c->name.empty() && (c->op == 0 || !c->word.empty());
}

class Checker {
public:
    Document d;
    std::wstring error;
    bool newer = false;  // refused for its format alone
    size_t nodes = 0, effects = 0, emitters = 0, particles = 0, order = 0, keys = 0;
    std::set<std::wstring> ids;
    // The ids of the additive keys among the motions being read (of a node, a bone or the camera): their weights
    // can be moved, as "<id>.weight".
    std::set<std::wstring> tracks;

    bool Fail(int line, const std::wstring &s) { error = Format(L"line %d: %s", line, s.c_str()); return false; }
    bool Fail(const xml::Element &e, const std::wstring &s) { return Fail(e.line, s); }

    const Setting *FindSetting(const std::wstring &id) const { return d.FindSetting(id); }

    bool Literal(const Prop &p, const std::wstring &v, const std::vector<AssetKind> &kinds) const {
        double n = 0;
        switch (p.type) {
        case Type::Number: return Number(v, &n) && n >= p.lo && n <= p.hi;
        case Type::Integer: return Number(v, &n) && n >= p.lo && n <= p.hi && n == std::floor(n);
        case Type::Bool: return v == L"true" || v == L"false";
        case Type::Enum: return InWords(p.words, v);
        case Type::Color: return Color(v);
        case Type::Colors: return Stops(v);
        case Type::Pair: {
            const auto w = Words(v);
            double a = 0, b = 0;
            return w.size() == 2 && Number(w[0], &a) && Number(w[1], &b) && a >= p.lo && a <= p.hi && b >= p.lo && b <= p.hi;
        }
        case Type::Range: {
            const size_t dash = v.find(L'-', 1);
            double a = 0, b = 0;
            if (dash == std::wstring::npos) return Number(v, &a) && a >= p.lo && a <= p.hi;
            return Number(std::wstring_view(v).substr(0, dash), &a) && Number(std::wstring_view(v).substr(dash + 1), &b) &&
                   a >= p.lo && b <= p.hi && a <= b;
        }
        case Type::Asset: {
            const Asset *a = d.FindAsset(v);
            return a && std::find(kinds.begin(), kinds.end(), a->kind) != kinds.end();
        }
        case Type::Vector: return !Components(v).empty() || v == L"true" || v == L"false";
        case Type::Data: {
            const DataName *dn = FindData(v);
            return dn && !dn->words;
        }
        case Type::Clip: return d.FindClip(v) != nullptr;
        case Type::Sources: {
            // Each one once, every one of a kind particles wear.
            const auto w = Words(v);
            if (w.empty() || w.size() > kMaxParticleSources) return false;
            for (size_t i = 0; i < w.size(); ++i) {
                const Asset *a = d.FindAsset(w[i]);
                if (!a || std::find(kinds.begin(), kinds.end(), a->kind) == kinds.end() || std::find(w.begin(), w.begin() + i, w[i]) != w.begin() + i)
                    return false;
            }
            return true;
        }
        case Type::Attach: {
            // "layer" or "layer/bone"; whether there are such is seen once every node is read (Attaching, CheckRigs).
            const size_t slash = v.find(L'/');
            return IsId(v.substr(0, slash)) && (slash == std::wstring::npos || IsId(v.substr(slash + 1)));
        }
        }
        return false;
    }
    // A value: a literal of the attribute's type, or a $setting every value of which suits it.
    bool Value(int line, const Prop &p, const std::wstring &v, const std::vector<AssetKind> &kinds = {}) {
        if (v.empty() || v[0] != L'$') {
            if (Literal(p, v, kinds)) return true;
            return Fail(line, Format(L"%s: invalid value \"%s\"", p.name, v.c_str()));
        }
        const Setting *s = FindSetting(v.substr(1));
        if (!s) return Fail(line, L"unknown setting " + v);
        if (s->image) {
            if ((p.type == Type::Asset || p.type == Type::Sources) && std::find(kinds.begin(), kinds.end(), AssetKind::Image) != kinds.end()) return true;
            return Fail(line, Format(L"%s: an image setting can only choose a layer's source", p.name));
        }
        const auto &b = s->base;
        switch (b.kind) {
        case skin::SettingKind::Number:
            if ((p.type == Type::Number || p.type == Type::Vector) && b.min >= p.lo && b.max <= p.hi) return true;
            if (p.type == Type::Vector) return true;
            break;
        case skin::SettingKind::Color:
            if (p.type == Type::Color || p.type == Type::Vector) return true;
            break;
        case skin::SettingKind::Colors:
            if (p.type == Type::Colors) return true;
            break;
        case skin::SettingKind::Choice: case skin::SettingKind::Toggle: {
            for (const auto &o : b.options) if (!Literal(p, o.value, kinds)) return Fail(line, Format(L"%s: setting %s has a value that does not suit it", p.name, v.c_str()));
            return true;
        }
        default: break;
        }
        return Fail(line, Format(L"%s: setting %s has an unsuitable kind or range", p.name, v.c_str()));
    }

    bool CheckCondition(int line, const std::wstring &s, bool settingsOnly) {
        Condition c;
        if (!SplitCondition(s, &c)) return Fail(line, L"invalid condition " + s);
        if (c.setting) {
            const Setting *st = FindSetting(c.name);
            if (!st || st->image) return Fail(line, L"condition needs a toggle or choice setting: " + s);
            if (st->base.kind == skin::SettingKind::Toggle) {
                if (c.op && c.word != L"on" && c.word != L"off") return Fail(line, L"a toggle is on or off: " + s);
                return true;
            }
            if (st->base.kind != skin::SettingKind::Choice || !c.op) return Fail(line, L"a choice is compared with one of its values: " + s);
            for (const auto &o : st->base.options) if (o.value == c.word) return true;
            return Fail(line, L"not a value of the setting: " + s);
        }
        if (settingsOnly) return Fail(line, L"a setting can only depend on other settings: " + s);
        const DataName *dn = FindData(c.name);
        if (!dn) return Fail(line, L"unknown data " + c.name);
        if (c.op && (!dn->words || !InWords(dn->words, c.word))) return Fail(line, L"not a word of the data: " + s);
        return true;
    }

    // <tr lang label [detail]/> into `into`: the words of what holds it in another language.
    bool Translation(const xml::Element &e, Translations *into, bool detail) {
        Wording w;
        std::wstring lang;
        for (const auto &[k, v] : e.attributes) {
            if (k == L"lang") lang = v;
            else if (k == L"label") w.label = v;
            else if (k == L"detail" && detail) w.detail = v;
            else return Fail(e, L"unknown attribute " + k);
        }
        if (!IsLanguage(lang)) return Fail(e, L"a <tr> is in zh-Hans, zh-Hant, en or ja");
        if (!Label(w.label, skin::kMaxLabel)) return Fail(e, L"a <tr> needs a label");
        if (!w.detail.empty() && !Label(w.detail, skin::kMaxDetail)) return Fail(e, L"invalid detail");
        if (!e.children.empty()) return Fail(e, L"a <tr> holds nothing");
        if (!into->emplace(lang, w).second) return Fail(e, L"a second <tr> in " + lang);
        return true;
    }

    bool Settings(const xml::Element &e) {
        std::vector<Setting> found;
        auto take = [&](const xml::Element &s, const std::wstring &group, const Translations &groupWords) -> bool {
            Setting st;
            st.group = group;
            st.groupWords = groupWords;
            const auto *id = s.Find(L"id");
            if (!id || !IsId(*id)) return Fail(s, L"a setting needs an id");
            // Its words in other languages, which the reader of components knows nothing of; and its options'.
            xml::Element copy = s;
            copy.children.clear();
            for (const auto &c : s.children) {
                if (c.name == L"tr") {
                    if (!Translation(c, &st.words, true)) return false;
                    continue;
                }
                xml::Element option = c;
                option.children.clear();
                for (const auto &t : c.children) {
                    const auto *value = c.Find(L"value");
                    if (t.name != L"tr" || c.name != L"option" || !value) return Fail(t, L"an option holds only <tr>");
                    if (!Translation(t, &st.optionWords[*value], false)) return false;
                }
                copy.children.push_back(std::move(option));
            }
            if (s.name == L"image") {
                const auto *label = s.Find(L"label"), *def = s.Find(L"default");
                for (const auto &[k, v] : s.attributes)
                    if (k != L"id" && k != L"label" && k != L"detail" && k != L"default" && k != L"when") return Fail(s, L"unknown attribute " + k);
                if (!label || !Label(*label, skin::kMaxLabel) || !def || !copy.children.empty()) return Fail(s, L"an image setting needs a label and a default image");
                st.image = true; st.base.id = *id; st.base.label = *label; st.base.fallback = *def;
                if (const auto *detail = s.Find(L"detail")) { if (!Label(*detail, skin::kMaxDetail)) return Fail(s, L"invalid detail"); st.base.detail = *detail; }
            } else {
                copy.attributes.erase(std::remove_if(copy.attributes.begin(), copy.attributes.end(), [](const auto &a) { return a.first == L"when"; }), copy.attributes.end());
                // In a scene a toggle is mostly a condition, so its bound values default to true and false.
                if (copy.name == L"toggle") {
                    if (!copy.Find(L"on")) copy.attributes.emplace_back(L"on", L"true");
                    if (!copy.Find(L"off")) copy.attributes.emplace_back(L"off", L"false");
                }
                // Read as a component's one setting: a component has fewer than a scene may.
                xml::Element component{L"component", {{L"format", L"1"}, {L"name", d.name}}, {}, s.line};
                component.children.push_back({L"settings", {}, {std::move(copy)}, s.line});
                component.children.push_back({L"panel", {}, {{L"line", {}, {{L"text", {{L"value", L"x"}}, {}, s.line}}, s.line}}, s.line});
                skin::Skin parsed;
                std::wstring why;
                if (!skin::Parse(xml::Write(component), &parsed, &why)) return Fail(s, why);
                const skin::Setting *ps = parsed.Find(*id);
                if (!ps || ps->kind == skin::SettingKind::Font || ps->kind == skin::SettingKind::Date || ps->kind == skin::SettingKind::Picture)
                    return Fail(s, L"scenes take toggle, number, choice, color, colors and image settings: " + *id);
                st.base = *ps;
                for (const auto &[value, words] : st.optionWords)
                    if (std::none_of(st.base.options.begin(), st.base.options.end(), [&](const skin::Option &o) { return o.value == value; }))
                        return Fail(s, L"not an option: " + value);
            }
            if (const auto *w = s.Find(L"when")) st.when = *w;
            found.push_back(std::move(st));
            return found.size() <= kMaxSettings || Fail(s, L"too many settings");
        };
        for (const auto &s : e.children) {
            if (s.name == L"group") {
                const auto *label = s.Find(L"label");
                if (s.attributes.size() != 1 || !label || !Label(*label, skin::kMaxLabel)) return Fail(s, L"a group has only a label");
                Translations words;
                for (const auto &c : s.children)
                    if (c.name == L"tr" && !Translation(c, &words, false)) return false;
                for (const auto &c : s.children) {
                    if (c.name == L"tr") continue;
                    if (c.name == L"group") return Fail(c, L"groups do not nest");
                    if (!take(c, *label, words)) return false;
                }
            } else if (s.name == L"tr") {
                return Fail(s, L"a <tr> is in a setting, a group or an option");
            } else if (!take(s, L"", {})) return false;
        }
        std::set<std::wstring> seen;
        for (auto &st : found)
            if (!seen.insert(st.base.id).second) return Fail(e, L"repeated setting " + st.base.id);
        d.settings = std::move(found);
        for (const auto &st : d.settings)
            if (!st.when.empty()) {
                Condition c;
                if (!CheckCondition(e.line, st.when, true)) return false;
                SplitCondition(st.when, &c);
                if (c.name == st.base.id) return Fail(e, L"a setting cannot depend on itself: " + st.base.id);
            }
        // Nor on one that depends on it, however far round: each is shown only while the one it names is.
        for (const auto &st : d.settings) {
            const Setting *at = &st;
            for (size_t steps = 0; at && !at->when.empty(); ++steps) {
                Condition c;
                SplitCondition(at->when, &c);
                at = FindSetting(c.name);
                if (at == &st || steps > d.settings.size()) return Fail(e, L"settings depend on each other: " + st.base.id);
            }
        }
        return true;
    }

    bool Assets(const xml::Element &e) {
        size_t images = 0, videos = 0, lotties = 0, shaders = 0, sounds = 0, rigs = 0;
        for (const auto &a : e.children) {
            Asset asset; asset.line = a.line;
            const auto *id = a.Find(L"id");
            if (!id || !IsId(*id) || d.FindAsset(*id)) return Fail(a, L"an asset needs a unique id");
            asset.id = *id;
            if (a.name == L"image") asset.kind = AssetKind::Image;
            else if (a.name == L"mask") asset.kind = AssetKind::Mask;
            else if (a.name == L"frames") asset.kind = AssetKind::Frames;
            else if (a.name == L"video") asset.kind = AssetKind::Video;
            else if (a.name == L"lottie") asset.kind = AssetKind::Lottie;
            else if (a.name == L"sound") asset.kind = AssetKind::Sound;
            else if (a.name == L"rig") asset.kind = AssetKind::Rig;
            else if (a.name == L"shader") {
                const auto *kind = a.Find(L"kind");
                if (!kind || (*kind != L"layer" && *kind != L"effect")) return Fail(a, L"a shader's kind is layer or effect");
                asset.kind = *kind == L"layer" ? AssetKind::LayerShader : AssetKind::EffectShader;
            } else return Fail(a, L"unknown asset " + a.name);
            for (const auto &[k, v] : a.attributes) {
                if (k == L"id" || (k == L"kind" && a.name == L"shader")) continue;
                if (k == L"file" && asset.kind != AssetKind::Frames) asset.files.push_back(v);
                else if (k == L"exact" && (asset.kind == AssetKind::Image || asset.kind == AssetKind::Frames)) {
                    if (v != L"true" && v != L"false") return Fail(a, L"exact is true or false");
                    asset.exact = v == L"true";
                } else if (k == L"label" && asset.kind == AssetKind::Sound) {
                    if (!Label(v, 40)) return Fail(a, L"invalid label");
                    asset.label = v;
                } else return Fail(a, L"unknown attribute " + k);
            }
            if (asset.kind == AssetKind::Frames) {
                for (const auto &f : a.children) {
                    const auto *file = f.Find(L"file");
                    if (f.name != L"frame" || f.attributes.size() != 1 || !file || !f.children.empty()) return Fail(f, L"a frame has only a file");
                    asset.files.push_back(*file);
                }
                if (asset.files.empty() || asset.files.size() > kMaxFrames) return Fail(a, L"a frame sequence has 1 to 120 frames");
            } else if (!a.children.empty() || asset.files.size() != 1) return Fail(a, L"an asset needs one file");
            for (size_t i = 0; i < asset.files.size(); ++i) {
                const auto &f = asset.files[i];
                const bool good = d.mode == Mode::Package ? PackagePath(f) && PackageExtension(asset.kind, f) : f == StoredName(asset, i);
                if (!good) return Fail(a, L"invalid file name " + f);
            }
            switch (asset.kind) {
            case AssetKind::Video: if (++videos > kMaxVideos) return Fail(a, L"a scene has at most one video"); break;
            case AssetKind::Lottie: if (++lotties > kMaxLotties) return Fail(a, L"too many Lottie animations"); break;
            case AssetKind::LayerShader: case AssetKind::EffectShader: if (++shaders > kMaxShaders) return Fail(a, L"too many shaders"); break;
            case AssetKind::Sound: if (++sounds > kMaxSounds) return Fail(a, L"too many sounds"); break;
            case AssetKind::Rig: if (++rigs > kMaxRigs) return Fail(a, L"too many rigs"); break;
            default: if (++images > kMaxImages) return Fail(a, L"too many images"); break;
            }
            d.assets.push_back(std::move(asset));
        }
        return true;
    }

    // Notes the ids of the additive keys among a node's, a bone's or the camera's children before their motions are
    // read, so that a motion can move a weight whether it is written before or after the keys it weighs.
    void Tracks(const xml::Element &holder) {
        tracks.clear();
        for (const auto &c : holder.children) {
            const auto *add = c.Find(L"add"), *id = c.Find(L"id");
            if (c.name == L"keys" && add && *add == L"true" && id) tracks.insert(*id);
        }
    }
    // An additive keys' weight, "<id>.weight".
    bool Weight(const std::wstring &property, Prop *out) const {
        const size_t dot = property.find(L'.');
        if (dot == std::wstring::npos || property.compare(dot + 1, std::wstring::npos, L"weight") || !tracks.count(property.substr(0, dot))) return false;
        *out = KeysProp(L"weight");
        return true;
    }

    // What a motion's property is: its type and range. Returns false when the node has no such
    // animated property.
    bool Target(const Node &n, const std::wstring &property, Prop *out) {
        if (Weight(property, out)) return true;
        const size_t dot = property.find(L'.');
        if (dot != std::wstring::npos) {
            const std::wstring owner = property.substr(0, dot), name = property.substr(dot + 1);
            if (owner == L"param" || owner == L"slot") {
                for (const auto &[k, v] : n.params) if (k == name) { *out = {L"value", Type::Vector, -kBig, kBig, nullptr, true, L""}; return true; }
                return false;
            }
            for (const auto &e : n.effects) {
                if (e.id != owner) continue;
                for (const Prop &p : kEffect) if (name == p.name) { *out = p; return true; }
                if (!e.source.empty()) {
                    for (const auto &[k, v] : e.params) if (k == name) { *out = {L"value", Type::Vector, -kBig, kBig, nullptr, true, L""}; return true; }
                    return false;
                }
                for (const auto &p : FindEffect(e.type)->props) if (name == p.name && p.animated) { *out = p; return true; }
            }
            return false;
        }
        auto look = [&](const Prop *begin, const Prop *end) {
            for (const Prop *p = begin; p != end; ++p) if (property == p->name && p->animated) { *out = *p; return true; }
            return false;
        };
        if (look(std::begin(kCommon), std::end(kCommon))) return true;
        if (n.kind == NodeKind::Layer) return look(std::begin(kLayer), std::end(kLayer));
        if (n.kind == NodeKind::Fill) return look(std::begin(kFill), std::end(kFill));
        if (n.kind == NodeKind::Particles) return look(std::begin(kParticles), std::end(kParticles));
        return false;
    }

    // The same for a bone: its pose's numbers, and those of its sway that may move.
    bool Target(const Bone &b, const std::wstring &property, Prop *out) {
        if (Weight(property, out)) return true;
        auto look = [&](const Prop *begin, const Prop *end, const std::wstring &name) {
            for (const Prop *p = begin; p != end; ++p) if (name == p->name && p->animated) { *out = *p; return true; }
            return false;
        };
        if (property.rfind(L"sway.", 0) == 0) return b.sways && look(std::begin(kSway), std::end(kSway), property.substr(5));
        return look(std::begin(kBone), std::end(kBone), property);
    }

    // The same for a shape: its weight.
    bool Target(const Shape &, const std::wstring &property, Prop *out) {
        if (Weight(property, out)) return true;
        if (property != L"weight") return false;
        *out = kShape[0];
        return true;
    }

    // How a key goes on to the next: its ease, and with ease="bezier" the two control points, as `bezier` or as
    // `handles` (Key).
    bool ReadEase(const xml::Element &k, Key *key) {
        for (const auto &[a, v] : k.attributes) {
            if (a == L"at" || a == L"value") continue;
            if (a == L"ease") {
                const int i = IndexOf(kEases, v);
                if (i < 0) return Fail(k, L"invalid ease");
                key->ease = (Ease)i;
            } else if (a == L"bezier" || a == L"handles") {
                const bool handles = a == L"handles";
                const auto w = Words(v);
                std::array<double, 4> n{};
                if (w.size() != 4) return Fail(k, a + L" takes four numbers");
                for (size_t i = 0; i < 4; ++i)
                    if (!Number(w[i], &n[i]) || (i % 2 == 0 ? n[i] < 0 || n[i] > 1 : std::abs(n[i]) > (handles ? kBig : 10))) return Fail(k, L"invalid " + a);
                if (handles) key->handles = n;
                else for (size_t i = 0; i < 4; ++i) key->bezier[i] = (float)n[i];
            } else return Fail(k, L"unknown attribute " + a);
        }
        const bool bezier = k.Find(L"bezier") != nullptr;
        if (bezier && key->handles) return Fail(k, L"a key takes bezier or handles, not both");
        if ((key->ease == Ease::Bezier) != (bezier || key->handles)) return Fail(k, L"ease=\"bezier\" goes with a bezier or a handles attribute");
        return true;
    }
    // Handles are amounts of the value they move: the keys at both their ends are one number each.
    bool HandlesMoveNumbers(const xml::Element &e, const Prop &target, const std::vector<Key> &list) {
        const auto one = [&](const std::wstring &value) {
            if (target.type == Type::Number) return true;
            if (target.type != Type::Vector || value.empty()) return false;
            double n = 0;
            if (value[0] != L'$') return Number(value, &n);
            const Setting *s = FindSetting(value.substr(1));
            return s && !s->image && s->base.kind == skin::SettingKind::Number;
        };
        for (size_t i = 0; i < list.size(); ++i)
            if (list[i].handles && !(one(list[i].value) && (i + 1 == list.size() || one(list[i + 1].value))))
                return Fail(e.children[i], L"handles shape one number; several, or a colour, take bezier");
        return true;
    }

    // A motion of a node, of a bone, of a shape, or with none of them of the camera.
    bool ReadMotion(const xml::Element &e, const Node *node, std::vector<Motion> *out, const Bone *bone = nullptr, const Shape *shape = nullptr) {
        Motion m; m.line = e.line;
        if (e.name == L"keys") m.kind = MotionKind::Keys;
        else if (e.name == L"wave") m.kind = MotionKind::Wave;
        else if (e.name == L"wander") m.kind = MotionKind::Wander;
        else m.kind = MotionKind::Drive;
        const auto *property = e.Find(L"property");
        if (!property) return Fail(e, L"a motion needs a property");
        m.property = *property;
        Prop target{};
        if (node || bone || shape) {
            const bool found = shape ? Target(*shape, m.property, &target) : bone ? Target(*bone, m.property, &target) : Target(*node, m.property, &target);
            if (!found) return Fail(e, L"not an animated property: " + m.property);
        }
        else if (!Weight(m.property, &target)) {
            if (m.property != L"x" && m.property != L"y" && m.property != L"scale" && m.property != L"rotation")
                return Fail(e, L"the camera moves x, y, scale and rotation");
            target = {L"camera", Type::Number, m.property == L"scale" ? 0.1 : -kBig, m.property == L"scale" ? 10 : kBig, nullptr, true, L""};
        }
        const bool numeric = target.type == Type::Number || target.type == Type::Vector;
        auto number = [&](const wchar_t *name, double lo, double hi, double *value) -> bool {
            const auto *v = e.Find(name);
            if (!v) return true;
            if (!Number(*v, value) || *value < lo || *value > hi) return Fail(e, Format(L"%s: invalid value", name));
            return true;
        };
        const Prop amount{L"amount", Type::Number, -kBig, kBig, nullptr, true, L""}, period{L"period", Type::Number, 0.05, 3600, nullptr, true, L""},
            phase{L"phase", Type::Number, 0, 1, nullptr, true, L""};
        for (const auto &[k, v] : e.attributes) {
            if (k == L"property") continue;
            bool known = false;
            switch (m.kind) {
            case MotionKind::Keys:
                if (k == L"duration") { known = true; if (!number(L"duration", 0.01, 3600, &m.duration)) return false; }
                else if (k == L"delay") { known = true; if (!number(L"delay", 0, 3600, &m.delay)) return false; }
                else if (k == L"repeat") { known = true; const int i = IndexOf(kRepeats, v); if (i < 0) return Fail(e, L"invalid repeat"); m.repeat = (Repeat)i; }
                else if (k == L"gap") {
                    known = true;
                    const Prop gap{L"gap", Type::Range, 0, 3600, nullptr, false, L""};
                    if (!Literal(gap, v, {})) return Fail(e, L"invalid gap");
                    const size_t dash = v.find(L'-', 1);
                    Number(std::wstring_view(v).substr(0, dash), &m.gapMin);
                    m.gapMax = m.gapMin;
                    if (dash != std::wstring::npos) Number(std::wstring_view(v).substr(dash + 1), &m.gapMax);
                }
                else if (k == L"clip") { known = true; if (!d.FindClip(v)) return Fail(e, L"unknown clip " + v); m.clip = v; }
                else if (k == L"by") { known = true; m.by = v; }
                else if (k == L"smoothing") { known = true; if (!number(L"smoothing", 0, 1, &m.smoothing)) return false; }
                else if (k == L"add") { known = true; if (v != L"true") return Fail(e, L"add is true or not written"); m.add = true; }
                else if (k == L"weight") { known = true; if (!Value(e.line, KeysProp(L"weight"), v)) return false; m.weight = v; }
                else if (k == L"id") { known = true; if (!IsId(v) || !ids.insert(v).second) return Fail(e, L"ids must be unique"); m.id = v; }
                break;
            case MotionKind::Wave: case MotionKind::Wander:
                if (k == L"amplitude") { known = true; if (!Value(e.line, amount, v)) return false; m.amplitude = v; }
                else if (k == L"period") { known = true; if (!Value(e.line, period, v)) return false; m.period = v; }
                else if (k == L"phase" && m.kind == MotionKind::Wave) { known = true; if (!Value(e.line, phase, v)) return false; m.phase = v; }
                break;
            case MotionKind::Drive:
                if (k == L"by") { known = true; m.by = v; }
                else if (k == L"from" || k == L"to") { known = true; if (!Value(e.line, target, v)) return false; (k == L"from" ? m.from : m.to) = v; }
                else if (k == L"range") {
                    known = true;
                    const auto w = Words(v);
                    if (w.size() != 2 || !Number(w[0], &m.inLow) || !Number(w[1], &m.inHigh) || m.inLow == m.inHigh) return Fail(e, L"invalid range");
                }
                else if (k == L"smoothing") { known = true; if (!number(L"smoothing", 0, 1, &m.smoothing)) return false; }
                break;
            }
            if (!known) return Fail(e, L"unknown attribute " + k);
        }
        if (m.kind == MotionKind::Keys) {
            // What the keys follow: an input, a clip, a run of their own, or the main timeline.
            const bool own = e.Find(L"duration") != nullptr;
            const Clip *clip = m.clip.empty() ? nullptr : d.FindClip(m.clip);
            if (own + (clip != nullptr) + !m.by.empty() > 1) return Fail(e, L"keys follow one of a duration, a clip and by");
            if (!own && (e.Find(L"repeat") || e.Find(L"delay") || e.Find(L"gap"))) return Fail(e, L"repeat, delay and gap go with a duration");
            if (!m.by.empty() && !Input(e, m.by)) return false;
            if (e.Find(L"smoothing") && m.by.rfind(L"audio.", 0) != 0) return Fail(e, L"only keys by the sound take smoothing");
            if ((e.Find(L"weight") || !m.id.empty()) && !m.add) return Fail(e, L"only additive keys take an id and a weight");
            if (m.add && !numeric) return Fail(e, L"additive keys move a number");
            // What adds is an amount, below nothing as well as above: as much as the property's whole range either way,
            // so that an additive opacity can take a layer from shown to hidden.
            if (m.add && target.type == Type::Number && target.hi - target.lo < kBig) {
                const double span = target.hi - target.lo;
                target.lo = -span;
                target.hi = span;
            }
            const bool input = !m.by.empty() || (clip && !clip->by.empty());
            const double longest = own ? m.duration : clip ? clip->length : d.length;
            if (e.children.empty() || e.children.size() > kMaxKeys) return Fail(e, Format(L"keys hold 1 to %zu keys", kMaxKeys));
            if ((keys += e.children.size()) > kMaxAllKeys) return Fail(e, Format(L"a scene holds at most %zu keys", kMaxAllKeys));
            double last = 0;
            for (const auto &k : e.children) {
                Key key;
                const auto *at = k.Find(L"at"), *value = k.Find(L"value");
                if (k.name != L"key" || !at || !value || !k.children.empty()) return Fail(k, L"a key needs at and value");
                // Along an input, any values in order; in time, from 0 to the length of what they follow.
                const bool first = &k == &e.children.front();
                if (!Number(*at, &key.at) || (!first && key.at <= last) || (!input && (key.at < 0 || key.at > longest)))
                    return Fail(k, input ? L"keys go in order of the input" : L"keys go in order within the length they follow");
                last = key.at;
                if (!Value(k.line, target, *value)) return false;
                key.value = *value;
                if (!ReadEase(k, &key)) return false;
                m.keys.push_back(std::move(key));
            }
            if (!HandlesMoveNumbers(e, target, m.keys)) return false;
        } else if (!e.children.empty()) return Fail(e, L"only keys hold children");
        if ((m.kind == MotionKind::Wave || m.kind == MotionKind::Wander) && (!numeric || m.amplitude.empty() || m.period.empty()))
            return Fail(e, L"wave and wander move a number by an amplitude over a period");
        if (m.kind == MotionKind::Drive) {
            if (m.by.empty() || m.from.empty() || m.to.empty()) return Fail(e, L"drive needs by, from and to");
            if (e.Find(L"smoothing") && m.by.rfind(L"audio.", 0) != 0) return Fail(e, L"only a drive by the sound takes smoothing");
            if (!Input(e, m.by)) return false;
            if (m.by[0] == L'$') {
                const Setting *s = FindSetting(m.by.substr(1));
                if (!e.Find(L"range")) { m.inLow = s->base.min; m.inHigh = s->base.max; }
            } else if (!e.Find(L"range") && m.by == L"date.month") {
                m.inLow = 1; m.inHigh = 12;
            }
        }
        // A weight is set by keys or a drive and moved by waves; adding to it would weigh what adds by itself.
        Prop weight{};
        if (m.add && Weight(m.property, &weight)) return Fail(e, L"a weight is not added to: " + m.property);
        const auto sets = [](const Motion &x) { return x.kind == MotionKind::Drive || (x.kind == MotionKind::Keys && !x.add); };
        for (const auto &other : *out)
            if (other.property == m.property && sets(other) && sets(m)) return Fail(e, L"only one keys or drive sets a property: " + m.property);
        out->push_back(std::move(m));
        return true;
    }

    // What drives a drive, or keys or a clip by an input: a number data name, or a number setting.
    bool Input(const xml::Element &e, const std::wstring &by) {
        if (!by.empty() && by[0] == L'$') {
            const Setting *s = FindSetting(by.substr(1));
            if (s && !s->image && s->base.kind == skin::SettingKind::Number) return true;
        } else if (const DataName *dn = FindData(by); dn && !dn->words) {
            return true;
        }
        return Fail(e, e.name + L" by a number setting or a number data");
    }

    // <clips><clip id length repeat delay gap seed/><clip id by smoothing/></clips>
    bool ReadClips(const xml::Element &e) {
        for (const auto &c : e.children) {
            if (c.name != L"clip" || !c.children.empty()) return Fail(c, L"clips holds <clip/>s");
            if (d.clips.size() == kMaxClips) return Fail(c, L"too many clips");
            Clip clip;
            clip.line = c.line;
            const auto *id = c.Find(L"id");
            if (!id || !IsId(*id) || d.FindClip(*id)) return Fail(c, L"a clip needs a unique id");
            clip.id = *id;
            double seed = 0;
            for (const auto &[k, v] : c.attributes) {
                if (k == L"id") continue;
                const Prop *p = nullptr;
                for (const Prop &q : kClip) if (k == q.name) p = &q;
                if (!p) return Fail(c, L"clip does not take " + k);
                if (k == L"by") {
                    if (!Input(c, v)) return false;
                    clip.by = v;
                    continue;
                }
                if (!Literal(*p, v, {})) return Fail(c, Format(L"%s: invalid value \"%s\"", p->name, v.c_str()));
                if (k == L"length") Number(v, &clip.length);
                else if (k == L"repeat") clip.repeat = (Repeat)IndexOf(kRepeats, v);
                else if (k == L"delay") Number(v, &clip.delay);
                else if (k == L"seed") Number(v, &seed);
                else if (k == L"smoothing") Number(v, &clip.smoothing);
                else if (k == L"gap") {
                    const size_t dash = v.find(L'-', 1);
                    Number(std::wstring_view(v).substr(0, dash), &clip.gapMin);
                    clip.gapMax = clip.gapMin;
                    if (dash != std::wstring::npos) Number(std::wstring_view(v).substr(dash + 1), &clip.gapMax);
                }
            }
            if (!clip.by.empty()) {
                for (const wchar_t *time : {L"length", L"repeat", L"delay", L"gap", L"seed"})
                    if (c.Find(time)) return Fail(c, Format(L"a clip by an input has no %s", time));
            } else if (!c.Find(L"length")) {
                return Fail(c, L"a clip needs a length or by");
            }
            if (c.Find(L"smoothing") && clip.by.rfind(L"audio.", 0) != 0) return Fail(c, L"only a clip by the sound takes smoothing");
            // Its rests are its own: they come from its id, not from where it is written, and `seed` picks others.
            uint32_t own = 0xC11B5EEDu;
            for (wchar_t ch : clip.id) own = Hash(own, (uint32_t)ch);
            clip.seed = Hash(own, (uint32_t)seed);
            d.clips.push_back(std::move(clip));
        }
        return true;
    }

    bool ReadEffect(const xml::Element &e, Node *n) {
        Effect fx; fx.line = e.line;
        const auto *type = e.Find(L"type"), *source = e.Find(L"source");
        if ((type != nullptr) == (source != nullptr)) return Fail(e, L"an effect has a type or a source");
        const EffectSpec *spec = type ? FindEffect(*type) : nullptr;
        if (type && !spec) return Fail(e, L"unknown effect " + *type);
        if (source) {
            const Asset *a = d.FindAsset(*source);
            if (!a || a->kind != AssetKind::EffectShader) return Fail(e, L"an effect's source is an effect shader");
            fx.source = *source;
        } else fx.type = *type;
        const Prop mask{L"mask", Type::Asset, 0, 0, nullptr, false, L""};
        for (const auto &[k, v] : e.attributes) {
            if (k == L"type" || k == L"source") continue;
            if (k == L"id") { if (!IsId(v) || !ids.insert(v).second) return Fail(e, L"ids must be unique"); fx.id = v; }
            else if (k == L"mask") { if (!Value(e.line, mask, v, {AssetKind::Mask})) return false; fx.mask = v; }
            else if (k == L"when") { if (!CheckCondition(e.line, v, false)) return false; fx.when = v; }
            else if (k == L"hidden") { if (v != L"true") return Fail(e, L"hidden is true or not written"); fx.hidden = true; }
            else if (const Prop *every = std::find_if(std::begin(kEffect), std::end(kEffect), [&](const Prop &q) { return k == q.name; });
                     every != std::end(kEffect)) {
                if (!Value(e.line, *every, v)) return false;
                fx.params.emplace_back(k, v);
            } else if (spec) {
                const Prop *p = nullptr;
                for (const auto &q : spec->props) if (k == q.name) p = &q;
                if (!p) return Fail(e, Format(L"%s does not take %s", spec->type, k.c_str()));
                if (!Value(e.line, *p, v)) return false;
                fx.params.emplace_back(k, v);
            } else return Fail(e, L"unknown attribute " + k);
        }
        if (source) {
            const Prop vec{L"param", Type::Vector, -kBig, kBig, nullptr, true, L""};
            std::set<std::wstring> slots;
            for (const auto &c : e.children) {
                const auto *slot = c.Find(L"slot"), *value = c.Find(L"value");
                long long index = -1;
                if (c.name != L"param" || c.attributes.size() != 2 || !slot || !value || !c.children.empty() ||
                    !ParseInt(*slot, &index) || index < 0 || index > 15 || *slot != std::to_wstring(index) || !slots.insert(*slot).second)
                    return Fail(c, L"a param has a slot 0-15 and a value");
                if (!Value(c.line, vec, *value)) return false;
                fx.params.emplace_back(*slot, *value);
            }
        } else if (!e.children.empty()) return Fail(e, L"a built-in effect holds no children");
        n->effects.push_back(std::move(fx));
        return ++effects <= kMaxEffects || Fail(e, L"too many effects");
    }

    static bool IsMotion(const xml::Element &e) { return e.name == L"keys" || e.name == L"wave" || e.name == L"wander" || e.name == L"drive"; }

    // <bone id ...>: how a bone of the layer's rig is held and moved. Whether the rig has it is known only
    // with the rig's file (CheckRigs).
    bool ReadBone(const xml::Element &e, Node *n) {
        if (!n->Find(L"rig")) return Fail(e, L"a bone needs a layer with a rig");
        Bone b; b.line = e.line;
        const auto *id = e.Find(L"id");
        if (!id || !IsId(*id)) return Fail(e, L"a bone needs its id");
        b.id = *id;
        for (const Bone &other : n->bones) if (other.id == b.id) return Fail(e, L"one <bone> for a bone: " + b.id);
        if (n->bones.size() == rig::kMaxBones) return Fail(e, L"too many bones");
        auto find = [](const Prop *begin, const Prop *end, const std::wstring &name) {
            for (const Prop *p = begin; p != end; ++p) if (name == p->name) return p;
            return (const Prop *)nullptr;
        };
        for (const auto &[k, v] : e.attributes) {
            if (k == L"id") continue;
            const Prop *p = find(std::begin(kBone), std::end(kBone), k);
            if (!p) return Fail(e, L"bone does not take " + k);
            if (!Value(e.line, *p, v)) return false;
            b.pose.emplace_back(k, v);
        }
        for (const auto &c : e.children) {
            if (IsMotion(c)) continue;  // read once it is known whether there is a sway to move
            if (c.name != L"sway") return Fail(c, L"bone cannot hold " + c.name);
            if (b.sways || !c.children.empty()) return Fail(c, L"a bone has one <sway>, with nothing in it");
            b.sways = true;
            for (const auto &[k, v] : c.attributes) {
                const Prop *p = find(std::begin(kSway), std::end(kSway), k);
                if (!p) return Fail(c, L"sway does not take " + k);
                Prop taken = *p;
                // A number setting may stand for a whole number: its value is rounded.
                if (!v.empty() && v[0] == L'$' && taken.type == Type::Integer) taken.type = Type::Number;
                if (!Value(c.line, taken, v)) return false;
                b.sway.emplace_back(k, v);
            }
        }
        Tracks(e);
        for (const auto &c : e.children) {
            if (!IsMotion(c)) continue;
            if (b.motions.size() == kMaxMotionsPerNode) return Fail(c, L"too many motions on one bone");
            if (!ReadMotion(c, nullptr, &b.motions, &b)) return false;
        }
        n->bones.push_back(std::move(b));
        return true;
    }

    // <shape id weight>: how much the layer shows of a shape of its rig. Whether the rig has it is known only with the
    // rig's file (CheckRigs).
    bool ReadShape(const xml::Element &e, Node *n) {
        if (!n->Find(L"rig")) return Fail(e, L"a shape needs a layer with a rig");
        Shape s;
        s.line = e.line;
        const auto *id = e.Find(L"id");
        if (!id || !IsId(*id)) return Fail(e, L"a shape needs its id");
        s.id = *id;
        for (const Shape &other : n->shapes) if (other.id == s.id) return Fail(e, L"one <shape> for a shape: " + s.id);
        if (n->shapes.size() == rig::kMaxShapes) return Fail(e, L"too many shapes");
        for (const auto &[k, v] : e.attributes) {
            if (k == L"id") continue;
            if (k != L"weight") return Fail(e, L"shape does not take " + k);
            if (!Value(e.line, kShape[0], v)) return false;
            s.weight = v;
        }
        Tracks(e);
        for (const auto &c : e.children) {
            if (!IsMotion(c)) return Fail(c, L"shape cannot hold " + c.name);
            if (s.motions.size() == kMaxMotionsPerNode) return Fail(c, L"too many motions on one shape");
            if (!ReadMotion(c, nullptr, &s.motions, nullptr, &s)) return false;
        }
        n->shapes.push_back(std::move(s));
        return true;
    }

    // A rig bends the picture its mesh was made over: one the author named, or chose between by a setting.
    // A picture the person puts in has another outline.
    bool SuitsRig(const xml::Element &e, const Node &n) {
        const std::wstring &source = *n.Find(L"source");
        std::vector<std::wstring> named{source};
        if (source[0] == L'$') {
            const Setting *s = FindSetting(source.substr(1));
            named.clear();
            if (s && !s->image) for (const auto &o : s->base.options) named.push_back(o.value);
        }
        bool suits = !named.empty();
        for (const auto &id : named) {
            const Asset *a = d.FindAsset(id);
            suits = suits && a && (a->kind == AssetKind::Image || a->kind == AssetKind::Frames);
        }
        return suits || Fail(e, L"a rig bends a layer whose source is an <image> or <frames> of the scene's own");
    }

    // Particles born where a mask is bright have that mask, and only they do: emit="mask", or a setting that can say
    // so, goes with an emit-mask.
    bool EmitMask(const xml::Element &e, const Node &n) {
        bool masked = false;
        if (const auto *emit = n.Find(L"emit")) {
            if ((*emit)[0] != L'$') masked = *emit == L"mask";
            else if (const Setting *s = FindSetting(emit->substr(1)))
                for (const auto &o : s->base.options) masked = masked || o.value == L"mask";
        }
        if (masked != (n.Find(L"emit-mask") != nullptr))
            return Fail(e, masked ? L"particles born on a mask need an emit-mask" : L"emit-mask goes with emit=\"mask\"");
        return true;
    }

    // <over-life property="size|opacity|color"><key at value ease/>...</over-life>: what a particle's size, opacity or
    // colour is multiplied by as it goes through its life, `at` 0 at its birth to 1 at its end. One for each of them,
    // in place of the older size-end, opacity-end or color-end.
    bool ReadLife(const xml::Element &e, Node *n) {
        Motion m;
        m.line = e.line;
        const auto *property = e.Find(L"property");
        if (!property || e.attributes.size() != 1 || !InWords(kLives, *property)) return Fail(e, L"over-life has a property: size, opacity or color");
        m.property = *property;
        for (const Motion &other : n->lives)
            if (other.property == m.property) return Fail(e, L"one over-life for each of size, opacity and color");
        if (n->Find(m.property + L"-end")) return Fail(e, Format(L"%s-end or an over-life curve for %s, not both", m.property.c_str(), m.property.c_str()));
        const Prop &target = kLifeValues[IndexOf(kLives, m.property)];
        if (e.children.empty() || e.children.size() > kMaxLifeKeys) return Fail(e, Format(L"over-life holds 1 to %zu keys", kMaxLifeKeys));
        if ((keys += e.children.size()) > kMaxAllKeys) return Fail(e, Format(L"a scene holds at most %zu keys", kMaxAllKeys));
        for (const auto &k : e.children) {
            Key key;
            const auto *at = k.Find(L"at"), *value = k.Find(L"value");
            if (k.name != L"key" || !at || !value || !k.children.empty()) return Fail(k, L"a key needs at and value");
            if (!Number(*at, &key.at) || key.at < 0 || key.at > 1 || (!m.keys.empty() && key.at <= m.keys.back().at))
                return Fail(k, L"over-life keys go in order from 0 to 1");
            if (!Value(k.line, target, *value)) return false;
            key.value = *value;
            if (!ReadEase(k, &key)) return false;
            m.keys.push_back(std::move(key));
        }
        if (!HandlesMoveNumbers(e, target, m.keys)) return false;
        n->lives.push_back(std::move(m));
        return true;
    }

    bool ReadNode(const xml::Element &e, size_t depth, Node *out) {
        Node n; n.line = e.line;
        if (e.name == L"layer") n.kind = NodeKind::Layer;
        else if (e.name == L"fill") n.kind = NodeKind::Fill;
        else if (e.name == L"particles") n.kind = NodeKind::Particles;
        else if (e.name == L"group") n.kind = NodeKind::Group;
        else return Fail(e, L"unknown element " + e.name);
        if (++nodes > kMaxNodes) return Fail(e, L"too many nodes");
        if (n.kind == NodeKind::Group && depth >= kMaxNesting) return Fail(e, L"groups nest at most four deep");
        if (n.kind == NodeKind::Particles && ++emitters > kMaxEmitters) return Fail(e, L"too many particle emitters");
        const Prop *own = nullptr, *ownEnd = nullptr;
        if (n.kind == NodeKind::Layer) { own = std::begin(kLayer); ownEnd = std::end(kLayer); }
        else if (n.kind == NodeKind::Fill) { own = std::begin(kFill); ownEnd = std::end(kFill); }
        else if (n.kind == NodeKind::Particles) { own = std::begin(kParticles); ownEnd = std::end(kParticles); }
        std::vector<AssetKind> sources;
        if (n.kind == NodeKind::Layer) sources = {AssetKind::Image, AssetKind::Frames, AssetKind::Video, AssetKind::Lottie, AssetKind::LayerShader};
        else if (n.kind == NodeKind::Particles) sources = {AssetKind::Image, AssetKind::Frames};
        for (const auto &[k, v] : e.attributes) {
            if (k == L"id") { if (!IsId(v) || !ids.insert(v).second) return Fail(e, L"ids must be unique"); n.id = v; continue; }
            if (k == L"when") { if (!CheckCondition(e.line, v, false)) return false; n.attributes.emplace_back(k, v); continue; }
            if (k == L"hidden") { if (v != L"true") return Fail(e, L"hidden is true or not written"); n.attributes.emplace_back(k, v); continue; }
            const Prop *p = nullptr;
            for (const Prop &q : kCommon) if (k == q.name) p = &q;
            for (const Prop *q = own; q && q != ownEnd; ++q) if (k == q->name) p = q;
            if (!p) return Fail(e, Format(L"%s does not take %s", e.name.c_str(), k.c_str()));
            if (p->type == Type::Attach) {
                if (!Literal(*p, v, {})) return Fail(e, L"attach: a layer's id, or layer/bone: " + v);
            } else if (p->type == Type::Asset && k == L"rig") {
                if (!Literal(*p, v, {AssetKind::Rig})) return Fail(e, L"rig: not a <rig> asset: " + v);
            } else if (!Value(e.line, *p, v, k == L"mask" || k == L"emit-mask" ? std::vector<AssetKind>{AssetKind::Mask} : sources)) return false;
            n.attributes.emplace_back(k, v);
        }
        if (n.kind == NodeKind::Layer && !n.Find(L"source")) return Fail(e, L"a layer needs a source");
        if (n.Find(L"rig") && !SuitsRig(e, n)) return false;
        if (n.kind == NodeKind::Particles) {
            double most = 2000;
            if (const auto *m = n.Find(L"max")) Number(*m, &most);
            particles += (size_t)most;
            if (particles > kMaxParticles) return Fail(e, L"too many particles in all");
            if (!EmitMask(e, n)) return false;
        }
        // Children: effects first is not required; nodes only inside groups.
        std::set<std::wstring> slots;
        for (const auto &c : e.children) {
            if (c.name == L"effect") {
                if (n.effects.size() == kMaxEffectsPerNode) return Fail(c, L"too many effects on one node");
                if (!ReadEffect(c, &n)) return false;
            } else if (c.name == L"param" || c.name == L"slot") {
                const auto *src = n.Find(L"source");
                const Asset *a = src && (*src)[0] != L'$' ? d.FindAsset(*src) : nullptr;
                const bool param = c.name == L"param" && a && a->kind == AssetKind::LayerShader;
                const bool slot = c.name == L"slot" && a && a->kind == AssetKind::Lottie;
                const auto *key = c.Find(param ? L"slot" : L"id"), *value = c.Find(L"value");
                long long index = -1;
                if ((!param && !slot) || c.attributes.size() != 2 || !key || !value || !c.children.empty() ||
                    (param ? !ParseInt(*key, &index) || index < 0 || index > 15 || *key != std::to_wstring(index) : !IsId(*key)) ||
                    !slots.insert(*key).second)
                    return Fail(c, L"a shader layer takes <param slot value>, a Lottie layer <slot id value>");
                const Prop vec{L"value", Type::Vector, -kBig, kBig, nullptr, true, L""};
                if (!Value(c.line, vec, *value)) return false;
                n.params.emplace_back(*key, *value);
            } else if (c.name == L"bone" && n.kind == NodeKind::Layer) {
                if (!ReadBone(c, &n)) return false;
            } else if (c.name == L"over-life" && n.kind == NodeKind::Particles) {
                if (!ReadLife(c, &n)) return false;
            } else if (c.name == L"shape" && n.kind == NodeKind::Layer) {
                if (!ReadShape(c, &n)) return false;
            } else if (IsMotion(c)) {
                continue;  // read once the effects and params they may target are known
            } else if (n.kind == NodeKind::Group) {
                Node child;
                if (!ReadNode(c, depth + 1, &child)) return false;
                n.children.push_back(std::move(child));
            } else return Fail(c, Format(L"%s cannot hold %s", e.name.c_str(), c.name.c_str()));
        }
        Tracks(e);
        for (const auto &c : e.children)
            if (IsMotion(c)) {
                if (n.motions.size() == kMaxMotionsPerNode) return Fail(c, L"too many motions on one node");
                if (!ReadMotion(c, &n, &n.motions)) return false;
            }
        *out = std::move(n);
        return true;
    }

    // Whether every node that is attached is so to a layer with a rig, and it can be told where each one is: one that
    // depends on where another is, as one in a group or attached does, must not be what that depends on in turn.
    bool Attaching() {
        struct At {
            const Node *node = nullptr;
            int parent = -1, host = -1, depth = -1;  // depth: how many are attached one to another down to it; -2 while that is worked out
        };
        std::vector<At> all;
        std::map<std::wstring, int> byId;
        const std::function<void(const std::vector<Node> &, int)> walk = [&](const std::vector<Node> &list, int parent) {
            for (const Node &n : list) {
                const int i = (int)all.size();
                all.push_back({&n, parent});
                if (!n.id.empty()) byId[n.id] = i;
                walk(n.children, i);
            }
        };
        walk(d.nodes, -1);
        const auto fail = [&](const Node &n, const std::wstring &why) { return Fail(n.line, L"attach: " + why); };
        for (At &a : all) {
            const Node::Attached to = a.node->AttachedTo();
            if (!to) continue;
            const auto it = byId.find(to.layer);
            if (it == byId.end()) return fail(*a.node, L"there is no layer " + to.layer);
            const Node &host = *all[it->second].node;
            if (host.kind != NodeKind::Layer || !host.Find(L"rig")) return fail(*a.node, to.layer + L" is not a layer with a rig");
            a.host = it->second;
        }
        const std::function<int(int)> depth = [&](int i) {
            At &a = all[i];
            if (a.depth != -1) return a.depth;  // -2 when it goes round
            a.depth = -2;
            const int within = a.parent < 0 ? 0 : depth(a.parent), on = a.host < 0 ? 0 : depth(a.host);
            if (within == -2 || on == -2) return -2;
            return all[i].depth = std::max(within, a.host < 0 ? 0 : on + 1);
        };
        for (size_t i = 0; i < all.size(); ++i) {
            const int deep = depth((int)i);
            if (deep == -2) return fail(*all[i].node, L"it would move with itself: " + all[i].node->id);
            if (deep > (int)kMaxAttached) return fail(*all[i].node, L"at most four are attached one to another");
        }
        // What is in a group that is attached goes with that, and may besides only with something else that does.
        for (const At &a : all)
            for (int g = a.host < 0 ? -1 : a.parent; g >= 0; g = all[g].parent) {
                if (all[g].host < 0) continue;
                int up = a.host;
                while (up >= 0 && up != g) up = all[up].parent;
                if (up < 0) return fail(*a.node, L"in a group that is attached, only to a layer of that group");
            }
        return true;
    }

    // <greeting sounds="a b" volume="0.8"/>: the defaults of the theme's greeting. Literal values only:
    // the user changes the greeting with AnimeLogon's own controls, not through the scene's settings.
    bool ReadGreeting(const xml::Element &e) {
        if (d.greeting.declared) return Fail(e, L"one <greeting>");
        if (!e.children.empty()) return Fail(e, L"a greeting has no children");
        Greeting g;
        g.declared = true;
        g.line = e.line;
        for (const auto &[k, v] : e.attributes) {
            if (k == L"sounds") {
                for (const std::wstring &id : Words(v)) {
                    const Asset *a = d.FindAsset(id);
                    if (!a || a->kind != AssetKind::Sound) return Fail(e, L"sounds: not a <sound> asset: " + id);
                    if (std::find(g.sounds.begin(), g.sounds.end(), id) != g.sounds.end()) return Fail(e, L"sounds: repeated " + id);
                    g.sounds.push_back(id);
                }
            } else if (k == L"volume") {
                if (!Number(v, &g.volume) || g.volume < 0 || g.volume > 1) return Fail(e, L"volume: a number from 0 to 1");
            } else {
                return Fail(e, L"unknown attribute " + k);
            }
        }
        if (g.sounds.empty()) return Fail(e, L"a greeting names at least one sound");
        d.greeting = std::move(g);
        return true;
    }

    bool Run() {
        const auto &root = d.xml;
        const auto *format = root.Find(L"format");
        if (root.name != L"scene" || !format) return Fail(root, L"expected a scene");
        // Format 2 is read as 3: nothing it can say means anything else there. Format 4 is 3 with `hdr`, which this
        // reads in a scene that says 3 as well.
        if (*format != L"3" && *format != L"2" && *format != L"4") {
            double v = 0;
            newer = Number(*format, &v) && v > kHighlightFormat;
            if (newer) return Fail(root, L"this scene needs a newer AnimeLogon");
            return Fail(root, L"expected scene format 3");
        }
        double w = 1920, h = 1080;
        for (const auto &[k, v] : root.attributes) {
            if (k == L"format") continue;
            if (k == L"name") { if (!Label(v, 64)) return Fail(root, L"invalid name"); d.name = v; }
            else if (k == L"author") { if (!v.empty() && !Label(v, 64)) return Fail(root, L"invalid author"); d.author = v; }
            else if (k == L"width" || k == L"height") {
                double n = 0;
                if (!Number(v, &n) || n < 16 || n > 16384 || n != std::floor(n)) return Fail(root, L"invalid stage size");
                (k == L"width" ? w : h) = n;
            } else if (k == L"still") { if (!Number(v, &d.still) || d.still < 0 || d.still > 3600) return Fail(root, L"invalid still"); }
            else if (k == L"length") { if (!Literal(kLength, v, {})) return Fail(root, L"invalid length"); Number(v, &d.length); }
            else return Fail(root, L"unknown attribute " + k);
        }
        if (d.name.empty()) return Fail(root, L"a scene needs a name");
        d.width = (int)w; d.height = (int)h;
        size_t settings = 0, assets = 0, cameras = 0, clips = 0;
        for (const auto &e : root.children) {
            if (e.name == L"settings") { if (++settings > 1 || !e.attributes.empty() || !Settings(e)) return error.empty() ? Fail(e, L"one <settings>") : false; }
            else if (e.name == L"assets") { if (++assets > 1 || !e.attributes.empty() || !Assets(e)) return error.empty() ? Fail(e, L"one <assets>") : false; }
        }
        // Clips can follow a setting, and keys anywhere can follow a clip.
        for (const auto &e : root.children)
            if (e.name == L"clips" && (++clips > 1 || !e.attributes.empty() || !ReadClips(e))) return error.empty() ? Fail(e, L"one <clips>") : false;
        for (const auto &st : d.settings)
            if (st.image) {
                const Asset *a = d.FindAsset(st.base.fallback);
                if (!a || a->kind != AssetKind::Image) return Fail(root, L"an image setting's default is an image asset: " + st.base.id);
            }
        bool any = false;
        for (const auto &e : root.children) {
            if (e.name == L"settings" || e.name == L"assets" || e.name == L"clips") continue;
            if (e.name == L"greeting") {
                if (!ReadGreeting(e)) return false;
                continue;
            }
            if (e.name == L"camera") {
                if (++cameras > 1 || !e.attributes.empty()) return Fail(e, L"one <camera> without attributes");
                Tracks(e);
                for (const auto &c : e.children) {
                    if (!IsMotion(c)) return Fail(c, L"the camera holds motions");
                    if (d.camera.size() == kMaxMotionsPerNode) return Fail(c, L"too many motions on the camera");
                    if (!ReadMotion(c, nullptr, &d.camera)) return false;
                }
                continue;
            }
            Node n;
            if (!ReadNode(e, 0, &n)) return false;
            d.nodes.push_back(std::move(n));
            any = true;
        }
        if (!any) return Fail(root, L"a scene draws at least one node");
        return Attaching();
    }
};

// --- evaluation -------------------------------------------------------------------------------

std::wstring Resolve(const Document &d, const Values &values, const std::wstring &v) {
    if (v.empty() || v[0] != L'$') return v;
    const Setting *s = d.FindSetting(v.substr(1));
    if (!s) return {};
    const std::wstring chosen = ValueOf(d, values, s->base.id);
    // The picture the user chose comes to the renderer as its own file (ChosenName); the node keeps
    // the default's box.
    if (s->image) return s->base.fallback;
    if (s->base.kind == skin::SettingKind::Toggle) return chosen == L"on" ? s->base.options[0].value : s->base.options[1].value;
    return chosen;
}
std::array<float, 4> Vec(const std::wstring &literal) {
    std::array<float, 4> out{};
    const auto c = Components(literal);
    std::copy(c.begin(), c.begin() + std::min<size_t>(4, c.size()), out.begin());
    return out;
}
// One of the sound's measures: as it is heard at smoothing 0, else between the two nearest of what came in.
double Heard(const Inputs &in, size_t measure, double smoothing) {
    const double as = in.audio[measure], half = in.audioSmoothed[0][measure], all = in.audioSmoothed[1][measure];
    if (smoothing <= 0) return as;
    return smoothing <= 0.5 ? as + (half - as) * smoothing * 2 : half + (all - half) * (smoothing * 2 - 1);
}
double DataNumber(const Inputs &in, const std::wstring &name, bool *known, double smoothing = 0) {
    *known = true;
    if (name == L"time") return in.time;
    if (name == L"clock.day") return in.day;
    if (name == L"wake") return in.wake;
    if (name == L"date.month") return in.month;
    if (name == L"battery.level") { *known = in.battery >= 0; return std::max(0.0, in.battery); }
    if (name == L"media.progress") { *known = in.progress >= 0; return std::max(0.0, in.progress); }
    if (name == L"audio.level") return Heard(in, 0, smoothing);
    if (name == L"audio.bass") return Heard(in, 1, smoothing);
    if (name == L"audio.mid") return Heard(in, 2, smoothing);
    if (name == L"audio.treble") return Heard(in, 3, smoothing);
    *known = false;
    return 0;
}
std::wstring DataWord(const Inputs &in, const std::wstring &name) {
    if (name == L"clock.period") return Period(in);
    if (name == L"date.season") return Season(in);
    if (name == L"battery.state") return in.batteryState;
    if (name == L"power.source") return in.powerSource;
    if (name == L"media.state") return in.mediaState;
    return {};
}
bool Holds(const Document &d, const Values &values, const Inputs &in, const std::wstring &when) {
    if (when.empty()) return true;
    Condition c;
    if (!SplitCondition(when, &c)) return false;
    bool result = false;
    if (c.setting) {
        const std::wstring v = ValueOf(d, values, c.name);
        result = c.op == 0 ? v == L"on" : (c.op == 1) == (v == c.word);
    } else if (const DataName *dn = FindData(c.name); dn && dn->words) {
        const std::wstring w = DataWord(in, c.name);
        result = c.op == 0 ? w != L"none" && !w.empty() : (c.op == 1) == (w == c.word);
    } else {
        bool known = false;
        DataNumber(in, c.name, &known);
        result = known;
    }
    return c.negate ? !result : result;
}

// Where along a cubic whose x goes from 0 to 1 by way of x1 and x2 its x is u: the cubic's own parameter, 0 to 1.
double ParameterAt(double x1, double x2, double u) {
    auto bx = [&](double s) { return 3 * (1 - s) * (1 - s) * s * x1 + 3 * (1 - s) * s * s * x2 + s * s * s; };
    double lo = 0, hi = 1, s = u;
    for (int i = 0; i < 40; ++i) { s = (lo + hi) / 2; if (bx(s) < u) lo = s; else hi = s; }
    return s;
}
// The value a part `u` of the way from a key at `from` to one at `to`, whose stretch has `handles` (Key).
double Between(const std::array<double, 4> &handles, double from, double to, double u) {
    const double s = ParameterAt(handles[0], handles[2], u), r = 1 - s;
    return r * r * r * from + 3 * r * r * s * (from + handles[1]) + 3 * r * s * s * (to + handles[3]) + s * s * s * to;
}
double Ease01(const Key &k, double u) {
    switch (k.ease) {
    case Ease::Linear: return u;
    case Ease::Smooth: return u * u * (3 - 2 * u);
    case Ease::In: return u * u;
    case Ease::Out: return 1 - (1 - u) * (1 - u);
    case Ease::Step: return u < 1 ? 0 : 1;
    case Ease::Bezier: {
        // Solve x(s) = u on the cubic from (0,0) to (1,1) through the two control points, then take y(s).
        const double y1 = k.bezier[1], y2 = k.bezier[3], s = ParameterAt(k.bezier[0], k.bezier[2], u);
        return 3 * (1 - s) * (1 - s) * s * y1 + 3 * (1 - s) * s * s * y2 + s * s * s;
    }
    }
    return u;
}

}  // namespace

// Where a run of `length` seconds is at time t. Without a gap it repeats as asked (bounce goes there
// and back); with a gap each run plays once (bounce: there and back) and then rests at its start for
// a pseudo-random time between gapMin and gapMax, worked out without stepping through earlier runs.
double Local(double t, double length, Repeat repeat, double delay, double gapMin, double gapMax, uint32_t seed) {
    t -= delay;
    if (t <= 0 || length <= 0) return 0;
    const double run = repeat == Repeat::Bounce ? 2 * length : length;
    auto fold = [&](double u) { return repeat == Repeat::Bounce && u > length ? 2 * length - u : u; };
    if (gapMax <= 0) {
        if (repeat == Repeat::Once) return std::min(t, length);
        return fold(std::fmod(t, run));
    }
    const double mid = (gapMin + gapMax) / 2, half = (gapMax - gapMin) / 2, slot = run + mid;
    const long long k = (long long)std::floor(t / slot);
    const double start = k * slot + half * Unit(seed, k);
    return t >= start && t < start + run ? fold(t - start) : 0;
}

namespace {
double Noise1(double x, uint32_t seed) {
    const double i = std::floor(x), f = x - i;
    const double a = Unit(seed, (long long)i), b = Unit(seed, (long long)i + 1);
    const double s = f * f * (3 - 2 * f);
    return (a + (b - a) * s) * 2 - 1;
}

struct Evaluator {
    const Document &d;
    const Values &values;
    const Inputs &in;
    uint32_t order = 0;
    bool everything = false;  // place nodes whose condition does not hold as well, as if it did
    bool all = false;         // place them, not shown
    bool still = false;       // without motions (AtRest)

    double Num(const std::wstring &v) { const auto c = Components(Resolve(d, values, v)); return c.empty() ? 0 : c[0]; }

    // An input's value now: a number setting's, or a number data's, which may not be `known` (no battery).
    double Input(const std::wstring &by, double smoothing, bool *known) {
        *known = true;
        if (by[0] == L'$') return Num(by);
        return DataNumber(in, by, known, smoothing);
    }

    // Where along its keys a <keys> is now: seconds into what it follows, or the value of its input.
    double Along(const Motion &m, uint32_t seed, bool *known) {
        *known = true;
        if (!m.by.empty()) return Input(m.by, m.smoothing, known);
        if (const Clip *c = m.clip.empty() ? nullptr : d.FindClip(m.clip)) {
            if (!c->by.empty()) return Input(c->by, c->smoothing, known);
            // A clip's rests come from its own seed, so that all its keys rest and run together.
            return Local(in.time, c->length, c->repeat, c->delay, c->gapMin, c->gapMax, c->seed);
        }
        if (m.duration > 0) return Local(in.time, m.duration, m.repeat, m.delay, m.gapMin, m.gapMax, seed);
        return Local(in.time, d.length, Repeat::Loop, 0, 0, 0, 0);
    }

    // The keys' value at `t`: held at the first key before it and at the last after it; between two keys, eased
    // as the earlier one says.
    std::array<float, 4> KeysAt(const Motion &m, double t, size_t width) {
        size_t a = 0;
        for (size_t i = 0; i < m.keys.size(); ++i) if (m.keys[i].at <= t) a = i;
        size_t b = a;
        for (size_t i = 0; i < m.keys.size(); ++i) if (m.keys[i].at > t) { b = i; break; }
        const Key &ka = m.keys[a], &kb = m.keys[b];
        const auto va = Vec(Resolve(d, values, ka.value)), vb = Vec(Resolve(d, values, kb.value));
        std::array<float, 4> out{};
        if (ka.ease == Ease::Auto && b != a && kb.at > ka.at) {
            // A cubic between the two keys, leaving each at the slope Slope() gives it there.
            const double dt = kb.at - ka.at, u = std::clamp((t - ka.at) / dt, 0.0, 1.0), u2 = u * u, u3 = u2 * u;
            const double h00 = 2 * u3 - 3 * u2 + 1, h10 = u3 - 2 * u2 + u, h01 = 3 * u2 - 2 * u3, h11 = u3 - u2;
            for (size_t c = 0; c < width; ++c)
                out[c] = (float)(h00 * va[c] + h10 * dt * Slope(m, a, c) + h01 * vb[c] + h11 * dt * Slope(m, b, c));
            return out;
        }
        if (ka.handles && b != a && kb.at > ka.at) {
            // Only where the values are one number (HandlesMoveNumbers).
            out[0] = (float)Between(*ka.handles, va[0], vb[0], std::clamp((t - ka.at) / (kb.at - ka.at), 0.0, 1.0));
            return out;
        }
        const double u = b == a || kb.at <= ka.at ? 0 : Ease01(ka, std::clamp((t - ka.at) / (kb.at - ka.at), 0.0, 1.0));
        for (size_t c = 0; c < width; ++c) out[c] = (float)(va[c] + (vb[c] - va[c]) * u);
        return out;
    }
    // The slope at key i of an automatic ease, in value a second (or a unit of input): flat at the first and last
    // key and where the values turn; elsewhere that of the line between the keys either side, made no steeper than
    // three times either side's own, so that the curve never goes past a key (Fritsch and Carlson).
    double Slope(const Motion &m, size_t i, size_t component) {
        if (i == 0 || i + 1 >= m.keys.size()) return 0;
        const Key &p = m.keys[i - 1], &k = m.keys[i], &n = m.keys[i + 1];
        const double vp = Vec(Resolve(d, values, p.value))[component], vk = Vec(Resolve(d, values, k.value))[component],
                     vn = Vec(Resolve(d, values, n.value))[component];
        const double before = (vk - vp) / (k.at - p.at), after = (vn - vk) / (n.at - k.at);
        if (before * after <= 0) return 0;
        const double s = (vn - vp) / (n.at - p.at), most = 3 * std::min(std::abs(before), std::abs(after));
        return std::clamp(s, -most, most);
    }
    // A curve over a particle's life, worked out at kLifeSamples places from its birth (0) to its end (1): held at the
    // first key before it and at the last after it, and eased between keys as keys in time are (KeysAt). Each key's
    // value is read once.
    std::vector<std::array<float, 4>> Life(const Motion &m, size_t width) {
        std::vector<std::array<float, 4>> v;
        for (const Key &k : m.keys) v.push_back(Vec(Resolve(d, values, k.value)));
        const size_t last = m.keys.size() - 1;
        const auto slope = [&](size_t i, size_t c) {
            if (i == 0 || i == last) return 0.0;
            const double before = (v[i][c] - v[i - 1][c]) / (m.keys[i].at - m.keys[i - 1].at), after = (v[i + 1][c] - v[i][c]) / (m.keys[i + 1].at - m.keys[i].at);
            if (before * after <= 0) return 0.0;
            const double s = (v[i + 1][c] - v[i - 1][c]) / (m.keys[i + 1].at - m.keys[i - 1].at), most = 3 * std::min(std::abs(before), std::abs(after));
            return std::clamp(s, -most, most);
        };
        std::vector<std::array<float, 4>> out(kLifeSamples);
        size_t a = 0;
        for (size_t i = 0; i < kLifeSamples; ++i) {
            const double t = i / (double)(kLifeSamples - 1);
            while (a < last && m.keys[a + 1].at <= t) ++a;
            const size_t b = a < last && m.keys[a].at <= t ? a + 1 : a;
            const Key &ka = m.keys[a], &kb = m.keys[b];
            if (b == a || t <= ka.at) {
                out[i] = v[t < ka.at ? 0 : a];
                continue;
            }
            const double dt = kb.at - ka.at, u = std::clamp((t - ka.at) / dt, 0.0, 1.0);
            for (size_t c = 0; c < width; ++c) {
                if (ka.ease == Ease::Auto) {
                    const double u2 = u * u, u3 = u2 * u;
                    out[i][c] = (float)((2 * u3 - 3 * u2 + 1) * v[a][c] + (u3 - 2 * u2 + u) * dt * slope(a, c) + (3 * u2 - 2 * u3) * v[b][c] +
                                        (u3 - u2) * dt * slope(b, c));
                } else if (ka.handles) {
                    out[i][c] = (float)Between(*ka.handles, v[a][c], v[b][c], u);
                } else {
                    out[i][c] = (float)(v[a][c] + (v[b][c] - v[a][c]) * Ease01(ka, u));
                }
            }
        }
        return out;
    }
    // An additive keys' weight now: as written or set by a setting, moved by what moves "<id>.weight", within 0..1.
    double Weight(const std::vector<Motion> &motions, uint32_t salt, const Motion &m) {
        auto w = Vec(Resolve(d, values, m.weight.empty() ? std::wstring(L"1") : m.weight));
        if (!m.id.empty()) Move(motions, salt, m.id + L".weight", &w, 1);
        return std::clamp((double)w[0], 0.0, 1.0);
    }

    // Applies every motion aimed at `property` to `value`, which comes in as written (or its default). The order is
    // the same whatever order they are written in:
    //   1. the one <keys> or <drive> that sets the property, if there is one, replaces the value;
    //   2. each additive <keys add="true"> adds its value times its weight;
    //   3. each <wave> and <wander> adds its own.
    // A <keys> is first worked out where it is along what it follows (Along), then between its keys (KeysAt).
    // Every motion's pseudo-random numbers come from `salt`, the property it moves and how many motions of that
    // property come before it; a clip's from the clip.
    // At rest (AtRest) only step 1 is taken, with the first key or the drive's `from`.
    void Move(const std::vector<Motion> &motions, uint32_t salt, const std::wstring &property, std::array<float, 4> *value, size_t width) {
        for (int step = 1; step <= 3; ++step)
            for (size_t i = 0; i < motions.size(); ++i) {
                const Motion &m = motions[i];
                if (m.property != property) continue;
                const int its = m.kind == MotionKind::Drive || (m.kind == MotionKind::Keys && !m.add) ? 1 : m.kind == MotionKind::Keys ? 2 : 3;
                if (its != step) continue;
                Apply(motions, salt, i, value, width);
            }
    }

    // One motion, the i-th of `motions`, applied to `value` as its kind says (Move gives the order).
    void Apply(const std::vector<Motion> &motions, uint32_t salt, size_t i, std::array<float, 4> *value, size_t width) {
        const Motion &m = motions[i];
        // Not from its place among all of them: adding or taking away a motion of another property leaves its
        // wandering and its rests as they were.
        uint32_t seed = salt, nth = 1;
        for (wchar_t c : m.property) seed = Hash(seed, (uint32_t)c);
        for (size_t j = 0; j < i; ++j) nth += motions[j].property == m.property;
        seed = Hash(seed, nth);
        if (still) {
            if ((m.kind != MotionKind::Keys && m.kind != MotionKind::Drive) || m.add) return;
            const auto v = Vec(Resolve(d, values, m.kind == MotionKind::Keys ? m.keys.front().value : m.from));
            for (size_t c = 0; c < width; ++c) (*value)[c] = v[c];
            return;
        }
        switch (m.kind) {
        case MotionKind::Keys: {
            bool known = true;
            const double t = Along(m, seed, &known);
            // An input not known now (no battery) holds the keys at their first.
            const auto v = known ? KeysAt(m, t, width) : Vec(Resolve(d, values, m.keys.front().value));
            if (!m.add) {
                for (size_t c = 0; c < width; ++c) (*value)[c] = v[c];
                break;
            }
            const double w = Weight(motions, salt, m);
            for (size_t c = 0; c < width; ++c) (*value)[c] = (float)((*value)[c] + w * v[c]);
            break;
        }
        case MotionKind::Drive: {
            bool known = true;
            const double input = Input(m.by, m.smoothing, &known);
            const double u = known ? std::clamp((input - m.inLow) / (m.inHigh - m.inLow), 0.0, 1.0) : 0;
            const auto va = Vec(Resolve(d, values, m.from)), vb = Vec(Resolve(d, values, m.to));
            for (size_t c = 0; c < width; ++c) (*value)[c] = (float)(va[c] + (vb[c] - va[c]) * u);
            break;
        }
        case MotionKind::Wave: {
            const double period = std::max(0.05, Num(m.period));
            (*value)[0] += (float)(Num(m.amplitude) * std::sin(2 * kPi * (in.time / period + (m.phase.empty() ? 0 : Num(m.phase)))));
            break;
        }
        case MotionKind::Wander: {
            const double x = in.time / std::max(0.05, Num(m.period));
            (*value)[0] += (float)(Num(m.amplitude) * (0.7 * Noise1(x, seed) + 0.3 * Noise1(x * 2.3 + 17, seed ^ 0x5bd1e995u)));
            break;
        }
        }
    }

    // Each bone's own numbers come from its id, not its place among them, so that naming another bone
    // leaves the wandering of the rest as it was.
    PlacedBone Hold(const Bone &b, uint32_t salt) {
        uint32_t own = Hash(salt, 0xB0E5u);
        for (wchar_t c : b.id) own = Hash(own, (uint32_t)c);
        auto number = [&](const Prop *props, const Attributes &written, const std::wstring &prefix, const wchar_t *name) {
            const Prop *p = props;
            while (wcscmp(p->name, name)) ++p;
            std::wstring text = p->fallback;
            for (const auto &[k, v] : written) if (k == name) text = Resolve(d, values, v);
            auto v = Vec(text);
            if (p->animated) Move(b.motions, own, prefix + name, &v, 1);
            return (double)v[0];
        };
        PlacedBone out;
        out.bone = &b;
        auto pose = [&](const wchar_t *name) { return number(kBone, b.pose, L"", name); };
        out.pose = {pose(L"rotation"), pose(L"x"), pose(L"y"), pose(L"scale-x"), pose(L"scale-y")};
        out.sways = b.sways && !still;
        if (out.sways) {
            auto sway = [&](const wchar_t *name) { return number(kSway, b.sway, L"sway.", name); };
            out.sway.strength = sway(L"strength");
            out.sway.period = std::max(0.1, sway(L"period"));
            out.sway.swings = (int)std::lround(sway(L"swings"));
            out.sway.lag = sway(L"lag");
            out.sway.irregularity = sway(L"irregularity");
            out.sway.lean = sway(L"lean");
            out.sway.phase = sway(L"phase");
            out.sway.seed = (uint32_t)std::lround(std::max(0.0, sway(L"seed")));
        }
        return out;
    }

    // How much of a shape a layer shows now. Its numbers come from its id, as a bone's do.
    PlacedShape Show(const Shape &s, uint32_t salt) {
        uint32_t own = Hash(salt, 0x5A9Eu);
        for (wchar_t c : s.id) own = Hash(own, (uint32_t)c);
        auto v = Vec(Resolve(d, values, s.weight));
        Move(s.motions, own, L"weight", &v, 1);
        return {&s, std::clamp(v[0], 0.f, 1.f)};
    }

    bool Place(const scenegraph::Node &n, Placed *out) {
        // A node's numbers come from its id where it has one, so that adding or taking away another node leaves
        // them as they were; else from its place.
        uint32_t salt = Hash(0x51A7E000u, ++order);
        if (!n.id.empty()) salt = 0x51A7E000u;
        for (wchar_t c : n.id) salt = Hash(salt, (uint32_t)c);
        const auto *when = n.Find(L"when");
        const bool holds = !when || everything || Holds(d, values, in, *when);
        if (!holds && !all) {
            for (const auto &c : n.children) Skip(c);
            return false;
        }
        Placed p;
        p.node = &n;
        p.shown = holds;
        const Prop *own = nullptr, *ownEnd = nullptr;
        if (n.kind == NodeKind::Layer) { own = std::begin(kLayer); ownEnd = std::end(kLayer); }
        else if (n.kind == NodeKind::Fill) { own = std::begin(kFill); ownEnd = std::end(kFill); }
        else if (n.kind == NodeKind::Particles) { own = std::begin(kParticles); ownEnd = std::end(kParticles); }
        // A particle preset only stands in for what the element leaves out.
        const auto *presetText = n.kind == NodeKind::Particles ? n.Find(L"preset") : nullptr;
        const std::wstring preset = presetText ? Resolve(d, values, *presetText) : L"";
        auto take = [&](const Prop &prop) {
            const auto *written = n.Find(prop.name);
            const wchar_t *fallback = preset.empty() ? nullptr : PresetDefault(preset, prop.name);
            const std::wstring text = written ? Resolve(d, values, *written) : fallback ? fallback : prop.fallback;
            p.text[prop.name] = text;
            if (prop.type == Type::Number || prop.type == Type::Integer || prop.type == Type::Color || prop.type == Type::Pair) {
                auto v = Vec(text);
                if (prop.animated) Move(n.motions, salt, prop.name, &v, prop.type == Type::Color ? 4 : 1);
                if (prop.name == std::wstring(L"opacity")) v[0] = std::clamp(v[0], 0.f, 1.f);
                if (prop.name == std::wstring(L"hdr")) v[0] = std::clamp(v[0], 1.f, (float)kMaxHdr);
                p.values[prop.name] = v;
            }
        };
        for (const Prop &prop : kCommon) take(prop);
        for (const Prop *q = own; q && q != ownEnd; ++q) take(*q);
        const Asset *sourceAsset = n.kind == NodeKind::Layer ? d.FindAsset(p.text[L"source"]) : nullptr;
        const std::wstring paramPrefix = sourceAsset && sourceAsset->kind == AssetKind::Lottie ? L"slot." : L"param.";
        for (const auto &[k, v] : n.params) {
            auto value = Vec(Resolve(d, values, v));
            Move(n.motions, salt, paramPrefix + k, &value, 4);
            p.values[paramPrefix + k] = value;
        }
        auto f = [&](const wchar_t *k) { return p.values[k][0]; };
        p.x = f(L"x"); p.y = f(L"y"); p.width = f(L"width"); p.height = f(L"height");
        p.pivotX = p.values[L"pivot"][0]; p.pivotY = p.values[L"pivot"][1];
        p.rotation = f(L"rotation"); p.opacity = f(L"opacity"); p.depth = f(L"depth");
        p.scaleX = f(L"scale") * f(L"scale-x"); p.scaleY = f(L"scale") * f(L"scale-y");
        p.anchor = std::max(0, IndexOf(kAnchors, p.text[L"anchor"]));
        p.space = p.text[L"space"] == L"screen" ? Space::Screen : Space::Stage;
        p.blend = kBlendOf[std::max(0, IndexOf(kBlends, p.text[L"blend"]))];
        p.fit = (Fit)std::max(0, IndexOf(kFits, p.text[L"fit"]));
        p.full = p.text[L"full"] == L"true";
        p.mask = p.text[L"mask"];
        p.localTime = in.time;
        // Not drawn, but placed as ever: what is in a group with it stays where it is.
        const bool hidden = n.Find(L"hidden") != nullptr;
        if (hidden) p.opacity = p.values[L"opacity"][0] = 0;
        if (n.kind == NodeKind::Layer) {
            p.rig = p.text[L"rig"];
            for (const Bone &b : n.bones) p.bones.push_back(Hold(b, salt));
            for (const Shape &sh : n.shapes) p.shapes.push_back(Show(sh, salt));
            p.source = p.text[L"source"];
            if (const Asset *a = d.FindAsset(p.source); a && a->kind == AssetKind::Frames) {
                const double fps = std::max(1.0, (double)f(L"fps")), length = a->files.size() / fps;
                double gapMin = 0, gapMax = 0;
                const std::wstring gap = p.text[L"gap"];
                if (!gap.empty()) {
                    const size_t dash = gap.find(L'-', 1);
                    Number(std::wstring_view(gap).substr(0, dash), &gapMin);
                    gapMax = gapMin;
                    if (dash != std::wstring::npos) Number(std::wstring_view(gap).substr(dash + 1), &gapMax);
                }
                const Repeat repeat = (Repeat)std::max(0, IndexOf(kRepeats, p.text[L"repeat"]));
                const double local = Local(in.time, length, repeat, 0, gapMin, gapMax, Hash(salt, 0xF4A3u));
                p.frame = std::clamp((int)std::floor(local * fps), 0, (int)a->files.size() - 1);
            }
        } else if (n.kind == NodeKind::Particles) {
            p.sources = Words(p.text[L"source"]);
            p.source = p.sources.empty() ? std::wstring() : p.sources.front();
            for (const Motion &m : n.lives) p.life[m.property] = Life(m, m.property == L"color" ? 4 : 1);
        }
        for (const Effect &fx : n.effects) {
            if (hidden || fx.hidden || !Holds(d, values, in, fx.when)) continue;
            PlacedEffect pe;
            pe.effect = &fx;
            pe.mask = Resolve(d, values, fx.mask);
            for (const Prop &prop : kEffect) {
                std::wstring text = prop.fallback;
                for (const auto &[k, v] : fx.params) if (k == prop.name) text = Resolve(d, values, v);
                auto v = Vec(text);
                if (!fx.id.empty()) Move(n.motions, salt, fx.id + L"." + prop.name, &v, 1);
                v[0] = pe.mix = std::clamp(v[0], 0.f, 1.f);
                pe.values[prop.name] = v;
            }
            // One that never shows is not there. Where a motion takes it to nothing it stays, so that the layer's picture
            // keeps its size and its place between the pixels as the effect comes and goes.
            if (pe.mix <= 0 && std::none_of(n.motions.begin(), n.motions.end(), [&](const Motion &m) { return m.property == fx.id + L".mix"; })) continue;
            if (const EffectSpec *spec = fx.type.empty() ? nullptr : FindEffect(fx.type)) {
                for (const Prop &prop : spec->props) {
                    std::wstring text = prop.fallback;
                    for (const auto &[k, v] : fx.params) if (k == prop.name) text = Resolve(d, values, v);
                    auto v = Vec(text);
                    if (prop.type == Type::Enum) v[0] = (float)std::max(0, IndexOf(prop.words, text));
                    if (prop.animated && !fx.id.empty()) Move(n.motions, salt, fx.id + L"." + prop.name, &v, prop.type == Type::Color ? 4 : 1);
                    pe.values[prop.name] = v;
                }
            } else {
                for (const auto &[k, v] : fx.params) {
                    if (pe.values.count(k)) continue;  // "mix", above
                    auto value = Vec(Resolve(d, values, v));
                    if (!fx.id.empty()) Move(n.motions, salt, fx.id + L"." + k, &value, 4);
                    pe.values[k] = value;
                }
            }
            p.effects.push_back(std::move(pe));
        }
        for (const auto &c : n.children) {
            Placed child;
            if (Place(c, &child)) p.children.push_back(std::move(child));
        }
        *out = std::move(p);
        return true;
    }
    // Keeps the numbering of nodes the same whether or not a group is shown, so pseudo-random timing
    // does not shift when a condition changes.
    void Skip(const scenegraph::Node &n) { ++order; for (const auto &c : n.children) Skip(c); }
};

void SetDefault(xml::Element &settings, const std::wstring &id, const std::wstring &value) {
    for (auto &e : settings.children) {
        if (e.name == L"group") { SetDefault(e, id, value); continue; }
        const auto *eid = e.Find(L"id");
        if (!eid || *eid != id) continue;
        for (auto &a : e.attributes) if (a.first == L"default") a.second = value;
    }
}
}  // namespace

Node::Attached Node::AttachedTo() const {
    const std::wstring *to = Find(L"attach");
    if (!to) return {};
    const size_t slash = to->find(L'/');
    return {to->substr(0, slash), slash == std::wstring::npos ? std::wstring() : to->substr(slash + 1)};
}
const std::wstring *Node::Find(std::wstring_view name) const {
    for (const auto &[k, v] : attributes) if (k == name) return &v;
    return nullptr;
}
const Asset *Document::FindAsset(std::wstring_view id) const {
    for (const auto &a : assets) if (a.id == id) return &a;
    return nullptr;
}
const Setting *Document::FindSetting(std::wstring_view id) const {
    for (const auto &s : settings) if (s.base.id == id) return &s;
    return nullptr;
}

const Clip *Document::FindClip(std::wstring_view id) const {
    for (const auto &c : clips) if (c.id == id) return &c;
    return nullptr;
}

namespace {
// What a scene's text may hold: every key it may have, and room for the rest.
xml::Limits TextLimits() {
    xml::Limits limits;
    limits.bytes = kMaxTextBytes;
    limits.depth = 10;
    limits.elements = kMaxAllKeys + 4096;
    limits.attributes = 96;  // <particles> has some sixty of its own, and more may be added
    limits.value = 512;
    return limits;
}
}  // namespace

bool Parse(std::string_view utf8, Mode mode, Document *out, std::wstring *why, bool *newer) {
    Checker c;
    c.d.mode = mode;
    const bool read = xml::Parse(utf8, &c.d.xml, &c.error, TextLimits()) && c.Run();
    if (newer) *newer = c.newer;
    if (!read) { if (why) *why = c.error; return false; }
    // Whatever format it was read as, it is written as the one it needs.
    const std::wstring format = std::to_wstring(SaysHdr(c.d.xml) ? kHighlightFormat : kFormat);
    for (auto &[k, v] : c.d.xml.attributes)
        if (k == L"format") v = format;
    *out = std::move(c.d);
    return true;
}
std::string Write(const Document &d) {
    // The document's text may have been changed since it was read (the Editor's), and come to say `hdr` or no longer.
    const std::wstring format = std::to_wstring(SaysHdr(d.xml) ? kHighlightFormat : kFormat);
    const auto *written = d.xml.Find(L"format");
    if (!written || *written == format) return xml::Write(d.xml);
    xml::Element root = d.xml;
    for (auto &[k, v] : root.attributes)
        if (k == L"format") v = format;
    return xml::Write(root);
}
bool SaysHdr(const xml::Element &e) {
    static constexpr const wchar_t *kNodes[]{L"layer", L"fill", L"particles", L"group"};
    static constexpr const wchar_t *kMotions[]{L"keys", L"wave", L"wander", L"drive"};
    const auto is = [&](const auto &names) { return std::any_of(std::begin(names), std::end(names), [&](const wchar_t *n) { return e.name == n; }); };
    if (is(kNodes) && e.Find(L"hdr")) return true;
    if (const auto *property = is(kMotions) ? e.Find(L"property") : nullptr; property && *property == L"hdr") return true;
    return std::any_of(e.children.begin(), e.children.end(), [](const xml::Element &c) { return SaysHdr(c); });
}

std::vector<std::pair<std::wstring, std::wstring>> StoredNames(const Document &d) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    for (const auto &a : d.assets)
        for (size_t i = 0; i < a.files.size(); ++i) out.emplace_back(a.files[i], StoredName(a, i));
    return out;
}
bool IdsAreFileNames(const Document &d, std::wstring *id) {
    for (const auto &a : d.assets)
        // A video's file has a name of its own, and its first frame is kept as a texture named by its id.
        if (!PackagePath(a.kind == AssetKind::Video ? PosterName(a) : StoredName(a, 0))) {
            if (id) *id = a.id;
            return false;
        }
    return true;
}
bool Stored(const Document &package, Document *out, std::wstring *why) {
    xml::Element root = package.xml;
    for (auto &e : root.children) {
        if (e.name != L"assets") continue;
        for (auto &a : e.children) {
            const Asset *asset = package.FindAsset(*a.Find(L"id"));
            if (!asset) continue;
            if (asset->kind == AssetKind::Frames) {
                for (size_t i = 0; i < a.children.size(); ++i) a.children[i].attributes = {{L"file", StoredName(*asset, i)}};
            } else
                for (auto &[k, v] : a.attributes) if (k == L"file") v = StoredName(*asset, 0);
        }
    }
    return Parse(xml::Write(root), Mode::Stored, out, why);
}

bool Accepts(const Document &d, const std::wstring &id, const std::wstring &value) {
    const Setting *s = d.FindSetting(id);
    if (!s) return false;
    if (s->image) {
        if (value == s->base.fallback) return true;
        if (value.size() != 16) return false;
        for (wchar_t c : value) if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
        return true;
    }
    return skin::IsValue(s->base, value);
}
Values Changed(const Document &d, const Values &values, std::vector<std::wstring> *rejected) {
    Values out;
    for (const auto &[id, value] : values) {
        if (!Accepts(d, id, value)) {
            if (rejected) rejected->push_back(id);
            continue;
        }
        // The scene's own default changes nothing.
        if (d.FindSetting(id)->base.fallback != value) out[id] = value;
    }
    return out;
}
std::wstring ValueOf(const Document &d, const Values &values, const std::wstring &id) {
    const Setting *s = d.FindSetting(id);
    if (!s) return {};
    const auto it = values.find(id);
    return it != values.end() && Accepts(d, id, it->second) ? it->second : s->base.fallback;
}
bool Shown(const Document &d, const Values &values, const Setting &s) {
    static const Inputs none;
    // The reader lets no setting depend on itself however far round, so this ends.
    for (const Setting *at = &s; at && !at->when.empty();) {
        if (!Holds(d, values, none, at->when)) return false;
        Condition c;
        SplitCondition(at->when, &c);
        at = d.FindSetting(c.name);
    }
    return true;
}

bool IsLanguage(std::wstring_view tag) { return tag == L"zh-Hans" || tag == L"zh-Hant" || tag == L"en" || tag == L"ja"; }
namespace {
const Wording *WordingIn(const Translations &t, std::wstring_view language) {
    const auto it = t.find(std::wstring(language));
    return it == t.end() ? nullptr : &it->second;
}
}  // namespace
std::wstring LabelIn(const Setting &s, std::wstring_view language) {
    const Wording *w = WordingIn(s.words, language);
    return w && !w->label.empty() ? w->label : s.base.label;
}
std::wstring DetailIn(const Setting &s, std::wstring_view language) {
    const Wording *w = WordingIn(s.words, language);
    return w && !w->detail.empty() ? w->detail : s.base.detail;
}
std::wstring GroupIn(const Setting &s, std::wstring_view language) {
    const Wording *w = WordingIn(s.groupWords, language);
    return w && !w->label.empty() ? w->label : s.group;
}
std::wstring OptionIn(const Setting &s, const skin::Option &o, std::wstring_view language) {
    const auto it = s.optionWords.find(o.value);
    const Wording *w = it == s.optionWords.end() ? nullptr : WordingIn(it->second, language);
    return w && !w->label.empty() ? w->label : o.label;
}
bool Bake(const Document &d, const Values &values, Document *out, std::wstring *why) {
    xml::Element root = d.xml;
    for (auto &e : root.children) {
        if (e.name != L"settings") continue;
        for (const auto &s : d.settings) {
            if (s.image) continue;
            const auto it = values.find(s.base.id);
            if (it != values.end() && Accepts(d, it->first, it->second)) SetDefault(e, s.base.id, it->second);
        }
    }
    return Parse(xml::Write(root), d.mode, out, why);
}

std::wstring Period(const Inputs &in) {
    const double h = in.day * 24;
    if (h >= 5 && h < 7) return L"dawn";
    if (h >= 7 && h < 17) return L"day";
    if (h >= 17 && h < 19) return L"dusk";
    return L"night";
}
std::wstring Season(const Inputs &in) {
    const int m = in.month;
    if (m >= 3 && m <= 5) return L"spring";
    if (m >= 6 && m <= 8) return L"summer";
    if (m >= 9 && m <= 11) return L"autumn";
    return L"winter";
}

static Frame FrameOf(Evaluator ev) {
    const Document &d = ev.d;
    Frame f;
    std::array<float, 4> x{}, y{}, scale{1}, rotation{};
    const uint32_t salt = Hash(0xCA3E1A00u, 0);
    ev.Move(d.camera, salt, L"x", &x, 1);
    ev.Move(d.camera, salt, L"y", &y, 1);
    ev.Move(d.camera, salt, L"scale", &scale, 1);
    ev.Move(d.camera, salt, L"rotation", &rotation, 1);
    f.cameraX = x[0]; f.cameraY = y[0]; f.cameraScale = std::max(0.1f, scale[0]); f.cameraRotation = rotation[0];
    for (const auto &n : d.nodes) {
        Placed p;
        if (ev.Place(n, &p)) f.nodes.push_back(std::move(p));
    }
    return f;
}
Frame Evaluate(const Document &d, const Values &values, const Inputs &in) { return FrameOf({d, values, in}); }
Frame EvaluateAll(const Document &d, const Values &values, const Inputs &in) {
    Evaluator ev{d, values, in};
    ev.all = true;
    return FrameOf(ev);
}
Frame AtRest(const Document &d, const Values &values) {
    const Inputs none;
    Evaluator ev{d, values, none};
    ev.all = ev.still = true;
    return FrameOf(ev);
}

Inputs StillInputs(const Document &d) {
    Inputs in;
    in.time = d.still;
    in.day = kStillDay;
    return in;
}

double InputNumber(const Inputs &in, const std::wstring &name, bool *known, double smoothing) {
    bool is = false;
    const double v = DataNumber(in, name, &is, smoothing);
    if (known) *known = is;
    return v;
}
void SetInputNumber(Inputs *in, const std::wstring &name, double v) {
    static const std::wstring kSound[] = {L"audio.level", L"audio.bass", L"audio.mid", L"audio.treble"};
    if (name == L"time") in->time = v;
    else if (name == L"clock.day") in->day = v;
    else if (name == L"wake") in->wake = v;
    else if (name == L"date.month") in->month = (int)std::lround(std::clamp(v, 1.0, 12.0));
    else if (name == L"battery.level") in->battery = v;
    else if (name == L"media.progress") in->progress = v;
    else
        // However smoothed it is followed.
        for (size_t i = 0; i < std::size(kSound); ++i)
            if (name == kSound[i]) in->audio[i] = in->audioSmoothed[0][i] = in->audioSmoothed[1][i] = v;
}

bool KeysAlong(const Document &d, const std::wstring &holder, const std::vector<Motion> &motions, size_t index, double t, double *along) {
    if (index >= motions.size()) return false;
    const Motion &m = motions[index];
    if (m.kind != MotionKind::Keys || !m.by.empty()) return false;
    if (const Clip *c = m.clip.empty() ? nullptr : d.FindClip(m.clip); c && !c->by.empty()) return false;
    // The numbers its rests come from, as Evaluator::Apply and FrameOf take them: the layer's id, then the bone's.
    uint32_t salt = Hash(0xCA3E1A00u, 0);
    if (!holder.empty()) {
        const size_t slash = holder.find(L'/');
        salt = 0x51A7E000u;
        for (wchar_t c : holder.substr(0, slash)) salt = Hash(salt, (uint32_t)c);
        if (slash != std::wstring::npos) {
            salt = Hash(salt, 0xB0E5u);
            for (wchar_t c : holder.substr(slash + 1)) salt = Hash(salt, (uint32_t)c);
        }
    }
    uint32_t seed = salt, nth = 1;
    for (wchar_t c : m.property) seed = Hash(seed, (uint32_t)c);
    for (size_t j = 0; j < index; ++j) nth += motions[j].property == m.property;
    seed = Hash(seed, nth);
    Inputs in;
    in.time = t;
    const Values none;
    Evaluator ev{d, none, in};
    bool known = true;
    *along = ev.Along(m, seed, &known);
    return known;
}

std::array<float, 4> KeysValue(const Document &d, const Values &values, const Motion &keys, double along, size_t width) {
    if (keys.keys.empty()) return {};
    const Inputs none;
    Evaluator ev{d, values, none};
    return ev.KeysAt(keys, along, std::min<size_t>(width, 4));
}

HandleHalves CutHandles(const std::array<double, 4> &handles, double change, double u) {
    u = std::clamp(u, 1e-9, 1 - 1e-9);
    const double s = ParameterAt(handles[0], handles[2], u);
    // De Casteljau's construction at that parameter: the control points of the cubic's two parts, and the point between.
    struct At { double x, v; };
    const auto mid = [s](At a, At b) { return At{a.x + (b.x - a.x) * s, a.v + (b.v - a.v) * s}; };
    const At p0{0, 0}, p1{handles[0], handles[1]}, p2{handles[2], change + handles[3]}, p3{1, change};
    const At a = mid(p0, p1), b = mid(p1, p2), c = mid(p2, p3), ab = mid(a, b), bc = mid(b, c), on = mid(ab, bc);
    const auto part = [](double x) { return std::clamp(x, 0.0, 1.0); };
    return {{part(a.x / u), a.v, part(ab.x / u), ab.v - on.v}, {part((bc.x - u) / (1 - u)), bc.v - on.v, part((c.x - u) / (1 - u)), c.v - change}};
}

bool CheckRigs(const Document &d, const Rigs &rigs, std::wstring *why) {
    auto fail = [&](int line, const std::wstring &s) {
        if (why) *why = Format(L"line %d: %s", line, s.c_str());
        return false;
    };
    size_t vertices = 0;
    for (const Asset &a : d.assets) {
        if (a.kind != AssetKind::Rig) continue;
        const auto it = rigs.find(a.id);
        if (it == rigs.end() || !it->second) return fail(a.line, L"the rig is missing: " + a.id);
        if ((vertices += it->second->mesh.vertices.size()) > kMaxRigVertices) return fail(a.line, L"the rigs have too many vertices together");
    }
    std::map<std::wstring, std::wstring> bent;  // the rig of each layer that has one
    std::function<void(const Node &)> list = [&](const Node &n) {
        if (const std::wstring *id = n.Find(L"rig")) bent[n.id] = *id;
        for (const Node &c : n.children) list(c);
    };
    for (const Node &n : d.nodes) list(n);
    std::function<bool(const Node &)> named = [&](const Node &n) {
        if (const Node::Attached to = n.AttachedTo(); !to.bone.empty()) {
            const std::wstring &id = bent[to.layer];
            const auto it = rigs.find(id);
            if (it == rigs.end() || std::none_of(it->second->bones.begin(), it->second->bones.end(), [&](const rig::BoundBone &b) { return b.id == to.bone; }))
                return fail(n.line, L"attach: the rig " + id + L" has no bone " + to.bone);
        }
        for (const Bone &b : n.bones) {
            const std::wstring &id = *n.Find(L"rig");
            const auto &bones = rigs.at(id)->bones;
            if (std::none_of(bones.begin(), bones.end(), [&](const rig::BoundBone &bound) { return bound.id == b.id; }))
                return fail(b.line, L"the rig " + id + L" has no bone " + b.id);
        }
        for (const Shape &s : n.shapes) {
            const std::wstring &id = *n.Find(L"rig");
            const auto &shapes = rigs.at(id)->shapes;
            if (std::none_of(shapes.begin(), shapes.end(), [&](const rig::Shape &made) { return made.id == s.id; }))
                return fail(s.line, L"the rig " + id + L" has no shape " + s.id);
        }
        for (const Node &c : n.children) if (!named(c)) return false;
        return true;
    };
    for (const Node &n : d.nodes) if (!named(n)) return false;
    return true;
}

bool ReadRigs(const Document &d, const std::function<bool(const std::wstring &, std::vector<uint8_t> *)> &bytes, Rigs *out, std::wstring *why) {
    Rigs rigs;
    for (const Asset &a : d.assets) {
        if (a.kind != AssetKind::Rig) continue;
        std::vector<uint8_t> file;
        std::wstring reason = L"missing";
        auto r = std::make_shared<rig::Rig>();
        if (!bytes || !bytes(a.files.front(), &file) || !rig::Read(file.data(), file.size(), r.get(), &reason)) {
            if (why) *why = Format(L"line %d: %s: %s", a.line, a.files.front().c_str(), reason.c_str());
            return false;
        }
        rigs[a.id] = std::move(r);
    }
    if (!CheckRigs(d, rigs, why)) return false;
    if (out) *out = std::move(rigs);
    return true;
}

std::vector<rig::BonePose> PoseOf(const Placed &layer, const rig::Rig &rig, double time) {
    std::vector<rig::BonePose> pose(rig.bones.size());
    for (const PlacedBone &b : layer.bones)
        for (size_t i = 0; i < rig.bones.size(); ++i) {
            if (rig.bones[i].id != b.bone->id) continue;
            rig::BonePose &p = pose[i];
            p.rotation += b.pose.rotation;
            p.x = b.pose.x, p.y = b.pose.y, p.scaleX = b.pose.scaleX, p.scaleY = b.pose.scaleY;
            if (b.sways) rig::AddSway(rig.bones, (int)i, b.sway, time, &pose);
            break;
        }
    return pose;
}

std::vector<float> ShapesOf(const Placed &layer, const rig::Rig &rig) {
    std::vector<float> out(rig.shapes.size(), 0.f);
    for (const PlacedShape &s : layer.shapes)
        for (size_t i = 0; i < rig.shapes.size(); ++i)
            if (rig.shapes[i].id == s.shape->id) out[i] = s.weight;
    return out;
}

void Bent(const Placed &layer, const rig::Rig &rig, double time, rig::Place *out) {
    rig::Deform(rig, rig::Solve(rig, PoseOf(layer, rig, time)), out, ShapesOf(layer, rig));
}

Size Natural(const Placed &p, Size parent, const OwnSize &own) {
    if (p.node->kind == NodeKind::Group) return Extent(p, parent, own);
    if (p.node->kind != NodeKind::Layer) return parent;
    const Size s = own ? own(p) : Size{};
    return s.w > 0 && s.h > 0 ? s : parent;
}

Size BoxOf(const Placed &p, double w, double h, Size parent, const OwnSize &own) {
    const Size n = Natural(p, parent, own);
    if (p.full) {
        if (n.w <= 0 || n.h <= 0 || p.fit == Fit::Stretch) return parent;
        const double s = p.fit == Fit::Cover ? std::max(parent.w / n.w, parent.h / n.h) : std::min(parent.w / n.w, parent.h / n.h);
        return {n.w * s, n.h * s};
    }
    if (w > 0 && h > 0) return {w, h};
    if (w > 0) return {w, n.w > 0 ? w * n.h / n.w : w};
    if (h > 0) return {n.h > 0 ? h * n.w / n.h : h, h};
    return n;
}

Size Extent(const Placed &group, Size parent, const OwnSize &own) {
    Size e;
    for (const auto &c : group.children) {
        if (c.full || !c.shown || c.node->Find(L"attach")) continue;
        auto text = [&](const wchar_t *k) {
            const auto it = c.text.find(k);
            if (it == c.text.end()) return 0.0;
            const auto v = Components(it->second);
            return v.empty() ? 0.0 : (double)v[0];
        };
        const Size box = BoxOf(c, text(L"width"), text(L"height"), parent, own);
        const auto at = c.text.find(L"anchor");
        const int anchor = at == c.text.end() ? 0 : std::max(0, IndexOf(kAnchors, at->second));
        e.w = std::max(e.w, text(L"x") - (anchor % 3) * .5 * box.w + box.w);
        e.h = std::max(e.h, text(L"y") - (anchor / 3) * .5 * box.h + box.h);
    }
    return e.w > 0 && e.h > 0 ? e : parent;
}

namespace {
// The lowest and highest a number can be.
struct Span {
    double lo = 0, hi = 0;
    void Take(double v) { lo = std::min(lo, v); hi = std::max(hi, v); }
    void Take(Span s) { Take(s.lo); Take(s.hi); }
    double Most() const { return std::max(std::abs(lo), std::abs(hi)); }
};

// The numbers a literal or a $setting can stand for: a number setting's range, or every value
// of a choice or toggle, which must all be numbers.
bool SpanOf(const Document &d, const std::wstring &text, Span *out) {
    double v = 0;
    if (text.empty()) return false;
    if (text[0] != L'$') {
        if (!Number(text, &v)) return false;
        *out = {v, v};
        return true;
    }
    const Setting *s = d.FindSetting(text.substr(1));
    if (!s || s->image) return false;
    if (s->base.kind == skin::SettingKind::Number) {
        if (s->base.min > s->base.max) return false;
        *out = {s->base.min, s->base.max};
        return true;
    }
    if (s->base.options.empty()) return false;
    for (size_t i = 0; i < s->base.options.size(); ++i) {
        if (!Number(s->base.options[i].value, &v)) return false;
        if (i == 0) *out = {v, v};
        else out->Take(v);
    }
    return true;
}

// The lowest and highest keys can make a value.
bool KeysSpan(const Document &d, const Motion &m, Span *out) {
    Span value, a, b;
    for (size_t i = 0; i < m.keys.size(); ++i) {
        if (!SpanOf(d, m.keys[i].value, &a)) return false;
        if (i == 0) value = a;
        else value.Take(a);
        // Between two keys the eased fraction stays within 0..1 and the heights of a bezier's control points,
        // which may reach past them; with handles the value stays within the keys' and its control points'. An
        // automatic ease never goes past either key.
        if (i + 1 < m.keys.size() && m.keys[i].handles) {
            if (!SpanOf(d, m.keys[i + 1].value, &b)) return false;
            const double out = (*m.keys[i].handles)[1], in = (*m.keys[i].handles)[3];
            for (const double v : {a.lo + out, a.hi + out, b.lo + in, b.hi + in}) value.Take(v);
        } else if (i + 1 < m.keys.size() && m.keys[i].ease == Ease::Bezier) {
            if (!SpanOf(d, m.keys[i + 1].value, &b)) return false;
            const double y1 = m.keys[i].bezier[1], y2 = m.keys[i].bezier[3];
            for (const double u : {std::min({0.0, y1, y2}), std::max({1.0, y1, y2})})
                for (const double va : {a.lo, a.hi})
                    for (const double vb : {b.lo, b.hi}) value.Take(va + (vb - va) * u);
        }
    }
    *out = value;
    return true;
}

// The lowest and highest a numeric property can be: as written (or its default), unless keys or a
// drive set it, widened by what additive keys (at any weight from 0 to 1), waves and wanders add. False
// when some part has no bound.
bool PropertySpan(const Document &d, const std::vector<Motion> &motions, const std::wstring &written, const std::wstring &property,
                  Span *out) {
    Span value, a, b;
    if (!SpanOf(d, written, &value)) return false;
    double added = 0, addedLo = 0, addedHi = 0;
    for (const Motion &m : motions) {
        if (m.property != property) continue;
        switch (m.kind) {
        case MotionKind::Keys:
            if (!KeysSpan(d, m, &a)) return false;
            if (!m.add) value = a;
            else addedLo += std::min(0.0, a.lo), addedHi += std::max(0.0, a.hi);
            break;
        case MotionKind::Drive:
            // The input is held to its range, so the value stays between from and to.
            if (!SpanOf(d, m.from, &a) || !SpanOf(d, m.to, &b)) return false;
            value = a;
            value.Take(b);
            break;
        case MotionKind::Wave: case MotionKind::Wander:
            // A wander's noise stays within -1..1, as a wave's sine does.
            if (!SpanOf(d, m.amplitude, &a)) return false;
            added += a.Most();
            break;
        }
    }
    *out = {value.lo + addedLo - added, value.hi + addedHi + added};
    return true;
}

bool FromSetting(const Node &n, const wchar_t *name) {
    const auto *v = n.Find(name);
    return v && !v->empty() && (*v)[0] == L'$';
}
bool Moved(const Node &n, const wchar_t *property) {
    for (const Motion &m : n.motions) if (m.property == property) return true;
    return false;
}
// The most a node's own scale stretches it in any direction.
bool MostScale(const Document &d, const Node &n, double *out) {
    Span s, x, y;
    auto written = [&](const wchar_t *k) { const auto *v = n.Find(k); return v ? *v : std::wstring(L"1"); };
    if (!PropertySpan(d, n.motions, written(L"scale"), L"scale", &s) || !PropertySpan(d, n.motions, written(L"scale-x"), L"scale-x", &x) ||
        !PropertySpan(d, n.motions, written(L"scale-y"), L"scale-y", &y))
        return false;
    *out = s.Most() * std::max(x.Most(), y.Most());
    return true;
}
// The most a layer's bones can stretch its picture. What hangs from what is not known here, so as if each
// bone hung from all the others; and a fifth more where they move, for the outer side of a bend.
bool MostBoneScale(const Document &d, const Node &n, double *out) {
    *out = 1;
    for (const Bone &b : n.bones) {
        double most = 1;
        for (const wchar_t *name : {L"scale-x", L"scale-y"}) {
            std::wstring written = L"1";
            for (const auto &[k, v] : b.pose) if (k == name) written = v;
            Span s;
            if (!PropertySpan(d, b.motions, written, name, &s)) return false;
            most = std::max(most, s.Most());
        }
        *out *= most;
    }
    if (!n.bones.empty()) *out *= 1.2;
    return true;
}
// Whether a node's box is as written at every moment: its size and how it fills its parent are not
// moved by motions or chosen by settings.
bool KeepsBox(const Node &n) {
    return !FromSetting(n, L"width") && !FromSetting(n, L"height") && !FromSetting(n, L"full") && !FromSetting(n, L"fit") &&
           !Moved(n, L"width") && !Moved(n, L"height");
}
// Whether a node takes the same room in its group at every moment: always shown, placed and sized
// as written, with the same content; for a group, all of that for everything in it. A picture the
// user chose for an <image> setting takes its default's box, so that setting changes no room.
bool Fixed(const Document &d, const Node &n) {
    if (n.Find(L"when") || !KeepsBox(n) || FromSetting(n, L"x") || FromSetting(n, L"y") || FromSetting(n, L"anchor")) return false;
    if (FromSetting(n, L"source")) {
        const Setting *s = d.FindSetting(n.Find(L"source")->substr(1));
        if (!s || !s->image) return false;
    }
    for (const Node &c : n.children) if (!c.Find(L"attach") && !Fixed(d, c)) return false;
    return true;
}
// The assets a node's source can name: the one written, or each a setting's values can name.
std::vector<const Asset *> Sources(const Document &d, const Node &n) {
    std::vector<const Asset *> out;
    const auto *src = n.Find(L"source");
    if (!src) return out;
    auto add = [&](const std::wstring &id) {
        const Asset *a = d.FindAsset(id);
        if (a && std::find(out.begin(), out.end(), a) == out.end()) out.push_back(a);
    };
    // Particles may wear several pictures, each a word.
    const auto words = [&](const std::wstring &v) {
        if (n.kind != NodeKind::Particles) return add(v);
        for (const auto &w : Words(v)) add(w);
    };
    if (src->empty() || (*src)[0] != L'$') words(*src);
    else if (const Setting *s = d.FindSetting(src->substr(1))) {
        words(s->base.fallback);
        if (!s->image)
            for (const auto &o : s->base.options) words(o.value);
    }
    return out;
}

// Walks the node tree beside the same tree placed at the defaults with every node shown, carrying
// down the most screen pixels a unit of each parent can cover.
struct Reckoner {
    const Document &d;
    const std::function<Size(const std::wstring &)> &size;
    std::map<std::wstring, double> most;
    std::set<std::wstring> unbounded;
    bool unknown = false;  // a content size the layout needed was not given

    Size OwnOf(const Asset *a) {
        if (!a || a->kind == AssetKind::LayerShader || a->kind == AssetKind::EffectShader || a->files.empty()) return {};
        const Size s = size(a->files.front());
        if (s.w <= 0 || s.h <= 0) unknown = true;
        return s;
    }
    // Every picture the node and those inside it can show is left as it is.
    void Unbound(const Node &n) {
        if (n.kind == NodeKind::Layer || n.kind == NodeKind::Particles)
            for (const Asset *a : Sources(d, n))
                if (a->kind == AssetKind::Image || a->kind == AssetKind::Frames)
                    for (const auto &f : a->files) unbounded.insert(f);
        for (const Node &c : n.children) Unbound(c);
    }
    // `factor`: the most screen pixels a unit of the parent can cover, 0 when it has no bound.
    // `parentFixed`: whether the parent's box, which `full` fills and a group's content can take,
    // is the same at every moment.
    void Walk(const Node &n, const Placed &p, Size parent, bool parentFixed, double factor) {
        double scale = 0;
        // One that is attached to a layer is scaled by that, or bent by its mesh.
        if (n.Find(L"attach") || factor <= 0 || !MostScale(d, n, &scale) || !KeepsBox(n) || (p.full && !parentFixed)) return Unbound(n);
        factor *= scale;
        const OwnSize own = [this](const Placed &q) { return OwnOf(d.FindAsset(q.source)); };
        if (n.kind == NodeKind::Group) {
            bool fixed = true;
            for (const Node &c : n.children) fixed = fixed && (c.Find(L"attach") || Fixed(d, c));
            unknown = false;
            const Size box = BoxOf(p, p.width, p.height, parent, own), content = Natural(p, parent, own);
            double inner = 1;
            // A group with neither a size nor `full` is as big as its content, whatever it holds;
            // one with a size scales its content into it, so that content must not change.
            if (n.Find(L"width") || n.Find(L"height") || p.full) {
                if (!fixed || !parentFixed || unknown || content.w <= 0 || content.h <= 0) return Unbound(n);
                inner = std::max(box.w / content.w, box.h / content.h);
            }
            const bool contentFixed = fixed && parentFixed && !unknown;
            for (size_t i = 0; i < n.children.size() && i < p.children.size(); ++i)
                Walk(n.children[i], p.children[i], content, contentFixed, factor * inner);
            return;
        }
        if (n.kind == NodeKind::Particles) return Unbound(n);
        if (n.kind != NodeKind::Layer) return;
        double bones = 1;
        // A shape may stretch any part of the picture by any amount, which the document does not say.
        if (!n.shapes.empty() || !MostBoneScale(d, n, &bones)) return Unbound(n);
        factor *= bones;
        for (const Asset *a : Sources(d, n)) {
            if (a->kind != AssetKind::Image && a->kind != AssetKind::Frames) continue;
            unknown = false;
            const Size natural = OwnOf(a);
            // A frame sequence's box comes from its first frame; every frame is drawn over it.
            const Size box = BoxOf(p, p.width, p.height, parent, [&](const Placed &) { return natural; });
            for (const auto &f : a->files) {
                const Size s = size(f);
                if (unknown || s.w <= 0 || s.h <= 0 || box.w <= 0 || box.h <= 0) {
                    unbounded.insert(f);
                    continue;
                }
                double &m = most[f];
                m = std::max(m, factor * std::max(box.w / s.w, box.h / s.h));
            }
        }
    }
};
}  // namespace

double KeptShare(double most) {
    const double wanted = most * 1.1;
    return most > 0 && wanted < 0.8 ? wanted : 1;
}

std::map<std::wstring, double> MostScreenPixels(const Document &d, const std::function<Size(const std::wstring &)> &size,
                                                const std::vector<Size> &screens) {
    // The stage covers a screen, so a unit of it is as many pixels as the screen needs to be covered.
    double unit = 0;
    for (const Size &s : screens)
        if (s.w > 0 && s.h > 0) unit = std::max({unit, s.w / d.width, s.h / d.height});
    Reckoner r{d, size};
    const Values defaults;
    const Inputs in;
    Evaluator ev{d, defaults, in};
    ev.everything = true;
    Span zoom;
    const bool zooms = PropertySpan(d, d.camera, L"1", L"scale", &zoom);
    zoom = {std::max(0.1, zoom.lo), std::max(0.1, zoom.hi)};  // as Evaluate holds it
    for (const Node &n : d.nodes) {
        Placed p;
        ev.Place(n, &p);
        double factor = unit;
        bool stageBox = true;
        if (FromSetting(n, L"space")) factor = 0;
        else if (p.space == Space::Screen) stageBox = false;  // its parent is the screen, whatever its shape
        else {
            // The camera's zoom reaches a node by its depth, 1 + (zoom - 1) * depth: most at a corner.
            Span depth;
            const auto *written = n.Find(L"depth");
            if (!zooms || !SpanOf(d, written ? *written : L"1", &depth)) factor = 0;
            else {
                double reach = 0;
                for (const double z : {zoom.lo, zoom.hi})
                    for (const double k : {depth.lo, depth.hi}) reach = std::max(reach, std::abs(1 + (z - 1) * k));
                factor *= reach;
            }
        }
        r.Walk(n, p, {(double)d.width, (double)d.height}, stageBox, factor);
    }
    std::map<std::wstring, double> out;
    for (const Asset &a : d.assets)
        if (a.kind == AssetKind::Image || a.kind == AssetKind::Frames)
            for (const auto &f : a.files) {
                const auto it = r.most.find(f);
                out[f] = r.unbounded.count(f) || it == r.most.end() ? 0 : it->second;
            }
    return out;
}

bool EffectMoves(const Effect &effect) { return !effect.source.empty() || TimeDriven(effect.type); }

namespace {
// Whether anything in the document but a shader follows an input whose name, in a `by` or a condition, begins with one
// of `names`.
bool Follows(const Document &d, const std::vector<std::wstring> &names) {
    const auto one = [&](const std::wstring &said) {
        const size_t from = !said.empty() && said[0] == L'!' ? 1 : 0;
        return std::any_of(names.begin(), names.end(), [&](const std::wstring &name) { return said.compare(from, name.size(), name) == 0; });
    };
    for (const Clip &c : d.clips) if (one(c.by)) return true;
    const auto drives = [&](const std::vector<Motion> &motions) {
        for (const Motion &m : motions) if ((m.kind == MotionKind::Drive || m.kind == MotionKind::Keys) && one(m.by)) return true;
        return false;
    };
    if (drives(d.camera)) return true;
    std::function<bool(const Node &)> reads = [&](const Node &n) {
        if (drives(n.motions)) return true;
        for (const Bone &b : n.bones) if (drives(b.motions)) return true;
        for (const Shape &s : n.shapes) if (drives(s.motions)) return true;
        if (const auto *w = n.Find(L"when"); w && one(*w)) return true;
        for (const Effect &e : n.effects) if (one(e.when)) return true;
        for (const Node &c : n.children) if (reads(c)) return true;
        return false;
    };
    for (const Node &n : d.nodes) if (reads(n)) return true;
    return false;
}
bool IsShader(const Asset &a) { return a.kind == AssetKind::LayerShader || a.kind == AssetKind::EffectShader; }

// Whether HLSL names one of `words` outside its comments.
bool Names(const std::string &source, const std::vector<std::string_view> &words) {
    const auto part = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
    for (size_t i = 0; i < source.size();) {
        if (source.compare(i, 2, "//") == 0) {
            i = source.find('\n', i);
        } else if (source.compare(i, 2, "/*") == 0) {
            i = source.find("*/", i + 2);
            if (i != std::string::npos) i += 2;
        } else if (part(source[i])) {
            const size_t from = i;
            while (i < source.size() && part(source[i])) ++i;
            if (std::find(words.begin(), words.end(), std::string_view(source).substr(from, i - from)) != words.end()) return true;
        } else {
            ++i;
        }
        if (i == std::string::npos) break;
    }
    return false;
}
}  // namespace

bool ReadsSound(const Document &d) { return std::any_of(d.assets.begin(), d.assets.end(), IsShader) || Follows(d, {L"audio."}); }

Moment FollowsMoment(const Document &d, const std::function<std::string(const std::wstring &)> &shader) {
    Moment m;
    m.scene = Follows(d, {L"clock.", L"date.", L"battery.", L"power."});
    if (shader)
        for (const Asset &a : d.assets)
            if (IsShader(a) && !a.files.empty()) m.shaders = m.shaders || Names(shader(a.files.front()), {"day", "month", "battery"});
    return m;
}

namespace {
// How far apart two numbers are: the difference, as a part of the larger where that is over 1. An opacity or a colour,
// 0 to 1, comes out as itself, a position as a part of how far out it is.
double Off(double a, double b) { return std::abs(a - b) / std::max({1.0, std::abs(a), std::abs(b)}); }
double Off(const std::array<float, 4> &a, const std::array<float, 4> &b) {
    double most = 0;
    for (size_t i = 0; i < a.size(); ++i) most = std::max(most, Off(a[i], b[i]));
    return most;
}
double Off(const std::map<std::wstring, std::array<float, 4>> &a, const std::map<std::wstring, std::array<float, 4>> &b) {
    if (a.size() != b.size()) return 1;
    double most = 0;
    for (auto i = a.begin(), j = b.begin(); i != a.end(); ++i, ++j) {
        if (i->first != j->first) return 1;
        most = std::max(most, Off(i->second, j->second));
    }
    return most;
}
double Off(const Placed &a, const Placed &b) {
    if (a.shown != b.shown) return 1;
    if (!a.shown) return 0;
    if (a.source != b.source || a.mask != b.mask || a.sources != b.sources || a.frame != b.frame || a.text != b.text || a.effects.size() != b.effects.size() ||
        a.children.size() != b.children.size() || a.bones.size() != b.bones.size() || a.shapes.size() != b.shapes.size())
        return 1;
    double most = Off(a.values, b.values);
    const auto number = [&](double x, double y) { most = std::max(most, Off(x, y)); };
    number(a.x, b.x), number(a.y, b.y), number(a.width, b.width), number(a.height, b.height);
    number(a.pivotX, b.pivotX), number(a.pivotY, b.pivotY), number(a.rotation, b.rotation);
    number(a.scaleX, b.scaleX), number(a.scaleY, b.scaleY), number(a.opacity, b.opacity), number(a.depth, b.depth);
    for (size_t i = 0; i < a.effects.size(); ++i) {
        const PlacedEffect &x = a.effects[i], &y = b.effects[i];
        if (x.effect != y.effect || x.mask != y.mask) return 1;
        number(x.mix, y.mix);
        most = std::max(most, Off(x.values, y.values));
    }
    for (size_t i = 0; i < a.bones.size(); ++i) {
        const rig::BonePose &x = a.bones[i].pose, &y = b.bones[i].pose;
        number(x.rotation, y.rotation), number(x.x, y.x), number(x.y, y.y), number(x.scaleX, y.scaleX), number(x.scaleY, y.scaleY);
    }
    for (size_t i = 0; i < a.shapes.size(); ++i) number(a.shapes[i].weight, b.shapes[i].weight);
    for (size_t i = 0; i < a.children.size(); ++i) most = std::max(most, Off(a.children[i], b.children[i]));
    return most;
}
}  // namespace

double Apart(const Document &d, const Values &values, const Inputs &a, const Inputs &b) {
    const Frame x = EvaluateAll(d, values, a), y = EvaluateAll(d, values, b);
    if (x.nodes.size() != y.nodes.size()) return 1;
    double most = std::max({Off(x.cameraX, y.cameraX), Off(x.cameraY, y.cameraY), Off(x.cameraScale, y.cameraScale), Off(x.cameraRotation, y.cameraRotation)});
    for (size_t i = 0; i < x.nodes.size(); ++i) most = std::max(most, Off(x.nodes[i], y.nodes[i]));
    return std::min(1.0, most);
}

bool Moves(const Document &d) {
    if (!d.camera.empty()) return true;
    std::function<bool(const Node &)> moves = [&](const Node &n) {
        if (!n.motions.empty() || n.kind == NodeKind::Particles) return true;
        for (const Bone &b : n.bones) if (b.sways || !b.motions.empty()) return true;
        for (const Shape &s : n.shapes) if (!s.motions.empty()) return true;
        if (n.kind == NodeKind::Layer) {
            const auto *src = n.Find(L"source");
            const Asset *a = src ? d.FindAsset(*src) : nullptr;
            if (a && (a->kind == AssetKind::Video || a->kind == AssetKind::Lottie || a->kind == AssetKind::LayerShader ||
                      (a->kind == AssetKind::Frames && a->files.size() > 1)))
                return true;
        }
        for (const auto &fx : n.effects) if (EffectMoves(fx)) return true;
        for (const auto &c : n.children) if (moves(c)) return true;
        return false;
    };
    for (const auto &n : d.nodes) if (moves(n)) return true;
    return false;
}

double Brightest(const Document &d, const Values &values) {
    // A number as written or as a setting has it; one that is none can only be bounded by the most there is.
    const auto number = [&](const std::wstring &text) {
        double n = 0;
        return Number(Resolve(d, values, text), &n) ? n : kMaxHdr;
    };
    const std::function<double(const Node &)> brightest = [&](const Node &n) {
        const auto *written = n.Find(L"hdr");
        double set = written ? number(*written) : 1, added = 0;
        for (const Motion &m : n.motions) {
            if (m.property != L"hdr") continue;
            double most = 0;
            switch (m.kind) {
            case MotionKind::Keys:
                for (const Key &k : m.keys) most = std::max(most, number(k.value));
                // Additive keys add at most their largest value, their weight being 1 at most.
                if (m.add) added += most;
                else set = std::max(set, most);
                break;
            case MotionKind::Drive: set = std::max({set, number(m.from), number(m.to)}); break;
            // A wander drifts about as far as its amplitude: half as far again is left for it.
            case MotionKind::Wave: added += std::abs(number(m.amplitude)); break;
            case MotionKind::Wander: added += 1.5 * std::abs(number(m.amplitude)); break;
            }
        }
        double inside = 1;
        for (const Node &c : n.children) inside = std::max(inside, brightest(c));
        // A group's picture is made brighter as a whole, what is in it as well.
        return std::clamp(set + added, 1.0, kMaxHdr) * inside;
    };
    double most = 1;
    for (const Node &n : d.nodes) most = std::max(most, brightest(n));
    return std::min(most, kMaxHdr);
}

bool PlacesByScreen(const Document &d) {
    std::function<bool(const Node &)> places = [&](const Node &n) {
        const auto *space = n.Find(L"space");
        if (space && (*space == L"screen" || FromSetting(n, L"space"))) return true;
        for (const auto &c : n.children) if (places(c)) return true;
        return false;
    };
    for (const auto &n : d.nodes) if (places(n)) return true;
    return false;
}

std::vector<float> Components(const std::wstring &s) {
    if (s == L"true") return {1};
    if (s == L"false") return {0};
    if (!s.empty() && s[0] == L'#') {
        if (!Color(s)) return {};
        const uint32_t rgb = wcstoul(s.substr(1, 6).c_str(), nullptr, 16);
        const float a = s.size() == 9 ? wcstoul(s.substr(7, 2).c_str(), nullptr, 16) / 255.f : 1.f;
        return {(rgb >> 16) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, a};
    }
    std::vector<float> out;
    for (const auto &w : Words(s)) {
        double n = 0;
        if (out.size() == 4 || !Number(w, &n)) return {};
        out.push_back((float)n);
    }
    return out;
}

std::vector<std::wstring> EffectTypes() {
    std::vector<std::wstring> out;
    for (const auto &s : Effects()) out.push_back(s.type);
    return out;
}

namespace {
std::wstring Short(double v) { return Format(L"%g", v); }
std::wstring WordList(const wchar_t *const *words) {
    std::wstring s;
    for (; words && *words; ++words) s += (s.empty() ? L"`" : L" `") + std::wstring(*words) + L"`";
    return s;
}
const wchar_t *NameOf(Type type) {
    switch (type) {
    case Type::Number: return L"number";
    case Type::Integer: return L"integer";
    case Type::Bool: return L"bool";
    case Type::Enum: return L"enum";
    case Type::Color: return L"color";
    case Type::Colors: return L"colors";
    case Type::Pair: return L"pair";
    case Type::Range: return L"range";
    case Type::Asset: return L"asset";
    case Type::Vector: return L"vector";
    case Type::Data: return L"data";
    case Type::Clip: return L"clip";
    case Type::Sources: return L"assets";
    case Type::Attach: return L"attach";
    }
    return L"";
}
std::wstring ValuesOf(const Prop &p, const std::wstring &element) {
    if (element == L"key") {
        if (std::wstring(p.name) == L"at") return L"number";
        if (std::wstring(p.name) == L"value") return L"a value of the property, or its `$id`";
        if (std::wstring(p.name) == L"bezier") return L"four numbers, `x1 y1 x2 y2`; the x 0 to 1";
        if (std::wstring(p.name) == L"handles") return L"four numbers, `x1 v1 x2 v2`; the x 0 to 1";
    }
    switch (p.type) {
    case Type::Number: return p.lo <= -kBig && p.hi >= kBig ? L"number" : L"number, " + Short(p.lo) + L" to " + Short(p.hi);
    case Type::Integer: return L"whole number, " + Short(p.lo) + L" to " + Short(p.hi);
    case Type::Bool: return L"`true` `false`";
    case Type::Enum: return WordList(p.words);
    case Type::Color: return L"colour, `#RRGGBB` or `#RRGGBBAA`";
    case Type::Colors: return L"colour stops, such as `#000000 0%, #FFFFFF 100%`";
    case Type::Pair: return L"two numbers, " + Short(p.lo) + L" to " + Short(p.hi);
    case Type::Range: return L"seconds, `min-max` or one number";
    case Type::Vector: return L"one to four numbers, or a colour";
    case Type::Data: return L"a number data name, or a number setting's `$id`";
    case Type::Clip: return L"a `<clip>`'s id";
    case Type::Sources: return Format(L"an `<image>` or `<frames>` asset's id, or up to %zu of them apart by spaces", kMaxParticleSources);
    case Type::Attach: return L"the id of a layer with a rig, or `layer/bone`";
    case Type::Asset:
        if (std::wstring(p.name) == L"mask" || std::wstring(p.name) == L"emit-mask") return L"a `<mask>` asset's id";
        if (std::wstring(p.name) == L"rig") return L"a `<rig>` asset's id";
        return element == L"particles" ? L"an `<image>` or `<frames>` asset's id"
                                       : L"an `<image>`, `<frames>`, `<video>`, `<lottie>` or `kind=\"layer\"` `<shader>` asset's id";
    }
    return L"";
}
}  // namespace

std::vector<AttributeInfo> AttributeTable() {
    std::vector<AttributeInfo> out;
    auto add = [&](const std::wstring &element, const Prop *begin, const Prop *end) {
        for (const Prop *p = begin; p != end; ++p) {
            AttributeInfo info{element, p->name, ValuesOf(*p, element), p->fallback, p->animated, NameOf(p->type), p->lo, p->hi, {}};
            for (const wchar_t *const *w = p->words; w && *w; ++w) info.words.push_back(*w);
            out.push_back(std::move(info));
        }
    };
    add(L"node", std::begin(kCommon), std::end(kCommon));
    add(L"layer", std::begin(kLayer), std::end(kLayer));
    add(L"fill", std::begin(kFill), std::end(kFill));
    add(L"particles", std::begin(kParticles), std::end(kParticles));
    add(L"over-life", std::begin(kLife), std::end(kLife));
    add(L"bone", std::begin(kBone), std::end(kBone));
    add(L"sway", std::begin(kSway), std::end(kSway));
    add(L"shape", std::begin(kShape), std::end(kShape));
    add(L"effect", std::begin(kEffect), std::end(kEffect));
    for (const auto &s : Effects()) add(L"effect " + std::wstring(s.type), s.props.data(), s.props.data() + s.props.size());
    add(L"scene", &kLength, &kLength + 1);
    add(L"clip", std::begin(kClip), std::end(kClip));
    add(L"keys", std::begin(kKeys), std::end(kKeys));
    add(L"key", std::begin(kKey), std::end(kKey));
    return out;
}

std::vector<DataInfo> DataNames() {
    std::vector<DataInfo> out;
    for (const auto &d : kData) {
        DataInfo info{d.name, {}};
        for (const wchar_t *const *w = d.words; w && *w; ++w) info.words.push_back(*w);
        out.push_back(std::move(info));
    }
    return out;
}

std::vector<std::array<std::wstring, 3>> PresetValues() {
    std::vector<std::array<std::wstring, 3>> out;
    for (const auto &v : kPresetValues) out.push_back({v.preset, v.name, v.value});
    return out;
}

// --- Files ---------------------------------------------------------------------------------

namespace {
constexpr uint32_t kEnvelopeMagic = 0x32454353;  // "SCE2"
void Put(std::vector<uint8_t> &out, uint32_t n) {
    for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(n >> (8 * i)));
}
uint32_t U32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
// What an envelope may carry: the document, the still picture, a video's first frame as the
// importer hands it over, and files named as a package or the library names them.
bool EnvelopeName(std::wstring_view name) {
    return name == L"scene.xml" || name == L"still.bmp" || name == L"poster.bmp" || PackagePath(name);
}
}  // namespace

const File *Find(const Files &files, std::wstring_view name) {
    for (const auto &f : files) if (f.name == name) return &f;
    return nullptr;
}

std::vector<uint8_t> Pack(const Files &files) {
    if (files.size() > kMaxFiles) return {};
    std::vector<uint8_t> out;
    size_t total = 8;
    std::set<std::wstring> names;
    for (const auto &f : files) {
        if (!EnvelopeName(f.name) || !names.insert(f.name).second) return {};
        total += 8 + ToUtf8(f.name).size() + f.bytes.size();
        if (f.bytes.size() > kMaxBundleBytes || total > kMaxBundleBytes) return {};
    }
    out.reserve(total);
    Put(out, kEnvelopeMagic);
    Put(out, (uint32_t)files.size());
    for (const auto &f : files) {
        const std::string name = ToUtf8(f.name);
        Put(out, (uint32_t)name.size());
        Put(out, (uint32_t)f.bytes.size());
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), f.bytes.begin(), f.bytes.end());
    }
    return out;
}

bool Unpack(const uint8_t *bytes, size_t size, Files *files, std::wstring *why) {
    auto fail = [&] { if (why) *why = L"invalid scene envelope"; return false; };
    if (!bytes || size < 8 || size > kMaxBundleBytes || U32(bytes) != kEnvelopeMagic || U32(bytes + 4) > kMaxFiles) return fail();
    Files out;
    std::set<std::wstring> names;
    size_t at = 8;
    const uint32_t count = U32(bytes + 4);
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        if (size - at < 8) return fail();
        const size_t n = U32(bytes + at), m = U32(bytes + at + 4);
        at += 8;
        if (!n || n > 128 || n > size - at || m > size - at - n) return fail();
        const std::string_view name((const char *)bytes + at, n);
        const std::wstring w = FromUtf8(name);
        at += n;
        if (ToUtf8(w) != name || !EnvelopeName(w) || !names.insert(w).second) return fail();
        out.push_back({w, {bytes + at, bytes + at + m}});
        at += m;
    }
    if (at != size) return fail();
    *files = std::move(out);
    return true;
}

bool IsPackagePath(std::wstring_view path) { return PackagePath(path); }

int FormatOf(std::string_view utf8) {
    xml::Element root;
    std::wstring error;
    if (!xml::Parse(utf8, &root, &error, TextLimits()) || root.name != L"scene") return 0;
    const auto *format = root.Find(L"format");
    if (!format) return 0;
    if (*format == L"1") return 1;
    if (*format == L"2") return 2;
    if (*format == L"3") return 3;
    if (*format == L"4") return 4;
    return 0;
}

std::wstring SoundName(const Asset &sound) { return StoredName(sound, 0); }
bool IsSoundFile(std::wstring_view name) { return name.rfind(L"sounds/", 0) == 0; }

std::wstring ChosenName(const std::wstring &settingId) { return L"chosen/" + settingId + L".bmp"; }
std::wstring CompiledName(const Asset &a) { return L"shaders/" + a.id + L".dxbc"; }
std::wstring PosterName(const Asset &video) { return L"textures/" + video.id + L".tex"; }

std::vector<std::wstring> LibraryFiles(const Document &d) {
    std::vector<std::wstring> out;
    for (const auto &a : d.assets) {
        switch (a.kind) {
        case AssetKind::Video:
            out.push_back(PosterName(a));
            out.push_back(StoredName(a, 0));
            break;
        case AssetKind::LayerShader: case AssetKind::EffectShader:
            out.push_back(StoredName(a, 0));
            out.push_back(CompiledName(a));
            break;
        default:
            for (size_t i = 0; i < a.files.size(); ++i) out.push_back(StoredName(a, i));
        }
    }
    return out;
}

}  // namespace animelogon::scenegraph
