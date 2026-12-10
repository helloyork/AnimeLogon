// Areas of a picture made by hand (animelogon/paint.h), on pictures made here: the brush, with and without
// keeping to edges, picking, changes to a whole area, and what a cut-out becomes.
#include "check.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include "../common/src/paint_flow.h"
#include "animelogon/draw.h"
#include "animelogon/paint.h"
using namespace animelogon;
using paint::Brush;
using paint::Point;

namespace {

using Pixels = scenedraft::Pixels;
struct Rgb {
    int r, g, b, a = 255;
};

Pixels Mask(int w, int h, int fill = 0) { return {scenedraft::Format::Mask, w, h, std::vector<uint8_t>((size_t)w * h, (uint8_t)fill)}; }
// A picture of these colours, each pixel off by up to `noise` as a JPEG's are.
scenedraft::PixelsRef Picture(int w, int h, const std::function<Rgb(double, double)> &color, int noise = 4) {
    auto p = std::make_shared<Pixels>(Pixels{scenedraft::Format::Color, w, h, std::vector<uint8_t>((size_t)w * h * 4)});
    draw::Source random(7);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Rgb c = color(x + 0.5, y + 0.5);
            const int off = noise ? (int)random.Below((size_t)(2 * noise + 1)) - noise : 0;
            uint8_t *to = &p->bytes[((size_t)y * w + x) * 4];
            to[0] = (uint8_t)std::clamp(c.b + off, 0, 255);
            to[1] = (uint8_t)std::clamp(c.g + off, 0, 255);
            to[2] = (uint8_t)std::clamp(c.r + off, 0, 255);
            to[3] = (uint8_t)c.a;
        }
    return p;
}
int At(const Pixels &m, int x, int y) { return m.bytes[(size_t)y * m.width + x]; }
bool Same(const RECT &a, const RECT &b) { return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom; }
bool Within(const RECT &a, const RECT &b) { return a.right <= a.left || (a.left >= b.left && a.top >= b.top && a.right <= b.right && a.bottom <= b.bottom); }
constexpr Rgb kHair{96, 60, 44}, kSky{120, 160, 220};

// Paints the points, `next` saying how many come with each message.
Pixels Painted(Pixels mask, const Brush &brush, const std::vector<Point> &points, const paint::GuideRef &guide, const std::function<size_t()> &next) {
    paint::Stroke stroke(&mask, brush, guide);
    for (size_t i = 0; i < points.size();) {
        const size_t n = std::min(points.size() - i, next());
        stroke.Add(points.data() + i, n);
        i += n;
    }
    stroke.End();
    return mask;
}
Pixels Painted(Pixels mask, const Brush &brush, const std::vector<Point> &points, const paint::GuideRef &guide = nullptr) {
    return Painted(std::move(mask), brush, points, guide, [&] { return points.size(); });
}
std::vector<Point> Scribble(draw::Source &random, int w, int h, size_t count) {
    std::vector<Point> p{{(double)random.Below((size_t)w), (double)random.Below((size_t)h), 1}};
    for (size_t i = 1; i < count; ++i)
        p.push_back({p.back().x + (double)random.Below(41) - 20, p.back().y + (double)random.Below(41) - 20, 0.2 + (double)random.Below(80) / 100});
    return p;
}
// How far two masks agree on what is inside, from 0 to 1.
double Overlap(const Pixels &a, const std::function<bool(double, double)> &inside) {
    size_t both = 0, either = 0;
    for (int y = 0; y < a.height; ++y)
        for (int x = 0; x < a.width; ++x) {
            const bool p = At(a, x, y) > 127, q = inside(x + 0.5, y + 0.5);
            both += p && q;
            either += p || q;
        }
    return either ? (double)both / (double)either : 1;
}

}  // namespace

TEST(PaintStrokeHasNeitherGapsNorBeads) {
    Brush brush;
    brush.radius = 12;
    for (double softness : {0.0, 0.5, 1.0}) {
        brush.softness = softness;
        // The same way as two points a fast hand leaves and as one point a pixel.
        std::vector<Point> slow;
        for (int x = 30; x <= 270; ++x) slow.push_back({(double)x, 40.25, 1});
        const Pixels fast = Painted(Mask(300, 80), brush, {{30, 40.25}, {270, 40.25}}), same = Painted(Mask(300, 80), brush, slow);
        int apart = 0, uneven = 0;
        for (size_t i = 0; i < fast.bytes.size(); ++i) apart = std::max(apart, std::abs(fast.bytes[i] - same.bytes[i]));
        for (int y = 0; y < 80; ++y)
            for (int x = 50; x < 250; ++x) uneven = std::max(uneven, std::abs(At(same, x, y) - At(same, 150, y)));
        CHECK(apart <= 2);
        CHECK(uneven <= 1);
        CHECK(At(fast, 150, 40) == 255 || softness == 1.0);
        CHECK(At(fast, 150, 53) == 0);
    }
}

TEST(PaintStrokeGoesNoFurtherThanItsStrengthWhereItCrossesItself) {
    Brush brush;
    brush.radius = 10;
    brush.softness = 0;
    brush.strength = 0.5;
    const std::vector<Point> cross{{20, 50}, {80, 50}, {80, 20}, {50, 20}, {50, 80}};
    const Pixels m = Painted(Mask(100, 100), brush, cross);
    CHECK(*std::max_element(m.bytes.begin(), m.bytes.end()) == 128);
    CHECK(At(m, 50, 50) == 128);
    brush.erase = true;
    const Pixels e = Painted(Mask(100, 100, 255), brush, cross);
    CHECK(At(e, 50, 50) == 127);
    CHECK(At(e, 5, 5) == 255);
}

TEST(PaintPressureChangesSizeAndStrength) {
    Brush brush;
    brush.radius = 20;
    brush.softness = 0;
    brush.pressureSize = 1;
    const Pixels m = Painted(Mask(300, 80), brush, {{40, 40, 0.2}, {260, 40, 1}});
    const auto wide = [&](int x) {
        int n = 0;
        for (int y = 0; y < 80; ++y) n += At(m, x, y) > 127;
        return n;
    };
    CHECK(wide(50) < 16 && wide(250) > 32);
    for (int x = 51; x < 250; ++x) CHECK(wide(x) >= wide(x - 1));
    brush.pressureSize = 0;
    brush.pressureStrength = 1;
    const Pixels s = Painted(Mask(100, 100), brush, {{50, 50, 0.5}});
    CHECK(At(s, 50, 50) == 128);
}

TEST(PaintStrokeIsTheSameHoweverItsPointsAreDivided) {
    const auto picture = Picture(400, 300, [](double x, double y) { return x + 30 * std::sin(y / 25) < 200 ? kHair : kSky; });
    const paint::GuideRef guide = paint::MakeGuide(picture, 400, 300);
    draw::Source random(3);
    const std::vector<Point> points = Scribble(random, 400, 300, 200);
    for (double keep : {0.0, 0.5}) {
        Brush brush;
        brush.radius = 18;
        brush.softness = 0.4;
        brush.keep = keep;
        brush.pressureSize = 0.5;
        const Pixels whole = Painted(Mask(400, 300), brush, points, guide);
        CHECK(Painted(Mask(400, 300), brush, points, guide, [] { return (size_t)1; }).bytes == whole.bytes);
        for (int i = 0; i < 3; ++i) CHECK(Painted(Mask(400, 300), brush, points, guide, [&] { return 1 + random.Below(17); }).bytes == whole.bytes);
        CHECK(std::count(whole.bytes.begin(), whole.bytes.end(), (uint8_t)0) < (ptrdiff_t)whole.bytes.size());
    }
}

TEST(PaintStrokeSaysExactlyWhatItTouched) {
    const auto picture = Picture(300, 200, [](double x, double) { return x < 150 ? kHair : kSky; });
    const paint::GuideRef guide = paint::MakeGuide(picture, 300, 200);
    for (double keep : {0.0, 0.6}) {
        Brush brush;
        brush.radius = 14;
        brush.keep = keep;
        Pixels mask = Mask(300, 200);
        const Pixels before = mask;
        paint::Stroke stroke(&mask, brush, guide);
        for (int i = 0; i < 40; ++i) {
            const Pixels was = mask;
            const Point p{60.0 + 4 * i, 100 + 40 * std::sin(i / 5.0), 1};
            const RECT said = stroke.Add(&p, 1);
            CHECK(Within(paint::Changed(was, mask), said));
        }
        const Pixels was = mask;
        const RECT last = stroke.End();
        CHECK(Within(paint::Changed(was, mask), last));
        CHECK(Same(stroke.Touched(), paint::Changed(before, mask)));
        // Nothing more after the release.
        const Pixels after = mask;
        const Point more{10, 10, 1};
        CHECK(stroke.Add(&more, 1).right == 0 && mask.bytes == after.bytes);
    }
}

TEST(PaintFiveHundredStrokesAreTakenBackByteForByte) {
    const auto picture = Picture(640, 360, [](double x, double y) { return std::hypot(x - 300, y - 180) < 120 ? kHair : kSky; });
    const paint::GuideRef guide = paint::MakeGuide(picture, 640, 360);
    draw::Source random(11);
    Pixels mask = Mask(640, 360);
    for (uint8_t &v : mask.bytes) v = (uint8_t)random.Below(256);
    const Pixels first = mask;
    std::vector<paint::Patch> undo;
    size_t kept = 0;
    for (int i = 0; i < 500; ++i) {
        Brush brush;
        brush.radius = 2 + (double)random.Below(30);
        brush.softness = (double)random.Below(11) / 10;
        brush.strength = 0.3 + (double)random.Below(8) / 10;
        brush.erase = random.Below(2) != 0;
        brush.keep = i % 4 ? 0 : 0.5;
        const std::vector<Point> points = Scribble(random, 640, 360, 12);
        paint::Stroke stroke(&mask, brush, guide);
        stroke.Add(points.data(), points.size());
        stroke.End();
        undo.push_back(stroke.Before());
        kept += undo.back().bytes.size();
    }
    const Pixels last = mask;
    for (size_t i = undo.size(); i--;) CHECK(paint::Swap(&mask, &undo[i]));
    CHECK(mask.bytes == first.bytes);
    for (paint::Patch &p : undo) CHECK(paint::Swap(&mask, &p));
    CHECK(mask.bytes == last.bytes);
    // A step keeps the rectangle it touched, not the mask.
    CHECK(kept < 500 * mask.bytes.size() / 4);
}

TEST(PaintKeepingToEdgesLeavesTheSky) {
    // A lock of hair narrower than the brush, its edge leaning; a step of shade within it.
    const auto hair = [](double x, double y) { return x > 100 + y / 8 && x < 130 + y / 8; };
    const auto picture = Picture(300, 300, [&](double x, double y) { return hair(x, y) ? (y < 150 ? kHair : Rgb{84, 52, 38}) : kSky; });
    const paint::GuideRef guide = paint::MakeGuide(picture, 300, 300);
    Brush brush;
    brush.radius = 40;
    brush.softness = 0;
    // The way wanders off the lock and back.
    const std::vector<Point> way{{120, 40}, {124, 80}, {142, 120}, {134, 160}, {128, 200}, {147, 250}};
    const Pixels wide = Painted(Mask(300, 300), brush, way, guide);
    CHECK(At(wide, 100, 100) == 255);
    brush.keep = 0.5;
    const Pixels kept = Painted(Mask(300, 300), brush, way, guide);
    size_t sky = 0, missed = 0;
    for (int y = 40; y < 250; ++y)
        for (int x = 0; x < 300; ++x) {
            const double in = std::min(x - (100 + y / 8.0), (130 + y / 8.0) - x);
            if (in < -2) sky += At(kept, x, y) > 8;
            if (in > 2) missed += At(kept, x, y) < 247;
        }
    CHECK(sky == 0);
    CHECK(missed == 0);
}

TEST(PaintErasingKeepsToEdgesToo) {
    // A strand of sky three pixels wide between two locks, all of it painted: the sky is taken away, the hair stays.
    const auto sky = [](double x) { return x > 149 && x < 152; };
    const auto picture = Picture(300, 200, [&](double x, double) { return sky(x) ? kSky : kHair; });
    const paint::GuideRef guide = paint::MakeGuide(picture, 300, 200);
    Brush brush;
    brush.radius = 25;
    brush.softness = 0;
    brush.erase = true;
    brush.keep = 0.5;
    const Pixels m = Painted(Mask(300, 200, 255), brush, {{150.5, 30}, {150.5, 170}}, guide);
    for (int y = 40; y < 160; ++y) {
        CHECK(At(m, 150, y) < 8);
        CHECK(At(m, 146, y) > 247 && At(m, 155, y) > 247);
    }
}

TEST(PaintSmallHolesAreClosedAndGapsAreNot) {
    const auto bubble = [](double x, double y) { return std::hypot(x - 100, y - 100) < 6; };
    // Between strands, open at the bottom of the brush's reach.
    const auto gap = [](double x, double y) { return x > 160 && x < 170 && y > 95; };
    const auto picture = Picture(300, 200, [&](double x, double y) { return bubble(x, y) ? Rgb{230, 240, 250} : gap(x, y) ? kSky : kHair; });
    const paint::GuideRef guide = paint::MakeGuide(picture, 300, 200);
    Brush brush;
    brush.radius = 30;
    brush.keep = 0.5;
    Pixels mask = Mask(300, 200);
    paint::Stroke stroke(&mask, brush, guide);
    const std::vector<Point> way{{60, 88}, {240, 88}};
    stroke.Add(way.data(), way.size());
    stroke.End();
    CHECK(At(mask, 100, 100) > 247);
    CHECK(At(mask, 165, 105) < 8);
    // Closing is part of the stroke: it is taken back with it.
    paint::Patch before = stroke.Before();
    CHECK(paint::Swap(&mask, &before));
    CHECK(mask.bytes == Mask(300, 200).bytes);
}

TEST(PaintSeesNothingInTransparentPixels) {
    // A cut-out of hair whose surroundings are transparent, with the hair's own colour left in them.
    const auto hair = [](double x, double y) { return std::hypot(x - 150, y - 100) < 50; };
    const auto picture = Picture(300, 200, [&](double x, double y) { return hair(x, y) ? (x < 150 ? kHair : kSky) : Rgb{kHair.r, kHair.g, kHair.b, 0}; });
    const paint::GuideRef guide = paint::MakeGuide(picture, 300, 200);
    Brush brush;
    brush.radius = 60;
    brush.keep = 0.5;
    const Pixels m = Painted(Mask(300, 200), brush, {{125, 80}, {125, 120}}, guide);
    CHECK(At(m, 125, 100) > 247 && At(m, 90, 100) == 0 && At(m, 175, 100) < 8);
    Pixels picked;
    CHECK(paint::Pick(*guide, {{{125, 100, true}, {175, 100, false}}, {}}, &picked));
    CHECK(Overlap(picked, [&](double x, double y) { return hair(x, y) && x < 150; }) > 0.97);
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 300; ++x)
            if (!hair(x + 0.5, y + 0.5)) CHECK(At(picked, x, y) == 0 && At(m, x, y) == 0);
    // Behind it, what flows in is the sky beside it and not the colour of what is not seen; what was clear stays so.
    paint::CutOut cut;
    CHECK(paint::Cut(*picture, picked, {}, &cut));
    const uint8_t *behind = &cut.behind.bytes[((size_t)100 * 300 + 130) * 4];
    CHECK(std::abs(behind[0] - kSky.b) < 24 && std::abs(behind[2] - kSky.r) < 24 && behind[3] == 255);
    CHECK(cut.behind.bytes[3] == 0);
}

TEST(PaintPicksWhatTheClicksMean) {
    const auto figure = [](double x, double y) { return std::hypot(x - 420, y - 260) < 130 || (std::abs(x - 420) < 24 && y > 260); };
    // A sky that shades off, and a figure of two colours.
    const auto picture = Picture(900, 560, [&](double x, double y) {
        return figure(x, y) ? (y < 250 ? kHair : Rgb{180, 40, 50}) : Rgb{(int)(60 + y / 8), (int)(110 + y / 10), 220};
    }, 6);
    const paint::GuideRef guide = paint::MakeGuide(picture, 900, 560);
    const paint::Picks clicks{{{420, 200, true}, {420, 330, true}, {100, 100, false}}, {}};
    Pixels m;
    CHECK(paint::Pick(*guide, clicks, &m));
    CHECK(m.width == 900 && m.height == 560 && m.format == scenedraft::Format::Mask);
    CHECK(Overlap(m, figure) > 0.985);
    // Any number of threads, the same bytes; and the same clicks again the same area.
    for (int threads : {1, 3, 8}) {
        Pixels again;
        CHECK(paint::Pick(*guide, clicks, &again, threads));
        CHECK(again.bytes == m.bytes);
    }
    // In a box, and in a box without a click; nothing comes from outside it.
    for (const auto &inside : {std::vector<paint::Click>{{420, 200, true}, {420, 330, true}}, std::vector<paint::Click>{}}) {
        Pixels boxed;
        CHECK(paint::Pick(*guide, {inside, {270, 110, 570, 560}}, &boxed));
        CHECK(Overlap(boxed, figure) > 0.97);
        CHECK(At(boxed, 200, 300) == 0);
    }
    // Nothing that is wanted was said.
    CHECK(!paint::Pick(*guide, {}, &m));
    CHECK(!paint::Pick(*guide, {{{100, 100, false}}, {}}, &m));
}

TEST(PaintChangesOnlyWhatOneClickMorePointsAt) {
    // A ring of hair round a face, a coat beside it, a small bow, and a sky.
    const auto face = [](double x, double y) { return std::hypot(x - 300, y - 200) < 60; };
    const auto hair = [&](double x, double y) { return std::hypot(x - 300, y - 200) < 110 && !face(x, y); };
    const auto coat = [&](double x, double y) { return std::abs(x - 300) < 160 && y > 300 && !hair(x, y); };
    const auto bow = [](double x, double y) { return std::hypot(x - 420, y - 130) < 16; };
    const auto eye = [](double x, double y) { return std::hypot(x - 280, y - 190) < 9; };
    const auto picture = Picture(900, 560, [&](double x, double y) {
        return eye(x, y) ? Rgb{20, 60, 60} : face(x, y) ? Rgb{250, 220, 200} : hair(x, y) ? kHair : coat(x, y) ? Rgb{180, 40, 50} : bow(x, y) ? Rgb{240, 200, 40} : Rgb{(int)(60 + y / 40), (int)(110 + y / 40), 220};
    }, 6);
    const paint::GuideRef guide = paint::MakeGuide(picture, 900, 560);
    std::vector<paint::Click> clicks;
    // An area made by hand: the coat and the hair.
    Pixels m = Mask(900, 560);
    for (int y = 0; y < 560; ++y)
        for (int x = 0; x < 900; ++x) m.bytes[(size_t)y * 900 + x] = coat(x + 0.5, y + 0.5) || hair(x + 0.5, y + 0.5) ? 255 : 0;
    const auto click = [&](double x, double y, bool inside) {
        clicks.push_back({x, y, inside});
        return paint::PickMore(*guide, clicks, &m);
    };
    CHECK(click(300, 200, true) && Overlap(m, [&](double x, double y) { return coat(x, y) || hair(x, y) || face(x, y); }) > 0.97);
    CHECK(At(m, 280, 190) == 255);  // the eye came with the face
    // What lies away from it keeps every byte, painted by hand as it may be.
    m.bytes[(size_t)500 * 900 + 300] = 77;
    const Pixels before = m;
    CHECK(click(420, 130, true) && At(m, 420, 130) == 255 && At(m, 460, 130) == 0 && At(m, 300, 500) == 77);
    size_t other = 0;
    for (int y = 0; y < 560; ++y)
        for (int x = 0; x < 900; ++x) other += std::hypot(x - 420, y - 130) > 40 && At(m, x, y) != At(before, x, y);
    CHECK(other == 0);
    CHECK(click(300, 200, false) && At(m, 300, 200) == 0 && At(m, 300, 110) == 255 && At(m, 300, 450) == 255 && At(m, 420, 130) == 255);
    // Where it already is as the click says, nothing changes.
    const Pixels same = m;
    CHECK(click(300, 450, true) && m.bytes == same.bytes && click(800, 100, false) && m.bytes == same.bytes);
    // Nothing yet, and a click on the sky with the other button: all but the sky. On any number of threads the same.
    const std::vector<paint::Click> sky{{800, 100, false}};
    Pixels all = Mask(900, 560);
    CHECK(paint::PickMore(*guide, sky, &all) && At(all, 800, 100) == 0 && At(all, 300, 450) == 255 && At(all, 300, 200) == 255);
    CHECK(Overlap(all, [&](double x, double y) { return coat(x, y) || hair(x, y) || face(x, y) || bow(x, y); }) > 0.96);
    for (int threads : {1, 3, 8}) {
        Pixels again = Mask(900, 560);
        CHECK(paint::PickMore(*guide, sky, &again, threads) && again.bytes == all.bytes);
    }
    CHECK(!paint::PickMore(*guide, {}, &all));
    Pixels little = Mask(90, 56);
    CHECK(!paint::PickMore(*guide, sky, &little));
}

TEST(PaintAnEdgeDrawnRoughlyIsLaidOntoThePictures) {
    const auto disc = [](double x, double y) { return std::hypot(x - 200, y - 150) < 80; };
    const auto picture = Picture(400, 300, [&](double x, double y) { return disc(x, y) ? kHair : kSky; });
    const paint::GuideRef guide = paint::MakeGuide(picture, 400, 300);
    Pixels m = Mask(400, 300);
    for (int y = 0; y < 300; ++y)
        for (int x = 0; x < 400; ++x) m.bytes[(size_t)y * 400 + x] = std::hypot(x - 203, y - 147) < 82 + 5 * std::sin(std::atan2(y - 150, x - 200) * 9) ? 255 : 0;
    CHECK(Overlap(m, disc) < 0.95);
    CHECK(paint::Refine(*guide, 12, &m));
    CHECK(Overlap(m, disc) > 0.985);
    Pixels other = Mask(10, 10);
    CHECK(!paint::Refine(*guide, 12, &other));
}

TEST(PaintAMaskMayHaveAnotherSizeThanThePicture) {
    const auto picture = Picture(800, 600, [](double x, double) { return x < 400 ? kHair : kSky; });
    const paint::GuideRef guide = paint::MakeGuide(picture, 200, 150);
    Brush brush;
    brush.radius = 30;
    brush.keep = 0.5;
    const Pixels m = Painted(Mask(200, 150), brush, {{85, 40}, {85, 110}}, guide);
    CHECK(At(m, 95, 75) > 247 && At(m, 104, 75) < 8);
    paint::CutOut cut;
    CHECK(paint::Cut(*picture, m, {}, &cut));
    CHECK(cut.behind.width == 800 && cut.area.right <= 408 && cut.area.right >= 392);
    // A guide of another size than the mask is not used, nor is one of no picture made.
    const Pixels plain = Painted(Mask(100, 100), brush, {{50, 50}}, guide);
    CHECK(At(plain, 60, 50) == 255);
    CHECK(!paint::MakeGuide(nullptr, 10, 10));
    CHECK(!paint::MakeGuide(std::make_shared<Pixels>(Mask(10, 10)), 10, 10));
    CHECK(!paint::MakeGuide(picture, 0, 10));
}

TEST(PaintJoinsAnAreaWithWhatIsThere) {
    Pixels area = Mask(4, 1), mask = Mask(4, 1);
    area.bytes = {0, 255, 0, 255};
    const std::vector<uint8_t> was{0, 0, 255, 255};
    const auto joined = [&](paint::Joining how) {
        mask.bytes = was;
        CHECK(paint::Join(area, how, &mask));
        return mask.bytes;
    };
    CHECK(joined(paint::Joining::Replace) == area.bytes);
    CHECK((joined(paint::Joining::Add) == std::vector<uint8_t>{0, 255, 255, 255}));
    CHECK((joined(paint::Joining::Remove) == std::vector<uint8_t>{0, 0, 255, 0}));
    CHECK((joined(paint::Joining::Both) == std::vector<uint8_t>{0, 0, 0, 255}));
    Pixels other = Mask(3, 1);
    CHECK(!paint::Join(area, paint::Joining::Add, &other));
}

TEST(PaintGrowsShrinksAndSoftensAnArea) {
    const auto disc = [](double radius) {
        Pixels m = Mask(200, 200);
        for (int y = 0; y < 200; ++y)
            for (int x = 0; x < 200; ++x) m.bytes[(size_t)y * 200 + x] = (uint8_t)(std::clamp(radius + 0.5 - std::hypot(x + 0.5 - 100, y + 0.5 - 100), 0.0, 1.0) * 255 + 0.5);
        return m;
    };
    const auto size = [](const Pixels &m) {
        double sum = 0;
        for (uint8_t v : m.bytes) sum += v / 255.0;
        return std::sqrt(sum / 3.14159265);
    };
    for (double by : {0.4, 1.0, 2.5, 7.0, 31.5}) {
        Pixels grown = disc(40), shrunk = disc(40);
        paint::Grow(&grown, by);
        CHECK(std::abs(size(grown) - 40 - by) < 0.5);
        Pixels one = disc(40);
        paint::Grow(&one, by, 1);
        CHECK(one.bytes == grown.bytes);
        paint::Shrink(&shrunk, by);
        CHECK(std::abs(size(shrunk) - 40 + by) < 0.5);
    }
    // What runs out of the picture is not drawn in from its border.
    Pixels half = Mask(100, 50);
    for (int y = 0; y < 50; ++y) std::fill_n(&half.bytes[(size_t)y * 100], 50, (uint8_t)255);
    paint::Shrink(&half, 10);
    CHECK(At(half, 0, 0) == 255 && At(half, 39, 25) == 255 && At(half, 40, 25) == 0);

    Pixels soft = disc(40);
    paint::Feather(&soft, 9);
    CHECK(std::abs(size(soft) - 40) < 0.3);
    CHECK(At(soft, 100, 100) == 255 && At(soft, 139, 100) > 90 && At(soft, 139, 100) < 165 && At(soft, 152, 100) == 0);
    Pixels one = disc(40);
    paint::Feather(&one, 9, 1);
    CHECK(one.bytes == soft.bytes);
}

TEST(PaintFillsHolesAndRemovesSpecks) {
    Pixels m = Mask(100, 100);
    const auto box = [&](int l, int t, int r, int b, int v) {
        for (int y = t; y < b; ++y) std::fill(m.bytes.begin() + y * 100 + l, m.bytes.begin() + y * 100 + r, (uint8_t)v);
    };
    box(10, 10, 70, 70, 255);
    box(20, 20, 24, 24, 0);    // a small hole
    box(40, 40, 60, 60, 0);    // a large one
    box(10, 30, 13, 33, 0);    // a notch, open to the outside
    box(80, 80, 83, 83, 255);  // a speck
    box(79, 80, 80, 83, 20);   // and its rim
    box(98, 0, 100, 2, 255);   // one at the border
    Pixels holes = m;
    paint::FillHoles(&holes, 50);
    CHECK(At(holes, 22, 22) == 255 && At(holes, 50, 50) == 0 && At(holes, 11, 31) == 0);
    paint::FillHoles(&holes, 400);
    CHECK(At(holes, 50, 50) == 255);
    paint::RemoveSpecks(&m, 50);
    CHECK(At(m, 81, 81) == 0 && At(m, 79, 81) == 0 && At(m, 99, 0) == 0 && At(m, 15, 15) == 255);
    // Nothing is outside an area that is everything: its border holds no hole.
    Pixels all = Mask(20, 20, 0);
    paint::FillHoles(&all, 10000);
    CHECK(At(all, 10, 10) == 0);
}

TEST(PaintCopiesAndSwapsOnlyWhatFits) {
    Pixels m = Mask(10, 8);
    for (size_t i = 0; i < m.bytes.size(); ++i) m.bytes[i] = (uint8_t)i;
    const paint::Patch p = paint::Copy(m, {2, 3, 5, 6});
    CHECK(p.bytes.size() == 9 && p.bytes[0] == 32 && p.bytes[8] == 54);
    CHECK(paint::Copy(m, {-1, 0, 4, 4}).bytes.empty());
    CHECK(paint::Copy(m, {0, 0, 11, 4}).bytes.empty());
    paint::Patch bad{{0, 0, 3, 3}, std::vector<uint8_t>(8)};
    const std::vector<uint8_t> was = m.bytes;
    CHECK(!paint::Swap(&m, &bad) && m.bytes == was);
    Pixels other = m;
    other.bytes[42] = 0;
    other.bytes[65] = 0;
    CHECK(Same(paint::Changed(m, other), {2, 4, 6, 7}));
    CHECK(Same(paint::Changed(m, m), {}));
}

TEST(PaintACutOutTakesNoRimAndLeavesNone) {
    const auto disc = [](double x, double y) { return std::clamp(60.5 - std::hypot(x - 200, y - 150), 0.0, 1.0); };
    const Rgb red{200, 30, 30}, wall{40, 90, 160};
    const auto picture = Picture(400, 300, [&](double x, double y) {
        const double a = disc(x, y);
        return Rgb{(int)(red.r * a + wall.r * (1 - a)), (int)(red.g * a + wall.g * (1 - a)), (int)(red.b * a + wall.b * (1 - a))};
    }, 0);
    Pixels mask = Mask(400, 300);
    for (int y = 0; y < 300; ++y)
        for (int x = 0; x < 400; ++x) mask.bytes[(size_t)y * 400 + x] = (uint8_t)(disc(x + 0.5, y + 0.5) * 255 + 0.5);
    paint::CutOut cut;
    CHECK(paint::Cut(*picture, mask, {}, &cut));
    for (size_t i = 0; i < cut.behind.bytes.size(); i += 4)
        CHECK(std::abs(cut.behind.bytes[i] - wall.b) < 3 && std::abs(cut.behind.bytes[i + 1] - wall.g) < 3 && std::abs(cut.behind.bytes[i + 2] - wall.r) < 3);
    // Its outline is hard, a pixel wide: where the layer is seen at all, it is the disc's own colour, and it is
    // drawn in, so that no rim of the wall shows in front of anything else.
    CHECK(cut.area.left >= 139 && cut.area.left <= 142 && cut.area.right >= 258 && cut.area.right <= 261);
    int drawnIn = 0;
    for (int y = 0; y < cut.layer.height; ++y)
        for (int x = 0; x < cut.layer.width; ++x) {
            const uint8_t *l = &cut.layer.bytes[((size_t)y * cut.layer.width + x) * 4];
            const int m = At(mask, cut.area.left + x, cut.area.top + y);
            CHECK(l[3] <= m);
            drawnIn += l[3] < m;
            if (l[3] > 8) CHECK(std::abs(l[0] - red.b) < 24 && std::abs(l[2] - red.r) < 24);
        }
    CHECK(drawnIn > 300);
    paint::CutOut one;
    CHECK(paint::Cut(*picture, mask, {}, &one, 1));
    CHECK(one.behind.bytes == cut.behind.bytes && one.layer.bytes == cut.layer.bytes && Same(one.area, cut.area));
    // A few pixels of the disc left out of the area, in the middle of it: the filling knows nothing of them.
    Pixels crumb = mask;
    for (int y = 143; y < 158; ++y)
        for (int x = 193; x < 208; ++x) crumb.bytes[(size_t)y * 400 + x] = 0;
    paint::CutOptions options;
    options.grow = 0.0125;
    CHECK(paint::Cut(*picture, crumb, options, &one));
    for (size_t i = 0; i < one.behind.bytes.size(); i += 4) CHECK(std::abs(one.behind.bytes[i] - wall.b) < 3 && std::abs(one.behind.bytes[i + 2] - wall.r) < 3);
    CHECK(!paint::Cut(*picture, Mask(400, 300), {}, &one));
    CHECK(!paint::Cut(mask, mask, {}, &one));
}

// A soft edge, as a brush leaves it, thirty pixels wide, over a picture full of detail: the layer has the picture's colours, every one of
// them, and the area's alpha, times the picture's own; over the picture it is the picture, and over what is filled
// behind it it mixes with that as far as the area says, and no further.
TEST(PaintACutOutKeepsThePicturesColoursAndTheAreasEdge) {
    const auto picture = Picture(320, 200, [](double x, double y) {
        // Stripes and grain, and a corner of its own that is half seen through.
        const int v = (int)(x / 3) % 2 ? 40 : 200;
        return Rgb{v, (int)(x * 0.7) % 256, (int)(y * 1.2) % 256, x > 250 && y > 150 ? 128 : 255};
    }, 12);
    Pixels mask = Mask(320, 200);
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 320; ++x) {
            // Whole within 40 pixels of the middle of the stroke, falling off over the next 30.
            const double d = std::abs((y + 0.5) - 100 - 0.1 * ((x + 0.5) - 160));
            mask.bytes[(size_t)y * 320 + x] = (uint8_t)std::lround(std::clamp((70 - d) / 30, 0.0, 1.0) * 255);
        }
    paint::CutOut cut;
    CHECK(paint::Cut(*picture, mask, {}, &cut));
    const RECT r = cut.area;
    // It goes on past the left side, which the picture is opaque all along.
    CHECK(r.left == -16 && r.right == 320 && r.top > 0 && r.bottom < 200 && cut.layer.width == r.right - r.left && cut.layer.height == r.bottom - r.top);
    int colours = 0, alphas = 0, rest = 0, mixed = 0;
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 320; ++x) {
            const uint8_t *p = &picture->bytes[((size_t)y * 320 + x) * 4], *b = &cut.behind.bytes[((size_t)y * 320 + x) * 4];
            const int m = At(mask, x, y);
            const bool in = x >= r.left && x < r.right && y >= r.top && y < r.bottom;
            const uint8_t *l = in ? &cut.layer.bytes[((size_t)(y - r.top) * cut.layer.width + x - r.left) * 4] : nullptr;
            CHECK(in || m == 0);
            const int a = l ? l[3] : 0;
            alphas += a != (m * p[3] + 127) / 255;
            for (int c = 0; c < 3; ++c) {
                if (a) colours += l[c] != p[c];
                // Over the picture: the picture. Over what is behind it: as much of each as the area says.
                const int put = l ? (l[c] * a + p[c] * (255 - a) + 127) / 255 : p[c];
                rest += put != p[c];
                const int over = l ? (l[c] * a + b[c] * (255 - a) + 127) / 255 : b[c];
                const int asked = (p[c] * a + b[c] * (255 - a) + 127) / 255;
                mixed += over != asked;
            }
        }
    CHECK(colours == 0 && alphas == 0 && rest == 0 && mixed == 0);
    if (colours || alphas || rest || mixed) std::printf("    colours %d, alphas %d, over the picture %d, over what is behind %d off\n", colours, alphas, rest, mixed);
}

// What the picture's side cuts off goes on past it, so that it can be moved without showing a straight edge there.
TEST(PaintACutOutGoesOnPastThePicturesSides) {
    auto picture = Picture(400, 300, [](double x, double y) { return x < 120 && y > 100 ? Rgb{(int)x, (int)y / 2, 30} : kSky; }, 0);
    Pixels mask = Mask(400, 300);
    for (int y = 100; y < 300; ++y)
        for (int x = 0; x < 120; ++x) mask.bytes[(size_t)y * 400 + x] = 255;
    paint::CutOut cut;
    CHECK(paint::Cut(*picture, mask, {}, &cut));
    CHECK(cut.area.left == -20 && cut.area.bottom == 320 && cut.area.right <= 120 && cut.area.top >= 100);
    CHECK(cut.layer.width == cut.area.right + 20 && cut.layer.height == 320 - cut.area.top && scenedraft::Valid(cut.layer));
    const auto at = [&](int x, int y) { return &cut.layer.bytes[((size_t)(y - cut.area.top) * cut.layer.width + x + 20) * 4]; };
    const auto was = [&](int x, int y) { return &picture->bytes[((size_t)y * 400 + x) * 4]; };
    for (int i = 0; i < 20; ++i) CHECK(!std::memcmp(at(-1 - i, 200), was(i, 200), 4) && !std::memcmp(at(60, 300 + i), was(60, 299 - i), 4));
    CHECK(!std::memcmp(at(-1, 300), was(0, 299), 4) && !std::memcmp(at(0, 200), was(0, 200), 4));
    // A picture that was itself cut out ends where it ends.
    scenedraft::Pixels open = *picture;
    for (int y = 0; y < 50; ++y) open.bytes[(size_t)y * 400 * 4 + 3] = 0;
    for (int x = 300; x < 400; ++x) open.bytes[((size_t)299 * 400 + x) * 4 + 3] = 0;
    CHECK(paint::Cut(open, mask, {}, &cut) && cut.area.left == 0 && cut.area.bottom == 300);
}

TEST(PaintTheCheapestDivisionIsFound) {
    // Against every division there is of three by four cells.
    constexpr int kW = 4, kH = 3, kCells = kW * kH;
    draw::Source random(5);
    for (int round = 0; round < 200; ++round) {
        int prefer[kCells], cost[kCells][paint::Flow::kWays] = {};
        paint::Flow flow(kCells);
        for (int i = 0; i < kCells; ++i) flow.Prefer(i, prefer[i] = (int)random.Below(41) - 20);
        for (int i = 0; i < kCells; ++i)
            for (int way = 0; way < paint::Flow::kWays; way += 2) {
                const int x = i % kW + paint::Flow::kX[way], y = i / kW + paint::Flow::kY[way];
                if (x < 0 || x >= kW || y < 0 || y >= kH) continue;
                flow.Link(i, way, y * kW + x, cost[i][way] = (int)random.Below(12));
            }
        const auto price = [&](unsigned inside) {
            int sum = 0;
            for (int i = 0; i < kCells; ++i) {
                const bool in = inside >> i & 1;
                sum += in ? std::max(0, -prefer[i]) : std::max(0, prefer[i]);
                for (int way = 0; way < paint::Flow::kWays; way += 2) {
                    const int x = i % kW + paint::Flow::kX[way], y = i / kW + paint::Flow::kY[way];
                    if (x >= 0 && x < kW && y >= 0 && y < kH && in != (bool)(inside >> (y * kW + x) & 1)) sum += cost[i][way];
                }
            }
            return sum;
        };
        int least = price(0);
        for (unsigned s = 1; s < 1u << kCells; ++s) least = std::min(least, price(s));
        flow.Run();
        unsigned found = 0;
        for (int i = 0; i < kCells; ++i) found |= (unsigned)flow.Inside(i) << i;
        CHECK(price(found) == least);
    }
}

TEST(PaintTakesWhateverNumbersComeIn) {
    const auto picture = Picture(60, 40, [](double x, double) { return x < 30 ? kHair : kSky; });
    const paint::GuideRef guide = paint::MakeGuide(picture, 60, 40);
    const double none = std::nan(""), endless = std::numeric_limits<double>::infinity();
    for (double bad : {none, endless, -endless, -5.0, 1e300}) {
        Brush brush;
        brush.radius = brush.softness = brush.strength = brush.keep = brush.pressureSize = bad;
        Painted(Mask(60, 40), brush, {{bad, 10, bad}, {20, bad, 1}, {30, 20, 1}, {-1e6, 1e6, 2}, {25, 20, -1}}, guide);
        Pixels m;
        paint::Pick(*guide, {{{bad, bad, true}, {10, 10, true}, {50, bad, false}}, {-5, -5, 100, 100}}, &m);
        paint::PickMore(*guide, {{bad, bad, false}, {10, bad, true}}, &m);
        paint::PickMore(*guide, {{bad, bad, false}, {10, 10, true}}, &m);
        m = Mask(60, 40, 200);
        paint::Grow(&m, bad);
        paint::Shrink(&m, bad);
        paint::Feather(&m, bad);
        paint::Refine(*guide, bad, &m);
        paint::CutOut cut;
        paint::Cut(*picture, Mask(60, 40, 255), {bad, bad, bad}, &cut);
    }
    // The smallest mask, and one of nothing.
    const auto dot = Picture(1, 1, [](double, double) { return kHair; });
    const paint::GuideRef tiny = paint::MakeGuide(dot, 1, 1);
    Brush brush;
    brush.keep = 0.5;
    CHECK(At(Painted(Mask(1, 1), brush, {{0.5, 0.5}}, tiny), 0, 0) == 255);
    Pixels m;
    CHECK(paint::Pick(*tiny, {{{0.5, 0.5, true}}, {}}, &m) && At(m, 0, 0) == 255);
    paint::CutOut cut;
    CHECK(paint::Cut(*dot, m, {}, &cut));
    Pixels broken{scenedraft::Format::Mask, 5, 5, {}};
    paint::Stroke stroke(&broken, brush, tiny);
    const Point p{1, 1, 1};
    CHECK(stroke.Add(&p, 1).right == 0 && stroke.End().right == 0 && stroke.Before().bytes.empty());
}
