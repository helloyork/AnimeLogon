#include "greeting.h"

#include <windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <shellapi.h>
#include <wrl/client.h>
#include <wtsapi32.h>
#include <xaudio2.h>

#include <algorithm>
#include <string>
#include <vector>

#include "animelogon/data.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/rotation.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenehost.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/shown.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "arrival.h"

using Microsoft::WRL::ComPtr;

namespace app {
namespace {

namespace sg = animelogon::scenegraph;

constexpr DWORD kLookMs = 250;
// After a sign-in, how long the greeting waits for the taskbar, which comes up with the desktop.
constexpr ULONGLONG kShellWaitMs = 20000;
// Another program counts as making sound when the device's meter peaks above -60 dBFS.
constexpr float kAudiblePeak = 0.001f;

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

// When the logon screen greeted last, kept beside agent.log so that an agent started again does not
// greet twice for one screen.
std::wstring GreetedPath() { return animelogon::paths::UserDataDir() + L"\\greeted"; }

uint64_t ReadGreeted() {
    std::vector<uint8_t> bytes;
    if (!animelogon::secure::ReadFileBytes(GreetedPath(), &bytes, 64)) return 0;
    uint64_t v = 0;
    for (uint8_t c : bytes) {
        if (c < '0' || c > '9') break;
        v = v * 10 + (c - '0');
    }
    return v;
}

void WriteGreeted(uint64_t at) {
    const std::string text = std::to_string(at);
    HANDLE f = CreateFileW(GreetedPath().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(f, text.data(), (DWORD)text.size(), &wrote, nullptr);
    CloseHandle(f);
}

// Sleeps up to `ms`, in short steps; false as soon as the agent stops or the session locks again.
bool Wait(ULONGLONG ms, const std::atomic<bool> &stop) {
    const ULONGLONG until = GetTickCount64() + ms;
    while (GetTickCount64() < until) {
        if (stop || Locked()) return false;
        Sleep((DWORD)std::min<ULONGLONG>(100, until - GetTickCount64()));
    }
    return !stop;
}

struct Chosen {
    std::wstring wav;     // the sound's file in the library
    std::wstring sound;   // its asset id, for the log
    double sceneVolume = 1, delay = 0;
};

// The greeting the theme's scene plays now, with the theme's values for the scene's settings and the
// clock, date and battery as they are. False, saying why, when there is none to play.
bool FindGreeting(const animelogon::Settings &loaded, const std::wstring &theme, Chosen *out, std::wstring *why) {
    animelogon::Settings settings = loaded;
    settings.theme = theme;
    settings.monitorMode = animelogon::MonitorMode::Duplicate;
    const animelogon::ResolvedTheme r = animelogon::ResolveTheme(settings, L"");
    if (r.themeId != theme) return *why = L"theme " + theme + L" is no longer installed", false;
    if (!r.wallpaper || r.wallpaper->kind != animelogon::WallpaperKind::Scene || r.wallpaper->sceneLegacy)
        return *why = L"theme " + theme + L"'s wallpaper is not a scene", false;
    std::vector<uint8_t> xml;
    sg::Document d;
    std::wstring reason;
    if (!animelogon::secure::IsTrusted(r.wallpaper->scenePath, &reason) ||
        !animelogon::secure::ReadFileBytes(r.wallpaper->scenePath, &xml, sg::kMaxTextBytes) ||
        !sg::Parse(std::string_view((const char *)xml.data(), xml.size()), sg::Mode::Stored, &d, &reason))
        return *why = L"theme " + theme + L"'s scene could not be read: " + reason, false;
    if (d.greetings.empty()) return *why = L"theme " + theme + L"'s scene has no greeting", false;
    sg::Inputs in;
    animelogon::data::Snapshot now;
    now.battery = animelogon::data::ReadBattery();
    animelogon::scene::SetData(&in, now, animelogon::rotation::Now());
    sg::ChosenGreeting c;
    if (!sg::PickGreeting(d, r.wallpaperValues, in, &c))
        return *why = L"none of theme " + theme + L"'s greetings holds now", false;
    const sg::Asset *a = d.FindAsset(c.sound);
    std::wstring wav = r.wallpaper->scenePath.substr(0, r.wallpaper->scenePath.find_last_of(L'\\') + 1) + sg::SoundName(*a);
    std::replace(wav.begin(), wav.end(), L'/', L'\\');
    out->wav = wav;
    out->sound = c.sound;
    out->sceneVolume = c.volume;
    out->delay = c.delay;
    return true;
}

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

// Why the greeting is not to play on `device` now, or nothing.
std::wstring Holds(IMMDevice *device) {
    ComPtr<IAudioEndpointVolume> volume;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &volume))) {
        BOOL muted = FALSE;
        float level = 1.0f;
        if (SUCCEEDED(volume->GetMute(&muted)) && muted) return L"Windows has the output muted";
        if (SUCCEEDED(volume->GetMasterVolumeLevelScalar(&level)) && level <= 0.0f) return L"Windows has the output at zero";
    }
    QUERY_USER_NOTIFICATION_STATE state{};
    if (SUCCEEDED(SHQueryUserNotificationState(&state)) &&
        (state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE))
        return L"a full-screen program or a presentation is up";
    // Nothing of AnimeLogon's plays on it yet, so whatever the meter hears is another program's.
    ComPtr<IAudioMeterInformation> meter;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, &meter)))
        for (int i = 0; i < 6; ++i) {
            float peak = 0.0f;
            if (SUCCEEDED(meter->GetPeakValue(&peak)) && peak > kAudiblePeak) return L"another program is making sound";
            Sleep(50);
        }
    return {};
}

// Plays a sound the library keeps (48 kHz 16-bit stereo PCM) once at `gain`, to its end, or until the
// agent stops or the session locks again.
bool Play(const std::wstring &wav, float gain, const std::wstring &deviceId, const std::atomic<bool> &stop, std::wstring *why) {
    std::vector<uint8_t> bytes;
    std::wstring reason;
    if (!animelogon::secure::IsTrusted(wav, &reason)) return *why = wav + L" " + reason, false;
    if (!animelogon::secure::ReadFileBytes(wav, &bytes, sg::kMaxStoredSoundBytes) ||
        !animelogon::IsCanonicalWav(bytes.data(), bytes.size(), bytes.size()))
        return *why = wav + L" is not a sound the library keeps", false;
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

// The person has just reached their desktop: plays the greeting of the logon screen they came from,
// once, if everything says so.
void Arrived(arrival::Reached how, DWORD session, const std::atomic<bool> &stop) {
    const wchar_t *came = how == arrival::Reached::Unlocked ? L"unlocking" : L"signing in";
    animelogon::shown::Shown shown;
    std::wstring why;
    if (!animelogon::shown::Load(&shown, &why)) {
        ALOG(L"greeting: the desktop is up after %s; no logon screen to greet for (%s)", came, why.c_str());
        return;
    }
    const uint64_t greeted = ReadGreeted();
    if (!arrival::Due(shown.session, shown.at, session, greeted, animelogon::rotation::Now())) {
        ALOG(L"greeting: the desktop is up after %s; the logon screen last shown (session %lu) has nothing new to greet for",
             came, shown.session);
        return;
    }
    // One logon screen greets once, whatever happens next.
    WriteGreeted(shown.at);
    const animelogon::Settings settings = animelogon::LoadSettings(false);
    if (animelogon::GreetingGain(settings.audio, 1.0) <= 0.0f) {
        ALOG(L"greeting: the desktop is up after %s; the settings leave the greeting silent", came);
        return;
    }
    Chosen chosen;
    if (!FindGreeting(settings, shown.theme, &chosen, &why)) {
        ALOG(L"greeting: the desktop is up after %s; %s", came, why.c_str());
        return;
    }
    const float gain = animelogon::GreetingGain(settings.audio, chosen.sceneVolume);
    if (gain <= 0.0f) {
        ALOG(L"greeting: theme %s's greeting %s is at volume 0", shown.theme.c_str(), chosen.sound.c_str());
        return;
    }
    // After a sign-in the desktop comes up some seconds later than the session: the taskbar says when.
    if (how == arrival::Reached::SignedIn) {
        const ULONGLONG until = GetTickCount64() + kShellWaitMs;
        while (!FindWindowW(L"Shell_TrayWnd", nullptr) && GetTickCount64() < until && !stop) Sleep(200);
    }
    if (!Wait((ULONGLONG)(chosen.delay * 1000), stop)) {
        ALOG(L"greeting: the session locked again before the greeting");
        return;
    }
    std::wstring deviceId;
    const ComPtr<IMMDevice> device = Output(settings.audio.device, &deviceId);
    if (!device) {
        ALOG(L"greeting: there is no output device");
        return;
    }
    const std::wstring held = Holds(device.Get());
    if (!held.empty()) {
        ALOG(L"greeting: theme %s's greeting %s is not played: %s", shown.theme.c_str(), chosen.sound.c_str(), held.c_str());
        return;
    }
    ALOG(L"greeting: plays theme %s's %s at %.3f (AnimeLogon %d%% x greeting %d%% x the scene's %.2f)%s", shown.theme.c_str(),
         chosen.sound.c_str(), gain, settings.audio.volume, settings.audio.greeting.volume, chosen.sceneVolume,
         deviceId.empty() ? L"" : L" on the output chosen in the settings");
    if (!Play(chosen.wav, gain, deviceId, stop, &why)) ALOG(L"greeting: stopped: %s", why.c_str());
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
            if (reached != arrival::Reached::No) Arrived(reached, session, stop_);
        } else if (!said) {
            ALOG(L"greeting: Windows does not say whether this session is locked -- no greetings");
            said = true;
        }
        Sleep(kLookMs);
    }
    if (com == S_OK || com == S_FALSE) CoUninitialize();
}

}  // namespace app
