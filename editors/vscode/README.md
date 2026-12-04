# AnimeLogon Components

Write components for [AnimeLogon](https://github.com/helloyork/AnimeLogon), the Windows lock screen
with video wallpapers and components, in Visual Studio Code.

- **The language of `component.alc`.** Highlighting for the markup, `{expressions}` and
  `{#if}`/`{#each}`/`{#key}` blocks, directives such as `style:color={…}` and `on:click={…}`, the
  CSS in `<style>` and the Lua in `<script>`; snippets for the declarations and blocks; folding by
  element and block. Every `.alc` file is this language.
- **Problems on save.** Each time a file of a component (a folder with `component.alc`) or of a
  theme package (a folder with `theme.xml`) is opened or saved, the extension runs `alc check` and
  shows what it reports in the Problems panel, on the file and line it names. The check is the one
  AnimeLogon's own import makes, by the parser of the AnimeLogon installed on the computer, so what
  it accepts is what that AnimeLogon accepts. The readers stop at the first error and know its line,
  not its column: a whole line is marked, and one error at a time.
- **Commands** (Command Palette, `AnimeLogon:`; the editor's title and the Explorer's menu for
  `component.alc`):
  - **Preview** runs `alc dev` in a terminal: the component on the desktop as the lock screen
    draws it, with its scripts, loaded again on every save. Ctrl+C in the terminal ends it.
  - **Take Shot** runs `alc shot` and opens the picture (`.alc\build\shot.png`).
  - **Pack** runs `alc pack` and says where the `.alcomp` or `.altheme` is (`.alc\build\`).
  - **Open in AnimeLogon** runs `alc app`: the package opened in the AnimeLogon app's sandbox, as a
    person would import it, without touching the themes in use.
  - **Check** checks the project now; **Doctor** shows what `alc doctor` finds.
- **The status bar** shows the AnimeLogon alc works with, or what is missing. Select it for
  Doctor.

## What it needs

- Windows, and **AnimeLogon 1.1 or later** installed: alc hands every check, picture and package to
  its parser. Without it the status bar says so and nothing is checked.
- **alc**, which comes with the extension. To use another one, set `animelogon.alcPath` in your user
  settings; otherwise the extension uses the project's own (`node_modules\.bin\alc.cmd`, from
  `npm i -D @animelogon/alc`, in a trusted workspace), then the one that came with it, then `alc`
  on the `PATH`.
- To check against a build of AnimeLogon instead of the installed one, set the environment variable
  `ALC_PARSER` to that build's `parser.exe` before starting VS Code.

## Settings

| Setting | Default | What it does |
|---|---|---|
| `animelogon.alcPath` | empty | The `alc` to run (`alc.exe` or an npm `alc.cmd`); user settings only. |
| `animelogon.checkOnSave` | `true` | Run `alc check` when a project's file is opened or saved. |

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
npm test                 compiles, then runs the unit tests with node --test
npx vsce package --no-dependencies --target win32-x64
```

`src/test/integration` is a smoke test that runs inside VS Code (`--extensionTestsPath`); the
comment at its top says how to start it.

A release's VSIX carries `bin\alc.exe`: the alc workflow (`.github/workflows/alc.yml`) builds one
VSIX for x64 and one for ARM64 with each stable alc release, and attaches them to it.

## Licence

[MPL 2.0](https://github.com/helloyork/AnimeLogon/blob/master/LICENSE).
