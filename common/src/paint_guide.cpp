// The picture made ready for the tools (animelogon/paint.h): at the mask's size, and at half of it, a
// quarter and so on; and its colours as the tools compare them.
#include "paint_internal.h"

namespace animelogon::paint {
namespace {

// Which source pixels a destination pixel is made of, along one axis, and how much of each. Going down in
// size they are those it covers, going up the two it lies between.
struct Piece {
    int first = 0, count = 0;
    size_t at = 0;
};
struct Axis {
    std::vector<Piece> pieces;
    std::vector<float> weights;
    Axis(int from, int to) {
        const double scale = (double)from / to, half = std::max(1.0, scale);
        for (int i = 0; i < to; ++i) {
            const double middle = (i + 0.5) * scale - 0.5;
            Piece p{std::max(0, (int)std::ceil(middle - half)), 0, weights.size()};
            double total = 0;
            for (int s = p.first; s <= std::min(from - 1, (int)std::floor(middle + half)); ++s) {
                const double w = std::max(1e-6, 1 - std::abs(s - middle) / half);
                weights.push_back((float)w);
                total += w;
                ++p.count;
            }
            for (size_t k = p.at; k < weights.size(); ++k) weights[k] = (float)(weights[k] / total);
            pieces.push_back(p);
        }
    }
};

void Resize(const scenedraft::Pixels &from, int w, int h, std::vector<uint8_t> *out, int threads) {
    const Axis across(from.width, w), down(from.height, h);
    out->resize((size_t)w * h * 4);
    Share(threads, h, 16, [&](int top, int bottom) {
        for (int y = top; y < bottom; ++y) {
            const Piece &py = down.pieces[(size_t)y];
            for (int x = 0; x < w; ++x) {
                const Piece &px = across.pieces[(size_t)x];
                float sum[4] = {};
                for (int j = 0; j < py.count; ++j) {
                    const uint8_t *s = from.bytes.data() + ((size_t)(py.first + j) * from.width + px.first) * 4;
                    for (int i = 0; i < px.count; ++i, s += 4) {
                        const float a = down.weights[py.at + j] * across.weights[px.at + i] * s[3];
                        for (int c = 0; c < 3; ++c) sum[c] += a * s[c];
                        sum[3] += a;
                    }
                }
                uint8_t *to = out->data() + ((size_t)y * w + x) * 4;
                for (int c = 0; c < 3; ++c) to[c] = sum[3] > 0 ? (uint8_t)std::min(255.0f, sum[c] / sum[3] + 0.5f) : 0;
                to[3] = (uint8_t)std::min(255.0f, sum[3] + 0.5f);
            }
        }
    });
}

Guide::Level Halved(const Guide::Level &from, int threads) {
    Guide::Level to;
    to.width = (from.width + 1) / 2;
    to.height = (from.height + 1) / 2;
    to.own.resize((size_t)to.width * to.height * 4);
    Share(threads, to.height, 64, [&](int top, int bottom) {
        for (int y = top; y < bottom; ++y) {
            const uint8_t *a = from.Row(2 * y), *b = from.Row(std::min(2 * y + 1, from.height - 1));
            uint8_t *out = to.own.data() + (size_t)y * to.width * 4;
            for (int x = 0; x < to.width; ++x, out += 4) {
                const int l = 8 * x, r = 4 * std::min(2 * x + 1, from.width - 1);
                const uint8_t *four[4] = {a + l, a + r, b + l, b + r};
                const int alpha = four[0][3] + four[1][3] + four[2][3] + four[3][3];
                if (alpha == 4 * 255) {
                    for (int c = 0; c < 3; ++c) out[c] = (uint8_t)((four[0][c] + four[1][c] + four[2][c] + four[3][c] + 2) >> 2);
                } else if (alpha) {
                    for (int c = 0; c < 3; ++c)
                        out[c] = (uint8_t)((four[0][c] * four[0][3] + four[1][c] * four[1][3] + four[2][c] * four[2][3] + four[3][c] * four[3][3] + alpha / 2) / alpha);
                }
                out[3] = (uint8_t)((alpha + 2) >> 2);
            }
        }
    });
    return to;
}

struct Tables {
    float linear[256];
    float root[4097];  // the cube root of i / 4096
    Tables() {
        for (int i = 0; i < 256; ++i) {
            const double v = i / 255.0;
            linear[i] = (float)(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
        }
        for (int i = 0; i <= 4096; ++i) root[i] = (float)std::cbrt(i / 4096.0);
    }
    float Root(float v) const {
        const float at = std::clamp(v, 0.0f, 1.0f) * 4096.0f;
        const int i = std::min((int)at, 4095);
        return root[i] + (root[i + 1] - root[i]) * (at - (float)i);
    }
};

}  // namespace

Color ColorOf(const uint8_t *bgra) {
    static const Tables t;
    const float r = t.linear[bgra[2]], g = t.linear[bgra[1]], b = t.linear[bgra[0]];
    // A little light everywhere: in the darkest shades the eye, and a JPEG, tell less apart than the root does.
    constexpr float kFloor = 0.002f;
    const float l = t.Root(0.4122215f * r + 0.5363325f * g + 0.0514460f * b + kFloor);
    const float m = t.Root(0.2119035f * r + 0.6806996f * g + 0.1073970f * b + kFloor);
    const float s = t.Root(0.0883025f * r + 0.2817188f * g + 0.6299787f * b + kFloor);
    return {100 * (0.2104543f * l + 0.7936178f * m - 0.0040721f * s), 100 * (1.9779985f * l - 2.4285922f * m + 0.4505937f * s),
            100 * (0.0259040f * l + 0.7827718f * m - 0.8086758f * s)};
}

GuideRef MakeGuide(const scenedraft::PixelsRef &picture, int maskWidth, int maskHeight, int threads) {
    if (!picture || picture->format != scenedraft::Format::Color || !scenedraft::Valid(*picture) || maskWidth < 1 || maskHeight < 1 ||
        maskWidth > scenedraft::kMaxSide || maskHeight > scenedraft::kMaxSide)
        return nullptr;
    auto g = std::make_shared<Guide>();
    Guide::Level first;
    first.width = maskWidth;
    first.height = maskHeight;
    if (picture->width == maskWidth && picture->height == maskHeight) {
        first.shared = picture;
    } else {
        Resize(*picture, maskWidth, maskHeight, &first.own, threads);
    }
    g->levels.push_back(std::move(first));
    while (std::max(g->levels.back().width, g->levels.back().height) > 64) g->levels.push_back(Halved(g->levels.back(), threads));
    return g;
}

}  // namespace animelogon::paint
