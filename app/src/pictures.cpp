#include "pictures.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

#include "animelogon/aperture.h"
#include "animelogon/blur.h"
#include "animelogon/background.h"
#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/layers.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/placement.h"
#include "animelogon/resolve.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenepieces.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"

#include "library.h"
#include "scenestill.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace app {

namespace {

constexpr UINT kStillWidth = 1920;
// How many wallpapers in parts are kept, up to 40 MB each.
constexpr size_t kKeptParts = 6;
// The library's cards, no larger than this, are drawn from the parts made about as small, a megabyte or two each: as many
// are kept as a library has themes, so that the cards drawn again at each minute do not have their scenes drawn again.
constexpr UINT kCardWidth = 640, kCardHeight = 360;
constexpr size_t kKeptCards = 48;
// A scene that could not be drawn in parts, its graphics card reset perhaps, is tried again so long after, so often.
constexpr ULONGLONG kTryPartsAgainMs = 60000;
constexpr int kTryParts = 3;

// The size a scene placing something by the display (scenegraph::PlacesByScreen) is drawn at here for a picture
// `width` x `height`: that shape, with as many pixels as a 16:9 still kStillWidth wide. Shapes a little apart are
// one, so that a window resized a step does not have it drawn again.
// What a wall's displays add to the name a picture of it is kept by (WallAreas).
std::wstring WallKey(const std::vector<scenegraph::Area> &wall) {
    std::wstring key;
    for (const scenegraph::Area &a : wall) key += Format(L" %.4f,%.4f,%.4f,%.4f", a.left, a.top, a.right, a.bottom);
    return key;
}

void ScreenStillSize(UINT width, UINT height, UINT *w, UINT *h) {
    const double shape = std::exp(std::round(std::log((double)width / std::max(1u, height)) * 500) / 500);
    const double area = (double)kStillWidth * kStillWidth * 9 / 16;
    *h = (UINT)std::max(1L, std::lround(std::sqrt(area / shape)));
    *w = (UINT)std::max(1L, std::lround(*h * shape));
}

// Windows N has no Media Foundation without the Media Feature Pack, and mfplat is delay-loaded,
// so it is looked for before anything calls into it.
bool MediaFoundation() {
    static const bool ready = [] {
        HMODULE m = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) return false;
        FreeLibrary(m);
        return SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    }();
    return ready;
}

bool Scale(const Picture &source, UINT width, UINT height, Picture *out) {
    if (!source.width || !source.height || !width || !height) return false;
    if (source.width == width && source.height == height) {
        *out = source;
        return true;
    }
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateBitmapFromMemory(source.width, source.height, GUID_WICPixelFormat32bppBGRA, source.width * 4,
                                           (UINT)source.bgra.size(), const_cast<BYTE *>(source.bgra.data()), &bitmap)) ||
        FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(bitmap.Get(), width, height, WICBitmapInterpolationModeHighQualityCubic)))
        return false;
    out->width = width;
    out->height = height;
    out->bgra.resize((size_t)width * height * 4);
    return SUCCEEDED(scaler->CopyPixels(nullptr, width * 4, (UINT)out->bgra.size(), out->bgra.data()));
}

Picture Black(UINT width, UINT height) {
    Picture p;
    p.width = width;
    p.height = height;
    p.bgra.assign((size_t)width * height * 4, 0);
    for (size_t i = 3; i < p.bgra.size(); i += 4) p.bgra[i] = 0xFF;
    return p;
}

Picture Clear(UINT width, UINT height) {
    Picture p;
    p.width = width;
    p.height = height;
    p.bgra.assign((size_t)width * height * 4, 0);
    return p;
}

// The part of `picture` inside `r`, and that part written back.
Picture Crop(const Picture &picture, const RECT &r) {
    Picture p;
    p.width = (UINT)(r.right - r.left);
    p.height = (UINT)(r.bottom - r.top);
    p.bgra.resize((size_t)p.width * p.height * 4);
    for (UINT y = 0; y < p.height; ++y)
        memcpy(&p.bgra[(size_t)y * p.width * 4], &picture.bgra[(((size_t)r.top + y) * picture.width + r.left) * 4],
               (size_t)p.width * 4);
    return p;
}

void Paste(Picture *picture, const Picture &part, const RECT &r) {
    for (UINT y = 0; y < part.height; ++y)
        memcpy(&picture->bgra[(((size_t)r.top + y) * picture->width + r.left) * 4], &part.bgra[(size_t)y * part.width * 4],
               (size_t)part.width * 4);
}

Picture Gradient(UINT width, UINT height) {
    Picture p;
    p.width = width;
    p.height = height;
    p.bgra = background::Pixels((int)width, (int)height);
    return p;
}

// Where a picture `pictureW` x `pictureH` lies on a display of that size, as the logon screen places a
// wallpaper: fill covers the display and crops around `focus`, fit shows all of it with bars, stretch
// ignores its shape (placement.h). Whole pixels: around the middle, the half pixel left over goes as it
// always did, cut towards the middle.
struct Spot {
    int x = 0, y = 0;
    UINT w = 0, h = 0;
};
Spot SpotOf(UINT pictureW, UINT pictureH, Scaling fit, Focus focus, UINT width, UINT height) {
    const double sx = (double)width / pictureW, sy = (double)height / pictureH;
    Spot spot{0, 0, width, height};
    if (fit != Scaling::Stretch) {
        const double s = fit == Scaling::Fill ? std::max(sx, sy) : std::min(sx, sy);
        spot.w = std::max<UINT>(1, (UINT)std::lround(pictureW * s));
        spot.h = std::max<UINT>(1, (UINT)std::lround(pictureH * s));
    }
    const bool fill = fit == Scaling::Fill;
    spot.x = (int)placement::Offset<double>(width, spot.w, fill ? focus.x : 0.5);
    spot.y = (int)placement::Offset<double>(height, spot.h, fill ? focus.y : 0.5);
    return spot;
}

// `still` over a black display of that size, placed so.
bool Place(const Picture &still, Scaling fit, Focus focus, UINT width, UINT height, Picture *out) {
    const auto [ox, oy, w, h] = SpotOf(still.width, still.height, fit, focus, width, height);
    Picture scaled;
    if (!Scale(still, w, h, &scaled)) return false;
    *out = Black(width, height);
    const int x0 = std::max(0, ox), x1 = std::min((int)width, ox + (int)w);
    for (int y = std::max(0, oy); y < std::min((int)height, oy + (int)h); ++y) {
        if (x1 <= x0) break;
        memcpy(&out->bgra[((size_t)y * width + x0) * 4], &scaled.bgra[((size_t)(y - oy) * w + (x0 - ox)) * 4],
               (size_t)(x1 - x0) * 4);
    }
    for (size_t i = 3; i < out->bgra.size(); i += 4) out->bgra[i] = 0xFF;
    return true;
}

// The first frame of a wallpaper video, through Media Foundation's own colour conversion.
bool FirstFrame(const std::wstring &path, Picture *out) {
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
        UINT32 width = 0, height = 0;
        if (FAILED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type)) ||
            FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height)) || !width || !height)
            return false;
        // The picture may be smaller than the decoded frame, which is padded to whole macroblocks.
        MFVideoArea area{};
        if (FAILED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof(area), nullptr))) area = {};
        const auto [left, top, w, h] = ApertureIn(width, height, area.OffsetX.value, area.OffsetY.value, area.Area.cx, area.Area.cy);
        // The video processor's buffer may be a 2-D one, which knows its pitch, or a plain one,
        // whose rows are as the media type's stride says: negative when they run bottom up.
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMF2DBuffer2> twoD;
        BYTE *scan0 = nullptr;
        LONG pitch = 0;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return false;
        if (SUCCEEDED(buffer.As(&twoD))) {
            BYTE *start = nullptr;
            DWORD length = 0;
            if (FAILED(twoD->Lock2DSize(MF2DBuffer_LockFlags_Read, &scan0, &pitch, &start, &length))) return false;
            // The first row and the last are in the buffer, and so is all between them.
            const ptrdiff_t first = scan0 - start, last = first + (ptrdiff_t)pitch * ((ptrdiff_t)height - 1), row = (ptrdiff_t)width * 4;
            if (std::abs((ptrdiff_t)pitch) < row || std::min(first, last) < 0 || std::max(first, last) + row > (ptrdiff_t)length) {
                twoD->Unlock2D();
                return false;
            }
        } else {
            UINT32 stride = 0;
            pitch = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? (LONG)(INT32)stride : (LONG)(width * 4);
            BYTE *base = nullptr;
            DWORD length = 0;
            if (FAILED(buffer->Lock(&base, nullptr, &length))) return false;
            const size_t span = (size_t)std::abs(pitch);
            if (span < (size_t)width * 4 || length < span * height) {
                buffer->Unlock();
                return false;
            }
            scan0 = pitch < 0 ? base + span * (height - 1) : base;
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

// Where a wallpaper's still comes from: its own picture -- a plugin's is the still it was installed
// with (plugin.h) -- or its video's first frame.
struct StillSource {
    std::wstring id;
    bool video = false;
    std::wstring path;
};

bool SourceOf(const Library &library, const std::wstring &id, StillSource *out) {
    for (const WallpaperInfo &w : library.wallpapers()) {
        if (w.id != id || w.builtIn) continue;
        out->id = id;
        out->video = !(w.kind == WallpaperKind::Image || w.kind == WallpaperKind::Scene ||
                       w.kind == WallpaperKind::Plugin || w.kind == WallpaperKind::Web);
        // An HDR video's is its still.bmp, or else its SDR copy's first frame: Media Foundation cannot read hdr.mp4.
        if (HdrVideoOf(w) != HdrTransfer::None && !w.imagePath.empty()) out->video = false;
        out->path = out->video ? SdrVideoPath(w) : w.imagePath;
        return true;
    }
    return false;
}

// The still read afresh, at no more than kStillWidth wide; empty when it cannot be read. Needs COM.
Picture ReadStill(const StillSource &s) {
    Picture still, full;
    if (!s.video) {
        LoadPicture(s.path, kStillWidth, &still);
    } else if (FirstFrame(s.path, &full)) {
        if (full.width > kStillWidth) {
            const UINT h = std::max<UINT>(1, (UINT)((uint64_t)full.height * kStillWidth / full.width));
            if (!Scale(full, kStillWidth, h, &still)) still = Picture{};
        } else {
            still = std::move(full);
        }
    }
    return still;
}

// --- a video's first frame kept between runs ---
// Decoding a first frame takes a tenth to a third of a second for a large video, and the library
// shows every theme's at once; read back from a PNG, it takes a small part of that. Only videos' are
// kept: an image is read about as fast as its kept copy would be.

// The file a video's first frame is kept in, in `dir`: "<wallpaper>-<size>-<time>.png", the video's
// size and last write in hexadecimal, so that a wallpaper written again is not shown as it was. Empty
// when nothing is kept, or the video cannot be looked at.
std::wstring KeptPath(const std::wstring &dir, const StillSource &s) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (dir.empty() || !s.video || !IsWallpaperId(s.id) || !GetFileAttributesExW(s.path.c_str(), GetFileExInfoStandard, &a))
        return L"";
    const unsigned long long size = (unsigned long long)a.nFileSizeHigh << 32 | a.nFileSizeLow;
    const unsigned long long time = (unsigned long long)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime;
    wchar_t tail[64];
    swprintf_s(tail, L"-%llx-%llx.png", size, time);
    return dir + L"\\" + s.id + tail;
}

// The wallpaper a kept file is of: the name up to its first '-'.
std::wstring KeptOf(const std::wstring &name) { return name.substr(0, name.find(L'-')); }

// Deletes, in `dir`, the files of wallpapers not in `wallpapers`; or, given `latest` instead, the
// other files of the wallpaper `latest` is of.
void DropKept(const std::wstring &dir, const std::set<std::wstring> *wallpapers, const std::wstring &latest = L"") {
    WIN32_FIND_DATAW f{};
    const std::wstring pattern = dir + L"\\" + (latest.empty() ? L"*" : KeptOf(latest.substr(dir.size() + 1)) + L"-*");
    HANDLE h = FindFirstFileW(pattern.c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::wstring path = dir + L"\\" + f.cFileName;
        const bool gone = latest.empty() ? !wallpapers->count(KeptOf(f.cFileName)) : path != latest;
        if (gone) DeleteFileW(path.c_str());
    } while (FindNextFileW(h, &f));
    FindClose(h);
}

// The first frame kept at `path`, if it was; a file that is not a still of the size kept is dropped.
bool ReadKept(const std::wstring &path, Picture *out) {
    if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    if (LoadPicture(path, 0, out) && out->width && out->width <= kStillWidth && out->height && out->height <= 4 * kStillWidth)
        return true;
    *out = Picture{};
    DeleteFileW(path.c_str());
    return false;
}

// Keeps `still` at `path`: written beside it, then put in its place, so that another window reading it
// never finds half of it; the wallpaper's other kept files go.
void Keep(const std::wstring &dir, const std::wstring &path, const Picture &still) {
    if (path.empty() || !still.width || !paths::CreateDirectories(dir)) return;
    const std::wstring part = path + L"." + std::to_wstring(GetCurrentThreadId()) + L".part";
    if (SavePicture(part, still) && MoveFileExW(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
        DropKept(dir, nullptr, path);
    else
        DeleteFileW(part.c_str());
}

}  // namespace

// Reads stills on a few threads of its own, in the order asked, for the window's thread to take. One
// asked for by the window's thread before a thread has begun it is read there rather than waited for.
class Pictures::Loader {
public:
    explicit Loader(std::wstring cache) : cache_(std::move(cache)) {
        // Media Foundation's decoders use several threads each: a few readers are enough.
        const unsigned n = std::clamp(std::thread::hardware_concurrency() / 4, 1u, 3u);
        for (unsigned i = 0; i < n; ++i) threads_.emplace_back([this] { Run(); });
    }
    // What is queued is dropped; what is being read is finished first.
    ~Loader() {
        {
            std::lock_guard<std::mutex> l(m_);
            stop_ = true;
            queue_.clear();
        }
        cv_.notify_all();
        for (std::thread &t : threads_) t.join();
    }

    // Reads `sources` from now on, in order, in place of what was queued or read before; `videos` are
    // the video wallpapers installed, whose kept files stay.
    void Queue(std::vector<StillSource> sources, std::set<std::wstring> videos) {
        {
            std::lock_guard<std::mutex> l(m_);
            ++generation_;
            read_.clear();
            queue_.clear();
            for (StillSource &s : sources) queue_.push_back({std::move(s), nullptr});
            if (!cache_.empty()) {
                videos_ = std::move(videos);
                drop_ = true;
            }
        }
        cv_.notify_all();
    }

    // The still of `s`: read already, being read (waited for), or read here now. What is read stays, shared with the
    // caller, for Peek, until other stills are queued.
    Held Take(const StillSource &s) {
        unsigned generation = 0;
        {
            std::unique_lock<std::mutex> l(m_);
            for (;;) {
                const auto read = read_.find(s.id);
                if (read != read_.end()) return read->second;
                if (!reading_.count(s.id)) break;
                cv_.wait(l);
            }
            queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const Job &j) { return !j.keep && j.source.id == s.id; }),
                         queue_.end());
            // Peek, on another thread, waits for it meanwhile.
            reading_.insert(s.id);
            generation = generation_;
        }
        const std::wstring kept = KeptPath(cache_, s);
        Picture read;
        const bool wasKept = ReadKept(kept, &read);
        if (!wasKept) read = ReadStill(s);
        const Held p = std::make_shared<const Picture>(std::move(read));
        {
            std::lock_guard<std::mutex> l(m_);
            reading_.erase(s.id);
            if (generation == generation_) read_[s.id] = p;
            // Written by a reader, rather than keep the window waiting while it is.
            if (!wasKept && !kept.empty() && p->width) queue_.push_back({s, p});
        }
        cv_.notify_all();
        return p;
    }
    // Whether Take would give the still of `id` at once, without reading it or waiting for it.
    bool Ready(const std::wstring &id) {
        std::lock_guard<std::mutex> l(m_);
        return read_.count(id) > 0;
    }
    // The still of `s` for another thread than the one that takes it: as Take gives it, waiting while it is read, or
    // read on the calling thread when no reader has begun it; but left for Take to take.
    Held Peek(const StillSource &s) {
        unsigned generation = 0;
        {
            std::unique_lock<std::mutex> l(m_);
            for (;;) {
                const auto read = read_.find(s.id);
                if (read != read_.end()) return read->second;
                if (!reading_.count(s.id)) break;
                cv_.wait(l);
            }
            queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const Job &j) { return !j.keep && j.source.id == s.id; }),
                         queue_.end());
            reading_.insert(s.id);
            generation = generation_;
        }
        const std::wstring kept = KeptPath(cache_, s);
        Picture read;
        if (!ReadKept(kept, &read)) {
            read = ReadStill(s);
            Keep(cache_, kept, read);
        }
        const Held p = std::make_shared<const Picture>(std::move(read));
        {
            std::lock_guard<std::mutex> l(m_);
            reading_.erase(s.id);
            if (generation == generation_) read_[s.id] = p;
        }
        cv_.notify_all();
        return p;
    }

private:
    struct Job {
        StillSource source;
        Held keep;  // a still read on the window's thread, only to be kept
    };

    void Run() {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::unique_lock<std::mutex> l(m_);
        for (;;) {
            cv_.wait(l, [&] { return stop_ || drop_ || !queue_.empty(); });
            if (stop_) break;
            if (drop_) {
                // The kept files of wallpapers no longer installed.
                drop_ = false;
                const std::set<std::wstring> videos = videos_;
                l.unlock();
                DropKept(cache_, &videos);
                l.lock();
                continue;
            }
            Job job = std::move(queue_.front());
            queue_.pop_front();
            if (job.keep) {
                l.unlock();
                Keep(cache_, KeptPath(cache_, job.source), *job.keep);
                l.lock();
                continue;
            }
            const unsigned generation = generation_;
            reading_.insert(job.source.id);
            l.unlock();
            const std::wstring kept = KeptPath(cache_, job.source);
            Picture p;
            if (!ReadKept(kept, &p)) {
                p = ReadStill(job.source);
                Keep(cache_, kept, p);
            }
            Held read = std::make_shared<const Picture>(std::move(p));
            l.lock();
            reading_.erase(job.source.id);
            if (generation == generation_) read_[job.source.id] = std::move(read);
            cv_.notify_all();
        }
        l.unlock();
        if (SUCCEEDED(co)) CoUninitialize();
    }

    const std::wstring cache_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    std::set<std::wstring> reading_;           // wallpapers a reader is reading now
    std::map<std::wstring, Held> read_;        // read since queued: an empty picture when unreadable
    std::set<std::wstring> videos_;            // the video wallpapers installed, whose kept files stay
    unsigned generation_ = 0;                  // what was read for an earlier Queue is not taken
    bool drop_ = false, stop_ = false;
    std::vector<std::thread> threads_;
};

class Pictures::Drawer {
public:
    struct Job {
        std::wstring key, theme, directory;
        scenegraph::Values values;
        int width = 0, height = 0;
        std::vector<std::wstring> pieces;
        scenegraph::Framing framing;  // the scene fitted to the size as a display of that shape shows it
    };

    Drawer() : thread_([this] { Run(); }) {}
    ~Drawer() {
        {
            std::lock_guard<std::mutex> l(m_);
            stop_ = true;
        }
        cv_.notify_all();
        thread_.join();
    }
    Drawer(const Drawer &) = delete;
    Drawer &operator=(const Drawer &) = delete;

    // What was drawn for `job`, once; null until then, and where it could not be. Of a theme only what is wanted last
    // is drawn, whole and in parts each.
    std::shared_ptr<const Parts> Take(const Job &job) {
        std::lock_guard<std::mutex> l(m_);
        if (const auto it = drawn_.find(job.key); it != drawn_.end()) {
            const std::shared_ptr<const Parts> parts = std::move(it->second);
            drawn_.erase(it);
            return parts;
        }
        const auto failed = failed_.find(job.key);
        if (failed != failed_.end() && (failed->second.times >= kTryParts || GetTickCount64() - failed->second.at < kTryPartsAgainMs)) return nullptr;
        if (doing_ == job.key) return nullptr;
        queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                                    [&](const Job &j) { return j.theme == job.theme && j.pieces.empty() == job.pieces.empty(); }),
                     queue_.end());
        queue_.push_back(job);
        cv_.notify_all();
        return nullptr;
    }
    std::vector<std::wstring> Themes() {
        std::lock_guard<std::mutex> l(m_);
        return std::exchange(themes_, {});
    }
    void Wait() {
        std::unique_lock<std::mutex> l(m_);
        cv_.wait(l, [&] { return queue_.empty() && doing_.empty(); });
    }

private:
    void Run() {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::unique_lock<std::mutex> l(m_);
        for (;;) {
            cv_.wait(l, [&] { return stop_ || !queue_.empty(); });
            if (stop_) break;
            const Job job = std::move(queue_.front());
            queue_.pop_front();
            doing_ = job.key;
            l.unlock();
            scenestill::Still still;
            std::wstring why;
            std::shared_ptr<Parts> parts;
            if (scenestill::Draw(job.directory, job.values, job.width, job.height, job.pieces, stop_, &still, &why, job.framing))
                parts = std::make_shared<Parts>(PartsOf(still.width, still.height, still.back, still.pieces));
            else if (!stop_) ALOG(L"pictures: the scene of %s is not drawn in parts: %s", job.theme.c_str(), why.c_str());
            l.lock();
            doing_.clear();
            if (parts && parts->back.width) {
                // Asked for again soon, or not at all.
                if (drawn_.size() >= kKeptParts) drawn_.clear();
                drawn_[job.key] = std::move(parts);
                themes_.push_back(job.theme);
                failed_.erase(job.key);
            } else {
                Failure &failure = failed_[job.key];
                failure = {failure.times + 1, GetTickCount64()};
            }
            cv_.notify_all();
        }
        l.unlock();
        if (SUCCEEDED(co)) CoUninitialize();
    }

    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    std::wstring doing_;
    std::map<std::wstring, std::shared_ptr<const Parts>> drawn_;
    struct Failure {
        int times = 0;
        ULONGLONG at = 0;
    };
    std::map<std::wstring, Failure> failed_;
    std::vector<std::wstring> themes_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

// Each renderer is used by one thread at a time and kept for the next picture, so that its graphics device and what it
// read are made once. Not one for each thread, kept by the thread: that would go as the thread ends, and letting go
// of a graphics device there can wait forever for the driver's own threads.
struct Pictures::Renderers {
    struct One {
        SkinPreview preview;
        unsigned fonts = 0;  // `fonts` as it was when it last looked the library's fonts up
    };
    std::mutex m;
    std::vector<std::unique_ptr<One>> idle;
    std::atomic<unsigned> fonts{0};  // how often the library's fonts have been looked up again (ForgetFonts)

    std::unique_ptr<One> Take() {
        std::unique_ptr<One> one;
        {
            std::lock_guard<std::mutex> l(m);
            if (!idle.empty()) {
                one = std::move(idle.back());
                idle.pop_back();
            }
        }
        if (!one) {
            one = std::make_unique<One>();
            one->fonts = fonts.load();
        } else if (const unsigned now = fonts.load(); now != one->fonts) {
            one->preview.ForgetFonts();
            one->fonts = now;
        }
        return one;
    }
    void Give(std::unique_ptr<One> one) {
        std::lock_guard<std::mutex> l(m);
        idle.push_back(std::move(one));
    }
};

Pictures::Pictures(const Library &library) : library_(library), renderers_(std::make_shared<Renderers>()) {}

Pictures::~Pictures() = default;

void Pictures::Preload(const std::wstring &first, const std::wstring &cache) {
    preloadFirst_ = first;
    if (!loader_) loader_ = std::make_unique<Loader>(cache);
    QueueStills(first);
}

void Pictures::QueueStills(const std::wstring &first) {
    std::vector<std::wstring> ids;
    auto add = [&](const std::wstring &theme) {
        const std::wstring ref = library_.Edited(theme).wallpaper;
        if (std::find(ids.begin(), ids.end(), ref) == ids.end()) ids.push_back(ref);
    };
    if (library_.Entry(first)) add(first);
    for (const ThemeEntry &e : library_.themes()) add(e.id);
    std::vector<StillSource> sources;
    for (const std::wstring &id : ids) {
        StillSource s;
        if (SourceOf(library_, id, &s)) sources.push_back(std::move(s));
    }
    std::set<std::wstring> videos;
    for (const WallpaperInfo &w : library_.wallpapers())
        if (w.kind == WallpaperKind::Video && (HdrVideoOf(w) == HdrTransfer::None || w.imagePath.empty())) videos.insert(w.id);
    loader_->Queue(std::move(sources), std::move(videos));
}

void Pictures::Forget() {
    stills_.clear();
    shapes_.clear();
    placed_.clear();
    parts_.clear();
    cards_.clear();
    placedParts_ = {};
    ForgetFonts();
    if (loader_) QueueStills(preloadFirst_);
}

void Pictures::Warm(const theme::Theme &theme) {
    Picture p;
    Theme(theme, 320, 180, Draw::ComponentsOnly, &p);
}

Pictures::Held Pictures::Still(const std::wstring &id) {
    const auto cached = stills_.find(id);
    if (cached != stills_.end()) return cached->second->width ? cached->second : nullptr;
    StillSource source;
    Held read;
    if (SourceOf(library_, id, &source)) read = loader_ ? loader_->Take(source) : std::make_shared<const Picture>(ReadStill(source));
    const Held &still = stills_[id] = read ? std::move(read) : std::make_shared<const Picture>();
    return still->width ? still : nullptr;
}

Pictures::Held Pictures::OwnStill(const std::wstring &themeId, const std::wstring &ref) {
    const skin::Values &given = library_.settings().OverridesFor(themeId).wallpaperValues;
    if (!IsWallpaperId(ref) || library_.Edited(themeId).wallpaper != ref) return nullptr;
    std::wstring path;
    plugin::Manifest m;
    WallpaperInfo info;
    const std::optional<std::wstring> &chosen = library_.settings().OverridesFor(themeId).still;
    files::File file;
    bool web = false;
    for (const WallpaperInfo &w : library_.wallpapers())
        if (w.id == ref) web = w.kind == WallpaperKind::Web;
    if (chosen && web && files::LoadMedia(*chosen, &file) && file.kind == files::Kind::Image && file.format == L"bmp") {
        // A web wallpaper's still the person chose from the preview (theme.<id>.still).
        path = file.path;
    } else if (library_.LoadPlugin(themeId, &m, &info)) {
        // A plugin's: the room its program has queued for the theme's next screen, drawn with the
        // theme's values, which the lock screen draws while somebody is at the desktop
        // (overlay/src/pluginstills.h) and names as below. Until it has, the plugin's own still.
        plugin::Room room;
        plugin::ReadRoom(ref, themeId, &room);
        path = PluginStillPath(themeId, ref, info.pluginVersion, room.revision, given);
    } else {
        scenegraph::Document scene;
        if (given.empty() || !library_.LoadScene(themeId, &scene)) return nullptr;
        // Named as the lock screen names it, from the same values (resolve.cpp).
        path = SceneStillPath(themeId, ref, scenegraph::Changed(scene, given));
    }
    if (path.empty()) return nullptr;
    const auto cached = stills_.find(path);
    if (cached != stills_.end()) return cached->second;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        awaited_.emplace(path, std::make_pair(themeId, GetTickCount64()));
        return nullptr;
    }
    Picture still;
    if (!LoadPicture(path, kStillWidth, &still) || !still.width) return nullptr;
    return stills_[path] = std::make_shared<const Picture>(std::move(still));
}

std::vector<std::wstring> Pictures::Drawn() {
    // The lock screen draws a still within seconds of the values changing while somebody is at the
    // desktop; one that has not come by then is not coming (a lock screen that cannot draw it).
    constexpr ULONGLONG kGiveUpMs = 120000;
    std::vector<std::wstring> themes;
    if (drawer_)
        for (const std::wstring &theme : drawer_->Themes())
            if (std::find(themes.begin(), themes.end(), theme) == themes.end()) themes.push_back(theme);
    const ULONGLONG now = GetTickCount64();
    for (auto it = awaited_.begin(); it != awaited_.end();) {
        if (GetFileAttributesW(it->first.c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (std::find(themes.begin(), themes.end(), it->second.first) == themes.end()) themes.push_back(it->second.first);
            it = awaited_.erase(it);
        } else if (now - it->second.second > kGiveUpMs) {
            it = awaited_.erase(it);
        } else {
            ++it;
        }
    }
    return themes;
}

bool Pictures::Wallpaper(const std::wstring &ref, Scaling fit, UINT width, UINT height, Picture *out,
                         const std::wstring &themeId, Focus focus, const std::vector<Screen> &screens) {
    if (!width || !height) return false;
    if (ref == kNoWallpaper) {
        *out = Black(width, height);
        return true;
    }
    // The built-in wallpaper, and what the logon screen shows in place of one it cannot read.
    const Held still = WallpaperStill(ref, fit, width, height, themeId, focus, screens);
    if (!still || !Place(*still, fit, focus, width, height, out)) *out = Gradient(width, height);
    return true;
}

Pictures::Held Pictures::WallpaperStill(const std::wstring &ref, Scaling fit, UINT width, UINT height, const std::wstring &themeId,
                                        Focus focus, const std::vector<Screen> &screens, Later *later) {
    if (ref == kDefaultWallpaper) return nullptr;
    Held still = ScreenStill(themeId, ref, fit, focus, width, height, screens);
    if (!still && !themeId.empty()) still = OwnStill(themeId, ref);
    if (!still) still = StillOrLater(ref, later);
    return still;
}

Pictures::Held Pictures::StillOrLater(const std::wstring &id, Later *later) {
    StillSource source;
    if (!later || !loader_ || stills_.count(id) || !SourceOf(library_, id, &source) || loader_->Ready(source.id)) return Still(id);
    // Pictures drawn aside end before the loader goes (ThemeAside).
    *later = [loader = loader_.get(), source] {
        Held still = loader->Peek(source);
        return still && still->width ? still : nullptr;
    };
    return nullptr;
}

std::function<bool(Picture *)> Pictures::WallpaperAside(const theme::Theme &theme, UINT width, UINT height, const std::vector<Screen> &screens,
                                                        const std::wstring &themeId) {
    if (!width || !height || given_.second) return nullptr;
    const bool none = theme.wallpaper == kNoWallpaper;
    // Shared: what is kept here may be read again or dropped meanwhile, but never changes.
    const Held still = none ? nullptr : WallpaperStill(theme.wallpaper, theme.fit, width, height, themeId, theme.focus, screens);
    return [none, still, fit = theme.fit, focus = theme.focus, brightness = theme.brightness, blur = theme.blur, screens, width,
            height](Picture *out) {
        if (none) *out = Black(width, height);
        else if (!still || !Place(*still, fit, focus, width, height, out)) *out = Gradient(width, height);
        // At the theme's brightness and blur, as Theme draws it.
        animelogon::ApplyBrightness(out->bgra.data(), out->bgra.size() / 4, 4, brightness);
        BlurWallpaper(out->bgra.data(), width, height, blur, screens);
        return true;
    };
}

void Pictures::Wait() {
    if (drawer_) drawer_->Wait();
}

std::shared_ptr<const Parts> Pictures::PartsFor(const theme::Theme &theme, const std::wstring &themeId, const Division &division,
                                              UINT shownWidth, UINT shownHeight, const std::vector<Screen> &screens) {
    std::wstring key = theme.wallpaper;
    using Kept = std::vector<std::pair<std::wstring, std::shared_ptr<const Parts>>>;
    const auto find = [&](Kept &all) -> std::shared_ptr<const Parts> {
        const auto it = std::find_if(all.begin(), all.end(), [&](const auto &p) { return p.first == key; });
        if (it == all.end()) return nullptr;
        std::rotate(all.begin(), it, it + 1);
        return all.front().second;
    };
    const auto add = [&](Kept &all, size_t most, std::shared_ptr<const Parts> parts) {
        if (all.size() >= most) all.pop_back();
        all.insert(all.begin(), {key, parts});
        return parts;
    };
    const bool card = (division.scene || division.plugin) && shownWidth && shownWidth <= kCardWidth && shownHeight && shownHeight <= kCardHeight;
    // The parts as small as a card needs them, however it fits them to itself.
    const auto forCard = [&](std::shared_ptr<const Parts> parts) {
        const double by = std::max((double)kCardWidth / parts->back.width, (double)kCardHeight / parts->back.height);
        auto less = std::make_shared<Parts>();
        if (by < 1 && ScaleParts(*parts, (UINT)std::lround(parts->back.width * by), (UINT)std::lround(parts->back.height * by), less.get())) parts = std::move(less);
        return add(cards_, kKeptCards, std::move(parts));
    };
    const auto kept = [&]() -> std::shared_ptr<const Parts> {
        if (card)
            if (auto parts = find(cards_)) return parts;
        auto parts = find(parts_);
        return card && parts ? forCard(std::move(parts)) : parts;
    };
    const auto keep = [&](std::shared_ptr<const Parts> parts) {
        // A card leaves the large ones to what is shown large.
        return card ? forCard(std::move(parts)) : add(parts_, kKeptParts, std::move(parts));
    };
    if (division.plugin) {
        // The still its engine drew for the theme's next screen, with how far its layers cover it beside that
        // (overlay/src/pluginstills.h). The one it came with has no such thing.
        const Held still = OwnStill(themeId, theme.wallpaper);
        WallpaperInfo info;
        plugin::Manifest m;
        if (!still || !library_.LoadPlugin(themeId, &m, &info)) return nullptr;
        plugin::Room room;
        plugin::ReadRoom(theme.wallpaper, themeId, &room);
        const std::wstring path =
            PluginStillPath(themeId, theme.wallpaper, info.pluginVersion, room.revision, library_.settings().OverridesFor(themeId).wallpaperValues);
        key += L"|" + path;
        for (const Division::Cut &c : division.cuts) key += L" " + c.layer;
        if (auto parts = kept()) return parts;
        Parts whole;
        for (const std::wstring &cover : PluginStillCovers(path, m.layers.size())) {
            std::vector<uint8_t> bytes;
            int wide = 0, high = 0;
            if (!secure::ReadFileBytes(cover, &bytes, 256ull * 1024 * 1024) ||
                !bitmap::ReadSize(bytes.data(), std::min(bytes.size(), bitmap::kHeaderBytes), bytes.size(), &wide, &high))
                return nullptr;
            whole.covers.push_back({(UINT)wide, (UINT)high, std::vector<uint8_t>(bytes.begin() + bitmap::kHeaderBytes, bytes.end())});
            if (wide != (int)whole.covers[0].width || high != (int)whole.covers[0].height) return nullptr;
        }
        if (whole.covers.empty()) return nullptr;
        whole.back = whole.covers[0];
        whole.coverings = division.Coverings();
        auto parts = std::make_shared<Parts>();
        if (!ScaleParts(whole, still->width, still->height, parts.get())) return nullptr;
        parts->back = *still;
        return keep(std::move(parts));
    }
    if (!division.scene) {
        for (const Division::Cut &c : division.cuts) {
            key += L"|";
            for (const std::wstring &id : c.own) key += L" " + id;
        }
        if (auto parts = kept()) return parts;
        const Held still = Still(theme.wallpaper);
        if (!still) return nullptr;
        auto parts = std::make_shared<Parts>();
        parts->back = *still;
        parts->whole = true;
        for (const Division::Cut &c : division.cuts) {
            std::vector<files::Shape> own;
            for (const std::wstring &id : c.own) {
                files::File file;
                files::Shape shape;
                std::wstring why;
                if (library_.stores().Store().LoadShape(id, &file, &why) && files::ReadShape(file.path, &shape, &why) && shape.own) own.push_back(std::move(shape));
                else ALOG(L"pictures: a layer of %s: %s -- drawn without it", theme.wallpaper.c_str(), why.c_str());
            }
            // One that is not there covers nothing.
            files::Shape joined;
            Picture piece;
            if (layers::Join(own, &joined)) piece = PieceOf(joined, still->width, still->height);
            if (!piece.width) piece = Clear(still->width, still->height);
            parts->pieces.push_back(std::move(piece));
        }
        return keep(std::move(parts));
    }
    // As the lock screen asks for it (overlay/src/plan.cpp), which has then drawn it already.
    const auto &all = library_.wallpapers();
    const auto w = std::find_if(all.begin(), all.end(), [&](const WallpaperInfo &i) { return i.id == theme.wallpaper; });
    scenegraph::Document scene;
    if (themeId.empty() || w == all.end() || w->width <= 0 || w->height <= 0 || !library_.LoadScene(themeId, &scene)) return nullptr;
    const std::vector<std::wstring> pieces = division.Layers();
    // One placing something by the display is drawn here at the shape it is shown at, as the lock screen draws its own
    // for each display's shape (overlay/src/plan.cpp).
    const bool byScreen = shownWidth && shownHeight && ByScreen(theme.wallpaper, scene);
    UINT width = std::min<UINT>((UINT)w->width, kStillWidth), height = std::max(1u, (UINT)((uint64_t)w->height * width / w->width));
    if (byScreen) ScreenStillSize(shownWidth, shownHeight, &width, &height);
    if (scene::PiecesFor((int)width, (int)height, pieces.size()) < pieces.size()) return nullptr;
    const scenegraph::Values values = scenegraph::Changed(scene, library_.settings().OverridesFor(themeId).wallpaperValues);
    for (const std::wstring &id : pieces) key += L"|" + id;
    for (const auto &[name, value] : values) key += L"\n" + name + L"=" + value;
    const std::vector<scenegraph::Area> wall = byScreen ? WallAreas(screens) : std::vector<scenegraph::Area>();
    if (byScreen) key += Format(L"\nshown %ux%u %s %s", width, height, ToString(theme.fit), FocusText(theme.focus).c_str()) + WallKey(wall);
    if (auto parts = kept()) return parts;
    Parts files;
    for (const std::wstring &path : byScreen ? std::vector<std::wstring>() : SceneStillParts(themeId, theme.wallpaper, values, pieces)) {
        std::vector<uint8_t> bytes;
        int wide = 0, high = 0;
        if (!secure::ReadFileBytes(path, &bytes, 256ull * 1024 * 1024) || !bitmap::ReadSize(bytes.data(), std::min(bytes.size(), bitmap::kHeaderBytes), bytes.size(), &wide, &high) ||
            (files.back.width && ((UINT)wide != files.back.width || (UINT)high != files.back.height)))
            break;
        Picture p{(UINT)wide, (UINT)high, std::vector<uint8_t>(bytes.begin() + bitmap::kHeaderBytes, bytes.end())};
        if (files.back.width) files.pieces.push_back(std::move(p));
        else files.back = std::move(p);
    }
    if (auto parts = std::make_shared<Parts>(); files.pieces.size() == pieces.size() && ScaleParts(files, width, height, parts.get())) return keep(std::move(parts));
    if (!drawer_) drawer_ = std::make_unique<Drawer>();
    const size_t slash = w->scenePath.find_last_of(L'\\');
    scenegraph::Framing framing;
    if (byScreen) framing = {theme.fit, theme.focus, wall};
    auto parts = drawer_->Take({key, themeId, w->scenePath.substr(0, slash), values, (int)width, (int)height, pieces, framing});
    return parts ? keep(std::move(parts)) : nullptr;
}

bool Pictures::ByScreen(const std::wstring &ref, const scenegraph::Document &scene) {
    const auto known = byScreen_.find(ref);
    if (known != byScreen_.end()) return known->second;
    return byScreen_[ref] = scenegraph::PlacesByScreen(scene);
}

Pictures::Held Pictures::ScreenStill(const std::wstring &themeId, const std::wstring &ref, Scaling fit, Focus focus, UINT shownWidth, UINT shownHeight,
                                     const std::vector<Screen> &screens) {
    if (themeId.empty() || !IsWallpaperId(ref) || !shownWidth || !shownHeight) return nullptr;
    const auto known = byScreen_.find(ref);
    if (known != byScreen_.end() && !known->second) return nullptr;
    const auto &all = library_.wallpapers();
    const auto w = std::find_if(all.begin(), all.end(), [&](const WallpaperInfo &i) { return i.id == ref; });
    if (w == all.end() || w->kind != WallpaperKind::Scene || w->sceneLegacy || library_.Edited(themeId).wallpaper != ref) return nullptr;
    scenegraph::Document scene;
    if (!library_.LoadScene(themeId, &scene) || !ByScreen(ref, scene)) return nullptr;
    UINT width = 0, height = 0;
    ScreenStillSize(shownWidth, shownHeight, &width, &height);
    const scenegraph::Values values = scenegraph::Changed(scene, library_.settings().OverridesFor(themeId).wallpaperValues);
    const std::vector<scenegraph::Area> wall = WallAreas(screens);
    std::wstring key = Format(L"shown %s %s %ux%u %s %s", themeId.c_str(), ref.c_str(), width, height, ToString(fit), FocusText(focus).c_str()) + WallKey(wall);
    for (const auto &[name, value] : values) key += L"\n" + name + L"=" + value;
    if (const auto it = stills_.find(key); it != stills_.end()) return it->second;
    if (!drawer_) drawer_ = std::make_unique<Drawer>();
    const size_t slash = w->scenePath.find_last_of(L'\\');
    const std::shared_ptr<const Parts> drawn = drawer_->Take({key, themeId, w->scenePath.substr(0, slash), values, (int)width, (int)height, {}, {fit, focus, wall}});
    if (!drawn || !drawn->back.width) return nullptr;
    // A few shapes are kept: the library's, a theme page's, a display's.
    constexpr size_t kKeptShapes = 6;
    screenStills_.push_back(key);
    if (screenStills_.size() > kKeptShapes) {
        stills_.erase(screenStills_.front());
        screenStills_.pop_front();
    }
    return stills_[key] = std::make_shared<const Picture>(drawn->back);
}

std::shared_ptr<const Parts> Pictures::PlacedParts(const theme::Theme &theme, const std::wstring &themeId, const Division &division, UINT width,
                                                   UINT height, const std::vector<Screen> &screens, std::shared_ptr<const Parts> *unplaced) {
    std::shared_ptr<const Parts> from;
    if (given_.second && !themeId.empty() && given_.first == themeId) {
        from = given_.second;
        if (from->Pieces() != division.cuts.size()) return nullptr;
    } else if (division.any()) {
        from = PartsFor(theme, themeId, division, width, height, screens);
    }
    if (!from) return nullptr;
    std::wstring key = Format(L"%ux%u %s %s %g %g", width, height, ToString(theme.fit), FocusText(theme.focus).c_str(), theme.brightness, theme.blur);
    if (theme.blur > 0.0f)
        for (const Screen &s : screens)
            key += Format(L" %ld,%ld,%ld,%ld%s", s.rect.left, s.rect.top, s.rect.right, s.rect.bottom, s.primary ? L"*" : L"");
    if (placedParts_.placed && placedParts_.from == from && placedParts_.key == key) return placedParts_.placed;
    if (unplaced) {
        *unplaced = from;
        return nullptr;
    }
    auto placed = std::make_shared<Parts>();
    if (!PlaceParts(*from, theme.fit, theme.focus, theme.brightness, theme.blur, width, height, screens, placed.get())) return nullptr;
    placedParts_ = {from, key, placed};
    return placed;
}

std::shared_ptr<const files::Shape> Pictures::ReadLayer(const std::wstring &id) {
    auto shape = shapes_.find(id);
    if (shape == shapes_.end()) {
        auto read = std::make_shared<files::Shape>();
        files::File file;
        std::wstring why;
        if (!library_.stores().Store().LoadShape(id, &file, &why) || !files::ReadShape(file.path, read.get(), &why))
            ALOG(L"pictures: a layer's shape: %s -- drawn without it", why.c_str());
        shape = shapes_.emplace(id, std::move(read)).first;
    }
    return shape->second->pixels.empty() ? nullptr : shape->second;
}

bool Pictures::LayerShape(const std::wstring &id, UINT height, Picture *out) {
    const std::shared_ptr<const files::Shape> shape = ReadLayer(id);
    if (!shape || !height) return false;
    const uint32_t w0 = (uint32_t)shape->width, h0 = (uint32_t)shape->height, h = std::min<uint32_t>(height, h0);
    const uint32_t w = std::max(1u, (uint32_t)std::lround((double)w0 * h / h0));
    if (shape->own) {
        *out = PieceOf(*shape, w, h);
        for (size_t i = 0; i < out->bgra.size(); i += 4) out->bgra[i + 3] = *std::max_element(&out->bgra[i], &out->bgra[i] + 4);
        return out->width > 0;
    }
    out->width = w;
    out->height = h;
    out->bgra.resize((size_t)w * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        // The mean of the rows and columns of the shape each pixel stands for.
        const uint32_t top = (uint32_t)((uint64_t)y * h0 / h), bottom = std::max(top + 1, (uint32_t)((uint64_t)(y + 1) * h0 / h));
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t left = (uint32_t)((uint64_t)x * w0 / w), right = std::max(left + 1, (uint32_t)((uint64_t)(x + 1) * w0 / w));
            uint64_t sum = 0;
            for (uint32_t sy = top; sy < bottom; ++sy)
                for (uint32_t sx = left; sx < right; ++sx) sum += shape->pixels[(size_t)sy * w0 + sx];
            const uint64_t n = (uint64_t)(bottom - top) * (right - left);
            memset(&out->bgra[((size_t)y * w + x) * 4], (int)((sum + n / 2) / n), 4);
        }
    }
    return true;
}

Pictures::Held Pictures::CutFrom(const theme::Theme &theme, const std::wstring &themeId, Later *later) {
    const WallpaperInfo *wallpaper = nullptr;
    for (const WallpaperInfo &w : library_.wallpapers())
        if (w.id == theme.wallpaper) wallpaper = &w;
    // Layers that are no shapes are in the wallpaper's own parts (PartsFor).
    if (theme.layers.empty() || theme.layers.front().own || theme.layers.front().OfScene() || !wallpaper || !TakesLayers(*wallpaper)) return nullptr;
    // Over the picture the wallpaper is drawn from here, whose sides are whole pixels of their own. One
    // that cannot be read is drawn as the default wallpaper, which the layers were not cut out of.
    const Held still = themeId.empty() ? nullptr : OwnStill(themeId, theme.wallpaper);
    return still ? still : StillOrLater(theme.wallpaper, later);
}

std::map<std::wstring, size_t> Pictures::Covered(const theme::Theme &theme) {
    std::map<std::wstring, size_t> covered;
    if (!CutFrom(theme, L"")) return covered;
    for (size_t n = 0; n < theme.components.size(); ++n)
        for (size_t l = 0; l < theme.layers.size() && theme.components[n].visible; ++l)
            if (theme.layers[l].over > n && ReadLayer(theme.layers[l].shape)) {
                covered[theme.components[n].id] = l;
                break;
            }
    return covered;
}

std::wstring Pictures::CoverKey(const theme::Theme &theme) {
    std::wstring all = theme.wallpaper + L"|" + ToString(theme.fit) + L"|" + FocusText(theme.focus) + Format(L"|%g", theme.blur);
    for (const theme::Layer &l : theme.layers) all += L"|" + l.shape;
    return Sha256Of(all.data(), all.size() * sizeof(wchar_t)).substr(0, 16);
}

bool Pictures::Cover(const theme::Theme &theme, size_t lowest, UINT width, UINT height, const std::vector<Screen> &screens, Picture *out) {
    if (lowest >= theme.layers.size() || !width || !height) return false;
    const std::vector<Placed> shapes = Shapes(theme, width, height, screens, L"");
    out->width = width;
    out->height = height;
    out->bgra.assign((size_t)width * height * 4, 255);
    for (size_t l = lowest; l < shapes.size(); ++l)
        if (shapes[l]) layers::CutOut(out->bgra.data(), shapes[l]->data(), (size_t)width * height);
    return true;
}

std::vector<Pictures::Placed> Pictures::Shapes(const theme::Theme &theme, UINT width, UINT height, const std::vector<Screen> &screens,
                                               const std::wstring &themeId, Unplaced *unplaced) {
    std::vector<Placed> shapes(theme.layers.size());
    const auto shown = std::find_if(theme.components.begin(), theme.components.end(), [](const theme::Instance &i) { return i.visible; });
    if (shapes.empty() || theme.layers.back().over <= (size_t)(shown - theme.components.begin())) return shapes;
    Later later;
    const Held still = CutFrom(theme, themeId, unplaced ? &later : nullptr);
    if (unplaced && (still || later)) {
        // Placed where the picture is drawn, over the picture they were cut out of, which may be read there.
        unplaced->from = still;
        unplaced->later = std::move(later);
        for (const theme::Layer &l : theme.layers) unplaced->shapes.push_back(ReadLayer(l.shape));
        return shapes;
    }
    if (!still) return shapes;
    std::map<std::wstring, Placed> kept;
    for (size_t l = 0; l < shapes.size(); ++l) {
        const std::wstring &id = theme.layers[l].shape;
        const std::shared_ptr<const files::Shape> shape = ReadLayer(id);
        if (!shape) continue;
        std::wstring key = Format(L"%s %ux%u %ux%u %s %s %g", id.c_str(), still->width, still->height, width, height, ToString(theme.fit),
                                  FocusText(theme.focus).c_str(), theme.blur);
        if (theme.blur > 0.0f)
            for (const Screen &s : screens)
                key += Format(L" %ld,%ld,%ld,%ld%s", s.rect.left, s.rect.top, s.rect.right, s.rect.bottom, s.primary ? L"*" : L"");
        Placed &placed = kept[key];
        if (const auto held = placed_.find(key); !placed && held != placed_.end()) placed = held->second;
        if (!placed)
            placed = std::make_shared<const std::vector<uint8_t>>(PlaceShape(*shape, still->width, still->height, theme.fit,
                                                                             theme.focus, width, height, theme.blur, screens));
        shapes[l] = placed;
    }
    placed_ = std::move(kept);
    return shapes;
}

bool Pictures::Component(const std::wstring &ref, UINT width, UINT height, Picture *out) {
    skin::Skin skin;
    if (!width || !height || !library_.LoadSkin(ref, &skin)) return false;
    skin.sampled = true;
    skin.samples = true;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    // Its words as the logon screen writes them, with the clock settings and this person's format;
    // with the values it starts with once added (a countdown's date still ahead), which nothing writes.
    const RegionalFormat format = UserFormat();
    const skin::Resolved resolved = skin::Resolve(skin, StartingValues(ref, now), library_.settings().clock, format);
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    const data::Snapshot sample = data::Sample((uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime);
    return preview_.Render(Clear(width, height), resolved, library_.settings().clock, format, now, out, nullptr, true, &sample);
}

bool Pictures::Theme(const theme::Theme &theme, UINT width, UINT height, Draw draw, Picture *out,
                     std::vector<Bound> *bounds, const std::vector<Screen> *screens, const std::wstring &only,
                     const LockMoment *lock, const std::wstring &themeId, const std::vector<std::wstring> *unseen,
                     std::vector<Glass> *glasses, bool samples, const size_t *level, const Division *levels) {
    if (!width || !height) return false;
    Sources s;
    // An empty <picture> shows the sample only on the stage, never as the lock screen shows the theme.
    Gather(theme, width, height, draw, screens ? *screens : std::vector<Screen>(), only, themeId, samples && !lock, level, levels, false, &s);
    return Compose(s, preview_, out, bounds, lock, unseen, glasses);
}

std::function<bool(Picture *)> Pictures::ThemeAside(const theme::Theme &theme, UINT width, UINT height, Draw draw,
                                                    const std::vector<Screen> &screens, const std::wstring &themeId,
                                                    const std::vector<std::wstring> &unseen) {
    if (!width || !height) return nullptr;
    auto s = std::make_shared<Sources>();
    s->own = theme;
    Gather(s->own, width, height, draw, screens, L"", themeId, false, nullptr, nullptr, true, s.get());
    return [s = std::shared_ptr<const Sources>(std::move(s)), unseen, renderers = renderers_](Picture *out) {
        std::unique_ptr<Renderers::One> one = renderers->Take();
        const bool drawn = Compose(*s, one->preview, out, nullptr, nullptr, &unseen, nullptr);
        renderers->Give(std::move(one));
        return drawn;
    };
}

void Pictures::ForgetFonts() {
    preview_.ForgetFonts();
    ++renderers_->fonts;
}

void Pictures::Gather(const theme::Theme &theme, UINT width, UINT height, Draw draw, std::vector<Screen> wall, const std::wstring &only,
                      const std::wstring &themeId, bool samples, const size_t *level, const Division *levels, bool aside, Sources *s) {
    s->theme = &theme;
    s->width = width;
    s->height = height;
    s->draw = draw;
    s->wall = std::move(wall);
    s->only = only;
    s->whole = DivisionOf(library_, themeId, theme);
    // A scene given in parts is shown as it is even where nothing lies between them.
    if (draw != Draw::ComponentsOnly) {
        s->division = s->whole.For(theme);
        if (given_.second && given_.first == themeId) s->division = given_.second->Pieces() ? s->whole : Division{};
        if (draw == Draw::Everything || given_.second)
            s->parts = PlacedParts(theme, themeId, s->division, width, height, s->wall, aside ? &s->unplaced : nullptr);
        if (!s->parts && !s->unplaced) {
            s->division = {};
            if (theme.wallpaper == kNoWallpaper) s->black = true;
            else s->still = WallpaperStill(theme.wallpaper, theme.fit, width, height, themeId, theme.focus, s->wall, aside ? &s->later : nullptr);
        }
    }
    if (draw == Draw::WallpaperOnly) return;
    if (only.empty() && !s->whole.any()) s->shapes = Shapes(theme, width, height, s->wall, themeId, aside ? &s->cut : nullptr);
    const std::wstring onlyInstance = only.substr(0, only.find(L'.'));
    const Division &counted = levels ? *levels : s->whole;
    for (size_t n = 0; n < theme.components.size(); ++n) {
        const theme::Instance &i = theme.components[n];
        if (!i.visible || (level && counted.LevelOf(n) != *level)) continue;
        s->shown.push_back(n);
        auto skin = std::make_shared<skin::Skin>();
        if ((!only.empty() && i.id != onlyInstance) || !library_.LoadSkin(i.ref, skin.get())) skin.reset();
        else skin->samples = samples;
        s->skins.push_back(std::move(skin));
    }
    s->clock = library_.settings().clock;
}

bool Pictures::Compose(const Sources &in, SkinPreview &preview, Picture *out, std::vector<Bound> *bounds, const LockMoment *lock,
                       const std::vector<std::wstring> *unseen, std::vector<Glass> *glasses) {
    const theme::Theme &theme = *in.theme;
    const UINT width = in.width, height = in.height;
    const Draw draw = in.draw;
    const std::vector<Screen> &wall = in.wall;
    const size_t dot = in.only.find(L'.');
    const size_t onlyPanel = dot == std::wstring::npos ? 0 : (size_t)_wtoi(in.only.c_str() + dot + 2);
    Division division = in.division;
    std::shared_ptr<const Parts> parts = in.parts;
    if (in.unplaced) {
        auto placed = std::make_shared<Parts>();
        if (PlaceParts(*in.unplaced, theme.fit, theme.focus, theme.brightness, theme.blur, width, height, wall, placed.get())) parts = std::move(placed);
        else division = {};
    }
    // Until a scene is there in its parts, no component lies where a layer may have to cover it, as on the logon screen
    // (overlay/src/presenter.cpp). A plugin's cover may be long in coming, as only a theme in use has it drawn: over its
    // still without one lie all the components, as nothing else would show them.
    const bool whole = draw == Draw::Everything && in.whole.scene && !parts;
    Picture drawn;
    if (draw == Draw::ComponentsOnly) drawn = Clear(width, height);
    else if (parts) {
        drawn = parts->back;
        if (draw == Draw::WallpaperOnly)
            for (const Picture &p : parts->pieces) layers::LayOver(drawn.bgra.data(), p.bgra.data(), p.bgra.size() / 4);
    }
    else {
        // As Wallpaper draws it: black for none; the built-in wallpaper, and what the logon screen shows in place of one
        // it cannot read.
        const Held still = in.still ? in.still : in.later ? in.later() : nullptr;
        if (in.black) drawn = Black(width, height);
        else if (!still || !Place(*still, theme.fit, theme.focus, width, height, &drawn)) drawn = Gradient(width, height);
        // At the theme's brightness and blur, as the logon screen draws it; the components over it
        // are neither darkened nor blurred.
        animelogon::ApplyBrightness(drawn.bgra.data(), drawn.bgra.size() / 4, 4, theme.brightness);
        BlurWallpaper(drawn.bgra.data(), width, height, theme.blur, wall);
    }
    if (draw != Draw::WallpaperOnly) {
        const RECT all{0, 0, (LONG)width, (LONG)height};
        const std::vector<Screen> one{{all, true}};
        const std::vector<Screen> &where = !wall.empty() ? wall : one;
        SYSTEMTIME now{};
        GetLocalTime(&now);
        const RegionalFormat format = UserFormat();
        // The lock screen's data as given, or made up (pictures.h).
        FILETIME utc{};
        GetSystemTimeAsFileTime(&utc);
        const data::Snapshot sample = lock ? lock->data : data::Sample((uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime);
        // The components that are shown, in the steps the logon screen draws the stack in, its layers
        // between them.
        std::vector<Placed> shapes = in.shapes;
        if (!in.cut.shapes.empty()) {
            const Held from = in.cut.from ? in.cut.from : in.cut.later ? in.cut.later() : nullptr;
            for (size_t l = 0; from && l < shapes.size() && l < in.cut.shapes.size(); ++l)
                if (in.cut.shapes[l])
                    shapes[l] = std::make_shared<const std::vector<uint8_t>>(PlaceShape(*in.cut.shapes[l], from->width, from->height, theme.fit,
                                                                                        theme.focus, width, height, theme.blur, wall));
        }
        std::vector<const theme::Instance *> shown;
        std::vector<size_t> over;
        std::vector<bool> there;
        for (const size_t n : in.shown) shown.push_back(&theme.components[n]);
        const auto under = [&](size_t components) {
            return (size_t)std::count_if(shown.begin(), shown.end(), [&](const theme::Instance *i) { return (size_t)(i - theme.components.data()) < components; });
        };
        for (size_t l = 0; l < shapes.size(); ++l) {
            over.push_back(under(theme.layers[l].over));
            there.push_back(shapes[l] != nullptr);
        }
        // Every piece is laid over, also one with nothing under it, as the wallpaper is not whole without.
        std::vector<layers::Step> steps;
        for (size_t k = 0; k < division.cuts.size(); ++k)
            steps.push_back({k ? steps.back().last : 0, under(division.cuts[k].over), (int)k});
        if (parts) steps.push_back({steps.empty() ? 0 : steps.back().last, shown.size(), layers::kNone});
        else steps = layers::Steps(shown.size(), over, there);
        // Where no components are shown, what lies over them is there all the same.
        const bool everywhere = parts && where.size() == 1 && where[0].components && EqualRect(&where[0].rect, &all);
        if (parts && !everywhere)
            for (const Picture &p : parts->pieces) layers::LayOver(drawn.bgra.data(), p.bgra.data(), p.bgra.size() / 4);
        for (size_t s = 0; s < where.size(); ++s) {
            if (!where[s].components) continue;
            RECT r{};
            if (!IntersectRect(&r, &where[s].rect, &all)) continue;
            // Each screen is drawn on as a display of its own size.
            const bool full = EqualRect(&r, &all);
            Picture part = full && (!parts || everywhere) ? std::move(drawn) : Crop(parts ? parts->back : drawn, r);
            Picture wallpaper;  // as it is under the components, for the layers
            if (steps.size() > 1 && draw == Draw::Everything && !parts) wallpaper = part;
            for (const layers::Step &step : steps) {
                for (size_t n = step.first; n < step.last; ++n) {
                    const theme::Instance &i = *shown[n];
                    if (!in.skins[n] || (whole && in.whole.LevelOf(in.shown[n]) < in.whole.cuts.size())) continue;
                    const skin::Skin &skin = *in.skins[n];
                    // Only the values the component takes, as the logon screen resolves them; a format 2
                    // component's words written with the clock settings, as it writes them, and its data
                    // read as it is evaluated: the lock screen's, when given (format 1 reads `sample`
                    // where it is drawn, below).
                    skin::Values values;
                    for (const auto &[key, value] : i.sets)
                        if (skin::Accepts(skin, key, value)) values[key] = value;
                    skin::Resolved resolved = lock ? skin::Resolve(skin, values, in.clock, format, lock->data, lock->user)
                                                   : skin::Resolve(skin, values, in.clock, format);
                    // The panels the page draws itself: in their places, bounded, but not seen.
                    if (unseen)
                        for (size_t k = 0; k < resolved.panels.size(); ++k) {
                            const size_t number = resolved.panels[k].part > 0 ? (size_t)resolved.panels[k].part : k + 1;
                            if (std::find(unseen->begin(), unseen->end(), i.id + L".p" + std::to_wstring(number)) != unseen->end())
                                resolved.panels[k].opacity = 0.0f;
                        }
                    if (!in.only.empty()) {
                        if (!onlyPanel || onlyPanel > resolved.panels.size()) continue;
                        skin::Panel alone = std::move(resolved.panels[onlyPanel - 1]);
                        resolved.panels.assign(1, std::move(alone));
                    }
                    Picture next;
                    std::vector<SkinView::Bound> placed;
                    if (!preview.Render(part, resolved, in.clock, format, now, &next,
                                         bounds ? &placed : nullptr, draw == Draw::ComponentsOnly, &sample))
                        continue;
                    part = std::move(next);
                    if (glasses)
                        for (const SkinView::Glass &g : preview.Glasses()) {
                            const D2D1_RECT_F &a = g.area.rect;
                            glasses->push_back({i.id, D2D1::RectF(a.left + r.left, a.top + r.top, a.right + r.left, a.bottom + r.top),
                                                g.area.radiusX, g.area.radiusY, g.opacity, s, g.filter, g.rotate, g.tilt, g.lens});
                            if (g.tilt) glasses->back().tilt = g.tilt->Moved(r.left, r.top);
                        }
                    if (bounds)
                        for (const SkinView::Bound &b : placed) {
                            const D2D1_RECT_F at = D2D1::RectF(b.rect.left + r.left, b.rect.top + r.top, b.rect.right + r.left,
                                                               b.rect.bottom + r.top);
                            Bound placedAt{i.id, b.key, at, s, b.holds};
                            for (int k = 0; k < 3; ++k) {
                                placedAt.holdX[k] = b.holdX[k] + r.left;
                                placedAt.holdY[k] = b.holdY[k] + r.top;
                            }
                            placedAt.frame = D2D1::RectF(b.frame.left + r.left, b.frame.top + r.top, b.frame.right + r.left, b.frame.bottom + r.top);
                            placedAt.rotate = b.rotate;
                            if (b.tilt) placedAt.tilt = b.tilt->Moved(r.left, r.top);
                            placedAt.em = b.em;
                            placedAt.around = D2D1::RectF(b.around.left + r.left, b.around.top + r.top, b.around.right + r.left, b.around.bottom + r.top);
                            placedAt.mirrored = b.mirrored;
                            if (placedAt.mirrored) placedAt.mirrored->from.x += r.left, placedAt.mirrored->from.y += r.top;
                            placedAt.blend = skin::BlendOf(resolved);
                            bounds->push_back(placedAt);
                        }
                }
                if (step.layer == layers::kNone) break;
                if (parts) {
                    for (UINT y = 0; y < part.height; ++y)
                        layers::LayOver(&part.bgra[(size_t)y * part.width * 4], &parts->pieces[(size_t)step.layer].bgra[(((size_t)r.top + y) * width + r.left) * 4], part.width);
                    continue;
                }
                for (UINT y = 0; y < part.height; ++y) {
                    const uint8_t *shape = &(*shapes[(size_t)step.layer])[((size_t)r.top + y) * width + r.left];
                    uint8_t *row = &part.bgra[(size_t)y * part.width * 4];
                    if (draw == Draw::ComponentsOnly) layers::CutOut(row, shape, part.width);
                    else layers::Cover(row, &wallpaper.bgra[(size_t)y * part.width * 4], shape, part.width);
                }
            }
            if (full) drawn = std::move(part);
            else Paste(&drawn, part, r);
        }
    }
    *out = std::move(drawn);
    return true;
}

data::Snapshot LockSnapshot(const data::Snapshot &read, unsigned known, uint64_t now) {
    data::Snapshot s = data::Sample(now);
    if (known & data::kBatteryPart) s.battery = read.battery;
    if (known & data::kMediaPart) s.media = read.media;
    if (known & data::kCoverPart) s.cover = read.cover;
    if (known & data::kSystemPart) s.system = read.system;
    if (known & data::kWallpaperPart) s.wallpaper = read.wallpaper;
    if (known & data::kMachinePart) {
        // The counters and their histories; when Windows started is kBootPart's.
        const uint64_t bootAt = s.machine.bootAt;
        const bool restart = s.machine.restart;
        s.machine = read.machine;
        s.machine.bootAt = bootAt;
        s.machine.restart = restart;
    }
    if (known & data::kBootPart) {
        s.machine.bootAt = read.machine.bootAt;
        s.machine.restart = read.machine.restart;
    }
    if (known & data::kNetworkPart) s.network = read.network;
    if (known & data::kKeyboardPart) s.keyboard = read.keyboard;
    if (known & data::kPicturePart) s.picture = read.picture;
    if (known & data::kNotificationsPart) s.notifications = read.notifications;
    if (known & data::kCalendarPart) s.calendar = read.calendar;
    if (known & data::kFocusPart) s.focus = read.focus;
    return s;
}

void BlurWallpaper(uint8_t *bgra, UINT width, UINT height, float percent, const std::vector<Screen> &screens, bool fourth) {
    if (percent <= 0 || !width || !height) return;
    const float sigma = WallSigma(percent, screens, height);
    if (screens.empty()) {
        animelogon::blur::Apply(bgra, (int)width, (int)height, 4, sigma, kBlurThreads, fourth);
        return;
    }
    Picture whole;
    whole.width = width;
    whole.height = height;
    whole.bgra.assign(bgra, bgra + (size_t)width * height * 4);
    // Each display's part, on the picture: displays never overlap.
    const RECT all{0, 0, (LONG)width, (LONG)height};
    std::vector<RECT> parts;
    uint64_t covered = 0;
    for (const Screen &s : screens) {
        RECT r{};
        if (!IntersectRect(&r, &s.rect, &all)) continue;
        parts.push_back(r);
        covered += (uint64_t)(r.right - r.left) * (r.bottom - r.top);
    }
    // Where the displays leave part of the wall's bounds bare, that part is blurred as one piece.
    if (covered < (uint64_t)width * height) animelogon::blur::Apply(bgra, (int)width, (int)height, 4, sigma, kBlurThreads, fourth);
    // Each display as the logon screen blurs it: its part with the wall around it as far as the blur
    // reaches, so that the blur runs on across the seams (blur.h Reach), then cut back to the part.
    for (const RECT &r : parts) {
        const animelogon::blur::Margins m =
            animelogon::blur::Reach({0, 0, (int)width, (int)height}, {(int)r.left, (int)r.top, (int)r.right, (int)r.bottom}, sigma);
        const RECT wide{r.left - m.left, r.top - m.top, r.right + m.right, r.bottom + m.bottom};
        Picture part = Crop(whole, wide);
        animelogon::blur::Apply(part.bgra.data(), (int)part.width, (int)part.height, 4, sigma, kBlurThreads, fourth);
        const UINT partW = (UINT)(r.right - r.left), partH = (UINT)(r.bottom - r.top);
        for (UINT y = 0; y < partH; ++y)
            memcpy(bgra + (((size_t)r.top + y) * width + r.left) * 4, &part.bgra[(((size_t)y + m.top) * part.width + m.left) * 4],
                   (size_t)partW * 4);
    }
}

std::vector<uint8_t> PlaceShape(const files::Shape &shape, UINT pictureW, UINT pictureH, Scaling fit, Focus focus, UINT width,
                                UINT height, float blurPercent, const std::vector<Screen> &screens) {
    if (!pictureW || !pictureH || !width || !height) return {};
    const Spot spot = SpotOf(pictureW, pictureH, fit, focus, width, height);
    std::vector<uint8_t> placed = layers::Place(shape, spot.x, spot.y, spot.w, spot.h, (int)width, (int)height);
    if (blurPercent > 0.0f) {
        // As one colour of a picture, which is blurred by the same arithmetic as the wallpaper.
        std::vector<uint8_t> grey(placed.size() * 4, 0);
        for (size_t i = 0; i < placed.size(); ++i) grey[i * 4] = placed[i];
        BlurWallpaper(grey.data(), width, height, blurPercent, screens);
        for (size_t i = 0; i < placed.size(); ++i) placed[i] = grey[i * 4];
    }
    return placed;
}

bool PlaceWallpaper(const Picture &still, Scaling fit, UINT width, UINT height, Picture *out, Focus focus) {
    return width && height && still.width && still.height && Place(still, fit, focus, width, height, out);
}

bool Thumbnail(const data::Picture &picture, UINT maxSide, Picture *out) {
    if (!picture.has() || !maxSide || picture.bgra->size() < (size_t)picture.width * picture.height * 4) return false;
    const UINT w0 = (UINT)picture.width, h0 = (UINT)picture.height, longer = std::max(w0, h0);
    const UINT w = longer <= maxSide ? w0 : std::max(1u, (UINT)std::lround((double)w0 * maxSide / longer));
    const UINT h = longer <= maxSide ? h0 : std::max(1u, (UINT)std::lround((double)h0 * maxSide / longer));
    out->width = w;
    out->height = h;
    out->bgra.assign((size_t)w * h * 4, 0);
    const uint8_t *in = picture.bgra->data();
    for (UINT y = 0; y < h; ++y) {
        // The source rows and columns this pixel stands for: at least one of each.
        const UINT top = (UINT)((uint64_t)y * h0 / h), bottom = std::max(top + 1, (UINT)((uint64_t)(y + 1) * h0 / h));
        for (UINT x = 0; x < w; ++x) {
            const UINT left = (UINT)((uint64_t)x * w0 / w), right = std::max(left + 1, (UINT)((uint64_t)(x + 1) * w0 / w));
            uint64_t sum[4] = {};
            for (UINT sy = top; sy < bottom; ++sy) {
                const uint8_t *p = in + ((size_t)sy * w0 + left) * 4;
                for (UINT sx = left; sx < right; ++sx, p += 4)
                    for (int c = 0; c < 4; ++c) sum[c] += p[c];
            }
            const uint64_t n = (uint64_t)(bottom - top) * (right - left);
            uint8_t *o = &out->bgra[((size_t)y * w + x) * 4];
            for (int c = 0; c < 4; ++c) o[c] = (uint8_t)((sum[c] + n / 2) / n);
        }
    }
    return true;
}

size_t BmpBytes(const Picture &picture) { return sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + (size_t)picture.width * picture.height * 4; }

void BmpInto(const Picture &picture, uint8_t *out) {
    const uint32_t pixels = picture.width * picture.height * 4;
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4D42;  // "BM"
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + pixels;
    info.biSize = sizeof(info);
    info.biWidth = (LONG)picture.width;
    info.biHeight = -(LONG)picture.height;  // rows top to bottom
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    info.biSizeImage = pixels;
    memcpy(out, &file, sizeof(file));
    memcpy(out + sizeof(file), &info, sizeof(info));
    if (pixels) memcpy(out + file.bfOffBits, picture.bgra.data(), pixels);
}

std::vector<uint8_t> Bmp(const Picture &picture) {
    std::vector<uint8_t> out(BmpBytes(picture));
    BmpInto(picture, out.data());
    return out;
}

std::vector<uint8_t> Png(const Picture &premultiplied) {
    // WIC's PNG encoder takes straight alpha.
    std::vector<uint8_t> straight = premultiplied.bgra;
    for (size_t i = 0; i + 3 < straight.size(); i += 4) {
        const unsigned a = straight[i + 3];
        if (!a || a == 255) continue;
        for (size_t c = 0; c < 3; ++c) straight[i + c] = (uint8_t)std::min(255u, (straight[i + c] * 255u + a / 2) / a);
    }
    const UINT pitch = premultiplied.width * 4;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (!premultiplied.width || !premultiplied.height ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, nullptr)) ||
        FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(premultiplied.width, premultiplied.height)) ||
        FAILED(frame->SetPixelFormat(&format)) || format != GUID_WICPixelFormat32bppBGRA ||
        FAILED(frame->WritePixels(premultiplied.height, pitch, (UINT)straight.size(), straight.data())) ||
        FAILED(frame->Commit()) || FAILED(encoder->Commit()))
        return {};
    STATSTG stat{};
    HGLOBAL memory = nullptr;
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || FAILED(GetHGlobalFromStream(stream.Get(), &memory))) return {};
    std::vector<uint8_t> out((size_t)stat.cbSize.QuadPart);
    const void *bytes = GlobalLock(memory);
    if (!bytes) return {};
    memcpy(out.data(), bytes, out.size());
    GlobalUnlock(memory);
    return out;
}

RECT Visible(const uint8_t *premultiplied, UINT width, UINT height) {
    RECT box{(LONG)width, (LONG)height, 0, 0};
    for (UINT y = 0; y < height; ++y) {
        const uint8_t *row = premultiplied + (size_t)y * width * 4;
        UINT first = width, last = 0;
        for (UINT x = 0; x < width; ++x)
            if (row[x * 4 + 3]) {
                if (first == width) first = x;
                last = x;
            }
        if (first == width) continue;
        box.left = std::min(box.left, (LONG)first);
        box.right = std::max(box.right, (LONG)last + 1);
        box.top = std::min(box.top, (LONG)y);
        box.bottom = (LONG)y + 1;
    }
    return box.right > box.left ? box : RECT{};
}

std::vector<uint8_t> AlphaBmp(const uint8_t *premultiplied, UINT width, UINT height, const RECT &box) {
    static const uint8_t kNothing[4] = {};
    const bool empty = box.right <= box.left || box.bottom <= box.top || box.left < 0 || box.top < 0 ||
                       box.right > (LONG)width || box.bottom > (LONG)height;
    const UINT w = empty ? 1 : (UINT)(box.right - box.left), h = empty ? 1 : (UINT)(box.bottom - box.top);
    const uint32_t pixels = w * h * 4;
    BITMAPFILEHEADER file{};
    BITMAPV5HEADER info{};
    file.bfType = 0x4D42;  // "BM"
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + pixels;
    info.bV5Size = sizeof(info);
    info.bV5Width = (LONG)w;
    info.bV5Height = -(LONG)h;  // rows top to bottom
    info.bV5Planes = 1;
    info.bV5BitCount = 32;
    info.bV5Compression = BI_BITFIELDS;
    info.bV5SizeImage = pixels;
    info.bV5RedMask = 0x00ff0000;
    info.bV5GreenMask = 0x0000ff00;
    info.bV5BlueMask = 0x000000ff;
    info.bV5AlphaMask = 0xff000000;
    info.bV5CSType = LCS_sRGB;
    info.bV5Intent = LCS_GM_IMAGES;
    std::vector<uint8_t> out(file.bfSize);
    memcpy(out.data(), &file, sizeof(file));
    memcpy(out.data() + sizeof(file), &info, sizeof(info));
    uint8_t *to = out.data() + file.bfOffBits;
    for (UINT y = 0; y < h; ++y) {
        const uint8_t *from = empty ? kNothing : premultiplied + (((size_t)box.top + y) * width + box.left) * 4;
        memcpy(to, from, (size_t)w * 4);
        // Straight colours, as a browser takes a bitmap's.
        for (UINT x = 0; x < w; ++x, to += 4) {
            const unsigned a = to[3];
            if (!a || a == 255) continue;
            for (int c = 0; c < 3; ++c) to[c] = (uint8_t)std::min(255u, (to[c] * 255u + a / 2) / a);
        }
    }
    return out;
}

RegionalFormat UserFormat() {
    auto info = [](LCTYPE type) {
        wchar_t buf[128] = L"";
        return GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, type, buf, ARRAYSIZE(buf)) ? std::wstring(buf) : std::wstring();
    };
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = L"en-US";
    GetUserDefaultLocaleName(name, ARRAYSIZE(name));
    return {name, info(LOCALE_SSHORTTIME), info(LOCALE_SLONGDATE)};
}

}  // namespace app
