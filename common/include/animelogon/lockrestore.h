// Every account's own lock screen picture, put back when AnimeLogon is removed.
//
// AnimeLogon sets each signed-in account's lock screen picture (signin.h) and records what the
// account had in its own HKCU\Software\AnimeLogon\LockScreen (app/src/lockscreen.h). Only the
// account itself can set it back, from its own session: the service does so at once for every
// account signed in when it is asked (machine::AskServiceToRestore). Every other account that still
// has a record gets a one-time step at its next sign-in: a small PowerShell script in its own
// %LOCALAPPDATA%\AnimeLogon, run from its RunOnce key, which deletes itself first, then sets the
// picture back, puts Windows Spotlight's switch back and deletes the record and the copy. If
// AnimeLogon is installed again by then, the script leaves the record for that install.
//
// An uninstall that deletes the themes and settings too (--purge) also takes away what AnimeLogon
// left in each account: its HKCU\Software\AnimeLogon, its %LOCALAPPDATA%\AnimeLogon (logs and work
// files), and the AppContainer profiles its components' sandboxes ran in. The uninstaller deletes
// the key at once; the folder and the AppContainer profiles go in the same one-time step, which
// every account with anything of AnimeLogon's left then gets, deleted by the account itself.
//
// The uninstaller runs as an administrator, and the folders on the way to the script are the
// account's own: any of them could be a link to anywhere. So it writes the script without ever
// following one (PlaceStep), deletes nothing else in the profile, and gives an account whose way
// there is not plain no step at all.
#pragma once

#include <windows.h>

#include <functional>
#include <string>

namespace animelogon::lockrestore {

// The script's name in the account's %LOCALAPPDATA%\AnimeLogon.
constexpr const wchar_t *kScriptName = L"restore-lock-screen.ps1";

// The script, ASCII: its param block (-Purge), RemoveEntryFunction(), then what the step does. Run
// with -Purge it also deletes what AnimeLogon left in the account.
std::string Script();
// The PowerShell function the script deletes its own copy and the account's folder with, never
// following a link.
const char *RemoveEntryFunction();
// The RunOnce command that runs the script at `scriptPath`, with -Purge when `purge`.
std::wstring CommandFor(const std::wstring &scriptPath, bool purge = false);

// Writes the script as <profile>\AppData\Local\AnimeLogon\restore-lock-screen.ps1 without following a
// link anywhere on the way (secure::OpenPlainDirectory and the functions beside it): the profile
// folder by its path, AppData, Local and AnimeLogon each by its name relative to the one above,
// refused if any is a link or not a directory, and each held so that none can be renamed or replaced
// meanwhile; AnimeLogon made when missing. An entry already named like the script is deleted as it
// is (a link as the link), and the script made new in its place. Then, with all of it still held,
// `schedule` is given the RunOnce command for it. If anything fails -- `schedule` included -- nothing
// is left: the file goes, and the folder too if it was made here. ERROR_SUCCESS, or the error with `why`.
DWORD PlaceStep(const std::wstring &profile, bool purge, const std::function<DWORD(const std::wstring &command)> &schedule,
                std::wstring *why);

// For the uninstaller (administrators only): gives each account with a record its one-time step,
// and with `purge` first deletes AnimeLogon's key in every account and gives the step to each that
// has anything left. Returns how many accounts got it; `unreachable` counts accounts with a profile
// whose settings could not be read or written, or whose step could not be placed.
int ScheduleForAccounts(int *unreachable, bool purge = false);

}  // namespace animelogon::lockrestore
