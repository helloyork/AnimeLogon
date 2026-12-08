// The brush (animelogon/paint.h).
//
// A stroke is no row of dabs. Every pixel remembers the most the brush ever covered it with, worked out from
// its distance to the way between two points, and the mask is what it was before the stroke taken that far
// towards all or nothing. Covering a pixel again changes nothing, so there are no beads where pieces of the
// way meet, and a stroke that crosses itself is even.
#include <array>
#include <cstring>
#include <optional>

#include "paint_internal.h"

namespace animelogon::paint {
namespace {

constexpr int kTile = 64;
constexpr int kWhole = 65535;

struct Tile {
    uint16_t cover[kTile * kTile] = {};
    uint8_t before[kTile * kTile];
    uint16_t least = 0;  // what every pixel of it has at least
    // With a keeper, what the brush would have covered without one.
    std::unique_ptr<std::array<uint16_t, kTile * kTile>> reach;
};

// The brush at a place on its way.
struct Place {
    double x = 0, y = 0, pressure = 1;
};
Place Between(const Place &a, const Place &b, double t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.pressure + (b.pressure - a.pressure) * t};
}
double Length(const Place &a, const Place &b) { return std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)); }

// A brush at one place: covers fully up to `full` from its middle and nothing from `full + fall` on.
struct Disc {
    float x, y, outer, fall, strength;
};

// How much two discs and everything between them cover a row of pixels; the larger of that and `out` stays.
void Cover(const Disc &a, const Disc &b, float soft, float left, float y, int count, float *out) {
    const float dx = b.x - a.x, dy = b.y - a.y, length2 = dx * dx + dy * dy, inverse = length2 > 0 ? 1.0f / length2 : 0.0f;
    const auto at = [&](auto where) {
        for (int i = 0; i < count; ++i) {
            const float px = left + (float)i - a.x, py = y - a.y;
            const float t = where(px, py);
            const float ex = px - dx * t, ey = py - dy * t;
            const float outer = a.outer + (b.outer - a.outer) * t, fall = a.fall + (b.fall - a.fall) * t;
            float v = (outer - std::sqrt(ex * ex + ey * ey)) / fall;
            v = v > 0.0f ? v : 0.0f;
            v = v < 1.0f ? v : 1.0f;
            v = (v + soft * (Smooth(v) - v)) * (a.strength + (b.strength - a.strength) * t);
            out[i] = out[i] > v ? out[i] : v;
        }
    };
    at([&](float px, float py) {
        float t = (px * dx + py * dy) * inverse;
        t = t > 0.0f ? t : 0.0f;
        return t < 1.0f ? t : 1.0f;
    });
    // Where the brush changes its size on the way, the widest place for a pixel need not be the nearest.
    if (a.outer != b.outer || a.strength != b.strength) {
        at([](float, float) { return 0.0f; });
        at([](float, float) { return 1.0f; });
    }
}

}  // namespace

struct Stroke::State {
    scenedraft::Pixels *mask = nullptr;
    Brush brush;
    GuideRef guide;
    std::optional<Keeper> keeper;
    int across = 0, down = 0;
    std::vector<std::unique_ptr<Tile>> tiles;
    RECT touched{};

    int points = 0;
    bool ended = false;
    Place last;   // the newest point
    Place pen;    // how far the curve has come
    Place drawn;  // how far it has been painted
    double gone = 0;  // with a keeper, the way since the last step

    // The way is painted in pieces of at least this length: shorter ones change no pixel one could see.
    double Least() const { return std::max(0.25, brush.radius / 64); }
    // With a keeper, in steps of exactly this length, each with a region of its own.
    double Step() const { return std::max(1.0, brush.radius / 6); }

    Disc DiscAt(const Place &p) const {
        const double size = 1 + brush.pressureSize * (p.pressure - 1), strength = 1 + brush.pressureStrength * (p.pressure - 1);
        const double r = brush.radius * size;
        // A hard rim is one pixel wide, half of it outside.
        const double fall = std::max(1.0, r * brush.softness), outer = std::max(r, r - r * brush.softness / 2 + fall / 2);
        return {(float)p.x, (float)p.y, (float)outer, (float)fall, (float)(strength * std::min(1.0, 2 * r))};
    }

    // The brush moved from `from` to `to`, within `region` where there is one.
    RECT Paint(const Place &from, const Place &to, const Fitted *region) {
        const Disc a = DiscAt(from), b = DiscAt(to);
        const float reach = std::max(a.outer, b.outer);
        const int left = std::max(0, (int)std::floor(std::min(a.x, b.x) - reach)), top = std::max(0, (int)std::floor(std::min(a.y, b.y) - reach));
        const int right = std::min(mask->width, (int)std::ceil(std::max(a.x, b.x) + reach)), bottom = std::min(mask->height, (int)std::ceil(std::max(a.y, b.y) + reach));
        if (left >= right || top >= bottom) return {};
        const int most = (int)(std::max(a.strength, b.strength) * kWhole + 0.5f);
        const float soft = (float)std::clamp(brush.radius * brush.softness - 1, 0.0, 1.0);
        const int firstX = left / kTile, lastX = (right - 1) / kTile, firstY = top / kTile, lastY = (bottom - 1) / kTile;
        const int wide = lastX - firstX + 1, count = wide * (lastY - firstY + 1);
        std::vector<RECT> changed((size_t)count);
        Share(kThreads, count, 64, [&](int begin, int end) {
            for (int i = begin; i < end; ++i) changed[(size_t)i] = PaintTile(a, b, soft, most, region, firstX + i % wide, firstY + i / wide);
        });
        RECT r{};
        for (const RECT &c : changed) r = Joined(r, c);
        return r;
    }

    RECT PaintTile(const Disc &a, const Disc &b, float soft, int most, const Fitted *region, int tx, int ty) {
        std::unique_ptr<Tile> &tile = tiles[(size_t)ty * across + tx];
        if (tile && tile->least >= most) return {};
        const int left = tx * kTile, top = ty * kTile, wide = std::min(kTile, mask->width - left), high = std::min(kTile, mask->height - top);
        // Whether the way comes near enough at all.
        const float mx = (float)left + kTile / 2 - a.x, my = (float)top + kTile / 2 - a.y, dx = b.x - a.x, dy = b.y - a.y, length2 = dx * dx + dy * dy;
        const float t = length2 > 0 ? std::clamp((mx * dx + my * dy) / length2, 0.0f, 1.0f) : 0.0f;
        const float ex = mx - dx * t, ey = my - dy * t, close = std::max(a.outer, b.outer) + kTile * 0.7072f;
        if (ex * ex + ey * ey >= close * close) return {};
        if (!tile) {
            tile = std::make_unique<Tile>();
            for (int y = 0; y < high; ++y) std::memcpy(tile->before + y * kTile, mask->bytes.data() + (size_t)(top + y) * mask->width + left, (size_t)wide);
        }
        RECT changed{};
        int least = kWhole;
        for (int y = 0; y < high; ++y) {
            float cover[kTile] = {}, allowed[kTile];
            Cover(a, b, soft, (float)left + 0.5f, (float)(top + y) + 0.5f, wide, cover);
            if (region) {
                if (!tile->reach) tile->reach = std::make_unique<std::array<uint16_t, kTile * kTile>>();
                for (int x = 0; x < wide; ++x) {
                    uint16_t &to = (*tile->reach)[(size_t)(y * kTile + x)];
                    to = std::max(to, (uint16_t)(cover[x] * kWhole + 0.5f));
                }
                region->Row(left, top + y, wide, allowed);
                for (int x = 0; x < wide; ++x) cover[x] *= allowed[x];
            }
            uint16_t *had = tile->cover + y * kTile;
            uint8_t *row = mask->bytes.data() + (size_t)(top + y) * mask->width + left;
            int begin = wide, end = 0;
            for (int x = 0; x < wide; ++x) {
                const int now = (int)(cover[x] * kWhole + 0.5f);
                if (now > had[x]) {
                    had[x] = (uint16_t)now;
                    const uint8_t v = Painted(tile->before[y * kTile + x], now);
                    if (v != row[x]) {
                        row[x] = v;
                        begin = std::min(begin, x);
                        end = x + 1;
                    }
                }
                least = std::min<int>(least, had[x]);
            }
            if (begin < end) changed = Joined(changed, {left + begin, top + y, left + end, top + y + 1});
        }
        tile->least = (uint16_t)least;
        return changed;
    }

    // The mask's value where it was `before` and the brush covers `cover` of it.
    uint8_t Painted(int64_t before, int64_t cover) const {
        const int64_t k = (cover * (int64_t)(brush.strength * kWhole + 0.5) + kWhole / 2) / kWhole;
        return (uint8_t)((before * (kWhole - k) + (brush.erase ? 0 : 255) * k + kWhole / 2) / kWhole);
    }

    // Small holes in what a stroke that keeps to edges covered, bubbles, sparks, an eye, are closed at its end: those
    // it went all round, which the brush itself would have covered. A gap that leads out between strands is none, and
    // a long one between two that meet again is only where it is very small.
    RECT Close() {
        const double round = 0.5 * brush.radius * brush.radius, any = 0.04 * brush.radius * brush.radius;
        int left = across, top = down, right = 0, bottom = 0;
        for (int ty = 0; ty < down; ++ty)
            for (int tx = 0; tx < across; ++tx)
                if (tiles[(size_t)ty * across + tx]) left = std::min(left, tx), right = std::max(right, tx + 1), top = std::min(top, ty), bottom = std::max(bottom, ty + 1);
        if (left >= right) return {};
        const int x0 = left * kTile, y0 = top * kTile, w = std::min(mask->width, right * kTile) - x0, h = std::min(mask->height, bottom * kTile) - y0;
        enum : uint8_t { kCovered, kMissed, kOutside };
        std::vector<uint8_t> state((size_t)w * h, kOutside);
        const auto at = [&](int x, int y) { return tiles[(size_t)((y0 + y) / kTile) * across + (x0 + x) / kTile].get(); };
        const auto in = [&](int x, int y) { return (size_t)((y0 + y) % kTile * kTile + (x0 + x) % kTile); };
        for (int y = 0; y < h; ++y) {
            const uint8_t *seen = guide->levels[0].Row(y0 + y) + (size_t)x0 * 4;
            for (int x = 0; x < w; ++x) {
                const Tile *tile = at(x, y);
                if (!tile || !tile->reach || seen[(size_t)x * 4 + 3] < kSeen) continue;
                const int reach = (*tile->reach)[in(x, y)];
                if (reach && tile->cover[in(x, y)] >= reach - reach / 10) state[(size_t)y * w + x] = kCovered;
                else if (reach >= kWhole / 2) state[(size_t)y * w + x] = kMissed;
            }
        }
        RECT changed{};
        std::vector<int> hole;
        for (int from = 0; from < w * h; ++from) {
            if (state[(size_t)from] != kMissed) continue;
            hole.assign(1, from);
            state[(size_t)from] = kCovered;
            bool open = false;
            RECT box{};
            for (size_t next = 0; next < hole.size(); ++next) {
                const int x = hole[next] % w, y = hole[next] / w;
                box = Joined(box, {x, y, x + 1, y + 1});
                const int beside[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
                for (const auto &b : beside) {
                    const bool within = b[0] >= 0 && b[0] < w && b[1] >= 0 && b[1] < h;
                    uint8_t *s = within ? &state[(size_t)b[1] * w + b[0]] : nullptr;
                    if (!s || *s == kOutside) open = true;
                    else if (*s == kMissed) *s = kCovered, hole.push_back(b[1] * w + b[0]);
                }
            }
            const double length = std::max(box.right - box.left, box.bottom - box.top);
            if (open || (double)hole.size() > ((double)hole.size() > 0.4 * length * length ? round : any)) continue;
            for (int i : hole) {
                const int x = i % w, y = i / w;
                Tile *tile = at(x, y);
                tile->cover[in(x, y)] = (*tile->reach)[in(x, y)];
                uint8_t &to = mask->bytes[(size_t)(y0 + y) * mask->width + x0 + x];
                const uint8_t v = Painted(tile->before[in(x, y)], tile->cover[in(x, y)]);
                if (v != to) changed = Joined(changed, {x0 + x, y0 + y, x0 + x + 1, y0 + y + 1});
                to = v;
            }
        }
        return changed;
    }

    // One step of a stroke that keeps to edges.
    RECT Keep(const Place &to) {
        const Fitted region = keeper->Step(to.x, to.y);
        const RECT r = Paint(drawn, to, &region);
        drawn = to;
        return r;
    }

    // Along the straight piece from the pen to `to`.
    RECT Go(const Place &to) {
        RECT r{};
        if (keeper) {
            const double length = Length(pen, to);
            double at = Step() - gone;
            for (; at <= length; at += Step()) r = Joined(r, Keep(Between(pen, to, at / length)));
            gone = length - (at - Step());
        } else if (Length(drawn, to) >= Least() || std::abs(to.pressure - drawn.pressure) >= 1.0 / 64) {
            r = Paint(drawn, to, nullptr);
            drawn = to;
        }
        pen = to;
        return r;
    }
    // Along the curve from the pen to `to` that sets out towards `by`.
    RECT Curve(const Place &by, const Place &to) {
        const Place from = pen;
        const double bend = std::sqrt(std::pow(from.x - 2 * by.x + to.x, 2) + std::pow(from.y - 2 * by.y + to.y, 2)) / 4;
        // In as many straight pieces as keep within a tenth of a pixel of it.
        const int pieces = (int)std::clamp(std::ceil(std::sqrt(bend / 0.1)), 1.0, 64.0);
        RECT r{};
        for (int i = 1; i <= pieces; ++i) {
            const double t = (double)i / pieces;
            r = Joined(r, Go(i == pieces ? to : Between(Between(from, by, t), Between(by, to, t), t)));
        }
        return r;
    }

    RECT Add(const Point &p) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.pressure)) return {};
        // A point far outside would only make the way there long.
        const double most = 4.0 * scenedraft::kMaxSide;
        const Place at{std::clamp(p.x, -most, most), std::clamp(p.y, -most, most), std::clamp(p.pressure, 0.0, 1.0)};
        RECT r{};
        if (!points++) {
            pen = drawn = at;
            r = keeper ? Keep(at) : Paint(at, at, nullptr);
        } else {
            // From the middle between two points to the middle between the next two, bent towards the one
            // they share.
            r = Curve(last, Between(last, at, 0.5));
        }
        last = at;
        return r;
    }

    RECT End() {
        if (!points) return {};
        RECT r = Go(last);
        if (keeper ? gone > 0 : (drawn.x != last.x || drawn.y != last.y || drawn.pressure != last.pressure))
            r = Joined(r, keeper ? Keep(last) : Paint(drawn, last, nullptr));
        if (keeper) r = Joined(r, Close());
        return r;
    }
};

Stroke::Stroke(scenedraft::Pixels *mask, const Brush &brush, GuideRef guide) : s_(std::make_unique<State>()) {
    if (!IsMask(mask)) return;
    const auto within = [](double v, double least, double most, double otherwise) { return std::isfinite(v) ? std::clamp(v, least, most) : otherwise; };
    State &s = *s_;
    s.mask = mask;
    s.brush.radius = within(brush.radius, 0.5, 2048, 1);
    s.brush.softness = within(brush.softness, 0, 1, 0);
    s.brush.strength = within(brush.strength, 0, 1, 1);
    s.brush.erase = brush.erase;
    s.brush.keep = within(brush.keep, 0, 1, 0);
    s.brush.pressureSize = within(brush.pressureSize, 0, 1, 0);
    s.brush.pressureStrength = within(brush.pressureStrength, 0, 1, 0);
    if (s.brush.keep > 0 && guide && guide->width() == mask->width && guide->height() == mask->height) {
        s.keeper.emplace(guide, s.brush.keep, s.brush.radius);
        s.guide = std::move(guide);
    }
    s.across = (mask->width + kTile - 1) / kTile;
    s.down = (mask->height + kTile - 1) / kTile;
    s.tiles.resize((size_t)s.across * s.down);
}
Stroke::~Stroke() = default;

RECT Stroke::Add(const Point *points, size_t count) {
    RECT r{};
    if (!s_->mask || s_->ended) return r;
    for (size_t i = 0; i < count; ++i) r = Joined(r, s_->Add(points[i]));
    s_->touched = Joined(s_->touched, r);
    return r;
}

RECT Stroke::End() {
    if (!s_->mask || s_->ended) return {};
    const RECT r = s_->End();
    s_->ended = true;
    s_->touched = Joined(s_->touched, r);
    return r;
}

RECT Stroke::Touched() const { return s_->touched; }

Patch Stroke::Before() const {
    if (Empty(s_->touched)) return {};
    const RECT &a = s_->touched;
    Patch p = Copy(*s_->mask, a);
    const size_t wide = (size_t)(a.right - a.left);
    for (LONG y = a.top; y < a.bottom; ++y)
        for (LONG x = a.left; x < a.right;) {
            const LONG next = std::min(a.right, (x / kTile + 1) * kTile);
            if (const auto &tile = s_->tiles[(size_t)(y / kTile) * s_->across + x / kTile])
                std::memcpy(p.bytes.data() + (size_t)(y - a.top) * wide + (x - a.left), tile->before + (y % kTile) * kTile + x % kTile, (size_t)(next - x));
            x = next;
        }
    return p;
}

}  // namespace animelogon::paint
