#include "store.h"

#include <algorithm>
#include <cstring>
#include <set>

#include "animelogon/alc.h"
#include "animelogon/bitmap.h"
#include "animelogon/componentdata.h"
#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/hdrstill.h"
#include "animelogon/image.h"
#include "animelogon/library.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallhealth.h"
#include "animelogon/wallpaper.h"
#include "animelogon/scenegraph.h"
#include "animelogon/texture.h"
#include "animelogon/package.h"
#include "animelogon/webpak.h"
#include "animelogon/websettings.h"

#include "commit.h"
#include "fonts.h"
#include "mp4copy.h"

using namespace animelogon;

namespace store {
namespace {

constexpr size_t kMaxIniBytes = 64 * 1024;
constexpr size_t kMaxXmlBytes = 64 * 1024;

constexpr const wchar_t *kInfoName = L"wallpaper.ini";
constexpr const wchar_t *kVideoName = L"video.mp4";
constexpr const wchar_t *kAudioName = L"audio.wav";
// An HDR video's (wallpaper.h): the video, and what this machine shows where video.exe cannot play it.
constexpr const wchar_t *kHdrName = L"hdr.mp4";
constexpr const wchar_t *kFallbackName = L"fallback.mp4";
constexpr const wchar_t *kImageName = L"image.bmp";
constexpr const wchar_t *kHdrImageName = L"image.dds";
constexpr const wchar_t *kWebPakName = L"web.pak";
constexpr const wchar_t *kWebSettingsName = L"settings.xml";
constexpr const wchar_t *kStillName = L"still.bmp";
constexpr const wchar_t *kComponentName = L"component.xml";
constexpr const wchar_t *kThemeName = L"theme.xml";
constexpr const wchar_t *kWallpaperDirName = L"wallpaper";
constexpr const wchar_t *kComponentsDirName = L"components";
constexpr const wchar_t *kMusicDirName = L"music";
constexpr const wchar_t *kFontsDirName = L"fonts";
constexpr const wchar_t *kPicturesDirName = L"pictures";
constexpr const wchar_t *kLayersDirName = L"layers";
constexpr const wchar_t *kGreetingDirName = L"greeting";

class Disk_ : public Target {
public:
    std::wstring Root() const override { return library::Dir(); }
    bool Ready(std::wstring *why) const override { return secure::IsTrustedDirectory(library::Dir(), why); }
    bool Trusted(const std::wstring &file, std::wstring *why) const override { return secure::IsTrusted(file, why); }
    DWORD MakeDirectory(const std::wstring &dir) const override { return secure::SecureDirectory(dir); }
    DWORD WriteBytes(const std::wstring &file, const void *bytes, size_t size) const override {
        return secure::WriteBytes(file, bytes, size);
    }
    DWORD WriteProgram(const std::wstring &file, const void *bytes, size_t size) const override {
        return secure::WriteBytes(file, bytes, size, secure::kProgramFileSddl);
    }
    DWORD CopyInto(HANDLE source, const std::wstring &file) const override { return secure::CopyInto(source, file); }
    DWORD RemoveTree(const std::wstring &dir) const override { return secure::RemoveTree(dir); }
};

class Handle {
public:
    Handle() = default;
    explicit Handle(HANDLE h) : h_(h) {}
    ~Handle() { Reset(); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    Handle(Handle &&o) noexcept : h_(o.h_) { o.h_ = INVALID_HANDLE_VALUE; }
    Handle &operator=(Handle &&o) noexcept {
        if (this != &o) {
            Reset();
            h_ = o.h_;
            o.h_ = INVALID_HANDLE_VALUE;
        }
        return *this;
    }
    explicit operator bool() const { return h_ != INVALID_HANDLE_VALUE && h_ != nullptr; }
    HANDLE get() const { return h_; }

private:
    void Reset() {
        if (*this) CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

bool Fail(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool IsHex16(const std::wstring &id) {
    if (id.size() != 16) return false;
    for (wchar_t c : id)
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
    return true;
}

std::wstring Leaf(const std::wstring &path) { return path.substr(path.find_last_of(L'\\') + 1); }

// A staged file, opened once: no link, a single name, and no writer while it is open.
Handle OpenSource(const std::wstring &path, std::wstring *why) {
    std::wstring reason;
    HANDLE h = secure::OpenPlainFile(path, &reason);
    if (h == INVALID_HANDLE_VALUE) *why = Leaf(path) + L" " + reason;
    return Handle(h);
}

bool Rewind(HANDLE h) {
    LARGE_INTEGER zero{};
    return SetFilePointerEx(h, zero, nullptr, FILE_BEGIN) != FALSE;
}

uint64_t SizeOf(HANDLE h) {
    LARGE_INTEGER size{};
    return GetFileSizeEx(h, &size) ? (uint64_t)size.QuadPart : 0;
}

// The first `size` bytes, leaving the position at the start.
bool ReadHead(HANDLE h, uint8_t *head, DWORD size) {
    DWORD got = 0;
    const bool ok = Rewind(h) && ReadFile(h, head, size, &got, nullptr) && got == size;
    return Rewind(h) && ok;
}

std::string_view WithoutBom(const std::vector<uint8_t> &bytes) {
    std::string_view text((const char *)bytes.data(), bytes.size());
    if (text.size() >= 3 && text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    return text;
}

// Refuses unless `dir` holds exactly these files and directories (names compared without
// case, as the file system does) and nothing in it is a link.
bool HoldsExactly(const std::wstring &dir, std::vector<std::wstring> files, std::vector<std::wstring> dirs,
                  std::wstring *why) {
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return Fail(why, Leaf(dir) + L" cannot be listed");
    bool ok = true;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            ok = Fail(why, name + L" is a link");
            break;
        }
        std::vector<std::wstring> &expected = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? dirs : files;
        const auto it = std::find_if(expected.begin(), expected.end(),
                                     [&](const std::wstring &e) { return EqualsNoCase(e, name); });
        if (it == expected.end()) {
            ok = Fail(why, Leaf(dir) + L"\\" + name + L" should not be there");
            break;
        }
        expected.erase(it);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    if (!ok) return false;
    if (!files.empty()) return Fail(why, Leaf(dir) + L"\\" + files.front() + L" is missing");
    if (!dirs.empty()) return Fail(why, Leaf(dir) + L"\\" + dirs.front() + L" is missing");
    return true;
}

// Subdirectories of `dir` whose names are 16 hex digits, in order.
std::vector<std::wstring> Entries(const std::wstring &dir) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return out;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
            IsHex16(fd.cFileName))
            out.push_back(fd.cFileName);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    std::sort(out.begin(), out.end());
    return out;
}

// --- reading what was staged ---------------------------------------------------------------

struct StagedWallpaper {
    WallpaperInfo info;  // as staged, with sha256 computed from the payload
    Handle video, audio, image;
    std::string sceneXml;
    std::vector<std::pair<std::wstring, Handle>> sceneFiles;
    Handle pak, still;        // a web wallpaper's web.pak and still.bmp; an HDR still's or HDR video's still.bmp
    Handle hdrImage;          // an HDR still's image.dds
    std::string settingsXml;  // and its settings.xml, written afresh
    Handle hdr, fallback;     // an HDR video's hdr.mp4, and this machine's SDR copy of it
};

// A web wallpaper: wallpaper.ini, web.pak, settings.xml and still.bmp, and nothing else. The pack's
// index is checked here as the logon screen checks it before handing the pack to web.exe, and the
// page wallpaper.ini names must be in it; how many files it holds and how long it is are taken from
// the index, never from the staging. The pages themselves are not read: only web.exe reads them,
// inside its sandbox.
bool ReadStagedWeb(const std::wstring &dir, WallpaperInfo *info, StagedWallpaper *w, Sha256 *hash, std::wstring *why) {
    if (!HoldsExactly(dir, {kInfoName, kWebPakName, kWebSettingsName, kStillName}, {}, why)) return false;
    w->pak = OpenSource(dir + L"\\" + kWebPakName, why);
    if (!w->pak) return false;
    webpak::Index index;
    std::wstring reason;
    if (!webpak::ReadIndex(w->pak.get(), &index, &reason)) return Fail(why, reason);
    const webpak::Entry *page = webpak::Find(index, ToUtf8(info->webEntry));
    const std::wstring ext = info->webEntry.substr(info->webEntry.find_last_of(L'.') + 1);
    if (!page || !(EqualsNoCase(ext, L"html") || EqualsNoCase(ext, L"htm"))) return Fail(why, L"web.pak holds no page " + info->webEntry);
    info->webEntry = FromUtf8(page->path);
    info->webFiles = (uint32_t)index.entries.size();
    info->webBytes = index.bytes;
    // Reading the index moved the handle's position (a positioned ReadFile on a synchronous handle
    // does): the whole pack is hashed, and later copied, from its start.
    if (!Rewind(w->pak.get()) || !hash->UpdateFromHandle(w->pak.get()) || !Rewind(w->pak.get()))
        return Fail(why, L"web.pak cannot be read");

    std::vector<uint8_t> bytes;
    {
        Handle settings = OpenSource(dir + L"\\" + kWebSettingsName, why);
        if (!settings) return false;
        if (!secure::ReadHandleBytes(settings.get(), &bytes, websettings::kMaxBytes)) return Fail(why, L"settings.xml cannot be read");
    }
    websettings::Document d;
    if (!websettings::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &d, &reason))
        return Fail(why, L"settings.xml " + reason);
    w->settingsXml = websettings::Write(d);

    w->still = OpenSource(dir + L"\\" + kStillName, why);
    if (!w->still) return false;
    uint8_t head[bitmap::kHeaderBytes];
    int width = 0, height = 0;
    if (!ReadHead(w->still.get(), head, sizeof(head)) || !bitmap::ReadSize(head, sizeof(head), SizeOf(w->still.get()), &width, &height))
        return Fail(why, L"still.bmp is not a canonical bitmap");
    if (width != info->width || height != info->height)
        return Fail(why, Format(L"still.bmp is %dx%d but wallpaper.ini says %dx%d", width, height, info->width, info->height));
    return true;
}

// Whether `video` is an MP4 exactly as the settings app writes one, every parameter set and slice header in
// it within what the logon screen takes (mp4copy.h), which decodes it as SYSTEM. Leaves it at its start.
bool CheckVideo(HANDLE video, int *width, int *height, std::wstring *why) {
    std::wstring problem;
    if (mp4copy::Check(video, width, height, &problem) && Rewind(video)) return true;
    return Fail(why, problem.empty() ? L"video.mp4 cannot be read" : problem);
}

// Whether anything named `file` is in `dir`: what to expect there. HoldsExactly then refuses it if it is a link
// or a directory.
bool HasStaged(const std::wstring &dir, const wchar_t *file) {
    const DWORD a = GetFileAttributesW((dir + L"\\" + file).c_str());
    return a != INVALID_FILE_ATTRIBUTES;
}

// An HDR video (wallpaper.h): wallpaper.ini, hdr.mp4 and audio.wav when it has sound; and, made on this machine
// and not part of what the wallpaper is, fallback.mp4 and still.bmp when there are. hdr.mp4 is checked box by box
// and frame by frame as Writer lays one out (mp4copy.h CheckHdr), its light as wallpaper.ini says; fallback.mp4 is
// checked as any video.mp4 is, for Media Foundation decodes it as SYSTEM; still.bmp must be a canonical bitmap of
// the video's size. Only video.exe, in its sandbox, ever decodes hdr.mp4.
bool ReadStagedHdr(const std::wstring &dir, const WallpaperInfo &info, StagedWallpaper *w, Sha256 *hash, std::wstring *why) {
    std::vector<std::wstring> files = {kInfoName, kHdrName};
    if (info.hasAudio) files.push_back(kAudioName);
    const bool fallback = HasStaged(dir, kFallbackName), still = HasStaged(dir, kStillName);
    if (fallback) files.push_back(kFallbackName);
    if (still) files.push_back(kStillName);
    if (!HoldsExactly(dir, files, {}, why)) return false;
    w->hdr = OpenSource(dir + L"\\" + kHdrName, why);
    if (!w->hdr) return false;
    mp4copy::Facts facts;
    std::wstring problem;
    if (!mp4copy::CheckHdr(w->hdr.get(), &facts, &problem) || !Rewind(w->hdr.get()))
        return Fail(why, problem.empty() ? L"hdr.mp4 cannot be read" : problem);
    if (facts.width != info.width || facts.height != info.height)
        return Fail(why, Format(L"hdr.mp4 is %dx%d but wallpaper.ini says %dx%d", facts.width, facts.height, info.width, info.height));
    const HdrCodec codec = facts.codec == mp4copy::Codec::Av1 ? HdrCodec::Av1 : HdrCodec::Vp9;
    const HdrTransfer transfer = facts.colour.transfer == 18 ? HdrTransfer::Hlg : HdrTransfer::Pq;
    if (codec != info.codec) return Fail(why, L"hdr.mp4 is not of the codec wallpaper.ini says");
    if (transfer != HdrVideoOf(info)) return Fail(why, L"hdr.mp4's light is not encoded as wallpaper.ini says");
    if (info.hasAudio) {
        w->audio = OpenSource(dir + L"\\" + kAudioName, why);
        uint8_t head[kWavHeaderBytes];
        if (!w->audio) return false;
        if (!ReadHead(w->audio.get(), head, sizeof(head)) || !IsCanonicalWav(head, sizeof(head), SizeOf(w->audio.get())))
            return Fail(why, L"audio.wav is not 48 kHz 16-bit stereo PCM");
    }
    if (fallback) {
        w->fallback = OpenSource(dir + L"\\" + kFallbackName, why);
        if (!w->fallback) return false;
        int fallbackW = 0, fallbackH = 0;
        std::wstring said;
        if (!mp4copy::Check(w->fallback.get(), &fallbackW, &fallbackH, &said) || !Rewind(w->fallback.get()))
            return Fail(why, L"fallback.mp4: " + (said.empty() ? std::wstring(L"cannot be read") : said));
    }
    if (still) {
        w->still = OpenSource(dir + L"\\" + kStillName, why);
        if (!w->still) return false;
        uint8_t head[bitmap::kHeaderBytes];
        int width = 0, height = 0;
        if (!ReadHead(w->still.get(), head, sizeof(head)) || !bitmap::ReadSize(head, sizeof(head), SizeOf(w->still.get()), &width, &height))
            return Fail(why, L"still.bmp is not a canonical bitmap");
        if (width != info.width || height != info.height)
            return Fail(why, Format(L"still.bmp is %dx%d but wallpaper.ini says %dx%d", width, height, info.width, info.height));
    }
    // The video's bytes, then the sound's (wallpaper.h); never what this machine made of them.
    if (!hash->UpdateFromHandle(w->hdr.get()) || !Rewind(w->hdr.get())) return Fail(why, L"hdr.mp4 cannot be read");
    if (w->audio && (!hash->UpdateFromHandle(w->audio.get()) || !Rewind(w->audio.get()))) return Fail(why, L"audio.wav cannot be read");
    return true;
}

bool ReadStagedScene(const std::wstring &dir, const WallpaperInfo &info, StagedWallpaper *w, Sha256 *hash, std::wstring *why) {
    namespace sg = scenegraph;
    Handle xml = OpenSource(dir + L"\\scene.xml", why);
    std::vector<uint8_t> bytes;
    sg::Document d;
    if (!xml || !secure::ReadHandleBytes(xml.get(), &bytes, sg::kMaxTextBytes) ||
        !sg::Parse(std::string_view((const char *)bytes.data(), bytes.size()), sg::Mode::Stored, &d, why)) return Fail(why, L"invalid scene.xml");
    std::wstring poster;  // the texture of its video's first frame, which says how large the video is
    for (const auto &a : d.assets)
        if (a.kind == sg::AssetKind::Video) poster = sg::PosterName(a);
    texture::Info posterInfo;
    if (info.sceneVideo == poster.empty()) return Fail(why, L"scene video and metadata disagree");
    std::vector<std::wstring> files{L"wallpaper.ini", L"scene.xml", L"still.bmp"};
    std::map<std::wstring, std::vector<std::wstring>> subdirs;
    // Only names derived from the asset ids: textures\, lottie\, shaders\, rigs\ and sounds\ hold one level of files.
    auto names = sg::LibraryFiles(d); names.push_back(L"still.bmp");
    if (info.hasAudio) names.push_back(L"audio.wav");
    uint64_t total = 0, textures = 0;
    std::map<std::wstring, std::vector<uint8_t>> rigFiles;
    for (const auto &name : names) {
        const size_t slash = name.find(L'/');
        const auto ext = name.substr(name.find_last_of(L'.'));
        if (slash != std::wstring::npos) {
            const std::wstring sub = name.substr(0, slash);
            if ((ext == L".tex" && sub != L"textures") || ((ext == L".hlsl" || ext == L".dxbc") && sub != L"shaders") ||
                (ext == L".json" && sub != L"lottie") || (ext == L".rig") != (sub == L"rigs") || (ext == L".wav" && sub != L"sounds") || (sub == L"sounds" && ext != L".wav") ||
                name.find(L'/', slash + 1) != std::wstring::npos) return Fail(why, L"noncanonical scene file path");
            subdirs[sub].push_back(name.substr(slash+1));
        } else if (name != L"still.bmp" && name != L"video.mp4" && name != L"audio.wav") return Fail(why, L"noncanonical scene file path");
        else if (name != L"still.bmp") files.push_back(name);
        std::wstring path = dir + L"\\" + name; std::replace(path.begin(), path.end(), L'/', L'\\');
        Handle h = OpenSource(path, why);
        if (!h) return false;
        const uint64_t size = SizeOf(h.get());
        const uint64_t limit = ext == L".hlsl" ? sg::kMaxShaderBytes : ext == L".dxbc" ? sg::kMaxCompiledBytes :
            ext == L".json" ? sg::kMaxLottieBytes : ext == L".rig" ? rig::kMaxBytes : sg::IsSoundFile(name) ? sg::kMaxStoredSoundBytes :
            ext == L".mp4" || ext == L".wav" ? package::kMaxArchiveBytes : sg::kMaxStoredBytes;
        if (!size || size > limit) return Fail(why, name + L" is empty or too large");
        if (ext != L".mp4" && ext != L".wav" && (total += size) > sg::kMaxStoredBytes) return Fail(why, L"scene files are too large");
        uint8_t head[bitmap::kHeaderBytes > texture::kMaxHeaderBytes ? bitmap::kHeaderBytes : texture::kMaxHeaderBytes]{};
        if (ext == L".bmp") {
            int width = 0, height = 0;
            if (!ReadHead(h.get(), head, bitmap::kHeaderBytes) || !bitmap::ReadSize(head, bitmap::kHeaderBytes, size, &width, &height)) return Fail(why, name + L" is not a canonical bitmap");
            if (name == L"still.bmp" && (width != info.width || height != info.height)) return Fail(why, L"scene still and metadata disagree");
        } else if (ext == L".tex") {
            // The header says how long the levels are; nothing is decoded on this side.
            texture::Info ti;
            if (!ReadHead(h.get(), head, (DWORD)std::min<uint64_t>(size, texture::kMaxHeaderBytes)) || !texture::Read(head, (size_t)size, &ti, nullptr, why))
                return Fail(why, name + L" is not a scene texture");
            if (name == poster) posterInfo = ti;
            if ((textures += size - texture::HeaderBytes(ti)) > sg::kMaxTextureBytes) return Fail(why, L"scene textures are too large");
        } else if (ext == L".dxbc") {
            if (!ReadHead(h.get(), head, 4) || memcmp(head, "DXBC", 4)) return Fail(why, L"invalid compiled shader envelope");
        } else if (ext == L".mp4") {
            // The logon screen plays it as SYSTEM, as it does a video wallpaper's: the same check. The textures
            // come before the video.
            int width = 0, height = 0;
            if (!CheckVideo(h.get(), &width, &height, why)) return false;
            if ((uint32_t)width != posterInfo.PictureWidth() || (uint32_t)height != posterInfo.PictureHeight())
                return Fail(why, Format(L"video.mp4 is %dx%d but its first frame is %ux%u", width, height, posterInfo.PictureWidth(),
                                        posterInfo.PictureHeight()));
        } else if (ext == L".wav") {
            if (!ReadHead(h.get(), head, kWavHeaderBytes) || !IsCanonicalWav(head, kWavHeaderBytes, size)) return Fail(why, L"invalid scene audio");
        }
        // Read whole and kept until all of them are there: the bones the scene names are checked below.
        if (ext == L".rig" && (!secure::ReadHandleBytes(h.get(), &rigFiles[name], rig::kMaxBytes) || !Rewind(h.get())))
            return Fail(why, name + L" cannot be read");
        const std::string label = ToUtf8(name) + '\0';
        hash->Update(label.data(), label.size());
        hash->Update(&size, sizeof(size));
        if (!hash->UpdateFromHandle(h.get()) || !Rewind(h.get())) return Fail(why, L"scene hashing failed");
        w->sceneFiles.emplace_back(name, std::move(h));
    }
    std::wstring reason;
    if (!sg::ReadRigs(d, [&](const std::wstring &file, std::vector<uint8_t> *bytes) { *bytes = std::move(rigFiles[file]); return true; }, nullptr, &reason))
        return Fail(why, L"scene rigs: " + reason);
    std::vector<std::wstring> dirs;
    for (const auto &[name, list] : subdirs) { dirs.push_back(name); if (!HoldsExactly(dir+L"\\"+name, list, {}, why)) return false; }
    if (!HoldsExactly(dir, files, dirs, why)) return false;
    w->sceneXml = sg::Write(d);
    hash->Update(w->sceneXml.data(), w->sceneXml.size()); return true;
}

bool ReadStagedWallpaper(const std::wstring &dir, StagedWallpaper *w, std::wstring *why) {
    std::vector<uint8_t> bytes;
    std::wstring reason;
    {
        Handle ini = OpenSource(dir + L"\\" + kInfoName, why);
        if (!ini) return false;
        if (!secure::ReadHandleBytes(ini.get(), &bytes, kMaxIniBytes)) return Fail(why, L"wallpaper.ini cannot be read");
    }
    WallpaperInfo info;
    if (!ParseWallpaperInfo(FromUtf8(WithoutBom(bytes)), &info, &reason)) return Fail(why, L"wallpaper.ini " + reason);
    info.sha256.clear();  // never the staging's word for it
    // Only the kinds checked below. A plugin comes in through --commit-plugin alone, which checks all
    // of it: written from here, an entry that only said it was one could take a plugin's id.
    if (info.kind != WallpaperKind::Video && info.kind != WallpaperKind::Image && info.kind != WallpaperKind::Scene &&
        info.kind != WallpaperKind::Web)
        return Fail(why, L"wallpaper.ini is of a kind that is not staged as a wallpaper");

    Sha256 hash;
    if (info.kind == WallpaperKind::Scene) {
        if (!ReadStagedScene(dir, info, w, &hash, why)) return false;
    } else if (info.kind == WallpaperKind::Web) {
        if (!ReadStagedWeb(dir, &info, w, &hash, why)) return false;
    } else if (info.kind == WallpaperKind::Image && !info.hdr.empty()) {
        // An HDR still: image.dds exactly as hdrstill.h lays it out, which the logon screen hands to the graphics
        // card as it is, and still.bmp, its SDR picture, a canonical bitmap of the same size. The payload is image.dds.
        if (!HoldsExactly(dir, {kInfoName, kHdrImageName, kStillName}, {}, why)) return false;
        w->hdrImage = OpenSource(dir + L"\\" + kHdrImageName, why);
        if (!w->hdrImage) return false;
        uint8_t head[hdrstill::kHeaderBytes];
        int width = 0, height = 0;
        if (!ReadHead(w->hdrImage.get(), head, sizeof(head)) ||
            !hdrstill::ReadSize(head, sizeof(head), SizeOf(w->hdrImage.get()), &width, &height))
            return Fail(why, L"image.dds is not an HDR still");
        if (width != info.width || height != info.height)
            return Fail(why, Format(L"image.dds is %dx%d but wallpaper.ini says %dx%d", width, height, info.width, info.height));
        w->still = OpenSource(dir + L"\\" + kStillName, why);
        if (!w->still) return false;
        uint8_t bmp[bitmap::kHeaderBytes];
        if (!ReadHead(w->still.get(), bmp, sizeof(bmp)) || !bitmap::ReadSize(bmp, sizeof(bmp), SizeOf(w->still.get()), &width, &height))
            return Fail(why, L"still.bmp is not a canonical bitmap");
        if (width != info.width || height != info.height)
            return Fail(why, Format(L"still.bmp is %dx%d but wallpaper.ini says %dx%d", width, height, info.width, info.height));
        if (!hash.UpdateFromHandle(w->hdrImage.get()) || !Rewind(w->hdrImage.get())) return Fail(why, L"image.dds cannot be read");
    } else if (HdrVideoOf(info) != HdrTransfer::None) {
        if (!ReadStagedHdr(dir, info, w, &hash, why)) return false;
    } else if (info.kind == WallpaperKind::Image) {
        if (!HoldsExactly(dir, {kInfoName, kImageName}, {}, why)) return false;
        w->image = OpenSource(dir + L"\\" + kImageName, why);
        if (!w->image) return false;
        uint8_t head[bitmap::kHeaderBytes];
        int width = 0, height = 0;
        if (!ReadHead(w->image.get(), head, sizeof(head)) ||
            !bitmap::ReadSize(head, sizeof(head), SizeOf(w->image.get()), &width, &height))
            return Fail(why, L"image.bmp is not a canonical bitmap");
        if (width != info.width || height != info.height)
            return Fail(why, Format(L"image.bmp is %dx%d but wallpaper.ini says %dx%d", width, height, info.width,
                                    info.height));
        if (!hash.UpdateFromHandle(w->image.get()) || !Rewind(w->image.get()))
            return Fail(why, L"image.bmp cannot be read");
    } else {
        std::vector<std::wstring> files = {kInfoName, kVideoName};
        if (info.hasAudio) files.push_back(kAudioName);
        if (!HoldsExactly(dir, files, {}, why)) return false;
        w->video = OpenSource(dir + L"\\" + kVideoName, why);
        if (!w->video) return false;
        int videoW = 0, videoH = 0;
        if (!CheckVideo(w->video.get(), &videoW, &videoH, why)) return false;
        if (videoW != info.width || videoH != info.height)
            return Fail(why, Format(L"video.mp4 is %dx%d but wallpaper.ini says %dx%d", videoW, videoH, info.width,
                                    info.height));
        uint8_t head[kWavHeaderBytes];
        if (info.hasAudio) {
            w->audio = OpenSource(dir + L"\\" + kAudioName, why);
            if (!w->audio) return false;
            if (!ReadHead(w->audio.get(), head, sizeof(head)) ||
                !IsCanonicalWav(head, sizeof(head), SizeOf(w->audio.get())))
                return Fail(why, L"audio.wav is not 48 kHz 16-bit stereo PCM");
        }
        // The video's bytes, then the sound's (wallpaper.h).
        if (!hash.UpdateFromHandle(w->video.get()) || !Rewind(w->video.get()))
            return Fail(why, L"video.mp4 cannot be read");
        if (w->audio && (!hash.UpdateFromHandle(w->audio.get()) || !Rewind(w->audio.get())))
            return Fail(why, L"audio.wav cannot be read");
    }
    info.sha256 = hash.Finish();
    if (info.sha256.empty()) return Fail(why, L"the payload could not be hashed");
    w->info = std::move(info);
    return true;
}

bool ReadStagedComponent(const std::wstring &file, std::string *normalized, std::wstring *why) {
    Handle h = OpenSource(file, why);
    if (!h) return false;
    std::vector<uint8_t> bytes;
    if (!secure::ReadHandleBytes(h.get(), &bytes, kMaxXmlBytes)) return Fail(why, Leaf(file) + L" is unreadable or too large");
    skin::Skin parsed;
    std::wstring reason;
    if (!skin::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &parsed, &reason))
        return Fail(why, Leaf(file) + L" " + reason);
    *normalized = skin::Normalize(parsed);
    return true;
}

// A format 2 component as staging leaves it (staging::Component): component.alc, which must read,
// and under assets\, images\ and lib\ only files of the names and kinds the component may carry,
// read into memory here so what is checked is what is written.
struct StagedFormat2 {
    std::vector<uint8_t> alc;
    std::vector<std::pair<std::wstring, std::vector<uint8_t>>> files;  // relative, with '\\'
};

// Whether `rel` (under assets\, images\, sounds\ or lib\, '\\' between names) may be there, and how
// many bytes it may have.
bool Format2File(const std::wstring &rel, size_t *limit) {
    std::wstring slashed = rel;
    std::replace(slashed.begin(), slashed.end(), L'\\', L'/');
    if (alc::IsAssetPath(slashed)) return *limit = package::kMaxPartBytes, true;
    if (slashed.compare(0, 4, L"lib/") == 0) {
        std::string narrow;
        for (wchar_t c : slashed) {
            if (c < 0x20 || c > 0x7E) return false;
            narrow.push_back((char)c);
        }
        package::Kind kind;
        if (package::Classify(narrow, &kind) && kind == package::Kind::Part) return *limit = package::kMaxLuaBytes, true;
        return false;
    }
    // sounds\<a sound's path after assets\>.wav, decoded whole, at most alc::kMaxSoundSeconds long
    if (alc::IsSoundFile(slashed))
        return *limit = kWavHeaderBytes + (size_t)(48000 * 4 * alc::kMaxSoundSeconds), true;
    // images\<a path after assets\>.bmp, an animated image's further frames .<n>.bmp, how long
    // each of its frames shows, .frames, and the parts it names, .segments
    switch (alc::ImagePartOf(slashed)) {
    case alc::ImagePart::Image:
    case alc::ImagePart::Frame: *limit = bitmap::kHeaderBytes + (size_t)alc::kMaxImageSide * alc::kMaxImageSide * 4; return true;
    case alc::ImagePart::Delays: *limit = alc::kMaxDelaysBytes; return true;
    case alc::ImagePart::Segments: *limit = alc::kMaxSegmentsBytes; return true;
    default: return false;
    }
}

// Why a component being read is more than `size` allows (format2limits.h).
bool TooMuch(const format2::Size &size, std::wstring *why) {
    return Fail(why, size.over() == format2::Over::Files   ? L"the component has too many files"
                     : size.over() == format2::Over::Bytes ? L"the component is too large"
                                                           : L"the package's components are too large together");
}

// `size` counts it as it is read, and it is read no further than `size` allows.
bool ReadStagedFormat2(const std::wstring &dir, StagedFormat2 *out, std::wstring *why, format2::Size *size) {
    std::vector<std::wstring> dirs;
    for (const wchar_t *d : {L"assets", L"images", L"sounds", L"lib"})
        if (Exists(dir + L"\\" + d)) dirs.push_back(d);
    // component.alc, and beside it the .alc files it imports.
    std::vector<std::wstring> top{L"component.alc"};
    const size_t most = size->limits().files;
    {
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileExW((dir + L"\\*.alc").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring name = fd.cFileName;
                if (!(fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && alc::IsImportName(name)) top.push_back(name);
            } while (top.size() - 1 <= most && FindNextFileW(find, &fd));
            FindClose(find);
        }
    }
    // Before any of them is read.
    if (top.size() - 1 > most) return Fail(why, L"the component has too many files");
    if (!HoldsExactly(dir, top, dirs, why)) return false;
    {
        Handle h = OpenSource(dir + L"\\component.alc", why);
        if (!h) return false;
        if (!secure::ReadHandleBytes(h.get(), &out->alc, alc::kMaxBytes)) return Fail(why, L"component.alc is unreadable or too large");
        if (!size->AddAlc(out->alc.size())) return TooMuch(*size, why);
    }
    std::map<std::wstring, std::vector<uint8_t>> imported;
    for (size_t i = 1; i < top.size(); ++i) {
        Handle h = OpenSource(dir + L"\\" + top[i], why);
        if (!h) return false;
        if (!secure::ReadHandleBytes(h.get(), &imported[top[i]], alc::kMaxBytes)) return Fail(why, top[i] + L" is unreadable or too large");
        if (!size->AddFile(imported[top[i]].size())) return TooMuch(*size, why);
    }
    const alc::Imports imports = [&imported](const std::wstring &name, std::string *utf8, std::wstring *said) {
        const auto it = imported.find(name);
        if (it == imported.end()) {
            if (said) *said = L"there is no such file beside component.alc";
            return false;
        }
        utf8->assign(it->second.begin(), it->second.end());
        return true;
    };
    alc::Component parsed;
    std::wstring reason;
    if (!alc::Parse(std::string_view((const char *)out->alc.data(), out->alc.size()), &parsed, &reason, imports))
        return Fail(why, L"component.alc " + reason);
    for (auto &[name, bytes] : imported) {
        if (std::find(parsed.imports.begin(), parsed.imports.end(), name) == parsed.imports.end())
            return Fail(why, name + L" should not be there: component.alc does not import it");
        out->files.emplace_back(name, std::move(bytes));
    }
    std::vector<std::wstring> pending(dirs.begin(), dirs.end());
    while (!pending.empty()) {
        const std::wstring rel = pending.back();
        pending.pop_back();
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileExW((dir + L"\\" + rel + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
        if (find == INVALID_HANDLE_VALUE) return Fail(why, rel + L" cannot be listed");
        bool ok = true;
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring child = rel + L"\\" + name;
            size_t limit = 0;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ok = Fail(why, child + L" is a link");
            else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (child.size() > 200) ok = Fail(why, child + L" is too deep");
                else pending.push_back(child);
            } else if (!Format2File(child, &limit)) ok = Fail(why, child + L" should not be there");
            else {
                std::vector<uint8_t> bytes;
                Handle h = OpenSource(dir + L"\\" + child, why);
                int w = 0, ht = 0;
                if (!h || !secure::ReadHandleBytes(h.get(), &bytes, limit)) ok = Fail(why, child + L" is unreadable or too large");
                else if (!size->AddFile(bytes.size())) ok = TooMuch(*size, why);
                else if (child.size() > 7 && child.compare(child.size() - 7, 7, L".frames") == 0) {
                    std::vector<int> delays;
                    if (!alc::ParseDelays(std::string_view((const char *)bytes.data(), bytes.size()), &delays))
                        ok = Fail(why, child + L" does not say how long an animated image's frames show");
                    else out->files.emplace_back(child, std::move(bytes));
                } else if (child.size() > 9 && child.compare(child.size() - 9, 9, L".segments") == 0) {
                    // Checked against its frames' count once every file is read.
                    std::vector<alc::Segment> segments;
                    if (!alc::ParseSegments(std::string_view((const char *)bytes.data(), bytes.size()), 0, &segments))
                        ok = Fail(why, child + L" does not name an animated image's parts");
                    else out->files.emplace_back(child, std::move(bytes));
                } else if (child.compare(0, 7, L"images\\") == 0 &&
                           !(bitmap::ReadSize(bytes.data(), bytes.size(), bytes.size(), &w, &ht) && w <= alc::kMaxImageSide &&
                             ht <= alc::kMaxImageSide))
                    ok = Fail(why, child + L" is not a canonical bitmap of a component's image");
                else if (child.compare(0, 7, L"sounds\\") == 0 && !IsCanonicalWav(bytes.data(), bytes.size(), bytes.size()))
                    ok = Fail(why, child + L" is not a 48 kHz 16-bit stereo WAV of a component's sound");
                else out->files.emplace_back(child, std::move(bytes));
            }
        } while (ok && FindNextFileW(find, &fd));
        FindClose(find);
        if (!ok) return false;
    }
    // An image's parts name only frames it has: its .frames says how many.
    for (const auto &[rel, bytes] : out->files) {
        if (rel.size() <= 9 || rel.compare(rel.size() - 9, 9, L".segments") != 0) continue;
        const std::wstring frames = rel.substr(0, rel.size() - 9) + L".frames";
        const auto delays = std::find_if(out->files.begin(), out->files.end(), [&](const auto &f) { return f.first == frames; });
        std::vector<int> times;
        std::vector<alc::Segment> segments;
        if (delays == out->files.end() ||
            !alc::ParseDelays(std::string_view((const char *)delays->second.data(), delays->second.size()), &times) ||
            !alc::ParseSegments(std::string_view((const char *)bytes.data(), bytes.size()), times.size(), &segments))
            return Fail(why, rel + L" names frames its image does not have");
    }
    return true;
}

// A staged format 2 component's key (Format2Key): component.alc with its assets and modules; the
// bitmaps and sounds decoded from the assets follow from them and are left out.
std::string KeyOf(const StagedFormat2 &c) {
    std::vector<std::pair<std::wstring, std::vector<uint8_t>>> files;
    for (const auto &[rel, bytes] : c.files) {
        if (rel.compare(0, 7, L"images\\") == 0 || rel.compare(0, 7, L"sounds\\") == 0) continue;
        std::wstring name = rel;
        std::replace(name.begin(), name.end(), L'\\', L'/');
        files.emplace_back(name, bytes);
    }
    return Format2Key(c.alc, std::move(files));
}

bool ReadStagedTheme(const std::wstring &file, theme::Form form, theme::Theme *out, std::wstring *why) {
    Handle h = OpenSource(file, why);
    if (!h) return false;
    std::vector<uint8_t> bytes;
    if (!secure::ReadHandleBytes(h.get(), &bytes, theme::kMaxBytes)) return Fail(why, L"theme.xml is unreadable or too large");
    std::wstring reason;
    if (!theme::Parse(std::string_view((const char *)bytes.data(), bytes.size()), form, out, &reason))
        return Fail(why, L"theme.xml " + reason);
    return true;
}

// A staged sound file: sound.wav, canonical (wallpaper.h IsCanonicalWav) and no longer than the
// library keeps, and file.ini, which gives only its name. Its id is the SHA-256 of sound.wav, worked
// out here; how long it plays is worked out from its size.
struct StagedSound {
    Handle sound;
    files::File info;
};

bool ReadStagedSound(const std::wstring &dir, StagedSound *s, std::wstring *why) {
    if (!HoldsExactly(dir, {L"sound.wav", L"file.ini"}, {}, why)) return false;
    s->sound = OpenSource(dir + L"\\sound.wav", why);
    if (!s->sound) return false;
    const uint64_t size = SizeOf(s->sound.get());
    uint8_t head[kWavHeaderBytes]{};
    if (size > kWavHeaderBytes + (uint64_t)(files::kMaxSoundSeconds * 48000) * 4 ||
        !ReadHead(s->sound.get(), head, kWavHeaderBytes) || !IsCanonicalWav(head, kWavHeaderBytes, size))
        return Fail(why, L"sound.wav is not a sound the library keeps");
    Sha256 hash;
    if (!hash.UpdateFromHandle(s->sound.get()) || !Rewind(s->sound.get())) return Fail(why, L"sound.wav could not be read");
    const std::wstring id = hash.Finish();
    if (!files::IsFileId(id)) return Fail(why, L"sound.wav could not be hashed");
    Handle infoFile = OpenSource(dir + L"\\file.ini", why);
    if (!infoFile) return false;
    std::vector<uint8_t> info;
    std::wstring reason;
    if (!secure::ReadHandleBytes(infoFile.get(), &info, files::kMaxInfoBytes) ||
        !files::Parse(std::string_view((const char *)info.data(), info.size()), &s->info, &reason))
        return Fail(why, L"file.ini: " + reason);
    if (s->info.kind != files::Kind::Audio) return Fail(why, L"file.ini does not describe a sound");
    s->info.id = id;
    s->info.seconds = (double)(size - kWavHeaderBytes) / (48000.0 * 4);
    return true;
}

// Whether the library has file `id` at `payload` (files::SoundPath or FontPath) with its .ini,
// administrators-only.
bool HasFile(const Target &t, const std::wstring &id, const std::wstring &payload) {
    std::wstring reason;
    return files::IsFileId(id) && t.Trusted(In(t, payload), &reason) && t.Trusted(In(t, files::InfoPath(id)), &reason);
}
bool HasFile(const Target &t, const std::wstring &id) { return HasFile(t, id, files::SoundPath(id)); }

// Keeps a staged sound in files\ unless the library has it already; `wrote` says whether it was
// written here, so that a command that fails later can take it out again.
bool KeepSound(const Target &t, StagedSound &s, bool *wrote, std::wstring *why) {
    *wrote = false;
    const std::wstring &id = s.info.id;
    if (HasFile(t, id)) {
        ALOG(L"file: %s is in the library already", id.c_str());
        return true;
    }
    const std::wstring wav = In(t, files::SoundPath(id)), ini = In(t, files::InfoPath(id));
    DWORD e = t.MakeDirectory(In(t, files::Dir()));
    t.RemoveTree(wav);
    t.RemoveTree(ini);
    // The sound first, then what is shown of it: until both are there nothing names it.
    if (e == ERROR_SUCCESS) e = t.CopyInto(s.sound.get(), wav);
    const std::string text = files::Serialize(s.info);
    if (e == ERROR_SUCCESS) e = t.WriteBytes(ini, text.data(), text.size());
    if (e != ERROR_SUCCESS) {
        t.RemoveTree(wav);
        t.RemoveTree(ini);
        return Fail(why, Format(L"writing %s failed (%lu)", id.c_str(), e));
    }
    ALOG(L"file: %s (%.1f s) is in the library as %s", s.info.name.c_str(), s.info.seconds, id.c_str());
    *wrote = true;
    return true;
}

// Takes back a sound file a package import wrote, when the import fails after it.
void RemoveSound(const Target &t, const std::wstring &id) {
    t.RemoveTree(In(t, files::SoundPath(id)));
    t.RemoveTree(In(t, files::InfoPath(id)));
}

// A staged font file: font.bin, a TrueType, OpenType or collection file of at most
// files::kMaxFontBytes that DirectWrite reads a family from, and file.ini, of which only the name is
// taken. Its id, format and family are worked out here from the bytes read once into memory, which
// are the bytes kept.
struct StagedFont {
    std::vector<uint8_t> bytes;
    files::File info;
};

bool ReadStagedFont(const std::wstring &dir, StagedFont *s, std::wstring *why) {
    if (!HoldsExactly(dir, {L"font.bin", L"file.ini"}, {}, why)) return false;
    Handle font = OpenSource(dir + L"\\font.bin", why);
    if (!font) return false;
    if (SizeOf(font.get()) > files::kMaxFontBytes || !secure::ReadHandleBytes(font.get(), &s->bytes, (size_t)files::kMaxFontBytes))
        return Fail(why, L"font.bin is larger than the library keeps, or cannot be read");
    const std::wstring format = files::FontFormat(s->bytes.data(), s->bytes.size());
    if (format.empty()) return Fail(why, L"font.bin is not a TrueType, OpenType or collection file");
    const std::wstring family = fonts::FamilyOf(s->bytes.data(), s->bytes.size());
    if (family.empty()) return Fail(why, L"font.bin holds no font family DirectWrite reads");
    Handle infoFile = OpenSource(dir + L"\\file.ini", why);
    if (!infoFile) return false;
    std::vector<uint8_t> info;
    std::wstring reason;
    if (!secure::ReadHandleBytes(infoFile.get(), &info, files::kMaxInfoBytes) ||
        !files::Parse(std::string_view((const char *)info.data(), info.size()), &s->info, &reason))
        return Fail(why, L"file.ini: " + reason);
    if (s->info.kind != files::Kind::Font) return Fail(why, L"file.ini does not describe a font");
    s->info.id = Sha256Of(s->bytes.data(), s->bytes.size());
    s->info.format = format;
    s->info.family = family;
    return true;
}

// Keeps a staged font in files\ unless the library has it already; `wrote` says whether it was
// written here, so that a command that fails later can take it out again.
bool KeepFont(const Target &t, const StagedFont &s, bool *wrote, std::wstring *why) {
    *wrote = false;
    const std::wstring &id = s.info.id;
    const std::wstring font = In(t, files::FontPath(id, s.info.format)), ini = In(t, files::InfoPath(id));
    if (HasFile(t, id, files::FontPath(id, s.info.format))) {
        ALOG(L"file: %s is in the library already", id.c_str());
        return true;
    }
    DWORD e = t.MakeDirectory(In(t, files::Dir()));
    t.RemoveTree(font);
    t.RemoveTree(ini);
    // The font first, then what is shown of it: until both are there nothing names it.
    if (e == ERROR_SUCCESS) e = t.WriteBytes(font, s.bytes.data(), s.bytes.size());
    const std::string text = files::Serialize(s.info);
    if (e == ERROR_SUCCESS) e = t.WriteBytes(ini, text.data(), text.size());
    if (e != ERROR_SUCCESS) {
        t.RemoveTree(font);
        t.RemoveTree(ini);
        return Fail(why, Format(L"writing %s failed (%lu)", id.c_str(), e));
    }
    ALOG(L"file: %s (font family %s, %zu bytes) is in the library as %s", s.info.name.c_str(), s.info.family.c_str(),
         s.bytes.size(), id.c_str());
    *wrote = true;
    return true;
}

// A picture or a video staged for a web wallpaper's page (files.h): media.bin, kept byte for byte, and
// file.ini; its format is what its first bytes say, of the kind file.ini names and `kind` asks for.
struct StagedMedia {
    Handle bytes;
    files::File info;
};

bool ReadStagedMedia(const std::wstring &dir, files::Kind kind, StagedMedia *s, std::wstring *why) {
    if (!HoldsExactly(dir, {L"media.bin", L"file.ini"}, {}, why)) return false;
    s->bytes = OpenSource(dir + L"\\media.bin", why);
    if (!s->bytes) return false;
    const uint64_t size = SizeOf(s->bytes.get());
    if (size > (kind == files::Kind::Image ? files::kMaxImageBytes : files::kMaxVideoBytes))
        return Fail(why, L"media.bin is larger than the library keeps");
    uint8_t head[16]{};
    if (!ReadHead(s->bytes.get(), head, sizeof(head))) return Fail(why, L"media.bin cannot be read");
    const std::wstring format = files::MediaFormat(head, sizeof(head));
    if (kind == files::Kind::Image ? !files::IsImageFormat(format) : !files::IsVideoFormat(format))
        return Fail(why, kind == files::Kind::Image ? L"media.bin is not a PNG, JPEG, GIF, WebP or BMP picture"
                                                    : L"media.bin is not an MP4 or WebM video");
    Handle infoFile = OpenSource(dir + L"\\file.ini", why);
    if (!infoFile) return false;
    std::vector<uint8_t> info;
    std::wstring reason;
    if (!secure::ReadHandleBytes(infoFile.get(), &info, files::kMaxInfoBytes) ||
        !files::Parse(std::string_view((const char *)info.data(), info.size()), &s->info, &reason))
        return Fail(why, L"file.ini: " + reason);
    if (s->info.kind != kind) return Fail(why, L"file.ini describes another kind of file");
    Sha256 hash;
    if (!Rewind(s->bytes.get()) || !hash.UpdateFromHandle(s->bytes.get()) || !Rewind(s->bytes.get()))
        return Fail(why, L"media.bin cannot be read");
    s->info.id = hash.Finish();
    s->info.format = format;
    s->info.bytes = size;
    return true;
}

// The one kind of file that can share its bytes, and so its id and its .ini, with another: a picture
// for a component (.picture) is a canonical bitmap, which a page's picture chosen as a .bmp can be byte
// for byte. Whichever came second would rewrite the .ini under the first and leave it unreadable, so
// the second is refused instead.
bool KeptAsTheOtherBitmap(const Target &t, const std::wstring &id, files::Kind kind, const std::wstring &format,
                          std::wstring *why) {
    if (kind == files::Kind::Picture ? !Exists(In(t, files::MediaPath(id, L"bmp")))
                                     : format != L"bmp" || !Exists(In(t, files::PicturePath(id))))
        return false;
    Fail(why, L"file " + id + (kind == files::Kind::Picture ? L" is kept already as a picture for a web wallpaper's page"
                                                             : L" is kept already as a picture for a component"));
    return true;
}

// Keeps a staged picture or video in files\ unless the library has it already.
bool KeepMedia(const Target &t, const StagedMedia &s, std::wstring *why) {
    const std::wstring &id = s.info.id;
    const std::wstring media = In(t, files::MediaPath(id, s.info.format)), ini = In(t, files::InfoPath(id));
    if (KeptAsTheOtherBitmap(t, id, s.info.kind, s.info.format, why)) return false;
    if (HasFile(t, id, files::MediaPath(id, s.info.format))) {
        ALOG(L"file: %s is in the library already", id.c_str());
        return true;
    }
    DWORD e = t.MakeDirectory(In(t, files::Dir()));
    t.RemoveTree(media);
    t.RemoveTree(ini);
    // The file first, then what is shown of it: until both are there nothing names it.
    if (e == ERROR_SUCCESS) e = t.CopyInto(s.bytes.get(), media);
    const std::string text = files::Serialize(s.info);
    if (e == ERROR_SUCCESS) e = t.WriteBytes(ini, text.data(), text.size());
    if (e != ERROR_SUCCESS) {
        t.RemoveTree(media);
        t.RemoveTree(ini);
        return Fail(why, Format(L"writing %s failed (%lu)", id.c_str(), e));
    }
    ALOG(L"file: %s (%s, %llu bytes) is in the library as %s", s.info.name.c_str(), s.info.format.c_str(),
         (unsigned long long)s.info.bytes, id.c_str());
    return true;
}

// A picture staged for a component's <picture> setting (files.h): picture.bmp, a canonical bitmap of
// premultiplied pixels each side 1 to files::kMaxPictureSide (files::IsPictureFile, every byte read
// here), and file.ini, of which only the name is taken. Its id is the SHA-256 of picture.bmp and its
// size the bitmap's, both worked out here.
struct StagedPicture {
    std::vector<uint8_t> bytes;
    files::File info;
};

bool ReadStagedPicture(const std::wstring &dir, StagedPicture *s, std::wstring *why) {
    if (!HoldsExactly(dir, {L"picture.bmp", L"file.ini"}, {}, why)) return false;
    Handle picture = OpenSource(dir + L"\\picture.bmp", why);
    if (!picture) return false;
    if (SizeOf(picture.get()) > files::kMaxPictureFileBytes ||
        !secure::ReadHandleBytes(picture.get(), &s->bytes, (size_t)files::kMaxPictureFileBytes))
        return Fail(why, L"picture.bmp is larger than the library keeps, or cannot be read");
    std::wstring reason;
    int width = 0, height = 0;
    if (!files::IsPictureFile(s->bytes.data(), s->bytes.size(), &width, &height, &reason)) return Fail(why, L"picture.bmp: " + reason);
    Handle infoFile = OpenSource(dir + L"\\file.ini", why);
    if (!infoFile) return false;
    std::vector<uint8_t> info;
    if (!secure::ReadHandleBytes(infoFile.get(), &info, files::kMaxInfoBytes) ||
        !files::Parse(std::string_view((const char *)info.data(), info.size()), &s->info, &reason))
        return Fail(why, L"file.ini: " + reason);
    if (s->info.kind != files::Kind::Picture) return Fail(why, L"file.ini does not describe a picture");
    s->info.id = Sha256Of(s->bytes.data(), s->bytes.size());
    s->info.width = width;
    s->info.height = height;
    return true;
}

// Keeps a staged picture in files\ unless the library has it already; `wrote` says whether it was
// written here, so that a command that fails later can take it out again.
bool KeepPicture(const Target &t, const StagedPicture &s, bool *wrote, std::wstring *why) {
    *wrote = false;
    const std::wstring &id = s.info.id;
    const std::wstring picture = In(t, files::PicturePath(id)), ini = In(t, files::InfoPath(id));
    if (KeptAsTheOtherBitmap(t, id, files::Kind::Picture, L"", why)) return false;
    if (HasFile(t, id, files::PicturePath(id))) {
        ALOG(L"file: %s is in the library already", id.c_str());
        return true;
    }
    DWORD e = t.MakeDirectory(In(t, files::Dir()));
    t.RemoveTree(picture);
    t.RemoveTree(ini);
    // The picture first, then what is shown of it: until both are there nothing names it.
    if (e == ERROR_SUCCESS) e = t.WriteBytes(picture, s.bytes.data(), s.bytes.size());
    const std::string text = files::Serialize(s.info);
    if (e == ERROR_SUCCESS) e = t.WriteBytes(ini, text.data(), text.size());
    if (e != ERROR_SUCCESS) {
        t.RemoveTree(picture);
        t.RemoveTree(ini);
        return Fail(why, Format(L"writing %s failed (%lu)", id.c_str(), e));
    }
    ALOG(L"file: %s (a picture, %dx%d) is in the library as %s", s.info.name.c_str(), s.info.width, s.info.height, id.c_str());
    *wrote = true;
    return true;
}

void RemovePicture(const Target &t, const std::wstring &id) {
    t.RemoveTree(In(t, files::PicturePath(id)));
    t.RemoveTree(In(t, files::InfoPath(id)));
}

// A staged shape of a layer (files.h): shape.bin, as files::IsShapeFile takes it, and file.ini, of
// which only the name is taken. Its id is the SHA-256 of shape.bin and its size the one in its header,
// both worked out here.
struct StagedShape {
    std::vector<uint8_t> bytes;
    files::File info;
};

bool ReadStagedShape(const std::wstring &dir, StagedShape *s, std::wstring *why) {
    if (!HoldsExactly(dir, {L"shape.bin", L"file.ini"}, {}, why)) return false;
    Handle shape = OpenSource(dir + L"\\shape.bin", why);
    if (!shape) return false;
    if (SizeOf(shape.get()) > files::kMaxShapeFileBytes || !secure::ReadHandleBytes(shape.get(), &s->bytes, (size_t)files::kMaxShapeFileBytes))
        return Fail(why, L"shape.bin is larger than the library keeps, or cannot be read");
    std::wstring reason;
    int width = 0, height = 0;
    if (!files::IsShapeFile(s->bytes.data(), s->bytes.size(), &width, &height, &reason)) return Fail(why, L"shape.bin: " + reason);
    Handle infoFile = OpenSource(dir + L"\\file.ini", why);
    if (!infoFile) return false;
    std::vector<uint8_t> info;
    if (!secure::ReadHandleBytes(infoFile.get(), &info, files::kMaxInfoBytes) ||
        !files::Parse(std::string_view((const char *)info.data(), info.size()), &s->info, &reason))
        return Fail(why, L"file.ini: " + reason);
    if (s->info.kind != files::Kind::Shape) return Fail(why, L"file.ini does not describe a shape");
    s->info.id = Sha256Of(s->bytes.data(), s->bytes.size());
    if (!files::IsFileId(s->info.id)) return Fail(why, L"shape.bin could not be hashed");
    s->info.width = width;
    s->info.height = height;
    return true;
}

void RemoveShape(const Target &t, const std::wstring &id) {
    t.RemoveTree(In(t, files::ShapePath(id)));
    t.RemoveTree(In(t, files::InfoPath(id)));
}

// Keeps a staged shape in files\ unless the library has it already; `wrote` says whether it was written
// here, so that a command that fails later can take it out again.
bool KeepShape(const Target &t, const StagedShape &s, bool *wrote, std::wstring *why) {
    *wrote = false;
    const std::wstring &id = s.info.id;
    if (HasFile(t, id, files::ShapePath(id))) {
        ALOG(L"file: %s is in the library already", id.c_str());
        return true;
    }
    DWORD e = t.MakeDirectory(In(t, files::Dir()));
    RemoveShape(t, id);
    // The shape first, then what is shown of it: until both are there nothing names it.
    if (e == ERROR_SUCCESS) e = t.WriteBytes(In(t, files::ShapePath(id)), s.bytes.data(), s.bytes.size());
    const std::string text = files::Serialize(s.info);
    if (e == ERROR_SUCCESS) e = t.WriteBytes(In(t, files::InfoPath(id)), text.data(), text.size());
    if (e != ERROR_SUCCESS) {
        RemoveShape(t, id);
        return Fail(why, Format(L"writing %s failed (%lu)", id.c_str(), e));
    }
    ALOG(L"file: %s (a shape, %dx%d) is in the library as %s", s.info.name.c_str(), s.info.width, s.info.height, id.c_str());
    *wrote = true;
    return true;
}

void RemoveFont(const Target &t, const files::File &info) {
    t.RemoveTree(In(t, files::FontPath(info.id, info.format)));
    t.RemoveTree(In(t, files::InfoPath(info.id)));
}

// The folders a directory holds that are named like a library file (files.h), staged fonts.
std::vector<std::wstring> FileIdDirs(const std::wstring &dir) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return out;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
            files::IsFileId(fd.cFileName))
            out.push_back(fd.cFileName);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    std::sort(out.begin(), out.end());
    return out;
}

// --- what is installed ------------------------------------------------------------------------

bool ReadInstalled(const Target &t, const std::wstring &file, size_t limit, std::vector<uint8_t> *bytes,
                   std::wstring *why) {
    std::wstring reason;
    if (!t.Trusted(file, &reason)) return Fail(why, Leaf(file) + L" " + reason);
    if (!secure::ReadFileBytes(file, bytes, limit)) return Fail(why, Leaf(file) + L" cannot be read");
    return true;
}

// Whether installed web wallpaper `id` has the settings `xml` (as websettings::Write writes them). A
// theme package exported here carries its theme's values as its settings' defaults: with the same
// pack but other defaults, it is another wallpaper, or those values would be lost.
bool SameWebSettings(const Target &t, const std::wstring &id, const std::string &xml) {
    std::vector<uint8_t> bytes;
    std::wstring why;
    websettings::Document d;
    return ReadInstalled(t, In(t, WallpaperDir(id)) + L"\\" + kWebSettingsName, websettings::kMaxBytes, &bytes, &why) &&
           websettings::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &d, &why) && websettings::Write(d) == xml;
}

// An installed wallpaper: wallpaper.ini parses and every payload file is trusted and not empty.
bool InstalledWallpaper(const Target &t, const std::wstring &id, WallpaperInfo *info, std::wstring *why) {
    std::vector<uint8_t> bytes;
    if (!ReadInstalled(t, In(t, WallpaperInfoPath(id)), kMaxIniBytes, &bytes, why)) return false;
    WallpaperInfo w;
    std::wstring reason;
    if (!ParseWallpaperInfo(FromUtf8(WithoutBom(bytes)), &w, &reason)) return Fail(why, L"wallpaper.ini " + reason);
    std::vector<std::wstring> payload;
    if (w.kind == WallpaperKind::Scene) {
        const std::wstring xml = In(t, WallpaperDir(id)) + L"\\scene.xml";
        if (!ReadInstalled(t, xml, scenegraph::kMaxTextBytes, &bytes, why)) return false;
        const std::string_view text((const char *)bytes.data(), bytes.size());
        payload.push_back(WallpaperDir(id) + L"\\still.bmp");
        // A scene in the first format is kept for its still picture only.
        if (scenegraph::FormatOf(text) == 1) w.hasAudio = false;
        else {
            scenegraph::Document d;
            if (!scenegraph::Parse(text, scenegraph::Mode::Stored, &d, why)) return false;
            for (const auto &name : scenegraph::LibraryFiles(d)) {
                std::wstring path = WallpaperDir(id) + L"\\" + name; std::replace(path.begin(), path.end(), L'/', L'\\'); payload.push_back(path);
            }
        }
    } else if (w.kind == WallpaperKind::Plugin) {
        payload.push_back(WallpaperDir(id) + L"\\" + plugin::kManifestName);
    } else if (w.kind == WallpaperKind::Web) {
        payload = {WallpaperWebPakPath(id), WallpaperWebSettingsPath(id), WallpaperStillPath(id)};
    } else if (w.kind == WallpaperKind::Image && !w.hdr.empty()) {
        payload = {WallpaperHdrImagePath(id), WallpaperStillPath(id)};
    } else if (w.kind == WallpaperKind::Image) payload.push_back(WallpaperImagePath(id));
    else if (HdrVideoOf(w) != HdrTransfer::None) payload.push_back(WallpaperHdrVideoPath(id));
    else payload.push_back(WallpaperVideoPath(id));
    if (w.hasAudio) payload.push_back(WallpaperAudioPath(id));
    for (const std::wstring &p : payload) {
        const std::wstring file = In(t, p);
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!t.Trusted(file, &reason)) return Fail(why, Leaf(file) + L" " + reason);
        if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data) || !(data.nFileSizeHigh || data.nFileSizeLow))
            return Fail(why, Leaf(file) + L" is missing or empty");
    }
    w.id = id;
    *info = std::move(w);
    return true;
}

bool InstalledComponent(const Target &t, const std::wstring &id, std::string *normalized, std::wstring *why) {
    std::vector<uint8_t> bytes;
    // A format 2 component: its component.alc must read; `normalized` is then left empty.
    if (Exists(In(t, ComponentAlcPath(id)))) {
        if (!ReadInstalled(t, In(t, ComponentAlcPath(id)), alc::kMaxBytes, &bytes, why)) return false;
        const alc::Imports imports = [&](const std::wstring &name, std::string *utf8, std::wstring *said) {
            std::vector<uint8_t> text;
            if (!ReadInstalled(t, In(t, ComponentDir(id) + L"\\" + name), alc::kMaxBytes, &text, said)) return false;
            utf8->assign(text.begin(), text.end());
            return true;
        };
        alc::Component parsed;
        std::wstring reason;
        if (!alc::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &parsed, &reason, imports))
            return Fail(why, L"component.alc " + reason);
        if (normalized) normalized->clear();
        return true;
    }
    if (!ReadInstalled(t, In(t, ComponentFilePath(id)), kMaxXmlBytes, &bytes, why)) return false;
    skin::Skin parsed;
    std::wstring reason;
    if (!skin::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &parsed, &reason))
        return Fail(why, L"component.xml " + reason);
    if (normalized) *normalized = skin::Normalize(parsed);
    return true;
}

// Whether an installed theme's refs all name something there to show.
bool RefsInstalled(const Target &t, const theme::Theme &th, std::wstring *why) {
    std::wstring reason;
    if (IsWallpaperId(th.wallpaper)) {
        WallpaperInfo w;
        if (!InstalledWallpaper(t, th.wallpaper, &w, &reason))
            return Fail(why, L"wallpaper " + th.wallpaper + L": " + reason);
    }
    // A built-in component is part of the program and has no entry in components\ to look at.
    for (const theme::Instance &i : th.components)
        if (!IsBuiltInComponent(i.ref) && !InstalledComponent(t, i.ref, nullptr, &reason))
            return Fail(why, L"component " + i.ref + L": " + reason);
    for (const std::wstring &file : MusicFiles(th.music))
        if (!HasFile(t, file)) return Fail(why, L"music " + file + L" is not in the library");
    for (const theme::GreetingSound &s : th.greeting.sounds)
        if (!HasFile(t, s.ref)) return Fail(why, L"greeting sound " + s.ref + L" is not in the library");
    for (const theme::Layer &l : th.layers)
        if (!l.OfScene() && !HasFile(t, l.shape, files::ShapePath(l.shape))) return Fail(why, L"layer " + l.id + L"'s shape " + l.shape + L" is not in the library");
    return true;
}

// --- writing ----------------------------------------------------------------------------------

// A new entry directory under `storeDir`, which is made first. Fails if the entry exists.
bool NewEntry(const Target &t, const std::wstring &storeDir, const std::wstring &entryDir, std::wstring *why) {
    DWORD e = t.MakeDirectory(storeDir);
    if (e != ERROR_SUCCESS) return Fail(why, Format(L"%s cannot be made (%lu)", storeDir.c_str(), e));
    // Ids are never reused, and the store is the administrators' own, so this cannot race.
    if (Exists(entryDir)) return Fail(why, Leaf(entryDir) + L" is already taken");
    e = t.MakeDirectory(entryDir);
    if (e != ERROR_SUCCESS) return Fail(why, Format(L"%s cannot be made (%lu)", entryDir.c_str(), e));
    return true;
}

bool WriteWallpaper(const Target &t, const std::wstring &id, StagedWallpaper &w, std::wstring *why) {
    const std::wstring dir = In(t, WallpaperDir(id));
    if (!NewEntry(t, In(t, WallpapersDir()), dir, why)) return false;
    w.info.id = id;
    const std::string ini = ToUtf8(SerializeWallpaperInfo(w.info));
    DWORD e = ERROR_SUCCESS;
    if (w.info.kind == WallpaperKind::Scene) {
        std::set<std::wstring> dirs;
        for (const auto &[name, h] : w.sceneFiles) {
            std::wstring path = dir + L"\\" + name; std::replace(path.begin(), path.end(), L'/', L'\\');
            const size_t slash = name.find(L'/');
            if (slash != std::wstring::npos && dirs.insert(name.substr(0, slash)).second) e = t.MakeDirectory(dir + L"\\" + name.substr(0, slash));
            if (e == ERROR_SUCCESS) e = t.CopyInto(h.get(), path);
            if (e != ERROR_SUCCESS) break;
        }
        if (e == ERROR_SUCCESS) e = t.WriteBytes(dir + L"\\scene.xml", w.sceneXml.data(), w.sceneXml.size());
    }
    if (w.info.kind == WallpaperKind::Web) {
        e = t.CopyInto(w.pak.get(), In(t, WallpaperWebPakPath(id)));
        if (e == ERROR_SUCCESS) e = t.WriteBytes(In(t, WallpaperWebSettingsPath(id)), w.settingsXml.data(), w.settingsXml.size());
        if (e == ERROR_SUCCESS) e = t.CopyInto(w.still.get(), In(t, WallpaperStillPath(id)));
    }
    if (w.image) e = t.CopyInto(w.image.get(), In(t, WallpaperImagePath(id)));
    if (w.hdrImage) {
        e = t.CopyInto(w.hdrImage.get(), In(t, WallpaperHdrImagePath(id)));
        if (e == ERROR_SUCCESS) e = t.CopyInto(w.still.get(), In(t, WallpaperStillPath(id)));
    }
    if (e == ERROR_SUCCESS && w.video) e = t.CopyInto(w.video.get(), In(t, WallpaperVideoPath(id)));
    if (e == ERROR_SUCCESS && w.audio) e = t.CopyInto(w.audio.get(), In(t, WallpaperAudioPath(id)));
    if (HdrVideoOf(w.info) != HdrTransfer::None) {
        if (e == ERROR_SUCCESS) e = t.CopyInto(w.hdr.get(), In(t, WallpaperHdrVideoPath(id)));
        if (e == ERROR_SUCCESS && w.fallback) e = t.CopyInto(w.fallback.get(), In(t, WallpaperFallbackPath(id)));
        if (e == ERROR_SUCCESS && w.still) e = t.CopyInto(w.still.get(), In(t, WallpaperStillPath(id)));
    }
    // wallpaper.ini last: until it is there, nothing reads the entry.
    if (e == ERROR_SUCCESS) e = t.WriteBytes(In(t, WallpaperInfoPath(id)), ini.data(), ini.size());
    if (e != ERROR_SUCCESS) {
        t.RemoveTree(dir);
        return Fail(why, Format(L"writing wallpaper %s failed (%lu)", id.c_str(), e));
    }
    return true;
}

// An HDR video installed already, which a theme package names again, takes what this machine has made of it now
// and the entry lacks. still.bmp and fallback.mp4 are not part of what the wallpaper is (they are not hashed, and a
// package never carries them), so an entry installed where they could not be made would otherwise never get them.
// Each is added only where the entry has none -- what is there is never replaced -- once it has passed the checks a
// new entry's pass (ReadStagedHdr: a canonical bitmap of the video's size; an SDR video laid out as video.mp4 is),
// and only to an entry whose wallpaper.ini says it is this very video (its hash, light, codec and size). Written
// administrators-only, as every file of an entry is. Best effort, after the theme is in: the entry is whole without
// them, so failing to add one is only logged.
void AddWhatThisMachineMade(const Target &t, const std::wstring &id, const WallpaperInfo &installed, StagedWallpaper &w) {
    const HdrTransfer light = HdrVideoOf(w.info);
    if (light == HdrTransfer::None || HdrVideoOf(installed) != light || installed.codec != w.info.codec || installed.sha256 != w.info.sha256 ||
        installed.width != w.info.width || installed.height != w.info.height)
        return;
    const std::pair<Handle *, std::wstring> made[] = {{&w.still, In(t, WallpaperStillPath(id))}, {&w.fallback, In(t, WallpaperFallbackPath(id))}};
    for (const auto &[file, path] : made) {
        if (!*file || Exists(path)) continue;
        if (!Rewind(file->get())) continue;
        const DWORD e = t.CopyInto(file->get(), path);
        if (e == ERROR_SUCCESS) ALOG(L"package: wallpaper %s had no %s; this machine's is added", id.c_str(), Leaf(path).c_str());
        else ALOG(L"package: wallpaper %s: %s cannot be added (%lu)", id.c_str(), Leaf(path).c_str(), e);
    }
}

// An installed format 2 component's key, its files read as installed ones are (trusted); empty
// when any of them cannot be.
std::string InstalledFormat2Key(const Target &t, const std::wstring &id) {
    const std::wstring dir = In(t, ComponentDir(id));
    std::vector<uint8_t> source;
    std::vector<std::wstring> names;
    std::wstring why;
    if (!ReadInstalled(t, In(t, ComponentAlcPath(id)), alc::kMaxBytes, &source, &why) || !Format2Files(dir, &names)) return "";
    std::vector<std::pair<std::wstring, std::vector<uint8_t>>> files;
    for (const std::wstring &name : names) {
        std::wstring native = name;
        std::replace(native.begin(), native.end(), L'/', L'\\');
        std::vector<uint8_t> bytes;
        if (!ReadInstalled(t, dir + L"\\" + native, package::kMaxPartBytes, &bytes, &why)) return "";
        files.emplace_back(name, std::move(bytes));
    }
    return Format2Key(source, std::move(files));
}

bool WriteComponent(const Target &t, const std::wstring &id, const std::string &text, std::wstring *why) {
    const std::wstring dir = In(t, ComponentDir(id));
    if (!NewEntry(t, In(t, ComponentsDir()), dir, why)) return false;
    const DWORD e = t.WriteBytes(In(t, ComponentFilePath(id)), text.data(), text.size());
    if (e != ERROR_SUCCESS) {
        t.RemoveTree(dir);
        return Fail(why, Format(L"writing component %s failed (%lu)", id.c_str(), e));
    }
    return true;
}

// Into the entry `dir` of components\, which must not be there yet.
bool WriteFormat2(const Target &t, const std::wstring &dir, const StagedFormat2 &c, std::wstring *why) {
    if (!NewEntry(t, In(t, ComponentsDir()), dir, why)) return false;
    DWORD e = ERROR_SUCCESS;
    std::set<std::wstring> made;
    for (const auto &[rel, bytes] : c.files) {
        for (size_t slash = rel.find(L'\\'); e == ERROR_SUCCESS && slash != std::wstring::npos; slash = rel.find(L'\\', slash + 1))
            if (made.insert(rel.substr(0, slash)).second) e = t.MakeDirectory(dir + L"\\" + rel.substr(0, slash));
        if (e == ERROR_SUCCESS) e = t.WriteBytes(dir + L"\\" + rel, bytes.data(), bytes.size());
        if (e != ERROR_SUCCESS) break;
    }
    // component.alc last: until it is there, nothing reads the entry as format 2.
    if (e == ERROR_SUCCESS) e = t.WriteBytes(dir + L"\\component.alc", c.alc.data(), c.alc.size());
    if (e != ERROR_SUCCESS) {
        t.RemoveTree(dir);
        return Fail(why, Format(L"writing component %s failed (%lu)", Leaf(dir).c_str(), e));
    }
    return true;
}

bool WriteTheme(const Target &t, const std::wstring &id, const theme::Theme &th, std::wstring *why) {
    const std::string text = theme::Normalize(th);
    theme::Theme again;
    std::wstring reason;
    // What is written must read back, or the theme could be stored but never shown.
    if (!theme::Parse(text, theme::Form::Installed, &again, &reason)) return Fail(why, L"theme.xml " + reason);
    const std::wstring dir = In(t, ThemeDir(id));
    if (!NewEntry(t, In(t, ThemesDir()), dir, why)) return false;
    const DWORD e = t.WriteBytes(In(t, ThemeFilePath(id)), text.data(), text.size());
    if (e != ERROR_SUCCESS) {
        t.RemoveTree(dir);
        return Fail(why, Format(L"writing theme %s failed (%lu)", id.c_str(), e));
    }
    return true;
}

// A fresh id that names nothing in `storeDir` and was not handed out in this command.
std::wstring FreshId(const std::wstring &storeDir, std::set<std::wstring> *taken) {
    for (;;) {
        const std::wstring id = RandomHex(8);
        if (!taken->count(id) && !Exists(storeDir + L"\\" + id)) {
            taken->insert(id);
            return id;
        }
    }
}

int Refused(const wchar_t *what, const std::wstring &why) {
    ALOG(L"%s: %s", what, why.c_str());
    return commit::kFailed;
}

}  // namespace

const Target &Disk() {
    static const Disk_ disk;
    return disk;
}

bool Target::ReadSettings(Settings *out) const {
    const std::wstring path = paths::SettingsPath();
    std::vector<uint8_t> bytes;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        *out = Settings{};
        return true;  // no settings.ini: nothing is named
    }
    if (!secure::ReadFileBytes(path, &bytes, kMaxSettingsBytes)) return false;
    std::vector<std::wstring> problems;
    *out = ParseSettings(FromUtf8(WithoutBom(bytes)), &problems);
    return problems.empty() || (problems.size() == 1 && problems.front().find(L"no valid theme") != std::wstring::npos);
}

DWORD Target::Move(const std::wstring &from, const std::wstring &to) const {
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) ? ERROR_SUCCESS : GetLastError();
}

// A component's value names a library file by its id: a font file, for a font (files.h); so does a
// plugin's file setting, a sound or a font (plugin.h). Any value shaped like an id counts, so that
// a file is never taken away from under a setting.
void FilesNamedBy(const skin::Values &values, std::set<std::wstring> *named) {
    for (const auto &[key, value] : values)
        if (files::IsFileId(value)) named->insert(value);
}

std::set<std::wstring> FilesNamedBy(const Settings &settings) {
    std::set<std::wstring> named;
    for (const auto &[theme, o] : settings.themeOverrides) {
        for (const auto &[instance, i] : o.instances) FilesNamedBy(i.values, &named);
        FilesNamedBy(o.wallpaperValues, &named);
        if (o.greetingSounds)
            for (const std::wstring &ref : *o.greetingSounds)
                if (files::IsFileId(ref)) named.insert(ref);
        if (o.music)
            for (const std::wstring &file : MusicFiles(*o.music)) named.insert(file);
        if (o.still && files::IsFileId(*o.still)) named.insert(*o.still);
    }
    return named;
}

bool FilesNamedByThemes(const Target &t, std::set<std::wstring> *named) {
    for (const std::wstring &id : Entries(In(t, ThemesDir()))) {
        std::vector<uint8_t> bytes;
        theme::Theme th;
        std::wstring why;
        if (!ReadInstalled(t, In(t, ThemeFilePath(id)), theme::kMaxBytes, &bytes, &why) ||
            !theme::Parse(std::string_view((const char *)bytes.data(), bytes.size()), theme::Form::Installed, &th, &why)) {
            ALOG(L"file: theme %s cannot be read (%s)", id.c_str(), why.c_str());
            return false;
        }
        for (const std::wstring &file : MusicFiles(th.music)) named->insert(file);
        for (const theme::GreetingSound &s : th.greeting.sounds) named->insert(s.ref);
        for (const theme::Layer &l : th.layers)
            if (!l.OfScene()) named->insert(l.shape);
        for (const theme::Instance &i : th.components) FilesNamedBy(i.sets, named);
    }
    return true;
}

void RemoveUnnamedFiles(const Target &t, const std::wstring &keep) {
    Settings settings;
    if (!t.ReadSettings(&settings)) {
        ALOG(L"file: settings.ini could not be read cleanly -- no library file is removed");
        return;
    }
    std::set<std::wstring> named = FilesNamedBy(settings);
    if (!FilesNamedByThemes(t, &named)) {
        ALOG(L"file: a theme could not be read -- no library file is removed");
        return;
    }
    const std::wstring dir = In(t, files::Dir());
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const uint64_t nowTicks = ((uint64_t)now.dwHighDateTime << 32) | now.dwLowDateTime;
    constexpr uint64_t kYoung = 10ull * 60 * 10'000'000;  // ten minutes, in FILETIME ticks
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return;
    struct Seen {
        std::wstring name, id;
        uint64_t written;
    };
    std::vector<Seen> seen;
    std::set<std::wstring> fonts;  // ids with a font file, whose .ini goes nowhere either
    do {
        const std::wstring name = fd.cFileName;
        const size_t dot = name.find(L'.');
        if (dot == std::wstring::npos || (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) continue;
        const std::wstring id = name.substr(0, dot), ext = name.substr(dot + 1);
        if (!files::IsFileId(id)) continue;
        // A font file stays until it is removed by name (RemoveFile): the user keeps fonts to choose
        // from, whether a theme names them yet or not.
        if (EqualsNoCase(ext, L"ttf") || EqualsNoCase(ext, L"otf") || EqualsNoCase(ext, L"ttc")) fonts.insert(id);
        seen.push_back({name, id, ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime});
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    std::vector<std::wstring> gone;
    for (const Seen &s : seen)
        if (s.id != keep && !named.count(s.id) && !fonts.count(s.id) && s.written + kYoung <= nowTicks) gone.push_back(s.name);
    for (const std::wstring &name : gone) {
        const DWORD e = t.RemoveTree(dir + L"\\" + name);
        ALOG(L"file: %s, which no theme names, %s", name.c_str(), e == ERROR_SUCCESS ? L"is removed" : L"could not be removed");
    }
}

int RemoveFile(const Target &t, const std::wstring &id) {
    if (!files::IsFileId(id)) return commit::kBadArgs;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"file: data directory", why);
    const std::wstring dir = In(t, files::Dir());
    // The file itself first and its .ini last, so that what is left of a removal that stops halfway
    // is never listed: a file is listed by its .ini and only with the file beside it (files::Load).
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW((dir + L"\\" + id + L".*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = fd.cFileName;
            if (name.size() > id.size() + 1 && name.compare(0, id.size() + 1, id + L".") == 0 &&
                !(fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                names.push_back(name);
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    std::stable_partition(names.begin(), names.end(), [](const std::wstring &n) {
        return !(n.size() > 4 && EqualsNoCase(std::wstring_view(n).substr(n.size() - 4), L".ini"));
    });
    for (const std::wstring &name : names) {
        const DWORD e = t.RemoveTree(dir + L"\\" + name);
        if (e != ERROR_SUCCESS) {
            ALOG(L"file: %s could not be removed (%lu)", name.c_str(), e);
            return commit::kFailed;
        }
        ALOG(L"file: %s is removed", name.c_str());
    }
    return commit::kOk;
}

int CommitFile(const Target &t, const std::wstring &dir, const std::wstring &kind, std::wstring *idOut) {
    if (!IsImportDir(dir) || (kind != L"audio" && kind != L"font" && kind != L"image" && kind != L"video" && kind != L"picture" &&
                               kind != L"shape"))
        return commit::kBadArgs;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"file: data directory", why);
    if (kind == L"shape") {
        StagedShape m;
        bool wrote = false;
        if (!ReadStagedShape(dir, &m, &why)) return Refused(L"file: refused", why);
        if (!KeepShape(t, m, &wrote, &why)) return Refused(L"file", why);
        RemoveUnnamedFiles(t, m.info.id);
        if (idOut) *idOut = m.info.id;
        return commit::kOk;
    }
    if (kind == L"picture") {
        StagedPicture p;
        bool wrote = false;
        if (!ReadStagedPicture(dir, &p, &why)) return Refused(L"file: refused", why);
        if (!KeepPicture(t, p, &wrote, &why)) return Refused(L"file", why);
        RemoveUnnamedFiles(t, p.info.id);
        if (idOut) *idOut = p.info.id;
        return commit::kOk;
    }
    if (kind == L"image" || kind == L"video") {
        StagedMedia m;
        if (!ReadStagedMedia(dir, kind == L"image" ? files::Kind::Image : files::Kind::Video, &m, &why))
            return Refused(L"file: refused", why);
        if (!KeepMedia(t, m, &why)) return Refused(L"file", why);
        RemoveUnnamedFiles(t, m.info.id);
        if (idOut) *idOut = m.info.id;
        return commit::kOk;
    }
    if (kind == L"font") {
        StagedFont f;
        bool wrote = false;
        if (!ReadStagedFont(dir, &f, &why)) return Refused(L"file: refused", why);
        if (!KeepFont(t, f, &wrote, &why)) return Refused(L"file", why);
        RemoveUnnamedFiles(t, f.info.id);
        if (idOut) *idOut = f.info.id;
        return commit::kOk;
    }
    StagedSound s;
    if (!ReadStagedSound(dir, &s, &why)) return Refused(L"file: refused", why);
    bool wrote = false;
    if (!KeepSound(t, s, &wrote, &why)) return Refused(L"file", why);
    const std::wstring id = s.info.id;
    RemoveUnnamedFiles(t, id);
    if (idOut) *idOut = id;
    return commit::kOk;
}

std::wstring In(const Target &t, const std::wstring &dataPath) {
    const std::wstring data = library::Dir();
    if (dataPath.size() < data.size() || dataPath.compare(0, data.size(), data) != 0) return dataPath;
    return t.Root() + dataPath.substr(data.size());
}

bool IsImportName(std::wstring_view leaf) {
    if (leaf.size() != 12) return false;
    for (wchar_t ch : leaf)
        if (!((ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f'))) return false;
    return true;
}

bool IsImportDir(const std::wstring &dir) {
    if (!paths::IsPlainAbsolute(dir)) return false;
    const size_t a = dir.find_last_of(L'\\');
    const size_t b = a == std::wstring::npos || a == 0 ? std::wstring::npos : dir.find_last_of(L'\\', a - 1);
    const size_t c = b == std::wstring::npos || b == 0 ? std::wstring::npos : dir.find_last_of(L'\\', b - 1);
    if (c == std::wstring::npos) return false;
    if (!IsImportName(std::wstring_view(dir).substr(a + 1))) return false;
    if (!EqualsNoCase(std::wstring_view(dir).substr(b + 1, a - b - 1), L"import") ||
        !EqualsNoCase(std::wstring_view(dir).substr(c + 1, b - c - 1), L"AnimeLogon"))
        return false;
    return GetDriveTypeW(dir.substr(0, 3).c_str()) == DRIVE_FIXED;
}

int CommitWallpaper(const Target &t, const std::wstring &id, const std::wstring &dir) {
    // The bundled wallpaper's id is install.exe's; nothing imported goes in under it.
    if (!IsWallpaperId(id) || id == kBundledWallpaper || !IsImportDir(dir)) return commit::kBadArgs;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"wallpaper: data directory", why);
    StagedWallpaper w;
    if (!ReadStagedWallpaper(dir, &w, &why)) return Refused(L"wallpaper: refused", why);
    if (!WriteWallpaper(t, id, w, &why)) return Refused(L"wallpaper", why);
    return commit::kOk;
}

int RemoveWallpaper(const Target &t, const std::wstring &id) {
    if (!IsWallpaperId(id)) return commit::kBadArgs;
    // The default theme's wallpaper stays: it is only ever named for removal along with something
    // that happened to share its payload (a theme package or Workshop item made from the default
    // theme), and the rest of the same command line still goes ahead.
    if (id == kBundledWallpaper) return commit::kOk;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"wallpaper: data directory", why);
    // A plugin's program holds its files open while it runs; nothing else ever runs from here.
    plugin::EndProcessesIn(In(t, WallpaperDir(id)));
    // What a web wallpaper's page stored on the lock screen goes with it (wallpaper.h PageStoragePath).
    const std::wstring stored = In(t, PageStoragePath(id));
    if (!DeleteFileW(stored.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND)
        ALOG(L"remove: what the page of %s stored could not be deleted (%lu)", id.c_str(), GetLastError());
    return t.RemoveTree(In(t, WallpaperDir(id))) == ERROR_SUCCESS ? commit::kOk : commit::kFailed;
}

int SetFeedLock(const Target &t, bool locked) {
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"feed: data directory", why);
    const std::wstring file = In(t, paths::FeedLockPath());
    if (locked) {
        static const char kText[] = "locked\n";
        const DWORD e = t.WriteBytes(file, kText, sizeof kText - 1);
        if (e != ERROR_SUCCESS) {
            ALOG(L"feed: the Feed page could not be locked (%lu)", e);
            return commit::kFailed;
        }
        ALOG(L"feed: the Feed page is locked");
        return commit::kOk;
    }
    if (!DeleteFileW(file.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND) {
        ALOG(L"feed: the Feed page could not be unlocked (%lu)", GetLastError());
        return commit::kFailed;
    }
    ALOG(L"feed: the Feed page is unlocked");
    return commit::kOk;
}

namespace {

// One of the files the logon screen counts failures in, named `what` in the log, with whatever `forget`
// takes out of its text: kOk when there was nothing to forget, or it is gone now (`*forgot`). `forget`
// returns false when there is nothing; a text it leaves empty deletes the file.
int ForgetIn(const Target &t, const std::wstring &path, const wchar_t *what, const std::function<bool(std::string *)> &forget,
             bool *forgot) {
    const std::wstring file = In(t, path);
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) return commit::kOk;
    const std::wstring says = std::wstring(L"retry: ") + what;
    std::wstring why;
    std::vector<uint8_t> bytes;
    if (!t.Trusted(file, &why)) return Refused(says.c_str(), why);
    if (!secure::ReadFileBytes(file, &bytes, 64 * 1024)) return Refused(says.c_str(), L"it could not be read");
    std::string text((const char *)bytes.data(), bytes.size());
    if (!forget(&text)) return commit::kOk;
    DWORD e = ERROR_SUCCESS;
    if (!text.empty()) e = t.WriteBytes(file, text.data(), text.size());
    else if (!DeleteFileW(file.c_str())) e = GetLastError();
    if (e != ERROR_SUCCESS) {
        ALOG(L"%s could not be written (%lu)", says.c_str(), e);
        return commit::kFailed;
    }
    *forgot = true;
    return commit::kOk;
}

}  // namespace

int RetryWallpaper(const Target &t, const std::wstring &id) {
    if (!IsWallpaperId(id)) return commit::kBadArgs;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"retry: data directory", why);
    bool forgot = false;
    int code = ForgetIn(t, wallhealth::Path(), L"scene-health.ini", [&](std::string *text) {
        std::map<std::wstring, wallhealth::Entry> entries = wallhealth::Parse(*text);
        if (!entries.erase(id)) return false;
        *text = wallhealth::Serialize(entries);
        return true;
    }, &forgot);
    if (code != commit::kOk) return code;
    // A plugin's: the count that keeps it from starting first, then the one the settings app shows.
    code = ForgetIn(t, plugin::HealthPath(), L"plugin-health.ini", [&](std::string *text) {
        plugin::Health health;
        if (!plugin::ParseHealth(*text, &health) || health.id != id) return false;
        text->clear();
        return true;
    }, &forgot);
    if (code != commit::kOk) return code;
    code = ForgetIn(t, plugin::RunsPath(), L"plugin-runs.ini", [&](std::string *text) {
        std::map<std::wstring, plugin::Run> runs = plugin::ParseRuns(*text);
        const auto run = runs.find(id);
        if (run == runs.end() || !run->second.failures) return false;
        run->second.failures = 0;
        *text = ToUtf8(plugin::SerializeRuns(runs));
        return true;
    }, &forgot);
    if (code != commit::kOk) return code;
    if (forgot) ALOG(L"retry: the logon screen will try %s again", id.c_str());
    else ALOG(L"retry: %s has no failures to forget", id.c_str());
    return commit::kOk;
}

// Whether the wallpaper directory `dir`, whose wallpaper.ini (`ini`) says it holds plugin `id`, holds
// that plugin as --commit-plugin installed it: its plugin.xml is there, trusted, the one whose SHA-256
// wallpaper.ini recorded, and names that id at the version recorded. What plugin::CheckInstalled asks
// of it before each start, but through `t`, and without the questions of whether this build would
// start it. An entry that only says it is a plugin is none.
static bool InstalledPlugin(const Target &t, const std::wstring &dir, const WallpaperInfo &ini, const std::wstring &id,
                            std::wstring *why) {
    if (ini.sha256.empty()) return Fail(why, L"wallpaper.ini records no plugin.xml");
    std::vector<uint8_t> xml;
    if (!ReadInstalled(t, dir + L"\\" + plugin::kManifestName, package::kMaxPluginManifestBytes, &xml, why)) return false;
    if (Sha256Of(xml.data(), xml.size()) != ini.sha256) return Fail(why, L"plugin.xml is not the one wallpaper.ini records");
    plugin::Manifest m;
    std::wstring reason;
    if (!plugin::ParseManifest(std::string_view((const char *)xml.data(), xml.size()), &m, &reason))
        return Fail(why, L"plugin.xml " + reason);
    if (m.id != id || m.version != ini.pluginVersion) return Fail(why, L"plugin.xml and wallpaper.ini disagree");
    return true;
}

int CommitPlugin(const Target &t, const std::wstring &dir, PluginResult *result) {
    if (!IsImportDir(dir)) return commit::kBadArgs;
    constexpr const wchar_t *kArchiveName = L"plugin.alplugin";
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"plugin: data directory", why);
    if (!HoldsExactly(dir, {kArchiveName}, {}, &why)) return Refused(L"plugin: refused", why);
    // The archive is opened once, refusing a link or a file with another name as every staged file
    // is, and no one can write it while it stays open; everything below reads it through that one
    // handle, which the reader takes. Nothing is written unless all of it verifies.
    plugin::Checked c;
    const HANDLE archive = secure::OpenPlainFile(dir + L"\\" + kArchiveName, &why);
    if (archive == INVALID_HANDLE_VALUE) return Refused(L"plugin: refused", std::wstring(kArchiveName) + L" " + why);
    if (!plugin::CheckArchiveHandle(archive, &c, &why)) return Refused(L"plugin: refused", why);
    // A program that carries a signature writes no plugin its maintainer does not vouch for, however
    // it is asked to (plugin.h OnlyVouched). Nothing of the plugin is read past here before this.
    if (plugin::OnlyVouched() && !c.vouched) return Refused(L"plugin: refused", plugin::kNotVouched);
    const plugin::Manifest &m = c.manifest;
    if (!IsWallpaperId(m.id) || m.id == kBundledWallpaper) return Refused(L"plugin: refused", L"its id is not one a wallpaper may have");
    for (const wchar_t *kept : {kInfoName, plugin::kStillName})
        if (m.Find(ToUtf8(kept))) return Refused(L"plugin: refused", std::wstring(L"it lists a file named ") + kept);

    const std::wstring target = In(t, WallpaperDir(m.id));
    const std::wstring incoming = target + L".new", outgoing = target + L".old";
    std::wstring previous;
    if (Exists(target)) {
        // Only an earlier version of this plugin is replaced; the same version is left as it is,
        // each plugin being installed once. A directory without a wallpaper.ini that reads is no
        // wallpaper at all, and is replaced too; so is an entry that says it is a plugin without
        // being the one installed under this id (InstalledPlugin), whatever version it claims.
        std::vector<uint8_t> bytes;
        WallpaperInfo old;
        std::wstring reason;
        if (ReadInstalled(t, In(t, WallpaperInfoPath(m.id)), kMaxIniBytes, &bytes, nullptr) &&
            ParseWallpaperInfo(FromUtf8(WithoutBom(bytes)), &old, &reason)) {
            if (old.kind != WallpaperKind::Plugin) return Refused(L"plugin: refused", L"its id belongs to another wallpaper");
            if (!InstalledPlugin(t, target, old, m.id, &reason)) {
                ALOG(L"plugin: %s holds no installed plugin (%s); it is replaced", m.id.c_str(), reason.c_str());
            } else {
                if (plugin::CompareVersions(m.version, old.pluginVersion) < 0)
                    return Refused(L"plugin: refused", L"version " + m.version + L" is older than the installed " + old.pluginVersion);
                if (plugin::CompareVersions(m.version, old.pluginVersion) == 0) {
                    ALOG(L"plugin: %s %s is installed already; nothing written", m.id.c_str(), m.version.c_str());
                    if (result) *result = {m.id, m.version, old.pluginVersion, true};
                    return commit::kOk;
                }
                previous = old.pluginVersion;
            }
        }
    }

    // Leftovers of a run that was cut short.
    t.RemoveTree(incoming);
    t.RemoveTree(outgoing);
    DWORD e = t.MakeDirectory(In(t, WallpapersDir()));
    if (e == ERROR_SUCCESS) e = t.MakeDirectory(incoming);
    if (e != ERROR_SUCCESS) return Refused(L"plugin", Format(L"%s cannot be made (%lu)", incoming.c_str(), e));
    std::set<std::wstring> made;
    std::vector<uint8_t> bytes, still;
    for (const package::Entry &entry : c.reader->Entries()) {
        if (entry.kind != package::Kind::PluginFile) continue;
        const plugin::File *f = m.Find(entry.name);
        const std::wstring path = plugin::LocalPath(incoming, entry.name);
        for (size_t slash = path.find(L'\\', incoming.size() + 1); e == ERROR_SUCCESS && slash != std::wstring::npos;
             slash = path.find(L'\\', slash + 1))
            if (made.insert(path.substr(0, slash)).second) e = t.MakeDirectory(path.substr(0, slash));
        // The bytes written are the bytes hashed, read once more through the open archive.
        if (e == ERROR_SUCCESS && (!f || !c.reader->Read(entry, package::kMaxPluginFileBytes, &bytes, &why) ||
                                   Sha256Of(bytes.data(), bytes.size()) != f->sha256))
            e = ERROR_INVALID_DATA;
        // What is under engine/ the signed-in user may run too, for the settings app's preview
        // (pluginpreview.h); everything else only read.
        const bool program = entry.name.rfind("engine/", 0) == 0;
        if (e == ERROR_SUCCESS)
            e = program ? t.WriteProgram(path, bytes.data(), bytes.size()) : t.WriteBytes(path, bytes.data(), bytes.size());
        if (e != ERROR_SUCCESS) break;
        if (entry.name == m.still) still = bytes;
    }
    // Its signature, kept to be checked again each time it starts (plugin.h CheckInstalled).
    if (e == ERROR_SUCCESS && !c.signature.empty())
        e = t.WriteBytes(incoming + L"\\" + plugin::kSignatureName, c.signature.data(), c.signature.size());
    // The still as the logon screen reads pictures. Its bytes come from the plugin, whose program
    // is about to run as SYSTEM anyway, so this one picture is decoded here rather than as the
    // signed-in user, as every picture from anywhere else is (image.h).
    if (e == ERROR_SUCCESS) {
        image::Picture picture;
        std::wstring reason;
        if (image::NormalizeBytes(still.data(), still.size(), &picture, &reason) != image::Status::Ok) {
            t.RemoveTree(incoming);
            return Refused(L"plugin: refused", L"its still picture cannot be read: " + reason);
        }
        const std::vector<uint8_t> bmp = bitmap::Build(picture.width, picture.height, picture.bgra.data(), picture.bgra.size());
        e = bmp.empty() ? ERROR_INVALID_DATA : t.WriteBytes(incoming + L"\\" + plugin::kStillName, bmp.data(), bmp.size());
    }
    if (e == ERROR_SUCCESS) e = t.WriteBytes(incoming + L"\\" + plugin::kManifestName, c.xml.data(), c.xml.size());
    if (e == ERROR_SUCCESS) {
        WallpaperInfo info;
        info.kind = WallpaperKind::Plugin;
        info.name = m.Name(L"zh-Hans");
        info.width = m.width;
        info.height = m.height;
        info.pluginVersion = m.version;
        info.pluginContract = m.contract;
        info.pluginCoverGain = m.coverGain;
        info.pluginCoverOffset = m.coverOffset;
        // What the plugin is held to each time before its program starts (plugin::CheckInstalled).
        info.sha256 = c.sha256;
        SYSTEMTIME st;
        GetLocalTime(&st);
        info.importedAt = Format(L"%04u-%02u-%02uT%02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        const std::string ini = ToUtf8(SerializeWallpaperInfo(info));
        // wallpaper.ini last: until it is there, nothing reads the entry.
        e = t.WriteBytes(incoming + L"\\" + kInfoName, ini.data(), ini.size());
    }
    if (e != ERROR_SUCCESS) {
        t.RemoveTree(incoming);
        return Refused(L"plugin", Format(L"writing plugin %s failed (%lu)", m.id.c_str(), e));
    }

    // The swap: the old directory out of the way, the new one into its place, the old one gone.
    const bool replacing = Exists(target);
    if (replacing) {
        if (!plugin::EndProcessesIn(target)) ALOG(L"plugin: a program running from %s could not be ended", target.c_str());
        e = t.Move(target, outgoing);
        if (e != ERROR_SUCCESS) {
            t.RemoveTree(incoming);
            return Refused(L"plugin", Format(L"the installed plugin %s cannot be moved aside (%lu)", m.id.c_str(), e));
        }
    }
    e = t.Move(incoming, target);
    if (e != ERROR_SUCCESS) {
        if (replacing) t.Move(outgoing, target);
        t.RemoveTree(incoming);
        return Refused(L"plugin", Format(L"plugin %s cannot be put in place (%lu)", m.id.c_str(), e));
    }
    if (replacing && t.RemoveTree(outgoing) != ERROR_SUCCESS) ALOG(L"plugin: %s could not be removed", outgoing.c_str());
    ALOG(L"plugin: %s %s installed%s%s", m.id.c_str(), m.version.c_str(), previous.empty() ? L"" : L" in place of ",
         previous.c_str());
    if (result) *result = {m.id, m.version, previous};
    return commit::kOk;
}

int CommitComponent(const Target &t, const std::wstring &id, const std::wstring &dir) {
    if (!IsHex16(id) || !IsImportDir(dir)) return commit::kBadArgs;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"component: data directory", why);
    if (Exists(dir + L"\\component.alc")) {
        StagedFormat2 c;
        format2::Size size;
        if (!ReadStagedFormat2(dir, &c, &why, &size)) return Refused(L"component: refused", why);
        if (!WriteFormat2(t, In(t, ComponentDir(id)), c, &why)) return Refused(L"component", why);
        return commit::kOk;
    }
    std::string text;
    if (!HoldsExactly(dir, {kComponentName}, {}, &why) || !ReadStagedComponent(dir + L"\\" + kComponentName, &text, &why))
        return Refused(L"component: refused", why);
    if (!WriteComponent(t, id, text, &why)) return Refused(L"component", why);
    return commit::kOk;
}

// The names in `dir`, component.alc last, without a component's data.
static std::vector<std::wstring> InstalledNames(const std::wstring &dir) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd;
    const HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return names;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L".." ||
            std::any_of(std::begin(componentdata::kDataNames), std::end(componentdata::kDataNames), [&](const wchar_t *d) { return _wcsicmp(d, name.c_str()) == 0; }))
            continue;
        names.push_back(name);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    std::stable_partition(names.begin(), names.end(), [](const std::wstring &n) { return n != L"component.alc"; });
    return names;
}

// Its data stays where it is, in the component's folder: only the service may touch those files (an
// administrator cannot even move them). The files it was installed with are moved out and the new ones in,
// component.alc first out and last in: without it, nothing reads the folder as a component.
int UpdateComponent(const Target &t, const std::wstring &id, const std::wstring &dir) {
    if (!IsHex16(id) || !IsImportDir(dir)) return commit::kBadArgs;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"component: data directory", why);
    StagedFormat2 c;
    format2::Size size;
    if (!ReadStagedFormat2(dir, &c, &why, &size)) return Refused(L"component: refused", why);
    const std::wstring target = In(t, ComponentDir(id)), incoming = target + L".new", outgoing = target + L".old";
    if (!Exists(target)) return Refused(L"component", id + L" is not installed");
    // Moves `names` from one folder to another; those moved are put back when one cannot be. What is being
    // read cannot be moved; whoever reads it (a preview, the service) is done at once.
    auto move = [&t](const std::vector<std::wstring> &names, const std::wstring &from, const std::wstring &to) {
        for (size_t i = 0; i < names.size(); ++i) {
            DWORD e = ERROR_SUCCESS;
            for (int attempt = 0; attempt < 20; ++attempt) {
                e = t.Move(from + L"\\" + names[i], to + L"\\" + names[i]);
                if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED) break;
                Sleep(50);
            }
            if (e == ERROR_SUCCESS) continue;
            while (i-- > 0) t.Move(to + L"\\" + names[i], from + L"\\" + names[i]);
            return e;
        }
        return (DWORD)ERROR_SUCCESS;
    };
    // Left by an update that was cut short: files of a component, never its data.
    t.RemoveTree(incoming);
    t.RemoveTree(outgoing);
    if (!WriteFormat2(t, incoming, c, &why)) return Refused(L"component", why);
    std::vector<std::wstring> old = InstalledNames(target);
    std::reverse(old.begin(), old.end());
    DWORD e = t.MakeDirectory(outgoing);
    if (e == ERROR_SUCCESS) e = move(old, target, outgoing);
    if (e == ERROR_SUCCESS) {
        e = move(InstalledNames(incoming), incoming, target);
        if (e != ERROR_SUCCESS) {
            std::reverse(old.begin(), old.end());
            move(old, outgoing, target);
        }
    }
    const DWORD ignored = t.RemoveTree(incoming);
    if (e != ERROR_SUCCESS) {
        // Emptied again, unless the files could not be put back: then they are kept beside it.
        RemoveDirectoryW(outgoing.c_str());
        return Refused(L"component", Format(L"component %s cannot be put in place (%lu)", id.c_str(), e));
    }
    if (t.RemoveTree(outgoing) != ERROR_SUCCESS || ignored != ERROR_SUCCESS) ALOG(L"component: what was left of updating %s could not be removed", id.c_str());
    // Installed now, for the library, which tells its pictures apart by that (components.h ComponentEntry).
    if (const HANDLE h = CreateFileW(target.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        h != INVALID_HANDLE_VALUE) {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        SetFileTime(h, &now, nullptr, nullptr);
        CloseHandle(h);
    }
    ALOG(L"component: %s updated", id.c_str());
    return commit::kOk;
}

int RemoveComponent(const Target &t, const std::wstring &id) {
    if (!IsHex16(id)) return commit::kBadArgs;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"component: data directory", why);
    return t.RemoveTree(In(t, ComponentDir(id))) == ERROR_SUCCESS ? commit::kOk : commit::kFailed;
}

int CommitTheme(const Target &t, const std::wstring &id, const std::wstring &dir) {
    if (!IsHex16(id) || !IsImportDir(dir)) return commit::kBadArgs;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"theme: data directory", why);
    theme::Theme th;
    if (!HoldsExactly(dir, {kThemeName}, {}, &why) || !ReadStagedTheme(dir + L"\\" + kThemeName, theme::Form::Installed, &th, &why) ||
        !RefsInstalled(t, th, &why))
        return Refused(L"theme: refused", why);
    if (!WriteTheme(t, id, th, &why)) return Refused(L"theme", why);
    return commit::kOk;
}

int RemoveTheme(const Target &t, const std::wstring &id) {
    if (!IsHex16(id)) return commit::kBadArgs;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"theme: data directory", why);
    if (t.RemoveTree(In(t, ThemeDir(id))) != ERROR_SUCCESS) return commit::kFailed;
    RemoveUnnamedFiles(t);
    return commit::kOk;
}

int CommitPackage(const Target &t, const std::wstring &dir, PackageResult *result, const format2::Limits &limits) {
    if (!IsImportDir(dir)) return commit::kBadArgs;
    std::wstring why;
    if (!t.Ready(&why)) return Refused(L"package: data directory", why);

    // Everything staged, read and checked before anything is written.
    theme::Theme th;
    if (!ReadStagedTheme(dir + L"\\" + kThemeName, theme::Form::Package, &th, &why))
        return Refused(L"package: refused", why);
    const bool hasWallpaper = theme::IsPackageWallpaperRef(th.wallpaper);
    std::vector<std::wstring> componentFiles;  // "<name>.xml", for each components/<name>.xml
    std::vector<std::wstring> format2Dirs;     // "<name>", a folder for each components/<name>.alcomp
    for (const std::wstring &file : theme::PackageFiles(th)) {
        if (!theme::IsPackageComponentRef(file)) continue;
        const std::wstring leaf = file.substr(file.find(L'/') + 1);
        if (theme::IsPackageFormat2Ref(file)) format2Dirs.push_back(leaf.substr(0, leaf.rfind(L'.')));
        else componentFiles.push_back(leaf);
    }
    const bool hasComponents = !componentFiles.empty() || !format2Dirs.empty();
    // The music: one file staged as for --commit-file in music\, or several in music\<n>\, n counting
    // theme.xml's <sound>s of <music> from 1 in its order.
    const std::vector<std::wstring> musicFiles = theme::MusicTracks(th.music);
    const bool hasMusic = !musicFiles.empty();
    const bool oneMusicFile = theme::IsPackageMusicRef(th.music);
    std::vector<std::wstring> musicDirs;
    if (!oneMusicFile)
        for (size_t n = 1; n <= musicFiles.size(); ++n) musicDirs.push_back(std::to_wstring(n));
    // Font files, each staged as for --commit-file in fonts\<its id>\, when the package carried any.
    const std::wstring fontsDir = dir + L"\\" + kFontsDirName;
    const bool hasFonts = GetFileAttributesW(fontsDir.c_str()) != INVALID_FILE_ATTRIBUTES;
    const std::vector<std::wstring> fontIds = hasFonts ? FileIdDirs(fontsDir) : std::vector<std::wstring>();
    // Pictures for <picture> settings likewise, in pictures\<its id>\.
    const std::wstring picturesDir = dir + L"\\" + kPicturesDirName;
    const bool hasPictures = GetFileAttributesW(picturesDir.c_str()) != INVALID_FILE_ATTRIBUTES;
    const std::vector<std::wstring> pictureIds = hasPictures ? FileIdDirs(picturesDir) : std::vector<std::wstring>();
    // The greeting's sounds, each staged as for --commit-file in greeting\<n>\, n counting theme.xml's
    // <sound>s from 1 in its order.
    const std::wstring greetingDir = dir + L"\\" + kGreetingDirName;
    std::vector<std::wstring> greetingDirs;
    for (size_t n = 1; n <= th.greeting.sounds.size(); ++n) greetingDirs.push_back(std::to_wstring(n));
    const bool hasGreeting = !greetingDirs.empty();
    // The layers' shapes, each staged as for --commit-file in layers\<name>\ for the layers/<name>.png
    // theme.xml names.
    const std::wstring layersDir = dir + L"\\" + kLayersDirName;
    std::vector<std::wstring> layerDirs;
    for (const std::wstring &file : theme::PackageFiles(th))
        if (theme::IsPackageShapeRef(file)) layerDirs.push_back(file.substr(file.find(L'/') + 1, file.rfind(L'.') - file.find(L'/') - 1));
    std::vector<std::wstring> dirs;
    if (!layerDirs.empty()) dirs.push_back(kLayersDirName);
    if (hasWallpaper) dirs.push_back(kWallpaperDirName);
    if (hasComponents) dirs.push_back(kComponentsDirName);
    if (hasMusic) dirs.push_back(kMusicDirName);
    if (hasFonts) dirs.push_back(kFontsDirName);
    if (hasPictures) dirs.push_back(kPicturesDirName);
    if (hasGreeting) dirs.push_back(kGreetingDirName);
    if (!HoldsExactly(dir, {kThemeName}, dirs, &why) ||
        (hasComponents && !HoldsExactly(dir + L"\\" + kComponentsDirName, componentFiles, format2Dirs, &why)) ||
        (hasFonts && !HoldsExactly(fontsDir, {}, fontIds, &why)) || (hasPictures && !HoldsExactly(picturesDir, {}, pictureIds, &why)) ||
        (hasGreeting && !HoldsExactly(greetingDir, {}, greetingDirs, &why)) ||
        (!layerDirs.empty() && !HoldsExactly(layersDir, {}, layerDirs, &why)) ||
        (hasMusic && !oneMusicFile && !HoldsExactly(dir + L"\\" + kMusicDirName, {}, musicDirs, &why)))
        return Refused(L"package: refused", why);
    // The music, staged as for --commit-file: kept in the library's files\, once however often it comes.
    std::vector<StagedSound> music(musicFiles.size());
    std::map<std::wstring, std::wstring> musicIds;  // package file -> library file
    for (size_t n = 0; n < music.size(); ++n) {
        const std::wstring staged = dir + L"\\" + kMusicDirName + (oneMusicFile ? L"" : L"\\" + musicDirs[n]);
        if (!ReadStagedSound(staged, &music[n], &why)) return Refused(L"package: refused", L"music: " + why);
        musicIds[musicFiles[n]] = music[n].info.id;
    }
    // The greeting's sounds likewise.
    std::vector<StagedSound> greeting(greetingDirs.size());
    std::map<std::wstring, std::wstring> greetingIds;  // package file -> library file
    for (size_t n = 0; n < greeting.size(); ++n) {
        if (!ReadStagedSound(greetingDir + L"\\" + greetingDirs[n], &greeting[n], &why))
            return Refused(L"package: refused", L"greeting sound " + greetingDirs[n] + L": " + why);
        greetingIds[th.greeting.sounds[n].ref] = greeting[n].info.id;
    }
    std::vector<StagedShape> shapes(layerDirs.size());
    std::map<std::wstring, std::wstring> shapeIds;  // package file -> library file
    for (size_t n = 0; n < shapes.size(); ++n) {
        if (!ReadStagedShape(layersDir + L"\\" + layerDirs[n], &shapes[n], &why))
            return Refused(L"package: refused", L"layers\\" + layerDirs[n] + L": " + why);
        shapeIds[L"layers/" + layerDirs[n] + L".png"] = shapes[n].info.id;
    }
    // The fonts likewise, each one a value of the theme's components names and its bytes what its
    // folder's name says.
    if (hasFonts && (fontIds.empty() || fontIds.size() > package::kMaxFonts))
        return Refused(L"package: refused", L"fonts\\ holds no font, or more than a package may");
    std::set<std::wstring> namedFonts;
    for (const theme::Instance &i : th.components) FilesNamedBy(i.sets, &namedFonts);
    std::vector<StagedFont> fonts(fontIds.size());
    for (size_t n = 0; n < fontIds.size(); ++n) {
        if (!namedFonts.count(fontIds[n])) return Refused(L"package: refused", L"font " + fontIds[n] + L" is not one the theme names");
        if (!ReadStagedFont(fontsDir + L"\\" + fontIds[n], &fonts[n], &why)) return Refused(L"package: refused", L"font " + fontIds[n] + L": " + why);
        if (fonts[n].info.id != fontIds[n]) return Refused(L"package: refused", L"font " + fontIds[n] + L" holds another font's bytes");
    }
    // The pictures: each one a value names, and its picture.bmp what its folder's name says.
    if (hasPictures && (pictureIds.empty() || pictureIds.size() > package::kMaxPictures))
        return Refused(L"package: refused", L"pictures\\ holds no picture, or more than a package may");
    std::vector<StagedPicture> pictures(pictureIds.size());
    for (size_t n = 0; n < pictureIds.size(); ++n) {
        const std::wstring &id = pictureIds[n];
        if (!namedFonts.count(id)) return Refused(L"package: refused", L"picture " + id + L" is not one the theme names");
        if (!ReadStagedPicture(picturesDir + L"\\" + id, &pictures[n], &why)) return Refused(L"package: refused", L"picture " + id + L": " + why);
        if (pictures[n].info.id != id) return Refused(L"package: refused", L"picture " + id + L" holds another picture's bytes");
    }

    StagedWallpaper w;
    if (hasWallpaper) {
        if (!ReadStagedWallpaper(dir + L"\\" + kWallpaperDirName, &w, &why)) return Refused(L"package: refused", why);
        const bool video = th.wallpaper == L"wallpaper.mp4" || th.wallpaper == theme::kHdrVideoWallpaper;
        if (video != (w.info.kind == WallpaperKind::Video) || (th.wallpaper == L"wallpaper.alscene") != (w.info.kind == WallpaperKind::Scene) ||
            (th.wallpaper == L"wallpaper.alweb") != (w.info.kind == WallpaperKind::Web) ||
            (th.wallpaper == theme::kHdrStillWallpaper) != (w.info.kind == WallpaperKind::Image && !w.info.hdr.empty()) ||
            (th.wallpaper == theme::kHdrVideoWallpaper) != (HdrVideoOf(w.info) != HdrTransfer::None))
            return Refused(L"package: refused", L"theme.xml names " + th.wallpaper + L" but a different kind is staged");
    }
    // Each component with what the installed ones are compared by: format 1's normalised text, which
    // is also what is written, or a format 2 component's key and its files.
    struct Staged {
        std::string key;
        bool format2 = false;
        StagedFormat2 files;
    };
    std::map<std::wstring, Staged> staged;  // package file -> component
    for (const std::wstring &name : componentFiles)
        if (!ReadStagedComponent(dir + L"\\" + kComponentsDirName + L"\\" + name, &staged[L"components/" + name].key, &why))
            return Refused(L"package: refused", why);
    uint64_t held = 0;  // of the format 2 components, all in memory together until they are written
    for (const std::wstring &name : format2Dirs) {
        format2::Size size(limits, held);
        Staged &s = staged[L"components/" + name + L".alcomp"];
        s.format2 = true;
        if (!ReadStagedFormat2(dir + L"\\" + kComponentsDirName + L"\\" + name, &s.files, &why, &size))
            return Refused(L"package: refused", L"components\\" + name + L": " + why);
        held += size.bytes();
        if ((s.key = KeyOf(s.files)).empty()) return Refused(L"package: refused", L"components\\" + name + L" could not be hashed");
    }

    // Ids: what is installed already is used again, everything else is new.
    PackageResult r;
    std::set<std::wstring> taken;
    WallpaperInfo reused;
    if (hasWallpaper) {
        for (const std::wstring &id : Entries(In(t, WallpapersDir()))) {
            WallpaperInfo installed;
            std::wstring reason;
            if (InstalledWallpaper(t, id, &installed, &reason) && installed.kind == w.info.kind &&
                installed.sha256 == w.info.sha256 && (installed.kind != WallpaperKind::Web || SameWebSettings(t, id, w.settingsXml))) {
                r.wallpaperId = id;
                r.wallpaperReused = true;
                reused = installed;
                break;
            }
        }
        if (r.wallpaperId.empty()) r.wallpaperId = FreshId(In(t, WallpapersDir()), &taken);
    }
    std::map<std::string, std::wstring> byText;  // normalised component -> id
    if (!staged.empty()) {
        for (const std::wstring &id : Entries(In(t, ComponentsDir()))) {
            std::string text;
            std::wstring reason;
            if (!InstalledComponent(t, id, &text, &reason)) continue;
            if (text.empty()) text = InstalledFormat2Key(t, id);  // a format 2 component
            if (!text.empty()) byText.emplace(text, id);
        }
    }
    std::vector<std::pair<std::wstring, const Staged *>> toWrite;  // new component id -> component
    for (const auto &[file, component] : staged) {
        auto it = byText.find(component.key);
        if (it != byText.end()) {
            if (std::find(r.componentsReused.begin(), r.componentsReused.end(), it->second) == r.componentsReused.end() &&
                std::none_of(toWrite.begin(), toWrite.end(), [&](const auto &n) { return n.first == it->second; }))
                r.componentsReused.push_back(it->second);
        } else {
            const std::wstring id = FreshId(In(t, ComponentsDir()), &taken);
            it = byText.emplace(component.key, id).first;
            toWrite.emplace_back(id, &component);
        }
        r.components[file] = it->second;
    }
    for (const StagedSound &s : music)
        if (std::find(r.musicIds.begin(), r.musicIds.end(), s.info.id) == r.musicIds.end()) r.musicIds.push_back(s.info.id);
    if (!r.musicIds.empty()) r.musicId = r.musicIds.front();
    if (!theme::ToInstalled(&th, r.wallpaperId, r.components, &why, musicIds, greetingIds, shapeIds)) return Refused(L"package: refused", why);
    r.themeId = FreshId(In(t, ThemesDir()), &taken);

    // Components, the wallpaper, the music and the greeting's sounds, then the theme that names them;
    // all or nothing.
    std::vector<std::wstring> written;
    std::vector<const files::File *> fontsWritten;
    std::vector<std::wstring> picturesWritten, shapesWritten, soundsWritten;  // the music's files among the sounds
    auto undo = [&](const std::wstring &what) {
        for (auto it = written.rbegin(); it != written.rend(); ++it) t.RemoveTree(*it);
        for (const std::wstring &id : soundsWritten) RemoveSound(t, id);
        for (const files::File *f : fontsWritten) RemoveFont(t, *f);
        for (const std::wstring &id : picturesWritten) RemovePicture(t, id);
        for (const std::wstring &id : shapesWritten) RemoveShape(t, id);
        return Refused(L"package", what);
    };
    for (StagedSound &s : music) {
        bool wrote = false;
        if (!KeepSound(t, s, &wrote, &why)) return undo(why);
        if (wrote) soundsWritten.push_back(s.info.id);
    }
    for (StagedSound &s : greeting) {
        bool wrote = false;
        if (!KeepSound(t, s, &wrote, &why)) return undo(why);
        if (wrote) soundsWritten.push_back(s.info.id);
    }
    for (const StagedFont &f : fonts) {
        bool wrote = false;
        if (!KeepFont(t, f, &wrote, &why)) return undo(why);
        if (wrote) fontsWritten.push_back(&f.info);
    }
    for (const StagedPicture &p : pictures) {
        bool wrote = false;
        if (!KeepPicture(t, p, &wrote, &why)) return undo(why);
        if (wrote) picturesWritten.push_back(p.info.id);
    }
    for (const StagedShape &s : shapes) {
        bool wrote = false;
        if (!KeepShape(t, s, &wrote, &why)) return undo(why);
        if (wrote) shapesWritten.push_back(s.info.id);
    }
    for (const auto &[id, component] : toWrite) {
        const bool ok = component->format2 ? WriteFormat2(t, In(t, ComponentDir(id)), component->files, &why) : WriteComponent(t, id, component->key, &why);
        if (!ok) return undo(why);
        written.push_back(In(t, ComponentDir(id)));
    }
    if (hasWallpaper && !r.wallpaperReused) {
        if (!WriteWallpaper(t, r.wallpaperId, w, &why)) return undo(why);
        written.push_back(In(t, WallpaperDir(r.wallpaperId)));
    }
    if (!WriteTheme(t, r.themeId, th, &why)) return undo(why);
    if (hasWallpaper && r.wallpaperReused) AddWhatThisMachineMade(t, r.wallpaperId, reused, w);
    ALOG(L"package: theme %s, wallpaper %s%s, %zu new component(s), %zu reused, music %s, %zu font file(s), %zu picture(s), "
         L"%zu greeting sound(s), %zu layer(s)",
         r.themeId.c_str(), r.wallpaperId.empty() ? th.wallpaper.c_str() : r.wallpaperId.c_str(), r.wallpaperReused ? L" (reused)" : L"",
         toWrite.size(), r.componentsReused.size(), th.music.c_str(), fonts.size(), pictures.size(), th.greeting.sounds.size(), th.layers.size());
    if (result) *result = std::move(r);
    return commit::kOk;
}

}  // namespace store
