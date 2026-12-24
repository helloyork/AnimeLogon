// A sandbox to try projects in (project_tests.cpp, sceneedit_tests.cpp), and a window without a page.
#pragma once

#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "check.h"

#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/scenehost.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "commit.h"
#include "json.h"
#include "library.h"
#include "projectbuild.h"
#include "projects.h"
#include "scratch.h"
#include "staging.h"

namespace projectbox {

using namespace animelogon;

inline const std::wstring kPicture = L"00000000000000a1", kOther = L"00000000000000a2", kTheme = L"00000000000000b1";

inline std::vector<uint8_t> Bitmap(int width, int height, uint8_t red) {
    std::vector<uint8_t> bgra((size_t)width * height * 4, 255);
    for (int i = 0; i < width * height; ++i) {
        bgra[i * 4] = (uint8_t)(i % width);
        bgra[i * 4 + 1] = (uint8_t)(i / width);
        bgra[i * 4 + 2] = red;
    }
    return bitmap::Build(width, height, bgra.data(), bgra.size());
}

// Whether a project with a scene can be built here: scene.exe, which draws it, needs a real graphics adapter, as hosted
// runners have none.
inline bool CanDraw() {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC d{};
    std::wstring why;
    if (scene::Device(&device, &why) && SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&d)) &&
        !(d.VendorId == 0x1414 && d.DeviceId == 0x8c))
        return true;
    std::printf("  skipped: no hardware adapter to draw a scene with\n");
    return false;
}

// An installed theme called "Installed" over a picture, another picture, and a picture file outside.
struct Box {
    std::wstring dir, file;
    Box() {
        // Named in full: the library refuses a path with a short name in it, as %TEMP% may have.
        wchar_t temp[MAX_PATH]{}, longer[32768]{};
        GetTempPathW(MAX_PATH, temp);
        const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
        dir = std::wstring(n && n < ARRAYSIZE(longer) ? longer : temp) + L"projects-" + RandomHex(6);
        paths::UseSandbox(dir);
        CHECK(paths::CreateDirectories(paths::DataDir()) && paths::CreateDirectories(paths::UserDataDir()));
        const std::string ini = "theme = " + ToUtf8(kTheme) + "\r\n";
        CHECK(scratch::WriteFileBytes(paths::SettingsPath(), ini.data(), ini.size()));
        for (const std::wstring &id : {kPicture, kOther}) {
            const std::vector<uint8_t> bmp = Bitmap(320, 180, id == kPicture ? 200 : 20);
            WallpaperInfo info;
            info.kind = WallpaperKind::Image;
            info.name = id == kPicture ? L"Sea" : L"Hill";
            info.width = 320;
            info.height = 180;
            const std::string text = ToUtf8(SerializeWallpaperInfo(info));
            CHECK(paths::CreateDirectories(WallpaperDir(id)) && scratch::WriteFileBytes(WallpaperImagePath(id), bmp.data(), bmp.size()) &&
                  scratch::WriteFileBytes(WallpaperInfoPath(id), text.data(), text.size()));
        }
        theme::Theme t;
        t.name = L"Installed";
        t.wallpaper = kPicture;
        t.components.push_back({kClockComponent, kClockComponent, true, {}});
        const std::string text = theme::Normalize(t);
        const std::wstring path = ThemeFilePath(kTheme);
        CHECK(paths::CreateDirectories(path.substr(0, path.find_last_of(L'\\'))) && scratch::WriteFileBytes(path, text.data(), text.size()));
        file = dir + L"\\Harbour.bmp";
        const std::vector<uint8_t> picture = Bitmap(640, 360, 120);
        CHECK(scratch::WriteFileBytes(file, picture.data(), picture.size()));
    }
    ~Box() {
        paths::UseSandbox(L"");
        secure::RemoveTree(dir);
    }
};

// What Host does around the page's messages (host_project.cpp, Host::Edited), with commands the elevated
// helper would run run here on the sandbox's library.
struct Page {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    app::Projects projects{app::DiskStores()};
    app::Library library{projects};
    std::wstring why;
    std::vector<std::wstring> made, asked;
    std::vector<std::wstring> questions;  // the themes built in another folder it was asked about replacing, and the answer
    bool replace = true;
    int answer = -1;  // what the elevated side says instead of doing what it is asked, or -1
    std::function<void()> meanwhile;  // what another window does while the elevated side is at work

    ~Page() {
        projects.Close();
        if (SUCCEEDED(com)) CoUninitialize();
    }
    bool Opened(bool ok) {
        if (ok) library.Reload();
        return ok && library.Open(projects.id());
    }
    bool Open(const std::wstring &dir) { return Opened(projects.Open(dir, &why)); }
    // A project of a picture or a video file.
    bool New(const std::wstring &file, const std::wstring &name) {
        std::unique_ptr<app::project::Folder> f = app::project::Folder::New(app::Projects::NewDir(name));
        const std::atomic<bool> cancel{false};
        if (!f || !staging::Media(file, f->dir() + L"\\new", cancel, {}, name).ok) return false;
        return Opened(projects.BeginStaged(std::move(f), name, &why));
    }
    void Close() {
        if (library.open() == projects.id()) library.Close();
        projects.Close();
        library.Reload();
    }
    // An edit to the theme on its page, the project's or an installed one's.
    bool Edited(bool ok) { return ok && library.Save(); }
    bool Clock(const wchar_t *x, int gesture = 0) {
        projects.Gesture(gesture);
        return Edited(library.SetValue(L"clock", L"p1.offset-x", x, gesture));
    }
    bool Animate() {
        projects.Gesture(0);
        return projects.Animate(library, &why) && projects.Save();
    }
    bool Edit(const std::wstring &text, int gesture = 0) {
        json::Value v;
        projects.Gesture(gesture);
        return json::Parse(L"[" + text + L"]", &v) && projects.Edit(library, v.Items(), &made, &why) && projects.Save();
    }
    bool Undo() { return projects.Undo(library) && projects.Save(); }
    bool Redo() { return projects.Redo(library) && projects.Save(); }
    std::string Now() const { return app::project::Serialize(projects.now()); }

    app::projectbuild::Window Window() {
        app::projectbuild::Window w;
        w.elevated = [this](const std::wstring &args) {
            asked.push_back(args);
            if (meanwhile) meanwhile();
            return answer >= 0 ? answer
                               : commit::RunLine(args, scratch::PlainTarget(paths::DataDir()), commit::AccountsOf(GetCurrentProcess()));
        };
        w.save = [this] { return library.Save(); };
        if (const std::wstring theme = app::projectbuild::FromAnotherFolder(projects.folder()->dir()); !theme.empty()) {
            questions.push_back(theme);
            if (replace) w.replaces = theme;
        }
        return w;
    }
    app::projectbuild::Outcome Build(std::wstring *theme = nullptr) {
        const auto taken = app::projectbuild::Take(*projects.folder(), projects.now(), library.settings());
        const std::wstring dir = staging::NewImportDir();
        const std::atomic<bool> cancel{false};
        const staging::Result r = app::projectbuild::Stage(*taken, dir, cancel, {});
        if (!r.ok) std::printf("  not staged: %s\n", ToUtf8(r.error).c_str());
        CHECK(r.ok);
        const app::projectbuild::Outcome outcome =
            r.ok ? app::projectbuild::Commit(library, *projects.folder(), dir, Window(), theme) : app::projectbuild::Outcome::Failed;
        secure::RemoveTree(dir);
        return outcome;
    }
};

}  // namespace projectbox
