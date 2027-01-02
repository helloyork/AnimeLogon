// A stand-in for a plugin's engine, for pluginhost_tests.cpp: it speaks the wire of
// animelogon/pluginipc.h and does what `--behave` says, without drawing anything but flat colours
// and without a window.
//   frames      frames into back alone; woken, takes over, then leaves with 3 a moment later
//   front       the same, each frame with a front layer
//   preview     as front on the lock screen; in the credential phase, its back is transparent but for
//               the rectangle (16, 8)-(48, 24) of (0x20, 0x30, 0x40, 0x80) premultiplied, with no
//               front, and its room says "phase=<phase> mocks=<count> mock0=<x>,<y>,<w>,<h>
//               point=<x>,<y>,<down>"
//   silent      beats, never draws
//   nodevice    leaves with 2 at once
//   notakeover  draws, and never answers a wake
//   hang        draws; woken, takes over and its frame thread stops (no heartbeat), alive
//   idle        draws; woken, takes over, and a moment later is back at its idle picture (kIdle),
//               beating until it is stopped, then leaves with 0
//   covered     draws; woken, takes over and has the password screen until it is stopped, its room
//               "covering=<Command::covering>", then leaves with 3
//   furnished   as frames; woken, it takes the components it is handed (Command::furniture), says
//               "furniture=<the first texel, BGRA as 8 hex digits>" in its room, and that it draws them
//               (Status::furniture 1000), before it takes over
//   layers      as frames, with a cover in front when one is asked for (Command::layerCount): from x = a
//               quarter of the width on layer 0 or one over it, from half of it on layer 1, all of it there;
//               of five layers or more the fifth is there too from three quarters on, and all that lie under it.
//               Woken, it takes what it is handed under each layer and over them all, and says
//               "under=<first texel>,<first texel> over=<first texel>", "-" for a texture not handed over
//   console     as frames, its room "shared=<1 if it shares its parent's console, else 0>": started with
//               CREATE_NO_WINDOW it has none of its parent's, whether or not that console shows a window
//   device      as frames, its room "device=<Command::soundDevice, as UTF-8>"
//   stills      as frames; given --still-out, after its 3rd frame and again after its 30th it writes a
//               still there as host mode may (Status::stillSequence): BGRA (revision & 255, 0x40, 0x80,
//               255), revision 7 then 8, room "lit-7" then "lit-8", each written under another name
//               and renamed over --still-out -- if the Status AnimeLogon made reaches the fields
// Each frame's back is BGRA (frame & 255, 0x40, 0x80, 255); front is (0, 0, 0x60, 0x80) premultiplied.
// Whatever it does, each frame it says where it draws the theme's parts (Status::drawn): a part on the
// page its phase shows is drawn at its box where AnimeLogon places it, and placed by the engine itself
// at (100 + 10 x its slot, 50) 40 x 80 otherwise; a part of the other page is not drawn.
// The first line of Command::values is copied into Status::room. Without --behave, a `behave=<word>`
// line among the values says it: a test plugin's setting, for trying the lock screen in a VM.
//
// With --prepare it keeps a revision in --state's "revision" file, moved on by an advance (and by the
// first call), names the room "room-<revision>", and writes the still to --still-out as a 32-bit
// top-down BMP of BGRA (revision & 255, 0x40, 0x80, 255) with biSizeImage 0, as the real engine does.
// With a layerCount it writes the still's cover first, at --still-out with `.cover` after it, as layers' cover,
// and with more than four that of the rest with `.cover2`.
//   badstill    the still is half as wide as asked
//   unprepared  exits 0 without saying it prepared
//   again       asks for its room drawn again in 90 s (Status::prepareAgainMs)
//
// With `--hold <file> <held> <wanted> <release>` it is no engine: it holds the file for heldfile.h, the
// last three being inherited events.
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <winioctl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "animelogon/pluginipc.h"

using Microsoft::WRL::ComPtr;
namespace ipc = animelogon::pluginipc;

namespace {

bool Device(const LUID &luid, ComPtr<ID3D11Device> *device) {
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter)))) return false;
    return SUCCEEDED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                       D3D11_SDK_VERSION, &*device, nullptr, nullptr));
}

bool Open(ID3D11Device *device, HANDLE h, ComPtr<ID3D11Texture2D> *t, ComPtr<IDXGIKeyedMutex> *mutex, ComPtr<ID3D11RenderTargetView> *rtv) {
    ComPtr<ID3D11Device1> d1;
    return h && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&d1))) && SUCCEEDED(d1->OpenSharedResource1(h, IID_PPV_ARGS(&*t))) &&
           SUCCEEDED(t->As(&*mutex)) && SUCCEEDED(device->CreateRenderTargetView(t->Get(), nullptr, &*rtv));
}

// Components handed over at the wake, taken as an engine that draws them takes them: key 1, a copy, key 0.
// Their first texel; false when there are none.
bool Handed(ID3D11Device *device, ID3D11DeviceContext *context, uint64_t handle, uint32_t *first) {
    ComPtr<ID3D11Texture2D> t, copy;
    ComPtr<IDXGIKeyedMutex> mutex;
    ComPtr<ID3D11RenderTargetView> rtv;
    if (!Open(device, (HANDLE)(uintptr_t)handle, &t, &mutex, &rtv) || mutex->AcquireSync(1, 1000) != S_OK) return false;
    D3D11_TEXTURE2D_DESC d{};
    t->GetDesc(&d);
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    uint32_t texel = 0;
    if (SUCCEEDED(device->CreateTexture2D(&d, nullptr, &copy))) {
        context->CopyResource(copy.Get(), t.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m))) {
            texel = *static_cast<const uint32_t *>(m.pData);
            context->Unmap(copy.Get(), 0);
        }
    }
    mutex->ReleaseSync(0);
    *first = texel;
    return true;
}

// Says the first texel of Command::furniture in the room, and that it draws them.
void Furnish(ID3D11Device *device, ID3D11DeviceContext *context, const ipc::Command *cmd, ipc::Status *st) {
    uint32_t texel = 0;
    if (cmd->size < offsetof(ipc::Command, furniture) + sizeof(cmd->furniture) || !Handed(device, context, cmd->furniture, &texel)) return;
    snprintf(st->room, sizeof(st->room), "furniture=%08x", texel);
    InterlockedExchange(&st->furniture, 1000);
}

// The same of those under each of two layers too.
void FurnishLayers(ID3D11Device *device, ID3D11DeviceContext *context, const ipc::Command *cmd, ipc::Status *st) {
    char said[3][12];
    const uint64_t handed[3] = {cmd->under[0], cmd->under[1], cmd->furniture};
    for (int i = 0; i < 3; ++i) {
        uint32_t texel = 0;
        if (Handed(device, context, handed[i], &texel)) snprintf(said[i], sizeof(said[i]), "%08x", texel);
        else strcpy_s(said[i], "-");
    }
    memset(st->room, 0, sizeof(st->room));
    snprintf(st->room, sizeof(st->room), "under=%s,%s over=%s", said[0], said[1], said[2]);
    InterlockedExchange(&st->furniture, 1000);
}

// The cover of `layers`, the `n`th picture of it for `count` layers, as a pixel at `x` of `w` has it: R for both
// layers, G for the upper alone; the fifth is R of the second picture, over all four of the first.
uint32_t CoverAt(UINT x, UINT w, uint32_t count, uint32_t n) {
    const bool fifth = count > 4 && x >= w / 4 * 3;
    if (n) return fifth ? 0x00ff0000u : 0;
    return fifth ? 0xffffffffu : (x >= w / 4 ? 0x00ff0000u : 0) | (x >= w / 2 ? 0x0000ff00u : 0);
}

// A 32-bit top-down BMP of w x h, every pixel BGRA (blue, 0x40, 0x80, 255), with biSizeImage 0, as the
// real engine writes its stills; or with `layers` the `n`th picture of their cover.
bool WriteStill(const std::wstring &path, UINT w, UINT h, BYTE blue, uint32_t layers = 0, uint32_t n = 0) {
    std::vector<BYTE> px((size_t)w * h * 4);
    for (size_t i = 0; i < px.size(); i += 4) {
        px[i] = blue;
        px[i + 1] = 0x40;
        px[i + 2] = 0x80;
        px[i + 3] = 255;
    }
    for (size_t i = 0; layers && i < px.size(); i += 4) {
        const uint32_t c = CoverAt((UINT)(i / 4 % w), w, layers, n);
        memcpy(&px[i], &c, 4);
    }
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof(ih);
    ih.biWidth = (LONG)w;
    ih.biHeight = -(LONG)h;
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    ih.biCompression = BI_RGB;
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + (DWORD)px.size();
    FILE *f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") || !f) return false;
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);
    fwrite(px.data(), 1, px.size(), f);
    fclose(f);
    return true;
}

// Host mode's fresh still (Status::stillSequence): written under another name and renamed over `out`,
// then its revision and room between two increments of the sequence.
void HostStill(ipc::Status *st, const std::wstring &out, UINT w, UINT h, LONG revision) {
    const std::wstring part = out + L".part";
    if (!WriteStill(part, w, h, (BYTE)(revision & 255)) || !MoveFileExW(part.c_str(), out.c_str(), MOVEFILE_REPLACE_EXISTING)) return;
    InterlockedIncrement(&st->stillSequence);  // odd: being written
    st->stillRevision = revision;
    memset(st->stillRoom, 0, sizeof(st->stillRoom));
    snprintf(st->stillRoom, sizeof(st->stillRoom), "lit-%ld", revision);
    InterlockedIncrement(&st->stillSequence);
}

// Holds `path` with a batch oplock: whoever opens it waits until this handle closes. Sets `held` once it
// does, `wanted` when somebody waits, and lets go at `release`, or 30 s after it started.
int Hold(const wchar_t *path, HANDLE held, HANDLE wanted, HANDLE release) {
    const ULONGLONG until = GetTickCount64() + 30000;
    const auto left = [&] {
        const ULONGLONG now = GetTickCount64();
        return now < until ? (DWORD)(until - now) : 0;
    };
    OVERLAPPED broken{};
    broken.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE file = INVALID_HANDLE_VALUE;
    // The lock is refused while anybody else has the file open, as a virus scanner may for a moment.
    for (bool locked = false; !locked;) {
        file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        DWORD bytes = 0;
        locked = file != INVALID_HANDLE_VALUE && !DeviceIoControl(file, FSCTL_REQUEST_BATCH_OPLOCK, nullptr, 0, nullptr, 0, &bytes, &broken) &&
                 GetLastError() == ERROR_IO_PENDING;
        if (locked) break;
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        if (!left() || WaitForSingleObject(release, 50) == WAIT_OBJECT_0) return 1;
    }
    SetEvent(held);
    const HANDLE either[] = {release, broken.hEvent};
    if (WaitForMultipleObjects(2, either, FALSE, left()) == WAIT_OBJECT_0 + 1) {
        SetEvent(wanted);
        WaitForSingleObject(release, left());
    }
    CloseHandle(file);
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc == 6 && !wcscmp(argv[1], L"--hold")) {
        const auto event = [&](int i) { return (HANDLE)(uintptr_t)_wcstoui64(argv[i], nullptr, 10); };
        return Hold(argv[2], event(3), event(4), event(5));
    }
    std::wstring behave = L"frames", state, stillOut;
    bool prepare = false, told = false;
    std::vector<HANDLE> handles;
    for (int i = 1; i < argc; ++i) {
        if (!wcscmp(argv[i], L"--behave") && i + 1 < argc) behave = argv[++i], told = true;
        else if (!wcscmp(argv[i], L"--prepare")) prepare = true;
        else if (!wcscmp(argv[i], L"--state") && i + 1 < argc) state = argv[++i];
        else if (!wcscmp(argv[i], L"--still-out") && i + 1 < argc) stillOut = argv[++i];
        else if (!wcscmp(argv[i], L"--ipc"))
            while (i + 1 < argc) handles.push_back((HANDLE)(uintptr_t)_wcstoui64(argv[++i], nullptr, 10));
    }
    if (handles.size() < 2) return (int)ipc::kExitBadCall;
    const auto *cmd = static_cast<const ipc::Command *>(MapViewOfFile(handles[0], FILE_MAP_READ, 0, 0, 0));
    auto *st = static_cast<ipc::Status *>(MapViewOfFile(handles[1], FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
    if (!cmd || !st || cmd->contract != ipc::kContract || cmd->size != sizeof(ipc::Command)) return (int)ipc::kExitBadCall;
    // The command is read-only here: writing it must fail.
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(cmd, &mbi, sizeof(mbi)) || mbi.Protect != PAGE_READONLY) return (int)ipc::kExitBadCall;
    {
        const std::string values(cmd->values, std::min<size_t>(cmd->valuesBytes, sizeof(cmd->values)));
        const std::string first = values.substr(0, values.find('\n'));
        memcpy(st->room, first.data(), std::min(first.size(), sizeof(st->room) - 1));
        const size_t at = values.rfind("behave=", 0) == 0 ? 0 : values.find("\nbehave=");
        if (!told && at != std::string::npos) {
            const size_t from = values.find('=', at) + 1;
            const std::string word = values.substr(from, values.find('\n', from) - from);
            behave.assign(word.begin(), word.end());
        }
    }
    if (behave == L"console") {
        memset(st->room, 0, sizeof(st->room));
        DWORD attached[8] = {};
        snprintf(st->room, sizeof(st->room), "shared=%d", GetConsoleProcessList(attached, 8) >= 2 ? 1 : 0);
        behave = L"frames";
    }
    if (behave == L"device") {
        memset(st->room, 0, sizeof(st->room));
        const size_t n = wcsnlen(cmd->soundDevice, ipc::kSoundDeviceMax);
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, cmd->soundDevice, (int)n, nullptr, 0, nullptr, nullptr);
        std::string text = "device=" + std::string((size_t)std::max(bytes, 0), '\0');
        if (bytes > 0) WideCharToMultiByte(CP_UTF8, 0, cmd->soundDevice, (int)n, &text[7], bytes, nullptr, nullptr);
        memcpy(st->room, text.data(), std::min(text.size(), sizeof(st->room) - 1));
        behave = L"frames";
    }
    if (prepare) {
        if (stillOut.empty() || state.empty() || !cmd->width || !cmd->height || cmd->mode != (uint32_t)ipc::Mode::Prepare)
            return (int)ipc::kExitBadCall;
        CreateDirectoryW(state.c_str(), nullptr);
        const std::wstring revisionPath = state + L"\\revision";
        LONG revision = 0;
        FILE *f = nullptr;
        if (!_wfopen_s(&f, revisionPath.c_str(), L"rb") && f) {
            fscanf_s(f, "%ld", &revision);
            fclose(f);
        }
        if (cmd->advance || revision == 0) {
            ++revision;
            if (!_wfopen_s(&f, revisionPath.c_str(), L"wb") && f) {
                fprintf(f, "%ld", revision);
                fclose(f);
            }
        }
        const std::string room = "room-" + std::to_string(revision);
        memset(st->room, 0, sizeof(st->room));
        memcpy(st->room, room.data(), room.size());
        st->roomRevision = revision;
        if (behave == L"again") st->prepareAgainMs = 90000;
        const UINT w = behave == L"badstill" ? cmd->width / 2 : cmd->width, h = cmd->height;
        for (uint32_t n = 0; n < ipc::CoversOf(cmd->layerCount); ++n)
            if (!WriteStill(stillOut + ipc::kCoverSuffixes[n], w, h, 0, cmd->layerCount, n)) return 1;
        if (!WriteStill(stillOut, w, h, (BYTE)(revision & 255))) return 1;
        if (behave != L"unprepared") InterlockedExchange(&st->state, ipc::kPrepared);
        return 0;
    }
    if (behave == L"nodevice") return (int)ipc::kExitNoDevice;

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> back, front, cover2;
    ComPtr<IDXGIKeyedMutex> backMutex, frontMutex, cover2Mutex;
    ComPtr<ID3D11RenderTargetView> backRtv, frontRtv, cover2Rtv;
    if (handles.size() < 4 || !Device(cmd->adapter, &device) || !Open(device.Get(), handles[2], &back, &backMutex, &backRtv) ||
        !Open(device.Get(), handles[3], &front, &frontMutex, &frontRtv) ||
        (cmd->layerCount > 4) != Open(device.Get(), (HANDLE)(uintptr_t)cmd->cover2, &cover2, &cover2Mutex, &cover2Rtv)) {
        st->state = ipc::kFailed;
        wcscpy_s(st->error, L"the fake engine could not open the textures");
        return (int)ipc::kExitNoDevice;
    }
    device->GetImmediateContext(&context);
    // Host mode's fresh stills reach as far as the Status AnimeLogon made: its size, as it wrote it.
    const bool stills = behave == L"stills" && !stillOut.empty() &&
                        st->size >= offsetof(ipc::Status, stillRoom) + sizeof(st->stillRoom);
    if (behave == L"stills") behave = L"frames";

    bool woken = false;
    ULONGLONG tookOverAt = 0;
    LONG frame = 0;
    while (!cmd->stop) {
        InterlockedIncrement(&st->heartbeat);
        if (!woken && cmd->wake && behave != L"notakeover") {
            woken = true;
            st->wakeSeen = cmd->wake;
            if (behave == L"furnished") Furnish(device.Get(), context.Get(), cmd, st);
            if (behave == L"layers") FurnishLayers(device.Get(), context.Get(), cmd, st);
            st->tookOverTick = tookOverAt = GetTickCount64();
            InterlockedExchange(&st->state, ipc::kTookOver);
            if (behave == L"hang") Sleep(INFINITE);
        }
        if (woken && behave == L"covered") {
            char room[64] = {};
            snprintf(room, sizeof(room), "covering=%ld", cmd->covering);
            memcpy(st->room, room, sizeof(room));
        } else if (woken && GetTickCount64() - tookOverAt > 300) {
            if (behave != L"idle") return (int)ipc::kExitDismissed;
            InterlockedExchange(&st->state, ipc::kIdle);
        }
        const bool credential = behave == L"preview" && cmd->phase == (uint32_t)ipc::Phase::Credential;
        if (cmd->size >= offsetof(ipc::Command, parts) + sizeof(cmd->parts)) {
            InterlockedIncrement(&st->partsSequence);  // odd: being written
            for (uint32_t i = 0; i < ipc::kPartSlots; ++i) {
                const ipc::Part &p = cmd->parts[i];
                const bool shown = i < cmd->partCount && p.page == cmd->phase;
                st->drawn[i] = !shown ? ipc::Rect{} : (p.flags & ipc::kPartPlaced) ? p.box : ipc::Rect{100 + 10 * (int32_t)i, 50, 40, 80};
            }
            InterlockedIncrement(&st->partsSequence);
        }
        if (behave == L"preview") {
            char room[64] = {};
            const ipc::Rect &m = cmd->mock[0];
            snprintf(room, sizeof(room), "phase=%u mocks=%u mock0=%d,%d,%d,%d point=%d,%d,%u", cmd->phase, cmd->mockCount, m.x, m.y, m.w, m.h,
                     cmd->pointerX, cmd->pointerY, cmd->pointerDown);
            memcpy(st->room, room, sizeof(room));
        }
        if (!woken && behave != L"silent" && backMutex->AcquireSync(0, 0) == S_OK) {
            const float b[4] = {0x80 / 255.f, 0x40 / 255.f, (frame & 255) / 255.f, 1.f};  // red, green, blue, alpha
            ComPtr<ID3D11DeviceContext1> c1;
            if (credential && SUCCEEDED(context.As(&c1))) {
                const float none[4] = {};
                const float c[4] = {0x40 / 255.f, 0x30 / 255.f, 0x20 / 255.f, 0x80 / 255.f};
                const D3D11_RECT r = {16, 8, 48, 24};
                context->ClearRenderTargetView(backRtv.Get(), none);
                c1->ClearView(backRtv.Get(), c, &r, 1);
            } else {
                context->ClearRenderTargetView(backRtv.Get(), b);
            }
            const bool withFront = (behave == L"front" || (behave == L"preview" && !credential)) && frontMutex->AcquireSync(0, 0) == S_OK;
            if (withFront) {
                const float f[4] = {0x60 / 255.f, 0, 0, 0x80 / 255.f};
                context->ClearRenderTargetView(frontRtv.Get(), f);
                context->Flush();
                frontMutex->ReleaseSync(1);
            }
            const bool withCover = behave == L"layers" && cmd->layerCount && frontMutex->AcquireSync(0, 0) == S_OK;
            for (uint32_t n = 0; withCover && n < ipc::CoversOf(cmd->layerCount); ++n) {
                if (n && cover2Mutex->AcquireSync(0, 0) != S_OK) continue;
                std::vector<uint32_t> cover((size_t)cmd->width * cmd->height);
                for (size_t i = 0; i < cover.size(); ++i) cover[i] = CoverAt((UINT)(i % cmd->width), cmd->width, cmd->layerCount, n);
                context->UpdateSubresource((n ? cover2 : front).Get(), 0, nullptr, cover.data(), cmd->width * 4, 0);
                context->Flush();
                (n ? cover2Mutex : frontMutex)->ReleaseSync(1);
            }
            context->Flush();
            st->front = withFront ? 1 : withCover ? 2 : 0;
            backMutex->ReleaseSync(1);
            ++frame;
            InterlockedIncrement(&st->frames);
            InterlockedExchange(&st->state, ipc::kFrames);
            if (stills && (frame == 3 || frame == 30)) HostStill(st, stillOut, cmd->width, cmd->height, frame == 3 ? 7 : 8);
        }
        Sleep(16);
    }
    if (behave == L"idle") return (int)ipc::kExitNotWoken;
    return (int)(woken ? ipc::kExitDismissed : ipc::kExitNotWoken);
}
