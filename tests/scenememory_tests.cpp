// What the renderer holds while a scene is drawn for long: the pictures it draws into are kept from frame to frame, and
// as what is drawn changes size it needs others. Those it had must go in time, or a scene that moves outgrows what
// scene.exe may hold (RendererMemoryLimit) and the lock screen falls back to its still picture.
#include "check.h"
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <psapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "animelogon/scenegraph.h"
#include "animelogon/scenehost.h"
#include "animelogon/text.h"
#include "heldpictures.h"
#include "renderer.h"
using namespace animelogon;
using Microsoft::WRL::ComPtr;
namespace sg = animelogon::scenegraph;
namespace {

std::vector<std::wstring> Listed(const wchar_t *name, const wchar_t *without) {
    std::vector<wchar_t> text(32767);
    std::wstring rest = GetEnvironmentVariableW(name, text.data(), (DWORD)text.size()) ? text.data() : without;
    std::vector<std::wstring> out;
    while (!rest.empty()) {
        const size_t end = std::min(rest.find(L';'), rest.size());
        if (end) out.push_back(rest.substr(0, end));
        rest.erase(0, end + 1);
    }
    return out;
}

// The most of each fifth of a run: one that grows says so.
std::wstring Fifths(const std::vector<double> &held) {
    std::wstring out;
    for (size_t i = 0; i < 5 && !held.empty(); ++i) {
        const size_t from = std::min(held.size() * i / 5, held.size() - 1), to = std::max(held.size() * (i + 1) / 5, from + 1);
        out += Format(L" %.0f", *std::max_element(held.begin() + from, held.begin() + to));
    }
    return out;
}
}  // namespace

// With ANIMELOGON_SCENES set to imported scenes' folders, separated by ';', each is drawn for a thousand frames on this
// machine's graphics card: by scene.exe in its sandbox, as on a lock screen, measuring what that process holds, and by a
// renderer here, counting the pictures it draws into. Also, each a list with ';' between:
//   ANIMELOGON_SCENE_SIZES    displays, as 1920x1080; 3840x2160 without
//   ANIMELOGON_SCENE_QUALITY  highest, high, medium or low; high without
//   ANIMELOGON_SCENE_PIECES   how many pieces, divided at the topmost nodes; 0 without
//   ANIMELOGON_SCENE_STEPS    the scene's seconds from one frame to the next; 0.0166667 without
// and ANIMELOGON_SCENE_FRAMES, how many frames, and ANIMELOGON_SCENE_SANDBOX_ONLY, anything for scene.exe alone.
TEST(SceneRendererStaysWithinItsMemoryOnThisMachine) {
    const std::vector<std::wstring> scenes = Listed(L"ANIMELOGON_SCENES", L"");
    if (scenes.empty()) return;
    const int frames = _wtoi(Listed(L"ANIMELOGON_SCENE_FRAMES", L"1000").front().c_str());
    ComPtr<ID3D11Device> device;
    std::wstring why;
    CHECK(scene::Device(&device, &why));
    if (!device) return;
    for (const std::wstring &size : Listed(L"ANIMELOGON_SCENE_SIZES", L"3840x2160"))
    for (const std::wstring &level : Listed(L"ANIMELOGON_SCENE_QUALITY", L"high"))
    for (const std::wstring &number : Listed(L"ANIMELOGON_SCENE_PIECES", L"0"))
    for (const std::wstring &step : Listed(L"ANIMELOGON_SCENE_STEPS", L"0.0166667"))
    for (const std::wstring &dir : scenes) {
        int width = 0, height = 0;
        scene::Options options;
        CHECK(swscanf_s(size.c_str(), L"%dx%d", &width, &height) == 2 && Parse(level, &options.quality));
        scene::Files files;
        sg::Document document;
        if (!scene::LoadFiles(dir, false, &files, &document, &why)) {
            std::wprintf(L"    %s: %s\n", dir.c_str(), why.c_str());
            CHECK(false);
            continue;
        }
        options.tier = {true, 60, 1};
        options.room = scene::PiecesFor(width, height, (size_t)_wtoi(number.c_str()));
        scene::Inputs in;
        for (size_t n = document.nodes.size(); n-- > 1 && in.pieces.size() < options.room;)
            if (!document.nodes[n].id.empty()) in.pieces.insert(in.pieces.begin(), document.nodes[n].id);
        options.room = in.pieces.size();
        options.initial = in;
        const std::wstring what = Format(L"%s at %s, %s, %zu piece(s), every %s s", dir.c_str(), size.c_str(), level.c_str(), in.pieces.size(), step.c_str());
        {
            scene::Host host;
            CHECK(host.Start(device.Get(), files, width, height, options, &why));
            const HANDLE child = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, host.ProcessId());
            int drawn = 0;
            std::vector<double> held;  // MB after each frame
            bool failed = false;
            double longest = 0;  // milliseconds until a frame asked for was there, but for the first few
            LARGE_INTEGER every, from, to;
            QueryPerformanceFrequency(&every);
            for (; drawn < frames && !failed; ++drawn) {
                in.data.time = 1 + drawn * _wtof(step.c_str());
                QueryPerformanceCounter(&from);
                const LONG asked = host.SetRunning(false, in, 60, true);
                const ULONGLONG end = GetTickCount64() + 20000;
                while (!(failed = host.Failed(&why)) && GetTickCount64() < end) {
                    host.Poll();
                    if (host.Ready() && host.FrameSequence() >= asked) break;
                    Sleep(1);
                }
                QueryPerformanceCounter(&to);
                if (drawn > 3) longest = std::max(longest, (to.QuadPart - from.QuadPart) * 1000.0 / every.QuadPart);
                PROCESS_MEMORY_COUNTERS memory{};
                if (child && !failed && K32GetProcessMemoryInfo(child, &memory, sizeof(memory))) held.push_back(memory.PagefileUsage / 1048576.0);
            }
            if (child) CloseHandle(child);
            CHECK(!held.empty() && !failed);
            std::wprintf(L"    %s: scene.exe %s%d frames, MB%s, peak %llu of %llu, the longest wait %.0f ms%s%s\n", what.c_str(), failed ? L"FAILED after " : L"", drawn, Fifths(held).c_str(),
                         host.PeakMemory() >> 20, host.MemoryLimit() >> 20, longest, failed ? L": " : L"", failed ? why.c_str() : L"");
            std::fflush(stdout);
        }
        if (GetEnvironmentVariableW(L"ANIMELOGON_SCENE_SANDBOX_ONLY", nullptr, 0)) continue;
        const scene::PieceLayout layout(width, height, options.room);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = (UINT)layout.TextureWidth(); d.Height = (UINT)layout.TextureHeight();
        d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> output;
        CHECK(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &output)));
        const HeldPictures counted(device.Get());
        scene::Renderer renderer;
        if (!renderer.Open(device.Get(), files, width, height, 0, &why)) { CHECK(false); continue; }
        renderer.SetQuality(options.quality);
        const float scale = options.quality == RenderQuality::Medium ? .75f : options.quality == RenderQuality::Low ? .5f : 1.f;
        // MB of pictures after each frame, MB the process holds, and the frame's milliseconds until the card had done it.
        std::vector<double> held, all, took;
        LARGE_INTEGER every, from, to;
        QueryPerformanceFrequency(&every);
        for (int i = 0; i < frames; ++i) {
            in.data.time = 1 + i * _wtof(step.c_str());
            float ms = 0;
            scene::PiecesDrawn pieces;
            QueryPerformanceCounter(&from);
            const bool drew = renderer.Draw(in, nullptr, output.Get(), scale, &ms, &why, true, options.room, &pieces);
            CHECK(drew);
            if (!drew) { std::wprintf(L"    %s\n", why.c_str()); break; }
            QueryPerformanceCounter(&to);
            held.push_back(HeldPictures::bytes / 1048576.0);
            PROCESS_MEMORY_COUNTERS memory{};
            if (K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory))) all.push_back(memory.PagefileUsage / 1048576.0);
            if (i > 10) took.push_back((to.QuadPart - from.QuadPart) * 1000.0 / every.QuadPart);
        }
        std::sort(took.begin(), took.end());
        if (!took.empty())
            std::wprintf(L"    %s: a frame %.2f ms, 99 in 100 within %.2f, the longest %.2f, %zu over 16.7\n", what.c_str(), took[took.size() / 2],
                         took[took.size() * 99 / 100], took.back(), (size_t)(took.end() - std::upper_bound(took.begin(), took.end(), 16.7)));
        std::wprintf(L"    %s: textures %llu MB, pictures MB%s, peak %llu, %llu made, all this process holds MB%s; at the peak:", what.c_str(), renderer.TextureBytes() >> 20, Fifths(held).c_str(),
                     HeldPictures::most >> 20, HeldPictures::made, Fifths(all).c_str());
        for (const auto &[kind, n] : HeldPictures::kindsAtMost) std::wprintf(L" %d of %s;", n, kind.c_str());
        std::wprintf(L"\n");
        std::fflush(stdout);
    }
}
