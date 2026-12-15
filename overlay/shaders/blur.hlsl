// A theme's wallpaper blur on the graphics card, in the three steps common/include/animelogon/blur.h
// describes and does on the processor, so that both draw the same picture:
//   Box   - each cell the mean of the factor x factor pixels of the picture it covers;
//   Gauss - a Gaussian over the cells along one direction, edges held (run twice);
//   Up    - each window pixel bilinear between cell centres, held at the edges.
// Every pass draws a full-screen triangle into its own target, sized as that step's output. The
// picture may reach past the window on some sides (blur.h Reach): Up then takes the window's part.
// BoxShape and GaussShape do the same to the fourth channel too, where the shape of a layer cut out of
// the wallpaper lies (video.hlsl WithShape), so that it is blurred as the picture is; UpShape then draws
// the wallpaper through it, premultiplied, to blend over the components under the layer. For a scene divided
// for the components between its layers the picture is the scene up to and with one of its pieces, the fourth
// channel what the piece covers, and UpPiece gives what makes that of the blurred scene without the piece.

cbuffer Blur : register(b0) {
    int2 size;       // the texels read: the picture (Box) or the cells (Gauss)
    int factor;      // Box: the cell size, in pixels
    float sigma;     // Gauss: the standard deviation, in cells
    int2 direction;  // Gauss: (1, 0) along the rows, (0, 1) along the columns
    float2 scale;    // Up: from picture pixels to the cells' UV, 1 / (factor * cells)
    float2 offset;   // Up: where the window starts in the picture, in pixels
    float2 unused;
    float4 of[2];    // UpCover: picks the channel that is the cover of the layer and those over it, in which picture
    float4 above[2];  // and the one of the next layer that is drawn over it; nothing for the topmost
};

Texture2D<float4> source : register(t0);
SamplerState linearClamp : register(s0);

float4 VS(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 Box(float4 pos : SV_Position) : SV_Target {
    int2 origin = int2(pos.xy) * factor;
    float3 sum = 0;
    float n = 0;
    [loop] for (int y = 0; y < factor; ++y) {
        [loop] for (int x = 0; x < factor; ++x) {
            int2 p = origin + int2(x, y);
            if (p.x < size.x && p.y < size.y) {
                sum += source.Load(int3(p, 0)).rgb;
                n += 1;
            }
        }
    }
    return float4(sum / max(n, 1), 1);
}

float4 Gauss(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    int radius = (int)ceil(3 * sigma);
    float3 sum = 0;
    float total = 0;
    [loop] for (int k = -radius; k <= radius; ++k) {
        float w = exp(-0.5 * k * k / (sigma * sigma));
        int2 q = clamp(p + direction * k, int2(0, 0), size - 1);
        sum += w * source.Load(int3(q, 0)).rgb;
        total += w;
    }
    return float4(sum / total, 1);
}

float4 Up(float4 pos : SV_Position) : SV_Target {
    return float4(source.Sample(linearClamp, (pos.xy + offset) * scale).rgb, 1);
}

float4 BoxShape(float4 pos : SV_Position) : SV_Target {
    int2 origin = int2(pos.xy) * factor;
    float4 sum = 0;
    float n = 0;
    [loop] for (int y = 0; y < factor; ++y) {
        [loop] for (int x = 0; x < factor; ++x) {
            int2 p = origin + int2(x, y);
            if (p.x < size.x && p.y < size.y) {
                sum += source.Load(int3(p, 0));
                n += 1;
            }
        }
    }
    return sum / max(n, 1);
}

float4 GaussShape(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    int radius = (int)ceil(3 * sigma);
    float4 sum = 0;
    float total = 0;
    [loop] for (int k = -radius; k <= radius; ++k) {
        float w = exp(-0.5 * k * k / (sigma * sigma));
        sum += w * source.Load(int3(clamp(p + direction * k, int2(0, 0), size - 1), 0));
        total += w;
    }
    return sum / total;
}

float4 UpShape(float4 pos : SV_Position) : SV_Target {
    float4 c = source.Sample(linearClamp, (pos.xy + offset) * scale);
    return float4(c.rgb * c.a, c.a);
}

Texture2D<float4> cover[2] : register(t2);  // the cells of a plugin's cover, blurred as the picture is

// The wallpaper through one layer of a plugin's cover, premultiplied. The channels hold a layer and those over it
// together; blurred so, what is left of one once those over it are drawn is as in video.hlsl ThroughCover.
float4 UpCover(float4 pos : SV_Position) : SV_Target {
    float2 uv = (pos.xy + offset) * scale;
    float4 c = cover[0].Sample(linearClamp, uv), more = cover[1].Sample(linearClamp, uv);
    float over = dot(c, above[0]) + dot(more, above[1]);
    float s = saturate((dot(c, of[0]) + dot(more, of[1]) - over) / max(1 - over, 1 / 255.));
    return float4(source.Sample(linearClamp, uv).rgb * s, s);
}

Texture2D<float4> before : register(t1);  // Up for a piece: the cells of the scene up to it

// The light and the cover of a piece, blurred. Blurring the two by themselves and laying them over the blurred
// rest is not the blurred scene where the piece ends: the light is whatever makes it that.
float4 UpPiece(float4 pos : SV_Position) : SV_Target {
    float2 uv = (pos.xy + offset) * scale;
    float4 now = source.Sample(linearClamp, uv);
    float3 was = before.Sample(linearClamp, uv).rgb;
    // Light takes nothing away: where the scene got darker the piece covers at least as much as that takes.
    float3 left = (now.rgb + 1 / 255.) / max(was, 1 / 255.);
    float cover = max(now.a, 1 - saturate(min(left.r, min(left.g, left.b))));
    return float4(saturate(now.rgb - (1 - cover) * was), cover);
}
