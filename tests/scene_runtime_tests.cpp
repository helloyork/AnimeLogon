// Real shared textures and the sandbox renderer: an acknowledged paused frame must contain
// the video input, including when it was published while the renderer was still starting.
#include "check.h"
#include "animelogon/bitmap.h"
#include "animelogon/paths.h"
#include "animelogon/scenehost.h"
#include "heldfile.h"
#include "texencode.h"
#include <algorithm>
#include <cstdio>

using namespace animelogon;
using Microsoft::WRL::ComPtr;

// D3D_DRIVER_TYPE_HARDWARE can still select the Basic Render Driver on hosted runners, and scene.exe
// needs a real display adapter for AppContainer shared textures.
static bool Software(ID3D11Device *device) {
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter1> adapter1;
    DXGI_ADAPTER_DESC1 description{};
    const bool identified = SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
        SUCCEEDED(adapter.As(&adapter1)) && SUCCEEDED(adapter1->GetDesc1(&description));
    CHECK(identified);
    return !identified || (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ||
        (description.VendorId == 0x1414 && description.DeviceId == 0x8c);
}

TEST(SceneAcknowledgesVideoOnItsFirstFrameAndWhilePaused) {
    ComPtr<ID3D11Device> device;
    std::wstring why;
    if (!scene::Device(&device, &why)) {
        std::printf("  skipped: no hardware adapter for sandbox scene textures\n");
        return;
    }
    if (Software(device.Get())) {
        std::printf("  skipped: software adapter cannot run the hardware scene texture check\n");
        return;
    }
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    const std::string xml = "<scene format=\"2\" name=\"Video input\" width=\"64\" height=\"64\">"
        "<assets><video id=\"clip\" file=\"video.mp4\"/></assets><layer source=\"clip\" full=\"true\"/></scene>";
    std::vector<uint8_t> pixels(64 * 64 * 4, 0);
    for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
    // The video's first frame, as the importer keeps it: a black texture until frames arrive.
    std::vector<uint8_t> poster;
    CHECK(scene::EncodeTexture(device.Get(), pixels.data(), 64, 64, 64 * 4, scene::TextureKind::Color, &poster, &why));
    const scene::Files files{{L"scene.xml", {xml.begin(), xml.end()}}, {L"textures/clip.tex", poster}};
    scene::Host host;
    scene::Options options;
    options.tier = {true, 0, 1};
    CHECK(host.Start(device.Get(), files, 64, 64, options, &why));
    if (host.Failed(&why)) return;
    auto publish = [&](float r, float g, float b) {
        bool drawn = false;
        const bool uploaded = host.UpdateVideo([&](ID3D11Texture2D *texture) {
            ComPtr<ID3D11RenderTargetView> view;
            if (FAILED(device->CreateRenderTargetView(texture, nullptr, &view))) return;
            const float colour[]{r, g, b, 1};
            context->ClearRenderTargetView(view.Get(), colour);
            drawn = true;
        });
        CHECK(uploaded && drawn);
        scene::Inputs in;
        return host.SetRunning(false, in, 60, true);
    };
    auto acknowledged = [&](LONG requested, uint8_t r, uint8_t g, uint8_t b) {
        const auto deadline = GetTickCount64() + 10000;
        while (GetTickCount64() < deadline && !host.Failed(&why)) {
            host.Poll();
            if (host.Ready() && host.FrameSequence() >= requested) {
                const auto bmp = host.Bitmap(&why);
                CHECK(bmp.size() == bitmap::kHeaderBytes + 64 * 64 * 4);
                if (bmp.size() != bitmap::kHeaderBytes + 64 * 64 * 4) return;
                // A black poster, an old input or a blend with it must not count as this frame.
                for (size_t i = bitmap::kHeaderBytes; i < bmp.size(); i += 4) {
                    if (bmp[i] != b || bmp[i+1] != g || bmp[i+2] != r || bmp[i+3] != 255) {
                        CHECK(false);
                        return;
                    }
                }
                return;
            }
            Sleep(2);
        }
        std::wprintf(L"  scene frame failed: %s\n", why.c_str());
        CHECK(false);
    };
    // Publish immediately, before waiting for the initial poster or child readiness.
    acknowledged(publish(1, 0, 0), 255, 0, 0);
    acknowledged(publish(0, 0, 1), 0, 0, 255);
    acknowledged(publish(1, 0, 0), 255, 0, 0);
}

// A frame on the side is of the moment it was asked for, and the picture shown never is, at rest and while it runs.
TEST(SceneDrawsAFrameOnTheSideThatIsNeverShown) {
    ComPtr<ID3D11Device> device;
    std::wstring why;
    if (!scene::Device(&device, &why) || Software(device.Get())) {
        std::printf("  skipped: no hardware adapter for sandbox scene textures\n");
        return;
    }
    const std::string xml = "<scene format=\"2\" name=\"Day\" width=\"64\" height=\"64\"><fill color=\"#000000\"/>"
        "<fill color=\"#FFFFFF\"><drive property=\"opacity\" by=\"clock.day\" from=\"0\" to=\"1\"/></fill></scene>";
    const scene::Files files{{L"scene.xml", {xml.begin(), xml.end()}}};
    scene::Host host;
    scene::Options options;
    options.tier = {true, 60, 1};
    options.initial.data.day = .25;
    CHECK(host.Start(device.Get(), files, 64, 64, options, &why));
    const auto until = [&](const auto &done) {
        for (const ULONGLONG end = GetTickCount64() + 10000; GetTickCount64() < end && !host.Failed(&why); Sleep(1)) {
            host.Poll();
            if (done()) return true;
        }
        std::wprintf(L"  %s\n", why.c_str());
        return false;
    };
    const auto shown = [&] {
        const auto bmp = host.Bitmap(&why);
        return bmp.size() > bitmap::kHeaderBytes ? (int)bmp[bitmap::kHeaderBytes] : -1;
    };
    scene::Inputs quarter, most;
    quarter.data.day = .25, most.data.day = .75;
    std::vector<std::vector<uint8_t>> parts;
    CHECK(!host.Sketch(most) && host.TakeSketch(&parts) == scene::Host::Sketched::None);
    const bool ready = until([&] { return host.Ready(); });
    CHECK(ready);
    if (!ready) return;
    for (const bool running : {false, true}) {
        const LONG asked = host.SetRunning(running, quarter, 60, true);
        CHECK(until([&] { return host.FrameSequence() >= asked; }) && std::abs(shown() - 64) < 3);
        CHECK(host.Sketch(most) && !host.Sketch(most) && host.TakeSketch(&parts) == scene::Host::Sketched::Waiting);
        bool never = true;
        // Whoever shows the scene goes on asking meanwhile, as the lock screen does each turn.
        CHECK(until([&] {
            host.SetRunning(running, quarter, 60, !running);
            never = never && std::abs(shown() - 64) < 3;
            return host.TakeSketch(&parts) == scene::Host::Sketched::Here;
        }));
        CHECK(parts.size() == 1 && parts[0].size() == 64 * 64 * 4 && std::abs(parts[0][0] - 191) < 3 && std::abs(parts[0][64 * 64 * 4 - 4] - 191) < 3);
        const LONG after = host.SetRunning(running, quarter, 60, true);
        CHECK(until([&] { never = never && std::abs(shown() - 64) < 3; return host.FrameSequence() >= after; }) && never);
        // One that is let go of does not come later either.
        CHECK(host.Sketch(most));
        host.DropSketch();
        CHECK(host.TakeSketch(&parts) == scene::Host::Sketched::None);
        const LONG next = host.SetRunning(running, quarter, 60, true);
        CHECK(until([&] { never = never && std::abs(shown() - 64) < 3; return host.FrameSequence() >= next; }) && never);
    }
}

// Windows takes its time over scene.exe, as it may while it starts: whoever asked goes on meanwhile, also
// when it no longer wants the scene, and the scene is drawn once scene.exe is there. It holds the build's
// own scene.exe, which it cannot while another test runs it and which no other test can start while it
// does, so it runs with nothing beside it.
SERIAL_TEST(SceneRendererStillBeingMadeHoldsNobody) {
    std::wstring why;
    ComPtr<ID3D11Device> device;
    if (!scene::Device(&device, &why)) {
        std::printf("  skipped: no graphics card\n");
        return;
    }
    const std::string xml = "<scene format=\"2\" name=\"Fill\" width=\"64\" height=\"64\"><fill color=\"#FF0000\"/></scene>";
    const scene::Files files{{L"scene.xml", {xml.begin(), xml.end()}}};
    scene::Options options;
    options.tier = {true, 60, 1};
    options.aside = true;
    scene::Host kept, dropped;
    HeldFile held(paths::ModuleDir() + L"scene.exe");
    CHECK(held.held());
    ULONGLONG before = GetTickCount64();
    CHECK(kept.Start(device.Get(), files, 64, 64, options, &why));
    CHECK(dropped.Start(device.Get(), files, 64, 64, options, &why));
    // Had they waited for scene.exe, they would not be back before the holder lets go, after half a minute.
    // Making their two sandboxes has itself taken more than five seconds on a busy machine.
    CHECK(GetTickCount64() - before < 15000);
    CHECK(held.Wanted(10000));
    CHECK(kept.Arrive(&why) == scene::Host::Arrival::Waiting);
    CHECK(!kept.Failed(&why) && !kept.Ready() && !kept.Poll());
    kept.SetRunning(true, {});
    before = GetTickCount64();
    dropped.Stop();
    CHECK(GetTickCount64() - before < 2000);
    CHECK(held.held());
    CHECK(dropped.Arrive(&why) == scene::Host::Arrival::Failed);
    held.Release();
    auto arrival = scene::Host::Arrival::Waiting;
    for (int i = 0; i < 2000 && arrival == scene::Host::Arrival::Waiting; ++i, Sleep(10)) arrival = kept.Arrive(&why);
    CHECK(arrival == scene::Host::Arrival::Here && kept.ProcessId());
    if (Software(device.Get())) return;
    for (int i = 0; i < 2000 && !kept.Ready() && !kept.Failed(&why); ++i, Sleep(10)) kept.Poll();
    if (!kept.Ready()) std::wprintf(L"  %s\n", why.c_str());
    CHECK(kept.Ready());
}

// A renderer may hold what the scene itself chooses whatever the canvas, and on a canvas larger than a 4K display what
// its frames, of a size the displays choose, take besides.
TEST(SceneRendererMayHoldWhatItsWallTakes) {
    constexpr uint64_t kMiB = 1024 * 1024;
    CHECK(scene::RendererMemoryLimit(1920, 1080, 0, false, false) == 1024 * kMiB);
    CHECK(scene::RendererMemoryLimit(3840, 2160, 4, true, false) == 1024 * kMiB);
    CHECK(scene::RendererMemoryLimit(3840, 2160, 0, false, true) == 2048 * kMiB);
    // Three 4K displays in an L, in three pieces: the frame and its pieces, the video, the canvas and three more.
    const uint64_t beyond = (7680ull * 4320 - 3840ull * 2160) * 4;
    CHECK(scene::RendererMemoryLimit(7680, 4320, 3, false, false) == 1024 * kMiB + beyond * 9);
    // Timing a trial of its own, a frame of them all again.
    CHECK(scene::RendererMemoryLimit(7680, 4320, 3, true, false) == 1024 * kMiB + beyond * 13);
}

// A renderer that gives up says why before it goes. However long ago it went, what it said is what the
// parent is told, not only that it exited.
TEST(SceneRendererThatGaveUpSaysWhyAfterItHasGone) {
    std::wstring why;
    ComPtr<ID3D11Device> device;
    if (!scene::Device(&device, &why) || Software(device.Get())) {
        std::printf("  skipped: no hardware adapter for the sandboxed renderer\n");
        return;
    }
    // A picture the scene names that its files do not have: the renderer refuses the scene and returns.
    const std::string xml = "<scene format=\"2\" name=\"Missing\" width=\"64\" height=\"64\">"
        "<assets><image id=\"gone\" file=\"textures/gone.tex\"/></assets><layer source=\"gone\" full=\"true\"/></scene>";
    const scene::Files files{{L"scene.xml", {xml.begin(), xml.end()}}};
    scene::Host host;
    scene::Options options;
    options.tier = {true, 60, 1};
    CHECK(host.Start(device.Get(), files, 64, 64, options, &why));
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, host.ProcessId());
    CHECK(process != nullptr);
    // Not asked until it has gone altogether, as when nobody looked for a while.
    CHECK(process && WaitForSingleObject(process, 20000) == WAIT_OBJECT_0);
    if (process) CloseHandle(process);
    why.clear();
    CHECK(host.Failed(&why));
    std::wprintf(L"    %s\n", why.c_str());
    CHECK(why.find(L"gone") != std::wstring::npos && why.find(L"exited") == std::wstring::npos);
    // And asked again: it is kept.
    why.clear();
    CHECK(host.Failed(&why) && why.find(L"gone") != std::wstring::npos);
}
