// component_dev: develop a format 2 component without a lock screen.
//
//   component_dev <folder> [--startup] [--display WxH] [--wallpaper <image>] [--scratch <dir>]
//                 [--user <name>] [--shot <file.png> [--seconds <n>]] [<setting>=<value> ...]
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
// component again; component_check checks it each time, as an import would.
//
// A developer tool, not installed: it runs a component's scripts on the author's own desktop, which
// AnimeLogon itself never does, and everything it keeps -- the store, what the frontend keeps, crash
// counts, secrets entered for development -- is in its own folder (devhost.h ScratchFor), never in
// AnimeLogon's data. Every line of the log is also printed here.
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
#include <map>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "WebView2.h"
#include "animelogon/clock.h"
#include "animelogon/componentdata.h"
#include "animelogon/lottiebake.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/skinpreview.h"
#include "animelogon/spectrum.h"
#include "animelogon/text.h"
#include "animelogon/version.h"
#include "componentlayer.h"
#include "devhost.h"
#include "json.h"
#include "storejson.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace {

constexpr UINT_PTR kTickTimer = 1;
constexpr UINT kPanelMessage = WM_APP + 1;
constexpr UINT kCheckedMessage = WM_APP + 2;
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

void Say(const std::wstring &line) { std::fwprintf(stdout, L"%s\n", line.c_str()), std::fflush(stdout); }

struct Args {
    std::wstring folder, wallpaper, scratch, user;
    UINT width = 0, height = 0;
    bool startup = false;
    std::map<std::wstring, std::wstring> values;
    // --shot: no panel and no window shown; after `seconds` the picture is written there and the tool ends.
    std::wstring shot;
    double seconds = 3;
};

// --- the picture ---------------------------------------------------------------------------------

// The component on a display of the chosen size, drawn as the overlay draws components into a
// window's back buffer, the swap chain stretched to the window.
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
        if (SUCCEEDED(hr)) {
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
        if (SUCCEEDED(hr)) factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        const D2D1_FACTORY_OPTIONS options{};
        if (SUCCEEDED(hr))
            hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options, reinterpret_cast<void **>(factory_.GetAddressOf()));
        if (SUCCEEDED(hr)) hr = factory_->CreateDevice(dxgi.Get(), &d2d_);
        if (SUCCEEDED(hr)) hr = d2d_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_);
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
        if (!chain_) return false;
        ComPtr<IDXGISurface> surface;
        if (FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;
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
        return SUCCEEDED(chain_->Present(1, 0));
    }

    // The back buffer as drawn, opaque.
    bool ReadBack(Picture *out) {
        ComPtr<ID3D11Texture2D> back, staging;
        if (FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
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
    }
    return L"text";
}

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

    Args args_;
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
    HANDLE watch_ = INVALID_HANDLE_VALUE;
    double reloadAt_ = 0;
    // component_check, run on a thread of its own after each load.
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

int App::Run(const Args &args) {
    args_ = args;
    g_app = this;
    if (!args_.width || !args_.height) {
        args_.width = (UINT)GetSystemMetrics(SM_CXSCREEN);
        args_.height = (UINT)GetSystemMetrics(SM_CYSCREEN);
    }
    devtool::DevHost::Options o;
    o.folder = args_.folder;
    o.scratch = args_.scratch.empty() ? devtool::ScratchFor(args_.folder) : args_.scratch;
    o.user = args_.user;
    o.values = args_.values;
    o.situation.locked = !args_.startup;
    // Lottie images drawn here, for the author, as skin_preview draws them; the import draws them in
    // the sandboxed renderer.
    o.lottie = [](const std::vector<uint8_t> &json, int side, Animation *into, std::wstring *why) {
        scene::LottieFrames f;
        if (!scene::DrawLottie(json, side, &f, why)) return false;
        into->frames = std::move(f.frames);
        into->delays = std::move(f.delays);
        into->segments = std::move(f.segments);
        return true;
    };
    o.echo = [](const devtool::LogLine &line) { Say(Format(L"%8.2f  %-8s %s", line.at, line.source.c_str(), line.text.c_str())); };
    host_ = std::make_unique<devtool::DevHost>(std::move(o));
    Say(L"component_dev: " + args_.folder);

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = MainProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(17, 18, 20));
    wc.lpszClassName = L"AnimeLogonComponentDev";
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(ANIMELOGON_ICON_ID));
    RegisterClassExW(&wc);
    WNDCLASSEXW cc{sizeof(cc)};
    cc.lpfnWndProc = CanvasProc;
    cc.hInstance = instance;
    cc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cc.lpszClassName = L"AnimeLogonComponentDevCanvas";
    RegisterClassExW(&cc);

    const UINT dpi = GetDpiForSystem();
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"component_dev", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                            MulDiv(1480, dpi, 96), MulDiv(880, dpi, 96), nullptr, nullptr, instance, nullptr);
    canvas_ = CreateWindowExW(0, cc.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, 16, 9, hwnd_, nullptr, instance, nullptr);
    std::wstring why;
    if (!hwnd_ || !canvas_ || !picture_.Init(canvas_, args_.width, args_.height, &why)) {
        Say(L"component_dev: " + (why.empty() ? std::wstring(L"the window could not be made") : why));
        return 1;
    }
    if (!args_.wallpaper.empty()) {
        Picture wallpaper;
        if (LoadPicture(args_.wallpaper, 3840, &wallpaper)) {
            picture_.SetWallpaper(wallpaper);
            picture_.backdrop = Canvas::Backdrop::Picture;
        } else {
            Say(L"component_dev: " + args_.wallpaper + L" cannot be read as a picture");
        }
    }
    g_window = hwnd_;
    if (!host_->Load(&why)) Say(L"component_dev: waiting for component.alc to be fixed");
    // Any file of the folder saved: the component is loaded again (Tick).
    watch_ = FindFirstChangeNotificationW(args_.folder.c_str(), TRUE,
                                          FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
    SetConsoleCtrlHandler(OnConsoleBreak, TRUE);
    Layout();
    startedAt_ = Seconds();
    // --shot: run for a while, unseen, then write the picture and end; nothing to take input.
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
    if (watch_ != INVALID_HANDLE_VALUE) FindCloseChangeNotification(watch_);
    if (checker_.joinable()) checker_.join();
    host_.reset();
    g_app = nullptr;
    return 0;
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
        case kCheckedMessage: {
            std::wstring text;
            DWORD code = 0;
            {
                std::lock_guard<std::mutex> hold(checkLock_);
                text = checkText_;
                code = checkCode_;
            }
            json::Writer w;
            w.BeginObject().Member(L"type", L"check").Member(L"running", false).Member(L"code", (int)code).Member(L"text", text).EndObject();
            Send(w);
            while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r')) text.pop_back();
            Say(code == 0 ? L"component_check: accepted" + (text.empty() ? std::wstring() : L"\n" + text) : L"component_check: refused\n" + text);
            if (checkAgain_) {
                checkAgain_ = false;
                RunCheck();
            }
            return 0;
        }
        case WM_CLOSE:
            if (closing_) return 0;
            closing_ = true;
            KillTimer(hwnd_, kTickTimer);
            Say(L"component_dev: ending the scripts");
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
    if (!LoadLibraryExW(L"WebView2Loader.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR)) {
        Say(L"component_dev: WebView2Loader.dll is not beside the program -- no panel");
        return;
    }
    // The panel's browser profile: with the tool's own files, or in the folder given for them.
    const std::wstring profile = (args_.scratch.empty() ? devtool::ToolDir() : args_.scratch) + L"\\WebView2";
    paths::CreateDirectories(profile);
    CreateCoreWebView2EnvironmentWithOptions(
        nullptr, profile.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([this](HRESULT result, ICoreWebView2Environment *env) -> HRESULT {
            if (FAILED(result) || !env) {
                Say(Format(L"component_dev: WebView2 could not start (0x%08X) -- no panel", (unsigned)result));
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
    if (watch_ != INVALID_HANDLE_VALUE && WaitForSingleObject(watch_, 0) == WAIT_OBJECT_0) {
        FindNextChangeNotification(watch_);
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
    const std::wstring title = L"component_dev - " + (host_->component() ? host_->component()->name : args_.folder);
    wchar_t now[256]{};
    GetWindowTextW(hwnd_, now, ARRAYSIZE(now));
    if (title != now) SetWindowTextW(hwnd_, title.c_str());
    SendUpdates(false);
    if (!args_.shot.empty() && !closing_ && Seconds() - startedAt_ >= args_.seconds) {
        Picture shot;
        if (picture_.Draw(*host_, &shot) && SavePicture(args_.shot, shot)) Say(L"component_dev: the picture is in " + args_.shot);
        else Say(L"component_dev: the picture could not be written to " + args_.shot);
        args_.shot.clear();  // once
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    }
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

// component_check, beside this program, on component.alc: what an import would refuse, and its notes.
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
    const std::wstring exe = paths::ModuleDir() + L"component_check.exe";
    const std::wstring target = args_.folder + L"\\component.alc";
    checker_ = std::thread([this, exe, target] {
        std::wstring text;
        DWORD code = 0;
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE readEnd = nullptr, writeEnd = nullptr;
        if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
            text = L"component_check.exe is not beside component_dev.exe";
            code = (DWORD)-1;
        } else if (CreatePipe(&readEnd, &writeEnd, &sa, 0)) {
            SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
            STARTUPINFOW si{sizeof(si)};
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdOutput = writeEnd;
            si.hStdError = writeEnd;
            PROCESS_INFORMATION pi{};
            std::wstring command = L"\"" + exe + L"\" \"" + target + L"\"";
            if (CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                CloseHandle(writeEnd);
                writeEnd = nullptr;
                std::string bytes;
                char buffer[4096];
                DWORD got = 0;
                while (ReadFile(readEnd, buffer, sizeof(buffer), &got, nullptr) && got) bytes.append(buffer, got);
                WaitForSingleObject(pi.hProcess, 30000);
                GetExitCodeProcess(pi.hProcess, &code);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                text = FromUtf8(bytes);
                text.erase(std::remove(text.begin(), text.end(), L'\r'), text.end());
            } else {
                text = Format(L"component_check could not be started (%lu)", GetLastError());
                code = (DWORD)-1;
            }
            if (writeEnd) CloseHandle(writeEnd);
            CloseHandle(readEnd);
        }
        {
            std::lock_guard<std::mutex> hold(checkLock_);
            checkText_ = text;
            checkCode_ = code;
        }
        checking_ = false;
        PostMessageW(hwnd_, kCheckedMessage, 0, 0);
    });
}

int Usage() {
    std::fwprintf(stderr,
                  L"usage: component_dev <folder> [--startup] [--display WxH] [--wallpaper <image>] [--scratch <dir>] [--user <name>]\n"
                  L"                     [--shot <file.png> [--seconds <n>]] [<setting>=<value> ...]\n"
                  L"Develops the format 2 component in <folder> (its component.alc) without a lock screen.\n");
    return 2;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    Args args;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        const bool more = i + 1 < argc;
        if (a == L"--startup") {
            args.startup = true;
        } else if (a == L"--display" && more) {
            if (swscanf_s(argv[++i], L"%ux%u", &args.width, &args.height) != 2 || args.width < 320 || args.height < 240 || args.width > 7680 ||
                args.height > 4320)
                return Usage();
        } else if (a == L"--wallpaper" && more) {
            args.wallpaper = argv[++i];
        } else if (a == L"--scratch" && more) {
            args.scratch = argv[++i];
        } else if (a == L"--shot" && more) {
            args.shot = argv[++i];
        } else if (a == L"--seconds" && more) {
            args.seconds = std::wcstod(argv[++i], nullptr);
            if (!(args.seconds >= 0 && args.seconds <= 3600)) return Usage();
        } else if (a == L"--user" && more) {
            args.user = argv[++i];
        } else if (a.size() > 1 && a[0] != L'-' && a.find(L'=') != std::wstring::npos && !args.folder.empty()) {
            const size_t eq = a.find(L'=');
            args.values[a.substr(0, eq)] = a.substr(eq + 1);
        } else if (a[0] != L'-' && args.folder.empty()) {
            args.folder = a;
        } else {
            return Usage();
        }
    }
    if (args.folder.empty()) return Usage();
    wchar_t full[MAX_PATH * 4]{};
    const DWORD n = GetFullPathNameW(args.folder.c_str(), ARRAYSIZE(full), full, nullptr);
    if (n && n < ARRAYSIZE(full)) args.folder.assign(full, n);
    while (args.folder.size() > 3 && (args.folder.back() == L'\\' || args.folder.back() == L'/')) args.folder.pop_back();
    if (GetFileAttributesW((args.folder + L"\\component.alc").c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::fwprintf(stderr, L"%s has no component.alc\n", args.folder.c_str());
        return 2;
    }
    // WebView2 needs a single-threaded apartment; WIC and the component's images take either.
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    App app;
    const int code = app.Run(args);
    CoUninitialize();
    return code;
}
