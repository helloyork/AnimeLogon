#include "greeting.h"

#include <windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <wtsapi32.h>
#include <xaudio2.h>

#include <algorithm>
#include <string>
#include <vector>

#include "animelogon/draw.h"
#include "animelogon/greeting.h"
#include "animelogon/log.h"
#include "animelogon/monitors.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/rotation.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/shown.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "arrival.h"

using Microsoft::WRL::ComPtr;

namespace app {
namespace {

constexpr DWORD kLookMs = 250;
// After a sign-in, how long the greeting waits for the taskbar, which comes up with the desktop.
constexpr ULONGLONG kShellWaitMs = 20000;
// The longest sound a greeting plays to its end: the library keeps longer files (files.h) for other uses.
constexpr size_t kMaxPlayBytes = 44 + (size_t)(10 * 60) * 48000 * 4;

// The session's state: whether it is locked and when it was signed in to (UTC FILETIME ticks). False
// when Windows will not say. (Windows 7 reported the lock the other way round; AnimeLogon needs 10.)
bool SessionState(bool *locked, uint64_t *signedInAt) {
    LPWSTR buffer = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, &buffer, &bytes) ||
        !buffer)
        return false;
    const auto *info = reinterpret_cast<const WTSINFOEXW *>(buffer);
    bool ok = bytes >= sizeof(WTSINFOEXW) && info->Level == 1;
    if (ok) {
        const LONG flags = info->Data.WTSInfoExLevel1.SessionFlags;
        ok = flags == WTS_SESSIONSTATE_LOCK || flags == WTS_SESSIONSTATE_UNLOCK;
        *locked = flags == WTS_SESSIONSTATE_LOCK;
        *signedInAt = (uint64_t)info->Data.WTSInfoExLevel1.LogonTime.QuadPart;
    }
    WTSFreeMemory(buffer);
    return ok;
}

bool Locked() {
    bool locked = false;
    uint64_t at = 0;
    return SessionState(&locked, &at) && locked;
}

// What the agent remembers of earlier greetings (arrival.h Memory), beside agent.log.
std::wstring MemoryPath() { return animelogon::paths::UserDataDir() + L"\\greeting.txt"; }

arrival::Memory ReadMemory() {
    std::vector<uint8_t> bytes;
    if (!animelogon::secure::ReadFileBytes(MemoryPath(), &bytes, 256 * 1024)) return {};
    return arrival::Memory::Parse(animelogon::FromUtf8(std::string_view((const char *)bytes.data(), bytes.size())));
}

void WriteMemory(const arrival::Memory &m) {
    const std::string text = animelogon::ToUtf8(m.Serialize());
    HANDLE f = CreateFileW(MemoryPath().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(f, text.data(), (DWORD)text.size(), &wrote, nullptr);
    CloseHandle(f);
}

// The theme the logon screen shows now, on the primary display.
std::wstring ThemeOnScreen() {
    const animelogon::Settings settings = animelogon::rotation::LoadShown();
    std::wstring primary;
    for (const animelogon::MonitorInfo &m : animelogon::EnumerateMonitors())
        if (m.primary) primary = m.key;
    return animelogon::ResolveTheme(settings, primary).themeId;
}

// When the machine started, in UTC FILETIME ticks.
uint64_t StartedAt() { return animelogon::rotation::Now() - GetTickCount64() * 10000ull; }

// The output the settings name when it is there, else the person's default; its id in `id`, empty
// for the default.
ComPtr<IMMDevice> Output(const std::wstring &chosen, std::wstring *id) {
    ComPtr<IMMDeviceEnumerator> en;
    ComPtr<IMMDevice> device;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return nullptr;
    DWORD state = 0;
    if (!chosen.empty() && SUCCEEDED(en->GetDevice(chosen.c_str(), &device)) && SUCCEEDED(device->GetState(&state)) &&
        state == DEVICE_STATE_ACTIVE) {
        *id = chosen;
        return device;
    }
    id->clear();
    device.Reset();
    en->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    return device;
}

// Why nothing would be heard on `device` now, or nothing: Windows has it muted or at zero. Another
// program's sound is no reason: the greeting plays over it.
std::wstring Silent(IMMDevice *device) {
    ComPtr<IAudioEndpointVolume> volume;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &volume))) {
        BOOL muted = FALSE;
        float level = 1.0f;
        if (SUCCEEDED(volume->GetMute(&muted)) && muted) return L"Windows has the output muted";
        if (SUCCEEDED(volume->GetMasterVolumeLevelScalar(&level)) && level <= 0.0f) return L"Windows has the output at zero";
    }
    return {};
}

// Plays a sound the library keeps (48 kHz 16-bit stereo PCM) once at `gain`, to its end, or until the
// agent stops or the session locks again.
bool Play(const std::wstring &wav, float gain, const std::wstring &deviceId, const std::atomic<bool> &stop, std::wstring *why) {
    std::vector<uint8_t> bytes;
    std::wstring reason;
    if (!animelogon::secure::IsTrusted(wav, &reason)) return *why = wav + L" " + reason, false;
    if (!animelogon::secure::ReadFileBytes(wav, &bytes, kMaxPlayBytes) ||
        !animelogon::IsCanonicalWav(bytes.data(), bytes.size(), bytes.size()))
        return *why = wav + L" is not a sound the library keeps, or is too long to greet with", false;
    HMODULE dll = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return *why = L"XAudio2 is not available", false;
    using CreateFn = HRESULT(WINAPI *)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR);
    const auto create = reinterpret_cast<CreateFn>(GetProcAddress(dll, "XAudio2Create"));
    IXAudio2 *engine = nullptr;
    IXAudio2MasteringVoice *master = nullptr;
    IXAudio2SourceVoice *voice = nullptr;
    HRESULT hr = create ? create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR) : E_NOINTERFACE;
    if (SUCCEEDED(hr))
        hr = engine->CreateMasteringVoice(&master, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0,
                                          deviceId.empty() ? nullptr : deviceId.c_str(), nullptr, AudioCategory_SoundEffects);
    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 48000;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = 48000 * 4;
    if (SUCCEEDED(hr)) hr = engine->CreateSourceVoice(&voice, &wfx);
    XAUDIO2_BUFFER buffer{};
    buffer.Flags = XAUDIO2_END_OF_STREAM;
    buffer.AudioBytes = (UINT32)(bytes.size() - animelogon::kWavHeaderBytes);
    buffer.pAudioData = bytes.data() + animelogon::kWavHeaderBytes;
    if (SUCCEEDED(hr)) hr = voice->SetVolume(gain);
    if (SUCCEEDED(hr)) hr = voice->SubmitSourceBuffer(&buffer);
    if (SUCCEEDED(hr)) hr = voice->Start(0);
    bool played = SUCCEEDED(hr);
    if (played) {
        // To the end of the sound, a second more at most.
        const ULONGLONG until = GetTickCount64() + buffer.AudioBytes / (48000ull * 4 / 1000) + 1000;
        for (;;) {
            XAUDIO2_VOICE_STATE st{};
            voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            if (!st.BuffersQueued || GetTickCount64() > until) break;
            if (stop || Locked()) {
                *why = L"the session locked again";
                played = false;
                break;
            }
            Sleep(50);
        }
    } else {
        *why = animelogon::Format(L"the sound could not start (0x%08X)", (unsigned)hr);
    }
    if (voice) voice->DestroyVoice();
    if (master) master->DestroyVoice();
    if (engine) engine->Release();
    FreeLibrary(dll);
    return played;
}

// The person has just reached their desktop: plays one of the greeting's sounds of the theme they came
// from, drawn so that it is never the one played last time for that theme.
void Arrived(arrival::Reached how, DWORD session, uint64_t lockedAt, uint64_t signedInAt, const std::atomic<bool> &stop) {
    const wchar_t *came = how == arrival::Reached::Unlocked ? L"unlocking" : L"signing in";
    arrival::Memory memory = ReadMemory();
    if (how == arrival::Reached::SignedIn) {
        // The agent started again soon after the same sign-in: it was greeted already.
        if (memory.signedIn == signedInAt) return;
        memory.signedIn = signedInAt;
        WriteMemory(memory);
    }
    // The theme of the logon screen the person came from: shown.ini's when it is that screen, else the
    // one on the logon screen now.
    animelogon::shown::Shown shown;
    const bool noted = animelogon::shown::Load(&shown) &&
                       arrival::CameFrom(how, shown.session, shown.at, session, lockedAt, signedInAt, StartedAt());
    const std::wstring theme = noted ? shown.theme : ThemeOnScreen();
    const animelogon::Settings settings = animelogon::LoadSettings(false);
    if (animelogon::GreetingGain(settings.audio, 1.0) <= 0.0f) {
        ALOG(L"greeting: the desktop is up after %s; sound or greetings are switched off in the settings", came);
        return;
    }
    const animelogon::greeting::Greeting g = animelogon::greeting::ForTheme(settings, theme);
    if (!g.Plays()) {
        ALOG(L"greeting: the desktop is up after %s; theme %s's greeting is %s", came, theme.c_str(),
             g.on ? L"on but has no sound" : L"off");
        return;
    }
    const float gain = animelogon::GreetingGain(settings.audio, g.volume);
    if (gain <= 0.0f) {
        ALOG(L"greeting: theme %s's greeting is at volume 0", theme.c_str());
        return;
    }
    // One of its sounds, at random and never the one played the time before (draw.h).
    std::vector<std::wstring> refs;
    for (const auto &s : g.sounds) refs.push_back(s.ref);
    arrival::Memory::Draws &draws = memory.themes[theme];
    animelogon::draw::Source source = animelogon::draw::Source::Fresh();
    const std::wstring ref = animelogon::draw::FromBag(refs, &draws.bag, draws.last, source);
    draws.last = ref;
    WriteMemory(memory);
    const auto sound = std::find_if(g.sounds.begin(), g.sounds.end(), [&](const auto &s) { return s.ref == ref; });
    // After a sign-in the desktop comes up some seconds later than the session: the taskbar says when.
    if (how == arrival::Reached::SignedIn) {
        const ULONGLONG until = GetTickCount64() + kShellWaitMs;
        while (!FindWindowW(L"Shell_TrayWnd", nullptr) && GetTickCount64() < until && !stop) Sleep(200);
    }
    std::wstring deviceId;
    const ComPtr<IMMDevice> device = Output(settings.audio.device, &deviceId);
    if (!device) {
        ALOG(L"greeting: there is no output device");
        return;
    }
    const std::wstring silent = Silent(device.Get());
    if (!silent.empty()) {
        ALOG(L"greeting: theme %s's greeting is not played: %s", theme.c_str(), silent.c_str());
        return;
    }
    ALOG(L"greeting: after %s, plays theme %s's %s (%s, %zu to draw from) at %.3f (AnimeLogon %d%% x greetings %d%% x the theme's %.2f)%s",
         came, theme.c_str(), sound->label.c_str(), noted ? L"the logon screen's theme" : L"the theme on the logon screen now",
         refs.size(), gain, settings.audio.volume, settings.audio.greeting.volume, g.volume,
         deviceId.empty() ? L"" : L" on the output chosen in the settings");
    std::wstring why;
    if (!Play(sound->path, gain, deviceId, stop, &why)) ALOG(L"greeting: stopped: %s", why.c_str());
}

}  // namespace

Greeter::~Greeter() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void Greeter::Start() {
    if (thread_.joinable()) return;
    thread_ = std::thread([this] { Run(); });
}

void Greeter::Run() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    arrival::Rule rule;
    bool said = false;
    while (!stop_) {
        bool locked = false;
        uint64_t signedInAt = 0;
        if (SessionState(&locked, &signedInAt)) {
            const arrival::Reached reached = rule.Look(locked, animelogon::rotation::Now(), signedInAt);
            if (reached != arrival::Reached::No) Arrived(reached, session, rule.lockedAt(), signedInAt, stop_);
        } else if (!said) {
            ALOG(L"greeting: Windows does not say whether this session is locked -- no greetings");
            said = true;
        }
        Sleep(kLookMs);
    }
    if (com == S_OK || com == S_FALSE) CoUninitialize();
}

}  // namespace app
