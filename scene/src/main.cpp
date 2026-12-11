#include "childside.h"
#include "renderer.h"
#include "protocol.h"
#include "animelogon/gpulost.h"
#include "animelogon/lottiebake.h"
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>
#include <objbase.h>
using Microsoft::WRL::ComPtr;
using namespace animelogon;
using namespace animelogon::scene;
namespace {
float P95(std::vector<float> samples) { std::sort(samples.begin(), samples.end()); return samples[(size_t)std::ceil(samples.size()*.95)-1]; }
}
int wmain(int argc, wchar_t **argv) {
    if (argc != 6) return 1;
    HANDLE handles[5]{};
    for (int i = 0; i < 5; ++i) handles[i] = reinterpret_cast<HANDLE>(_wcstoui64(argv[i+1], nullptr, 10));
    const auto *command = static_cast<const ipc::Command *>(MapViewOfFile(handles[0], FILE_MAP_READ, 0, 0, sizeof(ipc::Command)));
    if (!command || command->version != ipc::kVersion || command->inputBytes > scenegraph::kMaxBundleBytes || command->inputBytes < 8 ||
        command->outputBytes < sizeof(ipc::Status) || command->outputBytes > sizeof(ipc::Status)+scenegraph::kMaxStoredBytes) return 2;
    auto *status = static_cast<ipc::Status *>(MapViewOfFile(handles[2], FILE_MAP_WRITE, 0, 0, command->outputBytes));
    const auto *bytes = static_cast<const uint8_t *>(MapViewOfFile(handles[1], FILE_MAP_READ, 0, 0, command->inputBytes));
    if (!status || !bytes) return 3;
    // Once there is a device, a failure on one that has stopped working says why it stopped (gpulost.h): what
    // fails then -- a frame not drawn, the shared frame not taken -- is only where the reset was noticed.
    ID3D11Device *removable = nullptr;
    auto fail = [&](const std::wstring &error, HRESULT hr = E_FAIL) {
        std::wstring said = error;
        if (const HRESULT removed = removable ? removable->GetDeviceRemovedReason() : S_OK; removed != S_OK)
            said += L"; the graphics device was removed: " + gpu::RemovedReason(removed);
        wcsncpy_s(status->error, said.c_str(), _TRUNCATE); status->result = hr; InterlockedExchange(&status->state, -1); return 4;
    };
    HANDLE token = nullptr; DWORD ac = 0, restricted = 0, n = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return fail(L"renderer token cannot be checked");
    GetTokenInformation(token, TokenIsAppContainer, &ac, sizeof(ac), &n);
    GetTokenInformation(token, TokenHasRestrictions, &restricted, sizeof(restricted), &n); CloseHandle(token);
    if (!ac || !restricted) return fail(L"renderer requires an AppContainer restricted token");
    // Windows Imaging Component decodes a package's pictures while importing.
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return fail(L"COM cannot start");
    Files files; std::wstring why;
    const bool live = command->importing == ipc::kLiveScene;
    if (live && command->inputBytes != sizeof(ipc::UpdateSection)) return fail(L"the scene's updates have another size");
    if (!live) {
        if (!scenegraph::Unpack(bytes, command->inputBytes, &files, &why)) return fail(why);
        UnmapViewOfFile(bytes);
    }
    if (command->importing == ipc::kBakeLottie) {
        // A component's Lottie animation, drawn on the processor: frames back, and done.
        Files frames;
        if (!DrawLottieFiles(files, (int)command->width, &frames, &why)) return fail(why);
        const auto packed = scenegraph::Pack(frames);
        if (packed.empty() || packed.size() > command->outputBytes-sizeof(ipc::Status)) return fail(L"the Lottie frames are too large");
        memcpy(reinterpret_cast<uint8_t *>(status)+sizeof(ipc::Status), packed.data(), packed.size());
        status->normalizedBytes = (uint32_t)packed.size();
        status->frames = (LONG)frames.size();
        InterlockedExchange(&status->state, 2);
        return 0;
    }
    ComPtr<IDXGIFactory1> factory; ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return fail(L"cannot enumerate adapters");
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> a; if (FAILED(factory->EnumAdapters1(i, &a))) break;
        DXGI_ADAPTER_DESC1 d{}; a->GetDesc1(&d);
        if (d.AdapterLuid.LowPart == command->adapter.LowPart && d.AdapterLuid.HighPart == command->adapter.HighPart && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) { adapter = a; break; }
    }
    if (!adapter) return fail(L"no matching hardware adapter");
    ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels, std::size(levels), D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) return fail(L"cannot create hardware scene device", hr);
    removable = device.Get();
    ComPtr<ID3D11Device1> device1; ComPtr<ID3D11Texture2D> output, video;
    ComPtr<IDXGIKeyedMutex> mutex, videoMutex;
    if (FAILED(device.As(&device1)) || FAILED(device1->OpenSharedResource1(handles[3], IID_PPV_ARGS(&output))) ||
        FAILED(output.As(&mutex)) ||
        (!live && (FAILED(device1->OpenSharedResource1(handles[4], IID_PPV_ARGS(&video))) || FAILED(video.As(&videoMutex)))))
        return fail(L"cannot open scene shared textures");
    if (live) return DrawLive(*command, status, reinterpret_cast<const ipc::UpdateSection *>(bytes), device.Get(), output.Get(), fail);
    if (command->importing) {
        Files library;
        if (!Import(device.Get(), std::move(files), &library, &why, (int)command->width, (int)command->height)) return fail(why);
        files = std::move(library);
        const auto packed = scenegraph::Pack(files);
        if (packed.empty() || packed.size() > command->outputBytes-sizeof(ipc::Status)) return fail(L"imported scene is too large");
        memcpy(reinterpret_cast<uint8_t *>(status)+sizeof(ipc::Status), packed.data(), packed.size());
        status->normalizedBytes = (uint32_t)packed.size();
    }
    Renderer renderer;
    if (!renderer.Open(device.Get(), std::move(files), command->width, command->height, (int)std::min<uint32_t>(command->videoMemory, kVideoMemoryMax), &why)) return fail(why);
    status->textureBytes = renderer.TextureBytes(); status->reducedLevels = renderer.ReducedLevels();
    ComPtr<ID3D11Texture2D> videoCopy;
    LONG videoSequence = 0;
    auto readVideo = [&](const Inputs &in, DWORD timeout) -> HRESULT {
        if (in.videoSequence == videoSequence) return S_OK;
        const HRESULT acquired = videoMutex->AcquireSync(1, timeout);
        if (acquired != S_OK) return acquired;
        if (!videoCopy) {
            D3D11_TEXTURE2D_DESC d{}; video->GetDesc(&d); d.MiscFlags = 0;
            const HRESULT allocated = device->CreateTexture2D(&d, nullptr, &videoCopy);
            if (FAILED(allocated)) { videoMutex->ReleaseSync(0); return allocated; }
        }
        context->CopyResource(videoCopy.Get(), video.Get());
        videoSequence = command->videoSequence;
        context->Flush();
        return videoMutex->ReleaseSync(0);
    };
    // The automatic quality adapts: the trial picks where it starts, and running over
    // budget lowers the frame rate, then the resolution, then gives up for the still picture. The
    // fixed qualities never change; the highest keeps everything at full resolution and drops frames.
    const RenderQuality quality = command->quality <= (uint32_t)RenderQuality::Low ? (RenderQuality)command->quality : RenderQuality::Auto;
    const bool adapts = quality == RenderQuality::Auto;
    renderer.SetQuality(quality);
    renderer.SetParticles((int)command->particles);
    float cost = 0, scale = 1;
    if (adapts && command->calibrated) scale = std::clamp(command->startScale,.5f,1.f);
    else if (quality == RenderQuality::Medium) scale = .75f;
    else if (quality == RenderQuality::Low) scale = .5f;
    // 60 lets the cap decide; 30 holds it at 30; 0 is the still picture.
    float fps = adapts && command->calibrated ? (float)command->startFps : 60;
    FrameClock clock; clock.Active(true);
    hr = mutex->AcquireSync(0, 1500);
    if (hr != S_OK) return fail(L"cannot acquire the first scene frame", hr);
    Inputs first;
    while (!ReadInputs(*command, &first)) Sleep(0);
    // The parent can publish a video frame during startup. Acknowledge its inputs only after
    // consuming that frame, just as in the main loop, rather than returning the imported poster.
    hr = readVideo(first, 1500);
    if (hr != S_OK) { mutex->ReleaseSync(0); return fail(L"cannot read the first video input", hr); }
    const size_t room = command->room;
    PiecesDrawn pieces;
    if (!renderer.Draw(first, videoCopy.Get(), output.Get(), scale, &cost, &why, true, room, &pieces)) { mutex->ReleaseSync(1); return fail(why); }
    status->pieces = pieces;
    status->sequence = first.sequence;
    context->Flush(); mutex->ReleaseSync(1); InterlockedIncrement(&status->frames);
    // Measure actual GPU completion and CPU work, independently of the parent and refresh timer, into a
    // frame of their own as large as the shared one: had only while measuring, which a scene the import
    // measured already never does. On a wall of several 4K displays it is half a gigabyte.
    std::vector<float> samples;
    const bool measure = adapts && !command->calibrated;
    ComPtr<ID3D11Texture2D> trial;
    if (measure) {
        D3D11_TEXTURE2D_DESC td{}; output->GetDesc(&td); td.MiscFlags = 0;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &trial))) return fail(L"cannot allocate trial frame");
    }
    for (int i = 0; measure && i < 32 && !command->stop; ++i) {
        Inputs in; in.values = first.values; in.pieces = first.pieces; in.data.time = renderer.TrialSeconds()*i/32;
        if (!renderer.Draw(in, nullptr, trial.Get(), scale, &cost, &why, true, room, &pieces)) return fail(why);
        samples.push_back(cost);
    }
    if (measure && samples.empty()) return 0;
    status->milliseconds = samples.empty() ? cost : P95(samples);
    if (measure && status->milliseconds > 8) fps = 30;
    if (measure && status->milliseconds > 16) scale = std::max(.5f, std::sqrt(16/status->milliseconds));
    while (measure && scale < 1) {
        samples.clear();
        for (int i = 0; i < 16 && !command->stop; ++i) {
            Inputs in; in.values = first.values; in.pieces = first.pieces; in.data.time = renderer.TrialSeconds()*i/16;
            if (!renderer.Draw(in, nullptr, trial.Get(), scale, &cost, &why, true, room, &pieces)) return fail(why);
            samples.push_back(cost);
        }
        if (samples.empty()) return 0;
        status->milliseconds = P95(samples);
        if (status->milliseconds <= 16.f) break;
        if (scale <= .5f) { fps = 0; break; }
        scale = std::max(.5f, std::min(scale*.8f, scale*std::sqrt(16/status->milliseconds)));
    }
    trial.Reset();
    status->scale = scale; status->fps = fps;
    InterlockedExchange(&status->state, 2);
    clock.Active(false);
    samples.clear(); ULONGLONG next = GetTickCount64();
    // The frame rate the automatic quality has come down to; it never goes up again in one lock.
    float held = fps == 30 ? 30.f : (float)kRenderFpsMax;
    Inputs in = first;
    while (!command->stop) {
        clock.Active(command->running && fps > 0);
        if ((!command->running || fps == 0) && (!command->redraw || command->sequence == status->sequence)) { Sleep(10); next = GetTickCount64(); continue; }
        if (GetTickCount64() < next) { Sleep(1); continue; }
        hr = mutex->AcquireSync(0, 20);
        if (hr == WAIT_TIMEOUT) continue;
        if (hr != S_OK) return fail(L"shared frame synchronization failed", hr);
        // Caught being written three times running, the inputs stay those of the frame before.
        ReadInputs(*command, &in);
        hr = readVideo(in, 0);
        if (hr == WAIT_TIMEOUT) { mutex->ReleaseSync(0); Sleep(1); continue; }
        if (hr != S_OK) { mutex->ReleaseSync(0); return fail(L"cannot read the video input", hr); }
        const ULONGLONG frameStart = GetTickCount64();
        if (!renderer.Draw(in, videoCopy.Get(), output.Get(), scale, &cost, &why, false, room, &pieces)) { mutex->ReleaseSync(1); return fail(why); }
        status->pieces = pieces;
        status->sequence = in.sequence;
        context->Flush(); mutex->ReleaseSync(1); InterlockedIncrement(&status->frames);
        // The user's cap for the power state the PC is in now, held lower while the automatic
        // quality has lowered the frame rate.
        const float cap = std::clamp(command->fps, 1.f, (float)kRenderFpsMax);
        const float rate = std::min(cap, fps == 0 ? 30.f : held);
        next = frameStart + (ULONGLONG)std::ceil(1000/rate);
        if (adapts && command->running && fps > 0) samples.push_back(cost);
        if (samples.size() == 60) {
            const float p95 = P95(samples); samples.clear();
            if (p95 > 1000/rate) {
                if (rate > 30) held = std::max(30.f, rate/2);
                else if (scale > .5f) scale = std::max(.5f, scale*.8f);
                else return fail(L"scene exceeded the sustained frame budget");
                status->scale = scale; status->fps = held;
            }
        }
    }
    UnmapViewOfFile(status); UnmapViewOfFile(command);
    return 0;
}
