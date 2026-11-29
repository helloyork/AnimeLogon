// A plugin's engine as a child process (animelogon/pluginhost.h), against fake_engine.cpp: the wire,
// frames with and without a front layer, the values, the wake and the takeover, and engines that
// fail -- no device, no frames, no answer, a frame thread that stops. On WARP.
#include "check.h"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/pluginhost.h"
#include "animelogon/pluginpreview.h"
#include "animelogon/secure.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace {

ComPtr<ID3D11Device> Warp() {
    ComPtr<ID3D11Device> device;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                      &device, nullptr, nullptr);
    return device;
}

plugin::Launch FakeLaunch(const wchar_t *behave) {
    plugin::Launch l;
    l.exe = ANIMELOGON_FAKE_ENGINE;
    l.package = l.exe.substr(0, l.exe.find_last_of(L"\\/"));
    l.width = 64;
    l.height = 32;
    l.values = "room-a=on\nvolume=80\n";
    l.extra = std::wstring(L"--behave ") + behave;
    return l;
}

// Waits up to `ms` for `done`, taking frames meanwhile.
template <class F> bool Within(plugin::Engine &e, DWORD ms, F done) {
    for (const ULONGLONG end = GetTickCount64() + ms; GetTickCount64() < end; Sleep(5)) {
        e.Poll();
        if (done()) return true;
    }
    return done();
}

// The texel at (0, 0) of a view's texture, BGRA.
uint32_t TexelOf(ID3D11Device *device, ID3D11ShaderResourceView *view) {
    if (!view) return 0;
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource.As(&texture))) return 0;
    D3D11_TEXTURE2D_DESC d{};
    texture->GetDesc(&d);
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return 0;
    context->CopyResource(staging.Get(), texture.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return 0;
    const uint32_t texel = *static_cast<const uint32_t *>(m.pData);
    context->Unmap(staging.Get(), 0);
    return texel;
}

}  // namespace

TEST(PluginEngineHandsOverFramesAndTheScreen) {
    const ComPtr<ID3D11Device> device = Warp();
    CHECK(device);
    if (!device) return;
    plugin::Engine e;
    std::wstring why;
    CHECK(e.Start(device.Get(), FakeLaunch(L"front"), &why));
    CHECK(why.empty());
    CHECK(e.Started() && e.pid() != 0 && e.width() == 64 && e.height() == 32);
    // Frames come, each with its front layer; the values went across.
    CHECK(Within(e, 15000, [&] { return e.taken() >= 3; }));
    CHECK(e.state() == pluginipc::kFrames && e.frames() >= 3);
    CHECK(e.Back() && e.Front());
    const uint32_t back = TexelOf(device.Get(), e.Back());
    CHECK(((back >> 8) & 0xff) == 0x40 && ((back >> 16) & 0xff) == 0x80 && (back >> 24) == 0xff);
    CHECK(TexelOf(device.Get(), e.Front()) == 0x80600000u);
    CHECK(e.room() == "room-a=on");
    const LONG beat = e.heartbeat();
    CHECK(Within(e, 2000, [&] { return e.heartbeat() > beat; }));
    // Woken, it takes the screen over, then leaves by itself as the screen goes by.
    CHECK(!e.TookOver());
    e.Wake();
    CHECK(Within(e, 2000, [&] { return e.TookOver(); }));
    DWORD code = 99;
    CHECK(Within(e, 5000, [&] { return e.Exited(&code); }));
    CHECK(code == pluginipc::kExitDismissed);
    CHECK(plugin::DescribeExit(code) == L"3, woken and gone by");
}

TEST(PluginEngineWithoutAFrontLayer) {
    const ComPtr<ID3D11Device> device = Warp();
    if (!device) return;
    plugin::Engine e;
    std::wstring why;
    CHECK(e.Start(device.Get(), FakeLaunch(L"frames"), &why));
    CHECK(Within(e, 15000, [&] { return e.taken() >= 2; }));
    CHECK(e.Back() && !e.Front());
    // Told to stop, it goes; nothing of it is left.
    const DWORD pid = e.pid();
    e.Stop(5000);
    CHECK(!e.Started() && !e.Back());
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    CHECK(!h || WaitForSingleObject(h, 0) == WAIT_OBJECT_0);
    if (h) CloseHandle(h);
}

TEST(PluginEngineFailuresAreSeen) {
    const ComPtr<ID3D11Device> device = Warp();
    if (!device) return;
    std::wstring why;
    {
        // No device: it leaves with 2, and never drew.
        plugin::Engine e;
        CHECK(e.Start(device.Get(), FakeLaunch(L"nodevice"), &why));
        DWORD code = 99;
        CHECK(Within(e, 10000, [&] { return e.Exited(&code); }));
        CHECK(code == pluginipc::kExitNoDevice && !e.Back());
    }
    {
        // Alive and beating, but no frame.
        plugin::Engine e;
        CHECK(e.Start(device.Get(), FakeLaunch(L"silent"), &why));
        const LONG beat = e.heartbeat();
        CHECK(Within(e, 5000, [&] { return e.heartbeat() > beat + 3; }));
        CHECK(e.taken() == 0 && !e.Back() && !e.Exited());
    }
    {
        // A wake it never answers: it stays as it was.
        plugin::Engine e;
        CHECK(e.Start(device.Get(), FakeLaunch(L"notakeover"), &why));
        CHECK(Within(e, 15000, [&] { return e.taken() >= 1; }));
        e.Wake();
        CHECK(!Within(e, 600, [&] { return e.TookOver(); }));
    }
    {
        // Taken over, and then its frame thread stops: alive, no heartbeat. Ended by Kill.
        plugin::Engine e;
        CHECK(e.Start(device.Get(), FakeLaunch(L"hang"), &why));
        CHECK(Within(e, 15000, [&] { return e.taken() >= 1; }));
        e.Wake();
        CHECK(Within(e, 2000, [&] { return e.TookOver(); }));
        const LONG beat = e.heartbeat();
        Sleep(300);
        CHECK(e.heartbeat() == beat && !e.Exited());
        const DWORD pid = e.pid();
        e.Kill();
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
        CHECK(!h || WaitForSingleObject(h, 2000) == WAIT_OBJECT_0);
        if (h) CloseHandle(h);
    }
    {
        // Taken over, and back at its idle picture with nobody there: it says so, beats on, and leaves
        // with 0 once stopped.
        plugin::Engine e;
        CHECK(e.Start(device.Get(), FakeLaunch(L"idle"), &why));
        CHECK(Within(e, 15000, [&] { return e.taken() >= 1; }));
        e.Wake();
        CHECK(Within(e, 2000, [&] { return e.TookOver(); }));
        CHECK(Within(e, 3000, [&] { return e.state() == pluginipc::kIdle; }));
        const LONG beat = e.heartbeat();
        CHECK(Within(e, 2000, [&] { return e.heartbeat() > beat + 3; }) && !e.Exited());
        const DWORD pid = e.pid();
        HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        e.Stop(2000);
        DWORD code = 99;
        CHECK(h && WaitForSingleObject(h, 2000) == WAIT_OBJECT_0 && GetExitCodeProcess(h, &code) && code == pluginipc::kExitNotWoken);
        if (h) CloseHandle(h);
    }
    {
        // A program that is not there is not started.
        plugin::Engine e;
        plugin::Launch l = FakeLaunch(L"frames");
        l.exe += L".missing.exe";
        CHECK(!e.Start(device.Get(), l, &why) && !why.empty() && !e.Started());
        // Nor with values longer than the wire holds, or no size.
        l = FakeLaunch(L"frames");
        l.values.assign(pluginipc::kValuesMax + 1, 'x');
        CHECK(!e.Start(device.Get(), l, &why));
        l = FakeLaunch(L"frames");
        l.width = 0;
        CHECK(!e.Start(device.Get(), l, &why));
    }
}

// Prepare mode (overlay/src/pluginstills.h): no device and no textures. The still's size, whether to
// move on to another room and where the still goes reach the engine; it says the room queued and its
// revision, which moves on only with an advance.
TEST(PluginEnginePreparesTheNextRoom) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring dir = std::wstring(temp) + L"animelogon-prepare-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    struct Result {
        bool started = false, exited = false;
        DWORD code = 99;
        LONG state = -1, revision = -1;
        std::string room;
        uint64_t bytes = 0;
    };
    auto prepare = [&](bool advance, const wchar_t *behave) {
        Result r;
        plugin::Engine e;
        plugin::Launch l = FakeLaunch(behave);
        l.mode = pluginipc::Mode::Prepare;
        l.state = dir + L"\\state";
        l.stillOut = dir + L"\\still.bmp";
        l.advance = advance;
        DeleteFileW(l.stillOut.c_str());
        std::wstring why;
        r.started = e.Start(nullptr, l, &why);
        r.exited = r.started && Within(e, 10000, [&] { return e.Exited(&r.code); });
        r.state = e.state();
        r.revision = e.roomRevision();
        r.room = e.room();
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (GetFileAttributesExW(l.stillOut.c_str(), GetFileExInfoStandard, &a))
            r.bytes = (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
        CHECK(!e.Back() && !e.Front());
        return r;
    };
    const uint64_t full = 54 + 64 * 32 * 4;
    // The first call queues a room even without an advance.
    Result r = prepare(false, L"frames");
    CHECK(r.started && r.exited && r.code == 0 && r.state == pluginipc::kPrepared);
    CHECK(r.revision == 1 && r.room == "room-1" && r.bytes == full);
    // Keep: the same room.
    r = prepare(false, L"frames");
    CHECK(r.code == 0 && r.revision == 1 && r.room == "room-1" && r.bytes == full);
    // Advance: another.
    r = prepare(true, L"frames");
    CHECK(r.code == 0 && r.state == pluginipc::kPrepared && r.revision == 2 && r.room == "room-2" && r.bytes == full);
    // An engine that leaves without saying it prepared, or writes another size, is seen as such.
    r = prepare(false, L"unprepared");
    CHECK(r.exited && r.code == 0 && r.state != pluginipc::kPrepared);
    r = prepare(false, L"badstill");
    CHECK(r.code == 0 && r.bytes == 54 + 32 * 32 * 4);
    DeleteFileW((dir + L"\\still.bmp").c_str());
    secure::RemoveTree(dir);
}

// The settings app's preview (pluginpreview.h): the frames read back as canonical bitmaps, the newest
// again while no new one has come, values while it runs, and a program that leaves seen as failed.
TEST(PluginPreviewReadsFramesBack) {
    ComPtr<ID3D11Device> device = Warp();
    CHECK(device != nullptr);
    if (!device) return;
    plugin::Preview preview;
    std::wstring why;
    std::vector<uint8_t> bmp;
    CHECK(!preview.Frame(&bmp, &why) && preview.Failed(&why));  // not open
    CHECK(preview.Start(device.Get(), FakeLaunch(L"frames"), &why));
    bool got = false;
    for (const ULONGLONG end = GetTickCount64() + 10000; !got && GetTickCount64() < end; Sleep(10)) got = preview.Frame(&bmp, &why);
    CHECK(got && bmp.size() == bitmap::kHeaderBytes + 64 * 32 * 4);
    CHECK(bitmap::IsCanonical(bmp.data(), bmp.size(), bmp.size()));
    // A pixel as the fake engine draws it: BGRA (frame, 0x40, 0x80, 255).
    if (bmp.size() > bitmap::kHeaderBytes + 4) {
        CHECK(bmp[bitmap::kHeaderBytes + 1] == 0x40 && bmp[bitmap::kHeaderBytes + 2] == 0x80 && bmp[bitmap::kHeaderBytes + 3] == 255);
    }
    std::vector<uint8_t> again;
    CHECK(preview.Frame(&again, &why) && again.size() == bmp.size());
    preview.SetValues("room-a=off\nvolume=20\n");
    preview.SetPhase(pluginipc::Phase::Credential);
    CHECK(!preview.Failed(&why) && preview.Frame(&again, &why));
    // A program that cannot draw is failed, and the exit says why.
    plugin::Preview gone;
    CHECK(gone.Start(device.Get(), FakeLaunch(L"nodevice"), &why));
    bool failed = false;
    for (const ULONGLONG end = GetTickCount64() + 10000; !failed && GetTickCount64() < end; Sleep(10)) failed = gone.Failed(&why);
    CHECK(failed && why.find(L"no graphics device") != std::wstring::npos && !gone.Frame(&bmp, &why));
}
