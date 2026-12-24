#include "audio.h"

#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <wtsapi32.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>

#include "animelogon/alc.h"
#include "animelogon/liveoutput.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "looping.h"
#include "sequence.h"
#include "soundloop.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr DWORD kRate = 48000;
constexpr WORD kChannels = 2;
constexpr DWORD kFrameBytes = 4;
constexpr DWORD kBufferBytes = kRate * kFrameBytes / 4;  // a quarter of a second
constexpr int kBuffers = 3;
// A web wallpaper's sound comes as the screen's ticks take it: in buffers of what came, up to a tenth
// of a second each, with up to kStreamBuffers queued. After the queue has run dry -- and before the
// first buffer -- it waits for a tenth of a second's worth: Chromium hands the sound over in bursts,
// up to 80 ms apart while the page starts, and a late tick or burst must not chop it into crackles.
constexpr size_t kStreamFrames = kRate / 10;
constexpr int kStreamBuffers = 16;
constexpr size_t kStreamCushion = kRate / 10;
// The most of it queued and waiting at once: how far its sound may fall behind the page.
constexpr size_t kStreamLatency = kRate * 3 / 10;
constexpr size_t kStreamMost = kRate * 2;        // taken from the stream in one turn, in frames
constexpr size_t kStreamHistory = 16384;  // what Recent can look back on, in frames
// How long the boot screen waits for the chosen device to appear (USB audio enumerates late).
constexpr ULONGLONG kDeviceWaitMs = 12000;
// What counts as another program making sound: one of its sessions on the device peaking above
// -60 dBFS. A stream that is open but silent -- a paused player -- does not count.
constexpr float kAudiblePeak = 0.001f;
// How often the device's other sessions are looked at while the video's sound gives way to them.
// When the sound comes back, and which sessions never count, is soundyield.h's.
constexpr DWORD kOthersPollMs = 200;
constexpr float kYieldSeconds = 0.5f, kReturnSeconds = 1.5f;
// How what played fades in again on an output opened afresh after the one before went away.
constexpr float kReopenFadeSeconds = 0.5f;
// With no output while something waits to play, how soon it is tried again, doubling up to the most.
constexpr ULONGLONG kRetryFirstMs = 3000, kRetryMostMs = 60000;
// A music file that has ended stays open this long after, for Recent to look back on.
constexpr uint64_t kKeepPlayedFrames = kRate * 2;
// How many times running the next music file may fail to open before the music ends.
constexpr int kNextTries = 33;

std::wstring RememberedPath() { return animelogon::paths::DataDir() + L"\\audio-device"; }

std::wstring ReadRemembered() {
    std::wstring why;
    if (!animelogon::secure::IsTrusted(RememberedPath(), &why)) return {};
    std::vector<uint8_t> bytes;
    if (!animelogon::secure::ReadFileBytes(RememberedPath(), &bytes, 1024)) return {};
    return std::wstring(animelogon::Trim(animelogon::FromUtf8(std::string_view((const char *)bytes.data(), bytes.size()))));
}

bool DeviceActive(IMMDeviceEnumerator *en, const std::wstring &id) {
    ComPtr<IMMDevice> dev;
    DWORD state = 0;
    return SUCCEEDED(en->GetDevice(id.c_str(), &dev)) && SUCCEEDED(dev->GetState(&state)) &&
           state == DEVICE_STATE_ACTIVE;
}

// Logs `what` when it differs from what was logged last, so that a lasting state is logged once: the
// signed-in user's default is looked up by the music's thread as it opens, by the volume's every few
// seconds and by the spectrum's.
void SayOnce(const std::wstring &what) {
    static std::mutex lock;
    static std::wstring said;
    std::lock_guard<std::mutex> hold(lock);
    if (what == said) return;
    said = what;
    ALOG(L"audio: %s", what.c_str());
}

// Where the signed-in user's sound goes: the endpoint id of their default output as their own session
// reported it (animelogon/liveoutput.h), once this process's own enumerator finds an active output by
// that id. Empty when nobody is signed in, their session has not reported one, or it names nothing here:
// then the caller goes on as with nobody signed in.
//
// SYSTEM has no default output of its own that means anything, and this does not take on the person's
// identity to ask for theirs. A privileged thread never activates COM, loads a library or opens a path
// while impersonating a less-privileged user: under their identity COM looks a class up in their own
// registrations (HKCU\Software\Classes) and a path resolves through their own drive letters, so what
// is activated, loaded or opened could be theirs, running as SYSTEM. Their agent asks as them instead,
// in their own process; what comes from it is only an id, read here as data and looked up as SYSTEM.
std::wstring SignedInUserDefault() {
    using namespace animelogon;
    const DWORD session = WTSGetActiveConsoleSessionId();
    const std::wstring path = live::OutputPath(session);
    if (session == 0xFFFFFFFF || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        SayOnce(L"no signed-in user's session has reported its default output");
        return {};
    }
    std::wstring why;
    std::vector<uint8_t> bytes;
    live::Output reported;
    if (!secure::IsTrusted(path, &why)) why = L"its file " + why;
    else if (!secure::ReadFileBytes(path, &bytes, live::kMaxOutputBytes)) why = L"its file could not be read";
    else if (!live::ParseOutput(std::string_view((const char *)bytes.data(), bytes.size()), &reported, &why)) why = L"its file " + why;
    else if (reported.session != session) why = L"its file is another session's";
    if (!why.empty()) {
        SayOnce(L"the signed-in user's default output is not taken -- " + why);
        return {};
    }
    if (reported.device.empty()) {
        SayOnce(L"the signed-in user's session reports no default output");
        return {};
    }
    // Looked up as SYSTEM: an active output by that id, or nothing.
    ComPtr<IMMDeviceEnumerator> en;
    ComPtr<IMMDevice> device;
    ComPtr<IMMEndpoint> endpoint;
    DWORD state = 0;
    EDataFlow flow = eCapture;
    const HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
    if (FAILED(hr)) {
        SayOnce(Format(L"the outputs cannot be looked at (0x%08X)", (unsigned)hr));
        return {};
    }
    if (FAILED(en->GetDevice(reported.device.c_str(), &device)) || FAILED(device->GetState(&state)) ||
        state != DEVICE_STATE_ACTIVE || FAILED(device.As(&endpoint)) || FAILED(endpoint->GetDataFlow(&flow)) || flow != eRender) {
        SayOnce(L"the signed-in user's session reports " + reported.device + L" as their default output, which is no active output here");
        return {};
    }
    SayOnce(L"the signed-in user's session reports their default output: " + reported.device);
    return reported.device;
}

bool NobodySignedIn() {
    const DWORD session = WTSGetActiveConsoleSessionId();
    HANDLE token = nullptr;
    if (session == 0xFFFFFFFF) return true;
    if (WTSQueryUserToken(session, &token)) {
        CloseHandle(token);
        return false;
    }
    return GetLastError() == ERROR_NO_TOKEN;
}

// The output the settings and the signed-in user ask for: the one chosen in the settings, else the
// signed-in user's default (as their session reports it), else the one remembered from the last
// sign-in; empty for the system's default. `how` says which. Needs COM.
std::wstring WantedOutput(const std::wstring &configured, const wchar_t **how) {
    *how = L"chosen in the settings";
    if (!configured.empty()) return configured;
    std::wstring id = SignedInUserDefault();
    *how = L"the signed-in user's default";
    if (id.empty()) {
        id = ReadRemembered();
        *how = L"remembered from the last sign-in";
    }
    if (id.empty()) *how = L"the system default";
    return id;
}

// The full path of process `pid`'s program; empty when it cannot be asked.
std::wstring ImageOf(DWORD pid) {
    HANDLE process = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
    if (!process) return {};
    wchar_t path[MAX_PATH * 2];
    DWORD size = ARRAYSIZE(path);
    std::wstring out;
    if (QueryFullProcessImageNameW(process, 0, path, &size)) out.assign(path, size);
    CloseHandle(process);
    return out;
}

// The file name of process `pid`'s program, for the log.
std::wstring ProgramOf(DWORD pid) {
    const std::wstring path = ImageOf(pid);
    if (path.empty()) return L"another program";
    const size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// Whether process `pid` runs one of AnimeLogon's own programs: one in the folder this overlay was
// started from (`ownDir`, with its trailing backslash), which only administrators can write to.
bool IsOwnProgram(DWORD pid, const std::wstring &ownDir) {
    const std::wstring path = ImageOf(pid);
    const size_t slash = path.find_last_of(L'\\');
    if (ownDir.empty() || slash == std::wstring::npos || slash + 1 != ownDir.size()) return false;
    return CompareStringOrdinal(path.c_str(), (int)ownDir.size(), ownDir.c_str(), (int)ownDir.size(), TRUE) ==
           CSTR_EQUAL;
}

// Every audio session on `device` but this process's own and Windows' system sounds -- a
// notification -- and whether each is making sound: active, its meter peaking above silence.
// `own` remembers, by session, which belong to AnimeLogon's own programs, so that each process is
// asked once; sessions no longer there are dropped from it. `ownProcess`, when not 0, is a plugin's
// engine, whose own sound is AnimeLogon's too -- and which a program listening to the output repeats as
// it does the track (soundyield.h Session::ours).
std::vector<soundyield::Session> LookAtSessions(IMMDevice *device, const std::wstring &ownDir, DWORD ownProcess,
                                                std::map<std::wstring, bool> *own) {
    std::vector<soundyield::Session> look;
    // A manager made afresh each time: one kept would not hear of sessions begun after it.
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<IAudioSessionEnumerator> sessions;
    int count = 0;
    if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager)) ||
        FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&count)))
        return look;
    const DWORD self = GetCurrentProcessId();
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> control;
        ComPtr<IAudioSessionControl2> control2;
        if (FAILED(sessions->GetSession(i, &control)) || FAILED(control.As(&control2)) ||
            control2->IsSystemSoundsSession() == S_OK)
            continue;
        soundyield::Session s;
        // S_OK names the one process; AUDCLNT_S_NO_SINGLE_PROCESS leaves it at 0.
        if (control2->GetProcessId(&s.pid) != S_OK) s.pid = 0;
        if (s.pid == self) continue;
        LPWSTR id = nullptr;
        if (FAILED(control2->GetSessionInstanceIdentifier(&id)) || !id) continue;
        s.id = id;
        CoTaskMemFree(id);
        auto known = own->find(s.id);
        if (known == own->end()) known = own->emplace(s.id, s.pid && IsOwnProgram(s.pid, ownDir)).first;
        s.ours = ownProcess && s.pid == ownProcess;
        s.own = known->second || s.ours;
        AudioSessionState state = AudioSessionStateInactive;
        ComPtr<IAudioMeterInformation> meter;
        float peak = 0.0f;
        s.audible = SUCCEEDED(control->GetState(&state)) && state == AudioSessionStateActive &&
                    SUCCEEDED(control.As(&meter)) && SUCCEEDED(meter->GetPeakValue(&peak)) && peak > kAudiblePeak;
        look.push_back(std::move(s));
    }
    for (auto it = own->begin(); it != own->end();) {
        bool present = false;
        for (const soundyield::Session &s : look) present = present || s.id == it->first;
        it = present ? std::next(it) : own->erase(it);
    }
    return look;
}

// A strict reader for the files the settings app writes: PCM, 48 kHz, 16-bit, stereo.
bool OpenWav(const std::wstring &path, HANDLE *file, uint64_t *dataOffset, uint64_t *dataBytes) {
    std::wstring why;
    if (!animelogon::secure::IsTrusted(path, &why)) {
        ALOG(L"audio: %s %s", path.c_str(), why.c_str());
        return false;
    }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    uint8_t head[44];
    DWORD got = 0;
    bool ok = ReadFile(h, head, sizeof(head), &got, nullptr) && got == sizeof(head);
    auto u16 = [&](int at) { return (uint32_t)head[at] | ((uint32_t)head[at + 1] << 8); };
    auto u32 = [&](int at) { return u16(at) | (u16(at + 2) << 16); };
    ok = ok && !memcmp(head, "RIFF", 4) && !memcmp(head + 8, "WAVEfmt ", 8) && u32(16) == 16 && u16(20) == 1 &&
         u16(22) == kChannels && u32(24) == kRate && u16(34) == 16 && !memcmp(head + 36, "data", 4);
    const uint64_t bytes = ok ? u32(40) : 0;
    ok = ok && bytes >= kFrameBytes && 44 + bytes <= (uint64_t)size.QuadPart;
    if (!ok) {
        CloseHandle(h);
        ALOG(L"audio: %s is not a 48 kHz stereo PCM file", path.c_str());
        return false;
    }
    *file = h;
    *dataOffset = 44;
    *dataBytes = bytes - bytes % kFrameBytes;
    return true;
}

}  // namespace

struct AudioSystem::Pending {
    std::mutex lock;
    std::atomic<bool> done{false};
    std::atomic<bool> abandoned{false};
    HMODULE dll = nullptr;
    IXAudio2 *engine = nullptr;
    IXAudio2MasteringVoice *master = nullptr;
    std::wstring id;  // the device it opened, empty for the system's default
};

// XAudio2's word that the output went away: the device was removed, or its format changed under it.
// Nothing plays on that engine any more; the next Tick opens the output afresh.
struct AudioSystem::Lost : IXAudio2EngineCallback {
    std::atomic<HRESULT> error{S_OK};
    void STDMETHODCALLTYPE OnProcessingPassStart() override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnCriticalError(HRESULT e) override { error.store(FAILED(e) ? e : E_FAIL); }
};

// What the opening thread, staying on to watch the device, last saw of the other programs' sessions.
struct AudioSystem::Watch {
    std::atomic<bool> stop{false};
    std::mutex lock;
    std::vector<soundyield::Session> look;  // under lock
    uint64_t looks = 0;                     // under lock: how many looks there have been
    DWORD ownProcess = 0;                   // under lock: a plugin's engine (SetOwnProcess)
};

struct AudioSystem::Track {
    std::wstring path;  // its file, for a track read from one
    HANDLE file = INVALID_HANDLE_VALUE;
    uint64_t dataOffset = 0, dataBytes = 0;
    // Its loop (looping.h): the video's length (soundloop.h) or the file's, and its crossfade. Past
    // the end of the data and short of the loop it plays silence.
    looping::Sound loop;
    // Frames on the loop's clock, which never wraps (looping.h): the next one to queue, and the one
    // it started playing from.
    uint64_t position = 0;
    uint64_t startFrame = 0;
    // Whether the picture follows its clock: the video's sound track does, a music file does not.
    bool follows = true;
    // Music files played one after another (PlayMusic) instead of a loop: where each sounds on the
    // clock (sequence.h), with its file, from the oldest still kept to the latest; what names each
    // next one, empty once none more will open; and the crossfade asked for between them.
    struct File {
        std::wstring path;
        HANDLE handle = INVALID_HANDLE_VALUE;
        uint64_t dataOffset = 0;
        ~File() {
            if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        }
    };
    bool sequenced = false;
    std::vector<sequence::Piece> pieces;
    std::vector<std::unique_ptr<File>> files;
    AudioSystem::NextFile next;
    double crossfadeSeconds = 0.0;
    // A web wallpaper's sound, taken as it comes (PlayStream) instead of read from a file: what has
    // come and is not queued yet, the buffers it is queued in, and the latest of it, interleaved
    // stereo, for Recent.
    AudioSystem::Pull stream;
    std::vector<float> waiting;
    std::vector<uint8_t> streamBuffers[kStreamBuffers];
    int nextStream = 0;
    std::vector<float> history;
    uint64_t submitted = 0;  // frames of it queued since it started
    float volume = 1.0f;  // the theme's own for its music
    IXAudio2SourceVoice *voice = nullptr;
    std::vector<uint8_t> buffers[kBuffers];
    int nextBuffer = 0;
    double startPosition = 0.0;
    float gain = 0.0f;     // current fade gain
    float from = 0.0f, to = 0.0f;
    ULONGLONG fadeAt = 0, fadeMs = 0;
    // Silenced while other programs make sound (video_audio_yield), apart from the fades in and out
    // so that each runs its own course. The voice keeps playing meanwhile: its clock is the video's.
    float duck = 1.0f, duckFrom = 1.0f, duckTo = 1.0f;
    ULONGLONG duckAt = 0, duckMs = 0;
    bool paused = false;
    bool stopping = false;

    ~Track() {
        if (voice) voice->DestroyVoice();
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }

    void Fade(float target, float seconds) {
        from = gain;
        to = target;
        fadeAt = GetTickCount64();
        fadeMs = (ULONGLONG)(seconds * 1000.0f);
    }

    void Duck(float target, float seconds) {
        duckFrom = duck;
        duckTo = target;
        duckAt = GetTickCount64();
        duckMs = (ULONGLONG)(seconds * 1000.0f);
    }

    // Reads `frames` frames of `handle`'s data, which starts at `offset`, from frame `at`.
    static bool ReadAt(HANDLE handle, uint64_t offset, uint64_t at, uint64_t frames, int16_t *dst) {
        LARGE_INTEGER where;
        where.QuadPart = (LONGLONG)(offset + at * kFrameBytes);
        const DWORD want = (DWORD)(frames * kFrameBytes);
        DWORD got = 0;
        return SetFilePointerEx(handle, where, nullptr, FILE_BEGIN) && ReadFile(handle, dst, want, &got, nullptr) && got == want;
    }

    // The next music file, after the last of `pieces`: asked of `next` until one opens, crossfaded
    // with the one before. False, and `next` let go, when none will.
    bool AddNext() {
        for (int tries = 0; next && tries < kNextTries; ++tries) {
            auto f = std::make_unique<File>();
            f->path = next();
            if (f->path.empty()) break;  // there are none
            uint64_t bytes = 0;
            if (!OpenWav(f->path, &f->handle, &f->dataOffset, &bytes) || bytes < kFrameBytes) {
                ALOG(L"audio: the music file %s could not be read -- passed over", f->path.c_str());
                continue;
            }
            const uint64_t frames = bytes / kFrameBytes;
            const sequence::Piece *last = pieces.empty() ? nullptr : &pieces.back();
            const uint64_t fade = last ? sequence::CrossfadeFrames(crossfadeSeconds, last->frames, frames, kRate) : 0;
            pieces.push_back(sequence::After(last, frames, fade));
            // Said when another file comes, not each time one that loops comes round again.
            const sequence::Piece &p = pieces.back();
            if (files.empty() || files.back()->path != f->path)
                ALOG(L"audio: the music plays %s from %.3f s on its clock (%.3f s long)%s", f->path.c_str(), (double)p.start / kRate,
                     (double)frames / kRate, p.fade ? animelogon::Format(L", crossfading over %.3f s", (double)p.fade / kRate).c_str() : L"");
            files.push_back(std::move(f));
            return true;
        }
        if (next) ALOG(L"audio: no further music file could be read -- the music ends with the one playing");
        next = nullptr;
        return false;
    }

    // The music file sounding at frame `at` of the clock, the latest to have started by then.
    std::wstring FileAt(uint64_t at) const {
        std::wstring sounding;
        for (size_t k = 0; k < pieces.size() && pieces[k].start <= at; ++k) sounding = files[k]->path;
        return sounding;
    }

    // Before frames up to `upTo` are mixed: the music files that may sound by then are open, and those
    // long played are let go.
    void Prepare(uint64_t upTo) {
        const uint64_t ahead = (uint64_t)std::ceil(std::max(0.0, crossfadeSeconds) * kRate);
        while (next && (pieces.empty() || upTo + ahead >= pieces.back().end()))
            if (!AddNext()) break;
        while (pieces.size() > 1 && pieces[0].end() + kKeepPlayedFrames < position) {
            pieces.erase(pieces.begin());
            files.erase(files.begin());
        }
    }

    // `count` frames of the loop, or of the music files, from frame `first` on its clock, crossfaded
    // at its seams.
    bool Mix(uint64_t first, uint64_t count, int16_t *out) {
        if (sequenced)
            return sequence::Fill(out, count, first, pieces, [&](size_t k, uint64_t at, uint64_t frames, int16_t *dst) {
                return ReadAt(files[k]->handle, files[k]->dataOffset, at, frames, dst);
            });
        return looping::Fill(out, count, first, loop, [&](uint64_t at, uint64_t frames, int16_t *dst) {
            LARGE_INTEGER where;
            where.QuadPart = (LONGLONG)(dataOffset + at * kFrameBytes);
            const DWORD want = (DWORD)(frames * kFrameBytes);
            DWORD got = 0;
            return SetFilePointerEx(file, where, nullptr, FILE_BEGIN) && ReadFile(file, dst, want, &got, nullptr) &&
                   got == want;
        });
    }

    bool FeedStream() {
        // What has come since the last turn, but no more than two seconds of it at once: how much there is
        // is the word of the process that plays, and one that always has more would hold this thread.
        float in[2048 * 2];
        for (size_t n, left = kStreamMost; left && (n = stream(in, std::min<size_t>(left, 2048))) > 0; left -= std::min(left, n))
            waiting.insert(waiting.end(), in, in + n * 2);
        // Paused -- the display dark, the frame rate's still picture -- what comes is let go: played
        // once it goes on, it would keep the sound behind the page from then on.
        if (paused) {
            waiting.clear();
            return true;
        }
        XAUDIO2_VOICE_STATE st{};
        voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        // What is queued and what waits are held to kStreamLatency together, the oldest let go: a
        // screen that stopped ticking a while, or an output that opened late, does not leave the
        // sound that much behind the page for good.
        size_t queued = 0;
        for (UINT32 i = 1; i <= st.BuffersQueued && i <= (UINT32)kStreamBuffers; ++i)
            queued += streamBuffers[(nextStream + kStreamBuffers - i) % kStreamBuffers].size() / kFrameBytes;
        const size_t room = queued < kStreamLatency ? kStreamLatency - queued : 0;
        if (waiting.size() > room * 2) waiting.erase(waiting.begin(), waiting.end() - room * 2);
        if (st.BuffersQueued == 0 && waiting.size() < kStreamCushion * 2) return true;
        while (!waiting.empty() && st.BuffersQueued < (UINT32)kStreamBuffers) {
            const size_t frames = std::min(waiting.size() / 2, kStreamFrames);
            std::vector<uint8_t> &buf = streamBuffers[nextStream];
            buf.resize(frames * kFrameBytes);
            int16_t *out = reinterpret_cast<int16_t *>(buf.data());
            for (size_t i = 0; i < frames * 2; ++i)
                out[i] = (int16_t)std::lround(std::clamp(waiting[i], -1.0f, 1.0f) * 32767.0f);
            history.insert(history.end(), waiting.begin(), waiting.begin() + frames * 2);
            if (history.size() > kStreamHistory * 2) history.erase(history.begin(), history.end() - kStreamHistory * 2);
            waiting.erase(waiting.begin(), waiting.begin() + frames * 2);
            XAUDIO2_BUFFER b{};
            b.AudioBytes = (UINT32)buf.size();
            b.pAudioData = buf.data();
            if (FAILED(voice->SubmitSourceBuffer(&b))) return false;
            submitted += frames;
            nextStream = (nextStream + 1) % kStreamBuffers;
            ++st.BuffersQueued;
        }
        return true;
    }

    bool Feed() {
        if (stream) return FeedStream();
        XAUDIO2_VOICE_STATE st{};
        voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        while (st.BuffersQueued < (UINT32)kBuffers) {
            std::vector<uint8_t> &buf = buffers[nextBuffer];
            buf.resize(kBufferBytes);
            const uint64_t frames = kBufferBytes / kFrameBytes;
            if (sequenced) {
                Prepare(position + frames);
                // None more will open, and the last has played to its end: the music is over.
                if (!next && (pieces.empty() || position >= pieces.back().end())) return false;
            }
            if (!Mix(position, frames, reinterpret_cast<int16_t *>(buf.data()))) return false;
            position += frames;
            XAUDIO2_BUFFER b{};
            b.AudioBytes = (UINT32)buf.size();
            b.pAudioData = buf.data();
            if (FAILED(voice->SubmitSourceBuffer(&b))) return false;
            nextBuffer = (nextBuffer + 1) % kBuffers;
            ++st.BuffersQueued;
        }
        return true;
    }
};

AudioSystem::AudioSystem() = default;
AudioSystem::~AudioSystem() { Close(); }

bool AudioSystem::TrackStopping() const { return track_ && track_->stopping; }

void AudioSystem::Open(const animelogon::AudioSettings &settings, bool engineSounds) {
    Close();
    settings_ = settings;
    engineSounds_ = engineSounds;
    if (!settings_.enabled) return;
    auto pending = std::make_shared<Pending>();
    pending_ = pending;
    std::shared_ptr<Watch> watch;
    if ((settings_.music.enabled || engineSounds_) && settings_.musicYields) {
        watch_ = watch = std::make_shared<Watch>();
        watch->ownProcess = ownProcess_;
    }
    auto lost = std::make_shared<Lost>();
    lost_ = lost;
    const std::wstring configured = settings_.device;
    std::thread([pending, watch, lost, configured] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ComPtr<IMMDeviceEnumerator> en;
        CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
        const wchar_t *how = L"chosen in the settings";
        std::wstring id = en ? WantedOutput(configured, &how) : configured;
        if (!id.empty() && en && !DeviceActive(en.Get(), id) && NobodySignedIn()) {
            const ULONGLONG until = GetTickCount64() + kDeviceWaitMs;
            while (!pending->abandoned && GetTickCount64() < until && !DeviceActive(en.Get(), id)) Sleep(100);
        }
        // A device chosen in the settings that is not connected gives way to where the signed-in
        // user's sound goes, as for no choice: the spectrum listens there (ListeningDevice), and a
        // plugin's engine plays there too (pluginipc.h Command::soundDevice). SYSTEM's own default
        // is any device at all.
        if (!configured.empty() && id == configured && en && !DeviceActive(en.Get(), id)) {
            const wchar_t *instead = nullptr;
            const std::wstring other = WantedOutput(std::wstring(), &instead);
            ALOG(L"audio: the output device chosen in the settings is not available -- using %s", instead);
            id = other;
            how = instead;
        }
        if (!id.empty() && en && !DeviceActive(en.Get(), id)) {
            ALOG(L"audio: the output device (%s) is not available -- using the system default", how);
            id.clear();
            how = L"the system default";
        }
        HMODULE dll = pending->abandoned ? nullptr : LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        IXAudio2 *engine = nullptr;
        IXAudio2MasteringVoice *master = nullptr;
        if (dll) {
            using CreateFn = HRESULT(WINAPI *)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR);
            const auto create = reinterpret_cast<CreateFn>(GetProcAddress(dll, "XAudio2Create"));
            HRESULT hr = create ? create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR) : E_NOINTERFACE;
            if (SUCCEEDED(hr))
                hr = engine->CreateMasteringVoice(&master, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0,
                                                  id.empty() ? nullptr : id.c_str(), nullptr,
                                                  AudioCategory_SoundEffects);
            if (FAILED(hr)) {
                ALOG(L"audio: no output (0x%08X)", hr);
                if (engine) engine->Release();
                engine = nullptr;
                master = nullptr;
            } else {
                engine->RegisterForCallbacks(lost.get());
                ALOG(L"audio: output opened (%s)%s%s", how, id.empty() ? L"" : L" -- ", id.c_str());
            }
        }
        // The device the sound goes to, watched for other programs' sound. Looked at once before
        // the output is handed over, so that a track that starts while they play starts silent.
        ComPtr<IMMDevice> watched;
        if (watch && engine && en) {
            if (id.empty()) en->GetDefaultAudioEndpoint(eRender, eConsole, &watched);
            else en->GetDevice(id.c_str(), &watched);
        }
        const std::wstring ownDir = animelogon::paths::ModuleDir();
        std::map<std::wstring, bool> own;
        auto look = [&] {
            DWORD engine = 0;
            {
                std::lock_guard<std::mutex> l(watch->lock);
                engine = watch->ownProcess;
            }
            std::vector<soundyield::Session> seen = LookAtSessions(watched.Get(), ownDir, engine, &own);
            std::lock_guard<std::mutex> l(watch->lock);
            watch->look = std::move(seen);
            ++watch->looks;
        };
        if (watched) look();
        {
            std::lock_guard<std::mutex> l(pending->lock);
            if (pending->abandoned) {
                if (master) master->DestroyVoice();
                if (engine) engine->Release();
                if (dll) FreeLibrary(dll);
            } else {
                pending->dll = dll;
                pending->engine = engine;
                pending->master = master;
                pending->id = id;
            }
            pending->done = true;
        }
        while (watched && !watch->stop.load()) {
            Sleep(kOthersPollMs);
            if (!watch->stop.load()) look();
        }
        watched.Reset();
        en.Reset();
        if (com == S_OK || com == S_FALSE) CoUninitialize();
    }).detach();
}

// A component's sound playing: its voice, and the samples it reads, kept until it is done.
struct AudioSystem::Effect {
    IXAudio2SourceVoice *voice = nullptr;
    std::shared_ptr<const std::vector<uint8_t>> samples;
    ~Effect() {
        if (voice) voice->DestroyVoice();
    }
    bool Done() const {
        XAUDIO2_VOICE_STATE st{};
        voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        return st.BuffersQueued == 0;
    }
};

void AudioSystem::ExpectEngineSounds() {
    if (engineSounds_) return;
    // With the music on, or other programs' sound not to give way to, nothing is different.
    if (settings_.music.enabled || !settings_.musicYields) engineSounds_ = true;
    else Open(settings_, true);
}

bool AudioSystem::EffectsOn() const {
    return settings_.enabled && settings_.volume > 0 && settings_.components.enabled && settings_.components.volume > 0;
}

bool AudioSystem::PlayEffect(const std::wstring &wavPath, float volume) {
    if (!engine_ || !master_ || !EffectsOn() || volume <= 0.0f || wavPath.empty()) return false;
    const ULONGLONG now = GetTickCount64();
    if (const auto at = effectStarted_.find(wavPath); at != effectStarted_.end() && now - at->second < kEffectGapMs) return false;
    effects_.erase(std::remove_if(effects_.begin(), effects_.end(), [](const std::unique_ptr<Effect> &e) { return e->Done(); }),
                   effects_.end());
    if (effects_.size() >= kMaxEffects) return false;
    std::shared_ptr<const std::vector<uint8_t>> samples;
    if (const auto known = effectSamples_.find(wavPath); known != effectSamples_.end()) {
        samples = known->second;
    } else {
        std::wstring why;
        std::vector<uint8_t> bytes;
        const size_t most = animelogon::kWavHeaderBytes + (size_t)(kRate * kFrameBytes * animelogon::alc::kMaxSoundSeconds);
        if (!animelogon::secure::IsTrusted(wavPath, &why) || !animelogon::secure::ReadFileBytes(wavPath, &bytes, most) ||
            !animelogon::IsCanonicalWav(bytes.data(), bytes.size(), bytes.size())) {
            ALOG(L"audio: a component's sound %s cannot be played %s", wavPath.c_str(), why.c_str());
            return false;
        }
        // Played sounds are kept for the screen's while; a component with very many starts afresh.
        if (effectSamples_.size() >= 32) effectSamples_.clear();
        samples = effectSamples_[wavPath] =
            std::make_shared<const std::vector<uint8_t>>(bytes.begin() + animelogon::kWavHeaderBytes, bytes.end());
    }
    if (samples->empty()) return false;
    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = kChannels;
    wfx.nSamplesPerSec = kRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = kFrameBytes;
    wfx.nAvgBytesPerSec = kRate * kFrameBytes;
    auto effect = std::make_unique<Effect>();
    effect->samples = samples;
    if (FAILED(engine_->CreateSourceVoice(&effect->voice, &wfx))) {
        effect->voice = nullptr;
        return false;
    }
    effect->voice->SetVolume(std::clamp(volume, 0.0f, 1.0f) * (float)settings_.components.volume / 100.0f);
    XAUDIO2_BUFFER buffer{};
    buffer.AudioBytes = (UINT32)samples->size();
    buffer.pAudioData = samples->data();
    buffer.Flags = XAUDIO2_END_OF_STREAM;
    if (FAILED(effect->voice->SubmitSourceBuffer(&buffer)) || FAILED(effect->voice->Start(0))) return false;
    effects_.push_back(std::move(effect));
    effectStarted_[wavPath] = now;
    return true;
}

void AudioSystem::Close() {
    effects_.clear();
    effectSamples_.clear();
    effectStarted_.clear();
    if (pending_) {
        std::lock_guard<std::mutex> l(pending_->lock);
        pending_->abandoned = true;
        if (pending_->done) {
            if (pending_->master) pending_->master->DestroyVoice();
            if (pending_->engine) pending_->engine->Release();
            if (pending_->dll) FreeLibrary(pending_->dll);
        }
    }
    pending_.reset();
    if (watch_) watch_->stop.store(true);
    watch_.reset();
    yield_.Restart();
    looksTaken_ = 0;
    engineDuck_ = engineDuckFrom_ = engineDuckTo_ = 1.0f;
    engineDuckMs_ = 0;
    track_.reset();
    if (master_) master_->DestroyVoice();
    master_ = nullptr;
    if (engine_ && lost_) engine_->UnregisterForCallbacks(lost_.get());
    if (engine_) engine_->Release();
    engine_ = nullptr;
    if (dll_) FreeLibrary(dll_);
    dll_ = nullptr;
    lost_.reset();
    openedOn_.clear();
    wantPlay_ = false;
    wantStream_ = nullptr;
    paused_ = false;
}

void AudioSystem::Reopen(const wchar_t *why) {
    ALOG(L"audio: %s -- the output is opened afresh", why);
    reopenedAt_ = GetTickCount64();
    // What plays, or waits to, to start again once the output is open (Opened): the video's sound
    // track from where the picture is then, a music file from its start, a web wallpaper's sound as
    // it comes.
    bool play = false, follows = true;
    std::wstring path;
    Pull stream;
    NextFile next;
    double loop = 0.0, crossfade = 0.0;
    float volume = 1.0f;
    if (track_ && !track_->stopping) {
        play = true;
        path = track_->path;
        follows = track_->follows;
        stream = std::move(track_->stream);
        loop = (double)track_->loop.loop / kRate;
        crossfade = (double)track_->loop.fade / kRate;
        volume = track_->volume;
        if (track_->sequenced) {
            // Music files: the one playing starts again from its start, then the rest come as they would have.
            XAUDIO2_VOICE_STATE st{};
            track_->voice->GetState(&st, 0);
            std::wstring now = track_->FileAt(track_->startFrame + st.SamplesPlayed);
            next = [now, rest = std::move(track_->next)]() mutable -> std::wstring {
                if (!now.empty()) return std::exchange(now, std::wstring());
                return rest ? rest() : std::wstring();
            };
            crossfade = track_->crossfadeSeconds;
        }
    } else if (wantPlay_) {
        play = true;
        path = wantTrack_;
        follows = wantFollows_;
        stream = std::move(wantStream_);
        next = std::move(wantNext_);
        loop = wantLoop_;
        crossfade = wantCrossfade_;
        volume = wantVolume_;
    }
    const bool paused = paused_;
    Open(settings_, engineSounds_);  // closes what there was first
    paused_ = paused;
    if (!play || !pending_) return;
    wantTrack_ = path;
    wantFollows_ = follows;
    wantStream_ = std::move(stream);
    wantNext_ = std::move(next);
    wantLoop_ = loop;
    wantCrossfade_ = crossfade;
    wantVolume_ = volume;
    wantFade_ = kReopenFadeSeconds;
    wantPlay_ = true;
}

void AudioSystem::Opened(double pictureClock) {
    master_->SetVolume((float)settings_.volume / 100.0f);
    if (wantPlay_) {
        // Where the picture is now: the sound joins it there, so that from here on the video,
        // which follows the sound's clock, carries on without a jump.
        wantPlay_ = false;
        if (wantStream_) PlayStream(std::move(wantStream_), wantFade_, wantVolume_);
        else if (wantNext_) PlayMusic(std::move(wantNext_), wantFade_, wantCrossfade_, wantVolume_);
        else PlayVideoTrack(wantTrack_, pictureClock, wantFade_, wantLoop_, wantCrossfade_, wantVolume_);
        wantStream_ = nullptr;
        wantNext_ = nullptr;
    }
}

bool AudioSystem::PlayStream(Pull pull, float fadeInSeconds, float volume) {
    if (!settings_.enabled || !settings_.music.enabled || !pull) return false;
    if (!engine_) {
        wantStream_ = std::move(pull);
        wantNext_ = nullptr;
        wantFade_ = fadeInSeconds;
        wantVolume_ = volume;
        wantPlay_ = pending_ != nullptr;
        return false;
    }
    wantStream_ = nullptr;
    auto t = std::make_unique<Track>();
    t->stream = std::move(pull);
    t->follows = false;
    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = kChannels;
    wfx.nSamplesPerSec = kRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = kFrameBytes;
    wfx.nAvgBytesPerSec = kRate * kFrameBytes;
    if (HRESULT hr = engine_->CreateSourceVoice(&t->voice, &wfx); FAILED(hr)) {
        ALOG(L"audio: the web wallpaper's sound could not start: no voice (0x%08X)", hr);
        return false;
    }
    t->volume = std::clamp(volume, 0.0f, 1.0f);
    t->voice->SetVolume(0.0f);
    if (HRESULT hr = t->voice->Start(0); FAILED(hr)) {
        ALOG(L"audio: the web wallpaper's sound could not start: the voice would not start (0x%08X)", hr);
        return false;
    }
    ALOG(L"audio: the web wallpaper's sound plays as it comes, at %g", t->volume);
    t->Fade(1.0f, fadeInSeconds);
    t->duck = t->duckFrom = t->duckTo = yield_.yielding() ? 0.0f : 1.0f;
    if (yield_.yielding()) ALOG(L"audio: other sound is playing -- the sound track starts muted");
    track_ = std::move(t);
    if (paused_) {
        track_->voice->Stop(0);
        track_->paused = true;
    }
    return true;
}

bool AudioSystem::PlayMusic(NextFile next, float fadeInSeconds, double crossfadeSeconds, float volume) {
    if (!settings_.enabled || !settings_.music.enabled || !next) return false;
    if (!engine_) {
        wantNext_ = std::move(next);
        wantStream_ = nullptr;
        wantCrossfade_ = crossfadeSeconds;
        wantFade_ = fadeInSeconds;
        wantVolume_ = volume;
        wantFollows_ = false;
        wantPlay_ = pending_ != nullptr;
        return false;
    }
    wantNext_ = nullptr;
    auto failed = [](const wchar_t *what, HRESULT hr) {
        ALOG(L"audio: the music could not start: %s (0x%08X)", what, hr);
        return false;
    };
    auto t = std::make_unique<Track>();
    t->follows = false;
    t->sequenced = true;
    t->next = std::move(next);
    t->crossfadeSeconds = std::max(0.0, crossfadeSeconds);
    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = kChannels;
    wfx.nSamplesPerSec = kRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = kFrameBytes;
    wfx.nAvgBytesPerSec = kRate * kFrameBytes;
    if (HRESULT hr = engine_->CreateSourceVoice(&t->voice, &wfx); FAILED(hr)) return failed(L"no voice", hr);
    t->volume = std::clamp(volume, 0.0f, 1.0f);
    t->voice->SetVolume(0.0f);
    if (!t->Feed()) return failed(L"no music file could be read", E_FAIL);
    if (HRESULT hr = t->voice->Start(0); FAILED(hr)) return failed(L"the voice would not start", hr);
    ALOG(L"audio: the music plays its files one after another at %g", t->volume);
    t->Fade(1.0f, fadeInSeconds);
    t->duck = t->duckFrom = t->duckTo = yield_.yielding() ? 0.0f : 1.0f;
    if (yield_.yielding()) ALOG(L"audio: other sound is playing -- the sound track starts muted");
    track_ = std::move(t);
    if (paused_) {
        track_->voice->Stop(0);
        track_->paused = true;
    }
    return true;
}

bool AudioSystem::PlayVideoTrack(const std::wstring &wavPath, double position, float fadeInSeconds, double loopSeconds,
                                 double crossfadeSeconds, float volume) {
    if (!settings_.enabled || !settings_.music.enabled) return false;
    if (!engine_) {
        wantTrack_ = wavPath;
        wantLoop_ = loopSeconds;
        wantCrossfade_ = crossfadeSeconds;
        wantFade_ = fadeInSeconds;
        wantVolume_ = volume;
        wantFollows_ = true;
        wantStream_ = nullptr;
        wantNext_ = nullptr;
        wantPlay_ = pending_ != nullptr;
        return false;
    }
    auto t = std::make_unique<Track>();
    t->path = wavPath;
    if (!OpenWav(wavPath, &t->file, &t->dataOffset, &t->dataBytes)) return false;
    auto failed = [](const wchar_t *what, HRESULT hr) {
        ALOG(L"audio: the sound track could not start: %s (0x%08X)", what, hr);
        return false;
    };
    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = kChannels;
    wfx.nSamplesPerSec = kRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = kFrameBytes;
    wfx.nAvgBytesPerSec = kRate * kFrameBytes;
    if (HRESULT hr = engine_->CreateSourceVoice(&t->voice, &wfx); FAILED(hr)) return failed(L"no voice", hr);
    t->loop.file = t->dataBytes / kFrameBytes;
    t->loop.loop = soundloop::LoopFrames(t->loop.file, loopSeconds, kRate);
    // The video's crossfade is already in whole frames and within a third of the loop; this keeps a
    // music file's there too.
    const double fade = looping::CrossfadeSeconds(crossfadeSeconds, (double)t->loop.loop / kRate, 1.0 / kRate);
    t->loop.fade = std::min<uint64_t>((uint64_t)std::llround(fade * kRate), t->loop.loop / 3);
    t->startFrame = t->position = (uint64_t)std::llround(std::max(0.0, position) * kRate);
    t->startPosition = position;
    t->volume = std::clamp(volume, 0.0f, 1.0f);
    t->voice->SetVolume(0.0f);
    if (!t->Feed()) return failed(L"the file could not be read", E_FAIL);
    if (HRESULT hr = t->voice->Start(0); FAILED(hr)) return failed(L"the voice would not start", hr);
    const uint64_t period = t->loop.period();
    std::wstring seam = t->loop.fade ? animelogon::Format(L", crossfading over %.3f s at each seam", (double)t->loop.fade / kRate)
                                     : std::wstring();
    ALOG(L"audio: the music plays from %.3f s of a %.3f s loop (the file is %.3f s)%s at %g",
         (double)(t->startFrame % period) / kRate, (double)period / kRate, (double)t->loop.file / kRate, seam.c_str(),
         t->volume);
    t->Fade(1.0f, fadeInSeconds);
    t->duck = t->duckFrom = t->duckTo = yield_.yielding() ? 0.0f : 1.0f;
    if (yield_.yielding()) ALOG(L"audio: other sound is playing -- the sound track starts muted");
    track_ = std::move(t);
    if (paused_) {
        track_->voice->Stop(0);
        track_->paused = true;
    }
    return true;
}

void AudioSystem::FadeOut(float seconds) {
    wantPlay_ = false;
    if (!track_) return;
    track_->stopping = true;
    track_->Fade(0.0f, seconds);
}

void AudioSystem::Pause() {
    paused_ = true;
    if (track_ && !track_->paused) {
        track_->voice->Stop(0);
        track_->paused = true;
    }
}

void AudioSystem::SetDark(bool dark) {
    if (dark == dark_) return;
    dark_ = dark;
    // Lit again: the output meant for may be back -- a display's own speakers went away as it slept --
    // or there may be one now where there was none.
    if (!dark && settings_.enabled && !pending_) {
        const wchar_t *how = nullptr;
        const std::wstring wanted = WantedOutput(settings_.device, &how);
        ComPtr<IMMDeviceEnumerator> en;
        const bool there = wanted.empty() ||
                           (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) &&
                            DeviceActive(en.Get(), wanted));
        if (!engine_ || (there && wanted != openedOn_)) {
            Reopen(engine_ ? L"the display is lit and the output meant for is back" : L"the display is lit and there was no output");
            return;
        }
    }
    if (!engine_) return;  // as it opens, Tick stops it if it is still dark
    if (dark) engine_->StopEngine();
    else engine_->StartEngine();
    ALOG(dark ? L"audio: the display is dark -- the output is let go" : L"audio: the display is lit -- the output is taken again");
}

void AudioSystem::SetLevel(float level) { level_ = std::clamp(level, 0.0f, 1.0f); }

float AudioSystem::EngineLevel() const { return EngineVoiceLevel() * engineDuck_; }

float AudioSystem::EngineVoiceLevel() const {
    if (!settings_.enabled) return 0.0f;
    return std::clamp((float)settings_.volume / 100.0f, 0.0f, 1.0f);
}

void AudioSystem::SetOwnProcess(DWORD pid) {
    if (pid == ownProcess_) return;
    ownProcess_ = pid;
    if (watch_) {
        std::lock_guard<std::mutex> l(watch_->lock);
        watch_->ownProcess = pid;
    }
}

void AudioSystem::Resume() {
    paused_ = false;
    if (track_ && track_->paused) {
        track_->voice->Start(0);
        track_->paused = false;
    }
}

bool AudioSystem::Recent(size_t count, std::vector<float> *mono, std::vector<float> *left, std::vector<float> *right,
                         float *rate) {
    if (!track_ || track_->stopping || track_->paused || !master_ || !count) return false;
    // Muted for other programs' sound: that sound is what is heard, and what a spectrum follows.
    if (yield_.yielding()) return false;
    Track &t = *track_;
    XAUDIO2_VOICE_STATE st{};
    t.voice->GetState(&st, 0);
    // As the track has it, faded in or out, and under none of the volumes: a spectrum follows the
    // music however loud it is turned.
    std::vector<float> l(count), r(count);
    if (t.stream) {
        // A web wallpaper's: what is playing now, as far behind the latest it was handed as what is
        // queued and not played yet.
        const size_t have = t.history.size() / 2;
        const uint64_t queued = t.submitted > st.SamplesPlayed ? t.submitted - st.SamplesPlayed : 0;
        if (have == 0) return false;
        const size_t end = have - (size_t)std::min<uint64_t>(queued, have - 1);
        count = std::min(count, end);
        l.resize(count);
        r.resize(count);
        for (size_t i = 0; i < count; ++i) {
            l[i] = t.history[(end - count + i) * 2] * t.gain;
            r[i] = t.history[(end - count + i) * 2 + 1] * t.gain;
        }
    } else {
        const uint64_t period = t.sequenced ? UINT64_MAX : t.loop.period();
        if (!st.SamplesPlayed || !period) return false;
        count = (size_t)std::min<uint64_t>(count, period);
        l.resize(count);
        r.resize(count);
        // The count frames up to the one playing now, as they were mixed, across a seam if need be;
        // silence before the loop's clock began.
        const uint64_t now = t.startFrame + st.SamplesPlayed;
        const uint64_t before = now < count ? count - now : 0;
        std::vector<int16_t> pcm(count * 2);
        if (!t.Mix(now - (count - before), count - before, pcm.data() + before * 2)) return false;
        const float scale = t.gain / 32768.0f;
        for (size_t i = 0; i < count; ++i) {
            l[i] = (float)pcm[i * 2] * scale;
            r[i] = (float)pcm[i * 2 + 1] * scale;
        }
    }
    if (mono) {
        mono->resize(count);
        for (size_t i = 0; i < count; ++i) (*mono)[i] = (l[i] + r[i]) * 0.5f;
    }
    if (left) *left = std::move(l);
    if (right) *right = std::move(r);
    *rate = (float)kRate;
    return true;
}

bool AudioSystem::TrackClock(double *seconds) const {
    if (!track_ || track_->stopping || !track_->follows) return false;
    XAUDIO2_VOICE_STATE st{};
    track_->voice->GetState(&st, 0);
    if (!st.SamplesPlayed) return false;
    *seconds = track_->startPosition + (double)st.SamplesPlayed / kRate;
    return true;
}

void AudioSystem::Tick(double pictureClock) {
    const ULONGLONG now = GetTickCount64();
    // Before a track can start below, so that one starting while the others play starts muted.
    if (watch_) {
        // Gives way at once; comes back only after the others have been quiet for a while.
        std::vector<soundyield::Session> look;
        bool fresh = false;
        {
            std::lock_guard<std::mutex> l(watch_->lock);
            if (watch_->looks != looksTaken_) {
                looksTaken_ = watch_->looks;
                look = watch_->look;
                fresh = true;
            }
        }
        const bool sounding = track_ && !track_->paused && !track_->stopping;
        const soundyield::Rule::Step step = yield_.Advance(now, fresh ? &look : nullptr, sounding);
        for (const soundyield::Session &s : step.ownHeard)
            ALOG(L"audio: %s is one of AnimeLogon's own programs -- its sound never mutes the sound track",
                 ProgramOf(s.pid).c_str());
        for (const soundyield::Session &s : step.echoes)
            ALOG(L"audio: %s only repeats AnimeLogon's own sound (it listens to the output) -- ignored from now on",
                 ProgramOf(s.pid).c_str());
        if (step.changed) {
            const bool yield = yield_.yielding();
            if (yield)
                ALOG(L"audio: %s is making sound -- the sound track is muted while it plays", ProgramOf(step.pid).c_str());
            else
                ALOG(L"audio: the other sound has stopped -- the sound track comes back");
            if (track_) track_->Duck(yield ? 0.0f : 1.0f, yield ? kYieldSeconds : kReturnSeconds);
            engineDuckFrom_ = engineDuck_;
            engineDuckTo_ = yield ? 0.0f : 1.0f;
            engineDuckAt_ = now;
            engineDuckMs_ = (ULONGLONG)((yield ? kYieldSeconds : kReturnSeconds) * 1000.0f);
        }
    }
    if (pending_ && pending_->done.load()) {
        // Keep the object alive past the unlock: resetting pending_ under its own lock would
        // drop the last reference and then unlock a destroyed mutex.
        std::shared_ptr<Pending> p = pending_;
        {
            std::lock_guard<std::mutex> l(p->lock);
            dll_ = p->dll;
            engine_ = p->engine;
            master_ = p->master;
            openedOn_ = p->id;
            p->dll = nullptr;
            p->engine = nullptr;
            p->master = nullptr;
        }
        pending_.reset();
        if (master_) Opened(pictureClock);
        if (engine_ && dark_) engine_->StopEngine();
        if (engine_) retryMs_ = 0;
    }
    // No output, and something waits to play: tried again every so often, as a device may come back.
    if (!engine_ && !pending_ && wantPlay_ && settings_.enabled && !dark_) {
        if (!retryMs_) retryMs_ = kRetryFirstMs, reopenedAt_ = now;
        if (now - reopenedAt_ >= retryMs_) {
            retryMs_ = std::min(retryMs_ * 2, kRetryMostMs);
            Reopen(L"there is no output and something waits to play");
            return;
        }
    }
    if (engine_ && lost_ && FAILED(lost_->error.load())) {
        ALOG(L"audio: the output went away (0x%08X)", (unsigned)lost_->error.load());
        Reopen(L"the output went away");
        return;
    }
    {
        const float k = engineDuckMs_ ? std::min(1.0f, (float)(now - engineDuckAt_) / (float)engineDuckMs_) : 1.0f;
        engineDuck_ = engineDuckFrom_ + (engineDuckTo_ - engineDuckFrom_) * k;
    }
    // The components' sounds that have finished let their voices go.
    effects_.erase(std::remove_if(effects_.begin(), effects_.end(), [](const std::unique_ptr<Effect> &e) { return e->Done(); }),
                   effects_.end());
    if (!track_) return;
    Track &t = *track_;
    const float k = t.fadeMs ? std::min(1.0f, (float)(now - t.fadeAt) / (float)t.fadeMs) : 1.0f;
    t.gain = t.from + (t.to - t.from) * k;
    const float d = t.duckMs ? std::min(1.0f, (float)(now - t.duckAt) / (float)t.duckMs) : 1.0f;
    t.duck = t.duckFrom + (t.duckTo - t.duckFrom) * d;
    t.voice->SetVolume(t.gain * t.duck * t.volume * level_ * (float)settings_.music.volume / 100.0f);
    if (t.stopping && k >= 1.0f) {
        track_.reset();
        return;
    }
    if (!t.paused && !t.Feed()) {
        ALOG(t.sequenced && !t.next ? L"audio: the music has ended" : L"audio: the sound track could not be read");
        track_.reset();
    }
}

std::wstring AudioSystem::ListeningDevice() {
    const std::wstring id = SignedInUserDefault();
    return id.empty() ? ReadRemembered() : id;
}

std::wstring AudioSystem::ListeningDevice(const std::wstring &chosen) {
    ComPtr<IMMDeviceEnumerator> en;
    if (!chosen.empty() && SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) &&
        DeviceActive(en.Get(), chosen))
        return chosen;
    return ListeningDevice();
}

void AudioSystem::RememberConsoleDefault() {
    const std::wstring id = SignedInUserDefault();
    if (id.empty() || id == ReadRemembered()) return;
    const std::string bytes = animelogon::ToUtf8(id);
    animelogon::secure::WriteBytes(RememberedPath(), bytes.data(), bytes.size());
}
