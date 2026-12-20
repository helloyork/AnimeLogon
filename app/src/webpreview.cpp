#include "webpreview.h"

#include <windows.h>
#include <dxgi.h>

#include <xaudio2.h>

#include <algorithm>
#include <atomic>
#include <system_error>
#include <thread>

#include "animelogon/bitmap.h"
#include "animelogon/gpu.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "staging.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;
namespace ws = animelogon::websettings;

namespace app {

namespace {

// How long web.exe's main thread may stay silent: Chromium's first start on a machine takes a while.
constexpr unsigned kHeartbeatMs = 5000;
// How long the page has to draw its first frame before the preview shows the still instead.
constexpr unsigned long long kFirstFrameMs = 20000;

// The page's sound goes out in pieces of 20 ms, at most kBuffers - 1 of them waiting to play.
constexpr size_t kMostFrames = 48000 * 2;  // taken from web.exe in one turn
constexpr size_t kChunkFrames = 960;
constexpr int kBuffers = 16;
// Chromium hands the sound over in bursts, up to 80 ms apart while the page starts: after the queue
// has run dry -- and before the first piece -- a tenth of a second's worth is gathered first, so that
// the gaps between bursts are not heard as crackles. What is queued and what waits are held to
// kLatency together, the oldest let go, so that the sound never falls behind the page for good. The
// logon screen feeds it the same way (overlay/src/audio.cpp FeedStream).
constexpr size_t kCushion = 4800;
constexpr size_t kLatency = 14400;

}  // namespace

// The page's sound on its way out: XAudio2 on the default device, fed by a thread of its own with
// what web.exe has played since it last looked, as the logon screen's audio system is fed
// (overlay/src/audio.h PlayStream). Chromium mixes at 48 kHz; anything else is dropped.
struct WebPreview::Sound {
    ComPtr<IXAudio2> engine;
    IXAudio2MasteringVoice *master = nullptr;
    IXAudio2SourceVoice *voice = nullptr;
    std::thread thread;
    std::atomic<bool> stop{false};
    float volume = 0;

    ~Sound() {
        stop = true;
        if (thread.joinable()) thread.join();
        if (voice) voice->DestroyVoice();
        if (master) master->DestroyVoice();
    }
};

WebPreview::WebPreview() = default;
WebPreview::~WebPreview() { Close(); }

void WebPreview::ForgetRemoved() {
    // Nothing is taken for removed while the library cannot be seen at all.
    if (GetFileAttributesW(WallpapersDir().c_str()) == INVALID_FILE_ATTRIBUTES) return;
    const std::wstring dir = UserPageStorageDir();
    WIN32_FIND_DATAW f{};
    const HANDLE h = FindFirstFileW((dir + L"\\*.json").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> gone;
    do {
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::wstring name = f.cFileName;
        const std::wstring id = name.size() > 5 ? name.substr(0, name.size() - 5) : std::wstring();
        if (!IsWallpaperId(id) || GetFileAttributesW(WallpaperDir(id).c_str()) == INVALID_FILE_ATTRIBUTES)
            gone.push_back(dir + L"\\" + name);
    } while (FindNextFileW(h, &f));
    FindClose(h);
    for (const std::wstring &path : gone) DeleteFileW(path.c_str());
    if (!gone.empty()) ALOG(L"web: forgot what %zu removed wallpaper(s) stored in previews", gone.size());
}

bool WebPreview::Hear(float volume, std::wstring *why) {
    if (volume <= 0 || !host_ || failed_) {
        Quiet();
        return true;
    }
    if (sound_) {
        if (sound_->volume != volume) sound_->voice->SetVolume(sound_->volume = volume);
        return true;
    }
    auto sound = std::make_unique<Sound>();
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 2;
    format.nSamplesPerSec = 48000;
    format.wBitsPerSample = 32;
    format.nBlockAlign = format.nChannels * format.wBitsPerSample / 8;
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
    // From System32 only, as the greeting's player takes it (greeting.cpp); it stays loaded.
    HMODULE dll = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using CreateFn = HRESULT(WINAPI *)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR);
    const auto create = dll ? reinterpret_cast<CreateFn>(GetProcAddress(dll, "XAudio2Create")) : nullptr;
    if (!create || FAILED(create(&sound->engine, 0, XAUDIO2_DEFAULT_PROCESSOR)) || FAILED(sound->engine->CreateMasteringVoice(&sound->master)) ||
        FAILED(sound->engine->CreateSourceVoice(&sound->voice, &format)) || FAILED(sound->voice->SetVolume(volume)) ||
        FAILED(sound->voice->Start()))
        return *why = L"no sound output", false;
    sound->volume = volume;
    // From now on: what the page played while nobody listened, up to its ring's length, would keep
    // its sound that much behind its picture.
    host_->Discard();
    web::Host *host = host_.get();
    Sound *s = sound.get();
    sound->thread = std::thread([host, s] {
        std::vector<float> buffers[kBuffers], waiting, in(kChunkFrames * 2);
        int next = 0;
        while (!s->stop) {
            if (host->Rate() != 48000) {
                host->Discard();
                waiting.clear();
            } else {
                // No more than two seconds at once: how much there is is web.exe's word (audio.cpp's FeedStream).
                for (size_t n, left = kMostFrames; left && (n = host->Audio(in.data(), std::min(left, kChunkFrames))) > 0; left -= std::min(left, n))
                    waiting.insert(waiting.end(), in.begin(), in.begin() + n * 2);
            }
            XAUDIO2_VOICE_STATE state{};
            s->voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            size_t queued = 0;
            for (UINT32 i = 1; i <= state.BuffersQueued && i < (UINT32)kBuffers; ++i)
                queued += buffers[(next + kBuffers - i) % kBuffers].size() / 2;
            const size_t room = queued < kLatency ? kLatency - queued : 0;
            if (waiting.size() > room * 2) waiting.erase(waiting.begin(), waiting.end() - room * 2);
            const bool gathering = state.BuffersQueued == 0 && waiting.size() < kCushion * 2;
            for (UINT32 n = state.BuffersQueued; !gathering && !waiting.empty() && n + 1 < (UINT32)kBuffers; ++n) {
                const size_t frames = std::min(waiting.size() / 2, kChunkFrames);
                std::vector<float> &b = buffers[next];
                b.assign(waiting.begin(), waiting.begin() + frames * 2);
                waiting.erase(waiting.begin(), waiting.begin() + frames * 2);
                XAUDIO2_BUFFER buffer{};
                buffer.AudioBytes = (UINT32)(frames * 2 * sizeof(float));
                buffer.pAudioData = (const BYTE *)b.data();
                if (FAILED(s->voice->SubmitSourceBuffer(&buffer))) break;
                next = (next + 1) % kBuffers;
            }
            Sleep(10);
        }
    });
    sound_ = std::move(sound);
    return true;
}

// Stops the page's sound; the thread that fed it is gone before this returns, so web.exe's host may go.
void WebPreview::Quiet() { sound_.reset(); }

bool WebPreview::Listens() const { return host_ && !failed_ && host_->Listens(); }

void WebPreview::SetMedia(const std::string &json) {
    if (host_) host_->SetMedia(json);
}

bool WebPreview::Still(std::vector<uint8_t> *bitmap, std::wstring *why) const {
    if (!host_ || failed_ || host_->Frames() <= 0) return false;
    *bitmap = host_->Bitmap(why);
    return !bitmap->empty();
}

void WebPreview::SetPaused(bool paused) {
    if (!host_) return;
    // Asked again while paused, it lets the page be frozen once it has been for long enough.
    if (paused && paused_) host_->Tend(GetTickCount64());
    if (paused == paused_) return;
    paused_ = paused;
    host_->SetPaused(paused);
    if (paused) Quiet();
}

void WebPreview::Listen(const float *left, const float *right, size_t count, float rate) {
    float levels[web::kSpectrumBands];
    if (Listens() && hearing_.Hear(left, right, count, rate, GetTickCount64(), levels)) host_->Spectrum(levels);
}

bool WebPreview::Open(const WallpaperInfo &wallpaper, const ws::Document &document, const ws::Values &values, int width,
                      int height, float scale, std::wstring *why) {
    Close();
    if (wallpaper.kind != WallpaperKind::Web || wallpaper.webPakPath.empty()) return *why = L"not a web wallpaper", false;
    web::Options options;
    options.pak = wallpaper.webPakPath;
    options.page = ToUtf8(wallpaper.webEntry);
    options.properties = ws::Properties(document, values, web::PageFileUrl);
    options.files = web::PageFiles(document, values);
    options.width = width;
    options.height = height;
    options.scale = scale;
    options.fps = kFps;
    const i18n::Lang lang = i18n::Current();
    options.locale = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant ? web::kChinese : web::kEnglish;
    options.language = web::PageLanguage(lang);
    document_ = document;
    values_ = startedValues_ = values;
    files_ = options.files;
    width_ = width;
    height_ = height;
    scale_ = scale;
    started_ = GetTickCount64();
    sent_ = -1;
    down_ = inside_ = failed_ = false;
    // The device, the directory and web.exe are made on a thread of its own: together they held the
    // window for some 30 to 50 ms, more on a busy computer.
    auto opening = std::make_shared<Opening>();
    auto start = [opening, options, storagePath = UserPageStoragePath(wallpaper.id)]() mutable {
        ComPtr<ID3D11Device> device;
        std::unique_ptr<web::PageStorage> storage;
        std::unique_ptr<web::Host> host;
        std::wstring scratch, why;
        // A device of its own, as the import's trial has, on the graphics card the lock screen draws on
        // (gpu.h), else Windows' default: Windows' software device cannot share textures with the sandbox.
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC description{};
        if (FAILED(animelogon::gpu::DeviceForThisPerson(false, device.ReleaseAndGetAddressOf()))) {
            why = L"no graphics device";
        } else if (FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&description)) ||
                   (description.VendorId == 0x1414 && description.DeviceId == 0x8c)) {
            why = L"only the Basic Render Driver";
        } else if ((scratch = staging::NewImportDir(true)).empty()) {
            // The run's own directory, on the install drive where there is room for it there, as the import's.
            why = L"no directory to run in";
        } else {
            options.scratch = scratch;
            // What the page stored in this account's previews before: the lock screen keeps its own.
            storage = std::make_unique<web::PageStorage>(storagePath, false);
            options.storage = storage->Load();
            host = std::make_unique<web::Host>();
            if (!host->Start(device.Get(), options, &why)) host.reset();
        }
        if (!host) {
            if (why.empty()) why = L"web.exe could not be started";
            storage.reset();
            device.Reset();
            if (!scratch.empty()) secure::RemoveTree(scratch);
            scratch.clear();
        }
        std::unique_lock<std::mutex> hold(opening->mutex);
        if (opening->abandoned) {
            hold.unlock();
            End(std::move(host), std::move(storage), std::move(device), std::move(scratch));
            return;
        }
        opening->device = std::move(device);
        opening->host = std::move(host);
        opening->storage = std::move(storage);
        opening->scratch = std::move(scratch);
        opening->why = std::move(why);
        opening->done = true;
    };
    opening_ = opening;
    try {
        std::thread(start).detach();
    } catch (const std::system_error &) {
        start();
    }
    Settle();
    return true;
}

void WebPreview::Settle() {
    if (!opening_) return;
    {
        std::lock_guard<std::mutex> hold(opening_->mutex);
        if (!opening_->done) return;
        device_ = std::move(opening_->device);
        host_ = std::move(opening_->host);
        storage_ = std::move(opening_->storage);
        scratch_ = std::move(opening_->scratch);
        why_ = std::move(opening_->why);
    }
    opening_.reset();
    if (!host_) {
        failed_ = true;
        return;
    }
    // Values given while it started, which it was not started with.
    Give(startedValues_, values_);
}

void WebPreview::End(std::unique_ptr<web::Host> host, std::unique_ptr<web::PageStorage> storage, ComPtr<ID3D11Device> device,
                     std::wstring scratch) {
    if (!host && scratch.empty()) return;
    // Ending web.exe waits for its processes; the window does not. What the page stored as it closed
    // is kept.
    std::thread([host = std::move(host), storage = std::move(storage), device = std::move(device),
                 scratch = std::move(scratch)]() mutable {
        if (host) host->Stop();
        if (host && storage) storage->Tend(*host, GetTickCount64());
        storage.reset();
        host.reset();
        device.Reset();
        if (!scratch.empty()) secure::RemoveTree(scratch);
    }).detach();
}

void WebPreview::Close() {
    Quiet();
    hearing_ = web::Hearing();  // a page opened next hears from silence up
    paused_ = false;
    // One still starting is ended by its thread once it has, or here if it already has.
    if (opening_) {
        std::lock_guard<std::mutex> hold(opening_->mutex);
        opening_->abandoned = true;
        if (opening_->done)
            End(std::move(opening_->host), std::move(opening_->storage), std::move(opening_->device), std::move(opening_->scratch));
    }
    opening_.reset();
    End(std::move(host_), std::move(storage_), std::move(device_), std::move(scratch_));
    host_.reset();
    storage_.reset();
    device_.Reset();
    scratch_.clear();
}

void WebPreview::Give(const ws::Values &was, const ws::Values &now) {
    if (!host_ || was == now) return;
    // Only the properties whose value changed, as Wallpaper Engine gives a page a change.
    ws::Document changed;
    for (const ws::Setting &s : document_.settings)
        if (s.kind != ws::Kind::Note && ws::ValueOf(s, now) != ws::ValueOf(s, was)) changed.settings.push_back(s);
    if (!changed.settings.empty()) host_->SetProperties(ws::Properties(changed, now, web::PageFileUrl));
}

bool WebPreview::SetValues(const ws::Values &values) {
    Settle();
    if ((!host_ && !opening_) || values == values_) return true;
    if (web::PageFiles(document_, values) != files_) return false;
    // While web.exe starts, the values are kept, and given once it has (Settle).
    if (host_) Give(values_, values);
    values_ = values;
    return true;
}

void WebPreview::Point(float x, float y, bool down) {
    if (!host_ || failed_) return;
    if (x < 0 || y < 0 || x > 1 || y > 1) {
        if (down_) host_->Pointer(web::kPointerUp, -1, -1);
        if (inside_) host_->Pointer(web::kPointerLeave, 0, 0);
        inside_ = down_ = false;
        return;
    }
    const float cx = x * width_ / scale_, cy = y * height_ / scale_;
    inside_ = true;
    host_->Pointer(web::kPointerMove, cx, cy);
    if (down != down_) host_->Pointer(down ? web::kPointerDown : web::kPointerUp, cx, cy);
    down_ = down;
}

bool WebPreview::Frame(std::vector<uint8_t> *bitmap, bool *fresh, std::wstring *why) {
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;
    if (!Pixels(&pixels, &width, &height, fresh, why)) return false;
    if (*fresh) *bitmap = bitmap::Build(width, height, pixels.data(), pixels.size());
    return !*fresh || !bitmap->empty();
}

bool WebPreview::Pixels(std::vector<uint8_t> *bgra, int *width, int *height, bool *fresh, std::wstring *why) {
    *fresh = false;
    Settle();
    if (!host_ || failed_) return false;
    host_->Poll();
    if (storage_) storage_->Tend(*host_, GetTickCount64());
    const LONG frames = host_->Frames();
    if (frames <= 0) return false;
    if (frames == sent_) return true;
    if (!host_->Pixels(bgra, why)) return false;
    *width = host_->width();
    *height = host_->height();
    sent_ = frames;
    *fresh = true;
    return true;
}

bool WebPreview::Failed(std::wstring *why) {
    Settle();
    if (failed_) return *why = why_, true;
    // Still starting: the first frame's time counts from Open.
    if (opening_) return false;
    if (!host_) return *why = L"web.exe is not running", true;
    std::wstring said;
    if (host_->Failed(&said, kHeartbeatMs) != web::Failure::None) {
        failed_ = true;
    } else if (!host_->Drawing() && GetTickCount64() - started_ > kFirstFrameMs) {
        failed_ = true;
        said = L"the page drew nothing in time";
    }
    if (failed_) why_ = *why = said;
    return failed_;
}

std::vector<float> WebPreview::Regions() const {
    std::vector<float> out;
    if (!host_ || width_ <= 0 || height_ <= 0) return out;
    for (const web::Region &r : host_->Regions()) {
        out.push_back(r.x * scale_ / width_);
        out.push_back(r.y * scale_ / height_);
        out.push_back((r.x + r.width) * scale_ / width_);
        out.push_back((r.y + r.height) * scale_ / height_);
    }
    return out;
}

}  // namespace app
