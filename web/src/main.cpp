// web.exe: draws a web wallpaper with the Chromium Embedded Framework, for a parent that shows it
// (the overlay on the lock and sign-in screens, the settings app's preview). It runs in the
// parent's sandbox (sandbox.h): a zero-capability AppContainer, which stands in for Chromium's own
// sandbox -- that one cannot run nested inside it -- so every process here, renderer and GPU
// process alike, has the container's token. The program is also each of those processes
// (CefExecuteProcess).
//
// It draws off screen. Each frame Chromium hands over as a shared texture on the parent's graphics
// card is copied into one of the parent's two textures (protocol.h); a frame Chromium drew in
// memory, where it would not use the graphics card, is uploaded into one the same way. The page's
// sound comes out as PCM into the parent's ring rather than to a speaker, and pointer input, the
// frame rate, pausing and the wallpaper's properties come from the parent through the same block.
//
// The page comes from the wallpaper's web.pak (webpak.h) over alwp://wallpaper/, with Wallpaper
// Engine's interface put at the top of the page (shim.js). Nothing else loads: every request for
// another scheme is cancelled, as the container has no network anyway; popups, dialogs and
// permission requests are refused.
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <bcrypt.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "include/base/cef_callback.h"
#include "include/cef_app.h"
#include "include/cef_audio_handler.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_parser.h"
#include "include/cef_scheme.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

#include "animelogon/webpak.h"
#include "content.h"
#include "pipes.h"
#include "protocol.h"

using Microsoft::WRL::ComPtr;
namespace ipc = animelogon::web::ipc;

namespace {

// Exit codes the parent reads when web.exe ends before it starts drawing.
constexpr int kBadArguments = 2, kBadBlock = 3, kNoDevice = 4, kNoPack = 5, kNoChromium = 6, kNotSandboxed = 7;

ipc::Block *g_block = nullptr;
HANDLE g_pak = nullptr;
std::vector<animelogon::web::PageFile> g_files;  // the library's files handed over for the page
std::wstring g_cache;
LONG g_propertiesSeen = 0;  // the properties sequence the page has had

void Error(const std::wstring &what) {
    if (!g_block) return;
    wcsncpy_s(const_cast<wchar_t *>(g_block->error), std::size(g_block->error), what.c_str(), _TRUNCATE);
}

void Store(const std::string &json);

// The parent's textures, opened on a device on the parent's graphics card (a shared texture opens
// only there), and the copying of Chromium's frames into them.
struct Handoff {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Device1> device1;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> texture[ipc::kTextures];
    ComPtr<IDXGIKeyedMutex> mutex[ipc::kTextures];
    ComPtr<ID3D11Query> done;
    LONG64 sequence = 0;
    UINT next = 0;
    unsigned unopened = 0;  // Chromium's frames that could not be opened here

    bool Open(LUID luid, HANDLE textures[ipc::kTextures]) {
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
        ComPtr<IDXGIAdapter1> adapter, a;
        for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset()) {
            DXGI_ADAPTER_DESC1 d{};
            a->GetDesc1(&d);
            if (d.AdapterLuid.LowPart == luid.LowPart && d.AdapterLuid.HighPart == luid.HighPart) {
                adapter = a;
                break;
            }
        }
        D3D_FEATURE_LEVEL level{};
        if (!adapter || FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr,
                                                 0, D3D11_SDK_VERSION, &device, &level, &context)) ||
            FAILED(device.As(&device1)))
            return false;
        for (UINT i = 0; i < ipc::kTextures; ++i)
            if (FAILED(device1->OpenSharedResource1(textures[i], IID_PPV_ARGS(&texture[i]))) || FAILED(texture[i].As(&mutex[i]))) return false;
        D3D11_QUERY_DESC q{D3D11_QUERY_EVENT, 0};
        return SUCCEEDED(device->CreateQuery(&q, &done));
    }

    // A texture the parent is not holding, taken with key 0; kTextures when neither is free.
    UINT Take() {
        for (UINT k = 0; k < ipc::kTextures; ++k) {
            const UINT i = (next + k) % ipc::kTextures;
            if (mutex[i]->AcquireSync(0, 0) == S_OK) return i;
        }
        return ipc::kTextures;
    }

    void Give(UINT i) {
        g_block->textureSequence[i] = ++sequence;
        mutex[i]->ReleaseSync(1);
        next = (i + 1) % ipc::kTextures;
        InterlockedIncrement(&g_block->frames);
        InterlockedCompareExchange(&g_block->state, ipc::kDrawing, ipc::kBrowser);
    }

    // Chromium's frame, a texture it reuses as soon as this returns: the copy must have finished on
    // the graphics card first.
    void Accelerated(HANDLE shared) {
        ComPtr<ID3D11Texture2D> source;
        if (const HRESULT hr = device1->OpenSharedResource1(shared, IID_PPV_ARGS(&source)); FAILED(hr)) {
            // Chromium drew on another graphics card than the parent's (it did not take the one
            // --use-adapter-luid names): no frame of it can reach the parent. Said once, so that the
            // parent's log can tell why the page shows nothing.
            if (!unopened++) {
                wchar_t text[96];
                swprintf_s(text, L"Chromium's frames could not be opened on the parent's graphics card (0x%08lX)", (unsigned long)hr);
                Error(text);
            }
            return;
        }
        const UINT i = Take();
        if (i == ipc::kTextures) {
            InterlockedIncrement64(&g_block->dropped);
            return;
        }
        D3D11_TEXTURE2D_DESC from{}, to{};
        source->GetDesc(&from);
        texture[i]->GetDesc(&to);
        const D3D11_BOX box{0, 0, 0, std::min(from.Width, to.Width), std::min(from.Height, to.Height), 1};
        context->CopySubresourceRegion(texture[i].Get(), 0, 0, 0, 0, source.Get(), 0, &box);
        context->End(done.Get());
        context->Flush();
        while (context->GetData(done.Get(), nullptr, 0, 0) == S_FALSE) SwitchToThread();
        Give(i);
    }

    // A frame Chromium drew in memory (BGRA, rows of width * 4 bytes).
    void Software(const void *pixels, int width, int height) {
        const UINT i = Take();
        if (i == ipc::kTextures) {
            InterlockedIncrement64(&g_block->dropped);
            return;
        }
        D3D11_TEXTURE2D_DESC to{};
        texture[i]->GetDesc(&to);
        const D3D11_BOX box{0, 0, 0, std::min((UINT)width, to.Width), std::min((UINT)height, to.Height), 1};
        context->UpdateSubresource(texture[i].Get(), 0, &box, pixels, (UINT)width * 4, 0);
        context->Flush();
        InterlockedIncrement(&g_block->softwareFrames);
        Give(i);
    }
} g_handoff;

// Reads fields the parent writes under a sequence lock (protocol.h) into `copy`; false while it
// is writing or when it changed during the read.
template <typename F>
bool ReadLocked(volatile LONG *sequence, LONG *seen, F copy) {
    const LONG before = *sequence;
    if (before == *seen || (before & 1)) return false;
    MemoryBarrier();
    copy();
    MemoryBarrier();
    if (*sequence != before) return false;
    *seen = before;
    return true;
}

// A number in parsed JSON, which keeps whole numbers as integers; NaN for anything else.
double Number(CefRefPtr<CefDictionaryValue> d, const char *key) {
    switch (d->GetType(key)) {
    case VTYPE_INT: return d->GetInt(key);
    case VTYPE_DOUBLE: return d->GetDouble(key);
    default: return std::nan("");
    }
}

class Client : public CefClient,
               public CefRenderHandler,
               public CefAudioHandler,
               public CefDisplayHandler,
               public CefLifeSpanHandler,
               public CefLoadHandler,
               public CefRequestHandler,
               public CefResourceRequestHandler,
               public CefJSDialogHandler,
               public CefPermissionHandler {
public:
    explicit Client(std::string token) : token_(std::move(token)) {}

    CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
    CefRefPtr<CefAudioHandler> GetAudioHandler() override { return this; }
    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }

    // The page has loaded, its files and all: the frames from the next one on show it as it starts,
    // which is what its still is taken from (webhost.h Sight). A page that could not load counts too.
    void OnLoadEnd(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, int) override {
        if (frame->IsMain()) Loaded();
    }
    void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, ErrorCode, const CefString &, const CefString &) override {
        if (frame->IsMain()) Loaded();
    }
    static void Loaded() { InterlockedCompareExchange64(&g_block->loadedSequence, g_handoff.sequence + 1, 0); }
    CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
    CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
    CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }

    // The view: the parent's size in CSS pixels at its scale.
    void GetViewRect(CefRefPtr<CefBrowser>, CefRect &rect) override {
        rect = CefRect(0, 0, (int)std::lround(g_block->width / g_block->scale), (int)std::lround(g_block->height / g_block->scale));
    }
    bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo &info) override {
        CefRect r;
        GetViewRect(browser, r);
        info.device_scale_factor = g_block->scale;
        info.rect = info.available_rect = r;
        return true;
    }
    void OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList &, const void *buffer, int width, int height) override {
        if (type == PET_VIEW) g_handoff.Software(buffer, width, height);
    }
    void OnAcceleratedPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList &, const CefAcceleratedPaintInfo &info) override {
        if (type == PET_VIEW) g_handoff.Accelerated(info.shared_texture_handle);
    }

    // Sound: stereo at 48 kHz into the parent's ring, interleaved.
    bool GetAudioParameters(CefRefPtr<CefBrowser>, CefAudioParameters &p) override {
        p.channel_layout = CEF_CHANNEL_LAYOUT_STEREO;
        p.sample_rate = 48000;
        return true;
    }
    void OnAudioStreamStarted(CefRefPtr<CefBrowser>, const CefAudioParameters &p, int channels) override {
        channels_ = channels;
        InterlockedExchange(&g_block->audioChannels, ipc::kRingChannels);
        InterlockedExchange(&g_block->audioRate, p.sample_rate);
    }
    void OnAudioStreamPacket(CefRefPtr<CefBrowser>, const float **data, int frames, int64_t) override {
        if (channels_ <= 0 || frames <= 0) return;
        const LONG64 at = g_block->audioWritten;
        for (int i = 0; i < frames; ++i) {
            float *to = g_block->audio + ((at + i) % ipc::kRingFrames) * ipc::kRingChannels;
            to[0] = data[0][i];
            to[1] = data[channels_ > 1 ? 1 : 0][i];
        }
        InterlockedExchange64(&g_block->audioWritten, at + frames);
    }
    void OnAudioStreamStopped(CefRefPtr<CefBrowser>) override {}
    void OnAudioStreamError(CefRefPtr<CefBrowser>, const CefString &) override {}

    // The page's clickable regions, and that it listens to what plays, come as console lines that
    // start with this run's token (shim.js); everything else the page logs is dropped.
    bool OnConsoleMessage(CefRefPtr<CefBrowser>, cef_log_severity_t, const CefString &message, const CefString &, int) override {
        const std::string m = message.ToString();
        if (m == token_ + "listens") {
            InterlockedExchange(&g_block->listens, 1);
            return true;
        }
        const std::string stores = token_ + "storage ";
        if (m.compare(0, stores.size(), stores) == 0) {
            Store(m.substr(stores.size()));
            return true;
        }
        const std::string prefix = token_ + "regions ";
        if (m.compare(0, prefix.size(), prefix) != 0) return true;
        CefRefPtr<CefValue> v = CefParseJSON(m.substr(prefix.size()), JSON_PARSER_RFC);
        if (!v || v->GetType() != VTYPE_LIST) return true;
        CefRefPtr<CefListValue> list = v->GetList();
        ipc::Region regions[ipc::kMaxRegions];
        uint32_t n = 0;
        for (size_t i = 0; i < list->GetSize() && n < ipc::kMaxRegions; ++i) {
            CefRefPtr<CefDictionaryValue> r = list->GetDictionary(i);
            if (!r) continue;
            const double x = Number(r, "x"), y = Number(r, "y"), w = Number(r, "width"), h = Number(r, "height");
            if (std::isfinite(x) && std::isfinite(y) && std::isfinite(w) && std::isfinite(h) && w > 0 && h > 0)
                regions[n++] = {(float)x, (float)y, (float)w, (float)h};
        }
        InterlockedIncrement(&g_block->regionsSequence);
        g_block->regionCount = n;
        std::copy(regions, regions + n, g_block->regions);
        InterlockedIncrement(&g_block->regionsSequence);
        return true;
    }

    bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString &, const CefString &,
                       CefLifeSpanHandler::WindowOpenDisposition,
                       bool, const CefPopupFeatures &, CefWindowInfo &, CefRefPtr<CefClient> &, CefBrowserSettings &,
                       CefRefPtr<CefDictionaryValue> &, bool *) override {
        return true;  // no new windows
    }
    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
        browser_ = browser;
        InterlockedCompareExchange(&g_block->state, ipc::kBrowser, ipc::kStarting);
    }
    void OnBeforeClose(CefRefPtr<CefBrowser>) override {
        browser_ = nullptr;
        CefQuitMessageLoop();
    }

    // Only the wallpaper's own files, the library's files handed over for it, data: and blob: URLs load.
    CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>,
                                                                   bool, bool, const CefString &, bool &) override {
        return this;
    }
    ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request,
                                     CefRefPtr<CefCallback>) override {
        const std::string url = request->GetURL().ToString();
        for (const char *allowed : {"alwp://wallpaper/", "data:", "blob:", "file:///animelogon-files/"})
            if (url.compare(0, strlen(allowed), allowed) == 0) return RV_CONTINUE;
        return RV_CANCEL;
    }
    void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus status, int code, const CefString &) override {
        InterlockedIncrement(&g_block->gone);
        Error(L"the page's process ended (" + std::to_wstring((int)status) + L", " + std::to_wstring(code) + L")");
    }
    bool OnRenderProcessUnresponsive(CefRefPtr<CefBrowser>, CefRefPtr<CefUnresponsiveProcessCallback>) override {
        InterlockedIncrement(&g_block->unresponsive);
        return false;  // the parent decides what to do with a page that stopped
    }

    bool OnJSDialog(CefRefPtr<CefBrowser>, const CefString &, JSDialogType, const CefString &, const CefString &,
                    CefRefPtr<CefJSDialogCallback>, bool &suppress) override {
        suppress = true;
        return false;
    }
    bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser>, const CefString &, bool, CefRefPtr<CefJSDialogCallback> callback) override {
        callback->Continue(true, CefString());
        return true;
    }
    bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString &, uint32_t,
                                        CefRefPtr<CefMediaAccessCallback> callback) override {
        callback->Cancel();
        return true;
    }
    bool OnShowPermissionPrompt(CefRefPtr<CefBrowser>, uint64_t, const CefString &, uint32_t,
                                CefRefPtr<CefPermissionPromptCallback> callback) override {
        callback->Continue(CEF_PERMISSION_RESULT_DENY);
        return true;
    }

    CefRefPtr<CefBrowser> browser() const { return browser_; }

private:
    std::string token_;
    std::atomic<int> channels_{0};
    CefRefPtr<CefBrowser> browser_;
    IMPLEMENT_REFCOUNTING(Client);
};

CefRefPtr<Client> g_client;
// The frame rate the shim starts the page with: one the parent asks for before the first Tend is told.
LONG g_shimFps = 0;

// The parent's requests, every 8 ms on the main thread; the heartbeat about four times a second.
void Tend() {
    static ULONGLONG beat = 0;
    static LONG pointerSeen = 0, spectrumSeen = 0, paused = 0, fps = 0;
    static bool pressed = false;  // the left button, as the parent's pointer events have it
    static ULONGLONG spectrumAt = 0, givenAt = 0;
    // How long the parent may give no levels before the page hears silence instead: well over the
    // 31 ms between two it gives, so that silence never comes between them.
    constexpr ULONGLONG kSilenceAfterMs = 250;
    const ULONGLONG now = GetTickCount64();
    if (now - beat >= 250) {
        beat = now;
        InterlockedIncrement(&g_block->heartbeat);
    }
    CefRefPtr<CefBrowser> browser = g_client ? g_client->browser() : nullptr;
    if (g_block->stop) {
        if (browser) browser->GetHost()->CloseBrowser(true);
        else CefQuitMessageLoop();
        return;
    }
    if (browser) {
        CefRefPtr<CefBrowserHost> host = browser->GetHost();
        CefRefPtr<CefFrame> frame = browser->GetMainFrame();
        if (g_block->paused != paused) {
            paused = g_block->paused;
            frame->ExecuteJavaScript(paused ? "window.__animelogon_pause&&__animelogon_pause(true)"
                                            : "window.__animelogon_pause&&__animelogon_pause(false)", "", 0);
            host->WasHidden(paused != 0);
        }
        const LONG cap = std::clamp<LONG>((LONG)g_block->fps, 1, ipc::kMaxFps);
        if (cap != fps) {
            if (cap != (fps ? fps : g_shimFps)) frame->ExecuteJavaScript("window.__animelogon_fps&&__animelogon_fps(" + std::to_string(cap) + ")", "", 0);
            fps = cap;
            host->SetWindowlessFrameRate(cap);
        }
        // Pointer events in the order the parent wrote them; ones it wrote too long ago are lost.
        const LONG written = g_block->pointerWritten;
        if (written - pointerSeen > (LONG)ipc::kMaxPointer) pointerSeen = written - ipc::kMaxPointer;
        for (; pointerSeen < written; ++pointerSeen) {
            const ipc::Pointer p = const_cast<const ipc::Pointer &>(g_block->pointer[pointerSeen % ipc::kMaxPointer]);
            CefMouseEvent e;
            e.x = (int)std::lround(p.x);
            e.y = (int)std::lround(p.y);
            // The button held down goes with each event while it is, as a window's own mouse gives it:
            // Chromium has the page's `buttons` from it, which a drag looks at.
            if (p.kind == ipc::kDown) pressed = true;
            if (p.kind == ipc::kUp || p.kind == ipc::kLeave) pressed = false;
            e.modifiers = pressed ? EVENTFLAG_LEFT_MOUSE_BUTTON : 0;
            switch (p.kind) {
            case ipc::kMove: host->SendMouseMoveEvent(e, false); break;
            case ipc::kLeave: host->SendMouseMoveEvent(e, true); break;
            case ipc::kDown:
            case ipc::kUp: host->SendMouseClickEvent(e, MBT_LEFT, p.kind == ipc::kUp, 1); break;
            case ipc::kWheel:
                if (std::isfinite(p.delta)) host->SendMouseWheelEvent(e, 0, (int)std::lround(std::clamp(p.delta, -100.f, 100.f) * 120));
                break;
            }
        }
        // The audio levels at most every 31 ms. Wallpaper Engine calls a page's audio listener that
        // often whether anything plays or not, with zeros in silence, and pages count
        // on it: one that was never called can take it for music playing and draw nothing until it
        // is. So where the parent gives no levels (the stills drawn at import and on the desktop) or
        // has stopped giving them a while (a preview no longer looked at), a listening page hears
        // silence.
        float levels[ipc::kSpectrumBands];
        bool give = false;
        if (now - spectrumAt >= 31) {
            if (ReadLocked(&g_block->spectrumSequence, &spectrumSeen,
                           [&] { std::copy(g_block->spectrum, g_block->spectrum + ipc::kSpectrumBands, levels); })) {
                givenAt = now;
                give = !paused;  // a paused page hears nothing, as Wallpaper Engine's
            } else if (g_block->listens && !paused && now - givenAt >= kSilenceAfterMs) {
                std::fill(levels, levels + ipc::kSpectrumBands, 0.f);
                give = true;
            }
        }
        if (give) {
            spectrumAt = now;
            std::string js = "window.__animelogon_spectrum&&__animelogon_spectrum([";
            char number[24];
            for (uint32_t i = 0; i < ipc::kSpectrumBands; ++i) {
                // Not held under 1: Wallpaper Engine's go well above it in the treble (web::Hearing).
                const float v = std::isfinite(levels[i]) ? std::max(levels[i], 0.f) : 0.f;
                snprintf(number, sizeof(number), i ? ",%.4g" : "%.4g", v);
                js += number;
            }
            frame->ExecuteJavaScript(js + "])", "", 0);
        }
        // Properties the parent changed after the start (the first ones are in the shim).
        std::string json;
        if (ReadLocked(&g_block->propertiesSequence, &g_propertiesSeen, [&] {
                json.assign(g_block->properties, std::min<uint32_t>(g_block->propertiesBytes, ipc::kMaxProperties));
            })) {
            CefRefPtr<CefValue> v = CefParseJSON(json, JSON_PARSER_RFC);
            if (v && v->GetType() == VTYPE_DICTIONARY)
                frame->ExecuteJavaScript("window.__animelogon_properties&&__animelogon_properties(" +
                                             CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString() + ")", "", 0);
        }
        // What plays, once the page has loaded (the shim keeps the latest for a listener that comes
        // later). Its words are another program's: given as JSON written again, never as script.
        static LONG mediaSeen = 0;
        std::string media;
        if (g_block->loadedSequence && ReadLocked(&g_block->mediaSequence, &mediaSeen, [&] {
                media.assign(g_block->media, std::min<uint32_t>(g_block->mediaBytes, ipc::kMaxMedia));
            })) {
            CefRefPtr<CefValue> v = CefParseJSON(media, JSON_PARSER_RFC);
            if (v && v->GetType() == VTYPE_DICTIONARY)
                frame->ExecuteJavaScript("window.__animelogon_media&&__animelogon_media(" + CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString() + ")",
                                         "", 0);
        }
    }
    CefPostDelayedTask(TID_UI, CefCreateClosureTask(base::BindOnce(&Tend)), 8);
}

class App : public CefApp, public CefBrowserProcessHandler {
public:
    App(std::string page, std::string token, std::string script)
        : page_(std::move(page)), token_(std::move(token)), script_(std::move(script)) {}
    CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }

    void OnRegisterCustomSchemes(CefRawPtr<CefSchemeRegistrar> registrar) override {
        registrar->AddCustomScheme(animelogon::web::kScheme, CEF_SCHEME_OPTION_STANDARD | CEF_SCHEME_OPTION_SECURE |
                                                                 CEF_SCHEME_OPTION_CORS_ENABLED | CEF_SCHEME_OPTION_FETCH_ENABLED);
    }
    void OnBeforeCommandLineProcessing(const CefString &type, CefRefPtr<CefCommandLine> line) override {
        if (!type.empty()) return;
        line->AppendSwitchWithValue("autoplay-policy", "no-user-gesture-required");
        line->AppendSwitch("disable-background-timer-throttling");
        line->AppendSwitch("disable-renderer-backgrounding");
        line->AppendSwitch("disable-backgrounding-occluded-windows");
        line->AppendSwitch("disable-extensions");
        line->AppendSwitch("disable-component-update");
        line->AppendSwitch("no-default-browser-check");
        line->AppendSwitch("disable-sync");
        // The page's sound reaches only OnAudioStream*: Chromium starts handing it there only once it
        // notices the page is audible, a few hundred milliseconds in, and until then plays it on the
        // default device itself -- past the parent's volume, its sound switch and its giving way to
        // other programs, and cut off mid-sound. With every output fake, nothing of the page reaches
        // a device, and what it plays still comes to OnAudioStream*.
        line->AppendSwitch("disable-audio-output");
        // The graphics card the parent's textures are on, so that Chromium's frames are there too.
        char luid[40];
        snprintf(luid, sizeof(luid), "%ld,%lu", (long)g_block->adapter.HighPart, (unsigned long)g_block->adapter.LowPart);
        line->AppendSwitchWithValue("use-adapter-luid", luid);
        if (g_block->flags & ipc::kIgnoreGpuBlocklist) line->AppendSwitch("ignore-gpu-blocklist");
        // A page on alwp: may not open a file: URL, which is how a page written for Wallpaper Engine
        // opens what its file property names. With files handed over, that rule goes: every request
        // still passes OnBeforeResourceLoad, which lets through only the wallpaper's own files, the
        // files handed over, data: and blob:, and the container reaches no network and no disk.
        if (!g_files.empty()) line->AppendSwitch("disable-web-security");
    }
    void OnContextInitialized() override {
        CefRegisterSchemeHandlerFactory(animelogon::web::kScheme, animelogon::web::kHost,
                                        animelogon::web::Content(g_pak, page_, script_, g_files));
        // file: is served too, with only the files handed over: nothing of the disk.
        CefRegisterSchemeHandlerFactory("file", "", animelogon::web::LocalFiles(g_files));
        CefWindowInfo window;
        window.SetAsWindowless(nullptr);
        window.shared_texture_enabled = true;
        CefBrowserSettings settings;
        settings.windowless_frame_rate = std::clamp<int>(g_block->fps, 1, ipc::kMaxFps);
        settings.background_color = CefColorSetARGB(255, 0, 0, 0);
        g_client = new Client(token_);
        const std::string url = std::string(animelogon::web::kScheme) + "://" + animelogon::web::kHost + "/" + page_;
        if (!CefBrowserHost::CreateBrowser(window, g_client, url, settings, nullptr, nullptr)) {
            Error(L"the page could not be opened");
            InterlockedExchange(&g_block->state, ipc::kFailed);
        }
        Tend();
    }

private:
    std::string page_, token_, script_;
    IMPLEMENT_REFCOUNTING(App);
};

// A random word the shim puts before what it tells web.exe, so that an ordinary console line is
// never taken for it.
std::string Token() {
    unsigned char bytes[8]{};
    BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    char text[40];
    snprintf(text, sizeof(text), "animelogon-%02x%02x%02x%02x%02x%02x%02x%02x ", bytes[0], bytes[1], bytes[2], bytes[3], bytes[4],
             bytes[5], bytes[6], bytes[7]);
    return text;
}

// web.exe --warm, which the installer runs once after writing the runtime: every file beside this
// program is read through, and each library mapped as an executable image -- as Windows maps it to
// run it, but with nothing of it run (DONT_RESOLVE_DLL_REFERENCES: no entry point, no imports) --
// with every page of it touched. The first such mapping of libcef.dll is what is slow: in a
// virtual machine 8-10 s, against half a second for every later one, and the same in this process
// as in the sandbox's, while reading the file or mapping it as data does not make it quicker. Done
// here, it happens while installing rather than while the logon screen waits for the first web
// wallpaper. Nothing of Chromium starts, and the process ends.
int Warm() {
    wchar_t self[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!length || length >= MAX_PATH) return kBadArguments;
    const std::wstring dir(self, wcsrchr(self, L'\\'));
    std::vector<char> buffer(1 << 20);
    for (const std::wstring &d : {dir, dir + L"\\locales"}) {
        WIN32_FIND_DATAW fd;
        HANDLE found = FindFirstFileW((d + L"\\*").c_str(), &fd);
        if (found == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring name = fd.cFileName;
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const std::wstring path = d + L"\\" + name;
            HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (f != INVALID_HANDLE_VALUE) {
                DWORD got = 0;
                while (ReadFile(f, buffer.data(), (DWORD)buffer.size(), &got, nullptr) && got) {}
                CloseHandle(f);
            }
            if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".dll") == 0) {
                if (HMODULE m = LoadLibraryExW(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES)) {
                    const auto *base = reinterpret_cast<const volatile BYTE *>(m);
                    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(m);
                    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(reinterpret_cast<const BYTE *>(m) + dos->e_lfanew);
                    BYTE seen = 0;
                    for (DWORD at = 0; at < nt->OptionalHeader.SizeOfImage; at += 4096) seen ^= base[at];
                    (void)seen;
                    FreeLibrary(m);
                }
            }
        } while (FindNextFileW(found, &fd));
        FindClose(found);
    }
    return 0;
}

bool Sandboxed() {
    HANDLE token = nullptr;
    DWORD container = 0, restricted = 0, n = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    GetTokenInformation(token, TokenIsAppContainer, &container, sizeof(container), &n);
    GetTokenInformation(token, TokenHasRestrictions, &restricted, sizeof(restricted), &n);
    CloseHandle(token);
    return container && restricted;
}

// The properties the parent wrote before the start, for the shim; later changes go through Tend.
std::string StartingProperties() {
    std::string json;
    const LONG sequence = g_block->propertiesSequence;
    if (sequence & 1) return "{}";
    json.assign(g_block->properties, std::min<uint32_t>(g_block->propertiesBytes, ipc::kMaxProperties));
    g_propertiesSeen = sequence;
    return json;
}

// What the parent kept of the page's localStorage last time (Shim takes only what is a JSON object of
// strings from it).
std::string StartingStorage() {
    if (g_block->storageSequence != 0) return "{}";
    return std::string(g_block->storage, std::min<uint32_t>(g_block->storageBytes, ipc::kMaxStorage));
}

// The page's localStorage, whole, as shim.js sends it each time the page has changed it, for the
// parent to keep: only a JSON object that fits.
void Store(const std::string &json) {
    if (json.size() > ipc::kMaxStorage) {
        Error(L"the page stores more than it may; what it stores now is not kept");
        return;
    }
    CefRefPtr<CefValue> v = CefParseJSON(json, JSON_PARSER_RFC);
    if (!v || v->GetType() != VTYPE_DICTIONARY) return;
    InterlockedIncrement(&g_block->storageSequence);
    g_block->storageBytes = (uint32_t)json.size();
    memcpy(g_block->storage, json.data(), json.size());
    InterlockedIncrement(&g_block->storageSequence);
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    if (__argc == 2 && wcscmp(__wargv[1], L"--warm") == 0) return Warm();
    // Every process this program is runs in its parent's sandbox. Outside one nothing beside it is
    // loaded: the libcef.dll in another folder could be anyone's.
    if (!Sandboxed()) return kNotSandboxed;
    // Before anything in libcef.dll runs, in every process this program is.
    if (!animelogon::web::PipesUnderLocal()) return kNoChromium;
    CefMainArgs args(instance);
    CefRefPtr<CefCommandLine> line = CefCommandLine::CreateCommandLine();
    line->InitFromString(GetCommandLineW());
    const bool browserProcess = !line->HasSwitch("type");
    unsigned long long block = 0, pak = 0, texture0 = 0, texture1 = 0;
    std::string page, token, script;
    if (browserProcess) {
        if (sscanf_s(line->GetSwitchValue("al-block").ToString().c_str(), "%llu", &block) != 1 ||
            sscanf_s(line->GetSwitchValue("al-pak").ToString().c_str(), "%llu", &pak) != 1 ||
            sscanf_s(line->GetSwitchValue("al-textures").ToString().c_str(), "%llu,%llu", &texture0, &texture1) != 2 ||
            !line->HasSwitch("al-cache"))
            return kBadArguments;
        g_cache = line->GetSwitchValue("al-cache").ToWString();
        g_block = static_cast<ipc::Block *>(MapViewOfFile((HANDLE)block, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(ipc::Block)));
        if (!g_block || g_block->version != ipc::kVersion || !g_block->width || !g_block->height || g_block->width > 16384 ||
            g_block->height > 16384 || !std::isfinite(g_block->scale) || g_block->scale < .5f || g_block->scale > 4)
            return kBadBlock;
        page.assign(g_block->entry, strnlen(g_block->entry, sizeof(g_block->entry)));
        if (!animelogon::webpak::IsPath(page)) return kBadBlock;
        if (g_block->fileCount > ipc::kMaxFiles) return kBadBlock;
        for (uint32_t i = 0; i < g_block->fileCount; ++i) {
            const ipc::File &f = g_block->files[i];
            animelogon::web::PageFile file;
            file.name.assign(f.name, strnlen(f.name, sizeof(f.name)));
            file.handle = (HANDLE)(uintptr_t)f.handle;
            file.size = f.size;
            if (!animelogon::web::IsPageFileName(file.name)) return kBadBlock;
            g_files.push_back(file);
        }
        HANDLE textures[ipc::kTextures] = {(HANDLE)texture0, (HANDLE)texture1};
        if (!g_handoff.Open(g_block->adapter, textures)) {
            Error(L"the parent's graphics card or textures could not be opened");
            InterlockedExchange(&g_block->state, ipc::kFailed);
            return kNoDevice;
        }
        g_pak = (HANDLE)pak;
        token = Token();
        // The language as the parent wrote it, if it is one of Wallpaper Engine's names that it writes.
        std::string language(g_block->language, strnlen(g_block->language, sizeof(g_block->language)));
        if (language != "zh-chs" && language != "zh-cht" && language != "ja-jp") language = "en-us";
        g_shimFps = std::clamp<int>(g_block->fps, 1, ipc::kMaxFps);
        script = animelogon::web::Shim(StartingProperties(), token, g_shimFps, language, StartingStorage());
    }
    CefRefPtr<App> app(new App(page, token, script));
    const int code = CefExecuteProcess(args, app, nullptr);
    if (code >= 0) return code;  // a renderer, GPU or utility process that has finished
    if (!browserProcess) return kBadArguments;
    if (!animelogon::web::Ready(g_pak)) {
        Error(L"web.pak is not a web wallpaper pack");
        InterlockedExchange(&g_block->state, ipc::kFailed);
        return kNoPack;
    }

    CefSettings settings;
    settings.no_sandbox = true;
    settings.windowless_rendering_enabled = true;
    settings.multi_threaded_message_loop = false;
    settings.persist_session_cookies = false;
    // Nothing kept between runs: the profile is in memory (no cache_path), and the little Chromium
    // writes at all goes to the directory the parent gave and removes afterwards.
    CefString(&settings.root_cache_path) = g_cache;
    CefString(&settings.log_file) = g_cache + L"\\chromium.log";
    settings.log_severity = LOGSEVERITY_ERROR;
    const std::string locale(g_block->locale, strnlen(g_block->locale, sizeof(g_block->locale)));
    CefString(&settings.locale) = locale == "zh-CN" ? "zh-CN" : "en-US";
    settings.background_color = CefColorSetARGB(255, 0, 0, 0);
    if (!CefInitialize(args, settings, app, nullptr)) {
        Error(L"Chromium could not start");
        InterlockedExchange(&g_block->state, ipc::kFailed);
        return kNoChromium;
    }
    CefRunMessageLoop();
    g_client = nullptr;
    CefShutdown();
    return 0;
}
