// A theme's background music: what the logon screen plays while it shows the theme, from the moment
// it covers the screen until the desktop is reached. Only one theme's plays at a time: the primary
// display's (overlay/src/plan.h).
//
// Where it comes from, the first that applies:
//   1. settings.ini's theme.<id>.music, what the user chose: sound files of their own (library files,
//      files.h), the wallpaper's sound track, or none;
//   2. the theme's own <music> (theme.h): files it carries, which importing it kept in the library,
//      the wallpaper's sound track, or none;
//   3. the wallpaper's sound track, when it has one -- a video wallpaper's, the video of a scene's, or
//      a web wallpaper's page's own sound, which any page may make.
// A file that is not in the library (any more) is left out; files none of which are there count as
// not chosen, so the next one applies. The
// volume is settings.ini's theme.<id>.music-volume, else the theme's own, else 1; AnimeLogon's own
// volume and the music's (settings.h AudioSettings) come on top of it.
//
// The wallpaper's sound track keeps its picture's time: the overlay plays it in step with the video
// and loops both together. Music files keep their own time, and the video plays without sound: one
// file loops at its own length; two or more play one after another, each next one drawn at random
// (draw.h) and never the one just played, so that every file plays once before any plays again. What
// the logon screen has drawn of each theme's files is remembered in DrawsPath, so that the next
// screen goes on with the same round.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "animelogon/draw.h"
#include "animelogon/files.h"
#include "animelogon/settings.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

namespace animelogon::music {

enum class Source {
    None,   // silence
    Video,  // the wallpaper's sound track
    File,   // a sound file of the library
};

// A sound file of the library that plays as music.
struct Track {
    std::wstring file;   // the library file's id
    std::wstring path;   // the WAV to play
    std::wstring label;  // the file's name
    double seconds = 0;  // how long it plays
};

struct Music {
    Source source = Source::None;  // what plays
    // Source::File: the files, in the order chosen; one loops, several are drawn from one after another.
    std::vector<Track> tracks;
    std::wstring path;    // Source::Video: the sound track (SoundTrackOf); empty otherwise
    float volume = 1.0f;  // the theme's own, 0..1
    // Source::File: seconds a file crossfades over into its next time round, or into the next file,
    // 0 for a cut. The sound track loops as the video does instead (ResolvedTheme::crossfade).
    float crossfade = 0.0f;
    // What settings.ini and the theme name, before anything is found missing: "video", "none" or
    // library file ids (settings.h IsMusicRef).
    std::wstring chosen, own;
    float ownVolume = 1.0f;
    float ownCrossfade = 0.0f;
    std::vector<Track> ownTracks;  // the theme's own files that are there
    // Whether the wallpaper shown has a sound track, and the WAV that holds it.
    bool videoHasSound = false;
    std::wstring videoPath;

    bool Plays() const {
        if (volume <= 0.0f) return false;
        return source == Source::Video ? !path.empty() : source == Source::File && !tracks.empty();
    }
    // The track of library file `file`, or nullptr when it is not one of them.
    const Track *Find(const std::wstring &file) const;
};

// The wallpaper's sound track, when it has one: a WAV; for a web wallpaper its web.pak, whose page
// makes its sound as it plays (the overlay takes it from web.exe, overlay/src/webwalls.h).
std::wstring SoundTrackOf(const WallpaperInfo &wallpaper);

// From the theme as it is installed (not with the overrides applied), its overrides (null for none),
// the wallpaper it shows (null for none) and `file`, which looks a library file up. A file the theme
// or the user names that `file` does not find is reported in `problems`.
Music Resolve(const theme::Theme &theme, const ThemeOverrides *overrides, const WallpaperInfo *wallpaper,
              const std::function<bool(const std::wstring &, files::File *)> &file,
              std::vector<std::wstring> *problems = nullptr);

// %ProgramData%\AnimeLogon\music.txt: what the logon screen has drawn of each theme's music files
// (draw.h Memory, by theme id), written only by the overlay, which runs as SYSTEM.
std::wstring DrawsPath();
// Reads it, or nothing when it is missing, could have been written by anyone but an administrator,
// or is too long.
draw::Memory LoadDraws();
// SYSTEM or elevated callers only.
void SaveDraws(const draw::Memory &memory);

}  // namespace animelogon::music
