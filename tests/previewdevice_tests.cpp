// What the settings app's previews draw on (previewdevice.h): one device a thread, on the card chosen
// (gpu.h), and another once another card is.
#include "check.h"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <thread>

#include "animelogon/previewdevice.h"
#include "animelogon/clock.h"
#include "animelogon/components.h"
#include "animelogon/gpu.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/skinpreview.h"
#include "animelogon/text.h"

using namespace animelogon;
using Microsoft::WRL::ComPtr;

namespace {

LUID CardOf(ID3D11Device *device) {
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC d{};
    if (device && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter))) adapter->GetDesc(&d);
    return d.AdapterLuid;
}

bool Same(const LUID &a, const LUID &b) { return a.LowPart == b.LowPart && a.HighPart == b.HighPart; }

}  // namespace

TEST(PreviewsOnOneThreadShareOneGraphicsDevice) {
    const std::shared_ptr<PreviewDevice> first = SharedPreviewDevice();
    CHECK(first && first->device && first->context && first->d2d && !first->Stale());
    if (!first) return;
    CHECK(SharedPreviewDevice() == first);
    // Direct2D's and Direct3D's contexts are one thread's: another thread draws on its own.
    std::shared_ptr<PreviewDevice> elsewhere;
    std::thread([&] { elsewhere = SharedPreviewDevice(); }).join();
    CHECK(elsewhere && elsewhere != first && elsewhere->device != first->device);

    // Another card chosen: nobody draws on this one any more, and the next on is another.
    ChooseCardAgain();
    CHECK(first->Stale() && elsewhere->Stale());
    const std::shared_ptr<PreviewDevice> second = SharedPreviewDevice();
    CHECK(second && second != first && !second->Stale());
    CHECK(SharedPreviewDevice() == second);
}

// A device made on another thread, as the settings app makes its window's, is this thread's once taken: previews here
// draw on it, the same pictures as on one made here, for as long as it is held and not stale.
TEST(APreviewDeviceMadeElsewhereIsThisThreadsOnceTaken) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    skin::Skin words;
    CHECK(BuiltInComponent(L"text", &words) && words.format2);
    const skin::PreviewPlacement placed = skin::PlaceForPreview(words, {{L"content.title", L"Words"}});
    const RegionalFormat format = StandardFormat(L"en-US");
    Picture background;
    background.width = 320, background.height = 180;
    background.bgra.assign((size_t)320 * 180 * 4, 0);
    SYSTEMTIME now{2026, 12, 0, 6, 12, 0, 0, 0};
    Picture here, there;
    std::thread([&] {
        // Drawn on one made on its own thread, as before.
        const HRESULT there = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            SkinPreview preview;
            CHECK(preview.Render(background, placed.instance, true, ClockStyle{}, format, now, &here));
        }
        if (SUCCEEDED(there)) CoUninitialize();
    }).join();
    std::shared_ptr<PreviewDevice> made;
    std::thread([&] { made = MakePreviewDevice(); }).join();
    CHECK(made && made->d2d && !made->Stale());
    std::thread([&] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        AdoptPreviewDevice(made);
        CHECK(SharedPreviewDevice() == made);
        SkinPreview preview;
        CHECK(preview.Render(background, placed.instance, true, ClockStyle{}, format, now, &there));
        // Stale, it is let go of: the next is made here.
        ChooseCardAgain();
        const std::shared_ptr<PreviewDevice> next = SharedPreviewDevice();
        CHECK(next && next != made && !next->Stale());
        AdoptPreviewDevice(made);
        CHECK(SharedPreviewDevice() == next);
        if (SUCCEEDED(com)) CoUninitialize();
    }).join();
    CHECK(here.bgra == there.bgra && !here.bgra.empty());
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(PreviewsGoOnDrawingAfterAnotherCardIsChosen) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    skin::Skin words;
    CHECK(BuiltInComponent(L"text", &words) && words.format2);
    const skin::PreviewPlacement placed = skin::PlaceForPreview(words, {{L"content.title", L"Words"}});
    const RegionalFormat format = StandardFormat(L"en-US");
    Picture background;
    background.width = 320, background.height = 180;
    background.bgra.assign((size_t)320 * 180 * 4, 0);
    SYSTEMTIME now{2026, 12, 0, 6, 12, 0, 0, 0};
    Picture before, after;
    SkinPreview preview;
    CHECK(preview.Render(background, placed.instance, true, ClockStyle{}, format, now, &before));
    LivePreview live;
    live.Show(placed, 0, true, L"", ClockStyle{}, format);
    RECT where{};
    Picture frame;
    CHECK(!live.Stale() && live.Draw(data::Snapshot{}, spectrum::Frame{}, 320, 180, &frame, &where));

    ChooseCardAgain();
    // A picture is drawn as before, on the card chosen now; a preview that moves says that it is to be
    // begun again, and draws nothing on the old one.
    CHECK(preview.Render(background, placed.instance, true, ClockStyle{}, format, now, &after));
    CHECK(before.bgra == after.bgra && !before.bgra.empty());
    CHECK(live.Stale() && !live.Draw(data::Snapshot{}, spectrum::Frame{}, 320, 180, &frame, &where));
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(DevicesAreMadeOnTheCardChosen) {
    CHECK(gpu::BrowserArgument(nullptr).empty());
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(ARRAYSIZE(temp), temp);
    const std::wstring box = std::wstring(temp) + L"animelogon-previewdevice-" + std::to_wstring(GetCurrentProcessId());
    paths::UseSandbox(box + L"\\");
    for (const gpu::Card &c : gpu::Cards()) {
        CHECK(paths::CreateDirectories(paths::DataDir()));
        const std::string text = "render_gpu = " + ToUtf8(c.id) + "\n";
        const HANDLE h = CreateFileW(paths::SettingsPath().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wrote = 0;
        CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr));
        CloseHandle(h);
        const ComPtr<IDXGIAdapter1> card = gpu::ForThisPerson();
        CHECK(card != nullptr);
        const LUID luid = gpu::LuidOf(card.Get());
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        CHECK(SUCCEEDED(gpu::DeviceForThisPerson(false, &device, &context)) && context);
        CHECK(Same(CardOf(device.Get()), luid));
        ChooseCardAgain();
        const std::shared_ptr<PreviewDevice> shared = SharedPreviewDevice();
        CHECK(shared && Same(CardOf(shared->device.Get()), luid));
        CHECK(gpu::BrowserArgument(card.Get()) ==
              L"--use-adapter-luid=" + std::to_wstring(luid.HighPart) + L"," + std::to_wstring(luid.LowPart));
    }
    paths::UseSandbox(L"");
    secure::RemoveTree(box);
    ChooseCardAgain();
}
