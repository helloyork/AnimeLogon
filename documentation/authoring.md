# Development of components, themes and plug-ins

[中文](authoring.zh-CN.md) · [Documentation](README.md)

## File formats

| Format | Description | Reference |
|---|---|---|
| Component, format 2: folder with `component.alc`, packed as `.alcomp` | Content drawn over the wallpaper. HTML-like markup with a subset of CSS, rendered natively. Supports Lua scripts, network access and interaction. | [Format 2](../skills/animelogon-components/reference/format-2.md), [CSS](../skills/animelogon-components/reference/css.md) |
| Component, format 1: `.xml` | Component format of AnimeLogon 1.0, still supported. | [Format 1](../skills/animelogon-components/reference/component-format.md), [attributes](../skills/animelogon-components/reference/attributes.md) |
| Theme: `theme.xml`, packed as `.altheme` | A wallpaper and up to 64 components. The package is an uncompressed zip file with the wallpaper, component, music and font files of the theme. | [Themes and theme packages](../skills/animelogon-components/reference/theme-package.md) |
| Web wallpaper: folder with a web page, `wallpaper.alweb` in a theme package | A web page displayed as the wallpaper. Receives its settings as in Wallpaper Engine (`settings.xml`, generated from `project.json`). Runs in a sandbox without network access. | [Web wallpapers](../skills/animelogon-components/reference/theme-package.md#web-wallpapers-wallpaperalweb) |
| Scene wallpaper: `.alscene` | An animated wallpaper described in XML. Cannot be imported in the current version. | [Scene format](../skills/animelogon-scenes/reference/scene-format.md) |
| Plug-in: `.alplugin` | A lock screen drawn by a program of its own. Contract version `1`. | [Plug-in format](../skills/animelogon-plugins/reference/plugin-format.md), [engine](../skills/animelogon-plugins/reference/engine.md) |

### Component format 2 and web technologies

The syntax of format 2 resembles HTML and CSS, but components are not web pages. AnimeLogon parses
`component.alc` itself and draws it with Direct2D. There is no browser engine, DOM or JavaScript; scripts are
written in Lua. Only the elements and CSS properties listed in the references are supported. Anything else is
rejected on import.

Web wallpapers are web pages and run in the Chromium Embedded Framework.

### Format version of a theme

`theme.xml` declares the lowest version that covers its content:

| `format` | Content |
|---|---|
| `3` | Layers |
| `2` | Background music, a greeting, a source credit, a focal point, a crossfade other than the default, more than 8 components, a web wallpaper, a format 2 component, a built-in component other than `clock`, `battery`, `media`, `countdown` and `spectrum`, or a setting that AnimeLogon 1.0 does not support |
| `1` | Everything else. Readable by AnimeLogon 1.0. |

AnimeLogon rejects unrecognized elements and attributes. A file that uses features of a later version
cannot be imported in an earlier version.

## alc

[`alc`](../alc) is the command-line tool for developing components, theme packages and plug-ins. It
requires AnimeLogon 1.1 or later (1.2 or later for plug-ins) and uses the parser of the installed version
(`parser.exe`), so its results match those of the import.

```powershell
irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex
alc new my-clock --template clock
cd my-clock
alc dev
```

| Command | Description |
|---|---|
| `alc new` | Creates a project from a template. `alc templates` lists the templates. |
| `alc dev` | Displays the component on the desktop as on the lock screen, with its scripts in the same sandboxes, and reloads it when a file is saved. A panel shows the store, component data, namespace calls, requests and script output. |
| `alc check` | Validates the project by the rules of the import. |
| `alc shot` | Saves an image of the component without opening a window. |
| `alc app` | Opens the package in a sandbox of the AnimeLogon app. |
| `alc pack` | Creates the package in `.alc\build\`. |
| `alc files` | Generates the `<files>` element of `plugin.xml`. |
| `alc update` | Updates alc. |

`alc dev` accepts session commands in its terminal (`feed`, `secret`, `call`, `listen`, `reload`, `shot`,
`quit`; `help` lists them), or from another terminal as `alc dev <command>`.

If GitHub is not accessible, set `ALC_MIRROR` to a mirror of the `alc-latest` release. See
[Installing and updating](../alc/README.md#installing-and-updating).

To use the parser of a source build, set `ALC_PARSER` to `build\x64\bin\Release\parser.exe`. Source builds
also include `skin_preview`, which renders a component over an image.

## VS Code extension

The [extension](../editors/vscode) is attached to each stable alc release as a `.vsix` file. It provides
syntax highlighting and snippets for `component.alc`, diagnostics on save, and commands for preview,
screenshots, packaging and opening the package in AnimeLogon. It requires alc.

## Agent skills

The folders in [`skills`](../skills) are Agent Skills for AI coding assistants such as Claude Code, and
also serve as references for manual development. To install one, copy its folder into the skills folder of
the assistant (`%USERPROFILE%\.claude\skills\` for Claude Code).

| Skill | Contents |
|---|---|
| [`animelogon-components`](../skills/animelogon-components) | Components, themes and web wallpapers |
| [`animelogon-plugins`](../skills/animelogon-plugins) | The plug-in contract: `.alplugin`, `plugin.xml`, and the command line, shared memory, frames and phases of the engine |
| [`animelogon-scenes`](../skills/animelogon-scenes) | Scene wallpapers |

## Testing in a sandbox

`animelogon.exe --sandbox <folder>` opens a window with separate themes, components and settings. Imports
in a sandbox do not require administrator approval and do not affect the lock screen.

## Plug-in security

The program of a plug-in runs as SYSTEM on the sign-in screen and has full control of the computer.
Plug-ins are installed under **Settings > Plug-ins** after a warning and administrator approval.
AnimeLogon does not verify the author of a plug-in.
