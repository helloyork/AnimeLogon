// The blend modes that need what is below a node, by their numbers in scenegraph::Blend. The formulas are Photoshop's, on
// colours as they are stored (sRGB, not made linear), as everything else in a scene is blended.
static const int kDarken = 4, kColorBurn = 5, kLinearBurn = 6, kLighten = 7, kColorDodge = 8, kOverlay = 9, kSoftLight = 10, kHardLight = 11,
                 kVividLight = 12, kLinearLight = 13, kDifference = 14, kExclusion = 15, kHue = 16, kSaturation = 17, kColor = 18, kLuminosity = 19;
static const float3 kLight = float3(.3, .59, .11);  // how bright each colour is, as Photoshop weighs them

float3 Screen(float3 b, float3 s) { return b + s - b * s; }
float3 HardLight(float3 b, float3 s) { return s <= .5 ? 2 * b * s : Screen(b, 2 * s - 1); }
float3 SoftLight(float3 b, float3 s) {
    float3 d = b <= .25 ? ((16 * b - 12) * b + 4) * b : sqrt(b);
    return s <= .5 ? b - (1 - 2 * s) * b * (1 - b) : b + (2 * s - 1) * (d - b);
}
// `amount` is how strongly each colour is dodged or burnt, 0 to 1.
float3 Dodge(float3 b, float3 amount) { return b <= 0 ? 0 : saturate(b / max(1 - amount, 1e-6)); }
float3 Burn(float3 b, float3 amount) { return b >= 1 ? 1 : saturate(1 - (1 - b) / max(1 - amount, 1e-6)); }

float Bright(float3 c) { return dot(c, kLight); }
float Spread(float3 c) { return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b)); }
// `c` as bright as `l`, its colours brought back between 0 and 1 without changing that.
float3 AsBright(float3 c, float l) {
    c += l - Bright(c);
    float low = min(c.r, min(c.g, c.b)), high = max(c.r, max(c.g, c.b));
    if (low < 0) c = l + (c - l) * l / max(l - low, 1e-6);
    if (high > 1) c = l + (c - l) * (1 - l) / max(high - l, 1e-6);
    return c;
}
// `c` as saturated as `s`.
float3 AsSaturated(float3 c, float s) {
    return (c - min(c.r, min(c.g, c.b))) * s / max(Spread(c), 1e-6);
}

// A colour `s` that covers all of a colour `b`.
float3 Mixed(int mode, float3 b, float3 s) {
    switch (mode) {
    case kDarken: return min(b, s);
    case kLinearBurn: return max(b + s - 1, 0);
    case kLighten: return max(b, s);
    case kOverlay: return HardLight(s, b);
    case kSoftLight: return SoftLight(b, s);
    case kHardLight: return HardLight(b, s);
    // White and black themselves come out so whatever is below, black and white too.
    case kVividLight: return s <= 1e-4 ? 0 : s >= 1 - 1e-4 ? 1 : s <= .5 ? Burn(b, 1 - 2 * s) : Dodge(b, 2 * s - 1);
    case kLinearLight: return saturate(b + 2 * s - 1);
    case kExclusion: return b + s - 2 * b * s;
    case kHue: return AsBright(AsSaturated(s, Spread(b)), Bright(b));
    case kSaturation: return AsBright(AsSaturated(b, Spread(s)), Bright(b));
    case kColor: return AsBright(s, Bright(b));
    case kLuminosity: return AsBright(b, Bright(s));
    default: return s;
    }
}
// What a premultiplied colour makes of an opaque one. Transparency has the mode's colour show less, except in three modes
// where, as in Photoshop, it makes the colour itself weaker: a dodge at half strength dodges by half as much. Light a
// layer shines past what it covers (a glow's) adds to what is there.
float3 Over(int mode, float3 b, float4 c) {
    if (mode == kColorDodge) return Dodge(b, saturate(c.rgb));
    if (mode == kColorBurn) return Burn(b, saturate(c.a - c.rgb));
    if (mode == kDifference) return abs(b - saturate(c.rgb));
    float3 s = c.a > 0 ? saturate(c.rgb / c.a) : 0;
    return saturate(lerp(b, Mixed(mode, b, s), saturate(c.a)) + max(c.rgb - c.a, 0));
}
