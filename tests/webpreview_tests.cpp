// The settings app's preview of a web wallpaper (app/src/webpreview.h): the page in web.exe, given the
// theme's values as they change and the pointer the preview passes on, its frames as bitmaps, and the
// areas it says it takes clicks in. Only where the CEF runtime is beside web.exe and there is a
// graphics card to share frames on.
#include "check.h"
#include "containers.h"

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "animelogon/webhost.h"
#include "animelogon/webpak.h"
#include "animelogon/websettings.h"
#include "webpreview.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;
namespace ws = animelogon::websettings;

namespace {

bool Put(const std::wstring &path, const std::string &text) {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr) && wrote == text.size();
    CloseHandle(h);
    return ok;
}

// The pixel at the middle of a canonical bitmap, B G R.
bool Middle(const std::vector<uint8_t> &bmp, uint8_t *bgr) {
    int width = 0, height = 0;
    if (!bitmap::ReadSize(bmp.data(), bmp.size(), bmp.size(), &width, &height)) return false;
    const size_t at = bitmap::kHeaderBytes + ((size_t)(height / 2) * width + width / 2) * 4;
    bgr[0] = bmp[at], bgr[1] = bmp[at + 1], bgr[2] = bmp[at + 2];
    return true;
}

}  // namespace

TEST(WebPreviewShowsThePageWithTheThemesValuesAndPointer) {
    const std::wstring program = web::Program();
    const std::wstring runtime = program.substr(0, program.find_last_of(L'\\')) + L"\\libcef.dll";
    if (GetFileAttributesW(program.c_str()) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(runtime.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::printf("  skipped: no CEF runtime beside web.exe (configure with -DANIMELOGON_WEB_RUNTIME=ON)\n");
        return;
    }
    {
        ComPtr<ID3D11Device> device;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC description{};
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                     D3D11_SDK_VERSION, &device, nullptr, nullptr)) ||
            FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&description)) ||
            (description.VendorId == 0x1414 && description.DeviceId == 0x8c)) {
            std::printf("  skipped: no graphics card to share frames on\n");
            return;
        }
    }
    CHECK(LetContainersRead(program.substr(0, program.find_last_of(L'\\'))));
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring dir = std::wstring(temp) + L"webpreview-" + std::to_wstring(GetCurrentProcessId()), folder = dir + L"\\page";
    // Its tint, as Wallpaper Engine gives a colour; green once pressed; clicks taken in its top left only.
    CHECK(Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%;background:#c00}</style></head>
<body><script>
window.wallpaperPropertyListener = { applyUserProperties: function (p) {
  if (p.tint) { var c = p.tint.value.split(' ').map(function (v) { return Math.round(v * 255); });
                document.body.style.background = 'rgb(' + c.join(',') + ')'; } } };
addEventListener('mousedown', function () { document.body.style.background = '#0c0'; });
window.animelogon.setClickableRegions([{x: 0, y: 0, width: 80, height: 45}]);
</script></body></html>)"));
    std::wstring why;
    WallpaperInfo w;
    w.kind = WallpaperKind::Web;
    w.webPakPath = dir + L"\\web.pak";
    w.webEntry = L"index.html";
    CHECK(webpak::Pack(folder, w.webPakPath, nullptr, &why));
    ws::Document d;
    CHECK(ws::Parse("<web-settings format=\"1\"><color id=\"tint\" name=\"tint\" label=\"Tint\" default=\"#0000FF\"/>"
                    "<toggle id=\"other\" name=\"other\" label=\"Other\" default=\"false\"/></web-settings>",
                    &d, &why));

    // Ending it happens on a thread of its own: its folder goes once web.exe has let go of the pack.
    auto remove = [&] {
        for (int i = 0; i < 100 && GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES; ++i) {
            secure::RemoveTree(dir);
            Sleep(50);
        }
    };
    auto owned = std::make_unique<app::WebPreview>();
    app::WebPreview &preview = *owned;
    CHECK(preview.Open(w, d, {}, 320, 180, 1.0f, &why));
    if (!preview.open()) {
        std::printf("  %ls\n", why.c_str());
        owned.reset();
        remove();
        return;
    }
    // Waits for the middle of the page to be near `b g r`, taking each new frame; how long it took.
    auto until = [&](uint8_t b, uint8_t g, uint8_t r, const char *what) {
        const ULONGLONG start = GetTickCount64();
        uint8_t at[3] = {};
        while (GetTickCount64() - start < 20000) {
            std::vector<uint8_t> bmp;
            bool fresh = false;
            if (preview.Failed(&why)) break;
            if (preview.Frame(&bmp, &fresh, &why) && fresh && Middle(bmp, at) && std::abs(at[0] - b) < 24 &&
                std::abs(at[1] - g) < 24 && std::abs(at[2] - r) < 24) {
                std::printf("  %s after %llu ms\n", what, GetTickCount64() - start);
                return true;
            }
            Sleep(20);
        }
        std::printf("  no %s: the middle is %u,%u,%u (B,G,R)%s%ls\n", what, at[0], at[1], at[2], why.empty() ? "" : "; ", why.c_str());
        return false;
    };
    // The theme's default at first; a changed value, given alone; a press where the page takes clicks.
    CHECK(until(255, 0, 0, "the default tint"));
    preview.SetValues({{L"tint", L"#FFFF00"}});
    CHECK(until(0, 255, 255, "the new tint"));
    const std::vector<float> regions = preview.Regions();
    CHECK(regions.size() == 4 && std::abs(regions[0]) < 0.01f && std::abs(regions[2] - 0.25f) < 0.01f &&
          std::abs(regions[3] - 0.25f) < 0.01f);
    preview.Point(0.1f, 0.1f, false);
    preview.Point(0.1f, 0.1f, true);
    preview.Point(0.1f, 0.1f, false);
    CHECK(until(0, 0xcc, 0, "the press"));
    CHECK(!preview.Failed(&why));
    preview.Point(-1, -1, false);
    owned.reset();
    remove();
}
