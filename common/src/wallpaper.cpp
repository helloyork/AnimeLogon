#include "animelogon/wallpaper.h"

#include <windows.h>

#include <algorithm>
#include <cstring>

#include "animelogon/library.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/scenegraph.h"
#include "animelogon/webpak.h"
#include "animelogon/websettings.h"

namespace animelogon {
namespace {

constexpr size_t kMaxInfoBytes = 64 * 1024;
constexpr long long kMaxVideoSide = 16384;
// What video.exe decodes at most, each way (video/include/animelogon/videoprotocol.h kMaxSide).
constexpr int kMaxHdrSide = 8192;

// Keeps a name to one line, without control characters.
std::wstring OneLine(const std::wstring &text) {
    std::wstring out;
    for (wchar_t c : text) out += (c < 32 || c == 127) ? L' ' : c;
    return std::wstring(Trim(out));
}

bool IsLowerHex(std::wstring_view text, size_t digits) {
    if (text.size() != digits) return false;
    for (wchar_t c : text)
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
    return true;
}

bool IsDirectory(const std::wstring &path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

// The size of a payload file the overlay may read: administrators-only and not empty.
bool TrustedPayload(const std::wstring &path, uint64_t *bytes, std::wstring *why) {
    std::wstring reason;
    if (!secure::IsTrusted(path, &reason)) {
        *why = path.substr(path.find_last_of(L'\\') + 1) + L" " + reason;
        return false;
    }
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) ||
        !(data.nFileSizeHigh || data.nFileSizeLow)) {
        *why = path.substr(path.find_last_of(L'\\') + 1) + L" is missing or empty";
        return false;
    }
    *bytes += ((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    return true;
}

// A file of this machine's own beside an HDR video (wallpaper.h): its path when it is there, not empty and
// administrators-only, otherwise empty. One that is there but cannot be trusted is passed over, as if it were
// not: the video does without it, as on a machine that never made it.
std::wstring OptionalPayload(const std::wstring &path, uint64_t *bytes) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return {};
    std::wstring why;
    return TrustedPayload(path, bytes, &why) ? path : std::wstring();
}

bool LoadStored(const std::wstring &id, WallpaperInfo *info, std::wstring *why) {
    const std::wstring ini = WallpaperInfoPath(id);
    std::wstring reason;
    std::vector<uint8_t> raw;
    if (!secure::IsTrusted(ini, &reason)) return *why = L"wallpaper.ini " + reason, false;
    if (!secure::ReadFileBytes(ini, &raw, kMaxInfoBytes)) return *why = L"wallpaper.ini could not be read", false;
    std::string_view bytes((const char *)raw.data(), raw.size());
    if (bytes.size() >= 3 && bytes.substr(0, 3) == "\xEF\xBB\xBF") bytes.remove_prefix(3);
    WallpaperInfo w;
    if (!ParseWallpaperInfo(FromUtf8(bytes), &w, &reason)) return *why = L"wallpaper.ini " + reason, false;
    w.id = id;
    if (w.kind == WallpaperKind::Plugin) {
        // Its manifest, and the size of what the manifest lists. Before anything starts the plugin,
        // plugin::CheckInstalled holds plugin.xml to the hash recorded here and hashes its program.
        w.pluginPath = WallpaperDir(id) + L"\\" + plugin::kManifestName;
        if (!TrustedPayload(w.pluginPath, &w.bytes, why) ||
            !secure::ReadFileBytes(w.pluginPath, &raw, package::kMaxPluginManifestBytes))
            return false;
        plugin::Manifest m;
        if (!plugin::ParseManifest(std::string_view((const char *)raw.data(), raw.size()), &m, why)) return false;
        if (m.id != id || m.version != w.pluginVersion) return *why = L"plugin.xml and wallpaper.ini disagree", false;
        for (const plugin::File &f : m.files) w.bytes += f.bytes;
        for (const plugin::Layer &l : m.layers) {
            w.pluginLayers.push_back(l.id);
            w.pluginLayersBehind += l.behind;
        }
        w.pluginLayersReplace = m.layersReplace;
        w.imagePath = WallpaperDir(id) + L"\\" + plugin::kStillName;
        if (!TrustedPayload(w.imagePath, &w.bytes, why)) return false;
    }
    if (w.kind == WallpaperKind::Scene) {
        w.scenePath = WallpaperDir(id) + L"\\scene.xml";
        w.imagePath = WallpaperDir(id) + L"\\still.bmp";
        if (!TrustedPayload(w.scenePath, &w.bytes, why) || !TrustedPayload(w.imagePath, &w.bytes, why) ||
            !secure::ReadFileBytes(w.scenePath, &raw, scenegraph::kMaxTextBytes)) return false;
        const std::string_view text((const char *)raw.data(), raw.size());
        if (scenegraph::FormatOf(text) == 1) {
            // The first scene format is no longer played: its still picture is all that is shown.
            w.sceneLegacy = true;
            w.sceneVideo = w.hasAudio = false;
        } else {
            scenegraph::Document d;
            if (!scenegraph::Parse(text, scenegraph::Mode::Stored, &d, why)) return false;
            bool video = false;
            for (const auto &a : d.assets) video = video || a.kind == scenegraph::AssetKind::Video;
            if (w.sceneVideo != video) return *why = L"scene video and metadata disagree", false;
            for (const auto &name : scenegraph::LibraryFiles(d)) {
                if (name == L"video.mp4") continue;
                std::wstring p = WallpaperDir(id) + L"\\" + name;
                std::replace(p.begin(), p.end(), L'/', L'\\');
                if (!TrustedPayload(p, &w.bytes, why)) return false;
            }
        }
    }
    if (w.kind == WallpaperKind::Web) {
        // The pack is checked whole only where it is opened (webpak::ReadIndex): here its length,
        // which wallpaper.ini records, and its settings, which the settings app shows.
        w.webPakPath = WallpaperWebPakPath(id);
        w.webSettingsPath = WallpaperWebSettingsPath(id);
        w.imagePath = WallpaperStillPath(id);
        const uint64_t before = w.bytes;
        if (!TrustedPayload(w.webPakPath, &w.bytes, why)) return false;
        if (w.bytes - before != w.webBytes) return *why = L"web.pak and wallpaper.ini disagree", false;
        if (!TrustedPayload(w.webSettingsPath, &w.bytes, why) || !TrustedPayload(w.imagePath, &w.bytes, why) ||
            !secure::ReadFileBytes(w.webSettingsPath, &raw, websettings::kMaxBytes))
            return false;
        websettings::Document d;
        if (!websettings::Parse(std::string_view((const char *)raw.data(), raw.size()), &d, &reason))
            return *why = L"settings.xml " + reason, false;
    }
    if (w.kind == WallpaperKind::Image && !w.hdr.empty()) {
        // An HDR still: what an SDR picture of it is drawn from is its still.bmp.
        w.hdrPath = WallpaperHdrImagePath(id);
        w.imagePath = WallpaperStillPath(id);
        if (!TrustedPayload(w.hdrPath, &w.bytes, why) || !TrustedPayload(w.imagePath, &w.bytes, why)) return false;
    } else if (w.kind == WallpaperKind::Image) {
        w.imagePath = WallpaperImagePath(id);
        if (!TrustedPayload(w.imagePath, &w.bytes, why)) return false;
    } else if (HdrVideoOf(w) != HdrTransfer::None) {
        w.hdrVideoPath = WallpaperHdrVideoPath(id);
        if (!TrustedPayload(w.hdrVideoPath, &w.bytes, why)) return false;
        if (w.hasAudio) {
            w.audioPath = WallpaperAudioPath(id);
            if (!TrustedPayload(w.audioPath, &w.bytes, why)) return false;
        }
        w.fallbackPath = OptionalPayload(WallpaperFallbackPath(id), &w.bytes);
        w.stillPath = OptionalPayload(WallpaperStillPath(id), &w.bytes);
        w.imagePath = w.stillPath;
    } else if (w.kind == WallpaperKind::Video || w.sceneVideo) {
        w.videoPath = WallpaperVideoPath(id);
        if (!TrustedPayload(w.videoPath, &w.bytes, why)) return false;
        if (w.hasAudio) {
            w.audioPath = WallpaperAudioPath(id);
            if (!TrustedPayload(w.audioPath, &w.bytes, why)) return false;
        }
    }
    *info = std::move(w);
    return true;
}

WallpaperInfo BuiltIn() {
    WallpaperInfo w;
    w.id = kDefaultWallpaper;
    w.kind = WallpaperKind::Image;
    w.name = L"默认背景";
    w.sourceName = L"AnimeLogon";
    w.builtIn = true;
    return w;
}

}  // namespace

bool IsWallpaperId(std::wstring_view id) { return IsLowerHex(id, 16); }

bool IsWallpaperRef(std::wstring_view ref) {
    return ref == kDefaultWallpaper || ref == kNoWallpaper || IsWallpaperId(ref);
}

std::wstring NewWallpaperId() {
    for (;;) {
        std::wstring id = RandomHex(8);
        if (id != kBundledWallpaper) return id;
    }
}

std::wstring WallpapersDir() { return library::Dir() + L"\\wallpapers"; }
std::wstring WallpaperDir(const std::wstring &id) { return WallpapersDir() + L"\\" + id; }
std::wstring WallpaperInfoPath(const std::wstring &id) { return WallpaperDir(id) + L"\\wallpaper.ini"; }
std::wstring WallpaperVideoPath(const std::wstring &id) { return WallpaperDir(id) + L"\\video.mp4"; }
std::wstring WallpaperAudioPath(const std::wstring &id) { return WallpaperDir(id) + L"\\audio.wav"; }
std::wstring WallpaperImagePath(const std::wstring &id) { return WallpaperDir(id) + L"\\image.bmp"; }
std::wstring WallpaperStillPath(const std::wstring &id) { return WallpaperDir(id) + L"\\still.bmp"; }
std::wstring WallpaperHdrImagePath(const std::wstring &id) { return WallpaperDir(id) + L"\\image.dds"; }
std::wstring WallpaperHdrVideoPath(const std::wstring &id) { return WallpaperDir(id) + L"\\hdr.mp4"; }
std::wstring WallpaperFallbackPath(const std::wstring &id) { return WallpaperDir(id) + L"\\fallback.mp4"; }
std::wstring WallpaperWebPakPath(const std::wstring &id) { return WallpaperDir(id) + L"\\web.pak"; }
std::wstring WallpaperWebSettingsPath(const std::wstring &id) { return WallpaperDir(id) + L"\\settings.xml"; }

std::wstring StillsDir() { return library::Dir() + L"\\stills"; }

std::wstring PageStoragePath(const std::wstring &wallpaperId) {
    return IsWallpaperId(wallpaperId) ? library::Dir() + L"\\storage\\" + wallpaperId + L".json" : std::wstring();
}
std::wstring UserPageStorageDir() { return paths::UserDataDir() + L"\\storage"; }
std::wstring UserPageStoragePath(const std::wstring &wallpaperId) {
    return IsWallpaperId(wallpaperId) ? UserPageStorageDir() + L"\\" + wallpaperId + L".json" : std::wstring();
}

std::wstring SceneStillPath(const std::wstring &themeId, const std::wstring &wallpaperId,
                            const std::map<std::wstring, std::wstring> &values, const std::wstring &shape) {
    if ((values.empty() && shape.empty()) || !IsThemeId(themeId) || !IsWallpaperId(wallpaperId)) return {};
    // The first line is bumped when the same values would draw a different picture. Without a shape the key is what
    // it always was, so that the stills drawn already keep their names.
    std::string key = "1\n" + ToUtf8(wallpaperId);
    for (const auto &[name, value] : values) key += "\n" + ToUtf8(name) + "=" + ToUtf8(value);
    if (!shape.empty()) key += "\nshape " + ToUtf8(shape);
    const std::wstring hash = Sha256Of(key.data(), key.size());
    if (hash.size() < 16) return {};
    return StillsDir() + L"\\" + themeId + L"-" + hash.substr(0, 16) + L".bmp";
}

std::vector<std::wstring> SceneStillParts(const std::wstring &themeId, const std::wstring &wallpaperId,
                                          const std::map<std::wstring, std::wstring> &values, const std::vector<std::wstring> &layers,
                                          const std::wstring &shape) {
    if (layers.empty() || !IsThemeId(themeId) || !IsWallpaperId(wallpaperId)) return {};
    // The first line is bumped when the same would draw different pictures.
    std::string key = "parts 1\n" + ToUtf8(wallpaperId);
    for (const std::wstring &layer : layers) key += "\n" + ToUtf8(layer);
    for (const auto &[name, value] : values) key += "\n" + ToUtf8(name) + "=" + ToUtf8(value);
    if (!shape.empty()) key += "\nshape " + ToUtf8(shape);
    const std::wstring hash = Sha256Of(key.data(), key.size());
    if (hash.size() < 16) return {};
    std::vector<std::wstring> parts;
    for (size_t i = 0; i <= layers.size(); ++i)
        parts.push_back(StillsDir() + L"\\" + themeId + L"-" + hash.substr(0, 16) + Format(L"-%zu.bmp", i));
    return parts;
}

std::wstring PluginStillPath(const std::wstring &themeId, const std::wstring &wallpaperId, const std::wstring &version,
                             long revision, const std::map<std::wstring, std::wstring> &values) {
    if (!IsThemeId(themeId) || !IsWallpaperId(wallpaperId)) return {};
    std::string key = "plugin 1\n" + ToUtf8(wallpaperId) + "\n" + ToUtf8(version) + "\n" + std::to_string(revision);
    // Where the theme puts the plugin's parts is left out: parts are only on the sign-in screen
    // (plugin.h AllowsParts), which no still shows, so moving one draws no new still. A contract that
    // lets parts on the lock screen names stills by theirs.
    for (const auto &[name, value] : values)
        if (!plugin::IsPartKey(name)) key += "\n" + ToUtf8(name) + "=" + ToUtf8(value);
    const std::wstring hash = Sha256Of(key.data(), key.size());
    if (hash.size() < 16) return {};
    return StillsDir() + L"\\" + themeId + L"-" + hash.substr(0, 16) + L".bmp";
}

std::vector<std::wstring> PluginStillCovers(const std::wstring &still, size_t layers) {
    std::vector<std::wstring> covers;
    const size_t dot = still.find_last_of(L'.');
    if (dot == std::wstring::npos) return covers;
    for (uint32_t n = 0; n < pluginipc::CoversOf((uint32_t)std::min<size_t>(layers, pluginipc::kLayerSlots)); ++n)
        covers.push_back(still.substr(0, dot) + (n ? L"-cover2" : L"-cover") + still.substr(dot));
    return covers;
}

std::wstring WebStillPath(const std::wstring &themeId, const std::wstring &wallpaperId,
                          const std::map<std::wstring, std::wstring> &values) {
    if (values.empty() || !IsThemeId(themeId) || !IsWallpaperId(wallpaperId)) return {};
    // The first line is bumped when the same values would draw a different picture.
    std::string key = "web 1\n" + ToUtf8(wallpaperId);
    for (const auto &[name, value] : values) key += "\n" + ToUtf8(name) + "=" + ToUtf8(value);
    const std::wstring hash = Sha256Of(key.data(), key.size());
    if (hash.size() < 16) return {};
    return StillsDir() + L"\\" + themeId + L"-" + hash.substr(0, 16) + L".bmp";
}

std::wstring SerializeWallpaperInfo(const WallpaperInfo &w) {
    const bool video = w.kind == WallpaperKind::Video || (w.kind == WallpaperKind::Scene && w.sceneVideo);
    std::wstring out = Format(L"type = %s\r\nname = %s\r\nsource = %s\r\nimported = %s\r\nwidth = %d\r\nheight = %d\r\n",
                              w.kind == WallpaperKind::Plugin ? L"plugin" : w.kind == WallpaperKind::Scene ? L"scene"
                              : w.kind == WallpaperKind::Web ? L"web" : video ? L"video" : L"image",
                              OneLine(w.name).c_str(), OneLine(w.sourceName).c_str(), OneLine(w.importedAt).c_str(), w.width, w.height);
    if (w.kind == WallpaperKind::Plugin) {
        out += Format(L"plugin_version = %s\r\ncontract = %d\r\n", OneLine(w.pluginVersion).c_str(), w.pluginContract);
        if (w.pluginCoverGain != 1.0f || w.pluginCoverOffset != 0.0f)
            out += Format(L"plugin_cover = %g %g\r\n", w.pluginCoverGain, w.pluginCoverOffset);
    }
    if (video)
        out += Format(L"frame_rate = %u/%u\r\nduration_ms = %lld\r\naudio = %s\r\n", w.frameRateNum, w.frameRateDen,
                      w.durationMs, w.hasAudio ? L"true" : L"false");
    if (HdrVideoOf(w) != HdrTransfer::None && w.codec != HdrCodec::None)
        out += Format(L"hdr = %s\r\ncodec = %s\r\n", w.hdr.c_str(), w.codec == HdrCodec::Av1 ? L"av1" : L"vp9");
    if (w.kind == WallpaperKind::Image && !w.hdr.empty()) out += Format(L"hdr = %s\r\nhdr_peak = %d\r\n", w.hdr.c_str(), w.hdrPeak);
    if (w.kind == WallpaperKind::Scene) out += std::wstring(L"video = ") + (w.sceneVideo ? L"true\r\n" : L"false\r\n");
    if (w.kind == WallpaperKind::Scene && w.sceneTrialWidth > 0)
        out += Format(L"scene_trial_width = %d\r\nscene_trial_height = %d\r\nscene_fps = %d\r\nscene_scale = %d\r\nscene_p95_us = %d\r\n",
            w.sceneTrialWidth,w.sceneTrialHeight,w.sceneFps,w.sceneScale,w.sceneP95Us);
    if (w.kind == WallpaperKind::Web)
        out += Format(L"web_entry = %s\r\nweb_files = %u\r\nweb_bytes = %llu\r\nweb_origin = %s\r\n", OneLine(w.webEntry).c_str(),
                      w.webFiles, (unsigned long long)w.webBytes, OneLine(w.webOrigin).c_str());
    if (!w.sha256.empty()) out += L"sha256 = " + w.sha256 + L"\r\n";
    return out;
}

bool ParseWallpaperInfo(const std::wstring &text, WallpaperInfo *info, std::wstring *why) {
    auto fail = [&](const wchar_t *what) {
        if (why) *why = what;
        return false;
    };
    WallpaperInfo w;
    bool haveType = false, haveWidth = false, haveHeight = false, haveRate = false, haveDuration = false;
    bool badHash = false;
    bool badTier = false;
    bool haveHdr = false, haveCodec = false, badCodec = false, badPeak = false;
    std::wstring type;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        const std::wstring_view line = Trim(std::wstring_view(text).substr(start, end - start));
        start = end + 1;
        const size_t eq = line.find(L'=');
        if (line.empty() || line[0] == L'#' || eq == std::wstring_view::npos) continue;
        const std::wstring_view key = Trim(line.substr(0, eq));
        const std::wstring_view value = Trim(line.substr(eq + 1));
        long long n = 0;
        if (key == L"type") type = value, haveType = true;
        else if (key == L"name") w.name = OneLine(std::wstring(value));
        else if (key == L"source") w.sourceName = OneLine(std::wstring(value));
        else if (key == L"imported") w.importedAt = OneLine(std::wstring(value));
        else if (key == L"width" && ParseInt(value, &n) && n > 0 && n <= kMaxVideoSide) w.width = (int)n, haveWidth = true;
        else if (key == L"height" && ParseInt(value, &n) && n > 0 && n <= kMaxVideoSide) w.height = (int)n, haveHeight = true;
        else if (key == L"duration_ms" && ParseInt(value, &n) && n > 0) w.durationMs = n, haveDuration = true;
        else if (key == L"audio") w.hasAudio = value == L"true";
        else if (key == L"codec") {
            haveCodec = true;
            if (value == L"av1") w.codec = HdrCodec::Av1;
            else if (value == L"vp9") w.codec = HdrCodec::Vp9;
            else badCodec = true;
        }
        else if (key == L"video") w.sceneVideo = value == L"true";
        else if (key == L"scene_trial_width" || key == L"scene_trial_height" || key == L"scene_fps" || key == L"scene_scale" || key == L"scene_p95_us") {
            if (!ParseInt(value,&n)) badTier = true;
            else if (key == L"scene_trial_width" || key == L"scene_trial_height") {
                if (n <= 0 || n > 16384) badTier = true;
                else (key == L"scene_trial_width" ? w.sceneTrialWidth : w.sceneTrialHeight) = (int)n;
            } else if (key == L"scene_fps") {
                if (n != 0 && n != 30 && n != 60) badTier = true; else w.sceneFps = (int)n;
            } else if (key == L"scene_scale") {
                if (n < 50 || n > 100) badTier = true; else w.sceneScale = (int)n;
            } else {
                if (n < 0 || n > 10000000) badTier = true; else w.sceneP95Us = (int)n;
            }
        }
        else if (key == L"plugin_version") w.pluginVersion = value;
        else if (key == L"plugin_cover") {
            float gain = 0, offset = 0;
            if (swscanf_s(std::wstring(value).c_str(), L"%f %f", &gain, &offset) == 2 && gain > 0 && gain <= 1 && offset >= -64 && offset <= 64)
                w.pluginCoverGain = gain, w.pluginCoverOffset = offset;
        }
        else if (key == L"contract" && ParseInt(value, &n) && n > 0 && n <= 1000000) w.pluginContract = (int)n;
        else if (key == L"web_entry") w.webEntry = value;
        else if (key == L"web_files" && ParseInt(value, &n) && n > 0 && n <= webpak::kMaxFiles) w.webFiles = (uint32_t)n;
        else if (key == L"web_bytes" && ParseInt(value, &n) && n > webpak::kHeaderBytes && (uint64_t)n <= webpak::kMaxBytes)
            w.webBytes = (uint64_t)n;
        else if (key == L"web_origin") w.webOrigin = value;
        else if (key == L"hdr") w.hdr = value, haveHdr = true;
        else if (key == L"hdr_peak") badPeak = !ParseInt(value, &n) || n < 1 || n > 10000, w.hdrPeak = badPeak ? 0 : (int)n;
        else if (key == L"sha256") {
            badHash = !IsLowerHex(value, 64);
            if (!badHash) w.sha256 = value;
        } else if (key == L"frame_rate") {
            const size_t slash = value.find(L'/');
            long long num = 0, den = 0;
            if (slash != std::wstring_view::npos && ParseInt(value.substr(0, slash), &num) &&
                ParseInt(value.substr(slash + 1), &den) && num > 0 && den > 0 && num <= 1000000 && den <= 1000000) {
                w.frameRateNum = (unsigned)num;
                w.frameRateDen = (unsigned)den;
                haveRate = true;
            }
        }
    }
    if (!haveType) return fail(L"has no type");
    if (type == L"image") w.kind = WallpaperKind::Image;
    else if (type == L"video") w.kind = WallpaperKind::Video;
    else if (type == L"scene") w.kind = WallpaperKind::Scene;
    else if (type == L"plugin") w.kind = WallpaperKind::Plugin;
    else if (type == L"web") w.kind = WallpaperKind::Web;
    else return fail(L"has an unknown type");
    if (!haveWidth || !haveHeight) return fail(L"has no valid width and height");
    if (badHash) return fail(L"has a bad sha256");
    // An HDR video says both how its light is encoded and what codes it; nothing else says what codes it, and only an
    // image (an HDR still, below) reads `hdr` as well.
    if (badCodec || (haveCodec && w.kind != WallpaperKind::Video)) return fail(L"has a bad HDR description");
    if (w.kind == WallpaperKind::Video) {
        if (haveHdr != haveCodec || (haveHdr && w.hdr != L"pq" && w.hdr != L"hlg")) return fail(L"has a bad HDR description");
        if (haveHdr && (w.width > kMaxHdrSide || w.height > kMaxHdrSide)) return fail(L"describes an HDR video that is too large");
        w.hdrPeak = 0;
    } else if (w.kind != WallpaperKind::Image) {
        w.hdr.clear(), w.hdrPeak = 0;
    }
    if (!haveCodec) w.codec = HdrCodec::None;
    if (w.kind == WallpaperKind::Plugin) {
        // A plugin draws itself: none of the video's or scene's fields apply.
        if (!plugin::IsVersion(w.pluginVersion) || !w.pluginContract) return fail(L"has no valid plugin version and contract");
        WallpaperInfo p;
        p.kind = w.kind, p.name = w.name, p.sourceName = w.sourceName, p.importedAt = w.importedAt;
        p.width = w.width, p.height = w.height, p.sha256 = w.sha256;
        p.pluginVersion = w.pluginVersion, p.pluginContract = w.pluginContract;
        p.pluginCoverGain = w.pluginCoverGain, p.pluginCoverOffset = w.pluginCoverOffset;
        *info = std::move(p);
        return true;
    }
    w.pluginVersion.clear();
    w.pluginContract = 0;
    if (w.kind == WallpaperKind::Web) {
        // A page draws itself: none of the video's or scene's fields apply. Its size is its still's.
        if (!webpak::IsPath(ToUtf8(w.webEntry)) || !w.webFiles || !w.webBytes ||
            (w.webOrigin != kWebFromWallpaperEngine && w.webOrigin != kWebFromFolder))
            return fail(L"has no valid web page, files, size and origin");
        if (w.width > kMaxImageSide || w.height > kMaxImageSide) return fail(L"describes a still that is too large");
        WallpaperInfo p;
        p.kind = w.kind, p.name = w.name, p.sourceName = w.sourceName, p.importedAt = w.importedAt;
        p.width = w.width, p.height = w.height, p.sha256 = w.sha256;
        p.webEntry = w.webEntry, p.webFiles = w.webFiles, p.webBytes = w.webBytes, p.webOrigin = w.webOrigin;
        *info = std::move(p);
        return true;
    }
    w.webEntry.clear(), w.webOrigin.clear();
    w.webFiles = 0, w.webBytes = 0;
    if (w.kind == WallpaperKind::Scene && (badTier || (w.sceneTrialWidth == 0) != (w.sceneTrialHeight == 0) ||
        (uint64_t)w.sceneTrialWidth*w.sceneTrialHeight > 64*1024*1024)) return fail(L"has an invalid scene trial profile");
    // An HDR still says how bright it is; nothing else is one.
    if (w.kind == WallpaperKind::Image && !w.hdr.empty() && (w.hdr != L"pq" || badPeak || !w.hdrPeak)) return fail(L"has no valid hdr and hdr_peak");
    if (w.kind == WallpaperKind::Image || (w.kind == WallpaperKind::Scene && !w.sceneVideo)) {
        if (w.width > kMaxImageSide || w.height > kMaxImageSide) return fail(L"describes an image that is too large");
        w.frameRateNum = 0;
        w.frameRateDen = 1;
        w.durationMs = 0;
        w.hasAudio = false;
        w.sceneVideo = false;
    } else if (!haveRate || !haveDuration) {
        return fail(L"has no valid frame rate and duration");
    }
    if (w.kind != WallpaperKind::Scene) w.sceneVideo = false;
    *info = std::move(w);
    return true;
}

bool IsCanonicalWav(const uint8_t *h, size_t headerBytes, uint64_t fileBytes) {
    if (!h || headerBytes < kWavHeaderBytes || fileBytes <= kWavHeaderBytes || fileBytes - 8 > 0xFFFFFFFFull)
        return false;
    const auto u16 = [&](size_t at) { return (uint32_t)h[at] | ((uint32_t)h[at + 1] << 8); };
    const auto u32 = [&](size_t at) { return u16(at) | (u16(at + 2) << 16); };
    const uint64_t data = fileBytes - kWavHeaderBytes;
    return !memcmp(h, "RIFF", 4) && u32(4) == fileBytes - 8 && !memcmp(h + 8, "WAVEfmt ", 8) && u32(16) == 16 &&
           u16(20) == 1 && u16(22) == 2 && u32(24) == 48000 && u32(28) == 48000 * 4 && u16(32) == 4 &&
           u16(34) == 16 && !memcmp(h + 36, "data", 4) && u32(40) == data && data % 4 == 0;
}

std::vector<uint8_t> CanonicalWav(const uint8_t *pcm, size_t bytes) {
    if (!pcm || !bytes || bytes % 4 || bytes > 0xFFFFFFFFull - kWavHeaderBytes) return {};
    std::vector<uint8_t> out(kWavHeaderBytes + bytes);
    uint8_t *h = out.data();
    const auto put16 = [&](size_t at, uint32_t v) { h[at] = (uint8_t)v; h[at + 1] = (uint8_t)(v >> 8); };
    const auto put32 = [&](size_t at, uint32_t v) { put16(at, v & 0xFFFF); put16(at + 2, v >> 16); };
    memcpy(h, "RIFF", 4);
    put32(4, (uint32_t)(out.size() - 8));
    memcpy(h + 8, "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);
    put16(22, 2);
    put32(24, 48000);
    put32(28, 48000 * 4);
    put16(32, 4);
    put16(34, 16);
    memcpy(h + 36, "data", 4);
    put32(40, (uint32_t)bytes);
    memcpy(h + kWavHeaderBytes, pcm, bytes);
    return out;
}

bool LooksLikeMp4(const uint8_t *h, size_t n) {
    if (!h || n < 12) return false;
    const uint32_t size = ((uint32_t)h[0] << 24) | ((uint32_t)h[1] << 16) | ((uint32_t)h[2] << 8) | h[3];
    return !memcmp(h + 4, "ftyp", 4) && size >= 12 && size <= 4096;
}

bool LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *why) {
    std::wstring reason;
    if (id == kDefaultWallpaper) {
        *info = BuiltIn();
        return true;
    }
    if (!IsWallpaperId(id)) reason = L"not a wallpaper id";
    else if (!IsDirectory(WallpaperDir(id))) reason = L"no such wallpaper";
    else if (LoadStored(id, info, &reason)) return true;
    if (why) *why = reason;
    return false;
}

std::vector<WallpaperInfo> ListWallpapers() {
    std::vector<WallpaperInfo> out{BuiltIn()};
    auto byAge = [](const WallpaperInfo &a, const WallpaperInfo &b) { return a.importedAt < b.importedAt; };
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((WallpapersDir() + L"\\*").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                !IsWallpaperId(fd.cFileName))
                continue;
            WallpaperInfo w;
            std::wstring why;
            if (LoadStored(fd.cFileName, &w, &why)) out.push_back(std::move(w));
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    std::sort(out.begin() + 1, out.end(), byAge);
    return out;
}

WallpaperInfo BundledWallpaperInfo(const std::wstring &sha256) {
    WallpaperInfo w;
    w.id = kBundledWallpaper;
    w.kind = WallpaperKind::Video;
    // The settings app shows its own translation of this name (Library::WallpaperName).
    w.name = L"柔和层峦";
    w.sourceName = L"soft-hills.mp4";
    // Older than anything imported, so it lists first after the built-in wallpaper.
    w.importedAt = L"2026-11-14T00:00:00";
    w.width = 2560;
    w.height = 1440;
    w.frameRateNum = 60;
    w.frameRateDen = 1;
    w.durationMs = 40000;
    w.hasAudio = false;
    w.sha256 = sha256;
    return w;
}

}  // namespace animelogon
