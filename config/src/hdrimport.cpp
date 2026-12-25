#include "hdrimport.h"

#include <windows.h>
#include <codecapi.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#include "animelogon/bitmap.h"
#include "animelogon/gpu.h"
#include "animelogon/hdrstill.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"
#include "animelogon/videohost.h"
#include "hdrstage.h"
#include "hdrstream.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace hdrimport {
namespace {

namespace ipc = video::ipc;

constexpr DWORD kVideo = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
// The SDR display the fallback and the still are made for: its white and its peak (displaylight.h TargetOf).
constexpr float kSdrNits = hdrstill::kSdrReferenceNits;
// The largest picture the lock screen plays an SDR video at (transcode.h); a larger HDR video's SDR copy is
// made smaller.
constexpr int kMaxSdrSide = 3840;
// How long video.exe has to read the file and hand over the first frame.
constexpr ULONGLONG kCardWaitMs = 15000;

// Work files beside what is staged, removed before the staging is handed on.
constexpr const wchar_t *kHevcAv1 = L"hevc.av1.mp4";

struct MfScope {
    // Asked first whether it is there at all (transcode.h): MFStartup would end the process where it is not.
    bool ok = transcode::MediaFoundationPresent() && SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    ~MfScope() {
        if (ok) MFShutdown();
    }
};

std::wstring FileName(const std::wstring &path) { return path.substr(path.find_last_of(L"\\/") + 1); }

bool InPlace(const transcode::Source &s) { return s.file != INVALID_HANDLE_VALUE && s.file != nullptr; }

HANDLE OpenRead(const std::wstring &path) {
    return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}

bool WriteAll(const std::wstring &path, const void *data, size_t size) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(f, data, (DWORD)size, &wrote, nullptr) && wrote == size;
    CloseHandle(f);
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

// `message` with what went wrong, for whoever looks into it (staging.cpp WithDetail).
std::wstring Detailed(const std::wstring &message, const std::wstring &detail) {
    return detail.empty() ? message : message + L"\n" + i18n::Tr("import.error.detail", {{L"why", detail}});
}

transcode::Result Failed(const std::wstring &error) {
    transcode::Result r;
    r.error = error;
    return r;
}

// Runs `rows(from, to)` over [0, count) in a few bands at once: the tone mapping of a 4K frame is a few tens of
// milliseconds a band. Each band starts on an even row, so that NV12's 2 x 2 blocks are never split.
void ForBands(int count, const std::function<void(int, int)> &rows) {
    const int threads = std::clamp((int)std::thread::hardware_concurrency() / 2, 1, 4);
    const int band = ((count + threads - 1) / threads + 1) & ~1;
    if (threads == 1 || count < 64) return rows(0, count);
    std::vector<std::thread> running;
    // Waited for however this ends: they work on what the caller holds, and there may not be the memory for all of them.
    const struct Join {
        std::vector<std::thread> &running;
        ~Join() {
            for (std::thread &t : running) t.join();
        }
    } join{running};
    for (int from = band; from < count; from += band) running.emplace_back(rows, from, std::min(count, from + band));
    rows(0, std::min(count, band));
}

}  // namespace

// --- What an SDR display shows ----------------------------------------------------------------------------------

float SourcePeak(const mp4copy::Colour &c) {
    if (c.transfer == ipc::kTransferHlg) return 1000.0f;
    const float mastered = c.maxLuminance / 10000.0f;
    if (c.mastering && mastered > 0 && mastered <= hdrstill::kMaxNits) return mastered;
    if (c.lightLevel && c.maxCll > 0 && c.maxCll <= hdrstill::kMaxNits) return (float)c.maxCll;
    return 1000.0f;
}

namespace {

constexpr int kSignalSteps = 4096, kScaleSteps = 4096, kSrgbSteps = 8192;

float Lookup(const std::vector<float> &table, float at) {
    const float x = std::clamp(at, 0.0f, 1.0f) * (float)(table.size() - 1);
    const size_t i = std::min((size_t)x, table.size() - 2);
    const float t = x - (float)i;
    return table[i] + (table[i + 1] - table[i]) * t;
}

float HlgToScene(float e) {
    constexpr float a = 0.17883277f, b = 0.28466892f, c = 0.55991073f;
    e = std::clamp(e, 0.0f, 1.0f);
    return e <= 0.5f ? e * e / 3.0f : (std::exp((e - c) / a) + b) / 12.0f;
}

}  // namespace

SdrPicture::SdrPicture(HdrTransfer transfer, bool fullRange, float sourcePeak)
    : hlg_(transfer == HdrTransfer::Hlg), full_(fullRange), peak_(std::max(sourcePeak, 1.0f)), kneeNits_(hdrstill::kMaxNits) {
    signal_.resize(kSignalSteps + 1);
    for (int i = 0; i <= kSignalSteps; ++i) {
        const float e = (float)i / kSignalSteps;
        signal_[i] = hlg_ ? HlgToScene(e) : hdrstill::PqToNits(e);
    }
    // BT.2390 bends only what lies above its knee; below, the light stays as it is.
    if (peak_ > kSdrNits) {
        const float top = hdrstill::NitsToPq(peak_), most = hdrstill::NitsToPq(kSdrNits) / top;
        kneeNits_ = hdrstill::PqToNits(std::max(1.5f * most - 0.5f, 0.0f) * top);
        scale_.resize(kScaleSteps + 1);
        for (int i = 0; i <= kScaleSteps; ++i) {
            const float nits = kneeNits_ + (peak_ - kneeNits_) * i / kScaleSteps;
            scale_[i] = nits > 0 ? hdrstill::ToneMap(nits, peak_, kSdrNits) / nits : 1.0f;
        }
    }
    srgb_.resize(kSrgbSteps + 1);
    for (int i = 0; i <= kSrgbSteps; ++i) srgb_[i] = hdrstill::LinearToSrgb((float)i / kSrgbSteps);
}

// The pixel's light in BT.709 nits, desaturated into BT.709 (hdr.hlsli IntoBt709).
void SdrPicture::Light(int y, int cb, int cr, float out[3]) const {
    float yy, u, v;
    if (full_) {
        yy = y / 1023.0f, u = (cb - 512) / 1023.0f, v = (cr - 512) / 1023.0f;
    } else {
        yy = (y - 64) / 876.0f, u = (cb - 512) / 896.0f, v = (cr - 512) / 896.0f;
    }
    // BT.2020 non-constant luminance.
    const float e[3] = {yy + 1.4746f * v, yy - 0.16455f * u - 0.57135f * v, yy + 1.8814f * u};
    float n[3];
    for (int c = 0; c < 3; ++c) n[c] = Lookup(signal_, e[c]);
    if (hlg_) {
        // The system gamma of a 1000-nit display, on the scene's luminance (hdr.hlsli HlgToNits).
        const float ys = 0.2627f * n[0] + 0.6780f * n[1] + 0.0593f * n[2];
        const float gain = 1000.0f * std::pow(std::max(ys, 1e-6f), 0.2f);
        for (float &c : n) c *= gain;
    }
    float l[3] = {1.6605f * n[0] - 0.5876f * n[1] - 0.0728f * n[2], -0.1246f * n[0] + 1.1329f * n[1] - 0.0083f * n[2],
                  -0.0182f * n[0] - 0.1006f * n[1] + 1.1187f * n[2]};
    const float lum = 0.2126f * l[0] + 0.7152f * l[1] + 0.0722f * l[2];
    const float least = std::min({l[0], l[1], l[2]});
    if (least < 0.0f && lum > 0.0f) {
        const float k = lum / (lum - least);
        for (float &c : l) c = lum + (c - lum) * k;
    }
    for (int c = 0; c < 3; ++c) out[c] = std::max(l[c], 0.0f);
}

void SdrPicture::Rgb(int y, int cb, int cr, float rgb[3]) const {
    float l[3];
    Light(y, cb, cr, l);
    // BT.2390 by the brightest channel, so that colours keep their hue (hdr.hlsli FromNitsTo).
    const float most = std::max({l[0], l[1], l[2]});
    float scale = 1.0f;
    if (most > kneeNits_ && !scale_.empty())
        scale = most >= peak_ ? kSdrNits / most : Lookup(scale_, (most - kneeNits_) / (peak_ - kneeNits_));
    for (int c = 0; c < 3; ++c) rgb[c] = Lookup(srgb_, l[c] * scale / kSdrNits);
}

namespace {

inline int Code(const uint8_t *row, int i) { return (row[i * 2] | row[i * 2 + 1] << 8) >> 6; }
inline uint8_t Byte(float v) { return (uint8_t)std::clamp((int)std::lround(v * 255.0f), 0, 255); }

}  // namespace

void SdrPicture::Bgra(const uint8_t *luma, const uint8_t *chroma, size_t pitch, int width, int height, uint8_t *bgra) const {
    ForBands(height, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            const uint8_t *l = luma + pitch * y, *c = chroma + pitch * (y / 2);
            uint8_t *out = bgra + (size_t)y * width * 4;
            for (int x = 0; x < width; ++x) {
                float rgb[3];
                Rgb(Code(l, x), Code(c, x / 2 * 2), Code(c, x / 2 * 2 + 1), rgb);
                out[x * 4] = Byte(rgb[2]), out[x * 4 + 1] = Byte(rgb[1]), out[x * 4 + 2] = Byte(rgb[0]), out[x * 4 + 3] = 255;
            }
        }
    });
}

void SdrPicture::Nv12(const uint8_t *luma, const uint8_t *chroma, size_t pitch, int width, int height, uint8_t *nv12, int outWidth,
                      int outHeight) const {
    uint8_t *uv = nv12 + (size_t)outWidth * outHeight;
    ForBands(outHeight, [&](int from, int to) {
        for (int y = from; y < to; y += 2) {
            for (int x = 0; x < outWidth; x += 2) {
                float sum[3] = {};
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) {
                        const int sx = (int)((int64_t)(x + dx) * width / outWidth), sy = (int)((int64_t)(y + dy) * height / outHeight);
                        const uint8_t *l = luma + pitch * sy, *c = chroma + pitch * (sy / 2);
                        float rgb[3];
                        Rgb(Code(l, sx), Code(c, sx / 2 * 2), Code(c, sx / 2 * 2 + 1), rgb);
                        // BT.709 luma of the encoded values, in the limited range.
                        const float yy = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
                        nv12[(size_t)(y + dy) * outWidth + x + dx] = (uint8_t)std::clamp((int)std::lround(16 + 219 * yy), 16, 235);
                        for (int k = 0; k < 3; ++k) sum[k] += rgb[k];
                    }
                const float r = sum[0] / 4, g = sum[1] / 4, b = sum[2] / 4, yy = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                uint8_t *at = uv + (size_t)(y / 2) * outWidth + x;
                at[0] = (uint8_t)std::clamp((int)std::lround(128 + 224 * (b - yy) / 1.8556f), 16, 240);
                at[1] = (uint8_t)std::clamp((int)std::lround(128 + 224 * (r - yy) / 1.5748f), 16, 240);
            }
        }
    });
}

// --- What the video is ------------------------------------------------------------------------------------------

namespace {

// What video.exe reads of an AV1 or VP9 file, with the AV1 sequence header or the first VP9 frame's header: the
// first packet is enough. False when video.exe says it is neither, cannot read it, or cannot start.
bool DemuxHead(HANDLE file, ipc::Stream *stream, uint32_t *transfer, uint32_t *bitDepth, std::wstring *why) {
    bool haveStream = false, haveHead = false;
    hdrstream::av1::SequenceHeader seq;
    bool haveSeq = false;
    const auto readSeq = [&](const uint8_t *data, size_t size) {
        std::vector<hdrstream::av1::Obu> obus;
        std::wstring ignored;
        if (!hdrstream::av1::Split(data, size, false, &obus, &ignored)) return;
        for (const hdrstream::av1::Obu &o : obus)
            if (o.type == hdrstream::av1::kSequenceHeader && !haveSeq)
                haveSeq = hdrstream::av1::ParseSequenceHeader(o.payload, o.payloadBytes, &seq, &ignored);
    };
    const auto onStream = [&](const ipc::Stream &s) {
        *stream = s;
        haveStream = true;
        return true;
    };
    const auto onPacket = [&](const ipc::Packet &p, const uint8_t *data) {
        if (p.flags & ipc::kPacketConfig) {
            if (stream->codec == ipc::kAv1 && p.bytes > 4 && (data[0] & 0x80)) readSeq(data + 4, p.bytes - 4);
            return true;
        }
        if (!p.bytes) return true;
        if (stream->codec == ipc::kAv1) {
            if (!haveSeq) readSeq(data, p.bytes);
        } else {
            std::vector<std::pair<const uint8_t *, size_t>> frames;
            std::wstring ignored;
            hdrstream::vp9::Frame f;
            if (hdrstream::vp9::SplitSuperframe(data, p.bytes, &frames, &ignored) && !frames.empty() &&
                hdrstream::vp9::ParseFrame(frames.front().first, frames.front().second, &f, &ignored) && f.described)
                *bitDepth = f.bitDepth;
        }
        haveHead = true;
        return false;  // enough
    };
    std::wstring said;
    video::Demux(file, onStream, onPacket, &said);
    if (!haveStream) {
        *why = said;
        return false;
    }
    *transfer = stream->transfer;
    if (haveSeq) {
        *bitDepth = seq.bitDepth;
        if (seq.colourDescription) *transfer = seq.transfer;
    }
    if (!haveHead) *why = said;
    return true;
}

bool IsHdrTransfer(uint32_t t) { return t == ipc::kTransferPq || t == ipc::kTransferHlg; }

// An HEVC video's light, colours and HDR10 metadata as Media Foundation reads them from its container.
mp4copy::Colour MfColour(IMFMediaType *t, UINT32 transfer) {
    mp4copy::Colour c;
    c.transfer = transfer == MFVideoTransFunc_HLG ? 18 : 16;
    c.fullRange = MFGetAttributeUINT32(t, MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235) == MFNominalRange_0_255;
    const UINT32 most = MFGetAttributeUINT32(t, MF_MT_MAX_MASTERING_LUMINANCE, 0);
    if (most > 0 && most <= 10000) {
        // mdcv's order, green, blue, red, in units of 0.00002; BT.2020's own primaries where the file gives none.
        MT_CUSTOM_VIDEO_PRIMARIES p{0.708f, 0.292f, 0.170f, 0.797f, 0.131f, 0.046f, 0.3127f, 0.3290f};
        UINT32 got = 0;
        MT_CUSTOM_VIDEO_PRIMARIES read{};
        if (SUCCEEDED(t->GetBlob(MF_MT_CUSTOM_VIDEO_PRIMARIES, (UINT8 *)&read, sizeof(read), &got)) && got == sizeof(read)) p = read;
        const auto units = [](float v) { return (uint16_t)std::clamp(std::lround(v * 50000.0f), 0l, 50000l); };
        c.display[0][0] = units(p.fGx), c.display[0][1] = units(p.fGy);
        c.display[1][0] = units(p.fBx), c.display[1][1] = units(p.fBy);
        c.display[2][0] = units(p.fRx), c.display[2][1] = units(p.fRy);
        c.white[0] = units(p.fWx), c.white[1] = units(p.fWy);
        c.maxLuminance = most * 10000;
        c.minLuminance = std::min<UINT32>(MFGetAttributeUINT32(t, MF_MT_MIN_MASTERING_LUMINANCE, 0), c.maxLuminance);
        c.mastering = true;
    }
    const UINT32 cll = MFGetAttributeUINT32(t, MF_MT_MAX_LUMINANCE_LEVEL, 0), fall = MFGetAttributeUINT32(t, MF_MT_MAX_FRAME_AVERAGE_LUMINANCE_LEVEL, 0);
    if (cll > 0 && cll <= 65535) {
        c.lightLevel = true;
        c.maxCll = (uint16_t)cll;
        c.maxFall = (uint16_t)std::min<UINT32>(fall, 65535);
    }
    return c;
}

// What Media Foundation says of a file video.exe would not read: HEVC with PQ or HLG is HDR, as is AV1 or VP9 with
// them (which video.exe then has to read, and says why it cannot).
Probed MfProbe(const std::wstring &path) {
    Probed p;
    MfScope mf;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> native;
    if (!mf.ok) {
        p.what = L"Media Foundation is missing or does not start";
        return p;
    }
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader)) || FAILED(reader->GetNativeMediaType(kVideo, 0, &native))) {
        p.what = L"Media Foundation reads no video in it";
        return p;
    }
    GUID subtype{};
    native->GetGUID(MF_MT_SUBTYPE, &subtype);
    const UINT32 transfer = MFGetAttributeUINT32(native.Get(), MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_Unknown);
    const bool hdr = transfer == MFVideoTransFunc_2084 || transfer == MFVideoTransFunc_HLG;
    const bool hevc = subtype == MFVideoFormat_HEVC || subtype == MFVideoFormat_HEVC_ES;
    const bool av1OrVp9 = subtype == MFVideoFormat_AV1 || subtype == MFVideoFormat_VP90;
    p.what = Format(L"Media Foundation reads %s, transfer function %u", hevc ? L"HEVC" : av1OrVp9 ? L"AV1 or VP9" : L"another codec", transfer);
    if (hdr && hevc) {
        p.kind = Kind::Hevc;
        p.known = MfColour(native.Get(), transfer);
    } else if (hdr && av1OrVp9) {
        p.kind = Kind::Hdr;
    }
    return p;
}

}  // namespace

Probed Probe(const transcode::Source &source) {
    Probed p;
    if (InPlace(source)) {
        p.what = L"read in place";
        return p;
    }
    HANDLE file = OpenRead(source.path);
    if (file == INVALID_HANDLE_VALUE) {
        p.what = L"cannot be opened";
        return p;
    }
    ipc::Stream stream;
    uint32_t transfer = ipc::kUnspecified, bitDepth = 0;
    std::wstring why;
    const bool demuxed = DemuxHead(file, &stream, &transfer, &bitDepth, &why);
    CloseHandle(file);
    if (demuxed) {
        const wchar_t *codec = stream.codec == ipc::kAv1 ? L"AV1" : L"VP9";
        p.what = Format(L"%s %ux%u, %u bits, transfer characteristics %u (video.exe read it)", codec, stream.width, stream.height, bitDepth, transfer);
        if (IsHdrTransfer(transfer)) p.kind = Kind::Hdr;
        return p;
    }
    // Neither AV1 nor VP9, or video.exe could not tell: Media Foundation's word on it, for HEVC above all.
    p = MfProbe(source.path);
    p.what += L"; video.exe: " + why;
    return p;
}

// --- HEVC to AV1, on the graphics card --------------------------------------------------------------------------

namespace {

struct Av1Encoder {
    std::wstring name;
    LUID adapter{};
    bool hasAdapter = false;
};

std::vector<Av1Encoder> Av1Encoders() {
    std::vector<Av1Encoder> found;
    MFT_REGISTER_TYPE_INFO out{MFMediaType_Video, MFVideoFormat_AV1};
    IMFActivate **list = nullptr;
    UINT32 count = 0;
    if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &out, &list, &count)))
        return found;
    for (UINT32 i = 0; i < count; ++i) {
        Av1Encoder e;
        wchar_t *name = nullptr;
        UINT32 length = 0;
        if (SUCCEEDED(list[i]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &length))) {
            e.name = name;
            CoTaskMemFree(name);
        }
        e.hasAdapter = SUCCEEDED(list[i]->GetBlob(MFT_ENUM_ADAPTER_LUID, (UINT8 *)&e.adapter, sizeof(e.adapter), nullptr));
        found.push_back(e);
        list[i]->Release();
    }
    CoTaskMemFree(list);
    return found;
}

enum class Converted { Ok, NoEncoder, NoDecoder, TooFast, Failed, Cancelled };

// Whether the encoder the sink writer chose for `stream` is a graphics card's.
bool HardwareChosen(IMFSinkWriter *writer, DWORD stream, std::wstring *name) {
    ComPtr<IMFSinkWriterEx> ex;
    if (FAILED(writer->QueryInterface(IID_PPV_ARGS(&ex)))) return false;
    for (DWORD i = 0;; ++i) {
        GUID category{};
        ComPtr<IMFTransform> transform;
        if (FAILED(ex->GetTransformForStream(stream, i, &category, &transform))) return false;
        if (category != MFT_CATEGORY_VIDEO_ENCODER) continue;
        ComPtr<IMFAttributes> attrs;
        wchar_t *url = nullptr;
        UINT32 length = 0;
        if (FAILED(transform->GetAttributes(&attrs)) || !attrs || FAILED(attrs->GetAllocatedString(MFT_ENUM_HARDWARE_URL_Attribute, &url, &length)))
            return false;
        *name = url;
        CoTaskMemFree(url);
        return true;
    }
}

// Sets the video's colours on a type: BT.2020, its light's transfer function, and the HDR10 metadata where known.
void Describe(IMFMediaType *t, const mp4copy::Colour &c, IMFMediaType *source) {
    t->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT2020);
    t->SetUINT32(MF_MT_TRANSFER_FUNCTION, c.transfer == 18 ? MFVideoTransFunc_HLG : MFVideoTransFunc_2084);
    t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT2020_10);
    t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, c.fullRange ? MFNominalRange_0_255 : MFNominalRange_16_235);
    for (const GUID &key : {MF_MT_MAX_MASTERING_LUMINANCE, MF_MT_MIN_MASTERING_LUMINANCE, MF_MT_MAX_LUMINANCE_LEVEL,
                            MF_MT_MAX_FRAME_AVERAGE_LUMINANCE_LEVEL, MF_MT_CUSTOM_VIDEO_PRIMARIES}) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(source->GetItem(key, &v))) t->SetItem(key, v);
        PropVariantClear(&v);
    }
}

// The picture of a decoded frame -- allocated `frameW` x `frameH`, the picture at `left`, `top`, `stride` bytes a row,
// P010 -- packed into `out`, `w` x `h`, its rows w * 2 bytes.
bool PackP010(const BYTE *base, DWORD length, LONG stride, UINT32 frameH, UINT32 left, UINT32 top, UINT32 w, UINT32 h, BYTE *out) {
    const size_t pitch = (size_t)std::abs(stride);
    if (pitch < (size_t)(left + w) * 2 || length < pitch * frameH + pitch * (frameH / 2)) return false;
    const BYTE *luma = base + pitch * top + left * 2, *chroma = base + pitch * frameH + pitch * (top / 2) + left * 2;
    for (UINT32 y = 0; y < h; ++y) memcpy(out + (size_t)y * w * 2, luma + y * pitch, (size_t)w * 2);
    for (UINT32 y = 0; y < h / 2; ++y) memcpy(out + (size_t)w * 2 * h + (size_t)y * w * 2, chroma + y * pitch, (size_t)w * 2);
    return true;
}

// The decoded frame's size, where its picture is in it, and its stride, from the reader's current type.
bool FrameLayout(IMFMediaType *type, UINT32 *frameW, UINT32 *frameH, UINT32 *left, UINT32 *top, UINT32 *w, UINT32 *h, LONG *stride) {
    if (FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, frameW, frameH)) || *frameW < 2 || *frameH < 2 || *frameW > 16384 || *frameH > 16384)
        return false;
    *left = *top = 0;
    *w = *frameW, *h = *frameH;
    MFVideoArea area{};
    if ((SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof(area), nullptr)) ||
         SUCCEEDED(type->GetBlob(MF_MT_GEOMETRIC_APERTURE, (UINT8 *)&area, sizeof(area), nullptr))) &&
        area.OffsetX.value >= 0 && area.OffsetY.value >= 0 && area.Area.cx > 0 && area.Area.cy > 0) {
        *left = std::min<UINT32>((UINT32)area.OffsetX.value, *frameW - 2);
        *top = std::min<UINT32>((UINT32)area.OffsetY.value, *frameH - 2);
        *w = std::min<UINT32>((UINT32)area.Area.cx, *frameW - *left);
        *h = std::min<UINT32>((UINT32)area.Area.cy, *frameH - *top);
    }
    // 4:2:0: the picture keeps to even columns and lines.
    *left &= ~1u, *top &= ~1u, *w &= ~1u, *h &= ~1u;
    UINT32 s = 0;
    *stride = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &s)) ? (LONG)(INT32)s : (LONG)(*frameW * 2);
    return *w >= 2 && *h >= 2;
}

Converted ConvertHevc(const std::wstring &source, const std::wstring &out, const mp4copy::Colour &colour, const std::atomic<bool> &cancel,
                      const std::function<void(double)> &progress, uint32_t *width, uint32_t *height, std::wstring *why) {
    const std::vector<Av1Encoder> encoders = Av1Encoders();
    if (encoders.empty()) return *why = L"Media Foundation offers no graphics card's AV1 encoder here", Converted::NoEncoder;

    ComPtr<IMFSourceReader> reader;
    HRESULT hr = MFCreateSourceReaderFromURL(source.c_str(), nullptr, &reader);
    if (FAILED(hr)) return *why = Format(L"the video cannot be opened (0x%08lX)", (unsigned long)hr), Converted::Failed;
    reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    reader->SetStreamSelection(kVideo, TRUE);
    ComPtr<IMFMediaType> native, p010, current;
    reader->GetNativeMediaType(kVideo, 0, &native);
    MFCreateMediaType(&p010);
    p010->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    p010->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_P010);
    hr = reader->SetCurrentMediaType(kVideo, nullptr, p010.Get());
    if (FAILED(hr) || !native) return *why = Format(L"Windows has no HEVC decoder for it (0x%08lX)", (unsigned long)hr), Converted::NoDecoder;
    UINT32 frameW = 0, frameH = 0, left = 0, top = 0, w = 0, h = 0, fpsNum = 0, fpsDen = 0;
    LONG stride = 0;
    if (FAILED(reader->GetCurrentMediaType(kVideo, &current)) || !FrameLayout(current.Get(), &frameW, &frameH, &left, &top, &w, &h, &stride))
        return *why = L"the decoded picture's size cannot be read", Converted::Failed;
    if (FAILED(MFGetAttributeRatio(current.Get(), MF_MT_FRAME_RATE, &fpsNum, &fpsDen)) || !fpsNum || !fpsDen) fpsNum = 30, fpsDen = 1;
    // Every picture is kept, and an hdr.mp4 may have only so many a second: said before the work, not after it.
    if (mp4copy::TooFast((double)fpsNum / fpsDen, mp4copy::kMostPicturesASecond))
        return *why = Format(L"the video has %.2f pictures a second", (double)fpsNum / fpsDen), Converted::TooFast;
    PROPVARIANT span;
    PropVariantInit(&span);
    double seconds = 0;
    if (SUCCEEDED(reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &span))) seconds = span.uhVal.QuadPart / 1e7;
    PropVariantClear(&span);

    // The decoder settles its output only with its first frame: 1080 lines, which most encoders pad to 1088, are said to
    // be 1088 until then. So the first frame is read here, and the encoder made for the size it has.
    struct Read {
        HRESULT hr = S_OK;
        DWORD flags = 0;
        LONGLONG at = 0;
        ComPtr<IMFSample> sample;
    } first;
    while (!first.sample && !(first.flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
        if (cancel.load()) return Converted::Cancelled;
        first.hr = reader->ReadSample(kVideo, 0, nullptr, &first.flags, &first.at, &first.sample);
        if (FAILED(first.hr) || (first.flags & MF_SOURCE_READERF_ERROR))
            return *why = Format(L"the HEVC video's first frame cannot be decoded (0x%08lX)", (unsigned long)first.hr), Converted::Failed;
        if (first.flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            current.Reset();
            const UINT32 saidW = w, saidH = h;
            if (FAILED(reader->GetCurrentMediaType(kVideo, &current)) || !FrameLayout(current.Get(), &frameW, &frameH, &left, &top, &w, &h, &stride))
                return *why = L"the decoded picture's size cannot be read", Converted::Failed;
            if (w != saidW || h != saidH) ALOG(L"import: the first frame is %ux%u, not %ux%u", w, h, saidW, saidH);
            first.flags &= ~(DWORD)MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED;
        }
    }
    *width = w;
    *height = h;

    // A device on the encoder's card, for the encoder.
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && encoders.front().hasAdapter)
        factory->EnumAdapterByLuid(encoders.front().adapter, IID_PPV_ARGS(&adapter));
    ComPtr<ID3D11Device> device;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    hr = D3D11CreateDevice(adapter.Get(), adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                           levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &device, nullptr, nullptr);
    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(hr) && SUCCEEDED(device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);
    UINT token = 0;
    ComPtr<IMFDXGIDeviceManager> manager;
    if (SUCCEEDED(hr)) hr = MFCreateDXGIDeviceManager(&token, &manager);
    if (SUCCEEDED(hr)) hr = manager->ResetDevice(device.Get(), token);
    if (FAILED(hr)) return *why = Format(L"no Direct3D device on the encoder's card (0x%08lX)", (unsigned long)hr), Converted::Failed;

    ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 3);
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    attrs->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, manager.Get());
    ComPtr<IMFSinkWriter> writer;
    DeleteFileW(out.c_str());
    hr = MFCreateSinkWriterFromURL(out.c_str(), nullptr, attrs.Get(), &writer);
    if (FAILED(hr)) return *why = Format(L"the AV1 file cannot be written (0x%08lX)", (unsigned long)hr), Converted::Failed;
    ComPtr<IMFMediaType> av1, input;
    MFCreateMediaType(&av1);
    av1->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    av1->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_AV1);
    av1->SetUINT32(MF_MT_VIDEO_PROFILE, eAVEncAV1VProfile_Main_420_10);
    av1->SetUINT32(MF_MT_AVG_BITRATE, transcode::Bitrate(w, h, (double)fpsNum / fpsDen));
    av1->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(av1.Get(), MF_MT_FRAME_SIZE, w, h);
    MFSetAttributeRatio(av1.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
    MFSetAttributeRatio(av1.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    Describe(av1.Get(), colour, native.Get());
    DWORD stream = 0;
    hr = writer->AddStream(av1.Get(), &stream);
    if (FAILED(hr)) return *why = Format(L"the AV1 stream cannot be added (0x%08lX)", (unsigned long)hr), Converted::NoEncoder;
    MFCreateMediaType(&input);
    input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_P010);
    input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    input->SetUINT32(MF_MT_DEFAULT_STRIDE, w * 2);
    MFSetAttributeSize(input.Get(), MF_MT_FRAME_SIZE, w, h);
    MFSetAttributeRatio(input.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
    MFSetAttributeRatio(input.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    Describe(input.Get(), colour, native.Get());
    // A key frame every second, as the SDR import writes them: the loop starts again on the first.
    ComPtr<IMFAttributes> settings;
    MFCreateAttributes(&settings, 1);
    settings->SetUINT32(CODECAPI_AVEncMPVGOPSize, transcode::KeyFrameInterval(fpsNum, fpsDen));
    hr = writer->SetInputMediaType(stream, input.Get(), settings.Get());
    if (FAILED(hr)) hr = writer->SetInputMediaType(stream, input.Get(), nullptr);
    if (FAILED(hr)) return *why = Format(L"the AV1 encoder takes no 10-bit frames of this size (0x%08lX)", (unsigned long)hr), Converted::NoEncoder;
    std::wstring chosen;
    if (!HardwareChosen(writer.Get(), stream, &chosen)) return *why = L"Media Foundation chose an encoder that is no graphics card's", Converted::NoEncoder;
    ALOG(L"import: converting HEVC to AV1 on %s (%s), %ux%u at %u/%u", encoders.front().name.c_str(), chosen.c_str(), w, h, fpsNum, fpsDen);
    if (FAILED(hr = writer->BeginWriting())) return *why = Format(L"the AV1 encoder does not start (0x%08lX)", (unsigned long)hr), Converted::Failed;

    const DWORD frameBytes = w * h * 3;  // 16-bit luma, and chroma at half the height
    size_t frames = 0;
    LONGLONG step = (LONGLONG)std::llround(1e7 * fpsDen / fpsNum);
    for (bool haveFirst = true;; haveFirst = false) {
        if (cancel.load()) {
            writer.Reset();
            DeleteFileW(out.c_str());
            return Converted::Cancelled;
        }
        DWORD flags = 0;
        LONGLONG at = 0;
        ComPtr<IMFSample> sample;
        if (haveFirst) {
            hr = first.hr;
            flags = first.flags;
            at = first.at;
            sample = std::move(first.sample);
        } else {
            hr = reader->ReadSample(kVideo, 0, nullptr, &flags, &at, &sample);
        }
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) {
            *why = Format(L"the HEVC video stops decoding after %zu frames (0x%08lX)", frames, (unsigned long)hr);
            break;
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            current.Reset();
            UINT32 nw = 0, nh = 0;
            if (FAILED(reader->GetCurrentMediaType(kVideo, &current)) || !FrameLayout(current.Get(), &frameW, &frameH, &left, &top, &nw, &nh, &stride) ||
                nw != w || nh != h) {
                *why = L"the picture changes its size part way";
                break;
            }
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (FAILED(hr = writer->Finalize())) {
                *why = Format(L"the AV1 file cannot be finished (0x%08lX)", (unsigned long)hr);
                break;
            }
            writer.Reset();
            ALOG(L"import: %zu frames converted to AV1", frames);
            return frames ? Converted::Ok : (*why = L"no frames", Converted::Failed);
        }
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> in, packed;
        ComPtr<IMFSample> made;
        BYTE *base = nullptr, *to = nullptr;
        DWORD length = 0;
        bool ok = SUCCEEDED(sample->ConvertToContiguousBuffer(&in)) && SUCCEEDED(in->Lock(&base, nullptr, &length));
        if (ok) {
            ok = SUCCEEDED(MFCreateMemoryBuffer(frameBytes, &packed)) && SUCCEEDED(packed->Lock(&to, nullptr, nullptr));
            if (ok) {
                ok = PackP010(base, length, stride, frameH, left, top, w, h, to);
                packed->Unlock();
            }
            in->Unlock();
        }
        LONGLONG duration = 0;
        if (FAILED(sample->GetSampleDuration(&duration)) || duration <= 0) duration = step;
        ok = ok && SUCCEEDED(packed->SetCurrentLength(frameBytes)) && SUCCEEDED(MFCreateSample(&made)) && SUCCEEDED(made->AddBuffer(packed.Get())) &&
             SUCCEEDED(made->SetSampleTime(at)) && SUCCEEDED(made->SetSampleDuration(duration));
        if (!ok || FAILED(hr = writer->WriteSample(stream, made.Get()))) {
            *why = Format(L"frame %zu cannot be encoded (0x%08lX)", frames, (unsigned long)hr);
            break;
        }
        ++frames;
        if (progress && seconds > 0) progress(std::clamp(at / 1e7 / seconds, 0.0, 1.0));
    }
    writer.Reset();
    DeleteFileW(out.c_str());
    return Converted::Failed;
}

// --- The first frame on the graphics card ------------------------------------------------------------------------

enum class Card { Decodes, Cannot };

std::atomic<bool> g_cardUnable{false};

// The first frame of `hdrMp4`, decoded by video.exe on the card the lock screen draws on (gpu.h, as the settings
// app's previews find it) and seen as an SDR display shows it. Cannot, with `why`, when video.exe cannot decode it
// there -- the lock screen then cannot either.
Card FirstFrameOnCard(const std::wstring &hdrMp4, const SdrPicture &picture, int width, int height, std::vector<uint8_t> *bgra, std::wstring *why) {
    if (g_cardUnable.load()) return *why = L"taken to be unable, for a test", Card::Cannot;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(gpu::DeviceForThisPerson(false, &device, &context))) return *why = L"no graphics card here", Card::Cannot;
    HANDLE f = OpenRead(hdrMp4);
    if (f == INVALID_HANDLE_VALUE) return *why = L"hdr.mp4 cannot be read", Card::Cannot;
    video::Host host;
    video::Options o;
    o.file = f;
    o.memory = video::MemoryFor((uint32_t)width, (uint32_t)height);
    bool ok = host.Start(device.Get(), o, why);
    const ULONGLONG until = GetTickCount64() + kCardWaitMs;
    while (ok) {
        const video::Host::Step s = host.Open(why);
        if (s == video::Host::Step::Opened) break;
        if (s == video::Host::Step::Failed || GetTickCount64() > until) ok = false;
        else Sleep(5);
    }
    ID3D11Texture2D *frame = nullptr;
    if (ok && !host.Acquire((DWORD)kCardWaitMs, &frame, nullptr)) ok = false;
    if (!ok) {
        const DWORD code = host.ExitCode();
        // What its exit code means, unless what it said already begins with that.
        const std::wstring meaning = code != STILL_ACTIVE ? video::ExitMeaning(code) : std::wstring();
        if (!meaning.empty() && why->rfind(meaning, 0) != 0) *why = meaning + (why->empty() ? std::wstring() : L": " + *why);
        else if (why->empty()) *why = L"video.exe handed over no frame in time";
        host.Stop();
        CloseHandle(f);
        return Card::Cannot;
    }
    const ipc::Stream &s = host.Stream();
    D3D11_TEXTURE2D_DESC d{};
    frame->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    D3D11_MAPPED_SUBRESOURCE m{};
    bool read = SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging));
    if (read) context->CopyResource(staging.Get(), frame);
    frame->Release();
    host.Release();
    read = read && (int)s.width == width && (int)s.height == height && SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m));
    if (read) {
        const auto *p = static_cast<const uint8_t *>(m.pData);
        bgra->resize((size_t)width * height * 4);
        picture.Bgra(p, p + (size_t)m.RowPitch * d.Height, m.RowPitch, width, height, bgra->data());
        context->Unmap(staging.Get(), 0);
    } else {
        bgra->clear();
        ALOG(L"import: video.exe decoded the first frame, but it could not be read back");
    }
    host.Stop();
    CloseHandle(f);
    return Card::Decodes;
}

// --- The SDR copy, decoded by Media Foundation ------------------------------------------------------------------

// The frames of a video Media Foundation decodes here, as P010 in memory.
class MfFrames {
public:
    bool Open(const std::wstring &path, std::wstring *why) {
        Close();
        reader_.Reset();
        HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader_);
        ComPtr<IMFMediaType> p010, current;
        if (SUCCEEDED(hr)) {
            reader_->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
            reader_->SetStreamSelection(kVideo, TRUE);
            MFCreateMediaType(&p010);
            p010->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            p010->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_P010);
            hr = reader_->SetCurrentMediaType(kVideo, nullptr, p010.Get());
        }
        if (SUCCEEDED(hr)) hr = reader_->GetCurrentMediaType(kVideo, &current);
        if (FAILED(hr)) return *why = Format(L"Media Foundation decodes no 10-bit frames of it here (0x%08lX)", (unsigned long)hr), false;
        if (!FrameLayout(current.Get(), &frameW_, &frameH_, &left_, &top_, &width, &height, &stride_)) return *why = L"its frames' size cannot be read", false;
        return true;
    }
    // The next frame's picture, `luma` and `chroma` `pitch` bytes a row, until the next call. False at the end
    // (`ended`) or when it cannot be decoded.
    bool Next(const uint8_t **luma, const uint8_t **chroma, size_t *pitch, bool *ended, std::wstring *why) {
        Close();
        *ended = false;
        for (;;) {
            DWORD flags = 0;
            LONGLONG at = 0;
            ComPtr<IMFSample> sample;
            const HRESULT hr = reader_->ReadSample(kVideo, 0, nullptr, &flags, &at, &sample);
            if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) return *why = Format(L"decoding stopped (0x%08lX)", (unsigned long)hr), false;
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                ComPtr<IMFMediaType> current;
                UINT32 w = 0, h = 0;
                if (FAILED(reader_->GetCurrentMediaType(kVideo, &current)) || !FrameLayout(current.Get(), &frameW_, &frameH_, &left_, &top_, &w, &h, &stride_) ||
                    w != width || h != height)
                    return *why = L"the picture changes its size part way", false;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) return *ended = true, false;
            if (!sample) continue;
            BYTE *base = nullptr;
            DWORD length = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer_)) || FAILED(buffer_->Lock(&base, nullptr, &length)))
                return *why = L"a frame cannot be read", false;
            locked_ = true;
            const size_t p = (size_t)std::abs(stride_);
            if (p < (size_t)(left_ + width) * 2 || length < p * frameH_ + p * (frameH_ / 2)) return *why = L"a frame is smaller than its type says", false;
            *luma = base + p * top_ + left_ * 2;
            *chroma = base + p * frameH_ + p * (top_ / 2) + left_ * 2;
            *pitch = p;
            return true;
        }
    }
    ~MfFrames() { Close(); }
    UINT32 width = 0, height = 0;

private:
    void Close() {
        if (locked_) buffer_->Unlock();
        locked_ = false;
        buffer_.Reset();
    }
    ComPtr<IMFSourceReader> reader_;
    ComPtr<IMFMediaBuffer> buffer_;
    bool locked_ = false;
    UINT32 frameW_ = 0, frameH_ = 0, left_ = 0, top_ = 0;
    LONG stride_ = 0;
};

// The first frame as an SDR display shows it, decoded by Media Foundation.
bool FirstFrameByMf(const std::wstring &hdrMp4, const SdrPicture &picture, int width, int height, std::vector<uint8_t> *bgra, std::wstring *why) {
    MfFrames frames;
    const uint8_t *luma = nullptr, *chroma = nullptr;
    size_t pitch = 0;
    bool ended = false;
    if (!frames.Open(hdrMp4, why) || !frames.Next(&luma, &chroma, &pitch, &ended, why)) return false;
    if ((int)frames.width != width || (int)frames.height != height) return *why = L"Media Foundation decodes it at another size", false;
    bgra->resize((size_t)width * height * 4);
    picture.Bgra(luma, chroma, pitch, width, height, bgra->data());
    return true;
}

// fallback.mp4: the whole of `hdrMp4` decoded by Media Foundation, as an SDR display shows it, encoded as the
// importer encodes a drawing. `bgra` receives the first frame as still.bmp holds it, when it is empty.
bool MakeFallback(const std::wstring &hdrMp4, const std::wstring &fallback, const SdrPicture &picture, const hdrstage::Result &hdr,
                  std::vector<uint8_t> *bgra, const std::atomic<bool> &cancel, const std::function<void(double)> &progress, transcode::Path path,
                  std::wstring *why) {
    MfFrames frames;
    if (!frames.Open(hdrMp4, why)) return false;
    const int width = (int)frames.width, height = (int)frames.height;
    if (width != hdr.facts.width || height != hdr.facts.height) return *why = L"Media Foundation decodes it at another size", false;
    transcode::Drawing d;
    // No larger than the lock screen plays an SDR video, its shape kept.
    const double fit = std::min(1.0, (double)kMaxSdrSide / std::max(width, height));
    d.width = std::max<UINT32>(2, (UINT32)(width * fit) & ~1u);
    d.height = std::max<UINT32>(2, (UINT32)(height * fit) & ~1u);
    d.fpsNum = hdr.info.frameRateNum ? hdr.info.frameRateNum : 30;
    d.fpsDen = hdr.info.frameRateNum ? std::max(hdr.info.frameRateDen, 1u) : 1;
    // One of a size that may have fewer pictures a second than the HDR video has (4K at 120) takes every other one.
    const UINT32 every = mp4copy::TooFast((double)d.fpsNum / d.fpsDen, mp4copy::MostPicturesASecond(mp4copy::Codec::H264, (int)d.width, (int)d.height)) ? 2 : 1;
    d.fpsDen *= every;
    d.frames = (UINT32)((hdr.facts.pictures + every - 1) / every);
    std::vector<uint8_t> last;
    bool started = false, ended = false;
    std::wstring problem;
    d.draw = [&](UINT32 index, uint8_t *nv12) {
        const size_t bytes = (size_t)d.width * d.height * 3 / 2;
        // From the start again, when the graphics card's encoder gave up and the processor's takes over.
        if (index == 0 && started) {
            ended = false;
            if (!frames.Open(hdrMp4, &problem)) return false;
            // The frames are read at the size the first opening gave, so the second must give the same.
            if ((int)frames.width != width || (int)frames.height != height) return problem = L"it is decoded at another size the second time", false;
        }
        started = true;
        const uint8_t *luma = nullptr, *chroma = nullptr;
        size_t pitch = 0;
        for (UINT32 skip = index ? every - 1 : 0; skip && !ended; --skip)
            if (!frames.Next(&luma, &chroma, &pitch, &ended, &problem) && !ended) return false;
        if (!ended && frames.Next(&luma, &chroma, &pitch, &ended, &problem)) {
            picture.Nv12(luma, chroma, pitch, width, height, nv12, (int)d.width, (int)d.height);
            last.assign(nv12, nv12 + bytes);
            if (index == 0 && bgra->empty()) {
                bgra->resize((size_t)width * height * 4);
                picture.Bgra(luma, chroma, pitch, width, height, bgra->data());
            }
            return true;
        }
        // A frame or two short of what the container counted: the last one held.
        if (!ended || last.empty()) return false;
        memcpy(nv12, last.data(), bytes);
        return true;
    };
    const transcode::Drawn drawn = transcode::EncodeDrawing(d, fallback, cancel, progress, path);
    if (!drawn.ok) *why = !problem.empty() ? problem : drawn.error;
    else ALOG(L"import: fallback.mp4 made on the %s, %ux%u", drawn.hardware ? L"graphics card" : L"processor", d.width, d.height);
    return drawn.ok;
}

std::wstring ExtensionName(HdrCodec codec) {
    return i18n::Tr(codec == HdrCodec::Vp9 ? "transcode.hdr.extension.vp9" : "transcode.hdr.extension.av1");
}

// What the person is told of a video that cannot be laid out as an hdr.mp4: what to change about it, where that is
// known. Such a video is not converted to SDR instead: that would decode and encode all of it, which takes long.
std::wstring RefusedError(const hdrstage::Result &hdr, const std::wstring &why) {
    switch (hdr.refusal) {
    case hdrstage::Refusal::Format: return i18n::Tr("transcode.hdr.error.format");
    case hdrstage::Refusal::Colours: return i18n::Tr("transcode.hdr.error.color");
    case hdrstage::Refusal::Size:
        return i18n::Tr("transcode.hdr.error.size", {{L"width", std::to_wstring(hdr.width)}, {L"height", std::to_wstring(hdr.height)}});
    case hdrstage::Refusal::Rate: return i18n::Tr("transcode.hdr.error.rate");
    case hdrstage::Refusal::Times: return i18n::Tr("transcode.hdr.error.times");
    case hdrstage::Refusal::Other: break;
    }
    return Detailed(i18n::Tr("transcode.hdr.error.read"), why);
}

// The HDR video `source` (as Probe found it) staged in `outputDir`.
transcode::Result Stage(const transcode::Source &source, const Probed &probed, const std::wstring &outputDir, const std::wstring &displayName,
                        const std::atomic<bool> &cancel, const std::function<void(double)> &progress, transcode::Path path, bool forHere) {
    const auto at = [&](double from, double to) {
        return [&progress, from, to](double f) {
            if (progress) progress(from + (to - from) * std::clamp(f, 0.0, 1.0));
        };
    };
    const ULONGLONG started = GetTickCount64();
    MfScope mf;
    if (!mf.ok) return Failed(i18n::Tr("transcode.error.mf_start"));
    if (!paths::CreateDirectories(outputDir)) return Failed(i18n::Tr("error.temp_dir"));
    const std::wstring hdrMp4 = outputDir + L"\\hdr.mp4", stillBmp = outputDir + L"\\still.bmp", fallback = outputDir + L"\\fallback.mp4";
    const std::wstring sourceName = !source.name.empty() ? source.name : FileName(source.path);
    std::wstring why;

    // The picture: an AV1 or VP9 video's packets as they are; an HEVC video's made AV1 on the graphics card first.
    std::wstring remuxFrom = source.path;
    hdrstage::Options remuxing;
    double done = 0.0;
    if (probed.kind == Kind::Hevc) {
        remuxFrom = outputDir + L"\\" + kHevcAv1;
        uint32_t width = 0, height = 0;
        const Converted c = ConvertHevc(source.path, remuxFrom, probed.known, cancel, at(0.0, 0.5), &width, &height, &why);
        if (c != Converted::Ok) {
            ALOG(L"import: %s: HEVC to AV1: %s", source.path.c_str(), why.c_str());
            DeleteFileW(remuxFrom.c_str());
            if (c == Converted::Cancelled) return Failed(i18n::Tr("error.cancelled"));
            return Failed(c == Converted::NoEncoder   ? i18n::Tr("transcode.hdr.error.hevc_encoder")
                          : c == Converted::NoDecoder ? i18n::Tr("transcode.hdr.error.hevc_decoder")
                          : c == Converted::TooFast   ? i18n::Tr("transcode.hdr.error.rate")
                                                      : Detailed(i18n::Tr("transcode.hdr.error.convert"), why));
        }
        remuxing.known = &probed.known;
        // Graphics cards' encoders declare a padded size (1088 lines for 1080) while every frame says the true one.
        remuxing.frameWidth = width;
        remuxing.frameHeight = height;
        done = 0.5;
    }
    remuxing.cancel = &cancel;
    remuxing.progress = at(done, done + 0.1);
    hdrstage::Result hdr;
    HANDLE file = OpenRead(remuxFrom);
    const bool remuxed = file != INVALID_HANDLE_VALUE && hdrstage::Remux(file, sourceName, hdrMp4, &hdr, &why, remuxing);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (remuxFrom != source.path) DeleteFileW(remuxFrom.c_str());
    if (!remuxed) {
        ALOG(L"import: %s: %s", source.path.c_str(), why.c_str());
        return Failed(cancel.load() ? i18n::Tr("error.cancelled") : RefusedError(hdr, why));
    }
    done += 0.1;
    const mp4copy::Colour &colour = hdr.facts.colour;
    ALOG(L"import: hdr.mp4 is %s %dx%d, %zu pictures, %.3f s, %s, %s range, brightest %.0f nits", hdr.facts.codec == mp4copy::Codec::Av1 ? L"AV1" : L"VP9",
         hdr.facts.width, hdr.facts.height, hdr.facts.pictures, hdr.facts.seconds, colour.transfer == 18 ? L"HLG" : L"PQ",
         colour.fullRange ? L"full" : L"limited", SourcePeak(colour));

    // The sound, as any video's.
    std::wstring soundError;
    const bool sound = transcode::WriteSound(source, outputDir + L"\\audio.wav", cancel, &soundError);
    if (cancel.load()) return Failed(i18n::Tr("error.cancelled"));
    if (!soundError.empty()) return Failed(soundError);
    hdr.info.hasAudio = sound;

    // The first frame, on the card the lock screen draws on: whether it can play the video at all.
    const SdrPicture picture(HdrVideoOf(hdr.info), colour.fullRange, SourcePeak(colour));
    std::vector<uint8_t> still;
    std::wstring cardWhy;
    const Card card = forHere ? FirstFrameOnCard(hdrMp4, picture, hdr.facts.width, hdr.facts.height, &still, &cardWhy) : Card{};
    if (progress) progress(done + 0.02);
    transcode::Result r;
    if (!forHere) {
        ALOG(L"import: only tried, so nothing is made for this machine");
    } else if (card == Card::Decodes) {
        ALOG(L"import: this machine's graphics card decodes it, so no SDR copy is made");
        if (still.empty() && !FirstFrameByMf(hdrMp4, picture, hdr.facts.width, hdr.facts.height, &still, &why))
            ALOG(L"import: no still.bmp: %s", why.c_str());
    } else {
        // An SDR copy, which the lock screen plays where video.exe cannot.
        ALOG(L"import: video.exe cannot play it here (%s); making an SDR copy", cardWhy.c_str());
        if (!MakeFallback(hdrMp4, fallback, picture, hdr, &still, cancel, at(done + 0.02, 0.98), path, &why)) {
            DeleteFileW(fallback.c_str());
            DeleteFileW((fallback + L".encoded.mp4").c_str());
            if (cancel.load()) return Failed(i18n::Tr("error.cancelled"));
            ALOG(L"import: no fallback.mp4: %s", why.c_str());
            if (still.empty() && !FirstFrameByMf(hdrMp4, picture, hdr.facts.width, hdr.facts.height, &still, &why))
                ALOG(L"import: no still.bmp either: %s", why.c_str());
            r.warning = still.empty() ? i18n::Tr("transcode.hdr.warning.no_decoder", {{L"extension", ExtensionName(hdr.info.codec)}})
                                      : i18n::Tr("transcode.hdr.warning.no_copy");
        }
    }
    if (!still.empty()) {
        const std::vector<uint8_t> bmp = bitmap::Build(hdr.facts.width, hdr.facts.height, still.data(), still.size());
        if (bmp.empty() || !WriteAll(stillBmp, bmp.data(), bmp.size())) ALOG(L"import: still.bmp cannot be written");
    }

    hdr.info.name = displayName;
    hdr.info.sourceName = sourceName;
    const std::string ini = ToUtf8(SerializeWallpaperInfo(hdr.info));
    if (!WriteAll(outputDir + L"\\wallpaper.ini", ini.data(), ini.size())) return Failed(i18n::Tr("transcode.error.info"));
    if (progress) progress(1.0);
    ALOG(L"import: HDR video staged in %.1f s%s%s%s", (GetTickCount64() - started) / 1000.0, sound ? L", with sound" : L"",
         GetFileAttributesW(fallback.c_str()) != INVALID_FILE_ATTRIBUTES ? L", with an SDR copy" : L"", still.empty() ? L", no still" : L"");
    r.ok = true;
    r.info = hdr.info;
    return r;
}

}  // namespace

bool HasAv1Encoder() {
    MfScope mf;
    return mf.ok && !Av1Encoders().empty();
}

void TakeTheCardForUnableToDecode(bool unable) { g_cardUnable = unable; }

transcode::Result Import(const transcode::Source &source, const std::wstring &outputDir, const std::wstring &displayName,
                         const std::atomic<bool> &cancel, const std::function<void(double)> &progress, transcode::Path path, bool forHere) {
    // Without Media Foundation no video comes in, HDR or not: Run says so, and nothing here calls into it first.
    if (!transcode::MediaFoundationPresent()) {
        transcode::Options o;
        o.path = path;
        return transcode::Run(source, outputDir, displayName, cancel, progress, o);
    }
    const Probed p = Probe(source);
    ALOG(L"import: %s: %s -- %s", InPlace(source) ? (source.path + L" (" + source.name + L")").c_str() : source.path.c_str(), p.what.c_str(),
         p.kind == Kind::Sdr ? L"converted as SDR" : p.kind == Kind::Hevc ? L"HDR, HEVC" : L"HDR");
    if (p.kind == Kind::Sdr) {
        transcode::Options o;
        o.path = path;
        return transcode::Run(source, outputDir, displayName, cancel, progress, o);
    }
    return Stage(source, p, outputDir, displayName, cancel, progress, path, forHere);
}

}  // namespace hdrimport
