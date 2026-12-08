// Keeping to the picture's edges (animelogon/paint.h): what of the picture a brush may paint, and how a
// region found on coarse cells is brought to the pixels.
#include <array>
#include <limits>

#include "paint_internal.h"

namespace animelogon::paint {
namespace {

// Sums over any rectangle of cells, of `kChannels` values a cell.
template <int kChannels>
class Sums {
public:
    Sums(int w, int h) : w_(w), at_((size_t)(w + 1) * (h + 1)) {}
    // Row by row, from the first on.
    void Set(int x, int y, const std::array<double, kChannels> &v) {
        auto &to = At(x + 1, y + 1);
        const auto &left = At(x, y + 1), &up = At(x + 1, y), &corner = At(x, y);
        for (int c = 0; c < kChannels; ++c) to[c] = v[c] + left[c] + up[c] - corner[c];
    }
    std::array<double, kChannels> Get(int left, int top, int right, int bottom) {
        std::array<double, kChannels> r;
        const auto &a = At(left, top), &b = At(right, top), &c = At(left, bottom), &d = At(right, bottom);
        for (int i = 0; i < kChannels; ++i) r[i] = d[i] - b[i] - c[i] + a[i];
        return r;
    }

private:
    std::array<double, kChannels> &At(int x, int y) { return at_[(size_t)y * (w_ + 1) + x]; }
    int w_;
    std::vector<std::array<double, kChannels>> at_;
};

}  // namespace

Fitted::Fitted(const Guide &guide, int shift, const RECT &cells, const std::vector<float> &values, int radius, float give)
    : guide_(guide), shift_(shift), cells_(cells) {
    wide_ = cells.right - cells.left;
    high_ = cells.bottom - cells.top;
    if (wide_ <= 0 || high_ <= 0) {
        wide_ = high_ = 0;
        return;
    }
    const Guide::Level &level = guide.levels[(size_t)shift];
    // In each window: the weight, the colours, their products, the value, and its products with the colours.
    Sums<14> sums(wide_, high_);
    std::vector<float> weight((size_t)wide_ * high_);
    for (int y = 0; y < high_; ++y) {
        const uint8_t *row = level.Row(cells.top + y) + (size_t)cells.left * 4;
        for (int x = 0; x < wide_; ++x, row += 4) {
            const double w = row[3] < kSeen ? 0 : row[3] / 255.0, b = row[0] / 255.0, g = row[1] / 255.0, r = row[2] / 255.0;
            const double v = values[(size_t)y * wide_ + x];
            weight[(size_t)y * wide_ + x] = (float)w;
            sums.Set(x, y, {w, w * b, w * g, w * r, w * b * b, w * b * g, w * b * r, w * g * g, w * g * r, w * r * r, w * v, w * v * b, w * v * g, w * v * r});
        }
    }
    Sums<5> lines(wide_, high_);
    for (int y = 0; y < high_; ++y)
        for (int x = 0; x < wide_; ++x) {
            auto s = sums.Get(std::max(0, x - radius), std::max(0, y - radius), std::min(wide_, x + radius + 1), std::min(high_, y + radius + 1));
            if (s[0] < 1e-3 || weight[(size_t)y * wide_ + x] <= 0) {
                lines.Set(x, y, {});
                continue;
            }
            for (int i = 1; i < 14; ++i) s[i] /= s[0];
            const double mb = s[1], mg = s[2], mr = s[3], mv = s[10];
            const double bb = s[4] - mb * mb + give, bg = s[5] - mb * mg, br = s[6] - mb * mr, gg = s[7] - mg * mg + give, gr = s[8] - mg * mr, rr = s[9] - mr * mr + give;
            const double vb = s[11] - mv * mb, vg = s[12] - mv * mg, vr = s[13] - mv * mr;
            const double c0 = gg * rr - gr * gr, c1 = gr * br - bg * rr, c2 = bg * gr - gg * br, c3 = bb * rr - br * br, c4 = bg * br - bb * gr, c5 = bb * gg - bg * bg;
            const double det = 1 / (bb * c0 + bg * c1 + br * c2);
            const double a0 = (c0 * vb + c1 * vg + c2 * vr) * det, a1 = (c1 * vb + c3 * vg + c4 * vr) * det, a2 = (c2 * vb + c4 * vg + c5 * vr) * det;
            lines.Set(x, y, {1, a0, a1, a2, mv - a0 * mb - a1 * mg - a2 * mr});
        }
    line_.resize((size_t)wide_ * high_ * 4);
    for (int y = 0; y < high_; ++y)
        for (int x = 0; x < wide_; ++x) {
            const auto s = lines.Get(std::max(0, x - radius), std::max(0, y - radius), std::min(wide_, x + radius + 1), std::min(high_, y + radius + 1));
            float *to = &line_[((size_t)y * wide_ + x) * 4];
            for (int c = 0; c < 4; ++c) to[c] = s[0] > 0.5 ? (float)(s[c + 1] / s[0]) : 0.0f;
        }
}

void Fitted::Row(int x, int y, int count, float *out) const {
    std::fill_n(out, count, 0.0f);
    const int first = std::max(x, (int)cells_.left << shift_), last = std::min({x + count, (int)cells_.right << shift_, guide_.width()});
    if (first >= last || y < (int)cells_.top << shift_ || y >= (int)cells_.bottom << shift_ || y >= guide_.height()) return;
    const float cell = (float)(1 << shift_);
    // Between the middles of four cells.
    const float v = std::clamp(((float)y + 0.5f) / cell - 0.5f - (float)cells_.top, 0.0f, (float)(high_ - 1));
    const int v0 = (int)v, v1 = std::min(v0 + 1, high_ - 1);
    const float *upper = &line_[(size_t)v0 * wide_ * 4], *lower = &line_[(size_t)v1 * wide_ * 4];
    const float fv = v - (float)v0;
    const uint8_t *p = guide_.levels[0].Row(y) + (size_t)first * 4;
    for (int i = first; i < last; ++i, p += 4) {
        if (p[3] < kSeen) continue;
        const float u = std::clamp(((float)i + 0.5f) / cell - 0.5f - (float)cells_.left, 0.0f, (float)(wide_ - 1));
        const int u0 = (int)u * 4, u1 = std::min((int)u + 1, wide_ - 1) * 4;
        const float fu = u - (float)(int)u, w00 = (1 - fu) * (1 - fv), w10 = fu * (1 - fv), w01 = (1 - fu) * fv, w11 = fu * fv;
        float l[4];
        for (int c = 0; c < 4; ++c) l[c] = upper[u0 + c] * w00 + upper[u1 + c] * w10 + lower[u0 + c] * w01 + lower[u1 + c] * w11;
        const float value = (l[0] * p[0] + l[1] * p[1] + l[2] * p[2]) * (1 / 255.0f) + l[3];
        // What is nearly nothing or nearly all is meant to be so: a faint veil would carry the old
        // background along when the area moves.
        out[i - x] = std::clamp((value - 0.2f) * (1 / 0.6f), 0.0f, 1.0f);
    }
}

// Squared distance to the nearest of the kinds.
float Nearest2(const Color &c, const std::vector<Color> &kinds) {
    float best = std::numeric_limits<float>::max();
    for (const Color &k : kinds) best = std::min(best, Apart2(c, k));
    return best;
}

// A handful of colours that stand for all of these: the first the one nearest to their mean, each next one
// the farthest from those there are, then each the mean of its own. What few of them have is left out: the
// brush's middle slid over something.
std::vector<Color> KindsOf(const std::vector<Color> &colors, size_t most, int share) {
    constexpr float kApart2 = 9;
    if (colors.empty()) return {};
    const auto mean = [](const Color &sum, int count) { return Color{sum.l / (float)count, sum.a / (float)count, sum.b / (float)count}; };
    const auto add = [](Color *to, const Color &c) { to->l += c.l, to->a += c.a, to->b += c.b; };
    Color middle;
    for (const Color &c : colors) add(&middle, c);
    middle = mean(middle, (int)colors.size());
    size_t pick = 0;
    for (size_t i = 1; i < colors.size(); ++i)
        if (Apart2(colors[i], middle) < Apart2(colors[pick], middle)) pick = i;
    std::vector<Color> kinds;
    std::vector<float> nearest(colors.size(), std::numeric_limits<float>::max());
    do {
        kinds.push_back(colors[pick]);
        for (size_t i = 0; i < colors.size(); ++i) nearest[i] = std::min(nearest[i], Apart2(colors[i], kinds.back()));
        pick = (size_t)(std::max_element(nearest.begin(), nearest.end()) - nearest.begin());
    } while (nearest[pick] > kApart2 && kinds.size() < most);
    std::vector<int> count;
    for (int round = 0; round < 3; ++round) {
        std::vector<Color> sums(kinds.size());
        count.assign(kinds.size(), 0);
        for (const Color &c : colors) {
            size_t best = 0;
            for (size_t i = 1; i < kinds.size(); ++i)
                if (Apart2(c, kinds[i]) < Apart2(c, kinds[best])) best = i;
            add(&sums[best], c);
            ++count[best];
        }
        for (size_t i = 0; i < kinds.size(); ++i)
            if (count[i]) kinds[i] = mean(sums[i], count[i]);
    }
    std::vector<Color> out;
    for (size_t i = 0; i < kinds.size(); ++i)
        if (count[i] * share >= (int)colors.size()) out.push_back(kinds[i]);
    return out;
}

namespace {

// Where distances from a region's colours part into those that are near and those that are not: the value
// that leaves the two groups the least spread (Otsu's), or `most` when they are no two groups.
float Parting(const std::vector<float> &distances, float most) {
    constexpr int kBins = 48;
    const float wide = most * 2 / kBins;
    int bins[kBins] = {}, total = 0;
    double sum = 0, squares = 0;
    for (float d : distances) {
        if (d >= most * 2) continue;
        const int b = std::min(kBins - 1, (int)(d / wide));
        ++bins[b];
        ++total;
        sum += b;
        squares += (double)b * b;
    }
    if (total < 16) return most;
    const double variance = squares / total - (sum / total) * (sum / total);
    double best = 0, belowSum = 0, gap = 0;
    int below = 0, from = 0, to = 0;
    for (int b = 0; b + 1 < kBins; ++b) {
        below += bins[b];
        belowSum += (double)b * bins[b];
        if (!below || below == total) continue;
        const double apart = belowSum / below - (sum - belowSum) / (total - below);
        const double between = apart * apart * below * (total - below) / ((double)total * total);
        // Anywhere in an empty stretch is as good; its middle is safest.
        if (between > best * (1 + 1e-9)) best = between, gap = -apart * wide, from = to = b;
        else if (between >= best * (1 - 1e-9)) to = b;
    }
    // The grain of one even colour falls into two halves as well, but they lie close together.
    constexpr float kGrain = 3;
    if (best < 0.65 * variance || gap < 1.5 * kGrain) return most;
    return std::clamp(((float)(from + to) / 2 + 1) * wide, std::min(kGrain, most), most);
}

}  // namespace

Keeper::Keeper(GuideRef guide, double keep, double radius) : guide_(std::move(guide)), most_((float)(3 + 27 * (1 - keep) * (1 - keep))), radius_(radius) {
    while (radius / (1 << shift_) > 32 && shift_ + 1 < (int)guide_->levels.size()) ++shift_;
}

Fitted Keeper::Step(double x, double y) {
    const Guide &guide = *guide_;
    const Guide::Level &level = guide.levels[(size_t)shift_];
    const double cell = 1 << shift_;
    const double nx = x / cell, ny = y / cell, wx = any_ ? x_ / cell : nx, wy = any_ ? y_ / cell : ny, reach = radius_ / cell + 4;
    const auto within = [](double v, int most) { return (LONG)std::clamp(v, 0.0, (double)most); };
    const RECT box{within(std::floor(std::min(nx, wx) - reach), level.width), within(std::floor(std::min(ny, wy) - reach), level.height),
                   within(std::ceil(std::max(nx, wx) + reach), level.width), within(std::ceil(std::max(ny, wy) + reach), level.height)};
    const bool first = !any_;
    any_ = true;
    x_ = x;
    y_ = y;
    const int w = box.right - box.left, h = box.bottom - box.top;
    const size_t n = (size_t)std::max(0, w) * std::max(0, h);
    if (!n) {
        reached_.clear();
        return Fitted(guide, shift_, {}, {}, 1, 1);
    }
    std::vector<Color> colors(n);
    std::vector<uint8_t> seen(n);
    for (int cy = 0; cy < h; ++cy) {
        const uint8_t *row = level.Row(box.top + cy) + (size_t)box.left * 4;
        for (int cx = 0; cx < w; ++cx, row += 4) {
            seen[(size_t)cy * w + cx] = row[3] >= kSeen;
            // Light and shade on one thing change how light it is, another thing has another hue.
            const Color c = ColorOf(row);
            colors[(size_t)cy * w + cx] = {0.75f * c.l, 1.6f * c.a, 1.6f * c.b};
        }
    }

    // What the brush's middle is on now. Where the stroke began is the region; further on, what is like it, or
    // shades into it, is taken in. The rest the middle only slid over, and it is kept in mind as what the
    // region is not.
    const double core = std::max(0.8, (first ? 0.03 : 0.1) * radius_ / cell);
    std::vector<int> under;
    Seeds now;
    for (int cy = std::max(0, (int)(std::min(ny, wy) - core - box.top - 1)); cy < h && cy + box.top < std::max(ny, wy) + core + 1; ++cy)
        for (int cx = std::max(0, (int)(std::min(nx, wx) - core - box.left - 1)); cx < w && cx + box.left < std::max(nx, wx) + core + 1; ++cx) {
            const double px = cx + box.left + 0.5 - wx, py = cy + box.top + 0.5 - wy, dx = nx - wx, dy = ny - wy, length2 = dx * dx + dy * dy;
            const double t = length2 > 0 ? std::clamp((px * dx + py * dy) / length2, 0.0, 1.0) : 0.0;
            const int at = cy * w + cx;
            if ((px - t * dx) * (px - t * dx) + (py - t * dy) * (py - t * dy) > core * core || !seen[(size_t)at]) continue;
            if (kinds_.empty() || (Nearest2(colors[(size_t)at], kinds_) < parting_ * parting_ && Nearest2(colors[(size_t)at], start_) < 4 * most_ * most_)) now.in.push_back(colors[(size_t)at]), under.push_back(at);
            else now.out.push_back(colors[(size_t)at]);
        }
    // As much of the way as lies under the brush counts.
    const auto keep = [](std::vector<std::vector<Color>> *to, std::vector<Color> &&colors_) {
        if (colors_.empty()) return;
        to->push_back(std::move(colors_));
        if (to->size() > 7) to->erase(to->begin());
    };
    const auto all = [](const std::vector<std::vector<Color>> &from) {
        std::vector<Color> out;
        for (const auto &f : from) out.insert(out.end(), f.begin(), f.end());
        return KindsOf(out, 6, 12);
    };
    if (!now.in.empty()) {
        keep(&in_, std::move(now.in));
        kinds_ = all(in_);
        if (start_.empty()) start_ = kinds_;
    }
    if (!now.out.empty()) {
        keep(&out_, std::move(now.out));
        others_ = all(out_);
    }
    if (kinds_.empty()) return Fitted(guide, shift_, {}, {}, 1, 1);

    std::vector<float> apart(n, std::numeric_limits<float>::max()), distances;
    distances.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        if (!seen[i]) continue;
        const float d2 = Nearest2(colors[i], kinds_);
        distances.push_back(std::sqrt(d2));
        if (Nearest2(colors[i], others_) > d2) apart[i] = distances.back();
    }
    parting_ = Parting(distances, most_);

    // Through these colours from under the middle and from what was reached a step ago. What is like the region but
    // apart from it, as a strand beside a strand, has to be more like it.
    std::vector<uint8_t> reached(n);
    std::vector<int> open;
    const auto take = [&](int at) {
        if (reached[(size_t)at] || apart[(size_t)at] >= parting_) return;
        reached[(size_t)at] = 1;
        open.push_back(at);
    };
    for (int at : under) take(at);
    if (!reached_.empty()) {
        const int was = box_.right - box_.left;
        for (LONG cy = std::max(box.top, box_.top); cy < std::min(box.bottom, box_.bottom); ++cy)
            for (LONG cx = std::max(box.left, box_.left); cx < std::min(box.right, box_.right); ++cx)
                if (reached_[(size_t)(cy - box_.top) * was + (cx - box_.left)]) take((cy - box.top) * w + (cx - box.left));
    }
    while (!open.empty()) {
        const int at = open.back(), cx = at % w, cy = at / w;
        open.pop_back();
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (cx + dx >= 0 && cx + dx < w && cy + dy >= 0 && cy + dy < h) take(at + dy * w + dx);
    }
    reached_ = reached;
    box_ = box;
    std::vector<float> values(n);
    for (size_t i = 0; i < n; ++i) values[i] = reached[i] || apart[i] < 0.6f * parting_ ? 1.0f : 0.0f;

    // A drawn line is as thin as lines are in a picture of this size, darker than what it parts, and has the
    // region on both sides: it belongs to it. A strand of sky is none, being lighter.
    const int line = (int)std::lround(std::max(1.0, std::max(guide.width(), guide.height()) / 1000.0 / cell));
    std::vector<float> out = values;
    const auto alone = [&](int cx, int cy) {
        int same = 0, all = 0;
        for (int y0 = std::max(0, cy - 1); y0 <= std::min(h - 1, cy + 1); ++y0)
            for (int x0 = std::max(0, cx - 1); x0 <= std::min(w - 1, cx + 1); ++x0, ++all) same += values[(size_t)y0 * w + x0] == values[(size_t)cy * w + cx];
        return all > 4 && same <= 2;
    };
    for (int cy = 0; cy < h; ++cy)
        for (int cx = 0; cx < w; ++cx) {
            const size_t i = (size_t)cy * w + cx;
            if (!seen[i]) continue;
            if (alone(cx, cy)) out[i] = 1 - values[i];
            if (values[i] > 0) continue;
            static constexpr int kWays[4][2] = {{1, 0}, {0, 1}, {1, 1}, {1, -1}};
            for (const auto &way : kWays) {
                const auto meets = [&](int sign) {
                    for (int k = 1; k <= line; ++k) {
                        const int px = cx + sign * k * way[0], py = cy + sign * k * way[1];
                        if (px < 0 || px >= w || py < 0 || py >= h) return false;
                        const size_t p = (size_t)py * w + px;
                        if (values[p] > 0) return colors[p].l > colors[i].l;
                    }
                    return false;
                };
                if (meets(1) && meets(-1)) {
                    out[i] = 1;
                    break;
                }
            }
        }
    return Fitted(guide, shift_, box, out, 2, 2e-4f);
}

}  // namespace animelogon::paint
