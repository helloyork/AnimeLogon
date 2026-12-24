// A frame of a scene with highlights (scenegraph.h Brightest) comes in half floats when its parent shows them
// (scenehost.h Options::light): gamma-encoded sRGB values, 1 at SDR white, its light above that. Whoever keeps a
// picture of such a frame in eight bits -- a still of the moment -- has it brought within SDR white here, as the
// overlay brings it onto an SDR display (overlay/src/displaylight.h: BT.2390 at BT.2408's reference white) and as
// scene.exe brings the frames it hands over in eight bits (scene/shaders/pieces.hlsl). Tables make it quick enough
// to do a few rows at a time on the overlay's own thread.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include "../../overlay/src/displaylight.h"

namespace animelogon::scene {

class SdrLight {
public:
    // For a scene whose light goes `brightest` times as far as SDR white.
    explicit SdrLight(double brightest) : brightest_((float)std::max(1.0, brightest)) {
        // Every half float's light, relative to SDR white: what is below 0, and what is no number, is none.
        light_.resize(65536);
        for (uint32_t h = 0; h < 65536; ++h) {
            const float v = Half((uint16_t)h);
            light_[h] = std::isfinite(v) && v > 0 ? displaylight::SrgbToLinear(v) : 0.0f;
        }
        // How much the light of a pixel whose brightest channel has `l` is scaled by, from 0 to the scene's brightest.
        scale_.resize(kSteps + 1);
        const float white = displaylight::kSdrReferenceNits;
        for (int i = 0; i <= kSteps; ++i) {
            const float l = brightest_ * i / kSteps;
            scale_[i] = l > 0 ? displaylight::ToneMap(l * white, brightest_ * white, white) / (l * white) : 1.0f;
        }
        // Light within SDR white back to a byte, gamma-encoded.
        bytes_.resize(kSteps + 1);
        for (int i = 0; i <= kSteps; ++i)
            bytes_[i] = (uint8_t)std::lround(std::clamp(displaylight::LinearToSrgb((float)i / kSteps), 0.0f, 1.0f) * 255.0f);
    }
    // `n` pixels of R G B A half floats, premultiplied, into B G R A bytes, premultiplied as they were.
    void Row(const uint16_t *rgba, uint8_t *bgra, size_t n) const {
        for (size_t i = 0; i < n; ++i, rgba += 4, bgra += 4) {
            // Whoever drew the frame may have left anything in it: cover that is no number is none.
            const float said = Half(rgba[3]);
            const float a = said > 0.0f ? std::min(said, 1.0f) : 0.0f;
            const bool covers = a > 1.0f / 512;
            float l[3];
            for (int c = 0; c < 3; ++c) {
                // Its own colour, not its share of it, is what is bright: as it is where it covers all or nothing.
                if (!covers || a >= 1.0f) { l[c] = light_[rgba[c]]; continue; }
                const float own = Half(rgba[c]) / a;
                l[c] = std::isfinite(own) && own > 0 ? displaylight::SrgbToLinear(own) : 0.0f;
            }
            const float most = std::max({l[0], l[1], l[2]});
            const float scale = most > 0 ? Scale(most) : 1.0f;
            for (int c = 0; c < 3; ++c) {
                const float shown = Byte(l[c] * scale) / 255.0f;
                bgra[2 - c] = (uint8_t)std::lround(std::clamp(covers ? shown * a : shown, 0.0f, 1.0f) * 255.0f);
            }
            bgra[3] = (uint8_t)std::lround(a * 255.0f);
        }
    }
    // A half float's value.
    static float Half(uint16_t h) {
        const uint32_t sign = (uint32_t)(h & 0x8000) << 16, exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
        uint32_t bits;
        if (exponent == 0x1F) bits = sign | 0x7F800000 | (mantissa << 13);
        else if (exponent) bits = sign | ((exponent + 112) << 23) | (mantissa << 13);
        else if (!mantissa) bits = sign;
        else {
            // A subnormal: made normal.
            int e = -1;
            uint32_t m = mantissa;
            do { ++e; m <<= 1; } while (!(m & 0x400));
            bits = sign | ((uint32_t)(112 - e) << 23) | ((m & 0x3FF) << 13);
        }
        float f;
        std::memcpy(&f, &bits, sizeof(f));
        return f;
    }
private:
    static constexpr int kSteps = 16384;
    float Scale(float l) const {
        const float at = std::min(l / brightest_, 1.0f) * kSteps;
        const int i = std::min((int)at, kSteps - 1);
        const float s = scale_[i] + (scale_[i + 1] - scale_[i]) * (at - i);
        // Brighter than the scene says it goes: no brighter than SDR white.
        return l > brightest_ ? s * brightest_ / l : s;
    }
    // Light that is no number is none: the table is never read at a place worked out from one.
    uint8_t Byte(float l) const { return bytes_[l > 0.0f ? (int)std::lround(std::min(l, 1.0f) * kSteps) : 0]; }
    float brightest_;
    std::vector<float> light_, scale_;
    std::vector<uint8_t> bytes_;
};

}  // namespace animelogon::scene
