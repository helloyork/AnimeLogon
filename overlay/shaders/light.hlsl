// An HDR display's last pass (overlay/src/displaylight.h): the composition -- what any display's picture
// holds, gamma-encoded sRGB with 1.0 at SDR white, in half floats that may go past 1 -- turned into scRGB
// (linear, BT.709 primaries, 1.0 = 80 nits) at the display's SDR white, for its swap chain of half floats.
// Drawn with video.hlsl's VS over a viewport the size of the composition, placed where it lies in the chain.

cbuffer Light : register(b0) {
    float gain;  // the display's SDR white over 80 nits
    float3 unused;
    float2 at;   // where the composition's first pixel lies in the chain
    float2 unused2;
};

Texture2D<float4> composed : register(t0);

// The sRGB curve, piecewise as Windows applies it to SDR content in HDR; going on past 1, mirrored below 0.
float3 SrgbToLinear(float3 v) {
    float3 a = abs(v);
    return sign(v) * (a <= 0.04045 ? a / 12.92 : pow((a + 0.055) / 1.055, 2.4));
}

float3 LinearToSrgb(float3 l) {
    float3 a = abs(l);
    return sign(l) * (a <= 0.0031308 ? a * 12.92 : 1.055 * pow(a, 1.0 / 2.4) - 0.055);
}

float4 ToScRgb(float4 pos : SV_Position) : SV_Target {
    float3 v = composed.Load(int3(pos.xy - at, 0)).rgb;
    return float4(SrgbToLinear(v) * gain, 1.0);
}

// The entries for HDR sources, for the steps that add them (displaylight.h has the same on the processor): a
// linear scRGB value, and BT.2020 code values encoded with SMPTE ST 2084, as the composition holds them on a
// display whose SDR white is `white` nits; uncompressed here, and below for a display of either kind.
float3 FromScRgb(float3 scrgb, float white) { return LinearToSrgb(scrgb * (80.0 / white)); }

float3 PqToNits(float3 e) {
    const float m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0, c3 = 2392.0 / 4096.0 * 32.0;
    float3 p = pow(saturate(e), 1.0 / m2);
    return 10000.0 * pow(max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1);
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

// An HDR still (animelogon/hdrstill.h) as the composition of one display holds it: its texture of PQ code values,
// pixel for pixel, brought onto the display by FromPqTo. Drawn over a viewport the still's size, once for each
// display's light (overlay/src/presenter.cpp), and then drawn as any picture is.
cbuffer Still : register(b1) {
    float stillPeak;   // the brightest the still holds, nits
    float stillWhite;  // the display's: the nits of the composition's 1.0
    float stillShown;  // and the brightest it shows, nits; 0 when it does not say
    float stillUnused;
};

// The still's codes are in t0, `composed`'s register, which this pass reads in its place.
float4 FromPqStill(float4 pos : SV_Position) : SV_Target {
    return float4(FromPqTo(composed.Load(int3(pos.xy, 0)).rgb, stillPeak, stillWhite, stillShown), 1.0);
}
