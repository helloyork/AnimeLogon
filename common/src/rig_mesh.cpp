// A mesh over the visible part of a picture (animelogon/rig.h): the picture's alpha on a grid of cells,
// its outline with a margin, the outline with as few corners as it needs, and a constrained Delaunay
// triangulation of it, refined until its triangles are neither large nor thin. Places are whole
// numbers of at most 14 bits, so every geometric decision is exact in 64-bit integers.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>
#include <vector>

#include "animelogon/rig.h"

namespace animelogon::rig {
namespace {

constexpr int kGrid = 1536;       // cells along the box's longer side at most
constexpr double kMargin = 0.015;  // the margin when none is asked for, as a part of the box's longer side

struct P {
    int x = 0, y = 0;
};
bool operator==(P a, P b) { return a.x == b.x && a.y == b.y; }
int64_t Cross(P a, P b, P c) { return (int64_t)(b.x - a.x) * (c.y - a.y) - (int64_t)(b.y - a.y) * (c.x - a.x); }
int64_t Dot(P a, P b, P c) { return (int64_t)(b.x - a.x) * (c.x - a.x) + (int64_t)(b.y - a.y) * (c.y - a.y); }
int64_t Square(P a, P b) { return (int64_t)(a.x - b.x) * (a.x - b.x) + (int64_t)(a.y - b.y) * (a.y - b.y); }
// Positive when d lies inside the circle through a, b and c, which are clockwise as seen (y down).
int64_t InCircle(P a, P b, P c, P d) {
    const int64_t ax = a.x - d.x, ay = a.y - d.y, bx = b.x - d.x, by = b.y - d.y, cx = c.x - d.x, cy = c.y - d.y;
    return (ax * ax + ay * ay) * (bx * cy - cx * by) - (bx * bx + by * by) * (ax * cy - cx * ay) +
           (cx * cx + cy * cy) * (ax * by - bx * ay);
}
double Distance(double x, double y, double ax, double ay, double bx, double by) {
    const double dx = bx - ax, dy = by - ay, length = dx * dx + dy * dy;
    double t = length > 0 ? ((x - ax) * dx + (y - ay) * dy) / length : 0;
    t = std::clamp(t, 0.0, 1.0);
    const double ex = x - ax - t * dx, ey = y - ay - t * dy;
    return std::sqrt(ex * ex + ey * ey);
}

// --- The picture on a grid ---

struct Grid {
    int width = 0, height = 0;         // in cells
    int cell = 1;                      // pixels along a cell's side
    int pixelWidth = 0, pixelHeight = 0;
    std::vector<uint8_t> visible;      // holds a visible pixel
    std::vector<uint8_t> solid;        // the mesh covers it

    bool Solid(int x, int y) const { return x >= 0 && y >= 0 && x < width && y < height && solid[(size_t)y * width + x]; }
    int Units(int corner, int pixels) const {  // where a line between cells is
        const int64_t at = std::min((int64_t)corner * cell, (int64_t)pixels), side = std::max(pixelWidth, pixelHeight);
        return (int)((at * kUnits * 2 + side) / (side * 2));
    }
    int UnitsX(int corner) const { return Units(corner, pixelWidth); }
    int UnitsY(int corner) const { return Units(corner, pixelHeight); }
};

Grid ReadGrid(const scenedraft::Pixels &picture, const scenedraft::Pixels *mask, int threshold) {
    Grid g;
    g.pixelWidth = picture.width;
    g.pixelHeight = picture.height;
    const int side = std::max(picture.width, picture.height);
    g.cell = (side + kGrid - 1) / kGrid;
    g.width = (picture.width + g.cell - 1) / g.cell;
    g.height = (picture.height + g.cell - 1) / g.cell;
    g.visible.assign((size_t)g.width * g.height, 0);
    const int step = scenedraft::BytesPerPixel(picture.format), last = step - 1;
    std::vector<int> maskColumn;
    const int maskStep = mask ? scenedraft::BytesPerPixel(mask->format) : 0;
    if (mask) {
        maskColumn.resize(picture.width);
        for (int x = 0; x < picture.width; ++x)
            maskColumn[x] = (int)((int64_t)x * mask->width / picture.width) * maskStep + maskStep - 1;
    }
    for (int y = 0; y < picture.height; ++y) {
        uint8_t *cells = &g.visible[(size_t)(y / g.cell) * g.width];
        const uint8_t *row = &picture.bytes[(size_t)y * picture.width * step + last];
        const uint8_t *maskRow =
            mask ? &mask->bytes[(size_t)((int64_t)y * mask->height / picture.height) * mask->width * maskStep] : nullptr;
        for (int cx = 0, x = 0; cx < g.width; ++cx) {
            const int end = std::min(x + g.cell, picture.width);
            if (cells[cx]) {
                x = end;
                continue;
            }
            for (; x < end; ++x) {
                const int alpha = row[(size_t)x * step];
                if (alpha >= threshold && (!maskRow || alpha * maskRow[maskColumn[x]] >= threshold * 255)) cells[cx] = 1;
            }
        }
    }
    return g;
}

// For every cell the nearest one that is set (Meijster, Roerdink and Hesselink): `near` as y * width + x,
// or -1 when none is.
std::vector<int> Nearest(const std::vector<uint8_t> &set, int width, int height) {
    const int far = width + height;
    std::vector<int> column(set.size());  // the row of the nearest set cell in the same column, or far away
    for (int x = 0; x < width; ++x) {
        int last = -far;
        for (int y = 0; y < height; ++y) {
            if (set[(size_t)y * width + x]) last = y;
            column[(size_t)y * width + x] = last;
        }
        last = height + far;
        for (int y = height - 1; y >= 0; --y) {
            if (set[(size_t)y * width + x]) last = y;
            int &c = column[(size_t)y * width + x];
            if (last - y < y - c) c = last;
        }
    }
    std::vector<int> near(set.size(), -1), s(width), t(width);
    for (int y = 0; y < height; ++y) {
        const int *c = &column[(size_t)y * width];
        auto g = [&](int x) { return (int64_t)(c[x] - y) * (c[x] - y); };
        auto f = [&](int x, int i) { return (int64_t)(x - i) * (x - i) + g(i); };
        int q = 0;
        s[0] = t[0] = 0;
        for (int u = 1; u < width; ++u) {
            while (q >= 0 && f(t[q], s[q]) > f(t[q], u)) --q;
            if (q < 0) {
                q = 0;
                s[0] = u;
            } else {
                // The first column that is nearer to u than to s[q].
                const int64_t a = (int64_t)u * u - (int64_t)s[q] * s[q] + g(u) - g(s[q]), b = 2 * ((int64_t)u - s[q]);
                const int64_t w = 1 + (a >= 0 ? a / b : -((-a + b - 1) / b));
                if (w < width) {
                    ++q;
                    s[q] = u;
                    t[q] = (int)w;
                }
            }
        }
        for (int u = width - 1; u >= 0; --u) {
            const int row = c[s[q]];
            if (row >= 0 && row < height) near[(size_t)y * width + u] = row * width + s[q];
            if (u == t[q]) --q;
        }
    }
    return near;
}

// Clears from `cells` each group of touching cells (corners count) that is nowhere `length` long or tall and
// does not reach the grid's border.
void DropShort(std::vector<uint8_t> &cells, int width, int height, int length) {
    std::vector<uint8_t> seen(cells.size(), 0);
    std::vector<int> group;
    for (int start = 0; start < (int)cells.size(); ++start) {
        if (!cells[start] || seen[start]) continue;
        group.assign(1, start);
        seen[start] = 1;
        int left = width, right = 0, top = height, bottom = 0;
        for (size_t i = 0; i < group.size(); ++i) {
            const int x = group[i] % width, y = group[i] / width;
            left = std::min(left, x), right = std::max(right, x), top = std::min(top, y), bottom = std::max(bottom, y);
            for (int ny = std::max(0, y - 1); ny <= std::min(height - 1, y + 1); ++ny)
                for (int nx = std::max(0, x - 1); nx <= std::min(width - 1, x + 1); ++nx) {
                    const int n = ny * width + nx;
                    if (cells[n] && !seen[n]) {
                        seen[n] = 1;
                        group.push_back(n);
                    }
                }
        }
        if ((left == 0 || top == 0 || right == width - 1 || bottom == height - 1)) continue;
        if (right - left + 1 < length && bottom - top + 1 < length)
            for (int c : group) cells[c] = 0;
    }
}

// Going round a region of cells with it on the right: the directions east, south, west and north, and the
// cells ahead of a corner on the left and on the right of each.
constexpr int kStepX[4] = {1, 0, -1, 0}, kStepY[4] = {0, 1, 0, -1};
constexpr int kLeftX[4] = {0, 0, -1, -1}, kLeftY[4] = {-1, 0, 0, -1}, kRightX[4] = {0, -1, -1, 0}, kRightY[4] = {0, 0, -1, -1};

// How far apart two visible cells are along the picture's outline. The tips of two strands may lie side by
// side and yet be the length of both apart, or not be joined at all.
class AlongOutline {
public:
    AlongOutline(const Grid &g) : first_(g.visible.size(), -1) {
        const int w = g.width, h = g.height;
        auto seen = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && g.visible[(size_t)y * w + x]; };
        std::vector<uint8_t> done(g.visible.size(), 0);  // the cells whose top side has been walked
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                if (!seen(x, y) || seen(x, y - 1) || done[(size_t)y * w + x]) continue;
                const int loop = (int)lengths_.size();
                int cx = x, cy = y, d = 0, at = 0;
                do {
                    if (d == 0) done[(size_t)cy * w + cx] = 1;
                    const size_t own = (size_t)(cy + kRightY[d]) * w + cx + kRightX[d];
                    sides_.push_back({loop, at++, first_[own]});
                    first_[own] = (int)sides_.size() - 1;
                    cx += kStepX[d];
                    cy += kStepY[d];
                    // Cells that touch at a corner go together here: a hair drawn aslant is one hair.
                    const bool left = seen(cx + kLeftX[d], cy + kLeftY[d]), right = seen(cx + kRightX[d], cy + kRightY[d]);
                    d = left ? (d + 3) % 4 : right ? d : (d + 1) % 4;
                } while (cx != x || cy != y || d != 0);
                lengths_.push_back(at);
            }
    }
    // Whether the way along the outline from one cell to the other is more than `most` longer than the
    // straight one. Between two outlines there is none; but one no longer than `most` is a speck or a
    // pinhole, which does not count.
    bool Apart(int a, int b, int width, double most) const {
        if (a == b) return false;
        const double dx = a % width - b % width, dy = a / width - b / width, straight = std::sqrt(dx * dx + dy * dy);
        for (int i = first_[a]; i >= 0; i = sides_[i].next)
            for (int k = first_[b]; k >= 0; k = sides_[k].next) {
                const Side &p = sides_[i], &q = sides_[k];
                if (p.loop != q.loop) {
                    if (std::min(lengths_[p.loop], lengths_[q.loop]) <= most) return false;
                    continue;
                }
                const int way = std::abs(p.at - q.at);
                if (std::min(way, lengths_[p.loop] - way) - straight <= most) return false;
            }
        return true;
    }

private:
    struct Side {
        int loop, at, next;  // which outline, how far round it, and another side of the same cell
    };
    std::vector<int> first_, lengths_;
    std::vector<Side> sides_;
};

// The cells the mesh covers: the visible ones and a margin around them. Where the margins of two parts
// of the picture would meet, the cells in the middle between them stay free, out to where the margins
// end, so that the parts remain apart (two strands of hair), unless the gap is too short to matter or
// `keepGaps` is false.
void Cover(Grid &g, double margin, int shortest, bool keepGaps) {
    const std::vector<int> near = Nearest(g.visible, g.width, g.height);
    const int w = g.width, h = g.height;
    const double reach = margin * margin, looked = (margin + 1.5) * (margin + 1.5);
    auto away = [&](int x, int y) {
        const int n = near[(size_t)y * w + x];
        const double dx = n % w - x, dy = n / w - y;
        return dx * dx + dy * dy;
    };
    std::vector<uint8_t> gap(g.visible.size(), 0);
    if (keepGaps) {
        const AlongOutline along(g);
        // A way there and back as deep as the gap must be, and more than round a corner within the margin.
        const double most = std::max(2.0 * shortest, margin);
        auto seen = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && g.visible[(size_t)y * w + x]; };
        // The middle of a gap: where two neighbours are nearest to places far from each other.
        auto compare = [&](int a, int b) {
            if (!g.visible[b] && near[a] != near[b] && along.Apart(near[a], near[b], w, most)) gap[a] = gap[b] = 1;
        };
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int i = y * w + x;
                if (g.visible[i] || away(x, y) > looked) continue;
                // A gap one cell wide has no two neighbours across it.
                if ((seen(x - 1, y) && seen(x + 1, y) && along.Apart(i - 1, i + 1, w, most)) ||
                    (seen(x, y - 1) && seen(x, y + 1) && along.Apart(i - w, i + w, w, most)))
                    gap[i] = 1;
                if (x + 1 < w) compare(i, i + 1);
                if (y + 1 < h) compare(i, i + w);
            }
    }
    g.solid.assign(g.visible.size(), 0);
    std::vector<uint8_t> empty(g.visible.size(), 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = (size_t)y * w + x;
            g.solid[i] = g.visible[i] || (!gap[i] && away(x, y) <= reach);
            empty[i] = !g.solid[i];
        }
    DropShort(empty, w, h, shortest);
    for (size_t i = 0; i < empty.size(); ++i) g.solid[i] = !empty[i];
}

// --- The outline ---

struct Loop {
    std::vector<P> points;  // the covered side on the right, going round: clockwise around a part
};

// The borders of the covered cells. Cells that touch only at a corner are not joined there: each one's
// border is drawn a little inside that corner.
std::vector<Loop> Outline(const Grid &g) {
    const int w = g.width, h = g.height;
    std::vector<uint8_t> done((size_t)w * h, 0);  // the cells whose top border has been walked
    constexpr int inset = 1;  // less than half a pixel: no pixel's middle is left out
    std::vector<Loop> loops;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (!g.Solid(x, y) || g.Solid(x, y - 1) || done[(size_t)y * w + x]) continue;
            Loop loop;
            int cx = x, cy = y, d = 0;
            do {
                if (d == 0) done[(size_t)cy * w + cx] = 1;
                cx += kStepX[d];
                cy += kStepY[d];
                const bool left = g.Solid(cx + kLeftX[d], cy + kLeftY[d]), right = g.Solid(cx + kRightX[d], cy + kRightY[d]);
                const int next = !right ? (d + 1) % 4 : left ? (d + 3) % 4 : d;
                if (next != d) {
                    P p{g.UnitsX(cx), g.UnitsY(cy)};
                    if (!right && left) {  // only a corner is shared: step back into the own cell
                        p.x -= (kStepX[d] + kStepX[(d + 3) % 4]) * inset;
                        p.y -= (kStepY[d] + kStepY[(d + 3) % 4]) * inset;
                    }
                    loop.points.push_back(p);
                }
                d = next;
            } while (cx != x || cy != y || d != 0);
            loops.push_back(std::move(loop));
        }
    return loops;
}

// Takes away the corners an outline does not need, those that matter least first. A corner goes when
// what it leaves stays within `tolerance` of the border, no visible cell loses any of itself, and no
// other corner would come to lie on the other side: so outlines never cross, however narrow a gap is.
class Simplifier {
public:
    Simplifier(const Grid &grid, std::vector<Loop> &loops, double tolerance, double longest)
        : grid_(grid), loops_(loops), tolerance_(tolerance), longest_(longest) {}

    void Run() {
        const int cell = std::max(1, grid_.UnitsX(1));
        bucket_ = cell * 6;
        columns_ = kUnits / bucket_ + 1;
        buckets_.resize((size_t)columns_ * columns_);
        for (int l = 0; l < (int)loops_.size(); ++l) {
            const int n = (int)loops_[l].points.size(), first = (int)corners_.size();
            for (int i = 0; i < n; ++i) {
                corners_.push_back({loops_[l].points[i], l, i, first + (i + n - 1) % n, first + (i + 1) % n, 0, true});
                Bucket(loops_[l].points[i]).push_back(first + i);
            }
            left_.push_back(n);
        }
        for (int i = 0; i < (int)corners_.size(); ++i) Weigh(i);
        while (!queue_.empty()) {
            const Entry e = queue_.top();
            queue_.pop();
            Corner &b = corners_[e.corner];
            if (!b.alive || b.version != e.version || left_[b.loop] <= 3 || !MayGo(e.corner)) continue;
            b.alive = false;
            --left_[b.loop];
            auto &bucket = Bucket(b.p);
            bucket.erase(std::find(bucket.begin(), bucket.end(), e.corner));
            corners_[b.previous].next = b.next;
            corners_[b.next].previous = b.previous;
            Weigh(b.previous);
            Weigh(b.next);
        }
        std::vector<Loop> out(loops_.size());
        for (const Corner &c : corners_)
            if (c.alive) out[c.loop].points.push_back(c.p);
        // A part so small that nothing but a line is left of it has no inside.
        loops_.clear();
        for (Loop &l : out) {
            int64_t area = 0;
            for (size_t i = 0; i < l.points.size(); ++i) area += Cross({0, 0}, l.points[i], l.points[(i + 1) % l.points.size()]);
            if (l.points.size() >= 3 && area != 0) loops_.push_back(std::move(l));
        }
    }

private:
    struct Corner {
        P p;
        int loop, index, previous, next;
        int version;
        bool alive;
    };
    struct Entry {
        double cost;
        int corner, version;
        bool operator<(const Entry &o) const { return cost != o.cost ? cost > o.cost : corner > o.corner; }
    };

    std::vector<int> &Bucket(P p) { return buckets_[(size_t)(p.y / bucket_) * columns_ + p.x / bucket_]; }

    void Weigh(int i) {
        Corner &b = corners_[i];
        ++b.version;
        const Corner &a = corners_[b.previous], &c = corners_[b.next];
        if ((double)Square(a.p, c.p) > longest_ * longest_) return;
        const std::vector<P> &all = loops_[b.loop].points;
        double off = 0;
        for (int k = (a.index + 1) % (int)all.size(); k != c.index && off <= tolerance_; k = (k + 1) % (int)all.size())
            off = std::max(off, Distance(all[k].x, all[k].y, a.p.x, a.p.y, c.p.x, c.p.y));
        if (off <= tolerance_) queue_.push({off, i, b.version});
    }

    bool MayGo(int i) {
        const Corner &b = corners_[i];
        const P a = corners_[b.previous].p, c = corners_[b.next].p;
        const int64_t turn = Cross(a, b.p, c);
        const int left = std::min({a.x, b.p.x, c.x}), right = std::max({a.x, b.p.x, c.x});
        const int top = std::min({a.y, b.p.y, c.y}), bottom = std::max({a.y, b.p.y, c.y});
        // No other corner in the triangle or on its rim.
        for (int y = top / bucket_; y <= bottom / bucket_; ++y)
            for (int x = left / bucket_; x <= right / bucket_; ++x)
                for (int k : buckets_[(size_t)y * columns_ + x]) {
                    if (k == i || k == b.previous || k == b.next) continue;
                    const P p = corners_[k].p;
                    if (p.x < left || p.x > right || p.y < top || p.y > bottom) continue;
                    const int64_t s0 = Cross(a, b.p, p), s1 = Cross(b.p, c, p), s2 = Cross(c, a, p);
                    if (turn == 0 || (turn > 0 ? s0 >= 0 && s1 >= 0 && s2 >= 0 : s0 <= 0 && s1 <= 0 && s2 <= 0)) return false;
                }
        // A corner that stands out takes a triangle of the covered side with it.
        if (turn > 0) {
            const double units = (double)kUnits * grid_.cell / std::max(grid_.pixelWidth, grid_.pixelHeight);
            for (int y = (int)(top / units); y <= (int)(bottom / units) && y < grid_.height; ++y)
                for (int x = (int)(left / units); x <= (int)(right / units) && x < grid_.width; ++x) {
                    if (!grid_.visible[(size_t)y * grid_.width + x]) continue;
                    // Its corners are whole units, as the outline's are.
                    const double x0 = grid_.UnitsX(x), x1 = grid_.UnitsX(x + 1), y0 = grid_.UnitsY(y), y1 = grid_.UnitsY(y + 1);
                    if (Meets(a, b.p, c, x0, y0, x1, y1)) return false;
                }
        }
        return true;
    }

    // Whether a triangle, clockwise as seen, and a box share an area.
    static bool Meets(P a, P b, P c, double x0, double y0, double x1, double y1) {
        if (std::max({a.x, b.x, c.x}) <= x0 || std::min({a.x, b.x, c.x}) >= x1 || std::max({a.y, b.y, c.y}) <= y0 ||
            std::min({a.y, b.y, c.y}) >= y1)
            return false;
        const P t[3]{a, b, c};
        for (int i = 0; i < 3; ++i) {
            const P p = t[i], q = t[(i + 1) % 3];
            const double ex = q.x - p.x, ey = q.y - p.y;
            // The box's corner furthest inside this edge.
            const double bx = ey > 0 ? x0 : x1, by = ex > 0 ? y1 : y0;
            if (ex * (by - p.y) - ey * (bx - p.x) <= 0) return false;
        }
        return true;
    }

    const Grid &grid_;
    std::vector<Loop> &loops_;
    double tolerance_, longest_;
    int bucket_ = 1, columns_ = 1;
    std::vector<std::vector<int>> buckets_;
    std::vector<Corner> corners_;
    std::vector<int> left_;
    std::priority_queue<Entry> queue_;
};

// --- The triangulation ---

// A constrained Delaunay triangulation, points added one by one. It always fills a square around the
// box, so that every point lies inside a triangle; the triangles outside the outline are dropped at
// the end.
class Triangulation {
public:
    struct Triangle {
        int v[3];          // clockwise as seen
        int n[3];          // the triangle across the edge opposite v[i], or -1
        bool fixed[3];     // that edge is part of the outline
        int8_t inside;     // -1 not known yet
    };
    std::vector<P> points;
    std::vector<Triangle> triangles;

    Triangulation() {
        constexpr int a = -8, b = kUnits + 8;
        points = {{a, a}, {b, a}, {b, b}, {a, b}};
        triangles = {{{0, 1, 2}, {-1, 1, -1}, {false, false, false}, -1}, {{0, 2, 3}, {-1, -1, 0}, {false, false, false}, -1}};
        at_ = {0, 0, 0, 1};
    }

    // Adds a point; returns its index, or that of the point already there.
    int Add(P p) {
        int edge;
        const int t = Locate(p, &edge);
        for (int v : triangles[t].v)
            if (points[v] == p) return v;
        return edge >= 0 ? SplitEdge(t, edge, p) : SplitTriangle(t, p);
    }

    // The triangle p lies in, and the edge it lies on, or -1.
    int Locate(P p, int *edge) {
        int t = last_;
        for (size_t steps = 0;; ++steps) {
            if (steps > triangles.size() * 3) break;
            bool moved = false;
            for (int i = 0; i < 3 && !moved; ++i) {
                // Begins with another edge each time, so that the walk cannot go round in a circle for long.
                const int k = (int)((i + steps) % 3);
                const Triangle &tr = triangles[t];
                if (tr.n[k] >= 0 && Cross(points[tr.v[(k + 1) % 3]], points[tr.v[(k + 2) % 3]], p) < 0) {
                    t = tr.n[k];
                    moved = true;
                }
            }
            if (!moved) break;
        }
        last_ = t;
        *edge = -1;
        const Triangle &tr = triangles[t];
        for (int k = 0; k < 3; ++k)
            if (Cross(points[tr.v[(k + 1) % 3]], points[tr.v[(k + 2) % 3]], p) == 0) *edge = k;
        return t;
    }

    // Adds p on (or beside, when rounding moved it) the edge k of t, whose two triangles become four.
    // Returns -1 when p does not see every corner around it.
    int SplitEdge(int t, int k, P p) {
        const Triangle a = triangles[t];
        const int u = a.n[k];
        if (u < 0) return -1;
        const Triangle b = triangles[u];
        const int j = Side(b, t);
        const int apex = a.v[k], from = a.v[(k + 1) % 3], to = a.v[(k + 2) % 3], under = b.v[j];
        if (Cross(points[apex], points[from], p) <= 0 || Cross(points[to], points[apex], p) <= 0 ||
            Cross(points[under], points[to], p) <= 0 || Cross(points[from], points[under], p) <= 0)
            return -1;
        const int v = (int)points.size(), t2 = (int)triangles.size(), u2 = t2 + 1;
        const bool fixed = a.fixed[k];
        points.push_back(p);
        at_.push_back(t);
        triangles.resize(triangles.size() + 2);
        // t: apex from p | t2: apex p to | u: under to p | u2: under p from
        const int fromB = (j + 1) % 3, toB = (j + 2) % 3;  // in b the edge runs the other way: to, from
        triangles[t] = {{apex, from, v}, {u2, t2, a.n[(k + 2) % 3]}, {fixed, false, a.fixed[(k + 2) % 3]}, a.inside};
        triangles[t2] = {{apex, v, to}, {u, a.n[(k + 1) % 3], t}, {fixed, a.fixed[(k + 1) % 3], false}, a.inside};
        triangles[u] = {{under, to, v}, {t2, u2, b.n[toB]}, {fixed, false, b.fixed[toB]}, b.inside};
        triangles[u2] = {{under, v, from}, {t, b.n[fromB], u}, {fixed, b.fixed[fromB], false}, b.inside};
        Relink(a.n[(k + 1) % 3], t, t2);
        Relink(b.n[fromB], u, u2);
        at_[from] = t, at_[apex] = t, at_[to] = t2, at_[under] = u;
        Legalize(t, 2);
        Legalize(t2, 1);
        Legalize(u, 2);
        Legalize(u2, 1);
        last_ = at_[v];
        return v;
    }

    // Makes the line between two points an edge for good. False when that cannot be done.
    bool Fix(int a, int b) {
        for (int guard = 0; a != b; ++guard) {
            if (guard > 10000) return false;
            int k;
            const int there = Edge(a, b, &k);
            if (there >= 0) {
                SetFixed(there, k);
                return true;
            }
            // The edges the line crosses, from a on; up to a point that lies on it, if one does.
            std::vector<std::pair<int, int>> crossed;
            int end = b;
            int t = at_[a], e = -1;
            bool found = false;
            Around(a, [&](int s, int i) {
                const Triangle &tr = triangles[s];
                const int v1 = tr.v[(i + 1) % 3], v2 = tr.v[(i + 2) % 3];
                const int64_t c1 = Cross(points[a], points[b], points[v1]), c2 = Cross(points[a], points[b], points[v2]);
                if (c1 == 0 && Dot(points[a], points[v1], points[b]) > 0) {
                    end = v1;
                    found = true;
                } else if (c1 < 0 && c2 > 0) {
                    t = s, e = i;
                    found = true;
                }
                return found;
            });
            if (!found) return false;
            if (e < 0) {  // the next point on the line is a neighbour already
                const int s = Edge(a, end, &k);
                if (s < 0) return false;
                SetFixed(s, k);
                a = end;
                continue;
            }
            for (;;) {
                const Triangle &tr = triangles[t];
                if (tr.fixed[e]) return false;
                crossed.push_back({tr.v[(e + 1) % 3], tr.v[(e + 2) % 3]});
                const int u = tr.n[e];
                if (u < 0) return false;
                const int j = Side(triangles[u], t), apex = triangles[u].v[j];
                if (apex == end) break;
                const int64_t c = Cross(points[a], points[b], points[apex]);
                if (c == 0) {
                    end = apex;
                    break;
                }
                // The line leaves u between its apex and whichever of the edge's ends is on the other side.
                const int from = triangles[u].v[(j + 1) % 3];
                const int64_t cf = Cross(points[a], points[b], points[from]);
                e = ((cf < 0) != (c < 0)) ? (j + 2) % 3 : (j + 1) % 3;
                t = u;
            }
            // Turns them out of the way one by one (Sloan).
            std::vector<std::pair<int, int>> made;
            size_t tries = 0;
            for (size_t i = 0; i < crossed.size(); ++i) {
                if (++tries > 200000) return false;
                const auto [p, q] = crossed[i];
                const int s = Edge(p, q, &k);
                if (s < 0) return false;
                if (!Convex(s, k)) {
                    crossed.push_back(crossed[i]);
                    continue;
                }
                Flip(s, k);
                const Triangle &tr = triangles[s];  // after a flip the new edge is opposite v[1] of s
                const int x = tr.v[0], y = tr.v[2];
                const int64_t cx = Cross(points[a], points[end], points[x]), cy = Cross(points[a], points[end], points[y]);
                if (x != a && y != a && x != end && y != end && ((cx < 0) != (cy < 0)) && cx != 0 && cy != 0) crossed.push_back({x, y});
                else made.push_back({x, y});
            }
            const int s = Edge(a, end, &k);
            if (s < 0) return false;
            SetFixed(s, k);
            for (bool changed = true; changed;) {
                changed = false;
                for (auto &m : made) {
                    const int d = Edge(m.first, m.second, &k);
                    if (d < 0 || triangles[d].fixed[k] || !Illegal(d, k) || !Convex(d, k)) continue;
                    Flip(d, k);
                    m = {triangles[d].v[0], triangles[d].v[2]};
                    changed = true;
                }
            }
            a = end;
        }
        return true;
    }

    // Says of each triangle whether it is inside the outline, counting how often that is crossed.
    void MarkInside() {
        for (Triangle &t : triangles) t.inside = -1;
        std::vector<int> now{at_[0]}, next;
        for (int8_t side = 0; !now.empty(); side = (int8_t)!side) {
            next.clear();
            for (size_t i = 0; i < now.size(); ++i) {
                const int t = now[i];
                if (triangles[t].inside >= 0) continue;
                triangles[t].inside = side;
                for (int k = 0; k < 3; ++k) {
                    const int n = triangles[t].n[k];
                    if (n >= 0 && triangles[n].inside < 0) (triangles[t].fixed[k] ? next : now).push_back(n);
                }
            }
            now.swap(next);
        }
    }

    // Calls f(triangle, index of v in it) for the triangles around a point until it says true.
    template <typename F>
    void Around(int v, F f) const {
        const int start = at_[v];
        int t = start;
        do {
            const int i = Corner(triangles[t], v);
            if (f(t, i)) return;
            t = triangles[t].n[(i + 1) % 3];
        } while (t >= 0 && t != start);
        if (t < 0)  // a corner of the square: the other way round too
            for (t = triangles[start].n[(Corner(triangles[start], v) + 2) % 3]; t >= 0;) {
                const int i = Corner(triangles[t], v);
                if (f(t, i)) return;
                t = triangles[t].n[(i + 2) % 3];
            }
    }

    static int Side(const Triangle &t, int neighbour) { return t.n[0] == neighbour ? 0 : t.n[1] == neighbour ? 1 : 2; }

private:
    static int Corner(const Triangle &t, int v) { return t.v[0] == v ? 0 : t.v[1] == v ? 1 : 2; }

    void Relink(int t, int old, int now) {
        if (t >= 0) triangles[t].n[Side(triangles[t], old)] = now;
    }
    void SetFixed(int t, int k) {
        triangles[t].fixed[k] = true;
        const int u = triangles[t].n[k];
        if (u >= 0) triangles[u].fixed[Side(triangles[u], t)] = true;
    }
    // The triangle that has both points, and the edge between them; -1 when they are not joined.
    int Edge(int a, int b, int *k) const {
        int found = -1;
        Around(a, [&](int t, int i) {
            const Triangle &tr = triangles[t];
            if (tr.v[(i + 1) % 3] == b) found = t, *k = (i + 2) % 3;
            else if (tr.v[(i + 2) % 3] == b) found = t, *k = (i + 1) % 3;
            return found >= 0;
        });
        return found;
    }

    int SplitTriangle(int t, P p) {
        const Triangle a = triangles[t];
        const int v = (int)points.size(), t1 = (int)triangles.size(), t2 = t1 + 1;
        points.push_back(p);
        at_.push_back(t);
        triangles.resize(triangles.size() + 2);
        triangles[t] = {{v, a.v[0], a.v[1]}, {a.n[2], t1, t2}, {a.fixed[2], false, false}, a.inside};
        triangles[t1] = {{v, a.v[1], a.v[2]}, {a.n[0], t2, t}, {a.fixed[0], false, false}, a.inside};
        triangles[t2] = {{v, a.v[2], a.v[0]}, {a.n[1], t, t1}, {a.fixed[1], false, false}, a.inside};
        Relink(a.n[0], t, t1);
        Relink(a.n[1], t, t2);
        at_[a.v[0]] = t, at_[a.v[1]] = t1, at_[a.v[2]] = t2;
        Legalize(t, 0);
        Legalize(t1, 0);
        Legalize(t2, 0);
        last_ = at_[v];
        return v;
    }

    bool Illegal(int t, int k) const {
        const Triangle &a = triangles[t];
        const int u = a.n[k];
        if (u < 0) return false;
        const Triangle &b = triangles[u];
        return InCircle(points[a.v[0]], points[a.v[1]], points[a.v[2]], points[b.v[Side(b, t)]]) > 0;
    }
    // Whether the two triangles at the edge form a quadrilateral whose other diagonal lies inside it.
    bool Convex(int t, int k) const {
        const Triangle &a = triangles[t];
        const int u = a.n[k];
        if (u < 0) return false;
        const Triangle &b = triangles[u];
        const P p = points[a.v[k]], q = points[b.v[Side(b, t)]], r = points[a.v[(k + 1) % 3]], s = points[a.v[(k + 2) % 3]];
        return Cross(p, r, q) > 0 && Cross(p, q, s) > 0;
    }
    // Puts the other diagonal in: t becomes (p, r, q) and its neighbour (p, q, s), where p is t's
    // corner opposite the edge r-s and q the neighbour's.
    void Flip(int t, int k) {
        const Triangle a = triangles[t];
        const int u = a.n[k];
        const Triangle b = triangles[u];
        const int j = Side(b, t);
        const int p = a.v[k], r = a.v[(k + 1) % 3], s = a.v[(k + 2) % 3], q = b.v[j];
        const int kr = (k + 1) % 3, ks = (k + 2) % 3, js = (j + 1) % 3, jr = (j + 2) % 3;  // b is (q, s, r)
        triangles[t] = {{p, r, q}, {b.n[js], u, a.n[ks]}, {b.fixed[js], false, a.fixed[ks]}, a.inside};
        triangles[u] = {{p, q, s}, {b.n[jr], a.n[kr], t}, {b.fixed[jr], a.fixed[kr], false}, b.inside};
        Relink(b.n[js], u, t);
        Relink(a.n[kr], t, u);
        at_[p] = t, at_[r] = t, at_[q] = t, at_[s] = u;
    }
    // Restores the Delaunay property across edge k of t after its opposite point was added.
    void Legalize(int t, int k) {
        stack_.push_back({triangles[t].v[k], t});
        while (!stack_.empty()) {
            const auto [v, s] = stack_.back();
            stack_.pop_back();
            const int i = Corner(triangles[s], v);
            if (triangles[s].v[i] != v || triangles[s].fixed[i] || !Illegal(s, i)) continue;
            const int u = triangles[s].n[i];
            Flip(s, i);
            stack_.push_back({v, s});
            stack_.push_back({v, u});
        }
    }

    std::vector<int> at_;  // for each point a triangle that has it
    int last_ = 0;
    std::vector<std::pair<int, int>> stack_;
};

// How long the edges should be at a place: shorter along the bones, where the mesh bends, and where the person asked
// for more points (MeshOptions::finer).
struct Sizing {
    double spacing = 1;
    std::vector<std::array<double, 4>> bones;  // in units
    const scenedraft::Pixels *finer = nullptr;
    double finest = 1;
    double width = kUnits, height = kUnits;  // the picture's box, in units, which `finer` covers

    double At(double x, double y) const {
        double size = spacing;
        if (!bones.empty()) {
            double d = spacing * 3;
            for (const auto &b : bones) d = std::min(d, Distance(x, y, b[0], b[1], b[2], b[3]));
            size = spacing * (0.6 + 0.4 * d / (spacing * 3));
        }
        return size / Closer(x, y);
    }
    // How many times closer together the person asked for, at a place: 1 where nothing was asked.
    double Closer(double x, double y) const {
        if (!finer) return 1;
        // Bilinear between the mask's pixel middles, so that the sizes change evenly from one pixel to the next.
        const double u = std::clamp(x / width * finer->width - 0.5, 0.0, finer->width - 1.0), v = std::clamp(y / height * finer->height - 0.5, 0.0, finer->height - 1.0);
        const int x0 = (int)u, y0 = (int)v, x1 = std::min(x0 + 1, finer->width - 1), y1 = std::min(y0 + 1, finer->height - 1);
        const double fx = u - x0, fy = v - y0;
        const auto at = [&](int px, int py) { return (double)finer->bytes[(size_t)py * finer->width + px]; };
        const double m = ((1 - fy) * ((1 - fx) * at(x0, y0) + fx * at(x1, y0)) + fy * ((1 - fx) * at(x0, y1) + fx * at(x1, y1))) / 255;
        return 1 + (finest - 1) * m;
    }
    // The shortest an edge may get at a place: as everywhere without what was asked for, and as much shorter as that.
    double Shortest(double shortest, double x, double y) const { return finer ? std::max(4.0, shortest / Closer(x, y)) : shortest; }
};

// Adds points until no triangle inside the outline is too large, or thin where that can be helped
// (Ruppert's refinement, stopped where an edge would get shorter than `shortest`). False when the mesh
// would need more than kMaxVertices.
bool Refine(Triangulation &t, const Sizing &sizing, double shortest) {
    std::vector<int> queue;
    auto queueAround = [&](int v) {
        t.Around(v, [&](int s, int) {
            queue.push_back(s);
            return false;
        });
    };
    auto full = [&] { return t.points.size() >= kMaxVertices + 4; };
    // The shortest an edge may get, squared, at a place.
    const auto shortest2At = [&](double x, double y) {
        const double here = sizing.Shortest(shortest, x, y);
        return here * here;
    };
    // Cuts an outline's edge in two. False when it is too short for that.
    auto split = [&](int s, int k) {
        const P a = t.points[t.triangles[s].v[(k + 1) % 3]], b = t.points[t.triangles[s].v[(k + 2) % 3]];
        if ((double)Square(a, b) < 4 * shortest2At((a.x + b.x) / 2.0, (a.y + b.y) / 2.0)) return false;
        const int v = t.SplitEdge(s, k, {(a.x + b.x) / 2, (a.y + b.y) / 2});
        if (v < 0) return false;
        queueAround(v);
        return true;
    };
    for (int s = 0; s < (int)t.triangles.size(); ++s) queue.push_back(s);
    std::vector<int> cavity, mark;
    int round = 0;
    // First in, first out, so that the points spread evenly.
    for (size_t at = 0; at < queue.size(); ++at) {
        if (full()) return false;
        if (at > 1000000) break;
        const int s = queue[at];
        const Triangulation::Triangle tr = t.triangles[s];
        if (tr.inside != 1) continue;
        const P a = t.points[tr.v[0]], b = t.points[tr.v[1]], c = t.points[tr.v[2]];
        const double ab = (double)Square(a, b), bc = (double)Square(b, c), ca = (double)Square(c, a);
        const double area2 = (double)Cross(a, b, c);
        const double radius2 = ab * bc * ca / (4 * area2 * area2);
        const double size = sizing.At((a.x + b.x + c.x) / 3.0, (a.y + b.y + c.y) / 3.0);
        const bool large = radius2 > 0.5 * size * size;
        const bool thin = radius2 > 1.7 * std::min({ab, bc, ca}) && radius2 > shortest2At((a.x + b.x + c.x) / 3.0, (a.y + b.y + c.y) / 3.0);
        if (!large && !thin) continue;
        // The middle of the circle through the corners.
        const double bx = b.x - a.x, by = b.y - a.y, cx = c.x - a.x, cy = c.y - a.y, d = 2 * (bx * cy - by * cx);
        const double ux = (cy * (bx * bx + by * by) - by * (cx * cx + cy * cy)) / d;
        const double uy = (bx * (cx * cx + cy * cy) - cx * (bx * bx + by * by)) / d;
        const double mx = a.x + ux, my = a.y + uy;
        // Goes there from the triangle; an outline in the way is cut instead.
        int now = s, came = -1;
        bool blocked = false, done = false;
        const double gx = (a.x + b.x + c.x) / 3.0, gy = (a.y + b.y + c.y) / 3.0;
        for (int steps = 0; steps < 10000; ++steps) {
            const Triangulation::Triangle &n = t.triangles[now];
            int out = -1;
            for (int k = 0; k < 3; ++k) {
                if (n.n[k] == came && came >= 0) continue;
                const P p = t.points[n.v[(k + 1) % 3]], q = t.points[n.v[(k + 2) % 3]];
                const double ex = q.x - p.x, ey = q.y - p.y;
                if (ex * (my - p.y) - ey * (mx - p.x) >= 0) continue;  // the goal is on this side of the edge
                // The way from the triangle's middle to the goal passes between the edge's ends.
                const double wx = mx - gx, wy = my - gy;
                const double sp = wx * (p.y - gy) - wy * (p.x - gx), sq = wx * (q.y - gy) - wy * (q.x - gx);
                if (sp <= 0 && sq >= 0) out = k;
            }
            if (out < 0) break;
            if (n.fixed[out]) {
                blocked = true;
                done = split(now, out);
                break;
            }
            if (n.n[out] < 0) {
                blocked = true;
                break;
            }
            came = now;
            now = n.n[out];
        }
        if (blocked) {
            if (done) queue.push_back(s);
            continue;
        }
        const P p{(int)std::floor(mx + 0.5), (int)std::floor(my + 0.5)};
        if (p.x < 0 || p.y < 0 || p.x > kUnits || p.y > kUnits) continue;
        // The triangles the new point would change. An outline's edge among their borders that the point
        // comes too near to (it sees the edge under a blunt angle) is cut in two instead.
        mark.resize(t.triangles.size() + 1024, 0);
        ++round;
        cavity.assign(1, now);
        mark[now] = round;
        bool nearFixed = false, tooNear = false;
        const double near2 = shortest2At(p.x, p.y) * 0.8;
        for (size_t i = 0; i < cavity.size() && !nearFixed; ++i) {
            const Triangulation::Triangle n = t.triangles[cavity[i]];
            for (int v : n.v)
                if ((double)Square(t.points[v], p) < near2) tooNear = true;
            for (int k = 0; k < 3; ++k) {
                const int o = n.n[k];
                if (n.fixed[k]) {
                    if (Dot(p, t.points[n.v[(k + 1) % 3]], t.points[n.v[(k + 2) % 3]]) < 0) {
                        nearFixed = true;
                        done = split(cavity[i], k);
                        break;
                    }
                } else if (o >= 0 && mark[o] != round) {
                    const Triangulation::Triangle &m = t.triangles[o];
                    if (InCircle(t.points[m.v[0]], t.points[m.v[1]], t.points[m.v[2]], p) > 0) {
                        mark[o] = round;
                        cavity.push_back(o);
                    }
                }
            }
        }
        if (nearFixed) {
            if (done) queue.push_back(s);
            continue;
        }
        if (tooNear) continue;
        int edge;
        const int where = t.Locate(p, &edge);
        if (t.triangles[where].inside != 1) continue;
        const size_t before = t.points.size();
        const int v = t.Add(p);
        if (v >= 0 && t.points.size() > before) queueAround(v);
    }
    return !full();
}

// One try with points `spacing` units apart. 1 done, 0 too many vertices, -1 nothing to mesh.
int Try(const scenedraft::Pixels &picture, Grid &grid, const Sizing &sizing, double margin, bool keepGaps, Mesh *out) {
    const double cell = (double)kUnits * grid.cell / std::max(picture.width, picture.height);
    const double marginCells = margin > 0 ? margin / grid.cell : std::max(2.0, kMargin * kUnits / cell);
    Cover(grid, std::min(marginCells, 64.0), std::max(3, (int)(sizing.spacing * 0.5 / cell)), keepGaps);
    std::vector<Loop> loops = Outline(grid);
    if (loops.size() * 3 > kMaxVertices) return 0;
    Simplifier(grid, loops, std::max(1.5 * cell, sizing.spacing * 0.1), sizing.spacing).Run();
    if (loops.empty()) return -1;
    size_t corners = 0;
    for (const Loop &l : loops) corners += l.points.size();
    if (corners > kMaxVertices) return 0;

    Triangulation t;
    std::vector<std::vector<int>> index(loops.size());
    for (size_t l = 0; l < loops.size(); ++l)
        for (P p : loops[l].points) index[l].push_back(t.Add(p));
    for (const auto &l : index)
        for (size_t i = 0; i < l.size(); ++i)
            if (!t.Fix(l[i], l[(i + 1) % l.size()])) return 0;
    t.MarkInside();

    // A regular pattern to begin with, away from the outline; the refinement fits the rest to it.
    std::vector<uint8_t> empty(grid.solid.size());
    for (size_t i = 0; i < empty.size(); ++i) empty[i] = !grid.solid[i];
    const std::vector<int> near = Nearest(empty, grid.width, grid.height);
    const double step = sizing.spacing;
    int row = 0;
    for (double y = step * 0.5; y < kUnits; y += step * 0.866, ++row)
        for (double x = step * (row % 2 ? 0.75 : 0.25); x < kUnits; x += step) {
            const int cx = (int)(x / cell), cy = (int)(y / cell);
            if (!grid.Solid(cx, cy) || sizing.At(x, y) < sizing.spacing * 0.95) continue;
            double away = std::min({x / cell, y / cell, (double)grid.width - x / cell, (double)grid.height - y / cell});
            const int n = near[(size_t)cy * grid.width + cx];
            if (n >= 0) {
                const double dx = n % grid.width - cx, dy = n / grid.width - cy;
                away = std::min(away, std::sqrt(dx * dx + dy * dy));
            }
            if (away * cell < step * 0.7) continue;
            if (t.points.size() >= kMaxVertices) return 0;
            t.Add({(int)x, (int)y});
        }
    if (!Refine(t, sizing, std::max(sizing.spacing / 6, 4.0))) return 0;

    Mesh mesh;
    mesh.width = grid.UnitsX(grid.width);
    mesh.height = grid.UnitsY(grid.height);
    std::vector<int> number(t.points.size(), -1);
    for (const auto &tr : t.triangles) {
        if (tr.inside != 1) continue;
        for (int v : tr.v) {
            if (number[v] < 0) {
                number[v] = (int)mesh.vertices.size();
                mesh.vertices.push_back({(uint16_t)t.points[v].x, (uint16_t)t.points[v].y});
            }
            mesh.triangles.push_back((uint16_t)number[v]);
        }
    }
    if (mesh.triangles.empty()) return -1;
    if (mesh.vertices.size() > kMaxVertices || mesh.triangles.size() > kMaxTriangles * 3) return 0;
    *out = std::move(mesh);
    return 1;
}

}  // namespace

bool BuildMesh(const scenedraft::Pixels &picture, const scenedraft::Pixels *mask, const std::vector<Bone> *bones,
               const MeshOptions &options, Mesh *out, std::wstring *why) {
    auto fail = [&](const wchar_t *s) {
        if (why) *why = s;
        return false;
    };
    if (!scenedraft::Valid(picture) || (mask && !scenedraft::Valid(*mask))) return fail(L"not a picture");
    if (bones && !bones->empty() && !CheckBones(*bones, why)) return false;
    const int side = std::max(picture.width, picture.height);
    Grid grid = ReadGrid(picture, mask, std::clamp(options.visible, 1, 255));
    if (std::find(grid.visible.begin(), grid.visible.end(), (uint8_t)1) == grid.visible.end())
        return fail(L"nothing of the picture is visible");
    if (options.finer && (!scenedraft::Valid(*options.finer) || options.finer->format != scenedraft::Format::Mask)) return fail(L"not a mask");
    Sizing sizing;
    sizing.spacing = std::clamp(options.spacing, 1.0 / 256, 0.5) * kUnits;
    sizing.width = (double)kUnits * picture.width / side;
    sizing.height = (double)kUnits * picture.height / side;
    // A mask that asks for nothing makes the mesh there is without one.
    if (options.finer && std::any_of(options.finer->bytes.begin(), options.finer->bytes.end(), [](uint8_t v) { return v != 0; })) {
        sizing.finer = options.finer;
        sizing.finest = std::clamp(options.finest, 1.0, 16.0);
    }
    if (bones)
        for (const Bone &b : *bones) {
            const double sx = (double)kUnits * picture.width / side, sy = (double)kUnits * picture.height / side;
            sizing.bones.push_back({b.headX * sx, b.headY * sy, b.tailX * sx, b.tailY * sy});
        }
    // A picture that is all specks and gaps, as noise is, gives up its gaps before it has no mesh at all.
    // Where a mask asks for more points than a mesh may have, they lie less close together there first, and only then
    // further apart everywhere.
    const double spacing = sizing.spacing, finest = sizing.finest;
    for (bool keepGaps : {true, false}) {
        sizing.spacing = spacing;
        sizing.finest = finest;
        for (int tries = 0; tries < (keepGaps ? 5 : 14);) {
            const int result = Try(picture, grid, sizing, keepGaps ? std::max(0.0, options.margin) : 0, keepGaps, out);
            if (result > 0) return true;
            if (result < 0) return fail(L"nothing of the picture is visible");
            if (sizing.finer && sizing.finest > 1.5) {
                sizing.finest = std::max(1.5, sizing.finest / 1.3);
                continue;
            }
            sizing.spacing *= 1.3;
            ++tries;
        }
    }
    return fail(L"the picture's outline has too many parts");
}

}  // namespace animelogon::rig
