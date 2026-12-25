# File locations

[中文](file-locations.zh-CN.md) · [Documentation](README.md)

`<library>` is the folder for imported content, on the drive selected in the setup program:

- the Windows drive: `%ProgramData%\AnimeLogon\`
- another drive: `<drive>:\AnimeLogon\Library\`

Folders under `%ProgramData%\AnimeLogon\` and `<drive>:\AnimeLogon\` are writable only by administrators
and the system, except as noted.

## Programs

| Location | Contents |
|---|---|
| `C:\Program Files\AnimeLogon\` | Programs, `uninstall.exe`, third-party licenses (`licenses\`) and the examples of the Editor (`examples\`). Up to version 1.2.1, `<drive>:\AnimeLogon\` if another drive was selected; updates move the programs. |
| `C:\Program Files\AnimeLogon\web\`, or `<drive>:\AnimeLogon\web\` | Web wallpaper runtime: `web.exe` and the Chromium Embedded Framework, about 355 MB. Readable by all app containers, as `web.exe` runs in one. |
| `C:\Program Files\AnimeLogon\video\` | HDR video decoder: `video.exe` and the FFmpeg libraries it loads, about 3 MB. Readable by all app containers, as `video.exe` runs in one. |

## Settings

| Location | Contents |
|---|---|
| `%ProgramData%\AnimeLogon\settings.ini` | Settings for the computer: the current theme, multiple displays, the clock, sound and the changes made to each theme. One `key = value` per line, limited to ids, choices and typed values. Keys are documented in [settings.h](../common/include/animelogon/settings.h). |

## Library

| Location | Contents |
|---|---|
| `<library>\themes\`, `components\`, `wallpapers\` | Imported themes, components and wallpapers in normalized form, and the wallpaper of the default theme. |
| `<library>\files\` | Sound, font, picture and video files selected for background music, greetings, text and web wallpaper settings, and the shapes of theme layers. Each file is stored once as `<sha256>.<extension>`, with `<sha256>.ini` describing it. Unused sound, picture and video files are removed automatically. Font files are kept until deleted under **Settings > Fonts**; themes then use the default font. |
| `<library>\stills\` | Still images shown before a scene or web wallpaper starts, `<theme id>-<hash>.bmp`. Created for themes with changed scene or web wallpaper settings and for scenes positioned by the display, one for each display aspect ratio in the latter case. Themes whose scene follows the time of day, the date or the battery have one more for each display aspect ratio, which is redrawn as the scene changes. |
| `<library>\web-runs\` | Files written by `web.exe` on the lock screen, one folder for each run, removed when the run ends. |

### Component data

In `<library>\components\<component id>\`. Built-in components store their data in the same way, without
`component.alc`. The data is readable only by SYSTEM, is never exported and is removed with the component, or
with AnimeLogon for built-in components.

| File | Contents |
|---|---|
| `keep.data` | Data kept by the frontend script between lock screens (`keep`), separately for each placement. |
| `secret.data` | Tokens entered on the **Component data** page, encrypted. The component uses them on the lock screen of every account, so other people who use the computer can obtain them. |
| `pictures\` | Pictures retrieved from the network, stored as `<16 hex digits>.bmp`. Deleted when no longer referenced. |
| `store.data`, `private.data` | Data stored by the component. |

## Editor

| Location | Contents |
|---|---|
| `Documents\AnimeLogon\Projects\` | Projects, one folder each, unless another location was selected. Kept when AnimeLogon is uninstalled. |
| `%LOCALAPPDATA%\AnimeLogon\presets\` | Presets saved by the user. Deleted with the themes and settings if that is selected when uninstalling, at the user's next sign-in. |
| `%LOCALAPPDATA%\AnimeLogon\projects.txt` | Recently opened projects. |
| `%LOCALAPPDATA%\AnimeLogon\built.ini` | The themes in the library built from each project, the Steam Workshop items published from it, and the folder it was in at the time. Building a project again replaces only these themes. |

## State

In `%ProgramData%\AnimeLogon\`.

| File | Contents |
|---|---|
| `scene-health.ini` | Failures of scenes and web wallpapers: `<wallpaper id>=<consecutive failed locks>,<1 if failed since the last desktop session, otherwise 0>,<time of the last failure>,<reason>`. After a failure, the still image is shown until the next desktop session; after three consecutive failures, until another wallpaper has been shown or **Try again** is selected on the theme page. |
| `backend-health.ini` | Consecutive crashes and timeouts of component background scripts: `<component id>=<count>,<hash>`. After three, the script is not started until the component changes. |
| `frontend-health.ini` | The same for frontend scripts. |
| `plugins\<plug-in id>\<theme id>\` | Data kept by the program of a plug-in. |
| `plugin-runs.ini` | Result of the last run of each plug-in's program on the lock screen. |
| `gpu-preference` | The graphics card preference set for AnimeLogon in Windows for the last signed-in user: `none`, `power_saving` or `high_performance`. Applies to the sign-in screen at startup while **Settings > Performance > Graphics card** (`render_gpu`) is **Same as Windows**. The lock screen uses the preference of the user of the locked session. With `none`, the card connected to the main display is used. |

## Logs

| Location | Contents |
|---|---|
| `%ProgramData%\AnimeLogon\logs\` | Logs of AnimeLogon. |
| `logs\plugin-<plug-in id>.log` | Output of the program of a plug-in. |
| `logs\backends\<component id>.log` | Output of a background script on the sign-in screen at startup. |
| `logs\frontends\<component id>.log` | Output of a frontend script. |
| `%LOCALAPPDATA%\AnimeLogon\app.log`, `editor.log` | Logs of the settings app and the Editor. |
| `%LOCALAPPDATA%\AnimeLogon\backends\<component id>.log` | Output and network requests of a background script on the lock screen of the user. |

Crashes and timeouts of scripts are logged as `backend failure …` and `frontend failure …`. The component
library shows these logs and the last crash under **Troubleshooting** in the details of a component.

## Temporary files

| Location | Contents |
|---|---|
| `%LOCALAPPDATA%\AnimeLogon\import\`, or `<drive>:\AnimeLogon\Import\` | Imports in preparation. On another drive, used for web wallpapers and theme packages, with a folder for each account that other accounts cannot open or list. Cleared by every installation; files left by an interrupted import are removed when the settings window opens, once they are a day old. |
| `%LOCALAPPDATA%\AnimeLogon\restore-lock-screen.ps1` | Written when AnimeLogon is uninstalled, for each account whose lock screen picture is still to be restored and, if the themes and settings are deleted, for each account that still has data of AnimeLogon. Runs once, as that account, at its next sign-in, and deletes itself first. Not written for an account whose `AppData`, `AppData\Local` or `AnimeLogon` folder is a link. |

## Development

| Location | Contents |
|---|---|
| `.alc\` in a project folder | Working folder of alc: `dev\` and `shot\` (sessions, including encrypted development tokens), `app\` (sandbox of `alc app`) and `build\` (packages). Can be deleted. `alc new` adds it to `.gitignore`. |
| `%LOCALAPPDATA%\AnimeLogon\dev\WebView2\` | Browser data of the `alc dev` panel. |
