// A plugin's engine as a child process (animelogon/pluginhost.h), against fake_engine.cpp: the wire,
// frames with and without a front layer, the values, the wake and the takeover, and engines that
// fail -- no device, no frames, no answer, a frame thread that stops. On WARP.
#include "check.h"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdio>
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

// The texel at (x, 0) of a view's texture, BGRA.
uint32_t TexelOf(ID3D11Device *device, ID3D11ShaderResourceView *view, size_t x = 0) {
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
    const uint32_t texel = static_cast<const uint32_t *>(m.pData)[x];
    context->Unmap(staging.Get(), 0);
    return texel;
}

// A preview's newest frame, copied into `out`.
bool Take(plugin::Preview &preview, plugin::Layers *out, std::wstring *why) {
    const plugin::Layers *frame = preview.Frame(nullptr, why);
    if (frame) *out = *frame;
    return frame != nullptr;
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
    // Woken, it takes the screen over, then leaves by itself as the screen goes by. It knows nothing
    // of the components handed to it, so it does not say it draws them.
    CHECK(!e.TookOver());
    CHECK(e.furniture() == -1);
    e.Wake();
    CHECK(Within(e, 2000, [&] { return e.TookOver(); }));
    CHECK(!e.HasFurniture());
    DWORD code = 99;
    CHECK(Within(e, 5000, [&] { return e.Exited(&code); }));
    CHECK(code == pluginipc::kExitDismissed);
    CHECK(plugin::DescribeExit(code) == L"3, woken and gone by");
    // This one leaves 300 ms after the takeover, before a lock screen's half-second fade is over:
    // an end as it should be, not a failure.
    CHECK(plugin::LeftAsItMay(code));
}

// An engine built as a console program gets no console window: started from the settings app, which has
// no console, each preview would otherwise open one on the person's desktop. Seen here as the engine not
// sharing the test program's console, which it would without CREATE_NO_WINDOW -- whether or not that
// console shows a window where the tests run.
TEST(PluginEngineOpensNoConsoleWindow) {
    const ComPtr<ID3D11Device> device = Warp();
    CHECK(device);
    if (!device) return;
    plugin::Engine e;
    std::wstring why;
    CHECK(e.Start(device.Get(), FakeLaunch(L"console"), &why));
    CHECK(Within(e, 15000, [&] { return e.taken() >= 1; }));
    CHECK(e.room() == "shared=0");
    e.Stop(1000);
}

// The output device chosen in the sound settings goes across (pluginipc.h Command::soundDevice), for the
// engine's sound to play where AnimeLogon's does; none chosen, or an id too long for the wire, is empty.
TEST(PluginEngineIsToldTheChosenOutputDevice) {
    const ComPtr<ID3D11Device> device = Warp();
    CHECK(device);
    if (!device) return;
    const auto told = [&](const std::wstring &chosen) {
        plugin::Engine e;
        std::wstring why;
        plugin::Launch l = FakeLaunch(L"device");
        l.soundDevice = chosen;
        std::string room;
        if (e.Start(device.Get(), l, &why) && Within(e, 15000, [&] { return e.taken() >= 1; })) room = e.room();
        e.Stop(1000);
        return room;
    };
    CHECK(told(L"{0.0.0.00000000}.{3c178884-9dba-4cad-8a15-b3a64dfe28f5}") ==
          "device={0.0.0.00000000}.{3c178884-9dba-4cad-8a15-b3a64dfe28f5}");
    CHECK(told(L"") == "device=");
    CHECK(told(std::wstring(pluginipc::kSoundDeviceMax - 1, L'a')).rfind("device=aaaa", 0) == 0);
    CHECK(told(std::wstring(pluginipc::kSoundDeviceMax, L'a')) == "device=");
}

// Woken, the host hands the engine its components on the furniture texture (pluginipc.h
// Command::furniture), drawn just before the wake; an engine that draws them takes them and says so
// before it takes over, so the lock screen can go at once.
TEST(PluginEngineTakesTheComponentsAtTheWake) {
    const ComPtr<ID3D11Device> device = Warp();
    CHECK(device);
    if (!device) return;
    for (const bool drawn : {true, false}) {
        plugin::Engine e;
        std::wstring why;
        CHECK(e.Start(device.Get(), FakeLaunch(L"furnished"), &why));
        CHECK(Within(e, 15000, [&] { return e.taken() >= 2; }));
        struct Drew {
            ID3D11Device *device;
            UINT width = 0, height = 0;
        } drew{device.Get()};
        // The components, as the presenter would draw them: here a premultiplied grey, over the cleared texture.
        auto draw = [](IDXGISurface *surface, UINT width, UINT height, int, void *context) {
            auto *d = static_cast<Drew *>(context);
            d->width = width;
            d->height = height;
            ComPtr<ID3D11Texture2D> t;
            ComPtr<ID3D11RenderTargetView> rtv;
            ComPtr<ID3D11DeviceContext> c;
            if (FAILED(surface->QueryInterface(IID_PPV_ARGS(&t))) || FAILED(d->device->CreateRenderTargetView(t.Get(), nullptr, &rtv))) return;
            d->device->GetImmediateContext(&c);
            const float grey[4] = {0x30 / 255.f, 0x30 / 255.f, 0x30 / 255.f, 0x60 / 255.f};
            c->ClearRenderTargetView(rtv.Get(), grey);
        };
        CHECK(e.furniture() == -1);
        if (drawn) e.Wake(draw, &drew);
        else e.Wake();
        CHECK(Within(e, 3000, [&] { return e.TookOver(); }));
        CHECK(e.HasFurniture() && e.furniture() == 1000);
        CHECK(e.room() == (drawn ? "furniture=60303030" : "furniture=00000000"));
        if (drawn) CHECK(drew.width == 64 && drew.height == 32);
        DWORD code = 99;
        CHECK(Within(e, 5000, [&] { return e.Exited(&code); }) && code == pluginipc::kExitDismissed);
    }
}

// A plugin whose picture has layers (plugin.h <layers>): its frames come with how far each covers them when
// that is asked for, and the components under each layer are handed over apart at the wake.
TEST(PluginEngineSaysWhatItsLayersCover) {
    const ComPtr<ID3D11Device> device = Warp();
    CHECK(device);
    if (!device) return;
    std::wstring why;
    {
        plugin::Engine e;
        plugin::Launch l = FakeLaunch(L"layers");
        l.layers = 2;
        l.under = 1 << 1;
        CHECK(e.Start(device.Get(), l, &why));
        CHECK(Within(e, 15000, [&] { return e.taken() >= 2; }));
        CHECK(e.Back() && !e.Front() && e.Cover() && !e.Cover(1) && TexelOf(device.Get(), e.Cover()) == 0);
        struct Drew {
            ID3D11Device *device;
            std::vector<int> under;
        } drew{device.Get()};
        e.Wake([](IDXGISurface *surface, UINT, UINT, int under, void *context) {
            auto *d = static_cast<Drew *>(context);
            d->under.push_back(under);
            ComPtr<ID3D11Texture2D> t;
            ComPtr<ID3D11RenderTargetView> rtv;
            ComPtr<ID3D11DeviceContext> c;
            if (FAILED(surface->QueryInterface(IID_PPV_ARGS(&t))) || FAILED(d->device->CreateRenderTargetView(t.Get(), nullptr, &rtv))) return;
            d->device->GetImmediateContext(&c);
            const float colour[4] = {under < 0 ? 1.0f : 0.0f, 0, under == 1 ? 1.0f : 0.0f, 1};
            c->ClearRenderTargetView(rtv.Get(), colour);
        }, &drew);
        CHECK(Within(e, 3000, [&] { return e.TookOver(); }));
        CHECK(drew.under == (std::vector<int>{1, -1}));
        CHECK(e.HasFurniture() && e.room() == "under=-,ff0000ff over=ffff0000");
    }
    {
        // With more layers than a texture has channels, the rest come in a second one, frame after frame.
        plugin::Engine e;
        plugin::Launch l = FakeLaunch(L"layers");
        l.layers = 5;
        l.under = 1 << 4;
        CHECK(e.Start(device.Get(), l, &why));
        CHECK(Within(e, 15000, [&] { return e.taken() >= 4; }));
        CHECK(e.Back() && !e.Front() && e.Cover() && e.Cover(1));
        CHECK(TexelOf(device.Get(), e.Cover()) == 0 && TexelOf(device.Get(), e.Cover(1)) == 0);
        CHECK(TexelOf(device.Get(), e.Cover(), 63) == 0xffffffffu && TexelOf(device.Get(), e.Cover(1), 63) == 0x00ff0000u);
        std::vector<int> under;
        e.Wake([](IDXGISurface *, UINT, UINT, int at, void *context) { static_cast<std::vector<int> *>(context)->push_back(at); }, &under);
        CHECK(Within(e, 3000, [&] { return e.TookOver(); }));
        CHECK(under == (std::vector<int>{4, -1}));
    }
    {
        // Nothing lies under a layer: no cover is asked for, and none drawn.
        plugin::Engine e;
        CHECK(e.Start(device.Get(), FakeLaunch(L"layers"), &why));
        CHECK(Within(e, 15000, [&] { return e.taken() >= 2; }));
        CHECK(e.Back() && !e.Front() && !e.Cover());
    }
}

TEST(PluginEngineIsToldThatTheScreenComesBackOverIt) {
    const ComPtr<ID3D11Device> device = Warp();
    if (!device) return;
    plugin::Engine e;
    std::wstring why;
    e.ComeBackOver(true);  // none started: nothing to tell
    CHECK(e.Start(device.Get(), FakeLaunch(L"covered"), &why));
    CHECK(Within(e, 15000, [&] { return e.taken() >= 1; }));
    e.Wake();
    CHECK(Within(e, 15000, [&] { return e.TookOver() && e.room() == "covering=0"; }));
    e.ComeBackOver(true);
    CHECK(Within(e, 15000, [&] { return e.room() == "covering=1"; }));
    // The screen went again before it was whole: the engine has the password screen as before.
    e.ComeBackOver(false);
    CHECK(Within(e, 15000, [&] { return e.room() == "covering=0"; }));
    DWORD code = 0;
    CHECK(!e.Exited(&code));
    e.ComeBackOver(true);
    e.AskToStop();
    CHECK(Within(e, 15000, [&] { return e.Exited(&code); }));
    CHECK(code == pluginipc::kExitDismissed);
}

TEST(PluginEngineExitCodesAfterATakeover) {
    CHECK(plugin::LeftAsItMay(pluginipc::kExitDismissed));
    CHECK(plugin::LeftAsItMay(pluginipc::kExitNotWoken));
    CHECK(!plugin::LeftAsItMay(pluginipc::kExitNoDevice));
    CHECK(!plugin::LeftAsItMay(pluginipc::kExitBadCall));
    CHECK(!plugin::LeftAsItMay(1));
    CHECK(!plugin::LeftAsItMay(0xC0000005u));
}

TEST(PluginEngineMayLeaveWithAScreenNobodyWoke) {
    CHECK(plugin::MayHaveLeftWithTheScreen(pluginipc::kExitNotWoken, false, false));
    // With the logon screen still in front, or woken, leaving is a failure.
    CHECK(!plugin::MayHaveLeftWithTheScreen(pluginipc::kExitNotWoken, false, true));
    CHECK(!plugin::MayHaveLeftWithTheScreen(pluginipc::kExitNotWoken, true, false));
    for (const DWORD code : {pluginipc::kExitNoDevice, pluginipc::kExitDismissed, pluginipc::kExitBadCall, (DWORD)1, (DWORD)0xC0000005u})
        CHECK(!plugin::MayHaveLeftWithTheScreen(code, false, false));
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
        // The same, said by a setting instead of --behave: how a test plugin picks it in a VM.
        plugin::Engine e;
        plugin::Launch l = FakeLaunch(L"frames");
        l.extra.clear();
        l.values = "room-a=on\nbehave=nodevice\n";
        CHECK(e.Start(device.Get(), l, &why));
        DWORD code = 99;
        CHECK(Within(e, 10000, [&] { return e.Exited(&code); }));
        CHECK(code == pluginipc::kExitNoDevice);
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
// revision, which moves on only with an advance, and whether it wants the room drawn again.
TEST(PluginEnginePreparesTheNextRoom) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring dir = std::wstring(temp) + L"animelogon-prepare-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    struct Result {
        bool started = false, exited = false;
        DWORD code = 99;
        LONG state = -1, revision = -1;
        uint32_t again = 1;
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
        r.again = e.prepareAgainMs();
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
    CHECK(r.revision == 1 && r.room == "room-1" && r.bytes == full && r.again == 0);
    // Keep: the same room. An engine may ask for it drawn again later.
    r = prepare(false, L"again");
    CHECK(r.code == 0 && r.state == pluginipc::kPrepared && r.revision == 1 && r.again == 90000);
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

// Host mode given somewhere to write (Launch::stillOut): the engine says each fresh still it writes on
// the lock screen (pluginipc.h Status::stillSequence) with its revision and room, and the file holds
// the newest whole. Given nowhere, it says none.
TEST(PluginEngineWritesFreshStillsOnTheLockScreen) {
    const ComPtr<ID3D11Device> device = Warp();
    CHECK(device);
    if (!device) return;
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring dir = std::wstring(temp) + L"animelogon-hoststill-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    plugin::Launch l = FakeLaunch(L"stills");
    l.stillOut = dir + L"\\host-still.bmp";
    DeleteFileW(l.stillOut.c_str());
    plugin::Engine e;
    std::wstring why;
    CHECK(e.Start(device.Get(), l, &why));
    LONG sequence = 0, revision = 0;
    std::string room;
    CHECK(!e.HostStill(&sequence, &revision, &room));
    CHECK(Within(e, 15000, [&] { return e.HostStill(&sequence, &revision, &room); }));
    CHECK(sequence == 2 && revision == 7 && room == "lit-7");
    std::vector<uint8_t> bytes;
    FILE *f = nullptr;
    if (!_wfopen_s(&f, l.stillOut.c_str(), L"rb") && f) {
        bytes.resize(64 * 1024);
        bytes.resize(fread(bytes.data(), 1, bytes.size(), f));
        fclose(f);
    }
    CHECK(bytes.size() == 54 + 64 * 32 * 4);
    CHECK(bytes.size() > 57 && bytes[54] == 7 && bytes[55] == 0x40 && bytes[56] == 0x80 && bytes[57] == 255);
    // The second, later: another sequence, revision and room.
    CHECK(Within(e, 15000, [&] { return e.HostStill(&sequence, &revision, &room) && sequence == 4; }));
    CHECK(revision == 8 && room == "lit-8");
    // Woken, it takes over as ever.
    e.Wake();
    CHECK(Within(e, 2000, [&] { return e.TookOver(); }));
    e.Stop(1000);

    plugin::Engine nowhere;
    CHECK(nowhere.Start(device.Get(), FakeLaunch(L"stills"), &why));
    CHECK(Within(nowhere, 15000, [&] { return nowhere.taken() >= 40; }));
    CHECK(!nowhere.HostStill(&sequence, &revision, &room));
    nowhere.Stop(1000);
    secure::RemoveTree(dir);
}

// The settings app's preview (pluginpreview.h): the frames read back, the newest again while no new
// one has come, values while it runs, and a program that leaves seen as failed.
TEST(PluginPreviewReadsFramesBack) {
    ComPtr<ID3D11Device> device = Warp();
    CHECK(device != nullptr);
    if (!device) return;
    plugin::Preview preview;
    std::wstring why;
    plugin::Layers f;
    CHECK(!Take(preview, &f, &why) && preview.Failed(&why));  // not open
    CHECK(preview.Start(device.Get(), FakeLaunch(L"frames"), &why));
    bool got = false;
    for (const ULONGLONG end = GetTickCount64() + 10000; !got && GetTickCount64() < end; Sleep(10)) got = Take(preview, &f, &why);
    CHECK(got && f.width == 64 && f.height == 32 && f.back.size() == 64 * 32 * 4 && f.front.empty() && f.current);
    // A pixel as the fake engine draws it: BGRA (frame, 0x40, 0x80, 255).
    if (f.back.size() >= 4) CHECK(f.back[1] == 0x40 && f.back[2] == 0x80 && f.back[3] == 255);
    plugin::Layers again;
    CHECK(Take(preview, &again, &why) && again.back.size() == f.back.size());
    preview.SetValues("room-a=off\nvolume=20\n");
    preview.SetPhase(pluginipc::Phase::Credential);
    CHECK(!preview.Failed(&why) && Take(preview, &again, &why));
    // A program that cannot draw is failed, and the exit says why.
    plugin::Preview gone;
    CHECK(gone.Start(device.Get(), FakeLaunch(L"nodevice"), &why));
    bool failed = false;
    for (const ULONGLONG end = GetTickCount64() + 10000; !failed && GetTickCount64() < end; Sleep(10)) failed = gone.Failed(&why);
    CHECK(failed && why.find(L"no graphics device") != std::wstring::npos && !gone.Frame(nullptr, &why));
}

// The preview's two pictures: on the lock screen the characters come again alone in the front; on
// the sign-in screen the back is the characters over nothing and there is no front, from the frames
// drawn once the program was told.
TEST(PluginPreviewShowsTheSignInScreen) {
    ComPtr<ID3D11Device> device = Warp();
    CHECK(device != nullptr);
    if (!device) return;
    plugin::Preview preview;
    std::wstring why;
    plugin::Layers f;
    CHECK(preview.Start(device.Get(), FakeLaunch(L"preview"), &why));
    bool got = false;
    for (const ULONGLONG end = GetTickCount64() + 10000; !got && GetTickCount64() < end; Sleep(10))
        got = Take(preview, &f, &why) && !f.front.empty();
    CHECK(got && f.front.size() == f.back.size() && f.current);
    // The front as the fake engine draws it: (0, 0, 0x60, 0x80), premultiplied, over an opaque back.
    if (got) CHECK(f.front[0] == 0 && f.front[1] == 0 && f.front[2] == 0x60 && f.front[3] == 0x80 && f.back[3] == 255);
    const pluginipc::Rect mock[] = {{4, 5, 6, 7}};
    preview.SetPhase(pluginipc::Phase::Credential, mock, 1);
    // The frame shown when the phase changes was drawn before it.
    CHECK(Take(preview, &f, &why) && !f.current);
    bool signIn = false;
    for (const ULONGLONG end = GetTickCount64() + 10000; !signIn && GetTickCount64() < end; Sleep(10))
        signIn = Take(preview, &f, &why) && f.current;
    CHECK(signIn && f.front.empty());
    const size_t inside = ((size_t)8 * 64 + 16) * 4;
    if (signIn && f.back.size() > inside + 3) {
        CHECK(f.back[0] == 0 && f.back[3] == 0);  // nothing at (0, 0)
        CHECK(f.back[inside] == 0x20 && f.back[inside + 1] == 0x30 && f.back[inside + 2] == 0x40 && f.back[inside + 3] == 0x80);
    }
    // Back on the lock screen, the front comes back.
    preview.SetPhase(pluginipc::Phase::Lock);
    bool lock = false;
    for (const ULONGLONG end = GetTickCount64() + 10000; !lock && GetTickCount64() < end; Sleep(10))
        lock = Take(preview, &f, &why) && f.current && !f.front.empty() && f.back[3] == 255;
    CHECK(lock);
}

// Where the theme puts a plugin's parts reaches its program, which says where it draws them: those of
// the page shown, at their boxes where the theme places them, and where it likes otherwise.
TEST(PluginPreviewTellsWhereItsPartsAre) {
    ComPtr<ID3D11Device> device = Warp();
    CHECK(device != nullptr);
    if (!device) return;
    plugin::Launch l = FakeLaunch(L"preview");
    pluginipc::Part placed, own;
    strcpy_s(placed.id, "character");
    placed.page = (uint32_t)pluginipc::Phase::Credential;
    placed.flags = pluginipc::kPartPlaced;
    placed.box = {10, 20, 30, 40};
    strcpy_s(own.id, "partner");
    own.kind = 1;
    own.page = (uint32_t)pluginipc::Phase::Credential;
    l.parts = {placed, own};
    plugin::Preview preview;
    std::wstring why;
    plugin::Layers f;
    CHECK(preview.Start(device.Get(), l, &why));
    preview.SetParts(l.parts);
    const auto same = [](const pluginipc::Rect &a, const pluginipc::Rect &b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; };
    // On the lock screen neither is drawn.
    bool lock = false;
    for (const ULONGLONG end = GetTickCount64() + 10000; !lock && GetTickCount64() < end; Sleep(10))
        lock = Take(preview, &f, &why) && f.current;
    CHECK(lock && f.drawn[0].w == 0 && f.drawn[1].w == 0);
    preview.SetPhase(pluginipc::Phase::Credential);
    bool both = false;
    for (const ULONGLONG end = GetTickCount64() + 10000; !both && GetTickCount64() < end; Sleep(10))
        both = Take(preview, &f, &why) && f.current && same(f.drawn[0], {10, 20, 30, 40}) && same(f.drawn[1], {110, 50, 40, 80});
    CHECK(both);
    CHECK(f.drawn[2].w == 0);
    // Moved, it is drawn where it went.
    placed.box = {12, 22, 30, 40};
    preview.SetParts({placed, own});
    bool moved = false;
    for (const ULONGLONG end = GetTickCount64() + 10000; !moved && GetTickCount64() < end; Sleep(10))
        moved = Take(preview, &f, &why) && same(f.drawn[0], {12, 22, 30, 40});
    CHECK(moved);
}

// What a preview tells its program -- the phase, the stand-in controls and the pointer -- reaches it
// as pluginipc.h says.
TEST(PluginEngineTakesThePhaseAndThePointer) {
    ComPtr<ID3D11Device> device = Warp();
    CHECK(device != nullptr);
    if (!device) return;
    plugin::Engine e;
    std::wstring why;
    plugin::Launch l = FakeLaunch(L"preview");
    l.mode = pluginipc::Mode::Preview;
    CHECK(e.Start(device.Get(), l, &why));
    CHECK(Within(e, 10000, [&] { return e.room().rfind("phase=0 mocks=0", 0) == 0; }));
    const pluginipc::Rect mock[] = {{4, 5, 6, 7}, {1, 1, 2, 2}};
    e.SetPhase(pluginipc::Phase::Credential, mock, 2);
    e.Point(10, 11, true);
    std::string said;
    CHECK(Within(e, 10000, [&] { return (said = e.room()) == "phase=1 mocks=2 mock0=4,5,6,7 point=10,11,1"; }));
    if (said != "phase=1 mocks=2 mock0=4,5,6,7 point=10,11,1") printf("    the engine says: %s\n", said.c_str());
    e.Point(-1, -1, false);
    CHECK(Within(e, 10000, [&] { return e.room() == "phase=1 mocks=2 mock0=4,5,6,7 point=-1,-1,0"; }));
    e.Stop();
}
