// Layers of a scene bent by bones: what the format takes and refuses, the rigs checked against the document,
// and bent layers drawn by the renderer scene.exe runs, here on WARP, and while a scene is being made.
#include "check.h"
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include "animelogon/rig.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenelive.h"
#include "animelogon/scenestage.h"
#include "animelogon/text.h"
#include "animelogon/scenehost.h"
#include "heldpictures.h"
#include "project_box.h"
#include "renderer.h"
#include "sceneedit.h"
#include "texencode.h"
using namespace animelogon;
using Microsoft::WRL::ComPtr;
namespace sg = animelogon::scenegraph;
namespace sd = animelogon::scenedraft;
namespace {

// --- A head of hair: a grey cap and, three pixels apart, a red and a blue strand, their edges soft. ---

constexpr int kWidth = 120, kHeight = 160;
double Soft(double x, double y, double l, double t, double r, double b) {
    return std::clamp(std::min({x - l, r - x, y - t, b - y}) + 0.5, 0.0, 1.0);
}
uint32_t Hair(double x, double y) {
    const double cap = Soft(x, y, 10, 8, 110, 50), red = Soft(x, y, 16, 40, 58, 150), blue = Soft(x, y, 61, 40, 104, 150);
    const uint32_t colour = y < 48 ? 0x808080 : x < 59.5 ? 0xE02010 : 0x1030E0;
    return (uint32_t)std::lround(255 * std::max({cap, red, blue})) << 24 | colour;
}
std::vector<uint8_t> HairPixels(int scale = 1) {
    std::vector<uint8_t> bgra((size_t)kWidth * kHeight * scale * scale * 4);
    for (int y = 0; y < kHeight * scale; ++y)
        for (int x = 0; x < kWidth * scale; ++x) {
            const uint32_t c = Hair((x + 0.5) / scale, (y + 0.5) / scale);
            uint8_t *p = &bgra[((size_t)y * kWidth * scale + x) * 4];
            p[0] = (uint8_t)c, p[1] = (uint8_t)(c >> 8), p[2] = (uint8_t)(c >> 16), p[3] = (uint8_t)(c >> 24);
        }
    return bgra;
}
std::vector<rig::Bone> HairBones() {
    std::vector<rig::Bone> b{{L"cap", -1, 20. / kWidth, 24. / kHeight, 100. / kWidth, 24. / kHeight, true}};
    for (int s = 0; s < 2; ++s)
        for (int i = 0; i < 4; ++i)
            b.push_back({(s ? L"blue-" : L"red-") + std::to_wstring(i + 1), i ? (int)b.size() - 1 : 0, (s ? 82. : 37.) / kWidth, (50. + i * 25) / kHeight,
                         (s ? 82. : 37.) / kWidth, (75. + i * 25) / kHeight});
    return b;
}
const std::vector<uint8_t> &HairRig() {
    static const std::vector<uint8_t> file = [] {
        sd::Pixels p{sd::Format::Color, kWidth, kHeight, HairPixels()};
        const auto bones = HairBones();
        rig::MeshOptions options;
        options.spacing = 1.0 / 30;
        rig::Mesh mesh;
        rig::Rig r;
        std::wstring why;
        CHECK(rig::BuildMesh(p, nullptr, &bones, options, &mesh, &why) && rig::Bind(mesh, bones, &r, &why));
        return rig::Write(r);
    }();
    return file;
}

// The same rig with two shapes: "lean" takes the blue strand over to the right, gradually from 45 pixels down to 75 and
// by 20 pixels below; "lift" raises the red strand's lower end by 10 pixels.
const std::vector<uint8_t> &ShapedRig() {
    static const std::vector<uint8_t> file = [] {
        rig::Rig r;
        CHECK(rig::Read(HairRig().data(), HairRig().size(), &r, nullptr));
        const double across = (double)r.mesh.width / kWidth, down = (double)r.mesh.height / kHeight;  // units a pixel
        rig::Shape lean{L"lean", {}}, lift{L"lift", {}};
        for (size_t v = 0; v < r.mesh.vertices.size(); ++v) {
            const double x = r.mesh.vertices[v].x / across, y = r.mesh.vertices[v].y / down;
            const auto dx = (int16_t)std::lround(std::clamp((y - 45) / 30, 0.0, 1.0) * 20 * across);
            if (x > 59.5 && dx) lean.moves.push_back({(uint16_t)v, dx, 0});
            if (x < 59.5 && y > 100) lift.moves.push_back({(uint16_t)v, 0, (int16_t)std::lround(-10 * down)});
        }
        r.shapes = {lean, lift};
        return rig::Write(r);
    }();
    return file;
}

// --- Reading ---

const std::string kAssets =
    "<image id=\"hair\" file=\"hair.tex\"/><image id=\"other\" file=\"other.tex\"/><frames id=\"blink\"><frame file=\"hair.tex\"/></frames>"
    "<mask id=\"tip\" file=\"tip.tex\"/><rig id=\"bones\" file=\"rigs/hair.rig\"/>";
std::string Scene(const std::string &body, const std::string &settings = "", const std::string &assets = kAssets, int w = kWidth, int h = kHeight) {
    return "<scene format=\"2\" name=\"t\" width=\"" + std::to_string(w) + "\" height=\"" + std::to_string(h) + "\">" +
           (settings.empty() ? "" : "<settings>" + settings + "</settings>") + "<assets>" + assets + "</assets>" + body + "</scene>";
}
std::string Layer(const std::string &inside, const std::string &attributes = "") {
    return "<layer id=\"l\" source=\"hair\" rig=\"bones\"" + attributes + ">" + inside + "</layer>";
}
bool Parses(const std::string &text, sg::Document *d = nullptr, std::wstring *why = nullptr) {
    sg::Document own;
    std::wstring reason;
    const bool ok = sg::Parse(text, sg::Mode::Package, d ? d : &own, &reason);
    if (why) *why = reason;
    return ok;
}

// --- Drawing ---

struct Shot {
    int width = 0, height = 0;
    std::vector<uint8_t> bgra;
    // Red, green, blue.
    std::array<int, 3> At(double x, double y) const {
        const uint8_t *p = &bgra[((size_t)y * width + (size_t)x) * 4];
        return {p[2], p[1], p[0]};
    }
};
int Furthest(const Shot &a, const Shot &b) {
    if (a.bgra.size() != b.bgra.size() || a.bgra.empty()) return 999;
    int most = 0;
    for (size_t i = 0; i < a.bgra.size(); ++i) most = std::max(most, std::abs(a.bgra[i] - b.bgra[i]));
    return most;
}
struct Stage {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    scene::Files files;
    Stage() {
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
        Hair(1, false);
        files.push_back({L"rigs/hair.rig", HairRig()});
        // Lets through the red strand's lower end.
        Mask(L"tip.tex", [](int x, int y) { return x < 60 && y >= 110; });
    }
    void Put(const std::wstring &name, std::vector<uint8_t> bytes) {
        for (auto &f : files) if (f.name == name) { f.bytes = std::move(bytes); return; }
        files.push_back({name, std::move(bytes)});
    }
    // The picture `scale` times as large; with `cut`, without its empty margins.
    void Hair(int scale, bool cut) {
        const auto bgra = HairPixels(scale);
        const uint32_t w = kWidth * scale, h = kHeight * scale;
        scene::PictureRegion region{w, h, 8u * scale, 4u * scale, 104u * scale, 148u * scale};
        std::vector<uint8_t> tex;
        std::wstring why;
        if (!cut) CHECK(scene::EncodeTexture(device.Get(), bgra.data(), w, h, (size_t)w * 4, scene::TextureKind::Exact, &tex, &why));
        else CHECK(scene::EncodeTexture(device.Get(), bgra.data() + ((size_t)region.y * w + region.x) * 4, region.width, region.height, (size_t)w * 4,
                                        scene::TextureKind::Exact, &tex, &why, &region));
        Put(L"hair.tex", tex);
        Put(L"other.tex", tex);
    }
    void Mask(const std::wstring &name, const std::function<bool(int, int)> &white) {
        std::vector<uint8_t> bgra((size_t)kWidth * kHeight * 4, 255), tex;
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x)
                if (!white(x, y)) memset(&bgra[((size_t)y * kWidth + x) * 4], 0, 3);
        std::wstring why;
        CHECK(scene::EncodeTexture(device.Get(), bgra.data(), kWidth, kHeight, kWidth * 4, scene::TextureKind::Mask, &tex, &why));
        Put(name, tex);
    }
    bool Import(const std::string &xml, scene::Files *library, std::wstring *why) {
        scene::Files package = files;
        package.push_back({L"scene.xml", {xml.begin(), xml.end()}});
        return scene::Import(device.Get(), package, library, why);
    }
    ComPtr<ID3D11Texture2D> Output(int w, int h, bool read) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
        if (read) d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        else d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> t;
        device->CreateTexture2D(&d, nullptr, &t);
        return t;
    }
    Shot Frame(scene::Renderer &renderer, int w, int h, double time, const sg::Values &values = {}, float scale = 1) {
        const auto output = Output(w, h, false), staging = Output(w, h, true);
        scene::Inputs in;
        in.data.time = time;
        in.values = values;
        float ms = 0;
        std::wstring why;
        Shot p;
        if (!renderer.Draw(in, nullptr, output.Get(), scale, &ms, &why)) { std::wprintf(L"    %s\n", why.c_str()); return p; }
        context->CopyResource(staging.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return p;
        p.width = w, p.height = h;
        p.bgra.resize((size_t)w * h * 4);
        for (int y = 0; y < h; ++y) memcpy(&p.bgra[(size_t)y * w * 4], (uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
        context->Unmap(staging.Get(), 0);
        return p;
    }
    Shot Draw(const std::string &xml, int w = kWidth, int h = kHeight, double time = 0, int videoMemory = 0, uint32_t *reduced = nullptr) {
        scene::Files library;
        scene::Renderer renderer;
        std::wstring why;
        if (!Import(xml, &library, &why) || !renderer.Open(device.Get(), library, w, h, videoMemory, &why)) {
            std::wprintf(L"    %s\n", why.c_str());
            return {};
        }
        if (reduced) *reduced = renderer.ReducedLevels();
        return Frame(renderer, w, h, time);
    }
};
// The same scene without its rig.
std::string Stiff(std::string xml) {
    const size_t at = xml.find(" rig=\"bones\"");
    return xml.erase(at, 12);
}
const std::string kBack = "<fill color=\"#204028\"/>";
}  // namespace

TEST(SceneRigsAreRead) {
    sg::Document d;
    std::wstring why;
    const std::string settings = "<number id=\"wind\" label=\"Wind\" min=\"0\" max=\"40\" step=\"1\" default=\"20\"/>"
                                 "<number id=\"times\" label=\"Swings\" min=\"1\" max=\"5\" step=\"1\" default=\"3\"/>";
    const std::string text = Scene(
        Layer("<bone id=\"red-1\" rotation=\"4\" scale-x=\"1.5\"><sway strength=\"$wind\" period=\"12\" swings=\"$times\" lag=\"0.2\" seed=\"7\"/>"
              "<wave property=\"rotation\" amplitude=\"3\" period=\"4\"/><drive property=\"sway.lean\" by=\"audio.bass\" from=\"0\" to=\"10\"/></bone>"
              "<bone id=\"blue-1\" x=\"0.1\"><drive property=\"scale-y\" by=\"audio.level\" from=\"1\" to=\"2\"/></bone>"),
        settings);
    CHECK(Parses(text, &d, &why));
    CHECK(sg::Write(d) == xml::Write(d.xml) && Parses(sg::Write(d)));
    // As deep as anything can be.
    CHECK(Parses(Scene("<group><group><group><group>" + Layer("<bone id=\"a\"><keys property=\"rotation\" duration=\"1\"><key at=\"0\" value=\"1\"/></keys></bone>") +
                       "</group></group></group></group>")));
    const sg::Node &n = d.nodes[0];
    CHECK(n.bones.size() == 2 && n.bones[0].sways && n.bones[0].motions.size() == 2 && !n.bones[1].sways);
    CHECK(sg::Moves(d) && sg::ReadsSound(d));
    // As the library names it.
    sg::Document stored;
    CHECK(sg::Stored(d, &stored, &why) && stored.FindAsset(L"bones")->files[0] == L"rigs/bones.rig");
    const auto files = sg::LibraryFiles(stored);
    CHECK(std::count(files.begin(), files.end(), L"rigs/bones.rig") == 1);
    // At a moment: settings, motions and sound go in.
    sg::Inputs in;
    in.time = 1;
    in.audio = {0.5, 0.2, 0, 0};
    in.audioSmoothed = {in.audio, in.audio};
    const sg::Frame f = sg::Evaluate(d, {{L"wind", L"30"}}, in);
    CHECK(f.nodes[0].rig == L"bones" && f.nodes[0].bones.size() == 2);
    const sg::PlacedBone &red = f.nodes[0].bones[0], &blue = f.nodes[0].bones[1];
    CHECK(std::abs(red.pose.rotation - 7) < 1e-4 && red.pose.scaleX == 1.5 && red.pose.scaleY == 1);
    CHECK(red.sways && red.sway.strength == 30 && red.sway.swings == 3 && std::abs(red.sway.lean - 2) < 1e-5 && red.sway.seed == 7);
    CHECK(std::abs(blue.pose.x - 0.1) < 1e-6 && std::abs(blue.pose.scaleY - 1.5) < 1e-6 && !blue.sways);
    // At rest: held as written, and nothing sways.
    const sg::Frame rest = sg::AtRest(d);
    CHECK(rest.nodes[0].bones[0].pose.rotation == 4 && !rest.nodes[0].bones[0].sways && rest.nodes[0].bones[1].pose.scaleY == 1);
    // The pose of every bone, in the rig's order, the sway on what hangs from its bone.
    rig::Rig r;
    CHECK(rig::Read(HairRig().data(), HairRig().size(), &r, &why));
    const auto pose = sg::PoseOf(f.nodes[0], r, in.time);
    std::vector<rig::BonePose> sway;
    rig::AddSway(r.bones, 1, red.sway, in.time, &sway);
    CHECK(pose.size() == 9 && pose[0].rotation == 0 && std::abs(pose[1].rotation - red.pose.rotation - sway[1].rotation) < 1e-12);
    CHECK(pose[4].rotation == sway[4].rotation && pose[4].rotation != 0 && pose[5].x == blue.pose.x && pose[6].rotation == 0);
    // A scene whose bones are only held does not move. One that draws them larger keeps more of the picture.
    CHECK(Parses(Scene(Layer("<bone id=\"red-1\" rotation=\"4\"/>")), &d) && !sg::Moves(d) && !sg::ReadsSound(d));
    const auto most = [&](const std::string &inside) {
        CHECK(Parses(Scene(Layer(inside)), &d));
        return sg::MostScreenPixels(d, [](const std::wstring &) { return sg::Size{1200, 1600}; }, {{kWidth * 4., kHeight * 4.}})[L"hair.tex"];
    };
    const double plain = most("");
    CHECK(plain > 0 && most("<bone id=\"red-1\" scale-x=\"2\"/><bone id=\"red-2\" scale-y=\"3\"/>") > plain * 5.9);
    CHECK(most("<bone id=\"red-1\"><wave property=\"scale-x\" amplitude=\"0.5\" period=\"2\"/></bone>") > plain * 1.4);
}

TEST(SceneRigsAreRefusedWhereTheyCannotBe) {
    const auto refused = [](const std::string &body, const wchar_t *says, const std::string &settings = "", const std::string &assets = kAssets) {
        std::wstring why;
        const bool ok = !Parses(Scene(body, settings, assets), nullptr, &why) && why.find(says) != std::wstring::npos;
        if (!ok) std::wprintf(L"    said: %s\n", why.c_str());
        return ok;
    };
    CHECK(refused("<layer source=\"hair\" rig=\"hair\"/>", L"not a <rig>") && refused("<layer source=\"hair\" rig=\"none\"/>", L"not a <rig>"));
    CHECK(refused("<layer source=\"hair\"><bone id=\"red-1\"/></layer>", L"with a rig") && refused("<fill rig=\"bones\"/>", L"does not take rig"));
    CHECK(refused(Layer("<bone/>"), L"its id") && refused(Layer("<bone id=\"a\"/><bone id=\"a\"/>"), L"one <bone>"));
    CHECK(refused(Layer("<bone id=\"a\" opacity=\"1\"/>"), L"does not take opacity") && refused(Layer("<bone id=\"a\" scale-x=\"-1\"/>"), L"invalid value"));
    CHECK(refused(Layer("<bone id=\"a\"><effect type=\"blur\"/></bone>"), L"cannot hold effect"));
    CHECK(refused(Layer("<bone id=\"a\"><sway/><sway/></bone>"), L"one <sway>") && refused(Layer("<bone id=\"a\"><sway swings=\"1.5\"/></bone>"), L"invalid value"));
    CHECK(refused(Layer("<bone id=\"a\"><sway speed=\"1\"/></bone>"), L"does not take speed"));
    CHECK(refused(Layer("<bone id=\"a\"><wave property=\"sway.strength\" amplitude=\"1\" period=\"1\"/></bone>"), L"not an animated"));
    CHECK(refused(Layer("<bone id=\"a\"><sway/><wave property=\"sway.period\" amplitude=\"1\" period=\"1\"/></bone>"), L"not an animated"));
    CHECK(refused(Layer("<wave property=\"red-1.rotation\" amplitude=\"1\" period=\"1\"/>"), L"not an animated"));
    // The picture is one the rig can have been made over: the author's, not the person's.
    CHECK(refused("<layer source=\"$own\" rig=\"bones\"/>", L"scene's own", "<image id=\"own\" label=\"Yours\" default=\"hair\"/>"));
    CHECK(refused("<layer source=\"film\" rig=\"bones\"/>", L"scene's own", "", kAssets + "<video id=\"film\" file=\"a.mp4\"/>"));
    CHECK(Parses(Scene("<layer source=\"blink\" rig=\"bones\"/>")));
    CHECK(Parses(Scene("<layer source=\"$which\" rig=\"bones\"/>", "<choice id=\"which\" label=\"Dress\" default=\"hair\"><option value=\"hair\" label=\"A\"/>"
                                                                  "<option value=\"other\" label=\"B\"/></choice>")));
    std::string many;
    for (int i = 0; i < 9; ++i) many += "<rig id=\"r" + std::to_string(i) + "\" file=\"r" + std::to_string(i) + ".rig\"/>";
    CHECK(refused("<fill/>", L"too many rigs", "", many) && refused("<fill/>", L"invalid file name", "", "<rig id=\"a\" file=\"a.png\"/>"));
}

TEST(SceneRigsMustHaveTheBonesTheirLayersName) {
    sg::Document d;
    std::wstring why;
    CHECK(Parses(Scene("\n\n" + Layer("\n<bone id=\"red-1\"/>\n<bone id=\"green-1\"/>")), &d));
    std::vector<uint8_t> file = HairRig();
    const auto read = [&](const std::wstring &name, std::vector<uint8_t> *bytes) {
        CHECK(name == L"rigs/hair.rig");
        *bytes = file;
        return !file.empty();
    };
    sg::Rigs rigs;
    CHECK(!sg::ReadRigs(d, read, &rigs, &why) && why.find(L"line 5") == 0 && why.find(L"green-1") != std::wstring::npos && rigs.empty());
    CHECK(Parses(Scene("<group>" + Layer("<bone id=\"red-1\"/><bone id=\"blue-4\"/>") + "</group>"), &d));
    CHECK(sg::ReadRigs(d, read, &rigs, &why) && rigs.at(L"bones")->bones.size() == 9);
    file[0] ^= 1;
    CHECK(!sg::ReadRigs(d, read, &rigs, &why) && why.find(L"not a rig") != std::wstring::npos);
    file.clear();
    CHECK(!sg::ReadRigs(d, read, &rigs, &why) && why.find(L"missing") != std::wstring::npos && !sg::CheckRigs(d, {}, &why));
    // So many vertices together, however few each has.
    std::string assets;
    sg::Rigs large;
    auto r = std::make_shared<rig::Rig>();
    r->mesh.vertices.resize(rig::kMaxVertices);
    for (int i = 0; i < 5; ++i) {
        const std::string id = "r" + std::to_string(i);
        assets += "<rig id=\"" + id + "\" file=\"" + id + ".rig\"/>";
        large[FromUtf8(id)] = r;
    }
    CHECK(Parses(Scene("<fill/>", "", assets), &d) && !sg::CheckRigs(d, large, &why) && why.find(L"too many vertices") != std::wstring::npos);
}

TEST(SceneLayerWithARigAtRestLooksAsWithout) {
    Stage s;
    const auto same = [&](const char *what, const std::string &xml, int w = kWidth, int h = kHeight, int memory = 0, uint32_t *reduced = nullptr) {
        const Shot bent = s.Draw(xml, w, h, 0.3, memory, reduced), plain = s.Draw(Stiff(xml), w, h, 0.3, memory);
        const int off = Furthest(bent, plain);
        if (off > 2) std::printf("    %s: %d\n", what, off);
        return off <= 2;
    };
    const std::string layer = Layer("");
    for (int scale : {1, 4})
        for (bool cut : {false, true}) {
            s.Hair(scale, cut);
            CHECK(same("as it is", Scene(kBack + layer)));
            CHECK(same("larger", Scene(kBack + layer), kWidth * 3, kHeight * 3));
            CHECK(same("smaller", Scene(kBack + layer), 41, 55));
            CHECK(same("turned", Scene(kBack + Layer("", " x=\"20\" y=\"10\" width=\"70\" rotation=\"33\" scale-x=\"1.2\""))));
            CHECK(same("half there", Scene(kBack + Layer("", " opacity=\"0.5\""))));
            CHECK(same("as light", Scene(kBack + Layer("", " blend=\"add\" opacity=\"0.7\""))));
            CHECK(same("masked", Scene(kBack + Layer("", " mask=\"tip\""))));
            CHECK(same("coloured", Scene(kBack + Layer("<effect type=\"tint\" color=\"#00FF00\" mask=\"tip\"/>"))));
            CHECK(same("glowing", Scene(kBack + Layer("<effect type=\"grade\" brightness=\"0.2\"/><effect type=\"glow\" threshold=\"0\" radius=\"0.1\" mask=\"tip\"/>"
                                                      "<effect type=\"tint\" color=\"#FFFF00\" amount=\"0.5\"/>"))));
            CHECK(same("blurred", Scene(kBack + Layer("<effect type=\"blur\" radius=\"0.03\"/>", " opacity=\"0.8\""))));
            CHECK(same("filling", Scene(Layer("<effect type=\"blur\" radius=\"0.03\"/>", " full=\"true\"")), 200, 100));
            CHECK(same("in a group", Scene(kBack + "<group opacity=\"0.6\" rotation=\"10\"><effect type=\"grade\" saturation=\"0\"/>" + layer + "</group>")));
        }
    // With less of the picture in video memory than it has.
    uint32_t reduced = 0;
    s.Hair(8, true);
    CHECK(same("reduced", Scene(kBack + layer), kWidth * 4, kHeight * 4, 10, &reduced) && reduced > 0);
}

TEST(SceneLayerIsBentByItsBones) {
    Stage s;
    const std::string stage = "<fill color=\"#000000\"/>";
    // The blue strand bent out to the right, past the layer's box, on a stage twice as wide.
    const auto wide = [&](const std::string &inside, const std::string &attributes = "", const std::string &behind = "<fill color=\"#000000\"/>") {
        return Scene(behind + Layer(inside, attributes), "", kAssets, kWidth * 2, kHeight);
    };
    const std::string out = "<bone id=\"blue-1\" rotation=\"-60\"/>", across = "<bone id=\"blue-1\" rotation=\"50\"/>";
    const Shot p = s.Draw(wide(out), kWidth * 2, kHeight);
    CHECK(p.At(140, 90)[2] > 200 && p.At(140, 90)[0] < 40);               // outside the box, and drawn
    CHECK(p.At(82, 140) == (std::array<int, 3>{0, 0, 0}));               // where it was
    CHECK(p.At(37, 100)[0] > 200 && p.At(60, 20)[0] == 128);             // the red strand and the cap stay
    // Over the red strand, at half its opacity, it does not let that through.
    const Shot crossed = s.Draw(wide(across), kWidth * 2, kHeight), faint = s.Draw(wide(across, " opacity=\"0.5\""), kWidth * 2, kHeight);
    int compared = 0;
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth * 2; ++x) {
            const auto a = crossed.At(x, y), b = faint.At(x, y);
            for (int c = 0; c < 3; ++c) CHECK(std::abs(a[c] - 2 * b[c]) <= 3);
            compared += x < 55 && a[2] > 200;
        }
    CHECK(compared > 200);
    // Multiplied into white by the whole of it, and not once for each strand.
    const Shot dark = s.Draw(wide(across, " blend=\"multiply\"", "<fill color=\"#FFFFFF\"/>"), kWidth * 2, kHeight);
    const Shot over = s.Draw(wide(across, "", "<fill color=\"#FFFFFF\"/>"), kWidth * 2, kHeight);
    CHECK(Furthest(dark, over) <= 3);
}

// Hair that the picture's side cuts off does not come away from there.
TEST(SceneBentLayerStaysAtTheSideThatCutsItOff) {
    Stage s;
    sd::Pixels pixels{sd::Format::Color, kWidth, kHeight, std::vector<uint8_t>((size_t)kWidth * kHeight * 4)};
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < 60; ++x) memset(&pixels.bytes[((size_t)y * kWidth + x) * 4], 255, 4);
    const std::vector<rig::Bone> bones{{L"top", -1, .2, 0, .2, .1, true}, {L"lock", 0, .2, .1, .2, .5}, {L"end", 1, .2, .5, .2, .95}};
    rig::MeshOptions options;
    options.spacing = 1.0 / 30;
    rig::Mesh mesh;
    rig::Rig r;
    std::wstring why;
    CHECK(rig::BuildMesh(pixels, nullptr, &bones, options, &mesh, &why) && rig::Bind(mesh, bones, &r, &why));
    std::vector<uint8_t> tex;
    CHECK(scene::EncodeTexture(s.device.Get(), pixels.bytes.data(), kWidth, kHeight, kWidth * 4, scene::TextureKind::Exact, &tex, &why));
    s.Put(L"hair.tex", tex);
    s.Put(L"rigs/hair.rig", rig::Write(r));
    const std::string black = "<fill color=\"#000000\"/>", blown = "<bone id=\"lock\" rotation=\"-25\"/>";
    // The last pixel may let a little through where the mesh is pressed together.
    const auto gaps = [](const Shot &p, int x) {
        int n = 0;
        for (int y = 0; y < p.height; ++y) n += p.At(x, y)[0] < 215;
        return n;
    };
    for (const std::string &more : {std::string(), std::string("<effect type=\"grade\"/>"), std::string("<effect type=\"glow\" strength=\"0\"/>")})
        for (const std::string &place : {std::string(" full=\"true\""), std::string(" x=\"0\" y=\"0\"")}) {
            const Shot p = s.Draw(Scene(black + Layer(blown + more, place)));
            CHECK(p.width == kWidth && gaps(p, 0) == 0 && gaps(p, 2) == 0);
            // Its other side has swung out.
            CHECK(p.width == kWidth && p.At(75, 120)[0] > 250 && p.At(75, 10)[0] == 0);
        }
    // In the middle of the stage it swings whole.
    const Shot apart = s.Draw(Scene(black + Layer(blown, " x=\"60\" y=\"0\""), "", kAssets, kWidth * 2, kHeight), kWidth * 2, kHeight);
    CHECK(apart.width == kWidth * 2 && gaps(apart, 62) > 60);
}

TEST(SceneEffectsGoWithTheBentLayer) {
    Stage s;
    const auto wide = [&](const std::string &inside) {
        return s.Draw(Scene("<fill color=\"#000000\"/>" + Layer(inside, " x=\"60\""), "", kAssets, kWidth * 2, kHeight), kWidth * 2, kHeight);
    };
    const std::string bend = "<bone id=\"red-1\" rotation=\"50\"/>";  // the red strand, out to the left
    const std::string green = "<effect type=\"tint\" color=\"#00FF00\" mask=\"tip\"/>";
    const std::string glow = "<effect type=\"glow\" threshold=\"0\" radius=\"0.3\" strength=\"3\" mask=\"tip\"/>";
    const auto greenest = [](const Shot &p) {
        double x = 0, y = 0, sum = 0;
        for (int py = 0; py < p.height; ++py)
            for (int px = 0; px < p.width; ++px) {
                const auto c = p.At(px, py);
                const double g = std::max(0, c[1] - std::max(c[0], c[2]) - 10);
                x += g * px, y += g * py, sum += g;
            }
        return sum > 0 ? std::make_pair(x / sum, y / sum) : std::make_pair(-1.0, -1.0);
    };
    // What is painted on the strand's end is at its end, wherever that is.
    const auto tip = [&] {
        rig::Rig r;
        CHECK(rig::Read(HairRig().data(), HairRig().size(), &r, nullptr));
        std::vector<rig::BonePose> pose(r.bones.size());
        pose[1].rotation = 50;
        std::vector<rig::Place> places(r.mesh.vertices.size());
        rig::Deform(r, rig::Solve(r, pose), places.data());
        double x = 0, y = 0, n = 0;
        for (size_t v = 0; v < places.size(); ++v)
            if (r.mesh.vertices[v].y * 160. / r.mesh.height > 112 && r.mesh.vertices[v].x * 120. / r.mesh.width < 59) x += places[v].x * 120 + 60, y += places[v].y * 160, ++n;
        return std::make_pair(x / n, y / n);
    }();
    const auto at = greenest(wide(bend + green)), rest = greenest(wide(green));
    CHECK(std::abs(at.first - tip.first) < 5 && std::abs(at.second - tip.second) < 5 && std::abs(rest.first - 97) < 3 && std::abs(rest.second - 130) < 3);
    // Light comes from there too, and goes past the strand's outline into the black around it.
    const Shot lit = wide(bend + glow), dull = wide(bend);
    double lightX = 0, lightY = 0, light = 0;
    int around = 0;
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth * 2; ++x) {
            if (dull.At(x, y) != std::array<int, 3>{0, 0, 0}) continue;
            const double v = lit.At(x, y)[0];
            lightX += v * x, lightY += v * y, light += v, around += v > 25;
        }
    CHECK(around > 500 && std::abs(lightX / light - tip.first) < 15 && std::abs(lightY / light - tip.second) < 15);
    // A group with an effect has room for what swings out of it.
    const std::string group = "<group x=\"60\"><effect type=\"grade\" brightness=\"0\"/>" + Layer(bend) + "</group>";
    const Shot grouped = s.Draw(Scene("<fill color=\"#000000\"/>" + group, "", kAssets, kWidth * 2, kHeight), kWidth * 2, kHeight);
    CHECK(Furthest(grouped, dull) <= 3 && dull.At(30, 110)[0] > 100);
}

TEST(SceneBentLayerIsAFunctionOfTheMoment) {
    Stage s;
    const std::string xml = Scene(kBack + Layer("<effect type=\"grade\" brightness=\"0.1\"/><effect id=\"g\" type=\"glow\" threshold=\"0.2\"/>"
                                                "<bone id=\"red-1\"><sway strength=\"$wind\" period=\"3\"/></bone>",
                                                " opacity=\"0.9\""),
                                  "<number id=\"wind\" label=\"Wind\" min=\"0\" max=\"40\" step=\"1\" default=\"20\"/>");
    scene::Files library;
    scene::Renderer one, other;
    std::wstring why;
    CHECK(s.Import(xml, &library, &why) && one.Open(s.device.Get(), library, kWidth, kHeight, 0, &why) && other.Open(s.device.Get(), library, kWidth, kHeight, 0, &why));
    const Shot first = s.Frame(one, kWidth, kHeight, 0.4);
    const Shot later = s.Frame(one, kWidth, kHeight, 1.1), again = s.Frame(one, kWidth, kHeight, 0.4);
    CHECK(Furthest(first, later) > 20 && Furthest(first, again) == 0);
    // Whatever was let go of in between, or drawn at another resolution, or with other values, is made again.
    one.Trim();
    CHECK(Furthest(s.Frame(one, kWidth, kHeight, 1.1), later) == 0);
    s.Frame(one, kWidth, kHeight, 1.1, {}, 0.5f);
    CHECK(Furthest(s.Frame(one, kWidth, kHeight, 0.4), first) == 0);
    CHECK(Furthest(s.Frame(one, kWidth, kHeight, 0.4, {{L"wind", L"0"}}), first) > 10);
    CHECK(Furthest(s.Frame(one, kWidth, kHeight, 0.4), first) == 0 && Furthest(s.Frame(other, kWidth, kHeight, 1.1), later) == 0);
    // The end of the period is its beginning.
    CHECK(Furthest(s.Frame(one, kWidth, kHeight, 3), s.Frame(other, kWidth, kHeight, 0)) == 0);
}

// A frame is drawn again when nothing in it but how much of a shape shows has changed.
TEST(SceneShapeMovesByItself) {
    Stage s;
    s.Put(L"rigs/hair.rig", ShapedRig());
    const std::string lean = "<shape id=\"lean\"><keys property=\"weight\"><key at=\"0\" value=\"0\"/><key at=\"2\" value=\"1\"/></keys></shape>";
    for (const std::string &body : {Layer(lean), "<group><effect type=\"grade\" brightness=\"0.05\"/>" + Layer(lean) + "</group>"}) {
        scene::Files library;
        scene::Renderer one, other;
        std::wstring why;
        CHECK(s.Import(Scene(body), &library, &why) && one.Open(s.device.Get(), library, kWidth, kHeight, 0, &why) &&
              other.Open(s.device.Get(), library, kWidth, kHeight, 0, &why));
        const Shot first = s.Frame(one, kWidth, kHeight, 0), later = s.Frame(one, kWidth, kHeight, 1.5);
        CHECK(Furthest(first, later) > 20 && Furthest(s.Frame(other, kWidth, kHeight, 1.5), later) == 0 && Furthest(s.Frame(one, kWidth, kHeight, 0), first) == 0);
    }
}

TEST(SceneRigsAreImportedAndImportedAgain) {
    Stage s;
    const std::string xml = Scene(Layer("<bone id=\"red-1\"><sway/></bone>"));
    scene::Files library, second;
    std::wstring why;
    CHECK(s.Import(xml, &library, &why));
    const auto *r = sg::Find(library, L"rigs/bones.rig");
    CHECK(r && r->bytes == HairRig());
    CHECK(scene::Import(s.device.Get(), library, &second, &why) && second.size() == library.size());
    for (size_t i = 0; i < library.size() && i < second.size(); ++i) CHECK(library[i].name == second[i].name && library[i].bytes == second[i].bytes);
    // Refused, saying why: a bone the rig does not have, a rig that is none, one for another shape.
    CHECK(!s.Import(Scene(Layer("<bone id=\"tail\"/>")), &library, &why) && why.find(L"tail") != std::wstring::npos);
    const std::string square = "<image id=\"hair\" file=\"square.tex\"/><rig id=\"bones\" file=\"rigs/hair.rig\"/>";
    std::vector<uint8_t> grey(64 * 64 * 4, 128), tex;
    CHECK(scene::EncodeTexture(s.device.Get(), grey.data(), 64, 64, 64 * 4, scene::TextureKind::Exact, &tex, &why));
    s.Put(L"square.tex", tex);
    CHECK(!s.Import(Scene(Layer(""), "", square), &library, &why) && why.find(L"another shape") != std::wstring::npos);
    auto broken = HairRig();
    broken.pop_back();
    s.Put(L"rigs/hair.rig", broken);
    CHECK(!s.Import(xml, &library, &why) && why.find(L"rigs/hair.rig") != std::wstring::npos);
    s.files.erase(std::find_if(s.files.begin(), s.files.end(), [](const scene::File &f) { return f.name == L"rigs/hair.rig"; }));
    CHECK(!s.Import(xml, &library, &why) && why.find(L"missing") != std::wstring::npos);
    // The renderer does not rely on the importer.
    scene::Renderer renderer;
    const std::string stored = "<scene format=\"2\" name=\"t\"><assets><rig id=\"bones\" file=\"rigs/bones.rig\"/></assets><fill/></scene>";
    CHECK(!renderer.Open(s.device.Get(), {{L"scene.xml", {stored.begin(), stored.end()}}, {L"rigs/bones.rig", broken}}, 64, 64, 0, &why));
}

TEST(SceneBentLayerIsPickedWhereItIs) {
    sg::Document d;
    CHECK(Parses(Scene("<fill id=\"back\" color=\"#102030\"/>" + Layer("<bone id=\"blue-1\" rotation=\"-60\"/>"), "", kAssets, kWidth * 2, kHeight), &d));
    rig::Rig r;
    CHECK(rig::Read(HairRig().data(), HairRig().size(), &r, nullptr));
    const sg::Frame frame = sg::Evaluate(d, {}, {});
    const sg::OwnSize own = [](const sg::Placed &) { return sg::Size{kWidth, kHeight}; };
    const sg::Coverage coverage = [](const std::wstring &, double u, double v) {
        return u < 0 || v < 0 || u >= 1 || v >= 1 ? 0.0 : (Hair(u * kWidth, v * kHeight) >> 24) / 255.0;
    };
    const sg::Unbend unbend = [&](const sg::Placed &layer, sg::Point at) {
        std::vector<rig::Place> posed(r.mesh.vertices.size());
        rig::Deform(r, rig::Solve(r, sg::PoseOf(layer, r, 0)), posed.data());
        return sg::PlacesAt(r.mesh, posed, at);
    };
    const auto at = [&](double x, double y, const sg::Unbend &how) {
        std::wstring ids;
        for (const sg::Node *n : sg::Under(frame, own, sg::StageOn(d, kWidth * 2, kHeight, {}), {x, y}, coverage, how)) ids += (ids.empty() ? L"" : L" ") + n->id;
        return ids;
    };
    CHECK(at(140, 90, unbend) == L"l back" && at(82, 140, unbend) == L"back" && at(37, 100, unbend) == L"l back" && at(230, 10, unbend) == L"back");
    CHECK(at(140, 90, nullptr) == L"back" && at(82, 140, nullptr) == L"l back");
}

namespace {
// The moments a scene is drawn at in one order and then in another, and what is drawn between them the second time.
const double kMoments[] = {0.4, 1.7, 3, 4.65, 6.5};
const double kBetween[] = {11.2, 0.05, 7.3, 2.95};
// A frame and, when `cuts` names nodes, the pieces that begin with them (scenepieces.h), each within what it reaches,
// one after another.
std::vector<uint8_t> Drawn(ID3D11Device *device, scene::Renderer &renderer, int w, int h, double time, const std::vector<std::wstring> &cuts,
                           float scale = 1) {
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    const size_t room = cuts.size();
    const scene::PieceLayout layout(w, h, room);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = (UINT)layout.TextureWidth(); d.Height = (UINT)layout.TextureHeight();
    d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> output, staging;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &output))) return {};
    d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return {};
    scene::Inputs in;
    in.data.time = time;
    in.pieces = cuts;
    float ms = 0;
    std::wstring why;
    scene::PiecesDrawn drawn;
    if (!renderer.Draw(in, nullptr, output.Get(), scale, &ms, &why, false, room, room ? &drawn : nullptr)) {
        std::wprintf(L"    %s\n", why.c_str());
        return {};
    }
    context->CopyResource(staging.Get(), output.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return {};
    std::vector<uint8_t> out;
    for (size_t i = 0; i <= (room ? drawn.count : 0); ++i) {
        const POINT at = layout.At(i);
        const RECT whole{0, 0, w, h}, r = i ? drawn.reach[i - 1] : whole;
        const LONG reach[4]{r.left, r.top, r.right, r.bottom};
        out.insert(out.end(), (const uint8_t *)reach, (const uint8_t *)(reach + 4));
        for (int y = r.top; y < r.bottom; ++y) {
            const uint8_t *row = (const uint8_t *)m.pData + (size_t)(at.y + y) * m.RowPitch + (size_t)(at.x + r.left) * 4;
            out.insert(out.end(), row, row + (size_t)(r.right - r.left) * 4);
        }
    }
    context->Unmap(staging.Get(), 0);
    return out;
}
// While it lives, the device's new textures that can be drawn into hold something else every time, as they may: a new
// texture's pixels are whatever was in the memory it is given. Most often that is nothing, and only now and then, when
// the machine is busy, a picture let go of a moment ago, so that what reads pixels nothing has drawn is seldom seen.
struct Littered {
    using Create = HRESULT(STDMETHODCALLTYPE *)(ID3D11Device *, const D3D11_TEXTURE2D_DESC *, const D3D11_SUBRESOURCE_DATA *, ID3D11Texture2D **);
    static inline Create create = nullptr;
    static inline unsigned made = 0;
    static HRESULT STDMETHODCALLTYPE Make(ID3D11Device *device, const D3D11_TEXTURE2D_DESC *d, const D3D11_SUBRESOURCE_DATA *data, ID3D11Texture2D **out) {
        const HRESULT hr = create(device, d, data, out);
        if (FAILED(hr) || !out || data || !(d->BindFlags & D3D11_BIND_RENDER_TARGET)) return hr;
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        const float none = std::nanf("");  // which a half float can be, and a byte takes as 0
        const float litter[4][4]{{none, none, none, none}, {1, .3f, .7f, 1}, {60000, 60000, -60000, 60000}, {0, 1, 0, .5f}};
        CHECK(SUCCEEDED(device->CreateRenderTargetView(*out, nullptr, &target)));
        if (target) context->ClearRenderTargetView(target.Get(), litter[made++ % 4]);
        return hr;
    }
    // The device's own table of methods, and a copy of it with that one in place of CreateTexture2D, its sixth.
    ID3D11Device *device;
    void **own, *changed[96];
    explicit Littered(ID3D11Device *d) : device(d), own(*reinterpret_cast<void ***>(d)) {
        std::copy(own, own + std::size(changed), changed);
        create = reinterpret_cast<Create>(changed[5]);
        changed[5] = reinterpret_cast<void *>(&Make);
        *reinterpret_cast<void ***>(device) = changed;
    }
    ~Littered() { *reinterpret_cast<void ***>(device) = own; }
    Littered(const Littered &) = delete;
    Littered &operator=(const Littered &) = delete;
};
// Whether two drawings of a moment are the same to the bit, saying how they differ when not.
bool Same(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, const std::wstring &what, double time) {
    if (!a.empty() && a == b) return true;
    size_t differ = 0;
    int most = 0;
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        const int d = std::abs(a[i] - b[i]);
        differ += d != 0;
        most = std::max(most, d);
    }
    std::wprintf(L"    %s at %.2f s: %zu and %zu bytes, %zu differ, by up to %d\n", what.c_str(), time, a.size(), b.size(), differ, most);
    return false;
}
// Draws kMoments in order on one renderer, then on another in the other order with other moments, a trim and another
// resolution between, then on the first again after all it drew; every drawing of a moment must be the same.
bool InAnyOrder(ID3D11Device *device, const scene::Files &library, int w, int h, const std::vector<std::wstring> &cuts, const std::wstring &what,
                RenderQuality quality = RenderQuality::High) {
    scene::Renderer one, other;
    std::wstring why;
    if (!one.Open(device, library, w, h, 0, &why) || !other.Open(device, library, w, h, 0, &why)) {
        std::wprintf(L"    %s: %s\n", what.c_str(), why.c_str());
        return false;
    }
    one.SetQuality(quality);
    other.SetQuality(quality);
    const size_t n = std::size(kMoments);
    std::vector<std::vector<uint8_t>> first;
    for (const double t : kMoments) first.push_back(Drawn(device, one, w, h, t, cuts));
    bool same = true;
    for (size_t i = n; i-- > 0;) {
        Drawn(device, other, w, h, kBetween[i % std::size(kBetween)], cuts);
        if (i == 2) other.Trim();
        if (i == 1) Drawn(device, other, w, h, kMoments[i] + 0.5, cuts, 0.5f);
        same = Same(first[i], Drawn(device, other, w, h, kMoments[i], cuts), what + L", in the other order", kMoments[i]) && same;
    }
    for (size_t i = 0; i < n; ++i) same = Same(first[i], Drawn(device, one, w, h, kMoments[i], cuts), what + L", again", kMoments[i]) && same;
    return same;
}
}  // namespace

// Frames are a function of the moment alone (and of the scene, its values, the size and the settings): what was drawn
// before must not show in them, as when the Editor's stage goes to a moment, or a still is made of one. Here on WARP,
// with what keeps pictures between frames: effects, bent layers and what spreads from them, a group with effects
// round a swaying layer, particles, a camera that zooms, and the scene in pieces.
TEST(SceneMomentIsDrawnTheSameWhateverWasDrawnBefore) {
    Stage s;
    {
        // Light and dark specks over a slope, so that a picture read a little differently shows.
        std::vector<uint8_t> bgra(200 * 140 * 4), tex;
        for (int y = 0; y < 140; ++y)
            for (int x = 0; x < 200; ++x) {
                uint32_t h = (uint32_t)x * 1597334677u ^ (uint32_t)y * 3812015801u;
                h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
                uint8_t *p = &bgra[((size_t)y * 200 + x) * 4];
                p[0] = (uint8_t)(40 + x / 2 + (h & 63)); p[1] = (uint8_t)(30 + y + ((h >> 8) & 63)); p[2] = (uint8_t)(h >> 16 & 255); p[3] = 255;
            }
        std::wstring why;
        CHECK(scene::EncodeTexture(s.device.Get(), bgra.data(), 200, 140, 200 * 4, scene::TextureKind::Exact, &tex, &why));
        s.Put(L"specks.tex", tex);
    }
    const std::string assets = kAssets + "<image id=\"specks\" file=\"specks.tex\"/>";
    const std::string camera = "<camera><keys duration=\"8\" property=\"scale\" repeat=\"bounce\"><key at=\"0\" ease=\"smooth\" value=\"1\"/>"
                               "<key at=\"8\" ease=\"smooth\" value=\"1.12\"/></keys><wander amplitude=\"9\" period=\"5\" property=\"x\"/></camera>";
    const std::string sway = "<bone id=\"red-1\"><sway strength=\"30\" period=\"4\"/></bone><bone id=\"blue-2\"><sway strength=\"25\" period=\"3\" seed=\"2\"/></bone>";
    const std::string back = "<layer id=\"back\" source=\"specks\" full=\"true\"><effect type=\"bend\" strength=\"0.06\" period=\"3\" mask=\"tip\"/>"
                             "<effect type=\"water\" horizon=\"0.6 0.55\" glints=\"0.6\"/><effect type=\"flow\" amount=\"0.02\" speed=\"0.05\"/>"
                             "<effect id=\"glow\" type=\"glow\" threshold=\"0.4\" radius=\"0.03\" strength=\"0.6\"/>"
                             "<effect id=\"rays\" type=\"rays\" center=\"0.6 0.1\" length=\"0.4\" strength=\"0.3\"/>"
                             "<wave property=\"glow.strength\" amplitude=\"0.3\" period=\"2.5\"/></layer>";
    const std::string specks = "<particles id=\"p\" preset=\"petals\" source=\"other\" size=\"14\" rate=\"8\" max=\"60\" lifetime=\"6\"/>";
    struct Case {
        const wchar_t *what;
        std::string body;
        std::vector<std::wstring> cuts;
    };
    const Case cases[]{
        // A layer cut off at the bottom, breathing where a mask lets it, glowing round its outline as its strands sway.
        {L"a bent layer", kBack + Layer(sway + "<effect type=\"breathe\" amount=\"0.03\" period=\"2\" mask=\"tip\"/>"
                                               "<effect id=\"g\" type=\"glow\" threshold=\"0.1\" radius=\"0.06\" strength=\"1.5\"/>"
                                               "<wander property=\"g.strength\" amplitude=\"0.8\" period=\"0.7\"/>",
                                        " x=\"60\" y=\"40\"") + camera,
         {L"l"}},
        {L"a picture with effects and particles", back + specks + camera, {L"p"}},
        // Effects on a group make room for what swings out of it; a layer seen through cannot be drawn straight on.
        {L"a group with effects round a bent layer", back + "<group id=\"g\" x=\"20\"><effect type=\"grade\" brightness=\"0.05\"/>" + Layer(sway) +
                                                         "</group><layer id=\"o\" source=\"hair\" rig=\"bones\" x=\"110\" opacity=\"0.8\">" + sway +
                                                         "<effect type=\"tint\" color=\"#40FF80\" amount=\"0.5\" mask=\"tip\"/></layer>" + specks +
                                                         "<particles id=\"far\" preset=\"dust\" distance=\"0.1 0.9\" focus=\"0.2\" defocus=\"0.7\" size=\"6\"/>" + camera,
         {L"g", L"o"}},
        // Format 3's timeline: a clip with random rests that a layer's opacity, an additive tilt and a bone's additive
        // keys follow together, keys on the main timeline with automatic eases, and a weight moved by waking.
        {L"clips, additive keys and automatic eases",
         "<clips><clip id=\"wink\" length=\"0.6\" repeat=\"once\" gap=\"0.5-1.5\"/></clips>" + back +
             Layer(sway + "<bone id=\"red-3\"><keys property=\"rotation\" add=\"true\" clip=\"wink\"><key at=\"0\" value=\"0\" ease=\"auto\"/>"
                          "<key at=\"0.3\" value=\"25\" ease=\"auto\"/><key at=\"0.6\" value=\"0\"/></keys></bone>"
                          "<keys property=\"opacity\" clip=\"wink\"><key at=\"0\" value=\"1\" ease=\"auto\"/><key at=\"0.3\" value=\"0.3\" ease=\"auto\"/>"
                          "<key at=\"0.6\" value=\"1\"/></keys>"
                          "<keys property=\"x\"><key at=\"0\" value=\"20\" ease=\"auto\"/><key at=\"5\" value=\"70\" ease=\"auto\"/><key at=\"12\" value=\"20\"/></keys>"
                          "<keys property=\"rotation\" add=\"true\" id=\"tilt\" clip=\"wink\"><key at=\"0\" value=\"0\"/><key at=\"0.3\" value=\"8\"/>"
                          "<key at=\"0.6\" value=\"0\"/></keys><drive property=\"tilt.weight\" by=\"wake\" from=\"1\" to=\"0.5\"/>"
                          // Up and back between two keys of the same value.
                          "<keys property=\"y\" add=\"true\"><key at=\"0\" value=\"0\" ease=\"bezier\" handles=\"0.3 -24 0.6 -18\"/><key at=\"12\" value=\"0\"/></keys>",
                   " y=\"40\"") +
             specks + camera,
         {L"l"}},
        // Particles born on a mask, wearing two pictures and a frame sequence, sized and coloured over their lives,
        // in a whirl and in eddies: what is made of the mask is kept between frames.
        {L"particles on a mask, in a whirl and in eddies",
         back + "<particles id=\"w\" emit=\"mask\" emit-mask=\"tip\" source=\"hair other blink\" size=\"12\" rate=\"30\" max=\"200\" lifetime=\"5\" "
                "speed=\"20\" spread=\"360\" turbulence=\"18\" turbulence-scale=\"60\" vortex=\"40\" vortex-radius=\"80\" distance=\"0 0.6\">"
                "<over-life property=\"size\"><key at=\"0\" value=\"0.2\" ease=\"auto\"/><key at=\"0.3\" value=\"1.4\" ease=\"auto\"/><key at=\"1\" value=\"0.6\"/></over-life>"
                "<over-life property=\"color\"><key at=\"0\" value=\"#FFFFFF\" ease=\"smooth\"/><key at=\"1\" value=\"#FF804000\"/></over-life>"
                "<over-life property=\"opacity\"><key at=\"0\" value=\"1\" ease=\"bezier\" handles=\"0.2 -0.9 0.7 -0.6\"/><key at=\"1\" value=\"1\"/></over-life></particles>" + camera,
         {L"w"}},
        // Blend modes that read what is below, on a still layer, a swaying one, a group and particles, and effects that
        // show in part: the copies of what is below, and an effect's two pictures, are made in pictures used before.
        {L"blends that read what is below, and effects in part",
         back + Layer(sway + "<effect id=\"m\" type=\"tint\" color=\"#40FF80\" mix=\"0.5\"/><wave property=\"m.mix\" amplitude=\"0.5\" period=\"1.7\"/>",
                      " x=\"40\" y=\"20\" blend=\"overlay\"") +
             "<group id=\"g\" x=\"30\" blend=\"color-dodge\" opacity=\"0.6\"><layer id=\"o\" source=\"hair\" rig=\"bones\" x=\"60\">" + sway + "</layer>"
             "<layer source=\"other\" blend=\"difference\"/></group>"
             "<particles id=\"d\" preset=\"petals\" source=\"other\" size=\"18\" rate=\"10\" max=\"60\" lifetime=\"6\" blend=\"soft-light\"/>"
             "<layer id=\"v\" source=\"specks\" full=\"true\" blend=\"luminosity\" opacity=\"0.4\">"
             "<effect type=\"bend\" strength=\"0.08\" period=\"3\" mix=\"0.6\"/><effect type=\"glow\" threshold=\"0.5\" radius=\"0.05\" mix=\"0.4\"/></layer>" + camera,
         {L"g", L"v"}},
    };
    // The cases before do not weigh the shapes this rig has besides, which changes nothing in them.
    s.Put(L"rigs/hair.rig", ShapedRig());
    const Case shaped{L"shapes weighed by a clip and a wave on swaying bones",
                      "<clips><clip id=\"blink\" length=\"0.5\" repeat=\"once\" gap=\"0.4-1.2\"/></clips>" + kBack +
                          Layer(sway + "<shape id=\"lean\"><keys property=\"weight\" clip=\"blink\"><key at=\"0\" value=\"0\" ease=\"auto\"/>"
                                       "<key at=\"0.25\" value=\"1\" ease=\"auto\"/><key at=\"0.5\" value=\"0\"/></keys></shape>"
                                       "<shape id=\"lift\" weight=\"0.5\"><wave property=\"weight\" amplitude=\"0.5\" period=\"1.3\"/></shape>"
                                       "<effect id=\"g\" type=\"glow\" threshold=\"0.1\" radius=\"0.06\" strength=\"1.5\"/>",
                                " x=\"60\" y=\"20\"") +
                          specks + camera,
                      {L"l"}};
    // What is attached is bent by the mesh under it or goes with a bone, from a group and beside one, in front of what it is
    // attached to and behind it, with effects whose pictures are kept between frames.
    const Case attached{L"layers attached to a swaying one",
                        back + "<layer id=\"under\" source=\"other\" x=\"10\" scale=\"0.6\" attach=\"l/red-3\"/>" +
                            Layer(sway + "<wave property=\"rotation\" amplitude=\"6\" period=\"3.5\"/>", " x=\"60\" y=\"10\"") +
                            "<layer id=\"on\" source=\"specks\" x=\"20\" y=\"60\" width=\"70\" attach=\"l\"><effect type=\"bend\" strength=\"0.05\" period=\"3\"/>"
                            "<effect type=\"glow\" threshold=\"0.3\" radius=\"0.04\"/></layer>"
                            "<group id=\"g\" opacity=\"0.7\" attach=\"l\"><effect type=\"grade\" brightness=\"0.1\"/><layer id=\"e\" source=\"hair\" rig=\"bones\" scale=\"0.5\">" +
                            sway + "</layer><layer id=\"h\" source=\"other\" scale=\"0.3\" attach=\"e/blue-2\"/></group>"
                                   "<particles id=\"p\" preset=\"petals\" source=\"other\" size=\"14\" rate=\"8\" max=\"60\" lifetime=\"6\" width=\"60\" height=\"60\" attach=\"l/blue-2\"/>" + camera,
                        {L"on", L"g"}};
    std::vector<Case> all(std::begin(cases), std::end(cases));
    all.push_back(shaped);
    all.push_back(attached);
    // Nor may what a new texture holds before anything is drawn into it show in them.
    const Littered littered(s.device.Get());
    for (const Case &c : all) {
        scene::Files library;
        std::wstring why;
        if (!s.Import(Scene(c.body, "", assets, kWidth * 2, kHeight), &library, &why)) {
            std::wprintf(L"    %s: %s\n", c.what, why.c_str());
            CHECK(false);
            continue;
        }
        CHECK(InAnyOrder(s.device.Get(), library, kWidth * 2, kHeight, {}, c.what));
        CHECK(InAnyOrder(s.device.Get(), library, kWidth * 2, kHeight, c.cuts, std::wstring(c.what) + L" in pieces"));
    }
}

// The pictures a layer is worked on in are as large as it is on the display, its glow included, and a camera that zooms
// or a strand that swings makes it another size: the ones of the sizes before must go as the next are made. Were each
// kept for a few frames whatever it takes, a bent layer with a glow on a 4K display would need more than scene.exe may
// hold, and the lock screen would fall back to its still picture.
TEST(SceneOfChangingSizeHoldsHardlyMoreThanOneFrameOfItTakes) {
    constexpr int w = 480, h = 360, kFrames = 300;
    Stage s;
    const std::string shade = "float4 main(float2 uv : TEXCOORD0) : SV_Target { return source.Sample(linearClamp, uv) * mask.Sample(linearClamp, uv).r; }\n";
    s.Put(L"shade.hlsl", {shade.begin(), shade.end()});
    const std::string assets = kAssets + "<shader id=\"shade\" kind=\"effect\" file=\"shade.hlsl\"/>";
    const std::string camera = "<camera><keys duration=\"4\" property=\"scale\" repeat=\"bounce\"><key at=\"0\" value=\"1\"/><key at=\"4\" value=\"2.5\"/></keys></camera>";
    const struct { const wchar_t *what; std::string body; } cases[]{
        {L"a bent layer with a glow and a mask", kBack + Layer("<bone id=\"red-1\"><sway strength=\"30\" period=\"4\"/></bone>"
                                                               "<effect type=\"glow\" threshold=\"0.1\" radius=\"0.08\" strength=\"1.5\" mask=\"tip\"/>") + camera},
        {L"a bent layer drawn by itself first", kBack + Layer("<bone id=\"red-1\"><sway strength=\"30\" period=\"4\"/></bone><effect type=\"grade\" brightness=\"0.1\"/>",
                                                              " opacity=\"0.5\"") + camera},
        {L"an author's effect with a mask", kBack + "<layer id=\"l\" source=\"hair\"><effect source=\"shade\" mask=\"tip\"/></layer>" + camera},
    };
    const auto output = s.Output(w, h, false);
    for (const auto &c : cases) {
        scene::Files library;
        std::wstring why;
        const bool imported = s.Import(Scene(c.body, "", assets, 160, kHeight), &library, &why);
        if (!imported) std::wprintf(L"    %s: %s\n", c.what, why.c_str());
        CHECK(imported);
        if (!imported) continue;
        // What is held after each of `frames` frames, from the one at `first` on, a tenth of a second between them.
        const auto drawn = [&](int first, int frames) {
            const HeldPictures held(s.device.Get());
            scene::Renderer renderer;
            CHECK(renderer.Open(s.device.Get(), library, w, h, 0, &why));
            for (int i = first; i < first + frames; ++i) {
                scene::Inputs in;
                in.data.time = i * 0.1;
                float ms = 0;
                CHECK(renderer.Draw(in, nullptr, output.Get(), 1, &ms, &why));
            }
            return std::make_pair(HeldPictures::most, HeldPictures::made);
        };
        uint64_t one = 0;
        for (int i = 0; i < 80; i += 4) one = std::max(one, drawn(i, 1).first);
        const auto [most, made] = drawn(0, kFrames);
        // Four pictures as large as the display may stay besides, and a little for the odd frame between those tried.
        const uint64_t spare = (uint64_t)w * h * 4 * 4;
        std::wprintf(L"    %s: one frame takes %llu KB, %d of them %llu KB at most, %llu pictures made\n", c.what, one >> 10, kFrames, most >> 10, made);
        CHECK(made > 40);  // the size did change
        CHECK(most <= one + spare + one / 8);
    }
}

// The same with ANIMELOGON_SCENES set to imported scenes' folders, separated by ';', on this machine's graphics card at
// 1280 x 720 or ANIMELOGON_SCENE_SIZES (as 1920x1080;3840x2160), whole and in two pieces divided at the topmost nodes.
TEST(SceneMomentsOnThisMachineAreDrawnTheSameWhateverWasDrawnBefore) {
    const auto listed = [](const wchar_t *name, const wchar_t *without) {
        std::vector<wchar_t> text(32767);
        std::wstring rest = GetEnvironmentVariableW(name, text.data(), (DWORD)text.size()) ? text.data() : without;
        std::vector<std::wstring> out;
        while (!rest.empty()) {
            const size_t end = std::min(rest.find(L';'), rest.size());
            if (end) out.push_back(rest.substr(0, end));
            rest.erase(0, end + 1);
        }
        return out;
    };
    const std::vector<std::wstring> scenes = listed(L"ANIMELOGON_SCENES", L"");
    if (scenes.empty()) return;
    ComPtr<ID3D11Device> device;
    std::wstring why;
    CHECK(scene::Device(&device, &why));
    if (!device) return;
    for (const std::wstring &size : listed(L"ANIMELOGON_SCENE_SIZES", L"1280x720"))
        for (const std::wstring &dir : scenes) {
            int width = 0, height = 0;
            CHECK(swscanf_s(size.c_str(), L"%dx%d", &width, &height) == 2);
            scene::Files files;
            sg::Document document;
            if (!scene::LoadFiles(dir, false, &files, &document, &why)) {
                std::wprintf(L"    %s: %s\n", dir.c_str(), why.c_str());
                CHECK(false);
                continue;
            }
            std::vector<std::wstring> cuts;
            for (size_t n = document.nodes.size(); n-- > 1 && cuts.size() < 2;)
                if (!document.nodes[n].id.empty()) cuts.insert(cuts.begin(), document.nodes[n].id);
            for (const auto &pieces : {std::vector<std::wstring>{}, cuts}) {
                const bool same = InAnyOrder(device.Get(), files, width, height, pieces, dir + L" at " + size + (pieces.empty() ? L"" : L" in pieces"));
                std::wprintf(L"    %s at %s%s: %s\n", dir.c_str(), size.c_str(), pieces.empty() ? L"" : L" in pieces", same ? L"the same" : L"NOT the same");
                CHECK(same);
            }
        }
}

// With ANIMELOGON_SCENES set to imported scenes' folders, separated by ';', what a frame of each costs on this
// machine's graphics card: the card's and the processor's time and the memory. A software renderer measures
// nothing and is refused. Also, each a list with ';' between:
//   ANIMELOGON_SCENE_SIZES    displays, as 1920x1080; 3840x2160 without
//   ANIMELOGON_SCENE_QUALITY  highest, high, medium or low, as render_quality draws them; high without
//   ANIMELOGON_SCENE_PIECES   how many pieces, divided at the topmost nodes; 0, 1, 2 and 4 without
// With none of the three, the scenes are also opened over and over, to see whether that leaves anything behind.
TEST(SceneCostsOnThisMachine) {
    const auto listed = [](const wchar_t *name, const wchar_t *without) {
        std::vector<wchar_t> text(32767);
        std::wstring rest = GetEnvironmentVariableW(name, text.data(), (DWORD)text.size()) ? text.data() : without;
        std::vector<std::wstring> out;
        while (!rest.empty()) {
            const size_t end = std::min(rest.find(L';'), rest.size());
            if (end) out.push_back(rest.substr(0, end));
            rest.erase(0, end + 1);
        }
        return out;
    };
    const auto set = [](const wchar_t *name) { return GetEnvironmentVariableW(name, nullptr, 0) > 0; };
    const std::vector<std::wstring> scenes = listed(L"ANIMELOGON_SCENES", L"");
    if (scenes.empty()) return;
    ComPtr<ID3D11Device> device;
    std::wstring why;
    CHECK(scene::Device(&device, &why));
    if (!device) return;
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter3> adapter3;
    device.As(&dxgi);
    dxgi->GetAdapter(&adapter);
    adapter.As(&adapter3);
    DXGI_ADAPTER_DESC card{};
    adapter->GetDesc(&card);
    std::wprintf(L"    adapter: %s (%04X:%04X), %zu MB of its own\n", card.Description, card.VendorId, card.DeviceId, card.DedicatedVideoMemory / 1048576);
    if (card.VendorId == 0x1414) {
        std::printf("    a software renderer: nothing measured\n");
        return;
    }
    // An integrated card's memory is the machine's, so both kinds count.
    const auto used = [&] {
        context->ClearState();
        context->Flush();
        ComPtr<IDXGIDevice3> trim;
        if (SUCCEEDED(device.As(&trim))) trim->Trim();
        Sleep(300);
        double sum = 0;
        for (const auto segment : {DXGI_MEMORY_SEGMENT_GROUP_LOCAL, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL}) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, segment, &info))) sum += info.CurrentUsage / 1048576.0;
        }
        return sum;
    };
    D3D11_TEXTURE2D_DESC d{};
    d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    const bool chosen = set(L"ANIMELOGON_SCENE_SIZES") || set(L"ANIMELOGON_SCENE_QUALITY") || set(L"ANIMELOGON_SCENE_PIECES");
    const double before = used();
    double after = 0;
    for (int round = 0; round < (chosen ? 1 : 10); ++round) {
        for (const std::wstring &size : listed(L"ANIMELOGON_SCENE_SIZES", L"3840x2160"))
        for (const std::wstring &level : listed(L"ANIMELOGON_SCENE_QUALITY", L"high"))
        for (const std::wstring &dir : scenes)
            for (const std::wstring &number : listed(L"ANIMELOGON_SCENE_PIECES", L"0;1;2;4")) {
                const size_t room = (size_t)_wtoi(number.c_str());
                int width = 0, height = 0;
                RenderQuality quality{};
                CHECK(swscanf_s(size.c_str(), L"%dx%d", &width, &height) == 2 && Parse(level, &quality) && room <= scene::kMaxPieces);
                // As scene.exe draws at each.
                const float scale = quality == RenderQuality::Medium ? .75f : quality == RenderQuality::Low ? .5f : 1.f;
                scene::Files files;
                sg::Document document;
                scene::Renderer renderer;
                if (!scene::LoadFiles(dir, false, &files, &document, &why) || !renderer.Open(device.Get(), files, width, height, 0, &why)) {
                    std::wprintf(L"    %s: %s\n", dir.c_str(), why.c_str());
                    CHECK(false);
                    return;
                }
                renderer.SetQuality(quality);
                std::vector<std::wstring> cuts;
                for (size_t n = document.nodes.size(); n-- > 1 && cuts.size() < room;)
                    if (!document.nodes[n].id.empty()) cuts.insert(cuts.begin(), document.nodes[n].id);
                if (cuts.size() < room) continue;
                const scene::PieceLayout layout(width, height, room);
                d.Width = (UINT)layout.TextureWidth(); d.Height = (UINT)layout.TextureHeight();
                ComPtr<ID3D11Texture2D> output;
                CHECK(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &output)));
                // The moments differ, as they do on a lock screen; the first frames make what is kept.
                const int frames = round ? 5 : 400;
                double cpu = 0;
                std::vector<float> gpu, finished;
                for (int i = 0; i < frames; ++i) {
                    scene::Inputs in;
                    in.data.time = 1 + i / 60.0;
                    in.pieces = cuts;
                    float ms = 0;
                    scene::PiecesDrawn drawn;
                    LARGE_INTEGER f, a, b;
                    QueryPerformanceFrequency(&f);
                    // By turns: the processor's time without waiting for the card, and the card's with.
                    const bool wait = i % 2 == 0;
                    QueryPerformanceCounter(&a);
                    CHECK(renderer.Draw(in, nullptr, output.Get(), scale, &ms, &why, wait, room, &drawn));
                    QueryPerformanceCounter(&b);
                    if (i < 40) continue;
                    if (wait) {
                        gpu.push_back(renderer.CardMilliseconds());
                        finished.push_back((float)((b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart));
                    } else {
                        cpu += (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart;
                    }
                }
                if (round) continue;
                std::sort(gpu.begin(), gpu.end());
                std::sort(finished.begin(), finished.end());
                // Without timestamps, how long until the card said it was done, which is never less.
                const bool stamps = gpu[gpu.size() / 2] > 0;
                const std::vector<float> &time = stamps ? gpu : finished;
                std::wprintf(L"    %s at %s, %s, in %zu piece(s): card %.3f ms (95 in 100 within %.3f)%s, processor %.3f ms, %.0f MB\n", dir.c_str(),
                             size.c_str(), level.c_str(), room, time[time.size() / 2], time[time.size() * 95 / 100],
                             stamps ? L"" : L" until done, no timestamps", cpu / (frames / 2 - 20), used() - before);
                std::fflush(stdout);
            }
        if (round == 0) after = used();
    }
    if (!chosen) std::printf("    memory: %.0f MB before, %.0f after the first round, %.0f after ten\n", before, after, used());
}

TEST(LiveSceneTakesAnotherRigWithoutStartingAgain) {
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC card{};
    if (!scene::Device(&device, nullptr) || FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&card)) ||
        (card.VendorId == 0x1414 && card.DeviceId == 0x8c)) {
        std::printf("  skipped: no hardware adapter for the sandboxed renderer\n");
        return;
    }
    std::map<std::wstring, sd::PixelsRef> store;
    int asked = 0;
    const sd::Source source = [&](const std::wstring &name) {
        ++asked;
        const auto it = store.find(name);
        return it == store.end() ? nullptr : it->second;
    };
    const auto file = [](std::vector<uint8_t> bytes) {
        const int n = (int)bytes.size();
        return std::make_shared<const sd::Pixels>(sd::Pixels{sd::Format::Rig, n, 1, std::move(bytes)});
    };
    store[L"hair"] = std::make_shared<const sd::Pixels>(sd::Pixels{sd::Format::Color, kWidth, kHeight, HairPixels()});
    store[L"rig"] = file(HairRig());
    // The same mesh, all of it held by the cap.
    rig::Rig r;
    CHECK(rig::Read(HairRig().data(), HairRig().size(), &r, nullptr));
    for (auto &b : r.bindings) b = {{0, 0, 0, 0}, {rig::kWholeWeight, 0, 0, 0}};
    store[L"stiff"] = file(rig::Write(r));
    store[L"broken"] = file({1, 2, 3});
    const std::string assets = "<image id=\"hair\" file=\"hair.png\"/><rig id=\"bones\" file=\"hair.rig\"/>";
    const auto scene = [&](double turn) {
        return Scene("<fill color=\"#000000\"/>" + Layer("<bone id=\"blue-1\" rotation=\"" + std::to_string(turn) + "\"/>"), "", assets, kWidth * 2, kHeight);
    };
    sd::State state{scene(0), {{L"hair", L"hair"}, {L"bones", L"rig"}}};
    scene::Live live;
    std::wstring why;
    if (!live.Open(state, source, kWidth * 2, kHeight, &why)) { std::wprintf(L"    %s\n", why.c_str()); CHECK(false); return; }
    const DWORD process = live.ProcessId();
    // Whether the blue strand hangs down, or stands out, in the first frame that shows the newest change.
    enum { kNone, kDown, kOut };
    const auto strand = [&] {
        scene::LiveFrame f;
        for (const ULONGLONG end = GetTickCount64() + 40000; GetTickCount64() < end; Sleep(1)) {
            if (!live.Frame({}, false, &f, &why) || !f.current) continue;
            const auto blue = [&](int x, int y) { return f.bgra[((size_t)y * f.width + x) * 4] > 200; };
            return blue(82, 140) && !blue(140, 90) ? kDown : !blue(82, 140) && blue(140, 90) ? kOut : kNone;
        }
        return kNone;
    };
    CHECK(strand() == kDown && asked == 2);
    // Other bones' motions: the rig is there already.
    asked = 0;
    for (int i = 1; i <= 60; ++i) {
        state.document = scene(-i);
        CHECK(live.Update(state, source, &why));
    }
    CHECK(strand() == kOut && asked == 0);
    // Another rig, and back.
    state.pixels[L"bones"] = L"stiff";
    CHECK(live.Update(state, source, &why) && asked == 1 && strand() == kDown);
    state.pixels[L"bones"] = L"rig";
    CHECK(live.Update(state, source, &why) && strand() == kOut);
    // Refused, and the picture stands.
    sd::State bad = state;
    bad.pixels[L"bones"] = L"broken";
    CHECK(!live.Update(bad, source, &why) && why.find(L"bones") != std::wstring::npos);
    bad.pixels.erase(L"bones");
    CHECK(!live.Update(bad, source, &why) && why.find(L"missing") != std::wstring::npos);
    bad = state;
    bad.document = Scene(Layer("<bone id=\"tail\"/>"), "", assets);
    CHECK(!live.Update(bad, source, &why) && why.find(L"tail") != std::wstring::npos);
    state.document = scene(-59);
    CHECK(live.Update(state, source, &why) && strand() == kOut && live.ProcessId() == process && live.Refused().empty());
}

// A project's layer with a rig: whatever is done to it and its neighbours the bones stay with it, a copy is bent by the
// same rig, and the rig goes only with the last layer it bends. Undone, saved, opened and built it bends.
TEST(ProjectsKeepTheBonesOfTheirLayers) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    const auto scene = [&]() -> const sd::State & { return page.projects.now().animation->scene; };
    const auto read = [&] {
        sg::Document d;
        CHECK(Parses(scene().document, &d));
        return d;
    };
    const auto rigged = [](const sg::Document &d) {
        std::vector<const sg::Node *> out;
        const std::function<void(const std::vector<sg::Node> &)> walk = [&](const std::vector<sg::Node> &nodes) {
            for (const sg::Node &n : nodes) {
                if (n.Find(L"rig")) out.push_back(&n);
                walk(n.children);
            }
        };
        walk(d.nodes);
        return out;
    };
    const sd::Pixels hair{sd::Format::Color, kWidth * 4, kHeight * 4, HairPixels(4)};
    CHECK(page.projects.Picture(page.library, hair, {L"", -1}, L"", &page.made, &page.why) && page.projects.Save());
    CHECK(page.Edit(LR"({"do":"set","id":"layer-2","values":{"full":null,"fit":null,"x":700,"y":200,"width":480,"height":640}})"));
    // The rig as whoever binds one will put it there: the folder has its file, the document names it.
    const std::wstring dir = page.projects.folder()->dir();
    page.Close();
    {
        const auto folder = app::project::Folder::Open(dir);
        CHECK(folder && folder->writable());
        auto a = std::make_shared<app::project::Animation>(*folder->state().animation);
        a->scene.pixels[L"rig-1"] = folder->Put({sd::Format::Rig, (int)HairRig().size(), 1, HairRig()});
        std::string &text = a->scene.document;
        const size_t assets = text.find("</assets>"), layer = text.find("<layer id=\"layer-2\""), close = text.find("/>", layer);
        CHECK(assets != std::string::npos && close != std::string::npos && layer > assets);
        text.replace(close, 2, " rig=\"rig-1\"><bone id=\"blue-1\" rotation=\"-60\"/><bone id=\"red-1\"><sway strength=\"8\"/><wander property=\"rotation\" amplitude=\"2\" period=\"3\"/></bone></layer>");
        text.insert(assets, "<rig id=\"rig-1\" file=\"rigs/rig-1.rig\"/>");
        sg::Document d;
        CHECK(Parses(text, &d));
        text = sg::Write(d);
        app::project::Moment m = folder->state();
        m.animation = a;
        CHECK(folder->Write(m));
    }
    CHECK(page.Open(dir) && rigged(read()).size() == 1);
    const std::string start = page.Now();
    const auto whole = [&](size_t layers) {
        const sg::Document d = read();
        const auto all = rigged(d);
        return all.size() == layers && (layers == 0) == !scene().pixels.count(L"rig-1") &&
               std::all_of(all.begin(), all.end(), [](const sg::Node *n) { return *n->Find(L"rig") == L"rig-1" && n->bones.size() == 2 && n->bones[0].id == L"blue-1" && n->bones[1].sways; });
    };
    int steps = 0;
    const auto edit = [&](const wchar_t *text, size_t layers) {
        const bool ok = page.Edit(text) && whole(layers);
        if (!ok) std::printf("  %ls: %ls\n%s\n", text, page.why.c_str(), scene().document.c_str());
        ++steps;
        return ok;
    };
    CHECK(edit(LR"({"do":"add","kind":"fill","color":"#102030"})", 1) && edit(LR"({"do":"set","id":"layer-2","values":{"opacity":0.9}})", 1));
    CHECK(edit(LR"({"do":"effectAdd","id":"layer-2","type":"glow"})", 1) && edit(LR"({"do":"rename","id":"layer-2","name":"Hair"})", 1));
    CHECK(edit(LR"({"do":"duplicate","id":"layer-2"})", 2) && scene().pixels.size() == 3);
    CHECK(edit(LR"({"do":"group","ids":["layer-2","layer-3"]})", 2) && edit(LR"({"do":"ungroup","id":"group-1"})", 2) && edit(LR"({"do":"remove","ids":["layer-2"]})", 1));
    CHECK(edit(LR"({"do":"move","ids":["layer-3"],"at":0})", 1) && edit(LR"({"do":"remove","ids":["layer-3"]})", 0) && scene().pixels.size() == 1);
    // A picture is not put in a rig's place; taken off, the layer is as it was drawn, and stays.
    page.Undo();
    --steps;
    CHECK(whole(1) && !page.projects.Picture(page.library, hair, {}, L"rig-1", &page.made, &page.why) && whole(1));
    CHECK(edit(LR"({"do":"assetRemove","asset":"rig-1"})", 0) && read().nodes.size() == 3);
    for (; steps > 0; --steps) CHECK(page.Undo());
    CHECK(page.Now() == start && whole(1));
    // Hidden, it is not built, nor is its rig.
    CHECK(page.Edit(LR"({"do":"set","id":"layer-2","values":{"hidden":true}})"));
    const sg::OwnSize own = [](const sg::Placed &) { return sg::Size{kWidth * 4., kHeight * 4.}; };
    CHECK(app::sceneedit::Built(*page.projects.now().animation, own).pixels.size() == 1 && page.Undo());
    page.Close();
    CHECK(page.Open(dir) && page.Now() == start && whole(1));

    Stage s;
    if (!s.device) return;
    ComPtr<ID3D11Device> card;
    if (!scene::Device(&card, nullptr)) {
        std::printf("  not built: no adapter for the sandboxed importer\n");
        return;
    }
    std::wstring theme;
    sg::Document built;
    CHECK(page.Build(&theme) == app::projectbuild::Outcome::Done && page.library.LoadScene(theme, &built) && rigged(built).size() == 1 && rigged(built)[0]->bones.size() == 2);
    theme::Theme t;
    CHECK(LoadTheme(theme, &t, nullptr));
    // What the library has of it, read and drawn: the blue strand is out to the right, where it is not without its bone.
    const auto files = [&](bool bent) {
        sg::Document d = built;
        if (!bent)
            for (xml::Element &e : d.xml.children)
                for (xml::Element &b : e.children)
                    if (b.name == L"bone") b.attributes.resize(1);
        const std::string text = xml::Write(d.xml);
        scene::Files out{{L"scene.xml", {text.begin(), text.end()}}};
        for (const std::wstring &name : sg::LibraryFiles(built)) {
            std::wstring path = WallpaperDir(t.wallpaper) + L"\\" + name;
            std::replace(path.begin(), path.end(), L'/', L'\\');
            std::vector<uint8_t> bytes;
            CHECK(secure::ReadFileBytes(path, &bytes, 1 << 28));
            out.push_back({name, std::move(bytes)});
        }
        return out;
    };
    const auto draw = [&](bool bent) {
        scene::Renderer renderer;
        std::wstring why;
        if (!renderer.Open(s.device.Get(), files(bent), 960, 540, 0, &why)) {
            std::printf("  %ls\n", why.c_str());
            return Shot{};
        }
        return s.Frame(renderer, 960, 540, 2);
    };
    const Shot bent = draw(true), still = draw(false);
    if (bent.bgra.empty() || still.bgra.empty()) { CHECK(false); return; }
    // (140, 90) and (82, 140) of the picture, four stage points each, on a display half the stage's size.
    const auto blue = [](const Shot &p, double x, double y) { const auto c = p.At((700 + x * 4) / 2, (200 + y * 4) / 2); return c[2] > 180 && c[0] < 60; };
    CHECK(blue(bent, 140, 90) && !blue(still, 140, 90) && !blue(bent, 82, 140) && blue(still, 82, 140));
}

// --- Shapes ---

TEST(SceneShapesAreReadAndWeighed) {
    sg::Document d;
    std::wstring why;
    const std::string settings = "<number id=\"shut\" label=\"Shut\" min=\"0\" max=\"1\" step=\"0.1\" default=\"0.3\"/>";
    const std::string text = Scene(Layer("<bone id=\"red-1\" rotation=\"4\"/><shape id=\"lean\" weight=\"0.25\"/>"
                                         "<shape id=\"lift\" weight=\"$shut\"><wave property=\"weight\" amplitude=\"0.4\" period=\"2\"/>"
                                         "<keys property=\"weight\" add=\"true\" id=\"more\" weight=\"0.5\"><key at=\"0\" value=\"0\"/><key at=\"12\" value=\"1\"/></keys>"
                                         "<drive property=\"more.weight\" by=\"audio.bass\" from=\"0\" to=\"1\"/></shape>"),
                                   settings);
    CHECK(Parses(text, &d, &why));
    CHECK(sg::Write(d) == xml::Write(d.xml) && Parses(sg::Write(d)));
    const sg::Node &n = d.nodes[0];
    CHECK(n.shapes.size() == 2 && n.shapes[0].id == L"lean" && n.shapes[0].weight == L"0.25" && n.shapes[0].motions.empty());
    CHECK(n.shapes[1].weight == L"$shut" && n.shapes[1].motions.size() == 3 && sg::Moves(d) && sg::ReadsSound(d));
    // At a moment: the setting, a wave and additive keys whose weight the sound moves, held within 0..1.
    sg::Inputs in;
    in.time = 0.5;
    const auto weights = [&](const sg::Values &values, const sg::Inputs &at) {
        const sg::Frame f = sg::Evaluate(d, values, at);
        CHECK(f.nodes[0].shapes.size() == 2 && f.nodes[0].shapes[0].shape == &n.shapes[0]);
        return std::make_pair(f.nodes[0].shapes[0].weight, f.nodes[0].shapes[1].weight);
    };
    const auto [lean, lift] = weights({}, in);
    CHECK(lean == 0.25f && std::abs(lift - (0.3 + 0.4 + 0)) < 1e-5);  // the wave at its top, the keys at 1/24 times 0 of the sound
    in.time = 6;
    in.audio = {0, 1, 0, 0};
    in.audioSmoothed = {in.audio, in.audio};
    CHECK(std::abs(weights({{L"shut", L"0.1"}}, in).second - (0.1 + 0.5)) < 1e-5);
    in.time = 1.5;
    CHECK(weights({{L"shut", L"0"}}, in).second == 0);  // the wave at its bottom: none, not less
    in.time = 12 - 1e-9;
    CHECK(weights({{L"shut", L"1"}}, in).second == 1);  // all, not more
    // At rest: as written, without the motions.
    const sg::Frame rest = sg::AtRest(d);
    CHECK(rest.nodes[0].shapes[0].weight == 0.25f && std::abs(rest.nodes[0].shapes[1].weight - 0.3f) < 1e-6);
    // By the rig's shapes, in its order; one it has and the layer does not name is not there.
    rig::Rig r;
    CHECK(rig::Read(ShapedRig().data(), ShapedRig().size(), &r, &why) && r.shapes.size() == 2);
    CHECK(Parses(Scene(Layer("<shape id=\"lift\" weight=\"0.7\"/>")), &d));
    const sg::Frame f = sg::Evaluate(d, {}, {});
    CHECK(sg::ShapesOf(f.nodes[0], r) == (std::vector<float>{0, 0.7f}));
    // Only held, a shape does not move the scene; and a layer with one keeps all of its picture.
    CHECK(!sg::Moves(d) && !sg::ReadsSound(d));
    const auto most = [&](const std::string &inside) {
        CHECK(Parses(Scene(Layer(inside)), &d));
        return sg::MostScreenPixels(d, [](const std::wstring &) { return sg::Size{1200, 1600}; }, {{kWidth * 4., kHeight * 4.}})[L"hair.tex"];
    };
    CHECK(most("") > 0 && most("<shape id=\"lean\"/>") == 0);
    // The rig must have every shape named.
    CHECK(Parses(Scene("\n" + Layer("\n<shape id=\"lean\"/>\n<shape id=\"blink\"/>")), &d));
    const auto read = [](const std::vector<uint8_t> &file) {
        return [&file](const std::wstring &, std::vector<uint8_t> *bytes) { *bytes = file; return true; };
    };
    sg::Rigs rigs;
    CHECK(!sg::ReadRigs(d, read(ShapedRig()), &rigs, &why) && why.find(L"line 4") == 0 && why.find(L"no shape blink") != std::wstring::npos);
    CHECK(Parses(Scene(Layer("<shape id=\"lean\"/>")), &d) && sg::ReadRigs(d, read(ShapedRig()), &rigs, &why));
    CHECK(!sg::ReadRigs(d, read(HairRig()), &rigs, &why) && why.find(L"no shape lean") != std::wstring::npos);
}

TEST(SceneShapesAreRefusedWhereTheyCannotBe) {
    const auto refused = [](const std::string &body, const wchar_t *says, const std::string &settings = "") {
        std::wstring why;
        const bool ok = !Parses(Scene(body, settings), nullptr, &why) && why.find(says) != std::wstring::npos;
        if (!ok) std::wprintf(L"    said: %s\n", why.c_str());
        return ok;
    };
    CHECK(refused("<layer source=\"hair\"><shape id=\"a\"/></layer>", L"with a rig") && refused("<fill><shape id=\"a\"/></fill>", L"cannot hold shape"));
    CHECK(refused(Layer("<shape/>"), L"its id") && refused(Layer("<shape id=\"A\"/>"), L"its id") && refused(Layer("<shape id=\"a\"/><shape id=\"a\"/>"), L"one <shape>"));
    CHECK(refused(Layer("<shape id=\"a\" weight=\"1.5\"/>"), L"invalid value") && refused(Layer("<shape id=\"a\" weight=\"-0.1\"/>"), L"invalid value"));
    CHECK(refused(Layer("<shape id=\"a\" rotation=\"1\"/>"), L"does not take rotation"));
    CHECK(refused(Layer("<shape id=\"a\" weight=\"$big\"/>"), L"unsuitable", "<number id=\"big\" label=\"Big\" min=\"0\" max=\"2\" step=\"1\" default=\"1\"/>"));
    CHECK(refused(Layer("<shape id=\"a\"><sway/></shape>"), L"cannot hold sway") && refused(Layer("<shape id=\"a\"><shape id=\"b\"/></shape>"), L"cannot hold shape"));
    CHECK(refused(Layer("<shape id=\"a\"><wave property=\"rotation\" amplitude=\"1\" period=\"1\"/></shape>"), L"not an animated"));
    CHECK(refused(Layer("<shape id=\"a\"><keys property=\"weight\"><key at=\"0\" value=\"2\"/></keys></shape>"), L"invalid value"));
    CHECK(refused(Layer("<shape id=\"a\"><keys property=\"weight\"><key at=\"0\" value=\"0\"/></keys><drive property=\"weight\" by=\"wake\" from=\"0\" to=\"1\"/></shape>"),
                  L"only one keys or drive"));
    CHECK(refused(Layer("<wave property=\"a.weight\" amplitude=\"1\" period=\"1\"/><shape id=\"a\"/>"), L"not an animated"));
    std::string many;
    for (int i = 0; i <= 16; ++i) many += "<shape id=\"s" + std::to_string(i) + "\"/>";
    CHECK(refused(Layer(many), L"too many shapes"));
    CHECK(Parses(Scene(Layer(many.substr(0, many.rfind("<shape"))))));
    // Beside the bones, in any order, and moved by a clip.
    CHECK(Parses(Scene("<clips><clip id=\"blink\" length=\"0.3\" gap=\"2-5\" repeat=\"once\"/></clips>" +
                       Layer("<shape id=\"a\"><keys property=\"weight\" clip=\"blink\"><key at=\"0\" value=\"0\"/><key at=\"0.3\" value=\"1\"/></keys></shape>"
                             "<bone id=\"red-1\"/><shape id=\"b\"/>"))));
}

namespace {
// The blue pixels of a picture of the hair: how many, and their middle. Only those 40 pixels or more from the strand's
// root: nearer, a strand turned far folds over itself and the cap, and which of them shows is the drawing order's.
struct Blue {
    double x = 0, y = 0, n = 0;
};
bool FarOut(double x, double y) { return std::hypot(x - 82, y - 50) >= 40; }
Blue BlueOf(const Shot &p) {
    Blue b;
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x) {
            const auto c = p.At(x, y);
            if (c[2] > 128 && c[0] < 100 && FarOut(x + 0.5, y + 0.5)) b.x += x + 0.5, b.y += y + 0.5, ++b.n;
        }
    if (b.n) b.x /= b.n, b.y /= b.n;
    return b;
}
// Where the blue pixels of the hair at rest go, as the rig moves them at a moment: the middle of the places each one's
// triangle takes it to, in pixels of the layer's box.
Blue BlueMoved(const rig::Rig &r, const std::vector<rig::Place> &places) {
    Blue b;
    for (int py = 0; py < kHeight; ++py)
        for (int px = 0; px < kWidth; ++px) {
            const uint32_t c = Hair(px + 0.5, py + 0.5);
            if ((c >> 24) < 128 || (c & 0xFF) < 0xC0) continue;  // the blue strand's, not the grey cap's
            const double ux = (px + 0.5) * r.mesh.width / kWidth, uy = (py + 0.5) * r.mesh.height / kHeight;
            for (size_t t = 0; t < r.mesh.triangles.size(); t += 3) {
                double part[3], sum = 0;
                for (int i = 0; i < 3; ++i) {
                    const rig::Vertex a = r.mesh.vertices[r.mesh.triangles[t + (i + 1) % 3]], z = r.mesh.vertices[r.mesh.triangles[t + (i + 2) % 3]];
                    sum += part[i] = ((double)z.x - a.x) * (uy - a.y) - ((double)z.y - a.y) * (ux - a.x);
                }
                if (part[0] < 0 || part[1] < 0 || part[2] < 0) continue;
                double x = 0, y = 0;
                for (int i = 0; i < 3; ++i) {
                    const rig::Place &at = places[r.mesh.triangles[t + i]];
                    x += at.x * kWidth * part[i] / sum, y += at.y * kHeight * part[i] / sum;
                }
                if (FarOut(x, y)) b.x += x, b.y += y, ++b.n;
                break;
            }
        }
    if (b.n) b.x /= b.n, b.y /= b.n;
    return b;
}
}  // namespace

TEST(SceneLayerShowsItsShapesByTheirWeights) {
    Stage s, plain;
    s.Put(L"rigs/hair.rig", ShapedRig());
    const std::string black = "<fill color=\"#000000\"/>", settings = "<number id=\"w\" label=\"W\" min=\"0\" max=\"1\" step=\"0.1\" default=\"0.5\"/>";
    const auto wide = [&](Stage &on, const std::string &inside, double time = 0) {
        return on.Draw(Scene(black + Layer(inside), settings, kAssets, kWidth * 2, kHeight), kWidth * 2, kHeight, time);
    };
    // At weight 0, to the bit as the rig without shapes draws it, and as a layer that names none.
    const Shot none = wide(plain, ""), zero = wide(s, "<shape id=\"lean\"/>"), unnamed = wide(s, "");
    CHECK(none.width && Furthest(none, zero) == 0 && Furthest(none, unnamed) == 0);
    CHECK(Furthest(wide(plain, "<bone id=\"red-2\" rotation=\"20\"/>"), wide(s, "<bone id=\"red-2\" rotation=\"20\"/><shape id=\"lean\" weight=\"0\"/>")) == 0);
    // Half and all of it: the blue strand over to the right by 10 and 20 pixels below where it leans in full, and
    // nothing else moved.
    const auto row = [](const Shot &p, int y, bool blue) {
        double x = 0, n = 0;
        for (int px = 0; px < p.width; ++px) {
            const auto c = p.At(px, y);
            if (blue ? c[2] > 128 && c[0] < 100 : c[0] > 128 && c[2] < 100) x += px, ++n;
        }
        return n ? x / n : -1;
    };
    const Shot half = wide(s, "<shape id=\"lean\" weight=\"0.5\"/>"), whole = wide(s, "<shape id=\"lean\" weight=\"1\"/>");
    for (int y : {90, 120, 145}) {
        std::printf("  row %d: the blue strand's middle at %.2f, %.2f, %.2f\n", y, row(none, y, true), row(half, y, true), row(whole, y, true));
        CHECK(std::abs(row(half, y, true) - row(none, y, true) - 10) < 0.6 && std::abs(row(whole, y, true) - row(none, y, true) - 20) < 0.6);
        CHECK(row(whole, y, false) == row(none, y, false));
    }
    CHECK(whole.At(70, 120) == (std::array<int, 3>{0, 0, 0}) && whole.At(115, 120)[2] > 200 && whole.At(60, 20)[0] == 128);
    // The same weight however it comes: keys half way, a setting.
    CHECK(Furthest(wide(s, "<shape id=\"lean\"><keys property=\"weight\"><key at=\"0\" value=\"0\"/><key at=\"2\" value=\"1\"/></keys></shape>", 1), half) == 0);
    CHECK(Furthest(wide(s, "<shape id=\"lean\" weight=\"$w\"/>"), half) == 0);
    // Two shapes at once, each as it is alone.
    const Shot both = wide(s, "<shape id=\"lean\" weight=\"1\"/><shape id=\"lift\" weight=\"1\"/>"), lifted = wide(s, "<shape id=\"lift\" weight=\"1\"/>");
    CHECK(Furthest(both, whole) > 100 && Furthest(both, lifted) > 100 && std::abs(row(both, 120, true) - row(whole, 120, true)) < 0.3);
    CHECK(lifted.At(37, 145)[0] < 40 && none.At(37, 145)[0] > 200 && lifted.At(37, 130)[0] > 200);

    // The bones bend the strand as the shape left it: with the strand turned out to the right, the lean goes the way
    // the strand now points across, up and to the right, and the pixels go where sg::Bent puts the mesh.
    sg::Document d;
    rig::Rig r;
    CHECK(rig::Read(ShapedRig().data(), ShapedRig().size(), &r, nullptr));
    const auto predicted = [&](const std::string &inside) {
        CHECK(Parses(Scene(black + Layer(inside), "", kAssets, kWidth * 2, kHeight), &d));
        const sg::Frame f = sg::Evaluate(d, {}, {});
        std::vector<rig::Place> places(r.mesh.vertices.size());
        sg::Bent(f.nodes[1], r, 0, places.data());
        return BlueMoved(r, places);
    };
    const std::string turned = "<bone id=\"blue-1\" rotation=\"-60\"/>";
    const Blue was = BlueOf(wide(s, turned)), now = BlueOf(wide(s, turned + "<shape id=\"lean\" weight=\"1\"/>"));
    const Blue wasThere = predicted(turned), nowThere = predicted(turned + "<shape id=\"lean\" weight=\"1\"/>");
    const double dx = now.x - was.x, dy = now.y - was.y, px = nowThere.x - wasThere.x, py = nowThere.y - wasThere.y;
    std::printf("  turned and leant: drawn %.2f, %.2f; the mesh says %.2f, %.2f\n", dx, dy, px, py);
    CHECK(was.n > 1000 && std::abs(dx - px) < 1 && std::abs(dy - py) < 1 && px > 5 && py < -8);
    // Swaying, at any moment, with the shape: as the mesh says there too.
    const std::string sway = "<bone id=\"blue-1\"><sway strength=\"35\" period=\"3\"/></bone>";
    for (const double t : {0.4, 1.9}) {
        const Blue a = BlueOf(wide(s, sway, t)), b = BlueOf(wide(s, sway + "<shape id=\"lean\" weight=\"0.8\"/>", t));
        const auto at = [&](const std::string &inside) {
            CHECK(Parses(Scene(black + Layer(inside), "", kAssets, kWidth * 2, kHeight), &d));
            sg::Inputs in;
            in.time = t;
            const sg::Frame f = sg::Evaluate(d, {}, in);
            std::vector<rig::Place> places(r.mesh.vertices.size());
            sg::Bent(f.nodes[1], r, t, places.data());
            return BlueMoved(r, places);
        };
        const Blue pa = at(sway), pb = at(sway + "<shape id=\"lean\" weight=\"0.8\"/>");
        std::printf("  swaying at %.1f s: drawn %.2f, %.2f; the mesh says %.2f, %.2f\n", t, b.x - a.x, b.y - a.y, pb.x - pa.x, pb.y - pa.y);
        CHECK(std::abs((b.x - a.x) - (pb.x - pa.x)) < 1 && std::abs((b.y - a.y) - (pb.y - pa.y)) < 1 && pb.x - pa.x > 10);
    }
}

TEST(SceneShapedLayerIsPickedWhereItIs) {
    sg::Document d;
    CHECK(Parses(Scene("<fill id=\"back\" color=\"#102030\"/>" + Layer("<shape id=\"lean\" weight=\"1\"/>"), "", kAssets, kWidth * 2, kHeight), &d));
    rig::Rig r;
    CHECK(rig::Read(ShapedRig().data(), ShapedRig().size(), &r, nullptr));
    const sg::Frame frame = sg::Evaluate(d, {}, {});
    const sg::OwnSize own = [](const sg::Placed &) { return sg::Size{kWidth, kHeight}; };
    const sg::Coverage coverage = [](const std::wstring &, double u, double v) {
        return u < 0 || v < 0 || u >= 1 || v >= 1 ? 0.0 : (Hair(u * kWidth, v * kHeight) >> 24) / 255.0;
    };
    const sg::Unbend unbend = [&](const sg::Placed &layer, sg::Point at) {
        std::vector<rig::Place> posed(r.mesh.vertices.size());
        sg::Bent(layer, r, 0, posed.data());
        return sg::PlacesAt(r.mesh, posed, at);
    };
    const auto at = [&](double x, double y) {
        std::wstring ids;
        for (const sg::Node *n : sg::Under(frame, own, sg::StageOn(d, kWidth * 2, kHeight, {}), {x, y}, coverage, unbend)) ids += (ids.empty() ? L"" : L" ") + n->id;
        return ids;
    };
    CHECK(at(115, 120) == L"l back" && at(68, 120) == L"back" && at(37, 120) == L"l back");
}

// In a project, a layer's shapes stay while its rig is made again with them, and go with the rig.
TEST(ProjectsKeepTheShapesTheirRigsStillHave) {
    namespace edit = app::sceneedit;
    edit::Moment m;
    m.scene.document = Scene(Layer("<bone id=\"red-1\" rotation=\"3\"/><shape id=\"lean\" weight=\"0.5\"/>"
                                   "<shape id=\"lift\"><wave property=\"weight\" amplitude=\"0.5\" period=\"2\"/></shape>"));
    for (const wchar_t *id : {L"hair", L"other", L"blink", L"tip", L"bones"}) m.scene.pixels[id] = std::wstring(L"pixels-") + id;
    CHECK(Parses(m.scene.document));
    const auto shapesOf = [](const edit::Result &r) {
        std::wstring ids;
        sg::Document d;
        if (r && Parses(r.moment->scene.document, &d))
            for (const sg::Shape &s : d.nodes[0].shapes) ids += (ids.empty() ? L"" : L" ") + s.id;
        return ids;
    };
    // Made again with only one of the shapes: that one stays, with its weight; the bones are as before.
    rig::Rig r;
    CHECK(rig::Read(ShapedRig().data(), ShapedRig().size(), &r, nullptr));
    r.shapes.pop_back();
    app::rigedit::Made made;
    made.rig = std::make_shared<const rig::Rig>(r);
    for (const rig::BoundBone &b : r.bones) made.bones.emplace_back(b.id, b.id);
    const edit::Result bent = edit::Bend(m, L"l", L"pixels-new", made);
    CHECK(shapesOf(bent) == L"lean" && bent.moment->scene.document.find("weight=\"0.5\"") != std::string::npos &&
          bent.moment->scene.document.find("rotation=\"3\"") != std::string::npos);
    // Without a rig, without its bones and shapes.
    const edit::Result gone = edit::RemoveAsset(m, L"bones");
    CHECK(gone && shapesOf(gone).empty() && gone.moment->scene.document.find("<bone") == std::string::npos);
}

// A chain whose first bone is taken out goes on swaying as that one said, its keys going with it; the names the person
// gave its bones stay with them under the ids they have now.
TEST(ProjectsKeepASwayWhoseBoneIsTakenOut) {
    namespace edit = app::sceneedit;
    edit::Moment m;
    m.scene.document = Scene(Layer("<bone id=\"red-1\" rotation=\"3\"><sway strength=\"7\" period=\"4\"/>"
                                   "<keys property=\"rotation\"><key at=\"0\" value=\"1\"/><key at=\"1\" value=\"9\"/></keys>"
                                   "<wave property=\"sway.lean\" amplitude=\"2\" period=\"3\"/></bone><bone id=\"red-2\" x=\"0.25\"/>"));
    for (const wchar_t *id : {L"hair", L"other", L"blink", L"tip", L"bones"}) m.scene.pixels[id] = std::wstring(L"pixels-") + id;
    m.names = {{L"bones/red", L"Strand"}, {L"bones/bone:red-1", L"Root"}, {L"bones/bone:red-2", L"Tip"}};
    CHECK(Parses(m.scene.document));
    rig::Rig r;
    CHECK(rig::Read(ShapedRig().data(), ShapedRig().size(), &r, nullptr));
    r.shapes.clear();
    app::rigedit::Made made;
    made.rig = std::make_shared<const rig::Rig>(r);
    made.bones = {{L"red-2", L"red-1"}};
    made.chains = {{L"red", L"red"}};
    made.swayed = {{L"red-1", L"red-1"}};
    const edit::Result bent = edit::Bend(m, L"l", L"pixels-new", made);
    sg::Document d;
    CHECK(bent && Parses(bent.moment->scene.document, &d) && d.nodes[0].bones.size() == 1);
    const std::string &text = bent.moment->scene.document;
    CHECK(text.find("strength=\"7\"") != std::string::npos && text.find("sway.lean") != std::string::npos && text.find("x=\"0.25\"") != std::string::npos);
    CHECK(text.find("rotation") == std::string::npos);
    CHECK(bent.moment->names == (std::map<std::wstring, std::wstring>{{L"bones/red", L"Strand"}, {L"bones/bone:red-1", L"Tip"}}));
    // One that sways by itself keeps its own.
    m.scene.document = Scene(Layer("<bone id=\"red-1\"><sway strength=\"7\"/></bone><bone id=\"red-2\"><sway strength=\"5\"/></bone>"));
    const edit::Result own = edit::Bend(m, L"l", L"pixels-new", made);
    CHECK(own && own.moment->scene.document.find("strength=\"5\"") != std::string::npos && own.moment->scene.document.find("strength=\"7\"") == std::string::npos);
}

// A shape made in a project by the deform brush, built into a theme: at any weight the library's scene draws what the
// Editor's stage draws, the strand moved as far. The stage is drawn as the Editor draws it (scene::Live, from the
// project's folder); the theme as the lock screen does, from the library's files.
TEST(ThemeBuiltWithShapesLooksAsTheStage) {
    ComPtr<ID3D11Device> card;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (!scene::Device(&card, nullptr) || FAILED(card.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc)) ||
        (desc.VendorId == 0x1414 && desc.DeviceId == 0x8c)) {
        std::printf("  skipped: no hardware adapter for the sandboxed renderer\n");
        return;
    }
    namespace rigedit = app::rigedit;
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    const auto hair = std::make_shared<const sd::Pixels>(sd::Pixels{sd::Format::Color, kWidth * 2, kHeight * 2, HairPixels(2)});
    CHECK(page.projects.Picture(page.library, *hair, {L"", -1}, L"", &page.made, &page.why) && page.projects.Save());
    // Only the hair, on black.
    CHECK(page.Edit(LR"({"do":"set","id":"layer-1","values":{"hidden":true}})"));
    const auto scene = [&]() -> const sd::State & { return page.projects.now().animation->scene; };
    const std::wstring layer = L"layer-2";
    const auto rigOf = [&]() -> std::shared_ptr<const rig::Rig> {
        sg::Document d;
        if (!Parses(scene().document, &d)) return nullptr;
        for (const sg::Node &n : d.nodes)
            if (n.id == layer && n.Find(L"rig")) {
                const sd::PixelsRef file = page.projects.folder()->Get(scene().pixels.at(*n.Find(L"rig")));
                auto r = std::make_shared<rig::Rig>();
                return file && rig::Read(file->bytes.data(), file->bytes.size(), r.get(), nullptr) ? r : nullptr;
            }
        return nullptr;
    };
    const auto bend = [&](const std::wstring &text) {
        json::Value v;
        CHECK(json::Parse(L"[" + text + L"]", &v));
        const rigedit::Made made = rigedit::Make({rigOf(), hair, nullptr, 0}, v.Items());
        std::wstring file;
        page.projects.Gesture(0);
        if (!made.why.empty()) std::printf("  %ls\n", made.why.c_str());
        return made.why.empty() && page.projects.Bend(page.library, layer, made, false, &file, &page.made, &page.why) && page.projects.Save();
    };
    // A chain down the blue strand, which sways so that the theme is built as a scene, and a shape that pushes the
    // strand's middle over to the right.
    const auto at = [](double x, double y) { return Format(L"[%.5f,%.5f]", x / kWidth, y / kHeight); };
    CHECK(bend(LR"({"do":"draw","points":[)" + at(82, 50) + L"," + at(82, 100) + L"," + at(82, 150) + LR"(],"parts":2,"sway":{"strength":6}})"));
    CHECK(bend(LR"({"do":"shapeAdd"})") && page.made == std::vector<std::wstring>{L"shape-1"});
    CHECK(bend(LR"({"do":"sculpt","shape":"shape-1","kind":"push","points":[)" + at(82, 100) + L"," + at(94, 100) + LR"(],"radius":0.3,"softness":0.6,"strength":1})"));
    CHECK(page.Edit(LR"({"do":"boneSet","id":"layer-2/shape:shape-1","values":{"weight":0.5}})"));
    std::wstring theme;
    sg::Document built;
    const app::projectbuild::Outcome outcome = page.Build(&theme);
    if (outcome != app::projectbuild::Outcome::Done) std::printf("  not built (%d): %ls\n", (int)outcome, page.why.c_str());
    CHECK(outcome == app::projectbuild::Outcome::Done && page.library.LoadScene(theme, &built));
    theme::Theme t;
    CHECK(LoadTheme(theme, &t, nullptr));
    const std::string written = xml::Write(built.xml), weighed = "weight=\"0.5\"";
    CHECK(written.find("<shape id=\"shape-1\" " + weighed) != std::string::npos && scene().document.find("<shape id=\"shape-1\" " + weighed) != std::string::npos);
    const auto weigh = [&](std::string text, double w) {
        const size_t where = text.find("<shape id=\"shape-1\" " + weighed);
        char said[32];
        std::snprintf(said, sizeof said, "weight=\"%g\"", w);
        return text.replace(where + 20, weighed.size(), said);
    };
    constexpr int kW = 480, kH = 270;
    Stage drawer;
    scene::Live live;
    std::wstring why;
    const auto folder = page.projects.folder();
    const sd::Source source = [&](const std::wstring &name) { return folder->Get(name); };
    sd::State state = scene();
    CHECK(live.Open(state, source, kW, kH, &why));
    const auto stage = [&](double w) {
        state.document = weigh(scene().document, w);
        Shot p;
        if (!live.Update(state, source, &why)) return p;
        scene::LiveFrame f;
        for (const ULONGLONG end = GetTickCount64() + 40000; GetTickCount64() < end; Sleep(1))
            if (live.Frame({}, false, &f, &why) && f.current) {
                p.width = f.width, p.height = f.height, p.bgra = f.bgra;
                break;
            }
        return p;
    };
    const auto library = [&](double w) {
        const std::string text = weigh(written, w);
        scene::Files files{{L"scene.xml", {text.begin(), text.end()}}};
        for (const std::wstring &name : sg::LibraryFiles(built)) {
            std::wstring path = WallpaperDir(t.wallpaper) + L"\\" + name;
            std::replace(path.begin(), path.end(), L'/', L'\\');
            std::vector<uint8_t> bytes;
            CHECK(secure::ReadFileBytes(path, &bytes, 1 << 28));
            files.push_back({name, std::move(bytes)});
        }
        scene::Renderer renderer;
        if (!renderer.Open(drawer.device.Get(), files, kW, kH, 0, &why)) return Shot{};
        return drawer.Frame(renderer, kW, kH, 0);
    };
    // Where the blue strand is, by the middle of its pixels across each row, and how many there are.
    struct Blue { double x = 0, y = 0; int n = 0; };
    const auto blue = [](const Shot &p) {
        Blue b;
        for (int y = 0; y < p.height; ++y)
            for (int x = 0; x < p.width; ++x) {
                const auto c = p.At(x, y);
                if (c[2] > 150 && c[0] < 90) b.x += x, b.y += y, ++b.n;
            }
        if (b.n) b.x /= b.n, b.y /= b.n;
        return b;
    };
    double first = 0;
    for (const double w : {0.0, 0.5, 1.0}) {
        const Shot a = stage(w), b = library(w);
        CHECK(!a.bgra.empty() && !b.bgra.empty() && a.width == b.width && a.height == b.height);
        if (a.bgra.empty() || b.bgra.empty()) return;
        const Blue sa = blue(a), sb = blue(b);
        std::printf("  weight %.1f: the strand on the stage at %.2f, %.2f (%d), built at %.2f, %.2f (%d), furthest %d\n", w, sa.x, sa.y, sa.n, sb.x, sb.y, sb.n, Furthest(a, b));
        CHECK(sa.n > 200 && std::abs(sa.n - sb.n) < sa.n / 20 && std::abs(sa.x - sb.x) < 0.25 && std::abs(sa.y - sb.y) < 0.25);
        if (w == 0) first = sa.x;
        else CHECK(sa.x - first > w * 1.5);
    }
}
