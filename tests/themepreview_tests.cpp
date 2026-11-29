// A theme's preview (app/src/themepreview.h): the cover the Steam Workshop takes, and the clip with the
// wallpaper's video and sound, drawn as the lock screen draws the theme and encoded on the processor
// (on the graphics card it is the same encoder path the importer's tests cover).
#include "check.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <propvarutil.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "animelogon/components.h"
#include "animelogon/resolve.h"
#include "animelogon/settings.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "themepreview.h"
#include "transcode.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;
namespace preview = app::themepreview;

namespace {

const std::wstring kImageTheme = L"aaaaaaaaaaaaaaaa", kVideoTheme = L"bbbbbbbbbbbbbbbb", kSceneTheme = L"cccccccccccccccc",
                   kPluginTheme = L"dddddddddddddddd";
const std::wstring kImage = L"1111111111111111", kVideo = L"2222222222222222", kScene = L"3333333333333333",
                   kPlugin = L"4444444444444444";

std::wstring Temp(const std::wstring &name) {
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    return std::wstring(temp) + L"animelogon-preview-" + std::to_wstring(GetCurrentProcessId()) + L"-" + name;
}

bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
    CloseHandle(h);
    return ok;
}

uint64_t SizeOf(const std::wstring &path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) ? ((uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow) : 0;
}

// Themes on an image, a video with sound, a scene and a plugin, each with the clock.
class Store : public ThemeStore {
public:
    std::wstring image, video, sound;

    bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *why) const override {
        if (id == kDefaultTheme) return *t = theme::Default(), true;
        const std::wstring wallpaper = id == kImageTheme ? kImage : id == kVideoTheme ? kVideo : id == kSceneTheme ? kScene
                                     : id == kPluginTheme ? kPlugin : L"";
        if (wallpaper.empty()) return false;
        const std::string xml = "<theme format=\"1\" name=\"T\"><wallpaper ref=\"" + ToUtf8(wallpaper) +
                                "\" fit=\"fill\"/><component id=\"clock\" ref=\"clock\"/></theme>";
        return theme::Parse(xml, theme::Form::Installed, t, why);
    }
    bool LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *) const override {
        WallpaperInfo w;
        w.id = id;
        if (id == kImage) {
            w.kind = WallpaperKind::Image;
            w.imagePath = image;
            w.width = 1920;
            w.height = 1080;
        } else if (id == kVideo) {
            w.kind = WallpaperKind::Video;
            w.videoPath = video;
            w.audioPath = sound;
            w.hasAudio = true;
            w.width = 640;
            w.height = 360;
            w.frameRateNum = 30;
            w.durationMs = 2000;
        } else if (id == kScene) {
            w.kind = WallpaperKind::Scene;
            w.imagePath = image;
        } else if (id == kPlugin) {
            w.kind = WallpaperKind::Plugin;
            w.imagePath = image;
        } else {
            return false;
        }
        *info = w;
        return true;
    }
    bool LoadComponent(const std::wstring &id, skin::Skin *s, std::wstring *) const override {
        if (id != kClockComponent) return false;
        *s = skin::Default();
        return true;
    }
};

// `w` x `h` B G R A of the left half `left` and the right half `right`, opaque.
std::vector<uint8_t> Halves(UINT w, UINT h, const uint8_t left[3], const uint8_t right[3]) {
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    for (UINT y = 0; y < h; ++y)
        for (UINT x = 0; x < w; ++x) {
            uint8_t *p = &bgra[((size_t)y * w + x) * 4];
            const uint8_t *c = x < w / 2 ? left : right;
            p[0] = c[0], p[1] = c[1], p[2] = c[2], p[3] = 255;
        }
    return bgra;
}

const uint8_t kRed[3] = {40, 40, 220}, kBlue[3] = {220, 60, 30};  // B G R

// Two seconds of 640 x 360 at 30 frames a second, red on the left and blue on the right, as
// video.mp4 is written; and as long a 440 Hz tone at half of full scale, as audio.wav is.
bool MakeVideo(const std::wstring &video, const std::wstring &sound) {
    const std::vector<uint8_t> bgra = Halves(640, 360, kRed, kBlue);
    std::vector<uint8_t> nv12(640 * 360 * 3 / 2);
    preview::ToNv12(bgra.data(), 640, 360, nv12.data());
    transcode::Drawing d;
    d.width = 640;
    d.height = 360;
    d.fpsNum = 30;
    d.frames = 60;
    d.draw = [&](UINT32, uint8_t *out) {
        memcpy(out, nv12.data(), nv12.size());
        return true;
    };
    std::atomic<bool> cancel{false};
    if (!transcode::EncodeDrawing(d, video, cancel, nullptr, transcode::Path::Cpu).ok) return false;
    std::vector<int16_t> pcm(48000 * 2 * 2);
    for (size_t i = 0; i < pcm.size() / 2; ++i)
        pcm[i * 2] = pcm[i * 2 + 1] = (int16_t)std::lround(16384.0 * std::sin(2.0 * 3.141592653589793 * 440.0 * i / 48000.0));
    return Write(sound, CanonicalWav(reinterpret_cast<const uint8_t *>(pcm.data()), pcm.size() * 2));
}

// The B G R A of a canonical image.bmp (bitmap.h): 54 bytes of header, then the rows top to bottom.
std::vector<uint8_t> Bmp(UINT w, UINT h, const std::vector<uint8_t> &bgra) {
    std::vector<uint8_t> out(54 + bgra.size());
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4D42;
    file.bfOffBits = 54;
    file.bfSize = (DWORD)out.size();
    info.biSize = sizeof(info);
    info.biWidth = (LONG)w;
    info.biHeight = -(LONG)h;
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    memcpy(out.data(), &file, sizeof(file));
    memcpy(out.data() + sizeof(file), &info, sizeof(info));
    memcpy(out.data() + 54, bgra.data(), bgra.size());
    return out;
}

// A JPEG's size, and its pixel at (x, y) as B G R.
bool ReadJpeg(const std::wstring &path, UINT *w, UINT *h, UINT x, UINT y, uint8_t bgr[3]) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(w, h)) || FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom)))
        return false;
    GUID container{};
    if (FAILED(decoder->GetContainerFormat(&container)) || container != GUID_ContainerFormatJpeg || x >= *w || y >= *h) return false;
    const WICRect one{(INT)x, (INT)y, 1, 1};
    return SUCCEEDED(converter->CopyPixels(&one, 3, 3, bgr));
}

bool Near(int a, int b, int by) { return std::abs(a - b) <= by; }

}  // namespace

TEST(PreviewToNv12IsBt709InItsLimitedRange) {
    // White, black, red and blue in four 2 x 2 blocks.
    const uint8_t colours[4][3] = {{255, 255, 255}, {0, 0, 0}, {0, 0, 255}, {255, 0, 0}};
    std::vector<uint8_t> bgra(8 * 2 * 4);
    for (int x = 0; x < 8; ++x)
        for (int y = 0; y < 2; ++y) memcpy(&bgra[((size_t)y * 8 + x) * 4], colours[x / 2], 3);
    std::vector<uint8_t> nv12(8 * 2 * 3 / 2);
    preview::ToNv12(bgra.data(), 8, 2, nv12.data());
    const uint8_t *chroma = nv12.data() + 16;
    CHECK(nv12[0] == 235 && nv12[2] == 16 && nv12[8 + 7] == 32);  // Y of white, black, blue
    CHECK(nv12[4] == 63);                                         // Y of red: 16 + 219 x 0.2126
    CHECK(chroma[0] == 128 && chroma[1] == 128 && chroma[2] == 128 && chroma[3] == 128);
    CHECK(chroma[4] == 102 && chroma[5] == 240);  // red's Cb, Cr
    CHECK(chroma[6] == 240 && chroma[7] == 118);  // blue's
}

TEST(PreviewRefusesScenesAndPlugins) {
    Store store;
    const Settings settings;
    CHECK(preview::RefusalFor(settings, kImageTheme, store) == preview::Refusal::None);
    CHECK(preview::RefusalFor(settings, kDefaultTheme, store) == preview::Refusal::None);
    CHECK(preview::RefusalFor(settings, kSceneTheme, store) == preview::Refusal::Scene);
    CHECK(preview::RefusalFor(settings, kPluginTheme, store) == preview::Refusal::Plugin);
    CHECK(preview::RefusalFor(settings, L"eeeeeeeeeeeeeeee", store) == preview::Refusal::Missing);
    // Asked to make one anyway, it says why.
    std::atomic<bool> cancel{false};
    const preview::Made made = preview::Clip(settings, kSceneTheme, store, Temp(L"scene.mp4"), cancel, nullptr);
    CHECK(!made.ok && !made.error.empty());
    CHECK(SizeOf(Temp(L"scene.mp4")) == 0);
}

TEST(PreviewNamesItsFilesAfterTheThemeWithoutTakingAnothersName) {
    const std::wstring folder = Temp(L"names");
    CreateDirectoryW(folder.c_str(), nullptr);
    std::wstring cover, clip;
    preview::NamesIn(folder, L"A/B: c?. ", &cover, &clip);
    CHECK(cover == folder + L"\\A_B_ c_.jpg" && clip == folder + L"\\A_B_ c_.mp4");
    Write(clip, {1});
    preview::NamesIn(folder, L"A/B: c?. ", &cover, &clip);
    CHECK(cover == folder + L"\\A_B_ c_ (2).jpg" && clip == folder + L"\\A_B_ c_ (2).mp4");
    DeleteFileW((folder + L"\\A_B_ c_.mp4").c_str());
    RemoveDirectoryW(folder.c_str());
}

TEST(PreviewCoverIsAJpegTheWorkshopTakes) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Store store;
    store.image = Temp(L"image.bmp");
    // Noise, the hardest picture there is to make small: the cover still keeps under the limit.
    std::vector<uint8_t> noise((size_t)1920 * 1080 * 4);
    uint32_t seed = 12345;
    for (size_t i = 0; i < noise.size(); ++i) {
        seed = seed * 1664525u + 1013904223u;
        noise[i] = (i % 4 == 3) ? 255 : (uint8_t)(seed >> 24);
    }
    CHECK(Write(store.image, Bmp(1920, 1080, noise)));
    const std::wstring path = Temp(L"cover.jpg");
    preview::Made made = preview::Cover(Settings{}, kImageTheme, store, path);
    CHECK(made.ok);
    const uint64_t noisy = SizeOf(path);
    std::printf("  noise: %llu bytes\n", (unsigned long long)noisy);
    CHECK(noisy >= 16 && noisy < preview::kCoverBytes);
    UINT w = 0, h = 0;
    uint8_t bgr[3] = {};
    CHECK(ReadJpeg(path, &w, &h, 0, 0, bgr) && w <= preview::kWidth && w * 9 == h * 16);

    // A picture of two colours comes out at 1080p, the wallpaper where it is.
    const std::vector<uint8_t> halves = Halves(1920, 1080, kRed, kBlue);
    CHECK(Write(store.image, Bmp(1920, 1080, halves)));
    made = preview::Cover(Settings{}, kImageTheme, store, path);
    CHECK(made.ok && SizeOf(path) < preview::kCoverBytes);
    CHECK(ReadJpeg(path, &w, &h, 200, 900, bgr) && w == preview::kWidth && h == preview::kHeight);
    CHECK(Near(bgr[0], kRed[0], 12) && Near(bgr[1], kRed[1], 12) && Near(bgr[2], kRed[2], 12));
    CHECK(ReadJpeg(path, &w, &h, 1720, 900, bgr));
    CHECK(Near(bgr[0], kBlue[0], 12) && Near(bgr[1], kBlue[1], 12) && Near(bgr[2], kBlue[2], 12));
    // The clock over it, in white at the top in the middle (the default clock's place).
    bool white = false;
    for (UINT y = 80; y < 160 && !white; y += 2)
        for (UINT x = 860; x < 1060 && !white; x += 2)
            white = ReadJpeg(path, &w, &h, x, y, bgr) && bgr[0] > 230 && bgr[1] > 230 && bgr[2] > 230;
    CHECK(white);
    DeleteFileW(path.c_str());
    DeleteFileW(store.image.c_str());
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(PreviewClipPlaysTheVideoWithItsSound) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (!LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) || FAILED(MFStartup(MF_VERSION))) {
        std::printf("  skipped: no Media Foundation\n");
        if (SUCCEEDED(co)) CoUninitialize();
        return;
    }
    Store store;
    store.video = Temp(L"video.mp4");
    store.sound = Temp(L"audio.wav");
    CHECK(MakeVideo(store.video, store.sound));
    const std::wstring path = Temp(L"clip.mp4");
    std::atomic<bool> cancel{false};
    double last = 0.0;
    preview::ClipOptions options;
    options.path = transcode::Path::Cpu;
    options.seconds = 3.0;
    const preview::Made made = preview::Clip(Settings{}, kVideoTheme, store, path, cancel, [&](double f) { last = f; }, options);
    CHECK(made.ok && made.sound && !made.hardware);
    CHECK(std::fabs(made.seconds - 3.0) < 1e-9 && last == 1.0);

    // An H.264 picture at 1080p and the wallpaper's frame rate, and an AAC track.
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 1);
    attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    CHECK(SUCCEEDED(MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), &reader)));
    if (reader) {
        ComPtr<IMFMediaType> video, audio;
        GUID subtype{};
        UINT32 w = 0, h = 0, num = 0, den = 0;
        CHECK(SUCCEEDED(reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &video)));
        CHECK(video && SUCCEEDED(video->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == MFVideoFormat_H264);
        CHECK(video && SUCCEEDED(MFGetAttributeSize(video.Get(), MF_MT_FRAME_SIZE, &w, &h)) && w == 1920 && h == 1080);
        CHECK(video && SUCCEEDED(MFGetAttributeRatio(video.Get(), MF_MT_FRAME_RATE, &num, &den)) && num == 30 * den);
        CHECK(SUCCEEDED(reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &audio)));
        CHECK(audio && SUCCEEDED(audio->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == MFAudioFormat_AAC);
        PROPVARIANT v;
        PropVariantInit(&v);
        CHECK(SUCCEEDED(reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &v)) &&
              v.vt == VT_UI8 && std::fabs(v.uhVal.QuadPart / 1e7 - 3.0) < 0.05);
        PropVariantClear(&v);

        // A frame a second in: the video's two colours where the wallpaper fills the display.
        ComPtr<IMFMediaType> rgb;
        MFCreateMediaType(&rgb);
        rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
        CHECK(SUCCEEDED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, rgb.Get())));
        bool seen = false;
        for (int i = 0; i < 90 && !seen; ++i) {
            DWORD flags = 0;
            LONGLONG ts = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, &sample)) ||
                (flags & MF_SOURCE_READERF_ENDOFSTREAM))
                break;
            if (!sample || ts < 10000000) continue;
            ComPtr<IMFMediaBuffer> buffer;
            BYTE *data = nullptr;
            DWORD length = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&data, nullptr, &length))) break;
            if (length >= 1920 * 1080 * 4) {
                // RGB32 comes bottom up, as Media Foundation's video processor writes it.
                auto at = [&](UINT x, UINT y) { return data + ((size_t)(1079 - y) * 1920 + x) * 4; };
                const uint8_t *left = at(200, 700), *right = at(1720, 700);
                std::printf("  frame at %.2f s: left %u,%u,%u right %u,%u,%u\n", ts / 1e7, left[0], left[1], left[2], right[0],
                            right[1], right[2]);
                CHECK(left[2] > 160 && left[0] < 100);   // red
                CHECK(right[0] > 160 && right[2] < 100); // blue
                seen = true;
            }
            buffer->Unlock();
        }
        CHECK(seen);

        // The tone, once it has come in.
        reader.Reset();
        CHECK(SUCCEEDED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader)));
        ComPtr<IMFMediaType> pcm;
        MFCreateMediaType(&pcm);
        pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        pcm->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        pcm->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
        CHECK(SUCCEEDED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, pcm.Get())));
        double sum = 0.0;
        size_t count = 0;
        for (;;) {
            DWORD flags = 0;
            LONGLONG ts = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, &ts, &sample)) ||
                (flags & MF_SOURCE_READERF_ENDOFSTREAM))
                break;
            if (!sample || ts < 10000000 || ts > 20000000) continue;
            ComPtr<IMFMediaBuffer> buffer;
            BYTE *data = nullptr;
            DWORD length = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&data, nullptr, &length))) break;
            const int16_t *s = reinterpret_cast<const int16_t *>(data);
            for (DWORD i = 0; i < length / 2; ++i) sum += (double)s[i] * s[i], ++count;
            buffer->Unlock();
        }
        const double rms = count ? std::sqrt(sum / count) / 32768.0 : 0.0;
        std::printf("  sound from 1 to 2 s: RMS %.3f of full scale\n", rms);
        CHECK(rms > 0.25 && rms < 0.45);  // the tone's 0.354
    }
    reader.Reset();
    DeleteFileW(path.c_str());
    DeleteFileW(store.video.c_str());
    DeleteFileW(store.sound.c_str());
    MFShutdown();
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(PreviewClipOfAStillThemeIsSilentAt30Frames) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (!LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) || FAILED(MFStartup(MF_VERSION))) {
        if (SUCCEEDED(co)) CoUninitialize();
        return;
    }
    Store store;
    const std::wstring path = Temp(L"still.mp4");
    std::atomic<bool> cancel{false};
    preview::ClipOptions options;
    options.path = transcode::Path::Cpu;
    options.seconds = 1.0;
    // The built-in theme: its wallpaper (the bundled video) is not in this store, so the built-in
    // gradient stands in, as on the lock screen.
    const preview::Made made = preview::Clip(Settings{}, kDefaultTheme, store, path, cancel, nullptr, options);
    CHECK(made.ok && !made.sound);
    ComPtr<IMFSourceReader> reader;
    CHECK(SUCCEEDED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader)));
    if (reader) {
        ComPtr<IMFMediaType> video, audio;
        UINT32 num = 0, den = 0;
        CHECK(SUCCEEDED(reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &video)));
        CHECK(video && SUCCEEDED(MFGetAttributeRatio(video.Get(), MF_MT_FRAME_RATE, &num, &den)) && num == 30 * den);
        CHECK(FAILED(reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &audio)));
    }
    // Cancelled, it leaves nothing.
    reader.Reset();
    DeleteFileW(path.c_str());
    cancel = true;
    const preview::Made cancelled = preview::Clip(Settings{}, kDefaultTheme, store, path, cancel, nullptr, options);
    CHECK(!cancelled.ok && cancelled.cancelled && SizeOf(path) == 0);
    MFShutdown();
    if (SUCCEEDED(co)) CoUninitialize();
}
