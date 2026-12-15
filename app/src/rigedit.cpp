#include "rigedit.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <functional>
#include <future>
#include <optional>
#include <queue>
#include <sstream>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/text.h"
#include "animelogon/xml.h"

#include "projectfolder.h"
#include "rigpaint.h"
#include "scenedrag.h"

using namespace animelogon;
namespace sg = animelogon::scenegraph;
namespace sd = animelogon::scenedraft;

namespace app::rigedit {
namespace {

// The longer side of the box: what lengths here are parts of.
constexpr double kSide = rig::kUnits;
// The shortest line that is taken for a chain, and the shortest bone an edit may leave.
constexpr double kShortestChain = 0.02, kShortestBone = 0.004;
constexpr double kShortestPlaced = 0.01;  // one bone placed by itself
constexpr int kMostParts = 12;

double Off(Point a, Point b) { return std::hypot(a.x - b.x, a.y - b.y); }
Point Mix(Point a, Point b, double t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; }

// --- lines: in units, as the functions here that take lines do --------------------------------------

using Line = std::vector<Point>;

double LengthOf(const Line &line) {
    double sum = 0;
    for (size_t i = 1; i < line.size(); ++i) sum += Off(line[i - 1], line[i]);
    return sum;
}

// The line in `parts` pieces of one length.
Line Divided(const Line &line, int parts) {
    const double whole = LengthOf(line);
    Line out{line.front()};
    double gone = 0;
    size_t i = 1;
    for (int p = 1; p < parts; ++p) {
        const double to = whole * p / parts;
        while (i + 1 < line.size() && gone + Off(line[i - 1], line[i]) < to) gone += Off(line[i - 1], line[i]), ++i;
        const double step = Off(line[i - 1], line[i]);
        out.push_back(Mix(line[i - 1], line[i], step > 0 ? std::clamp((to - gone) / step, 0.0, 1.0) : 0));
    }
    out.push_back(line.back());
    return out;
}

// A curve without corners through all the points, as many short pieces.
Line Through(const Line &points) {
    if (points.size() < 3) return points;
    Line out;
    const auto at = [&](std::ptrdiff_t i) {
        // Beyond the ends it goes on as it came.
        const std::ptrdiff_t n = (std::ptrdiff_t)points.size();
        if (i < 0) return Mix(points[1], points[0], 2);
        if (i >= n) return Mix(points[n - 2], points[n - 1], 2);
        return points[i];
    };
    for (std::ptrdiff_t i = 0; i + 1 < (std::ptrdiff_t)points.size(); ++i) {
        const Point p[4]{at(i - 1), at(i), at(i + 1), at(i + 2)};
        // Centripetal Catmull-Rom: it makes no loops where points are close together.
        double t[4]{0, 0, 0, 0};
        for (int k = 1; k < 4; ++k) t[k] = t[k - 1] + std::max(1e-3, std::sqrt(Off(p[k - 1], p[k])));
        for (int s = 0; s < 16; ++s) {
            const double u = t[1] + (t[2] - t[1]) * s / 16;
            const auto mix = [&](Point a, Point b, double from, double to) { return Mix(a, b, (u - from) / (to - from)); };
            const Point a = mix(p[0], p[1], t[0], t[1]), b = mix(p[1], p[2], t[1], t[2]), c = mix(p[2], p[3], t[2], t[3]);
            out.push_back(mix(mix(a, b, t[0], t[2]), mix(b, c, t[1], t[3]), t[1], t[2]));
        }
    }
    out.push_back(points.back());
    return out;
}

// A line drawn by hand, without the trembling: its ends stay.
Line Calmed(const Line &line) {
    Line out = Divided(line, 64);
    for (int pass = 0; pass < 12; ++pass) {
        const Line was = out;
        for (size_t i = 1; i + 1 < out.size(); ++i) out[i] = {(was[i - 1].x + 2 * was[i].x + was[i + 1].x) / 4, (was[i - 1].y + 2 * was[i].y + was[i + 1].y) / 4};
    }
    return out;
}

// How far it turns altogether, in degrees, whichever way.
double TurnOf(const Line &line) {
    const Line even = Divided(line, 12);
    double sum = 0;
    for (size_t i = 2; i < even.size(); ++i) {
        const double a = std::atan2(even[i - 1].y - even[i - 2].y, even[i - 1].x - even[i - 2].x), b = std::atan2(even[i].y - even[i - 1].y, even[i].x - even[i - 1].x);
        sum += std::abs(std::remainder(b - a, 2 * 3.14159265358979323846));
    }
    return sum * 180 / 3.14159265358979323846;
}

Point Nearest(Point a, Point b, Point p, double *along = nullptr) {
    const double dx = b.x - a.x, dy = b.y - a.y, square = dx * dx + dy * dy;
    const double t = square > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / square, 0.0, 1.0) : 0;
    if (along) *along = t;
    return Mix(a, b, t);
}
double Away(const Line &line, Point p) {
    double least = 1e300;
    for (size_t i = 1; i < line.size(); ++i) least = std::min(least, Off(Nearest(line[i - 1], line[i], p), p));
    return least;
}

// How much of the line lies before the place on it nearest to `p`: 0 to 1.
double PartOf(const Line &line, Point p) {
    double least = 1e300, gone = 0, part = 0;
    for (size_t i = 1; i < line.size(); ++i) {
        double along = 0;
        const double off = Off(Nearest(line[i - 1], line[i], p, &along), p), step = Off(line[i - 1], line[i]);
        if (off < least) least = off, part = gone + along * step;
        gone += step;
    }
    return gone > 0 ? part / gone : 0;
}

// The corners of a line: what is left when everything nearer than `give` to the line between them goes.
Line Corners(const Line &line, double give) {
    Line out{line.front()};
    const std::function<void(size_t, size_t)> cut = [&](size_t a, size_t b) {
        size_t farthest = a;
        double most = give;
        for (size_t i = a + 1; i < b; ++i)
            if (const double off = Off(Nearest(line[a], line[b], line[i]), line[i]); off > most) most = off, farthest = i;
        if (farthest != a) {
            cut(a, farthest);
            cut(farthest, b);
        } else {
            out.push_back(line[b]);
        }
    };
    cut(0, line.size() - 1);
    return out;
}

// --- chains -----------------------------------------------------------------------------------------

Point Units(const Skeleton &s, Point p) { return {p.x * s.width, p.y * s.height}; }
Point InBox(const Skeleton &s, Point p) { return {std::clamp(p.x / s.width, -0.95, 1.95), std::clamp(p.y / s.height, -0.95, 1.95)}; }
Line LineOf(const Skeleton &s, const Chain &c) {
    Line out;
    for (const Point &p : c.joints) out.push_back(Units(s, p));
    return out;
}

// "bone-2-3" is the third bone of "bone-2".
bool Numbered(const std::wstring &id, std::wstring *chain, long long *n) {
    const size_t dash = id.rfind(L'-');
    if (dash == std::wstring::npos || !dash || !ParseInt(std::wstring_view(id).substr(dash + 1), n) || *n < 1) return false;
    *chain = id.substr(0, dash);
    return true;
}

// The bone of `c` nearest to a place.
int NearestBone(const Skeleton &s, const Chain &c, Point p, double *away = nullptr) {
    const Line line = LineOf(s, c);
    int best = 0;
    double least = 1e300;
    for (int b = 0; b < c.bones(); ++b)
        if (const double off = Off(Nearest(line[b], line[(size_t)b + 1], Units(s, p)), Units(s, p)); off < least) least = off, best = b;
    if (away) *away = least;
    return best;
}

// Hangs a chain from the nearest bone that holds something still: not from a strand beside it, with which it
// would sway.
void Hang(Skeleton &s, Chain *c) {
    c->on.clear();
    c->bone = 0;
    double least = 1e300;
    for (const Chain &o : s.chains) {
        if (&o == c || !o.stiff) continue;
        bool under = false;
        for (const Chain *up = &o; up && !under; up = up->on.empty() ? nullptr : s.Find(up->on)) under = up == c;
        double away = 0;
        const int bone = NearestBone(s, o, c->joints.front(), &away);
        if (!under && away < least) least = away, c->on = o.id, c->bone = bone;
    }
}

std::wstring FreshId(const Skeleton &s, const std::wstring &stem) {
    long long most = 0, n = 0;
    std::wstring of;
    for (const Chain &c : s.chains)
        if (Numbered(c.id, &of, &n) && of == stem) most = std::max(most, n);
    return stem + L"-" + std::to_wstring(most + 1);
}

// --- what holds the rest of the figure --------------------------------------------------------------

// The layer in cells, and how far each is from the outline or from a chain.
struct Cells {
    int w = 0, h = 0;
    double size = 1;  // of a cell, in units
    std::vector<uint8_t> in;
    std::vector<std::array<float, 3>> color;  // in Oklab, where equal distances look about as different
    // How the picture's lines run in each cell and its neighbours: the structure tensor of the brightness, as
    // xx - yy, 2xy and xx + yy over the samples inside, and that last by sample. Hair drawn as strands has many lines
    // all one way; skin, cloth and the parts of a face have few, or not one way.
    struct Flow {
        float apart = 0, across = 0, all = 0, much = 0;
        // 1 where every line runs one way, 0 where they run every way.
        double Coherence() const { return all > 0 ? std::sqrt((double)apart * apart + (double)across * across) / all : 0; }
        // The cosine of twice the angle between the ways two cells run: 1 the same way, -1 square to each other.
        double Along(const Flow &o) const {
            const double a = std::sqrt((double)apart * apart + (double)across * across), b = std::sqrt((double)o.apart * o.apart + (double)o.across * o.across);
            return a > 0 && b > 0 ? ((double)apart * o.apart + (double)across * o.across) / (a * b) : -1;
        }
    };
    std::vector<Flow> flow;
    std::vector<double> room;
    size_t At(int x, int y) const { return (size_t)y * w + x; }
    Point Middle(size_t i) const { return {((double)(i % w) + 0.5) * size, ((double)(i / w) + 0.5) * size}; }
};

std::array<float, 3> Oklab(double r, double g, double b) {
    const auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    r = linear(r), g = linear(g), b = linear(b);
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459085 * b), m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b),
                 s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    return {(float)(0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s), (float)(1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s),
            (float)(0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s)};
}

// The picture's brightness on a grid of kFine samples across a cell, each the mean of the pixels it covers, and how the
// lines in it run (Cells::Flow). Where the outline is near, its edge would be taken for a line: only samples with what is
// seen all round them count.
void FlowOf(Cells *c, double width, double height, const sd::Pixels &picture, const sd::Pixels *mask) {
    constexpr int kFine = 8, kRound = 2;
    const int sw = c->w * kFine, sh = c->h * kFine;
    const double step = c->size / kFine;  // in units
    // Which pixels a sample covers, along one side: at least one.
    const auto span = [](int s, double step, double side, int pixels, int *from, int *to) {
        *from = std::clamp((int)std::floor(s * step / side * pixels), 0, pixels - 1);
        *to = std::clamp((int)std::floor((s + 1) * step / side * pixels), *from + 1, pixels);
    };
    std::vector<int> x0(sw), x1(sw);
    for (int s = 0; s < sw; ++s) span(s, step, width, picture.width, &x0[s], &x1[s]);
    std::vector<float> bright((size_t)sw * sh, 0);
    std::vector<uint8_t> seen((size_t)sw * sh, 0);
    // A large picture has many pixels to a sample: in bands of rows side by side, each sample by itself.
    const auto band = [&](int from, int to) {
        for (int sy = from; sy < to; ++sy) {
            int y0 = 0, y1 = 0;
            span(sy, step, height, picture.height, &y0, &y1);
            for (int sx = 0; sx < sw; ++sx) {
                unsigned alpha = 0, count = 0;
                uint64_t lit = 0;
                for (int y = y0; y < y1; ++y)
                    for (int x = x0[sx]; x < x1[sx]; ++x) {
                        const uint8_t *p = &picture.bytes[((size_t)y * picture.width + x) * 4];
                        alpha += p[3], ++count;
                        lit += p[3] * (unsigned)(29 * p[0] + 151 * p[1] + 76 * p[2]);  // brightness in 256ths
                    }
                unsigned let = 255;
                if (mask) {
                    const int mx = std::clamp((int)(((sx + 0.5) * step / width) * mask->width), 0, mask->width - 1);
                    const int my = std::clamp((int)(((sy + 0.5) * step / height) * mask->height), 0, mask->height - 1);
                    let = mask->bytes[(size_t)my * mask->width + mx];
                }
                const size_t i = (size_t)sy * sw + sx;
                seen[i] = alpha * let > 127u * 255u * count;
                if (alpha) bright[i] = (float)((double)lit / alpha / (256.0 * 255));
            }
        }
    };
    {
        constexpr int kBands = 4;
        std::vector<std::future<void>> bands;
        for (int b = 1; b < kBands; ++b) bands.push_back(std::async(std::launch::async, band, sh * b / kBands, sh * (b + 1) / kBands));
        band(0, sh / kBands);
        for (auto &b : bands) b.get();
    }
    // Seen all round, kRound samples each way.
    std::vector<uint8_t> inner(seen.size(), 0), rows(seen.size(), 0);
    for (int sy = 0; sy < sh; ++sy)
        for (int sx = kRound; sx + kRound < sw; ++sx) {
            bool all = true;
            for (int k = -kRound; k <= kRound && all; ++k) all = seen[(size_t)sy * sw + sx + k];
            rows[(size_t)sy * sw + sx] = all;
        }
    for (int sy = kRound; sy + kRound < sh; ++sy)
        for (int sx = 0; sx < sw; ++sx) {
            bool all = true;
            for (int k = -kRound; k <= kRound && all; ++k) all = rows[(size_t)(sy + k) * sw + sx];
            inner[(size_t)sy * sw + sx] = all;
        }
    // The tensor of each cell, from the Sobel gradients of its samples.
    std::vector<std::array<double, 4>> sums(c->in.size(), {0, 0, 0, 0});  // xx, yy, xy, samples
    for (int sy = 1; sy + 1 < sh; ++sy)
        for (int sx = 1; sx + 1 < sw; ++sx) {
            if (!inner[(size_t)sy * sw + sx]) continue;
            const auto b = [&](int dx, int dy) { return (double)bright[(size_t)(sy + dy) * sw + sx + dx]; };
            const double gx = (b(1, -1) + 2 * b(1, 0) + b(1, 1) - b(-1, -1) - 2 * b(-1, 0) - b(-1, 1)) / 8;
            const double gy = (b(-1, 1) + 2 * b(0, 1) + b(1, 1) - b(-1, -1) - 2 * b(0, -1) - b(1, -1)) / 8;
            std::array<double, 4> &s = sums[c->At(sx / kFine, sy / kFine)];
            s[0] += gx * gx, s[1] += gy * gy, s[2] += gx * gy, s[3] += 1;
        }
    // Over a cell and those round it: a strand is wider than a cell.
    c->flow.assign(c->in.size(), {});
    for (int y = 0; y < c->h; ++y)
        for (int x = 0; x < c->w; ++x) {
            std::array<double, 4> s{0, 0, 0, 0};
            for (int v = std::max(0, y - 1); v <= std::min(c->h - 1, y + 1); ++v)
                for (int u = std::max(0, x - 1); u <= std::min(c->w - 1, x + 1); ++u)
                    for (int k = 0; k < 4; ++k) s[k] += sums[c->At(u, v)][k];
            Cells::Flow &f = c->flow[c->At(x, y)];
            f.apart = (float)(s[0] - s[1]), f.across = (float)(2 * s[2]), f.all = (float)(s[0] + s[1]);
            f.much = (float)(s[3] > 0 ? (s[0] + s[1]) / s[3] : 0);
        }
}

Cells CellsOf(double width, double height, const sd::Pixels &picture, const sd::Pixels *mask) {
    constexpr int kAcross = 160, kSamples = 4;
    Cells c;
    c.size = kSide / kAcross;
    c.w = std::max(1, (int)std::ceil(width / c.size - 0.01));
    c.h = std::max(1, (int)std::ceil(height / c.size - 0.01));
    c.in.resize((size_t)c.w * c.h);
    c.color.resize(c.in.size());
    const auto pixel = [](const sd::Pixels &p, double u, double v) {
        const int x = std::clamp((int)(u * p.width), 0, p.width - 1), y = std::clamp((int)(v * p.height), 0, p.height - 1);
        return &p.bytes[((size_t)y * p.width + x) * sd::BytesPerPixel(p.format)];
    };
    const bool colors = picture.format == sd::Format::Color;
    for (int y = 0; y < c.h; ++y)
        for (int x = 0; x < c.w; ++x) {
            unsigned sum = 0, seen = 0, blue = 0, green = 0, red = 0;
            for (int j = 0; j < kSamples; ++j)
                for (int i = 0; i < kSamples; ++i) {
                    const double u = (x + (i + 0.5) / kSamples) * c.size / width, v = (y + (j + 0.5) / kSamples) * c.size / height;
                    const uint8_t *p = pixel(picture, u, v);
                    const unsigned alpha = p[colors ? 3 : 0];
                    sum += alpha * (mask ? *pixel(*mask, u, v) : 255) / 255;
                    if (colors) seen += alpha, blue += p[0] * alpha, green += p[1] * alpha, red += p[2] * alpha;
                }
            c.in[c.At(x, y)] = sum > 64 * kSamples * kSamples;
            if (c.in[c.At(x, y)] && seen) c.color[c.At(x, y)] = Oklab(red / 255.0 / seen, green / 255.0 / seen, blue / 255.0 / seen);
        }
    if (colors) FlowOf(&c, width, height, picture, mask);
    return c;
}

// Squared distances to the nearest 0 along one row or column, given those across it.
void Spread(double *f, int n, int step) {
    std::vector<int> at((size_t)n);
    std::vector<double> from((size_t)n + 1), g((size_t)n);
    for (int i = 0; i < n; ++i) g[i] = f[(size_t)i * step];
    int k = 0;
    from[0] = -1e30, from[1] = 1e30;
    at[0] = 0;
    for (int q = 1; q < n; ++q) {
        double s;
        for (;;) {
            s = ((g[q] + (double)q * q) - (g[at[k]] + (double)at[k] * at[k])) / (2.0 * q - 2.0 * at[k]);
            if (s > from[k] || !k) break;
            --k;
        }
        if (s > from[k]) ++k;
        at[k] = q;
        from[k] = k ? s : -1e30;
        from[(size_t)k + 1] = 1e30;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (from[(size_t)k + 1] < q) ++k;
        f[(size_t)q * step] = (double)(q - at[k]) * (q - at[k]) + g[at[k]];
    }
}

using Next = std::pair<double, int>;
using Queue = std::priority_queue<Next, std::vector<Next>, std::greater<Next>>;

constexpr std::pair<int, int> kBeside[]{{1, 0}, {-1, 0}, {0, 1}, {0, -1}};

// The cells that are `among`, in the pieces they hang together in.
std::vector<std::vector<int>> PiecesOf(const Cells &c, const std::vector<uint8_t> &among) {
    std::vector<std::vector<int>> out;
    std::vector<uint8_t> left = among;
    for (size_t i = 0; i < left.size(); ++i) {
        if (!left[i]) continue;
        std::vector<int> piece(1, (int)i);
        left[i] = 0;
        for (size_t n = 0; n < piece.size(); ++n)
            for (const auto &[dx, dy] : kBeside) {
                const int x = piece[n] % c.w + dx, y = piece[n] / c.w + dy;
                if (x < 0 || y < 0 || x >= c.w || y >= c.h || !left[c.At(x, y)]) continue;
                left[c.At(x, y)] = 0, piece.push_back((int)c.At(x, y));
            }
        out.push_back(std::move(piece));
    }
    return out;
}

// Hair is often painted in large parts of different colours, a lit one over a shaded one, and a line drawn through one of
// them would leave the others to rest: the passage from what goes to what rests would then cross the strands where the
// colours meet, and in a strong wind every strand would crease there. But the strands run on from one part into the next,
// drawn as many lines one way, which skin, cloth and the parts of a face are not. So the strand takes in what is drawn as
// hair of its own kind and whose lines run on from its own, cell by cell.
//
// Hair of its own kind: lines all one way (kOneWay), and as many of them as about a third of the strand's own have
// (kAsMuch). Only a strand that is itself mostly drawn so (kHairLike), and of some size (kEnough, a part of the box's longer
// side squared), is grown: a ribbon or a tail drawn smooth stays as it is, and so does a strand of which little more than
// its edge was told. Thin lines, an outline or the edge of a face, are not taken for hair: only what is hair with hair all
// round it is passed through, and then what is hair beside that.
void GrowAlongItsLines(const Cells &c, std::vector<uint8_t> *strand) {
    // kSome: the least of lines at all, as Flow::much has it (brightness from 0 to 1, the change from one sample to the next).
    constexpr double kOneWay = 0.75, kSome = 5e-5, kAsMuch = 0.3, kHairLike = 0.3, kEnough = 0.004;
    const double kRunsOn = 0.6428;  // cos(2 x 25 degrees): how much the way may turn from one cell to the next
    const size_t cells = c.in.size();
    if (c.flow.size() != cells) return;
    const auto drawn = [&](size_t i, double least) { return c.in[i] && c.flow[i].Coherence() >= kOneWay && c.flow[i].much >= least; };
    // Those all round which `which` is.
    const auto within = [&](const std::vector<uint8_t> &which) {
        std::vector<uint8_t> out(cells, 0);
        for (int y = 1; y + 1 < c.h; ++y)
            for (int x = 1; x + 1 < c.w; ++x) {
                bool all = true;
                for (int v = y - 1; all && v <= y + 1; ++v)
                    for (int u = x - 1; all && u <= x + 1; ++u) all = which[c.At(u, v)];
                out[c.At(x, y)] = all;
            }
        return out;
    };
    std::vector<uint8_t> lined(cells, 0);
    for (size_t i = 0; i < cells; ++i) lined[i] = drawn(i, kSome);
    const std::vector<uint8_t> firm = within(lined);
    std::vector<int> seeds;
    std::vector<float> much;
    size_t own = 0;
    for (size_t i = 0; i < cells; ++i) {
        own += (*strand)[i] && c.in[i];
        if ((*strand)[i] && c.in[i] && firm[i]) seeds.push_back((int)i), much.push_back(c.flow[i].much);
    }
    if ((double)seeds.size() * c.size * c.size < kEnough * kSide * kSide || (double)seeds.size() < kHairLike * (double)own) return;
    std::nth_element(much.begin(), much.begin() + much.size() / 2, much.end());
    const double least = std::max(kSome, kAsMuch * much[much.size() / 2]);
    std::vector<uint8_t> hair(cells, 0);
    for (size_t i = 0; i < cells; ++i) hair[i] = drawn(i, least);
    const std::vector<uint8_t> core = within(hair);
    std::vector<uint8_t> grown(cells, 0), reached(cells, 0);
    for (const int i : seeds) reached[i] = 1;
    for (size_t n = 0; n < seeds.size(); ++n) {
        const int i = seeds[n];
        for (const auto &[dx, dy] : kBeside) {
            const int x = i % c.w + dx, y = i / c.w + dy;
            if (x < 0 || y < 0 || x >= c.w || y >= c.h) continue;
            const size_t to = c.At(x, y);
            if (reached[to] || !core[to] || c.flow[i].Along(c.flow[to]) < kRunsOn) continue;
            reached[to] = grown[to] = 1;
            seeds.push_back((int)to);
        }
    }
    std::vector<uint8_t> beside = grown;
    for (int y = 0; y < c.h; ++y)
        for (int x = 0; x < c.w; ++x) {
            if (!grown[c.At(x, y)]) continue;
            for (int v = std::max(0, y - 1); v <= std::min(c.h - 1, y + 1); ++v)
                for (int u = std::max(0, x - 1); u <= std::min(c.w - 1, x + 1); ++u)
                    if (hair[c.At(u, v)]) beside[c.At(u, v)] = 1;
        }
    for (size_t i = 0; i < cells; ++i)
        if (beside[i]) (*strand)[i] = 1;
}

// Which cells are part of the strand along `line`: what looks like it and hangs together with it, a mass of hair with the
// line drawn in it, and with `grow` the parts of other colours its strands run on into (GrowAlongItsLines). Those beyond
// the outline are as the nearest inside.
std::vector<uint8_t> StrandOf(const Cells &c, const Line &line, bool grow) {
    const size_t cells = c.in.size();
    std::vector<uint8_t> out(cells, 0);
    // The cells it runs through, and how far along it each is.
    const double whole = LengthOf(line);
    std::vector<std::pair<int, double>> on;
    const Line even = Divided(line, std::max(1, (int)(2 * whole / c.size)));
    for (size_t i = 0; i < even.size(); ++i) {
        const int x = (int)std::floor(even[i].x / c.size), y = (int)std::floor(even[i].y / c.size);
        if (x < 0 || y < 0 || x >= c.w || y >= c.h) continue;
        if (on.empty() || on.back().first != (int)c.At(x, y)) on.emplace_back((int)c.At(x, y), (double)i / (double)(even.size() - 1));
    }
    // Its colours: not those where it begins, which is often on what it hangs from. A colour is like them by the few of
    // them it is nearest to, and as near as that is for themselves.
    std::vector<std::array<float, 3>> colors;
    for (const auto &[cell, at] : on)
        if (at >= 0.2 && c.in[cell]) colors.push_back(c.color[cell]);
    if (colors.empty()) return out;
    constexpr size_t kColors = 48;
    if (colors.size() > kColors) {
        for (size_t i = 0; i < kColors; ++i) colors[i] = colors[i * colors.size() / kColors];
        colors.resize(kColors);
    }
    const size_t some = std::max<size_t>(1, colors.size() / 6);
    std::vector<float> off(colors.size());
    const auto unlike = [&](const std::array<float, 3> &color, size_t of) {
        for (size_t i = 0; i < colors.size(); ++i) {
            const float l = color[0] - colors[i][0], a = color[1] - colors[i][1], b = color[2] - colors[i][2];
            off[i] = l * l + a * a + b * b;
        }
        std::nth_element(off.begin(), off.begin() + (of - 1), off.end());
        double sum = 0;
        for (size_t i = 0; i < of; ++i) sum += std::sqrt(off[i]);
        return sum / (double)of;
    };
    std::vector<double> own;
    for (const auto &color : colors) own.push_back(unlike(color, std::min(colors.size(), some + 1)));
    std::nth_element(own.begin(), own.begin() + own.size() / 2, own.end());
    const double alike = std::clamp(2.5 * own[own.size() / 2], 0.01, 0.1);

    const auto close = [&](const std::array<float, 3> &color) {  // to any of them: most are not, and that is quickly said
        float least = 1e9f;
        for (const auto &o : colors) {
            const float l = color[0] - o[0], a = color[1] - o[1], b = color[2] - o[2];
            least = std::min(least, l * l + a * a + b * b);
        }
        return least <= alike * alike;
    };

    // Specks of another colour in it, a highlight or an ornament, are part of it.
    std::vector<uint8_t> other(cells, 0);
    for (size_t i = 0; i < cells; ++i) other[i] = c.in[i] && (!close(c.color[i]) || unlike(c.color[i], some) > alike);
    const auto smaller = [&](const std::vector<int> &piece, double than) { return (double)piece.size() * c.size * c.size < than * kSide * kSide; };
    for (const std::vector<int> &speck : PiecesOf(c, other))
        if (smaller(speck, 0.0015))
            for (const int p : speck) other[p] = 0;
    // In one piece with the line, no farther than a strand so long can be thought to reach, and over what is not like it or
    // not there only a little way.
    const double reach = 1.2 * whole;
    std::vector<double> through(cells, reach);
    Queue next;
    for (const auto &[cell, at] : on)
        if (through[cell]) through[cell] = 0, next.emplace(0.0, cell);
    while (!next.empty()) {
        const auto [now, i] = next.top();
        next.pop();
        if (now > through[i]) continue;
        const int x0 = i % c.w, y0 = i / c.w;
        for (int y = std::max(0, y0 - 1); y <= std::min(c.h - 1, y0 + 1); ++y)
            for (int x = std::max(0, x0 - 1); x <= std::min(c.w - 1, x0 + 1); ++x) {
                const int to = (int)c.At(x, y);
                const double then = now + (other[to] ? 9 : c.in[to] ? 1 : 4) * c.size * (x != x0 && y != y0 ? 1.41421356 : 1);
                if (to != i && then < through[to] - 1e-9) through[to] = then, next.emplace(then, to);
            }
    }
    std::vector<uint8_t> part(cells, 0);
    for (size_t i = 0; i < cells; ++i) part[i] = !other[i] && through[i] < reach;
    // Without what is only a cell or two wide: the way from the hair over a cheek of its colour to the nose.
    std::vector<uint8_t> wide(cells, 0);
    for (int y = 0; y < c.h; ++y)
        for (int x = 0; x < c.w; ++x) {
            bool all = true;
            for (int v = std::max(0, y - 1); all && v <= std::min(c.h - 1, y + 1); ++v)
                for (int u = std::max(0, x - 1); u <= std::min(c.w - 1, x + 1); ++u) all = all && part[c.At(u, v)];
            if (!all) continue;
            for (int v = std::max(0, y - 1); v <= std::min(c.h - 1, y + 1); ++v)
                for (int u = std::max(0, x - 1); u <= std::min(c.w - 1, x + 1); ++u) wide[c.At(u, v)] = 1;
        }
    std::vector<int> joined;
    std::vector<uint8_t> seen(cells, 0);
    for (const auto &[cell, at] : on) seen[cell] = 1, joined.push_back(cell);
    for (size_t i = 0; i < joined.size(); ++i) {
        out[joined[i]] = 1;
        for (const auto &[dx, dy] : kBeside) {
            const int x = joined[i] % c.w + dx, y = joined[i] / c.w + dy;
            if (x < 0 || y < 0 || x >= c.w || y >= c.h) continue;
            const size_t to = c.At(x, y);
            if (!seen[to] && wide[to] && part[to]) seen[to] = 1, joined.push_back((int)to);
        }
    }
    if (grow) GrowAlongItsLines(c, &out);
    // And larger places of another colour that only the strand joins to the figure, in hair drawn in many colours: still,
    // they would bend the hair round them.
    std::vector<uint8_t> still(cells, 0);
    for (size_t i = 0; i < cells; ++i) still[i] = c.in[i] && !out[i];
    const std::vector<std::vector<int>> pieces = PiecesOf(c, still);
    size_t figure = 0;
    for (const std::vector<int> &piece : pieces) figure = std::max(figure, piece.size());
    for (const std::vector<int> &piece : pieces)
        if (piece.size() < figure && smaller(piece, 0.02))
            for (const int p : piece) out[p] = 1;
    std::vector<int> nearest;
    std::vector<uint8_t> known = c.in;
    for (size_t i = 0; i < cells; ++i)
        if (known[i]) nearest.push_back((int)i);
    for (size_t n = 0; n < nearest.size(); ++n)
        for (const auto &[dx, dy] : kBeside) {
            const int x = nearest[n] % c.w + dx, y = nearest[n] / c.w + dy;
            if (x < 0 || y < 0 || x >= c.w || y >= c.h || known[c.At(x, y)]) continue;
            known[c.At(x, y)] = 1, out[c.At(x, y)] = out[nearest[n]];
            nearest.push_back((int)c.At(x, y));
        }
    return out;
}

// A layer's cells and what was found out about lines on it: the same is asked more than once for one edit.
struct Told {
    double width = 0, height = 0;
    bool grow = false;  // whether the strands take in what their lines run on into
    Cells cells;
    std::vector<std::pair<Line, std::vector<uint8_t>>> strands;
};

// The strands along `lines`, in their order; grown as rigs whose weights were made in the way `how` are (Rig::how).
using Strands = std::vector<std::vector<uint8_t>>;
Strands StrandsOf(Told *told, double width, double height, const sd::Pixels &picture, const sd::Pixels *mask, const std::vector<Line> &lines, int how) {
    const bool grow = how >= 2;
    if (told->cells.in.empty() || told->width != width || told->height != height) *told = {width, height, grow, CellsOf(width, height, picture, mask), {}};
    if (told->grow != grow) told->grow = grow, told->strands.clear();
    const Cells &c = told->cells;
    const auto same = [](const Line &a, const Line &b) { return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](Point p, Point q) { return p.x == q.x && p.y == q.y; }); };
    const auto known = [&](const Line &line) { return std::find_if(told->strands.begin(), told->strands.end(), [&](const auto &s) { return same(s.first, line); }); };
    std::vector<std::pair<const Line *, std::future<std::vector<uint8_t>>>> found;
    for (const Line &line : lines)
        if (known(line) == told->strands.end()) found.emplace_back(&line, std::async(std::launch::async, [&c, &line, grow] { return StrandOf(c, line, grow); }));
    for (auto &[line, strand] : found) told->strands.emplace_back(*line, strand.get());
    Strands out;
    for (const Line &line : lines) out.push_back(known(line)->second);
    return out;
}

// The poses of the strongest wind there is ready-made (the Editor's Gale), at `moments` moments through its period:
// every chain that bends all along swaying, each a little after the one before it, as the page sets them when they
// are drawn.
std::vector<std::vector<rig::BonePose>> GaleOf(const std::vector<rig::BoundBone> &bones, int moments) {
    rig::Sway sway;
    sway.strength = 22, sway.period = 8.4, sway.swings = 3, sway.lag = 0.35, sway.irregularity = 0.35;
    rig::Rig only;
    only.mesh.width = only.mesh.height = rig::kUnits;
    only.bones = bones;
    const Skeleton s = Of(only);
    std::vector<std::vector<rig::BonePose>> out;
    for (int m = 0; m < moments; ++m) {
        std::vector<rig::BonePose> pose(bones.size());
        int count = 0;
        for (const Chain &chain : s.chains) {
            if (chain.stiff) continue;
            sway.phase = std::fmod(count * 0.13, 1), sway.seed = count;
            ++count;
            for (size_t b = 0; b < bones.size(); ++b)
                if (bones[b].id == chain.was.front()) rig::AddSway(bones, (int)b, sway, sway.period * m / moments, &pose);
        }
        out.push_back(std::move(pose));
    }
    return out;
}

// Where each vertex of `moving` goes with the strands it is bound to alone, at kMoments moments of the strongest wind there
// is ready-made (GaleOf), and how far at most, in units.
struct Gale {
    static constexpr int kMoments = 24;
    struct Motion {
        double r = 0, z = 0, dx = 0, dy = 0;  // as in rig::BoneMotion
    };
    std::vector<Motion> motions;  // by vertex, then moment
    std::vector<double> most;
    // Where a vertex is at a moment when it goes only so much of it: rig::Deform, without scales and with a bone that
    // rests for the remainder.
    Point Placed(const rig::Mesh &mesh, size_t v, int m, double goes) const {
        const Motion &o = motions[v * kMoments + m];
        const Point p{(double)mesh.vertices[v].x, (double)mesh.vertices[v].y};
        const double r = 1 - goes + goes * o.r, z = goes * o.z, dx = goes * o.dx, dy = goes * o.dy, whole = r * r + z * z;
        const double c = (r * r - z * z) / whole, t = 2 * r * z / whole;
        return Point{c * p.x - t * p.y + 2 * (r * dx - z * dy) / whole, t * p.x + c * p.y + 2 * (r * dy + z * dx) / whole};
    }
};
Gale GaleOn(const rig::Rig &moving) {
    const size_t n = moving.mesh.vertices.size();
    Gale out;
    out.motions.resize(n * Gale::kMoments);
    out.most.assign(n, 0);
    const std::vector<std::vector<rig::BonePose>> poses = GaleOf(moving.bones, Gale::kMoments);
    for (int m = 0; m < Gale::kMoments; ++m) {
        const std::vector<rig::BoneMotion> bones = rig::Solve(moving, poses[m]);
        for (size_t v = 0; v < n; ++v) {
            Gale::Motion &o = out.motions[v * Gale::kMoments + m];
            for (int i = 0; i < rig::kWeights; ++i) {
                const rig::BoneMotion &b = bones[moving.bindings[v].bone[i]];
                const double w = (double)moving.bindings[v].weight[i] / rig::kWholeWeight;
                o.r += w * b.real[0], o.z += w * b.real[1], o.dx += w * b.dual[0], o.dy += w * b.dual[1];
            }
            const Point p{(double)moving.mesh.vertices[v].x, (double)moving.mesh.vertices[v].y};
            out.most[v] = std::max(out.most[v], Off(out.Placed(moving.mesh, v, m, 1), p));
        }
    }
    return out;
}

// Where a place moves far, little of what goes with the strands may change from it to the next, or the picture between
// them would be pressed together or drawn out: all of it changes at the soonest over kPassage times the way the place goes
// in the strongest wind (Gale::most), or over kLeast where it hardly goes. The mesh's edges, and how much may change along
// each.
struct Passage {
    static constexpr double kPassage = 2.7, kLeast = 0.02 * kSide;
    // In an order of their own: binding puts a mesh's in another, and the same weights have to come of it every time.
    std::vector<std::array<int, 3>> triangles;
    std::vector<std::vector<std::pair<int, double>>> beside;  // by vertex, its neighbours and how much may change on the way there
    Passage(const rig::Mesh &mesh, const std::vector<double> &most) : beside(mesh.vertices.size()) {
        for (size_t t = 0; t < mesh.triangles.size(); t += 3) {
            std::array<int, 3> v{mesh.triangles[t], mesh.triangles[t + 1], mesh.triangles[t + 2]};
            std::rotate(v.begin(), std::min_element(v.begin(), v.end()), v.end());
            triangles.push_back(v);
        }
        std::sort(triangles.begin(), triangles.end());
        const auto at = [&](size_t v) { return Point{(double)mesh.vertices[v].x, (double)mesh.vertices[v].y}; };
        for (const auto &t : triangles)
            for (int k = 0; k < 3; ++k) {
                const int a = t[k], b = t[(k + 1) % 3];
                const double step = Off(at(a), at(b)) / std::max(kLeast, kPassage * std::max(most[a], most[b]));
                for (const auto &[from, to] : {std::pair{a, b}, {b, a}})
                    if (std::none_of(beside[from].begin(), beside[from].end(), [to = to](const auto &o) { return o.first == to; })) beside[from].emplace_back(to, step);
            }
    }
    // Every one at most what its neighbours are and the step from them.
    void Limit(std::vector<double> *so) const {
        Queue next;
        for (size_t v = 0; v < so->size(); ++v)
            if ((*so)[v] < 1) next.emplace((*so)[v], (int)v);
        while (!next.empty()) {
            const auto [now, v] = next.top();
            next.pop();
            if (now > (*so)[v]) continue;
            for (const auto &[to, step] : beside[v])
                if (now + step < (*so)[to] - 1e-9) (*so)[to] = now + step, next.emplace(now + step, to);
        }
    }
};

// How much of each vertex rests while the strands move that `moving` is bound to alone: 0 to 1.
//
// The strands go, and skin and cloth beside them are to stay, as fast as a Passage lets that change. So the line goes, what
// is no strand goes as little as that allows, and the strand as much as that allows: the passage lies in the hair as far as
// there is hair for it. With `ease` it also sets in gradually on the hair's side (below). `held`, by vertex or empty, is as
// much as rests at least, whatever else is said there: what the person painted to stay (StillOf). The passage from that
// lies outside it.
std::vector<double> RestingOf(const rig::Rig &moving, const Cells &c, const Strands &strands, const std::vector<Line> &lines, bool ease,
                              const std::vector<double> &held) {
    constexpr double kPassage = Passage::kPassage;
    const rig::Mesh &mesh = moving.mesh;
    const size_t n = mesh.vertices.size();
    const auto at = [&](size_t v) { return Point{(double)mesh.vertices[v].x, (double)mesh.vertices[v].y}; };
    // Where each goes with the strands, at moments of the strongest wind there is ready-made, and how far at most.
    const Gale gale = GaleOn(moving);
    const std::vector<double> &most = gale.most;
    const auto placed = [&](size_t v, int m, double goes) { return gale.Placed(moving.mesh, v, m, goes); };
    const Passage passage(mesh, most);
    const std::vector<std::array<int, 3>> &triangles = passage.triangles;
    const auto &beside = passage.beside;
    const auto limit = [&](std::vector<double> *so) { passage.Limit(so); };
    std::vector<double> lost(n, 1), goes(n, 1);
    std::vector<uint8_t> on(n, 0), strand(n, 0);
    std::vector<int> nearest(n, 0);
    for (size_t v = 0; v < n; ++v) {
        const Point p = at(v);
        const size_t cell = c.At(std::clamp((int)(p.x / c.size), 0, c.w - 1), std::clamp((int)(p.y / c.size), 0, c.h - 1));
        double least = 1e300;
        for (size_t l = 0; l < lines.size(); ++l)
            if (const double off = Away(lines[l], p); off < least) least = off, nearest[v] = (int)l;
        // It goes with the nearest line. Where it is part of another's strand it does so only if that would move it as well,
        // and not at that one's root: a face between two locks is of neither.
        for (size_t l = 0; l < lines.size() && !strand[v]; ++l) strand[v] = strands[l][cell] && ((int)l == nearest[v] || PartOf(lines[l], p) > 0.3);
        if (least < (strand[v] ? 0.02 : 0.0095) * kSide) on[v] = 1, lost[v] = 0;
    }
    limit(&lost);
    for (size_t v = 0; v < n; ++v) {
        if (!strand[v]) goes[v] = 1 - lost[v];
        // Behind the root is what it hangs from.
        const Line &line = lines[nearest[v]];
        const Point p = at(v), root = line[0], next = line[1];
        const double behind = -((p.x - root.x) * (next.x - root.x) + (p.y - root.y) * (next.y - root.y)) / std::max(1.0, Off(root, next));
        if (behind > 0 && PartOf(line, p) == 0) goes[v] = std::min(goes[v], 1 - std::min(1.0, behind / (0.1 * LengthOf(line))));
        if (!held.empty()) goes[v] = std::min(goes[v], 1 - held[v]);
    }
    limit(&goes);
    // Nothing goes by itself: what is in the midst of others, a fringe or the tip of a nose of the hair's colour, goes as
    // much as all between it and the line. (Parts of the mesh without a line go with another: rig::Bind.)
    std::vector<double> out(n, 0);
    {
        std::priority_queue<Next> next;
        for (size_t v = 0; v < n; ++v)
            if (on[v]) out[v] = goes[v], next.emplace(goes[v], (int)v);
        while (!next.empty()) {
            const auto [now, v] = next.top();
            next.pop();
            if (now < out[v]) continue;
            for (const auto &[to, step] : beside[v])
                if (const double then = std::min(now, goes[to]); then > out[to]) out[to] = then, next.emplace(then, to);
        }
    }
    // Evenly from one to the next, and more so wherever a triangle would still be pressed together: between two strands
    // that go different ways.
    const auto even = [&](const std::vector<uint8_t> *which) {
        const std::vector<double> was = out;
        for (size_t v = 0; v < n; ++v) {
            if ((which ? !(*which)[v] : on[v]) || beside[v].empty()) continue;
            double sum = 0, all = 0;
            for (const auto &[to, step] : beside[v]) {
                const double off = std::max(1.0, Off(at(v), at(to)));
                sum += was[to] / (off * off), all += 1 / (off * off);
            }
            out[v] = (was[v] + 2 * sum / all) / 3;
        }
    };
    for (int i = 0; i < 2; ++i) even(nullptr);
    std::vector<uint8_t> changed(n, 1);
    for (int round = 0; round < 24; ++round) {
        std::vector<uint8_t> which(n, 0);
        bool any = false;
        for (const auto &v : triangles) {
            if (!changed[v[0]] && !changed[v[1]] && !changed[v[2]]) continue;
            if (std::max({out[v[0]], out[v[1]], out[v[2]]}) - std::min({out[v[0]], out[v[1]], out[v[2]]}) < 0.005) continue;
            const Point a = at(v[0]), b = at(v[1]), d = at(v[2]);
            const double whole = (b.x - a.x) * (d.y - a.y) - (b.y - a.y) * (d.x - a.x);
            for (int m = 0; m < Gale::kMoments; ++m) {
                const Point a1 = placed(v[0], m, out[v[0]]), b1 = placed(v[1], m, out[v[1]]), d1 = placed(v[2], m, out[v[2]]);
                if ((b1.x - a1.x) * (d1.y - a1.y) - (b1.y - a1.y) * (d1.x - a1.x) >= 0.5 * whole) continue;
                any = true;
                for (const int i : v) which[i] = 1;
                break;
            }
        }
        if (!any) break;
        // With what is round it, and more of that the longer it takes.
        for (int ring = 0; ring <= round / 6; ++ring) {
            const std::vector<uint8_t> was = which;
            for (size_t v = 0; v < n; ++v)
                if (was[v])
                    for (const auto &[to, step] : beside[v]) which[to] = 1;
        }
        even(&which);
        changed = std::move(which);
    }
    // With `ease`, where the hair meets what rests the share of rest does not set in at once at its full rate of change:
    // the hair would fold along that line in a strong wind, the more the farther it goes there. So within the hair the
    // share is evened out over half the passage's least width there (kEase) and kept where that is more: the passage
    // itself changes evenly and stays as it is, and its edge on the hair's side is rounded into the hair. What is no hair
    // and the hair on a line keep their share and hold the evening there, so the line goes as far as before; and nothing
    // rests less than before, so what was still stays still. Below kFaint of the evened share nothing more rests, or a
    // trace of rest would reach far into the hair and take a place of its bones everywhere.
    if (ease) {
        constexpr double kEase = 0.5, kFaint = 0.05;
        std::vector<double> rest(n), reach(n);
        for (size_t v = 0; v < n; ++v) rest[v] = 1 - out[v], reach[v] = strand[v] && !on[v] ? kEase * kPassage * most[v] : 0;
        const std::vector<double> evened = rig::Evened(mesh, rest, reach);
        for (size_t v = 0; v < n; ++v)
            if (const double r = (evened[v] - kFaint) / (1 - kFaint); reach[v] > 0 && r > rest[v]) out[v] = 1 - std::min(1.0, r);
    }
    // The evening may have given what was painted to stay a little of what goes beside it.
    if (!held.empty())
        for (size_t v = 0; v < n; ++v) out[v] = std::min(out[v], 1 - held[v]);
    for (double &v : out) v = 1 - v;
    return out;
}

// How much of each vertex rests where only `held` says so, by vertex (StillOf), while the chains that sway move that
// `moving` is bound to alone: at least that, and around it as much more as a Passage asks for, so that what moves beside
// it is not creased at its edge.
std::vector<double> HeldOf(const rig::Rig &moving, const std::vector<double> &held) {
    const Passage passage(moving.mesh, GaleOn(moving).most);
    std::vector<double> goes(held.size());
    for (size_t v = 0; v < held.size(); ++v) goes[v] = 1 - held[v];
    passage.Limit(&goes);
    for (double &v : goes) v = 1 - v;
    return goes;
}

// Lays the chain that holds what the others do not move: along the middle of that, upright unless it clearly
// lies another way. Nothing when there is no such place.
std::optional<Chain> RestOf(const Skeleton &s, const From &from, Told *told) {
    // To whole units, as Bound has them.
    const double width = std::floor(s.width + 0.5), height = std::floor(s.height + 0.5);
    std::vector<Line> lines;
    for (const Chain &o : s.chains) {
        lines.emplace_back();
        for (const Point &p : o.joints) lines.back().push_back({std::floor(p.x * width + 0.5), std::floor(p.y * height + 0.5)});
    }
    const Strands strands = StrandsOf(told, width, height, *from.picture, from.mask.get(), lines, 1);
    Cells c = told->cells;
    for (const std::vector<uint8_t> &strand : strands)
        for (size_t i = 0; i < c.in.size(); ++i) c.in[i] = c.in[i] && !strand[i];
    constexpr double kFar = 1e12;
    c.room.assign(c.in.size(), kFar);
    for (size_t i = 0; i < c.in.size(); ++i)
        if (!c.in[i]) c.room[i] = 0;
    for (int x = 0; x < c.w; ++x) Spread(&c.room[(size_t)x], c.h, c.w);
    for (int y = 0; y < c.h; ++y) Spread(&c.room[c.At(0, y)], c.w, 1);
    // The sides of the picture are an outline as well, but a figure cut off there goes on beyond.
    for (size_t i = 0; i < c.room.size(); ++i) {
        const double x = (double)(i % c.w), y = (double)(i / c.w);
        c.room[i] = std::min(std::sqrt(c.room[i]), 2 * (1 + std::min({x, y, c.w - 1 - x, c.h - 1 - y})));
    }
    // The largest of the pieces it is in, each place by as much as is round it: an arm or a hem says little of where the
    // middle is.
    std::vector<double> much(c.in.size(), 0);
    std::vector<int> next;
    for (size_t first = 0; first < c.in.size(); ++first) {
        if (c.room[first] < 1 || much[first]) continue;
        std::vector<int> piece{(int)first};
        much[first] = c.room[first] * c.room[first];
        for (size_t n = 0; n < piece.size(); ++n)
            for (const auto [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                const int x = piece[n] % c.w + dx, y = piece[n] / c.w + dy;
                if (x < 0 || y < 0 || x >= c.w || y >= c.h) continue;
                const int to = (int)c.At(x, y);
                if (c.room[to] < 1 || much[to]) continue;
                much[to] = c.room[to] * c.room[to];
                piece.push_back(to);
            }
        if (piece.size() > next.size()) next = std::move(piece);
    }
    if (next.empty()) return std::nullopt;
    const int thickest = *std::max_element(next.begin(), next.end(), [&](int a, int b) { return c.room[a] < c.room[b]; });
    const double most = c.room[thickest];
    double all = 0;
    Point middle;
    for (const int i : next) all += much[i], middle.x += much[i] * (i % c.w), middle.y += much[i] * (i / c.w);
    middle = {middle.x / all, middle.y / all};
    double xx = 0, yy = 0, xy = 0;
    for (const int i : next) {
        const double x = i % c.w - middle.x, y = i / c.w - middle.y;
        xx += much[i] * x * x, yy += much[i] * y * y, xy += much[i] * x * y;
    }
    // Which way it is long, and how much longer than wide.
    const double mean = (xx + yy) / 2, apart = std::hypot((xx - yy) / 2, xy), turn = std::atan2(2 * xy, xx - yy) / 2;
    Point way{std::cos(turn), std::sin(turn)};
    if (way.y > 0) way = {-way.x, -way.y};  // from below upwards, as a body is held
    if (mean + apart < 4 * (mean - apart) || -way.y > 0.85) way = {0, -1};

    // Across that way, strip by strip, where the middle is, and then evenly, over a third of the length.
    const auto along = [&](int i) { return (i % c.w - middle.x) * way.x + (i / c.w - middle.y) * way.y; };
    const auto across = [&](int i) { return (i / c.w - middle.y) * way.x - (i % c.w - middle.x) * way.y; };
    const int range = c.w + c.h;
    std::vector<double> sum((size_t)range * 2 + 1), off(sum.size()), thick(sum.size());
    for (const int i : next) {
        const size_t strip = (size_t)(std::lround(along(i)) + range);
        sum[strip] += much[i], off[strip] += much[i] * across(i), thick[strip] = std::max(thick[strip], c.room[i]);
    }
    size_t first = sum.size(), last = 0;
    for (size_t i = 0; i < sum.size(); ++i)
        if (thick[i] >= 0.35 * most) first = std::min(first, i), last = i;
    const double reach = std::max(2.0, (double)(last - first) / 3);
    const auto at = [&](double strip) {
        double weight = 0, side = 0;
        for (size_t i = first; i <= last; ++i) {
            const double d = ((double)i - strip) / reach, w = std::exp(-2 * d * d);
            weight += w * sum[i], side += w * off[i];
        }
        side /= weight;
        const double ahead = strip - range;
        return Point{(middle.x + way.x * ahead - way.y * side + 0.5) * c.size, (middle.y + way.y * ahead + way.x * side + 0.5) * c.size};
    };
    Line line;
    if ((double)(last - first) * c.size < 0.06 * kSide) {
        const Point m = c.Middle((size_t)thickest);
        const double half = std::clamp(0.6 * most * c.size, 0.01 * kSide, 0.06 * kSide);
        line = {{m.x, m.y + half}, {m.x, m.y - half}};
    } else {
        for (int i = 0; i <= 24; ++i) line.push_back(at((double)first + (double)(last - first) * i / 24));
        const int parts = LengthOf(line) > 0.45 * kSide ? 3 : 2;
        line = Divided(line, parts);
    }
    Chain rest;
    rest.id = kRest;
    rest.stiff = true;
    for (const Point &p : line) rest.joints.push_back(InBox(s, p));
    rest.was.resize(line.size() - 1);
    return rest;
}

// --- the edits --------------------------------------------------------------------------------------

Point PointOf(const json::Value &v) {
    if (v.size() != 2 || !v[(size_t)0].IsNumber() || !v[(size_t)1].IsNumber()) return {std::nan(""), std::nan("")};
    return {std::clamp(v[(size_t)0].Num(), -0.95, 1.95), std::clamp(v[(size_t)1].Num(), -0.95, 1.95)};
}
bool Good(Point p) { return std::isfinite(p.x) && std::isfinite(p.y); }

struct Editing {
    Skeleton s;
    Made out;
    bool laid = false;  // the rest is to be laid anew
    // Chains a part of which is a chain of its own now, and that chain: what was painted goes to both.
    std::vector<std::pair<std::wstring, std::wstring>> parted;

    bool Refuse(const char *key) {
        out.why = i18n::Tr(key);
        return false;
    }
    bool Gone() { return Refuse("project.refused.gone"); }

    // A chain the person changes is theirs: what was laid for them no longer moves by itself.
    Chain *Own(const json::Value &v) {
        Chain *c = s.Find(v[L"chain"].Str());
        if (!c || c->id != kRest) return c;
        std::wstring id = kTorso;
        for (int n = 2; s.Find(id); ++n) id = std::wstring(kTorso) + L"-" + std::to_wstring(n);
        for (Chain &o : s.chains)
            if (o.on == kRest) o.on = id;
        c->id = id;
        return c;
    }
    bool ShortBone(const Chain &c) const {
        const Line line = LineOf(s, c);
        for (size_t i = 1; i < line.size(); ++i)
            if (Off(line[i - 1], line[i]) < kShortestBone * kSide) return true;
        return false;
    }
    // Whether the bone `bone` of the chain `on` is, or hangs from, one of `c` from `at` on.
    bool Under(const std::wstring &on, int bone, const Chain &c, int at) {
        const Chain *up = s.Find(on);
        for (size_t steps = 0; up && steps <= s.chains.size(); ++steps) {
            if (up->id == c.id) return bone >= at;
            bone = up->bone;
            up = up->on.empty() ? nullptr : s.Find(up->on);
        }
        return false;
    }
    // The bones of a chain from `at` on as a chain of their own, which hangs where it did. Moves the chains along.
    Chain *Part(const std::wstring &id, int at) {
        Chain *c = s.Find(id);
        Chain rest;
        rest.id = FreshId(s, L"bone");
        rest.stiff = c->stiff;
        rest.on = c->id;
        rest.bone = at - 1;
        rest.joints.assign(c->joints.begin() + at, c->joints.end());
        rest.was.assign(c->was.begin() + at, c->was.end());
        c->joints.resize((size_t)at + 1);
        c->was.resize((size_t)at);
        for (Chain &o : s.chains)
            if (o.on == id && o.bone >= at) o.on = rest.id, o.bone -= at;
        parted.emplace_back(id, rest.id);
        // In front of what it was in front of.
        return &*s.chains.insert(s.chains.begin() + (c - s.chains.data()) + 1, std::move(rest));
    }
    // What hangs from a chain whose bones are others now hangs from the one nearest to it.
    void HangAgain(const Chain &c) {
        for (Chain &o : s.chains)
            if (o.on == c.id) o.bone = NearestBone(s, c, o.joints.front());
    }

    bool Draw(const json::Value &v) {
        Line line;
        for (const json::Value &p : v[L"points"].Items()) {
            const Point at = PointOf(p);
            if (!Good(at)) return Refuse("project.refused.value");
            if (line.empty() || Off(line.back(), Units(s, at)) > 1) line.push_back(Units(s, at));
            if (line.size() > 4096) return Refuse("project.refused.value");
        }
        const bool stiff = v[L"stiff"].Bool(), single = v[L"single"].Bool();
        Chain *begun = s.Find(v[L"from"][L"chain"].Str());
        const int at = begun ? (int)std::clamp(v[L"from"][L"at"].Num(), 0.0, (double)begun->bones()) : 0;
        if (begun && !line.empty()) line.front() = Units(s, begun->joints[at]);
        if (line.size() < 2 || LengthOf(line) < (single ? kShortestPlaced : kShortestChain) * kSide) return Refuse("project.refused.bone_short");
        // A line of a few points was set point by point; one of many was drawn.
        line = line.size() > 12 ? Calmed(line) : stiff ? line : Through(line);
        if (single) line = {line.front(), line.back()};
        const int wanted = single ? 1 : (int)std::clamp(v[L"parts"].Num(), 0.0, (double)kMostParts);
        const double length = LengthOf(line) / kSide, turn = TurnOf(line);
        Line joints;
        if (wanted) joints = Divided(line, wanted);
        else if (stiff) joints = line.size() > 12 ? Corners(line, 0.03 * kSide) : line;
        // Enough for its bends, and a wave can run down it.
        else joints = Divided(line, std::clamp((int)std::lround(std::max(length / 0.14, turn / 35)), 3, 8));
        if (joints.size() > kMostParts + 1) joints = Divided(joints, kMostParts);

        const bool first = s.chains.empty();
        if (!single && begun && at == begun->bones() && begun->stiff == stiff && begun->id != kRest) {
            for (size_t i = 1; i < joints.size(); ++i) begun->joints.push_back(InBox(s, joints[i])), begun->was.emplace_back();
            if (begun->bones() > (int)rig::kMaxBones) return Many();
            out.drawn.push_back(begun->id);
        } else {
            Chain c;
            c.id = FreshId(s, L"bone");
            c.stiff = stiff;
            for (const Point &p : joints) c.joints.push_back(InBox(s, p));
            c.was.resize(joints.size() - 1);
            // Drawn where the rest was laid, it is what the person wants there.
            if (Chain *rest = s.Find(kRest); rest && stiff) {
                const Line there = Divided(LineOf(s, *rest), 24);
                const auto closest = std::count_if(there.begin(), there.end(), [&](Point p) { return Away(joints, p) < 0.08 * kSide; });
                if (closest * 3 >= (std::ptrdiff_t)there.size()) {
                    for (Chain &o : s.chains)
                        if (o.on == kRest) o.on = c.id;
                    s.chains.erase(s.chains.begin() + (rest - s.chains.data()));
                    begun = nullptr;
                    s.chains.push_back(c);
                    HangAgain(c);
                    for (Chain &o : s.chains)
                        if (o.id == c.id) Hang(s, &o);
                    return Drawn(c.id, v);
                }
            }
            if (begun && at) c.on = begun->id, c.bone = at - 1;
            else if (begun) c.on = begun->on, c.bone = begun->bone;
            const Chain *on = begun ? nullptr : s.Find(v[L"on"].Str());
            if (on) c.on = on->id, c.bone = (int)std::clamp(v[L"bone"].Num(), 0.0, on->bones() - 1.0);
            s.chains.push_back(std::move(c));
            if (!begun && !on) Hang(s, &s.chains.back());
            if (!Drawn(s.chains.back().id, v)) return false;
        }
        // The first strand: the rest of the figure is held from now on.
        laid = laid || s.Find(kRest) || (first && !stiff);
        return true;
    }
    bool Drawn(const std::wstring &id, const json::Value &v) {
        out.drawn.push_back(id);
        Written sway;
        for (const auto &[name, value] : v[L"sway"].Members())
            if (value.IsNumber()) sway.emplace_back(name, scenedrag::Text(value.Num()));
        if (!sway.empty()) out.sways.emplace_back(id + L"-1", std::move(sway));
        return true;
    }
    // What hung from a chain hangs from what that hung from.
    void Remove(const Chain *c) {
        const Chain gone = *c;
        s.chains.erase(s.chains.begin() + (c - s.chains.data()));
        for (Chain &o : s.chains)
            if (o.on == gone.id) o.on = gone.on, o.bone = gone.bone;
    }
    // A bone out of a chain of several: its children hang from its parent, the next one of the chain among them, and the
    // one before it reaches on to where that begins. The first one's sway, which moves the whole chain, is the next
    // one's.
    bool Drop(Chain *c, int at) {
        const Chain was = *c;
        for (Chain &o : s.chains) {
            if (o.on != was.id || o.bone < at) continue;
            if (o.bone > at || at) --o.bone;
            else o.on = was.on, o.bone = was.bone;
        }
        c->joints.erase(c->joints.begin() + (at == was.bones() - 1 ? at + 1 : at));
        c->was.erase(c->was.begin() + at);
        if (!at && !was.was[0].empty()) out.swayed.emplace_back(was.was[0], c->id + L"-1");
        return true;
    }
    bool Many() {
        out.why = i18n::Tr("project.refused.bones", {{L"n", std::to_wstring(rig::kMaxBones)}});
        return false;
    }

    bool One(const json::Value &v) {
        const std::wstring what = v[L"do"].Str();
        if (what == L"draw") return Draw(v);
        if (what == L"remove") {
            for (const json::Value &id : v[L"chains"].Items()) {
                const Chain *c = s.Find(id.Str());
                if (!c) return Gone();
                Remove(c);
            }
            laid = laid || s.Find(kRest);
            return true;
        }
        if (what == L"drop") {
            // One with a single bone goes altogether.
            Chain *of = s.Find(v[L"chain"].Str());
            if (!of) return Gone();
            const double n = v[L"at"].Num(-1);
            if (!(n >= 0 && n < of->bones())) return Refuse("project.refused.value");
            if (of->bones() > 1) return Drop(Own(v), (int)n);
            Remove(of);
            laid = laid || s.Find(kRest);
            return true;
        }
        Chain *c = Own(v);
        if (!c) return Gone();
        const int last = c->bones();
        const double number = v[L"at"].Num(-1);
        const int at = number >= 0 && number <= last ? (int)number : -1;
        if (what == L"joint") {
            const Point to = PointOf(v[L"to"]);
            if (at < 0 || !Good(to)) return Refuse("project.refused.value");
            const Point was = c->joints[at];
            c->joints[at] = to;
            // A branch that begins at this joint stays at it.
            for (Chain &o : s.chains)
                if (o.on == c->id && Off(Units(s, o.joints.front()), Units(s, was)) < 2) o.joints.front() = to;
            return ShortBone(*c) ? Refuse("project.refused.bone_short") : true;
        }
        if (what == L"split") {
            if (at < 0 || at == last) return Refuse("project.refused.value");
            const Point to = v[L"to"].size() ? PointOf(v[L"to"]) : Mix(c->joints[at], c->joints[(size_t)at + 1], 0.5);
            if (!Good(to)) return Refuse("project.refused.value");
            if (last == kMostParts * 2) return Many();
            c->joints.insert(c->joints.begin() + at + 1, to);
            c->was.insert(c->was.begin() + at + 1, std::wstring());
            HangAgain(*c);
            return ShortBone(*c) ? Refuse("project.refused.bone_short") : true;
        }
        if (what == L"join") {
            if (at < 0 || last < 2) return Refuse("project.refused.value");
            c->joints.erase(c->joints.begin() + at);
            // What moves the chain is its first bone's: that one stays the first.
            c->was.erase(c->was.begin() + std::clamp(at, 1, last - 1));
            HangAgain(*c);
            return true;
        }
        if (what == L"parts") {
            const double parts = v[L"parts"].Num();
            if (!(parts >= 1 && parts <= kMostParts)) return Refuse("project.refused.value");
            const Line line = LineOf(s, *c), joints = Divided(c->stiff ? line : Through(line), (int)parts);
            c->joints.clear();
            for (const Point &p : joints) c->joints.push_back(InBox(s, p));
            c->was.resize((size_t)parts);
            HangAgain(*c);
            return ShortBone(*c) ? Refuse("project.refused.bone_short") : true;
        }
        if (what == L"stiff") {
            c->stiff = v[L"on"].Bool();
            return true;
        }
        if (what == L"parent") {
            // The rest of the figure may have become the person's own just now (Own).
            const std::wstring said = v[L"on"].Str(), on = said == kRest && !s.Find(kRest) ? c->id : said;
            const Chain *parent = on.empty() ? nullptr : s.Find(on);
            if (!on.empty() && !parent) return Gone();
            const int bone = parent ? (int)std::clamp(v[L"bone"].Num(), 0.0, parent->bones() - 1.0) : 0, from = std::max(0, at);
            if (from == last) return Refuse("project.refused.value");
            if (parent && Under(on, bone, *c, from)) return Refuse("project.refused.bone_loop");
            // It hangs there already.
            if (from && on == c->id && bone == from - 1) return true;
            if (from) c = Part(c->id, from);
            c->on = on;
            c->bone = bone;
            return true;
        }
        ALOG(L"project: the page asked for a change of bones there is not: %s", what.c_str());
        return Refuse("project.refused.value");
    }
};

}  // namespace

Chain *Skeleton::Find(const std::wstring &id) {
    for (Chain &c : chains)
        if (c.id == id) return &c;
    return nullptr;
}

Skeleton Of(const rig::Rig &r) {
    Skeleton s;
    s.width = r.mesh.width;
    s.height = r.mesh.height;
    std::vector<std::pair<std::wstring, int>> at;  // the chain and the place in it of each bone
    for (const rig::BoundBone &b : r.bones) {
        const Point head{b.headX / s.width, b.headY / s.height}, tail{b.tailX / s.width, b.tailY / s.height};
        std::wstring of, before;
        long long n = 0, m = 0;
        const bool numbered = Numbered(b.id, &of, &n);
        if (numbered && n > 1 && b.parent >= 0) {
            const rig::BoundBone &p = r.bones[b.parent];
            Chain *c = s.Find(at[b.parent].first);
            if (Numbered(p.id, &before, &m) && before == of && m + 1 == n && p.stiff == b.stiff && p.tailX == b.headX && p.tailY == b.headY &&
                c && at[b.parent].second + 1 == c->bones()) {
                c->joints.push_back(tail);
                c->was.push_back(b.id);
                at.emplace_back(c->id, c->bones() - 1);
                continue;
            }
        }
        Chain c;
        c.id = numbered && n == 1 && !s.Find(of) ? of : b.id.substr(0, rig::kMaxId - 4);
        while (s.Find(c.id)) c.id = FreshId(s, L"bone");
        c.stiff = b.stiff;
        c.joints = {head, tail};
        c.was = {b.id};
        if (b.parent >= 0) c.on = at[b.parent].first, c.bone = at[b.parent].second;
        at.emplace_back(c.id, 0);
        s.chains.push_back(std::move(c));
    }
    return s;
}

std::vector<rig::Bone> BonesOf(const Skeleton &s) {
    std::vector<rig::Bone> bones;
    std::map<std::wstring, int> first;  // a chain's first bone
    while (first.size() < s.chains.size()) {
        const size_t done = first.size();
        for (const Chain &c : s.chains) {
            if (first.count(c.id) || (!c.on.empty() && !first.count(c.on))) continue;
            int parent = c.on.empty() ? -1 : first[c.on] + c.bone;
            first[c.id] = (int)bones.size();
            for (int b = 0; b < c.bones(); ++b) {
                const Point h = c.joints[b], t = c.joints[(size_t)b + 1];
                bones.push_back({c.id + L"-" + std::to_wstring(b + 1), parent, h.x, h.y, t.x, t.y, c.stiff});
                parent = (int)bones.size() - 1;
            }
        }
        if (first.size() == done) break;  // none: a chain never hangs from what hangs from it
    }
    return bones;
}

namespace {
// Whether any of a chain lies over what its layer shows: in its picture's box, where the picture, and the layer's mask if it
// has one, are not transparent. A chain drawn wholly beside the picture would bend nothing.
bool OnPicture(const Chain &c, const sd::Pixels &picture, const sd::Pixels *mask) {
    constexpr int kSamples = 24;  // along each bone
    constexpr uint8_t kSeen = 8;
    const bool masked = mask && sd::Valid(*mask) && mask->format == sd::Format::Mask;
    const auto at = [](const sd::Pixels &p, Point f) { return (size_t)std::clamp((int)(f.y * p.height), 0, p.height - 1) * p.width + std::clamp((int)(f.x * p.width), 0, p.width - 1); };
    for (size_t i = 1; i < c.joints.size(); ++i)
        for (int k = 0; k <= kSamples; ++k) {
            const Point f = Mix(c.joints[i - 1], c.joints[i], (double)k / kSamples);
            if (!(f.x >= 0 && f.y >= 0 && f.x < 1 && f.y < 1)) continue;
            if (picture.bytes[at(picture, f) * 4 + 3] < kSeen) continue;
            if (masked && mask->bytes[at(*mask, f)] < kSeen) continue;
            return true;
        }
    return false;
}

bool BoundWith(Told *told, const rig::Mesh &mesh, const std::vector<rig::Bone> &bones, const sd::Pixels *picture, const sd::Pixels *mask, int how, rig::Rig *out, std::wstring *why,
               const sd::Pixels *still) {
    const std::vector<double> held = how >= 1 ? StillOf(mesh, still) : std::vector<double>();
    // The bones' lines by chain, to whole units: a rig that was written and read has its bones so.
    rig::Resting resting;
    resting.bones.resize(bones.size(), 0);
    bool rests = false, others = false;
    std::vector<std::pair<std::wstring, Line>> lines;
    for (size_t i = 0; i < bones.size(); ++i) {
        const rig::Bone &b = bones[i];
        const std::wstring chain = b.id.substr(0, b.id.rfind(L'-'));
        if (chain == kRest && b.stiff) {
            resting.bones[i] = 1, rests = true;
            continue;
        }
        others = others || b.stiff;
        const auto units = [](double v, int side) { return std::floor(v * side + 0.5); };
        const Point head{units(b.headX, mesh.width), units(b.headY, mesh.height)}, tail{units(b.tailX, mesh.width), units(b.tailY, mesh.height)};
        const auto at = std::find_if(lines.begin(), lines.end(), [&](const auto &l) { return l.first == chain; });
        if (at == lines.end()) lines.push_back({chain, {head, tail}});
        else at->second.push_back(tail);
    }
    if (how < 1 || !rests || others || lines.empty() || !picture || !sd::Valid(*picture)) {
        if (held.empty()) return rig::Bind(mesh, bones, out, why);
        // What was painted to stay goes with the chains that bend at their joints alone, the figure's, and not with those
        // that sway.
        rig::Resting kept;
        kept.bones.resize(bones.size(), 0);
        for (size_t i = 0; i < bones.size(); ++i) kept.bones[i] = bones[i].stiff;
        if (std::none_of(kept.bones.begin(), kept.bones.end(), [](uint8_t b) { return b != 0; })) return rig::Bind(mesh, bones, out, why);
        kept.much = [&held](const rig::Rig &moving) { return HeldOf(moving, held); };
        if (!rig::Bind(mesh, bones, out, why, &kept)) return false;
        if (out->how == 1) out->how = how;
        return true;
    }
    std::vector<Line> all;
    for (auto &l : lines) all.push_back(std::move(l.second));
    const Strands strands = StrandsOf(told, mesh.width, mesh.height, *picture, mask, all, how);
    resting.much = [&, how](const rig::Rig &moving) { return RestingOf(moving, told->cells, strands, all, how >= 4, held); };
    // From 4 on, where the hair meets what rests nothing changes at once: the share of rest sets in gradually (RestingOf), and
    // a bone of the hair that has to give its place to what rests gives way before it, as far before as the strongest wind
    // asks for.
    if (how >= 4) resting.giving = [](const std::vector<rig::BoundBone> &bound) { return GaleOf(bound, Gale::kMoments); };
    // Two strands or more: where they share hair, each is to pass into the other as far as they sway apart in the strongest
    // wind, and only in hair, as their cells tell it.
    if (how >= 3 && all.size() > 1) {
        resting.wind = [](const std::vector<rig::BoundBone> &bound) { return GaleOf(bound, 24); };
        const Cells &c = told->cells;
        resting.hair.assign(mesh.vertices.size(), 0);
        for (size_t v = 0; v < mesh.vertices.size(); ++v) {
            const size_t cell = c.At(std::clamp((int)(mesh.vertices[v].x / c.size), 0, c.w - 1), std::clamp((int)(mesh.vertices[v].y / c.size), 0, c.h - 1));
            resting.hair[v] = std::any_of(strands.begin(), strands.end(), [&](const std::vector<uint8_t> &strand) { return strand[cell] != 0; });
        }
    }
    if (!rig::Bind(mesh, bones, out, why, &resting)) return false;
    // rig::Bind says only that a chain held what rests; how that was told is said here.
    if (out->how == 1) out->how = how;
    return true;
}
}  // namespace

bool Bound(const rig::Mesh &mesh, const std::vector<rig::Bone> &bones, const sd::Pixels *picture, const sd::Pixels *mask, int how, rig::Rig *out, std::wstring *why,
           const sd::Pixels *still) {
    Told told;
    return BoundWith(&told, mesh, bones, picture, mask, how, out, why, still);
}

std::vector<double> StillOf(const rig::Mesh &mesh, const sd::Pixels *still) {
    if (!still || !sd::Valid(*still) || still->format != sd::Format::Mask || mesh.width < 1 || mesh.height < 1) return {};
    if (std::all_of(still->bytes.begin(), still->bytes.end(), [](uint8_t v) { return v == 0; })) return {};
    std::vector<double> out(mesh.vertices.size());
    const auto at = [&](int x, int y) { return (double)still->bytes[(size_t)y * still->width + x]; };
    for (size_t v = 0; v < out.size(); ++v) {
        // Bilinear between the mask's pixel middles, as the mesh's sizes are (rig_mesh.cpp).
        const double u = std::clamp((double)mesh.vertices[v].x / mesh.width * still->width - 0.5, 0.0, still->width - 1.0);
        const double w = std::clamp((double)mesh.vertices[v].y / mesh.height * still->height - 0.5, 0.0, still->height - 1.0);
        const int x0 = (int)u, y0 = (int)w, x1 = std::min(x0 + 1, still->width - 1), y1 = std::min(y0 + 1, still->height - 1);
        const double fx = u - x0, fy = w - y0;
        out[v] = ((1 - fy) * ((1 - fx) * at(x0, y0) + fx * at(x1, y0)) + fy * ((1 - fx) * at(x0, y1) + fx * at(x1, y1))) / 255;
    }
    return out;
}

Made Same(rig::Rig rig) {
    Made out;
    for (const rig::BoundBone &b : rig.bones) out.bones.emplace_back(b.id, b.id);
    for (const Chain &c : Of(rig).chains) out.chains.emplace_back(c.id, c.id);
    out.rig = std::make_shared<const rig::Rig>(std::move(rig));
    return out;
}

Made Make(const From &from, const std::vector<json::Value> &edits) {
    Editing e;
    const auto refuse = [](const char *key) {
        Made m;
        m.why = i18n::Tr(key);
        return m;
    };
    if (!from.picture || !sd::Valid(*from.picture) || from.picture->format != sd::Format::Color) return refuse("project.refused.gone");
    if (from.rig) e.s = Of(*from.rig);
    // Strokes of the weights' brush, and edits of the shapes, change no bone and no mesh.
    if (from.rig && !edits.empty() && std::all_of(edits.begin(), edits.end(), [](const json::Value &v) { return v[L"do"].Str() == L"weigh" || IsShapeEdit(v); })) {
        rig::Rig made = *from.rig;
        std::vector<json::Value> shaping;
        for (const json::Value &v : edits)
            if (v[L"do"].Str() == L"weigh") Paint(&made, StrokeOf(v));
            else shaping.push_back(v);
        ShapesMade shapes;
        if (!shaping.empty() && !EditShapes(&made, shaping, &shapes)) {
            Made refused;
            refused.why = shapes.why;
            return refused;
        }
        Made out = Same(std::move(made));
        out.drawn = std::move(shapes.made);
        out.named = std::move(shapes.named);
        return out;
    }
    // The picture's shape may be another than that of the one the rig was made for.
    const double w = from.picture->width, h = from.picture->height;
    e.s.width = kSide * std::min(1.0, w / h);
    e.s.height = kSide * std::min(1.0, h / w);
    std::map<std::wstring, std::wstring> before;  // the chain each bone there was is of
    for (const Chain &c : e.s.chains)
        for (const std::wstring &bone : c.was) before.emplace(bone, c.id);
    bool anew = false;  // the weights as they are by themselves
    for (const json::Value &v : edits)
        if (v[L"do"].Str() == L"unpaint") {
            anew = true;
        } else if (!e.One(v)) {
            Made m;
            m.why = e.out.why;
            return m;
        }
    // A chain drawn now that misses the picture altogether is refused, as one whose mesh could not be made is.
    for (const std::wstring &id : e.out.drawn)
        if (const Chain *c = e.s.Find(id); c && !OnPicture(*c, *from.picture, from.mask.get())) return refuse("project.refused.bones_outside");
    // And what was parted from its chain.
    for (const auto &[whole, part] : e.parted) e.out.drawn.push_back(part);
    Told told;
    if (e.laid) {
        auto &list = e.s.chains;
        std::vector<std::wstring> was;
        if (const Chain *rest = e.s.Find(kRest)) {
            was = rest->was;
            list.erase(list.begin() + (rest - list.data()));
        }
        for (Chain &c : list)
            if (c.on == kRest) c.on.clear(), c.bone = -1;
        if (std::optional<Chain> rest = list.empty() ? std::nullopt : RestOf(e.s, from, &told)) {
            for (size_t i = 0; i < rest->was.size() && i < was.size(); ++i) rest->was[i] = was[i];
            list.insert(list.begin(), std::move(*rest));
        }
        // What hung from the one there was, or what had nothing to hang from before there was one.
        for (Chain &c : list)
            if (c.on.empty() && c.id != kRest && (c.bone < 0 || (!c.stiff && was.empty()))) Hang(e.s, &c);
    }
    Made out = std::move(e.out);
    if (e.s.chains.empty()) {
        // Without bones there is no rig, and nothing for its shapes to move.
        if (from.rig)
            for (const rig::Shape &shape : from.rig->shapes) out.lost.push_back(shape.id);
        return out;
    }
    const std::vector<rig::Bone> bones = BonesOf(e.s);
    if (bones.size() > rig::kMaxBones) {
        e.Many();
        Made m;
        m.why = e.out.why;
        return m;
    }
    for (const Chain &c : e.s.chains) {
        for (int b = 0; b < c.bones(); ++b)
            if (!c.was[b].empty()) out.bones.emplace_back(c.was[b], c.id + L"-" + std::to_wstring(b + 1));
        // A part taken off a chain is another one.
        if (std::any_of(e.parted.begin(), e.parted.end(), [&](const auto &p) { return p.second == c.id; })) continue;
        const auto of = std::find_if(c.was.begin(), c.was.end(), [](const std::wstring &bone) { return !bone.empty(); });
        if (of != c.was.end()) out.chains.emplace_back(before.at(*of), c.id);
    }
    // What was painted is found beside the rest: it takes as long as new weights do.
    std::future<Painted> painted;
    if (from.rig && !anew)
        painted = std::async(std::launch::async, [&from] {
            const sd::Pixels *still = (from.stillWas ? from.rigStill : from.still).get();
            return from.rigPicture ? PaintedOf(*from.rig, from.rigPicture.get(), from.rigMask.get(), still) : PaintedOf(*from.rig, from.picture.get(), from.mask.get(), still);
        });
    rig::MeshOptions options;
    // As many points as the person asked for, and reaching as far as the effects need, or the person asked.
    options.spacing /= std::clamp(from.detail, project::MeshSetup::kLeastDetail, project::MeshSetup::kMostDetail);
    if (from.margin > 0) options.margin = from.margin * from.picture->height;
    if (from.outward > 0) options.margin = std::max(options.margin, std::min(from.outward, project::MeshSetup::kMostMargin) * std::max(w, h));
    if (from.finer && sd::Valid(*from.finer) && from.finer->format == sd::Format::Mask) options.finer = from.finer.get();
    rig::Mesh mesh;
    auto made = std::make_shared<rig::Rig>();
    std::wstring why;
    // A locked mesh stays as it is: the bones are bound to it again.
    if (from.locked && from.rig) mesh = from.rig->mesh;
    if (!((from.locked && from.rig) || rig::BuildMesh(*from.picture, from.mask.get(), &bones, options, &mesh, &why)) ||
        !BoundWith(&told, mesh, bones, from.picture.get(), from.mask.get(), rig::kHows - 1, made.get(), &why, from.still.get())) {
        ALOG(L"project: no rig: %s", why.c_str());
        return refuse("project.refused.bones_outside");
    }
    if (painted.valid()) {
        auto chains = out.chains;
        for (const auto &[whole, part] : e.parted)
            for (size_t i = 0, n = chains.size(); i < n; ++i)
                if (chains[i].second == whole) chains.emplace_back(chains[i].first, part);
        Carry(painted.get(), chains, made.get());
    }
    // The shapes the mesh had, on the mesh it has now: the same mesh keeps them as they were.
    if (from.rig) CarryShapes(*from.rig, made.get(), &out.lost);
    out.rig = std::move(made);
    return out;
}

double MarginOf(const sg::Document &document, const sg::Node &layer) {
    static const std::vector<sg::AttributeInfo> table = sg::AttributeTable();
    double out = 0;
    for (const sg::Effect &e : layer.effects) {
        // From here on effects are applied to the bent picture.
        if (e.type == L"glow" || e.type == L"rays" || e.type == L"blur") break;
        if (e.hidden) continue;
        // The most a parameter comes to, however it is moved or set.
        const auto most = [&](const wchar_t *name) {
            const auto size = [&](const std::wstring &text) {
                if (text.empty()) return 0.0;
                if (text[0] != L'$') return std::abs(wcstod(text.c_str(), nullptr));
                const sg::Setting *s = document.FindSetting(text.substr(1));
                return s ? std::max({std::abs(s->base.min), std::abs(s->base.max), std::abs(wcstod(s->base.fallback.c_str(), nullptr))}) : 0.0;
            };
            double base = 0, adds = 0;
            const auto written = std::find_if(e.params.begin(), e.params.end(), [&](const auto &p) { return p.first == name; });
            if (written != e.params.end()) base = size(written->second);
            else
                for (const sg::AttributeInfo &a : table)
                    if (a.element == L"effect " + e.type && a.name == name) base = size(a.fallback);
            for (const sg::Motion &m : layer.motions) {
                if (m.property != e.id + L"." + name) continue;
                // Additive keys add as much as their largest, at their full weight.
                double keys = 0;
                for (const sg::Key &k : m.keys) keys = std::max(keys, size(k.value));
                if (m.add) adds += keys;
                else base = std::max(base, keys);
                base = std::max({base, size(m.from), size(m.to)});
                adds += size(m.amplitude);
            }
            return base + adds;
        };
        const std::wstring &t = e.type;
        if (t == L"bend") out += 0.12 * most(L"strength");
        else if (t == L"breathe" || t == L"flow" || t == L"jitter" || t == L"haze" || t == L"split") out += most(L"amount");
        else if (t == L"wave" || t == L"rings") out += most(L"amplitude");
    }
    // As far as a mesh reaches anyway.
    if (out <= 0.013) return 0;
    for (const double step : {0.02, 0.03, 0.045, 0.07, 0.1})
        if (out <= step - 0.002) return step;
    return 0.15;
}

void Write(json::Writer &w, const rig::Rig &r, const std::wstring &asset, const std::map<std::wstring, std::wstring> &names) {
    const Skeleton s = Of(r);
    w.BeginArray();
    for (const Chain &c : s.chains) {
        const auto named = names.find(asset + L"/" + c.id);
        std::wstring of, name = i18n::Tr("project.layer.torso");
        long long n = 0;
        if (named != names.end()) name = named->second;
        else if (c.id != kRest && c.id.rfind(kTorso, 0) != 0) name = Numbered(c.id, &of, &n) && of == L"bone" ? i18n::Tr("project.layer.bone", {{L"n", std::to_wstring(n)}}) : c.id;
        w.BeginObject().Member(L"id", c.id).Member(L"name", name).Member(L"named", named != names.end()).Member(L"stiff", c.stiff).Member(L"on", c.on).Member(L"bone", c.bone).Key(L"joints").BeginArray();
        for (const Point &p : c.joints) w.BeginArray().Number(std::round(p.x * 1e5) / 1e5).Number(std::round(p.y * 1e5) / 1e5).EndArray();
        w.EndArray().Key(L"bones").BeginArray();
        for (const std::wstring &bone : c.was) {
            const auto called = names.find(asset + L"/bone:" + bone);
            w.String(called == names.end() ? std::wstring() : called->second);
        }
        w.EndArray().EndObject();
    }
    w.EndArray();
}

void WriteShapes(json::Writer &w, const rig::Rig &r, const std::wstring &asset, const std::map<std::wstring, std::wstring> &names) {
    w.BeginArray();
    for (const rig::Shape &s : r.shapes) {
        const bool named = names.count(asset + L"/shape:" + s.id) > 0;
        w.BeginObject().Member(L"id", s.id).Member(L"name", ShapeName(asset, s.id, names)).Member(L"named", named).Member(L"moves", (int)s.moves.size()).EndObject();
    }
    w.EndArray();
}

std::wstring ShapeName(const std::wstring &asset, const std::wstring &shape, const std::map<std::wstring, std::wstring> &names) {
    if (const auto named = names.find(asset + L"/shape:" + shape); named != names.end()) return named->second;
    std::wstring of;
    long long n = 0;
    return Numbered(shape, &of, &n) && of == L"shape" ? i18n::Tr("project.layer.shape", {{L"n", std::to_wstring(n)}}) : shape;
}

std::wstring JointsOf(const rig::Rig &r, const std::vector<rig::BonePose> &pose) {
    const std::vector<rig::BoneMotion> motions = rig::Solve(r, pose);
    std::map<std::wstring, size_t> at;
    for (size_t i = 0; i < r.bones.size(); ++i) at[r.bones[i].id] = i;
    std::wstring out = L"{";
    for (const Chain &c : Of(r).chains) {
        out += (out.size() > 1 ? L",\"" : L"\"") + c.id + L"\":[";
        for (int i = 0; i <= c.bones(); ++i) {
            const size_t b = at[c.was[(size_t)std::max(0, i - 1)]];
            const rig::BoundBone &bone = r.bones[b];
            const rig::Place p = rig::Moved(r.mesh, motions[b], i ? bone.tailX : bone.headX, i ? bone.tailY : bone.headY);
            out += Format(i ? L",%.5f,%.5f" : L"%.5f,%.5f", p.x, p.y);
        }
        out += L"]";
    }
    return out + L"}";
}

std::wstring FramesOf(const rig::Rig &r, const std::vector<rig::BonePose> &pose) {
    const std::vector<rig::BoneMotion> motions = rig::Solve(r, pose);
    std::map<std::wstring, size_t> at;
    for (size_t i = 0; i < r.bones.size(); ++i) at[r.bones[i].id] = i;
    std::wstring out = L"{";
    for (const Chain &c : Of(r).chains) {
        out += (out.size() > 1 ? L",\"" : L"\"") + c.id + L"\":[";
        for (int i = 0; i < c.bones(); ++i) {
            const size_t bone = at[c.was[i]];
            const rig::BoneMotion &m = motions[bone];
            const rig::Place head = rig::Moved(r.mesh, m, r.bones[bone].headX, r.bones[bone].headY);
            const double cs = (double)m.real[0] * m.real[0] - (double)m.real[1] * m.real[1], sn = 2.0 * m.real[0] * m.real[1];
            const double a = 1.0 + m.stretch[0], b = m.stretch[1], d = m.stretch[2], e = 1.0 + m.stretch[3];
            out += Format(i ? L",%.5f,%.5f,%.5f,%.5f,%.5f,%.5f" : L"%.5f,%.5f,%.5f,%.5f,%.5f,%.5f", cs * a - sn * d, cs * b - sn * e, sn * a + cs * d, sn * b + cs * e, head.x, head.y);
        }
        out += L"]";
    }
    return out + L"}";
}

std::string Held(const std::string &document, const std::wstring &layer, double part) {
    sg::Document d;
    if (part >= 1 || !sg::Parse(document, sg::Mode::Package, &d, nullptr)) return document;
    const auto scaled = [&](std::wstring *value, double rest) {
        std::wstring text = *value;
        if (!text.empty() && text[0] == L'$')
            if (const sg::Setting *s = d.FindSetting(text.substr(1))) text = s->base.fallback;
        *value = scenedrag::Text(rest + (wcstod(text.c_str(), nullptr) - rest) * part);
    };
    const auto hold = [&](xml::Element &bone) {
        for (auto &[name, value] : bone.attributes)
            if (name != L"id") scaled(&value, name.rfind(L"scale", 0) == 0 ? 1 : 0);
        for (xml::Element &c : bone.children) {
            if (c.name == L"sway") {
                // Unwritten, it has the strength of one without attributes.
                if (!c.Find(L"strength")) c.attributes.emplace_back(L"strength", L"12");
                for (auto &[name, value] : c.attributes)
                    if (name == L"strength" || name == L"lean") scaled(&value, 0);
                continue;
            }
            const std::wstring *of = c.Find(L"property");
            // How it sways, rather than how far, may stay.
            if (!of || (of->rfind(L"sway.", 0) == 0 && *of != L"sway.strength" && *of != L"sway.lean")) continue;
            // What is added to a size rests at nothing: the size itself is what rests at 1.
            const std::wstring *add = c.Find(L"add");
            const double rest = of->rfind(L"scale", 0) == 0 && !(add && *add == L"true") ? 1 : 0;
            for (auto &[name, value] : c.attributes) {
                if (name == L"amplitude") scaled(&value, 0);
                if (name == L"from" || name == L"to") scaled(&value, rest);
            }
            for (xml::Element &k : c.children)
                for (auto &[name, value] : k.attributes) {
                    if (name == L"value") scaled(&value, rest);
                    // Two parts of the way, and two amounts added to values.
                    if (name == L"handles") {
                        std::array<std::wstring, 4> n;
                        std::wistringstream(value) >> n[0] >> n[1] >> n[2] >> n[3];
                        scaled(&n[1], 0);
                        scaled(&n[3], 0);
                        value = n[0] + L' ' + n[1] + L' ' + n[2] + L' ' + n[3];
                    }
                }
        }
    };
    const std::function<void(xml::Element &)> walk = [&](xml::Element &e) {
        const std::wstring *id = e.Find(L"id");
        if (e.name == L"layer" && id && *id == layer)
            for (xml::Element &c : e.children)
                if (c.name == L"bone") hold(c);
        if (e.name == L"scene" || e.name == L"group")
            for (xml::Element &c : e.children) walk(c);
    };
    walk(d.xml);
    return xml::Write(d.xml);
}

std::string Shown(const std::string &document, const std::wstring &layer, const std::wstring &shape) {
    sg::Document d;
    if (!sg::Parse(document, sg::Mode::Package, &d, nullptr)) return document;
    const std::function<bool(xml::Element &)> walk = [&](xml::Element &e) {
        const std::wstring *id = e.Find(L"id");
        if (e.name == L"layer" && id && *id == layer) {
            auto &list = e.children;
            list.erase(std::remove_if(list.begin(), list.end(), [](const xml::Element &c) { return c.name == L"shape"; }), list.end());
            list.push_back({L"shape", {{L"id", shape}, {L"weight", L"1"}}, {}, 0});
            return true;
        }
        if (e.name == L"scene" || e.name == L"group")
            for (xml::Element &c : e.children)
                if (walk(c)) return true;
        return false;
    };
    walk(d.xml);
    return xml::Write(d.xml);
}

std::string Weighed(const std::string &document, const std::vector<std::wstring> &layers, const std::vector<std::wstring> &ids, double weight) {
    sg::Document d;
    if (!sg::Parse(document, sg::Mode::Package, &d, nullptr)) return document;
    const auto in = [](const std::vector<std::wstring> &list, const std::wstring *id) { return id && std::find(list.begin(), list.end(), *id) != list.end(); };
    const std::function<void(xml::Element &)> walk = [&](xml::Element &e) {
        if (e.name == L"layer" && in(layers, e.Find(L"id"))) {
            auto &list = e.children;
            for (const std::wstring &id : ids) list.erase(std::remove_if(list.begin(), list.end(), [&](const xml::Element &c) { return c.name == L"shape" && in({id}, c.Find(L"id")); }), list.end());
            for (const std::wstring &id : ids) list.push_back({L"shape", {{L"id", id}, {L"weight", scenedrag::Text(weight)}}, {}, 0});
        }
        if (e.name == L"scene" || e.name == L"group")
            for (xml::Element &c : e.children) walk(c);
    };
    walk(d.xml);
    return xml::Write(d.xml);
}

std::string Uncovered(const std::string &document, const std::wstring &layer, const std::wstring &keep) {
    sg::Document d;
    if (layer.empty() || !sg::Parse(document, sg::Mode::Package, &d, nullptr)) return document;
    const auto drawn = [](const xml::Element &e) { return e.name == L"layer" || e.name == L"fill" || e.name == L"particles" || e.name == L"group"; };
    const std::function<bool(const xml::Element &, const std::wstring &)> has = [&](const xml::Element &e, const std::wstring &id) {
        const std::wstring *own = e.Find(L"id");
        return !id.empty() && ((own && *own == id) || std::any_of(e.children.begin(), e.children.end(), [&](const xml::Element &c) { return drawn(c) && has(c, id); }));
    };
    const std::function<void(xml::Element &)> hide = [&](xml::Element &e) {
        if (const std::wstring *id = e.Find(L"id"); !drawn(e) || (id && *id == keep)) return;
        if (has(e, keep)) {
            for (xml::Element &c : e.children) hide(c);
        } else if (!e.Find(L"hidden")) {
            e.attributes.emplace_back(L"hidden", L"true");
        }
    };
    const std::function<void(xml::Element &)> walk = [&](xml::Element &in) {
        const auto at = std::find_if(in.children.begin(), in.children.end(), [&](const xml::Element &c) { return drawn(c) && has(c, layer); });
        if (at == in.children.end()) return;
        for (auto over = at + 1; over != in.children.end(); ++over) hide(*over);
        if (const std::wstring *id = at->Find(L"id"); !id || *id != layer) walk(*at);
    };
    walk(d.xml);
    return xml::Write(d.xml);
}

}  // namespace app::rigedit
