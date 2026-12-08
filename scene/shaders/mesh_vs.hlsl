// A layer bent by its bones: each point is somewhere in the layer's box, or outside it, and shows the place
// it has at rest. The pixel shader is the one of every other node.
#include "draw.hlsli"
struct V { float2 box : TEXCOORD0; float4 position : SV_Position; };
V main(float2 place : POSITION, float2 rest : TEXCOORD) {
    V v;
    // The quad's unit square, whose picture may be only a part of the box, or more than it.
    v.box = (rest - maskMap.zw) / maskMap.xy;
    float2 p = float2(dot(toCanvas0.xyz, float3(place, 1)), dot(toCanvas1.xyz, float3(place, 1)));
    v.position = float4(p / canvas.xy * float2(2, -2) + float2(-1, 1), 0, 1);
    return v;
}
