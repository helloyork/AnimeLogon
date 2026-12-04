// Web wallpapers brought in: a Wallpaper Engine project of type "web", or any folder with a page,
// staged for --commit-package (store.h) as a theme of their own.
//
// The folder is packed whole into web.pak (webpak.h); the properties its project.json lists become
// settings.xml (websettings.h); and the page is drawn once by web.exe, in the same sandbox the logon
// screen runs it in but as the signed-in user, for still.bmp. Nothing of the page is read here but
// project.json and the headers of its video and sound files.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "animelogon/package.h"
#include "animelogon/websettings.h"
#include "staging.h"

namespace staging {

// What a web wallpaper's project.json says, as Web reads it.
struct WebProject {
    std::wstring title;    // one line; empty when it names none
    std::wstring page;     // the page to open, a path in the folder with '/' between folders
    std::wstring preview;  // a picture's file name in the folder, or empty
    bool wallpaperEngine = false;  // it names a Steam Workshop item: Wallpaper Engine's, not shared on
    animelogon::websettings::Document settings;
};

// Reads project.json: its type must be "web" (or missing); the page is its `file` (index.html when it
// names none); each of general.properties becomes a setting (websettings.h) with labels from
// general.localization where it has the words in AnimeLogon's languages. Properties of kinds there is
// no setting for ("directory"), and conditions that are not plain comparisons, are left out: the page
// then gets its own default, and the setting is always shown. `type` receives what it says it is.
bool ReadWebProject(std::string_view json, WebProject *out, std::wstring *type, std::wstring *why);

// A web wallpaper as a new theme, staged for --commit-package: dir\wallpaper\ holds wallpaper.ini,
// web.pak, settings.xml and still.bmp, and dir\theme.xml names it as wallpaper.alweb, with the clock
// coloured for the still as Media colours it. `folder` is a Wallpaper Engine project
// (`fromWallpaperEngine`) or a folder the person picked, with a project.json or an index.html. `name`
// names the theme, as Media's does; otherwise the project's title, or the folder's name. `origin` gives
// it its author and credit, as Media's does.
// Result::warning says when the page carries video or sound that web.exe cannot play (H.264, HEVC,
// AAC), or when the still picture is not the page because it drew nothing in time. dir\wallpaper\ is
// on the same drive as dir, which should be one from NewImportDir(true): web.pak is as large as the
// folder. Needs COM on the calling thread (for the still's colours).
Result Web(const std::wstring &folder, bool fromWallpaperEngine, const std::wstring &dir, const std::atomic<bool> &cancel,
           const Progress &progress, const std::wstring &name = L"", const Origin &origin = {});
// A web wallpaper a theme package carries (`entry`, its wallpaper.alweb, package.h), staged as Web
// stages a folder's, in dir\wallpaper\: its web.pak as it is, its settings as the package's
// settings.xml gives them, and its still drawn afresh. The page is the one the pack's project.json
// names, or index.html, as when its folder was first imported; the pack is marked as Wallpaper
// Engine's when that project.json names a Steam Workshop item. `name` names the wallpaper. theme.xml
// is the package's to write.
Result WebFromPackage(const animelogon::package::Reader &reader, const animelogon::package::Entry &entry, const std::wstring &dir,
                      const std::wstring &name, const std::atomic<bool> &cancel, const Progress &progress);
// The same whether or not the settings app takes web wallpapers yet (kTakesWeb): for tests and tools.
Result WebForTests(const std::wstring &folder, bool fromWallpaperEngine, const std::wstring &dir,
                   const std::atomic<bool> &cancel, const Progress &progress, const std::wstring &name = L"",
                   const Origin &origin = {});

// How many of the files under `folder` (as webpak::Pack listed them) are video or sound in a format
// web.exe cannot play: MP4 and QuickTime files with H.264, HEVC or AAC tracks, and ADTS .aac files.
size_t UnplayableMedia(const std::wstring &folder, const std::vector<std::string> &paths);

}  // namespace staging
