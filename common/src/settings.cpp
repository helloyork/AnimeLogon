#include "animelogon/settings.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <mutex>

#include <windows.h>

#include "animelogon/alc.h"
#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/gpu.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

namespace animelogon {

static bool ParseBoundedFloat(std::wstring_view text, float low, float high, float *out);

bool IsGreetingSoundRef(std::wstring_view ref) {
    if (ref.size() == 64) {
        for (wchar_t c : ref)
            if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
        return true;
    }
    // A scene asset id: letters, digits and '-', at most 32, neither end a '-'.
    if (ref.empty() || ref.size() > 32 || ref.front() == L'-' || ref.back() == L'-') return false;
    for (wchar_t c : ref)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-')) return false;
    return true;
}

namespace {

// A library file id: 64 lowercase hex digits (files.h).
bool IsMusicFile(std::wstring_view ref) {
    if (ref.size() != 64) return false;
    for (wchar_t c : ref)
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
    return true;
}

// The comma-separated files of `ref`: false unless there are 1 to kMusicTracksMax, each a library
// file id, none twice.
bool SplitMusicFiles(std::wstring_view ref, std::vector<std::wstring> *files) {
    files->clear();
    for (size_t at = 0;;) {
        size_t comma = ref.find(L',', at);
        if (comma == std::wstring_view::npos) comma = ref.size();
        const std::wstring_view file = ref.substr(at, comma - at);
        if (!IsMusicFile(file) || files->size() == kMusicTracksMax ||
            std::find(files->begin(), files->end(), file) != files->end())
            return false;
        files->emplace_back(file);
        if (comma == ref.size()) return true;
        at = comma + 1;
    }
}

}  // namespace

bool IsMusicRef(std::wstring_view ref) {
    if (ref == kMusicVideo || ref == kMusicNone) return true;
    std::vector<std::wstring> files;
    return SplitMusicFiles(ref, &files);
}

std::vector<std::wstring> MusicFiles(std::wstring_view ref) {
    std::vector<std::wstring> files;
    if (ref == kMusicVideo || ref == kMusicNone || !SplitMusicFiles(ref, &files)) files.clear();
    return files;
}

std::wstring MusicRefOf(const std::vector<std::wstring> &files) {
    std::wstring ref;
    for (const std::wstring &f : files) ref += (ref.empty() ? L"" : L",") + f;
    return ref.empty() ? std::wstring(kMusicNone) : ref;
}
namespace {

constexpr int kReadAttempts = 5;
constexpr DWORD kRetryMs = 50;
constexpr const wchar_t *kScreenPrefix = L"screen.";
constexpr const wchar_t *kThemePrefix = L"theme.";
const wchar_t *const kComponentDisplays[] = {L"auto", L"primary", L"all"};
const wchar_t *const kOtherDisplays[] = {L"blur", L"picture", L"black"};
const wchar_t *const kKeepDisplayOn[] = {L"off", L"always", L"plugged_in"};
const wchar_t *const kPasswordReturnKeys[] = {L"none", L"esc"};
const wchar_t *const kRotationTriggers[] = {L"interval", L"lock", L"start"};
constexpr const wchar_t *kRotationPeriodPrefix = L"rotation_period.";
const wchar_t *const kDayNames[] = {L"mon", L"tue", L"wed", L"thu", L"fri", L"sat", L"sun"};
const wchar_t *const kRotationOrders[] = {L"sequential", L"shuffle"};
const wchar_t *const kRenderQualities[] = {L"auto", L"highest", L"high", L"medium", L"low"};

// A frame rate cap: a number of frames a second, `display` or `still`.
bool ParseFrameRate(std::wstring_view v, int *out) {
    if (EqualsNoCase(v, L"display")) return *out = kFpsDisplay, true;
    if (EqualsNoCase(v, L"still")) return *out = kFpsStill, true;
    long long n = 0;
    if (!ParseInt(v, &n) || n < kRenderFpsMin || n > kRenderFpsMax) return false;
    return *out = (int)n, true;
}

// A cap the components keep to on mains power or on the battery: a frame rate cap but `still`, which
// only energy saver's may be.
bool ParseMovingFrameRate(std::wstring_view v, int *out) {
    int fps = 0;
    if (!ParseFrameRate(v, &fps) || fps == kFpsStill) return false;
    return *out = fps, true;
}

std::wstring FrameRateText(int fps) {
    if (fps == kFpsDisplay) return L"display";
    if (fps == kFpsStill) return L"still";
    return std::to_wstring(fps);
}

bool ParseBool(std::wstring_view v, bool *out) {
    if (EqualsNoCase(v, L"true") || v == L"1") return *out = true, true;
    if (EqualsNoCase(v, L"false") || v == L"0") return *out = false, true;
    return false;
}

// HH:MM, 00:00 to 23:59, as minutes after midnight.
bool ParseDayTime(std::wstring_view v, int *out) {
    if (v.size() != 5 || v[2] != L':') return false;
    for (size_t i : {0, 1, 3, 4})
        if (v[i] < L'0' || v[i] > L'9') return false;
    const int h = (v[0] - L'0') * 10 + (v[1] - L'0'), m = (v[3] - L'0') * 10 + (v[4] - L'0');
    if (h > 23 || m > 59) return false;
    *out = h * 60 + m;
    return true;
}

bool ParseVolume(std::wstring_view v, int *out) {
    long long n = 0;
    if (!ParseInt(v, &n) || n < 0 || n > 100) return false;
    *out = (int)n;
    return true;
}

// theme.<theme id>.wallpaper, .fit, .<instance>.ref, .<instance>.visible, .<instance>.<setting
// id> or .<instance>.<element>.<attribute>, `rest` being what follows "theme.". Values for a
// component are checked against it when the theme is resolved.
bool ParseThemeOverride(std::wstring_view rest, std::wstring_view value, Settings *s) {
    const size_t dot = rest.find(L'.');
    if (dot == std::wstring_view::npos) return false;
    const std::wstring themeId(rest.substr(0, dot));
    const std::wstring_view what = rest.substr(dot + 1);
    if (!IsThemeId(themeId)) return false;
    if (what == L"wallpaper") {
        if (!IsWallpaperRef(value)) return false;
        s->themeOverrides[themeId].wallpaper = std::wstring(value);
        return true;
    }
    if (what == L"fit") {
        Scaling fit = Scaling::Fill;
        if (!Parse(value, &fit)) return false;
        s->themeOverrides[themeId].fit = fit;
        return true;
    }
    if (what == L"focus") {
        Focus focus;
        if (!ParseFocus(value, &focus)) return false;
        s->themeOverrides[themeId].focus = focus;
        return true;
    }
    if (what == L"wake") {
        WakeStyle wake = WakeStyle::Fade;
        if (!Parse(value, &wake)) return false;
        s->themeOverrides[themeId].wake = wake;
        return true;
    }
    if (what == L"wake-duration") {
        float seconds = kWakeSeconds;
        if (!ParseWakeSeconds(value, &seconds)) return false;
        s->themeOverrides[themeId].wakeSeconds = seconds;
        return true;
    }
    if (what == L"brightness") {
        float brightness = kBrightness;
        if (!ParseBrightness(value, &brightness)) return false;
        s->themeOverrides[themeId].brightness = brightness;
        return true;
    }
    if (what == L"blur") {
        float blur = 0.0f;
        if (!ParseBlur(value, &blur)) return false;
        s->themeOverrides[themeId].blur = blur;
        return true;
    }
    if (what == L"crossfade") {
        float seconds = 0.0f;
        if (!ParseCrossfade(value, &seconds)) return false;
        s->themeOverrides[themeId].crossfade = seconds;
        return true;
    }
    if (what == L"material") {
        const std::wstring name(value);
        if (!theme::IsMaterialName(name)) return false;
        s->themeOverrides[themeId].material = name == L"none" ? std::wstring() : name;
        return true;
    }
    if (what == L"wallpaper_interactive") {
        bool on = false;
        if (!ParseBool(value, &on)) return false;
        s->themeOverrides[themeId].wallpaperInteractive = on;
        return true;
    }
    if (what == L"greeting") {
        bool on = false;
        if (!ParseBool(value, &on)) return false;
        s->themeOverrides[themeId].greeting = on;
        return true;
    }
    if (what == L"greeting-volume") {
        float volume = 1.0f;
        if (!ParseBoundedFloat(value, 0.0f, 1.0f, &volume)) return false;
        s->themeOverrides[themeId].greetingVolume = volume;
        return true;
    }
    if (what == L"greeting-sounds") {
        // Each sound once, at most kGreetingSoundsMax; empty is none, which keeps the greeting silent.
        std::vector<std::wstring> sounds;
        for (size_t at = 0; at < value.size();) {
            size_t comma = value.find(L',', at);
            if (comma == std::wstring_view::npos) comma = value.size();
            const std::wstring_view ref = value.substr(at, comma - at);
            if (!IsGreetingSoundRef(ref) || std::find(sounds.begin(), sounds.end(), ref) != sounds.end() ||
                sounds.size() == kGreetingSoundsMax)
                return false;
            sounds.emplace_back(ref);
            at = comma + 1;
        }
        s->themeOverrides[themeId].greetingSounds = std::move(sounds);
        return true;
    }
    if (what == L"still") {
        if (!files::IsFileId(value)) return false;
        s->themeOverrides[themeId].still = std::wstring(value);
        return true;
    }
    if (what == L"music") {
        if (!IsMusicRef(value)) return false;
        s->themeOverrides[themeId].music = std::wstring(value);
        return true;
    }
    if (what == L"music-volume") {
        float volume = 1.0f;
        if (!ParseThemeVolume(value, &volume)) return false;
        s->themeOverrides[themeId].musicVolume = volume;
        return true;
    }
    if (what == L"music-crossfade") {
        float seconds = 0.0f;
        if (!ParseCrossfade(value, &seconds)) return false;
        s->themeOverrides[themeId].musicCrossfade = seconds;
        return true;
    }
    if (what == L"order") {
        // Ids of instances and layers, each once, at most as many as a theme holds; none at all is no order.
        std::vector<std::wstring> ids;
        for (size_t at = 0; at <= value.size();) {
            size_t comma = value.find(L',', at);
            if (comma == std::wstring_view::npos) comma = value.size();
            const std::wstring id(value.substr(at, comma - at));
            if (!theme::IsInstanceId(id) || std::find(ids.begin(), ids.end(), id) != ids.end() ||
                ids.size() == theme::kMaxInstances + theme::kMaxSceneLayers)
                return false;
            ids.push_back(id);
            at = comma + 1;
        }
        s->themeOverrides[themeId].order = std::move(ids);
        return true;
    }
    const size_t inner = what.find(L'.');
    if (inner == std::wstring_view::npos) return false;
    const std::wstring instance(what.substr(0, inner));
    const std::wstring name(what.substr(inner + 1));
    if (instance == L"wallpaper") {
        bool key = skin::IsSettingId(name) && name != L"ref" && name != L"visible";
        if (name.size() > 3 && name[0] == L'p' && name[1] >= L'1' && name[1] <= L'8' && name[2] == L'.') {
            const auto attribute=name.substr(3);
            key=attribute == L"anchor" || attribute == L"offset-x" || attribute == L"offset-y" ||
                attribute == L"size" || attribute == L"opacity" || attribute == L"visible";
        }
        // A plugin's part, placed: <part id>.anchor, .offset-x, .offset-y, .size (plugin.h).
        if (plugin::IsPartKey(name)) key = true;
        if (!key || !IsTypedValueText(value)) return false;
        s->themeOverrides[themeId].wallpaperValues[name] = value;
        return true;
    }
    if (!theme::IsInstanceId(instance)) return false;
    if (name == L"ref") {
        if (!IsComponentId(std::wstring(value))) return false;
        s->themeOverrides[themeId].instances[instance].ref = std::wstring(value);
    } else if (name == L"visible") {
        bool visible = true;
        if (!ParseBool(value, &visible)) return false;
        s->themeOverrides[themeId].instances[instance].visible = visible;
    } else {
        if (!theme::IsSetKey(name) || !IsTypedValueText(value)) return false;
        s->themeOverrides[themeId].instances[instance].values[name] = value;
    }
    return true;
}

bool IsMonitorKey(std::wstring_view key) {
    if (key.size() != 16) return false;
    for (wchar_t c : key)
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
    return true;
}

}  // namespace

const wchar_t *ToString(MonitorMode mode) {
    switch (mode) {
    case MonitorMode::Span: return L"span";
    case MonitorMode::PerMonitor: return L"per-monitor";
    default: return L"duplicate";
    }
}

const wchar_t *ToString(Scaling scaling) {
    switch (scaling) {
    case Scaling::Fit: return L"fit";
    case Scaling::Stretch: return L"stretch";
    default: return L"fill";
    }
}

bool Parse(std::wstring_view text, Scaling *out) {
    if (text == L"fill") *out = Scaling::Fill;
    else if (text == L"fit") *out = Scaling::Fit;
    else if (text == L"stretch") *out = Scaling::Stretch;
    else return false;
    return true;
}

const wchar_t *ToString(WakeStyle style) {
    switch (style) {
    case WakeStyle::Zoom: return L"zoom";
    case WakeStyle::Slide: return L"slide";
    case WakeStyle::Cut: return L"cut";
    default: return L"fade";
    }
}

bool Parse(std::wstring_view text, WakeStyle *out) {
    if (text == L"fade") *out = WakeStyle::Fade;
    else if (text == L"zoom") *out = WakeStyle::Zoom;
    else if (text == L"slide") *out = WakeStyle::Slide;
    else if (text == L"cut") *out = WakeStyle::Cut;
    else return false;
    return true;
}

// A number of at most eight characters from `low` to `high`, both included. It is judged as the
// float it is kept as: read as a double, "0.1" is a hair below the float 0.1f a bound is written
// in, and the lowest value the settings app offers would be turned away -- the theme's own value
// then standing in for it.
static bool ParseBoundedFloat(std::wstring_view text, float low, float high, float *out) {
    if (text.empty() || text.size() > 8) return false;
    const std::wstring copy(text);
    wchar_t *end = nullptr;
    const double v = std::wcstod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || !std::isfinite(v)) return false;
    const float f = (float)v;
    if (!(f >= low && f <= high)) return false;
    *out = f;
    return true;
}

bool ParseFocus(std::wstring_view text, Focus *out) {
    // Two plain decimals: no spaces, signs or exponents.
    for (wchar_t c : text)
        if (!((c >= L'0' && c <= L'9') || c == L'.' || c == L',')) return false;
    const size_t comma = text.find(L',');
    if (comma == std::wstring_view::npos) return false;
    Focus f;
    if (!ParseBoundedFloat(text.substr(0, comma), 0.0f, 1.0f, &f.x) || !ParseBoundedFloat(text.substr(comma + 1), 0.0f, 1.0f, &f.y))
        return false;
    *out = f;
    return true;
}

std::wstring FocusText(Focus focus) {
    auto thousandths = [](float v) { return std::round(std::clamp(v, 0.0f, 1.0f) * 1000.0f) / 1000.0f; };
    return Format(L"%g,%g", thousandths(focus.x), thousandths(focus.y));
}

bool ParseWakeSeconds(std::wstring_view text, float *out) {
    return ParseBoundedFloat(text, kWakeSecondsMin, kWakeSecondsMax, out);
}

bool ParseBrightness(std::wstring_view text, float *out) { return ParseBoundedFloat(text, kBrightnessMin, kBrightness, out); }

bool ParseBlur(std::wstring_view text, float *out) { return ParseBoundedFloat(text, 0.0f, kBlurMax, out); }

bool ParseCrossfade(std::wstring_view text, float *out) { return ParseBoundedFloat(text, 0.0f, kCrossfadeMax, out); }

bool ParseThemeVolume(std::wstring_view text, float *out) { return ParseBoundedFloat(text, 0.0f, 1.0f, out); }

void ApplyBrightness(uint8_t *pixels, size_t count, int stride, float brightness) {
    if (brightness >= 1.0f) return;
    // One multiply per byte value, looked up: the same rounding everywhere it is applied.
    uint8_t table[256];
    for (int v = 0; v < 256; ++v) table[v] = (uint8_t)std::min(255, (int)(v * brightness + 0.5f));
    for (size_t i = 0; i < count; ++i, pixels += stride) {
        pixels[0] = table[pixels[0]];
        pixels[1] = table[pixels[1]];
        pixels[2] = table[pixels[2]];
    }
}

const wchar_t *ToString(ComponentDisplays displays) { return kComponentDisplays[(int)displays]; }

bool Parse(std::wstring_view text, ComponentDisplays *out) {
    for (size_t i = 0; i < ARRAYSIZE(kComponentDisplays); ++i)
        if (EqualsNoCase(text, kComponentDisplays[i])) return *out = (ComponentDisplays)i, true;
    return false;
}

const wchar_t *ToString(OtherDisplays displays) { return kOtherDisplays[(int)displays]; }

bool Parse(std::wstring_view text, OtherDisplays *out) {
    for (size_t i = 0; i < ARRAYSIZE(kOtherDisplays); ++i)
        if (EqualsNoCase(text, kOtherDisplays[i])) return *out = (OtherDisplays)i, true;
    return false;
}

const wchar_t *ToString(KeepDisplayOn keep) { return kKeepDisplayOn[(int)keep]; }

bool Parse(std::wstring_view text, KeepDisplayOn *out) {
    for (size_t i = 0; i < ARRAYSIZE(kKeepDisplayOn); ++i)
        if (EqualsNoCase(text, kKeepDisplayOn[i])) return *out = (KeepDisplayOn)i, true;
    return false;
}

const wchar_t *ToString(PasswordReturnKey key) { return kPasswordReturnKeys[(int)key]; }

bool Parse(std::wstring_view text, PasswordReturnKey *out) {
    for (size_t i = 0; i < ARRAYSIZE(kPasswordReturnKeys); ++i)
        if (EqualsNoCase(text, kPasswordReturnKeys[i])) return *out = (PasswordReturnKey)i, true;
    return false;
}

const wchar_t *ToString(RotationTrigger trigger) { return kRotationTriggers[(int)trigger]; }

bool Parse(std::wstring_view text, RotationTrigger *out) {
    for (size_t i = 0; i < ARRAYSIZE(kRotationTriggers); ++i)
        if (EqualsNoCase(text, kRotationTriggers[i])) return *out = (RotationTrigger)i, true;
    return false;
}

const wchar_t *ToString(RenderQuality quality) { return kRenderQualities[(int)quality]; }

bool Parse(std::wstring_view text, RenderQuality *out) {
    for (size_t i = 0; i < ARRAYSIZE(kRenderQualities); ++i)
        if (EqualsNoCase(text, kRenderQualities[i])) return *out = (RenderQuality)i, true;
    return false;
}

int FrameRateNow(const RenderSettings &render, bool onBattery, bool energySaver) {
    if (energySaver) return render.fpsOnSaver;
    return onBattery ? render.fpsOnBattery : render.fps;
}

int ComponentFrameRateNow(const RenderSettings &render, bool onBattery, bool energySaver, alc::Paused paused) {
    const int power = onBattery ? render.componentFpsOnBattery : render.componentFps;
    if (!energySaver) return power;
    if (render.componentFpsOnSaver != kFpsStill) return render.componentFpsOnSaver;
    switch (paused) {
    case alc::Paused::Pause: return kFpsStill;
    case alc::Paused::BatteryRate: return render.componentFpsOnBattery;
    default: return power;
    }
}
bool ParseRenderFps(std::wstring_view text, int *fps) { return ParseFrameRate(text, fps); }
bool ParseComponentFps(std::wstring_view text, int *fps) { return ParseMovingFrameRate(text, fps); }
std::wstring RenderFpsText(int fps) { return FrameRateText(fps); }

const wchar_t *ToString(RotationOrder order) { return kRotationOrders[(int)order]; }

bool ParsePeriodTime(std::wstring_view text, int *start, int *end) {
    const size_t dash = text.find(L'-');
    if (dash == std::wstring_view::npos) return false;
    int a = 0, b = 0;
    if (!ParseDayTime(Trim(text.substr(0, dash)), &a) || !ParseDayTime(Trim(text.substr(dash + 1)), &b)) return false;
    *start = a;
    *end = b;
    return true;
}

std::wstring PeriodTimeText(int start, int end) {
    return Format(L"%02d:%02d-%02d:%02d", start / 60, start % 60, end / 60, end % 60);
}

bool ParsePeriodDays(std::wstring_view text, uint8_t *days) {
    uint8_t mask = 0;
    for (size_t at = 0; at <= text.size();) {
        size_t comma = text.find(L',', at);
        if (comma == std::wstring_view::npos) comma = text.size();
        const std::wstring_view name = Trim(text.substr(at, comma - at));
        at = comma + 1;
        size_t d = 0;
        while (d < 7 && !EqualsNoCase(name, kDayNames[d])) ++d;
        if (d == 7 || (mask & (1u << d))) return false;
        mask |= (uint8_t)(1u << d);
    }
    *days = mask;
    return true;
}

std::wstring PeriodDaysText(uint8_t days) {
    std::wstring out;
    for (size_t d = 0; d < 7; ++d)
        if (days & (1u << d)) out += (out.empty() ? L"" : L",") + std::wstring(kDayNames[d]);
    return out;
}

bool Parse(std::wstring_view text, RotationOrder *out) {
    for (size_t i = 0; i < ARRAYSIZE(kRotationOrders); ++i)
        if (EqualsNoCase(text, kRotationOrders[i])) return *out = (RotationOrder)i, true;
    return false;
}

bool IsTypedValueText(std::wstring_view value) {
    if (value.size() > 128) return false;
    for (wchar_t c : value)
        if (c < 0x20 || c == 0x7F) return false;
    return true;
}

const ThemeOverrides &Settings::OverridesFor(const std::wstring &themeId) const {
    static const ThemeOverrides none;
    const auto it = themeOverrides.find(themeId);
    return it == themeOverrides.end() ? none : it->second;
}

namespace {

// A comma-separated list of theme ids, kept in its order without repeats and cut at `max`. Ids that
// are not themes' are left out, and make the value count as malformed.
bool ParseThemeList(std::wstring_view value, size_t max, std::vector<std::wstring> *out) {
    bool ok = true;
    out->clear();
    for (size_t at = 0; at <= value.size() && !value.empty();) {
        size_t comma = value.find(L',', at);
        if (comma == std::wstring_view::npos) comma = value.size();
        const std::wstring id(Trim(value.substr(at, comma - at)));
        at = comma + 1;
        if (!IsThemeId(id)) {
            ok = false;
            continue;
        }
        if (out->size() < max && std::find(out->begin(), out->end(), id) == out->end()) out->push_back(id);
    }
    return ok;
}

// A comma-separated list of plugin ids (wallpaper ids), at most `max`, each once.
bool ParsePluginList(std::wstring_view value, size_t max, std::vector<std::wstring> *out) {
    bool ok = true;
    out->clear();
    for (size_t at = 0; at <= value.size() && !value.empty();) {
        size_t comma = value.find(L',', at);
        if (comma == std::wstring_view::npos) comma = value.size();
        const std::wstring id(Trim(value.substr(at, comma - at)));
        at = comma + 1;
        if (!IsWallpaperId(id)) {
            ok = false;
            continue;
        }
        if (out->size() < max && std::find(out->begin(), out->end(), id) == out->end()) out->push_back(id);
    }
    return ok;
}

std::wstring JoinThemeList(const std::vector<std::wstring> &ids, size_t max) {
    std::wstring joined;
    for (size_t i = 0; i < ids.size() && i < max; ++i) joined += (i ? L"," : L"") + ids[i];
    return joined;
}

// The periods as read so far, by their number in settings.ini, and which of them had a `time`.
struct PeriodsRead {
    std::map<int, RotationPeriod> periods;
    std::map<int, bool> timed;
};

// rotation_period.<n>.time, .days, .themes, .trigger, .minutes, .order, with n from 1.
bool ParseRotationPeriodKey(std::wstring_view rest, std::wstring_view value, PeriodsRead *read) {
    const size_t dot = rest.find(L'.');
    if (dot == std::wstring_view::npos) return false;
    long long n = 0;
    if (!ParseInt(rest.substr(0, dot), &n) || n < 1 || n > (long long)kRotationPeriodMax) return false;
    const std::wstring_view field = rest.substr(dot + 1);
    RotationPeriod &p = read->periods[(int)n];
    if (field == L"time") {
        if (!ParsePeriodTime(value, &p.start, &p.end)) return false;
        read->timed[(int)n] = true;
        return true;
    }
    if (field == L"days") return ParsePeriodDays(value, &p.days);
    if (field == L"themes") return ParseThemeList(value, kRotationMax, &p.themes);
    if (field == L"trigger") return Parse(value, &p.trigger);
    if (field == L"order") return Parse(value, &p.order);
    if (field == L"minutes") {
        long long m = 0;
        if (!ParseInt(value, &m) || m < kRotationMinutesMin || m > kRotationMinutesMax) return false;
        p.minutes = (int)m;
        return true;
    }
    return false;
}

// A key as a problem line shows it. settings.ini is written by any account of the machine and the line goes into
// the machine's log, so a key is cut to the length a value may have and what is not printable in it becomes '?':
// it can neither fill the log nor end its line and start one that reads as another program's.
std::wstring Shown(std::wstring_view key) {
    constexpr size_t kMost = 128;
    std::wstring out(key.substr(0, kMost));
    for (wchar_t &c : out)
        if (c < 0x20 || c == 0x7F || (c >= 0x80 && c < 0xA0) || c == 0x2028 || c == 0x2029) c = L'?';
    if (key.size() > kMost) out += L"...";
    return out;
}

// Reads the text into `out`, reporting malformed lines; a key missing or malformed keeps its
// default. `namesTheme` is set when a well-formed `theme` line was read.
void Read(const std::wstring &text, Settings *out, bool *namesTheme, std::vector<std::wstring> *problems) {
    Settings &s = *out;
    PeriodsRead periods;
    size_t lineNo = 0;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        std::wstring_view line = Trim(std::wstring_view(text).substr(start, end - start));
        start = end + 1;
        ++lineNo;
        if (line.empty() || line[0] == L'#' || line[0] == L';') continue;
        const size_t eq = line.find(L'=');
        if (eq == std::wstring_view::npos) {
            if (problems) problems->push_back(Format(L"line %zu: no '='", lineNo));
            continue;
        }
        const std::wstring_view key = Trim(line.substr(0, eq));
        const std::wstring_view value = Trim(line.substr(eq + 1));
        bool ok = true;
        if (key == L"monitor_mode") {
            if (value == L"duplicate") s.monitorMode = MonitorMode::Duplicate;
            else if (value == L"span") s.monitorMode = MonitorMode::Span;
            else if (value == L"per-monitor") s.monitorMode = MonitorMode::PerMonitor;
            else ok = false;
        } else if (key.substr(0, wcslen(kScreenPrefix)) == kScreenPrefix) {
            // A theme id; empty is the same as no line, the display showing `theme`.
            const std::wstring_view monitor = key.substr(wcslen(kScreenPrefix));
            ok = IsMonitorKey(monitor) && (value.empty() || IsThemeId(std::wstring(value)));
            if (ok && !value.empty()) s.screens[std::wstring(monitor)] = value;
        } else if (key == L"theme") {
            ok = IsThemeId(std::wstring(value));
            if (ok) s.theme = value, *namesTheme = true;
        } else if (key == L"theme_chosen") {
            long long n = 0;
            ok = ParseInt(value, &n) && n >= 0;
            if (ok) s.themeChosen = (uint64_t)n;
        } else if (key == L"components") {
            ok = ParseBool(value, &s.components);
        } else if (key == L"component_displays") {
            ok = Parse(value, &s.componentDisplays);
        } else if (key == L"other_displays") {
            ok = Parse(value, &s.otherDisplays);
        } else if (key == L"media") {
            ok = ParseBool(value, &s.media);
        } else if (key == L"component_input") {
            ok = ParseBool(value, &s.componentInput);
        } else if (key == L"component_network") {
            ok = ParseBool(value, &s.componentNetwork);
        } else if (key == L"restart_sign_in") {
            ok = ParseBool(value, &s.restartSignIn);
        } else if (key == L"sign_in_background_for_all") {
            ok = ParseBool(value, &s.signInBackgroundForAll);
        } else if (key == L"keep_display_on") {
            ok = Parse(value, &s.keepDisplayOn);
        } else if (key == L"password_return") {
            long long n = 0;
            ok = ParseInt(value, &n) && (n == 0 || (n >= kPasswordReturnMin && n <= kPasswordReturnMax));
            if (ok) s.passwordReturn = (int)n;
        } else if (key == L"password_return_key") {
            ok = Parse(value, &s.passwordReturnKey);
        } else if (key.substr(0, wcslen(kThemePrefix)) == kThemePrefix) {
            ok = ParseThemeOverride(key.substr(wcslen(kThemePrefix)), value, &s);
        } else if (key == L"audio") {
            ok = ParseBool(value, &s.audio.enabled);
        } else if (key == L"audio_device") {
            ok = value.size() < 512;
            if (ok) s.audio.device = value == L"auto" ? std::wstring() : std::wstring(value);
        } else if (key == L"audio_volume") {
            ok = ParseVolume(value, &s.audio.volume);
        } else if (key == L"video_audio") {
            ok = ParseBool(value, &s.audio.music.enabled);
        } else if (key == L"video_audio_volume") {
            ok = ParseVolume(value, &s.audio.music.volume);
        } else if (key == L"video_audio_yield") {
            ok = ParseBool(value, &s.audio.musicYields);
        } else if (key == L"greeting_audio") {
            ok = ParseBool(value, &s.audio.greeting.enabled);
        } else if (key == L"greeting_audio_volume") {
            ok = ParseVolume(value, &s.audio.greeting.volume);
        } else if (key == L"component_audio") {
            ok = ParseBool(value, &s.audio.components.enabled);
        } else if (key == L"component_audio_volume") {
            ok = ParseVolume(value, &s.audio.components.volume);
        } else if (key == L"tray") {
            ok = ParseBool(value, &s.tray);
        } else if (key == L"tray_recent") {
            long long n = 0;
            ok = ParseInt(value, &n) && n >= kTrayRecentMin && n <= kTrayRecentMax;
            if (ok) s.trayRecent = (int)n;
        } else if (key == L"recent") {
            ok = ParseThemeList(value, kRecentMax, &s.recent);
        } else if (key == L"favorites") {
            ok = ParseThemeList(value, kFavoritesMax, &s.favorites);
        } else if (key == L"theme_order") {
            ok = ParseThemeList(value, kThemeOrderMax, &s.themeOrder);
        } else if (key == L"disabled_plugins") {
            ok = ParsePluginList(value, kDisabledPluginsMax, &s.disabledPlugins);
        } else if (key == L"standalone_components") {
            // An imported component's id has the shape of a theme's: 16 lowercase hex digits.
            ok = ParseThemeList(value, kStandaloneComponentsMax, &s.standaloneComponents);
            s.standaloneComponents.erase(std::remove(s.standaloneComponents.begin(), s.standaloneComponents.end(), std::wstring(kDefaultTheme)), s.standaloneComponents.end());
        } else if (key == L"rotation") {
            ok = ParseBool(value, &s.rotation);
        } else if (key == L"rotation_themes") {
            ok = ParseThemeList(value, kRotationMax, &s.rotationThemes);
        } else if (key == L"rotation_trigger") {
            ok = Parse(value, &s.rotationTrigger);
        } else if (key == L"rotation_minutes") {
            long long n = 0;
            ok = ParseInt(value, &n) && n >= kRotationMinutesMin && n <= kRotationMinutesMax;
            if (ok) s.rotationMinutes = (int)n;
        } else if (key == L"rotation_order") {
            ok = Parse(value, &s.rotationOrder);
        } else if (key == L"rotation_periods") {
            ok = ParseBool(value, &s.rotationPeriodsOn);
        } else if (key.substr(0, wcslen(kRotationPeriodPrefix)) == kRotationPeriodPrefix) {
            ok = ParseRotationPeriodKey(key.substr(wcslen(kRotationPeriodPrefix)), value, &periods);
        } else if (key == L"render_quality") {
            ok = Parse(value, &s.render.quality);
        } else if (key == L"render_fps") {
            ok = ParseFrameRate(value, &s.render.fps);
        } else if (key == L"render_fps_battery") {
            ok = ParseFrameRate(value, &s.render.fpsOnBattery);
        } else if (key == L"render_fps_saver") {
            ok = ParseFrameRate(value, &s.render.fpsOnSaver);
        } else if (key == L"render_component_fps") {
            ok = ParseMovingFrameRate(value, &s.render.componentFps);
        } else if (key == L"render_component_fps_battery") {
            ok = ParseMovingFrameRate(value, &s.render.componentFpsOnBattery);
        } else if (key == L"render_component_fps_saver") {
            ok = ParseFrameRate(value, &s.render.componentFpsOnSaver);
        } else if (key == L"render_video_memory") {
            long long n = 0;
            if (EqualsNoCase(value, L"auto")) s.render.videoMemory = 0, ok = true;
            else {
                ok = ParseInt(value, &n) && n >= kVideoMemoryMin && n <= kVideoMemoryMax;
                if (ok) s.render.videoMemory = (int)n;
            }
        } else if (key == L"render_particles") {
            long long n = 0;
            ok = ParseInt(value, &n) && n >= kParticlesMin && n <= kParticlesMax;
            if (ok) s.render.particles = (int)n;
        } else if (key == L"render_gpu") {
            std::wstring id(value);
            for (wchar_t &c : id) c = (wchar_t)towlower(c);
            if (EqualsNoCase(value, L"auto")) s.render.gpu.clear(), ok = true;
            else if ((ok = gpu::IsId(id))) s.render.gpu = id;
        } else if (key == L"clock_hours") {
            ok = Parse(std::wstring(value), &s.clock.hours);
        } else if (key == L"clock_ampm") {
            ok = ParseBool(value, &s.clock.ampm);
        } else if (key == L"clock_date") {
            ok = Parse(std::wstring(value), &s.clock.date);
        } else if (key == L"clock_language") {
            ok = value.empty() || IsClockLanguage(std::wstring(value));
            if (ok) s.clock.locale = value;
        } else {
            if (problems) problems->push_back(Format(L"line %zu: unknown key '%s'", lineNo, Shown(key).c_str()));
            continue;
        }
        if (!ok && problems)
            problems->push_back(Format(L"line %zu: bad value for '%s'", lineNo, Shown(key).c_str()));
    }
    // The periods in their numbers' order; one without a time is left out.
    for (const auto &[n, p] : periods.periods) {
        if (periods.timed.count(n)) s.rotationPeriods.push_back(p);
        else if (problems) problems->push_back(Format(L"rotation_period.%d has no time", n));
    }
}

// theme.<theme id>.* for every theme, in id order.
void AppendOverrides(const Settings &s, std::wstring *out) {
    for (const auto &[themeId, o] : s.themeOverrides) {
        const std::wstring prefix = kThemePrefix + themeId + L".";
        if (o.wallpaper) *out += prefix + L"wallpaper = " + *o.wallpaper + L"\r\n";
        if (o.fit) *out += prefix + L"fit = " + ToString(*o.fit) + L"\r\n";
        if (o.focus) *out += prefix + L"focus = " + FocusText(*o.focus) + L"\r\n";
        if (o.wake) *out += prefix + L"wake = " + ToString(*o.wake) + L"\r\n";
        if (o.wakeSeconds) *out += prefix + L"wake-duration = " + Format(L"%g", *o.wakeSeconds) + L"\r\n";
        if (o.brightness) *out += prefix + L"brightness = " + Format(L"%g", *o.brightness) + L"\r\n";
        if (o.blur) *out += prefix + L"blur = " + Format(L"%g", *o.blur) + L"\r\n";
        if (o.crossfade) *out += prefix + L"crossfade = " + Format(L"%g", *o.crossfade) + L"\r\n";
        if (o.material) *out += prefix + L"material = " + (o.material->empty() ? L"none" : *o.material) + L"\r\n";
        if (o.wallpaperInteractive)
            *out += prefix + L"wallpaper_interactive = " + (*o.wallpaperInteractive ? L"true" : L"false") + L"\r\n";
        if (o.still) *out += prefix + L"still = " + *o.still + L"\r\n";
        if (o.greeting) *out += prefix + L"greeting = " + (*o.greeting ? L"true" : L"false") + L"\r\n";
        if (o.greetingVolume) *out += prefix + L"greeting-volume = " + Format(L"%g", *o.greetingVolume) + L"\r\n";
        if (o.greetingSounds) {
            std::wstring list;
            for (const std::wstring &ref : *o.greetingSounds) list += (list.empty() ? L"" : L",") + ref;
            *out += prefix + L"greeting-sounds = " + list + L"\r\n";
        }
        if (o.music) *out += prefix + L"music = " + *o.music + L"\r\n";
        if (o.musicVolume) *out += prefix + L"music-volume = " + Format(L"%g", *o.musicVolume) + L"\r\n";
        if (o.musicCrossfade) *out += prefix + L"music-crossfade = " + Format(L"%g", *o.musicCrossfade) + L"\r\n";
        if (o.order && !o.order->empty()) {
            std::wstring list;
            for (const std::wstring &id : *o.order) list += (list.empty() ? L"" : L",") + id;
            *out += prefix + L"order = " + list + L"\r\n";
        }
        for (const auto &[key, value] : o.wallpaperValues)
            *out += prefix + L"wallpaper." + key + L" = " + value + L"\r\n";
        for (const auto &[instance, io] : o.instances) {
            if (io.ref) *out += prefix + instance + L".ref = " + *io.ref + L"\r\n";
            if (io.visible) *out += prefix + instance + L".visible = " + (*io.visible ? L"true" : L"false") + L"\r\n";
            for (const auto &[key, value] : io.values) *out += prefix + instance + L"." + key + L" = " + value + L"\r\n";
        }
    }
}

}  // namespace

Settings ParseSettings(const std::wstring &text, std::vector<std::wstring> *problems) {
    Settings s;
    bool namesTheme = false;
    Read(text, &s, &namesTheme, problems);
    if (!namesTheme && problems) problems->push_back(L"has no valid theme -- using the default theme");
    return s;
}

bool NamesATheme(const std::wstring &text) {
    Settings s;
    bool namesTheme = false;
    Read(text, &s, &namesTheme, nullptr);
    return namesTheme;
}

std::wstring SerializeSettings(const Settings &s) {
    std::wstring out = L"# AnimeLogon settings. Edit through the AnimeLogon settings app.\r\n";
    out += L"monitor_mode = " + std::wstring(ToString(s.monitorMode)) + L"\r\n";
    out += L"theme = " + s.theme + L"\r\n";
    out += L"theme_chosen = " + std::to_wstring(s.themeChosen) + L"\r\n";
    for (const auto &[monitor, id] : s.screens) out += kScreenPrefix + monitor + L" = " + id + L"\r\n";
    out += L"components = " + std::wstring(s.components ? L"true" : L"false") + L"\r\n";
    out += L"component_displays = " + std::wstring(ToString(s.componentDisplays)) + L"\r\n";
    out += L"other_displays = " + std::wstring(ToString(s.otherDisplays)) + L"\r\n";
    out += L"media = " + std::wstring(s.media ? L"true" : L"false") + L"\r\n";
    out += L"component_input = " + std::wstring(s.componentInput ? L"true" : L"false") + L"\r\n";
    out += L"component_network = " + std::wstring(s.componentNetwork ? L"true" : L"false") + L"\r\n";
    out += L"restart_sign_in = " + std::wstring(s.restartSignIn ? L"true" : L"false") + L"\r\n";
    out += L"sign_in_background_for_all = " + std::wstring(s.signInBackgroundForAll ? L"true" : L"false") + L"\r\n";
    out += L"keep_display_on = " + std::wstring(ToString(s.keepDisplayOn)) + L"\r\n";
    out += L"password_return = " + std::to_wstring(s.passwordReturn) + L"\r\n";
    out += L"password_return_key = " + std::wstring(ToString(s.passwordReturnKey)) + L"\r\n";
    const ClockStyle &style = s.clock;
    out += L"clock_hours = " + std::wstring(ToString(style.hours)) + L"\r\n";
    out += L"clock_ampm = " + std::wstring(style.ampm ? L"true" : L"false") + L"\r\n";
    out += L"clock_date = " + std::wstring(ToString(style.date)) + L"\r\n";
    out += L"clock_language = " + style.locale + L"\r\n";
    out += L"audio = " + std::wstring(s.audio.enabled ? L"true" : L"false") + L"\r\n";
    out += L"audio_device = " + (s.audio.device.empty() ? std::wstring(L"auto") : s.audio.device) + L"\r\n";
    out += L"audio_volume = " + std::to_wstring(s.audio.volume) + L"\r\n";
    out += L"video_audio = " + std::wstring(s.audio.music.enabled ? L"true" : L"false") + L"\r\n";
    out += L"video_audio_volume = " + std::to_wstring(s.audio.music.volume) + L"\r\n";
    out += L"video_audio_yield = " + std::wstring(s.audio.musicYields ? L"true" : L"false") + L"\r\n";
    out += L"greeting_audio = " + std::wstring(s.audio.greeting.enabled ? L"true" : L"false") + L"\r\n";
    out += L"greeting_audio_volume = " + std::to_wstring(s.audio.greeting.volume) + L"\r\n";
    out += L"component_audio = " + std::wstring(s.audio.components.enabled ? L"true" : L"false") + L"\r\n";
    out += L"component_audio_volume = " + std::to_wstring(s.audio.components.volume) + L"\r\n";
    out += L"tray = " + std::wstring(s.tray ? L"true" : L"false") + L"\r\n";
    out += L"tray_recent = " + std::to_wstring(s.trayRecent) + L"\r\n";
    out += L"recent = " + JoinThemeList(s.recent, kRecentMax) + L"\r\n";
    out += L"favorites = " + JoinThemeList(s.favorites, kFavoritesMax) + L"\r\n";
    out += L"theme_order = " + JoinThemeList(s.themeOrder, kThemeOrderMax) + L"\r\n";
    out += L"disabled_plugins = " + JoinThemeList(s.disabledPlugins, kDisabledPluginsMax) + L"\r\n";
    out += L"standalone_components = " + JoinThemeList(s.standaloneComponents, kStandaloneComponentsMax) + L"\r\n";
    out += L"rotation = " + std::wstring(s.rotation ? L"true" : L"false") + L"\r\n";
    out += L"rotation_themes = " + JoinThemeList(s.rotationThemes, kRotationMax) + L"\r\n";
    out += L"rotation_trigger = " + std::wstring(ToString(s.rotationTrigger)) + L"\r\n";
    out += L"rotation_minutes = " + std::to_wstring(s.rotationMinutes) + L"\r\n";
    out += L"rotation_order = " + std::wstring(ToString(s.rotationOrder)) + L"\r\n";
    out += L"rotation_periods = " + std::wstring(s.rotationPeriodsOn ? L"true" : L"false") + L"\r\n";
    for (size_t i = 0; i < s.rotationPeriods.size() && i < kRotationPeriodMax; ++i) {
        const RotationPeriod &p = s.rotationPeriods[i];
        const std::wstring prefix = kRotationPeriodPrefix + std::to_wstring(i + 1) + L".";
        out += prefix + L"time = " + PeriodTimeText(p.start, p.end) + L"\r\n";
        out += prefix + L"days = " + PeriodDaysText(p.days) + L"\r\n";
        out += prefix + L"themes = " + JoinThemeList(p.themes, kRotationMax) + L"\r\n";
        out += prefix + L"trigger = " + std::wstring(ToString(p.trigger)) + L"\r\n";
        out += prefix + L"minutes = " + std::to_wstring(p.minutes) + L"\r\n";
        out += prefix + L"order = " + std::wstring(ToString(p.order)) + L"\r\n";
    }
    const RenderSettings &r = s.render;
    out += L"render_quality = " + std::wstring(ToString(r.quality)) + L"\r\n";
    out += L"render_fps = " + FrameRateText(r.fps) + L"\r\n";
    out += L"render_fps_battery = " + FrameRateText(r.fpsOnBattery) + L"\r\n";
    out += L"render_fps_saver = " + FrameRateText(r.fpsOnSaver) + L"\r\n";
    out += L"render_component_fps = " + FrameRateText(r.componentFps) + L"\r\n";
    out += L"render_component_fps_battery = " + FrameRateText(r.componentFpsOnBattery) + L"\r\n";
    out += L"render_component_fps_saver = " + FrameRateText(r.componentFpsOnSaver) + L"\r\n";
    out += L"render_video_memory = " + (r.videoMemory ? std::to_wstring(r.videoMemory) : std::wstring(L"auto")) + L"\r\n";
    out += L"render_particles = " + std::to_wstring(r.particles) + L"\r\n";
    out += L"render_gpu = " + (r.gpu.empty() ? std::wstring(L"auto") : r.gpu) + L"\r\n";
    AppendOverrides(s, &out);
    return out;
}

float MusicGain(const AudioSettings &a, double themeVolume) {
    if (!a.enabled || !a.music.enabled) return 0.0f;
    const double theme = themeVolume > 0 ? (themeVolume < 1 ? themeVolume : 1.0) : 0.0;
    return (float)(a.volume / 100.0 * (a.music.volume / 100.0) * theme);
}

float GreetingGain(const AudioSettings &a, double themeVolume) {
    if (!a.enabled || !a.greeting.enabled) return 0.0f;
    const double theme = themeVolume > 0 ? (themeVolume < 1 ? themeVolume : 1.0) : 0.0;
    return (float)(a.volume / 100.0 * (a.greeting.volume / 100.0) * theme);
}

Settings LoadSettings(bool requireTrusted, std::wstring *why) {
    Settings s;
    TryLoadSettings(requireTrusted, &s, why);
    return s;
}

SettingsFile TryLoadSettings(bool requireTrusted, Settings *out, std::wstring *why) {
    *out = Settings{};
    const std::wstring path = paths::SettingsPath();
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes)) {
        const DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return SettingsFile::Missing;
        if (why) *why = L"settings.ini cannot be looked at (" + std::to_wstring(e) + L")";
        return SettingsFile::Unreadable;
    }
    std::wstring reason;
    if (requireTrusted && !secure::IsTrusted(path, &reason)) {
        if (why) *why = L"settings.ini " + reason;
        return SettingsFile::Unreadable;
    }
    if (attributes.nFileSizeHigh || attributes.nFileSizeLow > kMaxSettingsBytes) {
        if (why) *why = L"settings.ini is larger than " + std::to_wstring(kMaxSettingsBytes) + L" bytes";
        return SettingsFile::Unreadable;
    }
    // The settings app holds the file exclusively while it rewrites it.
    std::vector<uint8_t> bytes;
    bool read = false;
    DWORD error = ERROR_SUCCESS;
    for (int attempt = 0; attempt < kReadAttempts && !read; ++attempt) {
        read = secure::ReadFileBytes(path, &bytes, kMaxSettingsBytes);
        error = read ? ERROR_SUCCESS : GetLastError();
        if (!read && error != ERROR_SHARING_VIOLATION) break;
        if (!read) Sleep(kRetryMs);
    }
    if (!read) {
        if (why) *why = L"settings.ini could not be read (" + std::to_wstring(error) + L")";
        return SettingsFile::Unreadable;
    }
    size_t skip = (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) ? 3 : 0;
    std::vector<std::wstring> problems;
    Settings s = ParseSettings(FromUtf8(std::string_view((const char *)bytes.data() + skip, bytes.size() - skip)),
                               &problems);
    // The services read the file every few seconds; a broken line is written to the log once, and
    // again only after the file's problems change (or it was clean in between).
    std::wstring all;
    for (const std::wstring &p : problems) all += p + L'\n';
    static std::mutex said;
    static std::wstring last;
    bool fresh = false;
    {
        std::lock_guard<std::mutex> l(said);
        fresh = all != last;
        last = all;
    }
    // The first of them only: the file is anybody's to write, and one with a broken line on each of its lines,
    // changed every few seconds, would otherwise turn the log over in minutes.
    constexpr size_t kMostSaid = 16;
    if (fresh) {
        for (size_t i = 0; i < problems.size() && i < kMostSaid; ++i) ALOG(L"settings.ini %s", problems[i].c_str());
        if (problems.size() > kMostSaid) ALOG(L"settings.ini has %zu more lines that cannot be read", problems.size() - kMostSaid);
    }
    *out = std::move(s);
    return SettingsFile::Read;
}

}  // namespace animelogon
