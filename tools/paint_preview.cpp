// Paints, picks and cuts out an area of a picture (animelogon/paint.h) as a text says, and writes what came
// of it as PNG, for judging masks and edges by eye:
//
// paint_preview <picture> <steps.txt> <folder> [--side pixels] [--mask width height] [--threads n]
//               [--message points]
//     Says how long each step took; for a stroke also its longest message. --side brings a larger picture
//     down to that longer side (3840), --mask gives the mask another size than the picture's. The points of
//     a stroke are laid out as a pointer sends them, 8 pixels apart, --message of them at a time (4).
//
// paint_preview bench [picture]
//     Times every tool on the picture, brought to 3840 pixels wide, or on one made up of that size; then paints
//     500 strokes on it, takes them all back, and says whether the mask is what it was and what memory is held.
//
// The text has one thing a line; # begins a remark:
//     size 3840 2160               what places and lengths below are measured in (1 1: parts of the picture's
//                                  width and height; lengths are parts of its width)
//     brush [radius=0.02] [softness=0.3] [strength=1] [keep=0] [pressure-size=0] [pressure-strength=0]
//     stroke x y x y ...           paints along these points
//     erase x y x y ...            takes away along them
//     pen x y pressure x y pressure ...    paints, with a pen's pressure
//     in x y | out x y | box left top right bottom     for the next picks; `forget` drops them
//     pick [replace|add|remove|both]       picks, and joins it with the mask as it was when the first
//                                  of these clicks was made
//     more-in x y | more-out x y   one click more on the mask as it is
//     refine length | grow length | shrink length | feather length    in the mask's pixels when followed by px
//     holes pixels | specks pixels | invert | clear
//     load mask.png                a mask made elsewhere, white where the area is
//     cut [draw-in=0.75] [grow=0.004] [shift=0.02]     writes <name>-layer.png, -behind.png and -moved.png, the
//                                  layer shifted by that part of the width; -rest.png, the layer where it was
//                                  cut; -front.png and -alpha.png, the layer's colours and its alpha; and says
//                                  where the layer lies
//     save name                    writes name-mask.png, name-tint.png (the area over the picture, and
//                                  over it the ways and clicks asked for) and
//                                  name-on.png (the area's part of the picture on magenta)
//     crop name x y [width height] a piece at its full size, round that place (620 440 pixels): the picture,
//                                  the tint, the mask and the magenta side by side, and after a cut the shift
#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "animelogon/draw.h"
#include "animelogon/image.h"
#include "animelogon/paint.h"

using namespace animelogon;

namespace {

double Now() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
int Fail(const std::string &s) {
    std::fprintf(stderr, "%s\n", s.c_str());
    return 1;
}

bool Load(const std::wstring &path, int side, scenedraft::Pixels *out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    image::Picture p;
    std::wstring why;
    if (image::DecodeImage(bytes.data(), bytes.size(), side, &p, &why) != image::Status::Ok) return false;
    // Not weighted by the alpha, as a scene's pictures are.
    for (size_t i = 0; i < p.bgra.size(); i += 4)
        if (const int a = p.bgra[i + 3]; a && a < 255)
            for (int c = 0; c < 3; ++c) p.bgra[i + c] = (uint8_t)std::min(255, (p.bgra[i + c] * 255 + a / 2) / a);
    *out = {scenedraft::Format::Color, p.width, p.height, std::move(p.bgra)};
    return true;
}

using Image = scenedraft::Pixels;
bool Write(const std::wstring &path, const Image &p) {
    std::vector<uint8_t> png;
    std::wstring why;
    if (!image::EncodePng(p.width, p.height, p.bytes.data(), p.bytes.size(), &png, &why)) return false;
    std::ofstream out(path, std::ios::binary);
    out.write((const char *)png.data(), (std::streamsize)png.size());
    return (bool)out;
}
Image Blank(int w, int h) { return {scenedraft::Format::Color, w, h, std::vector<uint8_t>((size_t)w * h * 4, 255)}; }

// The mask's value over a pixel of a picture of another size.
int At(const Image &mask, int x, int y, int w, int h) {
    return mask.bytes[(size_t)((int64_t)y * mask.height / h) * mask.width + (size_t)((int64_t)x * mask.width / w)];
}
template <typename F>
Image Each(const Image &picture, F color) {
    Image out = Blank(picture.width, picture.height);
    for (int y = 0; y < out.height; ++y)
        for (int x = 0; x < out.width; ++x) color(x, y, &picture.bytes[((size_t)y * out.width + x) * 4], &out.bytes[((size_t)y * out.width + x) * 4]);
    return out;
}
void Mix(const uint8_t *from, const int (&color)[3], int share, uint8_t *to) {
    for (int c = 0; c < 3; ++c) to[c] = (uint8_t)((from[c] * (255 - share) + color[c] * share + 127) / 255);
}
Image Tint(const Image &picture, const Image &mask) {
    return Each(picture, [&](int x, int y, const uint8_t *p, uint8_t *to) { Mix(p, {60, 40, 255}, At(mask, x, y, picture.width, picture.height) * 150 / 255, to); });
}
Image Gray(const Image &picture, const Image &mask) {
    return Each(picture, [&](int x, int y, const uint8_t *, uint8_t *to) { to[0] = to[1] = to[2] = (uint8_t)At(mask, x, y, picture.width, picture.height); });
}
Image OnMagenta(const Image &picture, const Image &mask) {
    return Each(picture, [&](int x, int y, const uint8_t *p, uint8_t *to) {
        Mix(p, {255, 0, 255}, 255 - At(mask, x, y, picture.width, picture.height) * p[3] / 255, to);
    });
}
Image Piece(const Image &p, int left, int top, int w, int h) {
    Image out = Blank(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (left + x < p.width && top + y < p.height)
                std::copy_n(&p.bytes[((size_t)(top + y) * p.width + left + x) * 4], 4, &out.bytes[((size_t)y * w + x) * 4]);
    return out;
}
Image Beside(const std::vector<Image> &pieces) {
    int w = -4, h = 0;
    for (const Image &p : pieces) w += p.width + 4, h = std::max(h, p.height);
    Image out = Blank(w, h);
    int left = 0;
    for (const Image &p : pieces) {
        for (int y = 0; y < p.height; ++y) std::copy_n(&p.bytes[(size_t)y * p.width * 4], (size_t)p.width * 4, &out.bytes[((size_t)y * w + left) * 4]);
        left += p.width + 4;
    }
    return out;
}
// The layer over the filled background, `shift` pixels to the right of where it was.
Image Moved(const paint::CutOut &cut, int shift) {
    Image out = cut.behind;
    for (int y = 0; y < cut.layer.height; ++y)
        for (int x = 0; x < cut.layer.width; ++x) {
            const int tx = cut.area.left + x + shift, ty = cut.area.top + y;
            if (tx < 0 || tx >= out.width || ty < 0 || ty >= out.height) continue;
            const uint8_t *p = &cut.layer.bytes[((size_t)y * cut.layer.width + x) * 4];
            uint8_t *to = &out.bytes[((size_t)ty * out.width + tx) * 4];
            for (int c = 0; c < 3; ++c) to[c] = (uint8_t)((to[c] * (255 - p[3]) + p[c] * p[3] + 127) / 255);
        }
    return out;
}

// What was asked for, drawn over the tint.
struct Asked {
    struct Way {
        std::vector<paint::Point> points;  // in parts of the width and height
        bool erase = false;
    };
    std::vector<Way> ways;
    paint::Picks picks;  // in the mask's pixels
};
Image Marked(Image p, const Asked &asked, double maskWidth, double maskHeight) {
    const auto dot = [&](double x, double y, double radius, const int (&color)[3]) {
        for (int py = std::max(0, (int)(y - radius)); py <= std::min(p.height - 1.0, y + radius); ++py)
            for (int px = std::max(0, (int)(x - radius)); px <= std::min(p.width - 1.0, x + radius); ++px)
                if (std::hypot(px + 0.5 - x, py + 0.5 - y) <= radius)
                    for (int c = 0; c < 3; ++c) p.bytes[((size_t)py * p.width + px) * 4 + c] = (uint8_t)color[c];
    };
    const double thin = std::max(1.0, p.width / 1600.0);
    const auto line = [&](double ax, double ay, double bx, double by, const int (&color)[3]) {
        const int n = (int)std::hypot(bx - ax, by - ay) + 1;
        for (int i = 0; i <= n; ++i) dot(ax + (bx - ax) * i / n, ay + (by - ay) * i / n, thin, color);
    };
    for (const Asked::Way &way : asked.ways) {
        const int color[3] = {way.erase ? 255 : 0, 255, way.erase ? 0 : 255};
        for (size_t i = 0; i + 1 < way.points.size(); ++i)
            line(way.points[i].x * p.width, way.points[i].y * p.height, way.points[i + 1].x * p.width, way.points[i + 1].y * p.height, color);
        dot(way.points[0].x * p.width, way.points[0].y * p.height, 4 * thin, color);
    }
    for (const paint::Click &c : asked.picks.clicks) dot(c.x / maskWidth * p.width, c.y / maskHeight * p.height, 8 * thin, {c.inside ? 0 : 255, 255, c.inside ? 0 : 255});
    const RECT &b = asked.picks.box;
    if (b.right > b.left) {
        const double l = b.left / maskWidth * p.width, t = b.top / maskHeight * p.height, r = b.right / maskWidth * p.width, e = b.bottom / maskHeight * p.height;
        line(l, t, r, t, {0, 255, 0}), line(r, t, r, e, {0, 255, 0}), line(r, e, l, e, {0, 255, 0}), line(l, e, l, t, {0, 255, 0});
    }
    return p;
}

struct Options {
    int side = 3840, maskWidth = 0, maskHeight = 0, threads = paint::kThreads, message = 4;
};

int Run(const std::wstring &picturePath, const std::wstring &textPath, const std::wstring &folder, const Options &o) {
    auto picture = std::make_shared<Image>();
    if (!Load(picturePath, o.side, picture.get())) return Fail("cannot read the picture");
    std::ifstream in(textPath);
    if (!in) return Fail("cannot read the steps");
    CreateDirectoryW(folder.c_str(), nullptr);
    const int w = o.maskWidth ? o.maskWidth : picture->width, h = o.maskHeight ? o.maskHeight : picture->height;
    double t = Now();
    const auto took = [&](const std::string &what) {
        std::printf("%-28s %8.1f ms\n", what.c_str(), Now() - t);
        std::fflush(stdout);
    };
    const paint::GuideRef guide = paint::MakeGuide(picture, w, h, o.threads);
    std::printf("picture %d x %d, mask %d x %d\n", picture->width, picture->height, w, h);
    took("guide");

    Image mask{scenedraft::Format::Mask, w, h, std::vector<uint8_t>((size_t)w * h)};
    paint::Brush brush;
    brush.radius = 0.02 * w;
    brush.softness = 0.3;
    double unitX = w, unitY = h;
    paint::Picks picks;
    Image beforePicks;
    Asked asked;
    paint::CutOut cut;
    Image moved;
    std::string line;
    int number = 0;
    const auto path = [&](const std::string &name) { return folder + L"\\" + std::wstring(name.begin(), name.end()) + L".png"; };
    while (std::getline(in, line)) {
        ++number;
        const std::string wrong = "line " + std::to_string(number) + ": " + line;
        std::istringstream s(line.substr(0, line.find('#')));
        std::string what;
        if (!(s >> what)) continue;
        std::vector<std::string> words((std::istream_iterator<std::string>(s)), std::istream_iterator<std::string>());
        std::vector<double> numbers;
        std::map<std::string, double> named;
        for (const std::string &word : words) {
            const size_t is = word.find('=');
            char *end = nullptr;
            const double v = std::strtod(word.c_str() + (is == std::string::npos ? 0 : is + 1), &end);
            if (is != std::string::npos) named[word.substr(0, is)] = v;
            else if (end != word.c_str() && !*end) numbers.push_back(v);
        }
        const bool px = !words.empty() && words.back() == "px";
        const auto length = [&](double v) { return px ? v : v * unitX; };
        t = Now();
        if (what == "size" && numbers.size() == 2) {
            unitX = w / numbers[0];
            unitY = h / numbers[1];
        } else if (what == "brush") {
            for (const auto &[name, v] : named) {
                if (name == "radius") brush.radius = v * unitX;
                else if (name == "softness") brush.softness = v;
                else if (name == "strength") brush.strength = v;
                else if (name == "keep") brush.keep = v;
                else if (name == "pressure-size") brush.pressureSize = v;
                else if (name == "pressure-strength") brush.pressureStrength = v;
                else return Fail(wrong);
            }
        } else if (what == "stroke" || what == "erase" || what == "pen") {
            const size_t step = what == "pen" ? 3 : 2;
            if (numbers.empty() || numbers.size() % step) return Fail(wrong);
            std::vector<paint::Point> points;
            double way = 0;
            for (size_t i = 0; i < numbers.size(); i += step) {
                const paint::Point p{numbers[i] * unitX, numbers[i + 1] * unitY, step == 3 ? numbers[i + 2] : 1};
                if (!points.empty()) {
                    const paint::Point from = points.back();
                    const double long_ = std::hypot(p.x - from.x, p.y - from.y);
                    const int pieces = std::max(1, (int)(long_ / 8));
                    way += long_;
                    for (int k = 1; k < pieces; ++k) {
                        const double f = (double)k / pieces;
                        points.push_back({from.x + (p.x - from.x) * f, from.y + (p.y - from.y) * f, from.pressure + (p.pressure - from.pressure) * f});
                    }
                }
                points.push_back(p);
            }
            brush.erase = what == "erase";
            asked.ways.push_back({{}, brush.erase});
            for (const paint::Point &p : points) asked.ways.back().points.push_back({p.x / w, p.y / h, 1});
            double longest = 0;
            t = Now();
            paint::Stroke stroke(&mask, brush, guide);
            for (size_t i = 0; i < points.size(); i += (size_t)o.message) {
                const double begin = Now();
                stroke.Add(points.data() + i, std::min((size_t)o.message, points.size() - i));
                longest = std::max(longest, Now() - begin);
            }
            stroke.End();
            char text[160];
            std::snprintf(text, sizeof(text), "%s, %.0f px long, radius %.0f, keep %.2f", what.c_str(), way, brush.radius, brush.keep);
            std::printf("%-52s %8.1f ms in %d messages, the longest %.1f ms\n", text, Now() - t, (int)((points.size() + o.message - 1) / o.message), longest);
        } else if ((what == "in" || what == "out") && numbers.size() == 2) {
            if (picks.clicks.empty() && picks.box.right <= picks.box.left) beforePicks = mask;
            picks.clicks.push_back({numbers[0] * unitX, numbers[1] * unitY, what == "in"});
        } else if (what == "box" && numbers.size() == 4) {
            if (picks.clicks.empty()) beforePicks = mask;
            picks.box = {(LONG)(numbers[0] * unitX), (LONG)(numbers[1] * unitY), (LONG)(numbers[2] * unitX), (LONG)(numbers[3] * unitY)};
        } else if (what == "forget") {
            picks = {};
            asked.picks = {};
        } else if (what == "pick") {
            const std::string how = words.empty() ? "replace" : words[0];
            Image area;
            if (!paint::Pick(*guide, picks, &area, o.threads)) return Fail(wrong);
            took("pick, " + std::to_string(picks.clicks.size()) + " clicks");
            asked.picks = picks;
            mask = beforePicks;
            if (!paint::Join(area, how == "add" ? paint::Joining::Add : how == "remove" ? paint::Joining::Remove : how == "both" ? paint::Joining::Both : paint::Joining::Replace, &mask))
                return Fail(wrong);
        } else if ((what == "more-in" || what == "more-out") && numbers.size() == 2) {
            picks.clicks.push_back({numbers[0] * unitX, numbers[1] * unitY, what == "more-in"});
            if (!paint::PickMore(*guide, picks.clicks, &mask, o.threads)) return Fail(wrong);
            took(what);
            asked.picks = picks;
        } else if ((what == "refine" || what == "grow" || what == "shrink" || what == "feather") && !numbers.empty()) {
            const double by = length(numbers[0]);
            if (what == "refine") paint::Refine(*guide, by, &mask, o.threads);
            if (what == "grow") paint::Grow(&mask, by, o.threads);
            if (what == "shrink") paint::Shrink(&mask, by, o.threads);
            if (what == "feather") paint::Feather(&mask, by, o.threads);
            took(what + " " + std::to_string(by));
        } else if ((what == "holes" || what == "specks") && !numbers.empty()) {
            what == "holes" ? paint::FillHoles(&mask, (size_t)numbers[0]) : paint::RemoveSpecks(&mask, (size_t)numbers[0]);
            took(what);
        } else if (what == "load" && words.size() == 1) {
            image::Picture p;
            std::wstring why;
            std::ifstream file(words[0], std::ios::binary);
            const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            if (image::DecodeImage(bytes.data(), bytes.size(), std::max(w, h), &p, &why) != image::Status::Ok) return Fail(wrong);
            const Image gray{scenedraft::Format::Color, p.width, p.height, p.bgra};
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) mask.bytes[(size_t)y * w + x] = gray.bytes[((size_t)((int64_t)y * p.height / h) * p.width + (size_t)((int64_t)x * p.width / w)) * 4];
        } else if (what == "invert") {
            paint::Invert(&mask);
        } else if (what == "clear") {
            std::fill(mask.bytes.begin(), mask.bytes.end(), (uint8_t)0);
        } else if (what == "cut") {
            paint::CutOptions options;
            if (named.count("draw-in")) options.drawIn = named["draw-in"];
            if (named.count("grow")) options.grow = named["grow"];
            if (!paint::Cut(*picture, mask, options, &cut, o.threads)) return Fail(wrong);
            took("cut");
            moved = Moved(cut, (int)std::lround((named.count("shift") ? named["shift"] : 0.02) * picture->width));
            const std::string name = words.empty() || words[0].find('=') != std::string::npos ? "cut" : words[0];
            if (!Write(path(name + "-behind"), cut.behind) || !Write(path(name + "-moved"), moved) || !Write(path(name + "-rest"), Moved(cut, 0)) ||
                !Write(path(name + "-front"), cut.layer) || !Write(path(name + "-alpha"), Each(cut.layer, [](int, int, const uint8_t *p, uint8_t *to) { to[0] = to[1] = to[2] = p[3]; })))
                return Fail("cannot write");
            std::printf("%s: the layer lies at %ld %ld %ld %ld\n", name.c_str(), cut.area.left, cut.area.top, cut.area.right, cut.area.bottom);
            Image layer = cut.layer;
            for (size_t i = 0; i < layer.bytes.size(); i += 4) Mix(&layer.bytes[i], {255, 0, 255}, 255 - layer.bytes[i + 3], &layer.bytes[i]);
            if (!Write(path(name + "-layer"), layer)) return Fail("cannot write");
        } else if (what == "save" && words.size() == 1) {
            if (!Write(path(words[0] + "-mask"), Gray(*picture, mask)) || !Write(path(words[0] + "-tint"), Marked(Tint(*picture, mask), asked, w, h)) ||
                !Write(path(words[0] + "-on"), OnMagenta(*picture, mask)))
                return Fail("cannot write");
        } else if (what == "crop" && numbers.size() >= 2) {
            const int cw = std::min(picture->width, numbers.size() > 3 ? (int)numbers[2] : 620), ch = std::min(picture->height, numbers.size() > 3 ? (int)numbers[3] : 440);
            const int left = std::clamp((int)(numbers[0] * unitX / w * picture->width) - cw / 2, 0, picture->width - cw);
            const int top = std::clamp((int)(numbers[1] * unitY / h * picture->height) - ch / 2, 0, picture->height - ch);
            std::vector<Image> pieces;
            for (const Image &p : {*picture, Marked(Tint(*picture, mask), asked, w, h), Gray(*picture, mask), OnMagenta(*picture, mask)}) pieces.push_back(Piece(p, left, top, cw, ch));
            if (moved.width) pieces.push_back(Piece(moved, left, top, cw, ch)), pieces.push_back(Piece(cut.behind, left, top, cw, ch));
            if (!Write(path(words[0]), Beside(pieces))) return Fail("cannot write");
        } else {
            return Fail(wrong);
        }
    }
    return 0;
}

double Held() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&m, sizeof(m));
    return (double)m.PrivateUsage / (1024 * 1024);
}

int Bench(const std::wstring &path, const Options &o) {
    auto picture = std::make_shared<Image>();
    if (path.empty()) {
        *picture = Blank(3840, 2160);
        draw::Source random(1);
        for (int y = 0; y < 2160; ++y)
            for (int x = 0; x < 3840; ++x) {
                const bool in = std::hypot(x - 1900, y - 1100) < 700 + 60 * std::sin(std::atan2(y - 1100, x - 1900) * 23);
                const int grain = (int)random.Below(9) - 4, color[3] = {in ? 50 : 200 - y / 30, in ? 60 + x / 60 : 150, in ? 120 : 90 + y / 40};
                for (int c = 0; c < 3; ++c) picture->bytes[((size_t)y * 3840 + x) * 4 + c] = (uint8_t)std::clamp(color[c] + grain, 0, 255);
            }
    } else if (!Load(path, o.side, picture.get())) {
        return Fail("cannot read the picture");
    }
    const int w = picture->width, h = picture->height;
    std::printf("%d x %d, up to %d threads\n", w, h, o.threads);
    const auto time = [](const char *what, int times, const auto &run) {
        std::vector<double> took;
        for (int i = 0; i < times; ++i) {
            const double t = Now();
            run();
            took.push_back(Now() - t);
        }
        std::sort(took.begin(), took.end());
        std::printf("%-44s %8.2f ms, the longest of %d %8.2f ms\n", what, took[took.size() / 2], times, took.back());
    };
    paint::GuideRef guide;
    time("guide", 10, [&] { guide = paint::MakeGuide(picture, w, h, o.threads); });
    Image mask{scenedraft::Format::Mask, w, h, std::vector<uint8_t>((size_t)w * h)};
    for (double keep : {0.0, 0.6})
        for (double radius : {20.0, 100.0, 400.0}) {
            paint::Brush brush;
            brush.radius = radius;
            brush.keep = keep;
            paint::Stroke stroke(&mask, brush, guide);
            int i = 0;
            char what[80];
            std::snprintf(what, sizeof(what), "a message of 4 points, radius %.0f, keep %.1f", radius, keep);
            time(what, 100, [&] {
                paint::Point p[4];
                for (paint::Point &q : p) q = {0.2 * w + 4.5 * i, h * (0.5 + 0.2 * std::sin(i / 40.0)), 1}, ++i;
                stroke.Add(p, 4);
            });
            time("  its end", 1, [&] { stroke.End(); });
        }
    Image area;
    time("pick, a click inside and one outside", 10, [&] { paint::Pick(*guide, {{{0.5 * w, 0.5 * h, true}, {0.05 * w, 0.08 * h, false}}, {}}, &area, o.threads); });
    Image other = area;
    time("refine within 12 pixels", 5, [&] { other = area, paint::Refine(*guide, 12, &other, o.threads); });
    time("grow by 20 pixels", 5, [&] { other = area, paint::Grow(&other, 20, o.threads); });
    time("feather by 20 pixels", 5, [&] { other = area, paint::Feather(&other, 20, o.threads); });
    time("fill holes", 5, [&] { other = area, paint::FillHoles(&other, 1000); });
    paint::CutOut cut;
    time("cut out and fill behind", 5, [&] { paint::Cut(*picture, area, {}, &cut, o.threads); });
    cut = {};

    draw::Source random(2);
    const Image first = mask;
    const double before = Held();
    double most = before;
    bool same = false;
    {
        std::vector<paint::Patch> undo;
        for (int i = 0; i < 500; ++i) {
            paint::Brush brush;
            brush.radius = 5 + (double)random.Below(80);
            brush.erase = random.Below(3) == 0;
            brush.keep = random.Below(2) ? 0.6 : 0;
            paint::Point p{(double)random.Below((size_t)w), (double)random.Below((size_t)h), 1};
            paint::Stroke stroke(&mask, brush, guide);
            for (int k = 0; k < 30; ++k) {
                stroke.Add(&p, 1);
                p.x += (double)random.Below(31) - 15;
                p.y += (double)random.Below(31) - 15;
            }
            stroke.End();
            undo.push_back(stroke.Before());
        }
        most = Held();
        for (size_t i = undo.size(); i--;) paint::Swap(&mask, &undo[i]);
        same = mask.bytes == first.bytes;
    }
    std::printf("500 strokes taken back: %s; memory %.0f MB before, %.0f MB with all steps kept, %.0f MB after\n", same ? "the same bytes" : "NOT THE SAME", before, most, Held());
    return same ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    std::vector<std::wstring> plain;
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        const auto next = [&] { return i + 1 < argc ? _wtoi(argv[++i]) : 0; };
        if (a == L"--side") o.side = next();
        else if (a == L"--mask") o.maskWidth = next(), o.maskHeight = next();
        else if (a == L"--threads") o.threads = next();
        else if (a == L"--message") o.message = std::max(1, next());
        else plain.push_back(a);
    }
    if (!plain.empty() && plain[0] == L"bench") return Bench(plain.size() > 1 ? plain[1] : L"", o);
    if (plain.size() != 3) return Fail("paint_preview <picture> <steps.txt> <folder> [--side pixels] [--mask width height] [--threads n] [--message points]");
    return Run(plain[0], plain[1], plain[2], o);
}
