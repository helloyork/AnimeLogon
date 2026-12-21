#include "animelogon/image.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "animelogon/bitmap.h"
#include "animelogon/files.h"
#include "animelogon/hdrstill.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

using Microsoft::WRL::ComPtr;

namespace animelogon::image {
namespace {

// COM for the length of one call, unless the thread already has an apartment of either
// kind (RPC_E_CHANGED_MODE), which serves just as well.
class ComScope {
public:
    ComScope() : owned_(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~ComScope() {
        if (owned_) CoUninitialize();
    }
    ComScope(const ComScope &) = delete;
    ComScope &operator=(const ComScope &) = delete;

private:
    bool owned_;
};

bool WithinCaps(uint64_t width, uint64_t height, uint64_t maxPixels = kMaxSourcePixels) {
    return width && height && width <= kMaxSourceSide && height <= kMaxSourceSide &&
           width * height <= std::min(maxPixels, kMaxSourcePixels);
}

// A whole-number metadata value, or false when the item is missing or of another type.
bool QueryNumber(IWICMetadataQueryReader *query, const wchar_t *name, uint32_t *value) {
    if (!query) return false;
    PROPVARIANT v;
    PropVariantInit(&v);
    long long n = -1;
    if (SUCCEEDED(query->GetMetadataByName(name, &v))) {
        switch (v.vt) {
        case VT_UI1: n = v.bVal; break;
        case VT_UI2: n = v.uiVal; break;
        case VT_UI4: n = v.ulVal; break;
        case VT_I2: n = v.iVal; break;
        case VT_I4: n = v.lVal; break;
        default: break;
        }
    }
    PropVariantClear(&v);
    if (n < 0) return false;
    *value = (uint32_t)n;
    return true;
}

// The EXIF orientation, 1 to 8, or 1 (upright) when the file does not say. The photo
// metadata policy name maps to each format's own location; the paths after it are the
// same item spelled out, for codecs that answer only to the path.
int Orientation(IWICBitmapFrameDecode *frame) {
    ComPtr<IWICMetadataQueryReader> query;
    if (FAILED(frame->GetMetadataQueryReader(&query))) return 1;
    static const wchar_t *const kNames[] = {
        L"System.Photo.Orientation",
        L"/app1/ifd/{ushort=274}",  // JPEG
        L"/ifd/{ushort=274}",       // TIFF
        L"/heifProps/{ushort=1}",   // HEIF: WICHeifOrientation, EXIF values
    };
    for (const wchar_t *name : kNames) {
        uint32_t v = 0;
        if (QueryNumber(query.Get(), name, &v) && v >= 1 && v <= 8) return (int)v;
    }
    return 1;
}

// Turns `pixels` (`*width` x `*height` of 32 bits each) upright. `orientation` is the EXIF value: how the stored
// rows and columns map onto what should be seen.
void Turn(uint32_t *src, uint32_t *dst, int *width, int *height, int orientation) {
    const int w = *width, h = *height;
    const bool swap = orientation >= 5;
    const int ow = swap ? h : w;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int dx = x, dy = y;
            switch (orientation) {
            case 2: dx = w - 1 - x; break;                     // mirrored left to right
            case 3: dx = w - 1 - x, dy = h - 1 - y; break;     // upside down
            case 4: dy = h - 1 - y; break;                     // mirrored top to bottom
            case 5: dx = y, dy = x; break;                     // mirrored along the main diagonal
            case 6: dx = h - 1 - y, dy = x; break;             // needs a quarter turn clockwise
            case 7: dx = h - 1 - y, dy = w - 1 - x; break;     // mirrored along the other diagonal
            case 8: dx = y, dy = w - 1 - x; break;             // needs a quarter turn anticlockwise
            }
            dst[(size_t)dy * ow + dx] = src[(size_t)y * w + x];
        }
    }
    if (swap) std::swap(*width, *height);
}

void Orient(Picture *p, int orientation) {
    if (orientation < 2 || orientation > 8) return;
    std::vector<uint8_t> turned(p->bgra.size());
    Turn(reinterpret_cast<uint32_t *>(p->bgra.data()), reinterpret_cast<uint32_t *>(turned.data()), &p->width, &p->height, orientation);
    p->bgra.swap(turned);
}

// A GIF frame may cover only part of the logical screen; the first frame is what shows
// before anything else is drawn, so it is placed at its offset on that screen. Leaves
// `source` alone for any other format, or a frame that covers the whole screen.
// `source` is taken by reference: ComPtr's operator& empties the pointer it is applied to.
Status PlaceOnCanvas(IWICImagingFactory *wic, IWICBitmapDecoder *decoder, IWICBitmapFrameDecode *frame,
                     ComPtr<IWICBitmapSource> &source, UINT *width, UINT *height, std::wstring *why,
                     uint64_t maxPixels = kMaxSourcePixels) {
    GUID container{};
    if (FAILED(decoder->GetContainerFormat(&container)) || container != GUID_ContainerFormatGif) return Status::Ok;
    ComPtr<IWICMetadataQueryReader> screen, place;
    uint32_t screenW = 0, screenH = 0, left = 0, top = 0;
    if (FAILED(decoder->GetMetadataQueryReader(&screen)) ||
        !QueryNumber(screen.Get(), L"/logscrdesc/Width", &screenW) ||
        !QueryNumber(screen.Get(), L"/logscrdesc/Height", &screenH))
        return Status::Ok;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&place))) {
        QueryNumber(place.Get(), L"/imgdesc/Left", &left);
        QueryNumber(place.Get(), L"/imgdesc/Top", &top);
    }
    // A screen smaller than the frame is taken as the frame's extent, as browsers do.
    const uint64_t canvasW = std::max<uint64_t>(screenW, (uint64_t)left + *width);
    const uint64_t canvasH = std::max<uint64_t>(screenH, (uint64_t)top + *height);
    if (canvasW == *width && canvasH == *height) return Status::Ok;
    if (!WithinCaps(canvasW, canvasH, maxPixels)) {
        *why = Format(L"has a %llux%llu canvas, more pixels than allowed", canvasW, canvasH);
        return Status::TooManyPixels;
    }
    const UINT fw = *width, fh = *height;
    std::vector<uint8_t> pixels((size_t)fw * fh * 4);
    if (FAILED(source->CopyPixels(nullptr, fw * 4, (UINT)pixels.size(), pixels.data()))) {
        *why = L"could not be decoded";
        return Status::Failed;
    }
    std::vector<uint8_t> canvas((size_t)canvasW * canvasH * 4, 0);  // transparent, so black once flattened
    for (UINT y = 0; y < fh; ++y)
        std::memcpy(canvas.data() + (((size_t)top + y) * canvasW + left) * 4, pixels.data() + (size_t)y * fw * 4,
                    (size_t)fw * 4);
    ComPtr<IWICBitmap> placed;
    if (FAILED(wic->CreateBitmapFromMemory((UINT)canvasW, (UINT)canvasH, GUID_WICPixelFormat32bppPBGRA,
                                           (UINT)canvasW * 4, (UINT)canvas.size(), canvas.data(), &placed))) {
        *why = L"could not be placed on its canvas";
        return Status::Failed;
    }
    source = placed;
    *width = (UINT)canvasW;
    *height = (UINT)canvasH;
    return Status::Ok;
}

// How Decode leaves the pixels: opaque within bitmap.h's limits (a wallpaper), or keeping their
// transparency within a side of `maxSide` (a component's image).
struct Keep {
    bool alpha = false;
    int maxSide = 0;
    uint64_t maxPixels = kMaxSourcePixels;
    bool channels = false;  // the four channels as they are, no colour weighted by the fourth
};

Status Decode(IWICImagingFactory *wic, IWICBitmapDecoder *decoder, Picture *out, std::wstring *why, Keep keep = {}) {
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT w = 0, h = 0;
    if (FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h) {
        *why = L"has no readable picture";
        return Status::Failed;
    }
    // The size comes from the file's header; no pixel has been decoded yet.
    if (!WithinCaps(w, h, keep.maxPixels)) {
        *why = Format(L"is %ux%u, more pixels than allowed", w, h);
        return Status::TooManyPixels;
    }

    // Premultiplied: colour already weighted by coverage, which is the colour over black.
    // Scaling in this form also keeps transparent pixels' colour from bleeding into edges.
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), keep.channels ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0, WICBitmapPaletteTypeCustom))) {
        *why = L"has pixels that cannot be converted to colour";
        return Status::Failed;
    }
    ComPtr<IWICBitmapSource> source = converter;
    const Status placed = PlaceOnCanvas(wic, decoder, frame.Get(), source, &w, &h, why, keep.maxPixels);
    if (placed != Status::Ok) return placed;

    int ow = 0, oh = 0;
    FitSize(w, h, &ow, &oh);
    if (keep.maxSide > 0 && (ow > keep.maxSide || oh > keep.maxSide)) {
        const double s = (double)keep.maxSide / std::max(ow, oh);
        ow = std::clamp((int)std::lround(ow * s), 1, keep.maxSide);
        oh = std::clamp((int)std::lround(oh * s), 1, keep.maxSide);
    }
    if ((UINT)ow != w || (UINT)oh != h) {
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source.Get(), (UINT)ow, (UINT)oh, WICBitmapInterpolationModeHighQualityCubic))) {
            *why = L"could not be scaled";
            return Status::Failed;
        }
        source = scaler;
    }
    Picture p;
    p.width = ow;
    p.height = oh;
    p.bgra.resize((size_t)ow * oh * 4);
    if (FAILED(source->CopyPixels(nullptr, (UINT)ow * 4, (UINT)p.bgra.size(), p.bgra.data()))) {
        *why = L"could not be decoded";
        return Status::Failed;
    }
    if (!keep.alpha)
        for (size_t at = 3; at < p.bgra.size(); at += 4) p.bgra[at] = 255;  // flatten over black
    // Scaling first and turning after is the same picture, and turns fewer pixels; the
    // limits do not change when width and height swap.
    Orient(&p, Orientation(frame.Get()));
    *out = std::move(p);
    return Status::Ok;
}

ComPtr<IWICImagingFactory> Factory(std::wstring *why) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        *why = L"WIC is not available";
        wic.Reset();
    }
    return wic;
}

Status FromHandle(HANDLE file, Picture *out, std::wstring *why) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) {
        *why = Format(L"size unreadable (%lu)", GetLastError());
        return Status::CannotOpen;
    }
    if ((uint64_t)size.QuadPart > kMaxSourceBytes) {
        *why = Format(L"is %lld bytes, more than allowed", size.QuadPart);
        return Status::TooLarge;
    }
    if (!size.QuadPart) {
        *why = L"is empty";
        return Status::NotAnImage;
    }
    ComScope com;
    const ComPtr<IWICImagingFactory> wic = Factory(why);
    if (!wic) return Status::Failed;
    ComPtr<IWICBitmapDecoder> decoder;
    const HRESULT hr = wic->CreateDecoderFromFileHandle(reinterpret_cast<ULONG_PTR>(file), nullptr,
                                                        WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) {
        *why = Format(L"is not a picture any installed codec reads (0x%08lx)", (unsigned long)hr);
        return Status::NotAnImage;
    }
    return Decode(wic.Get(), decoder.Get(), out, why);
}

}  // namespace

void FitSize(uint32_t width, uint32_t height, int *outWidth, int *outHeight) {
    const uint32_t longer = std::max(width, height), shorter = std::min(width, height);
    if (!shorter || (longer <= (uint32_t)bitmap::kMaxLongSide && shorter <= (uint32_t)bitmap::kMaxShortSide)) {
        *outWidth = (int)width;
        *outHeight = (int)height;
        return;
    }
    const double s = std::min((double)bitmap::kMaxLongSide / longer, (double)bitmap::kMaxShortSide / shorter);
    int w = std::max(1, (int)std::lround(width * s));
    int h = std::max(1, (int)std::lround(height * s));
    // Rounding can only land on the limit, never past it; this holds that without trusting it.
    const int longLimit = bitmap::kMaxLongSide, shortLimit = bitmap::kMaxShortSide;
    if (w >= h) w = std::min(w, longLimit), h = std::min(h, shortLimit);
    else h = std::min(h, longLimit), w = std::min(w, shortLimit);
    *outWidth = w;
    *outHeight = h;
}

Status Normalize(const std::wstring &path, Picture *out, std::wstring *why) {
    *out = Picture();
    std::wstring local;
    if (!why) why = &local;
    // Readers may share it; writers are kept out until it has been decoded.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        *why = Format(L"cannot be opened (%lu)", GetLastError());
        return Status::CannotOpen;
    }
    const Status status = FromHandle(file, out, why);  // releases every WIC object first
    CloseHandle(file);
    return status;
}

namespace {

Status FromBytes(const uint8_t *bytes, size_t size, Picture *out, std::wstring *why, Keep keep) {
    *out = Picture();
    std::wstring local;
    if (!why) why = &local;
    if (size > kMaxSourceBytes) {
        *why = Format(L"is %llu bytes, more than allowed", (unsigned long long)size);
        return Status::TooLarge;
    }
    if (!bytes || !size) {
        *why = L"is empty";
        return Status::NotAnImage;
    }
    ComScope com;
    const ComPtr<IWICImagingFactory> wic = Factory(why);
    if (!wic) return Status::Failed;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE *>(bytes), (DWORD)size))) {
        *why = L"could not be read from memory";
        return Status::Failed;
    }
    const HRESULT hr = wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) {
        *why = Format(L"is not a picture any installed codec reads (0x%08lx)", (unsigned long)hr);
        return Status::NotAnImage;
    }
    return Decode(wic.Get(), decoder.Get(), out, why, keep);
}

}  // namespace

Status NormalizeBytes(const uint8_t *bytes, size_t size, Picture *out, std::wstring *why) {
    return FromBytes(bytes, size, out, why, Keep{});
}

Status DecodeImage(const uint8_t *bytes, size_t size, int maxSide, Picture *out, std::wstring *why, uint64_t maxPixels) {
    return FromBytes(bytes, size, out, why, Keep{true, maxSide, maxPixels});
}

Status DecodeChosenPicture(const uint8_t *bytes, size_t size, std::vector<uint8_t> *file, std::wstring *id, Picture *pixels,
                           std::wstring *why) {
    std::wstring local;
    if (!why) why = &local;
    file->clear();
    Picture p;
    const Status status = DecodeImage(bytes, size, files::kMaxPictureSide, &p, why);
    if (status != Status::Ok) return status;
    *file = bitmap::BuildPremultiplied(p.width, p.height, p.bgra.data(), p.bgra.size());
    if (file->empty() || !files::IsPictureFile(file->data(), file->size(), nullptr, nullptr, why)) {
        file->clear();
        if (why->empty()) *why = L"could not be made into a picture the library keeps";
        return Status::Failed;
    }
    if (id) *id = Sha256Of(file->data(), file->size());
    if (pixels) *pixels = std::move(p);
    return Status::Ok;
}

Status DecodeShape(const uint8_t *bytes, size_t size, std::vector<uint8_t> *file, std::wstring *id, files::Shape *shape,
                  std::wstring *why, bool own) {
    std::wstring local;
    if (!why) why = &local;
    file->clear();
    Picture p;
    const Status status = own ? FromBytes(bytes, size, &p, why, Keep{true, 0, (uint64_t)files::kMaxShapeSide * files::kMaxShapeSide, true})
                              : DecodeImage(bytes, size, files::kMaxShapeSide, &p, why);
    if (status != Status::Ok) return status;
    files::Shape m;
    if (own) {
        m = files::OwnLayer(p.width, p.height, p.bgra);
    } else {
        m.width = p.width;
        m.height = p.height;
        m.pixels.resize(p.bgra.size() / 4);
        bool opaque = true;
        for (size_t i = 3; i < p.bgra.size() && opaque; i += 4) opaque = p.bgra[i] == 255;
        // Brightness by BT.709's weights, in 256ths, which add up to 256: a grey is exactly itself.
        for (size_t i = 0; i < m.pixels.size(); ++i) {
            const uint8_t *c = &p.bgra[i * 4];
            m.pixels[i] = opaque ? (uint8_t)((c[0] * 19u + c[1] * 183u + c[2] * 54u + 128u) >> 8) : c[3];
        }
    }
    *file = files::BuildShape(m);
    if (file->empty()) {
        *why = L"could not be made into a shape the library keeps";
        return Status::Failed;
    }
    if (id) *id = Sha256Of(file->data(), file->size());
    if (shape) *shape = std::move(m);
    return Status::Ok;
}

namespace {

// `pixels`, rows of `rowBytes` in `format` (24bppBGR, 32bppBGRA or 8bppGray), as a PNG.
bool WritePng(int width, int height, const std::vector<uint8_t> &pixels, size_t rowBytes, WICPixelFormatGUID wanted,
              std::vector<uint8_t> *png, std::wstring *why) {
    ComScope com;
    const ComPtr<IWICImagingFactory> wic = Factory(why);
    if (!wic) return false;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    WICPixelFormatGUID format = wanted;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, &options))) {
        *why = L"PNG encoder unavailable";
        return false;
    }
    // Interlacing off and a fixed filter, so nothing about the output is left to the encoder's choice.
    PROPBAG2 names[2] = {};
    VARIANT values[2];
    names[0].pstrName = const_cast<LPOLESTR>(L"InterlaceOption");
    VariantInit(&values[0]);
    values[0].vt = VT_BOOL;
    values[0].boolVal = VARIANT_FALSE;
    names[1].pstrName = const_cast<LPOLESTR>(L"FilterOption");
    VariantInit(&values[1]);
    values[1].vt = VT_UI1;
    values[1].bVal = WICPngFilterAdaptive;
    if (options) options->Write(2, names, values);
    const bool ok = SUCCEEDED(frame->Initialize(options.Get())) && SUCCEEDED(frame->SetSize((UINT)width, (UINT)height)) &&
                    SUCCEEDED(frame->SetPixelFormat(&format)) && format == wanted &&
                    SUCCEEDED(frame->WritePixels((UINT)height, (UINT)rowBytes, (UINT)pixels.size(), const_cast<BYTE *>(pixels.data()))) &&
                    SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    if (!ok) {
        *why = L"could not be encoded as PNG";
        return false;
    }
    STATSTG stat{};
    LARGE_INTEGER zero{};
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > 0x7FFFFFFF ||
        FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr))) {
        *why = L"could not be encoded as PNG";
        return false;
    }
    std::vector<uint8_t> bytes((size_t)stat.cbSize.QuadPart);
    ULONG got = 0;
    if (FAILED(stream->Read(bytes.data(), (ULONG)bytes.size(), &got)) || got != bytes.size()) {
        *why = L"could not be encoded as PNG";
        return false;
    }
    *png = std::move(bytes);
    return true;
}

bool Sized(int width, int height, const uint8_t *bgra, size_t bgraBytes, std::wstring *why) {
    if (bgra && width >= 1 && height >= 1 && width <= (int)kMaxSourceSide && height <= (int)kMaxSourceSide &&
        bgraBytes == (size_t)width * (size_t)height * 4)
        return true;
    *why = L"has no pixels of the size it says";
    return false;
}

// Three bytes a pixel, the fourth left out: for opaque pictures, which it would only make larger.
std::vector<uint8_t> Bgr(const uint8_t *bgra, size_t bgraBytes) {
    std::vector<uint8_t> bgr(bgraBytes / 4 * 3);
    for (size_t i = 0, o = 0; i < bgraBytes; i += 4, o += 3) {
        bgr[o] = bgra[i];
        bgr[o + 1] = bgra[i + 1];
        bgr[o + 2] = bgra[i + 2];
    }
    return bgr;
}

}  // namespace

bool EncodePng(int width, int height, const uint8_t *bgra, size_t bgraBytes, std::vector<uint8_t> *png,
               std::wstring *why) {
    std::wstring local;
    if (!why) why = &local;
    png->clear();
    if (!Sized(width, height, bgra, bgraBytes, why)) return false;
    return WritePng(width, height, Bgr(bgra, bgraBytes), (size_t)width * 3, GUID_WICPixelFormat24bppBGR, png, why);
}

bool EncodePremultipliedPng(int width, int height, const uint8_t *bgra, size_t bgraBytes, std::vector<uint8_t> *png,
                            std::wstring *why) {
    std::wstring local;
    if (!why) why = &local;
    png->clear();
    if (!Sized(width, height, bgra, bgraBytes, why)) return false;
    bool opaque = true;
    for (size_t i = 3; i < bgraBytes && opaque; i += 4) opaque = bgra[i] == 255;
    if (opaque) return WritePng(width, height, Bgr(bgra, bgraBytes), (size_t)width * 3, GUID_WICPixelFormat24bppBGR, png, why);
    // Straight alpha, as PNG holds it: each colour divided by its alpha again, rounded; a wholly
    // transparent pixel is all zeros.
    std::vector<uint8_t> straight(bgraBytes);
    for (size_t i = 0; i < bgraBytes; i += 4) {
        const unsigned a = bgra[i + 3];
        for (size_t c = 0; c < 3; ++c)
            straight[i + c] = a ? (uint8_t)std::min(255u, (bgra[i + c] * 255u + a / 2) / a) : 0;
        straight[i + 3] = (uint8_t)a;
    }
    return WritePng(width, height, straight, (size_t)width * 4, GUID_WICPixelFormat32bppBGRA, png, why);
}

bool EncodeStraightPng(int width, int height, const uint8_t *bgra, size_t bgraBytes, std::vector<uint8_t> *png, std::wstring *why) {
    std::wstring local;
    if (!why) why = &local;
    png->clear();
    if (!Sized(width, height, bgra, bgraBytes, why)) return false;
    return WritePng(width, height, std::vector<uint8_t>(bgra, bgra + bgraBytes), (size_t)width * 4, GUID_WICPixelFormat32bppBGRA, png, why);
}

Status DecodeStraightPng(const uint8_t *bytes, size_t size, int maxSide, Picture *out, std::wstring *why) {
    std::wstring local;
    if (!why) why = &local;
    *out = Picture();
    // The signature, the header chunk's length and name, and the width and the height, most significant byte first.
    static constexpr uint8_t kStart[16] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    if (!bytes || size < 33 || !std::equal(std::begin(kStart), std::end(kStart), bytes)) {
        *why = L"is not a PNG";
        return Status::NotAnImage;
    }
    const auto number = [&](size_t at) { return (uint32_t)bytes[at] << 24 | (uint32_t)bytes[at + 1] << 16 | (uint32_t)bytes[at + 2] << 8 | bytes[at + 3]; };
    const uint32_t w = number(16), h = number(20);
    if (!w || !h || w > (uint32_t)maxSide || h > (uint32_t)maxSide) {
        *why = Format(L"is %ux%u, more pixels than allowed", w, h);
        return Status::TooManyPixels;
    }
    const Status status = FromBytes(bytes, size, out, why, Keep{true, 0, (uint64_t)maxSide * maxSide, true});
    if (status == Status::Ok && (out->width > maxSide || out->height > maxSide)) {
        *out = Picture();
        *why = L"is larger than it says";
        return Status::TooManyPixels;
    }
    return status;
}

bool EncodeShapePng(const files::Shape &shape, std::vector<uint8_t> *png, std::wstring *why) {
    std::wstring local;
    if (!why) why = &local;
    png->clear();
    if (shape.own && !files::BuildShape(shape).empty()) {
        const size_t row = (size_t)shape.width * 4, kept = (size_t)shape.areaWidth * 4;
        std::vector<uint8_t> whole(row * shape.height);
        for (int y = 0; y < shape.areaHeight; ++y) std::copy_n(&shape.pixels[kept * y], kept, &whole[row * (shape.top + y) + (size_t)shape.left * 4]);
        return WritePng(shape.width, shape.height, whole, row, GUID_WICPixelFormat32bppBGRA, png, why);
    }
    if (shape.own || shape.width < 1 || shape.height < 1 || shape.width > files::kMaxShapeSide || shape.height > files::kMaxShapeSide ||
        shape.pixels.size() != (size_t)shape.width * shape.height) {
        *why = L"has no pixels of the size it says";
        return false;
    }
    return WritePng(shape.width, shape.height, shape.pixels, (size_t)shape.width, GUID_WICPixelFormat8bppGray, png, why);
}

// ---- HDR pictures ----

namespace {

// Rows decoded at a time: a frame is never held whole as floats, which for a large one would be gigabytes.
constexpr UINT kHdrStripRows = 64;
// What counts as past SDR white: a little over 1.0, so that a float picture of SDR content that rounding has
// nudged over stays one.
constexpr float kPastSdrWhite = 1.002f;

// The pixel format's numbers are linear light as WIC defines them for floating and fixed-point formats: scRGB.
bool IsScRgbFormat(IWICImagingFactory *wic, const WICPixelFormatGUID &format) {
    ComPtr<IWICComponentInfo> info;
    ComPtr<IWICPixelFormatInfo2> pixel;
    WICPixelFormatNumericRepresentation numbers = WICPixelFormatNumericRepresentationUnspecified;
    if (FAILED(wic->CreateComponentInfo(format, &info)) || FAILED(info.As(&pixel)) || FAILED(pixel->GetNumericRepresentation(&numbers)))
        return false;
    return numbers == WICPixelFormatNumericRepresentationFloat || numbers == WICPixelFormatNumericRepresentationFixed;
}

Status DecodeHdrWith(IWICImagingFactory *wic, IWICBitmapDecoder *decoder, HdrPicture *out, bool *hdr, std::wstring *why) {
    *hdr = false;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT w = 0, h = 0;
    WICPixelFormatGUID format{};
    if (FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h || FAILED(frame->GetPixelFormat(&format))) {
        *why = L"has no readable picture";
        return Status::Failed;
    }
    if (!WithinCaps(w, h)) {
        *why = Format(L"is %ux%u, more pixels than allowed", w, h);
        return Status::TooManyPixels;
    }
    const bool pq = format == GUID_WICPixelFormat32bppR10G10B10A2HDR10;
    if (!pq && !IsScRgbFormat(wic, format)) return Status::Ok;  // eight or sixteen bits of an SDR picture

    int ow = 0, oh = 0;
    FitSize(w, h, &ow, &oh);
    const bool scaled = (UINT)ow != w || (UINT)oh != h;
    HdrPicture p;
    p.width = ow;
    p.height = oh;
    p.pixels.resize((size_t)ow * oh);
    float most = 0.0f;
    if (pq && !scaled) {
        // The HDR10 signal itself: its words are what image.dds holds, but for the top two bits.
        if (FAILED(frame->CopyPixels(nullptr, w * 4, (UINT)(p.pixels.size() * 4), reinterpret_cast<BYTE *>(p.pixels.data())))) {
            *why = L"could not be decoded";
            return Status::Failed;
        }
        for (uint32_t &px : p.pixels) {
            float scrgb[3];
            hdrstill::ScRgbOf(px, scrgb);
            most = std::max({most, scrgb[0], scrgb[1], scrgb[2]});
        }
    } else {
        // Linear scRGB in floats, premultiplied, which is the colour over black.
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(wic->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat128bppPRGBAFloat, WICBitmapDitherTypeNone, nullptr, 0.0,
                                         WICBitmapPaletteTypeCustom))) {
            *why = L"has pixels that cannot be converted to light";
            return Status::Failed;
        }
        ComPtr<IWICBitmapSource> source = converter;
        if (scaled) {
            // By area: a cubic filter's overshoot would take an SDR picture past its white.
            ComPtr<IWICBitmapScaler> scaler;
            if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
                FAILED(scaler->Initialize(source.Get(), (UINT)ow, (UINT)oh, WICBitmapInterpolationModeFant))) {
                *why = L"could not be scaled";
                return Status::Failed;
            }
            source = scaler;
        }
        std::vector<float> strip((size_t)ow * kHdrStripRows * 4);
        for (UINT y = 0; y < (UINT)oh; y += kHdrStripRows) {
            const UINT rows = std::min<UINT>(kHdrStripRows, (UINT)oh - y);
            const WICRect part{0, (INT)y, ow, (INT)rows};
            if (FAILED(source->CopyPixels(&part, (UINT)ow * 16, (UINT)((size_t)ow * rows * 16), reinterpret_cast<BYTE *>(strip.data())))) {
                *why = L"could not be decoded";
                return Status::Failed;
            }
            for (size_t i = 0; i < (size_t)ow * rows; ++i) {
                float *c = &strip[i * 4];
                for (int k = 0; k < 3; ++k)
                    if (!std::isfinite(c[k])) c[k] = 0.0f;
                most = std::max({most, c[0], c[1], c[2]});
                p.pixels[(size_t)y * ow + i] = hdrstill::Encode(c);
            }
        }
    }
    if (!(most > kPastSdrWhite)) return Status::Ok;  // never past SDR white: Normalize takes it as an SDR picture
    const int orientation = Orientation(frame.Get());
    if (orientation >= 2 && orientation <= 8) {
        std::vector<uint32_t> turned(p.pixels.size());
        Turn(p.pixels.data(), turned.data(), &p.width, &p.height, orientation);
        p.pixels.swap(turned);
    }
    *hdr = true;
    *out = std::move(p);
    return Status::Ok;
}

uint32_t Big32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

// Calls `each(type, body, bodyBytes)` for the ISO base media boxes laid end to end in `bytes`, until it returns
// true (and then returns true itself) or they run out or stop making sense.
template <class Each> bool Boxes(const uint8_t *bytes, size_t size, Each each) {
    size_t at = 0;
    while (size - at >= 8) {
        uint64_t length = Big32(bytes + at);
        size_t head = 8;
        if (length == 1) {
            if (size - at < 16) return false;
            length = ((uint64_t)Big32(bytes + at + 8) << 32) | Big32(bytes + at + 12);
            head = 16;
        } else if (length == 0) {
            length = size - at;
        }
        if (length < head || length > size - at) return false;
        if (each(bytes + at + 4, bytes + at + head, (size_t)length - head)) return true;
        at += (size_t)length;
    }
    return false;
}

bool Is(const uint8_t *type, const char *name) { return std::memcmp(type, name, 4) == 0; }

}  // namespace

Status DecodeHdr(const std::wstring &path, HdrPicture *out, bool *hdr, std::wstring *why) {
    *out = HdrPicture();
    *hdr = false;
    std::wstring local;
    if (!why) why = &local;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        *why = Format(L"cannot be opened (%lu)", GetLastError());
        return Status::CannotOpen;
    }
    Status status = Status::Ok;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) {
        *why = Format(L"size unreadable (%lu)", GetLastError());
        status = Status::CannotOpen;
    } else if ((uint64_t)size.QuadPart > kMaxSourceBytes) {
        *why = Format(L"is %lld bytes, more than allowed", size.QuadPart);
        status = Status::TooLarge;
    } else if (!size.QuadPart) {
        *why = L"is empty";
        status = Status::NotAnImage;
    } else {
        ComScope com;
        const ComPtr<IWICImagingFactory> wic = Factory(why);
        ComPtr<IWICBitmapDecoder> decoder;
        HRESULT hr = E_FAIL;
        if (!wic) status = Status::Failed;
        else if (FAILED(hr = wic->CreateDecoderFromFileHandle(reinterpret_cast<ULONG_PTR>(file), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) {
            *why = Format(L"is not a picture any installed codec reads (0x%08lx)", (unsigned long)hr);
            status = Status::NotAnImage;
        } else {
            status = DecodeHdrWith(wic.Get(), decoder.Get(), out, hdr, why);
        }
    }
    CloseHandle(file);
    return status;
}

Status DecodeHdrBytes(const uint8_t *bytes, size_t size, HdrPicture *out, bool *hdr, std::wstring *why) {
    *out = HdrPicture();
    *hdr = false;
    std::wstring local;
    if (!why) why = &local;
    if (size > kMaxSourceBytes) {
        *why = Format(L"is %llu bytes, more than allowed", (unsigned long long)size);
        return Status::TooLarge;
    }
    if (!bytes || !size) {
        *why = L"is empty";
        return Status::NotAnImage;
    }
    ComScope com;
    const ComPtr<IWICImagingFactory> wic = Factory(why);
    if (!wic) return Status::Failed;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(const_cast<BYTE *>(bytes), (DWORD)size))) {
        *why = L"could not be read from memory";
        return Status::Failed;
    }
    const HRESULT hr = wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) {
        *why = Format(L"is not a picture any installed codec reads (0x%08lx)", (unsigned long)hr);
        return Status::NotAnImage;
    }
    return DecodeHdrWith(wic.Get(), decoder.Get(), out, hdr, why);
}

bool SaysHdrBytes(const uint8_t *bytes, size_t size) {
    if (!bytes) return false;
    // meta (a full box: four bytes of version and flags first) > iprp > ipco > colr of type nclx: two bytes of
    // colour primaries, then two of transfer characteristics, 16 being PQ and 18 HLG (ITU-T H.273).
    return Boxes(bytes, size, [](const uint8_t *type, const uint8_t *body, size_t length) {
        if (!Is(type, "meta") || length < 4) return false;
        return Boxes(body + 4, length - 4, [](const uint8_t *type, const uint8_t *body, size_t length) {
            if (!Is(type, "iprp")) return false;
            return Boxes(body, length, [](const uint8_t *type, const uint8_t *body, size_t length) {
                if (!Is(type, "ipco")) return false;
                return Boxes(body, length, [](const uint8_t *type, const uint8_t *body, size_t length) {
                    if (!Is(type, "colr") || length < 11 || !Is(body, "nclx")) return false;
                    const uint32_t transfer = ((uint32_t)body[6] << 8) | body[7];
                    return transfer == 16 || transfer == 18;
                });
            });
        });
    });
}

bool SaysHdr(const std::wstring &path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    std::vector<uint8_t> head(1 << 20);
    DWORD got = 0;
    const bool read = ReadFile(file, head.data(), (DWORD)head.size(), &got, nullptr) != FALSE;
    CloseHandle(file);
    return read && SaysHdrBytes(head.data(), got);
}

bool EncodeHdrJxr(const uint8_t *file, size_t bytes, std::vector<uint8_t> *jxr, std::wstring *why) {
    std::wstring local;
    if (!why) why = &local;
    jxr->clear();
    int width = 0, height = 0;
    if (!file || !hdrstill::ReadSize(file, bytes, bytes, &width, &height)) {
        *why = L"is not an HDR still";
        return false;
    }
    ComScope com;
    const ComPtr<IWICImagingFactory> wic = Factory(why);
    if (!wic) return false;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) || FAILED(wic->CreateEncoder(GUID_ContainerFormatWmp, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, &options))) {
        *why = L"JPEG XR encoder unavailable";
        return false;
    }
    // Nothing lost of what the half floats hold.
    PROPBAG2 name = {};
    VARIANT value;
    name.pstrName = const_cast<LPOLESTR>(L"Lossless");
    VariantInit(&value);
    value.vt = VT_BOOL;
    value.boolVal = VARIANT_TRUE;
    if (options) options->Write(1, &name, &value);
    WICPixelFormatGUID format = GUID_WICPixelFormat64bppRGBAHalf;
    if (FAILED(frame->Initialize(options.Get())) || FAILED(frame->SetSize((UINT)width, (UINT)height)) ||
        FAILED(frame->SetPixelFormat(&format)) || format != GUID_WICPixelFormat64bppRGBAHalf) {
        *why = L"JPEG XR encoder takes no half floats";
        return false;
    }
    // Written in strips of half floats, opaque.
    const auto half = [](float f) {
        uint32_t x;
        std::memcpy(&x, &f, 4);
        const uint32_t sign = (x >> 16) & 0x8000;
        const int exponent = (int)((x >> 23) & 0xFF) - 127 + 15;
        uint32_t mantissa = x & 0x7FFFFF;
        if (exponent <= 0) {
            if (exponent < -10) return (uint16_t)sign;
            mantissa |= 0x800000;
            const int shift = 14 - exponent;
            uint32_t m = mantissa >> shift;
            if ((mantissa >> (shift - 1)) & 1) ++m;  // round half up
            return (uint16_t)(sign | m);
        }
        if (exponent >= 31) return (uint16_t)(sign | 0x7BFF);  // the largest, never infinity
        uint32_t h = sign | ((uint32_t)exponent << 10) | (mantissa >> 13);
        if (mantissa & 0x1000) ++h;  // round half up; a carry moves into the exponent as it should
        return (uint16_t)h;
    };
    const uint8_t *pixels = file + hdrstill::kHeaderBytes;
    std::vector<uint16_t> strip((size_t)width * kHdrStripRows * 4);
    for (int y = 0; y < height; y += (int)kHdrStripRows) {
        const int rows = std::min((int)kHdrStripRows, height - y);
        for (size_t i = 0; i < (size_t)width * rows; ++i) {
            const uint8_t *p = pixels + ((size_t)y * width + i) * 4;
            float scrgb[3];
            hdrstill::ScRgbOf((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24), scrgb);
            for (int c = 0; c < 3; ++c) strip[i * 4 + c] = half(scrgb[c]);
            strip[i * 4 + 3] = 0x3C00;  // 1.0
        }
        if (FAILED(frame->WritePixels((UINT)rows, (UINT)width * 8, (UINT)((size_t)width * rows * 8), reinterpret_cast<BYTE *>(strip.data())))) {
            *why = L"could not be encoded as JPEG XR";
            return false;
        }
    }
    STATSTG stat{};
    LARGE_INTEGER zero{};
    if (FAILED(frame->Commit()) || FAILED(encoder->Commit()) || FAILED(stream->Stat(&stat, STATFLAG_NONAME)) ||
        stat.cbSize.QuadPart > 0x7FFFFFFF || FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr))) {
        *why = L"could not be encoded as JPEG XR";
        return false;
    }
    std::vector<uint8_t> out((size_t)stat.cbSize.QuadPart);
    ULONG got = 0;
    if (FAILED(stream->Read(out.data(), (ULONG)out.size(), &got)) || got != out.size()) {
        *why = L"could not be encoded as JPEG XR";
        return false;
    }
    *jxr = std::move(out);
    return true;
}

}  // namespace animelogon::image
