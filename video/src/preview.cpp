#include "animelogon/videohost.h"

#include <algorithm>
#include <cmath>

namespace animelogon::video {
namespace {

constexpr double kSdrWhite = 203;  // cd/m2 of SDR white in an HDR picture (ITU-R BT.2408)

// SMPTE ST 2084: a PQ signal, 0..1, to cd/m2.
double PqToNits(double e) {
    constexpr double m1 = 2610.0 / 16384, m2 = 2523.0 / 4096 * 128, c1 = 3424.0 / 4096, c2 = 2413.0 / 4096 * 32, c3 = 2392.0 / 4096 * 32;
    const double p = std::pow(std::clamp(e, 0.0, 1.0), 1 / m2);
    return 10000 * std::pow(std::max(p - c1, 0.0) / (c2 - c3 * p), 1 / m1);
}

// ITU-R BT.2100 HLG: a signal, 0..1, to scene light, 0..1.
double HlgToScene(double e) {
    constexpr double a = 0.17883277, b = 1 - 4 * a, c = 0.55991073;
    e = std::clamp(e, 0.0, 1.0);
    return e <= 0.5 ? e * e / 3 : (std::exp((e - c) / a) + b) / 12;
}

double ToSrgb(double l) {
    l = std::clamp(l, 0.0, 1.0);
    return l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1 / 2.4) - 0.055;
}

// Light relative to SDR white, where `white` stands for the brightest the picture has: unchanged up to
// `knee`, then pressed so that `white` comes to 1 (extended Reinhard over what lies above the knee).
double Squeeze(double l, double white) {
    constexpr double knee = 0.6;
    if (l <= knee || white <= 1) return l;
    const double e = (l - knee) / (1 - knee), top = (white - knee) / (1 - knee);
    return knee + (1 - knee) * e * (1 + e / (top * top)) / (1 + e);
}

}  // namespace

std::vector<uint8_t> PreviewBgra(const uint8_t *p010, size_t pitch, int width, int height, const ipc::Stream &s) {
    std::vector<uint8_t> out;
    if (!p010 || width < 2 || height < 2 || pitch < (size_t)width * 2) return out;
    out.resize((size_t)width * height * 4);
    const bool pq = s.transfer == ipc::kTransferPq, hlg = s.transfer == ipc::kTransferHlg;
    // Without a word on it, a picture that is PQ or HLG is taken to be BT.2020 throughout, any other BT.709.
    const bool wide = s.primaries == ipc::kPrimariesBt2020 || (s.primaries == ipc::kUnspecified && (pq || hlg));
    const bool wideMatrix = s.matrix == ipc::kMatrixBt2020 || (s.matrix == ipc::kUnspecified && wide);
    const double kr = wideMatrix ? 0.2627 : 0.2126, kb = wideMatrix ? 0.0593 : 0.0722, kg = 1 - kr - kb;
    const bool full = s.range == ipc::kRangeFull;
    const double peak = s.mastering && s.maxLuminance > 0 ? s.maxLuminance : 1000;
    const double white = (pq || hlg) ? peak / kSdrWhite : 1;
    const uint8_t *chroma = p010 + pitch * height;
    auto sample = [](const uint8_t *row, int i) { return (row[i * 2] | row[i * 2 + 1] << 8) >> 6; };
    for (int y = 0; y < height; ++y) {
        const uint8_t *luma = p010 + pitch * y, *uv = chroma + pitch * (y / 2);
        for (int x = 0; x < width; ++x) {
            const int Y = sample(luma, x), U = sample(uv, x / 2 * 2), V = sample(uv, x / 2 * 2 + 1);
            const double yy = full ? Y / 1023.0 : (Y - 64) / 876.0;
            const double cb = full ? (U - 512) / 1023.0 : (U - 512) / 896.0, cr = full ? (V - 512) / 1023.0 : (V - 512) / 896.0;
            double rgb[3]{yy + 2 * (1 - kr) * cr, 0, yy + 2 * (1 - kb) * cb};
            rgb[1] = (yy - kr * rgb[0] - kb * rgb[2]) / kg;
            // Light, relative to SDR white.
            if (pq) {
                for (double &c : rgb) c = PqToNits(c) / kSdrWhite;
            } else if (hlg) {
                for (double &c : rgb) c = HlgToScene(c);
                // The OOTF for a 1000 cd/m2 display (system gamma 1.2).
                const double ys = 0.2627 * rgb[0] + 0.6780 * rgb[1] + 0.0593 * rgb[2];
                for (double &c : rgb) c = 1000 * std::pow(std::max(ys, 1e-9), 0.2) * c / kSdrWhite;
            } else {
                for (double &c : rgb) c = std::pow(std::clamp(c, 0.0, 1.0), 2.4);  // BT.1886
            }
            if (pq || hlg) {
                const double lum = wide ? 0.2627 * rgb[0] + 0.6780 * rgb[1] + 0.0593 * rgb[2] : 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
                if (lum > 0) {
                    const double scale = Squeeze(lum, white) / lum;
                    for (double &c : rgb) c *= scale;
                }
            }
            if (wide) {
                const double r = rgb[0], g = rgb[1], b = rgb[2];
                rgb[0] = 1.6605 * r - 0.5876 * g - 0.0728 * b;
                rgb[1] = -0.1246 * r + 1.1329 * g - 0.0083 * b;
                rgb[2] = -0.0182 * r - 0.1006 * g + 1.1187 * b;
            }
            uint8_t *px = &out[((size_t)y * width + x) * 4];
            px[0] = (uint8_t)std::lround(ToSrgb(rgb[2]) * 255);
            px[1] = (uint8_t)std::lround(ToSrgb(rgb[1]) * 255);
            px[2] = (uint8_t)std::lround(ToSrgb(rgb[0]) * 255);
            px[3] = 255;
        }
    }
    return out;
}

}  // namespace animelogon::video
