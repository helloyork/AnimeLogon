// The settings app's pictures of themes (app/src/pictures.h, wall.h): the wall of displays when
// spanning, and the components alone as a layer over a video the page plays. Drawn by the logon
// screen's own renderer, on WARP where there is no graphics card.
#include "check.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/aperture.h"
#include "animelogon/bitmap.h"
#include "animelogon/blur.h"
#include "animelogon/clock.h"
#include "animelogon/components.h"
#include "animelogon/data.h"
#include "animelogon/i18n.h"
#include "animelogon/monitors.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "format1_builtins.h"
#include "json.h"
#include "library.h"
#include "livepanels.h"
#include "oneminute.h"
#include "parts.h"
#include "pictures.h"
#include "wall.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace {

const std::wstring kTheme = L"cccccccccccccccc";

// One theme: the built-in wallpaper and the clock at the bottom left.
class OneThemeStore : public ThemeStore {
public:
    bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *why) const override {
        if (id == kDefaultTheme) return *t = theme::Default(), true;
        if (id != kTheme) return false;
        return theme::Parse("<theme format=\"1\" name=\"W\"><wallpaper ref=\"default\" fit=\"fill\"/>"
                            "<component id=\"clock\" ref=\"clock\"><set key=\"p1.anchor\" value=\"bottom-left\"/>"
                            "</component></theme>",
                            theme::Form::Installed, t, why);
    }
    bool LoadWallpaper(const std::wstring &, WallpaperInfo *, std::wstring *) const override { return false; }
    bool LoadComponent(const std::wstring &id, skin::Skin *s, std::wstring *) const override {
        return id == kClockComponent && BuiltInComponent(id, s);
    }
};

class OneThemeStores : public app::Stores {
public:
    OneThemeStore store;
    std::vector<WallpaperInfo> wallpapers;
    const ThemeStore &Store() const override { return store; }
    std::vector<ThemeEntry> Themes() const override {
        return {{kDefaultTheme, L"默认", L"AnimeLogon", true}, {kTheme, L"W", L"", false}};
    }
    std::vector<WallpaperInfo> Wallpapers() const override { return wallpapers; }
    std::vector<ComponentEntry> Components() const override { return {{kClockComponent, L"时钟", L"AnimeLogon", true}}; }
    Settings ReadSettings() const override { return ParseSettings(L"theme = " + kTheme + L"\r\n"); }
    bool WriteSettings(const std::wstring &) const override { return true; }
};

MonitorInfo Monitor(const wchar_t *key, RECT rect, bool primary) {
    MonitorInfo m;
    m.key = key;
    m.rect = rect;
    m.primary = primary;
    return m;
}

// A 1920 x 1080 main display, and a 1280 x 1024 one to its right, 56 pixels lower.
std::vector<MonitorInfo> TwoDisplays() {
    return {Monitor(L"main", {0, 0, 1920, 1080}, true), Monitor(L"side", {1920, 56, 3200, 1080}, false)};
}

bool Within(const D2D1_RECT_F &r, const RECT &screen) {
    return r.left >= screen.left - 0.5f && r.top >= screen.top - 0.5f && r.right <= screen.right + 0.5f &&
           r.bottom <= screen.bottom + 0.5f && r.right > r.left && r.bottom > r.top;
}

// A second of one colour as H.264, 320 x 180: not whole macroblocks, so the decoded frame is
// taller than the picture. False where Media Foundation cannot encode H.264.
bool SolidClip(const std::wstring &path) {
    constexpr UINT32 w = 320, h = 180, fps = 10;
    auto type = [&](const GUID &subtype) {
        ComPtr<IMFMediaType> t;
        MFCreateMediaType(&t);
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        t->SetGUID(MF_MT_SUBTYPE, subtype);
        t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, w, h);
        MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, fps, 1);
        MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (subtype == MFVideoFormat_H264) t->SetUINT32(MF_MT_AVG_BITRATE, 500000);
        return t;
    };
    ComPtr<IMFSinkWriter> writer;
    DWORD stream = 0;
    if (FAILED(MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr, &writer)) ||
        FAILED(writer->AddStream(type(MFVideoFormat_H264).Get(), &stream)) ||
        FAILED(writer->SetInputMediaType(stream, type(MFVideoFormat_NV12).Get(), nullptr)) || FAILED(writer->BeginWriting()))
        return false;
    // Y 150, U 60, V 200: a strong orange.
    std::vector<uint8_t> nv12(w * h * 3 / 2, 150);
    for (size_t i = w * h; i < nv12.size(); i += 2) nv12[i] = 60, nv12[i + 1] = 200;
    for (UINT32 f = 0; f < fps; ++f) {
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> sample;
        BYTE *p = nullptr;
        if (FAILED(MFCreateMemoryBuffer((DWORD)nv12.size(), &buffer)) || FAILED(buffer->Lock(&p, nullptr, nullptr))) return false;
        memcpy(p, nv12.data(), nv12.size());
        buffer->Unlock();
        buffer->SetCurrentLength((DWORD)nv12.size());
        if (FAILED(MFCreateSample(&sample))) return false;
        sample->AddBuffer(buffer.Get());
        sample->SetSampleTime((LONGLONG)f * 10000000 / fps);
        sample->SetSampleDuration(10000000 / fps);
        if (FAILED(writer->WriteSample(stream, sample.Get()))) return false;
    }
    return SUCCEEDED(writer->Finalize());
}

// The theme of OneThemeStores showing `video` as its wallpaper, given in the settings.
class VideoThemeStores : public OneThemeStores {
public:
    explicit VideoThemeStores(const std::wstring &video) {
        WallpaperInfo w;
        w.id = kVideo;
        w.kind = WallpaperKind::Video;
        w.videoPath = video;
        w.width = 320;
        w.height = 180;
        wallpapers.push_back(w);
    }
    Settings ReadSettings() const override {
        return ParseSettings(L"theme = " + kTheme + L"\r\ntheme." + kTheme + L".wallpaper = " + kVideo + L"\r\n");
    }
    static constexpr const wchar_t *kVideo = L"dddddddddddddddd";
};

// The files in `dir`, by name.
std::vector<std::wstring> FilesIn(const std::wstring &dir) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW f{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return names;
    do
        if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(f.cFileName);
    while (FindNextFileW(h, &f));
    FindClose(h);
    std::sort(names.begin(), names.end());
    return names;
}

// Waits up to ten seconds for `dir` to hold one file, and that not `was`; its name, or nothing. A file still
// being written (Keep writes `<name>.<thread>.part` and then renames it) is not counted: on a busy machine
// the poll can come while it is there.
std::wstring OneFileIn(const std::wstring &dir, const std::wstring &was = L"") {
    for (int tries = 0; tries < 500; ++tries) {
        std::vector<std::wstring> names = FilesIn(dir);
        names.erase(std::remove_if(names.begin(), names.end(), [](const std::wstring &n) { return n.size() > 5 && n.compare(n.size() - 5, 5, L".part") == 0; }), names.end());
        if (names.size() == 1 && names[0] != was) return names[0];
        Sleep(20);
    }
    return L"";
}

// Orange, as SolidClip's frames are, in the middle of the picture.
bool Orange(const Picture &p) {
    const uint8_t *mid = &p.bgra[((size_t)(p.height / 2) * p.width + p.width / 2) * 4];
    return mid[2] > 180 && mid[0] < 90;
}

}  // namespace

TEST(AppWallFollowsTheDisplays) {
    const std::vector<MonitorInfo> two = TwoDisplays();
    Settings s;
    s.monitorMode = MonitorMode::Span;
    // The wall is 3200 x 1080: a picture 640 wide is 216 tall.
    CHECK(app::PictureHeight(s, two, &two[0], 640) == 216);
    std::vector<app::Screen> wall = app::Wall(s, two, 640, 216);
    CHECK(wall.size() == 2);
    CHECK(wall[0].rect.left == 0 && wall[0].rect.top == 0 && wall[0].rect.right == 384 && wall[0].rect.bottom == 216);
    CHECK(wall[1].rect.left == 384 && wall[1].rect.top == 11 && wall[1].rect.right == 640 && wall[1].rect.bottom == 216);
    // Components start on the main display, unless they are shown on every one.
    CHECK(wall[0].components && !wall[1].components);
    s.componentDisplays = ComponentDisplays::All;
    wall = app::Wall(s, two, 640, 216);
    CHECK(wall[0].components && wall[1].components);

    // Not spanning, or one display: the picture is the display it is shown on.
    s.monitorMode = MonitorMode::Duplicate;
    CHECK(app::Wall(s, two, 640, 216).empty() && app::PictureHeight(s, two, &two[1], 640) == 512);
    s.monitorMode = MonitorMode::Span;
    const std::vector<MonitorInfo> one{two[0]};
    CHECK(app::Wall(s, one, 640, 360).empty() && app::PictureHeight(s, one, &one[0], 640) == 360);
    CHECK(app::PictureHeight(s, {}, nullptr, 160) == 90);
}

TEST(AppPicturesDrawComponentsOnEachScreenOfTheWall) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    OneThemeStores stores;
    app::Library library(stores);
    app::Pictures pictures(library);
    const theme::Theme t = library.Edited(kTheme);

    Settings s;
    s.monitorMode = MonitorMode::Span;
    s.componentDisplays = ComponentDisplays::All;
    const std::vector<app::Screen> wall = app::Wall(s, TwoDisplays(), 640, 216);
    Picture p;
    std::vector<app::Bound> bounds;
    CHECK(pictures.Theme(t, 640, 216, app::Draw::Everything, &p, &bounds, &wall));
    CHECK(p.width == 640 && p.height == 216 && p.bgra.size() == 640u * 216 * 4);
    bool on[2] = {false, false};
    for (const app::Bound &b : bounds) {
        CHECK(b.instance == L"clock" && b.screen < 2);
        if (b.screen >= 2) continue;
        on[b.screen] = true;
        CHECK(Within(b.rect, wall[b.screen].rect));
    }
    CHECK(on[0] && on[1]);

    // Only the main display shows them.
    std::vector<app::Screen> mainOnly = wall;
    mainOnly[1].components = false;
    bounds.clear();
    CHECK(pictures.Theme(t, 640, 216, app::Draw::Everything, &p, &bounds, &mainOnly));
    CHECK(!bounds.empty());
    for (const app::Bound &b : bounds) CHECK(b.screen == 0 && Within(b.rect, mainOnly[0].rect));
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(AppPicturesShowAVideoWallpapersFirstFrame) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool mf = SUCCEEDED(MFStartup(MF_VERSION));
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"animelogon-solid-" + std::to_wstring(GetCurrentProcessId()) + L".mp4";
    if (!mf || !SolidClip(path)) {
        std::printf("  skipped: Media Foundation cannot encode H.264 here\n");
    } else {
        OneThemeStores stores;
        WallpaperInfo w;
        w.id = L"dddddddddddddddd";
        w.kind = WallpaperKind::Video;
        w.videoPath = path;
        w.width = 320;
        w.height = 180;
        stores.wallpapers.push_back(w);
        app::Library library(stores);
        app::Pictures pictures(library);
        Picture p;
        CHECK(pictures.Wallpaper(w.id, Scaling::Fill, 64, 36, &p) && p.width == 64 && p.height == 36);
        // Orange, not the dark built-in wallpaper shown in place of one that cannot be read; down to
        // the last row, which comes from the picture and not from the padding the decoder adds.
        const uint8_t *mid = &p.bgra[((size_t)18 * 64 + 32) * 4], *low = &p.bgra[((size_t)35 * 64 + 32) * 4];
        CHECK(mid[2] > 180 && mid[0] < 90);
        CHECK(low[2] > 180 && low[0] < 90);
    }
    DeleteFileW(path.c_str());
    if (mf) MFShutdown();
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(AppPicturesKeepAVideosFirstFrameForTheNextStart) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool mf = SUCCEEDED(MFStartup(MF_VERSION));
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    const std::wstring tag = std::to_wstring(GetCurrentProcessId());
    const std::wstring path = std::wstring(temp) + L"animelogon-kept-" + tag + L".mp4";
    const std::wstring cache = std::wstring(temp) + L"animelogon-kept-" + tag;
    secure::RemoveTree(cache);
    if (!mf || !SolidClip(path)) {
        std::printf("  skipped: Media Foundation cannot encode H.264 here\n");
    } else {
        VideoThemeStores stores(path);
        auto shown = [&](Picture *p) {
            app::Library library(stores);
            app::Pictures pictures(library);
            pictures.Preload(kTheme, cache);
            return pictures.Wallpaper(VideoThemeStores::kVideo, Scaling::Fill, 64, 36, p);
        };
        // The theme's wallpaper is read as soon as the stills are preloaded, before anything asks for
        // it, and its first frame is kept: one file, named by the wallpaper.
        std::wstring kept;
        {
            app::Library library(stores);
            app::Pictures pictures(library);
            pictures.Preload(kTheme, cache);
            kept = OneFileIn(cache);
            CHECK(kept.rfind(std::wstring(VideoThemeStores::kVideo) + L"-", 0) == 0 && kept.size() > 4 &&
                  kept.substr(kept.size() - 4) == L".png");
            Picture p;
            CHECK(pictures.Wallpaper(VideoThemeStores::kVideo, Scaling::Fill, 64, 36, &p) && Orange(p));
        }

        // The next start reads it from there rather than from the video: a blue picture put in its
        // place is what shows.
        Picture blue;
        blue.width = 320;
        blue.height = 180;
        blue.bgra.assign((size_t)320 * 180 * 4, 0xFF);
        for (size_t i = 0; i < blue.bgra.size(); i += 4) blue.bgra[i + 1] = 0x20, blue.bgra[i + 2] = 0x20;
        CHECK(SavePicture(cache + L"\\" + kept, blue));
        Picture p;
        CHECK(shown(&p) && p.bgra[0] > 180 && p.bgra[2] < 90);

        // A video written again is read again, and kept in place of what was kept of it.
        HANDLE video = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        FILETIME written{};
        CHECK(video != INVALID_HANDLE_VALUE && GetFileTime(video, nullptr, nullptr, &written));
        ULARGE_INTEGER later{{written.dwLowDateTime, written.dwHighDateTime}};
        later.QuadPart += 10ull * 10000000;
        written = {later.LowPart, later.HighPart};
        CHECK(SetFileTime(video, nullptr, nullptr, &written));
        CloseHandle(video);
        {
            app::Library library(stores);
            app::Pictures pictures(library);
            pictures.Preload(kTheme, cache);
            CHECK(pictures.Wallpaper(VideoThemeStores::kVideo, Scaling::Fill, 64, 36, &p) && Orange(p));
            const std::wstring again = OneFileIn(cache, kept);
            CHECK(!again.empty() && again.rfind(std::wstring(VideoThemeStores::kVideo) + L"-", 0) == 0);
            kept = again;
        }

        // What was kept of a wallpaper no longer installed goes; the installed one's stays.
        CHECK(CopyFileW((cache + L"\\" + kept).c_str(), (cache + L"\\eeeeeeeeeeeeeeee-1-1.png").c_str(), FALSE));
        {
            app::Library library(stores);
            app::Pictures pictures(library);
            pictures.Preload(kTheme, cache);
            CHECK(OneFileIn(cache) == kept);
            CHECK(pictures.Wallpaper(VideoThemeStores::kVideo, Scaling::Fill, 64, 36, &p) && Orange(p));
        }

        // Without a directory to keep them in, the stills are only read.
        secure::RemoveTree(cache);
        {
            app::Library library(stores);
            app::Pictures pictures(library);
            pictures.Preload(kTheme, L"");
            CHECK(pictures.Wallpaper(VideoThemeStores::kVideo, Scaling::Fill, 64, 36, &p) && Orange(p));
        }
        CHECK(GetFileAttributesW(cache.c_str()) == INVALID_FILE_ATTRIBUTES);
    }
    secure::RemoveTree(cache);
    DeleteFileW(path.c_str());
    if (mf) MFShutdown();
    if (SUCCEEDED(co)) CoUninitialize();
}

// A theme drawn on another thread, as the library draws its pictures, the moment its wallpaper starts being read: the
// first frame is waited for there, not where the drawing was asked for, and the picture, with the clock over it, is
// the one Theme draws.
TEST(AppPicturesDrawAThemeAsideAsTheyDrawIt) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool mf = SUCCEEDED(MFStartup(MF_VERSION));
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"animelogon-aside-" + std::to_wstring(GetCurrentProcessId()) + L".mp4";
    if (!mf || !SolidClip(path)) {
        std::printf("  skipped: Media Foundation cannot encode H.264 here\n");
    } else {
        VideoThemeStores stores(path);
        // Drawn again should the minute change between the two pictures: the clock shows it.
        bool same = false;
        for (int tries = 0; tries < 2 && !same; ++tries) {
            app::Library library(stores);
            app::Pictures pictures(library);
            pictures.Preload(kTheme, L"");
            SYSTEMTIME before{}, after{};
            GetLocalTime(&before);
            const std::function<bool(Picture *)> drawing =
                pictures.ThemeAside(library.Edited(kTheme), 320, 180, app::Draw::Everything, {}, kTheme, {});
            Picture aside, drawn;
            bool ok = false;
            std::thread([&] {
                const HRESULT there = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                ok = drawing && drawing(&aside);
                if (SUCCEEDED(there)) CoUninitialize();
            }).join();
            CHECK(ok && Orange(aside));
            CHECK(pictures.Theme(library.Edited(kTheme), 320, 180, app::Draw::Everything, &drawn, nullptr, nullptr, L"", nullptr, kTheme));
            GetLocalTime(&after);
            same = aside.width == drawn.width && aside.height == drawn.height && aside.bgra == drawn.bgra;
            if (!same) CHECK(tries == 0 && before.wMinute != after.wMinute);
        }
        CHECK(same);
    }
    DeleteFileW(path.c_str());
    if (mf) MFShutdown();
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(AppPicturesLayerIsTheComponentsAlone) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    OneThemeStores stores;
    app::Library library(stores);
    app::Pictures pictures(library);
    Picture layer;
    std::vector<app::Bound> bounds;
    CHECK(pictures.Theme(library.Edited(kTheme), 320, 180, app::Draw::ComponentsOnly, &layer, &bounds));
    CHECK(layer.width == 320 && layer.height == 180 && !bounds.empty());
    // Nothing at the top right, far from the clock at the bottom left; something where it is.
    auto alpha = [&](UINT x, UINT y) { return layer.bgra[((size_t)y * layer.width + x) * 4 + 3]; };
    CHECK(alpha(315, 4) == 0 && alpha(200, 20) == 0);
    unsigned covered = 0;
    for (const app::Bound &b : bounds)
        if (b.key == L"p1")
            for (UINT y = (UINT)b.rect.top; y < (UINT)b.rect.bottom && y < layer.height; ++y)
                for (UINT x = (UINT)b.rect.left; x < (UINT)b.rect.right && x < layer.width; ++x) covered += alpha(x, y) > 0;
    CHECK(covered > 0);
    // Premultiplied: no colour brighter than its coverage.
    bool premultiplied = true;
    for (size_t i = 0; i < layer.bgra.size(); i += 4)
        for (size_t c = 0; c < 3; ++c) premultiplied = premultiplied && layer.bgra[i + c] <= layer.bgra[i + 3];
    CHECK(premultiplied);
    const std::vector<uint8_t> png = app::Png(layer);
    CHECK(png.size() > 8 && png[0] == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G');
    if (SUCCEEDED(co)) CoUninitialize();
}

// The component library's picture of the countdown shows its days, drawn with the date a countdown
// added today starts with (components.h StartingValues), which is always ahead; on a fixed day long
// after its default date, CountdownStartsWithADayAhead.
TEST(AppPicturesShowTheCountdown) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct BuiltIns : ThemeStore {
        bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *) const override {
            return id == kDefaultTheme && (*t = theme::Default(), true);
        }
        bool LoadWallpaper(const std::wstring &, WallpaperInfo *, std::wstring *) const override { return false; }
        bool LoadComponent(const std::wstring &c, skin::Skin *s, std::wstring *) const override { return BuiltInComponent(c, s); }
    };
    struct BuiltInStores : app::Stores {
        BuiltIns store;
        const ThemeStore &Store() const override { return store; }
        std::vector<ThemeEntry> Themes() const override { return {{kDefaultTheme, L"D", L"", true}}; }
        std::vector<WallpaperInfo> Wallpapers() const override { return {}; }
        std::vector<ComponentEntry> Components() const override { return {{L"countdown", L"倒计时", L"AnimeLogon", true}}; }
        Settings ReadSettings() const override { return {}; }
        bool WriteSettings(const std::wstring &) const override { return true; }
    } stores;
    app::Library library(stores);
    app::Pictures pictures(library);
    Picture p;
    CHECK(pictures.Component(L"countdown", 480, 270, &p));
    const RECT drawn = app::Visible(p.bgra.data(), p.width, p.height);
    CHECK(!IsRectEmpty(&drawn));
    if (SUCCEEDED(co)) CoUninitialize();
}

// The settings app's pictures of a theme -- the library's, the theme page's stage, the lock-screen
// preview's -- draw the built-in clock and the quote of the day as the logon screen draws them with
// the same clock settings, whatever this computer's own regional format is: 24-hour in Chinese,
// 12-hour in Japanese with the long date, 12-hour in English with neither the marker nor a date. The
// logon screen evaluates a format 2 component where it draws it, with the clock settings and the
// signed-in person's format; so must the pictures.
TEST(AppPicturesDrawTheClockAsTheClockSettingsSay) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const std::wstring id = L"c2c2c2c2c2c2c2c2";
    struct ClockStore : ThemeStore {
        std::wstring id;
        bool LoadTheme(const std::wstring &theme, theme::Theme *t, std::wstring *why) const override {
            if (theme == kDefaultTheme) return *t = theme::Default(), true;
            if (theme != id) return false;
            return theme::Parse("<theme format=\"1\" name=\"C\"><wallpaper ref=\"default\" fit=\"fill\"/>"
                                "<component id=\"clock\" ref=\"clock\"/>"
                                "<component id=\"quote\" ref=\"quote\"><set key=\"p1.anchor\" value=\"bottom\"/></component>"
                                "</theme>",
                                theme::Form::Installed, t, why);
        }
        bool LoadWallpaper(const std::wstring &, WallpaperInfo *, std::wstring *) const override { return false; }
        bool LoadComponent(const std::wstring &c, skin::Skin *s, std::wstring *) const override { return BuiltInComponent(c, s); }
    };
    struct ClockStores : app::Stores {
        ClockStore store;
        std::wstring settings;
        const ThemeStore &Store() const override { return store; }
        std::vector<ThemeEntry> Themes() const override { return {{kDefaultTheme, L"D", L"", true}, {store.id, L"C", L"", false}}; }
        std::vector<WallpaperInfo> Wallpapers() const override { return {}; }
        std::vector<ComponentEntry> Components() const override {
            return {{kClockComponent, L"时钟", L"AnimeLogon", true}, {L"quote", L"每日一句", L"AnimeLogon", true}};
        }
        Settings ReadSettings() const override { return ParseSettings(settings); }
        bool WriteSettings(const std::wstring &) const override { return true; }
    } stores;
    stores.store.id = id;
    struct Case {
        const char *name;
        const wchar_t *clock;  // settings.ini's clock keys
    };
    const Case cases[] = {
        {"24-hour, Chinese", L"clock_hours = 24\r\nclock_language = zh-CN\r\n"},
        {"12-hour, Japanese, long date", L"clock_hours = 12\r\nclock_date = long\r\nclock_language = ja-JP\r\n"},
        {"12-hour, English, no marker, no date", L"clock_hours = 12\r\nclock_ampm = false\r\nclock_date = none\r\nclock_language = en-US\r\n"},
    };
    constexpr UINT W = 640, H = 360;
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    const data::Snapshot sample = data::Sample((uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime);
    const app::LockMoment lockMoment{sample, L""};
    stores.settings = L"theme = " + id + L"\r\n";
    app::Library library(stores);
    app::Pictures pictures(library);
    std::vector<Picture> drawn;
    for (const Case &c : cases) {
        stores.settings = L"theme = " + id + L"\r\n" + c.clock;
        library.Reload();
        const theme::Theme t = library.Edited(id);
        CHECK(t.components.size() == 2);
        // As the logon screen draws the same placements: each evaluated where it is drawn, at `now`,
        // with the clock settings and this person's regional format.
        auto locked = [&](const SYSTEMTIME &now, Picture *out) {
            SkinPreview preview;
            Picture part;
            part.width = W;
            part.height = H;
            part.bgra.assign((size_t)W * H * 4, 0);
            for (const theme::Instance &i : t.components) {
                skin::Skin s;
                if (!library.LoadSkin(i.ref, &s) || !s.format2) return false;
                skin::Values values;
                for (const auto &[key, value] : i.sets)
                    if (skin::Accepts(s, key, value)) values[key] = value;
                Picture next;
                if (!preview.Render(part, std::make_shared<const alc::Instance>(s.format2, values), true, library.settings().clock,
                                    app::UserFormat(), now, &next, nullptr, true, &sample))
                    return false;
                part = std::move(next);
            }
            *out = std::move(part);
            return true;
        };
        // The picture reads the clock itself: compared with the logon screen's at a time of the same
        // minute, drawing again should the minute turn while it is drawn.
        Picture shown, lock;
        bool compared = false;
        for (int attempt = 0; attempt < 3 && !compared; ++attempt) {
            SYSTEMTIME before{}, after{};
            GetLocalTime(&before);
            CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &shown, nullptr, nullptr, L"", &lockMoment));
            GetLocalTime(&after);
            if (before.wMinute != after.wMinute || before.wHour != after.wHour || before.wDay != after.wDay) continue;
            CHECK(locked(before, &lock));
            compared = true;
        }
        CHECK(compared && shown.bgra.size() == (size_t)W * H * 4 && lock.bgra.size() == shown.bgra.size());
        size_t apart = 0;
        for (size_t k = 0; k + 3 < shown.bgra.size() && k + 3 < lock.bgra.size(); k += 4) {
            bool differs = false;
            for (size_t ch = 0; ch < 4; ++ch) differs = differs || std::abs((int)shown.bgra[k + ch] - (int)lock.bgra[k + ch]) > 12;
            apart += differs;
        }
        if (apart) std::printf("  %s: %zu pixels apart from the logon screen's\n", c.name, apart);
        CHECK(apart == 0);
        drawn.push_back(std::move(shown));
    }
    // And the settings make a difference: no two of these pictures are the same.
    CHECK(drawn.size() == 3 && drawn[0].bgra != drawn[1].bgra && drawn[1].bgra != drawn[2].bgra && drawn[0].bgra != drawn[2].bgra);
    if (SUCCEEDED(co)) CoUninitialize();
}

namespace {

// A library of one theme, `id`, made of built-in components, with the built-in wallpaper.
struct BuiltInThemeStores : app::Stores {
    struct Store : ThemeStore {
        std::wstring id;
        std::string xml;
        bool LoadTheme(const std::wstring &theme, theme::Theme *t, std::wstring *why) const override {
            if (theme == kDefaultTheme) return *t = theme::Default(), true;
            return theme == id && theme::Parse(xml, theme::Form::Installed, t, why);
        }
        bool LoadWallpaper(const std::wstring &, WallpaperInfo *, std::wstring *) const override { return false; }
        bool LoadComponent(const std::wstring &c, skin::Skin *s, std::wstring *) const override { return BuiltInComponent(c, s); }
    } store;
    BuiltInThemeStores(const std::wstring &id, std::string xml) {
        store.id = id;
        store.xml = std::move(xml);
    }
    const ThemeStore &Store() const override { return store; }
    std::vector<ThemeEntry> Themes() const override { return {{kDefaultTheme, L"D", L"", true}, {store.id, L"T", L"", false}}; }
    std::vector<WallpaperInfo> Wallpapers() const override { return {}; }
    std::vector<ComponentEntry> Components() const override {
        std::vector<ComponentEntry> all;
        for (const std::wstring &c : BuiltInComponents()) all.push_back({c, c, L"AnimeLogon", true});
        return all;
    }
    Settings ReadSettings() const override { return ParseSettings(L"theme = " + store.id + L"\r\n"); }
    bool WriteSettings(const std::wstring &) const override { return true; }
};

uint64_t UtcNow() {
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    return (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime;
}

// The pixels of two pictures of one size that tell apart, beyond rounding.
size_t PixelsApart(const Picture &a, const Picture &b) {
    if (a.bgra.size() != b.bgra.size()) return SIZE_MAX;
    size_t apart = 0;
    for (size_t k = 0; k + 3 < a.bgra.size(); k += 4) {
        bool differs = false;
        for (size_t ch = 0; ch < 4; ++ch) differs = differs || std::abs((int)a.bgra[k + ch] - (int)b.bgra[k + ch]) > 12;
        apart += differs;
    }
    return apart;
}

// The pixels something is drawn on, over nothing.
size_t PixelsDrawn(const Picture &p) {
    size_t drawn = 0;
    for (size_t k = 3; k < p.bgra.size(); k += 4) drawn += p.bgra[k] > 12;
    return drawn;
}

// What the lock-screen preview's data is made of on a machine that gave only these: the battery,
// what plays (nothing, unless the test says), its cover, the keyboard and the account picture --
// what Host::LockData reads before the machine's own counters and network come in.
constexpr unsigned kReadAtOnce = data::kBatteryPart | data::kMediaPart | data::kCoverPart | data::kKeyboardPart | data::kPicturePart;

}  // namespace

// A component that blends with the wallpaper, where the page plays the wallpaper: left out of the picture of
// the components, drawn from frames of its own over nothing, and said to be laid over the wallpaper by its
// blend. Laid so as CSS's mix-blend-mode lays it, it is what the logon screen draws.
TEST(AppSaysHowThePageBlendsAComponentWithAWallpaperItPlays) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    constexpr UINT W = 960, H = 540;
    const auto multiply = [](double b, double s) { return b * s; };
    const auto screen = [](double b, double s) { return b + s - b * s; };
    const auto hard = [=](double b, double s) { return s <= 0.5 ? multiply(b, 2 * s) : screen(b, 2 * s - 1); };
    const auto overlay = [=](double b, double s) { return hard(s, b); };
    const auto difference = [](double b, double s) { return std::fabs(b - s); };
    const auto soft = [](double b, double s) {
        const double d = b <= 0.25 ? ((16 * b - 12) * b + 4) * b : std::sqrt(b);
        return s <= 0.5 ? b - (1 - 2 * s) * b * (1 - b) : b + (2 * s - 1) * (d - b);
    };
    using Lay = std::function<double(double, double)>;
    const std::vector<std::pair<const char *, Lay>> modes = {{"overlay", overlay}, {"soft-light", soft}, {"screen", screen}, {"multiply", multiply}, {"difference", difference}};
    for (const auto &[mode, lay] : modes) {
        BuiltInThemeStores stores(kTheme, std::string("<theme format=\"1\" name=\"W\"><wallpaper ref=\"default\" fit=\"fill\"/>"
                                                      "<component id=\"date\" ref=\"date_card\"><set key=\"p1.anchor\" value=\"center\"/><set key=\"card.blur\" value=\"0\"/><set key=\"reflection.edge\" value=\"left\"/><set key=\"reflection.opacity\" value=\"0.8\"/><set key=\"blend.mode\" value=\"") +
                                              mode + "\"/></component><component id=\"plain\" ref=\"text\"><set key=\"content.title\" value=\"Words\"/></component></theme>");
        app::Library library(stores);
        app::LivePanels live(library);
        app::Pictures pictures(library);
        const theme::Theme t = library.Edited(kTheme);
        // The words over it, which blend with nothing, are drawn from frames with it.
        CHECK(live.Panels(t).empty() && live.Panels(t, false, true) == (std::vector<std::wstring>{L"date.p1", L"plain.p1"}));
        theme::Theme alone = t;
        alone.components.resize(1);
        Picture whole, wallpaper, frame;
        std::vector<app::Bound> bounds;
        CHECK(pictures.Theme(alone, W, H, app::Draw::Everything, &whole, &bounds) && pictures.Theme(alone, W, H, app::Draw::WallpaperOnly, &wallpaper));
        CHECK(!bounds.empty() && ToUtf8(skin::CssName(bounds.front().blend)) == mode);
        RECT where{};
        int next = 0;
        bool same = false;
        skin::Blend blend = skin::Blend::Normal;
        CHECK(live.Frame(L"stage", t, L"date", 1, W, H, nullptr, true, &frame, &where, nullptr, &next, nullptr, nullptr, &blend) && ToUtf8(skin::CssName(blend)) == mode);
        // Also where nothing changed, and for a component that is laid over as any.
        blend = skin::Blend::Normal;
        CHECK(live.Frame(L"stage", t, L"date", 1, W, H, nullptr, true, &frame, &where, &same, &next, nullptr, nullptr, &blend) && ToUtf8(skin::CssName(blend)) == mode);
        Picture other;
        RECT there{};
        CHECK(live.Frame(L"stage", t, L"plain", 1, W, H, nullptr, true, &other, &there, nullptr, &next, nullptr, nullptr, &blend) && blend == skin::Blend::Normal);
        int most = 0;
        size_t drawn = 0;
        for (UINT y = 0; y < frame.height; ++y)
            for (UINT x = 0; x < frame.width; ++x) {
                const uint8_t *s = &frame.bgra[((size_t)y * frame.width + x) * 4];
                const size_t at = ((size_t)(where.top + y) * W + where.left + x) * 4;
                const double a = s[3] / 255.0;
                drawn += s[3] > 100;
                for (int c = 0; c < 3; ++c) {
                    const double b = wallpaper.bgra[at + c] / 255.0, own = a > 0 ? std::min(1.0, s[c] / 255.0 / a) : 0.0;
                    const double laid = (1 - a) * b + a * lay(b, own);
                    most = std::max(most, std::abs((int)std::lround(laid * 255) - (int)whole.bgra[at + c]));
                }
            }
        std::printf("  %s: %zu pixels, at most %d levels apart\n", mode, drawn, most);
        CHECK(drawn > 1000 && most <= 4);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The lock-screen preview draws format 2 components -- every built-in one is -- with the data this
// computer gives (Host::LockData), as the person's own lock screen would: a battery at 42 % and a
// song of its own are drawn as the logon screen draws the same placements with the same data, and
// not as previews make them up.
TEST(AppLockPreviewDrawsFormat2ComponentsWithThisComputersData) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    BuiltInThemeStores stores(L"c3c3c3c3c3c3c3c3",
                              "<theme format=\"1\" name=\"L\"><wallpaper ref=\"default\" fit=\"fill\"/>"
                              "<component id=\"battery\" ref=\"battery\"/>"
                              "<component id=\"media\" ref=\"media\"><set key=\"p1.anchor\" value=\"bottom\"/></component>"
                              "</theme>");
    app::Library library(stores);
    app::Pictures pictures(library);
    const theme::Theme t = library.Edited(stores.store.id);
    CHECK(t.components.size() == 2);
    const uint64_t now = UtcNow();
    // A battery at 42 % with an hour left, and a song paused partway through (paused, so that where
    // it has got to does not move while the pictures are drawn).
    data::Snapshot read;
    read.battery = {data::BatteryState::Discharging, 42, 3600};
    read.media.state = data::MediaState::Paused;
    read.media.title = L"Lock Data Song";
    read.media.artist = L"The Testers";
    read.media.app = L"Player";
    read.media.position = 61.0;
    read.media.duration = 180.0;
    read.media.at = now;
    const app::LockMoment lock{app::LockSnapshot(read, kReadAtOnce, now), L""};
    CHECK(lock.data.battery.percent == 42 && lock.data.media.title == L"Lock Data Song");

    constexpr UINT W = 640, H = 360;
    Picture shown, sampled;
    CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &shown, nullptr, nullptr, L"", &lock));
    CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &sampled));
    // As the logon screen draws the same placements, each evaluated where it is drawn with the data.
    Picture logon;
    logon.width = W;
    logon.height = H;
    logon.bgra.assign((size_t)W * H * 4, 0);
    SYSTEMTIME local{};
    GetLocalTime(&local);
    SkinPreview preview;
    for (const theme::Instance &i : t.components) {
        skin::Skin s;
        CHECK(library.LoadSkin(i.ref, &s) && s.format2);
        if (!s.format2) continue;
        skin::Values values;
        for (const auto &[key, value] : i.sets)
            if (skin::Accepts(s, key, value)) values[key] = value;
        Picture next;
        CHECK(preview.Render(logon, std::make_shared<const alc::Instance>(s.format2, values), true, library.settings().clock,
                             app::UserFormat(), local, &next, nullptr, true, &lock.data));
        logon = std::move(next);
    }
    const size_t fromLogon = PixelsApart(shown, logon), fromSample = PixelsApart(shown, sampled);
    if (fromLogon) std::printf("  %zu pixels apart from the logon screen's\n", fromLogon);
    CHECK(fromLogon == 0);
    CHECK(fromSample > 0 && fromSample != SIZE_MAX);
    // Each component shows its own: drawn alone, each differs from its made-up self.
    for (const wchar_t *part : {L"battery.p1", L"media.p1"}) {
        Picture mine, made;
        CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &mine, nullptr, nullptr, part, &lock));
        CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &made, nullptr, nullptr, part));
        CHECK(PixelsDrawn(mine) > 0 && PixelsApart(mine, made) > 0);
    }
    // And the battery is what it reads: another level, another picture.
    app::LockMoment other = lock;
    other.data.battery.percent = 9;
    Picture low;
    CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &low, nullptr, nullptr, L"battery.p1", &other));
    Picture at42;
    CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &at42, nullptr, nullptr, L"battery.p1", &lock));
    CHECK(PixelsApart(low, at42) > 0);
    // The person signed in is the lock screen's: the account component writes their name.
    skin::Skin user;
    CHECK(BuiltInComponent(L"user", &user));
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    CHECK(skin::Resolve(user, {}, ClockStyle{}, us, lock.data, L"Lock Tester") != skin::Resolve(user, {}, ClockStyle{}, us, lock.data, L""));
    if (SUCCEEDED(co)) CoUninitialize();
}

// What this computer has not given the lock-screen preview -- the machine's counters and network
// before they are first read, and the notifications, calendar and focus, which it never reads -- is
// as previews make it up rather than nothing: components that read it still show something, the
// same as anywhere else. What it did give is its own, nothing playing included.
TEST(AppLockPreviewKeepsTheSamplesForWhatThisComputerDidNotGive) {
    const uint64_t now = UtcNow();
    const data::Snapshot sample = data::Sample(now);
    data::Snapshot read;
    read.battery = {data::BatteryState::Plugged, 100, -1, true};
    const data::Snapshot s = app::LockSnapshot(read, kReadAtOnce, now);
    CHECK(s.battery.percent == 100 && s.battery.mains);
    CHECK(s.media.state == data::MediaState::None && !s.cover.has());  // nothing plays, as read
    CHECK(s.keyboard.caps == -1 && !s.picture.has());
    CHECK(s.machine.cpu == sample.machine.cpu && s.machine.cpuHistory == sample.machine.cpuHistory && s.machine.bootAt == sample.machine.bootAt);
    CHECK(s.network.state == data::NetworkState::Internet && s.network.name == sample.network.name);
    CHECK(s.notifications.count == sample.notifications.count && s.notifications.latest.size() == sample.notifications.latest.size());
    CHECK(s.calendar.has && s.calendar.title == sample.calendar.title && s.calendar.start == sample.calendar.start);
    CHECK(s.focus.active == sample.focus.active && s.focus.dnd == sample.focus.dnd);
    CHECK(s.system.volume == sample.system.volume && s.wallpaper.volume == sample.wallpaper.volume);
    // Once read, the machine's own: the counters with kMachinePart, when Windows started with
    // kBootPart, the network with kNetworkPart -- an empty network included.
    read.machine.cpu = 0.5f;
    read.machine.cpuHistory = {0.4f, 0.5f};
    read.machine.bootAt = now - 3600ull * 10000000ull;
    read.machine.restart = true;
    const data::Snapshot counters = app::LockSnapshot(read, kReadAtOnce | data::kMachinePart | data::kNetworkPart, now);
    CHECK(counters.machine.cpu == 0.5f && counters.machine.cpuHistory.size() == 2);
    CHECK(counters.machine.bootAt == sample.machine.bootAt && !counters.machine.restart);
    CHECK(counters.network.state == data::NetworkState::None && counters.network.name.empty());
    const data::Snapshot boot = app::LockSnapshot(read, kReadAtOnce | data::kBootPart, now);
    CHECK(boot.machine.bootAt == read.machine.bootAt && boot.machine.restart && boot.machine.cpu == sample.machine.cpu);

    // Drawn: the network, the notifications and the next event, none of which this computer gave,
    // look as previews make them up -- not as they would with nothing to read.
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    BuiltInThemeStores stores(L"c4c4c4c4c4c4c4c4",
                              "<theme format=\"1\" name=\"S\"><wallpaper ref=\"default\" fit=\"fill\"/>"
                              "<component id=\"network\" ref=\"network\"><set key=\"p1.anchor\" value=\"top-left\"/></component>"
                              "<component id=\"notifications\" ref=\"notifications\"><set key=\"p1.anchor\" value=\"left\"/></component>"
                              "<component id=\"event\" ref=\"next_event\"><set key=\"p1.anchor\" value=\"bottom-right\"/></component>"
                              "</theme>");
    app::Library library(stores);
    app::Pictures pictures(library);
    const theme::Theme t = library.Edited(stores.store.id);
    CHECK(t.components.size() == 3);
    constexpr UINT W = 640, H = 360;
    const app::LockMoment lock{app::LockSnapshot(read, kReadAtOnce, UtcNow()), L""};
    const app::LockMoment bare{read, L""};
    Picture shown, sampled, empty;
    CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &shown, nullptr, nullptr, L"", &lock));
    CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &sampled));
    CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &empty, nullptr, nullptr, L"", &bare));
    const size_t apart = PixelsApart(shown, sampled);
    if (apart) std::printf("  %zu pixels apart from the made-up picture\n", apart);
    CHECK(apart == 0 && PixelsDrawn(shown) > 0);
    // Which is what the samples are for: with only what was read, they would show less, or nothing.
    CHECK(PixelsApart(shown, empty) > 0);
    if (SUCCEEDED(co)) CoUninitialize();
}

// A panel says which of its points is held at its anchor. A centred 12-hour clock is held by the
// middle of its figures, with the AM/PM marker hanging to their right, and by the baseline of
// its last line at the bottom; the settings app snaps a dragged panel by these points.
TEST(SkinPanelsSayThePointTheyAreHeldBy) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SkinPreview preview;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    SYSTEMTIME now{};
    now.wYear = 2026;
    now.wMonth = 10;
    now.wDay = 16;
    now.wDayOfWeek = 5;
    now.wHour = 15;
    now.wMinute = 4;
    const float margin = 0.07f * 360;
    auto about = [](float a, float b) { return std::fabs(a - b) <= 1.5f; };
    for (const wchar_t *anchor : {L"top", L"bottom-right", L"left"}) {
        Picture out;
        std::vector<SkinView::Bound> bounds;
        CHECK(preview.Render(background, skin::Resolve(Format1Clock(), {{L"p1.anchor", anchor}}), ClockStyle{}, us, now,
                             &out, &bounds));
        const auto p1 = std::find_if(bounds.begin(), bounds.end(), [](const SkinView::Bound &b) { return b.key == L"p1"; });
        CHECK(p1 != bounds.end());
        if (p1 == bounds.end()) continue;
        const SkinView::Bound &b = *p1;
        CHECK(b.holds);
        if (std::wstring(anchor) == L"top") {
            CHECK(about(b.holdX[1], 320.0f) && about(b.holdY[0], margin));
            CHECK((b.rect.left + b.rect.right) / 2 > b.holdX[1] + 2);  // the marker hangs to the right
        } else if (std::wstring(anchor) == L"bottom-right") {
            CHECK(about(b.holdX[2], 640 - margin) && about(b.holdY[2], 360 - margin));
            CHECK(b.rect.right > b.holdX[2] + 2 && b.rect.bottom > b.holdY[2]);
        } else {
            CHECK(about(b.holdX[0], margin) && about(b.holdY[1], 180.0f) && b.holdX[0] == b.rect.left);
        }
        // The texts are not placed by an anchor.
        for (const SkinView::Bound &t : bounds) CHECK(t.key == L"p1" || !t.holds);
    }
    // Counted in, the marker moves the whole first line onto the centre: the panel is held by the
    // middle of its full width, and the date is centred under the time and the marker together.
    {
        Picture out;
        std::vector<SkinView::Bound> bounds;
        CHECK(preview.Render(background, skin::Resolve(Format1Clock(), {{L"p1.anchor", L"top"}, {L"p1.l1.t2.hang", L"false"}}),
                             ClockStyle{}, us, now, &out, &bounds));
        const auto at = [&](const wchar_t *key) {
            return std::find_if(bounds.begin(), bounds.end(), [&](const SkinView::Bound &b) { return b.key == key; });
        };
        const auto p1 = at(L"p1"), time = at(L"p1.l1.t1"), marker = at(L"p1.l1.t2"), date = at(L"p1.l2.t1");
        CHECK(p1 != bounds.end() && time != bounds.end() && marker != bounds.end() && date != bounds.end());
        if (p1 != bounds.end() && time != bounds.end() && marker != bounds.end() && date != bounds.end()) {
            CHECK(about(p1->holdX[1], 320.0f) && about(p1->holdX[1], (p1->rect.left + p1->rect.right) / 2));
            CHECK(about((time->rect.left + marker->rect.right) / 2, (date->rect.left + date->rect.right) / 2));
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// What is hidden takes no room, and the space before a text goes only where something is drawn
// before it; a text with a widest width is cut short; a text that rises is drawn higher; a plate
// fills the padding around the ink; a panel at no opacity draws nothing.
TEST(SkinPanelsLeaveOutTrimShiftAndPlate) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SkinPreview preview;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    SYSTEMTIME now{};
    now.wYear = 2026;
    now.wMonth = 11;
    now.wDay = 13;
    now.wHour = 9;
    now.wMinute = 41;
    skin::Skin s;
    std::wstring error;
    CHECK(skin::Parse("<component format=\"1\" name=\"t\"><panel anchor=\"top-left\" size=\"10\" margin=\"20\">"
                      "<line><text value=\"MM\"/><text value=\"MM\" space=\"1\"/></line>"
                      "<backdrop opacity=\"0\" shape=\"plate\" padding-x=\"1\" padding-y=\"0.5\" color=\"#FF0000\"/>"
                      "</panel></component>",
                      &s, &error));
    const float em = 36.0f, margin = 72.0f;
    auto draw = [&](skin::Values values, Picture *out) {
        std::vector<SkinView::Bound> bounds;
        CHECK(preview.Render(background, skin::Resolve(s, values), ClockStyle{}, us, now, out, &bounds));
        std::map<std::wstring, D2D1_RECT_F> at;
        for (const SkinView::Bound &b : bounds) at[b.key] = b.rect;
        return at;
    };
    Picture out;
    auto both = draw({}, &out);
    CHECK(both.count(L"p1.l1.t1") && both.count(L"p1.l1.t2"));
    // Hidden, the first takes no room, and the second starts where the first did, without its space.
    auto alone = draw({{L"p1.l1.t1.show", L"false"}}, &out);
    CHECK(!alone.count(L"p1.l1.t1") && alone.count(L"p1.l1.t2"));
    if (both.count(L"p1.l1.t1") && alone.count(L"p1.l1.t2")) {
        CHECK(std::fabs(alone[L"p1.l1.t2"].left - both[L"p1.l1.t1"].left) <= 1.5f);
        CHECK(alone[L"p1"].right - alone[L"p1"].left < both[L"p1"].right - both[L"p1"].left - em);
    }
    // Hidden altogether: nothing is drawn.
    auto none = draw({{L"p1.l1.t1.show", L"false"}, {L"p1.l1.t2.show", L"false"}}, &out);
    CHECK(!none.count(L"p1"));
    // Cut short: no wider than its widest, an ellipsis included.
    auto cut = draw({{L"p1.l1.t1.max", L"0.8"}}, &out);
    if (cut.count(L"p1.l1.t1")) CHECK(cut[L"p1.l1.t1"].right - cut[L"p1.l1.t1"].left <= 0.8f * em + 1.0f);
    // Raised by half an em: the panel's ink starts at the raised text, so the other one is drawn
    // half an em lower than when neither rises.
    auto inkTop = [&](const D2D1_RECT_F &r) {
        for (int y = 0; y < (int)out.height; ++y)
            for (int x = std::max(0, (int)r.left); x < std::min((int)out.width, (int)r.right); ++x)
                if (out.bgra[((size_t)y * out.width + x) * 4 + 1] > 128) return (float)y;
        return -1.0f;
    };
    both = draw({}, &out);
    const float level = both.count(L"p1.l1.t1") ? inkTop(both[L"p1.l1.t1"]) : -1.0f;
    auto raised = draw({{L"p1.l1.t2.rise", L"0.5"}}, &out);
    if (raised.count(L"p1.l1.t1") && level >= 0.0f)
        CHECK(std::fabs(inkTop(raised[L"p1.l1.t1"]) - level - 0.5f * em) <= 2.0f);
    // A plate: red in its padding, left of the ink and above it, and nothing beyond it.
    draw({{L"p1.b.opacity", L"1"}}, &out);
    auto red = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= (int)out.width || y >= (int)out.height) return false;
        const uint8_t *px = out.bgra.data() + ((size_t)y * out.width + x) * 4;
        return px[2] > 200 && px[1] < 40 && px[0] < 40;
    };
    if (both.count(L"p1")) {
        const D2D1_RECT_F &ink = both[L"p1"];
        CHECK(red((int)(ink.left - 0.5f * em), (int)((ink.top + ink.bottom) / 2)));
        CHECK(red((int)((ink.left + ink.right) / 2), (int)(ink.top - 0.25f * em)));
        CHECK(!red((int)(ink.left - 1.2f * em), (int)((ink.top + ink.bottom) / 2)));
        CHECK(ink.left >= margin - 2.0f);
    }
    // At no opacity, the panel leaves the picture as it was.
    draw({{L"p1.opacity", L"0"}, {L"p1.b.opacity", L"1"}}, &out);
    CHECK(std::all_of(out.bgra.begin(), out.bgra.end(), [i = 0](uint8_t v) mutable { return (i++ % 4) == 3 || v == 0; }));
    if (SUCCEEDED(co)) CoUninitialize();
}

// A panel may hang past its display's edges by up to three quarters of its box in each direction;
// a format 1 box as long as the display or longer is centred on it. The moves are whole pixels.
TEST(PanelShiftKeepsAQuarterOfTheBoxOnTheDisplay) {
    CHECK(PanelShift(100.0f, 200.0f, 1000.0f) == 0.0f);   // on the display
    CHECK(PanelShift(-75.0f, 25.0f, 1000.0f) == 0.0f);    // three quarters before its start
    CHECK(PanelShift(975.0f, 1075.0f, 1000.0f) == 0.0f);  // three quarters past its end
    CHECK(PanelShift(-300.0f, -200.0f, 1000.0f) == 225.0f);  // all of it before: a quarter comes back
    CHECK(PanelShift(1500.0f, 1600.0f, 1000.0f) == -525.0f);
    CHECK(PanelShift(-75.5f, 24.5f, 1000.0f) == 1.0f);    // whole pixels, never short of the rule
    CHECK(PanelShift(975.5f, 1075.5f, 1000.0f) == -1.0f);
    CHECK(PanelShift(300.0f, 1500.0f, 1000.0f) == -400.0f);  // longer than the display: centred
    CHECK(PanelShift(0.0f, 1000.0f, 1000.0f) == 0.0f);
    // A format 2 panel is placed by its offsets however large, a quarter of the display covered; one as
    // long as the display, up to a pixel longer (a band or a spectrum across it), is centred on it.
    CHECK(PanelShift(100.0f, 200.0f, 1000.0f, true) == 0.0f);
    CHECK(PanelShift(-300.0f, -200.0f, 1000.0f, true) == 225.0f);  // smaller than the display, as before
    CHECK(PanelShift(300.0f, 1500.0f, 1000.0f, true) == 0.0f);  // longer than the display: where it is
    CHECK(PanelShift(-1100.0f, 100.0f, 1000.0f, true) == 150.0f);  // a quarter of the display covered
    CHECK(PanelShift(900.0f, 2100.0f, 1000.0f, true) == -150.0f);
    CHECK(PanelShift(-3000.0f, 1000.0f, 1000.0f, true) == 0.0f);  // four displays long, covering it
    CHECK(PanelShift(-5000.0f, -1000.0f, 1000.0f, true) == 1250.0f);
    CHECK(PanelShift(100.0f, 1100.5f, 1000.0f, true) == -100.0f);  // as long as the display: centred
    CHECK(PanelShift(100.0f, 1101.5f, 1000.0f, true) == 0.0f);
}

TEST(SkinPanelsMayHangPastTheirDisplay) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SkinPreview preview;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    SYSTEMTIME now{};
    now.wYear = 2026;
    now.wMonth = 10;
    now.wDay = 16;
    now.wDayOfWeek = 5;
    now.wHour = 15;
    now.wMinute = 4;
    auto place = [&](const skin::Skin &s, std::map<std::wstring, std::wstring> values, Picture *out = nullptr) {
        Picture drawn;
        std::vector<SkinView::Bound> bounds;
        CHECK(preview.Render(background, skin::Resolve(s, values), ClockStyle{}, us, now, out ? out : &drawn, &bounds));
        const auto p1 = std::find_if(bounds.begin(), bounds.end(), [](const SkinView::Bound &b) { return b.key == L"p1"; });
        CHECK(p1 != bounds.end());
        return p1 == bounds.end() ? SkinView::Bound{} : *p1;
    };
    const skin::Skin clock = Format1Clock();
    auto wide = [](const SkinView::Bound &b) { return b.rect.right - b.rect.left; };
    auto tall = [](const SkinView::Bound &b) { return b.rect.bottom - b.rect.top; };
    // Offsets well past an edge leave a quarter of the clock on the display, the rest past it.
    const SkinView::Bound right = place(clock, {{L"p1.anchor", L"top-right"}, {L"p1.offset-x", L"50"}});
    CHECK(right.rect.right > 640.0f + wide(right) / 2);
    CHECK(640.0f - right.rect.left >= wide(right) / 4 && 640.0f - right.rect.left <= wide(right) / 4 + 1.0f);
    const SkinView::Bound corner = place(clock, {{L"p1.anchor", L"bottom-left"}, {L"p1.offset-x", L"-50"}, {L"p1.offset-y", L"50"}});
    CHECK(corner.rect.right >= wide(corner) / 4 && corner.rect.right <= wide(corner) / 4 + 1.0f);
    CHECK(360.0f - corner.rect.top >= tall(corner) / 4 && 360.0f - corner.rect.top <= tall(corner) / 4 + 1.0f);
    const SkinView::Bound up = place(clock, {{L"p1.anchor", L"top"}, {L"p1.offset-y", L"-50"}});
    CHECK(up.rect.bottom >= tall(up) / 4 && up.rect.bottom <= tall(up) / 4 + 1.0f);
    // The point it is held by moves with it, so the settings page's marks follow.
    CHECK(right.holdX[2] > right.rect.left && right.holdX[2] <= right.rect.right);
    CHECK(corner.holdY[2] > corner.rect.top && corner.holdY[2] <= corner.rect.bottom);
    // An offset that keeps the quarter on is left alone, also where it carries the clock past the
    // bottom edge: the date's baseline 10% of the height lower than the anchor, below the display.
    const SkinView::Bound kept = place(clock, {{L"p1.anchor", L"top"}, {L"p1.offset-y", L"10"}});
    CHECK(std::fabs(kept.holdY[0] - (0.07f * 360 + 36.0f)) <= 1.5f);
    const SkinView::Bound low = place(clock, {{L"p1.anchor", L"bottom"}, {L"p1.offset-y", L"10"}});
    CHECK(std::fabs(low.holdY[2] - (360.0f - 0.07f * 360 + 36.0f)) <= 1.5f && low.rect.bottom > 360.0f);
    // A spectrum pushed half past the bottom edge is cut there: its bands reach the last row.
    skin::Skin bands;
    CHECK(BuiltInComponent(L"spectrum", &bands));
    Picture out;
    const SkinView::Bound cut = place(bands, {{L"p1.offset-y", L"8"}, {L"shadow.opacity", L"0"}}, &out);
    CHECK(cut.rect.top < 360.0f && cut.rect.bottom > 360.0f + tall(cut) / 4);
    bool reaches = false;
    for (int x = std::max(0, (int)cut.rect.left); x < std::min(640, (int)cut.rect.right) && !reaches; ++x) {
        const uint8_t *px = out.bgra.data() + ((size_t)359 * out.width + x) * 4;
        reaches = px[0] > 100 || px[2] > 100;
    }
    CHECK(reaches);
    // A panel taller than the display is centred on it, wherever its offsets say.
    skin::Skin big;
    std::wstring error;
    CHECK(skin::Parse("<component format=\"1\" name=\"t\"><panel anchor=\"top\" size=\"50\">"
                      "<line><text value=\"M\"/></line><line gap=\"0.3\"><text value=\"M\"/></line>"
                      "<line gap=\"0.3\"><text value=\"M\"/></line></panel></component>",
                      &big, &error));
    for (const wchar_t *offset : {L"0", L"50", L"-50"}) {
        const SkinView::Bound centred = place(big, {{L"p1.offset-y", offset}});
        CHECK(tall(centred) > 360.0f && std::fabs(centred.rect.top + centred.rect.bottom - 360.0f) <= 1.5f);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// On a display narrower than 16:9 a panel that would reach past a side further than it would on a
// 16:9 display of the same height is moved in from the side it is anchored to, by as much as its
// margin there lost, then drawn smaller about its point; nothing changes on a display 16:9 or wider,
// nor for a panel placed with its point past the side.
TEST(PanelFitBringsAPanelBackOntoANarrowerDisplay) {
    auto same = [](const PanelFitting &f, float scale, float shift) {
        return std::fabs(f.scale - scale) < 1e-4f && std::fabs(f.shift - shift) < 1e-3f;
    };
    // 16:9 and wider: as placed, also hanging past a side.
    CHECK(same(PanelFit(1, 0.0f, 7.0f, 300.0f, 2000.0f, 1920.0f, 1080.0f), 1.0f, 0.0f));
    CHECK(same(PanelFit(1, 0.0f, 7.0f, 300.0f, 2000.0f, 2560.0f, 1080.0f), 1.0f, 0.0f));
    // Portrait, centred at 540: reaching 160 pixels past the right side, smaller about its point.
    CHECK(same(PanelFit(1, 0.0f, 7.0f, 300.0f, 700.0f, 1080.0f, 1920.0f), 540.0f / 700.0f, 0.0f));
    CHECK(same(PanelFit(1, 0.0f, 7.0f, 700.0f, 300.0f, 1080.0f, 1920.0f), 540.0f / 700.0f, 0.0f));
    CHECK(same(PanelFit(1, 0.0f, 7.0f, 500.0f, 500.0f, 1080.0f, 1920.0f), 1.0f, 0.0f));
    CHECK(same(PanelFit(1, 0.0f, 7.0f, 300.0f, 540.4f, 1080.0f, 1920.0f), 1.0f, 0.0f));  // within half a pixel
    // Anchored right, 75.6 pixels in, with 100 pixels to its right (a hung AM/PM): moved in, as large.
    // The margin went by 1080 rather than 1920 pixels, so it may move in by up to 58.8.
    CHECK(same(PanelFit(2, 0.0f, 7.0f, 400.0f, 100.0f, 1080.0f, 1920.0f), 1.0f, -24.4f));
    // With 200 to its right it hangs 65.6 past the right side of a 16:9 display 1920 high (its margin
    // there 134.4), and may here too: moved in by the 58.8.
    CHECK(same(PanelFit(2, 0.0f, 7.0f, 400.0f, 200.0f, 1080.0f, 1920.0f), 1.0f, -58.8f));
    // No further in than the left side has room for (4.4), then smaller about where its point is now.
    CHECK(same(PanelFit(2, 0.0f, 7.0f, 1000.0f, 200.0f, 1080.0f, 1920.0f), (80.0f + 65.6f) / 200.0f, -4.4f));
    // Anchored left, the same the other way; no further than the other side has room for.
    CHECK(same(PanelFit(0, 0.0f, 7.0f, 100.0f, 400.0f, 1080.0f, 1920.0f), 1.0f, 24.4f));
    CHECK(same(PanelFit(0, 0.0f, 7.0f, 100.0f, 990.0f, 1080.0f, 1920.0f), 0.9f, 14.4f));
    // Its point past the right side: hanging there on purpose, as placed.
    CHECK(same(PanelFit(2, 10.0f, 7.0f, 400.0f, 100.0f, 1080.0f, 1920.0f), 1.0f, 0.0f));
    CHECK(same(PanelFit(1, -50.0f, 7.0f, 300.0f, 300.0f, 1080.0f, 1920.0f), 1.0f, 0.0f));
    // Centred 40% right of the middle, it hangs 158 pixels past the right side of a 16:9 display
    // 1920 high (3413 wide): it may hang as far here, and no further.
    const float made = 1920.0f * 16.0f / 9.0f, there = made / 2.0f + 0.4f * made, allowed = there + 500.0f - made;
    CHECK(same(PanelFit(1, 40.0f, 7.0f, 100.0f, 500.0f, 1080.0f, 1920.0f), (108.0f + allowed) / 500.0f, 0.0f));
    // Pinned, 40% of the height from the corner: as far from it as on a 16:9 display, no margin lost to give
    // back, and smaller about its point where it would reach past the other side.
    CHECK(same(PanelFit(0, 10.0f, 7.0f, 100.0f, 400.0f, 1080.0f, 1920.0f, true), 1.0f, 0.0f));
    CHECK(same(PanelFit(0, 40.0f, 7.0f, 0.0f, 300.0f, 1080.0f, 1920.0f, true), (1080.0f - 0.47f * 1920.0f) / 300.0f, 0.0f));
    CHECK(same(PanelFit(0, 40.0f, 7.0f, 0.0f, 300.0f, 1920.0f, 1080.0f, true), 1.0f, 0.0f));
    // 4:3: a panel that fits is as placed.
    CHECK(same(PanelFit(1, 2.0f, 7.0f, 300.0f, 400.0f, 1440.0f, 1080.0f), 1.0f, 0.0f));
}

// A clock placed for a landscape display stays on a portrait one: centred a little right of the middle
// and large, as a theme made on a 16:9 display may have it, its hung AM/PM no longer runs off the right
// side; anchored top-right, it is moved in rather than cut off; on the landscape display it is as before.
TEST(ClocksPlacedOnLandscapeDisplaysStayOnPortraitOnes) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SkinPreview preview;
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    SYSTEMTIME now{};
    now.wYear = 2026;
    now.wMonth = 12;
    now.wDay = 10;
    now.wDayOfWeek = 4;
    now.wHour = 8;
    now.wMinute = 27;
    skin::Skin clock;
    CHECK(BuiltInComponent(L"clock", &clock));
    // The picture, and the columns from its left and right edges in which something bright is drawn.
    auto draw = [&](int width, int height, std::map<std::wstring, std::wstring> values, int *left, int *right, SkinView::Bound *p1) {
        Picture background, out;
        background.width = width;
        background.height = height;
        background.bgra.assign((size_t)width * height * 4, 0);
        values[L"shadow.opacity"] = L"0";
        std::vector<SkinView::Bound> bounds;
        CHECK(preview.Render(background, skin::Resolve(clock, values), ClockStyle{}, us, now, &out, &bounds));
        *left = width, *right = -1;
        for (int y = 0; y < (int)out.height; ++y)
            for (int x = 0; x < (int)out.width; ++x)
                if (out.bgra[((size_t)y * out.width + x) * 4 + 1] > 128) *left = std::min(*left, x), *right = std::max(*right, x);
        const auto b = std::find_if(bounds.begin(), bounds.end(), [](const SkinView::Bound &b) { return b.key == L"p1"; });
        CHECK(b != bounds.end());
        if (b != bounds.end()) *p1 = *b;
    };
    const std::map<std::wstring, std::wstring> centred = {{L"p1.anchor", L"center"}, {L"p1.offset-x", L"2"}, {L"p1.offset-y", L"18"}, {L"p1.size", L"22"}};
    int left = 0, right = 0;
    SkinView::Bound wide, upright;
    draw(640, 360, centred, &left, &right, &wide);
    CHECK(left > 0 && right < 639);
    draw(360, 640, centred, &left, &right, &upright);
    // On it, and no smaller than it has to be: its AM/PM ends within a few pixels of the right side,
    // not at the last column, where it was cut off.
    CHECK(left > 0 && right <= 360 - 3 && right >= 360 - 6);
    // Smaller about its point: the middle of the time stays 2% right of the display's.
    CHECK(std::fabs(upright.holdX[1] - (180.0f + 0.02f * 360.0f)) <= 1.5f);
    CHECK(upright.rect.bottom - upright.rect.top < (wide.rect.bottom - wide.rect.top) * 640.0f / 360.0f * 0.9f);
    // Anchored top-right: moved in from the right side rather than cut off there, as large as it is
    // anchored top-left, where it fits.
    SkinView::Bound top, other;
    draw(360, 640, {{L"p1.anchor", L"top-left"}}, &left, &right, &other);
    draw(360, 640, {{L"p1.anchor", L"top-right"}}, &left, &right, &top);
    CHECK(right <= 360 - 3 && right >= 360 - 6);
    CHECK(top.holdX[2] < 360.0f - 0.07f * 360.0f - 0.5f);  // the time's right edge is in from the margin
    CHECK(std::fabs((top.rect.bottom - top.rect.top) - (other.rect.bottom - other.rect.top)) <= 0.5f);
    if (SUCCEEDED(co)) CoUninitialize();
}

// The wallpaper placed on another thread, as the lock-screen preview's opening picture is, is the same
// picture Theme draws of it: at the theme's brightness and blur, and black for none.
TEST(AppPicturesPlaceTheWallpaperAsideAsTheyDrawIt) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    OneThemeStores stores;
    app::Library library(stores);
    app::Pictures pictures(library);
    theme::Theme t = library.Edited(kTheme);
    t.brightness = 0.7f;
    t.blur = 2.5f;
    for (int none = 0; none < 2; ++none) {
        if (none) t.wallpaper = kNoWallpaper;
        Picture drawn, placed;
        CHECK(pictures.Theme(t, 320, 180, app::Draw::WallpaperOnly, &drawn, nullptr, nullptr, L"", nullptr, kTheme));
        const std::function<bool(Picture *)> place = pictures.WallpaperAside(t, 320, 180, {}, kTheme);
        CHECK(place != nullptr);
        bool ok = false;
        std::thread([&] {
            const HRESULT there = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            ok = place && place(&placed);
            if (SUCCEEDED(there)) CoUninitialize();
        }).join();
        CHECK(ok && placed.width == drawn.width && placed.height == drawn.height && placed.bgra == drawn.bgra && !drawn.bgra.empty());
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The wallpaper is drawn at the theme's brightness, as the logon screen draws it, and the
// components over it are not darkened.
TEST(AppPicturesDrawTheWallpaperAtTheThemesBrightness) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    OneThemeStores stores;
    app::Library library(stores);
    app::Pictures pictures(library);
    theme::Theme t = library.Edited(kTheme);
    Picture full, dim, everything;
    CHECK(pictures.Theme(t, 320, 180, app::Draw::WallpaperOnly, &full));
    t.brightness = 0.5f;
    CHECK(pictures.Theme(t, 320, 180, app::Draw::WallpaperOnly, &dim));
    bool half = full.bgra.size() == dim.bgra.size() && !full.bgra.empty();
    for (size_t i = 0; half && i < full.bgra.size(); i += 4)
        for (size_t c = 0; c < 3; ++c) half = half && dim.bgra[i + c] == (uint8_t)(full.bgra[i + c] * 0.5f + 0.5f);
    CHECK(half);
    std::vector<app::Bound> bounds;
    CHECK(pictures.Theme(t, 320, 180, app::Draw::Everything, &everything, &bounds));
    uint8_t brightest = 0;
    for (const app::Bound &b : bounds)
        if (b.key == L"p1")
            for (UINT y = (UINT)std::max(0.0f, b.rect.top); y < (UINT)b.rect.bottom && y < everything.height; ++y)
                for (UINT x = (UINT)std::max(0.0f, b.rect.left); x < (UINT)b.rect.right && x < everything.width; ++x)
                    brightest = std::max(brightest, everything.bgra[((size_t)y * everything.width + x) * 4 + 2]);
    CHECK(brightest > 200);
    if (SUCCEEDED(co)) CoUninitialize();
}

// Spanning, the wallpaper's blur is drawn as the logon screen draws it on each display: every
// display's part of the wall blurred on its own, its edges held, by the sigma the main display's
// height gives -- on the side display too, though it is shorter. Nothing crosses from one display to
// the next, and the side display is not blurred by its own height. One display: the whole picture,
// by its height.
TEST(AppPicturesBlurEachDisplayOfAWallOnItsOwn) {
    Settings s;
    s.monitorMode = MonitorMode::Span;
    // 1920 x 1080 main, 1280 x 1024 beside it 56 lower: 384 x 216 and 256 x 205 of a 640 x 216 wall.
    const std::vector<app::Screen> wall = app::Wall(s, TwoDisplays(), 640, 216);
    CHECK(wall.size() == 2 && wall[0].primary && !wall[1].primary);
    CHECK(std::fabs(app::WallSigma(2.8f, wall, 216) - blur::Sigma(2.8f, 216)) < 1e-4f);
    CHECK(std::fabs(app::WallSigma(2.8f, {}, 180) - blur::Sigma(2.8f, 180)) < 1e-4f);
    // The main display named second still gives its height.
    const std::vector<app::Screen> swapped{wall[1], wall[0]};
    CHECK(std::fabs(app::WallSigma(2.8f, swapped, 216) - blur::Sigma(2.8f, 216)) < 1e-4f);

    // White on the main display, black on the side one, a grey strip in the corner no display shows,
    // with a mark in the middle of each display so that the blur has something to spread.
    const UINT W = 640, H = 216;
    std::vector<uint8_t> picture((size_t)W * H * 4, 0);
    auto put = [&](std::vector<uint8_t> &p, UINT w, UINT x, UINT y, uint8_t v) {
        uint8_t *px = &p[((size_t)y * w + x) * 4];
        px[0] = px[1] = px[2] = v;
        px[3] = 255;
    };
    for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x < W; ++x) put(picture, W, x, y, x < 384 ? 255 : y < 11 ? 128 : 0);
    for (UINT y = 90; y < 126; ++y)
        for (UINT x = 170; x < 214; ++x) put(picture, W, x, y, 0);
    for (UINT y = 90; y < 126; ++y)
        for (UINT x = 490; x < 534; ++x) put(picture, W, x, y, 255);
    std::vector<uint8_t> blurred = picture;
    app::BlurWallpaper(blurred.data(), W, H, 2.8f, wall);

    // Each display's part is that part blurred by the main display's sigma together with the wall
    // around it as far as the blur reaches (blur.h Reach), then cut back to the part.
    const float sigma = blur::Sigma(2.8f, 216);
    for (const app::Screen &screen : wall) {
        const UINT w = (UINT)(screen.rect.right - screen.rect.left), h = (UINT)(screen.rect.bottom - screen.rect.top);
        const blur::Margins m = blur::Reach({0, 0, (int)W, (int)H},
                                            {(int)screen.rect.left, (int)screen.rect.top, (int)screen.rect.right, (int)screen.rect.bottom}, sigma);
        CHECK(m.Any());
        const UINT ww = w + m.left + m.right, wh = h + m.top + m.bottom;
        std::vector<uint8_t> around((size_t)ww * wh * 4);
        for (UINT y = 0; y < wh; ++y)
            memcpy(&around[(size_t)y * ww * 4], &picture[(((size_t)screen.rect.top - m.top + y) * W + screen.rect.left - m.left) * 4], (size_t)ww * 4);
        blur::Apply(around.data(), (int)ww, (int)wh, 4, sigma);
        bool same = true;
        for (UINT y = 0; y < h && same; ++y)
            same = memcmp(&around[(((size_t)y + m.top) * ww + m.left) * 4], &blurred[(((size_t)screen.rect.top + y) * W + screen.rect.left) * 4],
                          (size_t)w * 4) == 0;
        CHECK(same);
    }
    // Across the seam, white into black, the blur runs on: no hard edge between the main display's last
    // column and the side display's first, both on the way from white to black.
    const uint8_t mainSide = blurred[((size_t)150 * W + 383) * 4], sideSide = blurred[((size_t)150 * W + 384) * 4];
    CHECK(mainSide < 250 && sideSide > 5 && mainSide - sideSide < 24);
    // The side display's mark spreads as far as the main display's sigma takes it, not its own.
    std::vector<uint8_t> ownHeight((size_t)256 * 205 * 4);
    for (UINT y = 0; y < 205; ++y)
        memcpy(&ownHeight[(size_t)y * 256 * 4], &picture[(((size_t)11 + y) * W + 384) * 4], (size_t)256 * 4);
    blur::Apply(ownHeight.data(), 256, 205, 4, blur::Sigma(2.8f, 205));
    bool differs = false;
    for (UINT y = 0; y < 205 && !differs; ++y)
        differs = memcmp(&ownHeight[(size_t)y * 256 * 4], &blurred[(((size_t)11 + y) * W + 384) * 4], (size_t)256 * 4) != 0;
    CHECK(differs);
    // The corner no display shows is blurred too, as one piece of the whole picture.
    std::vector<uint8_t> whole = picture;
    blur::Apply(whole.data(), (int)W, (int)H, 4, sigma);
    CHECK(memcmp(&whole[((size_t)5 * W + 500) * 4], &blurred[((size_t)5 * W + 500) * 4], 4) == 0);

    // One display: the whole picture by its own height, as before.
    std::vector<uint8_t> one = picture, plain = picture;
    app::BlurWallpaper(one.data(), W, H, 2.8f, {});
    blur::Apply(plain.data(), (int)W, (int)H, 4, blur::Sigma(2.8f, (int)H));
    CHECK(one == plain);
}

// The wallpaper is blurred, the components over it stay sharp.
TEST(AppPicturesBlurTheWallpaperAloneAtTheThemesBlur) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    OneThemeStores stores;
    app::Library library(stores);
    app::Pictures pictures(library);
    theme::Theme t = library.Edited(kTheme);
    t.blur = 3.0f;
    Picture everything;
    std::vector<app::Bound> bounds;
    CHECK(pictures.Theme(t, 320, 180, app::Draw::Everything, &everything, &bounds));
    uint8_t brightest = 0;
    for (const app::Bound &b : bounds)
        if (b.key == L"p1")
            for (UINT y = (UINT)std::max(0.0f, b.rect.top); y < (UINT)b.rect.bottom && y < everything.height; ++y)
                for (UINT x = (UINT)std::max(0.0f, b.rect.left); x < (UINT)b.rect.right && x < everything.width; ++x)
                    brightest = std::max(brightest, everything.bgra[((size_t)y * everything.width + x) * 4 + 2]);
    CHECK(brightest > 200);
    if (SUCCEEDED(co)) CoUninitialize();
}

// A scene theme that gives the scene's settings values is pictured as the logon screen shows it: from
// still.bmp until the lock screen has drawn the still with those values, then from that still; and
// the window hears when it comes, to fetch the theme's pictures again.
TEST(AppPicturesASceneThemeFromTheStillDrawnWithItsValues) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring box = std::wstring(temp) + L"own-still-" + RandomHex(6);
    paths::UseSandbox(box + L"\\");
    struct Leave {
        std::wstring box;
        HRESULT co;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(box);
            if (SUCCEEDED(co)) CoUninitialize();
        }
    } leave{box, co};

    const std::wstring scene = L"4444444444444444";
    auto write = [](const std::wstring &path, const std::vector<uint8_t> &bytes) {
        paths::CreateDirectories(path.substr(0, path.find_last_of(L'\\')));
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD n = 0;
        const bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, bytes.data(), (DWORD)bytes.size(), &n, nullptr) && n == bytes.size();
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        return ok;
    };
    auto solid = [](uint8_t b, uint8_t g, uint8_t r) {
        std::vector<uint8_t> bgra((size_t)64 * 36 * 4);
        for (size_t i = 0; i < bgra.size(); i += 4) { bgra[i] = b; bgra[i + 1] = g; bgra[i + 2] = r; bgra[i + 3] = 255; }
        return bitmap::Build(64, 36, bgra.data(), bgra.size());
    };
    const std::string xml = "<scene format=\"2\" name=\"S\"><settings><color id=\"tint\" label=\"Tint\" default=\"#ff0000\"/></settings>"
        "<assets><shader id=\"sky\" kind=\"layer\" file=\"shaders/sky.hlsl\"/></assets><layer source=\"sky\" full=\"true\"/></scene>";
    WallpaperInfo w;
    w.id = scene;
    w.kind = WallpaperKind::Scene;
    w.width = 64;
    w.height = 36;
    w.scenePath = WallpaperDir(scene) + L"\\scene.xml";
    w.imagePath = WallpaperDir(scene) + L"\\still.bmp";
    CHECK(write(w.scenePath, std::vector<uint8_t>(xml.begin(), xml.end())));
    CHECK(write(w.imagePath, solid(0, 0, 255)));  // red: the scene's defaults

    struct SceneStore : ThemeStore {
        WallpaperInfo wallpaper;
        bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *why) const override {
            if (id == kDefaultTheme) return *t = theme::Default(), true;
            if (id != kTheme) return false;
            return theme::Parse("<theme format=\"1\" name=\"S\"><wallpaper ref=\"4444444444444444\" fit=\"fill\"/></theme>",
                                theme::Form::Installed, t, why);
        }
        bool LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *) const override {
            if (id != wallpaper.id) return false;
            *info = wallpaper;
            return true;
        }
        bool LoadComponent(const std::wstring &, skin::Skin *, std::wstring *) const override { return false; }
    };
    struct SceneStores : app::Stores {
        SceneStore store;
        std::wstring settings;
        const ThemeStore &Store() const override { return store; }
        std::vector<ThemeEntry> Themes() const override { return {{kDefaultTheme, L"D", L"", true}, {kTheme, L"S", L"", false}}; }
        std::vector<WallpaperInfo> Wallpapers() const override { return {store.wallpaper}; }
        std::vector<ComponentEntry> Components() const override { return {}; }
        Settings ReadSettings() const override { return ParseSettings(settings); }
        bool WriteSettings(const std::wstring &) const override { return true; }
    } stores;
    stores.store.wallpaper = w;
    stores.settings = L"theme = " + kTheme + L"\r\ntheme." + kTheme + L".wallpaper.tint = #00ff00\r\n";
    app::Library library(stores);
    app::Pictures pictures(library);
    auto red = [](const Picture &p) { return p.width == 64 && p.bgra.size() >= 4 && p.bgra[2] > 200 && p.bgra[0] < 50; };
    auto blue = [](const Picture &p) { return p.width == 64 && p.bgra.size() >= 4 && p.bgra[0] > 200 && p.bgra[2] < 50; };

    Picture p;
    CHECK(pictures.Wallpaper(scene, Scaling::Fill, 64, 36, &p, kTheme) && red(p));
    CHECK(pictures.Drawn().empty());
    // The lock screen draws it.
    const std::wstring own = SceneStillPath(kTheme, scene, {{L"tint", L"#00ff00"}});
    CHECK(!own.empty() && write(own, solid(255, 0, 0)));
    CHECK(pictures.Drawn() == std::vector<std::wstring>{kTheme} && pictures.Drawn().empty());
    CHECK(pictures.Wallpaper(scene, Scaling::Fill, 64, 36, &p, kTheme) && blue(p));
    CHECK(pictures.Theme(library.Edited(kTheme), 64, 36, app::Draw::WallpaperOnly, &p, nullptr, nullptr, L"", nullptr, kTheme) && blue(p));
    // A picture of the wallpaper alone, not of the theme, is the scene as it comes.
    CHECK(pictures.Wallpaper(scene, Scaling::Fill, 64, 36, &p) && red(p));

    // The scene's own default is no value: still.bmp, and nothing to wait for.
    stores.settings = L"theme = " + kTheme + L"\r\ntheme." + kTheme + L".wallpaper.tint = #ff0000\r\n";
    library.Reload();
    CHECK(pictures.Wallpaper(scene, Scaling::Fill, 64, 36, &p, kTheme) && red(p) && pictures.Drawn().empty());
}

// A plugin's theme with a component under its layers (plugin.h <layers>): the theme's page names the layers in the
// window's language and moves components among them, and its pictures show the component where the cover its program
// drew with the still leaves the picture free; with a still that has none, over everything.
TEST(AppPicturesShowComponentsBetweenAPluginsLayers) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring box = std::wstring(temp) + L"plugin-layers-" + RandomHex(6);
    paths::UseSandbox(box + L"\\");
    struct Leave {
        std::wstring box;
        HRESULT co;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(box);
            if (SUCCEEDED(co)) CoUninitialize();
        }
    } leave{box, co};
    const auto write = [](const std::wstring &path, const void *bytes, size_t size) {
        paths::CreateDirectories(path.substr(0, path.find_last_of(L'\\')));
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD n = 0;
        const bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, bytes, (DWORD)size, &n, nullptr) && n == size;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        return ok;
    };

    const std::wstring id = L"5555555555555555";
    const std::string hash(64, '0');
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<plugin id=\"5555555555555555\" version=\"2.0\" contract=\"1\">"
        "<name lang=\"en\" text=\"P\"/><scene width=\"320\" height=\"180\" still=\"still.png\" thumb=\"thumb.png\"/>"
        "<engine arch=\"" + ToUtf8(plugin::Architecture()) + "\" exe=\"engine/engine.exe\"/>"
        "<layers replaces=\"in-front\"><layer id=\"people\" label=\"Renwu\"><tr lang=\"en\" label=\"People\"/></layer>"
        "<layer id=\"desks\" label=\"Kezhuo\"/></layers><files>"
        "<file path=\"engine/engine.exe\" bytes=\"1\" sha256=\"" + hash + "\"/><file path=\"still.png\" bytes=\"1\" sha256=\"" + hash +
        "\"/><file path=\"thumb.png\" bytes=\"1\" sha256=\"" + hash + "\"/></files></plugin>";
    struct PluginStore : ThemeStore {
        WallpaperInfo wallpaper;
        bool LoadTheme(const std::wstring &theme, theme::Theme *t, std::wstring *why) const override {
            if (theme == kDefaultTheme) return *t = theme::Default(), true;
            if (theme != kTheme) return false;
            return theme::Parse("<theme format=\"1\" name=\"P\"><wallpaper ref=\"5555555555555555\" fit=\"fill\"/>"
                                "<component id=\"clock\" ref=\"clock\"><set key=\"p1.anchor\" value=\"center\"/><set key=\"size\" value=\"30\"/></component></theme>",
                                theme::Form::Installed, t, why);
        }
        bool LoadWallpaper(const std::wstring &ref, WallpaperInfo *info, std::wstring *) const override {
            if (ref != wallpaper.id) return false;
            *info = wallpaper;
            return true;
        }
        bool LoadComponent(const std::wstring &c, skin::Skin *s, std::wstring *) const override { return BuiltInComponent(c, s); }
    };
    struct PluginStores : app::Stores {
        PluginStore store;
        std::wstring settings;
        const ThemeStore &Store() const override { return store; }
        std::vector<ThemeEntry> Themes() const override { return {{kDefaultTheme, L"D", L"", true}, {kTheme, L"P", L"", false}}; }
        std::vector<WallpaperInfo> Wallpapers() const override { return {store.wallpaper}; }
        std::vector<ComponentEntry> Components() const override { return {{L"clock", L"C", L"", true}, {L"countdown", L"D", L"", true}}; }
        Settings ReadSettings() const override { return ParseSettings(settings); }
        bool WriteSettings(const std::wstring &) const override { return true; }
    } stores;
    WallpaperInfo &w = stores.store.wallpaper;
    w.id = id;
    w.kind = WallpaperKind::Plugin;
    w.width = 320, w.height = 180;
    w.pluginVersion = L"2.0", w.pluginContract = 1;
    w.pluginLayers = {L"people", L"desks"}, w.pluginLayersReplace = L"in-front";
    w.pluginPath = WallpaperDir(id) + L"\\plugin.xml";
    w.imagePath = WallpaperDir(id) + L"\\still.bmp";
    stores.settings = L"theme = " + kTheme + L"\r\n";
    constexpr int kW = 320, kH = 180;
    std::vector<uint8_t> picture((size_t)kW * kH * 4), cover((size_t)kW * kH * 4, 0);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            uint8_t *q = &picture[((size_t)y * kW + x) * 4];
            q[0] = (uint8_t)(x * 255 / kW), q[1] = 60, q[2] = (uint8_t)(y * 255 / kH), q[3] = 255;
            // The people over the left half, and the desks over the lower part of that.
            if (x < kW / 2) cover[((size_t)y * kW + x) * 4 + 2] = 255;
            if (x < kW / 2 && y >= kH / 2) cover[((size_t)y * kW + x) * 4 + 1] = 255;
        }
    const std::vector<uint8_t> bmp = bitmap::Build(kW, kH, picture.data(), picture.size());
    CHECK(write(w.pluginPath, xml.data(), xml.size()) && write(w.imagePath, bmp.data(), bmp.size()));
    const std::wstring still = PluginStillPath(kTheme, id, L"2.0", 0, {});
    CHECK(write(still, bmp.data(), bmp.size()));

    app::Library library(stores);
    CHECK(library.Open(kTheme));
    using Ids = std::vector<std::wstring>;
    CHECK(library.Edited(kTheme).Stack() == (Ids{L"clock", L"people", L"desks"}));
    const auto opened = [&] {
        i18n::UseText(i18n::Lang::En, "{}", "{}");
        json::Writer writer;
        library.WriteOpen(writer);
        i18n::Use(i18n::Lang::ZhHans);
        json::Value v;
        CHECK(json::Parse(writer.text(), &v));
        return v;
    };
    const json::Value page = opened();
    CHECK(page[L"layers"].size() == 2 && page[L"layers"][0][L"name"].Str() == L"People" && page[L"layers"][1][L"name"].Str() == L"Kezhuo");
    CHECK(page[L"stack"].size() == 3 && page[L"stack"][0][L"highest"].Num() == 2);

    // What is drawn: `half`, whether the left half is as the wallpaper alone.
    struct Shown {
        Picture p;
        bool left = false, lowLeft = false, right = false;
    };
    const auto drawn = [&](float blur) {
        InOneMinute();  // the theme has a clock
        app::Pictures pictures(library);
        theme::Theme t = library.Edited(kTheme), bare = t, over = t;
        t.blur = bare.blur = over.blur = blur;
        for (theme::Instance &i : bare.components) i.visible = false;
        over.layers.clear();
        Picture alone, all;
        Shown s;
        CHECK(pictures.Theme(t, kW, kH, app::Draw::Everything, &s.p, nullptr, nullptr, L"", nullptr, kTheme));
        CHECK(pictures.Theme(bare, kW, kH, app::Draw::Everything, &alone, nullptr, nullptr, L"", nullptr, kTheme));
        CHECK(pictures.Theme(over, kW, kH, app::Draw::Everything, &all, nullptr, nullptr, L"", nullptr, kTheme));
        const auto same = [&](const Picture &a, RECT r) {
            for (LONG y = r.top; y < r.bottom; ++y)
                for (LONG x = r.left; x < r.right; ++x)
                    for (int c = 0; c < 3; ++c)
                        if (std::abs(a.bgra[((size_t)y * kW + x) * 4 + c] - s.p.bgra[((size_t)y * kW + x) * 4 + c]) > 1) return false;
            return true;
        };
        // Beside the edge by more than the blur reaches.
        const RECT upper{0, 0, kW / 2 - 8, kH / 2 - 8}, lower{0, kH / 2 + 8, kW / 2 - 8, kH}, right{kW / 2 + 8, 0, kW, kH};
        CHECK(!same(Picture{kW, kH, std::vector<uint8_t>((size_t)kW * kH * 4, 0)}, right));
        s.left = same(alone, upper) && !same(all, upper);
        s.lowLeft = same(alone, lower) && !same(all, lower);
        s.right = same(all, right) && !same(alone, right);
        return s;
    };
    // Its still has no cover yet: the clock over everything.
    Shown s = drawn(0);
    CHECK(!s.left && !s.lowLeft && s.right);
    const std::vector<uint8_t> piece = bitmap::BuildPiece(kW, kH, cover.data(), cover.size());
    CHECK(PluginStillCovers(still, 2).size() == 1 && write(PluginStillCovers(still, 2)[0], piece.data(), piece.size()));
    for (const float blur : {0.0f, 1.0f}) {
        s = drawn(blur);
        CHECK(s.left && s.lowLeft && s.right);
    }
    // Between the two, and over both.
    CHECK(library.MoveTo(L"clock", 1) && library.Edited(kTheme).Stack() == (Ids{L"people", L"clock", L"desks"}));
    s = drawn(0);
    CHECK(!s.left && s.lowLeft && s.right);
    CHECK(library.MoveTo(L"clock", 2) && library.Edited(kTheme).Stack() == (Ids{L"people", L"desks", L"clock"}));
    s = drawn(0);
    CHECK(!s.left && !s.lowLeft && s.right);
    // Back where it was keeps no order; one added lies over the layers.
    CHECK(library.MoveTo(L"clock", 0) && !library.settings().OverridesFor(kTheme).order);
    const std::wstring added = library.AddInstance(L"countdown");
    CHECK(library.Edited(kTheme).Stack() == (Ids{L"clock", L"people", L"desks", added}));
    // A theme that had switched off what the layers replace has them under its components.
    stores.settings = L"theme = " + kTheme + L"\r\ntheme." + kTheme + L".wallpaper.in-front = off\r\n";
    library.Reload();
    CHECK(library.Edited(kTheme).Stack() == (Ids{L"people", L"desks", L"clock"}));
}

// A frame that comes with its pieces is blurred only where each reaches, and shows what the whole pictures blurred show:
// on one display, and on a wall of two, each blurred by itself.
TEST(AFrameInPiecesIsBlurredAsItsPicture) {
    constexpr int kW = 320, kH = 180;
    std::vector<uint8_t> back((size_t)kW * kH * 4);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            uint8_t *q = &back[((size_t)y * kW + x) * 4];
            q[0] = (uint8_t)(x * 255 / kW), q[1] = (uint8_t)((x / 16 + y / 16) % 2 ? 220 : 30), q[2] = (uint8_t)(y * 255 / kH), q[3] = 255;
        }
    // One that covers, with a soft edge, and one of light alone, which reaches the picture's corner.
    const auto disc = [](RECT area, int covers) {
        scene::PiecePixels p;
        p.area = area;
        const int w = area.right - area.left, h = area.bottom - area.top;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float d = std::hypot((x + 0.5f) / w * 2 - 1, (y + 0.5f) / h * 2 - 1), a = std::clamp((1 - d) * 4, 0.0f, 1.0f);
                for (int c : {200, 120, 60, covers}) p.bgra.push_back((uint8_t)std::lround(a * c));
            }
        return p;
    };
    const std::vector<scene::PiecePixels> pieces{disc({101, 33, 190, 141}, 255), disc({251, 121, 320, 180}, 0)};
    const std::vector<app::Screen> wall{{{0, 0, 160, 180}, true, true}, {{160, 0, 320, 180}, true, false}};
    for (const std::vector<app::Screen> &screens : {std::vector<app::Screen>{}, wall})
        for (float percent : {0.3f, 1.5f, 4.0f}) {
            app::Parts whole;
            CHECK(app::PlaceParts(app::PartsOf(kW, kH, back, pieces), Scaling::Stretch, Focus{}, 1.0f, percent, kW, kH, screens, &whole));
            std::vector<uint8_t> blurred = back;
            std::vector<scene::PiecePixels> some = pieces;
            app::BlurFrame(&blurred, &some, kW, kH, percent, screens);
            const app::Parts got = app::PartsOf(kW, kH, blurred, some);
            const auto off = [](const Picture &a, const Picture &b) {
                int most = a.bgra.size() == b.bgra.size() ? 0 : 999;
                for (size_t i = 0; most < 999 && i < a.bgra.size(); ++i) most = std::max(most, std::abs(a.bgra[i] - b.bgra[i]));
                return most;
            };
            CHECK(got.pieces.size() == 2 && whole.pieces.size() == 2 && off(got.back, whole.back) == 0);
            for (size_t k = 0; k < 2 && k < got.pieces.size(); ++k) CHECK(off(got.pieces[k], whole.pieces[k]) <= 1);
            // The smallest blur leaves them small.
            if (screens.empty() && percent < 1) CHECK(some[0].area.left > 80 && some[0].area.right < 210);
        }
}

// The part of a decoded frame that is its picture stays inside the frame, whatever its media type says.
TEST(ApertureStaysInTheFrame) {
    const auto is = [](const Aperture &a, uint32_t left, uint32_t top, uint32_t width, uint32_t height) {
        return a.left == left && a.top == top && a.width == width && a.height == height;
    };
    CHECK(is(ApertureIn(1920, 1088, 0, 0, 1920, 1080), 0, 0, 1920, 1080) && is(ApertureIn(1920, 1088, 8, 4, 100, 50), 8, 4, 100, 50));
    CHECK(is(ApertureIn(1920, 1088, 0, 0, 0, 0), 0, 0, 1920, 1088) && is(ApertureIn(1920, 1088, 5, 5, -1, 1080), 0, 0, 1920, 1088));
    CHECK(is(ApertureIn(1920, 1088, -32768, -1, 4000, 4000), 0, 0, 1920, 1088));
    CHECK(is(ApertureIn(16, 16, 32767, 20, 100, 100), 15, 15, 1, 1) && is(ApertureIn(16, 16, 10, 0, LONG_MAX, LONG_MAX), 10, 0, 6, 16));
}

// A picture whose height nothing bounds is not decoded, and what stands for a wallpaper's still has to be one.
TEST(PicturesTooLargeAreNotDecoded) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    wchar_t temp[MAX_PATH];
    CHECK(GetTempPathW(MAX_PATH, temp) > 0);
    const std::wstring path = std::wstring(temp) + L"animelogon-tall-" + std::to_wstring(GetCurrentProcessId()) + L".bmp";
    // A file of nothing but zeros after its header, which takes no room on the disk.
    const auto write = [&](int32_t width, int32_t height, uint16_t bits, uint64_t row) {
        std::vector<uint8_t> head(62);
        BITMAPFILEHEADER file{};
        BITMAPINFOHEADER info{};
        const uint32_t offset = bits == 1 ? 62 : 54;
        file.bfType = 0x4D42;
        file.bfOffBits = offset;
        file.bfSize = (DWORD)(offset + row * height);
        info.biSize = sizeof(info);
        info.biWidth = width;
        info.biHeight = height;
        info.biPlanes = 1;
        info.biBitCount = bits;
        std::memcpy(head.data(), &file, sizeof(file));
        std::memcpy(head.data() + sizeof(file), &info, sizeof(info));
        const HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(h != INVALID_HANDLE_VALUE);
        DWORD n = 0;
        LARGE_INTEGER end;
        end.QuadPart = (LONGLONG)(offset + row * height);
        CHECK(WriteFile(h, head.data(), offset, &n, nullptr) && SetFilePointerEx(h, end, nullptr, FILE_BEGIN) && SetEndOfFile(h));
        CloseHandle(h);
    };
    Picture p;
    // One bit a pixel: 8 MB of file, 2 GB of picture.
    write(256, 2000000, 1, 32);
    CHECK(!LoadPicture(path, 640, &p) && p.bgra.empty() && !LoadStill(path, 640, &p));
    write(64, 2000, 1, 8);
    CHECK(LoadPicture(path, 640, &p) && p.width == 64 && p.height == 2000);
    CHECK(!LoadStill(path, 640, &p));
    // As the store writes one.
    const std::vector<uint8_t> white(32 * 16 * 4, 255), still = bitmap::Build(32, 16, white.data(), white.size());
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD n = 0;
    CHECK(WriteFile(h, still.data(), (DWORD)still.size(), &n, nullptr));
    CloseHandle(h);
    CHECK(LoadStill(path, 16, &p) && p.width == 16 && p.height == 8);
    CHECK(!LoadStill(path + L".none", 16, &p));
    DeleteFileW(path.c_str());
    if (SUCCEEDED(co)) CoUninitialize();
}
