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
//
// Rich draws an emitter that has any of what came later: curves over a particle's life (its size, opacity and colour
// are read from tables the renderer fills, 64 places from birth to end), several pictures (each draw keeps the
// particles wearing its own, picked by number), birth on a mask (a cell picked by brightness from sums the
// renderer makes of the mask, Cells, Rows and Column, then the brightest of a few places in it), a whirl and eddies.
// Every one of them is worked out from the moment, the particle's number and the seed alone, as everything else is.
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
    float4 flow;                  // x: how far eddies carry a particle, in points; y: 1 / an eddy's size in points; z: how
                                  // fast they change, a second; w: where they are in that change now, 0 to 256
    float4 swirl;                 // x: radians a second a particle turns at the whirl's centre; yz: the centre, in the box's
                                  // units; w: 1 / the distance from it at which it turns half as fast, squared
    float4 born;                  // x: 1 when born where the emission mask is bright; y: the cells it is cut into across
                                  // and down; zw: the used part of the mask
    float4 pick;                  // x: how many pictures the particles wear; y: the one this draw covers; z: the level of
                                  // detail the mask is read at for its cells
    float4 life[64];              // from birth to end: x its size in points, y its opacity
    float4 lifeColor[64];         // from birth to end: its colour, straight
};
#include "light.hlsli"
Texture2D<float4> picture : register(t0);
Texture2D<float4> maskPicture : register(t1);
// The emission mask, and what is made of it: the brightness of each of its cells, each cell's with those before it in
// its row, and each row's with those above it, along one row.
Texture2D<float> emitRows : register(t2);
Texture2D<float> emitColumn : register(t3);
Texture2D<float4> emitMask : register(t4);
Texture2D<float> emitCells : register(t5);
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
static const int kLifeSteps = 64;
// A particle's size and opacity, and its colour, `f` of the way through its life: between the two nearest places.
float2 LifeAt(float f) {
    float i = saturate(f) * (kLifeSteps - 1), i0 = floor(i);
    int a = (int)i0, b = min(a + 1, kLifeSteps - 1);
    return lerp(life[a].xy, life[b].xy, i - i0);
}
float4 LifeColorAt(float f) {
    float i = saturate(f) * (kLifeSteps - 1), i0 = floor(i);
    int a = (int)i0, b = min(a + 1, kLifeSteps - 1);
    return lerp(lifeColor[a], lifeColor[b], i - i0);
}
// A number from 0 to 1 for a corner of the eddies' lattice; it repeats every 256 along time, which is wrapped so.
float Lattice(int3 c, uint salt) {
    uint h = asuint(c.x) * 73856093u ^ asuint(c.y) * 19349663u ^ (asuint(c.z) & 255u) * 83492791u ^ salt * 2654435761u ^ numbers.y * 1181783497u;
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return h * (1.0 / 4294967296.0);
}
// Smooth noise from -1 to 1 over space and time.
float Noise(float3 p, uint salt) {
    float3 i = floor(p), f = p - i, u = f * f * (3 - 2 * f);
    int3 c = (int3)i;
    float a = lerp(Lattice(c, salt), Lattice(c + int3(1, 0, 0), salt), u.x), b = lerp(Lattice(c + int3(0, 1, 0), salt), Lattice(c + int3(1, 1, 0), salt), u.x);
    float e = lerp(Lattice(c + int3(0, 0, 1), salt), Lattice(c + int3(1, 0, 1), salt), u.x), g = lerp(Lattice(c + int3(0, 1, 1), salt), Lattice(c + int3(1, 1, 1), salt), u.x);
    return lerp(lerp(a, b, u.y), lerp(e, g, u.y), u.z) * 2 - 1;
}
// Where the eddies pull at a place (in eddies) and a time, about -1 to 1 each way: large ones, and smaller ones half as
// strong that change twice as fast.
float2 Eddies(float2 p, float t) {
    float3 q = float3(p, t), r = float3(p * 2.03 + 17.3, t * 2);
    return float2(Noise(q, 31) + .5 * Noise(r, 33), Noise(q, 32) + .5 * Noise(r, 34)) / 1.5;
}
// Where in the box, as fractions of it, particle `n` born on the emission mask is, or false where the mask is black: a
// row picked by brightness, a cell in it the same way, and the brightest of four places in that cell.
bool OnMask(uint n, out float2 at) {
    int cells = (int)born.y;
    float total = emitColumn.Load(int3(cells - 1, 0, 0));
    at = 0;
    if (!(total > 0)) return false;
    float r = Rand(n, 19) * total;
    int lo = 0, hi = cells - 1;
    [loop] while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (emitColumn.Load(int3(mid, 0, 0)) > r) hi = mid;
        else lo = mid + 1;
    }
    int row = lo;
    float within = r - (row > 0 ? emitColumn.Load(int3(row - 1, 0, 0)) : 0);
    lo = 0; hi = cells - 1;
    [loop] while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (emitRows.Load(int3(mid, row, 0)) > within) hi = mid;
        else lo = mid + 1;
    }
    float2 cell = float2(lo, row), best = cell + .5;
    float most = -1;
    [unroll] for (int i = 0; i < 4; ++i) {
        float2 p = cell + float2(Rand(n, 20 + 2 * i), Rand(n, 21 + 2 * i));
        float v = emitMask.SampleLevel(linearClamp, p / cells * born.zw, 0).r;
        if (v > most) { most = v; best = p; }
    }
    at = best / cells;
    return true;
}
// A corner of particle `id`'s quad. `varied` and `rich` are known when this is compiled: without them, every new part
// folds away and what is left is the code as it was, number for number. `rich` goes with `varied`.
V Particle(uint corner, uint id, bool varied, bool rich) {
    V o;
    o.position = float4(-10, -10, 0, 1); o.uv = 0; o.box = 0; o.color = 0; o.soft = 0;
    uint n = numbers.x + id;
    if (Rand(n, 1) >= timing.z) return o;
    // Of several pictures, each draw keeps those that wear its own.
    if (rich && pick.x > 1 && min(pick.x - 1, floor(Rand(n, 18) * pick.x)) != pick.y) return o;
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
    float2 now = rich ? LifeAt(f) : 0;
    float size = (rich ? now.x : lerp(look.x, look.y, f)) * (varied ? (ranges.x + ranges.y * Rand(n, 4)) * pace : .7 + .6 * Rand(n, 4));
    float e = extra.z, r5 = Rand(n, 5), r6 = Rand(n, 6);
    float edge = frameNow.z, across = e < 1.5 ? W : H;
    bool round = edge >= 0 && e < 3.5;
    if (round) r5 = (r5 * (across + 2 * edge) - edge) / across;
    float2 at = e < .5 ? float2(r5 * W, -size) : e < 1.5 ? float2(r5 * W, H + size) : e < 2.5 ? float2(-size, r5 * H) :
                e < 3.5 ? float2(W + size, r5 * H) : e < 4.5 ? float2(W, H) * .5 : e < 5.5 ? float2(r5 * W, H * .5) : float2(r5 * W, r6 * H);
    if (rich && born.x > .5) {
        float2 m;
        if (!OnMask(n, m)) return o;
        at = m * float2(W, H);
    }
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
    if (rich) {
        // A whirl turns it about its centre, the more slowly the farther out it is.
        if (swirl.x != 0) {
            float2 d = pos - swirl.yz;
            float s, c;
            sincos(swirl.x * age / (1 + dot(d, d) * swirl.w), s, c);
            pos = swirl.yz + float2(c * d.x - s * d.y, s * d.x + c * d.y);
        }
        // Eddies carry it by as much more as they pull where it is now than where it was born, when it was: nothing at
        // its birth. Its age in time is its age at its pace, undone.
        if (flow.x != 0) pos += flow.x * pace * (Eddies(pos * flow.y, flow.w) - Eddies(at * flow.y, flow.w - age / pace * flow.z));
    }
    if (round) {
        float way = across + 2 * edge, along = (e < 1.5 ? pos.x : pos.y) + edge;
        along -= floor(along / way) * way + edge;
        if (e < 1.5) pos.x = along;
        else pos.y = along;
    }
    float alpha = rich ? now.y : lerp(1, look.z, f);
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
    float4 c = rich ? LifeColorAt(f) : lerp(color, colorEnd, f);
    c.a *= alpha * maskRect.w;
    o.color = float4(c.rgb * c.a, c.a);
    o.soft = soft;
    return o;
}
V Vertex(uint corner : SV_VertexID, uint id : SV_InstanceID) { return Particle(corner, id, false, false); }
V Varied(uint corner : SV_VertexID, uint id : SV_InstanceID) { return Particle(corner, id, true, false); }
V Rich(uint corner : SV_VertexID, uint id : SV_InstanceID) { return Particle(corner, id, true, true); }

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

// What the renderer makes of an emission mask, `born.y` cells across and down over the box, before it draws particles
// born on it, each step a picture of floats drawn whole: each cell's brightness, the sixteen places over it averaged;
// each cell's with all those before it in its row; and, along one row, each row's with all those above it.
float4 Cover(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
float Cells(float4 p : SV_Position) : SV_Target {
    float sum = 0;
    [unroll] for (int i = 0; i < 16; ++i)
        sum += emitMask.SampleLevel(linearClamp, (floor(p.xy) + (float2(i & 3, i >> 2) + .5) / 4) / born.y * born.zw, pick.z).r;
    return sum / 16;
}
float Rows(float4 p : SV_Position) : SV_Target {
    int x = (int)p.x, y = (int)p.y;
    float sum = 0;
    [loop] for (int i = 0; i <= x; ++i) sum += emitCells.Load(int3(i, y, 0));
    return sum;
}
float Column(float4 p : SV_Position) : SV_Target {
    int x = (int)p.x, last = (int)born.y - 1;
    float sum = 0;
    [loop] for (int j = 0; j <= x; ++j) sum += emitRows.Load(int3(last, j, 0));
    return sum;
}
