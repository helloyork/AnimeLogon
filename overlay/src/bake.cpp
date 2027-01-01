#include "bake.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

#include "animelogon/background.h"
#include "animelogon/blur.h"
#include "animelogon/log.h"
#include "animelogon/monitors.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/rotation.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/signin.h"
#include "animelogon/text.h"
#include "layout.h"
#include "nv12.h"
#include "picture.h"
#include "plan.h"

using Microsoft::WRL::ComPtr;

namespace bake {
namespace {

// Bumped whenever the same settings would bake different bytes.
constexpr const wchar_t *kVersion = L"2";
// Windows scales the image to the display; beyond this it only costs bytes.
constexpr int kMaxSide = 2560;
constexpr size_t kMaxKeyBytes = 4096;
// What the picture for the whole computer is called in signin::Dir(), before its 16 digits (bake.h ForComputer).
constexpr const wchar_t *kForComputer = L"computer-";

std::wstring KeyPath() { return animelogon::paths::DataDir() + L"\\background.key"; }

struct Frame {
    int allocW = 0, allocH = 0, displayW = 0, displayH = 0;
    LONG pitch = 0;
    std::vector<uint8_t> luma, chroma;  // rows `pitch` apart
    bool fullRange = false;             // samples span 0-255, not 16-235
};

bool Aperture(IMFMediaType *type, GUID key, UINT32 *w, UINT32 *h) {
    MFVideoArea area{};
    UINT32 size = 0;
    if (FAILED(type->GetBlob(key, reinterpret_cast<UINT8 *>(&area), sizeof(area), &size)) || size < sizeof(area) ||
        area.Area.cx <= 0 || area.Area.cy <= 0)
        return false;
    *w = (UINT32)area.Area.cx;
    *h = (UINT32)area.Area.cy;
    return true;
}

// The first frame, decoded in software as NV12: the same samples the player shows first.
bool FirstFrame(const std::wstring &path, Frame *f) {
    ComPtr<IMFAttributes> attrs;
    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateAttributes(&attrs, 1)) || FAILED(attrs->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, TRUE)) ||
        FAILED(MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), &reader)))
        return false;
    reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
    ComPtr<IMFMediaType> want, got;
    MFCreateMediaType(&want);
    want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    want->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    if (FAILED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, want.Get())) ||
        FAILED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &got)))
        return false;
    UINT32 aw = 0, ah = 0;
    MFGetAttributeSize(got.Get(), MF_MT_FRAME_SIZE, &aw, &ah);
    if (aw < 2 || ah < 2 || aw > 8192 || ah > 8192) return false;
    UINT32 dw = aw, dh = ah;
    if (!Aperture(got.Get(), MF_MT_MINIMUM_DISPLAY_APERTURE, &dw, &dh)) Aperture(got.Get(), MF_MT_GEOMETRIC_APERTURE, &dw, &dh);
    f->allocW = (int)aw;
    f->allocH = (int)ah;
    f->displayW = (int)std::min(dw, aw);
    f->displayH = (int)std::min(dh, ah);

    for (int tries = 0; tries < 64; ++tries) {
        DWORD flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, &sample)) ||
            (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)))
            return false;
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> buffer;
        Nv12Lock lock;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || !lock.Lock(buffer.Get(), ah, (LONG)aw) ||
            lock.pitch() < (LONG)aw)
            return false;
        f->pitch = lock.pitch();
        f->fullRange = FullRange(reader.Get());
        f->luma.assign(lock.luma(), lock.luma() + (size_t)f->pitch * ah);
        f->chroma.assign(lock.chroma(), lock.chroma() + (size_t)f->pitch * (ah / 2));
        return true;
    }
    return false;
}

float Bilinear(const uint8_t *plane, int w, int h, LONG pitch, int channels, int c, float x, float y) {
    x = std::clamp(x - 0.5f, 0.0f, (float)(w - 1));
    y = std::clamp(y - 0.5f, 0.0f, (float)(h - 1));
    const int x0 = (int)x, y0 = (int)y, x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
    const float fx = x - (float)x0, fy = y - (float)y0;
    auto at = [&](int xx, int yy) { return (float)plane[(size_t)yy * pitch + (size_t)xx * channels + c]; };
    const float top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * fx;
    const float bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * fx;
    return (top + (bottom - top) * fy) / 255.0f;
}

// The window's picture at `width` x `height`, as the shader draws it: BT.709, limited or full range,
// black outside the video.
std::vector<uint8_t> Compose(const Frame &f, const layout::Mapping &m, int windowW, int windowH, int width,
                             int height) {
    std::vector<uint8_t> bgr((size_t)width * height * 3);
    const uint8_t *luma = f.luma.data();
    const uint8_t *chroma = f.chroma.data();
    const float uMax = (float)f.displayW / (float)f.allocW, vMax = (float)f.displayH / (float)f.allocH;
    const float kx = (float)windowW / (float)width, ky = (float)windowH / (float)height;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const float px = ((float)x + 0.5f) * kx, py = ((float)y + 0.5f) * ky;
            float u = px * m.scaleX + m.offsetX, v = py * m.scaleY + m.offsetY;
            uint8_t *out = &bgr[((size_t)y * width + x) * 3];
            if (u < 0 || v < 0 || u > 1 || v > 1) {
                out[0] = out[1] = out[2] = 0;
                continue;
            }
            u *= uMax;
            v *= vMax;
            const float lumaScale = f.fullRange ? 1.0f : 255.0f / 219.0f, lumaFloor = f.fullRange ? 0.0f : 16.0f / 255.0f;
            const float chromaScale = f.fullRange ? 1.0f : 255.0f / 224.0f;
            const float yy = (Bilinear(luma, f.allocW, f.allocH, f.pitch, 1, 0, u * f.allocW, v * f.allocH) - lumaFloor) *
                             lumaScale;
            const int cw = f.allocW / 2, ch = f.allocH / 2;
            const float cb = (Bilinear(chroma, cw, ch, f.pitch, 2, 0, u * cw, v * ch) - 128.0f / 255.0f) * chromaScale;
            const float cr = (Bilinear(chroma, cw, ch, f.pitch, 2, 1, u * cw, v * ch) - 128.0f / 255.0f) * chromaScale;
            const float rgb[3] = {yy + 1.5748f * cr, yy - 0.1873f * cb - 0.4681f * cr, yy + 1.8556f * cb};
            for (int i = 0; i < 3; ++i)
                out[2 - i] = (uint8_t)std::lround(std::clamp(rgb[i], 0.0f, 1.0f) * 255.0f);
        }
    }
    return bgr;
}

bool EncodePng(const std::vector<uint8_t> &bgr, int width, int height, std::vector<uint8_t> *png) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize((UINT)width, (UINT)height)) || FAILED(frame->SetPixelFormat(&format)) ||
        format != GUID_WICPixelFormat24bppBGR ||
        FAILED(frame->WritePixels((UINT)height, (UINT)width * 3, (UINT)bgr.size(), const_cast<BYTE *>(bgr.data()))) ||
        FAILED(frame->Commit()) || FAILED(encoder->Commit()))
        return false;
    HGLOBAL memory = nullptr;
    if (FAILED(GetHGlobalFromStream(stream.Get(), &memory))) return false;
    STATSTG stat{};
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME))) return false;
    const void *p = GlobalLock(memory);
    if (!p) return false;
    png->assign(static_cast<const uint8_t *>(p), static_cast<const uint8_t *>(p) + stat.cbSize.QuadPart);
    GlobalUnlock(memory);
    return true;
}

std::wstring ReadKey() {
    std::wstring why;
    std::vector<uint8_t> bytes;
    if (!animelogon::secure::IsTrusted(KeyPath(), &why) ||
        !animelogon::secure::ReadFileBytes(KeyPath(), &bytes, kMaxKeyBytes))
        return {};
    return animelogon::FromUtf8(std::string_view((const char *)bytes.data(), bytes.size()));
}

// The theme's brightness and blur on a picture of the wallpaper, B G R, as the logon screen draws
// them on a display of that size.
void Look(std::vector<uint8_t> *bgr, int width, int height, const plan::Wallpaper &wallpaper) {
    animelogon::ApplyBrightness(bgr->data(), bgr->size() / 3, 3, wallpaper.brightness);
    animelogon::blur::Apply(bgr->data(), width, height, 3, animelogon::blur::Sigma(wallpaper.blur, height));
}

bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) {
    std::vector<uint8_t> existing;
    std::wstring why;
    if (animelogon::secure::IsTrusted(path, &why) &&
        animelogon::secure::ReadFileBytes(path, &existing, 64 * 1024 * 1024) && existing == bytes)
        return true;
    return animelogon::secure::WriteBytes(path, bytes.data(), bytes.size()) == ERROR_SUCCESS;
}

// Whether signin.ini already hands the agent the picture with this key.
bool HandedOver(const std::wstring &key) {
    animelogon::signin::Want want;
    std::wstring why;
    return animelogon::signin::Load(&want, &why) && want.key == key && want.image == animelogon::signin::ImageFor(key) &&
           animelogon::secure::IsTrusted(want.image, &why);
}

// The pictures the agent no longer needs: all but the newest kKeep, never the one handed over.
void Prune(const std::wstring &keep) {
    struct Found {
        std::wstring path;
        ULONGLONG written;
    };
    std::vector<Found> found;
    WIN32_FIND_DATAW f{};
    const std::wstring dir = animelogon::signin::Dir();
    HANDLE h = FindFirstFileW((dir + L"\\*.png").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (f.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (wcsncmp(f.cFileName, kForComputer, wcslen(kForComputer)) == 0) continue;
        found.push_back({dir + L"\\" + f.cFileName, (ULONGLONG)f.ftLastWriteTime.dwHighDateTime << 32 | f.ftLastWriteTime.dwLowDateTime});
    } while (FindNextFileW(h, &f));
    FindClose(h);
    std::sort(found.begin(), found.end(), [](const Found &a, const Found &b) { return a.written > b.written; });
    for (size_t i = animelogon::signin::kKeep; i < found.size(); ++i)
        if (_wcsicmp(found[i].path.c_str(), keep.c_str()) != 0) DeleteFileW(found[i].path.c_str());
}

// When a file was last written, for a key: the still it is of is drawn over in place. Empty for one that is not there.
std::wstring Written(const std::wstring &path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return {};
    return animelogon::Format(L"%08lx%08lx", a.ftLastWriteTime.dwHighDateTime, a.ftLastWriteTime.dwLowDateTime);
}

// A key without when its still was written: two that are the same without are one picture at two moments.
constexpr const wchar_t *kWritten = L" written ";
std::wstring AtAnyMoment(std::wstring key) {
    const size_t at = key.find(kWritten);
    if (at != std::wstring::npos) key.erase(at, wcslen(kWritten) + 16);
    return key;
}

// Hands the agent the picture: its own file, named by its key, then signin.ini naming it.
bool HandOver(const std::wstring &key, const std::wstring &theme, const std::vector<uint8_t> &png) {
    const std::wstring dir = animelogon::signin::Dir(), image = animelogon::signin::ImageFor(key);
    std::wstring why;
    animelogon::signin::Want before;
    const bool had = animelogon::signin::Load(&before, &why);
    DWORD e = ERROR_SUCCESS;
    if (!animelogon::secure::IsTrustedDirectory(dir, &why)) e = animelogon::secure::SecureDirectory(dir);
    if (e == ERROR_SUCCESS && !Write(image, png)) e = ERROR_WRITE_FAULT;
    if (e == ERROR_SUCCESS) {
        const std::string text = animelogon::signin::Serialize({key, theme, image});
        e = animelogon::secure::WriteBytes(animelogon::signin::Path(), text.data(), text.size());
    }
    if (e != ERROR_SUCCESS) {
        ALOG(L"bake: the sign-in picture could not be handed over (%lu)", e);
        return false;
    }
    // The same scene as it looked earlier is of no more use, and would take the place of the pictures of the other
    // themes a list moves through.
    if (had && before.key != key && AtAnyMoment(before.key) == AtAnyMoment(key)) DeleteFileW(before.image.c_str());
    Prune(image);
    return true;
}

std::wstring NameOf(const std::wstring &path) { return path.substr(path.find_last_of(L'\\') + 1); }

bool IsImage(const plan::Wallpaper &w) {
    return w.source == plan::Source::Image || w.source == plan::Source::Scene || w.source == plan::Source::Plugin || w.source == plan::Source::Web;
}

// What the background is made from: two that would bake the same bytes have the same key. `steady` leaves out what
// moves on by itself while the theme and its values stay as they are: when a still of the moment was drawn, and which
// room a plugin's engine has queued.
std::wstring KeyOf(const plan::Display &primary, const plan::Wallpaper &wallpaper, bool steady) {
    const int windowW = primary.rect.right - primary.rect.left, windowH = primary.rect.bottom - primary.rect.top;
    const bool video = wallpaper.source == plan::Source::Video;
    const bool image = IsImage(wallpaper);
    // Where the wallpaper sits on the primary display, as it is drawn there. A fill around a focal
    // point other than the middle says so; one around the middle keeps the key it always had.
    const bool focused = wallpaper.fit == animelogon::Scaling::Fill && wallpaper.focus != animelogon::Focus{};
    const std::wstring fitted = std::wstring(animelogon::ToString(wallpaper.fit)) +
                                (focused ? L" focus " + animelogon::FocusText(wallpaper.focus) : std::wstring());
    const std::wstring placed =
        animelogon::Format(L"%s|%ld,%ld,%ld,%ld|%dx%d", fitted.c_str(),
                           primary.canvas.left - primary.rect.left, primary.canvas.top - primary.rect.top,
                           primary.canvas.right - primary.rect.left, primary.canvas.bottom - primary.rect.top, windowW,
                           windowH);
    // The theme's brightness is baked in, so that the sign-in background Windows shows before the
    // logon screen covers it, and the still the logon screen covers it with, are as dark as the
    // wallpaper that follows. It is in the key only below 1: a theme that keeps its wallpaper as
    // it is keeps the key, and the background, it always had.
    const float brightness = wallpaper.brightness;
    const bool darker = brightness < animelogon::kBrightness;
    std::wstring dimmed = darker ? animelogon::Format(L"|brightness %g", brightness) : std::wstring();
    // The blur likewise, at the size the background is baked: its sigma is that share of the
    // baked picture's height, as it is of the display's on the logon screen.
    const bool blurred = wallpaper.blur > 0.0f;
    if (blurred) dimmed += animelogon::Format(L"|blur %g", wallpaper.blur);
    // A scene or a web page drawn with its theme's values is another picture than its own still.bmp;
    // one that is not keeps the key it always had.
    const bool now = !wallpaper.momentStill.empty() && wallpaper.path == wallpaper.momentStill;
    const bool own = now || (!wallpaper.ownStill.empty() && wallpaper.path == wallpaper.ownStill);
    std::wstring file = own ? L" " + NameOf(wallpaper.path) : std::wstring();
    // One of the scene as it looks now is another picture each time it is drawn over.
    if (now && !steady) file += kWritten + Written(wallpaper.path);
    std::wstring drawn =
        wallpaper.source == plan::Source::Scene || wallpaper.source == plan::Source::Web ? file : std::wstring();
    // A plugin's still is its version's, and the room its engine queued (pluginstills.h): a newer
    // version, or another room, is baked again.
    if (wallpaper.source == plan::Source::Plugin) {
        if (own && steady) file = L" " + NameOf(animelogon::PluginStillPath(primary.themeId, wallpaper.id, wallpaper.pluginVersion, -1, wallpaper.values));
        drawn = L" plugin " + wallpaper.pluginVersion + file;
    }
    // A video's key is what it was before themes, so the same video keeps the same background.
    return (video ? animelogon::Format(L"%s|%s|%s", kVersion, wallpaper.id.c_str(), placed.c_str())
            : image ? animelogon::Format(L"%s|image %s%s|%s", kVersion, wallpaper.id.c_str(), drawn.c_str(), placed.c_str())
                    : std::wstring(L"default")) +
           dimmed;
}

}  // namespace

bool FirstFrameOn(const std::wstring &video, const RECT &canvas, const RECT &rect, animelogon::Scaling fit,
                  std::vector<uint8_t> *bgr, animelogon::Focus focus) {
    const int w = rect.right - rect.left, h = rect.bottom - rect.top;
    Frame f;
    if (w <= 0 || h <= 0 || !FirstFrame(video, &f)) return false;
    *bgr = Compose(f, layout::Map(f.displayW, f.displayH, canvas, rect, fit, focus), w, h, w, h);
    return true;
}

bool Refresh(const std::wstring &preview) {
    std::wstring why;
    const animelogon::Settings settings = animelogon::rotation::LoadShown(&why);
    const std::vector<animelogon::MonitorInfo> monitors = animelogon::EnumerateMonitors();
    // Every file the plan names was found administrators-only by LoadWallpaper.
    const plan::Plan plan = plan::Build(settings, monitors, animelogon::DiskStore());
    return !plan.displays.empty() && Of(plan.displays.front(), preview);  // EnumerateMonitors puts the primary first
}

bool Of(const plan::Display &primary, const std::wstring &preview) {
    static std::mutex one;
    std::lock_guard<std::mutex> hold(one);
    std::wstring why;
    // An HDR video's background is made from its still (plan::StillOf).
    const plan::Wallpaper wallpaper = plan::StillOf(primary.wallpaper);
    const int windowW = primary.rect.right - primary.rect.left, windowH = primary.rect.bottom - primary.rect.top;
    if (windowW <= 0 || windowH <= 0) return false;

    // With a theme whose wallpaper is "none" there is nothing to follow: the background stays
    // as it is.
    if (wallpaper.source == plan::Source::None) return false;
    const bool video = wallpaper.source == plan::Source::Video, image = IsImage(wallpaper);
    const bool plain = !(wallpaper.brightness < animelogon::kBrightness) && !(wallpaper.blur > 0.0f);
    const std::wstring key = KeyOf(primary, wallpaper, false);
    if (preview.empty() && key == ReadKey()) {
        if (HandedOver(key)) return false;
        // Baked before there was anything to hand the agent (or its picture went): the same bytes.
        std::vector<uint8_t> baked;
        if (!animelogon::secure::IsTrusted(animelogon::paths::BackgroundPath(), &why) ||
            !animelogon::secure::ReadFileBytes(animelogon::paths::BackgroundPath(), &baked, 64 * 1024 * 1024))
            return false;
        if (!HandOver(key, primary.themeId, baked)) return false;
        ALOG(L"bake: sign-in picture %s handed to the agent", key.c_str());
        return true;
    }

    std::vector<uint8_t> png;
    const float shrink = std::min(1.0f, (float)kMaxSide / (float)std::max(windowW, windowH));
    const int width = std::max(1, (int)std::lround(windowW * shrink)),
              height = std::max(1, (int)std::lround(windowH * shrink));
    if (video) {
        Frame f;
        if (!FirstFrame(wallpaper.path, &f)) {
            ALOG(L"bake: the first frame of %s could not be decoded", wallpaper.id.c_str());
            return false;
        }
        const layout::Mapping m = layout::Map(f.displayW, f.displayH, primary.canvas, primary.rect, wallpaper.fit, wallpaper.focus);
        std::vector<uint8_t> bgr = Compose(f, m, windowW, windowH, width, height);
        Look(&bgr, width, height, wallpaper);
        if (!EncodePng(bgr, width, height, &png)) {
            ALOG(L"bake: the background could not be encoded");
            return false;
        }
    } else if (image) {
        // The pixels themselves, placed by the fit: image.bmp is read as the overlay reads it,
        // without any decoder.
        picture::Image pixels;
        if (!picture::ReadImage(wallpaper.path, &pixels, &why)) {
            ALOG(L"bake: image %s could not be read: %s", wallpaper.id.c_str(), why.c_str());
            return false;
        }
        const layout::Mapping m = layout::Map(pixels.width, pixels.height, primary.canvas, primary.rect, wallpaper.fit, wallpaper.focus);
        std::vector<uint8_t> bgr = picture::Compose(pixels, m, windowW, windowH, width, height);
        Look(&bgr, width, height, wallpaper);
        if (!EncodePng(bgr, width, height, &png)) {
            ALOG(L"bake: the background could not be encoded");
            return false;
        }
    } else if (plain) {
        // The built-in wallpaper is exactly the background the installer writes, so a machine
        // that never chose another never has its background rewritten.
        png = animelogon::background::Render();
    } else {
        // Darkened or blurred, it is drawn afresh at the display's size, as the logon screen draws it.
        const std::vector<uint8_t> bgra = animelogon::background::Pixels(width, height);
        std::vector<uint8_t> bgr(bgra.size() / 4 * 3);
        for (size_t i = 0, j = 0; i + 3 < bgra.size(); i += 4, j += 3) {
            bgr[j] = bgra[i];
            bgr[j + 1] = bgra[i + 1];
            bgr[j + 2] = bgra[i + 2];
        }
        Look(&bgr, width, height, wallpaper);
        if (!EncodePng(bgr, width, height, &png)) {
            ALOG(L"bake: the background could not be encoded");
            return false;
        }
    }
    if (!preview.empty()) {
        HANDLE h = CreateFileW(preview.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wrote = 0;
        const bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, png.data(), (DWORD)png.size(), &wrote, nullptr) &&
                        wrote == png.size();
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        return ok;
    }
    if (!Write(animelogon::paths::BackgroundPath(), png)) {
        ALOG(L"bake: the background could not be written");
        return false;
    }
    // The key goes last: without it the next look bakes again.
    if (!HandOver(key, primary.themeId, png)) return false;
    const std::string keyBytes = animelogon::ToUtf8(key);
    animelogon::secure::WriteBytes(KeyPath(), keyBytes.data(), keyBytes.size());
    ALOG(L"bake: sign-in background is now %s (%zu bytes)", key.c_str(), png.size());
    return true;
}

std::wstring ForComputer(const plan::Display &primary) {
    const plan::Wallpaper wallpaper = plan::StillOf(primary.wallpaper);
    if (wallpaper.source == plan::Source::None) return {};
    const std::wstring steady = animelogon::signin::ImageFor(primary.themeId + L"|" + KeyOf(primary, wallpaper, true));
    const std::wstring image = animelogon::signin::Dir() + L"\\" + kForComputer + NameOf(steady);
    std::wstring why;
    if (animelogon::secure::IsTrusted(image, &why)) return image;
    // Made from the picture handed to the agent, once that is of the theme as it is now.
    const std::wstring key = KeyOf(primary, wallpaper, false);
    std::vector<uint8_t> png;
    if (!HandedOver(key) || !animelogon::secure::ReadFileBytes(animelogon::signin::ImageFor(key), &png, 64 * 1024 * 1024) || !Write(image, png)) return {};
    return image;
}

void KeepForComputer(const std::wstring &image) {
    WIN32_FIND_DATAW f{};
    const std::wstring dir = animelogon::signin::Dir() + L"\\";
    HANDLE h = FindFirstFileW((dir + kForComputer + L"*.png").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (_wcsicmp((dir + f.cFileName).c_str(), image.c_str()) != 0) DeleteFileW((dir + f.cFileName).c_str());
    } while (FindNextFileW(h, &f));
    FindClose(h);
}

}  // namespace bake
