#include "animelogon/audiocapture.h"

#include <audioclient.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>

#include "animelogon/log.h"
#include "animelogon/spectrum.h"

using Microsoft::WRL::ComPtr;

namespace animelogon {
namespace {

// A second at 32 kHz, a little less at higher rates: more than any analysis takes (16384 samples
// at most, spectrum::Analyzer::SizeFor).
constexpr size_t kRing = 32768;
constexpr REFERENCE_TIME kBuffer = 2000000;  // 200 ms, in 100 ns units
constexpr DWORD kPollMs = 10;
// No samples for this long means the device is playing nothing.
constexpr ULONGLONG kQuietMs = 30;
constexpr ULONGLONG kRetryMs = 3000;
// When the log says what was heard in the first seconds.
constexpr ULONGLONG kReportMs = 5000;
// At boot a USB device can take seconds to appear: the device asked for is waited for this long
// before the default is listened to instead (as the logon screen's AudioSystem waits to play).
constexpr ULONGLONG kDeviceWaitMs = 12000;

enum class Encoding { Float32, Int16, Int24, Int32, Unknown };

Encoding EncodingOf(const WAVEFORMATEX *format) {
    WORD tag = format->wFormatTag;
    if (tag == WAVE_FORMAT_EXTENSIBLE && format->cbSize >= 22) {
        const auto *x = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(format);
        if (x->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) tag = WAVE_FORMAT_IEEE_FLOAT;
        else if (x->SubFormat == KSDATAFORMAT_SUBTYPE_PCM) tag = WAVE_FORMAT_PCM;
    }
    if (tag == WAVE_FORMAT_IEEE_FLOAT && format->wBitsPerSample == 32) return Encoding::Float32;
    if (tag != WAVE_FORMAT_PCM) return Encoding::Unknown;
    switch (format->wBitsPerSample) {
    case 16: return Encoding::Int16;
    case 24: return Encoding::Int24;
    case 32: return Encoding::Int32;  // also 24 valid bits in a 32-bit container, high bits first
    default: return Encoding::Unknown;
    }
}

// The format's channel mask, 0 when it gives none.
uint32_t MaskOf(const WAVEFORMATEX *format) {
    if (format->wFormatTag != WAVE_FORMAT_EXTENSIBLE || format->cbSize < 22) return 0;
    return reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(format)->dwChannelMask;
}

// One channel, a frame's channels weighed by MonoWeights; and the first two apart, left and right (a
// mono device's one channel is both).
void Mix(const BYTE *data, UINT32 frames, const WAVEFORMATEX *format, Encoding encoding, const std::vector<float> &weights,
         std::vector<float> *out, std::vector<float> *left, std::vector<float> *right) {
    const UINT channels = std::max<UINT>(1, format->nChannels), bytes = format->wBitsPerSample / 8;
    out->resize(frames);
    left->resize(frames);
    right->resize(frames);
    for (UINT32 f = 0; f < frames; ++f) {
        float sum = 0.0f;
        for (UINT c = 0; c < channels; ++c) {
            const BYTE *at = data + ((size_t)f * channels + c) * bytes;
            float v = 0.0f;
            switch (encoding) {
            case Encoding::Float32: std::memcpy(&v, at, 4); break;
            case Encoding::Int16: v = (float)(int16_t)(at[0] | at[1] << 8) / 32768.0f; break;
            case Encoding::Int24: v = (float)((int32_t)((uint32_t)at[0] << 8 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 24) >> 8) / 8388608.0f; break;
            case Encoding::Int32: {
                int32_t i = 0;
                std::memcpy(&i, at, 4);
                v = (float)i / 2147483648.0f;
                break;
            }
            default: break;
            }
            sum += v * weights[c];
            if (c == 0) (*left)[f] = (*right)[f] = v;
            if (c == 1) (*right)[f] = v;
        }
        (*out)[f] = sum;
    }
}

}  // namespace

std::vector<float> MonoWeights(unsigned channels, uint32_t mask) {
    channels = std::max(1u, channels);
    if (channels == 1) return {1.0f};
    std::vector<float> weights(channels, 0.5f);
    // Where the low-frequency channel is: as many channels before it as the mask has speakers below it.
    int lfe = -1;
    if (mask & SPEAKER_LOW_FREQUENCY) {
        uint32_t below = mask & (SPEAKER_LOW_FREQUENCY - 1);
        lfe = 0;
        for (; below; below &= below - 1) ++lfe;
    } else if (!mask && channels >= 6) {
        lfe = 3;
    }
    if (lfe >= 0 && (unsigned)lfe < channels) weights[lfe] = 0.0f;
    return weights;
}

struct AudioCapture::Shared {
    std::atomic<bool> stop{false};
    std::function<std::wstring()> chooser;  // the device wanted, or none: the default
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::mutex lock;
    std::vector<float> ring = std::vector<float>(kRing, 0.0f);
    std::vector<float> left = std::vector<float>(kRing, 0.0f), right = std::vector<float>(kRing, 0.0f);  // the channels apart
    size_t write = 0, filled = 0;
    float rate = 0.0f;

    ~Shared() {
        if (done) CloseHandle(done);
    }
    // `samples` mixed, `l` and `r` apart; null: silence.
    void Push(const float *samples, const float *l, const float *r, size_t count) {
        std::lock_guard<std::mutex> hold(lock);
        for (size_t i = 0; i < count; ++i) {
            ring[write] = samples ? samples[i] : 0.0f;
            left[write] = l ? l[i] : 0.0f;
            right[write] = r ? r[i] : 0.0f;
            write = (write + 1) % kRing;
        }
        filled = std::min(kRing, filled + count);
    }
    // Waits up to `ms`, returning early (true) once asked to stop.
    bool Stopping(ULONGLONG ms) {
        for (const ULONGLONG until = GetTickCount64() + ms; !stop && GetTickCount64() < until;) Sleep(25);
        return stop;
    }
    void Listen();
};

void AudioCapture::Shared::Listen() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool failedBefore = false;
    std::vector<float> mono, heardLeft, heardRight;
    const ULONGLONG started = GetTickCount64();
    while (!stop) {
        // The device asked for, once it is there; else the default output.
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IMMDevice> device;
        const std::wstring wanted = chooser ? chooser() : std::wstring();
        const wchar_t *which = L"the default output";
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices));
        if (SUCCEEDED(hr) && !wanted.empty()) {
            DWORD state = 0;
            if (SUCCEEDED(devices->GetDevice(wanted.c_str(), &device)) && SUCCEEDED(device->GetState(&state)) &&
                state == DEVICE_STATE_ACTIVE) {
                which = L"the output asked for";
            } else {
                device.Reset();
                if (GetTickCount64() - started < kDeviceWaitMs) {
                    if (Stopping(250)) break;
                    continue;
                }
            }
        }
        if (SUCCEEDED(hr) && !device) hr = devices->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        ComPtr<IAudioClient> client;
        ComPtr<IAudioCaptureClient> capture;
        WAVEFORMATEX *format = nullptr;
        if (SUCCEEDED(hr)) hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(client.GetAddressOf()));
        if (SUCCEEDED(hr)) hr = client->GetMixFormat(&format);
        const Encoding encoding = format ? EncodingOf(format) : Encoding::Unknown;
        const std::vector<float> weights = format ? MonoWeights(format->nChannels, MaskOf(format)) : std::vector<float>{};
        if (SUCCEEDED(hr) && encoding == Encoding::Unknown) hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
        if (SUCCEEDED(hr)) hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, kBuffer, 0, format, nullptr);
        if (SUCCEEDED(hr)) hr = client->GetService(IID_PPV_ARGS(&capture));
        if (SUCCEEDED(hr)) hr = client->Start();
        if (FAILED(hr)) {
            if (!failedBefore) ALOG(L"spectrum: the output device cannot be listened to (0x%08X) -- trying again", hr);
            failedBefore = true;
            if (format) CoTaskMemFree(format);
            if (Stopping(kRetryMs)) break;
            continue;
        }
        {
            std::lock_guard<std::mutex> hold(lock);
            rate = (float)format->nSamplesPerSec;
            filled = 0;
        }
        ALOG(L"spectrum: listening to %s (%lu Hz, %u channel(s))", which, format->nSamplesPerSec, format->nChannels);
        failedBefore = false;
        ULONGLONG heard = GetTickCount64();
        // What was heard, for the log: a line a few seconds in, and one when listening ends.
        const ULONGLONG opened = heard;
        size_t packets = 0, silent = 0;
        float loudest = 0.0f;
        bool reported = false;
        auto report = [&](const wchar_t *when) {
            // Windows hands a loopback only silence on the logon screen while nobody is signed in,
            // however loud the device plays (packets "marked silent"); this line says so.
            ALOG(L"spectrum: %s, %zu packet(s) of samples (%zu marked silent), the loudest %.0f dBFS", when, packets, silent,
                 loudest > 0.0f ? 20.0f * std::log10(loudest) : -999.0f);
        };
        while (!stop) {
            Sleep(kPollMs);
            UINT32 packet = 0;
            bool got = false;
            hr = capture->GetNextPacketSize(&packet);
            while (SUCCEEDED(hr) && packet) {
                BYTE *data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                if (FAILED(hr)) break;
                ++packets;
                if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                    ++silent;
                    Push(nullptr, nullptr, nullptr, frames);
                } else {
                    Mix(data, frames, format, encoding, weights, &mono, &heardLeft, &heardRight);
                    for (float v : mono) loudest = std::max(loudest, std::fabs(v));
                    Push(mono.data(), heardLeft.data(), heardRight.data(), mono.size());
                }
                capture->ReleaseBuffer(frames);
                got = true;
                hr = capture->GetNextPacketSize(&packet);
            }
            if (FAILED(hr)) {  // the device went away, or changed its format: open it afresh
                ALOG(L"spectrum: the output device stopped (0x%08X)", hr);
                break;
            }
            const ULONGLONG now = GetTickCount64();
            if (got) {
                heard = now;
            } else if (now - heard > kQuietMs) {
                Push(nullptr, nullptr, nullptr, std::min<size_t>(kRing, (size_t)((now - heard) * format->nSamplesPerSec / 1000)));
                heard = now;
            }
            if (!reported && now - opened > kReportMs) {
                report(L"in the first seconds");
                reported = true;
            }
        }
        report(stop ? L"done" : L"until the device stopped");
        client->Stop();
        CoTaskMemFree(format);
        if (!stop && Stopping(500)) break;
    }
    if (com == S_OK || com == S_FALSE) CoUninitialize();
    SetEvent(done);
}

void AudioCapture::Start(std::function<std::wstring()> device) {
    Stop();
    auto shared = std::make_shared<Shared>();
    shared->chooser = std::move(device);
    shared_ = shared;
    std::thread([shared] { shared->Listen(); }).detach();
}

void AudioCapture::Stop() {
    if (!shared_) return;
    shared_->stop = true;
    if (shared_->done && WaitForSingleObject(shared_->done, 1000) != WAIT_OBJECT_0)
        ALOG(L"spectrum: the output device is slow to let go -- leaving it to finish on its own");
    shared_.reset();
}

bool AudioCapture::Latest(std::vector<float> *samples, float *rate) {
    if (!shared_) return false;
    std::lock_guard<std::mutex> hold(shared_->lock);
    if (shared_->rate <= 0.0f) return false;
    const size_t count = std::min(spectrum::Analyzer::SizeFor(shared_->rate), shared_->filled);
    samples->resize(count);
    const size_t start = (shared_->write + kRing - count) % kRing;
    for (size_t i = 0; i < count; ++i) (*samples)[i] = shared_->ring[(start + i) % kRing];
    *rate = shared_->rate;
    return true;
}

bool AudioCapture::Channels(size_t count, std::vector<float> *left, std::vector<float> *right, float *rate) {
    if (!shared_) return false;
    std::lock_guard<std::mutex> hold(shared_->lock);
    if (shared_->rate <= 0.0f) return false;
    count = std::min({count, shared_->filled, kRing});
    left->resize(count);
    right->resize(count);
    const size_t start = (shared_->write + kRing - count) % kRing;
    for (size_t i = 0; i < count; ++i) {
        (*left)[i] = shared_->left[(start + i) % kRing];
        (*right)[i] = shared_->right[(start + i) % kRing];
    }
    *rate = shared_->rate;
    return true;
}

}  // namespace animelogon
