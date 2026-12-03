// How scenes and web wallpapers have fared on the logon screen: scene-health.ini in the data
// directory, written by the logon screen and readable by everyone. One line a wallpaper:
//   <wallpaper id>=<failures>,<0 or 1>,<when>,<why>
// - failures: how many locks in a row it failed on, up to kMaxFailures, after which it shows its still
//   picture until another wallpaper takes its place or the settings app asks for another try
//   (--retry-wallpaper);
// - 0 or 1: whether it failed since the person at the console was last at their desktop, which keeps
//   it still until they are;
// - when and why: the last failure, as 2026-12-03T09:30:00 and a line of English from the log.
// Files written before the last two fields existed end after the second; they read with no time
// and no reason.
#pragma once

#include <map>
#include <string>
#include <string_view>

namespace animelogon::wallhealth {

constexpr int kMaxFailures = 3;
constexpr size_t kMaxWhy = 240;     // characters of a reason kept
constexpr size_t kMaxEntries = 64;  // lines read; the logon screen keeps only the wallpapers it shows

struct Entry {
    int failures = 0;
    bool blocked = false;
    std::wstring when;  // empty when not known
    std::wstring why;   // empty when not known
};

std::wstring Path();  // <data>\scene-health.ini

// Lines that do not read as above are skipped; at most kMaxEntries.
std::map<std::wstring, Entry> Parse(std::string_view utf8);
std::string Serialize(const std::map<std::wstring, Entry> &entries);

// The file at Path(), when it is trusted (secure.h); otherwise, or missing, nothing.
std::map<std::wstring, Entry> Read();

// The local time now, as `when` holds it.
std::wstring Now();

}  // namespace animelogon::wallhealth
