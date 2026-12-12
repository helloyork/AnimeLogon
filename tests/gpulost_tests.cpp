// A graphics device that stops working says why: its removed reason by name, in the lock screen's log
// and in what a scene fails with (gpulost.h); and the lock screen telling a machine that stopped from
// a wallpaper that did (stallclock.h).
#include "check.h"

#include <windows.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "animelogon/gpulost.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "presenter.h"
#include "stallclock.h"

using Microsoft::WRL::ComPtr;
namespace gpu = animelogon::gpu;

// The reasons a reset gives, by the names Windows' headers give them, with their codes and what they
// mean; one this does not know by its code alone.
TEST(RemovedReasonsAreNamed) {
    CHECK(gpu::RemovedReasonCode(DXGI_ERROR_DEVICE_HUNG) == L"DXGI_ERROR_DEVICE_HUNG 0x887A0006");
    CHECK(gpu::RemovedReasonCode(DXGI_ERROR_DEVICE_RESET) == L"DXGI_ERROR_DEVICE_RESET 0x887A0007");
    CHECK(gpu::RemovedReasonCode(DXGI_ERROR_DEVICE_REMOVED) == L"DXGI_ERROR_DEVICE_REMOVED 0x887A0005");
    CHECK(gpu::RemovedReasonCode(DXGI_ERROR_DRIVER_INTERNAL_ERROR) == L"DXGI_ERROR_DRIVER_INTERNAL_ERROR 0x887A0020");
    CHECK(gpu::RemovedReason(DXGI_ERROR_DEVICE_HUNG) ==
          L"DXGI_ERROR_DEVICE_HUNG 0x887A0006 (the card stopped responding to this device's work and was reset)");
    CHECK(gpu::RemovedReason(S_OK) == L"S_OK 0x00000000 (not removed)");
    CHECK(gpu::RemovedReason((HRESULT)0x80004005) == L"0x80004005");
    CHECK(!gpu::RemovedReasonName((HRESULT)0x80004005) && !gpu::RemovedReasonMeaning((HRESULT)0x80004005));
    for (const HRESULT known : {DXGI_ERROR_DEVICE_HUNG, DXGI_ERROR_DEVICE_RESET, DXGI_ERROR_DEVICE_REMOVED,
                                DXGI_ERROR_DRIVER_INTERNAL_ERROR, DXGI_ERROR_INVALID_CALL, E_OUTOFMEMORY})
        CHECK(gpu::RemovedReasonName(known) && gpu::RemovedReasonMeaning(known));
    CHECK(gpu::RemovedReasonOf<ID3D11Device>(nullptr) == L"no device");
}

namespace {

// A Direct3D 11 device over a Direct3D 12 one, which, unlike a device of 11's own, can be made to stop
// working on purpose (ID3D12Device5::RemoveDevice), as a reset of its card would. On the graphics card,
// else on WARP; false where neither can.
bool RemovableDevice(ComPtr<ID3D12Device5> *d12, ComPtr<ID3D11Device> *d11) {
    ComPtr<ID3D12Device> made;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&made)))) {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> warp;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
            FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&made))))
            return false;
    }
    if (FAILED(made.As(d12))) return false;
    D3D12_COMMAND_QUEUE_DESC q{};
    q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    if (FAILED(made->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)))) return false;
    IUnknown *queues[] = {queue.Get()};
    return SUCCEEDED(D3D11On12CreateDevice(made.Get(), D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, queues, 1, 0,
                                           d11->ReleaseAndGetAddressOf(), nullptr, nullptr));
}

std::string ReadAll(const std::wstring &path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream all;
    all << in.rdbuf();
    return all.str();
}

}  // namespace

// The lock screen's device stopping: found lost, and the log says so once, with the reason it was
// removed for; what is failed over it is told the same reason. It removes a device on the graphics card
// on purpose, and has failed while the machine was busy, so it runs with nothing beside it.
SERIAL_TEST(PresenterSaysWhyItsDeviceWasLost) {
    ComPtr<ID3D12Device5> d12;
    ComPtr<ID3D11Device> d11;
    if (!RemovableDevice(&d12, &d11)) {
        std::printf("      skipped: no Direct3D 12 device to remove\n");
        return;
    }
    // An elevated process, as the tests are where CI runs them, writes its log only into a directory
    // no other account can change; a sandbox's own directory counts as one, so the log goes into a
    // sandbox of this run's.
    wchar_t temp[MAX_PATH + 1] = {}, longer[32768] = {};
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring box = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!box.empty() && box.back() == L'\\') box.pop_back();
    box += animelogon::Format(L"\\animelogon-gpulost-%lu", GetCurrentProcessId());
    CreateDirectoryW(box.c_str(), nullptr);
    const std::wstring log = box + L"\\present.log";
    DeleteFileW(log.c_str());
    animelogon::paths::UseSandbox(box);
    std::wstring why;
    CHECK(animelogon::secure::IsTrustedDirectory(box, &why));
    const std::wstring before = animelogon::log::Path();
    animelogon::log::Open(log);
    {
        Presenter presenter;
        CHECK(presenter.UseDevice(d11.Get()));
        CHECK(!presenter.DeviceLost() && presenter.RemovedReason() == S_OK);
        d12->RemoveDevice();
        // The device may say it was removed only a moment after it was asked to be.
        for (const ULONGLONG until = GetTickCount64() + 10000; d12->GetDeviceRemovedReason() == S_OK && GetTickCount64() < until;) Sleep(10);
        CHECK(presenter.DeviceLost());
        CHECK(FAILED(presenter.RemovedReason()));
        CHECK(presenter.DeviceLost());  // asked again: still lost, not said again
        std::printf("      removed reason: %ls\n", gpu::RemovedReason(presenter.RemovedReason()).c_str());
        const std::string said = ReadAll(log);
        const std::string expected = "present: the graphics device is lost; its removed reason is " +
                                     animelogon::ToUtf8(gpu::RemovedReason(presenter.RemovedReason()));
        CHECK(said.find(expected) != std::string::npos);
        CHECK(said.find(expected) == said.rfind(expected));
        // A device made afresh starts with no reason.
        presenter.ReleaseDevice();
        CHECK(presenter.RemovedReason() == S_OK);
    }
    animelogon::log::Open(before);
    animelogon::paths::UseSandbox(L"");
    DeleteFileW(log.c_str());
    RemoveDirectoryW(box.c_str());
}

// The lock screen's loop turns several times a second. A turn more than a second after the one before
// is the machine having stopped in between: what goes without a frame starts its count again then.
TEST(ATurnLongAfterTheOneBeforeIsTheMachineStopping) {
    stallclock::Looks looks;
    ULONGLONG now = 700000, gap = 0;
    CHECK(!looks.After(now, &gap));  // the first look has nothing before it
    for (int i = 0; i < 100; ++i) CHECK(!looks.After(now += 16, &gap));
    // A busy turn of most of a second is no stop.
    CHECK(!looks.After(now += stallclock::kAwayMs, &gap));
    CHECK(gap == 0);
    // A virtual machine's host taking a screenshot of a wall of displays held every thread 3.4 s.
    CHECK(looks.After(now += 3400, &gap));
    CHECK(gap == 3400);
    CHECK(!looks.After(now += 16));
    // Nothing expected meanwhile (the display dark, the screen not up): the gap after is not measured.
    looks.Forget();
    CHECK(!looks.After(now += 60000));
    // A clock that did not move on is no gap.
    CHECK(!looks.After(now));
}

// The scenes' rule over it: a scene that drew last just before the machine stopped is not stopped for
// the seconds the machine was, but is for two seconds without a frame after it came back.
TEST(AStoppedMachineIsNotCountedAgainstAScene) {
    constexpr ULONGLONG kMost = 2000;  // what a running scene is allowed without a new frame (scenes.cpp)
    stallclock::Looks looks;
    ULONGLONG now = 900000, last = now;  // its last frame
    const auto stalled = [&] {
        if (looks.After(now)) last = now;
        return now - last > kMost;
    };
    for (int i = 0; i < 30; ++i, now += 16) CHECK(!stalled());
    now += 3400;  // the machine stopped, the scene with it
    CHECK(!stalled());
    // Back, and the scene draws nothing more: stopped once two seconds have passed since.
    const ULONGLONG back = now;
    bool stopped = false;
    for (now += 16; now <= back + kMost + 100 && !stopped; now += 16) {
        stopped = stalled();
        if (stopped) CHECK(now - back > kMost);
    }
    CHECK(stopped);
    // Without the rule, the 3.9 s since its last frame had stopped it the moment the machine came back.
    CHECK(back - 900000 > kMost);
}
