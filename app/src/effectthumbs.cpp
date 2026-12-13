#include "effectthumbs.h"

#include <objbase.h>
#include <timeapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "animelogon/log.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenelive.h"

#include "projectfolder.h"

#pragma comment(lib, "winmm.lib")

using Microsoft::WRL::ComPtr;
using namespace animelogon;
namespace sd = animelogon::scenedraft;

namespace app::effectthumbs {
namespace {

// The most kept for a project: some sixty thumbnails of the usual size.
constexpr size_t kMaxKeptBytes = 48u << 20;
// A frame that has not come by then will not come.
constexpr ULONGLONG kFrameGiveUpMs = 10000;

// The newest frame of the moment `inputs` is at, once the renderer has drawn it.
bool Await(scene::Live &live, const scene::Inputs &inputs, scene::LiveFrame *frame, std::wstring *why) {
    for (const ULONGLONG began = GetTickCount64();;) {
        if (live.Frame(inputs, false, frame, why) && frame->current && frame->inputs.data.time == inputs.data.time) return true;
        if (live.Failed(why)) return false;
        if (*why = live.Refused(); !why->empty()) return false;
        if (GetTickCount64() - began > kFrameGiveUpMs) {
            *why = L"no frame in 10 seconds";
            return false;
        }
        Sleep(1);
    }
}

}  // namespace

bool ValidKey(const std::wstring &key) {
    return !key.empty() && key.size() <= 80 &&
           std::all_of(key.begin(), key.end(), [](wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'-'; });
}

sd::PixelsRef Smaller(const sd::PixelsRef &pixels, int side) {
    if (!pixels || pixels->format == sd::Format::Rig || side < 1) return pixels;
    const int longer = std::max(pixels->width, pixels->height);
    if (longer <= side) return pixels;
    const double by = (double)side / longer;
    auto out = std::make_shared<sd::Pixels>();
    out->format = pixels->format;
    out->width = std::max(1, (int)std::lround(pixels->width * by));
    out->height = std::max(1, (int)std::lround(pixels->height * by));
    const int each = sd::BytesPerPixel(pixels->format);
    out->bytes.resize((size_t)out->width * out->height * each);
    // Each pixel the mean of the pixels whose middles it covers, the colours by how opaque they are, so that
    // what lies round a cut-out figure does not darken its edge.
    std::vector<uint64_t> sum((size_t)out->width * 5);
    for (int y = 0; y < out->height; ++y) {
        const int y0 = (int)((int64_t)y * pixels->height / out->height), y1 = std::max(y0 + 1, (int)((int64_t)(y + 1) * pixels->height / out->height));
        std::fill(sum.begin(), sum.end(), 0);
        for (int x = 0; x < out->width; ++x) {
            const int x0 = (int)((int64_t)x * pixels->width / out->width), x1 = std::max(x0 + 1, (int)((int64_t)(x + 1) * pixels->width / out->width));
            uint64_t *s = &sum[(size_t)x * 5];
            for (int v = y0; v < y1; ++v) {
                const uint8_t *row = &pixels->bytes[((size_t)v * pixels->width) * each];
                for (int u = x0; u < x1; ++u) {
                    const uint8_t *p = row + (size_t)u * each;
                    if (each == 1) {
                        s[0] += p[0];
                    } else {
                        const unsigned a = p[3];
                        s[0] += (uint64_t)p[0] * a;
                        s[1] += (uint64_t)p[1] * a;
                        s[2] += (uint64_t)p[2] * a;
                        s[3] += a;
                    }
                    ++s[4];
                }
            }
            uint8_t *to = &out->bytes[((size_t)y * out->width + x) * each];
            if (each == 1) {
                to[0] = (uint8_t)(s[0] / s[4]);
            } else {
                for (int c = 0; c < 3; ++c) to[c] = s[3] ? (uint8_t)std::min<uint64_t>(255, (s[c] + s[3] / 2) / s[3]) : 0;
                to[3] = (uint8_t)((s[3] + s[4] / 2) / s[4]);
            }
        }
    }
    return out;
}

std::vector<uint8_t> Jpeg(const uint8_t *bgra, int width, int height) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    // WIC's JPEG encoder takes 24 bits a pixel.
    std::vector<uint8_t> bgr((size_t)width * height * 3);
    for (size_t i = 0, n = (size_t)width * height; i < n; ++i) std::memcpy(&bgr[i * 3], &bgra[i * 4], 3);
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (width <= 0 || height <= 0 || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) || FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, &options)))
        return {};
    PROPBAG2 quality{};
    quality.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
    VARIANT value;
    VariantInit(&value);
    value.vt = VT_R4;
    value.fltVal = 0.88f;
    options->Write(1, &quality, &value);
    if (FAILED(frame->Initialize(options.Get())) || FAILED(frame->SetSize(width, height)) || FAILED(frame->SetPixelFormat(&format)) ||
        format != GUID_WICPixelFormat24bppBGR || FAILED(frame->WritePixels(height, width * 3, (UINT)bgr.size(), bgr.data())) ||
        FAILED(frame->Commit()) || FAILED(encoder->Commit()))
        return {};
    STATSTG stat{};
    HGLOBAL memory = nullptr;
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || FAILED(GetHGlobalFromStream(stream.Get(), &memory))) return {};
    std::vector<uint8_t> out((size_t)stat.cbSize.QuadPart);
    const void *bytes = GlobalLock(memory);
    if (!bytes) return {};
    std::memcpy(out.data(), bytes, out.size());
    GlobalUnlock(memory);
    return out;
}

Maker::Maker(HWND window, UINT message) : window_(window), message_(message), thread_([this] { Loop(); }) {}

Maker::~Maker() {
    {
        std::lock_guard<std::mutex> lock(m_);
        stop_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    thread_.join();
}

void Maker::Ask(std::shared_ptr<const Batch> batch) {
    bool told = false;
    {
        std::lock_guard<std::mutex> lock(m_);
        if (batch->project != project_) {
            kept_.clear();
            keptOrder_.clear();
            keptBytes_ = 0;
            project_ = batch->project;
        }
        queue_.clear();
        for (size_t i = 0; i < batch->asks.size(); ++i) {
            if (const auto it = kept_.find(batch->asks[i].key); it != kept_.end()) {
                made_.push_back({batch->asks[i].key, true, batch->asks[i].frames, 0, L""});
                told = true;
            } else {
                queue_.push_back({batch, i});
            }
        }
    }
    cv_.notify_all();
    if (told) PostMessageW(window_, message_, 0, 0);
}

std::vector<Made> Maker::Take() {
    std::lock_guard<std::mutex> lock(m_);
    std::vector<Made> out;
    out.swap(made_);
    return out;
}

std::shared_ptr<const std::vector<uint8_t>> Maker::Kept(const std::wstring &key) const {
    std::lock_guard<std::mutex> lock(m_);
    const auto it = kept_.find(key);
    return it == kept_.end() ? nullptr : it->second;
}

void Maker::Forget() {
    std::lock_guard<std::mutex> lock(m_);
    queue_.clear();
    kept_.clear();
    keptOrder_.clear();
    keptBytes_ = 0;
    project_.clear();
}

size_t Maker::KeptBytes() const {
    std::lock_guard<std::mutex> lock(m_);
    return keptBytes_;
}

void Maker::Keep(const std::wstring &key, std::shared_ptr<const std::vector<uint8_t>> jpeg) {
    std::lock_guard<std::mutex> lock(m_);
    if (const auto it = kept_.find(key); it != kept_.end()) {
        keptBytes_ -= it->second->size();
        keptOrder_.erase(std::find(keptOrder_.begin(), keptOrder_.end(), key));
    }
    keptBytes_ += jpeg->size();
    kept_[key] = std::move(jpeg);
    keptOrder_.push_back(key);
    while (keptBytes_ > kMaxKeptBytes && keptOrder_.size() > 1) {
        const auto old = kept_.find(keptOrder_.front());
        keptBytes_ -= old->second->size();
        kept_.erase(old);
        keptOrder_.pop_front();
    }
}

void Maker::Loop() {
    // For WIC.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(m_);
            const auto ready = [&] { return stop_ || !queue_.empty(); };
            // With a renderer, only for a while: then it goes, and the picture with it.
            if (live_ ? !cv_.wait_for(lock, std::chrono::milliseconds(kIdleMs), ready) : (cv_.wait(lock, ready), false)) {
                lock.unlock();
                ALOG(L"effect thumbnails: the renderer goes, after %llu s with nothing to draw", (unsigned long long)(kIdleMs / 1000));
                live_.reset();
                process_ = 0;
                pictures_.clear();
                continue;
            }
            if (stop_) break;
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        Made made = Draw(job);
        {
            std::lock_guard<std::mutex> lock(m_);
            made_.push_back(std::move(made));
        }
        PostMessageW(window_, message_, 0, 0);
    }
    live_.reset();
    if (SUCCEEDED(com)) CoUninitialize();
}

const Maker::Shrunk *Maker::Picture(const Batch &batch, const std::wstring &name, std::wstring *why) {
    if (batch.project != picturesOf_) {
        pictures_.clear();
        picturesOf_ = batch.project;
    }
    const int side = std::clamp(batch.side, 16, kMaxSide);
    const std::wstring key = name + L"@" + std::to_wstring(side);
    if (const auto it = pictures_.find(key); it != pictures_.end()) return &it->second;
    Shrunk shrunk;
    shrunk.pixels = Smaller(batch.picture ? batch.picture(name) : nullptr, side);
    if (!shrunk.pixels || shrunk.pixels->format != sd::Format::Color) {
        *why = L"the picture cannot be read";
        return nullptr;
    }
    shrunk.name = project::NameOf(*shrunk.pixels);
    // A few: the picture of the layer selected, and the background's.
    if (pictures_.size() >= 4) pictures_.clear();
    return &(pictures_[key] = std::move(shrunk));
}

Made Maker::Draw(const Job &job) {
    const Batch &batch = *job.batch;
    const effectthumbs::Ask &ask = batch.asks[job.at];
    Made made;
    made.key = ask.key;
    const ULONGLONG began = GetTickCount64();
    const int frames = std::clamp(ask.frames, 1, kMaxFrames), width = std::clamp(batch.width, 16, kMaxWidth), height = std::clamp(batch.height, 16, kMaxHeight);
    if (!ValidKey(ask.key) || !std::isfinite(ask.from) || !std::isfinite(ask.step)) {
        made.why = L"it is not asked for as it can be";
        return made;
    }
    // One the renderer would refuse is refused here, without it.
    scenegraph::Document document;
    if (!scenegraph::Parse(ask.document, scenegraph::Mode::Package, &document, &made.why)) return made;
    sd::State state;
    state.document = ask.document;
    sd::PixelsRef picture;
    std::wstring pictureName;
    std::map<std::wstring, sd::PixelsRef> pixels;  // by their names
    if (ask.document.find("id=\"picture\"") != std::string::npos) {
        const Shrunk *shrunk = Picture(batch, ask.picture, &made.why);
        if (!shrunk) return made;
        picture = shrunk->pixels;
        pictureName = shrunk->name;
        state.pixels[L"picture"] = pictureName;
        pixels[pictureName] = picture;
    }
    if (batch.sprite && ask.document.find("id=\"sprite\"") != std::string::npos) {
        const std::wstring name = project::NameOf(*batch.sprite);
        state.pixels[L"sprite"] = name;
        pixels[name] = batch.sprite;
    }
    const std::vector<sd::PixelsRef> worn = ask.worn ? ask.worn() : std::vector<sd::PixelsRef>();
    for (size_t i = 0; i < worn.size(); ++i) {
        if (!worn[i]) continue;
        const std::wstring name = project::NameOf(*worn[i]);
        state.pixels[L"worn-" + std::to_wstring(i + 1)] = name;
        pixels[name] = worn[i];
    }
    const sd::Source source = [pixels](const std::wstring &name) {
        const auto it = pixels.find(name);
        return it == pixels.end() ? nullptr : it->second;
    };
    if (live_ && (liveWidth_ != width || liveHeight_ != height)) live_.reset();
    if (!live_) {
        live_ = std::make_unique<scene::Live>();
        if (!live_->Open(state, source, width, height, &made.why, RenderQuality::High)) {
            live_.reset();
            process_ = 0;
            return made;
        }
        liveWidth_ = width;
        liveHeight_ = height;
        process_ = live_->ProcessId();
    } else if (!live_->Update(state, source, &made.why)) {
        return made;
    }
    std::vector<uint8_t> strip((size_t)width * height * 4 * frames);
    scene::LiveFrame frame;
    // A frame is there a millisecond or two after it is asked for, but each look for it would wait for the system's
    // next tick, 15.6 ms away, two of them a frame: the ticks come every millisecond while the frames are drawn.
    struct Ticks {
        const bool fine = timeBeginPeriod(1) == TIMERR_NOERROR;
        ~Ticks() { if (fine) timeEndPeriod(1); }
    } ticks;
    for (int i = 0; i < frames; ++i) {
        scene::Inputs inputs;
        inputs.data.time = ask.from + ask.step * i;
        if (!Await(*live_, inputs, &frame, &made.why)) {
            // Gone or stuck: another is started for the next.
            if (live_->Failed(&made.why)) {
                live_.reset();
                process_ = 0;
            }
            return made;
        }
        if (frame.width != width || frame.height != height || frame.bgra.size() != (size_t)width * height * 4) {
            made.why = L"the frame is not of the size asked for";
            return made;
        }
        std::memcpy(&strip[(size_t)width * height * 4 * i], frame.bgra.data(), frame.bgra.size());
    }
    auto jpeg = std::make_shared<std::vector<uint8_t>>(Jpeg(strip.data(), width, height * frames));
    if (jpeg->empty()) {
        made.why = L"the frames cannot be encoded";
        return made;
    }
    Keep(ask.key, std::move(jpeg));
    made.ok = true;
    made.frames = frames;
    made.ms = (double)(GetTickCount64() - began);
    return made;
}

}  // namespace app::effectthumbs
