# alc

The command line for developing AnimeLogon components and theme packages. It has no knowledge of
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
| `src/update.cpp` | `alc self-update`, from the release `alc-latest`. |
| `install.ps1` | `irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 \| iex` |
| `npm/` | `@animelogon/alc` (a Node shim, `bin/alc.js`) and the platform packages carrying `alc.exe`. |
| `version.txt` | alc's version, apart from AnimeLogon's. |

To work on alc against a build of AnimeLogon, set `ALC_PARSER` to `build\x64\bin\Release\parser.exe`
(the AnimeLogon on this computer need not be a development build).

A VS Code extension, [`editors/vscode`](../editors/vscode), runs alc for its problems and commands;
a VSIX for each architecture, carrying that architecture's `alc.exe`, is attached to each stable alc
release (not published to the Visual Studio Marketplace or Open VSX by the workflow).

## Releasing

1. Set `version.txt`, merge to `master` through a pull request from `develop`.
2. Tag that commit `alc-v<version>` and push the tag. [`alc.yml`](../.github/workflows/alc.yml)
   builds both architectures, makes the release `alc-v<version>` (never the repository's latest),
   moves `alc-latest` for a stable version, and publishes the three npm packages with provenance.
   A prerelease (`0.2.0-beta.1`) goes to npm under its first identifier (`beta`).
3. Rehearse without publishing: `gh workflow run alc.yml --ref develop -R helloyork/AnimeLogon`.

npm publishing uses trusted publishing: no token is stored. Each of `@animelogon/alc`,
`@animelogon/alc-win32-x64` and `@animelogon/alc-win32-arm64` has a trusted publisher on
npmjs.com (GitHub Actions, `helloyork/AnimeLogon`, workflow `alc.yml`, environment `npm`), and the
repository's environment `npm` deploys only from `alc-v*` tags. A package must exist before its
trusted publisher can be set, so the first version of each may need publishing by hand once.
