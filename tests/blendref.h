#pragma once
// The blend modes of scenes that need what is below a layer, written from the published formulas and not from the
// shader's or the Photoshop importer's: what both are held against.
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
namespace blendref {
// What each blend mode makes of an opaque colour `b` and a colour `s` that covers `a` of it, 0 to 1.
using Rgb = std::array<double, 3>;
inline Rgb Blended(const std::string &mode, const Rgb &b, const Rgb &s, double a) {
    const auto lum = [](const Rgb &c) { return .3 * c[0] + .59 * c[1] + .11 * c[2]; };
    const auto sat = [](const Rgb &c) { return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]}); };
    const auto withLum = [&](Rgb c, double l) {
        const double d = l - lum(c);
        for (double &v : c) v += d;
        const double n = std::min({c[0], c[1], c[2]}), x = std::max({c[0], c[1], c[2]});
        for (double &v : c) {
            if (n < 0) v = l + (v - l) * l / (l - n);
            if (x > 1) v = l + (v - l) * (1 - l) / (x - l);
        }
        return c;
    };
    const auto withSat = [&](Rgb c, double to) {
        const double n = std::min({c[0], c[1], c[2]}), was = sat(c);
        for (double &v : c) v = was > 0 ? (v - n) / was * to : 0;
        return c;
    };
    if (mode == "hue" || mode == "saturation" || mode == "color" || mode == "luminosity") {
        const Rgb full = mode == "hue" ? withLum(withSat(s, sat(b)), lum(b)) : mode == "saturation" ? withLum(withSat(b, sat(s)), lum(b))
                         : mode == "color" ? withLum(s, lum(b)) : withLum(b, lum(s));
        return {b[0] + a * (full[0] - b[0]), b[1] + a * (full[1] - b[1]), b[2] + a * (full[2] - b[2])};
    }
    const auto dodge = [](double below, double by) { return below <= 0 ? 0 : by >= 1 ? 1 : std::min(1.0, below / (1 - by)); };
    const auto burn = [](double below, double by) { return below >= 1 ? 1 : by >= 1 ? 0 : std::max(0.0, 1 - (1 - below) / (1 - by)); };
    const auto hard = [](double below, double above) { return above <= .5 ? 2 * below * above : 1 - 2 * (1 - below) * (1 - above); };
    Rgb out{};
    for (int i = 0; i < 3; ++i) {
        const double x = b[i], y = s[i];
        // Transparency is in these three's formulas; in the others the outcome shows through as much as the colour covers.
        if (mode == "color-dodge") { out[i] = dodge(x, y * a); continue; }
        if (mode == "color-burn") { out[i] = burn(x, (1 - y) * a); continue; }
        if (mode == "difference") { out[i] = std::abs(x - y * a); continue; }
        double f = y;
        if (mode == "darken") f = std::min(x, y);
        else if (mode == "lighten") f = std::max(x, y);
        else if (mode == "linear-burn") f = std::max(0.0, x + y - 1);
        else if (mode == "overlay") f = hard(y, x);
        else if (mode == "hard-light") f = hard(x, y);
        else if (mode == "soft-light") {
            const double d = x <= .25 ? ((16 * x - 12) * x + 4) * x : std::sqrt(x);
            f = y <= .5 ? x - (1 - 2 * y) * x * (1 - x) : x + (2 * y - 1) * (d - x);
        } else if (mode == "vivid-light") f = y <= 0 ? 0 : y >= 1 ? 1 : y <= .5 ? burn(x, 1 - 2 * y) : dodge(x, 2 * y - 1);
        else if (mode == "linear-light") f = std::clamp(x + 2 * y - 1, 0.0, 1.0);
        else if (mode == "exclusion") f = x + y - 2 * x * y;
        out[i] = x + a * (f - x);
    }
    return out;
}
inline const char *const kMixing[] = {"darken", "color-burn", "linear-burn", "lighten", "color-dodge", "overlay", "soft-light", "hard-light",
                               "vivid-light", "linear-light", "difference", "exclusion", "hue", "saturation", "color", "luminosity"};
}  // namespace blendref
