// Plays the part of video.exe's parent: starts the sandboxed decoder on this machine's graphics card,
// takes frames from it and says what came: the stream's colour and mastering display, how long the
// frames took, and the first frame as a PNG (tone mapped to SDR, for looking at).
//
//   video_probe <video> [--frames N] [--png <file>] [--warp] [--loop]
//
// --warp gives the decoder Windows' software adapter, which decodes nothing: it must end with
// "no hardware decode" (exit code 7). The exit code is video.exe's, or 1 for this tool's own trouble.
#include <d3d11.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "animelogon/image.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/videohost.h"
#include "containers.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;
namespace ipc = video::ipc;

namespace {

const wchar_t *Primaries(uint32_t c) {
    return c == ipc::kPrimariesBt709 ? L"BT.709" : c == ipc::kPrimariesBt2020 ? L"BT.2020" : c == ipc::kUnspecified ? L"unspecified" : L"other";
}
const wchar_t *Transfer(uint32_t c) {
    return c == ipc::kTransferPq ? L"PQ (SMPTE ST 2084)" : c == ipc::kTransferHlg ? L"HLG" : c == ipc::kTransferBt709 ? L"BT.709" : c == ipc::kUnspecified ? L"unspecified" : L"other";
}
const wchar_t *Matrix(uint32_t c) {
    return c == ipc::kMatrixBt2020 ? L"BT.2020 non-constant" : c == ipc::kMatrixBt709 ? L"BT.709" : c == ipc::kUnspecified ? L"unspecified" : L"other";
}

double Now() {
    LARGE_INTEGER t{}, f{};
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return t.QuadPart * 1000.0 / f.QuadPart;
}

// The first frame as a PNG, through a staging copy the processor can read.
bool SavePicture(ID3D11Device *device, ID3D11DeviceContext *context, ID3D11Texture2D *frame, const ipc::Stream &stream, const std::wstring &file) {
    D3D11_TEXTURE2D_DESC d{};
    frame->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return false;
    context->CopyResource(staging.Get(), frame);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    const auto bgra = video::PreviewBgra(static_cast<const uint8_t *>(m.pData), m.RowPitch, (int)stream.width, (int)stream.height, stream);
    context->Unmap(staging.Get(), 0);
    std::vector<uint8_t> png;
    std::wstring why;
    if (bgra.empty() || !image::EncodePng((int)stream.width, (int)stream.height, bgra.data(), bgra.size(), &png, &why)) return false;
    HANDLE f = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    const bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, png.data(), (DWORD)png.size(), &wrote, nullptr) && wrote == png.size();
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    return ok;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    std::wstring path, png;
    int wanted = 120;
    bool warp = false, loop = false;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--frames" && i + 1 < argc) wanted = std::max(1, _wtoi(argv[++i]));
        else if (a == L"--png" && i + 1 < argc) png = argv[++i];
        else if (a == L"--warp") warp = true;
        else if (a == L"--loop") loop = true;
        else if (path.empty()) path = a;
        else return std::fwprintf(stderr, L"unknown argument %ls\n", a.c_str()), 1;
    }
    if (path.empty()) {
        std::fwprintf(stderr, L"video_probe <video> [--frames N] [--png <file>] [--warp] [--loop]\n");
        return 1;
    }
    wchar_t full[MAX_PATH];
    if (!GetFullPathNameW(path.c_str(), MAX_PATH, full, nullptr)) return 1;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, (UINT)std::size(levels),
                                   D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) return std::fwprintf(stderr, L"no Direct3D 11 device (0x%08lX)\n", (unsigned long)hr), 1;
    {
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC ad{};
        if (SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&ad)))
            std::wprintf(L"adapter: %ls\n", ad.Description);
    }
    // The decoder runs from the build tree as it will from the install folder, which every
    // AppContainer may read.
    const std::wstring folder = paths::ModuleDir() + L"video";
    if (!LetContainersRead(folder)) std::wprintf(L"note: could not let containers read %ls\n", folder.c_str());

    std::wstring why;
    HANDLE file = secure::OpenPlainFile(full, &why);
    if (!file || file == INVALID_HANDLE_VALUE) return std::fwprintf(stderr, L"cannot open %ls: %ls\n", full, why.c_str()), 1;
    video::Host host;
    video::Options options;
    options.file = file;
    options.loop = loop;
    // As much as any size may have: what a video takes of it is what is asked here.
    options.memory = video::MemoryFor(ipc::kMaxSide, ipc::kMaxSide);
    const double started = Now();
    if (!host.Start(device.Get(), options, &why)) {
        CloseHandle(file);
        return std::fwprintf(stderr, L"video.exe did not start: %ls\n", why.c_str()), 1;
    }
    std::wprintf(L"video.exe: process %lu\n", host.ProcessId());
    video::Host::Step step = video::Host::Step::Waiting;
    while ((step = host.Open(&why)) == video::Host::Step::Waiting && Now() - started < 30000) Sleep(1);
    if (step != video::Host::Step::Opened) {
        host.Stop();
        const DWORD code = host.ExitCode();
        std::wprintf(L"not opened: %ls\nexit code %lu (%ls)\n", why.c_str(), code, video::ExitMeaning(code).c_str());
        CloseHandle(file);
        return code == STILL_ACTIVE || code == ipc::kDone ? 1 : (int)code;
    }
    const double opened = Now();
    const ipc::Stream &s = host.Stream();
    std::wprintf(L"stream: %ls %ux%u, %u bits, %.3f fps, %.2f s\n", s.codec == ipc::kAv1 ? L"AV1" : L"VP9", s.width, s.height, s.bitDepth, s.frameRate, s.duration);
    std::wprintf(L"decoded by: %ls (%ls)\n", s.decoder, s.hardware ? L"graphics card" : L"processor");
    std::wprintf(L"colour: primaries %ls (%u), transfer %ls (%u), matrix %ls (%u), range %ls\n", Primaries(s.primaries), s.primaries, Transfer(s.transfer),
                 s.transfer, Matrix(s.matrix), s.matrix, s.range == ipc::kRangeFull ? L"full" : s.range == ipc::kRangeLimited ? L"limited" : L"unspecified");
    if (s.mastering)
        std::wprintf(L"mastering display: R %.4f,%.4f G %.4f,%.4f B %.4f,%.4f white %.4f,%.4f, %.4f-%.1f cd/m2\n", s.display[0][0], s.display[0][1],
                     s.display[1][0], s.display[1][1], s.display[2][0], s.display[2][1], s.white[0], s.white[1], s.minLuminance, s.maxLuminance);
    else
        std::wprintf(L"mastering display: none\n");
    if (s.lightLevel) std::wprintf(L"content light level: MaxCLL %u, MaxFALL %u cd/m2\n", s.maxCll, s.maxFall);
    else std::wprintf(L"content light level: none\n");

    // Each frame is copied to a texture of this device and waited for, a few pixels read back, so that
    // the time counts the card's decoding and not only the asking.
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = 2;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_P010;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> probe;
    device->CreateTexture2D(&td, nullptr, &probe);
    std::vector<double> childMs;
    int frames = 0;
    // `arrived`: when the first frame was there; `from`: when it had been given back (after its picture
    // was written), which the time per frame is counted from.
    double arrived = 0, from = 0, last = 0;
    ipc::Frame f{};
    while (frames < wanted) {
        ComPtr<ID3D11Texture2D> texture;
        if (!host.Acquire(5000, &texture, &f)) break;
        if (frames == 0) arrived = Now();
        if (frames == 0 && !png.empty())
            std::wprintf(SavePicture(device.Get(), context.Get(), texture.Get(), s, png) ? L"picture: %ls\n" : L"picture: could not write %ls\n", png.c_str());
        if (probe) {
            const D3D11_BOX box{0, 0, 0, 2, 2, 1};
            context->CopySubresourceRegion(probe.Get(), 0, 0, 0, 0, texture.Get(), 0, &box);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (SUCCEEDED(context->Map(probe.Get(), 0, D3D11_MAP_READ, 0, &m))) context->Unmap(probe.Get(), 0);
        }
        host.Release();
        last = Now();
        if (frames == 0) from = last;
        childMs.push_back(f.milliseconds);
        ++frames;
    }
    std::wprintf(L"frames: %d of %d (last at %.3f s, loop %u)\n", frames, wanted, f.seconds, f.loop);
    std::wprintf(L"start to opened %.1f ms, to first frame %.1f ms\n", opened - started, arrived - started);
    if (frames > 1) {
        std::vector<double> sorted = childMs;
        std::sort(sorted.begin(), sorted.end());
        double sum = 0;
        for (double v : childMs) sum += v;
        std::wprintf(L"per frame: %.2f ms taken in turn (%.1f fps); in video.exe %.2f ms on average, %.2f ms at the 95th percentile\n",
                     (last - from) / (frames - 1), 1000 * (frames - 1) / (last - from), sum / childMs.size(), sorted[(size_t)(sorted.size() * 0.95)]);
    }
    host.Stop();
    const DWORD code = host.ExitCode();
    std::wprintf(L"exit code %lu (%ls), peak memory %llu MiB\n", code, video::ExitMeaning(code).c_str(), host.PeakMemory() >> 20);
    if (!host.Error().empty()) std::wprintf(L"error: %ls\n", host.Error().c_str());
    CloseHandle(file);
    return code == STILL_ACTIVE ? 1 : (int)code;
}
