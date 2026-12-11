// One instance per candidate particle. Candidates are numbered and born evenly, as many a second
// as can be alive at once over a lifetime (max / lifetime); a share of them, rate / that, is kept,
// so the rate and the density setting thin the same stream instead of renumbering it. A candidate
// that is not kept, not born yet or already gone collapses to nothing off the target.
//
// Each particle drifts with the wind, carries its own velocity (slowed by drag towards the speed
// gravity alone would give it, or under plain gravity without drag), sways, spins, and changes
// size, opacity and colour over its life.
//
// Each has its own size, speed, opacity, starting angle and spin, picked from the ranges the emitter
// gives, and its own distance. One farther away is smaller and fainter, and everything about it is
// slower by as much as it is smaller: it goes the same way, in more time, and lives as much longer.
// Away from the distance in focus it is softer. An emitter that gives none of these other than as
// they always were is drawn by Vertex and Pixel, which work its particles out to the last bit as they
// were before there were any: the scenes made then look exactly the same. The others are drawn by
// Varied and Soft.
//
// Those born along an edge of a box whose sides are out of sight go round: what drifts out at one side comes in
// at the other. Born evenly along the edge they stay so wherever they drift, as if they had also been born
// beyond the side they come from, and as many of them are seen at every place across.
cbuffer Emitter : register(b0) {
    float4 toTarget0, toTarget1;  // target pixel = (dot(toTarget0.xyz, (x, y, 1)), dot(toTarget1.xyz, (x, y, 1)))
    float4 target;                // xy: the target's size in pixels; zw: the box's size in its units
    float4 timing;                // x: age of the first candidate; y: candidates a second; z: share kept; w: lifetime
    float4 motion;                // x: speed; y: angle (radians); z: spread (radians); w: gravity
    float4 motion2;               // x: wind; y: drag; z: spin (degrees a second); w: sway
    float4 look;                  // x: size; y: size at the end; z: opacity at the end; w: fade
    float4 color, colorEnd;       // straight
    float4 extra;                 // x: twinkle; y: stretch; z: where they are born (0 top .. 6 area); w: frames
    float4 art;                   // xy: the used part of the texture; z: 1 with a texture; w: 1 when it is premultiplied
    float4 artCrop;               // the part of a particle the used part covers: xy where it starts, zw its size
    float4 maskRect;              // xy: the used part of the mask; z: 1 with a mask; w: the node's opacity
    float4 frameNow;              // x: the frame this draw covers; y: frames a second; z: how far beyond the sides of
                                  // the box a particle is out of sight, or less than 0 where the sides are seen;
                                  // w: how each lands on what is below it (light.hlsli)
    uint4 numbers;                // x: the first candidate's number; y: seed
    // Each range as where it starts and how far it goes: a particle's own value is start + how far x a number from 0 to 1.
    float4 ranges;                // xy: the size's multiple; zw: the speed's
    float4 ranges2;               // xy: the opacity's multiple; zw: the spin's
    float4 ranges3;               // xy: the starting angle, in degrees; zw: the distance, 0 near .. 1 far
    float4 depthNow;              // x: the distance in focus; y: how soft one a whole distance from it is; z: how many
                                  // draws the distances are shared among, the farthest first; w: the one this draw is
};
#include "light.hlsli"
Texture2D<float4> picture : register(t0);
Texture2D<float4> maskPicture : register(t1);
SamplerState linearClamp : register(s0);
static const float kTau = 6.28318531;
// How many times smaller, and slower, a particle at distance 1 is than one at 0.
static const float kFarthest = 4;
// How much of its opacity a particle at distance 1 keeps.
static const float kFarOpacity = .4;
// How far a particle's softness spreads it, at the most: a share of its size to each side.
static const float kSoftest = .5;
struct V {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float2 box : TEXCOORD1;
    float4 color : COLOR0;
    // How far its softness spreads it, a share of its size to each side.
    nointerpolation float soft : TEXCOORD2;
};
float Rand(uint n, uint salt) {
    uint h = n * 747796405u + salt * 2891336453u + numbers.y * 1181783497u;
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return h * (1.0 / 4294967296.0);
}
// A corner of particle `id`'s quad. `varied` is known when this is compiled: without it, every new part folds away and
// what is left is the code as it was, number for number.
V Particle(uint corner, uint id, bool varied) {
    V o;
    o.position = float4(-10, -10, 0, 1); o.uv = 0; o.box = 0; o.color = 0; o.soft = 0;
    uint n = numbers.x + id;
    if (Rand(n, 1) >= timing.z) return o;
    // Its distance, and how much smaller and slower that makes it. Of several draws, each takes the farthest of
    // what is left.
    float far = 0, pace = 1;
    if (varied) {
        far = ranges3.z + ranges3.w * Rand(n, 17);
        if (depthNow.z > 1 && min(depthNow.z - 1, floor((ranges3.z + ranges3.w - far) / ranges3.w * depthNow.z)) != depthNow.w) return o;
        pace = 1 / (1 + (kFarthest - 1) * far);
    }
    float life = timing.w * (.8 + .4 * Rand(n, 2));
    float age = timing.x - (id + Rand(n, 3)) / timing.y;
    if (varied) age *= pace;
    if (age < 0 || age >= life) return o;
    float f = age / life;
    if (extra.w > 1 && fmod(floor(age * frameNow.y), extra.w) != frameNow.x) return o;
    float W = target.z, H = target.w;
    float size = lerp(look.x, look.y, f) * (varied ? (ranges.x + ranges.y * Rand(n, 4)) * pace : .7 + .6 * Rand(n, 4));
    float e = extra.z, r5 = Rand(n, 5), r6 = Rand(n, 6);
    float edge = frameNow.z, across = e < 1.5 ? W : H;
    bool round = edge >= 0 && e < 3.5;
    if (round) r5 = (r5 * (across + 2 * edge) - edge) / across;
    float2 at = e < .5 ? float2(r5 * W, -size) : e < 1.5 ? float2(r5 * W, H + size) : e < 2.5 ? float2(-size, r5 * H) :
                e < 3.5 ? float2(W + size, r5 * H) : e < 4.5 ? float2(W, H) * .5 : e < 5.5 ? float2(r5 * W, H * .5) : float2(r5 * W, r6 * H);
    float theta = motion.y + (Rand(n, 7) - .5) * motion.z;
    float2 u0 = motion.x * (varied ? ranges.z + ranges.w * Rand(n, 8) : .8 + .4 * Rand(n, 8)) * float2(cos(theta), sin(theta));
    float drag = motion2.y, g = motion.w;
    float2 pos, vel;
    if (drag > 1e-4) {
        float2 terminal = float2(0, g / drag);
        float d = exp(-drag * age);
        pos = terminal * age + (u0 - terminal) * (1 - d) / drag;
        vel = terminal + (u0 - terminal) * d;
    } else {
        pos = u0 * age + float2(0, .5 * g * age * age);
        vel = u0 + float2(0, g * age);
    }
    pos.x += motion2.x * age;
    vel.x += motion2.x;
    float period = 2 + 3 * Rand(n, 9), phase = Rand(n, 10) * kTau;
    pos += (varied ? motion2.w * pace : motion2.w) * float2(sin(kTau * age / period + phase), .5 * sin(kTau * age / (period * 1.3) + phase * 2));
    pos += at;
    if (round) {
        float way = across + 2 * edge, along = (e < 1.5 ? pos.x : pos.y) + edge;
        along -= floor(along / way) * way + edge;
        if (e < 1.5) pos.x = along;
        else pos.y = along;
    }
    float alpha = lerp(1, look.z, f);
    if (look.w > 0) alpha *= saturate(f / look.w) * saturate((1 - f) / look.w);
    alpha *= 1 - extra.x * (.5 + .5 * sin(kTau * age * (.5 + 1.5 * Rand(n, 11)) + Rand(n, 12) * kTau));
    if (varied) alpha *= (ranges2.x + ranges2.y * Rand(n, 16)) * lerp(1, kFarOpacity, far);
    // Streaks lie along the motion, as fast as it is at the particle's pace; anything else turns by its spin.
    float speedNow = length(vel), len = size;
    if (varied) speedNow *= pace;
    float2 down;
    if (extra.y > 0 && speedNow > 1e-3) {
        down = vel / (varied ? length(vel) : speedNow);
        len = max(size, speedNow * extra.y);
    } else {
        float turn = varied ? radians(ranges3.x + ranges3.y * Rand(n, 13) + motion2.z * (ranges2.z + ranges2.w * Rand(n, 14)) * (Rand(n, 15) < .5 ? -1 : 1) * age)
                            : radians(Rand(n, 13) * 360 + motion2.z * (.5 + Rand(n, 14)) * (Rand(n, 15) < .5 ? -1 : 1) * age);
        down = float2(-sin(turn), cos(turn));
    }
    // Softer away from the distance in focus: drawn larger, so that what it spreads to is there to draw.
    float soft = 0, grow = 1;
    if (varied) {
        soft = kSoftest * saturate(depthNow.y * abs(far - depthNow.x));
        grow = 1 + 2 * soft;
    }
    float2 right = float2(down.y, -down.x);
    float2 q = float2(corner & 1, corner >> 1) - .5;
    float2 p = varied ? pos + (right * q.x * size + down * q.y * len) * grow : pos + right * q.x * size + down * q.y * len;
    float2 px = float2(dot(toTarget0.xyz, float3(p, 1)), dot(toTarget1.xyz, float3(p, 1)));
    o.position = float4(px / target.xy * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = varied ? q * grow + .5 : q + .5;
    o.box = p / float2(W, H);
    float4 c = lerp(color, colorEnd, f);
    c.a *= alpha * maskRect.w;
    o.color = float4(c.rgb * c.a, c.a);
    o.soft = soft;
    return o;
}
V Vertex(uint corner : SV_VertexID, uint id : SV_InstanceID) { return Particle(corner, id, false); }
V Varied(uint corner : SV_VertexID, uint id : SV_InstanceID) { return Particle(corner, id, true); }

// What a particle shows at a place on it, 0 to 1 across and down, not yet tinted: its picture, a streak or a soft dot.
// `dx` and `dy` are how far that place moves from one pixel to the next, made larger where the particle is softened, so
// that its picture is read at the detail it can show.
float4 Shape(float2 uv, float2 dx, float2 dy) {
    float4 c = 0;
    if (art.z > .5) {
        // A picture whose transparent margins were cut away covers only part of the particle.
        float2 t = (uv - artCrop.xy) / artCrop.zw;
        if (all(t >= 0) && all(t <= 1)) c = picture.SampleGrad(linearClamp, t * art.xy, dx / artCrop.zw * art.xy, dy / artCrop.zw * art.xy);
        if (art.w < .5) c.rgb *= c.a;
    } else if (extra.y > 0) {
        // A streak: soft across, tapering at both ends.
        float2 d = abs(uv - .5) * 2;
        c = saturate(1 - d.x) * saturate((1 - d.y) * 3);
    } else {
        // A soft dot.
        c = saturate((1 - length(uv - .5) * 2) * 1.5);
    }
    return c;
}
struct Out { float4 color : SV_Target0; float4 light : SV_Target1; };
Out Finish(V v, float4 c) {
    c *= v.color;
    if (maskRect.z > .5) c *= any(v.box < 0) || any(v.box > 1) ? 0 : maskPicture.Sample(linearClamp, v.box * maskRect.xy).r;
    Out o;
    o.color = c;
    o.light = Light(c, frameNow.w);
    return o;
}
Out Pixel(V v) {
    float4 c;
    if (art.z > .5) {
        // A picture whose transparent margins were cut away covers only part of the particle.
        float2 t = (v.uv - artCrop.xy) / artCrop.zw;
        c = any(t < 0) || any(t > 1) ? 0 : picture.Sample(linearClamp, t * art.xy);
        if (art.w < .5) c.rgb *= c.a;
    } else if (extra.y > 0) {
        // A streak: soft across, tapering at both ends.
        float2 d = abs(v.uv - .5) * 2;
        c = saturate(1 - d.x) * saturate((1 - d.y) * 3);
    } else {
        // A soft dot.
        c = saturate((1 - length(v.uv - .5) * 2) * 1.5);
    }
    return Finish(v, c);
}
// Spread over a disc as far across as its softness: twelve places evenly over the disc, each read at the detail the
// space between them leaves.
Out Soft(V v) {
    const int kTaps = 12;
    float2 dx = ddx(v.uv), dy = ddy(v.uv);
    float apart = v.soft * 2 / sqrt(kTaps), widen = max(1, apart / max(max(length(dx), length(dy)), 1e-6));
    if (v.soft <= 0) return Finish(v, Shape(v.uv, dx, dy));
    float4 c = 0;
    [unroll] for (int i = 0; i < kTaps; ++i) {
        float a = i * 2.39996323, r = v.soft * sqrt((i + .5) / kTaps);
        c += Shape(v.uv + r * float2(cos(a), sin(a)), dx * widen, dy * widen);
    }
    return Finish(v, c / kTaps);
}
