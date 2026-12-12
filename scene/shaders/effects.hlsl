// The built-in effects, numbered as effects.cpp lists them, and the passes the blurs, glows and rays
// are made of. Distances an author writes are fractions of the box's height (bend's of the box's
// length from its root); the shader turns them into the picture's pixels. Pictures are premultiplied
// by alpha throughout.
cbuffer Effect : register(b0) {
    float4 size;      // xy: the picture's used size in pixels; zw: 1 / its texture's size
    float4 box;       // xy: the box's top-left in the picture's pixels; zw: the box's size
    float4 p0, p1;    // the effect's parameters
    float4 tint;      // its colour, straight
    float4 maskRect;  // xy: the used part of the mask's texture; z: 1 when the effect has a mask, which
                      // lies over the box, 2 when it lies over the whole picture; w: how much of the effect shows
                      // (EffectMix and WaterMix)
    float4 lowSize;   // xy: the used size of the low-resolution picture being read; zw: 1 / its texture's size
    float4 level;     // x: picture pixels per low-resolution pixel; y: blur sigma; zw: blur direction
    float time, kind, extend, seed;
    float4 moved, moved2;  // for water: how far each of the three patterns has moved, in its cells, and in
                           // moved2.zw how far through their cycles they are, 0 to 1
    float4 room;      // how far the picture goes on out of sight beyond the box's left, top, right and bottom
                      // side, in pixels; far more than it can be pushed where a side is not at the end (Free)
};
Texture2D<float4> picture : register(t0);
Texture2D<float4> maskPicture : register(t1);
Texture2D<float4> low : register(t2);
Texture2D<float> sides : register(t3);  // what of the picture reaches the box's sides (Sides)
SamplerState linearClamp : register(s0);
static const float kTau = 6.28318531;
static const float3 kLuma = float3(.2126, .7152, .0722);

// The picture at a position in its pixels: transparent outside it, or for a picture that covers the
// screen, the box's nearest edge pixel.
float4 At(float2 px) {
    if (extend > .5) px = clamp(px, box.xy + .5, box.xy + box.zw - .5);
    else {
        if (any(px < 0) || any(px > size.xy)) return 0;
        px = clamp(px, .5, size.xy - .5);
    }
    return picture.SampleLevel(linearClamp, px * size.zw, 0);
}
// The effect's mask at a place of the box; outside what it lies over nothing is masked in.
float MaskAt(float2 uv) {
    if (maskRect.z < .5) return 1;
    if (maskRect.z > 1.5) uv = (uv * box.zw + box.xy) / size.xy;
    if (any(uv < 0) || any(uv > 1)) return 0;
    return maskPicture.SampleLevel(linearClamp, uv * maskRect.xy, 0).r;
}
// Where a side of the box is the end of what there is to see, there is nothing beyond the picture to push into
// view: pushed away from there it would leave a gap, or its last pixels drawn out into streaks. So where the
// picture reaches such a side, the push across it eases out towards it, over four times as far as it ever gets
// here (`most`), which stretches the picture by three eighths at the most, and at the side is no farther than there is
// room for. Where the picture goes on out of sight, the easing begins where it comes into sight, so that what is seen
// first is pushed no farther than the picture goes on beyond it. Along the side it goes on as it was. A push of a pixel or
// less eases out as two do, or the last pixel would let a little through. This is how much is left of it, across and
// down, 0 to 1.
float2 Free(float2 px, float2 most) {
    float2 left = 1;
    float4 from = float4(px - box.xy, box.xy + box.zw - px);
    most = max(abs(most), 2);
    float4 hold = (1 - saturate(room / most.xyxy)) * (1 - smoothstep(room, room + 4 * most.xyxy, from));
    [branch] if (any(hold > 0)) {
        float2 uv = from.xy / box.zw;
        hold *= float4(sides.SampleLevel(linearClamp, float2(uv.y, .125), 0), sides.SampleLevel(linearClamp, float2(uv.x, .375), 0),
                       sides.SampleLevel(linearClamp, float2(uv.y, .625), 0), sides.SampleLevel(linearClamp, float2(uv.x, .875), 0));
        left = (1 - hold.xy) * (1 - hold.zw);
    }
    return left;
}
// The low-resolution picture under a position in the picture's pixels.
float4 Low(float2 px) {
    float2 q = clamp(px / level.x, .5, lowSize.xy - .5);
    return low.SampleLevel(linearClamp, q * lowSize.zw, 0);
}
float Hash(float2 p) {
    uint2 q = asuint(int2(floor(p)));
    uint h = q.x * 1597334677u ^ q.y * 3812015801u;
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return h * (1.0 / 4294967296.0);
}
float Noise(float2 p) {
    float2 i = floor(p), f = p - i, u = f * f * (3 - 2 * f);
    return lerp(lerp(Hash(i), Hash(i + float2(1, 0)), u.x), lerp(Hash(i + float2(0, 1)), Hash(i + 1), u.x), u.y);
}

float4 Effect(float2 unused : TEXCOORD0, float4 position : SV_Position) : SV_Target {
    float2 px = position.xy;
    float2 uv = (px - box.xy) / box.zw;
    float m = MaskAt(uv);
    float W = box.z, H = box.w;
    int k = (int)kind;
    [branch] if (k == 0) {  // bend: sways more the farther from its root, the tip lagging by `waves`
        float root = p0.z;
        float s = saturate(root < .5 ? uv.y : root < 1.5 ? 1 - uv.y : root < 2.5 ? uv.x : 1 - uv.x);
        float2 free = Free(px, p0.x * .12 * (root < 1.5 ? H : W) * s * s * m);
        m *= root < 1.5 ? free.x : free.y;
        float d = p0.x * .12 * (root < 1.5 ? H : W) * s * s * sin(kTau * (time / p0.y - p0.w * s)) * m;
        return At(px - (root < 1.5 ? float2(d, 0) : float2(0, d)));
    }
    [branch] if (k == 1) {  // breathe: grows about its pivot and back, more upward than sideways
        float g = p0.x * (.5 - .5 * cos(kTau * time / p0.y)) * m;
        float2 pivot = box.xy + p1.xy * box.zw;
        return At(pivot + (px - pivot) / (1 + g * float2(.5, 1)));
    }
    [branch] if (k == 2) {  // wave: a sine travelling across or down
        float2 free = Free(px, p0.x * H * m) * m;
        if (p0.w < .5) return At(px - float2(0, p0.x * H * sin(kTau * ((px.x - box.x) / H / p0.y - time / p0.z)) * free.y));
        return At(px - float2(p0.x * H * sin(kTau * ((px.y - box.y) / H / p0.y - time / p0.z)) * free.x, 0));
    }
    [branch] if (k == 3) {  // rings: ripples spreading from a centre
        float2 d = px - (box.xy + p0.xy * box.zw);
        float r = length(d) / H;
        float a = p0.z * H * sin(kTau * (r / p0.w - p1.x * time)) * smoothstep(0, p0.w * .5, r) * m;
        return At(px - (r > 0 ? d / (r * H) : 0) * (a * Free(px, p0.z * H * m)));
    }
    [branch] if (k == 4) {  // flow: streaks of disturbance running along a direction
        float a = radians(p0.x);
        float2 dir = float2(cos(a), sin(a)), across = float2(-dir.y, dir.x);
        float2 P = (px - box.xy) / H;
        float2 q = float2((dot(P, dir) - p0.y * time) * 4, dot(P, across) * 16) + seed;
        float2 off = dir * (Noise(q) * 2 - 1) + across * .3 * (Noise(q + 31.7) * 2 - 1);
        return At(px - off * p0.z * H * (m * Free(px, (abs(dir) + .3 * abs(across)) * p0.z * H * m)));
    }
    [branch] if (k == 5) {  // pan: the picture scrolls within its box and wraps around
        if (any(uv < 0) || any(uv > 1)) return At(px);
        float2 moved = frac(uv - p0.xy * time * H / box.zw);
        return lerp(At(px), At(box.xy + moved * box.zw), m);
    }
    [branch] if (k == 6) {  // jitter: jumps to a new nearby place `rate` times a second
        float step = floor(time * p0.y);
        float2 j = float2(Hash(float2(step, seed)), Hash(float2(seed, step + 7))) * 2 - 1;
        return At(px - j * p0.x * H * (m * Free(px, p0.x * H * m)));
    }
    [branch] if (k == 7) {  // glow: the bright parts, blurred, added as light
        float4 c = At(px);
        return float4(c.rgb + Low(px).rgb * tint.rgb * tint.a * p0.x, c.a);
    }
    [branch] if (k == 8) {  // rays: the bright parts streaked away from a centre, added as light
        float4 c = At(px);
        return float4(c.rgb + Low(px).rgb * tint.rgb * tint.a * p0.z, c.a);
    }
    [branch] if (k == 9) {  // sheen: a band of light crossing in the first third of each period
        float a = radians(p0.x);
        float2 dir = float2(cos(a), sin(a));
        float s = dot((px - box.xy - box.zw * .5) / H, dir);
        float reach = .5 * (abs(dir.x) * W + abs(dir.y) * H) / H + p0.y;
        float f = frac(time / p0.z) * 3;
        float band = f < 1 ? 1 - smoothstep(0, p0.y * .5, abs(s - lerp(-reach, reach, f))) : 0;
        float4 c = At(px);
        return float4(c.rgb + tint.rgb * tint.a * p0.w * band * c.a * m, c.a);
    }
    [branch] if (k == 10) {  // flicker: dims and recovers unevenly
        float4 c = At(px);
        return float4(c.rgb * (1 - p0.x * Noise(float2(time * p0.y, seed)) * m), c.a);
    }
    [branch] if (k == 11) {  // grade: brightness, contrast, saturation and warmth
        float4 c = At(px);
        if (c.a <= 0) return c;
        float3 v = (c.rgb / c.a - .5) * p0.y + .5 + p0.x;
        v = lerp(dot(v, kLuma), v, p0.z) + p0.w * float3(.12, .02, -.12);
        return float4(lerp(c.rgb, saturate(v) * c.a, m), c.a);
    }
    [branch] if (k == 12) {  // tint: shades of one colour
        float4 c = At(px);
        return float4(lerp(c.rgb, dot(c.rgb, kLuma) * tint.rgb, p0.x * tint.a * m), c.a);
    }
    [branch] if (k == 13) return lerp(At(px), Low(px), m);  // blur
    [branch] if (k == 14) {  // haze: rising shimmer
        float2 P = (px - box.xy) / H / p0.y;
        P.y += p0.z * time / p0.y;
        float2 d = float2(Noise(P + seed), Noise(P + seed + 19.1)) * 2 - 1;
        return At(px - d * float2(1, .5) * p0.x * H * (m * Free(px, float2(1, .5) * p0.x * H * m)));
    }
    [branch] if (k == 15) {  // split: red and blue pulled apart
        float a = radians(p0.y);
        float2 o = float2(cos(a), sin(a)) * p0.x * H * (m * Free(px, p0.x * H * m));
        float4 r = At(px - o), g = At(px), b = At(px + o);
        return float4(r.r, g.g, b.b, max(max(r.a, g.a), b.a));
    }
    [branch] if (k == 16) {  // grain: fresh noise 24 times a second
        float frame = fmod(floor(time * 24), 4096);
        float n = Hash(floor(px / max(p0.y, .5)) + frame * float2(37, 91) + seed) - .5;
        float4 c = At(px);
        return float4(max(0, c.rgb + n * p0.x * c.a * m), c.a);
    }
    return At(px);
}

// Two smooth patterns over a lattice, xy, each about -0.7 to 0.7, and how steeply they rise down it, zw. They
// change in place while `cycle` goes from 0 to 1 and are then as they were: each corner of the lattice has a
// slope of its own, which turns a whole number of times, some oftener than others and either way round.
float4 Ripple(float2 p, float cycle) {
    float2 i = floor(p), f = p - i, u = f * f * f * (f * (f * 6 - 15) + 10);
    float4 v[4];
    [unroll] for (int k = 0; k < 4; ++k) {
        float2 corner = float2(k & 1, k >> 1), r = f - corner, g;
        uint2 q = uint2(int2(i + corner) & 1023);  // effects.cpp moves the lattice by this many at most
        uint h = q.x * 1597334677u ^ q.y * 3812015801u;
        h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
        float turns = 5 + (float)(h % 3u);
        sincos(kTau * ((h >> 8) * (1.0 / 16777216.0) + (h & 16u ? turns : -turns) * cycle), g.y, g.x);
        v[k] = float4(dot(g, r), dot(float2(-g.y, g.x), r), g.y, g.x);
    }
    float4 above = lerp(v[0], v[1], u.x), below = lerp(v[2], v[3], u.x), n = lerp(above, below, u.y);
    n.zw += (below.xy - above.xy) * 30 * f.y * f.y * (f.y * (f.y - 2) + 1);
    return n;
}
// How far below the horizon of `water` a place is, in heights of the box.
float Below(float2 px) { return dot((px - box.xy) / box.w, float2(-p0.y, p0.x)) - p0.z; }
// water: the surface of water below a horizon. p0: the horizon's direction, how far below the box's corner
// it runs and where along it its middle is; p1: strength, the cells of the pattern of ripples across and down,
// glints; moved, moved2: how far the pattern has moved.
float4 Water(float2 unused : TEXCOORD0, float4 position : SV_Position) : SV_Target {
    float2 px = position.xy, along = p0.xy, down = float2(-p0.y, p0.x);
    float4 own = At(px);
    // Seen in perspective, a ripple is the smaller the nearer to the horizon: all of it is laid out in
    // proportion to how far below that it is. Where they would be finer than pixels there are none.
    float d = Below(px), ripple = d * box.w / p1.z;  // its height in pixels
    float m = MaskAt((px - box.xy) / box.zw) * smoothstep(1.5, 5, ripple);
    [branch] if (d <= 0 || m <= 0 || own.a <= 0) return own;
    float2 q = float2((dot((px - box.xy) / box.w, along) - p0.w) / d, log(d)) * p1.yz;
    float4 a = Ripple(q + moved.xy, moved2.z), b = Ripple(q * float2(1.9, 2.3) + moved.zw, moved2.w);
    // What is mirrored in it, or lies under it, is pushed sideways in thin rows; nothing from outside the mask in.
    float2 off = float2(a.x + .45 * b.x, .25 * (a.y + .45 * b.y)) * (.12 * p1.x * d * box.w * m);
    off = along * off.x + down * off.y;
    off *= MaskAt((px - off - box.xy) / box.zw) * Free(px, .06 * p1.x * d * box.w);
    float4 c = At(px - off);
    float3 color = lerp(own.rgb / own.a, c.rgb / max(c.a, 1e-4), c.a);
    // A slope mirrors what is farther off, or nearer: the tones there, without shapes.
    float4 near = Low(px), far = Low(px + down * ((a.y + .5 * b.y) * .3 * d * box.w));
    float3 tone = near.rgb / max(near.a, 1e-3);
    color = saturate(color + (far.rgb / max(far.a, 1e-3) - tone) * (1.2 * p1.x * m));
    // Glints: lines of light along the ripples, in places that come and go; the brighter the water there, the
    // more of them. Light only fills up what is left to white, so nothing shines past the layer's own outline.
    [branch] if (p1.w > 0) {
        float bright = saturate((near.a - .1) / .9), least = lerp(.5, -.15, bright);
        float4 e = Ripple(q * float2(2.6, 2.9) + moved2.xy, moved2.w);
        float place = smoothstep(least, least + .55, e.x * .8 + a.y * .6) * smoothstep(0, .2, bright);
        float wide = max(.2, 6.5 / ripple);  // at least about three pixels, and then fainter
        float ridge = (1 - smoothstep(0, wide, abs(a.x * .5 + b.x))) * smoothstep(.15, .7, abs(a.z * .22 + b.z));
        color += (1 - color) * lerp(tone, 1, .3) * (saturate(1.4 * p1.w * place * (.2 + ridge * ridge * .3 / wide)) * m);
    }
    return float4(color * own.a, own.a);
}

// The same effects with only a part of them showing, maskRect.w, over the picture as it was before. An effect shown whole
// is drawn by the ones above, to the last bit as it was before there was a part to show.
#pragma warning(disable : 4000)  // the compiler loses sight of their early returns when they are called
float4 Part(float4 whole, float4 position) { return lerp(picture.Load(int3(position.xy, 0)), whole, maskRect.w); }
float4 EffectMix(float2 unused : TEXCOORD0, float4 position : SV_Position) : SV_Target { return Part(Effect(unused, position), position); }
float4 WaterMix(float2 unused : TEXCOORD0, float4 position : SV_Position) : SV_Target { return Part(Water(unused, position), position); }

// The first low-resolution picture: the average of the picture's pixels under each one, keeping
// only the bright parts for a glow (above its threshold) and for rays, where the mask lets them.
float4 Bright(float2 px) {
    float4 c = At(px);
    int k = (int)kind;
    if (k == 13) return c;
    float l = dot(c.rgb, kLuma) / max(c.a, 1e-4);
    // The water alone, its alpha how much of it is bright; a tenth of the rest, so that there is a tone everywhere.
    if (k == 17) return Below(px) > 0 ? c * lerp(.1, 1, smoothstep(.25, .9, l)) * MaskAt((px - box.xy) / box.zw) : 0;
    float w = k == 7 ? saturate((l - p0.z) / max(1 - p0.z, 1e-3)) : smoothstep(.3, 1, l);
    return c * w * MaskAt((px - box.xy) / box.zw);
}
float4 Prefilter(float2 unused : TEXCOORD0, float4 position : SV_Position) : SV_Target {
    float f = level.x;
    if (f < 1.5) return Bright(position.xy);
    float2 corner = (position.xy - .5) * f + 1;
    int n = (int)(f / 2);
    float4 sum = 0;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) sum += Bright(corner + 2 * float2(x, y));
    return sum / (n * n);
}
// Half the size: each pixel the average of the 2 x 2 below it.
float4 Down(float2 unused : TEXCOORD0, float4 position : SV_Position) : SV_Target {
    float2 q = clamp((position.xy - .5) * 2 + 1, .5, lowSize.xy - .5);
    return low.SampleLevel(linearClamp, q * lowSize.zw, 0);
}
// One direction of a Gaussian blur.
float4 Blur(float2 unused : TEXCOORD0, float4 position : SV_Position) : SV_Target {
    float sigma = max(level.y, .1);
    int r = min(16, (int)ceil(sigma * 3));
    float4 sum = 0;
    float total = 0;
    [loop] for (int i = -r; i <= r; ++i) {
        float w = exp(-.5 * i * i / (sigma * sigma));
        float2 q = clamp(position.xy + level.zw * i, .5, lowSize.xy - .5);
        sum += low.SampleLevel(linearClamp, q * lowSize.zw, 0) * w;
        total += w;
    }
    return sum / total;
}
// Each pixel gathers the bright parts on the way to the centre, the nearer ones counting more.
float4 Rays(float2 unused : TEXCOORD0, float4 position : SV_Position) : SV_Target {
    float2 c = (box.xy + p0.xy * box.zw) / level.x;
    float2 d = (c - position.xy) * saturate(p0.w) / 32;
    float4 sum = 0;
    float weight = 1, total = 0;
    [loop] for (int i = 0; i < 32; ++i) {
        float2 q = clamp(position.xy + d * i, .5, lowSize.xy - .5);
        sum += low.SampleLevel(linearClamp, q * lowSize.zw, 0) * weight;
        total += weight;
        weight *= .97;
    }
    return sum / total;
}
// What of a picture reaches its box's sides, for Free: a row for each side, along it from 0 to 1. Each place has
// the most there is near it, less the farther off, so that the hold sets in gently; nothing where nothing is near.
float4 Sides(float2 unused : TEXCOORD0, float4 position : SV_Position) : SV_Target {
    int side = (int)position.y;
    float2 inside = .5 / box.zw;  // the outermost pixels
    float most = 0;
    for (int i = -16; i <= 16; ++i) {
        float there = 0;
        for (int j = 0; j < 8; ++j) {
            float t = saturate((position.x + i + (j - 3.5) / 8) / 256);
            float2 uv = side == 0 ? float2(0, t) : side == 1 ? float2(t, 0) : side == 2 ? float2(1, t) : float2(t, 1);
            uv = clamp(uv, inside, 1 - inside);
            there = max(there, At(box.xy + uv * box.zw).a * MaskAt(uv));
        }
        most = max(most, smoothstep(.02, .25, there) * (1 - smoothstep(4, 16, abs(i))));
    }
    return most;
}
// The mask over a box-sized picture, for an author's effect shader to read at its own uv.
float4 MaskCopy(float2 unused : TEXCOORD0, float4 position : SV_Position) : SV_Target {
    return MaskAt(position.xy / box.zw);
}
