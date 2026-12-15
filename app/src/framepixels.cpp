#include "framepixels.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "animelogon/settings.h"
#include "animelogon/text.h"

#include "parts.h"
#include "pictures.h"

using namespace animelogon;

namespace app {

namespace {

// Two pixels B G R A at once, as they lie in memory.
constexpr uint64_t kCover = 0xFF000000FF000000ull, kGreen = 0x0000FF000000FF00ull, kLowest = 0x000000FF000000FFull;
// Their red and blue changed over: R G B A.
uint64_t Turned(uint64_t two) { return (two & (kCover | kGreen)) | ((two >> 16) & kLowest) | ((two & kLowest) << 16); }

// By cover and light, the straight colour; nothing where there is no cover.
const uint8_t *StraightTable() {
    static const std::vector<uint8_t> table = [] {
        std::vector<uint8_t> t(256 * 256);
        for (unsigned a = 1; a < 256; ++a)
            for (unsigned v = 0; v < 256; ++v) t[a * 256 + v] = (uint8_t)((std::min(v, a) * 255 + a / 2) / a);
        return t;
    }();
    return table.data();
}

// What ApplyBrightness makes of each colour.
std::array<uint8_t, 256> Darkened(float brightness) {
    std::array<uint8_t, 256> table;
    for (int v = 0; v < 256; ++v) table[v] = brightness >= 1.0f ? (uint8_t)v : (uint8_t)std::min(255, (int)(v * brightness + 0.5f));
    return table;
}

// Where a part of a frame `width` x `height` goes, in fractions of it, as JSON.
std::wstring BoxJson(const RECT &r, UINT width, UINT height) {
    return Format(L"[%.5f,%.5f,%.5f,%.5f]", (double)r.left / width, (double)r.top / height, (double)r.right / width, (double)r.bottom / height);
}

}  // namespace

void Straight(const uint8_t *from, UINT width, const RECT &box, uint8_t *to, float brightness, bool opaque) {
    const bool bright = brightness >= 1.0f;
    const std::array<uint8_t, 256> dark = Darkened(brightness);
    const uint8_t *const straight = StraightTable();
    const LONG wide = box.right - box.left;
    for (LONG y = box.top; y < box.bottom; ++y) {
        const uint8_t *p = from + ((size_t)y * width + box.left) * 4;
        LONG x = 0;
        if (opaque && bright) {
            for (; x + 1 < wide; x += 2, p += 8, to += 8) {
                uint64_t two;
                memcpy(&two, p, 8);
                two = Turned(two) | kCover;
                memcpy(to, &two, 8);
            }
        }
        while (x < wide) {
            if (!opaque && x + 1 < wide) {
                uint64_t two;
                memcpy(&two, p, 8);
                const uint64_t cover = two & kCover;
                if (!cover || (cover == kCover && bright)) {
                    two = cover ? Turned(two) : 0;
                    memcpy(to, &two, 8);
                    x += 2, p += 8, to += 8;
                    continue;
                }
            }
            const uint8_t a = opaque ? 255 : p[3], *const row = straight + a * 256;
            to[0] = dark[row[p[2]]];
            to[1] = dark[row[p[1]]];
            to[2] = dark[row[p[0]]];
            to[3] = a;
            ++x, p += 4, to += 4;
        }
    }
}

bool Split(const scene::PiecePixels &piece, float brightness, uint8_t *over, uint8_t *light) {
    const bool bright = brightness >= 1.0f;
    const std::array<uint8_t, 256> dark = Darkened(brightness);
    const uint8_t *const straight = StraightTable(), *const from = piece.bgra.data(), *const end = from + piece.bgra.size();
    bool any = false;
    for (const uint8_t *p = from; p < end;) {
        if (end - p >= 8) {
            uint64_t two;
            memcpy(&two, p, 8);
            if (!two || (bright && (two & kCover) == kCover)) {
                two = Turned(two);
                memcpy(over, &two, 8);
                p += 8, over += 8;
                continue;
            }
        }
        const uint8_t a = p[3], r = dark[p[2]], g = dark[p[1]], b = dark[p[0]], *const row = straight + a * 256;
        over[0] = row[r];
        over[1] = row[g];
        over[2] = row[b];
        over[3] = a;
        any |= r > a || g > a || b > a;
        p += 4, over += 4;
    }
    if (!any) return false;
    for (const uint8_t *p = from; p < end;) {
        if (end - p >= 8) {
            uint64_t two;
            memcpy(&two, p, 8);
            // Nothing there, or nothing beyond what wholly covers.
            if (!two || (two & kCover) == kCover) {
                memcpy(light, &kCover, 8);
                p += 8, light += 8;
                continue;
            }
        }
        for (int c = 0; c < 3; ++c) light[c] = (uint8_t)std::max(0, dark[p[2 - c]] - p[3]);
        light[3] = 255;
        p += 4, light += 4;
    }
    return true;
}

namespace {

// Whether a frame comes as a plugin's picture with a cover its pieces are made of.
bool Covered(const plugin::Layers &frame, const FrameLook &look) {
    if (look.characters || look.coverings.empty()) return false;
    return std::all_of(look.coverings.begin(), look.coverings.end(), [&](const Covering &c) {
        return frame.cover[ChannelAt(std::max(c.of, c.above)).picture].size() == (size_t)frame.width * frame.height * 4;
    });
}

// How far a pixel is a piece's (parts.h CoveredBy), by its two channels.
const std::vector<uint8_t> &CoverTable() {
    static const std::vector<uint8_t> all = [] {
        std::vector<uint8_t> table(256 * 256);
        for (int above = 0; above < 256; ++above)
            for (int of = 0; of < 256; ++of) table[(size_t)above * 256 + of] = CoveredBy(of, above);
        return table;
    }();
    return all;
}

}  // namespace

size_t FrameRoom(const plugin::Layers &frame, const FrameLook &look) {
    const size_t plane = (size_t)frame.width * frame.height * 4;
    size_t room = plane * 2;
    if (Covered(frame, look)) room += plane * look.coverings.size();
    // Blurred, a piece reaches further than it did: at most over the whole frame.
    for (const scene::PiecePixels &p : frame.pieces) room += (look.has || look.blur <= 0.0f ? p.bgra.size() : plane) * 2;
    return room;
}

std::string LayFrame(const plugin::Layers &frame, const FrameLook &look, int token, uint8_t *to) {
    const UINT width = (UINT)frame.width, height = (UINT)frame.height;
    const size_t plane = (size_t)width * height * 4;
    if (look.characters) {
        const RECT r = Visible(frame.back.data(), width, height);
        Straight(frame.back.data(), width, r, to, 1.0f, false);
        return ToUtf8(Format(L"{\"token\":%d,\"width\":%ld,\"height\":%ld,\"box\":", token, r.right - r.left, r.bottom - r.top) + BoxJson(r, width, height) +
                      L",\"front\":null}");
    }
    const float brightness = look.has ? 1.0f : look.brightness;
    if (Covered(frame, look)) {
        // The picture as it is shown, and again for each piece where that covers, as straight colours: they are the
        // picture's own. Its cover is blurred as the picture is, and the pieces made of that.
        Straight(frame.back.data(), width, RECT{0, 0, (LONG)width, (LONG)height}, to, brightness, true);
        std::vector<uint8_t> soft[pluginipc::kCovers];
        if (!look.has && look.blur > 0.0f) {
            BlurWallpaper(to, width, height, look.blur, look.wall);
            for (size_t n = 0; n < pluginipc::kCovers; ++n) {
                soft[n] = frame.cover[n];
                if (!soft[n].empty()) BlurWallpaper(soft[n].data(), width, height, look.blur, look.wall, true);
            }
        }
        const auto channel = [&](int c) {
            const CoverChannel at = ChannelAt(c);
            return (soft[at.picture].empty() ? frame.cover : soft)[at.picture].data() + at.byte;
        };
        const std::vector<uint8_t> &table = CoverTable();
        std::wstring json = Format(L"{\"token\":%d,\"width\":%u,\"height\":%u,\"box\":null,\"pieces\":[", token, width, height);
        size_t at = plane;
        for (size_t k = 0; k < look.coverings.size(); ++k) {
            const Covering &c = look.coverings[k];
            const uint8_t *const of = channel(c.of), *const above = c.above < 0 ? nullptr : channel(c.above);
            // By the byte a pixel of the frame begins at.
            const auto covers = [&](size_t p) { return table[(above ? (size_t)above[p] * 256 : 0) + of[p]]; };
            RECT box{(LONG)width, (LONG)height, 0, 0};
            for (LONG y = 0; y < (LONG)height; ++y) {
                const size_t row = (size_t)y * width * 4;
                LONG left = 0, right = (LONG)width;
                while (left < right && !covers(row + (size_t)left * 4)) ++left;
                if (left == right) continue;
                while (!covers(row + (size_t)(right - 1) * 4)) --right;
                box = {std::min(box.left, left), std::min(box.top, y), std::max(box.right, right), y + 1};
            }
            if (box.right <= box.left) box = {};
            uint8_t *out = to + at;
            for (LONG y = box.top; y < box.bottom; ++y) {
                size_t p = ((size_t)y * width + box.left) * 4;
                for (LONG x = box.left; x < box.right; ++x, p += 4, out += 4) {
                    memcpy(out, to + p, 3);
                    out[3] = covers(p);
                }
            }
            json += Format(L"%s{\"x\":%ld,\"y\":%ld,\"width\":%ld,\"height\":%ld,\"offset\":%llu,\"light\":-1}", k ? L"," : L"", box.left, box.top,
                           box.right - box.left, box.bottom - box.top, (unsigned long long)at);
            at += (size_t)(box.right - box.left) * (box.bottom - box.top) * 4;
        }
        return ToUtf8(json + L"],\"front\":null}");
    }
    // Blurred, a frame and its pieces are blurred together, after they are darkened.
    const bool together = !look.has && look.blur > 0.0f && !frame.pieces.empty();
    std::vector<uint8_t> back;
    std::vector<scene::PiecePixels> pieces;
    if (together) {
        back = frame.back;
        pieces = frame.pieces;
        ApplyBrightness(back.data(), back.size() / 4, 4, brightness);
        for (scene::PiecePixels &p : pieces) ApplyBrightness(p.bgra.data(), p.bgra.size() / 4, 4, brightness);
        BlurFrame(&back, &pieces, width, height, look.blur, look.wall);
    }
    Straight(together ? back.data() : frame.back.data(), width, RECT{0, 0, (LONG)width, (LONG)height}, to, together ? 1.0f : brightness, true);
    if (!look.has && !together) BlurWallpaper(to, width, height, look.blur, look.wall);
    std::wstring json = Format(L"{\"token\":%d,\"width\":%u,\"height\":%u,\"box\":null,\"pieces\":[", token, width, height);
    // Each piece, and what it gives beyond what it covers, where in the frame they go.
    size_t at = plane;
    bool first = true;
    for (const scene::PiecePixels &p : together ? pieces : frame.pieces) {
        const bool light = Split(p, together ? 1.0f : brightness, to + at, to + at + p.bgra.size());
        json += Format(L"%s{\"x\":%ld,\"y\":%ld,\"width\":%ld,\"height\":%ld,\"offset\":%llu,\"light\":%lld}", first ? L"" : L",", p.area.left, p.area.top,
                       p.area.right - p.area.left, p.area.bottom - p.area.top, (unsigned long long)at, light ? (long long)(at + p.bgra.size()) : -1ll);
        at += p.bgra.size() * 2;
        first = false;
    }
    json += L"],\"front\":";
    if (frame.front.empty()) return ToUtf8(json + L"null}");
    // The characters again, alone, for the page to lay over the components: as dark as the theme's brightness makes
    // the frame under them, and not blurred (presenter.cpp).
    const RECT r = Visible(frame.front.data(), width, height);
    Straight(frame.front.data(), width, r, to + plane, look.brightness, false);
    return ToUtf8(json + Format(L"{\"offset\":%zu,\"width\":%ld,\"height\":%ld,\"box\":", plane, r.right - r.left, r.bottom - r.top) +
                  BoxJson(r, width, height) + L"}}");
}

}  // namespace app
