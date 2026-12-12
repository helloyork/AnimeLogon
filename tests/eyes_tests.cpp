// The eyes of a layer's picture (eyefinder.h): found in a box the person draws, and kept with the project
// (projectfolder.h Eye) through edits, undo and a project opened again.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

#include "animelogon/scenedraft.h"
#include "animelogon/text.h"
#include "eyefinder.h"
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
    // Three lines for one layer: the hash is made again, so that only the lines are wrong.
    a->eyes[L"layer-2"].push_back(eye);
    CHECK(!app::project::Parse(app::project::Serialize(m), &back));
    a->eyes[L"layer-2"] = {eye};
    a->eyes[L"layer-2"][0].box[0] = 1.5;
    CHECK(!app::project::Parse(app::project::Serialize(m), &back));
}
