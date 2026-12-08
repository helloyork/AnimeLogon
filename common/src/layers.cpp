#include "animelogon/layers.h"

#include <algorithm>
#include <cstring>

namespace animelogon::layers {

std::vector<Step> Steps(size_t components, const std::vector<size_t> &over, const std::vector<bool> &there) {
    std::vector<Step> steps;
    size_t drawn = 0;
    for (size_t l = 0; l < over.size() && l < there.size(); ++l) {
        const size_t under = std::clamp(over[l], drawn, components);
        if (!there[l] || !under) continue;
        steps.push_back({drawn, under, (int)l});
        drawn = under;
    }
    steps.push_back({drawn, components, kNone});
    return steps;
}

std::vector<size_t> Divided(const std::vector<size_t> &over, size_t most) {
    std::vector<size_t> at;
    size_t under = 0;
    for (size_t l = 0; l < over.size(); ++l) {
        if (over[l] <= under) continue;
        under = over[l];
        at.push_back(l);
    }
    if (at.size() > most) at.erase(at.begin(), at.end() - (ptrdiff_t)most);
    return at;
}

namespace {

// Along one axis: the picture's two pixels a display pixel lies between and how far it is from the first;
// `inside` is false where the picture does not reach.
struct Sample {
    int a = 0, b = 0;
    float t = 0.0f;
    bool inside = false;
};
std::vector<Sample> Along(double start, double length, int pixels, int texels) {
    std::vector<Sample> samples((size_t)pixels);
    for (int i = 0; i < pixels; ++i) {
        const double uv = (i + 0.5 - start) / length;
        if (uv < 0 || uv > 1) continue;
        const float at = (float)std::clamp(uv * texels - 0.5, 0.0, (double)(texels - 1));
        Sample &s = samples[(size_t)i];
        s.a = (int)at;
        s.b = std::min(s.a + 1, texels - 1);
        s.t = at - (float)s.a;
        s.inside = true;
    }
    return samples;
}

bool Whole(const files::Shape &own) {
    return own.own && own.width > 0 && own.height > 0 && own.areaWidth > 0 && own.areaHeight > 0 &&
           own.pixels.size() == (size_t)own.areaWidth * own.areaHeight * 4;
}

}  // namespace

bool Join(const std::vector<files::Shape> &own, files::Shape *out) {
    if (own.empty()) return false;
    int right = 0, bottom = 0;
    files::Shape m;
    m.own = true;
    m.width = m.left = own.front().width;
    m.height = m.top = own.front().height;
    for (const files::Shape &s : own) {
        if (!Whole(s) || s.width != m.width || s.height != m.height) return false;
        m.left = std::min(m.left, s.left), right = std::max(right, s.left + s.areaWidth);
        m.top = std::min(m.top, s.top), bottom = std::max(bottom, s.top + s.areaHeight);
    }
    m.areaWidth = right - m.left;
    m.areaHeight = bottom - m.top;
    m.pixels.assign((size_t)m.areaWidth * m.areaHeight * 4, 0);
    for (const files::Shape &s : own)
        for (int y = 0; y < s.areaHeight; ++y) {
            const uint8_t *from = &s.pixels[(size_t)y * s.areaWidth * 4];
            uint8_t *to = &m.pixels[((size_t)(s.top - m.top + y) * m.areaWidth + (s.left - m.left)) * 4];
            for (int i = 0; i < s.areaWidth * 4; i += 4)
                for (int c = 0; c < 4; ++c) to[i + c] = (uint8_t)std::min(255u, from[i + c] + (to[i + c] * (255u - from[i + 3]) + 127) / 255);
        }
    *out = std::move(m);
    return true;
}

std::vector<uint8_t> PlaceOwn(const files::Shape &own, double left, double top, double pictureW, double pictureH, int width, int height) {
    std::vector<uint8_t> out((size_t)std::max(0, width) * std::max(0, height) * 4, 0);
    if (!Whole(own) || !(pictureW > 0) || !(pictureH > 0) || out.empty()) return out;
    const std::vector<Sample> columns = Along(left, pictureW, width, own.width), rows = Along(top, pictureH, height, own.height);
    static constexpr uint8_t kNothing[4]{};
    const auto at = [&](int x, int y) {
        x -= own.left, y -= own.top;
        return x < 0 || y < 0 || x >= own.areaWidth || y >= own.areaHeight ? kNothing : &own.pixels[((size_t)y * own.areaWidth + x) * 4];
    };
    for (int y = 0; y < height; ++y) {
        const Sample &r = rows[(size_t)y];
        if (!r.inside || r.b < own.top || r.a >= own.top + own.areaHeight) continue;
        uint8_t *to = &out[(size_t)y * width * 4];
        for (int x = 0; x < width; ++x) {
            const Sample &c = columns[(size_t)x];
            if (!c.inside || c.b < own.left || c.a >= own.left + own.areaWidth) continue;
            const uint8_t *p = at(c.a, r.a), *q = at(c.b, r.a), *s = at(c.a, r.b), *t = at(c.b, r.b);
            for (int k = 0; k < 4; ++k) {
                const float upper = p[k] + (q[k] - p[k]) * c.t, lower = s[k] + (t[k] - s[k]) * c.t;
                to[x * 4 + k] = (uint8_t)(upper + (lower - upper) * r.t + 0.5f);
            }
        }
    }
    return out;
}

void TakeOff(uint8_t *drawn, const uint8_t *own, size_t pixels) {
    for (size_t i = 0; i < pixels; ++i, drawn += 4, own += 4) {
        const int left = 255 - own[3];
        for (int c = 0; c < 3 && left > 1 && (own[c] || own[3]); ++c)
            drawn[c] = (uint8_t)std::clamp(((drawn[c] - own[c]) * 255 + left / 2) / left, 0, 255);
    }
}

void LayOver(uint8_t *drawn, const uint8_t *own, size_t pixels) {
    for (size_t i = 0; i < pixels; ++i, drawn += 4, own += 4)
        for (int c = 0; c < 3; ++c) drawn[c] = (uint8_t)std::min(255u, own[c] + (drawn[c] * (255u - own[3]) + 127) / 255);
}

std::vector<uint8_t> Place(const files::Shape &shape, double left, double top, double pictureW, double pictureH, int width, int height) {
    std::vector<uint8_t> out((size_t)std::max(0, width) * std::max(0, height), 0);
    if (shape.own || shape.width < 1 || shape.height < 1 || shape.pixels.size() != (size_t)shape.width * shape.height || !(pictureW > 0) ||
        !(pictureH > 0) || out.empty())
        return out;
    const std::vector<Sample> columns = Along(left, pictureW, width, shape.width), rows = Along(top, pictureH, height, shape.height);
    for (int y = 0; y < height; ++y) {
        const Sample &r = rows[(size_t)y];
        if (!r.inside) continue;
        const uint8_t *upper = &shape.pixels[(size_t)r.a * shape.width], *lower = &shape.pixels[(size_t)r.b * shape.width];
        uint8_t *to = &out[(size_t)y * width];
        for (int x = 0; x < width; ++x) {
            const Sample &c = columns[(size_t)x];
            if (!c.inside) continue;
            const float p = upper[c.a] + (upper[c.b] - upper[c.a]) * c.t;
            const float q = lower[c.a] + (lower[c.b] - lower[c.a]) * c.t;
            to[x] = (uint8_t)(p + (q - p) * r.t + 0.5f);
        }
    }
    return out;
}

namespace {

// `v` / 255, rounded, for v up to 255 * 255.
uint8_t Over255(unsigned v) { return (uint8_t)((v + 127) / 255); }

}  // namespace

void Cover(uint8_t *drawn, const uint8_t *wallpaper, const uint8_t *shape, size_t pixels) {
    for (size_t i = 0; i < pixels; ++i, drawn += 4, wallpaper += 4) {
        const unsigned s = shape[i];
        if (!s) continue;
        for (int c = 0; c < 3; ++c) drawn[c] = Over255(wallpaper[c] * s + drawn[c] * (255 - s));
    }
}

void CutOut(uint8_t *premultiplied, const uint8_t *shape, size_t pixels) {
    for (size_t i = 0; i < pixels; ++i, premultiplied += 4) {
        const unsigned s = shape[i];
        if (!s) continue;
        for (int c = 0; c < 4; ++c) premultiplied[c] = Over255(premultiplied[c] * (255 - s));
    }
}

}  // namespace animelogon::layers
