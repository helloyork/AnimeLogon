// What is seen through a thick piece of glass with round corners and a bevel all round: straight through in
// its middle, and towards its edge from further and further in, the colours a little apart (render/src/lens.h).
//
// How the bend grows towards the edge, and its colours sampled apart, are after liquid-glass
// (https://github.com/bilalgursen/liquid-glass, MIT License, Copyright (c) 2026 Bilal Abdullah Gürşen).
Texture2D Under : register(t0);
SamplerState Smooth : register(s0);

cbuffer Shape : register(b0) {
    // A point of the glass, in its own pixels from its middle, to where it is seen in the picture's, and back:
    // the rows of a projection each.
    float4 there[3];
    float4 back[3];
    float4 inside;    // the part of the picture there is to sample: left, top, right, bottom
    float2 halfSize;  // of the glass
    float radius;     // of the curves the bevel follows round its corners
    float width;      // of the bevel
    float bend;       // how far in lies what its very edge shows
    float split;      // how much further in for red and less far for blue, as a share of that
    float2 unused;
};

float2 Through(float4 m[3], float2 p) {
    const float3 at = float3(p, 1.0);
    return float2(dot(m[0].xyz, at), dot(m[1].xyz, at)) / dot(m[2].xyz, at);
}

// How far in what is `depth` pixels in from the edge is seen from.
float Bend(float depth) {
    return bend * pow(saturate(1.0 - smoothstep(0.0, width, depth)), 1.6);
}

float4 main(float4 clip : SV_POSITION, float4 scene : SCENE_POSITION, float4 uv : TEXCOORD0) : SV_Target {
    const float2 p = Through(back, scene.xy);
    // Out of the glass, as the nearest curve's normal points, and how deep in this is.
    const float2 q = abs(p) - halfSize + radius;
    const float2 corner = max(q, 0.0);
    const float far = length(corner);
    const float depth = radius - far - min(max(q.x, q.y), 0.0);
    const float2 outward = (far > 0.0 ? corner / far : q.x > q.y ? float2(1.0, 0.0) : float2(0.0, 1.0)) * (p < 0.0 ? -1.0 : 1.0);

    // What one pixel shows is as long as the bend changes over it: gathered along that, so that a sharp
    // picture squeezed into the bevel does not flicker as it moves.
    const float from = Bend(depth);
    const float stretch = abs(1.0 - (Bend(depth - 0.5) - Bend(depth + 0.5)));
    float4 sum = 0.0;
    [unroll] for (int i = 0; i < 4; ++i) {
        const float along = (i - 1.5) * 0.25 * min(stretch, 8.0);
        [unroll] for (int c = 0; c < 3; ++c) {
            const float2 at = p - outward * (from * (1.0 + split * (1 - c)) + along);
            const float2 pixel = clamp(Through(there, at), inside.xy, inside.zw);
            const float4 one = Under.SampleLevel(Smooth, uv.xy + (pixel - scene.xy) * uv.zw, 0.0);
            sum[c] += one[c];
            if (c == 1) sum.a += one.a;
        }
    }
    return sum * 0.25;
}
