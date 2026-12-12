// What a scene's frame depends on: the renderer draws a frame again when one of those has changed since the frame
// before, and only then (Renderer::State::Key). Here on WARP each of them is moved by itself, the time standing still
// unless it is the time: the frame must be the one a renderer that has drawn nothing before makes. And a scene in which
// nothing moves must not be drawn again however much time passes.
#include "check.h"
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include "animelogon/rig.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenehost.h"
#include "animelogon/text.h"
#include "renderer.h"
#include "texencode.h"
using namespace animelogon;
using Microsoft::WRL::ComPtr;
namespace sg = animelogon::scenegraph;
namespace {

constexpr int kWide = 160, kHigh = 100;

// Two seconds at 30 frames a second, 64 x 64: a square in the colour of the slot "paint", which goes across.
const std::string kLottie = R"({"v":"5.7.0","fr":30,"ip":0,"op":60,"w":64,"h":64,"nm":"test","ddd":0,"assets":[],
"layers":[{"ddd":0,"ind":1,"ty":4,"nm":"box","sr":1,
"ks":{"o":{"a":0,"k":100},"r":{"a":0,"k":0},"p":{"a":1,"k":[{"t":0,"s":[8,32,0],"i":{"x":1,"y":1},"o":{"x":0,"y":0}},{"t":59,"s":[56,32,0]}]},
"a":{"a":0,"k":[0,0,0]},"s":{"a":0,"k":[100,100,100]}},
"ao":0,"ip":0,"op":60,"st":0,"bm":0,
"shapes":[{"ty":"gr","nm":"g","it":[
{"ty":"rc","nm":"r","d":1,"s":{"a":0,"k":[24,40]},"p":{"a":0,"k":[0,0]},"r":{"a":0,"k":0}},
{"ty":"fl","nm":"f","c":{"a":0,"k":[1,0,0,1],"sid":"paint"},"o":{"a":0,"k":100},"r":1},
{"ty":"tr","p":{"a":0,"k":[0,0]},"a":{"a":0,"k":[0,0]},"s":{"a":0,"k":[100,100]},"r":{"a":0,"k":0},"o":{"a":0,"k":100}}
]}]}]})";
// Stripes of everything an author's shader is given, side by side: first what both kinds have, then for an effect the
// picture and the mask.
const std::string kEverything =
    "float4 Told(float2 uv) {\n"
    "    const float values[12] = {frac(time * 0.3), day, battery, progress, playing / 2, wake, audio.x, audio.y, audio.z, audio.w, month / 12, param[0].x};\n"
    "    return float4(values[min(11, (uint)(uv.x * 12))].xxx, 1);\n}\n";
const std::string kLayerShader = kEverything + "float4 main(float2 uv : TEXCOORD0) : SV_Target { return Told(uv); }\n";
const std::string kEffectShader = kEverything + "float4 main(float2 uv : TEXCOORD0) : SV_Target {\n"
                                                "    float4 c = source.Sample(linearClamp, uv);\n"
                                                "    return lerp(c, Told(uv) * c.a, 0.5 * mask.Sample(linearClamp, uv).r);\n}\n";

// Everything a frame is drawn from besides the scene itself.
struct Moment {
    scene::Inputs in;
    float scale = 1;
    RenderQuality quality = RenderQuality::High;
    int particles = 100;
    ID3D11Texture2D *video = nullptr;
    Moment() {
        in.data.time = 2.37;
        in.data.day = .4;
        in.data.battery = .6, in.data.progress = .3;
        in.data.mediaState = L"paused";
    }
};
using Change = std::function<void(Moment &)>;

struct Stage {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    scene::Files files;
    int wide = kWide;  // the stage's own width, in points
    Stage() {
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
        // Specks over a slope, in a soft-edged oval, so that whatever is done to a picture shows.
        const auto specks = [](uint32_t salt) {
            return [salt](int x, int y) {
                uint32_t h = (uint32_t)x * 1597334677u ^ (uint32_t)y * 3812015801u ^ salt;
                h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
                const double from = std::hypot((x - 29.5) / 30, (y - 19.5) / 20);
                const uint32_t alpha = (uint32_t)std::lround(255 * std::clamp((1.05 - from) * 8, 0.0, 1.0));
                return alpha << 24 | (60 + x * 2 + (h & 63)) << 16 | (40 + y * 3 + (h >> 8 & 63)) << 8 | (h >> 16 & 255);
            };
        };
        Picture(L"one.tex", scene::TextureKind::Exact, specks(0));
        Picture(L"two.tex", scene::TextureKind::Exact, specks(0x5A5A1234u));
        // The same to the very sides of its box.
        Picture(L"slab.tex", scene::TextureKind::Exact, [&](int x, int y) { return specks(0)(x, y) | 0xFF000000u; });
        const auto where = [](auto in) { return [in](int x, int y) { return in(x, y) ? 0xFFFFFFFFu : 0xFF000000u; }; };
        Picture(L"left.tex", scene::TextureKind::Mask, where([](int x, int) { return x < 30; }));
        Picture(L"top.tex", scene::TextureKind::Mask, where([](int, int y) { return y < 20; }));
        files.push_back({L"one.rig", Rig()});
        const auto text = [&](const wchar_t *name, const std::string &s) { files.push_back({name, {s.begin(), s.end()}}); };
        text(L"box.json", kLottie);
        text(L"told.hlsl", kLayerShader);
        text(L"tells.hlsl", kEffectShader);
    }
    template <typename Paint> std::vector<uint8_t> Pixels(Paint paint) {
        std::vector<uint8_t> bgra(60 * 40 * 4);
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 60; ++x) {
                const uint32_t argb = paint(x, y);
                memcpy(&bgra[((size_t)y * 60 + x) * 4], &argb, 4);
            }
        return bgra;
    }
    template <typename Paint> void Picture(const std::wstring &name, scene::TextureKind kind, Paint paint) {
        std::vector<uint8_t> tex;
        std::wstring why;
        CHECK(scene::EncodeTexture(device.Get(), Pixels(paint).data(), 60, 40, 60 * 4, kind, &tex, &why));
        files.push_back({name, std::move(tex)});
    }
    // Two bones one after the other across the oval, and a shape that takes its right half down.
    static std::vector<uint8_t> Rig() {
        scenedraft::Pixels p{scenedraft::Format::Color, 60, 40, std::vector<uint8_t>(60 * 40 * 4, 255)};
        std::vector<rig::Bone> bones{{L"arm", -1, .05, .5, .5, .5}, {L"hand", 0, .5, .5, .95, .5}};
        rig::MeshOptions options;
        options.spacing = 1.0 / 12;
        rig::Mesh mesh;
        rig::Rig r;
        std::wstring why;
        CHECK(rig::BuildMesh(p, nullptr, &bones, options, &mesh, &why) && rig::Bind(mesh, bones, &r, &why));
        rig::Shape droop{L"droop", {}};
        for (size_t v = 0; v < r.mesh.vertices.size(); ++v)
            if (r.mesh.vertices[v].x > r.mesh.width / 2) droop.moves.push_back({(uint16_t)v, 0, (int16_t)(r.mesh.height / 5)});
        r.shapes = {droop};
        return rig::Write(r);
    }
    // The scene of `body`, with the assets it names.
    bool Import(const std::string &body, const std::string &settings, scene::Files *library) {
        const std::pair<const char *, const char *> assets[]{
            {"one", "<image id=\"one\" file=\"one.tex\" exact=\"true\"/>"}, {"two", "<image id=\"two\" file=\"two.tex\" exact=\"true\"/>"},
            {"slab", "<image id=\"slab\" file=\"slab.tex\" exact=\"true\"/>"},
            {"turns", "<frames id=\"turns\"><frame file=\"one.tex\"/><frame file=\"two.tex\"/></frames>"},
            {"left", "<mask id=\"left\" file=\"left.tex\"/>"}, {"top", "<mask id=\"top\" file=\"top.tex\"/>"},
            {"bones", "<rig id=\"bones\" file=\"one.rig\"/>"},
            {"box", "<lottie id=\"box\" file=\"box.json\"/>"}, {"told", "<shader id=\"told\" kind=\"layer\" file=\"told.hlsl\"/>"},
            {"tells", "<shader id=\"tells\" kind=\"effect\" file=\"tells.hlsl\"/>"}};
        std::string used;
        for (const auto &[id, element] : assets) {
            const std::string all = body + settings;
            for (size_t at = all.find(id); at != std::string::npos; at = all.find(id, at + 1)) {
                const char before = at ? all[at - 1] : ' ', after = all[at + strlen(id)];
                if ((before == '"' || before == ' ') && (after == '"' || after == ' ')) { used += element; break; }
            }
        }
        const std::string xml = "<scene format=\"3\" name=\"t\" width=\"" + std::to_string(wide) + "\" height=\"100\">" + (settings.empty() ? "" : "<settings>" + settings + "</settings>") +
                                (used.empty() ? "" : "<assets>" + used + "</assets>") + body + "</scene>";
        scene::Files package = files;
        package.push_back({L"scene.xml", {xml.begin(), xml.end()}});
        std::wstring why;
        if (scene::Import(device.Get(), package, library, &why)) return true;
        std::wprintf(L"    %s\n    %S\n", why.c_str(), xml.c_str());
        return false;
    }
    ComPtr<ID3D11Texture2D> Target(int w, int h, bool read) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = (UINT)w; d.Height = (UINT)h; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
        if (read) d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        else d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> t;
        device->CreateTexture2D(&d, nullptr, &t);
        return t;
    }
};

// A renderer with the output it draws into, as scene.exe has them.
struct Player {
    Stage &stage;
    scene::Renderer renderer;
    size_t room;
    scene::PieceLayout layout;
    ComPtr<ID3D11Texture2D> output, staging;
    ComPtr<ID3D11Query> statistics;
    bool opened = false;
    uint64_t shaded = 0;  // how often the last Draw ran a pixel shader
    Player(Stage &s, const scene::Files &library, size_t pieces = 0) : stage(s), room(pieces), layout(kWide, kHigh, pieces) {
        output = s.Target((int)layout.TextureWidth(), (int)layout.TextureHeight(), false);
        staging = s.Target((int)layout.TextureWidth(), (int)layout.TextureHeight(), true);
        const D3D11_QUERY_DESC d{D3D11_QUERY_PIPELINE_STATISTICS, 0};
        std::wstring why;
        opened = SUCCEEDED(s.device->CreateQuery(&d, &statistics)) && renderer.Open(s.device.Get(), library, kWide, kHigh, 0, &why);
        if (!opened) std::wprintf(L"    %s\n", why.c_str());
    }
    // Without a scene yet: one being made (Renderer::OpenDraft).
    explicit Player(Stage &s) : stage(s), room(0), layout(kWide, kHigh, 0) {
        output = s.Target(kWide, kHigh, false);
        staging = s.Target(kWide, kHigh, true);
        const D3D11_QUERY_DESC d{D3D11_QUERY_PIPELINE_STATISTICS, 0};
        opened = SUCCEEDED(s.device->CreateQuery(&d, &statistics));
    }
    // The frame, and with pieces each within what it reaches.
    std::vector<uint8_t> Draw(const Moment &m) {
        renderer.SetQuality(m.quality);
        renderer.SetParticles(m.particles);
        float ms = 0;
        std::wstring why;
        scene::PiecesDrawn drawn;
        stage.context->Begin(statistics.Get());
        const bool ok = renderer.Draw(m.in, m.video, output.Get(), m.scale, &ms, &why, false, room, room ? &drawn : nullptr);
        stage.context->End(statistics.Get());
        if (!ok) { std::wprintf(L"    %s\n", why.c_str()); return {}; }
        D3D11_QUERY_DATA_PIPELINE_STATISTICS counted{};
        while (stage.context->GetData(statistics.Get(), &counted, sizeof(counted), 0) == S_FALSE) Sleep(0);
        shaded = counted.PSInvocations;
        stage.context->CopyResource(staging.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(stage.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return {};
        std::vector<uint8_t> out;
        for (size_t i = 0; i <= (room ? drawn.count : 0); ++i) {
            const POINT at = layout.At(i);
            const RECT whole{0, 0, kWide, kHigh}, r = i ? drawn.reach[i - 1] : whole;
            const LONG reach[4]{r.left, r.top, r.right, r.bottom};
            out.insert(out.end(), (const uint8_t *)reach, (const uint8_t *)(reach + 4));
            for (int y = r.top; y < r.bottom; ++y) {
                const uint8_t *row = (const uint8_t *)mapped.pData + (size_t)(at.y + y) * mapped.RowPitch + (size_t)(at.x + r.left) * 4;
                out.insert(out.end(), row, row + (size_t)(r.right - r.left) * 4);
            }
        }
        stage.context->Unmap(staging.Get(), 0);
        return out;
    }
};

int Furthest(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
    if (a.size() != b.size()) return 256;
    int most = 0;
    for (size_t i = 0; i < a.size(); ++i) most = std::max(most, std::abs(a[i] - b[i]));
    return most;
}

// Moves one input and no other: whether the frame is the one a renderer that has drawn nothing before makes, and goes
// back with the input; and whether the input changes the frame at all, without which that says nothing.
bool Followed(Stage &s, const std::string &what, const std::string &body, const Change &change, const std::string &settings = "", const Change &start = {},
              const std::vector<std::wstring> &pieces = {}) {
    scene::Files library;
    if (!s.Import(body, settings, &library)) { std::printf("    %s\n", what.c_str()); return false; }
    Player one(s, library, pieces.size()), other(s, library, pieces.size());
    if (!one.opened || !other.opened) { std::printf("    %s\n", what.c_str()); return false; }
    Moment before;
    before.in.pieces = pieces;
    if (start) start(before);
    Moment after = before;
    change(after);
    const auto first = one.Draw(before), moved = one.Draw(after), fresh = other.Draw(after), back = one.Draw(before);
    const bool changes = Furthest(first, fresh) > 3, same = !moved.empty() && moved == fresh && back == first;
    if (!changes) std::printf("    %s: changes nothing\n", what.c_str());
    if (!same)
        std::printf("    %s: %s\n", what.c_str(), moved == first ? "the frame stays as it was" : "the frame is another than one drawn afresh");
    return changes && same;
}

const Change kWake = [](Moment &m) { m.in.data.wake = 1; };
// A property on its way from one value to another as the sign-in is woken.
std::string Driven(const std::string &property, const std::string &from, const std::string &to) {
    return "<drive property=\"" + property + "\" by=\"wake\" from=\"" + from + "\" to=\"" + to + "\"/>";
}
// A setting `c` with two values, the first until it is changed.
std::string Either(const std::string &a, const std::string &b) {
    return "<choice id=\"c\" label=\"c\" default=\"" + a + "\"><option value=\"" + a + "\" label=\"a\"/><option value=\"" + b + "\" label=\"b\"/></choice>";
}
Change Chosen(const std::string &value) {
    return [value](Moment &m) { m.in.values[L"c"] = FromUtf8(value); };
}
std::string Grouped(const std::string &body) { return "<group><effect type=\"grade\" brightness=\"0.1\"/>" + body + "</group>"; }
const std::string kBack = "<fill color=\"#304058\"/>";
// Nodes with `attributes` as well and `inside` them.
std::string Picture(const std::string &inside, const std::string &attributes = "") {
    return "<layer id=\"n\" source=\"one\" x=\"35\" y=\"22\" width=\"72\" height=\"48\" " + attributes + ">" + inside + "</layer>";
}
std::string Bent(const std::string &inside, const std::string &attributes = " rig=\"bones\"") {
    return "<layer id=\"n\" source=\"one\" x=\"35\" y=\"22\"" + attributes + ">" + inside + "</layer>";
}
std::string Particles(const std::string &inside, const std::string &attributes = "") {
    return "<particles id=\"n\" rate=\"30\" max=\"120\" lifetime=\"3\" size=\"14\" speed=\"30\" color=\"#FFC060\"" + attributes + ">" + inside + "</particles>";
}
}  // namespace

// Where a node is and how it lies on what is below it: each by itself, on the stage and in a group whose own picture is
// kept, and in the scene's pieces.
TEST(SceneFrameFollowsWhereItsNodesAre) {
    Stage s;
    struct Row {
        std::string property, from, to;
    };
    const Row moved[]{{"x", "35", "60"}, {"y", "22", "40"}, {"width", "72", "40"}, {"height", "48", "20"}, {"rotation", "0", "30"}, {"scale", "1", "1.4"},
                      {"scale-x", "1", "0.5"}, {"scale-y", "1", "0.5"}, {"opacity", "1", "0.4"}, {"opacity", "0", "1"}};
    for (const Row &r : moved) {
        const std::string drive = Driven(r.property, r.from, r.to);
        CHECK(Followed(s, "a layer's " + r.property, kBack + Picture(drive), kWake));
        CHECK(Followed(s, "a layer's " + r.property + " in a group", kBack + Grouped(Picture(drive)), kWake));
        CHECK(Followed(s, "a layer's " + r.property + " under an effect", kBack + Picture(drive + "<effect type=\"blur\" radius=\"0.03\"/>"), kWake));
        CHECK(Followed(s, "a layer's " + r.property + " in a piece", kBack + Picture(drive), kWake, "", {}, {L"n"}));
        const std::string fill = "<fill id=\"n\" color=\"#E0A040\" x=\"35\" y=\"22\" width=\"72\" height=\"48\">" + drive + "</fill>";
        CHECK(Followed(s, "a fill's " + r.property, kBack + fill, kWake));
        if (r.property == "width" || r.property == "height") continue;
        const std::string group = "<group id=\"n\" x=\"35\" y=\"22\">" + drive + "<layer source=\"one\"/><layer source=\"two\" x=\"30\" y=\"10\"/></group>";
        CHECK(Followed(s, "a group's " + r.property, kBack + group, kWake));
    }
    for (const auto &[attribute, a, b] : std::vector<std::array<std::string, 3>>{
             {"anchor", "top-left", "center"}, {"blend", "normal", "multiply"}, {"blend", "overlay", "color-dodge"}, {"full", "false", "true"},
             {"mask", "left", "top"}, {"source", "one", "two"}}) {
        const std::string layer = "<layer id=\"n\" x=\"35\" y=\"22\" rotation=\"10\" " + (attribute == "source" ? "" : std::string("source=\"one\" ")) + attribute + "=\"$c\"/>";
        CHECK(Followed(s, "a layer's " + attribute, kBack + layer, Chosen(b), Either(a, b)));
        CHECK(Followed(s, "a layer's " + attribute + " in a group", kBack + Grouped("<fill color=\"#806040\"/>" + layer), Chosen(b), Either(a, b)));
        CHECK(Followed(s, "a layer's " + attribute + " in a piece", kBack + layer, Chosen(b), Either(a, b), {}, {L"n"}));
    }
    CHECK(Followed(s, "a full layer's fit", kBack + "<layer source=\"one\" full=\"true\" fit=\"$c\"/>", Chosen("stretch"), Either("contain", "stretch")));
    CHECK(Followed(s, "a pivot", kBack + Picture("", "rotation=\"30\" pivot=\"$c\""), Chosen("0.9 0.9"), Either("0 0", "0.9 0.9")));
    CHECK(Followed(s, "a group's pivot in a group", kBack + Grouped("<group rotation=\"30\" pivot=\"$c\">" + Picture("") + "</group>"), Chosen("0.9 0.9"), Either("0 0", "0.9 0.9")));
    CHECK(Followed(s, "a depth", "<camera><wave property=\"x\" amplitude=\"30\" period=\"8\"/></camera>" + kBack + Picture("", "depth=\"$c\""), Chosen("0"), Either("1", "0")));
    CHECK(Followed(s, "the display or the stage", "<camera><wave property=\"x\" amplitude=\"30\" period=\"8\"/></camera>" + kBack + Picture("", "space=\"$c\""), Chosen("screen"), Either("stage", "screen")));
    CHECK(Followed(s, "a condition", kBack + "<layer source=\"one\" when=\"$c=on\"/>", [](Moment &m) { m.in.values[L"c"] = L"on"; },
                   "<toggle id=\"c\" label=\"c\" default=\"off\"/>"));
    // What an effect pushes is held at a side of the display it comes to, in the node's own picture and in a group's.
    const std::string held = "<fill id=\"n\" color=\"#E0A040\" x=\"35\" y=\"22\" width=\"72\" height=\"48\"><effect type=\"wave\" amplitude=\"0.15\" length=\"0.4\"/>";
    const std::string down = "<drive property=\"y\" by=\"wake\" from=\"22\" to=\"52\"/>";
    CHECK(Followed(s, "a pushed node that comes to the side of the display", kBack + held + down + "</fill>", kWake));
    for (const auto &[from, to] : std::vector<std::pair<std::string, std::string>>{{"22", "60"}, {"60", "63"}})
        CHECK(Followed(s, "a pushed and bent layer that comes to the side of the display from " + from,
                       kBack + "<layer source=\"slab\" rig=\"bones\" x=\"35\" y=\"22\"><bone id=\"hand\" rotation=\"10\"/>"
                               "<effect type=\"wave\" amplitude=\"0.15\" length=\"0.4\"/>" + Driven("y", from, to) + "</layer>", kWake));
    CHECK(Followed(s, "a group whose pushed node comes to the side of the display", kBack + "<group>" + std::string("<drive property=\"y\" by=\"wake\" from=\"0\" to=\"30\"/>") +
                   "<effect type=\"grade\" brightness=\"0.1\"/>" + held + "</fill></group>", kWake));
    // A group in a group of a set size: what comes in beside it leaves less room for a point of it, while it goes on
    // covering the same pixels.
    CHECK(Followed(s, "how large the units in a group are",
                   kBack + "<group width=\"120\" height=\"75\"><group><effect type=\"grade\" brightness=\"0.1\"/><fill color=\"#A05030\"/>"
                           "<layer source=\"two\"/></group><fill x=\"160\" width=\"160\" height=\"100\" color=\"#205020\" when=\"$c=on\"/></group>",
                   Chosen("on"), "<toggle id=\"c\" label=\"c\" default=\"off\"/>"));
}

// What a node attached to a layer goes with, each by itself: where the layer is, its bones, its shapes, and the side of the
// display it is held at. The layer is drawn, or hidden so that the node alone says what changed.
TEST(SceneFrameFollowsWhatItsNodesAreAttachedTo) {
    Stage s;
    const std::string arm = "<bone id=\"arm\">", turned = arm + Driven("rotation", "0", "25") + "</bone>", posed = "<bone id=\"arm\" rotation=\"-20\"/>";
    struct Row {
        std::string what, at, inside;
    };
    const Row hosts[]{{"place", " x=\"35\" y=\"22\"", Driven("x", "35", "60")},
                      {"size", " x=\"35\" y=\"22\" width=\"60\" height=\"40\"", Driven("width", "60", "90")},
                      {"turn", " x=\"35\" y=\"22\"", Driven("rotation", "0", "30")},
                      {"bone", " x=\"35\" y=\"22\"", turned},
                      {"turned bone", " x=\"35\" y=\"22\"", arm + Driven("rotation", "8", "30") + "</bone>"},
                      {"stretched bone", " x=\"35\" y=\"22\"", arm + Driven("scale-x", "1", "1.4") + "</bone>"},
                      {"shape", " x=\"35\" y=\"22\"", "<shape id=\"droop\">" + Driven("weight", "0", "1") + "</shape>"},
                      {"shape of a bent one", " x=\"35\" y=\"22\"", posed + "<shape id=\"droop\">" + Driven("weight", "0.1", "1") + "</shape>"},
                      {"side of the display", " x=\"35\" y=\"30\"", posed + Driven("y", "30", "60")}};
    for (const Row &r : hosts)
        for (const std::string &hidden : {std::string(), std::string(" hidden=\"true\"")})
            for (const std::string &to : {std::string("h"), std::string("h/arm")}) {
                if (r.what.rfind("shape", 0) == 0 && to != "h") continue;  // a bone stays where it is
                const std::string host = "<layer id=\"h\" source=\"one\" rig=\"bones\"" + r.at + hidden + ">" + r.inside + "</layer>";
                const std::string on = " x=\"30\" y=\"5\" width=\"30\" height=\"20\" attach=\"" + to + "\"", name = "the " + r.what + " of what it is attached to, " + to + hidden;
                CHECK(Followed(s, name, kBack + host + "<layer id=\"n\" source=\"two\"" + on + "/>", kWake));
                CHECK(Followed(s, name + ", in a group", kBack + host + Grouped("<fill color=\"#806040\" width=\"160\" height=\"100\"/><layer id=\"n\" source=\"two\"" + on + "/>"), kWake));
                CHECK(Followed(s, name + ", under an effect", kBack + host + "<layer id=\"n\" source=\"two\"" + on + "><effect type=\"blur\" radius=\"0.03\"/></layer>", kWake));
                CHECK(Followed(s, name + ", a group", kBack + host + "<group id=\"n\"" + on + "><effect type=\"grade\" brightness=\"0.1\"/><layer source=\"two\"/></group>", kWake));
                CHECK(Followed(s, name + ", in a piece", kBack + host + "<layer id=\"n\" source=\"two\"" + on + "/>", kWake, "", {}, {L"n"}));
            }
    // The camera takes the layer farther past the upper side of the display, and a group with it that is all in sight: in
    // the group nothing is elsewhere than before but for what holds the layer at that side.
    CHECK(Followed(s, "how far what it is attached to is past the side of the display",
                   "<camera>" + Driven("y", "0", "8") + "</camera>" + kBack + "<layer id=\"h\" source=\"slab\" rig=\"bones\" hidden=\"true\" x=\"40\" y=\"-20\" width=\"80\" height=\"70\">"
                   "<bone id=\"arm\" rotation=\"20\"/></layer><group x=\"20\" y=\"15\" width=\"120\" height=\"70\"><effect type=\"grade\" brightness=\"0.1\"/>"
                   "<layer source=\"two\" x=\"20\" y=\"45\" width=\"40\" height=\"20\" attach=\"h\"/></group>", kWake));
    // One without a size of its own is as large as that layer is written, which here is all that a setting changes.
    for (const std::string &to : {std::string("h"), std::string("h/arm")})
        CHECK(Followed(s, "how large what it is attached to is written, " + to,
                       kBack + "<layer id=\"h\" source=\"one\" rig=\"bones\" hidden=\"true\" x=\"35\" y=\"22\" width=\"$c\" height=\"40\"/>" +
                               Grouped("<fill color=\"#C08040\" attach=\"" + to + "\"/>"),
                       Chosen("90"), Either("60", "90")));
}

TEST(SceneFrameFollowsTheCanvasAndTheCamera) {
    Stage s;
    const std::string body = kBack + Picture("<effect type=\"glow\" threshold=\"0.2\" radius=\"0.1\" strength=\"2\"/>");
    for (const auto &[property, from, to] : std::vector<std::array<std::string, 3>>{{"x", "0", "20"}, {"y", "0", "20"}, {"scale", "1", "1.3"}, {"rotation", "0", "15"}})
        CHECK(Followed(s, "the camera's " + property, "<camera>" + Driven(property, from, to) + "</camera>" + body, kWake));
    CHECK(Followed(s, "the canvas's resolution", body, [](Moment &m) { m.scale = .5f; }));
    CHECK(Followed(s, "the canvas's resolution in pieces", body, [](Moment &m) { m.scale = .5f; }, "", {}, {L"n"}));
    CHECK(Followed(s, "the quality", body, [](Moment &m) { m.quality = RenderQuality::Low; }, "", [](Moment &m) { m.quality = RenderQuality::Highest; }));
    CHECK(Followed(s, "which pieces", body + "<layer id=\"m\" source=\"two\"/>", [](Moment &m) { m.in.pieces = {L"m", L"m"}; }, "", {}, {L"n", L"m"}));
    CHECK(Followed(s, "the displays of a wall", kBack + "<layer source=\"one\" space=\"screen\" anchor=\"bottom-right\"/>",
                   [](Moment &m) { m.in.framing.displays = {{0, 0, .5, 1}, {.5, 0, 1, .5}}; }));
    CHECK(Followed(s, "how large the displays of a wall are", kBack + "<layer source=\"one\" space=\"screen\" anchor=\"bottom-right\"/>",
                   [](Moment &m) { m.in.framing.displays = {{0, 0, .5, 1}, {.5, 0, 1, .8}}; }, "",
                   [](Moment &m) { m.in.framing.displays = {{0, 0, .5, 1}, {.5, 0, 1, .5}}; }));
    // An output that has nothing of the scene yet gets its pieces, though nothing has changed.
    scene::Files library;
    CHECK(s.Import(body, "", &library));
    Player one(s, library, 1);
    Moment m;
    m.in.pieces = {L"n"};
    const auto first = one.Draw(m);
    one.output = s.Target((int)one.layout.TextureWidth(), (int)one.layout.TextureHeight(), false);
    CHECK(!first.empty() && one.Draw(m) == first);
    // A stage wider than the display.
    s.wide = 260;
    CHECK(Followed(s, "how the stage fits the display", body, [](Moment &to) { to.in.framing.fit = Scaling::Fit; }));
    CHECK(Followed(s, "the focal point", body, [](Moment &to) { to.in.framing.focus.x = .1f; }));
}

// What a node shows, by itself and in its own picture under an effect and in a group's.
TEST(SceneFrameFollowsWhatItsNodesShow) {
    Stage s;
    const auto everywhere = [&](const std::string &what, const std::string &open, const std::string &close, const Change &change, const std::string &settings = "",
                                const Change &start = {}) {
        CHECK(Followed(s, what, kBack + open + close, change, settings, start));
        CHECK(Followed(s, what + " under an effect", kBack + open + "<effect type=\"grade\" brightness=\"0.1\"/>" + close, change, settings, start));
        CHECK(Followed(s, what + " under an effect that spreads", kBack + open + "<effect type=\"blur\" radius=\"0.02\"/>" + close, change, settings, start));
        CHECK(Followed(s, what + " in a group", kBack + Grouped(open + close), change, settings, start));
    };
    const Change later = [](Moment &m) { m.in.data.time = 2.6; };
    const std::string fill = "<fill x=\"35\" y=\"22\" width=\"72\" height=\"48\" ";
    everywhere("a fill's colour", fill + ">" + Driven("color", "#E0A040", "#4060E0"), "</fill>", kWake);
    everywhere("a fill's colours", fill + "colors=\"$c\">", "</fill>", Chosen("#FF0000 0%, #0000FF 100%"), Either("#000000 0%, #FFFFFF 100%", "#FF0000 0%, #0000FF 100%"));
    everywhere("a fill's direction", fill + "colors=\"#000000 0%, #FFFFFF 100%\" gradient=\"$c\">", "</fill>", Chosen("horizontal"), Either("vertical", "horizontal"));
    everywhere("a frame sequence", "<layer source=\"turns\" fps=\"1\" x=\"35\" y=\"22\">", "</layer>", [](Moment &m) { m.in.data.time = 3.5; });
    everywhere("a Lottie animation's time", "<layer source=\"box\" x=\"35\" y=\"22\">", "</layer>", later);
    everywhere("a Lottie animation's slot", "<layer source=\"box\" x=\"35\" y=\"22\"><slot id=\"paint\" value=\"$c\"/>", "</layer>", Chosen("#00C040"), Either("#FF0000", "#00C040"));
    const std::string bent = Bent(""), open = bent.substr(0, bent.size() - 8);
    const std::string arm = open + "<bone id=\"arm\">", hand = open + "<bone id=\"hand\">";
    for (const auto &[property, from, to] :
         std::vector<std::array<std::string, 3>>{{"rotation", "0", "25"}, {"x", "0", "0.2"}, {"y", "0", "0.2"}, {"scale-x", "1", "1.4"}, {"scale-y", "1", "1.4"}})
        everywhere("a bone's " + property, hand + Driven(property, from, to) + "</bone>", "</layer>", kWake);
    for (const auto &[property, from, to] : std::vector<std::array<std::string, 3>>{
             {"strength", "0", "30"}, {"lag", "0", "2"}, {"irregularity", "0", "1"}, {"lean", "0", "20"}, {"phase", "0", "0.5"}})
        everywhere("a sway's " + property, arm + "<sway strength=\"30\" period=\"5\"/>" + Driven("sway." + property, from, to) + "</bone>", "</layer>", kWake);
    everywhere("a sway's time", arm + "<sway strength=\"30\" period=\"4\"/></bone>", "</layer>", later);
    everywhere("a shape's weight", open + "<shape id=\"droop\">" + Driven("weight", "0", "1") + "</shape>", "</layer>", kWake);
}

// An author's shader is given the time, the moment's data and its slots, and may read any of them.
TEST(SceneFrameFollowsWhatItsShadersRead) {
    Stage s;
    const std::pair<const char *, Change> inputs[]{
        {"time", [](Moment &m) { m.in.data.time = 3; }}, {"the time of day", [](Moment &m) { m.in.data.day = .9; }},
        {"waking", kWake}, {"the battery", [](Moment &m) { m.in.data.battery = .1; }},
        {"the media's progress", [](Moment &m) { m.in.data.progress = .9; }}, {"the month", [](Moment &m) { m.in.data.month = 11; }},
        {"whether media plays", [](Moment &m) { m.in.data.mediaState = L"playing"; }}, {"the level", [](Moment &m) { m.in.data.audio[0] = .8; }},
        {"the bass", [](Moment &m) { m.in.data.audio[1] = .8; }}, {"the middle", [](Moment &m) { m.in.data.audio[2] = .8; }},
        {"the treble", [](Moment &m) { m.in.data.audio[3] = .8; }}, {"a slot", Chosen("1")}};
    const std::string slot = "<param slot=\"0\" value=\"$c\"/>", layer = "<layer source=\"told\" x=\"20\" y=\"20\" width=\"120\" height=\"60\">" + slot;
    const std::string effect = "<effect id=\"e\" source=\"tells\">" + slot + "</effect>";
    for (const auto &[input, change] : inputs) {
        const std::string what = input;
        const std::string settings = Either("0", "1");
        CHECK(Followed(s, what + " in a layer shader", kBack + layer + "</layer>", change, settings));
        CHECK(Followed(s, what + " in a layer shader under an effect", kBack + layer + "<effect type=\"grade\" brightness=\"0.1\"/></layer>", change, settings));
        CHECK(Followed(s, what + " in a layer shader in a group", kBack + Grouped(layer + "</layer>"), change, settings));
        CHECK(Followed(s, what + " in an effect shader", kBack + Picture(effect), change, settings));
        CHECK(Followed(s, what + " in an effect shader in a group", kBack + Grouped(Picture(effect)), change, settings));
    }
    CHECK(Followed(s, "a layer shader's slot on its way", kBack + "<layer source=\"told\" full=\"true\"><param slot=\"0\" value=\"0\"/>" + Driven("param.0", "0", "1") + "</layer>", kWake));
    CHECK(Followed(s, "an effect shader's slot on its way", kBack + Picture("<effect id=\"e\" source=\"tells\"><param slot=\"0\" value=\"0\"/></effect>" + Driven("e.0", "0", "1")), kWake));
}

// Every effect: each of its numbers and colours, how much of it shows, its mask; and the time, of those and only those
// the format says move by themselves.
TEST(SceneFrameFollowsItsEffects) {
    Stage s;
    // What has to be so for a property to show; the rest shows as the effect is by default.
    const std::map<std::string, std::string> showing{
        {"bend", "strength=\"1\""}, {"breathe", "amount=\"0.15\""}, {"wave", "amplitude=\"0.1\""}, {"rings", "amplitude=\"0.08\""}, {"flow", "amount=\"0.15\" speed=\"0.4\""},
        {"water", "strength=\"1\" horizon=\"0.1 0.1\" glints=\"1\""}, {"pan", "speed-x=\"0.13\""}, {"jitter", "amount=\"0.1\" rate=\"0.7\""},
        {"glow", "strength=\"2\" radius=\"0.1\" threshold=\"0.1\""}, {"rays", "strength=\"3\""}, {"sheen", "width=\"0.6\" period=\"15\" strength=\"2\""},
        {"flicker", "amount=\"0.9\" rate=\"1.3\""}, {"grade", "contrast=\"1.3\""}, {"tint", "amount=\"0.7\" color=\"#FF8000\""}, {"blur", "radius=\"0.05\""},
        {"haze", "amount=\"0.05\""}, {"split", "amount=\"0.02\""}, {"grain", "amount=\"0.9\""}};
    const Change later = [](Moment &m) { m.in.data.time = 3.1; };
    std::set<std::wstring> seen;
    for (const sg::AttributeInfo &a : sg::AttributeTable()) {
        if (a.element.rfind(L"effect ", 0) || !a.animated || a.name == L"mix") continue;
        const std::string type = ToUtf8(a.element.substr(7)), name = ToUtf8(a.name);
        const std::string effect = "<effect id=\"e\" type=\"" + type + "\" " + (showing.count(type) ? showing.at(type) : "") + "/>";
        seen.insert(a.element.substr(7));
        const bool colour = a.type == L"color";
        const double low = a.low, high = std::min(a.high, a.low + (a.name == L"period" ? 12 : a.high - a.low));
        const std::string from = colour ? "#FF2020" : ToUtf8(Format(L"%g", low + (high - low) * .15)), to = colour ? "#2020FF" : ToUtf8(Format(L"%g", low + (high - low) * .75));
        const std::string inside = effect + Driven("e." + name, from, to);
        CHECK(Followed(s, type + "'s " + name, kBack + Picture(inside), kWake));
        // Those that spread run over the bent layer, in a picture kept beside the one at rest.
        if (type == "glow" || type == "rays" || type == "blur")
            CHECK(Followed(s, type + "'s " + name + " on a bent layer", kBack + Bent("<bone id=\"hand\" rotation=\"20\"/>" + inside), kWake));
    }
    CHECK(seen.size() == sg::EffectTypes().size());
    {
        // One that shows nothing for now, as its mix comes and goes, keeps the room it asks for round the picture, and
        // with more room the picture's pixels are read from other places.
        scene::Files library;
        CHECK(s.Import(kBack + Picture("<effect id=\"e\" type=\"blur\" mix=\"0\"/><wave property=\"e.mix\" amplitude=\"0\" period=\"3\"/>" +
                                           Driven("e.radius", "0", "0.1"), "rotation=\"17\" scale=\"1.37\""), "", &library));
        Player one(s, library), other(s, library);
        Moment m;
        one.Draw(m);
        m.in.data.wake = 1;
        CHECK(one.Draw(m) == other.Draw(m) && one.shaded > 0);
    }
    sg::Document d;
    std::wstring why;
    for (const std::wstring &wide : sg::EffectTypes()) {
        const std::string type = ToUtf8(wide), as = "type=\"" + type + "\" " + (showing.count(type) ? showing.at(type) : "");
        const std::string effect = "<effect id=\"e\" " + as + "/>";
        CHECK(Followed(s, type + "'s mix", kBack + Picture(effect + Driven("e.mix", "0.2", "0.9")), kWake));
        CHECK(Followed(s, type + " coming from nothing", kBack + Picture(effect + Driven("e.mix", "0", "1")), kWake));
        CHECK(Followed(s, type + "'s mask", kBack + Picture("<effect mask=\"$c\" " + as + "/>"), Chosen("top"), Either("left", "top")));
        CHECK(Followed(s, type + "'s mask on a bent layer", kBack + Bent("<bone id=\"hand\" rotation=\"20\"/><effect mask=\"$c\" " + as + "/>"), Chosen("top"), Either("left", "top")));
        CHECK(Followed(s, type + "'s condition", kBack + Picture("<effect when=\"$c=on\" " + as + "/>"), Chosen("on"), "<toggle id=\"c\" label=\"c\" default=\"off\"/>"));
        const std::string moves = kBack + Picture(effect);
        CHECK(sg::Parse("<scene format=\"3\" name=\"t\" width=\"160\" height=\"100\"><assets><image id=\"one\" file=\"one.tex\"/></assets>" + moves + "</scene>", sg::Mode::Package, &d, &why));
        if (sg::EffectMoves(d.nodes[1].effects[0])) {
            CHECK(Followed(s, type + "'s time", moves, later));
            CHECK(Followed(s, type + "'s time in a group", kBack + Grouped(Picture(effect)), later));
            continue;
        }
        // Said to stand still: a renderer that has drawn nothing before makes the same frame at any time.
        scene::Files library;
        CHECK(s.Import(moves, "", &library));
        Player one(s, library), other(s, library);
        Moment now, then;
        later(then);
        const auto a = one.Draw(now), b = other.Draw(then);
        if (a != b) std::printf("    %s moves with the time\n", type.c_str());
        CHECK(!a.empty() && a == b);
    }
}

TEST(SceneFrameFollowsItsParticles) {
    Stage s;
    const std::string wind = " gravity=\"10\" turbulence=\"10\" turbulence-scale=\"40\" vortex=\"40\" distance=\"0 0.9\" defocus=\"0.6\"";
    for (const auto &[property, from, to] : std::vector<std::array<std::string, 3>>{
             {"rate", "10", "35"}, {"speed", "20", "60"}, {"wind", "0", "30"}, {"size", "6", "20"}, {"color", "#FFC060", "#4060FF"}, {"sway", "0", "30"},
             {"twinkle", "0", "1"}, {"focus", "0", "1"}, {"defocus", "0", "1"}, {"turbulence", "0", "40"}, {"opacity", "1", "0.3"}, {"x", "0", "30"}, {"width", "160", "60"}}) {
        CHECK(Followed(s, "particles' " + property, kBack + Particles(Driven(property, from, to), wind), kWake));
        CHECK(Followed(s, "particles' " + property + " in a group", kBack + Grouped(Particles(Driven(property, from, to), wind)), kWake));
    }
    for (const auto &[attribute, a, b] : std::vector<std::array<std::string, 3>>{
             {"source", "one", "two"}, {"preset", "snow", "fireflies"}, {"emit", "top", "area"}, {"angle", "90", "45"}, {"spread", "10", "90"}, {"drag", "0", "2"},
             {"spin", "0", "200"}, {"size-end", "14", "2"}, {"opacity-end", "1", "0"}, {"color-end", "#FFFFFF", "#0000FF"}, {"fade", "0", "0.5"}, {"seed", "1", "2"},
             {"stretch", "0", "0.5"}, {"size-random", "1 1", "0.2 2"}, {"speed-random", "1 1", "0.2 2"}, {"opacity-random", "1 1", "0.1 0.4"},
             {"rotation-random", "0 0", "45 90"}, {"distance", "0 0", "0.5 1"}, {"vortex", "0", "90"}, {"turbulence-speed", "0.5", "3"}, {"mask", "left", "top"}}) {
        const std::string more = " " + attribute + "=\"$c\"" + (attribute == "source" ? "" : " source=\"two\"") + (attribute == "turbulence-speed" ? " turbulence=\"30\"" : "");
        CHECK(Followed(s, "particles' " + attribute, kBack + Particles("", more), Chosen(b), Either(a, b)));
        CHECK(Followed(s, "particles' " + attribute + " in a group", kBack + Grouped(Particles("", more)), Chosen(b), Either(a, b)));
    }
    const std::string second = " source=\"one $c\"";
    const std::pair<const char *, Change> rest[]{{"particles' time", [](Moment &m) { m.in.data.time = 2.4; }},
                                                 {"particles' density", [](Moment &m) { m.particles = 30; }},
                                                 {"particles at a low quality", [](Moment &m) { m.quality = RenderQuality::Low; }}};
    for (const auto &[what, change] : rest) {
        CHECK(Followed(s, what, kBack + Particles("", " source=\"one\""), change));
        CHECK(Followed(s, std::string(what) + " in a group", kBack + Grouped(Particles("", " source=\"one\"")), change));
    }
    // Those blown in from beyond the display's sides come where the emitter's box reaches across all of it at rest, however
    // wide it is now.
    CHECK(Followed(s, "how far particles' box reaches at rest", kBack + Particles("<drive property=\"width\" by=\"wake\" from=\"$c\" to=\"160\"/>", " wind=\"60\" height=\"100\""),
                   Chosen("160"), Either("60", "160"), kWake));
    CHECK(Followed(s, "the mask particles are born on", kBack + Particles("", " emit=\"mask\" emit-mask=\"$c\""), Chosen("top"), Either("left", "top")));
    CHECK(Followed(s, "the mask particles are born on, in a group", kBack + Grouped(Particles("", " emit=\"mask\" emit-mask=\"$c\"")), Chosen("top"), Either("left", "top")));
    const auto life = [](const std::string &property, const std::string &value) {
        return Particles("<over-life property=\"" + property + "\"><key at=\"0\" value=\"" + value + "\"/><key at=\"1\" value=\"$c\"/></over-life>");
    };
    for (const auto &[property, a, b] : std::vector<std::array<std::string, 3>>{{"size", "1", "3"}, {"opacity", "1", "0"}, {"color", "#FFFFFF", "#0000FF"}}) {
        CHECK(Followed(s, "particles' " + property + " over their lives", kBack + life(property, a), Chosen(b), Either(a, b)));
        CHECK(Followed(s, "particles' " + property + " over their lives, in a group", kBack + Grouped(life(property, a)), Chosen(b), Either(a, b)));
    }
}

// Time, as it moves what follows it, with the key as the only thing that says so.
TEST(SceneFrameFollowsTheTime) {
    Stage s;
    const Change later = [](Moment &m) { m.in.data.time = 3; };
    const std::pair<const char *, std::string> motions[]{
        {"keys", "<keys property=\"x\"><key at=\"0\" value=\"0\"/><key at=\"12\" value=\"120\"/></keys>"},
        {"a wave", "<wave property=\"x\" amplitude=\"20\" period=\"5\"/>"},
        {"a wander", "<wander property=\"x\" amplitude=\"40\" period=\"2\"/>"},
        {"added keys", "<keys property=\"rotation\" add=\"true\"><key at=\"0\" value=\"0\"/><key at=\"12\" value=\"300\"/></keys>"}};
    for (const auto &[what, motion] : motions) {
        // Alone, and with a fill and a group below it.
        CHECK(Followed(s, what, Picture(motion), later));
        CHECK(Followed(s, std::string(what) + " over a fill", kBack + Picture(motion), later));
        CHECK(Followed(s, std::string(what) + " in a group", kBack + Grouped(Picture(motion)), later));
    }
}

// The video is whatever frame of it the parent has handed over last: by its number, and the first one as it comes.
TEST(SceneFrameFollowsItsVideo) {
    Stage s;
    // A film of one colour a frame, drawn over by the next as the parent's is.
    const auto film = s.Target(32, 20, false);
    const auto shows = [&](float r, float g, float b) {
        ComPtr<ID3D11RenderTargetView> view;
        s.device->CreateRenderTargetView(film.Get(), nullptr, &view);
        const float colour[4]{r, g, b, 1};
        s.context->ClearRenderTargetView(view.Get(), colour);
    };
    const std::string layer = "<layer source=\"film\" full=\"true\"/>";
    for (const std::string &body : {layer, kBack + layer, kBack + Grouped(layer), kBack + "<layer source=\"film\" full=\"true\"><effect type=\"grade\" brightness=\"-0.1\"/></layer>"}) {
        const std::string xml = "<scene format=\"3\" name=\"t\" width=\"160\" height=\"100\"><assets><video id=\"film\" file=\"film.mp4\"/></assets>" + body + "</scene>";
        sg::Document d, stored;
        std::wstring why;
        CHECK(sg::Parse(xml, sg::Mode::Package, &d, &why) && sg::Stored(d, &stored, &why));
        const std::string text = sg::Write(stored);
        scene::Files library{{L"scene.xml", {text.begin(), text.end()}}, {sg::PosterName(*stored.FindAsset(L"film")), s.files[0].bytes}};
        Player one(s, library);
        CHECK(one.opened);
        if (!one.opened) continue;
        Moment m;
        const auto poster = one.Draw(m);
        shows(.8f, .1f, .1f);
        m.video = film.Get();
        const auto first = one.Draw(m);
        CHECK(Furthest(poster, first) > 20);
        shows(.1f, .8f, .1f);
        m.in.videoSequence = 2;
        const auto second = one.Draw(m);
        CHECK(Furthest(first, second) > 20);
        // Between two frames of the video nothing changes, however much time passes.
        m.in.data.time += .02;
        CHECK(one.Draw(m) == second && one.shaded == 0);
    }
}

// While a scene is being made its pixels change under the same names: a picture's, wherever it is worn, and a mask's,
// whatever it is for.
TEST(SceneFrameFollowsPixelsThatAreEdited) {
    Stage s;
    const std::vector<uint8_t> rigFile = Stage::Rig();
    const std::string spread = "<effect type=\"blur\" radius=\"0.02\"/>", bent = "<bone id=\"hand\" rotation=\"25\"/>";
    // A bent layer that the display's lower side cuts off and that is not seen itself, and where on it another one lies.
    const auto Cut = [](const std::string &attributes) {
        return "<layer id=\"h\" source=\"one\" rig=\"bones\" hidden=\"true\" x=\"35\" y=\"62\"" + attributes + "><bone id=\"arm\" rotation=\"-30\"/></layer>";
    };
    const std::string lies = " x=\"5\" y=\"5\" width=\"50\" height=\"30\" attach=\"h\"";
    struct Row {
        const char *what;
        const wchar_t *asset;
        std::string body;
    };
    const Row rows[]{
        {"a layer's picture", L"one", Picture("")},
        {"a layer's picture under an effect", L"one", Picture(spread)},
        {"a bent layer's picture", L"one", Bent(bent + spread)},
        {"a layer's mask", L"left", Picture("", "mask=\"left\"")},
        {"a bent layer's mask", L"left", Bent(bent + spread, " rig=\"bones\" mask=\"left\"")},
        {"the mask of a pushed node at the side of the display", L"left",
         "<fill color=\"#E0A040\" x=\"35\" y=\"52\" width=\"72\" height=\"48\" mask=\"left\"><effect type=\"wave\" amplitude=\"0.15\" length=\"0.4\"/></fill>"},
        {"the mask of a pushed and bent layer at the side of the display", L"left",
         "<layer source=\"one\" rig=\"bones\" mask=\"left\" x=\"35\" y=\"60\"><bone id=\"hand\" rotation=\"10\"/><effect type=\"wave\" amplitude=\"0.15\" length=\"0.4\"/></layer>"},
        {"an effect's mask", L"left", Picture("<effect type=\"tint\" mask=\"left\"/>")},
        {"a spreading effect's mask on a bent layer", L"left", Bent(bent + "<effect type=\"blur\" radius=\"0.05\" mask=\"left\"/>")},
        {"a group's mask", L"left", "<group mask=\"left\">" + Picture("") + "</group>"},
        {"the picture at the side of the display of what a layer is attached to", L"one", Cut("") + "<fill color=\"#C08040\"" + lies + "/>"},
        {"the mask at the side of the display of what a layer is attached to", L"left", Cut(" mask=\"left\"") + "<fill color=\"#C08040\"" + lies + "/>"},
        {"what particles wear", L"one", Particles("", " source=\"one\"")},
        {"what some of the particles wear", L"two", Particles("", " source=\"one two\"")},
        {"particles' mask", L"left", Particles("", " mask=\"left\"")},
        {"the mask particles are born on", L"left", Particles("", " emit=\"mask\" emit-mask=\"left\"")}};
    const auto first = s.Pixels([](int x, int y) { return 0xFF000000u | (uint32_t)(x * 4) << 16 | (uint32_t)(y * 6) << 8 | 0x40u; });
    const auto second = s.Pixels([](int x, int y) { return (x / 6 + y / 6) % 2 ? 0xFFFFE040u : 0x30104080u; });
    // Edited, the mask lets the lower end through, which it has kept away before.
    std::vector<uint8_t> before(60 * 40, 0), after = before;
    for (size_t i = 0; i < before.size(); ++i) before[i] = i / 60 < 25 ? 255 : 0, after[i] = i % 60 > 20 && i / 60 > 12 ? 255 : 0;
    for (const Row &row : rows)
        for (const bool grouped : {false, true}) {
            // What something is attached to stays outside the group.
            const size_t apart = row.body.rfind("<layer id=\"h\"", 0) == 0 ? row.body.find("</layer>") + 8 : 0;
            const std::string body = kBack + row.body.substr(0, apart) + (grouped ? Grouped(row.body.substr(apart)) : row.body.substr(apart));
            std::map<std::wstring, uint32_t> named;
            std::string used;
            uint32_t next = 1;
            for (const wchar_t *id : {L"one", L"two", L"left"}) {
                if (body.find(ToUtf8(id) + "\"") == std::string::npos && body.find(ToUtf8(id) + " ") == std::string::npos) continue;
                named[id] = next++;
                const std::string name = ToUtf8(id), kind = name == "left" ? "mask" : "image";
                used += "<" + kind + " id=\"" + name + "\" file=\"" + name + ".png\"/>";
            }
            const bool rigged = body.find("bones") != std::string::npos;
            if (rigged) used += "<rig id=\"bones\" file=\"one.rig\"/>", named[L"bones"] = 9;
            const std::string xml = "<scene format=\"3\" name=\"t\" width=\"160\" height=\"100\"><assets>" + used + "</assets>" + body + "</scene>";
            const RECT all{0, 0, 60, 40};
            std::wstring why;
            const auto fill = [&](Player &p, const std::wstring &id, bool edited) {
                const bool mask = id == L"left";
                const auto &pixels = mask ? (edited ? after : before) : edited ? second : first;
                CHECK(p.renderer.FillPicture(named[id], all, pixels.data(), pixels.size(), &why));
            };
            // With `edited`, the asset has its second pixels from the start.
            const auto open = [&](Player &p, bool edited) {
                CHECK(p.renderer.OpenDraft(s.device.Get(), kWide, kHigh, &why));
                for (const auto &[id, number] : named) {
                    if (id == L"bones") { CHECK(p.renderer.KeepRig(number, rigFile.data(), rigFile.size(), &why)); continue; }
                    CHECK(p.renderer.MakePicture(number, id == L"left", 60, 40, &why));
                    fill(p, id, edited && id == row.asset);
                }
                if (p.renderer.Show(xml, named, &why)) return true;
                std::wprintf(L"    %s\n", why.c_str());
                return false;
            };
            Player one(s), other(s);
            if (!open(one, false) || !open(other, true)) { CHECK(false); continue; }
            const Moment m;
            const auto was = one.Draw(m);
            CHECK(one.Draw(m) == was && one.shaded == 0);
            fill(one, row.asset, true);
            const auto edited = one.Draw(m), fresh = other.Draw(m);
            if (Furthest(was, fresh) <= 3 || edited != fresh)
                std::printf("    %s%s: %s\n", row.what, grouped ? " in a group" : "", edited == was ? "the frame stays as it was" : edited == fresh ? "changes nothing" : "another frame");
            CHECK(Furthest(was, fresh) > 3 && edited == fresh);
        }
}

// Two layers that play the same animation: each has its own time of it, its own size, and the slots it says and no
// others, however the other one has them.
TEST(SceneLayersShareALottieAnimation) {
    Stage s;
    const std::string plain = "<layer source=\"box\" x=\"5\" y=\"10\"/>";
    const std::pair<const char *, std::string> pairs[]{
        {"alike", plain + "<layer source=\"box\" x=\"85\" y=\"10\"/>"},
        {"one with a slot", "<layer source=\"box\" x=\"85\" y=\"10\"><slot id=\"paint\" value=\"#00C040\"/></layer>" + plain},
        {"of two sizes", plain + "<layer source=\"box\" x=\"85\" y=\"10\" width=\"40\"/>"}};
    for (const auto &[what, body] : pairs) {
        CHECK(Followed(s, std::string("two layers of one animation, ") + what, kBack + body, [](Moment &m) { m.in.data.time = 2.6; }));
        // And the two as they are by themselves.
        scene::Files both, alone;
        CHECK(s.Import(kBack + body, "", &both) && s.Import(kBack + plain, "", &alone));
        Player one(s, both), other(s, alone);
        Moment m;
        one.Draw(m), other.Draw(m);
        m.in.data.time = 2.6;
        const auto pair = one.Draw(m), single = other.Draw(m);
        bool same = !pair.empty() && pair.size() == single.size();
        for (int y = 0; same && y < kHigh; ++y) same = !memcmp(&pair[16 + (size_t)y * kWide * 4], &single[16 + (size_t)y * kWide * 4], 75 * 4);
        if (!same) std::printf("    two layers of one animation, %s: the first is not as by itself\n", what);
        CHECK(same);
    }
}

// Where nothing moves, the frame before is handed over again: not a pixel is worked out, whatever the scene is made of.
TEST(SceneInWhichNothingMovesIsDrawnOnce) {
    Stage s;
    const std::string bent = Bent("<bone id=\"hand\" rotation=\"25\"/><shape id=\"droop\" weight=\"0.5\"/><effect type=\"blur\" radius=\"0.02\"/>");
    const std::pair<const char *, std::string> scenes[]{
        {"a picture", Picture("")},
        {"a fill", kBack + Picture("")},
        {"colours from side to side", "<fill colors=\"#000000 0%, #FFFFFF 100%\"/>" + Picture("")},
        {"a group", "<group x=\"10\">" + Picture("") + "</group>"},
        {"groups in groups, and effects that stand still",
         kBack + "<group opacity=\"0.7\">" + Grouped(Picture("<effect type=\"glow\"/><effect type=\"rays\"/><effect type=\"split\"/><effect type=\"tint\" amount=\"0.3\"/>")) + "</group>"},
        {"a bent layer", kBack + bent},
        {"a layer on a bent one", kBack + bent + Grouped("<layer source=\"two\" x=\"30\" width=\"30\" attach=\"n\"/>")},
        {"blends that read what is below", kBack + Picture("", "blend=\"overlay\" mask=\"left\"")},
        {"an effect that shows nothing of itself", kBack + Picture("<effect id=\"e\" type=\"bend\" mix=\"0\"/><drive property=\"e.mix\" by=\"wake\" from=\"0\" to=\"1\"/>")},
        {"a frame sequence between two frames", kBack + "<layer source=\"turns\" fps=\"1\" x=\"35\" y=\"22\"/>"},
        {"keys at rest", kBack + Picture("<keys property=\"x\" duration=\"1\" repeat=\"once\"><key at=\"0\" value=\"0\"/><key at=\"1\" value=\"50\"/></keys>")},
        {"a picture pinned to the display", kBack + "<layer source=\"one\" space=\"screen\" anchor=\"bottom-right\"/>"}};
    for (const auto &[what, body] : scenes)
        for (const std::vector<std::wstring> &pieces : {std::vector<std::wstring>{}, {L"n"}}) {
            if (!pieces.empty() && body.find("<group") != std::string::npos) continue;  // it is in no group
            scene::Files library;
            CHECK(s.Import(body, "", &library));
            Player one(s, library, pieces.size());
            if (!one.opened) { CHECK(false); continue; }
            Moment m;
            m.in.pieces = pieces;
            m.in.data.time = 2.1;
            const auto first = one.Draw(m);
            CHECK(!first.empty() && one.shaded > 0);
            for (const double time : {2.12, 2.4, 2.8}) {
                m.in.data.time = time;
                const bool same = one.Draw(m) == first;
                if (!same || one.shaded) std::printf("    %s%s: %s, %llu pixels worked out\n", what, pieces.empty() ? "" : " in pieces", same ? "the same" : "another frame", one.shaded);
                CHECK(same && one.shaded == 0);
            }
        }
}

// Where the camera takes a whole group along, the picture it keeps stays as it is, also with something in it that is
// attached to a layer beside it there: what that goes with is the same in the group, to the last digit.
TEST(SceneGroupWithAttachedLayersKeepsItsPicture) {
    Stage s;
    const std::string host = "<layer id=\"h\" source=\"one\" rig=\"bones\" x=\"41\" y=\"13\" scale=\"0.63\"><bone id=\"arm\" rotation=\"-20\"/></layer>";
    const auto shaded = [&](const std::string &attach) {
        scene::Files library;
        const std::string body = "<camera>" + Driven("x", "0", "7") + "</camera>" + kBack + "<group x=\"30\" y=\"24\" rotation=\"3\"><effect type=\"blur\" radius=\"0.02\"/>" + host +
                                 "<layer source=\"two\" x=\"7\" y=\"3\" width=\"30\" height=\"20\"" + attach + "/></group>";
        CHECK(s.Import(body, "", &library));
        Player one(s, library);
        Moment m;
        std::vector<uint64_t> all;
        for (int i = 0; i <= 20 && one.opened; ++i) m.in.data.wake = i / 20.0, one.Draw(m), all.push_back(one.shaded);
        return all;
    };
    const auto plain = shaded(""), mesh = shaded(" attach=\"h\""), bone = shaded(" attach=\"h/arm\"");
    for (const auto &all : {plain, mesh, bone}) {
        CHECK(all.size() == plain.size());
        int again = 0;
        for (size_t i = 1; i < all.size(); ++i) again += all[i] * 4 > all[0] * 3;
        if (again) std::printf("    the first frame works out %llu pixels, the second %llu; %d of the others draw the group again\n", all[0], all[1], again);
        CHECK(!again);
    }
}
