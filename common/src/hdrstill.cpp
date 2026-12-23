#include "animelogon/hdrstill.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "animelogon/bitmap.h"

namespace animelogon::hdrstill {
namespace {

constexpr uint32_t kFlags = 0x1 | 0x2 | 0x4 | 0x8 | 0x1000;  // CAPS, HEIGHT, WIDTH, PITCH, PIXELFORMAT
constexpr uint32_t kFourCc = 0x30315844;                      // "DX10"
constexpr uint32_t kCapsTexture = 0x1000;
constexpr uint32_t kR10G10B10A2 = 24;  // DXGI_FORMAT_R10G10B10A2_UNORM
constexpr uint32_t kTexture2d = 3;     // D3D10_RESOURCE_DIMENSION_TEXTURE2D
constexpr uint32_t kOpaque = 3;        // DDS_ALPHA_MODE_OPAQUE
constexpr uint32_t kAlphaBits = 3u << 30;

uint32_t U32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

void Put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

uint64_t PixelBytes(int width, int height) { return (uint64_t)width * (uint64_t)height * 4; }

// Linear BT.709 to linear BT.2020 and back (ITU-R BT.2087).
void Bt709To2020(const float in[3], float out[3]) {
    out[0] = 0.6274f * in[0] + 0.3293f * in[1] + 0.0433f * in[2];
    out[1] = 0.0691f * in[0] + 0.9195f * in[1] + 0.0114f * in[2];
    out[2] = 0.0164f * in[0] + 0.0880f * in[1] + 0.8956f * in[2];
}

void Bt2020To709(const float in[3], float out[3]) {
    out[0] = 1.6605f * in[0] - 0.5876f * in[1] - 0.0728f * in[2];
    out[1] = -0.1246f * in[0] + 1.1329f * in[1] - 0.0083f * in[2];
    out[2] = -0.0182f * in[0] - 0.1006f * in[1] + 1.1187f * in[2];
}

// The nits of each of the 1024 codes.
const std::array<float, 1024> &CodeNits() {
    static const std::array<float, 1024> table = [] {
        std::array<float, 1024> t{};
        for (int i = 0; i < 1024; ++i) t[i] = PqToNits(i / 1023.0f);
        return t;
    }();
    return table;
}

// Where each of the 255 steps of an 8-bit sRGB value begins in linear light: a value takes the code of
// the steps at or below it, which is the nearest code to its encoding.
const std::array<float, 255> &SrgbSteps() {
    static const std::array<float, 255> table = [] {
        std::array<float, 255> t{};
        for (int k = 1; k <= 255; ++k) {
            const float v = (k - 0.5f) / 255.0f;
            t[k - 1] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return table;
}

uint8_t Srgb8(float linear) {
    const std::array<float, 255> &steps = SrgbSteps();
    return (uint8_t)(std::upper_bound(steps.begin(), steps.end(), linear) - steps.begin());
}

const uint8_t *PixelsOf(const uint8_t *file, size_t bytes, int *width, int *height) {
    if (!file || !ReadSize(file, bytes, bytes, width, height)) return nullptr;
    return file + kHeaderBytes;
}

}  // namespace

float PqToNits(float e) {
    constexpr float m1 = 2610.0f / 16384.0f, m2 = 2523.0f / 4096.0f * 128.0f;
    constexpr float c1 = 3424.0f / 4096.0f, c2 = 2413.0f / 4096.0f * 32.0f, c3 = 2392.0f / 4096.0f * 32.0f;
    const float p = std::pow(std::clamp(e, 0.0f, 1.0f), 1.0f / m2);
    return kMaxNits * std::pow(std::max(p - c1, 0.0f) / (c2 - c3 * p), 1.0f / m1);
}

float NitsToPq(float nits) {
    constexpr float m1 = 2610.0f / 16384.0f, m2 = 2523.0f / 4096.0f * 128.0f;
    constexpr float c1 = 3424.0f / 4096.0f, c2 = 2413.0f / 4096.0f * 32.0f, c3 = 2392.0f / 4096.0f * 32.0f;
    const float y = std::pow(std::clamp(nits / kMaxNits, 0.0f, 1.0f), m1);
    return std::pow((c1 + c2 * y) / (1.0f + c3 * y), m2);
}

float ToneMap(float nits, float sourcePeak, float targetPeak) {
    if (!(sourcePeak > targetPeak) || !(targetPeak > 0.0f) || nits <= 0.0f) return std::max(nits, 0.0f);
    const float top = NitsToPq(sourcePeak), most = NitsToPq(targetPeak) / top;
    const float e = std::min(NitsToPq(nits) / top, 1.0f), knee = std::max(1.5f * most - 0.5f, 0.0f);
    // A source whose peak is so little past the target's that PQ, in floats, does not tell the two apart has nothing
    // to bend: the knee is at the peak itself or, by rounding, past it, where the curve would be 0 divided by 0 and
    // light past the source's peak would be let through as it is. Cut off at the target.
    if (!(knee < 1.0f)) return std::min(nits, targetPeak);
    if (e < knee) return nits;
    const float t = (e - knee) / (1.0f - knee), t2 = t * t, t3 = t2 * t;
    const float bent = (2 * t3 - 3 * t2 + 1) * knee + (t3 - 2 * t2 + t) * (1.0f - knee) + (-2 * t3 + 3 * t2) * most;
    return PqToNits(bent * top);
}

float LinearToSrgb(float l) {
    const float a = std::fabs(l);
    const float v = a <= 0.0031308f ? a * 12.92f : 1.055f * std::pow(a, 1.0f / 2.4f) - 0.055f;
    return std::copysign(v, l);
}

bool MakeHeader(int width, int height, uint8_t header[kHeaderBytes]) {
    if (!header || !bitmap::FitsLimits(width, height)) return false;
    std::memset(header, 0, kHeaderBytes);
    std::memcpy(header, "DDS ", 4);
    uint8_t *h = header + 4;
    Put32(h + 0, 124);                    // dwSize
    Put32(h + 4, kFlags);                 // dwFlags
    Put32(h + 8, (uint32_t)height);       // dwHeight
    Put32(h + 12, (uint32_t)width);       // dwWidth
    Put32(h + 16, (uint32_t)width * 4);   // dwPitchOrLinearSize
    Put32(h + 72, 32);                    // ddspf.dwSize
    Put32(h + 76, 0x4);                   // ddspf.dwFlags: DDPF_FOURCC
    Put32(h + 80, kFourCc);               // ddspf.dwFourCC
    Put32(h + 104, kCapsTexture);         // dwCaps
    uint8_t *x = header + 128;
    Put32(x + 0, kR10G10B10A2);           // dxgiFormat
    Put32(x + 4, kTexture2d);             // resourceDimension
    Put32(x + 12, 1);                     // arraySize
    Put32(x + 16, kOpaque);               // miscFlags2
    return true;
}

bool ReadSize(const uint8_t *header, size_t headerBytes, uint64_t fileBytes, int *width, int *height) {
    if (!header || headerBytes < kHeaderBytes || fileBytes <= kHeaderBytes) return false;
    const uint32_t w = U32(header + 16), h = U32(header + 12);
    if (w > 0x7FFFFFFF || h > 0x7FFFFFFF || !bitmap::FitsLimits((int)w, (int)h)) return false;
    // The whole header must be the one MakeHeader writes for this size: nothing else is taken.
    uint8_t expected[kHeaderBytes];
    if (!MakeHeader((int)w, (int)h, expected) || std::memcmp(header, expected, kHeaderBytes) != 0 ||
        fileBytes != kHeaderBytes + PixelBytes((int)w, (int)h))
        return false;
    if (width) *width = (int)w;
    if (height) *height = (int)h;
    return true;
}

uint32_t Encode(const float scrgb[3]) {
    const float nits709[3] = {scrgb[0] * kScRgbNits, scrgb[1] * kScRgbNits, scrgb[2] * kScRgbNits};
    float nits[3];
    Bt709To2020(nits709, nits);
    uint32_t word = kAlphaBits;
    for (int c = 0; c < 3; ++c) {
        // NaN goes to 0 with the rest of what is below it.
        const float n = nits[c] > 0.0f ? std::min(nits[c], kMaxNits) : 0.0f;
        const uint32_t code = (uint32_t)std::lround(NitsToPq(n) * 1023.0f);
        word |= std::min<uint32_t>(code, 1023) << (10 * c);
    }
    return word;
}

void ScRgbOf(uint32_t pixel, float scrgb[3]) {
    float nits[3];
    NitsOf(pixel, nits);
    Bt2020To709(nits, scrgb);
    for (int c = 0; c < 3; ++c) scrgb[c] /= kScRgbNits;
}

std::vector<uint8_t> FromPixels(int width, int height, const uint32_t *pixels, size_t count) {
    uint8_t header[kHeaderBytes];
    if (!pixels || !MakeHeader(width, height, header) || count != (size_t)width * height) return {};
    std::vector<uint8_t> out(kHeaderBytes + PixelBytes(width, height));
    std::memcpy(out.data(), header, kHeaderBytes);
    for (size_t i = 0; i < count; ++i) Put32(out.data() + kHeaderBytes + i * 4, pixels[i] | kAlphaBits);
    return out;
}

std::vector<uint8_t> Build(int width, int height, const float *rgba, size_t floats) {
    if (!rgba || !bitmap::FitsLimits(width, height) || floats != (size_t)width * height * 4) return {};
    std::vector<uint32_t> pixels((size_t)width * height);
    for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = Encode(rgba + i * 4);
    return FromPixels(width, height, pixels.data(), pixels.size());
}

void NitsOf(uint32_t pixel, float nits[3]) {
    const std::array<float, 1024> &table = CodeNits();
    for (int c = 0; c < 3; ++c) nits[c] = table[(pixel >> (10 * c)) & 1023];
}

int Peak(const uint8_t *file, size_t bytes) {
    int width = 0, height = 0;
    const uint8_t *pixels = PixelsOf(file, bytes, &width, &height);
    if (!pixels) return 0;
    float most = 0.0f;
    const size_t count = (size_t)width * height;
    for (size_t i = 0; i < count; ++i) {
        float nits[3], seen[3];
        NitsOf(U32(pixels + i * 4), nits);
        Bt2020To709(nits, seen);
        most = std::max({most, seen[0], seen[1], seen[2]});
    }
    return std::clamp((int)std::ceil(most), 1, (int)kMaxNits);
}

std::vector<uint8_t> ToSdr(const uint8_t *file, size_t bytes, int peak) {
    int width = 0, height = 0;
    const uint8_t *pixels = PixelsOf(file, bytes, &width, &height);
    if (!pixels) return {};
    const float source = (float)std::max(peak, 1), white = kSdrReferenceNits;
    // Below the knee of the curve nothing changes, which most of a picture usually is: worked out once.
    float kneeNits = kMaxNits;
    if (source > white) {
        const float top = NitsToPq(source), most = NitsToPq(white) / top;
        kneeNits = PqToNits(std::max(1.5f * most - 0.5f, 0.0f) * top);
    }
    const size_t count = (size_t)width * height;
    std::vector<uint8_t> out(count * 4);
    for (size_t i = 0; i < count; ++i) {
        float nits[3], seen[3];
        NitsOf(U32(pixels + i * 4), nits);
        Bt2020To709(nits, seen);
        const float most = std::max({seen[0], seen[1], seen[2]});
        const float scale = most > kneeNits ? ToneMap(most, source, white) / most : 1.0f;
        uint8_t *to = &out[i * 4];
        for (int c = 0; c < 3; ++c) to[2 - c] = Srgb8(seen[c] * scale / white);
        to[3] = 255;
    }
    return out;
}

}  // namespace animelogon::hdrstill
