#pragma once
#include "staging.h"
#include "transcode.h"
#include "animelogon/package.h"
namespace staging {
// A video, staged into `dir` as the library keeps one: video.mp4, audio.wav when it has sound, and
// wallpaper.ini, which `info` (optional) receives. Every video goes in this way, whether it was chosen by
// itself, is a theme package's wallpaper or is part of a scene; store.cpp checks each of them again.
Result StageVideo(const transcode::Source &source, const std::wstring &dir, const std::wstring &name, const std::atomic<bool> &cancel,
                  const Progress &progress, animelogon::WallpaperInfo *info = nullptr);
// What to tell the person about an archive that holds something larger than it may (package::Reader::TooLarge).
std::wstring TooLarge(const animelogon::package::Reader::Oversized &what);
Result SceneWallpaper(animelogon::package::Reader &reader, const std::wstring &dir, const std::wstring &name,
                      const std::atomic<bool> &cancel, const Progress &progress);
// A scene a theme package carries (`entry`, its wallpaper.alscene), staged in dir\wallpaper\ as SceneWallpaper stages it,
// whether or not the settings app takes scenes yet.
Result SceneFromPackage(const animelogon::package::Reader &reader, const animelogon::package::Entry &entry, const std::wstring &dir,
                        const std::wstring &name, const std::atomic<bool> &cancel, const Progress &progress);
Result Scene(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel, const Progress &progress);
// The same import for authors' tools (tools/scene_preview), which preview a scene whether or not the
// settings app takes scenes yet (kTakesScenes).
Result SceneForAuthors(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel, const Progress &progress);
}
