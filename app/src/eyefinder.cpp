#include "eyefinder.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace app::eyefinder {

namespace {

using project::Eye;
using animelogon::scenedraft::Format;
using animelogon::scenedraft::Pixels;

// The box is worked on at most this many pixels high: an eye of any size is found in about as many steps, and the
// lines of a large one are not led astray by the grain of its painting.
constexpr int kWork = 140;
// How much farther from the skin's colour than this a pixel is, it is not skin (in L*a*b*, a and b counting double).
constexpr double kFar = 20;
// Of the arches under the lashes nearly as good as the best, the deepest is the lower lid: what is over it is the eye's.
constexpr double kDeep = 0.7;
// A lash band about an eighth as thick as the eye is wide is likeliest; one far from that keeps this much of its due.
constexpr double kThin = 0.3;

// A picture of one value a pixel, `w` wide.
struct Map {
    int w = 0, h = 0;
    std::vector<double> v;
    Map() = default;
    Map(int width, int height, double fill = 0) : w(width), h(height), v((size_t)width * height, fill) {}
    double &at(int x, int y) { return v[(size_t)y * w + x]; }
    double at(int x, int y) const { return v[(size_t)y * w + x]; }
};

// sRGB to CIE L*a*b* (D65).
std::array<double, 3> Lab(double r, double g, double b) {
    const auto linear = [](double c) {
        c /= 255;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    const double R = linear(r), G = linear(g), B = linear(b);
    const double X = (0.4124564 * R + 0.3575761 * G + 0.1804375 * B) / 0.95047;
    const double Y = 0.2126729 * R + 0.7151522 * G + 0.0721750 * B;
    const double Z = (0.0193339 * R + 0.1191920 * G + 0.9503041 * B) / 1.08883;
    const auto f = [](double t) { return t > 0.008856 ? std::cbrt(t) : 7.787 * t + 16.0 / 116; };
    return {116 * f(Y) - 16, 500 * (f(X) - f(Y)), 200 * (f(Y) - f(Z))};
}

// The value `part` (0 to 1) of the way through what `values` hold, in order, between the two nearest.
double Percentile(std::vector<double> values, double part) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    const double at = part * (double)(values.size() - 1);
    const size_t i = (size_t)at;
    return i + 1 < values.size() ? values[i] + (values[i + 1] - values[i]) * (at - (double)i) : values[i];
}

// What every pixel of a mask has that its 3 x 3 neighbourhood (a cross, or the whole square) all have, then the same
// grown back: thin lines go, what is thicker stays as it was.
std::vector<uint8_t> Open(const std::vector<uint8_t> &in, int w, int h, bool square) {
    const auto pass = [&](const std::vector<uint8_t> &from, bool erode) {
        std::vector<uint8_t> out(from.size());
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                bool all = true, any = false;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (!square && dx && dy) continue;
                        const int X = x + dx, Y = y + dy;
                        // Past the edge counts as what is there, so the edge itself does not wear away.
                        const bool on = X < 0 || Y < 0 || X >= w || Y >= h ? from[(size_t)y * w + x] != 0 : from[(size_t)Y * w + X] != 0;
                        all = all && on;
                        any = any || on;
                    }
                out[(size_t)y * w + x] = erode ? all : any;
            }
        return out;
    };
    return pass(pass(in, true), false);
}

// The pieces of a mask, by 8-neighbourhood: a number for each pixel, 0 off the mask, the pieces numbered from 1 in the
// order their first pixel comes reading the rows.
int Pieces(const std::vector<uint8_t> &mask, int w, int h, std::vector<int> *label) {
    label->assign(mask.size(), 0);
    int n = 0;
    std::vector<int> stack;
    for (int start = 0; start < w * h; ++start) {
        if (!mask[start] || (*label)[start]) continue;
        (*label)[start] = ++n;
        stack.push_back(start);
        while (!stack.empty()) {
            const int p = stack.back();
            stack.pop_back();
            const int x = p % w, y = p / w;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int X = x + dx, Y = y + dy;
                    if (X < 0 || Y < 0 || X >= w || Y >= h) continue;
                    const int q = Y * w + X;
                    if (mask[q] && !(*label)[q]) (*label)[q] = n, stack.push_back(q);
                }
        }
    }
    return n;
}

// The best path y(x) across `score`'s columns: the greatest sum of the score along it, less `bend` for each row it
// moves between two columns, at most `step` rows at a time, and within lo[x] <= y < hi[x].
std::vector<int> Path(const Map &score, std::vector<int> lo, std::vector<int> hi, int step, double bend) {
    const int w = score.w, h = score.h;
    constexpr double kNone = -1e18;
    for (int x = 0; x < w; ++x) {
        lo[x] = std::clamp(lo[x], 0, h - 1);
        hi[x] = std::clamp(std::max(hi[x], lo[x] + 1), 1, h);
    }
    std::vector<double> was(h, kNone), now(h);
    std::vector<int> back((size_t)w * h, 0);
    for (int y = lo[0]; y < hi[0]; ++y) was[y] = score.at(0, y);
    for (int x = 1; x < w; ++x) {
        for (int y = 0; y < h; ++y) {
            double best = kNone;
            int from = y;
            for (int d = -step; d <= step; ++d) {
                const int p = y - d;
                if (p < 0 || p >= h || was[p] <= kNone) continue;
                const double v = was[p] - bend * std::abs(d);
                if (v > best) best = v, from = p;
            }
            now[y] = y >= lo[x] && y < hi[x] && best > kNone ? best + score.at(x, y) : kNone;
            back[(size_t)x * h + y] = from;
        }
        // Nowhere it may be can be reached: it goes on from the nearest.
        if (std::all_of(now.begin(), now.end(), [&](double v) { return v <= kNone; })) {
            const auto top = std::max_element(was.begin(), was.end());
            now[lo[x]] = *top + score.at(x, lo[x]);
            back[(size_t)x * h + lo[x]] = (int)(top - was.begin());
        }
        was.swap(now);
    }
    std::vector<int> path(w);
    path[w - 1] = (int)(std::max_element(was.begin(), was.end()) - was.begin());
    for (int x = w - 1; x > 0; --x) path[x - 1] = back[(size_t)x * h + path[x]];
    return path;
}

// A run of five, its ends held, to take out a path's single-row steps.
std::vector<double> Smooth(const std::vector<int> &y) {
    const int n = (int)y.size();
    std::vector<double> out(n);
    for (int i = 0; i < n; ++i) {
        double sum = 0;
        for (int d = -2; d <= 2; ++d) sum += y[std::clamp(i + d, 0, n - 1)];
        out[i] = sum / 5;
    }
    return out;
}

// What the finder knows of the box, at the size it is worked on.
struct Box {
    int w = 0, h = 0;
    int r = 1;  // the rows an edge is judged over
    Map L, a, b, dark, apart;  // how much darker than the skin, and how far from its colour
    std::array<double, 3> skin{};

    // The mean of `m` over the `r` rows over each pixel, or under it; at the box's edge, over those there are (or the
    // pixel itself, where there are none).
    Map Over(const Map &m, bool under) const {
        Map out(w, h);
        for (int x = 0; x < w; ++x)
            for (int y = 0; y < h; ++y) {
                double sum = 0;
                int n = 0;
                for (int d = 1; d <= r; ++d) {
                    const int Y = under ? y + d : y - d;
                    if (Y < 0 || Y >= h) break;
                    sum += m.at(x, Y), ++n;
                }
                out.at(x, y) = n ? sum / n : m.at(x, y);
            }
        return out;
    }
    // Divided by what nearly all of it is under, so that scores of pictures of any contrast are alike.
    static Map Norm(Map m) {
        const double top = std::max(Percentile(m.v, 0.99), 1e-6);
        for (double &v : m.v) v /= top;
        return m;
    }
};

struct Lines {
    int a = 0, b = 0;  // the columns the eye spans, [a, b)
    std::vector<double> upper, lash, lower;
};

// The commonest colour among some of the box's pixels: their median in the most crowded bin of 4 in L, a and b.
std::array<double, 3> Commonest(const Box &k, int x0, int y0, int x1, int y1) {
    std::map<std::array<int, 3>, std::vector<int>> bins;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const size_t i = (size_t)y * k.w + x;
            bins[{(int)std::floor(k.L.v[i] / 4), (int)std::floor(k.a.v[i] / 4), (int)std::floor(k.b.v[i] / 4)}].push_back((int)i);
        }
    const std::vector<int> *most = nullptr;
    for (const auto &[bin, list] : bins)
        if (!most || list.size() > most->size()) most = &list;
    std::array<double, 3> out{};
    if (!most) return out;
    const Map *channels[3] = {&k.L, &k.a, &k.b};
    for (int c = 0; c < 3; ++c) {
        std::vector<double> v;
        for (int i : *most) v.push_back(channels[c]->v[i]);
        std::sort(v.begin(), v.end());
        out[c] = v.size() % 2 ? v[v.size() / 2] : (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2;
    }
    return out;
}

// The eye may reach past its lash band at the corners, where the white is. What is unlike skin under the band and joined
// to the eye's middle is the eye too, at most a quarter of the band's width farther on either side.
void Widen(const Box &k, const std::vector<uint8_t> &band, int *a, int *b) {
    const int w = k.w, h = k.h, n = *b - *a;
    int top = h;
    std::vector<double> middle;
    for (int y = 0; y < h; ++y)
        for (int x = *a; x < *b; ++x)
            if (band[(size_t)y * w + x]) {
                top = std::min(top, y);
                if (x >= *a + n / 4 && x < *a + std::max(n / 4 + 1, 3 * n / 4)) middle.push_back(y);
            }
    if (middle.empty()) return;
    const int mid = (int)Percentile(middle, 0.5);
    std::vector<uint8_t> unlike((size_t)w * h);
    for (size_t i = 0; i < unlike.size(); ++i) unlike[i] = k.apart.v[i] > kFar && !band[i];
    std::vector<int> label;
    Pieces(Open(unlike, w, h, true), w, h, &label);
    std::map<int, int> seen;
    for (int y = mid + 1; y < std::min(h, mid + 1 + std::max(3, n / 5)); ++y)
        for (int x = *a + n / 4; x < *a + std::max(n / 4 + 1, 3 * n / 4); ++x)
            if (const int l = label[(size_t)y * w + x]) ++seen[l];
    if (seen.empty()) return;
    const int eye = std::max_element(seen.begin(), seen.end(), [](const auto &p, const auto &q) { return p.second < q.second; })->first;
    int from = w, to = -1;
    for (int y = std::max(0, top - k.r); y < std::min(h, mid + n / 2); ++y)
        for (int x = 0; x < w; ++x)
            if (label[(size_t)y * w + x] == eye) from = std::min(from, x), to = std::max(to, x);
    if (to < 0) return;
    const int room = n / 4;
    *a = std::max(*a - room, std::min(*a, from));
    *b = std::min(*b + room, std::max(*b, to + 1));
}

// The lower lid under the lash line `lash` of columns [a, b): unlike skin over it, like skin for a while under it.
std::vector<int> LowerLid(const Box &k, const std::vector<int> &lash, int a, int b, int step) {
    const int h = k.h, n = b - a, r = k.r;
    const int reach = std::max(3 * r, (int)std::lround(0.12 * n));
    Map score(n, h);
    std::vector<double> like(h);
    for (int x = a; x < b; ++x) {
        for (int y = 0; y < h; ++y) like[y] = std::exp(-std::pow(k.apart.at(x, y) / 14, 2));
        for (int y = 0; y < h; ++y) {
            double under = 0, over = 0;
            for (int d = 1; d <= reach && y + d < h; ++d) under += like[y + d];
            for (int d = 1; d <= r && y - d >= 0; ++d) over += like[y - d];
            under /= reach;
            over /= r;
            score.at(x - a, y) = std::max(0.0, under - over) * under + 0.3 * k.dark.at(x, y) * under;
        }
    }
    // An arch from corner to corner, highest anywhere from 30 % to 70 % of the way along: sinusoidal to its top on
    // either side.
    std::vector<double> base(n);
    for (int i = 0; i < n; ++i) base[i] = lash[0] + (lash[n - 1] - lash[0]) * (n > 1 ? (double)i / (n - 1) : 0);
    struct Tried {
        double value, depth;
        double top;
    };
    std::vector<Tried> tried;
    std::vector<double> profile(n);
    constexpr double kPi = 3.14159265358979323846;
    for (int s = 0; s <= 8; ++s) {
        const double top = 0.3 + 0.05 * s;
        for (int i = 0; i < n; ++i) {
            const double t = n > 1 ? (double)i / (n - 1) : 0;
            profile[i] = t < top ? std::sin(kPi / 2 * t / top) : std::sin(kPi / 2 * (1 - t) / (1 - top));
        }
        for (double depth = 1; depth < 0.8 * n; depth += 0.5) {
            double value = 0;
            bool out = false;
            for (int i = 0; i < n && !out; ++i) {
                const long y = std::lround(base[i] + depth * profile[i]);
                out = y >= h;
                value += score.at(i, std::clamp((int)std::max<long>(y, lash[i] + 1), 0, h - 1));
            }
            if (out) break;
            tried.push_back({value, depth, top});
        }
    }
    if (tried.empty()) return std::vector<int>(n, std::min(h - 1, lash.empty() ? 0 : lash[0] + 1));
    double best = 0;
    for (const Tried &t : tried) best = std::max(best, t.value);
    const Tried *deepest = nullptr;
    for (const Tried &t : tried)
        if (t.value >= kDeep * best && (!deepest || t.depth > deepest->depth)) deepest = &t;
    std::vector<double> arch(n);
    double most = 0;
    for (int i = 0; i < n; ++i) {
        const double t = n > 1 ? (double)i / (n - 1) : 0;
        const double p = t < deepest->top ? std::sin(kPi / 2 * t / deepest->top) : std::sin(kPi / 2 * (1 - t) / (1 - deepest->top));
        arch[i] = std::max(base[i] + deepest->depth * p, (double)lash[i] + 1);
        most = std::max(most, arch[i] - base[i]);
    }
    // Then followed closely.
    const int slack = std::max(2, (int)std::lround(0.15 * most));
    std::vector<int> lo(n), hi(n);
    for (int i = 0; i < n; ++i) {
        lo[i] = std::max((int)std::floor(arch[i] - slack), lash[i] + 1);
        hi[i] = (int)std::floor(arch[i] + slack + 1);
    }
    return Path(score, lo, hi, step, 0.05);
}

// The three lines of the eye whose lash band is `band`, over columns [a, b).
Lines LinesOf(const Box &k, const std::vector<uint8_t> &band, int a, int b) {
    Widen(k, band, &a, &b);
    const int w = k.w, h = k.h, n = b - a, r = k.r;
    Lines out;
    out.a = a, out.b = b;
    // The band's top and bottom in each column; one without takes them from the nearest that has them.
    std::vector<int> top(n, -1), bottom(n, -1);
    for (int i = 0; i < n; ++i)
        for (int y = 0; y < h; ++y)
            if (band[(size_t)y * w + a + i]) {
                if (top[i] < 0) top[i] = y;
                bottom[i] = y;
            }
    std::vector<int> has;
    for (int i = 0; i < n; ++i)
        if (top[i] >= 0) has.push_back(i);
    if (has.empty()) return out;
    for (int i = 0, j = 0; i < n; ++i) {
        if (top[i] >= 0) continue;
        while (j + 1 < (int)has.size() && has[j + 1] < i) ++j;
        if (i < has.front()) top[i] = top[has.front()], bottom[i] = bottom[has.front()];
        else if (i > has.back()) top[i] = top[has.back()], bottom[i] = bottom[has.back()];
        else {
            const int p = has[j], q = has[j + 1];
            const double f = (double)(i - p) / (q - p);
            top[i] = (int)(top[p] + (top[q] - top[p]) * f);
            bottom[i] = (int)(bottom[p] + (bottom[q] - bottom[p]) * f);
        }
    }
    const int step = std::max(1, (int)std::lround(h / 40.0)) + 1;
    const Map over = k.Over(k.L, false), under = k.Over(k.L, true), darkOver = k.Over(k.dark, false), darkUnder = k.Over(k.dark, true);
    // The upper line: lighter over it, dark under it.
    Map up(w, h), down(w, h);
    for (size_t i = 0; i < up.v.size(); ++i) {
        up.v[i] = std::max(0.0, over.v[i] - under.v[i]) * darkUnder.v[i];
        down.v[i] = std::max(0.0, under.v[i] - over.v[i]) * darkOver.v[i];
    }
    up = Box::Norm(up);
    down = Box::Norm(down);
    Map upper(n, h), lash(n, h);
    std::vector<int> lo(n), hi(n);
    for (int i = 0; i < n; ++i) {
        for (int y = 0; y < h; ++y) upper.at(i, y) = up.at(a + i, y);
        lo[i] = top[i] - 2 * r - 1;
        hi[i] = top[i] + 2 * r + 2;
    }
    const std::vector<int> upperLine = Path(upper, lo, hi, step, 0.1);
    // The lashes' bottom edge: dark over it, lighter under it, under the top edge.
    for (int i = 0; i < n; ++i) {
        for (int y = 0; y < h; ++y) {
            const double thick = (double)(y - upperLine[i]) / std::max(n, 1);
            lash.at(i, y) = down.at(a + i, y) * (kThin + (1 - kThin) * std::exp(-std::pow((thick - 0.12) / 0.08, 2)));
        }
        lo[i] = upperLine[i] + 1;
        hi[i] = std::max(bottom[i] + 2 * r + 1, upperLine[i] + 2);
    }
    const std::vector<int> lashLine = Path(lash, lo, hi, step, 0.1);
    const std::vector<int> lowerLine = LowerLid(k, lashLine, a, b, step);
    out.upper = Smooth(upperLine);
    out.lash = Smooth(lashLine);
    out.lower = Smooth(lowerLine);
    return out;
}

}  // namespace

std::vector<Eye> Find(const Pixels &picture, const std::array<double, 4> &box) {
    std::vector<Eye> eyes;
    if (picture.format != Format::Color || picture.width <= 0 || picture.height <= 0 ||
        picture.bytes.size() != (size_t)picture.width * picture.height * 4)
        return eyes;
    const int W = picture.width, H = picture.height;
    const auto px = [](double part, int side) { return std::clamp((int)std::lround(std::clamp(part, 0.0, 1.0) * side), 0, side); };
    const int x0 = px(std::min(box[0], box[2]), W), x1 = px(std::max(box[0], box[2]), W);
    const int y0 = px(std::min(box[1], box[3]), H), y1 = px(std::max(box[1], box[3]), H);
    if (x1 - x0 < 8 || y1 - y0 < 6) return eyes;
    // At the size it is worked on: each pixel the mean of those it covers, as they are seen over grey.
    const double scale = std::max(1.0, (double)(y1 - y0) / kWork);
    Box k;
    k.w = std::max(8, (int)std::lround((x1 - x0) / scale));
    k.h = std::max(6, (int)std::lround((y1 - y0) / scale));
    const int w = k.w, h = k.h;
    std::vector<std::array<double, 3>> rgb((size_t)w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int sx0 = x0 + (int)std::floor(x * (x1 - x0) / (double)w), sx1 = std::max(sx0 + 1, x0 + (int)std::floor((x + 1) * (x1 - x0) / (double)w));
            const int sy0 = y0 + (int)std::floor(y * (y1 - y0) / (double)h), sy1 = std::max(sy0 + 1, y0 + (int)std::floor((y + 1) * (y1 - y0) / (double)h));
            std::array<double, 3> sum{};
            int count = 0;
            for (int sy = sy0; sy < std::min(sy1, H); ++sy)
                for (int sx = sx0; sx < std::min(sx1, W); ++sx) {
                    const uint8_t *p = &picture.bytes[((size_t)sy * W + sx) * 4];
                    const double alpha = p[3] / 255.0;
                    // B G R A, as scenedraft keeps colour.
                    sum[0] += p[2] * alpha + 128 * (1 - alpha);
                    sum[1] += p[1] * alpha + 128 * (1 - alpha);
                    sum[2] += p[0] * alpha + 128 * (1 - alpha);
                    ++count;
                }
            for (int c = 0; c < 3; ++c) rgb[(size_t)y * w + x][c] = count ? sum[c] / count : 128;
        }
    // A slight blur, so that a line one pixel wide or the grain of a painting does not make an edge of its own.
    {
        constexpr double kSigma = 0.7;
        double kernel[5], total = 0;
        for (int i = 0; i < 5; ++i) total += kernel[i] = std::exp(-(i - 2) * (i - 2) / (2 * kSigma * kSigma));
        for (double &v : kernel) v /= total;
        std::vector<std::array<double, 3>> pass(rgb.size());
        for (int dir = 0; dir < 2; ++dir) {
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    std::array<double, 3> sum{};
                    for (int i = 0; i < 5; ++i) {
                        const int X = dir ? x : std::clamp(x + i - 2, 0, w - 1), Y = dir ? std::clamp(y + i - 2, 0, h - 1) : y;
                        for (int c = 0; c < 3; ++c) sum[c] += kernel[i] * rgb[(size_t)Y * w + X][c];
                    }
                    pass[(size_t)y * w + x] = sum;
                }
            rgb.swap(pass);
        }
    }
    k.L = k.a = k.b = k.dark = k.apart = Map(w, h);
    for (size_t i = 0; i < rgb.size(); ++i) {
        const auto lab = Lab(rgb[i][0], rgb[i][1], rgb[i][2]);
        k.L.v[i] = lab[0], k.a.v[i] = lab[1], k.b.v[i] = lab[2];
    }
    k.r = std::max(1, (int)std::lround(h / 45.0));
    // The skin: the commonest colour of the box's bottom middle, under the eye.
    k.skin = Commonest(k, w / 4, (int)(h * 0.75), std::max(w / 4 + 1, 3 * w / 4), h);
    for (size_t i = 0; i < rgb.size(); ++i) {
        const double dL = k.L.v[i] - k.skin[0], da = k.a.v[i] - k.skin[1], db = k.b.v[i] - k.skin[2];
        k.apart.v[i] = std::sqrt(dL * dL + 4 * (da * da + db * db));
        k.dark.v[i] = std::clamp((k.skin[0] - k.L.v[i]) / std::max(k.skin[0], 1.0), 0.0, 1.0);
    }
    // The lash bands: what is much darker than the skin, thin strands of hair opened away.
    const double tau = 0.6 * Percentile(k.dark.v, 0.98);
    std::vector<uint8_t> dark((size_t)w * h);
    for (size_t i = 0; i < dark.size(); ++i) dark[i] = k.dark.v[i] > tau && tau > 0;
    std::vector<int> label;
    const int pieces = Pieces(Open(dark, w, h, false), w, h, &label);
    struct Piece {
        int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1, area = 0;
        double cx = 0, cy = 0, score = 0;
        int id = 0;
    };
    std::vector<Piece> all(pieces + 1);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (const int l = label[(size_t)y * w + x]) {
                Piece &p = all[l];
                p.x0 = std::min(p.x0, x), p.x1 = std::max(p.x1, x), p.y0 = std::min(p.y0, y), p.y1 = std::max(p.y1, y);
                ++p.area, p.cx += x, p.cy += y;
            }
    // Wide, large and near the box's middle: a lash band rather than a strand of hair or the edge of a sleeve.
    std::vector<Piece> lashes;
    for (int l = 1; l <= pieces; ++l) {
        Piece p = all[l];
        p.id = l;
        const int pw = p.x1 - p.x0 + 1, ph = p.y1 - p.y0 + 1;
        if (pw < std::max(4, w / 10)) continue;
        p.cx /= p.area, p.cy /= p.area;
        const double off = std::abs(p.cx / w - 0.5) + std::abs(p.cy / h - 0.5);
        p.score = p.area * (double)pw / std::sqrt((double)std::max(ph, 1)) / (1 + 2 * off);
        lashes.push_back(p);
    }
    std::stable_sort(lashes.begin(), lashes.end(), [](const Piece &p, const Piece &q) { return p.score > q.score; });
    std::vector<Piece> chosen;
    for (const Piece &p : lashes) {
        if (!chosen.empty()) {
            // A second eye: nearly as much of one, beside the first, at about its height, in a box wide enough for two.
            const Piece &first = chosen.front();
            if (p.score < 0.35 * first.score || w < 1.6 * h) break;
            if (!(p.x1 < first.x0 || p.x0 > first.x1)) continue;
            if (std::abs((p.y0 + p.y1) / 2.0 - (first.y0 + first.y1) / 2.0) > 0.35 * h) continue;
        }
        chosen.push_back(p);
        if (chosen.size() == project::kMostEyes) break;
    }
    const auto part = [&](double v, int from, int side) {
        // From the middle of a pixel of the box worked on to a part of the picture.
        return std::clamp(std::round((from + (v + 0.5) * scale) / side / Eye::kUnit) * Eye::kUnit, 0.0, 1.0);
    };
    for (const Piece &p : chosen) {
        std::vector<uint8_t> band((size_t)w * h);
        for (size_t i = 0; i < band.size(); ++i) band[i] = label[i] == p.id;
        const Lines lines = LinesOf(k, band, p.x0, p.x1 + 1);
        const int n = lines.b - lines.a;
        if (n < 2 || lines.upper.size() != (size_t)n) continue;
        Eye eye;
        eye.box = {std::round((double)x0 / W / Eye::kUnit) * Eye::kUnit, std::round((double)y0 / H / Eye::kUnit) * Eye::kUnit,
                   std::round((double)x1 / W / Eye::kUnit) * Eye::kUnit, std::round((double)y1 / H / Eye::kUnit) * Eye::kUnit};
        const auto at = [&](double x, double y) { return Eye::Point{part(x, x0, W), part(y, y0, H)}; };
        // The corners are where the lines end, between the lashes' bottom and the lower lid.
        eye.corners[0] = at(lines.a, (lines.lash.front() + lines.lower.front()) / 2);
        eye.corners[1] = at(lines.b - 1, (lines.lash.back() + lines.lower.back()) / 2);
        for (int j = 0; j < Eye::kPoints; ++j) {
            const int i = (int)std::lround((double)(j + 1) / (Eye::kPoints + 1) * (n - 1));
            eye.upper[j] = at(lines.a + i, lines.upper[i]);
            eye.lash[j] = at(lines.a + i, lines.lash[i]);
            eye.lower[j] = at(lines.a + i, lines.lower[i]);
        }
        eyes.push_back(eye);
    }
    std::sort(eyes.begin(), eyes.end(), [](const Eye &p, const Eye &q) { return p.corners[0].x < q.corners[0].x; });
    return eyes;
}

FoundIris FindIris(const Pixels &picture, const Eye &eye) {
    const int W = picture.width, H = picture.height;
    const auto line = [&](const std::array<Eye::Point, Eye::kPoints> &points) {
        std::vector<Eye::Point> out = Curve(eye.corners[0], points, eye.corners[1], 128);
        for (Eye::Point &p : out) p.x *= W, p.y *= H;
        return out;
    };
    const std::vector<Eye::Point> lash = line(eye.lash), lower = line(eye.lower);
    const double wide = std::hypot(lash.back().x - lash.front().x, lash.back().y - lash.front().y);
    FoundIris out;
    // In a frame along the line from corner to corner, at a size at which every eye is kWide across.
    constexpr double kWide = 64;
    const double cosine = wide > 0 ? (lash.back().x - lash.front().x) / wide : 1, sine = wide > 0 ? (lash.back().y - lash.front().y) / wide : 0, scale = std::max(wide, 1.0) / kWide;
    const double mx = (lash.front().x + lash.back().x) / 2, my = (lash.front().y + lash.back().y) / 2;
    const auto in = [&](const Eye::Point &p) { return Eye::Point{((p.x - mx) * cosine + (p.y - my) * sine) / scale, (-(p.x - mx) * sine + (p.y - my) * cosine) / scale}; };
    const auto place = [&](double u, double v) { return Eye::Point{mx + (u * cosine - v * sine) * scale, my + (u * sine + v * cosine) * scale}; };
    const auto part = [&](const Eye::Point &p) {
        const auto keep = [](double v) { return std::clamp(std::round(v / Eye::kUnit) * Eye::kUnit, 0.0, 1.0); };
        return Eye::Point{keep(p.x / W), keep(p.y / H)};
    };
    const auto iris = [&](double u, double v, double a, double b, double turn) {
        const double c = std::cos(turn), s = std::sin(turn);
        return Eye::Iris{part(place(u, v)), part(place(u + a * c, v + a * s)), part(place(u - b * s, v + b * c))};
    };
    // The opening between the lids: its outline, then how far down it goes over u.
    constexpr int kMore = 12, kAcross = (int)kWide + 2 * kMore;
    std::vector<double> top(kAcross, 1e9), bottom(kAcross, -1e9);
    for (const auto *l : {&lash, &lower})
        for (size_t i = 0; i + 1 < l->size(); ++i) {
            const Eye::Point a = in((*l)[i]), b = in((*l)[i + 1]);
            for (int x = 0; x < kAcross; ++x) {
                const double u = x + 0.5 - kAcross / 2.0;
                if (u < std::min(a.x, b.x) || u > std::max(a.x, b.x)) continue;
                const double v = a.x == b.x ? a.y : a.y + (u - a.x) * (b.y - a.y) / (b.x - a.x);
                top[x] = std::min(top[x], v), bottom[x] = std::max(bottom[x], v);
            }
        }
    double highest = 1e9, lowest = -1e9, open = 0;
    for (int x = 0; x < kAcross; ++x)
        if (bottom[x] > top[x]) highest = std::min(highest, top[x]), lowest = std::max(lowest, bottom[x]), open = std::max(open, bottom[x] - top[x]);
    out.iris = iris(0, (highest < lowest ? (highest + lowest) / 2 : 0), 0.24 * kWide, 0.28 * kWide, 0);
    if (picture.format != Format::Color || W <= 0 || H <= 0 || picture.bytes.size() != (size_t)W * H * 4 || !(wide > 6) || !(open > 4)) return out;
    const double base = highest - kMore;
    const int down = (int)std::ceil(lowest - highest) + 2 * kMore;
    // Each place of that frame: the mean of the pixels it covers.
    const int fine = std::max(1, (int)std::lround(scale));
    std::vector<std::array<float, 3>> rgb((size_t)kAcross * down);
    Map tells(kAcross, down);  // what tells the white from the iris: light, and without colour
    for (int y = 0; y < down; ++y)
        for (int x = 0; x < kAcross; ++x) {
            std::array<double, 3> sum{};
            for (int j = 0; j < fine; ++j)
                for (int i = 0; i < fine; ++i) {
                    const Eye::Point p = place(x - kAcross / 2.0 + (i + 0.5) / fine, base + y + (j + 0.5) / fine);
                    const double px = std::clamp(p.x - 0.5, 0.0, W - 1.0), py = std::clamp(p.y - 0.5, 0.0, H - 1.0);
                    const int X = (int)px, Y = (int)py, X1 = std::min(X + 1, W - 1), Y1 = std::min(Y + 1, H - 1);
                    const double fx = px - X, fy = py - Y;
                    const auto add = [&](int at, int row, double k) { for (int c = 0; c < 3; ++c) sum[c] += k * picture.bytes[((size_t)row * W + at) * 4 + 2 - c]; };
                    add(X, Y, (1 - fx) * (1 - fy)), add(X1, Y, fx * (1 - fy)), add(X, Y1, (1 - fx) * fy), add(X1, Y1, fx * fy);
                }
            for (int c = 0; c < 3; ++c) rgb[(size_t)y * kAcross + x][c] = (float)(sum[c] / (255.0 * fine * fine));
            const auto &c = rgb[(size_t)y * kAcross + x];
            tells.at(x, y) = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2] - 0.6 * (std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]}));
        }
    const auto between = [&](double u, double v) {
        const double x = std::clamp(u + kAcross / 2.0 - 0.5, 0.0, kAcross - 1.001), y = std::clamp(v - base - 0.5, 0.0, down - 1.001);
        const int X = (int)x, Y = (int)y;
        const double fx = x - X, fy = y - Y;
        return (tells.at(X, Y) * (1 - fx) + tells.at(X + 1, Y) * fx) * (1 - fy) + (tells.at(X, Y + 1) * (1 - fx) + tells.at(X + 1, Y + 1) * fx) * fy;
    };
    // Whether a place is in the opening; or, where the outline is upright, just beside it: an iris that reaches the side of
    // the eye has its edge there.
    const auto within = [&](double u, double v, double aside) {
        const int x = (int)std::floor(u + kAcross / 2.0);
        for (int d = 0; d <= (int)aside; ++d)
            for (const int X : {x - d, x + d})
                if (X >= 0 && X < kAcross && v > top[X] && v < bottom[X]) return true;
        return false;
    };
    // What there is in the opening, evenly taken.
    struct Seen {
        double u, v;
        std::array<float, 3> c;
    };
    std::vector<Seen> all;
    for (int y = 0; y < down; ++y)
        for (int x = 0; x < kAcross; ++x)
            if (const double v = base + y + 0.5; v > top[x] + 1 && v < bottom[x] - 1) all.push_back({x + 0.5 - kAcross / 2.0, v, rgb[(size_t)y * kAcross + x]});
    const size_t every = all.size() / 260 + 1;
    std::vector<Seen> some;
    for (size_t i = every / 2; i < all.size(); i += every) some.push_back(all[i]);
    if (some.size() < 12) return out;

    constexpr int kTurns = 48;
    constexpr double kPi = 3.14159265358979323846;
    std::array<double, kTurns> cosines, sines;
    for (int i = 0; i < kTurns; ++i) cosines[i] = std::cos(2 * kPi * i / kTurns), sines[i] = std::sin(2 * kPi * i / kTurns);
    using Try = std::array<double, 5>;  // u, v, the half axes across and down, and the turn
    const auto score = [&](const Try &t) {
        const auto [u, v, a, b, turn] = t;
        const double c = std::cos(turn), s = std::sin(turn);
        // Along the outline: lighter outside than inside, over as much of it as shows, on either side.
        double edges = 0, length = 0, sides[2]{};
        for (int i = 0; i < kTurns; ++i) {
            double nx = cosines[i] / a, ny = sines[i] / b;
            const double n = std::hypot(nx, ny), piece = std::hypot(a * sines[i], b * cosines[i]) * 2 * kPi / kTurns;
            nx /= n, ny /= n;
            const double x = u + a * cosines[i] * c - b * sines[i] * s, y = v + a * cosines[i] * s + b * sines[i] * c, ox = nx * c - ny * s, oy = nx * s + ny * c;
            const double aside = std::abs(ox) > 0.75 ? 2 : 0;
            if (!within(x - ox, y - oy, 0) || !within(x + 1.4 * ox, y + 1.4 * oy, aside)) continue;
            const double near_ = between(x + 1.4 * ox, y + 1.4 * oy) - between(x - ox, y - oy), far_ = between(x + 2.7 * ox, y + 2.7 * oy) - between(x - 0.3 * ox, y - 0.3 * oy);
            edges += piece * std::clamp(0.65 * near_ + 0.35 * far_, -0.25, 0.45);
            length += piece;
            sides[cosines[i] > 0] += piece;
        }
        double value = edges / (length + 0.12 * kWide) * (0.6 + 0.4 * std::min(1.0, 4 * std::min(sides[0], sides[1]) / open));
        // And what is in it is unlike the white beside it, which is all alike.
        std::array<double, 3> mean{};
        size_t outside = 0;
        static thread_local std::vector<char> inside;
        inside.assign(some.size(), 0);
        for (size_t i = 0; i < some.size(); ++i) {
            const double du = some[i].u - u, dv = some[i].v - v, p = (du * c + dv * s) / a, q = (dv * c - du * s) / b;
            inside[i] = p * p + q * q < 1;
            if (inside[i]) continue;
            for (int n = 0; n < 3; ++n) mean[n] += some[i].c[n];
            ++outside;
        }
        const size_t within_ = some.size() - outside;
        if (outside && within_) {
            for (double &m : mean) m /= (double)outside;
            double unlike = 0, stray = 0;
            for (size_t i = 0; i < some.size(); ++i) {
                double d = 0;
                for (int n = 0; n < 3; ++n) d += (some[i].c[n] - mean[n]) * (some[i].c[n] - mean[n]);
                d = std::min(1.0, std::sqrt(d) / 0.45);
                (inside[i] ? unlike : stray) += d;
            }
            value += 0.35 * (unlike / within_ - 1.5 * stray / outside) * std::min(1.0, outside / (0.12 * some.size())) * std::min(1.0, within_ / (0.2 * some.size()));
        }
        // Of two as good the likelier one: a little higher than wide, upright.
        return value - 0.07 * std::abs(std::log(b / a / 1.15)) - 0.04 * std::abs(turn);
    };
    std::vector<std::pair<double, Try>> tries;
    for (int i = 0; i <= 18; ++i)
        for (int j = 0; j <= 8; ++j)
            for (int k = 0; k <= 10; ++k)
                for (const double shape : {0.85, 1.05, 1.3, 1.6})
                    for (const double turn : {-0.25, 0.0, 0.25}) {
                        const double a = kWide * (0.14 + 0.03 * k);
                        const Try t{kWide * (-0.36 + 0.04 * i), highest + (lowest - highest) * (0.1 + 0.1 * j), a, a * shape, turn};
                        tries.push_back({score(t), t});
                    }
    constexpr size_t kBest = 20;
    std::partial_sort(tries.begin(), tries.begin() + kBest, tries.end(), [](const auto &p, const auto &q) { return p.first > q.first; });
    tries.resize(kBest);
    for (auto &[value, t] : tries) {
        Try step{0.02 * kWide, 0.05 * (lowest - highest), 0.015 * kWide, 0.04 * kWide, 0.12};
        for (int round = 0; round < 24; ++round) {
            bool better = false;
            for (size_t n = 0; n < t.size(); ++n)
                for (const double way : {-1.0, 1.0}) {
                    Try next = t;
                    next[n] += way * step[n];
                    next[2] = std::clamp(next[2], 0.11 * kWide, 0.48 * kWide), next[3] = std::clamp(next[3], 0.75 * next[2], 2 * next[2]), next[4] = std::clamp(next[4], -0.5, 0.5);
                    if (const double v = score(next); v > value) value = v, t = next, better = true;
                }
            if (!better)
                for (double &s : step) s /= 2;
        }
    }
    const auto &best = *std::max_element(tries.begin(), tries.end(), [](const auto &p, const auto &q) { return p.first < q.first; });
    out.score = best.first;
    out.found = best.first > 0.2;
    if (out.found) out.iris = iris(best.second[0], best.second[1], best.second[2], best.second[3], best.second[4]);
    return out;
}

std::vector<Eye::Point> Curve(const Eye::Point &from, const std::array<Eye::Point, Eye::kPoints> &points, const Eye::Point &to, int count) {
    std::vector<Eye::Point> p{from};
    p.insert(p.end(), points.begin(), points.end());
    p.push_back(to);
    std::vector<Eye::Point> out;
    if (count < 2) return {from};
    const int segments = (int)p.size() - 1;
    for (int k = 0; k < count; ++k) {
        const double s = (double)k / (count - 1) * segments;
        const int i = std::min((int)s, segments - 1);
        const double t = s - i;
        const Eye::Point &p0 = p[std::max(i - 1, 0)], &p1 = p[i], &p2 = p[i + 1], &p3 = p[std::min(i + 2, segments)];
        const auto c = [t](double a, double b, double c, double d) {
            return 0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t * t * t);
        };
        out.push_back({c(p0.x, p1.x, p2.x, p3.x), c(p0.y, p1.y, p2.y, p3.y)});
    }
    out.back() = to;
    return out;
}

}  // namespace app::eyefinder
