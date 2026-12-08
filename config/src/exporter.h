// Exporting a theme as an .altheme (package.h), as the signed-in user: the stores are readable
// by Users, so no elevation is needed.
//
// What is packed is the theme as the person sees it: settings.ini's overrides for it baked in
// (theme::Edited), with any value its components do not take left out. Its wallpaper goes in as
// a file unless it is built in: a video wallpaper as an MP4, an image wallpaper as a PNG of its
// pixels; a web wallpaper as wallpaper.alweb, holding its web.pak and its settings with the theme's
// values as their defaults (package.h). A video wallpaper without sound goes in as its video.mp4, unchanged; one with sound as
// a new MP4 holding the same H.264 track and its audio.wav encoded as AAC (remux.h), since the
// format has one wallpaper.mp4 and no separate place for the sound. Each imported component goes
// in as components/<its id>.xml; the built-in clock as no file. Music of the theme's own or the
// user's (music.h) goes in as music.m4a, AAC encoded from the library's WAV (remux.h SoundOnly); the
// wallpaper's sound track, or none, as no file. The greeting, when it has a sound (greeting.h), goes
// in as theme.xml's <greeting>, on or off as it is, with its volume, each of its sounds as
// greeting/<n>.wav, the library's WAV byte for byte (or the scene's own sound), named as the theme
// page shows it; a sound longer than a greeting's may be is left out. Font files go in only when asked for (`fonts`, as a
// theme published to the Steam Workshop carries them): fonts/<sha256>.<format> for each font file of
// the library a component's value names; otherwise the values still name them, and a PC whose
// library lacks one draws that text in the default font. The person may have them beside the package
// instead (CopyFonts), for whoever gets it to import. Pictures a component's <picture> setting
// names go in only when asked for (`pictures`: the person chose to carry them, each time a theme
// naming any is exported or uploaded): pictures/<library id>.png, a PNG with straight alpha of the
// library's pixels, for each the library has; without them, and for one the library lacks, those
// settings go without a value, and a PC importing the theme shows no picture there. The theme's layers go
// in with their names, where they stand among the components, the shape of each as layers/<n>.png, one for
// each different shape (image.h EncodeShapePng). A layer whose shape the library lacks is left out, and so
// are the layers of a wallpaper that takes none (resolve.h TakesLayers). No preview.png.
// The same theme with the same overrides always gives the same bytes.
#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "animelogon/files.h"
#include "animelogon/package.h"
#include "animelogon/resolve.h"
#include "animelogon/settings.h"
#include "animelogon/skin.h"

namespace exporter {

// The archive's items for theme `themeId`. `error` is one sentence for the person.
// A file an item is read from may be one written into `workDir`, an existing directory that the
// caller removes once the archive is written.
bool Build(const std::wstring &themeId, const animelogon::Settings &settings, const animelogon::ThemeStore &store,
           const std::wstring &workDir, std::vector<animelogon::package::Item> *items, std::wstring *error,
           bool fonts = false, bool pictures = false);

// What goes into the archive (.alcomp) of `component`, an installed format 2 component as LoadComponent
// gives it: component.alc with its assets and modules, and what it says of itself, as packing it writes
// it. The bitmaps decoded from the assets are made again when it is imported. `why` is for the log.
bool ComponentParts(const animelogon::skin::Skin &component, std::vector<animelogon::package::Item> *items, std::wstring *why);

// A new, empty directory for Build, %TEMP%\AnimeLogon-export-<12 hex digits>; empty if it cannot
// be made.
std::wstring NewWorkDir();

// Build from the stores on disk, written to `path`; with `pictures`, carrying the pictures its
// components' <picture> settings name.
bool Export(const std::wstring &themeId, const animelogon::Settings &settings, const std::wstring &path,
            std::wstring *error, bool pictures = false);

// The same from `store`, as the settings app's export runs it on a thread of its own, `pictures` being
// what the person answered when asked whether to carry them. Once `cancel` is set it stops before the
// archive is written and returns false with no error, writing nothing.
bool Export(const std::wstring &themeId, const animelogon::Settings &settings, const animelogon::ThemeStore &store,
            const std::wstring &path, std::wstring *error, bool pictures, const std::atomic<bool> &cancel);

// The fonts theme `themeId`'s components are set to, hidden ones too: what each font setting has, the
// person's value, the theme's or the component's default, and each text a format 1 component lets be
// adjusted. A font a format 2 component's own style names is not among them.
struct FontsUsed {
    std::vector<animelogon::files::File> files;  // the library's font files, each once
    std::vector<std::wstring> families;          // and installed fonts, by the name the value has, each once
};
FontsUsed FontsOf(const std::wstring &themeId, const animelogon::Settings &settings, const animelogon::ThemeStore &store);

// What CopyFonts did.
struct FontsCopied {
    size_t count = 0;                      // the fonts that are there now
    std::vector<std::wstring> restricted;  // those not copied, by name: they may not be passed on (fonts.h)
    std::vector<std::wstring> failed;      // or they could not be read or written
    std::vector<std::wstring> made;        // every folder and file made, a folder before what is in it
};
// Copies font files of the library beside the package at `package`, each named by the family and style
// its fonts have, as "Family Bold.ttf" (fonts::Describe): one into the package's folder, several into a
// folder of their own there, "<the package's name> fonts" in the person's language, which may be there
// already. Nothing there is overwritten: a file of the same name and bytes is left and counts as copied,
// and beside one that differs the copy is "Family Bold (2).ttf". Stops between files once `cancel` is set.
FontsCopied CopyFonts(const std::vector<animelogon::files::File> &files, const std::wstring &package, const std::atomic<bool> &cancel);
// Removes what CopyFonts made, and nothing that was there before.
void TakeBack(const FontsCopied &copied);

}  // namespace exporter
