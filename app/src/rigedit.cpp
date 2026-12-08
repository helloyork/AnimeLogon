#include "rigedit.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <functional>
#include <future>
#include <optional>
#include <queue>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/text.h"
#include "animelogon/xml.h"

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
    std::vector<double> room;
    size_t At(int x, int y) const { return (size_t)y * w + x; }
    Point Middle(size_t i) const { return {((double)(i % w) + 0.5) * size, ((double)(i / w) + 0.5) * size}; }
};

Cells CellsOf(const Skeleton &s, const From &from) {
    constexpr int kAcross = 112, kSamples = 4;
    Cells c;
    c.size = kSide / kAcross;
    c.w = std::max(1, (int)std::ceil(s.width / c.size - 0.01));
    c.h = std::max(1, (int)std::ceil(s.height / c.size - 0.01));
    c.in.resize((size_t)c.w * c.h);
    const auto value = [](const sd::Pixels &p, double u, double v) {
        const int bytes = sd::BytesPerPixel(p.format), x = std::clamp((int)(u * p.width), 0, p.width - 1), y = std::clamp((int)(v * p.height), 0, p.height - 1);
        return (unsigned)p.bytes[((size_t)y * p.width + x) * bytes + bytes - 1];
    };
    for (int y = 0; y < c.h; ++y)
        for (int x = 0; x < c.w; ++x) {
            unsigned sum = 0;
            for (int j = 0; j < kSamples; ++j)
                for (int i = 0; i < kSamples; ++i) {
                    const double u = (x + (i + 0.5) / kSamples) * c.size / s.width, v = (y + (j + 0.5) / kSamples) * c.size / s.height;
                    sum += value(*from.picture, u, v) * (from.mask ? value(*from.mask, u, v) : 255) / 255;
                }
            c.in[c.At(x, y)] = sum > 64 * kSamples * kSamples;
        }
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

// How far each cell is from the cells with a 0 in `away`, over cells of the layer only, in units.
void WaysTo(const Cells &c, std::vector<double> *away) {
    using Next = std::pair<double, int>;
    std::priority_queue<Next, std::vector<Next>, std::greater<Next>> next;
    for (size_t i = 0; i < away->size(); ++i)
        if (!(*away)[i]) next.emplace(0.0, (int)i);
    while (!next.empty()) {
        const auto [gone, i] = next.top();
        next.pop();
        if (gone > (*away)[i]) continue;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int x = i % c.w + dx, y = i / c.w + dy;
                if (x < 0 || y < 0 || x >= c.w || y >= c.h || !c.in[c.At(x, y)]) continue;
                const double to = gone + std::hypot(dx, dy) * c.size;
                if (to < (*away)[c.At(x, y)] - 1e-6) next.emplace((*away)[c.At(x, y)] = to, (int)c.At(x, y));
            }
    }
}

// Takes out of the cells what moves with a chain. A place behind a chain's root, seen from how the chain
// begins, is what the chain hangs from; so is one far off to its side, and one beyond a gap: a body beside a long
// lock of hair. Everything else goes with the chain.
void TakeMoving(const Skeleton &s, Cells *c) {
    std::vector<Line> lines;
    for (const Chain &o : s.chains) lines.push_back(LineOf(s, o));
    struct Near {
        double least = 1e300, at = 0;
        const Line *of = nullptr;
    };
    std::vector<Near> closest(c->in.size());
    std::vector<double> round(c->in.size(), 1e300);
    for (size_t i = 0; i < c->in.size(); ++i) {
        if (!c->in[i]) continue;
        const Point p = c->Middle(i);
        auto &[least, at, of] = closest[i];
        for (const Line &line : lines) {
            double gone = 0;
            for (size_t b = 1; b < line.size(); ++b) {
                double t = 0;
                const double length = Off(line[b - 1], line[b]), off = Off(Nearest(line[b - 1], line[b], p, &t), p);
                if (off < least) least = off, at = gone + t * length, of = &line;
                gone += length;
            }
        }
        if (least <= c->size) round[i] = 0;
    }
    WaysTo(*c, &round);
    for (size_t i = 0; i < c->in.size(); ++i) {
        const Point p = c->Middle(i);
        const auto [least, at, of] = closest[i];
        if (!of) continue;
        const double length = LengthOf(*of);
        const Point root = of->front(), way{(*of)[1].x - root.x, (*of)[1].y - root.y};
        const double ahead = ((p.x - root.x) * way.x + (p.y - root.y) * way.y) / std::max(1.0, Off(p, root) * std::hypot(way.x, way.y));
        const bool behind = at < 0.15 * length && ahead < 0.4, aside = least > std::max(0.6 * length, 0.15 * kSide) || round[i] > 1.5 * least + 4 * c->size;
        if (!(behind && least > c->size) && !aside) c->in[i] = 0;
    }
}

// Lays the chain that holds what the others do not move: along the middle of that, upright unless it clearly
// lies another way. Nothing when there is no such place.
std::optional<Chain> RestOf(const Skeleton &s, const From &from) {
    Cells c = CellsOf(s, from);
    TakeMoving(s, &c);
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
    const int thickest = (int)(std::max_element(c.room.begin(), c.room.end()) - c.room.begin());
    const double most = c.room[thickest];
    if (most < 1) return std::nullopt;
    // What the thickest place is in one piece with, by as much as is round it: an arm or a hem says little of where
    // the middle is.
    std::vector<double> much(c.in.size(), 0);
    std::vector<int> next{thickest};
    much[thickest] = most * most;
    double all = 0;
    Point middle;
    for (size_t n = 0; n < next.size(); ++n) {
        const int i = next[n], x = i % c.w, y = i / c.w;
        all += much[i];
        middle.x += much[i] * x, middle.y += much[i] * y;
        for (const auto [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
            if (x + dx < 0 || y + dy < 0 || x + dx >= c.w || y + dy >= c.h) continue;
            const int to = (int)c.At(x + dx, y + dy);
            if (c.room[to] < 1 || much[to]) continue;
            much[to] = c.room[to] * c.room[to];
            next.push_back(to);
        }
    }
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

Stroke StrokeOf(const json::Value &v) {
    Stroke s;
    const std::wstring kind = v[L"kind"].Str();
    s.kind = kind == L"lower" ? rig::BrushKind::Lower : kind == L"smooth" ? rig::BrushKind::Smooth : rig::BrushKind::Raise;
    s.chain = v[L"chain"].Str();
    s.radius = std::clamp(v[L"radius"].Num(0.05), 0.002, 0.5);
    s.strength = std::clamp(v[L"strength"].Num(0.25), 0.0, 1.0);
    for (const json::Value &p : v[L"points"].Items())
        if (p.size() == 2 && s.dabs.size() < 2000) s.dabs.emplace_back(std::clamp(p[(size_t)0].Num(), -1.0, 2.0), std::clamp(p[(size_t)1].Num(), -1.0, 2.0));
    for (const json::Value &c : v[L"locked"].Items()) s.locked.push_back(c.Str());
    return s;
}
Point PointOf(const json::Value &v) {
    if (v.size() != 2 || !v[(size_t)0].IsNumber() || !v[(size_t)1].IsNumber()) return {std::nan(""), std::nan("")};
    return {std::clamp(v[(size_t)0].Num(), -0.95, 1.95), std::clamp(v[(size_t)1].Num(), -0.95, 1.95)};
}
bool Good(Point p) { return std::isfinite(p.x) && std::isfinite(p.y); }

struct Editing {
    Skeleton s;
    Made out;
    bool laid = false;  // the rest is to be laid anew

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
        const bool stiff = v[L"stiff"].Bool();
        Chain *begun = s.Find(v[L"from"][L"chain"].Str());
        const int at = begun ? (int)std::clamp(v[L"from"][L"at"].Num(), 0.0, (double)begun->bones()) : 0;
        if (begun && !line.empty()) line.front() = Units(s, begun->joints[at]);
        if (line.size() < 2 || LengthOf(line) < kShortestChain * kSide) return Refuse("project.refused.bone_short");
        // A line of a few points was set point by point; one of many was drawn.
        line = line.size() > 12 ? Calmed(line) : stiff ? line : Through(line);
        const int wanted = (int)std::clamp(v[L"parts"].Num(), 0.0, (double)kMostParts);
        const double length = LengthOf(line) / kSide, turn = TurnOf(line);
        Line joints;
        if (wanted) joints = Divided(line, wanted);
        else if (stiff) joints = line.size() > 12 ? Corners(line, 0.03 * kSide) : line;
        // Enough for its bends, and a wave can run down it.
        else joints = Divided(line, std::clamp((int)std::lround(std::max(length / 0.14, turn / 35)), 3, 8));
        if (joints.size() > kMostParts + 1) joints = Divided(joints, kMostParts);

        const bool first = s.chains.empty();
        if (begun && at == begun->bones() && begun->stiff == stiff && begun->id != kRest) {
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
            s.chains.push_back(std::move(c));
            if (!begun) Hang(s, &s.chains.back());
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
                const Chain gone = *c;
                s.chains.erase(s.chains.begin() + (c - s.chains.data()));
                for (Chain &o : s.chains)
                    if (o.on == gone.id) o.on = gone.on, o.bone = gone.bone;
            }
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
            const std::wstring on = v[L"on"].Str();
            const Chain *parent = on.empty() ? nullptr : s.Find(on);
            if (!on.empty() && !parent) return Gone();
            for (const Chain *up = parent; up; up = up->on.empty() ? nullptr : s.Find(up->on))
                if (up == c) return Refuse("project.refused.bone_loop");
            c->on = on;
            c->bone = parent ? (int)std::clamp(v[L"bone"].Num(), 0.0, parent->bones() - 1.0) : 0;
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

Made Make(const From &from, const std::vector<json::Value> &edits) {
    Editing e;
    const auto refuse = [](const char *key) {
        Made m;
        m.why = i18n::Tr(key);
        return m;
    };
    if (!from.picture || !sd::Valid(*from.picture) || from.picture->format != sd::Format::Color) return refuse("project.refused.gone");
    if (from.rig) e.s = Of(*from.rig);
    // Strokes of the weights' brush change no bone and no mesh.
    if (from.rig && !edits.empty() && std::all_of(edits.begin(), edits.end(), [](const json::Value &v) { return v[L"do"].Str() == L"weigh"; })) {
        auto made = std::make_shared<rig::Rig>(*from.rig);
        for (const json::Value &v : edits) Paint(made.get(), StrokeOf(v));
        Made out;
        for (const rig::BoundBone &b : made->bones) out.bones.emplace_back(b.id, b.id);
        for (const Chain &c : e.s.chains) out.chains.emplace_back(c.id, c.id);
        out.rig = std::move(made);
        return out;
    }
    // The picture's shape may be another than that of the one the rig was made for.
    const double w = from.picture->width, h = from.picture->height;
    e.s.width = kSide * std::min(1.0, w / h);
    e.s.height = kSide * std::min(1.0, h / w);
    std::vector<std::pair<std::wstring, std::wstring>> first;  // each chain's first bone there was, and the chain
    for (const Chain &c : e.s.chains) first.emplace_back(c.was.front(), c.id);
    bool anew = false;  // the weights as they are by themselves
    for (const json::Value &v : edits)
        if (v[L"do"].Str() == L"unpaint") {
            anew = true;
        } else if (!e.One(v)) {
            Made m;
            m.why = e.out.why;
            return m;
        }
    if (e.laid) {
        auto &list = e.s.chains;
        std::vector<std::wstring> was;
        if (const Chain *rest = e.s.Find(kRest)) {
            was = rest->was;
            list.erase(list.begin() + (rest - list.data()));
        }
        for (Chain &c : list)
            if (c.on == kRest) c.on.clear(), c.bone = -1;
        if (std::optional<Chain> rest = list.empty() ? std::nullopt : RestOf(e.s, from)) {
            for (size_t i = 0; i < rest->was.size() && i < was.size(); ++i) rest->was[i] = was[i];
            list.insert(list.begin(), std::move(*rest));
        }
        // What hung from the one there was, or what had nothing to hang from before there was one.
        for (Chain &c : list)
            if (c.on.empty() && c.id != kRest && (c.bone < 0 || (!c.stiff && was.empty()))) Hang(e.s, &c);
    }
    Made out = std::move(e.out);
    if (e.s.chains.empty()) return out;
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
        for (const auto &[bone, chain] : first)
            if (bone == c.was.front()) out.chains.emplace_back(chain, c.id);
    }
    // What was painted is found beside the rest: it takes as long as new weights do.
    std::future<Painted> painted;
    if (from.rig && !anew) painted = std::async(std::launch::async, [rig = from.rig] { return PaintedOf(*rig); });
    rig::MeshOptions options;
    if (from.margin > 0) options.margin = from.margin * from.picture->height;
    rig::Mesh mesh;
    auto made = std::make_shared<rig::Rig>();
    std::wstring why;
    if (!rig::BuildMesh(*from.picture, from.mask.get(), &bones, options, &mesh, &why) || !rig::Bind(mesh, bones, made.get(), &why)) {
        ALOG(L"project: no rig: %s", why.c_str());
        return refuse("project.refused.bones_outside");
    }
    if (painted.valid()) Carry(painted.get(), out.chains, made.get());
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
                for (const sg::Key &k : m.keys) base = std::max(base, size(k.value));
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
        w.EndArray().EndObject();
    }
    w.EndArray();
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
            const double rest = of->rfind(L"scale", 0) == 0 ? 1 : 0;
            for (auto &[name, value] : c.attributes) {
                if (name == L"amplitude") scaled(&value, 0);
                if (name == L"from" || name == L"to") scaled(&value, rest);
            }
            for (xml::Element &k : c.children)
                for (auto &[name, value] : k.attributes)
                    if (name == L"value") scaled(&value, rest);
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

}  // namespace app::rigedit
