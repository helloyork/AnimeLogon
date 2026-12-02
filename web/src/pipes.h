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
#pragma once

namespace animelogon::web {

// Loads libcef.dll and renames its pipes; false when libcef.dll is not there.
bool PipesUnderLocal();

}  // namespace animelogon::web
