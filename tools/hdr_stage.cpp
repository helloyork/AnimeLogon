// Makes a staged HDR video wallpaper from an AV1 or VP9 file of 10 bits, PQ or HLG, as the elevated helper takes
// one (wallpaper.h, config/src/store.cpp): until the settings app imports HDR videos, the way to have one.
//
//   hdr_stage <source> <output dir> [--fallback <SDR video>] [--no-still]
//
// The output directory receives wallpaper.ini and hdr.mp4 -- the source's packets, demuxed by video.exe in its
// sandbox and laid out anew (hdrstage.h), never encoded again -- and still.bmp, the first frame decoded by
// video.exe on this machine's graphics card and tone mapped to SDR (skipped, with a word, where the card cannot
// decode it). --fallback converts an SDR video, as the importer converts any, into fallback.mp4, which the lock
// screen plays where video.exe cannot; its sound, if it has any, becomes the wallpaper's audio.wav.
//
// Install it as the settings app does, elevated: `animelogon.exe --commit-wallpaper <16 hex digits> <output dir>`, then a
// theme naming that id with `--commit-theme`.
#include <d3d11.h>
#include <mfapi.h>
#include <windows.h>
#include <wrl/client.h>

#include <fcntl.h>
#include <io.h>

#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include "../config/src/hdrstage.h"
#include "../config/src/transcode.h"
#include "animelogon/bitmap.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"
#include "animelogon/videohost.h"
#include "containers.h"

using Microsoft::WRL::ComPtr;
namespace video = animelogon::video;
namespace ipc = animelogon::video::ipc;

namespace {

bool WriteAll(const std::wstring &path, const void *data, size_t size) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    const bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, data, (DWORD)size, &wrote, nullptr) && wrote == size;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    return ok;
}

// The first frame of `hdrMp4`, decoded by video.exe on the graphics card, as still.bmp.
bool Still(const std::wstring &hdrMp4, const std::wstring &bmp, std::wstring *why) {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels, (UINT)std::size(levels),
                                 D3D11_SDK_VERSION, &device, nullptr, &context))) {
        *why = L"no graphics card here";
        return false;
    }
    HANDLE f = CreateFileW(hdrMp4.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        *why = L"cannot read " + hdrMp4;
        return false;
    }
    video::Host host;
    video::Options o;
    o.file = f;
    o.memory = video::MemoryFor(ipc::kMaxSide, ipc::kMaxSide);
    bool ok = host.Start(device.Get(), o, why);
    const ULONGLONG until = GetTickCount64() + 10000;
    while (ok) {
        const video::Host::Step step = host.Open(why);
        if (step == video::Host::Step::Opened) break;
        if (step == video::Host::Step::Failed || GetTickCount64() > until) ok = false;
        else Sleep(5);
    }
    ID3D11Texture2D *frame = nullptr;
    if (ok && !host.Acquire(10000, &frame, nullptr)) {
        *why = L"video.exe handed over no frame (" + video::ExitMeaning(host.ExitCode()) + L")";
        ok = false;
    }
    if (ok) {
        const ipc::Stream &s = host.Stream();
        D3D11_TEXTURE2D_DESC d{};
        frame->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.MiscFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        D3D11_MAPPED_SUBRESOURCE m{};
        ok = SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging));
        if (ok) context->CopyResource(staging.Get(), frame);
        frame->Release();
        host.Release();
        ok = ok && SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m));
        if (ok) {
            const auto bgra = video::PreviewBgra(static_cast<const uint8_t *>(m.pData), m.RowPitch, (int)s.width, (int)s.height, s);
            context->Unmap(staging.Get(), 0);
            const auto file = bgra.empty() ? std::vector<uint8_t>() : animelogon::bitmap::Build((int)s.width, (int)s.height, bgra.data(), bgra.size());
            ok = !file.empty() && WriteAll(bmp, file.data(), file.size());
        }
        if (!ok) *why = L"the first frame could not be read back";
    } else if (why->empty()) {
        *why = video::ExitMeaning(host.ExitCode());
    }
    host.Stop();
    CloseHandle(f);
    return ok;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    std::wstring source, out, fallback;
    bool still = true;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--fallback" && i + 1 < argc) fallback = argv[++i];
        else if (a == L"--no-still") still = false;
        else if (source.empty()) source = a;
        else if (out.empty()) out = a;
        else source.clear(), i = argc;
    }
    if (source.empty() || out.empty()) {
        std::fwprintf(stderr, L"usage: hdr_stage <source> <output dir> [--fallback <SDR video>] [--no-still]\n");
        return 2;
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // video.exe runs in an AppContainer, which must be let read its folder, as the installer lets it.
    LetContainersRead(animelogon::paths::ModuleDir() + L"video");
    CreateDirectoryW(out.c_str(), nullptr);
    const std::wstring hdrMp4 = out + L"\\hdr.mp4";
    HANDLE f = CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        std::fwprintf(stderr, L"cannot read %ls\n", source.c_str());
        return 1;
    }
    hdrstage::Result r;
    std::wstring why;
    const bool remuxed = hdrstage::Remux(f, source.substr(source.find_last_of(L"\\/") + 1), hdrMp4, &r, &why);
    CloseHandle(f);
    if (!remuxed) {
        std::fwprintf(stderr, L"%ls: %ls\n", source.c_str(), why.c_str());
        return 1;
    }
    const mp4copy::Colour &c = r.facts.colour;
    std::wprintf(L"hdr.mp4: %ls %dx%d, %zu pictures, %.3f s, %ls, %ls range", r.facts.codec == mp4copy::Codec::Av1 ? L"AV1" : L"VP9",
                 r.facts.width, r.facts.height, r.facts.pictures, r.facts.seconds, c.transfer == 18 ? L"HLG" : L"PQ",
                 c.fullRange ? L"full" : L"limited");
    if (c.mastering) std::wprintf(L", mastered at %.0f nits", c.maxLuminance / 10000.0);
    if (c.lightLevel) std::wprintf(L", MaxCLL %u MaxFALL %u", c.maxCll, c.maxFall);
    std::wprintf(L"\n");

    if (still) {
        std::wstring said;
        if (Still(hdrMp4, out + L"\\still.bmp", &said)) std::wprintf(L"still.bmp: the first frame, tone mapped to SDR\n");
        else std::wprintf(L"no still.bmp: %ls\n", said.c_str());
    }
    if (!fallback.empty()) {
        MFStartup(MF_VERSION);
        const std::wstring temp = out + L".fallback";
        CreateDirectoryW(temp.c_str(), nullptr);
        animelogon::log::Open(out + L".log");
        std::atomic<bool> cancel{false};
        const transcode::Result t = transcode::Run(fallback, temp, L"fallback", cancel, [](double) {});
        if (!t.ok) {
            std::fwprintf(stderr, L"%ls: %ls (the transcoder's log is %ls.log)\n", fallback.c_str(), t.error.c_str(), out.c_str());
            return 1;
        }
        if (!MoveFileExW((temp + L"\\video.mp4").c_str(), (out + L"\\fallback.mp4").c_str(), MOVEFILE_REPLACE_EXISTING)) {
            std::fwprintf(stderr, L"cannot move fallback.mp4 into place\n");
            return 1;
        }
        if (t.info.hasAudio && MoveFileExW((temp + L"\\audio.wav").c_str(), (out + L"\\audio.wav").c_str(), MOVEFILE_REPLACE_EXISTING)) {
            r.info.hasAudio = true;
            std::wprintf(L"audio.wav: the SDR video's sound\n");
        }
        DeleteFileW((temp + L"\\wallpaper.ini").c_str());
        RemoveDirectoryW(temp.c_str());
        std::wprintf(L"fallback.mp4: %ls, %dx%d%ls\n", fallback.c_str(), t.info.width, t.info.height, t.copied ? L", copied as it is" : L"");
        MFShutdown();
    }
    const std::string ini = animelogon::ToUtf8(animelogon::SerializeWallpaperInfo(r.info));
    if (!WriteAll(out + L"\\wallpaper.ini", ini.data(), ini.size())) {
        std::fwprintf(stderr, L"cannot write wallpaper.ini\n");
        return 1;
    }
    std::wprintf(L"staged in %ls\n", out.c_str());
    return 0;
}
