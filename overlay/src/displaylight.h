// How a display shows light, for drawing to it: whether Windows has HDR on for it ("Use HDR" in its
// display settings), the brightness Windows shows SDR content at there, and how bright the display can go.
//
// On an HDR display the lock screen presents through a swap chain of half floats in scRGB (linear, BT.709
// primaries, 1.0 = 80 nits), as Windows' own compositor does. Everything is drawn as on any other display,
// into a picture of half floats that holds what an SDR display's picture would -- gamma-encoded sRGB values,
// 1.0 being SDR white -- with room above 1 for brighter sources; a last pass turns that into scRGB at the
// display's SDR white (ToScRgb), so SDR content looks as it does in every other window there.
//
// HDR sources (none yet) are kept only as HDR and drawn on either kind of display: they come into the picture
// through FromScRgbTo (linear scRGB values, such as a JPEG XR still read as half floats) and FromPqTo (BT.2020
// values encoded with SMPTE ST 2084, as HDR10 video is), for the display's Target (TargetOf): on an HDR display
// above SDR white as far as its peak, compressed past that by BT.2390's curve; on an SDR display compressed
// within its white, into the same eight-bit picture as everything else. overlay/shaders/light.hlsl has the same
// on the graphics card.
#pragma once

#include <windows.h>

#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>
#include <vector>

namespace displaylight {

// The nits scRGB's 1.0 stands for.
constexpr float kScRgbNits = 80.0f;
// The SDR white taken when Windows does not say: its own unit, DISPLAYCONFIG_SDR_WHITE_LEVEL's 1000.
constexpr float kAssumedSdrWhite = 80.0f;

struct Light {
    bool hdr = false;        // Windows shows this display in HDR: its output's colour space is ST 2084 / BT.2020
    bool found = false;      // a DXGI output of this display answered; without one it is taken for SDR
    bool whiteRead = false;  // Windows said the SDR white; else kAssumedSdrWhite stands in
    bool forced = false;     // a test build took the display for HDR (ANIMELOGON_TEST_HDR)
    float sdrWhite = kAssumedSdrWhite;  // nits SDR content is shown at: 1.0 in the composition
    float peak = 0.0f;                  // DXGI_OUTPUT_DESC1 MaxLuminance, nits; 0 when not known
    float fullFrame = 0.0f;             // MaxFullFrameLuminance
    std::wstring device;                // the GDI name, \\.\DISPLAYn
    long whiteError = 0;                // what DisplayConfigGetDeviceInfo said when it could not tell

    // What the composition's 1.0 is multiplied by in scRGB.
    float Gain() const { return sdrWhite / kScRgbNits; }
    // Another swap chain is needed when this changes; a new SDR white only changes the last pass.
    bool SameMode(const Light &o) const { return hdr == o.hdr; }
};

struct Target;
// What a brighter source is drawn for on this display (FromPqTo, FromScRgbTo): defined below.
inline Target TargetOf(const Light &l);

// ---- The maths, the same as light.hlsl's ----

// The sRGB curve from a gamma-encoded value to linear light, piecewise as Windows applies it to SDR content in
// HDR; extended: it goes on past 1 and is mirrored below 0.
inline float SrgbToLinear(float v) {
    const float a = std::fabs(v);
    const float l = a <= 0.04045f ? a / 12.92f : std::pow((a + 0.055f) / 1.055f, 2.4f);
    return std::copysign(l, v);
}

inline float LinearToSrgb(float l) {
    const float a = std::fabs(l);
    const float v = a <= 0.0031308f ? a * 12.92f : 1.055f * std::pow(a, 1.0f / 2.4f) - 0.055f;
    return std::copysign(v, l);
}

// A value of the composition (1 = SDR white) in scRGB on a display whose SDR white is `white` nits.
inline float ToScRgb(float v, float white) { return SrgbToLinear(v) * (white / kScRgbNits); }

// The way back: an scRGB value as the composition holds it there. Also the entry for a linear scRGB source.
inline float FromScRgb(float scrgb, float white) { return LinearToSrgb(scrgb * (kScRgbNits / white)); }

// SMPTE ST 2084 (PQ): a code value 0..1 to nits, 0..10000.
inline float PqToNits(float e) {
    constexpr float m1 = 2610.0f / 16384.0f, m2 = 2523.0f / 4096.0f * 128.0f;
    constexpr float c1 = 3424.0f / 4096.0f, c2 = 2413.0f / 4096.0f * 32.0f, c3 = 2392.0f / 4096.0f * 32.0f;
    const float p = std::pow(std::clamp(e, 0.0f, 1.0f), 1.0f / m2);
    return 10000.0f * std::pow(std::max(p - c1, 0.0f) / (c2 - c3 * p), 1.0f / m1);
}

// Linear BT.2020 to linear BT.709 (ITU-R BT.2087); colours outside BT.709 come out below 0 or above 1.
inline void Bt2020To709(const float in[3], float out[3]) {
    out[0] = 1.6605f * in[0] - 0.5876f * in[1] - 0.0728f * in[2];
    out[1] = -0.1246f * in[0] + 1.1329f * in[1] - 0.0083f * in[2];
    out[2] = -0.0182f * in[0] - 0.1006f * in[1] + 1.1187f * in[2];
}

// The entry for a PQ source: its BT.2020 code values as the composition holds them on a display whose SDR white
// is `white` nits (a value of 203 nits shows at 203 nits), nothing compressed.
inline void FromPq(const float pq[3], float white, float out[3]) {
    const float nits[3] = {PqToNits(pq[0]), PqToNits(pq[1]), PqToNits(pq[2])};
    Bt2020To709(nits, out);
    for (int c = 0; c < 3; ++c) out[c] = LinearToSrgb(out[c] / white);
}

// The inverse of PqToNits.
inline float NitsToPq(float nits) {
    constexpr float m1 = 2610.0f / 16384.0f, m2 = 2523.0f / 4096.0f * 128.0f;
    constexpr float c1 = 3424.0f / 4096.0f, c2 = 2413.0f / 4096.0f * 32.0f, c3 = 2392.0f / 4096.0f * 32.0f;
    const float y = std::pow(std::clamp(nits / 10000.0f, 0.0f, 1.0f), m1);
    return std::pow((c1 + c2 * y) / (1.0f + c3 * y), m2);
}

// ITU-R BT.2390's EETF: a brightness of a source whose brightest is `sourcePeak` nits (its MaxCLL, or its
// mastering display's) brought within `targetPeak`, in PQ where the eye's steps are even. Below the knee it is
// left as it is; above, it bends over to reach `targetPeak` at `sourcePeak`. Nothing changes when the source is
// no brighter than the target.
inline float ToneMap(float nits, float sourcePeak, float targetPeak) {
    if (!(sourcePeak > targetPeak) || !(targetPeak > 0.0f) || nits <= 0.0f) return std::max(nits, 0.0f);
    const float top = NitsToPq(sourcePeak), most = NitsToPq(targetPeak) / top;
    const float e = std::min(NitsToPq(nits) / top, 1.0f), knee = std::max(1.5f * most - 0.5f, 0.0f);
    // A source whose peak is so little past the target's that PQ, in floats, does not tell the two apart -- within
    // some 0.01 % of it -- has nothing to bend: the knee is at the peak itself or, by rounding, past it, where the
    // curve would be 0 divided by 0 and light past the source's peak would be let through as it is. Its light is
    // cut off at the target.
    if (!(knee < 1.0f)) return std::min(nits, targetPeak);
    if (e < knee) return nits;
    const float t = (e - knee) / (1.0f - knee), t2 = t * t, t3 = t2 * t;
    const float bent = (2 * t3 - 3 * t2 + 1) * knee + (t3 - 2 * t2 + t) * (1.0f - knee) + (-2 * t3 + 3 * t2) * most;
    return PqToNits(bent * top);
}

// The SDR white an HDR source's brightness is taken at on an SDR display: BT.2408's reference white, so that its
// diffuse white is about the display's white.
constexpr float kSdrReferenceNits = 203.0f;

// What a brighter source is drawn for: on an HDR display its SDR white and its peak (0 when the display does not
// say, and nothing is compressed); on an SDR display everything is brought within its white, 1.0.
struct Target {
    float white = kSdrReferenceNits;  // the nits the composition's 1.0 stands for
    float peak = kSdrReferenceNits;   // the brightest it shows, nits
};

inline Target SdrTarget() { return {kSdrReferenceNits, kSdrReferenceNits}; }

inline Target TargetOf(const Light &l) { return l.hdr ? Target{l.sdrWhite, l.peak} : SdrTarget(); }

// Linear BT.709 nits as the composition holds them for `to`, compressed as ToneMap does by the brightest channel so
// that colours keep their hue: past 1 only on an HDR display, never past its peak when it gives one.
inline void FromNitsTo(const float nits[3], float sourcePeak, const Target &to, float out[3]) {
    const float most = std::max({nits[0], nits[1], nits[2]});
    const float scale = most > 0.0f && to.peak > 0.0f ? ToneMap(most, sourcePeak, to.peak) / most : 1.0f;
    for (int c = 0; c < 3; ++c) out[c] = LinearToSrgb(nits[c] * scale / to.white);
}

// The entries for later sources, onto either kind of display: BT.2020 PQ code values (HDR10 video), and linear
// scRGB values (a JPEG XR still read as half floats). `sourcePeak` is the source's MaxCLL or mastering peak, nits.
inline void FromPqTo(const float pq[3], float sourcePeak, const Target &to, float out[3]) {
    const float in[3] = {PqToNits(pq[0]), PqToNits(pq[1]), PqToNits(pq[2])};
    float nits[3];
    Bt2020To709(in, nits);
    FromNitsTo(nits, sourcePeak, to, out);
}

inline void FromScRgbTo(const float scrgb[3], float sourcePeak, const Target &to, float out[3]) {
    const float nits[3] = {scrgb[0] * kScRgbNits, scrgb[1] * kScRgbNits, scrgb[2] * kScRgbNits};
    FromNitsTo(nits, sourcePeak, to, out);
}

// ---- Asking Windows ----

namespace detail {

// SDR white of the display whose GDI name is `device`, from the display configuration's paths: true and the nits
// when it answered, else the error.
inline bool SdrWhite(const std::vector<DISPLAYCONFIG_PATH_INFO> &paths, const std::wstring &device, float *nits, long *error) {
    *error = ERROR_NOT_FOUND;
    for (const DISPLAYCONFIG_PATH_INFO &p : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = p.sourceInfo.adapterId;
        source.header.id = p.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || _wcsicmp(source.viewGdiDeviceName, device.c_str()) != 0)
            continue;
        DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
        white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        white.header.size = sizeof(white);
        white.header.adapterId = p.targetInfo.adapterId;
        white.header.id = p.targetInfo.id;
        *error = DisplayConfigGetDeviceInfo(&white.header);
        // 1000 is 80 nits. Nothing below that is shown, and nothing far past the slider's end is believed.
        if (*error != ERROR_SUCCESS || white.SDRWhiteLevel < 1000 || white.SDRWhiteLevel > 12500) {
            if (*error == ERROR_SUCCESS) *error = -(long)white.SDRWhiteLevel;
            return false;
        }
        *nits = white.SDRWhiteLevel * (kScRgbNits / 1000.0f);
        return true;
    }
    return false;
}

// The display configuration's active paths; none when it cannot be read.
inline std::vector<DISPLAYCONFIG_PATH_INFO> Paths() {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS || !pathCount) return paths;
    paths.resize(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount ? modeCount : 1);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS)
        paths.clear();
    else
        paths.resize(pathCount);
    return paths;
}

}  // namespace detail

// What a reading of the displays was made with: its factory says when it no longer holds (IsCurrent turns false
// when displays come or go, or HDR is switched on or off, so a new one has to be made to see that).
struct Survey {
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    bool Stale() const { return !factory || !factory->IsCurrent(); }
};

// The light of each display in `displays` (desktop rectangles, as EnumDisplayMonitors gives them).
inline std::vector<Light> Of(const std::vector<RECT> &displays, Survey *survey = nullptr) {
    std::vector<Light> lights(displays.size());
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return lights;
    if (survey) survey->factory = factory;
    // Every card's outputs: on a computer with two cards a display may be listed under either.
    struct Output {
        HMONITOR monitor;
        DXGI_OUTPUT_DESC1 desc;
    };
    std::vector<Output> outputs;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++a) {
        Microsoft::WRL::ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, output.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++o) {
            Microsoft::WRL::ComPtr<IDXGIOutput6> six;
            Output out{};
            if (FAILED(output.As(&six)) || FAILED(six->GetDesc1(&out.desc))) continue;
            out.monitor = out.desc.Monitor;
            outputs.push_back(out);
        }
    }
    const std::vector<DISPLAYCONFIG_PATH_INFO> paths = detail::Paths();
    for (size_t i = 0; i < displays.size(); ++i) {
        Light &l = lights[i];
        const HMONITOR monitor = MonitorFromRect(&displays[i], MONITOR_DEFAULTTONULL);
        const auto it = std::find_if(outputs.begin(), outputs.end(), [&](const Output &o) { return monitor && o.monitor == monitor; });
        if (it != outputs.end()) {
            l.found = true;
            l.hdr = it->desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            l.peak = it->desc.MaxLuminance;
            l.fullFrame = it->desc.MaxFullFrameLuminance;
            l.device = it->desc.DeviceName;
            float nits = kAssumedSdrWhite;
            l.whiteRead = detail::SdrWhite(paths, l.device, &nits, &l.whiteError);
            l.sdrWhite = l.whiteRead ? nits : kAssumedSdrWhite;
        }
#ifdef ANIMELOGON_TEST_HDR
        // A test build only (CMake ANIMELOGON_TEST_HDR, never in a release): every display goes through the HDR
        // composition, at an SDR white of scRGB's own 1.0, which an SDR display shows as its white -- so on one
        // the picture is to look as the SDR path's.
        l.hdr = true;
        l.forced = true;
        l.sdrWhite = kScRgbNits;
#endif
    }
    return lights;
}

// The SDR white of each display in `lights` read again: the slider can move while the outputs stay as they were,
// which DXGI does not notice. Cheap -- one display configuration query -- unlike Of.
inline void ReadWhites(std::vector<Light> *lights) {
    const std::vector<DISPLAYCONFIG_PATH_INFO> paths = detail::Paths();
    for (Light &l : *lights) {
        if (!l.found || l.forced) continue;
        float nits = kAssumedSdrWhite;
        l.whiteRead = detail::SdrWhite(paths, l.device, &nits, &l.whiteError);
        l.sdrWhite = l.whiteRead ? nits : kAssumedSdrWhite;
    }
}

// One line for the log.
inline std::wstring Describe(const Light &l) {
    wchar_t line[320];
    if (!l.found) {
        swprintf_s(line, L"no DXGI output answered for it -- taken for SDR");
        return line;
    }
    wchar_t white[96];
    if (l.whiteRead) swprintf_s(white, L"SDR white %.0f nits", l.sdrWhite);
    else swprintf_s(white, L"SDR white not given (%ld) -- %.0f nits taken", l.whiteError, kAssumedSdrWhite);
    swprintf_s(line, L"%s: HDR %s%s, %s, peak %.0f nits, full frame %.0f nits", l.device.c_str(), l.hdr ? L"on" : L"off",
               l.forced ? L" (forced by this test build)" : L"", white, l.peak, l.fullFrame);
    return line;
}

}  // namespace displaylight
