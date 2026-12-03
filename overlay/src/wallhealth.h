// How scenes and web wallpapers have fared on the logon screen, kept in the library as
// scene-health.ini, one `<wallpaper id>=<failures>,<0 or 1>` a line:
// - how many locks in a row it failed on, up to kMaxFailures, after which it shows its still until
//   another wallpaper takes its place;
// - whether it failed since the person at the console was last at their desktop, which keeps it
//   still until they are.
// A development overlay is not elevated and cannot change the real store: it keeps the counts in
// memory only.
#pragma once

#include <map>
#include <set>
#include <string>

#include "plan.h"

class WallpaperHealth {
public:
    static constexpr int kMaxFailures = 3;

    // Forgets every wallpaper `plan` does not show as a scene or a web page: one shown again later
    // starts afresh.
    void Keep(const plan::Plan &plan);
    int Failures(const std::wstring &id);
    bool Blocked(const std::wstring &id);
    // A lock it failed on: how many in a row now.
    int Fail(const std::wstring &id);
    // A lock it played through.
    void Played(const std::wstring &id);
    // Somebody is at their desktop: whatever failed since may play again. True when something did.
    bool Unlocked();

private:
    void Read();
    void Save();

    bool read_ = false;
    std::map<std::wstring, int> failures_;
    std::set<std::wstring> blocked_;
    std::string savedText_;
};
