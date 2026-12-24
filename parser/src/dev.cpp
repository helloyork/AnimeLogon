// The development session: a format 2 component developed without a lock screen (parser dev, which
// alc dev starts), or a picture of it (parser shot).
//
// The window draws the component in the folder as the lock screen draws it: the overlay's own
// component layer and renderer (overlay/src/componentlayer.cpp, render/), on a display of the given
// size -- the primary display's by default -- scaled into the window, over a dark, light or picture
// backdrop. It takes the mouse and the keyboard as the lock screen does: buttons hover, press, hold
// and turn pages; sliders drag; the one key a component may take each time the screen comes up goes
// to it, and anything else that would wake the screen says so in the log.
//
// Its backend and frontend scripts run as AnimeLogon runs them (devhost.h): backend.exe, frontend.exe
// and fetcher.exe in their sandboxes, from beside this program, with the same addresses; its
// <fetch>es run in the backend as on a lock screen, and the pictures
// the backend makes are kept in the tool's folder and drawn from there. The panel beside the picture shows and edits its store, fills in its Feed
// modules, calls the actions of its namespace, lists every call and request with its outcome and how long it
// took, prints what the scripts print, and switches between the sign-in screen at startup and a lock
// screen, a backend that is down, no network, an empty store. Saving any file in the folder loads the
// component again and checks it, as an import would. The control pipe (devpipe.h) does what the panel
// does for alc, in another terminal: fill in the Feed, call actions, listen to events, and more.
//
// It runs a component's scripts on the author's own desktop, only while the author runs it, in the
// lock screen's own sandboxes; everything it keeps -- the store, what the frontend keeps, crash
// counts, secrets entered for development -- is in the folder it is given (alc gives
// <project>\.alc\dev), never in AnimeLogon's data. Every line of the log is also printed here.
#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <fcntl.h>
#include <io.h>
#include <windowsx.h>
#include <wrl.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "WebView2.h"
#include "animelogon/alcprotocol.h"
#include "animelogon/beside.h"
#include "animelogon/clock.h"
#include "animelogon/componentdata.h"
#include "animelogon/lottiebake.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/skinpreview.h"
#include "animelogon/spectrum.h"
#include "animelogon/text.h"
#include "animelogon/version.h"
#include "checker.h"
#include "componentlayer.h"
#include "dev.h"
#include "devhost.h"
#include "devpipe.h"
#include "json.h"
#include "kWebView2LoaderDigest.h"
#include "output.h"
#include "storejson.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using namespace animelogon;
namespace protocol = animelogon::alcprotocol;

namespace {

constexpr UINT_PTR kTickTimer = 1;
constexpr UINT kPanelMessage = WM_APP + 1;
constexpr UINT kCheckedMessage = WM_APP + 2;
constexpr UINT kPipeMessage = WM_APP + 3;
constexpr int kPanelWidth = 520;  // device-independent pixels
constexpr int kPanelResource = 101;

double Seconds() {
    static LARGE_INTEGER frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)frequency.QuadPart;
}

// --json: every line printed is a JSON object, for alc to lay out; otherwise words for a person.
bool g_json = false;

void Print(const std::wstring &line) { std::fwprintf(stdout, L"%s\n", line.c_str()), std::fflush(stdout); }

void Emit(const json::Writer &w) { Print(w.text()); }

// What the session itself says.
void Say(const std::wstring &line) {
    if (!g_json) return Print(line);
    json::Writer w;
    w.BeginObject().Member(L"type", L"say").Member(L"text", line).EndObject();
    Emit(w);
}

using Args = devtool::DevArgs;

// --- the picture ---------------------------------------------------------------------------------

// The component on a display of the chosen size, drawn as the overlay draws components into a
// window's back buffer, the swap chain stretched to the window. Without a window (parser shot) it is
// drawn into a texture of that size instead: a swap chain needs the desktop's compositor, which a
// session without a desktop (SSH, a service, a CI runner) does not have.
class Canvas {
public:
    enum class Backdrop { Dark, Light, Picture };

    bool Init(HWND hwnd, UINT width, UINT height, std::wstring *why) {
        width_ = width;
        height_ = height;
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels),
                                       D3D11_SDK_VERSION, &device_, nullptr, &context_);
        if (FAILED(hr))
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels),
                                   D3D11_SDK_VERSION, &device_, nullptr, &context_);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (SUCCEEDED(hr)) hr = device_.As(&dxgi);
        if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
        if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr) && !hwnd) {
            D3D11_TEXTURE2D_DESC d{};
            d.Width = width;
            d.Height = height;
            d.MipLevels = 1;
            d.ArraySize = 1;
            d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            hr = device_->CreateTexture2D(&d, nullptr, &offscreen_);
        } else if (SUCCEEDED(hr)) {
            DXGI_SWAP_CHAIN_DESC1 d{};
            d.Width = width;
            d.Height = height;
            d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            d.BufferCount = 2;
            d.Scaling = DXGI_SCALING_STRETCH;
            d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            hr = factory->CreateSwapChainForHwnd(device_.Get(), hwnd, &d, nullptr, nullptr, &chain_);
        }
        if (SUCCEEDED(hr) && hwnd) factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        const D2D1_FACTORY_OPTIONS options{};
        if (SUCCEEDED(hr))
            hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options, reinterpret_cast<void **>(factory_.GetAddressOf()));
        if (SUCCEEDED(hr)) hr = factory_->CreateDevice(dxgi.Get(), &d2d_);
        if (SUCCEEDED(hr)) hr = d2d_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_);
        if (hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE && hwnd) {
            *why = L"this session has no desktop to show the window on (as over SSH or in a service); a shot needs none";
            return false;
        }
        if (FAILED(hr)) {
            *why = Format(L"Direct3D or Direct2D could not be started (0x%08X)", (unsigned)hr);
            return false;
        }
        style_ = ClockStyle{};
        wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"en-US";
        GetUserDefaultLocaleName(locale, ARRAYSIZE(locale));
        format_ = StandardFormat(locale);
        return true;
    }

    void SetWallpaper(const Picture &picture) {
        wallpaper_.Reset();
        if (!dc_ || !picture.width) return;
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                                                      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        dc_->CreateBitmap(D2D1::SizeU(picture.width, picture.height), picture.bgra.data(), picture.width * 4, &props, &wallpaper_);
    }
    bool hasWallpaper() const { return wallpaper_ != nullptr; }

    // The layer set up again for the placement the host has now, as the overlay sets up a screen.
    void Rebuild(devtool::DevHost &host) {
        layer.Release();
        router.Cancel();
        ready_ = false;
        seen_ = Seen{};
        seen_.instance = host.instanceVersion();
        if (!host.instance() || !layer.Init(device_.Get())) return;
        layer.SetSession(host.situation().locked, host.user());
        layer.SetData(host.data());
        // The pictures its store names, from the tool's own folder rather than the service's.
        layer.SetPictureLoader([dir = host.picturesDir()](const std::wstring &, uint64_t id, data::Picture *out, std::wstring *why) {
            return componentdata::LoadPictureFrom(dir, id, out, why);
        });
        // The pictures its <picture> settings name, from the image files given for them, never the library.
        layer.SetChosenLoader([host = &host](const std::wstring &id, data::Picture *out, std::wstring *why) {
            return host->ChosenPicture(id, out, why);
        });
        layer.SetStore(host.id(), host.store());
        layer.SetSecrets(host.id(), host.FilledSecrets());
        layer.SetReady(host.id(), host.ready());
        size_t index = 0;
        ready_ = layer.Add(host.instance(), style_, format_, &index, host.id());
        if (!ready_) return;
        layer.SetScript(0, host.variables());
        layer.SetPending(0, host.pending());
        seen_ = {host.instanceVersion(), host.storeVersion(), host.pendingVersion(), host.variablesVersion(), host.dataVersion(), host.ready()};
    }

    // What changed in the host since, given to the layer; true when anything did.
    bool Sync(devtool::DevHost &host) {
        if (host.instanceVersion() != seen_.instance) {
            Rebuild(host);
            return true;
        }
        if (!ready_) return false;
        bool changed = false;
        if (host.storeVersion() != seen_.store) {
            layer.SetStore(host.id(), host.store());
            layer.SetSecrets(host.id(), host.FilledSecrets());
            seen_.store = host.storeVersion();
            changed = true;
        }
        if (host.ready() != seen_.ready) layer.SetReady(host.id(), host.ready()), seen_.ready = host.ready(), changed = true;
        if (host.pendingVersion() != seen_.pending) layer.SetPending(0, host.pending()), seen_.pending = host.pendingVersion(), changed = true;
        if (host.variablesVersion() != seen_.variables) layer.SetScript(0, host.variables()), seen_.variables = host.variablesVersion(), changed = true;
        if (host.dataVersion() != seen_.data) layer.SetData(host.data()), seen_.data = host.dataVersion(), changed = true;
        for (const std::wstring &turn : host.TakeTurns()) changed = layer.Turn(0, turn) || changed;
        if (changed) layer.SetPointer(router);
        return changed;
    }

    // Whether the picture moves on its own and must be drawn again.
    bool Moving(devtool::DevHost &host) const {
        return ready_ && (layer.MotionRate() != animelogon::kFpsStill || layer.Entering() || router.Holding() ||
                          host.Now() - host.coveredAt() < 3.0);
    }

    // Draws a frame; with `shot`, also reads it back, as shown, before it goes to the window.
    bool Draw(devtool::DevHost &host, Picture *shot = nullptr) {
        ComPtr<IDXGISurface> surface;
        if (offscreen_) {
            if (FAILED(offscreen_.As(&surface))) return false;
        } else if (!chain_ || FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) {
            return false;
        }
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                                      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        ComPtr<ID2D1Bitmap1> target;
        if (FAILED(dc_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &target))) return false;
        dc_->SetTarget(target.Get());
        dc_->BeginDraw();
        dc_->Clear(backdrop == Backdrop::Light ? D2D1::ColorF(0.86f, 0.87f, 0.88f) : D2D1::ColorF(0.11f, 0.115f, 0.13f));
        if (backdrop == Backdrop::Picture && wallpaper_) {
            // Filling the display, as a wallpaper's fill does.
            const D2D1_SIZE_F size = wallpaper_->GetSize();
            const float scale = std::max(width_ / size.width, height_ / size.height);
            const float w = size.width * scale, h = size.height * scale;
            dc_->DrawBitmap(wallpaper_.Get(), D2D1::RectF((width_ - w) / 2, (height_ - h) / 2, (width_ + w) / 2, (height_ + h) / 2), 1.0f,
                            D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        }
        dc_->EndDraw();
        dc_->SetTarget(nullptr);
        target.Reset();
        if (ready_) {
            layer.SetEntrance((float)(host.Now() - host.coveredAt()));
            if (layer.Listens()) layer.SetAudio(spectrum::Sample());
            layer.Tick();
            layer.Draw(surface.Get(), width_, height_, 0, {0});
        }
        surface.Reset();
        if (shot) ReadBack(shot);
        return offscreen_ || SUCCEEDED(chain_->Present(1, 0));
    }

    // The back buffer as drawn, opaque.
    bool ReadBack(Picture *out) {
        ComPtr<ID3D11Texture2D> back = offscreen_, staging;
        if (!back && FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
        D3D11_TEXTURE2D_DESC d{};
        back->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.MiscFlags = 0;
        if (FAILED(device_->CreateTexture2D(&d, nullptr, &staging))) return false;
        context_->CopyResource(staging.Get(), back.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
        out->width = d.Width;
        out->height = d.Height;
        out->bgra.resize((size_t)d.Width * d.Height * 4);
        for (UINT y = 0; y < d.Height; ++y) {
            uint8_t *row = out->bgra.data() + (size_t)y * d.Width * 4;
            memcpy(row, static_cast<const uint8_t *>(map.pData) + (size_t)y * map.RowPitch, (size_t)d.Width * 4);
            for (UINT x = 0; x < d.Width; ++x) row[x * 4 + 3] = 255;
        }
        context_->Unmap(staging.Get(), 0);
        return true;
    }

    std::optional<press::Hit> HitAt(POINT at) const {
        return ready_ ? layer.HitTest(0, (float)at.x, (float)at.y, {0}) : std::nullopt;
    }
    // The pointer is at `at` (none: it left the picture): what it is over and where, as the lock
    // screen tells the component (press::Router::Hover, ComponentLayer::SetPointerAt).
    void PointTo(const POINT *at) {
        if (!ready_) return;
        if (at) last_ = *at;
        router.Hover(at ? layer.HoversAt(0, (float)at->x, (float)at->y, {0}) : std::vector<press::Hit>{}, last_);
        if (at) layer.SetPointerAt(0, (float)at->x, (float)at->y, {0}, router.HoldingInstance());
        else layer.SetPointerAt(std::nullopt, 0.0f, 0.0f, {}, std::nullopt);
    }
    UINT width() const { return width_; }
    UINT height() const { return height_; }

    POINT last_{};
    ComponentLayer layer;
    press::Router router;
    Backdrop backdrop = Backdrop::Dark;

private:
    struct Seen {
        unsigned instance = ~0u, store = ~0u, pending = ~0u, variables = ~0u, data = ~0u;
        bool ready = false;
    };
    UINT width_ = 0, height_ = 0;
    bool ready_ = false;
    Seen seen_;
    ClockStyle style_;
    RegionalFormat format_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGISwapChain1> chain_;
    ComPtr<ID3D11Texture2D> offscreen_;  // in place of the swap chain, without a window
    ComPtr<ID2D1Factory1> factory_;
    ComPtr<ID2D1Device> d2d_;
    ComPtr<ID2D1DeviceContext> dc_;
    ComPtr<ID2D1Bitmap1> wallpaper_;
};

// --- the window ----------------------------------------------------------------------------------

const wchar_t *KindName(alc::ModuleKind k) {
    switch (k) {
        case alc::ModuleKind::List: return L"list";
        case alc::ModuleKind::Text: return L"text";
        case alc::ModuleKind::Number: return L"number";
        case alc::ModuleKind::Toggle: return L"toggle";
        case alc::ModuleKind::Choice: return L"choice";
        case alc::ModuleKind::Date: return L"date";
        case alc::ModuleKind::Time: return L"time";
        case alc::ModuleKind::Place: return L"place";
        case alc::ModuleKind::Status: return L"status";
        case alc::ModuleKind::Note: return L"note";
        case alc::ModuleKind::Secret: return L"secret";
        case alc::ModuleKind::Host: return L"host";
    }
    return L"text";
}

const wchar_t *KindName(alc::SettingKind k) {
    switch (k) {
        case alc::SettingKind::Number: return L"number";
        case alc::SettingKind::Toggle: return L"toggle";
        case alc::SettingKind::Choice: return L"choice";
        case alc::SettingKind::Color: return L"color";
        case alc::SettingKind::Text: return L"text";
        case alc::SettingKind::Font: return L"font";
        case alc::SettingKind::Place: return L"place";
        case alc::SettingKind::Picture: return L"picture";
        default: break;
    }
    return L"text";
}

// The author's files in a folder changing: anything in it but what begins with a dot (.alc\, where
// the session keeps its store, .git\, .vscode\).
class Watcher {
public:
    ~Watcher() {
        if (dir_ != INVALID_HANDLE_VALUE) {
            CancelIoEx(dir_, &ov_);
            DWORD n = 0;
            GetOverlappedResult(dir_, &ov_, &n, TRUE);
            CloseHandle(dir_);
        }
        if (ov_.hEvent) CloseHandle(ov_.hEvent);
    }
    void Start(const std::wstring &folder) {
        dir_ = CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        ov_.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (dir_ != INVALID_HANDLE_VALUE) Arm();
    }
    // Whether any of the author's files changed since this was last asked.
    bool Changed() {
        if (dir_ == INVALID_HANDLE_VALUE || WaitForSingleObject(ov_.hEvent, 0) != WAIT_OBJECT_0) return false;
        DWORD got = 0;
        bool any = !GetOverlappedResult(dir_, &ov_, &got, FALSE) || got == 0;  // failed or overflowed: look again
        for (DWORD at = 0; !any && at < got;) {
            const auto *n = reinterpret_cast<const FILE_NOTIFY_INFORMATION *>(buffer_ + at);
            const std::wstring name(n->FileName, n->FileNameLength / sizeof(wchar_t));
            any = !Hidden(name);
            if (!n->NextEntryOffset) break;
            at += n->NextEntryOffset;
        }
        Arm();
        return any;
    }

private:
    static bool Hidden(const std::wstring &relative) {
        for (size_t at = 0; at < relative.size();) {
            if (relative[at] == L'.') return true;
            const size_t slash = relative.find(L'\\', at);
            if (slash == std::wstring::npos) break;
            at = slash + 1;
        }
        return false;
    }
    void Arm() {
        ResetEvent(ov_.hEvent);
        ReadDirectoryChangesW(dir_, buffer_, sizeof(buffer_), TRUE,
                              FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
                              nullptr, &ov_, nullptr);
    }
    HANDLE dir_ = INVALID_HANDLE_VALUE;
    OVERLAPPED ov_{};
    alignas(DWORD) BYTE buffer_[32 * 1024];
};

class App {
public:
    int Run(const Args &args);

private:
    static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK CanvasProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT Main(UINT msg, WPARAM wp, LPARAM lp);
    LRESULT OnCanvas(UINT msg, WPARAM wp, LPARAM lp);
    void Layout();
    void StartPanel();
    void Tick();
    void Reload();
    void Act(const press::Outcome &o);
    POINT ToDisplay(LPARAM lp) const;
    void OnPanel(const json::Value &m);
    void Send(const json::Writer &w);
    void Result(const std::wstring &op, const std::wstring &id, bool ok, const std::wstring &why);
    void SendComponent();
    void SendUpdates(bool all);
    void RunCheck();
    void Checked();
    bool SaveShot(const std::wstring &out, std::wstring *why);
    bool ShotReady(std::vector<std::wstring> *unanswered);
    void ComeForward();

    // --- the control pipe ---
    // What a client of the pipe asked for: a notification topic, or events (listen).
    struct Listener {
        std::set<std::wstring> topics;  // log, state, records, check
        bool events = false;
        std::wstring event;  // empty: every event
        uint64_t log = 0, calls = 0, requests = 0;
        std::wstring state;
    };
    // A call of an action a client waits on: answered once its record ends.
    struct WaitingCall {
        uint64_t client = 0, record = 0;
        std::wstring id;  // the request's id, as JSON
        double since = 0;
    };
    void OnPipe(uint64_t client, const std::string &body);
    void Reply(uint64_t client, const std::wstring &id, const json::Writer *result);
    void Refuse(uint64_t client, const std::wstring &id, int code, const std::wstring &message);
    void Notify(uint64_t client, const std::wstring &method, const json::Writer &params);
    void NotifyPipes();
    std::wstring StateJson() const;

    Args args_;
    devtool::PipeServer server_;
    std::mutex pipeLock_;
    std::deque<std::pair<uint64_t, std::string>> pipeInbox_;  // from the pipe's threads
    std::set<uint64_t> pipeGone_;
    std::map<uint64_t, Listener> listeners_;
    std::vector<WaitingCall> waitingCalls_;
    checker::Result checked_;
    bool shotOk_ = true;
    HWND hwnd_ = nullptr, canvas_ = nullptr;
    std::unique_ptr<devtool::DevHost> host_;
    Canvas picture_;
    bool dirty_ = true;
    ComPtr<ICoreWebView2Environment> env_;
    ComPtr<ICoreWebView2Controller> controller_;
    ComPtr<ICoreWebView2> view_;
    std::deque<json::Value> inbox_;
    bool pageReady_ = false;
    // What the panel was last sent.
    uint64_t sentRevision_ = ~0ull, sentLog_ = 0, sentCalls_ = 0, sentRequests_ = 0;
    unsigned sentStore_ = ~0u;
    std::wstring sentComponent_, sentState_;
    Watcher watch_;
    double reloadAt_ = 0;
    // The parser, run on a thread of its own after each load.
    std::thread checker_;
    std::atomic<bool> checking_{false};
    bool checkAgain_ = false;
    std::mutex checkLock_;
    std::wstring checkText_;
    DWORD checkCode_ = 0;
    bool closing_ = false;
    double startedAt_ = 0;
};

App *g_app = nullptr;
std::atomic<HWND> g_window{nullptr};

BOOL WINAPI OnConsoleBreak(DWORD) {
    // Ctrl+C in the console: closed as the window's close button closes it, the scripts ending first.
    if (HWND w = g_window.load()) PostMessageW(w, WM_CLOSE, 0, 0);
    return TRUE;
}

// Asks the session that has the folder's pipe to come to the front.
bool ForwardTo(const std::wstring &pipe) {
    devtool::PipeClient client;
    if (!client.Connect(pipe, 2000)) return false;
    // The session may take the foreground only when this process, which the person just started, lets it.
    ULONG server = 0;
    if (GetNamedPipeServerProcessId(client.handle(), &server)) AllowSetForegroundWindow(server);
    std::string answer;
    return client.Send(R"({"jsonrpc":"2.0","id":1,"method":"focus"})") && client.Receive(&answer, 5000);
}

int App::Run(const Args &args) {
    args_ = args;
    g_app = this;
    if (!args_.width || !args_.height) {
        args_.width = (UINT)GetSystemMetrics(SM_CXSCREEN);
        args_.height = (UINT)GetSystemMetrics(SM_CYSCREEN);
    }
    // One session for a folder: the pipe's name is the folder's. Taken, the session that has it comes
    // forward instead. A picture (parser shot) takes no pipe.
    if (args_.shot.empty()) {
        const std::wstring pipe = devtool::PipeName(args_.folder);
        bool taken = false;
        std::wstring why;
        const bool started = server_.Start(
            pipe,
            [this](uint64_t client, const std::string &body) {
                {
                    std::lock_guard<std::mutex> hold(pipeLock_);
                    pipeInbox_.emplace_back(client, body);
                }
                if (HWND w = g_window.load()) PostMessageW(w, kPipeMessage, 0, 0);
            },
            [this](uint64_t client) {
                {
                    std::lock_guard<std::mutex> hold(pipeLock_);
                    pipeGone_.insert(client);
                }
                if (HWND w = g_window.load()) PostMessageW(w, kPipeMessage, 0, 0);
            },
            &taken, &why);
        if (!started && taken) {
            const bool forwarded = ForwardTo(pipe);
            Say(forwarded ? L"dev: a session is already open for " + args_.folder + L"; it is in front now"
                          : L"dev: a session is already open for " + args_.folder);
            return protocol::kExitOk;
        }
        if (!started) Say(L"dev: " + why + L"; alc cannot reach this session");
    }
    devtool::DevHost::Options o;
    o.folder = args_.folder;
    o.scratch = args_.scratch;
    o.user = args_.user;
    o.values = args_.values;
    o.situation.locked = !args_.startup;
    // Lottie images drawn here, for the author, as skin_preview draws them; the import draws them in
    // the sandboxed renderer. The checks draw them too, on a thread of their own.
    o.lottie = [](const std::vector<uint8_t> &json, int side, Animation *into, std::wstring *why) {
        std::lock_guard<std::mutex> hold(checker::LottieLock());
        scene::LottieFrames f;
        if (!scene::DrawLottie(json, side, &f, why)) return false;
        into->frames = std::move(f.frames);
        into->delays = std::move(f.delays);
        into->segments = std::move(f.segments);
        return true;
    };
    o.echo = [](const devtool::LogLine &line) {
        if (!g_json) return Print(Format(L"%8.2f  %-8s %s", line.at, line.source.c_str(), line.text.c_str()));
        json::Writer w;
        w.BeginObject().Member(L"type", L"log").Member(L"seq", (double)line.seq).Member(L"at", line.at).Member(L"source", line.source);
        w.Member(L"text", line.text).Member(L"notable", line.notable).EndObject();
        Emit(w);
    };
    // An event its backend sends, to every client listening for it.
    // `text` is what animelogon.exe listen prints: the text the backend sent, or its JSON when it sent
    // something else.
    o.emitted = [this](const std::wstring &event, const std::wstring &value) {
        json::Value parsed;
        const std::wstring text = json::Parse(value, &parsed) && parsed.IsString() ? parsed.Str() : value;
        for (auto &[client, l] : listeners_) {
            if (!l.events || (!l.event.empty() && l.event != event)) continue;
            json::Writer w;
            w.BeginObject().Member(L"namespace", host_ && host_->component() ? host_->component()->space.name : L"").Member(L"event", event);
            w.Member(L"json", value).Member(L"text", text).EndObject();
            Notify(client, L"event", w);
        }
    };
    host_ = std::make_unique<devtool::DevHost>(std::move(o));
    Say(L"dev: " + args_.folder);

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = MainProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(17, 18, 20));
    wc.lpszClassName = L"AnimeLogonDev";
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(ANIMELOGON_ICON_ID));
    RegisterClassExW(&wc);
    WNDCLASSEXW cc{sizeof(cc)};
    cc.lpfnWndProc = CanvasProc;
    cc.hInstance = instance;
    cc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cc.lpszClassName = L"AnimeLogonDevCanvas";
    RegisterClassExW(&cc);

    const UINT dpi = GetDpiForSystem();
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"alc dev", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                            MulDiv(1480, dpi, 96), MulDiv(880, dpi, 96), nullptr, nullptr, instance, nullptr);
    canvas_ = CreateWindowExW(0, cc.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, 16, 9, hwnd_, nullptr, instance, nullptr);
    std::wstring why;
    // A picture is drawn without the window's swap chain, so that it can be taken where there is no
    // desktop to show a window on.
    if (!hwnd_ || !canvas_ || !picture_.Init(args_.shot.empty() ? canvas_ : nullptr, args_.width, args_.height, &why)) {
        Say(L"dev: " + (why.empty() ? std::wstring(L"the window could not be made") : why));
        return protocol::kExitRefused;
    }
    if (!args_.wallpaper.empty()) {
        Picture wallpaper;
        if (LoadPicture(args_.wallpaper, 3840, &wallpaper)) {
            picture_.SetWallpaper(wallpaper);
            picture_.backdrop = Canvas::Backdrop::Picture;
        } else {
            Say(L"dev: " + args_.wallpaper + L" cannot be read as a picture");
        }
    }
    g_window = hwnd_;
    if (!host_->Load(&why)) Say(L"dev: waiting for component.alc to be fixed: " + why);
    // A store to start with (parser shot --store): a JSON object, as the store holds it.
    if (!args_.store.empty()) {
        std::ifstream in(std::filesystem::path(args_.store), std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        json::Value j;
        expr::Value v;
        if (!in.is_open() || !json::Parse(FromUtf8(bytes), &j) || !app::StoreValueOf(j, &v) || !host_->SetBlock(componentdata::Block::Store, v, &why))
            Say(L"dev: the store in " + args_.store + L" was not taken" + (why.empty() ? L"" : L": " + why));
    }
    // Any of the author's files saved: the component is loaded again (Tick). What the session and
    // the author's other tools keep (.alc\, .git\) is not theirs to watch.
    watch_.Start(args_.folder);
    SetConsoleCtrlHandler(OnConsoleBreak, TRUE);
    Layout();
    startedAt_ = Seconds();
    // parser shot: run for a while, unseen, then write the picture and end; nothing to take input.
    if (args_.shot.empty()) {
        ShowWindow(hwnd_, SW_SHOW);
        StartPanel();
    }
    RunCheck();
    SetTimer(hwnd_, kTickTimer, 15, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_window = nullptr;
    server_.Stop();
    if (checker_.joinable()) checker_.join();
    host_.reset();
    g_app = nullptr;
    return shotOk_ ? protocol::kExitOk : protocol::kExitRefused;
}

LRESULT CALLBACK App::MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_app && g_app->hwnd_ == hwnd) return g_app->Main(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK App::CanvasProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_app && g_app->canvas_ == hwnd) return g_app->OnCanvas(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT App::Main(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE:
            Layout();
            return 0;
        case WM_DPICHANGED: {
            const RECT *r = reinterpret_cast<const RECT *>(lp);
            SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_TIMER:
            if (wp == kTickTimer) Tick();
            return 0;
        case kPanelMessage:
            while (!inbox_.empty()) {
                const json::Value m = std::move(inbox_.front());
                inbox_.pop_front();
                OnPanel(m);
            }
            return 0;
        case kCheckedMessage:
            Checked();
            return 0;
        case kPipeMessage: {
            std::deque<std::pair<uint64_t, std::string>> inbox;
            std::set<uint64_t> gone;
            {
                std::lock_guard<std::mutex> hold(pipeLock_);
                inbox.swap(pipeInbox_);
                gone.swap(pipeGone_);
            }
            for (const auto &[client, body] : inbox) OnPipe(client, body);
            for (uint64_t client : gone) {
                listeners_.erase(client);
                waitingCalls_.erase(std::remove_if(waitingCalls_.begin(), waitingCalls_.end(), [&](const WaitingCall &w) { return w.client == client; }),
                                    waitingCalls_.end());
            }
            return 0;
        }
        case WM_CLOSE:
            if (closing_) return 0;
            closing_ = true;
            KillTimer(hwnd_, kTickTimer);
            Say(L"dev: ending the scripts");
            host_->Stop();
            if (controller_) controller_->Close();
            DestroyWindow(hwnd_);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

void App::Layout() {
    if (!hwnd_ || !canvas_) return;
    RECT client{};
    GetClientRect(hwnd_, &client);
    const int cw = client.right, ch = client.bottom;
    const int panel = std::min(MulDiv(kPanelWidth, (int)GetDpiForWindow(hwnd_), 96), std::max(0, cw - 240));
    const int areaW = std::max(1, cw - panel), areaH = std::max(1, ch);
    // The display's shape, as large as fits, in the middle of what the panel leaves.
    const double scale = std::min((double)areaW / picture_.width(), (double)areaH / picture_.height());
    const int w = std::max(1, (int)(picture_.width() * scale)), h = std::max(1, (int)(picture_.height() * scale));
    MoveWindow(canvas_, (areaW - w) / 2, (areaH - h) / 2, w, h, TRUE);
    if (controller_) controller_->put_Bounds(RECT{cw - panel, 0, cw, ch});
    dirty_ = true;
}

void App::StartPanel() {
    if (std::wstring why; !beside::Load(L"WebView2Loader.dll", kWebView2LoaderDigest, &why)) {
        Say(L"dev: no panel -- " + why);
        return;
    }
    // The panel's browser profile: large and the same for every project, so kept once for the person
    // rather than in each project's .alc folder.
    const std::wstring profile = devtool::DevDir() + L"\\WebView2";
    paths::CreateDirectories(profile);
    CreateCoreWebView2EnvironmentWithOptions(
        nullptr, profile.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([this](HRESULT result, ICoreWebView2Environment *env) -> HRESULT {
            if (FAILED(result) || !env) {
                Say(Format(L"dev: WebView2 could not start (0x%08X) -- no panel; is the WebView2 runtime installed?", (unsigned)result));
                return S_OK;
            }
            env_ = env;
            return env_->CreateCoreWebView2Controller(
                hwnd_, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([this](HRESULT result, ICoreWebView2Controller *c) -> HRESULT {
                           if (FAILED(result) || !c) return S_OK;
                           controller_ = c;
                           controller_->get_CoreWebView2(&view_);
                           ComPtr<ICoreWebView2Settings> settings;
                           if (SUCCEEDED(view_->get_Settings(&settings))) {
                               settings->put_AreDefaultContextMenusEnabled(FALSE);
                               settings->put_IsStatusBarEnabled(FALSE);
                               settings->put_IsZoomControlEnabled(FALSE);
                           }
                           EventRegistrationToken token{};
                           view_->add_WebMessageReceived(
                               Callback<ICoreWebView2WebMessageReceivedEventHandler>([this](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *e) {
                                   LPWSTR text = nullptr;
                                   json::Value m;
                                   // Handled from the window's own loop, not inside WebView2's event.
                                   if (SUCCEEDED(e->get_WebMessageAsJson(&text)) && text && json::Parse(text, &m)) {
                                       inbox_.push_back(std::move(m));
                                       PostMessageW(hwnd_, kPanelMessage, 0, 0);
                                   }
                                   CoTaskMemFree(text);
                                   return S_OK;
                               }).Get(),
                               &token);
                           // The panel is the page given below and nothing else.
                           view_->add_NavigationStarting(
                               Callback<ICoreWebView2NavigationStartingEventHandler>([](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *e) {
                                   LPWSTR uri = nullptr;
                                   if (SUCCEEDED(e->get_Uri(&uri)) && uri && wcsncmp(uri, L"data:", 5) != 0 && wcsncmp(uri, L"about:", 6) != 0)
                                       e->put_Cancel(TRUE);
                                   CoTaskMemFree(uri);
                                   return S_OK;
                               }).Get(),
                               &token);
                           view_->add_NewWindowRequested(
                               Callback<ICoreWebView2NewWindowRequestedEventHandler>([](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *e) {
                                   e->put_Handled(TRUE);
                                   return S_OK;
                               }).Get(),
                               &token);
                           Layout();
                           HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(kPanelResource), RT_RCDATA);
                           HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
                           const char *bytes = loaded ? static_cast<const char *>(LockResource(loaded)) : nullptr;
                           const std::wstring page = bytes ? FromUtf8(std::string_view(bytes, SizeofResource(nullptr, found))) : L"";
                           view_->NavigateToString(page.c_str());
                           return S_OK;
                       }).Get());
        }).Get());
}

void App::Send(const json::Writer &w) {
    if (view_ && pageReady_) view_->PostWebMessageAsJson(w.text().c_str());
}

void App::Result(const std::wstring &op, const std::wstring &id, bool ok, const std::wstring &why) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"result").Member(L"op", op).Member(L"id", id).Member(L"ok", ok).Member(L"why", why).EndObject();
    Send(w);
}

POINT App::ToDisplay(LPARAM lp) const {
    RECT r{};
    GetClientRect(canvas_, &r);
    const LONG x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
    return POINT{r.right ? (LONG)((double)x * picture_.width() / r.right) : x, r.bottom ? (LONG)((double)y * picture_.height() / r.bottom) : y};
}

void App::Act(const press::Outcome &o) {
    // The pointer events the press made come first (an element's on:pointerdown, -up, -enter,
    // -leave), as on the lock screen.
    for (const press::Outcome &e : picture_.router.TakeEvents()) {
        if (e.wake) continue;
        const std::wstring turn = host_->Press(e);
        if (!turn.empty()) picture_.layer.Turn(0, turn);
        dirty_ = true;
    }
    if (o == press::Outcome{}) {
        picture_.layer.SetPointer(picture_.router);
        return;
    }
    if (o.wake) picture_.router.Cancel();
    const std::wstring turn = host_->Press(o);
    if (!turn.empty()) picture_.layer.Turn(0, turn);
    picture_.layer.SetPointer(picture_.router);
    dirty_ = true;
}

LRESULT App::OnCanvas(UINT msg, WPARAM wp, LPARAM lp) {
    const RECT display{0, 0, (LONG)picture_.width(), (LONG)picture_.height()};
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            ValidateRect(canvas_, nullptr);
            dirty_ = true;
            return 0;
        case WM_GETDLGCODE: return DLGC_WANTALLKEYS;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, canvas_, 0};
            TrackMouseEvent(&t);
            const POINT at = ToDisplay(lp);
            picture_.PointTo(&at);
            Act(picture_.router.Move(press::Device::Mouse, at, picture_.HitAt(at)));
            picture_.layer.SetPointer(picture_.router);
            dirty_ = true;
            return 0;
        }
        case WM_MOUSELEAVE:
            picture_.PointTo(nullptr);
            Act(picture_.router.Move(press::Device::Mouse, POINT{-1, -1}, std::nullopt));
            picture_.layer.SetPointer(picture_.router);
            dirty_ = true;
            return 0;
        case WM_LBUTTONDOWN: {
            SetFocus(canvas_);
            SetCapture(canvas_);
            const POINT at = ToDisplay(lp);
            Act(picture_.router.Down(press::Device::Mouse, at, picture_.HitAt(at), display, Seconds()));
            picture_.layer.SetPointer(picture_.router);
            dirty_ = true;
            return 0;
        }
        case WM_LBUTTONUP: {
            ReleaseCapture();
            const POINT at = ToDisplay(lp);
            Act(picture_.router.Up(press::Device::Mouse, at, picture_.HitAt(at)));
            picture_.PointTo(&at);
            picture_.layer.SetPointer(picture_.router);
            dirty_ = true;
            return 0;
        }
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
            // A press of another kind: the lock screen wakes.
            SetFocus(canvas_);
            picture_.router.Cancel();
            Act(press::Outcome{true, {}, 0});
            return 0;
        case WM_MOUSEWHEEL: {
            POINT screen{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(canvas_, &screen);
            const POINT at = ToDisplay(MAKELPARAM(screen.x, screen.y));
            Act(picture_.router.Wheel(picture_.HitAt(at), GET_WHEEL_DELTA_WPARAM(wp)));
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (!(lp & (1 << 30))) {
                host_->Key((unsigned)wp);
                dirty_ = true;
            }
            return 0;
    }
    return DefWindowProcW(canvas_, msg, wp, lp);
}

void App::Reload() {
    std::wstring why;
    host_->Load(&why);
    RunCheck();
    dirty_ = true;
}

void App::Tick() {
    if (watch_.Changed()) {
        // An editor writes a file in several steps: once they have stopped.
        reloadAt_ = Seconds() + 0.3;
    }
    if (reloadAt_ != 0 && Seconds() >= reloadAt_) {
        reloadAt_ = 0;
        Reload();
    }
    host_->Tick();
    Act(picture_.router.Tick(Seconds()));
    if (picture_.Sync(*host_)) dirty_ = true;
    if (dirty_ || picture_.Moving(*host_) || picture_.layer.Tick()) {
        dirty_ = false;
        picture_.Draw(*host_);
    }
    const std::wstring title = L"alc dev - " + (host_->component() ? host_->component()->name : args_.folder);
    wchar_t now[256]{};
    GetWindowTextW(hwnd_, now, ARRAYSIZE(now));
    if (title != now) SetWindowTextW(hwnd_, title.c_str());
    SendUpdates(false);
    NotifyPipes();
    std::vector<std::wstring> unanswered;
    if (!args_.shot.empty() && !closing_ && ShotReady(&unanswered)) {
        std::wstring why;
        shotOk_ = SaveShot(args_.shot, &why);
        std::wstring fetches;
        for (const std::wstring &id : unanswered) fetches += (fetches.empty() ? L"" : L", ") + id;
        if (g_json) {
            json::Writer w;
            w.BeginObject().Member(L"type", L"shot").Member(L"ok", shotOk_).Member(L"out", args_.shot);
            if (!shotOk_) w.Member(L"error", why);
            w.Key(L"unanswered").BeginArray();
            for (const std::wstring &id : unanswered) w.String(id);
            w.EndArray();
            w.EndObject();
            Emit(w);
        } else {
            if (!fetches.empty())
                Print(L"the first request of <fetch> " + fetches + Format(L" had not ended after %.0f s: the picture shows what was there", args_.seconds + args_.wait));
            Print(shotOk_ ? L"the picture is in " + args_.shot : L"the picture could not be written to " + args_.shot + L": " + why);
        }
        args_.shot.clear();  // once
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    }
}

// A picture is taken once --seconds have passed and the first request of each <fetch> has ended, a
// second after the last for what it brought to come through the store and be drawn; else a networked
// component's picture shows its placeholders. After --wait seconds more it is taken all the same,
// `unanswered` naming the <fetch>es still waited for.
bool App::ShotReady(std::vector<std::wstring> *unanswered) {
    const double elapsed = Seconds() - startedAt_;
    if (elapsed < args_.seconds) return false;
    if (elapsed >= args_.seconds + args_.wait) {
        double since = 0;
        host_->FirstFetchesDone(unanswered, &since);
        return true;
    }
    std::vector<std::wstring> waiting;
    double since = 0;
    return host_->FirstFetchesDone(&waiting, &since) && since >= 1.0;
}

bool App::SaveShot(const std::wstring &out, std::wstring *why) {
    Picture shot;
    if (!picture_.Draw(*host_, &shot)) return *why = L"the picture could not be drawn", false;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::absolute(out, ec).parent_path(), ec);
    if (!SavePicture(out, shot)) return *why = L"the file could not be written", false;
    return true;
}

void App::ComeForward() {
    if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    SetForegroundWindow(hwnd_);
}

// --- the panel -----------------------------------------------------------------------------------

void App::SendComponent() {
    const alc::Component *c = host_->component();
    json::Writer w;
    w.BeginObject().Member(L"type", L"component");
    w.Member(L"folder", args_.folder).Member(L"problem", host_->problem());
    w.Member(L"display", Format(L"%u x %u", picture_.width(), picture_.height()));
    w.Member(L"wallpaper", picture_.hasWallpaper());
    if (c) {
        w.Member(L"name", c->name).Member(L"author", c->author);
        w.Member(L"backend", c->backend.has_value()).Member(L"frontend", c->frontend.has_value());
        w.Key(L"feed").BeginArray();
        for (const alc::FeedModule &f : c->feed) {
            w.BeginObject().Member(L"kind", KindName(f.kind)).Member(L"id", f.id).Member(L"label", f.label).Member(L"detail", f.detail);
            w.Member(L"text", f.text).Member(L"readonly", f.readonly).Member(L"required", f.required).Member(L"multiline", f.multiline);
            w.Member(L"pattern", f.pattern);
            if (f.kind == alc::ModuleKind::Number) w.Member(L"min", f.min).Member(L"max", f.max).Member(L"step", f.step);
            w.Key(L"options").BeginArray();
            for (const alc::Option &o : f.options) w.BeginObject().Member(L"value", o.value).Member(L"label", o.label).EndObject();
            w.EndArray();
            w.Key(L"fields").BeginArray();
            for (const alc::FeedModule &x : f.fields) w.BeginObject().Member(L"kind", KindName(x.kind)).Member(L"id", x.id).Member(L"label", x.label).EndObject();
            w.EndArray();
            w.EndObject();
        }
        w.EndArray();
        w.Key(L"settings").BeginArray();
        for (const alc::Setting &s : c->settings) {
            const auto it = host_->values().find(s.id);
            w.BeginObject().Member(L"kind", KindName(s.kind)).Member(L"id", s.id).Member(L"label", s.label);
            w.Member(L"fallback", s.fallback).Member(L"value", it == host_->values().end() ? std::wstring() : it->second);
            if (s.kind == alc::SettingKind::Number) w.Member(L"min", s.min).Member(L"max", s.max).Member(L"step", s.step);
            w.Key(L"options").BeginArray();
            for (const alc::Option &o : s.options) w.BeginObject().Member(L"value", o.value).Member(L"label", o.label).EndObject();
            w.EndArray().EndObject();
        }
        w.EndArray();
        // Its namespace: what a program may call, and the events it sends.
        w.Key(L"namespace").BeginObject().Member(L"name", c->space.name);
        w.Key(L"actions").BeginArray();
        for (const alc::Namespace::Action &a : c->space.actions)
            w.BeginObject().Member(L"name", a.name).Member(L"handler", a.handler).Member(L"description", a.description).EndObject();
        w.EndArray();
        w.Key(L"events").BeginArray();
        for (const alc::Namespace::Event &e : c->space.events) w.BeginObject().Member(L"name", e.name).Member(L"description", e.description).EndObject();
        w.EndArray().EndObject();
        w.Key(L"network").BeginArray();
        for (const alc::Allow &a : c->network)
            w.BeginObject().Member(L"url", a.url.empty() ? L"Feed." + a.module : a.url).Member(L"label", a.label).EndObject();
        w.EndArray();
        // What it fetches (<fetch>), and which entry of each that names a setting this placement reads.
        w.Key(L"sources").BeginArray();
        const auto keys = host_->PlacementKeys();
        for (const alc::Source &src : c->sources) {
            static const wchar_t *const kTypes[] = {L"json", L"text", L"xml", L"rss", L"ics", L"image"};
            const wchar_t *kind = kTypes[(int)src.kind];
            std::wstring key;
            for (const auto &[id, k] : keys)
                if (id == src.id) key = k;
            w.BeginObject().Member(L"id", src.id).Member(L"kind", kind).Member(L"url", src.url).Member(L"every", src.every);
            w.Member(L"keyed", alc::UsesSettings(src)).Member(L"key", key).EndObject();
        }
        w.EndArray();
    }
    w.EndObject();
    if (w.text() == sentComponent_) return;
    sentComponent_ = w.text();
    Send(w);
}

void App::SendUpdates(bool all) {
    if (!pageReady_ || !view_) return;
    if (all) {
        sentRevision_ = ~0ull;
        sentLog_ = sentCalls_ = sentRequests_ = 0;
        sentStore_ = ~0u;
        sentComponent_.clear();
        sentState_.clear();
    }
    SendComponent();
    if (host_->revision() == sentRevision_) return;
    sentRevision_ = host_->revision();
    // Who is at the screen, what is wrong, whether the backend is up, the keys it takes.
    {
        const devtool::Situation &s = host_->situation();
        json::Writer w;
        w.BeginObject().Member(L"type", L"state").Member(L"locked", s.locked).Member(L"backendDown", s.backendDown).Member(L"networkOff", s.networkOff);
        w.Member(L"ready", host_->ready()).Member(L"keySpent", host_->keySpent()).Member(L"user", host_->user());
        w.Member(L"backdrop", picture_.backdrop == Canvas::Backdrop::Light ? L"light" : picture_.backdrop == Canvas::Backdrop::Picture ? L"picture" : L"dark");
        w.Key(L"keys").BeginArray();
        for (const auto &[code, name] : host_->Keys()) w.String(name);
        w.EndArray();
        w.Key(L"secrets").BeginArray();
        for (const std::wstring &id : host_->FilledSecrets()) w.String(id);
        w.EndArray();
        size_t pictures = 0;
        uint64_t pixels = 0;
        host_->PictureStats(&pictures, &pixels);
        w.Key(L"pictures").BeginObject().Member(L"count", (int)pictures).Member(L"pixels", (double)pixels);
        w.Member(L"most", (int)componentdata::kMaxPictures).Member(L"mostPixels", (double)componentdata::kMaxPicturePixels).EndObject();
        w.EndObject();
        if (w.text() != sentState_) {
            sentState_ = w.text();
            Send(w);
        }
    }
    if (host_->storeVersion() != sentStore_) {
        sentStore_ = host_->storeVersion();
        json::Writer w;
        w.BeginObject().Member(L"type", L"store");
        w.Key(L"store");
        app::WriteStoreValue(w, host_->store());
        w.Key(L"private");
        app::WriteStoreValue(w, host_->priv());
        w.EndObject();
        Send(w);
    }
    // The log, in pieces of at most a few hundred lines.
    for (;;) {
        json::Writer w;
        w.BeginObject().Member(L"type", L"log").Key(L"lines").BeginArray();
        size_t n = 0;
        for (const devtool::LogLine &l : host_->logs()) {
            if (l.seq <= sentLog_) continue;
            w.BeginObject().Member(L"seq", (double)l.seq).Member(L"at", l.at).Member(L"source", l.source).Member(L"text", l.text).Member(L"notable", l.notable).EndObject();
            sentLog_ = l.seq;
            if (++n == 400) break;
        }
        w.EndArray().EndObject();
        if (!n) break;
        Send(w);
        if (n < 400) break;
    }
    const auto newer = [](const auto &records, uint64_t since) {
        return std::any_of(records.begin(), records.end(), [&](const auto &r) { return r.rev > since; });
    };
    if (newer(host_->calls(), sentCalls_) || newer(host_->requests(), sentRequests_)) {
        json::Writer w;
        w.BeginObject().Member(L"type", L"records").Key(L"calls").BeginArray();
        uint64_t most = sentCalls_;
        for (const devtool::CallRecord &r : host_->calls()) {
            if (r.rev <= sentCalls_) continue;
            most = std::max(most, r.rev);
            w.BeginObject().Member(L"seq", (double)r.seq).Member(L"function", r.function).Member(L"from", r.from).Member(L"args", r.args);
            w.Member(L"started", r.started).Member(L"ended", r.ended).Member(L"ok", r.ok).Member(L"answer", r.answer).EndObject();
        }
        sentCalls_ = most;
        w.EndArray().Key(L"requests").BeginArray();
        most = sentRequests_;
        for (const devtool::RequestRecord &r : host_->requests()) {
            if (r.rev <= sentRequests_) continue;
            most = std::max(most, r.rev);
            w.BeginObject().Member(L"seq", (double)r.seq).Member(L"kind", r.kind).Member(L"method", r.method).Member(L"url", r.url);
            w.Member(L"started", r.started).Member(L"ended", r.ended).Member(L"outcome", r.outcome).Member(L"status", r.status).Member(L"detail", r.detail);
            w.Member(L"source", r.source).Member(L"binary", r.binary).Member(L"bytes", (double)r.bytes);
            w.EndObject();
        }
        sentRequests_ = most;
        w.EndArray().EndObject();
        Send(w);
    }
}

void App::OnPanel(const json::Value &m) {
    const std::wstring op = m[L"op"].Str();
    std::wstring why;
    bool ok = true;
    if (op == L"ready") {
        pageReady_ = true;
        SendUpdates(true);
        json::Writer w;
        {
            std::lock_guard<std::mutex> hold(checkLock_);
            w.BeginObject().Member(L"type", L"check").Member(L"running", checking_.load()).Member(L"code", (int)checkCode_).Member(L"text", checkText_).EndObject();
        }
        Send(w);
        return;
    } else if (op == L"situation") {
        devtool::Situation s = host_->situation();
        s.locked = m[L"locked"].Bool(s.locked);
        s.backendDown = m[L"backendDown"].Bool(s.backendDown);
        s.networkOff = m[L"networkOff"].Bool(s.networkOff);
        host_->SetSituation(s);
        return;
    } else if (op == L"restart") {
        host_->Restart(true);
        return;
    } else if (op == L"reload") {
        Reload();
        return;
    } else if (op == L"emptyStore") {
        host_->EmptyStore();
        return;
    } else if (op == L"samples") {
        ok = host_->FillSamples(&why);
    } else if (op == L"store") {
        expr::Value v;
        if (!app::StoreValueOf(m[L"value"], &v)) ok = false, why = L"a block holds no null";
        else ok = host_->SetBlock(m[L"block"].Str() == L"private" ? componentdata::Block::Private : componentdata::Block::Store, v, &why);
    } else if (op == L"feed") {
        std::optional<expr::Value> value;
        if (!m[L"value"].IsNull()) {
            expr::Value v;
            if (!app::StoreValueOf(m[L"value"], &v)) ok = false, why = L"null is only for clearing the whole module";
            else value = v;
        }
        if (ok) ok = host_->WriteFeed(m[L"id"].Str(), value, &why);
    } else if (op == L"secret") {
        ok = host_->SetSecret(m[L"id"].Str(), m[L"value"].Str(), &why);
    } else if (op == L"call") {
        ok = host_->CallAction(m[L"action"].Str(), m[L"text"].Str(), &why);
    } else if (op == L"setting") {
        ok = host_->SetValue(m[L"id"].Str(), m[L"value"].Str(), &why);
    } else if (op == L"backdrop") {
        const std::wstring kind = m[L"kind"].Str();
        picture_.backdrop = kind == L"light" ? Canvas::Backdrop::Light : kind == L"picture" && picture_.hasWallpaper() ? Canvas::Backdrop::Picture : Canvas::Backdrop::Dark;
        sentState_.clear();
        sentRevision_ = ~0ull;
        dirty_ = true;
        return;
    } else if (op == L"clearLog") {
        host_->ClearLog();
        sentLog_ = sentCalls_ = sentRequests_ = 0;
        return;
    } else if (op == L"check") {
        RunCheck();
        return;
    } else {
        return;
    }
    Result(op, m[L"id"].Str(), ok, why);
    dirty_ = true;
}

// The checks an import makes, run on a thread of their own after each load, as `parser check` runs
// them on the folder.
void App::RunCheck() {
    if (checking_) {
        checkAgain_ = true;
        return;
    }
    if (checker_.joinable()) checker_.join();
    checking_ = true;
    {
        json::Writer w;
        w.BeginObject().Member(L"type", L"check").Member(L"running", true).EndObject();
        Send(w);
    }
    const std::wstring target = args_.folder;
    checker_ = std::thread([this, target] {
        checker::Result result = checker::Check(target);
        {
            std::lock_guard<std::mutex> hold(checkLock_);
            checked_ = std::move(result);
        }
        checking_ = false;
        PostMessageW(hwnd_, kCheckedMessage, 0, 0);
    });
}

// A check has ended: what it said, to the panel, the terminal and the clients that listen.
void App::Checked() {
    checker::Result result;
    {
        std::lock_guard<std::mutex> hold(checkLock_);
        result = checked_;
    }
    std::wstring text;
    for (const std::wstring &line : checker::Lines(result, false)) text += line + L"\n";
    checkText_ = text;
    checkCode_ = result.ok() ? protocol::kExitOk : protocol::kExitRefused;
    json::Writer panel;
    panel.BeginObject().Member(L"type", L"check").Member(L"running", false).Member(L"code", (int)checkCode_).Member(L"text", text).EndObject();
    Send(panel);
    if (g_json) {
        json::Writer w;
        w.BeginObject().Member(L"type", L"check").Key(L"item");
        checker::WriteResult(&w, result);
        w.EndObject();
        Emit(w);
    } else {
        while (!text.empty() && text.back() == L'\n') text.pop_back();
        Say(result.ok() ? L"check: accepted" + (text.empty() ? std::wstring() : L"\n" + text) : L"check: refused\n" + text);
    }
    for (auto &[client, l] : listeners_) {
        if (!l.topics.count(L"check")) continue;
        json::Writer w;
        checker::WriteResult(&w, result);
        Notify(client, L"check", w);
    }
    if (checkAgain_) {
        checkAgain_ = false;
        RunCheck();
    }
}

// --- the control pipe --------------------------------------------------------------------------------

std::wstring IdOf(const json::Value &id) {
    if (id.IsNumber()) {
        json::Writer w;
        w.Number(id.Num());
        return w.text();
    }
    if (id.IsString()) {
        json::Writer w;
        w.String(id.Str());
        return w.text();
    }
    return L"null";
}

void App::Reply(uint64_t client, const std::wstring &id, const json::Writer *result) {
    const std::wstring body = L"{\"jsonrpc\":\"2.0\",\"id\":" + id + L",\"result\":" + (result ? result->text() : L"{}") + L"}";
    server_.Send(client, ToUtf8(body));
}

void App::Refuse(uint64_t client, const std::wstring &id, int code, const std::wstring &message) {
    json::Writer error;
    error.BeginObject().Member(L"code", code).Member(L"message", message).EndObject();
    const std::wstring body = L"{\"jsonrpc\":\"2.0\",\"id\":" + id + L",\"error\":" + error.text() + L"}";
    server_.Send(client, ToUtf8(body));
}

void App::Notify(uint64_t client, const std::wstring &method, const json::Writer &params) {
    json::Writer head;
    head.String(method);
    const std::wstring body = L"{\"jsonrpc\":\"2.0\",\"method\":" + head.text() + L",\"params\":" + params.text() + L"}";
    server_.Send(client, ToUtf8(body));
}

std::wstring App::StateJson() const {
    const devtool::Situation &s = host_->situation();
    json::Writer w;
    w.BeginObject().Member(L"folder", args_.folder).Member(L"scratch", args_.scratch);
    w.Member(L"component", host_->component() ? host_->component()->name : L"").Member(L"problem", host_->problem());
    w.Member(L"namespace", host_->component() ? host_->component()->space.name : L"");
    w.Member(L"screen", s.locked ? L"lock" : L"startup").Member(L"backend", s.backendDown ? L"down" : L"up");
    w.Member(L"network", s.networkOff ? L"off" : L"on").Member(L"ready", host_->ready()).Member(L"user", host_->user());
    w.Key(L"secrets").BeginArray();
    for (const std::wstring &id : host_->FilledSecrets()) w.String(id);
    w.EndArray();
    w.EndObject();
    return w.text();
}

// Methods: reload, restart {forget}, situation {screen, backend, network}, setting {id, value},
// store.get, store.edit {block, key, json}, store.empty, feed.get, feed.set {key, json}, feed.samples,
// secret.set {module, value}, call {namespace, action, text}, listen {namespace, event}, subscribe
// {topics}, backdrop {kind, image}, shot {out}, focus, close, state. A refusal is error -32000 with why.
// Why a call or a listen for another namespace is refused: the one this session's component has, or
// that it has none, and so no actions to call and no events to listen to.
std::wstring OtherSpace(const alc::Component &c) {
    if (c.space.name.empty()) return L"this session's component has no namespace: it has no actions to call and no events to listen to";
    return L"this session's component has the namespace \"" + c.space.name + L"\"";
}

void App::OnPipe(uint64_t client, const std::string &body) {
    constexpr int kParse = -32700, kInvalid = -32600, kNoMethod = -32601, kParams = -32602, kRefused = -32000;
    json::Value m;
    if (!json::Parse(FromUtf8(body), &m) || !m.IsObject()) return Refuse(client, L"null", kParse, L"not JSON");
    const std::wstring id = IdOf(m[L"id"]);
    const std::wstring method = m[L"method"].Str();
    const json::Value &p = m[L"params"];
    if (method.empty()) return Refuse(client, id, kInvalid, L"no method");
    std::wstring why;
    auto done = [&](bool ok) {
        if (!ok) return Refuse(client, id, kRefused, why.empty() ? L"refused" : why);
        Reply(client, id, nullptr);
        dirty_ = true;
    };
    // A JSON value given as text ("json": "{...}") or as JSON.
    auto valueOf = [&](const json::Value &given, expr::Value *out) {
        json::Value j = given;
        if (given.IsString() && !json::Parse(given.Str(), &j)) return false;
        return app::StoreValueOf(j, out);
    };
    if (method == L"reload") {
        Reload();
        return done(true);
    }
    if (method == L"restart") {
        host_->Restart(p[L"forget"].Bool(true));
        return done(true);
    }
    if (method == L"situation") {
        devtool::Situation s = host_->situation();
        if (p[L"screen"].IsString()) s.locked = p[L"screen"].Str() != L"startup";
        if (p[L"backend"].IsString()) s.backendDown = p[L"backend"].Str() == L"down";
        if (p[L"network"].IsString()) s.networkOff = p[L"network"].Str() == L"off";
        host_->SetSituation(s);
        return done(true);
    }
    if (method == L"setting") return done(host_->SetValue(p[L"id"].Str(), p[L"value"].Str(), &why));
    if (method == L"store.get" || method == L"feed.get") {
        json::Writer w;
        w.BeginObject();
        if (method == L"feed.get" && host_->component()) {
            // The Feed's modules, as the component reads them (Feed.<id>).
            expr::Value feed, store;
            alc::SplitStore(*host_->component(), host_->store(), &feed, &store);
            w.Key(L"feed");
            app::WriteStoreValue(w, feed);
        } else {
            w.Key(L"store");
            app::WriteStoreValue(w, host_->store());
            w.Key(L"private");
            app::WriteStoreValue(w, host_->priv());
        }
        w.EndObject();
        return Reply(client, id, &w);
    }
    if (method == L"store.edit") {
        const componentdata::Block block = p[L"block"].Str() == L"private" ? componentdata::Block::Private : componentdata::Block::Store;
        expr::Value v;
        if (!valueOf(p[L"json"], &v)) return Refuse(client, id, kParams, L"json is not a value a store holds");
        if (p[L"key"].IsString()) {
            // One key of the block, the rest as it is.
            const expr::Value &now = block == componentdata::Block::Private ? host_->priv() : host_->store();
            auto t = std::make_shared<expr::Table>(now.table() ? *now.table() : expr::Table{});
            t->fields[p[L"key"].Str()] = v;
            v = expr::Value::Of(t);
        }
        return done(host_->SetBlock(block, v, &why));
    }
    if (method == L"store.empty") {
        host_->EmptyStore();
        return done(true);
    }
    if (method == L"feed.set") {
        std::optional<expr::Value> value;
        if (!p[L"json"].IsNull()) {
            expr::Value v;
            if (!valueOf(p[L"json"], &v)) return Refuse(client, id, kParams, L"json is not a value a Feed module takes");
            value = v;
        }
        return done(host_->WriteFeed(p[L"key"].Str(), value, &why));
    }
    if (method == L"feed.samples") return done(host_->FillSamples(&why));
    if (method == L"secret.set") return done(host_->SetSecret(p[L"module"].Str(), p[L"value"].Str(), &why));
    if (method == L"call") {
        const alc::Component *c = host_->component();
        if (!c) return Refuse(client, id, kRefused, L"the component has not loaded");
        if (p[L"namespace"].IsString() && p[L"namespace"].Str() != c->space.name) return Refuse(client, id, kRefused, OtherSpace(*c));
        const size_t before = host_->calls().empty() ? 0 : (size_t)host_->calls().back().seq;
        if (!host_->CallAction(p[L"action"].Str(), p[L"text"].Str(), &why)) return Refuse(client, id, kRefused, why);
        // Answered once the backend answers (Tick), as animelogon.exe call prints what it answers.
        if (!host_->calls().empty() && host_->calls().back().seq > before)
            waitingCalls_.push_back({client, host_->calls().back().seq, id, Seconds()});
        else
            Reply(client, id, nullptr);
        dirty_ = true;
        return;
    }
    if (method == L"listen") {
        const alc::Component *c = host_->component();
        if (c && p[L"namespace"].IsString() && p[L"namespace"].Str() != c->space.name) return Refuse(client, id, kRefused, OtherSpace(*c));
        Listener &l = listeners_[client];
        l.events = true;
        l.event = p[L"event"].Str();
        return Reply(client, id, nullptr);
    }
    if (method == L"subscribe") {
        // Topics from now on: log, state, records, check.
        Listener &l = listeners_[client];
        for (const json::Value &t : p[L"topics"].Items()) l.topics.insert(t.Str());
        l.log = host_->logs().empty() ? 0 : host_->logs().back().seq;
        for (const devtool::CallRecord &r : host_->calls()) l.calls = std::max(l.calls, r.rev);
        for (const devtool::RequestRecord &r : host_->requests()) l.requests = std::max(l.requests, r.rev);
        return Reply(client, id, nullptr);
    }
    if (method == L"backdrop") {
        const std::wstring kind = p[L"kind"].Str();
        if (p[L"image"].IsString()) {
            Picture wallpaper;
            if (!LoadPicture(p[L"image"].Str(), 3840, &wallpaper)) return Refuse(client, id, kRefused, p[L"image"].Str() + L" cannot be read as a picture");
            picture_.SetWallpaper(wallpaper);
        }
        picture_.backdrop = kind == L"light" ? Canvas::Backdrop::Light
                            : (kind == L"picture" || p[L"image"].IsString()) && picture_.hasWallpaper() ? Canvas::Backdrop::Picture
                                                                                                      : Canvas::Backdrop::Dark;
        sentState_.clear();
        sentRevision_ = ~0ull;
        return done(true);
    }
    if (method == L"shot") {
        const std::wstring out = p[L"out"].Str();
        if (out.empty()) return Refuse(client, id, kParams, L"out names no file");
        if (!SaveShot(out, &why)) return Refuse(client, id, kRefused, why);
        json::Writer w;
        w.BeginObject().Member(L"out", out).EndObject();
        return Reply(client, id, &w);
    }
    if (method == L"focus") {
        ComeForward();
        return Reply(client, id, nullptr);
    }
    if (method == L"close") {
        // As the window's close button: the scripts get their on_stop first.
        Reply(client, id, nullptr);
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        return;
    }
    if (method == L"state") {
        const std::wstring state = StateJson();
        const std::wstring text = L"{\"jsonrpc\":\"2.0\",\"id\":" + id + L",\"result\":" + state + L"}";
        server_.Send(client, ToUtf8(text));
        return;
    }
    Refuse(client, id, kNoMethod, L"no method " + method);
}

// What the clients wait on and listen to: calls answered, and the topics they subscribed to.
void App::NotifyPipes() {
    for (auto it = waitingCalls_.begin(); it != waitingCalls_.end();) {
        const devtool::CallRecord *r = nullptr;
        for (const devtool::CallRecord &c : host_->calls())
            if (c.seq == it->record) r = &c;
        if (r && r->ended < 0 && Seconds() - it->since < 60) {
            ++it;
            continue;
        }
        if (!r || r->ended < 0) {
            Refuse(it->client, it->id, -32000, r ? L"the backend did not answer within a minute" : L"the call was let go");
        } else if (!r->ok) {
            Refuse(it->client, it->id, -32000, r->answer);
        } else {
            json::Writer w;
            w.BeginObject().Member(L"function", r->function).Member(L"answer", r->answer).Member(L"seconds", r->ended - r->started).EndObject();
            Reply(it->client, it->id, &w);
        }
        it = waitingCalls_.erase(it);
    }
    if (listeners_.empty()) return;
    const std::wstring state = StateJson();
    for (auto &[client, l] : listeners_) {
        if (l.topics.count(L"log"))
            for (const devtool::LogLine &line : host_->logs()) {
                if (line.seq <= l.log) continue;
                json::Writer w;
                w.BeginObject().Member(L"seq", (double)line.seq).Member(L"at", line.at).Member(L"source", line.source);
                w.Member(L"text", line.text).Member(L"notable", line.notable).EndObject();
                Notify(client, L"log", w);
                l.log = line.seq;
            }
        if (l.topics.count(L"state") && state != l.state) {
            l.state = state;
            const std::wstring body = L"{\"jsonrpc\":\"2.0\",\"method\":\"state\",\"params\":" + state + L"}";
            server_.Send(client, ToUtf8(body));
        }
        if (l.topics.count(L"records")) {
            for (const devtool::CallRecord &r : host_->calls()) {
                if (r.rev <= l.calls) continue;
                l.calls = std::max(l.calls, r.rev);
                json::Writer w;
                w.BeginObject().Member(L"seq", (double)r.seq).Member(L"function", r.function).Member(L"from", r.from).Member(L"args", r.args);
                w.Member(L"started", r.started).Member(L"ended", r.ended).Member(L"ok", r.ok).Member(L"answer", r.answer).EndObject();
                Notify(client, L"callRecord", w);
            }
            for (const devtool::RequestRecord &r : host_->requests()) {
                if (r.rev <= l.requests) continue;
                l.requests = std::max(l.requests, r.rev);
                json::Writer w;
                w.BeginObject().Member(L"seq", (double)r.seq).Member(L"kind", r.kind).Member(L"method", r.method).Member(L"url", r.url);
                w.Member(L"started", r.started).Member(L"ended", r.ended).Member(L"outcome", r.outcome).Member(L"status", r.status);
                w.Member(L"detail", r.detail).Member(L"source", r.source).Member(L"binary", r.binary).Member(L"bytes", (double)r.bytes).EndObject();
                Notify(client, L"requestRecord", w);
            }
        }
    }
}

}  // namespace

int animelogon::devtool::RunDev(const DevArgs &given) {
    DevArgs args = given;
    g_json = args.json;
    while (args.folder.size() > 3 && (args.folder.back() == L'\\' || args.folder.back() == L'/')) args.folder.pop_back();
    if (GetFileAttributesW((args.folder + L"\\component.alc").c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::fwprintf(stderr, L"%s has no component.alc\n", args.folder.c_str());
        return protocol::kExitUsage;
    }
    // WebView2 needs a single-threaded apartment; WIC and the component's images take either.
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    App app;
    const int code = app.Run(args);
    CoUninitialize();
    return code;
}
