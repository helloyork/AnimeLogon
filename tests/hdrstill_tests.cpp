// HDR stills (animelogon/hdrstill.h): image.dds's layout and what is refused, the PQ curve, the SDR picture made
// as the logon screen brings the still onto an SDR display, telling HDR pictures from SDR ones as they are imported,
// the colour a HEIF or AVIF file says it is in, the package form (wallpaper.jxr, theme format 5), and what the
// elevated side takes.
#include "check.h"

#include <windows.h>
#include <DirectXPackedVector.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/hdrstill.h"
#include "animelogon/image.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "commit.h"
#include "displaylight.h"
#include "exporter.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"

using namespace animelogon;
using Microsoft::WRL::ComPtr;

namespace {

bool Near(double a, double b, double within) { return std::fabs(a - b) <= within; }

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-hdr-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

// An import directory in the shape the elevated commands accept, under `scratch`.
std::wstring ImportDir(const std::wstring &scratch) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) { return scratch::WriteFileBytes(path, bytes.data(), bytes.size()); }
bool Write(const std::wstring &path, const std::string &text) { return scratch::WriteFileBytes(path, text.data(), text.size()); }
std::vector<uint8_t> ReadAll(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(path, &bytes, 256 * 1024 * 1024);
    return bytes;
}
std::string Text(const std::vector<uint8_t> &bytes) { return std::string(bytes.begin(), bytes.end()); }

uint32_t Word(const std::vector<uint8_t> &file, size_t pixel) {
    const uint8_t *p = file.data() + hdrstill::kHeaderBytes + pixel * 4;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Linear scRGB light, four floats a pixel: a dim gradient across, a bright band down the middle that reaches
// `brightest` (scRGB, 80 nits each), and saturated colours in the corners.
std::vector<float> Light(int w, int h, float brightest) {
    std::vector<float> rgba((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float *c = &rgba[((size_t)y * w + x) * 4];
            const float u = (x + 0.5f) / w, v = (y + 0.5f) / h;
            c[0] = 0.8f * u;
            c[1] = 0.5f * v;
            c[2] = 0.3f;
            if (std::fabs(u - 0.5f) < 0.2f) {
                const float lift = brightest * (1.0f - std::fabs(u - 0.5f) / 0.2f);
                for (int k = 0; k < 3; ++k) c[k] = std::max(c[k], lift * (k == 2 ? 0.9f : 1.0f));
            }
            if (x == 0 && y == 0) c[0] = 3.0f, c[1] = 0.0f, c[2] = 0.0f;
            if (x == w - 1 && y == 0) c[0] = 0.0f, c[1] = 2.0f, c[2] = 0.0f;
            c[3] = 1.0f;
        }
    return rgba;
}

class Com {
public:
    Com() : owned_(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~Com() {
        if (owned_) CoUninitialize();
    }

private:
    bool owned_;
};

// A JPEG XR file of linear scRGB light in half floats, as a Game Bar HDR screenshot is; lossless.
std::vector<uint8_t> Jxr(int w, int h, const std::vector<float> &rgba) {
    Com com;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) || FAILED(wic->CreateEncoder(GUID_ContainerFormatWmp, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, &options)))
        return {};
    PROPBAG2 name = {};
    name.pstrName = const_cast<LPOLESTR>(L"Lossless");
    VARIANT value;
    VariantInit(&value);
    value.vt = VT_BOOL;
    value.boolVal = VARIANT_TRUE;
    options->Write(1, &name, &value);
    WICPixelFormatGUID format = GUID_WICPixelFormat64bppRGBAHalf;
    if (FAILED(frame->Initialize(options.Get())) || FAILED(frame->SetSize(w, h)) || FAILED(frame->SetPixelFormat(&format)) ||
        format != GUID_WICPixelFormat64bppRGBAHalf)
        return {};
    std::vector<DirectX::PackedVector::HALF> halves(rgba.size());
    for (size_t i = 0; i < rgba.size(); ++i) halves[i] = DirectX::PackedVector::XMConvertFloatToHalf(rgba[i]);
    STATSTG stat{};
    LARGE_INTEGER zero{};
    if (FAILED(frame->WritePixels(h, w * 8, (UINT)(halves.size() * 2), reinterpret_cast<BYTE *>(halves.data()))) ||
        FAILED(frame->Commit()) || FAILED(encoder->Commit()) || FAILED(stream->Stat(&stat, STATFLAG_NONAME)) ||
        FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr)))
        return {};
    std::vector<uint8_t> out((size_t)stat.cbSize.QuadPart);
    ULONG got = 0;
    if (FAILED(stream->Read(out.data(), (ULONG)out.size(), &got)) || got != out.size()) return {};
    return out;
}

// ISO base media boxes, as a HEIF or AVIF file lays them out.
std::vector<uint8_t> Box(const char *type, const std::vector<uint8_t> &body) {
    std::vector<uint8_t> out(8);
    const uint32_t size = (uint32_t)(8 + body.size());
    out[0] = (uint8_t)(size >> 24), out[1] = (uint8_t)(size >> 16), out[2] = (uint8_t)(size >> 8), out[3] = (uint8_t)size;
    std::memcpy(&out[4], type, 4);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
std::vector<uint8_t> Join(std::initializer_list<std::vector<uint8_t>> parts) {
    std::vector<uint8_t> out;
    for (const auto &p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}
// A file whose one image says it is in colour of `transfer` (ITU-T H.273: 16 PQ, 18 HLG, 13 sRGB), or with
// an ICC profile in its place.
std::vector<uint8_t> Heif(uint16_t transfer, bool profile = false) {
    const std::vector<uint8_t> nclx = {'n', 'c', 'l', 'x', 0, 9, (uint8_t)(transfer >> 8), (uint8_t)transfer, 0, 9, 0x80};
    const std::vector<uint8_t> prof = {'p', 'r', 'o', 'f', 0, 0, 0, 0, 0, 0, 0, 0};
    const std::vector<uint8_t> ipco = Box("ipco", Join({Box("ispe", std::vector<uint8_t>(12, 0)), Box("colr", profile ? prof : nclx)}));
    const std::vector<uint8_t> meta = Box("meta", Join({std::vector<uint8_t>(4, 0), Box("hdlr", std::vector<uint8_t>(25, 0)), Box("iprp", ipco)}));
    return Join({Box("ftyp", {'a', 'v', 'i', 'f', 0, 0, 0, 0, 'm', 'i', 'f', '1'}), meta, Box("mdat", std::vector<uint8_t>(16, 7))});
}

// What a staged HDR still holds: its wallpaper.ini, image.dds and still.bmp.
struct Staged {
    std::string ini;
    std::vector<uint8_t> dds, still;
};
Staged StagedOf(int w, int h, float brightest) {
    Staged s;
    const std::vector<float> rgba = Light(w, h, brightest);
    s.dds = hdrstill::Build(w, h, rgba.data(), rgba.size());
    WallpaperInfo info;
    info.kind = WallpaperKind::Image;
    info.name = L"Night";
    info.width = w;
    info.height = h;
    info.hdr = L"pq";
    info.hdrPeak = hdrstill::Peak(s.dds.data(), s.dds.size());
    const std::vector<uint8_t> sdr = hdrstill::ToSdr(s.dds.data(), s.dds.size(), info.hdrPeak);
    s.still = bitmap::Build(w, h, sdr.data(), sdr.size());
    s.ini = ToUtf8(SerializeWallpaperInfo(info));
    return s;
}
std::wstring Stage(const std::wstring &scratch, const Staged &s) {
    const std::wstring dir = ImportDir(scratch);
    if (!s.ini.empty()) Write(dir + L"\\wallpaper.ini", s.ini);
    if (!s.dds.empty()) Write(dir + L"\\image.dds", s.dds);
    if (!s.still.empty()) Write(dir + L"\\still.bmp", s.still);
    return dir;
}

const std::wstring kIdA = L"0123456789abcdef";

}  // namespace

TEST(HdrStillHeaderIsExactlyItsLayout) {
    uint8_t header[hdrstill::kHeaderBytes];
    CHECK(hdrstill::MakeHeader(5, 3, header));
    CHECK(std::memcmp(header, "DDS ", 4) == 0);
    int w = 0, h = 0;
    const uint64_t bytes = hdrstill::kHeaderBytes + 5 * 3 * 4;
    CHECK(hdrstill::ReadSize(header, sizeof(header), bytes, &w, &h) && w == 5 && h == 3);
    // The file is exactly as long as it says.
    w = h = 0;
    CHECK(!hdrstill::ReadSize(header, sizeof(header), bytes - 1, &w, &h) && w == 0 && h == 0);
    CHECK(!hdrstill::ReadSize(header, sizeof(header), bytes + 1, &w, &h));
    // Cut short.
    CHECK(!hdrstill::ReadSize(header, sizeof(header) - 1, bytes, &w, &h));
    // Any bit of the header otherwise is another file.
    size_t taken = 0;
    for (size_t i = 0; i < sizeof(header); ++i)
        for (int bit = 0; bit < 8; ++bit) {
            uint8_t other[hdrstill::kHeaderBytes];
            std::memcpy(other, header, sizeof(header));
            other[i] ^= (uint8_t)(1 << bit);
            int ow = 0, oh = 0;
            // A changed width or height is a file of another size, which this one is not.
            if (hdrstill::ReadSize(other, sizeof(other), bytes, &ow, &oh)) ++taken;
        }
    CHECK(taken == 0);
    // Within bitmap.h's limits only.
    CHECK(!hdrstill::MakeHeader(0, 3, header) && !hdrstill::MakeHeader(5, 0, header));
    CHECK(!hdrstill::MakeHeader(bitmap::kMaxLongSide + 1, 4, header) && !hdrstill::MakeHeader(4, bitmap::kMaxLongSide + 1, header));
    CHECK(!hdrstill::MakeHeader(bitmap::kMaxShortSide + 1, bitmap::kMaxShortSide + 1, header));
    // Built whole: the header, then a word a pixel with its top two bits set.
    const std::vector<float> rgba = Light(4, 2, 4.0f);
    const std::vector<uint8_t> file = hdrstill::Build(4, 2, rgba.data(), rgba.size());
    CHECK(file.size() == hdrstill::kHeaderBytes + 4 * 2 * 4 && hdrstill::ReadSize(file.data(), file.size(), file.size(), &w, &h) && w == 4 && h == 2);
    for (size_t i = 0; i < 8; ++i) CHECK(Word(file, i) >> 30 == 3);
    CHECK(hdrstill::Build(4, 2, rgba.data(), rgba.size() - 4).empty());
    const uint32_t one = 0;
    CHECK(hdrstill::FromPixels(1, 2, &one, 1).empty());
    CHECK(hdrstill::Peak(file.data(), file.size() - 1) == 0 && hdrstill::ToSdr(file.data(), file.size() - 1, 100).empty());
}

TEST(HdrStillPqCurve) {
    // SMPTE ST 2084's ends, and the levels BT.2408 gives: 100 nits at 50.8 %, 203 at 58 %.
    CHECK(hdrstill::PqToNits(0.0f) == 0.0f);
    CHECK(Near(hdrstill::PqToNits(1.0f), 10000.0, 0.5));
    CHECK(Near(hdrstill::NitsToPq(10000.0f), 1.0, 1e-5));
    CHECK(Near(hdrstill::NitsToPq(100.0f), 0.50808, 2e-4));
    CHECK(Near(hdrstill::NitsToPq(203.0f), 0.5807, 2e-3));
    CHECK(Near(hdrstill::NitsToPq(1000.0f), 0.75183, 2e-4));
    for (const float nits : {0.01f, 0.5f, 5.0f, 80.0f, 203.0f, 600.0f, 1000.0f, 4000.0f, 10000.0f})
        CHECK(Near(hdrstill::PqToNits(hdrstill::NitsToPq(nits)), nits, nits * 1e-4 + 1e-6));
    // The same curve and mapping as the logon screen's.
    for (const float pq : {0.1f, 0.4f, 0.58f, 0.75f, 0.9f}) CHECK(Near(hdrstill::PqToNits(pq), displaylight::PqToNits(pq), displaylight::PqToNits(pq) * 1e-4));
    for (const float nits : {50.0f, 203.0f, 400.0f, 900.0f}) CHECK(Near(hdrstill::ToneMap(nits, 1000.0f, 203.0f), displaylight::ToneMap(nits, 1000.0f, 203.0f), 0.01));
    // A source barely brighter than its target, which PQ does not tell from it in floats, is cut off at the target.
    for (const float source : {203.0001f, 203.002f, 203.008f, 203.5f}) {
        CHECK(Near(hdrstill::ToneMap(source, source, 203.0f), 203.0, 0.2));
        CHECK(Near(hdrstill::ToneMap(100.0f, source, 203.0f), 100.0, 0.01));
    }

    // One pixel and back, to within a code: grey, white, past white, a pure BT.709 red.
    for (const float level : {0.01f, 0.25f, 1.0f, 2.5f, 12.5f, 100.0f}) {
        const float in[3] = {level, level, level};
        float back[3];
        hdrstill::ScRgbOf(hdrstill::Encode(in), back);
        for (int c = 0; c < 3; ++c) CHECK(Near(back[c], level, level * 0.012));
    }
    const float red[3] = {1.0f, 0.0f, 0.0f};
    float back[3];
    hdrstill::ScRgbOf(hdrstill::Encode(red), back);
    CHECK(Near(back[0], 1.0, 0.012) && Near(back[1], 0.0, 0.002) && Near(back[2], 0.0, 0.002));
    // Held within 0 and 10,000 nits; what is not a number is nothing.
    const float over[3] = {200.0f, 200.0f, 200.0f}, under[3] = {-1.0f, -1.0f, -1.0f}, none[3] = {NAN, NAN, NAN};
    hdrstill::ScRgbOf(hdrstill::Encode(over), back);
    CHECK(Near(back[0], 125.0, 0.1) && Near(back[1], 125.0, 0.1) && Near(back[2], 125.0, 0.1));
    CHECK((hdrstill::Encode(under) & 0x3FFFFFFF) == 0 && (hdrstill::Encode(none) & 0x3FFFFFFF) == 0);
}

TEST(HdrStillsSdrPictureIsTheLockScreensOnAnSdrDisplay) {
    const int w = 48, h = 20;
    const std::vector<float> rgba = Light(w, h, 50.0f);  // 3,792 nits at its brightest, a pixel off the middle
    const std::vector<uint8_t> file = hdrstill::Build(w, h, rgba.data(), rgba.size());
    const int peak = hdrstill::Peak(file.data(), file.size());
    if (peak < 3750 || peak > 3850) std::printf("  its peak is %d nits\n", peak);
    CHECK(peak >= 3750 && peak <= 3850);
    const std::vector<uint8_t> sdr = hdrstill::ToSdr(file.data(), file.size(), peak);
    CHECK(sdr.size() == (size_t)w * h * 4);
    if (sdr.size() != (size_t)w * h * 4) return;
    int worst = 0;
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        const uint32_t word = Word(file, i);
        const float pq[3] = {(word & 1023) / 1023.0f, ((word >> 10) & 1023) / 1023.0f, ((word >> 20) & 1023) / 1023.0f};
        float shown[3];
        displaylight::FromPqTo(pq, (float)peak, displaylight::SdrTarget(), shown);
        for (int c = 0; c < 3; ++c) {
            const int level = (int)std::lround(std::clamp(shown[c], 0.0f, 1.0f) * 255.0f);
            worst = std::max(worst, std::abs(level - (int)sdr[i * 4 + 2 - c]));
        }
        CHECK(sdr[i * 4 + 3] == 255);
    }
    if (worst > 1) std::printf("  the SDR picture is %d levels from the logon screen's\n", worst);
    CHECK(worst <= 1);
    // The brightest is brought to white, not past it, and the dim gradient stays dim.
    CHECK(sdr[((size_t)(h / 2) * w + w / 2) * 4 + 1] >= 250);
    CHECK(sdr[((size_t)(h / 2) * w + 2) * 4 + 1] < 200);
}

TEST(HdrPicturesAreToldFromSdrOnes) {
    const int w = 40, h = 24;
    const std::vector<float> bright = Light(w, h, 4.0f);
    const std::vector<uint8_t> jxr = Jxr(w, h, bright);
    CHECK(!jxr.empty());
    image::HdrPicture p;
    bool hdr = false;
    std::wstring why;
    CHECK(image::DecodeHdrBytes(jxr.data(), jxr.size(), &p, &hdr, &why) == image::Status::Ok && hdr);
    CHECK(p.width == w && p.height == h && p.pixels.size() == (size_t)w * h);
    if (p.pixels.size() != (size_t)w * h) return;
    // Its light, to within a code.
    for (size_t i = 0; i < p.pixels.size(); ++i) {
        float back[3];
        hdrstill::ScRgbOf(p.pixels[i], back);
        for (int c = 0; c < 3; ++c) CHECK(Near(back[c], bright[i * 4 + c], bright[i * 4 + c] * 0.012 + 0.01));
    }
    // Light within SDR white in half floats is an SDR picture, which the usual way takes.
    std::vector<float> dim = Light(w, h, 0.0f);
    for (size_t i = 0; i < dim.size(); ++i) dim[i] = std::min(dim[i], 1.0f);
    const std::vector<uint8_t> sdrJxr = Jxr(w, h, dim);
    CHECK(image::DecodeHdrBytes(sdrJxr.data(), sdrJxr.size(), &p, &hdr, &why) == image::Status::Ok && !hdr && p.pixels.empty());
    image::Picture flat;
    CHECK(image::NormalizeBytes(sdrJxr.data(), sdrJxr.size(), &flat, &why) == image::Status::Ok && flat.width == w);
    // Eight bits: SDR.
    std::vector<uint8_t> png;
    std::vector<uint8_t> grey((size_t)w * h * 4, 200);
    CHECK(image::EncodePng(w, h, grey.data(), grey.size(), &png, nullptr));
    CHECK(image::DecodeHdrBytes(png.data(), png.size(), &p, &hdr, &why) == image::Status::Ok && !hdr);
    // Not a picture.
    const std::string junk = "not a picture at all";
    CHECK(image::DecodeHdrBytes(reinterpret_cast<const uint8_t *>(junk.data()), junk.size(), &p, &hdr, &why) == image::Status::NotAnImage && !hdr);
    // Wider than the limit: scaled down by area, still past SDR white.
    const int wide = bitmap::kMaxLongSide + 400;
    const std::vector<uint8_t> big = Jxr(wide, 4, Light(wide, 4, 6.0f));
    CHECK(image::DecodeHdrBytes(big.data(), big.size(), &p, &hdr, &why) == image::Status::Ok && hdr);
    CHECK(p.width == bitmap::kMaxLongSide && p.height >= 1);
}

TEST(AnHdrStillGoesIntoAPackageAndComesBackAsItWas) {
    const int w = 36, h = 18;
    const std::vector<float> rgba = Light(w, h, 30.0f);
    const std::vector<uint8_t> file = hdrstill::Build(w, h, rgba.data(), rgba.size());
    std::vector<uint8_t> jxr;
    std::wstring why;
    CHECK(image::EncodeHdrJxr(file.data(), file.size(), &jxr, &why) && !jxr.empty());
    image::HdrPicture p;
    bool hdr = false;
    CHECK(image::DecodeHdrBytes(jxr.data(), jxr.size(), &p, &hdr, &why) == image::Status::Ok && hdr);
    const std::vector<uint8_t> again = hdrstill::FromPixels(p.width, p.height, p.pixels.data(), p.pixels.size());
    // Code for code.
    if (again != file) {
        int off = 0;
        for (size_t i = 0; i < (size_t)w * h && again.size() == file.size(); ++i)
            for (int c = 0; c < 3; ++c) off = std::max(off, std::abs((int)((Word(again, i) >> (10 * c)) & 1023) - (int)((Word(file, i) >> (10 * c)) & 1023)));
        std::printf("  back from JPEG XR: %d codes off at most\n", off);
    }
    CHECK(again == file);
    CHECK(!image::EncodeHdrJxr(file.data(), file.size() - 1, &jxr, &why) && jxr.empty());
}

TEST(SaysHdrReadsTheColourOfAHeifOrAvifPicture) {
    const std::vector<uint8_t> pq = Heif(16), hlg = Heif(18), srgb = Heif(13), icc = Heif(16, true);
    CHECK(image::SaysHdrBytes(pq.data(), pq.size()));
    CHECK(image::SaysHdrBytes(hlg.data(), hlg.size()));
    CHECK(!image::SaysHdrBytes(srgb.data(), srgb.size()));
    CHECK(!image::SaysHdrBytes(icc.data(), icc.size()));
    // Cut anywhere, it says nothing it cannot read whole.
    for (size_t n = 0; n < pq.size() - 24; ++n) CHECK(!image::SaysHdrBytes(pq.data(), n));
    CHECK(!image::SaysHdrBytes(nullptr, 0));
    // A box that says it is longer than the file.
    std::vector<uint8_t> lying = pq;
    lying[3] = 0xFF;
    lying[2] = 0xFF;
    CHECK(!image::SaysHdrBytes(lying.data(), lying.size()));
}

TEST(WallpaperIniSaysAnHdrStill) {
    WallpaperInfo info;
    info.kind = WallpaperKind::Image;
    info.name = L"Night";
    info.width = 64;
    info.height = 32;
    const std::wstring sdr = SerializeWallpaperInfo(info);
    CHECK(sdr.find(L"hdr") == std::wstring::npos);
    info.hdr = L"pq";
    info.hdrPeak = 1200;
    const std::wstring text = SerializeWallpaperInfo(info);
    CHECK(text.find(L"hdr = pq\r\n") != std::wstring::npos && text.find(L"hdr_peak = 1200\r\n") != std::wstring::npos);
    WallpaperInfo back;
    CHECK(ParseWallpaperInfo(text, &back) && back.hdr == L"pq" && back.hdrPeak == 1200 && back.kind == WallpaperKind::Image);
    CHECK(ParseWallpaperInfo(sdr, &back) && back.hdr.empty() && back.hdrPeak == 0);
    const auto with = [&](const std::wstring &from, const std::wstring &to) {
        std::wstring t = text;
        t.replace(t.find(from), from.size(), to);
        WallpaperInfo w;
        return ParseWallpaperInfo(t, &w);
    };
    CHECK(!with(L"hdr = pq", L"hdr = hlg"));
    CHECK(!with(L"hdr_peak = 1200\r\n", L""));
    CHECK(!with(L"hdr_peak = 1200", L"hdr_peak = 0"));
    CHECK(!with(L"hdr_peak = 1200", L"hdr_peak = 10001"));
    CHECK(!with(L"hdr_peak = 1200", L"hdr_peak = lots"));
    CHECK(with(L"hdr_peak = 1200", L"hdr_peak = 10000"));
}

TEST(ThemeFormatFiveIsAPackageWithAnHdrStill) {
    const auto xml = [](const char *format, const char *wallpaper) {
        return std::string("<theme format=\"") + format + "\" name=\"t\"><wallpaper ref=\"" + wallpaper + "\" fit=\"fill\"/></theme>";
    };
    theme::Theme t;
    std::wstring why;
    bool newer = false;
    CHECK(theme::Parse(xml("5", "wallpaper.jxr"), theme::Form::Package, &t, &why) && t.wallpaper == L"wallpaper.jxr");
    // An earlier format cannot name one, so that an AnimeLogon that reads no format 5 says it needs a newer one.
    CHECK(!theme::Parse(xml("4", "wallpaper.jxr"), theme::Form::Package, &t, &why, &newer) && !newer);
    CHECK(!theme::Parse(xml("1", "wallpaper.jxr"), theme::Form::Package, &t, &why));
    CHECK(theme::Parse(xml("5", "wallpaper.png"), theme::Form::Package, &t, &why));
    CHECK(!theme::Parse(xml("6", "wallpaper.png"), theme::Form::Package, &t, &why, &newer) && newer);
    // Written as format 5 exactly when its wallpaper is one.
    t = theme::Theme();
    t.name = L"t";
    t.wallpaper = theme::kHdrStillWallpaper;
    CHECK(theme::Normalize(t).find("format=\"5\"") != std::string::npos);
    t.wallpaper = L"wallpaper.png";
    CHECK(theme::Normalize(t).find("format=\"5\"") == std::string::npos);
    // A package carries it as its wallpaper.
    std::vector<package::Item> items{{"theme.xml", L"", {}}, {"wallpaper.jxr", L"", {1, 2, 3}}};
    const std::string text = xml("5", "wallpaper.jxr");
    items[0].bytes.assign(text.begin(), text.end());
    std::vector<uint8_t> archive;
    package::Reader reader;
    CHECK(package::WriteToMemory(items, &archive, nullptr) && reader.OpenBytes(archive, nullptr));
    CHECK(reader.Wallpaper() && reader.Wallpaper()->name == "wallpaper.jxr");
}

TEST(TheElevatedSideTakesAnHdrStillExactly) {
    const std::wstring scratch = ScratchDir();
    scratch::PlainTarget t(scratch + L"\\data");
    const Staged good = StagedOf(24, 12, 20.0f);
    CHECK(store::CommitWallpaper(t, kIdA, Stage(scratch, good)) == commit::kOk);
    WallpaperInfo w;
    const scratch::ScratchStore disk(t);
    CHECK(disk.LoadWallpaper(kIdA, &w, nullptr) && w.kind == WallpaperKind::Image && w.hdr == L"pq");
    CHECK(w.hdrPeak == hdrstill::Peak(good.dds.data(), good.dds.size()) && w.width == 24 && w.height == 12);
    CHECK(w.sha256 == Sha256Of(good.dds.data(), good.dds.size()));
    CHECK(ReadAll(w.hdrPath) == good.dds && ReadAll(w.imagePath) == good.still && !Exists(store::In(t, WallpaperImagePath(kIdA))));
    CHECK(w.hdrPath == store::In(t, WallpaperHdrImagePath(kIdA)) && w.imagePath == store::In(t, WallpaperStillPath(kIdA)));
    CHECK(store::RemoveWallpaper(t, kIdA) == commit::kOk && !Exists(store::In(t, WallpaperDir(kIdA))));

    // Anything else is refused, and nothing is written.
    const auto refused = [&](const Staged &s, const wchar_t *extra = nullptr) {
        const std::wstring dir = Stage(scratch, s);
        if (extra) Write(dir + L"\\" + extra, std::string("x"));
        const int code = store::CommitWallpaper(t, kIdA, dir);
        return code != commit::kOk && !Exists(store::In(t, WallpaperDir(kIdA)));
    };
    Staged s = good;
    s.dds.pop_back();
    CHECK(refused(s));
    s = good;
    s.dds.push_back(0);
    CHECK(refused(s));
    s = good;
    s.dds[100] ^= 1;  // a byte of the header
    CHECK(refused(s));
    s = good;
    s.dds.resize(hdrstill::kHeaderBytes);
    CHECK(refused(s));
    // Of another size than wallpaper.ini says.
    s = good;
    s.dds = StagedOf(20, 12, 20.0f).dds;
    CHECK(refused(s));
    s = good;
    s.still = StagedOf(20, 12, 20.0f).still;
    CHECK(refused(s));
    s = good;
    s.still[0] = 'X';
    CHECK(refused(s));
    // Missing one, or with another file.
    s = good;
    s.still.clear();
    CHECK(refused(s));
    s = good;
    s.dds.clear();
    CHECK(refused(s));
    CHECK(refused(good, L"image.bmp"));
    // wallpaper.ini that does not say it is one: image.bmp is what it would need.
    s = good;
    WallpaperInfo plain;
    ParseWallpaperInfo(FromUtf8(good.ini), &plain);
    plain.hdr.clear();
    plain.hdrPeak = 0;
    s.ini = ToUtf8(SerializeWallpaperInfo(plain));
    CHECK(refused(s));
    secure::RemoveTree(scratch);
}

TEST(AnHdrPictureIsImportedAsAnHdrStillAndExportedAsOne) {
    const Com com;
    const std::wstring scratch = ScratchDir();
    scratch::PlainTarget t(scratch + L"\\data");
    const scratch::ScratchStore disk(t);
    std::atomic<bool> cancel{false};
    const int w = 32, h = 16;
    const std::wstring source = scratch + L"\\Night.jxr";
    CHECK(Write(source, Jxr(w, h, Light(w, h, 12.0f))));

    // A wallpaper alone.
    const std::wstring dir = ImportDir(scratch);
    const staging::Result r = staging::Wallpaper(source, dir, cancel, nullptr);
    CHECK(r.ok && r.warning.empty() && Exists(dir + L"\\image.dds") && Exists(dir + L"\\still.bmp") && !Exists(dir + L"\\image.bmp"));
    const std::vector<uint8_t> dds = ReadAll(dir + L"\\image.dds");
    const std::vector<uint8_t> sdr = hdrstill::ToSdr(dds.data(), dds.size(), hdrstill::Peak(dds.data(), dds.size()));
    CHECK(ReadAll(dir + L"\\still.bmp") == bitmap::Build(w, h, sdr.data(), sdr.size()));
    CHECK(store::CommitWallpaper(t, kIdA, dir) == commit::kOk);
    WallpaperInfo info;
    CHECK(disk.LoadWallpaper(kIdA, &info, nullptr) && info.hdr == L"pq" && info.name == L"Night" && ReadAll(info.hdrPath) == dds);

    // An SDR picture goes the way it always has.
    std::vector<float> dim = Light(w, h, 0.0f);
    for (float &v : dim) v = std::min(v, 1.0f);
    const std::wstring flatSource = scratch + L"\\Day.jxr";
    CHECK(Write(flatSource, Jxr(w, h, dim)));
    const std::wstring flatDir = ImportDir(scratch);
    CHECK(staging::Wallpaper(flatSource, flatDir, cancel, nullptr).ok && Exists(flatDir + L"\\image.bmp") && !Exists(flatDir + L"\\image.dds"));
    CHECK(Text(ReadAll(flatDir + L"\\wallpaper.ini")).find("hdr") == std::string::npos);

    // A new theme: named as an HDR still in the package form, which is format 5.
    const std::wstring themeDir = ImportDir(scratch);
    CHECK(staging::Media(source, themeDir, cancel, nullptr).ok);
    const std::string staged = Text(ReadAll(themeDir + L"\\theme.xml"));
    CHECK(staged.find("format=\"5\"") != std::string::npos && staged.find("wallpaper.jxr") != std::string::npos);
    store::PackageResult installed;
    CHECK(store::CommitPackage(t, themeDir, &installed) == commit::kOk);
    // The same light is the same wallpaper.
    CHECK(installed.wallpaperReused && installed.wallpaperId == kIdA);
    theme::Theme th;
    CHECK(disk.LoadTheme(installed.themeId, &th, nullptr) && th.wallpaper == kIdA);

    // Exported, it goes as wallpaper.jxr in a theme of format 5, and comes back as the same wallpaper.
    Settings settings;
    std::vector<package::Item> items;
    std::wstring error;
    CHECK(exporter::Build(installed.themeId, settings, disk, scratch, &items, &error));
    std::vector<uint8_t> archive;
    package::Reader reader;
    CHECK(package::WriteToMemory(items, &archive, nullptr) && reader.OpenBytes(archive, nullptr));
    CHECK(reader.Wallpaper() && reader.Wallpaper()->name == "wallpaper.jxr");
    std::vector<uint8_t> bytes;
    CHECK(reader.Read(reader.Theme(), package::kMaxXmlBytes, &bytes, nullptr) && Text(bytes).find("format=\"5\"") != std::string::npos);
    const std::wstring file = scratch + L"\\Night.altheme";
    CHECK(Write(file, archive));
    const std::wstring back = ImportDir(scratch);
    CHECK(staging::Package(file, back, cancel, nullptr).ok && Exists(back + L"\\wallpaper\\image.dds"));
    store::PackageResult again;
    CHECK(store::CommitPackage(t, back, &again) == commit::kOk && again.wallpaperReused && again.wallpaperId == kIdA);

    // A package that says its wallpaper is an HDR still and stages another, or the other way, is refused.
    const std::wstring mixed = ImportDir(scratch);
    CHECK(staging::Package(file, mixed, cancel, nullptr).ok);
    std::string themeText = Text(ReadAll(mixed + L"\\theme.xml"));
    const size_t at = themeText.find("wallpaper.jxr");
    CHECK(at != std::string::npos);
    if (at != std::string::npos) {
        themeText.replace(at, 13, "wallpaper.png");
        Write(mixed + L"\\theme.xml", themeText);
        CHECK(store::CommitPackage(t, mixed, nullptr) != commit::kOk);
    }
    secure::RemoveTree(scratch);
}
