#include "eyemaker.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>
#include <queue>

#include "eyefinder.h"

namespace app::eyemaker {

namespace {

using animelogon::scenedraft::Format;
using animelogon::scenedraft::Pixels;
using project::Eye;
namespace rig = animelogon::rig;

using Color = std::array<float, 3>;  // B, G, R, 0 to 1 as stored
struct Plane {                       // one value a pixel
    int w = 0, h = 0;
    std::vector<float> at;
    Plane() = default;
    Plane(int width, int height, float v = 0) : w(width), h(height), at((size_t)width * height, v) {}
    float &operator()(int x, int y) { return at[(size_t)y * w + x]; }
    float operator()(int x, int y) const { return at[(size_t)y * w + x]; }
};
struct Colors {
    int w = 0, h = 0;
    std::vector<Color> at;
    Colors() = default;
    Colors(int width, int height) : w(width), h(height), at((size_t)width * height) {}
    Color &operator()(int x, int y) { return at[(size_t)y * w + x]; }
    const Color &operator()(int x, int y) const { return at[(size_t)y * w + x]; }
    // Between the pixels' middles, which are at 0.5.
    Color Between(double x, double y) const {
        x = std::clamp(x - 0.5, 0.0, w - 1.0), y = std::clamp(y - 0.5, 0.0, h - 1.0);
        const int x0 = (int)x, y0 = (int)y, x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = (float)(x - x0), fy = (float)(y - y0);
        Color c;
        for (int i = 0; i < 3; ++i)
            c[i] = ((*this)(x0, y0)[i] * (1 - fx) + (*this)(x1, y0)[i] * fx) * (1 - fy) + ((*this)(x0, y1)[i] * (1 - fx) + (*this)(x1, y1)[i] * fx) * fy;
        return c;
    }
};

double Step(double from, double to, double v) {
    const double t = std::clamp((v - from) / (to - from), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}
double Apart(const Color &a, const Color &b) { return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])); }
double Light(const Color &c) { return 0.114 * c[0] + 0.587 * c[1] + 0.299 * c[2]; }
// The least there can be of some colour over `under` that gives `seen`.
double Least(const Color &seen, const Color &under) {
    double a = 0;
    for (int i = 0; i < 3; ++i) {
        const double d = seen[i] - under[i];
        a = std::max(a, d > 0 ? d / std::max(1.0 - under[i], 1e-3) : -d / std::max((double)under[i], 1e-3));
    }
    return std::min(a, 1.0);
}

// Colours for the pixels that are not `known`, flowing in from those that are, out of the means of ever larger squares.
Colors Flow(const Colors &picture, const Plane &known) {
    struct Level {
        Colors c;  // times w
        Plane w;
    };
    std::vector<Level> levels{{picture, known}};
    for (size_t i = 0; i < picture.at.size(); ++i)
        for (float &v : levels[0].c.at[i]) v *= known.at[i];
    while (std::max(levels.back().w.w, levels.back().w.h) > 1) {
        const Level &from = levels.back();
        Level to{{(from.w.w + 1) / 2, (from.w.h + 1) / 2}, {(from.w.w + 1) / 2, (from.w.h + 1) / 2}};
        for (int y = 0; y < to.w.h; ++y)
            for (int x = 0; x < to.w.w; ++x) {
                Color sum{};
                float weight = 0;
                for (int j = 2 * y; j < std::min(from.w.h, 2 * y + 2); ++j)
                    for (int i = 2 * x; i < std::min(from.w.w, 2 * x + 2); ++i) {
                        for (int c = 0; c < 3; ++c) sum[c] += from.c(i, j)[c];
                        weight += from.w(i, j);
                    }
                const float k = weight > 1 ? 1 / weight : 1;
                for (float &v : sum) v *= k;
                to.c(x, y) = sum;
                to.w(x, y) = std::min(weight, 1.0f);
            }
        levels.push_back(std::move(to));
    }
    for (int i = 0; i < 3; ++i) levels.back().c.at[0][i] = levels.back().w.at[0] > 0 ? levels.back().c.at[0][i] / levels.back().w.at[0] : 0.5f;
    Colors out = std::move(levels.back().c);
    for (size_t k = levels.size() - 1; k--;) {
        Level &l = levels[k];
        for (int y = 0; y < l.w.h; ++y)
            for (int x = 0; x < l.w.w; ++x)
                if (l.w(x, y) < 1) {
                    const Color up = out.Between((x + 0.5) / 2, (y + 0.5) / 2);
                    for (int c = 0; c < 3; ++c) l.c(x, y)[c] += up[c] * (1 - l.w(x, y));
                }
        out = std::move(l.c);
    }
    return out;
}
// `times` as fine, so that the mean of the pixels in place of one is that one.
Colors Finer(const Colors &p, int times) {
    if (times == 1) return p;
    Colors want = p, out(p.w * times, p.h * times);
    for (int round = 0; round < 4; ++round) {
        for (int y = 0; y < out.h; ++y)
            for (int x = 0; x < out.w; ++x) out(x, y) = want.Between((x + 0.5) / times, (y + 0.5) / times);
        if (round == 3) break;
        for (int y = 0; y < p.h; ++y)
            for (int x = 0; x < p.w; ++x)
                for (int i = 0; i < 3; ++i) {
                    float mean = 0;
                    for (int n = 0; n < times * times; ++n) mean += out(x * times + n % times, y * times + n / times)[i];
                    want(x, y)[i] += p(x, y)[i] - mean / (float)(times * times);
                }
    }
    return out;
}
void Blur(Colors *p, double sigma) {
    const int r = (int)std::ceil(2.5 * sigma);
    std::vector<float> k((size_t)r + 1);
    float sum = 0;
    for (int i = 0; i <= r; ++i) k[i] = (float)std::exp(-i * i / (2 * sigma * sigma)), sum += i ? 2 * k[i] : k[i];
    Colors t(p->w, p->h);
    for (const bool across : {true, false}) {
        for (int y = 0; y < p->h; ++y)
            for (int x = 0; x < p->w; ++x) {
                Color c{};
                for (int i = -r; i <= r; ++i) {
                    const Color &v = across ? (*p)(std::clamp(x + i, 0, p->w - 1), y) : (*p)(x, std::clamp(y + i, 0, p->h - 1));
                    for (int n = 0; n < 3; ++n) c[n] += v[n] * k[std::abs(i)] / sum;
                }
                t(x, y) = c;
            }
        std::swap(*p, t);
    }
}
// How far each pixel is from the nearest that is 1, in pixels, near enough.
std::vector<float> Off(const Plane &p) {
    std::vector<float> d(p.at.size());
    for (size_t i = 0; i < d.size(); ++i) d[i] = p.at[i] > 0 ? 0 : 1e9f;
    for (int pass = 0; pass < 2; ++pass)
        for (int n = 0; n < (int)d.size(); ++n) {
            const int i = pass ? (int)d.size() - 1 - n : n, x = i % p.w, y = i / p.w, s = pass ? 1 : -1;
            const auto from = [&](int X, int Y, float by) {
                if (X >= 0 && Y >= 0 && X < p.w && Y < p.h) d[i] = std::min(d[i], d[(size_t)Y * p.w + X] + by);
            };
            from(x + s, y, 1), from(x, y + s, 1), from(x + s, y + s, 1.414f), from(x - s, y + s, 1.414f);
        }
    return d;
}
// By a disc.
Plane Grown(const Plane &p, double radius) {
    Plane out = p;
    const int r = (int)std::floor(radius);
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x)
            for (int j = -r; j <= r && out(x, y) < 1; ++j)
                for (int i = -r; i <= r; ++i)
                    if (i * i + j * j <= radius * radius && x + i >= 0 && y + j >= 0 && x + i < p.w && y + j < p.h) out(x, y) = std::max(out(x, y), p(x + i, y + j));
    return out;
}

// --- The holes filled ---

// Numbers that look random and are always the same.
struct Draw {
    uint32_t s = 0x9E3779B9u;
    uint32_t operator()(uint32_t below) {
        s ^= s << 13, s ^= s >> 17, s ^= s << 5;
        return below ? s % below : 0;
    }
};

// What may be seen where `hole` is 1: each small square of it looks like some square outside, from where `taken` is 1,
// and so do all that overlap it (Wexler, Shechtman and Irani 2007), found from coarse to fine by trying what the
// neighbours found (Barnes and others 2009). `begins` is what it starts from.
Colors Alike(const Colors &picture, const Plane &hole, const Plane &taken, const Colors &begins) {
    constexpr int kHalf = 3, kRounds = 5, kTries = 3;
    struct Level {
        Colors c, begin;
        Plane hole, taken;
    };
    std::vector<Level> levels{{picture, begins, hole, taken}};
    const auto thickness = [](const Plane &p) {  // how far in from the edge the hole goes
        std::vector<int> d(p.at.size(), 1 << 20);
        int most = 0;
        for (int pass = 0; pass < 2; ++pass)
            for (int n = 0; n < (int)d.size(); ++n) {
                const int i = pass ? (int)d.size() - 1 - n : n, x = i % p.w, y = i / p.w, s = pass ? 1 : -1;
                if (p.at[i] <= 0) { d[i] = 0; continue; }
                if (x + s >= 0 && x + s < p.w) d[i] = std::min(d[i], d[i + s] + 1);
                if (y + s >= 0 && y + s < p.h) d[i] = std::min(d[i], d[i + s * p.w] + 1);
                if (pass && d[i] < (1 << 20)) most = std::max(most, d[i]);
            }
        return most;
    };
    while (levels.size() < 6 && thickness(levels.back().hole) > 2 && std::min(levels.back().c.w, levels.back().c.h) > 8 * kHalf) {
        const Level &from = levels.back();
        const int w = from.c.w / 2, h = from.c.h / 2;
        Level to{Colors(w, h), Colors(w, h), Plane(w, h), Plane(w, h)};
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                Color sum{}, all{}, begin{};
                float known = 0, least = 1;
                for (int j = 0; j < 2; ++j)
                    for (int i = 0; i < 2; ++i) {
                        const int X = 2 * x + i, Y = 2 * y + j;
                        const bool ok = from.hole(X, Y) <= 0;
                        for (int c = 0; c < 3; ++c) all[c] += from.c(X, Y)[c] / 4, sum[c] += ok ? from.c(X, Y)[c] : 0, begin[c] += from.begin(X, Y)[c] / 4;
                        known += ok;
                        least = std::min(least, from.taken(X, Y));
                    }
                for (int c = 0; c < 3; ++c) sum[c] = known > 0 ? sum[c] / known : all[c];
                to.c(x, y) = sum;
                to.begin(x, y) = begin;
                to.hole(x, y) = known > 0 ? 0.0f : 1.0f;
                to.taken(x, y) = known > 0 ? least : 0;
            }
        levels.push_back(std::move(to));
    }
    std::vector<std::array<int, 2>> field;
    int fieldWidth = 0;
    Colors now;
    Draw draw;
    for (size_t k = levels.size(); k--;) {
        const Level &l = levels[k];
        const int w = l.c.w, h = l.c.h;
        // Squares whole outside the hole, of what may be taken.
        Plane source(w, h);
        std::vector<std::array<int, 2>> sources;
        for (int y = kHalf; y < h - kHalf; ++y)
            for (int x = kHalf; x < w - kHalf; ++x) {
                bool whole = true;
                for (int j = -kHalf; j <= kHalf && whole; ++j)
                    for (int i = -kHalf; i <= kHalf && whole; ++i) whole = l.hole(x + i, y + j) <= 0 && l.taken(x + i, y + j) > 0;
                if (whole) source(x, y) = 1, sources.push_back({x, y});
            }
        if (sources.empty()) {
            // Too coarse for a square to fit anywhere; the finer ones start from the beginning.
            now = {};
            field.clear();
            continue;
        }
        Colors at = l.c;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (l.hole(x, y) > 0) at(x, y) = now.w ? now.Between((x + 0.5) / 2, (y + 0.5) / 2) : l.begin(x, y);
        // The squares that have something of the hole in them.
        std::vector<int> cells;
        Plane touched = Grown(l.hole, kHalf * 1.42);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (touched(x, y) > 0) cells.push_back(y * w + x);
        std::vector<std::array<int, 2>> next((size_t)w * h);
        for (const int i : cells) {
            const int x = i % w, y = i / w;
            std::array<int, 2> to = sources[draw((uint32_t)sources.size())];
            if (!field.empty()) {
                const auto &f = field[(size_t)std::min(y / 2, (int)(field.size() / fieldWidth) - 1) * fieldWidth + std::min(x / 2, fieldWidth - 1)];
                const int X = std::clamp(f[0] * 2 + x % 2, 0, w - 1), Y = std::clamp(f[1] * 2 + y % 2, 0, h - 1);
                if (source(X, Y) > 0) to = {X, Y};
            }
            next[i] = to;
        }
        std::vector<float> cost((size_t)w * h);
        // Far off things are in another light: of two alike, the nearer.
        const float far_ = 0.15f / (float)(w * w + h * h);
        const auto difference = [&](int x, int y, const std::array<int, 2> &s, float most) {
            float sum = far_ * (float)((x - s[0]) * (x - s[0]) + (y - s[1]) * (y - s[1]));
            for (int j = -kHalf; j <= kHalf; ++j) {
                const int Y = y + j;
                if (Y < 0 || Y >= h) continue;
                for (int i = -kHalf; i <= kHalf; ++i) {
                    const int X = x + i;
                    if (X < 0 || X >= w) continue;
                    const Color &a = at(X, Y), &b = l.c(s[0] + i, s[1] + j);
                    const float d0 = a[0] - b[0], d1 = a[1] - b[1], d2 = a[2] - b[2];
                    // What is known says more than what is being put together.
                    sum += (d0 * d0 + d1 * d1 + d2 * d2) * (l.hole(X, Y) > 0 ? 1.0f : 3.0f);
                }
                if (sum >= most) return sum;
            }
            return sum;
        };
        for (int round = 0; round < kRounds + (k ? 2 : 0); ++round) {
            for (const int i : cells) cost[i] = difference(i % w, i / w, next[i], std::numeric_limits<float>::max());
            for (int pass = 0; pass < kTries; ++pass) {
                const bool back = pass & 1;
                for (size_t n = 0; n < cells.size(); ++n) {
                    const int i = cells[back ? cells.size() - 1 - n : n], x = i % w, y = i / w, d = back ? 1 : -1;
                    const auto attempt = [&](int X, int Y) {
                        if (X < 0 || Y < 0 || X >= w || Y >= h || source(X, Y) <= 0) return;
                        const std::array<int, 2> s{X, Y};
                        if (const float c = difference(x, y, s, cost[i]); c < cost[i]) cost[i] = c, next[i] = s;
                    };
                    if (x + d >= 0 && x + d < w && touched(x + d, y) > 0) attempt(next[i + d][0] - d, next[i + d][1]);
                    if (y + d >= 0 && y + d < h && touched(x, y + d) > 0) attempt(next[i + d * w][0], next[i + d * w][1] - d);
                    for (int r = std::max(w, h); r >= 1; r /= 2)
                        attempt(next[i][0] + (int)draw((uint32_t)(2 * r + 1)) - r, next[i][1] + (int)draw((uint32_t)(2 * r + 1)) - r);
                }
            }
            // Each pixel what the squares over it say it is, the surer ones more.
            Colors sum(w, h);
            Plane weight(w, h);
            float typical = 0;
            for (const int i : cells) typical += cost[i] / (float)cells.size();
            typical = std::max(typical * (round + 1 < kRounds ? 0.7f : 0.35f), 1e-5f);
            for (const int i : cells) {
                const float by = std::exp(-cost[i] / typical) + 1e-6f;
                const int x = i % w, y = i / w;
                for (int j = -kHalf; j <= kHalf; ++j)
                    for (int t = -kHalf; t <= kHalf; ++t) {
                        const int X = x + t, Y = y + j;
                        if (X < 0 || Y < 0 || X >= w || Y >= h || l.hole(X, Y) <= 0) continue;
                        const Color &c = l.c(next[i][0] + t, next[i][1] + j);
                        const float near_ = by * std::exp(-(float)(t * t + j * j) / 6);
                        for (int n = 0; n < 3; ++n) sum(X, Y)[n] += c[n] * near_;
                        weight(X, Y) += near_;
                    }
            }
            for (size_t i = 0; i < at.at.size(); ++i)
                if (weight.at[i] > 0)
                    for (int n = 0; n < 3; ++n) at.at[i][n] = sum.at[i][n] / weight.at[i];
        }
        now = std::move(at);
        field = std::move(next);
        fieldWidth = w;
    }
    return now.w == picture.w ? now : begins;
}

// --- The lids ---

// An eye in a frame of its own: u along the line from one eye to the other, v across it, down the face, in pixels from
// the eye's middle. The lines are heights over u.
struct Lid {
    static constexpr double kEvery = 0.5;
    double x = 0, y = 0, cosine = 1, sine = 0;
    double from = 0, to = 0;  // the corners' u
    double first = 0;         // of the tables
    std::vector<double> upper, lash, lower, closed;
    double height = 0, width = 0, band = 0;  // how high the eye is open, how wide it is and how thick its lashes are
    double up = 0, beside = 0;  // how far lashes are looked for above the band, and beside the corners

    std::array<double, 2> In(double px, double py) const {
        const double dx = px - x, dy = py - y;
        return {dx * cosine + dy * sine, -dx * sine + dy * cosine};
    }
    std::array<double, 2> Out(double u, double v) const { return {x + u * cosine - v * sine, y + u * sine + v * cosine}; }
    double At(const std::vector<double> &line, double u) const {
        const double i = std::clamp((u - first) / kEvery, 0.0, (double)line.size() - 1.001);
        const size_t n = (size_t)i;
        return line[n] + (line[n + 1] - line[n]) * (i - (double)n);
    }
    double Beyond(double u) const { return std::max({0.0, from - u, u - to}); }
    // How far the lashes' bottom edge goes when the eye is shut.
    double Down(double u) const {
        const double in = std::clamp(u, from, to);
        return (At(closed, in) - At(lash, in)) * Step(1, 0, Beyond(u) / std::max(beside, 1.0));
    }
    // Where what is at v over u, of the lashes, is when the eye is shut.
    double Shut(double u, double v, double thickness) const {
        const double s = 1 - (1 - thickness) * Step(1, 0, Beyond(u) / std::max(beside, 1.0)), l = At(lash, u);
        return l + Down(u) + (v - l) * s;
    }
    // How far from the band what is beside it goes with it.
    double Along() const { return std::max(3.5, 0.5 * band); }
    // Behind the lashes: from where to where the pressed eyelid lies.
    double LidBottom(double u) const { return At(lash, u) - std::max(1.5, 0.25 * (At(lash, u) - At(upper, u))); }
    // How far down the face the lower lid draws the skin along.
    double Below() const { return 0.6 * height + 5; }
    double LidTop(double u) const { return std::min(At(upper, u), LidBottom(u) - 2); }
    // Where what is at v of the eyelid is when the eye is shut: drawn out from its top, which stays, to `firm`, and as it
    // is from there on, where it ends softly, or its end would be as many times softer and the eye be seen through it.
    double Firm(double u, int fine) const { return LidBottom(u) - 0.75 / fine; }
    double Pressed(double u, double v, double thickness, int fine) const {
        const double top = LidTop(u), firm = Firm(u, fine), by = Shut(u, LidBottom(u), thickness) - LidBottom(u);
        return v >= firm ? v + by : top + (v - top) * (firm + by - top) / (firm - top);
    }
};

// The line through the corners and the points as a height over u: the highest of it, or the lowest. No number where it
// does not reach.
std::vector<double> Heights(const std::vector<std::array<double, 2>> &line, double first, size_t count, bool top) {
    std::vector<double> out(count, std::numeric_limits<double>::quiet_NaN());
    for (size_t i = 0; i + 1 < line.size(); ++i) {
        const auto &a = line[i], &b = line[i + 1];
        const double low = std::min(a[0], b[0]), high = std::max(a[0], b[0]);
        for (size_t n = (size_t)std::max(0.0, std::ceil((low - first) / Lid::kEvery)); n < count && first + (double)n * Lid::kEvery <= high; ++n) {
            const double v = high > low ? a[1] + (first + (double)n * Lid::kEvery - a[0]) * (b[1] - a[1]) / (b[0] - a[0]) : a[1];
            out[n] = std::isnan(out[n]) ? v : top ? std::min(out[n], v) : std::max(out[n], v);
        }
    }
    return out;
}
// Beyond its ends a line goes on as it ended.
bool GoOn(std::vector<double> *line) {
    const auto begin = std::find_if(line->begin(), line->end(), [](double v) { return !std::isnan(v); });
    if (begin == line->end()) return false;
    std::fill(line->begin(), begin, *begin);
    for (size_t n = 1; n < line->size(); ++n)
        if (std::isnan((*line)[n])) (*line)[n] = (*line)[n - 1];
    return true;
}

using Place = std::array<double, 2>;
// The lines in pixels.
struct Lines {
    std::vector<Place> upper, lash, lower;
    Place middle{};
};
Lines LinesOf(const Pixels &picture, const Eye &eye) {
    const auto line = [&](const std::array<Eye::Point, Eye::kPoints> &points) {
        std::vector<Place> out;
        for (const Eye::Point &p : eyefinder::Curve(eye.corners[0], points, eye.corners[1], 160)) out.push_back({p.x * picture.width, p.y * picture.height});
        return out;
    };
    Lines l{line(eye.upper), line(eye.lash), line(eye.lower)};
    for (const auto *p : {&l.upper.front(), &l.upper.back(), &l.upper[80], &l.lower[80]})
        for (int i = 0; i < 2; ++i) l.middle[i] += (*p)[i] / 4;
    return l;
}

bool LidOf(const Lines &lines, double tilt, const project::EyeStyle &style, Lid *out) {
    Lid l;
    l.x = lines.middle[0], l.y = lines.middle[1], l.cosine = std::cos(tilt), l.sine = std::sin(tilt);
    const auto in = [&](const std::vector<Place> &line) {
        std::vector<Place> r;
        for (const Place &p : line) r.push_back(l.In(p[0], p[1]));
        return r;
    };
    const auto upper = in(lines.upper), lash = in(lines.lash), lower = in(lines.lower);
    l.from = 1e9, l.to = -1e9;
    for (const auto *line : {&upper, &lash, &lower})
        for (const Place &p : *line) l.from = std::min(l.from, p[0]), l.to = std::max(l.to, p[0]);
    l.width = l.to - l.from;
    if (!(l.width > 3)) return false;
    l.first = std::floor(l.from) - 1;
    const size_t count = (size_t)((std::ceil(l.to) + 1 - l.first) / Lid::kEvery) + 2;
    l.upper = Heights(upper, l.first, count, true);
    l.lash = Heights(lash, l.first, count, true);
    l.lower = Heights(lower, l.first, count, false);
    // Where the eye goes on past a corner, its own edge there is above and below.
    const std::vector<double> edge = Heights(lower, l.first, count, true), under = Heights(lash, l.first, count, false);
    for (size_t n = 0; n < count; ++n) {
        if (std::isnan(l.lash[n])) l.lash[n] = edge[n];
        if (std::isnan(l.lower[n])) l.lower[n] = under[n];
        if (std::isnan(l.upper[n])) l.upper[n] = l.lash[n];
    }
    if (!GoOn(&l.upper) || !GoOn(&l.lash) || !GoOn(&l.lower)) return false;
    // Closed, the lids meet in one even line whatever theirs do: a bow as near to what the lines ask for as one comes,
    // that begins and ends not far from the corners.
    const Place a = in({lines.upper.front()})[0], b = in({lines.upper.back()})[0];
    double sums[3][4]{};
    const auto fit = [&](double at, double v, double weight) {
        const double t[3]{1, at, at * at};
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) sums[r][c] += weight * t[r] * t[c];
            sums[r][3] += weight * t[r] * v;
        }
    };
    const auto across = [&](double u) { return (u - (l.from + l.to) / 2) / (l.width / 2); };
    fit(across(a[0]), a[1], 0.1 * l.width / Lid::kEvery);
    fit(across(b[0]), b[1], 0.1 * l.width / Lid::kEvery);
    std::vector<double> bands;
    for (size_t n = 0; n < count; ++n) {
        l.lower[n] = std::max(l.lower[n], l.lash[n]);
        l.upper[n] = std::min(l.upper[n], l.lash[n]);
        const double u = l.first + (double)n * Lid::kEvery, at = across(u);
        if (std::abs(at) > 1) continue;
        l.height = std::max(l.height, l.lower[n] - l.lash[n]);
        bands.push_back(l.lash[n] - l.upper[n]);
        fit(at, l.lash[n] + style.closed * (l.lower[n] - l.lash[n]), 1);
    }
    for (int r = 0; r < 3; ++r)
        for (int o = 0; o < 3; ++o)
            if (o != r)
                for (int c = 3; c >= r; --c) sums[o][c] -= sums[r][c] * sums[o][r] / sums[r][r];
    const double middle = sums[0][3] / sums[0][0], slope = sums[1][3] / sums[1][1];
    if (!(l.height > 1)) return false;
    std::nth_element(bands.begin(), bands.begin() + bands.size() / 2, bands.end());
    l.band = bands[bands.size() / 2];
    l.up = 0.3 * std::sqrt(l.height * l.width) + 0.5 * l.band + 2;
    l.beside = std::max(4.0, 0.2 * l.width);
    // Bent more or less by the person, it keeps its middle.
    const double bend = sums[2][3] / sums[2][2] - 0.25 * style.curve * l.width;
    for (size_t n = 0; n < count; ++n) {
        const double u = l.first + (double)n * Lid::kEvery, at = std::clamp(across(u), -1.0, 1.0);
        l.closed.push_back(middle + slope * at + bend * at * at);
    }
    *out = std::move(l);
    return true;
}

// --- The meshes ---

// Columns of points across an eye, with the rows joined by triangles.
struct Grid {
    rig::Rig *rig;
    int left, top, width, height;  // the area, in pixels of the picture
    double unit;                   // units a pixel
    int Point(const Place &p) {
        const auto keep = [&](double v, int most) { return (uint16_t)std::clamp((int)std::lround(v * unit), 0, most); };
        rig->mesh.vertices.push_back({keep(p[0] - left, rig->mesh.width), keep(p[1] - top, rig->mesh.height)});
        return (int)rig->mesh.vertices.size() - 1;
    }
    void Triangle(int a, int b, int c) {
        const auto &v = rig->mesh.vertices;
        const int64_t area = (int64_t)(v[b].x - v[a].x) * (v[c].y - v[a].y) - (int64_t)(v[b].y - v[a].y) * (v[c].x - v[a].x);
        if (area > 0) rig->mesh.triangles.insert(rig->mesh.triangles.end(), {(uint16_t)a, (uint16_t)b, (uint16_t)c});
    }
};

Pixels Write(int w, int h, const std::function<std::pair<Color, double>(int x, int y)> &at) {
    Pixels p{Format::Color, w, h, std::vector<uint8_t>((size_t)w * h * 4)};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto [c, a] = at(x, y);
            uint8_t *to = &p.bytes[((size_t)y * w + x) * 4];
            for (int i = 0; i < 3; ++i) to[i] = (uint8_t)std::lround(std::clamp((double)c[i], 0.0, 1.0) * 255);
            to[3] = (uint8_t)std::lround(std::clamp(a, 0.0, 1.0) * 255);
        }
    return p;
}

}  // namespace

double HeightOf(const Pixels &picture, const Eye &eye) {
    const Lines lines = LinesOf(picture, eye);
    const Place &a = lines.lash.front(), &b = lines.lash.back();
    Lid lid;
    return LidOf(lines, std::atan2(b[1] - a[1], b[0] - a[0]), {}, &lid) ? lid.height : 0;
}

namespace {

// The lids of the eyes, in the picture's pixels. Null for lines that make no eye.
bool LidsOf(const Pixels &picture, const std::vector<Eye> &eyes, const project::EyeStyle &style, std::vector<Lid> *lids, std::vector<Lines> *lines) {
    for (const Eye &eye : eyes) lines->push_back(LinesOf(picture, eye));
    // The lids go down the face: square to the line through both eyes, or through the corners of the only one.
    const Place a = lines->size() > 1 ? (*lines)[0].middle : (*lines)[0].lash.front(), b = lines->size() > 1 ? (*lines)[1].middle : (*lines)[0].lash.back();
    const double tilt = std::atan2(b[1] - a[1], b[0] - a[0]);
    lids->resize(lines->size());
    for (size_t i = 0; i < lids->size(); ++i)
        if (!LidOf((*lines)[i], tilt, style, &(*lids)[i])) return false;
    // Two eyes do not reach into one another.
    if (lids->size() == 2) {
        const double apart = std::hypot(b[0] - a[0], b[1] - a[1]) + (*lids)[1].from - (*lids)[0].to;
        for (Lid &l : *lids) l.beside = std::clamp(l.beside, 1.0, std::max(1.0, 0.45 * apart));
    }
    return true;
}

// The part of the picture round the eyes, on which everything is worked out.
RECT RoundOf(const Pixels &picture, const std::vector<Lid> &lids, const std::vector<Lines> &lines) {
    double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9, widest = 0;
    for (size_t i = 0; i < lids.size(); ++i) {
        for (const auto *line : {&lines[i].upper, &lines[i].lash, &lines[i].lower})
            for (const Place &p : *line) left = std::min(left, p[0]), top = std::min(top, p[1]), right = std::max(right, p[0]), bottom = std::max(bottom, p[1]);
        widest = std::max(widest, lids[i].width);
    }
    const double room = std::ceil(1.1 * widest) + 8;
    return {std::max(0, (int)std::floor(left - room)), std::max(0, (int)std::floor(top - room)), std::min(picture.width, (int)std::ceil(right + room)),
            std::min(picture.height, (int)std::ceil(bottom + room))};
}

// What each pixel of that part, `w` across, is to the eye nearest it.
struct Spot {
    int lid = 0;
    double u = 0, v = 0, beyond = 0, upper = 0, lash = 0, lower = 0;
};
std::vector<Spot> SpotsOf(const std::vector<Lid> &lids, int w, int h) {
    std::vector<Spot> spots((size_t)w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            double least = 1e9;
            for (size_t i = 0; i < lids.size(); ++i) {
                const Lid &l = lids[i];
                const auto [u, v] = l.In(x + 0.5, y + 0.5);
                const double away = std::hypot(l.Beyond(u), std::max({0.0, l.At(l.upper, u) - v, v - l.At(l.lower, u)}));
                if (away >= least) continue;
                least = away;
                spots[(size_t)y * w + x] = {(int)i, u, v, l.Beyond(u), l.At(l.upper, u), l.At(l.lash, u), l.At(l.lower, u)};
            }
        }
    return spots;
}

// The eyelid is drawn out many times over, so where the lashes are thin the skin's picture is finer than the one it is made
// of, this many times: a power of two, as a picture is made smaller for the screen by halves, and at its own size it is then
// the very same.
int FineOf(const std::vector<Lid> &lids) {
    double thin = 1e9;
    for (const Lid &l : lids) thin = std::min(thin, l.band);
    return thin >= 8 ? 1 : thin >= 4 ? 2 : 4;
}

// How much of a stroke on the skin a pixel takes, 0 to 1 in whole steps of a mask (Reach). All of it as far round an eye as
// its lashes are looked for, which is where the skin they leave behind is put together, and less and less just past that, so
// that a stroke across the end leaves no edge there; over the eye itself, as far as the eyelid comes down.
double Takes(const Spot &s, const std::vector<Lid> &lids, double thickness, int fine) {
    const Lid &l = lids[s.lid];
    if (s.beyond <= 0 && s.v > std::max(s.lash, l.Pressed(s.u, l.LidBottom(s.u), thickness, fine) + 0.5)) return 0;
    const double away = std::hypot(s.beyond, std::max({0.0, s.upper - s.v, s.v - s.lower})), room = std::max(l.up, l.Along()) + 3;
    return std::round(Step(1.4 * room, room, away) * 255) / 255;
}

// Paints a stroke, as much of it as `can` takes, on what was painted before, which grows to hold it. `face` is the skin as it is with
// that, its top left corner at X, Y of the picture.
void Paint(const Stroke &stroke, const Colors &face, const Plane &can, int X, int Y, Repair *repair) {
    if (stroke.points.empty()) return;
    const int w = face.w, h = face.h;
    {
        const int x0 = repair->Any() ? std::min(repair->x, X) : X, y0 = repair->Any() ? std::min(repair->y, Y) : Y;
        const int x1 = repair->Any() ? std::max(repair->x + repair->paint.width, X + w) : X + w, y1 = repair->Any() ? std::max(repair->y + repair->paint.height, Y + h) : Y + h;
        if (!repair->Any() || x0 != repair->x || y0 != repair->y || x1 - x0 != repair->paint.width || y1 - y0 != repair->paint.height) {
            Pixels grown{Format::Color, x1 - x0, y1 - y0, std::vector<uint8_t>((size_t)(x1 - x0) * (y1 - y0) * 4)};
            for (int y = 0; y < repair->paint.height; ++y)
                std::copy_n(&repair->paint.bytes[(size_t)y * repair->paint.width * 4], (size_t)repair->paint.width * 4,
                            &grown.bytes[((size_t)(y + repair->y - y0) * grown.width + repair->x - x0) * 4]);
            *repair = {x0, y0, std::move(grown)};
        }
    }
    const Color one = face.Between(stroke.from.first - X, stroke.from.second - Y);
    const double dx = stroke.from.first - stroke.points[0].first, dy = stroke.from.second - stroke.points[0].second;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double px = X + x + 0.5, py = Y + y + 0.5;
            double away = std::hypot(px - stroke.points[0].first, py - stroke.points[0].second);
            for (size_t i = 0; i + 1 < stroke.points.size(); ++i) {
                const auto &a = stroke.points[i], &b = stroke.points[i + 1];
                const double ux = b.first - a.first, uy = b.second - a.second, length = ux * ux + uy * uy;
                const double t = length > 0 ? std::clamp(((px - a.first) * ux + (py - a.second) * uy) / length, 0.0, 1.0) : 0;
                away = std::min(away, std::hypot(px - a.first - t * ux, py - a.second - t * uy));
            }
            const double inside = stroke.radius * (1 - std::clamp(stroke.softness, 0.0, 1.0));
            const double part = can(x, y) * stroke.strength * (stroke.softness > 0 ? Step(stroke.radius, std::min(inside, stroke.radius - 0.5), away) : std::clamp(stroke.radius - away + 0.5, 0.0, 1.0));
            if (part <= 0) continue;
            const Color c = stroke.clone ? face.Between(px + dx - X, py + dy - Y) : one;
            uint8_t *to = &repair->paint.bytes[((size_t)(Y + y - repair->y) * repair->paint.width + X + x - repair->x) * 4];
            const double was = to[3] / 255.0, now = part + was * (1 - part);
            for (int i = 0; i < 3; ++i) to[i] = (uint8_t)std::lround(std::clamp((c[i] * part + to[i] / 255.0 * was * (1 - part)) / now, 0.0, 1.0) * 255);
            to[3] = (uint8_t)std::lround(now * 255);
        }
}
// Lays what was painted over the skin.
void Over(const Repair &repair, int X, int Y, Colors *face, Plane *painted) {
    for (int y = 0; y < face->h; ++y)
        for (int x = 0; x < face->w; ++x) {
            const int rx = X + x - repair.x, ry = Y + y - repair.y;
            if (rx < 0 || ry < 0 || rx >= repair.paint.width || ry >= repair.paint.height) continue;
            const uint8_t *from = &repair.paint.bytes[((size_t)ry * repair.paint.width + rx) * 4];
            const float part = from[3] / 255.0f;
            for (int i = 0; i < 3; ++i) (*face)(x, y)[i] += (from[i] / 255.0f - (*face)(x, y)[i]) * part;
            (*painted)(x, y) = std::max((*painted)(x, y), part);
        }
}

// --- The iris ---

// An ellipse on the picture: its middle and its half axes, which need not be square to each other.
struct Disc {
    double x = 0, y = 0;
    std::array<double, 2> side{}, under{};
    double back[4]{};  // from the picture to the circle it is made of
    double size = 0;   // the radius of a circle as large

    bool Make(const project::Eye::Iris &iris, double width, double height) {
        x = iris.middle.x * width, y = iris.middle.y * height;
        side = {iris.side.x * width - x, iris.side.y * height - y}, under = {iris.under.x * width - x, iris.under.y * height - y};
        const double d = side[0] * under[1] - side[1] * under[0];
        size = std::sqrt(std::abs(d));
        if (size < 1.5) return false;
        back[0] = under[1] / d, back[1] = -under[0] / d, back[2] = -side[1] / d, back[3] = side[0] / d;
        return true;
    }
    // Where a place is on the circle: how far from its middle, 1 on the outline, and at what angle.
    std::array<double, 2> Round(double px, double py) const {
        const double dx = px - x, dy = py - y, s = back[0] * dx + back[1] * dy, t = back[2] * dx + back[3] * dy;
        return {std::hypot(s, t), std::atan2(t, s)};
    }
    Place Out(double radius, double angle) const {
        const double s = radius * std::cos(angle), t = radius * std::sin(angle);
        return {x + s * side[0] + t * under[0], y + s * side[1] + t * under[1]};
    }
    // How far out of the outline, in pixels; below 0 inside it.
    double Off(double px, double py) const {
        const double dx = px - x, dy = py - y, s = back[0] * dx + back[1] * dy, t = back[2] * dx + back[3] * dy, r = std::max(std::hypot(s, t), 1e-6);
        return (r - 1) * r / std::max(std::hypot(s * back[0] + t * back[2], s * back[1] + t * back[3]), 1e-6);
    }
    // How far it goes from its middle along a direction.
    double Along(double ux, double uy) const { return std::hypot(side[0] * ux + side[1] * uy, under[0] * ux + under[1] * uy); }
};

// Takes the iris of one eye out of `eye`, which is left white there: what is under it is put together of the white beside
// it. `shows` is above 0 where the eye can be seen at all. There the two over one another are what `eye` was, to the last
// step of a colour; elsewhere the iris goes on as it is round its middle.
void TakeIris(const Disc &disc, const Lid &l, int lid, const std::vector<Spot> &spots, const Plane &solid, const Plane &shows, Colors *eye, Colors *iris, Plane *part) {
    const int w = eye->w, h = eye->h;
    const Colors was = *eye;
    const double beyond = std::clamp(0.2 * disc.size, 2.2, 8.0);
    const int x0 = std::max(0, (int)std::floor(l.x - l.width - 3 * disc.size)), x1 = std::min(w, (int)std::ceil(l.x + l.width + 3 * disc.size));
    Plane off(w, h, 1e6f);
    for (int y = 0; y < h; ++y)
        for (int x = x0; x < x1; ++x)
            if (spots[(size_t)y * w + x].lid == lid) off(x, y) = (float)disc.Off(x + 0.5, y + 0.5);

    // The white that shows, as far from the outline as leaves enough of it, and not what colours it at the lids; with none,
    // the lightest of the eye.
    std::vector<int> known, inner;
    for (int i = 0; i < w * h; ++i)
        if (const Spot &s = spots[i]; s.lid == lid && s.beyond <= 0 && s.v > s.lash + 1 && s.v < s.lower - 0.7 - 0.06 * l.height && solid.at[i] > 0.99) inner.push_back(i);
    if (inner.empty()) return;
    for (const double away : {beyond, 0.6 * beyond, 1.3}) {
        known.clear();
        for (const int i : inner)
            if (off.at[i] > away) known.push_back(i);
        if (known.size() > std::max<size_t>(12, inner.size() / 25)) break;
    }
    if (known.size() < 4) {
        known = inner;
        std::sort(known.begin(), known.end(), [&](int p, int q) { return Light(was.at[p]) > Light(was.at[q]); });
        known.resize(std::max<size_t>(1, known.size() / 12));
    }
    // It flows in along the line of the lashes sooner than across it, so that their shadow on the white goes on: worked out
    // where that line is straight, on squares wider than high.
    const double tall = std::max(1.0, l.height / 64), wide = 4 * tall, left = l.from - 1.5 * wide;
    const int across = (int)std::ceil((l.to - l.from) / wide) + 3, down = (int)std::ceil(l.height / tall) + 14;
    constexpr int kOver = 6;
    const auto row = [&](const Spot &s) { return std::clamp((int)std::floor((s.v - s.lash) / tall) + kOver, 0, down - 1); };
    std::vector<std::vector<float>> lights(down);
    for (const int i : known) lights[row(spots[i])].push_back((float)Light(was.at[i]));
    Colors cells(across, down);
    Plane filled(across, down);
    for (const int i : known) {
        // A strand or a line over the white is none of it: darker than what is as far below the lashes.
        const Spot &s = spots[i];
        const int r = row(s), c = std::clamp((int)std::floor((s.u - left) / wide), 0, across - 1);
        std::vector<float> &beside = lights[r];
        if (!beside.empty() && !std::is_sorted(beside.begin(), beside.end())) std::sort(beside.begin(), beside.end());
        if (Light(was.at[i]) < beside[beside.size() * 7 / 10] - 0.1) continue;
        for (int n = 0; n < 3; ++n) cells(c, r)[n] += was.at[i][n];
        filled(c, r) += 1;
    }
    for (size_t i = 0; i < cells.at.size(); ++i)
        if (filled.at[i] > 0) {
            for (float &v : cells.at[i]) v /= filled.at[i];
            filled.at[i] = std::min(1.0f, filled.at[i] / 2);
        }
    Colors white = Flow(cells, filled);
    Blur(&white, 0.8);
    const auto under = [&](const Spot &s) { return white.Between((s.u - left) / wide, (s.v - s.lash) / tall + kOver); };

    // What is the iris's: all within its outline, and round it what stands out from the white and hangs together with it. At
    // the lids that is their shade too, which stays at them as the iris goes (Look).
    Plane own(w, h);
    {
        std::vector<int> next;
        for (int i = 0; i < w * h; ++i)
            if (off.at[i] < 0.8f) own.at[i] = 1, next.push_back(i);
        while (!next.empty()) {
            const int i = next.back(), x = i % w, y = i / w;
            next.pop_back();
            for (int j = -1; j <= 1; ++j)
                for (int k = -1; k <= 1; ++k) {
                    const int X = x + k, Y = y + j, n = Y * w + X;
                    if (X < 0 || Y < 0 || X >= w || Y >= h || own.at[n] > 0 || off.at[n] >= beyond) continue;
                    const Spot &s = spots[n];
                    if (s.v <= s.lash - 3 || s.v >= s.lower + 2) continue;
                    const Color c = under(s);
                    if (std::max({std::abs(c[0] - was.at[n][0]), std::abs(c[1] - was.at[n][1]), std::abs(c[2] - was.at[n][2])}) <= 0.05f) continue;
                    own.at[n] = (float)Step(beyond, 0.55 * beyond, off.at[n]);
                    if (own.at[n] > 0) next.push_back(n);
                }
        }
    }

    // What the lids cover of it: at each distance from its middle, what shows nearest by angle.
    const int rings = std::clamp((int)(1.5 * disc.size), 6, 96), turns = std::clamp((int)(9 * disc.size), 36, 576);
    constexpr double kTurn = 2 * 3.14159265358979323846;
    Colors round(turns, rings);
    {
        std::vector<char> any(rings);
        for (int r = 0; r < rings; ++r) {
            std::vector<char> seen(turns);
            std::vector<Color> there(turns);
            for (int t = 0; t < turns; ++t) {
                const Place p = disc.Out((r + 0.5) / rings, (t + 0.5) / turns * kTurn);
                const int x = (int)std::floor(p[0]), y = (int)std::floor(p[1]);
                if (x < 1 || y < 1 || x + 1 >= w || y + 1 >= h) continue;
                const Spot &s = spots[(size_t)y * w + x];
                if (s.lid != lid || s.beyond > 0 || s.v < s.lash + 1.5 || s.v > s.lower - 1 || solid(x, y) < 0.99 || off(x, y) > -0.3f) continue;
                seen[t] = any[r] = 1;
                there[t] = was.Between(p[0], p[1]);
            }
            if (!any[r]) continue;
            std::vector<int> before(turns, 1 << 20), after(turns, 1 << 20);
            for (int n = 0, d = 1 << 20; n < 2 * turns; ++n) d = seen[n % turns] ? 0 : d + 1, before[n % turns] = d;
            for (int n = 2 * turns - 1, d = 1 << 20; n >= 0; --n) d = seen[n % turns] ? 0 : d + 1, after[n % turns] = d;
            for (int t = 0; t < turns; ++t) {
                const Color &a = there[(t - before[t] + 2 * turns) % turns], &b = there[(t + after[t]) % turns];
                const double k = before[t] + after[t] > 0 ? (double)before[t] / (before[t] + after[t]) : 0;
                for (int n = 0; n < 3; ++n) round(t, r)[n] = (float)(a[n] * (1 - k) + b[n] * k);
            }
        }
        // A ring of which nothing shows is as the nearest.
        for (int r = 0; r < rings; ++r) {
            if (any[r]) continue;
            for (int d = 1; d < rings; ++d) {
                const int n = r + d < rings && any[r + d] ? r + d : r - d >= 0 && any[r - d] ? r - d : -1;
                if (n < 0) continue;
                for (int t = 0; t < turns; ++t) round(t, r) = round(t, n);
                break;
            }
        }
    }

    for (int y = 0; y < h; ++y)
        for (int x = x0; x < x1; ++x) {
            const double away = off(x, y);
            const Spot &s = spots[(size_t)y * w + x];
            if (s.lid != lid || away > std::max(beyond, 1.5)) continue;
            const auto [radius, angle] = disc.Round(x + 0.5, y + 0.5);
            const double turn = angle < 0 ? angle + kTurn : angle;
            const Color &c = was(x, y);
            Color &to = (*iris)(x, y);
            if (shows(x, y) <= 0) {
                // Never seen where it is now, but it may be further on.
                to = round.Between(std::clamp(turn / kTurn * turns, 0.5, turns - 0.5), std::min(radius, 1.0) * rings);
                (*part)(x, y) = (float)std::clamp(0.5 - away, 0.0, 1.0);
                if (off(x, y) < beyond) (*eye)(x, y) = under(s);
                continue;
            }
            if (own(x, y) <= 0) continue;
            Color &below = (*eye)(x, y);
            const Color fill = under(s);
            for (int n = 0; n < 3; ++n) below[n] = c[n] + (fill[n] - c[n]) * own(x, y);
            double a = 1;
            if (away > -1.2) {
                // At the outline it is in part the white: as far as the way from that to what is just inside goes.
                const Place p = disc.Out(std::max(0.2, 1 - 1.8 / disc.size), angle);
                const Color rim = was.Between(p[0], p[1]);
                double along = 0, length = 0;
                for (int n = 0; n < 3; ++n) along += (c[n] - below[n]) * (rim[n] - below[n]), length += (rim[n] - below[n]) * (rim[n] - below[n]);
                a = std::max(std::clamp(along / std::max(length, 1e-3), 0.0, 1.0) * std::min(1.0, 2.0 * own(x, y)), Least(c, below));
            }
            (*part)(x, y) = (float)a;
            if (a <= 0) { to = c; continue; }
            for (int n = 0; n < 3; ++n) to[n] = (float)std::clamp((c[n] - (1 - a) * below[n]) / a, 0.0, 1.0);
        }
}

// How an eye's iris goes as it looks about, in the lid's frame, for a whole turn of the gaze to one side or up: where it
// meets a lid it slides along that, and further in it goes by itself.
struct Look {
    double across = 0, up = 0;         // how far, in pixels
    double room = 1;                   // from a lid to where it goes freely
    double upper = 0, lower = 0;       // whether it meets the lids: 0 to 1
    std::array<double, 2> Across(const Lid &l, double u, double v) const {
        const auto [a, b] = Held(l, u, v);
        // Along a lid that rises more steeply than this it would leave the eye.
        const auto slide = [&](const std::vector<double> &line) { return std::clamp((l.At(line, u + across) - l.At(line, u - across)) / 2, -across, across); };
        return {across, a * slide(l.lash) + b * slide(l.lower)};
    }
    std::array<double, 2> Up(const Lid &l, double u, double v) const {
        const auto [a, b] = Held(l, u, v);
        return {0, -up * (1 - a - b)};
    }
private:
    std::array<double, 2> Held(const Lid &l, double u, double v) const {
        const double lash = l.At(l.lash, u), low = l.At(l.lower, u), near_ = std::max(std::min(room, 0.48 * (low - lash)), 0.01);
        const double a = upper * Step(near_, 0, v - lash), b = lower * Step(near_, 0, low - v), sum = std::max(1.0, a + b);
        return {a / sum, b / sum};
    }
};

}  // namespace

std::vector<rig::Shape> Shapes(const rig::Mesh &mesh, const Pixels &picture, const std::vector<Eye> &eyes, const project::EyeStyle &style) {
    std::vector<Lid> lids;
    std::vector<Lines> lines;
    std::vector<rig::Shape> out;
    if (picture.width < 1 || picture.height < 1 || eyes.empty() || eyes.size() > project::kMostEyes || !LidsOf(picture, eyes, style, &lids, &lines)) return out;
    const double across = (double)mesh.width / picture.width, down = (double)mesh.height / picture.height;
    for (size_t i = 0; i < lids.size(); ++i) {
        const Lid &l = lids[i];
        rig::Shape shape;
        shape.id = kOnFigure[i];
        // The skin above gives way as far as to the brow, about as high again as the eye is open.
        const double above = 1.2 * l.height + l.band + 4, below = l.Below();
        for (size_t n = 0; n < mesh.vertices.size(); ++n) {
            const auto [u, v] = l.In(mesh.vertices[n].x / across, mesh.vertices[n].y / down);
            const double aside = Step(1, 0, l.Beyond(u) / std::max(l.beside, 1.0));
            if (aside <= 0) continue;
            const double at = std::clamp(u, l.from, l.to), upper = l.At(l.upper, at), lash = l.At(l.lash, at), lower = l.At(l.lower, at), closed = l.At(l.closed, at);
            const double band = (lash - upper) * style.thickness, thin = 0.06 * (lower - lash);
            double to = v;
            if (v <= upper - above || v >= lower + below) continue;
            if (v < upper) to = v + (closed - band - upper) * Step(1, 0, (upper - v) / above);
            else if (v < lash) to = closed - (lash - v) * style.thickness;
            else if (v < lower) to = closed + (v - lash) / std::max(lower - lash, 1e-6) * thin;
            else to = v + (closed + thin - lower) * Step(1, 0, (v - lower) / below);
            const Place p = l.Out(u, v + (to - v) * aside);
            const rig::Shape::Move m{(uint16_t)n, (int16_t)std::lround(std::clamp(p[0] * across - mesh.vertices[n].x, -1.0 * rig::kUnits, 1.0 * rig::kUnits)),
                                     (int16_t)std::lround(std::clamp(p[1] * down - mesh.vertices[n].y, -1.0 * rig::kUnits, 1.0 * rig::kUnits))};
            if (m.x || m.y) shape.moves.push_back(m);
        }
        if (!shape.moves.empty()) out.push_back(std::move(shape));
    }
    return out;
}

Pixels Reach(const Pixels &picture, const std::vector<Eye> &eyes, const project::EyeStyle &style, RECT *area) {
    std::vector<Lid> lids;
    std::vector<Lines> lines;
    if (!animelogon::scenedraft::Valid(picture) || picture.format != Format::Color || eyes.empty() || eyes.size() > project::kMostEyes || !LidsOf(picture, eyes, style, &lids, &lines)) return {};
    *area = RoundOf(picture, lids, lines);
    const int w = area->right - area->left, h = area->bottom - area->top, fine = FineOf(lids);
    if (w < 8 || h < 8) return {};
    for (Lid &l : lids) l.x -= area->left, l.y -= area->top;
    Pixels reach{Format::Mask, w, h, std::vector<uint8_t>((size_t)w * h)};
    const std::vector<Spot> spots = SpotsOf(lids, w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (picture.bytes[((size_t)(y + area->top) * picture.width + x + area->left) * 4 + 3] > 0)
                reach.bytes[(size_t)y * w + x] = (uint8_t)std::lround(Takes(spots[(size_t)y * w + x], lids, style.thickness, fine) * 255);
    return reach;
}

Pixels Round(const Pixels &picture, const std::vector<Eye> &eyes) {
    // A quarter of the picture's size says where well enough.
    const int w = std::max(1, picture.width / 4), h = std::max(1, picture.height / 4);
    Pixels p{Format::Mask, w, h, std::vector<uint8_t>((size_t)w * h)};
    for (const Eye &eye : eyes) {
        double left = 1, top = 1, right = 0, bottom = 0;
        for (const auto *line : {&eye.upper, &eye.lash, &eye.lower})
            for (const Eye::Point &q : *line) left = std::min(left, q.x), right = std::max(right, q.x), top = std::min(top, q.y), bottom = std::max(bottom, q.y);
        for (const Eye::Point &q : eye.corners) left = std::min(left, q.x), right = std::max(right, q.x), top = std::min(top, q.y), bottom = std::max(bottom, q.y);
        left *= w, right *= w, top *= h, bottom *= h;
        const double room = 0.25 * (right - left) + 2;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const double off = std::hypot(std::max({0.0, left - x - 0.5, x + 0.5 - right}), std::max({0.0, top - y - 0.5, y + 0.5 - bottom}));
                uint8_t &to = p.bytes[(size_t)y * w + x];
                to = std::max(to, (uint8_t)std::lround(255 * Step(2 * room, room, off)));
            }
    }
    return p;
}

// How far up from the lash line, in pixels, the eye below may show in the lashes' edge.
constexpr double kEdge = 2.5;

bool Make(const Pixels &picture, const std::vector<Eye> &eyes, const project::EyeStyle &style, Made *out, std::wstring *why, Repair *repair, const Stroke *stroke) {
    const auto fail = [&](const wchar_t *s) {
        if (why) *why = s;
        return false;
    };
    if (!animelogon::scenedraft::Valid(picture) || picture.format != Format::Color || eyes.empty() || eyes.size() > project::kMostEyes) return fail(L"no eyes to make");
    std::vector<Lines> lines;
    std::vector<Lid> lids;
    if (!LidsOf(picture, eyes, style, &lids, &lines)) return fail(L"the eye's lines have no length or no height");

    const RECT about = RoundOf(picture, lids, lines);
    double widest = 0;
    for (const Lid &l : lids) widest = std::max(widest, l.width);
    const int X = about.left, Y = about.top, w = about.right - X, h = about.bottom - Y;
    if (w < 8 || h < 8) return fail(L"the eye is outside the picture");
    for (Lid &l : lids) l.x -= X, l.y -= Y;
    // The irises, and how they go: both by the same part of their size, so that the eyes look at one place.
    std::vector<std::optional<Disc>> discs(lids.size());
    std::vector<Look> looks(lids.size());
    double past = 0;  // how far what shows of one goes beyond a corner
    if (style.gaze) {
        double rise = 0.17;
        for (size_t i = 0; i < lids.size(); ++i) {
            Disc d;
            if (!eyes[i].iris || !d.Make(*eyes[i].iris, picture.width, picture.height)) continue;
            d.x -= X, d.y -= Y;
            discs[i] = d;
            rise = std::min(rise, 0.09 * lids[i].height / d.Along(lids[i].cosine, lids[i].sine));
        }
        for (size_t i = 0; i < lids.size(); ++i) {
            if (!discs[i]) continue;
            const Lid &l = lids[i];
            const double wide = discs[i]->Along(l.cosine, l.sine), high = discs[i]->Along(-l.sine, l.cosine);
            const auto [u, v] = l.In(discs[i]->x, discs[i]->y);
            Look &k = looks[i];
            k.across = 0.3 * style.reach * wide, k.up = rise * style.reach * wide;
            k.room = std::max({2.0, 3 * k.up, 0.8 * k.across});
            const auto meets = [&](double gap) { return Step(0.15 * l.height + 1, 0.03 * l.height, gap); };
            k.upper = meets(v - high - l.At(l.lash, u)), k.lower = meets(l.At(l.lower, u) - v - high);
            past = std::max(past, std::clamp(std::max(l.from - (u - wide - k.across), u + wide + k.across - l.to), 0.0, k.across));
        }
    }
    const bool gaze = std::any_of(discs.begin(), discs.end(), [](const auto &d) { return d.has_value(); });
    Colors seen(w, h);
    Plane solid(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t *from = &picture.bytes[((size_t)(y + Y) * picture.width + x + X) * 4];
            for (int i = 0; i < 3; ++i) seen(x, y)[i] = from[i] / 255.0f;
            solid(x, y) = from[3] / 255.0f;
        }

    const std::vector<Spot> spots = SpotsOf(lids, w, h);
    const auto spot = [&](int x, int y) -> const Spot & { return spots[(size_t)y * w + x]; };

    // The skin: what most of the pixels just below the eye are, and what is like it round the eye. Its colours flow in
    // under the eye: what stands out from that is lashes, lines or hair.
    Plane skin(w, h);
    std::vector<Color> tones;
    for (size_t i = 0; i < lids.size(); ++i) {
        const Lid &l = lids[i];
        std::vector<Color> below;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const Spot &s = spot(x, y);
                if (s.lid == (int)i && s.beyond <= 0 && s.v > s.lower + 0.12 * l.height + 1.5 && s.v < s.lower + 0.7 * l.height + 4 && solid(x, y) > 0.99) below.push_back(seen(x, y));
            }
        if (below.empty()) return fail(L"no skin below the eye");
        Color best = below[0];
        size_t most = 0;
        for (size_t n = 0; n < below.size(); n += std::max<size_t>(1, below.size() / 200)) {
            const size_t alike = (size_t)std::count_if(below.begin(), below.end(), [&](const Color &c) { return Apart(c, below[n]) < 0.09; });
            if (alike > most) most = alike, best = below[n];
        }
        Color mean{};
        float n = 0;
        for (const Color &c : below)
            if (Apart(c, best) < 0.09) {
                for (int k = 0; k < 3; ++k) mean[k] += c[k];
                ++n;
            }
        for (float &v : mean) v /= n;
        tones.push_back(mean);
    }
    Plane eyesOver(w, h);  // the eyes with their lashes
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Spot &s = spot(x, y);
            eyesOver(x, y) = s.beyond <= 0 && s.v > s.upper - 1 && s.v < s.lower + 1;
        }
    const Plane round = Grown(eyesOver, 2);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Color &c = seen(x, y), &t = tones[spot(x, y).lid];
            // Skin in shade is darker; of another hue it is something else.
            const double light = Light(c) / std::max(Light(t), 0.05);
            Color lit = t;
            for (float &v : lit) v *= (float)light;
            skin(x, y) = round(x, y) <= 0 && solid(x, y) > 0.99 && light > 0.82 && light < 1.12 && Apart(c, lit) < 0.06;
        }
    {
        // A lone pixel between strands is no skin.
        Plane least = skin;
        for (int y = 1; y + 1 < h; ++y)
            for (int x = 1; x + 1 < w; ++x) {
                float sum = 0;
                for (int j = -1; j <= 1; ++j)
                    for (int i = -1; i <= 1; ++i) sum += skin(x + i, y + j);
                least(x, y) = sum >= 7 ? skin(x, y) : 0;
            }
        skin = std::move(least);
    }
    Colors smooth = Flow(seen, skin);
    Blur(&smooth, 1.5 + 0.02 * widest);

    // The lashes' colour: what the darkest of the band are.
    std::vector<Color> inks;
    for (size_t i = 0; i < lids.size(); ++i) {
        std::vector<Color> band;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (const Spot &s = spot(x, y); s.lid == (int)i && s.beyond <= 0 && s.v >= s.upper && s.v <= s.lash) band.push_back(seen(x, y));
        Color mean{};
        if (band.empty()) band.push_back({0, 0, 0});
        std::sort(band.begin(), band.end(), [](const Color &p, const Color &q) { return Light(p) < Light(q); });
        const size_t n = std::max<size_t>(1, band.size() * 2 / 5);
        for (size_t k = 0; k < n; ++k)
            for (int c = 0; c < 3; ++c) mean[c] += band[k][c] / (float)n;
        inks.push_back(mean);
    }
    // How much of a pixel is lashes over skin, if it is nothing else.
    Plane inked(w, h), stands(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Color &c = seen(x, y), &under = smooth(x, y), &ink = inks[spot(x, y).lid];
            double along = 0, length = 0;
            for (int i = 0; i < 3; ++i) along += (c[i] - under[i]) * (ink[i] - under[i]), length += (ink[i] - under[i]) * (ink[i] - under[i]);
            const double part = std::clamp(along / std::max(length, 1e-4), 0.0, 1.0);
            Color blend;
            for (int i = 0; i < 3; ++i) blend[i] = (float)(under[i] + part * (ink[i] - under[i]));
            const double off = Apart(c, blend) / std::max(std::sqrt(length), 0.1);
            inked(x, y) = (float)(part * Step(0.45, 0.15, off));
            stands(x, y) = (float)Least(c, under);
        }

    // Above the band and beside the corners: what runs on from the band for a little way and ends is lashes; what goes on
    // and on is hair or a line of the face, and stays. Ways are followed from the band through what stands out; whoever is
    // still under way well beyond where lashes reach has come along something that stays.
    Plane lashes(w, h), stays(w, h);
    {
        std::vector<float> away((size_t)w * h, 1e9f);
        std::vector<int> came((size_t)w * h, -1);
        using Next = std::pair<float, int>;
        std::priority_queue<Next, std::vector<Next>, std::greater<>> queue;
        for (int y = 1; y + 1 < h; ++y)
            for (int x = 1; x + 1 < w; ++x) {
                const Spot &s = spot(x, y);
                if (s.beyond <= 0 && s.v >= s.upper && s.v <= s.lash && inked(x, y) > 0.3) away[(size_t)y * w + x] = 0, queue.push({0.0f, y * w + x});
            }
        const auto reach = [&](int i) { return lids[spots[i].lid].up; };
        std::vector<int> far_;
        while (!queue.empty()) {
            const auto [d, i] = queue.top();
            queue.pop();
            if (d > away[i]) continue;
            if (d > 1.5 * reach(i)) { far_.push_back(i); continue; }
            const int x = i % w, y = i / w;
            for (int j = -1; j <= 1; ++j)
                for (int k = -1; k <= 1; ++k) {
                    const int px = x + k, py = y + j, n = py * w + px;
                    if ((!j && !k) || px < 1 || py < 1 || px + 1 >= w || py + 1 >= h) continue;
                    const Spot &s = spots[n];
                    if (s.beyond <= 0 && s.v > s.upper) continue;  // the band and the eye itself
                    if (stands(px, py) < 0.14) continue;
                    const float to = d + (j && k ? 1.414f : 1.0f);
                    if (to < away[n]) away[n] = to, came[n] = i, queue.push({to, n});
                }
        }
        for (const int i : far_)
            for (int at = i; at >= 0; at = came[at]) {
                if (stays.at[at] > 0) break;
                stays.at[at] = 1;
            }
        // As wide as it stands out, for a little to either side.
        const Plane wide = Grown(stays, 2.3);
        Plane tips(w, h), band(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = (size_t)y * w + x;
                const Spot &s = spots[i];
                const Lid &l = lids[s.lid];
                band.at[i] = s.beyond <= 0 && s.v > s.upper && s.v <= s.lash;
                if (s.beyond <= 0 && s.v > s.upper) continue;
                if (s.beyond <= l.beside && away[i] <= l.up && (wide.at[i] <= 0 || away[i] < 0.4 * l.up)) tips.at[i] = (float)(Step(0.1, 0.3, inked.at[i]) * Step(1, 0.75, away[i] / l.up));
            }
        // What is cut off from the band by something that stays is no lash either.
        {
            std::vector<int> next;
            Plane kept(w, h);
            for (int i = 0; i < w * h; ++i)
                if (band.at[i] > 0) next.push_back(i);
            while (!next.empty()) {
                const int i = next.back(), x = i % w, y = i / w;
                next.pop_back();
                for (int j = -1; j <= 1; ++j)
                    for (int k = -1; k <= 1; ++k) {
                        const int px = x + k, py = y + j;
                        if (px < 0 || py < 0 || px >= w || py >= h || kept(px, py) > 0 || tips(px, py) < 0.15f) continue;
                        kept(px, py) = 1, next.push_back(py * w + px);
                    }
            }
            for (size_t i = 0; i < kept.at.size(); ++i) tips.at[i] *= kept.at[i];
        }
        // Right at the band whatever lies along it goes with it, of any colour, a line or a shade: less and less of it
        // further off. `lashes` is how much of what stands out there goes; what does not go stays in the skin.
        const std::vector<float> off = Off(band);
        const Plane whole = Grown(tips, 1);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = (size_t)y * w + x;
                const Spot &s = spots[i];
                if (band.at[i] > 0) lashes.at[i] = 1;
                else if (s.beyond <= 0 && s.v > s.upper) continue;
                else
                    lashes.at[i] = std::max({tips.at[i], 0.8f * whole.at[i], (float)Step(lids[s.lid].Along(), 0.5 * lids[s.lid].Along(), off[i])});
            }
    }

    // The face without its eyes.
    Plane hole(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Spot &s = spot(x, y);
            hole(x, y) = (s.beyond <= 0 && s.v > s.upper - 0.5 && s.v < s.lower + 0.5) || lashes(x, y) > 0.3f;
        }
    hole = Grown(hole, 1);
    Colors face = smooth;
    if (style.strands) {
        Plane taken(w, h, 1);
        const Plane near_ = Grown(eyesOver, 3);
        for (size_t i = 0; i < taken.at.size(); ++i) taken.at[i] = near_.at[i] <= 0 && lashes.at[i] <= 0 && solid.at[i] > 0.99;
        Plane known(w, h);
        for (size_t i = 0; i < known.at.size(); ++i) known.at[i] = hole.at[i] <= 0 && solid.at[i] > 0.99;
        face = Alike(seen, hole, taken, Flow(seen, known));
    }
    for (size_t i = 0; i < face.at.size(); ++i)
        if (hole.at[i] <= 0) face.at[i] = seen.at[i];
    // And what the person painted on it.
    Plane painted(w, h);
    const Colors plain = face;
    if (repair && repair->Any()) Over(*repair, X, Y, &face, &painted);
    if (repair && stroke) {
        Plane can(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) can(x, y) = solid(x, y) > 0 ? (float)Takes(spot(x, y), lids, style.thickness, FineOf(lids)) : 0;
        Paint(*stroke, face, can, X, Y, repair);
        face = plain;
        Over(*repair, X, Y, &face, &painted);
    }
    // What was painted over above the eye goes with the lashes, so that the open eye is still as it was.
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (const Spot &s = spot(x, y); painted(x, y) > 0 && (s.beyond > 0 || s.v <= s.lash)) lashes(x, y) = std::max(lashes(x, y), painted(x, y)), hole(x, y) = 1;

    // The eye goes on past the lids: near the lower one as it is painted, so that nothing shows where it ends.
    Plane open(w, h), inner(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Spot &s = spot(x, y);
            open(x, y) = s.beyond <= 0 && s.v > s.lash && s.v < s.lower;
            inner(x, y) = s.beyond <= 0 && s.v > s.lash + 1 && s.v < s.lower - 0.5;
        }
    const Colors on = Flow(seen, inner);
    // The skin covers what goes beyond a corner, and the eye ends under that.
    const double around = std::max(4.0, std::min(std::ceil(past + 2), 0.5 * widest));
    const Plane nearly = Grown(open, 2.3), reaches = Grown(open, around + 1), rim = Grown(open, around);
    Colors eye = on;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            // Where no lashes lie over it nothing else makes up for another colour, and the skin there is not whole.
            if (const Spot &s = spot(x, y); open(x, y) > 0 || (nearly(x, y) > 0 && s.v > s.lash) || lashes(x, y) <= 0) eye(x, y) = seen(x, y);
    // Under the edge of the lashes it is what it is right below them, not all that flows in there: that edge is in part
    // the eye, which is taken out of it again.
    const auto edge = [&](const Spot &s) { return s.beyond <= 0 && s.v > s.upper && s.v <= s.lash ? Step(kEdge, kEdge - 1, s.lash - s.v) : 0.0; };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Spot &s = spot(x, y);
            const double near_ = edge(s);
            if (near_ <= 0 || s.lower - s.lash < 3) continue;
            const Place p = lids[s.lid].Out(s.u, s.lash + 1.5);
            const Color below = seen.Between(p[0], p[1]);
            for (int i = 0; i < 3; ++i) eye(x, y)[i] = (float)(eye(x, y)[i] + near_ * (below[i] - eye(x, y)[i]));
        }

    // How far round the eyes the skin is needed: over what the fill took away, and over what the lower lid draws along.
    Plane needed = hole;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Spot &s = spot(x, y);
            const Lid &l = lids[s.lid];
            if (s.beyond <= 2 && s.v > s.lower - 1 && s.v < s.lower + l.Below() + 1) needed(x, y) = 1;
            needed(x, y) = std::max(needed(x, y), rim(x, y));
        }
    {
        const Plane a1 = Grown(needed, 3), a2 = Grown(needed, 4), a3 = Grown(needed, 5);
        for (size_t i = 0; i < needed.at.size(); ++i) needed.at[i] = (needed.at[i] + a1.at[i] + a2.at[i] + a3.at[i]) / 4;
    }

    // The skin's picture: the face, the pressed eyelid, and nothing where the eye is seen.
    const int fine = FineOf(lids), fw = w * fine, fh = h * fine;
    Colors base(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) for (int i = 0; i < 3; ++i) base(x, y)[i] = seen(x, y)[i] + (face(x, y)[i] - seen(x, y)[i]) * lashes(x, y);
    const Colors bases = Finer(base, fine);
    Colors ring(fw, fh);
    Plane ringed(fw, fh);
    for (int y = 0; y < fh; ++y)
        for (int x = 0; x < fw; ++x) {
            const double X0 = (x + 0.5) / fine, Y0 = (y + 0.5) / fine;
            const Lid &l = lids[spot(x / fine, y / fine).lid];
            const auto [u, v] = l.In(X0, Y0);
            ring(x, y) = bases(x, y);
            double alpha = needed(x / fine, y / fine);
            if (const double from = l.LidTop(u), to = l.LidBottom(u), lower = l.At(l.lower, u); l.Beyond(u) <= 0 && v > from && v < lower + 1) {
                if (v < lower - 1) {
                    const Place p = l.Out(u, l.Pressed(u, v, style.thickness, fine));
                    ring(x, y) = face.Between(p[0], p[1]);
                }
                alpha = std::min(alpha, std::max(std::clamp((to - v) * fine + 0.5, 0.0, 1.0), std::clamp((v - lower) * fine + 1, 0.0, 1.0)));
            }
            ringed(x, y) = (float)alpha;
        }
    // As it is drawn at the size of the picture.
    Colors shown(w, h);
    Plane cover(w, h);
    for (int y = 0; y < fh; ++y)
        for (int x = 0; x < fw; ++x) {
            const float part = ringed(x, y) / (float)(fine * fine);
            for (int i = 0; i < 3; ++i) shown(x / fine, y / fine)[i] += ring(x, y)[i] * part;
            cover(x / fine, y / fine) += part;
        }

    // The lashes: as much of each pixel as it takes to have the picture again over the other two.
    Colors ink(w, h);
    Plane inky(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Spot &s = spot(x, y);
            const Color &c = seen(x, y);
            Color under = c;
            const double e = reaches(x, y), r = cover(x, y);
            for (int i = 0; i < 3; ++i) {
                const double v = e > 0 ? eye(x, y)[i] * e + c[i] * (1 - e) : c[i];
                under[i] = (float)(shown(x, y)[i] + v * (1 - r));
            }
            double part = 0;
            if (s.beyond <= 0 && s.v > s.upper && s.v <= s.lash) {
                // In the band: what stands out from the face there, whole where that is nearly all of it, and sooner what is
                // lighter than the face: the eye shining through, of which no tint is to be left.
                const double out_ = std::max((double)inked(x, y), Least(c, face(x, y)));
                part = std::max(out_, Light(c) > Light(face(x, y)) ? Step(0.02, 0.1, out_) : Step(0.35, 0.75, out_)) * std::clamp(s.lash - s.v + 0.5, 0.0, 1.0);
                // Its last pixels are in part the eye below, not the face: only the rest of them is lashes, or the closed
                // line has an edge of the iris's colour.
                if (const double last = edge(s); last > 0) {
                    const Color &mark = inks[s.lid], &below = eye(x, y);
                    double along = 0, length = 0;
                    for (int i = 0; i < 3; ++i) along += (c[i] - below[i]) * (mark[i] - below[i]), length += (mark[i] - below[i]) * (mark[i] - below[i]);
                    // Of a colour that is neither, nor one into the other, it is a line in the lashes, and stays theirs.
                    const double at = std::clamp(along / std::max(length, 1e-4), 0.0, 1.0);
                    Color blend;
                    for (int i = 0; i < 3; ++i) blend[i] = (float)(below[i] + at * (mark[i] - below[i]));
                    const double other = Step(0.1, 0.3, Apart(c, blend) / std::max(std::sqrt(length), 0.1));
                    const double share = std::max({Step(0.1, 1, at), other, Least(c, under)});
                    part = std::min(part, share + (1 - share) * (1 - last));
                }
            }
            // Nothing along the lower lid, which goes another way; above, also where the pressed eyelid begins over them.
            if (lashes(x, y) > 0 || s.v <= s.lash) part = std::max(part, Least(c, under));
            if (part <= 0) {
                ink(x, y) = c;
                continue;
            }
            for (int i = 0; i < 3; ++i) ink(x, y)[i] = (float)std::clamp((c[i] - (1 - part) * under[i]) / part, 0.0, 1.0);
            inky(x, y) = (float)part;
        }

    // The irises, out of the eye. It shows through the edge of the lashes too, and a little round where it shows, as the
    // pixels of a larger screen are mixed from both.
    Colors iris = eye;
    Plane irises(w, h);
    if (gaze) {
        Plane shows(w, h);
        for (size_t i = 0; i < shows.at.size(); ++i) shows.at[i] = reaches.at[i] > 0 && cover.at[i] < 0.999f && inky.at[i] < 0.999f;
        shows = Grown(shows, 1);
        const Colors untaken = eye;
        for (size_t i = 0; i < lids.size(); ++i)
            if (discs[i]) TakeIris(*discs[i], lids[i], (int)i, spots, solid, shows, &eye, &iris, &irises);
        // What goes beyond a corner stays under the skin: what would come out on its far side is not theirs, and where it
        // can be seen through the lashes it stays the eye's.
        Plane bare(w, h);
        for (size_t i = 0; i < bare.at.size(); ++i) {
            const Spot &s = spots[i];
            bare.at[i] = cover.at[i] < 0.99f && !(s.beyond <= 0 && s.v > s.upper && s.v < s.lower + 1);
        }
        bare = Grown(bare, 1.5);
        Plane gone(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                if (irises(x, y) <= 0 || open(x, y) > 0) continue;
                const Spot &s = spot(x, y);
                const Lid &l = lids[s.lid];
                const auto a = looks[s.lid].Across(l, s.u, s.v), b = looks[s.lid].Up(l, s.u, s.v);
                for (int n = 0; n < 15 && gone(x, y) <= 0; ++n) {
                    const double side = n % 5 / 2.0 - 1, rise = n / 5 - 1;
                    const Place p = l.Out(s.u + side * a[0] + rise * b[0], s.v + side * a[1] + rise * b[1]);
                    const int X1 = (int)std::floor(p[0]), Y1 = (int)std::floor(p[1]);
                    gone(x, y) = X1 < 0 || Y1 < 0 || X1 >= w || Y1 >= h || bare(X1, Y1) > 0;
                }
            }
        // It ends little by little there, or a line would show on a screen larger than the picture, where the pixels beside
        // one another are mixed. The two over one another stay what they were, and the eye as white as that leaves it: what
        // stays dark of it is seen once the iris has gone to the other side.
        const Plane one = Grown(gone, 1), two = Grown(gone, 2);
        for (size_t i = 0; i < gone.at.size(); ++i) {
            const float less = irises.at[i] * (gone.at[i] > 0 ? 0 : one.at[i] > 0 ? 0.4f : two.at[i] > 0 ? 0.7f : 1);
            if (less >= irises.at[i]) continue;
            if (shows.at[i] > 0)
                for (int n = 0; n < 3; ++n) {
                    const float c = untaken.at[i][n];
                    float &white = eye.at[i][n], &of = iris.at[i][n];
                    white = std::clamp(white, std::max(0.0f, (c - less) / (1 - less)), std::min(1.0f, c / (1 - less)));
                    if (less > 0) of = std::clamp((c - (1 - less) * white) / less, 0.0f, 1.0f);
                }
            irises.at[i] = less;
        }
    }

    // The area the three lie over.
    int x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (cover(x, y) > 0 || inky(x, y) > 0) x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
    x0 = std::max(0, x0 - 2), y0 = std::max(0, y0 - 2), x1 = std::min(w, x1 + 2), y1 = std::min(h, y1 + 2);
    if (x1 - x0 < 4 || y1 - y0 < 4) return fail(L"the eye is too small");
    const int aw = x1 - x0, ah = y1 - y0;
    Made made;
    made.area = {X + x0, Y + y0, X + x1, Y + y1};
    const auto own = [&](int x, int y) { return solid(x + x0, y + y0); };
    made.eye = Write(aw, ah, [&](int x, int y) { return std::pair{eye(x + x0, y + y0), (double)reaches(x + x0, y + y0) * own(x, y)}; });
    made.skin = Write(aw * fine, ah * fine, [&](int x, int y) { return std::pair{ring(x + x0 * fine, y + y0 * fine), (double)ringed(x + x0 * fine, y + y0 * fine) * own(x / fine, y / fine)}; });
    made.lashes = Write(aw, ah, [&](int x, int y) { return std::pair{ink(x + x0, y + y0), (double)inky(x + x0, y + y0)}; });
    if (gaze) made.iris = Write(aw, ah, [&](int x, int y) { return std::pair{iris(x + x0, y + y0), (double)irises(x + x0, y + y0) * reaches(x + x0, y + y0) * own(x, y)}; });

    // The meshes: columns across each eye, whose rows lie along its lines, and what the closing does to each point.
    const double longer = std::max(aw, ah);
    const auto sized = [&](rig::Rig *r) {
        r->mesh.width = std::max(1, (int)std::lround(rig::kUnits * aw / longer));
        r->mesh.height = std::max(1, (int)std::lround(rig::kUnits * ah / longer));
    };
    const auto bound = [&](rig::Rig *r) {
        // One bone that nothing moves: a rig has at least one.
        r->bones = {{L"bone-1-1", -1, r->mesh.width / 2, r->mesh.height, r->mesh.width / 2, 0, true}};
        rig::Binding whole;
        whole.weight[0] = (uint16_t)rig::kWholeWeight;
        r->bindings.assign(r->mesh.vertices.size(), whole);
        return !rig::Write(*r).empty();
    };
    for (rig::Rig *r : {&made.skinRig, &made.lashesRig}) {
        sized(r);
        const bool lash = r == &made.lashesRig;
        Grid grid{r, x0, y0, aw, ah, rig::kUnits / longer};
        for (size_t i = 0; i < lids.size(); ++i) {
            const Lid &l = lids[i];
            // How far up and down this eye has anything.
            double highest = 1e9, lowest = -1e9, first = 1e9, last = -1e9;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    if (const Spot &s = spot(x, y); s.lid == (int)i && (lash ? inky(x, y) : cover(x, y)) > 0)
                        highest = std::min(highest, s.v), lowest = std::max(lowest, s.v), first = std::min(first, s.u), last = std::max(last, s.u);
            if (first > last) continue;
            first -= 1.5, last += 1.5, highest -= 1.5, lowest += 1.5;
            const double wish = std::clamp(l.width / 48, 1.0, 8.0);
            std::vector<double> columns;
            const auto run = [&](double from, double to, double every) {
                const int n = std::max(1, (int)std::ceil((to - from) / every));
                for (int k = columns.empty() ? 0 : 1; k <= n; ++k) columns.push_back(from + (to - from) * k / n);
            };
            if (first < l.from) run(first, l.from, 3 * wish);
            run(std::max(first, l.from), std::min(last, l.to), wish);
            if (last > l.to) run(l.to, last, 3 * wish);
            rig::Shape shape;
            shape.id = kShapes[i];
            const auto add = [&](double u, double v, double shut) {
                const Place from = l.Out(u, v), to = l.Out(u, shut);
                const int at = grid.Point(from);
                const double dx = (to[0] - from[0]) * grid.unit, dy = (to[1] - from[1]) * grid.unit;
                const rig::Shape::Move m{(uint16_t)at, (int16_t)std::lround(std::clamp(dx, -1.0 * rig::kUnits, 1.0 * rig::kUnits)),
                                         (int16_t)std::lround(std::clamp(dy, -1.0 * rig::kUnits, 1.0 * rig::kUnits))};
                if (m.x || m.y) shape.moves.push_back(m);
                return at;
            };
            std::vector<std::vector<int>> rows;
            for (const double u : columns) {
                const double upper = l.At(l.upper, u), line = l.At(l.lash, u), lower = l.At(l.lower, u);
                std::vector<int> row;
                if (lash) {
                    const double places[]{std::min(highest, upper - 1), upper, std::max((upper + line) / 2, upper + 0.2), std::max(line, upper + 0.4), std::max(line, upper + 0.4) + 1.5, lowest + 3};
                    for (size_t k = 0; k < std::size(places); ++k) row.push_back(add(u, places[k], l.Shut(u, places[k], style.thickness)));
                } else {
                    const double lidTop = l.LidTop(u), firm = l.Firm(u, fine), lidEnd = l.LidBottom(u) + 1, sill = std::max(lower - 1.5, lidEnd + 0.2);
                    // The lower lid comes up to the middle of the closed lashes.
                    const double meets = l.At(l.closed, u) - 0.5 * style.thickness * (line - upper);
                    const double rise = l.Beyond(u) > 0 ? 0 : std::min(0.0, meets - lower);
                    row.push_back(add(u, std::min(highest, lidTop - 1), std::min(highest, lidTop - 1)));
                    row.push_back(add(u, lidTop, lidTop));
                    for (const double v : {firm, lidEnd}) row.push_back(add(u, v, l.Beyond(u) > 0 ? v : l.Pressed(u, v, style.thickness, fine)));
                    row.push_back(add(u, sill, sill + rise));
                    // Its edge goes up as it is, and the skin below is drawn out evenly.
                    const double from = std::max(lower + 1.5, sill + 0.5);
                    for (const double part : {0.0, 0.2, 0.4, 0.6, 0.8}) {
                        const double v = from + part * (l.Below() - 2);
                        row.push_back(add(u, v, v + rise * Step(1, 0, part)));
                    }
                    const double end = std::max(lowest, lower + l.Below());
                    row.push_back(add(u, end, end));
                }
                rows.push_back(std::move(row));
            }
            // The eyelid over what it comes down on: last.
            const size_t count = rows[0].size();
            std::vector<size_t> order;
            for (size_t k = 0; k + 1 < count; ++k) order.push_back(k);
            if (!lash) order = {3, 4, 5, 6, 7, 8, 9, 0, 1, 2};
            for (const size_t k : order)
                for (size_t c = 0; c + 1 < rows.size(); ++c) {
                    const int p = rows[c][k], q = rows[c + 1][k], s = rows[c + 1][k + 1], t = rows[c][k + 1];
                    grid.Triangle(p, q, s);
                    grid.Triangle(p, s, t);
                }
            r->shapes.push_back(std::move(shape));
        }
        if (!bound(r)) return fail(L"the eye's mesh is no rig");
    }
    if (gaze) {
        rig::Rig *r = &made.irisRig;
        sized(r);
        Grid grid{r, x0, y0, aw, ah, rig::kUnits / longer};
        rig::Shape across, up, middle;
        across.id = kLookAcross, up.id = kLookUp, middle.id = kLookMiddle;
        for (size_t i = 0; i < lids.size(); ++i) {
            if (!discs[i]) continue;
            const Lid &l = lids[i];
            double highest = 1e9, lowest = -1e9, first = 1e9, last = -1e9;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    if (const Spot &s = spot(x, y); s.lid == (int)i && irises(x, y) > 0) highest = std::min(highest, s.v), lowest = std::max(lowest, s.v), first = std::min(first, s.u), last = std::max(last, s.u);
            if (first > last) continue;
            first -= 1.5, last += 1.5, highest -= 1.5, lowest += 1.5;
            const int columns = std::max(1, (int)std::ceil((last - first) / std::clamp(l.width / 48, 1.0, 8.0)));
            constexpr int kBetween = 14;  // rows from lid to lid
            std::vector<std::vector<int>> rows;
            for (int c = 0; c <= columns; ++c) {
                const double u = first + (last - first) * c / columns, lash = l.At(l.lash, u), low = std::max(l.At(l.lower, u), lash + 0.5);
                std::vector<double> places{std::min(highest, lash - 2), lash - 1};
                for (int k = 0; k <= kBetween; ++k) places.push_back(lash + (low - lash) * k / kBetween);
                places.push_back(low + 1), places.push_back(std::max(lowest, low + 2));
                std::vector<int> row;
                for (const double v : places) {
                    const int at = grid.Point(l.Out(u, v));
                    row.push_back(at);
                    // Half of the way from one end to the other, whole units: the middle is then the very place it has here.
                    const auto half = [&](const std::array<double, 2> &d) {
                        return std::array<int, 2>{(int)std::lround((d[0] * l.cosine - d[1] * l.sine) * grid.unit), (int)std::lround((d[0] * l.sine + d[1] * l.cosine) * grid.unit)};
                    };
                    const auto add = [&](rig::Shape *s, int dx, int dy) {
                        if (dx || dy) s->moves.push_back({(uint16_t)at, (int16_t)std::clamp(dx, -rig::kUnits, rig::kUnits), (int16_t)std::clamp(dy, -rig::kUnits, rig::kUnits)});
                    };
                    const auto a = half(looks[i].Across(l, u, v)), b = half(looks[i].Up(l, u, v));
                    add(&across, 2 * a[0], 2 * a[1]), add(&up, 2 * b[0], 2 * b[1]), add(&middle, -a[0] - b[0], -a[1] - b[1]);
                }
                rows.push_back(std::move(row));
            }
            for (size_t k = 0; k + 1 < rows[0].size(); ++k)
                for (size_t c = 0; c + 1 < rows.size(); ++c) {
                    grid.Triangle(rows[c][k], rows[c + 1][k], rows[c + 1][k + 1]);
                    grid.Triangle(rows[c][k], rows[c + 1][k + 1], rows[c][k + 1]);
                }
        }
        r->shapes = {std::move(across), std::move(up), std::move(middle)};
        if (!bound(r)) return fail(L"the iris's mesh is no rig");
    }
    *out = std::move(made);
    return true;
}

}  // namespace app::eyemaker
