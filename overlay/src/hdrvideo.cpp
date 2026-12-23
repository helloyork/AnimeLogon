#include "hdrvideo.h"

#include <algorithm>
#include <cmath>

#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "looping.h"

using Microsoft::WRL::ComPtr;
namespace ipc = animelogon::video::ipc;

namespace {

// Frames copied out of the children and not yet shown, besides the one on show.
constexpr size_t kSlots = 4;

}  // namespace

HdrVideo::Source::~Source() {
    host.Stop(1000);
    if (file != INVALID_HANDLE_VALUE && file) CloseHandle(file);
}

HdrVideo::~HdrVideo() {
    // The end's child first, then the start's: each Stop waits for its child a moment.
    tail_.reset();
    main_.reset();
}

float HdrVideo::SourcePeak(const ipc::Stream &s) {
    if (s.transfer == ipc::kTransferHlg) return 1000.0f;
    if (s.mastering && s.maxLuminance > 0 && s.maxLuminance <= 10000) return s.maxLuminance;
    if (s.lightLevel && s.maxCll > 0 && s.maxCll <= 10000) return (float)s.maxCll;
    return 1000.0f;
}

bool HdrVideo::Start(Source &s, double from, double to, std::wstring *why) {
    s.file = animelogon::secure::OpenPlainFile(path_, why);
    if (!s.file || s.file == INVALID_HANDLE_VALUE) {
        s.file = INVALID_HANDLE_VALUE;
        return false;
    }
    animelogon::video::Options o;
    o.file = s.file;
    o.loop = true;
    o.from = from;
    o.to = to;
    o.memory = memory_;
    // Made aside: while Windows starts it can take seconds over the child's sandbox, and the thread that draws
    // the logon screen and answers its keys is not to wait for that.
    o.aside = true;
    return s.host.Start(device_.Get(), o, why);
}

bool HdrVideo::MakeSlots(Source &s) {
    s.slots.assign(kSlots, Slot{});
    for (Slot &slot : s.slots) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = (UINT)width_;
        d.Height = (UINT)height_;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_P010;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        v.Texture2D.MipLevels = 1;
        if (FAILED(device_->CreateTexture2D(&d, nullptr, &slot.texture))) return false;
        // The two planes, as NV12's are read: 10 bits in the top of each 16.
        v.Format = DXGI_FORMAT_R16_UNORM;
        if (FAILED(device_->CreateShaderResourceView(slot.texture.Get(), &v, &slot.luma))) return false;
        v.Format = DXGI_FORMAT_R16G16_UNORM;
        if (FAILED(device_->CreateShaderResourceView(slot.texture.Get(), &v, &slot.chroma))) return false;
    }
    return true;
}

bool HdrVideo::Begin(const std::wstring &path, ID3D11Device *device, double crossfadeSeconds, const VideoPlayer::Said &said, DWORD withinMs,
                     std::wstring *why) {
    path_ = path;
    device_ = device;
    device_->GetImmediateContext(&context_);
    transfer_ = said.transfer;
    memory_ = animelogon::video::MemoryFor((uint32_t)std::max(said.width, 0), (uint32_t)std::max(said.height, 0));
    crossfadeAsked_ = crossfadeSeconds;
    main_ = std::make_unique<Source>();
    if (!Start(*main_, 0, 0, why)) return false;
    begun_ = GetTickCount64();
    within_ = withinMs;
    opening_ = true;
    return true;
}

bool HdrVideo::Open(const std::wstring &path, ID3D11Device *device, double crossfadeSeconds, const VideoPlayer::Said &said, DWORD waitMs,
                    std::wstring *why) {
    if (!Begin(path, device, crossfadeSeconds, said, waitMs, why)) return false;
    // The child is made in some tens of milliseconds, reads the headers and decodes the first frame: some 250 ms
    // in all, or it ends at once where the card does not decode the stream.
    for (Tend(); opening_; Tend()) Sleep(5);
    if (failed_ && why) *why = failure_;
    return !failed_;
}

void HdrVideo::Tend() {
    if (!opening_) return;
    std::wstring said;
    const animelogon::video::Host::Step step = main_->host.Open(&said);
    if (step == animelogon::video::Host::Step::Waiting) {
        if (GetTickCount64() - begun_ < within_) return;
        said = (main_->host.Arriving() ? L"video.exe was still being started after " : L"video.exe said nothing within ") +
               std::to_wstring(within_) + L" ms";
        // Not there yet, or stuck so that it would not leave when asked either: let go of now, and not waited
        // for by the thread that draws the screen and answers its keys. One still being made is ended once it
        // is there, without having run.
        main_->host.Stop(0);
    } else if (step == animelogon::video::Host::Step::Opened && Opened(&said)) {
        opening_ = false;
        return;
    }
    opening_ = false;
    failed_ = true;
    failure_ = said;
}

bool HdrVideo::Opened(std::wstring *why) {
    // After video.exe's word: a card that decodes the video at all draws from what it decodes into.
    UINT support = 0;
    if (FAILED(device_->CheckFormatSupport(DXGI_FORMAT_P010, &support)) || !(support & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE)) {
        if (why) *why = L"the graphics card cannot draw from P010 textures";
        return false;
    }
    const ipc::Stream &s = main_->host.Stream();
    width_ = (int)s.width;
    height_ = (int)s.height;
    if (s.frameRate > 1 && s.frameRate < 1000) frameSeconds_ = 1.0 / s.frameRate;
    duration_ = s.duration;
    if (s.transfer == ipc::kTransferPq) transfer_ = VideoPlayer::kPq;
    else if (s.transfer == ipc::kTransferHlg) transfer_ = VideoPlayer::kHlg;
    fullRange_ = s.range == ipc::kRangeFull;
    peak_ = SourcePeak(s);
    if (!MakeSlots(*main_)) {
        if (why) *why = L"cannot make frame textures for " + std::to_wstring(width_) + L"x" + std::to_wstring(height_);
        return false;
    }
    main_->opened = true;
    main_->host.SetMost(Most(1.0 / frameSeconds_, turns_));
    ALOG(L"video: %s, %dx%d, %.3f fps, %.3f s, %s by %s in video.exe (%lu), %s, %s range, source peak %.0f nits, open %llu ms after it was asked for",
         path_.c_str(), width_, height_, 1.0 / frameSeconds_, duration_, s.codec == ipc::kAv1 ? L"AV1" : L"VP9", s.decoder,
         main_->host.ProcessId(), transfer_ == VideoPlayer::kHlg ? L"HLG" : L"PQ", fullRange_ ? L"full" : L"limited", peak_,
         GetTickCount64() - begun_);
    period_ = duration_;
    const double crossfadeSeconds = crossfadeAsked_;
    if (crossfadeSeconds > 0.0) {
        crossfade_ = duration_ > 0 ? looping::CrossfadeSeconds(crossfadeSeconds, duration_, frameSeconds_) : 0.0;
        if (crossfade_ > 0.0) {
            // Each time round ends where the end of the file, played under the next by a second child, begins.
            period_ = duration_ - crossfade_;
            main_->host.SetRange(0, period_);
            tail_ = std::make_unique<Source>();
            std::wstring said;
            if (!Start(*tail_, period_, 0, &said)) {
                ALOG(L"video: the end of the loop could not be started (%s) -- it loops with a cut", said.c_str());
                tail_.reset();
                crossfade_ = 0;
                period_ = duration_;
                main_->host.SetRange(0, 0);
            } else {
                ALOG(L"video: each time round lasts %.3f s, its last %.3f s crossfading into the next", period_, crossfade_);
            }
        } else {
            ALOG(L"video: a %.3f s loop cannot crossfade over %.3f s -- it loops with a cut", duration_, crossfadeSeconds);
        }
    }
    return true;
}

double HdrVideo::Period() const { return period_; }

double HdrVideo::Most(double frameRate, double turns) {
    // Two frames a turn leave one up to this much faster enough to catch up with.
    constexpr double kWellFaster = 1.25;
    return turns > 0 && frameRate > turns * kWellFaster ? turns : 0;
}

void HdrVideo::SetTurns(double aSecond) {
    if (aSecond == turns_) return;
    turns_ = aSecond;
    if (main_ && main_->opened) main_->host.SetMost(Most(1.0 / frameSeconds_, turns_));
    if (tail_ && tail_->opened) tail_->host.SetMost(Most(1.0 / frameSeconds_, turns_));
}

void HdrVideo::Take(Source &s) {
    for (;;) {
        // A free slot: neither queued nor on show.
        size_t free = SIZE_MAX;
        for (size_t i = 0; i < s.slots.size() && free == SIZE_MAX; ++i)
            if ((int)i != s.shown && std::find(s.queued.begin(), s.queued.end(), i) == s.queued.end()) free = i;
        if (free == SIZE_MAX) return;
        ComPtr<ID3D11Texture2D> texture;
        ipc::Frame f;
        if (!s.host.Acquire(0, &texture, &f)) return;
        // A frame of a later time round: the length of one, where the file did not say it, is known now.
        if (f.loop > 0 && !s.looped) {
            s.looped = true;
            if (period_ <= 0) period_ = std::max(s.newest, 0.0) + frameSeconds_;
        }
        if (f.loop == 0) s.newest = std::max(s.newest, f.seconds);
        const double period = period_ > 0 ? period_ : 0;
        Slot &slot = s.slots[free];
        slot.time = f.loop * period + (std::isfinite(f.seconds) ? f.seconds : 0);
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        const D3D11_BOX box{0, 0, 0, std::min<UINT>(d.Width, (UINT)width_), std::min<UINT>(d.Height, (UINT)height_), 1};
        context_->CopySubresourceRegion(slot.texture.Get(), 0, 0, 0, 0, texture.Get(), 0, &box);
        s.host.Release();
        s.queued.push_back(free);
    }
}

bool HdrVideo::Latest(Source &s, double t, VideoPlayer::Frame *frame, bool *changed, bool hold) {
    *changed = false;
    Take(s);
    // The newest queued frame that is due; older ones are let go.
    size_t pick = SIZE_MAX;
    for (size_t i = 0; i < s.queued.size(); ++i) {
        if (s.slots[s.queued[i]].time <= t + frameSeconds_ * 0.25) pick = i;
        else break;
    }
    if (pick == SIZE_MAX && s.shown < 0 && !s.queued.empty()) pick = 0;  // the first frame at once
    if (pick != SIZE_MAX) {
        if (hold && s.shown >= 0) {
            // Held: the frame on show stays; those due before the newest are let go, the newest waits.
            s.queued.erase(s.queued.begin(), s.queued.begin() + (ptrdiff_t)pick);
        } else {
            s.shown = (int)s.queued[pick];
            s.queued.erase(s.queued.begin(), s.queued.begin() + (ptrdiff_t)pick + 1);
            *changed = true;
        }
        Take(s);
    }
    if (s.shown < 0) return false;
    const Slot &slot = s.slots[(size_t)s.shown];
    frame->luma = slot.luma.Get();
    frame->chroma = slot.chroma.Get();
    frame->uMax = frame->vMax = 1.0f;
    frame->time = slot.time;
    frame->fullRange = fullRange_;
    frame->hdr = transfer_;
    frame->sourcePeak = peak_;
    return true;
}

bool HdrVideo::FrameAt(double t, VideoPlayer::Frame *frame, bool *changed, bool hold) {
    *changed = false;
    if (!main_ || failed_) return false;
    Tend();
    if (opening_ || failed_) return false;
    const DWORD code = main_->host.ExitCode();
    if (code != STILL_ACTIVE) {
        // It loops for ever: whatever ended it, it is over.
        const std::wstring said = main_->host.Error();
        failure_ = L"video.exe " + animelogon::video::ExitMeaning(code) + (said.empty() ? L"" : L": " + said);
        failed_ = true;
        ALOG(L"video: %s: %s", path_.c_str(), failure_.c_str());
        return false;
    }
    if (tail_ && !tailReady_) {
        std::wstring said;
        const animelogon::video::Host::Step step = tail_->host.Open(&said);
        if (step == animelogon::video::Host::Step::Opened && tail_->host.Stream().width == (uint32_t)width_ &&
            tail_->host.Stream().height == (uint32_t)height_ && MakeSlots(*tail_)) {
            tail_->opened = tailReady_ = true;
            tail_->host.SetMost(Most(1.0 / frameSeconds_, turns_));
        } else if (step != animelogon::video::Host::Step::Waiting) {
            ALOG(L"video: the end of the loop could not be opened (%s) -- it loops with a cut", said.c_str());
            tail_.reset();
            // Before the first seam the time rounds can still be the whole file's.
            if (!main_->looped) {
                crossfade_ = 0;
                period_ = duration_;
                main_->host.SetRange(0, 0);
            }
        }
    }
    if (tail_ && tailReady_ && tail_->host.ExitCode() != STILL_ACTIVE) {
        ALOG(L"video: the end of the loop stopped (%s) -- the loop cuts from now on",
             animelogon::video::ExitMeaning(tail_->host.ExitCode()).c_str());
        tail_.reset();
        tailReady_ = false;
    }
    if (!Latest(*main_, t, frame, changed, hold)) return false;
    frame->from = 0.0f;
    frame->fromLuma = frame->fromChroma = nullptr;
    frame->fromTime = 0.0;
    const double period = Period();
    const double at = hold ? lastAt_ : std::max(t, frame->time);
    if (!hold) lastAt_ = at;
    const float from = crossfade_ > 0.0 && tailReady_ && period > 0 ? (float)looping::Outgoing(at, period, crossfade_) : 0.0f;
    if (from > 0.0f) {
        VideoPlayer::Frame end;
        bool fresh = false;
        // Only a frame of this overlap: the end's child may have fallen behind.
        const double seam = looping::RoundOf(at, period) * period;
        if (Latest(*tail_, at, &end, &fresh, hold) && end.time >= seam - frameSeconds_ * 0.5) {
            frame->from = from;
            frame->fromLuma = end.luma;
            frame->fromChroma = end.chroma;
            frame->fromUMax = end.uMax;
            frame->fromVMax = end.vMax;
            frame->fromTime = end.time;
        }
    } else if (tail_ && tailReady_) {
        // Between overlaps, the end's frames wait in its slots for the next.
        Take(*tail_);
    }
    if (frame->from != lastFrom_) *changed = true;
    lastFrom_ = frame->from;
    return true;
}
