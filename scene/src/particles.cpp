#include "particles.h"
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <map>
#include "animelogon/text.h"
// The particles' shaders (shaders/particles.hlsl), compiled when the program is built.
#include "scene_particles_cells_ps.h"
#include "scene_particles_column_ps.h"
#include "scene_particles_cover_vs.h"
#include "scene_particles_ps.h"
#include "scene_particles_rich_vs.h"
#include "scene_particles_rows_ps.h"
#include "scene_particles_soft_ps.h"
#include "scene_particles_varied_vs.h"
#include "scene_particles_vs.h"
using Microsoft::WRL::ComPtr;
namespace animelogon::scene {
namespace sg = scenegraph;
namespace {

const wchar_t *const kEmits[] = {L"top", L"bottom", L"left", L"right", L"point", L"line", L"area", L"mask"};
constexpr int kOnMask = 7;

struct Constants {
    float toTarget0[4]{}, toTarget1[4]{}, target[4]{}, timing[4]{}, motion[4]{}, motion2[4]{}, look[4]{};
    float color[4]{}, colorEnd[4]{}, extra[4]{}, art[4]{}, artCrop[4]{0, 0, 1, 1}, maskRect[4]{}, frameNow[4]{};
    uint32_t numbers[4]{};
    float ranges[4]{}, ranges2[4]{}, ranges3[4]{}, depthNow[4]{};
    // Read by Rich alone, and by what makes an emission mask's sums.
    float flow[4]{}, swirl[4]{}, born[4]{}, pick[4]{};
    float life[sg::kLifeSamples][4]{}, lifeColor[sg::kLifeSamples][4]{};
};
static_assert(sg::kLifeSamples == 64, "particles.hlsl's tables have 64 places");
// As particles.hlsl has them: how many times smaller and slower one at distance 1 is, and how far softness spreads one at
// the most, a share of its size to each side.
constexpr double kFarthest = 4, kSoftest = .5;
// How many draws particles at different distances are shared among, the farthest first, so that nearer ones cover
// farther ones: as many as there are, with frame sequences, when they would draw less than this many times in all.
constexpr int kDepthDraws = 4, kMostDraws = 16;
// An emission mask is cut into this many cells across and down, a particle born in one picked by its brightness; and so
// many masks' sums are kept, one for each emitter there can be.
constexpr int kCells = 128;
constexpr size_t kKeptMaps = sg::kMaxEmitters;

bool Fail(std::wstring *why, const std::wstring &s) { if (why) *why = s; return false; }
void Put(float *to, std::initializer_list<float> v) { std::copy(v.begin(), v.end(), to); }

// A range as written, two numbers from and to.
struct Span {
    double from = 0, to = 0;
    double by() const { return to - from; }
    bool operator==(const Span &o) const { return from == o.from && to == o.to; }
};
Span SpanOf(const std::map<std::wstring, std::wstring> &text, const wchar_t *name) {
    const auto it = text.find(name);
    if (it == text.end()) return {};
    const wchar_t *s = it->second.c_str();
    wchar_t *end = nullptr;
    const double a = std::wcstod(s, &end);
    if (end == s) return {};
    const wchar_t *next = end;
    const double b = std::wcstod(next, &end);
    if (end == next) return {a, a};
    return {std::min(a, b), std::max(a, b)};
}

// A picture of floats the card draws into and reads.
struct Floats {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11RenderTargetView> target;
    bool Make(ID3D11Device *device, UINT w, UINT h) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w; desc.Height = h; desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R32_FLOAT; desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture)) && SUCCEEDED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)) &&
               SUCCEEDED(device->CreateRenderTargetView(texture.Get(), nullptr, &target));
    }
};
}  // namespace

struct ParticleDrawer::State {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    // As particles were before they took ranges, distances and softness (particles.hlsl); with them; and with what came
    // after (Rich).
    ComPtr<ID3D11VertexShader> vertex, varied, rich;
    ComPtr<ID3D11PixelShader> pixel, soft;
    // What makes an emission mask's sums.
    ComPtr<ID3D11VertexShader> cover;
    ComPtr<ID3D11PixelShader> cells, rows, column;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> raster, whole;
    // The sums made of an emission mask: by the mask's view, which is held so that no other picture can have its
    // address, and what its pixels were when they were made.
    struct Born {
        ComPtr<ID3D11ShaderResourceView> mask;
        uint32_t edition = 0;
        float u = 1, v = 1;
        Floats cells, rows, column;
        uint64_t used = 0;
    };
    std::vector<Born> born;
    uint64_t uses = 0;

    const Born *BornOn(const ParticleTarget &t);
};

ParticleDrawer::ParticleDrawer() = default;
ParticleDrawer::~ParticleDrawer() = default;

bool ParticleDrawer::Open(ID3D11Device *device, std::wstring *why) {
    auto s = std::make_unique<State>();
    s->device = device;
    device->GetImmediateContext(&s->context);
    if (FAILED(device->CreateVertexShader(g_particles_vs, sizeof(g_particles_vs), nullptr, &s->vertex)) ||
        FAILED(device->CreatePixelShader(g_particles_ps, sizeof(g_particles_ps), nullptr, &s->pixel)) ||
        FAILED(device->CreateVertexShader(g_particles_varied_vs, sizeof(g_particles_varied_vs), nullptr, &s->varied)) ||
        FAILED(device->CreatePixelShader(g_particles_soft_ps, sizeof(g_particles_soft_ps), nullptr, &s->soft)) ||
        FAILED(device->CreateVertexShader(g_particles_rich_vs, sizeof(g_particles_rich_vs), nullptr, &s->rich)) ||
        FAILED(device->CreateVertexShader(g_particles_cover_vs, sizeof(g_particles_cover_vs), nullptr, &s->cover)) ||
        FAILED(device->CreatePixelShader(g_particles_cells_ps, sizeof(g_particles_cells_ps), nullptr, &s->cells)) ||
        FAILED(device->CreatePixelShader(g_particles_rows_ps, sizeof(g_particles_rows_ps), nullptr, &s->rows)) ||
        FAILED(device->CreatePixelShader(g_particles_column_ps, sizeof(g_particles_column_ps), nullptr, &s->column)))
        return Fail(why, L"cannot create the particle shaders");
    D3D11_BUFFER_DESC cb{};
    cb.Usage = D3D11_USAGE_DEFAULT; cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER; cb.ByteWidth = sizeof(Constants);
    if (FAILED(device->CreateBuffer(&cb, nullptr, &s->constants))) return Fail(why, L"cannot create the particle constants");
    D3D11_SAMPLER_DESC samp{};
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samp.AddressU = samp.AddressV = samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device->CreateSamplerState(&samp, &s->sampler))) return Fail(why, L"cannot create the particle sampler");
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE;  // the rectangle is the renderer's
    if (FAILED(device->CreateRasterizerState(&rd, &s->raster))) return Fail(why, L"cannot create the particle rasterizer state");
    rd.ScissorEnable = FALSE;  // an emission mask's sums are made whole
    if (FAILED(device->CreateRasterizerState(&rd, &s->whole))) return Fail(why, L"cannot create the particle rasterizer state");
    s_ = std::move(s);
    return true;
}

// The sums of the emission mask `t` names, made now unless they were for the same pixels: each of kCells x kCells cells'
// brightness, then each with those before it in its row, then each row's with those above it. Null when the card has no
// room for them; particles born on the mask are then none.
const ParticleDrawer::State::Born *ParticleDrawer::State::BornOn(const ParticleTarget &t) {
    for (Born &b : born)
        if (b.mask.Get() == t.emitMask && b.edition == t.emitEdition && b.u == t.emitU && b.v == t.emitV) {
            b.used = ++uses;
            return &b;
        }
    Born *b = nullptr;
    if (born.size() < kKeptMaps) b = &born.emplace_back();
    else b = &*std::min_element(born.begin(), born.end(), [](const Born &x, const Born &y) { return x.used < y.used; });
    if (!b->cells.texture && (!b->cells.Make(device.Get(), kCells, kCells) || !b->rows.Make(device.Get(), kCells, kCells) || !b->column.Make(device.Get(), kCells, 1))) {
        born.pop_back();
        return nullptr;
    }
    b->mask = t.emitMask;
    b->edition = t.emitEdition;
    b->u = t.emitU;
    b->v = t.emitV;
    b->used = ++uses;
    // Each cell is read at the detail sixteen places over it leave: its mask's largest side over that many places.
    ComPtr<ID3D11Resource> resource;
    t.emitMask->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    D3D11_TEXTURE2D_DESC desc{};
    if (SUCCEEDED(resource.As(&texture))) texture->GetDesc(&desc);
    const double across = std::max(desc.Width * (double)t.emitU, desc.Height * (double)t.emitV);
    Constants c;
    Put(c.born, {1, (float)kCells, t.emitU, t.emitV});
    Put(c.pick, {1, 0, (float)std::max(0.0, std::log2(std::max(1.0, across) / (4.0 * kCells))), 0});
    context->UpdateSubresource(constants.Get(), 0, nullptr, &c, 0, 0);
    ID3D11Buffer *cb = constants.Get();
    context->PSSetConstantBuffers(0, 1, &cb);
    ID3D11SamplerState *s = sampler.Get();
    context->PSSetSamplers(0, 1, &s);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(cover.Get(), nullptr, 0);
    context->RSSetState(whole.Get());
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    const auto pass = [&](const Floats &into, UINT w, UINT h, ID3D11PixelShader *shader, UINT slot, ID3D11ShaderResourceView *from) {
        ID3D11ShaderResourceView *none = nullptr;
        ID3D11RenderTargetView *rtv = into.target.Get();
        context->OMSetRenderTargets(1, &rtv, nullptr);
        const D3D11_VIEWPORT vp{0, 0, (float)w, (float)h, 0, 1};
        context->RSSetViewports(1, &vp);
        context->PSSetShader(shader, nullptr, 0);
        context->PSSetShaderResources(slot, 1, &from);
        context->Draw(3, 0);
        context->PSSetShaderResources(slot, 1, &none);
    };
    pass(b->cells, kCells, kCells, cells.Get(), 4, t.emitMask);
    pass(b->rows, kCells, kCells, rows.Get(), 5, b->cells.view.Get());
    pass(b->column, kCells, 1, column.Get(), 2, b->rows.view.Get());
    context->OMSetRenderTargets(0, nullptr, nullptr);
    return b;
}

void ParticleDrawer::Draw(const sg::Placed &p, const ParticleSources &sources, const ParticleTarget &t, double time, double density) {
    auto &s = *s_;
    const auto value = [&](const wchar_t *k) {
        const auto it = p.values.find(k);
        return it == p.values.end() ? std::array<float, 4>{} : it->second;
    };
    const auto num = [&](const wchar_t *k) { return (double)value(k)[0]; };
    // Size, opacity and colour at the end of a particle's life default to what it starts with.
    const auto written = [&](const wchar_t *k) { const auto it = p.text.find(k); return it != p.text.end() && !it->second.empty(); };
    const double lifetime = std::max(0.1, num(L"lifetime"));
    const double most = std::clamp(num(L"max"), 1.0, (double)sg::kMaxParticles);
    const double candidates = most / lifetime;
    const Span sizes = SpanOf(p.text, L"size-random"), speeds = SpanOf(p.text, L"speed-random"), opacities = SpanOf(p.text, L"opacity-random");
    const Span spins = SpanOf(p.text, L"spin-random"), angles = SpanOf(p.text, L"rotation-random");
    const Span distance = SpanOf(p.text, L"distance"), away{std::clamp(distance.from, 0.0, 1.0), std::clamp(distance.to, 0.0, 1.0)};
    const double focus = num(L"focus"), defocus = std::max(0.0, num(L"defocus"));
    const double softest = kSoftest * std::clamp(defocus * std::max(std::abs(away.from - focus), std::abs(away.to - focus)), 0.0, 1.0);
    int emit = 0;
    if (const auto it = p.text.find(L"emit"); it != p.text.end())
        for (int i = 0; i < (int)std::size(kEmits); ++i) if (it->second == kEmits[i]) emit = i;
    // What came later: drawn by Rich, the others as they were.
    const double turbulence = std::max(0.0, num(L"turbulence")), vortex = num(L"vortex");
    const bool rich = sources.size() > 1 || !p.life.empty() || emit == kOnMask || turbulence > 0 || vortex != 0;
    // Ranges as particles always had them, at no distance and sharp: drawn as they were before there were ranges.
    const bool plain = !rich && sizes == Span{0.7, 1.3} && speeds == Span{0.8, 1.2} && opacities == Span{1, 1} && angles == Span{0, 360} &&
                       spins == Span{0.5, 1.5} && away == Span{} && softest == 0;
    // A particle farther away stays longer, as long as it is slower; as many are in the air at once as without a
    // distance when fewer are born, by as much as they stay longer on the whole (1 / pace, from near to far).
    const double staying = 1 + (kFarthest - 1) * (away.from + away.to) / 2, slowest = 1 + (kFarthest - 1) * away.to;
    const double keep = std::min(1.0, std::max(0.0, num(L"rate")) * std::clamp(density, 0.0, 1.0) / candidates) / staying;
    if (keep <= 0 || t.boxWidth <= 0 || t.boxHeight <= 0) return;
    const State::Born *map = emit == kOnMask && t.emitMask ? s.BornOn(t) : nullptr;
    // The oldest candidate that can still be alive lived 1.2 lifetimes of its own (lives vary by a fifth), and stays
    // in the air as much longer as the farthest is slower.
    const double oldest = lifetime * 1.2, longest = oldest * slowest;
    const auto first = (int64_t)std::floor((time - longest) * candidates);
    Constants c;
    Put(c.toTarget0, {(float)t.a, (float)t.c, (float)t.e, 0});
    Put(c.toTarget1, {(float)t.b, (float)t.d, (float)t.f, 0});
    Put(c.target, {(float)t.width, (float)t.height, (float)t.boxWidth, (float)t.boxHeight});
    Put(c.timing, {(float)(time - first / candidates), (float)candidates, (float)keep, (float)lifetime});
    constexpr double kRadians = 3.14159265358979323846 / 180;
    Put(c.motion, {(float)num(L"speed"), (float)(num(L"angle") * kRadians), (float)(num(L"spread") * kRadians), (float)num(L"gravity")});
    Put(c.motion2, {(float)num(L"wind"), (float)num(L"drag"), (float)num(L"spin"), (float)num(L"sway")});
    const double size = num(L"size");
    Put(c.look, {(float)size, (float)(written(L"size-end") ? num(L"size-end") : size), (float)(written(L"opacity-end") ? num(L"opacity-end") : 1),
                 (float)num(L"fade")});
    const auto color = value(L"color");
    const auto colorEnd = written(L"color-end") ? value(L"color-end") : color;
    std::copy(color.begin(), color.end(), c.color);
    std::copy(colorEnd.begin(), colorEnd.end(), c.colorEnd);
    Put(c.extra, {(float)num(L"twinkle"), (float)num(L"stretch"), (float)emit, (float)(sources.empty() ? 0 : sources.front().size())});
    Put(c.maskRect, {t.maskU, t.maskV, t.mask ? 1.f : 0.f, t.opacity});
    c.numbers[0] = (uint32_t)first;
    c.numbers[1] = (uint32_t)num(L"seed");
    Put(c.ranges, {(float)sizes.from, (float)sizes.by(), (float)speeds.from, (float)speeds.by()});
    Put(c.ranges2, {(float)opacities.from, (float)opacities.by(), (float)spins.from, (float)spins.by()});
    Put(c.ranges3, {(float)angles.from, (float)angles.by(), (float)away.from, (float)away.by()});
    // Over its life: as the curves say, multiples of what the emitter says; or, without one, from what it says to its
    // -end attribute.
    double largestSize = std::max(c.look[0], c.look[1]);
    if (rich) {
        const auto curve = [&](const wchar_t *k) { const auto it = p.life.find(k); return it == p.life.end() ? nullptr : &it->second; };
        const auto *sizeCurve = curve(L"size"), *opacityCurve = curve(L"opacity"), *colorCurve = curve(L"color");
        largestSize = 0;
        for (size_t i = 0; i < sg::kLifeSamples; ++i) {
            const double f = i / (double)(sg::kLifeSamples - 1);
            c.life[i][0] = (float)(sizeCurve ? size * (*sizeCurve)[i][0] : c.look[0] + (c.look[1] - c.look[0]) * f);
            c.life[i][1] = (float)(opacityCurve ? (*opacityCurve)[i][0] : 1 + (c.look[2] - 1) * f);
            for (int k = 0; k < 4; ++k) c.lifeColor[i][k] = (float)(colorCurve ? color[k] * (*colorCurve)[i][k] : color[k] + (colorEnd[k] - color[k]) * f);
            largestSize = std::max(largestSize, (double)c.life[i][0]);
        }
        const double scale = std::max(1.0, num(L"turbulence-scale")), speed = std::max(0.0, num(L"turbulence-speed"));
        Put(c.flow, {(float)turbulence, (float)(1 / scale), (float)speed, (float)std::fmod(time * speed, 256.0)});
        const auto center = value(L"vortex-center");
        const double radius = std::max(1.0, num(L"vortex-radius"));
        Put(c.swirl, {(float)(vortex * kRadians), (float)(center[0] * t.boxWidth), (float)(center[1] * t.boxHeight), (float)(1 / (radius * radius))});
        Put(c.born, {emit == kOnMask ? 1.f : 0.f, (float)kCells, t.emitU, t.emitV});
    }
    const auto count = (UINT)std::ceil(longest * candidates) + 2;

    const D3D11_VIEWPORT vp{0, 0, (float)t.width, (float)t.height, 0, 1};
    s.context->RSSetViewports(1, &vp);
    s.context->RSSetState(s.raster.Get());
    ID3D11RenderTargetView *targets[2]{t.target, t.light};
    s.context->OMSetRenderTargets(t.light ? 2 : 1, targets, nullptr);
    const float factor[4]{};
    s.context->OMSetBlendState(t.blend, factor, 0xFFFFFFFF);
    s.context->IASetInputLayout(nullptr);
    s.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    s.context->VSSetShader(rich ? s.rich.Get() : plain ? s.vertex.Get() : s.varied.Get(), nullptr, 0);
    s.context->PSSetShader(plain ? s.pixel.Get() : s.soft.Get(), nullptr, 0);
    ID3D11Buffer *cb = s.constants.Get();
    s.context->VSSetConstantBuffers(0, 1, &cb);
    s.context->PSSetConstantBuffers(0, 1, &cb);
    ID3D11SamplerState *sampler = s.sampler.Get();
    s.context->PSSetSamplers(0, 1, &sampler);
    if (rich) {
        // Where those born on a mask are found.
        s.context->VSSetSamplers(0, 1, &sampler);
        ID3D11ShaderResourceView *bornViews[3]{map ? map->rows.view.Get() : nullptr, map ? map->column.view.Get() : nullptr, map ? t.emitMask : nullptr};
        s.context->VSSetShaderResources(2, 3, bornViews);
    }
    // Half of the largest a particle gets, softened, a streak as long as it moves in a moment. The farther ones are
    // smaller and slower than the nearest.
    const double largest = largestSize * sizes.to * (1 + 2 * softest), drag = num(L"drag"), pull = std::abs(num(L"gravity"));
    const double fastest = num(L"speed") * speeds.to + std::abs(num(L"wind")) + (drag > 1e-4 ? std::min(pull / drag, pull * oldest) : pull * oldest);
    const double beyond = (largest + std::max(largest, fastest * num(L"stretch"))) / 2;
    const bool unseen = emit <= 1 ? t.across : emit <= 3 && t.down;
    Put(c.frameNow, {0, (float)std::max(1.0, num(L"fps")), unseen ? (float)beyond : -1.f, (float)t.landing});
    // Each picture is drawn once per frame of it, each draw keeping the particles that wear it and show that frame.
    struct One {
        const ParticlePicture *art = nullptr;
        size_t source = 0, frames = 0, frame = 0;
    };
    std::vector<One> draws;
    for (size_t i = 0; i < sources.size(); ++i)
        for (size_t f = 0; f < sources[i].size(); ++f) draws.push_back({&sources[i][f], i, sources[i].size(), f});
    if (draws.empty()) draws.push_back({});
    // Drawn over each other, nearer ones must come after farther ones; added or multiplied, it makes no difference.
    const int depths = away.by() > 0 && t.landing == (int)sg::Blend::Normal ? std::max(1, std::min(kDepthDraws, kMostDraws / (int)draws.size())) : 1;
    for (int d = 0; d < depths; ++d) {
        Put(c.depthNow, {(float)focus, (float)defocus, (float)depths, (float)d});
        for (const One &one : draws) {
            const ParticlePicture *art = one.art;
            Put(c.art, {art ? art->u : 1.f, art ? art->v : 1.f, art && art->view ? 1.f : 0.f, art && art->premultiplied ? 1.f : 0.f});
            if (art) Put(c.artCrop, {art->crop[0], art->crop[1], art->crop[2], art->crop[3]});
            c.frameNow[0] = (float)one.frame;
            if (rich) {
                c.extra[3] = (float)one.frames;
                Put(c.pick, {(float)std::max<size_t>(1, sources.size()), (float)one.source, 0, 0});
            }
            s.context->UpdateSubresource(s.constants.Get(), 0, nullptr, &c, 0, 0);
            ID3D11ShaderResourceView *views[2]{art ? art->view : nullptr, t.mask};
            s.context->PSSetShaderResources(0, 2, views);
            s.context->DrawInstanced(4, count, 0, 0);
        }
    }
    ID3D11ShaderResourceView *none[3]{};
    s.context->PSSetShaderResources(0, 2, none);
    if (rich) s.context->VSSetShaderResources(2, 3, none);
}

}  // namespace animelogon::scene
