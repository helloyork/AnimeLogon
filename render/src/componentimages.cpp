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

#include "animelogon/package.h"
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

// COM for the length of a call, unless the thread already has an apartment of either kind.
struct Com {
    bool owned = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    ~Com() {
        if (owned) CoUninitialize();
    }
};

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

// The largest canvas an animated image may have; its frames are made smaller afterwards.
constexpr UINT kMaxCanvasSide = 8192;

// How long a frame shows, as browsers take it: a frame that asks for no time at all, or for 10
// milliseconds or less, shows for a tenth of a second.
int FrameTime(double milliseconds) {
    if (!(milliseconds > 10.0)) return 100;
    return (int)std::clamp(std::lround(milliseconds), 20L, 60000L);
}

// An animated image's canvas, premultiplied BGRA, with the rectangle a frame took and what it gave
// back afterwards: drawn over (or in place of) what was there, then cleared or put back as the
// frame says.
class Canvas {
public:
    Canvas(UINT width, UINT height) : width_(width), height_(height), pixels_((size_t)width * height * 4, 0) {}

    // Draws `frame` (w x h premultiplied BGRA) at x, y: over what is there, or in its place.
    void Draw(const std::vector<uint8_t> &frame, UINT x, UINT y, UINT w, UINT h, bool over) {
        for (UINT row = 0; row < h && y + row < height_; ++row)
            for (UINT col = 0; col < w && x + col < width_; ++col) {
                const uint8_t *s = &frame[((size_t)row * w + col) * 4];
                uint8_t *d = &pixels_[((size_t)(y + row) * width_ + x + col) * 4];
                const int a = s[3];
                if (!over || a == 255) std::memcpy(d, s, 4);
                else if (a)
                    for (int c = 0; c < 4; ++c) d[c] = (uint8_t)(s[c] + d[c] * (255 - a) / 255);
            }
    }
    void Clear(UINT x, UINT y, UINT w, UINT h) {
        for (UINT row = y; row < std::min(y + h, height_); ++row)
            std::memset(&pixels_[((size_t)row * width_ + x) * 4], 0, (size_t)(std::min(x + w, width_) - std::min(x, width_)) * 4);
    }
    void Save() { saved_ = pixels_; }
    void Restore() {
        if (!saved_.empty()) pixels_ = saved_;
    }
    image::Picture Picture() const {
        image::Picture p;
        p.width = (int)width_;
        p.height = (int)height_;
        p.bgra = pixels_;
        return p;
    }

private:
    UINT width_, height_;
    std::vector<uint8_t> pixels_, saved_;
};

// Keeps an animation's frames as its canvas shows them, each made smaller as it is kept, all alike,
// so that `count` of them together keep within kMaxAnimatedPixels and each within
// alc::kMaxImageSide; only the canvas is ever held at its own size.
class Frames {
public:
    Frames(IWICImagingFactory *wic, UINT width, UINT height, size_t count) : wic_(wic), width_(width), height_(height) {
        const double each = (double)kMaxAnimatedPixels / (double)std::max<size_t>(1, count);
        double scale = std::min(1.0, std::sqrt(each / ((double)width * height)));
        scale = std::min(scale, (double)alc::kMaxImageSide / std::max(width, height));
        if (scale < 1.0) {
            sw_ = std::max<UINT>(1, (UINT)std::floor(width * scale));
            sh_ = std::max<UINT>(1, (UINT)std::floor(height * scale));
        }
    }

    bool Keep(const Canvas &canvas) {
        image::Picture p = canvas.Picture();
        if (sw_) {
            ComPtr<IWICBitmap> bitmap;
            ComPtr<IWICBitmapScaler> scaler;
            std::vector<uint8_t> smaller((size_t)sw_ * sh_ * 4);
            if (FAILED(wic_->CreateBitmapFromMemory(width_, height_, GUID_WICPixelFormat32bppPBGRA, width_ * 4, (UINT)p.bgra.size(),
                                                    p.bgra.data(), &bitmap)) ||
                FAILED(wic_->CreateBitmapScaler(&scaler)) ||
                FAILED(scaler->Initialize(bitmap.Get(), sw_, sh_, WICBitmapInterpolationModeHighQualityCubic)) ||
                FAILED(scaler->CopyPixels(nullptr, sw_ * 4, (UINT)smaller.size(), smaller.data())))
                return false;
            p.width = (int)sw_;
            p.height = (int)sh_;
            p.bgra = std::move(smaller);
        }
        kept.push_back(std::move(p));
        return true;
    }

    std::vector<image::Picture> kept;

private:
    IWICImagingFactory *wic_;
    UINT width_, height_, sw_ = 0, sh_ = 0;  // sw_ 0: kept at the canvas's size
};

ComPtr<IWICImagingFactory> Factory() {
    ComPtr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    return wic;
}

// The first frame of a picture file held in memory, premultiplied BGRA, no larger than
// kMaxCanvasSide either way; false when WIC cannot read it.
bool DecodeOne(IWICImagingFactory *wic, const std::vector<uint8_t> &bytes, UINT *width, UINT *height, std::vector<uint8_t> *pixels) {
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT w = 0, h = 0;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(const_cast<BYTE *>(bytes.data()), (DWORD)bytes.size())) ||
        FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h || w > kMaxCanvasSide || h > kMaxCanvasSide ||
        FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom)))
        return false;
    pixels->resize((size_t)w * h * 4);
    if (FAILED(converter->CopyPixels(nullptr, w * 4, (UINT)pixels->size(), pixels->data()))) return false;
    *width = w;
    *height = h;
    return true;
}

// An animated GIF's frames, composited on its logical screen; false when it is not a GIF of more
// than one frame (or does not read), so that it is taken as a still image.
bool DecodeGif(const std::vector<uint8_t> &bytes, std::vector<image::Picture> *frames, std::vector<int> *delays) {
    Com com;
    ComPtr<IWICImagingFactory> wic = Factory();
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICMetadataQueryReader> global;
    GUID container{};
    UINT count = 0;
    if (!wic || FAILED(wic->CreateStream(&stream)) ||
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
    if (width > kMaxCanvasSide || height > kMaxCanvasSide) return false;
    Canvas canvas(width, height);
    UINT before = 0;  // the frame before's disposal
    RECT beforeRect{};
    Frames out(wic.Get(), width, height, count);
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
        if (before == 2) canvas.Clear(beforeRect.left, beforeRect.top, beforeRect.right - beforeRect.left, beforeRect.bottom - beforeRect.top);
        else if (before == 3) canvas.Restore();
        if (disposal == 3) canvas.Save();
        std::vector<uint8_t> pixels((size_t)fw * fh * 4);
        if (FAILED(converter->CopyPixels(nullptr, fw * 4, (UINT)pixels.size(), pixels.data()))) return false;
        const RECT r{(LONG)std::min(left, width), (LONG)std::min(top, height), (LONG)std::min(left + fw, width),
                     (LONG)std::min(top + fh, height)};
        canvas.Draw(pixels, left, top, fw, fh, true);
        if (!out.Keep(canvas)) return false;
        // As browsers do, a frame that asks for no time at all shows for a tenth of a second.
        times.push_back(delay <= 1 ? 100 : (int)std::clamp<UINT>(delay * 10, 20, 60000));
        before = disposal;
        beforeRect = r;
    }
    *frames = std::move(out.kept);
    *delays = std::move(times);
    return true;
}

uint32_t Big32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint16_t Big16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
uint32_t Little24(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; }
uint32_t Little32(const uint8_t *p) { return Little24(p) | (uint32_t)p[3] << 24; }
void PutBig32(std::vector<uint8_t> &out, uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) out.push_back((uint8_t)(v >> s));
}
void PutLittle(std::vector<uint8_t> &out, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back((uint8_t)(v >> (8 * i)));
}
uint32_t Tag(const char (&s)[5]) { return (uint32_t)(uint8_t)s[0] << 24 | (uint32_t)(uint8_t)s[1] << 16 | (uint32_t)(uint8_t)s[2] << 8 | (uint8_t)s[3]; }

// A PNG chunk: its type (as Tag gives it) and data.
struct Chunk {
    uint32_t type = 0;
    const uint8_t *data = nullptr;
    size_t size = 0;
};

void PutChunk(std::vector<uint8_t> &out, uint32_t type, const uint8_t *data, size_t size) {
    PutBig32(out, (uint32_t)size);
    const size_t start = out.size();
    PutBig32(out, type);
    out.insert(out.end(), data, data + size);
    PutBig32(out, package::Crc32(out.data() + start, out.size() - start));
}

// An animated PNG's frames as browsers show them; false when it is not a PNG with an animation of
// more than one frame (it is then taken as a still image, its default image), or `why` says what is
// wrong with one that is.
bool DecodeApng(const std::vector<uint8_t> &bytes, std::vector<image::Picture> *frames, std::vector<int> *delays, std::wstring *why) {
    static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (bytes.size() < 8 || std::memcmp(bytes.data(), kSignature, 8) != 0) return false;
    // The chunks up to IEND, each checked against its CRC.
    std::vector<Chunk> chunks;
    for (size_t at = 8; at + 12 <= bytes.size();) {
        Chunk c;
        const uint32_t size = Big32(&bytes[at]);
        if (size > bytes.size() - at - 12) return false;
        c.type = Big32(&bytes[at + 4]);
        c.data = &bytes[at + 8];
        c.size = size;
        if (package::Crc32(&bytes[at + 4], (size_t)size + 4) != Big32(&bytes[at + 8 + size])) return false;
        chunks.push_back(c);
        at += 12 + (size_t)size;
        if (c.type == Tag("IEND")) break;
    }
    if (chunks.empty() || chunks.front().type != Tag("IHDR") || chunks.front().size != 13) return false;
    const Chunk ihdr = chunks.front();
    const UINT width = Big32(ihdr.data), height = Big32(ihdr.data + 4);
    bool animated = false;
    for (const Chunk &c : chunks) {
        if (c.type == Tag("IDAT")) break;
        if (c.type == Tag("acTL") && c.size == 8 && Big32(c.data) >= 2) animated = true;
    }
    if (!animated) return false;
    if (!width || !height || width > kMaxCanvasSide || height > kMaxCanvasSide) return *why = L"is too large an animation", false;
    // Each frame: its control chunk, and the image data that follows it (an IDAT before which a
    // control chunk came is the first frame's; one without is a default image that does not play).
    struct Frame {
        UINT w = 0, h = 0, x = 0, y = 0;
        double milliseconds = 0.0;
        uint8_t dispose = 0, blend = 0;
        std::vector<uint8_t> data;
    };
    std::vector<Frame> parts;
    std::vector<Chunk> before;  // what every frame's own PNG keeps: the palette, transparency, colour
    bool seenData = false;
    for (size_t i = 1; i < chunks.size(); ++i) {
        const Chunk &c = chunks[i];
        if (c.type == Tag("fcTL")) {
            if (c.size != 26) return *why = L"has a frame control chunk of the wrong size", false;
            if (parts.size() >= alc::kMaxFrames) break;
            Frame f;
            f.w = Big32(c.data + 4), f.h = Big32(c.data + 8), f.x = Big32(c.data + 12), f.y = Big32(c.data + 16);
            const UINT num = Big16(c.data + 20), den = Big16(c.data + 22);
            f.milliseconds = num * 1000.0 / (den ? den : 100);
            f.dispose = c.data[24];
            f.blend = c.data[25];
            if (!f.w || !f.h || f.x > width || f.y > height || f.w > width - f.x || f.h > height - f.y || f.dispose > 2 || f.blend > 1)
                return *why = L"has a frame outside its canvas", false;
            parts.push_back(std::move(f));
        } else if (c.type == Tag("IDAT")) {
            seenData = true;
            if (!parts.empty()) parts.back().data.insert(parts.back().data.end(), c.data, c.data + c.size);
        } else if (c.type == Tag("fdAT")) {
            if (c.size < 4 || parts.empty()) return *why = L"has frame data without a frame", false;
            parts.back().data.insert(parts.back().data.end(), c.data + 4, c.data + c.size);
        } else if (!seenData && (c.type == Tag("PLTE") || c.type == Tag("tRNS") || c.type == Tag("gAMA") ||
                                 c.type == Tag("cHRM") || c.type == Tag("sRGB") || c.type == Tag("iCCP") || c.type == Tag("sBIT"))) {
            before.push_back(c);
        }
    }
    while (!parts.empty() && parts.back().data.empty()) parts.pop_back();
    if (parts.size() < 2) return false;
    Com com;
    ComPtr<IWICImagingFactory> wic = Factory();
    if (!wic) return *why = L"cannot be decoded: Windows Imaging Component is not available", false;
    Canvas canvas(width, height);
    Frames out(wic.Get(), width, height, parts.size());
    std::vector<int> times;
    for (size_t i = 0; i < parts.size(); ++i) {
        const Frame &f = parts[i];
        if (f.data.empty()) return *why = L"has a frame without image data", false;
        // The frame as a PNG of its own: the header with its size, what applies to every frame, its data.
        std::vector<uint8_t> png(kSignature, kSignature + 8), header(ihdr.data, ihdr.data + 13);
        header[0] = (uint8_t)(f.w >> 24), header[1] = (uint8_t)(f.w >> 16), header[2] = (uint8_t)(f.w >> 8), header[3] = (uint8_t)f.w;
        header[4] = (uint8_t)(f.h >> 24), header[5] = (uint8_t)(f.h >> 16), header[6] = (uint8_t)(f.h >> 8), header[7] = (uint8_t)f.h;
        PutChunk(png, Tag("IHDR"), header.data(), header.size());
        for (const Chunk &c : before) PutChunk(png, c.type, c.data, c.size);
        PutChunk(png, Tag("IDAT"), f.data.data(), f.data.size());
        PutChunk(png, Tag("IEND"), nullptr, 0);
        std::vector<uint8_t> pixels;
        UINT w = 0, h = 0;
        if (!DecodeOne(wic.Get(), png, &w, &h, &pixels) || w != f.w || h != f.h)
            return *why = Format(L"has a frame (%zu) that does not decode", i), false;
        // The first frame covers the canvas; one that asks to be put back afterwards is cleared.
        const uint8_t dispose = i == 0 && f.dispose == 2 ? 1 : f.dispose;
        if (dispose == 2) canvas.Save();
        canvas.Draw(pixels, f.x, f.y, f.w, f.h, f.blend == 1);
        if (!out.Keep(canvas)) return *why = L"could not be made smaller", false;
        times.push_back(FrameTime(f.milliseconds));
        if (dispose == 1) canvas.Clear(f.x, f.y, f.w, f.h);
        else if (dispose == 2) canvas.Restore();
    }
    *frames = std::move(out.kept);
    *delays = std::move(times);
    return true;
}

// An animated WebP's frames as browsers show them; false when it is not a WebP with an animation
// of more than one frame (it is then taken as a still image), or `why` says what is wrong with one
// that is. Each frame is handed to Windows' own WebP decoder as a WebP file of its own.
bool DecodeWebp(const std::vector<uint8_t> &bytes, std::vector<image::Picture> *frames, std::vector<int> *delays, std::wstring *why) {
    if (bytes.size() < 30 || std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WEBPVP8X", 8) != 0) return false;
    const size_t end = std::min(bytes.size(), (size_t)Little32(&bytes[4]) + 8);
    if (end < 30) return false;
    // The chunks after "WEBP", each padded to an even size.
    struct Part {
        char tag[5]{};
        const uint8_t *data = nullptr;
        size_t size = 0;
    };
    auto parts = [](const uint8_t *p, size_t n, std::vector<Part> *out) {
        for (size_t at = 0; at + 8 <= n;) {
            Part c;
            std::memcpy(c.tag, p + at, 4);
            c.size = Little32(p + at + 4);
            if (c.size > n - at - 8) return false;
            c.data = p + at + 8;
            out->push_back(c);
            at += 8 + c.size + (c.size & 1);
        }
        return true;
    };
    std::vector<Part> top;
    if (!parts(bytes.data() + 12, end - 12, &top) || top.empty() || std::strcmp(top.front().tag, "VP8X") || top.front().size < 10)
        return false;
    const uint8_t flags = top.front().data[0];
    const UINT width = Little24(top.front().data + 4) + 1, height = Little24(top.front().data + 7) + 1;
    size_t count = 0;
    for (const Part &c : top) count += !std::strcmp(c.tag, "ANMF");
    if (!(flags & 0x02) || count < 2) return false;
    if (width > kMaxCanvasSide || height > kMaxCanvasSide) return *why = L"is too large an animation", false;
    Com com;
    ComPtr<IWICImagingFactory> wic = Factory();
    if (!wic) return *why = L"cannot be decoded: Windows Imaging Component is not available", false;
    Canvas canvas(width, height);
    Frames out(wic.Get(), width, height, std::min(count, alc::kMaxFrames));
    std::vector<int> times;
    struct Rect {
        UINT x = 0, y = 0, w = 0, h = 0;
    } previous;
    bool clearPrevious = false;
    for (const Part &c : top) {
        if (std::strcmp(c.tag, "ANMF")) continue;
        if (out.kept.size() >= alc::kMaxFrames) break;
        if (c.size < 16) return *why = L"has a frame chunk of the wrong size", false;
        Rect r{Little24(c.data) * 2, Little24(c.data + 3) * 2, Little24(c.data + 6) + 1, Little24(c.data + 9) + 1};
        const uint32_t duration = Little24(c.data + 12);
        const bool dispose = (c.data[15] & 0x01) != 0, blend = (c.data[15] & 0x02) == 0;
        if (r.x > width || r.y > height || r.w > width - r.x || r.h > height - r.y) return *why = L"has a frame outside its canvas", false;
        std::vector<Part> inner;
        if (!parts(c.data + 16, c.size - 16, &inner)) return *why = L"has a frame that does not read", false;
        const Part *alpha = nullptr, *image = nullptr;
        for (const Part &p : inner) {
            if (!std::strcmp(p.tag, "ALPH") && !image) alpha = &p;
            else if ((!std::strcmp(p.tag, "VP8 ") || !std::strcmp(p.tag, "VP8L")) && !image) image = &p;
        }
        if (!image) return *why = L"has a frame without image data", false;
        // The frame as a WebP of its own: its bitstream alone, or with its alpha behind an extended header.
        std::vector<uint8_t> file = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'E', 'B', 'P'};
        auto put = [&](const char *tag, const uint8_t *data, size_t size) {
            file.insert(file.end(), tag, tag + 4);
            PutLittle(file, (uint32_t)size, 4);
            file.insert(file.end(), data, data + size);
            if (size & 1) file.push_back(0);
        };
        if (alpha && !std::strcmp(image->tag, "VP8 ")) {
            std::vector<uint8_t> header = {0x10, 0, 0, 0};
            PutLittle(header, r.w - 1, 3);
            PutLittle(header, r.h - 1, 3);
            put("VP8X", header.data(), header.size());
            put("ALPH", alpha->data, alpha->size);
        }
        put(image->tag, image->data, image->size);
        const uint32_t riff = (uint32_t)file.size() - 8;
        std::memcpy(&file[4], &riff, 4);
        std::vector<uint8_t> pixels;
        UINT w = 0, h = 0;
        if (!DecodeOne(wic.Get(), file, &w, &h, &pixels))
            return *why = L"does not decode: Windows needs the WebP Image Extension for WebP", false;
        if (w != r.w || h != r.h) return *why = Format(L"has a frame (%zu) of another size than it says", out.kept.size()), false;
        if (clearPrevious) canvas.Clear(previous.x, previous.y, previous.w, previous.h);
        canvas.Draw(pixels, r.x, r.y, r.w, r.h, blend);
        if (!out.Keep(canvas)) return *why = L"could not be made smaller", false;
        times.push_back(FrameTime((double)duration));
        clearPrevious = dispose;
        previous = r;
    }
    if (out.kept.size() < 2) return false;
    *frames = std::move(out.kept);
    *delays = std::move(times);
    return true;
}

class Source : public alc::Images {
public:
    Source(std::wstring dir, LottieBaker lottie) : dir_(std::move(dir)), lottie_(std::move(lottie)) {
        // How large the component shows each image, for drawing a Lottie animation.
        std::vector<uint8_t> bytes;
        if (secure::ReadFileBytes(dir_ + L"\\component.alc", &bytes, alc::kMaxBytes)) {
            auto c = std::make_shared<alc::Component>();
            std::wstring why;
            if (alc::Parse(std::string_view((const char *)bytes.data(), bytes.size()), c.get(), &why, alc::ImportsFrom(dir_, false)))
                component_ = std::move(c);
        }
    }

    bool Load(const std::wstring &asset, int *width, int *height, std::vector<uint8_t> *bgra) const override {
        return LoadFrame(asset, 0, width, height, bgra);
    }

    std::vector<int> Delays(const std::wstring &asset) const override {
        const Animation *d = Decode(asset);
        return d ? d->delays : std::vector<int>{};
    }

    std::vector<alc::Segment> Segments(const std::wstring &asset) const override {
        const Animation *d = Decode(asset);
        return d ? d->segments : std::vector<alc::Segment>{};
    }

    bool LoadFrame(const std::wstring &asset, size_t index, int *width, int *height, std::vector<uint8_t> *bgra) const override {
        const Animation *d = Decode(asset);
        if (!d || index >= d->frames.size()) return false;
        *width = d->frames[index].width;
        *height = d->frames[index].height;
        *bgra = d->frames[index].bgra;
        return true;
    }

private:
    // The asset decoded, kept while its frames are asked for one after another.
    const Animation *Decode(const std::wstring &asset) const {
        if (asset == last_) return decoded_ ? &*decoded_ : nullptr;
        last_ = asset;
        decoded_.reset();
        if (!alc::IsImagePath(asset)) return nullptr;
        std::wstring path = dir_ + L"\\" + asset;
        std::replace(path.begin(), path.end(), L'/', L'\\');
        std::vector<uint8_t> bytes;
        std::wstring why;
        Animation d;
        const int side = LottieSide(component_ ? alc::ImageShare(*component_, asset) : 0.0f);
        if (!secure::ReadFileBytes(path, &bytes, kMaxAssetBytes) || !DecodeFrames(asset, bytes, &d, &why, lottie_, side)) return nullptr;
        decoded_ = std::move(d);
        return &*decoded_;
    }

    std::wstring dir_;
    LottieBaker lottie_;
    std::shared_ptr<const alc::Component> component_;
    mutable std::wstring last_;
    mutable std::optional<Animation> decoded_;
};

}  // namespace

int LottieSide(float share) {
    if (!(share > 0.0f)) return kLottieSideUnseen;
    const double pixels = share / 100.0 * 2160.0 * 1.5;
    return (int)std::clamp(std::lround(pixels), (long)kMinLottieSide, (long)alc::kMaxImageSide);
}

bool DecodeFrames(const std::wstring &asset, const std::vector<uint8_t> &bytes, Animation *out, std::wstring *why,
                  const LottieBaker &lottie, int side) {
    *out = Animation();
    if (bytes.empty() || bytes.size() > kMaxAssetBytes) {
        *why = L"is empty or too large";
        return false;
    }
    if (alc::IsLottiePath(asset)) {
        if (!lottie) return *why = L"is a Lottie animation, which is drawn only as it is imported", false;
        if (!lottie(bytes, std::clamp(side, 1, alc::kMaxImageSide), out, why)) return false;
        // What the drawing gave is checked as the elevated helper checks it.
        const size_t n = out->frames.size();
        bool fits = n >= 1 && n <= alc::kMaxFrames && (n == 1 ? out->delays.empty() : out->delays.size() == n);
        for (const image::Picture &p : out->frames)
            fits = fits && p.width == out->frames.front().width && p.height == out->frames.front().height && p.width > 0 &&
                   p.height > 0 && p.width <= alc::kMaxImageSide && p.height <= alc::kMaxImageSide &&
                   p.bgra.size() == (size_t)p.width * p.height * 4;
        for (int d : out->delays) fits = fits && d >= 10 && d <= 60000;
        for (const alc::Segment &s : out->segments) fits = fits && alc::IsSegmentName(s.name) && s.first <= s.last && s.last < n;
        if (!fits) {
            *out = Animation();
            return *why = L"was drawn into frames that do not fit", false;
        }
        return true;
    }
    if (!IsSvg(asset)) {
        std::wstring problem;
        if (DecodeGif(bytes, &out->frames, &out->delays) || DecodeApng(bytes, &out->frames, &out->delays, &problem) ||
            (problem.empty() && DecodeWebp(bytes, &out->frames, &out->delays, &problem)))
            return true;
        if (!problem.empty()) {
            *out = Animation();
            return *why = problem, false;
        }
    }
    *out = Animation();
    image::Picture still;
    if (!DecodeAsset(asset, bytes, &still, why)) return false;
    out->frames.push_back(std::move(still));
    return true;
}

bool DecodeFrames(const std::wstring &asset, const std::vector<uint8_t> &bytes, std::vector<image::Picture> *frames,
                  std::vector<int> *delays, std::wstring *why) {
    Animation a;
    const bool ok = DecodeFrames(asset, bytes, &a, why);
    *frames = std::move(a.frames);
    *delays = std::move(a.delays);
    return ok;
}

bool DecodeAsset(const std::wstring &asset, const std::vector<uint8_t> &bytes, image::Picture *out, std::wstring *why) {
    *out = image::Picture();
    if (bytes.empty() || bytes.size() > kMaxAssetBytes) {
        *why = L"is empty or too large";
        return false;
    }
    if (alc::IsLottiePath(asset)) return *why = L"is a Lottie animation, which is drawn only as it is imported", false;
    if (IsSvg(asset)) return DrawSvg(bytes, std::min(kSvgSide, alc::kMaxImageSide), out, why);
    return image::DecodeImage(bytes.data(), bytes.size(), alc::kMaxImageSide, out, why) == image::Status::Ok;
}

std::shared_ptr<const alc::Images> SourceImages(const std::wstring &dir, LottieBaker lottie) {
    return std::make_shared<Source>(dir, std::move(lottie));
}

}  // namespace animelogon
