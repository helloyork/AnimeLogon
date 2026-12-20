---
name: animelogon-plugins
description: Make AnimeLogon plugins -- .alplugin archives holding a plugin.xml and a Windows program (the engine) that draws a lock-screen scene into shared textures, picks the next screen's picture, and takes the screen over when it is woken, running as SYSTEM. Use when asked to write or fix a plugin.xml, build or pack an .alplugin, implement the engine side of AnimeLogon's plugin contract (command line, shared memory, keyed-mutex frames, wake handover, prepare and preview modes), or find out why AnimeLogon refuses a plugin.
license: MIT. See LICENSE in this folder.
---

# AnimeLogon plugins

A plugin is a scene drawn by a program of its own. AnimeLogon installs it from an `.alplugin`
archive, makes a theme for it, covers the lock screen with its still picture, starts its program
(the *engine*), draws the theme's components over the engine's frames and, when the screen is woken,
hands the screen over to the engine, which may keep the password screen.

**The engine runs as SYSTEM on the sign-in screen.** It can see what is typed there, passwords
included, and do anything to the computer. Released builds of AnimeLogon -- the ones that carry a code
signature -- install and start only plugins signed by AnimeLogon's maintainer; a build you make from
the source takes any plugin, which is where a plugin of your own runs. Either way AnimeLogon warns the
person before every install and update, and installs only after they tick that they understand and
an administrator approves. Write plugins accordingly: do the least you need, read only your own
files, and never send anything typed on the password screen anywhere.

Read these as you need them:

- [reference/plugin-format.md](reference/plugin-format.md): the archive, every element and
  attribute of `plugin.xml`, settings, installing and updating, and the security model.
- [reference/engine.md](reference/engine.md): the engine's command line and modes, the shared
  memory, how frames are handed over, the lock screen's phases (cover, wake, password screen,
  leaving), prepare mode, preview mode and the values of the settings.
- [examples/plugin.xml](examples/plugin.xml): a complete manifest AnimeLogon accepts.
- [`common/include/animelogon/pluginipc.h`](../../common/include/animelogon/pluginipc.h): the
  shared structures, which an engine includes or copies field for field. It depends only on
  `windows.h`.

## Workflow

1. **Lay out the folder.** `plugin.xml` at the top, the program and every library it loads under
   `engine/` (one program for each architecture you support, `engine/x64/...` and
   `engine/arm64/...`), and the plugin's own files anywhere else: a still picture, a thumbnail, its
   assets.
2. **Write `plugin.xml`.** Start from the example. Pick the `id` at random once and keep it in every
   version. Raise `version` with each release: only a newer version updates an installed plugin.
3. **List the files.** `alc files` (in the folder, or `alc files <folder>`) prints the `<files>`
   element; paste it in. Do this again whenever a file changes.
4. **Write the engine.** Follow engine.md: open the inherited mappings and textures, give frames
   with the keyed mutexes, keep the heartbeat moving, take the screen over when woken, and leave
   with the right exit code. Draw the room prepare mode picked first.
5. **Check and pack.** `alc check` checks the manifest and every file, and stages the theme the
   plugin comes with (`theme/`) and the components it brings to the library (`components/`) as
   installing the plugin stages them; `alc pack` writes the archive
   (`.alc\build\<folder>.alplugin`, or `-o <out.alplugin>`) and checks it as AnimeLogon's installer
   does. `alc check --json` gives the same as JSON.
6. **Try it.** In a test machine or virtual machine, never on a computer you depend on: install the
   `.alplugin` from **Settings › Plug-ins**, lock, wake, sign in. The plugin's log is under
   **View log**; AnimeLogon's own is `%ProgramData%\AnimeLogon\logs\overlay.log`. The settings app's
   preview runs the engine in preview mode as the signed-in user, which is a quick first check.

`alc` is AnimeLogon's command line for authors
(`irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex`; `alc update`
keeps it current). It hands the work to the parser of the AnimeLogon installed on the computer
(`parser.exe` in its folder), which uses AnimeLogon's own reader, so what it accepts is what that
AnimeLogon accepts. The parser of AnimeLogon 1.1.0 reads no plugins: alc says so, and a newer
AnimeLogon is needed. Without alc, the parser takes the same work directly:
`parser check <folder | plugin.xml | file.alplugin>`, `parser files <folder>`,
`parser pack <folder> <out.alplugin>`. In the folder, what begins with a dot (`.alc\`, `.git\`,
`.gitignore`) is passed over and never packed.

## Common refusals

| Message | Fix |
|---|---|
| `<file> is not listed in plugin.xml's <files>` / `is not the size and SHA-256 plugin.xml lists` / `is listed in <files>, but is not in the folder` | Run `alc files` again and replace `<files>`. |
| `is made for x64, and this AnimeLogon runs as arm64` | Add an `<engine arch="arm64">`, or install on the architecture you built. |
| `is made for contract N` | Build for contract 1. |
| `version ... is older than the installed ...` | Raise `version`. The same version is left as it is. |
| `it lists a file named still.bmp` | `still.bmp` and `wallpaper.ini` at the top are AnimeLogon's; rename yours. |
| An archive error (compression, folder entries, names) | Repack with `alc pack`, which writes stored entries only. |
| `theme/theme.xml: installing the plugin would leave out the theme it comes with` | The reason follows. A component package without `manifest.json` was not packed by `alc pack`: pack the component's folder with it. Otherwise mend `theme/theme.xml` or the component it names. The plugin would install, but with a theme of the clock alone. |
| `components/: installing the plugin would leave out the components it brings to the component library` | The reason follows, with the file. Only `components/<name>.alcomp` packed by `alc pack` goes under `components/`. The plugin would install, but without them. |
| The still shows, but frames never come | See the plugin's lines in `overlay.log`: the engine failed, gave no first frame in 60 s, stopped giving frames for 5 s, or its files changed after installation (`is not the one that was installed`). |
