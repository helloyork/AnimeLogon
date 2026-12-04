# AnimeLogon Components

Write components for [AnimeLogon](https://github.com/helloyork/AnimeLogon), the Windows lock screen
with video wallpapers and components, in Visual Studio Code.

## First, install alc

The extension runs **alc**, AnimeLogon's command line for component authors, and alc hands every
check, picture and package to the parser of the AnimeLogon installed on the computer. You need:

- Windows, and **AnimeLogon 1.1 or later** installed.
- **alc**, installed for your account (no administrator approval) by running this in PowerShell:

  ```powershell
  irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex
  ```

  It puts `alc.exe` in `%LOCALAPPDATA%\Programs\alc` and adds that folder to your `PATH`. The
  command **AnimeLogon: Install alc** runs the same line in a terminal, and the extension offers it
  when it finds no alc. alc keeps itself up to date with `alc update` (**AnimeLogon: Update alc**).

The extension starts using alc as soon as it is installed: no reload is needed.

## What it does

- **The language of `component.alc`.** Highlighting for the markup, `{expressions}` and
  `{#if}`/`{#each}`/`{#key}` blocks, directives such as `style:color={…}` and `on:click={…}`, the
  CSS in `<style>` and the Lua in `<script>`; snippets for the declarations and blocks; folding by
  element and block. Every `.alc` file is this language.
- **Problems on save.** Each time a file of a component (a folder with `component.alc`) or of a
  theme package (a folder with `theme.xml`) is opened or saved, the extension runs `alc check` and
  shows what it reports in the Problems panel, on the file and line it names. The check is the one
  AnimeLogon's own import makes, so what it accepts is what that AnimeLogon accepts. The readers
  stop at the first error and know its line, not its column: a whole line is marked, and one error
  at a time.
- **The status bar** shows the AnimeLogon alc works with, or what is missing. Select it for Info,
  or, when alc is missing, to install it.

## Commands

In the Command Palette under `AnimeLogon:`, and in the editor's title and the Explorer's menu for
`component.alc`:

| Command | What it does |
|---|---|
| Preview | Runs `alc dev` in a terminal: the component on the desktop as the lock screen draws it, with its scripts, loaded again on every save. The terminal takes the session's commands (`feed`, `secret`, `call`, `listen`, `reload`, `shot`; `help` lists them); `quit` or Ctrl+C ends it. |
| Take Shot | Runs `alc shot` and opens the picture (`.alc\build\shot.png`). |
| Pack | Runs `alc pack` and says where the `.alcomp` or `.altheme` is (`.alc\build\`). |
| Open in AnimeLogon | Runs `alc app`: the package opened in the AnimeLogon app's sandbox, as a person would import it, without touching the themes in use. |
| Check | Checks the project now. |
| Info | Shows what `alc info` finds: alc, AnimeLogon, its parser, the project. |
| Install alc | Runs alc's install script in a PowerShell terminal (from the mirror, when one is set). |
| Update alc | Runs `alc update` in a terminal (from the mirror, when one is set). |

## Settings

These are user settings: a workspace cannot set them.

| Setting | Default | What it does |
|---|---|---|
| `animelogon.alcPath` | empty | The `alc.exe` to run. When empty: `%LOCALAPPDATA%\Programs\alc\alc.exe`, then `alc.exe` on the `PATH`. |
| `animelogon.alcMirror` | empty | A mirror of alc's downloads: an `https://` base URL under which the files of the release `alc-latest` are found by the same names (`install.ps1`, `alc-x64.exe`, `alc-arm64.exe`, `SHA256SUMS.txt`). Install alc and Update alc then download from it alone, and every alc the extension runs gets it as `ALC_MIRROR`. When empty, alc comes from GitHub, its only official source. |
| `animelogon.checkOnSave` | `true` | Run `alc check` when a project's file is opened or saved. |

To check against a build of AnimeLogon instead of the installed one, set the environment variable
`ALC_PARSER` to that build's `parser.exe` before starting VS Code.

## Where to start

`alc new my-component` in a terminal makes a component to start from; open its folder. The format
is described in the AnimeLogon repository's component skill:
[format 2](https://github.com/helloyork/AnimeLogon/blob/master/skills/animelogon-components/reference/format-2.md),
[CSS](https://github.com/helloyork/AnimeLogon/blob/master/skills/animelogon-components/reference/css.md)
and [theme packages](https://github.com/helloyork/AnimeLogon/blob/master/skills/animelogon-components/reference/theme-package.md).

## Developing the extension

The extension is in the AnimeLogon repository, `editors/vscode`. It has no runtime dependencies.

```
npm ci
npm test                          compiles, then runs the unit tests with node --test
npx vsce package --no-dependencies
```

`vsce package` first runs `scripts/prepare-package.mjs`, which copies the repository's `LICENSE`
and takes `icon.png` from `res/animelogon.ico`, then compiles. `src/test/integration` is a smoke
test that runs inside VS Code (`--extensionTestsPath`); the comment at its top says how to start it.

## Licence

[MPL 2.0](https://github.com/helloyork/AnimeLogon/blob/master/LICENSE).
