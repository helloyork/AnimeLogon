// Draws a theme as the logon screen draws it, with its own code (overlay/src presenter, plan and component
// layer), into a PNG instead of a window, from the stores of a settings app's sandbox (paths.h): nothing is
// locked, installed or shown. Not installed.
//
//   lock_picture <sandbox dir> <out.png> [options]
//     --theme <id>         the theme, in place of the one the sandbox's settings.ini names
//     --display <w>x<h>[@<x>,<y>]
//                          a display, the first the primary one; more than one stand side by side, each
//                          drawn in its place (monitor_mode in settings.ini says how), or where @ puts its
//                          top left corner; 1920x1080 without any
//     --app <png>          the same theme as the settings app draws it (app/src/pictures.h), and how far
//                          the two differ; also how far its picture of the components alone, laid over its
//                          picture of the wallpaper, differs from its whole picture, unless components lie
//                          between layers of the wallpaper
//     --diff <png>         with --app: how far each pixel differs, 32 times as bright
//     --without-layers     leaves the theme's layers out, for comparing
//     --live               scenes as the lock screen's renderers draw them (overlay/src/scenes.h), at their
//                          first moment, in place of their stills
//     --moments <n>        with --live: n pictures, a third of a second apart, <out>-0.png and so on
//     --time <frames>      how long the graphics card takes for a frame of the first display, with the
//                          theme's layers and without them, and how much of its memory is in use
//     --stills             first draws the scene stills the plan wants into the sandbox's library, as the
//                          lock screen does while somebody is at the desktop (overlay/src/scenestills.h),
//                          logging to <sandbox dir>\lock_picture.log
//
// The clock says the time now; what plays and the other data are the samples previews show, and spectra
// have settled at the sample sound's levels. A video is drawn at its first frame, a web wallpaper as its
// still, and a scene as well without --live. The sandbox's data directory is <sandbox dir>\ProgramData\AnimeLogon, which
// theme_fixture and import_cli commit write.
//
// Exit codes: 0 done, 1 failed (the reason is printed), 2 usage.
#include <windows.h>
#include <mfapi.h>

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "animelogon/log.h"
#include "animelogon/monitors.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/settings.h"
#include "animelogon/skinpreview.h"
#include "animelogon/wallpaper.h"

#include "library.h"
#include "offscreen.h"
#include "parts.h"
#include "pictures.h"
#include "plan.h"
#include "scenes.h"
#include "scenestills.h"
#include "animelogon/scenehost.h"
#include "wall.h"

using namespace animelogon;

namespace {

int Usage() {
    std::fwprintf(stderr, L"usage: lock_picture <sandbox dir> <out.png> [--theme <id>] [--display <w>x<h>[@<x>,<y>]]... [--app <png>]\n"
                          L"                    [--diff <png>] [--without-layers] [--live] [--moments <n>] [--time <frames>] [--stills]\n");
    return 2;
}

int Failed(const std::wstring &what) {
    std::fwprintf(stderr, L"lock_picture: %s\n", what.c_str());
    return 1;
}

// Puts the scenes of `plan` on `screen` as a lock would: prepared, begun, and faded in over their stills, the components
// under their layers after them; from the second on it goes on with those that play, for `goingOn` milliseconds.
bool Play(Scenes *scenes, offscreen::Screen *screen, const plan::Plan &plan, ULONGLONG goingOn = 0) {
    static const ULONGLONG start = GetTickCount64();
    if (!goingOn) {
        scenes->Prepare(screen->presenter(), plan);
        scenes->Power(false, false);
        scenes->Begin();
    }
    const ULONGLONG from = GetTickCount64();
    for (const ULONGLONG until = from + 30000; GetTickCount64() < until; Sleep(5)) {
        scene::Inputs inputs;
        inputs.data.time = goingOn ? (double)(GetTickCount64() - start) / 1000.0 : 0.0;
        scenes->Tick(inputs, true, 60, kFpsDisplay);
        bool whole = true;
        for (size_t i = 0; i < plan.displays.size(); ++i) {
            const plan::Display &d = plan.displays[i];
            if (d.wallpaper.source != plan::Source::Scene) continue;
            // Prepare reads the still again, which the frames are drawn over.
            whole = whole && screen->presenter().ImageStatus(d.wallpaper.path) != Presenter::ImageState::Reading;
            const Presenter::Picture p = scenes->Picture(d.wallpaper, d.canvas);
            whole = whole && p.sceneMix >= 1 && p.covered >= 1;
            screen->Show(i, p);
        }
        if (whole && GetTickCount64() >= from + goingOn) return true;
    }
    return false;
}

// Says how far two pictures differ, and draws it.
void Compare(const wchar_t *what, const Picture &a, const Picture &b, Picture *diff) {
    int worst = 0;
    size_t over2 = 0, differ = 0;
    if (diff) *diff = a;
    for (size_t i = 0; i < a.bgra.size() && i < b.bgra.size(); i += 4) {
        int most = 0;
        for (size_t c = 0; c < 3; ++c) {
            const int d = std::abs((int)a.bgra[i + c] - (int)b.bgra[i + c]);
            most = std::max(most, d);
            if (diff) diff->bgra[i + c] = (uint8_t)std::min(255, d * 32);
        }
        worst = std::max(worst, most);
        differ += most > 0;
        over2 += most > 2;
    }
    std::wprintf(L"%s: at most %d/255 apart; %zu of %zu pixels differ, %zu by more than 2\n", what, worst, differ, a.bgra.size() / 4, over2);
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    if (argc < 3) return Usage();
    std::wstring theme, appOut, diffOut;
    std::vector<SIZE> sizes;
    std::vector<POINT> corners;  // where each display's top left corner is; side by side where none was said
    bool layers = true, live = false, stills = false;
    int frames = 0, moments = 0;
    for (int i = 3; i < argc; ++i) {
        const std::wstring a = argv[i];
        const bool more = i + 1 < argc;
        SIZE s{};
        POINT at{LONG_MIN, LONG_MIN};
        if (a == L"--without-layers") layers = false;
        else if (a == L"--live") live = true;
        else if (a == L"--stills") stills = true;
        else if (a == L"--theme" && more) theme = argv[++i];
        else if (a == L"--app" && more) appOut = argv[++i];
        else if (a == L"--diff" && more) diffOut = argv[++i];
        else if (a == L"--time" && more) frames = _wtoi(argv[++i]);
        else if (a == L"--moments" && more) moments = _wtoi(argv[++i]);
        else if (a == L"--display" && more && swscanf_s(argv[i + 1], L"%ldx%ld@%ld,%ld", &s.cx, &s.cy, &at.x, &at.y) >= 2 && s.cx > 0 && s.cy > 0 &&
                 s.cx <= 16384 && s.cy <= 16384) {
            ++i;
            sizes.push_back(s);
            corners.push_back(at);
        }
        else return Usage();
    }
    if (sizes.empty()) {
        sizes.push_back({1920, 1080});
        corners.push_back({LONG_MIN, LONG_MIN});
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    wchar_t full[MAX_PATH + 1] = L"";
    GetFullPathNameW(argv[1], ARRAYSIZE(full), full, nullptr);
    paths::UseSandbox(full);

    app::Library library(app::DiskStores());
    Settings settings = library.settings();
    if (!theme.empty()) settings.theme = theme;
    std::vector<MonitorInfo> monitors;
    LONG left = 0;
    for (size_t i = 0; i < sizes.size(); ++i) {
        const SIZE &s = sizes[i];
        const POINT at = corners[i].x == LONG_MIN ? POINT{left, 0} : corners[i];
        MonitorInfo m;
        m.key = L"000000000000000" + std::to_wstring(monitors.size() + 1);
        m.rect = {at.x, at.y, at.x + s.cx, at.y + s.cy};
        m.primary = monitors.empty();
        left = std::max(left, m.rect.right);
        monitors.push_back(m);
    }
    plan::Plan plan = plan::Build(settings, monitors, DiskStore());
    if (stills) {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        std::wstring why;
        if (!scene::Device(&device, &why)) return Failed(why);
        // What the drawing says, as the lock screen's log would.
        log::Open(std::wstring(full) + L"\\lock_picture.log");
        // The lock screen makes it administrators-only on first use; a sandbox's is taken as it is (secure.h).
        CreateDirectoryW(StillsDir().c_str(), nullptr);
        SceneStills drawer;
        // Each still written is then in the plan, which wants the next.
        for (const ULONGLONG until = GetTickCount64() + 120000; drawer.Want(plan, device.Get()); Sleep(10)) {
            if (GetTickCount64() > until) return Failed(L"the stills were not drawn in two minutes");
            if (drawer.Tick(true)) plan = plan::Build(settings, monitors, DiskStore());
        }
        for (const plan::Display &d : plan.displays)
            if (d.wallpaper.source == plan::Source::Scene)
                std::wprintf(L"still: %s (its own: %s, %dx%d)\n", d.wallpaper.path.c_str(), d.wallpaper.ownStill.empty() ? L"none" : d.wallpaper.ownStill.c_str(),
                             d.wallpaper.stillWidth, d.wallpaper.stillHeight);
    }
    for (const std::wstring &p : plan.problems) std::wprintf(L"%s\n", p.c_str());
    plan::Plan bare = plan;
    for (plan::Display &d : bare.displays) d.wallpaper.layers.clear();
    if (!layers) plan = bare;
    for (const plan::Display &d : plan.displays) std::wprintf(L"%s\n", plan::Describe(d).c_str());

    const RECT wall = VirtualBounds(monitors);
    Picture shown;
    shown.width = (UINT)(wall.right - wall.left);
    shown.height = (UINT)(wall.bottom - wall.top);
    shown.bgra.assign((size_t)shown.width * shown.height * 4, 0);
    std::wstring why;
    {
        offscreen::Screen screen;
        WallpaperHealth health;
        Scenes scenes(health);
        if (!screen.Open(plan, settings, app::UserFormat(), &why)) return Failed(why);
        if (live && !Play(&scenes, &screen, plan)) return Failed(L"a scene was not drawn");
        for (int moment = 0; moment < std::max(1, live ? moments : 0); ++moment) {
            if (moment && !Play(&scenes, &screen, plan, 333)) return Failed(L"a scene was not drawn");
            for (size_t i = 0; i < plan.displays.size(); ++i) {
                const RECT &r = plan.displays[i].rect;
                Picture one;
                if (!screen.Draw(i, (UINT)(r.right - r.left), (UINT)(r.bottom - r.top), &one)) return Failed(L"a display could not be drawn");
                for (UINT y = 0; y < one.height; ++y)
                    memcpy(&shown.bgra[(((size_t)(r.top - wall.top) + y) * shown.width + (r.left - wall.left)) * 4], &one.bgra[(size_t)y * one.width * 4], (size_t)one.width * 4);
            }
            std::wstring name = argv[2];
            if (name.size() > 4) name.insert(name.size() - 4, L"-" + std::to_wstring(moment));
            if (live && moments > 0 && !SavePicture(name, shown)) return Failed(name + L" cannot be written");
        }
        if (frames > 0) {
            const UINT w = (UINT)sizes[0].cx, h = (UINT)sizes[0].cy;
            const double a = screen.Time(0, w, h, frames);
            std::wprintf(L"the graphics card's memory in use after them: %.0f MB\n", (double)screen.Memory() / 1048576.0);
            offscreen::Screen without;
            if (!without.Open(bare, settings, app::UserFormat(), &why)) return Failed(why);
            const double b = without.Time(0, w, h, frames);
            std::wprintf(L"a frame at %ux%u on the graphics card, the median of %d: %.3f ms with %zu layer(s), %.3f ms without\n", w, h, frames, a,
                         plan.displays[0].wallpaper.layers.size(), b);
        }
    }
    if (!SavePicture(argv[2], shown)) return Failed(std::wstring(argv[2]) + L" cannot be written");

    if (!appOut.empty()) {
        app::Pictures pictures(library);
        theme::Theme t = library.Edited(settings.theme);
        if (!layers) t.layers.clear();
        const std::vector<app::Screen> screens = app::Wall(settings, monitors, shown.width, shown.height);
        const std::vector<app::Screen> *on = screens.empty() ? nullptr : &screens;
        Picture whole, under, over, diff;
        // A scene with components between its layers is drawn in parts beside, and this once it has been.
        pictures.Theme(t, shown.width, shown.height, app::Draw::Everything, &whole, nullptr, on, L"", nullptr, settings.theme);
        pictures.Wait();
        if (!pictures.Theme(t, shown.width, shown.height, app::Draw::Everything, &whole, nullptr, on, L"", nullptr, settings.theme) ||
            !pictures.Theme(t, shown.width, shown.height, app::Draw::WallpaperOnly, &under, nullptr, on, L"", nullptr, settings.theme) ||
            !pictures.Theme(t, shown.width, shown.height, app::Draw::ComponentsOnly, &over, nullptr, on, L"", nullptr, settings.theme))
            return Failed(L"the settings app's pictures could not be drawn");
        if (!SavePicture(appOut, whole)) return Failed(appOut + L" cannot be written");
        Compare(L"the logon screen and the settings app's picture", shown, whole, &diff);
        if (!diffOut.empty() && !SavePicture(diffOut, diff)) return Failed(diffOut + L" cannot be written");
        if (app::DivisionOf(library, settings.theme, t).any()) return 0;
        for (size_t i = 0; i < over.bgra.size(); i += 4)
            for (size_t c = 0; c < 3; ++c)
                under.bgra[i + c] = (uint8_t)std::min(255, over.bgra[i + c] + (under.bgra[i + c] * (255 - over.bgra[i + 3]) + 127) / 255);
        Compare(L"its components laid over its wallpaper and its whole picture", under, whole, nullptr);
    }
    return 0;
}
