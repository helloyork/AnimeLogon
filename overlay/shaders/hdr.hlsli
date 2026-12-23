// What light.hlsl and video.hlsl share of HDR (overlay/src/displaylight.h has the same on the processor): the
// sRGB curve the composition is encoded with, SMPTE ST 2084 (PQ) and BT.2100 HLG, BT.2020 to BT.709, and BT.2390's
// tone mapping, so that a brighter source is drawn within what a display shows.

// The sRGB curve, piecewise as Windows applies it to SDR content in HDR; going on past 1, mirrored below 0.
float3 SrgbToLinear(float3 v) {
    float3 a = abs(v);
    return sign(v) * (a <= 0.04045 ? a / 12.92 : pow((a + 0.055) / 1.055, 2.4));
}

float3 LinearToSrgb(float3 l) {
    float3 a = abs(l);
    return sign(l) * (a <= 0.0031308 ? a * 12.92 : 1.055 * pow(a, 1.0 / 2.4) - 0.055);
}

// The entries for HDR sources: a linear scRGB value, and BT.2020 code values encoded with SMPTE ST 2084, as the
// composition holds them on a display whose SDR white is `white` nits; uncompressed here, and below for a
// display of either kind.
float3 FromScRgb(float3 scrgb, float white) { return LinearToSrgb(scrgb * (80.0 / white)); }

float3 PqToNits(float3 e) {
    const float m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0, c3 = 2392.0 / 4096.0 * 32.0;
    float3 p = pow(saturate(e), 1.0 / m2);
    return 10000.0 * pow(max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1);
}

// BT.2100 HLG: the signal back to scene light, then the system gamma of a display of 1000 nits (1.2), applied
// on the scene's luminance so that colours keep their hue.
float3 HlgToNits(float3 e) {
    const float a = 0.17883277, b = 0.28466892, c = 0.55991073;
    e = saturate(e);
    float3 scene = e <= 0.5 ? e * e / 3.0 : (exp((e - c) / a) + b) / 12.0;
    float y = dot(scene, float3(0.2627, 0.6780, 0.0593));
    return 1000.0 * pow(max(y, 1e-6), 0.2) * scene;
}

static const float3x3 kBt2020To709 = {1.6605, -0.5876, -0.0728,
                                      -0.1246, 1.1329, -0.0083,
                                      -0.0182, -0.1006, 1.1187};

float3 FromPq(float3 pq, float white) { return LinearToSrgb(mul(kBt2020To709, PqToNits(pq)) / white); }

float NitsToPq(float nits) {
    const float m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0, c3 = 2392.0 / 4096.0 * 32.0;
    float y = pow(saturate(nits / 10000.0), m1);
    return pow((c1 + c2 * y) / (1.0 + c3 * y), m2);
}

// BT.2390's EETF (displaylight.h ToneMap): `nits` of a source whose brightest is `sourcePeak` within `targetPeak`.
float ToneMap(float nits, float sourcePeak, float targetPeak) {
    if (!(sourcePeak > targetPeak) || !(targetPeak > 0.0) || nits <= 0.0) return max(nits, 0.0);
    float top = NitsToPq(sourcePeak), most = NitsToPq(targetPeak) / top;
    float e = min(NitsToPq(nits) / top, 1.0), knee = max(1.5 * most - 0.5, 0.0);
    // A source whose peak is so little past the target's that PQ, in floats, does not tell the two apart has nothing
    // to bend: the knee is at the peak itself or, by rounding, past it, where the curve would be 0 divided by 0 and
    // light past the source's peak would be let through as it is. Cut off at the target.
    if (knee >= 1.0) return min(nits, targetPeak);
    if (e < knee) return nits;
    float t = (e - knee) / (1.0 - knee), t2 = t * t, t3 = t2 * t;
    float bent = (2 * t3 - 3 * t2 + 1) * knee + (t3 - 2 * t2 + t) * (1.0 - knee) + (-2 * t3 + 3 * t2) * most;
    return PqToNits(bent * top).x;
}

// Onto either kind of display (displaylight.h Target): `white` the nits of the composition's 1.0, `peak` the
// brightest the display shows (an SDR display: both its reference white, 203 nits). Compressed by the brightest
// channel, so that colours keep their hue.
float3 FromNitsTo(float3 nits, float sourcePeak, float white, float peak) {
    float most = max(nits.r, max(nits.g, nits.b));
    float scale = most > 0.0 && peak > 0.0 ? ToneMap(most, sourcePeak, peak) / most : 1.0;
    return LinearToSrgb(nits * scale / white);
}

float3 FromPqTo(float3 pq, float sourcePeak, float white, float peak) {
    return FromNitsTo(mul(kBt2020To709, PqToNits(pq)), sourcePeak, white, peak);
}

float3 FromScRgbTo(float3 scrgb, float sourcePeak, float white, float peak) { return FromNitsTo(scrgb * 80.0, sourcePeak, white, peak); }

// A BT.709 colour of light with a channel below 0 (a BT.2020 colour BT.709 cannot show), desaturated towards its
// own luminance just as far as it takes to bring that channel to 0: for an SDR display, which would otherwise clip
// the channel and shift the hue.
float3 IntoBt709(float3 nits) {
    float y = dot(nits, float3(0.2126, 0.7152, 0.0722));
    float least = min(nits.r, min(nits.g, nits.b));
    if (least >= 0.0 || y <= 0.0) return max(nits, 0.0);
    return y + (nits - y) * (y / (y - least));
}
