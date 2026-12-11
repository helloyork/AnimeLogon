// The effect browser's moving thumbnails (app/src/effectthumbs.h): the picture made smaller, the frames encoded,
// and the frames drawn by the sandboxed renderer where the machine has a graphics card.
#include "check.h"
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <memory>
#include <string>
#include "animelogon/scenehost.h"
#include "effectthumbs.h"
using namespace animelogon;
using namespace app::effectthumbs;
using Microsoft::WRL::ComPtr;
namespace sd = animelogon::scenedraft;
namespace {

// Whether this machine can run scene.exe: a display adapter that is no software one.
bool HasCard() {
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter1> adapter1;
    DXGI_ADAPTER_DESC1 d{};
    if (scene::Device(&device, nullptr) && SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&adapter1)) &&
        SUCCEEDED(adapter1->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && !(d.VendorId == 0x1414 && d.DeviceId == 0x8c))
        return true;
    std::printf("  skipped: no hardware adapter for the sandboxed renderer\n");
    return false;
}

// Stripes across, `w` x `h`, opaque; with `clear`, the right half transparent black.
sd::PixelsRef Stripes(int w, int h, bool clear = false) {
    auto p = std::make_shared<sd::Pixels>();
    p->width = w;
    p->height = h;
    p->bytes.resize((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t *at = &p->bytes[((size_t)y * w + x) * 4];
            const bool light = (y / 8) % 2 == 0, gone = clear && x >= w / 2;
            at[0] = gone ? 0 : light ? 240 : 20;
            at[1] = gone ? 0 : light ? 200 : 40;
            at[2] = gone ? 0 : 60;
            at[3] = gone ? 0 : 255;
        }
    return p;
}

std::string Scene(const std::string &body) {
    return "<scene format=\"3\" name=\"thumb\" width=\"160\" height=\"100\"><assets><image id=\"picture\" file=\"pictures/picture.png\"/></assets>" + body + "</scene>";
}

// What the maker has made, once it has made `count`.
std::vector<Made> Wait(Maker &maker, size_t count) {
    std::vector<Made> all;
    for (const ULONGLONG end = GetTickCount64() + 60000; all.size() < count && GetTickCount64() < end; Sleep(5))
        for (Made &m : maker.Take()) all.push_back(std::move(m));
    return all;
}

}  // namespace

TEST(EffectThumbnailKeysAreShortWordsOfTheirOwn) {
    CHECK(ValidKey(L"fx-bend-3a9f"));
    CHECK(!ValidKey(L""));
    CHECK(!ValidKey(L"../pixels/x"));
    CHECK(!ValidKey(L"a b"));
    CHECK(!ValidKey(std::wstring(81, L'a')));
}

TEST(EffectThumbnailPicturesAreMadeSmallerWithoutDarkEdges) {
    const sd::PixelsRef big = Stripes(400, 200, true);
    const sd::PixelsRef shrunk = Smaller(big, 100);
    CHECK(shrunk->width == 100 && shrunk->height == 50 && shrunk->bytes.size() == 100u * 50 * 4);
    // Where it was half clear and half not, the colour is the opaque half's, only half as opaque.
    auto at = [&](int x, int y) { return &shrunk->bytes[((size_t)y * shrunk->width + x) * 4]; };
    CHECK(at(10, 0)[3] == 255 && at(80, 0)[3] == 0);
    CHECK(at(10, 0)[0] == 240 && at(10, 0)[1] == 200);
    // No larger than asked: the same pixels.
    CHECK(Smaller(big, 400) == big && Smaller(big, 4000) == big);
    // A mask stays a mask.
    auto mask = std::make_shared<sd::Pixels>();
    mask->format = sd::Format::Mask;
    mask->width = 64;
    mask->height = 32;
    mask->bytes.assign(64 * 32, 200);
    const sd::PixelsRef smaller = Smaller(mask, 16);
    CHECK(smaller->format == sd::Format::Mask && smaller->width == 16 && smaller->height == 8 && smaller->bytes[0] == 200);
}

TEST(EffectThumbnailFramesAreOneJpeg) {
    // WIC, as the thread that draws them has it.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const sd::PixelsRef p = Stripes(32, 96);
    const std::vector<uint8_t> jpeg = Jpeg(p->bytes.data(), 32, 96);
    CHECK(jpeg.size() > 100 && jpeg[0] == 0xFF && jpeg[1] == 0xD8);
    CHECK(Jpeg(p->bytes.data(), 0, 0).empty());
    if (SUCCEEDED(com)) CoUninitialize();
}

TEST(EffectThumbnailsAreDrawnInTheOrderAskedAndKept) {
    if (!HasCard()) return;
    Maker maker(nullptr, WM_APP);
    const sd::PixelsRef picture = Stripes(640, 400);
    auto batch = std::make_shared<Batch>();
    batch->project = L"p1";
    batch->picture = [picture](const std::wstring &) { return picture; };
    batch->width = 80;
    batch->height = 50;
    batch->side = 320;
    batch->asks.push_back({L"waves", L"p", Scene("<layer source=\"picture\" full=\"true\"><effect type=\"wave\" amplitude=\"0.08\" length=\"0.5\" period=\"1\" direction=\"vertical\"/></layer>"), 0, 0.25, 4});
    batch->asks.push_back({L"grey", L"p", Scene("<layer source=\"picture\" full=\"true\"><effect type=\"grade\" saturation=\"0\"/></layer>"), 0, 0, 1});
    batch->asks.push_back({L"wrong", L"p", Scene("<hologram/>"), 0, 0, 1});
    maker.Ask(batch);
    std::vector<Made> made = Wait(maker, 3);
    CHECK(made.size() == 3);
    if (made.size() != 3) return;
    CHECK(made[0].key == L"waves" && made[0].ok && made[0].frames == 4);
    CHECK(made[1].key == L"grey" && made[1].ok && made[1].frames == 1);
    CHECK(made[2].key == L"wrong" && !made[2].ok && made[2].why.find(L"hologram") != std::wstring::npos);
    const auto waves = maker.Kept(L"waves"), grey = maker.Kept(L"grey");
    CHECK(waves && grey && !maker.Kept(L"wrong"));
    CHECK(waves && grey && waves->size() > grey->size());
    CHECK(maker.ProcessId() != 0 && maker.KeptBytes() > 0);
    // Asked again, those kept are there at once, and only the rest is drawn.
    batch = std::make_shared<Batch>(*batch);
    batch->asks.erase(batch->asks.begin() + 2);
    batch->asks.push_back({L"blur", L"p", Scene("<layer source=\"picture\" full=\"true\"><effect type=\"blur\" radius=\"0.05\"/></layer>"), 0, 0, 1});
    maker.Ask(batch);
    made = Wait(maker, 3);
    CHECK(made.size() == 3 && made[0].ms == 0 && made[1].ms == 0 && made[2].key == L"blur" && made[2].ok);
    // Another project's: those of the one before are let go of.
    batch = std::make_shared<Batch>(*batch);
    batch->project = L"p2";
    batch->asks.resize(1);
    maker.Ask(batch);
    made = Wait(maker, 1);
    CHECK(made.size() == 1 && made[0].ok && !maker.Kept(L"blur"));
    maker.Forget();
    CHECK(!maker.Kept(L"waves") && maker.KeptBytes() == 0);
}
