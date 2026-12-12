// Frames put in memory shared with the settings page (app/src/framepixels.h): whatever is passed over several
// bytes at a time comes out as each pixel worked out by itself, and where each part lies is said as it is.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "animelogon/text.h"

#include "framepixels.h"
#include "pace.h"

using namespace animelogon;

namespace {

// Runs of nothing, of what wholly covers and of what covers in part, light beyond the cover among them, so that
// they begin and end at even and odd places.
std::vector<uint8_t> Pixels(size_t count, bool premultiplied) {
    std::vector<uint8_t> p(count * 4);
    uint32_t seed = 4711;
    const auto next = [&] { return (seed = seed * 1664525u + 1013904223u) >> 16; };
    for (size_t i = 0; i < count;) {
        const unsigned kind = next() % 4;
        for (size_t run = 1 + next() % 7; run && i < count; --run, ++i) {
            const unsigned a = kind == 0 ? 0 : kind == 1 ? 255 : next() % 256;
            for (int c = 0; c < 3; ++c) p[i * 4 + c] = (uint8_t)(kind == 0 ? 0 : next() % (premultiplied ? a + 1 : 256));
            p[i * 4 + 3] = (uint8_t)a;
        }
    }
    return p;
}

int Dark(int v, float brightness) { return brightness >= 1.0f ? v : std::min(255, (int)(v * brightness + 0.5f)); }

}  // namespace

TEST(FramePixelsAreStraightWhateverLiesBeside) {
    constexpr UINT kWidth = 97, kHeight = 31;
    const std::vector<uint8_t> from = Pixels((size_t)kWidth * kHeight, true);
    for (const RECT &box : {RECT{0, 0, kWidth, kHeight}, RECT{3, 2, 90, 30}, RECT{5, 5, 6, 6}})
        for (const float brightness : {1.0f, 0.6f})
            for (const bool opaque : {false, true}) {
                std::vector<uint8_t> to((size_t)(box.right - box.left) * (box.bottom - box.top) * 4 + 4, 0xA5);
                app::Straight(from.data(), kWidth, box, to.data(), brightness, opaque);
                size_t wrong = 0, at = 0;
                for (LONG y = box.top; y < box.bottom; ++y)
                    for (LONG x = box.left; x < box.right; ++x, at += 4) {
                        const uint8_t *p = &from[((size_t)y * kWidth + x) * 4];
                        const int a = opaque ? 255 : p[3];
                        for (int c = 0; c < 3; ++c) wrong += to[at + c] != (a ? Dark((p[2 - c] * 255 + a / 2) / a, brightness) : 0);
                        wrong += to[at + 3] != a;
                    }
                CHECK(wrong == 0);
                CHECK(to[at] == 0xA5);  // nothing is written past its end
            }
}

TEST(FramePiecesKeepTheirCoverAndTheirLight) {
    for (const size_t count : {(size_t)3007, (size_t)3008})
        for (const float brightness : {1.0f, 0.6f})
            for (const bool premultiplied : {false, true}) {
                scene::PiecePixels piece;
                piece.area = {0, 0, (LONG)count, 1};
                piece.bgra = Pixels(count, premultiplied);
                std::vector<uint8_t> over(count * 4 + 4, 0xA5), light(count * 4 + 4, 0xA5);
                const bool any = app::Split(piece, brightness, over.data(), light.data());
                // Light within its cover is all in the first picture.
                CHECK(any == !premultiplied);
                size_t wrong = 0;
                for (size_t i = 0; i < count; ++i) {
                    const uint8_t *p = &piece.bgra[i * 4];
                    const int a = p[3];
                    for (int c = 0; c < 3; ++c) {
                        const int v = Dark(p[2 - c], brightness);
                        wrong += over[i * 4 + c] != (a ? (std::min(v, a) * 255 + a / 2) / a : 0);
                        if (any) wrong += light[i * 4 + c] != std::max(0, v - a);
                    }
                    wrong += over[i * 4 + 3] != a;
                    if (any) wrong += light[i * 4 + 3] != 255;
                }
                CHECK(wrong == 0);
                CHECK(over[count * 4] == 0xA5 && light[count * 4] == 0xA5);
                if (!any) CHECK(light[0] == 0xA5);
            }
}

// The next frame of what is drawn in steps is asked for once the next step has begun, not a step's length later,
// which falls within the same step now and then.
TEST(FramesAreAskedForOncePerStep) {
    for (const int rate : {15, 30, 60})
        for (const double took : {2.0, 9.0}) {
            double asked = 12345.6;
            long long last = -1;
            int missed = 0;
            for (int i = 0; i < 1000; ++i) {
                const long long step = (long long)std::floor((asked + took) * rate / 1000);
                if (last >= 0) missed += step != last + 1;
                last = step;
                asked += app::Pace::Next(asked, asked + took, rate);
            }
            CHECK(missed == 0);
        }
}

TEST(FramesSayWhereEachPartLies) {
    plugin::Layers frame;
    frame.width = 40, frame.height = 20;
    frame.back.assign(40 * 20 * 4, 100);
    scene::PiecePixels piece;
    piece.area = {4, 3, 14, 8};
    piece.bgra.assign(10 * 5 * 4, 0);
    for (size_t i = 0; i < piece.bgra.size(); i += 4) piece.bgra[i] = 200, piece.bgra[i + 3] = 50;
    frame.pieces = {piece};
    const app::FrameLook look;
    std::vector<uint8_t> to(app::FrameRoom(frame, look) + 1, 0xA5);
    const std::string said = app::LayFrame(frame, look, 7, to.data());
    CHECK(said == "{\"token\":7,\"width\":40,\"height\":20,\"box\":null,\"pieces\":[{\"x\":4,\"y\":3,\"width\":10,\"height\":5,\"offset\":3200,\"light\":3400}],\"front\":null}");
    CHECK(to[0] == 100 && to[3] == 255);
    CHECK(to[3200 + 2] == 255 && to[3200 + 3] == 50);   // blue, as far as it covers
    CHECK(to[3400 + 2] == 150 && to[3400 + 3] == 255);  // and the light beyond
    CHECK(to.back() == 0xA5);

    // Blurred, the piece reaches further than it did, and there is room for that.
    app::FrameLook soft;
    soft.blur = 5.0f;
    std::vector<uint8_t> blurred(app::FrameRoom(frame, soft) + 1, 0xA5);
    CHECK(app::LayFrame(frame, soft, 7, blurred.data()).find("\"offset\":3200") != std::string::npos);
    CHECK(blurred.size() > to.size() && blurred.back() == 0xA5);

    // Characters by themselves, over a frame and on their own.
    frame.pieces.clear();
    frame.front.assign(40 * 20 * 4, 0);
    std::fill_n(&frame.front[(5 * 40 + 8) * 4], 4 * 4, (uint8_t)255);
    const std::string front = app::LayFrame(frame, look, 8, to.data());
    CHECK(front.find("\"front\":{\"offset\":3200,\"width\":4,\"height\":1,\"box\":[0.20000,0.25000,0.30000,0.30000]}") != std::string::npos);
    CHECK(to[3200] == 255 && to[3200 + 15] == 255);
    frame.back = frame.front;
    app::FrameLook alone;
    alone.characters = true;
    CHECK(app::LayFrame(frame, alone, 9, to.data()) == "{\"token\":9,\"width\":4,\"height\":1,\"box\":[0.20000,0.25000,0.30000,0.30000],\"front\":null}");
}
