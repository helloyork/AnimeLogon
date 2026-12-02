# alc

The command line for developing [AnimeLogon](https://github.com/helloyork/AnimeLogon) lock screen
components and theme packages.

```powershell
npm i -g @animelogon/alc
alc help
alc doctor
```

alc knows nothing of the formats itself: it hands every check, package, picture and preview to the
parser of the AnimeLogon installed on the computer, so what alc accepts is what that AnimeLogon
accepts. It needs Windows and AnimeLogon 1.1 or later.

```powershell
alc new my-clock --template clock   # a component to start from
cd my-clock
alc dev                             # run it on the desktop as the lock screen does
alc check                           # what AnimeLogon's import would say
alc pack                            # .alc\build\my-clock.alcomp, to share
```

alc keeps its work in the project's `.alc` folder, which can be deleted whole and is not to be
committed. In mainland China, install from npmmirror:
`npm i -g @animelogon/alc --registry=https://registry.npmmirror.com`.

Licensed under the Mozilla Public License 2.0.
