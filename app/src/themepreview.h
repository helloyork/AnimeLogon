// A theme as its lock screen shows it, made into two files to share: a cover picture, which is what
// the Steam Workshop shows for an item (ISteamUGC::SetItemPreview) once themes are published there,
// and a short clip, which people share themselves (the Workshop takes no uploaded video).
//
// Both are drawn as the lock screen draws the theme, not as the settings page shows it: the theme
// resolved from the settings as the logon screen resolves it (resolve.h), its wallpaper placed as its
// fit says at its brightness and blur, and its components drawn by the logon screen's own renderer
// (render/ SkinView) where they sit, coming in as they do when the screen comes up. A video wallpaper
// plays. The clip carries the sound the lock screen plays for the theme (music.h) -- its music or its
// wallpaper's sound track, at the theme's own volume -- looped and crossfaded as the logon screen
// loops it, coming in as it does there and going out at the clip's end. AnimeLogon's own volume and
// switches for sound are this computer's, not the theme's, and are left out.
//
// What the components show is made up, never the person's own: the clock says 10:08 on the day the
// preview is made, and the battery, what is playing, the volume and the like are the samples the
// theme page shows (data::Sample). A format 2 component sees a locked screen whose user has no name.
//
// Neither is drawn for a plugin, whose engine draws its frames live, and no clip for a scene, which this
// release does not offer: a scene's cover is the moment its still is of.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "animelogon/resolve.h"
#include "animelogon/settings.h"

#include "transcode.h"

namespace app::themepreview {

// Both are 1080p, whatever the displays: what Steam, Bilibili, X and Discord all show well.
constexpr UINT kWidth = 1920, kHeight = 1080;
// But for an item's preview on the Workshop, which Steam shows square: a lock screen this wide and high.
constexpr UINT kSide = 1080;
// The Workshop takes an item's preview as a JPG, PNG or GIF "less than 1 Megabyte" (SubmitItemUpdate
// fails with k_EResultLimitExceeded otherwise): the cover keeps under this, however a megabyte is
// counted.
constexpr size_t kCoverBytes = 1000000;
// The clip's bits a second: enough for 1080p at up to 60 frames a second, and a clip of a few seconds
// stays under the 10 MB Discord lets anyone send.
constexpr UINT32 kClipBitrate = 8000000;

// Why a theme has no preview made for it.
enum class Refusal {
    None,
    Missing,  // the theme is not installed
    Scene,    // its wallpaper is a scene
    Plugin,   // its wallpaper is a plugin
};
Refusal RefusalFor(const animelogon::Settings &settings, const std::wstring &themeId, const animelogon::ThemeStore &store);

struct Made {
    bool ok = false;
    std::wstring error;  // one sentence for the person
    bool cancelled = false;
    bool hardware = false;  // the clip was encoded by the graphics card's encoder
    bool sound = false;     // the clip has sound
    double seconds = 0.0;   // how long the clip lasts
};

// The cover of theme `themeId` as `settings` has it: its lock screen as it first comes up -- the first
// frame of a video -- with every component in place, as a JPEG of kWidth x kHeight (smaller only if
// nothing else keeps it under kCoverBytes), or with `square` kSide x kSide, written to `path`. What publishing to the Workshop hands
// SetItemPreview. Call with COM initialised.
Made Cover(const animelogon::Settings &settings, const std::wstring &themeId, const animelogon::ThemeStore &store,
           const std::wstring &path, bool square = false);
// The picture file `from` as a JPEG under kCoverBytes at `to`, in its own proportions; false when it
// cannot be read or written.
bool FitCover(const std::wstring &from, const std::wstring &to);

struct ClipOptions {
    transcode::Path path = transcode::Path::Auto;
    // How long; 0 for the components' way in and a few seconds with everything in place (6 to 12 s).
    double seconds = 0.0;
};

// The clip of theme `themeId`: its lock screen from the moment it comes up, as an H.264 MP4 of kWidth x
// kHeight with an AAC track when the theme has sound, written to `path`. A video wallpaper sets the frame
// rate (24 to 60 a second); anything else is drawn at 30. `progress` receives 0..1. Call with COM
// initialised.
Made Clip(const animelogon::Settings &settings, const std::wstring &themeId, const animelogon::ThemeStore &store,
          const std::wstring &path, const std::atomic<bool> &cancel, const std::function<void(double)> &progress,
          const ClipOptions &options = {});

// Where in `folder` the two files go, named after the theme: <name>.jpg and <name>.mp4, or
// "<name> (2)" and so on where either name is taken; characters a file name cannot have become
// underscores.
void NamesIn(const std::wstring &folder, const std::wstring &name, std::wstring *cover, std::wstring *clip);

// Cover and Clip, in a child process at below-normal priority as an import converts a video
// (transcode::RunApart): the drawing and encoding keep every core busy, and only a process of its own
// lets them give way to whatever the person is doing meanwhile. The child is this program started with
// kChildSwitch; it reads the stores as this process does (the sandbox too), the settings as given here,
// and writes into a directory of its own, from which the files are moved to `coverPath` and `clipPath`
// once both are made. Cancelled or failed, neither is left there. With no `clipPath`, only the cover
// is made, square: an item's preview on the Workshop. `root`: the theme is in the stores there, laid out as a
// sandbox's (paths.h), instead.
constexpr const wchar_t *kChildSwitch = L"--theme-preview";
Made MakeApart(const animelogon::Settings &settings, const std::wstring &themeId, const std::wstring &coverPath,
               const std::wstring &clipPath, const std::atomic<bool> &cancel,
               const std::function<void(double)> &progress, const std::wstring &program = L"", const std::wstring &root = L"");
// The child's side, given the arguments after kChildSwitch; returns its exit code.
int RunChild(const std::vector<std::wstring> &args);

// --- For the tests ---

// A picture of B G R A rows into NV12 as transcode::Drawing takes it: BT.709 in its limited range, each
// chroma sample the mean of the 2 x 2 pixels it covers.
void ToNv12(const uint8_t *bgra, UINT width, UINT height, uint8_t *nv12);

}  // namespace app::themepreview
