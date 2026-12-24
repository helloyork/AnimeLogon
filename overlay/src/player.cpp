#include "player.h"

#include <mfapi.h>
#include <mferror.h>
#include <propvarutil.h>

#include <algorithm>
#include <cmath>

#include "animelogon/log.h"
#include "animelogon/text.h"
#include "hdrvideo.h"
#include "looping.h"
#include "nv12.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr size_t kSlots = 5;
// How many reads Open makes on the software path before leaving the first frame to Decode.
constexpr int kFirstReads = 16;

bool Aperture(IMFMediaType *type, GUID key, UINT32 *w, UINT32 *h) {
    MFVideoArea area{};
    UINT32 size = 0;
    if (FAILED(type->GetBlob(key, reinterpret_cast<UINT8 *>(&area), sizeof(area), &size)) || size < sizeof(area))
        return false;
    if (area.Area.cx <= 0 || area.Area.cy <= 0) return false;
    *w = (UINT32)area.Area.cx;
    *h = (UINT32)area.Area.cy;
    return true;
}

// What an output type says about the frames in it.
struct Shape {
    UINT32 allocW = 0, allocH = 0;   // as decoded, padding included
    int displayW = 0, displayH = 0;  // the visible part
    LONG stride = 0;
    double frameSeconds = 0.0;       // 0 when the type does not say
};

Shape ShapeOf(IMFMediaType *type) {
    Shape s;
    MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &s.allocW, &s.allocH);
    UINT32 w = s.allocW, h = s.allocH;
    if (!Aperture(type, MF_MT_MINIMUM_DISPLAY_APERTURE, &w, &h)) Aperture(type, MF_MT_GEOMETRIC_APERTURE, &w, &h);
    s.displayW = (int)(w <= s.allocW ? w : s.allocW);
    s.displayH = (int)(h <= s.allocH ? h : s.allocH);
    UINT32 num = 0, den = 0;
    if (SUCCEEDED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &num, &den)) && num && den)
        s.frameSeconds = (double)den / (double)num;
    UINT32 stride = 0;
    s.stride = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? (LONG)stride : (LONG)s.allocW;
    return s;
}

}  // namespace

VideoPlayer::VideoPlayer() = default;
VideoPlayer::~VideoPlayer() { Close(); }

bool VideoPlayer::OpenHdr(const std::wstring &path, ID3D11Device *device, double crossfadeSeconds, const Said &said, DWORD waitMs,
                          std::wstring *why) {
    Close();
    auto hdr = std::make_unique<HdrVideo>();
    if (!hdr->Open(path, device, crossfadeSeconds, said, waitMs, why)) return false;
    hdr_ = std::move(hdr);
    return true;
}

bool VideoPlayer::BeginHdr(const std::wstring &path, ID3D11Device *device, double crossfadeSeconds, const Said &said, DWORD withinMs,
                           std::wstring *why) {
    Close();
    auto hdr = std::make_unique<HdrVideo>();
    if (!hdr->Begin(path, device, crossfadeSeconds, said, withinMs, why)) return false;
    hdr_ = std::move(hdr);
    return true;
}

VideoPlayer::Arrival VideoPlayer::Arrive() {
    if (!hdr_) return failed() ? Arrival::Failed : Arrival::Open;
    return hdr_->Arrive() ? Arrival::Opening : hdr_->opened() ? Arrival::Open : Arrival::Failed;
}

int VideoPlayer::width() const { return hdr_ ? hdr_->width() : displayW_; }
int VideoPlayer::height() const { return hdr_ ? hdr_->height() : displayH_; }
double VideoPlayer::frameSeconds() const { return hdr_ ? hdr_->frameSeconds() : frameSeconds_; }
double VideoPlayer::durationSeconds() const { return hdr_ ? hdr_->durationSeconds() : duration_; }
double VideoPlayer::crossfadeSeconds() const { return hdr_ ? hdr_->crossfadeSeconds() : crossfade_; }
bool VideoPlayer::failed() const { return hdr_ ? hdr_->failed() : failed_.load(); }
std::wstring VideoPlayer::failure() const {
    if (hdr_) return hdr_->failure();
    return failed() ? failure_ : std::wstring();
}

bool VideoPlayer::CreateReader(bool hardware) {
    reader_.Reset();
    ComPtr<IMFAttributes> attrs;
    if (FAILED(MFCreateAttributes(&attrs, 4))) return false;
    if (hardware) {
        attrs->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, manager_.Get());
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    } else {
        attrs->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, TRUE);
    }
    HRESULT hr = MFCreateSourceReaderFromURL(path_.c_str(), attrs.Get(), &reader_);
    if (FAILED(hr)) {
        ALOG(L"video: cannot open %s (0x%08X)", path_.c_str(), hr);
        return false;
    }
    reader_->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    reader_->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
    ComPtr<IMFMediaType> want;
    MFCreateMediaType(&want);
    want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    want->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    hr = reader_->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, want.Get());
    if (FAILED(hr)) {
        ALOG(L"video: no NV12 output (0x%08X, %s)", hr, hardware ? L"hardware" : L"software");
        reader_.Reset();
        return false;
    }
    ComPtr<IMFMediaType> got;
    if (FAILED(reader_->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &got))) return false;
    fullRange_ = FullRange(reader_.Get());
    return Adopt(got.Get());
}

bool VideoPlayer::Adopt(IMFMediaType *type) {
    const Shape s = ShapeOf(type);
    allocW_ = s.allocW;
    allocH_ = s.allocH;
    displayW_ = s.displayW;
    displayH_ = s.displayH;
    stride_ = s.stride;
    if (s.frameSeconds > 0.0) frameSeconds_ = s.frameSeconds;
    return allocW_ >= 2 && allocH_ >= 2 && allocW_ <= 8192 && allocH_ <= 8192;
}

bool VideoPlayer::Fits(IMFMediaType *type) const {
    const Shape s = ShapeOf(type);
    return s.allocW == allocW_ && s.allocH == allocH_ && s.stride == stride_ && s.displayW == displayW_ &&
           s.displayH == displayH_;
}

bool VideoPlayer::ReadFirst() {
    for (int i = 0; i < kFirstReads; ++i) {
        ReadResult r;
        r.hr = reader_->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &r.flags, &r.ts, &r.sample);
        if (SUCCEEDED(r.hr) && (r.flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) {
            ComPtr<IMFMediaType> type;
            if (FAILED(reader_->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type)) ||
                !Adopt(type.Get())) {
                ALOG(L"video: the decoder's output type cannot be shown (%ux%u)", allocW_, allocH_);
                return false;
            }
            r.flags &= ~(DWORD)MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED;
        }
        // A frame, the end, or an error: Decode takes it from here as if it had read it itself.
        if (FAILED(r.hr) || r.sample || (r.flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
            first_ = std::move(r);
            haveFirst_ = true;
            return true;
        }
    }
    return true;  // nothing yet: Decode reads on
}

bool VideoPlayer::CreateSlots() {
    slots_.assign(kSlots, Slot{});
    for (Slot &s : slots_) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = allocW_;
        d.Height = allocH_;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        v.Texture2D.MipLevels = 1;
        if (hardware_) {
            d.Format = DXGI_FORMAT_NV12;
            if (FAILED(device_->CreateTexture2D(&d, nullptr, &s.nv12))) return false;
            v.Format = DXGI_FORMAT_R8_UNORM;
            if (FAILED(device_->CreateShaderResourceView(s.nv12.Get(), &v, &s.lumaView))) return false;
            v.Format = DXGI_FORMAT_R8G8_UNORM;
            if (FAILED(device_->CreateShaderResourceView(s.nv12.Get(), &v, &s.chromaView))) return false;
        } else {
            d.Format = DXGI_FORMAT_R8_UNORM;
            if (FAILED(device_->CreateTexture2D(&d, nullptr, &s.y))) return false;
            d.Width = allocW_ / 2;
            d.Height = allocH_ / 2;
            d.Format = DXGI_FORMAT_R8G8_UNORM;
            if (FAILED(device_->CreateTexture2D(&d, nullptr, &s.uv))) return false;
            if (FAILED(device_->CreateShaderResourceView(s.y.Get(), nullptr, &s.lumaView))) return false;
            if (FAILED(device_->CreateShaderResourceView(s.uv.Get(), nullptr, &s.chromaView))) return false;
        }
    }
    return true;
}

bool VideoPlayer::Open(const std::wstring &path, ID3D11Device *device, IMFDXGIDeviceManager *manager,
                       double crossfadeSeconds) {
    Close();
    if (!Prepare(path, device, manager, L"")) return false;
    range_ = Range{};
    crossfade_ = 0.0;
    if (crossfadeSeconds > 0.0) {
        crossfade_ = firstTs_ >= 0 ? looping::CrossfadeSeconds(crossfadeSeconds, duration_, frameSeconds_) : 0.0;
        if (crossfade_ > 0.0) {
            // Each time round ends where the end of the file, played under the next, begins.
            const double period = duration_ - crossfade_;
            range_ = {0.0, period, period};
            ALOG(L"video: each time round lasts %.3f s, its last %.3f s crossfading into the next", period, crossfade_);
        } else {
            ALOG(L"video: a %.3f s loop%s cannot crossfade over %.3f s -- it loops with a cut", duration_,
                 duration_ > 0.0 ? L"" : L" (the file does not say how long it is)", crossfadeSeconds);
        }
    }
    Start();
    if (crossfade_ > 0.0) {
        // Off this thread: the first frame does not wait for a second decoder. The first overlap is a
        // whole time round away.
        const double period = range_.period;
        ComPtr<ID3D11Device> d = device_;
        ComPtr<IMFDXGIDeviceManager> m = manager_;
        opener_ = std::thread([this, path, d, m, period] {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            auto tail = std::make_unique<VideoPlayer>();
            if (tail->Prepare(path, d.Get(), m.Get(), L" -- the end of each time round, for its crossfade") &&
                tail->firstTs_ >= 0) {
                tail->range_ = {period, 0.0, period};
                tail->Start();
                tail_ = std::move(tail);
                tailReady_ = true;
            } else {
                ALOG(L"video: the end of the loop could not be opened -- it loops with a cut");
            }
            if (com == S_OK || com == S_FALSE) CoUninitialize();
        });
    }
    return true;
}

bool VideoPlayer::Prepare(const std::wstring &path, ID3D11Device *device, IMFDXGIDeviceManager *manager,
                          const wchar_t *log) {
    path_ = path;
    device_ = device;
    device_->GetImmediateContext(&context_);
    manager_ = manager;

    // Hardware decoding needs NV12 textures the shader can read.
    UINT support = 0;
    const bool nv12Sampling = SUCCEEDED(device_->CheckFormatSupport(DXGI_FORMAT_NV12, &support)) &&
                              (support & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE);
    hardware_ = false;
    firstTs_ = -1;
    if (manager_ && nv12Sampling && CreateReader(true)) {
        // Decide from what the decoder actually hands back.
        DWORD flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        if (SUCCEEDED(reader_->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts,
                                          &sample)) &&
            sample) {
            ComPtr<IMFMediaBuffer> buffer;
            ComPtr<IMFDXGIBuffer> dxgi;
            hardware_ = SUCCEEDED(sample->GetBufferByIndex(0, &buffer)) && SUCCEEDED(buffer.As(&dxgi));
            if (hardware_) firstTs_ = ts;
        }
        if (hardware_) {
            PROPVARIANT start;
            InitPropVariantFromInt64(0, &start);
            hardware_ = SUCCEEDED(reader_->SetCurrentPosition(GUID_NULL, start));
            PropVariantClear(&start);
        }
    }
    // A software decoder settles its output type only on the first frame -- 1080 lines come out as
    // 1088, the picture's 1080 the visible part -- and announces the change with that frame. It
    // is read here, so the slots are made for what really arrives; they are never remade while
    // the presenter may be drawing from one.
    if (!hardware_ && (!CreateReader(false) || !ReadFirst())) return false;
    if (!hardware_ && haveFirst_ && first_.sample) firstTs_ = first_.ts;
    if (!CreateSlots()) {
        ALOG(L"video: cannot create frame textures for %ux%u", allocW_, allocH_);
        return false;
    }
    duration_ = 0.0;
    PROPVARIANT length;
    PropVariantInit(&length);
    if (SUCCEEDED(reader_->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &length)) &&
        length.vt == VT_UI8)
        duration_ = (double)length.uhVal.QuadPart / 1e7;
    PropVariantClear(&length);
    ALOG(L"video: %s, %dx%d (%ux%u allocated), %.3f fps, %.3f s, %s decoding%s", path_.c_str(), displayW_, displayH_,
         allocW_, allocH_, 1.0 / frameSeconds_, duration_, hardware_ ? L"hardware" : L"software", log);
    return true;
}

void VideoPlayer::Start() {
    stop_ = false;
    failed_ = false;
    failure_.clear();
    thread_ = std::thread([this] { Decode(); });
}

void VideoPlayer::SeekTo(double from) {
    // A little before it, so that the key frame found is never past it; the frames up to it are
    // passed over as they come (Decode).
    const LONGLONG at = from > 0.0 ? std::max<LONGLONG>(0, firstTs_ + (LONGLONG)((from - frameSeconds_ * 0.5) * 1e7)) : 0;
    PROPVARIANT start;
    InitPropVariantFromInt64(at, &start);
    reader_->SetCurrentPosition(GUID_NULL, start);
    PropVariantClear(&start);
}

void VideoPlayer::Close() {
    hdr_.reset();
    // The end of the loop first: its opener may still be reading its first frame.
    if (opener_.joinable()) opener_.join();
    tailReady_ = false;
    if (tail_) tail_->Close();
    tail_.reset();
    crossfade_ = 0.0;
    lastFrom_ = 0.0f;
    lastAt_ = 0.0;
    {
        std::lock_guard<std::mutex> l(lock_);
        stop_ = true;
    }
    space_.notify_all();
    if (thread_.joinable()) thread_.join();
    first_ = ReadResult{};
    haveFirst_ = false;
    reader_.Reset();
    slots_.clear();
    readIndex_ = 0;
    queued_ = 0;
    shown_ = -1;
    context_.Reset();
    device_.Reset();
    manager_.Reset();
}

bool VideoPlayer::Store(IMFSample *sample, Slot &slot) {
    ComPtr<IMFMediaBuffer> buffer;
    if (hardware_) {
        ComPtr<IMFDXGIBuffer> dxgi;
        ComPtr<ID3D11Texture2D> texture;
        UINT sub = 0;
        if (FAILED(sample->GetBufferByIndex(0, &buffer)) || FAILED(buffer.As(&dxgi)) ||
            FAILED(dxgi->GetResource(IID_PPV_ARGS(&texture))) || FAILED(dxgi->GetSubresourceIndex(&sub)))
            return false;
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        D3D11_BOX box{0, 0, 0, allocW_ < d.Width ? allocW_ : d.Width, allocH_ < d.Height ? allocH_ : d.Height, 1};
        context_->CopySubresourceRegion(slot.nv12.Get(), 0, 0, 0, 0, texture.Get(), sub, &box);
        return true;
    }
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return false;
    Nv12Lock lock;
    if (!lock.Lock(buffer.Get(), allocH_, stride_)) return false;
    context_->UpdateSubresource(slot.y.Get(), 0, nullptr, lock.luma(), (UINT)lock.pitch(), 0);
    context_->UpdateSubresource(slot.uv.Get(), 0, nullptr, lock.chroma(), (UINT)lock.pitch(), 0);
    return true;
}

void VideoPlayer::Fail(const std::wstring &why) {
    ALOG(L"video: %s", why.c_str());
    failure_ = why;
    failed_ = true;
}

void VideoPlayer::Decode() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // Time round k is stamped from k times the loop's length on: the timeline goes on rather than
    // starting again.
    double loopBase = 0.0, loopLength = range_.period;
    LONGLONG first = firstTs_, last = -1;
    int consecutiveEmpty = 0;
    bool stored = false;
    // The next time round: from where the range starts, a time round later on the clock.
    auto nextRound = [&] {
        if (loopLength <= 0.0) {
            loopLength = (double)(last - first) / 1e7 + frameSeconds_;
            // Its sound track loops at the length the file gives; a picture that loops at
            // another drifts from it a little every time round.
            if (duration_ > 0.0 && std::fabs(loopLength - duration_) > 0.001)
                ALOG(L"video: one loop of the frames is %.3f s, the file says %.3f s", loopLength, duration_);
        }
        loopBase += loopLength;
        SeekTo(range_.from);
    };
    if (range_.from > 0.0) {
        // A range that starts partway: the first frame Open read is not one of its.
        first_ = ReadResult{};
        haveFirst_ = false;
        SeekTo(range_.from);
    }
    for (;;) {
        size_t target = 0;
        {
            std::unique_lock<std::mutex> l(lock_);
            space_.wait(l, [&] {
                const size_t held = shown_ >= 0 ? 1 : 0;
                return stop_.load() || queued_ + held < slots_.size();
            });
            if (stop_) break;
            target = (readIndex_ + queued_) % slots_.size();
        }
        ReadResult r;
        if (haveFirst_) {
            r = std::move(first_);
            haveFirst_ = false;
        } else {
            r.hr = reader_->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &r.flags, &r.ts,
                                       &r.sample);
        }
        if (FAILED(r.hr) || (r.flags & MF_SOURCE_READERF_ERROR)) {
            Fail(animelogon::Format(L"decoding failed (0x%08X)", r.hr));
            break;
        }
        if (r.flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (!stored || ++consecutiveEmpty > 2) {
                Fail(L"the file has no frames to loop");
                break;
            }
            nextRound();
            continue;
        }
        if (r.flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            // On the software path a type announced again without a change in size, pitch or
            // visible part goes on into the same slots. Anything else is another stream, which the
            // slots -- one perhaps on the screen right now -- do not fit. On the hardware path the
            // slots were made from the type before the decoder's first frame, so there every
            // announcement ends playback.
            ComPtr<IMFMediaType> type;
            if (hardware_ || FAILED(reader_->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type)) ||
                !Fits(type.Get())) {
                Fail(L"the stream changed format mid-file");
                break;
            }
        }
        if (!r.sample) continue;
        if (first < 0) first = r.ts;
        const double into = (double)(r.ts - first) / 1e7;  // seconds into the file
        // Before the range's start: the seek found the key frame before it.
        if (into < range_.from - frameSeconds_ * 0.5) continue;
        // Past its end: the next time round has started, its first frame from the range's start.
        if (range_.to > 0.0 && into >= range_.to - frameSeconds_ * 0.5) {
            nextRound();
            continue;
        }
        consecutiveEmpty = 0;
        stored = true;
        if (loopLength <= 0.0 && r.ts > last) last = r.ts;
        if (!Store(r.sample.Get(), slots_[target])) {
            Fail(L"a decoded frame could not be stored");
            break;
        }
        std::lock_guard<std::mutex> l(lock_);
        slots_[target].pts = loopBase + into;
        slots_[target].ready = true;
        ++queued_;
    }
    if (com == S_OK || com == S_FALSE) CoUninitialize();
}

bool VideoPlayer::FrameAt(double t, Frame *frame, bool *changed, bool hold) {
    if (hdr_) return hdr_->FrameAt(t, frame, changed, hold);
    if (!Latest(t, frame, changed, hold)) return false;
    // In an overlap, the end of the time round before shows under this one, fading out.
    frame->from = 0.0f;
    frame->fromLuma = frame->fromChroma = nullptr;
    frame->fromTime = 0.0;
    const double period = range_.period;
    // A frame is shown from a little before it is due, so the time may still be short of the seam
    // while the next time round's first frame is already on show: the overlap goes by that frame.
    // Held, the blend stays as it was last drawn.
    const double at = hold ? lastAt_ : std::max(t, frame->time);
    if (!hold) lastAt_ = at;
    const float from = crossfade_ > 0.0 && tailReady_ ? (float)looping::Outgoing(at, period, crossfade_) : 0.0f;
    if (from > 0.0f) {
        Frame end;
        bool fresh = false;
        // Only a frame of this overlap: the end decoder may have fallen behind, its last one shown
        // from the time round before.
        const double seam = looping::RoundOf(at, period) * period;
        if (tail_->Latest(at, &end, &fresh, hold) && end.time >= seam - frameSeconds_ * 0.5) {
            frame->from = from;
            frame->fromLuma = end.luma;
            frame->fromChroma = end.chroma;
            frame->fromUMax = end.uMax;
            frame->fromVMax = end.vMax;
            frame->fromTime = end.time;
        }
    }
    // While the two blend every picture is new; and once more as the end leaves.
    if (frame->from != lastFrom_) *changed = true;
    lastFrom_ = frame->from;
    return true;
}

void VideoPlayer::SetTurns(double aSecond) {
    if (hdr_) hdr_->SetTurns(aSecond);
}

bool VideoPlayer::Latest(double t, Frame *frame, bool *changed, bool hold) {
    *changed = false;
    std::lock_guard<std::mutex> l(lock_);
    if (slots_.empty()) return false;
    // The newest queued frame that is due. Older ones are skipped.
    size_t pick = SIZE_MAX;
    for (size_t i = 0; i < queued_; ++i) {
        const size_t index = (readIndex_ + i) % slots_.size();
        if (slots_[index].pts <= t + frameSeconds_ * 0.25) pick = i;
        else break;
    }
    if (pick == SIZE_MAX && shown_ < 0 && queued_ > 0) pick = 0;  // show the first frame at once
    if (pick != SIZE_MAX && pick > 0 && hold && shown_ >= 0) {
        // Held: the frame on show stays, and the due frames before the newest are let go so the
        // decoder keeps going; the newest waits at the head of the queue. The decoder writes behind
        // the queue and leaves alone the slot just before it, which it takes to be the one on show:
        // the slot on show moves there, in place of the last of those let go.
        const size_t last = (readIndex_ + pick - 1) % slots_.size();
        std::swap(slots_[(size_t)shown_], slots_[last]);
        shown_ = (int)last;
        readIndex_ = (last + 1) % slots_.size();
        queued_ -= pick;
        space_.notify_one();
    } else if (pick != SIZE_MAX && !(hold && shown_ >= 0)) {
        shown_ = (int)((readIndex_ + pick) % slots_.size());
        readIndex_ = (size_t)shown_ + 1;
        if (readIndex_ == slots_.size()) readIndex_ = 0;
        queued_ -= pick + 1;
        *changed = true;
        space_.notify_one();
    }
    if (shown_ < 0) return false;
    const Slot &s = slots_[(size_t)shown_];
    frame->fullRange = fullRange_;
    frame->hdr = kSdr;
    frame->sourcePeak = 0.0f;
    frame->luma = s.lumaView.Get();
    frame->chroma = s.chromaView.Get();
    frame->uMax = (float)displayW_ / (float)allocW_;
    frame->vMax = (float)displayH_ / (float)allocH_;
    frame->time = s.pts;
    return true;
}
