// Wallpapers: what fills a display behind the components. An imported wallpaper lives in
// the library's wallpapers\<id>\ (library.h: %ProgramData%\AnimeLogon, or <drive>:\AnimeLogon\Library
// for an install on another drive) as wallpaper.ini plus either video.mp4 (and
// audio.wav when it has sound) or image.bmp -- or, for an HDR still (`hdr = pq`), image.dds and still.bmp
// (hdrstill.h). Every file there is the output of the settings
// app's normalisation, written only by its elevated helper; wallpaper.ini is parsed and written
// afresh there, never copied.
//
// "default" is the built-in wallpaper: the gradient the installer uses as the sign-in
// background. It has no files; the overlay draws it itself.
//
// kBundledWallpaper is the wallpaper AnimeLogon comes with: a video install.exe carries and
// writes into wallpapers\ itself. It is the default theme's wallpaper and otherwise an ordinary
// entry, loaded and trusted like any other; while it is missing, the default theme shows the
// built-in "default" in its place.
//
// A plugin (plugin.h) is installed as the wallpaper whose id is the plugin's own, holding
// wallpaper.ini, plugin.xml, still.bmp and the files plugin.xml lists. A newer version of the same
// plugin replaces that directory whole, so its id, and everything naming it, stays.
//
// A web wallpaper (type = web) holds wallpaper.ini, web.pak (the folder it came from as one file,
// webpak.h), settings.xml (its properties, websettings.h) and still.bmp, the picture shown before
// and instead of the page. Its sha256 is that of web.pak.
//
// An HDR video is a video (type = video) whose wallpaper.ini also says `hdr = pq` or `hlg` and
// `codec = av1` or `vp9`: its picture is hdr.mp4, an AV1 or VP9 stream of 10 bits in BT.2020 laid out
// as the settings app writes one (config/src/mp4copy.h), with audio.wav beside it as for any video, and
// its sha256 is that of hdr.mp4 followed by audio.wav. The file is not called video.mp4, so that an
// AnimeLogon from before HDR videos does not find one and does not load the wallpaper, rather than hand
// it to a decoder that cannot play it. Two files beside it are this machine's own and counted in no
// hash: fallback.mp4, the same video tone mapped into SDR as an H.264 video.mp4 is laid out, which the
// lock screen plays where the graphics card cannot decode hdr.mp4; and still.bmp, its first frame tone
// mapped, which the settings app shows and the lock screen falls back to after that. Either may be
// missing. The lock screen decodes hdr.mp4 in video.exe, in a sandbox (video/).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace animelogon {

enum class WallpaperKind { Image, Video, Scene, Plugin, Web };
// How an HDR video's picture encodes light (wallpaper.ini `hdr` on a video, HdrVideoOf); None for every other
// wallpaper, an HDR still included.
enum class HdrTransfer { None, Pq, Hlg };
// What an HDR video's picture is coded with (wallpaper.ini `codec`).
enum class HdrCodec { None, Av1, Vp9 };

struct WallpaperInfo {
    std::wstring id;
    WallpaperKind kind = WallpaperKind::Video;
    std::wstring name;        // shown in the settings app
    std::wstring sourceName;  // the imported file's name, for reference
    std::wstring importedAt;  // ISO 8601, local time
    int width = 0;            // pixels, both kinds
    int height = 0;
    // Video only.
    unsigned frameRateNum = 0;
    unsigned frameRateDen = 1;
    long long durationMs = 0;
    bool hasAudio = false;
    // An HDR video: what its picture is coded with; None for any other. How it encodes light is `hdr`.
    HdrCodec codec = HdrCodec::None;
    bool sceneVideo = false;
    int sceneTrialWidth = 0, sceneTrialHeight = 0;
    int sceneFps = 60, sceneScale = 100, sceneP95Us = 0;
    // Plugin only: the plugin's version and the contract it speaks, as its plugin.xml says.
    std::wstring pluginVersion;
    int pluginContract = 0;
    // An image: "pq" for an HDR still, kept as image.dds (hdrstill.h) with still.bmp, its SDR picture, beside it;
    // empty for an image.bmp. And, for an HDR still only, the brightest it holds, nits (hdrstill::Peak), by which a
    // display brings it within its own brightness.
    // A video: "pq" or "hlg" for an HDR video, kept as hdr.mp4 (HdrVideoOf); empty for a video.mp4. Empty for any
    // other kind.
    std::wstring hdr;
    int hdrPeak = 0;
    // Plugin only: the light its program's first frame starts at (plugin.h <scene cover>).
    float pluginCoverGain = 1.0f, pluginCoverOffset = 0.0f;
    // Plugin only: the ids of the layers of its picture, from the bottom, how many of them, the lowest, start
    // behind a theme's components, and the setting they replace (plugin.h <layers>): read from its plugin.xml
    // by LoadWallpaper, no part of wallpaper.ini.
    std::vector<std::wstring> pluginLayers;
    size_t pluginLayersBehind = 0;
    std::wstring pluginLayersReplace;
    // Web only: the page web.exe opens, a path in web.pak ('/' between folders); how many files the
    // pack holds and how long it is; and where it came from (kWebFromWallpaperEngine or kWebFromFolder).
    std::wstring webEntry;
    uint32_t webFiles = 0;
    uint64_t webBytes = 0;
    std::wstring webOrigin;
    // SHA-256 of the normalised payload as 64 lowercase hex digits: the bytes of image.bmp (an HDR
    // still's image.dds), or of video.mp4 (an HDR video's hdr.mp4) followed by those of audio.wav; for a plugin, of
    // its plugin.xml; for a web
    // wallpaper, of its web.pak. The elevated
    // helper fills it in and uses it to find a wallpaper that is already installed. A plugin's is
    // also what plugin::CheckInstalled holds its plugin.xml to before the program starts. Empty when
    // unknown.
    std::wstring sha256;

    // Filled in by LoadWallpaper; never stored in wallpaper.ini.
    std::wstring videoPath, audioPath, imagePath;  // empty where the wallpaper has no such file
    // An HDR still's image.dds; imagePath is then its still.bmp, which whatever shows an SDR picture of it reads.
    std::wstring hdrPath;
    std::wstring scenePath;
    std::wstring pluginPath;  // a plugin's plugin.xml
    std::wstring webPakPath, webSettingsPath;  // a web wallpaper's web.pak and settings.xml
    // An HDR video's hdr.mp4 (its `videoPath` stays empty, as nothing else plays it), and the two files of this
    // machine beside it, fallback.mp4 and still.bmp, where they are there and administrators-only. Its still is
    // its `imagePath` too, as a web wallpaper's is, for what shows a wallpaper as a picture.
    std::wstring hdrVideoPath, fallbackPath, stillPath;
    // A scene in the first scene format, which is no longer played: only its still picture is shown.
    bool sceneLegacy = false;
    uint64_t bytes = 0;                            // the payload on disk
    bool builtIn = false;                          // "default": no files, drawn by AnimeLogon
};

constexpr const wchar_t *kDefaultWallpaper = L"default";
constexpr const wchar_t *kNoWallpaper = L"none";
// The bundled wallpaper's id. NewWallpaperId never returns it, and the settings app's elevated
// helper neither writes nor removes it: install.exe owns that entry.
constexpr const wchar_t *kBundledWallpaper = L"0000000000000001";
// The longest side an image wallpaper may have; larger images are scaled down on import.
constexpr int kMaxImageSide = 7680;
// Where a web wallpaper came from (wallpaper.ini's web_origin): a Wallpaper Engine project, which
// stays the person's own and is not shared on, or a folder of their choosing.
constexpr const wchar_t *kWebFromWallpaperEngine = L"wallpaper engine";
constexpr const wchar_t *kWebFromFolder = L"folder";

// Imported wallpapers have ids of 16 lowercase hex digits.
bool IsWallpaperId(std::wstring_view id);
// What an installed theme's wallpaper may name: a wallpaper id, "default" or "none".
bool IsWallpaperRef(std::wstring_view ref);
std::wstring NewWallpaperId();

std::wstring WallpapersDir();
std::wstring WallpaperDir(const std::wstring &id);
std::wstring WallpaperInfoPath(const std::wstring &id);   // wallpaper.ini
std::wstring WallpaperVideoPath(const std::wstring &id);  // video.mp4
std::wstring WallpaperAudioPath(const std::wstring &id);  // audio.wav
std::wstring WallpaperImagePath(const std::wstring &id);  // image.bmp
std::wstring WallpaperStillPath(const std::wstring &id);  // still.bmp: a scene's, a web wallpaper's, an HDR still's or video's
std::wstring WallpaperHdrImagePath(const std::wstring &id);  // image.dds: an HDR still's
std::wstring WallpaperHdrVideoPath(const std::wstring &id);  // hdr.mp4: an HDR video's
std::wstring WallpaperFallbackPath(const std::wstring &id);  // fallback.mp4: an HDR video's SDR copy

// How an HDR video encodes light, from its wallpaper.ini `hdr`; None for anything else, an HDR still included.
inline HdrTransfer HdrVideoOf(const WallpaperInfo &w) {
    if (w.kind != WallpaperKind::Video) return HdrTransfer::None;
    return w.hdr == L"pq" ? HdrTransfer::Pq : w.hdr == L"hlg" ? HdrTransfer::Hlg : HdrTransfer::None;
}
// The video of a video wallpaper that Media Foundation plays: its video.mp4, or an HDR video's SDR copy,
// fallback.mp4 -- empty where this machine has none.
inline std::wstring SdrVideoPath(const WallpaperInfo &w) { return HdrVideoOf(w) != HdrTransfer::None ? w.fallbackPath : w.videoPath; }
std::wstring WallpaperWebPakPath(const std::wstring &id);       // web.pak
std::wstring WallpaperWebSettingsPath(const std::wstring &id);  // settings.xml

// A scene drawn with the values a theme gives its settings, which the scene's own still.bmp does not
// show (it has the defaults): the library's stills\<theme id>-<16 hex digits>.bmp, the digits from a
// hash of the wallpaper and the values, so that other values name another file. A theme keeps one
// there at a time. The overlay draws them, administrators-only (overlay/src/scenestills.h). Empty
// when there are no values -- still.bmp is the picture then -- or an id is not one.
// A scene that places something by the display (scenegraph::PlacesByScreen) is drawn for each shape of display it
// is shown on, as still.bmp is right only at the scene's own: `shape` says which (overlay/src/plan.cpp), goes into
// the digits, and names a still even without values. A theme then keeps one for each shape it is shown at.
// A scene that follows the time of day, the date or the battery (scenegraph::FollowsMoment) has one of the display's
// shape too, drawn as the scene looks now and drawn over as that changes (overlay/src/momentstills.h): when it was
// written says for when it is right. `shape` then says so as well, so that its name is never that of another still.
std::wstring StillsDir();
std::wstring SceneStillPath(const std::wstring &themeId, const std::wstring &wallpaperId,
                            const std::map<std::wstring, std::wstring> &values, const std::wstring &shape = {});
// The same still divided for the components between the scene's layers (layers.h): what lies under the lowest
// of them, then a piece for each of `layers`, the ids of the scene's nodes it is divided at. Beside the stills,
// and named as they are, with -0.bmp, -1.bmp... The overlay draws these too. Also for a scene without values;
// none when it is not divided, or an id is not one.
std::vector<std::wstring> SceneStillParts(const std::wstring &themeId, const std::wstring &wallpaperId,
                                          const std::map<std::wstring, std::wstring> &values, const std::vector<std::wstring> &layers,
                                          const std::wstring &shape = {});
// A plugin's still for a theme's next screen, which its engine draws for the room it has queued
// (plugin.h ReadRoom): named as a scene's is, the digits from a hash of the plugin, its version, the
// room's revision and the theme's values, so that another room, version or values name another file
// -- and the sign-in background baked from it follows. Written by the overlay (overlay/src/
// pluginstills.h). Empty when an id is not one.
std::wstring PluginStillPath(const std::wstring &themeId, const std::wstring &wallpaperId, const std::wstring &version,
                             long revision, const std::map<std::wstring, std::wstring> &values);
// How far each of the `layers` layers of a plugin's picture covers such a still (pluginipc.h Command::layerCount):
// beside it, kept with it, a file for every four of them. None for an empty `still`.
std::vector<std::wstring> PluginStillCovers(const std::wstring &still, size_t layers);
// A web wallpaper's page drawn with the values a theme gives its properties (settings.xml), which
// still.bmp does not show: named as a scene's is, from a hash of the wallpaper and the values. Written
// by the overlay (overlay/src/webstills.h). Empty when there are no values or an id is not one.
std::wstring WebStillPath(const std::wstring &themeId, const std::wstring &wallpaperId,
                          const std::map<std::wstring, std::wstring> &values);

// What a web wallpaper's page keeps in its localStorage (webhost.h PageStorage), a JSON object of
// strings. The lock and logon screens' is the library's storage\<id>.json, which the overlay writes,
// administrators-only, and the store removes with the wallpaper; the settings app's previews keep
// one in each account, %LOCALAPPDATA%\AnimeLogon\storage\<id>.json, which the settings app removes
// once the wallpaper has left the library. Empty when the id is not one.
std::wstring PageStoragePath(const std::wstring &wallpaperId);
std::wstring UserPageStorageDir();
std::wstring UserPageStoragePath(const std::wstring &wallpaperId);

// wallpaper.ini: one `key = value` per line, unknown keys ignored. `type`, `width` and `height`
// are required, and for a video also `frame_rate` and `duration_ms`; for a web wallpaper `web_entry`,
// `web_files`, `web_bytes` and `web_origin`, and its width and height are its still picture's; for an HDR still
// `hdr = pq` and `hdr_peak` (1 to 10,000 nits); for an HDR video `hdr = pq` or `hlg` and `codec = av1` or `vp9`,
// which come together, and of 8192 pixels or fewer each way. `codec` on any other kind is refused; `hdr` on a kind
// that is neither is ignored.
// `why` says what was wrong.
std::wstring SerializeWallpaperInfo(const WallpaperInfo &info);
bool ParseWallpaperInfo(const std::wstring &text, WallpaperInfo *info, std::wstring *why = nullptr);

// audio.wav as the transcoder writes it: a 44-byte header (PCM, 48 kHz, 16-bit, stereo)
// followed by exactly the data it declares, and nothing else.
constexpr size_t kWavHeaderBytes = 44;
bool IsCanonicalWav(const uint8_t *header, size_t headerBytes, uint64_t fileBytes);
// Such a file around `bytes` of 48 kHz 16-bit stereo samples (whole frames). Empty when there are none
// or too many for a RIFF header.
std::vector<uint8_t> CanonicalWav(const uint8_t *pcm, size_t bytes);
// video.mp4 starts with an ftyp box.
bool LooksLikeMp4(const uint8_t *head, size_t headBytes);

// The wallpaper `id` names, with its file paths filled in: the built-in "default", or an entry
// of wallpapers\ whose wallpaper.ini parses and whose files are administrators-only
// (secure::IsTrusted).
bool LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *why = nullptr);

// The built-in wallpaper first, then the entries of wallpapers\ that load, oldest first.
std::vector<WallpaperInfo> ListWallpapers();

// wallpaper.ini of the bundled wallpaper, as install.exe writes it, given the SHA-256 of the video
// it carries (res/wallpapers/soft-hills.mp4). The size, frame rate and duration are that file's;
// a test reads them back from it.
WallpaperInfo BundledWallpaperInfo(const std::wstring &sha256);

}  // namespace animelogon
