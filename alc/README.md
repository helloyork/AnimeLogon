# alc

The command line for developing AnimeLogon components, theme packages and plugins. It has no knowledge of
the formats: every check, package, picture and preview is the work of the parser of the AnimeLogon
installed on the computer (`parser.exe`, from [`parser/`](../parser)), so what alc accepts is what
that AnimeLogon accepts. alc finds the parser, agrees on a protocol version with it
([alcprotocol.h](../common/include/animelogon/alcprotocol.h)), works out the project the folder is
in and the `.alc` work folder there, and passes the work on.

| Path | What it is |
|---|---|
| `src/main.cpp` | The commands (`alc help` lists them). |
| `src/parserlink.cpp` | Finding the parser (`--parser`, `ALC_PARSER`, the installed AnimeLogon), the handshake, running it. |
| `src/project.cpp` | The project root, `.alc\`, `.gitignore`, command lines. |
| `src/update.cpp` | `alc update`, from the release `alc-latest` or a mirror of it. |
| `install.ps1` | `irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 \| iex` |
| `version.txt` | alc's version, apart from AnimeLogon's. |

## Installing and updating

alc is installed only by `install.ps1`, into `%LOCALAPPDATA%\Programs\alc` and the person's PATH,
without administrator approval, and keeps itself current with `alc update`. Both download from the
rolling release `alc-latest` and check the file against its `SHA256SUMS.txt`.

Where GitHub is out of reach, a mirror stands in: an `https://` address under which the files of
`alc-latest` are found by the same names (`install.ps1`, `alc-x64.exe`, `alc-arm64.exe`,
`SHA256SUMS.txt`). Given one, only the mirror is used:

```powershell
$env:ALC_MIRROR = 'https://mirror.example/alc-latest'; irm "$env:ALC_MIRROR/install.ps1" | iex
alc update --mirror https://mirror.example/alc-latest
```

The install script keeps the mirror it installed from as the person's `ALC_MIRROR` environment
variable, which `alc update` reads; `alc doctor` says where updates come from. The files are checked
against the mirror's own `SHA256SUMS.txt`, so a mirror is trusted as much as the person choosing it.

To work on alc against a build of AnimeLogon, set `ALC_PARSER` to `build\x64\bin\Release\parser.exe`
(the AnimeLogon on this computer need not be a development build).

A VS Code extension, [`editors/vscode`](../editors/vscode), runs the installed alc for its problems
and commands, and offers to install it when there is none. Its VSIX is attached to each stable alc
release (not published to the Visual Studio Marketplace or Open VSX by the workflow).

## Releasing

1. Set `version.txt`, merge to `master` through a pull request from `develop`.
2. Tag that commit `alc-v<version>` and push the tag. [`alc.yml`](../.github/workflows/alc.yml)
   builds both architectures and the VS Code extension, makes the release `alc-v<version>` (never
   the repository's latest), and moves `alc-latest` to it for a stable version: from then on
   `install.ps1` and `alc update` get the new version. A prerelease (`0.2.0-beta.1`) gets a release
   of its own and leaves `alc-latest` as it is.
3. Rehearse without publishing: `gh workflow run alc.yml --ref develop -R helloyork/AnimeLogon`.
