// Changes to a whole area, and the parts of one that undo keeps (animelogon/paint.h).
#include <cstring>
#include <utility>

#include "paint_internal.h"

namespace animelogon::paint {
namespace {

constexpr double kMaxReach = 512;

// Each pixel the largest value within a disc, of `radius` pixels and, into `larger` where it is wanted, of one more.
// Beyond the border there is nothing. A disc is a row of chords, and the largest value along a chord is the
// larger of two overlapping runs whose length is a power of two. So a source row is made into runs once and
// laid over each row it reaches, a byte operation a pixel that the compiler does sixteen at a time.
void Discs(const uint8_t *from, int w, int h, int radius, std::vector<uint8_t> *smaller, std::vector<uint8_t> *larger, int threads) {
    const int reach = radius + 1;
    smaller->assign((size_t)w * h, 0);
    if (larger) larger->assign((size_t)w * h, 0);
    int levels = 1;
    while ((1 << levels) <= 2 * reach + 1) ++levels;
    Share(threads, h, 64, [&](int top, int bottom) {
        const size_t wide = (size_t)w + 2 * (size_t)reach;
        std::vector<std::vector<uint8_t>> runs((size_t)levels, std::vector<uint8_t>(wide));
        for (int y = std::max(0, top - reach); y < std::min(h, bottom + reach); ++y) {
            const uint8_t *row = from + (size_t)y * w;
            if (!row[0] && !std::memcmp(row, row + 1, (size_t)w - 1)) continue;
            std::memcpy(runs[0].data() + reach, row, (size_t)w);
            // runs[k][x]: the largest of the 2^k values from x on.
            for (int k = 1; k < levels; ++k) {
                const int half = 1 << (k - 1), last = (int)wide - half;
                const uint8_t *a = runs[(size_t)k - 1].data();
                uint8_t *b = runs[(size_t)k].data();
                for (int x = 0; x < last; ++x) b[x] = a[x] > a[x + half] ? a[x] : a[x + half];
                for (int x = std::max(0, last); x < (int)wide; ++x) b[x] = a[x];
            }
            const auto lay = [&](int r, std::vector<uint8_t> *to) {
                for (int dy = std::max(-r, top - y); dy <= std::min(r, bottom - 1 - y); ++dy) {
                    const int half = (int)std::sqrt((double)(r * r - dy * dy));
                    int k = 0;
                    while ((2 << k) <= 2 * half + 1) ++k;
                    const uint8_t *a = runs[(size_t)k].data() + reach - half, *b = runs[(size_t)k].data() + reach + half + 1 - ((size_t)1 << k);
                    uint8_t *out = to->data() + (size_t)(y + dy) * w;
                    for (int x = 0; x < w; ++x) {
                        const uint8_t m = a[x] > b[x] ? a[x] : b[x];
                        out[x] = out[x] > m ? out[x] : m;
                    }
                }
            };
            lay(radius, smaller);
            if (larger) lay(reach, larger);
        }
    });
}

// The mean of the values up to `radius` from each of `n`, those at the ends of a fraction's length counting
// in part; beyond the ends the last value goes on.
void Mean(const uint16_t *from, uint16_t *to, int n, double radius) {
    const int whole = (int)radius, part = (int)((radius - whole) * 256 + 0.5);
    const double scale = 1.0 / (256 * (2 * whole + 1) + 2 * part);
    const auto at = [&](int i) { return (int64_t)from[std::clamp(i, 0, n - 1)]; };
    int64_t sum = 0;
    for (int i = -whole; i <= whole; ++i) sum += at(i);
    for (int i = 0; i < n; ++i) {
        to[i] = (uint16_t)((double)(256 * sum + part * (at(i - whole - 1) + at(i + whole + 1))) * scale + 0.5);
        sum += at(i + whole + 1) - at(i - whole);
    }
}

// From this value on a pixel belongs to a part that hangs together; what is fainter is a part's rim.
constexpr uint8_t kSolid = 32;

// Pixels of one part next to each other in a row.
struct Run {
    int y, left, right;
};
int Root(std::vector<int> &parent, int i) {
    while (parent[(size_t)i] != i) i = parent[(size_t)i] = parent[(size_t)parent[(size_t)i]];
    return i;
}

// Takes away the parts of at most `atMost` pixels with the faint rim round them, as far as that falls off;
// without `atBorder` only those that do not reach the border.
void Remove(scenedraft::Pixels *mask, size_t atMost, bool atBorder) {
    const int w = mask->width, h = mask->height;
    std::vector<uint8_t> &v = mask->bytes;
    std::vector<Run> runs;
    std::vector<int> parent;
    size_t above = 0;
    for (int y = 0; y < h; ++y) {
        const uint8_t *row = v.data() + (size_t)y * w;
        const size_t begin = runs.size();
        for (int x = 0; x < w; ++x) {
            if (row[x] < kSolid) continue;
            Run r{y, x, x};
            while (r.right < w && row[r.right] >= kSolid) ++r.right;
            x = r.right;
            const int self = (int)runs.size();
            runs.push_back(r);
            parent.push_back(self);
            // Those in the row above that touch it, at a corner too.
            while (above < begin && runs[above].right < r.left) ++above;
            for (size_t i = above; i < begin && runs[i].left <= r.right; ++i) {
                const int p = Root(parent, (int)i), q = Root(parent, self);
                parent[(size_t)std::max(p, q)] = std::min(p, q);
            }
        }
        above = begin;
    }
    std::vector<size_t> sizes(runs.size());
    std::vector<uint8_t> border(runs.size());
    for (size_t i = 0; i < runs.size(); ++i) {
        const Run &r = runs[i];
        const size_t p = (size_t)Root(parent, (int)i);
        sizes[p] += (size_t)(r.right - r.left);
        if (r.left == 0 || r.right == w || r.y == 0 || r.y == h - 1) border[p] = 1;
    }
    std::vector<std::pair<int, uint8_t>> gone;  // a pixel taken away whose neighbours are to be looked at, and what it was
    for (size_t i = 0; i < runs.size(); ++i) {
        const size_t p = (size_t)Root(parent, (int)i);
        if (sizes[p] > atMost || (!atBorder && border[p])) continue;
        for (int at = runs[i].y * w + runs[i].left; at < runs[i].y * w + runs[i].right; ++at) gone.push_back({at, v[(size_t)at]}), v[(size_t)at] = 0;
    }
    while (!gone.empty()) {
        const auto [at, was] = gone.back();
        gone.pop_back();
        const int x = at % w, y = at / w;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if (x + dx < 0 || x + dx >= w || y + dy < 0 || y + dy >= h) continue;
                const int next = at + dy * w + dx;
                const uint8_t value = v[(size_t)next];
                if (!value || value >= kSolid || value > was) continue;
                gone.push_back({next, value});
                v[(size_t)next] = 0;
            }
    }
}

}  // namespace

void Grow(scenedraft::Pixels *mask, double pixels, int threads) {
    if (!IsMask(mask) || !(pixels > 0)) return;
    pixels = std::min(pixels, kMaxReach);
    const int whole = (int)pixels, part = (int)((pixels - whole) * 256 + 0.5);
    std::vector<uint8_t> smaller, larger;
    Discs(mask->bytes.data(), mask->width, mask->height, whole, &smaller, part ? &larger : nullptr, threads);
    if (!part) {
        mask->bytes.swap(smaller);
        return;
    }
    for (size_t i = 0; i < smaller.size(); ++i) mask->bytes[i] = (uint8_t)((smaller[i] * (256 - part) + larger[i] * part + 128) >> 8);
}

void Shrink(scenedraft::Pixels *mask, double pixels, int threads) {
    if (!IsMask(mask) || !(pixels > 0)) return;
    Invert(mask);
    Grow(mask, pixels, threads);
    Invert(mask);
}

void Feather(scenedraft::Pixels *mask, double pixels, int threads) {
    if (!IsMask(mask) || !(pixels > 0)) return;
    const int w = mask->width, h = mask->height;
    // Three means one after the other are close to a bell curve, and reach as far as the three together.
    const double radius = std::min(pixels, kMaxReach) / 3;
    std::vector<uint16_t> wide((size_t)w * h);
    Share(threads, h, 32, [&](int top, int bottom) {
        std::vector<uint16_t> a((size_t)w), b((size_t)w);
        for (int y = top; y < bottom; ++y) {
            const uint8_t *row = mask->bytes.data() + (size_t)y * w;
            for (int x = 0; x < w; ++x) a[(size_t)x] = (uint16_t)(row[x] * 257);
            Mean(a.data(), b.data(), w, radius);
            Mean(b.data(), a.data(), w, radius);
            Mean(a.data(), wide.data() + (size_t)y * w, w, radius);
        }
    });
    Share(threads, w, 32, [&](int left, int right) {
        // Sixteen columns at a time, so that a row's cache line is used whole.
        constexpr int kColumns = 16;
        std::vector<uint16_t> columns((size_t)h * kColumns), b((size_t)h);
        for (int x = left; x < right; x += kColumns) {
            const int n = std::min(kColumns, right - x);
            for (int y = 0; y < h; ++y)
                for (int c = 0; c < n; ++c) columns[(size_t)c * h + y] = wide[(size_t)y * w + x + c];
            for (int c = 0; c < n; ++c) {
                uint16_t *column = columns.data() + (size_t)c * h;
                Mean(column, b.data(), h, radius);
                Mean(b.data(), column, h, radius);
                Mean(column, b.data(), h, radius);
                std::copy(b.begin(), b.end(), column);
            }
            for (int y = 0; y < h; ++y)
                for (int c = 0; c < n; ++c) mask->bytes[(size_t)y * w + x + c] = (uint8_t)((columns[(size_t)c * h + y] + 128) / 257);
        }
    });
}

void Invert(scenedraft::Pixels *mask) {
    if (!IsMask(mask)) return;
    for (uint8_t &v : mask->bytes) v = (uint8_t)(255 - v);
}

void FillHoles(scenedraft::Pixels *mask, size_t atMost) {
    if (!IsMask(mask) || !atMost) return;
    Invert(mask);
    Remove(mask, atMost, false);
    Invert(mask);
}

void RemoveSpecks(scenedraft::Pixels *mask, size_t atMost) {
    if (IsMask(mask) && atMost) Remove(mask, atMost, true);
}

bool Join(const scenedraft::Pixels &area, Joining how, scenedraft::Pixels *mask) {
    if (!IsMask(&area) || !IsMask(mask) || area.width != mask->width || area.height != mask->height) return false;
    const auto times = [](int a, int b) { return (a * b + 127) / 255; };
    for (size_t i = 0; i < mask->bytes.size(); ++i) {
        const int a = area.bytes[i], m = mask->bytes[i];
        mask->bytes[i] = (uint8_t)(how == Joining::Replace  ? a
                                   : how == Joining::Add    ? 255 - times(255 - a, 255 - m)
                                   : how == Joining::Remove ? times(255 - a, m)
                                                            : std::min(a, m));
    }
    return true;
}

RECT Changed(const scenedraft::Pixels &before, const scenedraft::Pixels &after) {
    if (!IsMask(&before) || !IsMask(&after) || before.width != after.width || before.height != after.height) return {};
    const int w = before.width, h = before.height;
    RECT r{};
    for (int y = 0; y < h; ++y) {
        const uint8_t *a = before.bytes.data() + (size_t)y * w, *b = after.bytes.data() + (size_t)y * w;
        if (!std::memcmp(a, b, (size_t)w)) continue;
        int left = 0, right = w;
        while (a[left] == b[left]) ++left;
        while (a[right - 1] == b[right - 1]) --right;
        r = Joined(r, {left, y, right, y + 1});
    }
    return r;
}

namespace {
bool Fits(const RECT &a, const scenedraft::Pixels &mask) {
    return !Empty(a) && a.left >= 0 && a.top >= 0 && a.right <= mask.width && a.bottom <= mask.height;
}
}  // namespace

Patch Copy(const scenedraft::Pixels &mask, const RECT &area) {
    if (!IsMask(&mask) || !Fits(area, mask)) return {};
    Patch p{area, {}};
    const size_t wide = (size_t)(area.right - area.left);
    p.bytes.resize(wide * (size_t)(area.bottom - area.top));
    for (LONG y = area.top; y < area.bottom; ++y)
        std::memcpy(p.bytes.data() + (size_t)(y - area.top) * wide, mask.bytes.data() + (size_t)y * mask.width + area.left, wide);
    return p;
}

bool Swap(scenedraft::Pixels *mask, Patch *patch) {
    if (!IsMask(mask) || !patch) return false;
    const RECT &a = patch->area;
    if (Empty(a)) return patch->bytes.empty();
    const size_t wide = (size_t)(a.right - a.left);
    if (!Fits(a, *mask) || patch->bytes.size() != wide * (size_t)(a.bottom - a.top)) return false;
    for (LONG y = a.top; y < a.bottom; ++y) {
        uint8_t *row = patch->bytes.data() + (size_t)(y - a.top) * wide;
        std::swap_ranges(row, row + wide, mask->bytes.data() + (size_t)y * mask->width + a.left);
    }
    return true;
}

}  // namespace animelogon::paint
