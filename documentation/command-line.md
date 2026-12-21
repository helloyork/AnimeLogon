# Command line

[中文](command-line.zh-CN.md) · [Documentation](README.md)

- [Setup program](#setup-program)
- [Uninstaller](#uninstaller)
- [AnimeLogon](#animelogon)
- [Parser](#parser)
- [alc](#alc)

## Setup program

`AnimeLogon-<version>-setup.exe`, or `install.exe` in a source build.

| Argument | Description |
|---|---|
| `--quiet` | Installs without the wizard and writes the result to the console. In scripts, use `start /wait`. |
| `--lang <language>` | Language: `zh-Hans`, `zh-Hant`, `en` or `ja`. |
| `--dir <path>` | Either a folder in `C:\Program Files` for the programs, or `<drive>:\AnimeLogon` on another local drive for the themes, with the programs in `C:\Program Files\AnimeLogon`. Default for new installations: `C:\Program Files\AnimeLogon`. Updates keep the existing locations. |
| `--drive <letter>` | Drive for themes, wallpapers, components and the web wallpaper runtime (`<letter>:\AnimeLogon` if it is not the Windows drive). The programs are installed in `C:\Program Files\AnimeLogon`. Removable, network, FAT32 and exFAT drives, and drives that BitLocker does not unlock at startup, are not supported. Updates keep the existing drive. |
| `--setup-in-app` | With `--quiet`: installs without turning AnimeLogon on. A wizard turns it on when AnimeLogon is first opened. |

| Exit code | Meaning |
|---|---|
| `0` | Installed |
| `1` | Failed |
| `1223` | Canceled |

## Uninstaller

`uninstall.exe` in the installation folder.

| Argument | Description |
|---|---|
| `--quiet` | Uninstalls without the wizard. Themes, wallpapers and settings are kept. |
| `--quiet --purge` | Also deletes themes, wallpapers and settings, and the presets saved in the Editor. Projects in `Documents` are kept. |

| Exit code | Meaning |
|---|---|
| `0` | Uninstalled |
| `1` | A change could not be undone |
| `1223` | Canceled |

## AnimeLogon

`animelogon.exe` in the installation folder.

| Argument | Description |
|---|---|
| `--tray` | Shows the system tray icon without opening the window. Used by the startup entry. |
| `--show switch` | Opens the window at the **Enable AnimeLogon** switch. |
| `--show lock` | Opens the lock screen preview of the current theme. |
| `--show feed` | Opens the **Component data** page. |
| `--sandbox <folder>` | Opens a window that uses separate themes, components and settings in `<folder>`. Imports do not require administrator approval and do not affect the lock screen. |
| `<file>.altheme` | Imports a theme package. |
| `<file>.alcomp` | Imports a component package into the component library. |
| `<file>.alplugin` | Installs a plug-in after displaying a warning. |
| `--switch-on`, `--switch-off` | Turns AnimeLogon on or off. Requires administrator rights. |
| `--lock-feed`, `--unlock-feed` | Locks the **Component data** page, or removes the lock. While the page is locked, the settings app opens it only after an administrator approves. The lock applies to the page only: programs run by a signed-in user can still read and change component data through the AnimeLogon service. Requires administrator rights. |
| `call <namespace> <action> <text>` | Calls an action of a component. See [call](#call). |
| `listen <namespace> <event> [--once]` | Prints the events of a component. See [listen](#listen). |

File arguments use the window that is already open, if any, and can be combined with `--sandbox`.
`--show` also brings an open window to the front.

| Exit code | Meaning |
|---|---|
| `0` | Completed |
| `1` | Failed |
| `2` | Arguments not recognized |
| `4` | `--switch-on`, `--switch-off`, `--lock-feed`, `--unlock-feed`: not run as administrator |

The `--commit-*` and `--remove-*` arguments are used internally, with administrator rights, to install or
remove prepared imports. See [commit.h](../config/src/commit.h).

### call

```
animelogon.exe call <namespace> <action> <text>
animelogon.exe call <namespace> <action> -
```

Passes the text, or standard input for `-`, to the handler of an action that a component declares in its
`<namespace>`, and prints the answer. Available to any program in the session of a signed-in user while the
background script of the component is running, that is, while the component is on a lock screen. See
[The command line](../skills/animelogon-components/reference/format-2.md#namespace-cli) in the component
format.

| Exit code | Meaning |
|---|---|
| `0` | Answered |
| `1` | The AnimeLogon service could not be reached |
| `2` | Arguments not recognized |
| `3` | The text could not be read or exceeds 64 KB |
| `4` | No installed component has the namespace or the action |
| `5` | The handler failed |
| `6` | The background script of the component is not running |
| `7` | Too many calls; try again later |
| `8` | No answer in time |

### listen

Prints each event that a component sends on an event of its `<namespace>` as one line of JSON, including
events sent while no listener was connected. With `--once`, exits after the first event.

| Exit code | Meaning |
|---|---|
| `0` | An event was printed (`--once`) |
| `1` | The AnimeLogon service could not be reached |
| `2` | Arguments not recognized |

`animelogon.exe` is a Windows application. For PowerShell to wait for it and set `$LASTEXITCODE`, pipe its
output:

```powershell
& animelogon.exe listen you.today ticked --once | Out-Host
```

## Parser

`parser.exe` in the installation folder, included in AnimeLogon 1.1 and later and used by alc. It runs with
the rights of the calling user and never writes AnimeLogon's data.

All commands accept `--json` and `--protocol <n>`, the protocol version negotiated with `parser hello`
([alcprotocol.h](../common/include/animelogon/alcprotocol.h)).

| Command | Description |
|---|---|
| `hello` | Prints the supported protocol versions, the AnimeLogon version and the supported formats. `formats.plugin` is present if plug-ins are supported (AnimeLogon 1.2 and later), `"lsp": true` if a language server is included. |
| `check <path>...` | Validates components (`.xml`, folder, `component.alc` or `.alcomp`), theme packages (folder, `theme.xml` or `.altheme`) and plug-ins (folder, `plugin.xml` or `.alplugin`) by the rules of the import. Names in a folder that begin with a dot are ignored. Each diagnostic has a severity, a file and a line, and a column for syntax errors in `component.alc`. |
| `pack <folder> <out>` | Validates a folder and packs it into an `.alcomp`, `.altheme` or `.alplugin` file. Output is reproducible: the same folder always gives the same bytes. |
| `files <folder>` | Prints the `<files>` element of `plugin.xml`: every file in the folder except `plugin.xml`, with its size and SHA-256. |
| `dev <folder> [--scratch <dir>] ...` | Starts a development session with a component window and a panel. See [Development sessions](#development-sessions). |
| `shot <folder> <out.png> [--seconds <n>] [--wait <n>] ...` | Runs a session without a window for a few seconds and saves an image. If the component has `<fetch>` elements, waits up to `--wait` seconds (default 15) longer for the first request of each to finish. |
| `lsp` | Runs a language server (Language Server Protocol) on standard input and output: diagnostics, quick fixes, completion, hover, signature help, definitions, references, renaming, formatting and document symbols. |
| `builtin [<id> [--lang <tag>] \| --check]` | Lists the built-in components or prints the source of one; `--lang` limits its text to one language. |
| `templates`, `template <name> <folder>` | Lists the project templates, or creates a project from one. |
| `schema` | Prints the content accepted by the formats as JSON. |
| `reference [--css] [--check] <file>` | Generates the reference tables of the component skill. |

| Exit code | Meaning |
|---|---|
| `0` | Completed |
| `1` | Rejected; the reasons are printed |
| `2` | Arguments not recognized |
| `4` | Protocol version not supported |

### Development sessions

One session can run for each folder. Its working files are kept in `<folder>\.alc\dev`. Other programs
connect through a named pipe that only the user of the session can open:

```
\\.\pipe\AnimeLogon.Dev.<id>
```

`<id>` is the first 16 hexadecimal digits of the SHA-256 of the full folder path in lowercase. Messages are
JSON-RPC 2.0, framed as in the Language Server Protocol.

## alc

`alc help` lists the commands. See [alc](authoring.md#alc) for an overview.

| Exit code | Meaning |
|---|---|
| `0` | Completed |
| `1` | Rejected |
| `2` | Arguments not recognized |
| `3` | No compatible parser: AnimeLogon is not installed, is older than 1.1, or uses an unsupported protocol version |

| Looked for | Order |
|---|---|
| Parser | `--parser`, `ALC_PARSER`, the installed AnimeLogon |
| App, for `alc app` | `--app`, `ALC_APP`, the installed AnimeLogon |

## Steam edition

`animelogon-steam.exe`, the helper of the planned Steam edition, uses the protocol described in
[PROTOCOL.md](../steam/PROTOCOL.md).
