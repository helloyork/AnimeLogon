// The wallpaper's files over alwp://wallpaper/<path>, read from its web.pak (webpak.h): read-only,
// only what the pack holds, with byte ranges (Chromium's media pipeline needs them for video and
// longer sound). The page itself gets a script at the top of its <head>: shim.js, filled in.
// The library's files the parent handed over for the page's properties (protocol.h Block::files) are
// at alwp://wallpaper/animelogon-files/<name>, and at file:///animelogon-files/<name>, where a page
// written for Wallpaper Engine opens what its file property names; no other file: URL is served.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "include/cef_scheme.h"

namespace animelogon::web {

constexpr char kScheme[] = "alwp";
constexpr char kHost[] = "wallpaper";

constexpr char kFiles[] = "animelogon-files/";

// One of the library's files handed over for the page.
struct PageFile {
    std::string name;  // "<sha256>.<extension>"
    HANDLE handle = nullptr;
    unsigned long long size = 0;
};

// Whether `name` is one a page file may have: 64 lowercase hex digits, a dot, 2 to 4 lowercase letters
// or digits.
bool IsPageFileName(const std::string &name);
// Reads the pack's index; false when it is no pack.
bool Ready(HANDLE pak);
// What serves the pack, and `files` beside it; `page` is the path of the page to put `script` into.
CefRefPtr<CefSchemeHandlerFactory> Content(HANDLE pak, const std::string &page, const std::string &script,
                                           const std::vector<PageFile> &files);
// What serves `files` at file:///animelogon-files/<name>, and nothing else at file:.
CefRefPtr<CefSchemeHandlerFactory> LocalFiles(const std::vector<PageFile> &files);
// shim.js with its values: the wallpaper's properties (a JSON object), the run's token, the frame rate,
// the page's language (protocol.h Block::language) and what its localStorage holds (Block::storage: a
// JSON object of strings; anything else in it is left out).
std::string Shim(const std::string &properties, const std::string &token, int fps, const std::string &language,
                 const std::string &storage);

}  // namespace animelogon::web
