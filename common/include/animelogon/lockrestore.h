// Every account's own lock screen picture, put back when AnimeLogon is removed.
//
// AnimeLogon sets each signed-in account's lock screen picture (signin.h) and records what the
// account had in its own HKCU\Software\AnimeLogon\LockScreen (app/src/lockscreen.h). Only the
// account itself can set it back, from its own session: the service does so at once for every
// account signed in when it is asked (machine::AskServiceToRestore). Every other account that still
// has a record gets a one-time step at its next sign-in: a small PowerShell script, kept in its own
// HKCU\Software\AnimeLogon\RestoreStep and run from its RunOnce key, which sets the picture back,
// puts Windows Spotlight's switch back and deletes the record and the copy. If AnimeLogon is
// installed again by then, the script leaves the record for that install. Either way it deletes
// its own copy first.
//
// An uninstall that deletes the themes and settings too (--purge) also takes away what AnimeLogon
// left in each account: its HKCU\Software\AnimeLogon, its %LOCALAPPDATA%\AnimeLogon (logs and work
// files), and the AppContainer profiles its components' sandboxes ran in. The uninstaller deletes
// the key at once; the folder and the AppContainer profiles go in the same one-time step, which
// every account with anything of AnimeLogon's left then gets, deleted by the account itself.
//
// The uninstaller runs as an administrator and never creates, writes or deletes a file in another
// account's profile: a folder the account owns could be a link to anywhere. It only loads the
// account's settings and writes the step there.
#pragma once

#include <string>

namespace animelogon::lockrestore {

// The script, ASCII: RemoveEntryFunction() and then what the step does. With $Purge set to $true
// before it, it also deletes what AnimeLogon left in the account.
std::string Script();
// The PowerShell function the script deletes the account's folder with, never following a link.
const char *RemoveEntryFunction();
// What goes into the account's HKCU\Software\AnimeLogon\RestoreStep: the purge choice, then Script().
std::wstring StepText(bool purge);
// The RunOnce command that runs it from there; the same for every account (RunOnce takes command
// lines up to 260 characters, so the script itself cannot be in it).
std::wstring Command();

// For the uninstaller (administrators only): gives each account with a record its one-time step,
// and with `purge` first deletes AnimeLogon's key in every account and gives the step to each that
// has anything left. Returns how many accounts got it; `unreachable` counts accounts with a profile
// whose settings could not be read or written.
int ScheduleForAccounts(int *unreachable, bool purge = false);

}  // namespace animelogon::lockrestore
