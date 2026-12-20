#include "lens.h"

#include <d2d1effectauthor.h>
#include <d2d1effecthelpers.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>
#include <new>

#include "animelogon/log.h"
#include "lens_ps.h"  // built from shaders/lens.hlsl

using Microsoft::WRL::ComPtr;

namespace animelogon::parts {

namespace {

// {9F98028C-1B4B-4F0D-BAD8-D751B5B12BCB}, the effect; {8CFD5FAA-B2D4-46A8-8F61-8AAB2BBC7584}, its shader
constexpr GUID kLens = {0x9f98028c, 0x1b4b, 0x4f0d, {0xba, 0xd8, 0xd7, 0x51, 0xb5, 0xb1, 0x2b, 0xcb}};
constexpr GUID kShader = {0x8cfd5faa, 0xb2d4, 0x46a8, {0x8f, 0x61, 0x8a, 0xab, 0x2b, 0xbc, 0x75, 0x84}};

// The shader's constants, as lens.hlsl lays them out, and then the part of the input the glass covers.
struct Constants {
    float there[12];
    float back[12];
    float inside[4];
    float halfSize[2];
    float radius, width;
    float bend, split;
    float unused[2];
};
static_assert(sizeof(Constants) % 16 == 0);
struct Shape {
    Constants constants;
    D2D1_RECT_L covers;
};

class LensEffect final : public ID2D1EffectImpl, public ID2D1DrawTransform {
public:
    static HRESULT __stdcall Create(IUnknown **out) {
        *out = static_cast<ID2D1EffectImpl *>(new (std::nothrow) LensEffect);
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT SetShape(const BYTE *data, UINT32 size) {
        if (size != sizeof shape_) return E_INVALIDARG;
        memcpy(&shape_, data, sizeof shape_);
        return S_OK;
    }
    HRESULT GetShape(BYTE *data, UINT32 size, UINT32 *actual) const {
        if (actual) *actual = sizeof shape_;
        if (!data || !size) return S_OK;
        if (size < sizeof shape_) return E_NOT_SUFFICIENT_BUFFER;
        memcpy(data, &shape_, sizeof shape_);
        return S_OK;
    }

    // ID2D1EffectImpl
    IFACEMETHODIMP Initialize(ID2D1EffectContext *context, ID2D1TransformGraph *graph) override {
        const HRESULT hr = context->LoadPixelShader(kShader, g_lens_ps, sizeof g_lens_ps);
        return FAILED(hr) ? hr : graph->SetSingleTransformNode(this);
    }
    IFACEMETHODIMP PrepareForRender(D2D1_CHANGE_TYPE) override {
        return info_ ? info_->SetPixelShaderConstantBuffer(reinterpret_cast<const BYTE *>(&shape_.constants), sizeof shape_.constants) : E_FAIL;
    }
    IFACEMETHODIMP SetGraph(ID2D1TransformGraph *) override { return E_NOTIMPL; }

    // ID2D1DrawTransform
    IFACEMETHODIMP SetDrawInfo(ID2D1DrawInfo *info) override {
        info_ = info;
        return info->SetPixelShader(kShader);
    }

    // ID2D1Transform
    IFACEMETHODIMP MapOutputRectToInputRects(const D2D1_RECT_L *, D2D1_RECT_L *inputs, UINT32 count) const override {
        // What any of the glass shows may lie anywhere under it.
        for (UINT32 i = 0; i < count; ++i) inputs[i] = shape_.covers;
        return S_OK;
    }
    IFACEMETHODIMP MapInputRectsToOutputRect(const D2D1_RECT_L *, const D2D1_RECT_L *, UINT32, D2D1_RECT_L *output, D2D1_RECT_L *opaque) override {
        *output = shape_.covers;
        *opaque = {};
        return S_OK;
    }
    IFACEMETHODIMP MapInvalidRect(UINT32, D2D1_RECT_L, D2D1_RECT_L *output) const override {
        *output = shape_.covers;
        return S_OK;
    }

    // ID2D1TransformNode
    IFACEMETHODIMP_(UINT32) GetInputCount() const override { return 1; }

    // IUnknown
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++references_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG left = --references_;
        if (!left) delete this;
        return left;
    }
    IFACEMETHODIMP QueryInterface(REFIID id, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id == __uuidof(ID2D1EffectImpl) || id == __uuidof(IUnknown)) *out = static_cast<ID2D1EffectImpl *>(this);
        else if (id == __uuidof(ID2D1DrawTransform) || id == __uuidof(ID2D1Transform) || id == __uuidof(ID2D1TransformNode))
            *out = static_cast<ID2D1DrawTransform *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

private:
    virtual ~LensEffect() = default;

    std::atomic<ULONG> references_{1};
    ComPtr<ID2D1DrawInfo> info_;
    Shape shape_{};
};

constexpr wchar_t kDescription[] =
    L"<?xml version='1.0'?>"
    L"<Effect>"
    L"<Property name='DisplayName' type='string' value='Lens'/>"
    L"<Property name='Author' type='string' value='AnimeLogon'/>"
    L"<Property name='Category' type='string' value='Distort'/>"
    L"<Property name='Description' type='string' value='What is under a piece of glass, bent by its bevel.'/>"
    L"<Inputs><Input name='Source'/></Inputs>"
    L"<Property name='Shape' type='blob'><Property name='DisplayName' type='string' value='Shape'/></Property>"
    L"</Effect>";

void Rows(const tilt::Projection &p, float (&out)[12]) {
    const double rows[12] = {p.a, p.b, p.c, 0, p.d, p.e, p.f, 0, p.g, p.h, p.i, 0};
    for (int i = 0; i < 12; ++i) out[i] = (float)rows[i];
}

// The projection that undoes `p`; false when nothing does, as of a plane seen from its side.
bool Undone(const tilt::Projection &p, tilt::Projection *out) {
    const double a = p.e * p.i - p.f * p.h, b = p.c * p.h - p.b * p.i, c = p.b * p.f - p.c * p.e;
    const double d = p.f * p.g - p.d * p.i, e = p.a * p.i - p.c * p.g, f = p.c * p.d - p.a * p.f;
    const double g = p.d * p.h - p.e * p.g, h = p.b * p.g - p.a * p.h, i = p.a * p.e - p.b * p.d;
    const double all = p.a * a + p.b * d + p.c * g;
    if (std::abs(all) < 1e-9) return false;
    *out = {a / all, b / all, c / all, d / all, e / all, f / all, g / all, h / all, i / all};
    return true;
}

// The effect, made known to the factory `dc` belongs to the first time one is made there. Null where it cannot be
// had, as on a card that was just reset, which the log says once: the glass is flat until it can.
ComPtr<ID2D1Effect> Make(ID2D1DeviceContext *dc) {
    static std::atomic<bool> told{false};
    ComPtr<ID2D1Effect> effect;
    HRESULT hr = dc->CreateEffect(kLens, &effect);
    if (FAILED(hr)) {
        ComPtr<ID2D1Factory> factory;
        dc->GetFactory(&factory);
        ComPtr<ID2D1Factory1> known;
        const D2D1_PROPERTY_BINDING bindings[] = {D2D1_BLOB_TYPE_BINDING(L"Shape", &LensEffect::SetShape, &LensEffect::GetShape)};
        hr = factory ? factory.As(&known) : E_FAIL;
        if (SUCCEEDED(hr)) hr = known->RegisterEffectFromString(kLens, kDescription, bindings, (UINT32)std::size(bindings), &LensEffect::Create);
        if (SUCCEEDED(hr)) hr = dc->CreateEffect(kLens, &effect);
    }
    if (SUCCEEDED(hr)) return effect;
    if (!told.exchange(true)) ALOG(L"skin: glass is drawn without its bevel (0x%08X)", hr);
    return nullptr;
}

}  // namespace

ComPtr<ID2D1Image> LensOver(ID2D1DeviceContext *dc, ID2D1Image *input, float width, float height, const LensShape &s,
                            std::vector<ComPtr<ID2D1Effect>> *chain) {
    const float least = std::min(s.halfWidth, s.halfHeight);
    if (!input || least < 1.0f || s.width <= 0.0f || s.bend <= 0.0f || width < 1.0f || height < 1.0f) return nullptr;
    Shape shape{};
    Constants &c = shape.constants;
    tilt::Projection back;
    if (!Undone(s.there, &back)) return nullptr;
    Rows(s.there, c.there);
    Rows(back, c.back);
    c.halfSize[0] = s.halfWidth, c.halfSize[1] = s.halfHeight;
    c.width = s.width;
    c.bend = s.bend;
    c.split = s.split;
    // Round a corner tighter than the bevel is wide, the bevel follows a curve as wide as itself: one that
    // followed the corner would meet itself in a crease, which the bend would show.
    c.radius = std::clamp(s.radius, std::min(c.width, least), least);

    const tilt::Box seen = s.there.Covers({-s.halfWidth, -s.halfHeight, s.halfWidth, s.halfHeight});
    shape.covers = {(LONG)std::clamp(std::floor(seen.left) - 1.0, 0.0, (double)width), (LONG)std::clamp(std::floor(seen.top) - 1.0, 0.0, (double)height),
                    (LONG)std::clamp(std::ceil(seen.right) + 1.0, 0.0, (double)width), (LONG)std::clamp(std::ceil(seen.bottom) + 1.0, 0.0, (double)height)};
    if (shape.covers.right <= shape.covers.left || shape.covers.bottom <= shape.covers.top) return nullptr;
    // No further than that is the input there to be sampled (MapOutputRectToInputRects).
    c.inside[0] = shape.covers.left + 0.5f, c.inside[1] = shape.covers.top + 0.5f, c.inside[2] = shape.covers.right - 0.5f, c.inside[3] = shape.covers.bottom - 0.5f;

    const ComPtr<ID2D1Effect> effect = Make(dc);
    if (!effect || FAILED(effect->SetValueByName(L"Shape", D2D1_PROPERTY_TYPE_BLOB, reinterpret_cast<const BYTE *>(&shape), sizeof shape)))
        return nullptr;
    effect->SetInput(0, input);
    chain->push_back(effect);
    ComPtr<ID2D1Image> out;
    effect->GetOutput(&out);
    return out;
}

}  // namespace animelogon::parts
