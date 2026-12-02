// The wallpaper's files over alwp://wallpaper/<path>, read from its web.pak (webpak.h): read-only,
// only what the pack holds, with byte ranges (Chromium's media pipeline needs them for video and
// longer sound). The page itself gets a script at the top of its <head>: shim.js, filled in.
#pragma once

#include <windows.h>

#include <string>

#include "include/cef_scheme.h"

namespace animelogon::web {

constexpr char kScheme[] = "alwp";
constexpr char kHost[] = "wallpaper";

// Reads the pack's index; false when it is no pack.
bool Ready(HANDLE pak);
// What serves the pack; `page` is the path of the page to put `script` into.
CefRefPtr<CefSchemeHandlerFactory> Content(HANDLE pak, const std::string &page, const std::string &script);
// shim.js with its values: the wallpaper's properties (a JSON object), the run's token, the frame rate.
std::string Shim(const std::string &properties, const std::string &token, int fps);

}  // namespace animelogon::web
