// A theme's background music: the one sound the logon screen plays while it shows the theme, looped,
// from the moment it covers the screen until it gives way to the sign-in screen. Only one plays at a
// time: the primary display's theme's (overlay/src/plan.h).
//
// Where it comes from, the first that applies:
//   1. settings.ini's theme.<id>.music, what the user chose: a sound file of their own (a library
//      file, files.h), the wallpaper's sound track, or none;
//   2. the theme's own <music> (theme.h): a file it carries, which importing it kept in the library,
//      the wallpaper's sound track, or none;
//   3. the wallpaper's sound track, when it has one -- a video wallpaper's, the video of a scene's, or
//      a web wallpaper's page's own sound, which any page may make.
// A file that is not in the library (any more) counts as not chosen, so the next one applies. The
// volume is settings.ini's theme.<id>.music-volume, else the theme's own, else 1; AnimeLogon's own
// volume and the music's (settings.h AudioSettings) come on top of it.
//
// The wallpaper's sound track keeps its picture's time: the overlay plays it in step with the video
// and loops both together. A music file keeps its own time and loops at its own length; the video
// then plays without sound.
#pragma once

#include <functional>
#include <string>
#include <vector>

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

struct Music {
    Source source = Source::None;  // what plays
    std::wstring file;    // Source::File: the library file's id
    std::wstring path;    // the WAV to play; empty for none
    std::wstring label;   // Source::File: the file's name
    double seconds = 0;   // Source::File: how long it plays before it loops
    float volume = 1.0f;  // the theme's own, 0..1
    // Source::File: seconds its loop crossfades over, 0 for a cut. The sound track loops as the
    // video does instead (ResolvedTheme::crossfade).
    float crossfade = 0.0f;
    // What settings.ini and the theme name, before anything is found missing: "video", "none" or a
    // library file id.
    std::wstring chosen, own;
    float ownVolume = 1.0f;
    float ownCrossfade = 0.0f;
    std::wstring ownLabel;  // the theme's own file's name, when it is a file that is there
    double ownSeconds = 0;
    // Whether the wallpaper shown has a sound track, and the WAV that holds it.
    bool videoHasSound = false;
    std::wstring videoPath;

    bool Plays() const { return source != Source::None && !path.empty() && volume > 0.0f; }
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

}  // namespace animelogon::music
