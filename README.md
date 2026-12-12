<img src="res/readme/banner.png" alt="AnimeLogon">

# AnimeLogon

[![Build](https://github.com/helloyork/AnimeLogon/actions/workflows/build.yml/badge.svg?branch=develop)](https://github.com/helloyork/AnimeLogon/actions/workflows/build.yml)
[![License: MPL 2.0](https://img.shields.io/badge/License-MPL_2.0-brightgreen.svg)](LICENSE)

AnimeLogon replaces the Windows 10/11 lock screen with an overlay it draws itself, so you
can place videos, widgets and other content on it.

[中文说明](README.zh-CN.md)

## Planned features

- [x] Full-screen video on the lock screen and on the sign-in screen at startup
- [x] Custom clock styles
- [x] Widgets
- [x] Theme rotation
- [x] Web wallpapers, Wallpaper Engine's included
- [ ] Scene wallpapers (HLSL and Lottie)

## Requirements

- x64 PCs: Windows 10 or Windows 11
- ARM64 PCs: Windows 11
- Administrator rights for installation
- The Microsoft Edge WebView2 runtime for the AnimeLogon window. Windows 11 includes it;
  on Windows 10 the installer installs it if it is missing, which takes an internet connection.

Windows N and KN editions are not supported.

## Installation

> The programs are not code-signed.

1. Download the setup program, `AnimeLogon-<version>-setup.exe`, from [Releases](https://github.com/helloyork/AnimeLogon/releases). The same setup program is used on x64 and ARM64 PCs; it installs the version for your PC's processor. If GitHub is slow to reach, the same file is on the [GitCode mirror](https://gitcode.com/nominaawa/AnimeLogon/releases).
2. Run it and follow the wizard. Its first page lets you choose the language. If Windows says "Windows protected your PC", select **More info > Run anyway**.
3. Open AnimeLogon from the Start menu and select **Import… > Theme** to add a video or picture.

For silent installation and uninstallation, see [Command line](#command-line).

What changed in each version is in [CHANGELOG.md](CHANGELOG.md).

## Usage

Lock the computer (<kbd>Win</kbd>+<kbd>L</kbd>) or restart it. The lock screen shows the theme in use
until you press a key or click, and the Windows sign-in screen appears.

To change it, click a theme in the theme library. Videos, pictures, web pages, Wallpaper Engine's
video and web wallpapers, and theme packages (.altheme) are added with **Import… > Theme**, and an
imported theme is put in use at once.
Double-clicking a .altheme file imports it the same way. Widgets are added with
**Import… > Component** or in the component library, and double-clicking a .alcomp file
imports one the same way. Select **Customize** on a theme to change its wallpaper and widgets. The
theme's menu also copies it, renames it and exports it as an .altheme file to share.

To make a theme of your own, select **Create a wallpaper** in the theme library. It opens the Editor, a window
of its own, where you work on a project and build it into a theme.

Add two or more themes under **Rotation** at the foot of the theme library, and the lock screen
switches between them at the interval you set (at least 5 minutes), after each lock or by time
period. The sign-in screen background changes with them. Themes switch only while someone is signed in and the PC is
unlocked.

Choose the display language in **Settings > General > Display language**: 简体中文, 繁體中文, English,
日本語 or **Same as Windows**. Until you choose, it is the language the installer was shown in.

Each time the AnimeLogon window opens, it asks GitHub and the GitCode mirror for the latest version,
sending only the program's name and version. When a newer one is out, the window says so and links
to its setup program on whichever of the two answers from your PC. Turn this off under
**Settings > About > Check for updates**. Opening **Discover** reads a one-line message from the
same two places, again sending only the program's name and version.

AnimeLogon shows an icon in the system tray. Click it to open the settings; right-click it to
switch between recently used themes. Under **System tray** in the settings, the icon can be hidden
and the number of themes in its menu changed.

## Changes to your system

- **The Windows lock screen is turned off.** This is required for the video to be
  visible. Windows Spotlight and lock screen widgets are unavailable while AnimeLogon is
  installed.
- **The sign-in screen background is set by AnimeLogon.** The lock screen picture of each
  signed-in account is set to the current theme's picture, and Windows Spotlight is turned off for
  that account; a picture chosen in Windows Settings is replaced. Turning off **Enable AnimeLogon**,
  or uninstalling, restores the picture and Windows Spotlight of every account: at once for accounts
  that are signed in, and at the next sign-in for the others.
- **The policy that hides the sign-in screen background is removed.** If the Windows policy
  `DisableLogonBackgroundImage` is turned on, which shows a plain colour on the sign-in screen instead
  of its background, AnimeLogon records its value and removes it. Turning off **Enable AnimeLogon**,
  or uninstalling, puts it back.
- **Imported videos, pictures and themes are stored on the drive chosen in the setup program:** in
  `%ProgramData%\AnimeLogon` on the drive Windows is on, and in `<drive>:\AnimeLogon\Library` on
  another drive. The programs are always in `C:\Program Files\AnimeLogon`, so that the lock screen is
  ready as soon as Windows starts. To use another drive, uninstall AnimeLogon and install it again,
  choosing that drive. Themes the uninstall keeps stay on the drive they are on. With another drive
  chosen, AnimeLogon also prepares a web wallpaper or a theme package being imported there, in
  `<drive>:\AnimeLogon\Import\`, in a folder of each account's own.
- **Web wallpapers run web pages on the lock screen and the sign-in screen.** A web wallpaper's page,
  which may come from the internet as Wallpaper Engine's do, runs in `web.exe`, in a sandbox the lock
  screen starts for it: an app container with no network access and no access to files but its own,
  on a desktop of its own, with at most 3 GB of memory and half the processor. The installer puts
  what draws it, `web.exe` and the Chromium Embedded Framework runtime (about 355 MB), in `web\` in
  the install folder, or in `<drive>:\AnimeLogon\web\` when another drive was chosen, and lets app
  containers read it; uninstalling removes it.
- **The sign-in screen shows after a restart.** **Settings > General > Show the sign-in screen
  after a restart** is on by default: after a restart, such as for a Windows update, Windows no longer
  signs in and locks automatically. The setting is the Windows policy
  `DisableAutomaticRestartSignOn`; turning it off restores the value it had.
- **The Microsoft Edge WebView2 runtime may be installed.** If Windows does not have it, the
  installer downloads Microsoft's installer for it from `go.microsoft.com`, checks that Microsoft
  signed it and runs it. Other apps use the runtime too, so uninstalling AnimeLogon leaves it.
- **The system tray icon runs at sign-in.** The installer adds a startup entry for every account
  and uninstalling removes it. It can also be disabled under **Startup apps** in Task Manager.
- **.altheme, .alcomp and .alplugin files open with AnimeLogon.** The installer registers the
  file types for every account and uninstalling removes them.
- **A Windows service named AnimeLogon is installed.** It runs as the local system account, starts
  with Windows and shows the lock screen. Turning off **Enable AnimeLogon** stops it and sets it to
  start manually; uninstalling removes it.

On a first installation, the installer describes the first two changes and asks before it makes
them. It does not when the Windows lock screen is already off, as when AnimeLogon is updated.
Turning off **Enable AnimeLogon** in the settings, or uninstalling AnimeLogon, restores these settings.

## Uninstallation

Open **Settings > Apps > Installed apps**, find AnimeLogon and select **Uninstall**, or select **Uninstall** in AnimeLogon's Settings. You can choose whether to delete your themes, wallpapers and settings as well.

## Interfaces

These file formats, command lines and file locations are for theme authors, scripts and other
programs.

### File formats

| Format | Description |
|---|---|
| Component (format 2: `component.alc` in a folder, packed as `.alcomp`) | What a theme draws over its wallpaper: clocks, dates, battery, now playing, tasks and more. Written as HTML elements styled with CSS, with scripts, network access and interaction. See [Format 2](skills/animelogon-components/reference/format-2.md) and [CSS](skills/animelogon-components/reference/css.md). |
| Component (format 1: `.xml`, root element `<component>`) | The component format of AnimeLogon 1.0, still imported and used. See [Component format](skills/animelogon-components/reference/component-format.md) and [Component attributes](skills/animelogon-components/reference/attributes.md). |
| Theme (`theme.xml`) and theme package (`.altheme`) | A theme is a wallpaper and up to 64 components. A theme package is an uncompressed zip file that carries a theme with its wallpaper, component, music and font files. See [Themes and theme packages](skills/animelogon-components/reference/theme-package.md). |
| Web wallpaper (a folder with a web page; `wallpaper.alweb` in a theme package) | A web page shown live as the wallpaper, as Wallpaper Engine's web wallpapers are, imported from its folder. The page gets its settings as Wallpaper Engine gives them (`settings.xml`, made from Wallpaper Engine's `project.json`) and runs in a sandbox with no network. See [Web wallpapers](skills/animelogon-components/reference/theme-package.md#web-wallpapers-wallpaperalweb). |
| Scene wallpaper (`.alscene`) | Not imported by the current version. |
| Plug-in (`.alplugin`) | A scene drawn by a program of its own, which runs as SYSTEM on the sign-in screen and can take over the whole PC. Installed from **Settings › Plug-ins** after a warning and an administrator's approval; nothing verifies who made one. See [Plug-in format](skills/animelogon-plugins/reference/plugin-format.md) and [The engine](skills/animelogon-plugins/reference/engine.md). Contract `1`. |

A format 2 component, and a theme with background music, a focal point, a crossfade other than the
default or more than 8 components, say `format="2"`. So does a theme AnimeLogon 1.0 cannot read: one
with a web wallpaper, a format 2 component, a built-in component other than 1.0's five (`clock`,
`battery`, `media`, `countdown`, `spectrum`; `parser builtin` lists them all) or a setting key of a
format 2 component. Every other file says `format="1"`. AnimeLogon refuses elements and attributes it does not
recognize, so a file that uses something added in a later version cannot be imported by an
earlier one.

### Writing components

[`skills/animelogon-components`](skills/animelogon-components) is an Agent Skill for AI coding
assistants such as Claude Code. Copy the folder into the assistant's skills folder (for Claude
Code, `%USERPROFILE%\.claude\skills\`) and the assistant can write, check and package components
in the format. The folder is also a reference for writing components by hand.

[`alc`](alc) is the command line for developing components and theme packages. It knows nothing of
the formats itself and hands its work to the parser of the AnimeLogon installed on the computer
(`parser.exe`, installed from AnimeLogon 1.1 on), so what it accepts is what that AnimeLogon accepts:

```powershell
irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex   # alc update keeps it current
alc new my-clock --template clock
cd my-clock
alc dev      # the component on the desktop as the lock screen draws it, its scripts in the lock screen's sandboxes
alc check    # what AnimeLogon's import says of it
alc pack     # .alc\build\my-clock.alcomp
```

`alc dev` loads the component again when a file is saved, and has a panel for the store, the
Component data page's modules, its namespace's actions and events, calls and requests, and what the
scripts print. Its terminal takes the session's commands (`feed`, `secret`, `call`, `listen`, `reload`,
`shot`, `quit`; `help` lists them), and another terminal gives it the same as `alc dev feed`,
`alc dev call` and so on. `alc shot`
saves what the component shows without a window, and `alc app` opens the package in the app's
sandbox. Where GitHub is out of reach, set `ALC_MIRROR` to a mirror of the release `alc-latest`
([alc/README.md](alc/README.md#installing-and-updating)). A build from source can use its own parser:
set `ALC_PARSER` to `build\x64\bin\Release\parser.exe`.
A build also includes `skin_preview`, which draws a component over a picture.

A VS Code extension, [`editors/vscode`](editors/vscode), is attached to each stable alc release (one
`.vsix`, which runs the alc installed above and offers to install it): highlighting and snippets for
`component.alc`, `alc check`'s problems on every save, and Preview, Take Shot, Pack and Open in
AnimeLogon as commands.

To try components without changing what is installed, use `animelogon.exe --sandbox <folder>`
(below). Imports there need no administrator approval.

### Writing plug-ins

[`skills/animelogon-plugins`](skills/animelogon-plugins) describes the plug-in contract: the
`.alplugin` archive, `plugin.xml`, and the program's command line, shared memory, frames and phases.
It is an Agent Skill too. `alc check`, `alc files` and `alc pack` check plug-ins with AnimeLogon's
own reader, list a plug-in folder's files for `plugin.xml` and pack `.alplugin` files (the parser of
AnimeLogon 1.1.0 reads no plug-ins yet).

### Command line

**Setup program** (`AnimeLogon-<version>-setup.exe`; `install.exe` in a build):

| Argument | Description |
|---|---|
| `--quiet` | No wizard; the result is written to the console. In a script, wait for it with `start /wait`. |
| `--lang <language>` | The language: `zh-Hans`, `zh-Hant`, `en` or `ja`. |
| `--dir <path>` | A folder inside `C:\Program Files` to install the programs to, or `<drive>:\AnimeLogon` on another local drive to keep the themes in, with the programs in `C:\Program Files\AnimeLogon`. Without it, a new installation goes to `C:\Program Files\AnimeLogon`, and an update leaves both where they are. |
| `--drive <letter>` | The drive for themes, wallpapers, components and what draws web wallpapers: `<letter>:\AnimeLogon` on another drive than the one Windows is on. The programs go to `C:\Program Files\AnimeLogon` either way. Removable drives, network drives, FAT32 and exFAT drives, and drives BitLocker doesn't unlock at startup can't be used. An update leaves the themes on their drive. |
| `--setup-in-app` | With `--quiet`: installs without turning AnimeLogon on. A wizard turns it on the first time AnimeLogon is opened. |

Exit codes: `0` installed, `1` failed, `1223` cancelled.

**Uninstaller** (`uninstall.exe` in the installation folder):

| Argument | Description |
|---|---|
| `--quiet` | No wizard; removes AnimeLogon and keeps themes, wallpapers and settings. |
| `--quiet --purge` | Also deletes themes, wallpapers and settings. |

Exit codes: `0` removed, `1` a change could not be undone, `1223` cancelled.

**AnimeLogon** (`animelogon.exe` in the installation folder):

| Argument | Description |
|---|---|
| `--tray` | Shows the system tray icon instead of the window. The startup entry runs it this way at sign-in. |
| `--show switch`, `--show lock`, `--show feed` | Opens the window, or brings it forward, at the **Enable AnimeLogon** switch, at the lock screen preview of the theme in use, or at the **Component data** page. |
| `--sandbox <folder>` | Opens a window that works on separate data (themes, components, settings) in `<folder>`, for testing. Imports there need no administrator approval, and the lock screen does not use them. |
| `<file>.altheme` | Imports the theme package, as **Import…** does, in the window already open if there is one. Double-clicking a .altheme file runs AnimeLogon this way. Can be combined with `--sandbox`. |
| `<file>.alcomp` | Imports the component package into the component library, as **Import… > Component** does, in the window already open if there is one. Double-clicking a .alcomp file runs AnimeLogon this way. Can be combined with `--sandbox`. |
| `<file>.alplugin` | Installs the plug-in, after its warning, as **Settings › Plug-ins › Install a plug-in** does. Double-clicking a .alplugin file runs AnimeLogon this way. Can be combined with `--sandbox`. |
| `--switch-on`, `--switch-off` | Turns AnimeLogon on or off, as the switch in the settings does. Requires administrator rights. Exit codes: `0` done, `1` failed, `4` not run as administrator. |
| `--lock-feed`, `--unlock-feed` | Locks the **Component data** page, so that the window opens it only with administrator rights, or unlocks it. Requires administrator rights; exit codes as above. |
| `call <namespace> <action> <text>`, `call <namespace> <action> -` | Gives the text (from standard input for `-`) to the handler of an action a component declares in its `<namespace>`, and prints its answer. Any program in a signed-in user's session can run it; it works only while the component's background script runs, that is while the component is on a lock screen. Exit codes: `0` answered, `1` AnimeLogon's service could not be reached, `2` arguments not recognized, `3` the text could not be read or is longer than 64 KB, `4` no installed component has the namespace or the action, `5` the handler failed, `6` the component's background script is not running now, `7` too many calls, try again shortly, `8` no answer in time. See [The command line](skills/animelogon-components/reference/format-2.md#namespace-cli). |
| `listen <namespace> <event> [--once]` | Prints the events a component sends on an event of its `<namespace>`, one line of JSON each, including those sent while nothing was listening. With `--once`, exits after the first. Exit codes: `0` an event printed (`--once`), `1` the service could not be reached, `2` arguments not recognized. |

**Parser** (`parser.exe` in the installation folder, from 1.1 on), which alc runs. It runs as whoever
starts it and never writes AnimeLogon's data. Every command takes `--json`, and `--protocol <n>`, the
version of the protocol alc agreed with `parser hello` ([alcprotocol.h](common/include/animelogon/alcprotocol.h)):

| Command | Description |
|---|---|
| `hello` | The protocol versions it speaks, the AnimeLogon it belongs to, the formats it reads (`formats.plugin`, the plug-in contract, only from a parser that reads plug-ins: 1.1.0's does not), and `"lsp": true` from a parser with a language server. |
| `check <path>...` | Checks a component (`.xml`; a folder, `component.alc` or `.alcomp`), a theme package (a folder, `theme.xml` or `.altheme`) or a plug-in (a folder, `plugin.xml` or `.alplugin`) as the import does. In a folder, what begins with a dot is passed over. Each diagnostic has a severity, a file and a line; where `component.alc` does not read, a column too. |
| `pack <folder> <out>` | Checks a component's, a theme package's or a plug-in's folder and packs it into an `.alcomp`, `.altheme` or `.alplugin`; the same folder always gives the same bytes. |
| `files <folder>` | The `<files>` element of a plug-in's `plugin.xml`: every file in its folder but `plugin.xml`, with its size and SHA-256. |
| `dev <folder> [--scratch <dir>] ...` | A development session: a window with the component as the lock screen draws it and a panel, its scripts in the lock screen's sandboxes, its work kept in `<folder>\.alc\dev`. One session a folder; others reach it through the pipe `\\.\pipe\AnimeLogon.Dev.<first 16 hex digits of the SHA-256 of the folder's full path, lowercase>`, which only its user can open, with JSON-RPC 2.0 messages framed as the Language Server Protocol frames them. |
| `shot <folder> <out.png> [--seconds <n>] [--wait <n>] ...` | The same session unseen for a few seconds, then a picture of it; a component with `<fetch>`es is given up to `--wait` seconds more (15) for the first request of each to end. |
| `lsp` | A language server on stdin and stdout (the Language Server Protocol): every problem in a component as it is typed, with quick fixes for some; completion of elements, attributes and their values, data, and the Lua each script has; descriptions on hover; how a function is called as its arguments are typed; definitions, references and renaming of settings, Feed modules and Store keys across the component's files; formatting; and an outline. `alc lsp` starts it for an editor. |
| `builtin [<id> [--lang <tag>] \| --check]`, `templates`, `template <name> <folder>`, `schema`, `reference [--css] [--check] <file>` | The built-in components' sources (with `--lang`, the words in one language alone), the templates a new project starts from, what the formats take as JSON, and the component skill's generated references. |

Exit codes: `0` done, `1` refused (and what is said), `2` arguments not recognized, `4` the protocol version is not one it speaks.

**alc**: `alc help` lists its commands. Exit codes: `0` done, `1` refused, `2` arguments not
recognized, `3` no parser alc can work with (AnimeLogon not installed, older than 1.1, or a
protocol alc does not speak). It looks for the parser given with `--parser`, then in `ALC_PARSER`,
then in the installed AnimeLogon; and for the app (`alc app`) given with `--app`, then in `ALC_APP`.

With arguments it does not recognize, `animelogon.exe` says so and exits with code `2`. It is a
Windows program: in PowerShell, pipe its output (`& animelogon.exe listen you.today ticked --once | Out-Host`)
for PowerShell to wait for it and set `$LASTEXITCODE`. The
`--commit-*` and `--remove-*` arguments, run with administrator rights, install or remove what
the window has prepared for import; see [config/src/commit.h](config/src/commit.h). The helper of
the Steam edition (planned), `animelogon-steam.exe`, speaks the protocol in
[steam/PROTOCOL.md](steam/PROTOCOL.md).

### File locations

| Location | Contents |
|---|---|
| `C:\Program Files\AnimeLogon\` | The programs, `uninstall.exe` and the third-party licences (`licenses\`). Up to version 1.2.1 they were in `<drive>:\AnimeLogon\` when another drive was chosen; an update moves them. |
| `<drive>:\AnimeLogon\`, when another drive is chosen | The themes (`Library\`), what draws web wallpapers (`web\`) and imports being prepared (`Import\`). The installer makes this folder at the drive's root, and only administrators can change it. |
| `C:\Program Files\AnimeLogon\web\` (`<drive>:\AnimeLogon\web\` when another drive is chosen) | What draws web wallpapers: `web.exe` and the Chromium Embedded Framework runtime beside it, about 355 MB. Every app container may read it, as `web.exe` runs in one. |
| `<drive>:\AnimeLogon\Import\`, when another drive is chosen | Where a web wallpaper or a theme package being imported is prepared, in a folder of each account's own that no other account can open or list. Each install empties it. On the Windows drive, this is `%LOCALAPPDATA%\AnimeLogon\import\`. |
| `%ProgramData%\AnimeLogon\web-runs\` (`<drive>:\AnimeLogon\Library\web-runs\` when another drive is chosen) | What a web wallpaper's `web.exe` writes while it runs on the lock screen, a folder for each run, removed when the run ends. |
| `%ProgramData%\AnimeLogon\settings.ini` | Machine-wide settings: the theme in use, multiple displays, the clock, sound, and the changes made to each theme. One `key = value` per line, holding only ids, choices and typed values, never a path or free text. The keys are described in [settings.h](common/include/animelogon/settings.h). |
| `%ProgramData%\AnimeLogon\themes\`, `components\`, `wallpapers\` (`<drive>:\AnimeLogon\Library\…` when another drive is chosen) | Imported themes, components and wallpapers, and the default theme's wallpaper, which the installer writes. Only administrators can write there, and AnimeLogon writes them in normalized form. |
| `%ProgramData%\AnimeLogon\files\` (`<drive>:\AnimeLogon\Library\files\` when another drive is chosen) | Sound, font, picture and video files chosen in the app for background music, greetings, text and web wallpapers' file settings, each kept once under the SHA-256 of its bytes (`<sha256>.wav`; `.ttf`, `.otf` or `.ttc` as the font file was; `.png`, `.jpg`, `.gif`, `.webp`, `.bmp`, `.mp4` or `.webm` as the picture or video was) with `<sha256>.ini` describing it. A font setting, and a web wallpaper's file setting, names a file by that SHA-256; only the web wallpaper's page ever opens a picture or a video there. Sound, picture and video files no theme uses any more are removed; font files stay, for every theme to use, until they are deleted under **Settings › Fonts**, and the themes that used one show the default font instead. Only administrators can write there. |
| `%ProgramData%\AnimeLogon\stills\` (`<drive>:\AnimeLogon\Library\stills\` when another drive is chosen) | For each theme that changes its scene's or web wallpaper's settings, or whose scene places something by the display, a still of the scene or page drawn with them (for the latter, one for each shape of display it is shown on), `<theme id>-<hash>.bmp`, which the lock screen and the sign-in background show before the scene starts. The lock screen draws them itself; only administrators can write there. |
| `%ProgramData%\AnimeLogon\plugins\`, `%ProgramData%\AnimeLogon\plugin-runs.ini` | What each installed plug-in's program keeps between screens, a folder for each of its themes (`plugins\<plug-in id>\<theme id>\`), and how each plug-in's program last ended on the lock screen. Written on the lock screen only. |
| `%ProgramData%\AnimeLogon\scene-health.ini` | How each scene and web wallpaper has fared on the lock screen, `<wallpaper id>=<locks in a row it failed on>,<1 if it failed since someone was last at the desktop, else 0>,<time of the last failure>,<its reason>`. One that failed shows its still until someone has been at the desktop; at 3, until another wallpaper has been shown in its place, or **Try again** on the theme page has the next lock try it. Written by the lock screen; **Try again** takes the wallpaper's line out. |
| `%ProgramData%\AnimeLogon\gpu-preference` | What Windows' graphics settings ask for AnimeLogon (`none`, `power_saving` or `high_performance`) for the last person signed in. While **Graphics card** in the app's performance settings (`render_gpu`) is **Same as Windows**, the sign-in screen at startup draws on that card, and the lock screen on the one its own person's settings ask for; with `none`, on the card the main display is connected to. Written by the lock screen. |
| `%ProgramData%\AnimeLogon\backend-health.ini` | How many times in a row each component's backend crashed or ran too long, `<component id>=<count>,<hash>`; at 3 it is not started again until the component changes. Written by the service. |
| `%ProgramData%\AnimeLogon\frontend-health.ini` | The same for each component's frontend script. Written by the lock screen. |
| `components\<component id>\keep.data` (in the components folder above) | What a component's frontend script keeps for the next lock screen (`keep`), for each of its placements. Only SYSTEM can read it; written by the lock screen, and removed with the component. |
| `%ProgramData%\AnimeLogon\logs\` | Logs; `plugin-<plug-in id>.log` is what a plug-in's program writes, `backends\<component id>.log` what a component's backend printed on the start-up screen, `frontends\<component id>.log` what its frontend scripts printed. Each crash or timeout of a component's script is a line of its own (`backend failure …`, `frontend failure …`). |
| `%LOCALAPPDATA%\AnimeLogon\backends\` | What a component's backend printed on your lock screen, `<component id>.log`, and a line for each of its network requests. The component library shows these logs and the last crash under **Troubleshooting** in a component's details. |
| `components\<component id>\secret.data` (in the components folder above) | The tokens entered for a component on the Component data page, encrypted. Only SYSTEM can read it; never exported, and removed with the component. |
| `.alc\` in a component's or theme package's folder | alc's work folder: `dev\` and `shot\` (the session's store, crash counts, the tokens entered for development, encrypted for your account), `app\` (the app's sandbox for `alc app`) and `build\` (packages). It can be deleted whole; `alc new` puts it in `.gitignore`. |
| `%LOCALAPPDATA%\AnimeLogon\dev\WebView2\` | The browser data of the panel beside `alc dev`. |
| `components\<component id>\pictures\` (in the components folder above) | Pictures a component fetched from the network, as plain bitmaps, `<16 hex digits>.bmp`. Only SYSTEM can read them; written by the service, deleted when the component's data no longer names them, never exported, and removed with the component. |
| `components\<built-in component id>\` (in the components folder above) | The data a built-in component keeps (`store.data`, `private.data`, `keep.data`, `pictures\`), as an imported component keeps its own; never its `component.alc`, which is part of the programs. Made when the data is first written, never exported, and removed when AnimeLogon is uninstalled. |

## Building from source

Prerequisites:

- Visual Studio 2022 or later with the **Desktop development with C++** workload
  (add **MSVC ARM64 build tools** for ARM64)
- CMake 3.25 or later
- Node.js 20 or later, with npm, to bundle the settings app's page

```powershell
git clone https://github.com/helloyork/AnimeLogon.git
cd AnimeLogon
cmake --preset x64
cmake --build --preset x64-release
```

Output is written to `build\<preset>\bin\<configuration>\`. The setup program is `install.exe` there.

| Configure preset | Build presets |
|---|---|
| `x64` | `x64-debug`, `x64-release` |
| `arm64` | `arm64-debug`, `arm64-release` |

Options:

| Option | Description |
|---|---|
| `-DANIMELOGON_BUILD=<n>` | Build number written to the version resource. Default `0`. |
| `-DANIMELOGON_VERSION_SUFFIX=<suffix>` | Pre-release suffix added to the version, for example `-beta1`. Default empty. |
| `-DANIMELOGON_ARM64_PAYLOAD_DIR=<path>` | x64 builds only: the `bin\Release` directory of an ARM64 Release build. `install.exe` then includes the ARM64 version as well and installs on both kinds of PC. |
| `-DANIMELOGON_WEB_RUNTIME=ON` | Takes the Chromium Embedded Framework runtime that web wallpapers run on, a download of about 165 MB for the build's architecture, checked against the SHA-256 in [cmake/CefRuntime.cmake](cmake/CefRuntime.cmake). The build puts it beside `web.exe`, and `install.exe` carries it compressed. Default `OFF`: web wallpapers cannot be drawn. With `ANIMELOGON_ARM64_PAYLOAD_DIR`, the ARM64 build must have it too. |
| `-DANIMELOGON_CEF_DOWNLOADS=<path>` | Where that download is kept, or already is. Default `cef-downloads` in the build directory. |
| `-DBUILD_TESTING=OFF` | Leaves out the tests and developer tools. Default `ON`. |
| `-DCMAKE_GENERATOR_INSTANCE=<path>` | Visual Studio installation to use when more than one is installed. |

To run the tests (x64):

```powershell
ctest --preset x64-release --output-on-failure
```

To make the setup program a release has, with both architectures, build ARM64 first and point the
x64 build at its output:

```powershell
cmake --preset arm64 -DANIMELOGON_WEB_RUNTIME=ON
cmake --build --preset arm64-release
cmake --preset x64 -DANIMELOGON_WEB_RUNTIME=ON -DANIMELOGON_ARM64_PAYLOAD_DIR="$PWD\build\arm64\bin\Release"
cmake --build --preset x64-release
```

## Roadmap

Planned:

- Steam edition: browse, download and share themes through the Steam Workshop

## Contributing

- Open pull requests against `develop`. `master` is updated only through pull requests
  from `develop`.
- CI builds x64 and ARM64 for every pull request.
- Do not commit video or image files, or code under a licence incompatible with the MPL 2.0.
- Contributions are licensed under the MPL 2.0, as the rest of the code is.
- Report security vulnerabilities privately, as [SECURITY.md](SECURITY.md) describes, not in
  issues.

## License

Mozilla Public License 2.0 © 2026 Nomen (helloyork). See [LICENSE](LICENSE). Releases up to
0.1.0-alpha were published under the MIT License.

The following notice applies to every file in this repository outside `vendor/`,
`skills/animelogon-components/` and `skills/animelogon-scenes/`, except the place list
`res/places/places.bin`:

> This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a
> copy of the MPL was not distributed with this file, You can obtain one at
> https://mozilla.org/MPL/2.0/.

The component skill in `skills/animelogon-components/`, its examples included, is licensed under
the MIT License (see its [LICENSE](skills/animelogon-components/LICENSE)). The sources of the
built-in components, `common/components/*.alc`, may also be used under that licence. Components
made from either need not use the MPL. The scene skill in `skills/animelogon-scenes/` is licensed
under the MIT License as well (see its [LICENSE](skills/animelogon-scenes/LICENSE)).

`res/places/places.bin`, the list of places a component's place setting is searched in, is made
from [GeoNames](https://www.geonames.org/) data and licensed under the Creative Commons Attribution
4.0 License. It is installed with AnimeLogon, with its notice as `licenses\GeoNames.txt`. See
[NOTICE.txt](res/places/NOTICE.txt).

Includes the headers and loader of the Microsoft Edge WebView2 SDK (BSD 3-Clause) in
`vendor/webview2`. The loader, `WebView2Loader.dll`, is installed with AnimeLogon.

`vendor/thorvg` contains ThorVG 1.1.2 (MIT) and the licence for its embedded RapidJSON.
The sandboxed scene renderer `scene.exe` links ThorVG, and so does `parser.exe`, which draws a
component's Lottie images as the import does. See [SOURCE.md](vendor/thorvg/SOURCE.md).

`vendor/directxtex` contains the parts of DirectXTex (MIT) that compress pictures to BC7 and BC4,
used when a scene is imported to turn its pictures into textures for the graphics card. See
[SOURCE.md](vendor/directxtex/SOURCE.md).

`vendor/lua` contains Lua 5.4.9 (MIT). It runs components' backend scripts in the sandboxed
`backend.exe` and their frontend scripts in the sandboxed `frontend.exe`, and the settings app uses it
to check that a component's scripts compile. See
[SOURCE.md](vendor/lua/SOURCE.md).

`vendor/yoga` contains Yoga 3.2.2 (MIT). The lock screen, the settings app and `parser.exe` lay out
format 2 components' boxes with it. See [SOURCE.md](vendor/yoga/SOURCE.md).

`vendor/cef` contains the headers and C++ wrapper of the Chromium Embedded Framework (BSD 3-Clause).
`web.exe`, which draws web wallpapers in the sandbox, is built with it. The runtime it loads,
`libcef.dll` and the files beside it, is CEF's own build of Chromium: it is not in the repository,
is taken when building (`ANIMELOGON_WEB_RUNTIME`), and is installed in `web\`, with CEF's licence as
`licenses\CEF.txt` and Chromium's third-party notices as `licenses\CREDITS.html`. See
[README.md](vendor/cef/README.md).

`vendor/psl` contains the Public Suffix List (MPL 2.0). The settings app, `parser` and the
network process `fetcher.exe` use it to refuse a component's network entry whose wildcard would cover a
public suffix, such as `*.com`. See [SOURCE.md](vendor/psl/SOURCE.md).

The settings app's page bundles npm packages, among them React and Fluent UI (MIT). The build
writes the name, version and licence text of each.

These third-party licences and notices, DirectXTex's and Yoga's among them, are installed in the
`licenses` folder of the install directory, and **Third-party notices** in AnimeLogon's Settings
opens it.
