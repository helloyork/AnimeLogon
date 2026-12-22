#include "effects.h"
#include <windows.h>
#include <psapi.h>
#include <algorithm>
#include <cmath>
#include <dxgi1_3.h>
#include <list>
#include "animelogon/text.h"
// The effects' shaders (shaders/effects*.hlsl), compiled when the program is built.
#include "scene_effects_blur.h"
#include "scene_effects_down.h"
#include "scene_effects_effect.h"
#include "scene_effects_effectmix.h"
#include "scene_effects_maskcopy.h"
#include "scene_effects_prefilter.h"
#include "scene_effects_rays.h"
#include "scene_effects_sides.h"
#include "scene_effects_vs.h"
#include "scene_effects_water.h"
#include "scene_effects_watermix.h"
using Microsoft::WRL::ComPtr;
namespace animelogon::scene {
namespace sg = scenegraph;
namespace {

// The built-in effects in the order the shader numbers them.
const wchar_t *const kKinds[] = {L"bend", L"breathe", L"wave", L"rings", L"flow", L"pan", L"jitter", L"glow", L"rays",
                                 L"sheen", L"flicker", L"grade", L"tint", L"blur", L"haze", L"split", L"grain", L"water"};
enum Kind { kBend, kBreathe, kWave, kRings, kFlow, kPan, kJitter, kGlow, kRays, kSheen, kFlicker, kGrade, kTint, kBlur, kHaze, kSplit, kGrain, kWater };

struct Constants {
    float size[4]{}, box[4]{}, p0[4]{}, p1[4]{}, tint[4]{}, maskRect[4]{1, 1, 0, 0}, lowSize[4]{}, level[4]{1, 0, 0, 0};
    float time = 0, kind = 0, extend = 0, seed = 0;
    float moved[4]{}, moved2[4]{}, room[4]{};
};

bool Fail(std::wstring *why, const std::wstring &s) { if (why) *why = s; return false; }
int KindOf(const std::wstring &type) {
    for (int i = 0; i < (int)std::size(kKinds); ++i) if (type == kKinds[i]) return i;
    return -1;
}
std::array<float, 4> Get(const sg::PlacedEffect &pe, const wchar_t *name) {
    const auto it = pe.values.find(name);
    return it == pe.values.end() ? std::array<float, 4>{} : it->second;
}
void Put(float *to, std::initializer_list<float> v) { std::copy(v.begin(), v.end(), to); }
}  // namespace

ShaderConstants ShaderInputs(const sg::Inputs &data, double time, int width, int height,
                             const std::map<std::wstring, std::array<float, 4>> &values, const std::wstring &prefix) {
    ShaderConstants c;
    c.time = (float)time; c.resolution[0] = (float)width; c.resolution[1] = (float)height; c.day = (float)data.day;
    c.battery = (float)data.battery; c.progress = (float)data.progress; c.wake = (float)data.wake;
    c.playing = data.mediaState == L"playing" ? 2.f : data.mediaState == L"paused" ? 1.f : 0.f;
    for (int i = 0; i < 4; ++i) c.audio[i] = (float)data.audio[i];
    c.month = (float)data.month;
    for (const auto &[k, v] : values) {
        if (k.size() <= prefix.size() || k.compare(0, prefix.size(), prefix)) continue;
        wchar_t *end = nullptr;
        const unsigned long n = wcstoul(k.c_str() + prefix.size(), &end, 10);
        if (end && !*end && n < 16) std::copy(v.begin(), v.end(), c.param[n]);
    }
    return c;
}

bool Surface::Fit(ID3D11Device *device, int w, int h, bool room, DXGI_FORMAT pixels) {
    const int tw = Side(w, room), th = Side(h, room);
    if (texture && width == tw && height == th && format == pixels) return true;
    *this = Surface{};
    D3D11_TEXTURE2D_DESC d{};
    d.Width = tw; d.Height = th; d.MipLevels = d.ArraySize = 1;
    d.Format = pixels; d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &texture)) || FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)) ||
        FAILED(device->CreateRenderTargetView(texture.Get(), nullptr, &target))) {
        *this = Surface{};
        return false;
    }
    // A new texture holds whatever was in its memory before. The pixels past the part in use stay so, and reading the
    // last one in use reads the next as well, at no weight: half floats that are no numbers come through even that,
    // and a blur then spreads them.
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    const float nothing[4]{};
    context->ClearRenderTargetView(target.Get(), nothing);
    width = tw; height = th;
    format = pixels;
    return true;
}

struct EffectChain::State {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> effect, water, effectMix, waterMix, prefilter, down, blur, rays, sides, maskCopy;
    ComPtr<ID3D11Buffer> constants, scene;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> opaque, faded;  // faded: as much of it over what is there as the blend factor says
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11ShaderResourceView> white;
    Surface reaching;  // what Sides makes
    static constexpr DXGI_FORMAT kStencil = DXGI_FORMAT_D24_UNORM_S8_UINT;
    static constexpr DXGI_FORMAT kFine = DXGI_FORMAT_R16G16B16A16_FLOAT;  // with more than 256 steps a colour
    // The colour pictures: eight bits, or for a scene with highlights half floats (SetFine).
    DXGI_FORMAT colour = DXGI_FORMAT_B8G8R8A8_UNORM;
    static constexpr DXGI_FORMAT kMask = DXGI_FORMAT_R8_UNORM;
    static constexpr uint64_t Each(DXGI_FORMAT format) { return format == kFine ? 8 : format == kMask ? 1 : 4; }  // bytes a pixel
    // Offscreen pictures kept between frames by their size (Surface::Fit): the low-resolution ones effects work in,
    // taken during one effect and given back after it (busy), those borrowed until they are returned, those kept by a
    // KeptSurface, and the stencils bent layers are drawn with. One of exactly the size asked for is taken, never a
    // larger one, so that what is drawn does not depend on what was drawn before. One that nothing has used for kKept
    // frames goes: soon, as a size that has moved on leaves a set of large pictures behind, but not at once, as two
    // sizes can take turns within a frame or two.
    struct Pooled {
        Surface surface;
        ComPtr<ID3D11DepthStencilView> stencil;
        bool busy = false, borrowed = false, kept = false;
        bool past = false;  // of the size a kept picture had before it got another, and not used since
        bool exact = false;  // of a box's very size, which seldom comes back once it has changed
        uint64_t used = 0;
        bool Free() const { return !busy && !borrowed && !kept; }
        uint64_t Bytes() const { return (uint64_t)surface.width * surface.height * Each(surface.format); }
    };
    std::list<Pooled> pool;
    uint64_t frames = 0;
    static constexpr uint64_t kKept = 8;
    // How many bytes of pictures that have had their day stay when another is made. The pictures of a bent layer with a
    // glow on a 4K display are 70 MB each: the sets of three sizes following one another within kKept frames would be
    // more than scene.exe may hold.
    uint64_t spare = 0;
    uint64_t released = 0;  // how many bytes have been let go of since the driver was last asked for them (Clear)

    // Lets go of pictures nothing holds, the longest unused first. Of those that have had their day -- of a size a kept
    // picture had until now, or not used in the frame before -- as many stay as take `spare`. The others this frame is
    // still to use, as the frame before did: made anew each time a size changes they would cost more than they free,
    // since the driver goes on keeping the memory of what is let go of. `Others` and `All` let go of those too, and
    // `All` of what this frame is done with.
    enum class Reach { Past, Others, All };
    uint64_t Discard(Reach reach) {
        const auto idle = [&](const Pooled &p) {
            if (!p.Free() || (p.used == frames && reach != Reach::All)) return false;
            return reach != Reach::Past || p.past || p.exact || p.used + 1 < frames;
        };
        uint64_t bytes = 0, gone = 0;
        for (const Pooled &p : pool) if (idle(p)) bytes += p.Bytes();
        while (bytes > (reach == Reach::Past ? spare : 0)) {
            auto oldest = pool.end();
            for (auto it = pool.begin(); it != pool.end(); ++it)
                if (idle(*it) && (oldest == pool.end() || it->used < oldest->used)) oldest = it;
            bytes -= oldest->Bytes();
            gone += oldest->Bytes();
            pool.erase(oldest);
        }
        released += gone;
        return gone;
    }
    // The most memory the job this process is in lets it hold, which its pictures count towards; 0 without a limit.
    uint64_t limit = 0;
    void ReadLimit() {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION job{};
        if (QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &job, sizeof(job), nullptr) &&
            (job.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_PROCESS_MEMORY)) limit = job.ProcessMemoryLimit;
    }
    // Whether `bytes` more come near that limit. It must not be reached: not only is a picture refused there, the card
    // can be lost, and the driver's own threads can end the process for want of a page.
    bool Short(uint64_t bytes) const {
        PROCESS_MEMORY_COUNTERS memory{};
        return limit && K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)) && memory.PagefileUsage + bytes > limit / 16 * 14;
    }
    // What has been let go of takes its memory until the card is done with the frames that used it. Waits for that, so
    // that what is made next does not come on top of it.
    void Settle() {
        const D3D11_QUERY_DESC event{D3D11_QUERY_EVENT, 0};
        ComPtr<ID3D11Query> done;
        if (FAILED(device->CreateQuery(&event, &done))) { context->Flush(); return; }
        context->End(done.Get());
        context->Flush();
        const ULONGLONG since = GetTickCount64();
        while (context->GetData(done.Get(), nullptr, 0, 0) == S_FALSE && GetTickCount64() - since < 1500) Sleep(0);
    }
    // Lets go of more, and has the driver give up the memory it keeps of what went before. Only for want of room: the
    // driver leaves it to threads that run when all else rests, which on a busy PC can take seconds, and a lock screen
    // gives a scene up that shows nothing new for two.
    void Clear(Reach reach) {
        Discard(reach);
        if (!released) return;
        released = 0;
        Settle();
        ComPtr<IDXGIDevice3> dxgi;
        if (SUCCEEDED(device.As(&dxgi))) dxgi->Trim();
    }
    bool Make(Pooled *p, int w, int h, DXGI_FORMAT format) {
        if (format != kStencil) return p->surface.Fit(device.Get(), w, h, false, format);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = (UINT)w; d.Height = (UINT)h; d.MipLevels = d.ArraySize = 1;
        d.Format = format; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &p->surface.texture)) ||
            FAILED(device->CreateDepthStencilView(p->surface.texture.Get(), nullptr, &p->stencil))) { p->surface = Surface{}; return false; }
        p->surface.width = w; p->surface.height = h;
        p->surface.format = format;
        return true;
    }
    // One whose texture is exactly w x h, the one there is or a new one.
    Pooled *Exactly(int w, int h, DXGI_FORMAT format) {
        for (auto &p : pool)
            if (p.Free() && p.surface.format == format && p.surface.width == w && p.surface.height == h) {
                p.used = frames;
                p.past = false;
                return &p;
            }
        if (const uint64_t gone = Discard(Reach::Past); gone && gone >= spare / 4) Settle();
        // Where a frame by itself takes nearly all there is, what its layers so far have done with goes as well. The next
        // frame makes it again, which is slow, but the scene goes on.
        const uint64_t more = (uint64_t)w * h * Each(format);
        if (Short(more)) Clear(Reach::Others);
        if (Short(more)) Clear(Reach::All);
        pool.emplace_back();
        Pooled *p = &pool.back();
        p->used = frames;
        p->busy = true;  // not to be discarded
        bool made = Make(p, w, h, format);
        if (!made) {
            // There is no room: without everything that could be made again there may be.
            Clear(Reach::All);
            made = Make(p, w, h, format);
        }
        p->busy = false;
        if (!made) { pool.pop_back(); return nullptr; }
        return p;
    }
    Pooled *Roomy(int w, int h, bool fine) { return Exactly(Surface::Side(w, true), Surface::Side(h, true), fine ? kFine : colour); }
    Surface *Take(int w, int h, bool fine = false) {
        Pooled *p = Roomy(w, h, fine);
        if (!p) return nullptr;
        p->busy = true;
        return &p->surface;
    }
    // A picture of the box alone, and its mask, for authors' shaders, which read them at their own uv.
    Surface *TakeExactly(int w, int h) {
        Pooled *p = Exactly(w, h, colour);
        if (!p) return nullptr;
        p->busy = p->exact = true;
        return &p->surface;
    }
    Surface *Borrow(int w, int h, bool mask) {
        Pooled *p = Exactly(Surface::Side(w, true), Surface::Side(h, true), mask ? kMask : colour);
        if (!p) return nullptr;
        p->borrowed = true;
        return &p->surface;
    }
    void Return(Surface *surface) {
        for (auto &p : pool) if (&p.surface == surface) p.borrowed = false;
    }
    // A kept picture let go of stays for kKept frames from now, unless its room is needed: that, and what it was worked
    // on with, are of a size that has gone by.
    void Release(Surface *surface) {
        for (auto &p : pool)
            if (&p.surface == surface) p.kept = false, p.used = frames ? frames - 1 : 0;
        for (auto &p : pool)
            if (p.Free() && p.used < frames && p.surface.width == surface->width && p.surface.height == surface->height) p.past = true;
    }
    void Pass(ID3D11PixelShader *shader, const Constants &c, const Surface &target, int w, int h,
              ID3D11ShaderResourceView *t0, ID3D11ShaderResourceView *t1, ID3D11ShaderResourceView *t2, ID3D11ShaderResourceView *t3 = nullptr) {
        context->UpdateSubresource(constants.Get(), 0, nullptr, &c, 0, 0);
        const D3D11_VIEWPORT vp{0, 0, (float)w, (float)h, 0, 1};
        Draw(shader, constants.Get(), target, vp, t0, t1, t2, t3);
    }
    void Draw(ID3D11PixelShader *shader, ID3D11Buffer *cb, const Surface &target, const D3D11_VIEWPORT &vp,
              ID3D11ShaderResourceView *t0, ID3D11ShaderResourceView *t1, ID3D11ShaderResourceView *t2, ID3D11ShaderResourceView *t3 = nullptr, float mix = 1) {
        context->RSSetViewports(1, &vp);
        context->RSSetState(raster.Get());
        ID3D11RenderTargetView *rtv = target.target.Get();
        context->OMSetRenderTargets(1, &rtv, nullptr);
        const float factor[4]{mix, mix, mix, mix};
        context->OMSetBlendState(mix < 1 ? faded.Get() : opaque.Get(), factor, 0xFFFFFFFF);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->PSSetShader(shader, nullptr, 0);
        context->PSSetConstantBuffers(0, 1, &cb);
        ID3D11SamplerState *s = sampler.Get();
        context->PSSetSamplers(0, 1, &s);
        ID3D11ShaderResourceView *views[4]{t0, t1, t2, t3};
        context->PSSetShaderResources(0, 4, views);
        context->Draw(3, 0);
        ID3D11ShaderResourceView *none[4]{};
        context->PSSetShaderResources(0, 4, none);
        ID3D11RenderTargetView *noTarget = nullptr;
        context->OMSetRenderTargets(1, &noTarget, nullptr);
    }
    static void Low(Constants *c, const Surface &level, int w, int h) {
        Put(c->lowSize, {(float)w, (float)h, 1.f / level.width, 1.f / level.height});
    }

    // Blurs, glows and rays: the picture brought down to `soft` (or lower still for a wide blur,
    // where it looks the same) and worked on there. Leaves the result in *out, `factor` picture
    // pixels to each of its own.
    bool Reduce(Constants c, int kind, int w, int h, const Surface &in, const MaskView *mask, int soft, double sigma,
                Surface **out, int *factor, int *ow, int *oh, std::wstring *why) {
        int lw = (w + soft - 1) / soft, lh = (h + soft - 1) / soft, total = soft;
        const bool fine = kind == kWater;
        Surface *level = Take(lw, lh, fine);
        if (!level) return Fail(why, L"cannot allocate an effect picture");
        c.level[0] = (float)soft;
        Pass(prefilter.Get(), c, *level, lw, lh, in.view.Get(), mask ? mask->view : nullptr, nullptr);
        double s = sigma / soft;
        if (kind == kRays) {
            Surface *t = Take(lw, lh);
            if (!t) return Fail(why, L"cannot allocate an effect picture");
            Low(&c, *level, lw, lh);
            Pass(rays.Get(), c, *t, lw, lh, nullptr, nullptr, level->view.Get());
            level = t;
        } else {
            while (s > 4 && lw > 8 && lh > 8) {
                const int nw = (lw + 1) / 2, nh = (lh + 1) / 2;
                Surface *next = Take(nw, nh, fine);
                if (!next) return Fail(why, L"cannot allocate an effect picture");
                Low(&c, *level, lw, lh);
                Pass(down.Get(), c, *next, nw, nh, nullptr, nullptr, level->view.Get());
                level = next; lw = nw; lh = nh; s /= 2; total *= 2;
            }
            // Averaging down and stretching back up already blur by about total²/4 square pixels;
            // the Gaussian adds only the rest, so every quality spreads about as far.
            s = std::sqrt(std::max(0.0, sigma * sigma - (total * total - 1) / 4.0)) / total;
            if (s > .3) {
                Surface *t = Take(lw, lh, fine);
                if (!t) return Fail(why, L"cannot allocate an effect picture");
                Low(&c, *level, lw, lh);
                Put(c.level, {(float)total, (float)s, 1, 0});
                Pass(blur.Get(), c, *t, lw, lh, nullptr, nullptr, level->view.Get());
                Low(&c, *t, lw, lh);
                Put(c.level, {(float)total, (float)s, 0, 1});
                Pass(blur.Get(), c, *level, lw, lh, nullptr, nullptr, t->view.Get());
            }
        }
        *out = level; *factor = total; *ow = lw; *oh = lh;
        return true;
    }

    // The horizon, and how the patterns of ripples lie and have moved by now. They repeat after 1024 cells, so
    // that however long the scene runs their places are told exactly.
    static void Ripples(Constants *c, const sg::PlacedEffect &pe, double across, double time) {
        const auto v = [&](const wchar_t *name) { return (double)Get(pe, name)[0]; };
        const auto ends = Get(pe, L"horizon");
        const double rise = (double)ends[1] - ends[0], length = std::hypot(across, rise), ux = across / length, uy = rise / length;
        Put(c->p0, {(float)ux, (float)uy, (float)(ends[0] * ux), (float)(across / 2 * ux + (ends[0] + ends[1]) / 2 * uy)});
        const double size = std::max(.01, v(L"size")), cellsAcross = 1.8 / size, cellsDown = 11.8 / size;
        Put(c->p1, {(float)v(L"strength"), (float)cellsAcross, (float)cellsDown, (float)v(L"glints")});
        const double at = time * v(L"speed"), angle = v(L"direction") * 3.14159265358979 / 180;
        const double x = -std::cos(angle) * .12 * cellsAcross * at, y = -std::sin(angle) * .045 * cellsDown * at;
        const auto cells = [](double n) { return (float)std::fmod(n, 1024); };
        const auto cycle = [&](double seconds) { return (float)(at / seconds - std::floor(at / seconds)); };
        // Each pattern goes at a pace and a slant of its own, so that they never move as one.
        Put(c->moved, {cells(x), cells(y), cells(x * 2.4 - y * .2 + 17.3), cells(y * 2.7 + 5.9)});
        Put(c->moved2, {cells(x * 3.2 + y * .3 + 41.7), cells(y * 3.4 + 23.1), cycle(40), cycle(26)});
    }

    bool BuiltIn(const sg::PlacedEffect &pe, const EffectBox &box, const Surface &in, const Surface &out, const MaskView *mask,
                 const sg::Inputs &data, int soft, ID3D11ShaderResourceView *reach, std::wstring *why) {
        const int kind = KindOf(pe.effect->type);
        if (kind < 0) return Fail(why, L"unknown effect " + pe.effect->type);
        const int w = box.Used(true), h = box.Used(false);
        const float W = (float)box.width, H = (float)box.height;
        Constants c;
        Put(c.size, {(float)w, (float)h, 1.f / in.width, 1.f / in.height});
        Put(c.box, {(float)box.margin, (float)box.margin, W, H});
        if (mask) Put(c.maskRect, {mask->u, mask->v, mask->padded ? 2.f : 1.f, 0});
        c.maskRect[3] = pe.mix;
        c.time = (float)data.time; c.kind = (float)kind; c.extend = box.extend ? 1.f : 0.f;
        c.seed = (float)((pe.effect->line * 7919u) % 65536u);
        for (int i = 0; i < 4; ++i) c.room[i] = reach ? box.room.sides[i] * (i % 2 ? box.height : box.width) : Room::kFree;
        const auto v = [&](const wchar_t *name) { return Get(pe, name)[0]; };
        const auto pair = [&](const wchar_t *name) { return Get(pe, name); };
        // Periods and lengths are kept off zero, where a motion could take them.
        const auto period = [&](const wchar_t *name) { return std::max(.01f, v(name)); };
        double sigma = 0;
        switch (kind) {
        case kBend: Put(c.p0, {v(L"strength"), period(L"period"), v(L"root"), v(L"waves")}); break;
        case kBreathe: Put(c.p0, {v(L"amount"), period(L"period")}); Put(c.p1, {pair(L"pivot")[0], pair(L"pivot")[1]}); break;
        case kWave: Put(c.p0, {v(L"amplitude"), std::max(.001f, v(L"length")), period(L"period"), v(L"direction")}); break;
        case kRings: Put(c.p0, {pair(L"center")[0], pair(L"center")[1], v(L"amplitude"), std::max(.001f, v(L"length"))}); Put(c.p1, {v(L"speed")}); break;
        case kFlow: Put(c.p0, {v(L"direction"), v(L"speed"), v(L"amount")}); break;
        case kPan: Put(c.p0, {v(L"speed-x"), v(L"speed-y")}); break;
        case kJitter: Put(c.p0, {v(L"amount"), v(L"rate")}); break;
        case kGlow: Put(c.p0, {v(L"strength"), v(L"radius"), v(L"threshold")}); sigma = v(L"radius") * H / 2; break;
        case kRays: Put(c.p0, {pair(L"center")[0], pair(L"center")[1], v(L"strength"), v(L"length")}); break;
        case kSheen: Put(c.p0, {v(L"angle"), std::max(.001f, v(L"width")), period(L"period"), v(L"strength")}); break;
        case kFlicker: Put(c.p0, {v(L"amount"), v(L"rate")}); break;
        case kGrade: Put(c.p0, {v(L"brightness"), v(L"contrast"), v(L"saturation"), v(L"temperature")}); break;
        case kTint: Put(c.p0, {v(L"amount")}); break;
        case kBlur: Put(c.p0, {v(L"radius")}); sigma = v(L"radius") * H / 2; break;
        case kHaze: Put(c.p0, {v(L"amount"), std::max(.001f, v(L"scale")), v(L"speed")}); break;
        case kSplit: Put(c.p0, {v(L"amount"), v(L"angle")}); break;
        case kGrain: Put(c.p0, {v(L"amount"), v(L"size")}); break;
        case kWater: Ripples(&c, pe, W / H, data.time); sigma = .03 * H; break;
        }
        if (kind == kGlow || kind == kRays || kind == kSheen || kind == kTint) {
            const auto color = Get(pe, L"color");
            std::copy(color.begin(), color.end(), c.tint);
        }
        ID3D11ShaderResourceView *lowView = nullptr;
        if (kind == kGlow || kind == kRays || kind == kBlur || kind == kWater) {
            Surface *level = nullptr;
            int factor = 1, lw = 0, lh = 0;
            if (!Reduce(c, kind, w, h, in, mask, soft, std::max(0.0, sigma), &level, &factor, &lw, &lh, why)) return false;
            c.level[0] = (float)factor;
            Low(&c, *level, lw, lh);
            lowView = level->view.Get();
        }
        const bool whole = pe.mix >= 1;
        Pass(kind == kWater ? (whole ? water : waterMix).Get() : (whole ? effect : effectMix).Get(), c, out, w, h, in.view.Get(), mask ? mask->view : nullptr, lowView, reach);
        return true;
    }

    // An author's effect shader: it reads the box alone at uv 0..1 and draws over the box; the margin
    // keeps what the earlier effects left there.
    bool Custom(const sg::PlacedEffect &pe, const EffectBox &box, const Surface &in, const Surface &out, const MaskView *mask,
                const std::map<std::wstring, ComPtr<ID3D11PixelShader>> &shaders, const sg::Inputs &data, std::wstring *why) {
        const auto it = shaders.find(pe.effect->source);
        if (it == shaders.end()) return Fail(why, L"missing effect shader " + pe.effect->source);
        const int W = box.width, H = box.height, M = box.margin;
        Surface *const taken = TakeExactly(W, H);
        if (!taken) return Fail(why, L"cannot allocate an effect picture");
        const Surface &only = *taken;
        const D3D11_BOX region{(UINT)M, (UINT)M, 0, (UINT)(M + W), (UINT)(M + H), 1};
        context->CopySubresourceRegion(only.texture.Get(), 0, 0, 0, 0, in.texture.Get(), 0, &region);
        const D3D11_BOX all{0, 0, 0, (UINT)box.Used(true), (UINT)box.Used(false), 1};
        context->CopySubresourceRegion(out.texture.Get(), 0, 0, 0, 0, in.texture.Get(), 0, &all);
        ID3D11ShaderResourceView *maskView = white.Get();
        if (mask) {
            Surface *const second = TakeExactly(W, H);
            if (!second) return Fail(why, L"cannot allocate an effect picture");
            const Surface &m = *second;
            Constants c;
            Put(c.size, {(float)box.Used(true), (float)box.Used(false), 0, 0});
            Put(c.box, {(float)M, (float)M, (float)W, (float)H});
            Put(c.maskRect, {mask->u, mask->v, mask->padded ? 2.f : 1.f, 0});
            Pass(maskCopy.Get(), c, m, W, H, nullptr, mask->view, nullptr);
            maskView = m.view.Get();
        }
        const ShaderConstants sc = ShaderInputs(data, data.time, W, H, pe.values, L"");
        context->UpdateSubresource(scene.Get(), 0, nullptr, &sc, 0, 0);
        const D3D11_VIEWPORT vp{(float)M, (float)M, (float)W, (float)H, 0, 1};
        Draw(it->second.Get(), scene.Get(), out, vp, only.view.Get(), maskView, nullptr, nullptr, pe.mix);
        return true;
    }
};

EffectChain::EffectChain() = default;
EffectChain::~EffectChain() = default;

bool EffectChain::Open(ID3D11Device *device, std::wstring *why) {
    auto s = std::make_unique<State>();
    s->device = device;
    s->ReadLimit();
    device->GetImmediateContext(&s->context);
    if (FAILED(device->CreateVertexShader(g_effects_vs, sizeof(g_effects_vs), nullptr, &s->vertex)))
        return Fail(why, L"cannot create the scene effects");
    struct Entry { const BYTE *code; size_t size; ComPtr<ID3D11PixelShader> *shader; };
    const Entry entries[]{{g_effects_effect, sizeof(g_effects_effect), &s->effect}, {g_effects_water, sizeof(g_effects_water), &s->water},
                          {g_effects_effectmix, sizeof(g_effects_effectmix), &s->effectMix}, {g_effects_watermix, sizeof(g_effects_watermix), &s->waterMix},
                          {g_effects_prefilter, sizeof(g_effects_prefilter), &s->prefilter},
                          {g_effects_down, sizeof(g_effects_down), &s->down}, {g_effects_blur, sizeof(g_effects_blur), &s->blur},
                          {g_effects_rays, sizeof(g_effects_rays), &s->rays}, {g_effects_sides, sizeof(g_effects_sides), &s->sides},
                          {g_effects_maskcopy, sizeof(g_effects_maskcopy), &s->maskCopy}};
    for (const Entry &e : entries)
        if (FAILED(device->CreatePixelShader(e.code, e.size, nullptr, e.shader->GetAddressOf()))) return Fail(why, L"cannot create the scene effects");
    D3D11_BUFFER_DESC cb{};
    cb.Usage = D3D11_USAGE_DEFAULT; cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.ByteWidth = sizeof(Constants);
    if (FAILED(device->CreateBuffer(&cb, nullptr, &s->constants))) return Fail(why, L"cannot create the effect constants");
    cb.ByteWidth = sizeof(ShaderConstants);
    if (FAILED(device->CreateBuffer(&cb, nullptr, &s->scene))) return Fail(why, L"cannot create the effect constants");
    D3D11_SAMPLER_DESC samp{};
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samp.AddressU = samp.AddressV = samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device->CreateSamplerState(&samp, &s->sampler))) return Fail(why, L"cannot create the effect sampler");
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device->CreateBlendState(&bd, &s->opaque))) return Fail(why, L"cannot create the effect blend state");
    bd.RenderTarget[0] = {TRUE, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_INV_BLEND_FACTOR, D3D11_BLEND_OP_ADD, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_INV_BLEND_FACTOR,
                          D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    if (FAILED(device->CreateBlendState(&bd, &s->faded))) return Fail(why, L"cannot create the effect blend state");
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    if (FAILED(device->CreateRasterizerState(&rd, &s->raster))) return Fail(why, L"cannot create the effect rasterizer state");
    // White everywhere: the mask an author's effect reads when it has none.
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const uint32_t white = 0xFFFFFFFF;
    const D3D11_SUBRESOURCE_DATA init{&white, 4, 4};
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&td, &init, &texture)) || FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &s->white)))
        return Fail(why, L"cannot create the effect mask");
    s_ = std::move(s);
    return true;
}

bool EffectChain::Spreads(const sg::Effect &effect) { return effect.type == L"glow" || effect.type == L"rays" || effect.type == L"blur"; }

bool EffectChain::Pushes(const sg::Effect &effect) {
    for (const wchar_t *type : {L"bend", L"wave", L"rings", L"flow", L"jitter", L"haze", L"split", L"water"})
        if (effect.type == type) return true;
    return false;
}

ID3D11ShaderResourceView *EffectChain::Sides(ID3D11ShaderResourceView *picture, double width, double height, int textureWidth, int textureHeight,
                                             const std::array<double, 4> &crop, const MaskView *over) {
    auto &s = *s_;
    if (!s.reaching.Fit(s.device.Get(), 256, 4, false, DXGI_FORMAT_R8_UNORM)) return nullptr;
    Constants c;
    Put(c.size, {(float)width, (float)height, 1.f / textureWidth, 1.f / textureHeight});
    const double w = width / crop[2], h = height / crop[3];  // the box's, in the picture's pixels
    Put(c.box, {(float)(-crop[0] * w), (float)(-crop[1] * h), (float)w, (float)h});
    if (over) Put(c.maskRect, {over->u, over->v, 1, 0});
    s.Pass(s.sides.Get(), c, s.reaching, 256, 4, picture, over ? over->view : nullptr, nullptr);
    return s.reaching.view.Get();
}

bool EffectChain::ReadSides(ID3D11ShaderResourceView *picture, double width, double height, int textureWidth, int textureHeight,
                            const std::array<double, 4> &crop, const MaskView *over, rig::Edges *out) {
    auto &s = *s_;
    if (!Sides(picture, width, height, textureWidth, textureHeight, crop, over)) return false;
    D3D11_TEXTURE2D_DESC d{};
    s.reaching.texture->GetDesc(&d);
    d.BindFlags = d.MiscFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> copy;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(s.device->CreateTexture2D(&d, nullptr, &copy))) return false;
    s.context->CopyResource(copy.Get(), s.reaching.texture.Get());
    if (FAILED(s.context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    for (size_t side = 0; side < out->sides.size(); ++side)
        std::memcpy(out->sides[side].data(), (const uint8_t *)m.pData + side * m.RowPitch, out->sides[side].size());
    s.context->Unmap(copy.Get(), 0);
    return true;
}

int EffectChain::Margin(const std::vector<sg::PlacedEffect> &effects, int width, int height) { return Margin(effects, width, height, 0); }

int EffectChain::Margin(const std::vector<sg::PlacedEffect> &effects, int width, int height, double reach) {
    double m = std::max(0.0, reach);
    for (const auto &pe : effects) {
        if (!pe.effect || pe.effect->type.empty()) continue;
        const auto v = [&](const wchar_t *name) { return std::abs((double)Get(pe, name)[0]); };
        const std::wstring &t = pe.effect->type;
        if (t == L"bend") m += v(L"strength") * .12 * (Get(pe, L"root")[0] < 1.5f ? height : width);
        else if (t == L"breathe") m += v(L"amount") * std::max(width, height);
        else if (t == L"wave" || t == L"rings") m += v(L"amplitude") * height;
        else if (t == L"flow" || t == L"jitter" || t == L"haze" || t == L"split") m += v(L"amount") * height;
        else if (t == L"glow" || t == L"blur") m += v(L"radius") * height * 1.5;
        else if (t == L"rays") m += v(L"length") * .25 * std::max(width, height);
    }
    if (m <= 0) return 0;
    // At most twice the box's own size on each side, and the whole picture within 8192 pixels.
    const int longest = std::max(width, height);
    return (int)std::max(0.0, std::min({std::ceil(m) + 2, 2.0 * longest, (kMaxEffectPicture - longest) / 2.0}));
}

bool EffectChain::Run(const std::vector<sg::PlacedEffect> &effects, const EffectBox &box, Surface *a,
                      const std::map<std::wstring, MaskView> &masks, const std::map<std::wstring, ComPtr<ID3D11PixelShader>> &shaders,
                      const sg::Inputs &data, int soft, std::wstring *why) {
    auto &s = *s_;
    // The other picture the effects go back and forth between, of a's size.
    Surface *b = s.Borrow(box.Used(true), box.Used(false), false);
    if (!b) return Fail(why, L"cannot allocate an effect picture");
    const bool done = Chain(effects, box, a, b, masks, shaders, data, soft, why);
    s.Return(b);
    return done;
}

bool EffectChain::Chain(const std::vector<sg::PlacedEffect> &effects, const EffectBox &box, Surface *a, Surface *b,
                        const std::map<std::wstring, MaskView> &masks, const std::map<std::wstring, ComPtr<ID3D11PixelShader>> &shaders,
                        const sg::Inputs &data, int soft, std::wstring *why) {
    auto &s = *s_;
    Surface *in = a, *out = b;
    ID3D11ShaderResourceView *reach = nullptr;
    for (const auto &pe : effects) {
        if (pe.mix <= 0) continue;  // nothing of it shows
        for (auto &p : s.pool) p.busy = false;
        const MaskView *mask = nullptr;
        if (const auto it = pe.mask.empty() ? masks.end() : masks.find(pe.mask); it != masks.end()) mask = &it->second;
        // Made from the picture as it is before anything pushes it, and good for all that do.
        if (!reach && box.room.Tight() && Pushes(*pe.effect)) {
            const double mx = (double)box.margin / box.width, my = (double)box.margin / box.height;
            reach = Sides(in->view.Get(), box.Used(true), box.Used(false), in->width, in->height, {-mx, -my, 1 + 2 * mx, 1 + 2 * my}, box.over);
        }
        const bool done = pe.effect->source.empty() ? s.BuiltIn(pe, box, *in, *out, mask, data, std::clamp(soft, 1, 4), Pushes(*pe.effect) ? reach : nullptr, why)
                                                    : s.Custom(pe, box, *in, *out, mask, shaders, data, why);
        if (!done) return false;
        std::swap(in, out);
    }
    if (in != a) {
        const D3D11_BOX all{0, 0, 0, (UINT)box.Used(true), (UINT)box.Used(false), 1};
        s.context->CopySubresourceRegion(a->texture.Get(), 0, 0, 0, 0, in->texture.Get(), 0, &all);
    }
    return true;
}

Surface *EffectChain::Borrow(int w, int h, bool mask) { return s_->Borrow(w, h, mask); }
void EffectChain::Return(Surface *surface) { s_->Return(surface); }

ID3D11DepthStencilView *EffectChain::Stencil(int w, int h) {
    State::Pooled *p = s_->Exactly(w, h, State::kStencil);
    return p ? p->stencil.Get() : nullptr;
}

void EffectChain::Spare(uint64_t bytes) { s_->spare = bytes; }

bool EffectChain::Keep(KeptSurface *kept, int w, int h) {
    auto &s = *s_;
    if (kept->surface_ && kept->chain_ == this && kept->surface_->width == Surface::Side(w, true) && kept->surface_->height == Surface::Side(h, true) &&
        kept->surface_->format == s.colour) {
        for (auto &p : s.pool) if (&p.surface == kept->surface_) p.used = s.frames;
        return true;
    }
    kept->Release();
    State::Pooled *p = s.Roomy(w, h, false);
    if (!p) return false;
    p->kept = true;
    kept->chain_ = this;
    kept->surface_ = &p->surface;
    return true;
}

KeptSurface &KeptSurface::operator=(KeptSurface &&other) noexcept {
    if (this != &other) {
        Release();
        chain_ = other.chain_;
        surface_ = other.surface_;
        other.chain_ = nullptr;
        other.surface_ = nullptr;
    }
    return *this;
}

void KeptSurface::Release() {
    if (chain_ && surface_ && chain_->s_) chain_->s_->Release(surface_);
    chain_ = nullptr;
    surface_ = nullptr;
}

void EffectChain::Frame() {
    auto &s = *s_;
    ++s.frames;
    for (auto it = s.pool.begin(); it != s.pool.end();) {
        it->busy = it->borrowed = false;
        const bool old = !it->kept && it->used + State::kKept < s.frames;
        if (old) s.released += it->Bytes();
        it = old ? s.pool.erase(it) : std::next(it);
    }
}

void EffectChain::Trim() {
    if (!s_) return;
    s_->pool.remove_if([](const State::Pooled &p) { return !p.kept; });
}

void EffectChain::SetFine(bool fine) {
    if (s_) s_->colour = fine ? State::kFine : DXGI_FORMAT_B8G8R8A8_UNORM;
}

}  // namespace animelogon::scene
