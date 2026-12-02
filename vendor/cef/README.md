# Chromium Embedded Framework (CEF)

What draws web wallpapers (`web.exe`). Version **150.0.25+g326fdac+chromium-150.0.7871.290**, CEF's
long-term support branch 7871.

Taken from the Windows x64 minimal distribution,
`cef_binary_150.0.25+g326fdac+chromium-150.0.7871.290_windows64_minimal.tar.bz2`
(https://cef-builds.spotifycdn.com/, SHA-256
`a07d1cc919bf21c7ac7567592c3efc219cc7da30a69ad1903fc1cfed687b0d20`):

| Here | From the distribution |
|---|---|
| `include/` | `include/` |
| `libcef_dll/` | `libcef_dll/` (the C++ wrapper's source) |
| `LICENSE` | `LICENSE.txt` |
| `libcef.def` | the named exports of `Release/libcef.dll` |

The build makes the import library for its own architecture from `libcef.def` (`lib.exe /def`), so
the ARM64 build needs no ARM64 files here: libcef.dll exports the same C functions on both.

The runtime (`libcef.dll` and the files beside it) is not in the repository. `cmake/CefRuntime.cmake`
names the distribution of each architecture with its hash, downloads it when a build is configured
with `-DANIMELOGON_WEB_RUNTIME=ON` (or takes it from `ANIMELOGON_CEF_DOWNLOADS`), and copies the
files web.exe needs beside it.

## Updating

AnimeLogon follows CEF's long-term support branch: a newer build of the same branch keeps the API,
so an update within it changes only the version and hashes.

1. Take the new minimal distribution of both architectures; note each archive's SHA-256.
2. Replace `include/`, `libcef_dll/` and `LICENSE` from the x64 one.
3. Regenerate `libcef.def` from its `Release/libcef.dll` and compare it with the ARM64 libcef.dll's
   exports: they must be the same.
4. Change the version and both hashes in `cmake/CefRuntime.cmake` and the version above.
5. Check that web.exe still finds every pipe it makes (`web/src/pipes.cpp`): run the web wallpaper
   tests, which play sound inside the sandbox, where a pipe in the global namespace is refused.
