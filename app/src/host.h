// The settings app's window: a WebView2 page (app/web) over the library (library.h). The page
// asks for everything by message; the window answers with the library's state, and serves the
// page's files and the pictures of themes (pictures.h) from https://animelogon.invalid/.
#pragma once

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <functional>
#include <set>
#include <thread>
#include <vector>

#include "WebView2.h"

#include "animelogon/monitors.h"
#include "animelogon/paint.h"
#include "animelogon/paths.h"
#include "exporter.h"
#include "staging.h"

#include "answering.h"
#include "effectthumbs.h"
#include "frame.h"
#include "importable.h"
#include "json.h"
#include "livestage.h"
#include "library.h"
#include "livepanels.h"
#include "previewyield.h"
#include "locksession.h"
#include "pace.h"
#include "pictures.h"
#include "presetstore.h"
#include "projectbuild.h"
#include "projects.h"
#include "restarts.h"
#include "feeddata.h"
#include "steam_client.h"
#include "steam_workshop.h"
#include "themepreview.h"
#include "workshop.h"
#include "workshop_publish.h"
#include "agent.h"
#include "agentpictures.h"
#include "animelogon/pluginpreview.h"
#include "animelogon/scenepreview.h"
#include "updates.h"
#include "stagedcapabilities.h"
#include "webpreview.h"

// The logon screen's own reader of the machine and its network (overlay/src/machinefeed.h).
class MachineFeed;

namespace app {

// A folder the person picks, starting where they last picked one through a dialog of the same
// `client`, else in `start`; empty when they pick none.
std::wstring PickFolder(HWND owner, const std::wstring &title, const GUID &client, const GUID &start);

// A picture the person picks as a Workshop item's preview: a JPEG, a PNG or a GIF; empty when they pick none.
std::wstring PickPicture(HWND owner);
// The same for a file of presets (presetstore.h), to open or to write, which is called `name` to begin with.
std::wstring PickPresets(HWND owner, bool save, const std::wstring &name);

class Host {
public:
    // `editor`: the Editor, the app's second window, where themes are made and managed, rather than the
    // first, where they are chosen. Each runs in a process of its own with its own page; what one
    // changes, in settings.ini or in the stores, the other reads again (WM_TIMER).
    explicit Host(bool editor = false);
    ~Host();
    // `reveal`: what the icon in the notification area asked the app to come up at (tray.h), or the
    // theme the Editor comes up at.
    // `open`: a theme package to import once the page is there, given on the command line.
    bool Create(int show, const std::wstring &reveal = L"", const std::wstring &open = L"");
    int Run();

private:
    static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp);
    void StartWebView();
    // Starts the browser and its view of the page, in the app's display language and on the graphics
    // card the previews draw on; again in a moment while the browser of the app's last start, still
    // closing, was started otherwise.
    void StartBrowser();
    void Fit();
    void SetIcons();
    // What WebView2 shows before the page draws, in the page's background for light or dark.
    void PageBackground();

    // --- talking to the page
    void Send(const json::Writer &message);
    void SendState();
    void SendEnvironment();
    void SendPreview(int seq);
    // What the window shows now, as a PNG the page fetches once from "snapshot", for picking a
    // colour off the theme page's preview: it has the video, the scene and the pictures in it as
    // they are on screen, which the page cannot read back itself (videos come from another host).
    void Snapshot(int seq);
    void Toast(const std::wstring &text);
    // A toast with a button, `label`, that sends the page message `op` back.
    void Toast(const std::wstring &text, const std::wstring &label, const wchar_t *op);
    // Something the person has to read before they go on, in a dialog: something that went wrong, or
    // under `title` something else.
    void Problem(const std::wstring &text, const std::wstring &title = L"");
    // `cancellable`: the bar offers to cancel what it shows.
    void Busy(const std::wstring &label, int percent, bool cancellable = true);
    void OnMessage(const json::Value &m);
    // What the icon asks by WM_COPYDATA (tray.h): come forward at a setting; read settings.ini again.
    // And what a second start of the program asks: import a theme package (kAskOpen).
    bool OnAsked(const COPYDATASTRUCT &cd);
    void Reveal();
    // Has the Editor's page make a new project of theme `id`.
    void Edit(const std::wstring &id);
    // Imports the theme packages given on the command line (opening_), as the library's import of a
    // theme package does, with the page at the library.
    void OpenPackages();
    // Asked before importing packages another program asked for while this window runs as an
    // administrator, where the elevated helper starts without a prompt: true to import.
    bool ConfirmOpen(const std::vector<std::wstring> &files);
    // Reads settings.ini and the library again, and shows them (Reshow).
    void Reread();
    // Sends the page the library as it is, and the open theme's picture.
    void Reshow();
    // rotation.ini as last seen: the logon screen moving through the theme list rewrites it.
    uint64_t rotationStamp_ = 0;
    // When something was last added to or taken from the stores, as last seen (StoresStamp).
    uint64_t storesStamp_ = 0;
    const bool editor_;
    // When settings.ini that could not be read was last tried again.
    uint64_t settingsTried_ = 0;
    void OnResource(ICoreWebView2WebResourceRequestedEventArgs *args);
    // What a response says beside its body: its type, and the rest of its headers (each line led by CRLF);
    // `shared` when the page asked for a large body through shared memory (ShareBody).
    struct Heading {
        std::wstring type;
        std::wstring more;
        bool shared = false;
    };
    // Answers a request with `body`, or with nothing found when there is none.
    void Answer(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading, std::shared_ptr<const std::vector<uint8_t>> body);
    // Memory shared with the page for one large body (native.ts fetchBody): made on the window's thread, filled on
    // another, then handed to the page by its token.
    struct SharedBody {
        Microsoft::WRL::ComPtr<ICoreWebView2SharedBuffer> buffer;
        uint8_t *at = nullptr;
        size_t size = 0;
        int token = 0;
    };
    // A frame of a wallpaper to be put in memory the page keeps (SharedFrame): what does that, and says where.
    struct FrameAside {
        std::function<std::vector<uint8_t>()> make;
        SharedBody memory;  // what it writes into, held until it has
        std::shared_ptr<Pace> pace;
        UINT width = 0, height = 0;
    };
    // Answers a request once `make` has made its body on a thread of its own (answering.h); meanwhile the
    // request waits, with a deferral. `bytes`, when the body's size is known beforehand: one large enough to
    // share is then written by that thread straight into memory made for it here.
    void AnswerLater(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading, std::function<std::vector<uint8_t>()> make,
                     size_t bytes = 0);
    // The same for a picture of a theme the library and the pages beside it show (thumb/), on a few threads of their
    // own: at each new minute every card's picture is drawn again, some 15 to 30 ms each, more under load. A request
    // for the same picture (`key`) while one is waiting to be drawn takes its place, and both get the newer picture.
    void DrawLater(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading, std::function<std::vector<uint8_t>()> make,
                   const std::wstring &key);
    // The same for a frame of a wallpaper (SharedFrame), on a thread that makes nothing else: frames follow one
    // another, and wait for no other picture.
    void FrameLater(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading, FrameAside frame);
    static constexpr UINT kFramed = WM_APP + 47;
    // A frame of a panel that moves asked for by the page (moving/...), and where it goes: drawn on the panels' own
    // thread, then answered.
    struct PanelAsk {
        std::function<LivePanels::Drawn()> draw;
        std::wstring key, instance;  // the stream's panel; its component's placement
        UINT width = 0, height = 0;  // of the display
        bool shared = false;         // the page takes it through memory it keeps
        bool body = false;           // or, as a bitmap, through memory made for it (ShareBody)
        int token = 0;               // the memory it has for this panel, 0 for none
    };
    void PanelLater(ICoreWebView2WebResourceRequestedEventArgs *args, PanelAsk ask);
    // The one thread moving panels are drawn on (LivePanels::DrawAside).
    Answering &Panels();
    static constexpr UINT kPaneled = WM_APP + 48;
    struct PanelMemory {
        SharedBody memory;
        std::shared_ptr<Pace> pace;
        ULONGLONG used = 0;
    };
    // Answers the requests whose bodies `from` has made since (kAnswered, kDrawn, kFramed, kPaneled).
    void Answered(Answering *from);
    static constexpr UINT kAnswered = WM_APP + 41;
    static constexpr UINT kDrawn = WM_APP + 45;
    static constexpr int kDrawingThreads = 2;
    // Memory of `size` bytes to share with the page: false when there is no such memory to be had, and large
    // bodies go as responses' bodies from then on.
    bool ShareMemory(size_t size, SharedBody *out);
    // The response that names the memory the body is in instead of carrying it.
    Microsoft::WRL::ComPtr<ICoreWebView2WebResourceResponse> SharedResponse(const Heading &heading, const SharedBody &body);
    // Hands the memory, filled, to the page.
    void HandOver(const SharedBody &body);
    // Hands over the memory whose bodies have been copied into it since (kCopied).
    void Copied();
    static constexpr UINT kCopied = WM_APP + 43;
    bool bodiesUnshared_ = false;  // the memory could not be had once: not tried again
    struct Waiting {
        Microsoft::WRL::ComPtr<ICoreWebView2WebResourceRequestedEventArgs> args;
        Microsoft::WRL::ComPtr<ICoreWebView2Deferral> deferral;
        Heading heading;
        SharedBody shared;              // made beforehand for the body, when it is
        std::shared_ptr<bool> written;  // and the body was written into it, as the thread making it says
        SharedBody frame;               // what a frame is written into beside its body (FrameLater), held until it is
        std::function<void()> then;     // once it is answered
    };
    // Each is declared before the thread that writes into its memory, so that the thread has stopped before the
    // memory goes.
    std::map<uint64_t, Waiting> waiting_;  // by the number their bodies are made with
    std::map<uint64_t, std::function<void()>> drawnThen_;  // what is done here once a thread has made one, by its number
    std::map<std::wstring, PanelMemory> panelMemory_;      // by stream and panel, until it has not been asked for in a while
    uint64_t asked_ = 0;
    std::unique_ptr<Answering> answering_;  // once a body is made aside
    std::unique_ptr<Answering> drawing_;    // once a picture of a theme is (DrawLater)
    std::unique_ptr<Answering> framing_;    // once a wallpaper's frame is (FrameLater)
    std::unique_ptr<Answering> paneling_;   // once a panel that moves is (PanelLater)
    std::map<uint64_t, SharedBody> copying_;  // bodies being copied into memory shared with the page, by number
    uint64_t copies_ = 0;
    std::unique_ptr<Answering> copier_;  // once one is

    // --- the open theme
    void Edited(bool ok, bool live, int seq);
    void RenderPreview(bool live = false);
    // The panels of `t`, theme `id`, a request leaves to the page to draw from frames: with moving=1 those that
    // move, with blending=1 those that blend with the wallpaper, and those over them (LivePanels::Panels).
    std::vector<std::wstring> LivePanelsAsked(const std::wstring &id, const animelogon::theme::Theme &t, const std::wstring &query) const;
    // Where the page gets what covers each component of theme `t` that has a layer over it (pictures.h
    // Cover), for a picture `width` x `height` that is the wall of displays when the theme spans them
    // (`wall`): by instance, the same address for as long as it is the same picture. Empty without layers.
    std::map<std::wstring, std::wstring> Covers(const std::wstring &themeId, const animelogon::theme::Theme &t, UINT width, UINT height,
                                                bool wall);
    bool Save();
    // Once settings.ini is written or read again, and with `displays` once the displays changed: with
    // another `render_gpu`, or the main display connected to another card, the previews let go of the card
    // they drew on and choose again for their next picture. True when they do.
    bool FollowCard(bool displays = false);

    // --- what needs the elevated helper
    // One file being brought in: where it is, the name it will have (empty: the file's), and
    // the import directory it is staged in.
    struct ImportJob {
        std::wstring source, name, dir;
        // From the Steam Workshop: the item, Steam's time of its last update and its package's
        // write time (for workshop.ini), and the theme or component it replaces when it is an update.
        std::wstring item, replaces;
        long long updated = 0, fileTime = 0;
        // A plugin (.alplugin) to install rather than a theme to import.
        bool plugin = false;
        // A Workshop item's component (.alcomp), likewise.
        bool component = false;
        // A web wallpaper: `source` is its folder, a Wallpaper Engine project when `wallpaperEngine`;
        // `interactive` when the theme it comes as takes clicks on the logon screen.
        bool web = false, wallpaperEngine = false, interactive = false;
        // A Wallpaper Engine wallpaper's title and Workshop item, for the theme's credit; its author's
        // name is asked of Steam (steam_authors.h) as the import starts.
        staging::Origin origin;
    };
    // A theme from a picture, video or .altheme the person picks, the file dialog listing the
    // types of `kind` (importable.h); with `wallpaper`, a picture or video as a wallpaper alone,
    // for the open theme.
    void Import(bool wallpaper, importable::Kind kind = importable::Kind::Any);
    // A web wallpaper from a folder the person picks, as a new theme that takes clicks when `interactive`.
    void ImportWebFolder(bool interactive);
    // A plugin the person picks on the settings page, installed as a double click on it installs it;
    // with `expect`, as the update of that installed plugin, so that a file of another is refused.
    void PickPlugin(const std::wstring &expect = L"");
    // Goes through the staged plugins `which` of importJobs_ (FinishImport): each plugin once, a newer
    // version in place of the installed one, the same version skipped and an older one refused, both
    // without a prompt. Whatever would bring a plugin's program in -- a new install or an update --
    // then waits, still staged, while the page shows the warning that its program will run as SYSTEM
    // (`pluginWarning`); nothing is installed unless the person confirms it (ConfirmPlugins).
    void InstallPlugins(const std::vector<size_t> &which, const std::vector<staging::Result> &results);
    // The person's answer to the warning: installs what waits on one administrator's prompt, or drops
    // it. A plugin no theme uses yet comes with a theme of its own.
    void ConfirmPlugins(bool accepted);
    // Uninstalls a plugin from the settings page's list of plugins: with the theme bound to it, as
    // deleting that theme does (RemoveTheme), or alone when it has none.
    void RemovePlugin(const std::wstring &id);
    // Opens the log a plugin's program writes on the logon screen, if it has written one.
    void ShowPluginLog(const std::wstring &id);
    // One import or export at a time: while one runs, another is refused and the page told why.
    // True when refused. The page also disables its import and export commands while the busy bar
    // is up.
    bool RefuseWhileBusy();
    // While a change waits for the administrator prompt, ShellExecuteEx lets the window's messages
    // through. One that may ask for administrator rights itself (a page message, a finished import,
    // a theme package opened) is held until the change is done, then posted again in order: true
    // when `msg` was held. ReleaseHeld posts them once nothing waits for a prompt any more.
    bool Hold(UINT msg);
    void ReleaseHeld();
    // Asked when the window is closed during an import, an export or an upload to the Workshop, which
    // closing cancels: true to close.
    bool CloseCancels();
    // Closes the window, keeping where it was. The page has written what its fields held first, or
    // was given a second to (WM_CLOSE, closing_).
    void CloseNow();
    // Stages each file on `worker_`, then installs all of them on one prompt (FinishImport).
    // With `wallpaper` there is one file, a wallpaper alone for the open theme.
    void StartImport(std::vector<ImportJob> jobs, bool wallpaper);
    std::wstring ImportLabel() const;
    // Once the worker has staged an import: when the themes it staged bring components that can do
    // something listed (stagedcapabilities.h), the page shows what before anything is installed
    // (`capabilities`), and the import waits, still staged; otherwise it goes on (FinishImport).
    void ImportStaged();
    void FinishImport();
    // Runs the elevated command lines `groups`, as many on one administrator's prompt as a command line
    // holds; a group is never split. Stops at the first that fails, with its code (commit.h).
    int RunGroups(const std::vector<std::wstring> &groups);
    // Installs the Workshop's components staged by the jobs `which` of importJobs_ (FinishImport). An
    // update takes the id of the component it replaces, so that the themes showing that one show it, and
    // keeps its data.
    void InstallComponents(const std::vector<size_t> &which, const std::vector<staging::Result> &results);
    // Sends the page the confirmation of what the components staged can do (`list`, StagedCapabilities);
    // false when none can do anything listed, and nothing is sent. Whether it reaches the page or not, it
    // waits for the answer: a page loaded later is asked again (asking_).
    bool AskCapabilities(const std::vector<ComponentCapabilities> &list, const std::wstring &what, int count);
    // The person's answer to it: the waiting import goes on to the administrator's prompt, or nothing
    // of it is installed.
    void ConfirmCapabilities(bool accepted);
    // The person's answer to whether the theme being built replaces the one built in another folder
    // (projectbuild::FromAnotherFolder): the building goes on either way, and leaves that one alone unless `accepted`.
    void ConfirmReplace(bool accepted);
    // A component staged by ImportComponent: installed on one administrator's prompt.
    struct PendingComponent {
        std::wstring dir, name;
        bool add = false;  // added to the open theme once it is in
    };
    void CommitComponent(const PendingComponent &pending);
    // Wallpaper Engine's video and web wallpapers (workshop.h): found on `scanner_`, then shown to the
    // page, which plays the videos from a host name per folder of them. The web wallpapers among those
    // imported come as themes that take clicks when `interactive`.
    void FindWorkshop();
    void FoundWorkshop();
    void ImportWorkshop(const json::Value &ids, bool wallpaper, bool interactive);
    // A component the person picks, or `path`, as a double click on an .alcomp file gives it:
    // staged, its capabilities confirmed if it has any, then installed; with `add`, also added to
    // the theme that is open.
    void ImportComponent(bool add);
    void ImportComponentFile(const std::wstring &path, bool add);
    // The component library: deletes an imported component from this computer, on the
    // administrator's approval; adds one to any installed theme.
    void RemoveComponent(const std::wstring &id);
    void AddComponentTo(const std::wstring &component, const std::wstring &theme);
    // A format 2 component's logs and last crash (componentlogs.h), for its details on the page.
    void SendComponentLog(const std::wstring &id);
    // A sound file of the person's own for the open theme, into the library's files\: one of its
    // greeting's sounds, its music, or with `setting`, the value of that sound setting of its plugin
    // wallpaper (plugin.h).
    void ImportSound(bool music, const std::wstring &setting = L"");
    // Answers musicNext: the next of `theme`'s music files for its lock-screen preview to play.
    void NextPreviewMusic(const std::wstring &theme);
    // A picture, a video or a sound the person picks for the open theme's web wallpaper's file setting
    // `key` (websettings.h), as it takes: kept in the library (files.h) and made the setting's value.
    void ImportPageFile(const std::wstring &key);
    // The open theme's web wallpaper's preview, as it shows now, becomes the theme's still
    // (theme.<id>.still), kept by the library as a picture is (`--commit-file ... image`).
    void ChooseStill();
    // A font file the user picks, into the library's files\ and as the value of `key` of the open
    // theme's `instance`, a font setting or adjustment; with no `instance`, only into the library
    // (the settings page's list of fonts).
    void ImportFont(const std::wstring &instance, const std::wstring &key);
    // A picture the person picks for the <picture> setting `key` of the open theme's `instance`: decoded
    // here as the person (staging::Picture), kept in the library's files\ by the elevated helper unless
    // the library has it already, and made the setting's value. Refused before anything is written when
    // it would be the theme's seventeenth different picture (Library::RoomForPicture).
    void ImportPicture(const std::wstring &instance, const std::wstring &key);
    // A picture the library keeps, as a PNG at most kThumbnailSide on its longer side, for the page's
    // row of a <picture> setting (photo/<id>.png); empty when it cannot be read.
    const std::vector<uint8_t> &PictureThumbnail(const std::wstring &id);
    // After an edit is saved: a picture for a <picture> setting that the library's names
    // (Library::NamedFiles) held before it and no longer do is kept in bin_ and removed from the
    // library by the elevated helper (`--remove-file`), and one they hold again that bin_ kept is put
    // back (`--commit-file ... picture`), as undoing or redoing the edit asks. A prompt declined
    // leaves the library as it is: a picture no one names then goes with its usual tidying.
    void MovePictures();
    // Removes a font file from the library, then shows the default font wherever a theme showed it.
    void RemoveFont(const std::wstring &id);
    void RetryWallpaper(const std::wstring &id);
    // The pictures the colours of components over wallpaper `ref` are chosen by
    // (staging::WallpaperFrames): its own picture, a video's few frames, the built-in wallpaper drawn.
    // None for no wallpaper, which is black. The last few are kept.
    const std::vector<animelogon::Picture> &FramesOf(const std::wstring &ref);
    // The open theme's components' colours, chosen for the wallpaper it has and for `ref`
    // (Library::SetWallpaper).
    Rechosen Rechoose(const std::wstring &ref);
    void CopyTheme(const std::wstring &id, const std::wstring &name);
    void RenameTheme(const std::wstring &id, const std::wstring &name);
    // The theme's author and credit (theme.h), as the person gives them: empty ones are left out.
    void CreditTheme(const std::wstring &id, const std::wstring &author, const animelogon::theme::Credit &credit);
    // Theme `id` written again as `t`, under a new id that takes over its place, and `done` said.
    void Rewrite(const std::wstring &id, const animelogon::theme::Theme &t, const std::wstring &done);
    void RemoveTheme(const std::wstring &id);
    // Writes the theme as an .altheme on `exporter_` (the video's sound encoded, everything packed),
    // the busy bar up meanwhile; FinishExport says how it went. A theme whose components show pictures
    // the person chose, or use font files of the library, is not exported until the person has said
    // whether the pictures go with it and the fonts beside it: `pictures` is that answer (a bool), with
    // `fonts`, and without one the page is asked, and sends `export` again with both.
    void ExportTheme(const std::wstring &id, const json::Value &pictures, bool fonts);
    void FinishExport();
    // Removes what an export that was cancelled had written.
    void DropExport();
    // Makes the theme's preview -- its cover picture and its clip (themepreview.h) -- into a folder the
    // person picks, on `previewer_` in a child process (host_preview.cpp). It counts as an export: one
    // export or import at a time, the busy bar showing how far it has come, cancelled from the bar or
    // by closing the window (exporting_, exportCancel_). FinishPreview says how it went.
    void ExportPreview(const std::wstring &id);
    void FinishPreview();
    std::wstring PreviewLabel() const;
    // Asks where to save the diagnostics (diagnostics.h) and writes them on `diagnoser_`;
    // FinishDiagnostics says how it went, offering to show the file in File Explorer.
    void ExportDiagnostics();
    void FinishDiagnostics();
    void ShowDiagnostics();
    void SendDiagnosing();
    void Switch(bool on);
    // Installs `theme` as a new theme (and runs `then` on the same command line); its new id, or empty.
    std::wstring CommitTheme(const animelogon::theme::Theme &theme, const std::wstring &then = L"");
    // What of the installed wallpapers and components the jobs `staged` are to use again; looked
    // at only when one of them is an update.
    steam_workshop::Reuse StagedReuse(const std::vector<size_t> &staged) const;
    // What the elevated helper runs after installing the update staged for `job`: the theme it
    // replaces goes, with the wallpaper and components only that theme used, unless a package
    // staged with it is to use them again (`reuse`). Empty when it replaces nothing.
    std::wstring ReplaceCommands(const ImportJob &job, const steam_workshop::Reuse &reuse) const;

    // --- the Feed page (host_feed.cpp): the components' own data, read and written through the
    // AnimeLogon service (feeddata.h)
    // A page message about the Feed; false when `op` is not one.
    bool OnFeedMessage(const std::wstring &op, const json::Value &m);
    void SendFeed();
    void FeedWrite(const json::Value &m);
    // One of a component's secrets, written or emptied; the page never gets a value back.
    void FeedSecret(const json::Value &m);
    void FeedLock(bool locked);
    // Asks an administrator to approve opening the locked Feed page in this window, on the elevated
    // helper's prompt; tells the page whether it may (declined, not approved, or busy: it may not).
    void FeedApprove();
    void SendFeedGate(bool opened);
    bool FeedLocked() const;
    // Whether this window opens the Feed page though it is locked: a sandbox's, one run elevated, or
    // one an administrator approved it in (feedApproved_).
    bool FeedElevated() const;
    // Gives the previews (skin::UsePreviewStores) the stores in feedCache_.
    void UseFeedStores();

    // --- the Steam Workshop (host_steam.cpp): only in the Steam edition, whose helper is in a
    // steam\ folder beside the program (steam_client.h)
    struct SteamRequest {
        std::wstring kind;  // the operation asked
        int seq = 0;        // the page's number for a query, to drop answers it no longer waits for
        std::wstring item;
        bool on = false;
    };
    // Shown item by item in the library: an item, what workshop.ini has for it and its folder.
    struct SteamShown {
        steam_workshop::Kind kind = steam_workshop::Kind::Theme;
        steam_workshop::Item item;
        steam_workshop::Folder folder;
        steam_workshop::State state = steam_workshop::State::NotDownloaded;
        steam_workshop::Record record;
        bool recorded = false;
    };
    static constexpr UINT kSteamLines = WM_APP + 16;  // the helper wrote something, or has gone
    void StartSteam();
    void StopSteam();
    // The fixture's folder as a host name for its preview pictures, when the stand-in for Steam's
    // library is in use (development only). Before the page loads, as every mapping.
    void MapSteamFixture(ICoreWebView2 *view);
    // A page message about the Workshop; false when `op` is not one.
    bool OnSteamMessage(const std::wstring &op, const json::Value &m);
    void OnSteamLines();
    long long SteamAsk(const SteamRequest &request, const std::function<void(json::Writer &)> &params = {});
    void SteamAnswered(const SteamRequest &request, const json::Value &answer);
    void SteamEvent(const json::Value &event);
    void AskSubscribed();
    void SendSteamItems();
    void SendSteamStatus(const json::Value &status);
    void InstallFromSteam(const json::Value &ids);
    // One of Steam's own pages, opened in Steam: the Workshop, an item's page, the Workshop's legal
    // agreement, Steam's rules for what people publish, or Steam itself (`what` "workshop", "item",
    // "agreement", "rules" or "steam").
    void OpenInSteam(const std::wstring &what, const std::wstring &item);
    void SteamDownload(const std::wstring &item, bool hurry);

    // --- publishing a theme or component to the Workshop (host_publish.cpp)
    static constexpr UINT kCoverDone = WM_APP + 32, kPublishPacked = WM_APP + 33;
    enum class Cover { None, Wanted, Drawing, Made };
    // Why the theme or component `id` cannot be published, or None.
    steam_workshop::Refusal PublishRefusal(steam_workshop::Kind kind, const std::wstring &id) const;
    // The component `id` as the library lists it, or null.
    const animelogon::ComponentEntry *Component(const std::wstring &id) const;
    // Opens the page's publish dialog for the theme or component `id`, or says why it cannot be published;
    // then asks Steam for the items the account published. `item`: the one to update, when it was
    // published as several.
    void OpenPublish(steam_workshop::Kind kind, const std::wstring &id, const std::wstring &item);
    // The same for the project open here, whose theme is built for it into publishDir_ alone.
    void OpenPublishProject();
    // Opens it for an item of the account's that keeps its files: only what Steam says about it changes.
    void OpenDetails(const std::wstring &item);
    bool StartDialog(steam_workshop::Kind kind, const std::wstring &id, const std::wstring &name);
    // The dialog was closed without publishing: what was made for it goes.
    void ClosePublish();
    // The items the account published, for the Editor's list of them and the dialog: the page hears all
    // of them at once, with the components of the person's own that can be published.
    void AskPublished();
    void PublishedAnswered(const SteamRequest &request, const json::Value &answer);
    const json::Value *OwnItem(const std::wstring &item) const;
    // Deletes an item of the account's from the Workshop, which the page has asked about; the theme or
    // component it was made from stays.
    void DeletePublished(const std::wstring &item);
    void DeleteAnswered(const std::wstring &item, const json::Value &answer);
    // The preview picture of the theme in the dialog, with or without the pictures the person chose for
    // its components, drawn on `coverer_` in a child process; the page shows it as publish/cover-<0|1>.jpg.
    std::wstring CoverPath(bool pictures) const;
    std::wstring PackedPath(bool pictures) const;  // a project's theme (packed_)
    void MakeCover(bool pictures);
    // A component's: the picture its author gave it, or the component as the library draws it, large on
    // AnimeLogon's own wallpaper, square. Drawn here, at once.
    bool DrawComponentCover(const std::wstring &id, const std::wstring &path);
    void CoverDone(bool pictures, int seq);
    void SendCover(bool pictures, const std::wstring &error);
    // A picture of the author's as the item's preview instead: one they pick, then the file at `source`
    // kept beside the covers, made smaller if Steam would not take it. The page shows it as publish/own.
    void PickPreview();
    bool TakePreview(const std::wstring &source, std::wstring *error);
    void SendPreviewPicture();
    // Publishes what the dialog is for as it was filled in: packed on `publisher_`, then uploaded. Whatever
    // goes wrong, the page hears why and opens the dialog again as it was (PublishFailed).
    void Publish(const json::Value &form);
    void PublishPacked();
    void PublishProgress(const json::Value &event);
    void PublishAnswered(const json::Value &answer);
    void PublishFailed(const std::wstring &why);
    // Keeps in workshop.ini that what is being published is `item`: of a project, that the theme it was built
    // as is, or with none in the library, the project itself by its id.
    void PublishItem(const std::wstring &item);
    // Keeps in the project's folder that it was published as `item`, also when it was closed meanwhile.
    void ProjectPublished(const std::wstring &item);
    void EndPublish();
    void StopPublish();  // the window is gone
    // After an import: what was installed from the Workshop goes into workshop.ini, and an update
    // takes over the place of the theme it replaced. Returns how many of the jobs were updates.
    int RecordSteamInstalls(const std::vector<size_t> &staged, const std::vector<std::wstring> &added,
                            const std::vector<staging::Result> &results);

    // --- the project open here (host_project.cpp)
    static constexpr UINT kProjectProgress = WM_APP + 34, kProjectDone = WM_APP + 35;
    // A page message about the project, or one to its theme's page that is the project's to answer; false
    // when it is neither.
    bool OnProjectMessage(const std::wstring &op, const json::Value &m);
    void NewProject(const json::Value &m, int seq);
    void ProjectOpened(const std::wstring &op, bool ok, int seq, const std::wstring &why);
    // After an edit to the project: written, shown and answered. `aside`: the state is written on a thread of its own
    // (Projects::SaveAside), and a failure said once it is known (kSaveFailed).
    void ProjectEdited(const std::wstring &op, bool ok, bool live, int seq, const std::vector<std::wstring> &made, std::wstring why,
                       bool aside = false);
    // What Projects::SaveAside is told to do when the state could not be written: tell the window.
    std::function<void()> SaveFailed() const;
    static constexpr UINT kSaveFailed = WM_APP + 44;
    void AnswerProject(const std::wstring &op, int seq, bool ok, const std::wstring &why, const std::vector<std::wstring> &made);
    // Sends the page the project, unless it has it as it is.
    void SendProject(bool dragging = false);
    // Writes the project's theme to `path`, or with none builds it into the library.
    void BuildProject(const std::wstring &path, bool pictures, int seq);
    // Runs `work` on `worker_`, counting as an import, with the busy bar saying `label`; ProjectDone goes on
    // with what `op` asked.
    void ProjectWork(const std::wstring &op, const std::wstring &label, int seq, std::function<staging::Result(const staging::Progress &)> work);
    void ProjectDone();
    void StopProject();  // the window is gone
    // Whether a project may be made of an installed theme: one that is the person's own, not what came with
    // AnimeLogon, with a plugin or from someone's Workshop item.
    bool ForProject(const std::wstring &theme, const steam_workshop::Records &records) const;
    void SendRecentProjects();
    // Draws the open project for the Editor's list of recent ones, and keeps the picture in its folder. Its scene is
    // as the stage showed it last: to be called before the stage is let go of. Without such a frame, or with one that
    // is not divided where the components lie now, the picture kept before stays.
    void KeepProjectPicture();

    // --- its scene on the stage (host_stage.cpp)
    // Whether `theme` is the open project, and its picture a scene.
    bool ProjectAnimated(const std::wstring &theme) const;
    // After anything done to the project: the stage shows its scene as it is now, or is let go of. ShowProject
    // also draws the preview picture again where the scene has just come or gone under it.
    void ShowStage();
    void ShowProject();
    void StopStage();
    void SayStage();  // tells the page why the scene is not drawn, when that is another reason than before
    animelogon::scenedraft::Source StagePixels() const;
    // What the page's pointer is over.
    scenedrag::Canvas StageCanvas();
    // SceneFrame for the open project.
    bool ProjectFrame(UINT width, UINT height, const std::wstring &query, double time, bool motion, std::vector<uint8_t> *bytes,
                      std::wstring *headers, size_t *pictureBytes);
    void ProjectHit(const json::Value &m, int seq);
    // Values of the project's settings the stage is drawn with (projectTry), by id; none for the defaults.
    void ProjectTry(const json::Value &m);
    animelogon::scenegraph::Values stageValues_;
    // The additive tracks the stage is drawn with alone (projectSolo), by id; and the scene as that and the muted ones
    // leave it, kept while nothing of it changes.
    void ProjectSolo(const json::Value &m);
    animelogon::scenedraft::StateRef HeardScene();
    std::set<std::wstring> solo_;
    struct {
        std::shared_ptr<const project::Animation> of;
        std::set<std::wstring> solo;
        animelogon::scenedraft::StateRef scene;
    } heard_;
    std::shared_ptr<const project::Animation> stageScene_;  // the scene `stageFrames_.hears` is of
    // A picture or a mask of the project, by the name of its pixels, small, as a PNG; empty when there is none.
    const std::vector<uint8_t> &ProjectThumb(const std::wstring &pixels);
    std::map<std::wstring, std::vector<uint8_t>> thumbs_;

    // --- the effect browser's moving thumbnails of the project's picture (host_effects.cpp, effectthumbs.h)
    // From the page: effectThumbs {picture, width, height, side, sprite, list}; to it, effectThumb {key, ok, frames}
    // as each is drawn, which it then fetches as fx/<key>.jpg.
    void EffectThumbs(const json::Value &m);
    void EffectThumbsMade();
    // Before the folder of the project they are of goes: nothing is read from it after.
    void ForgetEffectThumbs();
    static constexpr UINT kEffectThumbs = WM_APP + 61;
    std::unique_ptr<effectthumbs::Maker> effectThumbs_;
    std::shared_ptr<effectthumbs::Gate> effectGate_ = std::make_shared<effectthumbs::Gate>();

    // --- the author's own presets (host_presets.cpp, presetstore.h)
    void OnPresetMessage(const std::wstring &op, const json::Value &m);
    bool ExportPresets(const json::Value &m, presets::Refusal *why);
    // `ids`: those kept; `there`: how many of the file were there already.
    bool ImportPresets(const json::Value &m, std::vector<std::wstring> *ids, size_t *there, presets::Refusal *why);
    void PresetsRead();
    void SendPresets();
    static constexpr UINT kPresetsRead = WM_APP + 62;
    presets::Store presets_{animelogon::paths::UserDataDir() + L"\\presets"};
    bool presetsRead_ = false;
    std::shared_ptr<presets::Contents> presetsFound_ = std::make_shared<presets::Contents>();  // as the first reading leaves them
    std::unique_ptr<Messaging> presetReading_;  // once they are asked for

    // --- areas of it, painted, picked and cut out (host_area.cpp)
    static constexpr UINT kAreaDone = WM_APP + 37;
    struct AreaJob;
    void ProjectArea(const json::Value &m);
    void ProjectBrush(const json::Value &m, int seq);
    void ProjectPick(const json::Value &m, int seq);
    void ProjectShape(const json::Value &m, int seq);
    void ProjectCut(const json::Value &m, int seq);
    // What a job at an area reads; false when there is no such area.
    bool AreaJobFor(const sceneedit::AreaId &id, AreaJob *job) const;
    void StartArea(std::shared_ptr<AreaJob> job);
    // Waits for the job beside the window's thread, if any, and puts what came of it into the project.
    void FinishArea();
    // The stroke being painted is at its end; the project still has it to keep (Projects::EndStroke).
    void EndBrush();
    void BrushTouched(const RECT &part);
    // Tells the page where the area worked on has become another, or with `whole` all of it.
    void ShowArea(bool whole);
    void SendArea(const RECT &part, bool empty);
    // area.bin?<left>,<top>,<right>,<bottom>: one byte a pixel of the area the page was told of last.
    std::vector<uint8_t> AreaBytes(const std::wstring &query) const;
    // The scene with the layer worked on kept in its place.
    animelogon::scenedraft::StateRef HeldForArea(const animelogon::scenedraft::StateRef &scene);
    void StopArea();
    std::shared_ptr<AreaJob> areaJob_;
    WPARAM areaNumber_ = 0;        // its number, which kAreaDone says
    sceneedit::AreaId areaOf_;     // the area worked on, and the layer it is of
    std::wstring areaLayer_;
    animelogon::scenedraft::PixelsRef areaShown_;  // as the page has it, with the name it has in the project
    std::wstring areaShownName_;
    // Kept while the tool is in use.
    animelogon::scenedraft::PixelsRef areaPicture_;
    animelogon::paint::GuideRef areaGuide_;
    std::wstring areaPictureName_, areaGuideFor_;
    struct {
        sceneedit::AreaId id;
        int gesture = 0;
        std::wstring mask;  // the scene's, or empty
        std::shared_ptr<animelogon::scenedraft::Pixels> pixels;
        std::unique_ptr<animelogon::paint::Stroke> stroke;
    } brush_;
    struct {
        animelogon::scenedraft::StateRef of;
        std::wstring layer;
        animelogon::scenedraft::StateRef scene;
    } areaStill_;

    // --- the bones of its layers (host_rig.cpp)
    static constexpr UINT kRigDone = WM_APP + 36;
    struct RigJob;
    void ProjectRig(const json::Value &m, int seq);
    void ProjectBones(const json::Value &m);
    void ProjectWeights(const json::Value &m, int seq);
    void StartRig(std::shared_ptr<RigJob> job);
    // Waits for the rig being made, if any, and puts it into the scene.
    void FinishRig();
    // Has a mesh made anew for bones whose layer is no longer what theirs was made for.
    void CheckRigs();
    // The scene for the stage: the project's, its bones held still while the page says so.
    animelogon::scenedraft::StateRef StageScene();
    // Sends the weights worked out since (kWeighed).
    void Weighed();
    static constexpr UINT kWeighed = WM_APP + 42;
    std::unique_ptr<Messaging> weighing_;          // once weights are asked for
    animelogon::scenedraft::PixelsRef weighedRig_;  // the rig they were last asked of, kept while the tool is in use
    std::shared_ptr<RigJob> rigJob_;
    WPARAM rigNumber_ = 0;  // its number, which kRigDone says
    struct RigFor {
        std::wstring picture, mask;  // their files
        double margin = 0;
        project::MeshSetup mesh;     // as the person set it up, its masks by their files
        bool operator==(const RigFor &o) const { return picture == o.picture && mask == o.mask && margin == o.margin && mesh == o.mesh; }
    };
    std::map<std::wstring, RigFor> rigFor_;  // a rig's file -> what its mesh and weights were made for
    std::pair<animelogon::scenedraft::PixelsRef, animelogon::scenedraft::PixelsRef> rigPictures_;  // kept in memory while the tool is in use
    std::wstring bonesOf_;                         // the layer the tool is at
    std::wstring heldOf_;                          // the layer whose bones are, or were last, held still
    bool rest_ = false;
    double heldPart_ = 1, heldAt_ = 0;             // how far from rest they are, 0 to 1, and when that was
    struct {
        animelogon::scenedraft::StateRef of;
        std::wstring layer;
        double part = 1;
        animelogon::scenedraft::StateRef scene;
    } still_;
    // A shape of the tool's layer shown alone at its whole weight while it is edited (projectBones `shape`), and a
    // stroke of it shown before it is a step (projectSculpt): the rig that would make, by a name only the stage knows.
    void ProjectSculpt(const json::Value &m, int seq);
    // The eyes in a box the person drew over a layer's picture (eyefinder.h), for them to set the lines from.
    void ProjectEyes(const json::Value &m, int seq);
    // Where the brush that repairs the skin over a layer's eyes can change anything (eyemaker::Reach).
    void ProjectEyesReach(const json::Value &m, int seq);
    // Makes the closing eyes of a layer (eyemaker.h), on the rig's thread.
    void ProjectEyesMake(const json::Value &m, int seq);
    static void MakeEyes(RigJob &job, project::Folder &folder);
    // The rig file `name` read, the last one asked for kept.
    std::shared_ptr<const animelogon::rig::Rig> RigOf(const std::wstring &name);
    std::wstring shapeOf_;
    // While the eyes of the tool's layer are worked on, nothing over it is drawn but what closes them (projectBones `alone`).
    animelogon::scenedraft::StateRef Uncovered(const animelogon::scenedraft::StateRef &scene);
    bool alone_ = false;
    struct {
        animelogon::scenedraft::StateRef of;
        std::wstring layer, lids;
        animelogon::scenedraft::StateRef scene;
    } uncovered_;
    double lidsAt_ = -1;  // how far the eyes of the tool's layer are shown closed, 0 to 1, or below 0 for as the scene has them
    std::optional<std::array<double, 2>> gazeAt_;  // and where they look, across and up, 0 to 1 each; without, as the scene has them
    struct {
        project::AnimationRef of;  // what it was made from: once the project is another, it is done with
        std::wstring asset, name;
        animelogon::scenedraft::PixelsRef pixels;
    } sculpt_;
    int sculpts_ = 0;
    std::pair<std::wstring, std::shared_ptr<const animelogon::rig::Rig>> rigRead_;
    struct {
        animelogon::scenedraft::StateRef of;
        std::wstring layer, shape, live;
        double lids = -1;
        std::optional<std::array<double, 2>> gaze;
        animelogon::scenedraft::StateRef scene;
    } shaped_;

    // The proportions of what a theme is shown on, for its pictures (wall.h): the wall of every
    // display when spanning, otherwise the display (the theme's own in per-monitor mode, else
    // the main one).
    void Shape(const std::wstring &themeId, UINT width, UINT *height) const;
    // A frame of theme `id`'s scene or plugin wallpaper for the page at `width` x `height`; `query`
    // says the rest (scene/<id>.bmp in OnResource). `bytes` is BMP, of which the first
    // `pictureBytes` are the picture the theme's brightness and blur go on (none: zero), and
    // `headers` are further response headers.
    bool SceneFrame(const std::wstring &id, UINT width, UINT height, const std::wstring &query, std::vector<uint8_t> *bytes,
                    std::wstring *bounds, std::wstring *headers, size_t *pictureBytes);
    // The scenePreviews_ entry that draws theme `id`'s frames for the page at `width` x `height`, and
    // the size it draws them at: each draws at one of a few widths. The lock screen
    // preview's (`lock`) is apart from the theme page's, and one with sound (`audio`) from one without.
    // `family` is the key without its size, for a plugin's or a web wallpaper's; empty for a scene's.
    std::wstring SceneKey(const std::wstring &id, UINT *width, UINT *height, bool lock, bool audio,
                          const animelogon::WallpaperInfo **plugin = nullptr, std::wstring *family = nullptr);
    // What the lock-screen preview draws components with, format 1 and format 2 alike, as this
    // person's own lock screen would: the battery now; what is playing in this session, with its
    // cover, if settings.ini's `media` allows it; Caps Lock and the input language; their account
    // picture; and the machine's counters and network as far as the theme shown reads them
    // (LockReads). What this window does not read is as previews make it up (LockSnapshot): the
    // volume, the brightness and the wallpaper's music, which the preview only plays at changing
    // (locksession.h); and the notifications, the calendar and focus, which Windows gives only where
    // the person allowed it under Privacy & security, and which a preview does not ask for. `ready`
    // is false until what is playing and what the theme reads of the machine have been read once
    // (each on a thread of its own).
    animelogon::data::Snapshot LockData(bool *ready);
    // What the lock-screen preview's theme reads of the machine (its counters; when Windows started
    // and whether a restart waits) and of its network, for LockData to read it: from the theme's
    // entrance.json, which the preview asks for first. Starts reading afresh when that changes.
    void LockReads(bool machine, bool network, bool boot);
    // The lock-screen preview's components that take input (locksession.h) for theme `id` at the size
    // `query` names (w=, h=, and r= the theme's revision), made the first time the page asks for one
    // of their frames or sends an input, and given the machine's data again every half second. Null
    // when no component of the theme is shown, or the settings say components take no input.
    LockSession *LockFor(const std::wstring &id, const std::wstring &query);
    // An input in the lock-screen preview (`lockInput`), and its answer to the page.
    void LockInput(const json::Value &m);
    // Where the displays are in a picture `width` x `height` when spanning; empty otherwise.
    std::vector<Screen> Wall(UINT width, UINT height) const { return app::Wall(library_.settings(), monitors_, width, height); }
    std::vector<animelogon::scenegraph::Area> WallAreas() const { return app::WallAreas(library_.settings(), monitors_); }
    // The displays as they are now. In a sandbox, a made-up arrangement can stand in for them
    // (displays.txt in the sandbox's folder), so that several displays can be tried on a machine
    // with one; never outside a sandbox.
    static std::vector<animelogon::MonitorInfo> Displays();
    // The displays were added, taken away, moved or set to another resolution or scale while the
    // window is open: read again, and the page told, which draws its pictures again.
    void DisplaysChanged();

    HWND hwnd_ = nullptr;
    int show_ = SW_SHOWNORMAL;
    bool dark_ = false;
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> env_;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller_;
    Microsoft::WRL::ComPtr<ICoreWebView2> view_;

    // Messages from the page, in order, waiting for the message loop to answer them.
    std::deque<json::Value> inbox_;
    std::vector<UINT> held_;  // Hold
    bool ready_ = false;  // the page has asked for its state
    // Whether a newer AnimeLogon is out (updates.h): asked once the page is there, unless the person
    // turned it off; the answer is kept for the links the page opens.
    std::unique_ptr<updates::Check> updateCheck_;
    updates::Answer update_;
    void CheckForUpdate();
    // What discover.json says, in a version without Steam (updates.h DiscoverCheck): read with the check
    // for a newer version, for the title bar's notice, or the first time the Discover page asks; once a run. The pages it names are kept for "link".
    std::unique_ptr<updates::DiscoverCheck> discoverCheck_;
    updates::DiscoverAnswer discover_;
    void ReadDiscover();
    void SendDiscover();
    // What the page is to show once it can, when the icon or the other window asked: what IsShowTarget
    // takes, or in the Editor a theme's id; or nothing.
    std::wstring reveal_;
    // Theme packages, plugins and component packages to import once the page is there: this window's own command line's, and those
    // of later starts of the program that came here instead (kAskOpen), which set openAsked_.
    std::vector<std::wstring> opening_;
    bool openAsked_ = false;

    // The window's frame without Windows' caption: the page's bar is the title bar (frame.h).
    Frame frame_{[this](const json::Writer &message) { Send(message); }};

    // The stores the library is over: those on disk, and the open project (projects.h).
    Projects projects_{DiskStores()};
    std::wstring projectSent_;  // the last `project` message
    std::vector<std::wstring> recent_;  // the folders of the recent projects as the page was last told
    static constexpr const wchar_t *kProjectPicture = L"\\picture.png";  // in a project's folder
    // What ProjectWork is at, and the page's number for it: a new project's folder until it is one, or the
    // project as it was when it was to be built, and the import directory it is staged in. The worker
    // writes projectResult_ before it says it is done.
    std::wstring projectOp_, projectLabel_, newProjectName_, projectDir_;
    int projectSeq_ = 0;
    std::unique_ptr<project::Folder> newProject_;
    // A new project of a Photoshop file or of an example: its scene, and what was said of a file's layers, from the
    // worker.
    project::AnimationRef newProjectScene_;
    std::vector<std::wstring> newProjectNotes_;
    std::unique_ptr<projectbuild::Snapshot> projectTaken_;
    staging::Result projectResult_;
    Library library_;
    Pictures pictures_;
    // FramesOf's pictures, by wallpaper, the latest last.
    std::vector<std::pair<std::wstring, std::vector<animelogon::Picture>>> frames_;
    // The panels the page draws moving over the pictures (spectra, and what moves on its own), and
    // which panels the open theme's picture left out for it ("<instance>.p<n>").
    LivePanels live_{library_};
    // The lock-screen preview's data as its moving panels were last given it, and when it was read:
    // read again at most every kLiveIdleMs, not for each of their frames.
    animelogon::data::Snapshot liveLockData_;
    ULONGLONG liveLockAt_ = 0;
    // The power the machine is on, as last read (SendEnvironment): the components' frame rate cap the
    // previews' moving panels and live components keep to follows it, as on the logon screen.
    bool onBattery_ = false, energySaver_ = false;
    // The previews' sound giving way to other programs' (settings.ini video_audio_yield): the
    // lock-screen preview's music plays while `lockMusic_`; whether any preview's sound gives way now
    // is told to the page as it changes (`previewYields_`).
    PreviewYield previewYield_;
    bool lockMusic_ = false, previewYields_ = false;
    std::vector<float> heardLeft_, heardRight_;  // what a web wallpaper's preview hears, the channels apart
    std::vector<std::wstring> previewMoving_;
    std::vector<animelogon::MonitorInfo> monitors_;

    // The open theme's picture, at the size the page shows it. When the page may play video and
    // the wallpaper is one, the picture is the components alone (a PNG) to lay over the video.
    UINT previewW_ = 0, previewH_ = 0;
    // The size it was last drawn at: smaller than that while a live edit is under way.
    UINT drawnW_ = 0, drawnH_ = 0;
    bool previewMotion_ = false, previewLayer_ = false;
    // The page lists components to add under every layer of the open theme's picture: the one pointed at is shown
    // there, so the picture is divided under its lowest layer as it will be once one is (Divided).
    bool addingUnder_ = false;
    // The picture of the components, or of everything; where the wallpaper is divided at its layers (parts.h), one
    // of the components on each level, how many of the wallpaper's pieces lie under them: empty where there are none.
    std::vector<std::vector<uint8_t>> previewBytes_;
    Division previewDivision_;
    std::vector<uint8_t> snapshot_;  // Snapshot's PNG until the page has fetched it
    // PictureThumbnail's PNGs, by picture id: a picture's id is its content, so one never changes.
    // A theme names at most 16; a few themes' worth are kept.
    static constexpr UINT kThumbnailSide = 256;
    std::map<std::wstring, std::vector<uint8_t>> thumbnails_;
    // The library's names as the page was last sent them, which the next saved edit is compared with
    // (MovePictures); whether they are known yet. The pictures this window took out of the library.
    std::set<std::wstring> named_;
    bool namedKnown_ = false;
    // The number of the last change the page had shown before it was told of here, which it counts; 0 before the first.
    int shown_ = 0;
    PictureBin bin_;
    std::vector<Bound> bounds_;
    std::map<std::wstring, std::wstring> previewCovers_;  // what covers the preview's components (Covers)
    std::vector<Glass> glasses_;  // the preview's glass, for the page to draw where it is a layer
    std::vector<Screen> screens_;
    unsigned previewRev_ = 0;
    bool saveFailed_ = false;
    // A scene, a plugin or a web wallpaper drawn for a preview of one theme at one size.
    // Lets go of a scene's preview on a thread of its own: its renderer's process is given up to 200 ms to
    // end (scene::Host), which the window does not wait for.
    struct LetGoAside {
        void operator()(animelogon::scene::Preview *preview) const;
    };
    struct SceneEntry {
        std::unique_ptr<animelogon::scene::Preview, LetGoAside> preview;
        ULONGLONG opened = 0;  // a scene's: when its renderer still being made was asked for
        std::unique_ptr<animelogon::plugin::Preview> plugin;
        std::unique_ptr<WebPreview> web;
        animelogon::websettings::Document webDocument;  // a web wallpaper's settings
        animelogon::plugin::Manifest manifest;  // a plugin's
        animelogon::skin::Values given;         // the theme's values a plugin or a page was last given
        std::wstring signature;
        animelogon::WallpaperInfo wallpaper;
        ULONGLONG used = 0;
        // A plugin's or a web wallpaper's: SceneKey's `family`, and the size its program was started at,
        // which it goes on drawing at when the page that shows it is resized (SceneFrame `was`), for the
        // page to scale.
        std::wstring family;
        UINT width = 0, height = 0;
        bool failed = false;
        bool still = false;    // a scene's: the page shows single frames of it, not one after another
        animelogon::data::Media media;  // a scene's: what played when that was last known
        bool hears = false;                  // a scene's: something in it follows the sound
        animelogon::spectrum::Sound sound;   // and what it has heard
        bool unheard = false;  // a web wallpaper's sound has no output to play on: said once
        // A plugin's: showing the sign-in screen, and the stand-in controls and the pointer as the
        // page last gave them; a web wallpaper's pointer.
        bool credential = false;
        std::wstring mock, point;
        bool sent = false;  // a plugin's or a scene's: its newest frame has been sent to the page
        std::shared_ptr<const Parts> stillSent;  // StillFrame's, sent last
        // The memory its frames reach the page through (SharedFrame), and the token the
        // page knows it by; or `unshared`, where it cannot be had and frames go as bitmaps.
        SharedBody shared;
        bool unshared = false;
        std::shared_ptr<Pace> pace;
    };
    // Puts in what a scene hears now: what this computer plays, or with `sample` and nothing playing, a made-up beat.
    void SceneSound(SceneEntry *entry, double time, bool sample, animelogon::scenegraph::Inputs *data);
    std::map<std::wstring,SceneEntry> scenePreviews_;
    LiveStage stage_;
    SceneEntry stageFrames_;     // how its frames go to the page, and when one was last asked for
    std::wstring stageSaid_;     // SayStage's last
    bool previewAnimated_ = false;  // the preview picture lies over the project's scene
    // SceneFrame's answer when nothing has been drawn since the frame sent last: OnResource sends 204 with
    // this header, and the page asks again shortly (media.tsx SceneFrames).
    static constexpr const wchar_t *kSameFrame = L"X-Scene-Same: 1";
    // The page asks again though it wants only one picture.
    static constexpr const wchar_t *kMoreFrames = L"X-Scene-More: 1";
    // What a scene reads now, and how theme `id` has it lie on the display; false while what plays is not
    // known yet and no frame was sent before.
    bool SceneInputs(const std::wstring &id, double time, SceneEntry *entry, animelogon::scene::Inputs *inputs);
    // SceneFrame for a theme whose wallpaper is the plugin `wallpaper` (plugin.h): its program in
    // preview mode, or the theme's still where it cannot draw.
    // `asked` is the page's own size (width), which its bounds are in; the program draws at one of a
    // few (SceneKey).
    bool PluginFrame(const std::wstring &id, const animelogon::WallpaperInfo &wallpaper, UINT width, UINT height, UINT asked,
                     const std::wstring &query, bool audio, SceneEntry *entry, std::vector<uint8_t> *bytes, std::wstring *bounds,
                     std::wstring *headers, size_t *pictureBytes);
    // SceneFrame for a theme whose wallpaper is the web wallpaper `wallpaper`: its page in web.exe,
    // given the theme's values and the pointer the page passes on (`point`), or the theme's still
    // where it cannot draw. Its frames say where the page takes clicks (X-Web-Regions). With `audio`
    // (the lock-screen preview's sound), the page's sound plays as the logon screen would play it.
    bool WebFrame(const std::wstring &id, const animelogon::WallpaperInfo &wallpaper, UINT width, UINT height,
                  const std::wstring &query, bool audio, SceneEntry *entry, std::vector<uint8_t> *bytes, std::wstring *bounds,
                  std::wstring *headers, size_t *pictureBytes);
    // SceneFrame for a theme whose wallpaper is a scene that is being drawn: the newest frame with the
    // theme's values, `time` seconds in, one after another or (without `motion`) a single one. While a change is being drawn the one before it stays, and the page is told to
    // ask again.
    bool ScenePicture(const std::wstring &id, const std::wstring &query, double time, bool motion, SceneEntry *entry,
                      std::vector<uint8_t> *bytes, std::wstring *bounds, std::wstring *headers, size_t *pictureBytes);
    // A plugin's, a web wallpaper's or a scene's frame `frame` through memory shared with the page: what puts it
    // there and says where in it (JSON) is then in frameAside_, for OnResource to have made on a thread of its own
    // and answer with. False where memory cannot be shared, and frames go as bitmaps.
    // `looked`: the frame has the theme's brightness and blur already.
    bool SharedFrame(const std::wstring &id, const std::wstring &query, const std::shared_ptr<const animelogon::plugin::Layers> &frame,
                     bool credential, SceneEntry *entry, std::wstring *headers, bool looked = false);
    FrameAside frameAside_;
    // Memory the page keeps and is told of by its token (media.tsx sharedMemory), for pictures that follow one
    // another: at least `size` bytes, in whole steps of `step`. False when there is no such memory to be had.
    bool SharePixels(size_t size, size_t step, SharedBody *out);
    bool pixelsUnshared_ = false;  // it could not be had once: not tried again with this browser
    // Where theme `t`'s wallpaper is divided for its components (parts.h); nowhere while they are not shown. Also under
    // the lowest layer of the open theme while the page lists components to add there (addingUnder_).
    Division Divided(const std::wstring &id, const animelogon::theme::Theme &t) const;
    // A wallpaper that stands still, divided so, as a frame in pieces. False when it is not there.
    bool StillFrame(const std::wstring &id, UINT width, UINT height, const std::wstring &query, SceneEntry *entry,
                    std::vector<uint8_t> *bytes, std::wstring *headers);
    int sharedTokens_ = 0;
    PreviewMedia previewMedia_;
    animelogon::web::Playing playing_;  // what plays, as web wallpapers' previews are told it
    // LockFor's session, what it was made for, and when it was last asked for and last given data:
    // let go when the preview closes, or once nothing has asked for it in a while.
    std::unique_ptr<LockSession> lock_;
    std::wstring card_;           // the `render_gpu` the previews draw by (FollowCard)
    LUID cardDisplay_{};          // and the adapter the main display was on
    ULONGLONG browserAsked_ = 0;  // when StartBrowser was first called
    // The page's process ended, or the browser, which takes the page with it: each is started again.
    Restarts pageRestarts_, browserRestarts_;
    void PageEnded();
    void BrowserEnded();
    std::wstring lockKey_;
    ULONGLONG lockUsed_ = 0, lockDataAt_ = 0;
    // The account picture the lock-screen preview shows (LockData), and the file it was read from.
    userpictures::Stamp accountStamp_;
    animelogon::data::Picture accountPicture_;
    // The machine and its network as the lock-screen preview's theme reads them (LockReads), what of
    // that has been read (data::Part bits: kMachinePart, kBootPart, kNetworkPart), and when LockData
    // was last asked for: let go once nothing has asked for half a minute.
    std::unique_ptr<MachineFeed> machineFeed_;
    bool readsMachine_ = false, readsNetwork_ = false, readsBoot_ = false;
    unsigned machineKnown_ = 0;
    ULONGLONG lockAsked_ = 0;

    // An import: staged on `worker_`, installed by the elevated helper afterwards. The worker
    // writes only the atomics and, before it says it is done, importResults_.
    std::thread worker_;
    std::atomic<bool> cancel_{false};
    std::atomic<bool> importing_{false};
    std::atomic<int> importPermille_{0};
    std::atomic<int> importIndex_{0};
    // While the import asks Steam who made the Wallpaper Engine wallpapers it brings in.
    std::atomic<bool> importAsking_{false};
    std::vector<ImportJob> importJobs_;
    // Plugins staged and checked, waiting for the person to confirm the warning (InstallPlugins).
    struct PendingPlugin {
        std::wstring dir;       // its staging directory, kept until it is installed or dropped
        staging::Result result;
        std::wstring previous;  // the version it replaces; empty for a new install
    };
    std::vector<PendingPlugin> pendingPlugins_;
    // Waiting for the person to confirm what the components it brings can do: a component staged on
    // its own (`dir` not empty), or the themes of importJobs_ (`themes`).
    PendingComponent pendingComponent_;
    bool pendingThemes_ = false;
    // A project staged to be built waits likewise (ProjectDone), still an import under way; and what is asked about it.
    bool pendingBuild_ = false;
    // Then for whether it replaces this theme (ConfirmReplace), asked once a building; and the theme, once agreed to.
    std::wstring pendingReplace_, buildReplaces_;
    bool buildReplaceAsked_ = false;
    // What the page was asked about the one that waits, or about pendingPlugins_: sent again to a page that says it is
    // ready, which has nothing open. Empty once it is answered.
    json::Writer asking_;
    std::vector<ComponentCapabilities> buildAsks_;
    bool pendingAlone_ = false;  // brought in alone, as the one file of its import
    std::wstring expectPlugin_;  // the installed plugin whose update was picked; empty for any
    std::vector<staging::Result> importResults_;
    bool importWallpaper_ = false;
    bool askingToClose_ = false;  // CloseCancels's question is up
    bool closing_ = false;  // the page was told the window closes, and its answer is awaited

    // An export, written on `exporter_`. The worker writes only the atomics and, before it says it is
    // done, exportOk_, exportError_ and the fonts copied beside the package. Cancelled (from the busy
    // bar, or by closing the window), it stops before packing if it can, and what it wrote is deleted
    // either way.
    std::thread exporter_;
    std::atomic<bool> exporting_{false};
    std::atomic<bool> exportCancel_{false};
    std::atomic<bool> exportOk_{false};
    std::wstring exportPath_, exportError_;
    exporter::FontsCopied exportFonts_;
    // A theme's preview being made (ExportPreview): the worker writes only the atomics and, before it
    // says it is done, previewMade_.
    static constexpr UINT kPreviewProgress = WM_APP + 30, kPreviewDone = WM_APP + 31;
    std::thread previewer_;
    bool previewing_ = false;
    std::atomic<int> previewPermille_{0};
    std::wstring previewName_, previewFolder_, previewCover_, previewClip_;
    themepreview::Made previewMade_;

    // The diagnostics, written on `diagnoser_`. The worker writes only diagnosticsOk_ and
    // diagnosticsError_ before it says it is done; diagnosticsPath_ is the file last written.
    std::thread diagnoser_;
    std::atomic<bool> diagnosing_{false};
    std::atomic<bool> diagnosticsOk_{false};
    std::wstring diagnosticsPath_, diagnosticsError_;

    // Wallpaper Engine's folders, each mapped to a host name before the page loads (WebView2
    // applies a mapping only to pages loaded after it is made), and the last look in them; the
    // page names wallpapers by that look's ids.
    std::vector<workshop::Folder> workshopFolders_;
    std::thread scanner_;
    bool scanning_ = false;
    workshop::Found workshop_, scanned_;

    // The Steam Workshop. `steam_` is there only in the Steam edition; the helper runs once the
    // page first asks about the Workshop.
    std::unique_ptr<steam::Client> steam_;
    // The components' stores the previews draw with (host_feed.cpp).
    feeddata::Cache feedCache_;
    // An administrator has approved opening the locked Feed page in this window (FeedApprove).
    bool feedApproved_ = false;
    std::map<long long, SteamRequest> steamWaiting_;
    std::wstring steamState_;                     // the last status: ok, not_running...
    bool steamItemsAsked_ = false, steamItemsAgain_ = false;
    bool steamFromHelper_ = false;                // steamItems_ is the helper's word, not a look in folders
    std::vector<steam_workshop::Item> steamItems_;
    std::vector<SteamShown> steamShown_;          // what the page was last told, which it names items from
    std::map<std::wstring, std::pair<double, double>> steamDownloads_;  // item -> bytes done, total
    std::set<std::wstring> steamDownloadAsked_;   // items this window asked Steam to download
    std::map<std::wstring, std::wstring> steamProblems_;  // item -> why it could not be installed

    // The theme or component in the publish dialog, or being published, by its id; empty for none, and
    // while an item's details are changed. `publishDir_`, empty when neither, holds its preview pictures
    // and then the item's folder.
    std::wstring publishId_, publishName_, publishDir_;
    steam_workshop::Kind publishKind_ = steam_workshop::Kind::Theme;  // the item's, whichever it is
    // Of a project: its folder, the project as it was when the dialog opened, until it is packed, and its theme
    // without the person's pictures and with them, as coverer_ packed it to draw it.
    std::wstring publishProject_;
    std::unique_ptr<projectbuild::Snapshot> publishTaken_;
    projectbuild::Packed packed_[2];
    std::vector<json::Value> ownItems_;           // the account's items, as Steam last described them
    std::vector<json::Value> ownComing_;          // those of the list being asked for, page by page
    int ownSeq_ = 0, ownPage_ = 1;                // the last list asked for, and its page
    std::thread coverer_;
    std::atomic<bool> coverCancel_{false};
    Cover covers_[2] = {Cover::None, Cover::None};  // without the person's pictures, and with them
    int coverSeq_ = 0;
    std::wstring ownPreview_;                     // the author's own picture, in publishDir_, or empty
    int ownPreviewRev_ = 0;
    // The file it was made from and the publishId_ it is for, empty for an item's details: an upload that
    // failed takes it again.
    std::pair<std::wstring, std::wstring> ownPreviewFrom_;
    std::wstring coverError_;                     // written by coverer_ before it says it is done
    std::thread publisher_;
    bool publishing_ = false;                     // from packing until Steam's answer; exporting_ too
    bool uploading_ = false;                      // Steam has the item's folder
    workshop_publish::Form publishForm_;
    workshop_publish::Made publishMade_;          // written by publisher_ before it says it is done
    std::wstring publishItem_;                    // the item it is published as, once known
    std::wstring publishedLast_;                  // the item last published, for the toast's button
};

}  // namespace app
