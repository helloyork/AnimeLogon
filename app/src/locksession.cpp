#include "locksession.h"

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/gpu.h"
#include "animelogon/log.h"

// The logon screen's own pieces (overlay/src), as component_dev runs them too.
#include "componentlayer.h"
#include "press.h"
#include "themestep.h"

using Microsoft::WRL::ComPtr;

namespace app {

using namespace animelogon;

namespace {

// Seconds on the performance counter: the router's clock for a long press.
double Seconds() {
    static const double frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return (double)f.QuadPart;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / frequency;
}

uint64_t NowTicks() {
    FILETIME t{};
    GetSystemTimeAsFileTime(&t);
    return (uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime;
}

bool NodesTakeInput(const std::vector<alc::Node> &nodes) {
    for (const alc::Node &n : nodes) {
        for (const alc::Directive &d : n.directives)
            if (d.kind == alc::Directive::Kind::On || d.kind == alc::Directive::Kind::Bind) return true;
        if (NodesTakeInput(n.children) || NodesTakeInput(n.otherwise)) return true;
        for (const std::vector<alc::Node> &branch : n.branches)
            if (NodesTakeInput(branch)) return true;
    }
    return false;
}

// 64-bit FNV-1a over a frame and where it is, to tell a frame from the one given before it.
uint64_t Hash(const Picture &p, const RECT &where) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void *data, size_t size) {
        const uint8_t *b = static_cast<const uint8_t *>(data);
        for (size_t i = 0; i < size; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    mix(&where, sizeof(where));
    mix(&p.width, sizeof(p.width));
    mix(&p.height, sizeof(p.height));
    if (!p.bgra.empty()) mix(p.bgra.data(), p.bgra.size());
    return h;
}

}  // namespace

std::wstring StepTheme(const std::vector<std::wstring> &favorites, const std::vector<std::wstring> &library,
                       const std::wstring &current, bool forward) {
    return themestep::Next(themestep::Order(favorites, library), current, forward, [](const std::wstring &) { return true; });
}

bool TakesInput(const alc::Component &component) {
    return !component.keys.empty() || NodesTakeInput(component.markup) || alc::ReadsOf(component).pointer;
}

struct LockSession::Impl {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComponentLayer layer;
    press::Router router;
    std::vector<LivePlacement> placements;  // by the layer's index
    std::vector<size_t> all;                // every index, in the theme's order: the last on top

    // One display's part of the picture, which the components are drawn on as on a display of its
    // size: its place, a target of its size, and memory the frames are read back through.
    struct Slot {
        RECT rect{};
        ComPtr<ID3D11Texture2D> target, staging;
        ComPtr<ID3D11RenderTargetView> view;
        ComPtr<IDXGISurface> surface;
    };
    std::vector<Slot> slots;
    // The slot a press was held down on: its pixels are the router's while it is held, wherever the
    // pointer goes.
    std::optional<size_t> heldSlot;
    POINT last{};

    // The keys the components take, and whether one has gone to them this time.
    std::map<unsigned, press::Outcome> keys;
    bool keySpent = false;

    // The frame last given of each placement.
    std::map<std::wstring, uint64_t> sent;

    // The machine as given, and what the components asked of it, shown over it.
    data::Snapshot machine;
    std::optional<data::System> system;
    std::optional<data::Wallpaper> wallpaper;
    struct Played {
        std::wstring title, artist, app;
        data::MediaState was = data::MediaState::None;  // the machine's, when asked
        data::MediaState state = data::MediaState::None;
        double position = 0.0;
        uint64_t at = 0;
    };
    std::optional<Played> played;

    data::Snapshot Shown() const;
    void Show() { layer.SetData(Shown()); }
    // The slot (x, y) of the picture is on, and the point in its own pixels.
    std::optional<size_t> SlotAt(float x, float y, float *lx, float *ly) const;
    void Act(const press::Outcome &o, Answer *a);
    void ActEvents(Answer *a) {
        for (const press::Outcome &e : router.TakeEvents()) {
            Act(e, a);
            if (a->wake) return;
        }
    }
    void DoSystem(const alc::SystemAction &s);
    void DoMedia(const alc::MediaAction &m);
    void DoWallpaper(const alc::WallpaperAction &w);
    bool Draw(size_t index, Picture *out, RECT *where);
};

data::Snapshot LockSession::Impl::Shown() const {
    data::Snapshot s = machine;
    if (system) s.system = *system;
    if (wallpaper) s.wallpaper = *wallpaper;
    if (played) {
        s.media.state = played->state;
        s.media.position = played->position;
        s.media.at = played->at;
    }
    return s;
}

std::optional<size_t> LockSession::Impl::SlotAt(float x, float y, float *lx, float *ly) const {
    std::optional<size_t> found = heldSlot;
    for (size_t s = 0; !found && s < slots.size(); ++s) {
        const RECT &r = slots[s].rect;
        if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) found = s;
    }
    if (!found) return std::nullopt;
    *lx = x - (float)slots[*found].rect.left;
    *ly = y - (float)slots[*found].rect.top;
    return found;
}

void LockSession::Impl::DoSystem(const alc::SystemAction &a) {
    using What = alc::SystemAction::What;
    using How = alc::SystemAction::How;
    data::System s = system ? *system : machine.system;
    float *level = a.what == What::Volume ? &s.volume : a.what == What::Brightness ? &s.brightness : nullptr;
    if (a.what == What::Mute) s.mute = !s.mute;
    else if (level && *level >= 0.0f)
        *level = std::clamp(a.how == How::Set ? a.amount / 100.0f : *level + a.amount / 100.0f, 0.0f, 1.0f);
    system = s;
}

void LockSession::Impl::DoMedia(const alc::MediaAction &a) {
    using What = alc::MediaAction::What;
    const data::Media &m = machine.media;
    if (m.state == data::MediaState::None) return;  // nothing plays to show it on
    const data::Snapshot shown = Shown();
    const data::Media &now = shown.media;
    // Where playback is this moment, as the components work it out.
    const uint64_t ticks = NowTicks();
    double position = now.position;
    if (now.state == data::MediaState::Playing && now.at && ticks > now.at) position += (double)(ticks - now.at) / 1e7 * now.rate;
    if (now.duration > 0.0) position = std::min(position, now.duration);
    Played p{m.title, m.artist, m.app, m.state, now.state, position, ticks};
    switch (a.what) {
    case What::Toggle:
        p.state = now.state == data::MediaState::Playing ? data::MediaState::Paused : data::MediaState::Playing;
        break;
    case What::Play:
        p.state = data::MediaState::Playing;
        break;
    case What::Pause:
        p.state = data::MediaState::Paused;
        break;
    case What::Seek:
    case What::Progress: {
        const double to = alc::SeekTo(a, position, now.duration);
        if (to < 0.0) return;
        p.position = to;
        break;
    }
    default:
        return;  // another track: there is no knowing which, so nothing is shown
    }
    played = p;
}

void LockSession::Impl::DoWallpaper(const alc::WallpaperAction &a) {
    data::Wallpaper w = wallpaper ? *wallpaper : machine.wallpaper;
    if (w.volume < 0.0f) return;  // no music plays
    if (a.what == alc::WallpaperAction::What::Mute) {
        w.mute = !w.mute;
    } else {
        w.volume = std::clamp(a.set ? a.amount / 100.0f : w.volume + a.amount / 100.0f, 0.0f, 1.0f);
        w.mute = false;  // setting the music's level unmutes it, as on the lock screen
    }
    wallpaper = w;
}

void LockSession::Impl::Act(const press::Outcome &o, Answer *a) {
    if (o.wake) {
        router.Cancel();
        a->wake = true;
    } else if (!o.call.function.empty()) {
        // A function of the component's frontend script or its backend: neither runs in a preview.
    } else if (!o.action.empty()) {
        alc::SystemAction machineAction;
        alc::MediaAction media;
        alc::WallpaperAction wall;
        if (o.action == L"wake") {
            router.Cancel();
            a->wake = true;
        } else if (alc::ParseSystemAction(o.action, &machineAction)) {
            DoSystem(machineAction);
            Show();
        } else if (alc::ParseMediaAction(o.action, &media)) {
            DoMedia(media);
            Show();
        } else if (alc::ParseWallpaperAction(o.action, &wall)) {
            DoWallpaper(wall);
            Show();
        } else if (o.action == L"theme.next" || o.action == L"theme.previous") {
            a->themeStep += o.action == L"theme.next" ? 1 : -1;
        } else {
            layer.Turn(o.instance, o.action);
        }
    }
    layer.SetPointer(router);
}

bool LockSession::Impl::Draw(size_t index, Picture *out, RECT *where) {
    std::vector<std::pair<size_t, RECT>> drawn;  // each slot it drew on, and the box in the slot's pixels
    for (size_t s = 0; s < slots.size(); ++s) {
        Slot &slot = slots[s];
        const UINT sw = (UINT)(slot.rect.right - slot.rect.left), sh = (UINT)(slot.rect.bottom - slot.rect.top);
        const float clear[4]{0, 0, 0, 0};
        context->ClearRenderTargetView(slot.view.Get(), clear);
        if (!layer.Draw(slot.surface.Get(), sw, sh, s, {index}, 1.0f, true)) return false;
        D2D1_RECT_F reach{};
        if (!layer.Reach(index, s, &reach)) continue;
        const RECT box{std::clamp((LONG)std::floor(reach.left), 0L, (LONG)sw), std::clamp((LONG)std::floor(reach.top), 0L, (LONG)sh),
                       std::clamp((LONG)std::ceil(reach.right), 0L, (LONG)sw), std::clamp((LONG)std::ceil(reach.bottom), 0L, (LONG)sh)};
        if (box.right > box.left && box.bottom > box.top) drawn.emplace_back(s, box);
    }
    RECT covered{};
    for (const auto &[s, box] : drawn) {
        RECT placed = box;
        OffsetRect(&placed, slots[s].rect.left, slots[s].rect.top);
        UnionRect(&covered, &covered, &placed);
    }
    *where = covered;
    out->width = (UINT)(covered.right - covered.left);
    out->height = (UINT)(covered.bottom - covered.top);
    out->bgra.assign((size_t)out->width * out->height * 4, 0);
    for (const auto &[s, box] : drawn) {
        Slot &slot = slots[s];
        const D3D11_BOX from{(UINT)box.left, (UINT)box.top, 0, (UINT)box.right, (UINT)box.bottom, 1};
        context->CopySubresourceRegion(slot.staging.Get(), 0, 0, 0, 0, slot.target.Get(), 0, &from);
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context->Map(slot.staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
        const LONG x = box.left + slot.rect.left - covered.left, y0 = box.top + slot.rect.top - covered.top;
        const size_t row = (size_t)(box.right - box.left) * 4;
        for (LONG y = 0; y < box.bottom - box.top; ++y)
            memcpy(out->bgra.data() + ((size_t)(y0 + y) * out->width + x) * 4, (const uint8_t *)map.pData + (size_t)y * map.RowPitch, row);
        context->Unmap(slot.staging.Get(), 0);
    }
    return true;
}

LockSession::LockSession() : impl_(std::make_unique<Impl>()) {}
LockSession::~LockSession() = default;

bool LockSession::Open(std::vector<LivePlacement> placements, UINT width, UINT height, const std::vector<Screen> &screens,
                       const ClockStyle &style, const RegionalFormat &format, const std::wstring &user) {
    Impl &m = *impl_;
    if (!width || !height) return false;
    width_ = width;
    height_ = height;
    // On the graphics card the lock screen draws on (gpu.h), else Windows' default, else WARP.
    if (const ComPtr<IDXGIAdapter1> card = animelogon::gpu::ForThisPerson())
        D3D11CreateDevice(card.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                          D3D11_SDK_VERSION, m.device.ReleaseAndGetAddressOf(), nullptr, m.context.ReleaseAndGetAddressOf());
    for (D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
        if (m.device || SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                                    m.device.ReleaseAndGetAddressOf(), nullptr, m.context.ReleaseAndGetAddressOf())))
            break;
    if (!m.device || !m.layer.Init(m.device.Get())) return false;
    m.layer.SetSession(true, user);

    // The displays that show components, each a slot; one display is one slot of the whole picture.
    const RECT whole{0, 0, (LONG)width, (LONG)height};
    std::vector<RECT> parts;
    if (screens.empty()) parts.push_back(whole);
    for (const Screen &s : screens) {
        RECT r{};
        if (s.components && IntersectRect(&r, &s.rect, &whole)) parts.push_back(r);
    }
    for (const RECT &r : parts) {
        Impl::Slot slot;
        slot.rect = r;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = (UINT)(r.right - r.left);
        desc.Height = (UINT)(r.bottom - r.top);
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(m.device->CreateTexture2D(&desc, nullptr, &slot.target)) ||
            FAILED(m.device->CreateRenderTargetView(slot.target.Get(), nullptr, &slot.view)) || FAILED(slot.target.As(&slot.surface)))
            return false;
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(m.device->CreateTexture2D(&desc, nullptr, &slot.staging))) return false;
        m.slots.push_back(std::move(slot));
    }

    for (LivePlacement &p : placements) {
        size_t index = 0;
        if (!p.drawing || !m.layer.Add(p.drawing, style, format, &index, p.component)) {
            ALOG(L"lock preview: %s could not be set up -- shown as a picture", p.instance.c_str());
            continue;
        }
        if (p.store) m.layer.SetStore(p.component, *p.store);
        // No backend runs in a preview: its calls go nowhere, as when it is not there.
        m.layer.SetReady(p.component, false);
        for (const alc::KeyTake &k : p.drawing->component().keys) {
            press::Outcome o{false, k.action, index};
            if (k.action.empty()) {
                o.call.function = k.function;
                o.call.args = k.args;
                o.call.script = k.script;
            }
            m.keys.emplace(k.code, o);
        }
        m.all.push_back(index);
        if (m.placements.size() <= index) m.placements.resize(index + 1);
        m.placements[index] = std::move(p);
    }
    m.layer.SetPointer(m.router);
    m.layer.Tick();
    // Each drawn once: what can be pressed is where it was drawn.
    for (size_t i : m.all) {
        Picture unused;
        RECT where{};
        m.Draw(i, &unused, &where);
    }
    return true;
}

void LockSession::SetData(const data::Snapshot &now) {
    Impl &m = *impl_;
    // What plays changed under what the components asked of it: the machine's is shown again.
    if (m.played && (now.media.title != m.played->title || now.media.artist != m.played->artist || now.media.app != m.played->app ||
                     now.media.state != m.played->was))
        m.played.reset();
    m.machine = now;
    m.Show();
}

std::vector<unsigned> LockSession::Keys() const {
    std::vector<unsigned> out;
    for (const auto &[code, unused] : impl_->keys) out.push_back(code);
    return out;
}

LockSession::Answer LockSession::Pointer(Input input, Device device, float x, float y, int wheel) {
    Impl &m = *impl_;
    Answer a;
    const press::Device kind = device == Device::Pen ? press::Device::Pen : device == Device::Touch ? press::Device::Touch : press::Device::Mouse;
    if (input == Input::Cancel) {
        m.router.Cancel();
        m.heldSlot.reset();
        m.layer.SetPointerAt(std::nullopt, 0, 0, m.all, std::nullopt);
        m.layer.SetPointer(m.router);
        return a;
    }
    if (input == Input::Leave) {
        if (m.router.Holding()) return a;  // held down: the release ends it
        m.router.Hover({}, m.last);
        m.layer.SetPointerAt(std::nullopt, 0, 0, m.all, std::nullopt);
        m.ActEvents(&a);
        m.layer.SetPointer(m.router);
        return a;
    }
    float lx = 0, ly = 0;
    const std::optional<size_t> slot = m.SlotAt(x, y, &lx, &ly);
    const POINT at{(LONG)std::lround(lx), (LONG)std::lround(ly)};
    std::optional<press::Hit> hit;
    // As the logon screen does for each input: what the pointer is over and where it is for Pointer,
    // then what it came to.
    auto pointTo = [&] {
        m.last = at;
        m.router.Hover(slot ? m.layer.HoversAt(*slot, lx, ly, m.all) : std::vector<press::Hit>{}, at);
        m.layer.SetPointerAt(slot, lx, ly, m.all, m.router.HoldingInstance());
        m.ActEvents(&a);
    };
    if (slot) hit = m.layer.HitTest(*slot, lx, ly, m.all);
    if (!slot && input == Input::Down) {
        a.wake = true;
        return a;
    }
    switch (input) {
    case Input::Move:
        if (slot) pointTo();
        else if (!m.router.Holding()) {
            m.router.Hover({}, m.last);
            m.layer.SetPointerAt(std::nullopt, 0, 0, m.all, std::nullopt);
            m.ActEvents(&a);
        }
        if (!a.wake) m.Act(m.router.Move(kind, at, hit), &a);
        break;
    case Input::Down: {
        // A second pointer while one holds a button wakes the screen, as any press not taken does.
        if (m.router.Holding()) {
            m.router.Cancel();
            a.wake = true;
            break;
        }
        pointTo();  // what it touched is entered first, as on a web page
        if (a.wake) break;
        const RECT display{0, 0, m.slots[*slot].rect.right - m.slots[*slot].rect.left, m.slots[*slot].rect.bottom - m.slots[*slot].rect.top};
        const press::Outcome o = m.router.Down(kind, at, hit, display, Seconds());
        if (o.wake) {
            m.router.Cancel();
            a.wake = true;
            break;
        }
        a.took = true;
        m.heldSlot = slot;
        m.ActEvents(&a);  // its on:pointerdown first
        if (!a.wake) m.Act(o, &a);
        break;
    }
    case Input::Up: {
        const press::Outcome o = m.router.Up(kind, at, hit);
        m.heldSlot.reset();
        m.ActEvents(&a);  // the on:pointerup of what was pressed, before the press counts
        if (!a.wake) m.Act(o, &a);
        if (a.wake) break;
        // A lifted finger is over nothing; the mouse and a pen go on hovering where they are.
        if (kind == press::Device::Touch) {
            m.router.Hover({}, at);
            m.layer.SetPointerAt(std::nullopt, 0, 0, m.all, std::nullopt);
            m.ActEvents(&a);
        } else if (slot) {
            float hx = 0, hy = 0;
            const std::optional<size_t> over = m.SlotAt(x, y, &hx, &hy);
            m.router.Hover(over ? m.layer.HoversAt(*over, hx, hy, m.all) : std::vector<press::Hit>{}, at);
            m.layer.SetPointerAt(over, hx, hy, m.all, std::nullopt);
            m.ActEvents(&a);
        }
        break;
    }
    case Input::Wheel:
        m.Act(m.router.Wheel(hit, wheel), &a);
        break;
    default:
        break;
    }
    m.layer.SetPointer(m.router);
    return a;
}

LockSession::Answer LockSession::Key(unsigned vk) {
    Impl &m = *impl_;
    Answer a;
    const auto it = m.keys.find(vk);
    if (m.keySpent || it == m.keys.end()) {
        m.router.Cancel();
        a.wake = true;
        return a;
    }
    m.keySpent = true;
    a.took = true;
    m.Act(it->second, &a);
    return a;
}

LockSession::Answer LockSession::Tick() {
    Impl &m = *impl_;
    Answer a;
    m.Act(m.router.Tick(Seconds()), &a);  // a button held long enough does its long press
    m.layer.Tick();
    return a;
}

void LockSession::SetRates(const std::function<int(alc::Paused)> &rateFor) { impl_->layer.SetRates(rateFor); }

bool LockSession::Frame(const std::wstring &instance, Picture *out, RECT *where, bool *same, bool *moving, int *rate,
                        std::vector<SkinView::Glass> *glasses) {
    Impl &m = *impl_;
    size_t index = m.placements.size();
    for (size_t i : m.all)
        if (m.placements[i].instance == instance) index = i;
    if (index == m.placements.size() || !m.Draw(index, out, where)) return false;
    const uint64_t h = Hash(*out, *where);
    const auto it = m.sent.find(instance);
    *same = it != m.sent.end() && it->second == h;
    m.sent[instance] = h;
    *moving = m.layer.Moving(index);
    *rate = m.layer.Rate(index);
    if (glasses) {
        glasses->clear();
        for (size_t s = 0; s < m.slots.size(); ++s)
            for (SkinView::Glass g : m.layer.Glasses(index, s)) {
                const float x = (float)m.slots[s].rect.left, y = (float)m.slots[s].rect.top;
                g.area.rect = D2D1::RectF(g.area.rect.left + x, g.area.rect.top + y, g.area.rect.right + x, g.area.rect.bottom + y);
                glasses->push_back(std::move(g));
            }
    }
    return true;
}

}  // namespace app
