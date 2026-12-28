#include "animelogon/skinview.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <dwrite_3.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cwchar>
#include <set>
#include <utility>

#include "animelogon/files.h"
#include "animelogon/hanforms.h"
#include "animelogon/log.h"
#include "lens.h"
#include "skinparts.h"

using Microsoft::WRL::ComPtr;

namespace animelogon {
namespace {

constexpr float kUnbounded = 100000.0f;
constexpr size_t kShadows = 4;

D2D1_COLOR_F ColorOf(uint32_t argb, float opacity) {
    return D2D1::ColorF(((argb >> 16) & 0xFF) / 255.0f, ((argb >> 8) & 0xFF) / 255.0f, (argb & 0xFF) / 255.0f,
                        ((argb >> 24) & 0xFF) / 255.0f * opacity);
}

// The point of `box` a format 2 element turns, scales and is placed by: 0..8 row by row from the
// top left, as anchors are.
D2D1_POINT_2F OriginOf(const D2D1_RECT_F &box, int origin) {
    const int column = std::clamp(origin, 0, 8) % 3, row = std::clamp(origin, 0, 8) / 3;
    return D2D1::Point2F(column == 0 ? box.left : column == 1 ? (box.left + box.right) / 2.0f : box.right,
                         row == 0 ? box.top : row == 1 ? (box.top + box.bottom) / 2.0f : box.bottom);
}

// How a format 2 element whose box is `box` is drawn moved, scaled and turned (skin::Live), `px` to
// the em: moved first, then scaled and turned about its origin where it was laid out, so that
// `dy="-1.6" rotate="30"` puts a dial's tick 1.6 em out from the middle, 30 degrees round.
D2D1_MATRIX_3X2_F TurnOf(const skin::Live &live, const D2D1_RECT_F &box, float px) {
    if (!live.Transformed()) return D2D1::IdentityMatrix();
    const D2D1_POINT_2F o = OriginOf(box, live.origin);
    return D2D1::Matrix3x2F::Translation(live.dx * px, live.dy * px) * D2D1::Matrix3x2F::Scale(live.scale, live.scale, o) *
           D2D1::Matrix3x2F::Rotation(live.rotate, o);
}

// How far past `box` it reaches once turned so: the most on any side, or 0.
float SpillOf(const D2D1_MATRIX_3X2_F &m, const D2D1_RECT_F &box) {
    float spill = 0.0f;
    for (const D2D1_POINT_2F &p : {D2D1::Point2F(box.left, box.top), D2D1::Point2F(box.right, box.top),
                                   D2D1::Point2F(box.left, box.bottom), D2D1::Point2F(box.right, box.bottom)}) {
        const float x = p.x * m._11 + p.y * m._21 + m._31, y = p.x * m._12 + p.y * m._22 + m._32;
        spill = std::max({spill, box.left - x, x - box.right, box.top - y, y - box.bottom});
    }
    return std::ceil(spill);
}

// Draws with `turn` added to the context's transform for as long as it lives.
class Turned {
public:
    Turned(ID2D1DeviceContext *dc, const D2D1_MATRIX_3X2_F &turn) : dc_(dc) {
        dc_->GetTransform(&before_);
        dc_->SetTransform(turn * before_);
    }
    ~Turned() { dc_->SetTransform(before_); }

private:
    ID2D1DeviceContext *dc_;
    D2D1_MATRIX_3X2_F before_{};
};

bool HasFamily(IDWriteFactory *write, const std::wstring &family) {
    ComPtr<IDWriteFontCollection> fonts;
    UINT32 index = 0;
    BOOL exists = FALSE;
    return SUCCEEDED(write->GetSystemFontCollection(&fonts)) &&
           SUCCEEDED(fonts->FindFamilyName(family.c_str(), &index, &exists)) && exists;
}

// A bar among a line's texts. DirectWrite lays it out like a character; Direct2D draws it into
// the panel's bitmap while the line is drawn. `lead` is the space before it.
class Bar : public IDWriteInlineObject {
public:
    // A slider's `track` is told where it was drawn.
    Bar(ID2D1DeviceContext *dc, const skin::Text &t, float px, float lead, float axis, float fraction,
        std::shared_ptr<SkinView::Track> track = nullptr)
        : dc_(dc), t_(t), lead_(lead), length_(t.length * px), height_(std::max(1.0f, t.thickness * px)),
          knob_(t.slider ? std::max(0.0f, t.thumb * px) : 0.0f), box_(std::max(height_, knob_)), axis_(axis),
          fraction_(fraction), px_(px), track_(std::move(track)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWriteInlineObject)) {
            *out = static_cast<IDWriteInlineObject *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }

    HRESULT STDMETHODCALLTYPE Draw(void *, IDWriteTextRenderer *, FLOAT x, FLOAT y, BOOL, BOOL, IUnknown *) override {
        // The track in the middle of its box, which a knob larger than it fills.
        const float left = std::round(x + lead_), top = std::round(y + (box_ - height_) / 2.0f);
        const float radius = std::min(t_.radius, 0.5f) * height_;
        const Turned turned(dc_, TurnOf(t_.live, D2D1::RectF(left, top, left + length_, top + height_), px_));
        auto fill = [&](float width, uint32_t color, float opacity) {
            opacity *= t_.live.fade;
            if (width <= 0.0f || opacity <= 0.0f) return;
            ComPtr<ID2D1SolidColorBrush> brush;
            if (FAILED(dc_->CreateSolidColorBrush(ColorOf(color, opacity), &brush))) return;
            const float r = std::min(radius, width / 2.0f);
            dc_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(left, top, left + width, top + height_), r, r),
                                      brush.Get());
        };
        fill(length_, t_.track, t_.trackOpacity);
        fill(length_ * fraction_, t_.color, t_.opacity);
        const float middle = top + height_ / 2.0f;
        if (knob_ > 0.0f && t_.opacity * t_.live.fade > 0.0f) {
            ComPtr<ID2D1SolidColorBrush> brush;
            if (SUCCEEDED(dc_->CreateSolidColorBrush(ColorOf(t_.color, t_.opacity * t_.live.fade), &brush)))
                dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(left + length_ * fraction_, middle), knob_ / 2.0f, knob_ / 2.0f),
                                 brush.Get());
        }
        if (track_) {
            // As far as the context turns it, the line's turn and its own: where a press lands on it.
            D2D1_MATRIX_3X2_F m{};
            dc_->GetTransform(&m);
            auto at = [&](float u, float v) { return D2D1::Point2F(u * m._11 + v * m._21 + m._31, u * m._12 + v * m._22 + m._32); };
            const float grip = std::max(box_, SkinView::kGrip * px_) / 2.0f, ends = std::max(knob_ / 2.0f, 0.1f * px_);
            track_->from = at(left, middle);
            track_->to = at(left + length_, middle);
            track_->corners[0] = at(left - ends, middle - grip);
            track_->corners[1] = at(left + length_ + ends, middle - grip);
            track_->corners[2] = at(left + length_ + ends, middle + grip);
            track_->corners[3] = at(left - ends, middle + grip);
            track_->drawn = true;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS *m) override {
        // Centred `axis` above the line's baseline.
        *m = {lead_ + length_, box_, axis_ + box_ / 2.0f, FALSE};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS *o) override {
        *o = {};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION *before, DWRITE_BREAK_CONDITION *after) override {
        *before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

private:
    virtual ~Bar() = default;
    std::atomic<ULONG> refs_{1};
    ID2D1DeviceContext *dc_;
    skin::Text t_;
    float lead_, length_, height_, knob_, box_, axis_, fraction_, px_;
    std::shared_ptr<SkinView::Track> track_;
};

// What an image or a shape shares with a bar: DirectWrite lays it out like a character, centred on
// `axis` above the line's baseline (about the middle of the figures beside it), and Direct2D
// draws it into the panel's bitmap while the line is drawn, turned as its Live says. `lead` is the
// space before it.
class Boxed : public IDWriteInlineObject {
public:
    Boxed(ID2D1DeviceContext *dc, const skin::Live &live, float px, float lead, float width, float height, float axis)
        : dc_(dc), live_(live), px_(px), lead_(lead), width_(width), height_(height), axis_(axis) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWriteInlineObject)) {
            *out = static_cast<IDWriteInlineObject *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE Draw(void *, IDWriteTextRenderer *, FLOAT x, FLOAT y, BOOL, BOOL, IUnknown *) override {
        const D2D1_RECT_F box = D2D1::RectF(x + lead_, y, x + lead_ + width_, y + height_);
        const Turned turned(dc_, TurnOf(live_, box, px_));
        Paint(box);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS *m) override {
        *m = {lead_ + width_, height_, axis_ + height_ / 2.0f, FALSE};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS *o) override {
        *o = {};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION *before, DWRITE_BREAK_CONDITION *after) override {
        *before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

protected:
    virtual ~Boxed() = default;
    // Draws into `box`, where the line put it.
    virtual void Paint(const D2D1_RECT_F &box) = 0;

    ID2D1DeviceContext *dc_;
    skin::Live live_;
    float px_;

private:
    std::atomic<ULONG> refs_{1};
    float lead_, width_, height_, axis_;
};

// An image in its box: whole inside it (as large as fits, its proportions kept, centred), covering
// it (cut at the sides), or stretched to it; its corners rounded `radius` pixels, or cut to the
// ellipse inside the box.
void PaintImage(ID2D1DeviceContext *dc, ID2D1Bitmap1 *bitmap, const D2D1_RECT_F &box, float radius, float opacity, skin::Fit fit,
                bool ellipse) {
    const D2D1_SIZE_F size = bitmap->GetSize();
    const float bw = box.right - box.left, bh = box.bottom - box.top;
    if (size.width <= 0 || size.height <= 0 || bw <= 0 || bh <= 0 || opacity <= 0.0f) return;
    float sx = bw / size.width, sy = bh / size.height;
    if (fit == skin::Fit::Contain) sx = sy = std::min(sx, sy);
    else if (fit == skin::Fit::Cover) sx = sy = std::max(sx, sy);
    const float w = size.width * sx, h = size.height * sy;
    const D2D1_RECT_F at = D2D1::RectF(box.left + (bw - w) / 2, box.top + (bh - h) / 2, box.left + (bw + w) / 2,
                                       box.top + (bh + h) / 2);
    // What shows of it: all of it inside the box, cut to the box when it covers it.
    const D2D1_RECT_F shown = D2D1::RectF(std::max(at.left, box.left), std::max(at.top, box.top),
                                          std::min(at.right, box.right), std::min(at.bottom, box.bottom));
    if (radius <= 0.0f && !ellipse && fit != skin::Fit::Cover) {
        dc->DrawBitmap(bitmap, at, opacity, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        return;
    }
    // Cut to a shape: the image as a brush, laid over the shape it fills.
    ComPtr<ID2D1BitmapBrush1> brush;
    const D2D1_BITMAP_BRUSH_PROPERTIES1 props = D2D1::BitmapBrushProperties1(
        D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    if (FAILED(dc->CreateBitmapBrush(bitmap, &props, nullptr, &brush))) return;
    brush->SetOpacity(opacity);
    brush->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy) * D2D1::Matrix3x2F::Translation(at.left, at.top));
    if (ellipse) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F((shown.left + shown.right) / 2, (shown.top + shown.bottom) / 2),
                                      (shown.right - shown.left) / 2, (shown.bottom - shown.top) / 2),
                        brush.Get());
        return;
    }
    const float r = std::min(radius, std::min(shown.right - shown.left, shown.bottom - shown.top) / 2.0f);
    dc->FillRoundedRectangle(D2D1::RoundedRect(shown, r, r), brush.Get());
}

class Sprite : public Boxed {
public:
    Sprite(ID2D1DeviceContext *dc, ID2D1Factory *factory, ComPtr<ID2D1Bitmap1> bitmap, const skin::Text &t, float px,
           float lead, float width, float height, float axis)
        : Boxed(dc, t.live, px, lead, width, height, axis), factory_(factory), bitmap_(std::move(bitmap)),
          radius_(t.radius * px), opacity_(t.opacity * t.live.fade), fit_(t.fit), ellipse_(t.ellipse) {}

protected:
    void Paint(const D2D1_RECT_F &box) override { PaintImage(dc_, bitmap_.Get(), box, radius_, opacity_, fit_, ellipse_); }

private:
    ID2D1Factory *factory_;
    ComPtr<ID2D1Bitmap1> bitmap_;
    float radius_, opacity_;
    skin::Fit fit_;
    bool ellipse_;
};

// A path shape's geometry: its data (skin::ParsePath) fitted inside `box`, from its viewbox or
// its own bounds, its proportions kept and centred. Null when it does not read.
ComPtr<ID2D1PathGeometry> PathIn(ID2D1Factory *factory, const skin::Text &t, const D2D1_RECT_F &box) {
    std::vector<skin::PathStep> steps;
    if (!factory || !skin::ParsePath(t.path, &steps)) return nullptr;
    float vx = t.viewbox[0], vy = t.viewbox[1], vw = t.viewbox[2], vh = t.viewbox[3];
    if (vw <= 0 || vh <= 0) {  // its own bounds, from every point it names
        float x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
        for (const skin::PathStep &s : steps)
            for (int k = 0; k < (s.kind == skin::PathStep::Kind::Cubic ? 3 : s.kind == skin::PathStep::Kind::Close ? 0 : 1); ++k)
                x0 = std::min(x0, s.x[k]), y0 = std::min(y0, s.y[k]), x1 = std::max(x1, s.x[k]), y1 = std::max(y1, s.y[k]);
        if (x0 > x1) return nullptr;
        vx = x0, vy = y0, vw = std::max(x1 - x0, 1e-3f), vh = std::max(y1 - y0, 1e-3f);
    }
    const float bw = box.right - box.left, bh = box.bottom - box.top;
    const float scale = std::min(bw / vw, bh / vh);
    const float ox = box.left + (bw - vw * scale) / 2 - vx * scale, oy = box.top + (bh - vh * scale) / 2 - vy * scale;
    auto at = [&](float x, float y) { return D2D1::Point2F(ox + x * scale, oy + y * scale); };
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return nullptr;
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    bool open = false;
    for (const skin::PathStep &s : steps) {
        switch (s.kind) {
        case skin::PathStep::Kind::Move:
            if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->BeginFigure(at(s.x[0], s.y[0]), D2D1_FIGURE_BEGIN_FILLED);
            open = true;
            break;
        case skin::PathStep::Kind::Line:
            if (open) sink->AddLine(at(s.x[0], s.y[0]));
            break;
        case skin::PathStep::Kind::Cubic:
            if (open) sink->AddBezier(D2D1::BezierSegment(at(s.x[0], s.y[0]), at(s.x[1], s.y[1]), at(s.x[2], s.y[2])));
            break;
        case skin::PathStep::Kind::Close:
            if (open) sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            open = false;
            break;
        }
    }
    if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
    return SUCCEEDED(sink->Close()) ? path : nullptr;
}

// A shape (skin::Text's figure) drawn in its box.
class Figure : public Boxed {
public:
    Figure(ID2D1DeviceContext *dc, ID2D1Factory *factory, const skin::Text &t, float px, float lead, float width,
           float height, float axis)
        : Boxed(dc, t.live, px, lead, width, height, axis), factory_(factory), t_(t) {}

protected:
    // A plain colour, or the shape's gradient across `box` along its angle.
    ComPtr<ID2D1Brush> Fill(const D2D1_RECT_F &box, float opacity) {
        if (opacity <= 0.0f) return nullptr;
        if (t_.fill.size() < 2) {
            ComPtr<ID2D1SolidColorBrush> solid;
            dc_->CreateSolidColorBrush(ColorOf(t_.fill.empty() ? t_.color : t_.fill.front().color, opacity), &solid);
            return solid;
        }
        std::vector<D2D1_GRADIENT_STOP> stops;
        for (const skin::Stop &s : t_.fill) stops.push_back({s.at, ColorOf(s.color, 1.0f)});
        // From one side of the box to the other along the angle (0 up, 90 to the right).
        const float a = t_.angle * 3.14159265f / 180.0f, dx = std::sin(a), dy = -std::cos(a);
        const D2D1_POINT_2F c = D2D1::Point2F((box.left + box.right) / 2, (box.top + box.bottom) / 2);
        const float reach = std::fabs(dx) * (box.right - box.left) / 2 + std::fabs(dy) * (box.bottom - box.top) / 2;
        ComPtr<ID2D1GradientStopCollection> collection;
        ComPtr<ID2D1LinearGradientBrush> linear;
        if (FAILED(dc_->CreateGradientStopCollection(stops.data(), (UINT32)stops.size(), D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                                                     &collection)) ||
            FAILED(dc_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(c.x - dx * reach, c.y - dy * reach),
                                                    D2D1::Point2F(c.x + dx * reach, c.y + dy * reach)),
                collection.Get(), &linear)))
            return nullptr;
        linear->SetOpacity(opacity);
        return linear;
    }

    // Dashes along an outline `width` pixels wide, or solid; round caps for open figures.
    ComPtr<ID2D1StrokeStyle> Stroke(float width, bool round) {
        if (t_.dash.empty() && !round) return nullptr;
        std::vector<float> dashes;
        // Direct2D measures dashes in stroke widths.
        for (float d : t_.dash) dashes.push_back(std::max(0.0f, d * px_ / std::max(width, 0.01f)));
        ComPtr<ID2D1StrokeStyle> style;
        const D2D1_CAP_STYLE cap = round ? D2D1_CAP_STYLE_ROUND : D2D1_CAP_STYLE_FLAT;
        factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(cap, cap, cap, round ? D2D1_LINE_JOIN_ROUND : D2D1_LINE_JOIN_MITER, 10.0f,
                                                                dashes.empty() ? D2D1_DASH_STYLE_SOLID : D2D1_DASH_STYLE_CUSTOM),
                                    dashes.empty() ? nullptr : dashes.data(), (UINT32)dashes.size(), &style);
        return style;
    }

    void Paint(const D2D1_RECT_F &box) override {
        auto brush = [&](uint32_t color, float opacity) {
            ComPtr<ID2D1SolidColorBrush> b;
            if (opacity > 0.0f) dc_->CreateSolidColorBrush(ColorOf(color, opacity), &b);
            return b;
        };
        const float fade = t_.live.fade;
        const float w = box.right - box.left, h = box.bottom - box.top;
        if (t_.chart) {
            Chart(box, fade);
            return;
        }
        const ComPtr<ID2D1Brush> fill = Fill(box, t_.opacity * fade);
        const float strokeWidth = t_.strokeWidth * px_;
        const ComPtr<ID2D1SolidColorBrush> outline = strokeWidth > 0.0f ? brush(t_.stroke, t_.strokeOpacity * fade) : nullptr;
        if (t_.figure == L"line") {
            if (fill) dc_->FillRectangle(box, fill.Get());
            return;
        }
        if (t_.figure == L"path") {
            const ComPtr<ID2D1PathGeometry> path = PathIn(factory_, t_, box);
            if (!path) return;
            if (fill) dc_->FillGeometry(path.Get(), fill.Get());
            if (outline) dc_->DrawGeometry(path.Get(), outline.Get(), strokeWidth, Stroke(strokeWidth, true).Get());
            return;
        }
        if (t_.figure == L"ring" || t_.figure == L"arc") {
            const float thickness = std::max(1.0f, t_.thickness * px_);
            const float r = std::max(0.5f, std::min(w, h) / 2.0f - thickness / 2.0f);
            const D2D1_POINT_2F c = D2D1::Point2F(box.left + w / 2.0f, box.top + h / 2.0f);
            const ComPtr<ID2D1StrokeStyle> dashes = t_.dash.empty() ? nullptr : Stroke(thickness, false);
            // A ring has a track all the way round, in the stroke's colour.
            if (t_.figure == L"ring")
                if (const auto track = brush(t_.stroke, t_.strokeOpacity * fade))
                    dc_->DrawEllipse(D2D1::Ellipse(c, r, r), track.Get(), thickness, dashes.Get());
            const float sweep = std::clamp(t_.sweep, -360.0f, 360.0f);
            if (!fill || sweep == 0.0f) return;
            if (std::fabs(sweep) >= 360.0f) {
                dc_->DrawEllipse(D2D1::Ellipse(c, r, r), fill.Get(), thickness, dashes.Get());
                return;
            }
            auto at = [&](float degrees) {
                const float a = degrees * 3.14159265f / 180.0f;  // 0 at the top, clockwise
                return D2D1::Point2F(c.x + r * std::sin(a), c.y - r * std::cos(a));
            };
            ComPtr<ID2D1PathGeometry> arc;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(factory_->CreatePathGeometry(&arc)) || FAILED(arc->Open(&sink))) return;
            sink->BeginFigure(at(t_.start), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(D2D1::ArcSegment(at(t_.start + sweep), D2D1::SizeF(r, r), 0.0f,
                                          sweep > 0 ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                          std::fabs(sweep) > 180.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (FAILED(sink->Close())) return;
            dc_->DrawGeometry(arc.Get(), fill.Get(), thickness, dashes.Get());
            return;
        }
        // An outline is drawn inside the box, so the shape keeps its size.
        const float inset = outline ? strokeWidth / 2.0f : 0.0f;
        const D2D1_RECT_F inner = D2D1::RectF(box.left + inset, box.top + inset, box.right - inset, box.bottom - inset);
        if (inner.right <= inner.left || inner.bottom <= inner.top) return;
        const ComPtr<ID2D1StrokeStyle> dashes = outline && !t_.dash.empty() ? Stroke(strokeWidth, false) : nullptr;
        if (t_.figure == L"ellipse") {
            const D2D1_ELLIPSE e = D2D1::Ellipse(D2D1::Point2F((inner.left + inner.right) / 2, (inner.top + inner.bottom) / 2),
                                                 (inner.right - inner.left) / 2, (inner.bottom - inner.top) / 2);
            if (fill) dc_->FillEllipse(e, fill.Get());
            if (outline) dc_->DrawEllipse(e, outline.Get(), strokeWidth, dashes.Get());
            return;
        }
        const float r = std::min(t_.radius * px_, std::min(inner.right - inner.left, inner.bottom - inner.top) / 2.0f);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(inner, r, r);
        if (fill) dc_->FillRoundedRectangle(rr, fill.Get());
        if (outline) dc_->DrawRoundedRectangle(rr, outline.Get(), strokeWidth, dashes.Get());
    }

private:
    // A <chart> (skin::Text's chart) in its box: bars from the baseline, or a line through the
    // values with, for an area, the room between it and the baseline filled. The baseline is the
    // bottom, or the level of zero when the range runs from below zero to above it.
    void Chart(const D2D1_RECT_F &box, float fade) {
        const std::vector<float> &values = t_.series;
        if (values.empty() || box.right <= box.left || box.bottom <= box.top) return;
        float low = t_.low, high = t_.high;
        if (low == skin::kChartAuto || high == skin::kChartAuto) {
            float least = FLT_MAX, most = -FLT_MAX;
            for (float v : values)
                if (v != skin::kChartGap) least = std::min(least, v), most = std::max(most, v);
            if (least > most) return;  // nothing but gaps
            if (low == skin::kChartAuto) low = least;
            if (high == skin::kChartAuto) high = most;
        }
        if (high <= low) {  // one value throughout: a level line across the middle
            const float mid = (low + high) / 2.0f;
            low = mid - 0.5f, high = mid + 0.5f;
        }
        const bool bars = t_.plot == L"bar", area = t_.plot == L"area";
        const size_t n = values.size(), slots = std::max(n, (size_t)std::max(t_.slots, 0));
        const size_t offset = slots - n;  // the values stand at the right
        // A line keeps half its width inside the box, so that nothing of it is cut off.
        const float lineWidth = bars ? 0.0f : std::max(0.0f, t_.strokeWidth * px_);
        const float inset = lineWidth / 2.0f;
        const D2D1_RECT_F in = D2D1::RectF(box.left + inset, box.top + inset, box.right - inset, box.bottom - inset);
        if (in.right <= in.left || in.bottom <= in.top) return;
        auto y = [&](float v) { return in.bottom - std::clamp((v - low) / (high - low), 0.0f, 1.0f) * (in.bottom - in.top); };
        const float base = low < 0.0f && high > 0.0f ? y(0.0f) : high <= 0.0f ? in.top : in.bottom;
        if (bars) {
            const ComPtr<ID2D1Brush> brush = Fill(box, t_.opacity * fade);
            if (!brush) return;
            const float place = (in.right - in.left) / (float)slots, gap = place * std::clamp(t_.gap, 0.0f, 0.95f);
            for (size_t i = 0; i < n; ++i) {
                if (values[i] == skin::kChartGap) continue;
                const float left = in.left + (float)(i + offset) * place + gap / 2.0f, right = left + place - gap;
                const float top = std::min(base, y(values[i])), bottom = std::max(base, y(values[i]));
                if (right <= left || bottom - top < 0.5f) continue;
                const float r = std::min(t_.radius * px_, std::min(right - left, bottom - top) / 2.0f);
                dc_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(left, top, right, bottom), r, r), brush.Get());
            }
            return;
        }
        auto x = [&](size_t i) {
            return slots > 1 ? in.left + (float)(i + offset) * (in.right - in.left) / (float)(slots - 1) : (in.left + in.right) / 2.0f;
        };
        // Each run of values without a gap is one figure.
        std::vector<std::vector<D2D1_POINT_2F>> runs(1);
        for (size_t i = 0; i < n; ++i) {
            if (values[i] == skin::kChartGap) {
                if (!runs.back().empty()) runs.emplace_back();
                continue;
            }
            runs.back().push_back(D2D1::Point2F(x(i), y(values[i])));
        }
        // Through the points: straight, or curved (Catmull-Rom as Béziers), the curve's handles kept
        // within the box so that it never swings out of it.
        auto trace = [&](ID2D1GeometrySink *sink, const std::vector<D2D1_POINT_2F> &p) {
            for (size_t i = 1; i < p.size(); ++i) {
                if (!t_.smooth) {
                    sink->AddLine(p[i]);
                    continue;
                }
                const D2D1_POINT_2F &a = p[i > 1 ? i - 2 : 0], &b = p[i - 1], &c = p[i], &d = p[i + 1 < p.size() ? i + 1 : i];
                auto within = [&](float v) { return std::clamp(v, in.top, in.bottom); };
                sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(b.x + (c.x - a.x) / 6.0f, within(b.y + (c.y - a.y) / 6.0f)),
                                                    D2D1::Point2F(c.x - (d.x - b.x) / 6.0f, within(c.y - (d.y - b.y) / 6.0f)), c));
            }
        };
        const ComPtr<ID2D1Brush> line = lineWidth > 0.0f ? Fill(box, t_.opacity * fade) : nullptr;
        const ComPtr<ID2D1Brush> under = area ? Fill(box, t_.opacity * std::clamp(t_.fillOpacity, 0.0f, 1.0f) * fade) : nullptr;
        const ComPtr<ID2D1StrokeStyle> style = line ? Stroke(lineWidth, true) : nullptr;
        for (const std::vector<D2D1_POINT_2F> &p : runs) {
            if (p.empty()) continue;
            if (p.size() == 1) {  // a value alone between gaps: a dot
                if (line) dc_->FillEllipse(D2D1::Ellipse(p[0], lineWidth / 2.0f, lineWidth / 2.0f), line.Get());
                continue;
            }
            if (under) {
                ComPtr<ID2D1PathGeometry> geometry;
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(factory_->CreatePathGeometry(&geometry)) && SUCCEEDED(geometry->Open(&sink))) {
                    sink->BeginFigure(D2D1::Point2F(p.front().x, base), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(p.front());
                    trace(sink.Get(), p);
                    sink->AddLine(D2D1::Point2F(p.back().x, base));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    if (SUCCEEDED(sink->Close())) dc_->FillGeometry(geometry.Get(), under.Get());
                }
            }
            if (line) {
                ComPtr<ID2D1PathGeometry> geometry;
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(factory_->CreatePathGeometry(&geometry)) && SUCCEEDED(geometry->Open(&sink))) {
                    sink->BeginFigure(p.front(), D2D1_FIGURE_BEGIN_HOLLOW);
                    trace(sink.Get(), p);
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    if (SUCCEEDED(sink->Close())) dc_->DrawGeometry(geometry.Get(), line.Get(), lineWidth, style.Get());
                }
            }
        }
    }

    ID2D1Factory *factory_;
    skin::Text t_;
};

// A spectrum's room in a line. DirectWrite lays it out like a character -- as wide as the spectrum
// and as tall, standing on the line's baseline -- and the panel's bitmap keeps it empty: the bands
// move with the sound, so they are drawn every frame apart from the text (SkinView::Draw). Drawing
// the line only says where the room was put. A line's stroke reaches past the room by half its
// width, and `overhang` says so, so that the panel's bitmap is large enough for it.
class Room : public IDWriteInlineObject {
public:
    // `baseline`: how far down from its top the line's baseline is; negative stands it on the
    // baseline. A scrolling text's room has the text's own.
    Room(float lead, float width, float height, float overhang, std::shared_ptr<D2D1_POINT_2F> at, float baseline = -1.0f)
        : lead_(lead), width_(width), height_(height), overhang_(overhang), at_(std::move(at)),
          baseline_(baseline < 0.0f ? height : baseline) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWriteInlineObject)) {
            *out = static_cast<IDWriteInlineObject *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }

    HRESULT STDMETHODCALLTYPE Draw(void *, IDWriteTextRenderer *, FLOAT x, FLOAT y, BOOL, BOOL, IUnknown *) override {
        *at_ = D2D1::Point2F(x + lead_, y);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS *m) override {
        *m = {lead_ + width_, height_, baseline_, FALSE};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS *o) override {
        *o = {overhang_, overhang_, overhang_, overhang_};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION *before, DWRITE_BREAK_CONDITION *after) override {
        *before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

private:
    virtual ~Room() = default;
    std::atomic<ULONG> refs_{1};
    float lead_, width_, height_, overhang_;
    std::shared_ptr<D2D1_POINT_2F> at_;
    float baseline_;
};

// Bezier segments through `points`, from the first (where the figure already is) to the last: a
// Catmull-Rom curve, kept between `top` and `bottom` so that it never swings past the room.
void Through(ID2D1GeometrySink *sink, const std::vector<D2D1_POINT_2F> &points, bool backwards, float top, float bottom) {
    const size_t n = points.size();
    auto at = [&](ptrdiff_t i) {
        i = std::clamp<ptrdiff_t>(i, 0, (ptrdiff_t)n - 1);
        return points[backwards ? n - 1 - (size_t)i : (size_t)i];
    };
    for (ptrdiff_t i = 0; i + 1 < (ptrdiff_t)n; ++i) {
        const D2D1_POINT_2F p0 = at(i - 1), p1 = at(i), p2 = at(i + 1), p3 = at(i + 2);
        const D2D1_POINT_2F c1 = D2D1::Point2F(p1.x + (p2.x - p0.x) / 6.0f, std::clamp(p1.y + (p2.y - p0.y) / 6.0f, top, bottom));
        const D2D1_POINT_2F c2 = D2D1::Point2F(p2.x - (p3.x - p1.x) / 6.0f, std::clamp(p2.y - (p3.y - p1.y) / 6.0f, top, bottom));
        sink->AddBezier(D2D1::BezierSegment(c1, c2, p2));
    }
}

// Draws a text layout's letters as filled outlines, each first stroked `width` pixels outside its
// edge (twice as wide, centred on the edge, then covered on the inside by the fill), so that words
// have an outline of their own. Lines through the words are filled the same way.
class Outliner : public IDWriteTextRenderer {
public:
    Outliner(ID2D1DeviceContext *dc, ID2D1Factory *factory, ID2D1Brush *fill, ID2D1Brush *outline, float width,
             ID2D1StrokeStyle *round)
        : dc_(dc), factory_(factory), fill_(fill), outline_(outline), width_(width), round_(round) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWritePixelSnapping) || id == __uuidof(IDWriteTextRenderer)) {
            *out = static_cast<IDWriteTextRenderer *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void *, BOOL *disabled) override {
        *disabled = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void *, DWRITE_MATRIX *m) override {
        D2D1_MATRIX_3X2_F t{};
        dc_->GetTransform(&t);
        *m = {t._11, t._12, t._21, t._22, t._31, t._32};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void *, FLOAT *pixels) override {
        *pixels = 1.0f;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void *, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN *run,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION *, IUnknown *) override {
        ComPtr<ID2D1PathGeometry> path;
        ComPtr<ID2D1GeometrySink> sink;
        ComPtr<ID2D1TransformedGeometry> moved;
        if (FAILED(factory_->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return E_FAIL;
        HRESULT hr = run->fontFace->GetGlyphRunOutline(run->fontEmSize, run->glyphIndices, run->glyphAdvances, run->glyphOffsets,
                                                       run->glyphCount, run->isSideways, run->bidiLevel % 2, sink.Get());
        if (SUCCEEDED(hr)) hr = sink->Close();
        if (SUCCEEDED(hr)) hr = factory_->CreateTransformedGeometry(path.Get(), D2D1::Matrix3x2F::Translation(x, y), &moved);
        if (FAILED(hr)) return hr;
        if (outline_) dc_->DrawGeometry(moved.Get(), outline_, 2.0f * width_, round_);
        dc_->FillGeometry(moved.Get(), fill_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void *, FLOAT x, FLOAT y, const DWRITE_UNDERLINE *u, IUnknown *) override {
        Bar(D2D1::RectF(x, y + u->offset, x + u->width, y + u->offset + u->thickness));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void *, FLOAT x, FLOAT y, const DWRITE_STRIKETHROUGH *s, IUnknown *) override {
        Bar(D2D1::RectF(x, y + s->offset, x + s->width, y + s->offset + s->thickness));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void *context, FLOAT x, FLOAT y, IDWriteInlineObject *object, BOOL sideways,
                                               BOOL rtl, IUnknown *effect) override {
        return object->Draw(context, this, x, y, sideways, rtl, effect);
    }

private:
    virtual ~Outliner() = default;
    void Bar(const D2D1_RECT_F &r) {
        if (outline_) dc_->DrawRectangle(r, outline_, 2.0f * width_, round_);
        dc_->FillRectangle(r, fill_);
    }

    std::atomic<ULONG> refs_{1};
    ID2D1DeviceContext *dc_;
    ID2D1Factory *factory_;
    ID2D1Brush *fill_, *outline_;
    float width_;
    ID2D1StrokeStyle *round_;
};

// A text laid out on its own and held in its line like a character, as a bar is: one that sits
// above or below the line's baseline (`rise`; DirectWrite has no baseline shift), is turned, has an
// outline or a glow, or wraps onto more lines. Its box is the text's own, raised, so the line makes
// room for it; its ink is the text's ink, untouched by how it is turned, so turning it moves
// nothing else (SkinView::Lay makes the panel's bitmap large enough for it).
class Apart : public IDWriteInlineObject {
public:
    struct Look {
        ComPtr<ID2D1Brush> fill, outline;
        float outlineWidth = 0.0f;  // pixels
        ComPtr<ID2D1Image> glow;    // the words alone, for their glow; null: none
        float glowBlur = 0.0f;      // pixels: the glow's standard deviation
        D2D1_COLOR_F glowColor{};
        ID2D1StrokeStyle *round = nullptr;
        ID2D1Factory *factory = nullptr;
        skin::Live live;
        float px = 0.0f;
    };

    Apart(ID2D1DeviceContext *dc, ComPtr<IDWriteTextLayout> layout, Look look, float lead, float rise)
        : dc_(dc), layout_(std::move(layout)), look_(std::move(look)), lead_(lead), rise_(rise) {
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(layout_->GetMetrics(&m))) {
            width_ = m.widthIncludingTrailingWhitespace;
            height_ = m.height;
        }
        // The first line's baseline is the one that sits on the line around it.
        UINT32 count = 0;
        layout_->GetLineMetrics(nullptr, 0, &count);
        std::vector<DWRITE_LINE_METRICS> lines(std::max<UINT32>(count, 1));
        if (count && SUCCEEDED(layout_->GetLineMetrics(lines.data(), count, &count))) baseline_ = lines[0].baseline;
        // Overhangs are measured against the layout's box, so the box is made the text's own.
        layout_->SetMaxWidth(std::max(1.0f, width_));
        layout_->SetMaxHeight(std::max(1.0f, height_));
        layout_->GetOverhangMetrics(&ink_);
    }

    float width() const { return width_; }
    float height() const { return height_; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWriteInlineObject)) {
            *out = static_cast<IDWriteInlineObject *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }

    HRESULT STDMETHODCALLTYPE Draw(void *, IDWriteTextRenderer *, FLOAT x, FLOAT y, BOOL, BOOL, IUnknown *) override {
        // The box's top is the text's top: its baseline lands `rise` above the line's.
        const D2D1_POINT_2F at = D2D1::Point2F(x + lead_, y);
        const Turned turned(dc_, TurnOf(look_.live, D2D1::RectF(at.x, at.y, at.x + width_, at.y + height_), look_.px));
        if (look_.glow) {
            ComPtr<ID2D1Effect> glow;
            if (SUCCEEDED(dc_->CreateEffect(CLSID_D2D1Shadow, &glow))) {
                glow->SetInput(0, look_.glow.Get());
                glow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, std::max(0.5f, look_.glowBlur));
                const D2D1_COLOR_F &c = look_.glowColor;
                glow->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(c.r, c.g, c.b, c.a));
                dc_->DrawImage(glow.Get(), at);
            }
        }
        if (look_.outlineWidth > 0.0f && look_.outline && look_.factory) {
            ComPtr<Outliner> outliner;
            outliner.Attach(new Outliner(dc_, look_.factory, look_.fill.Get(), look_.outline.Get(), look_.outlineWidth, look_.round));
            layout_->Draw(nullptr, outliner.Get(), at.x, at.y);
            return S_OK;
        }
        dc_->DrawTextLayout(at, layout_.Get(), look_.fill.Get());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS *m) override {
        *m = {lead_ + width_, height_, baseline_ + rise_, FALSE};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS *o) override {
        *o = {ink_.left - lead_, ink_.top, ink_.right, ink_.bottom};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION *before, DWRITE_BREAK_CONDITION *after) override {
        *before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

private:
    virtual ~Apart() = default;
    std::atomic<ULONG> refs_{1};
    ID2D1DeviceContext *dc_;
    ComPtr<IDWriteTextLayout> layout_;
    Look look_;
    float lead_, rise_;
    float width_ = 0.0f, height_ = 0.0f, baseline_ = 0.0f;
    DWRITE_OVERHANG_METRICS ink_{};
};
// The colour a gradient has at `x` (0 to 1): mixed between the stops either side of it.
D2D1_COLOR_F ColorAt(const std::vector<skin::Stop> &stops, float x) {
    if (stops.empty()) return D2D1::ColorF(D2D1::ColorF::White);
    if (x <= stops.front().at) return ColorOf(stops.front().color, 1.0f);
    for (size_t i = 1; i < stops.size(); ++i) {
        if (x > stops[i].at) continue;
        const D2D1_COLOR_F a = ColorOf(stops[i - 1].color, 1.0f), b = ColorOf(stops[i].color, 1.0f);
        const float span = stops[i].at - stops[i - 1].at, t = span > 0.0f ? (x - stops[i - 1].at) / span : 1.0f;
        return D2D1::ColorF(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
    }
    return ColorOf(stops.back().color, 1.0f);
}

// Stops of a gradient `length` pixels long, where one colour ends at the very place another begins mixed
// across a pixel there, so that the edge between the two is as smooth as a shape's.
std::vector<skin::Stop> Smooth(const std::vector<skin::Stop> &stops, float length) {
    std::vector<skin::Stop> out;
    for (size_t i = 0; i < stops.size();) {
        size_t last = i;
        while (last + 1 < stops.size() && stops[last + 1].at == stops[i].at) ++last;
        if (last == i) {
            out.push_back(stops[i++]);
            continue;
        }
        // No further than halfway to the stops either side, nor past the gradient's ends.
        const float at = stops[i].at, half = 0.5f / std::max(1.0f, length);
        const float before = i ? (at - stops[i - 1].at) / 2.0f : at, after = last + 1 < stops.size() ? (stops[last + 1].at - at) / 2.0f : 1.0f - at;
        out.push_back({at - std::min(half, before), stops[i].color});
        out.push_back({at + std::min(half, after), stops[last].color});
        i = last + 1;
    }
    return out;
}

// Whether a colour of a gradient ends at the very place another begins.
bool HasEdges(const std::vector<skin::Stop> &stops) {
    for (size_t i = 1; i < stops.size(); ++i)
        if (stops[i].at == stops[i - 1].at) return true;
    return false;
}

// A ring spectrum's circles in its box, as distances from its centre in pixels: the outer one as
// large as the box's shorter side allows, the inner one `inner` of it.
void RingOf(const D2D1_RECT_F &box, const skin::Spectrum &a, float *inner, float *outer) {
    *outer = std::max(1.0f, std::min(box.right - box.left, box.bottom - box.top) / 2.0f);
    *inner = *outer * std::clamp(a.inner, 0.0f, 0.95f);
}

// How large a spectrum's dots are in its box: as wide as a band's lane in a row; in a ring as wide as a
// lane would be on the circle halfway out, where the dots mostly are, rather than on the inner one, where
// they would be small. Never larger than a lane is long.
float DotSize(const D2D1_RECT_F &box, const skin::Spectrum &a) {
    const float n = (float)std::clamp(a.bands, 1, 256), filled = 1.0f - std::clamp(a.gap, 0.0f, 0.95f);
    float room = box.bottom - box.top, wide = std::max(1.0f, (box.right - box.left) / n * filled);
    if (a.ring) {
        float inner = 0.0f, outer = 0.0f;
        RingOf(box, a, &inner, &outer);
        room = outer - inner;
        wide = (inner + outer) * std::sin(3.14159265f / n) * filled;
    }
    return std::min(a.direction == skin::Direction::Both ? room / 2.0f : room, wide);
}

// To 1 and back: x as it goes 0..1, then 1..0 as it goes 1..2, and so on.
float Mirrored(float x) {
    x = std::fmod(x, 2.0f);
    if (x < 0.0f) x += 2.0f;
    return x > 1.0f ? 2.0f - x : x;
}

// The colours of a ring spectrum's line or area: round the ring's centre, from where the bands start
// to where they reach (both ways from the circle between its circles, for `both`), moved `phase`
// along the gradient as its colours flow and mirrored beyond its ends. Sampled finely enough between
// the circles that no steps show: at every pixel where one colour ends and another begins.
Microsoft::WRL::ComPtr<ID2D1Brush> RadialBrush(ID2D1DeviceContext *dc, const D2D1_RECT_F &box, const skin::Spectrum &a, float phase) {
    float inner = 0.0f, outer = 0.0f;
    RingOf(box, a, &inner, &outer);
    const float room = std::max(1e-3f, outer - inner), between = (inner + outer) / 2.0f;
    const int samples = HasEdges(a.stops) ? std::clamp((int)std::ceil(room), 32, 512) : 32;
    std::vector<D2D1_GRADIENT_STOP> stops;
    for (int i = 0; i <= samples; ++i) {
        const float r = inner + room * (float)i / (float)samples;
        const float along = a.direction == skin::Direction::Down   ? (outer - r) / room
                            : a.direction == skin::Direction::Both ? std::abs(r - between) * 2.0f / room
                                                                   : (r - inner) / room;
        stops.push_back({r / outer, ColorAt(a.stops, Mirrored(along + 2.0f * phase))});
    }
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
    Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> radial;
    const D2D1_POINT_2F centre = D2D1::Point2F((box.left + box.right) / 2.0f, (box.top + box.bottom) / 2.0f);
    if (FAILED(dc->CreateGradientStopCollection(stops.data(), (UINT32)stops.size(), D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &collection)) ||
        FAILED(dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(centre, D2D1::Point2F(), outer, outer),
                                             collection.Get(), &radial)))
        return nullptr;
    return radial;
}

// The outline of a ring's line: the bands' shares of their reach, smoothed round the circle so that
// neighbouring bands rise and fall together in broad swells rather than a tooth each, then read at
// `count` evenly spaced angles, between the bands as well as at them. A share is how far out the
// line lies there; read between bands as a radius, the line is a circle bent outward and in, never
// the corners of a polygon rounded off.
std::vector<float> Swells(const std::vector<float> &shares, float spread, int count) {
    const int n = (int)shares.size();
    std::vector<float> out((size_t)std::max(count, 0), 0.0f);
    if (n == 0 || count <= 0) return out;
    auto wrap = [n](int i) { return (size_t)((i % n + n) % n); };
    // A bell of `spread` bands either side, round the circle (wrapping, so the band before the
    // first is the last).
    std::vector<float> smooth((size_t)n);
    const int reach = std::min(n / 2, (int)std::ceil(spread * 3.0f));
    std::vector<float> bell((size_t)reach + 1);
    for (int k = 0; k <= reach; ++k) bell[(size_t)k] = spread > 0.0f ? std::exp(-0.5f * (float)(k * k) / (spread * spread)) : (k == 0);
    for (int j = 0; j < n; ++j) {
        float sum = shares[(size_t)j] * bell[0], weight = bell[0];
        for (int k = 1; k <= reach; ++k) {
            sum += (shares[wrap(j - k)] + shares[wrap(j + k)]) * bell[(size_t)k];
            weight += 2.0f * bell[(size_t)k];
        }
        smooth[(size_t)j] = sum / weight;
    }
    // Between bands, a smooth curve through them (Catmull-Rom), kept within the reach.
    for (int i = 0; i < count; ++i) {
        const float t = (float)i * (float)n / (float)count;
        const int j = (int)std::floor(t);
        const float f = t - (float)j;
        const float p0 = smooth[wrap(j - 1)], p1 = smooth[wrap(j)], p2 = smooth[wrap(j + 1)], p3 = smooth[wrap(j + 2)];
        const float v = p1 + 0.5f * f * (p2 - p0 + f * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + f * (3.0f * (p1 - p2) + p3 - p0)));
        out[(size_t)i] = std::clamp(v, 0.0f, 1.0f);
    }
    return out;
}

// A closed figure through points.
void Closed(ID2D1GeometrySink *sink, const std::vector<D2D1_POINT_2F> &points, D2D1_FIGURE_BEGIN begin) {
    if (points.size() < 2) return;
    sink->BeginFigure(points.front(), begin);
    sink->AddLines(points.data() + 1, (UINT32)(points.size() - 1));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

// The points of the curve Through draws, `steps` to each of its pieces, along it.
std::vector<D2D1_POINT_2F> Along(const std::vector<D2D1_POINT_2F> &points, float top, float bottom, int steps) {
    std::vector<D2D1_POINT_2F> out;
    const ptrdiff_t n = (ptrdiff_t)points.size();
    auto at = [&](ptrdiff_t i) { return points[(size_t)std::clamp<ptrdiff_t>(i, 0, n - 1)]; };
    for (ptrdiff_t i = 0; i + 1 < n; ++i) {
        const D2D1_POINT_2F p0 = at(i - 1), p1 = at(i), p2 = at(i + 1), p3 = at(i + 2);
        const D2D1_POINT_2F c1 = D2D1::Point2F(p1.x + (p2.x - p0.x) / 6.0f, std::clamp(p1.y + (p2.y - p0.y) / 6.0f, top, bottom));
        const D2D1_POINT_2F c2 = D2D1::Point2F(p2.x - (p3.x - p1.x) / 6.0f, std::clamp(p2.y - (p3.y - p1.y) / 6.0f, top, bottom));
        for (int k = i ? 1 : 0; k <= steps; ++k) {
            const float t = (float)k / (float)steps, u = 1.0f - t;
            const float a = u * u * u, b = 3.0f * u * u * t, c = 3.0f * u * t * t, d = t * t * t;
            out.push_back(D2D1::Point2F(a * p1.x + b * c1.x + c * c2.x + d * p2.x, a * p1.y + b * c1.y + c * c2.y + d * p2.y));
        }
    }
    return out;
}

// How many standard deviations from the edge of a filled half a Gaussian blur of it is each of 1024
// shares, 0 to 1: below a half outside it, above it inside.
const std::vector<float> &FromEdge() {
    static const std::vector<float> table = [] {
        std::vector<float> out(1024);
        for (size_t i = 0; i < out.size(); ++i) {
            const double share = (double)i / (double)(out.size() - 1);
            double low = -6.0, high = 6.0;
            for (int k = 0; k < 40; ++k) {
                const double mid = (low + high) / 2.0;
                (0.5 * std::erfc(-mid / std::sqrt(2.0)) < share ? low : high) = mid;
            }
            out[i] = (float)low;
        }
        return out;
    }();
    return table;
}

// A circle as a figure of its own, filled.
void Circle(ID2D1GeometrySink *sink, D2D1_POINT_2F centre, float r) {
    if (r < 0.5f) return;
    sink->BeginFigure(D2D1::Point2F(centre.x, centre.y - r), D2D1_FIGURE_BEGIN_FILLED);
    for (const float y : {centre.y + r, centre.y - r})
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(centre.x, y), D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                      D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

// A text's words: "{media.position}" and "{media.progress}" move every second while playing.
bool FollowsPlayback(const std::wstring &value) {
    return value.find(L"{media.position}") != std::wstring::npos || value.find(L"{media.progress}") != std::wstring::npos;
}

std::wstring Cased(const std::wstring &text, skin::Case textCase, const std::wstring &locale) {
    if (textCase == skin::Case::None || text.empty()) return text;
    const DWORD flags = textCase == skin::Case::Upper ? LCMAP_UPPERCASE : LCMAP_LOWERCASE;
    std::wstring out(text.size() * 2 + 8, L'\0');
    const int n = LCMapStringEx(locale.empty() ? LOCALE_NAME_USER_DEFAULT : locale.c_str(), flags, text.c_str(),
                                (int)text.size(), out.data(), (int)out.size(), nullptr, nullptr, 0);
    if (n <= 0) return text;
    out.resize((size_t)n);
    return out;
}

}  // namespace

namespace parts {

D2D1_COLOR_F Color(uint32_t argb, float opacity) { return ColorOf(argb, opacity); }
bool HasFamily(IDWriteFactory *write, const std::wstring &family) { return animelogon::HasFamily(write, family); }
void Image(ID2D1DeviceContext *dc, ID2D1Bitmap1 *bitmap, const D2D1_RECT_F &box, float radius, float opacity, skin::Fit fit, bool ellipse) {
    PaintImage(dc, bitmap, box, radius, opacity, fit, ellipse);
}
void Figure(ID2D1DeviceContext *dc, ID2D1Factory *factory, const skin::Text &text, float px, const D2D1_RECT_F &box) {
    // The shape drawn as a line would draw it in place: an inline object at the box's top left.
    skin::Text t = text;
    t.live = skin::Live{};
    auto *figure = new animelogon::Figure(dc, factory, t, px, 0.0f, box.right - box.left, box.bottom - box.top, 0.0f);
    figure->Draw(nullptr, nullptr, box.left, box.top, FALSE, FALSE, nullptr);
    figure->Release();
}

D2D1_RECT_F Covered(const D2D1_RECT_F &r, const D2D1_MATRIX_3X2_F &m) {
    float x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
    for (const D2D1_POINT_2F &p : {D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.top), D2D1::Point2F(r.left, r.bottom),
                                   D2D1::Point2F(r.right, r.bottom)}) {
        const float x = p.x * m._11 + p.y * m._21 + m._31, y = p.x * m._12 + p.y * m._22 + m._32;
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
    }
    return D2D1::RectF(x0, y0, x1, y1);
}

TurnedArea Turned(const D2D1_ROUNDED_RECT &area, const D2D1_MATRIX_3X2_F &m) {
    TurnedArea out;
    // A turn and a scale alike in both directions: the columns are as long as each other and at
    // right angles, the second a quarter turn clockwise from the first (no mirroring).
    const float scale = std::hypot(m._11, m._12);
    const bool similar = scale > 0.0f && std::fabs(std::hypot(m._21, m._22) - scale) <= 1e-3f * scale &&
                         std::fabs(m._21 + m._12) <= 1e-3f * scale && std::fabs(m._22 - m._11) <= 1e-3f * scale;
    if (!similar) {
        out.area = D2D1::RoundedRect(Covered(area.rect, m), area.radiusX, area.radiusY);
        return out;
    }
    const D2D1_RECT_F &r = area.rect;
    const float cx = (r.left + r.right) / 2.0f, cy = (r.top + r.bottom) / 2.0f;
    const float x = cx * m._11 + cy * m._21 + m._31, y = cx * m._12 + cy * m._22 + m._32;
    const float hw = (r.right - r.left) * scale / 2.0f, hh = (r.bottom - r.top) * scale / 2.0f;
    out.area = D2D1::RoundedRect(D2D1::RectF(x - hw, y - hh, x + hw, y + hh), area.radiusX * scale, area.radiusY * scale);
    out.degrees = std::atan2(m._12, m._11) * 180.0f / 3.14159265f;
    if (std::fabs(out.degrees) < 1e-3f) out.degrees = 0.0f;
    return out;
}

}  // namespace parts

float PanelShift(float lo, float hi, float limit, bool large) {
    const float size = hi - lo;
    if (size >= limit && (!large || size <= limit + 1.0f)) return std::round((limit - size) / 2.0f - lo);  // centred
    // The near edge may lie anywhere from three quarters of the box before the display's start to
    // a quarter of the box before its end; for a format 2 box longer than the display, so that a
    // quarter of the display is covered.
    const float keep = kPanelStaysOn * std::min(size, limit);
    const float least = keep - size, most = limit - keep;
    if (lo < least) return std::ceil(least - lo);
    if (lo > most) return std::floor(most - lo);
    return 0.0f;
}

float PanelMargin(const skin::Panel &panel, float width, float height) {
    return panel.margin / 100.0f * (panel.pin ? height : std::min(width, height));
}

D2D1_POINT_2F PanelPoint(const skin::Panel &panel, float width, float height) {
    const int column = panel.anchor % 3, row = panel.anchor / 3;
    const float margin = PanelMargin(panel, width, height);
    return {(column == 0 ? margin : column == 1 ? width / 2.0f : width - margin) + panel.offsetX / 100.0f * (panel.pin ? height : width),
            (row == 0 ? margin : row == 1 ? height / 2.0f : height - margin) + panel.offsetY / 100.0f * height};
}

PanelFitting PanelFit(int column, float offset, float margin, float before, float after, float width, float height, bool pin) {
    constexpr float kNear = 0.5f;
    PanelFitting fit;
    const float made = std::max(width, height * kPanelMadeFor);
    if (made <= width) return fit;
    // Where the anchor and offset put the point it is held by, across a display `w` wide.
    auto at = [&](float w) {
        const float m = margin / 100.0f * (pin ? height : std::min(w, height));
        return (column == 0 ? m : column == 1 ? w / 2.0f : w - m) + offset / 100.0f * (pin ? height : w);
    };
    float anchor = at(width);
    const float there = at(made);
    if (anchor <= 0.0f || anchor >= width) return fit;
    // How far it hangs past each side of the display it is taken to be made for, as far as it may here,
    // and how far past that it reaches here.
    const float left = std::max(0.0f, before - there), right = std::max(0.0f, there + after - made);
    const float overLeft = before - (anchor + left), overRight = after - (width - anchor + right);
    // In from its own side, by no more than its margin lost, nor than the other side has room for.
    const float lost = pin ? 0.0f : margin / 100.0f * (std::min(made, height) - std::min(width, height));
    if (column == 2 && overRight > kNear) fit.shift = -std::min({overRight, lost, std::max(0.0f, -overLeft)});
    if (column == 0 && overLeft > kNear) fit.shift = std::min({overLeft, lost, std::max(0.0f, -overRight)});
    anchor += fit.shift;
    if (before > anchor + left + kNear) fit.scale = std::min(fit.scale, (anchor + left) / before);
    if (after > width - anchor + right + kNear) fit.scale = std::min(fit.scale, (width - anchor + right) / after);
    return fit;
}

void HanForms(IDWriteTextLayout *layout, std::wstring_view text, const std::wstring &forms) {
    if (!layout || forms.empty()) return;
    for (const auto &[start, length] : han::Runs(text)) layout->SetLocaleName(forms.c_str(), {(UINT32)start, (UINT32)length});
}

bool SkinView::Init(ID2D1Device *device) {
    Release();
    HRESULT hr = device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_);
    if (SUCCEEDED(hr))
        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown **>(write_.GetAddressOf()));
    if (SUCCEEDED(hr)) hr = write_->GetSystemFontCollection(&system_);
    for (size_t i = 0; i < 2 * kShadows && SUCCEEDED(hr); ++i) {  // for the text, then for the spectra
        ComPtr<ID2D1Effect> shadow;
        hr = dc_->CreateEffect(CLSID_D2D1Shadow, &shadow);
        shadows_.push_back(shadow);
    }
    if (FAILED(hr)) {
        ALOG(L"skin: Direct2D unavailable (0x%08X)", hr);
        Release();
        return false;
    }
    dc_->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    dc_->GetFactory(&factory_);
    if (factory_)
        factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                                    nullptr, 0, &round_);
    return true;
}

void SkinView::Release() {
    slots_.clear();
    images_.clear();
    shadows_.clear();
    round_.Reset();
    factory_.Reset();
    files_.clear();
    system_.Reset();
    write_.Reset();
    dc_.Reset();
    words_.clear();
    spectra_.clear();
    version_ = 0;
}

namespace {

// Calls `f` with the Live of each element box `b` holds, and of those they hold.
template <class F>
void EachBoxLive(const skin::Box &b, F &f) {
    for (const skin::Box &c : b.children) {
        if (c.kind != skin::Box::Kind::Element) continue;
        f(c.live);
        EachBoxLive(c, f);
    }
}

// Whether a box `b` holds, or one of those, moves on its own: plays a CSS animation, counts,
// comes in or goes out.
bool BoxesMove(const skin::Box &b) {
    for (const skin::Box &c : b.children) {
        if (c.kind != skin::Box::Kind::Element) continue;
        const skin::Live &l = c.live;
        if (!c.animations.empty() || !l.motions.empty() || l.in.kind != skin::Enter::None || l.out.kind != skin::Enter::None ||
            l.leaving >= 0.0 || BoxesMove(c))
            return true;
    }
    return false;
}

// Whether anything in `skin` moves on its own: eases, plays an <animate> or a CSS animation, comes
// in or goes out.
bool Moves(const skin::Resolved &skin) {
    auto moves = [](const skin::Live &l) {
        return !l.motions.empty() || !l.animations.empty() || l.in.kind != skin::Enter::None ||
               l.out.kind != skin::Enter::None || l.leaving >= 0.0;
    };
    for (const skin::Panel &p : skin.panels) {
        if (moves(p.live)) return true;
        if (p.root && BoxesMove(*p.root)) return true;
        for (const skin::Line &l : p.lines) {
            if (moves(l.live)) return true;
            for (const skin::Text &t : l.texts)
                if (moves(t.live)) return true;
        }
    }
    return false;
}

// Calls `f` with each panel's, line's and element's Live in `skin`, boxes' included (a box
// panel's root box is the panel's own Live).
template <class R, class F>
void EachLive(R &skin, F f) {
    for (auto &p : skin.panels) {
        f(p.live);
        if (p.root) EachBoxLive(*p.root, f);
        for (auto &l : p.lines) {
            f(l.live);
            for (auto &t : l.texts) f(t.live);
        }
    }
}

// Calls `f` with each box `b` holds, and each of those holds, before what it holds (the order
// a box panel's spectra are counted in).
template <class F>
void EachBox(const skin::Box &b, F &f) {
    for (const skin::Box &c : b.children) {
        f(c);
        EachBox(c, f);
    }
}

// A cubic Bézier easing from (0, 0) to (1, 1) through (x1, y1) and (x2, y2), at x.
double Bezier(double x1, double y1, double x2, double y2, double x) {
    auto at = [](double a, double b, double t) { return 3 * a * t * (1 - t) * (1 - t) + 3 * b * t * t * (1 - t) + t * t * t; };
    double lo = 0.0, hi = 1.0, t = x;
    for (int i = 0; i < 40; ++i) {  // bisection: x(t) only grows
        const double v = at(x1, x2, t);
        if (std::fabs(v - x) < 1e-6) break;
        (v < x ? lo : hi) = t;
        t = (lo + hi) / 2;
    }
    return at(y1, y2, t);
}

double Ease(skin::Easing easing, double k) {
    k = std::clamp(k, 0.0, 1.0);
    switch (easing) {
    case skin::Easing::Linear: return k;
    case skin::Easing::In: return Bezier(0.42, 0.0, 1.0, 1.0, k);
    case skin::Easing::Out: return Bezier(0.0, 0.0, 0.58, 1.0, k);
    case skin::Easing::InOut: return Bezier(0.42, 0.0, 0.58, 1.0, k);
    default: return Bezier(0.25, 0.1, 0.25, 1.0, k);
    }
}

// Where an <animate> is `t` seconds after its element was first drawn: the two values it is
// between and how far from the first to the second; false before its delay (the attribute is
// then its own) .
bool Between(const skin::Animation &a, double t, size_t *from, size_t *to, double *k) {
    t -= a.delay;
    if (t < 0.0 || a.values.size() < 2) return false;
    const double cycle = std::max(0.01, (double)a.duration);
    double n = std::floor(t / cycle), phase = t / cycle - n;
    if (a.repeat > 0 && n >= a.repeat) n = a.repeat - 1, phase = 1.0;  // over: the last time's end holds
    if (a.alternate && std::fmod(n, 2.0) == 1.0) phase = 1.0 - phase;
    const double at = phase * (double)(a.values.size() - 1);
    *from = std::min((size_t)std::floor(at), a.values.size() - 2);
    *to = *from + 1;
    *k = Ease(a.easing, at - (double)*from);
    return true;
}

// Whether an <animate> started `t` seconds ago still has to go.
bool Playing(const skin::Animation &a, double t) {
    return a.repeat == 0 || t < a.delay + (double)a.duration * a.repeat;
}

}  // namespace

double SkinView::Now() const {
    if (clock_) return clock_();
    static const double frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return (double)f.QuadPart;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / frequency;
}

void SkinView::Apply(const skin::Resolved &skin, bool keepBands) {
    std::vector<Audio> before = std::move(spectra_);
    skin_ = skin;
    drawn_ = skin_;
    refused_.clear();
    animated_ = Moves(skin_) || !transitions_.empty();
    everySecond_ = false;
    spectra_.clear();
    for (size_t p = 0; p < skin_.panels.size(); ++p) {
        // A box panel's spectra, counted in the order its boxes are written.
        if (skin_.panels[p].root) {
            size_t n = 0;
            auto spectrum = [&](const skin::Box &b) {
                if (b.tag == L"spectrum" && b.item) spectra_.push_back({p, kBoxLine, n++, {}, &*b.item});
            };
            EachBox(*skin_.panels[p].root, spectrum);
        }
        for (size_t l = 0; l < skin_.panels[p].lines.size(); ++l) {
            const skin::Line &line = skin_.panels[p].lines[l];
            for (size_t t = 0; t < line.texts.size(); ++t) {
                // Format 2's words are evaluated before they get here: they name no data.
                everySecond_ = everySecond_ || (!line.texts[t].literal && FollowsPlayback(line.texts[t].value));
                if (line.texts[t].spectrum) spectra_.push_back({p, l, t, {}});
            }
        }
    }
    // A format 2 component evaluated again keeps its spectra where they were: their bands go on
    // moving rather than dropping to rest.
    if (keepBands && before.size() == spectra_.size())
        for (size_t i = 0; i < spectra_.size(); ++i)
            if (before[i].panel == spectra_[i].panel && before[i].line == spectra_[i].line && before[i].text == spectra_[i].text)
                spectra_[i].bands = std::move(before[i].bands);
    // What moves goes on from where it was: forget only the elements that are gone.
    std::set<std::wstring> keys;
    EachLive(skin_, [&](const skin::Live &l) {
        if (!l.key.empty()) keys.insert(l.key);
    });
    const double now = Now();
    EachLive(skin_, [&](const skin::Live &l) {
        if (!l.key.empty() && !l.animations.empty()) born_.emplace(l.key, now);
    });
    for (auto it = born_.begin(); it != born_.end();) it = keys.count(it->first) ? std::next(it) : born_.erase(it);
    for (auto it = arrived_.begin(); it != arrived_.end();) it = keys.count(it->first) ? std::next(it) : arrived_.erase(it);
    for (auto it = playing_.begin(); it != playing_.end();) it = keys.count(it->first) ? std::next(it) : playing_.erase(it);
    for (auto it = eased_.begin(); it != eased_.end();)
        it = keys.count(it->first.substr(0, it->first.find(L'|'))) ? std::next(it) : eased_.erase(it);
    for (auto it = transitions_.begin(); it != transitions_.end();)
        it = keys.count(it->first.substr(0, it->first.find(L'|'))) ? std::next(it) : transitions_.erase(it);
    // A box's CSS animations run from when it first plays each; one it no longer plays starts
    // again if it comes back.
    std::set<std::wstring> plays;
    for (const skin::Panel &p : skin_.panels) {
        if (!p.root) continue;
        auto note = [&](const skin::Box &b) {
            if (b.kind != skin::Box::Kind::Element || b.live.key.empty()) return;
            for (const skin::BoxAnimation &a : b.animations) {
                const std::wstring id = b.live.key + L"|@" + a.animation.name;
                plays.insert(id);
                played_.emplace(id, Played{now, -1.0});
            }
        };
        EachBox(*p.root, note);
    }
    for (auto it = played_.begin(); it != played_.end();) it = plays.count(it->first) ? std::next(it) : played_.erase(it);
    // The pictures from data it shows, elements going out included, and only those: the bitmaps of
    // pictures it no longer shows are let go.
    for (const auto &[value, picture] : skin.pictures) {
        // Pixels that come for a picture looked for before they did (a store's picture read late):
        // it is looked for again rather than remembered as missing.
        if (!pictures_.count(value))
            if (const auto it = images_.find(value); it != images_.end() && it->second.frames.empty()) images_.erase(it);
        pictures_[value] = picture;
    }
    std::set<std::wstring> shows;
    // The pictures from data a style's background layers name (url({Media.cover})).
    auto backgrounds = [&](const css::Style &s) {
        for (const css::Image &i : s.backgroundImage)
            if (i.kind == css::Image::Kind::Url && alc::IsDataPicture(i.url)) shows.insert(i.url);
    };
    for (const skin::Panel &p : skin_.panels) {
        for (const skin::Line &l : p.lines)
            for (const skin::Text &t : l.texts)
                if (t.image && alc::IsDataPicture(t.value)) shows.insert(t.value);
        if (!p.root) continue;
        auto picture = [&](const skin::Box &b) {
            if (b.tag == L"img" && b.item && alc::IsDataPicture(b.item->value)) shows.insert(b.item->value);
            backgrounds(b.style);
            for (const skin::BoxAnimation &a : b.animations)
                for (const skin::BoxKeyframe &f : a.frames) backgrounds(f.style);
        };
        EachBox(*p.root, picture);
    }
    for (auto it = pictures_.begin(); it != pictures_.end();) it = shows.count(it->first) ? std::next(it) : pictures_.erase(it);
    for (auto it = images_.begin(); it != images_.end();)
        it = alc::IsDataPicture(it->first) && !shows.count(it->first) ? images_.erase(it) : std::next(it);
    words_.clear();
    ++version_;
    if (animated_) Animate(now);
}

void SkinView::Set(const skin::Resolved &skin, const ClockStyle &style, const RegionalFormat &format) {
    if (instance_ || skin.images != skin_.images) images_.clear(), playing_.clear();
    instance_.reset();
    style_ = style;
    format_ = FormatFor(format, style.locale);
    han_ = han::FormsFor(format_.locale);
    eased_.clear();
    born_.clear();
    arrived_.clear();
    Apply(skin, false);
    Tick();
}

namespace {

// `bgra`, premultiplied pixels `width` by `height`, made `ow` by `oh` (no larger), each pixel of it the
// average of the part of the picture it covers (a box filter), which keeps a photo's detail rather
// than skipping pixels and keeps each colour within its alpha. A row of it at a time, so that nothing
// but the result is as large as the picture. May throw std::bad_alloc.
std::vector<uint8_t> Shrunk(const uint8_t *bgra, int width, int height, int ow, int oh) {
    // Where each pixel of a row of the result begins in a row of the picture, and how much of each
    // pixel from there it covers.
    struct Span {
        int first = 0;
        std::vector<float> weights;
    };
    auto spans = [](int from, int to) {
        std::vector<Span> out((size_t)to);
        const double step = (double)from / to;
        for (int i = 0; i < to; ++i) {
            const double a = i * step, b = std::min((double)from, (i + 1) * step);
            Span &s = out[(size_t)i];
            s.first = std::min(from - 1, (int)std::floor(a));
            for (int j = s.first; j < from && j < b; ++j) s.weights.push_back((float)(std::min(b, j + 1.0) - std::max(a, (double)j)));
        }
        return out;
    };
    const std::vector<Span> across = spans(width, ow), down = spans(height, oh);
    const float each = (float)((double)width / ow * height / oh);  // how much of the picture one pixel covers
    std::vector<uint8_t> out((size_t)ow * oh * 4);
    std::vector<float> row((size_t)ow * 4), sum((size_t)ow * 4);
    for (int y = 0; y < oh; ++y) {
        std::fill(sum.begin(), sum.end(), 0.0f);
        const Span &dy = down[(size_t)y];
        for (size_t k = 0; k < dy.weights.size(); ++k) {
            const uint8_t *from = bgra + (size_t)(dy.first + (int)k) * width * 4;
            for (int x = 0; x < ow; ++x) {
                const Span &dx = across[(size_t)x];
                float c[4] = {0, 0, 0, 0};
                const uint8_t *p = from + (size_t)dx.first * 4;
                for (float w : dx.weights) {
                    for (int i = 0; i < 4; ++i) c[i] += w * p[i];
                    p += 4;
                }
                for (int i = 0; i < 4; ++i) row[(size_t)x * 4 + i] = c[i];
            }
            const float w = dy.weights[k];
            for (size_t i = 0; i < sum.size(); ++i) sum[i] += w * row[i];
        }
        uint8_t *to = out.data() + (size_t)y * ow * 4;
        for (size_t i = 0; i < sum.size(); ++i) to[i] = (uint8_t)std::clamp(std::lround(sum[i] / each), 0L, 255L);
    }
    return out;
}

// The picture from data `asset` names among `pictures`, if there is one no larger than its kind may
// be: a picture the person chose (files.h), one a backend made (alc.h), or one from their session
// (data.h). Null for an asset, or one the data no longer has.
const data::Picture *Usable(const std::map<std::wstring, data::Picture> &pictures, const std::wstring &asset) {
    const auto found = pictures.find(asset);
    if (found == pictures.end()) return nullptr;
    std::wstring kind;
    alc::IsDataPicture(asset, &kind);
    const int most = kind == L"file" ? files::kMaxPictureSide : kind == L"picture" ? alc::kMaxPictureSide : data::kMaxPictureSide;
    const data::Picture &p = found->second;
    return p.has() && p.width <= most && p.height <= most ? &p : nullptr;
}

}  // namespace

data::Picture SharedPictures::Keep(data::Picture picture, Reread reread) {
    data::Picture given = picture;
    given.bgra = std::make_shared<const std::vector<uint8_t>>();
    if (!picture.has()) return given;
    LetGoOfTheUnheld();
    Entry &e = entries_[given.bgra.get()];
    e.buffer = given.bgra;
    e.width = picture.width;
    e.height = picture.height;
    e.kept = std::move(picture.bgra);
    e.reread = std::move(reread);
    return given;
}

void SharedPictures::LetGoOfTheUnheld() {
    // Those whose buffer nothing holds any more go first, so that an address taken again by another
    // buffer never finds the bitmap of the old one.
    for (auto it = entries_.begin(); it != entries_.end();) it = it->second.buffer.expired() ? entries_.erase(it) : std::next(it);
}

void SharedPictures::Settle() {
    LetGoOfTheUnheld();
    for (auto &[buffer, e] : entries_)
        if (e.bitmap) e.kept.reset();
}

size_t SharedPictures::Count() const {
    size_t n = 0;
    for (const auto &[buffer, e] : entries_) n += e.bitmap != nullptr;
    return n;
}

size_t SharedPictures::BitmapBytes() const {
    size_t n = 0;
    for (const auto &[buffer, e] : entries_)
        if (e.bitmap) n += (size_t)e.bitmap->GetPixelSize().width * e.bitmap->GetPixelSize().height * 4;
    return n;
}

size_t SharedPictures::KeptBytes() const {
    size_t n = 0;
    for (const auto &[buffer, e] : entries_) n += e.kept ? e.kept->size() : 0;
    return n;
}

ComPtr<ID2D1Bitmap1> SharedPictures::Bitmap(ID2D1DeviceContext *dc, const data::Picture &picture, float scale) {
    if (!dc || !picture.has()) return nullptr;
    LetGoOfTheUnheld();
    auto found = entries_.find(picture.bgra.get());
    if (found == entries_.end()) {
        // A picture Keep did not take in is made from the pixels it carries.
        if (picture.bgra->size() != (size_t)picture.width * picture.height * 4) return nullptr;
        found = entries_.emplace(picture.bgra.get(), Entry{picture.bgra, picture.width, picture.height}).first;
    }
    Entry &e = found->second;
    const int width = e.width, height = e.height;
    // Pixels enough for `scale` across and down, by whole pixels; and a bitmap with fewer is made again.
    const float s = std::clamp(scale, 0.0f, 1.0f);
    auto enough = [&](float k, int side) { return std::clamp((int)std::ceil(side * k - 0.01f), 1, side); };
    if (e.bitmap) {
        const D2D1_SIZE_U has = e.bitmap->GetPixelSize();
        if ((int)has.width >= enough(s, width) && (int)has.height >= enough(s, height)) return e.bitmap;
    }
    const float k = std::min(1.0f, s * kRoom);
    const int ow = enough(k, width), oh = enough(k, height);
    // The pixels: Keep's while it has them, the picture's own, or read again.
    std::shared_ptr<const std::vector<uint8_t>> pixels = e.kept;
    if (!pixels && picture.bgra->size() == (size_t)width * height * 4) pixels = picture.bgra;
    LARGE_INTEGER from{};
    QueryPerformanceCounter(&from);
    try {
        if (!pixels && e.reread) {
            data::Picture again;
            if (!e.reread(&again) || !again.has() || again.width != width || again.height != height ||
                again.bgra->size() != (size_t)width * height * 4)
                return e.bitmap;
            pixels = again.bgra;
        }
        if (!pixels) return e.bitmap;
        std::vector<uint8_t> smaller;
        if (ow < width || oh < height) smaller = Shrunk(pixels->data(), width, height, ow, oh);
        const uint8_t *source = smaller.empty() ? pixels->data() : smaller.data();
        ComPtr<ID2D1Bitmap1> bitmap;
        const D2D1_BITMAP_PROPERTIES1 props =
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(dc->CreateBitmap(D2D1::SizeU((UINT32)ow, (UINT32)oh), source, (UINT32)ow * 4, &props, &bitmap))) return e.bitmap;
        e.bitmap = bitmap;
        // A photo's (Keep's), for the log: how large, and how long it took; not the album covers and
        // the like that come and go with what plays.
        if (e.reread) {
            LARGE_INTEGER to{}, frequency{};
            QueryPerformanceCounter(&to);
            QueryPerformanceFrequency(&frequency);
            ALOG(L"pictures: a %dx%d photo is drawn from a %dx%d bitmap, made in %.0f ms", width, height, ow, oh,
                 (double)(to.QuadPart - from.QuadPart) * 1000.0 / (double)frequency.QuadPart);
        }
    } catch (const std::bad_alloc &) {
        // Without the memory for a larger one, the picture is drawn from what it has, if anything.
    }
    return e.bitmap;
}

const SkinView::Frameset *SkinView::Frames(const std::wstring &asset) {
    const auto found = images_.find(asset);
    if (found != images_.end()) return &found->second;
    Frameset set;
    const alc::Images *source = instance_ ? instance_->images() : skin_.images.get();
    std::vector<uint64_t> cover;
    // A picture from data (alc::IsDataPicture) is the pixels the evaluation carried with it.
    const auto picture = pictures_.find(asset);
    auto make = [&](size_t index) {
        ComPtr<ID2D1Bitmap1> bitmap;
        int w = 0, h = 0;
        // A picture from data is made from the pixels it carries, never copied (a photo is up to 16 MB);
        // an asset's frame is read for this view.
        std::vector<uint8_t> read;
        const std::vector<uint8_t> *bgra = &read;
        const data::Picture *given = nullptr;
        if (picture != pictures_.end()) {
            if (index == 0) given = Usable(pictures_, asset);
            if (given) {
                w = given->width;
                h = given->height;
                bgra = given->bgra.get();
            }
        } else if (alc::IsDataPicture(asset)) {
            // One the data no longer has.
        } else if (source && dc_) {
            source->LoadFrame(asset, index, &w, &h, &read);
        }
        // One shared is made by SharedPictures, from pixels this view may not have (Keep's): all of
        // them, as format 1 and whatever else asks here draws it at its bitmap's own size.
        if (given && shared_) {
            if (dc_) bitmap = shared_->Bitmap(dc_.Get(), *given);
        } else if (dc_ && w > 0 && h > 0 && bgra->size() == (size_t)w * h * 4) {
            const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (FAILED(dc_->CreateBitmap(D2D1::SizeU((UINT32)w, (UINT32)h), bgra->data(), (UINT32)w * 4, &props, &bitmap)))
                bitmap.Reset();
            if (bitmap && posters_) {
                uint64_t sum = 0;
                for (size_t at = 3; at < bgra->size(); at += 4) sum += (*bgra)[at];
                cover.push_back(sum);
            }
        }
        return bitmap;
    };
    if (ComPtr<ID2D1Bitmap1> first = make(0)) {
        set.frames.push_back(first);
        // An animated image plays as many of its frames as there are, all of the first's size.
        const std::vector<int> delays = source ? source->Delays(asset) : std::vector<int>{};
        const D2D1_SIZE_U size = first->GetPixelSize();
        for (size_t i = 1; i < delays.size() && i < alc::kMaxFrames; ++i) {
            ComPtr<ID2D1Bitmap1> frame = make(i);
            if (!frame || frame->GetPixelSize().width != size.width || frame->GetPixelSize().height != size.height) break;
            set.frames.push_back(frame);
        }
        if (set.frames.size() > 1) {
            set.delays.assign(delays.begin(), delays.begin() + (ptrdiff_t)set.frames.size());
            for (const alc::Segment &s : source->Segments(asset))
                if (s.last < set.frames.size()) set.segments.push_back(s);
            if (cover.size() >= set.frames.size()) set.cover.assign(cover.begin(), cover.begin() + (ptrdiff_t)set.frames.size());
        } else {
            set.frames.resize(1);
        }
    }
    // Remembered either way: a missing image is not looked for again every minute.
    return &(images_[asset] = std::move(set));
}

ComPtr<ID2D1Bitmap1> SkinView::Image(const std::wstring &asset) {
    const Frameset *set = Frames(asset);
    return set && !set->frames.empty() ? set->frames.front() : nullptr;
}

ID2D1Bitmap1 *SkinView::Drawn(const std::wstring &asset, float scale) {
    const data::Picture *picture = shared_ ? Usable(pictures_, asset) : nullptr;
    if (!picture) {
        const Frameset *set = Frames(asset);
        return set && !set->frames.empty() ? set->frames.front().Get() : nullptr;
    }
    // Kept with the view's images while it shows the picture, as large as it was last asked for.
    Frameset &set = images_[asset];
    if (dc_) {
        const ComPtr<ID2D1Bitmap1> bitmap = shared_->Bitmap(dc_.Get(), *picture, scale);
        set.frames.assign(1, bitmap);
        if (!bitmap) set.frames.clear();
    }
    return set.frames.empty() ? nullptr : set.frames.front().Get();
}

// A picture shared is known by its size; any other image by the bitmap Frames makes of it, all of its
// pixels at 96 DPI, so the same size.
D2D1_SIZE_F SkinView::NaturalSize(const std::wstring &asset) {
    if (const data::Picture *picture = shared_ ? Usable(pictures_, asset) : nullptr)
        return D2D1::SizeF((float)picture->width, (float)picture->height);
    const Frameset *set = Frames(asset);
    return set && !set->frames.empty() ? set->frames.front()->GetSize() : D2D1::SizeF(0, 0);
}

size_t SkinView::FrameCount(const std::wstring &asset) {
    if (shared_ && Usable(pictures_, asset)) return 1;
    const Frameset *set = Frames(asset);
    return set ? set->frames.size() : 0;
}

std::pair<size_t, size_t> SkinView::SegmentOf(const Frameset &set, const std::wstring &segment) {
    const size_t n = std::min(set.frames.size(), set.delays.size());
    if (n < 2) return {0, 0};
    skin::Segment s;
    if (segment.empty() || !skin::ParseSegment(segment, &s)) return {0, n - 1};
    // The frame showing `seconds` into the animation.
    auto at = [&](double seconds) {
        double into = std::max(0.0, seconds) * 1000.0;
        for (size_t i = 0; i < n; ++i) {
            if (into < set.delays[i]) return i;
            into -= set.delays[i];
        }
        return n - 1;
    };
    switch (s.kind) {
    case skin::Segment::Kind::Name:
        for (const alc::Segment &part : set.segments)
            if (part.name == s.name && part.last < n) return {part.first, part.last};
        return {0, n - 1};
    case skin::Segment::Kind::Frames: return {std::min((size_t)s.from, n - 1), std::min((size_t)s.to, n - 1)};
    case skin::Segment::Kind::Seconds: {
        // Up to the frame showing just before the end, so that "0s-1s" stops short of the frame at 1 s.
        const size_t first = at(s.from);
        return {first, s.to > s.from ? std::max(first, at(s.to - 0.0005)) : first};
    }
    default: return {0, n - 1};
    }
}

size_t SkinView::MovieFrame(const skin::Text &text, const Frameset &set, double now) const {
    const size_t n = std::min(set.frames.size(), set.delays.size());
    if (n < 2) return 0;
    const auto [first, last] = SegmentOf(set, text.segment);
    if (posters_) {
        size_t best = first;
        if (set.cover.size() >= n)
            for (size_t i = first; i <= last; ++i)
                if (set.cover[i] > set.cover[best]) best = i;
        return best;
    }
    // All of it round and round goes by the clock, as animated images always have; a segment, or
    // playing once, from when it began.
    double elapsed = now;
    if (!text.segment.empty() || !text.loop) {
        const auto p = playing_.find(text.live.key);
        elapsed = p == playing_.end() ? 0.0 : now - p->second.since;
    }
    double total = 0.0;
    for (size_t i = first; i <= last; ++i) total += set.delays[i];
    double into = std::max(0.0, elapsed) * 1000.0;
    if (text.loop) into = std::fmod(into, std::max(1.0, total));
    else if (into >= total) return last;
    for (size_t i = first; i <= last; ++i) {
        if (into < set.delays[i]) return i;
        into -= set.delays[i];
    }
    return last;
}

void SkinView::SetPosters(bool posters) {
    if (posters == posters_) return;
    posters_ = posters;
    // The frames are read again, with how much each covers.
    images_.clear();
    ++version_;
}

void SkinView::Set(std::shared_ptr<const alc::Instance> instance, const ClockStyle &style, const RegionalFormat &format,
                   bool evaluate) {
    if (instance != instance_) images_.clear(), playing_.clear();
    instance_ = std::move(instance);
    style_ = style;
    format_ = FormatFor(format, style.locale);
    han_ = han::FormsFor(format_.locale);
    evaluated_ = false;
    eased_.clear();
    born_.clear();
    arrived_.clear();
    Apply({}, false);
    if (evaluate) Tick();
}

bool SkinView::EverySecond() const {
    if (!instance_) return false;
    const alc::Reads &reads = evaluated_ ? read_ : instance_->reads();
    return reads.seconds || reads.uptime || (reads.playback && data_.media.state == data::MediaState::Playing);
}

void SkinView::SetSession(bool locked, const std::wstring &user) {
    if (locked == locked_ && user == user_) return;
    locked_ = locked;
    user_ = user;
    ++sessionVersion_;
}

void SkinView::SetPointer(int page, const std::vector<std::wstring> &hovered, const std::wstring &pressed,
                          const std::vector<std::pair<float, float>> &pointer) {
    // Where the pointer is matters only to markup that reads Pointer: anything else is not drawn
    // again as the pointer moves.
    const bool reads = instance_ && instance_->reads().pointer;
    const bool moved = reads && pointer != pointer_;
    if (page == page_ && hovered == hovered_ && pressed == pressed_ && !moved) return;
    page_ = page;
    hovered_ = hovered;
    pressed_ = pressed;
    if (reads) pointer_ = pointer;
    ++sessionVersion_;
}

void SkinView::Carry(skin::Resolved *next, double now) {
    std::set<std::wstring> before, leaving, after;
    EachLive(skin_, [&](const skin::Live &l) {
        if (l.key.empty()) return;
        before.insert(l.key);
        if (l.leaving >= 0.0) leaving.insert(l.key);
    });
    EachLive(*next, [&](const skin::Live &l) {
        if (!l.key.empty()) after.insert(l.key);
    });
    // What went out of `next` and goes out with a transition stays, going out, where it was.
    auto carried = [&](const skin::Live &l) {
        if (l.key.empty() || after.count(l.key)) return false;
        if (l.leaving >= 0.0) return now < l.leaving + l.out.delay + l.out.duration;
        return l.out.kind != skin::Enter::None;
    };
    auto out = [&](auto x) {
        if (x.live.leaving < 0.0) x.live.leaving = now;
        return x;
    };
    for (size_t i = 0; i < skin_.panels.size(); ++i) {
        const skin::Panel &old = skin_.panels[i];
        if (carried(old.live)) {
            next->panels.insert(next->panels.begin() + (ptrdiff_t)std::min(i, next->panels.size()), out(old));
            continue;
        }
        const auto same = std::find_if(next->panels.begin(), next->panels.end(),
                                       [&](const skin::Panel &p) { return !old.live.key.empty() && p.live.key == old.live.key; });
        if (same == next->panels.end()) continue;
        if (old.root && same->root) CarryBoxes(old, &*same, now, after);
        for (size_t l = 0; l < old.lines.size(); ++l) {
            const skin::Line &line = old.lines[l];
            if (carried(line.live)) {
                same->lines.insert(same->lines.begin() + (ptrdiff_t)std::min(l, same->lines.size()), out(line));
                continue;
            }
            const auto sameLine = std::find_if(same->lines.begin(), same->lines.end(), [&](const skin::Line &x) {
                return !line.live.key.empty() && x.live.key == line.live.key;
            });
            if (sameLine == same->lines.end()) continue;
            for (size_t t = 0; t < line.texts.size(); ++t)
                if (carried(line.texts[t].live))
                    sameLine->texts.insert(sameLine->texts.begin() + (ptrdiff_t)std::min(t, sameLine->texts.size()),
                                           out(line.texts[t]));
        }
    }
    // What came into it, or came back while it was going out, comes in with its transition.
    EachLive(*next, [&](const skin::Live &l) {
        if (l.key.empty() || l.leaving >= 0.0 || l.in.kind == skin::Enter::None) return;
        if (!before.count(l.key) || leaving.count(l.key)) arrived_[l.key] = now;
    });
}

bool SkinView::Evaluate(const SYSTEMTIME &now, uint64_t utc) {
    // Each second while the last evaluation read what changes each second: the seconds, uptime, or
    // where playback is while something plays. Anything that could make it read them -- a setting,
    // the data it read, the session, the store, the minute -- evaluates it again first.
    const bool sameMinute = now.wMinute == evaluatedAt_.wMinute && now.wHour == evaluatedAt_.wHour &&
                            now.wDay == evaluatedAt_.wDay && now.wMonth == evaluatedAt_.wMonth &&
                            now.wYear == evaluatedAt_.wYear;
    const bool everySecond = EverySecond();
    if (evaluated_ && (everySecond ? sameMinute && now.wSecond == evaluatedAt_.wSecond : sameMinute) &&
        dataEvaluated_ == dataVersion_ && sessionEvaluated_ == sessionVersion_ && storeEvaluated_ == storeVersion_)
        return false;
    // Transitions play for what changes once the screen has shown the component, not the first time.
    const bool first = !evaluated_;
    evaluated_ = true;
    evaluatedAt_ = now;
    dataEvaluated_ = dataVersion_;
    sessionEvaluated_ = sessionVersion_;
    storeEvaluated_ = storeVersion_;
    alc::Moment moment;
    moment.local = now;
    moment.utc = utc;
    moment.data = &data_;
    moment.style = style_;
    moment.format = format_;
    moment.locked = locked_;
    moment.user = user_;
    moment.page = page_;
    moment.hovered = hovered_;
    moment.pressed = pressed_;
    moment.pointer = pointer_;
    moment.store = &store_;
    moment.secrets = &secrets_;
    moment.pictures = Pictures();
    moment.samples = samples_;
    moment.ready = ready_;
    moment.pending = pending_;
    moment.script = &script_;
    skin::Resolved drawn = instance_->Render(moment, &read_);
    ++evaluations_;
    if (part_ > 0) {
        // One panel of the markup alone (SetPart): the rest are not there to draw, move or carry.
        drawn.panels.erase(std::remove_if(drawn.panels.begin(), drawn.panels.end(),
                                          [&](const skin::Panel &p) { return p.part != part_; }),
                           drawn.panels.end());
    }
    // A sound plays as it comes in: one there the first time is part of how the component starts.
    std::set<std::wstring> sounds;
    for (const skin::Sound &sound : drawn.sounds) {
        if (!first && !soundKeys_.count(sound.key) && cameIn_.size() < skin::kMaxSounds) cameIn_.push_back(sound);
        sounds.insert(sound.key);
    }
    soundKeys_ = std::move(sounds);
    if (!first) {
        const double at = Now();
        Carry(&drawn, at);
        StartTransitions(drawn, at);
    }
    if (drawn == skin_) return false;
    Apply(drawn, true);
    return true;
}

bool SkinView::Transit(const skin::Live &l, double now, double *k, skin::Enter *kind, bool *gone) {
    if (l.leaving >= 0.0) {
        const double t = (now - l.leaving - l.out.delay) / std::max(1e-3, (double)l.out.duration);
        if (t >= 1.0) *gone = true;
        *k = 1.0 - std::clamp(t, 0.0, 1.0);
        *kind = l.out.kind;
        return true;
    }
    const auto it = arrived_.find(l.key);
    if (it == arrived_.end()) return false;
    const double t = (now - it->second - l.in.delay) / std::max(1e-3, (double)l.in.duration);
    if (t >= 1.0) {
        arrived_.erase(it);
        return false;
    }
    *k = std::clamp(t, 0.0, 1.0);
    *kind = l.in.kind;
    return true;
}

void SkinView::EaseTo(const std::wstring &id, const skin::Motion &m, double now, double *target, int channels) {
    Eased &e = eased_[id];
    auto same = [&](const double *a, const double *b) {
        for (int c = 0; c < channels; ++c)
            if (a[c] != b[c]) return false;
        return true;
    };
    if (!e.started) {
        e.started = true;
        std::copy(target, target + channels, e.value);
        std::copy(target, target + channels, e.to);
        e.settled = true;
        e.last = now;
        return;
    }
    if (!same(target, e.to)) {
        std::copy(e.value, e.value + channels, e.from);
        std::copy(target, target + channels, e.to);
        e.start = now;
        e.settled = false;
    }
    if (!e.settled) {
        if (!m.spring) {
            const double k = std::clamp((now - e.start) / std::max(1e-3, (double)m.seconds), 0.0, 1.0);
            const double eased = 1.0 - (1.0 - k) * (1.0 - k) * (1.0 - k);
            for (int c = 0; c < channels; ++c) e.value[c] = e.from[c] + (e.to[c] - e.from[c]) * eased;
            e.settled = k >= 1.0;
        } else {
            // Svelte's spring, its steps a sixtieth of a second each.
            double frames = std::clamp(now - e.last, 0.0, 0.25) * 60.0;
            while (frames > 0.0) {
                const double h = std::min(1.0, frames);
                for (int c = 0; c < channels; ++c) {
                    const double a = m.stiffness * (e.to[c] - e.value[c]) - m.damping * e.velocity[c];
                    e.velocity[c] += a * h;
                    e.value[c] += e.velocity[c] * h;
                }
                frames -= h;
            }
            bool still = true;
            for (int c = 0; c < channels; ++c) {
                const double eps = channels == 4 ? 0.5 : 1e-3 * std::max(1.0, std::fabs(e.to[c]));
                still = still && std::fabs(e.to[c] - e.value[c]) < eps && std::fabs(e.velocity[c]) < eps;
            }
            if (still) {
                std::copy(e.to, e.to + channels, e.value);
                std::fill(e.velocity, e.velocity + channels, 0.0);
                e.settled = true;
            }
        }
    }
    e.last = now;
    std::copy(e.value, e.value + channels, target);
}

void SkinView::Hold(double now) {
    if (entrance_ < 0.0f) return;
    for (const skin::Panel &p : skin_.panels) {
        if (p.delay <= 0.0f || entrance_ >= p.delay) continue;
        // Still waiting: what it plays starts when the wait is over, and so starts again from its
        // beginning however long it was evaluated before (the logon screen evaluates it at once).
        const double start = now + (double)(p.delay - entrance_);
        auto live = [&](const skin::Live &l) {
            if (l.key.empty() || l.animations.empty()) return;
            if (const auto it = born_.find(l.key); it != born_.end()) it->second = start;
        };
        live(p.live);
        for (const skin::Line &l : p.lines) {
            live(l.live);
            for (const skin::Text &t : l.texts) live(t.live);
        }
        if (!p.root) continue;
        auto box = [&](const skin::Box &b) {
            if (b.kind != skin::Box::Kind::Element || b.live.key.empty()) return;
            live(b.live);
            for (const skin::BoxAnimation &a : b.animations)
                if (const auto it = played_.find(b.live.key + L"|@" + a.animation.name); it != played_.end()) it->second.start = start;
        };
        box(*p.root);
        EachBox(*p.root, box);
    }
}

void SkinView::Animate(double now) {
    Hold(now);
    if (!animated_) {
        motion_.clear();
        return;
    }
    drawn_ = skin_;
    motion_.assign(drawn_.panels.size(), {});
    bool gone = false;
    auto transit = [&](const skin::Live &l, double *k, skin::Enter *kind) { return Transit(l, now, k, kind, &gone); };
    auto ease = [&](const std::wstring &id, const skin::Motion &m, double *target, int channels) { EaseTo(id, m, now, target, channels); };
    auto channels = [](uint32_t c, double *out) {
        for (int i = 0; i < 4; ++i) out[i] = (double)((c >> (24 - 8 * i)) & 0xFF);
    };
    auto pack = [](const double *in) {
        uint32_t c = 0;
        for (int i = 0; i < 4; ++i) c |= (uint32_t)std::clamp((int)std::lround(in[i]), 0, 255) << (24 - 8 * i);
        return c;
    };
    // Its motions, <animate>s and transition, for an element whose attributes `number` and
    // `color` find.
    auto play = [&](skin::Live &live, auto number, auto color) {
        if (live.key.empty()) return;
        for (const skin::Motion &m : live.motions) {
            if (m.attribute == L"#") continue;  // a text's number, eased below
            const std::wstring id = live.key + L"|" + m.attribute;
            if (float *f = number(m.attribute)) {
                double v = *f;
                ease(id, m, &v, 1);
                *f = (float)v;
            } else if (uint32_t *c = color(m.attribute)) {
                double v[4];
                channels(*c, v);
                ease(id, m, v, 4);
                *c = pack(v);
            }
        }
        const auto born = born_.find(live.key);
        for (const skin::Animation &a : live.animations) {
            size_t from = 0, to = 0;
            double k = 0.0;
            if (born == born_.end() || !Between(a, now - born->second, &from, &to, &k)) continue;
            if (float *f = number(a.attribute)) {
                float x = 0, y = 0;
                if (skin::NumberValue(a.values[from], &x) && skin::NumberValue(a.values[to], &y)) *f = (float)(x + (y - x) * k);
            } else if (uint32_t *c = color(a.attribute)) {
                uint32_t x = 0, y = 0;
                double vx[4], vy[4], v[4];
                if (skin::ColorValue(a.values[from], &x) && skin::ColorValue(a.values[to], &y)) {
                    channels(x, vx);
                    channels(y, vy);
                    for (int i = 0; i < 4; ++i) v[i] = vx[i] + (vy[i] - vx[i]) * k;
                    *c = pack(v);
                }
            }
        }
        double k = 1.0;
        skin::Enter kind = skin::Enter::None;
        if (transit(live, &k, &kind)) {
            const float eased = 1.0f - (float)((1.0 - k) * (1.0 - k) * (1.0 - k));
            live.fade *= (float)(k * k * (3.0 - 2.0 * k));
            if (kind == skin::Enter::Rise) live.dy += (1.0f - eased) * 0.35f;
            if (kind == skin::Enter::Zoom) live.scale *= 0.9f + 0.1f * eased;
        }
    };
    for (size_t index = 0; index < drawn_.panels.size(); ++index) {
        skin::Panel &p = drawn_.panels[index];
        if (p.root) AnimateBoxes(p, now, &gone, &motion_[index]);
        play(p.live,
             [&](const std::wstring &a) {
                 return a.compare(0, 9, L"backdrop.") == 0 ? skin::NumberOf(p, L"backdrop", a.substr(9)) : skin::NumberOf(p, L"panel", a);
             },
             [&](const std::wstring &a) {
                 return a.compare(0, 9, L"backdrop.") == 0 ? skin::ColorOf(p, L"backdrop", a.substr(9)) : skin::ColorOf(p, L"panel", a);
             });
        for (skin::Line &l : p.lines) {
            play(l.live, [&](const std::wstring &a) { return skin::NumberOf(l, a); },
                 [&](const std::wstring &) { return (uint32_t *)nullptr; });
            for (skin::Text &t : l.texts) {
                play(t.live, [&](const std::wstring &a) { return skin::NumberOf(t, a); },
                     [&](const std::wstring &a) { return skin::ColorOf(t, a); });
                // A number written as the words, easing toward each new value.
                if (!t.counts) continue;
                const auto m = std::find_if(t.live.motions.begin(), t.live.motions.end(),
                                            [](const skin::Motion &x) { return x.attribute == L"#"; });
                if (m == t.live.motions.end()) continue;
                double v = t.number;
                ease(t.live.key + L"|#", *m, &v, 1);
                wchar_t written[64];
                swprintf(written, 64, L"%.*f", t.decimals, v);
                t.value = written;
                if (t.value == L"-0") t.value = L"0";
            }
        }
    }
    if (gone) {
        // What has gone out is gone: drop it, and draw again from what is left.
        skin::Resolved left = skin_;
        auto over = [&](const skin::Live &l) { return l.leaving >= 0.0 && now >= l.leaving + l.out.delay + l.out.duration; };
        left.panels.erase(std::remove_if(left.panels.begin(), left.panels.end(), [&](const skin::Panel &p) { return over(p.live); }),
                          left.panels.end());
        for (skin::Panel &p : left.panels) {
            p.lines.erase(std::remove_if(p.lines.begin(), p.lines.end(), [&](const skin::Line &l) { return over(l.live); }), p.lines.end());
            for (skin::Line &l : p.lines)
                l.texts.erase(std::remove_if(l.texts.begin(), l.texts.end(), [&](const skin::Text &t) { return over(t.live); }),
                              l.texts.end());
            if (p.root) PruneBoxes(p, now);
        }
        Apply(left, true);  // which animates again
        Refresh(shown_, utcShown_, true);
        return;
    }
    // Format 2's words are the texts themselves: the drawn ones, numbers easing included.
    if (instance_ && !words_.empty()) words_ = WordsOf(drawn_, shown_, utcShown_);
}

void SkinView::SetData(const data::Snapshot &snapshot) {
    const unsigned changed = data::Differences(data_, snapshot);
    data_ = snapshot;
    if (changed & PartsRead()) ++dataVersion_;
}

void SkinView::SetStore(const expr::Value &store, std::shared_ptr<const std::map<std::wstring, data::Picture>> pictures) {
    // Blocks are read whole and never changed in place, so another block is another table.
    if (store.type() == store_.type() && store.table() == store_.table() && pictures == storePictures_) return;
    store_ = store;
    if (pictures != storePictures_) allPictures_.reset();
    storePictures_ = std::move(pictures);
    if (instance_ && instance_->reads().store) ++storeVersion_;
}

void SkinView::SetPictures(std::shared_ptr<const std::map<std::wstring, data::Picture>> pictures, bool samples) {
    if (pictures == chosenPictures_ && samples == samples_) return;
    chosenPictures_ = std::move(pictures);
    samples_ = samples;
    allPictures_.reset();
    // Evaluated again with the store's version: what its settings read as depends on them.
    ++storeVersion_;
}

const std::map<std::wstring, data::Picture> *SkinView::Pictures() {
    // Its backend's pictures ("picture#...") and those its settings name ("file#...") never share a
    // value; one map of both only when there are both.
    if (!chosenPictures_ || chosenPictures_->empty()) return storePictures_.get();
    if (!storePictures_ || storePictures_->empty()) return chosenPictures_.get();
    if (!allPictures_) {
        auto all = std::make_shared<std::map<std::wstring, data::Picture>>(*storePictures_);
        for (const auto &[value, picture] : *chosenPictures_) all->emplace(value, picture);
        allPictures_ = std::move(all);
    }
    return allPictures_.get();
}

void SkinView::SetSecrets(const std::vector<std::wstring> &secrets) {
    if (secrets == secrets_) return;
    secrets_ = secrets;
    // Evaluated again with the store's version: Secret.<id> reads as the store does.
    if (instance_ && instance_->reads().store) ++storeVersion_;
}

void SkinView::SetService(bool ready, const std::vector<std::wstring> &pending) {
    if (ready == ready_ && pending == pending_) return;
    ready_ = ready;
    pending_ = pending;
    // Evaluated again with the store's version: both come from the component's backend.
    if (instance_ && instance_->reads().service) ++storeVersion_;
}

void SkinView::SetScript(const expr::Value &variables) {
    // Each change comes as another table, never one changed in place.
    if (variables.type() == script_.type() && variables.table() == script_.table()) return;
    script_ = variables;
    // Evaluated again with the store's version: both are the component's own.
    if (instance_ && instance_->reads().script) ++storeVersion_;
}

namespace {

// The parts of a snapshot (data::Part bits) that `r` reads.
unsigned PartsOf(const alc::Reads &r) {
    // wallpaper.* is not told apart from the rest: it changes only when a component acts on it.
    unsigned parts = data::kWallpaperPart;
    if (r.battery) parts |= data::kBatteryPart;
    if (r.media) parts |= data::kMediaPart;
    if (r.system) parts |= data::kSystemPart;
    if (r.machine) parts |= data::kMachinePart;
    if (r.restart || r.uptime) parts |= data::kBootPart;
    if (r.network) parts |= data::kNetworkPart;
    if (r.keyboard) parts |= data::kKeyboardPart;
    if (r.cover) parts |= data::kCoverPart;
    if (r.picture) parts |= data::kPicturePart;
    if (r.notifications) parts |= data::kNotificationsPart;
    if (r.calendar) parts |= data::kCalendarPart;
    if (r.focus) parts |= data::kFocusPart;
    return parts;
}

}  // namespace

unsigned SkinView::PartsRead() const {
    // A format 1 component never reads the machine, the network, the keyboard or a picture.
    if (!instance_)
        return ~(unsigned)(data::kMachinePart | data::kBootPart | data::kNetworkPart | data::kKeyboardPart | data::kCoverPart |
                           data::kPicturePart | data::kNotificationsPart | data::kCalendarPart | data::kFocusPart);
    // Only what it can read, which is where its <permissions> say it may (ReadsOf), and of that what
    // the last evaluation did read.
    const unsigned can = PartsOf(instance_->reads());
    return evaluated_ ? can & PartsOf(read_) : can;
}

spectrum::Shape SkinView::ShapeOf(const skin::Text &text) {
    const skin::Spectrum &a = text.audio;
    const int bands = std::clamp(a.bands, 1, 256);
    return {a.bass == skin::Bass::Middle ? (bands + 1) / 2 : bands, a.low, a.high, a.sensitivity, a.smoothing};
}

void SkinView::SetAudio(const spectrum::Frame &frame) {
    for (Audio &a : spectra_) a.bands.Follow(frame, ShapeOf(SpectrumOf(a)));
}

void SkinView::SettleAudio(const spectrum::Frame &frame) {
    for (Audio &a : spectra_) a.bands.Settle(frame, ShapeOf(SpectrumOf(a)));
}

bool SkinView::Moving() const {
    for (const Audio &a : spectra_)
        if (const skin::Spectrum &s = SpectrumOf(a).audio; a.bands.Moving() || s.flow > 0.0f || (s.ring && (s.spin != 0.0f || (s.waves > 0 && s.drift != 0.0f && (s.mode == skin::Mode::Line || s.mode == skin::Mode::Area)))))
            return true;
    return false;
}

bool SkinView::Animating() const {
    for (const Slot &s : slots_)
        for (const Built &b : s.panels) {
            if (!b.tickers.empty()) return true;
            for (const Built::Movie &m : b.movies) {
                const auto set = images_.find(m.asset);
                if (set != images_.end() && MovieFrame(m.text, set->second, Now()) != m.shown) return true;
            }
        }
    if (!animated_) return false;
    if (!arrived_.empty()) return true;
    for (const auto &[id, e] : eased_)
        if (!e.settled) return true;
    const double now = Now();
    if (BoxesPlaying(now)) return true;
    bool moving = false;
    EachLive(skin_, [&](const skin::Live &l) {
        if (moving || l.key.empty()) return;
        if (l.leaving >= 0.0) moving = true;
        const auto born = born_.find(l.key);
        for (const skin::Animation &a : l.animations)
            if (born == born_.end() || Playing(a, now - born->second)) moving = true;
    });
    return moving;
}

std::vector<skin::Sound> SkinView::TakeSounds() { return std::exchange(cameIn_, {}); }

std::wstring SkinView::SoundPath(const std::wstring &asset) const {
    return instance_ && instance_->images() ? instance_->images()->SoundPath(asset) : std::wstring();
}

void SkinView::Restart() {
    evaluated_ = false;
    eased_.clear();
    born_.clear();
    arrived_.clear();
}

bool SkinView::Tick() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return Tick(now);
}

bool SkinView::Tick(const SYSTEMTIME &now, uint64_t utc) {
    if (!utc) {
        FILETIME ft{};
        GetSystemTimeAsFileTime(&ft);
        utc = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
    }
    if (instance_) Evaluate(now, utc);
    return Refresh(now, utc, false);
}

bool SkinView::Refresh(const SYSTEMTIME &now, uint64_t utc, bool force) {
    const bool playing = everySecond_ && data_.media.state == data::MediaState::Playing;
    if (!force && !words_.empty() && dataShown_ == dataVersion_ && now.wMinute == shown_.wMinute && now.wHour == shown_.wHour &&
        now.wDay == shown_.wDay && now.wMonth == shown_.wMonth && now.wYear == shown_.wYear &&
        (!playing || now.wSecond == shown_.wSecond))
        return false;
    shown_ = now;
    utcShown_ = utc;
    dataShown_ = dataVersion_;
    std::vector<std::vector<std::vector<std::wstring>>> words = WordsOf(drawn_, now, utc);
    if (words == words_) return false;
    words_ = std::move(words);
    ++version_;
    return true;
}

std::vector<std::vector<std::vector<std::wstring>>> SkinView::WordsOf(const skin::Resolved &skin, const SYSTEMTIME &now,
                                                                      uint64_t utc) {
    std::vector<std::vector<std::vector<std::wstring>>> words;
    for (const skin::Panel &p : skin.panels) {
        auto &panel = words.emplace_back();
        const data::Context context{&data_, p.until, utc};
        auto holds = [&](const std::optional<data::Condition> &when) {
            return !when || Holds(*when, format_, style_, now, &context);
        };
        const bool panelShown = holds(p.when);
        for (const skin::Line &l : p.lines) {
            auto &line = panel.emplace_back();
            const bool lineShown = panelShown && l.shown && holds(l.when);
            for (const skin::Text &t : l.texts) {
                std::wstring w;
                if (lineShown && t.shown && holds(t.when)) {
                    double f = 0.0;
                    if (t.spectrum || t.shape) w = L"~";  // shown; a spectrum is drawn every frame
                    else if (t.image) {
                        if (Image(t.value)) w = t.value;  // drawn only once it is there
                    } else if (t.literal && t.bar) {
                        if (t.fraction >= 0.0f) w = std::to_wstring((int)std::lround(t.fraction * 10000.0f));
                    } else if (t.literal) w = Cased(t.value, t.textCase, format_.locale);
                    else if (!t.bar) w = Cased(FillText(t.value, format_, style_, now, &context), t.textCase, format_.locale);
                    else if (t.value.size() > 2 && data::FractionOf(t.value.substr(1, t.value.size() - 2), context, &f))
                        w = std::to_wstring((int)std::lround(f * 10000.0));  // in ten-thousandths
                }
                line.push_back(std::move(w));
            }
        }
    }
    return words;
}

SkinView::Font SkinView::FileFont(const std::wstring &id) const {
    files::File file;
    std::wstring why;
    Font font;
    ComPtr<IDWriteFactory5> write;
    ComPtr<IDWriteFontFile> reference;
    ComPtr<IDWriteFontSetBuilder1> builder;
    ComPtr<IDWriteFontSet> set;
    ComPtr<IDWriteFontCollection1> collection;
    ComPtr<IDWriteFontFamily1> first;
    ComPtr<IDWriteLocalizedStrings> names;
    UINT32 index = 0, length = 0;
    BOOL exists = FALSE;
    if (!files::LoadFont(id, &file, &why)) {
        ALOG(L"skin: %s -- the default font instead", why.c_str());
        return font;
    }
    // Grouped into families by weight, width and slope, as a text format looks them up.
    if (FAILED(write_.As(&write)) || FAILED(write->CreateFontFileReference(file.path.c_str(), nullptr, &reference)) ||
        FAILED(write->CreateFontSetBuilder(&builder)) || FAILED(builder->AddFontFile(reference.Get())) ||
        FAILED(builder->CreateFontSet(&set)) || FAILED(write->CreateFontCollectionFromFontSet(set.Get(), &collection)) ||
        collection->GetFontFamilyCount() == 0 || FAILED(collection->GetFontFamily(0, &first)) ||
        FAILED(first->GetFamilyNames(&names))) {
        ALOG(L"skin: font file %s (%s) cannot be read -- the default font instead", id.c_str(), file.name.c_str());
        return font;
    }
    if (FAILED(names->FindLocaleName(L"en-us", &index, &exists)) || !exists) index = 0;
    if (FAILED(names->GetStringLength(index, &length))) return font;
    std::wstring family(length + 1, L'\0');
    if (FAILED(names->GetString(index, family.data(), length + 1))) return font;
    family.resize(length);
    font.family = family;
    font.collection = collection;
    return font;
}

SkinView::Font SkinView::FontOf(const std::wstring &wanted) const {
    if (files::IsFileId(wanted)) {
        auto found = files_.find(wanted);
        if (found == files_.end()) found = files_.emplace(wanted, FileFont(wanted)).first;
        if (!found->second.family.empty()) return found->second;
    }
    std::wstring family;
    if (!wanted.empty() && HasFamily(write_.Get(), wanted)) family = wanted;
    // The icon fonts of Windows 11 and Windows 10 put the same icons at the same code points.
    else if (wanted == L"Segoe Fluent Icons" && HasFamily(write_.Get(), L"Segoe MDL2 Assets")) family = L"Segoe MDL2 Assets";
    else if (wanted == L"Segoe MDL2 Assets" && HasFamily(write_.Get(), L"Segoe Fluent Icons")) family = L"Segoe Fluent Icons";
    else family = HasFamily(write_.Get(), L"Segoe UI Variable Display") ? L"Segoe UI Variable Display" : L"Segoe UI";
    return {family, system_};
}

void SkinView::Figures(IDWriteTextLayout *layout, const skin::Text &text, DWRITE_TEXT_RANGE range) const {
    if (!text.tabular) return;
    ComPtr<IDWriteTypography> typography;
    if (FAILED(write_->CreateTypography(&typography))) return;
    typography->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
    layout->SetTypography(typography.Get(), range);
}

ComPtr<IDWriteTextLayout> SkinView::Alone(const skin::Text &t, const std::wstring &words, float px) const {
    ComPtr<IDWriteTextFormat> format;
    ComPtr<IDWriteTextLayout> layout;
    const Font font = FontOf(t.font);
    if (FAILED(write_->CreateTextFormat(font.family.c_str(), font.collection.Get(), (DWRITE_FONT_WEIGHT)t.weight,
                                        t.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, px * t.size, format_.locale.c_str(), &format)) ||
        FAILED(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP)) ||
        FAILED(write_->CreateTextLayout(words.c_str(), (UINT32)words.size(), format.Get(), kUnbounded, kUnbounded,
                                        &layout)))
        return nullptr;
    HanForms(layout.Get(), words, han_);
    const DWRITE_TEXT_RANGE all{0, (UINT32)words.size()};
    ComPtr<IDWriteTextLayout1> spaced;
    if (t.tracking != 0.0f && SUCCEEDED(layout.As(&spaced)))
        spaced->SetCharacterSpacing(0.0f, t.tracking * px * t.size, 0.0f, all);
    Figures(layout.Get(), t, all);
    return layout;
}

std::wstring SkinView::Fit(const skin::Text &t, const std::wstring &words, float px) const {
    if (t.max <= 0.0f || words.empty()) return words;
    const float room = t.max * px;
    auto width = [&](const std::wstring &s) {
        DWRITE_TEXT_METRICS m{};
        const ComPtr<IDWriteTextLayout> layout = Alone(t, s, px);
        return layout && SUCCEEDED(layout->GetMetrics(&m)) ? m.widthIncludingTrailingWhitespace : 0.0f;
    };
    if (width(words) <= room) return words;
    // The longest beginning that fits with the ellipsis after it, never ending on half a pair or
    // on a space.
    auto cut = [&](size_t n) {
        if (n && words[n - 1] >= 0xD800 && words[n - 1] <= 0xDBFF) --n;
        std::wstring s = words.substr(0, n);
        while (!s.empty() && s.back() == L' ') s.pop_back();
        return s + L"…";
    };
    size_t lo = 0, hi = words.size();
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if (width(cut(mid)) <= room) lo = mid;
        else hi = mid - 1;
    }
    return cut(lo);
}

bool SkinView::Lay(Line &line, const skin::Panel &panel, const skin::Line &source,
                   const std::vector<std::wstring> &given, float px, float spectra) {
    struct Run {
        const skin::Text *text;
        UINT32 start, length;
        float lead;  // the space before it: none before the first thing the line draws
    };
    auto widthOf = [&](const skin::Text &t, const std::wstring &s) {
        DWRITE_TEXT_METRICS m{};
        const ComPtr<IDWriteTextLayout> layout = Alone(t, s, px);
        return layout && SUCCEEDED(layout->GetMetrics(&m)) ? m.widthIncludingTrailingWhitespace : 0.0f;
    };
    // A text may be cut short to its widest, wrap onto more lines, or scroll; one laid out apart is
    // held in the line, like a bar, by one character.
    std::vector<std::wstring> words(given.size());
    std::vector<bool> scrolls(given.size(), false);
    for (size_t i = 0; i < source.texts.size() && i < given.size(); ++i) {
        const skin::Text &t = source.texts[i];
        if (Boxlike(t)) words[i] = given[i];
        else if (t.scroll && t.max > 0.0f) {
            words[i] = given[i];
            scrolls[i] = !given[i].empty() && widthOf(t, given[i]) > t.max * px;
        } else if (t.lines > 1 && t.max > 0.0f) words[i] = given[i];
        else words[i] = Fit(t, given[i], px);
    }
    auto apart = [&](size_t i) {
        const skin::Text &t = source.texts[i];
        return Boxlike(t) || scrolls[i] || t.rise != 0.0f || t.live.Transformed() || t.outline > 0.0f || t.glow > 0.0f ||
               (t.lines > 1 && t.max > 0.0f);
    };
    std::wstring s;
    std::vector<Run> runs;
    float largest = 0.0f;  // the largest text beside a bar, which it is centred on
    for (size_t i = 0; i < source.texts.size() && i < words.size(); ++i) {
        if (words[i].empty()) continue;
        const skin::Text &t = source.texts[i];
        runs.push_back({&t, (UINT32)s.size(), apart(i) ? 1u : (UINT32)words[i].size(), runs.empty() ? 0.0f : t.space * px});
        s += apart(i) ? std::wstring(1, (wchar_t)0xFFFC) : words[i];
        if (!Boxlike(t)) largest = std::max(largest, t.size);
    }
    line.layout.Reset();
    line.runs.clear();
    line.rooms.clear();
    line.tracks.clear();
    line.spill = 0.0f;
    line.below = 0.0f;
    line.words = false;
    if (runs.empty()) return true;  // nothing to say on this line
    for (const Run &r : runs) line.runs.push_back({(size_t)(r.text - source.texts.data()), {r.start, r.length}});

    // The layout's own font is the first text's; a bar or a spectrum has none.
    const auto firstText =
        std::find_if(runs.begin(), runs.end(), [](const Run &r) { return !Boxlike(*r.text); });
    const skin::Text &first = firstText != runs.end() ? *firstText->text : *runs.front().text;
    const std::wstring &locale = format_.locale;
    ComPtr<IDWriteTextFormat> format;
    const Font firstFont = FontOf(first.font);
    if (FAILED(write_->CreateTextFormat(firstFont.family.c_str(), firstFont.collection.Get(), (DWRITE_FONT_WEIGHT)first.weight,
                                        first.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, px * first.size, locale.c_str(), &format)) ||
        FAILED(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP)) ||
        FAILED(write_->CreateTextLayout(s.c_str(), (UINT32)s.size(), format.Get(), kUnbounded, kUnbounded,
                                        &line.layout)))
        return false;
    HanForms(line.layout.Get(), s, han_);
    ComPtr<IDWriteTextLayout1> spaced;
    line.layout.As(&spaced);
    // Wrapped lines line up as the panel's do.
    const int column = panel.align == skin::Align::Auto ? panel.anchor % 3
                       : panel.align == skin::Align::Left ? 0
                       : panel.align == skin::Align::Center ? 1
                                                            : 2;
    for (const Run &r : runs) {
        const skin::Text &t = *r.text;
        const size_t index = (size_t)(r.text - source.texts.data());
        const DWRITE_TEXT_RANGE range{r.start, r.length};
        const float fade = t.live.fade;
        line.words = line.words || !Boxlike(t);
        if (t.spectrum) {
            // A line's stroke reaches half its width beyond the room, and its glow further; bars,
            // cells and dots stay in it.
            const float stroke = std::max(1.0f, t.audio.stroke * px);
            const float overhang = t.audio.mode == skin::Mode::Line || t.audio.mode == skin::Mode::Area
                                       ? std::ceil(stroke / 2.0f) + 1.0f
                                       : 0.0f;
            auto at = std::make_shared<D2D1_POINT_2F>(D2D1::Point2F(-kUnbounded, -kUnbounded));
            const float width = std::max(1.0f, t.length * px * spectra);
            ComPtr<IDWriteInlineObject> room;
            room.Attach(new Room(r.lead, width, std::max(1.0f, t.audio.height * px), overhang, at));
            line.layout->SetInlineObject(room.Get(), range);
            line.rooms.push_back({index, std::move(at), width});
            continue;
        }
        if (t.image || t.shape) {
            const float axis = 0.35f * px * (largest > 0.0f ? largest : 1.0f);
            const float height = std::max(1.0f, t.size * px);
            ComPtr<IDWriteInlineObject> box;
            float width = 0.0f;
            if (t.image) {
                const Frameset *set = Frames(t.value);
                if (!set || set->frames.empty()) continue;
                const ComPtr<ID2D1Bitmap1> &bitmap = set->frames.front();
                const D2D1_SIZE_F size = bitmap->GetSize();
                // As wide as its proportions make it at this height, unless a width is given.
                width = std::max(1.0f, t.length > 0.0f ? t.length * px : height * size.width / std::max(1.0f, size.height));
                if (set->frames.size() > 1) {
                    // Its frames change as it plays: a room it is drawn into each frame, apart from the line.
                    auto at = std::make_shared<D2D1_POINT_2F>(D2D1::Point2F(-kUnbounded, -kUnbounded));
                    ComPtr<IDWriteInlineObject> room;
                    room.Attach(new Room(r.lead, width, height, 0.0f, at, axis + height / 2.0f));
                    line.layout->SetInlineObject(room.Get(), range);
                    Line::Room place{index, std::move(at), width};
                    place.height = height;
                    place.movie = true;
                    line.rooms.push_back(std::move(place));
                    line.spill = std::max(line.spill, SpillOf(TurnOf(t.live, D2D1::RectF(0, 0, width, height), px), D2D1::RectF(0, 0, width, height)));
                    continue;
                }
                box.Attach(new Sprite(dc_.Get(), factory_.Get(), bitmap, t, px, r.lead, width, height, axis));
            } else {
                width = std::max(1.0f, t.length * px);
                box.Attach(new Figure(dc_.Get(), factory_.Get(), t, px, r.lead, width, height, axis));
            }
            line.layout->SetInlineObject(box.Get(), range);
            const float stroke = t.shape ? t.strokeWidth * px : 0.0f;
            line.spill = std::max(line.spill, SpillOf(TurnOf(t.live, D2D1::RectF(0, 0, width, height), px), D2D1::RectF(0, 0, width, height)) + stroke);
            continue;
        }
        if (t.bar) {
            const float fraction = std::clamp((float)std::wcstod(words[index].c_str(), nullptr) / 10000.0f, 0.0f, 1.0f);
            // About the middle of the figures beside it.
            const float axis = 0.35f * px * (largest > 0.0f ? largest : 1.0f);
            std::shared_ptr<Track> track;
            if (t.slider && t.button >= 0) {
                track = std::make_shared<Track>();
                line.tracks.push_back({index, track});
            }
            ComPtr<IDWriteInlineObject> bar;
            bar.Attach(new Bar(dc_.Get(), t, px, r.lead, axis, fraction, track));
            line.layout->SetInlineObject(bar.Get(), range);
            // A knob at either end reaches half its width past the track.
            const float knob = t.slider ? std::max(0.0f, t.thumb * px) : 0.0f;
            const D2D1_RECT_F box = D2D1::RectF(0, 0, t.length * px, std::max({1.0f, t.thickness * px, knob}));
            line.spill = std::max(line.spill, SpillOf(TurnOf(t.live, box, px), box) + std::ceil(knob / 2.0f));
            continue;
        }
        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(dc_->CreateSolidColorBrush(ColorOf(t.color, t.opacity * fade), &brush))) return false;
        if (scrolls[index]) {
            // Its room is as wide as its widest; the words scroll round in it, drawn each frame.
            const ComPtr<IDWriteTextLayout> own = Alone(t, words[index], px);
            if (!own) return false;
            if (t.strike) own->SetStrikethrough(TRUE, {0, (UINT32)words[index].size()});
            DWRITE_TEXT_METRICS m{};
            DWRITE_LINE_METRICS lm{};
            UINT32 count = 0;
            own->GetMetrics(&m);
            own->GetLineMetrics(&lm, 1, &count);
            auto at = std::make_shared<D2D1_POINT_2F>(D2D1::Point2F(-kUnbounded, -kUnbounded));
            const float width = std::max(1.0f, t.max * px);
            ComPtr<IDWriteInlineObject> room;
            room.Attach(new Room(r.lead, width, std::max(1.0f, m.height), 0.0f, at, lm.baseline + t.rise * px));
            line.layout->SetInlineObject(room.Get(), range);
            Line::Room place{index, std::move(at), width};
            place.ticker = own;
            place.brush = brush;
            place.height = std::max(1.0f, m.height);
            place.words = m.widthIncludingTrailingWhitespace;
            line.rooms.push_back(std::move(place));
            continue;
        }
        if (apart(index)) {
            ComPtr<IDWriteTextLayout> own = Alone(t, words[index], px);
            if (!own) return false;
            if (t.lines > 1 && t.max > 0.0f) {
                // Wrapped to its widest on at most `lines` lines, the last cut short with an ellipsis.
                own->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                own->SetMaxWidth(std::max(1.0f, t.max * px));
                own->SetTextAlignment(column == 0 ? DWRITE_TEXT_ALIGNMENT_LEADING
                                      : column == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER
                                                    : DWRITE_TEXT_ALIGNMENT_TRAILING);
                UINT32 count = 0;
                own->GetLineMetrics(nullptr, 0, &count);
                std::vector<DWRITE_LINE_METRICS> metrics(std::max<UINT32>(count, 1));
                if (count) own->GetLineMetrics(metrics.data(), count, &count);
                // The line after it is set from its last baseline.
                const size_t shown = std::min<size_t>(count, (size_t)t.lines);
                float down = 0.0f;
                for (size_t k = 0; k + 1 < shown; ++k) down += metrics[k].height;
                if (shown > 1) line.below = std::max(line.below, down + metrics[shown - 1].baseline - metrics[0].baseline);
                if ((int)count > t.lines) {
                    float height = 0.0f;
                    for (int k = 0; k < t.lines && k < (int)count; ++k) height += metrics[(size_t)k].height;
                    own->SetMaxHeight(height);
                    ComPtr<IDWriteInlineObject> ellipsis;
                    write_->CreateEllipsisTrimmingSign(own.Get(), &ellipsis);
                    const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                    own->SetTrimming(&trimming, ellipsis.Get());
                }
                // As wide as its widest line, so that it lines up by its words rather than its room.
                DWRITE_TEXT_METRICS m{};
                if (SUCCEEDED(own->GetMetrics(&m))) own->SetMaxWidth(std::max(1.0f, std::ceil(m.width)));
            }
            if (t.strike) own->SetStrikethrough(TRUE, {0, (UINT32)words[index].size()});
            Apart::Look look;
            look.fill = brush;
            look.live = t.live;
            look.px = px;
            look.factory = factory_.Get();
            look.round = round_.Get();
            if (t.outline > 0.0f && t.outlineOpacity * fade > 0.0f) {
                ComPtr<ID2D1SolidColorBrush> outline;
                if (SUCCEEDED(dc_->CreateSolidColorBrush(ColorOf(t.outlineColor, t.outlineOpacity * fade), &outline))) {
                    look.outline = outline;
                    look.outlineWidth = t.outline * px;
                }
            }
            if (t.glow > 0.0f && t.glowOpacity * fade > 0.0f) {
                // The words alone, recorded now, are blurred into their glow as the line is drawn.
                ComPtr<ID2D1CommandList> recorded;
                ComPtr<ID2D1SolidColorBrush> white;
                if (SUCCEEDED(dc_->CreateCommandList(&recorded)) &&
                    SUCCEEDED(dc_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &white))) {
                    dc_->SetTarget(recorded.Get());
                    dc_->BeginDraw();
                    dc_->DrawTextLayout(D2D1::Point2F(0, 0), own.Get(), white.Get());
                    const HRESULT drawn = dc_->EndDraw();
                    dc_->SetTarget(nullptr);
                    if (SUCCEEDED(drawn) && SUCCEEDED(recorded->Close())) {
                        look.glow = recorded;
                        look.glowBlur = t.glow * px / 2.0f;
                        look.glowColor = ColorOf(t.glowColor, t.glowOpacity * fade);
                    }
                }
            }
            ComPtr<Apart> held;
            held.Attach(new Apart(dc_.Get(), own, std::move(look), r.lead, t.rise * px));
            line.layout->SetInlineObject(held.Get(), range);
            const D2D1_RECT_F box = D2D1::RectF(0, 0, held->width(), held->height());
            line.spill = std::max(line.spill, SpillOf(TurnOf(t.live, box, px), box) + t.glow * px * 1.5f + t.outline * px);
            continue;
        }
        // Each text's own collection with its family: a file's family is found in no other.
        const Font font = FontOf(t.font);
        line.layout->SetFontCollection(font.collection.Get(), range);
        line.layout->SetFontFamilyName(font.family.c_str(), range);
        line.layout->SetFontWeight((DWRITE_FONT_WEIGHT)t.weight, range);
        line.layout->SetFontStyle(t.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, range);
        line.layout->SetFontSize(px * t.size, range);
        line.layout->SetDrawingEffect(brush.Get(), range);
        if (t.strike) line.layout->SetStrikethrough(TRUE, range);
        Figures(line.layout.Get(), t, range);
        if (spaced) {
            // Tracking is in the text's own em; the space before it in the panel's.
            const float tracking = t.tracking * px * t.size;
            if (tracking != 0.0f) spaced->SetCharacterSpacing(0.0f, tracking, 0.0f, range);
            if (r.lead != 0.0f) spaced->SetCharacterSpacing(r.lead, tracking, 0.0f, {r.start, 1});
        }
    }

    DWRITE_LINE_METRICS lm{};
    UINT32 lines = 0;
    DWRITE_OVERHANG_METRICS ink{};
    DWRITE_TEXT_METRICS tm{};
    if (FAILED(line.layout->GetLineMetrics(&lm, 1, &lines)) || FAILED(line.layout->GetOverhangMetrics(&ink)) ||
        FAILED(line.layout->GetMetrics(&tm)))
        return false;
    line.baseline = lm.baseline;
    line.inkLeft = -ink.left;
    line.inkRight = kUnbounded + ink.right;
    line.inkTop = -ink.top;
    line.inkBottom = kUnbounded + ink.bottom;
    if (line.inkRight <= line.inkLeft || line.inkBottom <= line.inkTop) {  // only spaces
        line.layout.Reset();
        return true;
    }
    line.boxWidth = tm.width;
    line.boxHeight = tm.height;

    // Texts that hang -- an AM/PM marker beside the numbers -- are left out of the alignment.
    line.coreLeft = line.inkLeft;
    line.coreRight = line.inkRight;
    const auto firstCore = std::find_if(runs.begin(), runs.end(), [](const Run &r) { return !r.text->hang; });
    const auto lastCore = std::find_if(runs.rbegin(), runs.rend(), [](const Run &r) { return !r.text->hang; });
    if (firstCore != runs.end() && (runs.front().text->hang || runs.back().text->hang)) {
        const UINT32 start = firstCore->start, end = lastCore->start + lastCore->length;
        DWRITE_HIT_TEST_METRICS hit{};
        UINT32 count = 0;
        if (SUCCEEDED(line.layout->HitTestTextRange(start, end - start, 0.0f, 0.0f, &hit, 1, &count)) && count == 1) {
            // The range starts with the space before its first text, which belongs to the gap
            // after what hangs, not to what is aligned.
            if (runs.front().text->hang) line.coreLeft = hit.left + firstCore->lead;
            if (runs.back().text->hang) line.coreRight = hit.left + hit.width;
        }
    }
    return true;
}

void SkinView::DrawLine(const Line &l, const skin::Line &source, D2D1_POINT_2F at, float px, ID2D1Brush *brush) {
    // A format 2 line may be turned about its ink box and faded as a whole.
    const D2D1_RECT_F box = D2D1::RectF(at.x + l.inkLeft, at.y + l.inkTop, at.x + l.inkRight, at.y + l.inkBottom);
    const Turned turned(dc_.Get(), TurnOf(source.live, box, px));
    const float opacity = std::clamp(source.opacity * source.live.fade, 0.0f, 1.0f);
    if (opacity <= 0.0f) return;
    const bool layered = opacity < 1.0f;
    if (layered)
        dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                              D2D1::IdentityMatrix(), opacity),
                       nullptr);
    dc_->DrawTextLayout(at, l.layout.Get(), brush);
    if (layered) dc_->PopLayer();
}

bool SkinView::Rooms(Built &built, size_t index, std::vector<Line> &lines, D2D1_SIZE_U size, float px) {
    const skin::Panel &panel = drawn_.panels[index];
    // The spectra's and scrolling words' rooms, now that drawing the lines has put them somewhere,
    // and a bitmap the size of the text's to draw them into each frame.
    for (size_t i = 0; i < lines.size(); ++i)
        for (const Line::Room &room : lines[i].rooms) {
            if (room.at->x <= -kUnbounded) continue;  // not drawn
            const skin::Text &t = panel.lines[i].texts[room.text];
            if (room.movie) {
                Built::Movie movie;
                movie.box = D2D1::RectF(room.at->x, room.at->y, room.at->x + room.width, room.at->y + room.height);
                movie.asset = t.value;
                movie.text = t;
                built.movies.push_back(std::move(movie));
                continue;
            }
            if (room.ticker) {
                Built::Ticker ticker;
                ticker.box = D2D1::RectF(room.at->x, room.at->y, room.at->x + room.width, room.at->y + room.height);
                ticker.layout = room.ticker;
                ticker.brush = room.brush;
                ticker.width = room.words;
                ticker.speed = std::max(0.1f, t.speed) * px;
                built.tickers.push_back(std::move(ticker));
                continue;
            }
            Built::Spectrum place;
            for (size_t k = 0; k < spectra_.size(); ++k)
                if (spectra_[k].panel == index && spectra_[k].line == i && spectra_[k].text == room.text) place.audio = k;
            place.line = i;
            place.text = room.text;
            place.box = D2D1::RectF(room.at->x, room.at->y, room.at->x + room.width,
                                    room.at->y + std::max(1.0f, t.audio.height * px));
            if (Brushes(place, t)) built.spectra.push_back(std::move(place));
        }
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if ((!built.spectra.empty() || !built.tickers.empty() || !built.movies.empty()) &&
        FAILED(dc_->CreateBitmap(size, nullptr, 0, &props, &built.live))) {
        built.spectra.clear();
        built.tickers.clear();
        built.movies.clear();
        built.live.Reset();
    }
    return true;
}

void SkinView::Backdrop(Built &built, const skin::Panel &panel, float left, float upper, float right, float lower, float px) {
    if (panel.backdrop <= 0.0f && panel.glass <= 0.0f) return;
    if (panel.backdropShape == skin::Shape::Plate || panel.glass > 0.0f) {
        // A rounded rectangle around the ink, as far out from it as the padding says.
        const float padX = std::round(panel.backdropPaddingX * px), padY = std::round(panel.backdropPaddingY * px);
        const D2D1_RECT_F rect = D2D1::RectF(left - padX, upper - padY, right + padX, lower + padY);
        const float radius = std::min({panel.backdropRadius * px, (rect.right - rect.left) / 2.0f, (rect.bottom - rect.top) / 2.0f});
        built.plate = true;
        built.glass = panel.glass > 0.0f;
        built.plateArea = D2D1::RoundedRect(rect, radius, radius);
        built.mirrored = rect;
        ComPtr<ID2D1SolidColorBrush> fill;
        if (SUCCEEDED(dc_->CreateSolidColorBrush(ColorOf(panel.backdropColor, panel.backdrop), &fill))) built.backdrop = fill;
        return;
    }
    // An ellipse around the ink, fading to nothing well before its edge.
    const D2D1_POINT_2F centre = D2D1::Point2F((left + right) / 2.0f, (upper + lower) / 2.0f);
    built.backdropArea = D2D1::Ellipse(centre, (right - left) * 0.8f + 1.5f * px, (lower - upper) * 0.9f + 1.5f * px);
    // Roughly a Gaussian, so that no ring shows where it ends.
    const D2D1_COLOR_F c = ColorOf(panel.backdropColor, panel.backdrop);
    const float falloff[][2] = {{0.0f, 1.0f}, {0.25f, 0.9f}, {0.5f, 0.6f}, {0.7f, 0.3f}, {0.85f, 0.1f}, {1.0f, 0.0f}};
    D2D1_GRADIENT_STOP stops[ARRAYSIZE(falloff)];
    for (size_t k = 0; k < ARRAYSIZE(falloff); ++k) stops[k] = {falloff[k][0], D2D1::ColorF(c.r, c.g, c.b, c.a * falloff[k][1])};
    ComPtr<ID2D1GradientStopCollection> gradient;
    ComPtr<ID2D1RadialGradientBrush> glow;
    if (SUCCEEDED(dc_->CreateGradientStopCollection(stops, ARRAYSIZE(stops), &gradient)) &&
        SUCCEEDED(dc_->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(centre, D2D1::Point2F(), built.backdropArea.radiusX, built.backdropArea.radiusY),
            gradient.Get(), &glow)))
        built.backdrop = glow;
}

// Whether `words` holds what building the panel reads: a list for each of its lines, a word for each text of a
// line. It does whenever the words were worked out after the panels last changed, which every way here sees to;
// building reads them by index all the same, and so does not take it on trust.
static bool WordsFit(const std::vector<std::vector<std::vector<std::wstring>>> &words, const skin::Resolved &drawn, size_t index) {
    if (index >= drawn.panels.size() || index >= words.size()) return false;
    const skin::Panel &panel = drawn.panels[index];
    if (words[index].size() != panel.lines.size()) return false;
    for (size_t i = 0; i < panel.lines.size(); ++i)
        if (words[index][i].size() != panel.lines[i].texts.size()) return false;
    return true;
}

bool SkinView::Build(Built &built, size_t index, UINT width, UINT height) {
    ++builds_;
    built = Built{};
    if (!WordsFit(words_, drawn_, index)) return false;
    const skin::Panel &panel = drawn_.panels[index];
    built.source = panel;
    built.words = words_[index];
    if (panel.free) return BuildFree(built, index, width, height);
    if (panel.root) return panel.Tilted() ? BuildTilted(built, index, width, height) : BuildBoxes(built, index, width, height);
    const auto &words = words_[index];
    const int column = panel.anchor % 3, row = panel.anchor / 3;
    const int alignColumn = panel.align == skin::Align::Auto     ? column
                            : panel.align == skin::Align::Left   ? 0
                            : panel.align == skin::Align::Center ? 1
                                                                 : 2;
    const float w = (float)width, h = (float)height;
    const float margin = PanelMargin(panel, w, h);

    float px = h * panel.size / 100.0f;
    std::vector<Line> lines(panel.lines.size());
    // Narrow or portrait displays: a panel whose text is wider than the space between its margins
    // is drawn smaller to fit. A line with a spectrum may run the display's whole width instead:
    // set wider than that, its spectra are shortened, keeping their height and the panel's size,
    // until the line is a hair wider than the display. A box that wide is centred on the display
    // (PanelShift), so the spectrum lies flush with both edges whatever the panel is placed by.
    const float between = w - 2.0f * margin;
    constexpr float kPastDisplay = 0.25f;
    bool any = false;
    std::vector<float> baselines(lines.size(), 0.0f);
    float top = 0.0f, bottom = 0.0f, lastBaseline = 0.0f, before = 0.0f, after = 0.0f, spill = 0.0f;
    PanelFitting fitting;
    // Each line is placed by a reference point: its left ink edge, its centre or its right edge.
    auto ref = [&](const Line &l) {
        return alignColumn == 0 ? l.coreLeft : alignColumn == 1 ? (l.coreLeft + l.coreRight) / 2.0f : l.coreRight;
    };
    // Laid out, then, on a display narrower than the one it is taken to be made for, moved in from its
    // side and laid out again smaller about the point its anchor holds while its ink reaches past the
    // sides further than it would there (PanelFit); one as wide as the display is centred on it
    // instead (PanelShift).
    for (int fit = 0;; ++fit) {
        for (int pass = 0; pass < 3; ++pass) {
            float shrink = 1.0f;
            any = false;
            for (size_t i = 0; i < lines.size(); ++i) {
                Line &line = lines[i];
                if (!Lay(line, panel, panel.lines[i], words[i], px)) return false;
                if (!line.layout) continue;
                any = true;
                float wide = line.inkRight - line.inkLeft;
                if (line.rooms.empty() ||
                    std::all_of(line.rooms.begin(), line.rooms.end(), [](const Line::Room &r) { return r.ticker || r.movie; })) {
                    if (wide > between && between > 0.0f) shrink = std::min(shrink, between / wide);
                    continue;
                }
                const float over = wide - (w + kPastDisplay);
                if (over <= 0.0f) continue;
                float lengths = 0.0f;
                for (const Line::Room &r : line.rooms)
                    if (!r.ticker && !r.movie) lengths += r.width;
                if (over < lengths) {  // the spectra can give up that much
                    if (!Lay(line, panel, panel.lines[i], words[i], px, (lengths - over) / lengths)) return false;
                    wide = line.inkRight - line.inkLeft;
                }
                if (wide > w + 1.0f) shrink = std::min(shrink, w / wide);  // its text alone is wider
            }
            if (shrink >= 1.0f || pass == 2) break;
            px *= shrink;
        }
        if (!any) return true;  // nothing to draw

        // Vertical positions from the first line's baseline. Each further line starts its ink
        // `gap` below the baseline above it.
        std::fill(baselines.begin(), baselines.end(), 0.0f);
        top = 0.0f, bottom = 0.0f, lastBaseline = 0.0f;
        float previous = 0.0f;
        bool first = true;
        for (size_t i = 0; i < lines.size(); ++i) {
            const Line &l = lines[i];
            if (!l.layout) continue;
            baselines[i] = first ? 0.0f : previous + panel.lines[i].gap * px + (l.baseline - l.inkTop);
            if (first) top = l.inkTop - l.baseline;
            bottom = std::max(bottom, baselines[i] + l.inkBottom - l.baseline);
            previous = lastBaseline = baselines[i] + l.below;
            first = false;
        }

        before = 0.0f, after = 0.0f, spill = 0.0f;
        for (size_t i = 0; i < lines.size(); ++i) {
            const Line &l = lines[i];
            if (!l.layout) continue;
            before = std::max(before, ref(l) - l.inkLeft);
            after = std::max(after, l.inkRight - ref(l));
            const D2D1_RECT_F ink = D2D1::RectF(l.inkLeft, l.inkTop, l.inkRight, l.inkBottom);
            spill = std::max(spill, l.spill + SpillOf(TurnOf(panel.lines[i].live, ink, px), ink));
        }
        fitting = before + after < w ? PanelFit(column, panel.offsetX, panel.margin, before, after, w, h, panel.pin) : PanelFitting{};
        if (fitting.scale >= 1.0f || fit == 3) break;
        px *= fitting.scale;
    }
    float reach = 0.05f;
    for (const skin::Shadow &s : panel.shadows)
        reach = std::max(reach, s.blur * 3.0f + std::max(std::fabs(s.x), std::fabs(s.y)));
    const float pad = std::ceil(px * reach) + 2.0f + spill;

    const D2D1_SIZE_U size =
        D2D1::SizeU((UINT32)std::ceil(before + after + 2 * pad), (UINT32)std::ceil(bottom - top + 2 * pad));
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(dc_->CreateBitmap(size, nullptr, 0, &props, &built.text)) ||
        FAILED(dc_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &brush)))
        return false;
    const float refX = std::round(pad + before), originY = std::round(pad - top);
    std::vector<D2D1_POINT_2F> origins(lines.size());
    dc_->SetTarget(built.text.Get());
    dc_->BeginDraw();
    dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
    for (size_t i = 0; i < lines.size(); ++i) {
        const Line &l = lines[i];
        if (!l.layout) continue;
        origins[i] = D2D1::Point2F(std::round(refX - ref(l)), std::round(originY + baselines[i]) - l.baseline);
        DrawLine(l, panel.lines[i], origins[i], px, brush.Get());
    }
    const HRESULT hr = dc_->EndDraw();
    dc_->SetTarget(nullptr);
    if (FAILED(hr)) return false;
    Rooms(built, index, lines, size, px);

    const D2D1_POINT_2F point = PanelPoint(panel, w, h);
    const float anchorX = point.x + fitting.shift, anchorY = point.y;
    const float refY = row == 0 ? top : row == 1 ? (top + lastBaseline) / 2.0f : lastBaseline;
    built.at = D2D1::Point2F(std::floor(anchorX - refX), std::floor(anchorY - (originY + refY)));
    // The panel may hang past the edges of its display, cut off there, but no further than
    // PanelShift allows (a drag that went too far, or a theme made on a display of another shape).
    built.at.x += PanelShift(built.at.x + refX - before, built.at.x + refX + after, w);
    built.at.y += PanelShift(built.at.y + originY + top, built.at.y + originY + bottom, h);
    built.px = px;

    const std::wstring pk = L"p" + std::to_wstring(panel.part > 0 ? panel.part : (int)index + 1);
    Bound whole{pk, D2D1::RectF(built.at.x + refX - before, built.at.y + originY + top, built.at.x + refX + after,
                                built.at.y + originY + bottom)};
    whole.holds = true;
    for (int c = 0; c < 3; ++c) {
        if (panel.align != skin::Align::Auto) {
            whole.holdX[c] = built.at.x + refX;  // the lines keep their alignment at every anchor
            continue;
        }
        // How far the ink reaches either side of the point the lines would be aligned by.
        float left = 0.0f, right = 0.0f;
        for (const Line &l : lines) {
            if (!l.layout) continue;
            const float r = c == 0 ? l.coreLeft : c == 1 ? (l.coreLeft + l.coreRight) / 2.0f : l.coreRight;
            left = std::max(left, r - l.inkLeft);
            right = std::max(right, l.inkRight - r);
        }
        const D2D1_RECT_F &b = whole.rect;
        whole.holdX[c] = c == 0 ? b.left + left : c == 2 ? b.right - right : (b.left + b.right) / 2.0f + (left - right) / 2.0f;
    }
    whole.holdY[0] = built.at.y + originY + top;
    whole.holdY[1] = built.at.y + originY + (top + lastBaseline) / 2.0f;
    whole.holdY[2] = built.at.y + originY + lastBaseline;
    built.bounds.push_back(whole);
    std::map<int, D2D1_RECT_F> pressable;
    for (size_t i = 0; i < lines.size(); ++i) {
        const Line &l = lines[i];
        if (!l.layout) continue;
        for (const Line::Run &r : l.runs) {
            const skin::Text &item = panel.lines[i].texts[r.text];
            const auto place = std::find_if(built.spectra.begin(), built.spectra.end(), [&](const Built::Spectrum &s) {
                return s.line == i && s.text == r.text;
            });
            D2D1_RECT_F box{};
            if (place != built.spectra.end()) {  // its room, rather than the line's height
                box = D2D1::RectF(built.at.x + place->box.left, built.at.y + place->box.top, built.at.x + place->box.right,
                                  built.at.y + place->box.bottom);
            } else {
                DWRITE_HIT_TEST_METRICS hit{};
                UINT32 count = 0;
                if (FAILED(l.layout->HitTestTextRange(r.range.startPosition, r.range.length, 0.0f, 0.0f, &hit, 1, &count)) ||
                    !count)
                    continue;
                const float x = built.at.x + origins[i].x + hit.left, y = built.at.y + origins[i].y + hit.top;
                box = D2D1::RectF(x, y, x + hit.width, y + hit.height);
            }
            built.bounds.push_back({pk + L".l" + std::to_wstring(i + 1) + L"." + item.name, box});
            if (item.button >= 0 && item.live.leaving < 0.0 && !item.slider) Press(&pressable, item.button, box);
        }
    }
    Pressable(built, pressable);
    Slide(built, panel, lines);
    Backdrop(built, panel, built.at.x + refX - before, built.at.y + originY + top, built.at.x + refX + after,
             built.at.y + originY + bottom, px);
    return true;
}

bool SkinView::BuildFree(Built &built, size_t index, UINT width, UINT height) {
    const skin::Panel &panel = drawn_.panels[index];
    const auto &words = words_[index];
    const int column = panel.anchor % 3, row = panel.anchor / 3;
    const float w = (float)width, h = (float)height;
    const float margin = PanelMargin(panel, w, h);
    float px = h * panel.size / 100.0f;
    std::vector<Line> lines(panel.lines.size());
    // Each line's box -- its words' layout box, or the ink of shapes and images alone -- with the
    // point its origin names put at its x and y, in pixels from the panel's top left.
    std::vector<D2D1_RECT_F> boxes(lines.size());
    std::vector<bool> placed(lines.size(), false);
    float left = FLT_MAX, upper = FLT_MAX, right = -FLT_MAX, lower = -FLT_MAX, spill = 0.0f;
    float reachLeft = 0.0f, reachTop = 0.0f, reachRight = 0.0f, reachBottom = 0.0f;
    PanelFitting fitting;
    // Laid out, then, on a display narrower than the one it is taken to be made for, moved in from its
    // side and laid out again smaller about the point its anchor holds while it reaches past the
    // sides further than it would there (PanelFit); one as wide as the display is centred on it
    // instead (PanelShift).
    for (int fit = 0;; ++fit) {
        std::fill(placed.begin(), placed.end(), false);
        left = FLT_MAX, upper = FLT_MAX, right = -FLT_MAX, lower = -FLT_MAX, spill = 0.0f;
        for (size_t i = 0; i < lines.size(); ++i) {
            Line &l = lines[i];
            if (!Lay(l, panel, panel.lines[i], words[i], px) || !l.layout) continue;
            const skin::Line &source = panel.lines[i];
            // An element written straight in the panel carries its own place.
            const skin::Live &where = source.wraps && !source.texts.empty() ? source.texts.front().live : source.live;
            const D2D1_RECT_F own = l.words ? D2D1::RectF(0, 0, l.boxWidth, l.boxHeight)
                                            : D2D1::RectF(l.inkLeft, l.inkTop, l.inkRight, l.inkBottom);
            const D2D1_POINT_2F o = OriginOf(own, where.origin);
            const float dx = where.x * px - o.x, dy = where.y * px - o.y;
            boxes[i] = D2D1::RectF(own.left + dx, own.top + dy, own.right + dx, own.bottom + dy);
            placed[i] = true;
            left = std::min(left, boxes[i].left), upper = std::min(upper, boxes[i].top);
            right = std::max(right, boxes[i].right), lower = std::max(lower, boxes[i].bottom);
            // Its ink may reach past its box; a line turned as a whole turns about its box.
            const D2D1_RECT_F ink = D2D1::RectF(l.inkLeft + dx, l.inkTop + dy, l.inkRight + dx, l.inkBottom + dy);
            spill = std::max({spill, boxes[i].left - ink.left, ink.right - boxes[i].right, boxes[i].top - ink.top,
                              ink.bottom - boxes[i].bottom});
            spill = std::max(spill, l.spill + SpillOf(TurnOf(source.live, boxes[i], px), boxes[i]));
        }
        if (left > right) return true;  // nothing to draw
        if (panel.width > 0.0f && panel.height > 0.0f) {  // its own box
            left = 0.0f, upper = 0.0f, right = panel.width * px, lower = panel.height * px;
        }
        // What lies outside its box is still drawn: the bitmap reaches as far as the farthest line.
        reachLeft = left, reachTop = upper, reachRight = right, reachBottom = lower;
        for (size_t i = 0; i < lines.size(); ++i)
            if (placed[i]) {
                reachLeft = std::min(reachLeft, boxes[i].left), reachTop = std::min(reachTop, boxes[i].top);
                reachRight = std::max(reachRight, boxes[i].right), reachBottom = std::max(reachBottom, boxes[i].bottom);
            }
        const float held = column == 0 ? left : column == 1 ? (left + right) / 2.0f : right;
        fitting = right - left < w ? PanelFit(column, panel.offsetX, panel.margin, held - reachLeft, reachRight - held, w, h, panel.pin) : PanelFitting{};
        if (fitting.scale >= 1.0f || fit == 3) break;
        px *= fitting.scale;
    }
    float reach = 0.05f;
    for (const skin::Shadow &s : panel.shadows)
        reach = std::max(reach, s.blur * 3.0f + std::max(std::fabs(s.x), std::fabs(s.y)));
    const float pad = std::ceil(px * reach) + 2.0f + std::ceil(spill);
    const D2D1_SIZE_U size = D2D1::SizeU((UINT32)std::ceil(reachRight - reachLeft + 2 * pad),
                                         (UINT32)std::ceil(reachBottom - reachTop + 2 * pad));
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(dc_->CreateBitmap(size, nullptr, 0, &props, &built.text)) ||
        FAILED(dc_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &brush)))
        return false;
    // The panel's top left in the bitmap.
    const float ox = std::round(pad - reachLeft), oy = std::round(pad - reachTop);
    dc_->SetTarget(built.text.Get());
    dc_->BeginDraw();
    dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
    std::vector<D2D1_POINT_2F> origins(lines.size());
    for (size_t i = 0; i < lines.size(); ++i) {
        if (!placed[i]) continue;
        const Line &l = lines[i];
        // The layout's own top left: the box's, less where the box lies in the layout.
        const float bx = l.words ? 0.0f : l.inkLeft, by = l.words ? 0.0f : l.inkTop;
        origins[i] = D2D1::Point2F(std::round(ox + boxes[i].left - bx), std::round(oy + boxes[i].top - by));
        DrawLine(l, panel.lines[i], origins[i], px, brush.Get());
    }
    const HRESULT hr = dc_->EndDraw();
    dc_->SetTarget(nullptr);
    if (FAILED(hr)) return false;
    Rooms(built, index, lines, size, px);

    // Placed by its box as a flow panel is by its ink.
    const D2D1_POINT_2F point = PanelPoint(panel, w, h);
    const float anchorX = point.x + fitting.shift, anchorY = point.y;
    const float boxX = column == 0 ? left : column == 1 ? (left + right) / 2.0f : right;
    const float boxY = row == 0 ? upper : row == 1 ? (upper + lower) / 2.0f : lower;
    built.at = D2D1::Point2F(std::floor(anchorX - (ox + boxX)), std::floor(anchorY - (oy + boxY)));
    built.at.x += PanelShift(built.at.x + ox + left, built.at.x + ox + right, w);
    built.at.y += PanelShift(built.at.y + oy + upper, built.at.y + oy + lower, h);
    built.px = px;

    const std::wstring pk = L"p" + std::to_wstring(panel.part > 0 ? panel.part : (int)index + 1);
    Bound whole{pk, D2D1::RectF(built.at.x + ox + left, built.at.y + oy + upper, built.at.x + ox + right, built.at.y + oy + lower)};
    whole.holds = true;
    for (int c = 0; c < 3; ++c) {
        whole.holdX[c] = c == 0 ? whole.rect.left : c == 1 ? (whole.rect.left + whole.rect.right) / 2.0f : whole.rect.right;
        whole.holdY[c] = c == 0 ? whole.rect.top : c == 1 ? (whole.rect.top + whole.rect.bottom) / 2.0f : whole.rect.bottom;
    }
    built.bounds.push_back(whole);
    std::map<int, D2D1_RECT_F> pressable;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (!placed[i]) continue;
        const skin::Line &source = panel.lines[i];
        const std::wstring name = source.wraps && !source.texts.empty() ? source.texts.front().name : L"";
        const D2D1_RECT_F box = D2D1::RectF(built.at.x + ox + boxes[i].left, built.at.y + oy + boxes[i].top,
                                            built.at.x + ox + boxes[i].right, built.at.y + oy + boxes[i].bottom);
        built.bounds.push_back({pk + L".l" + std::to_wstring(i + 1) + (name.empty() ? L"" : L"." + name), box});
        // A button written straight in the panel is the line; one written in a line of the panel
        // is taken as the whole line, whose own parts are not measured apart here.
        int button = source.live.leaving < 0.0 ? source.button : -1;
        if (button < 0 && source.live.leaving < 0.0 && !source.texts.empty() && source.texts.front().button >= 0 &&
            !source.texts.front().slider &&
            std::all_of(source.texts.begin(), source.texts.end(), [&](const skin::Text &t) { return t.button == source.texts.front().button; }))
            button = source.texts.front().button;
        if (button >= 0) Press(&pressable, button, box);
    }
    Pressable(built, pressable);
    Slide(built, panel, lines);
    Backdrop(built, panel, built.at.x + ox + left, built.at.y + oy + upper, built.at.x + ox + right, built.at.y + oy + lower, px);
    return true;
}

void SkinView::Press(std::map<int, D2D1_RECT_F> *pressable, int button, const D2D1_RECT_F &box) {
    const auto it = pressable->find(button);
    if (it == pressable->end()) {
        pressable->emplace(button, box);
        return;
    }
    D2D1_RECT_F &r = it->second;
    r = D2D1::RectF(std::min(r.left, box.left), std::min(r.top, box.top), std::max(r.right, box.right), std::max(r.bottom, box.bottom));
}

void SkinView::Pressable(Built &built, const std::map<int, D2D1_RECT_F> &pressable) const {
    for (const auto &[button, rect] : pressable)
        if (button >= 0 && (size_t)button < drawn_.buttons.size()) built.regions.push_back({drawn_.buttons[button], rect});
}

void SkinView::Slide(Built &built, const skin::Panel &panel, const std::vector<Line> &lines) const {
    for (size_t i = 0; i < lines.size() && i < panel.lines.size(); ++i)
        for (const Line::Slid &s : lines[i].tracks) {
            if (!s.at || !s.at->drawn || s.text >= panel.lines[i].texts.size()) continue;
            const skin::Text &t = panel.lines[i].texts[s.text];
            if (t.button < 0 || (size_t)t.button >= drawn_.buttons.size() || t.live.leaving >= 0.0) continue;
            // The bitmap's top left is at built.at in the target.
            Region r;
            r.button = drawn_.buttons[t.button];
            r.rect = D2D1::RectF(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
            for (const D2D1_POINT_2F &c : s.at->corners) {
                r.rect.left = std::min(r.rect.left, built.at.x + c.x), r.rect.top = std::min(r.rect.top, built.at.y + c.y);
                r.rect.right = std::max(r.rect.right, built.at.x + c.x), r.rect.bottom = std::max(r.rect.bottom, built.at.y + c.y);
            }
            r.from = D2D1::Point2F(built.at.x + s.at->from.x, built.at.y + s.at->from.y);
            r.to = D2D1::Point2F(built.at.x + s.at->to.x, built.at.y + s.at->to.y);
            built.regions.push_back(std::move(r));
        }
}

bool SkinView::Brushes(Built::Spectrum &place, const skin::Text &text) {
    const skin::Spectrum &a = text.audio;
    const D2D1_RECT_F &box = place.box;
    const float middle = (box.top + box.bottom) / 2.0f;
    // Bars, cells and dots, each of which can take the one colour its height reads off the gradient.
    const bool pieces = a.mode == skin::Mode::Bars || a.mode == skin::Mode::Blocks || a.mode == skin::Mode::Dots;
    // A ring's line or area has no bars to lay a gradient along: its colours lie round the ring's
    // centre, from where the bands start to where they reach (RadialBrush). An area under its own
    // gradient is drawn in slices that each have theirs (DrawSpectrum).
    const bool slices = a.gradient == skin::Gradient::Own && a.mode == skin::Mode::Area;
    place.radial = a.ring && !pieces && !slices && a.gradient != skin::Gradient::Horizontal && a.stops.size() > 1;
    // Along the gradient: left to right, or from where the bands start toward where they reach --
    // up from the bottom, down from the top, or out from the middle. Beyond its ends the gradient
    // comes back mirrored: both ways from the middle then look alike, and colours that flow along
    // it never jump. A line or an area in a row has no bars to colour by their height, so is
    // coloured as vertical. Where each thing drawn has the whole gradient, its ends are moved to that
    // thing's own as it is drawn.
    if (a.gradient == skin::Gradient::Horizontal) {
        place.start = D2D1::Point2F(box.left, middle);
        place.end = D2D1::Point2F(box.right, middle);
    } else if (a.ring) {
        // A ring's bars are drawn each in a frame of its own, standing up from the centre (DrawSpectrum):
        // along them, from where they start to where they reach.
        float inner = 0.0f, outer = 0.0f;
        RingOf(box, a, &inner, &outer);
        const float from = a.direction == skin::Direction::Down ? outer : a.direction == skin::Direction::Both ? (inner + outer) / 2.0f : inner;
        place.start = D2D1::Point2F(0.0f, -from);
        place.end = D2D1::Point2F(0.0f, a.direction == skin::Direction::Down ? -inner : -outer);
    } else if (a.direction == skin::Direction::Down) {
        place.start = D2D1::Point2F(box.left, box.top);
        place.end = D2D1::Point2F(box.left, box.bottom);
    } else if (a.direction == skin::Direction::Both) {
        place.start = D2D1::Point2F(box.left, middle);
        place.end = D2D1::Point2F(box.left, box.top);
    } else {
        place.start = D2D1::Point2F(box.left, box.bottom);
        place.end = D2D1::Point2F(box.left, box.top);
    }
    // Pieces coloured by their height take one plain colour each, set as they are drawn.
    place.linear = a.stops.size() > 1 && !place.radial && !(a.gradient == skin::Gradient::Level && pieces);
    // Dots that each have the whole gradient have it over their own size, and all else along its ends here.
    std::vector<D2D1_GRADIENT_STOP> stops;
    const float run = a.gradient == skin::Gradient::Own && a.mode == skin::Mode::Dots
                          ? DotSize(box, a)
                          : std::hypot(place.end.x - place.start.x, place.end.y - place.start.y);
    for (const skin::Stop &s : Smooth(a.stops, run)) stops.push_back({s.at, ColorOf(s.color, 1.0f)});
    auto make = [&](ComPtr<ID2D1Brush> *out) {
        if (place.radial) return (*out = RadialBrush(dc_.Get(), box, a, 0.0f)) != nullptr;
        if (!place.linear) {
            ComPtr<ID2D1SolidColorBrush> solid;
            if (FAILED(dc_->CreateSolidColorBrush(stops.front().color, &solid))) return false;
            *out = solid;
            return true;
        }
        ComPtr<ID2D1GradientStopCollection> collection;
        ComPtr<ID2D1LinearGradientBrush> linear;
        if (FAILED(dc_->CreateGradientStopCollection(stops.data(), (UINT32)stops.size(), D2D1_GAMMA_2_2,
                                                     D2D1_EXTEND_MODE_MIRROR, &collection)) ||
            FAILED(dc_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(place.start, place.end),
                                                  collection.Get(), &linear)))
            return false;
        *out = linear;
        return true;
    };
    return !stops.empty() && make(&place.fill) && make(&place.peak);
}

// `line` drawn `width` wide with the gradient across it, from its foot's side to the other, at `alpha`.
// `side` is all of one side of the line, the one its foot is on when `footSide`, reaching far past it
// everywhere but at the line itself. Blurred, it thins evenly from one edge of the line to the other,
// so that how much of it is left says how far across a pixel is, however the line bends; a table turns
// that into the gradient's colours, and the line as it is drawn plainly cuts them out.
bool SkinView::DrawAcross(ID2D1Geometry *line, ID2D1Geometry *side, bool footSide, float width, const std::vector<skin::Stop> &stops,
                          float phase, float alpha) {
    D2D1_MATRIX_3X2_F world;
    dc_->GetTransform(&world);
    // In the target's own pixels, so that the blur is as fine as they are.
    const float scale = std::sqrt(std::abs(world._11 * world._22 - world._12 * world._21));
    const float across = width * scale, deviation = std::max(0.4f, across / 4.0f);
    ComPtr<ID2D1Image> target;
    ComPtr<ID2D1SolidColorBrush> white;
    ComPtr<ID2D1CommandList> cut, filled;
    dc_->GetTarget(&target);
    if (!target || scale <= 0.0f || FAILED(dc_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &white)) ||
        FAILED(dc_->CreateCommandList(&cut)) || FAILED(dc_->CreateCommandList(&filled)))
        return false;
    dc_->SetTarget(cut.Get());
    dc_->DrawGeometry(line, white.Get(), width, round_.Get());
    dc_->SetTarget(filled.Get());
    dc_->FillGeometry(side, white.Get());
    dc_->SetTarget(target.Get());
    D2D1_RECT_F bounds{};
    if (FAILED(cut->Close()) || FAILED(filled->Close()) || FAILED(line->GetWidenedBounds(width, round_.Get(), world, &bounds))) return false;
    ComPtr<ID2D1Effect> blur, share, table, crop, inside;
    if (FAILED(dc_->CreateEffect(CLSID_D2D1GaussianBlur, &blur)) || FAILED(dc_->CreateEffect(CLSID_D2D1ColorMatrix, &share)) ||
        FAILED(dc_->CreateEffect(CLSID_D2D1TableTransfer, &table)) || FAILED(dc_->CreateEffect(CLSID_D2D1Crop, &crop)) ||
        FAILED(dc_->CreateEffect(CLSID_D2D1Composite, &inside)))
        return false;
    // In half floats: across a wide line eight bits would show as steps.
    for (ID2D1Effect *e : {blur.Get(), share.Get(), table.Get()}) e->SetValue(D2D1_PROPERTY_PRECISION, D2D1_BUFFER_PRECISION_16BPC_FLOAT);
    blur->SetInput(0, filled.Get());
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, deviation);
    // What is left of it as every channel, each then looked up in a table of its own.
    share->SetInputEffect(0, blur.Get());
    share->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, D2D1::Matrix5x4F(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0));
    const std::vector<float> &from = FromEdge();
    const std::vector<skin::Stop> colors = Smooth(stops, across);
    std::vector<float> channels[4];
    for (std::vector<float> &c : channels) c.resize(from.size());
    for (size_t i = 0; i < from.size(); ++i) {
        const float toFoot = from[i] * deviation * (footSide ? 1.0f : -1.0f);
        const D2D1_COLOR_F c = ColorAt(colors, Mirrored(std::clamp(0.5f - toFoot / across, 0.0f, 1.0f) + 2.0f * phase));
        channels[0][i] = c.r, channels[1][i] = c.g, channels[2][i] = c.b, channels[3][i] = c.a * alpha;
    }
    table->SetInputEffect(0, share.Get());
    const D2D1_TABLETRANSFER_PROP tables[] = {D2D1_TABLETRANSFER_PROP_RED_TABLE, D2D1_TABLETRANSFER_PROP_GREEN_TABLE,
                                              D2D1_TABLETRANSFER_PROP_BLUE_TABLE, D2D1_TABLETRANSFER_PROP_ALPHA_TABLE};
    for (size_t i = 0; i < 4; ++i)
        table->SetValue(tables[i], (const BYTE *)channels[i].data(), (UINT32)(channels[i].size() * sizeof(float)));
    // Nothing at all has a colour of the gradient too, so it goes on for ever: no further than the line.
    crop->SetInputEffect(0, table.Get());
    crop->SetValue(D2D1_CROP_PROP_RECT, D2D1::Vector4F(std::floor(bounds.left) - 2.0f, std::floor(bounds.top) - 2.0f,
                                                       std::ceil(bounds.right) + 2.0f, std::ceil(bounds.bottom) + 2.0f));
    inside->SetInput(0, cut.Get());
    inside->SetInputEffect(1, crop.Get());
    inside->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_IN);
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    dc_->DrawImage(inside.Get());
    dc_->SetTransform(world);
    return true;
}

// The opacity a spectrum is drawn at: while nothing is heard it fades to its idle opacity.
static float OpacityOf(const skin::Text &text, const spectrum::Bands &bands) {
    const float idle = std::clamp(text.audio.idleOpacity, 0.0f, 1.0f);
    return std::clamp(text.opacity, 0.0f, 1.0f) * (idle + (1.0f - idle) * bands.presence());
}

void SkinView::DrawSpectrum(const Built::Spectrum &place, const skin::Text &text, float px) {
    const skin::Spectrum &a = text.audio;
    const spectrum::Bands &bands = spectra_[place.audio].bands;
    const float alpha = OpacityOf(text, bands);
    if (alpha <= 0.0f) return;
    const int n = std::clamp(a.bands, 1, 256);
    const std::vector<float> &levels = bands.levels(), &peaks = bands.peaks();
    // The band shown at position j: in order from the left (from the top of a ring, clockwise),
    // reversed with the bass at the right, and with the bass in the middle each band twice,
    // mirrored about it.
    auto bandAt = [&](int j) {
        if (a.bass == skin::Bass::Right) return (size_t)(n - 1 - j);
        if (a.bass == skin::Bass::Middle) return (size_t)(std::abs(2 * j - (n - 1)) / 2);
        return (size_t)j;
    };
    // How far a band reaches, as a share of its whole reach: its rest, and above it its level.
    const float rest = std::clamp(a.floor, 0.0f, 1.0f);
    auto reach = [&](const std::vector<float> &of, size_t k) {
        return rest + (1.0f - rest) * std::clamp(k < of.size() ? of[k] : 0.0f, 0.0f, 1.0f);
    };
    const D2D1_RECT_F &box = place.box;
    const float middle = (box.top + box.bottom) / 2.0f;
    ID2D1Brush *fill = place.fill.Get(), *peak = place.peak.Get();
    fill->SetOpacity(alpha);
    // Flowing colours: the gradient slides along itself, to its end and (mirrored) back, once in
    // `flow` seconds, on the view's clock, so they stop with it when the component holds still.
    const float phase = a.flow > 0.0f ? (float)std::fmod(Now(), (double)a.flow) / a.flow : 0.0f;
    if (place.linear)
        for (ID2D1Brush *brush : {fill, peak}) {
            ComPtr<ID2D1LinearGradientBrush> linear;
            if (!brush || FAILED(brush->QueryInterface(IID_PPV_ARGS(&linear)))) continue;
            const float dx = (place.end.x - place.start.x) * 2.0f * phase, dy = (place.end.y - place.start.y) * 2.0f * phase;
            linear->SetStartPoint(D2D1::Point2F(place.start.x + dx, place.start.y + dy));
            linear->SetEndPoint(D2D1::Point2F(place.end.x + dx, place.end.y + dy));
        }
    // Where each thing drawn has the whole gradient: its ends, moved by the flow, put from `from` to `to`.
    const bool own = a.gradient == skin::Gradient::Own && a.stops.size() > 1;
    auto over = [&](ID2D1Brush *brush, D2D1_POINT_2F from, D2D1_POINT_2F to) {
        ComPtr<ID2D1LinearGradientBrush> linear;
        if (!own || !brush || FAILED(brush->QueryInterface(IID_PPV_ARGS(&linear)))) return;
        if (std::hypot(to.x - from.x, to.y - from.y) < 1.0f) to.y = from.y - (to.y > from.y ? -1.0f : 1.0f);
        const float dx = (to.x - from.x) * 2.0f * phase, dy = (to.y - from.y) * 2.0f * phase;
        linear->SetStartPoint(D2D1::Point2F(from.x + dx, from.y + dy));
        linear->SetEndPoint(D2D1::Point2F(to.x + dx, to.y + dy));
    };
    // The gradient over a slice of an area, about `x`: from its foot at `foot` to its top at `top`, which
    // slopes by `slope` there. Its colours lie sloping as they do halfway up, so that they meet those of
    // the slices beside it without steps.
    auto leaning = [&](float x, float foot, float top, float slope) {
        const float m = slope * 0.5f, up = (std::abs(top - foot) < 1.0f ? (top < foot ? -1.0f : 1.0f) : top - foot) / (1.0f + m * m);
        over(fill, D2D1::Point2F(x, foot), D2D1::Point2F(x - m * up, foot + up));
    };
    // An area filled in slices, each of rectangles that `slice` fills with the gradient over it, cut to the
    // area. The slices' edges are not softened and one replaces what it covers of another, so that no
    // seam shows between them.
    auto sliced = [&](ID2D1Geometry *shape, size_t count, const std::function<void(size_t)> &slice) {
        D2D1_MATRIX_3X2_F before;
        dc_->GetTransform(&before);
        dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), shape), nullptr);
        dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        dc_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        for (size_t i = 0; i < count; ++i) slice(i);
        dc_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        dc_->SetTransform(before);
        dc_->PopLayer();
    };
    // Pieces coloured by their height: the colour the gradient has that far along (moved by the flow).
    const bool byHeight = a.gradient == skin::Gradient::Level && a.stops.size() > 1;
    auto paint = [&](ID2D1Brush *brush, float share) {
        ComPtr<ID2D1SolidColorBrush> solid;
        if (byHeight && SUCCEEDED(brush->QueryInterface(IID_PPV_ARGS(&solid))))
            solid->SetColor(ColorAt(a.stops, Mirrored(share + 2.0f * phase)));
        return brush;
    };

    // Where the bands lie. Each has a lane, from its foot to as far as it can reach: in a row the
    // box's height, up from its bottom, down from its top, or both ways from its middle (half as far
    // each way); in a ring the distance between its circles, out from the inner one, in from the
    // outer one, or both ways from the circle between them. A row's lanes stand side by side; a
    // ring's are each drawn standing up from its centre in a frame of their own, turned to their
    // place, the first at the top and on clockwise, the whole ring turned on by its spin.
    float inner = 0.0f, outer = 0.0f;
    if (a.ring) RingOf(box, a, &inner, &outer);
    const bool both = a.direction == skin::Direction::Both, down = a.direction == skin::Direction::Down;
    const float room = a.ring ? outer - inner : box.bottom - box.top;
    const float length = both ? room / 2.0f : room;  // of a lane, each way
    // Along a lane, y grows from its foot by `sign` (and, both ways, by its opposite too).
    const float foot = a.ring ? (down ? -outer : both ? -(inner + outer) / 2.0f : -inner) : (down ? box.top : both ? middle : box.bottom);
    const float sign = down ? 1.0f : -1.0f;
    // Each band's part of the row, or of the ring's inner circle, so that none meet there; and how
    // wide a lane is, leaving its gap.
    const float slot = a.ring ? 2.0f * std::max(inner, 1.0f) * std::sin(3.14159265f / (float)n) : (box.right - box.left) / (float)n;
    const float wide = std::max(1.0f, slot * (1.0f - std::clamp(a.gap, 0.0f, 0.95f)));
    const D2D1_POINT_2F centre = D2D1::Point2F((box.left + box.right) / 2.0f, (box.top + box.bottom) / 2.0f);
    const float turn = 360.0f / (float)n;  // degrees
    const float spin = a.ring && a.spin != 0.0f ? 360.0f * (float)(std::fmod(Now(), (double)std::abs(a.spin)) / a.spin) : 0.0f;

    if (a.mode == skin::Mode::Line || a.mode == skin::Mode::Area) {
        if (!factory_) return;
        if (a.ring) {
            // A closed line round the ring, or the area between it and the circle the bands start
            // from; both ways, a second line as far in, and the area between the two. How far out it
            // lies is read at many angles, so that it is a circle bent out and in, smooth however few
            // the bands or crests.
            //
            // With waves it is one even wave round the ring, that many crests, all of them alike, out
            // and in about a circle a quarter of the reach out: the wave grows and settles together with
            // how loud the whole sound is, from gentle at rest to the whole of that quarter either way,
            // and travels round the ring once in `drift` seconds, on the view's clock, clockwise
            // (anticlockwise below 0). How loud is the bands' level turned back from decibels to
            // amplitude and averaged, so that the loudest bands lead it, a beat swells the whole wave
            // and ordinary loudness keeps it gentle. Without waves the line lies as far out as the
            // bands themselves reach, smoothed across a few neighbours so that no band makes a tooth of
            // its own.
            const int waves = std::clamp(a.waves, 0, 32);
            const int count = std::max({240, 3 * n, 24 * waves});
            std::vector<float> outline;
            if (waves) {
                float loud = 0.0f;
                for (const float l : levels) {
                    const float level = std::clamp(l, 0.0f, 1.0f);
                    if (level > 0.0f) loud += std::pow(10.0f, (level - 1.0f) * spectrum::kLevelDecibels / 20.0f);
                }
                if (!levels.empty()) loud /= (float)levels.size();
                const float swing = (rest + (1.0f - rest) * loud) * 0.25f;
                const float moved = a.drift != 0.0f ? (float)(std::fmod(Now(), (double)std::abs(a.drift)) / a.drift) : 0.0f;
                outline.resize((size_t)count);
                for (int i = 0; i < count; ++i) {
                    const float along = (float)i / (float)count - moved;
                    outline[(size_t)i] = 0.25f + swing * std::cos(2.0f * 3.14159265f * (float)waves * along);
                }
            } else {
                std::vector<float> shares((size_t)n);
                for (int j = 0; j < n; ++j) shares[(size_t)j] = reach(levels, bandAt(j));
                outline = Swells(shares, (float)n / 36.0f, count);
            }
            const float slant = spin * 3.14159265f / 180.0f, between = (inner + outer) / 2.0f;
            std::vector<D2D1_POINT_2F> tips((size_t)count), feet((size_t)count);
            for (int i = 0; i < count; ++i) {
                const float angle = slant + 2.0f * 3.14159265f * (float)i / (float)count;
                const float h = outline[(size_t)i] * length;
                const float sx = std::sin(angle), cy = std::cos(angle);
                const float out = down ? outer - h : both ? between + h : inner + h, in = between - h;
                tips[(size_t)i] = D2D1::Point2F(centre.x + out * sx, centre.y - out * cy);
                feet[(size_t)i] = D2D1::Point2F(centre.x + in * sx, centre.y - in * cy);
            }
            const bool area = a.mode == skin::Mode::Area;
            ComPtr<ID2D1PathGeometry> path;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(factory_->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return;
            // The two edges of the area fill only what lies between them.
            sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
            const D2D1_FIGURE_BEGIN begin = area ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW;
            Closed(sink.Get(), tips, begin);
            if (both) Closed(sink.Get(), feet, begin);
            else if (area) Circle(sink.Get(), centre, down ? outer : inner);
            if (FAILED(sink->Close())) return;
            ComPtr<ID2D1Brush> flowing;
            ID2D1Brush *brush = fill;
            if (place.radial && phase > 0.0f && (flowing = RadialBrush(dc_.Get(), box, a, phase))) {
                flowing->SetOpacity(alpha);
                brush = flowing.Get();
            }
            const float width = std::max(1.0f, a.stroke * px);
            if (area && own) {
                D2D1_MATRIX_3X2_F before;
                dc_->GetTransform(&before);
                // A slice for every two pixels round the outer circle or so, each in a frame of its own as a
                // band's lane is, and both ways one out from the circle between the two and one in from it.
                const size_t slices = (size_t)std::clamp((int)std::ceil(outer * 3.14159265f), 240, 720);
                const float half = outer * std::tan(3.14159265f / (float)slices) + 1.0f, start = down ? outer : both ? between : inner;
                auto high = [&](float at) {
                    const float x = (at - std::floor(at)) * (float)count;
                    const size_t i = (size_t)x % (size_t)count;
                    const float f = x - std::floor(x);
                    return (outline[i] * (1.0f - f) + outline[(i + 1) % (size_t)count] * f) * length;
                };
                sliced(path.Get(), slices, [&](size_t i) {
                    const float at = (float)i / (float)slices, step = 0.5f / (float)slices, h = high(at);
                    const float steep = (high(at + step) - high(at - step)) / (2.0f * 3.14159265f * 2.0f * step);  // a radian
                    dc_->SetTransform(D2D1::Matrix3x2F::Rotation(spin + 360.0f * at) * D2D1::Matrix3x2F::Translation(centre.x, centre.y) * before);
                    for (const float s : {down ? -1.0f : 1.0f, -1.0f}) {
                        const float top = start + s * h;
                        leaning(0.0f, -start, -top, -s * steep / std::max(1.0f, top));
                        dc_->FillRectangle(D2D1::RectF(-half, s > 0.0f ? -outer - 1.0f : -start, half, s > 0.0f ? 1.0f - start : std::min(0.0f, 1.0f - inner)), fill);
                        if (!both) break;
                    }
                });
            } else if (area) {
                dc_->FillGeometry(path.Get(), brush);
            } else if (own) {
                // Each line by itself: from the circle its bands start from outward, or from it inward.
                for (const std::vector<D2D1_POINT_2F> *edge : {&tips, &feet}) {
                    if (edge == &feet && !both) break;
                    ComPtr<ID2D1PathGeometry> one;
                    ComPtr<ID2D1GeometrySink> to;
                    if (FAILED(factory_->CreatePathGeometry(&one)) || FAILED(one->Open(&to))) return;
                    Closed(to.Get(), *edge, D2D1_FIGURE_BEGIN_FILLED);
                    if (FAILED(to->Close())) return;
                    if (!DrawAcross(one.Get(), one.Get(), edge == &tips && !down, width, a.stops, phase, alpha))
                        dc_->DrawGeometry(one.Get(), brush, width, round_.Get());
                }
            } else {
                dc_->DrawGeometry(path.Get(), brush, width, round_.Get());
            }
            return;
        }
        // A line through the bands' tops (and, both ways, their bottoms), flat to the room's ends.
        const float slotWidth = (box.right - box.left) / (float)n;
        auto span = [&](float share, float *top, float *bottom) {
            const float h = share * room;
            if (down) *top = box.top, *bottom = box.top + h;
            else if (both) *top = middle - h / 2.0f, *bottom = middle + h / 2.0f;
            else *top = box.bottom - h, *bottom = box.bottom;
        };
        std::vector<D2D1_POINT_2F> upper((size_t)n + 2), lower((size_t)n + 2);
        for (int j = 0; j < n; ++j) {
            float top = 0.0f, bottom = 0.0f;
            span(reach(levels, bandAt(j)), &top, &bottom);
            const float x = box.left + ((float)j + 0.5f) * slotWidth;
            upper[(size_t)j + 1] = D2D1::Point2F(x, down ? bottom : top);
            lower[(size_t)j + 1] = D2D1::Point2F(x, bottom);
        }
        for (std::vector<D2D1_POINT_2F> *edge : {&upper, &lower}) {
            (*edge)[0] = D2D1::Point2F(box.left, (*edge)[1].y);
            edge->back() = D2D1::Point2F(box.right, (*edge)[(size_t)n].y);
        }
        const bool area = a.mode == skin::Mode::Area;
        ComPtr<ID2D1PathGeometry> path;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(factory_->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return;
        if (area) {
            // The area between the line and where the bands start, or between the two lines.
            const float base = down ? box.top : box.bottom;
            if (both) {
                sink->BeginFigure(upper.front(), D2D1_FIGURE_BEGIN_FILLED);
                Through(sink.Get(), upper, false, box.top, box.bottom);
                sink->AddLine(lower.back());
                Through(sink.Get(), lower, true, box.top, box.bottom);
            } else {
                sink->BeginFigure(D2D1::Point2F(box.left, base), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(upper.front());
                Through(sink.Get(), upper, false, box.top, box.bottom);
                sink->AddLine(D2D1::Point2F(box.right, base));
            }
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        } else {
            for (const std::vector<D2D1_POINT_2F> *edge : {&upper, &lower}) {
                if (edge == &lower && !both) break;
                sink->BeginFigure(edge->front(), D2D1_FIGURE_BEGIN_HOLLOW);
                Through(sink.Get(), *edge, false, box.top, box.bottom);
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
            }
        }
        if (FAILED(sink->Close())) return;
        if (area && own) {
            // A slice for every two pixels or so; both ways, one up from the middle and one down from it.
            const std::vector<D2D1_POINT_2F> edge = Along(upper, box.top, box.bottom, std::clamp((int)std::ceil(slotWidth / 2.0f), 2, 16));
            const float base = down ? box.top : both ? middle : box.bottom;
            sliced(path.Get(), edge.size() - 1, [&](size_t i) {
                const D2D1_POINT_2F a0 = edge[i], a1 = edge[i + 1];
                const float x = (a0.x + a1.x) / 2.0f, y = (a0.y + a1.y) / 2.0f, slope = (a1.y - a0.y) / std::max(0.01f, a1.x - a0.x);
                leaning(x, base, y, slope);
                dc_->FillRectangle(D2D1::RectF(a0.x, box.top - 1.0f, a1.x + 1.0f, both ? middle : box.bottom + 1.0f), fill);
                if (!both) return;
                leaning(x, base, 2.0f * middle - y, -slope);
                dc_->FillRectangle(D2D1::RectF(a0.x, middle, a1.x + 1.0f, box.bottom + 1.0f), fill);
            });
        } else if (area) {
            dc_->FillGeometry(path.Get(), fill);
        } else if (const float width = std::max(1.0f, a.stroke * px); own) {
            // Each line by itself, with all that is below it: the side its bands start from, or the other.
            const float beyond = 2.0f * width + 2.0f;
            for (const std::vector<D2D1_POINT_2F> *edge : {&upper, &lower}) {
                if (edge == &lower && !both) break;
                ComPtr<ID2D1PathGeometry> one, below;
                ComPtr<ID2D1GeometrySink> to, under;
                if (FAILED(factory_->CreatePathGeometry(&one)) || FAILED(one->Open(&to)) || FAILED(factory_->CreatePathGeometry(&below)) ||
                    FAILED(below->Open(&under)))
                    return;
                to->BeginFigure(edge->front(), D2D1_FIGURE_BEGIN_HOLLOW);
                Through(to.Get(), *edge, false, box.top, box.bottom);
                to->EndFigure(D2D1_FIGURE_END_OPEN);
                under->BeginFigure(D2D1::Point2F(box.left - beyond, box.bottom + beyond), D2D1_FIGURE_BEGIN_FILLED);
                under->AddLine(D2D1::Point2F(box.left - beyond, edge->front().y));
                under->AddLine(edge->front());
                Through(under.Get(), *edge, false, box.top, box.bottom);
                under->AddLine(D2D1::Point2F(box.right + beyond, edge->back().y));
                under->AddLine(D2D1::Point2F(box.right + beyond, box.bottom + beyond));
                under->EndFigure(D2D1_FIGURE_END_CLOSED);
                if (FAILED(to->Close()) || FAILED(under->Close())) return;
                if (!DrawAcross(one.Get(), below.Get(), edge == &upper && !down, width, a.stops, phase, alpha))
                    dc_->DrawGeometry(one.Get(), fill, width, round_.Get());
            }
        } else {
            dc_->DrawGeometry(path.Get(), fill, width, round_.Get());
        }
        return;
    }

    // Bars, cells and dots: pieces of each lane.
    D2D1_MATRIX_3X2_F before;
    dc_->GetTransform(&before);
    // A gradient across a ring's box is turned back in each lane's frame, so that it lies across the
    // box as it does under a row.
    const bool across = a.ring && place.linear && a.gradient == skin::Gradient::Horizontal;
    // Lane j's left edge: a row's x, or as far left of 0 as it is wide in a ring's frame, turned to
    // its place (and the brush's gradient across the box turned back with it).
    auto lane = [&](int j, ID2D1Brush *brush) {
        if (!a.ring) return box.left + (float)j * slot + (slot - wide) / 2.0f;
        const D2D1::Matrix3x2F m = D2D1::Matrix3x2F::Rotation(turn * (float)j + spin) * D2D1::Matrix3x2F::Translation(centre.x, centre.y);
        dc_->SetTransform(m * before);
        D2D1::Matrix3x2F back = m;
        if (across && brush && back.Invert()) brush->SetTransform(back);
        return -wide / 2.0f;
    };
    // The part of the lane whose left edge is `x` from `from` to `to` pixels along it, `width` across
    // its middle, its corners rounded up to `corner`; both ways, the same part on the other side of its
    // foot too, as one piece where it starts at it. With the gradient over each band, its ends go from the
    // foot to `top` along the lane.
    auto piece = [&](float x, float width, float from, float to, float corner, ID2D1Brush *brush, float top) {
        if (to <= from) return;
        over(brush, D2D1::Point2F(0.0f, foot), D2D1::Point2F(0.0f, foot + sign * top));
        const float left = x + (wide - width) / 2.0f, right = left + width;
        if (both && from <= 0.0f) {
            const float r = std::min(corner, to);
            dc_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(left, foot - to, right, foot + to), r, r), brush);
            return;
        }
        const float r = std::min(corner, (to - from) / 2.0f);
        for (const float s : {sign, -sign}) {
            const float y0 = foot + s * from, y1 = foot + s * to;
            dc_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(left, std::min(y0, y1), right, std::max(y0, y1)), r, r), brush);
            if (!both) break;
        }
    };
    // A dot of `size` whose far edge is `to` pixels along a lane, not below its foot; both ways, one
    // on each side, or one on the foot while they would overlap.
    auto dot = [&](float x, float to, float size, ID2D1Brush *brush) {
        const float along = std::max(size / 2.0f, to - size / 2.0f), mid = x + wide / 2.0f;
        if (both && along <= size / 2.0f) {
            over(brush, D2D1::Point2F(0.0f, foot), D2D1::Point2F(0.0f, foot + sign * size / 2.0f));
            dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mid, foot), size / 2.0f, size / 2.0f), brush);
            return;
        }
        for (const float s : {sign, -sign}) {
            over(brush, D2D1::Point2F(0.0f, foot + s * (along - size / 2.0f)), D2D1::Point2F(0.0f, foot + s * (along + size / 2.0f)));
            dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mid, foot + s * along), size / 2.0f, size / 2.0f), brush);
            if (!both) break;
        }
    };
    const float corner = std::clamp(text.radius, 0.0f, 0.5f) * wide;
    const float track = std::clamp(a.track, 0.0f, 1.0f);
    const float size = DotSize(box, a);
    // Blocks: the lane split into cells, as many as `cells` over the whole reach (half each way),
    // apart by the gap between lanes, but never so little that they run together nor so much that
    // they shrink to slivers.
    const int cells = std::max(1, both ? a.cells / 2 : a.cells);
    const float pitch = length / (float)cells;
    const float apart = std::clamp(slot - wide, pitch * 0.15f, pitch * 0.35f), cell = pitch - apart;
    const float cellCorner = std::clamp(text.radius, 0.0f, 0.5f) * std::min(wide, cell);
    // As many cells as the band reaches, to the nearest; one at least while it reaches at all, so
    // that a band at rest shows as a cell, as a bar at rest shows short.
    auto lit = [&](float share) { return std::clamp((int)std::lround(share * (float)cells), share > 0.0f ? 1 : 0, cells); };

    if (a.mode == skin::Mode::Blocks) {
        // Cells lit as far as the band reaches, the rest at the track's opacity. Coloured by height,
        // each cell takes the colour of where it is.
        for (int j = 0; j < n; ++j) {
            const float x = lane(j, fill);
            const int on = lit(reach(levels, bandAt(j)));
            for (int i = track > 0.0f ? cells - 1 : on - 1; i >= 0; --i) {
                fill->SetOpacity(i < on ? alpha : alpha * track);
                const float from = (float)i * pitch + apart / 2.0f;
                piece(x, wide, from, from + cell, cellCorner, paint(fill, ((float)i + 0.5f) / (float)cells), i < on ? (float)on * pitch : length);
            }
        }
        fill->SetOpacity(alpha);
    } else {
        if (track > 0.0f) {
            // Each band's whole reach, faintly, under it.
            fill->SetOpacity(alpha * track);
            for (int j = 0; j < n; ++j) {
                const float share = reach(levels, bandAt(j));
                const float x = lane(j, fill);
                if (a.mode == skin::Mode::Dots) piece(x, size, 0.0f, length, size / 2.0f, paint(fill, share), length);
                else piece(x, wide, 0.0f, length, corner, paint(fill, share), length);
            }
            fill->SetOpacity(alpha);
        }
        for (int j = 0; j < n; ++j) {
            const float share = reach(levels, bandAt(j));
            const float x = lane(j, fill);
            if (a.mode == skin::Mode::Dots) dot(x, share * length, size, paint(fill, share));
            else piece(x, wide, 0.0f, share * length, corner, paint(fill, share), share * length);
        }
    }
    if (a.peak > 0.0f && peak) {
        // Where each band reached lately, held briefly: a short mark just beyond a bar, the cell
        // there, or a dot there; all kept inside the lane.
        peak->SetOpacity(alpha * std::clamp(a.peak, 0.0f, 1.0f));
        const float mark = std::max(1.5f, std::min(wide * 0.45f, room * 0.05f)), lift = std::max(1.0f, mark * 0.8f);
        for (int j = 0; j < n; ++j) {
            const float share = reach(peaks, bandAt(j));
            ID2D1Brush *brush = paint(peak, share);
            const float x = lane(j, brush);
            if (a.mode == skin::Mode::Blocks) {
                const int at = lit(share) - 1;
                if (at >= lit(reach(levels, bandAt(j)))) {
                    const float from = (float)at * pitch + apart / 2.0f;
                    piece(x, wide, from, from + cell, cellCorner, paint(peak, ((float)at + 0.5f) / (float)cells), (float)(at + 1) * pitch);
                }
            } else if (a.mode == skin::Mode::Dots) {
                if (share > reach(levels, bandAt(j))) dot(x, share * length, size, brush);
            } else {
                const float from = std::clamp(share * length + lift, 0.0f, std::max(0.0f, length - mark));
                piece(x, wide, from, from + mark, std::min(corner, mark / 2.0f), brush, from + mark);
            }
        }
    }
    dc_->SetTransform(before);
    if (across)
        for (ID2D1Brush *brush : {fill, peak})
            if (brush) brush->SetTransform(D2D1::Matrix3x2F::Identity());
}

namespace {

D2D1_RECT_F Scaled(const D2D1_RECT_F &r, float by) { return D2D1::RectF(r.left * by, r.top * by, r.right * by, r.bottom * by); }

// All of `r` as it is seen through `p`.
D2D1_RECT_F SeenBox(const D2D1_RECT_F &r, const tilt::Projection &p) {
    const tilt::Box b = p.Covers({r.left, r.top, r.right, r.bottom});
    return D2D1::RectF((float)b.left, (float)b.top, (float)b.right, (float)b.bottom);
}

// All of a panel's own box, turned as it is, as it is seen through `p`.
D2D1_RECT_F SeenBox(const SkinView::Bound &own, const tilt::Projection &p) {
    const D2D1_RECT_F f = own.rotate == 0.0f ? own.rect : own.frame;
    const double cx = (f.left + f.right) / 2.0, cy = (f.top + f.bottom) / 2.0, a = own.rotate * 3.14159265358979323846 / 180.0;
    D2D1_RECT_F out = D2D1::RectF(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (const D2D1_POINT_2F &q : {D2D1::Point2F(f.left, f.top), D2D1::Point2F(f.right, f.top), D2D1::Point2F(f.left, f.bottom), D2D1::Point2F(f.right, f.bottom)}) {
        const double x = q.x - cx, y = q.y - cy;
        const tilt::Point at = p.At(cx + x * std::cos(a) - y * std::sin(a), cy + x * std::sin(a) + y * std::cos(a));
        out = D2D1::RectF(std::min(out.left, (float)at.x), std::min(out.top, (float)at.y), std::max(out.right, (float)at.x), std::max(out.bottom, (float)at.y));
    }
    return out;
}

}  // namespace

SkinView::Bound SkinView::BoundIn(const Built &b, Bound bound) {
    // What is not turned is its own frame.
    if (bound.rotate == 0.0f) bound.frame = bound.rect;
    if (!b.tilted) return bound;
    bound.rect = SeenBox(bound, b.tilt);
    bound.frame = Scaled(bound.frame, 1.0f / b.dense);
    bound.around = Scaled(bound.around, 1.0f / b.dense);
    for (int i = 0; i < 3; ++i) bound.holdX[i] /= b.dense, bound.holdY[i] /= b.dense;
    bound.tilt = b.view;
    if (bound.mirrored) {
        Bound::Mirrored &m = *bound.mirrored;
        m.from = {m.from.x / b.dense, m.from.y / b.dense};
        m.length /= b.dense, m.across /= b.dense, m.lie.c *= b.dense;
    }
    return bound;
}

std::vector<SkinView::Bound> SkinView::PanelBoxes(size_t slot) const {
    std::vector<Bound> out;
    if (slot < slots_.size())
        for (const Built &b : slots_[slot].panels) out.push_back(b.bounds.empty() ? Bound{} : BoundIn(b, b.bounds.front()));
    return out;
}

std::vector<SkinView::Region> SkinView::Regions(size_t slot) const {
    std::vector<Region> out;
    if (slot < slots_.size())
        for (const Built &b : slots_[slot].panels)
            for (Region r : b.regions) {
                if (b.tilted) {
                    const float by = 1.0f / b.dense;
                    r.rect = Scaled(r.rect, by);
                    r.from = D2D1::Point2F(r.from.x * by, r.from.y * by), r.to = D2D1::Point2F(r.to.x * by, r.to.y * by);
                    r.tilt = b.view;
                }
                out.push_back(std::move(r));
            }
    return out;
}

namespace {

// How far in a panel is, 0 to 1, `seconds` after the wallpaper came up: its entrance begins once
// the person's delay and then the panel's own enter-delay have passed.
float Arrived(const skin::Panel &panel, float seconds) {
    if (seconds < 0.0f) return 1.0f;
    const float t = seconds - panel.delay - panel.enterDelay;
    if (panel.enter == skin::Enter::None || panel.enterDuration <= 0.0f) return t >= 0.0f ? 1.0f : 0.0f;
    return std::clamp(t / panel.enterDuration, 0.0f, 1.0f);
}

// A rectangle's bounds once moved by `m`.
D2D1_RECT_F Moved(const D2D1_RECT_F &r, const D2D1_MATRIX_3X2_F &m) {
    float x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
    for (const D2D1_POINT_2F &p : {D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.top), D2D1::Point2F(r.left, r.bottom),
                                   D2D1::Point2F(r.right, r.bottom)}) {
        const float x = p.x * m._11 + p.y * m._21 + m._31, y = p.x * m._12 + p.y * m._22 + m._32;
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
    }
    return D2D1::RectF(x0, y0, x1, y1);
}

}  // namespace

bool SkinView::Entering() const {
    if (entrance_ < 0.0f) return false;
    for (const skin::Panel &p : skin_.panels)
        if (Arrived(p, entrance_) < 1.0f) return true;
    return false;
}

namespace {

// How far the eye is from a reflection that is folded about its edge, in em: the perspective a
// fold shows (skin::Reflection::perspective 1; twice it, from half as far). The same at every size of
// component, so a fold looks the same however large it is.
constexpr float kReflectionDepth = 12.0f;
// The least perspective worked out, from so far away that nothing of it is seen: none.
constexpr float kLeastPerspective = 0.001f;
// The most its far end is enlarged: a tall panel folded towards an eye close by would reach it, and
// past it has no picture.
constexpr float kMostEnlarged = 5.0f;
// The 3D perspective effect's rotation about x for a fold of +1 degree: positive folds towards
// the viewer.
constexpr float kFoldSign = 1.0f;

// Where a panel's reflection goes. Its own frame has u running along the edge from `from` and d
// going into the box from the edge: `into` takes the target's pixels to that frame, mirrored, so
// that what lies d into the box is drawn d beyond the edge; `out` takes it back, `gap` beyond the
// edge. Everything is on whole pixels, so that an unfolded reflection is its panel's pixels exactly,
// unless it turns with a panel that is turned by anything but quarters (`slanted`).
struct Mirror {
    D2D1_POINT_2F from{}, along{}, outward{};
    float length = 0.0f;  // of the edge
    float fade = 0.0f;    // how far into the box the reflection fades to nothing, pixels
    float reach = 0.0f;   // how far into the box it shows: the fade, or the whole box if that is less
    float uLow = 0.0f, uHigh = 0.0f;  // the u that what the panel draws covers
    float depth = 0.0f, blur = 0.0f;  // pixels
    float skew = 0.0f;  // how far along the edge it goes to a side for each pixel away from it, once folded
    float across = 0.0f;  // of all the box, across the edge
    // How it lies in its own frame, about the middle of the edge, its `c` per pixel: as its corners lay it
    // (`laid`), or as it is folded and slanted.
    tilt::Lie lie;
    bool laid = false;
    tilt::Projection Laid() const {
        return tilt::Projection::Move(-length / 2.0, 0).Then({1, lie.s, 0, 0, lie.b, 0, 0, lie.c, 1}).Then(tilt::Projection::Move(length / 2.0, 0));
    }
    D2D1_MATRIX_3X2_F into{}, out{};
    bool slanted = false;
    // In its own frame, folded: from straight out from the edge to slanted.
    D2D1_MATRIX_3X2_F Skewed() const { return D2D1::Matrix3x2F(1.0f, 0.0f, skew, 1.0f, 0.0f, 0.0f); }
};

// The box a panel's reflection is mirrored across: the panel's own, around a plate backdrop too, turned
// as the panel is.
D2D1_RECT_F MirroredBox(const D2D1_RECT_F &own, const std::optional<D2D1_RECT_F> &plate, const D2D1_MATRIX_3X2_F &turn) {
    if (!plate) return own;
    const D2D1_RECT_F r = parts::Covered(*plate, turn);
    return D2D1::RectF(std::min(own.left, r.left), std::min(own.top, r.top), std::max(own.right, r.right), std::max(own.bottom, r.bottom));
}

// Where a box's `edge` is once the box is turned clockwise by `quarters` quarter turns.
skin::Edge TurnedEdge(skin::Edge edge, int quarters) {
    constexpr skin::Edge kRound[] = {skin::Edge::Top, skin::Edge::Right, skin::Edge::Bottom, skin::Edge::Left};
    for (int i = 0; i < 4; ++i)
        if (kRound[i] == edge) return kRound[(((i + quarters) % 4) + 4) % 4];
    return edge;
}

// `own` is the panel's bound, `plate` a plate it has and `turn` how the two are turned (SkinView::Built's),
// `area` all that the panel draws, in the target's pixels.
bool MirrorOf(const skin::Reflection &r, const SkinView::Bound &own, const std::optional<D2D1_RECT_F> &plate, const D2D1_MATRIX_3X2_F &turn,
              D2D1_RECT_F area, float px, Mirror *m) {
    if (r.edge == skin::Edge::None || r.opacity <= 0.0f) return false;
    skin::Edge edge = r.edge;
    m->laid = r.lie.has_value();
    m->skew = m->laid ? 0.0f : std::tan(r.skew * 3.14159265f / 180.0f);
    D2D1_RECT_F box = MirroredBox(own.rect, plate, turn);
    // One that turns with its panel is mirrored across the panel's own edge: after quarter turns that is
    // another edge of the box around it, and still on whole pixels; after any other turn it is worked out
    // on the panel as if it were not turned, and turned as the panel is.
    D2D1::Matrix3x2F back = D2D1::Matrix3x2F::Identity();
    if (r.turn && own.rotate != 0.0f) {
        const float quarters = own.rotate / 90.0f;
        back = *D2D1::Matrix3x2F::ReinterpretBaseType(&turn);
        if (quarters == std::round(quarters)) {
            edge = TurnedEdge(edge, (int)quarters);
            // Along the edge it has become, the way it slants is the other one where the panel's right, or
            // its down, has come to point left or up.
            const int round = (((int)quarters % 4) + 4) % 4;
            const bool level = r.edge == skin::Edge::Top || r.edge == skin::Edge::Bottom;
            if (round == 2 || round == (level ? 3 : 1)) m->skew = -m->skew;
        } else if (back.Invert()) {
            m->slanted = true;
            // The panel's box is told turned about its own middle (Bound::frame): back to where `turn`
            // turns it from.
            const D2D1_POINT_2F at = D2D1::Point2F((own.frame.left + own.frame.right) / 2.0f, (own.frame.top + own.frame.bottom) / 2.0f);
            const D2D1_POINT_2F from = back.TransformPoint(at);
            const float dx = from.x - at.x, dy = from.y - at.y;
            box = MirroredBox(D2D1::RectF(own.frame.left + dx, own.frame.top + dy, own.frame.right + dx, own.frame.bottom + dy), plate,
                              D2D1::IdentityMatrix());
            area = parts::Covered(area, back);
        }
    }
    box = D2D1::RectF(std::round(box.left), std::round(box.top), std::round(box.right), std::round(box.bottom));
    if (box.right <= box.left || box.bottom <= box.top) return false;
    switch (edge) {
    case skin::Edge::Bottom:
        m->from = D2D1::Point2F(box.left, box.bottom), m->along = D2D1::Point2F(1, 0), m->outward = D2D1::Point2F(0, 1);
        break;
    case skin::Edge::Top:
        m->from = D2D1::Point2F(box.left, box.top), m->along = D2D1::Point2F(1, 0), m->outward = D2D1::Point2F(0, -1);
        break;
    case skin::Edge::Right:
        m->from = D2D1::Point2F(box.right, box.top), m->along = D2D1::Point2F(0, 1), m->outward = D2D1::Point2F(1, 0);
        break;
    default:
        m->from = D2D1::Point2F(box.left, box.top), m->along = D2D1::Point2F(0, 1), m->outward = D2D1::Point2F(-1, 0);
        break;
    }
    const bool level = m->along.x != 0.0f;
    m->length = level ? box.right - box.left : box.bottom - box.top;
    const float across = m->across = level ? box.bottom - box.top : box.right - box.left;
    m->fade = std::max(1.0f, across * r.length);
    m->reach = std::min(across, m->fade);
    m->depth = std::max(kReflectionDepth * px / std::max(kLeastPerspective, r.perspective),
                        m->reach * std::sin(r.angle * 3.14159265f / 180.0f) * kMostEnlarged / (kMostEnlarged - 1.0f));
    if (m->laid) {
        m->lie = *r.lie;
        // Never so near that it has no picture (tilt.h kNearestDepth).
        m->lie.c = std::max(r.lie->c / px, (tilt::kNearestDepth - 1.0) / std::max(1.0f, across));
    } else {
        const double th = r.angle * 3.14159265358979323846 / 180.0;
        m->lie = {m->skew * std::cos(th), std::cos(th), -std::sin(th) / m->depth};
    }
    m->blur = r.blur * px;
    const D2D1_POINT_2F p = m->from, t = m->along, n = m->outward;
    // u = (x - from)·along, d = -(x - from)·outward.
    m->into = D2D1::Matrix3x2F(t.x, -n.x, t.y, -n.y, -(p.x * t.x + p.y * t.y), p.x * n.x + p.y * n.y);
    const float gap = std::round(r.gap * px);
    m->out = D2D1::Matrix3x2F(t.x, t.y, n.x, n.y, p.x + n.x * gap, p.y + n.y * gap);
    // What the panel draws beside the box (shadows, a glow) is reflected too.
    m->uLow = level ? area.left - p.x : area.top - p.y;
    m->uHigh = level ? area.right - p.x : area.bottom - p.y;
    if (m->slanted) m->into = back * m->into, m->out = m->out * turn;
    return m->uHigh > m->uLow;
}

// Where a reflection can touch, in the target's pixels: the folded reach, widened by how much the
// fold enlarges its far end, and the blur around it.
D2D1_RECT_F MirrorArea(const skin::Reflection &r, const Mirror &m) {
    if (m.laid) {
        const tilt::Box b = m.Laid().Covers({m.uLow, 0.0, m.uHigh, m.reach});
        const double halo = std::ceil(3.0 * m.blur) + 2.0;
        return parts::Covered(D2D1::RectF((float)(b.left - halo), (float)(b.top - halo), (float)(b.right + halo), (float)(b.bottom + halo)), m.out);
    }
    const float th = r.angle * 3.14159265f / 180.0f, s = std::sin(th), c = std::cos(th);
    const float grow = m.depth / std::max(1.0f, m.depth - m.reach * s);  // the far end's scale
    const float o = m.reach * c * std::max(1.0f, grow);
    const float middle = m.length / 2.0f, spread = std::max(1.0f, grow);
    const float halo = std::ceil(3.0f * m.blur) + 2.0f, aside = m.skew * o;
    const float u0 = middle + (m.uLow - middle) * spread + std::min(0.0f, aside) - halo;
    const float u1 = middle + (m.uHigh - middle) * spread + std::max(0.0f, aside) + halo;
    const float v0 = -halo, v1 = o + halo;
    D2D1_RECT_F out = D2D1::RectF(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (const D2D1_POINT_2F q : {D2D1::Point2F(u0, v0), D2D1::Point2F(u1, v0), D2D1::Point2F(u0, v1), D2D1::Point2F(u1, v1)}) {
        const D2D1_POINT_2F x = D2D1::Point2F(q.x * m.out._11 + q.y * m.out._21 + m.out._31, q.x * m.out._12 + q.y * m.out._22 + m.out._32);
        out = D2D1::RectF(std::min(out.left, x.x), std::min(out.top, x.y), std::max(out.right, x.x), std::max(out.bottom, x.y));
    }
    return out;
}

}  // namespace

std::vector<SkinView::Bound> SkinView::Bounds(size_t slot) const {
    std::vector<Bound> out;
    if (slot < slots_.size())
        for (const Built &b : slots_[slot].panels)
            for (size_t i = 0; i < b.bounds.size(); ++i) {
                Bound bound = b.bounds[i];
                Mirror m;
                // The panel's own is the first.
                if (!i) {
                    bound.em = b.px / b.dense;
                    const D2D1_RECT_F &own = bound.rotate == 0.0f ? bound.rect : bound.frame;
                    bound.around = own;
                    if (b.mirrored) {
                        // Told before the panel is turned, as its box is in `frame` but for where its middle goes.
                        D2D1::Matrix3x2F back = *D2D1::Matrix3x2F::ReinterpretBaseType(&b.turn);
                        const D2D1_POINT_2F at = D2D1::Point2F((own.left + own.right) / 2.0f, (own.top + own.bottom) / 2.0f);
                        const D2D1_POINT_2F from = back.Invert() ? back.TransformPoint(at) : at;
                        const float dx = at.x - from.x, dy = at.y - from.y;
                        bound.around = D2D1::RectF(std::min(own.left, b.mirrored->left + dx), std::min(own.top, b.mirrored->top + dy),
                                                   std::max(own.right, b.mirrored->right + dx), std::max(own.bottom, b.mirrored->bottom + dy));
                    }
                }
                if (!i && MirrorOf(b.source.reflection, bound, b.mirrored, b.turn, bound.rect, b.px, &m)) {
                    const auto way = [&](const D2D1_POINT_2F &p) { return tilt::Point{p.x * m.out._11 + p.y * m.out._21, p.x * m.out._12 + p.y * m.out._22}; };
                    bound.mirrored = Bound::Mirrored{{m.out._31, m.out._32}, way(D2D1::Point2F(1, 0)), way(D2D1::Point2F(0, 1)), m.length, m.across, m.lie};
                }
                out.push_back(BoundIn(b, std::move(bound)));
            }
    return out;
}

D2D1_RECT_F SkinView::AreaOf(const Built &b, const skin::Panel &panel) const {
    D2D1_RECT_F area = D2D1::RectF(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
    auto add = [&](float left, float top, float right, float bottom) {
        area = D2D1::RectF(std::min(area.left, left), std::min(area.top, top), std::max(area.right, right),
                           std::max(area.bottom, bottom));
    };
    const D2D1_SIZE_U size = b.text->GetPixelSize();
    add(b.at.x, b.at.y, b.at.x + (float)size.width, b.at.y + (float)size.height);
    for (const skin::Shadow &sh : panel.shadows) {
        const float x = b.at.x + std::round(sh.x * b.px), y = b.at.y + std::round(sh.y * b.px);
        const float blur = std::ceil(3.0f * std::max(0.5f, sh.blur * b.px)) + 1.0f;
        add(x - blur, y - blur, x + (float)size.width + blur, y + (float)size.height + blur);
    }
    for (const skin::Glow &g : panel.glows) {
        const float reach = std::ceil(skin::GlowReach(g) * b.px) + 1.0f;
        add(b.at.x - reach, b.at.y - reach, b.at.x + (float)size.width + reach, b.at.y + (float)size.height + reach);
    }
    if (b.plate) {
        const D2D1_RECT_F r = parts::Covered(b.plateArea.rect, b.turn);
        add(r.left, r.top, r.right, r.bottom);
    } else if (b.backdrop) {
        const D2D1_ELLIPSE &e = b.backdropArea;
        const D2D1_RECT_F r = parts::Covered(D2D1::RectF(e.point.x - e.radiusX, e.point.y - e.radiusY, e.point.x + e.radiusX, e.point.y + e.radiusY), b.turn);
        add(r.left, r.top, r.right, r.bottom);
    }
    return area;
}

bool SkinView::Reach(size_t slot, D2D1_RECT_F *area) const {
    if (slot >= slots_.size()) return false;
    const Slot &s = slots_[slot];
    bool any = false;
    for (size_t i = 0; i < s.panels.size() && i < drawn_.panels.size(); ++i) {
        if (!s.panels[i].text) continue;
        D2D1_RECT_F a = AreaOf(s.panels[i], drawn_.panels[i]);
        // Its reflection too.
        const Built &b = s.panels[i];
        Mirror m;
        if (!b.bounds.empty() &&
            MirrorOf(drawn_.panels[i].reflection, b.bounds.front(), b.mirrored, b.turn, a, b.px, &m)) {
            const D2D1_RECT_F r = MirrorArea(drawn_.panels[i].reflection, m);
            a = D2D1::RectF(std::min(a.left, r.left), std::min(a.top, r.top), std::max(a.right, r.right), std::max(a.bottom, r.bottom));
        }
        if (b.tilted) a = SeenBox(a, b.tilt);
        *area = any ? D2D1::RectF(std::min(area->left, a.left), std::min(area->top, a.top), std::max(area->right, a.right),
                                  std::max(area->bottom, a.bottom))
                    : a;
        any = true;
    }
    return any;
}

namespace {

// CSS `filters` as a browser's backdrop-filter takes them, their lengths in pixels by `px`; a
// drop-shadow without a colour of its own is transparent, as Composite draws it under glass (no
// currentColor there).
std::wstring FilterText(const std::vector<css::Filter> &filters, const std::function<float(const css::Length &)> &px) {
    std::wstring out;
    wchar_t one[192];
    for (const css::Filter &f : filters) {
        using Kind = css::Filter::Kind;
        switch (f.kind) {
        case Kind::Blur: swprintf_s(one, L"blur(%.2fpx)", std::max(0.0f, px(f.radius))); break;
        case Kind::Brightness: swprintf_s(one, L"brightness(%.4f)", f.amount); break;
        case Kind::Contrast: swprintf_s(one, L"contrast(%.4f)", f.amount); break;
        case Kind::Grayscale: swprintf_s(one, L"grayscale(%.4f)", f.amount); break;
        case Kind::HueRotate: swprintf_s(one, L"hue-rotate(%.3fdeg)", f.amount); break;
        case Kind::Invert: swprintf_s(one, L"invert(%.4f)", f.amount); break;
        case Kind::Opacity: swprintf_s(one, L"opacity(%.4f)", f.amount); break;
        case Kind::Saturate: swprintf_s(one, L"saturate(%.4f)", f.amount); break;
        case Kind::Sepia: swprintf_s(one, L"sepia(%.4f)", f.amount); break;
        case Kind::DropShadow: {
            const css::Color c = f.shadow.currentColor ? css::Color{} : f.shadow.color;
            swprintf_s(one, L"drop-shadow(%.2fpx %.2fpx %.2fpx rgba(%d, %d, %d, %.4f))", px(f.shadow.x), px(f.shadow.y),
                       std::max(0.0f, px(f.shadow.blur)), (int)std::lround(c.r * 255.0f), (int)std::lround(c.g * 255.0f),
                       (int)std::lround(c.b * 255.0f), c.a);
            break;
        }
        default: continue;
        }
        if (!out.empty()) out += L' ';
        out += one;
    }
    return out;
}

}  // namespace

namespace {

// `lens` on a box as large as `r`, in its pixels, `unit` of them to a hundredth of the display's height: smaller
// on one that is less than a ninth of the display high or wide, by as much as it is, and never past its middle.
skin::Lens BevelOn(const D2D1_RECT_F &r, const skin::Lens &lens, float unit) {
    constexpr float kRoom = 5.5f;  // half a ninth
    const float half = std::min(r.right - r.left, r.bottom - r.top) / 2.0f;
    const float by = std::min(unit, half / kRoom);
    return {std::min(lens.width * by, half), std::min(lens.bend * by, half), lens.split};
}

}  // namespace

std::vector<SkinView::Glass> SkinView::Glasses(size_t slot) const {
    std::vector<Glass> out;
    if (slot >= slots_.size()) return out;
    const Slot &s = slots_[slot];
    for (size_t i = 0; i < s.panels.size() && i < drawn_.panels.size(); ++i) {
        const Built &b = s.panels[i];
        const skin::Panel &panel = drawn_.panels[i];
        if (!b.text) continue;
        const float shown = std::clamp(panel.opacity * panel.live.fade, 0.0f, 1.0f);
        if (shown <= 0.0f) continue;
        const float own = 1.0f / b.dense;
        const auto px = [&](const css::Length &l) { return l.Px(b.px * own, 0.0f, (float)s.width, (float)s.height); };
        auto add = [&](const D2D1_ROUNDED_RECT &area, const D2D1_MATRIX_3X2_F &turn, const std::wstring &filter, const skin::Lens &lens) {
            const parts::TurnedArea at = parts::Turned(area, b.tilted ? turn * D2D1::Matrix3x2F::Scale(own, own) : turn);
            out.push_back({i, at.area, at.degrees, shown, filter, BevelOn(area.rect, lens, (float)s.height / 100.0f * b.dense)});
            // Of a box that a transform makes larger, as much larger.
            const float larger = (at.area.rect.right - at.area.rect.left) / std::max(1.0f, area.rect.right - area.rect.left);
            out.back().lens.width *= larger, out.back().lens.bend *= larger;
            if (b.tilted) out.back().tilt = b.view;
        };
        // As Composite draws them: the boxes' glass, then the ready-made backdrop's.
        for (const Built::Glass &g : b.glasses) {
            const std::wstring filter = FilterText(g.filters, px);
            if (!filter.empty() || g.lens) add(g.area, g.turn, filter, g.lens);
        }
        if (b.glass && b.plate && panel.glass > 0.0f) {
            wchar_t blur[48];
            swprintf_s(blur, L"blur(%.2fpx)", std::max(0.5f, panel.glass * b.px * own / 2.0f));
            add(b.plateArea, b.turn, blur, {});
        }
    }
    return out;
}

bool SkinView::Stale(const Built &b, size_t i) const {
    if (i >= drawn_.panels.size() || i >= words_.size() || b.words != words_[i]) return true;
    // What is laid over the target as a whole -- the panel's opacity, and how far in or out it
    // is -- changes nothing in its bitmap.
    skin::Panel x = b.source, y = drawn_.panels[i];
    for (skin::Panel *p : {&x, &y}) {
        p->opacity = 1.0f;
        p->live.fade = 1.0f;
        p->live.dy = 0.0f;
        p->live.scale = 1.0f;
        p->live.leaving = -1.0;
        // Nor how it is tilted, once it is: it is painted flat (Built::tilt).
        if (p->Tilted()) p->rotateX = p->rotateY = p->perspective = 1.0f, p->plane.reset();
    }
    // But for how dense that is.
    if (b.tilted && b.wanted != Dense(b, drawn_.panels[i])) return true;
    if (!b.apart.empty()) {
        // Elements drawn apart are put in where they are now as the panel is put together; once
        // nothing in it moves any more it is built again as a whole, as it is drawn at rest.
        if (i >= motion_.size() || motion_[i].empty() || !x.root || !y.root || !skin::SameBoxesApart(*x.root, *y.root, b.apartKeys))
            return true;
        x.root = y.root = nullptr;
    }
    return !skin::SamePanel(x, y);
}

void SkinView::Composite(ID2D1Bitmap1 *target, Built &b, size_t i, float opacity) {
    const skin::Panel &panel = drawn_.panels[i];
    // On its way in: faded (smoothly), and for rise and zoom also moved, easing out so that it
    // settles rather than stops.
    const float k = Arrived(panel, entrance_);
    const float shown = opacity * std::clamp(panel.opacity * panel.live.fade, 0.0f, 1.0f) *
                        (panel.enter == skin::Enter::None ? k : k * k * (3.0f - 2.0f * k));
    if (shown <= 0.0f) return;
    const float eased = 1.0f - (1.0f - k) * (1.0f - k) * (1.0f - k);
    // Of a tilted panel, all it covers as it is seen; and an em as it would be seen if it were not tilted.
    const D2D1_RECT_F flat = AreaOf(b, panel);
    const D2D1_RECT_F area = b.tilted ? SeenBox(flat, b.tilt) : flat;
    const float em = b.px / b.dense;
    const D2D1_POINT_2F middle = D2D1::Point2F((area.left + area.right) / 2.0f, (area.top + area.bottom) / 2.0f);
    D2D1_MATRIX_3X2_F move = D2D1::IdentityMatrix();
    if (k < 1.0f && panel.enter == skin::Enter::Rise) {
        move = D2D1::Matrix3x2F::Translation(0.0f, std::round((1.0f - eased) * 0.35f * em));
    } else if (k < 1.0f && panel.enter == skin::Enter::Zoom) {
        const float scale = 0.9f + 0.1f * eased;
        move = D2D1::Matrix3x2F::Scale(scale, scale, middle);
    }
    // Coming in or going out as a block shows or hides it (format 2).
    if (panel.live.scale != 1.0f) move = move * D2D1::Matrix3x2F::Scale(panel.live.scale, panel.live.scale, middle);
    if (panel.live.dy != 0.0f) move = move * D2D1::Matrix3x2F::Translation(0.0f, std::round(panel.live.dy * em));
    const D2D1_RECT_F moved = Moved(area, move);
    const D2D1_SIZE_U targetSize = target->GetPixelSize();
    // The part of the target under it, inside the target, for glass and blending.
    const D2D1_RECT_U under = D2D1::RectU((UINT32)std::clamp(std::floor(moved.left), 0.0f, (float)targetSize.width),
                                          (UINT32)std::clamp(std::floor(moved.top), 0.0f, (float)targetSize.height),
                                          (UINT32)std::clamp(std::ceil(moved.right), 0.0f, (float)targetSize.width),
                                          (UINT32)std::clamp(std::ceil(moved.bottom), 0.0f, (float)targetSize.height));
    // What is under `region` as it is now, copied out of the target (which cannot be drawn from).
    auto copyOf = [&](const D2D1_RECT_U &region) -> ComPtr<ID2D1Bitmap1> {
        if (region.right <= region.left || region.bottom <= region.top) return nullptr;
        ComPtr<ID2D1Bitmap1> copy;
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, target->GetPixelFormat());
        dc_->EndDraw();
        const D2D1_POINT_2U origin = D2D1::Point2U(0, 0);
        const bool copied = SUCCEEDED(dc_->CreateBitmap(D2D1::SizeU(region.right - region.left, region.bottom - region.top), nullptr,
                                                        0, &props, &copy)) &&
                            SUCCEEDED(copy->CopyFromBitmap(&origin, target, &region));
        dc_->BeginDraw();
        return copied ? copy : nullptr;
    };
    // For glass: what is under `areas` once moved, and as far round them as a blur `reach` pixels
    // wide gathers from, so that its edges are made of what is really beside them rather than of the
    // copy's own edge; inside the target.
    auto glassRegion = [&](const std::vector<D2D1_RECT_F> &areas, float reach) {
        D2D1_RECT_F all = D2D1::RectF(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (const D2D1_RECT_F &a : areas) {
            const D2D1_RECT_F m = Moved(a, move);
            all = D2D1::RectF(std::min(all.left, m.left), std::min(all.top, m.top), std::max(all.right, m.right), std::max(all.bottom, m.bottom));
        }
        const float pad = std::ceil(reach) + 2.0f;
        return D2D1::RectU((UINT)std::clamp(std::floor(all.left - pad), 0.0f, (float)targetSize.width),
                           (UINT)std::clamp(std::floor(all.top - pad), 0.0f, (float)targetSize.height),
                           (UINT)std::clamp(std::ceil(all.right + pad), 0.0f, (float)targetSize.width),
                           (UINT)std::clamp(std::ceil(all.bottom + pad), 0.0f, (float)targetSize.height));
    };
    // Where a pane of glass is on the target, before it is moved.
    const tilt::Projection *seenBy = b.tilted ? &b.tilt : nullptr;
    auto glassArea = [&](const D2D1_ROUNDED_RECT &pane, const D2D1_MATRIX_3X2_F &turn) {
        const D2D1_RECT_F r = parts::Covered(pane.rect, turn);
        return seenBy ? SeenBox(r, *seenBy) : r;
    };
    // Everything the panel draws, in the target's pixels before it is moved: from the image of it
    // made at rest where that comes out as drawing it afresh would (Lands) -- unmoved, or moved by
    // whole steps of the grid it was made on; drawn afresh otherwise, and when it is scaled, so that
    // it stays sharp. A tilted panel's is always drawn once it is made, if it is only moved: put on the
    // target's pixels by perspective, it is the same wherever it is put. One cut off at the target's edges
    // is whole only where it was made.
    const bool still = move._31 == 0.0f && move._32 == 0.0f;
    const bool kept = b.tilted ? b.composed.bitmap && move._11 == 1.0f && move._22 == 1.0f && (still || !b.composed.cut) : Lands(b.composed, move, targetSize);
    auto paint = [&]() {
        if (kept) dc_->DrawImage(b.composed.bitmap.Get(), b.composed.at);
        else if (b.tilted) b.seen ? dc_->DrawImage(b.seen.Get(), D2D1_INTERPOLATION_MODE_LINEAR) : void();
        else PaintPanel(b, panel);
    };

    // Lays what `draw` draws over what is in `region` of the target by the panel's blend, as
    // visible as `visible`; false when it could not be.
    auto blended = [&](const D2D1_RECT_U &region, float visible, const std::function<void(const D2D1_MATRIX_3X2_F &)> &draw) {
        const ComPtr<ID2D1Bitmap1> behind = copyOf(region);
        ComPtr<ID2D1CommandList> own;
        ComPtr<ID2D1Effect> blend;
        if (!behind || FAILED(dc_->CreateCommandList(&own)) || FAILED(dc_->CreateEffect(CLSID_D2D1Blend, &blend))) return false;
        dc_->EndDraw();
        dc_->SetTarget(own.Get());
        dc_->BeginDraw();
        const D2D1_RECT_F whole = D2D1::RectF(0, 0, (float)(region.right - region.left), (float)(region.bottom - region.top));
        dc_->SetTransform(D2D1::IdentityMatrix());
        if (visible < 1.0f)
            dc_->PushLayer(D2D1::LayerParameters1(whole, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), visible), nullptr);
        draw(D2D1::Matrix3x2F::Translation(-(float)region.left, -(float)region.top));
        dc_->SetTransform(D2D1::IdentityMatrix());
        if (visible < 1.0f) dc_->PopLayer();
        dc_->EndDraw();
        own->Close();
        dc_->SetTarget(target);
        dc_->BeginDraw();
        blend->SetInput(0, behind.Get());  // what is under it
        blend->SetInput(1, own.Get());     // what is laid over it
        blend->SetValue(D2D1_BLEND_PROP_MODE, parts::BlendMode(static_cast<css::BlendMode>(panel.blend)));
        dc_->SetTransform(D2D1::IdentityMatrix());
        // The blend already holds what is under it, which it takes the place of: laid over that, what is
        // translucent there -- in a picture of components alone -- would count twice. Copying is unbounded
        // (it would clear all the target outside the image): held to the region.
        dc_->PushAxisAlignedClip(D2D1::RectF((float)region.left, (float)region.top, (float)region.right, (float)region.bottom),
                                 D2D1_ANTIALIAS_MODE_ALIASED);
        dc_->DrawImage(blend.Get(), D2D1::Point2F((float)region.left, (float)region.top), whole, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR,
                       D2D1_COMPOSITE_MODE_SOURCE_COPY);
        dc_->PopAxisAlignedClip();
        return true;
    };
    const bool blends = panel.blend != skin::Blend::Normal;

    // Its reflection, under it and under its glass, laid over what is there as the panel is. How visible it
    // is, is in its own fading.
    if (panel.reflection.edge != skin::Edge::None) {
        const auto over = [&](const std::function<void(const D2D1_MATRIX_3X2_F &)> &draw) {
            Mirror m;
            if (blends && !b.bounds.empty() && MirrorOf(panel.reflection, b.bounds.front(), b.mirrored, b.turn, flat, b.px, &m)) {
                const D2D1_RECT_F mirrored = MirrorArea(panel.reflection, m);
                const D2D1_RECT_F r = Moved(b.tilted ? SeenBox(mirrored, b.tilt) : mirrored, move);
                const D2D1_RECT_U region = D2D1::RectU((UINT32)std::clamp(std::floor(r.left), 0.0f, (float)targetSize.width),
                                                       (UINT32)std::clamp(std::floor(r.top), 0.0f, (float)targetSize.height),
                                                       (UINT32)std::clamp(std::ceil(r.right), 0.0f, (float)targetSize.width),
                                                       (UINT32)std::clamp(std::ceil(r.bottom), 0.0f, (float)targetSize.height));
                if (region.right <= region.left || region.bottom <= region.top || blended(region, 1.0f, draw)) return;
            }
            draw(D2D1::IdentityMatrix());
            dc_->SetTransform(D2D1::IdentityMatrix());
        };
        if (b.tilted) ReflectTilted(target, b, panel, move, shown, over);
        else Reflect(target, b, panel, move, shown, kept, paint, over);
    }

    // Format 2 boxes with a backdrop-filter: what is under each, through its filters, cut to its
    // corners, under the panel's ink.
    if (!b.glasses.empty()) {
        const auto px = [&](const css::Length &l) { return l.Px(em, 0.0f, (float)targetSize.width, (float)targetSize.height); };
        // How far the filters gather from: three of a blur's standard deviations, and a drop
        // shadow's offset and blur.
        float reach = 0.0f;
        std::vector<D2D1_RECT_F> areas;
        for (const Built::Glass &g : b.glasses) {
            areas.push_back(glassArea(g.area, g.turn));
            for (const css::Filter &f : g.filters) {
                if (f.kind == css::Filter::Kind::Blur) reach = std::max(reach, 3.0f * px(f.radius));
                else if (f.kind == css::Filter::Kind::DropShadow)
                    reach = std::max(reach, std::abs(px(f.shadow.x)) + std::abs(px(f.shadow.y)) + 1.5f * px(f.shadow.blur));
            }
        }
        const D2D1_RECT_U region = glassRegion(areas, reach);
        if (const ComPtr<ID2D1Bitmap1> behind = copyOf(region)) {
            std::vector<ComPtr<ID2D1Effect>> chain;
            std::vector<Pane> panes;
            for (const Built::Glass &g : b.glasses) {
                ComPtr<ID2D1Image> made = parts::Filters(dc_.Get(), behind.Get(), g.filters, px, css::Color{}, &chain, true);
                if (g.lens) {
                    const D2D1_RECT_F &r = g.area.rect;
                    const skin::Lens bevel = BevelOn(r, g.lens, (float)targetSize.height / 100.0f * b.dense);
                    parts::LensShape shape;
                    shape.halfWidth = (r.right - r.left) / 2.0f, shape.halfHeight = (r.bottom - r.top) / 2.0f;
                    shape.radius = std::min(g.area.radiusX, g.area.radiusY);
                    shape.width = bevel.width, shape.bend = bevel.bend, shape.split = bevel.split;
                    const auto flat3 = [](const D2D1_MATRIX_3X2_F &m) { return tilt::Projection{m._11, m._21, m._31, m._12, m._22, m._32, 0, 0, 1}; };
                    const tilt::Projection turned = tilt::Projection::Move((r.left + r.right) / 2.0, (r.top + r.bottom) / 2.0).Then(flat3(g.turn));
                    shape.there = (seenBy ? turned.Then(*seenBy) : turned).Then(flat3(move * D2D1::Matrix3x2F::Translation(-(float)region.left, -(float)region.top)));
                    const float width = (float)(region.right - region.left), height = (float)(region.bottom - region.top);
                    if (const ComPtr<ID2D1Image> bent = parts::LensOver(dc_.Get(), made.Get(), width, height, shape, &chain)) made = bent;
                }
                panes.push_back({g.area, made, g.turn, seenBy});
            }
            Glaze(target, behind.Get(), region, panes, move, shown);
        }
    }

    // Glass: what is under the plate, blurred, cut to the plate, under its tint.
    if (b.glass && b.plate && panel.glass > 0.0f) {
        const D2D1_RECT_U region = glassRegion({glassArea(b.plateArea, b.turn)}, 3.0f * std::max(0.5f, panel.glass * em / 2.0f));
        ComPtr<ID2D1Effect> blur;
        if (const ComPtr<ID2D1Bitmap1> behind = copyOf(region); behind && SUCCEEDED(dc_->CreateEffect(CLSID_D2D1GaussianBlur, &blur))) {
            blur->SetInput(0, behind.Get());
            blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, std::max(0.5f, panel.glass * em / 2.0f));
            blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
            ComPtr<ID2D1Image> made;
            blur->GetOutput(&made);
            Glaze(target, behind.Get(), region, {{b.plateArea, made, b.turn, seenBy}}, move, shown);
        }
    }

    // The panel drawn on its own, then laid over what is under it, its glass too, by the blend.
    if (blends && blended(under, shown, [&](const D2D1_MATRIX_3X2_F &base) {
            dc_->SetTransform(move * base);
            paint();
        }))
        return;

    dc_->SetTransform(move);
    const bool layered = shown < 1.0f && area.right > area.left && area.bottom > area.top;
    if (layered)
        dc_->PushLayer(D2D1::LayerParameters1(area, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), shown),
                       nullptr);
    paint();
    if (layered) dc_->PopLayer();
    dc_->SetTransform(D2D1::IdentityMatrix());
}

void SkinView::Glaze(ID2D1Bitmap1 *target, ID2D1Image *behind, const D2D1_RECT_U &region, const std::vector<Pane> &panes,
                     const D2D1_MATRIX_3X2_F &move, float shown) {
    if (panes.empty() || region.right <= region.left || region.bottom <= region.top) return;
    // Each pane's corners where they are now, in the region's pixels: masks, drawn apart from the
    // target, which is given back after.
    std::vector<ComPtr<ID2D1Image>> masks;
    ComPtr<ID2D1SolidColorBrush> white;
    dc_->EndDraw();
    if (SUCCEEDED(dc_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &white)))
        for (const Pane &p : panes) {
            ComPtr<ID2D1CommandList> mask;
            if (FAILED(dc_->CreateCommandList(&mask))) break;
            dc_->SetTarget(mask.Get());
            dc_->BeginDraw();
            const D2D1_MATRIX_3X2_F there = move * D2D1::Matrix3x2F::Translation(-(float)region.left, -(float)region.top);
            dc_->SetTransform(p.tilt ? p.turn : p.turn * there);
            dc_->FillRoundedRectangle(p.area, white.Get());
            dc_->EndDraw();
            if (FAILED(mask->Close())) break;
            if (!p.tilt) {
                masks.push_back(mask);
                continue;
            }
            const tilt::Projection placed{there._11, there._21, there._31, there._12, there._22, there._32, 0, 0, 1};
            const ComPtr<ID2D1Image> seen = Seen(mask.Get(), p.tilt->Then(placed));
            if (!seen) break;
            masks.push_back(seen);
        }
    dc_->SetTarget(target);
    dc_->BeginDraw();
    dc_->SetTransform(D2D1::IdentityMatrix());
    if (masks.size() != panes.size()) return;

    // What was under it, made into each pane's glass within its corners, as much as it shows:
    // under * (1 - shown * mask) + made * shown * mask, one pane after another.
    std::vector<ComPtr<ID2D1Effect>> chain;
    auto effect = [&](const CLSID &clsid) -> ID2D1Effect * {
        ComPtr<ID2D1Effect> e;
        if (FAILED(dc_->CreateEffect(clsid, &e))) return nullptr;
        chain.push_back(e);
        return e.Get();
    };
    ComPtr<ID2D1Image> result = behind;
    for (size_t i = 0; i < panes.size(); ++i) {
        ComPtr<ID2D1Image> mask = masks[i];
        if (shown < 1.0f) {
            ID2D1Effect *faded = effect(CLSID_D2D1ColorMatrix);
            if (!faded) return;
            faded->SetInput(0, masks[i].Get());
            faded->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX,
                            D2D1::Matrix5x4F(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, shown, 0, 0, 0, 0));
            faded->GetOutput(&mask);
        }
        ID2D1Effect *kept = effect(CLSID_D2D1Composite), *laid = effect(CLSID_D2D1Composite), *sum = effect(CLSID_D2D1Composite);
        if (!kept || !laid || !sum) return;
        kept->SetInput(0, result.Get());  // what is there, less where the pane goes
        kept->SetInput(1, mask.Get());
        kept->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_DESTINATION_OUT);
        laid->SetInput(0, mask.Get());  // the pane's glass, only where it goes
        laid->SetInput(1, panes[i].made.Get());
        laid->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_IN);
        sum->SetInputEffect(0, kept);
        sum->SetInputEffect(1, laid);
        sum->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_PLUS);
        ComPtr<ID2D1Image> out;
        sum->GetOutput(&out);
        result = out;
    }
    // Copying is unbounded (it would clear all the target outside the image): held to the region.
    const D2D1_RECT_F whole = D2D1::RectF(0.0f, 0.0f, (float)(region.right - region.left), (float)(region.bottom - region.top));
    dc_->PushAxisAlignedClip(D2D1::RectF((float)region.left, (float)region.top, (float)region.right, (float)region.bottom),
                             D2D1_ANTIALIAS_MODE_ALIASED);
    dc_->DrawImage(result.Get(), D2D1::Point2F((float)region.left, (float)region.top), whole, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR,
                   D2D1_COMPOSITE_MODE_SOURCE_COPY);
    dc_->PopAxisAlignedClip();
}

void SkinView::PaintPanel(const Built &b, const skin::Panel &panel) {
    if (b.backdrop) {
        D2D1_MATRIX_3X2_F before;
        dc_->GetTransform(&before);
        dc_->SetTransform(b.turn * before);
        if (b.plate) dc_->FillRoundedRectangle(b.plateArea, b.backdrop.Get());  // over glass, its tint
        else dc_->FillEllipse(b.backdropArea, b.backdrop.Get());
        dc_->SetTransform(before);
    }
    if (b.under) dc_->DrawImage(b.under.Get(), b.at);
    // The text and the spectra each have shadow effects of their own. With elements drawn apart, the
    // text is the panel put together with them as they are now, whose shadows move with them.
    ID2D1Bitmap1 *text = b.apart.empty() || !b.assembled ? b.text.Get() : b.assembled.Get();
    for (size_t layer = 0; layer < 2; ++layer) {
        ID2D1Bitmap1 *image = layer ? b.live.Get() : text;
        if (!image) continue;
        for (size_t n = 0; n < panel.shadows.size() && n < kShadows && layer * kShadows + n < shadows_.size(); ++n) {
            const skin::Shadow &sh = panel.shadows[n];
            ID2D1Effect *effect = shadows_[layer * kShadows + n].Get();
            const D2D1_COLOR_F c = ColorOf(sh.color, sh.opacity);
            effect->SetInput(0, image);
            effect->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, std::max(0.5f, sh.blur * b.px));
            effect->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(c.r, c.g, c.b, c.a));
            dc_->DrawImage(effect, D2D1::Point2F(b.at.x + std::round(sh.x * b.px), b.at.y + std::round(sh.y * b.px)));
        }
    }
    // Its glows, over its shadows and behind what it draws.
    if (b.light) dc_->DrawImage(b.light.Get(), b.at);
    const float faded = panel.root ? std::clamp(panel.root->style.opacity, 0.0f, 1.0f) : 1.0f;
    for (ID2D1Image *image : {(ID2D1Image *)text, (ID2D1Image *)b.live.Get()}) parts::DrawGlows(dc_.Get(), image, panel.glows, b.px, faded, b.at);
    const bool pictures = !panel.glows.empty() && panel.root && parts::ShowsPicture(*panel.root);
    for (ID2D1Image *image : {(ID2D1Image *)text, (ID2D1Image *)b.live.Get()})
        if (image) parts::DrawGlowing(dc_.Get(), image, panel.glows, pictures, b.at);
}

namespace {

bool SameShadows(const std::vector<skin::Shadow> &a, const std::vector<skin::Shadow> &b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const skin::Shadow &x, const skin::Shadow &y) {
        return x.blur == y.blur && x.opacity == y.opacity && x.x == y.x && x.y == y.y && x.color == y.color;
    });
}

// How much GPU memory the images kept of panels at rest (SkinView::Built::Kept) may take in this
// process, every component's together: past it, a panel is drawn afresh each frame as it was before
// it had one. Room for every built-in component at size 6 on a 4K display; a theme of many large
// components does not double what its panels take.
constexpr size_t kKeptBytes = 128u << 20;
std::atomic<size_t> g_kept{0};

// Direct2D does not draw a panel's shadows -- blurs of its words -- quite the same wherever they fall
// on a surface: drawn at another place on it relative to a grid of a few pixels (4 or 8 on the
// graphics card measured), or with part of them cut off by its edges, a few of their pixels come out a
// level apart. So that an image kept of what a panel draws is what drawing it afresh onto the target
// gives, pixel for pixel, the image lies on the target's grid -- its top left on a whole multiple of
// kKeptGrid pixels of the target, which only takes up to that many more pixels -- and ends where the
// target does.
constexpr float kKeptGrid = 16.0f;

// The pixels of a target `target` large that an image kept of what reaches over `area` covers (above):
// with `atEdges`, only those on the target, `cut` saying whether that left out any of `area`.
D2D1_RECT_F KeptArea(const D2D1_RECT_F &area, D2D1_SIZE_U target, bool atEdges, bool *cut) {
    const float width = (float)target.width, height = (float)target.height;
    D2D1_RECT_F r = D2D1::RectF(std::floor(area.left / kKeptGrid) * kKeptGrid, std::floor(area.top / kKeptGrid) * kKeptGrid, std::ceil(area.right),
                                std::ceil(area.bottom));
    *cut = atEdges && (r.left < 0.0f || r.top < 0.0f || r.right > width || r.bottom > height);
    if (atEdges) r = D2D1::RectF(std::max(0.0f, r.left), std::max(0.0f, r.top), std::min(width, r.right), std::min(height, r.bottom));
    return r;
}

}  // namespace

bool SkinView::Lands(const Built::Kept &kept, const D2D1_MATRIX_3X2_F &move, D2D1_SIZE_U target) {
    if (!kept.bitmap || move._11 != 1.0f || move._22 != 1.0f || move._12 != 0.0f || move._21 != 0.0f) return false;
    if (move._31 == 0.0f && move._32 == 0.0f) return true;
    // Moved: where drawn afresh it would fall on the same place on the grid, nothing of it cut off
    // by the target's edges, there or where it was made.
    if (kept.cut || std::fmod(move._31, kKeptGrid) != 0.0f || std::fmod(move._32, kKeptGrid) != 0.0f) return false;
    const D2D1_SIZE_U size = kept.bitmap->GetPixelSize();
    const float left = kept.at.x + move._31, top = kept.at.y + move._32;
    return left >= 0.0f && top >= 0.0f && left + (float)size.width <= (float)target.width && top + (float)size.height <= (float)target.height;
}

bool SkinView::KeepImage(Built::Kept *kept, const D2D1_RECT_F &area, D2D1_SIZE_U target, bool atEdges, const std::function<void()> &paint) {
    *kept = Built::Kept{};
    bool cut = false;
    const D2D1_RECT_F on = KeptArea(area, target, atEdges, &cut);
    if (!(on.right - on.left >= 1.0f && on.bottom - on.top >= 1.0f && on.right - on.left <= 16384.0f && on.bottom - on.top <= 16384.0f))
        return false;
    const D2D1_POINT_2F at = D2D1::Point2F(on.left, on.top);
    const UINT32 width = (UINT32)(on.right - on.left), height = (UINT32)(on.bottom - on.top);
    const size_t bytes = (size_t)width * height * 4;
    if (g_kept + bytes > kKeptBytes) return false;
    const D2D1_BITMAP_PROPERTIES1 props =
        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap1> image;
    if (FAILED(dc_->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0, &props, &image))) return false;
    dc_->SetTarget(image.Get());
    dc_->BeginDraw();
    dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc_->SetTransform(D2D1::Matrix3x2F::Translation(-at.x, -at.y));
    paint();
    dc_->SetTransform(D2D1::IdentityMatrix());
    const HRESULT hr = dc_->EndDraw();
    dc_->SetTarget(nullptr);
    if (FAILED(hr)) return false;
    kept->bitmap = image;
    kept->at = at;
    kept->cut = cut;
    g_kept += bytes;
    kept->held = std::shared_ptr<void>(nullptr, [bytes](void *) { g_kept -= bytes; });
    return true;
}

void SkinView::Compose(Built &b, const skin::Panel &panel, D2D1_SIZE_U target, bool first) {
    if (b.composed.bitmap && SameShadows(b.composedShadows, panel.shadows) && b.composedGlows == panel.glows) return;
    b.reflected = Built::Kept{};  // made from the image this replaces
    // All it can touch: what AreaOf works out, and all Direct2D finds it draws (a shadow's blur now
    // and then reaches a pixel further than AreaOf allows for), so that the image leaves out nothing
    // a fresh drawing shows.
    D2D1_RECT_F area = AreaOf(b, panel);
    ComPtr<ID2D1CommandList> list;
    if (SUCCEEDED(dc_->CreateCommandList(&list))) {
        dc_->SetTarget(list.Get());
        dc_->BeginDraw();
        PaintPanel(b, panel);
        const bool recorded = SUCCEEDED(dc_->EndDraw());
        dc_->SetTarget(nullptr);
        D2D1_RECT_F drawn{};
        if (recorded && SUCCEEDED(list->Close()) && SUCCEEDED(dc_->GetImageLocalBounds(list.Get(), &drawn)) && drawn.right > drawn.left &&
            drawn.bottom > drawn.top)
            area = D2D1::RectF(std::min(area.left, drawn.left), std::min(area.top, drawn.top), std::max(area.right, drawn.right),
                               std::max(area.bottom, drawn.bottom));
    }
    // One drawn from its image from the first time (`first`) has nothing drawn afresh to be the same
    // as: the image holds all of it, past the target's edges as well, so that its reflection, drawn
    // from the image too, shows what lies past them. Any other one was drawn afresh the first time,
    // and its image is cut where the target cut that drawing.
    if (KeepImage(&b.composed, area, target, !first, [&] { PaintPanel(b, panel); })) b.composedShadows = panel.shadows, b.composedGlows = panel.glows;
}

size_t SkinView::ComposedBytes() const {
    size_t bytes = 0;
    for (const Slot &s : slots_)
        for (const Built &b : s.panels)
            for (const Built::Kept *k : {&b.composed, &b.reflected})
                if (k->bitmap) bytes += (size_t)k->bitmap->GetPixelSize().width * k->bitmap->GetPixelSize().height * 4;
    return bytes;
}

size_t SkinView::PanelBytes() const {
    size_t bytes = 0;
    for (const Slot &s : slots_)
        for (const Built &b : s.panels)
            for (ID2D1Bitmap1 *bitmap : {b.text.Get(), b.under.Get()})
                if (bitmap) bytes += (size_t)bitmap->GetPixelSize().width * bitmap->GetPixelSize().height * 4;
    return bytes;
}

size_t SkinView::LeftOut() const {
    size_t panels = 0;
    for (const Slot &s : slots_) panels += (size_t)std::count_if(s.panels.begin(), s.panels.end(), [](const Built &b) { return b.tooLarge; });
    return panels;
}

size_t SkinView::ApartBytes() const {
    size_t bytes = 0;
    auto add = [&](ID2D1Bitmap1 *bitmap) {
        if (bitmap) bytes += (size_t)bitmap->GetPixelSize().width * bitmap->GetPixelSize().height * 4;
    };
    for (const Slot &s : slots_)
        for (const Built &b : s.panels) {
            add(b.assembled.Get());
            for (const Built::Apart &a : b.apart) add(a.above.Get());
        }
    return bytes;
}

void SkinView::SetApart(bool apart) {
    if (apart == apart_) return;
    apart_ = apart;
    ++version_;  // built again either way
}

bool SkinView::Composited(const std::wstring &property) {
    return property == L"transform" || property == L"translate" || property == L"rotate" || property == L"scale" ||
           property == L"transform-origin" || property == L"opacity";
}

void SkinView::Assemble(Built &b, const std::vector<float> &poses) {
    if (b.assembled && poses == b.assembledAs) return;
    if (!b.assembled) {
        const D2D1_BITMAP_PROPERTIES1 props =
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(dc_->CreateBitmap(b.text->GetPixelSize(), nullptr, 0, &props, &b.assembled))) {
            b.assembled.Reset();
            return;
        }
    }
    dc_->SetTarget(b.assembled.Get());
    dc_->BeginDraw();
    dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc_->SetTransform(D2D1::IdentityMatrix());
    dc_->DrawImage(b.text.Get());
    for (size_t k = 0; k < b.apart.size() && (k + 1) * 7 <= poses.size(); ++k) {
        const Built::Apart &a = b.apart[k];
        const float *p = &poses[k * 7];
        // Replayed through its move from rest, as a group faded as CSS's opacity fades one.
        const float opacity = std::clamp(p[6], 0.0f, 1.0f);
        if (a.image && opacity > 0.0f) {
            if (opacity < 1.0f)
                dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), opacity),
                               nullptr);
            dc_->SetTransform(D2D1::Matrix3x2F(p[0], p[1], p[2], p[3], p[4], p[5]));
            dc_->DrawImage(a.image.Get());
            dc_->SetTransform(D2D1::IdentityMatrix());
            if (opacity < 1.0f) dc_->PopLayer();
        }
        if (a.above) dc_->DrawImage(a.above.Get());
    }
    const HRESULT hr = dc_->EndDraw();
    dc_->SetTarget(nullptr);
    if (FAILED(hr)) {
        ALOG(L"skin: could not put a panel together with its elements drawn apart (0x%08X)", hr);
        b.assembled.Reset();
        b.assembledAs.clear();
        return;
    }
    b.assembledAs = poses;
}

void SkinView::Reflect(ID2D1Bitmap1 *target, Built &b, const skin::Panel &panel, const D2D1_MATRIX_3X2_F &move, float shown, bool keep,
                       const std::function<void()> &paint, const Over &lay, SeenAs *through) {
    const skin::Reflection &r = panel.reflection;
    // Kept once it is as visible two frames running, so that a fade does not make an image each frame,
    // and from the panel's second drawing, so that a panel built again each frame does not either.
    keep = keep && shown == b.lastShown && b.draws >= 2;
    b.lastShown = shown;
    // Drawn from its image where that comes out as drawing it afresh would (Lands).
    const D2D1_SIZE_U size = target->GetPixelSize();
    const bool made = b.reflected.bitmap && b.reflectedAs == r && b.reflectedShown == shown;
    auto drawKept = [&](const D2D1_MATRIX_3X2_F &base) {
        dc_->SetTransform(move * base);
        dc_->DrawImage(b.reflected.bitmap.Get(), b.reflected.at);
    };
    if (keep && made && Lands(b.reflected, move, size)) return lay(drawKept);
    Mirror m;
    if (b.bounds.empty() ||
        !MirrorOf(r, b.bounds.front(), b.mirrored, b.turn, AreaOf(b, panel), b.px, &m))
        return;
    // Fading from its strength at the edge to nothing at `fade`, as (1 - d/fade)^1.6, which eases
    // into nothing rather than stopping: an opacity brush along d, in the reflection's frame.
    D2D1_GRADIENT_STOP stops[9];
    for (int i = 0; i < 9; ++i) {
        const float at = i / 8.0f;
        stops[i] = {at, D2D1::ColorF(1.0f, 1.0f, 1.0f, std::clamp(r.opacity * shown * std::pow(1.0f - at, 1.6f), 0.0f, 1.0f))};
    }
    ComPtr<ID2D1GradientStopCollection> collection;
    ComPtr<ID2D1LinearGradientBrush> fading;
    ComPtr<ID2D1CommandList> mirrored;
    if (FAILED(dc_->CreateGradientStopCollection(stops, 9, &collection)) ||
        FAILED(dc_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, m.fade)),
                                              collection.Get(), &fading)) ||
        FAILED(dc_->CreateCommandList(&mirrored)))
        return;
    // The panel drawn mirrored into a command list, cut to what lies inside the box up to `reach`.
    dc_->EndDraw();
    dc_->SetTarget(mirrored.Get());
    dc_->BeginDraw();
    dc_->SetTransform(D2D1::IdentityMatrix());
    dc_->PushLayer(D2D1::LayerParameters1(D2D1::RectF(m.uLow, 0.0f, m.uHigh, m.reach), nullptr,
                                          m.slanted ? D2D1_ANTIALIAS_MODE_PER_PRIMITIVE : D2D1_ANTIALIAS_MODE_ALIASED,
                                          D2D1::IdentityMatrix(), 1.0f, fading.Get()),
                   nullptr);
    dc_->SetTransform(m.into);
    paint();
    dc_->SetTransform(D2D1::IdentityMatrix());
    dc_->PopLayer();
    dc_->EndDraw();
    mirrored->Close();
    dc_->SetTarget(target);
    dc_->BeginDraw();

    // Folded about the edge, in perspective, from an eye in front of the middle of the edge; slanted;
    // then softened.
    D2D1_MATRIX_3X2_F place = m.skew != 0.0f ? m.Skewed() * m.out : m.out;
    ComPtr<ID2D1Image> image = mirrored;
    if (m.laid) {
        tilt::Projection lies = m.Laid();
        if (through && m.blur <= 0.0f) {
            lies = lies.Then({m.out._11, m.out._21, m.out._31, m.out._12, m.out._22, m.out._32, 0, 0, 1}).Then(through->seen);
            place = D2D1::IdentityMatrix(), through->done = true;
        }
        if (const ComPtr<ID2D1Image> laid = Seen(image.Get(), lies)) image = laid;
    } else if (r.angle != 0.0f) {
        ComPtr<ID2D1Effect> fold;
        if (SUCCEEDED(dc_->CreateEffect(CLSID_D2D13DPerspectiveTransform, &fold))) {
            fold->SetInput(0, image.Get());
            fold->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_INTERPOLATION_MODE, D2D1_3DPERSPECTIVETRANSFORM_INTERPOLATION_MODE_LINEAR);
            fold->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_DEPTH, m.depth);
            fold->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_PERSPECTIVE_ORIGIN, D2D1::Vector2F(m.length / 2.0f, 0.0f));
            fold->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_ROTATION_ORIGIN, D2D1::Vector3F(m.length / 2.0f, 0.0f, 0.0f));
            fold->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_ROTATION, D2D1::Vector3F(kFoldSign * r.angle, 0.0f, 0.0f));
            ComPtr<ID2D1Image> folded;
            fold->GetOutput(&folded);
            image = folded;
        }
    }
    if (m.blur > 0.0f) {
        // Slanted before it is softened, so that it is as soft in every direction.
        ComPtr<ID2D1Effect> slant;
        if (m.skew != 0.0f && SUCCEEDED(dc_->CreateEffect(CLSID_D2D12DAffineTransform, &slant))) {
            slant->SetInput(0, image.Get());
            slant->SetValue(D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE, D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_LINEAR);
            slant->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, m.Skewed());
            ComPtr<ID2D1Image> slanted;
            slant->GetOutput(&slanted);
            image = slanted;
            place = m.out;
        }
        ComPtr<ID2D1Effect> blur;
        if (SUCCEEDED(dc_->CreateEffect(CLSID_D2D1GaussianBlur, &blur))) {
            blur->SetInput(0, image.Get());
            blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, m.blur);
            blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_SOFT);
            ComPtr<ID2D1Image> soft;
            blur->GetOutput(&soft);
            image = soft;
        }
    }
    // Kept from now on: drawn as it would be onto the target, onto an image of its own on the same
    // place on the target's grid and cut where the target cuts it (KeepImage), which is drawn instead.
    if (keep && !made) {
        D2D1_RECT_F bounds{};
        dc_->SetTransform(place);
        dc_->GetImageWorldBounds(image.Get(), &bounds);
        dc_->SetTransform(D2D1::IdentityMatrix());
        dc_->EndDraw();
        const bool stored = KeepImage(&b.reflected, bounds, size, true, [&] {
            D2D1_MATRIX_3X2_F there;
            dc_->GetTransform(&there);
            dc_->SetTransform(place * there);
            dc_->DrawImage(image.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
        });
        dc_->SetTarget(target);
        dc_->BeginDraw();
        if (stored) {
            b.reflectedAs = r;
            b.reflectedShown = shown;
        }
        if (stored && Lands(b.reflected, move, size)) return lay(drawKept);
    }
    lay([&](const D2D1_MATRIX_3X2_F &base) {
        dc_->SetTransform(place * move * base);
        dc_->DrawImage(image.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
    });
}

void SkinView::Tilt(Built &b, const skin::Panel &panel, float width, float height) const {
    if (b.bounds.empty()) return;
    const Bound &own = b.bounds.front();
    const D2D1_RECT_F &f = own.frame;
    const tilt::Point middle{(f.left + f.right) / 2.0, (f.top + f.bottom) / 2.0};
    // The point its anchor holds, turned with the panel about its middle.
    const double turn = own.rotate * 3.14159265358979323846 / 180.0;
    const double x = own.holdX[panel.anchor % 3] - middle.x, y = own.holdY[panel.anchor / 3] - middle.y;
    const tilt::Point held{middle.x + x * std::cos(turn) - y * std::sin(turn), middle.y + x * std::sin(turn) + y * std::cos(turn)};
    // Its box, and as far as its reflection goes, where that is not laid by its own corners.
    D2D1_RECT_F reaches = own.rect;
    Mirror m;
    if (!panel.plane && MirrorOf(panel.reflection, own, b.mirrored, b.turn, reaches, b.px, &m)) {
        const D2D1_RECT_F r = MirrorArea(panel.reflection, m);
        reaches = D2D1::RectF(std::min(reaches.left, r.left), std::min(reaches.top, r.top), std::max(reaches.right, r.right), std::max(reaches.bottom, r.bottom));
    }
    const tilt::Box box{reaches.left, reaches.top, reaches.right, reaches.bottom};
    b.view = (panel.plane ? tilt::Of(*panel.plane, b.px, middle, held, box)
                          : tilt::Of(panel.rotateX, panel.rotateY, panel.perspective, b.px, middle, held, box))
                 .Scaled(1.0 / b.dense);
    // Kept on the display, by all it covers as it is seen, as one that is not tilted is.
    const tilt::Projection shrunk = tilt::Projection::Scale(1.0 / b.dense);
    const D2D1_RECT_F covers = SeenBox(own, shrunk.Then(b.view.On()));
    b.view.shift.x += PanelShift(covers.left, covers.right, width, true);
    b.view.shift.y += PanelShift(covers.top, covers.bottom, height, true);
    b.tilt = shrunk.Then(b.view.On());
}

ComPtr<ID2D1Image> SkinView::Seen(ID2D1Image *flat, const tilt::Projection &p) const {
    ComPtr<ID2D1Effect> effect;
    if (!flat || FAILED(dc_->CreateEffect(CLSID_D2D13DTransform, &effect))) return nullptr;
    effect->SetInput(0, flat);
    // Of the modes there are, the one whose words come closest to the same drawn far larger.
    effect->SetValue(D2D1_3DTRANSFORM_PROP_INTERPOLATION_MODE, D2D1_3DTRANSFORM_INTERPOLATION_MODE_MULTI_SAMPLE_LINEAR);
    effect->SetValue(D2D1_3DTRANSFORM_PROP_BORDER_MODE, D2D1_BORDER_MODE_SOFT);
    effect->SetValue(D2D1_3DTRANSFORM_PROP_TRANSFORM_MATRIX,
                     D2D1::Matrix4x4F((float)p.a, (float)p.d, 0, (float)p.g, (float)p.b, (float)p.e, 0, (float)p.h, 0, 0, 1, 0, (float)p.c, (float)p.f, 0, (float)p.i));
    ComPtr<ID2D1Image> out;
    effect->GetOutput(&out);
    return out;
}

void SkinView::See(Built &b, const skin::Panel &panel, D2D1_SIZE_U target) {
    const std::array<float, 3> as{panel.rotateX, panel.rotateY, panel.perspective};
    const bool still = b.seen && b.tiltedAs == as && b.planeAs == panel.plane && !b.live && b.apart.empty() && SameShadows(b.composedShadows, panel.shadows) && b.composedGlows == panel.glows;
    if (!still) {
        b.seen.Reset(), b.flat.Reset();
        b.composed = b.reflected = Built::Kept{};
        b.draws = std::min(b.draws, 1u);
        Tilt(b, panel, (float)target.width, (float)target.height);
        ComPtr<ID2D1CommandList> list;
        if (FAILED(dc_->CreateCommandList(&list))) return;
        dc_->SetTarget(list.Get());
        dc_->BeginDraw();
        dc_->SetTransform(D2D1::IdentityMatrix());
        PaintPanel(b, panel);
        const bool recorded = SUCCEEDED(dc_->EndDraw());
        dc_->SetTarget(nullptr);
        if (!recorded || FAILED(list->Close())) return;
        b.flat = list;
        b.seen = Seen(list.Get(), b.tilt);
        b.tiltedAs = as;
        b.planeAs = panel.plane;
        b.composedShadows = panel.shadows;
        b.composedGlows = panel.glows;
    }
    // Once it has stayed as it is for two frames, an image of it, as of one that is not tilted.
    if (b.draws < 2 || b.live || !b.apart.empty() || b.composed.bitmap || !b.seen) return;
    KeepImage(&b.composed, SeenBox(AreaOf(b, panel), b.tilt), target, true, [&] { dc_->DrawImage(b.seen.Get(), D2D1_INTERPOLATION_MODE_LINEAR); });
}

void SkinView::ReflectTilted(ID2D1Bitmap1 *target, Built &b, const skin::Panel &panel, const D2D1_MATRIX_3X2_F &move, float shown, const Over &lay) {
    if (!b.flat) return;
    const bool keep = b.composed.bitmap && shown == b.lastShown;
    b.lastShown = shown;
    auto image = [&](ID2D1Image *drawn, D2D1_POINT_2F at) {
        lay([&, drawn, at](const D2D1_MATRIX_3X2_F &base) {
            dc_->SetTransform(move * base);
            dc_->DrawImage(drawn, at, D2D1_INTERPOLATION_MODE_LINEAR);
        });
    };
    if (b.reflected.bitmap && b.reflectedAs == panel.reflection && b.reflectedShown == shown) return image(b.reflected.bitmap.Get(), b.reflected.at);
    // Drawn flat as any panel's, from the panel painted flat, then seen as the panel is.
    SeenAs through{b.tilt};
    Reflect(target, b, panel, D2D1::IdentityMatrix(), shown, false, [&] { dc_->DrawImage(b.flat.Get()); },
            [&](const std::function<void(const D2D1_MATRIX_3X2_F &)> &draw) {
                ComPtr<ID2D1CommandList> list;
                if (FAILED(dc_->CreateCommandList(&list))) return;
                dc_->EndDraw();
                dc_->SetTarget(list.Get());
                dc_->BeginDraw();
                draw(D2D1::IdentityMatrix());
                dc_->SetTransform(D2D1::IdentityMatrix());
                dc_->EndDraw();
                ComPtr<ID2D1Image> seen;
                if (SUCCEEDED(list->Close())) seen = through.done ? ComPtr<ID2D1Image>(list) : Seen(list.Get(), b.tilt);
                Mirror m;
                if (seen && keep && MirrorOf(panel.reflection, b.bounds.front(), b.mirrored, b.turn, AreaOf(b, panel), b.px, &m) &&
                    KeepImage(&b.reflected, SeenBox(MirrorArea(panel.reflection, m), b.tilt), target->GetPixelSize(), true,
                              [&] { dc_->DrawImage(seen.Get(), D2D1_INTERPOLATION_MODE_LINEAR); }))
                    b.reflectedAs = panel.reflection, b.reflectedShown = shown;
                dc_->SetTarget(target);
                dc_->BeginDraw();
                if (seen) image(seen.Get(), D2D1::Point2F());
            }, &through);
}

bool SkinView::Draw(ID2D1Bitmap1 *target, UINT width, UINT height, size_t slot, float opacity) {
    if (!dc_) return false;
    const double now = Now();
    Animate(now);
    if (slot >= slots_.size()) slots_.resize(slot + 1);
    Slot &s = slots_[slot];
    const bool all = s.version != version_ || s.width != width || s.height != height || s.panels.size() != drawn_.panels.size();
    if (all) s.panels.assign(drawn_.panels.size(), Built{});
    for (size_t i = 0; i < drawn_.panels.size(); ++i) {
        if (!all && !Stale(s.panels[i], i)) continue;
        if (!Build(s.panels[i], i, width, height)) {
            ALOG(L"skin: could not lay panel %zu out", i);
            s.panels[i] = Built{};
            s.panels[i].source = drawn_.panels[i];
            if (i < words_.size()) s.panels[i].words = words_[i];
        }
    }
    s.version = version_;
    s.width = width;
    s.height = height;
    // The spectra's bands as they are now, and words scrolling round, each panel's into its own
    // bitmap, so that the panel's shadows and its way in apply to them as to its text.
    for (size_t i = 0; i < s.panels.size(); ++i) {
        const Built &b = s.panels[i];
        if (!b.live) continue;
        if (b.light) dc_->SetTarget(b.light.Get());
        else dc_->SetTarget(b.live.Get());
        dc_->BeginDraw();
        if (b.light) {
            dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
            dc_->SetTarget(b.live.Get());
        }
        dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
        for (const Built::Spectrum &place : b.spectra) {
            const skin::Text &text = place.own ? *place.own : drawn_.panels[i].lines[place.line].texts[place.text];
            auto draw = [&] {
                dc_->SetTransform(place.world);
                DrawSpectrum(place, text, b.px);
                dc_->SetTransform(D2D1::IdentityMatrix());
            };
            ComPtr<ID2D1CommandList> list;
            if (!b.light || place.glows.empty() || FAILED(dc_->CreateCommandList(&list))) {
                draw();
                continue;
            }
            dc_->SetTarget(list.Get());
            draw();
            dc_->SetTarget(b.light.Get());
            if (FAILED(list->Close())) continue;
            parts::DrawGlows(dc_.Get(), list.Get(), place.glows, b.px, OpacityOf(text, spectra_[place.audio].bands));
            dc_->SetTarget(b.live.Get());
            parts::DrawGlowing(dc_.Get(), list.Get(), place.glows, false);
        }
        dc_->SetTarget(b.live.Get());
        for (const Built::Ticker &t : b.tickers) {
            // Round and round, with a pause where the words begin and a gap before they come again.
            const float gap = std::max(1.0f, 1.5f * b.px), pause = 1.5f;
            const double cycle = (t.width + gap) / std::max(1.0f, t.speed) + pause;
            const double into = std::fmod(now, cycle);
            const float offset = into < pause ? 0.0f : (float)((into - pause) * t.speed);
            if (t.clip) dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), t.clip.Get()), nullptr);
            else dc_->PushAxisAlignedClip(t.box, D2D1_ANTIALIAS_MODE_ALIASED);
            if (t.paint) {
                t.paint(-offset);
                t.paint(-offset + t.width + gap);
            } else {
                dc_->DrawTextLayout(D2D1::Point2F(t.box.left - offset, t.box.top), t.layout.Get(), t.brush.Get());
                dc_->DrawTextLayout(D2D1::Point2F(t.box.left - offset + t.width + gap, t.box.top), t.layout.Get(), t.brush.Get());
            }
            if (t.clip) dc_->PopLayer();
            else dc_->PopAxisAlignedClip();
        }
        for (Built::Movie &m : s.panels[i].movies) {
            const Frameset *set = Frames(m.asset);
            if (!set || set->frames.empty()) continue;
            // A segment begins when it is first drawn, and again whenever the element plays another.
            if (!m.text.live.key.empty() && (!m.text.segment.empty() || !m.text.loop)) {
                const auto p = playing_.find(m.text.live.key);
                if (p == playing_.end() || p->second.segment != m.text.segment || p->second.loop != m.text.loop)
                    playing_[m.text.live.key] = Playback{m.text.segment, m.text.loop, now};
            }
            m.shown = MovieFrame(m.text, *set, now);
            const skin::Text &t = m.text;
            dc_->SetTransform(m.world);
            const Turned turned(dc_.Get(), TurnOf(t.live, m.box, b.px));
            PaintImage(dc_.Get(), set->frames[std::min(m.shown, set->frames.size() - 1)].Get(), m.box, t.radius * b.px,
                       t.opacity * t.live.fade, t.fit, t.ellipse);
        }
        dc_->SetTransform(D2D1::IdentityMatrix());
        if (FAILED(dc_->EndDraw())) ALOG(L"skin: could not draw the moving parts of panel %zu", i);
    }
    // Elements drawn apart from their panels put in where they are now (Built::Apart). Once one has
    // moved, the image kept of the panel is of another moment: it is let go, and made again only
    // once they have stayed where they are for two frames.
    for (size_t i = 0; i < s.panels.size() && i < drawn_.panels.size(); ++i) {
        Built &b = s.panels[i];
        if (b.apart.empty()) continue;
        std::vector<float> poses;
        if (!Poses(b, drawn_.panels[i], &poses)) {
            ALOG(L"skin: an element of panel %zu drawn apart is gone", i);
            continue;
        }
        if (poses != b.assembledAs) {
            b.draws = 0;
            b.composed = Built::Kept{};
            b.reflected = Built::Kept{};
        }
        Assemble(b, poses);
    }
    // A panel drawn a second time without having been built again (or with its elements drawn apart
    // where they were), and without moving parts, is drawn from an image of it from now on
    // (Built::composed). One with a reflection has its image made the first time: its reflection is
    // drawn from what the panel is drawn from, and a reflection drawn from the panel painted afresh
    // comes out a level apart here and there from one drawn from its image. That costs it an image
    // for each frame its elements drawn apart move, in place of painting it twice.
    for (size_t i = 0; i < s.panels.size() && i < drawn_.panels.size(); ++i) {
        Built &b = s.panels[i];
        if (b.draws < 2) ++b.draws;
        if (b.tilted) {
            if (b.text) See(b, drawn_.panels[i], target->GetPixelSize());
            continue;
        }
        const bool reflected = drawn_.panels[i].reflection.edge != skin::Edge::None;
        if (b.text && !b.live && (b.draws >= 2 || reflected)) Compose(b, drawn_.panels[i], target->GetPixelSize(), reflected);
    }
    // A panel whose effects need a picture larger than the graphics card makes fails what is drawn with it,
    // and Direct2D says which by its tag. That one is left out until it is built again, and the others are
    // drawn: the ones after it go on from there.
    dc_->SetTarget(target);
    HRESULT hr = S_OK;
    for (size_t first = 0; first <= s.panels.size();) {
        dc_->BeginDraw();
        for (size_t i = first; i < s.panels.size(); ++i) {
            if (!s.panels[i].text || s.panels[i].tooLarge) continue;
            dc_->SetTags(i + 1, 0);
            Composite(target, s.panels[i], i, opacity);
            // One that may fail is not to take what was drawn before it along.
            if (s.panels[i].draws < 2) dc_->Flush();
        }
        D2D1_TAG failed = 0;
        hr = dc_->EndDraw(&failed);
        dc_->SetTags(0, 0);
        if (hr != D2DERR_INTERMEDIATE_TOO_LARGE || failed <= first || failed > s.panels.size()) break;
        ALOG(L"skin: panel %zu takes a larger picture than the graphics card makes -- left out", (size_t)failed - 1);
        s.panels[(size_t)failed - 1].tooLarge = true;
        hr = S_OK;
        first = (size_t)failed;
    }
    dc_->SetTarget(nullptr);
    return SUCCEEDED(hr);
}

}  // namespace animelogon
