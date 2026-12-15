// A layer bent by its bones: each point is somewhere in the layer's box, or outside it, and shows the place
// it has at rest. The pixel shader is the one of every other node.
#include "draw.hlsli"
Texture2D<float> sides : register(t0);  // what of the picture reaches the box's sides
SamplerState linearClamp : register(s0);
struct V { float2 box : TEXCOORD0; float4 position : SV_Position; };
// What Free in effects.hlsl does: the picture does not come away from a side that is the end of what there is to
// see. How far a bone will ever take a point is not known here, so near such a side it goes a third of the way
// to it at the most, and the farther off the side is the more freely.
float2 Held(float2 place, float2 rest) {
    float2 by = place - rest, at = saturate(rest);
    float4 from = float4(at, 1 - at), away = from + 3 * room;
    float4 hold = 1 - away / sqrt(away * away + 9 * by.xyxy * by.xyxy + 1e-12);
    hold *= float4(sides.SampleLevel(linearClamp, float2(at.y, .125), 0), sides.SampleLevel(linearClamp, float2(at.x, .375), 0),
                   sides.SampleLevel(linearClamp, float2(at.y, .625), 0), sides.SampleLevel(linearClamp, float2(at.x, .875), 0));
    return rest + by * (1 - hold.xy) * (1 - hold.zw);
}
V main(float2 place : POSITION, float2 rest : TEXCOORD) {
    V v;
    if (any(room < 1)) place = Held(place, rest);
    // The quad's unit square, whose picture may be only a part of the box, or more than it.
    v.box = (rest - maskMap.zw) / maskMap.xy;
    float2 p = float2(dot(toCanvas0.xyz, float3(place, 1)), dot(toCanvas1.xyz, float3(place, 1)));
    v.position = float4(p / canvas.xy * float2(2, -2) + float2(-1, 1), 0, 1);
    return v;
}
