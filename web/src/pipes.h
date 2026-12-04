// Named pipes under LOCAL\. Chromium makes some pipes in the global namespace -- every
// base::SyncSocket pair, one per audio stream, as \\.\pipe\chrome.sync.<pid>.<tid>.<random> -- and
// CHECKs that it could. An AppContainer may not create pipes there, only under \\.\pipe\LOCAL\,
// which Windows keeps per container, so in a sandbox the audio service failed its CHECK and ended.
// PipesUnderLocal loads libcef.dll and points its imports of CreateNamedPipeW and CreateFileW at
// wrappers that put LOCAL\ into pipe names that are not there yet. Outside a container LOCAL\ is
// part of an ordinary name, so both ends still meet.
//
// When CEF is updated, a pipe Chromium makes elsewhere would fail the same way: the sound test in
// a sandbox (tests/web_runtime_tests.cpp) shows it.
//
// Power requests are kept from Windows the same way. Chromium asks to keep the display on while it
// captures a page's sound -- which is how every page's sound reaches the parent (CefAudioHandler),
// a "Capturing" request under powercfg /requests -- and to keep the machine awake while media plays:
// on the logon screen the display never went dark, and a laptop never slept, for as long as a web
// wallpaper showed, whatever the overlay's own keep_display_on said. Whether the screen stays on is
// the overlay's to decide (overlay/src/displayhold.h), so libcef.dll's PowerSetRequest and
// SetThreadExecutionState do nothing here.
#pragma once

namespace animelogon::web {

// Loads libcef.dll, renames its pipes and keeps its power requests; false when libcef.dll is not there.
bool PipesUnderLocal();

}  // namespace animelogon::web
