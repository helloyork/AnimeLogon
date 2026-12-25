#include "animelogon/skinpreview.h"

#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <dxgi.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <utility>

#include "animelogon/bitmap.h"
#include "animelogon/settings.h"

using Microsoft::WRL::ComPtr;

namespace animelogon {

bool LoadPicture(const std::wstring &path, UINT maxWidth, Picture *out) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> source;
    ComPtr<IWICFormatConverter> converter;
    UINT w = 0, h = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
                                              &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h)
        return false;
    source = frame;
    if (maxWidth && w > maxWidth) {
        ComPtr<IWICBitmapScaler> scaler;
        const UINT sh = std::max<UINT>(1, (UINT)((uint64_t)h * maxWidth / w));
        if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(frame.Get(), maxWidth, sh, WICBitmapInterpolationModeHighQualityCubic)))
            return false;
        source = scaler;
        w = maxWidth;
        h = sh;
    }
    if (FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0, WICBitmapPaletteTypeCustom)))
        return false;
    if ((uint64_t)w * h > kMostPixels) return false;
    try {
        out->bgra.resize((size_t)w * h * 4);
    } catch (const std::bad_alloc &) {
        return false;
    }
    out->width = w;
    out->height = h;
    return SUCCEEDED(converter->CopyPixels(nullptr, w * 4, (UINT)out->bgra.size(), out->bgra.data()));
}

bool LoadStill(const std::wstring &path, UINT maxWidth, Picture *out) {
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    uint8_t header[bitmap::kHeaderBytes];
    LARGE_INTEGER size{};
    DWORD got = 0;
    int width = 0, height = 0;
    const bool still = GetFileSizeEx(h, &size) && ReadFile(h, header, sizeof(header), &got, nullptr) &&
                       bitmap::ReadSize(header, got, (uint64_t)size.QuadPart, &width, &height);
    CloseHandle(h);
    return still && LoadPicture(path, maxWidth, out);
}

bool SavePicture(const std::wstring &path, const Picture &picture) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    const UINT pitch = picture.width * 4;
    return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
           SUCCEEDED(wic->CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
           SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
           SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
           SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
           SUCCEEDED(frame->SetSize(picture.width, picture.height)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
           format == GUID_WICPixelFormat32bppBGRA &&
           SUCCEEDED(frame->WritePixels(picture.height, pitch, pitch * picture.height,
                                        const_cast<BYTE *>(picture.bgra.data()))) &&
           SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

bool SkinPreview::Ready() {
    // Each picture is set up from the start, so one drawn after the card went away or another was
    // chosen only needs a device again.
    if (shared_ && shared_->Stale()) shared_.reset();
    if (shared_) return true;
    if (failed_) return false;
    shared_ = SharedPreviewDevice();
    if (shared_ && !view_.Init(shared_->d2d.Get())) shared_.reset();
    failed_ = !shared_;
    return !failed_;
}

bool LivePreview::Ready() {
    if (shared_) return !shared_->Stale();
    if (failed_) return false;
    shared_ = SharedPreviewDevice();
    if (shared_ && !view_.Init(shared_->d2d.Get())) shared_.reset();
    failed_ = !shared_;
    if (failed_) return false;
    // What moves is drawn at the rate's steps of the performance counter, and holds where it was at
    // kFpsStill, as the logon screen's component layer draws it (overlay/src/componentlayer.cpp).
    view_.SetClock([this] { return Clock(); });
    // Animated images show their poster, as in every other preview: they are not among what makes a
    // panel be drawn from frames (skin::MovesOnItsOwn).
    view_.SetPosters(true);
    return true;
}

double LivePreview::Clock() const {
    if (rate_ == kFpsStill) return heldAt_;
    static const double frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return (double)f.QuadPart;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    const double now = (double)c.QuadPart / frequency;
    return rate_ > 0 ? std::floor(now * rate_) / rate_ : now;
}

void LivePreview::SetRate(int fps) {
    // It stops where it was last drawn.
    if (fps == kFpsStill && rate_ != kFpsStill) heldAt_ = Clock();
    rate_ = fps;
}

void LivePreview::Show(const skin::Resolved &skin, const ClockStyle &style, const RegionalFormat &format) {
    if (!Ready()) return;
    view_.SetPart(0);
    view_.Set(skin, style, format);
    shown_ = true;
    given_ = false;
}

void LivePreview::Show(const skin::PreviewPlacement &placement, int part, bool locked, const std::wstring &user,
                       const ClockStyle &style, const RegionalFormat &format) {
    if (!Ready() || !placement.instance) return;
    view_.SetPart(part);
    view_.SetSession(locked, locked ? user : L"");
    // Before it is first evaluated, so that a picture it shows is there from the start.
    view_.SetPictures(placement.pictures, placement.samples);
    view_.Set(placement.instance, style, format, false);
    if (placement.store) view_.SetStore(*placement.store);
    shown_ = true;
    given_ = false;
}

bool LivePreview::Draw(const data::Snapshot &data, const spectrum::Frame &audio, UINT width, UINT height, Picture *out,
                       RECT *where, bool *same, RECT *patch) {
    if (!Step(data, audio, width, height, same, patch)) return false;
    if (same && *same) return true;
    *where = lastWhere_;
    if (!patch || IsRectEmpty(patch)) {
        *out = last_;
        return true;
    }
    out->width = (UINT)(patch->right - patch->left);
    out->height = (UINT)(patch->bottom - patch->top);
    out->bgra.resize((size_t)out->width * out->height * 4);
    for (UINT y = 0; y < out->height; ++y)
        memcpy(out->bgra.data() + (size_t)y * out->width * 4, last_.bgra.data() + (((size_t)patch->top + y) * last_.width + patch->left) * 4,
               (size_t)out->width * 4);
    return true;
}

bool LivePreview::Step(const data::Snapshot &data, const spectrum::Frame &audio, UINT width, UINT height, bool *same, RECT *patch) {
    if (same) *same = false;
    if (patch) *patch = RECT{};
    if (!width || !height || !shown_ || !Ready()) return false;
    const bool resized = !target_ || width != width_ || height != height_;
    if (resized) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<IDXGISurface> surface;
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        target_.Reset();
        staging_.Reset();
        bitmap_.Reset();
        D3D11_TEXTURE2D_DESC read = desc;
        read.BindFlags = 0;
        read.Usage = D3D11_USAGE_STAGING;
        read.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(shared_->device->CreateTexture2D(&desc, nullptr, &target_)) || FAILED(target_.As(&surface)) ||
            FAILED(shared_->device->CreateTexture2D(&read, nullptr, &staging_)) ||
            FAILED(view_.context()->CreateBitmapFromDxgiSurface(surface.Get(), &props, &bitmap_))) {
            target_.Reset();
            staging_.Reset();
            bitmap_.Reset();
            return false;
        }
        width_ = width;
        height_ = height;
    }
    view_.SetData(data);
    view_.SetAudio(audio);
    view_.Tick();
    // Nothing it reads changed and nothing in it moves: the frame given last is still right.
    const bool moving = rate_ != kFpsStill && (view_.Moving() || view_.Animating());
    if (same && given_ && !resized && !moving && !moving_ && view_.Version() == version_) {
        *same = true;
        return true;
    }
    ID2D1DeviceContext *dc = view_.context();
    dc->SetTarget(bitmap_.Get());
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    const HRESULT cleared = dc->EndDraw();
    dc->SetTarget(nullptr);
    D2D1_RECT_F reach{};
    if (FAILED(cleared) || !view_.Draw(bitmap_.Get(), width, height, 0)) return false;
    // Drawing moves it on: whether it still moves, and what it shows, are as of this frame.
    moving_ = rate_ != kFpsStill && (view_.Moving() || view_.Animating());
    version_ = view_.Version();
    glasses_ = view_.Glasses(0);
    const bool known = given_;
    given_ = false;
    // Only the part the skin can touch is read back; none at all when it draws nothing just now (a
    // panel its condition hides), which is a frame like any other: an empty one.
    LONG left = 0, top = 0, right = 0, bottom = 0;
    if (view_.Reach(0, &reach)) {
        left = std::clamp((LONG)std::floor(reach.left), 0L, (LONG)width);
        top = std::clamp((LONG)std::floor(reach.top), 0L, (LONG)height);
        right = std::clamp((LONG)std::ceil(reach.right), left, (LONG)width);
        bottom = std::clamp((LONG)std::ceil(reach.bottom), top, (LONG)height);
    }
    if (right - left < 1 || bottom - top < 1) {
        last_ = Picture{};
        lastWhere_ = RECT{};
        given_ = true;
        return true;
    }
    const D3D11_BOX box{(UINT)left, (UINT)top, 0, (UINT)right, (UINT)bottom, 1};
    shared_->context->CopySubresourceRegion(staging_.Get(), 0, 0, 0, 0, target_.Get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(shared_->context->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
    Picture &frame = next_;
    frame.width = (UINT)(right - left);
    frame.height = (UINT)(bottom - top);
    frame.bgra.resize((size_t)frame.width * frame.height * 4);
    for (UINT y = 0; y < frame.height; ++y)
        memcpy(frame.bgra.data() + (size_t)y * frame.width * 4, (const uint8_t *)map.pData + (size_t)y * map.RowPitch,
               (size_t)frame.width * 4);
    shared_->context->Unmap(staging_.Get(), 0);
    const RECT at{left, top, right, bottom};

    // Told apart from the frame given last, where it is where that was: the rows that differ, and
    // in them the columns. A panel that moves only in a corner (a blinking dot in a large viewfinder,
    // the label of a record) then costs the page only that corner.
    if (known && (same || patch) && EqualRect(&at, &lastWhere_) && last_.width == frame.width && last_.height == frame.height) {
        const size_t row = (size_t)frame.width * 4;
        LONG y0 = -1, y1 = -1;
        for (LONG y = 0; y < (LONG)frame.height; ++y)
            if (memcmp(frame.bgra.data() + y * row, last_.bgra.data() + y * row, row) != 0) {
                if (y0 < 0) y0 = y;
                y1 = y + 1;
            }
        if (y0 < 0 && same) {
            // Moving, but drawn the same as before (a record's plain label turning): nothing to give.
            given_ = true;
            *same = true;
            return true;
        }
        if (y0 >= 0 && patch) {
            LONG x0 = (LONG)frame.width, x1 = 0;
            for (LONG y = y0; y < y1; ++y) {
                const uint32_t *a = reinterpret_cast<const uint32_t *>(frame.bgra.data() + y * row);
                const uint32_t *b = reinterpret_cast<const uint32_t *>(last_.bgra.data() + y * row);
                LONG l = 0, r = (LONG)frame.width;
                while (l < r && a[l] == b[l]) ++l;
                while (r > l && a[r - 1] == b[r - 1]) --r;
                if (l < r) x0 = std::min(x0, l), x1 = std::max(x1, r);
            }
            // Only where the part is well short of the whole: past that, the whole is as cheap.
            if ((uint64_t)(x1 - x0) * (y1 - y0) * 5 <= (uint64_t)frame.width * frame.height * 3) *patch = RECT{x0, y0, x1, y1};
        }
    }
    std::swap(last_, next_);
    lastWhere_ = at;
    given_ = true;
    return true;
}

bool SkinPreview::Render(const Picture &background, const skin::Resolved &skin, const ClockStyle &style,
                         const RegionalFormat &format, const SYSTEMTIME &now, Picture *out,
                         std::vector<SkinView::Bound> *bounds, bool transparent, const data::Snapshot *data,
                         const spectrum::Frame *audio) {
    return Finish(background, [&](SkinView &v) { v.Set(skin, style, format); }, now, out, bounds, transparent, data, audio);
}

bool SkinPreview::Render(const Picture &background, const std::shared_ptr<const alc::Instance> &instance, bool locked,
                         const ClockStyle &style, const RegionalFormat &format, const SYSTEMTIME &now, Picture *out,
                         std::vector<SkinView::Bound> *bounds, bool transparent, const data::Snapshot *data,
                         const spectrum::Frame *audio, const expr::Value *store) {
    return Finish(
        background,
        [&](SkinView &v) {
            v.SetSession(locked, locked ? user_ : L"");
            // Before it is first evaluated, so that a picture it shows is there from the start.
            v.SetPictures(pictures_, samples_);
            v.Set(instance, style, format);
            if (store) v.SetStore(*store);
            v.SetScript(script_);
        },
        now, out, bounds, transparent, data, audio);
}

bool SkinPreview::Finish(const Picture &background, const std::function<void(SkinView &)> &set, const SYSTEMTIME &now,
                         Picture *out, std::vector<SkinView::Bound> *bounds, bool transparent,
                         const data::Snapshot *data, const spectrum::Frame *audio) {
    glasses_.clear();
    if (!background.width || !background.height || !Ready()) return false;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = background.width;
    desc.Height = background.height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    const D3D11_SUBRESOURCE_DATA init{background.bgra.data(), background.width * 4, 0};
    ComPtr<ID3D11Texture2D> target, staging;
    ComPtr<IDXGISurface> surface;
    ComPtr<ID2D1Bitmap1> bitmap;
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, transparent ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE));
    if (FAILED(shared_->device->CreateTexture2D(&desc, &init, &target)) || FAILED(target.As(&surface)) ||
        FAILED(view_.context()->CreateBitmapFromDxgiSurface(surface.Get(), &props, &bitmap)))
        return false;
    view_.SetPosters(!moving_);
    if (moving_) {
        // What moves begins at the clock's 0 -- an animated image's segment, an <animate> -- and is
        // drawn as it is `motion_` seconds later: drawn once at 0, the background put back, then again.
        shown_ = 0.0;
        view_.SetClock([this] { return shown_; });
    }
    set(view_);
    view_.SetData(data ? *data : data::Snapshot{});
    view_.SettleAudio(audio ? *audio : spectrum::Sample());
    // Setting the component evaluated it at the clock's time without its data; shown at `now` with
    // them, it is as it first shows then, not easing there.
    view_.Restart();
    view_.Tick(now);
    if (moving_) {
        if (!view_.Draw(bitmap.Get(), background.width, background.height, 0)) return false;
        shared_->context->UpdateSubresource(target.Get(), 0, nullptr, background.bgra.data(), background.width * 4, 0);
        shown_ = motion_;
    }
    if (!view_.Draw(bitmap.Get(), background.width, background.height, 0)) return false;
    if (bounds) *bounds = view_.Bounds(0);
    glasses_ = view_.Glasses(0);

    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(shared_->device->CreateTexture2D(&desc, nullptr, &staging))) return false;
    shared_->context->CopyResource(staging.Get(), target.Get());
    if (FAILED(shared_->context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
    out->width = background.width;
    out->height = background.height;
    out->bgra.resize((size_t)out->width * out->height * 4);
    for (UINT y = 0; y < out->height; ++y) {
        uint8_t *row = out->bgra.data() + (size_t)y * out->width * 4;
        memcpy(row, (const uint8_t *)map.pData + (size_t)y * map.RowPitch, (size_t)out->width * 4);
        if (!transparent)
            for (UINT x = 0; x < out->width; ++x) row[x * 4 + 3] = 0xFF;  // the target ignores alpha
    }
    shared_->context->Unmap(staging.Get(), 0);
    return true;
}

}  // namespace animelogon
