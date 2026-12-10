// What an area becomes when it is cut out (animelogon/paint.h): the layer, and the picture behind it.
//
// Behind it the colours round the hole flow in, from coarse to fine. That alone is a smear; so each place also
// takes the fine detail of the place as far outside the hole's edge as it is inside: grain, leaves and
// strokes of paint go on, and at the edge itself nothing jumps. It is meant for what a layer that moves
// a little uncovers, which is a strip along the edge.
#include <array>
#include <limits>

#include "paint_internal.h"

namespace animelogon::paint {
namespace {

// B, G, R and how much they count, of a picture at half its size; the colours times that.
struct Half {
    int w = 0, h = 0;
    std::vector<std::array<float, 4>> at;
    Half(int width, int height) : w(width), h(height), at((size_t)width * height) {}
};

// The colours at a place between the cells' middles, x and y in cells.
std::array<float, 4> Between(const Half &from, float x, float y) {
    x = std::clamp(x, 0.0f, (float)(from.w - 1));
    y = std::clamp(y, 0.0f, (float)(from.h - 1));
    const int x0 = (int)x, y0 = (int)y, x1 = std::min(x0 + 1, from.w - 1), y1 = std::min(y0 + 1, from.h - 1);
    const float fx = x - (float)x0, fy = y - (float)y0;
    const auto &a = from.at[(size_t)y0 * from.w + x0], &b = from.at[(size_t)y0 * from.w + x1], &c = from.at[(size_t)y1 * from.w + x0], &d = from.at[(size_t)y1 * from.w + x1];
    std::array<float, 4> r;
    for (int i = 0; i < 4; ++i) r[i] = (a[i] * (1 - fx) + b[i] * fx) * (1 - fy) + (c[i] * (1 - fx) + d[i] * fx) * fy;
    return r;
}

// Colours for the cells that have none, or not their full weight, out of those round them: the means of ever larger
// squares, each place taking the smallest that has enough. Every weight is 1 afterwards.
void Flow(Half *first, int threads) {
    std::vector<Half> levels;
    levels.push_back(std::move(*first));
    while (std::max(levels.back().w, levels.back().h) > 1) {
        const Half &from = levels.back();
        Half to((from.w + 1) / 2, (from.h + 1) / 2);
        Share(threads, to.h, 32, [&](int top, int bottom) {
            for (int y = top; y < bottom; ++y)
                for (int x = 0; x < to.w; ++x) {
                    std::array<float, 4> sum{};
                    for (int j = 2 * y; j < std::min(from.h, 2 * y + 2); ++j)
                        for (int i = 2 * x; i < std::min(from.w, 2 * x + 2); ++i)
                            for (int c = 0; c < 4; ++c) sum[c] += from.at[(size_t)j * from.w + i][c];
                    // One cell of the four that is known is as good as four.
                    if (sum[3] > 1)
                        for (int c = 0; c < 3; ++c) sum[c] /= sum[3];
                    sum[3] = std::min(sum[3], 1.0f);
                    to.at[(size_t)y * to.w + x] = sum;
                }
        });
        levels.push_back(std::move(to));
    }
    std::array<float, 4> &last = levels.back().at[0];
    for (int c = 0; c < 3; ++c) last[c] = last[3] > 0 ? last[c] / last[3] : 0.5f;
    last[3] = 1;
    for (size_t k = levels.size() - 1; k--;) {
        Half &to = levels[k];
        const Half &from = levels[k + 1];
        Share(threads, to.h, 32, [&](int top, int bottom) {
            for (int y = top; y < bottom; ++y)
                for (int x = 0; x < to.w; ++x) {
                    std::array<float, 4> &p = to.at[(size_t)y * to.w + x];
                    if (p[3] >= 1) continue;
                    const std::array<float, 4> up = Between(from, ((float)x + 0.5f) / 2 - 0.5f, ((float)y + 0.5f) / 2 - 0.5f);
                    for (int c = 0; c < 3; ++c) p[c] += up[c] * (1 - p[3]);
                    p[3] = 1;
                }
        });
    }
    *first = std::move(levels[0]);
}

// Each cell the mean of those up to `radius` away, three times over, which is close to a bell curve.
void Blur(Half *cells, int radius, int threads) {
    const auto mean = [radius](const std::array<float, 4> *from, std::array<float, 4> *to, int n) {
        double sum[4] = {};
        const auto at = [&](int i) -> const std::array<float, 4> & { return from[std::clamp(i, 0, n - 1)]; };
        for (int i = -radius; i <= radius; ++i)
            for (int c = 0; c < 4; ++c) sum[c] += at(i)[c];
        for (int i = 0; i < n; ++i) {
            for (int c = 0; c < 4; ++c) to[i][c] = (float)(sum[c] / (2 * radius + 1));
            for (int c = 0; c < 4; ++c) sum[c] += (double)at(i + radius + 1)[c] - at(i - radius)[c];
        }
    };
    const int w = cells->w, h = cells->h;
    Share(threads, h, 32, [&](int top, int bottom) {
        std::vector<std::array<float, 4>> a((size_t)w), b((size_t)w);
        for (int y = top; y < bottom; ++y) {
            std::array<float, 4> *row = &cells->at[(size_t)y * w];
            mean(row, a.data(), w);
            mean(a.data(), b.data(), w);
            mean(b.data(), row, w);
        }
    });
    Share(threads, w, 32, [&](int left, int right) {
        std::vector<std::array<float, 4>> a((size_t)h), b((size_t)h);
        for (int x = left; x < right; ++x) {
            for (int y = 0; y < h; ++y) a[(size_t)y] = cells->at[(size_t)y * w + x];
            mean(a.data(), b.data(), h);
            mean(b.data(), a.data(), h);
            mean(a.data(), b.data(), h);
            for (int y = 0; y < h; ++y) cells->at[(size_t)y * w + x] = b[(size_t)y];
        }
    });
}

// For every pixel of `box` in the hole, the nearest one that is not (-1, -1 where there is none): first up and down each
// column, then along the rows, where each column's answer is a parabola and the lowest counts.
struct Nearest {
    RECT box;
    int w;
    std::vector<std::pair<int, int>> at;
    Nearest(const std::vector<uint8_t> &hole, int width, const RECT &r, int threads) : box(r), w(r.right - r.left), at((size_t)w * (r.bottom - r.top), {-1, -1}) {
        const int h = box.bottom - box.top;
        std::vector<int> column((size_t)w * h, -1);
        const auto in = [&](int x, int y) { return hole[(size_t)(box.top + y) * width + box.left + x] != 0; };
        Share(threads, w, 64, [&](int left, int right) {
            for (int x = left; x < right; ++x) {
                int last = -1;
                for (int y = 0; y < h; ++y) {
                    if (!in(x, y)) last = y;
                    column[(size_t)y * w + x] = last;
                }
                last = -1;
                for (int y = h; y--;) {
                    if (!in(x, y)) last = y;
                    int &c = column[(size_t)y * w + x];
                    if (last >= 0 && (c < 0 || last - y < y - c)) c = last;
                }
            }
        });
        Share(threads, h, 16, [&](int top, int bottom) {
            std::vector<int> lowest((size_t)w);
            std::vector<double> from((size_t)w + 1);
            for (int y = top; y < bottom; ++y) {
                const int *c = &column[(size_t)y * w];
                const auto deep = [&](int x) { return (double)(c[x] - y) * (c[x] - y) + (double)x * x; };
                int n = 0;
                for (int x = 0; x < w; ++x) {
                    if (c[x] < 0) continue;
                    double begin = -std::numeric_limits<double>::max();
                    while (n) {
                        const int p = lowest[(size_t)n - 1];
                        begin = (deep(x) - deep(p)) / (2.0 * (x - p));
                        if (begin > from[(size_t)n - 1]) break;
                        --n;
                        begin = -std::numeric_limits<double>::max();
                    }
                    lowest[(size_t)n] = x;
                    from[(size_t)n++] = begin;
                }
                if (!n) continue;
                for (int x = 0, k = 0; x < w; ++x) {
                    while (k + 1 < n && from[(size_t)k + 1] < x) ++k;
                    at[(size_t)y * w + x] = {box.left + lowest[(size_t)k], box.top + c[lowest[(size_t)k]]};
                }
            }
        });
    }
};

scenedraft::Pixels Sized(const scenedraft::Pixels &mask, int w, int h, int threads) {
    if (mask.width == w && mask.height == h) return mask;
    scenedraft::Pixels out{scenedraft::Format::Mask, w, h, std::vector<uint8_t>((size_t)w * h)};
    Share(threads, h, 32, [&](int top, int bottom) {
        for (int y = top; y < bottom; ++y) {
            const double v = std::clamp((y + 0.5) * mask.height / h - 0.5, 0.0, mask.height - 1.0);
            const int v0 = (int)v, v1 = std::min(v0 + 1, mask.height - 1);
            for (int x = 0; x < w; ++x) {
                const double u = std::clamp((x + 0.5) * mask.width / w - 0.5, 0.0, mask.width - 1.0);
                const int u0 = (int)u, u1 = std::min(u0 + 1, mask.width - 1);
                const auto at = [&](int px, int py) { return (double)mask.bytes[(size_t)py * mask.width + px]; };
                const double upper = at(u0, v0) + (at(u1, v0) - at(u0, v0)) * (u - u0), lower = at(u0, v1) + (at(u1, v1) - at(u0, v1)) * (u - u0);
                out.bytes[(size_t)y * w + x] = (uint8_t)(upper + (lower - upper) * (v - v0) + 0.5);
            }
        }
    });
    return out;
}

// The picture at half its size, each pixel counting as `weight` says, from 0 to 1.
template <typename F>
Half Halved(const scenedraft::Pixels &p, int threads, const F &weight) {
    Half out((p.width + 1) / 2, (p.height + 1) / 2);
    Share(threads, out.h, 32, [&](int top, int bottom) {
        for (int y = top; y < bottom; ++y)
            for (int x = 0; x < out.w; ++x) {
                std::array<float, 4> sum{};
                for (int j = 2 * y; j < std::min(p.height, 2 * y + 2); ++j)
                    for (int i = 2 * x; i < std::min(p.width, 2 * x + 2); ++i) {
                        const size_t at = (size_t)j * p.width + i;
                        const float a = p.bytes[at * 4 + 3] < kSeen ? 0.0f : weight(at);
                        for (int c = 0; c < 3; ++c) sum[c] += a * p.bytes[at * 4 + c];
                        sum[3] += a;
                    }
                if (sum[3] > 1)
                    for (int c = 0; c < 3; ++c) sum[c] /= sum[3];
                sum[3] = std::min(sum[3], 1.0f);
                out.at[(size_t)y * out.w + x] = sum;
            }
    });
    return out;
}
std::array<float, 4> At(const Half &cells, int x, int y) { return Between(cells, ((float)x + 0.5f) / 2 - 0.5f, ((float)y + 0.5f) / 2 - 0.5f); }
// The layer going on past the sides of the picture that cut it off, mirrored there.
void GoOn(const scenedraft::Pixels &picture, double beyond, CutOut *out) {
    const int w = picture.width, h = picture.height, reach = (int)std::lround(beyond * std::max(w, h));
    const RECT r = out->area;
    const auto cutOff = [&](int x, int y, int dx, int dy) {
        for (; x < w && y < h; x += dx, y += dy)
            if (picture.bytes[((size_t)y * w + x) * 4 + 3] < 255) return false;
        return true;
    };
    const auto more = [&](bool reached, int size) { return reached ? std::clamp(reach, 0, std::min(size, (scenedraft::kMaxSide - size) / 2)) : 0; };
    const int across = out->layer.width, down = out->layer.height;
    const int left = more(r.left == 0 && cutOff(0, 0, 0, 1), across), right = more(r.right == w && cutOff(w - 1, 0, 0, 1), across);
    const int top = more(r.top == 0 && cutOff(0, 0, 1, 0), down), bottom = more(r.bottom == h && cutOff(0, h - 1, 1, 0), down);
    if (!left && !right && !top && !bottom) return;
    const auto mirrored = [](int at, int size) { return at < 0 ? -1 - at : at >= size ? 2 * size - 1 - at : at; };
    scenedraft::Pixels larger{scenedraft::Format::Color, left + across + right, top + down + bottom, {}};
    larger.bytes.resize((size_t)larger.width * larger.height * 4);
    for (int y = 0; y < larger.height; ++y) {
        const uint8_t *from = &out->layer.bytes[(size_t)mirrored(y - top, down) * across * 4];
        uint8_t *to = &larger.bytes[(size_t)y * larger.width * 4];
        for (int x = 0; x < left; ++x) std::copy_n(from + (size_t)mirrored(x - left, across) * 4, 4, to + (size_t)x * 4);
        std::copy_n(from, (size_t)across * 4, to + (size_t)left * 4);
        for (int x = 0; x < right; ++x) std::copy_n(from + (size_t)mirrored(across + x, across) * 4, 4, to + (size_t)(left + across + x) * 4);
    }
    out->layer = std::move(larger);
    out->area = {r.left - left, r.top - top, r.right + right, r.bottom + bottom};
}
uint8_t Byte(float v) { return (uint8_t)(std::clamp(v, 0.0f, 255.0f) + 0.5f); }

}  // namespace

bool Cut(const scenedraft::Pixels &picture, const scenedraft::Pixels &mask, const CutOptions &options, CutOut *out, int threads) {
    if (!out || picture.format != scenedraft::Format::Color || !scenedraft::Valid(picture) || !IsMask(&mask)) return false;
    const int w = picture.width, h = picture.height;
    const scenedraft::Pixels area = Sized(mask, w, h, threads);
    const double grow = std::isfinite(options.grow) ? std::clamp(options.grow, 0.0, 0.1) * w : 0;

    // --- behind
    constexpr uint8_t kTouched = 5;  // from here on a pixel has some of the cut-out in it
    scenedraft::Pixels grown{scenedraft::Format::Mask, w, h, std::vector<uint8_t>(area.bytes.size())};
    RECT hole{};
    for (int y = 0; y < h; ++y) {
        int left = w, right = 0;
        for (int x = 0; x < w; ++x)
            if (area.bytes[(size_t)y * w + x] >= kTouched) grown.bytes[(size_t)y * w + x] = 255, left = std::min(left, x), right = x + 1;
        if (left < right) hole = Joined(hole, {left, y, right, y + 1});
    }
    if (Empty(hole)) return false;
    const int reach = (int)std::ceil(grow) + 1;
    Grow(&grown, reach, threads);
    const RECT round{std::max<LONG>(0, hole.left - reach - 2), std::max<LONG>(0, hole.top - reach - 2), std::min<LONG>(w, hole.right + reach + 2), std::min<LONG>(h, hole.bottom + reach + 2)};

    // A crumb shut in by the area is mostly of what was cut out: left, it would stand there alone, and the filling
    // would take its colour.
    FillHoles(&grown, (size_t)std::max(1, w / 100) * std::max(1, w / 100));
    const std::vector<uint8_t> &in = grown.bytes;
    Half flowed = Halved(picture, threads, [&](size_t at) { return in[at] ? 0.0f : 1.0f; });
    Flow(&flowed, threads);
    // Without detail finer than some pixels, everywhere: what the detail is measured against.
    Half broad = flowed;
    Blur(&broad, std::max(1, w / 900), threads);
    // How strong the detail is round each place. A bubble or a single line stands out from that; drawn out along the
    // hole's edge it would catch the eye, so no more than is usual there is taken over.
    Half grain(broad.w, broad.h);
    Share(threads, grain.h, 32, [&](int top, int bottom) {
        for (int y = top; y < bottom; ++y)
            for (int x = 0; x < grain.w; ++x) {
                const size_t at = (size_t)(2 * y) * w + 2 * x;
                if (in[at] || picture.bytes[at * 4 + 3] < kSeen) continue;
                const std::array<float, 4> there = At(broad, 2 * x, 2 * y);
                std::array<float, 4> &to = grain.at[(size_t)y * grain.w + x];
                for (int c = 0; c < 3; ++c) to[c] = std::abs(picture.bytes[at * 4 + c] - there[c]);
                to[3] = 1;
            }
    });
    Blur(&grain, std::max(2, w / 400), threads);
    // Detail is not taken from the gaps between strands, which are too narrow to hold any of their own.
    scenedraft::Pixels closed = grown;
    const int gap = std::min(96, w / 100);
    Grow(&closed, gap, threads);
    Shrink(&closed, gap, threads);
    const Nearest nearest(closed.bytes, w, round, threads);
    // The way to the edge, evened out: where two parts of it are equally near the detail would break off otherwise.
    Half ways((round.right - round.left + 1) / 2, (round.bottom - round.top + 1) / 2);
    Share(threads, ways.h, 32, [&](int top, int bottom) {
        for (int y = top; y < bottom; ++y)
            for (int x = 0; x < ways.w; ++x) {
                const int px = round.left + 2 * x, py = round.top + 2 * y;
                const auto [nx, ny] = nearest.at[(size_t)(2 * y) * nearest.w + 2 * x];
                if (nx >= 0 && closed.bytes[(size_t)py * w + px]) ways.at[(size_t)y * ways.w + x] = {(float)(nx - px), (float)(ny - py), 0, 1};
            }
    });
    Blur(&ways, std::max(1, w / 1000), threads);
    scenedraft::Pixels rim = grown;
    Feather(&rim, 3, threads);
    out->behind = picture;
    const float strip = std::max(16.0f, 0.05f * (float)w);
    Share(threads, round.bottom - round.top, 16, [&](int top, int bottom) {
        for (int y = round.top + top; y < round.top + bottom; ++y)
            for (int x = round.left; x < round.right; ++x) {
                const size_t at = (size_t)y * w + x;
                if (!in[at]) continue;
                const auto [nx, ny] = nearest.at[(size_t)(y - round.top) * nearest.w + (x - round.left)];
                std::array<float, 4> color = At(broad, x, y);
                if (nx >= 0) {
                    float dx = (float)(nx - x), dy = (float)(ny - y);
                    const float deep = std::sqrt(dx * dx + dy * dy);
                    const std::array<float, 4> way = At(ways, x - round.left, y - round.top);
                    if (way[3] > 0.01f) {
                        const float even = std::min(1.0f, deep / 16);
                        dx += (way[0] / way[3] - dx) * even;
                        dy += (way[1] / way[3] - dy) * even;
                    }
                    // As far outside as this is inside, or nearer where the hole goes on there.
                    for (int part = 8; part > 4 && deep < strip; --part) {
                        const int mx = x + (int)std::lround(dx * (float)part / 4), my = y + (int)std::lround(dy * (float)part / 4);
                        if (mx < 0 || mx >= w || my < 0 || my >= h) continue;
                        const size_t m = (size_t)my * w + mx;
                        if (closed.bytes[m] || picture.bytes[m * 4 + 3] < kSeen) continue;
                        const std::array<float, 4> there = At(broad, mx, my);
                        const std::array<float, 4> usual = At(grain, mx, my);
                        const float share = 1 - Smooth(deep / strip);
                        for (int c = 0; c < 3; ++c) {
                            const float most = 2 + (usual[3] > 0.01f ? 2.5f * usual[c] / usual[3] : 0);
                            // At the very edge all of it, so that nothing jumps there.
                            const float detail = picture.bytes[m * 4 + c] - there[c], held = std::clamp(detail, -most, most);
                            color[c] += share * (detail + (held - detail) * std::min(1.0f, deep / 12));
                        }
                        break;
                    }
                }
                // The first pixels go over from what was there.
                const float own = std::min(1.0f, 2 - (float)rim.bytes[at] * (2 / 255.0f));
                for (int c = 0; c < 3; ++c) out->behind.bytes[at * 4 + c] = Byte(color[c] + own * (picture.bytes[at * 4 + c] - color[c]));
            }
    });

    // --- the layer: the picture's own colours, and as much of each pixel as the area has of it, wherever the area's
    // edge is soft over some pixels, as a brush leaves it. Over the picture it gives the picture back, to the byte;
    // over what is filled behind it, it mixes with that only as far as the area says.
    //
    // An outline a click picked is hard, though: the area goes from nothing to all within a pixel or two, and the
    // pixels on it mix the figure with what was behind it, at full strength. In front of a component they would
    // show as a rim of the old background's colour. So there, and only as far as the edge is that narrow, the
    // shape is drawn in a little and what was behind is taken out of the colour again.
    const double drawIn = std::isfinite(options.drawIn) ? std::clamp(options.drawIn, 0.0, 64.0) : 0;
    // How narrow the edge is at each pixel, 0 to 1: the largest step to a neighbour, a whole step being 1, makes it
    // narrow from a third of the way (an edge three pixels wide), not at all below a fifth (five).
    std::vector<float> narrow((size_t)w * h);
    Share(threads, h, 32, [&](int top, int bottom) {
        for (int y = top; y < bottom; ++y)
            for (int x = 0; x < w; ++x) {
                const int v = area.bytes[(size_t)y * w + x];
                int step = 0;
                if (x > 0) step = std::max(step, std::abs(v - area.bytes[(size_t)y * w + x - 1]));
                if (x + 1 < w) step = std::max(step, std::abs(v - area.bytes[(size_t)y * w + x + 1]));
                if (y > 0) step = std::max(step, std::abs(v - area.bytes[(size_t)(y - 1) * w + x]));
                if (y + 1 < h) step = std::max(step, std::abs(v - area.bytes[(size_t)(y + 1) * w + x]));
                narrow[(size_t)y * w + x] = Smooth(std::clamp(((float)step / 255 - 0.2f) / (1 / 3.0f - 0.2f), 0.0f, 1.0f));
            }
    });
    scenedraft::Pixels shape = area;
    if (drawIn > 0) {
        Shrink(&shape, drawIn, threads);
        // Strands so thin that nothing would be left of them keep what the area has of them, faded a little.
        scenedraft::Pixels solid = area;
        Shrink(&solid, 3, threads);
        Grow(&solid, 4, threads);
        const float fade = (float)std::min(0.5, 0.35 * drawIn) * 255;
        for (size_t i = 0; i < shape.bytes.size(); ++i) {
            const float faded = ((float)area.bytes[i] - fade) * 255 / (255 - fade);
            shape.bytes[i] = std::max(shape.bytes[i], std::min(Byte(faded), (uint8_t)(255 - solid.bytes[i])));
        }
        for (size_t i = 0; i < shape.bytes.size(); ++i) shape.bytes[i] = Byte(area.bytes[i] + narrow[i] * ((float)shape.bytes[i] - area.bytes[i]));
    }
    // What the figure's own colour is near each place, from the pixels that are wholly of it.
    Half front = Halved(picture, threads, [&](size_t at) { const float a = area.bytes[at] / 255.0f; return a * a * a * a; });
    Flow(&front, threads);
    RECT r{};
    for (int y = 0; y < h; ++y) {
        int left = w, right = 0;
        for (int x = 0; x < w; ++x)
            if (area.bytes[(size_t)y * w + x] && shape.bytes[(size_t)y * w + x]) left = std::min(left, x), right = x + 1;
        if (left < right) r = Joined(r, {left, y, right, y + 1});
    }
    if (Empty(r)) return false;
    out->area = r;
    out->layer = {scenedraft::Format::Color, (int)(r.right - r.left), (int)(r.bottom - r.top), {}};
    out->layer.bytes.resize((size_t)out->layer.width * out->layer.height * 4);
    Share(threads, out->layer.height, 16, [&](int top, int bottom) {
        for (int y = top; y < bottom; ++y)
            for (int x = 0; x < out->layer.width; ++x) {
                const size_t from = (size_t)(r.top + y) * w + r.left + x;
                uint8_t *to = &out->layer.bytes[((size_t)y * out->layer.width + x) * 4];
                const uint8_t *p = &picture.bytes[from * 4];
                const float a = area.bytes[from] / 255.0f, n = narrow[from];
                if (a >= 1 || n <= 0) {
                    std::copy_n(p, 3, to);
                } else {
                    // The colour that, mixed with what was behind by the area's share, gives the pixel; held near the
                    // figure's own where the area has little of it.
                    const std::array<float, 4> own = At(front, r.left + x, r.top + y), behind = At(flowed, r.left + x, r.top + y);
                    for (int c = 0; c < 3; ++c) {
                        const float clean = own[c] + a * (p[c] - a * own[c] - (1 - a) * behind[c]);
                        to[c] = Byte(p[c] + n * (clean - p[c]));
                    }
                }
                to[3] = (uint8_t)((shape.bytes[from] * p[3] + 127) / 255);
            }
    });
    GoOn(picture, std::isfinite(options.beyond) ? std::clamp(options.beyond, 0.0, 0.25) : 0, out);
    return true;
}

}  // namespace animelogon::paint
