#include "animelogon/componentimages.h"

#include <windows.h>
#include <d2d1_3.h>
#include <d3d11.h>
#include <propidl.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <optional>

#include "animelogon/secure.h"
#include "animelogon/text.h"

using Microsoft::WRL::ComPtr;

namespace animelogon {
namespace {

bool IsSvg(const std::wstring &asset) {
    if (asset.size() < 4) return false;
    std::wstring ext = asset.substr(asset.size() - 4);
    for (wchar_t &c : ext) c = (wchar_t)towlower(c);
    return ext == L".svg";
}

// Draws an SVG document with Direct2D, its longer side `side` pixels.
bool DrawSvg(const std::vector<uint8_t> &bytes, int side, image::Picture *out, std::wstring *why) {
    ComPtr<ID3D11Device> d3d;
    HRESULT hr = E_FAIL;
    for (const D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        hr = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                               &d3d, nullptr, nullptr);
        if (SUCCEEDED(hr)) break;
    }
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<ID2D1Device> device;
    ComPtr<ID2D1DeviceContext> dc;
    ComPtr<ID2D1DeviceContext5> dc5;
    if (FAILED(hr) || FAILED(d3d.As(&dxgi)) || FAILED(D2D1CreateDevice(dxgi.Get(), nullptr, &device)) ||
        FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc)) || FAILED(dc.As(&dc5))) {
        *why = L"cannot be drawn: Direct2D's SVG support is not available";
        return false;
    }
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(bytes.data(), (UINT)bytes.size()));
    ComPtr<ID2D1SvgDocument> doc;
    ComPtr<ID2D1SvgElement> root;
    if (stream && SUCCEEDED(dc5->CreateSvgDocument(stream.Get(), D2D1::SizeF((float)side, (float)side), &doc)))
        doc->GetRoot(&root);
    if (!root) {
        *why = L"is not an SVG Direct2D can read";
        return false;
    }
    // Its own size: the view box, or failing that its width and height.
    float w = 0.0f, h = 0.0f;
    D2D1_SVG_VIEWBOX box{};
    const bool viewBox = SUCCEEDED(root->GetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &box, sizeof(box))) &&
                         box.width > 0.0f && box.height > 0.0f;
    if (viewBox) {
        w = box.width;
        h = box.height;
    } else {
        D2D1_SVG_LENGTH lw{}, lh{};
        if (SUCCEEDED(root->GetAttributeValue(L"width", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &lw, sizeof(lw))) &&
            SUCCEEDED(root->GetAttributeValue(L"height", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &lh, sizeof(lh))) &&
            lw.units == D2D1_SVG_LENGTH_UNITS_NUMBER && lh.units == D2D1_SVG_LENGTH_UNITS_NUMBER) {
            w = lw.value;
            h = lh.value;
        }
    }
    if (!(w > 0.0f && h > 0.0f && std::isfinite(w) && std::isfinite(h))) w = h = (float)side;
    const float scale = (float)side / std::max(w, h);
    const UINT ow = (UINT)std::clamp((int)std::lround(w * scale), 1, side);
    const UINT oh = (UINT)std::clamp((int)std::lround(h * scale), 1, side);
    // With a view box the document scales itself to the viewport; without one it is drawn scaled.
    if (viewBox) {
        doc->SetViewportSize(D2D1::SizeF((float)ow, (float)oh));
    } else {
        doc->SetViewportSize(D2D1::SizeF(w, h));
        dc->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
    }
    const D2D1_PIXEL_FORMAT format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    ComPtr<ID2D1Bitmap1> target, readable;
    const D2D1_BITMAP_PROPERTIES1 targetProps = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format);
    const D2D1_BITMAP_PROPERTIES1 readProps =
        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format);
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(ow, oh), nullptr, 0, &targetProps, &target)) ||
        FAILED(dc->CreateBitmap(D2D1::SizeU(ow, oh), nullptr, 0, &readProps, &readable))) {
        *why = L"could not be drawn";
        return false;
    }
    dc->SetTarget(target.Get());
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc5->DrawSvgDocument(doc.Get());
    hr = dc->EndDraw();
    dc->SetTarget(nullptr);
    D2D1_MAPPED_RECT map{};
    if (FAILED(hr) || FAILED(readable->CopyFromBitmap(nullptr, target.Get(), nullptr)) ||
        FAILED(readable->Map(D2D1_MAP_OPTIONS_READ, &map))) {
        *why = L"could not be drawn";
        return false;
    }
    out->width = (int)ow;
    out->height = (int)oh;
    out->bgra.resize((size_t)ow * oh * 4);
    for (UINT y = 0; y < oh; ++y) std::memcpy(out->bgra.data() + (size_t)y * ow * 4, map.bits + (size_t)y * map.pitch, (size_t)ow * 4);
    readable->Unmap();
    return true;
}

// A number in a GIF's metadata, or `fallback`.
UINT MetadataNumber(IWICMetadataQueryReader *reader, const wchar_t *name, UINT fallback) {
    PROPVARIANT v;
    PropVariantInit(&v);
    UINT out = fallback;
    if (reader && SUCCEEDED(reader->GetMetadataByName(name, &v))) {
        if (v.vt == VT_UI1) out = v.bVal;
        else if (v.vt == VT_UI2) out = v.uiVal;
        else if (v.vt == VT_UI4) out = v.ulVal;
    }
    PropVariantClear(&v);
    return out;
}

// An animated GIF's frames, composited on its logical screen; false when it is not a GIF of more
// than one frame (or does not read), so that it is taken as a still image.
bool DecodeGif(const std::vector<uint8_t> &bytes, std::vector<image::Picture> *frames, std::vector<int> *delays) {
    // COM for the length of the call, unless the thread already has an apartment of either kind.
    struct Com {
        bool owned = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        ~Com() {
            if (owned) CoUninitialize();
        }
    } com;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICMetadataQueryReader> global;
    GUID container{};
    UINT count = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE *>(bytes.data()), (DWORD)bytes.size())) ||
        FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetContainerFormat(&container)) || container != GUID_ContainerFormatGif ||
        FAILED(decoder->GetFrameCount(&count)) || count < 2)
        return false;
    count = std::min<UINT>(count, (UINT)alc::kMaxFrames);
    decoder->GetMetadataQueryReader(&global);
    UINT width = MetadataNumber(global.Get(), L"/logscrdesc/Width", 0), height = MetadataNumber(global.Get(), L"/logscrdesc/Height", 0);
    if (!width || !height) {
        ComPtr<IWICBitmapFrameDecode> first;
        if (FAILED(decoder->GetFrame(0, &first)) || FAILED(first->GetSize(&width, &height)) || !width || !height) return false;
    }
    if (width > 8192 || height > 8192) return false;
    std::vector<uint8_t> canvas((size_t)width * height * 4, 0), saved;
    UINT before = 0;  // the frame before's disposal
    RECT beforeRect{};
    std::vector<image::Picture> out;
    std::vector<int> times;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICMetadataQueryReader> meta;
        ComPtr<IWICFormatConverter> converter;
        UINT fw = 0, fh = 0;
        if (FAILED(decoder->GetFrame(i, &frame)) || FAILED(frame->GetSize(&fw, &fh)) || FAILED(wic->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                         WICBitmapPaletteTypeCustom)))
            return false;
        frame->GetMetadataQueryReader(&meta);
        const UINT left = MetadataNumber(meta.Get(), L"/imgdesc/Left", 0), top = MetadataNumber(meta.Get(), L"/imgdesc/Top", 0);
        const UINT delay = MetadataNumber(meta.Get(), L"/grctlext/Delay", 10);  // hundredths of a second
        const UINT disposal = MetadataNumber(meta.Get(), L"/grctlext/Disposal", 0);
        // What the frame before asked to be done once it had shown: cleared to nothing, or put back.
        if (before == 2)
            for (LONG y = beforeRect.top; y < beforeRect.bottom; ++y)
                std::memset(&canvas[((size_t)y * width + beforeRect.left) * 4], 0, (size_t)(beforeRect.right - beforeRect.left) * 4);
        else if (before == 3 && !saved.empty())
            canvas = saved;
        if (disposal == 3) saved = canvas;
        std::vector<uint8_t> pixels((size_t)fw * fh * 4);
        if (FAILED(converter->CopyPixels(nullptr, fw * 4, (UINT)pixels.size(), pixels.data()))) return false;
        const RECT r{(LONG)std::min(left, width), (LONG)std::min(top, height), (LONG)std::min(left + fw, width),
                     (LONG)std::min(top + fh, height)};
        for (LONG y = r.top; y < r.bottom; ++y)
            for (LONG x = r.left; x < r.right; ++x) {
                const uint8_t *s = &pixels[((size_t)(y - (LONG)top) * fw + (size_t)(x - (LONG)left)) * 4];
                uint8_t *d = &canvas[((size_t)y * width + (size_t)x) * 4];
                const int a = s[3];
                if (a == 255) std::memcpy(d, s, 4);
                else if (a)
                    for (int c = 0; c < 4; ++c) d[c] = (uint8_t)(s[c] + d[c] * (255 - a) / 255);
            }
        image::Picture picture;
        picture.width = (int)width;
        picture.height = (int)height;
        picture.bgra = canvas;
        out.push_back(std::move(picture));
        // As browsers do, a frame that asks for no time at all shows for a tenth of a second.
        times.push_back(delay <= 1 ? 100 : (int)std::clamp<UINT>(delay * 10, 20, 60000));
        before = disposal;
        beforeRect = r;
    }
    // Made smaller, all alike, to fit the limits.
    const double each = (double)kMaxAnimatedPixels / (double)out.size();
    double scale = std::min(1.0, std::sqrt(each / ((double)width * height)));
    scale = std::min(scale, (double)alc::kMaxImageSide / std::max(width, height));
    if (scale < 1.0) {
        const UINT sw = std::max<UINT>(1, (UINT)std::floor(width * scale)), sh = std::max<UINT>(1, (UINT)std::floor(height * scale));
        for (image::Picture &p : out) {
            ComPtr<IWICBitmap> bitmap;
            ComPtr<IWICBitmapScaler> scaler;
            std::vector<uint8_t> smaller((size_t)sw * sh * 4);
            if (FAILED(wic->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppPBGRA, width * 4, (UINT)p.bgra.size(),
                                                   p.bgra.data(), &bitmap)) ||
                FAILED(wic->CreateBitmapScaler(&scaler)) ||
                FAILED(scaler->Initialize(bitmap.Get(), sw, sh, WICBitmapInterpolationModeHighQualityCubic)) ||
                FAILED(scaler->CopyPixels(nullptr, sw * 4, (UINT)smaller.size(), smaller.data())))
                return false;
            p.width = (int)sw;
            p.height = (int)sh;
            p.bgra = std::move(smaller);
        }
    }
    *frames = std::move(out);
    *delays = std::move(times);
    return true;
}

class Source : public alc::Images {
public:
    explicit Source(std::wstring dir) : dir_(std::move(dir)) {}

    bool Load(const std::wstring &asset, int *width, int *height, std::vector<uint8_t> *bgra) const override {
        return LoadFrame(asset, 0, width, height, bgra);
    }

    std::vector<int> Delays(const std::wstring &asset) const override {
        const Decoded *d = Decode(asset);
        return d ? d->delays : std::vector<int>{};
    }

    bool LoadFrame(const std::wstring &asset, size_t index, int *width, int *height, std::vector<uint8_t> *bgra) const override {
        const Decoded *d = Decode(asset);
        if (!d || index >= d->frames.size()) return false;
        *width = d->frames[index].width;
        *height = d->frames[index].height;
        *bgra = d->frames[index].bgra;
        return true;
    }

private:
    struct Decoded {
        std::vector<image::Picture> frames;
        std::vector<int> delays;
    };

    // The asset decoded, kept while its frames are asked for one after another.
    const Decoded *Decode(const std::wstring &asset) const {
        if (asset == last_) return decoded_ ? &*decoded_ : nullptr;
        last_ = asset;
        decoded_.reset();
        if (!alc::IsAssetPath(asset)) return nullptr;
        std::wstring path = dir_ + L"\\" + asset;
        std::replace(path.begin(), path.end(), L'/', L'\\');
        std::vector<uint8_t> bytes;
        std::wstring why;
        Decoded d;
        if (!secure::ReadFileBytes(path, &bytes, kMaxAssetBytes) || !DecodeFrames(asset, bytes, &d.frames, &d.delays, &why)) return nullptr;
        decoded_ = std::move(d);
        return &*decoded_;
    }

    std::wstring dir_;
    mutable std::wstring last_;
    mutable std::optional<Decoded> decoded_;
};

}  // namespace

bool DecodeFrames(const std::wstring &asset, const std::vector<uint8_t> &bytes, std::vector<image::Picture> *frames,
                  std::vector<int> *delays, std::wstring *why) {
    frames->clear();
    delays->clear();
    if (bytes.empty() || bytes.size() > kMaxAssetBytes) {
        *why = L"is empty or too large";
        return false;
    }
    if (!IsSvg(asset) && DecodeGif(bytes, frames, delays)) return true;
    frames->clear();
    delays->clear();
    image::Picture still;
    if (!DecodeAsset(asset, bytes, &still, why)) return false;
    frames->push_back(std::move(still));
    return true;
}

bool DecodeAsset(const std::wstring &asset, const std::vector<uint8_t> &bytes, image::Picture *out, std::wstring *why) {
    *out = image::Picture();
    if (bytes.empty() || bytes.size() > kMaxAssetBytes) {
        *why = L"is empty or too large";
        return false;
    }
    if (IsSvg(asset)) return DrawSvg(bytes, std::min(kSvgSide, alc::kMaxImageSide), out, why);
    return image::DecodeImage(bytes.data(), bytes.size(), alc::kMaxImageSide, out, why) == image::Status::Ok;
}

std::shared_ptr<const alc::Images> SourceImages(const std::wstring &dir) { return std::make_shared<Source>(dir); }

}  // namespace animelogon
