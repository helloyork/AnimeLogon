// The logon screen last shown: which theme the overlay put on it, in which session and when.
//
// The overlay of the console session (SYSTEM) writes it as it covers a logon screen. The signed-in
// person's agent reads it when they reach their desktop, after signing in or unlocking, and plays
// that theme's greeting (scenegraph.h Greeting): the theme the screen showed, even when the theme
// list (rotation.h) has moved on since, as it does once the desktop is up. Users may read it.
//
// shown.ini, one key=value per line, UTF-8, every key at most once:
//   format=1
//   session=<id>   the terminal session whose logon screen it was
//   at=<ticks>     when the screen was covered, in UTC FILETIME ticks
//   theme=<id>     the theme of the primary display: "default" or a theme id
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace animelogon::shown {

constexpr size_t kMaxBytes = 1024;

struct Shown {
    DWORD session = 0xFFFFFFFF;
    uint64_t at = 0;
    std::wstring theme;
};

// %ProgramData%\AnimeLogon\shown.ini
std::wstring Path();

std::string Serialize(const Shown &shown);
bool Parse(std::string_view text, Shown *out, std::wstring *why = nullptr);
// Reads shown.ini. False when it is missing, could have been written by anyone but an administrator,
// or is malformed.
bool Load(Shown *out, std::wstring *why = nullptr);
// SYSTEM or elevated callers only.
DWORD Save(const Shown &shown);

}  // namespace animelogon::shown
