// The settings window's page: WebView2 and its browser started, and started again when they end; the
// messages the page sends (OnMessage) and the state, environment and notices sent to it.
#include "host.h"
#include "host_shared.h"

#include <shellapi.h>
#include <wrl.h>

#include "WebView2EnvironmentOptions.h"

#include <algorithm>
#include <cwchar>
#include <optional>
#include <utility>

#include "animelogon/beside.h"
#include "animelogon/clock.h"
#include "animelogon/gpu.h"
#include "animelogon/i18n.h"
#include "animelogon/library.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/others.h"
#include "animelogon/paths.h"
#include "animelogon/theme.h"
#include "animelogon/version.h"

#include "arguments.h"
#include "commit.h"
#include "devices.h"
#include "examples.h"
#include "fonts.h"
#include "kWebView2LoaderDigest.h"
#include "tray.h"
#include "traymenu.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace app {

namespace {

// The wallpaper store, read-only, so the page can play a video wallpaper itself.
constexpr wchar_t kWallpaperHost[] = L"wallpapers.animelogon.invalid";

// How long the browser of the app's last start, still closing, is waited for (StartBrowser).
constexpr ULONGLONG kBrowserWaitMs = 10000;

// What each kind takes, as the page lists it: extensions without the dot.
template <size_t N>
void Extensions(json::Writer &w, const wchar_t *key, const wchar_t *const (&extensions)[N]) {
    w.Key(key).BeginArray();
    for (const wchar_t *e : extensions) w.String(e);
    w.EndArray();
}

// What the clock says now, in the words the logon screen will use.
std::wstring ClockNow(const ClockStyle &style) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const RegionalFormat format = FormatFor(UserFormat(), style.locale);
    std::wstring text = FillText(L"{time}", format, style, now);
    const std::wstring ampm = FillText(L"{ampm}", format, style, now), date = FillText(L"{date}", format, style, now);
    if (!ampm.empty()) text += L" " + ampm;
    if (!date.empty()) text += L" · " + date;
    return text;
}

}  // namespace

void Host::StartWebView() {
    // Delay-loaded, so the elevated helper runs without it; it ships beside the program, and only the
    // one it ships with is loaded (beside.h).
    if (std::wstring why; !beside::Load(L"WebView2Loader.dll", kWebView2LoaderDigest, &why)) {
        ALOG(L"app: %s", why.c_str());
        MessageBoxW(hwnd_, i18n::Tr("app.error.loader").c_str(), L"AnimeLogon", MB_OK | MB_ICONWARNING);
        DestroyWindow(hwnd_);
        return;
    }
    LPWSTR version = nullptr;
    if (FAILED(GetAvailableCoreWebView2BrowserVersionString(nullptr, &version)) || !version) {
        MessageBoxW(hwnd_, i18n::Tr("app.error.webview2").c_str(), L"AnimeLogon", MB_OK | MB_ICONWARNING);
        DestroyWindow(hwnd_);
        return;
    }
    CoTaskMemFree(version);
    // The browser's profile lives with the app's own files, not beside the program.
    paths::CreateDirectories(paths::UserDataDir());
    StartBrowser();
}

void Host::PageEnded() {
    if (pageRestarts_.Again(GetTickCount64())) view_->Reload();
    else ALOG(L"WebView2: the page is not loaded again: it ended more than %d times within a minute", Restarts::kMost);
}

void Host::BrowserEnded() {
    if (!browserRestarts_.Again(GetTickCount64())) {
        ALOG(L"WebView2: the browser is not started again: it ended more than %d times within a minute", Restarts::kMost);
        return;
    }
    // Everything made by it goes, outside its own call.
    SetTimer(hwnd_, kBrowserTimer, 300, nullptr);
}

void Host::StartBrowser() {
    pixelsUnshared_ = false;
    if (!browserAsked_) browserAsked_ = GetTickCount64();
    // The Editor's browser is its own: one profile's windows all have the language and the card the first
    // of them was started with, which the settings may have changed since.
    const std::wstring profile = paths::UserDataDir() + (editor_ ? L"\\WebView2-Editor" : L"\\WebView2");
    // The browser's own words -- a date field's placeholders and its calendar, a time field's AM and
    // PM -- in the language the app is shown in, not in Windows' display language: an English
    // interface on a Chinese Windows otherwise shows a date field as "yyyy/mm/日". The browser takes
    // its language once, as it starts, so a language chosen in the settings reaches those words at
    // the app's next start.
    const ComPtr<CoreWebView2EnvironmentOptions> options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    if (options) {
        options->put_Language(i18n::Locale(i18n::Current()));
        // On the graphics card the previews are drawn on (gpu.h), which the page plays the wallpaper's
        // video on and lays them over it: the browser would take Windows' default card, whatever was
        // chosen for AnimeLogon, and every frame of the theme page keep both cards at work. It too takes
        // its card once, as it starts.
        const std::wstring card = gpu::BrowserArgument(gpu::ForThisPerson().Get());
        if (!card.empty()) options->put_AdditionalBrowserArguments(card.c_str());
    }
    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, profile.c_str(), options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT result, ICoreWebView2Environment *env) -> HRESULT {
                if (FAILED(result) || !env) {
                    ALOG(L"WebView2 environment failed: 0x%08X", (unsigned)result);
                    return S_OK;
                }
                env_ = env;
                // While the browser makes its view, which takes a moment, this thread has nothing to
                // do: the renderer gets ready for the first pictures meanwhile.
                PostMessageW(hwnd_, kWarm, 0, 0);
                return env_->CreateCoreWebView2Controller(
                    hwnd_, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                               [this](HRESULT result, ICoreWebView2Controller *controller) -> HRESULT {
                                   // The browser of the app's last start, still closing, holds the
                                   // profile and refuses a view in another language or on another card
                                   // than it was started with: it is gone in a moment.
                                   if ((result == HRESULT_FROM_WIN32(ERROR_INVALID_STATE) ||
                                        result == HRESULT_FROM_WIN32(ERROR_BUSY)) &&
                                       GetTickCount64() - browserAsked_ < kBrowserWaitMs) {
                                       env_.Reset();
                                       SetTimer(hwnd_, kBrowserTimer, 150, nullptr);
                                       return S_OK;
                                   }
                                   if (FAILED(result) || !controller) {
                                       ALOG(L"WebView2 controller failed: 0x%08X", (unsigned)result);
                                       return S_OK;
                                   }
                                   controller_ = controller;
                                   controller_->get_CoreWebView2(&view_);
                                   ComPtr<ICoreWebView2Settings> settings;
                                   if (SUCCEEDED(view_->get_Settings(&settings))) {
                                       settings->put_AreDefaultContextMenusEnabled(FALSE);
                                       settings->put_IsStatusBarEnabled(FALSE);
                                       settings->put_IsZoomControlEnabled(FALSE);
                                       ComPtr<ICoreWebView2Settings3> s3;
                                       if (SUCCEEDED(settings.As(&s3))) s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
                                       // The page's bar is the window's title bar: where its CSS
                                       // says `app-region: drag`, WebView2 drags the window,
                                       // maximises it on a double click and opens the system menu
                                       // on a right click, as a caption does.
                                       ComPtr<ICoreWebView2Settings9> s9;
                                       if (SUCCEEDED(settings.As(&s9))) s9->put_IsNonClientRegionSupportEnabled(TRUE);
                                       else ALOG(L"WebView2: no drag regions; the window moves only from the keyboard (Alt+Space, Win+arrows)");
                                   }
                                   PageBackground();
                                   // Media only: the page's own origin may play these files but
                                   // not read them.
                                   ComPtr<ICoreWebView2_3> view3;
                                   if (SUCCEEDED(view_.As(&view3)) &&
                                       FAILED(view3->SetVirtualHostNameToFolderMapping(
                                           kWallpaperHost, WallpapersDir().c_str(),
                                           COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS)))
                                       ALOG(L"WebView2: the wallpaper store cannot be mapped; videos show as stills");
                                   // Wallpaper Engine's folders likewise, for their previews and
                                   // videos before they are imported. Found once, here: a
                                   // mapping made after the page has loaded does not reach it.
                                   workshopFolders_ = workshop::Folders();
                                   for (size_t i = 0; view3 && i < workshopFolders_.size(); ++i)
                                       if (FAILED(view3->SetVirtualHostNameToFolderMapping(
                                               WorkshopHost(i).c_str(), workshopFolders_[i].path.c_str(),
                                               COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS)))
                                           ALOG(L"WebView2: %s cannot be mapped; its wallpapers show without previews",
                                                workshopFolders_[i].path.c_str());
                                   MapSteamFixture(view_.Get());
                                   EventRegistrationToken token{};
                                   view_->AddWebResourceRequestedFilter((std::wstring(kOrigin) + L"*").c_str(),
                                                                        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
                                   view_->add_WebResourceRequested(
                                       Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                                           [this](ICoreWebView2 *, ICoreWebView2WebResourceRequestedEventArgs *args) {
                                               OnResource(args);
                                               return S_OK;
                                           })
                                           .Get(),
                                       &token);
                                   view_->add_WebMessageReceived(
                                       Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                           [this](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) {
                                               LPWSTR source = nullptr, text = nullptr;
                                               // Only the app's own page may ask for anything.
                                               if (SUCCEEDED(args->get_Source(&source)) && source &&
                                                   wcsncmp(source, kOrigin, wcslen(kOrigin)) == 0 &&
                                                   SUCCEEDED(args->get_WebMessageAsJson(&text)) && text) {
                                                   json::Value m;
                                                   // Answered from the window's message loop, not
                                                   // inside this event: while WebView2 is
                                                   // delivering it, ShellExecuteEx cannot start the
                                                   // elevated helper and shows an error box instead.
                                                   if (json::Parse(text, &m)) {
                                                       inbox_.push_back(std::move(m));
                                                       PostMessageW(hwnd_, kPageMessage, 0, 0);
                                                   }
                                               }
                                               CoTaskMemFree(source);
                                               CoTaskMemFree(text);
                                               return S_OK;
                                           })
                                           .Get(),
                                       &token);
                                   // A process of the browser's that ends by itself is written down. The one that runs the
                                   // page takes the page with it, which is loaded again: what it showed is kept here. So does
                                   // the browser itself, which is started again.
                                   view_->add_ProcessFailed(
                                       Callback<ICoreWebView2ProcessFailedEventHandler>(
                                           [this](ICoreWebView2 *, ICoreWebView2ProcessFailedEventArgs *args) {
                                               COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                                               COREWEBVIEW2_PROCESS_FAILED_REASON reason{};
                                               int code = 0;
                                               args->get_ProcessFailedKind(&kind);
                                               ComPtr<ICoreWebView2ProcessFailedEventArgs2> more;
                                               if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&more)))) {
                                                   more->get_Reason(&reason);
                                                   more->get_ExitCode(&code);
                                               }
                                               ALOG(L"WebView2: a process ended by itself: kind %d, reason %d, code 0x%08X", (int)kind, (int)reason, (unsigned)code);
                                               if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) PageEnded();
                                               if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) BrowserEnded();
                                               return S_OK;
                                           })
                                           .Get(),
                                       &token);
                                   view_->add_NavigationStarting(
                                       Callback<ICoreWebView2NavigationStartingEventHandler>(
                                           [](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) {
                                               LPWSTR uri = nullptr;
                                               if (SUCCEEDED(args->get_Uri(&uri)) &&
                                                   (!uri || wcsncmp(uri, kOrigin, wcslen(kOrigin)) != 0))
                                                   args->put_Cancel(TRUE);
                                               CoTaskMemFree(uri);
                                               return S_OK;
                                           })
                                           .Get(),
                                       &token);
                                   view_->add_NewWindowRequested(
                                       Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                                           [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) {
                                               args->put_Handled(TRUE);
                                               return S_OK;
                                           })
                                           .Get(),
                                       &token);
                                   Fit();
                                   frame_.Raise();
                                   view_->Navigate((std::wstring(kOrigin) + (editor_ ? L"index.html?window=editor" : L"index.html")).c_str());
                                   return S_OK;
                               })
                               .Get());
            })
            .Get());
    if (FAILED(hr)) ALOG(L"WebView2 could not start: 0x%08X", (unsigned)hr);
}

// --- talking to the page -------------------------------------------------------------------

void Host::Send(const json::Writer &message) {
    if (view_) view_->PostWebMessageAsJson(message.text().c_str());
}

void Host::Snapshot(int seq) {
    const auto reply = [this, seq](bool ok) {
        json::Writer w;
        w.BeginObject().Member(L"type", L"snapshot").Member(L"seq", seq).Member(L"ok", ok).EndObject();
        Send(w);
    };
    snapshot_.clear();
    ComPtr<IStream> stream;
    if (!view_ || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return reply(false);
    const HRESULT hr = view_->CapturePreview(
        COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream.Get(),
        Callback<ICoreWebView2CapturePreviewCompletedHandler>([this, stream, reply](HRESULT result) -> HRESULT {
            STATSTG stat{};
            HGLOBAL global = nullptr;
            if (SUCCEEDED(result) && SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) &&
                SUCCEEDED(GetHGlobalFromStream(stream.Get(), &global)) && stat.cbSize.QuadPart > 0 &&
                stat.cbSize.QuadPart <= GlobalSize(global)) {
                if (const auto *data = static_cast<const uint8_t *>(GlobalLock(global))) {
                    snapshot_.assign(data, data + (size_t)stat.cbSize.QuadPart);
                    GlobalUnlock(global);
                }
            }
            if (snapshot_.empty()) ALOG(L"WebView2: the window could not be captured for the eyedropper: 0x%08X", (unsigned)result);
            reply(!snapshot_.empty());
            return S_OK;
        }).Get());
    if (FAILED(hr)) {
        ALOG(L"WebView2: CapturePreview failed: 0x%08X", (unsigned)hr);
        reply(false);
    }
}

void Host::SendState() {
    named_ = library_.NamedFiles();
    namedKnown_ = true;
    json::Writer w;
    w.BeginObject().Member(L"type", L"state").Member(L"shown", shown_).Member(L"clock", ClockNow(library_.settings().clock));
    w.Key(L"library").BeginObject();
    library_.WriteLibrary(w);
    // The themes a project may be made of, which the library's menus offer.
    w.Key(L"forProjects").BeginArray();
    {
        const steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
        for (const ThemeEntry &e : library_.themes())
            if (ForProject(e.id, records)) w.String(e.id);
    }
    w.EndArray();
    w.EndObject();
    w.Key(L"open");
    library_.WriteOpen(w);
    w.EndObject();
    Send(w);
    SendProject();
}

void Host::SendEnvironment() {
    json::Writer w;
    w.BeginObject().Member(L"type", L"environment");
    // A sandbox (paths.h) stands for an installed AnimeLogon that is on, whatever this machine has.
    const bool sandbox = !paths::Sandbox().empty();
    w.Member(L"on", sandbox || machine::IsOn()).Member(L"installed", sandbox || !machine::InstallDir().empty());
    // Installed without being switched on (Steam's install script): the page shows only its setup
    // wizard until the person has switched AnimeLogon on there.
    w.Member(L"setupPending", !sandbox && machine::SetupPending());
    // Other programs that draw the logon screen, which switching AnimeLogon on switches off.
    w.Key(L"others").BeginArray();
    if (!sandbox)
        for (const others::Program &p : others::Installed())
            w.BeginObject().Member(L"name", p.name).Member(L"on", p.on).EndObject();
    w.EndArray();
    w.Member(L"version", L"" ANIMELOGON_VERSION);
    // Whether a newer version is out, and whether a link to it answered (updates.h); the page opens
    // the links by name, through "link".
    {
        const bool on = updates::Enabled();
        const wchar_t *state = !on ? L"off"
                             : update_.outcome == updates::Outcome::Current ? L"current"
                             : update_.outcome == updates::Outcome::Newer   ? L"newer"
                             : update_.outcome == updates::Outcome::Failed  ? L"failed"
                                                                            : L"checking";
        w.Key(L"update").BeginObject().Member(L"state", state).Member(L"version", update_.version)
            .Member(L"host", update_.host).Member(L"link", !update_.download.empty()).EndObject();
        // The title bar's notice while it is to show (never in the Steam edition): its label by language and
        // how it looks. Its link stays here (op "link").
        if (const updates::DiscoverContent::Notice &n = discover_.content.notice; !steam_ && updates::ShowsNotice(n, update_.outcome)) {
            w.Key(L"notice").BeginObject().Key(L"text").BeginObject();
            for (const auto &[tag, line] : n.text) w.Member(tag, line);
            w.EndObject().Member(L"closeDays", n.closeDays).Member(L"primary", n.primary).EndObject();
        }
    }
    // Whether the Feed page is locked, and whether this window may open it without asking (host_feed.cpp).
    w.Member(L"feedLocked", FeedLocked()).Member(L"elevated", FeedElevated());
    // Whether this build takes scenes: the import of a scene and the settings that only scenes use
    // are shown when it does.
    w.Member(L"scenes", staging::kTakesScenes);
    // Whether this build takes web wallpapers: Wallpaper Engine's are offered with its videos when it does.
    w.Member(L"web", staging::kTakesWeb);
    // Whether the machine has a battery, and which of the frame rate rows is in force now: energy
    // saver's, the battery's or mains power's. Sent again whenever the power changes.
    {
        const data::Battery b = data::ReadBattery();
        w.Member(L"battery", b.state != data::BatteryState::None);
        w.Member(L"power", b.saver ? L"saver" : b.state == data::BatteryState::Discharging ? L"battery" : L"mains");
        // The previews' moving panels keep to the components' cap for it, as the logon screen does.
        onBattery_ = b.state == data::BatteryState::Discharging;
        energySaver_ = b.saver;
        live_.SetPower(onBattery_, energySaver_);
    }
    // The language the page is shown in, and the one its language list shows as chosen: the person's,
    // else the installer's for the machine (the one in use), else none, for following Windows.
    w.Member(L"lang", i18n::Tag(i18n::Current()))
        .Member(L"langChoice", i18n::ShownChoice(i18n::UserChoice(), i18n::MachineChoice()));
    // Who the sign-in screen would greet, for the lock-screen preview.
    w.Member(L"user", AccountName()).Member(L"accountPicture", !AccountPicture().empty());
    // Where the themes are (library.h), and whether that is a drive of its own that is not there just
    // now: the logon screen then shows the default wallpaper, and the page says why.
    {
        std::wstring why;
        const bool away = library::Elsewhere() && !library::Verify(&why);
        if (away) ALOG(L"library: %s", why.c_str());
        w.Key(L"library").BeginObject().Member(L"dir", library::Dir()).Member(L"away", away).EndObject();
    }
    // Whether there are Wallpaper Engine wallpapers to offer; the page asks for them when it shows them.
    w.Member(L"wallpaperEngine", !workshopFolders_.empty());
    // The Steam edition, with the Steam Workshop: the discover page and the Workshop's themes.
    w.Member(L"steam", steam_ != nullptr);
    // What the Editor offers to begin with, each with its picture at example/<id>.jpg.
    static const std::vector<examples::Example> kExamples = examples::Installed(examples::Dir());
    w.Key(L"examples").BeginArray();
    for (const examples::Example &e : kExamples) w.BeginObject().Member(L"id", e.id).Member(L"photographer", e.photographer).EndObject();
    w.EndArray();
    // The file types each kind of import takes, which the page lists where it asks for the kind.
    w.Key(L"importable").BeginObject();
    Extensions(w, L"video", importable::kVideos);
    Extensions(w, L"picture", importable::kPictures);
    Extensions(w, L"scene", importable::kScenes);
    Extensions(w, L"package", importable::kPackages);
    Extensions(w, L"component", importable::kComponents);
    w.EndObject();
    // Each display by the name Windows has for it and where it is beside the main one, which tell
    // two displays apart where their names do not (traymenu.h).
    w.Key(L"monitors").BeginArray();
    for (size_t n = 0; n < monitors_.size(); ++n) {
        const MonitorInfo &m = monitors_[n];
        w.BeginObject().Member(L"key", m.key).Member(L"name", DisplayName(m, n)).Member(L"model", m.name);
        w.Member(L"place", PlaceName(PlaceOf(m, monitors_)));
        w.Member(L"left", (int)m.rect.left).Member(L"top", (int)m.rect.top);
        w.Member(L"width", (int)(m.rect.right - m.rect.left)).Member(L"height", (int)(m.rect.bottom - m.rect.top));
        w.Member(L"primary", m.primary).EndObject();
    }
    w.EndArray();
    w.Key(L"fonts").BeginArray();
    for (const fonts::Family &f : fonts::MachineFamilies())
        w.BeginObject().Member(L"name", f.name).Member(L"stored", f.stored).EndObject();
    w.EndArray();
    // The graphics cards `render_gpu` may name (gpu.h), and the one automatic gives this person now:
    // its name, and what Windows' graphics settings ask for AnimeLogon (`none` when they leave it to
    // Windows, and the main display's card is taken).
    w.Key(L"gpus").BeginArray();
    for (const gpu::Card &c : gpu::Cards()) w.BeginObject().Member(L"id", c.id).Member(L"name", c.name).EndObject();
    w.EndArray();
    {
        const gpu::Preference preference = gpu::WindowsPreference(HKEY_CURRENT_USER);
        const Microsoft::WRL::ComPtr<IDXGIAdapter1> card = gpu::Pick(L"", preference);
        w.Member(L"gpuAuto", gpu::NameOf(card.Get())).Member(L"gpuWindows", gpu::ToString(preference));
    }
    w.Key(L"devices").BeginArray();
    for (const devices::Output &d : devices::ListOutputs())
        w.BeginObject().Member(L"id", d.id).Member(L"name", d.name).EndObject();
    w.EndArray();
    w.EndObject();
    Send(w);
}

void Host::Toast(const std::wstring &text) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"toast").Member(L"text", text).EndObject();
    Send(w);
}

void Host::Toast(const std::wstring &text, const std::wstring &label, const wchar_t *op) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"toast").Member(L"text", text);
    w.Key(L"action").BeginObject().Member(L"label", label).Member(L"op", op).EndObject();
    w.EndObject();
    Send(w);
}

void Host::Problem(const std::wstring &text, const std::wstring &title) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"problem").Member(L"text", text).Member(L"title", title).EndObject();
    Send(w);
}

void Host::Busy(const std::wstring &label, int percent, bool cancellable) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"busy");
    if (label.empty()) w.Key(L"label").Null();
    else w.Member(L"label", label).Member(L"percent", percent).Member(L"cancellable", cancellable);
    w.EndObject();
    Send(w);
}

void Host::OnMessage(const json::Value &m) {
    if (m[L"op"].Str() == L"sceneStop") {
        // The entry the same page's frames came from, their size taken as OnResource takes it.
        const auto id=m[L"theme"].Str();
        if (!library_.Entry(id)) return;
        // Going on at another size, the same renderer is kept until the first frame is asked for at it.
        if (ProjectAnimated(id)) {
            if (!m[L"resized"].Bool()) {
                KeepProjectPicture();
                StopStage();
            }
            return;
        }
        UINT width = (UINT)m[L"width"].Num(), height = std::min<UINT>((UINT)m[L"height"].Num(), 2400);
        width = width ? std::min<UINT>(width, 3840) : 960;
        if (!height) Shape(id, width, &height);
        const auto entry = scenePreviews_.find(SceneKey(id, &width, &height, m[L"lock"].Bool(), m[L"audio"].Bool()));
        // The page goes on at another size, which the same scene most often draws, and which a plugin's
        // program or a web wallpaper's page goes on drawing at its own size for (SceneFrame); one that is
        // not asked for a frame again is let go of once nothing has asked it for one in a while (WM_TIMER).
        if (entry != scenePreviews_.end() && !(m[L"resized"].Bool() && (entry->second.preview || !entry->second.family.empty())))
            scenePreviews_.erase(entry);
        return;
    }
    const std::wstring op = m[L"op"].Str();
    // What the other window saved a moment ago is read before anything here changes it.
    if (ready_ && library_.SettingsChanged()) Reread();
    if (op == L"effectThumbs") return EffectThumbs(m);
    if (op.rfind(L"preset", 0) == 0) return OnPresetMessage(op, m);
    if (OnProjectMessage(op, m)) return;
    if (op.rfind(L"steam", 0) == 0 && OnSteamMessage(op, m)) return;
    if (op.rfind(L"feed", 0) == 0 && OnFeedMessage(op, m)) return;
    if (op == L"lockInput") return LockInput(m);
    if (op == L"previewMusic") {
        // The lock-screen preview's music started or stopped (lock/LockPreview.tsx).
        lockMusic_ = m[L"on"].Bool();
        if (lockMusic_ && library_.settings().audio.musicYields) previewYield_.Want();
        return;
    }
    if (op == L"musicNext") return NextPreviewMusic(m[L"theme"].Str());
    if (op == L"lockEnd") {
        // The lock-screen preview closed: its live components go. Its reading of the machine stops
        // once nothing has asked for it in a while (WM_TIMER): a preview opened next may already
        // have asked for it again, as this message and its requests come apart.
        lock_.reset();
        lockKey_.clear();
        return;
    }
    const int seq = (int)m[L"seq"].Num();
    const int gesture = (int)m[L"gesture"].Num();
    const bool live = m[L"live"].Bool();
    const std::wstring instance = m[L"instance"].Str();

    if (op == L"ready") {
        // A page loaded again knows of no project yet.
        projectSent_.clear();
        SendEnvironment();
        SendState();
        ready_ = true;
        // What the page before it was asked and did not answer, or never got: until it is answered nothing else comes in.
        if (!asking_.text().empty()) Send(asking_);
        if (!editor_ && !updateCheck_) CheckForUpdate();
        if (!reveal_.empty()) Reveal();
        if (!opening_.empty()) OpenPackages();
    } else if (op == L"canClose") {
        // The page has written what its fields held (WM_CLOSE).
        if (closing_ && !commit::Elevating()) CloseNow();
    } else if (op == L"editor") {
        // The Editor, to make a new project of a theme, or as it is.
        const std::wstring id = m[L"theme"].Str();
        if (!editor_ && (id.empty() || (IsPlainId(id) && library_.Entry(id)))) ShowEditor(id);
    } else if (op == L"showMain") {
        // From the Editor: a page of the app's first window.
        if (const std::wstring what = m[L"what"].Str(); editor_ && IsShowTarget(what)) ShowApp(what);
    } else if (op == L"refresh") {
        SendState();
    } else if (op == L"open") {
        library_.Open(m[L"theme"].Str());
        RenderPreview();
        SendState();
        SendPreview(seq);
    } else if (op == L"close") {
        library_.Close();
        SendState();
    } else if (op == L"apply") {
        const std::wstring id = m[L"theme"].Str();
        if (library_.Apply(id, m[L"monitor"].Str()) && Save())
            if (const ThemeEntry *e = library_.Entry(id)) Toast(i18n::Tr("msg.applied", {{L"name", e->name}}));
        SendState();
    } else if (op == L"preview") {
        previewW_ = (UINT)std::clamp(m[L"width"].Num(), 0.0, 3840.0);
        previewH_ = (UINT)std::clamp(m[L"height"].Num(), 0.0, 2400.0);
        previewMotion_ = m[L"motion"].Bool();
        RenderPreview();
        SendPreview(seq);
    } else if (op == L"addingUnder") {
        // The page lists components to add under every layer, or no longer does (Divided).
        if (const bool on = m[L"on"].Bool(); on != addingUnder_) {
            addingUnder_ = on;
            RenderPreview();
        }
        SendPreview(seq);
    } else if (op == L"snapshot") {
        Snapshot(seq);
    } else if (op == L"set") {
        Edited(library_.SetValue(instance, m[L"key"].Str(), m[L"value"].Str(), gesture), live, seq);
    } else if (op == L"setMany") {
        // Values set together are one step to undo, also outside a drag.
        static int together = 0;
        const int step = gesture ? gesture : --together;
        bool ok = true;
        for (const auto &[key, value] : m[L"values"].Members())
            ok = library_.SetValue(instance, key, value.Str(), step) && ok;
        Edited(ok, live, seq);
    } else if (op == L"clear") {
        std::vector<std::wstring> keys;
        for (const json::Value &k : m[L"keys"].Items()) keys.push_back(k.Str());
        Edited(library_.ClearValues(instance, keys), false, seq);
    } else if (op == L"visible") {
        Edited(library_.SetVisible(instance, m[L"on"].Bool()), false, seq);
    } else if (op == L"add") {
        // On top of the stack, or at place `to` of it from the bottom: one step to undo either way.
        std::optional<size_t> to;
        if (!m[L"to"].IsNull()) to = (size_t)std::clamp(m[L"to"].Num(), 0.0, 1000.0);
        const std::wstring id = library_.AddInstance(m[L"component"].Str(), to);
        if (!id.empty()) {
            json::Writer w;
            w.BeginObject().Member(L"type", L"added").Member(L"instance", id).EndObject();
            Send(w);
        }
        Edited(!id.empty(), false, seq);
    } else if (op == L"removeInstance") {
        Edited(library_.RemoveInstance(instance), false, seq);
    } else if (op == L"addPart") {
        // Another instance of a plugin's part (plugin.h Instance); the page selects it.
        const std::wstring id = library_.AddPart(m[L"part"].Str());
        if (!id.empty()) {
            json::Writer w;
            w.BeginObject().Member(L"type", L"partAdded").Member(L"instance", id).EndObject();
            Send(w);
        }
        Edited(!id.empty(), false, seq);
    } else if (op == L"removePart") {
        Edited(library_.RemovePart(instance), false, seq);
    } else if (op == L"move") {
        // An item of the open theme's stack, a component or a layer, to place `to` of it from the bottom,
        // or as near as it may go. The stack it comes to is answered before the state.
        const std::wstring item = m[L"item"].Str();
        const size_t to = (size_t)std::clamp(m[L"to"].Num(), 0.0, 1000.0);
        // A layer of the project's scene is moved there, past others too.
        const bool scenes = library_.stores().LayersPass(library_.open()) && library_.Edited(library_.open()).FindLayer(item);
        const bool moved = scenes ? projects_.MoveTo(library_, item, to) : library_.MoveTo(item, to);
        if (scenes && moved && projects_.StackChanged()) ShowStage();
        const std::vector<std::wstring> stack =
            library_.open().empty() ? std::vector<std::wstring>() : library_.Edited(library_.open()).Stack();
        const auto at = std::find(stack.begin(), stack.end(), item);
        json::Writer w;
        w.BeginObject().Member(L"type", L"moved").Member(L"item", item);
        w.Member(L"to", at == stack.end() ? -1 : (int)(at - stack.begin())).Member(L"seq", seq);
        w.Key(L"stack").BeginArray();
        for (const std::wstring &id : stack) w.String(id);
        w.EndArray().EndObject();
        Send(w);
        Edited(moved, false, seq);
    } else if (op == L"copyComponents") {
        // The open theme is unchanged, so its picture stays; the targets' pictures follow their
        // revisions in the state.
        std::vector<std::wstring> targets;
        for (const json::Value &t : m[L"themes"].Items()) targets.push_back(t.Str());
        // All of them or none: the author would not see which are missing until the screen is locked.
        const bool here = projects_.open() && library_.open() == projects_.id() && projects_.OnlyHere(library_.Edited(library_.open()));
        const int copied = here ? 0 : library_.CopyComponents(targets);
        if (here) Problem(i18n::Tr("msg.components_project"));
        else if (copied < 0) Problem(i18n::Tr("msg.components_too_large"));
        else if (copied > 0 && Save()) {
            const ThemeEntry *one = nullptr;
            for (const std::wstring &t : targets)
                if (copied == 1 && t != library_.open() && (one = library_.Entry(t))) break;
            Toast(one ? i18n::Tr("msg.components_copied_one", {{L"name", one->name}})
                      : i18n::Tr("msg.components_copied", {{L"n", std::to_wstring(copied)}}));
        }
        SendState();
    } else if (op == L"wallpaper") {
        // The components' colours chosen for the old wallpaper follow the new one.
        const Rechosen rechosen = Rechoose(m[L"ref"].Str());
        Edited(library_.SetWallpaper(m[L"ref"].Str(), &rechosen), false, seq);
    } else if (op == L"wake") {
        WakeStyle style = WakeStyle::Fade;
        Edited(Parse(m[L"value"].Str(), &style) && library_.SetWake(style), false, seq);
    } else if (op == L"wakeSeconds") {
        Edited(library_.SetWakeSeconds((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"fit") {
        Scaling fit;
        Edited(Parse(m[L"value"].Str(), &fit) && library_.SetFit(fit), false, seq);
    } else if (op == L"focus") {
        Focus focus;
        Edited(ParseFocus(m[L"value"].Str(), &focus) && library_.SetFocus(focus, gesture), live, seq);
    } else if (op == L"brightness") {
        Edited(library_.SetBrightness((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"blur") {
        Edited(library_.SetBlur((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"crossfade") {
        Edited(library_.SetCrossfade((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"material") {
        Edited(library_.SetMaterial(m[L"value"].Str()), false, seq);
    } else if (op == L"interactive") {
        Edited(library_.SetInteractive(m[L"on"].Bool()), false, seq);
    } else if (op == L"stillTake") {
        ChooseStill();
    } else if (op == L"stillReset") {
        Edited(library_.SetStill(L""), false, seq);
    } else if (op == L"greeting") {
        Edited(library_.SetGreeting(m[L"on"].Bool()), false, seq);
    } else if (op == L"greetingVolume") {
        Edited(library_.SetGreetingVolume((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"greetingSounds") {
        std::vector<std::wstring> refs;
        for (const json::Value &r : m[L"sounds"].Items()) refs.push_back(r.Str());
        Edited(library_.SetGreetingSounds(refs), false, seq);
    } else if (op == L"greetingAdd") {
        Edited(library_.AddGreetingSound(m[L"ref"].Str()), false, seq);
    } else if (op == L"greetingReset") {
        Edited(library_.ResetGreeting(), false, seq);
    } else if (op == L"greetingImport") {
        ImportSound(false);
    } else if (op == L"music") {
        Edited(library_.SetMusic(m[L"ref"].Str()), false, seq);
    } else if (op == L"musicVolume") {
        Edited(library_.SetMusicVolume((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"musicCrossfade") {
        Edited(library_.SetMusicCrossfade((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"musicReset") {
        Edited(library_.ResetMusic(), false, seq);
    } else if (op == L"musicImport") {
        ImportSound(true);
    } else if (op == L"importPageFile") {
        ImportPageFile(m[L"key"].Str());
    } else if (op == L"importSound") {
        // A plugin's sound setting (plugin.h).
        if (!m[L"key"].Str().empty()) ImportSound(true, m[L"key"].Str());
    } else if (op == L"importFont") {
        ImportFont(instance, m[L"key"].Str());
    } else if (op == L"importPicture") {
        ImportPicture(instance, m[L"key"].Str());
    } else if (op == L"removeFont") {
        RemoveFont(m[L"id"].Str());
    } else if (op == L"retryWallpaper") {
        RetryWallpaper(m[L"id"].Str());
    } else if (op == L"reset") {
        Edited(library_.Reset(), false, seq);
    } else if (op == L"undo") {
        Edited(library_.Undo(), false, seq);
    } else if (op == L"redo") {
        Edited(library_.Redo(), false, seq);
    } else if (op == L"cancel") {
        library_.Cancel((int)m[L"gesture"].Num());
        Edited(true, false, seq);
    } else if (op == L"commit") {
        Edited(true, false, seq);
    } else if (op == L"global") {
        const std::wstring key = m[L"key"].Str();
        if (const int shown = (int)m[L"shown"].Num()) shown_ = shown;
        if (library_.SetGlobal(key, m[L"value"].Str()) && Save() && key == L"tray") {
            if (library_.settings().tray) StartTray();
            else CloseTray();
        }
        if (!library_.open().empty()) RenderPreview();
        SendState();
        if (!library_.open().empty()) SendPreview(seq);
    } else if (op == L"import") {
        // The kind chosen on the page; a message without one gets every kind, as before.
        Import(false, importable::KindNamed(m[L"kind"].Str()));
    } else if (op == L"importWallpaper") {
        Import(true);
    } else if (op == L"importWeb") {
        ImportWebFolder(m[L"interactive"].Bool());
    } else if (op == L"installPlugin") {
        PickPlugin();
    } else if (op == L"updatePlugin") {
        PickPlugin(m[L"id"].Str());
    } else if (op == L"pluginWarning") {
        // The warning before a plugin's program comes in: confirmed, or not.
        ConfirmPlugins(m[L"accept"].Bool());
    } else if (op == L"capabilities") {
        // What the components coming in can do: confirmed, or not.
        ConfirmCapabilities(m[L"accept"].Bool());
    } else if (op == L"replaceTheme") {
        // Whether a project's theme takes the place of the one built in another folder.
        ConfirmReplace(m[L"accept"].Bool());
    } else if (op == L"removePlugin") {
        RemovePlugin(m[L"id"].Str());
    } else if (op == L"pluginLog") {
        ShowPluginLog(m[L"id"].Str());
    } else if (op == L"cancelImport") {
        // The busy bar's Cancel, for whichever of the two is under way.
        if (importing_) cancel_ = true;
        if (exporting_) exportCancel_ = true;
    } else if (op == L"workshop") {
        FindWorkshop();
    } else if (op == L"importWorkshop") {
        ImportWorkshop(m[L"items"], m[L"wallpaper"].Bool(), m[L"interactive"].Bool());
    } else if (op == L"importComponent") {
        ImportComponent(m[L"add"].Bool());
    } else if (op == L"removeComponent") {
        RemoveComponent(m[L"component"].Str());
    } else if (op == L"addComponentTo") {
        AddComponentTo(m[L"component"].Str(), m[L"theme"].Str());
    } else if (op == L"componentLog") {
        SendComponentLog(m[L"component"].Str());
    } else if (op == L"copy") {
        CopyTheme(m[L"theme"].Str(), m[L"name"].Str());
    } else if (op == L"rename") {
        RenameTheme(m[L"theme"].Str(), m[L"name"].Str());
    } else if (op == L"credit") {
        CreditTheme(m[L"theme"].Str(), m[L"author"].Str(), {m[L"name"].Str(), m[L"workshop"].Str()});
    } else if (op == L"remove") {
        RemoveTheme(m[L"theme"].Str());
    } else if (op == L"export") {
        // With `pictures` and `fonts` once the person has said whether the theme's pictures go with it, and
        // its font files beside it.
        ExportTheme(m[L"theme"].Str(), m[L"pictures"], m[L"fonts"].Bool());
    } else if (op == L"exportPreview") {
        ExportPreview(m[L"theme"].Str());
    } else if (op == L"switch") {
        Switch(m[L"on"].Bool());
    } else if (op == L"logs") {
        ShellExecuteW(hwnd_, L"open", paths::LogDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (op == L"exportDiagnostics") {
        ExportDiagnostics();
    } else if (op == L"showDiagnostics") {
        ShowDiagnostics();
    } else if (op == L"language") {
        // The person's own choice, or none to follow Windows, which is stored as a choice of its own so
        // that it outranks the installer's language; everything is said again in it.
        const std::wstring tag = m[L"tag"].Str();
        i18n::Lang lang;
        if (!tag.empty() && !i18n::FromTag(tag, &lang)) return;
        const DWORD e = i18n::SetUserChoice(tag.empty() ? std::wstring(i18n::kFollowWindows) : tag);
        if (e != ERROR_SUCCESS) ALOG(L"language: not stored (%lu)", e);
        i18n::Use(i18n::Preferred());
        if (!paths::Sandbox().empty()) {
            SetWindowTextW(hwnd_, paths::SandboxTitle().c_str());
            frame_.Tell();
        }
        SendEnvironment();
        SendState();
    } else if (op == L"link") {
        // The project's pages and the licences, by name: the page cannot open anything else.
        const std::wstring to = m[L"to"].Str(), dir = machine::InstallDir();
        const std::wstring project = L"https://github.com/helloyork/AnimeLogon";
        std::wstring target;
        if (to == L"home") target = project;
        else if (to == L"issues") target = project + L"/issues";
        // The site's list of the Editor's tutorials. The site is in Chinese, and in English under /en.
        else if (to == L"tutorials") {
            const i18n::Lang lang = i18n::Current();
            const bool chinese = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant;
            target = std::wstring(L"https://animelogon.com") + (chinese ? L"" : L"/en") + L"/docs/create/editor#tutorials";
        }
        // Every release, where the last check found them answering (GitCode's mirror or GitHub); before
        // any answer, the mirror for Chinese, which is where people GitHub is closed to read.
        else if (to == L"releases") {
            const i18n::Lang lang = i18n::Current();
            const bool mirror = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant;
            target = update_.place ? update_.place->releases : (mirror ? updates::kGitCode : updates::kGitHub).releases;
        }
        // The newer version's setup program, and its release page, at the place that sent it just now.
        else if (to == L"update") target = update_.download;
        else if (to == L"updatePage") target = update_.page;
        // The Discover page's button: the link discover.json named (checked again: nothing else opens).
        else if (to == L"discover" && updates::IsDiscoverLink(discover_.content.link)) target = discover_.content.link;
        // The title bar's notice: the page discover.json named for it.
        else if (to == L"notice" && updates::IsDiscoverLink(discover_.content.notice.link)) target = discover_.content.notice.link;
        else if (to == L"license")
            target = !dir.empty() && GetFileAttributesW((dir + L"\\LICENSE.txt").c_str()) != INVALID_FILE_ATTRIBUTES
                         ? dir + L"\\LICENSE.txt" : project + L"/blob/master/LICENSE";
        else if (to == L"notices")
            target = !dir.empty() && GetFileAttributesW((dir + L"\\licenses").c_str()) != INVALID_FILE_ATTRIBUTES
                         ? dir + L"\\licenses" : project + L"/tree/master/vendor";
        else if (to == L"geonames") target = L"https://www.geonames.org/";  // where the place list comes from (places.h)
        else if (to == L"graphics") target = L"ms-settings:display-advancedgraphics";  // Windows' graphics settings (gpu.h)
        // A theme's credit's Steam Workshop item, by its id alone (theme.h), on Steam's site.
        else if (to == L"workshop" && theme::IsWorkshopId(m[L"item"].Str()))
            target = L"https://steamcommunity.com/sharedfiles/filedetails/?id=" + m[L"item"].Str();
        if (!target.empty()) ShellExecuteW(hwnd_, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (op == L"checkUpdates") {
        // The person's switch for the check; turned on, it asks now.
        const bool on = m[L"on"].Bool();
        const DWORD e = updates::SetEnabled(on);
        if (e != ERROR_SUCCESS) ALOG(L"update: the switch was not stored (%lu)", e);
        if (on) CheckForUpdate();
        SendEnvironment();
    } else if (op == L"closeNotice") {
        // The title bar's notice, closed: away for as many days as it says.
        const DWORD e = updates::CloseNotice(discover_.content.notice);
        if (e != ERROR_SUCCESS) ALOG(L"discover: closing the title bar's notice was not stored (%lu)", e);
        SendEnvironment();
    } else if (op == L"discover") {
        // The Discover page without Steam: discover.json is read unless it has been, and its answer is
        // kept for the run. The Steam edition shows the Workshop there instead.
        if (steam_ || editor_) return;
        if (discover_.done) SendDiscover();
        else ReadDiscover();
    } else if (op == L"uninstall") {
        if (!paths::Sandbox().empty()) {
            Problem(i18n::Tr("msg.sandbox.uninstall"));
            return;
        }
        const std::wstring dir = machine::InstallDir();
        if (!dir.empty()) ShellExecuteW(hwnd_, L"runas", (dir + L"\\uninstall.exe").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

// Asks whether a newer version is out (updates.h), and what the title bar's notice says, unless the
// person turned that off; a check still running is stopped first. The answer arrives as kUpdateDone.
void Host::CheckForUpdate() {
    if (!updates::Enabled()) return;
    updateCheck_.reset();
    update_ = {};
    const i18n::Lang lang = i18n::Current();
    const bool mirrorFirst = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant;
    updateCheck_ = std::make_unique<updates::Check>(L"" ANIMELOGON_VERSION, mirrorFirst, hwnd_, kUpdateDone);
    if (!steam_) ReadDiscover();
}

// Reads discover.json (updates.h), once a run. The answer arrives as kDiscoverDone.
void Host::ReadDiscover() {
    if (discoverCheck_) return;
    // In the sandbox, ANIMELOGON_FAKE_DISCOVER may name a file read instead, to try out its states.
    std::wstring file;
    wchar_t named[MAX_PATH * 2] = L"";
    const DWORD n = GetEnvironmentVariableW(L"ANIMELOGON_FAKE_DISCOVER", named, ARRAYSIZE(named));
    if (!paths::Sandbox().empty() && n && n < ARRAYSIZE(named)) file = named;
    // GitCode's copy first in Chinese, as the update check asks (CheckForUpdate).
    const i18n::Lang lang = i18n::Current();
    const bool mirrorFirst = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant;
    discoverCheck_ = std::make_unique<updates::DiscoverCheck>(L"" ANIMELOGON_VERSION, mirrorFirst, file, hwnd_, kDiscoverDone);
}

// Tells the Discover page what discover.json said: its line and its button's label by language, and
// whether it has a link and whether that is Steam's store; the link itself stays here (op "link").
void Host::SendDiscover() {
    const updates::DiscoverContent &c = discover_.content;
    json::Writer w;
    w.BeginObject().Member(L"type", L"discoverState").Member(L"host", discover_.host);
    const auto lines = [&](const wchar_t *key, const std::vector<std::pair<std::wstring, std::wstring>> &of) {
        w.Key(key).BeginObject();
        for (const auto &[tag, line] : of) w.Member(tag, line);
        w.EndObject();
    };
    lines(L"text", c.text);
    lines(L"button", c.button);
    w.Member(L"link", !c.link.empty()).Member(L"steam", updates::IsStoreLink(c.link)).EndObject();
    Send(w);
}

}  // namespace app
