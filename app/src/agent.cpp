#include "agent.h"

#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>

#include <cmath>
#include <string>
#include <mutex>
#include <thread>
#include <atomic>

#pragma warning(push)
#pragma warning(disable : 4265 4946 5205)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#pragma warning(pop)

#include "animelogon/alc.h"
#include "animelogon/instance.h"
#include "animelogon/live.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/rotation.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "greeting.h"
#include "lockscreen.h"

namespace app {
namespace {

using namespace animelogon;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

constexpr DWORD kTickMs = 1000;
constexpr DWORD kListenMs = 100;  // how often, within a tick, the service is asked for an action
constexpr ULONGLONG kThemeMs = 5000;  // how often the theme in use is looked at again
constexpr double kDriftSeconds = 2.0;  // a position further than this from the expected one is sent

uint64_t NowTicks() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
}

// Whether any display's theme has a component that shows what is playing.
bool ThemeShowsMedia() {
    const Settings settings = rotation::LoadShown();
    if (!settings.media) return false;
    std::vector<std::wstring> monitors{L""};
    if (settings.monitorMode == MonitorMode::PerMonitor)
        for (const auto &[monitor, theme] : settings.screens) monitors.push_back(monitor);
    for (const std::wstring &monitor : monitors) {
        const auto resolved = ResolveTheme(settings,monitor);
        if (resolved.wallpaper && resolved.wallpaper->kind == WallpaperKind::Scene) return true;
        for (const ResolvedComponent &c : resolved.components)
            for (data::Source s : skin::SourcesOf(c.skin))
                if (s == data::Source::Media) return true;
    }
    return false;
}

// The name Windows shows for the app with this AppUserModelID: Start's own.
std::wstring AppName(const std::wstring &aumid) {
    if (aumid.empty()) return {};
    IShellItem *item = nullptr;
    std::wstring name;
    if (SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, KF_FLAG_DONT_VERIFY, aumid.c_str(), IID_PPV_ARGS(&item)))) {
        wchar_t *display = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &display))) {
            name = display;
            CoTaskMemFree(display);
        }
        item->Release();
    }
    // Apps without a Start entry are known by their program file.
    if (name.empty() || name == aumid) {
        name = aumid;
        if (name.size() > 4 && EqualsNoCase(std::wstring_view(name).substr(name.size() - 4), L".exe")) name.resize(name.size() - 4);
        if (name.find(L'!') != std::wstring::npos || name.find(L'\\') != std::wstring::npos) name.clear();
    }
    return name;
}

uint64_t FileTimeOf(const winrt::Windows::Foundation::DateTime &t) {
    const FILETIME ft = winrt::clock::to_file_time(t);
    return (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
}

// What is playing now, as the media controls report it.
data::Media Read(const GlobalSystemMediaTransportControlsSessionManager &manager, bool metadata = true) {
    data::Media m;
    const GlobalSystemMediaTransportControlsSession session = manager.GetCurrentSession();
    if (!session) return m;
    const auto playback = session.GetPlaybackInfo();
    switch (playback.PlaybackStatus()) {
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing: m.state = data::MediaState::Playing; break;
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused: m.state = data::MediaState::Paused; break;
    default: return m;  // stopped, closed, changing: nothing to show
    }
    if (metadata) {
        const auto properties = session.TryGetMediaPropertiesAsync().get();
        if (properties) {
            m.title = data::CleanText(std::wstring(properties.Title()));
            m.artist = data::CleanText(std::wstring(properties.Artist()));
            m.album = data::CleanText(std::wstring(properties.AlbumTitle()));
        }
        if (m.title.empty()) return data::Media{};
        m.app = data::CleanText(AppName(std::wstring(session.SourceAppUserModelId())));
    }
    if (const auto rate = playback.PlaybackRate()) m.rate = std::max(0.0, rate.Value());
    const auto timeline = session.GetTimelineProperties();
    const double start = std::chrono::duration<double>(timeline.StartTime()).count();
    const double end = std::chrono::duration<double>(timeline.EndTime()).count();
    m.duration = end > start ? end - start : 0.0;
    m.position = std::max(0.0, std::chrono::duration<double>(timeline.Position()).count() - start);
    const uint64_t updated = FileTimeOf(timeline.LastUpdatedTime());
    m.at = updated > 0 && updated <= NowTicks() ? updated : NowTicks();
    return m;
}

// Where `m` says playback is at `now`.
double PositionAt(const data::Media &m, uint64_t now) {
    double p = m.position;
    if (m.state == data::MediaState::Playing && now > m.at) p += (double)(now - m.at) / 1e7 * m.rate;
    return p;
}

// Whether `next` says something the service does not know from `sent`.
bool Differs(const data::Media &sent, const data::Media &next) {
    if (sent.state != next.state || sent.title != next.title || sent.artist != next.artist || sent.album != next.album ||
        sent.app != next.app || sent.duration != next.duration || sent.rate != next.rate)
        return true;
    if (next.state == data::MediaState::None) return false;
    const uint64_t now = NowTicks();
    return std::fabs(PositionAt(sent, now) - PositionAt(next, now)) > kDriftSeconds;
}

// The agent's link to the service (live.h): what plays goes up, and what the lock screen asks of it
// comes down, looked for without waiting.
class Pipe {
public:
    ~Pipe() { Close(); }
    bool Send(const std::string &message) {
        if (!Open()) return false;
        DWORD wrote = 0;
        if (WriteFile(h_, message.data(), (DWORD)message.size(), &wrote, nullptr) && wrote == message.size()) return true;
        Close();
        return false;
    }
    // The action the service passed down, if one is waiting; empty otherwise.
    std::wstring Take() {
        if (h_ == INVALID_HANDLE_VALUE) return {};
        DWORD waiting = 0;
        if (!PeekNamedPipe(h_, nullptr, 0, nullptr, &waiting, nullptr)) {
            Close();
            return {};
        }
        if (!waiting) return {};
        char buffer[live::kMaxActionBytes];
        DWORD read = 0;
        if (!ReadFile(h_, buffer, sizeof(buffer), &read, nullptr)) {
            Close();  // longer than any action: not the service
            return {};
        }
        return FromUtf8(std::string_view(buffer, read));
    }
    void Close() {
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }

private:
    bool Open() {
        if (h_ != INVALID_HANDLE_VALUE) return true;
        h_ = CreateFileW(live::kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) return false;
        // Only the service, in session 0, serves it: a pipe of that name made by anything else is
        // left alone.
        ULONG server = 0;
        DWORD mode = PIPE_READMODE_MESSAGE;
        if (!GetNamedPipeServerSessionId(h_, &server) || server != 0 || !SetNamedPipeHandleState(h_, &mode, nullptr, nullptr)) {
            Close();
            return false;
        }
        return true;
    }

    HANDLE h_ = INVALID_HANDLE_VALUE;
};

// Carries out what the lock screen asked of what plays, with Windows' media controls: true when
// the app playing took it.
bool Carry(const GlobalSystemMediaTransportControlsSessionManager &manager, const alc::MediaAction &a) {
    const GlobalSystemMediaTransportControlsSession session = manager.GetCurrentSession();
    if (!session) return false;
    using What = alc::MediaAction::What;
    switch (a.what) {
    case What::Toggle: return session.TryTogglePlayPauseAsync().get();
    case What::Play: return session.TryPlayAsync().get();
    case What::Pause: return session.TryPauseAsync().get();
    case What::Next: return session.TrySkipNextAsync().get();
    case What::Previous: return session.TrySkipPreviousAsync().get();
    default: break;
    }
    // A position on the track's own timeline, which may not start at 0.
    const data::Media now = Read(manager, false);
    const double to = alc::SeekTo(a, PositionAt(now, NowTicks()), now.duration);
    if (now.state == data::MediaState::None || to < 0.0) return false;
    const int64_t start = session.GetTimelineProperties().StartTime().count();
    return session.TryChangePlaybackPositionAsync(start + (int64_t)std::llround(to * 1e7)).get();
}

}  // namespace

struct PreviewMedia::State {
    std::mutex mutex;
    std::atomic<ULONGLONG> wanted{0};
    std::atomic<bool> ready{false};
    data::Media media;
    HANDLE stop = CreateEventW(nullptr,TRUE,FALSE,nullptr);
    std::thread worker;
    State() {
        worker=std::thread([this] {
            const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
            while (WaitForSingleObject(stop,500) == WAIT_TIMEOUT) {
                data::Media next;
                const bool active=wanted.load() > GetTickCount64();
                try {
                    if (active) {
                        if (!manager) manager=GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
                        next=Read(manager,false);
                    } else manager=nullptr;
                } catch (...) { manager=nullptr; }
                std::lock_guard<std::mutex> lock(mutex); media=std::move(next); ready=active;
            }
            manager=nullptr; if (SUCCEEDED(com)) CoUninitialize();
        });
    }
    ~State() { SetEvent(stop); worker.join(); CloseHandle(stop); }
};
PreviewMedia::PreviewMedia() = default;
PreviewMedia::~PreviewMedia() = default;
data::Media PreviewMedia::Get(bool enabled, bool *ready) {
    if (!enabled) { if (s_) s_->wanted=0; if (ready) *ready=true; return {}; }
    if (!s_) s_=std::make_unique<State>();
    const auto now=GetTickCount64();
    if (s_->wanted.exchange(now+1500) <= now) s_->ready=false;
    if (ready) *ready=s_->ready.load();
    std::lock_guard<std::mutex> lock(s_->mutex); return s_->media;
}

int RunAgent() {
    instance::Guard only;
    if (only.Acquire(L"Local\\AnimeLogon.Agent") == instance::Result::AlreadyRunning) return 0;
    if (paths::CreateDirectories(paths::UserDataDir())) log::Open(paths::UserDataDir() + L"\\agent.log");
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
    lockscreen::Keeper keeper;
    // A scene's greeting once the person reaches the desktop, on a thread of its own (greeting.h).
    Greeter greeter;
    greeter.Start();
    Pipe pipe;
    live::Live sent;
    bool connected = false, showing = false;
    ULONGLONG themeAt = 0;
    ALOG(L"agent: started");
    for (;;) {
        // The sign-in background: the person's lock screen picture follows the theme shown.
        try {
            keeper.Tick();
        } catch (const winrt::hresult_error &e) {
            ALOG(L"agent: the lock screen picture could not be looked at (0x%08X)", (unsigned)e.code());
        }
        const ULONGLONG tick = GetTickCount64();
        if (!themeAt || tick - themeAt >= kThemeMs) {
            themeAt = tick;
            const bool shows = ThemeShowsMedia();
            if (shows != showing) ALOG(L"agent: the theme in use %s what is playing", shows ? L"shows" : L"does not show");
            showing = shows;
        }
        live::Live next;
        if (showing) {
            try {
                if (!manager) manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
                next.media = Read(manager);
            } catch (const winrt::hresult_error &e) {
                ALOG(L"agent: the media controls could not be read (0x%08X)", (unsigned)e.code());
                manager = nullptr;
            }
        }
        if (!connected || Differs(sent.media, next.media)) {
            const bool ok = pipe.Send(live::Serialize(next, false));
            if (ok != connected) ALOG(L"agent: %s the service", ok ? L"connected to" : L"cannot reach");
            connected = ok;
            if (ok) sent = next;
        }
        // Until the next tick, what the lock screen asks: carried out, then what plays is read again
        // at once, so the lock screen shows what it did.
        for (DWORD waited = 0; waited < kTickMs; waited += kListenMs) {
            const std::wstring asked = pipe.Take();
            alc::MediaAction action;
            if (asked.empty() || !alc::ParseMediaAction(asked, &action)) {
                if (!asked.empty()) ALOG(L"agent: the service passed down something that is not an action -- left");
                Sleep(kListenMs);
                continue;
            }
            bool done = false;
            try {
                if (!manager) manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
                done = Carry(manager, action);
            } catch (const winrt::hresult_error &e) {
                ALOG(L"agent: %s could not be carried out (0x%08X)", asked.c_str(), (unsigned)e.code());
                manager = nullptr;
            }
            ALOG(L"agent: the lock screen asked for %s -- %s", asked.c_str(), done ? L"done" : L"nothing plays that takes it");
            break;
        }
    }
}

}  // namespace app
