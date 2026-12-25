#pragma once
#include "staging.h"
#include "transcode.h"
#include "animelogon/package.h"
namespace staging {
// A video, staged into `dir` as the library keeps one: video.mp4, audio.wav when it has sound, and
// wallpaper.ini, which `info` (optional) receives. Every video goes in this way, whether it was chosen by
// itself, is a theme package's wallpaper or is part of a scene; store.cpp checks each of them again. With `hdr`
// -- a wallpaper the person brings in, not a scene's video -- an HDR video is staged as one instead
// (hdrimport.h): hdr.mp4 and what this machine makes beside it, and wallpaper.ini saying so.
Result StageVideo(const transcode::Source &source, const std::wstring &dir, const std::wstring &name, const std::atomic<bool> &cancel,
                  const Progress &progress, animelogon::WallpaperInfo *info = nullptr, bool hdr = false, bool forHere = true);
// What to tell the person about an archive that holds something larger than it may (package::Reader::TooLarge).
std::wstring TooLarge(const animelogon::package::Reader::Oversized &what);
// A refusal said in the interface language, and under it what the reader of a component's, a theme's or a
// scene's own files found (the line of its markup, its shader's error), in the English the developer
// tools print it in: for its author, who fixes it with those tools.
std::wstring WithDetail(const std::wstring &message, const std::wstring &detail);
// The scene in `reader`, staged into `dir` as the library keeps one: scene.xml with its files as the renderer
// made them, still.bmp and wallpaper.ini. `name` names it in the library; empty, its own name does.
Result SceneWallpaper(animelogon::package::Reader &reader, const std::wstring &dir, const std::wstring &name,
                      const std::atomic<bool> &cancel, const Progress &progress);
// A scene a theme package carries (`entry`, its wallpaper.alscene), staged in dir\wallpaper\ as SceneWallpaper stages it,
// whether or not the settings app takes scenes (kTakesScenes).
Result SceneFromPackage(const animelogon::package::Reader &reader, const animelogon::package::Entry &entry, const std::wstring &dir,
                        const std::wstring &name, const std::atomic<bool> &cancel, const Progress &progress);
// An .alscene as a new theme, staged for --commit-package: the scene and a theme.xml that places it and the
// clock, named as the scene names itself (cut to a theme name's length). Turned away while !kTakesScenes.
Result Scene(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel, const Progress &progress);
// The same import for authors' tools (tools/scene_preview), which preview a scene whether or not the
// settings app takes scenes.
Result SceneForAuthors(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel, const Progress &progress);
}
