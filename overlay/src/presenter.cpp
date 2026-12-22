#include "presenter.h"

#include <d2d1_1helper.h>
#include <d3d10.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>

#include <cstring>
#include <mutex>
#include <new>
#include <thread>

#include "animelogon/files.h"
#include "animelogon/gpulost.h"
#include "animelogon/layers.h"
#include "animelogon/log.h"
#include "animelogon/text.h"
#include "animelogon/blur.h"
#include "componentlayer.h"
#include "composepace.h"
#include "gpublur.h"
#include "layout.h"
#include "light_pqstill.h"
#include "light_toscrgb.h"
#include "picture.h"
#include "video_cover.h"
#include "video_ps.h"
#include "video_throughcover.h"
#include "video_throughshape.h"
#include "video_under.h"
#include "video_vs.h"
#include "video_withshape.h"

using Microsoft::WRL::ComPtr;

namespace {

struct Params {
    float scale[2];
    float offset[2];
    float uvMax[2];
    float dim;
    float source;  // 0 black, 1 the video, 2 a picture: the still, an image wallpaper or the gradient
    // A picture: how much of the scene shows over it. The video: how much of its outgoing frame shows
    // under it, where its loop crossfades, with that frame's visible part.
    float mix;
    float fromUvMax[2];
    float fullRange;  // the video's samples span 0-255

    float liveScale[2], liveOffset[2];
    // An HDR video's frame (VideoPlayer::Frame::hdr), its brightest, and the display's Target (displaylight.h).
    float hdr;
    float sourcePeak;
    float white, peak;
    // The video: how much of its still, the picture, lies over the frame (Presenter::Picture::stillOver).
    float stillMix;
    float unused[3];
};
static_assert(sizeof(Params) % 16 == 0, "constant buffer size");

// video.hlsl's cbuffer Layer.
struct LayerParams {
    float scale[2];
    float offset[2];
    float liveScale[2];
    float liveOffset[2];
    float of[animelogon::pluginipc::kLayerSlots]{}, above[animelogon::pluginipc::kLayerSlots]{};
    float coverMix = 0, unused[3]{};
};
static_assert(sizeof(LayerParams) % 16 == 0, "constant buffer size");

// light.hlsl's cbuffer Light.
struct LightParams {
    float gain = 1.0f, unused[3]{};
    float at[2]{}, unused2[2]{};
};
static_assert(sizeof(LightParams) % 16 == 0, "constant buffer size");

// What Under takes off a picture.
// light.hlsl's Still: an HDR still's peak, and the display's SDR white and peak, nits.
struct StillParams {
    float peak = 0.0f, white = 0.0f, shown = 0.0f, unused = 0.0f;
};
static_assert(sizeof(StillParams) % 16 == 0, "constant buffer size");

struct OwnParams {
    float placed[animelogon::layers::kMaxDivisions][4]{};
    float count = 0, pad[3]{};
};

// The shader resources video.hlsl reads: t0 and t1 the video's planes, t2 a picture, t3 a scene over it,
// t4 and t5 the planes of the video's outgoing frame where its loop crossfades, t6 a layer's shape, t7 to t10
// layers by themselves, t11 and t12 the covers of a plugin's still, t13 and t14 those of its live frame.
constexpr UINT kViews = 6, kViewsWithShape = 7, kViewsWithOwn = 7 + (UINT)animelogon::layers::kMaxDivisions;
constexpr UINT kStillCover = kViewsWithOwn, kLiveCover = kStillCover + animelogon::pluginipc::kCovers;
constexpr UINT kViewsWithCover = kLiveCover + animelogon::pluginipc::kCovers;
static_assert(kStillCover == 11 && kLiveCover == 13, "video.hlsl's registers");

bool IsLost(HRESULT hr) {
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG;
}

// An immutable texture of `pixels` (rows without padding; B G R A unless `format` says otherwise) and
// its view. The device is free-threaded, so this runs on any thread.
HRESULT MakeView(ID3D11Device *device, const void *pixels, int width, int height,
                 ComPtr<ID3D11ShaderResourceView> *view, DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = (UINT)width;
    d.Height = (UINT)height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{pixels, (UINT)width * (format == DXGI_FORMAT_R8_UNORM ? 1 : 4), 0};
    ComPtr<ID3D11Texture2D> texture;
    HRESULT hr = device->CreateTexture2D(&d, &data, &texture);
    if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(texture.Get(), nullptr, view->ReleaseAndGetAddressOf());
    return hr;
}

}  // namespace

// An image being read on its own thread. The thread fills it in and sets `done`.
struct Presenter::ImageJob {
    std::mutex lock;
    bool done = false;
    Texture texture;
    std::wstring why;
};

Presenter::~Presenter() {
    DestroyWindows();
    ReleaseDevice();
}

bool Presenter::CreateDevice(IDXGIAdapter1 *chosen) {
    ReleaseDevice();
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    struct Attempt {
        IDXGIAdapter *adapter;
        D3D_DRIVER_TYPE type;
        UINT flags;
        const wchar_t *name;
    };
    // The chosen card first; a device made on a named card takes the driver type `unknown`.
    const Attempt attempts[] = {
        {chosen, D3D_DRIVER_TYPE_UNKNOWN, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, L"chosen card"},
        {chosen, D3D_DRIVER_TYPE_UNKNOWN, D3D11_CREATE_DEVICE_BGRA_SUPPORT, L"chosen card, no video"},
        {nullptr, D3D_DRIVER_TYPE_HARDWARE, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, L"hardware"},
        {nullptr, D3D_DRIVER_TYPE_HARDWARE, D3D11_CREATE_DEVICE_BGRA_SUPPORT, L"hardware, no video"},
        {nullptr, D3D_DRIVER_TYPE_WARP, D3D11_CREATE_DEVICE_BGRA_SUPPORT, L"WARP"},
    };
    const wchar_t *used = nullptr;
    bool video = false;
    for (const Attempt &a : attempts) {
        if (a.type == D3D_DRIVER_TYPE_UNKNOWN && !a.adapter) continue;
        if (chosen && a.type == D3D_DRIVER_TYPE_HARDWARE && (a.flags & D3D11_CREATE_DEVICE_VIDEO_SUPPORT))
            ALOG(L"present: the chosen card made no device -- Windows' default card instead");
        D3D_FEATURE_LEVEL got{};
        if (SUCCEEDED(D3D11CreateDevice(a.adapter, a.type, nullptr, a.flags, levels, ARRAYSIZE(levels),
                                        D3D11_SDK_VERSION, &device_, &got, &context_))) {
            used = a.name;
            video = (a.flags & D3D11_CREATE_DEVICE_VIDEO_SUPPORT) != 0;
            break;
        }
    }
    if (!device_) {
        ALOG(L"present: no Direct3D 11 device");
        return false;
    }
    // Media Foundation's decoder threads share this device with the render thread.
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(device_.As(&mt))) mt->SetMultithreadProtected(TRUE);

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(device_.As(&dxgi_)) || FAILED(dxgi_->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory_))))
        return false;
    DXGI_ADAPTER_DESC ad{};
    adapter->GetDesc(&ad);
    ALOG(L"present: Direct3D device on %s (%s)", ad.Description, used);

    if (video && SUCCEEDED(MFCreateDXGIDeviceManager(&managerToken_, &manager_)) &&
        FAILED(manager_->ResetDevice(device_.Get(), managerToken_)))
        manager_.Reset();

    HRESULT hr = DCompositionCreateDevice(dxgi_.Get(), IID_PPV_ARGS(&dcomp_));
    if (FAILED(hr)) {
        ALOG(L"present: DirectComposition unavailable (0x%08X)", hr);
        return false;
    }
    return CreateShaders();
}

bool Presenter::CreateShaders() {
    if (FAILED(device_->CreateVertexShader(g_vs, sizeof(g_vs), nullptr, &vs_)) ||
        FAILED(device_->CreatePixelShader(g_ps, sizeof(g_ps), nullptr, &ps_)))
        return false;
    D3D11_BUFFER_DESC b{};
    b.ByteWidth = sizeof(Params);
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device_->CreateBuffer(&b, nullptr, &constants_))) return false;
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device_->CreateSamplerState(&s, &sampler_))) return false;
    // A plugin's front layer goes over the components with its own (premultiplied) alpha, and a layer cut
    // out of the wallpaper with its shape's.
    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlend = blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device_->CreateBlendState(&blend, &over_))) return false;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    if (FAILED(device_->CreateBlendState(&blend, &gather_))) return false;
    // Without the blur the logon screen still works: a theme that asks for it is drawn sharp.
    blur_ = std::make_unique<GpuBlur>();
    if (!blur_->Create(device_.Get())) {
        ALOG(L"present: the wallpaper blur is unavailable -- blurred wallpapers are drawn sharp");
        blur_.reset();
    }
    return true;
}

bool Presenter::TakesShapes() {
    if (throughShape_ && withShape_ && layerConstants_ && under_ && ownConstants_) return true;
    if (shapesFailed_ || !device_) return false;
    D3D11_BUFFER_DESC b{};
    b.ByteWidth = sizeof(LayerParams);
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    shapesFailed_ = FAILED(device_->CreatePixelShader(g_throughshape, sizeof(g_throughshape), nullptr, &throughShape_)) ||
                    FAILED(device_->CreatePixelShader(g_withshape, sizeof(g_withshape), nullptr, &withShape_)) ||
                    FAILED(device_->CreatePixelShader(g_throughcover, sizeof(g_throughcover), nullptr, &throughCover_)) ||
                    FAILED(device_->CreatePixelShader(g_cover, sizeof(g_cover), nullptr, &cover_)) ||
                    FAILED(device_->CreateBuffer(&b, nullptr, &layerConstants_)) || (blur_ && !blur_->TakesShapes());
    b.ByteWidth = sizeof(OwnParams);
    shapesFailed_ = shapesFailed_ || FAILED(device_->CreatePixelShader(g_under, sizeof(g_under), nullptr, &under_)) ||
                    FAILED(device_->CreateBuffer(&b, nullptr, &ownConstants_));
    if (shapesFailed_) ALOG(L"present: the wallpaper's layers cannot be drawn on this device -- the components are drawn without them");
    return !shapesFailed_;
}

bool Presenter::LoadStill(const std::wstring &path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) {
        stillView_.Reset();
        return false;
    }
    if (stillView_ && CompareFileTime(&a.ftLastWriteTime, &stillStamp_) == 0) return true;
    stillView_.Reset();
    if (!device_) return false;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> bgra;
    UINT w = 0, h = 0;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (SUCCEEDED(hr))
        hr = wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                            &decoder);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    if (SUCCEEDED(hr)) hr = wic->CreateFormatConverter(&bgra);
    if (SUCCEEDED(hr))
        hr = bgra->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                              WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(hr)) hr = bgra->GetSize(&w, &h);
    if (SUCCEEDED(hr) && (!w || !h || w > 16384 || h > 16384)) hr = E_FAIL;
    std::vector<BYTE> pixels;
    if (SUCCEEDED(hr)) {
        // Hundreds of megabytes at the largest sizes: without the memory for them it is a background that could not
        // be loaded, as below, and the logon screen goes on without it.
        try {
            pixels.resize((size_t)w * h * 4);
        } catch (const std::bad_alloc &) {
            hr = E_OUTOFMEMORY;
        }
    }
    if (SUCCEEDED(hr)) hr = bgra->CopyPixels(nullptr, w * 4, (UINT)pixels.size(), pixels.data());
    if (SUCCEEDED(hr)) hr = MakeView(device_.Get(), pixels.data(), (int)w, (int)h, &stillView_);
    if (FAILED(hr)) {
        ALOG(L"present: the sign-in background could not be loaded (0x%08X)", hr);
        stillView_.Reset();
        return false;
    }
    stillW_ = w;
    stillH_ = h;
    stillStamp_ = a.ftLastWriteTime;
    return true;
}

void Presenter::RequestImage(const std::wstring &id, const std::wstring &path, float gain, float offset) {
    Read(id, path, gain, offset, nullptr);
}

void Presenter::RequestShape(const plan::Layer &layer) { Read(layer.shape, layer.own.empty() ? layer.shape : layer.own.front(), 1.0f, 0.0f, &layer); }

void Presenter::RequestHdr(const std::wstring &path) { Read(path, path, 1.0f, 0.0f, nullptr, true); }

bool Presenter::MayShowHdr(const std::vector<Target> &of) {
    if (hdrSeen_ || !windows_.empty()) return hdrSeen_;
    std::vector<RECT> rects;
    for (const Target &t : of) rects.push_back(t.rect);
    const std::vector<displaylight::Light> lights = displaylight::Of(rects);
    hdrSeen_ = std::any_of(lights.begin(), lights.end(), [](const displaylight::Light &l) { return l.hdr; });
    return hdrSeen_;
}

void Presenter::Read(const std::wstring &id, const std::wstring &path, float gain, float offset, const plan::Layer *layer, bool hdr) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    const bool there = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) != FALSE;
    const uint64_t bytes = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    const auto it = images_.find(id);
    if (it != images_.end() && there && it->second.path == path && it->second.bytes == bytes &&
        it->second.gain == gain && it->second.offset == offset &&
        CompareFileTime(&it->second.written, &a.ftLastWriteTime) == 0 && (it->second.texture.view || it->second.job))
        return;  // held, or on its way

    ImageEntry &e = images_[id];
    e = ImageEntry{};
    e.path = path;
    e.written = a.ftLastWriteTime;
    e.bytes = bytes;
    e.gain = gain;
    e.offset = offset;
    if (!device_) {
        e.why = L"there is no device";
        return;
    }
    // Read off the render thread: an 8K image.bmp is over 100 MB.
    auto job = std::make_shared<ImageJob>();
    const ComPtr<ID3D11Device> device = device_;
    try {
        std::thread([job, device, path, gain, offset, hdr, shape = layer != nullptr, own = layer ? layer->own : std::vector<std::wstring>()] {
            std::wstring why;
            Texture texture;
            // A picture of the largest size is over a hundred megabytes, and an HDR still is read beside its SDR
            // picture. Where there is no memory for one, it is a picture that could not be read -- the SDR picture
            // or the built-in wallpaper is shown in its place -- and not the end of the logon screen, which an
            // exception leaving this thread would be. What was being read is freed by the time this is called; the
            // reason is a short text, and should even that find no room, the picture goes without one.
            const auto unread = [&texture, &why](const wchar_t *reason) {
                texture = Texture();
                try {
                    why = reason;
                } catch (const std::exception &) {
                }
            };
            try {
                picture::Image image;
                if (!own.empty()) {
                    std::vector<animelogon::files::Shape> files(own.size());
                    animelogon::files::Shape s;
                    bool read = true;
                    for (size_t i = 0; i < own.size() && read; ++i) read = animelogon::files::ReadShape(own[i], &files[i], &why);
                    if (read && !animelogon::layers::Join(files, &s)) why = L"its layers are not of one size", read = false;
                    if (read) {
                        // With a pixel of nothing around it, for what is blended in between pixels; not past the
                        // edge of the picture, which goes on as it ends there.
                        const RECT part{std::max(0, s.left - 1), std::max(0, s.top - 1), std::min(s.width, s.left + s.areaWidth + 1),
                                        std::min(s.height, s.top + s.areaHeight + 1)};
                        const int w = part.right - part.left, h = part.bottom - part.top;
                        std::vector<uint8_t> pixels((size_t)w * h * 4);
                        for (int y = 0; y < s.areaHeight; ++y)
                            memcpy(&pixels[((size_t)(s.top - part.top + y) * w + (s.left - part.left)) * 4], &s.pixels[(size_t)y * s.areaWidth * 4], (size_t)s.areaWidth * 4);
                        const HRESULT hr = MakeView(device.Get(), pixels.data(), w, h, &texture.view);
                        texture.width = s.width;
                        texture.height = s.height;
                        texture.part = part;
                        if (FAILED(hr)) {
                            texture.view.Reset();
                            why = animelogon::Format(L"its %dx%d texture could not be made (0x%08X)", w, h, hr);
                        }
                    }
                } else if (shape) {
                    animelogon::files::Shape s;
                    if (animelogon::files::ReadShape(path, &s, &why) && s.own) {
                        why = L"it is no shape";
                    } else if (!s.pixels.empty()) {
                        const HRESULT hr = MakeView(device.Get(), s.pixels.data(), s.width, s.height, &texture.view, DXGI_FORMAT_R8_UNORM);
                        texture.width = s.width;
                        texture.height = s.height;
                        if (FAILED(hr)) {
                            texture.view.Reset();
                            why = animelogon::Format(L"its %dx%d texture could not be made (0x%08X)", s.width, s.height, hr);
                        }
                    }
                } else if (hdr) {
                    if (picture::ReadHdr(path, &image, &why)) {
                        const HRESULT hr = MakeView(device.Get(), image.bgra.data(), image.width, image.height, &texture.view,
                                                    DXGI_FORMAT_R10G10B10A2_UNORM);
                        texture.width = image.width;
                        texture.height = image.height;
                        if (FAILED(hr)) {
                            texture.view.Reset();
                            why = animelogon::Format(L"its %dx%d texture could not be made (0x%08X)", image.width, image.height, hr);
                        }
                    }
                } else if (picture::ReadImage(path, &image, &why)) {
                    picture::Light(&image, gain, offset);
                    const HRESULT hr = MakeView(device.Get(), image.bgra.data(), image.width, image.height, &texture.view);
                    if (SUCCEEDED(hr)) {
                        texture.width = image.width;
                        texture.height = image.height;
                    } else {
                        texture.view.Reset();
                        why = animelogon::Format(L"its %dx%d texture could not be made (0x%08X)", image.width,
                                                 image.height, hr);
                    }
                }
            } catch (const std::bad_alloc &) {
                unread(L"there is not the memory to read it");
            } catch (const std::exception &) {
                unread(L"reading it failed");
            }
            const std::lock_guard<std::mutex> hold(job->lock);
            job->texture = std::move(texture);
            job->why = std::move(why);
            job->done = true;
        }).detach();
        e.job = std::move(job);
    } catch (const std::exception &) {
        e.why = L"no thread could read it";
    }
}

Presenter::ImageState Presenter::ImageStatus(const std::wstring &id, std::wstring *why) {
    const auto it = images_.find(id);
    if (it == images_.end()) {
        if (why) *why = L"it was never asked for";
        return ImageState::Failed;
    }
    ImageEntry &e = it->second;
    if (const std::shared_ptr<ImageJob> job = e.job) {
        {
            const std::lock_guard<std::mutex> hold(job->lock);
            if (!job->done) return ImageState::Reading;
            e.texture = std::move(job->texture);
            e.why = std::move(job->why);
        }
        e.job.reset();
    }
    if (e.texture.view) return ImageState::Ready;
    if (why) *why = e.why;
    return ImageState::Failed;
}

Presenter::ImageState Presenter::WallpaperStatus(const plan::Wallpaper &wallpaper, std::wstring *why) {
    const ImageState sdr = ImageStatus(wallpaper.path, why);
    if (sdr != ImageState::Ready || wallpaper.hdrPath.empty() || !hdrSeen_ || hdrFailed_.count(wallpaper.hdrPath)) return sdr;
    if (!images_.count(wallpaper.hdrPath)) RequestHdr(wallpaper.hdrPath);
    std::wstring failure;
    const ImageState hdr = ImageStatus(wallpaper.hdrPath, &failure);
    if (hdr == ImageState::Reading) return hdr;
    if (hdr == ImageState::Failed) {
        hdrFailed_.insert(wallpaper.hdrPath);
        ALOG(L"present: %s: %s -- its SDR picture is drawn on displays in HDR", wallpaper.hdrPath.c_str(), failure.c_str());
    }
    return sdr;
}

bool Presenter::GiveImage(const std::wstring &id, const uint8_t *bgra, int width, int height) {
    if (!device_ || ImageStatus(id) != ImageState::Ready) return false;
    Texture t;
    if (FAILED(MakeView(device_.Get(), bgra, width, height, &t.view))) return false;
    t.width = width;
    t.height = height;
    ImageEntry &e = images_[id];
    e.texture = std::move(t);
    e.given = true;
    return true;
}

bool Presenter::Given(const std::wstring &id) const {
    const auto it = images_.find(id);
    return it != images_.end() && it->second.given;
}

void Presenter::KeepImages(const std::set<std::wstring> &ids) {
    for (auto it = images_.begin(); it != images_.end();) it = ids.count(it->first) ? std::next(it) : images_.erase(it);
    for (auto it = lit_.begin(); it != lit_.end();) it = ids.count(std::get<0>(it->first)) ? std::next(it) : lit_.erase(it);
}

bool Presenter::HasOwnLayers(const plan::Wallpaper &w) {
    return w.OwnLayers() && w.layers.size() <= animelogon::layers::kMaxDivisions && TakesShapes() &&
           std::all_of(w.layers.begin(), w.layers.end(), [&](const plan::Layer &l) { return ImageStatus(l.shape) == ImageState::Ready; });
}

bool Presenter::HasStillCover(const plan::Wallpaper &w) {
    return w.hasStillCover && std::all_of(w.stillCovers.begin(), w.stillCovers.end(),
                                          [&](const std::wstring &cover) { return ImageStatus(cover) == ImageState::Ready; });
}

bool Presenter::HasStillParts(const plan::Wallpaper &w) {
    if (!w.hasStillParts || w.stillParts.size() != w.layers.size() + 1) return false;
    return std::all_of(w.stillParts.begin(), w.stillParts.end(), [&](const std::wstring &part) { return ImageStatus(part) == ImageState::Ready; });
}

const Presenter::Texture *Presenter::Gradient(int rows) {
    const picture::Image column = picture::GradientColumn(rows);
    const auto it = gradients_.find(column.height);
    if (it != gradients_.end()) return &it->second;
    Texture t;
    if (!device_ || FAILED(MakeView(device_.Get(), column.bgra.data(), column.width, column.height, &t.view))) return nullptr;
    t.width = column.width;
    t.height = column.height;
    return &(gradients_[column.height] = std::move(t));
}

const Presenter::Texture *Presenter::WallpaperTexture(const Target &target, animelogon::Scaling *fit) {
    switch (target.wallpaper.source) {
    case plan::Source::Scene:
    case plan::Source::Plugin:
    case plan::Source::Web:
    case plan::Source::Image: {
        const auto it = images_.find(HasStillParts(target.wallpaper) ? target.wallpaper.stillParts.front() : target.wallpaper.path);
        if (it == images_.end() || !it->second.texture.view) return nullptr;
        *fit = target.wallpaper.fit;
        return &it->second.texture;
    }
    case plan::Source::Video: {
        // An HDR video that is not open yet: its still (plan::Wallpaper::hdrStill), which lies as the video does.
        const auto it = target.wallpaper.hdrStill.empty() ? images_.end() : images_.find(target.wallpaper.hdrStill);
        if (it == images_.end() || !it->second.texture.view) return nullptr;
        *fit = target.wallpaper.fit;
        return &it->second.texture;
    }
    case plan::Source::Gradient:
        // A column as tall as the canvas, stretched across it: what every fit makes of a
        // picture the canvas's own size.
        *fit = animelogon::Scaling::Stretch;
        return Gradient(target.canvas.bottom - target.canvas.top);
    default:
        return nullptr;
    }
}

bool Presenter::LoadImageNow(const std::wstring &id, const std::wstring &path, float gain, float offset) {
    const auto held = images_.find(id);
    if (ImageStatus(id) == ImageState::Ready && held->second.gain == gain && held->second.offset == offset) return true;
    picture::Image pixels; std::wstring why;
    if (!picture::ReadImage(path,&pixels,&why)) return false;
    picture::Light(&pixels, gain, offset);
    auto &e = images_[id]; e.job.reset(); e.gain = gain; e.offset = offset;
    if (FAILED(MakeView(device_.Get(),pixels.bgra.data(),pixels.width,pixels.height,&e.texture.view))) return false;
    e.texture.width = pixels.width; e.texture.height = pixels.height; e.path = path; e.why.clear();
    return true;
}

void Presenter::DrawVideo(const VideoPlayer::Frame &frame, int width, int height, animelogon::Scaling fit, ID3D11Texture2D *output) {
    if (!device_ || !output) return;
    D3D11_TEXTURE2D_DESC d{}; output->GetDesc(&d);
    ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device_->CreateRenderTargetView(output,nullptr,&rtv))) return;
    const RECT canvas{0,0,(LONG)d.Width,(LONG)d.Height};
    const auto m = layout::Map(width,height,canvas,canvas,fit);
    Params p{}; p.source = 1; p.scale[0] = m.scaleX; p.scale[1] = m.scaleY;
    p.offset[0] = m.offsetX; p.offset[1] = m.offsetY; p.uvMax[0] = frame.uMax; p.uvMax[1] = frame.vMax;
    context_->UpdateSubresource(constants_.Get(),0,nullptr,&p,0,0);
    D3D11_VIEWPORT vp{0,0,(float)d.Width,(float)d.Height,0,1}; context_->RSSetViewports(1,&vp);
    ID3D11RenderTargetView *target = rtv.Get(); context_->OMSetRenderTargets(1,&target,nullptr);
    context_->IASetInputLayout(nullptr); context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(vs_.Get(),nullptr,0); context_->PSSetShader(ps_.Get(),nullptr,0);
    ID3D11Buffer *cb = constants_.Get(); context_->PSSetConstantBuffers(0,1,&cb);
    ID3D11SamplerState *sampler = sampler_.Get(); context_->PSSetSamplers(0,1,&sampler);
    ID3D11ShaderResourceView *views[]{frame.luma,frame.chroma}; context_->PSSetShaderResources(0,2,views);
    context_->Draw(3,0);
    ID3D11ShaderResourceView *none[2]{}; context_->PSSetShaderResources(0,2,none); context_->OMSetRenderTargets(0,nullptr,nullptr);
}

void Presenter::ReleaseDevice() {
    before_.clear();
    compositions_.clear();
    light_.Reset();
    lightConstants_.Reset();
    lightFailed_ = false;
    pqStill_.Reset();
    pqConstants_.Reset();
    pqFailed_ = false;
    lit_.clear();
    hdrFailed_.clear();
    blur_.reset();
    for (std::unique_ptr<GpuBlur> &blur : coverBlur_) blur.reset();
    throughShape_.Reset();
    withShape_.Reset();
    throughCover_.Reset();
    cover_.Reset();
    layerConstants_.Reset();
    under_.Reset();
    ownConstants_.Reset();
    shapesFailed_ = false;
    for (Stack &s : stacks_) s.settled = false;
    images_.clear();
    gradients_.clear();
    stillView_.Reset();
    sampler_.Reset();
    constants_.Reset();
    ps_.Reset();
    vs_.Reset();
    manager_.Reset();
    dcomp_.Reset();
    factory_.Reset();
    dxgi_.Reset();
    if (context_) context_->ClearState();
    context_.Reset();
    device_.Reset();
    lost_ = false;
    removed_ = S_OK;
}

bool Presenter::DeviceLost() {
    if (!device_) return false;
    if (!lost_ && device_->GetDeviceRemovedReason() != S_OK) Lose(nullptr, S_OK);
    return lost_;
}

void Presenter::Lose(const wchar_t *what, HRESULT hr) {
    if (lost_) return;
    lost_ = true;
    removed_ = device_ ? device_->GetDeviceRemovedReason() : S_OK;
    const std::wstring reason = animelogon::gpu::RemovedReason(removed_);
    if (what)
        ALOG(L"present: the graphics device is lost -- %s failed (0x%08X); its removed reason is %s", what, (unsigned)hr,
             reason.c_str());
    else
        ALOG(L"present: the graphics device is lost; its removed reason is %s", reason.c_str());
}

bool Presenter::CreateWindows(const std::vector<Target> &targets, const wchar_t *windowClass, HINSTANCE instance,
                              bool keepOld) {
    if (keepOld) {
        // Up until RetireOld, under the new ones, which Show puts on top.
        RetireOld();
        retired_ = std::move(windows_);
        windows_.clear();
    }
    DestroyWindows(!keepOld);
    if (!device_) return false;
    targets_ = targets;
    std::vector<RECT> rects;
    for (const Target &t : targets_) rects.push_back(t.rect);
    lights_ = displaylight::Of(rects, &survey_);
    lightsSeen_ = GetTickCount64();
    const std::vector<size_t> shown = layout::WithArea(rects);
    for (const size_t index : shown) {
        const Target &t = targets_[index];
        Window w;
        w.shows = index;
        w.width = (UINT)(t.rect.right - t.rect.left);
        w.height = (UINT)(t.rect.bottom - t.rect.top);
        w.hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                 windowClass, L"AnimeLogon", WS_POPUP, t.rect.left, t.rect.top, (int)w.width,
                                 (int)w.height, nullptr, nullptr, instance, nullptr);
        if (!w.hwnd) {
            ALOG(L"present: CreateWindowEx failed (%lu)", GetLastError());
            DestroyWindows();
            return false;
        }
        HRESULT hr = dcomp_->CreateTargetForHwnd(w.hwnd, TRUE, &w.target);
        if (SUCCEEDED(hr)) hr = dcomp_->CreateVisual(&w.visual);
        if (SUCCEEDED(hr)) hr = dcomp_->CreateEffectGroup(&w.effect);
        if (SUCCEEDED(hr)) hr = w.effect->SetOpacity(1.0f);
        if (SUCCEEDED(hr)) hr = w.visual->SetEffect(w.effect.Get());
        if (SUCCEEDED(hr)) hr = w.target->SetRoot(w.visual.Get());
        if (FAILED(hr)) {
            ALOG(L"present: composition setup failed (0x%08X)", hr);
            if (IsLost(hr)) Lose(L"setting up a window's composition", hr);
            DestroyWindow(w.hwnd);
            DestroyWindows();
            return false;
        }
        windows_.push_back(std::move(w));
    }
    if (!MakeChains(false)) {
        DestroyWindows();
        return false;
    }
    opacity_ = 1.0f;
    // Black until there is a picture to show.
    std::vector<Picture> none(targets_.size());
    if (!Render(none, 1.0f, 1.0f)) return false;
    return !windows_.empty() && SUCCEEDED(dcomp_->Commit());
}

bool Presenter::MakeChains(bool again) {
    wall_ = false;
    const auto makeChain = [&](UINT width, UINT height, bool hdr, ComPtr<IDXGISwapChain1> *chain) {
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width = width;
        d.Height = height;
        d.Format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 2;
        d.Scaling = DXGI_SCALING_STRETCH;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        HRESULT hr = factory_->CreateSwapChainForComposition(device_.Get(), &d, nullptr, chain->ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr) && hdr) {
            // scRGB: linear, BT.709 primaries, 1.0 at 80 nits -- what the compositor itself works in on an HDR display.
            ComPtr<IDXGISwapChain3> three;
            UINT support = 0;
            hr = chain->As(&three);
            if (SUCCEEDED(hr)) hr = three->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709, &support);
            if (SUCCEEDED(hr) && !(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) hr = DXGI_ERROR_UNSUPPORTED;
            if (SUCCEEDED(hr)) hr = three->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
            if (FAILED(hr)) chain->Reset();
        }
        return hr;
    };
    // The windows of displays in HDR go through the HDR composition, if its last pass can be made.
    for (Window &w : windows_) {
        const bool hdr = w.shows < lights_.size() && lights_[w.shows].hdr;
        w.hdr = hdr && TakesLight();
        w.sdrWhite = hdr ? lights_[w.shows].sdrWhite : displaylight::kScRgbNits;
        w.swapChain.Reset();
        w.own.Reset();
        w.at = {};
    }
    hdrSeen_ = hdrSeen_ || std::any_of(windows_.begin(), windows_.end(), [](const Window &w) { return w.hdr; });
    // Spanning: one swap chain for the box around the displays, which every window shows its part of -- when the
    // displays are all SDR or all HDR, the chain's format being theirs.
    RECT box{};
    ComPtr<IDXGISwapChain1> wall;
    if (!windows_.empty()) {
        std::vector<RECT> windowed, canvases;
        for (const Window &w : windows_) windowed.push_back(targets_[w.shows].rect), canvases.push_back(targets_[w.shows].canvas);
        const LONG maxSide = device_->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0 ? D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION
                                                                                 : D3D10_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        const bool hdr = windows_.front().hdr;
        const bool alike = std::all_of(windows_.begin(), windows_.end(), [&](const Window &w) { return w.hdr == hdr; });
        if (layout::Wall(windowed, canvases, maxSide, &box)) {
            if (!alike) {
                ALOG(L"present: the picture spans displays in HDR and in SDR -- a swap chain for each display");
            } else if (const HRESULT hr = makeChain((UINT)(box.right - box.left), (UINT)(box.bottom - box.top), hdr, &wall); FAILED(hr)) {
                ALOG(L"present: no swap chain for the %ldx%ld box around the displays (0x%08X) -- one for each display",
                     box.right - box.left, box.bottom - box.top, hr);
                if (IsLost(hr)) Lose(L"making the swap chain for the displays", hr);
                wall.Reset();
            } else {
                ALOG(L"present: one swap chain of %ldx%ld for the %zu displays", box.right - box.left, box.bottom - box.top, windows_.size());
            }
        }
    }
    wall_ = wall != nullptr;
    for (size_t k = 0; k < windows_.size(); ++k) {
        Window &w = windows_[k];
        const Target &t = targets_[w.shows];
        HRESULT hr = S_OK;
        if (wall) {
            w.swapChain = wall;
            w.at = {t.rect.left - box.left, t.rect.top - box.top};
            // SDR displays of one size draw into the same texture in turn; HDR ones into a composition (DrawLit).
            for (size_t before = 0; before < k && !w.hdr; ++before)
                if (windows_[before].width == w.width && windows_[before].height == w.height) w.own = windows_[before].own;
            if (!w.own && !w.hdr) {
                D3D11_TEXTURE2D_DESC d{};
                d.Width = w.width;
                d.Height = w.height;
                d.MipLevels = 1;
                d.ArraySize = 1;
                d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                d.SampleDesc.Count = 1;
                d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                hr = device_->CreateTexture2D(&d, nullptr, &w.own);
            }
        } else {
            hr = makeChain(w.width, w.height, w.hdr, &w.swapChain);
            if (FAILED(hr) && w.hdr && !IsLost(hr)) {
                ALOG(L"present: no HDR swap chain for the display at %ld,%ld (0x%08X) -- an SDR one", t.rect.left, t.rect.top, hr);
                w.hdr = false;
                hr = makeChain(w.width, w.height, false, &w.swapChain);
            }
        }
        if (SUCCEEDED(hr)) hr = w.visual->SetContent(w.swapChain.Get());
        // The shared chain's pixel (x, y) lies at (x - at.x, y - at.y) in the window; only the display's own part of it
        // is shown, in the chain's pixels, so that moved on its way out it shows what its own chain would have.
        if (SUCCEEDED(hr) && wall) hr = w.visual->SetTransform(D2D1::Matrix3x2F::Translation((float)-w.at.x, (float)-w.at.y));
        if (SUCCEEDED(hr) && wall)
            hr = w.visual->SetClip(D2D1::RectF((float)w.at.x, (float)w.at.y, (float)w.at.x + w.width, (float)w.at.y + w.height));
        // Made again for a chain of its own: no longer moved or clipped as a part of the wall.
        if (SUCCEEDED(hr) && again && !wall) hr = w.visual->SetTransform(D2D1::Matrix3x2F::Identity());
        if (SUCCEEDED(hr) && again && !wall) hr = w.visual->SetClip(static_cast<IDCompositionClip *>(nullptr));
        if (FAILED(hr)) {
            ALOG(L"present: composition setup failed (0x%08X)", hr);
            if (IsLost(hr)) Lose(L"setting up a window's composition", hr);
            return false;
        }
        const displaylight::Light light = w.shows < lights_.size() ? lights_[w.shows] : displaylight::Light{};
        ALOG(L"present: the display at %ld,%ld (%ux%u) -- %s; swap chain %s%s", t.rect.left, t.rect.top, w.width, w.height,
             displaylight::Describe(light).c_str(), w.hdr ? L"R16G16B16A16_FLOAT, scRGB" : L"B8G8R8A8_UNORM",
             wall ? L", shared by the displays" : L"");
    }
    return true;
}

void Presenter::Relight() {
    if (windows_.empty() || lost_) return;
    const ULONGLONG now = GetTickCount64();
    if (now - lightsSeen_ < 1000) return;
    lightsSeen_ = now;
    // Displays coming, going, or switched into or out of HDR leave the factory they were read with stale. With no
    // display in HDR that is all there is to look at; with one, its SDR white too, which the slider moves.
    const bool stale = survey_.Stale();
    const bool anyHdr = std::any_of(windows_.begin(), windows_.end(), [](const Window &w) { return w.hdr; });
    if (!stale && !anyHdr) return;
    std::vector<displaylight::Light> fresh = lights_;
    if (stale) {
        std::vector<RECT> rects;
        for (const Target &t : targets_) rects.push_back(t.rect);
        fresh = displaylight::Of(rects, &survey_);
    } else {
        displaylight::ReadWhites(&fresh);
    }
    bool remake = fresh.size() != lights_.size();
    for (size_t i = 0; i < fresh.size() && i < lights_.size(); ++i) remake = remake || !fresh[i].SameMode(lights_[i]);
    lights_ = std::move(fresh);
    if (remake) {
        ALOG(L"present: a display was switched into or out of HDR -- the swap chains are made again");
        if (!MakeChains(true)) {
            if (!lost_) Lose(L"making the swap chains again", E_FAIL);
            return;
        }
        // The windows' movement and opacity are set again with the next frame.
        leaveScaleSaid_ = -1.0f;
        opacity_ = -1.0f;
        return;
    }
    for (Window &w : windows_) {
        if (!w.hdr || w.shows >= lights_.size() || lights_[w.shows].sdrWhite == w.sdrWhite) continue;
        w.sdrWhite = lights_[w.shows].sdrWhite;
        ALOG(L"present: the display at %ld,%ld shows SDR white at %.0f nits now", targets_[w.shows].rect.left, targets_[w.shows].rect.top,
             w.sdrWhite);
    }
}

bool Presenter::TakesLight() {
    if (light_ && lightConstants_) return true;
    if (lightFailed_ || !device_) return false;
    D3D11_BUFFER_DESC b{};
    b.ByteWidth = sizeof(LightParams);
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    lightFailed_ = FAILED(device_->CreatePixelShader(g_light, sizeof(g_light), nullptr, &light_)) ||
                   FAILED(device_->CreateBuffer(&b, nullptr, &lightConstants_));
    if (lightFailed_) ALOG(L"present: the HDR composition cannot be made on this device -- displays in HDR are drawn as SDR ones");
    return !lightFailed_;
}

displaylight::Light Presenter::LightOf(size_t i) const {
    displaylight::Light l = i < lights_.size() ? lights_[i] : displaylight::Light{};
    l.hdr = std::any_of(windows_.begin(), windows_.end(), [&](const Window &w) { return w.shows == i && w.hdr; });
    return l;
}

bool Presenter::DrawLit(size_t i, const Picture &pic, float dim, float sdrWhite, ID3D11Texture2D *to, POINT at, UINT width, UINT height) {
    if (!device_ || !to || !TakesLight()) return false;
    if (!width || !height) {
        D3D11_TEXTURE2D_DESC d{};
        to->GetDesc(&d);
        width = d.Width;
        height = d.Height;
    }
    Composition &c = compositions_[{width, height}];
    if (!c.texture) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width;
        d.Height = height;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr = device_->CreateTexture2D(&d, nullptr, &c.texture);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(c.texture.Get(), nullptr, &c.view);
        if (FAILED(hr)) {
            ALOG(L"present: no room for the HDR composition of %ux%u (0x%08X)", width, height, hr);
            if (IsLost(hr)) Lose(L"making the HDR composition", hr);
            compositions_.erase({width, height});
            return false;
        }
    }
    // Everything as on an SDR display, values above SDR white kept -- an HDR still's among them (LitStill), and an HDR
    // video's frames tone mapped for this display at that white; then into scRGB at the display's SDR white.
    litWhite_ = sdrWhite;
    const bool drawn = Draw(i, pic, dim, c.texture.Get());
    litWhite_ = 0.0f;
    if (!drawn) return false;
    ComPtr<ID3D11RenderTargetView> rtv;
    if (const HRESULT hr = device_->CreateRenderTargetView(to, nullptr, &rtv); FAILED(hr)) {
        if (IsLost(hr)) Lose(L"CreateRenderTargetView", hr);
        else DeviceLost();
        return false;
    }
    LightParams p;
    p.gain = sdrWhite / displaylight::kScRgbNits;
    p.at[0] = (float)at.x;
    p.at[1] = (float)at.y;
    context_->UpdateSubresource(lightConstants_.Get(), 0, nullptr, &p, 0, 0);
    const D3D11_VIEWPORT vp{(float)at.x, (float)at.y, (float)width, (float)height, 0.0f, 1.0f};
    context_->RSSetViewports(1, &vp);
    context_->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(vs_.Get(), nullptr, 0);
    context_->PSSetShader(light_.Get(), nullptr, 0);
    context_->PSSetConstantBuffers(0, 1, lightConstants_.GetAddressOf());
    ID3D11ShaderResourceView *view = c.view.Get();
    context_->PSSetShaderResources(0, 1, &view);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView *none = nullptr;
    context_->PSSetShaderResources(0, 1, &none);
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    return true;
}

bool Presenter::TakesPqStill() {
    if (pqStill_ && pqConstants_) return true;
    if (pqFailed_ || !device_) return false;
    D3D11_BUFFER_DESC b{};
    b.ByteWidth = sizeof(StillParams);
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    pqFailed_ = FAILED(device_->CreatePixelShader(g_pqstill, sizeof(g_pqstill), nullptr, &pqStill_)) ||
                FAILED(device_->CreateBuffer(&b, nullptr, &pqConstants_));
    if (pqFailed_) ALOG(L"present: HDR stills cannot be drawn on this device -- their SDR pictures are drawn");
    return !pqFailed_;
}

const Presenter::Texture *Presenter::LitStill(size_t i) {
    if (!(litWhite_ > 0.0f) || i >= targets_.size() || !device_) return nullptr;
    const plan::Wallpaper &w = targets_[i].wallpaper;
    if (w.source != plan::Source::Image || w.hdrPath.empty() || hdrFailed_.count(w.hdrPath)) return nullptr;
    // Asked for here when no display was in HDR as the wallpapers were: the SDR picture shows until it is read.
    if (!images_.count(w.hdrPath)) RequestHdr(w.hdrPath);
    if (ImageStatus(w.hdrPath) != ImageState::Ready) return nullptr;
    const Texture &codes = images_[w.hdrPath].texture;
    const float peak = i < lights_.size() ? lights_[i].peak : 0.0f;
    const auto key = std::make_tuple(w.hdrPath, litWhite_, peak);
    if (const auto it = lit_.find(key); it != lit_.end() && it->second.from == codes.view) return &it->second.texture;
    if (!TakesPqStill()) return nullptr;
    // Made for this light once: the codes brought onto the display, pixel for pixel, in half floats. Those made from
    // codes read before go; and all of this still's once there are a few, as the SDR white is moved.
    size_t made = 0;
    for (auto it = lit_.begin(); it != lit_.end();)
        if (std::get<0>(it->first) != w.hdrPath) ++it;
        else if (it->second.from != codes.view) it = lit_.erase(it);
        else ++made, ++it;
    if (made >= 4)
        for (auto it = lit_.begin(); it != lit_.end();) it = std::get<0>(it->first) == w.hdrPath ? lit_.erase(it) : std::next(it);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = (UINT)codes.width;
    d.Height = (UINT)codes.height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> rtv;
    Lit lit;
    HRESULT hr = device_->CreateTexture2D(&d, nullptr, &texture);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(texture.Get(), nullptr, &lit.texture.view);
    if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(texture.Get(), nullptr, &rtv);
    if (FAILED(hr)) {
        ALOG(L"present: no room for the HDR still %s at %dx%d (0x%08X) -- its SDR picture is drawn", w.hdrPath.c_str(), codes.width,
             codes.height, hr);
        if (IsLost(hr)) Lose(L"making an HDR still's texture", hr);
        hdrFailed_.insert(w.hdrPath);
        return nullptr;
    }
    StillParams p;
    p.peak = (float)std::max(1, w.hdrPeak);
    p.white = litWhite_;
    p.shown = peak;
    context_->UpdateSubresource(pqConstants_.Get(), 0, nullptr, &p, 0, 0);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, (float)codes.width, (float)codes.height, 0.0f, 1.0f};
    context_->RSSetViewports(1, &vp);
    context_->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(vs_.Get(), nullptr, 0);
    context_->PSSetShader(pqStill_.Get(), nullptr, 0);
    ID3D11Buffer *constants[2] = {nullptr, pqConstants_.Get()};
    context_->PSSetConstantBuffers(0, 2, constants);
    ID3D11ShaderResourceView *view = codes.view.Get();
    context_->PSSetShaderResources(0, 1, &view);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView *none = nullptr;
    context_->PSSetShaderResources(0, 1, &none);
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    lit.from = codes.view;
    lit.texture.width = codes.width;
    lit.texture.height = codes.height;
    ALOG(L"present: the HDR still %s drawn for SDR white at %.0f nits, peak %.0f nits (its own %d)", w.hdrPath.c_str(), litWhite_, peak,
         w.hdrPeak);
    return &(lit_[key] = std::move(lit)).texture;
}

namespace {

// How far past a window its wallpaper is drawn for the blur (blur.h Reach), in the window's pixels:
// the wall around its display `rect` when the wallpaper is fitted to all of them (`canvas`), none
// when it is fitted to the display alone.
animelogon::blur::Margins SeamMargins(const RECT &canvas, const RECT &rect, UINT width, UINT height, float sigma) {
    const LONG dw = rect.right - rect.left, dh = rect.bottom - rect.top;
    if (dw <= 0 || dh <= 0 || !width || !height) return {};
    const double sx = (double)width / dw, sy = (double)height / dh;
    const animelogon::blur::Box wall{(int)std::lround((canvas.left - rect.left) * sx), (int)std::lround((canvas.top - rect.top) * sy),
                                     (int)std::lround((canvas.right - rect.left) * sx), (int)std::lround((canvas.bottom - rect.top) * sy)};
    return animelogon::blur::Reach(wall, {0, 0, (int)width, (int)height}, sigma);
}

template <class Windows> void Release(Windows &windows) {
    for (auto &w : windows) {
        w.effect.Reset();
        w.visual.Reset();
        w.target.Reset();
        w.swapChain.Reset();
        w.own.Reset();
        if (w.hwnd) DestroyWindow(w.hwnd);
    }
    windows.clear();
}

}  // namespace

void Presenter::RetireOld() {
    if (retired_.empty()) return;
    Release(retired_);
    if (dcomp_) dcomp_->Commit();
}

void Presenter::DestroyWindows(bool all) {
    if (all) Release(retired_);
    Release(windows_);
    targets_.clear();
    lights_.clear();
    wall_ = false;
    before_.clear();
    visible_ = false;
    components_ = nullptr;
    componentsPerTarget_.clear();
    stacks_.clear();
    componentsFailed_ = false;
    componentOpacity_ = 1.0f;
    leaveScale_ = leaveScaleSaid_ = 1.0f;
    leaveRise_ = leaveRiseSaid_ = 0.0f;
    if (dcomp_) dcomp_->Commit();
    if (context_) {
        context_->ClearState();
        context_->Flush();
    }
}

void Presenter::SetWallpaper(size_t target, const plan::Wallpaper &wallpaper) {
    if (target < targets_.size()) targets_[target].wallpaper = wallpaper;
    if (target < stacks_.size()) stacks_[target].settled = false;
}

void Presenter::SetComponents(ComponentLayer *layer, const std::vector<std::vector<size_t>> &perTarget,
                              const std::vector<std::vector<size_t>> &places) {
    components_ = layer;
    componentsPerTarget_ = perTarget;
    componentsFailed_ = false;
    stacks_.assign(perTarget.size(), {});
    for (size_t i = 0; i < perTarget.size(); ++i) {
        std::vector<size_t> &mine = stacks_[i].places;
        if (i < places.size() && places[i].size() == perTarget[i].size()) mine = places[i];
        else
            for (size_t k = 0; k < perTarget[i].size(); ++k) mine.push_back(k);
    }
}

void Presenter::Settle(size_t i) {
    Stack &s = stacks_[i];
    if (s.settled) return;
    const std::vector<size_t> &instances = componentsPerTarget_[i];
    const std::vector<plan::Layer> &layers = targets_[i].wallpaper.layers;
    if (targets_[i].wallpaper.Divided() || targets_[i].wallpaper.Covering()) {
        s.steps.assign(layers.size() + 1, {});
        for (size_t k = 0; k < instances.size(); ++k) {
            size_t step = 0;
            while (step < layers.size() && s.places[k] >= layers[step].over) ++step;
            s.steps[step].instances.push_back(instances[k]);
        }
        s.settled = true;
        return;
    }
    std::vector<size_t> over;
    std::vector<bool> there(layers.size(), false);
    s.settled = true;
    const bool able = !layers.empty() && TakesShapes();
    for (size_t l = 0; l < layers.size(); ++l) {
        // How many of the instances lie under it: the display's components but for those not set up.
        over.push_back((size_t)std::count_if(s.places.begin(), s.places.end(), [&](size_t place) { return place < layers[l].over; }));
        if (!able) continue;
        std::wstring why;
        const ImageState state = ImageStatus(layers[l].shape, &why);
        there[l] = state == ImageState::Ready;
        if (state == ImageState::Reading) s.settled = false;
        if (state == ImageState::Failed)
            ALOG(L"present: the layer's shape %s cannot be read (%s) -- drawn without that layer", layers[l].shape.c_str(), why.c_str());
    }
    s.steps.clear();
    for (const animelogon::layers::Step &step : animelogon::layers::Steps(instances.size(), over, there))
        s.steps.push_back({{instances.begin() + (ptrdiff_t)step.first, instances.begin() + (ptrdiff_t)step.last},
                           step.layer == animelogon::layers::kNone ? std::wstring() : layers[(size_t)step.layer].shape});
}

bool Presenter::ShowsComponents(size_t i) const {
    return components_ && targets_[i].showComponents && !componentsFailed_ && componentOpacity_ > 0.0f &&
           i < componentsPerTarget_.size() && !componentsPerTarget_[i].empty();
}

bool Presenter::MoveComponentsTo(const RECT &monitor) {
    bool found = false;
    for (const Target &t : targets_) found = found || EqualRect(&t.rect, &monitor);
    if (!found) return false;
    for (Target &t : targets_) t.showComponents = EqualRect(&t.rect, &monitor) != FALSE;
    return true;
}

std::optional<press::Hit> Presenter::PressableAt(POINT at, RECT *display) const {
    if (!components_ || componentsFailed_ || componentOpacity_ <= 0.0f) return std::nullopt;
    for (size_t i = 0; i < targets_.size() && i < componentsPerTarget_.size(); ++i) {
        const Target &t = targets_[i];
        if (!t.showComponents || !PtInRect(&t.rect, at)) continue;
        if (display) *display = t.rect;
        std::optional<press::Hit> hit = components_->HitTest(i, (float)(at.x - t.rect.left), (float)(at.y - t.rect.top), componentsPerTarget_[i]);
        if (hit) hit->Shift((float)t.rect.left, (float)t.rect.top);  // a slider's track and the box where the screen's points are
        return hit;
    }
    return std::nullopt;
}

std::vector<press::Hit> Presenter::HoversAt(POINT at) const {
    if (!components_ || componentsFailed_ || componentOpacity_ <= 0.0f) return {};
    for (size_t i = 0; i < targets_.size() && i < componentsPerTarget_.size(); ++i) {
        const Target &t = targets_[i];
        if (!t.showComponents || !PtInRect(&t.rect, at)) continue;
        std::vector<press::Hit> hits = components_->HoversAt(i, (float)(at.x - t.rect.left), (float)(at.y - t.rect.top), componentsPerTarget_[i]);
        for (press::Hit &h : hits) h.Shift((float)t.rect.left, (float)t.rect.top);  // in the screen's pixels, as the points are
        return hits;
    }
    return {};
}

void Presenter::PointerAt(const POINT *at, std::optional<size_t> holding) {
    if (!components_) return;
    if (at && !componentsFailed_ && componentOpacity_ > 0.0f)
        for (size_t i = 0; i < targets_.size() && i < componentsPerTarget_.size(); ++i) {
            const Target &t = targets_[i];
            if (!t.showComponents || !PtInRect(&t.rect, *at)) continue;
            components_->SetPointerAt(i, (float)(at->x - t.rect.left), (float)(at->y - t.rect.top), componentsPerTarget_[i], holding);
            return;
        }
    components_->SetPointerAt(std::nullopt, 0.0f, 0.0f, {}, std::nullopt);
}

bool Presenter::Owns(HWND hwnd) const {
    for (const Window &w : windows_)
        if (w.hwnd == hwnd) return true;
    return false;
}

void Presenter::Show() {
    for (const Window &w : windows_) {
        ShowWindow(w.hwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(w.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    visible_ = !windows_.empty();
}

void Presenter::Hide() {
    for (const Window &w : windows_) ShowWindow(w.hwnd, SW_HIDE);
    visible_ = false;
}

std::vector<size_t> Presenter::PrimaryAt(int under) {
    const plan::Wallpaper &w = targets_[windows_[0].shows].wallpaper;
    if (!w.Covering()) return under < 0 ? componentsPerTarget_[0] : std::vector<size_t>();
    Settle(0);
    const std::vector<Step> &steps = stacks_[0].steps;
    if (under < 0) return steps.back().instances;
    for (size_t l = 0; l < w.layers.size(); ++l)
        if (w.layers[l].channel == under) return steps[l].instances;
    return {};
}

bool Presenter::DrawPrimaryComponents(IDXGISurface *surface, UINT width, UINT height, int under) {
    if (windows_.empty() || !components_ || componentsFailed_ || componentOpacity_ <= 0.0f || componentsPerTarget_.empty() ||
        componentsPerTarget_[0].empty() || windows_[0].shows >= targets_.size() || !targets_[windows_[0].shows].showComponents)
        return false;
    const std::vector<size_t> instances = PrimaryAt(under);
    return !instances.empty() && components_->Draw(surface, width, height, 0, instances, componentOpacity_, true);
}

void Presenter::HidePrimary() {
    if (!windows_.empty()) ShowWindow(windows_.front().hwnd, SW_HIDE);
}

void Presenter::KeepOnTop() {
    if (!visible_) return;
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (!IsWindowVisible(w)) continue;
        if (Owns(w)) return;
        RECT r{};
        GetWindowRect(w, &r);
        if (r.right - r.left < 64 || r.bottom - r.top < 64) continue;
        for (const Window &ours : windows_)
            SetWindowPos(ours.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return;
    }
}

void Presenter::PutBack() {
    for (const Window &w : windows_) {
        if (w.shows >= targets_.size()) continue;
        const RECT &r = targets_[w.shows].rect;
        SetWindowPos(w.hwnd, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
    }
}

bool Presenter::SecondsToNextComposition(double *seconds) const {
    DCOMPOSITION_FRAME_STATISTICS st{};
    if (!dcomp_ || FAILED(dcomp_->GetFrameStatistics(&st)) || !st.timeFrequency.QuadPart ||
        !st.currentCompositionRate.Numerator)
        return false;
    const double s = (double)(st.nextEstimatedFrameTime.QuadPart - st.currentTime.QuadPart) /
                     (double)st.timeFrequency.QuadPart;
    if (s <= 0.0 || s > 0.1) return false;
    *seconds = composepace::UntilNext(s, (double)st.currentCompositionRate.Denominator / st.currentCompositionRate.Numerator);
    return true;
}

double Presenter::CompositionRate() const {
    DCOMPOSITION_FRAME_STATISTICS st{};
    if (!dcomp_ || FAILED(dcomp_->GetFrameStatistics(&st)) || !st.currentCompositionRate.Denominator) return 0.0;
    return (double)st.currentCompositionRate.Numerator / st.currentCompositionRate.Denominator;
}

bool Presenter::UseDevice(ID3D11Device *device) {
    ReleaseDevice();
    device_ = device;
    device->GetImmediateContext(&context_);
    return CreateShaders();
}

void Presenter::SetTargets(const std::vector<Target> &targets) {
    targets_ = targets;
    for (Stack &s : stacks_) s.settled = false;
}

bool Presenter::Draw(size_t i, const Picture &pic, float dim, ID3D11Texture2D *back) {
    return DrawPicture(i, pic, dim, back) && LayBefore(i, back);
}

bool Presenter::DrawPicture(size_t i, const Picture &pic, float dim, ID3D11Texture2D *back) {
    if (!device_ || i >= targets_.size()) return false;
    const Target &t = targets_[i];
    D3D11_TEXTURE2D_DESC size{};
    back->GetDesc(&size);
    const UINT width = size.Width, height = size.Height;
    ComPtr<ID3D11RenderTargetView> rtv;
    const HRESULT hr = device_->CreateRenderTargetView(back, nullptr, &rtv);
    if (FAILED(hr)) {
        if (IsLost(hr)) Lose(L"CreateRenderTargetView", hr);
        else DeviceLost();
        return false;
    }
    Params p{};
    // The theme's brightness darkens its wallpaper further. Not the still: the sign-in
    // background it is was baked with that brightness already (bake.h).
    p.dim = pic.kind == Picture::Kind::Still ? dim : 1.0f - (1.0f - dim) * t.wallpaper.brightness;
    ID3D11ShaderResourceView *views[kViewsWithOwn] = {};
    bool placed = false, divided = false;
    layout::Mapping m;
    switch (pic.kind) {
    case Picture::Kind::Video:
        if (pic.frame && pic.videoW > 0 && pic.videoH > 0) {
            m = layout::Map(pic.videoW, pic.videoH, t.canvas, t.rect, t.wallpaper.fit, t.wallpaper.focus);
            p.source = 1.0f;
            p.uvMax[0] = pic.frame->uMax;
            p.uvMax[1] = pic.frame->vMax;
            p.fullRange = pic.frame->fullRange ? 1.0f : 0.0f;
            if (pic.frame->hdr != VideoPlayer::kSdr) {
                // Tone mapped for this display: into its SDR white and peak where it is HDR, into 203 nits otherwise.
                const displaylight::Light light = LightOf(i);
                const displaylight::Target to = litWhite_ > 0.0f ? displaylight::Target{litWhite_, light.hdr ? light.peak : 0.0f}
                                                                 : displaylight::TargetOf(light);
                p.hdr = (float)pic.frame->hdr;
                p.sourcePeak = pic.frame->sourcePeak;
                p.white = to.white;
                p.peak = to.peak;
            }
            views[0] = pic.frame->luma;
            views[1] = pic.frame->chroma;
            if (pic.frame->from > 0.0f && pic.frame->fromLuma && pic.frame->fromChroma) {
                p.mix = pic.frame->from;
                p.fromUvMax[0] = pic.frame->fromUMax;
                p.fromUvMax[1] = pic.frame->fromVMax;
                views[4] = pic.frame->fromLuma;
                views[5] = pic.frame->fromChroma;
            }
            // Its still over it, as far as that has not faded out yet: while the device holds it.
            if (pic.stillOver > 0.0f) {
                animelogon::Scaling asTheFrame = animelogon::Scaling::Fill;
                if (const Texture *still = WallpaperTexture(t, &asTheFrame)) {
                    p.stillMix = std::min(pic.stillOver, 1.0f);
                    views[2] = still->view.Get();
                }
            }
            placed = true;
        }
        break;
    case Picture::Kind::Scene:
    case Picture::Kind::Wallpaper: {
        animelogon::Scaling fit = animelogon::Scaling::Fill;
        const Texture *texture = WallpaperTexture(t, &fit);
        // On a display drawn in HDR, an HDR still as its composition holds it, of the same size as its SDR picture.
        // Not under layers of their own files, which are SDR pictures of the same light.
        if (texture && pic.kind == Picture::Kind::Wallpaper && !t.wallpaper.hdrPath.empty() && !HasOwnLayers(t.wallpaper) &&
            !HasStillParts(t.wallpaper))
            if (const Texture *lit = LitStill(i); lit && lit->width == texture->width && lit->height == texture->height) texture = lit;
        if (texture) {
            m = layout::Map(texture->width, texture->height, t.canvas, t.rect, fit, t.wallpaper.focus);
            divided = t.wallpaper.DividedScene() || HasOwnLayers(t.wallpaper);
            p.source = 2.0f;
            views[2] = texture->view.Get();
            if (pic.kind == Picture::Kind::Scene && pic.scene && pic.sceneMix > 0) {
                views[3] = pic.scene;
                p.mix = pic.sceneMix;
                if (pic.sceneLight > 1.0f) {
                    // Its light brought onto this display as an HDR video's is: past SDR white as far as an HDR display
                    // goes, within white on an SDR one (video.hlsl SceneLight).
                    const displaylight::Light light = LightOf(i);
                    const displaylight::Target to = litWhite_ > 0.0f ? displaylight::Target{litWhite_, light.hdr ? light.peak : 0.0f}
                                                                     : displaylight::TargetOf(light);
                    p.hdr = 1.0f;
                    p.white = to.white;
                    p.peak = to.peak;
                    p.sourcePeak = pic.sceneLight * to.white;
                    const std::wstring said = animelogon::Format(L"its light to %.0f nits drawn for SDR white at %.0f nits, peak %.0f nits",
                                                                 p.sourcePeak, to.white, to.peak);
                    if (std::wstring &was = sceneLit_[i]; was != said) {
                        was = said;
                        ALOG(L"present: a scene with highlights on the display at %ld,%ld: %s%s", t.rect.left, t.rect.top, said.c_str(),
                             to.peak > 0.0f && p.sourcePeak > to.peak ? L", brought within it by BT.2390" : L", shown as it is");
                    }
                }
                const auto live = layout::Map(pic.sceneW, pic.sceneH, t.canvas, t.rect, pic.sceneFramed ? animelogon::Scaling::Stretch : fit,
                                              t.wallpaper.focus);
                p.liveScale[0] = live.scaleX; p.liveScale[1] = live.scaleY;
                p.liveOffset[0] = live.offsetX; p.liveOffset[1] = live.offsetY;
            }
            placed = true;
        }
        break;
    }
    case Picture::Kind::Still:
        if (stillView_) {
            // As Windows draws it: filling each display.
            m = layout::Map((int)stillW_, (int)stillH_, t.rect, t.rect, animelogon::Scaling::Fill);
            p.source = 2.0f;
            views[2] = stillView_.Get();
            placed = true;
        }
        break;
    case Picture::Kind::Black:
        break;
    }
    if (placed) {
        p.scale[0] = m.scaleX;
        p.scale[1] = m.scaleY;
        p.offset[0] = m.offsetX;
        p.offset[1] = m.offsetY;
    }
    // A blurred wallpaper is drawn into the blur's own picture first, then blurred into the
    // window. Not the still: it was baked blurred (bake.h). Spanning, the picture takes in the
    // wall around the display as far as the blur reaches, so that it runs on across the seams.
    const float sigma = placed && pic.kind != Picture::Kind::Still ? plan::BlurSigma(t.wallpaper, (int)height) : 0.0f;
    ID3D11RenderTargetView *drawTo = nullptr;
    animelogon::blur::Margins margins;
    if (sigma > 0.0f && blur_) {
        margins = SeamMargins(t.canvas, t.rect, width, height, sigma);
        drawTo = blur_->Begin(width, height, sigma, margins, size.Format);
        if (!drawTo && !blurFailed_) {
            ALOG(L"present: no room for the wallpaper blur at %ux%u -- drawn sharp", width, height);
            blurFailed_ = true;
        }
    }
    const bool blurred = drawTo != nullptr;
    // The stack in the steps it is drawn in: one step, all the components, unless a layer covers any.
    const bool components = ShowsComponents(i);
    if (components) Settle(i);
    static const std::vector<Step> kNothing;
    const std::vector<Step> &steps = components ? stacks_[i].steps : kNothing;
    const bool covering = placed && steps.size() > 1 && t.wallpaper.Covering() && TakesShapes();
    const bool layers = placed && steps.size() > 1 && !t.wallpaper.Divided() && !t.wallpaper.Covering();
    // Where the layers' shapes lie: as the wallpaper does. The still is the display's own picture, which
    // shows the wallpaper as it lies there.
    layout::Mapping over = m;
    if ((layers || covering) && pic.kind == Picture::Kind::Still)
        over = layout::Map(t.wallpaper.width, t.wallpaper.height, t.canvas, t.rect, t.wallpaper.fit, t.wallpaper.focus);
    auto placeLayer = [&](const animelogon::blur::Margins &past) {
        LayerParams l{{over.scaleX, over.scaleY},
                      {over.offsetX - (float)past.left * over.scaleX, over.offsetY - (float)past.top * over.scaleY},
                      {p.liveScale[0], p.liveScale[1]},
                      {p.liveOffset[0], p.liveOffset[1]}};
        // The frames of a scene are pictures of the display, on which the scene lies as its still does.
        if (pic.sceneFramed) {
            std::copy(l.scale, l.scale + 2, l.liveScale);
            std::copy(l.offset, l.offset + 2, l.liveOffset);
        }
        return l;
    };
    auto setShape = [&](const Step &step, const animelogon::blur::Margins &past) {
        const LayerParams l = placeLayer(past);
        context_->UpdateSubresource(layerConstants_.Get(), 0, nullptr, &l, 0, 0);
        const auto image = images_.find(step.shape);
        views[kViews] = image == images_.end() ? nullptr : image->second.texture.view.Get();
    };
    if (!blurred) {
        drawTo = rtv.Get();
        margins = {};
    }
    if (margins.Any()) {
        // The window's pixel (x, y) is the picture's (x + left, y + top).
        p.offset[0] -= (float)margins.left * p.scale[0];
        p.offset[1] -= (float)margins.top * p.scale[1];
        p.liveOffset[0] -= (float)margins.left * p.liveScale[0];
        p.liveOffset[1] -= (float)margins.top * p.liveScale[1];
    }
    // Draws `params` over the whole of `to`, which reaches `past` the window, with `shader`, everything it
    // needs set: the blur and the components leave the device as they used it.
    // `only`: no more than this part of it.
    auto draw = [&](const Params &params, ID3D11PixelShader *shader, ID3D11ShaderResourceView *const *resources, UINT count,
                    ID3D11RenderTargetView *to, const animelogon::blur::Margins &past, const RECT *only = nullptr) {
        context_->UpdateSubresource(constants_.Get(), 0, nullptr, &params, 0, 0);
        D3D11_VIEWPORT vp{0.0f, 0.0f, (float)(width + past.left + past.right), (float)(height + past.top + past.bottom), 0.0f, 1.0f};
        if (only) vp = {(float)only->left, (float)only->top, (float)(only->right - only->left), (float)(only->bottom - only->top), 0.0f, 1.0f};
        context_->RSSetViewports(1, &vp);
        context_->OMSetRenderTargets(1, &to, nullptr);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->IASetInputLayout(nullptr);
        context_->VSSetShader(vs_.Get(), nullptr, 0);
        context_->PSSetShader(shader, nullptr, 0);
        ID3D11Buffer *cb[] = {constants_.Get(), layerConstants_.Get(), ownConstants_.Get()};
        context_->PSSetConstantBuffers(0, count > kViewsWithShape ? 3 : count > kViews ? 2 : 1, cb);
        ID3D11SamplerState *samplers[] = {sampler_.Get()};
        context_->PSSetSamplers(0, 1, samplers);
        context_->PSSetShaderResources(0, count, resources);
        context_->Draw(3, 0);
        ID3D11ShaderResourceView *unset[kViewsWithCover] = {};
        context_->PSSetShaderResources(0, count, unset);
        context_->OMSetRenderTargets(0, nullptr, nullptr);
    };
    if (divided) {
        // A scene in pieces, the components between them: what is under the lowest, then each step's components
        // and the piece over them, all of the still, of the live scene, or of one fading in over the other. Or a
        // picture likewise, whose pieces are there by themselves and what is under them is got back from it.
        const std::vector<plan::Layer> &at = t.wallpaper.layers;
        const bool own = t.wallpaper.OwnLayers(), parts = own || HasStillParts(t.wallpaper), live = views[3] && pic.pieces.size() == at.size();
        if (!live) p.mix = 0.0f;
        const float mix = p.mix;
        // From the UV of a picture to that of the part of layer `k` that is held.
        struct Placed {
            float scale[2], offset[2];
        };
        const auto placedIn = [&](size_t k) {
            const Texture &held = images_[at[k].shape].texture;
            const float w = (float)(held.part.right - held.part.left), h = (float)(held.part.bottom - held.part.top);
            return Placed{{held.width / w, held.height / h}, {-held.part.left / w, -held.part.top / h}};
        };
        const auto piece = [&](size_t k, float shown, ID3D11BlendState *blend, ID3D11RenderTargetView *to) {
            Params q = p;
            q.source = 4.0f;
            q.mix = shown;
            ID3D11ShaderResourceView *of[kViews] = {};
            if (parts) of[2] = images_[own ? at[k].shape : t.wallpaper.stillParts[k + 1]].texture.view.Get();
            if (live) of[3] = pic.pieces[k].view;
            RECT only{0, 0, (LONG)(width + margins.left + margins.right), (LONG)(height + margins.top + margins.bottom)};
            // Where it reaches on this window, with a pixel more for what is blended in between pixels. To be
            // blurred it is drawn everywhere, for its cover to take the place of the piece's before it.
            if ((own || shown >= 1.0f) && blend != gather_.Get()) {
                const Texture *held = own ? &images_[at[k].shape].texture : nullptr;
                const RECT &r = own ? held->part : pic.pieces[k].reach;
                const float *scale = own ? q.scale : q.liveScale, *offset = own ? q.offset : q.liveOffset;
                const int w = own ? held->width : pic.sceneW, h = own ? held->height : pic.sceneH;
                const auto on = [](LONG v, int pixels, float by, float from) { return ((double)v / pixels - from) / by; };
                only.left = std::max(only.left, (LONG)std::floor(on(r.left, w, scale[0], offset[0])) - 1);
                only.right = std::min(only.right, (LONG)std::ceil(on(r.right, w, scale[0], offset[0])) + 1);
                only.top = std::max(only.top, (LONG)std::floor(on(r.top, h, scale[1], offset[1])) - 1);
                only.bottom = std::min(only.bottom, (LONG)std::ceil(on(r.bottom, h, scale[1], offset[1])) + 1);
                if (r.right <= r.left || only.right <= only.left || only.bottom <= only.top) return;
            }
            if (own) {
                const Placed on = placedIn(k);
                for (int c = 0; c < 2; ++c) q.offset[c] = q.offset[c] * on.scale[c] + on.offset[c], q.scale[c] *= on.scale[c];
            }
            context_->OMSetBlendState(blend, nullptr, 0xffffffff);
            draw(q, ps_.Get(), of, kViews, to, margins, &only);
            context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        };
        ComPtr<IDXGISurface> surface;
        if (components && FAILED(back->QueryInterface(IID_PPV_ARGS(&surface)))) componentsFailed_ = true;
        const auto lay = [&](const Step &step, float shown) {
            if (componentsFailed_ || step.instances.empty() || shown <= 0.0f) return;
            if (components_->Draw(surface.Get(), width, height, i, step.instances, componentOpacity_ * shown)) return;
            ALOG(L"present: the components could not be drawn -- continuing without them");
            componentsFailed_ = true;
        };
        // Drawn whole where nothing is to lie between the pieces: the components are elsewhere, or they wait for
        // the live scene because the still is there only whole, and that then fades out over the live one.
        const bool whole = !parts && mix < 1.0f, between = components && !whole && (!blurred || blur_->TakesPieces());
        const float under = parts ? 1.0f : pic.covered;
        Params base = p;
        if (whole && mix > 0.0f) base.mix = 1.0f;
        if (own && between) {
            OwnParams from;
            from.count = (float)at.size();
            for (size_t k = 0; k < at.size(); ++k) {
                const Placed on = placedIn(k);
                from.placed[k][0] = on.scale[0], from.placed[k][1] = on.scale[1];
                from.placed[k][2] = on.offset[0], from.placed[k][3] = on.offset[1];
                views[kViewsWithShape + k] = images_[at[k].shape].texture.view.Get();
            }
            context_->UpdateSubresource(ownConstants_.Get(), 0, nullptr, &from, 0, 0);
        }
        draw(base, own && between ? under_.Get() : ps_.Get(), views, own && between ? kViewsWithOwn : kViews, drawTo, margins);
        if (!between && !own) {
            if (!whole || mix > 0.0f)
                for (size_t k = 0; k < at.size(); ++k) piece(k, whole ? 1.0f : mix, over_.Get(), drawTo);
            if (whole && mix > 0.0f) {
                Params out = p;
                out.source = 5.0f;
                out.mix = 1.0f - mix;
                context_->OMSetBlendState(over_.Get(), nullptr, 0xffffffff);
                draw(out, ps_.Get(), views, kViews, drawTo, margins);
                context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
            }
        }
        if (blurred) blur_->End(context_.Get(), rtv.Get());
        for (size_t k = 0; k < steps.size(); ++k) {
            lay(steps[k], k < at.size() ? under : 1.0f);
            if (!between || k >= at.size()) continue;
            if (blurred) {
                piece(k, mix, gather_.Get(), blur_->Piece());
                if (!blur_->EndPiece(context_.Get())) continue;
                context_->OMSetBlendState(over_.Get(), nullptr, 0xffffffff);
                blur_->DrawPiece(context_.Get(), rtv.Get());
                context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
            } else {
                piece(k, mix, over_.Get(), drawTo);
            }
        }
        return true;
    }
    if (covering) {
        // A plugin's picture with the components between its layers: the whole of it, then each step's components and
        // the picture again over them, as far as the layer and those over it cover it. The cover is the still's, the
        // live frame's, or of one fading in over the other, as the picture is; without the still's the components
        // under the layers wait for the live frames.
        const std::vector<plan::Layer> &at = t.wallpaper.layers;
        const bool ofStill = HasStillCover(t.wallpaper), live = pic.kind == Picture::Kind::Scene && pic.cover[0] && pic.sceneMix > 0;
        const size_t pictures = animelogon::pluginipc::CoversOf((uint32_t)t.wallpaper.pluginLayers);
        ID3D11ShaderResourceView *with[kViewsWithCover] = {};
        std::copy(views, views + kViews, with);
        for (size_t n = 0; n < pictures; ++n) {
            if (ofStill) with[kStillCover + n] = images_[t.wallpaper.stillCovers[n]].texture.view.Get();
            if (live) with[kLiveCover + n] = pic.cover[n];
        }
        const auto setCover = [&](size_t k, const animelogon::blur::Margins &past) {
            LayerParams l = placeLayer(past);
            l.of[at[k].channel] = 1.0f;
            if (k + 1 < at.size()) l.above[at[k + 1].channel] = 1.0f;
            l.coverMix = !ofStill ? 1.0f : pic.kind == Picture::Kind::Scene ? pic.sceneMix : 0.0f;
            context_->UpdateSubresource(layerConstants_.Get(), 0, nullptr, &l, 0, 0);
        };
        const bool covers = ofStill || live;
        draw(p, ps_.Get(), views, kViews, drawTo, margins);
        bool soft = false;  // the cover is blurred too
        if (blurred) {
            blur_->End(context_.Get(), rtv.Get());
            soft = covers;
            for (size_t n = 0; n < pictures && soft; ++n) {
                std::unique_ptr<GpuBlur> &blur = coverBlur_[n];
                if (!blur) {
                    blur = std::make_unique<GpuBlur>();
                    if (!blur->Create(device_.Get()) || !blur->TakesShapes()) ALOG(L"present: the blur of a plugin's layers is unavailable -- their edges stay sharp");
                }
                ID3D11RenderTargetView *to = blur->Begin(width, height, sigma, margins, size.Format);
                // The shader draws the first of those it is given.
                ID3D11ShaderResourceView *one[kViewsWithCover] = {};
                std::copy(views, views + kViews, one);
                one[kStillCover] = with[kStillCover + n];
                one[kLiveCover] = with[kLiveCover + n];
                setCover(0, margins);
                if (to) draw(p, cover_.Get(), one, kViewsWithCover, to, margins);
                soft = to && blur->End(context_.Get(), nullptr, true);
            }
        }
        ComPtr<IDXGISurface> surface;
        if (FAILED(back->QueryInterface(IID_PPV_ARGS(&surface)))) componentsFailed_ = true;
        for (size_t k = 0; k < steps.size() && !componentsFailed_; ++k) {
            const float shown = k < at.size() && !ofStill ? pic.covered : 1.0f;
            if (!steps[k].instances.empty() && shown > 0.0f &&
                !components_->Draw(surface.Get(), width, height, i, steps[k].instances, componentOpacity_ * shown)) {
                // The wallpaper goes on without them.
                ALOG(L"present: the components could not be drawn -- continuing without them");
                componentsFailed_ = true;
            }
            if (k >= at.size() || !covers || (blurred && !soft)) continue;
            context_->OMSetBlendState(over_.Get(), nullptr, 0xffffffff);
            if (blurred) {
                const GpuBlur *const cells[animelogon::pluginipc::kCovers] = {coverBlur_[0].get(), pictures > 1 ? coverBlur_[1].get() : nullptr};
                blur_->DrawThroughCover(context_.Get(), rtv.Get(), cells, at[k].channel, k + 1 < at.size() ? at[k + 1].channel : -1);
            } else {
                setCover(k, {});
                draw(p, throughCover_.Get(), with, kViewsWithCover, rtv.Get(), {});
            }
            context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        }
        return true;
    }
    // The wallpaper, the lowest layer's shape beside it when both are to be blurred.
    if (blurred && layers) {
        setShape(steps.front(), margins);
        draw(p, withShape_.Get(), views, kViewsWithShape, drawTo, margins);
    } else {
        draw(p, ps_.Get(), views, kViews, drawTo, margins);
    }
    if (blurred) blur_->End(context_.Get(), rtv.Get(), layers);
    // The stack: each step's components over what is there, then its layer over them.
    ComPtr<IDXGISurface> surface;
    if (components && FAILED(back->QueryInterface(IID_PPV_ARGS(&surface)))) componentsFailed_ = true;
    for (size_t k = 0; k < steps.size() && !componentsFailed_; ++k) {
        const Step &step = steps[k];
        if (!step.instances.empty() && !components_->Draw(surface.Get(), width, height, i, step.instances, componentOpacity_)) {
            // The wallpaper goes on without them.
            ALOG(L"present: the components could not be drawn -- continuing without them");
            componentsFailed_ = true;
        }
        if (step.shape.empty() || !placed) continue;
        // The shape of a layer over the lowest is blurred in its turn, with the wallpaper.
        if (blurred && k > 0) {
            setShape(step, margins);
            draw(p, withShape_.Get(), views, kViewsWithShape, blur_->Begin(width, height, sigma, margins, size.Format), margins);
            blur_->End(context_.Get(), nullptr, true);
        }
        context_->OMSetBlendState(over_.Get(), nullptr, 0xffffffff);
        if (blurred) {
            blur_->DrawThroughShape(context_.Get(), rtv.Get());
        } else {
            setShape(step, {});
            draw(p, throughShape_.Get(), views, kViewsWithShape, rtv.Get(), {});
        }
        context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    }
    // A plugin's characters, over the components (plugins.h): placed as its frame is, faded in
    // with it, and as dark as the theme's brightness makes the frame under them.
    if (pic.kind == Picture::Kind::Scene && pic.front && pic.sceneMix > 0 && placed) {
        Params f = p;
        f.source = 3.0f;
        f.scale[0] = p.liveScale[0];
        f.scale[1] = p.liveScale[1];
        // In the window itself, not in the blur's larger picture of the wall around it.
        f.offset[0] = p.liveOffset[0] + (float)margins.left * p.liveScale[0];
        f.offset[1] = p.liveOffset[1] + (float)margins.top * p.liveScale[1];
        context_->OMSetBlendState(over_.Get(), nullptr, 0xffffffff);
        ID3D11ShaderResourceView *front[kViews] = {nullptr, nullptr, pic.front};
        draw(f, ps_.Get(), front, kViews, rtv.Get(), {});
        context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    }
    return true;
}

bool Presenter::Hold(const std::vector<size_t> &which, const std::vector<Picture> &pictures) {
    beforeShows_ = 1.0f;
    before_.clear();
    if (!device_ || lost_ || !over_) return false;
    for (size_t i : which) {
        if (i >= targets_.size()) continue;
        const RECT &r = targets_[i].rect;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = (UINT)std::max(1L, r.right - r.left);
        d.Height = (UINT)std::max(1L, r.bottom - r.top);
        d.MipLevels = 1;
        d.ArraySize = 1;
        // Kept as its display's composition holds it: on an HDR one, with what is past SDR white.
        d.Format = LightOf(i).hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        HRESULT hr = device_->CreateTexture2D(&d, nullptr, &texture);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(texture.Get(), nullptr, &view);
        if (FAILED(hr)) ALOG(L"present: no room to keep the picture of %ux%u that is giving way (0x%08X)", d.Width, d.Height, hr);
        else {
            // An HDR display's picture with its HDR still, as DrawLit draws it.
            const displaylight::Light light = LightOf(i);
            litWhite_ = light.hdr ? light.sdrWhite : 0.0f;
            if (DrawPicture(i, i < pictures.size() ? pictures[i] : Picture{}, 0.0f, texture.Get())) before_[i] = std::move(view);
            litWhite_ = 0.0f;
        }
    }
    return Covered();
}

void Presenter::Cover(float shows) {
    beforeShows_ = std::clamp(shows, 0.0f, 1.0f);
    if (beforeShows_ <= 0.0f) before_.clear();
}

bool Presenter::LayBefore(size_t i, ID3D11Texture2D *back) {
    const auto before = before_.find(i);
    if (before == before_.end()) return true;
    D3D11_TEXTURE2D_DESC size{};
    back->GetDesc(&size);
    ComPtr<ID3D11RenderTargetView> rtv;
    if (const HRESULT hr = device_->CreateRenderTargetView(back, nullptr, &rtv); FAILED(hr)) {
        if (IsLost(hr)) Lose(L"CreateRenderTargetView", hr);
        else DeviceLost();
        return false;
    }
    // Pixel for pixel: it is as large as the display.
    Params p{};
    p.source = 5.0f;
    p.mix = beforeShows_;
    p.scale[0] = 1.0f / (float)size.Width;
    p.scale[1] = 1.0f / (float)size.Height;
    context_->UpdateSubresource(constants_.Get(), 0, nullptr, &p, 0, 0);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, (float)size.Width, (float)size.Height, 0.0f, 1.0f};
    context_->RSSetViewports(1, &vp);
    context_->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    context_->OMSetBlendState(over_.Get(), nullptr, 0xffffffff);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(vs_.Get(), nullptr, 0);
    context_->PSSetShader(ps_.Get(), nullptr, 0);
    context_->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    ID3D11ShaderResourceView *views[kViews] = {nullptr, nullptr, before->second.Get()};
    context_->PSSetShaderResources(0, kViews, views);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView *none[kViews] = {};
    context_->PSSetShaderResources(0, kViews, none);
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    return true;
}

bool Presenter::Render(const std::vector<Picture> &pictures, float dim, float opacity) {
    if (!device_ || lost_) return false;
    Relight();
    if (lost_) return false;
    if (!windows_.empty() && wall_) {
        // One swap chain for every display: each display's picture drawn as into a chain of its own, copied to where the
        // display lies in it, and presented once, so that the compositor takes all of them from the same frame.
        ComPtr<ID3D11Texture2D> back;
        HRESULT hr = windows_.front().swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
        if (FAILED(hr)) {
            if (IsLost(hr)) Lose(L"GetBuffer of the displays' swap chain", hr);
            else DeviceLost();
            return false;
        }
        for (Window &w : windows_) {
            const size_t i = w.shows;
            if (i >= targets_.size()) continue;
            if (w.hdr) {
                if (!DrawLit(i, i < pictures.size() ? pictures[i] : Picture{}, dim, w.sdrWhite, back.Get(), w.at, w.width, w.height)) return false;
                continue;
            }
            if (!Draw(i, i < pictures.size() ? pictures[i] : Picture{}, dim, w.own.Get())) return false;
            context_->CopySubresourceRegion(back.Get(), 0, (UINT)w.at.x, (UINT)w.at.y, 0, w.own.Get(), 0, nullptr);
        }
        hr = windows_.front().swapChain->Present(0, 0);
        if (FAILED(hr)) {
            if (IsLost(hr)) Lose(L"Present of the displays' swap chain", hr);
            return false;
        }
    }
    for (Window &w : windows_) {
        if (wall_) break;
        // Everything a window is drawn with is its own target's, found by the index it keeps.
        const size_t i = w.shows;
        if (i >= targets_.size()) continue;
        ComPtr<ID3D11Texture2D> back;
        HRESULT hr = w.swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
        if (FAILED(hr)) {
            if (IsLost(hr)) Lose(L"GetBuffer of a display's swap chain", hr);
            else DeviceLost();
            return false;
        }
        const Picture &picture = i < pictures.size() ? pictures[i] : Picture{};
        if (!(w.hdr ? DrawLit(i, picture, dim, w.sdrWhite, back.Get()) : Draw(i, picture, dim, back.Get()))) return false;
        hr = w.swapChain->Present(0, 0);
        if (FAILED(hr)) {
            if (IsLost(hr)) Lose(L"Present of a display's swap chain", hr);
            return false;
        }
    }
    const bool moved = leaveScale_ != leaveScaleSaid_ || leaveRise_ != leaveRiseSaid_;
    if (moved) {
        leaveScaleSaid_ = leaveScale_;
        leaveRiseSaid_ = leaveRise_;
        for (Window &w : windows_) {
            if (w.shows >= targets_.size()) continue;
            const Target &t = targets_[w.shows];
            const layout::Leave l = layout::LeaveOf(t.rect, t.canvas, leaveScale_, leaveRise_);
            // A shared chain is first moved to the window (CreateWindows), then moved as a chain of its own would be.
            w.visual->SetTransform(D2D1::Matrix3x2F::Translation((float)-w.at.x, (float)-w.at.y) *
                                   D2D1::Matrix3x2F::Scale(l.scale, l.scale, D2D1::Point2F(l.centreX, l.centreY)) *
                                   D2D1::Matrix3x2F::Translation(0.0f, l.dy));
        }
    }
    if (opacity != opacity_ || moved) {
        opacity_ = opacity;
        for (Window &w : windows_) w.effect->SetOpacity(opacity);
        if (FAILED(dcomp_->Commit())) return false;
    }
    return true;
}
