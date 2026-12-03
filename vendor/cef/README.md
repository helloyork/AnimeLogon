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
the ARM64 build needs no ARM64 files here: libcef.dll exports the same C functions on both. Its
runtime comes from the Windows ARM64 minimal distribution,
`cef_binary_150.0.25+g326fdac+chromium-150.0.7871.290_windowsarm64_minimal.tar.bz2` (SHA-256
`913560760a2e4de6d853325e415d55cdb40d77d0354bf13c78d4f631bcb68480`).

The runtime (`libcef.dll` and the files beside it) is not in the repository. `cmake/CefRuntime.cmake`
names the distribution of each architecture with its hash, downloads it when a build is configured
with `-DANIMELOGON_WEB_RUNTIME=ON` (or takes it from `ANIMELOGON_CEF_DOWNLOADS`), and copies the
files web.exe needs beside it. `install.exe` carries them compressed and installs them in `web\`,
with the distribution's `LICENSE.txt` and `CREDITS.html` (Chromium's third-party notices) as
`licenses\CEF.txt` and `licenses\CREDITS.html`.

## Updating

AnimeLogon follows CEF's long-term support branch: a newer build of the same branch keeps the API,
so an update within it changes only the version and hashes. When Chromium fixes a high-severity flaw
that is being exploited in the wild, a release with a CEF build that has the fix comes out within two
weeks; otherwise CEF is updated with feature releases.

1. Take the new minimal distribution of both architectures; note each archive's SHA-256.
2. Replace `include/`, `libcef_dll/` and `LICENSE` from the x64 one.
3. Regenerate `libcef.def` from its `Release/libcef.dll` and compare it with the ARM64 libcef.dll's
   exports: they must be the same.
4. Change the version and both hashes in `cmake/CefRuntime.cmake` and the version above.
5. Check that web.exe still finds every pipe it makes (`web/src/pipes.cpp`): run the web wallpaper
   tests, which play sound inside the sandbox, where a pipe in the global namespace is refused.
6. Build the installer with the runtime (`-DANIMELOGON_WEB_RUNTIME=ON`) and try it on a test machine
   (a virtual machine will do; there Chromium draws without the graphics card), with sound turned on
   in the settings. The logon screen writes to `%ProgramData%\AnimeLogon\logs\overlay.log`, the
   settings app to `%LocalAppData%\AnimeLogon\app.log`:
   - Import a web wallpaper as a folder. The import draws its still picture in the sandbox, and
     app.log says `import: web trial ... after N ms, N frame(s)` with no reason after the frames.
     Make a theme of it the one in use.
   - Restart, and look at the logon screen before signing in; then sign in and lock. Each time the page
     comes in over its still picture: `web: <id> starts at WxH ...`, then `web: <id> shows its page
     N ms after it started` (a few seconds on the first start after the update, under a second after
     that), and when the screen goes, `web: <id> drew N frame(s) this lock`. The sandbox line
     `web: AppContainer child ...` says the limits it ran under.
   - A page that plays sound is heard, and the spectrum components move with it.
   - A page that never draws (a script that loops forever before anything is shown) keeps its still
     picture: `web: <id> stopped (the page showed nothing within fifteen seconds); its still for this
     lock, consecutive failures 1`, and the theme page says so.
   - The installer replaced the runtime: `web\libcef.dll` in the installation folder has the new
     version, and nothing was left to delete at restart.
