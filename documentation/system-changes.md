# Changes to Windows

[中文](system-changes.zh-CN.md) · [Documentation](README.md)

The setup program describes the first two changes below and asks for confirmation on a first
installation. It does not ask when the Windows lock screen is already turned off, for example during an
update.

## Restored when AnimeLogon is turned off or uninstalled

| Change | Details |
|---|---|
| Windows lock screen turned off | Required for AnimeLogon to be visible. Windows Spotlight and lock screen widgets are unavailable. |
| Sign-in screen background replaced | The lock screen picture of each signed-in account is set to the current theme's picture, and Windows Spotlight is turned off for the account. A picture chosen in Windows Settings is replaced. |
| `DisableLogonBackgroundImage` removed | This Windows policy shows a plain color instead of the sign-in screen background. If it is set, its value is recorded and the policy is removed. |
| `DisableAutomaticRestartSignOn` set | After a restart, such as for a Windows update, Windows shows the sign-in screen instead of signing in and locking automatically. Controlled by **Settings > General > Show the sign-in screen after a restart**, on by default. |
| `PersonalizationCSP` lock screen picture set | Only with **Settings > General > Use the same sign-in background for all accounts** on, off by default. Windows shows the theme's picture on the sign-in screen for every account, before their own lock screen pictures. The picture changes with the theme and its settings, not each time a plugin shows another scene. Any value already there is recorded. |

Lock screen pictures and Windows Spotlight are restored immediately for accounts that are signed in, and
at the next sign-in for other accounts.

## Installed with AnimeLogon

| Item | Details | When turned off | When uninstalled |
|---|---|---|---|
| Windows service **AnimeLogon** | Shows the lock screen. Runs as the local system account and starts with Windows. | Stopped, set to start manually | Removed |
| Startup entry | Shows the system tray icon at sign-in, for every account. Can be disabled under **Startup apps** in Task Manager. | Kept | Removed |
| File types | `.altheme`, `.alcomp` and `.alplugin` open with AnimeLogon, for every account. | Kept | Removed |
| Web wallpaper runtime | `web.exe` and the Chromium Embedded Framework, about 355 MB. App containers have read access to its folder. | Kept | Removed |
| Microsoft Edge WebView2 runtime | Displays the AnimeLogon window. Included in Windows 11; if it is missing, the setup program downloads Microsoft's installer from `go.microsoft.com`, verifies Microsoft's signature and runs it. | Kept | Kept, as other apps use it |

## Conflicting programs

If a program known to conflict with AnimeLogon on the sign-in screen is active, the setup program turns it
off. The program is not uninstalled and stays turned off after AnimeLogon is uninstalled.

## Storage

The programs are installed in `C:\Program Files\AnimeLogon`, so that the lock screen is available as soon
as Windows starts. Imported videos, pictures and themes are stored on the drive selected in the setup
program:

- the Windows drive: `%ProgramData%\AnimeLogon`
- another drive: `<drive>:\AnimeLogon\Library`

To change the drive, uninstall AnimeLogon and install it again. Themes kept during uninstallation remain
on their drive. See [File locations](file-locations.md).

## Web wallpapers

A web wallpaper runs a web page on the lock screen and the sign-in screen. The page may originate from the
internet, as Wallpaper Engine's do. It runs in `web.exe`, in a sandbox with the following limits:

- an app container without network access, and without access to files other than its own
- a separate desktop
- at most 3 GB of memory and half of the processor
