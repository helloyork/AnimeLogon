// video.exe: decodes one AV1 or VP9 video of 10 bits -- an HDR wallpaper -- with FFmpeg on the
// parent's graphics card and hands its frames back as P010 textures the parent made. It runs only in
// the sandbox its parent starts it in (sandbox.h): the file it reads comes in as a handle, and what it
// knows of the stream goes back through shared memory (videoprotocol.h has the exchange).
//
// Nothing is decoded on the processor. FFmpeg reads the container and the stream's headers here, and
// Direct3D 11 video decoding on the card does the rest; a card that cannot decode the stream ends
// this program with kNoHardware before a frame is decoded.
//
// Told to demux (ipc::kDemux), it decodes nothing at all and needs no card: it hands the stream's packets
// back through a pipe, so that someone else's container is only ever parsed here, in the sandbox.
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/mastering_display_metadata.h>
}

#include "animelogon/videoprotocol.h"

using Microsoft::WRL::ComPtr;
namespace ipc = animelogon::video::ipc;

namespace {

ipc::Status *g_status = nullptr;
// FFmpeg's last message of a warning or worse, added to what this program says when it fails.
char g_said[256] = "";

void Said(void *, int level, const char *format, va_list args) {
    if (level > AV_LOG_WARNING) return;
    char line[256];
    vsnprintf(line, sizeof(line), format, args);
    // FFmpeg calls this from its own threads too; a torn message is only a worse message.
    strncpy_s(g_said, line, _TRUNCATE);
    for (char *c = g_said; *c; ++c)
        if (*c == '\n' || *c == '\r') *c = ' ';
}

// Writes why it failed for the parent and returns `code`, which becomes the exit code.
int Fail(int code, const std::wstring &why, HRESULT hr = E_FAIL) {
    if (!g_status) return code;
    std::wstring said = why;
    if (g_said[0]) {
        // Room for all of g_said and the words around it: swprintf_s ends the program when its text does not fit.
        wchar_t extra[std::size(g_said) + 16];
        swprintf_s(extra, L" (FFmpeg: %hs)", g_said);
        said += extra;
    }
    wcsncpy_s(g_status->error, said.c_str(), _TRUNCATE);
    g_status->result = hr;
    InterlockedExchange(&g_status->state, ipc::kFailedState);
    return code;
}

int FailAv(int code, const wchar_t *what, int error) {
    char text[AV_ERROR_MAX_STRING_SIZE] = "";
    av_strerror(error, text, sizeof(text));
    wchar_t line[160];
    swprintf_s(line, L"%ls: %hs", what, text);
    return Fail(code, line);
}

bool Sandboxed() {
    HANDLE token = nullptr;
    DWORD container = 0, restricted = 0, n = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    GetTokenInformation(token, TokenIsAppContainer, &container, sizeof(container), &n);
    GetTokenInformation(token, TokenHasRestrictions, &restricted, sizeof(restricted), &n);
    CloseHandle(token);
    return container && restricted;
}

// FFmpeg's libraries from this program's own folder (they are delay-loaded), each with what it imports
// in turn from there or System32: never from the current directory or PATH.
bool LoadFfmpeg() {
    for (const std::wstring &name : {L"avutil-" + std::to_wstring(LIBAVUTIL_VERSION_MAJOR) + L".dll",
                                     L"avcodec-" + std::to_wstring(LIBAVCODEC_VERSION_MAJOR) + L".dll",
                                     L"avformat-" + std::to_wstring(LIBAVFORMAT_VERSION_MAJOR) + L".dll"})
        if (!LoadLibraryExW(name.c_str(), nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) return false;
    return true;
}

// The video as FFmpeg reads it: the parent's read-only handle.
struct Input {
    HANDLE file = nullptr;
    int64_t size = 0;
};

int ReadInput(void *opaque, uint8_t *buffer, int size) {
    const auto *in = static_cast<Input *>(opaque);
    DWORD got = 0;
    if (!ReadFile(in->file, buffer, (DWORD)size, &got, nullptr)) return AVERROR(EIO);
    return got ? (int)got : AVERROR_EOF;
}

int64_t SeekInput(void *opaque, int64_t offset, int whence) {
    const auto *in = static_cast<Input *>(opaque);
    if (whence & AVSEEK_SIZE) return in->size;
    DWORD method = FILE_BEGIN;
    switch (whence & ~AVSEEK_FORCE) {
    case SEEK_SET: method = FILE_BEGIN; break;
    case SEEK_CUR: method = FILE_CURRENT; break;
    case SEEK_END: method = FILE_END; break;
    default: return AVERROR(EINVAL);
    }
    LARGE_INTEGER to{}, at{};
    to.QuadPart = offset;
    if (!SetFilePointerEx(in->file, to, &at, method)) return AVERROR(EIO);
    return at.QuadPart;
}

// Set when FFmpeg offered no format the card decodes into (its Direct3D decoder could not be made).
bool g_noCard = false;

enum AVPixelFormat PickD3D11(AVCodecContext *, const enum AVPixelFormat *formats) {
    for (const enum AVPixelFormat *f = formats; *f != AV_PIX_FMT_NONE; ++f)
        if (*f == AV_PIX_FMT_D3D11) return *f;
    // Nothing the card decodes: no format at all, rather than decoding on the processor.
    g_noCard = true;
    return AV_PIX_FMT_NONE;
}

// Whether the card decodes this codec at 10 bits into P010 at this size, as Direct3D says itself.
bool CardDecodes(ID3D11Device *device, uint32_t codec, int width, int height) {
    ComPtr<ID3D11VideoDevice> video;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&video)))) return false;
    const GUID profile = codec == ipc::kAv1 ? D3D11_DECODER_PROFILE_AV1_VLD_PROFILE0 : D3D11_DECODER_PROFILE_VP9_VLD_10BIT_PROFILE2;
    bool listed = false;
    for (UINT i = 0, n = video->GetVideoDecoderProfileCount(); i < n && !listed; ++i) {
        GUID g{};
        listed = SUCCEEDED(video->GetVideoDecoderProfile(i, &g)) && g == profile;
    }
    BOOL supported = FALSE;
    if (!listed || FAILED(video->CheckVideoDecoderFormat(&profile, DXGI_FORMAT_P010, &supported)) || !supported) return false;
    if (width <= 0 || height <= 0) return true;  // the container did not say: decoding the first frame will
    D3D11_VIDEO_DECODER_DESC desc{profile, (UINT)width, (UINT)height, DXGI_FORMAT_P010};
    UINT configs = 0;
    return SUCCEEDED(video->GetVideoDecoderConfigCount(&desc, &configs)) && configs > 0;
}

float Ratio(AVRational r) { return r.den ? (float)r.num / (float)r.den : 0.f; }

uint32_t Code(int value) { return value > 0 && value < 256 ? (uint32_t)value : ipc::kUnspecified; }

// The stream's colour, mastering display and content light level: the frame's, where the bitstream
// says them, otherwise the container's.
void Describe(const AVFrame *frame, const AVCodecParameters *par, ipc::Stream *s) {
    s->primaries = Code(frame->color_primaries != AVCOL_PRI_UNSPECIFIED ? frame->color_primaries : par->color_primaries);
    s->transfer = Code(frame->color_trc != AVCOL_TRC_UNSPECIFIED ? frame->color_trc : par->color_trc);
    s->matrix = Code(frame->colorspace != AVCOL_SPC_UNSPECIFIED ? frame->colorspace : par->color_space);
    const AVColorRange range = frame->color_range != AVCOL_RANGE_UNSPECIFIED ? frame->color_range : par->color_range;
    s->range = range == AVCOL_RANGE_MPEG ? ipc::kRangeLimited : range == AVCOL_RANGE_JPEG ? ipc::kRangeFull : ipc::kRangeUnspecified;
    const AVMasteringDisplayMetadata *m = nullptr;
    if (const AVFrameSideData *d = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA))
        m = reinterpret_cast<const AVMasteringDisplayMetadata *>(d->data);
    else if (const AVPacketSideData *p = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data, AV_PKT_DATA_MASTERING_DISPLAY_METADATA))
        m = reinterpret_cast<const AVMasteringDisplayMetadata *>(p->data);
    if (m && (m->has_primaries || m->has_luminance)) {
        s->mastering = 1;
        if (m->has_primaries) {
            for (int i = 0; i < 3; ++i)
                for (int k = 0; k < 2; ++k) s->display[i][k] = Ratio(m->display_primaries[i][k]);
            s->white[0] = Ratio(m->white_point[0]);
            s->white[1] = Ratio(m->white_point[1]);
        }
        if (m->has_luminance) {
            s->minLuminance = Ratio(m->min_luminance);
            s->maxLuminance = Ratio(m->max_luminance);
        }
    }
    const AVContentLightMetadata *l = nullptr;
    if (const AVFrameSideData *d = av_frame_get_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL))
        l = reinterpret_cast<const AVContentLightMetadata *>(d->data);
    else if (const AVPacketSideData *p = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data, AV_PKT_DATA_CONTENT_LIGHT_LEVEL))
        l = reinterpret_cast<const AVContentLightMetadata *>(p->data);
    if (l) {
        s->lightLevel = 1;
        s->maxCll = l->MaxCLL;
        s->maxFall = l->MaxFALL;
    }
}

struct Decoder {
    AVFormatContext *format = nullptr;
    AVIOContext *io = nullptr;
    AVCodecContext *codec = nullptr;
    AVBufferRef *device = nullptr;
    AVPacket *packet = nullptr;
    AVFrame *frame = nullptr;
    int index = -1;
    bool draining = false;

    ~Decoder() {
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&codec);
        av_buffer_unref(&device);
        avformat_close_input(&format);
        if (io) av_freep(&io->buffer);
        avio_context_free(&io);
    }
    // The next frame into `frame`: 1, or 0 at the end of the stream, or an FFmpeg error.
    int Next() {
        for (;;) {
            int r = avcodec_receive_frame(codec, frame);
            if (r == 0) return 1;
            if (r == AVERROR_EOF) return 0;
            if (r != AVERROR(EAGAIN)) return r;
            if (draining) return 0;
            r = av_read_frame(format, packet);
            if (r == AVERROR_EOF) {
                draining = true;
                avcodec_send_packet(codec, nullptr);
                continue;
            }
            if (r < 0) return r;
            if (packet->stream_index == index) r = avcodec_send_packet(codec, packet);
            av_packet_unref(packet);
            if (r < 0 && r != AVERROR(EAGAIN)) return r;
        }
    }
    // Back to the key frame at or before `seconds` of the stream (its start for 0).
    bool Rewind(double seconds = 0) {
        draining = false;
        avcodec_flush_buffers(codec);
        const AVStream *s = format->streams[index];
        int64_t at = seconds > 0 ? (int64_t)(seconds / av_q2d(s->time_base)) : 0;
        if (s->start_time != AV_NOPTS_VALUE) at += s->start_time;
        return av_seek_frame(format, index, at, AVSEEK_FLAG_BACKWARD) >= 0 || avformat_seek_file(format, index, INT64_MIN, at, at, 0) >= 0;
    }
};

// Where a frame is in the stream, in seconds from its start.
double SecondsOf(const AVFrame *frame, const AVStream *stream) {
    const int64_t pts = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
    if (pts == AV_NOPTS_VALUE) return 0;
    return (pts - (stream->start_time != AV_NOPTS_VALUE ? stream->start_time : 0)) * av_q2d(stream->time_base);
}

// A frame this close to a time round's bound counts as on it: the bounds are frame times, rounded.
constexpr double kBoundSlack = 0.001;

bool WriteAll(HANDLE pipe, const void *data, size_t size) {
    const auto *p = static_cast<const uint8_t *>(data);
    while (size) {
        DWORD wrote = 0;
        if (!WriteFile(pipe, p, (DWORD)std::min<size_t>(size, 1u << 20), &wrote, nullptr) || !wrote) return false;
        p += wrote;
        size -= wrote;
    }
    return true;
}

bool WritePacket(HANDLE pipe, uint32_t flags, int64_t pts, int64_t dts, const uint8_t *data, size_t size) {
    ipc::Packet p;
    p.bytes = (uint32_t)size;
    p.flags = flags;
    p.pts = pts;
    p.dts = dts;
    return WriteAll(pipe, &p, sizeof(p)) && (!size || WriteAll(pipe, data, size));
}

// The stream as its container describes it, for demuxing: nothing is decoded, so the colours, mastering
// display and light level are the container's alone.
void DescribeContainer(const AVStream *stream, ipc::Stream *s) {
    const AVCodecParameters *par = stream->codecpar;
    AVFrame none{};
    none.color_primaries = AVCOL_PRI_UNSPECIFIED;
    none.color_trc = AVCOL_TRC_UNSPECIFIED;
    none.colorspace = AVCOL_SPC_UNSPECIFIED;
    none.color_range = AVCOL_RANGE_UNSPECIFIED;
    Describe(&none, par, s);
    s->width = par->width > 0 ? (uint32_t)par->width : 0;
    s->height = par->height > 0 ? (uint32_t)par->height : 0;
}

// Demuxing (videoprotocol.h): the stream's packets into `pipe`, as they come.
int Demux(Decoder &dec, const ipc::Command *command, HANDLE pipe) {
    AVStream *stream = dec.format->streams[dec.index];
    const AVCodecParameters *par = stream->codecpar;
    ipc::Stream info;
    info.codec = par->codec_id == AV_CODEC_ID_AV1 ? ipc::kAv1 : par->codec_id == AV_CODEC_ID_VP9 ? ipc::kVp9 : 0;
    if (!info.codec) return Fail(ipc::kUnsupported, L"the video is neither AV1 nor VP9");
    DescribeContainer(stream, &info);
    const AVRational rate = stream->avg_frame_rate.den && stream->avg_frame_rate.num ? stream->avg_frame_rate : stream->r_frame_rate;
    info.frameRate = rate.den && rate.num > 0 ? av_q2d(rate) : 0;
    if (stream->duration != AV_NOPTS_VALUE && stream->duration > 0) info.duration = stream->duration * av_q2d(stream->time_base);
    else if (dec.format->duration > 0) info.duration = dec.format->duration / (double)AV_TIME_BASE;
    info.timeBase[0] = stream->time_base.num;
    info.timeBase[1] = stream->time_base.den;
    swprintf_s(info.decoder, L"%hs", avcodec_get_name(par->codec_id));
    g_status->stream = info;
    InterlockedExchange(&g_status->state, ipc::kOpened);
    if (par->extradata_size < 0 || (uint32_t)par->extradata_size > ipc::kMaxPacketBytes)
        return Fail(ipc::kUnsupported, L"the stream's configuration is too large");
    if (!WritePacket(pipe, ipc::kPacketConfig, ipc::kNoTime, ipc::kNoTime, par->extradata, (size_t)par->extradata_size))
        return Fail(ipc::kFailed, L"the packets cannot be handed over");
    dec.packet = av_packet_alloc();
    if (!dec.packet) return Fail(ipc::kFailed, L"out of memory");
    uint32_t packets = 0;
    for (;;) {
        if (command->stop) return ipc::kDone;
        const int r = av_read_frame(dec.format, dec.packet);
        if (r == AVERROR_EOF) break;
        if (r < 0) return FailAv(ipc::kFailed, L"the file cannot be read", r);
        if (dec.packet->stream_index == dec.index) {
            if (++packets > ipc::kMaxPackets) return Fail(ipc::kUnsupported, L"the video has more packets than a wallpaper may");
            if ((uint32_t)dec.packet->size > ipc::kMaxPacketBytes) return Fail(ipc::kUnsupported, L"a packet is too large");
            const uint32_t flags = (dec.packet->flags & AV_PKT_FLAG_KEY) ? ipc::kPacketKey : 0;
            const int64_t pts = dec.packet->pts != AV_NOPTS_VALUE ? dec.packet->pts : ipc::kNoTime;
            const int64_t dts = dec.packet->dts != AV_NOPTS_VALUE ? dec.packet->dts : ipc::kNoTime;
            if (!WritePacket(pipe, flags, pts, dts, dec.packet->data, (size_t)dec.packet->size))
                return Fail(ipc::kFailed, L"the packets cannot be handed over");
            InterlockedIncrement(&g_status->frames);
        }
        av_packet_unref(dec.packet);
    }
    if (!WritePacket(pipe, ipc::kPacketEnd, ipc::kNoTime, ipc::kNoTime, nullptr, 0)) return Fail(ipc::kFailed, L"the packets cannot be handed over");
    InterlockedExchange(&g_status->state, ipc::kEnded);
    return ipc::kDone;
}

double Milliseconds(LARGE_INTEGER from) {
    LARGE_INTEGER now{}, frequency{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return (now.QuadPart - from.QuadPart) * 1000.0 / frequency.QuadPart;
}

// The container and the stream's headers, read through the parent's handle: kDone, or an exit code. No
// avformat_find_stream_info: it would decode frames on the processor to learn what the first decoded frame
// says anyway.
int OpenContainer(Decoder &dec, Input &input) {
    constexpr int kBuffer = 64 * 1024;
    auto *buffer = static_cast<unsigned char *>(av_malloc(kBuffer));
    dec.io = buffer ? avio_alloc_context(buffer, kBuffer, 0, &input, ReadInput, nullptr, SeekInput) : nullptr;
    dec.format = avformat_alloc_context();
    if (!dec.io || !dec.format) {
        if (!dec.io) av_free(buffer);
        return Fail(ipc::kFailed, L"out of memory");
    }
    dec.format->pb = dec.io;
    dec.format->flags |= AVFMT_FLAG_CUSTOM_IO;
    const int r = avformat_open_input(&dec.format, "", nullptr, nullptr);
    if (r < 0) return FailAv(ipc::kUnsupported, L"not an MP4, WebM or Matroska file FFmpeg here reads", r);
    dec.index = av_find_best_stream(dec.format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (dec.index < 0) return Fail(ipc::kUnsupported, L"the file has no video stream");
    return ipc::kDone;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    // Outside its parent's sandbox nothing beside this program is loaded: the libraries in another
    // folder could be anyone's.
    if (!Sandboxed()) return ipc::kNotSandboxed;
    if (argc != 4 && argc != 5) return ipc::kBadArguments;
    HANDLE handles[4]{};
    for (int i = 0; i + 1 < argc; ++i) handles[i] = reinterpret_cast<HANDLE>(_wcstoui64(argv[i + 1], nullptr, 10));
    const auto *command = static_cast<const ipc::Command *>(MapViewOfFile(handles[0], FILE_MAP_READ, 0, 0, sizeof(ipc::Command)));
    g_status = static_cast<ipc::Status *>(MapViewOfFile(handles[1], FILE_MAP_WRITE, 0, 0, sizeof(ipc::Status)));
    if (!command || !g_status) return ipc::kNoMapping;
    if (command->version != ipc::kVersion) return Fail(ipc::kBadCommand, L"a command of another version");
    const bool demux = command->flags & ipc::kDemux;
    if (demux != (argc == 5)) return Fail(ipc::kBadCommand, L"a pipe for packets comes with demuxing, and only with it");
    Input input{handles[2]};
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(input.file, &size) || size.QuadPart <= 0) return Fail(ipc::kFailed, L"the video cannot be read");
    input.size = size.QuadPart;
    if (!LoadFfmpeg()) return Fail(ipc::kNoFfmpeg, L"FFmpeg's libraries are missing beside video.exe", HRESULT_FROM_WIN32(GetLastError()));
    av_log_set_callback(Said);
    if (demux) {
        Decoder dec;
        const int r = OpenContainer(dec, input);
        return r != ipc::kDone ? r : Demux(dec, command, handles[3]);
    }

    // The parent's card, by its LUID. A card that is no hardware (WARP) decodes nothing.
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return Fail(ipc::kFailed, L"cannot enumerate adapters");
    DXGI_ADAPTER_DESC1 ad{};
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> a;
        if (FAILED(factory->EnumAdapters1(i, &a))) break;
        DXGI_ADAPTER_DESC1 d{};
        a->GetDesc1(&d);
        if (d.AdapterLuid.LowPart == command->adapter.LowPart && d.AdapterLuid.HighPart == command->adapter.HighPart) {
            adapter = a;
            ad = d;
            break;
        }
    }
    if (!adapter) return Fail(ipc::kFailed, L"no adapter with the parent's LUID");
    if (ad.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) return Fail(ipc::kNoHardware, L"the parent's adapter is software (" + std::wstring(ad.Description) + L")");
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels,
                                   (UINT)std::size(levels), D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) return Fail(ipc::kNoHardware, L"the card makes no device with video decoding (" + std::wstring(ad.Description) + L")", hr);

    Decoder dec;
    int r = OpenContainer(dec, input);
    if (r != ipc::kDone) return r;
    AVStream *stream = dec.format->streams[dec.index];
    const AVCodecParameters *par = stream->codecpar;
    ipc::Stream info;
    info.codec = par->codec_id == AV_CODEC_ID_AV1 ? ipc::kAv1 : par->codec_id == AV_CODEC_ID_VP9 ? ipc::kVp9 : 0;
    if (!info.codec) return Fail(ipc::kUnsupported, L"the video is neither AV1 nor VP9");
    if (!CardDecodes(device.Get(), info.codec, par->width, par->height))
        return Fail(ipc::kNoHardware, std::wstring(L"the card does not decode ") + (info.codec == ipc::kAv1 ? L"AV1" : L"VP9") + L" of 10 bits at " +
                                          std::to_wstring(par->width) + L"x" + std::to_wstring(par->height) + L" (" + ad.Description + L")");

    const AVCodec *codec = avcodec_find_decoder(par->codec_id);
    dec.codec = codec ? avcodec_alloc_context3(codec) : nullptr;
    if (!dec.codec) return Fail(ipc::kFailed, L"no decoder");
    if ((r = avcodec_parameters_to_context(dec.codec, par)) < 0) return FailAv(ipc::kFailed, L"the stream's parameters", r);
    dec.codec->pkt_timebase = stream->time_base;
    dec.codec->get_format = PickD3D11;
    dec.codec->thread_count = 1;
    // The card as FFmpeg knows it: this device, which FFmpeg holds a reference to from here on.
    dec.device = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!dec.device) return Fail(ipc::kFailed, L"out of memory");
    auto *d3d = static_cast<AVD3D11VADeviceContext *>(reinterpret_cast<AVHWDeviceContext *>(dec.device->data)->hwctx);
    d3d->device = device.Get();
    device->AddRef();
    if ((r = av_hwdevice_ctx_init(dec.device)) < 0) return FailAv(ipc::kNoHardware, L"FFmpeg cannot use the card for decoding", r);
    dec.codec->hw_device_ctx = av_buffer_ref(dec.device);
    if ((r = avcodec_open2(dec.codec, codec, nullptr)) < 0) return FailAv(ipc::kFailed, L"the decoder cannot open", r);
    dec.packet = av_packet_alloc();
    dec.frame = av_frame_alloc();
    if (!dec.packet || !dec.frame) return Fail(ipc::kFailed, L"out of memory");

    // The first frame says what the stream is.
    LARGE_INTEGER began{};
    QueryPerformanceCounter(&began);
    r = dec.Next();
    // The time the frame about to be handed over took to read and decode.
    double decoding = Milliseconds(began);
    if (r == 0) return Fail(ipc::kUnsupported, L"the video has no frame");
    if (r < 0) return FailAv(g_noCard ? ipc::kNoHardware : ipc::kFailed, L"the first frame cannot be decoded", r);
    if (dec.frame->format != AV_PIX_FMT_D3D11 || !dec.frame->hw_frames_ctx)
        return Fail(ipc::kNoHardware, L"the first frame was not decoded by the card");
    const auto *frames = reinterpret_cast<const AVHWFramesContext *>(dec.frame->hw_frames_ctx->data);
    if (frames->sw_format != AV_PIX_FMT_P010) return Fail(ipc::kUnsupported, L"the video is not of 10 bits 4:2:0");
    info.width = (uint32_t)dec.frame->width;
    info.height = (uint32_t)dec.frame->height;
    if (info.width < 2 || info.height < 2 || info.width > ipc::kMaxSide || info.height > ipc::kMaxSide || (info.width | info.height) & 1)
        return Fail(ipc::kUnsupported, L"the frame is not of an even size up to 8192 each way");
    info.bitDepth = 10;
    info.hardware = 1;
    const AVRational rate = stream->avg_frame_rate.den && stream->avg_frame_rate.num ? stream->avg_frame_rate : stream->r_frame_rate;
    info.frameRate = rate.den && rate.num > 0 ? av_q2d(rate) : 0;
    if (stream->duration != AV_NOPTS_VALUE && stream->duration > 0) info.duration = stream->duration * av_q2d(stream->time_base);
    else if (dec.format->duration > 0) info.duration = dec.format->duration / (double)AV_TIME_BASE;
    Describe(dec.frame, par, &info);
    swprintf_s(info.decoder, L"%hs_d3d11va2", codec->name);
    g_status->stream = info;
    InterlockedExchange(&g_status->state, ipc::kOpened);

    // The parent's two textures.
    const ULONGLONG until = GetTickCount64() + 30000;
    while (!command->texturesReady) {
        if (command->stop) return ipc::kDone;
        if (GetTickCount64() >= until) return Fail(ipc::kFailed, L"the parent gave no textures");
        Sleep(1);
    }
    ComPtr<ID3D11Device1> device1;
    ComPtr<ID3D11Texture2D> textures[2];
    ComPtr<IDXGIKeyedMutex> mutexes[2];
    if (FAILED(hr = device.As(&device1))) return Fail(ipc::kFailed, L"no ID3D11Device1", hr);
    for (int i = 0; i < 2; ++i) {
        if (FAILED(hr = device1->OpenSharedResource1(reinterpret_cast<HANDLE>(command->textures[i]), IID_PPV_ARGS(&textures[i]))) ||
            FAILED(hr = textures[i].As(&mutexes[i])))
            return Fail(ipc::kFailed, L"cannot open the parent's textures", hr);
        D3D11_TEXTURE2D_DESC d{};
        textures[i]->GetDesc(&d);
        if (d.Format != DXGI_FORMAT_P010 || d.Width < info.width || d.Height < info.height) return Fail(ipc::kFailed, L"the parent's textures do not fit the frames");
    }

    LONG64 number = 0;
    uint32_t loop = 0;
    // The frames handed over when the time round under way began. One that ends with no frame of its own -- the
    // last frame of the file begins before `from` -- would go round for ever, decoding and handing over nothing.
    LONG64 roundBegan = 0;
    const auto roundIsEmpty = [&] {
        const bool empty = number == roundBegan;
        roundBegan = number;
        return empty;
    };
    // Whether a frame is let go for Command::most: one of the same 1/most of a second as the last handed over. Asked
    // once of each frame that is within the time round.
    double step = 0, stepMost = 0;
    uint32_t stepLoop = 0;
    const auto oneTooMany = [&](double seconds) {
        const double most = command->most;
        if (!(most > 0)) return stepMost = 0, false;
        const double now = std::floor((seconds + kBoundSlack) * most);
        if (now == step && most == stepMost && loop == stepLoop) return true;
        step = now, stepMost = most, stepLoop = loop;
        return false;
    };
    // Each time round starts at `from` (videoprotocol.h step 4): the first one too, which the first frame,
    // decoded above to describe the stream, may come before.
    if (command->from > 0) {
        av_frame_unref(dec.frame);
        if (!dec.Rewind(command->from)) return Fail(ipc::kFailed, L"the video cannot be started where it was asked to");
        r = dec.Next();
        if (r <= 0) return r == 0 ? Fail(ipc::kFailed, L"the video has no frame where it was asked to start") : FailAv(ipc::kFailed, L"a frame cannot be decoded", r);
    }
    for (;;) {
        if (command->stop) return ipc::kDone;
        const double from = command->from, to = command->to;
        const double seconds = SecondsOf(dec.frame, stream);
        // Past the time round's end: the end of the stream, as far as this time round goes.
        if (to > 0 && seconds >= to - kBoundSlack) {
            av_frame_unref(dec.frame);
            r = 0;
        } else if (seconds < from - kBoundSlack || oneTooMany(seconds)) {
            // Before its start, or one more than is asked for: decoded, as the frames after it need, but not handed over.
            av_frame_unref(dec.frame);
            r = dec.Next();
            if (r < 0) return FailAv(ipc::kFailed, L"a frame cannot be decoded", r);
            if (r > 0) continue;
        } else {
            r = 1;
        }
        if (r == 0) {
            if (!(command->flags & ipc::kLoop)) {
                InterlockedExchange(&g_status->state, ipc::kEnded);
                return ipc::kDone;
            }
            if (roundIsEmpty()) return Fail(ipc::kFailed, L"the video has no frame in the time it was asked to play");
            if (!dec.Rewind(command->from)) return Fail(ipc::kFailed, L"the video cannot start again");
            ++loop;
            r = dec.Next();
            if (r == 0) return Fail(ipc::kFailed, L"the video has no frame the second time");
            if (r < 0) return FailAv(ipc::kFailed, L"a frame cannot be decoded", r);
            continue;
        }
        const auto *source = reinterpret_cast<ID3D11Texture2D *>(dec.frame->data[0]);
        const UINT slice = (UINT)reinterpret_cast<intptr_t>(dec.frame->data[1]);
        if (dec.frame->format != AV_PIX_FMT_D3D11 || !source) return Fail(ipc::kFailed, L"a frame was not decoded by the card");
        if ((uint32_t)dec.frame->width != info.width || (uint32_t)dec.frame->height != info.height) return Fail(ipc::kFailed, L"the frame size changed");
        // The texture this frame goes into, once the parent has given it back.
        const int i = (int)(number % 2);
        for (;;) {
            if (command->stop) return ipc::kDone;
            hr = mutexes[i]->AcquireSync(0, 50);
            if (hr == S_OK) break;
            if (hr != static_cast<HRESULT>(WAIT_TIMEOUT)) return Fail(ipc::kFailed, L"the shared frame could not be taken", hr);
        }
        QueryPerformanceCounter(&began);
        const D3D11_BOX box{0, 0, 0, info.width, info.height, 1};
        d3d->lock(d3d->lock_ctx);
        context->CopySubresourceRegion(textures[i].Get(), 0, 0, 0, 0, const_cast<ID3D11Texture2D *>(source), slice, &box);
        context->Flush();
        d3d->unlock(d3d->lock_ctx);
        ipc::Frame &frame = g_status->slot[i];
        frame.number = number;
        frame.seconds = seconds;
        frame.loop = loop;
        frame.milliseconds = (float)(decoding + Milliseconds(began));
        if (FAILED(hr = mutexes[i]->ReleaseSync(1))) return Fail(ipc::kFailed, L"the shared frame could not be given", hr);
        InterlockedIncrement(&g_status->frames);
        if (number++ == 0) InterlockedExchange(&g_status->state, ipc::kPlaying);
        av_frame_unref(dec.frame);

        QueryPerformanceCounter(&began);
        r = dec.Next();
        if (r == 0) {
            // The end of the stream: the top of the loop starts the next time round, or ends.
            if (!(command->flags & ipc::kLoop)) {
                InterlockedExchange(&g_status->state, ipc::kEnded);
                return ipc::kDone;
            }
            roundBegan = number;  // this time round handed over the frame above
            if (!dec.Rewind(command->from)) return Fail(ipc::kFailed, L"the video cannot start again");
            ++loop;
            r = dec.Next();
            if (r == 0) return Fail(ipc::kFailed, L"the video has no frame the second time");
        }
        decoding = Milliseconds(began);
        if (r < 0) return FailAv(ipc::kFailed, L"a frame cannot be decoded", r);
    }
}
