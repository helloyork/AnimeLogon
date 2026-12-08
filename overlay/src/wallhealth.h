// How scenes and web wallpapers have fared on the logon screen, kept in the library as
// scene-health.ini (animelogon/wallhealth.h):
// - how many locks in a row each failed on, up to kMaxFailures, after which it shows its still until
//   another wallpaper takes its place or the settings app asks for another try;
// - whether it failed since the person at the console was last at their desktop, which keeps it
//   still until they are;
// - when it last failed, and why.
// A development overlay is not elevated and cannot change the real store: it keeps the counts in
// memory only.
#pragma once

#include <windows.h>

#include <map>
#include <string>

#include "animelogon/wallhealth.h"
#include "plan.h"

// A scene or a web page started in Windows' first minutes starts while everything else does, and may
// take this long until it first shows something before that counts as a failure.
constexpr ULONGLONG kWindowsStartsMs = 3 * 60000, kPrepareStartingMs = 60000;

class WallpaperHealth {
public:
    static constexpr int kMaxFailures = animelogon::wallhealth::kMaxFailures;

    // Forgets every wallpaper `plan` does not show as a scene or a web page: one shown again later
    // starts afresh. Takes in first what the file says when someone else changed it since this
    // overlay last read or wrote it: the settings app's elevated helper forgets a wallpaper's
    // failures for another try (--retry-wallpaper).
    void Keep(const plan::Plan &plan);
    int Failures(const std::wstring &id);
    bool Blocked(const std::wstring &id);
    // A lock it failed on, and why: how many in a row now.
    int Fail(const std::wstring &id, const std::wstring &why = {});
    // A lock it played through.
    void Played(const std::wstring &id);
    // Somebody is at their desktop: whatever failed since may play again. True when something did.
    bool Unlocked();

private:
    void Read(bool again);
    void Save();

    bool read_ = false;
    std::map<std::wstring, animelogon::wallhealth::Entry> entries_;
    std::string savedText_;
};
