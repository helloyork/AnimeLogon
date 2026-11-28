// The wallpaper, with the window's placement on it: a video frame, NV12 (BT.709, limited or full
// range) converted to RGB, or a picture -- an image wallpaper, the built-in gradient, or before
// the wallpaper is ready the baked still, the picture Windows already shows.

cbuffer Params : register(b0) {
    float2 scale;     // window pixel to picture UV
    float2 offset;
    float2 uvMax;     // the visible part of the video texture
    float dim;        // 0 shows the picture, 1 is black
    float source;     // 0 black, 1 the video, 2 a picture, 3 a plugin's front layer
    // A picture: how much of the scene shows over it. The video: how much of the outgoing frame
    // shows under it, where a loop crossfades back to its start (overlay/src/looping.h).
    float liveMix;
    float2 fromUvMax;  // the visible part of the outgoing frame's texture
    float fullRange;   // 1 when the video's samples span 0-255 rather than 16-235
    float2 liveScale;
    float2 liveOffset;
};

Texture2D<float> luma : register(t0);
Texture2D<float2> chroma : register(t1);
Texture2D<float4> picture : register(t2);
Texture2D<float4> scene : register(t3);
Texture2D<float> fromLuma : register(t4);
Texture2D<float2> fromChroma : register(t5);
SamplerState linearClamp : register(s0);

float4 VS(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

float3 Rgb(float y, float2 c) {
    if (fullRange > 0.5) {
        c = c - 128.0 / 255.0;
    } else {
        y = (y - 16.0 / 255.0) * (255.0 / 219.0);
        c = (c - 128.0 / 255.0) * (255.0 / 224.0);
    }
    return saturate(float3(y + 1.5748 * c.y, y - 0.1873 * c.x - 0.4681 * c.y, y + 1.8556 * c.x));
}

float4 PS(float4 pos : SV_Position) : SV_Target {
    float2 uv = pos.xy * scale + offset;
    if (source < 0.5) return float4(0, 0, 0, 1);
    // A plugin's front layer: premultiplied, blended over what is drawn already, faded in as the
    // frame under it is (liveMix) and darkened by the same brightness.
    if (source > 2.5) {
        if (any(uv < 0) || any(uv > 1)) return float4(0, 0, 0, 0);
        float4 c = picture.Sample(linearClamp, uv);
        return float4(c.rgb * (1.0 - dim), c.a) * liveMix;
    }
    // Pictures are drawn opaque, whatever their fourth byte says.
    if (source > 1.5) {
        float3 rgb = any(uv < 0) || any(uv > 1) ? float3(0,0,0) : picture.Sample(linearClamp, uv).rgb;
        if (liveMix > 0) {
            float2 liveUV = pos.xy * liveScale + liveOffset;
            float3 liveRGB = any(liveUV < 0) || any(liveUV > 1) ? float3(0,0,0) : scene.Sample(linearClamp, liveUV).rgb;
            rgb = lerp(rgb, liveRGB, liveMix);
        }
        return float4(rgb * (1.0 - dim), 1.0);
    }
    if (any(uv < 0) || any(uv > 1)) return float4(0,0,0,1);
    float2 at = uv * uvMax;
    float3 rgb = Rgb(luma.Sample(linearClamp, at), chroma.Sample(linearClamp, at));
    if (liveMix > 0) {
        float2 fromAt = uv * fromUvMax;
        rgb = lerp(rgb, Rgb(fromLuma.Sample(linearClamp, fromAt), fromChroma.Sample(linearClamp, fromAt)), liveMix);
    }
    return float4(rgb * (1.0 - dim), 1.0);
}
