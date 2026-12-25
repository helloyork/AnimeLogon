// Where a scene's layers are on a display (scenestage.h) against what the renderer draws, here on WARP; a
// scene lying on the display as its picture did; and layers moved, sized and turned by the pointer
// (app/src/scenedrag.h), on their own, as edits of a project, and on the stage with the sandboxed renderer
// where the machine has a graphics card (app/src/livestage.h).
#include "check.h"

#include <windows.h>
#include <d3d11.h>
#include <wincrypt.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <new>
#include <random>

#include "animelogon/placement.h"
#include "animelogon/scenehost.h"
#include "animelogon/scenestage.h"
#include "animelogon/text.h"
#include "json.h"
#include "layout.h"
#include "livestage.h"
#include "project_box.h"
#include "renderer.h"
#include "scenedrag.h"
#include "sceneedit.h"

using namespace animelogon;
using Microsoft::WRL::ComPtr;
namespace drag = app::scenedrag;
namespace edit = app::sceneedit;
namespace sd = animelogon::scenedraft;
namespace sg = animelogon::scenegraph;

namespace {

// The renderer as scene.exe has it for a scene being made, without the process.
struct Screen {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> output, staging;
    scene::Renderer renderer;
    std::wstring why;
    int width, height;
    uint32_t numbers = 0;
    Screen(int w, int h) : width(w), height(h) {
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w;
        d.Height = h;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        CHECK(device && SUCCEEDED(device->CreateTexture2D(&d, nullptr, &output)));
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        CHECK(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging)) && renderer.OpenDraft(device.Get(), w, h, &why));
    }
    uint32_t Put(const sd::Pixels &p) {
        const uint32_t n = ++numbers;
        CHECK(renderer.MakePicture(n, p.format == sd::Format::Mask, p.width, p.height, &why));
        CHECK(renderer.FillPicture(n, {0, 0, p.width, p.height}, p.bytes.data(), p.bytes.size(), &why));
        return n;
    }
    std::vector<uint8_t> Draw(const scene::Inputs &in) {
        float ms = 0;
        std::vector<uint8_t> out((size_t)width * height * 4);
        CHECK(renderer.Draw(in, nullptr, output.Get(), 1, &ms, &why));
        context->CopyResource(staging.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return out;
        for (int y = 0; y < height; ++y) memcpy(&out[(size_t)y * width * 4], (uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)width * 4);
        context->Unmap(staging.Get(), 0);
        return out;
    }
};

sg::Document Read(const std::string &text) {
    sg::Document d;
    std::wstring why;
    const bool ok = sg::Parse(text, sg::Mode::Package, &d, &why);
    if (!ok) std::printf("  %s\n  %s\n", ToUtf8(why).c_str(), text.c_str());
    CHECK(ok);
    return d;
}

// Scenes made at random: a white fill, "target", in up to three groups one in the other, turned, scaled and
// sized, with unseen neighbours that make the groups as large as they are, everything moving.
struct Maker {
    std::mt19937 random;
    explicit Maker(unsigned seed) : random(seed) {}
    double Between(double a, double b) { return a + (b - a) * (random() % 10001) / 10000.0; }
    bool Often(int percent) { return (int)(random() % 100) < percent; }
    std::string Number(const char *name, double a, double b) { return ToUtf8(Format(L" %hs=\"%.3f\"", name, Between(a, b))); }
    std::string Pose() {
        static const char *const kAnchors[] = {"top-left", "top", "top-right", "left", "center", "right", "bottom-left", "bottom", "bottom-right"};
        std::string s;
        if (Often(50)) s += std::string(" anchor=\"") + kAnchors[random() % 9] + "\"";
        if (Often(70)) s += Number("rotation", -180, 180);
        if (Often(40)) s += Number("scale", .6, 1.5);
        if (Often(30)) s += Number("scale-x", .7, 1.4);
        if (Often(30)) s += ToUtf8(Format(L" pivot=\"%.2f %.2f\"", Between(0, 1), Between(0, 1)));
        return s;
    }
    std::string Motions() {
        std::string s;
        if (Often(40)) s += "<wave property=\"x\"" + Number("amplitude", 5, 60) + Number("period", 2, 9) + "/>";
        if (Often(40)) s += "<wander property=\"rotation\"" + Number("amplitude", 2, 30) + Number("period", 2, 9) + "/>";
        if (Often(30)) s += ToUtf8(Format(L"<keys property=\"y\" duration=\"4\"><key at=\"0\" value=\"%.1f\"/><key at=\"2\" value=\"%.1f\"/></keys>", Between(0, 400), Between(0, 400)));
        return s;
    }
    std::string Neighbour(int n) {
        return ToUtf8(Format(L"<fill id=\"other-%d\" opacity=\"0\"", n)) + Number("x", 0, 500) + Number("y", 0, 400) + Number("width", 20, 400) + Number("height", 20, 300) + "/>";
    }
    std::string Scene(bool moves, bool screen) {
        std::string body = "<fill id=\"target\" color=\"#FFFFFF\"" + Number("x", 40, 500) + Number("y", 40, 400) + Number("width", 60, 500) + Number("height", 60, 400) +
                           Pose() + ">" + (moves ? Motions() : "") + "</fill>" + Neighbour(0);
        const int groups = (int)(random() % 4);
        for (int g = 0; g < groups; ++g) {
            std::string open = ToUtf8(Format(L"<group id=\"group-%d\"", g)) + Number("x", 0, 500) + Number("y", 0, 300) + Pose();
            if (Often(30)) open += Number("width", 200, 1200);
            if (Often(30)) open += Number("height", 200, 800);
            if (g == groups - 1 && Often(50)) open += Number("depth", 0, 1);
            // A group drawn on its own goes another way through the renderer.
            if (Often(30)) open += " opacity=\"0.999\"";
            body = open + ">" + (moves ? Motions() : "") + (Often(50) ? Neighbour(g + 1) + body : body + Neighbour(g + 1)) + "</group>";
        }
        if (screen && groups) body.insert(6, " space=\"screen\"");
        if (moves && Often(50)) body += "<camera><wave property=\"x\"" + Number("amplitude", 5, 60) + " period=\"5\"/><keys property=\"scale\" duration=\"3\"><key at=\"0\" value=\"1\"/><key at=\"2\" value=\"1.3\"/></keys></camera>";
        return ToUtf8(Format(L"<scene format=\"2\" name=\"t\" width=\"%d\" height=\"%d\">", 800 + (int)(random() % 5) * 320, 720 + (int)(random() % 3) * 240)) + body + "</scene>";
    }
    sg::Framing Framing() { return {(Scaling)(random() % 3), {(float)Between(0, 1), (float)Between(0, 1)}}; }
};

const sg::Place *Find(const std::vector<sg::Place> &places, const std::wstring &id) {
    for (const sg::Place &p : places)
        if (p.placed->node->id == id) return &p;
    return nullptr;
}

// How far inside the quad a point is, in pixels; negative outside.
double Depth(const std::array<sg::Point, 4> &q, double x, double y) {
    double area = 0, least = 1e9;
    for (int i = 0; i < 4; ++i) area += q[i].x * q[(i + 1) % 4].y - q[(i + 1) % 4].x * q[i].y;
    for (int i = 0; i < 4; ++i) {
        const sg::Point a = q[i], b = q[(i + 1) % 4];
        const double length = std::hypot(b.x - a.x, b.y - a.y);
        const double side = ((b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x)) / std::max(1e-9, length);
        least = std::min(least, area > 0 ? side : -side);
    }
    return least;
}
double Off(sg::Point a, sg::Point b) { return std::hypot(a.x - b.x, a.y - b.y); }

}  // namespace

TEST(SceneCornersAreWhereTheRendererDraws) {
    const int shapes[][2] = {{480, 270}, {640, 268}, {240, 400}, {400, 300}};
    int seen = 0, wrong = 0;
    for (int s = 0; s < 4; ++s) {
        const int w = shapes[s][0], h = shapes[s][1];
        Screen screen(w, h);
        for (int n = 0; n < 100; ++n) {
            Maker make(1000u * s + n);
            const std::string text = make.Scene(true, n % 7 == 3);
            const sg::Document d = Read(text);
            scene::Inputs in;
            in.data.time = make.Between(0, 20);
            in.framing = make.Framing();
            CHECK(screen.renderer.Show(text, {}, &screen.why));
            const std::vector<uint8_t> got = screen.Draw(in);
            const sg::Stage stage = sg::StageOn(d, w, h, in.framing);
            const sg::Frame frame = sg::EvaluateAll(d, {}, in.data);
            const std::vector<sg::Place> places = sg::Places(frame, {}, stage);
            const sg::Place *target = Find(places, L"target");
            CHECK(target && target->sized && !target->hidden);
            if (!target) return;
            const bool onDisplay = places.front().ground.screen && places.front().placed->node->id != L"other-0";
            const auto corners = target->Corners();
            int white = 0, bad = 0;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    double in_ = Depth(corners, x + .5, y + .5);
                    // Cut where the bars are, unless it is pinned to the display.
                    if (!onDisplay) in_ = std::min({in_, x + .5 - stage.left, stage.right - x - .5, y + .5 - stage.top, stage.bottom - y - .5});
                    const bool lit = got[((size_t)y * w + x) * 4] > 127;
                    white += lit;
                    if (std::abs(in_) > .6 && lit != (in_ > 0)) ++bad;
                }
            seen += white > 200;
            wrong += bad > 0;
            if (bad) std::printf("  shape %d scene %d: %d pixels elsewhere\n  %s\n", s, n, bad, text.c_str());
        }
    }
    std::printf("  400 scenes, %d with the layer in view\n", seen);
    CHECK(wrong == 0 && seen > 200);
}

// A picture as a wallpaper, and as a scene of its shape that shows nothing else.
// A wall of displays that covers the box round them has no displays to hold anything on; an L of three does, and of a
// corner none of them has, the anchor is the same corner of the display nearest it. Back from a place the same way.
TEST(SceneOnAnLShapedWallAnchorsWhereADisplayIs) {
    CHECK((sg::WallDisplays({{0, 0, 1920, 1080}, {1920, 0, 3840, 1080}}).empty()));
    CHECK((sg::WallDisplays({{0, 0, 1920, 1080}, {0, 1080, 1920, 2160}}).empty()));
    CHECK((sg::WallDisplays({{0, 0, 10, 10}, {10, 0, 20, 10}, {0, 10, 10, 20}, {10, 10, 20, 20}}).empty()));
    CHECK((sg::WallDisplays({{0, 0, 1920, 1080}}).empty()));
    // A display to the left of the primary one, one to the right below: the primary keeps the first place.
    const std::vector<sg::Area> l = sg::WallDisplays({{0, 0, 3840, 2160}, {3840, 0, 7680, 2160}, {0, 2160, 3840, 4320}});
    CHECK((l.size() == 3 && l[0] == sg::Area{0, 0, .5, .5} && l[1] == sg::Area{.5, 0, 1, .5} && l[2] == sg::Area{0, .5, .5, 1}));
    const std::vector<sg::Area> left = sg::WallDisplays({{0, 0, 100, 50}, {-100, 50, 0, 100}});
    CHECK((left.size() == 2 && left[0] == sg::Area{.5, 0, 1, .5} && left[1] == sg::Area{0, .5, .5, 1}));
    // The wall in stage units, as the display's ground of a 7680 x 4320 canvas at one point a pixel.
    sg::Ground g{sg::Affine{}, {7680, 4320}, true, l};
    const auto at = [&](int anchor) { const sg::Point p = sg::AnchorCorner(g, anchor); return std::array<double, 2>{p.x, p.y}; };
    // Of the corners the displays have and of the middles where they meet, the wall's own.
    CHECK(((at(0) == std::array<double, 2>{0, 0}) && (at(2) == std::array<double, 2>{7680, 0}) && (at(6) == std::array<double, 2>{0, 4320})));
    CHECK(((at(4) == std::array<double, 2>{3840, 2160}) && (at(5) == std::array<double, 2>{7680, 2160}) && (at(7) == std::array<double, 2>{3840, 4320})));
    // The bottom right is nobody's: the display on the right is nearer (2160 pixels up) than the one below (3840 left).
    CHECK(((at(8) == std::array<double, 2>{7680, 2160})));
    // A node 5 % of the height in from it, and back.
    sg::Placed p;
    p.anchor = 8;
    const sg::Point xy = sg::AnchorAt(g, p, {-5, -5});
    CHECK(std::abs(xy.x - (7680 - 216)) < 1e-9 && std::abs(xy.y - (2160 - 216)) < 1e-9);
    const sg::Point back = sg::AnchorFrom(g, p, xy);
    CHECK(std::abs(back.x + 5) < 1e-9 && std::abs(back.y + 5) < 1e-9);
    // Without the displays, the wall's corner.
    g.displays.clear();
    CHECK(((at(8) == std::array<double, 2>{7680, 4320})));
}

TEST(SceneLiesOnTheDisplayAsItsPictureDid) {
    const int shapes[][2] = {{960, 540}, {1032, 432}, {432, 768}, {640, 480}};
    const Focus focal[] = {{}, {.2f, .3f}, {1, 1}};
    for (const auto &size : {std::pair(1000, 667), std::pair(700, 1100)}) {
        // Stripes both ways, so that a step aside of less than a pixel shows.
        sd::Pixels p;
        p.width = size.first;
        p.height = size.second;
        p.bytes.resize((size_t)p.width * p.height * 4);
        const auto wave = [](double v) { return 127.5 + 100 * std::sin(v * 2 * 3.14159265358979 / 40); };
        for (int y = 0; y < p.height; ++y)
            for (int x = 0; x < p.width; ++x) {
                uint8_t *at = &p.bytes[((size_t)y * p.width + x) * 4];
                at[0] = 255;
                at[1] = (uint8_t)std::lround(wave(y + .5));
                at[2] = (uint8_t)std::lround(wave(x + .5));
                at[3] = 255;
            }
        const edit::Result made = edit::FromPicture(L"Sea", std::wstring(64, L'a'), p.width, p.height);
        CHECK(made);
        for (const auto &shape : shapes) {
            Screen screen(shape[0], shape[1]);
            const uint32_t number = screen.Put(p);
            CHECK(screen.renderer.Show(made.moment->scene.document, {{L"image-1", number}}, &screen.why));
            for (const Scaling fit : {Scaling::Fill, Scaling::Fit, Scaling::Stretch})
                for (const Focus &focus : focal) {
                    scene::Inputs in;
                    in.framing = {fit, focus};
                    const std::vector<uint8_t> got = screen.Draw(in);
                    const RECT canvas{0, 0, shape[0], shape[1]};
                    const layout::Mapping m = layout::Map(p.width, p.height, canvas, canvas, fit, focus);
                    // The stripes' steepest is 100 * 2 pi / 40 a pixel of the picture; one of the display is
                    // `per` of those.
                    const double perX = m.scaleX * p.width, perY = m.scaleY * p.height;
                    double worst = 0;
                    int bars = 0;
                    for (int y = 0; y < shape[1]; ++y)
                        for (int x = 0; x < shape[0]; ++x) {
                            const double u = (x + .5) * m.scaleX + m.offsetX, v = (y + .5) * m.scaleY + m.offsetY;
                            const uint8_t *at = &got[((size_t)y * shape[0] + x) * 4];
                            const double edge = std::min({u / m.scaleX, (1 - u) / m.scaleX, v / m.scaleY, (1 - v) / m.scaleY});
                            if (std::abs(edge) < 1) continue;
                            if (edge < 0) {
                                bars += at[0] != 0;
                                continue;
                            }
                            // Smaller levels are softer: compared where the picture is not much reduced.
                            if (std::max(perX, perY) > 1.6) continue;
                            worst = std::max(worst, std::abs(at[2] - wave(u * p.width)) / (15.7 * perX));
                            worst = std::max(worst, std::abs(at[1] - wave(v * p.height)) / (15.7 * perY));
                        }
                    if (worst >= 1 || bars) std::printf("  %dx%d on %dx%d, fit %d, focus %.1f: %.2f px away, %d lit in the bars\n", p.width, p.height, shape[0], shape[1], (int)fit, focus.x, worst, bars);
                    CHECK(worst < 1 && bars == 0);
                }
        }
    }
}

TEST(SceneSaysWhatCanBeSeenAtAPoint) {
    // A background; a picture opaque on its left half; one through a mask, in a turned group; a fill at
    // nearly nothing; particles over it all.
    const sg::Document d = Read(
        "<scene format=\"2\" name=\"t\" width=\"1000\" height=\"500\"><assets><image id=\"half\" file=\"a.png\"/><mask id=\"top\" file=\"b.png\"/></assets>"
        "<fill id=\"back\" color=\"#102030\"/>"
        "<layer id=\"left\" source=\"half\" x=\"100\" y=\"100\" width=\"200\" height=\"200\"/>"
        "<group id=\"g\" x=\"600\" y=\"100\" rotation=\"90\"><fill id=\"masked\" mask=\"top\" width=\"200\" height=\"200\" color=\"#FFFFFF\"/></group>"
        "<group id=\"faint\" opacity=\"0.05\"><fill id=\"in\" x=\"100\" y=\"100\" width=\"200\" height=\"200\" color=\"#FFFFFF\"/></group>"
        "<group id=\"gone\" opacity=\"0\"><fill id=\"unseen\" width=\"1000\" height=\"500\" color=\"#FFFFFF\"/></group>"
        "<particles id=\"snow\" preset=\"snow\"/></scene>");
    const sg::OwnSize own = [](const sg::Placed &) { return sg::Size{64, 64}; };
    const sg::Coverage coverage = [](const std::wstring &asset, double u, double v) { return asset == L"half" ? (u < .5 ? 1. : 0.) : v < .5 ? 1. : 0.; };
    const sg::Frame frame = sg::Evaluate(d, {}, {});
    const auto at = [&](double x, double y, sg::Framing framing = {}, double w = 1000, double h = 500) {
        std::wstring ids;
        for (const sg::Node *n : sg::Under(frame, own, sg::StageOn(d, w, h, framing), {x, y}, coverage)) ids += (ids.empty() ? L"" : L" ") + n->id;
        return ids;
    };
    CHECK(at(150, 200) == L"left back" && at(250, 200) == L"back" && at(50, 50) == L"back");
    // Turned a quarter clockwise, what was the top is on the right.
    CHECK(at(750, 200) == L"masked back" && at(650, 200) == L"back");
    // The bars show nothing, and the same point of the stage is elsewhere.
    CHECK(at(150, 200, {Scaling::Fit, {}}, 1000, 1000) == L"" && at(150, 450, {Scaling::Fit, {}}, 1000, 1000) == L"left back");
    const sg::Frame all = sg::EvaluateAll(d, {}, {});
    const std::vector<sg::Place> places = sg::Places(all, own, sg::StageOn(d, 1000, 500, {}));
    CHECK(Find(places, L"unseen")->hidden && !Find(places, L"in")->hidden && Find(places, L"unseen")->sized);
}

TEST(SceneAtRestIsWithoutItsMotions) {
    const sg::Document d = Read(
        "<scene format=\"2\" name=\"t\" width=\"1000\" height=\"500\">"
        "<fill id=\"a\" x=\"10\" y=\"20\" width=\"50\" height=\"50\"><wave property=\"x\" amplitude=\"30\" period=\"2\"/>"
        "<keys property=\"y\" duration=\"2\"><key at=\"0\" value=\"70\"/><key at=\"1\" value=\"90\"/></keys>"
        "<drive property=\"rotation\" by=\"clock.day\" from=\"15\" to=\"90\"/></fill>"
        "<fill id=\"b\" when=\"battery.state=charging\" width=\"50\" height=\"50\"/><group id=\"empty\"/></scene>");
    const sg::Frame f = sg::AtRest(d);
    CHECK(f.nodes.size() == 3 && f.nodes[0].x == 10 && f.nodes[0].y == 70 && f.nodes[0].rotation == 15 && f.nodes[0].shown && !f.nodes[1].shown);
    const std::vector<sg::Place> places = sg::Places(f, {}, sg::StageOn(d, 1000, 500, {}));
    CHECK(Find(places, L"b")->hidden && !Find(places, L"empty")->sized && Find(places, L"a")->sized);
    CHECK(sg::Evaluate(d, {}, {}).nodes.size() == 2);
}

// Whatever groups, turns and scales it is under, the layer goes where the pointer goes, and nothing else
// goes anywhere.
TEST(DraggedLayersFollowThePointer) {
    int dragged = 0, sized = 0, turned = 0;
    double worst = 0;
    for (int n = 0; n < 400; ++n) {
        Maker make(50000u + n);
        const std::string text = make.Scene(n % 3 == 0, n % 9 == 4);
        const sg::Document before = Read(text);
        const drag::Canvas canvas{1920, (double)(800 + make.random() % 600), make.Framing(), {}};
        const sg::Stage stage = sg::StageOn(before, canvas.width, canvas.height, canvas.framing);
        const sg::Frame restBefore = sg::AtRest(before);
        const std::vector<sg::Place> was = sg::Places(restBefore, {}, stage);
        const sg::Place *target = Find(was, L"target");
        const auto corners = target->Corners();
        drag::Drag d;
        d.ids = {L"target"};
        d.kind = (drag::Kind)(n % 4 % 3);
        d.from = {(corners[0].x + corners[2].x) / 2 + 30, (corners[0].y + corners[2].y) / 2 + 50};
        d.to = {d.from.x + make.Between(-400, 400), d.from.y + make.Between(-300, 300)};
        static const wchar_t *const kHandles[] = {L"n", L"s", L"w", L"e", L"nw", L"ne", L"sw", L"se"};
        static const int kCorner[][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {0, 2}, {1, 3}, {3, 1}, {2, 0}};
        const int handle = (int)(make.random() % 8);
        d.handle = kHandles[handle];
        if (d.kind == drag::Kind::Size) d.to = {d.from.x + make.Between(-15, 60), d.from.y + make.Between(-15, 60)};
        if (d.kind == drag::Kind::Turn) d.from = {target->Pivot().x + 200, target->Pivot().y + 10};
        d.keep = d.kind == drag::Kind::Size && make.Often(40);
        d.middle = make.Often(30);
        sg::Document after = before;
        CHECK(drag::Make(&after, canvas, d) == drag::Refusal::None);
        const sg::Frame restAfter = sg::AtRest(after);
        const std::vector<sg::Place> now = sg::Places(restAfter, {}, stage);
        const sg::Place *moved = Find(now, L"target");
        const auto went = moved->Corners();
        double off = 0;
        if (d.kind == drag::Kind::Move) {
            for (int i = 0; i < 4; ++i) off = std::max(off, Off(went[i], {corners[i].x + d.to.x - d.from.x, corners[i].y + d.to.y - d.from.y}));
            ++dragged;
        } else if (d.kind == drag::Kind::Turn) {
            const sg::Point pivot = moved->Pivot();
            off = Off(pivot, target->Pivot());
            // The point taken hold of is on the way from the pivot to the pointer: exactly so where turning keeps
            // lengths, and along that way where it does not.
            const sg::Point held = (moved->map * target->map.Inverse())(d.from);
            const double a = std::atan2(held.y - pivot.y, held.x - pivot.x) - std::atan2(d.to.y - pivot.y, d.to.x - pivot.x);
            if (Off(d.to, pivot) > 5 && target->placed->scaleX == target->placed->scaleY) off = std::max(off, std::abs(std::remainder(a, 2 * 3.14159265358979)) * 200);
            ++turned;
        } else {
            if (handle >= 4) {
                const int held = kCorner[handle][0], other = kCorner[handle][1];
                if (d.middle) off = Off({(went[0].x + went[2].x) / 2, (went[0].y + went[2].y) / 2}, {(corners[0].x + corners[2].x) / 2, (corners[0].y + corners[2].y) / 2});
                else off = Off(went[other], corners[other]);
                const bool least = moved->box.w < 1.5 || moved->box.h < 1.5;
                if (!d.keep && !least) off = std::max(off, Off(went[held], {corners[held].x + d.to.x - d.from.x, corners[held].y + d.to.y - d.from.y}));
            }
            if (d.keep) off = std::max(off, std::abs(moved->box.w / moved->box.h - target->box.w / target->box.h) * 10);
            ++sized;
        }
        for (size_t i = 0; i < was.size(); ++i) {
            const std::wstring &id = was[i].placed->node->id;
            if (id.compare(0, 5, L"other") != 0) continue;
            const auto a = was[i].Corners(), b = now[i].Corners();
            for (int k = 0; k < 4; ++k) off = std::max(off, Off(a[k], b[k]));
        }
        worst = std::max(worst, off);
        if (off > .2) std::printf("  scene %d, kind %d, handle %ls: %.2f px away\n  %s\n", n, (int)d.kind, d.handle.c_str(), off, text.c_str());
        CHECK(off <= .2);
    }
    std::printf("  %d moved, %d sized, %d turned; at most %.3f px away\n", dragged, sized, turned, worst);
}

TEST(DragsAreEditsOfTheirGesture) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.Open(L"") == false);
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    // A layer in a turned group, sized by what it holds, over the background.
    CHECK(page.Edit(LR"({"do":"add","kind":"group"},{"do":"set","id":"group-1","values":{"x":600,"y":200,"rotation":30}},)"
                    LR"({"do":"add","kind":"fill","color":"#FF0000","parent":"group-1"},{"do":"add","kind":"fill","color":"#00FF00","parent":"group-1"},)"
                    LR"({"do":"set","id":"fill-1","values":{"x":0,"y":0,"width":300,"height":200}},{"do":"set","id":"fill-2","values":{"x":100,"y":50,"width":100,"height":100}})"));
    const app::scenedrag::Canvas canvas{1920, 1080, {}, [](const sg::Placed &) { return sg::Size{640, 360}; }};
    const auto corner = [&](const wchar_t *id) {
        const sg::Document d = Read(page.projects.now().animation->scene.document);
        const sg::Frame f = sg::AtRest(d);
        const auto places = sg::Places(f, canvas.own, sg::StageOn(d, canvas.width, canvas.height, canvas.framing));
        return Find(places, id)->Corners()[0];
    };
    const auto send = [&](const std::wstring &text, int gesture) {
        json::Value v;
        page.projects.Gesture(gesture);
        page.why.clear();
        return json::Parse(L"[" + text + L"]", &v) && page.projects.Edit(page.library, v.Items(), &page.made, &page.why, canvas);
    };
    const std::string start = page.Now();
    const sg::Point a = corner(L"fill-2"), b = corner(L"fill-1");
    // Far out and back again: what the farther steps did to the group goes with them.
    for (int i = 1; i <= 20; ++i) CHECK(send(Format(LR"({"do":"drag","ids":["fill-2"],"from":[0.5,0.5],"to":[%.4f,%.4f]})", .5 + i * .02, .5 + i * .015), 7));
    CHECK(Off(corner(L"fill-2"), {a.x + .4 * 1920, a.y + .3 * 1080}) < .1 && Off(corner(L"fill-1"), b) < .1);
    CHECK(send(LR"({"do":"drag","ids":["fill-2"],"from":[0.5,0.5],"to":[0.5,0.51]})", 7));
    CHECK(Off(corner(L"fill-2"), {a.x, a.y + 10.8}) < .1 && page.Undo() && page.Now() == start);
    CHECK(page.Redo() && Off(corner(L"fill-2"), {a.x, a.y + 10.8}) < .1 && page.Undo());
    // What fills the stage stays, unless it is said to get a place of its own; then it is where it was.
    CHECK(!send(LR"({"do":"drag","ids":["layer-1"],"from":[0.5,0.5],"to":[0.6,0.5]})", 8) && !page.why.empty() && page.why.find(L"project.") == std::wstring::npos);
    for (const wchar_t *what : {LR"("do":"turn","id":"layer-1")", LR"("do":"size","handle":"e","id":"layer-1")"})
        CHECK(!send(Format(L"{%ls,\"from\":[0.5,0.2],\"to\":[0.6,0.5]}", what), 8) && page.Now() == start);
    const sg::Point c = corner(L"layer-1");
    CHECK(send(LR"({"do":"drag","ids":["layer-1"],"from":[0.5,0.5],"to":[0.6,0.5],"free":true})", 9) && Off(corner(L"layer-1"), {c.x + 192, c.y}) < .1);
    CHECK(send(LR"({"do":"drag","ids":["layer-1"],"from":[0.5,0.5],"to":[0.5,0.5]})", 10) && page.Undo() && page.Now() == start);
    // Two at once, one of them in the other, go once.
    CHECK(send(LR"({"do":"drag","ids":["fill-2","group-1"],"from":[0.1,0.1],"to":[0.2,0.1]})", 11) && Off(corner(L"fill-2"), {a.x + 192, a.y}) < .1 && page.Undo());
    // Nothing there, nowhere to go.
    CHECK(!send(LR"({"do":"drag","ids":["fill-9"],"from":[0,0],"to":[1,1]})", 12) && !send(LR"({"do":"drag","ids":["fill-2"],"from":[0,0]})", 12) && page.Now() == start);
    // By steps of fifteen degrees.
    CHECK(send(LR"({"do":"turn","id":"fill-1","from":[0.9,0.5],"to":[0.5,0.93],"step":15})", 13));
    const sg::Document d = Read(page.projects.now().animation->scene.document);
    double rotation = 0;
    for (const sg::Node &n : d.nodes)
        for (const sg::Node &in : n.children)
            if (in.id == L"fill-1") rotation = _wtof(in.Find(L"rotation")->c_str());
    CHECK(rotation != 0 && std::remainder(rotation, 15) == 0);
}

// A place, size and turn typed in are those of a drag that came to them: the same file.
TEST(TypedPlacesAreDrags) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    CHECK(page.Edit(LR"({"do":"add","kind":"group"},{"do":"set","id":"group-1","values":{"x":600,"y":200,"rotation":30}},)"
                    LR"({"do":"add","kind":"fill","color":"#FF0000","parent":"group-1"},{"do":"add","kind":"fill","color":"#00FF00","parent":"group-1"},)"
                    LR"({"do":"set","id":"fill-1","values":{"x":0,"y":0,"width":300,"height":200}},{"do":"set","id":"fill-2","values":{"x":100,"y":50,"width":100,"height":100}})"));
    const app::scenedrag::Canvas canvas{1920, 1080, {}, [](const sg::Placed &) { return sg::Size{640, 360}; }};
    int gesture = 40;
    const auto send = [&](const std::wstring &text) {
        json::Value v;
        page.projects.Gesture(++gesture);
        return json::Parse(L"[" + text + L"]", &v) && page.projects.Edit(page.library, v.Items(), &page.made, &page.why, canvas);
    };
    const std::string start = page.Now();
    for (const wchar_t *drag : {LR"({"do":"drag","ids":["fill-2"],"from":[0.5,0.5],"to":[0.9,0.8]})", LR"({"do":"drag","ids":["fill-1"],"from":[0.5,0.5],"to":[0.3,0.4]})",
                                LR"({"do":"size","id":"fill-2","handle":"se","from":[0.5,0.5],"to":[0.6,0.7]})", LR"({"do":"size","id":"fill-2","handle":"nw","from":[0.5,0.5],"to":[0.2,0.3]})",
                                LR"({"do":"turn","id":"fill-2","from":[0.9,0.5],"to":[0.5,0.93],"step":15})"}) {
        CHECK(send(drag));
        const std::string dragged = page.Now();
        const sg::Document d = Read(page.projects.now().animation->scene.document);
        const std::wstring id = std::wstring(drag).find(L"fill-1") != std::wstring::npos ? L"fill-1" : L"fill-2";
        std::wstring values;
        for (const sg::Node &n : d.nodes)
            for (const sg::Node &in : n.children)
                if (in.id == id)
                    for (const wchar_t *name : {L"x", L"y", L"width", L"height", L"rotation"})
                        if (const std::wstring *v = in.Find(name)) values += (values.empty() ? L"\"" : L",\"") + std::wstring(name) + L"\":" + *v;
        CHECK(page.Undo() && page.Now() == start && send(L"{\"do\":\"set\",\"id\":\"" + id + L"\",\"values\":{" + values + L"}}"));
        if (page.Now() != dragged) std::printf("  %ls\n%s\n%s\n", drag, dragged.c_str(), page.Now().c_str());
        CHECK(page.Now() == dragged && page.Undo() && page.Now() == start);
    }
}

// Layers put into groups and taken out of them by the list stay where they are on the picture, and so does all else.
TEST(LayersStayWhereTheyAreWhenTheyChangeGroups) {
    const sg::OwnSize own = [](const sg::Placed &) { return sg::Size{640, 360}; };
    const drag::Canvas canvas{1920, 1080, {}, own};
    const auto corners = [&](const edit::MomentRef &m) {
        const sg::Document d = Read(m->scene.document);
        const sg::Frame f = sg::AtRest(d);
        std::map<std::wstring, std::array<sg::Point, 4>> out;
        for (const sg::Place &p : sg::Places(f, own, sg::StageOn(d, canvas.width, canvas.height, canvas.framing)))
            if (p.placed->node->kind != sg::NodeKind::Group) out[p.placed->node->id] = p.Corners();
        return out;
    };
    const auto off = [](const auto &a, const auto &b) {
        double most = a.size() == b.size() ? 0 : 1e9;
        for (const auto &[id, q] : a)
            for (int i = 0; i < 4 && b.count(id); ++i) most = std::max(most, Off(q[i], b.at(id)[i]));
        return most;
    };
    const auto apply = [&](const edit::MomentRef &m, const std::wstring &text) {
        json::Value v;
        CHECK(json::Parse(text, &v));
        return edit::Apply(*m, v, {nullptr, nullptr, canvas});
    };
    // A picture that fills the stage, a layer of each kind, and groups: one turned and scaled, with a size of its own
    // or without, one in it, and an empty one.
    const auto scene = [](const std::string &group, const std::string &inner) {
        return "<scene format=\"2\" name=\"t\" width=\"1920\" height=\"1080\"><assets><image id=\"image-1\" file=\"pictures/image-1.png\"/></assets>"
               "<layer id=\"layer-1\" source=\"image-1\" full=\"true\"/>"
               "<layer id=\"layer-2\" source=\"image-1\" x=\"300\" y=\"200\" rotation=\"15\" scale=\"0.5\" anchor=\"center\"/>"
               "<fill id=\"fill-1\" color=\"#FF0000\" x=\"900\" y=\"500\" width=\"200\" height=\"120\" pivot=\"0 1\" rotation=\"-40\"/>"
               "<particles id=\"particles-1\" preset=\"snow\"/>"
               "<group id=\"group-1\" " + group + "><fill id=\"fill-2\" x=\"40\" y=\"30\" width=\"300\" height=\"200\"/>"
               "<fill id=\"fill-3\" x=\"400\" y=\"260\" width=\"150\" height=\"150\" rotation=\"20\"/>"
               "<group id=\"group-2\" " + inner + "><fill id=\"fill-4\" x=\"10\" y=\"10\" width=\"80\" height=\"60\"/><fill id=\"fill-5\" x=\"90\" y=\"70\" width=\"50\" height=\"40\"/></group></group>"
               "<group id=\"group-3\" x=\"1200\" y=\"100\" rotation=\"30\"/></scene>";
    };
    int moved = 0, refused = 0;
    double worst = 0;
    std::mt19937 random(7);
    for (const auto &[group, inner] : {std::pair("x=\"500\" y=\"300\" rotation=\"25\" scale=\"1.4\"", "x=\"200\" y=\"60\" rotation=\"-10\""),
                                       std::pair("x=\"700\" y=\"200\" width=\"1100\" height=\"820\" rotation=\"-70\" anchor=\"center\"", "x=\"260\" y=\"300\" scale=\"2\""),
                                       std::pair("x=\"100\" y=\"100\" width=\"900\"", "x=\"0\" y=\"400\" height=\"300\" pivot=\"0 0\" rotation=\"45\"")}) {
        auto start = std::make_shared<edit::Moment>();
        start->scene.document = sg::Write(Read(scene(group, inner)));
        start->scene.pixels[L"image-1"] = std::wstring(64, L'a');
        const wchar_t *const ids[] = {L"layer-2", L"fill-1", L"particles-1", L"fill-2", L"fill-3", L"fill-4", L"fill-5", L"group-2", L"group-3", L"group-1"}, *const into[] = {L"", L"group-1", L"group-2", L"group-3"};
        edit::MomentRef m = start;
        for (int i = 0; i < 160; ++i) {
            const std::wstring id = ids[random() % 10], parent = into[random() % 4];
            const auto before = corners(m);
            const edit::Result r = apply(m, L"{\"do\":\"move\",\"ids\":[\"" + id + L"\"],\"parent\":\"" + parent + Format(L"\",\"at\":%d}", (int)(random() % 3) - 1));
            if (!r) {
                ++refused;
                CHECK(!r.why.empty() && r.why.find(L"project.") == std::wstring::npos);
                continue;
            }
            const double by = off(before, corners(r.moment));
            worst = std::max(worst, by);
            if (by > 0.5) {
                std::printf("  %ls into '%ls': %.2f px away\n%s\n%s\n", id.c_str(), parent.c_str(), by, m->scene.document.c_str(), r.moment->scene.document.c_str());
                CHECK(false);
                return;
            }
            ++moved;
            // From the start again now and then, as what is rounded each time adds up.
            m = i % 8 == 7 ? edit::MomentRef(start) : r.moment;
        }
    }
    std::printf("  %d moved, %d refused; at most %.3f px away\n", moved, refused, worst);
    CHECK(moved > 200 && worst < 0.5);
}

// Whatever groups, turns and scales the layer is under, what is cut out of it lies where it lay, just over it.
TEST(CutOutLayersLieWhereTheyLay) {
    double worst = 0;
    int full = 0;
    for (int n = 0; n < 300; ++n) {
        Maker make(90000u + n);
        std::string text = make.Scene(n % 3 == 0, n % 9 == 4);
        text.insert(text.find('>') + 1, "<assets><image id=\"image-1\" file=\"pictures/a.png\"/></assets>");
        const size_t at = text.find("<fill id=\"target\""), close = text.find("</fill>", at);
        text.replace(close, 7, "</layer>");
        text.replace(at, 17, "<layer id=\"target\" source=\"image-1\"");
        if (const size_t color = text.find(" color=\"#FFFFFF\"", at); color != std::string::npos) text.erase(color, 16);
        if (n % 5 == 0) {
            // One that fills its group, or the stage, as the picture a project begins with does.
            const size_t from = text.find(" x=", at), to = text.find(" height=", at);
            text.replace(from, text.find('"', to + 9) + 1 - from, n % 2 ? " full=\"true\"" : " full=\"true\" fit=\"contain\"");
            ++full;
        }
        app::project::Animation a;
        a.scene.document = text;
        a.scene.pixels[L"image-1"] = L"aa";
        const sg::OwnSize own = [](const sg::Placed &p) { return p.source == L"image-1" ? sg::Size{400, 300} : sg::Size{}; };
        const drag::Canvas canvas{1920, (double)(800 + make.random() % 600), make.Framing(), own};
        const sg::Document before = Read(text);
        // Every other one goes on past the picture's sides.
        const bool beyond = n % 2 == 1;
        edit::CutPart cut{L"target", L"bb", L"cc", beyond ? RECT{-20, 60, 220, 315} : RECT{40, 60, 220, 270}, 400, 300};
        const edit::Result r = edit::CutOut(a, cut, canvas);
        CHECK(r && r.made == std::vector<std::wstring>{L"cut-1"});
        if (!r) {
            std::printf("  %d: %s\n  %s\n", n, ToUtf8(r.why).c_str(), text.c_str());
            continue;
        }
        const sg::Document after = Read(r.moment->scene.document);
        const sg::Stage stage = sg::StageOn(before, canvas.width, canvas.height, canvas.framing);
        const sg::Frame was = sg::AtRest(before), now = sg::AtRest(after);
        const sg::OwnSize sizes = [beyond](const sg::Placed &p) { return p.source == L"image-1" ? sg::Size{400, 300} : p.source == L"image-2" ? (beyond ? sg::Size{240, 255} : sg::Size{180, 210}) : sg::Size{}; };
        const std::vector<sg::Place> places = sg::Places(was, own, stage), there = sg::Places(now, sizes, stage);
        const sg::Place *target = Find(places, L"target"), *front = Find(there, L"cut-1");
        CHECK(target && front && there.size() == places.size() + 1);
        if (!target || !front) continue;
        double off = 0;
        const auto corners = front->Corners();
        const double left = beyond ? -.05 : .1, bottom = beyond ? 1.05 : .9;
        const double part[4][2] = {{left, .2}, {.55, .2}, {.55, bottom}, {left, bottom}};
        for (int i = 0; i < 4; ++i) off = std::max(off, Off(corners[i], target->map({part[i][0] * target->box.w, part[i][1] * target->box.h})));
        for (const sg::Place &p : places) {
            // A group may be larger for it.
            if (p.placed->node->kind == sg::NodeKind::Group) continue;
            const auto b = p.Corners(), c = Find(there, p.placed->node->id)->Corners();
            for (int i = 0; i < 4; ++i) off = std::max(off, Off(b[i], c[i]));
        }
        worst = std::max(worst, off);
        if (off > .2) std::printf("  scene %d: %.2f px away\n  %s\n  %s\n", n, off, text.c_str(), r.moment->scene.document.c_str());
        CHECK(off <= .2);
        // Just over the one it is from.
        for (size_t i = 0; i + 1 < there.size(); ++i)
            if (there[i].placed->node->id == L"target") CHECK(there[i + 1].placed->node->id == L"cut-1");
    }
    std::printf("  300 cut out, %d of what fills its group; at most %.3f px away\n", full, worst);
}

TEST(StrokesAreOneStepAndEndWhenAnythingElseIsDone) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate() && page.Edit(LR"({"do":"maskAdd","id":"layer-1","width":64,"height":32,"fill":0})"));
    const std::string start = page.Now();
    const auto mask = [&] { return page.projects.folder()->Get(page.projects.now().animation->scene.pixels.at(L"mask-1")); };
    std::wstring on, why;
    const auto paint = [&](RECT r, uint8_t v, int gesture, const wchar_t *id = L"layer-1") {
        page.projects.Gesture(gesture);
        const auto pixels = page.projects.BeginStroke(page.library, {id}, 0, 0, false, &on, &why);
        for (LONG y = r.top; pixels && y < r.bottom; ++y) std::fill_n(&pixels->bytes[(size_t)y * pixels->width + r.left], r.right - r.left, v);
        return pixels != nullptr;
    };
    CHECK(paint({0, 8, 60, 16}, 200, 5) && on == L"mask-1");
    CHECK(page.Now() == start && mask()->bytes[8 * 64] == 0);
    CHECK(page.projects.EndStroke() && mask()->bytes[8 * 64 + 59] == 200 && mask()->bytes[8 * 64 + 60] == 0 && mask()->bytes[16 * 64] == 0);
    CHECK(page.Undo() && page.Now() == start && page.Redo() && page.Undo());
    // Given up, it is as if it had not been.
    CHECK(paint({0, 0, 8, 8}, 100, 9) && page.projects.Cancel(page.library, 9) && page.Now() == start && mask()->bytes[0] == 0);
    CHECK(page.Redo() && mask()->bytes[8 * 64] == 200 && page.Undo() && page.Now() == start);
    // Another edit while one lasts comes after it.
    CHECK(paint({0, 0, 8, 8}, 100, 6) && page.Edit(LR"({"do":"add","kind":"fill"})") && mask()->bytes[0] == 100);
    CHECK(page.Undo() && mask()->bytes[0] == 100 && page.Undo() && page.Now() == start);
    CHECK(paint({0, 0, 8, 8}, 100, 7) && page.Clock(L"9") && page.Undo() && mask()->bytes[0] == 100 && page.Undo() && page.Now() == start);
    CHECK(!paint({0, 0, 8, 8}, 1, 8, L"image-1") && !paint({0, 0, 8, 8}, 1, 8, L"layer-9") && !why.empty() && page.Now() == start);
}

// A project whose files say that its pictures take more than they may opens and can be made smaller, and is not drawn:
// none of them is read, whatever they say.
TEST(LiveStageLeavesASceneThatIsTooMuch) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    for (const wchar_t *edit : {LR"({"do":"add","kind":"fill","color":"#FF0000"},{"do":"maskAdd","id":"fill-1","width":64,"height":36,"fill":0})",
                             LR"({"do":"add","kind":"fill","color":"#FF0000"},{"do":"maskAdd","id":"fill-2","width":65,"height":36,"fill":0})",
                             LR"({"do":"add","kind":"fill","color":"#FF0000"},{"do":"maskAdd","id":"fill-3","width":66,"height":36,"fill":0})"})
        CHECK(page.Edit(edit));
    CHECK(!page.projects.TooMuch());
    const std::wstring dir = page.projects.folder()->dir();
    const std::map<std::wstring, std::wstring> named = page.projects.now().animation->scene.pixels;
    CHECK(named.size() == 4);
    page.Close();
    for (const auto &[asset, name] : named) {
        WIN32_FIND_DATAW found{};
        const HANDLE h = FindFirstFileW((dir + L"\\pixels\\" + name + L"*").c_str(), &found);
        CHECK(h != INVALID_HANDLE_VALUE);
        FindClose(h);
        const std::wstring path = dir + L"\\pixels\\" + found.cFileName;
        std::vector<uint8_t> bytes;
        CHECK(secure::ReadFileBytes(path, &bytes, 1 << 26) && bytes.size() > 24);
        const uint32_t huge[] = {0, 8192, 8192};
        std::copy_n((const uint8_t *)huge, sizeof(huge), bytes.begin() + 8);
        CHECK(scratch::WriteFileBytes(path, bytes.data(), bytes.size()));
    }
    CHECK(page.Open(dir) && page.projects.TooMuch());
    app::LiveStage stage;
    int read = 0;
    const sd::Source pixels = [&](const std::wstring &) -> sd::PixelsRef { return ++read, nullptr; };
    bool fresh = false, own = false;
    for (int i = 0; i < 3; ++i) {
        stage.Show(app::project::SceneOf(page.projects.now().animation), pixels, page.projects.TooMuch());
        CHECK(!stage.Frame(320, 180, {}, false, RenderQuality::High, &fresh) && !stage.Running());
    }
    CHECK(!stage.Problem(&own).empty() && own && read == 0 && stage.TooMuch());
    CHECK(page.Edit(LR"({"do":"remove","ids":["fill-3"]})") && !page.projects.TooMuch());
    stage.Show(app::project::SceneOf(page.projects.now().animation), pixels, page.projects.TooMuch());
    CHECK(stage.Problem(&own).empty() && !stage.TooMuch());
}

// Frames asked of the stage for `ms`, or until `done`: whether it was.
static bool Ask(app::LiveStage *stage, const sd::StateRef &scene, const sd::Source &pixels, ULONGLONG ms, const std::function<bool(const plugin::Layers *)> &done) {
    for (const ULONGLONG end = GetTickCount64() + ms; GetTickCount64() < end; Sleep(5)) {
        bool fresh = false;
        stage->Show(scene, pixels);
        if (done(stage->Frame(320, 180, {}, false, RenderQuality::High, &fresh).get())) return true;
    }
    return false;
}

// A scene there is not the memory to read is tried again, each time after longer; one that no renderer takes, never.
TEST(LiveStageTriesAgainOnlyWhatMayBeDrawnLater) {
    ComPtr<ID3D11Device> device;
    if (!scene::Device(&device, nullptr)) return;
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    const sd::StateRef scene = app::project::SceneOf(page.projects.now().animation);
    bool own = false;
    {
        app::LiveStage stage;
        std::atomic<int> read = 0;
        const sd::Source none = [&](const std::wstring &) -> sd::PixelsRef { ++read; throw std::bad_alloc(); };
        const ULONGLONG from = GetTickCount64();
        CHECK(Ask(&stage, scene, none, 40000, [&](const auto *) { return !stage.Problem(&own).empty(); }));
        CHECK(!own && read == 2 && GetTickCount64() - from >= 1000);
        CHECK(!Ask(&stage, scene, none, 1500, [&](const auto *) { return read > 2; }) && !stage.Running());
    }
    app::LiveStage stage;
    std::atomic<int> read = 0;
    // The pixels of a picture that are a mask's.
    const sd::Source wrong = [&](const std::wstring &) -> sd::PixelsRef {
        ++read;
        auto p = std::make_shared<sd::Pixels>();
        p->width = p->height = 1;
        p->format = sd::Format::Mask;
        p->bytes = {255};
        return p;
    };
    CHECK(Ask(&stage, scene, wrong, 40000, [&](const auto *) { return !stage.Problem(&own).empty(); }) && own && read == 1);
    CHECK(!Ask(&stage, scene, wrong, 2000, [&](const auto *) { return read > 1; }) && !stage.Running());
}

// A picture that cannot be read just then, as while another program holds its file, is shown once it can be: when the
// renderer is made, and by the one there is.
TEST(LiveStageShowsAPictureOnceItCanBeRead) {
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC card{};
    if (!scene::Device(&device, nullptr) || FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&card)) ||
        (card.VendorId == 0x1414 && card.DeviceId == 0x8c)) {
        std::printf("  skipped: no hardware adapter for the sandboxed renderer\n");
        return;
    }
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    app::LiveStage stage;
    std::atomic<int> misses = 1;
    const sd::Source pixels = [&](const std::wstring &name) -> sd::PixelsRef { return misses > 0 && misses-- > 0 ? nullptr : page.projects.folder()->Get(name); };
    const auto drawn = [](const plugin::Layers *f) { return f && f->current; };
    CHECK(Ask(&stage, app::project::SceneOf(page.projects.now().animation), pixels, 40000, drawn) && misses == 0);
    bool own = false;
    CHECK(stage.Problem(&own).empty());
    const DWORD pid = stage.ProcessId();
    CHECK(page.Edit(LR"({"do":"add","kind":"fill","color":"#FF0000"},{"do":"maskAdd","id":"fill-1","width":64,"height":36,"fill":255})"));
    misses = 1;
    const sd::StateRef scene = app::project::SceneOf(page.projects.now().animation);
    // Until then no frame passes for one of the scene as it is.
    const ULONGLONG from = GetTickCount64();
    CHECK(Ask(&stage, scene, pixels, 40000, drawn) && misses == 0 && GetTickCount64() - from >= 1000);
    CHECK(stage.Under(.5, .5) == (std::vector<std::wstring>{L"fill-1", L"layer-1"}) && stage.ProcessId() == pid && stage.Problem(&own).empty());
}

// The stage itself, in the sandbox: an edit, a stroke, undo; another size; a renderer that ends.
TEST(LiveStageShowsWhatIsEdited) {
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC card{};
    if (!scene::Device(&device, nullptr) || FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&card)) ||
        (card.VendorId == 0x1414 && card.DeviceId == 0x8c)) {
        std::printf("  skipped: no hardware adapter for the sandboxed renderer\n");
        return;
    }
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate() && page.Edit(LR"({"do":"add","kind":"fill","color":"#FF0000"},{"do":"maskAdd","id":"fill-1","width":64,"height":36,"fill":0})"));
    app::LiveStage stage;
    const sd::Source pixels = [&](const std::wstring &name) { return page.projects.folder()->Get(name); };
    const auto show = [&] { stage.Show(app::project::SceneOf(page.projects.now().animation), pixels); };
    int width = 320, height = 180;
    // Blue, green and red in the middle of the first frame that shows everything there is.
    const auto middle = [&] {
        bool fresh = false;
        for (const ULONGLONG end = GetTickCount64() + 40000; GetTickCount64() < end; Sleep(1)) {
            const std::shared_ptr<const plugin::Layers> f = stage.Frame(width, height, {}, false, RenderQuality::High, &fresh);
            if (!f || !fresh || !f->current || f->width != width) continue;
            const uint8_t *at = &f->back[((size_t)(height / 2) * width + width / 2) * 4];
            return std::array<int, 3>{at[0], at[1], at[2]};
        }
        return std::array<int, 3>{-1, -1, -1};
    };
    const std::array<int, 3> red{0, 0, 255};
    show();
    const auto picture = middle();
    // A frame still being read, on another thread, stays as it is while newer ones come.
    bool fresh = false;
    const std::shared_ptr<const plugin::Layers> held = stage.Frame(width, height, {}, false, RenderQuality::High, &fresh);
    const std::vector<uint8_t> was = held ? held->back : std::vector<uint8_t>();
    CHECK(picture[0] >= 0 && picture != red && stage.Under(.5, .5) == std::vector<std::wstring>{L"layer-1"});
    json::Value places;
    CHECK(json::Parse(stage.Places(), &places) && places[L"fill-1"][L"now"].size() == 8 && places[L"layer-1"][L"rest"][(size_t)4].Num() == 1);
    // A stroke is seen while it lasts, through an end of the renderer too, and stays when it is over.
    const RECT all{0, 0, 64, 36};
    page.projects.Gesture(3);
    std::wstring mask, why;
    const auto painted = page.projects.BeginStroke(page.library, {L"fill-1"}, 0, 0, false, &mask, &why);
    CHECK(painted && mask == L"mask-1");
    std::fill(painted->bytes.begin(), painted->bytes.end(), (uint8_t)255);
    stage.Paint(L"mask-1", painted, all);
    CHECK(middle() == red);
    CHECK(!was.empty() && held->back == was);
    if (const HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, stage.ProcessId())) {
        TerminateProcess(process, 1);
        CloseHandle(process);
    }
    CHECK(middle() == red);
    bool own = false;
    CHECK(stage.Problem(&own).empty());
    CHECK(page.projects.EndStroke());
    show();
    CHECK(middle() == red && stage.Under(.5, .5) == (std::vector<std::wstring>{L"fill-1", L"layer-1"}));
    width = 640;
    height = 360;
    CHECK(middle() == red);
    CHECK(page.Undo());
    show();
    CHECK(middle() != red && stage.Under(.5, .5) == std::vector<std::wstring>{L"layer-1"});
    // An input held: the frame is drawn with it in place of the day it is, and the day's own again when it is let go.
    CHECK(page.Edit(LR"({"do":"add","kind":"fill","color":"#FF0000"},{"do":"keySet","id":"fill-2","property":"opacity","at":0,"value":0,"ease":"linear"},)"
                    LR"({"do":"clipAdd","values":{"by":"clock.day"}},{"do":"trackClip","id":"fill-2","property":"opacity","clip":"clip-1"},{"do":"keySet","id":"fill-2","property":"opacity","at":1,"value":1,"ease":"linear"})"));
    show();
    const auto day = middle();
    // The first frame that says it is the one asked for, as the page waits for, drawn now or before.
    const auto said = [&] {
        bool fresh = false;
        for (const ULONGLONG end = GetTickCount64() + 40000; GetTickCount64() < end; Sleep(1)) {
            const std::shared_ptr<const plugin::Layers> f = stage.Frame(width, height, {}, false, RenderQuality::High, &fresh);
            if (!f || !f->current) continue;
            const uint8_t *at = &f->back[((size_t)(height / 2) * width + width / 2) * 4];
            return std::array<int, 3>{at[0], at[1], at[2]};
        }
        return std::array<int, 3>{-1, -1, -1};
    };
    stage.Hold({{L"clock.day", 1}});
    CHECK(said() == red && day != red);
    stage.Hold({{L"clock.day", 0.5}});
    const auto half = said();
    CHECK(half != red && half != day);
    // Said of the frame that was drawn with it, beside what is not known and what there is none of.
    CHECK(stage.InputDrawn(L"clock.day", 0) == 0.5 && !stage.InputDrawn(L"battery.level", 0) && !stage.InputDrawn(L"$none", 0));
    stage.Hold({{L"clock.day", 0.5}, {L"audio.bass", 0.25}});
    CHECK(said() == half && stage.InputDrawn(L"audio.bass", 0) == 0.25 && stage.InputDrawn(L"audio.bass", 0.5) == 0.25 && stage.InputDrawn(L"audio.level", 1) == 0.0);
    stage.Hold({});
    CHECK(said() == day);
}

// The colours of a picture that particles wear are not weighted by its alpha: where it is half there, white on
// white is white.
TEST(WornPicturesHaveNoRim) {
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC card{};
    if (!scene::Device(&device, nullptr) || FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&card)) ||
        (card.VendorId == 0x1414 && card.DeviceId == 0x8c)) {
        std::printf("  skipped: no hardware adapter for the sandboxed renderer\n");
        return;
    }
    const projectbox::Box box;
    projectbox::Page page;
    // Sixteen pixels square, white, fading out to the edge.
    std::vector<uint8_t> bytes;
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            const double r = std::hypot(x - 7.5, y - 7.5) / 8;
            bytes.insert(bytes.end(), {255, 255, 255, (uint8_t)(255 * std::clamp(1 - r, 0.0, 1.0))});
        }
    DWORD size = 0;
    CryptBinaryToStringW(bytes.data(), (DWORD)bytes.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &size);
    std::wstring text(size, 0);
    CryptBinaryToStringW(bytes.data(), (DWORD)bytes.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, text.data(), &size);
    text.resize(size);
    CHECK(page.New(box.file, L"Harbour") && page.Animate() &&
          page.Edit(LR"({"do":"add","kind":"fill","color":"#FFFFFF"},{"do":"add","kind":"particles","preset":"snow"},)"
                    LR"({"do":"set","id":"particles-1","values":{"size":60,"color":"#FFFFFF","opacity":1,"rate":80}},{"do":"wear","id":"particles-1","width":16,"height":16,"bytes":")" + text + L"\"}"));
    app::LiveStage stage;
    // The least and the most of the green there is in the frame that shows everything. The scene does not run
    // here, so the stage draws one such frame for each change, and none after it.
    const auto range = [&] {
        stage.Show(app::project::SceneOf(page.projects.now().animation), [&](const std::wstring &name) { return page.projects.folder()->Get(name); });
        bool fresh = false;
        for (const ULONGLONG end = GetTickCount64() + 40000; GetTickCount64() < end; Sleep(1)) {
            const std::shared_ptr<const plugin::Layers> f = stage.Frame(320, 180, {}, false, RenderQuality::High, &fresh);
            if (!f || !fresh || !f->current || f->width != 320) continue;
            int least = 255, most = 0;
            for (size_t i = 0; i < 320 * 180; ++i) least = std::min<int>(least, f->back[i * 4 + 1]), most = std::max<int>(most, f->back[i * 4 + 1]);
            return std::pair(least, most);
        }
        return std::pair(255, 0);
    };
    const auto white = range();
    CHECK(page.Edit(LR"({"do":"set","id":"fill-1","values":{"color":"#000000"}})"));
    const auto black = range();
    std::printf("  over white %d..%d, over black %d..%d\n", white.first, white.second, black.first, black.second);
    CHECK(white.first >= 253 && white.second == 255 && black.first == 0 && black.second > 150);
}
