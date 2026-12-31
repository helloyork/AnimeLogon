# AnimeLogon Components

Write components and theme packages for [AnimeLogon](https://github.com/helloyork/AnimeLogon),
the Windows lock screen with video wallpapers and components, in Visual Studio Code.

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

## Projects

A project is a folder, found as alc finds it: from a file's folder upwards, the first folder holding

- `component.alc`: a **component**;
- `theme.xml` with a `<theme>` element: a **theme package**;
- `plugin.xml` with a `<plugin contract="...">` element: a **plugin**. The theme a plugin comes with,
  its `theme\` folder, is part of the plugin.

The search stops at a folder holding `.git`. A `theme.xml` or `plugin.xml` of another kind (Android's,
Eclipse's, Cordova's) is not taken for AnimeLogon's.

## What it does

- **The language of `component.alc`.** Highlighting for the markup, `{expressions}` and
  `{#if}`/`{#each}`/`{#key}` blocks, directives such as `style:color={…}` and `on:click={…}`, the
  CSS in `<style>` and the Lua in `<script>`; snippets for the declarations and blocks; folding by
  element and block. Every `.alc` file is this language.
- **The language server** of the installed AnimeLogon (`alc lsp`, from AnimeLogon 1.2 on), while
  `.alc` files are edited:
  - problems as you type, without saving, on the word or tag they are about: every one the check
    finds, in `component.alc` and the files it imports, not only the first (what a mistake leads to
    elsewhere, such as a setting whose id is refused then missing where it is read, is not shown
    twice);
  - completion of element names for where they are written (the markup, `<settings>`, `<feed>`,
    `<store>`, `<permissions>`...), every element's attributes and the values they take (the cursor
    lands between the quotes, and the values are offered next), class names from the style sheet,
    assets for `src`, the objects of runtime data and their fields after `{`, the markup's functions,
    the ids of settings, Feed modules and the store after `Settings.`, `Feed.` and `Store.`, built-in
    methods, the background script's functions after `Service.`, CSS properties and their keywords;
  - in `<script>`, completion of what that script has: the interface script's names and the
    background script's differ (`onStop`, `fetch` and `Signals` are the background's; `Battery` and
    `Settings` the interface's), Lua's own libraries, and the script's own functions and globals;
  - how a function is called while its arguments are typed: the markup's functions, the scripts'
    names, built-in methods and the functions the scripts write, the argument at the cursor marked;
  - descriptions on hover, taken from the component reference: elements, attributes, fields, methods
    (with what each needs declared), CSS properties, a script's names, and a setting's kind, label
    and default;
  - quick fixes for some problems: a method or data not declared gets its `<permissions>` entry, an
    attribute an element does not take is changed to the one a letter or two off or taken out, a bare
    `&` becomes `&amp;`, a value gets its quotes, an old name its new one, and a file without
    `<meta>` gets one;
  - Go to Definition from `Settings.<id>` (and Feed modules, the store, variables) to its declaration,
    from a function a script writes (`Service.save`) to where it is written, from a class to its rule,
    and from `src`, `preview` and `<import file>` to the file;
  - Find All References and Rename Symbol for a setting, a group, a Feed module or a Store key:
    from its id or from any place that reads it, across `component.alc`, the files it imports and
    the Lua files under `lib\`; a ready-made group is renamed in each panel's `extend` too, and a new
    id that is not one or is taken already is refused;
  - Format Document: each element's tags one step in from the element holding them, one more inside
    `{#if}`/`{#each}` blocks, its text one step in from its tags. Only the indentation at the start
    of a line changes, never inside a script, the style sheet, a comment, an attribute's value or an
    expression; a file with an element left open, or with `white-space: pre` and the like, is left
    as it is;
  - an outline: the settings tree, the declarations, the panels and the style sheet's classes.

  A theme package's and a plugin's files are checked as they are saved. While the language server
  runs, the checks on save leave the Problems panel to it and only keep the Projects view's results.
  AnimeLogon 1.1 has none: then the checks on save show problems, as below.
- **Problems on save.** Each time a file of a project is opened or saved, the extension runs
  `alc check` on the project and shows what it reports in the Problems panel, on the file and line
  it names. The check is the one AnimeLogon's own import makes, so what it accepts is what that
  AnimeLogon accepts. AnimeLogon 1.1's readers stop at the first error and know its line, not its
  column: a whole line is marked, and one error at a time. From 1.2 on the check says every error it
  finds (each still marked on its whole line). When alc cannot check (no parser, or a parser that reads
  no plugins), the problems stay as they were and one notification in the session says why.
- **The Projects view** (**AnimeLogon Projects** in the Explorer) lists every project in the
  workspace's folders, by folder when the workspace has several, with its kind and the result of
  its last check ("accepted", or its problems). Selecting one opens its `component.alc`,
  `theme.xml` or `plugin.xml`; its buttons and menu run the commands below on it. It follows
  projects made, moved and deleted. When the workspace has none left, it offers **New Project…**.
- **Menus on folders.** Right-clicking a project's folder, or its own file, in the Explorer offers
  that kind's commands.
- **The status bar** shows the project of the file in front, by its kind's icon and its name, beside
  the AnimeLogon alc works with (`clock · AnimeLogon 1.1.0`), or what is missing. Select it for
  Info, or, when alc is missing, to install it.

## Commands

In the Command Palette under `AnimeLogon:`, the Projects view, the Explorer's menu for a project's
folder or file, and the editor's title for `component.alc`:

| Command | Works on | What it does |
|---|---|---|
| Preview | components | Runs `alc dev` in a terminal: the component on the desktop as the lock screen draws it, with its scripts, loaded again on every save. The terminal takes the session's commands (`feed`, `secret`, `call`, `listen`, `reload`, `shot`; `help` lists them); `quit` or Ctrl+C ends it. |
| Take Shot | components | Runs `alc shot` and opens the picture (`.alc\build\shot.png`). |
| Check | all | Checks the project now. |
| Pack | all | Runs `alc pack` and says where the `.alcomp`, `.altheme` or `.alplugin` is (`.alc\build\`). |
| Open in AnimeLogon | components, theme packages | Runs `alc app`: the package opened in the AnimeLogon app's sandbox, as a person would import it, without touching the themes in use. |
| Update Files List | plugins | Runs `alc files` and writes the `<files>` element of `plugin.xml`: every file of the plugin with its size and SHA-256, in the file's own line endings and indentation. It replaces the element that is there or adds one as the last child of `<plugin>`; the change is left unsaved, and Undo takes it back. |
| New Project… | | Makes a component or theme package with `alc new`: pick a template (`alc templates` lists the installed AnimeLogon's), the folder it goes in and its name, then open it. Also on a folder's menu in the Explorer, and in the Explorer when no folder is open. |
| Refresh Projects | | Searches the workspace for projects again. |
| Info | | Shows what `alc info` finds: alc, AnimeLogon, its parser, the project. |
| Install alc | | Runs alc's install script in a PowerShell terminal (from the mirror, when one is set). |
| Update alc | | Runs `alc update` in a terminal (from the mirror, when one is set). |

Run from the Command Palette, a command acts on the project of the file in front; failing that, on
the workspace's only project of a kind it works on; failing that, it asks which, listing those
projects by name, kind and place.

## Settings

These are user settings: a workspace cannot set them.

| Setting | Default | What it does |
|---|---|---|
| `animelogon.alcPath` | empty | The `alc.exe` to run. When empty: `%LOCALAPPDATA%\Programs\alc\alc.exe`, then `alc.exe` on the `PATH`. |
| `animelogon.alcMirror` | empty | A mirror of alc's downloads: an `https://` base URL under which the files of the release `alc-latest` are found by the same names (`install.ps1`, `alc-x64.exe`, `alc-arm64.exe`, `SHA256SUMS.txt`). Install alc and Update alc then download from it alone, and every alc the extension runs gets it as `ALC_MIRROR`. When empty, alc comes from GitHub, its only official source. |
| `animelogon.languageServer` | `true` | Run the installed AnimeLogon's language server (`alc lsp`) where it has one. |
| `animelogon.checkOnSave` | `true` | Run `alc check` when a project's file is opened or saved. |

To check against a build of AnimeLogon instead of the installed one, set the environment variable
`ALC_PARSER` to that build's `parser.exe` before starting VS Code.

## Restricted Mode

In a workspace you have not trusted, the extension checks nothing on its own: no `alc check` when a
file is opened or saved, and no language server, so a folder from somebody else can be looked at
before anything of AnimeLogon's reads it. The grammar, snippets, folding and the Projects view work,
and so do the commands, which run only when you run them. Trusting the workspace starts the checks
and the language server.

## Where to start

**AnimeLogon: New Project…** (or `alc new my-component` in a terminal) makes a component or a theme
package to start from. The formats are described in the AnimeLogon repository's skills:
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

`src/extension.ts` only wires the parts together; the comment at its top says which file does
what. What can be tested without VS Code (finding and choosing projects, the `<files>` element,
folder names, what alc prints) is in files that do not import `vscode`, with their tests in
`src/test/unit`.

`vsce package` first runs `scripts/prepare-package.mjs`, which copies the repository's `LICENSE`
and takes `icon.png` from `res/animelogon.ico`, then compiles. `src/test/integration` is a smoke
test that runs inside VS Code (`--extensionTestsPath`); the comment at its top says how to start it.

## Licence

[MPL 2.0 with the Commons Clause](https://github.com/helloyork/AnimeLogon/blob/master/LICENSE).
