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

#include "hdr.hlsli"

float4 ToScRgb(float4 pos : SV_Position) : SV_Target {
    float3 v = composed.Load(int3(pos.xy - at, 0)).rgb;
    return float4(SrgbToLinear(v) * gain, 1.0);
}
