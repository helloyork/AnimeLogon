// Layers attached to a bone of another layer, or to its mesh: what the format takes and refuses, where they are (scenestage.h),
// what the renderer scene.exe runs draws of them, here on WARP, and how the edits of a project's scene keep them.
#include "check.h"
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include "animelogon/rig.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenehost.h"
#include "animelogon/scenestage.h"
#include "animelogon/text.h"
#include "renderer.h"
#include "sceneedit.h"
#include "texencode.h"
using namespace animelogon;
using Microsoft::WRL::ComPtr;
namespace sg = animelogon::scenegraph;
namespace sd = animelogon::scenedraft;
namespace edit = app::sceneedit;
namespace {

constexpr int kSide = 200;
constexpr double kDegrees = 180 / 3.14159265358979323846;

// A face of slopes and waves that fills its box: any part of it out of place shows.
uint32_t Face(double x, double y) {
    const auto wave = [](double v) { return 0.5 + 0.5 * std::sin(v); };
    const int r = (int)std::lround(40 + 190 * wave(x / 9) * wave(y / 13)), g = (int)std::lround(30 + x * 0.6 + 60 * wave((x + y) / 17)),
              b = (int)std::lround(220 - y * 0.8);
    return 0xFF000000u | (uint32_t)std::clamp(r, 0, 255) << 16 | (uint32_t)std::clamp(g, 0, 255) << 8 | (uint32_t)std::clamp(b, 0, 255);
}
std::vector<uint8_t> FacePixels(int left, int top, int width, int height) {
    std::vector<uint8_t> bgra((size_t)width * height * 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const uint32_t c = Face(left + x + 0.5, top + y + 0.5);
            memcpy(&bgra[((size_t)y * width + x) * 4], &c, 4);
        }
    return bgra;
}
// A body with a head on it, and a lock of hair that hangs from the head.
std::shared_ptr<const rig::Rig> FaceRig() {
    static const std::shared_ptr<const rig::Rig> rig = [] {
        const sd::Pixels p{sd::Format::Color, kSide, kSide, FacePixels(0, 0, kSide, kSide)};
        const std::vector<rig::Bone> bones{{L"body", -1, .5, .95, .5, .6, true}, {L"head", 0, .5, .6, .5, .2, true}, {L"hair", 1, .8, .2, .85, .7}};
        rig::MeshOptions options;
        options.spacing = 1.0 / 24;
        rig::Mesh mesh;
        auto r = std::make_shared<rig::Rig>();
        std::wstring why;
        CHECK(rig::BuildMesh(p, nullptr, &bones, options, &mesh, &why) && rig::Bind(mesh, bones, r.get(), &why));
        // "smile" moves what is at the middle down by a twentieth.
        rig::Shape smile{L"smile", {}};
        for (size_t v = 0; v < r->mesh.vertices.size(); ++v) {
            const rig::Place at = rig::RestPlace(r->mesh, r->mesh.vertices[v]);
            const double part = std::clamp(1 - std::hypot(at.x - .5, at.y - .5) / .3, 0.0, 1.0);
            if (const int by = (int)std::lround(part * .05 * rig::kUnits)) smile.moves.push_back({(uint16_t)v, 0, (int16_t)by});
        }
        r->shapes = {smile};
        return r;
    }();
    return rig;
}

const std::string kAssets =
    "<image id=\"face\" file=\"face.tex\"/><image id=\"part\" file=\"part.tex\"/><image id=\"sheet\" file=\"sheet.tex\"/><mask id=\"half\" file=\"half.tex\"/>"
    "<rig id=\"bones\" file=\"rigs/face.rig\"/>";
std::string Scene(const std::string &body, int w = 400, int h = 300) {
    return "<scene format=\"3\" name=\"t\" width=\"" + std::to_string(w) + "\" height=\"" + std::to_string(h) + "\"><assets>" + kAssets + "</assets>" + body + "</scene>";
}
// The face, `at` being its attributes and `inside` what moves it.
std::string Host(const std::string &inside, const std::string &at = " x=\"100\" y=\"50\"", const std::string &id = "f") {
    return "<layer id=\"" + id + "\" source=\"face\" rig=\"bones\"" + at + ">" + inside + "</layer>";
}
const std::string kBack = "<fill id=\"back\" color=\"#204028\"/>";
// As a project would have it: the head leant over, the chest grown, the hair swaying.
const std::string kMoved = "<bone id=\"head\" rotation=\"12\"/><bone id=\"body\" scale-x=\"1.06\" rotation=\"-4\"/><bone id=\"hair\"><sway strength=\"25\" period=\"4\"/></bone>";

bool Parses(const std::string &text, sg::Document *d = nullptr, std::wstring *why = nullptr) {
    sg::Document own;
    std::wstring reason;
    const bool ok = sg::Parse(text, sg::Mode::Package, d ? d : &own, &reason);
    if (why) *why = reason;
    return ok;
}
sg::Size Own(const sg::Placed &p) { return p.source == L"part" ? sg::Size{60, 40} : p.source == L"sheet" ? sg::Size{300, 300} : sg::Size{kSide, kSide}; }
std::shared_ptr<const rig::Edges> Whole(const sg::Placed &) {
    static const auto all = std::make_shared<const rig::Edges>(rig::EdgesOf([](double, double) { return 1.0; }, kSide, kSide));
    return all;
}
// Every layer, by id, at a time, or at rest for a time below 0.
std::map<std::wstring, sg::Place> Where(const sg::Document &d, double time, sg::Frame *frame, const sg::Reaches &reaches = {}) {
    const sg::Stage stage = sg::StageOn(d, d.width, d.height, {});
    const sg::Attachments attachments(sg::Rigs{{L"bones", FaceRig()}}, reaches);
    sg::Inputs in;
    in.time = time;
    *frame = time < 0 ? sg::RestOn(d, {}, attachments, Own, stage) : sg::FrameOn(d, {}, in, attachments, Own, stage, true);
    std::map<std::wstring, sg::Place> out;
    for (const sg::Place &p : sg::Places(*frame, Own, stage)) out[p.placed->node->id] = p;
    return out;
}
double Apart(const sg::Place &a, const sg::Place &b) {
    const auto p = a.Corners(), q = b.Corners();
    double most = 0;
    for (int i = 0; i < 4; ++i) most = std::max(most, std::hypot(p[i].x - q[i].x, p[i].y - q[i].y));
    return most;
}
double Apart(sg::Point a, sg::Point b) { return std::hypot(a.x - b.x, a.y - b.y); }
double Angle(const sg::Place &p) {
    const sg::Point a = p.map.Step({1, 0});
    return std::atan2(a.y, a.x) * kDegrees;
}
std::string N(double v) { return ToUtf8(Format(L"%.9f", v)); }

struct Shot {
    int width = 0, height = 0;
    std::vector<uint8_t> bgra;
};
// The most any colour differs within a part of two pictures, and how many pixels differ by more than `than`.
int Furthest(const Shot &a, const Shot &b, int than = 0, int *more = nullptr, RECT in = {0, 0, 1 << 20, 1 << 20}) {
    if (more) *more = 1 << 20;
    if (a.bgra.size() != b.bgra.size() || a.bgra.empty()) return 999;
    int most = 0, n = 0;
    for (int y = std::max<int>(0, in.top); y < std::min<int>(a.height, in.bottom); ++y)
        for (int x = std::max<int>(0, in.left); x < std::min<int>(a.width, in.right); ++x) {
            int here = 0;
            for (int c = 0; c < 3; ++c) {
                const size_t i = ((size_t)y * a.width + x) * 4 + c;
                here = std::max(here, std::abs(a.bgra[i] - b.bgra[i]));
            }
            most = std::max(most, here);
            n += here > than;
        }
    if (more) *more = n;
    return most;
}
struct Drawing {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    scene::Files files;
    Drawing() {
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
        Put(L"face.tex", 0, 0, kSide, kSide);
        Put(L"part.tex", 70, 60, 60, 40);
        Put(L"sheet.tex", -50, -50, 300, 300);
        std::vector<uint8_t> white((size_t)kSide * kSide * 4, 255), tex;
        for (int i = 0; i < kSide * kSide; ++i)
            if (i % kSide < kSide / 2) memset(&white[(size_t)i * 4], 0, 3);
        std::wstring why;
        CHECK(scene::EncodeTexture(device.Get(), white.data(), kSide, kSide, kSide * 4, scene::TextureKind::Mask, &tex, &why));
        files.push_back({L"half.tex", std::move(tex)});
        files.push_back({L"rigs/face.rig", rig::Write(*FaceRig())});
    }
    void Put(const std::wstring &name, int left, int top, int width, int height) {
        const auto bgra = FacePixels(left, top, width, height);
        std::vector<uint8_t> tex;
        std::wstring why;
        CHECK(scene::EncodeTexture(device.Get(), bgra.data(), width, height, (size_t)width * 4, scene::TextureKind::Exact, &tex, &why));
        files.push_back({name, std::move(tex)});
    }
    Shot Draw(const std::string &body, double time = 0, double scale = 1) {
        const std::string xml = Scene(body);
        const int w = (int)(400 * scale), h = (int)(300 * scale);
        scene::Files package = files, library;
        package.push_back({L"scene.xml", {xml.begin(), xml.end()}});
        scene::Renderer renderer;
        std::wstring why;
        Shot out;
        if (!scene::Import(device.Get(), package, &library, &why) || !renderer.Open(device.Get(), library, w, h, 0, &why)) {
            std::wprintf(L"    %s\n", why.c_str());
            return out;
        }
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> output, staging;
        device->CreateTexture2D(&d, nullptr, &output);
        d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        device->CreateTexture2D(&d, nullptr, &staging);
        scene::Inputs in;
        in.data.time = time;
        float ms = 0;
        if (!renderer.Draw(in, nullptr, output.Get(), 1, &ms, &why)) { std::wprintf(L"    %s\n", why.c_str()); return out; }
        context->CopyResource(staging.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return out;
        out.width = w, out.height = h;
        out.bgra.resize((size_t)w * h * 4);
        for (int y = 0; y < h; ++y) memcpy(&out.bgra[(size_t)y * w * 4], (uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
        context->Unmap(staging.Get(), 0);
        return out;
    }
};

// --- A project's scene ---

edit::Moment Project(const std::string &body) {
    edit::Moment m;
    sg::Document d;
    CHECK(Parses(Scene(body), &d));
    m.scene.document = sg::Write(d);
    for (const wchar_t *id : {L"face", L"part", L"sheet", L"half", L"bones"}) m.scene.pixels[id] = std::wstring(L"pixels-") + id;
    return m;
}
app::scenedrag::Canvas Canvas(const sg::Reaches &reaches = {}) {
    app::scenedrag::Canvas c;
    c.width = 400, c.height = 300;
    c.own = Own;
    c.rig = [](const std::wstring &asset) { return asset == L"bones" ? FaceRig() : nullptr; };
    c.reaches = reaches;
    return c;
}
sg::Document Read(const edit::Moment &m) {
    sg::Document d;
    CHECK(Parses(m.scene.document, &d));
    return d;
}
const sg::Node *Find(const std::vector<sg::Node> &nodes, const std::wstring &id) {
    for (const sg::Node &n : nodes) {
        if (n.id == id) return &n;
        if (const sg::Node *in = Find(n.children, id)) return in;
    }
    return nullptr;
}
std::wstring AttachedTo(const edit::Moment &m, const std::wstring &id) {
    const sg::Document d = Read(m);
    const sg::Node *n = Find(d.nodes, id);
    const std::wstring *to = n ? n->Find(L"attach") : nullptr;
    return to ? *to : L"";
}
// How far layers are in one scene from where they are in another, at rest.
double Moved(const edit::Moment &a, const edit::Moment &b, const std::vector<std::wstring> &ids, const sg::Reaches &reaches = {}) {
    const sg::Document before = Read(a), after = Read(b);
    sg::Frame f, g;
    auto was = Where(before, -1, &f, reaches), now = Where(after, -1, &g, reaches);
    double most = 0;
    for (const std::wstring &id : ids) most = std::max(most, was.count(id) && now.count(id) ? Apart(was[id], now[id]) : 1e9);
    return most;
}
}  // namespace

TEST(SceneAttachIsReadAndRefusedWhereItCannotBe) {
    sg::Document d;
    std::wstring why;
    CHECK(Parses(Scene(kBack + Host(kMoved) + "<layer id=\"p\" source=\"part\" attach=\"f/head\"/><fill id=\"c\" attach=\"f\" width=\"5\" height=\"5\"/>"
                       "<particles id=\"s\" attach=\"f/hair\"/><group id=\"g\" attach=\"f\"><layer id=\"q\" source=\"part\"/></group>"), &d, &why));
    CHECK(sg::Write(d) == xml::Write(d.xml) && Parses(sg::Write(d)) && sg::Attaches(d) && d.nodes[2].AttachedTo().layer == L"f" && d.nodes[2].AttachedTo().bone == L"head" &&
          d.nodes[3].AttachedTo().bone.empty() && !d.nodes[0].AttachedTo());
    // Before what it is attached to as well as after it: the order is only what is drawn over what.
    CHECK(Parses(Scene("<layer id=\"p\" source=\"part\" attach=\"f/head\"/>" + Host(""))));
    const auto refused = [&](const std::string &body, const wchar_t *says) {
        const bool ok = Parses(Scene(body), nullptr, &why);
        const bool right = !ok && why.find(L"attach") != std::wstring::npos && why.find(says) != std::wstring::npos && why.find(L"line ") == 0;
        if (!right) std::wprintf(L"    %s: %s\n", says, why.c_str());
        return right;
    };
    const std::string part = "<layer id=\"p\" source=\"part\" attach=";
    CHECK(refused(Host("") + part + "\"gone\"/>", L"no layer gone"));
    CHECK(refused(Host("") + part + "\"back/head\"/>" + kBack, L"not a layer with a rig"));
    CHECK(refused("<layer id=\"f\" source=\"face\"/>" + part + "\"f\"/>", L"not a layer with a rig"));
    for (const char *to : {"\"$f\"/>", "\"f/\"/>", "\"f/head/x\"/>", "\"\"/>"}) CHECK(refused(Host("") + part + to, L"layer/bone"));
    // One another, itself, and through the group it is in.
    CHECK(refused(Host("", " attach=\"f/head\""), L"move with itself"));
    CHECK(refused(Host("", " attach=\"e/head\"") + Host("", " attach=\"f\"", "e"), L"move with itself"));
    CHECK(refused("<group id=\"g\" attach=\"f\">" + Host("") + "</group>", L"move with itself"));
    CHECK(refused("<group id=\"g\" attach=\"e\">" + Host("") + "</group>" + Host("", " attach=\"f\"", "e"), L"move with itself"));
    // At most four one to another.
    std::string chain = Host("");
    for (int i = 1; i <= 4; ++i) chain += Host("", " attach=\"f" + (i > 1 ? std::to_string(i - 1) : std::string()) + "/head\"", "f" + std::to_string(i));
    CHECK(Parses(Scene(chain)));
    CHECK(refused(chain + part + "\"f4/head\"/>", L"at most four"));
    // In a group that goes with something, only to what goes with it too.
    const std::string other = Host("", "", "e");
    CHECK(refused(Host("") + "<group id=\"g\" attach=\"f\">" + part + "\"f/head\"/></group>", L"only to a layer of that group"));
    CHECK(Parses(Scene(Host("") + "<group id=\"g\" attach=\"f\">" + other + part + "\"e/head\"/></group>")));
    CHECK(Parses(Scene(Host("") + "<group id=\"g\">" + part + "\"f/head\"/></group>")));
    // A bone the rig does not have is seen with the rig.
    CHECK(Parses(Scene(Host("") + "\n" + part + "\"f/tail\"/>"), &d));
    CHECK(!sg::CheckRigs(d, {{L"bones", FaceRig()}}, &why) && why.find(L"line 2") == 0 && why.find(L"no bone tail") != std::wstring::npos);
    CHECK(Parses(Scene(Host("") + part + "\"f/head\"/>"), &d) && sg::CheckRigs(d, {{L"bones", FaceRig()}}, &why));
}

// A place on the mesh goes where the mesh's triangles go, and beyond it on from the edge without a gap.
TEST(RigSurfaceTakesPlacesWhereTheMeshGoes) {
    const auto rig = FaceRig();
    const auto surface = std::make_shared<const rig::Surface>(rig);
    std::vector<rig::BonePose> pose(3);
    const rig::Bending still(surface, pose, {0});
    CHECK(still.Still() && std::abs(still.Where(.3, .4).x - .3) < 1e-6 && std::abs(still.Where(1.4, -.2).x - 1.4) < 1e-6 && std::abs(still.Where(1.4, -.2).y + .2) < 1e-6);
    pose[0].scaleX = 1.05, pose[1].rotation = 15, pose[2].rotation = -20;
    const rig::Bending bent(surface, pose, {.7f});
    CHECK(!bent.Still());
    std::vector<rig::Place> places(rig->mesh.vertices.size());
    rig::Deform(*rig, rig::Solve(*rig, pose), places.data(), {.7f});
    double most = 0;
    for (size_t v = 0; v < places.size(); ++v) {
        const rig::Place rest = rig::RestPlace(rig->mesh, rig->mesh.vertices[v]);
        const auto at = bent.Where(rest.x, rest.y);
        most = std::max(most, std::hypot(at.x - places[v].x, at.y - places[v].y));
    }
    for (size_t t = 0; t + 2 < rig->mesh.triangles.size(); t += 3) {
        double x = 0, y = 0, px = 0, py = 0;
        for (int i = 0; i < 3; ++i) {
            const uint16_t v = rig->mesh.triangles[t + i];
            const rig::Place rest = rig::RestPlace(rig->mesh, rig->mesh.vertices[v]);
            const double part[]{.2, .3, .5};
            x += part[i] * rest.x, y += part[i] * rest.y, px += part[i] * places[v].x, py += part[i] * places[v].y;
        }
        const auto at = bent.Where(x, y);
        most = std::max(most, std::hypot(at.x - px, at.y - py));
    }
    std::printf("  the mesh is followed to %.2g of its box\n", most);
    CHECK(most < 1e-5);
    // The same for places one after another, whichever came before.
    int before = -1;
    for (int i = 0; i < 400; ++i) {
        const double x = -.2 + 1.4 * (i * 37 % 400) / 400, y = -.2 + 1.4 * (i * 91 % 400) / 400;
        const auto a = bent.Where(x, y), b = bent.Where(x, y, &before);
        CHECK(std::hypot(a.x - b.x, a.y - b.y) < 1e-6);
    }
    // In one go through the mesh's edge and on.
    double step = 0;
    auto last = bent.Where(-.5, .5);
    for (int i = 1; i <= 4000; ++i) {
        const auto at = bent.Where(-.5 + i / 2000., .5);
        step = std::max(step, std::hypot(at.x - last.x, at.y - last.y));
        last = at;
    }
    CHECK(step < 2 / 2000.);
}

// Attached to a bone, a layer is where the bone takes it; its own place, turn, scale and motions go on top, and what the
// layer it is attached to does as a whole it does too.
TEST(SceneAttachedLayerIsWhereTheBoneTakesIt) {
    sg::Document d;
    sg::Frame f, g;
    // With nothing moved, in the units of the face's box.
    const std::string face = " x=\"120\" y=\"80\" width=\"100\" rotation=\"30\" scale=\"1.5\"", part = "<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" rotation=\"5\" attach=";
    CHECK(Parses(Scene(Host("", face) + part + "\"f/head\"/>" + "<layer id=\"m\" source=\"part\" x=\"70\" y=\"60\" rotation=\"5\" attach=\"f\"/>"), &d));
    auto at = Where(d, 0, &f);
    const sg::Affine whole = at[L"f"].map;
    const auto own = [](const sg::Affine &on) { return on * sg::Affine::Move(100, 80) * sg::Affine::Turn(5) * sg::Affine::Move(-30, -20); };
    for (const sg::Point c : {sg::Point{0, 0}, sg::Point{60, 40}}) CHECK(Apart(at[L"p"].map(c), own(whole)(c)) < 1e-4);
    CHECK(Apart(at[L"p"], at[L"m"]) < 1e-4 && at[L"f"].box.w == 100 && at[L"p"].ground.box.w == 100 && at[L"p"].ground.box.h == 100);
    // The head turned about where it begins, here (0.5, 0.6) of the box.
    CHECK(Parses(Scene(Host("<bone id=\"head\" rotation=\"20\"/>", face) + part + "\"f/head\"/>"), &d));
    at = Where(d, 0, &f);
    const sg::Affine turned = own(whole * sg::Affine::Move(50, 60) * sg::Affine::Turn(20) * sg::Affine::Move(-50, -60));
    for (const sg::Point c : {sg::Point{0, 0}, sg::Point{60, 40}}) CHECK(Apart(at[L"p"].map(c), turned(c)) < 0.01);
    // A stretched bone takes the pivot along and leaves the layer as large as it is; the mesh takes both.
    CHECK(Parses(Scene(Host("<bone id=\"head\" scale-x=\"1.5\"/>", "") + "<layer id=\"p\" source=\"part\" x=\"70\" y=\"40\" attach=\"f/head\"/><layer id=\"m\" source=\"part\" x=\"70\" y=\"40\" attach=\"f\"/>"), &d));
    at = Where(d, 0, &f);
    const auto down = [](const sg::Place &p) { const auto c = p.Corners(); return Apart(c[3], c[0]); };
    std::printf("  stretched by half: the pivot at %.3f, %.3f and %.3f high; on the mesh %.3f high\n", at[L"p"].Pivot().x, at[L"p"].Pivot().y, down(at[L"p"]), down(at[L"m"]));
    CHECK(std::abs(at[L"p"].Pivot().y - (120 - 60 * 1.5)) < 0.01 && std::abs(down(at[L"p"]) - 40) < 0.01 && down(at[L"m"]) > 44);
    // At every moment, over its own keys, and in groups that have their own places.
    const std::string motions = "<keys property=\"x\" duration=\"4\"><key at=\"0\" value=\"40\"/><key at=\"4\" value=\"90\"/></keys><wave property=\"rotation\" amplitude=\"9\" period=\"3\"/>";
    CHECK(Parses(Scene("<camera><wave property=\"x\" amplitude=\"30\" period=\"5\"/></camera><group id=\"one\" x=\"30\" y=\"20\" rotation=\"10\" scale=\"0.8\"><fill id=\"room\" width=\"300\" height=\"200\"/>" +
                       Host(kMoved + "<wave property=\"y\" amplitude=\"12\" period=\"2\"/>", " x=\"10\" depth=\"0.5\"") + "</group>"
                       "<group id=\"two\" x=\"-50\" scale=\"1.7\" rotation=\"-35\"><fill id=\"space\" width=\"90\" height=\"70\"/><layer id=\"p\" source=\"part\" y=\"60\" attach=\"f/head\">" + motions + "</layer></group>"
                       "<layer id=\"q\" source=\"part\" y=\"60\" depth=\"0.1\" attach=\"f/head\">" + motions + "</layer>"), &d));
    sg::Document hidden;
    std::string text = sg::Write(d);
    const size_t layer = text.find("<layer ", text.find("id=\"room\""));
    CHECK(layer != std::string::npos && Parses(text.replace(layer, 7, "<layer hidden=\"true\" "), &hidden) && Find(hidden.nodes, L"f")->Find(L"hidden"));
    std::map<std::wstring, sg::Place> last;
    for (const double t : {0.0, 0.7, 2.3, 3.9}) {
        at = Where(d, t, &f);
        // Wherever it is in the order, and attached ones take no room in their group.
        CHECK(Apart(at[L"p"], at[L"q"]) < 1e-6 && std::abs(at[L"two"].ground.box.w - 400) < 1e-9 && std::abs(at[L"two"].box.w - 90) < 1e-9);
        // What is hidden carries what is attached to it still.
        auto there = Where(hidden, t, &g);
        CHECK(Apart(there[L"p"], at[L"p"]) < 1e-9 && !there[L"p"].hidden && there[L"f"].hidden);
        CHECK(last.empty() || Apart(there[L"p"], last[L"p"]) > 3);
        last = there;
    }
    // And so does one whose condition does not hold.
    CHECK(Parses(Scene("<layer id=\"f\" source=\"face\" rig=\"bones\" when=\"battery.state=charging\" x=\"30\"/><layer id=\"p\" source=\"part\" attach=\"f/head\"/>"), &d));
    const sg::Frame shown = sg::FrameOn(d, {}, {}, sg::Attachments({{L"bones", FaceRig()}}), Own, sg::StageOn(d, 400, 300, {}));
    CHECK(shown.nodes.size() == 1 && shown.nodes[0].ride && std::abs(shown.nodes[0].ride->map.e - 30) < 1e-4);
}

// What the bones do near a side that the edge of what can be seen cuts off is what mesh_vs.hlsl makes of it.
TEST(RigHoldKeepsWhatReachesASideThere) {
    // A picture that reaches its lower side from a quarter to three quarters of the way along.
    sd::Pixels p{sd::Format::Color, 64, 64, std::vector<uint8_t>(64 * 64 * 4)};
    for (int y = 20; y < 64; ++y)
        for (int x = 16; x < 48; ++x) p.bytes[((size_t)y * 64 + x) * 4 + 3] = 255;
    const auto edges = std::make_shared<const rig::Edges>(rig::EdgesOf(p, nullptr));
    CHECK(edges->At(3, .5) == 1 && edges->At(3, .05) == 0 && edges->At(3, .95) == 0 && edges->At(0, .5) == 0 && edges->At(1, .5) == 0 && edges->At(2, .5) == 0);
    const sd::Pixels none{sd::Format::Mask, 8, 8, std::vector<uint8_t>(64)};
    CHECK(rig::EdgesOf(p, &none).At(3, .5) == 0);
    rig::Hold hold;
    CHECK(!hold.Any() && hold.Held(.6, .9, .5, .8) == (std::array<double, 2>{.6, .9}));
    hold.edges = edges;
    hold.room[3] = 0;
    const auto side = hold.Held(.5, .9, .5, 1), close = hold.Held(.5, .8, .5, .9), away = hold.Held(.5, 0, .5, .1), along = hold.Held(.6, 1, .5, 1), beside = hold.Held(.02, .9, .02, 1);
    CHECK(side[1] > .999 && close[1] > .8 && close[1] < .9 && std::abs(away[1]) < .01 && std::abs(along[0] - .6) < 1e-9 && std::abs(beside[1] - .9) < 1e-9);
}

// Drawn, an attached layer is as one put by hand where it comes to; and on the mesh it lies on the picture under it to the
// pixel, whatever bends that.
TEST(SceneAttachedLayerIsDrawnWhereItIs) {
    Drawing s;
    if (!s.device) return;
    sg::Document d;
    sg::Frame f;
    const std::string face = " x=\"100\" y=\"50\" rotation=\"6\" scale=\"1.1\"";
    const std::string bone = "<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" attach=\"f/head\"/>";
    for (const double t : {0.0, 1.3}) {
        CHECK(Parses(Scene(kBack + Host(kMoved, face) + bone), &d));
        const sg::Place p = Where(d, t, &f)[L"p"];
        const sg::Point pivot = p.Pivot(), a = p.map.Step({1, 0});
        const std::string byHand = "<layer id=\"p\" source=\"part\" x=\"" + N(pivot.x - 30) + "\" y=\"" + N(pivot.y - 20) + "\" rotation=\"" + N(Angle(p)) + "\" scale=\"" +
                                   N(std::hypot(a.x, a.y)) + "\"/>";
        const Shot with = s.Draw(kBack + Host(kMoved, face) + bone, t), hand = s.Draw(kBack + Host(kMoved, face) + byHand, t);
        int more = 0;
        const int most = Furthest(with, hand, 1, &more);
        std::printf("  on a bone at %.1f s: by %d at the most from one put there by hand, %d pixels by more than 1\n", t, most, more);
        CHECK(most <= 4 && more <= 4);
    }
    // The part is the face's own picture there, and the sheet is the face and more around it: lying on the mesh, neither shows.
    const std::string smile = kMoved + "<shape id=\"smile\" weight=\"0.8\"/>";
    const double scale = 2;
    const Shot alone = s.Draw(kBack + Host(smile, face), 1.3, scale);
    const auto differs = [&](const std::string &on, const char *what) {
        const Shot with = s.Draw(kBack + Host(smile, face) + on, 1.3, scale);
        int more = 0;
        const int most = Furthest(alone, with, 8, &more);
        std::printf("  %s: by %d at the most, %d pixels by more than 8\n", what, most, more);
        return more;
    };
    CHECK(differs("<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" attach=\"f\"/>", "a part of the face on its mesh") == 0);
    CHECK(differs("<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" attach=\"f/head\"/>", "the same on the bone") > 500);
    CHECK(differs("<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" attach=\"f\"><effect type=\"grade\"/></layer>", "with an effect") == 0);
    CHECK(differs("<group id=\"g\" x=\"40\" y=\"30\" attach=\"f\"><layer id=\"p\" source=\"part\" x=\"30\" y=\"30\"/></group>", "in a group on it") == 0);
    CHECK(differs("<group id=\"g\" x=\"40\" y=\"30\" width=\"90\" height=\"70\" attach=\"f\" opacity=\"0.999\"><effect type=\"grade\"/><layer id=\"p\" source=\"part\" x=\"30\" y=\"30\"/></group>",
                  "in a group with an effect") == 0);
    CHECK(differs("<group id=\"g\" x=\"40\" y=\"30\" attach=\"f\" opacity=\"0.5\"><layer id=\"p\" source=\"part\" x=\"30\" y=\"30\"/></group>", "in one that is seen through") == 0);
    CHECK(differs("<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" attach=\"f\" blend=\"darken\"/>", "blended by what is below") == 0);
    // One with a rig of its own, at rest: its own mesh on the other.
    CHECK(differs("<layer id=\"p\" source=\"face\" rig=\"bones\" attach=\"f\"/>", "a face with bones of its own") == 0);
    CHECK(differs("<layer id=\"p\" source=\"face\" rig=\"bones\" attach=\"f\" opacity=\"0.6\"/>", "that seen through") == 0);
    // On one that is itself on the mesh, and from a group beside it.
    CHECK(differs("<layer id=\"e\" source=\"face\" rig=\"bones\" attach=\"f\"/><group id=\"g\" x=\"-30\" rotation=\"40\" scale=\"0.5\"><fill id=\"i\" width=\"20\" height=\"20\" opacity=\"0\"/>"
                  "<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" attach=\"e\"/></group>", "on one on the mesh") == 0);
    // Beyond the mesh it goes on: the face is covered by itself still.
    const Shot sheet = s.Draw(kBack + Host(smile, face) + "<layer id=\"p\" source=\"sheet\" x=\"-50\" y=\"-50\" attach=\"f\"/>", 1.3, scale);
    int more = 0;
    Furthest(alone, sheet, 12, &more, {300, 200, 500, 400});
    CHECK(more == 0);
    // One that the picture's edge cuts off is held there as it moves (rig::Hold), and what lies on it with it.
    const std::string cut = " x=\"100\" y=\"100\"";  // its lower side is the picture's
    const Shot held = s.Draw(kBack + Host(smile, cut), 1.3, scale);
    for (const std::string &on : {std::string("<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" attach=\"f\"/>"),
                                  std::string("<group id=\"g\" x=\"40\" y=\"30\" width=\"90\" height=\"70\" attach=\"f\" opacity=\"0.999\"><effect type=\"grade\"/><layer id=\"p\" source=\"part\" x=\"30\" y=\"30\"/></group>")}) {
        int off = 0;
        const int most = Furthest(held, s.Draw(kBack + Host(smile, cut) + on, 1.3, scale), 8, &off);
        std::printf("  on one cut off by the edge: by %d at the most, %d pixels by more than 8\n", most, off);
        CHECK(off == 0);
    }
    // At rest it is as one that is not attached.
    const Shot rest = s.Draw(kBack + Host("", face) + "<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" mask=\"half\" attach=\"f\"/>"),
               apart = s.Draw(kBack + Host("", face) + "<group id=\"g\" x=\"100\" y=\"50\" rotation=\"6\" scale=\"1.1\"><fill id=\"i\" width=\"200\" height=\"200\" opacity=\"0\"/>"
                                                       "<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" mask=\"half\"/></group>");
    CHECK(Furthest(rest, apart) <= 1);
}

// Attached and detached in a project, a layer stays where it is at rest; so does what is attached to a layer, a bone or a
// rig that goes. Each is one step.
TEST(SceneAttachedGroupIsBentWhereItIsFilled) {
    Drawing s;
    // As large as the layer it is on, with a little in it: an effect pushes that as it pushes the layer.
    const std::string open = "<group id=\"g\" attach=\"f\">", bounds = "<fill id=\"b\" width=\"200\" height=\"200\" opacity=\"0\"/>";
    const std::string part = "<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\"/>", turned = "<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" rotation=\"30\" scale=\"1.2\"/>";
    const std::string bent = "<layer id=\"p\" source=\"face\" x=\"20\" y=\"20\" width=\"120\" height=\"120\" rig=\"bones\"><shape id=\"smile\" weight=\"1\"/><bone id=\"head\" rotation=\"25\"/></layer>";
    // Seen through, and with an effect of its own: where it has anything is not asked, so that the whole group is bent.
    const std::string unknown = "<fill id=\"u\" width=\"4\" height=\"4\" color=\"#00000000\"><effect type=\"grade\"/></fill>";
    const std::string smile = "<bone id=\"head\" rotation=\"8\"/><shape id=\"smile\" weight=\"1\"/>";
    for (const char *effect : {"<effect type=\"breathe\" amount=\"0.2\" period=\"3\"/>", "<effect type=\"wave\" amplitude=\"0.15\" length=\"0.3\"/>",
                               "<effect type=\"bend\" strength=\"1\" period=\"2\"/>", "<effect type=\"jitter\" amount=\"0.1\"/><effect type=\"breathe\" amount=\"0.1\"/>",
                               "<effect type=\"blur\" radius=\"0.05\"/>"}) {
        int shows = 0;
        for (const std::string &inside : {part, turned, bent})
            for (const double t : {.4, 1.3}) {
                const Shot all = s.Draw(kBack + Host(smile) + open + effect + bounds + inside + unknown + "</group>", t), own = s.Draw(kBack + Host(smile) + open + effect + bounds + inside + "</group>", t),
                           none = s.Draw(kBack + Host(smile), t);
                int off = 0;
                const int most = Furthest(all, own, 24, &off);
                if (off > 40) std::printf("    %s at %.1f: %d of 255, %d pixels\n", effect, t, most, off);
                CHECK(off <= 40);
                shows = std::max(shows, Furthest(own, none));
            }
        CHECK(shows > 24);
    }
}

TEST(ProjectsKeepWhatIsAttachedWhereItIs) {
    const std::string posed = "<bone id=\"head\" rotation=\"9\"/><bone id=\"body\" scale-x=\"1.1\"/>", face = " x=\"90\" y=\"40\" rotation=\"12\" scale=\"1.2\"";
    const edit::Moment m = Project(kBack + Host(posed, face) + "<group id=\"g\" x=\"20\" y=\"10\" scale=\"0.9\"><layer id=\"o\" source=\"part\" x=\"200\" y=\"150\"/>"
                                   "<layer id=\"p\" source=\"part\" x=\"150\" y=\"60\" rotation=\"20\"><keys property=\"y\"><key at=\"0\" value=\"60\"/><key at=\"12\" value=\"80\"/></keys></layer></group>"
                                   "<particles id=\"s\" x=\"50\" y=\"40\" width=\"80\" height=\"60\" size=\"9\"/><fill id=\"w\" color=\"#FFFFFF\"/>");
    const auto canvas = Canvas();
    const std::vector<std::wstring> all{L"f", L"o", L"p", L"s", L"w"};
    const auto set = [&](const edit::Moment &on, const wchar_t *id, const wchar_t *to) {
        return edit::Set(on, id, {{L"attach", to ? std::optional<std::wstring>(to) : std::nullopt}}, canvas);
    };
    for (const wchar_t *id : {L"p", L"s", L"w", L"g"})
        for (const wchar_t *to : {L"f/head", L"f/body", L"f"}) {
            const edit::Result on = set(m, id, to);
            CHECK(on && AttachedTo(*on.moment, id) == to);
            if (!on) { std::wprintf(L"    %s on %s: %s\n", id, to, on.why.c_str()); continue; }
            const edit::Result off = set(*on.moment, id, nullptr), other = set(*on.moment, id, L"f/hair");
            const double went = Moved(m, *on.moment, all), back = off ? Moved(m, *off.moment, all) : 1e9, across = other ? Moved(m, *other.moment, all) : 1e9;
            if (went > 0.05 || back > 0.1 || across > 0.1) std::wprintf(L"    %s on %s: %.3f, off %.3f, to another %.3f %s\n", id, to, went, back, across, other.why.c_str());
            // What is in a group on the mesh is bent each for itself, so there where it lies.
            CHECK(went < (id == std::wstring(L"g") && to == std::wstring(L"f") ? 8 : 0.05) && back < 0.1 && across < 0.1 && off && AttachedTo(*off.moment, id).empty());
        }
    // Refused in words of their own, or as what is not there.
    const auto why = [&](const wchar_t *id, const wchar_t *to) { return set(m, id, to).why; };
    CHECK(!why(L"p", L"f/tail").empty() && !why(L"p", L"o").empty() && !why(L"f", L"f").empty() && why(L"f", L"f") != why(L"p", L"o"));

    // Five one to another are refused with how many there can be.
    std::string chain = Host("");
    for (int i = 1; i <= 4; ++i) chain += Host("", " attach=\"f" + (i > 1 ? std::to_string(i - 1) : std::string()) + "/head\"", "f" + std::to_string(i));
    const edit::Result deep = set(Project(chain + "<layer id=\"p\" source=\"part\"/>"), L"p", L"f4");
    CHECK(!deep && deep.why.find(L"4") != std::wstring::npos);

    // On one that the picture's edge cuts off and holds, near that edge.
    const edit::Moment cut = Project(kBack + Host("<bone id=\"head\" rotation=\"25\"/><bone id=\"body\" scale-x=\"1.1\" rotation=\"-8\"/>", " x=\"100\" y=\"100\"") + "<layer id=\"p\" source=\"part\" x=\"240\" y=\"260\"/>");
    for (const wchar_t *to : {L"f/head", L"f/body", L"f"}) {
        const edit::Result on = edit::Set(cut, L"p", {{L"attach", to}}, Canvas(Whole));
        const double went = on ? Moved(cut, *on.moment, {L"p"}, Whole) : 1e9;
        CHECK(on && Moved(cut, *on.moment, {L"p"}) > 0.5);  // it would be elsewhere were it not held
        if (went > 0.05) std::wprintf(L"    by the edge, on %s: %.3f\n", to, went);
        CHECK(went <= 0.05);
    }

    // What goes, and what that leaves.
    const edit::Moment on = *set(*set(*set(m, L"p", L"f/head").moment, L"s", L"f").moment, L"o", L"f/body").moment;
    const auto stays = [&](const edit::Result &r, const std::vector<std::wstring> &ids, const std::wstring &p, const std::wstring &s, const std::wstring &o) {
        if (!r) { std::wprintf(L"    %s\n", r.why.c_str()); return false; }
        const double went = Moved(on, *r.moment, ids);
        const bool right = went < 0.1 && AttachedTo(*r.moment, L"p") == p && AttachedTo(*r.moment, L"s") == s && AttachedTo(*r.moment, L"o") == o;
        if (!right) std::wprintf(L"    by %.3f; %s, %s, %s\n", went, AttachedTo(*r.moment, L"p").c_str(), AttachedTo(*r.moment, L"s").c_str(), AttachedTo(*r.moment, L"o").c_str());
        return right;
    };
    const std::vector<std::wstring> held{L"p", L"s", L"o"}, four{L"p", L"s", L"o", L"f"};
    CHECK(stays(edit::Remove(on, {L"f"}, canvas), held, L"", L"", L""));
    CHECK(stays(edit::RemoveAsset(on, L"bones", canvas), held, L"", L"", L""));
    CHECK(stays(edit::RemoveAsset(on, L"face", canvas), held, L"", L"", L""));
    app::rigedit::Made made;
    made.rig = FaceRig();
    for (const rig::BoundBone &b : FaceRig()->bones)
        if (b.id != L"head") made.bones.emplace_back(b.id, b.id == L"body" ? L"trunk" : b.id);
    const edit::Result bent = edit::Bend(on, L"f", L"pixels-new", made, canvas);
    CHECK(bent && Moved(on, *bent.moment, {L"p"}) < 0.1 && AttachedTo(*bent.moment, L"p").empty() && AttachedTo(*bent.moment, L"s") == L"f" && AttachedTo(*bent.moment, L"o") == L"f/trunk");
    made.rig = nullptr;
    CHECK(stays(edit::Bend(on, L"f", L"", made, canvas), held, L"", L"", L""));
    // Another picture, another name: it goes with it.
    CHECK(stays(edit::Replace(on, L"face", L"pixels-x"), four, L"f/head", L"f", L"f/body"));
    const edit::Result named = edit::GiveIds(on, {L"f"});
    CHECK(named && AttachedTo(*named.moment, L"p") == L"layer-1/head" && AttachedTo(*named.moment, L"s") == L"layer-1");
    // A copy is attached to the same; copied with what it is attached to, to the copy of that.
    edit::Result copy = edit::Duplicate(on, L"p");
    CHECK(copy && AttachedTo(*copy.moment, copy.made[0]) == L"f/head");
    copy = edit::Duplicate(Project("<group id=\"g\" x=\"9\">" + Host("") + "<layer id=\"p\" source=\"part\" attach=\"f/head\"/></group>"), L"g");
    CHECK(copy && AttachedTo(*copy.moment, L"p") == L"f/head" && AttachedTo(*copy.moment, L"layer-2") == L"layer-1/head");
    // Into a group and out of one it stays as it is; a group is made and undone round it.
    CHECK(stays(edit::Move(on, {L"p"}, {L"", -1}, canvas), four, L"f/head", L"f", L"f/body"));
    CHECK(stays(edit::Move(on, {L"f"}, {L"g", -1}, canvas), four, L"f/head", L"f", L"f/body"));
    const edit::Result grouped = edit::Group(on, {L"f", L"s"});
    CHECK(stays(grouped, four, L"f/head", L"f", L"f/body"));
    CHECK(grouped && stays(edit::Ungroup(*grouped.moment, grouped.made[0]), four, L"f/head", L"f", L"f/body"));
    // A group attached to it takes neither it nor, with something else attached, that.
    const edit::Result whole = set(m, L"g", L"f/head");
    CHECK(whole && !edit::Move(*whole.moment, {L"f"}, {L"g", -1}, canvas) && !set(*whole.moment, L"p", L"f/head"));
}

// A layer that becomes another size, by its numbers, a handle, a group it goes into or another picture, has what is attached
// to it over the same part of it still; and one whose motions change its size, at every moment.
TEST(WhatIsAttachedKeepsToItsPartOfALayerOfAnotherSize) {
    const std::string parts = "<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" attach=\"f/head\"><keys property=\"x\"><key at=\"0\" value=\"70\"/><key at=\"6\" value=\"90\"/></keys><wave property=\"y\" amplitude=\"9\" period=\"4\"/></layer>"
                              "<layer id=\"q\" source=\"face\" rig=\"bones\" width=\"50\" x=\"20\" attach=\"f\"/><layer id=\"r\" source=\"part\" width=\"20\" x=\"9\" y=\"30\" attach=\"q/hair\"/>"
                              "<particles id=\"s\" x=\"50\" y=\"40\" width=\"80\" height=\"60\" attach=\"f\"/>";
    const auto canvas = Canvas();
    // The middle and the width of what is attached, in parts of the layer's box.
    const auto part = [&](const edit::Moment &m, double time) {
        const sg::Document d = Read(m);
        sg::Frame f;
        auto at = Where(d, time, &f);
        const sg::Place &host = at[L"f"];
        const sg::Affine in = (host.map * sg::Affine::Scale(host.box.w, host.box.h)).Inverse();
        std::vector<double> out;
        for (const wchar_t *id : {L"p", L"q", L"r", L"s"}) {
            const sg::Place &p = at[id];
            const sg::Point middle = in(p.map({p.box.w / 2, p.box.h / 2})), side = in(p.map({p.box.w, p.box.h / 2}));
            out.insert(out.end(), {middle.x, middle.y, side.x - middle.x, side.y - middle.y});
        }
        return out;
    };
    const auto same = [&](const edit::Moment &was, const edit::Result &now, const char *what) {
        if (!now) { std::wprintf(L"    %s\n", now.why.c_str()); return false; }
        double most = 0;
        for (const double t : {-1.0, 3.0}) {
            const auto a = part(was, t), b = part(*now.moment, t);
            for (size_t i = 0; i < a.size(); ++i) most = std::max(most, std::abs(a[i] - b[i]));
        }
        std::printf("  %s: off by %.6f of the layer at the most\n", what, most);
        return most < 1e-4;
    };
    const edit::Moment m = Project("<group id=\"g\" x=\"10\" scale=\"0.8\"><fill id=\"i\" width=\"90\" height=\"90\"/></group>" + Host("<bone id=\"head\" rotation=\"8\"/>") + parts);
    const edit::Result wide = edit::Set(m, L"f", {{L"width", std::wstring(L"320")}}, canvas);
    CHECK(same(m, wide, "wider by its numbers"));
    app::scenedrag::Drag drag;
    drag.kind = app::scenedrag::Kind::Size;
    drag.ids = {L"f"}, drag.handle = L"se", drag.keep = true;
    drag.from = {300, 250}, drag.to = {380, 330};
    CHECK(same(m, edit::Drag(m, m, canvas, drag), "larger by a corner"));
    CHECK(same(m, edit::Move(m, {L"f"}, {L"g", -1}, canvas), "into a group"));
    CHECK(same(m, edit::Set(m, L"f", {{L"full", std::wstring(L"true")}, {L"fit", std::wstring(L"contain")}}, canvas), "filling the stage"));
    // Another picture twice as large in the place of one that has no size of its own.
    const edit::Result replaced = edit::Replace(m, L"face", L"pixels-x", canvas, {400, 400});
    CHECK(replaced);
    if (replaced) {
        const sg::Document d = Read(*replaced.moment);
        const sg::Node *s = Find(d.nodes, L"s"), *p = Find(d.nodes, L"p");
        CHECK(*s->Find(L"x") == L"140" && *s->Find(L"scale") == L"2" && *p->Find(L"width") == L"120" && p->motions[0].keys[1].value == L"180" && p->motions[1].amplitude == L"18");
    }
    // By motions: no numbers change, and what is attached grows with it.
    const edit::Moment grows = Project(Host("<keys property=\"width\"><key at=\"0\" value=\"200\"/><key at=\"6\" value=\"400\"/></keys>") +
                                       "<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" attach=\"f/head\"/><layer id=\"q\" source=\"part\" attach=\"f\"/><layer id=\"r\" source=\"part\" attach=\"f\"/><layer id=\"s\" source=\"part\" attach=\"f\"/>");
    const auto a = part(grows, 0), b = part(grows, 5);
    for (size_t i = 0; i < a.size(); ++i) CHECK(std::abs(a[i] - b[i]) < 1e-5);
}

// Dragged, it follows the pointer where it is seen at that moment, and its numbers say where it is at rest.
TEST(SceneAttachedLayerIsDraggedWhereItIsSeen) {
    const edit::Moment m = Project(kBack + Host("<bone id=\"head\"><keys property=\"rotation\"><key at=\"0\" value=\"0\"/><key at=\"6\" value=\"40\"/><key at=\"12\" value=\"0\"/></keys></bone>") +
                                   "<layer id=\"p\" source=\"part\" x=\"70\" y=\"60\" attach=\"f/head\"/>");
    auto canvas = Canvas();
    canvas.still = [&](const std::wstring &id) {
        const sg::Document d = Read(m);
        sg::Frame f, r;
        auto now = Where(d, 5, &f), rest = Where(d, -1, &r);
        return rest[id].ground.map * now[id].ground.map.Inverse();
    };
    sg::Frame f, g;
    const sg::Document before = Read(m);
    const sg::Place was = Where(before, 5, &f)[L"p"];
    const sg::Point held = was.Pivot();
    const double angle = Angle(was);
    CHECK(angle > 30);
    app::scenedrag::Drag drag;
    drag.ids = {L"p"};
    drag.from = held, drag.to = {held.x + 25, held.y - 10};
    const edit::Result moved = edit::Drag(m, m, canvas, drag);
    CHECK(moved);
    if (!moved) return;
    const sg::Document d1 = Read(*moved.moment);
    const sg::Point now = Where(d1, 5, &g)[L"p"].Pivot();
    std::printf("  dragged by 25, -10: went %.3f, %.3f\n", now.x - held.x, now.y - held.y);
    CHECK(std::abs(now.x - held.x - 25) < 0.01 && std::abs(now.y - held.y + 10) < 0.01);
    // Turned by a quarter about its pivot.
    drag.kind = app::scenedrag::Kind::Turn;
    drag.from = {held.x + 40, held.y}, drag.to = {held.x, held.y + 40};
    const edit::Result turned = edit::Drag(m, m, canvas, drag);
    CHECK(turned);
    if (!turned) return;
    const sg::Document d2 = Read(*turned.moment);
    CHECK(std::abs(std::remainder(Angle(Where(d2, 5, &g)[L"p"]) - angle - 90, 360)) < 0.01);
    // Sized by its right side: that goes with the pointer.
    drag.kind = app::scenedrag::Kind::Size;
    drag.handle = L"e";
    const auto side = [](const sg::Place &p) { return p.map({p.box.w, p.box.h / 2}); };
    const sg::Point along = was.map.Step({20, 0});
    drag.from = side(was), drag.to = {drag.from.x + along.x, drag.from.y + along.y};
    const edit::Result sized = edit::Drag(m, m, canvas, drag);
    CHECK(sized);
    if (!sized) return;
    const sg::Document d3 = Read(*sized.moment);
    CHECK(Apart(side(Where(d3, 5, &g)[L"p"]), drag.to) < 0.01);
}

// The theme built of a project leaves out what is hidden, but not what something that is seen is attached to.
TEST(ThemeBuiltKeepsWhatLayersAreAttachedTo) {
    const std::string host = "<layer id=\"f\" source=\"face\" rig=\"bones\" hidden=\"true\" x=\"60\"><bone id=\"head\" rotation=\"9\"/><wave property=\"y\" amplitude=\"20\" period=\"3\"/>"
                             "<wave property=\"opacity\" amplitude=\"0.2\" period=\"3\"/><effect id=\"glow-1\" type=\"glow\"/><wave property=\"glow-1.strength\" amplitude=\"0.2\" period=\"3\"/></layer>";
    const std::string seen = "<layer id=\"p\" source=\"part\" attach=\"f/head\"/>", gone = "<layer id=\"q\" source=\"part\" attach=\"f/head\" hidden=\"true\"/>";
    const auto built = [&](const std::string &body) {
        sg::Document d;
        CHECK(Parses(edit::Built(Project(body), Own).document, &d));
        return d;
    };
    const auto same = [&](const std::string &body) {
        const sg::Document was = Read(Project(body)), now = built(body);
        double most = 0;
        for (const double t : {0.0, 0.8, 2.1}) {
            sg::Frame f, g;
            auto there = Where(now, t, &g);
            most = std::max(most, Apart(Where(was, t, &f)[L"p"], there[L"p"]));
            for (const auto &[id, p] : there) CHECK(id == L"p" || id == L"back" || p.hidden);
        }
        return most < 1e-6;
    };
    CHECK(same(kBack + host + seen));
    CHECK(same(kBack + "<group id=\"g\" x=\"20\" scale=\"0.7\" hidden=\"true\"><wave property=\"x\" amplitude=\"9\" period=\"5\"/>" + host + "<fill id=\"w\" width=\"300\" height=\"250\"/></group>" + seen));
    const sg::Document kept = built(kBack + host + seen);
    CHECK(Find(kept.nodes, L"f") && Find(kept.nodes, L"f")->effects.empty() && Find(kept.nodes, L"f")->motions.size() == 1);
    // With nothing seen on it, it goes as any other.
    CHECK(!Find(built(kBack + host + gone + "<layer id=\"p\" source=\"part\"/>").nodes, L"f"));
}
