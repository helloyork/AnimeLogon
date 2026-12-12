// The settings app's preview of an installed scene, asked for frames as its page asks (media.tsx
// SceneFrames), in the real sandbox: while a setting is dragged, frames go on coming, and the last one
// shows where the setting came to rest.
#include "check.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include "animelogon/scenepreview.h"
#include "animelogon/text.h"
using namespace animelogon;

TEST(ScenePreviewGoesOnWhileASettingIsDragged) {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC d{};
    std::wstring why;
    if (!scene::Device(&device, &why) || FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&d)) ||
        (d.VendorId == 0x1414 && d.DeviceId == 0x8c)) {
        std::printf("  skipped: no hardware adapter for the sandboxed renderer\n");
        return;
    }
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::filesystem::path dir = std::filesystem::path(temp) / (L"al-scenepreview-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(dir);
    // A white bar over grey, as wide as the setting says.
    std::ofstream(dir / L"scene.xml", std::ios::binary)
        << "<scene format=\"2\" name=\"t\" width=\"1920\" height=\"1080\"><settings>"
           "<number id=\"w\" label=\"w\" min=\"1\" max=\"1920\" step=\"1\" default=\"1\"/></settings>"
           "<fill color=\"#202020\" depth=\"0\"/><fill color=\"#ffffff\" width=\"$w\" height=\"1080\" depth=\"0\"/></scene>";
    WallpaperInfo info;
    info.kind = WallpaperKind::Scene;
    info.scenePath = (dir / L"scene.xml").wstring();
    info.sceneTrialWidth = 1920;
    info.sceneTrialHeight = 1080;
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    const auto now = [&] { LARGE_INTEGER t{}; QueryPerformanceCounter(&t); return t.QuadPart * 1000.0 / f.QuadPart; };
    for (const bool moving : {true, false}) {
        scene::Preview p;
        // The moving one's renderer is made aside, as the settings app's are: Open returns before it runs.
        const bool aside = moving;
        if (!p.Open(info, 1920, 1080, {}, &why, false, RenderQuality::Auto, 0, aside)) { std::wprintf(L"    %s\n", why.c_str()); CHECK(false); break; }
        CHECK(p.Arriving() == aside);
        // However long the renderer takes to start on a busy machine: what follows is about afterwards.
        const double opened = now();
        for (bool fresh = false; !p.Newest({}, moving, &fresh, &why) && now() - opened < 30000;) Sleep(5);
        CHECK(!p.Arriving());
        // The page asks every 33 ms while it moves, 8 ms after an answer with nothing new in it, and,
        // still, once a change and until the frame shows it. From 1 s to 3 s the setting changes every
        // 16 ms; the time of day moves all the while.
        const double start = now();
        double next = 0, change = 1000, last = 0, gap = 0, slowest = 0, first = 0;
        int value = 0, got = 0, shown = -1, lastShown = 0;
        bool back = false;
        while (now() - start < 3500) {
            const double t = now() - start;
            if (t >= change && t < 3000) {
                p.SetValues({{L"w", std::to_wstring(++value * 10)}});
                change += 16;
                if (!moving) next = t;
            }
            if (t >= next) {
                scene::Inputs in;
                in.data.time = moving ? t / 1000 : 0;
                in.data.day = t / 86400000;
                bool fresh = false;
                const double asked = now();
                const std::shared_ptr<const plugin::Layers> l = p.Newest(in, moving, &fresh, &why);
                slowest = std::max(slowest, now() - asked);
                // Once there was a frame there always is one.
                CHECK(l || !first);
                if (l && fresh) {
                    if (!first) first = t;
                    const uint8_t *row = l->back.data() + (size_t)(l->height / 2) * l->width * 4;
                    shown = 0;
                    while (shown < l->width && row[shown * 4] == 255) ++shown;
                    back = back || shown < lastShown;
                    lastShown = shown;
                    if (t >= 1000 && t < 3000) { ++got; gap = std::max(gap, t - std::max(1000.0, last)); }
                    last = t;
                }
                next = t + (!l || !fresh ? (moving || !l || !l->current ? 8 : 1e9) : moving ? 33 : l->current ? 1e9 : 8);
            }
            Sleep(1);
        }
        std::printf("  %s: first frame after %.0f ms; in 2 s of dragging %d frames, at most %.0f ms apart; slowest call %.1f ms\n",
                    moving ? "moving" : "still", start - opened, got, gap, slowest);
        CHECK(first > 0 && got >= 15 && gap < 750 && !back);
        CHECK(shown == value * 10 && value > 100);
        CHECK(!p.Failed(&why));
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
