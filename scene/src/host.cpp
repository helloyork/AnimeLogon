#include "animelogon/scenehost.h"
#include "protocol.h"
#include "liveupdates.h"
#include "sdrlight.h"
#include <aclapi.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <sddl.h>
#include <userenv.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cmath>
#include <mutex>
#include <system_error>
#include <thread>
#include "animelogon/bitmap.h"
#include "animelogon/data.h"
#include "animelogon/gpu.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/sandbox.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
using Microsoft::WRL::ComPtr;
namespace animelogon::scene {
namespace {
// What the renderer may use of the mappings and textures it is given (sandbox.h).
std::wstring Access() { return sandbox::SharedSddl(); }
bool Fail(std::wstring *why, const std::wstring &s) { if (why) *why = s; return false; }
HANDLE ReadOnly(HANDLE source) {
    HANDLE h = nullptr;
    DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(), &h, FILE_MAP_READ, TRUE, 0);
    return h;
}
std::wstring Path(const std::wstring &dir, const std::wstring &name) {
    std::wstring s = dir + L"\\" + name; std::replace(s.begin(), s.end(), L'/', L'\\'); return s;
}
template <size_t N> uint32_t IndexOf(const wchar_t *const (&words)[N], const std::wstring &word) {
    for (size_t i = 0; i < N; ++i) if (word == words[i]) return (uint32_t)i;
    return 0;
}
float Fraction(double v) { return std::isfinite(v) ? (float)std::clamp(v, -1.0, 1.0) : -1.f; }
// Between two increments of `sequence`, so the child never reads half of an update.
void WriteInputs(ipc::Command &c, const Inputs &in) {
    const auto &d = in.data;
    c.time = std::isfinite(d.time) ? std::max(0.0, d.time) : 0;
    c.day = (float)std::clamp(std::isfinite(d.day) ? d.day : 0, 0.0, 1.0);
    c.wake = (float)std::clamp(std::isfinite(d.wake) ? d.wake : 0, 0.0, 1.0);
    c.battery = Fraction(d.battery); c.progress = Fraction(d.progress);
    const auto levels = [](const std::array<double, 4> &from, float *to) {
        for (size_t i = 0; i < 4; ++i) to[i] = (float)std::clamp(std::isfinite(from[i]) ? from[i] : 0, 0.0, 1.0);
    };
    levels(d.audio, c.audio);
    for (size_t k = 0; k < d.audioSmoothed.size(); ++k) levels(d.audioSmoothed[k], c.audioSmoothed[k]);
    c.month = (uint32_t)std::clamp(d.month, 1, 12);
    c.batteryState = IndexOf(ipc::kBatteryStates, d.batteryState);
    c.powerSource = IndexOf(ipc::kPowerSources, d.powerSource);
    c.mediaState = IndexOf(ipc::kMediaStates, d.mediaState);
    c.fit = (uint32_t)in.framing.fit;
    c.focusX = in.framing.focus.x; c.focusY = in.framing.focus.y;
    c.displayCount = (uint32_t)std::min(in.framing.displays.size(), std::size(c.displays));
    for (uint32_t i = 0; i < c.displayCount; ++i) {
        const scenegraph::Area &a = in.framing.displays[i];
        c.displays[i][0] = (float)a.left; c.displays[i][1] = (float)a.top; c.displays[i][2] = (float)a.right; c.displays[i][3] = (float)a.bottom;
    }
    std::string text;
    for (const std::wstring &id : in.pieces) text += ToUtf8(id) + "\n";
    c.piecesBytes = text.size() <= sizeof(c.pieces) ? (uint32_t)text.size() : 0;
    memcpy(c.pieces, text.data(), c.piecesBytes);
    text.clear();
    for (const auto &[k, v] : in.values) text += ToUtf8(k) + "=" + ToUtf8(v) + "\n";
    c.valuesBytes = (uint32_t)std::min(text.size(), sizeof(c.values));
    memcpy(c.values, text.data(), c.valuesBytes);
}
}
struct Host::State {
    HANDLE commandMap = nullptr, inputMap = nullptr, statusMap = nullptr;
    HANDLE outputHandle = nullptr, videoHandle = nullptr;
    std::vector<HANDLE> given;  // the read-only handles the child inherits, open until it has
    unsigned long long memoryLimit = 0;
    sandbox::Process child;
    ipc::Command *command = nullptr;
    ipc::Status *status = nullptr;
    ipc::UpdateSection *updates = nullptr;
    size_t capacity = 0;
    int width = 0, height = 0;
    // Options::light: the frames are half floats, and how far their light goes; brought within SDR white for a still
    // of one, by `sdr`, made the first time.
    double light = 0;
    std::unique_ptr<SdrLight> sdr;
    // A row of pixels of a frame or a piece, as the shared texture has them, as B G R A bytes.
    void Take(const uint8_t *from, uint8_t *to, size_t pixels) {
        if (!(light > 0)) { memcpy(to, from, pixels * 4); return; }
        if (!sdr) sdr = std::make_unique<SdrLight>(light);
        sdr->Row(reinterpret_cast<const uint16_t *>(from), to, pixels);
    }
    bool importing = false, received = false;
    bool measures = false;  // scene.exe times a trial of its own before it draws (Tier::calibrated false)
    LONG frame = 0, shown = 0;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> shared, copy, video;
    ComPtr<IDXGIKeyedMutex> mutex, videoMutex;
    ComPtr<ID3D11ShaderResourceView> view;
    // The pieces of the frame in `copy`. Outside what each reaches it is nothing, whatever was there before.
    struct Piece {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        ComPtr<ID3D11RenderTargetView> target;
        RECT reach{};
    };
    size_t room = 0, pieces = 0;
    Piece piece[kMaxPieces];
    // A frame on the side (Host::Sketch): the sequence its inputs were written as, whose frames are never shown, 0 for
    // none yet; whether it is still to come; and its parts on their way to the processor, with those that are there.
    struct Side {
        ComPtr<ID3D11Texture2D> texture;
        RECT reach{};
    };
    LONG side = 0;
    bool sketching = false;
    std::vector<Side> sides;
    std::vector<std::vector<uint8_t>> sketched;
    size_t taking = 0;  // the one being taken
    LONG row = 0;       // and how many of its rows have been
    // Copies the frame in the shared texture, and its pieces, to where the processor can read them.
    bool TakeSide(const PieceLayout &layout) {
        const PiecesDrawn drawn = room ? status->pieces : PiecesDrawn{};
        const size_t count = std::min(drawn.count, room);
        D3D11_TEXTURE2D_DESC d{}; copy->GetDesc(&d);
        d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        sides.clear();
        for (size_t i = 0; i <= count; ++i) {
            Side one;
            one.reach = {0, 0, width, height};
            if (i) one.reach = {std::clamp<LONG>(drawn.reach[i - 1].left, 0, width), std::clamp<LONG>(drawn.reach[i - 1].top, 0, height),
                                std::clamp<LONG>(drawn.reach[i - 1].right, 0, width), std::clamp<LONG>(drawn.reach[i - 1].bottom, 0, height)};
            const RECT &r = one.reach;
            if (r.right > r.left && r.bottom > r.top) {
                d.Width = (UINT)(r.right - r.left); d.Height = (UINT)(r.bottom - r.top);
                if (FAILED(device->CreateTexture2D(&d, nullptr, &one.texture))) { sides.clear(); return false; }
                const POINT at = room ? layout.At(i) : POINT{};
                const D3D11_BOX box{(UINT)(at.x + r.left), (UINT)(at.y + r.top), 0, (UINT)(at.x + r.right), (UINT)(at.y + r.bottom), 1};
                context->CopySubresourceRegion(one.texture.Get(), 0, 0, 0, 0, shared.Get(), 0, &box);
            }
            sides.push_back(std::move(one));
        }
        context->Flush();
        return true;
    }
    bool MakePiece(Piece *p) {
        D3D11_TEXTURE2D_DESC d{}; copy->GetDesc(&d);
        if (FAILED(device->CreateTexture2D(&d, nullptr, &p->texture)) || FAILED(device->CreateShaderResourceView(p->texture.Get(), nullptr, &p->view)) ||
            FAILED(device->CreateRenderTargetView(p->texture.Get(), nullptr, &p->target))) { *p = {}; return false; }
        const float nothing[4]{};
        context->ClearRenderTargetView(p->target.Get(), nothing);
        return true;
    }
    ~State() {
        if (command) InterlockedExchange(&command->stop, 1);
        child.End(200);
        if (command) UnmapViewOfFile(command);
        if (status) UnmapViewOfFile(status);
        if (updates) UnmapViewOfFile(updates);
        for (HANDLE h : {commandMap, inputMap, statusMap, outputHandle, videoHandle}) if (h) CloseHandle(h);
        Inherited();
    }
    void Inherited() {
        for (HANDLE h : given) if (h) CloseHandle(h);
        given.clear();
    }
    // scene.exe runs from here on.
    void Arrived() {
        ALOG(L"scene: AppContainer child %lu, no capabilities, private desktop, job limit %llu MiB", child.id(), memoryLimit >> 20);
        Inherited();
    }
    // `placeholders` zeros follow the handles on scene.exe's command line, for the handles a run
    // that needs fewer leaves out (a Lottie drawing has no shared textures).
    bool Spawn(const std::vector<HANDLE> &handles, std::wstring *why, size_t placeholders = 0, bool aside = false) {
        memoryLimit = updates ? ipc::kLiveMemory : RendererMemoryLimit(width, height, room, measures, importing, light > 0);
        sandbox::Options o;
        o.program = paths::ModuleDir() + L"scene.exe";
        for (HANDLE h : handles) o.arguments += (o.arguments.empty() ? L"" : L" ") + std::to_wstring(reinterpret_cast<uintptr_t>(h));
        for (size_t i = 0; i < placeholders; ++i) o.arguments += L" 0";
        o.inherit = handles;
        o.memory = memoryLimit;
        o.profile = L"AnimeLogon.Scene";
        o.displayName = L"AnimeLogon Scene";
        o.description = L"Isolated scene renderer";
        o.stationPrefix = L"AnimeLogonScene";
        o.desktopPrefix = L"Renderer";
        o.aside = aside;
        if (!child.Start(o, why)) return false;
        if (!aside) Arrived();
        return true;
    }
};
uint64_t RendererMemoryLimit(int width, int height, size_t room, bool measures, bool importing, bool halfFloats) {
    // The allowance for the scene: its pictures, effects and particles, which whoever made the scene chooses, and up to a
    // 4K display the frames it is asked for. Importing holds the package's pictures, their decoded pixels and the
    // textures at once.
    constexpr uint64_t kMiB = 1024 * 1024;
    const uint64_t scene = (importing ? 2048 : 1024) * kMiB;
    // On a larger canvas, room besides for the frames, whose size the displays choose: the shared texture of the frame and
    // its pieces, the video input, the canvas drawn on with a piece and what is under it, a group's or an effect's
    // picture, and while it times a trial a frame of that as well -- each four bytes a pixel beyond a 4K display's, or
    // eight for a scene with highlights drawn in half floats. The allowance for what the scene itself chooses stays
    // as it is.
    const uint64_t pixels = (uint64_t)std::max(0, width) * (uint64_t)std::max(0, height), k4K = 3840ull * 2160;
    if (pixels <= k4K) return scene;
    const uint64_t surfaces = (1 + room) + 1 + 4 + (measures ? 1 + room : 0);
    return scene + (pixels - k4K) * (halfFloats ? 8 : 4) * surfaces;
}
Host::Host() = default;
Host::~Host() { Stop(); }
void Host::Stop() {
    if (s_ && s_->child.Arriving()) {
        try {
            std::thread([s = std::move(s_)]() mutable { s.reset(); }).detach();
        } catch (const std::system_error &) {
            // No thread to be had: it has been waited for here.
        }
    }
    s_.reset();
}
Host::Arrival Host::Arrive(std::wstring *why) {
    if (!s_) return Arrival::Failed;
    if (!s_->child.Arriving()) return s_->child.process() ? Arrival::Here : Arrival::Failed;
    switch (s_->child.Arrive(why)) {
    case sandbox::Process::Arrival::Waiting: return Arrival::Waiting;
    case sandbox::Process::Arrival::Failed: return Arrival::Failed;
    default: break;
    }
    s_->Arrived();
    return Arrival::Here;
}
bool Host::Start(ID3D11Device *device, const Files &files, int width, int height, const Options &options, std::wstring *why) {
    const bool importing = options.importing;
    const Tier &tier = options.tier;
    Stop();
    if (!device || width <= 0 || height <= 0 || width > 16384 || height > 16384 || (uint64_t)width * height > 64 * 1024 * 1024) return Fail(why, L"invalid scene canvas");
    const size_t room = PiecesFor(width, height, options.room);
    auto input = options.live ? std::vector<uint8_t>() : scenegraph::Pack(files);
    if (!options.live && (input.empty() || (!importing && input.size() > scenegraph::kMaxStoredBytes))) return Fail(why, L"the scene is too large");
    const size_t inputBytes = options.live ? sizeof(ipc::UpdateSection) : input.size();
    auto s = std::make_unique<State>(); s->device = device; device->GetImmediateContext(&s->context);
    s->width = width; s->height = height; s->importing = importing; s->room = room; s->measures = !tier.calibrated;
    s->light = !options.live && std::isfinite(options.light) && options.light > 0 ? std::max(1.0, options.light) : 0;
    ComPtr<IDXGIDevice> dxgi; ComPtr<IDXGIAdapter> adapter; DXGI_ADAPTER_DESC ad{};
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&ad))) return Fail(why, L"cannot identify the scene adapter");
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Access().c_str(), SDDL_REVISION_1, &sd, nullptr)) return Fail(why, L"cannot protect scene IPC");
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, TRUE};
    s->capacity = sizeof(ipc::Status) + (importing ? scenegraph::kMaxStoredBytes : 0);
    s->commandMap = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(ipc::Command), nullptr);
    s->inputMap = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, (DWORD)inputBytes, nullptr);
    s->statusMap = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, (DWORD)s->capacity, nullptr);
    if (s->commandMap) s->command = static_cast<ipc::Command *>(MapViewOfFile(s->commandMap, FILE_MAP_WRITE, 0, 0, sizeof(ipc::Command)));
    if (s->statusMap) s->status = static_cast<ipc::Status *>(MapViewOfFile(s->statusMap, FILE_MAP_ALL_ACCESS, 0, 0, s->capacity));
    void *p = s->inputMap ? MapViewOfFile(s->inputMap, FILE_MAP_WRITE, 0, 0, inputBytes) : nullptr;
    bool ok = s->command && s->status && p;
    // A new section is all zeros: no update written yet.
    if (p && options.live) s->updates = static_cast<ipc::UpdateSection *>(p);
    else if (p) { memcpy(p, input.data(), input.size()); UnmapViewOfFile(p); std::vector<uint8_t>().swap(input); }
    if (ok) {
        *s->command = ipc::Command{}; *s->status = ipc::Status{};
        s->command->adapter = ad.AdapterLuid; s->command->width = width; s->command->height = height;
        s->command->inputBytes = (uint32_t)inputBytes; s->command->outputBytes = (uint32_t)s->capacity;
        s->command->importing = options.live ? ipc::kLiveScene : importing ? ipc::kImportScene : 0;
        s->command->quality = (uint32_t)options.quality; s->command->room = (uint32_t)room;
        s->command->videoMemory = (uint32_t)std::clamp(options.videoMemory, 0, kVideoMemoryMax);
        s->command->particles = (uint32_t)std::clamp(options.particles, kParticlesMin, kParticlesMax);
        s->command->calibrated = tier.calibrated;
        s->command->startFps = tier.fps == 0 || tier.fps == 30 ? tier.fps : 60;
        s->command->startScale = std::isfinite(tier.scale) ? std::clamp(tier.scale,.5f,1.f) : 1.f;
        WriteInputs(*s->command, options.initial);
    }
    const PieceLayout layout(width, height, room);
    // The frame's is half floats for a scene whose highlights are shown (Options::light), which scene.exe draws into
    // as it finds it; the video's is always eight bits.
    auto texture = [&](ComPtr<ID3D11Texture2D> &t, ComPtr<IDXGIKeyedMutex> &mutex, HANDLE *h, DWORD access, int64_t w, int64_t high,
                       DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM) {
        D3D11_TEXTURE2D_DESC d{}; d.Width = (UINT)w; d.Height = (UINT)high; d.MipLevels = d.ArraySize = 1;
        d.Format = format; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        ComPtr<IDXGIResource1> resource;
        return SUCCEEDED(device->CreateTexture2D(&d, nullptr, &t)) && SUCCEEDED(t.As(&resource)) &&
            SUCCEEDED(resource->CreateSharedHandle(&sa, access, nullptr, h)) && SUCCEEDED(t.As(&mutex));
    };
    ok = ok && texture(s->shared, s->mutex, &s->outputHandle, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, layout.TextureWidth(), layout.TextureHeight(),
                       s->light > 0 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM) &&
               (options.live || texture(s->video, s->videoMutex, &s->videoHandle, DXGI_SHARED_RESOURCE_READ, width, height));
    if (ok) {
        D3D11_TEXTURE2D_DESC d{}; s->shared->GetDesc(&d); d.MiscFlags = 0; d.Width = (UINT)width; d.Height = (UINT)height;
        ok = SUCCEEDED(device->CreateTexture2D(&d, nullptr, &s->copy)) && SUCCEEDED(device->CreateShaderResourceView(s->copy.Get(), nullptr, &s->view));
    }
    LocalFree(sd);
    s->given = {ReadOnly(s->commandMap), ReadOnly(s->inputMap)};
    if (ok && s->given[0] && s->given[1]) {
        std::vector<HANDLE> handles{s->given[0], s->given[1], s->statusMap, s->outputHandle};
        if (!options.live) handles.push_back(s->videoHandle);
        ok = s->Spawn(handles, why, options.live ? 1 : 0, options.aside);
    }
    else { ok = false; Fail(why, L"cannot create scene IPC or textures"); }
    if (!ok) return false;
    s_ = std::move(s); return true;
}
LONG Host::SetRunning(bool running, const Inputs &in, float fps, bool redraw) {
    if (!s_) return 0;
    auto &c = *s_->command;
    if (s_->sketching) return c.sequence;
    InterlockedIncrement(&c.sequence);
    WriteInputs(c, in);
    c.fps = std::isfinite(fps) ? std::clamp(fps, 1.f, (float)kRenderFpsMax) : 60.f;
    InterlockedIncrement(&c.sequence);
    InterlockedExchange(&c.running, running ? 1 : 0);
    InterlockedExchange(&c.redraw, redraw ? 1 : 0);
    return c.sequence;
}
LONG Host::FrameSequence() const { return s_ ? s_->frame : 0; }
bool Host::Sketch(const Inputs &in) {
    if (!Ready() || s_->sketching || !s_->sides.empty()) return false;
    auto &c = *s_->command;
    InterlockedIncrement(&c.sequence);
    WriteInputs(c, in);
    InterlockedIncrement(&c.sequence);
    // A scene at rest draws one frame for it; one that is running draws it as its next.
    InterlockedExchange(&c.redraw, 1);
    s_->side = c.sequence; s_->sketching = true;
    return true;
}
Host::Sketched Host::TakeSketch(std::vector<std::vector<uint8_t>> *parts) {
    if (!s_) return Sketched::None;
    auto &s = *s_;
    if (s.sketching) return Sketched::Waiting;
    if (s.sides.empty()) return Sketched::None;
    auto &side = s.sides[s.taking];
    const RECT &r = side.reach;
    if (s.sketched.size() == s.taking) s.sketched.emplace_back((size_t)s.width * s.height * 4);
    if (side.texture) {
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr = s.context->Map(side.texture.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return Sketched::Waiting;
        if (FAILED(hr)) { DropSketch(); return Sketched::None; }
        const size_t line = (size_t)(r.right - r.left) * 4;
        // 8 MB are copied in two or three milliseconds; a frame of half floats, brought within SDR white, a quarter of
        // that in as long.
        const size_t most = s.light > 0 ? (2u << 20) : (8u << 20);
        for (size_t taken = 0; s.row < r.bottom - r.top && taken < most; ++s.row, taken += line)
            s.Take((const uint8_t *)m.pData + (size_t)s.row * m.RowPitch, s.sketched.back().data() + ((size_t)(r.top + s.row) * s.width + r.left) * 4,
                   (size_t)(r.right - r.left));
        s.context->Unmap(side.texture.Get(), 0);
        if (s.row < r.bottom - r.top) return Sketched::Waiting;
        side.texture.Reset();
    }
    s.row = 0;
    if (++s.taking < s.sides.size()) return Sketched::Waiting;
    *parts = std::move(s.sketched);
    DropSketch();
    return Sketched::Here;
}
void Host::DropSketch() {
    if (!s_) return;
    // Its sequence stays: a frame of it may still come, and is not to be shown.
    s_->sketching = false; s_->sides.clear(); s_->sketched.clear(); s_->taking = 0; s_->row = 0;
}
bool Host::Poll() {
    if (!s_ || s_->mutex->AcquireSync(1, 0) != S_OK) return false;
    auto &s = *s_;
    const PieceLayout layout(s.width, s.height, s.room);
    if (s.side && s.status->sequence == s.side) {
        if (s.sketching && !s.TakeSide(layout)) DropSketch();
        s.sketching = false;
        s.mutex->ReleaseSync(0); return false;
    }
    if (!s.room) s.context->CopyResource(s.copy.Get(), s.shared.Get());
    else {
        // Read once, and held to what there is: the child can write anything there.
        const PiecesDrawn drawn = s.status->pieces;
        size_t count = std::min(drawn.count, s.room);
        for (size_t i = 0; i < count; ++i) if (!s.piece[i].texture && !s.MakePiece(&s.piece[i])) {
            // Never a frame without what belongs over it: the one before stays.
            s.mutex->ReleaseSync(0); return false;
        }
        const auto take = [&](size_t part, const RECT &r, ID3D11Texture2D *to) {
            const POINT at = layout.At(part);
            const D3D11_BOX box{(UINT)(at.x + r.left), (UINT)(at.y + r.top), 0, (UINT)(at.x + r.right), (UINT)(at.y + r.bottom), 1};
            s.context->CopySubresourceRegion(to, 0, (UINT)r.left, (UINT)r.top, 0, s.shared.Get(), 0, &box);
        };
        take(0, {0, 0, s.width, s.height}, s.copy.Get());
        for (size_t i = 0; i < count; ++i) {
            const RECT r{std::clamp<LONG>(drawn.reach[i].left, 0, s.width), std::clamp<LONG>(drawn.reach[i].top, 0, s.height),
                         std::clamp<LONG>(drawn.reach[i].right, 0, s.width), std::clamp<LONG>(drawn.reach[i].bottom, 0, s.height)};
            const bool any = r.right > r.left && r.bottom > r.top;
            const RECT &was = s.piece[i].reach;
            const bool had = was.right > was.left;
            if (had && !(any && r.left <= was.left && r.top <= was.top && r.right >= was.right && r.bottom >= was.bottom)) {
                const float nothing[4]{};
                s.context->ClearRenderTargetView(s.piece[i].target.Get(), nothing);
            }
            if (any) take(i + 1, r, s.piece[i].texture.Get());
            s.piece[i].reach = any ? r : RECT{};
        }
        s.pieces = count;
    }
    s.context->Flush();
    s.frame = s.status->sequence; s.shown = s.status->shown;
    s.mutex->ReleaseSync(0); s.received = true; return true;
}
bool Host::Ready() const { return s_ && s_->received && s_->status->state == 2; }
bool Host::Failed(std::wstring *why) const {
    if (!s_) { Fail(why, L"renderer is unavailable"); return true; }
    if (s_->child.Arriving()) return false;
    if (!s_->child.process()) { Fail(why, L"renderer could not start"); return true; }
    // Its exit code is known as soon as it is being ended; the process itself is over only once each of
    // its threads has run to its end, which on a busy PC takes seconds.
    DWORD code = STILL_ACTIVE;
    const bool gone =
        (GetExitCodeProcess(s_->child.process(), &code) && code != STILL_ACTIVE) || WaitForSingleObject(s_->child.process(), 0) == WAIT_OBJECT_0;
    // A renderer that gives up writes why into the status, which stays mapped here after it has gone, and
    // then returns: what it said goes before its exit code, which says only that it gave up. Read after
    // the exit code, so that one that said it and went in between is not taken for one that said nothing.
    // The text is written before the state (main.cpp fail), and copied before it is used.
    std::wstring said;
    if (s_->status->state < 0) {
        said = ChildText(s_->status->error, std::size(s_->status->error));
        if (said.empty()) said = L"renderer rejected the scene";
    } else if (gone) {
        // Gone without a word: ended from outside, crashed, or out of memory before it could say.
        said = Format(L"renderer exited (0x%08X)", code);
    } else {
        return false;
    }
    // Memory refused at the job's limit fails whatever wanted it, under whatever name.
    const unsigned long long peak = s_->child.PeakMemory(), limit = s_->memoryLimit;
    if (limit && peak + limit / 32 >= limit) said += Format(L" (at its memory limit: %llu of %llu MiB)", peak >> 20, limit >> 20);
    Fail(why, said);
    return true;
}
ID3D11ShaderResourceView *Host::View() const { return s_ && s_->received ? s_->view.Get() : nullptr; }
size_t Host::Pieces() const { return s_ && s_->received ? s_->pieces : 0; }
ID3D11ShaderResourceView *Host::Piece(size_t i, RECT *reach) const {
    if (i >= Pieces()) return nullptr;
    if (reach) *reach = s_->piece[i].reach;
    return s_->piece[i].view.Get();
}
int Host::width() const { return s_ ? s_->width : 0; }
int Host::height() const { return s_ ? s_->height : 0; }
bool Host::Normalized(Files *files, std::wstring *why) const {
    if (!Ready() || !s_->importing) return Fail(why, L"scene import has not finished");
    const size_t n = s_->status->normalizedBytes;
    if (n > s_->capacity - sizeof(ipc::Status)) return Fail(why, L"renderer returned too many bytes");
    // Copy before parsing: an untrusted child must never race a bounds check on shared data.
    const auto *p = reinterpret_cast<const uint8_t *>(s_->status) + sizeof(ipc::Status);
    const std::vector<uint8_t> snapshot(p, p + n);
    return scenegraph::Unpack(snapshot.data(), snapshot.size(), files, why);
}
std::vector<uint8_t> Host::Bitmap(std::wstring *why, size_t part) const {
    if (!s_ || !s_->received || part > s_->pieces) { Fail(why, L"no scene frame"); return {}; }
    ID3D11Texture2D *const from = part ? s_->piece[part - 1].texture.Get() : s_->copy.Get();
    D3D11_TEXTURE2D_DESC d{}; s_->copy->GetDesc(&d); d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> t;
    if (FAILED(s_->device->CreateTexture2D(&d, nullptr, &t))) return {};
    s_->context->CopyResource(t.Get(), from);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(s_->context->Map(t.Get(), 0, D3D11_MAP_READ, 0, &m))) return {};
    std::vector<uint8_t> pixels((size_t)s_->width * s_->height * 4);
    for (int y = 0; y < s_->height; ++y) s_->Take((uint8_t *)m.pData + (size_t)y * m.RowPitch, pixels.data() + (size_t)y * s_->width * 4, (size_t)s_->width);
    s_->context->Unmap(t.Get(), 0);
    return part ? bitmap::BuildPiece(s_->width, s_->height, pixels.data(), pixels.size()) : bitmap::Build(s_->width, s_->height, pixels.data(), pixels.size());
}
float Host::Milliseconds() const { return s_ ? s_->status->milliseconds : 0; }
bool Host::Profile(Tier *tier) const {
    if (!Ready()) return false;
    const float fps = s_->status->fps, scale = s_->status->scale;
    if ((fps != 0 && fps != 30 && fps != 60) || !std::isfinite(scale) || scale < .5f || scale > 1) return false;
    *tier = {true,(int)fps,scale}; return true;
}
uint64_t Host::TextureBytes() const { return s_ ? s_->status->textureBytes : 0; }
DWORD Host::ProcessId() const { return s_ ? s_->child.id() : 0; }
unsigned long long Host::PeakMemory() const { return s_ ? s_->child.PeakMemory() : 0; }
unsigned long long Host::MemoryLimit() const { return s_ ? s_->memoryLimit : 0; }
ipc::UpdateSection *Host::Updates() const { return s_ ? s_->updates : nullptr; }
const ipc::Status *Host::Said() const { return s_ ? s_->status : nullptr; }
LONG Host::ShownUpdate() const { return s_ ? s_->shown : 0; }
bool Host::UpdateVideo(const std::function<void(ID3D11Texture2D *)> &draw) {
    if (!s_ || !s_->videoMutex || s_->videoMutex->AcquireSync(0, 0) != S_OK) return false;
    draw(s_->video.Get()); s_->context->Flush();
    InterlockedIncrement(&s_->command->videoSequence);
    return s_->videoMutex->ReleaseSync(1) == S_OK;
}
bool ReadLottieFiles(const Files &files, LottieFrames *out, std::wstring *why) {
    LottieFrames f;
    size_t count = 0;
    while (count < alc::kMaxFrames && scenegraph::Find(files, L"frames/" + std::to_wstring(count) + L".bmp")) ++count;
    const File *delays = scenegraph::Find(files, L"frames.txt"), *segments = scenegraph::Find(files, L"segments.txt");
    if (!count || files.size() != count + (delays ? 1 : 0) + (segments ? 1 : 0) || (count > 1) != (delays != nullptr) ||
        (segments && count < 2))
        return Fail(why, L"the renderer gave back other files than a Lottie animation's frames");
    for (size_t i = 0; i < count; ++i) {
        const File *frame = scenegraph::Find(files, L"frames/" + std::to_wstring(i) + L".bmp");
        int w = 0, h = 0;
        if (!bitmap::ReadSize(frame->bytes.data(), frame->bytes.size(), frame->bytes.size(), &w, &h) || w > alc::kMaxImageSide ||
            h > alc::kMaxImageSide || (i && (w != f.frames.front().width || h != f.frames.front().height)))
            return Fail(why, L"the renderer gave back a Lottie frame that is not a canonical bitmap of the others' size");
        image::Picture p;
        p.width = w;
        p.height = h;
        p.bgra.assign(frame->bytes.begin() + bitmap::kHeaderBytes, frame->bytes.end());
        // Held to premultiplied whatever the file says, as the logon screen holds it.
        for (size_t at = 0; at + 3 < p.bgra.size(); at += 4)
            for (int c = 0; c < 3; ++c) p.bgra[at + c] = std::min(p.bgra[at + c], p.bgra[at + 3]);
        f.frames.push_back(std::move(p));
    }
    if (delays && (!alc::ParseDelays(std::string_view((const char *)delays->bytes.data(), delays->bytes.size()), &f.delays) ||
                   f.delays.size() != count))
        return Fail(why, L"the renderer gave back times that do not fit the Lottie frames");
    if (segments && !alc::ParseSegments(std::string_view((const char *)segments->bytes.data(), segments->bytes.size()), count, &f.segments))
        return Fail(why, L"the renderer gave back parts that do not fit the Lottie frames");
    *out = std::move(f);
    return true;
}
bool BakeLottie(const std::vector<uint8_t> &json, int side, LottieFrames *out, std::wstring *why) {
    *out = LottieFrames();
    if (json.empty() || json.size() > scenegraph::kMaxLottieBytes || side < 1 || side > alc::kMaxImageSide)
        return Fail(why, L"the Lottie file is empty or too large");
    const auto input = scenegraph::Pack({{L"lottie.json", json}});
    if (input.empty()) return Fail(why, L"the Lottie file is too large");
    Host::State s;
    s.importing = true;  // the larger memory limit: every frame is held at once
    // Room for every pixel the frames may have, their bitmaps' headers, their times and parts.
    s.capacity = sizeof(ipc::Status) + alc::kMaxAnimatedPixels * 4 + alc::kMaxFrames * (bitmap::kHeaderBytes + 64) + 64 * 1024;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Access().c_str(), SDDL_REVISION_1, &sd, nullptr)) return Fail(why, L"cannot protect scene IPC");
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, TRUE};
    s.commandMap = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(ipc::Command), nullptr);
    s.inputMap = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, (DWORD)input.size(), nullptr);
    s.statusMap = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, (DWORD)s.capacity, nullptr);
    LocalFree(sd);
    if (s.commandMap) s.command = static_cast<ipc::Command *>(MapViewOfFile(s.commandMap, FILE_MAP_WRITE, 0, 0, sizeof(ipc::Command)));
    if (s.statusMap) s.status = static_cast<ipc::Status *>(MapViewOfFile(s.statusMap, FILE_MAP_ALL_ACCESS, 0, 0, s.capacity));
    void *p = s.inputMap ? MapViewOfFile(s.inputMap, FILE_MAP_WRITE, 0, 0, input.size()) : nullptr;
    if (!s.command || !s.status || !p) {
        if (p) UnmapViewOfFile(p);
        return Fail(why, L"cannot create scene IPC");
    }
    memcpy(p, input.data(), input.size());
    UnmapViewOfFile(p);
    *s.command = ipc::Command{};
    *s.status = ipc::Status{};
    s.command->width = s.command->height = (uint32_t)side;
    s.command->inputBytes = (uint32_t)input.size();
    s.command->outputBytes = (uint32_t)s.capacity;
    s.command->importing = ipc::kBakeLottie;
    HANDLE command = ReadOnly(s.commandMap), data = ReadOnly(s.inputMap);
    std::wstring failure;
    const bool spawned = command && data && s.Spawn({command, data, s.statusMap}, &failure, 2);
    if (command) CloseHandle(command);
    if (data) CloseHandle(data);
    if (!spawned) return Fail(why, failure.empty() ? L"cannot create scene IPC" : failure);
    // Until it says it is done or failed, or ends without saying.
    const ULONGLONG deadline = GetTickCount64() + kBakeSeconds * 1000ull;
    while (s.status->state == 0) {
        if (WaitForSingleObject(s.child.process(), 20) == WAIT_OBJECT_0 && s.status->state == 0) {
            DWORD code = 0;
            GetExitCodeProcess(s.child.process(), &code);
            return Fail(why, Format(L"the renderer ended while drawing the Lottie animation (0x%08X)", code));
        }
        if (GetTickCount64() > deadline) return Fail(why, L"the renderer took too long drawing the Lottie animation");
    }
    if (s.status->state < 0) {
        const std::wstring error = ChildText(s.status->error, std::size(s.status->error));
        return Fail(why, error.empty() ? L"the renderer could not draw the Lottie animation" : error);
    }
    const size_t n = s.status->normalizedBytes;
    if (n > s.capacity - sizeof(ipc::Status)) return Fail(why, L"renderer returned too many bytes");
    // Copied before reading: an untrusted child must never race a bounds check on shared data.
    const auto *at = reinterpret_cast<const uint8_t *>(s.status) + sizeof(ipc::Status);
    const std::vector<uint8_t> snapshot(at, at + n);
    Files files;
    return scenegraph::Unpack(snapshot.data(), snapshot.size(), &files, why) && ReadLottieFiles(files, out, why);
}
bool Device(ComPtr<ID3D11Device> *out, std::wstring *why) {
    const HRESULT hr = gpu::DeviceForThisPerson(false, out->ReleaseAndGetAddressOf());
    return SUCCEEDED(hr) || Fail(why, Format(L"no hardware scene device (0x%08X)", hr));
}
bool LoadFiles(const std::wstring &dir, bool trusted, Files *files, scenegraph::Document *document, std::wstring *why) {
    Files out;
    auto read = [&](const std::wstring &name, size_t limit) {
        const std::wstring path = Path(dir, name);
        File f{name, {}};
        if (trusted && !secure::IsTrusted(path, why)) return false;
        if (!secure::ReadFileBytes(path, &f.bytes, limit)) return Fail(why, name + L" cannot be read");
        out.push_back(std::move(f)); return true;
    };
    if (!read(L"scene.xml", scenegraph::kMaxTextBytes) ||
        !scenegraph::Parse(std::string_view((const char *)out.front().bytes.data(), out.front().bytes.size()), scenegraph::Mode::Stored, document, why))
        return false;
    size_t total = out.front().bytes.size();
    for (const auto &name : scenegraph::LibraryFiles(*document)) {
        if (name == L"video.mp4" || scenegraph::IsSoundFile(name)) continue;
        const auto ext = name.substr(name.find_last_of(L'.'));
        const size_t limit = ext == L".hlsl" ? scenegraph::kMaxShaderBytes : ext == L".dxbc" ? scenegraph::kMaxCompiledBytes :
            ext == L".json" ? scenegraph::kMaxLottieBytes : ext == L".rig" ? rig::kMaxBytes : scenegraph::kMaxStoredBytes;
        if (!read(name, limit)) return false;
        if ((total += out.back().bytes.size()) > scenegraph::kMaxStoredBytes) return Fail(why, L"scene files exceed the size limit");
    }
    *files = std::move(out); return true;
}
bool LoadWithValues(const std::wstring &dir, const scenegraph::Values &values, Files *files, scenegraph::Document *document,
                    std::wstring *why) {
    Files out;
    scenegraph::Document stored, baked;
    if (!LoadFiles(dir, true, &out, &stored, why) || !scenegraph::Bake(stored, values, &baked, why)) return false;
    const std::string xml = scenegraph::Write(baked);
    for (auto &f : out) if (f.name == L"scene.xml") f.bytes.assign(xml.begin(), xml.end());
    AddChosenPictures(stored, values, &out);
    *files = std::move(out);
    if (document) *document = std::move(stored);
    return true;
}
void AddChosenPictures(const scenegraph::Document &doc, const scenegraph::Values &values, Files *files) {
    for (const auto &setting : doc.settings) {
        if (!setting.image) continue;
        const auto it = values.find(setting.base.id);
        if (it == values.end() || it->second == setting.base.fallback || !scenegraph::Accepts(doc, setting.base.id, it->second)) continue;
        std::vector<uint8_t> bytes;
        int w = 0, h = 0;
        if (!secure::ReadFileBytes(WallpaperImagePath(it->second), &bytes, (size_t)bitmap::kHeaderBytes + 8192ull * 8192 * 4) ||
            bytes.size() < bitmap::kHeaderBytes || !bitmap::ReadSize(bytes.data(), bytes.size(), bytes.size(), &w, &h)) {
            ALOG(L"scene: the picture chosen for %s is not in the library; the scene's own shows", setting.base.id.c_str());
            continue;
        }
        files->push_back({scenegraph::ChosenName(setting.base.id), std::move(bytes)});
    }
}

void SetData(scenegraph::Inputs *in, const data::Snapshot &snapshot, uint64_t now) {
    SYSTEMTIME local{}; GetLocalTime(&local);
    in->day = (local.wHour*3600.0 + local.wMinute*60.0 + local.wSecond + local.wMilliseconds/1000.0) / 86400.0;
    in->month = local.wMonth;
    data::Context context; context.snapshot = &snapshot; context.now = now;
    double v = 0;
    in->battery = data::FractionOf(L"battery.level", context, &v) ? v : -1;
    in->progress = data::FractionOf(L"media.progress", context, &v) ? v : -1;
    in->batteryState = data::StateOf(L"battery.state", context, local);
    in->powerSource = data::StateOf(L"power.source", context, local);
    in->mediaState = data::StateOf(L"media.state", context, local);
}
}  // namespace animelogon::scene
