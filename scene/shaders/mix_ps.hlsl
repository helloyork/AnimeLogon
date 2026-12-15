// A node whose blend mode needs what is below it: it reads that, a copy of the target made just before, pixel for pixel,
// and writes the outcome in its place.
#include "draw_color.hlsli"
#include "mix.hlsli"
Texture2D<float4> below : register(t2);
struct Out { float4 color : SV_Target0; float4 light : SV_Target1; };
Out main(float2 box : TEXCOORD0, float4 position : SV_Position) {
    float4 c = Color(box, position);
    if (!any(c)) discard;
    int mode = (int)blend;
    float4 under = below.Load(int3(position.xy, 0));
    float3 b = under.a > 0 ? saturate(under.rgb / under.a) : 0;
    Out o;
    // In a picture of its own a group may have nothing there yet, or little: as much as there is, is mixed with.
    o.color = float4(c.rgb * (1 - under.a) + under.a * Over(mode, b, c), c.a + under.a * (1 - c.a));
    // For a piece of the scene (light.hlsli), over which of what is below it the mode would work differently: a component,
    // which is not there to be read. A share of it is left, the one that makes a white component come out as the mode
    // has it, since most are white or nearly; the piece's light then makes the scene itself right (pieces.hlsl Solved).
    float left = 1;
    [branch] if (pieced > .5) {
        float3 near = min(b, 254 / 255.);
        left = dot(saturate((Over(mode, 1, c) - Over(mode, near, c)) / (1 - near)), kLight);
    }
    o.light = float4(c.rgb, 1 - left);
    return o;
}
