// The scene importer and renderer that scene.exe runs, here in the test process on WARP: what a
// node tree looks like, pixel by pixel. The sandbox around them is tested in scene_runtime_tests.
#include "check.h"
#include <d3d11.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <set>
#include "animelogon/bitmap.h"
#include "animelogon/image.h"
#include "animelogon/scenegraph.h"
#include "animelogon/text.h"
#include "animelogon/texture.h"
#include "renderer.h"
#include "texencode.h"
using namespace animelogon;
using Microsoft::WRL::ComPtr;
namespace sg = animelogon::scenegraph;
namespace {
ComPtr<ID3D11Device> Warp() {
    ComPtr<ID3D11Device> device;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                      &device, nullptr, nullptr);
    return device;
}
std::vector<uint8_t> Bytes(const std::string &s) { return {s.begin(), s.end()}; }
// A w x h picture of one colour (0xAARRGGBB), as an exact texture file.
std::vector<uint8_t> Solid(ID3D11Device *device, uint32_t w, uint32_t h, uint32_t argb, scene::TextureKind kind = scene::TextureKind::Exact) {
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    for (size_t i = 0; i < bgra.size(); i += 4) {
        bgra[i] = argb & 255; bgra[i + 1] = (argb >> 8) & 255; bgra[i + 2] = (argb >> 16) & 255; bgra[i + 3] = argb >> 24;
    }
    std::vector<uint8_t> out;
    std::wstring why;
    scene::EncodeTexture(device, bgra.data(), w, h, (size_t)w * 4, kind, &out, &why);
    return out;
}
struct Picture {
    int width = 0, height = 0;
    std::vector<uint8_t> bgra;
    // B, G, R at a pixel.
    std::array<int, 3> At(int x, int y) const {
        const uint8_t *p = &bgra[((size_t)y * width + x) * 4];
        return {p[0], p[1], p[2]};
    }
};
bool Near(const std::array<int, 3> &got, int b, int g, int r, int tolerance = 3) {
    const bool ok = std::abs(got[0] - b) <= tolerance && std::abs(got[1] - g) <= tolerance && std::abs(got[2] - r) <= tolerance;
    if (!ok) std::printf("    got %d,%d,%d want %d,%d,%d\n", got[0], got[1], got[2], b, g, r);
    return ok;
}
// Imports `package` and draws it at `time` into a width x height picture.
struct Stage {
    ComPtr<ID3D11Device> device = Warp();
    scene::Renderer renderer;
    ComPtr<ID3D11Texture2D> output, staging;
    int width = 0, height = 0;
    std::wstring why;
    // `extra` goes to the renderer beside the imported files, as a picture the user chose does.
    bool Open(const scene::Files &package, int w, int h, int videoMemory = 0, const scene::Files &extra = {}) {
        scene::Files library;
        if (device && scene::Import(device.Get(), package, &library, &why)) library.insert(library.end(), extra.begin(), extra.end());
        if (!device || library.empty() || !renderer.Open(device.Get(), library, w, h, videoMemory, &why)) {
            std::wprintf(L"    %s\n", why.c_str());
            return false;
        }
        width = w; height = h;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &output))) return false;
        d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging));
    }
    // The scene in the pieces that begin with the nodes `cuts` (scenepieces.h): the frame, then the pieces, each
    // as large as it. Their fourth byte is their cover.
    std::vector<Picture> Pieces(double time, const std::vector<std::wstring> &cuts, size_t room, float scale = 1, scene::PiecesDrawn *drawn = nullptr) {
        scene::Inputs in;
        in.data.time = time;
        in.pieces = cuts;
        const scene::PieceLayout layout(width, height, room);
        if (!parts || partsRoom != room) {
            parts.Reset();
            D3D11_TEXTURE2D_DESC d{};
            output->GetDesc(&d);
            d.Width = (UINT)layout.TextureWidth(); d.Height = (UINT)layout.TextureHeight();
            if (FAILED(device->CreateTexture2D(&d, nullptr, &parts))) return {};
            // What was there before must not be taken for a piece's.
            ComPtr<ID3D11RenderTargetView> rtv;
            ComPtr<ID3D11DeviceContext> context;
            device->GetImmediateContext(&context);
            device->CreateRenderTargetView(parts.Get(), nullptr, &rtv);
            const float odd[4]{1, 0, 1, .5f};
            context->ClearRenderTargetView(rtv.Get(), odd);
            partsRoom = room;
        }
        float ms = 0;
        scene::PiecesDrawn made;
        std::vector<Picture> out;
        if (!renderer.Draw(in, nullptr, parts.Get(), scale, &ms, &why, false, room, &made)) { std::wprintf(L"    %s\n", why.c_str()); return out; }
        if (drawn) *drawn = made;
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        for (size_t i = 0; i <= made.count; ++i) {
            const POINT at = layout.At(i);
            const D3D11_BOX box{(UINT)at.x, (UINT)at.y, 0, (UINT)at.x + width, (UINT)at.y + height, 1};
            context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, parts.Get(), 0, &box);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return {};
            Picture p;
            p.width = width; p.height = height;
            p.bgra.resize((size_t)width * height * 4);
            const RECT whole{0, 0, width, height}, &r = i ? made.reach[i - 1] : whole;
            for (int y = r.top; y < r.bottom; ++y)
                memcpy(&p.bgra[((size_t)y * width + r.left) * 4], (uint8_t *)m.pData + (size_t)y * m.RowPitch + (size_t)r.left * 4, (size_t)(r.right - r.left) * 4);
            context->Unmap(staging.Get(), 0);
            out.push_back(std::move(p));
        }
        return out;
    }
    ComPtr<ID3D11Texture2D> parts;
    size_t partsRoom = 0;
    sg::Framing framing;  // how Draw lies the stage on the canvas
    Picture Draw(double time, const sg::Values &values = {}, float scale = 1) {
        scene::Inputs in;
        in.data.time = time;
        in.values = values;
        in.framing = framing;
        float ms = 0;
        Picture p;
        if (!renderer.Draw(in, nullptr, output.Get(), scale, &ms, &why)) { std::wprintf(L"    %s\n", why.c_str()); return p; }
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        context->CopyResource(staging.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return p;
        p.width = width; p.height = height;
        p.bgra.resize((size_t)width * height * 4);
        for (int y = 0; y < height; ++y) memcpy(&p.bgra[(size_t)y * width * 4], (uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)width * 4);
        context->Unmap(staging.Get(), 0);
        return p;
    }
};
std::string Scene(const std::string &body, int w = 100, int h = 50) {
    return "<scene format=\"2\" name=\"t\" width=\"" + std::to_string(w) + "\" height=\"" + std::to_string(h) + "\">" + body + "</scene>";
}
// A w x h exact texture painted pixel by pixel (0xAARRGGBB).
template <typename Paint> std::vector<uint8_t> Painted(ID3D11Device *device, uint32_t w, uint32_t h, Paint paint) {
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t argb = paint(x, y);
            uint8_t *q = &bgra[((size_t)y * w + x) * 4];
            q[0] = argb & 255; q[1] = (argb >> 8) & 255; q[2] = (argb >> 16) & 255; q[3] = argb >> 24;
        }
    std::vector<uint8_t> out;
    std::wstring why;
    scene::EncodeTexture(device, bgra.data(), w, h, (size_t)w * 4, scene::TextureKind::Exact, &out, &why);
    return out;
}
// A 20 x 20 mask, white on its left half.
std::vector<uint8_t> HalfMask(ID3D11Device *device) {
    std::vector<uint8_t> bgra(20 * 20 * 4, 0);
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x) {
            uint8_t *q = &bgra[((size_t)y * 20 + x) * 4];
            q[0] = q[1] = q[2] = x < 10 ? 255 : 0; q[3] = 255;
        }
    std::vector<uint8_t> mask;
    std::wstring why;
    scene::EncodeTexture(device, bgra.data(), 20, 20, 80, scene::TextureKind::Mask, &mask, &why);
    return mask;
}
}  // namespace

TEST(SceneRendererDrawsFillsPicturesAndBlends) {
    Stage s;
    const std::string xml = Scene(
        "<assets><image id=\"green\" file=\"green.tex\" exact=\"true\"/><image id=\"blue\" file=\"blue.tex\" exact=\"true\"/></assets>"
        "<fill color=\"#FF0000\"/>"
        "<layer source=\"green\" x=\"10\" y=\"10\"/>"
        "<layer source=\"blue\" x=\"40\" y=\"10\" opacity=\"0.5\"/>"
        "<layer source=\"blue\" x=\"70\" y=\"10\" blend=\"add\"/>"
        "<fill x=\"0\" y=\"30\" width=\"100\" height=\"20\" colors=\"#000000 0%, #FFFFFF 100%\" gradient=\"horizontal\"/>");
    const scene::Files package{{L"scene.xml", Bytes(xml)}, {L"green.tex", Solid(s.device.Get(), 10, 10, 0xFF00FF00)},
                               {L"blue.tex", Solid(s.device.Get(), 10, 10, 0xFF0000FF)}};
    // The canvas is the stage at twice its size.
    CHECK(s.Open(package, 200, 100));
    const Picture p = s.Draw(0);
    CHECK(p.width == 200);
    if (p.width != 200) return;
    CHECK(Near(p.At(4, 4), 0, 0, 255));       // the red fill
    CHECK(Near(p.At(30, 30), 0, 255, 0));     // the green picture, 10 points from the corner
    CHECK(Near(p.At(90, 30), 128, 0, 128));   // half the blue over the red
    CHECK(Near(p.At(150, 30), 255, 0, 255));  // blue added to red
    // The gradient runs dark to light from left to right.
    CHECK(p.At(10, 80)[0] < 30 && p.At(190, 80)[0] > 225 && Near(p.At(100, 80), 128, 128, 128, 6));
}

TEST(SceneRendererIsAPureFunctionOfTime) {
    Stage s;
    const std::string xml = Scene(
        "<assets><image id=\"dot\" file=\"dot.tex\" exact=\"true\"/></assets><fill color=\"#202020\"/>"
        "<layer source=\"dot\" y=\"20\"><keys property=\"x\" duration=\"4\"><key at=\"0\" value=\"0\"/><key at=\"4\" value=\"90\"/></keys>"
        "<wave property=\"y\" amplitude=\"5\" period=\"3\"/></layer>");
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"dot.tex", Solid(s.device.Get(), 10, 10, 0xFFFFFFFF)}}, 100, 50));
    const Picture a = s.Draw(1.25), b = s.Draw(3), c = s.Draw(1.25), d = s.Draw(0);
    CHECK(!a.bgra.empty() && a.bgra == c.bgra);
    CHECK(a.bgra != b.bgra && a.bgra != d.bgra);
    // At 2 s the keys are halfway: x = 45.
    const Picture half = s.Draw(2);
    CHECK(Near(half.At(50, 20), 255, 255, 255));
    CHECK(Near(half.At(40, 25), 32, 32, 32));
}

TEST(SceneRendererPlacesAnchorsPivotsAndGroups) {
    Stage s;
    const std::string xml = Scene(
        "<assets><image id=\"bar\" file=\"bar.tex\" exact=\"true\"/></assets><fill color=\"#000000\"/>"
        // The bottom-right corner sits at (100, 50): the picture fills the corner.
        "<layer id=\"corner\" source=\"bar\" x=\"100\" y=\"50\" anchor=\"bottom-right\"/>"
        // Turned a quarter about its centre: 20 x 4 becomes 4 x 20 around (30, 25).
        "<layer id=\"turned\" source=\"bar\" x=\"30\" y=\"25\" anchor=\"center\" rotation=\"90\"/>"
        // A group 10 points tall holding the 4-point-tall bar scales it by 2.5.
        "<group x=\"50\" y=\"0\" height=\"10\"><layer source=\"bar\"/></group>");
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"bar.tex", Solid(s.device.Get(), 20, 4, 0xFFFFFFFF)}}, 100, 50));
    const Picture p = s.Draw(0);
    if (p.width != 100) { CHECK(false); return; }
    CHECK(Near(p.At(95, 48), 255, 255, 255) && Near(p.At(75, 48), 0, 0, 0) && Near(p.At(95, 44), 0, 0, 0));
    CHECK(Near(p.At(30, 17), 255, 255, 255) && Near(p.At(30, 33), 255, 255, 255) && Near(p.At(25, 25), 0, 0, 0));
    CHECK(Near(p.At(51, 1), 255, 255, 255) && Near(p.At(98, 9), 255, 255, 255) && Near(p.At(75, 12), 0, 0, 0));
}

TEST(SceneRendererMasksAndPinsToTheScreen) {
    Stage s;
    // Half white, half black: the mask lets the left half through.
    std::vector<uint8_t> bgra(20 * 20 * 4, 0);
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x) {
            uint8_t *q = &bgra[((size_t)y * 20 + x) * 4];
            q[0] = q[1] = q[2] = x < 10 ? 255 : 0; q[3] = 255;
        }
    std::vector<uint8_t> mask;
    std::wstring why;
    CHECK(scene::EncodeTexture(s.device.Get(), bgra.data(), 20, 20, 80, scene::TextureKind::Mask, &mask, &why));
    const std::string xml = Scene(
        "<assets><image id=\"white\" file=\"white.tex\" exact=\"true\"/><mask id=\"half\" file=\"half.tex\"/></assets>"
        "<fill color=\"#000000\"/>"
        "<layer source=\"white\" x=\"10\" y=\"10\" width=\"20\" height=\"20\" mask=\"half\"/>"
        // Pinned to the screen's top-right corner whatever part of the stage is cut away.
        "<layer source=\"white\" space=\"screen\" anchor=\"top-right\" width=\"5\" height=\"5\"/>", 100, 100);
    // A wide canvas cuts the square stage at the top and bottom.
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"white.tex", Solid(s.device.Get(), 4, 4, 0xFFFFFFFF)}, {L"half.tex", mask}}, 200, 100));
    const Picture p = s.Draw(0);
    if (p.width != 200) { CHECK(false); return; }
    // The stage is 200 wide on the canvas (2 pixels a point) and its middle 100 points tall shows.
    // The masked square spans points 10..30, so pixels 20..60 across and (10 - 25) * 2 + ... above
    // the top: only its lower part shows, from y = 0 to 10.
    CHECK(Near(p.At(25, 5), 255, 255, 255) && Near(p.At(55, 5), 0, 0, 0));
    CHECK(Near(p.At(197, 2), 255, 255, 255) && Near(p.At(185, 2), 0, 0, 0));
}

// Spanning an L of three displays, what is pinned to a corner of the display that none of them has is drawn at that
// corner of the display nearest it; the corners the displays have keep what is pinned there.
TEST(SceneRendererPinsToACornerADisplayHasOnAnLShapedWall) {
    Stage s;
    const std::string xml = Scene(
        "<assets><image id=\"white\" file=\"white.tex\" exact=\"true\"/></assets>"
        "<fill color=\"#000000\"/>"
        "<layer source=\"white\" space=\"screen\" anchor=\"bottom-right\" width=\"5\" height=\"5\"/>"
        "<layer source=\"white\" space=\"screen\" anchor=\"top-right\" width=\"5\" height=\"5\"/>", 100, 100);
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"white.tex", Solid(s.device.Get(), 4, 4, 0xFFFFFFFF)}}, 200, 100));
    // A wall of displays 100 x 50 each: the primary at the top left, one to its right, one below it.
    const std::vector<sg::Area> wall = sg::WallDisplays({{0, 0, 100, 50}, {100, 0, 200, 50}, {0, 50, 100, 100}});
    CHECK(wall.size() == 3);
    Picture p = s.Draw(0);
    if (p.width != 200) { CHECK(false); return; }
    // Without them, at the bottom right of the whole canvas, nobody would see it.
    CHECK(Near(p.At(197, 97), 255, 255, 255) && Near(p.At(197, 47), 0, 0, 0));
    s.framing.displays = wall;
    p = s.Draw(0);
    if (p.width != 200) { CHECK(false); return; }
    // At the bottom right of the display on the right, whose corner is nearest; the top right stays where it was.
    CHECK(Near(p.At(197, 47), 255, 255, 255) && Near(p.At(197, 97), 0, 0, 0) && Near(p.At(197, 2), 255, 255, 255));
}

TEST(SceneRendererKeepsTexturesWithinTheVideoMemoryLimit) {
    Stage s;
    const std::string xml = Scene("<assets><image id=\"big\" file=\"big.tex\" exact=\"true\"/></assets><layer source=\"big\" full=\"true\"/>");
    // 1024 x 1024 uncompressed with its mipmaps is over 5 MB; a 1 MB limit leaves out its finest levels.
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"big.tex", Solid(s.device.Get(), 1024, 1024, 0xFF336699)}}, 100, 50, 1));
    CHECK(s.renderer.ReducedLevels() >= 2 && s.renderer.TextureBytes() <= 1024 * 1024);
    const Picture p = s.Draw(0);
    CHECK(!p.bgra.empty() && Near(p.At(50, 25), 0x99, 0x66, 0x33));
}

TEST(SceneRendererRunsLayerShadersWithTheirParameters) {
    Stage s;
    const std::string xml = Scene(
        "<settings><color id=\"tint\" label=\"Tint\" default=\"#00FF00\"/></settings>"
        "<assets><shader id=\"paint\" kind=\"layer\" file=\"paint.hlsl\"/></assets>"
        "<layer source=\"paint\" full=\"true\"><param slot=\"0\" value=\"$tint\"/></layer>");
    const std::string hlsl = "float4 main(float2 uv : TEXCOORD0) : SV_Target { return float4(param[0].rgb, 1); }";
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"paint.hlsl", Bytes(hlsl)}}, 100, 50));
    CHECK(Near(s.Draw(0).At(50, 25), 0, 255, 0));
    CHECK(Near(s.Draw(0, {{L"tint", L"#0000FF"}}).At(50, 25), 255, 0, 0));
}

TEST(SceneImportMakesTexturesAndCompiledShadersUnderDerivedNames) {
    const auto device = Warp();
    image::Picture picture;
    picture.width = picture.height = 8;
    picture.bgra.assign(8 * 8 * 4, 200);
    std::vector<uint8_t> png;
    std::wstring why;
    CHECK(image::EncodePng(8, 8, picture.bgra.data(), picture.bgra.size(), &png, &why));
    const std::string xml = Scene(
        "<assets><image id=\"sky\" file=\"art/Sky.png\"/><mask id=\"m\" file=\"art/sky.png\"/>"
        "<frames id=\"blink\"><frame file=\"art/sky.png\"/><frame file=\"art/Sky.png\"/></frames>"
        "<shader id=\"glow\" kind=\"layer\" file=\"fx/glow.hlsl\"/></assets>"
        "<layer source=\"sky\" full=\"true\"/><layer source=\"blink\"/><layer source=\"glow\" opacity=\"0.5\" mask=\"m\"/>");
    const std::string hlsl = "float4 main() : SV_Target { return float4(time, 0, 0, 1); }";
    scene::Files library;
    CHECK(scene::Import(device.Get(), {{L"scene.xml", Bytes(xml)}, {L"art/Sky.png", png}, {L"art/sky.png", png}, {L"fx/glow.hlsl", Bytes(hlsl)}},
                        &library, &why));
    if (!why.empty()) std::wprintf(L"    %s\n", why.c_str());
    sg::Document stored;
    const auto *text = sg::Find(library, L"scene.xml");
    CHECK(text && sg::Parse(std::string_view((const char *)text->bytes.data(), text->bytes.size()), sg::Mode::Stored, &stored, &why));
    if (!why.empty()) std::wprintf(L"    %s\n", why.c_str());
    const std::vector<std::wstring> expected{L"textures/sky.tex", L"textures/m.tex", L"textures/blink-0.tex", L"textures/blink-1.tex",
                                             L"shaders/glow.hlsl", L"shaders/glow.dxbc"};
    CHECK(sg::LibraryFiles(stored) == expected && library.size() == expected.size() + 1);
    texture::Info info;
    const auto *sky = sg::Find(library, L"textures/sky.tex"), *m = sg::Find(library, L"textures/m.tex");
    CHECK(sky && texture::Read(sky->bytes.data(), sky->bytes.size(), &info, nullptr, &why) && info.format == texture::Format::Bc7 && info.usedWidth == 8);
    CHECK(m && texture::Read(m->bytes.data(), m->bytes.size(), &info, nullptr, &why) && info.format == texture::Format::Bc4);
    // A shader outside the contract, a mask given as a colour texture, and a missing file are refused.
    const std::string bad = "Texture2D<float4> other : register(t3); float4 main() : SV_Target { return other.Load(int3(0,0,0)); }";
    CHECK(!scene::Import(device.Get(), {{L"scene.xml", Bytes(xml)}, {L"art/Sky.png", png}, {L"art/sky.png", png}, {L"fx/glow.hlsl", Bytes(bad)}},
                         &library, &why));
    const std::string asMask = Scene("<assets><mask id=\"m\" file=\"m.tex\"/></assets><fill mask=\"m\"/>");
    CHECK(!scene::Import(device.Get(), {{L"scene.xml", Bytes(asMask)}, {L"m.tex", Solid(device.Get(), 4, 4, 0xFFFFFFFF)}}, &library, &why));
    CHECK(!scene::Import(device.Get(), {{L"scene.xml", Bytes(xml)}, {L"art/Sky.png", png}}, &library, &why));
}

TEST(SceneEffectsRecolourWhereTheirMasksLet) {
    Stage s;
    const std::string xml = Scene(
        "<assets><image id=\"grey\" file=\"grey.tex\" exact=\"true\"/><image id=\"white\" file=\"white.tex\" exact=\"true\"/>"
        "<mask id=\"half\" file=\"half.tex\"/></assets>"
        "<fill color=\"#000000\"/>"
        "<layer source=\"grey\" x=\"10\" y=\"10\" width=\"20\" height=\"20\"><effect type=\"grade\" brightness=\"0.2\"/></layer>"
        "<layer source=\"white\" x=\"40\" y=\"10\" width=\"20\" height=\"20\"><effect type=\"tint\" color=\"#FF0000\"/></layer>"
        "<layer source=\"white\" x=\"70\" y=\"10\" width=\"20\" height=\"20\"><effect type=\"grade\" brightness=\"-0.5\" mask=\"half\"/></layer>");
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"grey.tex", Solid(s.device.Get(), 20, 20, 0xFF808080)},
                  {L"white.tex", Solid(s.device.Get(), 20, 20, 0xFFFFFFFF)}, {L"half.tex", HalfMask(s.device.Get())}}, 100, 50));
    const Picture p = s.Draw(0);
    if (p.width != 100) { CHECK(false); return; }
    CHECK(Near(p.At(20, 20), 179, 179, 179));  // 0.5 + 0.2
    CHECK(Near(p.At(50, 20), 0, 0, 255));      // white in shades of red
    CHECK(Near(p.At(73, 20), 128, 128, 128) && Near(p.At(87, 20), 255, 255, 255));  // only the masked half
    CHECK(Near(p.At(5, 5), 0, 0, 0));
}

TEST(SceneEffectsMoveThePictureAsTimePasses) {
    Stage s;
    // A white upright line on nothing, bent from its top; and a picture half red, half blue, panning.
    const std::string xml = Scene(
        "<assets><image id=\"line\" file=\"line.tex\" exact=\"true\"/><image id=\"halves\" file=\"halves.tex\" exact=\"true\"/></assets>"
        "<fill color=\"#000000\"/>"
        "<layer source=\"line\" x=\"30\" y=\"5\"><effect type=\"bend\" strength=\"1\" period=\"4\" waves=\"0\"/></layer>"
        "<layer source=\"halves\" x=\"0\" y=\"30\" width=\"20\" height=\"10\"><effect type=\"pan\" speed-x=\"1\"/></layer>");
    const auto line = Painted(s.device.Get(), 40, 40, [](uint32_t x, uint32_t) { return x >= 18 && x < 22 ? 0xFFFFFFFFu : 0u; });
    const auto halves = Painted(s.device.Get(), 20, 10, [](uint32_t x, uint32_t) { return x < 10 ? 0xFFFF0000u : 0xFF0000FFu; });
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"line.tex", line}, {L"halves.tex", halves}}, 100, 50));
    const Picture rest = s.Draw(0), right = s.Draw(1), left = s.Draw(3), again = s.Draw(1);
    if (rest.width != 100 || right.width != 100 || left.width != 100) { CHECK(false); return; }
    CHECK(right.bgra == again.bgra);
    // At rest the line stands at x 48..51. A quarter period on, its foot has swung about 4.7 points
    // right while its top stays; three quarters on, as far left.
    CHECK(Near(rest.At(49, 44), 255, 255, 255) && Near(rest.At(54, 44), 0, 0, 0));
    CHECK(Near(right.At(49, 44), 0, 0, 0) && Near(right.At(54, 44), 255, 255, 255) && Near(right.At(49, 6), 255, 255, 255));
    CHECK(Near(left.At(45, 44), 255, 255, 255) && Near(left.At(49, 44), 0, 0, 0) && Near(left.At(49, 6), 255, 255, 255));
    // One box height a second across a box twice as wide as tall: half way round after a second.
    CHECK(Near(rest.At(5, 35), 0, 0, 255) && Near(rest.At(15, 35), 255, 0, 0));
    CHECK(Near(right.At(5, 35), 255, 0, 0) && Near(right.At(15, 35), 0, 0, 255));
}

TEST(SceneEffectsGlowBlurAndRaysSpreadPastTheBox) {
    for (const RenderQuality quality : {RenderQuality::Highest, RenderQuality::Auto, RenderQuality::Low}) {
        Stage s;
        const std::string xml = Scene(
            "<assets><image id=\"white\" file=\"white.tex\" exact=\"true\"/><image id=\"spot\" file=\"spot.tex\" exact=\"true\"/></assets>"
            "<fill color=\"#000000\"/>"
            "<layer source=\"white\" x=\"5\" y=\"10\" width=\"30\" height=\"30\"><effect type=\"blur\" radius=\"0.1\"/></layer>"
            "<layer source=\"white\" x=\"40\" y=\"12\" width=\"25\" height=\"25\"><effect type=\"glow\" radius=\"0.2\" threshold=\"0\"/></layer>"
            "<layer source=\"spot\" x=\"66\" y=\"5\"><effect type=\"rays\" center=\"0.5 0\" strength=\"2\" length=\"1\"/></layer>");
        // Black with a white spot near the top middle.
        const auto spot = Painted(s.device.Get(), 40, 40, [](uint32_t x, uint32_t y) {
            return x >= 17 && x < 23 && y >= 4 && y < 10 ? 0xFFFFFFFFu : 0xFF000000u;
        });
        CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"white.tex", Solid(s.device.Get(), 10, 10, 0xFFFFFFFF)}, {L"spot.tex", spot}}, 100, 50));
        s.renderer.SetQuality(quality);
        const Picture p = s.Draw(0);
        if (p.width != 100) { CHECK(false); continue; }
        // The blurred square (sigma 1.5 pixels): soft at its edge, white in the middle, a little light outside.
        CHECK(p.At(5, 25)[0] > 60 && p.At(5, 25)[0] < 230 && p.At(20, 25)[0] > 240 && p.At(3, 25)[0] > 10);
        // The glowing square stays white and lights the black around it.
        CHECK(Near(p.At(52, 25), 255, 255, 255) && p.At(37, 25)[0] > 20 && p.At(20, 2)[0] < 3);
        // Below the spot the rays come down; beside the top edge, where nothing bright lies towards
        // the centre, it stays black.
        CHECK(p.At(80, 35)[0] > 25 && p.At(67, 6)[0] < 10);
    }
}

TEST(SceneEffectsKeepAStillNodeWhileOthersMove) {
    Stage s;
    const std::string xml = Scene(
        "<assets><image id=\"grey\" file=\"grey.tex\" exact=\"true\"/><image id=\"dot\" file=\"dot.tex\" exact=\"true\"/></assets>"
        "<fill color=\"#000000\"/>"
        "<layer source=\"grey\" x=\"10\" y=\"10\" width=\"20\" height=\"20\"><effect type=\"grade\" brightness=\"0.2\"/></layer>"
        "<layer source=\"dot\" y=\"40\"><keys property=\"x\" duration=\"4\"><key at=\"0\" value=\"40\"/><key at=\"4\" value=\"90\"/></keys>"
        "<effect type=\"sheen\" angle=\"0\" width=\"0.5\" period=\"3\"/></layer>");
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"grey.tex", Solid(s.device.Get(), 20, 20, 0xFF808080)},
                  {L"dot.tex", Solid(s.device.Get(), 10, 10, 0xFF808080)}}, 100, 50));
    const Picture a = s.Draw(0.5), b = s.Draw(2), c = s.Draw(0.5);
    if (a.width != 100 || b.width != 100) { CHECK(false); return; }
    CHECK(a.bgra == c.bgra && a.bgra != b.bgra);
    CHECK(Near(a.At(20, 20), 179, 179, 179) && Near(b.At(20, 20), 179, 179, 179));
    // Half way through the sheen's sweep its band crosses the dot's middle (the dot is at x 46..56
    // then); two seconds in it rests and the dot, at 65..75, is its own grey.
    CHECK(a.At(51, 45)[0] > 160 && Near(b.At(70, 45), 128, 128, 128));
}

TEST(SceneEffectShadersReadTheNodesPictureAndMask) {
    Stage s;
    const std::string xml = Scene(
        "<assets><image id=\"white\" file=\"white.tex\" exact=\"true\"/><mask id=\"half\" file=\"half.tex\"/>"
        "<shader id=\"paint\" kind=\"effect\" file=\"paint.hlsl\"/></assets>"
        "<fill color=\"#000000\"/>"
        "<layer source=\"white\" x=\"10\" y=\"10\" width=\"20\" height=\"20\">"
        "<effect source=\"paint\" mask=\"half\"><param slot=\"0\" value=\"#00FF00\"/></effect></layer>"
        "<layer source=\"white\" x=\"40\" y=\"10\" width=\"20\" height=\"20\">"
        "<effect source=\"paint\"><param slot=\"0\" value=\"#0000FF\"/></effect><effect type=\"grade\" brightness=\"-0.5\"/></layer>");
    const std::string hlsl =
        "float4 main(float2 uv : TEXCOORD0) : SV_Target {\n"
        "    float4 c = source.Sample(linearClamp, uv);\n"
        "    return lerp(c, float4(param[0].rgb * c.a, c.a), mask.Sample(linearClamp, uv).r);\n"
        "}\n";
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"white.tex", Solid(s.device.Get(), 20, 20, 0xFFFFFFFF)},
                  {L"half.tex", HalfMask(s.device.Get())}, {L"paint.hlsl", Bytes(hlsl)}}, 100, 50));
    const Picture p = s.Draw(0);
    if (p.width != 100) { CHECK(false); return; }
    CHECK(Near(p.At(13, 20), 0, 255, 0) && Near(p.At(27, 20), 255, 255, 255));
    // Without a mask the shader reads white everywhere; the grade after it halves its blue.
    CHECK(Near(p.At(50, 20), 128, 0, 0));
}

TEST(SceneEffectsOnAFullScreenPictureKeepItsEdges) {
    Stage s;
    // A picture that covers the stage, blurred and waved: its edges repeat outward instead of
    // letting the black below show through.
    const std::string xml = Scene(
        "<assets><image id=\"white\" file=\"white.tex\" exact=\"true\"/></assets>"
        "<fill color=\"#000000\"/>"
        "<layer source=\"white\" full=\"true\"><effect type=\"wave\" amplitude=\"0.05\" period=\"2\"/><effect type=\"blur\" radius=\"0.1\"/></layer>");
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"white.tex", Solid(s.device.Get(), 100, 50, 0xFFFFFFFF)}}, 100, 50));
    const Picture p = s.Draw(0.5);
    if (p.width != 100) { CHECK(false); return; }
    CHECK(Near(p.At(0, 0), 255, 255, 255) && Near(p.At(99, 49), 255, 255, 255) && Near(p.At(50, 0), 255, 255, 255));
}

namespace {
// How many pixels of a picture are brighter than `level` in their blue channel.
int Lit(const Picture &p, int level = 60) {
    int n = 0;
    for (size_t i = 0; i < p.bgra.size(); i += 4) n += p.bgra[i] > level;
    return n;
}
}  // namespace

TEST(SceneParticlesAreAPureFunctionOfTimeAndFollowTheDensity) {
    Stage s;
    // White dots falling from the top of the stage, none fading, so each one counts.
    const std::string xml = Scene(
        "<fill color=\"#000000\"/>"
        "<particles rate=\"200\" lifetime=\"2\" max=\"400\" speed=\"40\" spread=\"0\" size=\"3\" fade=\"0\" seed=\"5\"/>", 200, 100);
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}}, 200, 100));
    const Picture a = s.Draw(3.25), b = s.Draw(5), c = s.Draw(3.25);
    if (a.width != 200 || b.width != 200) { CHECK(false); return; }
    CHECK(!a.bgra.empty() && a.bgra == c.bgra && a.bgra != b.bgra);
    // Particles born before the scene started are already in flight at its first moment.
    const int full = Lit(a), start = Lit(s.Draw(0));
    CHECK(full > 300 && start > 300);
    // A tenth of the density leaves about a tenth of them.
    s.renderer.SetParticles(10);
    const int thin = Lit(s.Draw(3.25));
    CHECK(thin > 0 && thin < full / 4);
}

TEST(SceneParticlesFallWhereTheirEmitterSays) {
    Stage s;
    // Left half: dots born along the top of a box, falling at 50 points a second (give or take a
    // fifth) for 0.6 seconds (give or take a fifth), so they stay in its top 45 points. Right half:
    // dots born in the middle of their box that do not move, sized to be seen.
    const std::string xml = Scene(
        "<fill color=\"#000000\"/>"
        "<particles x=\"0\" y=\"0\" width=\"100\" height=\"100\" rate=\"400\" lifetime=\"0.6\" max=\"500\" speed=\"50\" spread=\"0\" size=\"2\" fade=\"0\"/>"
        "<particles x=\"100\" y=\"0\" width=\"100\" height=\"100\" emit=\"point\" rate=\"20\" lifetime=\"4\" max=\"100\" speed=\"0\" size=\"10\" fade=\"0\"/>",
        200, 100);
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}}, 200, 100));
    const Picture p = s.Draw(10);
    if (p.width != 200) { CHECK(false); return; }
    int top = 0, bottom = 0;
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 100; ++x) {
            if (p.At(x, y)[0] <= 60) continue;
            if (y < 45) ++top;
            else if (y > 55) ++bottom;
        }
    CHECK(top > 100 && bottom == 0);
    // Every still dot sits at the box's centre (150, 50).
    CHECK(p.At(150, 50)[0] > 200 && p.At(130, 50)[0] < 10 && p.At(150, 70)[0] < 10);
}

// Rain at a slant falls on the whole stage alike: as many drops in each tenth of it, whichever edge they come from
// and whatever carries them aside.
TEST(SceneParticlesAtASlantReachEveryPlaceAlike) {
    const auto shares = [](const std::string &attributes, bool down, double *least, double *most) {
        Stage s;
        // Small still dots of full brightness; counted in the half away from the edge they come from.
        const int w = down ? 300 : 600, h = down ? 600 : 300;
        const std::string xml = Scene("<fill color=\"#000000\"/><particles rate=\"2000\" lifetime=\"1.4\" max=\"4000\" speed=\"400\" spread=\"0\" size=\"3\" fade=\"0\" " + attributes + "/>", w, h);
        if (!s.Open({{L"scene.xml", Bytes(xml)}}, w, h)) return false;
        std::array<double, 10> lit{};
        double all = 0;
        for (int i = 0; i < 24; ++i) {
            const Picture p = s.Draw(5 + i * 3.7);
            if (p.width != w) return false;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    if (const int v = p.At(x, y)[0]) lit[(down ? y * 10 / h : x * 10 / w)] += v, all += v;
        }
        *least = *std::min_element(lit.begin(), lit.end()) / all;
        *most = *std::max_element(lit.begin(), lit.end()) / all;
        return all > 0;
    };
    for (const auto &[attributes, down] : {std::pair("emit=\"top\" angle=\"70\"", false), std::pair("emit=\"top\" angle=\"90\"", false), std::pair("emit=\"top\" angle=\"110\"", false),
                                           std::pair("emit=\"top\" angle=\"90\" wind=\"150\"", false), std::pair("emit=\"bottom\" angle=\"-70\"", false),
                                           std::pair("emit=\"left\" angle=\"20\"", true), std::pair("emit=\"right\" angle=\"200\" gravity=\"150\"", true),
                                           std::pair("emit=\"top\" angle=\"110\" stretch=\"0.03\"", false)}) {
        double least = 0, most = 0;
        CHECK(shares(attributes, down, &least, &most));
        std::printf("  %s: %.3f to %.3f of them in a tenth\n", attributes, least, most);
        CHECK(least > 0.092 && most < 0.108);
    }
    // From a box of its own on the stage they fly as they are sent, and none comes in at its other side.
    Stage s;
    CHECK(s.Open({{L"scene.xml", Bytes(Scene("<fill color=\"#000000\"/><particles x=\"100\" y=\"0\" width=\"100\" height=\"100\" rate=\"400\" lifetime=\"0.8\" max=\"800\" speed=\"100\" "
                                             "angle=\"45\" spread=\"0\" size=\"3\" fade=\"0\"/>", 300, 100))}}, 300, 100));
    const Picture p = s.Draw(5);
    int left = 0, right = 0;
    if (p.width != 300) { CHECK(false); return; }
    for (int y = 40; y < 100; ++y)
        for (int x = 0; x < 300; ++x) (x < 100 + y - 8 ? left : right) += x < 100 + y - 8 || x > 200 ? p.At(x, y)[0] > 60 : 0;
    CHECK(left == 0 && right > 20);
}

TEST(SceneParticlePresetsFillInWhatIsNotWritten) {
    Stage s;
    // Stars twinkle where they are born; rain falls in streaks. Both from presets alone.
    const std::string xml = Scene(
        "<fill color=\"#000000\"/><particles preset=\"stars\" seed=\"3\"/><particles preset=\"rain\" x=\"0\" y=\"0\" width=\"10\" height=\"10\"/>", 200, 100);
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}}, 400, 200));
    const Picture a = s.Draw(20), b = s.Draw(20.5);
    if (a.width != 400) { CHECK(false); return; }
    CHECK(Lit(a, 40) > 50 && a.bgra != b.bgra);
}

TEST(SceneParticlesWearPicturesAndTakeEffects) {
    Stage s;
    // Red squares that do not move, given a glow: the glow spreads past each square.
    const std::string xml = Scene(
        "<assets><image id=\"red\" file=\"red.tex\" exact=\"true\"/></assets>"
        "<fill color=\"#000000\"/>"
        "<particles source=\"red\" emit=\"point\" rate=\"5\" lifetime=\"4\" max=\"20\" speed=\"0\" size=\"10\" fade=\"0\">"
        "<effect type=\"glow\" radius=\"0.3\" threshold=\"0\" strength=\"3\"/></particles>", 100, 50);
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"red.tex", Solid(s.device.Get(), 8, 8, 0xFFFF0000)}}, 100, 50));
    const Picture p = s.Draw(10);
    if (p.width != 100) { CHECK(false); return; }
    // Turned squares of 7 to 13 points around (50, 25), reaching at most 9.2 points out: solid red
    // at the centre, and red light just beyond the largest of them.
    CHECK(Near(p.At(50, 25), 0, 0, 255, 8));
    CHECK(p.At(50, 36)[2] > 15 && p.At(50, 36)[2] < 250 && p.At(50, 36)[1] < 10);
}

TEST(SceneRendererShowsThePictureTheUserChose) {
    // A picture setting whose default is red. The user's picture is four times as wide as tall, green
    // at both ends and blue in its middle half; the box is twice as wide as tall, so the picture is
    // cut to its middle and only blue shows.
    const std::string xml = Scene(
        "<settings><image id=\"hero\" label=\"Hero\" default=\"red\"/></settings>"
        "<assets><image id=\"red\" file=\"red.tex\" exact=\"true\"/></assets>"
        "<fill color=\"#000000\"/><layer source=\"$hero\" x=\"10\" y=\"10\" width=\"40\" height=\"20\"/>");
    std::vector<uint8_t> bgra(80 * 20 * 4);
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 80; ++x) {
            uint8_t *q = &bgra[((size_t)y * 80 + x) * 4];
            const bool middle = x >= 20 && x < 60;
            q[0] = middle ? 255 : 0; q[1] = middle ? 0 : 255; q[2] = 0; q[3] = 255;
        }
    const std::vector<uint8_t> chosen = bitmap::Build(80, 20, bgra.data(), bgra.size());
    Stage s;
    const scene::Files package{{L"scene.xml", Bytes(xml)}, {L"red.tex", Solid(s.device.Get(), 20, 10, 0xFFFF0000)}};
    CHECK(s.Open(package, 100, 50, 0, {{sg::ChosenName(L"hero"), chosen}}));
    const Picture p = s.Draw(0);
    if (p.width != 100) { CHECK(false); return; }
    CHECK(Near(p.At(12, 20), 255, 0, 0, 8) && Near(p.At(48, 20), 255, 0, 0, 8) && Near(p.At(30, 28), 255, 0, 0, 8));
    // Without it, the scene's own picture.
    Stage plain;
    CHECK(plain.Open({{L"scene.xml", Bytes(xml)}, {L"red.tex", Solid(plain.device.Get(), 20, 10, 0xFFFF0000)}}, 100, 50));
    const Picture q = plain.Draw(0);
    CHECK(q.width == 100 && Near(q.At(30, 20), 0, 0, 255));
}

namespace {
// A PNG with an alpha channel, painted pixel by pixel (0xAARRGGBB), as an author's picture is.
template <typename Paint> std::vector<uint8_t> AlphaPng(uint32_t w, uint32_t h, Paint paint) {
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t argb = paint(x, y);
            uint8_t *q = &bgra[((size_t)y * w + x) * 4];
            q[0] = argb & 255; q[1] = (argb >> 8) & 255; q[2] = (argb >> 16) & 255; q[3] = argb >> 24;
        }
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    std::vector<uint8_t> out;
    {
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        HGLOBAL memory = nullptr;
        STATSTG stat{};
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) && SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
            SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(w, h)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
            format == GUID_WICPixelFormat32bppBGRA && SUCCEEDED(frame->WritePixels(h, w * 4, (UINT)bgra.size(), bgra.data())) &&
            SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit()) && SUCCEEDED(GetHGlobalFromStream(stream.Get(), &memory)) &&
            SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME))) {
            const auto *p = static_cast<const uint8_t *>(GlobalLock(memory));
            if (p) out.assign(p, p + stat.cbSize.QuadPart);
            GlobalUnlock(memory);
        }
    }
    if (com) CoUninitialize();
    return out;
}
// Whether two pictures differ by no more than `tolerance` in any channel of any pixel.
bool Same(const Picture &a, const Picture &b, int tolerance) {
    if (a.width != b.width || a.height != b.height || a.bgra.size() != b.bgra.size() || a.bgra.empty()) return false;
    for (size_t i = 0; i < a.bgra.size(); ++i)
        if (std::abs(a.bgra[i] - b.bgra[i]) > tolerance) {
            std::printf("    pixel %zu, %zu differs: %d against %d\n", i / 4 % a.width, i / 4 / a.width, a.bgra[i], b.bgra[i]);
            return false;
        }
    return true;
}
const scene::File *Texture(const scene::Files &files, const wchar_t *name, texture::Info *info) {
    const scene::File *f = sg::Find(files, name);
    std::wstring why;
    return f && texture::Read(f->bytes.data(), f->bytes.size(), info, nullptr, &why) ? f : nullptr;
}
}  // namespace

// A picture's fully transparent margins are cut away when it is imported, keeping four transparent
// pixels around what shows; it is laid out by its own size and drawn as the whole picture was.
TEST(SceneImportCutsAwayTransparentMarginsAndDrawsTheSame) {
    // Transparent but for a red square with a half-transparent rim: 23..40 by 7..24.
    auto paint = [](uint32_t x, uint32_t y) -> uint32_t {
        if (x >= 24 && x < 40 && y >= 8 && y < 24) return 0xFFFF0000;
        if (x >= 23 && x < 41 && y >= 7 && y < 25) return 0x80FF0000;
        return 0;
    };
    const std::string body = "<fill color=\"#000000\"/><layer source=\"a\" x=\"10\" y=\"-5\" rotation=\"10\"/>";
    const std::string cutXml = Scene("<assets><image id=\"a\" file=\"a.png\" exact=\"true\"/></assets>" + body);
    const std::string wholeXml = Scene("<assets><image id=\"a\" file=\"a.tex\" exact=\"true\"/></assets>" + body);
    const scene::Files package{{L"scene.xml", Bytes(cutXml)}, {L"a.png", AlphaPng(64, 64, paint)}};
    Stage cut, whole;
    scene::Files library;
    texture::Info info;
    CHECK(scene::Import(cut.device.Get(), package, &library, &cut.why) && Texture(library, L"textures/a.tex", &info));
    CHECK(!info.Whole() && info.PictureWidth() == 64 && info.PictureHeight() == 64 && info.cropX == 19 && info.cropY == 3 &&
          info.cropWidth == 26 && info.cropHeight == 26 && info.usedWidth == 26 && info.usedHeight == 26);
    CHECK(cut.Open(package, 200, 100));
    CHECK(whole.Open({{L"scene.xml", Bytes(wholeXml)}, {L"a.tex", Painted(whole.device.Get(), 64, 64, paint)}}, 200, 100));
    const Picture a = cut.Draw(0), b = whole.Draw(0);
    CHECK(Same(a, b, 2));
    CHECK(a.width == 200 && Near(a.At(2 * 42, 2 * 11), 0, 0, 255, 8));

    // A picture the user chose still covers the whole box the default's own size gives.
    const std::string chosenXml = Scene("<settings><image id=\"hero\" label=\"Hero\" default=\"a\"/></settings>"
                                        "<assets><image id=\"a\" file=\"a.png\" exact=\"true\"/></assets>"
                                        "<fill color=\"#000000\"/><layer source=\"$hero\" x=\"10\" y=\"5\"/>");
    std::vector<uint8_t> green(32 * 32 * 4);
    for (size_t i = 0; i < green.size(); i += 4) { green[i] = 0; green[i + 1] = 255; green[i + 2] = 0; green[i + 3] = 255; }
    Stage chosen;
    CHECK(chosen.Open({{L"scene.xml", Bytes(chosenXml)}, {L"a.png", AlphaPng(64, 64, paint)}}, 100, 50, 0,
                      {{sg::ChosenName(L"hero"), bitmap::Build(32, 32, green.data(), green.size())}}));
    const Picture c = chosen.Draw(0);
    CHECK(c.width == 100 && Near(c.At(12, 7), 0, 255, 0, 8) && Near(c.At(72, 47), 0, 255, 0, 8) && Near(c.At(8, 7), 0, 0, 0));
}

// A picture with more detail than any screen shows of it is made smaller when imported: on a
// 3840 x 2160 stage a unit is a pixel of a 4K screen, so a 1024-pixel picture shown 256 points wide
// keeps a quarter of its pixels and a tenth more. It still lies where it did, the right way round.
TEST(SceneImportKeepsNoMoreDetailThanAScreenShows) {
    auto quarters = [](uint32_t x, uint32_t y) -> uint32_t {
        return y < 512 ? (x < 512 ? 0xFFFF0000 : 0xFF00FF00) : (x < 512 ? 0xFF0000FF : 0xFFFFFFFF);
    };
    const std::vector<uint8_t> png = AlphaPng(1024, 1024, quarters);
    auto xml = [](const char *exact) {
        return Scene(std::string("<assets><image id=\"q\" file=\"q.png\"") + exact + "/></assets>"
                     "<fill color=\"#000000\"/><layer source=\"q\" x=\"400\" y=\"200\" width=\"256\"/>", 3840, 2160);
    };
    const scene::Files package{{L"scene.xml", Bytes(xml(""))}, {L"q.png", png}};
    Stage s;
    scene::Files library;
    texture::Info info;
    CHECK(scene::Import(s.device.Get(), package, &library, &s.why) && Texture(library, L"textures/q.tex", &info));
    CHECK(info.usedWidth == 282 && info.usedHeight == 282 && info.PictureWidth() == 1024 && info.cropX == 0 && info.cropWidth == 1024);
    // A larger screen on this PC keeps more; a picture marked exact keeps every pixel.
    CHECK(scene::Import(s.device.Get(), package, &library, &s.why, 7680, 4320) && Texture(library, L"textures/q.tex", &info) &&
          info.usedWidth == 564 && info.PictureWidth() == 1024);
    CHECK(scene::Import(s.device.Get(), {{L"scene.xml", Bytes(xml(" exact=\"true\""))}, {L"q.png", png}}, &library, &s.why) &&
          Texture(library, L"textures/q.tex", &info) && info.usedWidth == 1024 && info.Whole());
    // Drawn at a quarter of 4K the box is 64 pixels square at (100, 50).
    CHECK(s.Open(package, 960, 540));
    const Picture p = s.Draw(0);
    if (p.width != 960) { CHECK(false); return; }
    CHECK(Near(p.At(116, 66), 0, 0, 255, 12) && Near(p.At(148, 66), 0, 255, 0, 12) && Near(p.At(116, 98), 255, 0, 0, 12) &&
          Near(p.At(148, 98), 255, 255, 255, 12));
    CHECK(Near(p.At(98, 66), 0, 0, 0) && Near(p.At(166, 98), 0, 0, 0) && Near(p.At(116, 48), 0, 0, 0) && Near(p.At(148, 116), 0, 0, 0));
}

// Particles wearing a picture whose margins were cut away look as they do wearing the whole one.
TEST(SceneParticlesWearACutPictureAsTheWholeOne) {
    auto dot = [](uint32_t x, uint32_t y) -> uint32_t { return x >= 6 && x < 10 && y >= 6 && y < 10 ? 0xFFFF0000 : 0; };
    auto xml = [](const char *file) {
        return Scene(std::string("<assets><image id=\"dot\" file=\"") + file + "\" exact=\"true\"/></assets><fill color=\"#000000\"/>"
                     "<particles source=\"dot\" emit=\"point\" rate=\"5\" lifetime=\"4\" max=\"20\" speed=\"0\" size=\"16\" fade=\"0\"/>", 100, 50);
    };
    Stage cut, whole;
    CHECK(cut.Open({{L"scene.xml", Bytes(xml("dot.png"))}, {L"dot.png", AlphaPng(16, 16, dot)}}, 200, 100));
    CHECK(whole.Open({{L"scene.xml", Bytes(xml("dot.tex"))}, {L"dot.tex", Painted(whole.device.Get(), 16, 16, dot)}}, 200, 100));
    const Picture a = cut.Draw(10), b = whole.Draw(10);
    CHECK(Same(a, b, 2) && Near(a.At(100, 50), 0, 0, 255, 8));
}

namespace {
// Sparse white dots, still or drifting down, all over a black stage of 400 x 200, with `attributes` added and `inside`
// the emitter; drawn at `time` (and the picture `later` seconds after it, when asked).
struct Dots {
    Picture at, after;
};
bool DrawDots(const std::string &attributes, double time, Dots *out, double later = 0, const std::string &inside = "") {
    Stage s;
    const std::string xml = Scene("<fill color=\"#000000\"/><particles emit=\"area\" rate=\"40\" lifetime=\"10\" max=\"400\" spread=\"0\" fade=\"0\" seed=\"9\" " +
                                  attributes + ">" + inside + "</particles>", 400, 200);
    if (!s.Open({{L"scene.xml", Bytes(xml)}}, 400, 200)) return false;
    out->at = s.Draw(time);
    if (later > 0) out->after = s.Draw(time + later);
    // What is drawn again at the same moment is the same.
    return out->at.width == 400 && s.Draw(time).bgra == out->at.bgra;
}
// The blue of every pixel together.
double Light(const Picture &p) {
    double sum = 0;
    for (size_t i = 0; i < p.bgra.size(); i += 4) sum += p.bgra[i];
    return sum;
}
}  // namespace

// The ranges as they are when not written draw particles exactly as when they are not written.
TEST(SceneParticleRangesWrittenAsTheyAreDrawTheSame) {
    Dots plain, written;
    CHECK(DrawDots("speed=\"30\" size=\"6\" spin=\"40\"", 7, &plain));
    CHECK(DrawDots("speed=\"30\" size=\"6\" spin=\"40\" size-random=\"0.7 1.3\" speed-random=\"0.8 1.2\" opacity-random=\"1 1\" "
                   "rotation-random=\"0 360\" spin-random=\"0.5 1.5\" distance=\"0 0\" focus=\"0.5\" defocus=\"0\"", 7, &written));
    CHECK(!plain.at.bgra.empty() && plain.at.bgra == written.at.bgra);
}

// Each particle takes its size and opacity from the ranges given.
TEST(SceneParticlesTakeTheirSizeAndOpacityFromTheirRanges) {
    Dots whole, half, faint;
    CHECK(DrawDots("speed=\"0\" size=\"8\" size-random=\"1 1\"", 5, &whole));
    CHECK(DrawDots("speed=\"0\" size=\"8\" size-random=\"0.5 0.5\"", 5, &half));
    CHECK(DrawDots("speed=\"0\" size=\"8\" size-random=\"1 1\" opacity-random=\"0.5 0.5\"", 5, &faint));
    // Half as large covers about a quarter as much; half as opaque gives about half the light, where they are.
    const double size = Lit(half.at, 20) / (double)Lit(whole.at, 20), light = Light(faint.at) / Light(whole.at);
    std::printf("  half the size lights %.2f as many pixels; half the opacity gives %.2f of the light\n", size, light);
    CHECK(size > 0.12 && size < 0.4);
    CHECK(light > 0.42 && light < 0.58);
}

// Particles far away are smaller, fainter and slower, and as many of them are in the air.
TEST(SceneParticlesFarAwayAreSmallerFainterAndSlower) {
    Dots close, away;
    // Four times as large and four times as far: drawn as large, at four tenths of the opacity.
    CHECK(DrawDots("speed=\"40\" angle=\"90\" size=\"6\" size-random=\"1 1\"", 6, &close, 0.25));
    CHECK(DrawDots("speed=\"40\" angle=\"90\" size=\"24\" size-random=\"1 1\" distance=\"1 1\"", 6, &away, 0.25));
    const int nearLit = Lit(close.at, 20), farLit = Lit(away.at, 20);
    const double faint = Light(away.at) / Light(close.at);
    std::printf("  %d and %d pixels lit, %.2f of the light\n", nearLit, farLit, faint);
    CHECK(farLit > nearLit * 0.7 && farLit < nearLit * 1.4);
    CHECK(faint > 0.3 && faint < 0.5);
    // How far down the dots went in a quarter of a second: the shift that lays the first picture best on the second.
    const auto moved = [](const Dots &d) {
        int best = 0;
        double least = 1e30;
        for (int dy = 0; dy <= 16; ++dy) {
            double off = 0;
            for (int y = 20; y < 180; ++y)
                for (int x = 0; x < 400; ++x) off += std::abs(d.at.At(x, y)[0] - d.after.At(x, y + dy)[0]);
            if (off < least) least = off, best = dy;
        }
        return best;
    };
    std::printf("  %d and %d points down in a quarter of a second\n", moved(close), moved(away));
    CHECK(moved(close) >= 8 && moved(close) <= 12 && moved(away) >= 1 && moved(away) <= 4);
}

// Away from the distance in focus, a particle is spread wider and dimmer.
TEST(SceneParticlesAwayFromTheFocusAreSofter) {
    Dots sharp, soft;
    CHECK(DrawDots("speed=\"0\" size=\"10\" size-random=\"1 1\"", 5, &sharp));
    CHECK(DrawDots("speed=\"0\" size=\"10\" size-random=\"1 1\" focus=\"1\" defocus=\"1\"", 5, &soft));
    int brightest[2]{};
    for (size_t i = 0; i < sharp.at.bgra.size(); i += 4) {
        brightest[0] = std::max<int>(brightest[0], sharp.at.bgra[i]);
        brightest[1] = std::max<int>(brightest[1], soft.at.bgra[i]);
    }
    std::printf("  %d and %d pixels reached, brightest %d and %d\n", Lit(sharp.at, 4), Lit(soft.at, 4), brightest[0], brightest[1]);
    CHECK(Lit(soft.at, 4) > Lit(sharp.at, 4) * 1.5 && brightest[1] < brightest[0]);
    // Softened, as much light is there, spread out.
    const double light = Light(soft.at) / Light(sharp.at);
    CHECK(light > 0.8 && light < 1.25);
}

// A curve over a particle's life multiplies its size, its opacity or its colour; one that goes where the older -end
// attributes would take it draws as they do. Written as nothing, the eddies and the whirl draw as when unwritten.
TEST(SceneParticlesFollowTheirCurvesOverTheirLives) {
    const auto curve = [](const char *property, const std::string &keys) { return std::string("<over-life property=\"") + property + "\">" + keys + "</over-life>"; };
    Dots plain, twice, half, halved, red, ending, fading, none;
    CHECK(DrawDots("speed=\"0\" size=\"16\" size-random=\"1 1\"", 5, &plain));
    CHECK(DrawDots("speed=\"0\" size=\"8\" size-random=\"1 1\"", 5, &twice, 0, curve("size", "<key at=\"0\" value=\"2\"/>")));
    CHECK(DrawDots("speed=\"0\" size=\"16\" size-random=\"1 1\"", 5, &half, 0, curve("opacity", "<key at=\"0\" value=\"0.5\"/>")));
    CHECK(DrawDots("speed=\"0\" size=\"16\" size-random=\"1 1\" opacity-random=\"0.5 0.5\"", 5, &halved));
    CHECK(DrawDots("speed=\"0\" size=\"16\" size-random=\"1 1\"", 5, &red, 0, curve("color", "<key at=\"0\" value=\"#FF0000\"/>")));
    CHECK(DrawDots("speed=\"0\" size=\"16\" size-random=\"1 1\" opacity-end=\"0\" size-end=\"4\"", 5, &ending));
    CHECK(DrawDots("speed=\"0\" size=\"16\" size-random=\"1 1\"", 5, &fading, 0,
                   curve("opacity", "<key at=\"0\" value=\"1\"/><key at=\"1\" value=\"0\"/>") + curve("size", "<key at=\"0\" value=\"1\"/><key at=\"1\" value=\"0.25\"/>")));
    CHECK(DrawDots("speed=\"0\" size=\"16\" size-random=\"1 1\" turbulence=\"0\" vortex=\"0\" vortex-radius=\"20\"", 5, &none));
    CHECK(Same(plain.at, twice.at, 2));
    CHECK(Same(ending.at, fading.at, 2));
    CHECK(plain.at.bgra == none.at.bgra);
    // Half as opaque all its life is half as opaque.
    CHECK(Same(half.at, halved.at, 2));
    double reds = 0, others = 0;
    for (size_t i = 0; i < red.at.bgra.size(); i += 4) reds += red.at.bgra[i + 2], others += red.at.bgra[i] + red.at.bgra[i + 1];
    std::printf("  red gives %.2f of the red and %.0f of the rest\n", reds / Light(plain.at), others);
    CHECK(reds / Light(plain.at) > 0.98 && reds / Light(plain.at) < 1.02 && others == 0);
}

namespace {
// A mask of w x h, as bright as `paint` says (0 to 255) at each pixel.
template <typename Paint> std::vector<uint8_t> MaskOf(ID3D11Device *device, uint32_t w, uint32_t h, Paint paint) {
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t *q = &bgra[((size_t)y * w + x) * 4];
            q[0] = q[1] = q[2] = (uint8_t)paint(x, y); q[3] = 255;
        }
    std::vector<uint8_t> mask;
    std::wstring why;
    scene::EncodeTexture(device, bgra.data(), w, h, (size_t)w * 4, scene::TextureKind::Mask, &mask, &why);
    return mask;
}
// The blue of every pixel in columns x0 to x1.
double LightIn(const Picture &p, int x0, int x1) {
    double sum = 0;
    for (int y = 0; y < p.height; ++y)
        for (int x = x0; x < x1; ++x) sum += p.At(x, y)[0];
    return sum;
}
}  // namespace

// Particles born on a mask are born where it is bright, as many in a place as it is bright there, and none where it is
// black; the mask lies over their box as a node's mask does, whatever its own size.
TEST(SceneParticlesAreBornWhereTheirMaskIsBright) {
    Stage s;
    // Over the left three quarters, from black to white; black over the last quarter.
    const auto ramp = MaskOf(s.device.Get(), 200, 100, [](uint32_t x, uint32_t) { return x < 150 ? x * 255 / 150 : 0; });
    const std::string xml = Scene("<assets><mask id=\"m\" file=\"m.tex\"/><mask id=\"black\" file=\"black.tex\"/></assets><fill color=\"#000000\"/>"
                                  "<particles emit=\"mask\" emit-mask=\"m\" rate=\"400\" lifetime=\"10\" max=\"4000\" speed=\"0\" size=\"2\" size-random=\"1 1\" fade=\"0\" seed=\"4\"/>"
                                  "<particles x=\"0\" y=\"0\" width=\"400\" height=\"100\" emit=\"mask\" emit-mask=\"black\" rate=\"400\" lifetime=\"10\" max=\"4000\" "
                                  "speed=\"0\" size=\"20\" fade=\"0\"/>",
                                  400, 200);
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"m.tex", ramp}, {L"black.tex", MaskOf(s.device.Get(), 8, 8, [](uint32_t, uint32_t) { return 0; })}}, 400, 200));
    const Picture p = s.Draw(30);
    if (p.width != 400) { CHECK(false); return; }
    // The ramp's mean brightness in each of its thirds is 1/6, 3/6 and 5/6.
    const double a = LightIn(p, 0, 100), b = LightIn(p, 100, 200), c = LightIn(p, 200, 300), beyond = LightIn(p, 304, 400);
    std::printf("  light in the thirds of the ramp %.0f, %.0f, %.0f; past it %.0f\n", a, b, c, beyond);
    CHECK(a > 0 && b / a > 2.4 && b / a < 3.6 && c / b > 1.4 && c / b < 1.95 && beyond == 0);
    // Drawn again at the same moment, with the mask's sums kept, it is the same.
    s.Draw(12);
    CHECK(s.Draw(30).bgra == p.bgra);
}

// A whirl turns particles about its centre as they age; eddies carry them about from where they were born.
TEST(SceneParticlesTurnInAWhirlAndAreCarriedByEddies) {
    const auto draw = [](const std::string &attributes, double time, Picture *out) {
        Stage s;
        const std::string xml = Scene("<fill color=\"#000000\"/><particles emit=\"point\" rate=\"200\" lifetime=\"2\" max=\"800\" spread=\"0\" angle=\"0\" "
                                      "size=\"3\" size-random=\"1 1\" speed-random=\"1 1\" fade=\"0\" " + attributes + "/>", 400, 200);
        if (!s.Open({{L"scene.xml", Bytes(xml)}}, 400, 200)) return false;
        *out = s.Draw(time);
        return out->width == 400 && s.Draw(time).bgra == out->bgra;
    };
    // Dots fly right from the middle at 60 points a second. Lit off their line, above it and below it.
    const auto off = [](const Picture &p, double *above, double *below) {
        *above = *below = 0;
        for (int y = 0; y < 200; ++y)
            for (int x = 0; x < 400; ++x) {
                if (y < 94) *above += p.At(x, y)[0];
                else if (y > 106) *below += p.At(x, y)[0];
            }
    };
    Picture straight, clockwise, back;
    double above = 0, below = 0;
    CHECK(draw("speed=\"60\"", 5, &straight));
    off(straight, &above, &below);
    CHECK(above == 0 && below == 0);
    // Turning a quarter a second, wherever they are: one a second old is 60 points straight below the middle.
    CHECK(draw("speed=\"60\" vortex=\"90\" vortex-radius=\"100000\"", 5, &clockwise));
    off(clockwise, &above, &below);
    CHECK(below > 0 && clockwise.At(200, 160)[0] + clockwise.At(201, 160)[0] + clockwise.At(200, 161)[0] + clockwise.At(199, 159)[0] > 0);
    CHECK(draw("speed=\"60\" vortex=\"-90\" vortex-radius=\"100000\"", 5, &back));
    double backAbove = 0, backBelow = 0;
    off(back, &backAbove, &backBelow);
    std::printf("  whirling: %.0f above and %.0f below; the other way %.0f and %.0f\n", above, below, backAbove, backBelow);
    CHECK(backAbove > 0 && std::abs(backAbove - below) < below * 0.05 && std::abs(backBelow - above) < 0.05 * below + 1);
    // Still dots in eddies 30 points strong drift about their birthplace, at most twice that far each way, and move on.
    Picture eddies, later;
    CHECK(draw("speed=\"0\" turbulence=\"30\" turbulence-scale=\"40\" turbulence-speed=\"1\"", 5, &eddies));
    CHECK(draw("speed=\"0\" turbulence=\"30\" turbulence-scale=\"40\" turbulence-speed=\"1\"", 5.3, &later));
    double inside = 0, outside = 0, middle = 0;
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 400; ++x) {
            const int v = eddies.At(x, y)[0];
            (std::abs(x - 200) <= 64 && std::abs(y - 100) <= 64 ? inside : outside) += v;
            if (std::abs(x - 200) <= 4 && std::abs(y - 100) <= 4) middle += v;
        }
    std::printf("  in eddies: %.0f within reach, %.0f beyond, %.0f in the middle\n", inside, outside, middle);
    CHECK(outside == 0 && inside > middle * 4 && eddies.bgra != later.bgra);
}

// Each particle wears one of the pictures the emitter names, about as many each.
TEST(SceneParticlesWearSeveralPictures) {
    Stage s;
    const std::string xml = Scene("<assets><image id=\"red\" file=\"red.tex\" exact=\"true\"/><image id=\"green\" file=\"green.tex\" exact=\"true\"/>"
                                  "<frames id=\"blue\"><frame file=\"blue.tex\"/><frame file=\"blue.tex\"/></frames></assets><fill color=\"#000000\"/>"
                                  "<particles source=\"red green blue\" emit=\"area\" rate=\"60\" lifetime=\"10\" max=\"600\" speed=\"0\" spread=\"0\" size=\"6\" "
                                  "size-random=\"1 1\" fade=\"0\" seed=\"2\"/>", 400, 200);
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"red.tex", Solid(s.device.Get(), 8, 8, 0xFFFF0000)}, {L"green.tex", Solid(s.device.Get(), 8, 8, 0xFF00FF00)},
                  {L"blue.tex", Solid(s.device.Get(), 8, 8, 0xFF0000FF)}}, 400, 200));
    const Picture p = s.Draw(20);
    if (p.width != 400) { CHECK(false); return; }
    int count[3]{};
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 400; ++x) {
            const auto c = p.At(x, y);
            for (int i = 0; i < 3; ++i) count[i] += c[i] > 120 && c[(i + 1) % 3] < 60 && c[(i + 2) % 3] < 60;
        }
    std::printf("  %d blue, %d green, %d red pixels\n", count[0], count[1], count[2]);
    for (int i = 0; i < 3; ++i) CHECK(count[i] > (count[0] + count[1] + count[2]) / 5);
}

// Frames are timed without failing and, in the main loop, without waiting for the graphics card:
// a frame waited for is timed itself, and frames that are not carry the card's time for the
// newest earlier frame it has finished.
TEST(SceneFramesAreTimedWithoutWaitingForTheCard) {
    Stage s;
    CHECK(s.Open({{L"scene.xml", Bytes(Scene("<fill color=\"#204060\"/>"))}}, 640, 360));
    scene::Inputs in;
    float waited = -1, ms = -1;
    CHECK(s.renderer.Draw(in, nullptr, s.output.Get(), 1, &waited, &s.why, true) && waited > 0);
    bool timed = false;
    for (int i = 0; i < 40; ++i) {
        in.data.time = i / 30.0;
        CHECK(s.renderer.Draw(in, nullptr, s.output.Get(), 1, &ms, &s.why) && ms >= 0);
        if (ms > 0) timed = true;
    }
    CHECK(timed);
}

namespace {
// The frame with its pieces laid over it, as the graphics card does. Black where they come to more than white:
// dimmed, that would be brighter than the scene is.
Picture Laid(const std::vector<Picture> &parts) {
    Picture p = parts.empty() ? Picture{} : parts[0];
    for (size_t i = 1; i < parts.size(); ++i)
        for (size_t at = 0; at < p.bgra.size(); at += 4) {
            const uint8_t *q = &parts[i].bgra[at];
            for (int c = 0; c < 3; ++c) {
                const double v = std::floor(q[c] + p.bgra[at + c] * (255 - q[3]) / 255.0 + .5);
                p.bgra[at + c] = v > 257 ? 0 : (uint8_t)std::min(255.0, v);
            }
        }
    return p;
}
int Furthest(const Picture &a, const Picture &b) {
    int most = a.bgra.size() == b.bgra.size() && !a.bgra.empty() ? 0 : 255;
    for (size_t i = 0; most < 255 && i < a.bgra.size(); ++i) if (i % 4 != 3) most = std::max(most, std::abs(a.bgra[i] - b.bgra[i]));
    return most;
}
// A sky with light in it, for what is drawn over it.
std::vector<uint8_t> Sky(ID3D11Device *device) {
    return Painted(device, 160, 90, [](uint32_t x, uint32_t y) {
        return 0xFF000000u | ((40 + x) << 16) | ((60 + y * 2) << 8) | (x > 100 && y < 40 ? 255u : 120u);
    });
}
// A figure with soft edges.
std::vector<uint8_t> Figure(ID3D11Device *device) {
    return Painted(device, 160, 90, [](uint32_t x, uint32_t y) {
        const double r = std::hypot((double)x - 80, (double)y - 45), a = std::clamp((38 - r) / 12, 0.0, 1.0);
        return ((uint32_t)std::lround(a * 255) << 24) | (200u << 16) | (90u << 8) | (30 + x);
    });
}
}  // namespace

TEST(SceneInPiecesIsTheSceneAgain) {
    Stage s;
    const std::string assets = "<assets><image id=\"sky\" file=\"sky.tex\" exact=\"true\"/><image id=\"her\" file=\"her.tex\" exact=\"true\"/>"
                               "<mask id=\"half\" file=\"half.tex\"/></assets>";
    const scene::Files pictures{{L"sky.tex", Sky(s.device.Get())}, {L"her.tex", Figure(s.device.Get())}, {L"half.tex", HalfMask(s.device.Get())}};
    const auto over = [](const char *id, const std::string &attributes, const std::string &inside) {
        return std::string("<layer id=\"") + id + "\" source=\"her\" full=\"true\" " + attributes + ">" + inside + "</layer>";
    };
    struct Case { std::string name, second, third; };
    std::vector<Case> cases{
        {"plain", over("a", "", ""), over("b", "x=\"30\"", "")},
        {"faint", over("a", "opacity=\"0.4\"", ""), over("b", "opacity=\"0.7\" mask=\"half\"", "")},
        {"adds", over("a", "blend=\"add\"", ""), over("b", "", "")},
        {"adds last", over("a", "", ""), over("b", "blend=\"add\" opacity=\"0.6\"", "")},
        {"screens", over("a", "blend=\"screen\"", ""), over("b", "blend=\"screen\" opacity=\"0.5\"", "")},
        {"multiplies", over("a", "blend=\"multiply\"", ""), over("b", "blend=\"multiply\" opacity=\"0.5\"", "")},
        {"group", "<group id=\"a\">" + over("a1", "blend=\"add\"", "") + over("a2", "", "") + "</group>",
                  "<group id=\"b\" opacity=\"0.5\">" + over("b1", "", "") + over("b2", "blend=\"add\"", "") + "</group>"},
    };
    for (const char *mode : {"darken", "color-burn", "linear-burn", "lighten", "color-dodge", "overlay", "soft-light", "hard-light",
                             "vivid-light", "linear-light", "difference", "exclusion", "hue", "saturation", "color", "luminosity"}) {
        const std::string blend = "blend=\"" + std::string(mode) + "\"";
        cases.push_back({mode, over("a", blend, ""), over("b", "x=\"30\" " + blend + " opacity=\"0.5\"", "")});
        cases.push_back({std::string(mode) + " between", over("a", "", "") + over("a2", "x=\"30\" " + blend, ""), over("b", "x=\"-30\" mask=\"half\"", "")});
        cases.push_back({std::string(mode) + " in a group", "<group id=\"a\">" + over("a1", "blend=\"add\" opacity=\"0.4\"", "") + over("a2", blend, "") + "</group>",
                         "<group id=\"b\" opacity=\"0.5\">" + over("b1", "", "") + over("b2", "x=\"30\" " + blend, "") + "</group>"});
        cases.push_back({std::string(mode) + " particles", "<particles id=\"a\" preset=\"petals\" full=\"true\" size=\"9\" rate=\"60\" " + blend + "/>", over("b", "", "")});
    }
    for (const std::wstring &type : sg::EffectTypes()) {
        const std::string e = "<effect type=\"" + ToUtf8(type) + "\"" + (type == L"grade" ? " brightness=\"0.3\" contrast=\"1.4\"/>" : "/>");
        const std::string part = e.substr(0, e.size() - 2) + " mix=\"0.5\"/>";
        cases.push_back({ToUtf8(type) + ", half of it", over("a", "", part), over("b", "blend=\"overlay\"", part)});
        cases.push_back({ToUtf8(type), over("a", "", e), over("b", "", "")});
        cases.push_back({ToUtf8(type) + ", adds", over("a", "", ""), over("b", "blend=\"add\"", e)});
    }
    std::set<std::wstring> falling;
    for (const auto &v : sg::PresetValues()) falling.insert(v[0]);
    for (const std::wstring &preset : falling) {
        const std::string p = "preset=\"" + ToUtf8(preset) + "\" full=\"true\" size=\"9\" rate=\"60\"/>";
        cases.push_back({ToUtf8(preset), "<particles id=\"a\" " + p, over("b", "", "")});
        cases.push_back({ToUtf8(preset) + " last", over("a", "", ""), "<particles id=\"b\" " + p});
    }
    for (const Case &c : cases) {
        Stage one;
        one.device = s.device;
        scene::Files package{{L"scene.xml", Bytes(Scene(assets + "<layer id=\"sky\" source=\"sky\" full=\"true\"/>" + c.second + c.third, 160, 90))}};
        package.insert(package.end(), pictures.begin(), pictures.end());
        std::printf("    %s:", c.name.c_str());
        if (!one.Open(package, 160, 90)) { CHECK(false); continue; }
        for (const float scale : {1.f, .6f}) {
            const Picture whole = one.Draw(.4, {}, scale);
            // Two cuts, then one, at each place; a cut that holds both layers must draw them as they are, too.
            for (const std::vector<std::wstring> &cuts : {std::vector<std::wstring>{L"a", L"b"}, {L"a"}, {L"b"}}) {
                const Picture laid = Laid(one.Pieces(.4, cuts, 2, scale));
                const int off = Furthest(whole, laid);
                std::printf(" %d", off);
                // A piece worked out from the scene with it and without is up to a step and a rounding away. Stretched, all are
                // worked out so, and where two lie over each other that comes twice, at a few places.
                const bool twice = scale < 1 && cuts.size() == 2;
                CHECK(off <= (twice ? 4 : 2));
                if (off > 2) {
                    size_t beyond = 0;
                    for (size_t i = 0; i < laid.bgra.size(); ++i) beyond += i % 4 != 3 && std::abs(laid.bgra[i] - whole.bgra[i]) > 2;
                    const double share = beyond * 100.0 / (laid.bgra.size() / 4 * 3);
                    std::printf(" (%.2f %% of it past 2)", share);
                    CHECK(share < 4);
                }
            }
        }
        std::printf("\n");
    }
}

TEST(ScenePiecesCoverAndShineAsTheirLayersDo) {
    Stage s;
    const std::string xml = Scene(
        "<assets><image id=\"red\" file=\"red.tex\" exact=\"true\"/></assets><fill color=\"#202020\"/>"
        "<layer id=\"solid\" source=\"red\" x=\"10\" y=\"10\" width=\"20\" height=\"20\"/>"
        "<layer id=\"light\" source=\"red\" x=\"40\" y=\"10\" width=\"20\" height=\"20\" blend=\"add\"/>"
        "<layer id=\"gone\" source=\"red\" x=\"70\" y=\"10\" width=\"20\" height=\"20\" opacity=\"0\"/>");
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"red.tex", Solid(s.device.Get(), 20, 20, 0xFFFF0000)}}, 100, 50));
    scene::PiecesDrawn drawn;
    const std::vector<Picture> p = s.Pieces(0, {L"solid", L"light", L"gone"}, 4, 1, &drawn);
    if (p.size() != 4) { CHECK(false); return; }
    const auto cover = [&](size_t part, int x, int y) { return (int)p[part].bgra[((size_t)y * 100 + x) * 4 + 3]; };
    CHECK(Near(p[0].At(20, 20), 32, 32, 32) && Near(p[1].At(20, 20), 0, 0, 255) && cover(1, 20, 20) == 255 && cover(1, 50, 20) == 0);
    // Light covers nothing and goes no further than white, and a layer that shows nothing reaches nowhere.
    CHECK(Near(p[2].At(50, 20), 0, 0, 255 - 32) && cover(2, 50, 20) == 0);
    CHECK(drawn.reach[2].right <= drawn.reach[2].left);
    // Only as much as the layer can reach is given.
    CHECK(drawn.reach[0].left >= 8 && drawn.reach[0].right <= 32 && drawn.reach[0].top >= 8 && drawn.reach[0].bottom <= 32);
    // A piece named after no node, or out of the scene's order, is nothing, and the rest of the scene stays whole.
    const Picture whole = s.Draw(0);
    CHECK(Furthest(whole, Laid(s.Pieces(0, {L"nobody", L"light"}, 4))) <= 2);
    CHECK(Furthest(whole, Laid(s.Pieces(0, {L"light", L"solid"}, 4))) <= 2);
    CHECK(Furthest(whole, Laid(s.Pieces(0, {}, 4))) == 0);
}

namespace {
// What each blend mode makes of an opaque colour `b` and a colour `s` that covers `a` of it, 0 to 1, written from the
// published formulas and not from the shader's.
using Rgb = std::array<double, 3>;
Rgb Blended(const std::string &mode, const Rgb &b, const Rgb &s, double a) {
    const auto lum = [](const Rgb &c) { return .3 * c[0] + .59 * c[1] + .11 * c[2]; };
    const auto sat = [](const Rgb &c) { return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]}); };
    const auto withLum = [&](Rgb c, double l) {
        const double d = l - lum(c);
        for (double &v : c) v += d;
        const double n = std::min({c[0], c[1], c[2]}), x = std::max({c[0], c[1], c[2]});
        for (double &v : c) {
            if (n < 0) v = l + (v - l) * l / (l - n);
            if (x > 1) v = l + (v - l) * (1 - l) / (x - l);
        }
        return c;
    };
    const auto withSat = [&](Rgb c, double to) {
        const double n = std::min({c[0], c[1], c[2]}), was = sat(c);
        for (double &v : c) v = was > 0 ? (v - n) / was * to : 0;
        return c;
    };
    if (mode == "hue" || mode == "saturation" || mode == "color" || mode == "luminosity") {
        const Rgb full = mode == "hue" ? withLum(withSat(s, sat(b)), lum(b)) : mode == "saturation" ? withLum(withSat(b, sat(s)), lum(b))
                         : mode == "color" ? withLum(s, lum(b)) : withLum(b, lum(s));
        return {b[0] + a * (full[0] - b[0]), b[1] + a * (full[1] - b[1]), b[2] + a * (full[2] - b[2])};
    }
    const auto dodge = [](double below, double by) { return below <= 0 ? 0 : by >= 1 ? 1 : std::min(1.0, below / (1 - by)); };
    const auto burn = [](double below, double by) { return below >= 1 ? 1 : by >= 1 ? 0 : std::max(0.0, 1 - (1 - below) / (1 - by)); };
    const auto hard = [](double below, double above) { return above <= .5 ? 2 * below * above : 1 - 2 * (1 - below) * (1 - above); };
    Rgb out{};
    for (int i = 0; i < 3; ++i) {
        const double x = b[i], y = s[i];
        // Transparency is in these three's formulas; in the others the outcome shows through as much as the colour covers.
        if (mode == "color-dodge") { out[i] = dodge(x, y * a); continue; }
        if (mode == "color-burn") { out[i] = burn(x, (1 - y) * a); continue; }
        if (mode == "difference") { out[i] = std::abs(x - y * a); continue; }
        double f = y;
        if (mode == "darken") f = std::min(x, y);
        else if (mode == "lighten") f = std::max(x, y);
        else if (mode == "linear-burn") f = std::max(0.0, x + y - 1);
        else if (mode == "overlay") f = hard(y, x);
        else if (mode == "hard-light") f = hard(x, y);
        else if (mode == "soft-light") {
            const double d = x <= .25 ? ((16 * x - 12) * x + 4) * x : std::sqrt(x);
            f = y <= .5 ? x - (1 - 2 * y) * x * (1 - x) : x + (2 * y - 1) * (d - x);
        } else if (mode == "vivid-light") f = y <= .5 ? burn(x, 1 - 2 * y) : dodge(x, 2 * y - 1);
        else if (mode == "linear-light") f = std::clamp(x + 2 * y - 1, 0.0, 1.0);
        else if (mode == "exclusion") f = x + y - 2 * x * y;
        out[i] = x + a * (f - x);
    }
    return out;
}
const char *const kMixing[] = {"darken", "color-burn", "linear-burn", "lighten", "color-dodge", "overlay", "soft-light", "hard-light",
                               "vivid-light", "linear-light", "difference", "exclusion", "hue", "saturation", "color", "luminosity"};
// Pictures of many colours, one point to a pixel: `below` opaque, `above` of one cover.
uint32_t Below(uint32_t x, uint32_t y) { return 0xFF000000u | (x * 4 << 16) | (y * 4 << 8) | ((x * 7 + y * 13) % 64 * 4 + 3); }
uint32_t Above(uint32_t x, uint32_t y) { return (((x * 11 + y * 5) % 64 * 4 + 1) << 16) | ((x * 3 + y * 29) % 64 * 4 << 8) | ((63 - x) * 4 + 2); }
}  // namespace

// Every mode the card has no blending for, against its formula, with a layer that covers all and one that covers half.
TEST(SceneBlendModesFollowTheirFormulas) {
    Stage s;
    const auto below = Painted(s.device.Get(), 64, 64, Below);
    const auto solid = Painted(s.device.Get(), 64, 64, [](uint32_t x, uint32_t y) { return 0xFF000000u | Above(x, y); });
    const auto half = Painted(s.device.Get(), 64, 64, [](uint32_t x, uint32_t y) { return 0x80000000u | Above(x, y); });
    for (const char *mode : kMixing) {
        for (const int covers : {255, 128}) {
            Stage one;
            one.device = s.device;
            const std::string xml = Scene("<assets><image id=\"b\" file=\"b.tex\" exact=\"true\"/><image id=\"s\" file=\"s.tex\" exact=\"true\"/></assets>"
                                          "<layer source=\"b\"/><layer source=\"s\" blend=\"" + std::string(mode) + "\"/>", 64, 64);
            if (!one.Open({{L"scene.xml", Bytes(xml)}, {L"b.tex", below}, {L"s.tex", covers == 255 ? solid : half}}, 64, 64)) { CHECK(false); continue; }
            const Picture p = one.Draw(0);
            if (p.width != 64) { CHECK(false); continue; }
            double worst = 0;
            for (uint32_t y = 0; y < 64; ++y)
                for (uint32_t x = 0; x < 64; ++x) {
                    const uint32_t b = Below(x, y), c = Above(x, y);
                    const double a = covers / 255.0;
                    // The layer's colours are kept multiplied by its cover, to 8 bits.
                    const auto kept = [&](uint32_t v) { return std::round((v & 255) * a) / 255 / a; };
                    const Rgb want = Blended(mode, {(b >> 16 & 255) / 255.0, (b >> 8 & 255) / 255.0, (b & 255) / 255.0},
                                             {kept(c >> 16), kept(c >> 8), kept(c)}, a);
                    const auto got = p.At(x, y);
                    for (int i = 0; i < 3; ++i) worst = std::max(worst, std::abs(got[2 - i] - want[i] * 255));
                }
            std::printf("    %s, %d of 255: %.2f\n", mode, covers, worst);
            CHECK(worst <= 1.01);
        }
    }
}

// Opacity, a mask and what a group already holds, for the modes that read what is below.
TEST(SceneBlendModesTakeOpacityMasksAndGroups) {
    Stage s;
    const std::string assets = "<assets><image id=\"b\" file=\"b.tex\" exact=\"true\"/><image id=\"s\" file=\"s.tex\" exact=\"true\"/><mask id=\"half\" file=\"half.tex\"/></assets>";
    const auto open = [&](Stage *one, const std::string &body) {
        one->device = s.device;
        return one->Open({{L"scene.xml", Bytes(Scene(assets + body, 100, 50))}, {L"b.tex", Solid(s.device.Get(), 20, 20, 0xFF336699)},
                          {L"s.tex", Solid(s.device.Get(), 20, 20, 0xFFCC8040)}, {L"half.tex", HalfMask(s.device.Get())}}, 100, 50);
    };
    const Rgb b{0x33 / 255.0, 0x66 / 255.0, 0x99 / 255.0}, c{0xCC / 255.0, 0x80 / 255.0, 0x40 / 255.0};
    const auto alike = [](const std::array<int, 3> &got, const Rgb &want) {
        return Near(got, (int)std::lround(want[2] * 255), (int)std::lround(want[1] * 255), (int)std::lround(want[0] * 255), 1);
    };
    for (const char *mode : kMixing) {
        const std::string blend = " blend=\"" + std::string(mode) + "\"";
        Stage one;
        if (!open(&one, "<fill color=\"#336699\"/><layer source=\"s\" opacity=\"0.4\"" + blend + "/><layer source=\"s\" x=\"30\" mask=\"half\"" + blend +
                            // In a group with a picture of its own: over what the group holds, and alone beside it.
                            "/><group x=\"60\" opacity=\"0.5\"><layer source=\"b\" width=\"10\" height=\"20\" fit=\"stretch\"/><layer source=\"s\"" + blend + "/></group>"
                            // Half off the stage: what is below is copied only where the layer shows.
                            "<layer source=\"s\" x=\"90\" y=\"40\"" + blend + "/>")) {
            CHECK(false);
            continue;
        }
        const Picture p = one.Draw(0);
        if (p.width != 100) { CHECK(false); continue; }
        const Rgb full = Blended(mode, b, c, 1), faint = Blended(mode, b, c, .4);
        const auto mean = [&](const Rgb &v) { return Rgb{(v[0] + b[0]) / 2, (v[1] + b[1]) / 2, (v[2] + b[2]) / 2}; };
        const bool right = alike(p.At(10, 10), faint) && alike(p.At(33, 10), full) && alike(p.At(47, 10), b) && alike(p.At(64, 10), mean(full)) &&
                           alike(p.At(76, 10), mean(c)) && alike(p.At(95, 45), full) && alike(p.At(85, 45), b);
        if (!right) std::printf("    %s\n", mode);
        CHECK(right);
    }
}

// Particles in such a mode are blended as one picture: where two of them lie over each other, once.
TEST(SceneParticlesBlendAsOnePictureWhereTheirModeReadsBelow) {
    Stage s;
    const auto draw = [&](const std::string &attributes) {
        Stage one;
        one.device = s.device;
        const std::string xml = Scene("<assets><image id=\"s\" file=\"s.tex\" exact=\"true\"/></assets><fill color=\"#336699\"/>"
                                      "<particles id=\"p\" source=\"s\" full=\"true\" emit=\"area\" size=\"12\" rate=\"30\" max=\"100\" lifetime=\"4\" fade=\"0\"" + attributes + "/>");
        return one.Open({{L"scene.xml", Bytes(xml)}, {L"s.tex", Solid(s.device.Get(), 20, 20, 0xFFCC8040)}}, 100, 50) ? one.Draw(5) : Picture{};
    };
    const Rgb b{0x33 / 255.0, 0x66 / 255.0, 0x99 / 255.0}, c{0xCC / 255.0, 0x80 / 255.0, 0x40 / 255.0};
    const Picture plain = draw(""), mixed = draw(" blend=\"difference\""), faint = draw(" blend=\"difference\" opacity=\"0.5\"");
    if (plain.width != 100 || mixed.width != 100 || faint.width != 100) { CHECK(false); return; }
    const Rgb once = Blended("difference", b, c, 1), half = Blended("difference", b, c, .5);
    int covered = 0, bare = 0, wrong = 0;
    for (int y = 0; y < 50; ++y)
        for (int x = 0; x < 100; ++x) {
            const auto is = [&](const Picture &p, const Rgb &want) {
                const auto got = p.At(x, y);
                return std::abs(got[0] - want[2] * 255) <= 2 && std::abs(got[1] - want[1] * 255) <= 2 && std::abs(got[2] - want[0] * 255) <= 2;
            };
            if (is(plain, c)) { ++covered; wrong += !is(mixed, once) || !is(faint, half); }
            else if (is(plain, b)) { ++bare; wrong += !is(mixed, b) || !is(faint, b); }
        }
    std::printf("    %d covered, %d bare, %d wrong\n", covered, bare, wrong);
    CHECK(covered > 500 && bare > 100 && !wrong);
}

// How much of an effect shows: all of it as without saying so, none as without it, and between them the two pictures mixed,
// for the effects that colour, those that push, those that spread and an author's shader, with a mask and without.
TEST(SceneEffectsShowAsMuchAsTheirMixSays) {
    Stage s;
    const std::string assets = "<assets><image id=\"sky\" file=\"sky.tex\" exact=\"true\"/><image id=\"her\" file=\"her.tex\" exact=\"true\"/>"
                               "<mask id=\"half\" file=\"half.tex\"/><shader id=\"paint\" kind=\"effect\" file=\"paint.hlsl\"/></assets>";
    const std::string hlsl = "float4 main(float2 uv : TEXCOORD0) : SV_Target {\n"
                             "    float4 c = source.Sample(linearClamp, uv);\n"
                             "    return lerp(c, float4(c.a * (1 - c.gbr), c.a), mask.Sample(linearClamp, uv).r);\n}\n";
    const scene::Files pictures{{L"sky.tex", Sky(s.device.Get())}, {L"her.tex", Figure(s.device.Get())}, {L"half.tex", HalfMask(s.device.Get())}, {L"paint.hlsl", Bytes(hlsl)}};
    const auto draw = [&](const std::string &inside) {
        Stage one;
        one.device = s.device;
        scene::Files package{{L"scene.xml", Bytes(Scene(assets + "<fill color=\"#000000\"/><layer source=\"her\" x=\"10\" y=\"10\">" + inside + "</layer>", 180, 110))}};
        package.insert(package.end(), pictures.begin(), pictures.end());
        return one.Open(package, 180, 110) ? one.Draw(1.3) : Picture{};
    };
    std::vector<std::string> kinds{"source=\"paint\""};
    for (const std::wstring &type : sg::EffectTypes()) kinds.push_back("type=\"" + ToUtf8(type) + "\"" + (type == L"grade" ? " brightness=\"0.3\" contrast=\"1.4\"" : type == L"bend" ? " strength=\"1\"" : ""));
    for (const std::string &kind : kinds) {
        for (const std::string &mask : {std::string(), std::string(" mask=\"half\"")}) {
            const std::string e = "<effect id=\"e\" " + kind + mask;
            // An effect that changes nothing here, so that the layer has a picture of its own with the same room round it.
            const std::string still = "<effect id=\"e\" " + kind + mask + " mix=\"0\"/><wave property=\"e.mix\" amplitude=\"0\" period=\"1\"/>";
            const Picture without = draw(still), whole = draw(e + "/>"), said = draw(e + " mix=\"1\"/>"), part = draw(e + " mix=\"0.3\"/>");
            if (without.bgra.empty() || whole.bgra.empty() || said.bgra.empty() || part.bgra.empty()) { CHECK(false); continue; }
            CHECK(whole.bgra == said.bgra);
            int worst = 0;
            for (size_t i = 0; i < part.bgra.size(); ++i)
                if (i % 4 != 3) worst = std::max(worst, (int)std::lround(std::abs(part.bgra[i] - (without.bgra[i] * .7 + whole.bgra[i] * .3))));
            std::printf("    %s%s: %d, the effect changes %d\n", kind.c_str(), mask.c_str(), worst, Furthest(without, whole));
            CHECK(worst <= 2);
            CHECK(Furthest(draw(e + " mix=\"0\"/>"), draw("")) == 0);
        }
    }
}

// What pushes the picture keeps it at the sides of the stage, where there is nothing beyond it to push into view.
TEST(SceneEffectsLeaveNoGapWhereThePictureEnds) {
    ComPtr<ID3D11Device> device = Warp();
    const int w = 160, h = 90;
    // Brighter from left to right and from top to bottom, so that pixels drawn out into streaks are alike.
    const auto ramp = Painted(device.Get(), w, h, [](uint32_t x, uint32_t y) { return 0xFF000000u | (255u << 16) | ((60 + y * 2) << 8) | (60 + x); });
    const auto draw = [&](const std::string &place, const std::string &effect, double time) {
        Stage s;
        s.device = device;
        const std::string xml = Scene("<assets><image id=\"p\" file=\"p.tex\" exact=\"true\"/></assets><fill color=\"#000000\"/><layer source=\"p\" " + place + ">" + effect + "</layer>", w, h);
        CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"p.tex", ramp}}, w, h));
        return s.Draw(time);
    };
    const std::string whole = "x=\"0\" y=\"0\" width=\"160\" height=\"90\"";
    for (const char *effect : {"<effect type=\"bend\" strength=\"1\" period=\"4\" root=\"bottom\" waves=\"0\"/>", "<effect type=\"bend\" strength=\"1\" period=\"4\" root=\"left\" waves=\"0\"/>",
                               "<effect type=\"wave\" amplitude=\"0.08\" length=\"0.9\" period=\"4\"/>", "<effect type=\"flow\" amount=\"0.1\"/>", "<effect type=\"rings\" amplitude=\"0.06\"/>",
                               "<effect type=\"jitter\" amount=\"0.08\"/>", "<effect type=\"haze\" amount=\"0.05\"/>", "<effect type=\"water\" horizon=\"-0.2 -0.2\" strength=\"1\" glints=\"0\"/>"})
        for (const std::string &place : {std::string("full=\"true\""), whole}) {
            bool moved = false;
            for (const double time : {1.0, 3.0}) {
                const Picture p = draw(place, effect, time);
                if (p.width != w) { CHECK(false); continue; }
                int gaps = 0, streaks = 0;
                for (int y = 0; y < h; ++y) {
                    gaps += (p.At(0, y)[2] < 245) + (p.At(w - 1, y)[2] < 245);
                    streaks += (p.At(6, y)[0] - p.At(1, y)[0] < 2) + (p.At(w - 2, y)[0] - p.At(w - 7, y)[0] < 2);
                }
                for (int x = 0; x < w; ++x) {
                    gaps += (p.At(x, 0)[2] < 245) + (p.At(x, h - 1)[2] < 245);
                    streaks += (p.At(x, 6)[1] - p.At(x, 1)[1] < 4) + (p.At(x, h - 2)[1] - p.At(x, h - 7)[1] < 4);
                }
                // The effect of `water` on the tones is not a push.
                if (std::string(effect).find("water") != std::string::npos) streaks = 0;
                if (gaps || streaks) std::printf("    %s %s at %.0f: %d gaps, %d streaks\n", effect, place.c_str(), time, gaps, streaks);
                CHECK(gaps == 0 && streaks == 0);
                for (int y = 20; y < 70; ++y) moved = moved || std::abs(p.At(80, y)[0] - 140) > 2 || std::abs(p.At(80, y)[1] - (60 + y * 2)) > 2;
            }
            CHECK(moved);
        }
    // One that is not at an edge of the stage moves whole, its sides too; one that goes on past it moves in by that.
    const std::string wind = "<effect type=\"bend\" strength=\"1\" period=\"4\" root=\"bottom\" waves=\"0\"/>";
    const Picture apart = draw("x=\"20\" y=\"10\" width=\"120\" height=\"70\"", wind, 1);
    CHECK(apart.width == w && Near(apart.At(22, 12), 0, 0, 0) && apart.At(144, 12)[2] > 245);
    const Picture past = draw("x=\"-20\" y=\"0\" width=\"200\" height=\"90\"", wind, 1), still = draw("x=\"-20\" y=\"0\" width=\"200\" height=\"90\"", "", 1);
    CHECK(past.width == w && past.At(0, 1)[2] > 245 && still.At(0, 1)[0] - past.At(0, 1)[0] >= 6);
}

// The same in a group that has its own picture, as it has with effects of its own: a layer in it that reaches the side of
// the stage is kept there too, wherever the group puts it.
TEST(SceneEffectsInAGroupLeaveNoGapWhereThePictureEnds) {
    ComPtr<ID3D11Device> device = Warp();
    const int w = 160, h = 90;
    const auto ramp = Painted(device.Get(), w, h, [](uint32_t x, uint32_t y) { return 0xFF000000u | (255u << 16) | ((60 + y * 2) << 8) | (60 + x); });
    const auto draw = [&](const std::string &group, const std::string &place, const std::string &effect, double time) {
        Stage s;
        s.device = device;
        const std::string xml = Scene("<assets><image id=\"p\" file=\"p.tex\" exact=\"true\"/></assets><fill color=\"#000000\"/><group id=\"g\" " + group +
                                          "><effect type=\"grade\" brightness=\"0\" contrast=\"1\"/><fill color=\"#00000000\" x=\"0\" y=\"0\" width=\"160\" height=\"90\"/>"
                                          "<layer source=\"p\" " + place + ">" + effect + "</layer></group>",
                                      w, h);
        CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"p.tex", ramp}}, w, h));
        return s.Draw(time);
    };
    const auto count = [&](const Picture &p, int *gaps, int *streaks) {
        *gaps = *streaks = 0;
        for (int y = 0; y < h; ++y) {
            *gaps += (p.At(0, y)[2] < 245) + (p.At(w - 1, y)[2] < 245);
            *streaks += (p.At(6, y)[0] - p.At(1, y)[0] < 2) + (p.At(w - 2, y)[0] - p.At(w - 7, y)[0] < 2);
        }
        for (int x = 0; x < w; ++x) {
            *gaps += (p.At(x, 0)[2] < 245) + (p.At(x, h - 1)[2] < 245);
            *streaks += (p.At(x, 6)[1] - p.At(x, 1)[1] < 4) + (p.At(x, h - 2)[1] - p.At(x, h - 7)[1] < 4);
        }
    };
    // The group over the whole stage, and reaching past its top left so that the layer in it, which still covers the
    // stage exactly, has its sides inside the group's picture. A clear fill gives the group the size of the stage.
    const std::vector<std::pair<std::string, std::string>> places{{"", "x=\"0\" y=\"0\" width=\"160\" height=\"90\""},
                                                                  {"x=\"-40\" y=\"-20\" width=\"200\" height=\"110\"", "x=\"40\" y=\"20\" width=\"160\" height=\"90\""}};
    for (const char *effect : {"<effect type=\"bend\" strength=\"1\" period=\"4\" root=\"bottom\" waves=\"0\"/>", "<effect type=\"bend\" strength=\"1\" period=\"4\" root=\"left\" waves=\"0\"/>",
                               "<effect type=\"wave\" amplitude=\"0.08\" length=\"0.9\" period=\"4\"/>", "<effect type=\"rings\" amplitude=\"0.06\"/>"})
        for (const auto &[group, place] : places) {
            bool moved = false;
            for (const double time : {1.0, 3.0}) {
                const Picture p = draw(group, place, effect, time);
                if (p.width != w) { CHECK(false); continue; }
                int gaps = 0, streaks = 0;
                count(p, &gaps, &streaks);
                if (gaps || streaks) std::printf("    %s in a group %s at %.0f: %d gaps, %d streaks\n", effect, group.c_str(), time, gaps, streaks);
                CHECK(gaps == 0 && streaks == 0);
                for (int y = 20; y < 70; ++y) moved = moved || std::abs(p.At(80, y)[0] - 140) > 2 || std::abs(p.At(80, y)[1] - (60 + y * 2)) > 2;
            }
            CHECK(moved);
        }
    // One in a group that is not at an edge of the stage moves whole, its sides too.
    const Picture apart = draw("", "x=\"20\" y=\"10\" width=\"120\" height=\"70\"", "<effect type=\"bend\" strength=\"1\" period=\"4\" root=\"bottom\" waves=\"0\"/>", 1);
    CHECK(apart.width == w && Near(apart.At(22, 12), 0, 0, 0) && apart.At(144, 12)[2] > 245);
}

// And in a group that is turned: what can be seen is turned back into the group's picture, and a layer that goes on
// past the stage, as a cut-out does, moves in at its sides by no more than it goes on, wherever that is.
TEST(SceneEffectsInATurnedGroupLeaveNoGapWhereThePictureEnds) {
    ComPtr<ID3D11Device> device = Warp();
    const int w = 160, h = 90;
    const auto ramp = Painted(device.Get(), w, h, [](uint32_t x, uint32_t y) { return 0xFF000000u | (255u << 16) | ((60 + y * 2) << 8) | (60 + x); });
    const auto draw = [&](const std::string &turn, const std::string &effect, double time) {
        Stage s;
        s.device = device;
        // The group, and the layer filling it, go 14 pixels past the stage's sides and 12 past its top and bottom, and
        // turn about the stage's middle, so that the layer still covers the stage.
        const std::string xml = Scene("<assets><image id=\"p\" file=\"p.tex\" exact=\"true\"/></assets><fill color=\"#000000\"/><group id=\"g\" x=\"-14\" y=\"-12\" width=\"188\" height=\"114\" " + turn +
                                          "><effect type=\"grade\" brightness=\"0\" contrast=\"1\"/><layer source=\"p\" x=\"0\" y=\"0\" width=\"188\" height=\"114\">" + effect + "</layer></group>",
                                      w, h);
        CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"p.tex", ramp}}, w, h));
        return s.Draw(time);
    };
    // Pixels of the stage's border that the layer leaves uncovered, even a little.
    const auto gaps = [&](const Picture &p) {
        int n = 0;
        for (int y = 0; y < h; ++y) n += (p.At(0, y)[2] < 245) + (p.At(w - 1, y)[2] < 245);
        for (int x = 0; x < w; ++x) n += (p.At(x, 0)[2] < 245) + (p.At(x, h - 1)[2] < 245);
        return n;
    };
    // Pushed by more than the layer goes on past the stage, the sides would come into view if the layer swayed whole.
    for (const char *turn : {"rotation=\"0\"", "rotation=\"3\"", "rotation=\"-3\"", "rotation=\"6\"", "rotation=\"180\""}) {
        const Picture still = draw(turn, "", 1);
        CHECK(still.width == w && gaps(still) == 0);
        for (const char *effect : {"<effect type=\"bend\" strength=\"1\" period=\"4\" root=\"bottom\" waves=\"0\"/>", "<effect type=\"bend\" strength=\"0.5\" period=\"4\" root=\"left\" waves=\"0\"/>",
                                   "<effect type=\"wave\" amplitude=\"0.08\" length=\"0.9\" period=\"4\"/>", "<effect type=\"rings\" amplitude=\"0.06\"/>", "<effect type=\"jitter\" amount=\"0.08\"/>"}) {
            bool moved = false;
            for (const double time : {1.0, 3.0}) {
                const Picture p = draw(turn, effect, time);
                if (p.width != w) { CHECK(false); continue; }
                const int n = gaps(p);
                if (n) std::printf("    %s in a group turned %s at %.0f: %d gaps\n", effect, turn, time, n);
                CHECK(n == 0);
                for (int y = 20; y < 70; ++y)
                    for (int c = 0; c < 2; ++c) moved = moved || std::abs(p.At(80, y)[c] - still.At(80, y)[c]) > 2;
            }
            CHECK(moved);
        }
    }
}

// A picture none of which reaches an end is moved as if there were none.
TEST(SceneEffectsMoveWhatReachesNoEdgeAsBefore) {
    ComPtr<ID3D11Device> device = Warp();
    const auto figure = Figure(device.Get());
    for (const char *effect : {"<effect type=\"bend\" strength=\"0.5\" root=\"bottom\"/>", "<effect type=\"wave\"/>", "<effect type=\"flow\"/>", "<effect type=\"haze\"/>"}) {
        const auto draw = [&](int round) {
            Stage s;
            s.device = device;
            const std::string xml = Scene("<assets><image id=\"p\" file=\"p.tex\" exact=\"true\"/></assets><fill color=\"#000000\"/><layer source=\"p\" x=\"" + std::to_string(round) + "\" y=\"" + std::to_string(round) +
                                              "\" width=\"160\" height=\"90\">" + effect + "</layer>", 160 + 2 * round, 90 + 2 * round);
            CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"p.tex", figure}}, 160 + 2 * round, 90 + 2 * round));
            return s.Draw(.7);
        };
        const Picture at = draw(0), apart = draw(30);
        if (at.width != 160 || apart.width != 220) { CHECK(false); continue; }
        int most = 0;
        for (int y = 0; y < 90; ++y)
            for (int x = 0; x < 160; ++x)
                for (int c = 0; c < 3; ++c) most = std::max(most, std::abs(at.At(x, y)[c] - apart.At(x + 30, y + 30)[c]));
        if (most) std::printf("    %s: %d\n", effect, most);
        CHECK(most == 0);
    }
}

namespace {
constexpr int kLakeWidth = 480, kLakeHeight = 270;
// Upright stripes, dark to the left and bright to the right, with a round hole in them.
std::vector<uint8_t> Lake(ID3D11Device *device) {
    return Painted(device, kLakeWidth, kLakeHeight, [](uint32_t x, uint32_t y) {
        if (std::hypot((double)x - 240, (double)y - 190) < 30) return 0u;
        const uint32_t v = (x / 12 % 2 ? 90u : 50u) + (x > 240 ? 120u : 0u);
        return 0xFF000000u | (v << 16) | (v << 8) | v;
    });
}
std::string LakeScene(const std::string &effect, const std::string &over = "") {
    return Scene("<assets><image id=\"lake\" file=\"lake.tex\" exact=\"true\"/><image id=\"her\" file=\"her.tex\" exact=\"true\"/><mask id=\"half\" file=\"half.tex\"/></assets>"
                 "<fill color=\"#203040\"/><layer id=\"lake\" source=\"lake\" full=\"true\">" + effect + "</layer>" + over, kLakeWidth, kLakeHeight);
}
}  // namespace

TEST(SceneWaterRipplesBelowItsHorizonInsideItsLayer) {
    ComPtr<ID3D11Device> device = Warp();
    const scene::Files pictures{{L"lake.tex", Lake(device.Get())}, {L"her.tex", Figure(device.Get())}, {L"half.tex", HalfMask(device.Get())}};
    const auto draw = [&](const std::string &attributes, double time = 5) {
        Stage s;
        s.device = device;
        scene::Files package{{L"scene.xml", Bytes(LakeScene(attributes.empty() ? "" : "<effect type=\"water\" " + attributes + "/>"))}};
        package.insert(package.end(), pictures.begin(), pictures.end());
        CHECK(s.Open(package, kLakeWidth, kLakeHeight));
        return s.Draw(time);
    };
    // How many pixels of a part differ by more than `by`.
    const auto differ = [](const Picture &a, const Picture &b, int x0, int y0, int x1, int y1, int by) {
        int n = 0;
        if (a.bgra.empty() || a.bgra.size() != b.bgra.size()) return -1;
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) n += std::abs(a.At(x, y)[0] - b.At(x, y)[0]) > by;
        return n;
    };
    const Picture still = draw(""), water = draw("horizon=\"0.4 0.4\" strength=\"0.8\" glints=\"1\""), later = draw("horizon=\"0.4 0.4\" strength=\"0.8\" glints=\"1\"", 6);
    if (still.width != kLakeWidth || water.width != kLakeWidth) { CHECK(false); return; }
    const int line = kLakeHeight * 4 / 10;
    CHECK(differ(still, water, 0, 0, kLakeWidth, line, 0) == 0);
    CHECK(differ(still, water, 0, line + 30, kLakeWidth, kLakeHeight, 10) > 5000 && differ(water, later, 0, line + 30, kLakeWidth, kLakeHeight, 10) > 3000);
    // It starts softly: next to the horizon it has hardly begun.
    CHECK(differ(still, water, 0, line, kLakeWidth, line + 8, 12) == 0);
    // What shows through the hole is as it was.
    CHECK(differ(still, water, 215, 165, 265, 215, 0) >= 0 && Near(water.At(240, 190), 0x40, 0x30, 0x20, 0) && Near(water.At(225, 180), 0x40, 0x30, 0x20, 0));
    // Glints are light, and come where the picture is bright.
    const Picture dull = draw("horizon=\"0.4 0.4\" strength=\"0.8\" glints=\"0\"");
    int darker = 0, left = 0, right = 0;
    for (int y = line; y < kLakeHeight; ++y)
        for (int x = 0; x < kLakeWidth; ++x) {
            const int by = water.At(x, y)[0] - dull.At(x, y)[0];
            darker += by < -1;
            (x < 200 ? left : right) += by > 12;
        }
    std::printf("    glints: %d to the left, %d to the right\n", left, right);
    CHECK(darker == 0 && right > 200 && left * 10 < right);
    // A mask, a horizon that is tilted, one below the layer and one above it.
    const Picture half = draw("horizon=\"0.4 0.4\" strength=\"0.8\" mask=\"half\"");
    CHECK(differ(still, half, 260, 0, kLakeWidth, kLakeHeight, 0) == 0 && differ(still, half, 0, line + 30, 220, kLakeHeight, 10) > 1500);
    const Picture tilted = draw("horizon=\"0.2 0.9\" strength=\"0.8\"");
    CHECK(differ(still, tilted, 360, 0, kLakeWidth, kLakeHeight * 7 / 10, 0) == 0 && differ(still, tilted, 0, kLakeHeight / 2, 120, kLakeHeight, 10) > 1000);
    CHECK(differ(still, draw("horizon=\"1.5 1.5\""), 0, 0, kLakeWidth, kLakeHeight, 0) == 0);
    CHECK(differ(still, draw("horizon=\"-1 -1\" strength=\"0.8\""), 0, 0, kLakeWidth, 60, 10) > 500);
    // After days it ripples as finely as at first.
    const Picture days = draw("horizon=\"0.4 0.4\" strength=\"0.8\"", 700000), next = draw("horizon=\"0.4 0.4\" strength=\"0.8\"", 700000 + 1 / 30.0);
    const int steps = differ(days, next, 0, line, kLakeWidth, kLakeHeight, 2);
    CHECK(steps > 500 && differ(days, next, 0, line, kLakeWidth, kLakeHeight, 60) < steps / 20);
}

// A component between the water and who stands in front of it.
TEST(SceneWaterInPiecesIsTheSceneAgain) {
    Stage s;
    const std::string her = "<layer id=\"her\" source=\"her\" full=\"true\"/>";
    scene::Files package{{L"scene.xml", Bytes(LakeScene("<effect type=\"water\" horizon=\"0.2 0.3\" strength=\"0.9\" glints=\"1\"/>", her))},
                         {L"lake.tex", Lake(s.device.Get())}, {L"her.tex", Figure(s.device.Get())}, {L"half.tex", HalfMask(s.device.Get())}};
    if (!s.Open(package, kLakeWidth, kLakeHeight)) { CHECK(false); return; }
    const Picture whole = s.Draw(5);
    for (const std::vector<std::wstring> &cuts : {std::vector<std::wstring>{L"lake", L"her"}, {L"lake"}, {L"her"}}) {
        const std::vector<Picture> parts = s.Pieces(5, cuts, 2);
        const int off = Furthest(whole, Laid(parts));
        std::printf("    %d", off);
        CHECK(off <= 1);
        // The water covers what is under it as its layer does, glints and all, and nothing shines out of the hole.
        if (cuts[0] != L"lake" || parts.size() < 2) continue;
        const auto cover = [&](int x, int y) { return (int)parts[1].bgra[((size_t)y * kLakeWidth + x) * 4 + 3]; };
        CHECK(cover(400, 240) == 255 && cover(20, 10) == 255);
        if (cuts.size() == 2) CHECK(cover(240, 190) == 0 && Near(parts[1].At(240, 190), 0, 0, 0, 0));
    }
    std::printf("\n");
}
