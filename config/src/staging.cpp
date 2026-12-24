#include "staging.h"
#include "animelogon/aperture.h"
#include "animelogon/i18n.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwchar>
#include <map>
#include <new>
#include <set>
#include <system_error>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcmanifest.h"
#include "animelogon/alctext.h"
#include "animelogon/autocolor.h"
#include "animelogon/bitmap.h"
#include "animelogon/channels.h"
#include "animelogon/componentimages.h"
#include "animelogon/netallow.h"
#include "animelogon/scriptcheck.h"
#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/hdrstill.h"
#include "animelogon/image.h"
#include "animelogon/library.h"
#include "animelogon/sha256.h"
#include "animelogon/log.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/scenegraph.h"
#include "animelogon/secure.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "fonts.h"
#include "hdrimport.h"
#include "transcode.h"
#include "sceneimport.h"
#include "webimport.h"
#include "animelogon/scenehost.h"

using namespace animelogon;

namespace staging {
namespace {

constexpr size_t kMaxComponentBytes = 64 * 1024;
constexpr size_t kMaxNameChars = 40;  // a theme's name (theme.h)

const wchar_t *const kPictureExtensions[] = {L"png", L"jpg", L"jpeg", L"jpe", L"jfif", L"webp", L"bmp", L"dib",
                                             L"gif", L"tif", L"tiff", L"heic", L"heif", L"avif", L"jxr", L"wdp"};
const wchar_t *const kVideoExtensions[] = {L"mp4", L"m4v", L"mkv", L"mov", L"webm", L"avi", L"wmv",
                                           L"ts",  L"m2ts", L"mts", L"flv", L"3gp", L"mpg", L"mpeg"};

Result Error(const std::wstring &message) {
    Result r;
    r.error = message;
    return r;
}

}  // namespace

Result Guarded(const std::function<Result()> &work) {
    try {
        return work();
    } catch (const std::bad_alloc &) {
        ALOG(L"import: there is not the memory to finish");
    } catch (const std::system_error &e) {
        // What a thread that cannot be started throws, for want of memory as a rule.
        ALOG(L"import: a thread cannot be started: %s", animelogon::FromUtf8(e.what()).c_str());
    }
    return Error(animelogon::i18n::Tr("error.memory"));
}

// An import stopped from the busy bar, which shows nothing of what it had staged.
static Result Stopped() { return Error(animelogon::i18n::Tr("error.cancelled")); }

std::wstring WithDetail(const std::wstring &message, const std::wstring &detail) {
    return detail.empty() ? message : message + L"\n" + animelogon::i18n::Tr("import.error.detail", {{L"why", detail}});
}

namespace {

// A component whose markup is refused. What this version does not know may come with a later one, which the
// person can install; anything else is its author's to fix.
std::wstring MarkupError(bool unknown, const std::wstring &detail) {
    return WithDetail(animelogon::i18n::Tr(unknown ? "component.error.newer" : "component.error.markup"), detail);
}

std::wstring Extension(const std::wstring &path) {
    const size_t slash = path.find_last_of(L"\\/");
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return L"";
    std::wstring ext = path.substr(dot + 1);
    for (wchar_t &c : ext)
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
    return ext;
}

bool OneOf(const std::wstring &ext, const wchar_t *const *list, size_t count) {
    for (size_t i = 0; i < count; ++i)
        if (ext == list[i]) return true;
    return false;
}

std::wstring FileName(const std::wstring &path) { return path.substr(path.find_last_of(L"\\/") + 1); }

std::wstring FileStem(const std::wstring &path) {
    const std::wstring name = FileName(path);
    const size_t dot = name.find_last_of(L'.');
    return dot == std::wstring::npos || dot == 0 ? name : name.substr(0, dot);
}

// `text` on one line, its ends trimmed, at most `most` characters, never cut inside a pair.
std::wstring Fitted(const std::wstring &text, size_t most) {
    std::wstring line;
    for (wchar_t c : text) line += (c < 0x20 || c == 0x7F) ? L' ' : c;
    line = std::wstring(Trim(line));
    if (line.size() > most) {
        size_t cut = most;
        if (IS_HIGH_SURROGATE(line[cut - 1])) --cut;
        line = std::wstring(Trim(line.substr(0, cut)));
    }
    return line;
}

// A theme name from a file name: one line, at most 40 characters, never cut inside a pair.
std::wstring ThemeName(const std::wstring &stem) {
    const std::wstring name = Fitted(stem, kMaxNameChars);
    return name.empty() ? animelogon::i18n::Tr("theme.untitled") : name;
}

std::wstring Now() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return Format(L"%04u-%02u-%02uT%02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

bool WriteNew(const std::wstring &path, const void *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const auto *p = static_cast<const uint8_t *>(bytes);
    bool ok = true;
    for (size_t done = 0; ok && done < size;) {
        const DWORD want = (DWORD)std::min<size_t>(size - done, 1u << 24);
        DWORD wrote = 0;
        ok = WriteFile(h, p + done, want, &wrote, nullptr) && wrote == want;
        done += wrote;
    }
    ok = CloseHandle(h) && ok;
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

bool WriteNew(const std::wstring &path, const std::string &text) { return WriteNew(path, text.data(), text.size()); }

// A shape as --commit-file takes it: `file`, what the library keeps of `shape`, and what is shown of it.
bool WriteShape(const std::wstring &dir, const std::vector<uint8_t> &file, const files::Shape &shape, const std::wstring &name) {
    files::File f;
    f.kind = files::Kind::Shape;
    f.name = name;
    f.width = shape.width;
    f.height = shape.height;
    return WriteNew(dir + L"\\shape.bin", file.data(), file.size()) && WriteNew(dir + L"\\file.ini", files::Serialize(f));
}

std::wstring PictureProblem(image::Status status) {
    switch (status) {
    case image::Status::CannotOpen: return animelogon::i18n::Tr("picture.error.open");
    case image::Status::TooLarge: return animelogon::i18n::Tr("picture.error.too_large");
    case image::Status::NotAnImage: return animelogon::i18n::Tr("picture.error.not_picture");
    case image::Status::TooManyPixels: return animelogon::i18n::Tr("picture.error.pixels");
    default: return animelogon::i18n::Tr("picture.error.decode");
    }
}

// An image wallpaper in `dir`: image.bmp and wallpaper.ini.
Result StageImage(const image::Picture &p, const std::wstring &dir, const std::wstring &name,
                  const std::wstring &sourceName) {
    const std::vector<uint8_t> bmp = bitmap::Build(p.width, p.height, p.bgra.data(), p.bgra.size());
    if (bmp.empty()) return Error(animelogon::i18n::Tr("picture.error.size"));
    WallpaperInfo info;
    info.kind = WallpaperKind::Image;
    info.name = name;
    info.sourceName = sourceName;
    info.importedAt = Now();
    info.width = p.width;
    info.height = p.height;
    if (!paths::CreateDirectories(dir) || !WriteNew(dir + L"\\image.bmp", bmp.data(), bmp.size()) ||
        !WriteNew(dir + L"\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(info))))
        return Error(animelogon::i18n::Tr("error.temp_file"));
    Result r;
    r.ok = true;
    return r;
}

// An HDR still in `dir`: image.dds, still.bmp -- its picture brought within SDR, for whatever shows an SDR
// picture of it -- and wallpaper.ini, which says how bright it is (hdrstill.h).
Result StageHdrImage(const image::HdrPicture &p, const std::wstring &dir, const std::wstring &name, const std::wstring &sourceName) {
    const std::vector<uint8_t> file = hdrstill::FromPixels(p.width, p.height, p.pixels.data(), p.pixels.size());
    if (file.empty()) return Error(animelogon::i18n::Tr("picture.error.size"));
    WallpaperInfo info;
    info.kind = WallpaperKind::Image;
    info.name = name;
    info.sourceName = sourceName;
    info.importedAt = Now();
    info.width = p.width;
    info.height = p.height;
    info.hdr = L"pq";
    info.hdrPeak = hdrstill::Peak(file.data(), file.size());
    const std::vector<uint8_t> sdr = hdrstill::ToSdr(file.data(), file.size(), info.hdrPeak);
    const std::vector<uint8_t> still = bitmap::Build(p.width, p.height, sdr.data(), sdr.size());
    if (still.empty()) return Error(animelogon::i18n::Tr("picture.error.size"));
    if (!paths::CreateDirectories(dir) || !WriteNew(dir + L"\\image.dds", file.data(), file.size()) ||
        !WriteNew(dir + L"\\still.bmp", still.data(), still.size()) ||
        !WriteNew(dir + L"\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(info))))
        return Error(animelogon::i18n::Tr("error.temp_file"));
    Result r;
    r.ok = true;
    return r;
}

// A picture Windows reads only with an extension from the Microsoft Store says which; any other, what
// went wrong.
std::wstring PictureProblemOf(const std::wstring &source, image::Status status) {
    if (status == image::Status::NotAnImage || status == image::Status::Failed) {
        const std::wstring ext = Extension(source);
        if (ext == L"heic" || ext == L"heif" || ext == L"hif") return animelogon::i18n::Tr("picture.error.heif");
        if (ext == L"avif") return animelogon::i18n::Tr("picture.error.avif");
    }
    return PictureProblem(status);
}

std::atomic<bool> g_apart{false};

// The picture or video at `source` as a wallpaper in `dir`; `picture` says which it turned out
// to be, `hdr` whether it is an HDR still and `hdrVideo` whether an HDR video. A file whose extension names
// neither is a picture if WIC can read it. A picture brighter than SDR white is kept as one (image::DecodeHdr);
// any other goes the way an image wallpaper always has. A video is staged as hdrimport.h says.
Result StageWallpaper(const std::wstring &source, const std::wstring &dir, const std::wstring &name,
                      const std::atomic<bool> &cancel, const Progress &progress, bool *picture, bool *hdr, bool *hdrVideo) {
    *picture = LooksLikePicture(source);
    *hdr = *hdrVideo = false;
    if (*picture || !OneOf(Extension(source), kVideoExtensions, ARRAYSIZE(kVideoExtensions))) {
        std::wstring why;
        {
            image::HdrPicture light;
            bool bright = false;
            if (image::DecodeHdr(source, &light, &bright, &why) == image::Status::Ok && bright) {
                *picture = *hdr = true;
                ALOG(L"import: %s is an HDR picture, %dx%d", source.c_str(), light.width, light.height);
                return StageHdrImage(light, dir, name, FileName(source));
            }
        }
        image::Picture p;
        const image::Status status = image::Normalize(source, &p, &why);
        if (status == image::Status::Ok) {
            *picture = true;
            Result r = StageImage(p, dir, name, FileName(source));
            // An HDR picture Windows hands over only as SDR (image::SaysHdr) comes in as that.
            if (r.ok && image::SaysHdr(source)) {
                ALOG(L"import: %s says it is HDR, but Windows decodes it only as SDR", source.c_str());
                r.warning = animelogon::i18n::Tr("picture.warning.sdr_only");
            }
            return r;
        }
        if (*picture || status != image::Status::NotAnImage) {
            ALOG(L"import: %s %s", source.c_str(), why.c_str());
            return Error(PictureProblemOf(source, status));
        }
    }
    WallpaperInfo info;
    Result r = StageVideo(transcode::Source{source}, dir, name, cancel, progress, &info, true);
    *hdrVideo = r.ok && HdrVideoOf(info) != HdrTransfer::None;
    return r;
}

// The package name a staged wallpaper goes by: only its kind matters to the elevated side, and an
// HDR still's or HDR video's makes the theme one of format 5 (theme.h).
std::wstring PackageWallpaperName(const std::wstring &source, bool picture, bool hdr, bool hdrVideo = false) {
    if (hdrVideo) return theme::kHdrVideoWallpaper;
    if (hdr) return theme::kHdrStillWallpaper;
    if (!picture) return L"wallpaper.mp4";
    const std::wstring ext = Extension(source);
    if (ext == L"jpg" || ext == L"jpeg" || ext == L"jpe" || ext == L"jfif") return L"wallpaper.jpg";
    if (ext == L"webp") return L"wallpaper.webp";
    return L"wallpaper.png";
}

// Where `dir` really is: the path Windows reaches it by once every junction and link on the way is
// followed, with long names. Empty if that cannot be told.
std::wstring RealPath(const std::wstring &dir) {
    HANDLE h = CreateFileW(dir.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return L"";
    std::vector<wchar_t> buf(32768);
    const DWORD n = GetFinalPathNameByHandleW(h, buf.data(), (DWORD)buf.size(), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(h);
    if (!n || n >= buf.size()) return L"";
    std::wstring real(buf.data(), n);
    // \\?\C:\... is a drive path; \\?\UNC\server\... is not one the elevated side takes anyway.
    if (real.compare(0, 4, L"\\\\?\\") == 0 && real.size() > 6 && real[5] == L':') real.erase(0, 4);
    return real;
}

// A format 2 component a theme package carries as its own archive, staged into `dir` the way
// Component stages an .alcomp; defined with that below.
// Whether a component staged may have the namespace of one installed.
enum class Spaces {
    Own,     // no: each component staged is installed (--commit-component), and two would have it
    Reused,  // when it is the same component: the helper uses the installed one then (store::CommitPackage)
    Any,     // what is staged is not to be installed here
};
Result PackedFormatTwo(const package::Reader &archive, const std::wstring &dir, const std::wstring &replacing, format2::Size *size,
                       const std::atomic<bool> *cancel, Spaces spaces);

constexpr UINT kFrameWidth = 960;

// The frame of `reader` at or after `at` (100 ns units from the start), through Media Foundation's
// own colour conversion, every few pixels taken so that it is at most kFrameWidth wide.
bool FrameAt(IMFSourceReader *reader, LONGLONG at, animelogon::Picture *out) {
    using Microsoft::WRL::ComPtr;
    PROPVARIANT position;
    PropVariantInit(&position);
    position.vt = VT_I8;
    position.hVal.QuadPart = at;
    const HRESULT sought = reader->SetCurrentPosition(GUID_NULL, position);
    PropVariantClear(&position);
    if (FAILED(sought)) return false;
    for (int tries = 0; tries < 64; ++tries) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, nullptr, &sample)) ||
            (flags & MF_SOURCE_READERF_ENDOFSTREAM))
            return false;
        if (!sample) continue;
        ComPtr<IMFMediaType> type;
        UINT32 width = 0, height = 0;
        if (FAILED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type)) ||
            FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height)) || !width || !height)
            return false;
        // The picture may be smaller than the decoded frame, which is padded to whole macroblocks.
        MFVideoArea area{};
        if (FAILED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof(area), nullptr))) area = {};
        const auto [left, top, w, h] = animelogon::ApertureIn(width, height, area.OffsetX.value, area.OffsetY.value, area.Area.cx, area.Area.cy);
        ComPtr<IMFMediaBuffer> buffer;
        BYTE *base = nullptr;
        DWORD length = 0;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&base, nullptr, &length))) return false;
        // Rows as the media type's stride says: negative when they run bottom up.
        UINT32 stride = 0;
        const LONG pitch = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? (LONG)(INT32)stride : (LONG)(width * 4);
        const size_t span = (size_t)std::abs(pitch);
        if (span < (size_t)width * 4 || length < span * height) {
            buffer->Unlock();
            return false;
        }
        const BYTE *scan0 = pitch < 0 ? base + span * (height - 1) : base;
        const UINT32 step = (w + kFrameWidth - 1) / kFrameWidth;
        out->width = w / step;
        out->height = h / step;
        out->bgra.resize((size_t)out->width * out->height * 4);
        for (UINT32 y = 0; y < out->height; ++y)
            for (UINT32 x = 0; x < out->width; ++x) {
                const BYTE *px = scan0 + (ptrdiff_t)(top + y * step) * pitch + (size_t)(left + x * step) * 4;
                uint8_t *to = &out->bgra[((size_t)y * out->width + x) * 4];
                to[0] = px[0], to[1] = px[1], to[2] = px[2], to[3] = 0xFF;
            }
        buffer->Unlock();
        return out->width && out->height;
    }
    return false;
}

}  // namespace

std::vector<animelogon::Picture> WallpaperFrames(const std::wstring &imageOrVideo, bool video) {
    using Microsoft::WRL::ComPtr;
    std::vector<animelogon::Picture> frames;
    if (!video) {
        animelogon::Picture p;
        if (animelogon::LoadPicture(imageOrVideo, kFrameWidth, &p) && p.width && p.height) frames.push_back(std::move(p));
        return frames;
    }
    // Media Foundation is delay-loaded, and missing on Windows N without its feature pack.
    HMODULE mf = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mf) return frames;
    FreeLibrary(mf);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return frames;
    {
        ComPtr<IMFAttributes> attributes;
        ComPtr<IMFSourceReader> reader;
        ComPtr<IMFMediaType> wanted;
        if (SUCCEEDED(MFCreateAttributes(&attributes, 1)) &&
            SUCCEEDED(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) &&
            SUCCEEDED(MFCreateSourceReaderFromURL(imageOrVideo.c_str(), attributes.Get(), &reader)) &&
            SUCCEEDED(reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE)) &&
            SUCCEEDED(reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE)) &&
            SUCCEEDED(MFCreateMediaType(&wanted)) && SUCCEEDED(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) &&
            SUCCEEDED(wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) &&
            SUCCEEDED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, wanted.Get()))) {
            PROPVARIANT duration;
            PropVariantInit(&duration);
            LONGLONG length = 0;
            if (SUCCEEDED(reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &duration)))
                length = (LONGLONG)duration.uhVal.QuadPart;
            PropVariantClear(&duration);
            for (int k = 0; k < 3; ++k) {
                animelogon::Picture p;
                if (FrameAt(reader.Get(), length * k / 3, &p)) frames.push_back(std::move(p));
            }
        }
    }
    MFShutdown();
    return frames;
}

void ConvertVideosApart() { g_apart = true; }

std::wstring TooLarge(const package::Reader::Oversized &what) {
    const std::wstring most = what.limit >> 20 ? Format(L"%llu MB", what.limit >> 20) : Format(L"%llu KB", what.limit >> 10);
    return what.name.empty() ? animelogon::i18n::Tr("package.error.too_large", {{L"max", most}})
                             : animelogon::i18n::Tr("package.error.file_too_large", {{L"name", what.name}, {L"max", most}});
}

Result StageVideo(const transcode::Source &source, const std::wstring &dir, const std::wstring &name,
                  const std::atomic<bool> &cancel, const Progress &progress, WallpaperInfo *info, bool hdr, bool forHere) {
    const transcode::Result t = g_apart.load() ? transcode::RunApart(source, dir, name, cancel, progress, L"", hdr, forHere)
                                : hdr          ? hdrimport::Import(source, dir, name, cancel, progress, transcode::Path::Auto, forHere)
                                               : transcode::Run(source, dir, name, cancel, progress);
    Result r;
    r.ok = t.ok;
    r.error = t.ok ? L"" : (t.error.empty() ? animelogon::i18n::Tr("transcode.error.failed") : t.error);
    r.warning = t.warning;
    if (info) *info = t.info;
    return r;
}

std::wstring NewImportDir(bool onInstallDrive) {
    if (onInstallDrive && library::Elsewhere()) {
        // <drive>:\AnimeLogon\Import, beside the library in <drive>:\AnimeLogon\Library. Only the
        // installer makes it, in a directory only administrators may change, so it is never a link
        // someone else put there; what is made in it here is this user's alone (CREATOR OWNER). Where
        // there is none, or this user may not make a folder in it, the import goes to the profile.
        const std::wstring base = library::ImportIn(library::Folder());
        const DWORD attributes = GetFileAttributesW(base.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            for (int attempt = 0; attempt < 8; ++attempt) {
                const std::wstring dir = base + L"\\" + RandomHex(6);
                if (CreateDirectoryW(dir.c_str(), nullptr)) {
                    const std::wstring real = RealPath(dir);
                    return real.empty() ? dir : real;
                }
                if (GetLastError() != ERROR_ALREADY_EXISTS) break;
            }
            ALOG(L"import: %s cannot be written into (%lu); importing in the profile instead", base.c_str(), GetLastError());
        }
    }
    const std::wstring base = paths::UserDataDir();
    if (base.size() <= wcslen(L"\\AnimeLogon")) return L"";
    for (int attempt = 0; attempt < 8; ++attempt) {
        const std::wstring dir = base + L"\\import\\" + RandomHex(6);
        if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        if (!paths::CreateDirectories(dir)) continue;
        // The elevated side reads staged files only by the path they really have, and refuses
        // one reached through a junction (secure::OpenPlainFile). Where the profile or AppData was
        // moved with mklink /J, %LOCALAPPDATA% is such a path; the import directory is named by
        // where it really is instead, which is the same directory.
        const std::wstring real = RealPath(dir);
        if (!real.empty() && real != dir) ALOG(L"import: %s is really %s", dir.c_str(), real.c_str());
        return real.empty() ? dir : real;
    }
    return L"";
}

void Credit(const Origin &origin, theme::Theme *theme) {
    theme->author = Fitted(origin.author, theme::kMaxLabel);
    theme->credit.name = Fitted(origin.credit.name, theme::kMaxCreditName);
    theme->credit.workshop = theme::IsWorkshopId(origin.credit.workshop) ? origin.credit.workshop : L"";
}

bool LooksLikePicture(const std::wstring &path) {
    return OneOf(Extension(path), kPictureExtensions, ARRAYSIZE(kPictureExtensions));
}

namespace {

// The theme.xml of a new theme whose wallpaper is staged in dir\wallpaper\: it and the clock.
Result StageMediaTheme(const std::wstring &dir, const std::wstring &name, const std::wstring &wallpaper, bool picture, const Origin &origin,
                       const Progress &progress);

}  // namespace

Result Media(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel,
             const Progress &progress, const std::wstring &named, const Origin &origin) {
    const std::wstring name = ThemeName(named.empty() ? FileStem(source) : named);
    bool picture = false, hdr = false, hdrVideo = false;
    Result r = StageWallpaper(source, dir + L"\\wallpaper", name, cancel, progress, &picture, &hdr, &hdrVideo);
    if (!r.ok) return r;
    const Result staged = StageMediaTheme(dir, name, PackageWallpaperName(source, picture, hdr, hdrVideo), picture, origin, progress);
    if (!staged.ok) return staged;
    r.name = name;
    return r;
}

Result MediaOf(const image::Picture &picture, const std::wstring &source, const std::wstring &dir, const std::wstring &named) {
    const std::wstring name = ThemeName(named.empty() ? FileStem(source) : named);
    image::Picture p = picture;
    int w = 0, h = 0;
    image::FitSize((uint32_t)p.width, (uint32_t)p.height, &w, &h);
    if (p.width <= 0 || p.height <= 0 || w != p.width || h != p.height || p.bgra.size() != (size_t)p.width * p.height * 4)
        return Error(animelogon::i18n::Tr("picture.error.size"));
    for (size_t i = 3; i < p.bgra.size(); i += 4) p.bgra[i] = 255;
    Result r = StageImage(p, dir + L"\\wallpaper", name, FileName(source));
    if (!r.ok) return r;
    return StageMediaTheme(dir, name, L"wallpaper.png", true, {}, nullptr);
}

namespace {

Result StageMediaTheme(const std::wstring &dir, const std::wstring &name, const std::wstring &wallpaper, bool picture, const Origin &origin,
                       const Progress &progress) {
    Result r;
    r.ok = true;
    theme::Theme t;
    t.name = name;
    Credit(origin, &t);
    t.wallpaper = wallpaper;
    t.fit = Scaling::Fill;
    t.components.push_back({kClockComponent, kClockComponent, true, {}});
    // The clock's colours, shadow and shade, for what of the wallpaper lies under it: an HDR wallpaper's are its
    // SDR picture's, its still.bmp, or else an HDR video's SDR copy.
    const std::wstring still = dir + L"\\wallpaper\\still.bmp", fallback = dir + L"\\wallpaper\\fallback.mp4";
    const bool hdrVideo = wallpaper == theme::kHdrVideoWallpaper;
    const std::vector<animelogon::Picture> frames =
        GetFileAttributesW(still.c_str()) != INVALID_FILE_ATTRIBUTES && (hdrVideo || wallpaper == theme::kHdrStillWallpaper)
            ? WallpaperFrames(still, false)
        : hdrVideo ? WallpaperFrames(fallback, true)
                   : WallpaperFrames(dir + (picture ? L"\\wallpaper\\image.bmp" : L"\\wallpaper\\video.mp4"), !picture);
    if (!frames.empty()) {
        animelogon::SkinPreview preview;
        autocolor::ForTheme(preview, &t, frames, autocolor::PrimaryShape(),
                            [](const std::wstring &id, skin::Skin *s) { return BuiltInComponent(id, s); });
    }
    if (!WriteNew(dir + L"\\theme.xml", theme::Normalize(t))) return Error(animelogon::i18n::Tr("error.temp_file"));
    if (progress) progress(1.0);
    r.name = name;
    return r;
}

}  // namespace

Result Wallpaper(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel,
                 const Progress &progress, const std::wstring &named) {
    const std::wstring name = ThemeName(named.empty() ? FileStem(source) : named);
    bool picture = false, hdr = false, hdrVideo = false;
    Result r = StageWallpaper(source, dir, name, cancel, progress, &picture, &hdr, &hdrVideo);
    if (!r.ok) return r;
    if (progress) progress(1.0);
    r.name = name;
    return r;
}

Result Plugin(const std::wstring &source, const std::wstring &dir) {
    animelogon::plugin::Checked c;
    std::wstring why;
    if (!animelogon::plugin::CheckArchive(source, &c, &why)) {
        ALOG(L"import: %s is not a plugin this program installs: %s", source.c_str(), why.c_str());
        return Error(animelogon::i18n::Tr("plugin.error.invalid"));
    }
    // Refused here already, rather than after the person has confirmed it, by a program that would
    // not install it (plugin.h OnlyVouched); the elevated helper asks again.
    if (animelogon::plugin::OnlyVouched() && !c.vouched) {
        ALOG(L"import: %s %s", source.c_str(), animelogon::plugin::kNotVouched);
        return Error(animelogon::i18n::Tr("plugin.error.unsigned"));
    }
    // The archive as it is: the elevated helper reads nothing else, and checks it all again.
    const std::wstring staged = dir + L"\\plugin.alplugin";
    c.reader.reset();
    if (!CopyFileW(source.c_str(), staged.c_str(), TRUE)) {
        ALOG(L"import: %s could not be copied to %s (%lu)", source.c_str(), staged.c_str(), GetLastError());
        return Error(animelogon::i18n::Tr("msg.import_failed"));
    }
    Result r;
    r.ok = true;
    r.name = c.manifest.Name(animelogon::i18n::Tag(animelogon::i18n::Current()));
    if (r.name.empty()) r.name = c.manifest.id;
    r.plugin = c.manifest.id;
    r.version = c.manifest.version;
    r.author = c.manifest.author;
    r.vouched = c.vouched;
    return r;
}

namespace {

// What Package stages, from a theme package already open: `source` names it in the log.
Result PackageOf(const package::Reader &reader, const std::wstring &source, const std::wstring &dir,
                 const std::atomic<bool> &cancel, const Progress &progress, const std::wstring &title, Spaces spaces,
                 const format2::Limits &limits = {});

}  // namespace

static Result PackageAs(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel,
                        const Progress &progress, const std::wstring &title, const format2::Limits &limits, Spaces spaces) {
    package::Reader reader;
    std::wstring why;
    if (!reader.Open(source, &why)) {
        ALOG(L"import: %s %s", source.c_str(), why.c_str());
        // Of a format newer than this program reads, it may hold files this program has no name for.
        const std::vector<uint8_t> &xml = reader.RefusedTheme();
        theme::Theme t;
        bool newer = false;
        if (!xml.empty() && !theme::Parse(std::string_view((const char *)xml.data(), xml.size()), theme::Form::Package, &t, &why, &newer) && newer) {
            ALOG(L"import: its theme.xml %s", why.c_str());
            return Error(animelogon::i18n::Tr("package.error.newer"));
        }
        if (reader.Compressed())
            return Error(animelogon::i18n::Tr("package.error.compressed"));
        return Error(reader.TooLarge().limit ? TooLarge(reader.TooLarge()) : animelogon::i18n::Tr("package.error.invalid"));
    }
    return PackageOf(reader, source, dir, cancel, progress, title, spaces, limits);
}

Result Package(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel,
               const Progress &progress, const std::wstring &title, const format2::Limits &limits) {
    return PackageAs(source, dir, cancel, progress, title, limits, Spaces::Reused);
}

Result Readable(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel) {
    return PackageAs(source, dir, cancel, {}, L"", {}, Spaces::Any);
}

Result PluginTheme(const std::wstring &source, const std::wstring &dir, const std::wstring &title, bool *has) {
    if (has) *has = false;
    animelogon::plugin::Checked c;
    std::wstring why;
    if (!animelogon::plugin::CheckArchive(source, &c, &why)) {
        ALOG(L"import: %s is not a plugin this program installs: %s", source.c_str(), why.c_str());
        return Error(animelogon::i18n::Tr("plugin.error.invalid"));
    }
    const package::Entry *xml = c.reader->Find(animelogon::plugin::kThemeFile);
    if (!xml) return Result{};
    if (has) *has = true;
    const std::wstring shown = source + L" (theme/)";
    auto refused = [&](const std::wstring &problem) {
        ALOG(L"import: %s %s", shown.c_str(), problem.c_str());
        return Error(WithDetail(animelogon::i18n::Tr("package.error.theme_xml"), problem));
    };

    std::vector<uint8_t> bytes;
    theme::Theme t;
    if (!c.reader->Read(*xml, package::kMaxXmlBytes, &bytes, &why) ||
        !theme::Parse(std::string_view((const char *)bytes.data(), bytes.size()), theme::Form::Package, &t, &why))
        return refused(why);
    // The plugin is the theme's wallpaper; what theme.xml names in its place is a stand-in.
    if (t.wallpaper != L"none") return refused(L"names a wallpaper of its own: a plugin's theme names \"none\"");
    if (!theme::MusicTracks(t.music).empty()) return refused(L"names a music file: a plugin's theme carries none");
    if (t.greeting.declared) return refused(L"has a greeting: a plugin's theme carries no sound files");
    if (!t.layers.empty()) return refused(L"has a layer: a plugin's wallpaper takes none");

    // A theme package of its own, in memory: theme.xml, the component files it names (under theme/ in
    // the plugin), and each font a value names by the SHA-256 of a file the plugin lists.
    std::vector<package::Item> items;
    items.push_back({"theme.xml", L"", std::move(bytes)});
    std::set<std::string> taken;
    for (const std::wstring &file : theme::PackageFiles(t)) {
        if (!theme::IsPackageComponentRef(file)) continue;
        const std::string inPlugin = std::string(animelogon::plugin::kThemeDir) + ToUtf8(file);
        const package::Entry *e = c.reader->Find(inPlugin);
        if (!e) return refused(L"names " + file + L", which the plugin does not carry under theme/");
        std::vector<uint8_t> component;
        if (!c.reader->Read(*e, package::kMaxPackedComponentBytes, &component, &why)) return refused(why);
        items.push_back({ToUtf8(file), L"", std::move(component)});
        taken.insert(inPlugin);
    }
    for (const package::Entry &e : c.reader->Entries())
        if (e.name.rfind(animelogon::plugin::kThemeDir, 0) == 0 && e.name != animelogon::plugin::kThemeFile &&
            !taken.count(e.name))
            return refused(L"the plugin carries " + FromUtf8(e.name) + L", which theme.xml does not name");
    std::set<std::wstring> fonts;
    for (const theme::Instance &i : t.components)
        for (const auto &[key, value] : i.sets)
            if (files::IsFileId(value)) fonts.insert(value);
    for (const std::wstring &id : fonts)
        for (const animelogon::plugin::File &f : c.manifest.files) {
            const size_t dot = f.path.rfind('.');
            const std::string ext = dot == std::string::npos ? "" : f.path.substr(dot + 1);
            if (f.sha256 != id || (ext != "ttf" && ext != "otf" && ext != "ttc") || f.bytes > files::kMaxFontBytes) continue;
            const package::Entry *e = c.reader->Find(f.path);
            std::vector<uint8_t> font;
            if (!e || !c.reader->Read(*e, (size_t)files::kMaxFontBytes, &font, &why)) return refused(why);
            items.push_back({"fonts/" + ToUtf8(id) + "." + ext, L"", std::move(font)});
            break;
        }

    std::vector<uint8_t> zip;
    package::Reader reader;
    if (!package::WriteToMemory(items, &zip, &why) || !reader.OpenBytes(std::move(zip), &why)) return refused(why);
    static const std::atomic<bool> kNoCancel{false};
    // Its components are installed one by one (--commit-component), each as a new one.
    return PackageOf(reader, shown, dir, kNoCancel, nullptr, title, Spaces::Own);
}

namespace {

// A font file of a package, its entry `shown`, staged in dir\fonts\<id>\ as a font file chosen for
// the library is, once it reads as a font of `format` and its bytes are what `id` says. `source`
// names the package in the log.
Result StageFont(const std::vector<uint8_t> &bytes, const std::wstring &id, const std::wstring &format, const std::wstring &dir,
                 const std::wstring &source, const std::wstring &shown) {
    files::File f;
    f.kind = files::Kind::Font;
    if (Sha256Of(bytes.data(), bytes.size()) == id && files::FontFormat(bytes.data(), bytes.size()) == format)
        f.family = fonts::FamilyOf(bytes.data(), bytes.size());
    if (f.family.empty()) {
        ALOG(L"import: %s %s is not a font file of its name", source.c_str(), shown.c_str());
        return Error(animelogon::i18n::Tr("package.error.font", {{L"name", shown}}));
    }
    f.format = format;
    f.name = files::ShownName(f.family.substr(0, 120), L"font") + L"." + format;
    const std::wstring sub = dir + L"\\fonts\\" + id;
    if (!paths::CreateDirectories(sub) || !WriteNew(sub + L"\\font.bin", bytes.data(), bytes.size()) ||
        !WriteNew(sub + L"\\file.ini", files::Serialize(f)))
        return Error(animelogon::i18n::Tr("error.temp_file"));
    Result r;
    r.ok = true;
    return r;
}

Result PackageOf(const package::Reader &reader, const std::wstring &source, const std::wstring &dir,
                 const std::atomic<bool> &cancel, const Progress &progress, const std::wstring &title, Spaces spaces,
                 const format2::Limits &limits) {
    std::wstring why;
    std::vector<uint8_t> bytes;
    theme::Theme t;
    bool newer = false;
    if (!reader.Read(reader.Theme(), package::kMaxXmlBytes, &bytes, &why) ||
        !theme::Parse(std::string_view((const char *)bytes.data(), bytes.size()), theme::Form::Package, &t, &why, &newer)) {
        ALOG(L"import: %s theme.xml %s", source.c_str(), why.c_str());
        return Error(newer ? animelogon::i18n::Tr("package.error.newer") : WithDetail(animelogon::i18n::Tr("package.error.theme_xml"), why));
    }
    if (!kTakesScenes && t.wallpaper == L"wallpaper.alscene")
        return Error(animelogon::i18n::Tr("package.error.scene_wallpaper"));
    // A web wallpaper in a theme package: not before the settings app takes web wallpapers.
    if (!kTakesWeb && t.wallpaper == L"wallpaper.alweb") return Error(animelogon::i18n::Tr("package.error.web_wallpaper"));
    if (!title.empty()) {
        const std::wstring name = ThemeName(title);
        if (!name.empty()) t.name = name;
    }

    // The files the archive carries must be the ones theme.xml names.
    const package::Entry *wallpaper = reader.Wallpaper();
    const bool namesWallpaper = theme::IsPackageWallpaperRef(t.wallpaper);
    if (namesWallpaper && !wallpaper) return Error(animelogon::i18n::Tr("package.error.no_wallpaper", {{L"name", t.wallpaper}}));
    if (namesWallpaper && FromUtf8(wallpaper->name) != t.wallpaper)
        return Error(animelogon::i18n::Tr("package.error.wallpaper_mismatch", {{L"name", FromUtf8(wallpaper->name)}, {L"named", t.wallpaper}}));
    if (!namesWallpaper && wallpaper)
        return Error(animelogon::i18n::Tr("package.error.unused_wallpaper", {{L"name", FromUtf8(wallpaper->name)}}));
    std::vector<std::wstring> named;
    for (const std::wstring &file : theme::PackageFiles(t))
        if (theme::IsPackageComponentRef(file)) named.push_back(file);
    for (const package::Entry &e : reader.Entries())
        if (e.kind == package::Kind::Component &&
            std::find(named.begin(), named.end(), FromUtf8(e.name)) == named.end())
            return Error(animelogon::i18n::Tr("package.error.unused_component", {{L"name", FromUtf8(e.name)}}));
    for (const std::wstring &file : named)
        if (!reader.Find(ToUtf8(file))) return Error(animelogon::i18n::Tr("package.error.no_component", {{L"name", file}}));
    // The music files: exactly those its <music> names, music.<ext> for one, music/<name>.<ext> for each of several.
    const std::vector<std::wstring> musicFiles = theme::MusicTracks(t.music);
    for (const std::wstring &file : musicFiles)
        if (!reader.Find(ToUtf8(file))) return Error(animelogon::i18n::Tr("package.error.no_music", {{L"name", file}}));
    for (const package::Entry *music : reader.Musics())
        if (std::find(musicFiles.begin(), musicFiles.end(), FromUtf8(music->name)) == musicFiles.end())
            return Error(animelogon::i18n::Tr("package.error.unused_music", {{L"name", FromUtf8(music->name)}}));
    // The greeting's sound files: exactly those its <sound>s name.
    for (const theme::GreetingSound &s : t.greeting.sounds)
        if (!reader.Find(ToUtf8(s.ref))) return Error(animelogon::i18n::Tr("package.error.no_greeting", {{L"name", s.ref}}));
    for (const package::Entry *sound : reader.Greetings())
        if (std::none_of(t.greeting.sounds.begin(), t.greeting.sounds.end(),
                         [&](const theme::GreetingSound &s) { return s.ref == FromUtf8(sound->name); }))
            return Error(animelogon::i18n::Tr("package.error.unused_greeting", {{L"name", FromUtf8(sound->name)}}));
    // Each font file must be one that a value of theme.xml's components names (files.h); a font a
    // value names may be left out, for the library to have or the default font to stand in for.
    std::set<std::wstring> namedFonts;
    for (const theme::Instance &i : t.components)
        for (const auto &[key, value] : i.sets)
            if (files::IsFileId(value)) namedFonts.insert(value);
    for (const package::Entry *font : reader.Fonts()) {
        std::wstring id;
        if (!package::IsFontEntry(font->name, &id) || !namedFonts.count(id))
            return Error(animelogon::i18n::Tr("package.error.unused_font", {{L"name", FromUtf8(font->name)}}));
    }
    // And each picture one that a value names, for a component's <picture> setting.
    for (const package::Entry *picture : reader.Pictures()) {
        std::wstring id;
        if (!package::IsPictureEntry(picture->name, &id) || !namedFonts.count(id))
            return Error(animelogon::i18n::Tr("package.error.unused_picture", {{L"name", FromUtf8(picture->name)}}));
    }

    // The layers' shapes: exactly those its <layer>s name.
    std::vector<std::wstring> shapes;
    for (const std::wstring &file : theme::PackageFiles(t))
        if (theme::IsPackageShapeRef(file)) shapes.push_back(file);
    for (const std::wstring &file : shapes)
        if (!reader.Find(ToUtf8(file))) return Error(animelogon::i18n::Tr("package.error.no_layer", {{L"name", file}}));
    for (const package::Entry *shape : reader.Layers())
        if (std::find(shapes.begin(), shapes.end(), FromUtf8(shape->name)) == shapes.end())
            return Error(animelogon::i18n::Tr("package.error.unused_layer", {{L"name", FromUtf8(shape->name)}}));

    // Components, normalised. Those of format 2 are counted together as they are decoded.
    uint64_t decoded = 0;
    if (!named.empty() && !paths::CreateDirectories(dir + L"\\components")) return Error(animelogon::i18n::Tr("error.temp_file"));
    for (const std::wstring &file : named) {
        if (cancel) return Stopped();
        if (theme::IsPackageFormat2Ref(file)) {
            // components\<name>\ for components/<name>.alcomp, holding what --commit-component takes.
            const std::wstring leaf = file.substr(file.find(L'/') + 1);
            const std::wstring sub = dir + L"\\components\\" + leaf.substr(0, leaf.rfind(L'.'));
            package::Reader packed;
            if (!reader.Read(*reader.Find(ToUtf8(file)), package::kMaxPackedComponentBytes, &bytes, &why) ||
                !packed.OpenBytes(std::move(bytes), &why)) {
                ALOG(L"import: %s %s %s", source.c_str(), file.c_str(), why.c_str());
                return Error(animelogon::i18n::Tr("package.error.component",
                                                  {{L"name", file}, {L"why", WithDetail(animelogon::i18n::Tr("component.error.archive"), why)}}));
            }
            if (!CreateDirectoryW(sub.c_str(), nullptr)) return Error(animelogon::i18n::Tr("error.temp_file"));
            format2::Size size(limits, decoded);
            const Result r = PackedFormatTwo(packed, sub, L"", &size, &cancel, spaces);
            decoded += size.bytes();
            if (!r.ok) {
                ALOG(L"import: %s %s %s", source.c_str(), file.c_str(), r.error.c_str());
                if (cancel || size.over() == format2::Over::Package) return r;  // said of the theme, not of this component
                return Error(animelogon::i18n::Tr("package.error.component", {{L"name", file}, {L"why", r.error}}));
            }
            continue;
        }
        skin::Skin parsed;
        bool unknown = false;
        if (!reader.Read(*reader.Find(ToUtf8(file)), package::kMaxXmlBytes, &bytes, &why) ||
            !skin::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &parsed, &why, &unknown)) {
            ALOG(L"import: %s %s %s", source.c_str(), file.c_str(), why.c_str());
            return Error(animelogon::i18n::Tr("package.error.component", {{L"name", file}, {L"why", MarkupError(unknown, why)}}));
        }
        const std::wstring out = dir + L"\\components\\" + file.substr(file.find(L'/') + 1);
        if (!WriteNew(out, skin::Normalize(parsed))) return Error(animelogon::i18n::Tr("error.temp_file"));
    }

    // The wallpaper, through the same normalisation as a file imported on its own. What a web
    // wallpaper's staging says the person should know comes along.
    std::wstring warning;
    if (namesWallpaper) {
        const std::wstring wallpaperDir = dir + L"\\wallpaper";
        Result r;
        if (t.wallpaper == L"wallpaper.alweb") {
            r = WebFromPackage(reader, *wallpaper, dir, t.name, cancel, progress);
        } else if (t.wallpaper == L"wallpaper.alscene") {
            r = SceneFromPackage(reader, *wallpaper, dir, t.name, cancel, progress);
        } else if (t.wallpaper == L"wallpaper.mp4" && reader.File() != INVALID_HANDLE_VALUE) {
            // Entries are stored (package.h), so the video is read where it lies in the package,
            // which stays open, and unwritable, until it is transcoded: no copy of a video of up to
            // 1 GB is written out and read back first.
            transcode::Source video;
            video.path = source;
            video.file = reader.File();
            video.offset = wallpaper->offset;
            video.size = wallpaper->size;
            video.name = L"wallpaper.mp4";
            r = StageVideo(video, wallpaperDir, t.name, cancel, progress);
        } else if (t.wallpaper == L"wallpaper.mp4") {
            ALOG(L"import: %s cannot be read in place", source.c_str());
            return Error(animelogon::i18n::Tr("package.error.video"));
        } else if (t.wallpaper == theme::kHdrVideoWallpaper) {
            // An HDR video goes as one chosen on its own: video.exe, which reads its container in its sandbox, takes
            // a file of its own, so it is taken out of the package first, beside the staging, and removed after.
            // What this machine makes of it (still.bmp, fallback.mp4) is made here, never taken from the package.
            const std::wstring packed = dir + L"\\wallpaper.hdr.mp4";
            if (!reader.Extract(*wallpaper, packed, &why)) {
                ALOG(L"import: %s %s %s", source.c_str(), t.wallpaper.c_str(), why.c_str());
                return Error(animelogon::i18n::Tr("error.temp_file"));
            }
            transcode::Source video;
            video.path = packed;
            video.name = theme::kHdrVideoWallpaper;
            WallpaperInfo info;
            // Neither is made of a package that is only tried.
            r = StageVideo(video, wallpaperDir, t.name, cancel, progress, &info, true, spaces != Spaces::Any);
            DeleteFileW(packed.c_str());
            // Named an HDR video, it must be one: anything else is turned away rather than kept as SDR.
            if (r.ok && HdrVideoOf(info) == HdrTransfer::None) {
                ALOG(L"import: %s names %s, which is not an HDR video", source.c_str(), t.wallpaper.c_str());
                return Error(animelogon::i18n::Tr("package.error.video"));
            }
        } else {
            const bool read = reader.Read(*wallpaper, package::kMaxPictureBytes, &bytes, &why);
            // A picture brighter than SDR white is kept as an HDR still, and the theme then names it as one, so
            // that it says format 5; any other goes the way it always has, and is named as an SDR picture.
            image::HdrPicture light;
            bool bright = false;
            if (read && image::DecodeHdrBytes(bytes.data(), bytes.size(), &light, &bright, &why) == image::Status::Ok && bright) {
                std::vector<uint8_t>().swap(bytes);
                r = StageHdrImage(light, wallpaperDir, t.name, FileName(source));
                t.wallpaper = theme::kHdrStillWallpaper;
            } else {
                image::Picture p;
                const image::Status status =
                    read ? image::NormalizeBytes(bytes.data(), bytes.size(), &p, &why) : image::Status::CannotOpen;
                std::vector<uint8_t>().swap(bytes);
                if (status != image::Status::Ok) {
                    ALOG(L"import: %s %s %s", source.c_str(), t.wallpaper.c_str(), why.c_str());
                    return Error(animelogon::i18n::Tr("package.error.picture", {{L"why", PictureProblem(status)}}));
                }
                r = StageImage(p, wallpaperDir, t.name, FileName(source));
                if (t.wallpaper == theme::kHdrStillWallpaper) t.wallpaper = L"wallpaper.png";
            }
        }
        if (!r.ok) return r;
        warning = r.warning;
    }

    // The music, as a sound file chosen for the library is: decoded into the library's form in
    // dir\music\ (music.<ext>, shown as the theme's name), or each of several in dir\music\<n>\ for the
    // n-th <sound> (shown as the name theme.xml gives it or else as its file is named), for the elevated
    // side to keep in files\ (files.h). Each packed file is taken out of the archive to be decoded, then
    // removed, so that the staging holds only what is committed.
    const bool oneMusicFile = theme::IsPackageMusicRef(t.music);
    for (size_t n = 0; n < musicFiles.size(); ++n) {
        if (cancel) return Stopped();
        const std::wstring &file = musicFiles[n];
        const std::wstring leaf = file.substr(file.find(L'/') + 1);
        const std::wstring packed = dir + L"\\music-" + leaf;
        const std::wstring musicDir = dir + L"\\music" + (oneMusicFile ? L"" : L"\\" + std::to_wstring(n + 1));
        if (!paths::CreateDirectories(musicDir) || !reader.Extract(*reader.Find(ToUtf8(file)), packed, &why)) {
            ALOG(L"import: %s %s %s", source.c_str(), file.c_str(), why.c_str());
            return Error(animelogon::i18n::Tr("error.temp_file"));
        }
        const std::wstring stem = leaf.substr(0, leaf.rfind(L'.'));
        const std::wstring shown = oneMusicFile ? t.name : n < t.musicNames.size() && !t.musicNames[n].empty() ? t.musicNames[n] : stem;
        const Result r = Sound(packed, musicDir, files::kMaxSoundSeconds, nullptr, nullptr, shown);
        DeleteFileW(packed.c_str());
        if (!r.ok) return r;
    }

    // The greeting's sounds likewise, each in dir\greeting\<n>\ for the n-th <sound>, as short as a
    // greeting's sound chosen in the settings app must be, and shown as the name theme.xml gives it or
    // else as its file is named.
    for (size_t n = 0; n < t.greeting.sounds.size(); ++n) {
        if (cancel) return Stopped();
        const theme::GreetingSound &s = t.greeting.sounds[n];
        const std::wstring leaf = s.ref.substr(s.ref.find(L'/') + 1);
        const std::wstring packed = dir + L"\\greeting-" + leaf, soundDir = dir + L"\\greeting\\" + std::to_wstring(n + 1);
        if (!paths::CreateDirectories(soundDir) || !reader.Extract(*reader.Find(ToUtf8(s.ref)), packed, &why)) {
            ALOG(L"import: %s %s %s", source.c_str(), s.ref.c_str(), why.c_str());
            return Error(animelogon::i18n::Tr("error.temp_file"));
        }
        const Result r = Sound(packed, soundDir, scenegraph::kMaxSoundSeconds, nullptr, nullptr, s.name.empty() ? leaf : s.name);
        DeleteFileW(packed.c_str());
        if (!r.ok) return r;
    }

    // The font files, each staged in dir\fonts\<id>\ as a font file chosen for the library is, once
    // it reads as a font of the format its name says and its bytes are what its name says.
    for (const package::Entry *font : reader.Fonts()) {
        if (cancel) return Stopped();
        std::wstring id, format;
        package::IsFontEntry(font->name, &id, &format);
        const std::wstring shown = FromUtf8(font->name);
        if (!reader.Read(*font, (size_t)files::kMaxFontBytes, &bytes, &why)) {
            ALOG(L"import: %s %s %s", source.c_str(), shown.c_str(), why.c_str());
            return Error(animelogon::i18n::Tr("package.error.font", {{L"name", shown}}));
        }
        const Result staged = StageFont(bytes, id, format, dir, source, shown);
        if (!staged.ok) return staged;
        std::vector<uint8_t>().swap(bytes);
    }

    // The pictures, each decoded here as a picture chosen for a <picture> setting is (Picture) and
    // staged in dir\pictures\<its id>\. Its id is its decoded bitmap's, which the values that named the
    // entry are given instead: one with transparency need not decode to the bytes it was exported from,
    // while an opaque one does and keeps its id.
    std::map<std::wstring, std::wstring> pictureIds;  // the entry's id -> the id it is staged under
    // Each is shown as the theme's name (as text, files.h) with the format it came in; when the package
    // carries more than one, numbered in the order the theme's placements name them (the archive's own
    // order follows their ids), so that its photos can be told apart by name.
    const std::wstring stem = files::ShownName(t.name.substr(0, 120), L"picture");
    const std::vector<const package::Entry *> pictures = reader.Pictures();
    std::set<std::wstring> carried;
    for (const package::Entry *picture : pictures) {
        std::wstring entryId;
        if (package::IsPictureEntry(picture->name, &entryId)) carried.insert(entryId);
    }
    std::map<std::wstring, int> number;  // the entry's id -> its number
    for (const theme::Instance &i : t.components)
        for (const auto &[key, value] : i.sets)
            if (carried.count(value) && !number.count(value)) number.emplace(value, (int)number.size() + 1);
    for (const std::wstring &id : carried)  // one no value names is refused below; numbered all the same
        if (!number.count(id)) number.emplace(id, (int)number.size() + 1);
    for (const package::Entry *picture : pictures) {
        if (cancel) return Stopped();
        std::wstring entryId;
        package::IsPictureEntry(picture->name, &entryId);
        const std::wstring shown = FromUtf8(picture->name);
        image::Picture p;
        std::vector<uint8_t> bmp;
        std::wstring id;
        image::Status status = image::Status::CannotOpen;
        if (reader.Read(*picture, package::kMaxPictureBytes, &bytes, &why))
            status = image::DecodeChosenPicture(bytes.data(), bytes.size(), &bmp, &id, &p, &why);
        std::vector<uint8_t>().swap(bytes);
        if (status != image::Status::Ok) {
            ALOG(L"import: %s %s is not a picture that can be read (%s)", source.c_str(), shown.c_str(), why.c_str());
            return Error(animelogon::i18n::Tr("package.error.picture_file", {{L"name", shown}}));
        }
        pictureIds[entryId] = id;
        const std::wstring sub = dir + L"\\pictures\\" + id;
        if (GetFileAttributesW(sub.c_str()) != INVALID_FILE_ATTRIBUTES) continue;  // another entry decoded the same
        files::File f;
        f.kind = files::Kind::Picture;
        f.name = stem + (carried.size() > 1 ? L" " + std::to_wstring(number[entryId]) : std::wstring()) + L".png";
        f.width = p.width;
        f.height = p.height;
        if (!paths::CreateDirectories(sub) || !WriteNew(sub + L"\\picture.bmp", bmp.data(), bmp.size()) ||
            !WriteNew(sub + L"\\file.ini", files::Serialize(f)))
            return Error(animelogon::i18n::Tr("error.temp_file"));
    }
    for (theme::Instance &i : t.components)
        for (auto &[key, value] : i.sets)
            if (const auto it = pictureIds.find(value); it != pictureIds.end()) value = it->second;

    // The layers' shapes, each decoded here and staged in dir\layers\<name>\ as one chosen for the library
    // is, shown as the theme's name with its file's.
    for (const std::wstring &file : shapes) {
        if (cancel) return Stopped();
        const std::wstring leaf = file.substr(file.find(L'/') + 1);
        const std::wstring sub = dir + L"\\layers\\" + leaf.substr(0, leaf.rfind(L'.'));
        files::Shape shape;
        std::vector<uint8_t> kept;
        image::Status status = image::Status::CannotOpen;
        if (reader.Read(*reader.Find(ToUtf8(file)), package::kMaxLayerBytes, &bytes, &why))
            status = image::DecodeShape(bytes.data(), bytes.size(), &kept, nullptr, &shape, &why, t.layers.front().own);
        std::vector<uint8_t>().swap(bytes);
        if (status != image::Status::Ok) {
            ALOG(L"import: %s %s is not a picture that can be read (%s)", source.c_str(), file.c_str(), why.c_str());
            return Error(animelogon::i18n::Tr("package.error.picture_file", {{L"name", file}}));
        }
        if (!paths::CreateDirectories(sub) || !WriteShape(sub, kept, shape, files::ShownName(stem.substr(0, 80) + L" " + leaf, leaf)))
            return Error(animelogon::i18n::Tr("error.temp_file"));
    }

    if (cancel) return Stopped();
    if (!WriteNew(dir + L"\\theme.xml", theme::Normalize(t))) return Error(animelogon::i18n::Tr("error.temp_file"));
    if (progress) progress(1.0);
    Result r;
    r.ok = true;
    r.name = t.name;
    r.warning = warning;
    return r;
}

constexpr size_t kMaxComponentFiles = 512;
constexpr uint64_t kMaxComponentTotal = 256ull * 1024 * 1024;

// Makes the folders `relative` (a/b/c.png) needs under `dir`.
bool MakeParents(const std::wstring &dir, const std::wstring &relative) {
    std::wstring at = dir;
    for (size_t start = 0, slash; (slash = relative.find(L'/', start)) != std::wstring::npos; start = slash + 1) {
        at += L"\\" + relative.substr(start, slash - start);
        if (!CreateDirectoryW(at.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    }
    return true;
}

std::wstring Native(std::wstring relative) {
    std::replace(relative.begin(), relative.end(), L'/', L'\\');
    return relative;
}

// The files under `folder`\`sub` (assets or lib), as names relative to `folder` with '/', that
// `fits` admits; links and anything else are passed over. `why` is the refusal as the person reads it.
bool Gather(const std::wstring &folder, const std::wstring &sub, bool (*fits)(const std::wstring &),
            std::vector<std::pair<std::wstring, std::vector<uint8_t>>> *out, uint64_t *total, std::wstring *why) {
    std::vector<std::wstring> pending{sub};
    while (!pending.empty()) {
        const std::wstring rel = pending.back();
        pending.pop_back();
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileExW((folder + L"\\" + Native(rel) + L"\\*").c_str(), FindExInfoBasic, &fd,
                                       FindExSearchNameMatch, nullptr, 0);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L".." || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const std::wstring child = rel + L"/" + name;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (child.size() < 200) pending.push_back(child);
                continue;
            }
            if (!fits(child)) continue;
            if (out->size() >= kMaxComponentFiles) {
                FindClose(find);
                *why = animelogon::i18n::Tr("component.error.files", {{L"n", std::to_wstring(kMaxComponentFiles)}});
                return false;
            }
            std::vector<uint8_t> bytes;
            if (!secure::ReadFileBytes(folder + L"\\" + Native(child), &bytes, package::kMaxPartBytes) ||
                (*total += bytes.size()) > kMaxComponentTotal) {
                FindClose(find);
                *why = animelogon::i18n::Tr("component.error.file", {{L"name", child}});
                return false;
            }
            out->emplace_back(child, std::move(bytes));
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    return true;
}

bool IsModule(const std::wstring &name) {
    std::string narrow;
    for (wchar_t c : name) {
        if (c < 0x20 || c > 0x7E) return false;
        narrow.push_back((char)c);
    }
    package::Kind kind;
    return name.compare(0, 4, L"lib/") == 0 && package::Classify(narrow, &kind) && kind == package::Kind::Part;
}

bool IsAsset(const std::wstring &name) { return alc::IsAssetPath(name); }

// The .alc files beside component.alc in `folder` (alc::IsImportName), each at most alc::kMaxBytes;
// `why` as Gather's.
bool GatherImports(const std::wstring &folder, std::vector<std::pair<std::wstring, std::vector<uint8_t>>> *out, uint64_t *total,
                   std::wstring *why) {
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW((folder + L"\\*.alc").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return true;
    bool ok = true;
    do {
        const std::wstring name = fd.cFileName;
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || !alc::IsImportName(name)) continue;
        std::vector<uint8_t> bytes;
        if (!secure::ReadFileBytes(folder + L"\\" + name, &bytes, alc::kMaxBytes) || (*total += bytes.size()) > kMaxComponentTotal) {
            *why = animelogon::i18n::Tr("component.error.file", {{L"name", name}});
            ok = false;
            break;
        }
        out->emplace_back(name, std::move(bytes));
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return ok;
}

using Files = std::vector<std::pair<std::wstring, std::vector<uint8_t>>>;

// A component, or a theme's components, that came to more than format2::Limits allow, as the person reads it.
Result TooMuch(const format2::Size &size) {
    const format2::Limits &limits = size.limits();
    if (size.over() == format2::Over::Files)
        return Error(animelogon::i18n::Tr("component.error.decoded_files", {{L"n", std::to_wstring(limits.files)}}));
    const bool together = size.over() == format2::Over::Package;
    const uint64_t most = together ? limits.package : limits.bytes;
    const std::wstring max = most >> 30 && !(most & ((1ull << 30) - 1)) ? Format(L"%llu GB", most >> 30)
                             : most >> 20                              ? Format(L"%llu MB", most >> 20)
                                                                       : Format(L"%llu KB", most >> 10);
    return Error(animelogon::i18n::Tr(together ? "package.error.decoded_size" : "component.error.decoded_size", {{L"max", max}}));
}

// component.alc, the assets and modules, and the manifest.json of a component archive (package.h).
// An archive without a manifest is refused: every writer of one writes it (alc::PackageManifest).
// `why` is the refusal as the person reads it.
bool FromArchive(const package::Reader &archive, std::vector<uint8_t> *alcBytes, Files *files, std::string *manifest, std::wstring *why) {
    bool manifested = false;
    for (const package::Entry &e : archive.Entries()) {
        if (e.kind == package::Kind::Preview) continue;
        if (e.kind != package::Kind::Alc && e.kind != package::Kind::Part && e.kind != package::Kind::Manifest) {
            ALOG(L"import: the archive holds %s, which no component archive does", FromUtf8(e.name).c_str());
            return *why = animelogon::i18n::Tr("component.error.archive"), false;
        }
        std::vector<uint8_t> bytes;
        const size_t limit = e.kind == package::Kind::Alc ? alc::kMaxBytes : e.kind == package::Kind::Manifest ? manifest::kMaxBytes : package::kMaxPartBytes;
        std::wstring problem;
        if (!archive.Read(e, limit, &bytes, &problem)) return *why = WithDetail(animelogon::i18n::Tr("component.error.archive"), problem), false;
        if (e.kind == package::Kind::Alc) *alcBytes = std::move(bytes);
        else if (e.kind == package::Kind::Manifest) manifest->assign(bytes.begin(), bytes.end()), manifested = true;
        else files->emplace_back(std::wstring(e.name.begin(), e.name.end()), std::move(bytes));
    }
    if (!manifested) return *why = animelogon::i18n::Tr("component.error.no_manifest"), false;
    return true;
}

Result WriteFormatTwo(const std::vector<uint8_t> &alcBytes, const Files &files, const std::wstring &dir, const std::string *manifest,
                      const std::wstring &replacing, format2::Size *size, const std::atomic<bool> *cancel, Spaces spaces);

Result PackedFormatTwo(const package::Reader &archive, const std::wstring &dir, const std::wstring &replacing, format2::Size *size,
                       const std::atomic<bool> *cancel, Spaces spaces) {
    std::vector<uint8_t> alcBytes;
    Files files;
    std::string manifest;
    std::wstring why;
    if (!FromArchive(archive, &alcBytes, &files, &manifest, &why)) return Error(why);
    return WriteFormatTwo(alcBytes, files, dir, &manifest, replacing, size, cancel, spaces);
}

Result FormatTwo(const std::wstring &source, const std::wstring &dir, const std::wstring &replacing, const format2::Limits &limits,
                 const std::atomic<bool> *cancel) {
    format2::Size size(limits);
    std::vector<uint8_t> alcBytes;
    Files files;
    std::wstring why;
    if (Extension(source) == L"alcomp") {
        package::Reader archive;
        if (!archive.Open(source, &why)) {
            // Not a zip archive AnimeLogon reads: what is wrong with it goes to the log; a compressed one
            // is said, since packing it again stored is the remedy.
            ALOG(L"import: %s %s", source.c_str(), why.c_str());
            return Error(archive.Compressed() ? animelogon::i18n::Tr("component.error.compressed") : animelogon::i18n::Tr("component.error.archive"));
        }
        return PackedFormatTwo(archive, dir, replacing, &size, cancel, Spaces::Own);
    }
    // A component.alc stands for its folder.
    const std::wstring folder = source.substr(0, source.find_last_of(L"\\/"));
    uint64_t total = 0;
    if (!secure::ReadFileBytes(source, &alcBytes, alc::kMaxBytes)) return Error(animelogon::i18n::Tr("component.error.read"));
    if (!GatherImports(folder, &files, &total, &why) || !Gather(folder, L"assets", IsAsset, &files, &total, &why) ||
        !Gather(folder, L"lib", IsModule, &files, &total, &why))
        return Error(why);
    return WriteFormatTwo(alcBytes, files, dir, nullptr, replacing, &size, cancel, Spaces::Own);
}

// The component as --commit-component takes it: component.alc, the files it imports, its assets and
// modules, and each asset decoded into the canonical bitmap the logon screen reads. From a package,
// `manifest` is its manifest.json, which must say what the component read here says of itself.
// `replacing` is the installed component it is to replace, if any, whose namespace it may keep.
// `size` counts what is written, each file before it is: a small picture decodes to a large bitmap, and what the
// elevated helper would refuse for its size is not written out first.
Result WriteFormatTwo(const std::vector<uint8_t> &alcBytes, const Files &files, const std::wstring &dir, const std::string *manifest,
                      const std::wstring &replacing, format2::Size *size, const std::atomic<bool> *cancel, Spaces spaces) {
    std::wstring why;
    alc::Component parsed;
    const alc::Imports imports = [&files](const std::wstring &name, std::string *utf8, std::wstring *said) {
        for (const auto &[file, bytes] : files)
            if (file == name) return utf8->assign(bytes.begin(), bytes.end()), true;
        if (said) *said = L"there is no such file beside component.alc";
        return false;
    };
    const std::string_view alcText((const char *)alcBytes.data(), alcBytes.size());
    alc::ParseFailure failure;
    if (!alc::Parse(alcText, &parsed, &why, imports, nullptr, &failure)) return Error(MarkupError(failure.unknown, why));
    if (manifest && !alc::CheckManifest(parsed, alcText, *manifest, &why))
        return Error(WithDetail(animelogon::i18n::Tr("component.error.manifest"), why));
    // A .alc file beside it that it does not import is a mistake, not something to carry along.
    for (const auto &[name, bytes] : files)
        if (alc::IsImportName(name) && std::find(parsed.imports.begin(), parsed.imports.end(), name) == parsed.imports.end())
            return Error(animelogon::i18n::Tr("component.error.stray", {{L"name", name}}));
    // Its scripts and modules compile, or it is not installed: a script that cannot run is no
    // better found on the lock screen. Only compiled here, as the person; nothing runs.
    std::vector<std::pair<std::wstring, std::string>> modules;
    for (const auto &[name, bytes] : files)
        if (name.compare(0, 4, L"lib/") == 0) modules.emplace_back(name, std::string(bytes.begin(), bytes.end()));
    if (!scriptcheck::Compiles(parsed, modules, &why)) return Error(WithDetail(animelogon::i18n::Tr("component.error.script"), why));
    // The addresses it declares keep to the rules, public suffixes and all (the reader checked the rest).
    if (!netallow::CheckComponent(parsed, &why)) return Error(WithDetail(animelogon::i18n::Tr("component.error.network"), why));
    // Its namespace is its own: one an installed component has already is not taken from it, unless
    // that component is the one it replaces.
    if (!parsed.space.name.empty()) {
        animelogon::channels::Directory installed;
        installed.Refresh();
        const animelogon::channels::Directory::Entry *owner = installed.Owner(parsed.space.name);
        // Told by the key the helper tells it by, of the very files that are written below.
        const auto same = [&] {
            const std::string key = animelogon::Format2Key(alcBytes, files);
            return !key.empty() && key == animelogon::Format2KeyOf(animelogon::ComponentDir(owner->id));
        };
        if (owner && spaces != Spaces::Any && (replacing.empty() || owner->id != replacing) && !(spaces == Spaces::Reused && same()))
            return Error(animelogon::i18n::Tr("component.error.namespace", {{L"space", parsed.space.name}, {L"owner", owner->name}}));
    }
    if (!size->AddAlc(alcBytes.size())) return TooMuch(*size);
    for (const auto &[name, bytes] : files) {
        if (cancel && *cancel) return Stopped();
        if (!size->AddFile(bytes.size())) return TooMuch(*size);
        if (!MakeParents(dir, name) || !WriteNew(dir + L"\\" + Native(name), bytes.data(), bytes.size()))
            return Error(animelogon::i18n::Tr("error.temp_file"));
        if (alc::IsSoundPath(name)) {
            // The samples the logon screen plays, decoded here, as the person, never there.
            std::vector<uint8_t> pcm;
            const transcode::SoundResult decoded = transcode::DecodeSound(dir + L"\\" + Native(name), alc::kMaxSoundSeconds, &pcm);
            if (decoded == transcode::SoundResult::TooLong)
                return Error(animelogon::i18n::Tr("component.error.sound_long",
                                                  {{L"name", name}, {L"seconds", std::to_wstring((int)alc::kMaxSoundSeconds)}}));
            if (decoded != transcode::SoundResult::Ok) return Error(animelogon::i18n::Tr("component.error.sound", {{L"name", name}}));
            const std::vector<uint8_t> wav = CanonicalWav(pcm.data(), pcm.size());
            const std::wstring sound = L"sounds/" + name.substr(7) + L".wav";
            if (!size->AddFile(wav.size())) return TooMuch(*size);
            if (wav.empty() || !MakeParents(dir, sound) || !WriteNew(dir + L"\\" + Native(sound), wav.data(), wav.size()))
                return Error(animelogon::i18n::Tr("error.temp_file"));
            continue;
        }
        if (!IsAsset(name)) continue;
        // The pixels the logon screen reads, decoded here, as the person, never there: an
        // animated image's further frames beside its first, with how long each shows and the parts
        // it names. A Lottie animation is drawn into frames in the sandboxed scene renderer, as
        // large as the component shows it.
        animelogon::Animation decoded;
        const animelogon::LottieBaker sandboxed = [](const std::vector<uint8_t> &json, int side, animelogon::Animation *out,
                                                     std::wstring *problem) {
            scene::LottieFrames f;
            if (!scene::BakeLottie(json, side, &f, problem)) return false;
            out->frames = std::move(f.frames);
            out->delays = std::move(f.delays);
            out->segments = std::move(f.segments);
            return true;
        };
        const int side = animelogon::LottieSide(alc::ImageShare(parsed, name));
        if (!animelogon::DecodeFrames(name, bytes, &decoded, &why, sandboxed, side))
            return Error(WithDetail(animelogon::i18n::Tr("component.error.picture", {{L"name", name}}), why));
        const std::vector<image::Picture> &frames = decoded.frames;
        const std::wstring stem = L"images/" + name.substr(7);
        for (size_t i = 0; i < frames.size(); ++i) {
            const image::Picture &picture = frames[i];
            const std::vector<uint8_t> canonical =
                bitmap::BuildPremultiplied(picture.width, picture.height, picture.bgra.data(), picture.bgra.size());
            const std::wstring image = stem + (i ? L"." + std::to_wstring(i) : L"") + L".bmp";
            if (!size->AddFile(canonical.size())) return TooMuch(*size);
            if (canonical.empty() || !MakeParents(dir, image) || !WriteNew(dir + L"\\" + Native(image), canonical.data(), canonical.size()))
                return Error(animelogon::i18n::Tr("error.temp_file"));
        }
        if (frames.size() > 1) {
            const std::string text = alc::WriteDelays(decoded.delays);
            if (!size->AddFile(text.size())) return TooMuch(*size);
            if (!WriteNew(dir + L"\\" + Native(stem + L".frames"), text.data(), text.size())) return Error(animelogon::i18n::Tr("error.temp_file"));
        }
        if (frames.size() > 1 && !decoded.segments.empty()) {
            const std::string text = alc::WriteSegments(decoded.segments);
            if (!size->AddFile(text.size())) return TooMuch(*size);
            if (!WriteNew(dir + L"\\" + Native(stem + L".segments"), text.data(), text.size()))
                return Error(animelogon::i18n::Tr("error.temp_file"));
        }
    }
    if (!WriteNew(dir + L"\\component.alc", alcBytes.data(), alcBytes.size())) return Error(animelogon::i18n::Tr("error.temp_file"));
    Result r;
    r.ok = true;
    r.name = alc::InterfaceText(parsed, parsed.name);  // as the settings app says it once installed
    return r;
}

}  // namespace

Result Component(const std::wstring &source, const std::wstring &dir, const std::wstring &replacing, const format2::Limits &limits,
                 const std::atomic<bool> *cancel) {
    const std::wstring ext = Extension(source);
    if (ext == L"alc" || ext == L"alcomp") return FormatTwo(source, dir, replacing, limits, cancel);
    std::vector<uint8_t> bytes;
    skin::Skin parsed;
    std::wstring why;
    if (!secure::ReadFileBytes(source, &bytes, kMaxComponentBytes)) return Error(animelogon::i18n::Tr("component.error.read"));
    bool unknown = false;
    if (!skin::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &parsed, &why, &unknown)) return Error(MarkupError(unknown, why));
    if (!WriteNew(dir + L"\\component.xml", skin::Normalize(parsed))) return Error(animelogon::i18n::Tr("error.temp_file"));
    Result r;
    r.ok = true;
    r.name = parsed.name;
    return r;
}

Result Sound(const std::wstring &source, const std::wstring &dir, double maxSeconds, std::wstring *id, double *seconds,
             const std::wstring &shownAs) {
    const std::wstring name = files::ShownName(shownAs.empty() ? FileName(source) : shownAs, L"sound");
    std::vector<uint8_t> pcm;
    const transcode::SoundResult decoded = transcode::DecodeSound(source, maxSeconds, &pcm);
    if (decoded == transcode::SoundResult::TooLong)
        return Error(animelogon::i18n::Tr("sound.error.long", {{L"name", name}, {L"seconds", Format(L"%g", maxSeconds)}}));
    const std::vector<uint8_t> wav = decoded == transcode::SoundResult::Ok ? CanonicalWav(pcm.data(), pcm.size()) : std::vector<uint8_t>();
    if (wav.empty()) return Error(animelogon::i18n::Tr("sound.error.read", {{L"name", name}}));
    files::File f;
    f.name = name;
    f.seconds = (double)pcm.size() / (48000.0 * 4);
    const std::string info = files::Serialize(f);
    if (!WriteNew(dir + L"\\sound.wav", wav.data(), wav.size()) || !WriteNew(dir + L"\\file.ini", info))
        return Error(animelogon::i18n::Tr("error.temp_file"));
    if (id) *id = Sha256Of(wav.data(), wav.size());
    if (seconds) *seconds = f.seconds;
    Result r;
    r.ok = true;
    r.name = name;
    return r;
}

Result Font(const std::wstring &source, const std::wstring &dir, std::wstring *id, std::wstring *family) {
    const std::wstring name = files::ShownName(FileName(source), L"font");
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(source.c_str(), GetFileExInfoStandard, &data) &&
        (((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow) > files::kMaxFontBytes)
        return Error(animelogon::i18n::Tr("font.error.large", {{L"name", name}, {L"mb", Format(L"%llu", files::kMaxFontBytes >> 20)}}));
    std::vector<uint8_t> bytes;
    files::File f;
    f.kind = files::Kind::Font;
    f.name = name;
    if (secure::ReadFileBytes(source, &bytes, (size_t)files::kMaxFontBytes)) {
        f.format = files::FontFormat(bytes.data(), bytes.size());
        if (!f.format.empty()) f.family = fonts::FamilyOf(bytes.data(), bytes.size());
    }
    if (f.family.empty()) return Error(animelogon::i18n::Tr("font.error.read", {{L"name", name}}));
    const std::string info = files::Serialize(f);
    if (!WriteNew(dir + L"\\font.bin", bytes.data(), bytes.size()) || !WriteNew(dir + L"\\file.ini", info))
        return Error(animelogon::i18n::Tr("error.temp_file"));
    if (id) *id = Sha256Of(bytes.data(), bytes.size());
    if (family) *family = f.family;
    Result r;
    r.ok = true;
    r.name = name;
    return r;
}

Result Picture(const std::wstring &source, const std::wstring &dir, std::wstring *id, const std::wstring &shownAs,
               image::Status *status) {
    const std::wstring name = files::ShownName(shownAs.empty() ? FileName(source) : shownAs, L"picture");
    if (status) *status = image::Status::Failed;
    std::vector<uint8_t> bytes;
    std::wstring why;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    image::Status decoded = image::Status::Ok;
    if (!GetFileAttributesExW(source.c_str(), GetFileExInfoStandard, &data)) decoded = image::Status::CannotOpen;
    else if ((((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow) > image::kMaxSourceBytes) decoded = image::Status::TooLarge;
    else if (!secure::ReadFileBytes(source, &bytes, (size_t)image::kMaxSourceBytes)) decoded = image::Status::CannotOpen;
    image::Picture p;
    std::vector<uint8_t> bmp;
    std::wstring staged;
    if (decoded == image::Status::Ok) decoded = image::DecodeChosenPicture(bytes.data(), bytes.size(), &bmp, &staged, &p, &why);
    std::vector<uint8_t>().swap(bytes);
    if (status) *status = decoded;
    if (decoded != image::Status::Ok) {
        ALOG(L"import: picture %s %s", source.c_str(), why.c_str());
        // A format Windows reads only with an extension from the Microsoft Store says which.
        const std::wstring ext = Extension(source);
        if (decoded == image::Status::NotAnImage || decoded == image::Status::Failed) {
            if (ext == L"heic" || ext == L"heif" || ext == L"hif") return Error(animelogon::i18n::Tr("picture.error.heif"));
            if (ext == L"avif") return Error(animelogon::i18n::Tr("picture.error.avif"));
        }
        return Error(PictureProblem(decoded));
    }
    files::File f;
    f.kind = files::Kind::Picture;
    f.name = name;
    f.width = p.width;
    f.height = p.height;
    if (!WriteNew(dir + L"\\picture.bmp", bmp.data(), bmp.size()) || !WriteNew(dir + L"\\file.ini", files::Serialize(f)))
        return Error(animelogon::i18n::Tr("error.temp_file"));
    if (id) *id = staged;
    Result r;
    r.ok = true;
    r.name = name;
    return r;
}

Result Shape(const std::wstring &source, const std::wstring &dir, std::wstring *id, const std::wstring &shownAs) {
    const std::wstring name = files::ShownName(shownAs.empty() ? FileName(source) : shownAs, L"shape");
    std::vector<uint8_t> bytes, file;
    files::Shape shape;
    std::wstring why, staged;
    image::Status status = image::Status::CannotOpen;
    if (secure::ReadFileBytes(source, &bytes, (size_t)image::kMaxSourceBytes))
        status = image::DecodeShape(bytes.data(), bytes.size(), &file, &staged, &shape, &why);
    if (status != image::Status::Ok) {
        ALOG(L"import: shape %s %s", source.c_str(), why.c_str());
        return Error(PictureProblem(status));
    }
    if (!WriteShape(dir, file, shape, name)) return Error(animelogon::i18n::Tr("error.temp_file"));
    if (id) *id = staged;
    Result r;
    r.ok = true;
    r.name = name;
    return r;
}

Result PageFile(const std::wstring &source, const std::wstring &dir, bool images, bool videos, std::wstring *id,
                std::wstring *kind) {
    const std::wstring name = files::ShownName(FileName(source), L"file");
    HANDLE in = CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (in == INVALID_HANDLE_VALUE) return Error(animelogon::i18n::Tr("page_file.error.read", {{L"name", name}}));
    struct Close {
        HANDLE h;
        ~Close() { CloseHandle(h); }
    } closeIn{in};
    LARGE_INTEGER size{};
    uint8_t head[16]{};
    DWORD got = 0;
    if (!GetFileSizeEx(in, &size) || !ReadFile(in, head, sizeof(head), &got, nullptr))
        return Error(animelogon::i18n::Tr("page_file.error.read", {{L"name", name}}));
    const std::wstring format = files::MediaFormat(head, got);
    const bool image = files::IsImageFormat(format) && images, video = files::IsVideoFormat(format) && videos;
    if (!image && !video) return Error(animelogon::i18n::Tr(images && videos ? "page_file.error.kind" : images ? "page_file.error.image" : "page_file.error.video", {{L"name", name}}));
    const uint64_t most = image ? files::kMaxImageBytes : files::kMaxVideoBytes;
    if ((uint64_t)size.QuadPart > most)
        return Error(animelogon::i18n::Tr("page_file.error.large", {{L"name", name}, {L"mb", Format(L"%llu", most >> 20)}}));
    // Copied as it is, and hashed on the way.
    LARGE_INTEGER start{};
    HANDLE out = SetFilePointerEx(in, start, nullptr, FILE_BEGIN)
                     ? CreateFileW((dir + L"\\media.bin").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)
                     : INVALID_HANDLE_VALUE;
    if (out == INVALID_HANDLE_VALUE) return Error(animelogon::i18n::Tr("error.temp_file"));
    Sha256 hash;
    std::vector<uint8_t> buffer(1 << 20);
    bool ok = true;
    for (uint64_t done = 0; ok && done < (uint64_t)size.QuadPart;) {
        DWORD read = 0, wrote = 0;
        ok = ReadFile(in, buffer.data(), (DWORD)buffer.size(), &read, nullptr) && read > 0 &&
             WriteFile(out, buffer.data(), read, &wrote, nullptr) && wrote == read;
        if (ok) hash.Update(buffer.data(), read);
        done += read;
    }
    ok = CloseHandle(out) && ok;
    files::File f;
    f.kind = image ? files::Kind::Image : files::Kind::Video;
    f.name = name;
    f.format = format;
    if (!ok || !WriteNew(dir + L"\\file.ini", files::Serialize(f))) return Error(animelogon::i18n::Tr("error.temp_file"));
    if (id) *id = hash.Finish();
    if (kind) *kind = image ? L"image" : L"video";
    Result r;
    r.ok = true;
    r.name = name;
    return r;
}

Result PluginComponents(const std::wstring &source, const std::wstring &dir, std::vector<std::wstring> *names, bool *has) {
    if (has) *has = false;
    if (names) names->clear();
    animelogon::plugin::Checked c;
    std::wstring why;
    if (!animelogon::plugin::CheckArchive(source, &c, &why)) {
        ALOG(L"import: %s is not a plugin this program installs: %s", source.c_str(), why.c_str());
        return Error(animelogon::i18n::Tr("plugin.error.invalid"));
    }
    const std::string prefix = animelogon::plugin::kComponentsDir;
    std::vector<const package::Entry *> entries;
    for (const package::Entry &e : c.reader->Entries())
        if (e.name.compare(0, prefix.size(), prefix) == 0) entries.push_back(&e);
    if (entries.empty()) return Result{};
    if (has) *has = true;
    const std::wstring shown = source + L" (components/)";
    auto refused = [&](const std::wstring &file, const std::wstring &problem) {
        ALOG(L"import: %s %s: %s", shown.c_str(), file.c_str(), problem.c_str());
        return Error(animelogon::i18n::Tr("package.error.component", {{L"name", file}, {L"why", problem}}));
    };
    if (entries.size() > animelogon::plugin::kMaxComponents)
        return refused(L"components/", Format(L"holds %zu components, more than %zu", entries.size(), animelogon::plugin::kMaxComponents));

    // Each as a component archive imported on its own is staged, with the id it is installed under
    // (PluginComponentId) as the one it may replace: an update's copy keeps an earlier copy's namespace.
    std::set<std::wstring> fonts;  // the file ids their <font> settings default to
    for (const package::Entry *e : entries) {
        const std::wstring file = FromUtf8(e->name);
        if (!theme::IsPackageFormat2Ref(file))
            return refused(file, L"is not a component archive named components/<name>.alcomp, and nothing else goes under components/");
        const std::wstring leaf = file.substr(prefix.size());
        const std::wstring name = leaf.substr(0, leaf.rfind(L'.'));
        std::vector<uint8_t> bytes;
        package::Reader packed;
        if (!c.reader->Read(*e, package::kMaxPackedComponentBytes, &bytes, &why) || !packed.OpenBytes(std::move(bytes), &why))
            return refused(file, WithDetail(animelogon::i18n::Tr("component.error.archive"), why));
        std::vector<uint8_t> alcBytes;
        Files parts;
        std::string manifest;
        if (!FromArchive(packed, &alcBytes, &parts, &manifest, &why)) return refused(file, why);
        const std::wstring sub = dir + L"\\components\\" + name;
        if (!paths::CreateDirectories(sub)) return Error(animelogon::i18n::Tr("error.temp_file"));
        format2::Size size;
        const Result written = WriteFormatTwo(alcBytes, parts, sub, &manifest, PluginComponentId(c.manifest.id, name), &size, nullptr, Spaces::Own);
        if (!written.ok) return refused(file, written.error);
        // Read once more for its settings: WriteFormatTwo has read it the same way, without error.
        alc::Component parsed;
        const alc::Imports imports = [&parts](const std::wstring &import, std::string *utf8, std::wstring *said) {
            for (const auto &[part, partBytes] : parts)
                if (part == import) return utf8->assign(partBytes.begin(), partBytes.end()), true;
            if (said) *said = L"there is no such file beside component.alc";
            return false;
        };
        if (alc::Parse(std::string_view((const char *)alcBytes.data(), alcBytes.size()), &parsed, &why, imports))
            for (const alc::Setting &s : parsed.settings)
                if (s.kind == alc::SettingKind::Font && files::IsFileId(s.fallback)) fonts.insert(s.fallback);
        if (names) names->push_back(name);
    }

    // Each font so named that the plugin carries, as for the theme it comes with (PluginTheme); one it
    // does not carry is for the library to have already, or the default font to stand in for.
    for (const std::wstring &id : fonts)
        for (const animelogon::plugin::File &f : c.manifest.files) {
            const size_t dot = f.path.rfind('.');
            const std::string ext = dot == std::string::npos ? "" : f.path.substr(dot + 1);
            if (f.sha256 != id || (ext != "ttf" && ext != "otf" && ext != "ttc") || f.bytes > files::kMaxFontBytes) continue;
            const package::Entry *e = c.reader->Find(f.path);
            std::vector<uint8_t> font;
            if (!e || !c.reader->Read(*e, (size_t)files::kMaxFontBytes, &font, &why)) return refused(FromUtf8(f.path), why);
            const Result staged = StageFont(font, id, FromUtf8(ext), dir, shown, FromUtf8(f.path));
            if (!staged.ok) return staged;
            break;
        }

    Result r;
    r.ok = true;
    r.plugin = c.manifest.id;
    r.name = c.manifest.Name(animelogon::i18n::Tag(animelogon::i18n::Current()));
    return r;
}

}  // namespace staging
