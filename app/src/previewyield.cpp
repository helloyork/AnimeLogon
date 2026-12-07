#include "previewyield.h"

#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/log.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr DWORD kLookMs = 200;
// What counts as another program making sound, as on the logon screen (overlay/src/audio.cpp): one of
// its sessions peaking above -60 dBFS. A player paused with its stream open does not count.
constexpr float kAudiblePeak = 0.001f;
constexpr float kYieldSeconds = 0.5f, kReturnSeconds = 1.5f;

// Whether process `pid` is this process or one it started, or one they started in turn: a WebView2
// page's audio process, a plugin's program. `parents` maps every process to its parent.
bool OwnTree(DWORD pid, const std::map<DWORD, DWORD> &parents) {
    const DWORD self = GetCurrentProcessId();
    for (int depth = 0; pid && depth < 16; ++depth) {
        if (pid == self) return true;
        const auto up = parents.find(pid);
        if (up == parents.end() || up->second == pid) return false;
        pid = up->second;
    }
    return false;
}

std::map<DWORD, DWORD> Parents() {
    std::map<DWORD, DWORD> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W e{sizeof(e)};
    for (BOOL more = Process32FirstW(snap, &e); more; more = Process32NextW(snap, &e)) out[e.th32ProcessID] = e.th32ParentProcessID;
    CloseHandle(snap);
    return out;
}

// Every audio session on this person's default output but Windows' system sounds, whether each is
// making sound, and whether it is the app's own. `own` remembers that by session, so that the process
// list is read only when a new session appears.
std::vector<soundyield::Session> Look(IMMDeviceEnumerator *devices, std::map<std::wstring, bool> *own) {
    std::vector<soundyield::Session> look;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<IAudioSessionEnumerator> sessions;
    int count = 0;
    // The default asked for each time, so that it follows the person changing it; a manager made afresh
    // each time, as one kept would not hear of sessions begun after it.
    if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
        FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager)) ||
        FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&count)))
        return look;
    std::map<DWORD, DWORD> parents;
    bool parentsRead = false;
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> control;
        ComPtr<IAudioSessionControl2> control2;
        if (FAILED(sessions->GetSession(i, &control)) || FAILED(control.As(&control2)) ||
            control2->IsSystemSoundsSession() == S_OK)
            continue;
        soundyield::Session s;
        if (control2->GetProcessId(&s.pid) != S_OK) s.pid = 0;
        LPWSTR id = nullptr;
        if (FAILED(control2->GetSessionInstanceIdentifier(&id)) || !id) continue;
        s.id = id;
        CoTaskMemFree(id);
        auto known = own->find(s.id);
        if (known == own->end()) {
            if (!parentsRead) parents = Parents(), parentsRead = true;
            known = own->emplace(s.id, s.pid && OwnTree(s.pid, parents)).first;
        }
        s.own = known->second;
        // A WebView2 page's audio process and a plugin's program play sound; this process may also be
        // listening to the output, for a spectrum, and its meter says nothing then.
        s.ours = s.own && s.pid && s.pid != GetCurrentProcessId();
        AudioSessionState state = AudioSessionStateInactive;
        ComPtr<IAudioMeterInformation> meter;
        float peak = 0.0f;
        s.audible = SUCCEEDED(control->GetState(&state)) && state == AudioSessionStateActive && SUCCEEDED(control.As(&meter)) &&
                    SUCCEEDED(meter->GetPeakValue(&peak)) && peak > kAudiblePeak;
        look.push_back(std::move(s));
    }
    for (auto it = own->begin(); it != own->end();) {
        bool present = false;
        for (const soundyield::Session &s : look) present = present || s.id == it->first;
        it = present ? std::next(it) : own->erase(it);
    }
    return look;
}

}  // namespace

// The watching thread's side: its latest look, and the word to stop.
struct PreviewYield::Shared {
    std::atomic<bool> stop{false};
    std::mutex lock;
    std::vector<soundyield::Session> look;  // under lock
    uint64_t looks = 0;                     // under lock
};

PreviewYield::~PreviewYield() {
    if (shared_) shared_->stop = true;
}

void PreviewYield::Want(bool sounding) {
    wanted_ = GetTickCount64();
    sounding_ = sounding;
    if (shared_) return;
    auto shared = std::make_shared<Shared>();
    shared_ = shared;
    std::thread([shared] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            ComPtr<IMMDeviceEnumerator> devices;
            std::map<std::wstring, bool> own;
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices)))) {
                while (!shared->stop) {
                    std::vector<soundyield::Session> seen = Look(devices.Get(), &own);
                    {
                        std::lock_guard<std::mutex> l(shared->lock);
                        shared->look = std::move(seen);
                        ++shared->looks;
                    }
                    for (DWORD slept = 0; slept < kLookMs && !shared->stop; slept += 50) Sleep(50);
                }
            }
        }
        if (com == S_OK || com == S_FALSE) CoUninitialize();
    }).detach();
}

void PreviewYield::Advance() {
    const ULONGLONG now = GetTickCount64();
    std::vector<soundyield::Session> look;
    bool fresh = false;
    if (shared_) {
        std::lock_guard<std::mutex> l(shared_->lock);
        if (shared_->looks != looksTaken_) {
            looksTaken_ = shared_->looks;
            look = shared_->look;
            fresh = true;
        }
    }
    const soundyield::Rule::Step step = rule_.Advance(now, fresh ? &look : nullptr, sounding_);
    if (step.changed) {
        const bool yield = rule_.yielding();
        ALOG(yield ? L"preview: another program is making sound -- the previews' sound is muted while it plays"
                   : L"preview: the other sound has stopped -- the previews' sound comes back");
        from_ = duck_;
        to_ = yield ? 0.0f : 1.0f;
        fadeAt_ = now;
        fadeMs_ = (ULONGLONG)((yield ? kYieldSeconds : kReturnSeconds) * 1000.0f);
    }
    const float k = fadeMs_ ? std::min(1.0f, (float)(now - fadeAt_) / (float)fadeMs_) : 1.0f;
    duck_ = from_ + (to_ - from_) * k;
}

float PreviewYield::Level() {
    Advance();
    return duck_;
}

bool PreviewYield::Yielding() {
    Advance();
    return rule_.yielding();
}

void PreviewYield::Idle() {
    if (!shared_ || GetTickCount64() - wanted_ < kIdleMs) return;
    shared_->stop = true;
    shared_.reset();
    // Nothing plays: the next sound starts at full. Programs found to listen stay known.
    rule_.Restart();
    looksTaken_ = 0;
    duck_ = from_ = to_ = 1.0f;
    fadeMs_ = 0;
}
