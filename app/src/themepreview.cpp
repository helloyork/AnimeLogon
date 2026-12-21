#include "themepreview.h"

#include <windows.h>
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <propvarutil.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <thread>

#include "animelogon/alcrender.h"
#include "animelogon/background.h"
#include "animelogon/components.h"
#include "animelogon/data.h"
#include "animelogon/files.h"
#include "animelogon/gpu.h"
#include "animelogon/i18n.h"
#include "animelogon/layers.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/skinpreview.h"
#include "animelogon/skinview.h"
#include "animelogon/spectrum.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"

#include "exporter.h"
#include "remux.h"

// How the logon screen loops a video and its sound, and reads a decoded frame (overlay/src,
// header-only): the clip loops them the same way.
#include "looping.h"
#include "nv12.h"
#include "soundloop.h"

#include "parts.h"
#include "pictures.h"
#include "scenestill.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "propsys.lib")

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace app::themepreview {
namespace {

constexpr DWORD kRate = 48000;  // the library's sound: 48 kHz 16-bit stereo (wallpaper.h)
constexpr LONGLONG kTicks = 10000000;
// Every preview's clock: a morning time, the same whenever it is made.
constexpr WORD kHour = 10, kMinute = 8;
// The clip shows the components coming in and then this long with everything in place, and lasts
// from kClipMin to kClipMax seconds.
constexpr double kClipAfter = 4.0, kClipMin = 6.0, kClipMax = 12.0;
// The sound comes in as the logon screen brings it in (overlaylive.h kFadeSeconds), and goes out over
// the clip's last half second rather than stopping short.
constexpr double kSoundIn = 0.5, kSoundOut = 0.5;
// The cover's components are drawn this long after they came up, so that what eases or comes in on
// its own (format 2's tween() and in:) has arrived.
constexpr double kSettled = 30.0;
// A time beyond the frame on show by more than this is sought rather than decoded up to.
constexpr double kSeekAhead = 1.0;

std::wstring Error(const char *key) { return i18n::Tr(key); }

// Runs `body(first, last)` over `rows` rows split among the processor's threads, each share a
// multiple of `step` rows.
template <class Body>
void Rows(UINT rows, UINT step, Body &&body) {
    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
    UINT share = (rows + threads - 1) / threads;
    share = (share + step - 1) / step * step;
    if (threads == 1 || rows <= share) {
        body(0u, rows);
        return;
    }
    std::vector<std::thread> running;
    for (UINT y = 0; y < rows; y += share) running.emplace_back([&body, y, share, rows] { body(y, std::min(rows, y + share)); });
    for (std::thread &t : running) t.join();
}

uint8_t Byte(float v) { return (uint8_t)std::clamp(v + 0.5f, 0.0f, 255.0f); }

// The theme as the logon screen resolves it for a display showing it.
ResolvedTheme Resolve(const Settings &settings, const std::wstring &themeId, const ThemeStore &store) {
    Settings s = settings;
    s.theme = themeId;
    s.monitorMode = MonitorMode::Duplicate;
    // A preview is of the theme, whatever this computer's switch for every theme's components says.
    s.components = true;
    std::vector<std::wstring> problems;
    ResolvedTheme r = ResolveTheme(s, L"", store, &problems);
    for (const std::wstring &p : problems) ALOG(L"preview: %s", p.c_str());
    return r;
}

// --- A video wallpaper's frames ------------------------------------------------------------------

// One decoded frame: its picture alone, the planes packed (`w` bytes a row each).
struct Frame {
    int w = 0, h = 0;
    std::vector<uint8_t> luma, chroma;
    bool fullRange = false;
    double time = 0.0;  // seconds from the video's first frame
    unsigned serial = 0;
};

// A video read in order, decoded on the processor as the sign-in background's first frame is
// (overlay/src/bake.cpp): the frame on show at any time, seeking when the time goes back or far on.
class VideoFeed {
public:
    bool Open(const std::wstring &path) {
        ComPtr<IMFAttributes> attrs;
        // Media Foundation is delay-loaded, and Windows N may not have it.
        if (!LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) || FAILED(MFCreateAttributes(&attrs, 1)) || FAILED(attrs->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, TRUE)) ||
            FAILED(MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), &reader_)))
            return false;
        reader_->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        reader_->SetStreamSelection(kVideo, TRUE);
        ComPtr<IMFMediaType> want, native;
        MFCreateMediaType(&want);
        want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        want->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        if (FAILED(reader_->SetCurrentMediaType(kVideo, nullptr, want.Get())) || !ReadType()) return false;
        fullRange_ = FullRange(reader_.Get());
        if (SUCCEEDED(reader_->GetNativeMediaType(kVideo, 0, &native))) {
            UINT32 num = 0, den = 0;
            if (SUCCEEDED(MFGetAttributeRatio(native.Get(), MF_MT_FRAME_RATE, &num, &den)) && num && den) {
                fpsNum_ = num;
                fpsDen_ = den;
            }
        }
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(reader_->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &v)) &&
            v.vt == VT_UI8)
            duration_ = (double)v.uhVal.QuadPart / kTicks;
        PropVariantClear(&v);
        // The first frame says where the video's time starts.
        Frame first;
        if (!Read(&first)) return false;
        shown_ = std::move(first);
        return true;
    }

    // The frame on show `t` seconds into the video, as the player shows a frame from a little
    // before it is due; past the end, the last.
    const Frame *At(double t) {
        const double early = FrameSeconds() * 0.25;
        // Back (round again), or far on while there is more to come: sought.
        if (t + early < shown_.time - 1e-6 || (t > shown_.time + kSeekAhead && !(ended_ && !pending_))) {
            if (!Seek(t)) return nullptr;
        }
        for (;;) {
            if (!pending_ && !ended_) {
                if (!Read(&next_)) {
                    if (!ended_) return nullptr;
                    break;
                }
                pending_ = true;
            }
            if (!pending_ || next_.time > t + early) break;
            std::swap(shown_, next_);
            pending_ = false;
        }
        return &shown_;
    }

    double duration() const { return duration_; }
    UINT32 fpsNum() const { return fpsNum_; }
    UINT32 fpsDen() const { return fpsDen_; }
    double FrameSeconds() const { return (double)fpsDen_ / fpsNum_; }
    int width() const { return pictureW_; }
    int height() const { return pictureH_; }

private:
    static constexpr DWORD kVideo = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;

    // The decoder's frames as they come now: the size they are allocated at and the picture in them.
    bool ReadType() {
        ComPtr<IMFMediaType> type;
        UINT32 aw = 0, ah = 0;
        if (FAILED(reader_->GetCurrentMediaType(kVideo, &type)) || FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &aw, &ah)) ||
            aw < 2 || ah < 2 || aw > 8192 || ah > 8192)
            return false;
        allocW_ = (int)aw;
        allocH_ = (int)ah;
        left_ = top_ = 0;
        pictureW_ = (int)aw;
        pictureH_ = (int)ah;
        MFVideoArea area{};
        if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof(area), nullptr)) ||
            SUCCEEDED(type->GetBlob(MF_MT_GEOMETRIC_APERTURE, (UINT8 *)&area, sizeof(area), nullptr))) {
            if (area.OffsetX.value >= 0 && area.OffsetY.value >= 0 && area.Area.cx > 0 && area.Area.cy > 0) {
                left_ = area.OffsetX.value & ~1;
                top_ = area.OffsetY.value & ~1;
                pictureW_ = std::min<int>(area.Area.cx, allocW_ - left_);
                pictureH_ = std::min<int>(area.Area.cy, allocH_ - top_);
            }
        }
        // NV12 shares each chroma sample between 2 x 2 pixels.
        pictureW_ &= ~1;
        pictureH_ &= ~1;
        return pictureW_ >= 2 && pictureH_ >= 2;
    }

    // The next frame; false at the end (ended_) or on a failure.
    bool Read(Frame *f) {
        for (int tries = 0; tries < 256; ++tries) {
            DWORD flags = 0;
            LONGLONG ts = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader_->ReadSample(kVideo, 0, nullptr, &flags, &ts, &sample)) || (flags & MF_SOURCE_READERF_ERROR))
                return false;
            // A software decoder settles its frames' size with the first one (1080 lines as 1088).
            if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) && !ReadType()) return false;
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                ended_ = true;
                return false;
            }
            if (!sample) continue;
            if (firstTs_ < 0) firstTs_ = ts;
            ComPtr<IMFMediaBuffer> buffer;
            Nv12Lock lock;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || !lock.Lock(buffer.Get(), (UINT32)allocH_, allocW_) ||
                lock.pitch() < allocW_)
                return false;
            const size_t pitch = (size_t)lock.pitch();
            f->w = pictureW_;
            f->h = pictureH_;
            f->luma.resize((size_t)pictureW_ * pictureH_);
            f->chroma.resize((size_t)pictureW_ * (pictureH_ / 2));
            for (int y = 0; y < pictureH_; ++y)
                memcpy(&f->luma[(size_t)y * pictureW_], lock.luma() + (size_t)(top_ + y) * pitch + left_, (size_t)pictureW_);
            for (int y = 0; y < pictureH_ / 2; ++y)
                memcpy(&f->chroma[(size_t)y * pictureW_], lock.chroma() + (size_t)(top_ / 2 + y) * pitch + left_,
                       (size_t)pictureW_);
            f->fullRange = fullRange_;
            f->time = (double)(ts - firstTs_) / kTicks;
            f->serial = ++serial_;
            return true;
        }
        return false;
    }

    bool Seek(double t) {
        PROPVARIANT at;
        InitPropVariantFromInt64(firstTs_ + (LONGLONG)(std::max(0.0, t) * kTicks), &at);
        const HRESULT hr = reader_->SetCurrentPosition(GUID_NULL, at);
        PropVariantClear(&at);
        if (FAILED(hr)) return false;
        pending_ = ended_ = false;
        // The key frame it lands on, which may come before the time asked for.
        Frame landed;
        if (!Read(&landed)) return false;
        shown_ = std::move(landed);
        return true;
    }

    ComPtr<IMFSourceReader> reader_;
    int allocW_ = 0, allocH_ = 0, left_ = 0, top_ = 0, pictureW_ = 0, pictureH_ = 0;
    bool fullRange_ = false;
    UINT32 fpsNum_ = 30, fpsDen_ = 1;
    double duration_ = 0.0;
    LONGLONG firstTs_ = -1;
    Frame shown_, next_;
    bool pending_ = false, ended_ = false;
    unsigned serial_ = 0;
};

// The frame's picture as B G R A at a `factor`-th of its size (1, 2 or 4), as the logon screen's
// shader converts it (BT.709, in the video's limited or full range): at full size each pixel's chroma
// bilinear between its samples; smaller, each pixel the mean of the factor x factor it stands for.
void ToBgra(const Frame &f, int factor, Picture *out) {
    const int w = f.w / factor, h = f.h / factor;
    out->width = (UINT)w;
    out->height = (UINT)h;
    out->bgra.resize((size_t)w * h * 4);
    const float ys = f.fullRange ? 1.0f : 255.0f / 219.0f, yo = f.fullRange ? 0.0f : 16.0f;
    const float cs = f.fullRange ? 1.0f : 255.0f / 224.0f;
    const int cw = f.w / 2, ch = f.h / 2;
    auto pixel = [&](uint8_t *o, float y, float cb, float cr) {
        const float l = ys * (y - yo);
        cb = cs * (cb - 128.0f);
        cr = cs * (cr - 128.0f);
        o[0] = Byte(l + 1.8556f * cb);
        o[1] = Byte(l - 0.1873f * cb - 0.4681f * cr);
        o[2] = Byte(l + 1.5748f * cr);
        o[3] = 255;
    };
    Rows((UINT)h, 1, [&](UINT y0, UINT y1) {
        for (UINT y = y0; y < y1; ++y) {
            uint8_t *row = &out->bgra[(size_t)y * w * 4];
            if (factor == 1) {
                const float cy = std::clamp(((float)y + 0.5f) * 0.5f - 0.5f, 0.0f, (float)(ch - 1));
                const int r0 = (int)cy, r1 = std::min(r0 + 1, ch - 1);
                const float fy = cy - (float)r0;
                const uint8_t *top = &f.chroma[(size_t)r0 * f.w], *bottom = &f.chroma[(size_t)r1 * f.w];
                const uint8_t *luma = &f.luma[(size_t)y * f.w];
                for (int x = 0; x < w; ++x) {
                    const float cx = std::clamp(((float)x + 0.5f) * 0.5f - 0.5f, 0.0f, (float)(cw - 1));
                    const int c0 = (int)cx, c1 = std::min(c0 + 1, cw - 1);
                    const float fx = cx - (float)c0;
                    float c[2];
                    for (int k = 0; k < 2; ++k) {
                        const float a = top[c0 * 2 + k] + (top[c1 * 2 + k] - top[c0 * 2 + k]) * fx;
                        const float b = bottom[c0 * 2 + k] + (bottom[c1 * 2 + k] - bottom[c0 * 2 + k]) * fx;
                        c[k] = a + (b - a) * fy;
                    }
                    pixel(row + (size_t)x * 4, luma[x], c[0], c[1]);
                }
            } else {
                const int half = factor / 2;
                const float lumaShare = 1.0f / (float)(factor * factor), chromaShare = 1.0f / (float)(half * half);
                for (int x = 0; x < w; ++x) {
                    unsigned sum = 0, cb = 0, cr = 0;
                    for (int dy = 0; dy < factor; ++dy) {
                        const uint8_t *l = &f.luma[((size_t)y * factor + dy) * f.w + (size_t)x * factor];
                        for (int dx = 0; dx < factor; ++dx) sum += l[dx];
                    }
                    for (int dy = 0; dy < half; ++dy) {
                        const uint8_t *c = &f.chroma[((size_t)y * half + dy) * f.w + (size_t)x * half * 2];
                        for (int dx = 0; dx < half; ++dx) {
                            cb += c[dx * 2];
                            cr += c[dx * 2 + 1];
                        }
                    }
                    pixel(row + (size_t)x * 4, (float)sum * lumaShare, (float)cb * chromaShare, (float)cr * chromaShare);
                }
            }
        }
    });
}

// The largest power of two, up to 4, that a `w` x `h` picture can be cut down by before it is placed
// on a display `width` x `height` as `fit` says without being enlarged again.
int FactorFor(int w, int h, Scaling fit, UINT width, UINT height) {
    const double sx = (double)width / w, sy = (double)height / h;
    const double room = 1.0 / (fit == Scaling::Fit ? std::min(sx, sy) : std::max(sx, sy));
    int factor = 1;
    while (factor < 4 && room >= factor * 2 && w / (factor * 2) >= 2 && h / (factor * 2) >= 2) factor *= 2;
    return factor;
}

// --- The lock screen, frame by frame ----------------------------------------------------------------

// The theme's lock screen on a display of the size given: its wallpaper as it plays, and its components drawn
// over it by one SkinView each on one Direct2D device, as the logon screen's component layer does
// (overlay/src/componentlayer.cpp).
class Stage {
public:
    Stage(UINT width, UINT height) : width_(width), height_(height) {}

    // `moving`: for more than how it first comes up.
    bool Open(const Settings &settings, const std::wstring &themeId, const ThemeStore &store, bool moving, std::wstring *error) {
        theme_ = Resolve(settings, themeId, store);
        if (theme_.themeId != themeId) return *error = Error("export.error.theme"), false;
        if (moving && theme_.wallpaper && !theme_.wallpaper->builtIn && theme_.wallpaper->kind == WallpaperKind::Scene)
            return *error = Error("preview.error.scene"), false;
        if (theme_.wallpaper && !theme_.wallpaper->builtIn && theme_.wallpaper->kind == WallpaperKind::Plugin)
            return *error = Error("preview.error.plugin"), false;

        // The wallpaper: a video plays; anything else is placed once. An HDR video plays as its SDR copy where this
        // machine made one, and is shown as its still otherwise: Media Foundation cannot read hdr.mp4.
        const std::wstring video = theme_.wallpaper && !theme_.wallpaper->builtIn && theme_.wallpaper->kind == WallpaperKind::Video
                                       ? SdrVideoPath(*theme_.wallpaper)
                                       : std::wstring();
        if (!video.empty()) {
            if (!main_.Open(video)) {
                ALOG(L"preview: the video %s cannot be read", video.c_str());
                return *error = Error("preview.error.video"), false;
            }
            video_ = true;
            loop_ = main_.duration();
            crossfade_ = looping::CrossfadeSeconds(theme_.crossfade, loop_, main_.FrameSeconds());
            if (crossfade_ > 0.0 && !tail_.Open(video)) crossfade_ = 0.0;
            factor_ = FactorFor(main_.width(), main_.height(), theme_.fit, width_, height_);
        } else if (!Still(error)) {
            return false;
        }
        Layers();

        // The components, as the logon screen resolves and draws them (overlay/src/plan.cpp).
        if (!theme_.components.empty() && !Device()) return *error = Error("preview.error.draw"), false;
        GetLocalTime(&base_);
        base_.wHour = kHour;
        base_.wMinute = kMinute;
        base_.wSecond = base_.wMilliseconds = 0;
        FILETIME local{}, utc{};
        SystemTimeToFileTime(&base_, &local);
        LocalFileTimeToFileTime(&local, &utc);
        local0_ = (uint64_t)local.dwHighDateTime << 32 | local.dwLowDateTime;
        utc0_ = (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime;
        const data::Snapshot sample = data::Sample(utc0_);
        const RegionalFormat format = UserFormat();
        for (const ResolvedComponent &c : theme_.components) {
            auto view = std::make_unique<SkinView>();
            if (!view->Init(d2d_.Get())) return *error = Error("preview.error.draw"), false;
            view->SetClock([this] { return motion_; });
            view->SetSession(true, L"");
            view->SetData(sample);
            if (c.skin.format2) {
                auto instance = std::make_shared<alc::Instance>(c.skin.format2, c.values, alc::FolderImages(ComponentDir(c.component)));
                // The pictures its <picture> settings name, from the library, as the lock screen reads them
                // (resolve.h ThemeStore::LoadPicture: the library's reader, files::LoadPicture, on disk).
                // A theme shared without its pictures is drawn from settings that name none
                // (library.h WithoutPictures).
                std::shared_ptr<std::map<std::wstring, data::Picture>> chosen;
                for (const std::wstring &id : instance->pictures())
                    if (data::Picture p; store.LoadPicture(id, &p, nullptr)) {
                        if (!chosen) chosen = std::make_shared<std::map<std::wstring, data::Picture>>();
                        (*chosen)[alc::PictureValue(id)] = std::move(p);
                    }
                view->SetPictures(std::move(chosen));
                view->Set(std::move(instance), settings.clock, format);
            } else {
                view->Set(skin::Resolve(c.skin, c.values), settings.clock, format);
            }
            view->Tick(Clock(0.0), utc0_);
            views_.push_back(std::move(view));
        }
        if (!views_.empty()) {
            ComPtr<IDXGISurface> surface;
            const D2D1_BITMAP_PROPERTIES1 props =
                D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            if (FAILED(target_.As(&surface)) || FAILED(views_.front()->context()->CreateBitmapFromDxgiSurface(surface.Get(), &props, &bitmap_)))
                return *error = Error("preview.error.draw"), false;
        }
        ALOG(L"preview: theme %s, %s, %zu component(s)", themeId.c_str(),
             video_ ? Format(L"video %.3f s at %u/%u fps%s", loop_, main_.fpsNum(), main_.fpsDen(),
                             crossfade_ > 0.0 ? Format(L", crossfading over %.3f s", crossfade_).c_str() : L"").c_str()
                    : L"a still wallpaper",
             views_.size());
        return true;
    }

    // When the last panel has come in, as the logon screen brings them in.
    double Entrance() {
        double done = 0.0;
        for (double t = 0.0; t <= kClipMax; t += 0.05) {
            bool entering = false;
            for (auto &v : views_) {
                v->SetEntrance((float)t);
                entering = entering || v->Entering();
            }
            done = t;
            if (!entering) break;
        }
        for (auto &v : views_) v->SetEntrance(-1.0f);
        return done;
    }

    bool Listens() const {
        for (const auto &v : views_)
            if (v->Listens()) return true;
        return false;
    }

    // Spectra straight at `frame`'s levels, as the settings app's pictures show them.
    void Settle(const spectrum::Frame &frame) {
        for (auto &v : views_)
            if (v->Listens()) v->SettleAudio(frame);
    }

    // The screen `t` seconds after it came up, into `out`. `entering`: the panels come in as the logon
    // screen brings them in, else every one is in place. Spectra follow `audio`, when given. What moves
    // on its own is drawn as at `t` plus `ahead` seconds.
    bool Draw(double t, bool entering, const spectrum::Frame *audio, double ahead, Picture *out) {
        if (!Wallpaper(t, out)) return false;
        if (views_.empty()) return true;
        context_->UpdateSubresource(target_.Get(), 0, nullptr, out->bgra.data(), width_ * 4, 0);
        motion_ = t + ahead;
        const SYSTEMTIME local = Clock(t);
        const uint64_t utc = utc0_ + (uint64_t)std::llround(t * kTicks);
        bool ok = true;
        Picture wallpaper;  // as it is under the components, for the layers
        if (steps_.size() > 1 && pieces_.empty()) wallpaper = *out;
        for (const layers::Step &step : steps_) {
            for (size_t i = step.first; i < step.last; ++i) {
                SkinView &v = *views_[i];
                v.SetEntrance(entering ? (float)t : -1.0f);
                if (audio && v.Listens()) v.SetAudio(*audio);
                v.Tick(local, utc);
                ok = v.Draw(bitmap_.Get(), width_, height_, 0) && ok;
            }
            if (step.layer == layers::kNone) break;
            // The layer over what is drawn so far, which the next components are drawn on.
            if (!ok || !ReadBack(out)) return false;
            Rows(height_, 1, [&](UINT y0, UINT y1) {
                const size_t at = (size_t)y0 * width_, pixels = (size_t)(y1 - y0) * width_;
                if (pieces_.empty()) layers::Cover(&out->bgra[at * 4], &wallpaper.bgra[at * 4], &shapes_[(size_t)step.layer][at], pixels);
                else layers::LayOver(&out->bgra[at * 4], &pieces_[(size_t)step.layer].bgra[at * 4], pixels);
            });
            context_->UpdateSubresource(target_.Get(), 0, nullptr, out->bgra.data(), width_ * 4, 0);
        }
        return ok && ReadBack(out);
    }

    const ResolvedTheme &theme() const { return theme_; }
    bool video() const { return video_; }
    UINT32 fpsNum() const { return video_ ? main_.fpsNum() : 30; }
    UINT32 fpsDen() const { return video_ ? main_.fpsDen() : 1; }
    double loop() const { return loop_; }
    double crossfade() const { return crossfade_; }

private:
    // The local time `t` seconds into the preview.
    SYSTEMTIME Clock(double t) const {
        const uint64_t ticks = local0_ + (uint64_t)std::llround(t * kTicks);
        const FILETIME ft{(DWORD)ticks, (DWORD)(ticks >> 32)};
        SYSTEMTIME st{};
        FileTimeToSystemTime(&ft, &st);
        return st;
    }

    // What has been drawn, into `out`.
    bool ReadBack(Picture *out) {
        context_->CopyResource(staging_.Get(), target_.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
        for (UINT y = 0; y < height_; ++y) {
            uint8_t *row = &out->bgra[(size_t)y * width_ * 4];
            memcpy(row, (const uint8_t *)map.pData + (size_t)y * map.RowPitch, (size_t)width_ * 4);
            for (UINT x = 0; x < width_; ++x) row[x * 4 + 3] = 255;  // the target ignores alpha
        }
        context_->Unmap(staging_.Get(), 0);
        return true;
    }

    // The shapes of the theme's layers, placed as the wallpaper is, and the steps the stack is drawn in.
    void Layers() {
        // The picture as it is before it is placed: a frame of the video cut down by factor_, or the image.
        const UINT w = video_ ? (UINT)(main_.width() / factor_) : imageW_, h = video_ ? (UINT)(main_.height() / factor_) : imageH_;
        std::vector<size_t> over;
        std::vector<bool> there;
        if (!theme_.layers.empty() && !theme_.layers.front().own.empty()) {
            // Layers by themselves: the picture is taken apart into what lies under them and each as it lies over
            // that (parts.h).
            Parts parts;
            parts.back = std::move(image_);
            parts.whole = true;
            for (const ResolvedLayer &l : theme_.layers) {
                std::vector<files::Shape> own(l.own.size());
                files::Shape joined;
                std::wstring why;
                Picture piece;
                bool read = true;
                for (size_t i = 0; read && i < own.size(); ++i) read = files::ReadShape(l.own[i], &own[i], &why);
                if (read && layers::Join(own, &joined)) piece = PieceOf(joined, parts.back.width, parts.back.height);
                if (!piece.width) {
                    ALOG(L"preview: layer %s: %s -- drawn without it", l.id.c_str(), why.c_str());
                    continue;
                }
                over.push_back(l.over);
                parts.pieces.push_back(std::move(piece));
            }
            return InParts(parts, over);
        }
        if (theme_.wallpaper && !theme_.wallpaper->builtIn && theme_.wallpaper->kind == WallpaperKind::Scene) {
            // Its own layers: the renderer draws it in as many pieces (scenestill.h).
            std::vector<std::wstring> ids;
            for (const ResolvedLayer &l : theme_.layers) {
                ids.push_back(l.id);
                over.push_back(l.over);
            }
            const std::wstring &scene = theme_.wallpaper->scenePath;
            const std::atomic<bool> never{false};
            scenestill::Still drawn;
            std::wstring why;
            Parts parts;
            if (!ids.empty() && scenestill::Draw(scene.substr(0, scene.find_last_of(L'\\')), theme_.wallpaperValues, (int)imageW_, (int)imageH_, ids, never, &drawn, &why))
                parts = PartsOf(drawn.width, drawn.height, drawn.back, drawn.pieces);
            else if (!ids.empty()) ALOG(L"preview: the scene is drawn in one piece: %s", why.c_str());
            if (parts.pieces.size() != over.size()) over.clear();
            return InParts(parts, over);
        }
        for (const ResolvedLayer &l : theme_.layers) {
            files::Shape shape;
            std::wstring why;
            std::vector<uint8_t> placed;
            if (files::ReadShape(l.shape, &shape, &why))
                placed = PlaceShape(shape, w, h, theme_.fit, theme_.focus, width_, height_, theme_.blur);
            else ALOG(L"preview: layer %s: %s -- drawn without it", l.id.c_str(), why.c_str());
            over.push_back(l.over);
            there.push_back(!placed.empty());
            shapes_.push_back(std::move(placed));
        }
        steps_ = layers::Steps(theme_.components.size(), over, there);
    }

    // The wallpaper in parts, each piece over as many components as `over` says; none, and it stays whole.
    void InParts(const Parts &parts, std::vector<size_t> over) {
        Parts placed;
        if (!over.empty() && PlaceParts(parts, theme_.fit, theme_.focus, theme_.brightness, theme_.blur, width_, height_, {}, &placed)) {
            still_ = std::move(placed.back);
            pieces_ = std::move(placed.pieces);
        } else {
            over.clear();
        }
        steps_ = layers::Steps(theme_.components.size(), over, std::vector<bool>(over.size(), true));
    }

    // A wallpaper that does not move, placed and looked as the theme says once.
    bool Still(std::wstring *error) {
        if (!theme_.wallpaper) {
            still_.width = width_;
            still_.height = height_;
            still_.bgra.assign((size_t)width_ * height_ * 4, 0);
            for (size_t i = 3; i < still_.bgra.size(); i += 4) still_.bgra[i] = 255;
        } else if (theme_.wallpaper->builtIn) {
            still_.width = width_;
            still_.height = height_;
            still_.bgra = background::Pixels((int)width_, (int)height_);
        } else {
            Picture image;
            if (!LoadPicture(theme_.wallpaper->imagePath, 0, &image) || !PlaceWallpaper(image, theme_.fit, width_, height_, &still_, theme_.focus)) {
                ALOG(L"preview: the image %s cannot be read", theme_.wallpaper->imagePath.c_str());
                return *error = Error("export.error.picture"), false;
            }
            imageW_ = image.width;
            imageH_ = image.height;
            if (!theme_.layers.empty() && !theme_.layers.front().own.empty()) image_ = std::move(image);
        }
        Look(&still_);
        return true;
    }

    // The theme's brightness and blur, as the logon screen draws its wallpaper (pictures.cpp).
    void Look(Picture *p) const {
        ApplyBrightness(p->bgra.data(), p->bgra.size() / 4, 4, theme_.brightness);
        BlurWallpaper(p->bgra.data(), p->width, p->height, theme_.blur, {});
    }

    // The wallpaper at `t`: a still one as it is; a video at the time its loop has reached, the end
    // of the time round before fading out over the start of this one as the player shows it
    // (overlay/src/looping.h).
    bool Wallpaper(double t, Picture *out) {
        if (!video_) {
            *out = still_;
            return true;
        }
        const double period = loop_ - crossfade_;
        const double round = period > 0.0 ? looping::RoundOf(t, period) : 0.0;
        const double into = std::max(0.0, t - round * period);
        const Frame *in = main_.At(into);
        if (!in || !Converted(*in, &shown_, &shownSerial_)) return false;
        const Picture *source = &shown_;
        const double from = period > 0.0 ? looping::Outgoing(t, period, crossfade_) : 0.0;
        if (from > 0.0) {
            const Frame *end = tail_.At(period + into);
            if (end && Converted(*end, &ending_, &endingSerial_) && ending_.width == shown_.width && ending_.height == shown_.height) {
                blended_ = shown_;
                const float k = (float)from;
                for (size_t i = 0; i < blended_.bgra.size(); ++i)
                    blended_.bgra[i] = Byte(shown_.bgra[i] + (ending_.bgra[i] - shown_.bgra[i]) * k);
                source = &blended_;
            }
        }
        if (!PlaceWallpaper(*source, theme_.fit, width_, height_, out, theme_.focus)) return false;
        Look(out);
        return true;
    }

    // A decoded frame as a picture, kept while the same frame shows.
    bool Converted(const Frame &f, Picture *picture, unsigned *serial) const {
        if (*serial != f.serial || !picture->width) {
            ToBgra(f, factor_, picture);
            *serial = f.serial;
        }
        return picture->width > 0;
    }

    // A Direct3D device to draw on, and the picture's texture: on the graphics card the lock screen
    // draws on (gpu.h), else Windows' default, else WARP's.
    bool Device() {
        ComPtr<IDXGIDevice> dxgi;
        const D2D1_FACTORY_OPTIONS options{};
        if (FAILED(animelogon::gpu::DeviceForThisPerson(true, device_.ReleaseAndGetAddressOf(), context_.ReleaseAndGetAddressOf())) ||
            FAILED(device_.As(&dxgi)) ||
            FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                                     reinterpret_cast<void **>(factory_.GetAddressOf()))) ||
            FAILED(factory_->CreateDevice(dxgi.Get(), &d2d_)))
            return false;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width_;
        desc.Height = height_;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &target_))) return false;
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, &staging_));
    }

    const UINT width_, height_;
    ResolvedTheme theme_;
    bool video_ = false;
    VideoFeed main_, tail_;  // the time round on show, and the end of the one before under its start
    double loop_ = 0.0, crossfade_ = 0.0;
    int factor_ = 1;
    Picture still_, shown_, ending_, blended_;
    UINT imageW_ = 0, imageH_ = 0;              // still_'s picture before it was placed
    Picture image_;                             // that picture, when the theme's layers are by themselves
    std::vector<std::vector<uint8_t>> shapes_;  // the theme's layers', placed (PlaceShape)
    std::vector<Picture> pieces_;               // or its layers by themselves, over still_ (PlaceParts)
    std::vector<layers::Step> steps_;           // of views_
    unsigned shownSerial_ = 0, endingSerial_ = 0;

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11Texture2D> target_, staging_;
    ComPtr<ID2D1Factory1> factory_;
    ComPtr<ID2D1Device> d2d_;
    ComPtr<ID2D1Bitmap1> bitmap_;
    std::vector<std::unique_ptr<SkinView>> views_;
    double motion_ = 0.0;
    SYSTEMTIME base_{};
    uint64_t local0_ = 0, utc0_ = 0;
};

// --- The sound -------------------------------------------------------------------------------------

// The clip's sound, `frames` stereo frames at kRate: the theme's music as the logon screen plays it
// (overlay/src/audio.cpp), at the theme's volume, faded in and out. Empty when it plays none; false
// when what it plays cannot be read.
bool Sound(const Stage &stage, uint64_t frames, std::vector<int16_t> *pcm) {
    pcm->clear();
    const music::Music &m = stage.theme().music;
    if (!m.Plays()) return true;
    // A web wallpaper's sound is its page's as it plays, which the clip, showing its still, has not.
    const auto &wallpaper = stage.theme().wallpaper;
    if (m.source == music::Source::Video && wallpaper && wallpaper->kind == WallpaperKind::Web) return true;
    // Of several music files, the clip, a few seconds long, plays the first.
    const std::wstring &wav = m.source == music::Source::Video ? m.path : m.tracks.front().path;
    HANDLE file = CreateFileW(wav.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    uint8_t header[kWavHeaderBytes] = {};
    DWORD got = 0;
    const bool canonical = GetFileSizeEx(file, &size) && ReadFile(file, header, sizeof(header), &got, nullptr) &&
                           got == sizeof(header) && IsCanonicalWav(header, sizeof(header), (uint64_t)size.QuadPart);
    if (!canonical) {
        CloseHandle(file);
        return false;
    }
    looping::Sound loop;
    loop.file = ((uint64_t)size.QuadPart - kWavHeaderBytes) / 4;
    double wanted = 0.0;
    if (m.source == music::Source::Video) {
        // In step with the picture: looped at the video's length, crossfading as it does.
        loop.loop = soundloop::LoopFrames(loop.file, stage.loop(), kRate);
        wanted = stage.crossfade();
    } else {
        loop.loop = loop.file;
        wanted = m.crossfade;
    }
    const double fade = looping::CrossfadeSeconds(wanted, (double)loop.loop / kRate, 1.0 / kRate);
    loop.fade = (uint64_t)std::llround(fade * kRate);
    pcm->assign((size_t)frames * 2, 0);
    const bool read = loop.loop > loop.fade &&
                      looping::Fill(pcm->data(), frames, 0, loop, [&](uint64_t at, uint64_t count, int16_t *dst) {
                          LARGE_INTEGER where;
                          where.QuadPart = (LONGLONG)(kWavHeaderBytes + at * 4);
                          DWORD n = 0;
                          return SetFilePointerEx(file, where, nullptr, FILE_BEGIN) &&
                                 ReadFile(file, dst, (DWORD)(count * 4), &n, nullptr) && n == count * 4;
                      });
    CloseHandle(file);
    if (!read) {
        pcm->clear();
        return false;
    }
    const double in = kSoundIn * kRate, out = kSoundOut * kRate;
    for (uint64_t i = 0; i < frames; ++i) {
        double gain = m.volume;
        if (i < in) gain *= (double)i / in;
        if (frames - i < out) gain *= (double)(frames - i) / out;
        for (int c = 0; c < 2; ++c) {
            int16_t &s = (*pcm)[(size_t)i * 2 + c];
            s = (int16_t)std::clamp(std::lround(s * gain), -32768L, 32767L);
        }
    }
    return true;
}

// What the output device would be playing at `seconds`, for the spectra: the spectrum of the sound
// just before then, as the logon screen takes it of what it hears (spectrum.h).
void Heard(const std::vector<int16_t> &pcm, double seconds, spectrum::Analyzer *analyzer, std::vector<float> *mono,
           spectrum::Frame *frame) {
    const size_t want = spectrum::Analyzer::SizeFor((float)kRate);
    const size_t end = std::min(pcm.size() / 2, (size_t)(seconds * kRate));
    const size_t start = end > want ? end - want : 0;
    mono->resize(end - start);
    for (size_t i = start; i < end; ++i) (*mono)[i - start] = (pcm[i * 2] + pcm[i * 2 + 1]) / 65536.0f;
    analyzer->Run(mono->data(), mono->size(), (float)kRate, seconds, frame);
}

bool WriteFileBytes(const std::wstring &path, const void *data, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, data, (DWORD)size, &wrote, nullptr) && wrote == size;
    return CloseHandle(h) && ok;
}

// --- The cover's picture ----------------------------------------------------------------------------

// The picture as a JPEG at `quality` (0..1), its colour sampled at every pixel (`fullChroma`) or at
// every other in each direction. Empty if it cannot be encoded.
std::vector<uint8_t> Jpeg(const Picture &p, float quality, bool fullChroma) {
    std::vector<uint8_t> bgr((size_t)p.width * p.height * 3);
    for (size_t i = 0, j = 0; j < bgr.size(); i += 4, j += 3) memcpy(&bgr[j], &p.bgra[i], 3);
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, &options)))
        return {};
    PROPBAG2 names[2] = {};
    names[0].pstrName = const_cast<LPOLESTR>(L"ImageQuality");
    names[1].pstrName = const_cast<LPOLESTR>(L"JpegYCrCbSubsampling");
    VARIANT values[2];
    VariantInit(&values[0]);
    VariantInit(&values[1]);
    values[0].vt = VT_R4;
    values[0].fltVal = quality;
    values[1].vt = VT_UI1;
    values[1].bVal = (BYTE)(fullChroma ? WICJpegYCrCbSubsampling444 : WICJpegYCrCbSubsampling420);
    // An encoder that does not know the sampling option still takes the quality.
    if (FAILED(options->Write(2, names, values))) options->Write(1, names, values);
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (FAILED(frame->Initialize(options.Get())) || FAILED(frame->SetSize(p.width, p.height)) ||
        FAILED(frame->SetPixelFormat(&format)) || format != GUID_WICPixelFormat24bppBGR ||
        FAILED(frame->WritePixels(p.height, p.width * 3, (UINT)bgr.size(), bgr.data())) || FAILED(frame->Commit()) ||
        FAILED(encoder->Commit()))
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

// The picture as the cover's JPEG: the sharpest that keeps under kCoverBytes -- every pixel's own
// colour first, as text and thin lines want, then less, then lower qualities, and only then smaller.
std::vector<uint8_t> CoverJpeg(const Picture &picture) {
    struct Try {
        float quality;
        bool fullChroma;
    };
    constexpr Try kTries[] = {{0.92f, true}, {0.88f, true}, {0.90f, false}, {0.85f, false},
                              {0.80f, false}, {0.72f, false}, {0.64f, false}, {0.56f, false}};
    // Pictures as busy as noise come out of 1280 x 720 at 0.64 just under the limit; 960 x 540 is for
    // what is busier still.
    for (const UINT twelfths : {12u, 10u, 8u, 6u}) {
        Picture sized;
        const UINT width = picture.width * twelfths / 12, height = picture.height * twelfths / 12;
        if (width == picture.width) sized = picture;
        else if (!PlaceWallpaper(picture, Scaling::Stretch, width, height, &sized)) return {};
        for (const Try &t : kTries) {
            std::vector<uint8_t> bytes = Jpeg(sized, t.quality, t.fullChroma);
            if (bytes.empty()) return {};
            if (bytes.size() < kCoverBytes) {
                ALOG(L"preview: the cover is %ux%u at quality %.2f%s, %zu bytes", width, height, t.quality,
                     t.fullChroma ? L" with full colour" : L"", bytes.size());
                return bytes;
            }
        }
    }
    return {};
}

// --- The child process ---------------------------------------------------------------------------

// One argument as CommandLineToArgvW reads it back.
std::wstring Quote(const std::wstring &arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}

std::wstring ThisProgram() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
        if (!n) return L"";
        if (n < path.size()) return path.substr(0, n);
        path.resize(path.size() * 2);
    }
}

struct Owned {
    HANDLE h = nullptr;
    Owned() = default;
    explicit Owned(HANDLE handle) : h(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
    Owned(const Owned &) = delete;
    Owned &operator=(const Owned &) = delete;
    ~Owned() { Close(); }
    void Close() {
        if (h) CloseHandle(h);
        h = nullptr;
    }
};

void Say(HANDLE out, const std::string &line) {
    if (!out || out == INVALID_HANDLE_VALUE) return;
    const std::string bytes = line + "\n";
    DWORD wrote = 0;
    WriteFile(out, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr);
}

// How long a cancelled child has to stop on its own before it is ended.
constexpr DWORD kCancelGraceMs = 10000;

}  // namespace

void ToNv12(const uint8_t *bgra, UINT width, UINT height, uint8_t *nv12) {
    uint8_t *luma = nv12, *chroma = nv12 + (size_t)width * height;
    // BT.709 in 16.16 fixed point, from 0..255 R G B to the limited range.
    constexpr int kYr = 11966, kYg = 40254, kYb = 4064;        // 219/255 x 0.2126, 0.7152, 0.0722
    constexpr int kUr = -6596, kUg = -22189, kUb = 28785;      // Cb: 224/255 x (B - Y) / 1.8556
    constexpr int kVr = 28785, kVg = -26145, kVb = -2640;      // Cr: 224/255 x (R - Y) / 1.5748
    Rows(height / 2, 1, [&](UINT r0, UINT r1) {
        for (UINT r = r0; r < r1; ++r) {
            const uint8_t *top = bgra + (size_t)(r * 2) * width * 4, *bottom = top + (size_t)width * 4;
            for (UINT dy = 0; dy < 2; ++dy) {
                const uint8_t *row = dy ? bottom : top;
                uint8_t *y = luma + (size_t)(r * 2 + dy) * width;
                for (UINT x = 0; x < width; ++x) {
                    const uint8_t *p = row + (size_t)x * 4;
                    y[x] = (uint8_t)(16 + ((kYr * p[2] + kYg * p[1] + kYb * p[0] + 32768) >> 16));
                }
            }
            uint8_t *c = chroma + (size_t)r * width;
            for (UINT x = 0; x + 1 < width; x += 2) {
                const uint8_t *a = top + (size_t)x * 4, *b = bottom + (size_t)x * 4;
                const int blue = a[0] + a[4] + b[0] + b[4], green = a[1] + a[5] + b[1] + b[5], red = a[2] + a[6] + b[2] + b[6];
                // The sums are of four pixels: a quarter of each, with the rounding.
                c[x] = (uint8_t)std::clamp(128 + ((kUr * red + kUg * green + kUb * blue + 131072) >> 18), 0, 255);
                c[x + 1] = (uint8_t)std::clamp(128 + ((kVr * red + kVg * green + kVb * blue + 131072) >> 18), 0, 255);
            }
        }
    });
}

Refusal RefusalFor(const Settings &settings, const std::wstring &themeId, const ThemeStore &store) {
    const ResolvedTheme r = Resolve(settings, themeId, store);
    if (r.themeId != themeId) return Refusal::Missing;
    if (r.wallpaper && !r.wallpaper->builtIn && r.wallpaper->kind == WallpaperKind::Scene) return Refusal::Scene;
    if (r.wallpaper && !r.wallpaper->builtIn && r.wallpaper->kind == WallpaperKind::Plugin) return Refusal::Plugin;
    return Refusal::None;
}

namespace {

// Media Foundation started for as long as it lives; declared before what uses it, so that it goes last.
// mfplat.dll is delay-loaded and missing on Windows N without the Media Feature Pack, so it is looked
// for first; a video wallpaper then cannot be read, and the clip cannot be encoded.
struct MediaFoundation {
    const bool ok = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) &&
                    SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    ~MediaFoundation() {
        if (ok) MFShutdown();
    }
};

}  // namespace

Made Cover(const Settings &settings, const std::wstring &themeId, const ThemeStore &store, const std::wstring &path, bool square) {
    Made made;
    const MediaFoundation mf;
    Stage stage(square ? kSide : kWidth, square ? kSide : kHeight);
    Picture picture;
    std::vector<uint8_t> jpeg;
    if (!stage.Open(settings, themeId, store, false, &made.error)) {
        // said
    } else {
        stage.Settle(spectrum::Sample());
        // Drawn once as it comes up, then with what moves on its own settled.
        if (!stage.Draw(0.0, false, nullptr, 0.0, &picture) || !stage.Draw(0.0, false, nullptr, kSettled, &picture)) {
            made.error = Error("preview.error.draw");
        } else if ((jpeg = CoverJpeg(picture)).empty()) {
            made.error = Error("preview.error.cover");
        } else if (!WriteFileBytes(path, jpeg.data(), jpeg.size())) {
            ALOG(L"preview: %s cannot be written (%lu)", path.c_str(), GetLastError());
            made.error = i18n::Tr("export.error.write", {{L"path", path}});
        } else {
            made.ok = true;
        }
    }
    return made;
}

bool FitCover(const std::wstring &from, const std::wstring &to) {
    Picture picture;
    if (!LoadPicture(from, 0, &picture) || !picture.width || !picture.height) return false;
    // No larger than anything shows a preview.
    const UINT longest = std::max(picture.width, picture.height);
    if (longest > kWidth) {
        const UINT width = std::max(1u, (UINT)((uint64_t)picture.width * kWidth / longest));
        const UINT height = std::max(1u, (UINT)((uint64_t)picture.height * kWidth / longest));
        Picture sized;
        if (!PlaceWallpaper(picture, Scaling::Stretch, width, height, &sized)) return false;
        picture = std::move(sized);
    }
    const std::vector<uint8_t> jpeg = CoverJpeg(picture);
    return !jpeg.empty() && WriteFileBytes(to, jpeg.data(), jpeg.size());
}

Made Clip(const Settings &settings, const std::wstring &themeId, const ThemeStore &store, const std::wstring &path,
          const std::atomic<bool> &cancel, const std::function<void(double)> &progress, const ClipOptions &options) {
    Made made;
    const MediaFoundation mf;
    auto stage = std::make_unique<Stage>(kWidth, kHeight);
    if (!stage->Open(settings, themeId, store, true, &made.error)) return made;

    // A video's own rate, from 24 to 60 frames a second; 30 for anything else.
    UINT32 fpsNum = stage->fpsNum(), fpsDen = stage->fpsDen();
    const double rate = (double)fpsNum / fpsDen;
    if (rate > 60.5) fpsNum = 60, fpsDen = 1;
    else if (rate < 23.5) fpsNum = 30, fpsDen = 1;
    const double seconds = options.seconds > 0.0 ? options.seconds
                                                 : std::clamp(stage->Entrance() + kClipAfter, kClipMin, kClipMax);
    const UINT32 frames = std::max<UINT32>(1, (UINT32)std::ceil(seconds * fpsNum / fpsDen - 1e-6));
    made.seconds = (double)frames * fpsDen / fpsNum;

    std::vector<int16_t> pcm;
    if (!Sound(*stage, (uint64_t)std::llround(made.seconds * kRate), &pcm)) {
        const music::Music &m = stage->theme().music;
        ALOG(L"preview: the music %s cannot be read",
             (m.source == music::Source::File && !m.tracks.empty() ? m.tracks.front().path : m.path).c_str());
        made.error = Error("preview.error.sound");
        return made;
    }
    made.sound = !pcm.empty();
    ALOG(L"preview: a %.2f s clip, %u frames at %u/%u fps, %s", made.seconds, frames, fpsNum, fpsDen,
         made.sound ? L"with sound" : L"silent");

    const std::wstring picturePath = path + L".picture.mp4", soundPath = path + L".sound.wav";
    const bool listens = stage->Listens();
    spectrum::Analyzer analyzer;
    std::vector<float> mono;
    spectrum::Frame heard;
    Picture picture;
    bool drawn = false;
    transcode::Drawing drawing;
    drawing.width = kWidth;
    drawing.height = kHeight;
    drawing.fpsNum = fpsNum;
    drawing.fpsDen = fpsDen;
    drawing.frames = frames;
    drawing.bitrate = kClipBitrate;
    drawing.draw = [&](UINT32 index, uint8_t *nv12) {
        if (index == 0 && drawn) {
            // The processor starting again from the first frame: so does everything that moves.
            stage = std::make_unique<Stage>(kWidth, kHeight);
            std::wstring why;
            if (!stage->Open(settings, themeId, store, true, &why)) return false;
        }
        drawn = true;
        const double t = (double)index * fpsDen / fpsNum;
        if (listens) {
            if (pcm.empty()) heard = spectrum::Frame{};
            else Heard(pcm, t, &analyzer, &mono, &heard);
            heard.seconds = t;
        }
        if (!stage->Draw(t, true, listens ? &heard : nullptr, 0.0, &picture)) return false;
        ToNv12(picture.bgra.data(), kWidth, kHeight, nv12);
        return true;
    };
    const transcode::Drawn encoded = transcode::EncodeDrawing(drawing, picturePath, cancel, [&](double f) {
        if (progress) progress(0.95 * f);
    }, options.path);
    made.hardware = encoded.hardware;
    if (!encoded.ok) {
        made.cancelled = encoded.cancelled;
        made.error = encoded.drawFailed ? Error("preview.error.draw") : encoded.error;
        return made;
    }
    if (cancel.load()) {
        DeleteFileW(picturePath.c_str());
        made.cancelled = true;
        made.error = Error("error.cancelled");
        return made;
    }
    std::wstring why;
    if (made.sound) {
        const std::vector<uint8_t> wav = CanonicalWav(reinterpret_cast<const uint8_t *>(pcm.data()), pcm.size() * 2);
        const bool written = !wav.empty() && WriteFileBytes(soundPath, wav.data(), wav.size());
        const remux::Status status = written ? remux::WithSound(picturePath, soundPath, path, &why) : remux::Status::Failed;
        DeleteFileW(soundPath.c_str());
        DeleteFileW(picturePath.c_str());
        if (status != remux::Status::Ok) {
            ALOG(L"preview: the sound cannot be put with the picture: %s", why.c_str());
            made.error = Error(status == remux::Status::NoMediaFoundation ? "export.error.aac" : "preview.error.failed");
            return made;
        }
    } else if (!MoveFileExW(picturePath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        ALOG(L"preview: %s cannot be written (%lu)", path.c_str(), GetLastError());
        DeleteFileW(picturePath.c_str());
        made.error = i18n::Tr("export.error.write", {{L"path", path}});
        return made;
    }
    if (progress) progress(1.0);
    made.ok = true;
    return made;
}

void NamesIn(const std::wstring &folder, const std::wstring &name, std::wstring *cover, std::wstring *clip) {
    std::wstring stem;
    for (const wchar_t c : name) stem += (c < 0x20 || wcschr(L"\\/:*?\"<>|", c)) ? L'_' : c;
    // Windows trims the dots and spaces a name ends in.
    while (!stem.empty() && (stem.back() == L'.' || stem.back() == L' ')) stem.pop_back();
    if (stem.empty()) stem = i18n::Tr("theme.file_name");
    std::wstring base = folder;
    if (!base.empty() && base.back() != L'\\' && base.back() != L'/') base += L'\\';
    for (int n = 1;; ++n) {
        const std::wstring try_ = base + stem + (n == 1 ? std::wstring() : L" (" + std::to_wstring(n) + L")");
        *cover = try_ + L".jpg";
        *clip = try_ + L".mp4";
        if (GetFileAttributesW(cover->c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(clip->c_str()) == INVALID_FILE_ATTRIBUTES)
            return;
    }
}

Made MakeApart(const Settings &settings, const std::wstring &themeId, const std::wstring &coverPath,
               const std::wstring &clipPath, const std::atomic<bool> &cancel, const std::function<void(double)> &progress,
               const std::wstring &program, const std::wstring &root) {
    Made made;
    auto fail = [&](const std::wstring &why) {
        made.error = why.empty() ? Error("preview.error.failed") : why;
        return made;
    };
    const std::wstring exe = program.empty() ? ThisProgram() : program;
    // The child writes into a directory of its own, the settings as this window has them first.
    const std::wstring work = exporter::NewWorkDir();
    if (exe.empty() || work.empty()) return fail(Error("error.temp_dir"));
    struct Tidy {
        std::wstring dir;
        ~Tidy() { secure::RemoveTree(dir); }
    } tidy{work};
    const std::string text = ToUtf8(SerializeSettings(settings));
    const std::wstring settingsPath = work + L"\\settings.ini", cover = work + L"\\cover.jpg", clip = work + L"\\clip.mp4";
    if (!WriteFileBytes(settingsPath, text.data(), text.size())) return fail(Error("error.temp_dir"));

    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, &inherit, 0)) return fail(L"");
    Owned reader(readEnd), writer(writeEnd);
    SetHandleInformation(reader.h, HANDLE_FLAG_INHERIT, 0);
    Owned stop(CreateEventW(&inherit, TRUE, FALSE, nullptr));
    if (!stop.h) return fail(L"");

    // Only these handles go to the child, whatever else this process has open and inheritable.
    HANDLE handed[] = {writer.h, stop.h};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<uint8_t> listBytes(size);
    auto *list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(listBytes.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return fail(L"");
    const bool listed = UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handed, sizeof(handed), nullptr, nullptr);
    std::wstring command = Quote(exe) + L" " + kChildSwitch;
    for (const std::wstring &a : {std::wstring(i18n::Tag(i18n::Current())), log::Path(), root.empty() ? paths::Sandbox() : root, settingsPath, themeId,
                                  cover, clipPath.empty() ? std::wstring() : clip, std::to_wstring((unsigned long long)(uintptr_t)stop.h)})
        command += L" " + Quote(a.empty() ? L"-" : a);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = writer.h;
    si.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    const BOOL started = listed && CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                                  BELOW_NORMAL_PRIORITY_CLASS | CREATE_SUSPENDED | CREATE_NO_WINDOW |
                                                      EXTENDED_STARTUPINFO_PRESENT,
                                                  nullptr, nullptr, &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(list);
    if (!started) {
        ALOG(L"preview: the child cannot be started (%lu)", GetLastError());
        return fail(L"");
    }
    Owned process(pi.hProcess), thread(pi.hThread);
    // Ended with this process, or when this process closes the job.
    Owned job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.h || !SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
        !AssignProcessToJobObject(job.h, process.h)) {
        ALOG(L"preview: the child cannot be put in a job (%lu)", GetLastError());
        TerminateProcess(process.h, 1);
        return fail(L"");
    }
    if (cancel.load()) SetEvent(stop.h);
    ResumeThread(thread.h);
    thread.Close();
    // This process keeps no copy of what the child writes to, so the pipe ends when the child does.
    writer.Close();

    std::atomic<bool> finished{false};
    std::thread watcher([&] {
        ULONGLONG cancelledAt = 0;
        while (!finished.load()) {
            if (cancel.load() && !cancelledAt) {
                SetEvent(stop.h);
                cancelledAt = GetTickCount64();
            }
            // The cover alone is drawn in one go, which nothing stops, and leaves nothing to tidy.
            if (cancelledAt && (clipPath.empty() || GetTickCount64() - cancelledAt > kCancelGraceMs)) {
                if (!clipPath.empty()) ALOG(L"preview: the child did not stop when asked; ending it");
                TerminateJobObject(job.h, 1);
                return;
            }
            Sleep(50);
        }
    });
    bool answered = false;
    std::string pending;
    char buffer[4096];
    DWORD got = 0;
    while (ReadFile(reader.h, buffer, sizeof(buffer), &got, nullptr) && got) {
        pending.append(buffer, got);
        for (size_t end; (end = pending.find('\n')) != std::string::npos; pending.erase(0, end + 1)) {
            const std::string line = pending.substr(0, end);
            if (line.rfind("p ", 0) == 0) {
                if (progress) progress(std::clamp(std::atoi(line.c_str() + 2), 0, 1000) / 1000.0);
            } else if (line == "hw") {
                made.hardware = true;
            } else if (line == "sound") {
                made.sound = true;
            } else if (line.rfind("s ", 0) == 0) {
                made.seconds = std::atof(line.c_str() + 2);
            } else if (line == "ok") {
                made.ok = answered = true;
            } else if (line.rfind("e ", 0) == 0) {
                made.ok = false;
                made.error = FromUtf8(line.substr(2));
                answered = true;
            }
        }
    }
    WaitForSingleObject(process.h, INFINITE);
    finished = true;
    watcher.join();
    DWORD code = 0;
    GetExitCodeProcess(process.h, &code);
    if (cancel.load()) {
        made.ok = false;
        made.cancelled = true;
        made.error = Error("error.cancelled");
        return made;
    }
    if (!answered) {
        ALOG(L"preview: the child ended (exit code 0x%08lX) without a result", code);
        return fail(L"");
    }
    if (!made.ok) return fail(made.error);
    // All made: into place, the clip last.
    for (const auto &[from, to] : {std::make_pair(cover, coverPath), std::make_pair(clip, clipPath)}) {
        if (to.empty()) continue;
        if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_COPY_ALLOWED)) {
            ALOG(L"preview: %s cannot be written (%lu)", to.c_str(), GetLastError());
            DeleteFileW(coverPath.c_str());
            made.ok = false;
            return fail(i18n::Tr("export.error.write", {{L"path", to}}));
        }
    }
    return made;
}

int RunChild(const std::vector<std::wstring> &args) {
    if (args.size() != 8) return 2;
    auto value = [&](size_t i) { return args[i] == L"-" ? std::wstring() : args[i]; };
    i18n::Lang lang;
    if (i18n::FromTag(args[0], &lang)) i18n::Use(lang);
    if (!value(1).empty()) log::Open(value(1));
    if (!value(2).empty()) {
        if (!paths::IsPlainAbsolute(value(2))) return 2;
        paths::UseSandbox(value(2));
    }
    // Run by hand (to look at a preview without the window), it may have nowhere to report to and no
    // way to be cancelled.
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    long long stopValue = 0;
    const HANDLE stop = args[7] != L"-" && ParseInt(args[7], &stopValue) && stopValue > 0 ? (HANDLE)(uintptr_t)stopValue : nullptr;
    std::vector<uint8_t> bytes;
    if (!secure::ReadFileBytes(value(3), &bytes, kMaxSettingsBytes)) {
        Say(out, "e " + ToUtf8(Error("preview.error.failed")));
        return 1;
    }
    const Settings settings = ParseSettings(FromUtf8(std::string(bytes.begin(), bytes.end())));
    const std::wstring themeId = value(4), coverPath = value(5), clipPath = value(6);

    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::atomic<bool> cancel{stop && WaitForSingleObject(stop, 0) == WAIT_OBJECT_0}, quit{false};
    std::thread watcher([&] {
        while (stop && !quit.load())
            if (WaitForSingleObject(stop, 100) == WAIT_OBJECT_0) {
                cancel = true;
                return;
            }
    });
    const ULONGLONG started = GetTickCount64();
    Made made = Cover(settings, themeId, DiskStore(), coverPath, clipPath.empty());
    const double coverSeconds = (GetTickCount64() - started) / 1000.0;
    if (made.ok && !clipPath.empty()) {
        int last = -1;
        made = Clip(settings, themeId, DiskStore(), clipPath, cancel, [&](double f) {
            const int permille = (int)(std::clamp(f, 0.0, 1.0) * 1000);
            if (permille == last) return;
            last = permille;
            Say(out, "p " + std::to_string(permille));
        });
    }
    quit = true;
    watcher.join();
    if (made.ok && clipPath.empty()) {
        ALOG(L"preview: the cover made in %.1f s", coverSeconds);
        Say(out, "ok");
    } else if (made.ok) {
        ALOG(L"preview: made in %.1f s (the cover %.1f s), the clip encoded on the %s", (GetTickCount64() - started) / 1000.0,
             coverSeconds, made.hardware ? L"graphics card" : L"processor");
        if (made.hardware) Say(out, "hw");
        if (made.sound) Say(out, "sound");
        Say(out, "s " + ToUtf8(Format(L"%.3f", made.seconds)));
        Say(out, "ok");
    } else {
        std::string why = ToUtf8(made.error);
        for (char &c : why)
            if (c == 10 || c == 13) c = 32;  // one line per message
        Say(out, "e " + why);
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return made.ok ? 0 : cancel.load() ? 3 : 1;
}

}  // namespace app::themepreview
