// Every account's own lock screen picture, put back when AnimeLogon is removed.
//
// AnimeLogon sets each signed-in account's lock screen picture (signin.h) and records what the
// account had in its own HKCU\Software\AnimeLogon\LockScreen (app/src/lockscreen.h). Only the
// account itself can set it back, from its own session: the service does so at once for every
// account signed in when it is asked (machine::AskServiceToRestore). Every other account that still
// has a record gets a one-time step at its next sign-in: a small PowerShell script in its own
// %LOCALAPPDATA%\AnimeLogon, run from its RunOnce key, which sets the picture back, puts Windows
// Spotlight's switch back and deletes the record, the copy and itself. If AnimeLogon is installed
// again by then, the script leaves the record for that install and only deletes itself.
//
// An uninstall that deletes the themes and settings too (--purge) also takes away what AnimeLogon
// left in each account: its HKCU\Software\AnimeLogon, its %LOCALAPPDATA%\AnimeLogon (logs and work
// files), and the AppContainer profiles its components' sandboxes ran in. The uninstaller deletes
// at once what it can reach; the rest -- the files a program still running in a signed-in session
// holds, and the AppContainer profiles, which only the account itself can delete -- goes in the same
// one-time step, which every account with anything of AnimeLogon's left then gets.
#pragma once

#include <string>

namespace animelogon::lockrestore {

// The script, ASCII. Run with -Purge it also deletes what AnimeLogon left in the account.
const char *Script();
// The RunOnce command that runs the script at `scriptPath`, with -Purge when `purge`.
std::wstring CommandFor(const std::wstring &scriptPath, bool purge = false);

// For the uninstaller (administrators only): gives each account with a record its one-time step,
// and with `purge` first deletes what it can of AnimeLogon's in every account and gives the step to
// each that has anything left. Returns how many accounts got it; `unreachable` counts accounts with
// a profile whose settings could not be read or written.
int ScheduleForAccounts(int *unreachable, bool purge = false);

}  // namespace animelogon::lockrestore
