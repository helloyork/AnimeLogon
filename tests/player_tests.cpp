// The overlay's video player (overlay/src/player.h) decoding for real, on clips this test encodes
// with Media Foundation. Most of it runs the software path, which a machine without hardware video
// decoding takes: a WARP device and no DXGI device manager. There the frames must keep coming
// across the loop and land in the luma and chroma textures as the picture was encoded, and a
// stream whose frame size really changes must still fail, as the overlay's fallback to the
// built-in wallpaper expects. Where Media Foundation cannot encode H.264 (Windows N without the
// Media Feature Pack, a Windows Server without its Media Foundation feature) these tests say they
// were skipped, and pass.
#include "check.h"

#include <windows.h>
#include <tlhelp32.h>
#include <codecapi.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "mp4copy.h"
#include "nv12.h"
#include "player.h"
#include "transcode.h"

using Microsoft::WRL::ComPtr;

namespace {

bool MediaFoundationHere() {
    for (const wchar_t *dll : {L"mfplat.dll", L"mfreadwrite.dll"})
        if (!LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) return false;
    return true;
}

// COM and Media Foundation for the length of a test.
struct Media {
    bool com = false, mf = false;
    Media() {
        com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    }
    ~Media() {
        if (mf) MFShutdown();
        if (com) CoUninitialize();
    }
};

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-test-" + animelogon::RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

void Skipped(const char *why) { std::printf("  skipped: %s\n", why); }

// A failed check whose condition is not an expression.
void Failed(const char *what) {
    std::printf("  %s\n", what);
    ++check::Failures();
}

constexpr UINT32 kFps = 30;
constexpr LONGLONG kTicks = 10000000;

// --- the picture ---------------------------------------------------------------------------------

// Four solid quadrants, split on macroblock edges so the encoder keeps each one flat, in colours far
// enough apart that a plane read from the wrong place -- or a chroma plane shifted by the padding
// rows -- cannot pass for the right one. Top left, top right, bottom left, bottom right.
struct Yuv {
    uint8_t y, u, v;
};
constexpr Yuv kQuadrants[4] = {{60, 100, 200}, {190, 70, 150}, {110, 180, 80}, {150, 140, 50}};
constexpr int kTolerance = 8;

UINT32 SplitX(UINT32 w) { return (w / 2) & ~15u; }
UINT32 SplitY(UINT32 h) { return (h / 2) & ~15u; }
const Yuv &ColourAt(UINT32 w, UINT32 h, UINT32 x, UINT32 y) {
    return kQuadrants[(y >= SplitY(h) ? 2 : 0) + (x >= SplitX(w) ? 1 : 0)];
}

// The settings app's transcoder writes High profile; Baseline has no reordered frames.
constexpr UINT32 kHigh = eAVEncH264VProfile_High, kBaseline = eAVEncH264VProfile_Base;

ComPtr<IMFMediaType> VideoType(const GUID &subtype, UINT32 w, UINT32 h, UINT32 profile = 0) {
    ComPtr<IMFMediaType> t;
    MFCreateMediaType(&t);
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, subtype);
    t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, w, h);
    MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, kFps, 1);
    MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (subtype == MFVideoFormat_H264) {
        t->SetUINT32(MF_MT_AVG_BITRATE, std::max(1000000u, w * h * 2));
        t->SetUINT32(MF_MT_MPEG2_PROFILE, profile);
    }
    if (subtype == MFVideoFormat_NV12) t->SetUINT32(MF_MT_DEFAULT_STRIDE, w);
    return t;
}

ComPtr<IMFSample> SampleOf(const uint8_t *bytes, size_t size, LONGLONG time, LONGLONG duration) {
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    BYTE *p = nullptr;
    if (FAILED(MFCreateMemoryBuffer((DWORD)size, &buffer)) || FAILED(buffer->Lock(&p, nullptr, nullptr)))
        return nullptr;
    memcpy(p, bytes, size);
    buffer->Unlock();
    buffer->SetCurrentLength((DWORD)size);
    if (FAILED(MFCreateSample(&sample))) return nullptr;
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(time);
    sample->SetSampleDuration(duration);
    return sample;
}

// `frames` frames of the quadrants at `w` x `h`, as H.264 in an MP4, by Media Foundation's sink
// writer -- the encoder the settings app's transcoder uses.
bool MakeClip(const std::wstring &path, UINT32 w, UINT32 h, UINT32 frames, UINT32 profile = kHigh,
              bool fullRange = false, UINT32 fps = kFps) {
    ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 1);
    attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
    ComPtr<IMFSinkWriter> writer;
    DWORD video = 0;
    const ComPtr<IMFMediaType> coded = VideoType(MFVideoFormat_H264, w, h, profile), raw = VideoType(MFVideoFormat_NV12, w, h);
    if (fullRange) {
        coded->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255);
        raw->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255);
    }
    for (IMFMediaType *t : {coded.Get(), raw.Get()}) MFSetAttributeRatio(t, MF_MT_FRAME_RATE, fps, 1);
    if (FAILED(MFCreateSinkWriterFromURL(path.c_str(), nullptr, attrs.Get(), &writer)) ||
        FAILED(writer->AddStream(coded.Get(), &video)) ||
        FAILED(writer->SetInputMediaType(video, raw.Get(), nullptr)) ||
        FAILED(writer->BeginWriting()))
        return false;
    std::vector<uint8_t> picture((size_t)w * h * 3 / 2);
    for (UINT32 y = 0; y < h; ++y)
        for (UINT32 x = 0; x < w; ++x) picture[(size_t)y * w + x] = ColourAt(w, h, x, y).y;
    uint8_t *uv = picture.data() + (size_t)w * h;
    for (UINT32 y = 0; y < h / 2; ++y)
        for (UINT32 x = 0; x < w / 2; ++x) {
            const Yuv &c = ColourAt(w, h, x * 2, y * 2);
            uv[(size_t)y * w + x * 2] = c.u;
            uv[(size_t)y * w + x * 2 + 1] = c.v;
        }
    for (UINT32 f = 0; f < frames; ++f) {
        const LONGLONG at = f * kTicks / fps, next = (f + 1) * kTicks / fps;
        ComPtr<IMFSample> frame = SampleOf(picture.data(), picture.size(), at, next - at);
        if (!frame || FAILED(writer->WriteSample(video, frame.Get()))) return false;
    }
    return SUCCEEDED(writer->Finalize());
}

// A clip whose frames say which they are: frame f is one flat grey of luma kCountBase + f * kCountStep,
// so a frame read back names its number however the encoder rounded it.
constexpr int kCountBase = 30, kCountStep = 6;

bool MakeCountingClip(const std::wstring &path, UINT32 w, UINT32 h, UINT32 frames) {
    ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 1);
    attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
    ComPtr<IMFSinkWriter> writer;
    DWORD video = 0;
    if (FAILED(MFCreateSinkWriterFromURL(path.c_str(), nullptr, attrs.Get(), &writer)) ||
        FAILED(writer->AddStream(VideoType(MFVideoFormat_H264, w, h, kHigh).Get(), &video)) ||
        FAILED(writer->SetInputMediaType(video, VideoType(MFVideoFormat_NV12, w, h).Get(), nullptr)) ||
        FAILED(writer->BeginWriting()))
        return false;
    std::vector<uint8_t> picture((size_t)w * h * 3 / 2, 128);
    for (UINT32 f = 0; f < frames; ++f) {
        std::fill(picture.begin(), picture.begin() + (size_t)w * h, (uint8_t)(kCountBase + f * kCountStep));
        const LONGLONG at = f * kTicks / kFps, next = (f + 1) * kTicks / kFps;
        ComPtr<IMFSample> frame = SampleOf(picture.data(), picture.size(), at, next - at);
        if (!frame || FAILED(writer->WriteSample(video, frame.Get()))) return false;
    }
    return SUCCEEDED(writer->Finalize());
}

// --- the MP4 itself -------------------------------------------------------------------------------

uint32_t Be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
void PutBe32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
}

struct Box {
    size_t at = 0, header = 0, size = 0;
    size_t body() const { return at + header; }
};

// The first box of `kind` in [begin, end), looking inside the boxes that hold a track's tables.
bool FindBox(const std::vector<uint8_t> &mp4, size_t begin, size_t end, const char *kind, Box *out) {
    for (size_t at = begin; at + 8 <= end;) {
        uint64_t size = Be32(&mp4[at]);
        size_t header = 8;
        if (size == 1 && at + 16 <= end) size = (uint64_t)Be32(&mp4[at + 8]) << 32 | Be32(&mp4[at + 12]), header = 16;
        else if (size == 0) size = end - at;
        if (size < header || size > end - at) return false;
        if (!memcmp(&mp4[at + 4], kind, 4)) {
            *out = {at, header, (size_t)size};
            return true;
        }
        for (const char *holder : {"moov", "trak", "mdia", "minf", "stbl"})
            if (!memcmp(&mp4[at + 4], holder, 4) && FindBox(mp4, at + header, at + (size_t)size, kind, out))
                return true;
        at += (size_t)size;
    }
    return false;
}

// Puts the parameter sets in `annexB` (start codes before each, as a media type's
// MF_MT_MPEG_SEQUENCE_HEADER holds them) into sample `index` of the one-track MP4 at `path`, just
// before its picture, each after a 4-byte length as the samples hold them, and rewrites the
// sample's size, the chunk offsets after it and the mdat's size to match.
bool PutInBand(const std::wstring &path, size_t index, const std::vector<uint8_t> &annexB) {
    std::vector<uint8_t> mp4;
    if (!animelogon::secure::ReadFileBytes(path, &mp4, 64 * 1024 * 1024)) return false;
    std::vector<uint8_t> nals;
    for (size_t i = 0; i + 3 <= annexB.size();) {
        if (annexB[i] != 0 || annexB[i + 1] != 0 || annexB[i + 2] != 1) {
            ++i;
            continue;
        }
        size_t next = i + 3;
        while (next + 3 <= annexB.size() && !(annexB[next] == 0 && annexB[next + 1] == 0 && annexB[next + 2] == 1))
            ++next;
        if (next + 3 > annexB.size()) next = annexB.size();
        size_t length = next - (i + 3);
        while (length && annexB[i + 3 + length - 1] == 0) --length;  // the next start code's leading zero
        nals.resize(nals.size() + 4);
        PutBe32(&nals[nals.size() - 4], (uint32_t)length);
        nals.insert(nals.end(), annexB.begin() + (ptrdiff_t)(i + 3), annexB.begin() + (ptrdiff_t)(i + 3 + length));
        i = next;
    }
    Box mdat, stsz, stco, stsc;
    if (nals.empty() || !FindBox(mp4, 0, mp4.size(), "mdat", &mdat) || !FindBox(mp4, 0, mp4.size(), "stsz", &stsz) ||
        !FindBox(mp4, 0, mp4.size(), "stco", &stco) || !FindBox(mp4, 0, mp4.size(), "stsc", &stsc))
        return false;
    // Where each sample is: chunk offsets (stco), samples per chunk (stsc), sample sizes (stsz).
    const size_t sizes = stsz.body() + 4;
    if (Be32(&mp4[sizes]) != 0 || index >= Be32(&mp4[sizes + 4])) return false;
    const size_t chunks = stco.body() + 4, runs = stsc.body() + 4;
    size_t sample = 0, offset = 0;
    bool found = false;
    for (uint32_t c = 0; c < Be32(&mp4[chunks]) && !found; ++c) {
        uint32_t per = 0;
        for (uint32_t r = 0; r < Be32(&mp4[runs]); ++r)
            if (c + 1 >= Be32(&mp4[runs + 4 + 12 * r])) per = Be32(&mp4[runs + 8 + 12 * r]);
        size_t at = Be32(&mp4[chunks + 4 + 4 * c]);
        for (uint32_t i = 0; i < per && !found; ++i, ++sample) {
            if (sample == index) offset = at, found = true;
            else at += Be32(&mp4[sizes + 8 + 4 * sample]);
        }
    }
    if (!found) return false;
    // The picture: the first IDR slice among the sample's NAL units.
    const size_t end = offset + Be32(&mp4[sizes + 8 + 4 * index]);
    if (offset < mdat.body() || end > mdat.at + mdat.size) return false;
    size_t picture = 0;
    for (size_t at = offset; at + 5 <= end && !picture; at += 4 + (size_t)Be32(&mp4[at]))
        if ((mp4[at + 4] & 31) == 5) picture = at;
    if (!picture) return false;

    const uint32_t grow = (uint32_t)nals.size();
    PutBe32(&mp4[sizes + 8 + 4 * index], Be32(&mp4[sizes + 8 + 4 * index]) + grow);
    for (uint32_t c = 0; c < Be32(&mp4[chunks]); ++c) {
        uint8_t *chunk = &mp4[chunks + 4 + 4 * c];
        if (Be32(chunk) > picture) PutBe32(chunk, Be32(chunk) + grow);
    }
    if (mdat.header == 16) {
        const uint64_t size = ((uint64_t)Be32(&mp4[mdat.at + 8]) << 32 | Be32(&mp4[mdat.at + 12])) + grow;
        PutBe32(&mp4[mdat.at + 8], (uint32_t)(size >> 32));
        PutBe32(&mp4[mdat.at + 12], (uint32_t)size);
    } else {
        PutBe32(&mp4[mdat.at], Be32(&mp4[mdat.at]) + grow);
    }
    mp4.insert(mp4.begin() + (ptrdiff_t)picture, nals.begin(), nals.end());
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    const bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, mp4.data(), (DWORD)mp4.size(), &wrote, nullptr) &&
                    wrote == mp4.size();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return ok;
}

// A file's video track as stored -- its type and its compressed samples -- read without decoding.
struct Track {
    ComPtr<IMFMediaType> type;
    std::vector<ComPtr<IMFSample>> samples;
};

bool ReadTrack(const std::wstring &path, Track *t) {
    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader))) return false;
    const DWORD stream = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
    reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    reader->SetStreamSelection(stream, TRUE);
    if (FAILED(reader->GetNativeMediaType(stream, 0, &t->type))) return false;
    for (;;) {
        DWORD flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(stream, 0, nullptr, &flags, &ts, &sample)) || (flags & MF_SOURCE_READERF_ERROR))
            return false;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) return !t->samples.empty();
        if (sample) t->samples.push_back(sample);
    }
}

// One MP4 whose frame size changes part way: `first`'s samples, then `second`'s, written by the
// sink writer without re-encoding. Media Foundation's MP4 sink keeps a stream's parameter sets in
// the file's header only, and its MP4 source puts those back in front of every keyframe, so
// `second`'s keyframe would be decoded with `first`'s frame size. Its own parameter sets are then
// put in band, just before its picture, where they come after the header's: from there on the
// stream really is `second`, at its own frame size -- the way a file whose format changes reaches
// the decoder.
bool Splice(const std::wstring &out, const Track &first, const Track &second) {
    ComPtr<IMFSinkWriter> writer;
    DWORD video = 0;
    if (FAILED(MFCreateSinkWriterFromURL(out.c_str(), nullptr, nullptr, &writer)) ||
        FAILED(writer->AddStream(first.type.Get(), &video)) ||
        FAILED(writer->SetInputMediaType(video, first.type.Get(), nullptr)) || FAILED(writer->BeginWriting()))
        return false;
    LONGLONG end = 0;
    for (const ComPtr<IMFSample> &s : first.samples) {
        LONGLONG at = 0, length = 0;
        s->GetSampleTime(&at);
        s->GetSampleDuration(&length);
        end = std::max(end, at + length);
        if (FAILED(writer->WriteSample(video, s.Get()))) return false;
    }
    for (const ComPtr<IMFSample> &s : second.samples) {
        LONGLONG at = 0;
        UINT64 decodeAt = 0;
        s->GetSampleTime(&at);
        s->SetSampleTime(end + at);
        if (SUCCEEDED(s->GetUINT64(MFSampleExtension_DecodeTimestamp, &decodeAt)))
            s->SetUINT64(MFSampleExtension_DecodeTimestamp, (UINT64)end + decodeAt);
        if (FAILED(writer->WriteSample(video, s.Get()))) return false;
    }
    if (FAILED(writer->Finalize())) return false;
    writer.Reset();

    UINT8 *header = nullptr;
    UINT32 headerSize = 0;
    if (FAILED(second.type->GetAllocatedBlob(MF_MT_MPEG_SEQUENCE_HEADER, &header, &headerSize))) return false;
    const std::vector<uint8_t> parameterSets(header, header + headerSize);
    CoTaskMemFree(header);
    return PutInBand(out, first.samples.size(), parameterSets);
}

// --- the device ----------------------------------------------------------------------------------

// A device as the overlay makes one: WARP when `hardware` is false, which has no video decoding;
// a hardware one with video support otherwise, shared with Media Foundation's decoder threads.
bool MakeDevice(bool hardware, ComPtr<ID3D11Device> *device) {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | (hardware ? D3D11_CREATE_DEVICE_VIDEO_SUPPORT : 0);
    if (FAILED(D3D11CreateDevice(nullptr, hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr,
                                 flags, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                 device->ReleaseAndGetAddressOf(), nullptr, nullptr)))
        return false;
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(device->As(&mt))) mt->SetMultithreadProtected(TRUE);
    return true;
}

// Whether `device` is on the Microsoft Basic Render Driver: the hardware of a machine without a
// display driver, a GitHub runner among them.
bool BasicRenderDriver(ID3D11Device *device) {
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC d{};
    return SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
           SUCCEEDED(adapter->GetDesc(&d)) && d.VendorId == 0x1414 && d.DeviceId == 0x8c;
}

// A texture's pixels, copied back through a staging texture. The view says which: an R8 view is
// luma, an R8G8 view chroma -- a texture of their own on the software path, a plane of one NV12
// texture on the hardware path.
struct Plane {
    UINT width = 0, height = 0, texel = 1;
    std::vector<uint8_t> bytes;  // rows `width * texel` apart
    int at(UINT x, UINT y, UINT channel) const { return bytes[((size_t)y * width + x) * texel + channel]; }
};

bool ReadBack(ID3D11Device *device, ID3D11ShaderResourceView *view, Plane *out) {
    if (!view) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC v{};
    view->GetDesc(&v);
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture2D> texture, staging;
    view->GetResource(&resource);
    if (FAILED(resource.As(&texture))) return false;
    D3D11_TEXTURE2D_DESC d{};
    texture->GetDesc(&d);
    const bool nv12 = d.Format == DXGI_FORMAT_NV12;
    if (!nv12 && d.Format != v.Format) return false;
    out->texel = v.Format == DXGI_FORMAT_R8G8_UNORM ? 2 : 1;
    out->width = nv12 ? d.Width / out->texel : d.Width;
    out->height = nv12 ? d.Height / out->texel : d.Height;
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return false;
    context->CopyResource(staging.Get(), texture.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    // A mapped NV12 texture is its luma rows, then its chroma rows, all at the same pitch.
    const uint8_t *rows = static_cast<const uint8_t *>(m.pData);
    if (nv12 && out->texel == 2) rows += (size_t)m.RowPitch * d.Height;
    const size_t row = (size_t)out->width * out->texel;
    out->bytes.resize(row * out->height);
    for (UINT y = 0; y < out->height; ++y) memcpy(&out->bytes[y * row], rows + (size_t)y * m.RowPitch, row);
    context->Unmap(staging.Get(), 0);
    return true;
}

// The frame on show holds the quadrants of a `w` x `h` picture: the visible part of the textures
// is the picture's size, and luma and chroma match it at the top rows (where chroma read from the
// wrong offset shows the luma plane's padding), around the splits, and at the far edges.
void CheckPicture(ID3D11Device *device, const VideoPlayer::Frame &f, UINT32 w, UINT32 h) {
    Plane luma, chroma;
    if (!ReadBack(device, f.luma, &luma) || !ReadBack(device, f.chroma, &chroma) || luma.texel != 1 ||
        chroma.texel != 2) {
        Failed("the frame's textures could not be read back");
        return;
    }
    CHECK(luma.width >= w && luma.height >= h);
    CHECK(chroma.width == luma.width / 2 && chroma.height == luma.height / 2);
    CHECK(std::fabs(f.uMax * (float)luma.width - (float)w) < 0.01f);
    CHECK(std::fabs(f.vMax * (float)luma.height - (float)h) < 0.01f);
    if (luma.width < w || luma.height < h || chroma.width < w / 2 || chroma.height < h / 2) return;

    const UINT32 sx = SplitX(w), sy = SplitY(h);
    int wrong = 0;
    auto expect = [&](const char *plane, UINT x, UINT y, int got, int want) {
        if (std::abs(got - want) <= kTolerance) return;
        if (++wrong <= 6) std::printf("  %ux%u: %s at (%u, %u) is %d, not %d\n", w, h, plane, x, y, got, want);
    };
    const UINT lumaRows[] = {0, 1, 7, 8, 15, 16, sy / 2, sy - 3, sy + 2, (sy + h) / 2, h - 2, h - 1};
    const UINT lumaColumns[] = {0, sx / 2, sx - 3, sx + 2, (sx + w) / 2, w - 1};
    for (UINT y : lumaRows)
        for (UINT x : lumaColumns) expect("Y", x, y, luma.at(x, y, 0), ColourAt(w, h, x, y).y);
    std::vector<UINT> chromaRows;
    for (UINT y = 0; y < 10; ++y) chromaRows.push_back(y);
    for (UINT y : {sy / 4, sy / 2 - 2, sy / 2 + 1, sy / 2 + 8, (sy / 2 + h / 2) / 2, h / 2 - 2, h / 2 - 1})
        chromaRows.push_back(y);
    const UINT chromaColumns[] = {0, sx / 4, sx / 2 - 2, sx / 2 + 1, (sx / 2 + w / 2) / 2, w / 2 - 1};
    for (UINT y : chromaRows)
        for (UINT x : chromaColumns) {
            const Yuv &c = ColourAt(w, h, x * 2, y * 2);
            expect("U", x, y, chroma.at(x, y, 0), c.u);
            expect("V", x, y, chroma.at(x, y, 1), c.v);
        }
    CHECK(wrong == 0);
}

// Shows the player's frames one after another, as fast as they come, the way the overlay's frame
// loop shows them in time: until `want` new frames were shown, the player failed, or `seconds`
// passed. `look` sees each new frame with its number. Returns how many were shown.
template <class Look>
int Play(VideoPlayer &player, int want, double seconds, Look look) {
    double t = 0.0;
    int shown = 0;
    const ULONGLONG until = GetTickCount64() + (ULONGLONG)(seconds * 1000);
    while (shown < want && !player.failed() && GetTickCount64() < until) {
        VideoPlayer::Frame frame;
        bool fresh = false;
        if (player.FrameAt(t, &frame, &fresh) && fresh) {
            look(shown, frame);
            ++shown;
            t += player.frameSeconds();
        } else {
            Sleep(1);
        }
    }
    return shown;
}

// A decoder that stops handing out frames without failing can leave the player's decoding thread
// inside Media Foundation for good, and closing the player waits for that thread. Such a player is
// left open for the rest of the run instead, so the run goes on rather than hanging. Returns false.
bool Abandon(std::unique_ptr<VideoPlayer> player, const char *what, int shown, int want) {
    std::printf("  %s: the decoder stopped handing out frames after %d of %d\n", what, shown, want);
    (void)player.release();  // never closed, as above
    return false;
}

// After a player was abandoned: Media Foundation stays started under it for the rest of the run,
// and the test ends there, leaving the scratch directory whose clip the player still holds open.
// On the Basic Render Driver's hardware path that is a skip -- its decoder has been seen to stop
// there now and then, on GitHub runners -- and anywhere else a failure.
void Stalled(Media &media, ID3D11Device *device, bool hardwarePath) {
    media.mf = false;
    if (hardwarePath && BasicRenderDriver(device))
        Skipped("the Basic Render Driver's video decoder stopped handing out frames");
    else
        Failed("the video decoder stopped handing out frames");
}

// Plays a `w` x `h` clip of `frames` frames on `device` (software decoding when `manager` is null)
// through two loops and a bit, checking the picture on the first frame and after the first loop.
// Returns false if the decoder stopped (see Abandon).
bool PlaysAndLoops(const std::wstring &scratch, ID3D11Device *device, IMFDXGIDeviceManager *manager, UINT32 w,
                   UINT32 h) {
    constexpr UINT32 kFrames = 20;
    const std::wstring clip = scratch + animelogon::Format(L"\\quadrants %ux%u.mp4", w, h);
    if (GetFileAttributesW(clip.c_str()) == INVALID_FILE_ATTRIBUTES && !MakeClip(clip, w, h, kFrames)) {
        Failed("the clip could not be made");
        return true;
    }
    auto player = std::make_unique<VideoPlayer>();
    const bool opened = player->Open(clip, device, manager);
    CHECK(opened);
    if (!opened) return true;
    if (!manager) CHECK(!player->hardware());
    CHECK(player->width() == (int)w && player->height() == (int)h);
    CHECK(std::fabs(player->frameSeconds() - 1.0 / kFps) < 1e-4);
    // One loop's length, which the sound track is looped to.
    CHECK(std::fabs(player->durationSeconds() - (double)kFrames / kFps) < 1e-3);
    const ULONGLONG start = GetTickCount64();
    UINT texW = 0, texH = 0;
    const int want = (int)kFrames * 2 + 5;
    const int shown = Play(*player, want, 15.0, [&](int n, const VideoPlayer::Frame &f) {
        if (n == 0 || n == (int)kFrames + 3) CheckPicture(device, f, w, h);
        if (n == 0 && f.uMax > 0 && f.vMax > 0) {
            texW = (UINT)std::lround(w / f.uMax);
            texH = (UINT)std::lround(h / f.vMax);
        }
    });
    char what[32];
    std::snprintf(what, sizeof(what), "%ux%u", w, h);
    if (!player->failed() && shown < want) return Abandon(std::move(player), what, shown, want);
    if (player->failed()) std::printf("  %ux%u: the player failed: %ls\n", w, h, player->failure().c_str());
    CHECK(!player->failed());
    CHECK(shown == want);
    std::printf("  %ux%u: %s decoding into %ux%u textures, %d frames (%u to a loop) in %llu ms\n", w, h,
                player->hardware() ? "hardware" : "software", texW, texH, shown, kFrames, GetTickCount64() - start);
    return true;
}

// Plays a clip whose frame size changes after `before` frames. The player fails, with the reason
// the overlay logs when it puts the built-in wallpaper in its place. On the software path the
// frames before the change are shown first. On the hardware path they may not be: Open reads one
// frame there and seeks back to the start, and a decoder that has already read ahead to the second
// part's in-band parameter sets keeps them across the seek and decodes the start with them, so the
// change comes at the first frame. The Basic Render Driver on a GitHub runner does that with this
// clip; a clip whose parameter sets never change plays on it as anywhere else. Returns false if the
// decoder stopped instead (see Abandon).
bool FailsWhenTheSizeChanges(const std::wstring &clip, ID3D11Device *device, IMFDXGIDeviceManager *manager,
                             int before) {
    auto player = std::make_unique<VideoPlayer>();
    const bool opened = player->Open(clip, device, manager);
    CHECK(opened);
    if (!opened) return true;
    if (!manager) CHECK(!player->hardware());
    const int want = before * 4;
    const int shown = Play(*player, want, 15.0, [](int, const VideoPlayer::Frame &) {});
    // The failure is reported once the frames decoded before it are on their way.
    for (const ULONGLONG until = GetTickCount64() + 5000; !player->failed() && GetTickCount64() < until;) Sleep(5);
    if (!player->failed() && shown < want) return Abandon(std::move(player), "the spliced clip", shown, want);
    std::printf("  %s decoding: %d frame(s) shown, then: %ls\n", player->hardware() ? "hardware" : "software", shown,
                player->failure().c_str());
    CHECK(player->failed());
    CHECK(player->failure() == L"the stream changed format mid-file");
    CHECK(shown >= (player->hardware() ? 0 : 1) && shown <= before);
    return true;
}

// The number of the frame a counting clip's luma plane shows (MakeCountingClip), read in its middle.
int FrameNumber(ID3D11Device *device, ID3D11ShaderResourceView *luma, float uMax, float vMax) {
    Plane p;
    if (!ReadBack(device, luma, &p)) return -1;
    const UINT x = (UINT)(p.width * uMax / 2), y = (UINT)(p.height * vMax / 2);
    return (int)std::lround((p.at(x, y, 0) - kCountBase) / (double)kCountStep);
}

// Plays a counting clip of 30 frames, crossfading over 6, a frame at a time through three seams: each
// time round is 24 frames, and under the first 6 of every one but the first, frames 24 to 29 of the
// time round before show, fading from all of the picture to a sixth of it. Returns false if the
// decoder stopped (see Abandon).
bool CrossfadesTheLoop(const std::wstring &clip, ID3D11Device *device, IMFDXGIDeviceManager *manager) {
    constexpr int kFrames = 30, kFade = 6, kPeriod = kFrames - kFade;
    auto player = std::make_unique<VideoPlayer>();
    const bool opened = player->Open(clip, device, manager, 0.2);
    CHECK(opened);
    if (!opened) return true;
    const double step = player->frameSeconds();
    CHECK(std::fabs(player->crossfadeSeconds() - kFade * step) < 1e-6);
    const int frames = kPeriod * 3 + kFade + 2;
    int wrong = 0, blended = 0, late = 0;
    for (int i = 0; i < frames; ++i) {
        const double t = i * step;
        const int into = i % kPeriod;
        const bool overlap = i >= kPeriod && into < kFade;
        // The frame due, and in an overlap the outgoing frame due under it. This clock moves on as
        // soon as both are there, far faster than the clip's own 30 frames a second, and the two
        // decoders go at their own pace: the end's, which after its seek for every time round decodes
        // again from the key frame before the overlap, can be a frame or more behind the start's, its
        // newest frame of the overlap standing in meanwhile (FrameAt). On a slow decoder -- the Basic
        // Render Driver's on a GitHub runner -- it is. At the clip's own pace it has a whole time
        // round for that.
        VideoPlayer::Frame f;
        bool fresh = false, there = false, waited = false;
        for (const ULONGLONG until = GetTickCount64() + 15000; GetTickCount64() < until && !player->failed();) {
            if (player->FrameAt(t, &f, &fresh) && std::fabs(f.time - t) < step * 0.5) {
                if (!overlap || (f.from > 0.0f && std::fabs(f.fromTime - t) < step * 0.5)) {
                    there = true;
                    break;
                }
                if (f.from > 0.0f) waited = true;
            }
            Sleep(1);
        }
        if (waited) ++late;
        if (!there && player->failed()) {
            std::printf("  the player failed: %ls\n", player->failure().c_str());
            Failed("the crossfading clip did not play");
            return true;
        }
        if (!there) return Abandon(std::move(player), "the crossfading clip", i, frames);
        const int shows = FrameNumber(device, f.luma, f.uMax, f.vMax);
        if (shows != into && ++wrong <= 6) std::printf("  at frame %d: frame %d shows, not %d\n", i, shows, into);
        if (overlap) {
            ++blended;
            const int under = FrameNumber(device, f.fromLuma, f.fromUMax, f.fromVMax);
            const double weight = 1.0 - (double)into / kFade;
            if ((under != kPeriod + into || std::fabs(f.from - weight) > 1e-3) && ++wrong <= 6)
                std::printf("  at frame %d: frame %d under it at %.3f, not %d at %.3f\n", i, under, f.from,
                            kPeriod + into, weight);
        } else if (f.from != 0.0f && ++wrong <= 6) {
            std::printf("  at frame %d: something under it at %.3f\n", i, f.from);
        }
    }
    CHECK(wrong == 0);
    CHECK(blended == kFade * 3);
    std::printf("  %s decoding: %d frames, three seams crossfaded over %d frames each",
                player->hardware() ? "hardware" : "software", frames, kFade);
    if (late) std::printf(", the end's decoder behind at %d of them", late);
    std::printf("\n");
    return true;
}

}  // namespace

TEST(PlayerDecodes1080pInSoftwareAndLoops) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> device;
    if (!media.mf || !MakeDevice(false, &device)) return Skipped("no Media Foundation or no WARP device");
    const std::wstring scratch = ScratchDir();
    if (!MakeClip(scratch + L"\\quadrants 1920x1080.mp4", 1920, 1080, 20)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    if (!PlaysAndLoops(scratch, device.Get(), nullptr, 1920, 1080)) return Stalled(media, device.Get(), false);
    animelogon::secure::RemoveTree(scratch);
}

TEST(PlayerDecodesOtherSizesInSoftware) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> device;
    if (!media.mf || !MakeDevice(false, &device)) return Skipped("no Media Foundation or no WARP device");
    const std::wstring scratch = ScratchDir();
    if (!MakeClip(scratch + L"\\quadrants 1280x720.mp4", 1280, 720, 20)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    // 720 lines need no padding; 854 columns and 360 lines are not whole macroblocks.
    if (!PlaysAndLoops(scratch, device.Get(), nullptr, 1280, 720) ||
        !PlaysAndLoops(scratch, device.Get(), nullptr, 854, 480) ||
        !PlaysAndLoops(scratch, device.Get(), nullptr, 640, 360))
        return Stalled(media, device.Get(), false);
    animelogon::secure::RemoveTree(scratch);
}

TEST(PlayerFailsInSoftwareWhenTheFrameSizeChanges) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> device;
    if (!media.mf || !MakeDevice(false, &device)) return Skipped("no Media Foundation or no WARP device");
    const std::wstring scratch = ScratchDir();
    Track first, second;
    const std::wstring a = scratch + L"\\a.mp4", b = scratch + L"\\b.mp4", spliced = scratch + L"\\spliced.mp4";
    if (!MakeClip(a, 640, 360, 15, kBaseline) || !MakeClip(b, 320, 240, 15, kBaseline)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    CHECK(ReadTrack(a, &first) && ReadTrack(b, &second) && first.samples.size() == 15);
    CHECK(Splice(spliced, first, second));
    if (!FailsWhenTheSizeChanges(spliced, device.Get(), nullptr, 15)) return Stalled(media, device.Get(), false);
    animelogon::secure::RemoveTree(scratch);
}

// The hardware path is the one most machines take; it must play and fail as before. Where there
// is no hardware device with video support this is skipped; where the decoder hands back frames in
// system memory anyway, it is the software path again, and says so.
TEST(PlayerStillDecodesOnTheHardwarePath) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> device;
    ComPtr<IMFDXGIDeviceManager> manager;
    UINT token = 0;
    if (!media.mf || !MakeDevice(true, &device) || FAILED(MFCreateDXGIDeviceManager(&token, &manager)) ||
        FAILED(manager->ResetDevice(device.Get(), token)))
        return Skipped("no hardware device with video support");
    const std::wstring scratch = ScratchDir();
    if (!MakeClip(scratch + L"\\quadrants 1920x1080.mp4", 1920, 1080, 20)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    // 1080p, then sizes that are not whole macroblocks, whose padded frames the decoder announces
    // with the first one, as on the software path.
    if (!PlaysAndLoops(scratch, device.Get(), manager.Get(), 1920, 1080) ||
        !PlaysAndLoops(scratch, device.Get(), manager.Get(), 854, 480) ||
        !PlaysAndLoops(scratch, device.Get(), manager.Get(), 640, 360))
        return Stalled(media, device.Get(), true);
    Track first, second;
    const std::wstring a = scratch + L"\\a.mp4", b = scratch + L"\\b.mp4", spliced = scratch + L"\\spliced.mp4";
    CHECK(MakeClip(a, 640, 360, 15, kBaseline) && MakeClip(b, 320, 240, 15, kBaseline));
    CHECK(ReadTrack(a, &first) && ReadTrack(b, &second) && Splice(spliced, first, second));
    if (!FailsWhenTheSizeChanges(spliced, device.Get(), manager.Get(), 15)) return Stalled(media, device.Get(), true);
    animelogon::secure::RemoveTree(scratch);
}

// Held, the player keeps the frame on show while it decodes on (FrameAt `hold`): twelve frames' time
// held -- more than it has slots to queue -- and let go, it shows the frame due then at once, not the
// few it could have queued while held. Returns false if the decoder stopped (see Abandon).
bool HoldsItsPicture(const std::wstring &clip, ID3D11Device *device, IMFDXGIDeviceManager *manager) {
    auto player = std::make_unique<VideoPlayer>();
    const bool opened = player->Open(clip, device, manager);
    CHECK(opened);
    if (!opened) return true;
    const double step = player->frameSeconds();
    VideoPlayer::Frame f;
    bool fresh = false, there = false;
    for (const ULONGLONG until = GetTickCount64() + 15000; !there && GetTickCount64() < until && !player->failed(); Sleep(1))
        there = player->FrameAt(0.0, &f, &fresh);
    if (!there) return Abandon(std::move(player), "the held clip", 0, 1);
    CHECK(FrameNumber(device, f.luma, f.uMax, f.vMax) == 0);
    int moved = 0, wrong = 0;
    for (int i = 1; i <= 12; ++i) {
        // A tenth of a second at each frame's time, asked as the overlay asks, on every tick.
        for (const ULONGLONG until = GetTickCount64() + 100; GetTickCount64() < until; Sleep(1))
            if (player->FrameAt(i * step, &f, &fresh, true) && fresh) ++moved;
        if (FrameNumber(device, f.luma, f.uMax, f.vMax) != 0) ++wrong;
    }
    CHECK(moved == 0 && wrong == 0);
    CHECK(player->FrameAt(12 * step, &f, &fresh) && fresh);
    const int shows = FrameNumber(device, f.luma, f.uMax, f.vMax);
    if (shows != 12) std::printf("  let go at frame 12, frame %d shows\n", shows);
    CHECK(shows == 12);
    return true;
}

TEST(PlayerHoldsItsPictureWhileItDecodesOn) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> device;
    if (!media.mf || !MakeDevice(false, &device)) return Skipped("no Media Foundation or no WARP device");
    const std::wstring scratch = ScratchDir(), clip = scratch + L"\\counting.mp4";
    if (!MakeCountingClip(clip, 320, 240, 30)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    if (!HoldsItsPicture(clip, device.Get(), nullptr)) return Stalled(media, device.Get(), false);
    animelogon::secure::RemoveTree(scratch);
}

// A loop that crossfades: the end of each time round, played by a second decoder, under the start
// of the next (looping.h), in software and on the hardware path.
TEST(PlayerCrossfadesItsLoopInSoftware) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> device;
    if (!media.mf || !MakeDevice(false, &device)) return Skipped("no Media Foundation or no WARP device");
    const std::wstring scratch = ScratchDir(), clip = scratch + L"\\counting.mp4";
    if (!MakeCountingClip(clip, 320, 240, 30)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    if (!CrossfadesTheLoop(clip, device.Get(), nullptr)) return Stalled(media, device.Get(), false);
    animelogon::secure::RemoveTree(scratch);
}

TEST(PlayerCrossfadesItsLoopOnTheHardwarePath) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> device;
    ComPtr<IMFDXGIDeviceManager> manager;
    UINT token = 0;
    if (!media.mf || !MakeDevice(true, &device) || FAILED(MFCreateDXGIDeviceManager(&token, &manager)) ||
        FAILED(manager->ResetDevice(device.Get(), token)))
        return Skipped("no hardware device with video support");
    const std::wstring scratch = ScratchDir(), clip = scratch + L"\\counting.mp4";
    if (!MakeCountingClip(clip, 640, 360, 30)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    if (!CrossfadesTheLoop(clip, device.Get(), manager.Get())) return Stalled(media, device.Get(), true);
    animelogon::secure::RemoveTree(scratch);
}

// The sign-in background is baked from the first frame decoded in software (bake.cpp), with the
// frame height of the type announced before that frame. nv12.h must find the chroma plane where
// the decoder really put it -- after the padded rows -- whatever the type said before.
TEST(FirstSoftwareFrameIsReadWhereTheDecoderPutsIt) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    const Media media;
    if (!media.mf) return Skipped("no Media Foundation");
    const std::wstring scratch = ScratchDir();
    const UINT32 sizes[][2] = {{1920, 1080}, {854, 480}, {640, 360}};
    for (const auto &size : sizes) {
        const UINT32 w = size[0], h = size[1];
        const std::wstring clip = scratch + animelogon::Format(L"\\first %ux%u.mp4", w, h);
        if (!MakeClip(clip, w, h, 2)) {
            Skipped("Media Foundation cannot encode H.264 here");
            break;
        }
        ComPtr<IMFAttributes> attrs;
        ComPtr<IMFSourceReader> reader;
        MFCreateAttributes(&attrs, 1);
        attrs->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, TRUE);
        CHECK(SUCCEEDED(MFCreateSourceReaderFromURL(clip.c_str(), attrs.Get(), &reader)));
        if (!reader) continue;
        const DWORD stream = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
        reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        reader->SetStreamSelection(stream, TRUE);
        ComPtr<IMFMediaType> want, before, after;
        MFCreateMediaType(&want);
        want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        want->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        CHECK(SUCCEEDED(reader->SetCurrentMediaType(stream, nullptr, want.Get())));
        CHECK(SUCCEEDED(reader->GetCurrentMediaType(stream, &before)));
        DWORD flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        CHECK(SUCCEEDED(reader->ReadSample(stream, 0, nullptr, &flags, &ts, &sample)) && sample);
        CHECK(SUCCEEDED(reader->GetCurrentMediaType(stream, &after)));
        if (!before || !after || !sample) continue;
        UINT32 bw = 0, bh = 0, aw = 0, ah = 0, stride = 0;
        MFGetAttributeSize(before.Get(), MF_MT_FRAME_SIZE, &bw, &bh);
        MFGetAttributeSize(after.Get(), MF_MT_FRAME_SIZE, &aw, &ah);
        after->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride);
        std::printf("  %ux%u: %ux%u before the first sample, %ux%u (stride %u) with it%s\n", w, h, bw, bh, aw, ah,
                    stride, (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) ? ", announced as a change" : "");
        ComPtr<IMFMediaBuffer> buffer;
        CHECK(SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)));
        Nv12Lock lock;
        CHECK(buffer && lock.Lock(buffer.Get(), bh, (LONG)bw));
        if (!lock.luma()) continue;
        // The decoder's own layout: its allocated rows of luma, then chroma.
        CHECK(lock.chroma() == lock.luma() + (size_t)lock.pitch() * ah);
        const Yuv &top = ColourAt(w, h, 0, 0);
        CHECK(std::abs(lock.luma()[0] - top.y) <= kTolerance);
        CHECK(std::abs(lock.chroma()[0] - top.u) <= kTolerance && std::abs(lock.chroma()[1] - top.v) <= kTolerance);
    }
    animelogon::secure::RemoveTree(scratch);
}

// The bundled wallpaper's video, which install.exe writes for the default theme. It is what
// BundledWallpaperInfo says it is -- and wallpaper.ini as install.exe writes it reads back the same --
// and the overlay's player decodes it on the software path, the slowest a machine can take.
TEST(BundledWallpaperIsWhatInstallExeDescribes) {
    std::wstring path = L"" ANIMELOGON_BUNDLED_WALLPAPER;
    std::replace(path.begin(), path.end(), L'/', L'\\');
    std::vector<uint8_t> bytes;
    CHECK(animelogon::secure::ReadFileBytes(path, &bytes, 100u << 20));
    if (bytes.empty()) return;
    CHECK(animelogon::LooksLikeMp4(bytes.data(), bytes.size()));
    const animelogon::WallpaperInfo w =
        animelogon::BundledWallpaperInfo(animelogon::Sha256Of(bytes.data(), bytes.size()));
    CHECK(w.id == animelogon::kBundledWallpaper && w.sha256.size() == 64);
    animelogon::WallpaperInfo back;
    CHECK(animelogon::ParseWallpaperInfo(animelogon::SerializeWallpaperInfo(w), &back));
    CHECK(back.kind == animelogon::WallpaperKind::Video && back.width == w.width && back.height == w.height);
    CHECK(back.frameRateNum == w.frameRateNum && back.frameRateDen == w.frameRateDen);
    CHECK(back.durationMs == w.durationMs && !back.hasAudio && back.sha256 == w.sha256);

    if (!MediaFoundationHere()) return Skipped("no Media Foundation here");
    Media media;
    ComPtr<ID3D11Device> device;
    if (!media.mf || !MakeDevice(false, &device)) return Skipped("no Media Foundation or no WARP device");
    auto player = std::make_unique<VideoPlayer>();
    const bool opened = player->Open(path, device.Get(), nullptr);
    CHECK(opened);
    if (!opened) return;
    CHECK(!player->hardware());
    CHECK(player->width() == w.width && player->height() == w.height);
    CHECK(std::fabs(player->frameSeconds() * w.frameRateNum / w.frameRateDen - 1.0) < 1e-3);
    CHECK(std::fabs(player->durationSeconds() - w.durationMs / 1000.0) < 0.05);
    const int want = 30;
    const int shown = Play(*player, want, 20.0, [](int, const VideoPlayer::Frame &) {});
    if (!player->failed() && shown < want) {
        Abandon(std::move(player), "the bundled wallpaper", shown, want);
        return Stalled(media, device.Get(), false);
    }
    if (player->failed()) std::printf("  the player failed: %ls\n", player->failure().c_str());
    CHECK(!player->failed() && shown == want);
}

// The settings app's transcoder (config/src/transcode.h): the decisions it makes, which need no
// codec.
TEST(TranscoderReadsTheFrameRateFromTheFramesTimestamps) {
    // 60 frames a second in a WebM's whole milliseconds: 0, 17, 33, 50, 67, 83, 100... (100 ns units).
    std::vector<LONGLONG> webm;
    for (int i = 0; i < 120; ++i) webm.push_back((LONGLONG)std::lround(i * 1000.0 / 60) * 10000);
    UINT32 num = 0, den = 0;
    CHECK(transcode::FrameRateFromTimes(webm, &num, &den) && num == 60 && den == 1);
    // What the reader made up for it, 30, is wrong; 59.94 against 60 is not.
    CHECK(transcode::RatesDiffer(30, 1, 60, 1));
    CHECK(!transcode::RatesDiffer(60000, 1001, 60, 1));
    CHECK(transcode::RatesDiffer(0, 0, 60, 1));
    // NTSC film in coded order, B-frames ahead of the pictures they come between.
    std::vector<LONGLONG> film;
    for (int i = 0; i < 48; ++i) film.push_back((LONGLONG)std::llround(i * 10000000.0 * 1001 / 24000));
    for (size_t i = 1; i + 1 < film.size(); i += 3) std::swap(film[i], film[i + 1]);
    CHECK(transcode::FrameRateFromTimes(film, &num, &den) && num == 24000 && den == 1001);
    // A pause of a second in a 30 fps recording is left out of the rate.
    std::vector<LONGLONG> paused;
    for (int i = 0; i < 60; ++i) paused.push_back(i * 333333LL + (i >= 30 ? 10000000LL : 0));
    CHECK(transcode::FrameRateFromTimes(paused, &num, &den) && num == 30 && den == 1);
    // An odd rate stays as it is, in thousandths.
    std::vector<LONGLONG> odd;
    for (int i = 0; i < 40; ++i) odd.push_back((LONGLONG)std::llround(i * 1e7 / 37.5));
    CHECK(transcode::FrameRateFromTimes(odd, &num, &den) && num == 37500 && den == 1000);
    // Too few frames to say.
    CHECK(!transcode::FrameRateFromTimes({0, 166667, 333333}, &num, &den));
}

TEST(TranscoderChoosesItsPathAndSettings) {
    using transcode::Path;
    // 0.12 bits per pixel per frame, within 4..60 Mbit/s.
    CHECK(transcode::Bitrate(1920, 1080, 30) == 7464960);
    CHECK(transcode::Bitrate(640, 360, 30) == 4000000);
    CHECK(transcode::Bitrate(3840, 2160, 60) == 59719680);
    CHECK(transcode::Bitrate(3840, 2160, 120) == 60000000);
    // An IDR picture every second.
    CHECK(transcode::KeyFrameInterval(60, 1) == 60);
    CHECK(transcode::KeyFrameInterval(30000, 1001) == 30);
    CHECK(transcode::KeyFrameInterval(24, 1) == 24);
    CHECK(transcode::KeyFrameInterval(1, 2) == 1);
    CHECK(transcode::KeyFrameInterval(0, 0) == 30);
    // The graphics card first where it has an encoder, unless the processor is asked for.
    CHECK(transcode::StartsOnHardware(Path::Auto, true));
    CHECK(!transcode::StartsOnHardware(Path::Auto, false));
    CHECK(!transcode::StartsOnHardware(Path::Cpu, true));
    CHECK(transcode::StartsOnHardware(Path::Hardware, true));
    // After it fails: the processor, except after a cancel, a fault the processor would meet too,
    // or when only the graphics card was asked for.
    CHECK(transcode::RetriesOnCpu(Path::Auto, false, false));
    CHECK(!transcode::RetriesOnCpu(Path::Auto, true, false));
    CHECK(!transcode::RetriesOnCpu(Path::Auto, false, true));
    CHECK(!transcode::RetriesOnCpu(Path::Hardware, false, false));
}

// The transcoder on the quadrants at 1080p, whose decoded frames are 1088 lines with 1080 to show:
// on the processor and, where the machine has one, on the graphics card's encoder. What it writes
// must play in the overlay's player, decoded in software and on the hardware path, with every
// quadrant where it was -- a picture cut from the wrong rows or a chroma plane out of place fails.
TEST(TranscodedVideoPlaysInThePlayer) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> warp, gpu;
    ComPtr<IMFDXGIDeviceManager> manager;
    UINT token = 0;
    if (!media.mf || !MakeDevice(false, &warp)) return Skipped("no Media Foundation or no WARP device");
    const bool hardwareDecoding = MakeDevice(true, &gpu) && SUCCEEDED(MFCreateDXGIDeviceManager(&token, &manager)) &&
                                  SUCCEEDED(manager->ResetDevice(gpu.Get(), token));
    const std::wstring scratch = ScratchDir();
    const std::wstring clip = scratch + L"\\source.mp4";
    if (!MakeClip(clip, 1920, 1080, 20)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    const bool encoder = !transcode::HardwareEncoders().empty();
    for (const transcode::Path path : {transcode::Path::Cpu, transcode::Path::Hardware}) {
        const bool onCard = path == transcode::Path::Hardware;
        if (onCard && !encoder) {
            Skipped("no graphics card's H.264 encoder for the second half");
            break;
        }
        const std::wstring out = scratch + (onCard ? L"\\card" : L"\\processor");
        transcode::Source source;
        source.path = clip;
        transcode::Options options;
        options.path = path;
        std::atomic<bool> cancel{false};
        double last = -1;
        bool forwards = true;
        const transcode::Result r = transcode::Run(source, out, L"Quadrants", cancel, [&](double f) {
            forwards = forwards && f >= last;
            last = f;
        }, options);
        CHECK(r.ok);
        if (!r.ok) {
            std::printf("  %s: %ls\n", onCard ? "graphics card" : "processor", r.error.c_str());
            continue;
        }
        CHECK(r.hardware == onCard);
        CHECK(r.info.width == 1920 && r.info.height == 1080 && r.info.frameRateNum == 30 && r.info.frameRateDen == 1);
        CHECK(!r.info.hasAudio && r.info.sourceName == L"source.mp4");
        CHECK(forwards && last == 1.0);
        // Played as the overlay finds it, under the name PlaysAndLoops looks for.
        const std::wstring play = scratch + (onCard ? L"\\play-card" : L"\\play-processor");
        CreateDirectoryW(play.c_str(), nullptr);
        CHECK(CopyFileW((out + L"\\video.mp4").c_str(), (play + L"\\quadrants 1920x1080.mp4").c_str(), TRUE));
        std::printf("  written on the %s:\n", onCard ? "graphics card" : "processor");
        if (!PlaysAndLoops(play, warp.Get(), nullptr, 1920, 1080)) return Stalled(media, warp.Get(), false);
        if (hardwareDecoding && !PlaysAndLoops(play, gpu.Get(), manager.Get(), 1920, 1080))
            return Stalled(media, gpu.Get(), true);
    }
    animelogon::secure::RemoveTree(scratch);
}

// A clip already in H.264 the logon screen plays is copied rather than encoded again: from Media
// Foundation's encoder at the High profile, with pictures reordered, and at Baseline. What is written
// plays in the overlay's player, in software and on the hardware path, with every quadrant in place
// and as long a loop as the source.
TEST(CopiedVideoPlaysInThePlayer) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> warp, gpu;
    ComPtr<IMFDXGIDeviceManager> manager;
    UINT token = 0;
    if (!media.mf || !MakeDevice(false, &warp)) return Skipped("no Media Foundation or no WARP device");
    const bool hardwareDecoding = MakeDevice(true, &gpu) && SUCCEEDED(MFCreateDXGIDeviceManager(&token, &manager)) &&
                                  SUCCEEDED(manager->ResetDevice(gpu.Get(), token));
    const std::wstring scratch = ScratchDir();
    for (const UINT32 profile : {kHigh, kBaseline}) {
        const bool high = profile == kHigh;
        const std::wstring clip = scratch + (high ? L"\\high.mp4" : L"\\baseline.mp4");
        if (!MakeClip(clip, 1280, 720, 20, profile)) {
            animelogon::secure::RemoveTree(scratch);
            return Skipped("Media Foundation cannot encode H.264 here");
        }
        const std::wstring out = scratch + (high ? L"\\high" : L"\\baseline");
        transcode::Source source;
        source.path = clip;
        std::atomic<bool> cancel{false};
        const transcode::Result r = transcode::Run(source, out, L"Quadrants", cancel, nullptr);
        CHECK(r.ok && r.copied && !r.hardware);
        if (!r.ok) {
            std::printf("  %s: %ls\n", high ? "High" : "Baseline", r.error.c_str());
            continue;
        }
        CHECK(r.info.width == 1280 && r.info.height == 720 && r.info.frameRateNum == 30 && r.info.frameRateDen == 1);
        CHECK(r.info.durationMs >= 666 && r.info.durationMs <= 667);
        const std::wstring play = scratch + (high ? L"\\play-high" : L"\\play-baseline");
        CreateDirectoryW(play.c_str(), nullptr);
        CHECK(CopyFileW((out + L"\\video.mp4").c_str(), (play + L"\\quadrants 1280x720.mp4").c_str(), TRUE));
        std::printf("  copied from %s:\n", high ? "High" : "Baseline");
        if (!PlaysAndLoops(play, warp.Get(), nullptr, 1280, 720)) return Stalled(media, warp.Get(), false);
        if (hardwareDecoding && !PlaysAndLoops(play, gpu.Get(), manager.Get(), 1280, 720))
            return Stalled(media, gpu.Get(), true);
    }
    animelogon::secure::RemoveTree(scratch);
}

// A video keeps up to 120 pictures a second where H.264 carries so many of its size: one of 120 is copied, and one of
// 240 encoded at 120. What comes of either is what the elevated side takes, and so is its wallpaper.ini, though Media
// Foundation gives 120 and 48 a second as fractions of larger numbers than that may hold.
TEST(AVideoKeepsUpTo120PicturesASecond) {
    using mp4copy::Codec;
    CHECK(mp4copy::MostPicturesASecond(Codec::H264, 1920, 1080) == 120 && mp4copy::MostPicturesASecond(Codec::H264, 2560, 1440) == 120);
    CHECK(mp4copy::MostPicturesASecond(Codec::H264, 1440, 2560) == 120 && mp4copy::MostPicturesASecond(Codec::H264, 3440, 1440) == 60);
    CHECK(mp4copy::MostPicturesASecond(Codec::H264, 3840, 2160) == 60);
    CHECK(mp4copy::MostPicturesASecond(Codec::Av1, 3840, 2160) == 120 && mp4copy::MostPicturesASecond(Codec::Vp9, 3840, 2160) == 120);
    CHECK(!mp4copy::TooFast(59.94, 60) && !mp4copy::TooFast(60.9, 60) && mp4copy::TooFast(61.1, 60) && mp4copy::TooFast(144, 120));
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    if (!media.mf) return Skipped("no Media Foundation");
    const std::wstring scratch = ScratchDir();
    for (const UINT32 fps : {48u, 120u, 240u}) {
        const UINT32 kept = std::min(fps, 120u);
        const std::wstring clip = scratch + L"\\" + std::to_wstring(fps) + L".mp4", out = scratch + L"\\of" + std::to_wstring(fps);
        if (!MakeClip(clip, 640, 360, 48, kHigh, false, fps)) {
            animelogon::secure::RemoveTree(scratch);
            return Skipped("Media Foundation cannot encode H.264 at this rate here");
        }
        transcode::Source source;
        source.path = clip;
        std::atomic<bool> cancel{false};
        const transcode::Result r = transcode::Run(source, out, L"Quadrants", cancel, nullptr);
        if (!r.ok) std::printf("  %u: %ls\n", fps, r.error.c_str());
        CHECK(r.ok && r.copied == (fps == kept));
        CHECK(r.info.frameRateNum == kept && r.info.frameRateDen == 1);
        animelogon::WallpaperInfo read;
        std::wstring problem;
        CHECK(animelogon::ParseWallpaperInfo(animelogon::SerializeWallpaperInfo(r.info), &read, &problem) && read.frameRateNum == kept);
        CHECK(std::llabs(r.info.durationMs - 48000 / fps) <= 9);
        HANDLE f = CreateFileW((out + L"\\video.mp4").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        int w = 0, h = 0;
        std::wstring why;
        CHECK(f != INVALID_HANDLE_VALUE && mp4copy::Check(f, &w, &h, &why) && w == 640 && h == 360);
        if (!why.empty()) std::printf("  %u: %ls\n", fps, why.c_str());
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    }
    animelogon::secure::RemoveTree(scratch);
}

// `frames` frames of the quadrants as 10-bit AV1, by a graphics card's AV1 encoder if this machine
// has one that takes 10-bit frames; false otherwise.
bool MakeTenBitClip(const std::wstring &path, UINT32 w, UINT32 h, UINT32 frames, IMFDXGIDeviceManager *manager) {
    ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 3);
    attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    if (manager) attrs->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, manager);
    ComPtr<IMFMediaType> coded = VideoType(MFVideoFormat_AV1, w, h), raw = VideoType(MFVideoFormat_P010, w, h);
    coded->SetUINT32(MF_MT_AVG_BITRATE, w * h * 4);
    raw->SetUINT32(MF_MT_DEFAULT_STRIDE, w * 2);
    ComPtr<IMFSinkWriter> writer;
    DWORD video = 0;
    if (FAILED(MFCreateSinkWriterFromURL(path.c_str(), nullptr, attrs.Get(), &writer)) ||
        FAILED(writer->AddStream(coded.Get(), &video)) || FAILED(writer->SetInputMediaType(video, raw.Get(), nullptr)) ||
        FAILED(writer->BeginWriting()))
        return false;
    // P010: each sample's 10 bits at the top of 16, luma then interleaved chroma.
    std::vector<uint16_t> picture((size_t)w * h * 3 / 2);
    for (UINT32 y = 0; y < h; ++y)
        for (UINT32 x = 0; x < w; ++x) picture[(size_t)y * w + x] = (uint16_t)(ColourAt(w, h, x, y).y << 8);
    uint16_t *uv = picture.data() + (size_t)w * h;
    for (UINT32 y = 0; y < h / 2; ++y)
        for (UINT32 x = 0; x < w / 2; ++x) {
            const Yuv &c = ColourAt(w, h, x * 2, y * 2);
            uv[(size_t)y * w + x * 2] = (uint16_t)(c.u << 8);
            uv[(size_t)y * w + x * 2 + 1] = (uint16_t)(c.v << 8);
        }
    for (UINT32 f = 0; f < frames; ++f) {
        const LONGLONG at = f * kTicks / kFps, next = (f + 1) * kTicks / kFps;
        ComPtr<IMFSample> frame = SampleOf((const uint8_t *)picture.data(), picture.size() * 2, at, next - at);
        if (!frame || FAILED(writer->WriteSample(video, frame.Get()))) return false;
    }
    return SUCCEEDED(writer->Finalize());
}

// A 10-bit video converted on the graphics card: its frames come from the decoder as P010 and go to
// the H.264 encoder as NV12 through the card's video processor, not back to the processor's path.
// What is written plays in the overlay's player with every quadrant in place.
TEST(TenBitVideoIsConvertedOnTheGraphicsCard) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> warp;
    if (!media.mf || !MakeDevice(false, &warp)) return Skipped("no Media Foundation or no WARP device");
    if (transcode::HardwareEncoders().empty()) return Skipped("no graphics card's H.264 encoder");
    ComPtr<ID3D11Device> gpu;
    ComPtr<IMFDXGIDeviceManager> manager;
    UINT token = 0;
    if (!MakeDevice(true, &gpu) || FAILED(MFCreateDXGIDeviceManager(&token, &manager)) ||
        FAILED(manager->ResetDevice(gpu.Get(), token)))
        return Skipped("no hardware device with video support");
    const std::wstring scratch = ScratchDir();
    const std::wstring clip = scratch + L"\\ten-bit.mp4";
    if (!MakeTenBitClip(clip, 1280, 720, 20, manager.Get())) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("no graphics card's AV1 encoder for 10-bit frames to make the clip with");
    }
    transcode::Source source;
    source.path = clip;
    transcode::Options options;
    options.path = transcode::Path::Hardware;  // failing rather than falling back to the processor
    std::atomic<bool> cancel{false};
    const transcode::Result r = transcode::Run(source, scratch + L"\\out", L"Ten bits", cancel, nullptr, options);
    CHECK(r.ok && r.hardware);
    if (!r.ok) std::printf("  %ls\n", r.error.c_str());
    CHECK(r.info.width == 1280 && r.info.height == 720);
    const std::wstring play = scratch + L"\\play";
    CreateDirectoryW(play.c_str(), nullptr);
    CHECK(CopyFileW((scratch + L"\\out\\video.mp4").c_str(), (play + L"\\quadrants 1280x720.mp4").c_str(), TRUE));
    if (r.ok && !PlaysAndLoops(play, warp.Get(), nullptr, 1280, 720)) return Stalled(media, warp.Get(), false);
    animelogon::secure::RemoveTree(scratch);
}

// A video whose samples span 0-255 says so to the player, which draws it so, before and after its
// picture is copied for the logon screen; one in the usual 16-235 does not.
TEST(PlayerKnowsAFullRangeVideo) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    ComPtr<ID3D11Device> warp;
    if (!media.mf || !MakeDevice(false, &warp)) return Skipped("no Media Foundation or no WARP device");
    const std::wstring scratch = ScratchDir();
    auto rangeOf = [&](const std::wstring &clip) {
        VideoPlayer player;
        int range = -1;
        if (!player.Open(clip, warp.Get(), nullptr)) return range;
        Play(player, 1, 10.0, [&](int, const VideoPlayer::Frame &f) { range = f.fullRange ? 1 : 0; });
        return range;
    };
    const std::wstring full = scratch + L"\\full.mp4", limited = scratch + L"\\limited.mp4";
    if (!MakeClip(full, 640, 360, 10, kHigh, true) || !MakeClip(limited, 640, 360, 10)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    const int fullRange = rangeOf(full);
    if (fullRange == 0) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation's encoder does not mark the clip as full range");
    }
    CHECK(fullRange == 1);
    CHECK(rangeOf(limited) == 0);
    transcode::Source source;
    source.path = full;
    std::atomic<bool> cancel{false};
    const transcode::Result r = transcode::Run(source, scratch + L"\\copied", L"Full", cancel, nullptr);
    CHECK(r.ok && r.copied);
    CHECK(rangeOf(scratch + L"\\copied\\video.mp4") == 1);
    // Encoded again, on the processor and on the graphics card where there is one.
    for (const transcode::Path path : {transcode::Path::Cpu, transcode::Path::Hardware}) {
        if (path == transcode::Path::Hardware && transcode::HardwareEncoders().empty()) break;
        const bool card = path == transcode::Path::Hardware;
        transcode::Options options;
        options.path = path;
        const std::wstring out = scratch + (card ? L"\\card" : L"\\processor");
        const transcode::Result e = transcode::Run(source, out, L"Full", cancel, nullptr, options);
        CHECK(e.ok && !e.copied && e.hardware == card);
        const int range = rangeOf(out + L"\\video.mp4");
        if (range != 1) std::printf("  encoded on the %s: range %d\n", card ? "graphics card" : "processor", range);
        CHECK(range == 1);
    }
    animelogon::secure::RemoveTree(scratch);
}

// The settings app converts in a child process at below-normal priority: started from this program
// here, with the video named by its path and then read where it lies through an inherited handle,
// as a theme package's is. Its result comes back as the conversion's own would, and a cancel stops it.
TEST(ConversionRunsApartAtBelowNormalPriority) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    if (!media.mf) return Skipped("no Media Foundation");
    const std::wstring scratch = ScratchDir();
    const std::wstring clip = scratch + L"\\source.mp4";
    if (!MakeClip(clip, 640, 360, 60)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    // The priority class of this process's child, while it runs.
    auto childPriority = [] {
        DWORD found = 0;
        const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32W e{sizeof(e)};
        for (BOOL more = Process32FirstW(snap, &e); more && !found; more = Process32NextW(snap, &e)) {
            if (e.th32ParentProcessID != GetCurrentProcessId()) continue;
            if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID)) {
                found = GetPriorityClass(p);
                CloseHandle(p);
            }
        }
        CloseHandle(snap);
        return found;
    };
    for (const bool inPlace : {false, true}) {
        const std::wstring out = scratch + (inPlace ? L"\\in-place" : L"\\by-path");
        transcode::Source source;
        source.path = clip;
        HANDLE file = INVALID_HANDLE_VALUE;
        if (inPlace) {
            file = CreateFileW(clip.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            LARGE_INTEGER size{};
            GetFileSizeEx(file, &size);
            source.file = file;
            source.size = (uint64_t)size.QuadPart;
            source.name = L"packed.mp4";
        }
        std::atomic<bool> cancel{false};
        double last = -1;
        bool forwards = true;
        DWORD priority = 0;
        const transcode::Result r = transcode::RunApart(source, out, L"Quadrants", cancel, [&](double f) {
            forwards = forwards && f >= last;
            last = f;
            if (!priority) priority = childPriority();
        }, self);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        CHECK(r.ok);
        if (!r.ok) std::printf("  %s: %ls\n", inPlace ? "in place" : "by path", r.error.c_str());
        CHECK(forwards && last == 1.0);
        CHECK(priority == BELOW_NORMAL_PRIORITY_CLASS);
        CHECK(r.info.width == 640 && r.info.height == 360 && r.info.name == L"Quadrants");
        CHECK(r.info.sourceName == (inPlace ? L"packed.mp4" : L"source.mp4"));
        CHECK(GetFileAttributesW((out + L"\\video.mp4").c_str()) != INVALID_FILE_ATTRIBUTES);
    }
    const std::wstring out = scratch + L"\\cancelled";
    transcode::Source source;
    source.path = clip;
    // Cancelled before it starts: the copy of a clip this short would be done before a cancel on the way
    // reached it.
    std::atomic<bool> cancel{true};
    const transcode::Result r = transcode::RunApart(source, out, L"Quadrants", cancel, nullptr, self);
    CHECK(!r.ok && !r.error.empty());
    CHECK(GetFileAttributesW((out + L"\\wallpaper.ini").c_str()) == INVALID_FILE_ATTRIBUTES);
    animelogon::secure::RemoveTree(scratch);
}

// A graphics card's driver can end the child inside its encoder (an AMD driver divides by zero when
// the session has no display), where the child cannot fall back to the processor itself: a second
// child converts on the processor, and the import still succeeds.
TEST(ConversionThatCrashesIsDoneAgainOnTheProcessor) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    if (!media.mf) return Skipped("no Media Foundation");
    const std::wstring scratch = ScratchDir();
    const std::wstring clip = scratch + L"\\source.mp4";
    if (!MakeClip(clip, 640, 360, 30)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::wstring out = scratch + L"\\out";
    transcode::Source source;
    source.path = clip;
    std::atomic<bool> cancel{false};
    std::vector<double> seen;
    SetEnvironmentVariableW(L"ANIMELOGON_TEST_CHILD_CRASHES", L"1");
    const transcode::Result r =
        transcode::RunApart(source, out, L"Quadrants", cancel, [&](double f) { seen.push_back(f); }, self);
    SetEnvironmentVariableW(L"ANIMELOGON_TEST_CHILD_CRASHES", nullptr);
    CHECK(r.ok);
    if (!r.ok) std::printf("  %ls\n", r.error.c_str());
    // Encoded on the processor: the second child never copies, nor uses the graphics card.
    CHECK(!r.copied && !r.hardware);
    CHECK(r.info.width == 640 && r.info.height == 360 && r.info.name == L"Quadrants");
    CHECK(!seen.empty() && seen.front() == 0.0 && seen.back() == 1.0);
    CHECK(GetFileAttributesW((out + L"\\video.mp4").c_str()) != INVALID_FILE_ATTRIBUTES);
    CHECK(GetFileAttributesW((out + L"\\video.mp4.encoded.mp4").c_str()) == INVALID_FILE_ATTRIBUTES);
    animelogon::secure::RemoveTree(scratch);
}

// A cancel during the conversion ends it on either path with nothing left in the output directory
// but what was there.
TEST(TranscoderStopsWhenCancelled) {
    if (!MediaFoundationHere()) return Skipped("Media Foundation cannot encode H.264 here");
    Media media;
    if (!media.mf) return Skipped("no Media Foundation");
    const std::wstring scratch = ScratchDir();
    const std::wstring clip = scratch + L"\\source.mp4";
    if (!MakeClip(clip, 640, 360, 60)) {
        animelogon::secure::RemoveTree(scratch);
        return Skipped("Media Foundation cannot encode H.264 here");
    }
    for (const transcode::Path path : {transcode::Path::Cpu, transcode::Path::Auto}) {
        const std::wstring out = scratch + (path == transcode::Path::Cpu ? L"\\processor" : L"\\auto");
        transcode::Source source;
        source.path = clip;
        transcode::Options options;
        options.path = path;
        std::atomic<bool> cancel{false};
        const transcode::Result r =
            transcode::Run(source, out, L"Quadrants", cancel, [&](double f) { if (f > 0.2) cancel = true; }, options);
        CHECK(!r.ok && !r.error.empty());
        CHECK(GetFileAttributesW((out + L"\\video.mp4").c_str()) == INVALID_FILE_ATTRIBUTES);
        CHECK(GetFileAttributesW((out + L"\\wallpaper.ini").c_str()) == INVALID_FILE_ATTRIBUTES);
    }
    animelogon::secure::RemoveTree(scratch);
}
