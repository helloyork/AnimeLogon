#include "particles.h"
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <map>
#include "animelogon/text.h"
// The particles' shaders (shaders/particles.hlsl), compiled when the program is built.
#include "scene_particles_ps.h"
#include "scene_particles_soft_ps.h"
#include "scene_particles_varied_vs.h"
#include "scene_particles_vs.h"
using Microsoft::WRL::ComPtr;
namespace animelogon::scene {
namespace sg = scenegraph;
namespace {

const wchar_t *const kEmits[] = {L"top", L"bottom", L"left", L"right", L"point", L"line", L"area"};

struct Constants {
    float toTarget0[4]{}, toTarget1[4]{}, target[4]{}, timing[4]{}, motion[4]{}, motion2[4]{}, look[4]{};
    float color[4]{}, colorEnd[4]{}, extra[4]{}, art[4]{}, artCrop[4]{0, 0, 1, 1}, maskRect[4]{}, frameNow[4]{};
    uint32_t numbers[4]{};
    float ranges[4]{}, ranges2[4]{}, ranges3[4]{}, depthNow[4]{};
};
// As particles.hlsl has them: how many times smaller and slower one at distance 1 is, and how far softness spreads one at
// the most, a share of its size to each side.
constexpr double kFarthest = 4, kSoftest = .5;
// How many draws particles at different distances are shared among, the farthest first, so that nearer ones cover
// farther ones: as many as there are, with frame sequences, when they would draw less than this many times in all.
constexpr int kDepthDraws = 4, kMostDraws = 16;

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
}  // namespace

struct ParticleDrawer::State {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    // As particles were before they took ranges, distances and softness (particles.hlsl); and with them.
    ComPtr<ID3D11VertexShader> vertex, varied;
    ComPtr<ID3D11PixelShader> pixel, soft;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> raster;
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
        FAILED(device->CreatePixelShader(g_particles_soft_ps, sizeof(g_particles_soft_ps), nullptr, &s->soft)))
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
    s_ = std::move(s);
    return true;
}

void ParticleDrawer::Draw(const sg::Placed &p, const std::vector<ParticlePicture> &frames, const ParticleTarget &t, double time, double density) {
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
    // Ranges as particles always had them, at no distance and sharp: drawn as they were before there were ranges.
    const bool plain = sizes == Span{0.7, 1.3} && speeds == Span{0.8, 1.2} && opacities == Span{1, 1} && angles == Span{0, 360} &&
                       spins == Span{0.5, 1.5} && away == Span{} && softest == 0;
    // A particle farther away stays longer, as long as it is slower; as many are in the air at once as without a
    // distance when fewer are born, by as much as they stay longer on the whole (1 / pace, from near to far).
    const double staying = 1 + (kFarthest - 1) * (away.from + away.to) / 2, slowest = 1 + (kFarthest - 1) * away.to;
    const double keep = std::min(1.0, std::max(0.0, num(L"rate")) * std::clamp(density, 0.0, 1.0) / candidates) / staying;
    if (keep <= 0 || t.boxWidth <= 0 || t.boxHeight <= 0) return;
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
    int emit = 0;
    if (const auto it = p.text.find(L"emit"); it != p.text.end())
        for (int i = 0; i < (int)std::size(kEmits); ++i) if (it->second == kEmits[i]) emit = i;
    Put(c.extra, {(float)num(L"twinkle"), (float)num(L"stretch"), (float)emit, (float)frames.size()});
    Put(c.maskRect, {t.maskU, t.maskV, t.mask ? 1.f : 0.f, t.opacity});
    c.numbers[0] = (uint32_t)first;
    c.numbers[1] = (uint32_t)num(L"seed");
    Put(c.ranges, {(float)sizes.from, (float)sizes.by(), (float)speeds.from, (float)speeds.by()});
    Put(c.ranges2, {(float)opacities.from, (float)opacities.by(), (float)spins.from, (float)spins.by()});
    Put(c.ranges3, {(float)angles.from, (float)angles.by(), (float)away.from, (float)away.by()});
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
    s.context->VSSetShader(plain ? s.vertex.Get() : s.varied.Get(), nullptr, 0);
    s.context->PSSetShader(plain ? s.pixel.Get() : s.soft.Get(), nullptr, 0);
    ID3D11Buffer *cb = s.constants.Get();
    s.context->VSSetConstantBuffers(0, 1, &cb);
    s.context->PSSetConstantBuffers(0, 1, &cb);
    ID3D11SamplerState *sampler = s.sampler.Get();
    s.context->PSSetSamplers(0, 1, &sampler);
    // A frame sequence is drawn once per frame, each draw keeping the particles showing that frame.
    // Half of the largest a particle gets, softened, a streak as long as it moves in a moment. The farther ones are
    // smaller and slower than the nearest.
    const double largest = std::max(c.look[0], c.look[1]) * sizes.to * (1 + 2 * softest), drag = num(L"drag"), pull = std::abs(num(L"gravity"));
    const double fastest = num(L"speed") * speeds.to + std::abs(num(L"wind")) + (drag > 1e-4 ? std::min(pull / drag, pull * oldest) : pull * oldest);
    const double beyond = (largest + std::max(largest, fastest * num(L"stretch"))) / 2;
    const bool unseen = emit <= 1 ? t.across : emit <= 3 && t.down;
    Put(c.frameNow, {0, (float)std::max(1.0, num(L"fps")), unseen ? (float)beyond : -1.f, (float)t.landing});
    const size_t draws = std::max<size_t>(1, frames.size());
    // Drawn over each other, nearer ones must come after farther ones; added or multiplied, it makes no difference.
    const int depths = away.by() > 0 && t.landing == (int)sg::Blend::Normal ? std::max(1, std::min(kDepthDraws, kMostDraws / (int)draws)) : 1;
    for (int d = 0; d < depths; ++d) {
        Put(c.depthNow, {(float)focus, (float)defocus, (float)depths, (float)d});
        for (size_t i = 0; i < draws; ++i) {
            const ParticlePicture *art = frames.empty() ? nullptr : &frames[i];
            Put(c.art, {art ? art->u : 1.f, art ? art->v : 1.f, art && art->view ? 1.f : 0.f, art && art->premultiplied ? 1.f : 0.f});
            if (art) Put(c.artCrop, {art->crop[0], art->crop[1], art->crop[2], art->crop[3]});
            c.frameNow[0] = (float)i;
            s.context->UpdateSubresource(s.constants.Get(), 0, nullptr, &c, 0, 0);
            ID3D11ShaderResourceView *views[2]{art ? art->view : nullptr, t.mask};
            s.context->PSSetShaderResources(0, 2, views);
            s.context->DrawInstanced(4, count, 0, 0);
        }
    }
    ID3D11ShaderResourceView *none[2]{};
    s.context->PSSetShaderResources(0, 2, none);
}

}  // namespace animelogon::scene
