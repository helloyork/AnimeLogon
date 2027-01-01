// Machine-wide changes AnimeLogon makes, and how each is undone. Administrators only.
#pragma once

#include <windows.h>

#include <string>

namespace animelogon::machine {

// --- Registry values Windows reads ----------------------------------------------------
// Each is recorded under HKLM\SOFTWARE\AnimeLogon\Restore the first time it is changed,
// and put back exactly as it was by RestoreWindowsLockScreen.

// Turns Windows' own lock screen off, so the credential screen (and the video over it)
// comes up directly. The sign-in background is each person's own lock screen picture, which
// their agent sets (signin.h); a PersonalizationCSP picture AnimeLogon set, as 1.0 always did, is
// put back, and the overlay names one again where the settings ask for it.
DWORD ApplyWindowsLockScreen();
DWORD RestoreWindowsLockScreen();
bool WindowsLockScreenApplied();
// The service's, while AnimeLogon is on: turns Windows' own lock screen off again when something else
// has turned it back on -- another program's clean-up deleting the policy -- since it would come up in
// front of AnimeLogon's. The original recorded when AnimeLogon was turned on stays the one put back.
// Does nothing while the service is not set to start by itself, which is AnimeLogon turned off. True
// when it wrote the policy; `*error` is the error when it could not.
bool KeepWindowsLockScreenOff(DWORD *error);

// After a restart, the sign-in screen rather than Windows signing the last person in and locking by
// itself (settings.h restart_sign_in): the policy DisableAutomaticRestartSignOn set to 1, recorded
// first, or, with `showSignIn` false, put back as it was. Writes only on a change.
DWORD ApplyRestartSignIn(bool showSignIn);
bool RestartSignInApplied();

// The picture behind the credential screen for the whole computer (settings.h
// sign_in_background_for_all): `image` named through PersonalizationCSP, what was there recorded first,
// or, with an empty `image`, put back as it was. Windows shows it before any account's own lock screen
// picture. Writes only on a change; `*changed` says whether it did.
DWORD ApplyMachinePicture(const std::wstring &image, bool *changed);

// Group policy that makes Windows ignore the lock screen image and paint a flat colour.
bool LogonBackgroundDisabledByPolicy();

// Each account's "Show lock screen background picture on the sign-in screen". Windows keeps
// it where only SYSTEM may write, so these run in the service. Show turns it on wherever it
// is off, recording the original; Restore puts the originals back.
DWORD ShowSignInBackground();
DWORD RestoreSignInBackground();
bool SignInBackgroundRestorePending();
// The service's control code for putting the sign-in background back -- RestoreSignInBackground,
// and the lock screen picture of the person at the console, which their own session puts back --
// and the start argument that does it once in a service that is not running.
constexpr DWORD kServiceControlRestore = 128;
constexpr const wchar_t *kServiceRestoreArg = L"--restore";
// Has the service put the sign-in background back; fails only while a recorded setting is left.
DWORD AskServiceToRestore();

// --- The service -------------------------------------------------------------------
// The service's place in Windows' start order (HKLM\SYSTEM\CurrentControlSet\Control\ServiceGroupOrder);
// "" is none. Automatic services are started group by group, and those in no group after all the groups:
// on a PC slow to start that is many seconds after its logon screen is up, with the password box in view
// until the overlay covers it. So the service is in the user profile service's group, which starts about
// when the logon screen comes up and after what the launcher needs (RPC, the session manager).
// Installed on another drive than Windows' it is in none: a program started from there during start-up
// is held until about when Microsoft Defender is running (5 s in a measured VM), and every service of
// the groups after this one would be held with it.
const wchar_t *ServiceGroup(const std::wstring &launcherPath);
// Who may do what with the service, set on it by every install: SYSTEM and Administrators everything;
// interactive and authenticated users only read its configuration, state, dependents and
// permissions (CC LC SW LO RC). Windows' default also lets interactive users send it a control of
// its own, and kServiceControlRestore puts the lock screen back and stops keeping Windows' lock
// screen off. Only an administrator's switch-off and uninstall send it, and nothing unelevated
// starts or stops the service.
constexpr const wchar_t *kServiceSddl =
    L"D:(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;CCLCSWLORC;;;IU)(A;;CCLCSWLORC;;;AU)";
DWORD InstallService(const std::wstring &launcherPath);
DWORD RemoveService();
DWORD StartLauncherService();
DWORD StopLauncherService(DWORD waitMs = 15000);
// SERVICE_RUNNING, SERVICE_STOPPED... or 0 if the service is not installed.
DWORD ServiceState();
DWORD SetServiceAutoStart(bool automatic);
bool ServiceAutoStart();

// --- The switch in the settings app ----------------------------------------------------
// On: Windows' lock screen off, the service automatic and running,
// the paused marker gone, setup finished (below); if any step fails, it is all undone
// again. Off: all of it undone, files and settings kept.
DWORD TurnOn(const std::wstring &launcherPath);
DWORD TurnOff();
bool IsOn();

// Installed but never switched on: an install that left switching on to the person (Steam's
// install script runs one), so the settings app opens on its setup wizard until they do.
// Kept under HKLM\SOFTWARE\AnimeLogon, so uninstalling forgets it; TurnOn clears it.
bool SetupPending();
DWORD MarkSetupPending();

bool Paused();                    // Ctrl+Alt+F11 was pressed on the logon screen
bool WritePausedMarker(const wchar_t *reason);
bool ClearPausedMarker();

// --- Installation record -------------------------------------------------------------
std::wstring InstallDir();        // from HKLM\SOFTWARE\AnimeLogon, empty if not installed
DWORD WriteInstallRecord(const std::wstring &dir);
// Removes HKLM\SOFTWARE\AnimeLogon; `keepRestore` keeps the recorded originals of a
// restore that failed, so a later install and uninstall can still put them back.
DWORD RemoveInstallRecord(bool keepRestore = false);

bool IsElevated();

}  // namespace animelogon::machine
