<img src="res/readme/banner.png" alt="AnimeLogon">

# AnimeLogon: Lock Screen Engine

[![Release](https://img.shields.io/github/v/release/helloyork/AnimeLogon)](https://github.com/helloyork/AnimeLogon/releases/latest)
[![Build](https://github.com/helloyork/AnimeLogon/actions/workflows/build.yml/badge.svg?branch=develop)](https://github.com/helloyork/AnimeLogon/actions/workflows/build.yml)
[![License: MPL 2.0 with Commons Clause](https://img.shields.io/badge/License-MPL_2.0_with_Commons_Clause-blue.svg)](LICENSE)

[简体中文](README.zh-CN.md) · [Download](https://github.com/helloyork/AnimeLogon/releases/latest) · [Website](https://animelogon.com/en) · [Documentation](https://animelogon.com/en/docs/guide) · [Changelog](CHANGELOG.md)

AnimeLogon is a lock screen engine for Windows 10 and Windows 11: a customizable replacement for the
system lock screen. It supports video, picture, web page and animated scene wallpapers, with clocks,
calendars, media controls, audio spectrums and other components placed over them.

<a href="https://www.bilibili.com/video/BV1awSYzREDr"><img src="https://i1.hdslb.com/bfs/archive/58a461c2a1021bae4766f49adb0ecb557c6e13cd.jpg@1280w_720h.jpg" alt="Watch the AnimeLogon video on Bilibili (in Chinese)" referrerpolicy="no-referrer"></a><br>
<sub>Wallpaper on the cover: <a href="https://steamcommunity.com/sharedfiles/filedetails/?id=3752019942">洛茜-Rossi 窗畔书香</a> by white, Wallpaper Engine Workshop</sub>

## Features

- **Wallpapers:** videos, pictures, web pages and animated scenes, including Wallpaper Engine video and
  web wallpapers
- **Components:** over 40 built in; custom components are written in ALC (HTML/CSS-like syntax)
- **Themes:** a wallpaper and up to 64 components, exported as a single `.altheme` file
- **Theme rotation:** at an interval, at each lock or by time period
- **Editor:** creates animated themes with layers, cut-outs, effects, bones and keyframes; imports
  Photoshop files
- **Sign-in screen:** background matched to the current theme
- **Multiple displays:** duplicated, spanned or configured separately
- **Plug-ins:** full lock screens drawn by external programs
- **Languages:** English, 简体中文, 繁體中文, 日本語

## Requirements

- Windows 10 or Windows 11 on x64; Windows 11 on ARM64
- Microsoft Edge WebView2 runtime, installed by the setup program if missing
- Administrator rights for installation

Windows N and KN editions are not supported.

## Installation

1. Download `AnimeLogon-<version>-setup.exe` from
   [Releases](https://github.com/helloyork/AnimeLogon/releases/latest) or the
   [GitCode mirror](https://gitcode.com/nominaawa/AnimeLogon/releases). One setup program covers x64
   and ARM64.
2. Run the setup program and follow the wizard.

To update, run the setup program of the new version. Themes and settings are kept.

> The setup program and AnimeLogon's programs are code-signed. Windows may still show "Windows
> protected your PC" for a release that few people have downloaded yet; select
> **More info > Run anyway**.

## Usage

1. Open AnimeLogon from the Start menu.
2. Select **Import… > Theme** and choose a wallpaper. The imported theme is applied immediately.
3. Press <kbd>Win</kbd>+<kbd>L</kbd> to show the lock screen. Any key or a click opens the Windows
   sign-in screen.

See the [user guide](https://animelogon.com/en/docs/guide) for components, rotation and settings, and the
[Editor tutorials](https://animelogon.com/en/docs/create/editor#tutorials) for making animated themes.

## Changes to Windows

While enabled, AnimeLogon:

- turns off the Windows lock screen, including Windows Spotlight and lock screen widgets;
- sets the lock screen picture of signed-in accounts, which the sign-in screen uses as its background;
- turns off Windows automatic restart sign-on (ARSO);
- runs a Windows service under the local system account.

Turning off **Settings > Enable AnimeLogon** or uninstalling AnimeLogon restores these settings. See
[Changes to Windows](documentation/system-changes.md) for the full list.

## Uninstallation

In Windows, open **Settings > Apps > Installed apps**, find AnimeLogon and select **Uninstall**. Themes,
wallpapers and settings are kept by default.

## Documentation

Guides for users and creators are on [animelogon.com](https://animelogon.com/en/docs/guide). The documents in this
repository:

| Document | Contents |
|---|---|
| [Using AnimeLogon](documentation/usage.md) | Themes, components, rotation, system tray, updates |
| [Changes to Windows](documentation/system-changes.md) | System changes and their restoration |
| [Development of components and themes](documentation/authoring.md) | File formats, `alc`, VS Code extension, agent skills |
| [Command line](documentation/command-line.md) | Arguments and exit codes |
| [File locations](documentation/file-locations.md) | Programs, themes, settings, logs |
| [Building from source](documentation/building.md) | Prerequisites, options, tests, setup program |
| [Licenses](documentation/licenses.md) | Code, skills, data, third-party software |

## Building from source

Requires Visual Studio 2022, CMake 3.25 and Node.js 20, or later versions.

```powershell
git clone https://github.com/helloyork/AnimeLogon.git
cd AnimeLogon
cmake --preset x64
cmake --build --preset x64-release
```

See [Building from source](documentation/building.md) for ARM64, build options and tests.

## Roadmap

- Steam edition with Steam Workshop support

## Contributing

- Submit bug reports and feature requests to [Issues](https://github.com/helloyork/AnimeLogon/issues).
  Report security vulnerabilities privately as described in [SECURITY.md](SECURITY.md).
- Open pull requests against `develop`.
- Do not commit video or image files, or code under a license incompatible with that of AnimeLogon.
- Contributions are licensed under the license of AnimeLogon. By submitting one, you also grant Nomen
  (helloyork) a perpetual, worldwide, non-exclusive, royalty-free, irrevocable right to use, modify,
  sublicense and distribute it under any terms, including in paid editions.

## License

> On December 18, 2026 ([0b8a1b8](https://github.com/helloyork/AnimeLogon/commit/0b8a1b858b00f94c0f6a0ea8edc541865e76f40e)), we changed the license as follows: MPL 2.0 -> MPL 2.0 + Commons Clause. Versions up to 1.3.x are not affected.

Mozilla Public License 2.0 with the Commons Clause © 2026 Nomen (helloyork). See [LICENSE](LICENSE).

AnimeLogon may be used, modified and redistributed free of charge, including within companies. Selling
it, or a product or service whose value derives entirely or substantially from it, is not permitted.

The following notice applies to every file in this repository outside `vendor/`,
`skills/animelogon-components/`, `skills/animelogon-scenes/` and
`res/examples/`, except the place list `res/places/places.bin` and the logo files `res/animelogon.ico`,
`res/animelogon.svg` and `res/readme/banner.png`:

> This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a
> copy of the MPL was not distributed with this file, You can obtain one at
> https://mozilla.org/MPL/2.0/.
>
> This Source Code Form is "Incompatible With Secondary Licenses", as defined by the Mozilla Public
> License, v. 2.0.
>
> The "Commons Clause" License Condition v1.0 in [LICENSE](LICENSE) also applies.

The AnimeLogon name, its Chinese name 锁屏引擎 and the logo are reserved. See
[Name and logo](documentation/licenses.md#name-and-logo) for the permitted uses.

See [Licenses](documentation/licenses.md) for the excluded files and third-party software.
