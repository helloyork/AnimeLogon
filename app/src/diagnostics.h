// Diagnostics: a .zip the person saves from the settings page and attaches to a problem report. It
// holds what a report needs and nothing it does not, and nothing is sent anywhere:
//   summary.txt   AnimeLogon's version, architecture, edition and locations; Windows' version,
//                 edition and language; each display and graphics adapter; the service, the changes
//                 the installer makes to Windows, the most recent ways the lock screen ended; and
//                 which logs are in the archive, and why any are not
//   settings.ini  as it is
//   themes.txt    each theme's id and kind, and its wallpaper's kind, size and video format, with
//                 no names, pictures or videos
//   logs/         the end of each AnimeLogon log the person can read: logs/machine/ from
//                 %ProgramData%\AnimeLogon\logs, logs/user/ from %LOCALAPPDATA%\AnimeLogon
// In every file, a path inside the person's profile reads %USERPROFILE%\..., and their account's
// names read %USERNAME%. It is written as the person, without elevation, so a log only
// administrators can read is listed in summary.txt as not included.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/wallpaper.h"

namespace app::diagnostics {

// How the person can show up in text: their profile folder in each spelling a path may take, and
// the names of their account. Mine() reads them for the person running this program.
struct Person {
    std::vector<std::wstring> profiles;  // C:\Users\name, and other spellings of it
    std::vector<std::wstring> names;     // the account's name, its full name
};
Person Mine();

// `text` with each path inside one of `person.profiles` beginning %USERPROFILE% instead (ignoring
// case), then each other mention of one of `person.names` written %USERNAME% where it stands as a
// word of its own: not inside a longer run of letters and digits.
std::wstring Scrub(std::wstring_view text, const Person &person);
std::string ScrubUtf8(std::string_view utf8, const Person &person);

// The end of a log of which `skipped` bytes before `bytes` were already left out: its last `cap`
// bytes from the start of a line, after a line saying how many bytes before them are left out.
// The bytes as they are when they fit and nothing was skipped.
std::string Tail(std::string_view bytes, size_t cap, unsigned long long skipped = 0);

// The lines of the launcher's log that say how a lock screen ended ("launcher: overlay exited"),
// the last `count` of them, oldest first, without their line ends.
std::vector<std::string> Exits(std::string_view log, size_t count);

// One theme of the library, as the settings app shows it.
struct ThemeRow {
    std::wstring id;
    bool builtIn = false;
    bool plugin = false;     // bound to a plugin, its wallpaper
    bool inUse = false;      // on the logon screen, on any display
    std::wstring wallpaper;  // the ref of the wallpaper it shows, with the person's changes
    size_t components = 0;   // instances shown
};

// What the window knows that the archive describes; everything else is read while it is written.
struct Inputs {
    std::vector<ThemeRow> themes;
    std::vector<animelogon::WallpaperInfo> wallpapers;
};

// Writes the archive to `zip`, replacing what is there. For a thread of its own: it reads files,
// the registry and Media Foundation (the caller has started COM). `why` says what went wrong, for
// the log.
bool Write(const Inputs &inputs, const std::wstring &zip, std::wstring *why);

}  // namespace app::diagnostics
