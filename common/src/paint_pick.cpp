// Picking by clicks, and an edge laid onto the picture's (animelogon/paint.h).
//
// On a copy of the picture some hundred cells wide: every cell goes to the click it is nearest to, counted along
// the picture's colours; from what each side then holds comes how likely each colour is on it; and the
// cheapest division by that, cut where neighbours differ most (paint_flow.h), says what each side holds
// next. The edge of the last one is cut again on finer cells, by the colours near it on either side, and
// brought to the pixels with paint_keep.cpp's fitting.
#include <atomic>
#include <iterator>
#include <limits>

#include "paint_flow.h"
#include "paint_internal.h"

namespace animelogon::paint {
namespace {

constexpr float kFar = std::numeric_limits<float>::max();
constexpr int kCost = 64;  // of the flow's whole numbers to one of the costs here

// The colours of a level's cells, and how much neighbours differ round each: an edge is what stands out there,
// in a night sky as in a wood.
struct Cells {
    int w = 0, h = 0;
    std::vector<Color> colors;
    std::vector<uint8_t> seen;
    std::vector<float> busy;
    bool part = false;  // only the cells of one side are there (Only)
    Cells(const Guide::Level &level, int threads) : w(level.width), h(level.height), colors((size_t)w * h), seen((size_t)w * h) {
        Share(threads, h, 32, [&](int top, int bottom) {
            for (int y = top; y < bottom; ++y) {
                const uint8_t *p = level.Row(y);
                for (int x = 0; x < w; ++x, p += 4) {
                    seen[(size_t)y * w + x] = p[3] >= kSeen;
                    colors[(size_t)y * w + x] = ColorOf(p);
                }
            }
        });
        Busy(threads);
    }
    // Leaves the cells that are on this side, as if the others could not be seen.
    void Only(const std::vector<uint8_t> &sides, uint8_t side) {
        part = true;
        for (size_t i = 0; i < seen.size(); ++i) seen[i] = seen[i] && sides[i] == side;
    }

private:
    void Busy(int threads) {
        // The mean of the squared differences within some cells, and a part of the whole picture's.
        static constexpr int kRound = 8;
        std::vector<float> here((size_t)w * h);
        double sum = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t at = (size_t)y * w + x;
                if (!seen[at]) continue;
                if (x + 1 < w && seen[at + 1]) here[at] += 0.5f * Apart2(colors[at], colors[at + 1]);
                if (y + 1 < h && seen[at + w]) here[at] += 0.5f * Apart2(colors[at], colors[at + w]);
                sum += here[at];
            }
        const float whole = (float)(sum / ((double)w * h));
        std::vector<float> rows((size_t)w * h);
        const auto mean = [](const float *from, float *to, int n, int step) {
            double s = 0;
            int count = 0;
            for (int i = 0; i < std::min(n, kRound); ++i) s += from[(size_t)i * step], ++count;
            for (int i = 0; i < n; ++i) {
                if (i + kRound < n) s += from[(size_t)(i + kRound) * step], ++count;
                if (i - kRound - 1 >= 0) s -= from[(size_t)(i - kRound - 1) * step], --count;
                to[(size_t)i * step] = (float)(s / count);
            }
        };
        busy.resize((size_t)w * h);
        Share(threads, h, 64, [&](int top, int bottom) {
            for (int y = top; y < bottom; ++y) mean(&here[(size_t)y * w], &rows[(size_t)y * w], w, 1);
        });
        Share(threads, w, 64, [&](int left, int right) {
            for (int x = left; x < right; ++x) mean(&rows[(size_t)x], &busy[(size_t)x], h, w);
        });
        for (float &b : busy) b = 0.5f + 0.7f * b + 0.3f * whole;
    }
};

// How far each cell is from those with 0, a step being as long as the two
// colours are apart for those surroundings, and a little for the way. With `steepest` only the longest step
// counts: a sky that goes from blue to red little by little is all near.
void Spread(const Cells &c, bool steepest, std::vector<float> *away) {
    constexpr float kWay = 0.15f;
    const int w = c.w, h = c.h;
    std::vector<float> &d = *away;
    const auto sweep = [&](int begin, int end, int step) {
        for (int y = begin; y != end; y += step)
            for (int x = step > 0 ? 0 : w - 1; x >= 0 && x < w; x += step) {
                const size_t at = (size_t)y * w + x;
                if (!c.seen[at]) continue;
                const int ways[4][2] = {{-step, 0}, {0, -step}, {-step, -step}, {step, -step}};
                for (int i = 0; i < 4; ++i) {
                    const int px = x + ways[i][0], py = y + ways[i][1];
                    if (px < 0 || px >= w || py < 0 || py >= h) continue;
                    const size_t p = (size_t)py * w + px;
                    if (steepest) {
                        if (d[p] + 1e-3f >= d[at] || !c.seen[p]) continue;
                        const float steep = std::sqrt(Apart2(c.colors[p], c.colors[at]) / (c.busy[p] + c.busy[at]));
                        d[at] = std::min(d[at], std::max(d[p], steep) + 1e-3f);
                        continue;
                    }
                    const float way = i < 2 ? kWay : kWay * 1.4142f;
                    if (d[p] + way < d[at] && c.seen[p]) d[at] = std::min(d[at], d[p] + way + std::sqrt(Apart2(c.colors[p], c.colors[at]) / (c.busy[p] + c.busy[at])));
                }
            }
    };
    for (int i = 0; i < 3; ++i) {
        sweep(0, h, 1);
        sweep(h - 1, -1, -1);
    }
}

// How often each colour occurs: counts on a grid over the colours, blurred, so that a shade not seen yet is
// as likely as those beside it.
class Colors {
public:
    void Add(const Color &c, float weight) {
        int at;
        float part[3];
        Place(c, &at, part);
        for (int i = 0; i < 8; ++i)
            grid_[(size_t)(at + (i & 1) * kL + (i >> 1 & 1) * kA + (i >> 2))] += weight * (i & 1 ? part[0] : 1 - part[0]) * (i & 2 ? part[1] : 1 - part[1]) * (i & 4 ? part[2] : 1 - part[2]);
        total_ += weight;
    }
    void Settle() {
        std::vector<float> from(grid_.size());
        for (const int step : {kL, kA, 1}) {
            from = grid_;
            const int n = (int)grid_.size();
            for (int i = 0; i < n; ++i) grid_[(size_t)i] = 0.5f * from[(size_t)i] + 0.25f * (from[(size_t)std::max(0, i - step)] + from[(size_t)std::min(n - 1, i + step)]);
        }
        const float scale = total_ > 0 ? 1 / total_ : 0;
        for (float &g : grid_) g *= scale;
    }
    float Of(const Color &c) const {
        int at;
        float part[3], sum = 0;
        Place(c, &at, part);
        for (int i = 0; i < 8; ++i)
            sum += grid_[(size_t)(at + (i & 1) * kL + (i >> 1 & 1) * kA + (i >> 2))] * (i & 1 ? part[0] : 1 - part[0]) * (i & 2 ? part[1] : 1 - part[1]) * (i & 4 ? part[2] : 1 - part[2]);
        return sum;
    }

    // How much of the one is also in the other, from 0 to 1.
    float Shared(const Colors &other) const {
        float sum = 0;
        for (size_t i = 0; i < grid_.size(); ++i) sum += std::min(grid_[i], other.grid_[i]);
        return sum;
    }

private:
    static constexpr int kSide = 36, kA = kSide, kL = kSide * kSide;
    static void Place(const Color &c, int *at, float *part) {
        // Two to a cell's empty border, the rest over what colours there are.
        const float v[3] = {2 + std::clamp(c.l, 0.0f, 100.0f) * (31.0f / 100), 2 + (std::clamp(c.a, -32.0f, 32.0f) + 32) * (31.0f / 64), 2 + (std::clamp(c.b, -34.0f, 30.0f) + 34) * (31.0f / 64)};
        int cell[3];
        for (int i = 0; i < 3; ++i) cell[i] = (int)v[i], part[i] = v[i] - (float)cell[i];
        *at = cell[0] * kL + cell[1] * kA + cell[2];
    }
    std::vector<float> grid_ = std::vector<float>((size_t)kSide * kSide * kSide);
    float total_ = 0;
};

// What it costs to divide two neighbours.
int Divide(const Cells &c, size_t a, size_t b, bool corner, float most) {
    return 1 + (int)(kCost * most * std::exp(-Apart2(c.colors[a], c.colors[b]) / (c.busy[a] + c.busy[b])) * (corner ? 0.7071f : 1.0f));
}

// The cells `which` has a number for (0, 1 and so on, -1 for the others, whose side `fixed` says), divided. `prefer`
// is what it costs more to have a cell outside.
void Divided(const Cells &c, const std::vector<int> &which, const std::vector<int> &cells, const std::vector<float> &prefer, float most, std::vector<uint8_t> *side) {
    Flow flow((int)cells.size());
    for (size_t i = 0; i < cells.size(); ++i) {
        const int at = cells[i], x = at % c.w, y = at / c.w;
        float rest = prefer[i] * kCost;
        for (int way = 0; way < Flow::kWays; ++way) {
            const int px = x + Flow::kX[way], py = y + Flow::kY[way];
            if (px < 0 || px >= c.w || py < 0 || py >= c.h) continue;
            const int p = py * c.w + px;
            if (!c.seen[(size_t)p]) continue;
            const int other = which[(size_t)p];
            if (other >= 0 && (way & 1)) continue;  // linked from the other end
            const int cost = Divide(c, (size_t)at, (size_t)p, way > 3, most);
            if (other >= 0) flow.Link((int)i, way, other, cost);
            else rest += (*side)[(size_t)p] ? (float)cost : -(float)cost;
        }
        flow.Prefer((int)i, (int)std::clamp(rest, -1e8f, 1e8f));
    }
    flow.Run();
    for (size_t i = 0; i < cells.size(); ++i) (*side)[(size_t)cells[i]] = flow.Inside((int)i);
}

// Leaves of the inside what hangs together with one of `from`.
void Keep(int w, int h, const std::vector<int> &from, std::vector<uint8_t> *side) {
    std::vector<uint8_t> kept(side->size());
    std::vector<int> open;
    for (int at : from)
        if ((*side)[(size_t)at] && !kept[(size_t)at]) kept[(size_t)at] = 1, open.push_back(at);
    while (!open.empty()) {
        const int at = open.back(), x = at % w, y = at / w;
        open.pop_back();
        for (int way = 0; way < Flow::kWays; ++way) {
            const int px = x + Flow::kX[way], py = y + Flow::kY[way], p = py * w + px;
            if (px < 0 || px >= w || py < 0 || py >= h || kept[(size_t)p] || !(*side)[(size_t)p]) continue;
            kept[(size_t)p] = 1;
            open.push_back(p);
        }
    }
    side->swap(kept);
}

// The sides on cells of half the size.
std::vector<uint8_t> Finer(const std::vector<uint8_t> &side, int w, const Guide::Level &to) {
    std::vector<uint8_t> out((size_t)to.width * to.height);
    for (int y = 0; y < to.height; ++y)
        for (int x = 0; x < to.width; ++x) out[(size_t)y * to.width + x] = side[(size_t)(y / 2) * w + x / 2];
    return out;
}

// The edge between the sides cut again, among the cells up to `reach` from it, by the colours that lie
// on either side near each place. What was clicked on stays where it was put; a cell is `cell` pixels wide.
void Recut(const Cells &c, int reach, const std::vector<Click> &clicks, double cell, std::vector<uint8_t> *side, int threads) {
    const int w = c.w, h = c.h;
    // How far from the edge, in steps.
    std::vector<int> away((size_t)w * h, -1), open;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t at = (size_t)y * w + x;
            if ((x + 1 < w && (*side)[at + 1] != (*side)[at]) || (x && (*side)[at - 1] != (*side)[at]) || (y + 1 < h && (*side)[at + w] != (*side)[at]) || (y && (*side)[at - w] != (*side)[at]))
                away[at] = 0, open.push_back((int)at);
        }
    if (open.empty()) return;
    // The colours are taken from a strip beyond the cells in question.
    const int strip = reach + std::max(6, reach * 2);
    for (size_t next = 0; next < open.size(); ++next) {
        const int at = open[next], x = at % w, y = at / w;
        if (away[(size_t)at] == strip) continue;
        for (int way = 0; way < 4; ++way) {
            const int px = x + Flow::kX[way], py = y + Flow::kY[way], p = py * w + px;
            if (px < 0 || px >= w || py < 0 || py >= h || away[(size_t)p] >= 0) continue;
            away[(size_t)p] = away[(size_t)at] + 1;
            open.push_back(p);
        }
    }
    std::vector<int> cells, which((size_t)w * h, -1);
    for (int at : open)
        if (away[(size_t)at] < reach && c.seen[(size_t)at]) which[(size_t)at] = (int)cells.size(), cells.push_back(at);

    // Squares of the picture, each with the kinds of colour on both sides in and around it.
    const int square = std::max(12, strip), across = (w + square - 1) / square, down = (h + square - 1) / square;
    struct Sides {
        std::vector<Color> kinds[2];
    };
    std::vector<Sides> squares((size_t)across * down);
    std::vector<uint8_t> wanted(squares.size());
    for (int at : cells) wanted[(size_t)(at / w / square) * across + at % w / square] = 1;
    Share(threads, (int)squares.size(), 4, [&](int begin, int end) {
        for (int i = begin; i < end; ++i) {
            if (!wanted[(size_t)i]) continue;
            const int left = std::max(0, (i % across) * square - square / 2), top = std::max(0, (i / across) * square - square / 2);
            const int right = std::min(w, left + 2 * square), bottom = std::min(h, top + 2 * square);
            std::vector<Color> found[2];
            for (int y = top; y < bottom; ++y)
                for (int x = left; x < right; ++x) {
                    const size_t at = (size_t)y * w + x;
                    if (away[at] >= reach && c.seen[at]) found[(*side)[at]].push_back(c.colors[at]);
                }
            for (int s = 0; s < 2; ++s) {
                // Some hundred say as much as all.
                const size_t step = found[s].size() / 256 + 1;
                std::vector<Color> some;
                for (size_t k = 0; k < found[s].size(); k += step) some.push_back(found[s][k]);
                squares[(size_t)i].kinds[s] = KindsOf(some, 10, 24);
            }
        }
    });
    std::vector<float> prefer(cells.size());
    for (size_t i = 0; i < cells.size(); ++i) {
        const int at = cells[i];
        const Sides &s = squares[(size_t)(at / w / square) * across + at % w / square];
        if (s.kinds[0].empty() || s.kinds[1].empty()) {
            prefer[i] = (*side)[(size_t)at] ? 0.5f : -0.5f;
            continue;
        }
        const float out = std::sqrt(Nearest2(c.colors[(size_t)at], s.kinds[0])), in = std::sqrt(Nearest2(c.colors[(size_t)at], s.kinds[1]));
        prefer[i] = 4 * (out - in) / (out + in + 2);
    }
    for (const Click &click : clicks) {
        if (!std::isfinite(click.x) || !std::isfinite(click.y)) continue;
        const int x = (int)std::clamp(click.x / cell, 0.0, w - 1.0), y = (int)std::clamp(click.y / cell, 0.0, h - 1.0);
        if (const int i = which[(size_t)y * w + x]; i >= 0) prefer[(size_t)i] = click.inside ? 1e4f : -1e4f;
    }
    Divided(c, which, cells, prefer, 4, side);
}

// The sides of a level's cells as a mask of the pixels.
void ToPixels(const Guide &guide, int shift, const std::vector<uint8_t> &side, int radius, scenedraft::Pixels *mask, int threads) {
    const Guide::Level &level = guide.levels[(size_t)shift];
    const int w = level.width, h = level.height;
    constexpr int kBlock = 48;
    const int margin = 2 * radius + 2, across = (w + kBlock - 1) / kBlock, down = (h + kBlock - 1) / kBlock;
    *mask = {scenedraft::Format::Mask, guide.width(), guide.height(), std::vector<uint8_t>((size_t)guide.width() * guide.height())};
    Share(threads, across * down, 4, [&](int begin, int end) {
        std::vector<float> values, row((size_t)kBlock << shift);
        for (int i = begin; i < end; ++i) {
            const int left = (i % across) * kBlock, top = (i / across) * kBlock, right = std::min(w, left + kBlock), bottom = std::min(h, top + kBlock);
            const RECT box{std::max(0, left - margin), std::max(0, top - margin), std::min(w, right + margin), std::min(h, bottom + margin)};
            values.clear();
            size_t inside = 0;
            for (LONG y = box.top; y < box.bottom; ++y)
                for (LONG x = box.left; x < box.right; ++x) inside += side[(size_t)y * w + x], values.push_back(side[(size_t)y * w + x]);
            if (!inside) continue;
            const int x0 = left << shift, x1 = std::min(guide.width(), right << shift), y0 = top << shift, y1 = std::min(guide.height(), bottom << shift);
            if (inside == values.size()) {
                for (int y = y0; y < y1; ++y) {
                    const uint8_t *p = guide.levels[0].Row(y);
                    for (int x = x0; x < x1; ++x) mask->bytes[(size_t)y * guide.width() + x] = p[(size_t)x * 4 + 3] >= kSeen ? 255 : 0;
                }
                continue;
            }
            const Fitted fitted(guide, shift, box, values, radius, 2e-4f);
            for (int y = y0; y < y1; ++y) {
                fitted.Row(x0, y, x1 - x0, row.data());
                for (int x = x0; x < x1; ++x) mask->bytes[(size_t)y * guide.width() + x] = (uint8_t)(row[(size_t)(x - x0)] * 255 + 0.5f);
            }
        }
    });
}

// The sides of a level's cells in a mask: that which most of a cell is on.
std::vector<uint8_t> SidesOf(const Guide &guide, int shift, const scenedraft::Pixels &mask) {
    const Guide::Level &level = guide.levels[(size_t)shift];
    std::vector<uint8_t> side((size_t)level.width * level.height);
    const int cell = 1 << shift;
    for (int y = 0; y < level.height; ++y)
        for (int x = 0; x < level.width; ++x) {
            int sum = 0, count = 0;
            for (int py = y * cell; py < std::min(mask.height, (y + 1) * cell); ++py)
                for (int px = x * cell; px < std::min(mask.width, (x + 1) * cell); ++px) sum += mask.bytes[(size_t)py * mask.width + px], ++count;
            side[(size_t)y * level.width + x] = sum * 2 > count * 255;
        }
    return side;
}

// The cells in `changed` put on the one side or the other of a mask, whose cells were on the sides `before`, and which
// stays as it is away from them: what is
// added to it or taken from it is the difference between the sides brought to the pixels before and after.
void Change(const Guide &guide, int shift, const std::vector<uint8_t> &before, const std::vector<uint8_t> &changed, bool in, int radius, scenedraft::Pixels *mask, int threads) {
    const Guide::Level &level = guide.levels[(size_t)shift];
    const int w = level.width, h = level.height;
    constexpr int kBlock = 48;
    const int margin = 2 * radius + 2, across = (w + kBlock - 1) / kBlock, down = (h + kBlock - 1) / kBlock;
    Share(threads, across * down, 4, [&](int begin, int end) {
        std::vector<float> from, to, row((size_t)kBlock << shift), other((size_t)kBlock << shift);
        for (int i = begin; i < end; ++i) {
            const int left = (i % across) * kBlock, top = (i / across) * kBlock, right = std::min(w, left + kBlock), bottom = std::min(h, top + kBlock);
            const RECT box{std::max(0, left - margin), std::max(0, top - margin), std::min(w, right + margin), std::min(h, bottom + margin)};
            from.clear();
            to.clear();
            for (LONG y = box.top; y < box.bottom; ++y)
                for (LONG x = box.left; x < box.right; ++x) {
                    const size_t at = (size_t)y * w + x;
                    from.push_back(before[at]);
                    to.push_back(changed[at] ? (float)in : (float)before[at]);
                }
            if (from == to) continue;
            const Fitted was(guide, shift, box, from, radius, 2e-4f), is(guide, shift, box, to, radius, 2e-4f);
            const int x0 = left << shift, x1 = std::min(guide.width(), right << shift), y0 = top << shift, y1 = std::min(guide.height(), bottom << shift);
            for (int y = y0; y < y1; ++y) {
                was.Row(x0, y, x1 - x0, other.data());
                is.Row(x0, y, x1 - x0, row.data());
                for (int x = x0; x < x1; ++x) {
                    uint8_t &v = mask->bytes[(size_t)y * guide.width() + x];
                    const float a = other[(size_t)(x - x0)], b = row[(size_t)(x - x0)];
                    if (a == b) continue;
                    // By as much as there is: what is wholly taken away leaves nothing, what is wholly added no gap.
                    const float now = b < a ? (float)v * b / a : 255 - (255 - (float)v) * (1 - b) / (1 - a);
                    v = (uint8_t)std::clamp((int)std::lround(now), 0, 255);
                }
            }
        }
    });
}

// What the clicks say about a level's cells.
struct Said {
    enum : uint8_t { kOpen, kOut, kIn };
    std::vector<uint8_t> known;
    std::vector<int> clicked[2], centres[2];
    bool boxed = false;
    // How near each cell is to the sides, from -1, surely outside, to 1: along the colours, by the
    // steepest step on the way there, and as the crow flies.
    std::vector<float> along, smooth, straight;
    std::vector<int> cells;         // those that are seen
    std::vector<int> open, which;   // of these, those nothing was said about, and each one's number

    // With `border`, part of the picture's border is taken to be outside even where clicks say what is; with
    // `reached`, not what lies on it and is one with what was clicked on.
    Said(const Cells &c, double cell, const Picks &picks, bool border, bool reached) {
        const int w = c.w, h = c.h;
        const size_t n = (size_t)w * h;
        known.assign(n, kOpen);
        which.assign(n, -1);
        boxed = !Empty(picks.box);
        if (boxed)
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const double px = (x + 0.5) * cell, py = (y + 0.5) * cell;
                    if (px < picks.box.left || px >= picks.box.right || py < picks.box.top || py >= picks.box.bottom) known[(size_t)y * w + x] = kOut;
                }
        std::vector<float> away[2] = {std::vector<float>(n, kFar), std::vector<float>(n, kFar)};
        std::vector<std::pair<int, int>> places[2];
        for (const Click &click : picks.clicks) {
            if (!std::isfinite(click.x) || !std::isfinite(click.y)) continue;
            const int cx = (int)std::clamp(click.x / cell, 0.0, w - 1.0), cy = (int)std::clamp(click.y / cell, 0.0, h - 1.0);
            if (c.part && !c.seen[(size_t)cy * w + cx]) continue;
            places[click.inside].push_back({cx, cy});
            centres[click.inside].push_back(cy * w + cx);
            for (int y = std::max(0, cy - 1); y <= std::min(h - 1, cy + 1); ++y)
                for (int x = std::max(0, cx - 1); x <= std::min(w - 1, cx + 1); ++x) {
                    const size_t at = (size_t)y * w + x;
                    if ((x != cx && y != cy) || !c.seen[at]) continue;
                    known[at] = click.inside ? kIn : kOut;
                    away[click.inside][at] = 0;
                    away[!click.inside][at] = kFar;
                    clicked[click.inside].push_back((int)at);
                }
        }
        for (size_t i = 0; i < n; ++i) {
            if (known[i] == kOut) away[0][i] = 0;
            if (!c.seen[i]) continue;
            cells.push_back((int)i);
            if (known[i] == kOpen) which[i] = (int)open.size(), open.push_back((int)i);
        }
        std::vector<float> steep[2] = {away[0], away[1]};
        if (!clicked[1].empty()) Spread(c, false, &away[1]);
        if ((clicked[0].empty() && !boxed) || border) {
            // The half of the border that is the farthest is outside.
            std::vector<int> rim;
            for (int i : cells)
                if (i % w == 0 || i % w == w - 1 || i / w == 0 || i / w == h - 1) rim.push_back(i);
            if (rim.empty() && !border)  // of a part that does not reach it, the part's own
                for (int i : cells)
                    if (!c.seen[(size_t)i - 1] || !c.seen[(size_t)i + 1] || !c.seen[(size_t)i - w] || !c.seen[(size_t)i + w]) rim.push_back(i);
            std::sort(rim.begin(), rim.end(), [&](int a, int b) { return away[1][(size_t)a] != away[1][(size_t)b] ? away[1][(size_t)a] > away[1][(size_t)b] : a < b; });
            rim.resize(rim.size() / 2);
            if (reached && !rim.empty()) {
                // But for what the click reaches without a step in the colours: a sky may be most of the border.
                Spread(c, true, &steep[1]);
                float most = 0;
                for (int i : rim) most = std::max(most, steep[1][(size_t)i]);
                rim.erase(std::remove_if(rim.begin(), rim.end(), [&](int i) { return steep[1][(size_t)i] < 0.2f * most; }), rim.end());
            }
            for (int i : rim) away[0][(size_t)i] = steep[0][(size_t)i] = 0;
        }
        Spread(c, false, &away[0]);
        Spread(c, true, &steep[0]);
        Spread(c, true, &steep[1]);
        along.assign(n, 0);
        smooth.assign(n, 0);
        straight.assign(n, 0);
        const auto between = [](float out, float in) { return out == in ? 0.0f : out == kFar ? 1.0f : in == kFar ? -1.0f : (out - in) / (out + in + 1e-3f); };
        const auto nearest = [](const std::vector<std::pair<int, int>> &of, int x, int y) {
            float best = kFar;
            for (const auto &[px, py] : of) best = std::min(best, std::sqrt((float)((px - x) * (px - x) + (py - y) * (py - y))));
            return best;
        };
        for (size_t i = 0; i < n; ++i) {
            if (known[i] != kOpen) {
                along[i] = smooth[i] = straight[i] = known[i] == kIn ? 1.0f : -1.0f;
                continue;
            }
            if (clicked[1].empty()) {
                along[i] = smooth[i] = straight[i] = 0.3f;  // all in the box begins as inside
                continue;
            }
            along[i] = between(away[0][i], away[1][i]);
            smooth[i] = between(steep[0][i], steep[1][i]);
            const int x = (int)(i % w), y = (int)(i / w);
            const float in = nearest(places[1], x, y);
            const float out = nearest(places[0], x, y);
            straight[i] = out == kFar ? along[i] : between(out, in);
        }
    }
};

// One way of reading the clicks.
struct Reading {
    float along, smooth, straight;  // how much each kind of nearness counts
    int whole;        // the side that is of one kind, as a sky is, the other being all that is not like it; -1 for neither
    bool box = false;  // all in the box is as likely as not, but for what is like its surroundings
};
constexpr Reading kReadings[] = {{1, 0, 1, -1}, {1, 0, 1, 0}, {1, 0, 1, 1}, {0, 1, 0, -1}, {0, 1, 0, 0}, {0, 1, 0, 1}, {0, 1, 1, -1}, {0, 1, 1, 0}, {0, 1, 0, -1, true}, {1, 0, 0, -1, true}};

// How much of the cells' nearer surroundings a clicked cell's side hangs together over, up to 1.
float Around(const Cells &c, int from, const std::vector<uint8_t> &side) {
    const int most = std::max(16, (int)(side.size() / (c.part ? 4000 : 400)));
    std::vector<int> open{from};
    std::vector<uint8_t> met(side.size());
    met[(size_t)from] = 1;
    for (size_t next = 0; next < open.size() && (int)open.size() < most; ++next) {
        const int at = open[next], x = at % c.w, y = at / c.w;
        for (int way = 0; way < 4; ++way) {
            const int px = x + Flow::kX[way], py = y + Flow::kY[way], p = py * c.w + px;
            if (px < 0 || px >= c.w || py < 0 || py >= c.h || met[(size_t)p] || !c.seen[(size_t)p] || side[(size_t)p] != side[(size_t)from]) continue;
            met[(size_t)p] = 1;
            open.push_back(p);
        }
    }
    return std::min(1.0f, (float)open.size() / (float)most);
}

// The division one reading leads to, and how good a one it is: one whose edge lies where the picture has one, and
// whose sides share few colours.
float Read(const Cells &c, const Said &said, const Reading &r, std::vector<uint8_t> *side) {
    const size_t n = said.known.size();
    side->assign(n, 0);
    for (size_t i = 0; i < n; ++i) (*side)[i] = said.known[i] == Said::kIn;
    std::vector<float> nearness(n), prefer(said.open.size());
    const float total = r.along + r.smooth + r.straight + (r.box ? 1 : 0);
    for (size_t i = 0; i < n; ++i)
        nearness[i] = said.known[i] != Said::kOpen ? (said.known[i] == Said::kIn ? 1.0f : -1.0f) : ((r.box ? 0.3f : 0) + r.along * said.along[i] + r.smooth * said.smooth[i] + r.straight * said.straight[i]) / total;
    float shared = 1;
    for (int round = 0; round < 4; ++round) {
        Colors colors[2];
        for (int at : said.cells) {
            const size_t i = (size_t)at;
            const float nearer = nearness[i];
            if (!round && r.whole >= 0) {
                const float like = r.whole ? nearer : -nearer;
                if (like > 0.4f) colors[r.whole].Add(c.colors[i], like);
                else colors[!r.whole].Add(c.colors[i], 1);
                continue;
            }
            const bool in = round ? (*side)[i] != 0 : r.box ? said.known[i] != Said::kOut : nearer > 0;
            colors[in].Add(c.colors[i], round || r.box ? 1 : nearer * nearer);
        }
        colors[0].Settle();
        colors[1].Settle();
        shared = colors[0].Shared(colors[1]);
        if (round == 3) break;
        for (size_t k = 0; k < said.open.size(); ++k) {
            const size_t i = (size_t)said.open[k];
            constexpr float kLeast = 2e-5f;
            const float odds = std::log((colors[1].Of(c.colors[i]) + kLeast) / (colors[0].Of(c.colors[i]) + kLeast));
            prefer[k] = std::clamp(odds, -4.0f, 4.0f) + 2 * nearness[i];
        }
        Divided(c, said.which, said.open, prefer, 12, side);
    }
    if (!said.clicked[1].empty()) Keep(c.w, c.h, said.clicked[1], side);
    double clear = 0;
    size_t edge = 0, inside = 0;
    for (int at : said.cells) {
        const size_t i = (size_t)at;
        inside += (*side)[i];
        for (const int step : {1, c.w}) {
            const size_t p = i + (size_t)step;
            if ((step == 1 && at % c.w == c.w - 1) || p >= n || !c.seen[p] || (*side)[p] == (*side)[i]) continue;
            // The box's own side is no edge of the division.
            if (said.known[i] != said.known[p] && said.boxed && !c.part) continue;
            clear += 1 - std::exp(-Apart2(c.colors[i], c.colors[p]) / (c.busy[i] + c.busy[p]));
            ++edge;
        }
    }
    // A click that is left as a dot of its own was not understood.
    float enough = 1;
    for (int s = 0; s < 2; ++s)
        for (int at : said.centres[s]) enough = std::min(enough, Around(c, at, *side));
    const double share = (double)inside / std::max<size_t>(1, said.cells.size()), least = c.part ? 0.001 : 0.01;
    enough *= (float)std::min({1.0, share / least, (1 - share) / least});
    return enough * ((edge ? (float)(clear / (double)edge) : 0) + 1 - shared);
}

// What the picks mean, as the sides of the cells of level `at`. With `on`, among what is on the side `from` of it only.
std::vector<uint8_t> Found(const Guide &guide, const Picks &picks, const scenedraft::Pixels *on, uint8_t from, int *at, int threads) {
    const bool beside = on && std::any_of(on->bytes.begin(), on->bytes.end(), [&](uint8_t v) { return v != (from ? 255 : 0); });
    const auto cellsOf = [&](int shift) {
        Cells c(guide.levels[(size_t)shift], threads);
        if (beside) c.Only(SidesOf(guide, shift, *on), from);
        return c;
    };
    int &shift = *at;
    const auto side = [&](int shift) { return std::max(guide.levels[(size_t)shift].width, guide.levels[(size_t)shift].height); };
    shift = 0;
    while (side(shift) > 400 && shift + 1 < (int)guide.levels.size()) ++shift;
    std::vector<uint8_t> best;
    {
        const Cells c = cellsOf(shift);
        std::vector<Said> all;
        all.emplace_back(c, 1 << shift, picks, beside && !from, on && from);
        if (all[0].clicked[1].empty() && !all[0].boxed) return {};
        // Beside an area, what is clicked on may be small and would be taken for the large thing it lies on: it is also
        // looked for close to the click.
        if (beside)
            for (const double part : {0.25, 0.12, 0.045}) {
                Picks close = picks;
                const Click &click = picks.clicks.back();
                const double r = part * std::max(guide.width(), guide.height());
                close.box = {(LONG)std::max(0.0, click.x - r), (LONG)std::max(0.0, click.y - r), (LONG)(click.x + r), (LONG)(click.y + r)};
                all.emplace_back(c, 1 << shift, close, false, false);
            }
        constexpr int kAll = (int)std::size(kReadings);
        int count = 0;
        while (count < kAll && ((all[0].boxed && !beside) || !kReadings[count].box)) ++count;
        std::vector<std::vector<uint8_t>> sides((size_t)count * all.size());
        std::vector<float> good(sides.size());
        // Some take much longer than others: whoever is done takes the next.
        std::atomic<int> next{0};
        Share(threads, (int)sides.size(), 1, [&](int, int) {
            for (int i; (i = next++) < (int)sides.size();) good[(size_t)i] = Read(c, all[(size_t)(i / count)], kReadings[i % count], &sides[(size_t)i]);
        });
        // Of several good ones, that which most of the others come close to.
        std::vector<float> liked(sides.size());
        for (size_t i = 0; i < sides.size(); ++i) {
            float close = 0;
            for (size_t j = i / count * count, end = j + count; j < end; ++j) {
                size_t both = 0, either = 0;
                for (size_t k = 0; k < sides[i].size(); ++k) both += sides[i][k] & sides[j][k], either += sides[i][k] | sides[j][k];
                close += (either ? (float)both / (float)either : 1) / (float)count;
            }
            liked[i] = good[i] + 0.7f * close;
        }
        // Between the large and the small, which are never close, the better one; when in doubt the small one, which is
        // the lesser mistake. Of an area made already, the more a click would take away the surer it has to be.
        const auto taken = [&](size_t i) { return from ? (float)std::count(sides[i].begin(), sides[i].end(), (uint8_t)1) / (float)std::max<size_t>(1, all[0].cells.size()) : 0.0f; };
        size_t chosen = 0;
        for (size_t k = 0; k < all.size(); ++k) {
            const auto set = liked.begin() + (ptrdiff_t)(k * count);
            const size_t first = (size_t)(std::max_element(set, set + count) - liked.begin());
            if (!k || good[first] + 0.1f > good[chosen] - 0.7f * (taken(chosen) - taken(first))) chosen = first;
        }
        const Said &said = all[chosen / count];
        best = std::move(sides[chosen]);
        // Holes and islands of a few cells are noise,
        scenedraft::Pixels rough{scenedraft::Format::Mask, c.w, c.h, best};
        for (uint8_t &v : rough.bytes) v = v ? 255 : 0;
        // but for those that were clicked on.
        if (said.clicked[1].empty()) RemoveSpecks(&rough, best.size() / 8000 + 2);
        FillHoles(&rough, best.size() / 8000 + 2);
        const auto filled = [&](int at) { return rough.bytes[(size_t)at] != 0; };
        if (std::none_of(said.clicked[0].begin(), said.clicked[0].end(), filled))
            for (size_t i = 0; i < best.size(); ++i) best[i] = rough.bytes[i] != 0;
    }
    while (shift > 0 && side(shift) < 1400) {
        const int width = guide.levels[(size_t)shift].width;
        best = Finer(best, width, guide.levels[(size_t)--shift]);
        const Cells c = cellsOf(shift);
        for (size_t i = 0; on && i < best.size(); ++i) best[i] = best[i] && c.seen[i];
        Recut(c, 4, picks.clicks, 1 << shift, &best, threads);
    }
    return best;
}

// Small pieces of the side `from` that what changed sides cut off go with it, as an eye does with the face round it:
// those that touch it and hold no click. A piece of the outside must be closed in, not lie on the border.
void TakeAlong(int w, int h, double cell, const std::vector<Click> &clicks, const std::vector<uint8_t> &before, uint8_t from, std::vector<uint8_t> *changed) {
    const size_t most = before.size() * 3 / 1000;
    std::vector<uint8_t> met(before.size()), held(before.size());
    for (const Click &c : clicks)
        if (!c.inside && std::isfinite(c.x) && std::isfinite(c.y)) held[(size_t)std::clamp(c.y / cell, 0.0, h - 1.0) * w + (size_t)std::clamp(c.x / cell, 0.0, w - 1.0)] = 1;
    std::vector<int> piece;
    for (int first = 0; first < w * h; ++first) {
        if (met[(size_t)first] || before[(size_t)first] != from || (*changed)[(size_t)first]) continue;
        piece.assign(1, first);
        met[(size_t)first] = 1;
        bool touches = false, stays = false;
        for (size_t next = 0; next < piece.size(); ++next) {
            const int at = piece[next], x = at % w, y = at / w;
            stays |= held[(size_t)at] || (!from && (!x || !y || x == w - 1 || y == h - 1));
            for (int way = 0; way < 4; ++way) {
                const int px = x + Flow::kX[way], py = y + Flow::kY[way], p = py * w + px;
                if (px < 0 || px >= w || py < 0 || py >= h) continue;
                touches |= (*changed)[(size_t)p] == 1;
                if (met[(size_t)p] || before[(size_t)p] != from || (*changed)[(size_t)p]) continue;
                met[(size_t)p] = 1;
                piece.push_back(p);
            }
        }
        if (touches && !stays && piece.size() <= most)
            for (int at : piece) (*changed)[(size_t)at] = 2;
    }
}

}  // namespace

bool Pick(const Guide &guide, const Picks &picks, scenedraft::Pixels *mask, int threads) {
    if (!mask) return false;
    int shift = 0;
    const std::vector<uint8_t> found = Found(guide, picks, nullptr, 0, &shift, threads);
    if (found.empty()) return false;
    ToPixels(guide, shift, found, 2, mask, threads);
    return true;
}

bool PickMore(const Guide &guide, const std::vector<Click> &clicks, scenedraft::Pixels *mask, int threads) {
    if (!IsMask(mask) || mask->width != guide.width() || mask->height != guide.height() || clicks.empty()) return false;
    const Click &last = clicks.back();
    if (!std::isfinite(last.x) || !std::isfinite(last.y)) return false;
    if (!last.inside && std::all_of(mask->bytes.begin(), mask->bytes.end(), [](uint8_t v) { return v == 0; })) std::fill(mask->bytes.begin(), mask->bytes.end(), (uint8_t)255);
    // What is to change sides is picked among what is on the other side: the last click is in it, those before are not.
    Picks picks;
    for (size_t i = 0; i + 1 < clicks.size(); ++i)
        if (clicks[i].inside != last.inside) picks.clicks.push_back({clicks[i].x, clicks[i].y, false});
    picks.clicks.push_back({last.x, last.y, true});
    int shift = 0;
    const uint8_t from = last.inside ? 0 : 1;
    std::vector<uint8_t> changed = Found(guide, picks, mask, from, &shift, threads);
    if (changed.empty()) return true;
    const std::vector<uint8_t> before = SidesOf(guide, shift, *mask);
    TakeAlong(guide.levels[(size_t)shift].width, guide.levels[(size_t)shift].height, 1 << shift, picks.clicks, before, from, &changed);
    Change(guide, shift, before, changed, last.inside, 2, mask, threads);
    return true;
}

bool Refine(const Guide &guide, double reach, scenedraft::Pixels *mask, int threads) {
    if (!IsMask(mask) || mask->width != guide.width() || mask->height != guide.height() || !(reach > 0)) return false;
    int shift = 0;
    while (reach / (1 << shift) > 12 && shift + 1 < (int)guide.levels.size()) ++shift;
    const int cell = 1 << shift;
    std::vector<uint8_t> side = SidesOf(guide, shift, *mask);
    Recut(Cells(guide.levels[(size_t)shift], threads), std::max(2, (int)std::lround(std::min(reach, 4096.0) / cell)), {}, cell, &side, threads);
    ToPixels(guide, shift, side, 2, mask, threads);
    return true;
}

}  // namespace animelogon::paint
