// Highlights in scenes: what a node's `hdr` says, how far a scene's light goes (scenegraph::Brightest), the format a
// scene with highlights is written as, the renderer drawing such a scene in half floats while every other one stays
// in eight bits, and its light brought within what a display shows -- by scene.exe for an output of eight bits, by
// the overlay for each display, and for a still of one.
#include "check.h"
#include <d3d11.h>
#include <objbase.h>
#include <DirectXPackedVector.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <fstream>
#include "animelogon/bitmap.h"
#include "animelogon/image.h"
#include "animelogon/scenegraph.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "displaylight.h"
#include "offscreen.h"
#include "renderer.h"
#include "sdrlight.h"
#include "texencode.h"
using namespace animelogon;
using Microsoft::WRL::ComPtr;
namespace sg = animelogon::scenegraph;
namespace {
std::string Scene(const std::string &body, const std::string &format = "3") {
    return "<scene format=\"" + format + "\" name=\"t\" width=\"100\" height=\"50\">" + body + "</scene>";
}
bool Read(const std::string &text, sg::Document *d, std::wstring *why = nullptr, bool *newer = nullptr) {
    std::wstring w;
    const bool ok = sg::Parse(text, sg::Mode::Package, d, &w, newer);
    if (why) *why = w;
    return ok;
}
// The format="..." a text says.
std::string FormatIn(const std::string &text) {
    const size_t at = text.find("format=\"");
    return at == std::string::npos ? "" : text.substr(at + 8, text.find('"', at + 8) - at - 8);
}
std::vector<uint8_t> Bytes(const std::string &s) { return {s.begin(), s.end()}; }
ComPtr<ID3D11Device> Warp() {
    ComPtr<ID3D11Device> device;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr,
                      nullptr);
    return device;
}
// A w x h picture of one colour (0xAARRGGBB), as an exact texture file.
std::vector<uint8_t> Solid(ID3D11Device *device, uint32_t w, uint32_t h, uint32_t argb) {
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    for (size_t i = 0; i < bgra.size(); i += 4) {
        bgra[i] = argb & 255; bgra[i + 1] = (argb >> 8) & 255; bgra[i + 2] = (argb >> 16) & 255; bgra[i + 3] = argb >> 24;
    }
    std::vector<uint8_t> out;
    std::wstring why;
    scene::EncodeTexture(device, bgra.data(), w, h, (size_t)w * 4, scene::TextureKind::Exact, &out, &why);
    return out;
}
// A scene drawn on WARP into an output of eight bits or of half floats, read back as R G B A floats (bytes over 255).
struct Drawn {
    ComPtr<ID3D11Device> device = Warp();
    scene::Renderer renderer;
    int width = 0, height = 0;
    std::wstring why;
    bool Open(const scene::Files &package, int w, int h) {
        scene::Files library;
        if (!device || !scene::Import(device.Get(), package, &library, &why) || !renderer.Open(device.Get(), library, w, h, 0, &why)) {
            std::wprintf(L"    %s\n", why.c_str());
            return false;
        }
        width = w; height = h;
        return true;
    }
    std::vector<float> Draw(DXGI_FORMAT format, double time = 0) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width; d.Height = height; d.MipLevels = d.ArraySize = 1; d.Format = format; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> output, staging;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &output))) return {};
        d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return {};
        scene::Inputs in;
        in.data.time = time;
        float ms = 0;
        if (!renderer.Draw(in, nullptr, output.Get(), 1, &ms, &why)) { std::wprintf(L"    %s\n", why.c_str()); return {}; }
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        context->CopyResource(staging.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return {};
        std::vector<float> rgba((size_t)width * height * 4);
        for (int y = 0; y < height; ++y) {
            const uint8_t *row = (const uint8_t *)m.pData + (size_t)y * m.RowPitch;
            for (int x = 0; x < width; ++x) {
                float *to = &rgba[((size_t)y * width + x) * 4];
                if (format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                    for (int c = 0; c < 4; ++c) to[c] = scene::SdrLight::Half(reinterpret_cast<const uint16_t *>(row)[x * 4 + c]);
                } else {
                    const uint8_t *p = row + x * 4;
                    to[0] = p[2] / 255.f; to[1] = p[1] / 255.f; to[2] = p[0] / 255.f; to[3] = p[3] / 255.f;
                }
            }
        }
        context->Unmap(staging.Get(), 0);
        return rgba;
    }
    static float At(const std::vector<float> &rgba, int width, int x, int y, int c) { return rgba[((size_t)y * width + x) * 4 + c]; }
    // The scene in pieces beginning at the nodes `cuts` (scenepieces.h): the frame, then each piece, R G B A each.
    std::vector<std::vector<float>> Pieces(DXGI_FORMAT format, const std::vector<std::wstring> &cuts) {
        const scene::PieceLayout layout(width, height, cuts.size());
        D3D11_TEXTURE2D_DESC d{};
        d.Width = (UINT)layout.TextureWidth(); d.Height = (UINT)layout.TextureHeight(); d.MipLevels = d.ArraySize = 1;
        d.Format = format; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> output, staging;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &output))) return {};
        d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return {};
        scene::Inputs in;
        in.pieces = cuts;
        float ms = 0;
        scene::PiecesDrawn drawn;
        if (!renderer.Draw(in, nullptr, output.Get(), 1, &ms, &why, false, cuts.size(), &drawn)) { std::wprintf(L"    %s\n", why.c_str()); return {}; }
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        context->CopyResource(staging.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return {};
        std::vector<std::vector<float>> out;
        for (size_t i = 0; i <= drawn.count; ++i) {
            const POINT at = layout.At(i);
            const RECT whole{0, 0, width, height}, &r = i ? drawn.reach[i - 1] : whole;
            std::vector<float> rgba((size_t)width * height * 4, 0.0f);
            for (int y = r.top; y < r.bottom; ++y) {
                const uint8_t *row = (const uint8_t *)m.pData + (size_t)(at.y + y) * m.RowPitch;
                for (int x = r.left; x < r.right; ++x) {
                    float *to = &rgba[((size_t)y * width + x) * 4];
                    if (format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                        for (int c = 0; c < 4; ++c) to[c] = scene::SdrLight::Half(reinterpret_cast<const uint16_t *>(row)[(at.x + x) * 4 + c]);
                    } else {
                        const uint8_t *p = row + (at.x + x) * 4;
                        to[0] = p[2] / 255.f; to[1] = p[1] / 255.f; to[2] = p[0] / 255.f; to[3] = p[3] / 255.f;
                    }
                }
            }
            out.push_back(std::move(rgba));
        }
        context->Unmap(staging.Get(), 0);
        return out;
    }
};
// What the overlay and scene.exe make of a value of a scene whose light goes `brightest` times SDR white, on an SDR
// display: displaylight.h's own sums.
float OnSdr(float v, float brightest) {
    const float white = displaylight::kSdrReferenceNits;
    const float nits[3] = {displaylight::SrgbToLinear(v) * white, displaylight::SrgbToLinear(v) * white, displaylight::SrgbToLinear(v) * white};
    float out[3];
    displaylight::FromNitsTo(nits, brightest * white, displaylight::SdrTarget(), out);
    return out[0];
}
}  // namespace

TEST(SceneHdrIsReadCheckedAndWrittenAsFormat4) {
    sg::Document d;
    std::wstring why;
    // Without it, nothing changes: format 3, and light no further than SDR white.
    CHECK(Read(Scene("<fill color=\"#808080\"/>"), &d));
    CHECK(sg::Brightest(d) == 1 && !sg::SaysHdr(d.xml) && FormatIn(sg::Write(d)) == "3");
    CHECK(Read(Scene("<fill color=\"#808080\"/>", "2"), &d) && FormatIn(sg::Write(d)) == "3");
    // A layer four times as bright: format 4, read again as it was.
    CHECK(Read(Scene("<fill color=\"#000000\"/><fill id=\"sun\" color=\"#FFFFFF\" hdr=\"4\"/>"), &d, &why));
    CHECK(sg::Brightest(d) == 4 && sg::SaysHdr(d.xml));
    const std::string written = sg::Write(d);
    CHECK(FormatIn(written) == "4" && sg::FormatOf(written) == 4);
    sg::Document again;
    CHECK(Read(written, &again) && sg::Brightest(again) == 4 && sg::Write(again) == written);
    // hdr="1" says nothing past white, but an AnimeLogon that does not know the word would refuse it: format 4 all the same.
    CHECK(Read(Scene("<fill color=\"#FFFFFF\" hdr=\"1\"/>"), &d) && sg::Brightest(d) == 1 && FormatIn(sg::Write(d)) == "4");
    // A text changed after it was read is written as what it says now.
    CHECK(Read(Scene("<fill color=\"#FFFFFF\" hdr=\"2\"/>", "4"), &d));
    for (auto &[k, v] : d.xml.children[0].attributes) if (k == L"hdr") k = L"opacity", v = L"1";
    CHECK(FormatIn(sg::Write(d)) == "3");
    // Its range: 1 to 20, a number or a setting.
    for (const char *refused : {"0.5", "0", "21", "-2", "bright", "", "1 2"}) {
        CHECK(!Read(Scene(std::string("<fill color=\"#FFFFFF\" hdr=\"") + refused + "\"/>"), &d, &why));
        if (Read(Scene(std::string("<fill color=\"#FFFFFF\" hdr=\"") + refused + "\"/>"), &d, &why)) std::printf("  hdr=\"%s\" was taken\n", refused);
    }
    CHECK(Read(Scene("<fill color=\"#FFFFFF\" hdr=\"20\"/>"), &d) && sg::Brightest(d) == 20);
    // A newer format than 4 needs a newer AnimeLogon; 4 itself is read.
    bool newer = false;
    CHECK(!Read(Scene("<fill/>", "5"), &d, &why, &newer) && newer);
    CHECK(Read(Scene("<fill/>", "4"), &d, &why, &newer) && !newer && FormatIn(sg::Write(d)) == "3");
}

TEST(SceneBrightestTakesSettingsMotionsAndGroups) {
    sg::Document d;
    std::wstring why;
    // A group's brightness multiplies its children's.
    CHECK(Read(Scene("<group hdr=\"2\"><fill hdr=\"3\"/></group><fill hdr=\"1.5\"/>"), &d, &why));
    CHECK(std::abs(sg::Brightest(d) - 6) < 1e-9);
    // Never past 20 in all.
    CHECK(Read(Scene("<group hdr=\"8\"><fill hdr=\"8\"/></group>"), &d) && sg::Brightest(d) == 20);
    // As far as its keys, a drive or a wave take it.
    CHECK(Read(Scene("<fill hdr=\"2\"><keys property=\"hdr\" duration=\"2\"><key at=\"0\" value=\"1\"/><key at=\"1\" value=\"5\"/></keys></fill>"), &d, &why));
    CHECK(sg::Brightest(d) == 5);
    CHECK(Read(Scene("<fill><drive property=\"hdr\" by=\"wake\" from=\"1\" to=\"3\"/><wave property=\"hdr\" amplitude=\"0.5\" period=\"2\"/></fill>"), &d, &why));
    CHECK(std::abs(sg::Brightest(d) - 3.5) < 1e-9);
    // A setting: as the user has it, or its default.
    const std::string set = "<settings><number id=\"glow\" label=\"Glow\" min=\"1\" max=\"10\" step=\"1\" default=\"3\"/></settings><fill hdr=\"$glow\"/>";
    CHECK(Read(Scene(set), &d, &why));
    CHECK(sg::Brightest(d) == 3 && sg::Brightest(d, {{L"glow", L"7"}}) == 7);
    // What evaluates a frame keeps it within 1..20.
    CHECK(Read(Scene("<fill id=\"f\" hdr=\"2\"><wave property=\"hdr\" amplitude=\"30\" period=\"4\"/></fill>"), &d, &why));
    for (double t : {0.0, 1.0, 3.0}) {
        sg::Inputs in;
        in.time = t;
        const sg::Frame f = sg::Evaluate(d, {}, in);
        const float v = f.nodes.at(0).values.at(L"hdr")[0];
        CHECK(v >= 1 && v <= 20);
    }
}

TEST(SceneWithoutHighlightsIsDrawnAsEverInEightBits) {
    // A scene without highlights draws into eight bits as it always has, and into half floats the very same values: the
    // overlay is given its frames in eight bits all the same (Options::light), and nothing about it changes.
    Drawn s;
    const std::string xml = Scene(
        "<assets><image id=\"blue\" file=\"blue.tex\" exact=\"true\"/></assets><fill color=\"#C04020\"/>"
        "<layer source=\"blue\" x=\"10\" y=\"10\" opacity=\"0.6\"/><layer source=\"blue\" x=\"40\" y=\"10\" blend=\"add\"/>"
        "<layer source=\"blue\" x=\"70\" y=\"10\" blend=\"screen\"><effect type=\"glow\" radius=\"0.3\" threshold=\"0\"/></layer>"
        "<fill x=\"0\" y=\"30\" width=\"100\" height=\"20\" colors=\"#000000 0%, #FFFFFF 100%\" gradient=\"horizontal\"/>");
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}, {L"blue.tex", Solid(s.device.Get(), 10, 10, 0xFF3060F0)}}, 100, 50));
    const auto eight = s.Draw(DXGI_FORMAT_B8G8R8A8_UNORM), half = s.Draw(DXGI_FORMAT_R16G16B16A16_FLOAT);
    CHECK(!eight.empty() && eight.size() == half.size());
    int apart = 0;
    for (size_t i = 0; i < eight.size() && i < half.size(); ++i) apart = std::max(apart, (int)std::lround(std::abs(eight[i] - half[i]) * 255));
    CHECK(apart == 0);
}

TEST(SceneHighlightsGoPastWhiteInHalfFloatsAndWithinItInEightBits) {
    // Black, a grey layer and a white one four times as bright, with a group twice as bright holding a grey one.
    Drawn s;
    const std::string xml = Scene(
        "<fill color=\"#000000\"/>"
        "<fill x=\"0\" y=\"0\" width=\"30\" height=\"50\" color=\"#808080\"/>"
        "<fill x=\"30\" y=\"0\" width=\"30\" height=\"50\" color=\"#FFFFFF\" hdr=\"4\"/>"
        "<group x=\"60\" y=\"0\" hdr=\"2\"><fill x=\"0\" y=\"0\" width=\"40\" height=\"50\" color=\"#808080\"/></group>");
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}}, 100, 50));
    const auto half = s.Draw(DXGI_FORMAT_R16G16B16A16_FLOAT), eight = s.Draw(DXGI_FORMAT_B8G8R8A8_UNORM);
    if (half.empty() || eight.empty()) { CHECK(false); return; }
    const auto at = [&](const std::vector<float> &p, int x) { return Drawn::At(p, 100, x, 25, 0); };
    const float grey = 128 / 255.f;
    // In half floats: the grey as it is, the white at four times its light, the group's grey at twice.
    CHECK(std::abs(at(half, 15) - grey) < 1e-3);
    CHECK(std::abs(at(half, 45) - displaylight::LinearToSrgb(4)) < 0.01 && at(half, 45) > 1.5f);
    CHECK(std::abs(at(half, 80) - displaylight::LinearToSrgb(2 * displaylight::SrgbToLinear(grey))) < 0.01);
    std::printf("  half floats: grey %.3f, white x4 %.3f, grey x2 %.3f\n", at(half, 15), at(half, 45), at(half, 80));
    // In eight bits, brought within SDR white as BT.2390 brings the scene's brightest onto an SDR display: the white
    // reaches it, the rest as displaylight.h has it, nothing cut off.
    CHECK(std::abs(at(eight, 45) - 1) < 1.5f / 255);
    CHECK(std::abs(at(eight, 15) - OnSdr(grey, 4)) < 1.5f / 255);
    CHECK(std::abs(at(eight, 80) - OnSdr(displaylight::LinearToSrgb(2 * displaylight::SrgbToLinear(grey)), 4)) < 1.5f / 255);
    CHECK(at(eight, 80) < at(eight, 45) && at(eight, 15) < at(eight, 80));
    std::printf("  eight bits: grey %.0f, white x4 %.0f, grey x2 %.0f\n", at(eight, 15) * 255, at(eight, 45) * 255, at(eight, 80) * 255);
    // A still of a frame of half floats, brought within SDR white on the processor (a still of the moment), is the same.
    const scene::SdrLight sdr(4);
    for (int x : {15, 45, 80}) {
        uint16_t px[4];
        for (int c = 0; c < 4; ++c) px[c] = DirectX::PackedVector::XMConvertFloatToHalf(Drawn::At(half, 100, x, 25, c));
        uint8_t bgra[4];
        sdr.Row(px, bgra, 1);
        CHECK(std::abs(bgra[2] - std::lround(at(eight, x) * 255)) <= 1);
    }
}

TEST(AStillOfASceneBarelyBrighterThanWhiteKeepsItsWhite) {
    // `hdr` so little above 1 that the scene's brightest and SDR white are one value in PQ: in a still of the moment
    // white stays white and grey stays grey, where the curve between the two had no number to give.
    const auto half = [](float v) { return DirectX::PackedVector::XMConvertFloatToHalf(v); };
    const uint16_t white[4] = {half(1), half(1), half(1), half(1)}, grey[4] = {half(0.5f), half(0.5f), half(0.5f), half(1)};
    const uint16_t halfCovered[4] = {half(0.5f), half(0.5f), half(0.5f), half(0.5f)};
    for (const double brightest : {1.0000001, 1.000001, 1.00001, 1.00004, 1.0001, 1.001}) {
        const scene::SdrLight sdr(brightest);
        uint8_t bgra[4]{};
        sdr.Row(white, bgra, 1);
        if (bgra[1] < 254) std::printf("  brightest %.7f: white came out %d\n", brightest, bgra[1]);
        CHECK(bgra[0] >= 254 && bgra[1] >= 254 && bgra[2] >= 254 && bgra[3] == 255);
        sdr.Row(grey, bgra, 1);
        CHECK(std::abs(bgra[1] - 128) <= 1 && bgra[3] == 255);
        sdr.Row(halfCovered, bgra, 1);
        CHECK(std::abs(bgra[1] - 128) <= 1 && bgra[3] == 128);
    }
    // A frame comes from the sandboxed renderer, which may leave anything in it. Light that is no number, without
    // end or below nothing is no light, cover that is no number or below nothing is no cover, and no place in a
    // table is worked out from either.
    const uint16_t none[4] = {0x7E00, 0x7E00, 0x7E00, 0x7E00}, endless[4] = {0x7C00, 0x7C00, 0x7C00, 0x7C00};
    const uint16_t noneCovering[4] = {0x7E00, 0xFE00, 0x7C00, half(1)}, below[4] = {0xFC00, 0xBC00, 0x8000, 0xFC00};
    for (const double brightest : {1.0, 1.00001, 4.0, 20.0}) {
        const scene::SdrLight sdr(brightest);
        uint8_t bgra[4] = {9, 9, 9, 9};
        sdr.Row(none, bgra, 1);
        CHECK(bgra[0] == 0 && bgra[1] == 0 && bgra[2] == 0 && bgra[3] == 0);
        sdr.Row(endless, bgra, 1);
        CHECK(bgra[0] == 0 && bgra[1] == 0 && bgra[2] == 0 && bgra[3] == 255);
        sdr.Row(noneCovering, bgra, 1);
        CHECK(bgra[0] == 0 && bgra[1] == 0 && bgra[2] == 0 && bgra[3] == 255);
        sdr.Row(below, bgra, 1);
        CHECK(bgra[0] == 0 && bgra[1] == 0 && bgra[2] == 0 && bgra[3] == 0);
    }
}

TEST(SceneHighlightsGoIntoThePiecesComponentsLieBetween) {
    // A grey ground, and over the components a white layer four times as bright, half covering.
    Drawn s;
    const std::string xml = Scene(
        "<fill color=\"#808080\"/><fill id=\"sun\" x=\"50\" y=\"0\" width=\"50\" height=\"50\" color=\"#FFFFFF\" hdr=\"4\" opacity=\"0.5\"/>");
    CHECK(s.Open({{L"scene.xml", Bytes(xml)}}, 100, 50));
    const float grey = 128 / 255.f;
    // In half floats: the piece holds the white's light, half of four times white's, over half its cover.
    const auto half = s.Pieces(DXGI_FORMAT_R16G16B16A16_FLOAT, {L"sun"});
    CHECK(half.size() == 2);
    if (half.size() == 2) {
        const float *ground = &half[0][(25 * 100 + 75) * 4], *sun = &half[1][(25 * 100 + 75) * 4];
        std::printf("  half floats: ground %.3f, piece %.3f over %.3f\n", ground[0], sun[0], sun[3]);
        CHECK(std::abs(ground[0] - grey) < 1e-3 && std::abs(sun[3] - 0.5f) < 1e-3);
        CHECK(std::abs(sun[0] - 0.5f * displaylight::LinearToSrgb(4)) < 0.01);
    }
    // In eight bits each is brought within SDR white: the piece's own colour reaches white, under its cover.
    const auto eight = s.Pieces(DXGI_FORMAT_B8G8R8A8_UNORM, {L"sun"});
    CHECK(eight.size() == 2);
    if (eight.size() == 2) {
        const float *ground = &eight[0][(25 * 100 + 75) * 4], *sun = &eight[1][(25 * 100 + 75) * 4];
        std::printf("  eight bits: ground %.0f, piece %.0f over %.0f\n", ground[0] * 255, sun[0] * 255, sun[3] * 255);
        CHECK(std::abs(ground[0] - OnSdr(grey, 4)) < 1.5f / 255);
        CHECK(std::abs(sun[0] - 0.5f) < 1.5f / 255 && std::abs(sun[3] - 0.5f) < 1.5f / 255);
    }
}

TEST(SceneHighlightsAreBroughtOntoEachDisplay) {
    // The overlay's side: a frame of half floats whose white is four times SDR white, over a still.
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        wchar_t temp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, temp);
        const std::wstring still = std::wstring(temp) + L"animelogon-scenelight-" + std::to_wstring(GetCurrentProcessId()) + L".bmp";
        std::vector<uint8_t> grey(64 * 36 * 4, 0x40);
        {
            const auto bmp = bitmap::Build(64, 36, grey.data(), grey.size());
            std::ofstream(still, std::ios::binary).write((const char *)bmp.data(), (std::streamsize)bmp.size());
        }
        plan::Plan p;
        plan::Display d;
        d.rect = d.canvas = {0, 0, 64, 36};
        d.primary = true;
        d.wallpaper.source = plan::Source::Scene;
        d.wallpaper.id = L"0123456789abcdef";
        d.wallpaper.path = still;
        p.displays = {d};
        offscreen::Screen screen;
        std::wstring why;
        if (!screen.Open(p, Settings{}, RegionalFormat{}, &why)) {
            std::printf("  skipped: %ls\n", why.c_str());
        } else {
            // Left the scene's grey, right its white at four times SDR white's light.
            const float grey = 0.5f, white = displaylight::LinearToSrgb(4);
            std::vector<uint16_t> halves(64 * 36 * 4);
            for (int y = 0; y < 36; ++y)
                for (int x = 0; x < 64; ++x)
                    for (int c = 0; c < 4; ++c)
                        halves[((size_t)y * 64 + x) * 4 + c] = DirectX::PackedVector::XMConvertFloatToHalf(c == 3 ? 1.f : x < 32 ? grey : white);
            D3D11_TEXTURE2D_DESC td{};
            td.Width = 64; td.Height = 36; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            const D3D11_SUBRESOURCE_DATA data{halves.data(), 64 * 8, 0};
            ComPtr<ID3D11Texture2D> frame;
            ComPtr<ID3D11ShaderResourceView> view;
            CHECK(SUCCEEDED(screen.presenter().device()->CreateTexture2D(&td, &data, &frame)) &&
                  SUCCEEDED(screen.presenter().device()->CreateShaderResourceView(frame.Get(), nullptr, &view)));
            Presenter::Picture live;
            live.kind = Presenter::Picture::Kind::Scene;
            live.scene = view.Get();
            live.sceneW = 64; live.sceneH = 36; live.sceneFramed = true; live.sceneMix = 1; live.covered = 1;
            live.sceneLight = 4;
            screen.Show(0, live);
            // An SDR display: within its white, the white at it, the grey as BT.2390 leaves it.
            Picture sdr;
            CHECK(screen.Draw(0, 64, 36, &sdr) && sdr.bgra.size() == 64 * 36 * 4);
            if (sdr.bgra.size() == 64 * 36 * 4) {
                const int r = sdr.bgra[(18 * 64 + 48) * 4 + 2], g = sdr.bgra[(18 * 64 + 16) * 4 + 2];
                std::printf("  SDR display: white x4 %d, grey %d (%.1f)\n", r, g, OnSdr(grey, 4) * 255);
                CHECK(r >= 254);
                CHECK(std::abs(g - OnSdr(grey, 4) * 255) <= 1.5);
            }
            // An HDR display whose peak is not known: past SDR white as far as the scene goes, nothing compressed.
            std::vector<float> lit;
            CHECK(screen.DrawLit(0, 64, 36, 200.0f, &lit) && lit.size() == 64 * 36 * 4);
            if (lit.size() == 64 * 36 * 4) {
                const float right = lit[(18 * 64 + 48) * 4], left = lit[(18 * 64 + 16) * 4];
                std::printf("  HDR display at 200 nits: white x4 %.0f nits, grey %.1f nits\n", right * 80, left * 80);
                CHECK(std::abs(right * 80 - 800) < 8);
                CHECK(std::abs(left * 80 - displaylight::SrgbToLinear(grey) * 200) < 1);
            }
            // Without highlights the same frame is drawn as eight-bit ones are: cut at white.
            live.sceneLight = 0;
            screen.Show(0, live);
            Picture cut;
            CHECK(screen.Draw(0, 64, 36, &cut) && cut.bgra.size() == 64 * 36 * 4);
            if (cut.bgra.size() == 64 * 36 * 4) CHECK(cut.bgra[(18 * 64 + 48) * 4 + 2] == 255 && std::abs(cut.bgra[(18 * 64 + 16) * 4 + 2] - 127.5) < 1);
            // A scene whose `hdr` is so little above 1 that its brightest and the display's white are one value in PQ:
            // what is at white or past it is white on an SDR display, where the curve had no number to give, and the
            // grey is as it was.
            live.sceneLight = 1.00001f;
            screen.Show(0, live);
            Picture barely;
            CHECK(screen.Draw(0, 64, 36, &barely) && barely.bgra.size() == 64 * 36 * 4);
            if (barely.bgra.size() == 64 * 36 * 4) {
                const int r = barely.bgra[(18 * 64 + 48) * 4 + 2], g = barely.bgra[(18 * 64 + 16) * 4 + 2];
                std::printf("  SDR display, hdr 1.00001: white %d, grey %d\n", r, g);
                CHECK(r >= 254 && std::abs(g - 127.5) < 1.5);
            }
            // A frame that holds what is no number and what is without end, in its light and in its cover -- the
            // renderer is sandboxed, and half floats can hold either -- leaves nothing of the kind in an HDR display's
            // picture, where it would stay and spread through what is blended or blurred over it.
            const uint16_t one = DirectX::PackedVector::XMConvertFloatToHalf(1.f);
            const uint16_t odd[4][4] = {{0x7E00, 0x7E00, 0x7E00, 0x7E00},   // no number at all
                                        {0x7C00, 0x7C00, 0x7C00, one},      // light without end, covering
                                        {0x7C00, one, 0xFC00, 0x7C00},      // cover without end
                                        {one, 0xFE00, one, 0xFE00}};        // cover that is no number
            for (int y = 0; y < 36; ++y)
                for (int x = 0; x < 64; ++x) std::memcpy(&halves[((size_t)y * 64 + x) * 4], odd[(x / 4 + y / 4) % 4], sizeof(odd[0]));
            ComPtr<ID3D11Texture2D> oddFrame;
            ComPtr<ID3D11ShaderResourceView> oddView;
            CHECK(SUCCEEDED(screen.presenter().device()->CreateTexture2D(&td, &data, &oddFrame)) &&
                  SUCCEEDED(screen.presenter().device()->CreateShaderResourceView(oddFrame.Get(), nullptr, &oddView)));
            live.scene = oddView.Get();
            live.sceneLight = 4;
            screen.Show(0, live);
            std::vector<float> litOdd;
            CHECK(screen.DrawLit(0, 64, 36, 200.0f, &litOdd) && litOdd.size() == 64 * 36 * 4);
            size_t noNumber = 0;
            for (const float v : litOdd) noNumber += !std::isfinite(v);
            if (noNumber) std::printf("  HDR display: %zu of %zu values of the picture are no number or without end\n", noNumber, litOdd.size());
            CHECK(noNumber == 0);
        }
        DeleteFileW(still.c_str());
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(SceneHighlightsAreBroughtWithinADisplaysPeak) {
    // On an HDR display whose peak is known the overlay brings the scene's light within it as it brings an HDR video's
    // (video.hlsl SceneLight, FromNitsTo): SDR white stays where it is, the brightest reaches the peak, never past it.
    const displaylight::Target to{236, 400};
    const float brightest = 4, source = brightest * to.white;
    float previous = 0;
    for (float v = 0.0f; v <= displaylight::LinearToSrgb(brightest) + 1e-4f; v += 0.01f) {
        const float l = displaylight::SrgbToLinear(v) * to.white, nits[3] = {l, l, l};
        float out[3];
        displaylight::FromNitsTo(nits, source, to, out);
        const float shown = displaylight::SrgbToLinear(out[0]) * to.white;
        CHECK(shown <= to.peak + 0.5f && shown + 1e-3f >= previous);
        previous = shown;
    }
    CHECK(std::abs(previous - to.peak) < 1);
    // Low light is as it was.
    const float dim[3] = {50, 50, 50};
    float out[3];
    displaylight::FromNitsTo(dim, source, to, out);
    CHECK(std::abs(displaylight::SrgbToLinear(out[0]) * to.white - 50) < 0.5);
}

TEST(SceneHighlightsComeFromTheSandboxInHalfFloats) {
    // scene.exe draws a scene with highlights into the half floats the overlay asks for (Options::light), and a still of
    // it comes back within SDR white; without asking, the frame is eight bits, already within white.
    ComPtr<ID3D11Device> device;
    std::wstring why;
    if (!scene::Device(&device, &why)) {
        std::printf("  skipped: no hardware adapter for sandbox scene textures\n");
        return;
    }
    const std::string xml = Scene("<fill color=\"#808080\"/><fill x=\"50\" y=\"0\" width=\"50\" height=\"50\" color=\"#FFFFFF\" hdr=\"4\"/>");
    const scene::Files files{{L"scene.xml", Bytes(xml)}};
    for (const double light : {4.0, 0.0}) {
        scene::Host host;
        scene::Options options;
        options.tier = {true, 0, 1};
        options.light = light;
        CHECK(host.Start(device.Get(), files, 100, 50, options, &why));
        const ULONGLONG until = GetTickCount64() + 20000;
        while (GetTickCount64() < until && !host.Failed(&why) && !host.Ready()) { host.Poll(); Sleep(5); }
        if (!host.Ready()) { std::wprintf(L"  %s\n", why.c_str()); CHECK(false); return; }
        ComPtr<ID3D11Resource> resource;
        host.View()->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        D3D11_TEXTURE2D_DESC d{};
        if (SUCCEEDED(resource.As(&texture))) texture->GetDesc(&d);
        CHECK(d.Format == (light > 0 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM));
        // The still: the white at SDR white, the grey as BT.2390 leaves it, either way.
        const std::vector<uint8_t> bmp = host.Bitmap(&why);
        CHECK(bmp.size() == bitmap::kHeaderBytes + 100 * 50 * 4);
        if (bmp.size() != bitmap::kHeaderBytes + 100 * 50 * 4) return;
        // Bottom-up rows; the middle row either way.
        const uint8_t *row = bmp.data() + bitmap::kHeaderBytes + (size_t)25 * 100 * 4;
        const int grey = row[20 * 4 + 2], white = row[75 * 4 + 2];
        std::printf("  %s: grey %d (%.1f), white x4 %d\n", light > 0 ? "half floats" : "eight bits", grey, OnSdr(128 / 255.f, 4) * 255, white);
        CHECK(white >= 254 && std::abs(grey - OnSdr(128 / 255.f, 4) * 255) <= 1.5);
    }
}
