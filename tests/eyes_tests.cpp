// The eyes of a layer's picture (eyefinder.h): found in a box the person draws, and kept with the project
// (projectfolder.h Eye) through edits, undo and a project opened again; and what closes them, made of the picture and the
// lines (eyemaker.h) and put into the scene (sceneedit::PutEyes).
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>

#include "animelogon/rig.h"
#include "animelogon/scenedraft.h"
#include "animelogon/scenegraph.h"
#include "animelogon/text.h"
#include "animelogon/xml.h"
#include "eyefinder.h"
#include "eyemaker.h"
#include "json.h"
#include "project_box.h"
#include "projectfolder.h"
#include "sceneedit.h"

using namespace animelogon;
namespace sd = animelogon::scenedraft;
using app::project::Eye;

namespace {

// A face as a picture of it is painted: skin, and two eyes, each a dark band of lashes over the white, an iris, and a
// thin line for the lower lid. The lines are known: upper(x), upper(x) + kLash and lower(x).
constexpr int kFaceWidth = 420, kFaceHeight = 260, kEyeHalf = 34, kLash = 6;
struct DrawnEye {
    double cx, cy;
    double upper(double x) const { return cy - 14 + 11 * std::pow((x - cx) / kEyeHalf, 2); }
    double lower(double x) const { return cy + 13 - 12 * std::pow((x - cx) / kEyeHalf, 2); }
};
const DrawnEye kLeft{130, 120}, kRight{290, 126};
sd::PixelsRef Face() {
    static const sd::PixelsRef face = [] {
        auto p = std::make_shared<sd::Pixels>();
        p->format = sd::Format::Color;
        p->width = kFaceWidth, p->height = kFaceHeight;
        p->bytes.resize((size_t)kFaceWidth * kFaceHeight * 4);
        for (int y = 0; y < kFaceHeight; ++y)
            for (int x = 0; x < kFaceWidth; ++x) {
                int r = 250, g = 222, b = 204;  // skin
                for (const DrawnEye &e : {kLeft, kRight}) {
                    const double X = x + 0.5, Y = y + 0.5;
                    if (std::abs(X - e.cx) > kEyeHalf) continue;
                    const double top = e.upper(X), bottom = e.lower(X);
                    if (Y >= top && Y < top + kLash) r = 34, g = 24, b = 28;  // lashes
                    else if (Y >= top + kLash && Y < bottom) {
                        r = 244, g = 244, b = 250;  // white
                        if (std::hypot(X - e.cx, Y - (e.cy + 2)) < 13) r = 40, g = 62, b = 140;  // iris
                    } else if (Y >= bottom && Y < bottom + 2) r = 150, g = 92, b = 82;  // lower lid
                }
                uint8_t *to = &p->bytes[((size_t)y * kFaceWidth + x) * 4];
                to[0] = (uint8_t)b, to[1] = (uint8_t)g, to[2] = (uint8_t)r, to[3] = 255;
            }
        return p;
    }();
    return face;
}
std::array<double, 4> BoxAround(const DrawnEye &e, double room) {
    return {(e.cx - kEyeHalf - room) / kFaceWidth, (e.cy - 14 - room) / kFaceHeight, (e.cx + kEyeHalf + room) / kFaceWidth, (e.cy + 15 + room) / kFaceHeight};
}

// How far, on average, a line drawn as the Editor draws it is from where it is on the face, in pixels: along its
// columns, inside the eye.
double Off(const Eye &eye, const std::array<Eye::Point, Eye::kPoints> &points, const std::function<double(double)> &truth) {
    const std::vector<Eye::Point> line = app::eyefinder::Curve(eye.corners[0], points, eye.corners[1], 60);
    double sum = 0;
    int n = 0;
    for (const Eye::Point &p : line) {
        const double x = p.x * kFaceWidth, y = p.y * kFaceHeight;
        if (x < eye.corners[0].x * kFaceWidth + 6 || x > eye.corners[1].x * kFaceWidth - 6) continue;
        sum += std::abs(y - truth(x)), ++n;
    }
    return n ? sum / n : 1e9;
}
void CheckFound(const Eye &eye, const DrawnEye &e, const char *which) {
    const double upper = Off(eye, eye.upper, [&](double x) { return e.upper(x); });
    const double lash = Off(eye, eye.lash, [&](double x) { return e.upper(x) + kLash; });
    const double lower = Off(eye, eye.lower, [&](double x) { return e.lower(x) + 1; });
    const double left = eye.corners[0].x * kFaceWidth, right = eye.corners[1].x * kFaceWidth;
    std::printf("  %s: corners at %.1f and %.1f of %.0f and %.0f; upper %.2f px off, lash %.2f, lower %.2f\n", which, left, right, e.cx - kEyeHalf,
                e.cx + kEyeHalf, upper, lash, lower);
    CHECK(upper < 2 && lash < 2 && lower < 2.5);
    CHECK(std::abs(left - (e.cx - kEyeHalf)) < 6 && std::abs(right - (e.cx + kEyeHalf)) < 6);
}

std::wstring EyeJson(double x) {
    return Format(LR"({"box":[%.5f,0.3,%.5f,0.6],"corners":[[%.5f,0.45],[%.5f,0.45]],"upper":[[%.5f,0.4],[%.5f,0.38],[%.5f,0.4]],)"
                  LR"("lash":[[%.5f,0.42],[%.5f,0.41],[%.5f,0.42]],"lower":[[%.5f,0.5],[%.5f,0.52],[%.5f,0.5]]})",
                  x - 0.1, x + 0.1, x - 0.08, x + 0.08, x - 0.04, x, x + 0.04, x - 0.04, x, x + 0.04, x - 0.04, x, x + 0.04);
}

}  // namespace

// Each eye in a box round it, and both in one box round the two: the lines are where they are painted, the corners at
// its ends; the same pixels and box give the very same lines again.
TEST(EyesAreFoundInTheBoxDrawnRoundThem) {
    for (const auto &[e, name] : {std::pair{kLeft, "left"}, std::pair{kRight, "right"}}) {
        const std::vector<Eye> found = app::eyefinder::Find(*Face(), BoxAround(e, 14));
        CHECK(found.size() == 1);
        if (found.size() == 1) CheckFound(found[0], e, name);
    }
    const std::array<double, 4> both{60.0 / kFaceWidth, 85.0 / kFaceHeight, 360.0 / kFaceWidth, 165.0 / kFaceHeight};
    const std::vector<Eye> pair = app::eyefinder::Find(*Face(), both);
    CHECK(pair.size() == 2);
    if (pair.size() == 2) {
        CHECK(pair[0].corners[0].x < pair[1].corners[0].x);
        CheckFound(pair[0], kLeft, "left of two");
        CheckFound(pair[1], kRight, "right of two");
        CHECK(pair[0].box == both || std::abs(pair[0].box[0] - both[0]) < 1e-4);
    }
    // Every place is in whole hundred-thousandths, as a state keeps it, and on the picture.
    for (const Eye &eye : pair)
        for (const auto *points : {&eye.upper, &eye.lash, &eye.lower})
            for (const Eye::Point &p : *points)
                CHECK(p.x >= 0 && p.x <= 1 && p.y >= 0 && p.y <= 1 && std::abs(p.x / Eye::kUnit - std::round(p.x / Eye::kUnit)) < 1e-6);
    // Again, and on a copy of the pixels: the same.
    const sd::Pixels copy = *Face();
    CHECK(app::eyefinder::Find(copy, both) == pair && app::eyefinder::Find(*Face(), both) == pair);
}

// Where there is no eye, or the box is too small or off the picture, or the pixels are no picture, nothing is found.
TEST(EyesAreNotFoundWhereThereAreNone) {
    CHECK(app::eyefinder::Find(*Face(), {0.4, 0.7, 0.6, 0.95}).empty());
    CHECK(app::eyefinder::Find(*Face(), {0.3, 0.45, 0.301, 0.46}).empty());
    CHECK(app::eyefinder::Find(*Face(), {1.2, 1.2, 1.5, 1.5}).empty());
    sd::Pixels mask{sd::Format::Mask, 10, 10, std::vector<uint8_t>(100, 255)};
    CHECK(app::eyefinder::Find(mask, {0, 0, 1, 1}).empty());
    // A box drawn from its bottom right corner is the same box.
    const auto box = BoxAround(kLeft, 14);
    CHECK(app::eyefinder::Find(*Face(), {box[2], box[3], box[0], box[1]}) == app::eyefinder::Find(*Face(), box));
}

// A smooth line through its corners and points: it passes through every one of them.
TEST(EyeLinesPassThroughTheirPoints) {
    const Eye::Point from{0.1, 0.5}, to{0.9, 0.5};
    const std::array<Eye::Point, Eye::kPoints> points{{{0.3, 0.4}, {0.5, 0.35}, {0.7, 0.42}}};
    const std::vector<Eye::Point> line = app::eyefinder::Curve(from, points, to, 41);
    CHECK(line.size() == 41 && line.front() == from && line.back() == to);
    for (int i = 0; i < Eye::kPoints; ++i) CHECK(std::abs(line[(i + 1) * 10].x - points[i].x) < 1e-12 && std::abs(line[(i + 1) * 10].y - points[i].y) < 1e-12);
}

// A layer's eyes are the project's: set by eyesSet, a step each, told to the page, kept through closing and opening the
// project, and gone with the layer. The scene itself never has them.
TEST(ProjectKeepsTheEyesOfALayer) {
    namespace scene = app::sceneedit;
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    CHECK(page.projects.Picture(page.library, *Face(), {L"", -1}, L"", &page.made, &page.why) && page.projects.Save());
    const auto now = [&]() -> const app::project::Animation & { return *page.projects.now().animation; };
    const std::string plain = page.Now(), document = now().scene.document;
    CHECK(now().eyes.empty());
    // Two, given right to left: kept left to right, rounded to what a state keeps.
    CHECK(page.Edit(L"{\"do\":\"eyesSet\",\"id\":\"layer-2\",\"eyes\":[" + EyeJson(0.7) + L"," + EyeJson(0.3) + L"]}", 1));
    CHECK(scene::EyesOf(now(), L"layer-2").size() == 2 && now().eyes.size() == 1);
    if (scene::EyesOf(now(), L"layer-2").size() == 2) {
        const Eye left = scene::EyesOf(now(), L"layer-2")[0];
        CHECK(std::abs(left.corners[0].x - 0.22) < 1e-9 && std::abs(left.lash[1].y - 0.41) < 1e-9 && left.box[2] == 0.4);
    }
    CHECK(now().scene.document == document);
    const std::string set = page.Now();
    // A third, a wrong one, a layer that shows no picture or none at all: refused, and nothing changes.
    CHECK(!page.Edit(L"{\"do\":\"eyesSet\",\"id\":\"layer-2\",\"eyes\":[" + EyeJson(0.2) + L"," + EyeJson(0.5) + L"," + EyeJson(0.8) + L"]}", 2));
    CHECK(!page.Edit(LR"({"do":"eyesSet","id":"layer-2","eyes":[{"box":[0,0,1,1],"corners":[[0,0]],"upper":[],"lash":[],"lower":[]}]})", 3));
    CHECK(!page.Edit(L"{\"do\":\"eyesSet\",\"id\":\"layer-9\",\"eyes\":[" + EyeJson(0.5) + L"]}", 4));
    CHECK(page.Now() == set);
    // Off the picture, a place is on its edge.
    CHECK(page.Edit(L"{\"do\":\"eyesSet\",\"id\":\"layer-2\",\"eyes\":[" + EyeJson(0.95) + L"]}", 5));
    CHECK(scene::EyesOf(now(), L"layer-2").size() == 1 && scene::EyesOf(now(), L"layer-2")[0].box[2] == 1);
    // Told to the page as it was given.
    {
        json::Writer w;
        w.BeginObject();
        scene::Write(w, now(), [](const std::wstring &, int *, int *) { return false; });
        w.EndObject();
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        const json::Value &told = v[L"eyes"][L"layer-2"];
        std::vector<Eye> back;
        CHECK(told.size() == 1 && scene::EyesFrom(told, &back) && back == scene::EyesOf(now(), L"layer-2"));
    }
    // A step each; through closing and opening it is as it was.
    CHECK(page.Undo() && page.Now() == set && page.Undo() && page.Now() == plain && page.Redo() && page.Now() == set);
    const std::wstring folder = page.projects.folder()->dir();
    page.Close();
    CHECK(page.Open(folder) && page.Now() == set);
    {
        app::project::Moment read;
        CHECK(app::project::Parse(page.Now(), &read) && read.animation && read.animation->eyes == now().eyes);
    }
    // None takes them away; a layer that goes takes its eyes with it.
    CHECK(page.Edit(LR"({"do":"eyesSet","id":"layer-2","eyes":[]})", 6) && now().eyes.empty());
    CHECK(page.Undo() && now().eyes.size() == 1);
    CHECK(page.Edit(LR"({"do":"remove","ids":["layer-2"]})", 7) && now().eyes.empty());
}

// A state with eyes reads back as it was written; one with more than a pair for a layer, or a place past the picture, is not a state this program wrote.
TEST(ProjectStateRefusesEyesItDidNotWrite) {
    app::project::Moment m;
    m.theme = app::project::Text("");
    m.edits = app::project::Text("");
    auto a = std::make_shared<app::project::Animation>();
    a->scene.document = "<scene/>";
    Eye eye;
    eye.box = {0.1, 0.2, 0.3, 0.4};
    eye.corners = {{{0.12, 0.3}, {0.28, 0.31}}};
    eye.upper = {{{0.15, 0.25}, {0.2, 0.24}, {0.25, 0.26}}};
    eye.lash = {{{0.15, 0.27}, {0.2, 0.26}, {0.25, 0.28}}};
    eye.lower = {{{0.15, 0.33}, {0.2, 0.35}, {0.25, 0.33}}};
    a->eyes[L"layer-2"] = {eye, eye};
    m.animation = a;
    const std::string text = app::project::Serialize(m);
    app::project::Moment back;
    CHECK(app::project::Parse(text, &back) && back.animation && back.animation->eyes.at(L"layer-2").size() == 2 && app::project::Serialize(back) == text);
    // With an iris, which an eye may have or not; one that is not whole is no iris.
    Eye seen = eye;
    seen.iris = Eye::Iris{{0.2, 0.3}, {0.23, 0.3}, {0.2, 0.34}};
    a->eyes[L"layer-2"] = {seen, eye};
    CHECK(app::project::Parse(app::project::Serialize(m), &back) && app::project::Serialize(back) == app::project::Serialize(m) && app::project::Serialize(m) != text);
    CHECK(back.animation && back.animation->eyes.at(L"layer-2")[0].iris && !back.animation->eyes.at(L"layer-2")[1].iris);
    a->eyes[L"layer-2"][0].iris->under.y = 1.2;
    CHECK(!app::project::Parse(app::project::Serialize(m), &back));
    a->eyes[L"layer-2"] = {eye, eye};
    // Three lines for one layer: the hash is made again, so that only the lines are wrong.
    a->eyes[L"layer-2"].push_back(eye);
    CHECK(!app::project::Parse(app::project::Serialize(m), &back));
    a->eyes[L"layer-2"] = {eye};
    a->eyes[L"layer-2"][0].box[0] = 1.5;
    CHECK(!app::project::Parse(app::project::Serialize(m), &back));
}

// The iris of each eye is where it is painted; where there is none to find it is put in the middle, and said so.
TEST(IrisesAreFoundBetweenTheLids) {
    const std::array<double, 4> both{60.0 / kFaceWidth, 85.0 / kFaceHeight, 360.0 / kFaceWidth, 165.0 / kFaceHeight};
    const std::vector<Eye> pair = app::eyefinder::Find(*Face(), both);
    CHECK(pair.size() == 2);
    for (size_t i = 0; i < pair.size(); ++i) {
        const DrawnEye &e = i ? kRight : kLeft;
        const app::eyefinder::FoundIris found = app::eyefinder::FindIris(*Face(), pair[i]);
        const double x = found.iris.middle.x * kFaceWidth, y = found.iris.middle.y * kFaceHeight;
        const double wide = std::hypot(found.iris.side.x * kFaceWidth - x, found.iris.side.y * kFaceHeight - y), high = std::hypot(found.iris.under.x * kFaceWidth - x, found.iris.under.y * kFaceHeight - y);
        std::printf("  iris %zu: %.1f %.1f of %.0f %.0f, %.1f by %.1f of 13; %.2f\n", i, x, y, e.cx, e.cy + 2, wide, high, found.score);
        // The lids leave little of its height to see.
        CHECK(found.found && std::abs(x - e.cx) < 1.5 && std::abs(y - e.cy - 2) < 4 && std::abs(wide - 13) < 1.5 && high > 9 && high < 19);
        CHECK(app::eyefinder::FindIris(*Face(), pair[i]).iris == found.iris);
    }
    sd::Pixels plain = *Face();
    for (size_t i = 0; i < plain.bytes.size(); ++i) plain.bytes[i] = i % 4 == 3 ? 255 : 230;
    const app::eyefinder::FoundIris none = app::eyefinder::FindIris(plain, pair[0]);
    CHECK(!none.found && std::abs(none.iris.middle.x * kFaceWidth - kLeft.cx) < 3 && none.iris.side.x > none.iris.middle.x);
}

// --- The eyes closed (eyemaker.h) ---

namespace {

// A layer over a picture as the renderer draws it, with one shape of its rig at a weight: its triangles in their order,
// each over those before it, each pixel what the picture has where the mesh at rest is. Without a rig, the picture as it is.
// `off` pixels further on: half of one is what a larger screen shows between two.
void Lay(sd::Pixels *onto, const RECT &area, const sd::Pixels &picture, const rig::Rig *rig, const std::vector<float> &weights, double off = 0) {
    const int w = area.right - area.left, h = area.bottom - area.top;
    std::vector<std::array<float, 4>> layer((size_t)w * h);
    const auto sample = [&](double u, double v) {
        const double x = (u + off / w) * picture.width - 0.5, y = (v + off / h) * picture.height - 0.5;
        const int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
        std::array<float, 4> c{};
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i) {
                const uint8_t *p = &picture.bytes[((size_t)std::clamp(y0 + j, 0, picture.height - 1) * picture.width + std::clamp(x0 + i, 0, picture.width - 1)) * 4];
                const double part = (i ? x - x0 : 1 - x + x0) * (j ? y - y0 : 1 - y + y0), alpha = p[3] / 255.0;
                for (int k = 0; k < 3; ++k) c[k] += (float)(p[k] * alpha * part);
                c[3] += (float)(alpha * part);
            }
        return c;
    };
    if (!rig) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) layer[(size_t)y * w + x] = sample((x + 0.5) / w, (y + 0.5) / h);
    } else {
        std::vector<rig::Place> at(rig->mesh.vertices.size());
        rig::Deform(*rig, rig::Solve(*rig, std::vector<rig::BonePose>(rig->bones.size())), at.data(), weights);
        for (size_t t = 0; t + 2 < rig->mesh.triangles.size(); t += 3) {
            rig::Place p[3], q[3];
            for (int i = 0; i < 3; ++i) {
                const uint16_t v = rig->mesh.triangles[t + i];
                p[i] = {at[v].x * w, at[v].y * h}, q[i] = rig::RestPlace(rig->mesh, rig->mesh.vertices[v]);
            }
            const double whole = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
            if (std::abs(whole) < 1e-9) continue;
            const int x0 = std::max(0, (int)std::min({p[0].x, p[1].x, p[2].x})), x1 = std::min(w - 1, (int)std::max({p[0].x, p[1].x, p[2].x}));
            const int y0 = std::max(0, (int)std::min({p[0].y, p[1].y, p[2].y})), y1 = std::min(h - 1, (int)std::max({p[0].y, p[1].y, p[2].y}));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const double X = x + 0.5, Y = y + 0.5;
                    const double b = ((X - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (Y - p[0].y)) / whole, c = ((p[1].x - p[0].x) * (Y - p[0].y) - (X - p[0].x) * (p[1].y - p[0].y)) / whole;
                    if (b < 0 || c < 0 || b + c > 1) continue;
                    const std::array<float, 4> over = sample(q[0].x + b * (q[1].x - q[0].x) + c * (q[2].x - q[0].x), q[0].y + b * (q[1].y - q[0].y) + c * (q[2].y - q[0].y));
                    std::array<float, 4> &to = layer[(size_t)y * w + x];
                    for (int k = 0; k < 4; ++k) to[k] = over[k] + to[k] * (1 - over[3]);
                }
        }
    }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t *to = &onto->bytes[((size_t)(y + area.top) * onto->width + x + area.left) * 4];
            const std::array<float, 4> &c = layer[(size_t)y * w + x];
            for (int k = 0; k < 3; ++k) to[k] = (uint8_t)std::lround(std::clamp(c[k] + to[k] * (1 - c[3]), 0.f, 255.f));
        }
}
sd::Pixels Drawn(const app::eyemaker::Made &made, float left, float right, double off = 0) {
    sd::Pixels all = *Face();
    Lay(&all, made.area, made.eye, nullptr, {}, off);
    Lay(&all, made.area, made.skin, &made.skinRig, {left, right}, off);
    Lay(&all, made.area, made.lashes, &made.lashesRig, {left, right}, off);
    return all;
}
// How many pixels of an eye's box have the white's or the iris's colour.
int Open(const sd::Pixels &p, const DrawnEye &e) {
    int n = 0;
    for (int y = (int)e.cy - 18; y < e.cy + 18; ++y)
        for (int x = (int)e.cx - kEyeHalf - 3; x < e.cx + kEyeHalf + 3; ++x) {
            const uint8_t *c = &p.bytes[((size_t)y * p.width + x) * 4];
            n += c[0] > c[2] + 20 || (c[0] > 235 && c[1] > 235);
        }
    return n;
}
// The same with the iris between the eye and the skin, looking across and up by these weights.
sd::Pixels Looking(const app::eyemaker::Made &made, float across, float up, float shut, double off = 0) {
    sd::Pixels all = *Face();
    Lay(&all, made.area, made.eye, nullptr, {}, off);
    Lay(&all, made.area, made.iris, &made.irisRig, {across, up, 1}, off);
    Lay(&all, made.area, made.skin, &made.skinRig, {shut, shut}, off);
    Lay(&all, made.area, made.lashes, &made.lashesRig, {shut, shut}, off);
    return all;
}
// The middle of what is the iris's colour in an eye's box, and how many pixels of it there are.
std::array<double, 3> Iris(const sd::Pixels &p, const DrawnEye &e) {
    double x = 0, y = 0, n = 0;
    for (int j = (int)e.cy - 18; j < e.cy + 18; ++j)
        for (int i = (int)e.cx - kEyeHalf; i < e.cx + kEyeHalf; ++i)
            if (const uint8_t *c = &p.bytes[((size_t)j * p.width + i) * 4]; c[0] > c[2] + 40) x += i + 0.5, y += j + 0.5, ++n;
    return {x / std::max(n, 1.0), y / std::max(n, 1.0), n};
}
std::vector<Eye> Pair() {
    const std::array<double, 4> both{60.0 / kFaceWidth, 85.0 / kFaceHeight, 360.0 / kFaceWidth, 165.0 / kFaceHeight};
    return app::eyefinder::Find(*Face(), both);
}

}  // namespace

// Open, the three pictures over the face give the face; closed, nothing of the eye is seen but its lashes, lower than
// they were; each eye by itself; and the same again from the same.
TEST(EyesCloseAndOpenAsTheyWere) {
    using namespace app::eyemaker;
    Made made, again;
    std::wstring why;
    const std::vector<Eye> eyes = Pair();
    CHECK(Make(*Face(), eyes, {}, &made, &why) && made.skinRig.shapes.size() == 2 && made.lashesRig.shapes.size() == 2);
    CHECK(made.skinRig.shapes[0].id == L"left" && made.skinRig.shapes[1].id == L"right");
    const sd::Pixels open = Drawn(made, 0, 0), shut = Drawn(made, 1, 1), wink = Drawn(made, 1, 0), half = Drawn(made, .5f, .5f);
    int most = 0, off = 0;
    for (size_t i = 0; i < open.bytes.size(); ++i) {
        const int d = std::abs(open.bytes[i] - Face()->bytes[i]);
        most = std::max(most, d), off += d > 12;
    }
    std::printf("  open: %d of 255 at most from the face, %d values more than 12; of the left eye %d pixels open, half %d, shut %d\n", most, off, Open(open, kLeft), Open(half, kLeft), Open(shut, kLeft));
    CHECK(off < 120);
    CHECK(Open(open, kLeft) > 700 && Open(shut, kLeft) == 0 && Open(shut, kRight) == 0);
    CHECK(Open(half, kLeft) > Open(open, kLeft) / 5 && Open(half, kLeft) < Open(open, kLeft) * 4 / 5);
    CHECK(Open(wink, kLeft) == 0 && Open(wink, kRight) == Open(open, kRight));
    // The lashes: dark, where the closed line is and no longer where they were.
    const auto dark = [](const sd::Pixels &p, double x, double y) { return p.bytes[((size_t)(int)y * p.width + (int)x) * 4 + 2] < 110; };
    CHECK(dark(open, kLeft.cx, kLeft.upper(kLeft.cx) + 3) && !dark(shut, kLeft.cx, kLeft.upper(kLeft.cx) + 3));
    bool low = false;
    for (double y = kLeft.cy; y < kLeft.lower(kLeft.cx) + 3; ++y) low = low || dark(shut, kLeft.cx, y);
    CHECK(low);
    // Their rigs are ones that can be kept, and all of it comes out the same once more.
    for (const rig::Rig *r : {&made.skinRig, &made.lashesRig}) {
        const std::vector<uint8_t> bytes = rig::Write(*r);
        rig::Rig back;
        CHECK(!bytes.empty() && rig::Read(bytes.data(), bytes.size(), &back, nullptr) && back.shapes.size() == 2);
    }
    CHECK(Make(*Face(), eyes, {}, &again, &why) && again.skin.bytes == made.skin.bytes && again.lashes.bytes == made.lashes.bytes &&
          rig::Write(again.skinRig) == rig::Write(made.skinRig));
    // One eye alone, and lines that make none.
    CHECK(Make(*Face(), {eyes[1]}, {}, &again, &why) && again.skinRig.shapes.size() == 1 && again.skinRig.shapes[0].id == L"left");
    Eye flat = eyes[0];
    flat.corners[1] = flat.corners[0];
    for (auto *line : {&flat.upper, &flat.lash, &flat.lower}) line->fill(flat.corners[0]);
    CHECK(!Make(*Face(), {flat}, {}, &again, &why) && !why.empty());
}

// With the iris a layer of its own: looking as the picture does the eyes are as they are without; to a side both go by the
// same part, and stay in the eye however far; the white is whole where the iris was; and the lids close over it.
TEST(EyesLookAbout) {
    using namespace app::eyemaker;
    std::vector<Eye> eyes = Pair();
    for (Eye &eye : eyes) eye.iris = app::eyefinder::FindIris(*Face(), eye).iris;
    app::project::EyeStyle style;
    style.gaze = true;
    Made plain, made;
    std::wstring why;
    CHECK(Make(*Face(), eyes, {}, &plain, &why) && plain.iris.bytes.empty() && plain.irisRig.shapes.empty());
    CHECK(Make(*Face(), eyes, style, &made, &why) && made.iris.width == made.eye.width && made.irisRig.shapes.size() == 3);
    CHECK(made.irisRig.shapes[0].id == kLookAcross && made.irisRig.shapes[1].id == kLookUp && made.irisRig.shapes[2].id == kLookMiddle);
    const std::vector<uint8_t> bytes = rig::Write(made.irisRig);
    rig::Rig back;
    CHECK(!bytes.empty() && rig::Read(bytes.data(), bytes.size(), &back, nullptr) && back.shapes.size() == 3);
    // At half of both shapes and the whole of the third every point is at rest, to the last bit.
    {
        const rig::Mesh &mesh = made.irisRig.mesh;
        std::vector<rig::Place> at(mesh.vertices.size());
        rig::Deform(made.irisRig, rig::Solve(made.irisRig, std::vector<rig::BonePose>(made.irisRig.bones.size())), at.data(), {.5f, .5f, 1});
        double most = 0;
        for (size_t i = 0; i < at.size(); ++i) {
            const rig::Place rest = rig::RestPlace(mesh, mesh.vertices[i]);
            most = std::max({most, (double)std::abs(at[i].x - rest.x), (double)std::abs(at[i].y - rest.y)});
        }
        CHECK(most < 1e-6);
    }
    const sd::Pixels was = Drawn(plain, 0, 0), middle = Looking(made, .5f, .5f, 0);
    int most = 0;
    for (size_t i = 0; i < was.bytes.size(); ++i) most = std::max(most, std::abs(was.bytes[i] - middle.bytes[i]));
    const sd::Pixels left = Looking(made, 0, .5f, 0), right = Looking(made, 1, .5f, 0), up = Looking(made, .5f, 1, 0), low = Looking(made, .5f, 0, 0);
    for (const DrawnEye &e : {kLeft, kRight}) {
        const auto m = Iris(middle, e), l = Iris(left, e), r = Iris(right, e), u = Iris(up, e), d = Iris(low, e);
        std::printf("  in the middle %d of 255 from without; iris at %.1f %.1f (%.0f px), left %.1f, right %.1f, up %.1f, down %.1f\n", most, m[0], m[1], m[2], l[0], r[0], u[1], d[1]);
        CHECK(l[0] < m[0] - 2.5 && r[0] > m[0] + 2.5 && std::abs(l[0] + r[0] - 2 * m[0]) < 1.5 && u[1] < m[1] - 0.4 && d[1] > m[1] + 0.4);
        // Nothing of it is lost on the way, and nothing of it left behind.
        for (const auto &at : {l, r, u, d}) CHECK(std::abs(at[2] - m[2]) < 0.15 * m[2]);
    }
    CHECK(most <= 3);
    const double near_ = Iris(right, kLeft)[0] - Iris(middle, kLeft)[0], far_ = Iris(right, kRight)[0] - Iris(middle, kRight)[0];
    CHECK(std::abs(near_ - far_) < 1);
    // Outside the lines of the lids nothing changes, wherever they look; shut, nothing of the eye is seen.
    const auto within = [&](double x, double y) {
        for (const Eye &eye : Pair()) {
            const auto at = [&](const std::array<Eye::Point, Eye::kPoints> &points) {
                const std::vector<Eye::Point> line = app::eyefinder::Curve(eye.corners[0], points, eye.corners[1], 60);
                for (size_t i = 0; i + 1 < line.size(); ++i)
                    if (const double l = line[i].x * kFaceWidth, r = line[i + 1].x * kFaceWidth; x >= l && x < r) return (line[i].y + (line[i + 1].y - line[i].y) * (x - l) / (r - l)) * kFaceHeight;
                return -1.0;
            };
            if (const double lash = at(eye.lash), lower = at(eye.lower); lash >= 0 && y > lash - 2 && y < lower + 1.5) return true;
        }
        return false;
    };
    const auto outside = [&](const Made &of) {
        const sd::Pixels still = Looking(of, .5f, .5f, 0), ways[] = {Looking(of, 0, .5f, 0), Looking(of, 1, .5f, 0), Looking(of, 0, 0, 0), Looking(of, 1, 1, 0)};
        int off = 0;
        for (int y = 80; y < 170; ++y)
            for (int x = 70; x < 350; ++x)
                for (int c = 0; c < 3; ++c) {
                    const size_t at = ((size_t)y * kFaceWidth + x) * 4 + c;
                    int change = 0;
                    for (const sd::Pixels &p : ways) change = std::max(change, std::abs(p.bytes[at] - still.bytes[at]));
                    if (change > 6) off += !within(x + 0.5, y + 0.5);
                }
        return off;
    };
    CHECK(outside(made) == 0);
    // Nor is anything dark left in the eye where the iris was, in any place that shows once that has gone to a side. An iris
    // close to a corner goes under the skin there, where it ends: the hardest of it.
    for (const double aside : {0.0, -18.0, 18.0}) {
        sd::Pixels face = *Face();
        std::vector<Eye> two = Pair();
        for (const DrawnEye &e : {kLeft, kRight})
            for (int y = (int)e.cy - 20; y < e.cy + 20; ++y)
                for (int x = (int)e.cx - kEyeHalf + 1; x < e.cx + kEyeHalf; ++x) {
                    if (y + 0.5 <= e.upper(x + 0.5) + kLash + 0.5 || y + 0.5 >= e.lower(x + 0.5) - 1.5) continue;
                    const bool in = std::hypot(x + 0.5 - e.cx - aside, (y + 0.5 - e.cy - 1) / 1.2) < 12;
                    for (int c = 0; c < 3; ++c) face.bytes[((size_t)y * kFaceWidth + x) * 4 + c] = in ? 60 : 240;
                }
        for (size_t i = 0; i < two.size(); ++i) {
            const DrawnEye &e = i ? kRight : kLeft;
            const auto at = [&](double x, double y) { return Eye::Point{(e.cx + aside + x) / kFaceWidth, (e.cy + 1 + y) / kFaceHeight}; };
            two[i].iris = Eye::Iris{at(0, 0), at(12, 0), at(0, 14.4)};
        }
        Made moved;
        CHECK(Make(face, two, style, &moved, &why) && moved.iris.width > 0);
        int dark = 0;
        for (const DrawnEye &e : {kLeft, kRight})
            for (int y = (int)e.cy - 16; y < e.cy + 16; ++y)
                for (int x = (int)e.cx - kEyeHalf + 4; x < e.cx + kEyeHalf - 4; ++x)
                    if (y > e.upper(x + 0.5) + kLash + 1.5 && y < e.lower(x + 0.5) - 3) dark += moved.eye.bytes[((size_t)(y - moved.area.top) * moved.eye.width + x - moved.area.left) * 4 + 1] < 150;
        std::printf("  an iris %.0f aside leaves %d dark pixels behind\n", aside, dark);
        CHECK(dark == 0);
    }
    // On a screen larger than the picture no line shows where the iris's pixels end: no more than its soft outline gives.
    const auto line = [&](const Made &of) {
        const sd::Pixels with = Looking(of, .5f, .5f, 0, .5), without = Drawn(plain, 0, 0, .5);
        int far_ = 0;
        for (size_t i = 0; i < with.bytes.size(); ++i) far_ = std::max(far_, std::abs(with.bytes[i] - without.bytes[i]));
        std::printf("  between the pixels %d of 255 from without\n", far_);
        return far_;
    };
    CHECK(line(made) <= 25);
    // Nor with an iris that goes on far under the lids and looks as far as it can.
    {
        std::vector<Eye> large = eyes;
        for (Eye &eye : large) eye.iris->under.y += 12.0 / kFaceHeight, eye.iris->side.x += 8.0 / kFaceWidth;
        app::project::EyeStyle most_ = style;
        most_.reach = app::project::EyeStyle::kMostReach;
        Made wide;
        CHECK(Make(*Face(), large, most_, &wide, &why) && outside(wide) == 0 && line(wide) <= 25);
    }
    CHECK(Open(Looking(made, 1, 0, 1), kLeft) == 0 && Open(Looking(made, 0, 1, 1), kRight) == 0);
    // Further where it is asked for; an eye without an iris stays as it is, and with none there is no such layer.
    Made other;
    style.reach = 1.5;
    CHECK(Make(*Face(), eyes, style, &other, &why) && Iris(Looking(other, 1, .5f, 0), kLeft)[0] > Iris(right, kLeft)[0] + 1);
    style.reach = 1;
    eyes[1].iris.reset();
    CHECK(Make(*Face(), eyes, style, &other, &why) && std::abs(Iris(Looking(other, 1, .5f, 0), kRight)[0] - Iris(middle, kRight)[0]) < 0.2);
    eyes[0].iris.reset();
    CHECK(Make(*Face(), eyes, style, &other, &why) && other.iris.bytes.empty() && other.eye.bytes == plain.eye.bytes && other.skin.bytes == plain.skin.bytes);
}

// What is painted on the skin shows once the eye is closed and not before, whatever the eyes are made with afterwards;
// a stroke by cloning carries what lies beside.
TEST(EyeSkinKeepsWhatWasPaintedOnIt) {
    using namespace app::eyemaker;
    const std::vector<Eye> eyes = Pair();
    Made made;
    std::wstring why;
    Repair repair;
    // With the colour of the iris of the other eye, so that it cannot be missed, over the middle of the left lid.
    Stroke stroke;
    const double y = kLeft.upper(kLeft.cx) + 8;
    stroke.points = {{kLeft.cx - 8, y}, {kLeft.cx + 8, y}};
    stroke.radius = 4, stroke.softness = 0.2, stroke.from = {20, 20};
    sd::Pixels face = *Face();
    const auto green = [](const sd::Pixels &p, double x, double at) { const uint8_t *c = &p.bytes[((size_t)(int)at * p.width + (int)x) * 4]; return c[1] > c[2] + 40 && c[1] > c[0] + 40; };
    for (int j = 110; j < 116; ++j)
        for (int i = 205; i < 211; ++i) face.bytes[((size_t)j * face.width + i) * 4] = 40, face.bytes[((size_t)j * face.width + i) * 4 + 1] = 200, face.bytes[((size_t)j * face.width + i) * 4 + 2] = 40;
    stroke.from = {208, 113};
    CHECK(Make(face, eyes, {}, &made, &why, &repair, &stroke) && repair.Any());
    const sd::Pixels shut = Drawn(made, 1, 1), open = Drawn(made, 0, 0);
    CHECK(green(shut, kLeft.cx, y) && !green(open, kLeft.cx, y) && Open(open, kLeft) > 700);
    app::project::EyeStyle other;
    other.closed = 1, other.strands = false;
    CHECK(Make(face, eyes, other, &made, &why, &repair) && green(Drawn(made, 1, 1), kLeft.cx, y));
    Repair none;
    CHECK(Make(face, eyes, {}, &made, &why, &none) && !green(Drawn(made, 1, 1), kLeft.cx, y));
    // Cloned from where the first of its points is over that green: only there.
    stroke.clone = true;
    stroke.points = {{kLeft.cx, y}, {kLeft.cx + 14, y}};
    CHECK(Make(face, eyes, {}, &made, &why, &none, &stroke) && green(Drawn(made, 1, 1), kLeft.cx, y) && !green(Drawn(made, 1, 1), kLeft.cx + 12, y));
}

// Where the brush is said to change something it does, and where it is said not to nothing changes.
TEST(EyeSkinIsPaintedWhereItIsSaidToBe) {
    using namespace app::eyemaker;
    const std::vector<Eye> eyes = Pair();
    // A colour found nowhere else, so that a dab never paints what is there already.
    sd::Pixels face = *Face();
    for (int j = 110; j < 116; ++j)
        for (int i = 205; i < 211; ++i) face.bytes[((size_t)j * face.width + i) * 4] = 40, face.bytes[((size_t)j * face.width + i) * 4 + 1] = 200, face.bytes[((size_t)j * face.width + i) * 4 + 2] = 40;
    // A figure that ends above its eyes.
    for (int i = 0; i < face.width * 70; ++i) face.bytes[(size_t)i * 4 + 3] = 0;
    RECT area{};
    const sd::Pixels reach = Reach(face, eyes, {}, &area);
    CHECK(sd::Valid(reach) && reach.width == area.right - area.left && reach.height == area.bottom - area.top && area.left >= 0 && area.right <= face.width);
    const auto takes = [&](double x, double y) { return (int)reach.bytes[(size_t)((int)y - area.top) * reach.width + (int)x - area.left]; };
    const auto can = [&](double x, double y) { return takes(x, y) > 0; };
    // Over the eye as far as it closes, not below it; and round it as far as the lashes may go, not over the rest of the face.
    const double top = kLeft.upper(kLeft.cx);
    CHECK(takes(kLeft.cx, top - 12) == 255 && takes(kLeft.cx, top + 8) == 255 && takes(kLeft.cx - kEyeHalf - 6, kLeft.cy) == 255 && !can(kLeft.cx, area.bottom - 2));
    CHECK(area.top < 60 && area.left < kLeft.cx - kEyeHalf - 45 && !can(kLeft.cx, 65) && !can(area.left + 2, 72) && !can(kLeft.cx - kEyeHalf - 40, kLeft.cy));
    // It ends little by little.
    int step = 0;
    for (double x = area.left + 1; x < kLeft.cx - kEyeHalf; ++x) step = std::max(step, std::abs(takes(x, kLeft.cy) - takes(x - 1, kLeft.cy)));
    CHECK(step > 0 && step < 64);
    Made was;
    std::wstring why;
    CHECK(Make(face, eyes, {}, &was, &why));
    int changed = 0, same = 0;
    for (double y = area.top + 4; y < area.bottom - 4; y += 9)
        for (double x = area.left + 4; x < area.right - 4; x += 23) {
            // All of a dab on one side.
            const bool on = can(x, y);
            bool all = true;
            for (int j = -3; j <= 3; ++j)
                for (int i = -3; i <= 3; ++i) all = all && can(x + i, y + j) == on;
            if (!all) continue;
            Stroke dab;
            dab.points = {{x, y}}, dab.radius = 2, dab.softness = 0, dab.from = {208, 113};
            Repair repair;
            Made made;
            CHECK(Make(face, eyes, {}, &made, &why, &repair, &dab));
            const bool alike = EqualRect(&made.area, &was.area) && made.eye.bytes == was.eye.bytes && made.skin.bytes == was.skin.bytes && made.lashes.bytes == was.lashes.bytes;
            if (on) changed += !alike;
            else same += alike;
            if (alike == on) std::printf("  a dab at %.0f, %.0f %s\n", x, y, on ? "changes nothing" : "changes something");
            CHECK(alike != on);
        }
    std::printf("  %d dabs changed something, %d nothing\n", changed, same);
    CHECK(changed > 10 && same > 3);
    CHECK(Reach(face, {}, {}, &area).bytes.empty());
}

namespace {

// The face's own mesh, close round its eyes, held by one bone.
std::shared_ptr<rig::Rig> FaceRig(const sd::Pixels *finer = nullptr) {
    const std::vector<rig::Bone> bones{{L"head-1", -1, .5, .95, .5, .1, true}};
    rig::MeshOptions options;
    options.spacing = 1.0 / 32;
    options.finer = finer;
    rig::Mesh mesh;
    auto r = std::make_shared<rig::Rig>();
    CHECK(rig::BuildMesh(*Face(), nullptr, &bones, options, &mesh, nullptr) && rig::Bind(mesh, bones, r.get(), nullptr));
    return r;
}

}  // namespace

// Without layers of their own: shapes of the figure's mesh press each eye into a line.
TEST(EyesCloseOnTheFiguresOwnMesh) {
    using namespace app::eyemaker;
    const std::vector<Eye> eyes = Pair();
    const sd::Pixels finer = Round(*Face(), eyes);
    CHECK(sd::Valid(finer));
    const auto r = FaceRig(&finer);
    r->shapes = Shapes(r->mesh, *Face(), eyes, {});
    CHECK(r->shapes.size() == 2 && r->shapes[0].id == L"blink-left" && r->shapes[1].id == L"blink-right");
    const auto drawn = [&](float left, float right) {
        sd::Pixels all = *Face();
        Lay(&all, {0, 0, kFaceWidth, kFaceHeight}, *Face(), r.get(), {left, right});
        return all;
    };
    const int open = Open(drawn(0, 0), kLeft), shut = Open(drawn(1, 1), kLeft);
    std::printf("  on the figure's mesh of %zu points: %d pixels open, %d shut\n", r->mesh.vertices.size(), open, shut);
    CHECK(open > 700 && shut < open / 8 && Open(drawn(1, 0), kRight) == Open(drawn(0, 0), kRight));
}

// The closing eyes of a project's layer: a group just over it, attached to it, and a blink; one step; made again with
// everything else kept; as shapes of the layer's own rig and back, the tracks going along; gone, hidden and moved with
// the layer, and pushed by the effects that push it there. The state keeps what they were made with.
TEST(ProjectKeepsTheClosingEyesOfALayer) {
    namespace scene = app::sceneedit;
    namespace maker = app::eyemaker;
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    CHECK(page.projects.Picture(page.library, *Face(), {L"", -1}, L"", &page.made, &page.why));
    const auto now = [&]() -> const app::project::Animation & { return *page.projects.now().animation; };
    const std::vector<Eye> eyes = Pair();
    json::Writer lines;
    lines.BeginObject().Member(L"do", L"eyesSet").Member(L"id", L"layer-2").Key(L"eyes").BeginArray();
    for (const Eye &eye : eyes) scene::WriteEye(lines, eye);
    lines.EndArray().EndObject();
    CHECK(page.Edit(lines.text(), 1));

    app::project::Folder &folder = *page.projects.folder();
    app::scenedrag::Canvas canvas;
    canvas.width = 640, canvas.height = 360;
    canvas.own = [&](const scenegraph::Placed &p) {
        const auto named = now().scene.pixels.find(p.source);
        int w = 0, h = 0;
        return named != now().scene.pixels.end() && folder.SizeOf(named->second, &w, &h) ? scenegraph::Size{(double)w, (double)h} : scenegraph::Size{};
    };
    const auto keep = [&](const rig::Rig &r) {
        std::vector<uint8_t> bytes = rig::Write(r);
        const int size = (int)bytes.size();
        return folder.Put({sd::Format::Rig, size, 1, std::move(bytes)});
    };
    std::wstring file;
    app::rigedit::Made bones;
    bones.rig = FaceRig();
    CHECK(page.projects.Bend(page.library, L"layer-2", bones, false, &file, &page.made, &page.why, L"", canvas));
    canvas.rig = [rig = bones.rig](const std::wstring &asset) { return asset == L"rig-1" ? rig : nullptr; };

    const auto made = [&](const app::project::EyeStyle &style, bool whole, std::vector<Eye> of, const std::wstring &repair = L"") {
        scene::EyesMade m;
        m.layer = L"layer-2", m.whole = whole, m.style = style, m.repair = repair;
        app::rigedit::Made own;
        std::wstring kept;
        rig::Rig r = *bones.rig;
        if (whole) {
            r.shapes = maker::Shapes(r.mesh, *Face(), of, style);
            for (const rig::Shape &s : r.shapes) m.shapes.push_back(s.id);
        } else {
            maker::Made all;
            std::wstring why;
            CHECK(maker::Make(*Face(), of, style, &all, &why));
            for (const rig::Shape &s : all.skinRig.shapes) m.shapes.push_back(s.id);
            if (all.iris.width > 0) m.iris = folder.Put(all.iris), m.irisRig = keep(all.irisRig);
            for (const Eye &eye : of)
                if (style.gaze && eye.iris) m.irises.push_back(*eye.iris);
            m.eye = folder.Put(all.eye), m.skin = folder.Put(all.skin), m.lashes = folder.Put(all.lashes), m.skinRig = keep(all.skinRig), m.lashesRig = keep(all.lashesRig);
            m.part = {all.area.left / (double)kFaceWidth, all.area.top / (double)kFaceHeight, all.area.right / (double)kFaceWidth, all.area.bottom / (double)kFaceHeight};
        }
        kept = keep(r);
        own = app::rigedit::Same(std::move(r));
        page.projects.Gesture(0);
        return page.projects.PutEyes(page.library, m, &own, kept, canvas, &page.made, &page.why) && page.projects.Save();
    };
    const auto find = [&](const std::wstring &id) {
        scenegraph::Document d;
        CHECK(scenegraph::Parse(now().scene.document, scenegraph::Mode::Package, &d, nullptr));
        const std::function<std::optional<xml::Element>(const xml::Element &)> in = [&](const xml::Element &e) -> std::optional<xml::Element> {
            if (const std::wstring *is = e.Find(L"id"); is && *is == id && e.name != L"shape") return e;
            for (const xml::Element &c : e.children)
                if (const auto f = in(c)) return f;
            return std::nullopt;
        };
        return in(d.xml);
    };
    const auto attribute = [&](const std::wstring &id, const wchar_t *name) {
        const auto e = find(id);
        const std::wstring *v = e ? e->Find(name) : nullptr;
        return v ? *v : std::wstring();
    };
    const auto shape = [&](const std::wstring &layer, const std::wstring &id) {
        const auto e = find(layer);
        for (const xml::Element &c : e ? e->children : std::vector<xml::Element>{})
            if (c.name == L"shape" && *c.Find(L"id") == id) return xml::Write(c);
        return std::string();
    };
    const auto tracks = [](std::string text) { return text.substr(std::min(text.size(), text.find("<keys"))); };

    // What the additive track of a shape is called.
    const auto called = [&](const std::wstring &layer, const std::wstring &id) {
        const auto e = find(layer);
        for (const xml::Element &c : e ? e->children : std::vector<xml::Element>{})
            if (c.name == L"shape" && *c.Find(L"id") == id)
                for (const xml::Element &keys : c.children)
                    if (keys.Find(L"add"))
                        if (const auto name = now().names.find(*keys.Find(L"id")); name != now().names.end()) return name->second;
        return std::wstring();
    };
    const std::wstring twice = i18n::Tr("eyes.clip_twice");

    const std::string open = page.Now();
    CHECK(made({}, false, eyes) && page.made == std::vector<std::wstring>{L"eyes-1"});
    const std::string shut = page.Now();
    for (const wchar_t *id : {L"eyelid-1", L"lashes-1"}) CHECK(!twice.empty() && called(id, L"left") == twice && called(id, L"right") == twice);
    CHECK(attribute(L"eyes-1", L"attach") == L"layer-2" && find(L"clip-1") && find(L"clip-2") && now().lids.at(L"layer-2").group == L"eyes-1" && now().lids.at(L"layer-2").count == 2);
    CHECK(shape(L"eyelid-1", L"left").find("clip-1") != std::string::npos && shape(L"lashes-1", L"right").find("clip-2") != std::string::npos);
    // Their pictures go into a package uncompressed.
    for (const wchar_t *id : {L"eyeball-1", L"eyelid-1", L"lashes-1"}) CHECK(attribute(attribute(id, L"source"), L"exact") == L"true");
    // Over the part of the layer they were made of.
    {
        const auto tops = scene::Tops(now());
        CHECK(tops.size() == 3 && tops[2].id == L"eyes-1");
        const double layer = wcstod(attribute(L"layer-2", L"width").c_str(), nullptr), across = layer > 0 ? layer : now().lids.at(L"layer-2").width;
        maker::Made all;
        std::wstring why;
        CHECK(maker::Make(*Face(), eyes, {}, &all, &why));
        CHECK(std::abs(wcstod(attribute(L"eyeball-1", L"x").c_str(), nullptr) - across * all.area.left / kFaceWidth) < 0.01);
        CHECK(std::abs(wcstod(attribute(L"eyelid-1", L"width").c_str(), nullptr) - across * (all.area.right - all.area.left) / kFaceWidth) < 0.01);
    }
    CHECK(page.Undo() && page.Now() == open && page.Redo() && page.Now() == shut);
    {
        app::project::Moment read;
        CHECK(app::project::Parse(shut, &read) && read.animation && read.animation->lids == now().lids && app::project::Serialize(read) == shut);
    }

    // The person's own: a key, the clip, a name. Made again, it is as they left it, and only the pictures and the rigs are others.
    CHECK(page.Edit(LR"({"do":"keySet","id":"lashes-1/shape:left","property":"weight","at":0.12,"value":"0.8"},{"do":"clipSet","clip":"clip-1","values":{"gap":"3-9"}},{"do":"rename","id":"eyelid-1","name":"Mine"})", 2));
    const std::string theirs = now().scene.document, weight = shape(L"lashes-1", L"left");
    const auto pixels = now().scene.pixels;
    app::project::EyeStyle other;
    other.closed = 0.5, other.curve = -0.25, other.strands = false;
    CHECK(made(other, false, eyes) && now().scene.document == theirs && now().names.at(L"eyelid-1") == L"Mine" && now().lids.at(L"layer-2").style == other);
    CHECK(now().scene.pixels != pixels && now().scene.pixels.size() == pixels.size());
    // One eye fewer, and two again: the one that comes back blinks in the same clip.
    CHECK(made(other, false, {eyes[0]}) && shape(L"lashes-1", L"right").empty() && shape(L"lashes-1", L"left") == weight);
    CHECK(made(other, false, eyes) && shape(L"lashes-1", L"right").find("clip-1") != std::string::npos && shape(L"lashes-1", L"left") == weight);
    CHECK(called(L"lashes-1", L"right") == twice);

    // With the iris a layer of its own: between the eye and the skin, looking about in two clips more; made again it keeps
    // what the person did to it; without it once more, all is as it was.
    {
        std::vector<Eye> looking = eyes;
        for (Eye &eye : looking) eye.iris = app::eyefinder::FindIris(*Face(), eye).iris;
        app::project::EyeStyle about = other;
        about.gaze = true, about.reach = 1.2;
        const std::string before = now().scene.document;
        CHECK(made(about, false, looking) && now().lids.at(L"layer-2").iris == L"iris-1" && now().lids.at(L"layer-2").style == about);
        CHECK(scene::EyesOf(now(), L"layer-2") == looking && now().lids.at(L"layer-2").from == scene::EyesOfNow(now(), L"layer-2", true) && scene::EyesOfNow(now(), L"layer-2", true) != scene::EyesOfNow(now(), L"layer-2", false));
        std::vector<std::wstring> order;
        const auto group = find(L"eyes-1");
        for (const xml::Element &c : group ? group->children : std::vector<xml::Element>{})
            if (c.name == L"layer") order.push_back(*c.Find(L"id"));
        CHECK((order == std::vector<std::wstring>{L"eyeball-1", L"iris-1", L"eyelid-1", L"lashes-1"}));
        CHECK(find(L"clip-3") && find(L"clip-4") && attribute(attribute(L"iris-1", L"source"), L"exact") == L"true");
        const std::string across = shape(L"iris-1", L"look-across");
        CHECK(across.find("weight=\"0.5\"") != std::string::npos && across.find("clip-3") != std::string::npos && across.find("add=\"true\"") != std::string::npos && shape(L"iris-1", L"look-middle").find("weight=\"1\"") != std::string::npos);
        // Each of the two has a second movement laid over it, called what its clip is.
        const std::wstring more = i18n::Tr("eyes.clip_gaze_more");
        CHECK(!more.empty() && called(L"iris-1", L"look-across") == more && called(L"iris-1", L"look-up") == more && now().names.at(L"clip-4") == more);
        const std::string state = page.Now();
        app::project::Moment read;
        CHECK(app::project::Parse(state, &read) && read.animation && read.animation->lids == now().lids && read.animation->eyes == now().eyes && app::project::Serialize(read) == state);
        CHECK(page.Edit(LR"({"do":"keySet","id":"iris-1/shape:look-up","property":"weight","at":1.3,"value":"0.9"},{"do":"clipSet","clip":"clip-3","values":{"gap":"5-9"}})", 20));
        const std::string mine = now().scene.document;
        about.reach = 0.8;
        CHECK(made(about, false, looking) && now().scene.document == mine);
        CHECK(made(other, false, looking) && !find(L"iris-1") && !find(L"clip-3") && !find(L"clip-4") && find(L"clip-1") && now().lids.at(L"layer-2").iris.empty());
        CHECK(now().scene.document == before && scene::EyesOf(now(), L"layer-2") == looking);
        // With the eyes as shapes of the layer's mesh it goes too.
        CHECK(made(about, false, looking) && find(L"iris-1") && made(about, true, looking) && !find(L"iris-1") && !find(L"clip-3") && !now().lids.at(L"layer-2").style.gaze);
        CHECK(made(other, false, looking));
    }

    // On the layer's own mesh, and back.
    CHECK(made(other, true, eyes) && !find(L"eyes-1") && now().lids.at(L"layer-2").whole() && tracks(shape(L"layer-2", L"blink-left")).find("0.8") != std::string::npos);
    CHECK(called(L"layer-2", L"blink-left") == twice && called(L"layer-2", L"blink-right") == twice);
    CHECK(made(other, false, eyes) && shape(L"layer-2", L"blink-left").empty() && tracks(shape(L"lashes-1", L"left")).find("0.8") != std::string::npos);

    // With the layer: hidden, moved, pushed, gone.
    CHECK(page.Edit(LR"({"do":"set","id":"layer-2","values":{"hidden":"true"}})", 3) && attribute(L"eyes-1", L"hidden") == L"true");
    CHECK(page.Edit(LR"({"do":"set","id":"layer-2","values":{"hidden":null,"opacity":"0.5"}})", 4) && attribute(L"eyes-1", L"hidden").empty() && attribute(L"eyes-1", L"opacity") == L"0.5");
    CHECK(page.Edit(LR"({"do":"add","kind":"fill","color":"#FF0000","parent":"","at":0},{"do":"move","ids":["layer-2"],"parent":"","at":0})", 5));
    {
        const auto tops = scene::Tops(now());
        CHECK(tops.size() == 4 && tops[0].id == L"layer-2" && tops[1].id == L"eyes-1");
    }
    CHECK(page.Edit(LR"({"do":"effectAdd","id":"layer-2","type":"breathe","at":0,"values":{"amount":"0.05"}},{"do":"effectAdd","id":"layer-2","type":"glow","at":1,"values":{}})", 6));
    CHECK(attribute(L"breathe-1-eyes", L"amount") == L"0.05" && !find(L"glow-1-eyes") && attribute(L"bounds-1", L"opacity") == L"0");
    CHECK(page.Edit(LR"({"do":"effectSet","effect":"breathe-1","values":{"amount":"0.02"}})", 7) && attribute(L"breathe-1-eyes", L"amount") == L"0.02");
    // Only where it is let through: an area that leaves the eyes out needs nothing of them.
    sd::Pixels below{sd::Format::Mask, 42, 26, std::vector<uint8_t>(42 * 26)};
    std::fill(below.bytes.begin() + 42 * 20, below.bytes.end(), (uint8_t)255);
    CHECK(page.projects.SetArea(page.library, {L"breathe-1", false}, &below, {}, &page.why) && !find(L"breathe-1-eyes") && !find(L"bounds-1"));
    const std::string last = page.Now();
    CHECK(page.Edit(LR"({"do":"remove","ids":["layer-2"]})", 8) && !find(L"eyes-1") && !find(L"clip-1") && now().lids.empty());
    CHECK(page.Undo() && page.Now() == last);
    const std::wstring dir = folder.dir();
    page.Close();
    CHECK(page.Open(dir) && page.Now() == last);
}

// A line of closing eyes that this program did not write makes the state none of its own.
TEST(ProjectStateRefusesClosingEyesItDidNotWrite) {
    app::project::Moment m, back;
    m.theme = app::project::Text("");
    m.edits = app::project::Text("");
    auto a = std::make_shared<app::project::Animation>();
    a->scene.document = "<scene/>";
    app::project::EyeParts p;
    p.group = L"eyes-1", p.eye = L"eyeball-1", p.skin = L"eyelid-1", p.lashes = L"lashes-1", p.from = L"0123456789abcdef";
    p.count = 2, p.width = 811.5, p.height = 1080.1234, p.style = {0.6, 0.75, -0.2, false}, p.repairX = 12, p.repairY = 7;
    p.repair = std::wstring(64, L'a');
    a->lids[L"layer-2"] = p;
    app::project::EyeParts whole;
    whole.count = 1;
    a->lids[L"layer-3"] = whole;
    m.animation = a;
    const std::string text = app::project::Serialize(m);
    CHECK(app::project::Parse(text, &back) && back.animation && back.animation->lids == a->lids && app::project::Serialize(back) == text);
    p.iris = L"iris-1", p.style.gaze = true, p.style.reach = 1.25;
    a->lids[L"layer-2"] = p;
    CHECK(app::project::Parse(app::project::Serialize(m), &back) && back.animation && back.animation->lids == a->lids);
    a->lids[L"layer-2"].style.reach = 3;
    CHECK(!app::project::Parse(app::project::Serialize(m), &back));
    a->lids[L"layer-2"] = p;
    a->lids[L"layer-2"].count = 3;
    CHECK(!app::project::Parse(app::project::Serialize(m), &back));
    a->lids[L"layer-2"] = p;
    a->lids[L"layer-2"].style.closed = 4;
    CHECK(!app::project::Parse(app::project::Serialize(m), &back));
}
