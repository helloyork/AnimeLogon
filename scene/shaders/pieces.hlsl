// The scene handed over in pieces, so that components can lie between its layers: the layers below the
// first of them as an opaque picture, then, for each place components lie at, what is above it up to the
// next: its light and how far it covers (light.hlsli). Laid over one another with light + (1 - cover) * below
// they are the scene again.
Texture2D<float4> light : register(t0);
Texture2D<float4> scene : register(t1);  // the scene up to and with this piece
Texture2D<float4> under : register(t2);  // the scene up to this piece
SamplerState linearClamp : register(s0);
struct V { float2 uv : TEXCOORD0; float4 position : SV_Position; };
float4 Whole(V v) : SV_Target { return scene.Sample(linearClamp, v.uv); }
float4 Plain(V v) : SV_Target { return light.Sample(linearClamp, v.uv); }
// A piece that shines, over the scene up to it (here `scene`): no more light than takes that to white. The
// light past it is cut off in the scene, and has to be before the pieces are dimmed, blurred or stretched.
float4 Limited(V v) : SV_Target {
    float4 l = light.Sample(linearClamp, v.uv);
    return float4(min(l.rgb, 1 - (1 - l.a) * scene.Sample(linearClamp, v.uv).rgb), l.a);
}
// A piece that does not come out as the scene by itself: what `screen` and `multiply` leave of each colour
// is not one number, and where light went past white before something darker came over it, it was cut off
// there. The light is then whatever makes the scene come out. A component under such a piece is tinted less
// than it should be; the scene itself stays as it is.
float4 Solved(V v) : SV_Target {
    float4 l = light.Sample(linearClamp, v.uv);
    float3 now = scene.Sample(linearClamp, v.uv).rgb, was = under.Sample(linearClamp, v.uv).rgb;
    // Light takes nothing away, so the cover is at least what the colours that got darker need. A step of
    // rounding needs none.
    float3 left = (now + 1 / 255.) / max(was, 1 / 255.);
    float cover = max(l.a, 1 - saturate(min(left.r, min(left.g, left.b))));
    cover = floor(cover * 255 + .5) / 255;
    return float4(saturate(now - (1 - cover) * was), cover);
}
