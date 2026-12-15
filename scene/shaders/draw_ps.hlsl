#include "draw_color.hlsli"
#include "light.hlsli"
struct Out { float4 color : SV_Target0; float4 light : SV_Target1; };
Out main(float2 box : TEXCOORD0, float4 position : SV_Position) {
    Out o;
    o.color = Color(box, position);
    o.light = Light(o.color, blend);
    return o;
}
