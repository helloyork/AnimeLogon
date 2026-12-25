#include "sceneimport.h"
#include "animelogon/i18n.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <set>
#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/image.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/scenehost.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/texture.h"
#include "animelogon/theme.h"
#include "transcode.h"
using Microsoft::WRL::ComPtr;
using namespace animelogon;
namespace staging {
namespace {
Result Error(const std::wstring &why) { Result r; r.error = animelogon::i18n::Tr("scene_import.error", {{L"why", why}}); return r; }
// The scene could not be drawn: `why` is what the renderer said, such as an error in one of its shaders.
Result NotDrawn(const std::wstring &why) {
    ALOG(L"import: the scene cannot be drawn: %s", why.c_str());
    Result r; r.error = WithDetail(animelogon::i18n::Tr("scene_import.not_drawn"), std::wstring(Trim(why))); return r;
}
// A scene's archive that package::Reader does not open, `why` as it says.
Result NotOpened(const package::Reader &reader, const std::wstring &shown, const std::wstring &why, const char *invalid) {
    ALOG(L"import: %s %s", shown.c_str(), why.c_str());
    Result r;
    r.error = reader.TooLarge().limit ? TooLarge(reader.TooLarge()) : animelogon::i18n::Tr(reader.Compressed() ? "scene_import.compressed" : invalid);
    return r;
}
bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const bool ok = bytes.size() <= MAXDWORD && WriteFile(h, bytes.data(), (DWORD)bytes.size(), &n, nullptr) && n == bytes.size();
    CloseHandle(h); if (!ok) DeleteFileW(path.c_str()); return ok;
}
bool Text(const std::wstring &path, const std::string &s) {
    return Write(path, {(const uint8_t *)s.data(), (const uint8_t *)s.data()+s.size()});
}
bool MediaFoundation() {
    static const bool ready = [] {
        HMODULE m = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) return false;
        FreeLibrary(m); return SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    }();
    return ready;
}
std::pair<int,int> TrialSize() {
    RECT wall{}; std::pair<int,int> largest{1920,1080}; int64_t area = 0;
    DISPLAY_DEVICEW display{}; display.cb = sizeof(display);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr,i,&display,0); ++i) {
        if (!(display.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        DEVMODEW mode{}; mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(display.DeviceName,ENUM_CURRENT_SETTINGS,&mode)) continue;
        const int w = mode.dmPelsWidth, h = mode.dmPelsHeight;
        RECT rect{mode.dmPosition.x,mode.dmPosition.y,mode.dmPosition.x+w,mode.dmPosition.y+h};
        UnionRect(&wall,&wall,&rect);
        if ((int64_t)w*h > area) { largest = {w,h}; area = (int64_t)w*h; }
    }
    if (LoadSettings(false).monitorMode == MonitorMode::Span && area) largest = {wall.right-wall.left,wall.bottom-wall.top};
    return largest;
}
using Picture = image::Picture;
// The first picture of the video.mp4 just staged, which is `width` x `height`.
bool FirstFrame(const std::wstring &path, int width, int height, Picture *out) {
    if (!MediaFoundation()) return false;
    ComPtr<IMFAttributes> attributes;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> wanted;
    if (FAILED(MFCreateAttributes(&attributes, 1)) ||
        FAILED(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) ||
        FAILED(MFCreateSourceReaderFromURL(path.c_str(), attributes.Get(), &reader)) ||
        FAILED(reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE)) ||
        FAILED(reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE)) ||
        FAILED(MFCreateMediaType(&wanted)) || FAILED(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) ||
        FAILED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, wanted.Get())))
        return false;
    for (int tries = 0; tries < 64; ++tries) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, nullptr, &sample)) ||
            (flags & MF_SOURCE_READERF_ENDOFSTREAM))
            return false;
        if (!sample) continue;
        ComPtr<IMFMediaType> type;
        UINT32 decodedWidth = 0, decodedHeight = 0;
        if (FAILED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type)) ||
            FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &decodedWidth, &decodedHeight)) || !decodedWidth || !decodedHeight)
            return false;
        // The picture may be smaller than the decoded frame, which is padded to whole macroblocks.
        MFVideoArea area{};
        UINT32 left = 0, top = 0, w = std::min(decodedWidth, (UINT32)width), h = std::min(decodedHeight, (UINT32)height);
        if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof(area), nullptr))) {
            left = (UINT32)std::clamp((int)area.OffsetX.value, 0, (int)decodedWidth-1);
            top = (UINT32)std::clamp((int)area.OffsetY.value, 0, (int)decodedHeight-1);
            if (area.Area.cx <= 0 || area.Area.cy <= 0) return false;
            w = std::min<UINT32>((UINT32)area.Area.cx, decodedWidth - left);
            h = std::min<UINT32>((UINT32)area.Area.cy, decodedHeight - top);
        }
        if (w != (UINT32)width || h != (UINT32)height) return false;
        // The video processor's buffer may be a 2-D one, which knows its pitch, or a plain one,
        // whose rows are as the media type's stride says: negative when they run bottom up.
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMF2DBuffer> twoD;
        BYTE *scan0 = nullptr;
        LONG pitch = 0;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return false;
        if (SUCCEEDED(buffer.As(&twoD))) {
            if (FAILED(twoD->Lock2D(&scan0, &pitch))) return false;
        } else {
            UINT32 stride = 0;
            pitch = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? (LONG)(INT32)stride : (LONG)(decodedWidth * 4);
            BYTE *base = nullptr;
            DWORD length = 0;
            if (FAILED(buffer->Lock(&base, nullptr, &length))) return false;
            const size_t span = (size_t)std::abs(pitch);
            if (span < (size_t)decodedWidth * 4 || length < span * decodedHeight) {
                buffer->Unlock();
                return false;
            }
            scan0 = pitch < 0 ? base + span * (decodedHeight - 1) : base;
        }
        out->width = w;
        out->height = h;
        out->bgra.resize((size_t)w * h * 4);
        for (UINT32 y = 0; y < h; ++y)
            memcpy(&out->bgra[(size_t)y * w * 4], scan0 + (ptrdiff_t)(top + y) * pitch + (size_t)left * 4, (size_t)w * 4);
        if (twoD) twoD->Unlock2D();
        else buffer->Unlock();
        for (size_t i = 3; i < out->bgra.size(); i += 4) out->bgra[i] = 0xFF;
        return true;
    }
    return false;
}
}
Result SceneWallpaper(package::Reader &reader, const std::wstring &dir, const std::wstring &name,
                      const std::atomic<bool> &cancel, const Progress &progress) {
    namespace sg = scenegraph;
    sg::Files files; sg::Document d; std::wstring why;
    const auto *xml = reader.Find("scene.xml");
    sg::File manifest{L"scene.xml", {}};
    if (!xml) return Error(animelogon::i18n::Tr("scene_import.no_xml"));
    bool newer = false;
    if (!reader.Read(*xml, sg::kMaxTextBytes, &manifest.bytes, &why) ||
        !sg::Parse(std::string_view((const char *)manifest.bytes.data(), manifest.bytes.size()), sg::Mode::Package, &d, &why, &newer)) {
        ALOG(L"import: scene.xml %s", why.c_str());
        Result r; r.error = newer ? animelogon::i18n::Tr("scene_import.newer") : WithDetail(animelogon::i18n::Tr("scene_import.scene_xml"), why);
        return r;
    }
    if (std::wstring id; !sg::IdsAreFileNames(d, &id)) {
        ALOG(L"import: the asset id %s is a device's name", id.c_str());
        return Error(animelogon::i18n::Tr("scene_import.device_name", {{L"name", id}}));
    }
    files.push_back(std::move(manifest));
    // Every file the scene names, once: one picture may serve as two assets.
    std::vector<std::wstring> names;
    for (const auto &[file, stored] : sg::StoredNames(d))
        if (std::find(names.begin(), names.end(), file) == names.end()) names.push_back(file);
    for (const auto &entry : reader.Entries())
        if (entry.name != "scene.xml" && entry.name != "preview.png" &&
            std::find(names.begin(),names.end(),FromUtf8(entry.name)) == names.end()) return Error(animelogon::i18n::Tr("scene_import.unused", {{L"name", FromUtf8(entry.name)}}));
    const sg::Asset *video = nullptr;
    for (const auto &a : d.assets) if (a.kind == sg::AssetKind::Video) video = &a;
    // A file only sounds use never goes to the renderer: each sound is decoded here instead.
    std::set<std::wstring> soundFiles;
    for (const auto &a : d.assets) if (a.kind == sg::AssetKind::Sound) soundFiles.insert(a.files.front());
    WallpaperInfo info; info.kind = WallpaperKind::Scene; info.name = name.empty() ? d.name : name;
    info.sourceName = d.name; SYSTEMTIME st{}; GetLocalTime(&st);
    info.importedAt = Format(L"%04u-%02u-%02uT%02u:%02u:%02u", st.wYear,st.wMonth,st.wDay,st.wHour,st.wMinute,st.wSecond);
    info.width = 1920; info.height = 1080;
    if (!paths::CreateDirectories(dir)) return Error(animelogon::i18n::Tr("error.temp_dir"));
    size_t total = files.front().bytes.size();
    for (const auto &file : names) {
        const auto *entry = reader.Find(ToUtf8(file));
        if (!entry) return Error(animelogon::i18n::Tr("scene_import.missing", {{L"name", file}}));
        if (soundFiles.count(file)) continue;
        if (video && file == video->files.front()) {
            const std::wstring scratch = dir + L"-source", source = scratch + L"\\" + file.substr(file.find_last_of(L'/') + 1);
            if (!paths::CreateDirectories(scratch) || !reader.Extract(*entry, source, &why)) {
                secure::RemoveTree(scratch); return Error(animelogon::i18n::Tr("error.temp_file"));
            }
            transcode::Source from; from.path = source;
            WallpaperInfo played;
            const Result staged = StageVideo(from, dir, info.name, cancel, progress, &played); secure::RemoveTree(scratch);
            if (cancel) return Error(animelogon::i18n::Tr("error.cancelled"));
            if (!staged.ok) { Result r; r.error = animelogon::i18n::Tr("scene_import.video", {{L"name", file}, {L"why", staged.error}}); return r; }
            info.sceneVideo = true; info.hasAudio = played.hasAudio;
            info.frameRateNum = played.frameRateNum; info.frameRateDen = played.frameRateDen; info.durationMs = played.durationMs;
            DeleteFileW((dir+L"\\wallpaper.ini").c_str());
            image::Picture poster;
            if (!FirstFrame(dir+L"\\video.mp4", played.width, played.height, &poster)) return Error(animelogon::i18n::Tr("scene_import.first_frame"));
            // scene.exe turns the first frame into a texture; the video itself never goes in.
            files.push_back({L"poster.bmp", bitmap::Build(poster.width,poster.height,poster.bgra.data(),poster.bgra.size())});
        } else {
            sg::File f{file, {}};
            const size_t limit = entry->extension == "hlsl" ? sg::kMaxShaderBytes : entry->extension == "json" ? sg::kMaxLottieBytes :
                entry->extension == "rig" ? rig::kMaxBytes : entry->extension == "tex" ? sg::kMaxTextureBytes : sg::kMaxPictureBytes;
            if (!reader.Read(*entry,limit,&f.bytes,&why) || (total += f.bytes.size()) > sg::kMaxBundleBytes)
                return Error(animelogon::i18n::Tr("scene_import.too_large"));
            files.push_back(std::move(f));
        }
    }
    // Each sound as the library keeps it: 48 kHz stereo PCM, at most kMaxSoundSeconds long.
    for (const auto &a : d.assets) {
        if (a.kind != sg::AssetKind::Sound || cancel) continue;
        const std::wstring &file = a.files.front();
        const std::wstring scratch = dir + L"-sound", source = scratch + L"\\" + file.substr(file.find_last_of(L'/') + 1);
        std::vector<uint8_t> pcm;
        transcode::SoundResult decoded = transcode::SoundResult::Unreadable;
        if (paths::CreateDirectories(scratch) && reader.Extract(*reader.Find(ToUtf8(file)), source, &why))
            decoded = transcode::DecodeSound(source, sg::kMaxSoundSeconds, &pcm);
        secure::RemoveTree(scratch);
        if (decoded == transcode::SoundResult::TooLong)
            return Error(animelogon::i18n::Tr("scene_import.sound_long", {{L"name", file}, {L"seconds", Format(L"%g", sg::kMaxSoundSeconds)}}));
        const std::vector<uint8_t> wav = decoded == transcode::SoundResult::Ok ? CanonicalWav(pcm.data(), pcm.size()) : std::vector<uint8_t>();
        if (wav.empty()) return Error(animelogon::i18n::Tr("scene_import.sound", {{L"name", file}}));
        std::wstring out = dir + L"\\" + sg::SoundName(a); std::replace(out.begin(), out.end(), L'/', L'\\');
        if (!paths::CreateDirectories(out.substr(0, out.find_last_of(L'\\'))) || !Write(out, wav)) return Error(animelogon::i18n::Tr("error.temp_file"));
        ALOG(L"import: sound %s is %.2f s", a.id.c_str(), pcm.size() / 192000.0);
    }
    if (cancel) return Error(animelogon::i18n::Tr("error.cancelled"));
    ComPtr<ID3D11Device> device; scene::Host renderer;
    const auto [trialWidth,trialHeight] = TrialSize();
    // The still picture, the thumbnail and the sign-in background are the scene at the moment its
    // author chose, with every setting at its default. The still is the whole stage, which themes lay on
    // the display by their fit and focal point as they do a picture, at the size that covers this PC's
    // display, up to 1920 x 1080 of it.
    const double posterScale = std::min({1.0,1920.0/trialWidth,1080.0/trialHeight});
    const double cover = std::max(trialWidth*posterScale/d.width,trialHeight*posterScale/d.height);
    const double stillScale = std::min({cover,3840.0/std::max(d.width,d.height),2160.0/std::min(d.width,d.height)});
    info.width = std::max(1,(int)std::lround(d.width*stillScale));
    info.height = std::max(1,(int)std::lround(d.height*stillScale));
    scene::Options options; options.importing = true; options.initial.data = scenegraph::StillInputs(d);
    if (!scene::Device(&device, &why) || !renderer.Start(device.Get(), files, trialWidth, trialHeight, options, &why)) return NotDrawn(why);
    sg::Files().swap(files);
    // Making the textures takes as long as there is much to make them of: up to a gigabyte, on any graphics card.
    const int seconds = 60 + (int)(total >> 22);
    const ULONGLONG deadline = GetTickCount64()+seconds*1000ull;
    while (!renderer.Ready() && GetTickCount64()<deadline && !cancel) {
        renderer.Poll(); if (renderer.Failed(&why)) return NotDrawn(why); Sleep(5);
    }
    if (cancel) return Error(animelogon::i18n::Tr("error.cancelled"));
    if (!renderer.Ready()) return Error(animelogon::i18n::Tr("scene_import.timeout", {{L"seconds", std::to_wstring(seconds)}}));
    sg::Files library;
    if (!renderer.Normalized(&library,&why)) return NotDrawn(why);
    scene::Tier tier;
    const float milliseconds = renderer.Milliseconds();
    if (!renderer.Profile(&tier) || !std::isfinite(milliseconds) || milliseconds < 0 || milliseconds > 10000) return Error(animelogon::i18n::Tr("scene_import.tier"));
    info.sceneTrialWidth = trialWidth; info.sceneTrialHeight = trialHeight;
    info.sceneFps = tier.fps; info.sceneScale = (int)std::lround(tier.scale*100);
    info.sceneP95Us = (int)std::lround(milliseconds*1000);
    std::vector<uint8_t> still;
    if (trialWidth == info.width && trialHeight == info.height) still = renderer.Bitmap(&why);
    else {
        renderer.Stop();
        scene::Options poster; poster.tier = {true,0,1}; poster.quality = RenderQuality::Highest; poster.initial.data = scenegraph::StillInputs(d);
        if (!renderer.Start(device.Get(),library,info.width,info.height,poster,&why)) return NotDrawn(why);
        const ULONGLONG until = GetTickCount64()+30000;
        while (!renderer.Ready() && GetTickCount64()<until && !cancel) {
            renderer.Poll(); if (renderer.Failed(&why)) return NotDrawn(why); Sleep(5);
        }
        if (cancel) return Error(animelogon::i18n::Tr("error.cancelled"));
        if (!renderer.Ready()) return Error(animelogon::i18n::Tr("scene_import.still_timeout"));
        still = renderer.Bitmap(&why);
    }
    if (still.empty()) return Error(animelogon::i18n::Tr("scene_import.still"));
    // Copy and recheck the child's envelope before making paths from it: the names are the ones
    // the stored scene derives from its asset ids, every texture's header matches its length, and the
    // rigs are whole and have the bones the scene names.
    const auto *sceneXml = sg::Find(library,L"scene.xml"); sg::Document checked;
    if (!sceneXml || !sg::Parse(std::string_view((const char *)sceneXml->bytes.data(),sceneXml->bytes.size()),sg::Mode::Stored,&checked,&why) || !sg::IdsAreFileNames(checked))
        return Error(animelogon::i18n::Tr("scene_import.invalid"));
    auto expected = sg::LibraryFiles(checked);
    expected.erase(std::remove_if(expected.begin(),expected.end(),[](const std::wstring &n) { return n == L"video.mp4" || sg::IsSoundFile(n); }),expected.end());
    expected.push_back(L"scene.xml");
    if (library.size() != expected.size() || (video != nullptr) != info.sceneVideo) return Error(animelogon::i18n::Tr("scene_import.unexpected"));
    if (!sg::ReadRigs(checked,[&](const std::wstring &file,std::vector<uint8_t> *bytes) {
            const auto *f = sg::Find(library,file);
            if (f) *bytes = f->bytes;
            return f != nullptr;
        },nullptr,&why)) return Error(animelogon::i18n::Tr("scene_import.unexpected"));
    for (const auto &f : library) {
        if (std::find(expected.begin(),expected.end(),f.name) == expected.end()) return Error(animelogon::i18n::Tr("scene_import.unexpected"));
        const bool tex = f.name.size() > 4 && f.name.compare(f.name.size()-4,4,L".tex") == 0;
        const bool dxbc = f.name.size() > 5 && f.name.compare(f.name.size()-5,5,L".dxbc") == 0;
        if ((tex && !texture::Read(f.bytes.data(),f.bytes.size(),nullptr,nullptr,&why)) ||
            (dxbc && (f.bytes.size() < 4 || memcmp(f.bytes.data(),"DXBC",4))))
            return Error(animelogon::i18n::Tr("scene_import.unexpected"));
        std::wstring path = dir+L"\\"+f.name; std::replace(path.begin(),path.end(),L'/',L'\\');
        if (!paths::CreateDirectories(path.substr(0,path.find_last_of(L'\\'))) || !Write(path,f.bytes)) return Error(animelogon::i18n::Tr("error.temp_file"));
    }
    if (!Write(dir+L"\\still.bmp",still) || !Text(dir+L"\\wallpaper.ini",ToUtf8(SerializeWallpaperInfo(info)))) return Error(animelogon::i18n::Tr("scene_import.save_still"));
    ALOG(L"import: scene trial p95 %.2f ms at %dx%d, %d fps, %.2f scale, %llu MB of textures", milliseconds,trialWidth,trialHeight,tier.fps,tier.scale,
         (unsigned long long)(renderer.TextureBytes() >> 20));
    Result r; r.ok = true; r.name = info.name; if (progress) progress(1); return r;
}
Result SceneFromPackage(const package::Reader &reader, const package::Entry &entry, const std::wstring &dir, const std::wstring &name,
                        const std::atomic<bool> &cancel, const Progress &progress) {
    // Its archive is taken out of the package and removed again: the staging holds only what is committed.
    const std::wstring archive = dir + L"\\wallpaper.alscene"; std::wstring why;
    Result r;
    {
        package::Reader scene;
        if (reader.Extract(entry,archive,&why) && scene.Open(archive,&why)) r = SceneWallpaper(scene,dir+L"\\wallpaper",name,cancel,progress);
        else r = NotOpened(scene, L"wallpaper.alscene", why, "package.error.scene");
    }
    DeleteFileW(archive.c_str());
    return r;
}
Result Scene(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel, const Progress &progress) {
    if (!kTakesScenes) {
        Result r; r.error = animelogon::i18n::Tr("scene_import.unsupported"); return r;
    }
    return SceneForAuthors(source,dir,cancel,progress);
}
Result SceneForAuthors(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel, const Progress &progress) {
    package::Reader reader; std::wstring why;
    if (!reader.Open(source,&why)) return NotOpened(reader, source, why, "scene_import.invalid_file");
    const auto r = SceneWallpaper(reader,dir+L"\\wallpaper",L"",cancel,progress);
    if (!r.ok) return r;
    theme::Theme t; t.name = r.name.substr(0,40); t.wallpaper = L"wallpaper.alscene";
    t.components.push_back({kClockComponent,kClockComponent,true,{}});
    if (!Text(dir+L"\\theme.xml",theme::Normalize(t))) return Error(animelogon::i18n::Tr("scene_import.save_theme"));
    return r;
}
}
