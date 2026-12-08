#include "presenter.h"

#include <d2d1_1helper.h>
#include <d3d10.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>

#include <cstring>
#include <mutex>
#include <thread>

#include "animelogon/files.h"
#include "animelogon/layers.h"
#include "animelogon/log.h"
#include "animelogon/text.h"
#include "animelogon/blur.h"
#include "componentlayer.h"
#include "composepace.h"
#include "gpublur.h"
#include "layout.h"
#include "picture.h"
#include "video_ps.h"
#include "video_throughshape.h"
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
};
static_assert(sizeof(Params) % 16 == 0, "constant buffer size");

// video.hlsl's cbuffer Layer.
struct LayerParams {
    float scale[2];
    float offset[2];
    float liveScale[2];
    float liveOffset[2];
};

// The shader resources video.hlsl reads: t0 and t1 the video's planes, t2 a picture, t3 a scene over it,
// t4 and t5 the planes of the video's outgoing frame where its loop crossfades, t6 a layer's shape.
constexpr UINT kViews = 6, kViewsWithShape = 7;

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
    // Without the blur the logon screen still works: a theme that asks for it is drawn sharp.
    blur_ = std::make_unique<GpuBlur>();
    if (!blur_->Create(device_.Get())) {
        ALOG(L"present: the wallpaper blur is unavailable -- blurred wallpapers are drawn sharp");
        blur_.reset();
    }
    return true;
}

bool Presenter::TakesShapes() {
    if (throughShape_ && withShape_ && layerConstants_) return true;
    if (shapesFailed_ || !device_) return false;
    D3D11_BUFFER_DESC b{};
    b.ByteWidth = sizeof(LayerParams);
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    shapesFailed_ = FAILED(device_->CreatePixelShader(g_throughshape, sizeof(g_throughshape), nullptr, &throughShape_)) ||
                    FAILED(device_->CreatePixelShader(g_withshape, sizeof(g_withshape), nullptr, &withShape_)) ||
                    FAILED(device_->CreateBuffer(&b, nullptr, &layerConstants_)) || (blur_ && !blur_->TakesShapes());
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
        pixels.resize((size_t)w * h * 4);
        hr = bgra->CopyPixels(nullptr, w * 4, (UINT)pixels.size(), pixels.data());
    }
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
    Read(id, path, gain, offset, false);
}

void Presenter::RequestShape(const std::wstring &path) { Read(path, path, 1.0f, 0.0f, true); }

void Presenter::Read(const std::wstring &id, const std::wstring &path, float gain, float offset, bool shape) {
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
        std::thread([job, device, path, gain, offset, shape] {
            picture::Image image;
            std::wstring why;
            Texture texture;
            if (shape) {
                animelogon::files::Shape s;
                if (animelogon::files::ReadShape(path, &s, &why)) {
                    const HRESULT hr = MakeView(device.Get(), s.pixels.data(), s.width, s.height, &texture.view, DXGI_FORMAT_R8_UNORM);
                    texture.width = s.width;
                    texture.height = s.height;
                    if (FAILED(hr)) {
                        texture.view.Reset();
                        why = animelogon::Format(L"its %dx%d texture could not be made (0x%08X)", s.width, s.height, hr);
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

void Presenter::KeepImages(const std::set<std::wstring> &ids) {
    for (auto it = images_.begin(); it != images_.end();) it = ids.count(it->first) ? std::next(it) : images_.erase(it);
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
        const auto it = images_.find(target.wallpaper.path);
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
    blur_.reset();
    throughShape_.Reset();
    withShape_.Reset();
    layerConstants_.Reset();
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
}

bool Presenter::DeviceLost() {
    if (!device_) return false;
    if (!lost_ && device_->GetDeviceRemovedReason() != S_OK) lost_ = true;
    return lost_;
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
    for (const size_t index : layout::WithArea(rects)) {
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
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width = w.width;
        d.Height = w.height;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 2;
        d.Scaling = DXGI_SCALING_STRETCH;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        HRESULT hr = factory_->CreateSwapChainForComposition(device_.Get(), &d, nullptr, &w.swapChain);
        if (SUCCEEDED(hr)) hr = dcomp_->CreateTargetForHwnd(w.hwnd, TRUE, &w.target);
        if (SUCCEEDED(hr)) hr = dcomp_->CreateVisual(&w.visual);
        if (SUCCEEDED(hr)) hr = dcomp_->CreateEffectGroup(&w.effect);
        if (SUCCEEDED(hr)) hr = w.visual->SetContent(w.swapChain.Get());
        if (SUCCEEDED(hr)) hr = w.effect->SetOpacity(1.0f);
        if (SUCCEEDED(hr)) hr = w.visual->SetEffect(w.effect.Get());
        if (SUCCEEDED(hr)) hr = w.target->SetRoot(w.visual.Get());
        if (FAILED(hr)) {
            ALOG(L"present: composition setup failed (0x%08X)", hr);
            if (IsLost(hr)) lost_ = true;
            DestroyWindow(w.hwnd);
            DestroyWindows();
            return false;
        }
        windows_.push_back(std::move(w));
    }
    opacity_ = 1.0f;
    // Black until there is a picture to show.
    std::vector<Picture> none(targets_.size());
    if (!Render(none, 1.0f, 1.0f)) return false;
    return !windows_.empty() && SUCCEEDED(dcomp_->Commit());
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
        if (hit) {  // a slider's track and the box where the screen's points are
            hit->fromX += (float)t.rect.left, hit->toX += (float)t.rect.left, hit->left += (float)t.rect.left, hit->right += (float)t.rect.left;
            hit->fromY += (float)t.rect.top, hit->toY += (float)t.rect.top, hit->top += (float)t.rect.top, hit->bottom += (float)t.rect.top;
        }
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
        for (press::Hit &h : hits) {  // in the screen's pixels, as the points are
            h.fromX += (float)t.rect.left, h.toX += (float)t.rect.left, h.left += (float)t.rect.left, h.right += (float)t.rect.left;
            h.fromY += (float)t.rect.top, h.toY += (float)t.rect.top, h.top += (float)t.rect.top, h.bottom += (float)t.rect.top;
        }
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

bool Presenter::DrawPrimaryComponents(IDXGISurface *surface, UINT width, UINT height) {
    if (windows_.empty() || !components_ || componentsFailed_ || componentOpacity_ <= 0.0f || componentsPerTarget_.empty() ||
        componentsPerTarget_[0].empty() || windows_[0].shows >= targets_.size() || !targets_[windows_[0].shows].showComponents)
        return false;
    return components_->Draw(surface, width, height, 0, componentsPerTarget_[0], componentOpacity_, true);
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
    if (!device_ || i >= targets_.size()) return false;
    const Target &t = targets_[i];
    D3D11_TEXTURE2D_DESC size{};
    back->GetDesc(&size);
    const UINT width = size.Width, height = size.Height;
    ComPtr<ID3D11RenderTargetView> rtv;
    const HRESULT hr = device_->CreateRenderTargetView(back, nullptr, &rtv);
    if (FAILED(hr)) {
        if (IsLost(hr) || DeviceLost()) lost_ = true;
        return false;
    }
    Params p{};
    // The theme's brightness darkens its wallpaper further. Not the still: the sign-in
    // background it is was baked with that brightness already (bake.h).
    p.dim = pic.kind == Picture::Kind::Still ? dim : 1.0f - (1.0f - dim) * t.wallpaper.brightness;
    ID3D11ShaderResourceView *views[kViewsWithShape] = {};
    bool placed = false;
    layout::Mapping m;
    switch (pic.kind) {
    case Picture::Kind::Video:
        if (pic.frame && pic.videoW > 0 && pic.videoH > 0) {
            m = layout::Map(pic.videoW, pic.videoH, t.canvas, t.rect, t.wallpaper.fit, t.wallpaper.focus);
            p.source = 1.0f;
            p.uvMax[0] = pic.frame->uMax;
            p.uvMax[1] = pic.frame->vMax;
            p.fullRange = pic.frame->fullRange ? 1.0f : 0.0f;
            views[0] = pic.frame->luma;
            views[1] = pic.frame->chroma;
            if (pic.frame->from > 0.0f && pic.frame->fromLuma && pic.frame->fromChroma) {
                p.mix = pic.frame->from;
                p.fromUvMax[0] = pic.frame->fromUMax;
                p.fromUvMax[1] = pic.frame->fromVMax;
                views[4] = pic.frame->fromLuma;
                views[5] = pic.frame->fromChroma;
            }
            placed = true;
        }
        break;
    case Picture::Kind::Scene:
    case Picture::Kind::Wallpaper: {
        animelogon::Scaling fit = animelogon::Scaling::Fill;
        if (const Texture *texture = WallpaperTexture(t, &fit)) {
            m = layout::Map(texture->width, texture->height, t.canvas, t.rect, fit, t.wallpaper.focus);
            p.source = 2.0f;
            views[2] = texture->view.Get();
            if (pic.kind == Picture::Kind::Scene && pic.scene && pic.sceneMix > 0) {
                views[3] = pic.scene;
                p.mix = pic.sceneMix;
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
        drawTo = blur_->Begin(width, height, sigma, margins);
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
    const bool layers = placed && steps.size() > 1;
    // Where the layers' shapes lie: as the wallpaper does. The still is the display's own picture, which
    // shows the wallpaper as it lies there.
    layout::Mapping over = m;
    if (layers && pic.kind == Picture::Kind::Still)
        over = layout::Map(t.wallpaper.width, t.wallpaper.height, t.canvas, t.rect, t.wallpaper.fit, t.wallpaper.focus);
    auto setShape = [&](const Step &step, const animelogon::blur::Margins &past) {
        LayerParams l{{over.scaleX, over.scaleY},
                      {over.offsetX - (float)past.left * over.scaleX, over.offsetY - (float)past.top * over.scaleY},
                      {p.liveScale[0], p.liveScale[1]},
                      {p.liveOffset[0], p.liveOffset[1]}};
        // The frames of a scene are pictures of the display, on which the scene lies as its still does.
        if (pic.sceneFramed) {
            std::copy(l.scale, l.scale + 2, l.liveScale);
            std::copy(l.offset, l.offset + 2, l.liveOffset);
        }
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
    auto draw = [&](const Params &params, ID3D11PixelShader *shader, ID3D11ShaderResourceView *const *resources, UINT count,
                    ID3D11RenderTargetView *to, const animelogon::blur::Margins &past) {
        context_->UpdateSubresource(constants_.Get(), 0, nullptr, &params, 0, 0);
        D3D11_VIEWPORT vp{0.0f, 0.0f, (float)(width + past.left + past.right), (float)(height + past.top + past.bottom), 0.0f, 1.0f};
        context_->RSSetViewports(1, &vp);
        context_->OMSetRenderTargets(1, &to, nullptr);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->IASetInputLayout(nullptr);
        context_->VSSetShader(vs_.Get(), nullptr, 0);
        context_->PSSetShader(shader, nullptr, 0);
        ID3D11Buffer *cb[] = {constants_.Get(), layerConstants_.Get()};
        context_->PSSetConstantBuffers(0, count > kViews ? 2 : 1, cb);
        ID3D11SamplerState *samplers[] = {sampler_.Get()};
        context_->PSSetSamplers(0, 1, samplers);
        context_->PSSetShaderResources(0, count, resources);
        context_->Draw(3, 0);
        ID3D11ShaderResourceView *unset[kViewsWithShape] = {};
        context_->PSSetShaderResources(0, count, unset);
        context_->OMSetRenderTargets(0, nullptr, nullptr);
    };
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
            draw(p, withShape_.Get(), views, kViewsWithShape, blur_->Begin(width, height, sigma, margins), margins);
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

bool Presenter::Render(const std::vector<Picture> &pictures, float dim, float opacity) {
    if (!device_ || lost_) return false;
    for (Window &w : windows_) {
        // Everything a window is drawn with is its own target's, found by the index it keeps.
        const size_t i = w.shows;
        if (i >= targets_.size()) continue;
        ComPtr<ID3D11Texture2D> back;
        HRESULT hr = w.swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
        if (FAILED(hr)) {
            if (IsLost(hr) || DeviceLost()) lost_ = true;
            return false;
        }
        if (!Draw(i, i < pictures.size() ? pictures[i] : Picture{}, dim, back.Get())) return false;
        hr = w.swapChain->Present(0, 0);
        if (FAILED(hr)) {
            if (IsLost(hr)) lost_ = true;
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
            w.visual->SetTransform(D2D1::Matrix3x2F::Scale(l.scale, l.scale, D2D1::Point2F(l.centreX, l.centreY)) *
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
