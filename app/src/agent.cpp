#include "agent.h"

#include <windows.h>
#include <knownfolders.h>
#include <mmdeviceapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <cmath>
#include <string>
#include <mutex>
#include <thread>
#include <atomic>
#include <vector>

#pragma warning(push)
#pragma warning(disable : 4265 4946 5205)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#pragma warning(pop)

#include "agentbackends.h"
#include "agentpictures.h"
#include "agentsession.h"
#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/instance.h"
#include "animelogon/live.h"
#include "animelogon/liveoutput.h"
#include "animelogon/livepicture.h"
#include "animelogon/log.h"
#include "animelogon/mediasessions.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/rotation.h"
#include "animelogon/sandbox.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "greeting.h"
#include "lockscreen.h"

namespace app {
namespace {

using namespace animelogon;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionMediaProperties;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackInfo;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

constexpr DWORD kTickMs = 1000;
constexpr DWORD kListenMs = 100;  // how often, within a tick, the service is asked for an action
constexpr ULONGLONG kThemeMs = 5000;  // how often the theme in use is looked at again
constexpr double kDriftSeconds = 2.0;  // a position further than this from the expected one is sent
// How often the cover of the track playing is looked at again: each tick for the first seconds of a
// track, as some apps give the cover a moment after the title, and every few seconds after that.
constexpr ULONGLONG kCoverSettlingMs = 4000, kCoverMs = 5000;
constexpr ULONGLONG kAccountPictureMs = 10000;  // how often the account picture is looked at again

uint64_t NowTicks() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
}

// What the themes in use show of this person's session: what is playing, its cover, their account
// picture, their notifications, next calendar event and focus. While settings.ini's `media` is off,
// not what plays nor its cover: the service takes neither then.
struct Shows {
    bool media = false, cover = false, picture = false;
    bool notifications = false, calendar = false, focus = false;
    bool operator!=(const Shows &o) const {
        return media != o.media || cover != o.cover || picture != o.picture || notifications != o.notifications ||
               calendar != o.calendar || focus != o.focus;
    }
};

Shows ThemeShows() {
    Shows shows;
    const Settings settings = rotation::LoadShown();
    std::vector<std::wstring> monitors{L""};
    if (settings.monitorMode == MonitorMode::PerMonitor)
        for (const auto &[monitor, theme] : settings.screens) monitors.push_back(monitor);
    for (const std::wstring &monitor : monitors) {
        const auto resolved = ResolveTheme(settings,monitor);
        if (resolved.wallpaper && resolved.wallpaper->kind == WallpaperKind::Scene) shows.media = true;
        for (const ResolvedComponent &c : resolved.components) {
            for (data::Source s : skin::SourcesOf(c.skin))
                if (s == data::Source::Media) shows.media = true;
            if (c.skin.format2) {
                const alc::Reads reads = alc::ReadsOf(*c.skin.format2);
                shows.cover = shows.cover || reads.cover;
                shows.picture = shows.picture || reads.picture;
                shows.notifications = shows.notifications || reads.notifications;
                shows.calendar = shows.calendar || reads.calendar;
                shows.focus = shows.focus || reads.focus;
            }
        }
    }
    // The cover is of what plays, so what plays is read for it.
    shows.media = shows.media || shows.cover;
    if (!settings.media) shows.media = shows.cover = false;
    return shows;
}

// The bytes of the thumbnail the app playing gives, at most userpictures::kMaxSourceBytes; none when
// it gives none.
std::vector<uint8_t> ThumbnailBytes(const GlobalSystemMediaTransportControlsSessionMediaProperties &properties) {
    const auto reference = properties.Thumbnail();
    if (!reference) return {};
    const auto stream = reference.OpenReadAsync().get();
    const uint64_t size = stream.Size();
    if (size == 0 || size > userpictures::kMaxSourceBytes) return {};
    winrt::Windows::Storage::Streams::DataReader reader(stream);
    const uint32_t got = reader.LoadAsync((uint32_t)size).get();
    std::vector<uint8_t> bytes(got);
    if (got) reader.ReadBytes(bytes);
    return bytes;
}

// A picture as last sent to the service, so that it is sent again only when it changes; unknown
// after the link breaks, as the service forgets the pictures of an agent that went away.
struct SentPicture {
    bool known = false, has = false;
    uint64_t id = 0;
    bool Differs(const data::Picture &p) const { return known ? has != p.has() || (has && id != p.id) : p.has(); }
};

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

// While an app closes, its session is still listed and Windows may give nothing for its playback or its timeline:
// calling either then would end the program, so each is looked at first.
GlobalSystemMediaTransportControlsSessionPlaybackStatus StatusOf(const GlobalSystemMediaTransportControlsSessionPlaybackInfo &playback) {
    return playback ? playback.PlaybackStatus() : GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed;
}

// The session what plays is read from and the lock screen's presses go to (mediasessions.h Choose):
// the one playing, not merely the one Windows calls current, kept while another plays as well.
class Picker {
public:
    GlobalSystemMediaTransportControlsSession Pick(const GlobalSystemMediaTransportControlsSessionManager &manager) {
        const GlobalSystemMediaTransportControlsSession current = manager.GetCurrentSession();
        const std::wstring currentApp = current ? std::wstring(current.SourceAppUserModelId()) : std::wstring();
        std::vector<GlobalSystemMediaTransportControlsSession> sessions;
        std::vector<mediasessions::Seen> seen;
        for (const GlobalSystemMediaTransportControlsSession &session : manager.GetSessions()) {
            mediasessions::Seen s;
            s.app = std::wstring(session.SourceAppUserModelId());
            switch (StatusOf(session.GetPlaybackInfo())) {
            case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing: s.state = data::MediaState::Playing; break;
            case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused: s.state = data::MediaState::Paused; break;
            default: break;
            }
            s.current = current && s.app == currentApp;
            sessions.push_back(session);
            seen.push_back(std::move(s));
        }
        const int chosen = mediasessions::Choose(seen, last_);
        if (chosen < 0) return current;  // none plays or is paused: what Windows has, which says so
        last_ = seen[chosen].app;
        return sessions[chosen];
    }

private:
    std::wstring last_;  // the app of the session picked last
};

// What `session` is playing now, as the media controls report it; with `metadata`, `found` (optional)
// gets the properties it was read from, which hold its cover.
data::Media Read(const GlobalSystemMediaTransportControlsSession &session, bool metadata = true,
                 GlobalSystemMediaTransportControlsSessionMediaProperties *found = nullptr) {
    data::Media m;
    if (!session) return m;
    const auto playback = session.GetPlaybackInfo();
    switch (StatusOf(playback)) {
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing: m.state = data::MediaState::Playing; break;
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused: m.state = data::MediaState::Paused; break;
    default: return m;  // stopped, closed, changing: nothing to show
    }
    if (metadata) {
        const auto properties = session.TryGetMediaPropertiesAsync().get();
        if (found) *found = properties;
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
    if (!timeline) return data::Media{};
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

// This person's default output (animelogon/liveoutput.h): the endpoint id Windows gives them for
// eRender and eConsole, empty when they have none. Asked here, in their own process and as them, so
// that the lock screen, which runs as SYSTEM, never has to take on their identity to ask. One
// enumerator is kept, and made again when asking it fails (the audio service restarted).
class DefaultOutput {
public:
    std::wstring Now() {
        if (!en_ && FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&en_))))
            return {};
        Microsoft::WRL::ComPtr<IMMDevice> device;
        const HRESULT hr = en_->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        LPWSTR id = nullptr;
        if (FAILED(hr) || FAILED(device->GetId(&id)) || !id) {
            if (hr != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) en_.Reset();  // not merely no output at all
            return {};
        }
        std::wstring out = id;
        CoTaskMemFree(id);
        return out;
    }

private:
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> en_;
};

// Carries out what the lock screen asked of what plays, with Windows' media controls, on the session
// it shows (Picker): true when the app took it.
bool Carry(const GlobalSystemMediaTransportControlsSession &session, const alc::MediaAction &a) {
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
    const data::Media now = Read(session, false);
    const double to = alc::SeekTo(a, PositionAt(now, NowTicks()), now.duration);
    if (now.state == data::MediaState::None || to < 0.0) return false;
    const auto timeline = session.GetTimelineProperties();
    if (!timeline) return false;
    return session.TryChangePlaybackPositionAsync(timeline.StartTime().count() + (int64_t)std::llround(to * 1e7)).get();
}

}  // namespace

struct PreviewMedia::State {
    std::mutex mutex;
    // Until when what plays, and its cover, are still wanted (GetTickCount64).
    std::atomic<ULONGLONG> wanted{0}, coverWanted{0};
    std::atomic<bool> ready{false};
    data::Media media;
    data::Picture cover;
    HANDLE stop = CreateEventW(nullptr,TRUE,FALSE,nullptr);
    std::thread worker;
    State() {
        worker=std::thread([this] {
            const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
            Picker picker;
            mediasessions::Hold hold;
            // The cover as the agent keeps it (RunAgent): which track it is of, when it was looked at,
            // a hash of the thumbnail's bytes, so that one that has not changed is not decoded again.
            std::wstring coverTrack;
            ULONGLONG coverTrackAt=0, coverAt=0;
            uint64_t coverRaw=0;
            data::Picture read;
            while (WaitForSingleObject(stop,500) == WAIT_TIMEOUT) {
                data::Media next;
                const ULONGLONG tick=GetTickCount64();
                const bool active=wanted.load() > tick;
                const bool covers=active && coverWanted.load() > tick;
                GlobalSystemMediaTransportControlsSessionMediaProperties properties{nullptr};
                try {
                    if (active) {
                        if (!manager) manager=GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
                        next=Read(picker.Pick(manager),true,covers ? &properties : nullptr);
                    } else manager=nullptr;
                } catch (...) { manager=nullptr; next={}; properties=nullptr; }
                // Between two tracks the last one is held, its cover with it (mediasessions.h Hold).
                bool held=false;
                next=hold.Next(next,tick,&held);
                if (held) {
                    // the cover stays as it is
                } else if (!covers || next.state == data::MediaState::None || !properties) {
                    coverTrack.clear();
                    coverRaw=0;
                    read={};
                } else {
                    const std::wstring track=next.title + L"\n" + next.artist + L"\n" + next.album + L"\n" + next.app;
                    if (track != coverTrack) {
                        coverTrack=track;
                        coverTrackAt=tick;
                        coverAt=0;
                    }
                    if (!coverAt || tick - coverAt >= (tick - coverTrackAt < kCoverSettlingMs ? kTickMs : kCoverMs)) {
                        coverAt=tick;
                        std::vector<uint8_t> bytes;
                        try { bytes=ThumbnailBytes(properties); } catch (...) {}
                        const uint64_t raw=bytes.empty() ? 0 : data::PictureId(0, 0, bytes.data(), bytes.size());
                        if (raw != coverRaw) {
                            coverRaw=raw;
                            read=bytes.empty() ? data::Picture{} : userpictures::Decode(bytes.data(), bytes.size(), nullptr);
                        }
                    }
                }
                std::lock_guard<std::mutex> lock(mutex);
                media=std::move(next);
                cover=read;
                // Ready once what is wanted now has been read: a cover wanted only since this round
                // began is read in the next.
                ready=active && (covers || coverWanted.load() <= GetTickCount64());
            }
            manager=nullptr; if (SUCCEEDED(com)) CoUninitialize();
        });
    }
    ~State() { SetEvent(stop); worker.join(); CloseHandle(stop); }
};
PreviewMedia::PreviewMedia() = default;
PreviewMedia::~PreviewMedia() = default;
data::Media PreviewMedia::Get(bool enabled, bool *ready, data::Picture *cover) {
    if (cover) *cover = {};
    if (!enabled) { if (s_) s_->wanted=s_->coverWanted=0; if (ready) *ready=true; return {}; }
    if (!s_) s_=std::make_unique<State>();
    const auto now=GetTickCount64();
    if (s_->wanted.exchange(now+1500) <= now) s_->ready=false;
    if (cover && s_->coverWanted.exchange(now+1500) <= now) s_->ready=false;
    if (ready) *ready=s_->ready.load();
    std::lock_guard<std::mutex> lock(s_->mutex);
    if (cover) *cover=s_->cover;
    return s_->media;
}

int RunAgent() {
    instance::Guard only;
    if (only.Acquire(L"Local\\AnimeLogon.Agent") == instance::Result::AlreadyRunning) return 0;
    if (paths::CreateDirectories(paths::UserDataDir())) log::Open(paths::UserDataDir() + L"\\agent.log");
    // The sandbox profiles an earlier agent left in this account when it was ended from outside --
    // the console moved to another session, a shutdown -- with its backends running, and those of
    // a settings app that crashed (sandbox::SweepLeftovers).
    if (const int n = sandbox::SweepLeftovers()) ALOG(L"agent: %d sandbox profiles left behind deleted", n);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
    Picker picker;  // which session is shown, and steered from the lock screen
    mediasessions::Hold hold;
    lockscreen::Keeper keeper;
    // A scene's greeting once the person reaches the desktop, on a thread of its own (greeting.h).
    Greeter greeter;
    greeter.Start();
    // Format 2 components' backends on this person's lock screen, on a thread of their own.
    AgentBackends backends;
    backends.Start();
    Pipe pipe;
    live::Live sent;
    bool connected = false;
    Shows showing;
    ULONGLONG themeAt = 0;
    // The cover of the track playing: which track it is of, when it was looked at, a hash of the
    // thumbnail's bytes (so a thumbnail that has not changed is not decoded again), the picture.
    std::wstring coverTrack;
    ULONGLONG coverTrackAt = 0, coverAt = 0;
    uint64_t coverRaw = 0;
    data::Picture cover;
    // The account picture: the file it was read from, when that was looked at, the picture.
    userpictures::Stamp accountStamp;
    ULONGLONG accountAt = 0;
    data::Picture account;
    SentPicture sentCover, sentAccount;
    // The notifications, next calendar event and focus, read on a thread of their own, sent as they
    // change and again after the link broke.
    SessionReader sessionReader;
    sessiondata::SessionData sessionNow;
    bool sessionSent = false;
    // This person's default output, looked at each tick and sent as it changes and again after the
    // link broke, so that it is current when the screen is locked (liveoutput.h).
    DefaultOutput defaultOutput;
    std::wstring outputNow;
    bool outputSent = false;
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
            const Shows shows = ThemeShows();
            if (shows.media != showing.media) ALOG(L"agent: the theme in use %s what is playing", shows.media ? L"shows" : L"does not show");
            if (shows.cover != showing.cover) ALOG(L"agent: the theme in use %s its cover", shows.cover ? L"shows" : L"does not show");
            if (shows.picture != showing.picture)
                ALOG(L"agent: the theme in use %s the account picture", shows.picture ? L"shows" : L"does not show");
            if (shows.notifications != showing.notifications || shows.calendar != showing.calendar || shows.focus != showing.focus)
                ALOG(L"agent: the theme in use reads notifications %d, the calendar %d, focus %d", shows.notifications, shows.calendar,
                     shows.focus);
            showing = shows;
        }
        live::Live next;
        GlobalSystemMediaTransportControlsSessionMediaProperties properties{nullptr};
        if (showing.media) {
            try {
                if (!manager) manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
                next.media = Read(picker.Pick(manager), true, showing.cover ? &properties : nullptr);
            } catch (const winrt::hresult_error &e) {
                ALOG(L"agent: the media controls could not be read (0x%08X)", (unsigned)e.code());
                manager = nullptr;
            }
        }
        // Between two tracks the last one is held, its cover with it (mediasessions.h Hold).
        bool held = false;
        if (showing.media) next.media = hold.Next(next.media, tick, &held);
        else hold = {};
        // The cover, read and decoded here, as this person: looked at again as the track changes and
        // every so often, decoded only when its bytes have changed.
        if (held) {
            // the cover stays as it is
        } else if (!showing.cover || next.media.state == data::MediaState::None || !properties) {
            coverTrack.clear();
            coverRaw = 0;
            cover = {};
        } else {
            const std::wstring track = next.media.title + L"\n" + next.media.artist + L"\n" + next.media.album + L"\n" + next.media.app;
            if (track != coverTrack) {
                coverTrack = track;
                coverTrackAt = tick;
                coverAt = 0;
            }
            if (!coverAt || tick - coverAt >= (tick - coverTrackAt < kCoverSettlingMs ? kTickMs : kCoverMs)) {
                coverAt = tick;
                std::vector<uint8_t> bytes;
                try {
                    bytes = ThumbnailBytes(properties);
                } catch (const winrt::hresult_error &e) {
                    ALOG(L"agent: the cover could not be read (0x%08X)", (unsigned)e.code());
                }
                const uint64_t raw = bytes.empty() ? 0 : data::PictureId(0, 0, bytes.data(), bytes.size());
                if (raw != coverRaw) {
                    coverRaw = raw;
                    std::wstring why;
                    cover = bytes.empty() ? data::Picture{} : userpictures::Decode(bytes.data(), bytes.size(), &why);
                    if (!bytes.empty() && !cover.has()) ALOG(L"agent: the cover %s -- none sent", why.c_str());
                }
            }
        }
        // The account picture, from the file Windows keeps it in, read again when that changes.
        if (!showing.picture) {
            accountStamp = {};
            account = {};
            accountAt = 0;
        } else if (!accountAt || tick - accountAt >= kAccountPictureMs) {
            accountAt = tick;
            const userpictures::Stamp now = userpictures::AccountPicture();
            if (!(now == accountStamp) || (!account.has() && !now.path.empty())) {
                accountStamp = now;
                std::wstring why;
                account = userpictures::ReadAccountPicture(now, &why);
                if (!account.has()) ALOG(L"agent: the account picture: %s", why.c_str());
            }
        }
        if (!connected || Differs(sent.media, next.media)) {
            const bool ok = pipe.Send(live::Serialize(next, false));
            if (ok != connected) ALOG(L"agent: %s the service", ok ? L"connected to" : L"cannot reach");
            connected = ok;
            if (ok) sent = next;
        }
        // The pictures after the words, each only as it changes; after the link broke, again.
        auto sendPicture = [&](live::PictureKind kind, const data::Picture &picture, SentPicture &was) {
            if (!connected) {
                was = {};
                return;
            }
            if (!was.Differs(picture)) return;
            if (!pipe.Send(live::PictureMessage(kind, picture))) {
                ALOG(L"agent: cannot reach the service");
                connected = false;
                was = {};
                return;
            }
            was = {true, picture.has(), picture.id};
            if (picture.has())
                ALOG(L"agent: sent %s, %dx%d, %016llx", live::PictureName(kind), picture.width, picture.height, (unsigned long long)picture.id);
            else
                ALOG(L"agent: sent %s: none now", live::PictureName(kind));
        };
        sendPicture(live::PictureKind::Cover, cover, sentCover);
        sendPicture(live::PictureKind::User, account, sentAccount);
        sessionReader.Want(showing.notifications, showing.calendar, showing.focus);
        const bool sessionChanged = sessionReader.Take(&sessionNow);
        const bool sessionWanted = showing.notifications || showing.calendar || showing.focus;
        if (!connected) {
            sessionSent = false;
        } else if (sessionChanged || (!sessionSent && sessionWanted)) {
            if (pipe.Send(sessiondata::Serialize(sessionNow, false))) {
                if (!sessionSent) ALOG(L"agent: sent the notifications, calendar and focus");
                sessionSent = true;
            } else {
                ALOG(L"agent: cannot reach the service");
                connected = false;
                sessionSent = false;
            }
        }
        live::Output output;
        output.device = defaultOutput.Now();
        if (!live::IsEndpointId(output.device)) output.device.clear();
        if (!connected) {
            outputSent = false;
        } else if (!outputSent || output.device != outputNow) {
            if (pipe.Send(live::SerializeOutput(output, false))) {
                ALOG(L"agent: sent the default output: %s", output.device.empty() ? L"none" : output.device.c_str());
                outputSent = true;
                outputNow = output.device;
            } else {
                ALOG(L"agent: cannot reach the service");
                connected = false;
                outputSent = false;
            }
        }
        // Until the next tick, what the lock screen asks: everything it has asked by now, carried out in
        // order -- but a play or pause a later one makes moot (alc::MediaActionsToCarry), so presses
        // faster than the app answers end where the last one left it -- then what plays is read again
        // at once, so the lock screen shows what it did.
        for (DWORD waited = 0; waited < kTickMs; waited += kListenMs) {
            std::vector<std::wstring> words;
            std::vector<alc::MediaAction> actions;
            for (std::wstring asked = pipe.Take(); !asked.empty(); asked = pipe.Take()) {
                alc::MediaAction action;
                if (!alc::ParseMediaAction(asked, &action)) {
                    ALOG(L"agent: the service passed down something that is not an action -- left");
                    continue;
                }
                words.push_back(asked);
                actions.push_back(action);
            }
            if (actions.empty()) {
                Sleep(kListenMs);
                continue;
            }
            const std::vector<size_t> carried = alc::MediaActionsToCarry(actions);
            for (size_t i = 0, upto = 0; i < actions.size(); ++i) {
                if (upto >= carried.size() || carried[upto] != i) {
                    ALOG(L"agent: the lock screen asked for %s -- a later press asks otherwise, so it is passed over", words[i].c_str());
                    continue;
                }
                ++upto;
                bool done = false;
                try {
                    if (!manager) manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
                    done = Carry(picker.Pick(manager), actions[i]);
                } catch (const winrt::hresult_error &e) {
                    ALOG(L"agent: %s could not be carried out (0x%08X)", words[i].c_str(), (unsigned)e.code());
                    manager = nullptr;
                }
                ALOG(L"agent: the lock screen asked for %s -- %s", words[i].c_str(), done ? L"done" : L"nothing plays that takes it");
            }
            break;
        }
    }
}

}  // namespace app
