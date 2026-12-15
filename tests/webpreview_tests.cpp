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

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/image.h"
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

// Whether a preview can run here: the CEF runtime beside web.exe, readable from the container, and a
// graphics card to share frames on; otherwise says why the test is skipped.
bool PreviewReady() {
    const std::wstring program = web::Program();
    const std::wstring runtime = program.substr(0, program.find_last_of(L'\\')) + L"\\libcef.dll";
    if (GetFileAttributesW(program.c_str()) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(runtime.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::printf("  skipped: no CEF runtime beside web.exe (configure with -DANIMELOGON_WEB_RUNTIME=ON)\n");
        return false;
    }
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC description{};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, &device, nullptr, nullptr)) ||
        FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&description)) ||
        (description.VendorId == 0x1414 && description.DeviceId == 0x8c)) {
        std::printf("  skipped: no graphics card to share frames on\n");
        return false;
    }
    CHECK(LetContainersRead(program.substr(0, program.find_last_of(L'\\'))));
    return true;
}

// Waits for the middle of the preview's page to be near `b g r`, taking each new frame, for at most
// 20 seconds; `between` runs between two looks. Says how long it took, or what it saw instead.
bool Until(app::WebPreview &preview, uint8_t b, uint8_t g, uint8_t r, const char *what, const std::function<void()> &between = {}) {
    const ULONGLONG start = GetTickCount64();
    uint8_t at[3] = {};
    std::wstring why;
    while (GetTickCount64() - start < 20000) {
        std::vector<uint8_t> bmp;
        bool fresh = false;
        if (preview.Failed(&why)) break;
        if (preview.Frame(&bmp, &fresh, &why) && fresh && Middle(bmp, at) && std::abs(at[0] - b) < 24 && std::abs(at[1] - g) < 24 &&
            std::abs(at[2] - r) < 24) {
            std::printf("  %s after %llu ms\n", what, GetTickCount64() - start);
            return true;
        }
        if (between) between();
        Sleep(20);
    }
    std::printf("  no %s: the middle is %u,%u,%u (B,G,R)%s%ls\n", what, at[0], at[1], at[2], why.empty() ? "" : "; ", why.c_str());
    return false;
}

// A preview's folder goes once web.exe, which ends on a thread of its own, has let go of the pack.
void RemoveWhenFree(const std::wstring &dir) {
    for (int i = 0; i < 100 && GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES; ++i) {
        secure::RemoveTree(dir);
        Sleep(50);
    }
}

}  // namespace

// A page is given the library's files its file properties name, as Wallpaper Engine's pages open what
// such a property names: after "file:///" (as an image, as music), or beside the page. Nothing else at
// file: is served.
TEST(WebPageOpensTheFilesItIsHanded) {
    const std::wstring program = web::Program();
    const std::wstring runtime = program.substr(0, program.find_last_of(L'\\')) + L"\\libcef.dll";
    if (GetFileAttributesW(program.c_str()) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(runtime.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::printf("  skipped: no CEF runtime beside web.exe (configure with -DANIMELOGON_WEB_RUNTIME=ON)\n");
        return;
    }
    ComPtr<ID3D11Device> device;
    {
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
    const std::wstring dir = std::wstring(temp) + L"webfiles-" + std::to_wstring(GetCurrentProcessId()), folder = dir + L"\\page";
    // Green where the picture shows: through file:/// on the left half, beside the page on the right.
    // A request for anything else at file: turns the page blue.
    CHECK(Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%;background:#c00}
#a,#b{position:absolute;top:0;bottom:0;width:50%;background-size:cover}#a{left:0}#b{right:0}</style></head>
<body><div id=a></div><div id=b></div><script>
window.wallpaperPropertyListener = { applyUserProperties: function (p) {
  if (!p.picture) return;
  document.getElementById('a').style.backgroundImage = 'url(file:///' + p.picture.value + ')';
  document.getElementById('b').style.backgroundImage = 'url(' + p.picture.value + ')';
  fetch('file:///C:/Windows/win.ini').then(function (r) { if (r.ok) document.body.style.background = '#00c'; }, function () {});
  if (p.music) { var a = new Audio('file:///' + p.music.value); a.loop = true; a.play(); }
} };
</script></body></html>)"));
    std::wstring why;
    CHECK(webpak::Pack(folder, dir + L"\\web.pak", nullptr, &why));
    std::vector<uint8_t> png;
    {
        std::vector<uint8_t> px(8 * 8 * 4);
        for (size_t i = 0; i < px.size(); i += 4) px[i] = 0, px[i + 1] = 255, px[i + 2] = 0, px[i + 3] = 255;
        CHECK(image::EncodePng(8, 8, px.data(), px.size(), &png, nullptr));
    }
    const std::string name = std::string(64, 'e') + ".png", music = std::string(64, 'f') + ".wav";
    CHECK(Put(dir + L"\\picked.png", std::string(png.begin(), png.end())));
    // A second of a 440 Hz tone, 48 kHz 16-bit stereo, as the library keeps a sound.
    {
        const uint32_t frames = 48000, data = frames * 4;
        std::string wav = "RIFF" + std::string(4, '\0') + "WAVEfmt " + std::string("\x10\0\0\0\x01\0\x02\0", 8);
        const uint32_t rate = 48000, bytes = rate * 4;
        wav.append((const char *)&rate, 4).append((const char *)&bytes, 4).append("\x04\0\x10\0", 4).append("data").append((const char *)&data, 4);
        for (uint32_t i = 0; i < frames; ++i) {
            const int16_t s = (int16_t)(8000 * std::sin(2 * 3.14159265 * 440 * i / 48000.0));
            wav.append((const char *)&s, 2).append((const char *)&s, 2);
        }
        const uint32_t riff = (uint32_t)wav.size() - 8;
        memcpy(&wav[4], &riff, 4);
        CHECK(Put(dir + L"\\music.wav", wav));
    }
    web::Options o;
    o.pak = dir + L"\\web.pak";
    o.page = "index.html";
    o.properties = "{\"picture\":{\"value\":\"animelogon-files/" + name + "\"},\"music\":{\"value\":\"animelogon-files/" + music + "\"}}";
    o.files = {{name, dir + L"\\picked.png"}, {music, dir + L"\\music.wav"}};
    o.scratch = dir;
    o.width = 320;
    o.height = 180;
    auto host = std::make_unique<web::Host>();
    CHECK(host->Start(device.Get(), o, &why));
    if (!why.empty()) std::printf("  %ls\n", why.c_str());
    // The middle of each half: B G R.
    auto at = [](const std::vector<uint8_t> &bmp, int x, uint8_t *bgr) {
        int width = 0, height = 0;
        if (!bitmap::ReadSize(bmp.data(), bmp.size(), bmp.size(), &width, &height)) return false;
        const size_t p = bitmap::kHeaderBytes + ((size_t)(height / 2) * width + x * width / 4) * 4;
        bgr[0] = bmp[p], bgr[1] = bmp[p + 1], bgr[2] = bmp[p + 2];
        return true;
    };
    uint8_t left[3] = {}, right[3] = {};
    bool both = false;
    const ULONGLONG start = GetTickCount64();
    while (!both && GetTickCount64() - start < 20000 && host->Failed(&why, 5000) == web::Failure::None) {
        host->Poll();
        const std::vector<uint8_t> bmp = host->Frames() ? host->Bitmap(&why) : std::vector<uint8_t>();
        both = !bmp.empty() && at(bmp, 1, left) && at(bmp, 3, right) && left[1] > 200 && left[2] < 40 && right[1] > 200 && right[2] < 40;
        Sleep(50);
    }
    // Long enough for a fetch of anything else to have turned the page blue; the music plays meanwhile.
    float loudest = 0;
    std::vector<float> sound(48000 * 2);
    for (int i = 0; i < 30; ++i) {
        const size_t got = host->Audio(sound.data(), 48000);
        for (size_t k = 0; k < got * 2; ++k) loudest = std::max(loudest, std::abs(sound[k]));
        Sleep(50);
    }
    std::printf("  the music through file:/// peaks at %.3f\n", loudest);
    CHECK(loudest > 0.05f);
    host->Poll();
    const std::vector<uint8_t> last = host->Bitmap(&why);
    uint8_t middle[3] = {};
    CHECK(both && !last.empty() && at(last, 1, middle) && middle[0] < 60);
    std::printf("  through file:/// %u,%u,%u, beside the page %u,%u,%u (B,G,R) after %llu ms\n", left[0], left[1], left[2], right[0],
                right[1], right[2], GetTickCount64() - start);
    host.reset();
    for (int i = 0; i < 100 && GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES; ++i) {
        secure::RemoveTree(dir);
        Sleep(50);
    }
}

TEST(WebPreviewShowsThePageWithTheThemesValuesAndPointer) {
    if (!PreviewReady()) return;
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

    auto owned = std::make_unique<app::WebPreview>();
    app::WebPreview &preview = *owned;
    CHECK(preview.Open(w, d, {}, 320, 180, 1.0f, &why));
    if (!preview.open()) {
        std::printf("  %ls\n", why.c_str());
        owned.reset();
        RemoveWhenFree(dir);
        return;
    }
    // The theme's default at first; a changed value, given alone; a press where the page takes clicks.
    CHECK(Until(preview, 255, 0, 0, "the default tint"));
    preview.SetValues({{L"tint", L"#FFFF00"}});
    CHECK(Until(preview, 0, 255, 255, "the new tint"));
    const std::vector<float> regions = preview.Regions();
    CHECK(regions.size() == 4 && std::abs(regions[0]) < 0.01f && std::abs(regions[2] - 0.25f) < 0.01f &&
          std::abs(regions[3] - 0.25f) < 0.01f);
    preview.Point(0.1f, 0.1f, false);
    preview.Point(0.1f, 0.1f, true);
    preview.Point(0.1f, 0.1f, false);
    CHECK(Until(preview, 0, 0xcc, 0, "the press"));
    CHECK(!preview.Failed(&why));
    preview.Point(-1, -1, false);
    // Opened again, and given a value at once, while web.exe is still being started on its thread: the
    // page has it once it has started.
    CHECK(preview.Open(w, d, {}, 320, 180, 1.0f, &why) && preview.open());
    CHECK(preview.SetValues({{L"tint", L"#FF00FF"}}));
    CHECK(Until(preview, 255, 0, 255, "a tint given while it started"));
    CHECK(!preview.Failed(&why));
    owned.reset();
    RemoveWhenFree(dir);
}

// A page that listens to what plays hears what the preview is given (Listen) -- in the settings app,
// what this computer plays -- the left channel in the first half of its levels and the right in the
// second, and silence while it is given nothing. The page is red until it hears anything, green for
// silence, blue for a sound on the left alone.
TEST(WebPreviewPageHearsWhatItIsGiven) {
    if (!PreviewReady()) return;
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring dir = std::wstring(temp) + L"webpreview-hears-" + std::to_wstring(GetCurrentProcessId()), folder = dir + L"\\page";
    CHECK(Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%;background:#f00}</style></head>
<body><script>
wallpaperRegisterAudioListener(function (levels) {
  var silent = levels.every(function (v) { return v === 0; }), right = false, loud = false;
  for (var i = 0; i < 64; ++i) { right = right || levels[i + 64] !== 0; loud = loud || levels[i] > 0.5; }
  document.body.style.background = levels.length !== 128 ? '#ff0' : silent ? '#0f0' : loud && !right ? '#00f' : '#f0f';
});
</script></body></html>)"));
    std::wstring why;
    WallpaperInfo w;
    w.kind = WallpaperKind::Web;
    w.webPakPath = dir + L"\\web.pak";
    w.webEntry = L"index.html";
    CHECK(webpak::Pack(folder, w.webPakPath, nullptr, &why));
    auto owned = std::make_unique<app::WebPreview>();
    app::WebPreview &preview = *owned;
    CHECK(preview.Open(w, ws::Document{}, {}, 320, 180, 1.0f, &why));
    if (!preview.open()) {
        std::printf("  %ls\n", why.c_str());
        owned.reset();
        RemoveWhenFree(dir);
        return;
    }
    // Given nothing: silence.
    CHECK(Until(preview, 0, 255, 0, "silence"));
    CHECK(preview.Listens());
    // Given a sound as it goes on, frame after frame: the page hears it.
    std::vector<float> left(2048), right(2048, 0.0f);
    for (size_t i = 0; i < left.size(); ++i) left[i] = 0.25f * (float)std::sin(2.0 * 3.14159265358979 * 1000.0 * (double)i / 48000.0);
    auto play = [&] { preview.Listen(left.data(), right.data(), left.size(), 48000.0f); };
    CHECK(Until(preview, 255, 0, 0, "the sound", play));
    // No longer given anything: silence again.
    CHECK(Until(preview, 0, 255, 0, "silence after it"));
    CHECK(!preview.Failed(&why));
    owned.reset();
    RemoveWhenFree(dir);
}
