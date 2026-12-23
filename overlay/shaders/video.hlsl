// The wallpaper, with the window's placement on it: a video frame, NV12 (BT.709, limited or full
// range) converted to RGB -- or P010, an HDR video's (BT.2020, PQ or HLG), tone mapped for the display it is
// drawn on (hdr.hlsli) -- or a picture -- an image wallpaper, the built-in gradient, or before
// the wallpaper is ready the baked still, the picture Windows already shows.

cbuffer Params : register(b0) {
    float2 scale;     // window pixel to picture UV
    float2 offset;
    float2 uvMax;     // the visible part of the video texture
    float dim;        // 0 shows the picture, 1 is black
    // 0 black, 1 the video, 2 a picture, 3 a plugin's front layer, 4 a piece of a scene, 5 a picture fading out
    // over what took its place
    float source;
    // A picture: how much of the scene shows over it. The video: how much of the outgoing frame
    // shows under it, where a loop crossfades back to its start (overlay/src/looping.h).
    float liveMix;
    float2 fromUvMax;  // the visible part of the outgoing frame's texture
    float fullRange;   // 1 when the video's samples span 0-255 rather than 16-235
    float2 liveScale;
    float2 liveOffset;
    // An HDR video's frame (VideoPlayer::Frame::hdr): 0 for NV12 of SDR, 1 PQ, 2 HLG; its brightest, nits; and
    // the display's Target (displaylight.h): the nits of the composition's 1.0 and the brightest it shows. For a
    // picture or a piece, 1 when the live scene has highlights (SceneLight), its brightest being sourcePeak.
    float hdr;
    float sourcePeak;
    float white;
    float peak;
    // The video: how much of its still (plan::Wallpaper::hdrStill, in `picture`) lies over the frame -- all of it
    // while the display shows the still in the video's place, less and less as it fades out over the video's
    // first frames, 0 from then on.
    float stillMix;
};

#include "hdr.hlsli"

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

// A P010 sample: 10-bit code values in the top of 16-bit ones, BT.2020 non-constant luminance, its light PQ or
// HLG; into the composition for the display (white, peak). Past 1 only where the display is HDR. On an SDR
// display (its peak no more than its white) a colour BT.709 cannot show is desaturated rather than clipped;
// an HDR display's scRGB carries it as it is.
float3 HdrRgb(float y, float2 c) {
    const float code = 65535.0 / 64.0;
    y *= code;
    c *= code;
    if (fullRange > 0.5) {
        y = y / 1023.0;
        c = (c - 512.0) / 1023.0;
    } else {
        y = (y - 64.0) / 876.0;
        c = (c - 512.0) / 896.0;
    }
    float3 e = saturate(float3(y + 1.4746 * c.y, y - 0.16455 * c.x - 0.57135 * c.y, y + 1.8814 * c.x));
    float3 nits = mul(kBt2020To709, hdr < 1.5 ? PqToNits(e) : HlgToNits(e));
    if (peak > 0.0 && !(peak > white)) nits = IntoBt709(nits);
    return FromNitsTo(nits, sourcePeak, white, peak);
}

// A frame or a piece of a scene with highlights (Presenter::Picture::sceneLight): half floats, gamma-encoded with 1 at SDR
// white, its light going past that as far as sourcePeak is past `white`; brought onto the display as an HDR source is.
// Premultiplied: its own colour is what is bright. Light added where nothing covers is taken as it is.
float4 SceneLight(float4 c) {
    [branch] if (hdr < 0.5) return c;
    // The frame is drawn by the sandboxed renderer, a scene's own shaders among what draws it, and half floats can
    // hold what is no number and what is without end: either would stay in an HDR display's picture and spread
    // through whatever is blended or blurred over it. Held to what a frame holds: light from nothing to far more
    // than any scene says, cover from none to all (max and saturate make nothing of what is no number).
    c = float4(min(max(c.rgb, 0), 64), saturate(c.a));
    bool covers = c.a > 1.0 / 512;
    float3 own = covers ? c.rgb / c.a : c.rgb;
    own = FromNitsTo(SrgbToLinear(max(own, 0)) * white, sourcePeak, white, peak);
    return float4(covers ? own * c.a : own, c.a);
}

float3 Frame(Texture2D<float> l, Texture2D<float2> c, float2 at) {
    [branch] if (hdr > 0.5) return HdrRgb(l.Sample(linearClamp, at), c.Sample(linearClamp, at));
    return Rgb(l.Sample(linearClamp, at), c.Sample(linearClamp, at));
}

float4 PS(float4 pos : SV_Position) : SV_Target {
    float2 uv = pos.xy * scale + offset;
    if (source < 0.5) return float4(0, 0, 0, 1);
    // A plugin's front layer: premultiplied, blended over what is drawn already, faded in as the
    // frame under it is (liveMix) and darkened by the same brightness.
    if (source > 4.5) {
        float3 c = any(uv < 0) || any(uv > 1) ? float3(0, 0, 0) : picture.Sample(linearClamp, uv).rgb;
        return float4(c * (1.0 - dim), 1.0) * liveMix;
    }
    // A piece of a scene (animelogon/scenepieces.h), its light and its cover, to lay over the components under
    // it: of the still, and of the live scene over that as far as that is faded in.
    if (source > 3.5) {
        float4 c = any(uv < 0) || any(uv > 1) ? float4(0, 0, 0, 0) : picture.Sample(linearClamp, uv);
        if (liveMix > 0) {
            float2 at = pos.xy * liveScale + liveOffset;
            c = lerp(c, any(at < 0) || any(at > 1) ? float4(0, 0, 0, 0) : SceneLight(scene.Sample(linearClamp, at)), liveMix);
        }
        return float4(c.rgb * (1.0 - dim), c.a);
    }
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
            float3 liveRGB = any(liveUV < 0) || any(liveUV > 1) ? float3(0,0,0) : SceneLight(scene.Sample(linearClamp, liveUV)).rgb;
            rgb = lerp(rgb, liveRGB, liveMix);
        }
        return float4(rgb * (1.0 - dim), 1.0);
    }
    if (any(uv < 0) || any(uv > 1)) return float4(0,0,0,1);
    float2 at = uv * uvMax;
    float3 rgb = Frame(luma, chroma, at);
    if (liveMix > 0) {
        float2 fromAt = uv * fromUvMax;
        rgb = lerp(rgb, Frame(fromLuma, fromChroma, fromAt), liveMix);
    }
    // Its still is a picture of the video, as large as its frames: it lies where the frame does.
    if (stillMix > 0) rgb = lerp(rgb, picture.Sample(linearClamp, uv).rgb, stillMix);
    return float4(rgb * (1.0 - dim), 1.0);
}

// A layer cut out of the wallpaper (animelogon/layers.h): its shape lies over the picture as the picture
// lies on the window, so it is placed by the picture's own mapping -- but for the baked still, which is a
// picture of the whole display, by the mapping of the wallpaper it shows.
cbuffer Layer : register(b1) {
    float2 shapeScale;  // window pixel to the shape's UV
    float2 shapeOffset;
    float2 liveShapeScale;  // and where it lies over the frames of a scene or a page
    float2 liveShapeOffset;
    float4 of[2];     // ThroughCover: picks the channel that is the cover of the layer and those over it, in which picture
    float4 above[2];  // and the one of the next layer that is drawn over it; nothing for the topmost
    float coverMix;   // how far the cover of the live frame has taken the place of the still's
    float3 unused;
};
Texture2D<float> shape : register(t6);

float ShapeAt(float2 uv) { return any(uv < 0) || any(uv > 1) ? 0 : shape.Sample(linearClamp, uv); }

// How far this pixel is part of the layer. Where a page's frames fade in over their still, each by its own
// mapping, the shape does as they do; a scene lies in its frames as its still lies on the window.
float InLayer(float2 at) {
    float s = ShapeAt(at * shapeScale + shapeOffset);
    if (source > 1.5 && liveMix > 0) s = lerp(s, ShapeAt(at * liveShapeScale + liveShapeOffset), liveMix);
    return s;
}

// The wallpaper through the shape, premultiplied, blended over the components under the layer.
float4 ThroughShape(float4 pos : SV_Position) : SV_Target {
    float s = InLayer(pos.xy);
    return float4(PS(pos).rgb * s, s);
}

// The wallpaper with the shape beside it, for the blur to blur both alike (blur.hlsl).
float4 WithShape(float4 pos : SV_Position) : SV_Target {
    return float4(PS(pos).rgb, InLayer(pos.xy));
}

// The cover of a plugin's picture (animelogon/pluginipc.h Command::layerCount): each channel how far a layer and those
// over it cover a pixel, the lowest four layers in the first of two pictures. The still's lies as the still, the live
// frame's as that.
Texture2D<float4> stillCover[2] : register(t11);
Texture2D<float4> liveCover[2] : register(t13);

float4 CoverAt(float2 at, uniform int n) {
    float2 uv = at * shapeScale + shapeOffset, live = at * liveShapeScale + liveShapeOffset;
    float4 c = any(uv < 0) || any(uv > 1) ? float4(0, 0, 0, 0) : stillCover[n].SampleLevel(linearClamp, uv, 0);
    if (coverMix > 0) c = lerp(c, any(live < 0) || any(live > 1) ? float4(0, 0, 0, 0) : liveCover[n].SampleLevel(linearClamp, live, 0), coverMix);
    return c;
}

// The wallpaper through one layer, premultiplied, blended over the components under it. What is drawn over it later
// covers it as well, so only what that leaves of it is drawn: the two together are then just the cover of both, and
// nothing of the components shows along the edge between them.
float4 ThroughCover(float4 pos : SV_Position) : SV_Target {
    float4 c = CoverAt(pos.xy, 0);
    float together = dot(c, of[0]), over = dot(c, above[0]);
    [branch] if (any(of[1]) || any(above[1])) {
        c = CoverAt(pos.xy, 1);
        together += dot(c, of[1]);
        over += dot(c, above[1]);
    }
    float s = saturate((together - over) / max(1 - over, 1 / 255.));
    return float4(PS(pos).rgb * s, s);
}

// All of the first picture, for the blur to blur as the wallpaper is (blur.hlsl UpCover).
float4 Cover(float4 pos : SV_Position) : SV_Target { return CoverAt(pos.xy, 0); }

// A picture whose layers are there by themselves (animelogon/layers.h): what lies under them, got back from the
// picture by taking them off, the topmost first. Each holds the part of itself that is kept.
cbuffer Own : register(b2) {
    float4 placed[4];  // the picture's UV to the part's: scale and offset
    float count;
};
Texture2D<float4> own0 : register(t7);
Texture2D<float4> own1 : register(t8);
Texture2D<float4> own2 : register(t9);
Texture2D<float4> own3 : register(t10);

float3 Without(float3 c, float4 own) {
    float left = 1.0 - own.a;
    return left > 1.5 / 255.0 ? saturate((c - own.rgb) / left) : c;
}
float4 OwnAt(Texture2D<float4> own, float2 uv, float4 at) {
    uv = uv * at.xy + at.zw;
    return any(uv < 0) || any(uv > 1) ? float4(0, 0, 0, 0) : own.SampleLevel(linearClamp, uv, 0);
}

float4 Under(float4 pos : SV_Position) : SV_Target {
    float2 uv = pos.xy * scale + offset;
    if (any(uv < 0) || any(uv > 1)) return float4(0, 0, 0, 1);
    float3 c = picture.SampleLevel(linearClamp, uv, 0).rgb;
    if (count > 3.5) c = Without(c, OwnAt(own3, uv, placed[3]));
    if (count > 2.5) c = Without(c, OwnAt(own2, uv, placed[2]));
    if (count > 1.5) c = Without(c, OwnAt(own1, uv, placed[1]));
    c = Without(c, OwnAt(own0, uv, placed[0]));
    return float4(c * (1.0 - dim), 1.0);
}
