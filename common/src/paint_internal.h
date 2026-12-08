// What the files behind animelogon/paint.h share.
#pragma once

#include <algorithm>
#include <cmath>
#include <system_error>
#include <thread>
#include <vector>

#include "animelogon/paint.h"

namespace animelogon::paint {

// Calls work(from, to) for parts that make up 0 to `count`, on up to `threads` threads of which the
// caller's is one. A part has at least `least` items: below that a thread costs more than it saves.
// `work` must give the same whatever the parts are.
template <typename F>
void Share(int threads, int count, int least, const F &work) {
    const int parts = std::clamp(std::min(threads, count / std::max(1, least)), 1, kThreads);
    const auto at = [&](int i) { return (int)((int64_t)count * i / parts); };
    std::vector<std::thread> others;
    others.reserve((size_t)parts);
    int begun = 1;
    try {
        for (; begun < parts; ++begun) others.emplace_back([&work, &at, i = begun] { work(at(i), at(i + 1)); });
    } catch (const std::system_error &) {
        // No more threads to be had: the rest is done here.
    }
    work(at(0), at(1));
    if (begun < parts) work(at(begun), count);
    for (std::thread &t : others) t.join();
}

inline bool IsMask(const scenedraft::Pixels *p) { return p && p->format == scenedraft::Format::Mask && scenedraft::Valid(*p); }
inline bool Empty(const RECT &r) { return r.right <= r.left || r.bottom <= r.top; }
inline RECT Joined(const RECT &a, const RECT &b) {
    if (Empty(a)) return Empty(b) ? RECT{} : b;
    if (Empty(b)) return a;
    return {std::min(a.left, b.left), std::min(a.top, b.top), std::max(a.right, b.right), std::max(a.bottom, b.bottom)};
}
inline float Smooth(float t) { return t * t * (3.0f - 2.0f * t); }

// --- The picture and its colours (paint_guide.cpp) ---

class Guide {
public:
    // The picture at one size: B G R A, each colour the mean of the visible pixels it stands for.
    struct Level {
        int width = 0, height = 0;
        std::vector<uint8_t> own;
        scenedraft::PixelsRef shared;  // the picture itself, where it has the mask's size
        const uint8_t *Row(int y) const { return (shared ? shared->bytes.data() : own.data()) + (size_t)y * width * 4; }
    };
    // The mask's size first, each next one half of it: a pixel of level k covers 2^k pixels either way.
    std::vector<Level> levels;
    int width() const { return levels[0].width; }
    int height() const { return levels[0].height; }
};
// With less alpha than this a pixel is not seen, and its colour says nothing.
constexpr int kSeen = 8;

// A colour as the eye tells them apart (Oklab, times 100): a distance of 2 is about the least one sees.
struct Color {
    float l = 0, a = 0, b = 0;
};
Color ColorOf(const uint8_t *bgra);
inline float Apart2(const Color &p, const Color &q) {
    return (p.l - q.l) * (p.l - q.l) + (p.a - q.a) * (p.a - q.a) + (p.b - q.b) * (p.b - q.b);
}

// --- An edge laid onto the picture's (paint_keep.cpp) ---

float Nearest2(const Color &c, const std::vector<Color> &kinds);
// At most `most` kinds of colour; one that fewer than one in `share` have is none.
std::vector<Color> KindsOf(const std::vector<Color> &colors, size_t most, int share);

// Values 0..1 on cells of 2^shift pixels, brought to the pixels: within a few cells each value is taken to be
// a straight function of the colour, which puts a step between two colours exactly where the picture has it,
// and gives a pixel that mixes the two its share.
class Fitted {
public:
    // `values`, one a cell of the box `cells` of the guide's level `shift`.
    Fitted(const Guide &guide, int shift, const RECT &cells, const std::vector<float> &values, int radius, float give);
    // The values of `count` pixels from x, y on; those outside the box are 0.
    void Row(int x, int y, int count, float *out) const;

private:
    const Guide &guide_;
    int shift_, wide_ = 0, high_ = 0;
    RECT cells_;
    std::vector<float> line_;  // four a cell: for B, G and R, and what is added
};

// What a stroke that keeps to edges may paint, step by step along its way. Where it began says what the
// region is; it stays on that, however roughly the way follows it.
class Keeper {
public:
    Keeper(GuideRef guide, double keep, double radius);
    // The next step, to this place: the part of its surroundings that may be painted.
    Fitted Step(double x, double y);

private:
    struct Seeds {
        std::vector<Color> in, out;
    };
    GuideRef guide_;
    float most_;             // the farthest a colour may be from the region's
    double radius_;
    int shift_ = 0;          // cells of which some thirty go into the radius
    bool any_ = false;
    double x_ = 0, y_ = 0;   // the last step's place
    std::vector<std::vector<Color>> in_, out_;  // what was under the middle in the last steps, of the region and not
    std::vector<Color> kinds_, others_;         // and the kinds of colour in each
    std::vector<Color> start_;                  // those the stroke began on
    float parting_ = 0;                         // how far from the region's colours others began, in the last step
    RECT box_{};
    std::vector<uint8_t> reached_;              // the cells of that step's box that were in the region
};

}  // namespace animelogon::paint
