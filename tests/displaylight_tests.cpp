// How an HDR display's picture is made (overlay/src/displaylight.h): the composition's values turned into scRGB
// at the display's SDR white and back, at the ends of Windows' slider and between them, for SDR content and past
// SDR white; and the entries for brighter sources, linear scRGB and PQ.
#include "check.h"

#include <cmath>
#include <cstdio>

#include "displaylight.h"

using namespace displaylight;

namespace {

bool Near(double a, double b, double within) { return std::fabs(a - b) <= within; }

}  // namespace

TEST(SdrWhiteIsScRgbAtTheDisplaysSdrWhite) {
    // 1.0 of the composition is SDR white: scRGB's 1.0 at 80 nits, 2.5 at 200, 6 at 480.
    CHECK(Near(ToScRgb(1.0f, 80.0f), 1.0, 1e-6));
    CHECK(Near(ToScRgb(1.0f, 200.0f), 2.5, 1e-6));
    CHECK(Near(ToScRgb(1.0f, 480.0f), 6.0, 1e-6));
    CHECK(ToScRgb(0.0f, 480.0f) == 0.0f);
    // The sRGB curve as Windows applies it to SDR content: half grey is 21.4 % of white's light.
    CHECK(Near(SrgbToLinear(0.5f), 0.214041, 1e-5));
    CHECK(Near(ToScRgb(0.5f, 200.0f), 0.214041 * 2.5, 1e-5));
    // Its two pieces meet.
    CHECK(Near(SrgbToLinear(0.04045f), 0.0031308, 1e-6));
    CHECK(Near(LinearToSrgb(0.0031308f), 0.04045, 1e-5));
    Light l;
    l.sdrWhite = 200.0f;
    CHECK(Near(l.Gain(), 2.5, 1e-6));
}

TEST(EveryLevelComesBackFromScRgbAsItWent) {
    for (const float white : {80.0f, 200.0f, 480.0f}) {
        double worst = 0.0;
        for (int level = 0; level <= 255; ++level) {
            const float v = level / 255.0f;
            const float back = FromScRgb(ToScRgb(v, white), white);
            worst = std::max(worst, std::fabs((double)back - v));
            // Brighter levels are brighter in scRGB too.
            if (level > 0) CHECK(ToScRgb(v, white) > ToScRgb((level - 1) / 255.0f, white));
        }
        // Far less than a level of eight bits.
        if (worst > 1e-4) std::printf("  white %.0f: a level came back %g off\n", white, worst);
        CHECK(worst <= 1e-4);
    }
}

TEST(ValuesPastSdrWhiteGoOnAlongTheCurve) {
    for (const float white : {80.0f, 200.0f, 480.0f}) {
        float before = ToScRgb(1.0f, white);
        for (const float v : {1.001f, 1.25f, 1.5f, 2.0f, 4.0f}) {
            const float x = ToScRgb(v, white);
            CHECK(x > before);  // brighter than SDR white, and more so the higher
            before = x;
            CHECK(Near(FromScRgb(x, white), v, 1e-4 * v));
        }
        // On the same curve as below 1: continuous where it passes white.
        CHECK(Near(ToScRgb(1.0001f, white), ToScRgb(0.9999f, white), 1e-3 * white / 80.0f));
    }
    // 2.0 of the composition is about 4.95 times SDR white's light.
    CHECK(Near(SrgbToLinear(2.0f), 4.95363, 1e-3));
    // And mirrored below 0, for colours outside BT.709.
    CHECK(Near(SrgbToLinear(-0.5f), -SrgbToLinear(0.5f), 1e-7));
    CHECK(Near(FromScRgb(ToScRgb(-0.25f, 200.0f), 200.0f), -0.25, 1e-5));
}

TEST(PqAndLinearSourcesEnterAtTheirOwnBrightness) {
    // SMPTE ST 2084's ends and a known value.
    CHECK(Near(PqToNits(0.0f), 0.0, 1e-3));
    CHECK(Near(PqToNits(1.0f), 10000.0, 1.0));
    CHECK(Near(PqToNits(0.5f), 92.2457, 0.05));
    CHECK(Near(PqToNits(0.580690f), 203.0, 0.2));
    for (const float white : {80.0f, 200.0f, 480.0f}) {
        // Grey at the display's SDR white, in PQ: SDR white in the composition, as grey in BT.2020 is grey in BT.709.
        float e = 0.0f;
        for (float lo = 0.0f, hi = 1.0f, k = 0; k < 40; ++k) {
            e = (lo + hi) / 2;
            (PqToNits(e) < white ? lo : hi) = e;
        }
        const float grey[3] = {e, e, e};
        float out[3];
        FromPq(grey, white, out);
        for (const float c : out) CHECK(Near(c, 1.0, 2e-3));
        // 1000 nits comes out past white, and in scRGB at 1000 nits.
        float bright = 0.0f;
        for (float lo = 0.0f, hi = 1.0f, k = 0; k < 40; ++k) {
            bright = (lo + hi) / 2;
            (PqToNits(bright) < 1000.0f ? lo : hi) = bright;
        }
        const float thousand[3] = {bright, bright, bright};
        FromPq(thousand, white, out);
        CHECK(out[0] > 1.0f);
        CHECK(Near(ToScRgb(out[1], white) * kScRgbNits, 1000.0, 1.0));
        // A linear scRGB source: 2.5 is 200 nits, whatever SDR white is.
        CHECK(Near(ToScRgb(FromScRgb(2.5f, white), white) * kScRgbNits, 200.0, 1e-2));
    }
    // A saturated BT.2020 red is outside BT.709: its green and blue go below 0 there.
    const float red[3] = {1.0f, 0.0f, 0.0f};
    float out[3];
    Bt2020To709(red, out);
    CHECK(out[0] > 1.0f && out[1] < 0.0f && out[2] < 0.0f);
}

TEST(ASourceBarelyBrighterThanItsTargetIsCutOffAtItAndStaysANumber) {
    // In floats PQ does not tell a peak from one some 0.004 % above it: the curve's knee is then at the peak itself,
    // and the bend from there on was 0 divided by 0. Every brightness of such a source comes out a number: as it was
    // well below the target, and the target at the source's peak and past it.
    for (const float target : {80.0f, 203.0f, 600.0f, 1000.0f, 1499.98f})
        for (const double above : {1.0000001, 1.000001, 1.00001, 1.00004, 1.0001, 1.001, 1.01}) {
            const float source = (float)(target * above);
            if (!(source > target)) continue;
            for (const float nits : {target * 0.25f, target * 0.999f, target, std::nextafter(target, source), source, source * 2.0f}) {
                const float mapped = ToneMap(nits, source, target);
                if (!std::isfinite(mapped)) std::printf("  ToneMap(%.9g, %.9g, %.9g) is no number\n", nits, source, target);
                CHECK(std::isfinite(mapped));
                CHECK(mapped >= 0.0f && mapped <= std::max(target, nits) * 1.001f);
            }
            CHECK(Near(ToneMap(target * 0.25f, source, target), target * 0.25f, target * 1e-4));
            CHECK(Near(ToneMap(source, source, target), target, target * 1e-3));
            CHECK(Near(ToneMap(source * 2.0f, source, target), target, target * 1e-3));
            // And onto an SDR display, as a scene whose `hdr` is that little above 1 comes: white is white.
            const Target sdr = SdrTarget();
            const float white[3] = {sdr.white, sdr.white, sdr.white};
            float out[3];
            FromNitsTo(white, (float)(sdr.white * above), sdr, out);
            for (const float c : out) CHECK(Near(c, 1.0, 2e-3));
        }
    // Every source peak among the floats next above a target: by rounding the knee comes out at 1 for some of them
    // and past 1 for a few, and for none of them is light past the source's peak let through, or light well below
    // the target changed.
    for (const float target : {80.0f, 100.0f, 203.0f, 1000.0f, 4000.0f}) {
        int none = 0, through = 0, changed = 0;
        float source = target;
        for (int i = 0; i < 20000; ++i) {
            source = std::nextafter(source, 1e9f);
            const float past = ToneMap(source * 2.0f, source, target), low = ToneMap(target * 0.5f, source, target);
            none += !std::isfinite(past) || !std::isfinite(low);
            through += past > target * 1.001f;
            changed += low != target * 0.5f;
        }
        if (none || through || changed)
            std::printf("  target %.2f: of 20000 source peaks next above it, %d gave no number, %d let light past it through, %d changed low light\n",
                        target, none, through, changed);
        CHECK(none == 0 && through == 0 && changed == 0);
    }
}

TEST(HdrSourcesAreBroughtWithinWhatEitherKindOfDisplayShows) {
    // The curve: the ends where they belong, nothing changed below the knee or when the source fits.
    CHECK(Near(ToneMap(1000.0f, 1000.0f, 600.0f), 600.0, 1.0));
    CHECK(Near(ToneMap(50.0f, 1000.0f, 600.0f), 50.0, 1e-3));
    CHECK(ToneMap(800.0f, 1000.0f, 1000.0f) == 800.0f);
    CHECK(ToneMap(400.0f, 600.0f, 1000.0f) == 400.0f);
    CHECK(Near(NitsToPq(PqToNits(0.37f)), 0.37, 1e-5));
    for (const float source : {400.0f, 1000.0f, 4000.0f, 10000.0f})
        for (const float target : {203.0f, 600.0f, 1000.0f}) {
            float before = 0.0f;
            for (float nits = 1.0f; nits <= source; nits *= 1.05f) {
                const float mapped = ToneMap(nits, source, target);
                CHECK(mapped >= before - 1e-3f);           // never darker for a brighter source
                CHECK(mapped <= std::max(target, nits) + 0.5f);  // never past the target (nor brighter than it was)
                before = mapped;
            }
        }

    // An SDR display: everything within its white, the source's peak at it, its shadows as they were.
    const Target sdr = TargetOf(Light{});
    CHECK(sdr.white == kSdrReferenceNits && sdr.peak == kSdrReferenceNits);
    float out[3];
    const float peak[3] = {1000.0f, 1000.0f, 1000.0f}, dim[3] = {20.0f, 20.0f, 20.0f}, hot[3] = {900.0f, 100.0f, 50.0f};
    FromNitsTo(peak, 1000.0f, sdr, out);
    for (const float c : out) CHECK(Near(c, 1.0, 2e-3));
    FromNitsTo(dim, 1000.0f, sdr, out);
    for (const float c : out) CHECK(Near(c, LinearToSrgb(20.0f / kSdrReferenceNits), 1e-4));
    // A bright colour keeps its hue: compressed by its brightest channel, the others in proportion.
    FromNitsTo(hot, 1000.0f, sdr, out);
    CHECK(out[0] <= 1.0f + 1e-4f && out[0] > out[1] && out[1] > out[2]);
    CHECK(Near(SrgbToLinear(out[1]) / SrgbToLinear(out[0]), 100.0 / 900.0, 1e-3));
    for (int e = 0; e <= 100; ++e) {
        const float pq[3] = {e / 100.0f, e / 100.0f * 0.5f, e / 100.0f * 0.25f};
        FromPqTo(pq, 4000.0f, sdr, out);
        for (const float c : out) CHECK(c <= 1.0f + 1e-3f);
    }

    // An HDR display at 200 nits SDR white and 600 nits peak: past SDR white up to its peak, no further.
    Light hdr;
    hdr.hdr = true;
    hdr.sdrWhite = 200.0f;
    hdr.peak = 600.0f;
    const Target lit = TargetOf(hdr);
    FromNitsTo(peak, 1000.0f, lit, out);
    CHECK(Near(ToScRgb(out[0], 200.0f) * kScRgbNits, 600.0, 1.5));
    const float mid[3] = {300.0f, 300.0f, 300.0f};
    FromNitsTo(mid, 1000.0f, lit, out);
    CHECK(out[0] > 1.0f && Near(ToScRgb(out[0], 200.0f) * kScRgbNits, 300.0, 0.5));  // below the knee: as it is
    // A display that does not say its peak leaves the source as it is.
    hdr.peak = 0.0f;
    FromNitsTo(peak, 1000.0f, TargetOf(hdr), out);
    CHECK(Near(ToScRgb(out[0], 200.0f) * kScRgbNits, 1000.0, 1.0));
    // Linear scRGB in: 12.5 is 1000 nits.
    const float scrgb[3] = {12.5f, 12.5f, 12.5f};
    FromScRgbTo(scrgb, 1000.0f, sdr, out);
    CHECK(Near(out[0], 1.0, 2e-3));
}
