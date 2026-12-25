// What a scene from someone else may bring: its video, checked as any other video is on both sides of the
// elevation, and what is said of a file that cannot be imported.
#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/i18n.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenehost.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/texture.h"
#include "animelogon/wallpaper.h"
#include "check.h"
#include "commit.h"
#include "h264_fixture.h"
#include "sceneimport.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"
#include "transcode.h"

using namespace animelogon;

namespace {

const std::wstring kId = L"00000000000000c1";

struct Scratch {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::wstring dir;
    Scratch() {
        wchar_t temp[MAX_PATH]{}, longer[32768]{};
        GetTempPathW(MAX_PATH, temp);
        const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
        dir = std::wstring(n && n < ARRAYSIZE(longer) ? longer : temp) + L"scene-import-" + RandomHex(6);
        CHECK(paths::CreateDirectories(dir));
    }
    ~Scratch() {
        secure::RemoveTree(dir);
        if (SUCCEEDED(com)) CoUninitialize();
    }
    // An import directory in the shape the elevated commands accept.
    std::wstring Import() const {
        const std::wstring made = dir + L"\\AnimeLogon\\import\\" + RandomHex(6);
        CHECK(paths::CreateDirectories(made));
        return made;
    }
    bool Put(const std::wstring &path, const std::vector<uint8_t> &bytes) const { return scratch::WriteFileBytes(path, bytes.data(), bytes.size()); }
    bool Put(const std::wstring &path, const std::string &text) const { return scratch::WriteFileBytes(path, text.data(), text.size()); }
};

std::vector<uint8_t> Bytes(const std::string &s) { return {s.begin(), s.end()}; }
std::vector<uint8_t> Read(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(path, &bytes, 1 << 28);
    return bytes;
}

// A scene that is nothing but its video, as the settings app stages one, with a first frame of this size.
std::wstring StagedScene(const Scratch &s, const std::vector<uint8_t> &video, uint32_t width, uint32_t height) {
    const std::wstring dir = s.Import();
    CreateDirectoryW((dir + L"\\textures").c_str(), nullptr);
    texture::Info frame;
    frame.format = texture::Format::Rgba8;
    frame.width = frame.usedWidth = width;
    frame.height = frame.usedHeight = height;
    std::vector<uint8_t> tex = texture::Header(frame);
    tex.resize(texture::Layout(frame).back().offset + texture::Layout(frame).back().bytes, 255);
    const std::vector<uint8_t> grey(16 * 9 * 4, 128);
    WallpaperInfo info;
    info.kind = WallpaperKind::Scene;
    info.name = L"Film";
    info.width = 16;
    info.height = 9;
    info.sceneVideo = true;
    info.frameRateNum = 30;
    info.frameRateDen = 1;
    info.durationMs = 100;
    CHECK(s.Put(dir + L"\\scene.xml", std::string("<scene format=\"2\" name=\"Film\"><assets><video id=\"clip\" file=\"video.mp4\"/></assets>"
                                                  "<layer source=\"clip\" full=\"true\"/></scene>")) &&
          s.Put(dir + L"\\textures\\clip.tex", tex) && s.Put(dir + L"\\still.bmp", bitmap::Build(16, 9, grey.data(), grey.size())) &&
          s.Put(dir + L"\\video.mp4", video) && s.Put(dir + L"\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(info))));
    return dir;
}

}  // namespace

// The elevated side takes a scene's video only as the settings app writes one, whatever the staging says.
TEST(StagedSceneVideoIsCheckedAsAnyVideo) {
    const Scratch s;
    const scratch::PlainTarget t(s.dir + L"\\data");
    const std::vector<uint8_t> video = h264fixture::VideoMp4(s.dir + L"\\made.mp4");
    CHECK(!video.empty());
    CHECK(store::CommitWallpaper(t, kId, StagedScene(s, video, 1920, 1080)) == commit::kOk);
    CHECK(Read(store::In(t, WallpaperDir(kId) + L"\\video.mp4")) == video && store::RemoveWallpaper(t, kId) == commit::kOk);
    const auto refused = [&](const std::vector<uint8_t> &bytes, uint32_t width = 1920, uint32_t height = 1080) {
        return store::CommitWallpaper(t, kId, StagedScene(s, bytes, width, height)) != commit::kOk;
    };
    // One that starts as an MP4 does and goes on as anything.
    std::vector<uint8_t> bytes(video.begin(), video.begin() + 32);
    bytes.resize(4096, 0x5A);
    CHECK(refused(bytes));
    // One whose decoder configuration is not what its parameter sets say.
    bytes = video;
    const std::string tag = "avcC";
    const auto at = std::search(bytes.begin(), bytes.end(), tag.begin(), tag.end());
    CHECK(at != bytes.end());
    if (at != bytes.end()) at[5] ^= 1;
    CHECK(refused(bytes));
    // One with something after its end, one cut short, and one of another size than its first frame.
    bytes = video;
    bytes.push_back(0);
    CHECK(refused(bytes));
    bytes = video;
    bytes.resize(bytes.size() - 40);
    CHECK(refused(bytes));
    CHECK(refused(video, 1280, 720));
}

// A scene file or a theme package with a scene that cannot be imported is refused in words for whoever imports it,
// with what its author needs under them, and nothing is staged but what the caller removes with the directory.
TEST(SceneThatCannotBeImportedSaysWhy) {
    if constexpr (!staging::kTakesScenes) return;
    const Scratch s;
    const std::atomic<bool> cancel{false};
    const auto xml = [](const std::string &format, const std::string &more) {
        return Bytes("<scene format=\"" + format + "\" name=\"Dawn\"><assets><image id=\"sky\" file=\"art/sky.png\"/></assets>" + more +
                     "<layer source=\"sky\" full=\"true\"/></scene>");
    };
    const package::Item picture{"art/sky.png", L"", std::vector<uint8_t>(64, 1)};
    const auto zip = [](const std::vector<package::Item> &items) {
        std::vector<uint8_t> bytes;
        CHECK(package::WriteToMemory(items, &bytes, nullptr));
        return bytes;
    };
    const auto tr = [](const char *key) { return i18n::Tr(key); };
    const std::vector<uint8_t> whole = zip({{"scene.xml", L"", xml("3", "")}, picture});
    const std::vector<uint8_t> newer = zip({{"scene.xml", L"", xml("9", "")}, picture});
    const std::vector<uint8_t> wrong = zip({{"scene.xml", L"", xml("3", "\n<sparkles/>")}, picture});
    const std::vector<uint8_t> cut(whole.begin(), whole.begin() + whole.size() / 2);

    const auto scene = [&](const std::vector<uint8_t> &bytes) {
        const std::wstring file = s.dir + L"\\" + RandomHex(4) + L".alscene";
        CHECK(s.Put(file, bytes));
        const staging::Result r = staging::Scene(file, s.Import(), cancel, nullptr);
        CHECK(!r.ok);
        return r.error;
    };
    CHECK(scene(Bytes("not a scene")) == tr("scene_import.invalid_file") && scene(cut) == tr("scene_import.invalid_file"));
    CHECK(scene(newer) == tr("scene_import.newer"));
    const std::wstring line = scene(wrong);
    CHECK(line.find(tr("scene_import.scene_xml")) == 0 && line.find(L"line 2: unknown element sparkles") != std::wstring::npos);
    CHECK(scene(zip({{"scene.xml", L"", xml("3", "")}})).find(L"art/sky.png") != std::wstring::npos);
    CHECK(scene(zip({{"scene.xml", L"", xml("3", "")}, picture, {"art/more.png", L"", picture.bytes}})).find(L"art/more.png") != std::wstring::npos);

    // An id that would become the name of a device rather than of a file, whatever the asset: refused before a file is made.
    for (const char *id : {"nul", "con", "aux", "prn", "com1", "lpt9"})
        for (const bool sound : {true, false}) {
            const std::string asset = sound ? "<sound id=\"" + std::string(id) + "\" file=\"art/wind.wav\"/>" : "<image id=\"" + std::string(id) + "\" file=\"art/sky.png\"/>";
            const std::vector<uint8_t> bytes = zip({{"scene.xml", L"", Bytes("<scene format=\"3\" name=\"Dawn\"><assets>" + asset + "</assets><fill color=\"#204060\" full=\"true\"/></scene>")},
                                                    {sound ? "art/wind.wav" : "art/sky.png", L"", picture.bytes}});
            const std::wstring file = s.dir + L"\\" + RandomHex(4) + L".alscene", dir = s.Import();
            CHECK(s.Put(file, bytes));
            const staging::Result r = staging::Scene(file, dir, cancel, nullptr);
            CHECK(!r.ok && r.error.find(i18n::Tr("scene_import.device_name", {{L"name", FromUtf8(id)}})) != std::wstring::npos);
            CHECK(GetFileAttributesW((dir + L"\\wallpaper").c_str()) == INVALID_FILE_ATTRIBUTES);
        }

    const auto package = [&](const std::vector<uint8_t> &bytes) {
        const std::wstring file = s.dir + L"\\" + RandomHex(4) + L".altheme";
        CHECK(s.Put(file, zip({{"theme.xml", L"", Bytes("<theme format=\"2\" name=\"Dawn\"><wallpaper ref=\"wallpaper.alscene\" fit=\"fill\"/></theme>")},
                               {"wallpaper.alscene", L"", bytes}})));
        const staging::Result r = staging::Package(file, s.Import(), cancel, nullptr);
        CHECK(!r.ok);
        return r.error;
    };
    CHECK(package(cut) == tr("package.error.scene") && package(newer) == tr("scene_import.newer") && package(wrong) == line);
}

// A scene file and a theme package with the same scene are staged and go into the library, each as a theme over
// that scene.
TEST(SceneAndAThemePackageWithOneAreImported) {
    if constexpr (!staging::kTakesScenes) return;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC d{};
    std::wstring why;
    if (!scene::Device(&device, &why) || FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&d)) ||
        (d.VendorId == 0x1414 && d.DeviceId == 0x8c)) {
        std::printf("  skipped: no hardware adapter to import a scene with\n");
        return;
    }
    const Scratch s;
    const std::atomic<bool> cancel{false};
    const scratch::PlainTarget t(s.dir + L"\\data");
    std::vector<uint8_t> scene;
    CHECK(package::WriteToMemory({{"scene.xml", L"", Bytes("<scene format=\"3\" name=\"Dawn\"><fill color=\"#204060\" full=\"true\"/></scene>")}}, &scene, nullptr));
    const std::wstring alone = s.dir + L"\\dawn.alscene", packed = s.dir + L"\\evening.altheme";
    CHECK(s.Put(alone, scene));
    CHECK(package::Write({{"theme.xml", L"", Bytes("<theme format=\"2\" name=\"Evening\"><wallpaper ref=\"wallpaper.alscene\" fit=\"fill\"/></theme>")},
                          {"wallpaper.alscene", L"", scene}},
                         packed, &why));
    for (const bool file : {true, false}) {
        const std::wstring dir = s.Import();
        const staging::Result r = file ? staging::Scene(alone, dir, cancel, nullptr) : staging::Package(packed, dir, cancel, nullptr);
        if (!r.ok) std::printf("  %s\n", ToUtf8(r.error).c_str());
        CHECK(r.ok && r.name == (file ? L"Dawn" : L"Evening"));
        store::PackageResult made;
        CHECK(store::CommitPackage(t, dir, &made) == commit::kOk && !made.wallpaperId.empty());
        const std::vector<uint8_t> info = Read(store::In(t, WallpaperDir(made.wallpaperId) + L"\\wallpaper.ini"));
        WallpaperInfo kept;
        CHECK(ParseWallpaperInfo(FromUtf8(std::string(info.begin(), info.end())), &kept) && kept.kind == WallpaperKind::Scene);
    }
}

// A package's video is converted by the importer of videos, and what that refuses is said by its name.
TEST(SceneVideoIsImportedAsAnyVideo) {
    const Scratch s;
    const std::atomic<bool> cancel{false};
    const scratch::PlainTarget t(s.dir + L"\\data");
    const auto import = [&](const std::vector<uint8_t> &video, const std::wstring &dir) {
        const std::wstring file = s.dir + L"\\" + RandomHex(4) + L".alscene";
        std::wstring why;
        CHECK(package::Write({{"scene.xml", L"", Bytes("<scene format=\"2\" name=\"Film\"><assets><video id=\"clip\" file=\"film/clip.mp4\"/></assets>"
                                                       "<layer source=\"clip\" full=\"true\"/></scene>")},
                              {"film/clip.mp4", L"", video}},
                             file, &why));
        return staging::SceneForAuthors(file, dir, cancel, nullptr);
    };
    // None of these gets as far as the renderer.
    std::vector<uint8_t> empty = h264fixture::VideoMp4(s.dir + L"\\made.mp4");
    empty.resize(empty.size() / 2);
    for (const std::vector<uint8_t> &video : {Bytes("not a video"), std::vector<uint8_t>(70000, 7), empty}) {
        const std::wstring dir = s.Import();
        const staging::Result r = import(video, dir);
        std::printf("  %s\n", ToUtf8(r.error).c_str());
        CHECK(!r.ok && r.error.find(L"film/clip.mp4") != std::wstring::npos && r.error.size() > 24);
        CHECK(GetFileAttributesW((dir + L"\\wallpaper\\video.mp4").c_str()) == INVALID_FILE_ATTRIBUTES);
    }
    // More than a package may be is said as such.
    const std::wstring large = s.dir + L"\\large.alscene";
    const HANDLE h = CreateFileW(large.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    LARGE_INTEGER end{};
    end.QuadPart = (LONGLONG)package::kMaxArchiveBytes + 1;
    CHECK(SetFilePointerEx(h, end, nullptr, FILE_BEGIN) && SetEndOfFile(h) && CloseHandle(h));
    const staging::Result r = staging::SceneForAuthors(large, s.Import(), cancel, nullptr);
    std::printf("  %s\n", ToUtf8(r.error).c_str());
    CHECK(!r.ok && r.error.find(L"1024 MB") != std::wstring::npos);

    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC d{};
    std::wstring why;
    if (!scene::Device(&device, &why) || FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&d)) ||
        (d.VendorId == 0x1414 && d.DeviceId == 0x8c)) {
        std::printf("  skipped: no hardware adapter to import a scene with\n");
        return;
    }
    // One of 1080 lines, which is decoded with eight more.
    transcode::Drawing drawing;
    drawing.width = 1920;
    drawing.height = 1080;
    drawing.frames = 20;
    drawing.draw = [](UINT32 index, uint8_t *nv12) {
        for (int y = 0; y < 1080; ++y)
            for (int x = 0; x < 1920; ++x) nv12[y * 1920 + x] = (uint8_t)(60 + ((x + 8 * index) / 64 + y / 64) % 2 * 100);
        std::fill_n(nv12 + 1920 * 1080, 1920 * 540, (uint8_t)128);
        return true;
    };
    const std::wstring clip = s.dir + L"\\clip.mp4";
    const transcode::Drawn drawn = transcode::EncodeDrawing(drawing, clip, cancel, nullptr);
    if (!drawn.ok) {
        std::printf("  skipped: no H.264 encoder here (%s)\n", ToUtf8(drawn.error).c_str());
        return;
    }
    const std::wstring dir = s.Import();
    const staging::Result ok = import(Read(clip), dir);
    if (!ok.ok) std::printf("  %s\n", ToUtf8(ok.error).c_str());
    CHECK(ok.ok);
    store::PackageResult made;
    CHECK(store::CommitPackage(t, dir, &made) == commit::kOk && !made.wallpaperId.empty());
}
