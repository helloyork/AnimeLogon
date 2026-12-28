// Format 2's motion and finer drawing, written with HTML elements and CSS: boxes placed and turned,
// SVG paths, image fits, words wrapped, outlined and glowing, glass and blending; and what moves on
// its own -- CSS transitions and keyframe animations, ways in and out, numbers counting, scrolling
// words -- drawn on a clock the test sets; and the parts of a component that act: buttons, sliders,
// sounds, keys, the settings tree, reflections and text effects.
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <string>

#include "animelogon/alcrender.h"
#include "animelogon/alctext.h"
#include "animelogon/componentimages.h"
#include "animelogon/components.h"
#include "animelogon/image.h"
#include "animelogon/skinpreview.h"
#include "animelogon/settings.h"
#include "animelogon/skinview.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/tilt.h"
#include "boxes.h"
#include "check.h"

using namespace animelogon;
using Microsoft::WRL::ComPtr;

namespace {

const std::wstring kMeta = L"<meta format=\"2\" name=\"Test\"/>\n";
const RegionalFormat kUs{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};

std::shared_ptr<const alc::Component> Compile(const std::wstring &markup, std::wstring *error = nullptr) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(kMeta + markup), c.get(), &why)) {
        if (error) *error = why;
        else std::printf("  %ls\n", why.c_str());
        return nullptr;
    }
    return c;
}

bool Fails(const std::wstring &markup, const std::wstring &part) {
    std::wstring error;
    if (Compile(markup, &error)) return false;
    if (error.find(part) == std::wstring::npos) std::printf("  unexpected error: %ls\n", error.c_str());
    return error.find(part) != std::wstring::npos;
}

SYSTEMTIME Friday() {
    SYSTEMTIME t{};
    t.wYear = 2026, t.wMonth = 11, t.wDay = 27, t.wDayOfWeek = 5, t.wHour = 21, t.wMinute = 5, t.wSecond = 30;
    return t;
}

alc::Moment At(const data::Snapshot *data = nullptr) {
    alc::Moment m;
    m.local = Friday();
    m.data = data;
    m.format = kUs;
    m.locked = true;
    return m;
}

skin::Resolved Render(const std::wstring &markup, const data::Snapshot *data = nullptr) {
    const auto c = Compile(markup);
    return c ? alc::Instance(c, {}).Render(At(data)) : skin::Resolved{};
}

data::Snapshot Battery(int percent) {
    data::Snapshot s;
    s.battery.state = data::BatteryState::Discharging;
    s.battery.percent = percent;
    return s;
}

// A SkinView drawing onto a black picture of its own, on a clock the test turns.
class Canvas {
public:
    static constexpr UINT kWidth = 640, kHeight = 360;
    double clock = 0.0;
    SkinView view;
    // Premultiplied, cleared to nothing: as the lock screen draws components over what it shows
    // with their coverage; otherwise opaque, cleared to black. Set before the first Ready.
    bool coverage = false;

    bool Ready() {
        if (target_) return true;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<ID2D1Factory1> factory;
        ComPtr<ID2D1Device> d2d;
        const D2D1_FACTORY_OPTIONS options{};
        for (D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
            if (SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                            device_.ReleaseAndGetAddressOf(), nullptr, context_.ReleaseAndGetAddressOf())))
                break;
        if (!device_ || FAILED(device_.As(&dxgi)) ||
            FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                                     reinterpret_cast<void **>(factory.GetAddressOf()))) ||
            FAILED(factory->CreateDevice(dxgi.Get(), &d2d)) || !view.Init(d2d.Get()))
            return false;
        // WARP, or the Basic Render Driver a computer without a graphics card (a hosted runner) is
        // given for hardware.
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIAdapter1> adapter1;
        DXGI_ADAPTER_DESC1 description{};
        software_ = SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&adapter1)) && SUCCEEDED(adapter1->GetDesc1(&description)) &&
                    ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || (description.VendorId == 0x1414 && description.DeviceId == 0x8c));
        view.SetClock([this] { return clock; });
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = kWidth, desc.Height = kHeight, desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<IDXGISurface> surface;
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, coverage ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture_)) || FAILED(texture_.As(&surface)) ||
            FAILED(view.context()->CreateBitmapFromDxgiSurface(surface.Get(), &props, &target_)))
            return false;
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, &staging_));
    }

    // Whether it draws on the processor rather than a graphics card (once Ready).
    bool Software() const { return software_; }

    // Shows `markup` with the battery at `percent`, and the placement's `values`.
    bool Show(const std::wstring &markup, int percent = 50, std::shared_ptr<const alc::Images> images = nullptr,
              const std::map<std::wstring, std::wstring> &values = {}) {
        const auto c = Compile(markup);
        if (!c || !Ready()) return false;
        view.SetData(Battery(percent));
        view.Set(std::make_shared<alc::Instance>(c, values, images), ClockStyle{}, kUs);
        view.Tick(Friday(), 1);
        return true;
    }

    void SetBattery(int percent) {
        view.SetData(Battery(percent));
        view.Tick(Friday(), 1);
    }

    // The picture at the clock's time, B G R A, black where nothing is drawn: of a display `width` by
    // `height` (the picture's own size unless said), drawn from its top left.
    std::vector<uint8_t> Draw(UINT width = kWidth, UINT height = kHeight) {
        std::vector<uint8_t> out;
        ID2D1DeviceContext *dc = view.context();
        dc->SetTarget(target_.Get());
        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(0, 0, 0, coverage ? 0.0f : 1.0f));
        dc->EndDraw();
        dc->SetTarget(nullptr);
        if (!view.Draw(target_.Get(), width, height, 0)) return out;
        context_->CopyResource(staging_.Get(), texture_.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &map))) return out;
        out.resize((size_t)kWidth * kHeight * 4);
        for (UINT y = 0; y < kHeight; ++y)
            memcpy(out.data() + (size_t)y * kWidth * 4, (const uint8_t *)map.pData + (size_t)y * map.RowPitch, (size_t)kWidth * 4);
        context_->Unmap(staging_.Get(), 0);
        return out;
    }

    // The brightest red anywhere in the picture.
    static int Reddest(const std::vector<uint8_t> &px) {
        int most = 0;
        for (size_t i = 0; i + 3 < px.size(); i += 4) most = std::max(most, (int)px[i + 2]);
        return most;
    }

    D2D1_RECT_F BoundOf(const std::wstring &key) {
        for (const SkinView::Bound &b : view.Bounds(0))
            if (b.key == key) return b.rect;
        return D2D1::RectF();
    }

    // The first box of `tag` in what was last drawn, as it was drawn (eased, animated).
    const skin::Box *Drawn(const std::wstring &tag) { return boxes::First(view.Drawn(), tag); }

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11Texture2D> texture_, staging_;
    ComPtr<ID2D1Bitmap1> target_;
    bool software_ = false;
};

// The pixels of a picture that `match` takes: how many, and the box round them.
struct Spot {
    int count = 0;
    int left = INT_MAX, right = -1, top = INT_MAX, bottom = -1;
    int Width() const { return count ? right - left + 1 : 0; }
    int Height() const { return count ? bottom - top + 1 : 0; }
};
Spot Where(const std::vector<uint8_t> &px, const std::function<bool(int b, int g, int r)> &match, UINT width = Canvas::kWidth) {
    Spot s;
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        if (!match(px[i], px[i + 1], px[i + 2])) continue;
        const int x = (int)((i / 4) % width), y = (int)((i / 4) / width);
        ++s.count;
        s.left = std::min(s.left, x), s.right = std::max(s.right, x), s.top = std::min(s.top, y), s.bottom = std::max(s.bottom, y);
    }
    return s;
}
bool Red(int b, int g, int r) { return r > 200 && g < 60 && b < 60; }
bool Green(int b, int g, int r) { return g > 200 && r < 60 && b < 60; }
bool Blue(int b, int g, int r) { return b > 200 && r < 60 && g < 60; }

bool Near(float a, float b, float within) { return std::fabs(a - b) <= within; }

}  // namespace

TEST(alcmotion_paths_read_as_svg_writes_them) {
    std::vector<skin::PathStep> s;
    CHECK(skin::ParsePath(L"M0 0 L10 0 l0 10 H0 v-5 Z", &s) && s.size() == 6);
    CHECK(s[2].kind == skin::PathStep::Kind::Line && s[2].x[0] == 10 && s[2].y[0] == 10);
    CHECK(s[3].x[0] == 0 && s[3].y[0] == 10 && s[4].y[0] == 5 && s[5].kind == skin::PathStep::Kind::Close);
    // Numbers after a move are lines; numbers may run together.
    CHECK(skin::ParsePath(L"M1,2 3,4-5-6", &s) && s.size() == 3 && s[2].x[0] == -5 && s[2].y[0] == -6);
    // A quadratic as the cubic that draws it, a smooth curve mirroring the one before.
    CHECK(skin::ParsePath(L"M0 0 Q 10 10 20 0 T 40 0", &s) && s.size() == 3 && s[1].kind == skin::PathStep::Kind::Cubic);
    CHECK(Near(s[1].x[0], 20.0f / 3, 1e-3f) && Near(s[1].y[0], 20.0f / 3, 1e-3f) && s[2].x[2] == 40);
    CHECK(skin::ParsePath(L"M0 0 C 0 10 10 10 10 0 S 20 -10 20 0", &s) && s.size() == 3 && s[2].x[0] == 10 && s[2].y[0] == -10);
    // An arc ends where it says, in curves of at most a quarter turn.
    CHECK(skin::ParsePath(L"M0 10 A 10 10 0 1 1 20 10", &s) && s.size() == 3 && s.back().x[2] == 20 && s.back().y[2] == 10);
    CHECK(skin::ParsePath(L"M10 0 a10 10 0 0 0 0 20", &s) && s.back().kind == skin::PathStep::Kind::Cubic &&
          s.back().x[2] == 10 && s.back().y[2] == 20);
    CHECK(!skin::ParsePath(L"L0 0", &s));     // starts with a move
    CHECK(!skin::ParsePath(L"M0", &s));       // half a point
    CHECK(!skin::ParsePath(L"M0 0 X1", &s));  // no such command
    CHECK(!skin::ParsePath(L"", &s));
    CHECK(!skin::ParsePath(L"M0 0 A 1 1 0 2 0 1 1", &s));  // a flag is 0 or 1
}

TEST(alcmotion_markup_checks_what_moves) {
    CHECK(Compile(L"<div><span style=\"display: inline-block; rotate: 10deg; scale: 1.5; translate: 0.2em -0.1em; transform-origin: left bottom\">a</span></div>") != nullptr);
    CHECK(Compile(L"<div><div style=\"position: relative; width: 4em; height: 4em\"><svg viewBox=\"0 0 1 1\" style=\"position: absolute; left: 2em; top: 2em\">"
                  L"<defs><linearGradient id=\"g\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\"><stop offset=\"0%\" stop-color=\"#FF0000\"/>"
                  L"<stop offset=\"100%\" stop-color=\"#0000FF\"/></linearGradient></defs>"
                  L"<path d=\"M0 0 L1 1 Z\" fill=\"url(#g)\" stroke-dasharray=\"0.1 0.05\"/></svg></div></div>") != nullptr);
    CHECK(Compile(L"<div style=\"mix-blend-mode: multiply; background: rgba(0, 0, 0, 0.2); backdrop-filter: blur(0.15em)\">"
                  L"<p style=\"max-width: 8em; line-clamp: 3; -webkit-text-stroke: 0.05em #000000; text-shadow: 0 0 0.2em #FFFFFF\">a</p>"
                  L"<p style=\"max-width: 8em; white-space: nowrap; overflow: hidden; text-overflow: -al-marquee; -al-marquee-speed: 3em\">b</p>"
                  L"<img src=\"assets/a.png\" style=\"object-fit: cover; border-radius: 50%\"/></div>") != nullptr);
    CHECK(Fails(L"<div><svg><path d=\"Q1\"/></svg></div>", L"d is SVG path data that does not read"));
    CHECK(Fails(L"<div><svg viewBox=\"0 0 0 1\"></svg></div>", L"is not a value for viewBox"));
    CHECK(Fails(L"<div style=\"display: grid\">a</div>", L"grid is not supported yet"));
    // A keyframe animation is the sheet's: @keyframes, and animation on the element.
    CHECK(Compile(L"<div><p class=\"a\">a</p></div><style>.a { animation: pulse 2s linear infinite alternate }"
                  L" @keyframes pulse { 0% { opacity: 0 } 50% { opacity: 1 } 100% { opacity: 0.5 } }</style>") != nullptr);
    // Ways in and out are fade, rise or zoom, with their seconds in a table.
    CHECK(Compile(L"<div transition:fade><p in:rise={{ duration = 0.5 }} out:zoom>a</p></div>") != nullptr);
    CHECK(Fails(L"<div transition:slide>a</div>", L"fade, rise or zoom"));
    CHECK(Fails(L"<div in:fade=\"0.3\">a</div>", L"{{ duration"));
    CHECK(Fails(L"<div><sound src=\"assets/a.wav\" transition:fade/></div>", L"a <sound> has no directives"));
}

TEST(alcmotion_evaluation_keeps_elements_apart_and_says_what_moves) {
    data::Snapshot s = Battery(40);
    const skin::Resolved r = Render(
        L"<div transition:fade={{ duration = 0.8, delay = 0.1 }}>"
        L"{#each {1, 2} as n}<p in:rise>{n}</p>{/each}"
        L"<p>{tween(Battery.percent, 1)}</p></div>",
        &s);
    CHECK(r.panels.size() == 1 && r.panels[0].root);
    if (r.panels.size() != 1 || !r.panels[0].root) return;
    const skin::Box &root = *r.panels[0].root;
    CHECK(root.live.key == L"e1" && root.live.in.kind == skin::Enter::Fade && root.live.out.kind == skin::Enter::Fade);
    CHECK(Near(root.live.in.duration, 0.8f, 1e-6f) && Near(root.live.in.delay, 0.1f, 1e-6f));
    // Each time round its own key.
    const std::vector<const skin::Box *> rows = boxes::All(r, L"p");
    CHECK(rows.size() == 3);
    if (rows.size() != 3) return;
    CHECK(rows[0]->live.key == L"e2/1" && rows[1]->live.key == L"e2/2");
    CHECK(rows[0]->live.in.kind == skin::Enter::Rise && rows[0]->live.out.kind == skin::Enter::None);
    // A number written as the words counts its way to new values.
    const skin::Box *count = nullptr;
    for (const skin::Box &c : rows[2]->children)
        if (c.kind == skin::Box::Kind::Text) count = &c;
    CHECK(count && count->counts && count->number == 40.0 && count->decimals == 0);
}

TEST(alcmotion_styles_ease_toward_new_values) {
    Canvas c;
    // A CSS transition: the width the battery sets eases there over a second.
    CHECK(c.Show(L"<div anchor=\"center\" size=\"20\"><div class=\"b\" style:width={(Battery.level or 0) * 4 .. 'em'}></div></div>"
                 L"<style>.b { height: 1em; background: #FF0000; transition: width 1s linear }</style>",
                 25));
    const float em = Canvas::kHeight * 0.2f;
    auto width = [&] { return (float)Where(c.Draw(), Red).Width(); };
    CHECK(Near(width(), em, 2.0f));  // first drawn where it is, not eased in
    CHECK(!c.view.Animating());
    c.SetBattery(75);
    CHECK(Near(width(), em, 2.0f) && c.view.Animating());  // on its way
    c.clock = 0.5;
    CHECK(Near(width(), 2 * em, 2.0f));
    c.clock = 1.0;
    CHECK(Near(width(), 3 * em, 2.0f) && !c.view.Animating());

    // A number written as the words counts its way there, easing out.
    CHECK(c.Show(L"<div anchor=\"center\"><p>{tween(Battery.percent, 1)}</p></div>", 20));
    c.clock = 20.0;
    c.Draw();
    c.SetBattery(60);
    c.clock = 20.5;
    c.Draw();
    CHECK(boxes::Words(c.view.Drawn()) == L"55");  // 20 + 40 * 0.875
    c.clock = 21.5;
    c.Draw();
    CHECK(boxes::Words(c.view.Drawn()) == L"60");
}

TEST(alcmotion_transitions_bring_elements_in_and_take_them_out) {
    Canvas c;
    const std::wstring markup = L"{#if Battery.percent > 50}<div anchor=\"center\" size=\"20\" transition:fade={{ duration = 1 }}>"
                                L"<div style=\"width: 2em; height: 2em; background: #FF0000\"></div></div>{/if}";
    CHECK(c.Show(markup, 75));
    CHECK(Canvas::Reddest(c.Draw()) == 255);  // there from the first, without its way in
    c.SetBattery(25);                        // hidden: goes out over a second
    CHECK(Canvas::Reddest(c.Draw()) == 255 && c.view.Animating());
    c.clock = 0.5;
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 128.0f, 8.0f));
    c.clock = 1.0;
    CHECK(Canvas::Reddest(c.Draw()) == 0 && !c.view.Animating());
    c.clock = 2.0;
    c.SetBattery(80);  // shown again: comes in
    CHECK(Canvas::Reddest(c.Draw()) == 0 && c.view.Animating());
    c.clock = 2.5;
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 128.0f, 8.0f));
    c.clock = 3.0;
    CHECK(Canvas::Reddest(c.Draw()) == 255 && !c.view.Animating());

    // A row rising in among others; one going out keeps its place until it is gone.
    CHECK(c.Show(L"<div anchor=\"center\" size=\"10\">{#if Battery.percent > 50}<p in:rise out:fade={{ duration = 0.4 }}>up</p>{/if}"
                 L"<p>stays</p></div>",
                 25));
    c.clock = 5.0;
    c.Draw();
    c.SetBattery(75);
    c.Draw();
    CHECK(boxes::All(c.view.Drawn(), L"p").size() == 2 && c.Drawn(L"p")->style.opacity == 0.0f);
    c.clock = 5.15;
    c.Draw();
    const skin::Box *rising = c.Drawn(L"p");
    CHECK(rising && rising->style.opacity > 0.0f && rising->style.opacity < 1.0f && rising->style.translate &&
          rising->style.translate->second.rem > 0.0f);
    c.clock = 6.0;
    c.Draw();
    c.SetBattery(25);
    c.clock = 6.2;
    c.Draw();
    CHECK(boxes::All(c.view.Drawn(), L"p").size() == 2 && c.Drawn(L"p")->live.leaving == 6.0);
    c.clock = 6.5;
    c.Draw();
    CHECK(boxes::Words(c.view.Drawn()) == L"stays");
}

TEST(alcmotion_a_key_block_makes_what_it_holds_new) {
    // Read as Svelte writes it.
    CHECK(Compile(L"<div><p>{#key Battery.percent}<span>a</span>{/key}</p></div>") != nullptr);
    CHECK(Compile(L"{#key Settings.n}<div>a</div>{/key}<settings><number id=\"n\" label=\"N\"/></settings>") != nullptr);
    CHECK(Fails(L"<div>{#key}<p>a</p>{/key}</div>", L"names the value"));
    CHECK(Fails(L"<div>{#key Battery.percent}<p>a</p></div>", L"{/key}"));
    CHECK(Fails(L"<div>{#key Battery.percent}<p>a</p>{:else}<p>b</p>{/key}</div>", L"does not belong in {#key}"));
    CHECK(Fails(L"<div>{#if true}{#key 1}<p>a</p>{/if}</div>", L"{/key} is expected before {/if}"));
    CHECK(Fails(L"<div>{#key Clock.x}<p>a</p>{/key}</div>", L"Clock"));
    // Its value is part of the keys of what it holds: another value, other elements; the same value,
    // the same ones; outside it, the same elements whatever it is.
    const std::wstring keyed = L"<div><p>{#key Battery.percent}<span>{Battery.percent}</span>{/key}<b>x</b></p></div>";
    auto keyOf = [&](int percent, const wchar_t *tag) {
        const data::Snapshot s = Battery(percent);
        const skin::Resolved r = Render(keyed, &s);
        const skin::Box *b = boxes::First(r, tag);
        return b ? b->live.key : std::wstring();
    };
    CHECK(!keyOf(50, L"span").empty() && keyOf(50, L"span") == keyOf(50, L"span") && keyOf(50, L"span") != keyOf(40, L"span"));
    CHECK(!keyOf(50, L"b").empty() && keyOf(50, L"b") == keyOf(40, L"b"));

    // On the screen: when the value changes, what was there goes out as its out: says while what is
    // there comes in as its in: says.
    Canvas c;
    CHECK(c.Show(L"<div anchor=\"center\" size=\"10\"><p>{#key Battery.percent}<span in:fade={{ duration = 1 }} out:fade={{ duration = 1 }}>"
                 L"{Battery.percent}</span>{/key}</p></div>",
                 50));
    c.Draw();
    CHECK(!c.view.Animating() && boxes::All(c.view.Drawn(), L"span").size() == 1);
    c.clock = 1.0;
    c.SetBattery(40);
    c.clock = 1.5;
    c.Draw();
    std::vector<const skin::Box *> spans = boxes::All(c.view.Drawn(), L"span");
    CHECK(spans.size() == 2 && c.view.Animating());
    if (spans.size() == 2) {
        const skin::Box *going = spans[0]->live.leaving >= 0.0 ? spans[0] : spans[1];
        const skin::Box *coming = going == spans[0] ? spans[1] : spans[0];
        CHECK(going->live.leaving == 1.0 && coming->live.leaving < 0.0);
        CHECK(boxes::TextOf(*going) == L"50" && boxes::TextOf(*coming) == L"40");
        CHECK(going->style.opacity > 0.0f && going->style.opacity < 1.0f && coming->style.opacity > 0.0f && coming->style.opacity < 1.0f);
    }
    c.clock = 2.5;
    c.Draw();
    CHECK(boxes::All(c.view.Drawn(), L"span").size() == 1 && boxes::Words(c.view.Drawn()) == L"40" && !c.view.Animating());
    // The same value again: nothing new.
    c.SetBattery(40);
    c.Draw();
    CHECK(!c.view.Animating());

    // A CSS animation in it starts again.
    c.clock = 20.0;
    CHECK(c.Show(L"<div anchor=\"center\" size=\"20\">{#key Battery.percent}<div class=\"b\"></div>{/key}</div>"
                 L"<style>.b { width: 2em; height: 2em; background: #FF0000; animation: pulse 2s linear forwards }"
                 L" @keyframes pulse { from { opacity: 0 } to { opacity: 1 } }</style>",
                 50));
    c.Draw();
    c.clock = 21.0;
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 128.0f, 8.0f));
    c.clock = 23.0;
    CHECK(Canvas::Reddest(c.Draw()) == 255);
    c.SetBattery(40);
    CHECK(Canvas::Reddest(c.Draw()) < 8);
    c.clock = 24.0;
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 128.0f, 8.0f));
}

TEST(alcmotion_keyframes_play) {
    Canvas c;
    CHECK(c.Show(L"<div anchor=\"center\" size=\"20\"><div class=\"b\"></div></div>"
                 L"<style>.b { width: 2em; height: 2em; background: #FF0000; animation: pulse 2s linear infinite }"
                 L" @keyframes pulse { from { opacity: 0 } to { opacity: 1 } }</style>"));
    c.Draw();
    CHECK(c.view.Animating());
    c.clock = 1.0;
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 128.0f, 8.0f));
    c.clock = 2.5;  // round again
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 64.0f, 8.0f));
    // Backwards every other time, twice, then the end holds; and a delay before it starts.
    c.clock = 10.0;
    CHECK(c.Show(L"<div anchor=\"center\" size=\"20\"><div class=\"b\"></div></div>"
                 L"<style>.b { width: 2em; height: 2em; background: #FF0000; opacity: 0;"
                 L" animation: rise 1s linear 0.5s 2 alternate forwards }"
                 L" @keyframes rise { 0% { opacity: 0 } 50% { opacity: 0.2 } 100% { opacity: 1 } }</style>"));
    c.Draw();
    CHECK(c.view.Animating());
    c.clock = 10.25;  // in its delay: as the element is, transparent
    CHECK(Canvas::Reddest(c.Draw()) < 8);
    c.clock = 10.75;  // a quarter in: half way to the middle frame
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 0.1f * 255, 8.0f));
    c.clock = 11.25;  // three quarters in
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 0.6f * 255, 8.0f));
    c.clock = 11.75;  // the second time, backwards: a quarter in
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 0.6f * 255, 8.0f));
    c.clock = 13.0;  // over, backwards: its first frame holds
    CHECK(Canvas::Reddest(c.Draw()) < 8 && !c.view.Animating());
    // A colour, through its channels.
    c.clock = 20.0;
    CHECK(c.Show(L"<div anchor=\"center\" size=\"20\"><div class=\"b\"></div></div>"
                 L"<style>.b { width: 2em; height: 2em; animation: tint 2s linear }"
                 L" @keyframes tint { from { background-color: #000000 } to { background-color: #FF0000 } }</style>"));
    c.Draw();
    c.clock = 21.0;
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 128.0f, 8.0f));
}

TEST(alcmotion_words_scroll_only_when_wider_than_their_room) {
    Canvas c;
    const std::wstring sheet = L"<style>p { max-width: 3em; white-space: nowrap; overflow: hidden; text-overflow: -al-marquee; color: #FF0000 }</style>";
    CHECK(c.Show(L"<div anchor=\"center\" size=\"10\"><p>A title much too long for its room</p></div>" + sheet));
    c.Draw();
    CHECK(c.view.Animating());
    const D2D1_RECT_F room = c.BoundOf(L"p1");
    CHECK(Near(room.right - room.left, 3 * 36.0f, 2.0f));
    // Its words move through the room once the pause is over, and stay inside it.
    c.clock = 0.2;
    const std::vector<uint8_t> before = c.Draw();
    c.clock = 2.5;
    const std::vector<uint8_t> later = c.Draw();
    CHECK(before != later);
    const Spot inked = Where(later, [](int, int, int r) { return r > 128; });
    CHECK(inked.count > 0 && inked.left + 1 >= room.left && inked.right <= room.right + 1);
    CHECK(c.Show(L"<div anchor=\"center\" size=\"10\"><p>Short</p></div>" + sheet));
    c.Draw();
    CHECK(!c.view.Animating());
}

TEST(alcmotion_scrolling_words_are_painted_as_still_ones) {
    // The same words, cut off (still) and scrolling round: faded with the component and on their own,
    // outlined, shadowed and underlined, one part filling its letters with a gradient and another on
    // a background of its own.
    const std::wstring words = L"<div anchor=\"center\" size=\"10\" style=\"opacity: 0.9\">"
                               L"<p>A <span class=\"g\">title much</span> too <b>long</b> for its room</p></div>";
    const std::wstring look = L" p { max-width: 4em; white-space: nowrap; overflow: hidden; color: #FF4040; opacity: 0.8;"
                              L" -webkit-text-stroke: 0.03em #2040FF; text-shadow: 0.06em 0.06em 0 #00C000; text-decoration: underline }"
                              L" .g { background: linear-gradient(90deg, #FFFF00, #FF00FF); background-clip: text; color: transparent }"
                              L" b { background: #404040 }";
    Canvas still, scrolled;
    CHECK(still.Show(words + L"<style>" + look + L" p { text-overflow: clip }</style>"));
    CHECK(scrolled.Show(words + L"<style>" + look + L" p { text-overflow: -al-marquee }</style>"));
    still.clock = scrolled.clock = 0.2;  // the pause before they begin to scroll
    const std::vector<uint8_t> a = still.Draw(), b = scrolled.Draw();
    CHECK(scrolled.view.Animating() && !still.view.Animating());
    CHECK(!a.empty() && a.size() == b.size());
    if (a.empty() || a.size() != b.size()) return;
    int most = 0;
    for (size_t i = 0; i < a.size(); ++i) most = std::max(most, std::abs((int)a[i] - (int)b[i]));
    if (most > 2) std::printf("  still and scrolling words differ by %d\n", most);
    if (const char *dir = std::getenv("ANIMELOGON_DUMP")) {
        std::vector<uint8_t> png;
        std::wstring why;
        if (image::EncodePng((int)Canvas::kWidth, (int)Canvas::kHeight, b.data(), b.size(), &png, &why))
            std::ofstream(std::string(dir) + "/scrolled.png", std::ios::binary).write((const char *)png.data(), (std::streamsize)png.size());
    }
    CHECK(most <= 2);
    // They begin where the room begins, though the panel centres its words, as CSS starts a line too
    // long for its box; and in their own colours, not white: red letters, a blue outline, a green
    // shadow, gradient letters.
    const D2D1_RECT_F box = scrolled.BoundOf(L"p1");
    const Spot inked = Where(b, [](int bl, int g, int r) { return std::max({bl, g, r}) > 64; });
    CHECK(inked.count > 0 && inked.left <= box.left + 0.2f * Canvas::kHeight * 0.1f);
    CHECK(Where(b, [](int bl, int g, int r) { return r > 150 && g < 110 && bl < 110; }).count > 0);
    CHECK(Where(b, [](int bl, int g, int r) { return g > 100 && r < 60 && bl < 60; }).count > 0);
    CHECK(Where(b, [](int bl, int g, int r) { return bl > 120 && r < 80 && g < 100; }).count > 0);
    CHECK(Where(b, [](int bl, int g, int r) { return r > 150 && g > 150 && bl < 80; }).count > 0);

    // Half a second into their scrolling, at two em a second, they have gone an em to the left, the
    // backgrounds of their own parts with them: each pixel is the one an em to its right when still.
    const D2D1_RECT_F room = scrolled.BoundOf(L"p1");
    const int em = (int)std::lround(Canvas::kHeight * 0.1f);
    scrolled.clock = 2.0;
    const std::vector<uint8_t> c = scrolled.Draw();
    CHECK(c.size() == a.size());
    if (c.size() != a.size()) return;
    int moved = 0, compared = 0;
    for (int y = (int)room.top; y < (int)room.bottom; ++y)
        for (int x = (int)room.left + 2; x + em < (int)room.right - 2; ++x)
            for (int k = 0; k < 3; ++k) {
                const size_t i = ((size_t)y * Canvas::kWidth + x) * 4 + k, j = ((size_t)y * Canvas::kWidth + x + em) * 4 + k;
                moved = std::max(moved, std::abs((int)c[i] - (int)a[j]));
                compared += a[j] > 32;
            }
    if (moved > 2) std::printf("  scrolled words differ from still ones moved by an em by %d\n", moved);
    CHECK(compared > 0 && moved <= 2);
}

TEST(alcmotion_boxes_are_placed_and_turned) {
    Canvas c;
    // A 4 em square box: one square at its middle, a bar turned a quarter about its own bottom, and
    // a square moved down half an em.
    CHECK(c.Show(L"<div anchor=\"top-left\" margin=\"0\" size=\"20\"><div style=\"position: relative; width: 4em; height: 4em\">"
                 L"<div style=\"position: absolute; left: 1.5em; top: 1.5em; width: 1em; height: 1em; background: #FF0000\"></div>"
                 L"<div style=\"position: absolute; left: 1.9em; top: 0em; width: 0.2em; height: 2em; background: #00FF00; "
                 L"transform-origin: 50% 100%; rotate: 90deg\"></div>"
                 L"<div style=\"position: absolute; left: 0; top: 0; width: 0.5em; height: 0.5em; background: #0000FF; translate: 0 0.5em\"></div>"
                 L"</div></div>"));
    const std::vector<uint8_t> px = c.Draw();
    const float em = Canvas::kHeight * 0.2f;
    const D2D1_RECT_F whole = c.BoundOf(L"p1");
    CHECK(Near(whole.right - whole.left, 4 * em, 1.5f) && Near(whole.bottom - whole.top, 4 * em, 1.5f));
    const Spot red = Where(px, Red), green = Where(px, Green), blue = Where(px, Blue);
    CHECK(Near((red.left + red.right) / 2.0f - whole.left, 2 * em, 1.5f) && Near((float)red.Width(), em, 1.5f));
    // The green bar, turned to lie to the right of the middle, not standing above it.
    CHECK(Near(green.left - whole.left, 2 * em, 2.0f) && Near((float)green.Width(), 2 * em, 2.0f) && green.Height() < 0.3f * em);
    CHECK(Near(blue.top - whole.top, 0.5f * em, 1.5f) && Near(blue.left - whole.left, 0.0f, 1.5f));
}

TEST(alcmotion_words_wrap_outline_and_glow) {
    SkinPreview preview;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    auto draw = [&](const std::wstring &markup, Picture *out, std::vector<SkinView::Bound> *bounds) {
        const auto c = Compile(markup);
        return c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true,
                                   ClockStyle{}, kUs, Friday(), out, bounds);
    };
    auto rect = [](const std::vector<SkinView::Bound> &b) {
        for (const SkinView::Bound &x : b)
            if (x.key == L"p1") return x.rect;
        return D2D1::RectF();
    };
    // The same words, cut to one line and to three: the panel is two lines taller.
    Picture one, three, alone;
    std::vector<SkinView::Bound> b1, b3, b0;
    const std::wstring words = L"These words are far too many for one line of this width";
    CHECK(draw(L"<div anchor=\"center\" size=\"8\"><p class=\"w\">" + words + L"</p><p>next</p></div>"
               L"<style>.w { max-width: 6em; line-clamp: 1 }</style>", &one, &b1));
    CHECK(draw(L"<div anchor=\"center\" size=\"8\"><p class=\"w\">" + words + L"</p><p>next</p></div>"
               L"<style>.w { max-width: 6em; line-clamp: 3 }</style>", &three, &b3));
    CHECK(draw(L"<div anchor=\"center\" size=\"8\"><p>next</p></div>", &alone, &b0));
    const float line = rect(b0).bottom - rect(b0).top;
    CHECK(line > 0 && Near((rect(b3).bottom - rect(b3).top) - (rect(b1).bottom - rect(b1).top), 2 * line, 4.0f));
    CHECK(rect(b3).right - rect(b3).left <= 6 * 360 * 0.08f + 1.0f);

    Picture outlined, glowing;
    CHECK(draw(L"<div anchor=\"center\" size=\"20\"><p style=\"font-weight: bold; color: #000000; -webkit-text-stroke: 0.1em #00FF00; paint-order: stroke\">HH</p></div>",
               &outlined, nullptr));
    CHECK(draw(L"<div anchor=\"center\" size=\"20\"><p style=\"font-weight: bold; color: #000000; text-shadow: 0 0 0.3em #0000FF, 0 0 0.3em #0000FF\">HH</p></div>",
               &glowing, nullptr));
    int green = 0, blue = 0;
    for (size_t i = 0; i + 3 < outlined.bgra.size(); i += 4) green += outlined.bgra[i + 1] > 200 && outlined.bgra[i + 2] < 60;
    for (size_t i = 0; i + 3 < glowing.bgra.size(); i += 4) blue += glowing.bgra[i] > 60 && glowing.bgra[i + 2] < 40;
    CHECK(green > 300);
    CHECK(blue > 1000);
}

// line-clamp cuts words as browsers cut them: the lines past the last are left out, and the last ends
// in an ellipsis -- after all its words where they leave room for it, else after as many of its
// characters as do. So the words drawn are exactly some of the first characters and an ellipsis,
// laid out as any words are.
TEST(alcmotion_line_clamp_ends_the_last_line_in_an_ellipsis) {
    SkinPreview preview;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    auto draw = [&](const std::wstring &p) {
        Picture out;
        const auto c = Compile(L"<div anchor=\"center\" size=\"8\">" + p + L"</div>");
        CHECK(c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true,
                                  ClockStyle{}, kUs, Friday(), &out, nullptr));
        return out.bgra;
    };
    // How many of the first characters of `words`, the ellipsis after them, drawn in a paragraph of
    // `style` draw as `want` does; -1 for no number.
    auto cut = [&](const std::vector<uint8_t> &want, const std::wstring &style, const std::wstring &words) {
        for (size_t n = 1; n < words.size(); ++n)
            if (words[n - 1] != L' ' && draw(L"<p style=\"" + style + L"\">" + words.substr(0, n) + L"…</p>") == want) return (int)n;
        return -1;
    };
    // A short last line: all of it, then the ellipsis.
    const std::vector<uint8_t> broken = draw(L"<p style=\"line-clamp: 2\">First line<br/>second<br/>third<br/>fourth</p>");
    CHECK(broken == draw(L"<p>First line<br/>second…</p>"));
    CHECK(broken != draw(L"<p>First line<br/>second</p>"));
    // A full one: the characters that leave room for the ellipsis.
    const std::wstring letters(60, L'a');
    const int one = cut(draw(L"<p style=\"width: 5em; word-break: break-all; line-clamp: 1\">" + letters + L"</p>"),
                        L"width: 5em; word-break: break-all", letters);
    const int two = cut(draw(L"<p style=\"width: 5em; word-break: break-all; line-clamp: 2\">" + letters + L"</p>"),
                        L"width: 5em; word-break: break-all", letters);
    // The second line holds a full line's letters less those the ellipsis takes the room of, as the
    // first does with one line.
    CHECK(one > 3 && two - one > one && two - one < one + 5);
    // Words wrapped as they are, the last line cut where the ellipsis fits after it.
    const std::wstring words = L"These words are far too many for two lines of this width";
    const int wrapped = cut(draw(L"<p style=\"max-width: 6em; line-clamp: 2\">" + words + L"</p>"), L"max-width: 6em", words);
    CHECK(wrapped > 10 && wrapped < (int)words.size() - 10);
    // A line more keeps more of them.
    const int three = cut(draw(L"<p style=\"max-width: 6em; line-clamp: 3\">" + words + L"</p>"), L"max-width: 6em", words);
    CHECK(three > wrapped);
    // An inline box past the cut is not drawn; one before it is.
    auto red = [&](int lines) {
        const std::vector<uint8_t> px = draw(L"<p style=\"max-width: 6em; line-clamp: " + std::to_wstring(lines) + L"\">" + words +
                                             L" <span style=\"display: inline-block; width: 1em; height: 1em; background: #FF0000\"></span></p>");
        size_t count = 0;
        for (size_t i = 0; i + 3 < px.size(); i += 4) count += px[i + 2] > 200 && px[i + 1] < 60 && px[i] < 60;
        return count;
    };
    CHECK(red(1) == 0 && red(9) > 200);
}

// visibility: hidden hides an element's words -- in a block, in an inline element, in an inline-block
// -- with their outline, shadows, decorations and an inline element's background, and keeps their
// room in the line; a visible element in a hidden one shows.
TEST(alcmotion_hidden_words_take_room_and_show_nothing) {
    SkinPreview preview;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    auto draw = [&](const std::wstring &p) {
        Picture out;
        const auto c = Compile(L"<div anchor=\"center\" size=\"20\" style=\"font-weight: bold\">" + p + L"</div>");
        CHECK(c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true, ClockStyle{},
                                  kUs, Friday(), &out, nullptr));
        return Where(out.bgra, [](int b, int g, int r) { return r + g + b > 120; }, 640);
    };
    const Spot plain = draw(L"<p>HH</p>");
    CHECK(plain.count > 500);
    CHECK(draw(L"<p style=\"visibility: hidden\">HH</p>").count == 0);
    CHECK(draw(L"<p><span style=\"display: inline-block; visibility: hidden\">HH</span></p>").count == 0);
    CHECK(draw(L"<p><span style=\"display: inline-block; visibility: hidden; padding: 0.2em\"><b>HH</b></span></p>").count == 0);
    CHECK(draw(L"<p style=\"visibility: hidden; text-decoration: underline overline; -webkit-text-stroke: 0.05em #FFFFFF; "
               L"text-shadow: 0 0 0.1em #FFFFFF\">HH</p>").count == 0);
    CHECK(draw(L"<p><span style=\"visibility: hidden; background: #FFFFFF\">HH</span></p>").count == 0);
    // Its room stays: the words after a hidden inline element or inline-block are where they were.
    const Spot both = draw(L"<p style=\"text-align: left\">HHHH</p>");
    const Spot after = draw(L"<p style=\"text-align: left\"><span style=\"visibility: hidden\">HH</span>HH</p>");
    CHECK(Near((float)after.count, (float)plain.count, plain.count * 0.05f) && Near((float)after.right, (float)both.right, 1.5f));
    CHECK(after.left > both.left + 10);
    const Spot afterBlock = draw(L"<p style=\"text-align: left\"><span style=\"display: inline-block; visibility: hidden\">HH</span>HH</p>");
    CHECK(Near((float)afterBlock.count, (float)plain.count, plain.count * 0.05f) && Near((float)afterBlock.right, (float)both.right, 1.5f));
    CHECK(afterBlock.left > both.left + 10);
    // A visible element in a hidden one shows.
    const Spot shown = draw(L"<p style=\"visibility: hidden; text-align: left\">HH<span style=\"visibility: visible\">HH</span></p>");
    CHECK(Near((float)shown.count, (float)plain.count, plain.count * 0.05f) && Near((float)shown.right, (float)both.right, 1.5f));
}

TEST(alcmotion_a_background_cut_to_letters_fills_them) {
    // Read as CSS writes it, and under the name browsers took it first.
    CHECK(Compile(L"<div><p style=\"background: #FF0000; background-clip: text\">a</p></div>") != nullptr);
    CHECK(Compile(L"<div><p style=\"background-image: linear-gradient(#FF0000, #00FF00); -webkit-background-clip: text\">a</p></div>") != nullptr);
    CHECK(Compile(L"<div><p style=\"background: linear-gradient(#FF0000, #00FF00) padding-box text\">a</p></div>") != nullptr);
    CHECK(Fails(L"<div><p style=\"background-origin: text\">a</p></div>", L"background-clip"));
    CHECK(Fails(L"<div><p style=\"background: linear-gradient(#FF0000, #00FF00) border-box content-box text\">a</p></div>", L"background"));
    CHECK(Fails(L"<div><p style=\"-webkit-text-fill-color: transparent\">a</p></div>", L"color: transparent"));
    {
        css::Style s;
        std::vector<css::Declaration> d;
        css::Error e;
        CHECK(css::ParseDeclarations(L"background: linear-gradient(#FF0000, #00FF00) content-box text", 1, &d, &e) && d.size() == 1);
        if (d.size() == 1) CHECK(css::Apply(&s, d[0], css::InitialStyle()));
        CHECK(s.backgroundClip == std::vector<css::BoxEdge>{css::BoxEdge::Text} &&
              s.backgroundOrigin == std::vector<css::BoxEdge>{css::BoxEdge::Content});
    }

    SkinPreview preview;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    auto draw = [&](const std::wstring &markup) {
        Picture out;
        const auto c = Compile(markup);
        CHECK(c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true, ClockStyle{},
                                  kUs, Friday(), &out, nullptr));
        return out;
    };
    auto reddish = [](int b, int g, int r) { return r > 150 && g < 100 && b < 100; };
    auto greenish = [](int b, int g, int r) { return g > 150 && r < 100 && b < 100; };
    auto lit = [](int b, int g, int r) { return r + g + b > 120; };
    const std::wstring gradient = L"font-weight: bold; background: linear-gradient(90deg, #FF0000, #00FF00); ";
    auto panel = [](const std::wstring &p) { return L"<div anchor=\"center\" size=\"20\">" + p + L"</div>"; };

    // The whole box with its background, then only the letters: red on the left, green on the right.
    const Picture boxed = draw(panel(L"<p style=\"" + gradient + L"color: transparent\">HH</p>"));
    const Picture lettered = draw(panel(L"<p style=\"" + gradient + L"background-clip: text; color: transparent\">HH</p>"));
    const Spot box = Where(boxed.bgra, lit), letters = Where(lettered.bgra, lit);
    const Spot red = Where(lettered.bgra, reddish), green = Where(lettered.bgra, greenish);
    CHECK(letters.count > 1000 && letters.count < box.count * 7 / 10);
    CHECK(red.count > 100 && green.count > 100 && red.left < green.left && red.right < green.right);
    // Each pixel of the letters takes the background's own: a plain colour cut to them is the letters
    // in that colour, but for rounding.
    const Picture cut = draw(panel(L"<p style=\"font-weight: bold; background: #FF0000; background-clip: text; color: transparent\">HH</p>"));
    const Picture painted = draw(panel(L"<p style=\"font-weight: bold; color: #FF0000\">HH</p>"));
    int most = 0;
    for (size_t i = 0; i < cut.bgra.size() && i < painted.bgra.size(); ++i) most = std::max(most, std::abs((int)cut.bgra[i] - (int)painted.bgra[i]));
    CHECK(cut.bgra.size() == painted.bgra.size() && cut.bgra.size() > 0 && most <= 2);
    // The words' colour is painted over it, as in a browser.
    CHECK(Where(draw(panel(L"<p style=\"" + gradient + L"background-clip: text; color: #0000FF\">HH</p>")).bgra, reddish).count == 0);
    // A shadow stays beneath the letters: they keep all their gradient, and the shadow shows beside them.
    const Picture shadowed = draw(panel(L"<p style=\"" + gradient + L"background-clip: text; color: transparent; text-shadow: 0.1em 0.1em 0 #0000FF\">HH</p>"));
    const int both = Where(shadowed.bgra, reddish).count + Where(shadowed.bgra, greenish).count;
    const int plain = red.count + green.count;
    CHECK(Near((float)both, (float)plain, plain * 0.05f));
    CHECK(Where(shadowed.bgra, Blue).count > 300);
    // An outline round them with paint-order: stroke stays outside the gradient; painted over it, it
    // covers the gradient's edges.
    auto gradientOf = [&](const Picture &p) { return Where(p.bgra, reddish).count + Where(p.bgra, greenish).count; };
    const int outside = gradientOf(draw(panel(L"<p style=\"" + gradient + L"background-clip: text; color: transparent; -webkit-text-stroke: 0.06em #FFFFFF; paint-order: stroke\">HH</p>")));
    const int over = gradientOf(draw(panel(L"<p style=\"" + gradient + L"background-clip: text; color: transparent; -webkit-text-stroke: 0.06em #FFFFFF\">HH</p>")));
    CHECK(outside > plain * 85 / 100 && over < outside * 8 / 10);
    // The letters of what it holds, not those placed with position: absolute (over its letters here,
    // its words transparent: nothing of them shows).
    const Picture nested = draw(panel(L"<div style=\"" + gradient + L"background-clip: text; color: transparent\"><p>HH</p></div>"));
    CHECK(Near((float)Where(nested.bgra, lit).count, (float)letters.count, letters.count * 0.03f));
    const Picture placed = draw(panel(L"<p style=\"position: relative; " + gradient + L"background-clip: text; color: transparent\">HH"
                                      L"<span style=\"position: absolute; left: 0.3em; top: 0\">HH</span></p>"));
    CHECK(Near((float)Where(placed.bgra, lit).count, (float)letters.count, letters.count * 0.03f));
    // An inline element's background fills its own words alone.
    const Picture inline_ = draw(panel(L"<p style=\"font-weight: bold\">HH<span style=\"background: linear-gradient(90deg, #FF0000, #00FF00); "
                                       L"-webkit-background-clip: text; color: transparent\">HH</span></p>"));
    const Spot white = Where(inline_.bgra, [](int b, int g, int r) { return r > 200 && g > 200 && b > 200; });
    const Spot tinted = Where(inline_.bgra, [&](int b, int g, int r) { return reddish(b, g, r) || greenish(b, g, r); });
    CHECK(white.count > 300 && tinted.count > 300 && white.right < tinted.left);
    // Inside a box faded as a group, it fades with it.
    const Picture faded = draw(panel(L"<div style=\"opacity: 0.5\"><p style=\"" + gradient + L"background-clip: text; color: transparent\">HH</p><p>.</p></div>"));
    const Spot dim = Where(faded.bgra, [](int, int g, int r) { return (r > 90 && r < 160 && g < 60) || (g > 90 && g < 160 && r < 60); });
    CHECK(dim.count > 100 && Where(faded.bgra, reddish).count == 0);
}

TEST(alcmotion_an_evaluation_says_what_it_read) {
    auto read = [](const std::wstring &markup, const std::map<std::wstring, std::wstring> &values = {}, const data::Snapshot *data = nullptr) {
        alc::Reads r;
        const auto c = Compile(markup);
        CHECK(c != nullptr);
        if (c) alc::Instance(c, values).Render(At(data), &r);
        return r;
    };
    const std::wstring toggle = L"<settings><toggle id=\"sec\" label=\"S\" default=\"false\"/></settings>";
    // A branch not taken reads nothing, nor the right side of an `and` that is false.
    CHECK(!read(toggle + L"<div><p>{Time.hour}{#if Settings.sec}{Time.second}{/if}</p></div>").seconds);
    CHECK(read(toggle + L"<div><p>{Time.hour}{#if Settings.sec}{Time.second}{/if}</p></div>", {{L"sec", L"true"}}).seconds);
    CHECK(!read(toggle + L"<div><p>{Settings.sec and Time.second or 0}</p></div>").seconds);
    CHECK(read(toggle + L"<div><p>{Settings.sec and Time.second or 0}</p></div>", {{L"sec", L"true"}}).seconds);
    // A field by its written name is that field; Time any other way is all of it.
    CHECK(!read(L"<div><p>{Time[\"hour\"]} {days(\"2030-01-01\")}</p></div>").seconds);
    CHECK(read(L"<div><p>{#each Time as x}{x}{/each}</p></div>").seconds);
    CHECK(read(L"<div><p>{@const t = Time}{t.hour}</p></div>").seconds);
    CHECK(read(L"<div><p>{@const k = 'hour'}{Time[k]}</p></div>").seconds);
    CHECK(read(L"<div><p>{len(Time)}</p></div>").seconds);
    // System's parts apart: the restart and uptime are not the counters.
    alc::Reads r = read(L"<div><p>{System.restart}</p></div>");
    CHECK(r.restart && !r.uptime && !r.machine && !r.system);
    r = read(L"<div><p>{System.uptime}</p></div>");
    CHECK(r.uptime && !r.restart && !r.machine);
    r = read(L"<div><p>{System.cpu} {System.volume}</p></div>");
    CHECK(r.machine && r.system && !r.restart && !r.uptime);
    r = read(L"<div><p>{@const s = System}{s.cpu}</p></div>");
    CHECK(r.machine && r.system && r.restart && r.uptime);
    // The data a branch reads, only where it is taken.
    data::Snapshot full = Battery(50);
    r = read(L"<div><p>{Battery.percent}{#if Battery.percent < 20} {Network.name}{/if}</p></div>", {}, &full);
    CHECK(r.battery && !r.network);
    data::Snapshot low = Battery(10);
    CHECK(read(L"<div><p>{Battery.percent}{#if Battery.percent < 20} {Network.name}{/if}</p></div>", {}, &low).network);
    // What plays: where playback is, and a picture from it, whatever the src is made of.
    const std::wstring media = L"<permissions><media allow=\"read cover\" description=\"What plays\"/></permissions>";
    r = read(media + L"<div><p>{Media.title}</p></div>");
    CHECK(r.media && !r.playback && !r.cover);
    CHECK(read(media + L"<div><p>{Media.positionText}</p></div>").playback);
    CHECK(read(media + L"<div><p><img src={Media.cover}/></p></div>").cover);
    // What the source says of the rest: the store, the pointer.
    CHECK(read(L"<div><p>{Store.x}</p></div>").store);
    // The restart and when Windows started are a part of the data apart from the counters.
    data::Snapshot a, b;
    b.machine.restart = true;
    b.machine.bootAt = 5;
    CHECK(data::Differences(a, b) == data::kBootPart);
    b = a;
    b.machine.cpu = 0.5f;
    CHECK(data::Differences(a, b) == data::kMachinePart);
}

TEST(alcmotion_evaluates_again_for_what_it_last_read) {
    Canvas canvas;
    CHECK(canvas.Ready());
    if (!canvas.Ready()) return;
    SkinView &view = canvas.view;
    auto at = [](WORD minute, WORD second) {
        SYSTEMTIME t = Friday();
        t.wMinute = minute, t.wSecond = second;
        return t;
    };
    auto set = [&](const std::shared_ptr<const alc::Component> &c, const std::map<std::wstring, std::wstring> &values, const data::Snapshot &data) {
        view.SetData(data);
        view.Set(std::make_shared<alc::Instance>(c, values), ClockStyle{}, kUs);
        view.Tick(at(5, 30), 1);
    };
    // How many times a tick at that time evaluates it.
    auto tick = [&](WORD minute, WORD second) {
        const unsigned before = view.Evaluations();
        view.Tick(at(minute, second), 1);
        return view.Evaluations() - before;
    };
    // The seconds read only under a setting: each minute while it is off, each second while it is on,
    // and the other way each time the placement's setting changes.
    const auto clock = Compile(L"<settings><toggle id=\"sec\" label=\"S\" default=\"false\"/></settings>"
                               L"<div><p>{Time.hour}:{Time.minute}{#if Settings.sec}:{Time.second}{/if}</p></div>");
    CHECK(clock != nullptr);
    if (!clock) return;
    set(clock, {}, {});
    CHECK(tick(5, 31) == 0 && tick(5, 32) == 0 && tick(6, 0) == 1 && tick(6, 1) == 0);
    set(clock, {{L"sec", L"true"}}, {});
    CHECK(tick(5, 31) == 1 && tick(5, 32) == 1 && tick(5, 32) == 0);
    set(clock, {{L"sec", L"false"}}, {});
    CHECK(tick(5, 31) == 0);
    // Read under a branch the data takes: as the battery runs low it starts, as it fills it stops.
    const auto low = Compile(L"<div><p>{Battery.percent}{#if Battery.percent < 20} {Time.second}{/if}</p></div>");
    CHECK(low != nullptr);
    if (!low) return;
    set(low, {}, Battery(50));
    CHECK(tick(5, 31) == 0);
    view.SetData(Battery(10));
    CHECK(tick(5, 31) == 1 && tick(5, 32) == 1);
    view.SetData(Battery(50));
    CHECK(tick(5, 32) == 1 && tick(5, 33) == 0);
    // Whether a restart waits is not followed by the counters' changes, nor does it run them.
    const auto restart = Compile(L"<div><p>{System.restart and 'restart' or 'fine'}</p></div>");
    CHECK(restart != nullptr);
    if (!restart) return;
    CHECK(alc::ReadsOf(*restart).restart && !alc::ReadsOf(*restart).machine);
    data::Snapshot m;
    m.machine.bootAt = 1;
    m.machine.cpu = 0.2f;
    set(restart, {}, m);
    CHECK((view.PartsRead() & data::kMachinePart) == 0 && (view.PartsRead() & data::kBootPart) != 0);
    m.machine.cpu = 0.6f;
    m.machine.cpuHistory = {0.2f, 0.6f};
    view.SetData(m);
    CHECK(tick(5, 31) == 0);
    m.machine.restart = true;
    view.SetData(m);
    CHECK(tick(5, 31) == 1);
    // Uptime counts on each second; the counters' changes do not evaluate it either.
    const auto uptime = Compile(L"<div><p>{System.uptime}</p></div>");
    CHECK(uptime != nullptr);
    if (!uptime) return;
    set(uptime, {}, m);
    CHECK(tick(5, 31) == 1);
    m.machine.cpu = 0.9f;
    view.SetData(m);
    CHECK(tick(5, 31) == 0);
    // Time iterated, or kept whole under a name: all of it, the seconds too.
    for (const wchar_t *whole : {L"<div><p>{#each Time as x}{x}{/each}.</p></div>", L"<div><p>{@const t = Time}{t.minute}</p></div>"}) {
        const auto c = Compile(whole);
        CHECK(c != nullptr);
        if (!c) continue;
        set(c, {}, {});
        CHECK(tick(5, 31) == 1 && tick(5, 32) == 1);
    }
    // Where playback is, while something plays: each second, the title alone each minute.
    const std::wstring media = L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>";
    data::Snapshot playing;
    playing.media.state = data::MediaState::Playing;
    playing.media.title = L"Song";
    playing.media.duration = 200.0;
    for (const auto &[markup, each] : {std::pair<std::wstring, unsigned>{media + L"<div><p>{Media.title}</p></div>", 0u},
                                       std::pair<std::wstring, unsigned>{media + L"<div><p>{Media.title} {Media.positionText}</p></div>", 1u}}) {
        const auto c = Compile(markup);
        CHECK(c != nullptr);
        if (!c) continue;
        set(c, {}, playing);
        CHECK(tick(5, 31) == each);
    }
}

// Each built-in, and a few of its states, drawn afresh and from its image, compared: on a target
// over black, or with `coverage` over nothing.
static void DrawnFromItsImage(bool coverage) {
    Canvas canvas;
    canvas.coverage = coverage;
    CHECK(canvas.Ready());
    if (!canvas.Ready()) return;
    const uint64_t utc = 134070000000000000ull;
    const data::Snapshot sample = data::Sample(utc);
    // The first time a panel is drawn, afresh; the second and third, from the image made of it then.
    // `entrance` draws it on its way in, the same moment each time. On a graphics card the image is
    // the panel pixel for pixel. Drawn on the processor, Direct2D's blurs (the shadows, the softened
    // reflection) round a level either way by where on a surface they fall: the same shadow drawn a
    // pixel further right differs from itself by one in a few bytes there, as it does drawn into an
    // image of its own and that image onto the target.
    const int allowed = canvas.Software() ? 1 : 0;
    // A glow drawn there comes out of its image, in about one process of twenty and then each time, with a
    // strip a few rows high some levels darker than drawn afresh: 46 x 4 pixels by 18 at most for the clock's.
    // So much is let pass on the processor only; on a graphics card a glow is held to every byte too.
    constexpr int kStripBytes = 1500, kStripLevels = 24;
    int ink = 0;  // the brightest byte of the last picture drawn afresh
    size_t lit = 0;  // and all of them added up
    auto compare = [&](const std::wstring &id, const std::map<std::wstring, std::wstring> &values, float entrance = -1.0f) {
        skin::Skin s;
        if (!BuiltInComponent(id, &s) || !s.format2) return false;
        canvas.view.SetData(sample);
        canvas.view.Set(std::make_shared<alc::Instance>(s.format2, values), ClockStyle{}, kUs);
        canvas.view.Tick(Friday(), utc);
        canvas.view.SetEntrance(entrance);
        const std::vector<uint8_t> fresh = canvas.Draw(), kept = canvas.Draw(), again = canvas.Draw();
        ink = 0, lit = 0;
        for (size_t i = 0; i < fresh.size(); i += 4) {
            ink = std::max({ink, (int)fresh[i], (int)fresh[i + 1], (int)fresh[i + 2]});
            lit += (size_t)fresh[i] + fresh[i + 1] + fresh[i + 2];
        }
        int most = 0, differ = 0;
        for (size_t i = 0; i < fresh.size() && i < kept.size(); ++i) {
            const int d = std::max(std::abs((int)fresh[i] - (int)kept[i]), std::abs((int)fresh[i] - (int)again[i]));
            most = std::max(most, d);
            differ += d != 0;
        }
        const bool strip = canvas.Software() && values.count(L"glow.strength") && most <= kStripLevels && differ <= kStripBytes;
        if (most) std::printf("  %ls: %d byte(s) differ, by %d at most\n", id.c_str(), differ, most);
        canvas.view.SetEntrance(-1.0f);
        return !fresh.empty() && fresh.size() == kept.size() && (most <= allowed || strip);
    };
    // Every built-in that shows anything with the sample data is drawn from its image the second time,
    // but what moves on its own: a spectrum, drawn afresh each time, and a record playing, whose label
    // turns and is put together with the rest of the panel at each frame (a level off here and there)
    // rather than drawn from an image of it at rest. One that shows nothing with the sample data (an
    // empty contact card or text, a value the sample has not got) has no image to keep.
    size_t composed = 0, shown = 0, spectra = 0;
    for (const std::wstring &id : BuiltInComponents()) {
        const bool same = compare(id, {});
        if (canvas.view.Animating()) continue;
        CHECK(same);
        if (ink == 0) continue;
        ++shown;
        if (canvas.view.ComposedBytes() > 0) ++composed;
        else if (!boxes::All(canvas.view.Drawn(), L"spectrum").empty()) ++spectra;
        else std::printf("  %ls: drawn afresh each time\n", id.c_str());
    }
    CHECK(composed + spectra == shown && spectra >= 1);
    // A reflection, glass under the panel, on its way in.
    CHECK(compare(L"clock_analog", {{L"reflection.edge", L"bottom"}, {L"reflection.angle", L"-20"}, {L"reflection.blur", L"0.05"}}));
    CHECK(compare(L"clock_analog", {{L"dial.face", L"glass"}}));
    int seen = 0;  // the moments on the way in that showed anything, and less than all of it
    int whole = 0;
    CHECK(compare(L"clock", {}) && (whole = ink) > 0);
    for (float t : {0.1f, 0.2f, 0.3f, 0.45f, 0.6f, 0.8f}) {
        CHECK(compare(L"clock", {}, t));
        seen += ink > 0 && ink < whole;
    }
    CHECK(seen > 0);
    // Glowing, at rest, reflected and on its way in, when all of it is drawn in a layer: there is more
    // light each time than without.
    for (float t : {-1.0f, 0.2f, 0.45f, 0.8f}) {
        CHECK(compare(L"clock", {}, t));
        const size_t plain = lit;
        CHECK(compare(L"clock", {{L"glow.strength", L"3"}, {L"glow.radius", L"0.4"}}, t));
        if (lit <= plain * 5 / 4) std::printf("  at %.2f: %zu without a glow, %zu with one\n", t, plain, lit);
        CHECK(plain > 0 && lit > plain * 5 / 4);
    }
    CHECK(compare(L"clock", {{L"glow.strength", L"3"}, {L"reflection.edge", L"bottom"}}));
    CHECK(compare(L"clock", {{L"glow.strength", L"2"}, {L"glow.whiten", L"1"}, {L"glow.spread", L"0.05"}}));
    // Built again, it is drawn afresh first; the image goes with what it was made of.
    skin::Skin clock;
    CHECK(BuiltInComponent(L"clock", &clock));
    canvas.view.Set(std::make_shared<alc::Instance>(clock.format2, std::map<std::wstring, std::wstring>{}), ClockStyle{}, kUs);
    canvas.view.Tick(Friday(), utc);
    canvas.Draw();
    CHECK(canvas.view.ComposedBytes() == 0);
    canvas.Draw();
    CHECK(canvas.view.ComposedBytes() > 0);
}

// Set can leave the first evaluation to the first Tick (the logon screen spreads them over its
// frames), and the view says whether a Tick each second evaluates it again, which the screen's budget
// weighs it by.
TEST(alcmotion_set_can_leave_the_first_evaluation_to_a_tick) {
    Canvas canvas;
    CHECK(canvas.Ready());
    if (!canvas.Ready()) return;
    SkinView &view = canvas.view;
    const auto clock = Compile(L"<settings><toggle id=\"sec\" label=\"S\" default=\"false\"/></settings>"
                               L"<div><p>{Time.hour}:{Time.minute}{#if Settings.sec}:{Time.second}{/if}</p></div>");
    CHECK(clock != nullptr);
    if (!clock) return;
    view.Set(std::make_shared<alc::Instance>(clock, std::map<std::wstring, std::wstring>{}), ClockStyle{}, kUs, false);
    CHECK(view.Evaluations() == 0 && view.Drawn().panels.empty());
    // Before its first evaluation, what it can read: under a setting, the seconds.
    CHECK(view.EverySecond());
    view.Tick(Friday(), 1);
    CHECK(view.Evaluations() == 1 && !view.Drawn().panels.empty());
    // The setting is off: it read the minute alone.
    CHECK(!view.EverySecond());
    view.Set(std::make_shared<alc::Instance>(clock, std::map<std::wstring, std::wstring>{{L"sec", L"true"}}), ClockStyle{}, kUs);
    CHECK(view.Evaluations() == 2 && view.EverySecond());
}

TEST(alcmotion_a_panel_at_rest_is_drawn_from_its_image_as_it_was_drawn_afresh) {
    DrawnFromItsImage(false);
    DrawnFromItsImage(true);
}

// Direct2D draws a panel's shadows -- blurs -- a level apart here and there by where they fall on a
// surface, against a grid of a few pixels, and by how much of them the surface's edge cuts off. A
// panel with two shadows, as the built-ins have (the wider one coloured, so that it shows over black
// too), at many sizes and so at many places: in the middle of the target and against its edges, with
// and without a reflection, at rest, rising in, fading in, and with an element turning that is drawn
// apart. The second and third time it is drawn, at the same moment, from its image where that can be
// put down, it is what it was the first time.
TEST(alcmotion_a_panel_is_drawn_from_its_image_as_afresh_wherever_its_shadows_fall) {
    struct Case {
        const char *name;
        bool mirrored;
        const wchar_t *enter;
        float at;      // the moment on its way in, or -1 at rest
        bool turning;  // with a mark turning round, drawn apart from the rest of the panel
    };
    const Case cases[] = {{"at rest", false, L"fade", -1.0f, false},
                          {"reflected, at rest", true, L"fade", -1.0f, false},
                          {"rising in", false, L"rise", 0.3f, false},
                          {"reflected, fading in", true, L"fade", 0.3f, false},
                          {"turning", false, L"fade", -1.0f, true},
                          {"reflected, turning", true, L"fade", -1.0f, true}};
    for (bool coverage : {false, true}) {
        Canvas canvas;
        canvas.coverage = coverage;
        CHECK(canvas.Ready());
        if (!canvas.Ready()) return;
        const int allowed = canvas.Software() ? 1 : 0;  // as DrawnFromItsImage explains
        for (const Case &k : cases)
            for (const wchar_t *anchor : {L"center", L"top-left", L"right", L"bottom"}) {
                int drawn = 0, composed = 0, apart = 0, differ = 0, most = 0;
                for (int s = 0; s <= 20; ++s) {
                    const std::wstring size = std::to_wstring(2.0 + 0.2 * s);
                    const auto c = Compile(L"<settings><reflection/><properties><shadow blur=\"0.05\" opacity=\"0.5\" y=\"0.025\"/>"
                                           L"<shadow id=\"halo\" blur=\"0.35\" opacity=\"0.4\" y=\"0.06\" color=\"#3060C0\"/></properties></settings>"
                                           L"<div anchor=\"" + std::wstring(anchor) + L"\" size=\"" + size + L"\" margin=\"0\" enter=\"" +
                                           k.enter + L"\" extend=\"shadow halo reflection\"><p style=\"margin: 0; color: #FFFFFF\">Twelve, +8 hours</p>" +
                                           (k.turning ? L"<div class=\"mark\"></div></div><style>.mark { width: 1.5em; height: 0.3em; background: #FFD040;"
                                                        L" animation: turn 4s linear infinite } @keyframes turn { from { rotate: 0deg } to { rotate: 360deg } }</style>"
                                                      : L"</div>"));
                    CHECK(c != nullptr);
                    if (!c) return;
                    std::map<std::wstring, std::wstring> values;
                    if (k.mirrored) values = {{L"reflection.edge", L"bottom"}, {L"reflection.angle", L"-20"}, {L"reflection.blur", L"0.05"}};
                    canvas.clock = 0.0;
                    canvas.view.SetData({});
                    canvas.view.Set(std::make_shared<alc::Instance>(c, values), ClockStyle{}, kUs);
                    canvas.view.Tick(Friday(), 1);
                    canvas.view.SetEntrance(k.at);
                    canvas.clock = 0.7;  // a moment into its turning
                    const std::vector<uint8_t> fresh = canvas.Draw(), kept = canvas.Draw(), again = canvas.Draw();
                    composed += canvas.view.ComposedBytes() > 0;
                    apart += canvas.view.ApartBytes() > 0;
                    canvas.view.SetEntrance(-1.0f);
                    CHECK(!fresh.empty() && fresh.size() == kept.size() && fresh.size() == again.size());
                    if (fresh.empty() || fresh.size() != kept.size() || fresh.size() != again.size()) return;
                    int here = 0;
                    for (size_t i = 0; i < fresh.size(); ++i) {
                        const int d = std::max(std::abs((int)fresh[i] - (int)kept[i]), std::abs((int)fresh[i] - (int)again[i]));
                        most = std::max(most, d);
                        here += d > allowed;
                    }
                    differ += here > 0;
                    ++drawn;
                }
                if (differ)
                    std::printf("  %s, %ls, %s: %d of %d sizes differ, by %d at most\n", coverage ? "over nothing" : "over black", anchor,
                                k.name, differ, drawn, most);
                CHECK(differ == 0);
                CHECK(composed == drawn);  // each has an image kept, used wherever it can be put down
                CHECK(apart == (k.turning ? drawn : 0));
            }
    }
}

namespace {

// The same component drawn two ways at the same moments: with its elements that move only by their
// transform and opacity drawn apart and moved as the panel is put together (SkinView::SetApart, the
// default), and with the panel built again for every frame of the motion, as it was before.
struct Both {
    Canvas apart, whole;
    // The most two pictures have differed by, in one byte, and where: how many bytes, inside what box
    // (in pixels), and at which moment.
    int most = 0, bytes = 0;
    // Bytes that differ by more than an edge put less than a pixel elsewhere would: further than 24
    // from the least and the most the other picture has within a pixel of them.
    int off = 0;
    int last = 0;  // the most the pictures drawn last differed by
    double when = 0.0;
    int left = INT_MAX, top = INT_MAX, right = -1, bottom = -1;
    unsigned apartBuilds = 0, wholeBuilds = 0;  // during the moments compared
    size_t layers = 0;                          // the most GPU memory the elements drawn apart took

    bool Ready(bool coverage) {
        apart.coverage = whole.coverage = coverage;
        if (!apart.Ready() || !whole.Ready()) return false;
        whole.view.SetApart(false);
        return true;
    }
    // First evaluated at `t`, not at the time on this computer's clock: evaluated then and again at
    // `t`, the hands would turn from wherever that clock put them, from another place in each picture
    // when its second goes by between the two.
    void Set(std::shared_ptr<const alc::Component> c, const std::map<std::wstring, std::wstring> &values, const SYSTEMTIME &t) {
        const data::Snapshot sample = data::Sample(134070000000000000ull);
        for (Canvas *k : {&apart, &whole}) {
            k->view.SetData(sample);
            k->view.Set(std::make_shared<alc::Instance>(c, values), ClockStyle{}, kUs, false);
            k->view.Tick(t, 134070000000000000ull);
        }
    }
    // Both evaluated at `t`, `clock` seconds into their motion's time.
    void Tick(const SYSTEMTIME &t, double clock) {
        apart.clock = whole.clock = clock;
        for (Canvas *k : {&apart, &whole}) k->view.Tick(t, 134070000000000000ull);
    }
    // Both drawn at `clock`, compared.
    void At(double clock) {
        apart.clock = whole.clock = clock;
        const unsigned a0 = apart.view.Builds(), w0 = whole.view.Builds();
        const std::vector<uint8_t> a = apart.Draw(), w = whole.Draw();
        apartBuilds += apart.view.Builds() - a0;
        wholeBuilds += whole.view.Builds() - w0;
        layers = std::max(layers, apart.view.ApartBytes());
        if (a.size() != w.size() || a.empty()) {
            most = 256;
            return;
        }
        const int before = most;
        last = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            const int d = std::abs((int)a[i] - (int)w[i]);
            if (!d) continue;
            ++bytes;
            last = std::max(last, d);
            if (d > most) most = d, when = clock;
            const int x = (int)((i / 4) % Canvas::kWidth), y = (int)((i / 4) / Canvas::kWidth);
            left = std::min(left, x), right = std::max(right, x), top = std::min(top, y), bottom = std::max(bottom, y);
            if (d <= 2) continue;
            int lo = 255, hi = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= (int)Canvas::kWidth || yy >= (int)Canvas::kHeight) continue;
                    const int v = w[((size_t)yy * Canvas::kWidth + xx) * 4 + i % 4];
                    lo = std::min(lo, v), hi = std::max(hi, v);
                }
            if (a[i] + 24 < lo || a[i] > hi + 24) ++off;
        }
        // With ANIMELOGON_DUMP set to a folder, the two pictures that differ most are written there.
        const char *dir = std::getenv("ANIMELOGON_DUMP");
        if (!dir || most == before) return;
        for (const auto *pic : {&a, &w}) {
            std::vector<uint8_t> png;
            std::wstring why;
            if (image::EncodePng((int)Canvas::kWidth, (int)Canvas::kHeight, pic->data(), pic->size(), &png, &why))
                std::ofstream(std::string(dir) + "/" + name + (pic == &a ? ".apart.png" : ".whole.png"), std::ios::binary)
                    .write((const char *)png.data(), (std::streamsize)png.size());
        }
    }
    std::string name = "both";  // what the pictures dumped are called
    void Say(const char *what) const {
        std::printf("  %s: differ by %d at most (at %.3f s), %d byte(s) in %d,%d-%d,%d, %d not within a pixel; built %u time(s) apart, %u whole;"
                    " %zu KB apart\n",
                    what, most, when, bytes, bytes ? left : 0, bytes ? top : 0, bytes ? right : 0, bytes ? bottom : 0, off, apartBuilds, wholeBuilds,
                    layers / 1024);
    }
};

SYSTEMTIME AtSecond(int second) {
    SYSTEMTIME t = Friday();
    t.wSecond = (WORD)second;
    return t;
}

}  // namespace

TEST(alcmotion_what_moves_only_by_transform_and_opacity_is_moved_as_the_panel_is_put_together) {
    skin::Skin analog;
    CHECK(BuiltInComponent(L"clock_analog", &analog) && analog.format2);
    if (!analog.format2) return;
    // Its shadow, halo, plate and reflection off, then on.
    const std::map<std::wstring, std::wstring> bare = {{L"shadow.opacity", L"0"}, {L"halo.opacity", L"0"}, {L"plate", L"false"}};
    const std::map<std::wstring, std::wstring> dressed = {{L"plate", L"true"}, {L"reflection.edge", L"bottom"}, {L"reflection.angle", L"-20"},
                                                          {L"reflection.blur", L"0.05"}};
    for (bool coverage : {false, true})
        for (const std::wstring sweep : {L"tick", L"sweep"})
            for (const auto *look : {&bare, &dressed}) {
                Both both;
                both.name = std::string("clock-") + (sweep == L"tick" ? "tick-" : "sweep-") + (look == &bare ? "bare-" : "dressed-") +
                            (coverage ? "nothing" : "black");
                CHECK(both.Ready(coverage));
                std::map<std::wstring, std::wstring> values = *look;
                values[L"content.seconds"] = L"true";
                values[L"layout.sweep"] = sweep;
                both.Set(analog.format2, values, AtSecond(30));
                both.At(0.0);
                // Three seconds, each with the hands easing (or sweeping) on to the next: drawn every
                // sixtieth of a second, as the lock screen draws a moving component.
                for (int s = 1; s <= 3; ++s) {
                    both.Tick(AtSecond(30 + s), s);
                    for (int f = 0; f < 60; ++f) both.At(s + f / 60.0);
                }
                char what[96];
                snprintf(what, sizeof what, "clock_analog, %ls seconds, %s, %s", sweep.c_str(), look == &bare ? "bare" : "dressed",
                         coverage ? "over nothing" : "over black");
                both.Say(what);
                // The hands are shapes, replayed through their turn as they would be drawn: the same
                // but for a few pixels on the edges of a thin hand, a level or two off, now and then
                // more from one run to the next as Direct2D cuts the turned shape into triangles.
                CHECK(both.most <= 32 && both.off == 0 && both.bytes <= 2000);
                // Laid out and painted when first drawn, then once a second for the evaluation and once
                // more when the hands stop, rather than for every frame they move.
                CHECK(both.apartBuilds <= 7 && both.wholeBuilds >= 50 && both.layers > 0);
            }

    // A card turning and fading round and round with keyframes, with words on it; and a number on a
    // card going out and the next coming in as it changes ({#key}): rising, or growing.
    const std::wstring dress =
        L"<settings><toggle id=\"plate\" label=\"Plate\" default=\"false\"/><properties><shadow blur=\"0.05\" opacity=\"0.5\" y=\"0.03\"/>"
        L"<shadow id=\"halo\" blur=\"0.3\" opacity=\"0.3\" y=\"0.05\"/><reflection/></properties></settings>"
        L"<div anchor=\"center\" margin=\"0\" size=\"12\" extend=\"shadow halo reflection\" class=\"panel\">"
        L"{#if Settings.plate}<span class=\"plate\"></span>{/if}";
    const std::wstring sheet = L".panel { position: relative } .plate { position: absolute; z-index: -1; inset: -0.3em; background: #303848;"
                               L" border-radius: 0.4em } .card { position: relative; width: 3em; height: 3em; background: #202430; border-radius: 0.2em }";
    const auto spin = Compile(dress + L"<div class=\"card\"><div class=\"spin\"><p>12</p></div><span class=\"dot\"></span></div></div><style>" + sheet +
                              L" .spin { position: absolute; left: 0.5em; top: 0.5em; width: 2em; height: 2em; border-radius: 0.3em;"
                              L" background: linear-gradient(#FF8040, #4080FF); animation: spin 2s linear infinite }"
                              L" .spin p { margin: 0; font-size: 0.8em; text-align: center; color: #FFFFFF }"
                              L" .dot { position: absolute; left: 1.3em; top: 1.3em; width: 0.4em; height: 0.4em; border-radius: 50%; background: #FFFFFF }"
                              L" @keyframes spin { from { rotate: 0deg; opacity: 1 } 50% { opacity: 0.4 } to { rotate: 360deg; opacity: 1 } }</style>");
    const auto flip = Compile(dress + L"<div class=\"card\">{#key Battery.percent}<div class=\"d\" in:rise={{ duration = 0.4 }} out:zoom={{ duration = 0.4 }}>"
                              L"{Battery.percent}</div>{/key}</div></div><style>" + sheet +
                              L" .d { position: absolute; inset: 0; text-align: center; font-size: 1.2em; color: #FFFFFF;"
                              L" text-shadow: 0 0.05em 0.1em #000000 }</style>");
    CHECK(spin && flip);
    if (!spin || !flip) return;
    const std::map<std::wstring, std::wstring> plain = {{L"shadow.opacity", L"0"}, {L"halo.opacity", L"0"}};
    const std::map<std::wstring, std::wstring> full = {{L"plate", L"true"}, {L"reflection.edge", L"bottom"}, {L"reflection.angle", L"-20"},
                                                       {L"reflection.blur", L"0.05"}};
    for (const auto *look : {&plain, &full}) {
        Both both;
        both.name = look == &plain ? "keyframes-bare" : "keyframes-dressed";
        CHECK(both.Ready(false));
        both.Set(spin, *look, AtSecond(30));
        for (int f = 0; f <= 150; ++f) both.At(f / 60.0);
        both.Say(look == &plain ? "keyframes, bare" : "keyframes, dressed");
        // The words on it turn about with it rather than being set on whole pixels at each frame:
        // their edges may stand less than a pixel from where a redraw puts them. The rest is as drawn.
        CHECK(both.off == 0 && both.apartBuilds == 1 && both.layers > 0);
    }
    for (const auto *look : {&plain, &full}) {
        Both both;
        both.name = look == &plain ? "key-bare" : "key-dressed";
        CHECK(both.Ready(false));
        both.Set(flip, *look, AtSecond(30));
        for (Canvas *k : {&both.apart, &both.whole}) k->view.SetData(Battery(50));
        both.Tick(AtSecond(30), 0.0);
        both.At(0.0);
        for (const int percent : {40, 30}) {
            const double start = percent == 40 ? 1.0 : 2.0;
            for (Canvas *k : {&both.apart, &both.whole}) k->view.SetData(Battery(percent));
            both.Tick(AtSecond(30), start);
            for (int f = 0; f < 60; ++f) both.At(start + f / 60.0);
        }
        both.Say(look == &plain ? "{#key} rise and zoom, bare" : "{#key} rise and zoom, dressed");
        // Built when first drawn, then at each change and when it has settled: three times less than
        // the frames it moves for. Once it has, it is drawn as it was.
        CHECK(both.off == 0 && both.apartBuilds <= 5 && both.wholeBuilds >= 40 && both.layers > 0);
        CHECK(both.last == 0);
    }

    // What cannot be drawn apart is built again for each frame, as before: an element in a group
    // faded as a whole, in a filter, in a clip, among words in a line, holding scrolling words; one
    // with a filter of its own, an SVG fading; and anything else moving in the panel, here a width.
    const std::wstring turn = L" @keyframes turn { from { rotate: 0deg; opacity: 1 } to { rotate: 90deg; opacity: 0.5 } }"
                              L" .t { width: 1em; height: 1em; background: #FF8040; animation: turn 1s linear infinite }"
                              L" .tick { animation: turn 1s linear infinite }";
    for (const std::wstring &body : {
             std::wstring(L"<div style=\"opacity: 0.8\"><div class=\"t\"></div></div>"),
             std::wstring(L"<div style=\"filter: blur(0.05em)\"><div class=\"t\"></div></div>"),
             std::wstring(L"<div style=\"overflow: hidden; width: 1.2em; height: 1.2em\"><div class=\"t\"></div></div>"),
             std::wstring(L"<p>a <span class=\"t\" style=\"display: inline-block\"></span> b</p>"),
             std::wstring(L"<div class=\"tick\"><p style=\"max-width: 2em; white-space: nowrap; overflow: hidden; text-overflow: -al-marquee\">"
                          L"words much too long for it</p></div>"),
             std::wstring(L"<div class=\"t\" style=\"filter: brightness(1.5)\"></div>"),
             std::wstring(L"<svg class=\"tick\" viewBox=\"0 0 10 10\" style=\"width: 1em; height: 1em\"><circle cx=\"4\" cy=\"5\" r=\"4\" fill=\"#FFFFFF\"/>"
                          L"<circle cx=\"6\" cy=\"5\" r=\"4\" fill=\"#FF0000\"/></svg>"),
             std::wstring(L"<div class=\"t\"></div><div class=\"w\" style=\"height: 0.5em; background: #FFFFFF; animation: grow 1s linear infinite\"></div>"),
         }) {
        const auto c = Compile(L"<div anchor=\"center\" margin=\"0\" size=\"20\">" + body + L"</div><style>" + turn +
                               L" @keyframes grow { from { width: 1em } to { width: 2em } }</style>");
        CHECK(c != nullptr);
        if (!c) continue;
        Both both;
        CHECK(both.Ready(false));
        both.Set(c, {}, AtSecond(30));
        for (int f = 0; f <= 20; ++f) both.At(f / 60.0);
        if (both.most || both.apartBuilds != both.wholeBuilds || both.layers) both.Say(ToUtf8(body).c_str());
        CHECK(both.most == 0 && both.apartBuilds == both.wholeBuilds && both.layers == 0);
    }
}

TEST(alcmotion_the_flip_clock_flips_as_the_panel_is_put_together) {
    // The built-in flip clock from 09:59 to 10:00, when all four of its cards change: flipping, fading
    // or changing at once, bare and with its shadows, plate and reflection; and with the seconds, from
    // one second to the next. It is drawn as large as on a 1080p display.
    skin::Skin clock;
    CHECK(BuiltInComponent(L"clock_flip", &clock) && clock.format2);
    if (!clock.format2) return;
    auto at = [](WORD hour, WORD minute, WORD second) {
        SYSTEMTIME t = Friday();
        t.wHour = hour, t.wMinute = minute, t.wSecond = second;
        return t;
    };
    const std::map<std::wstring, std::wstring> bare = {{L"p1.size", L"24"}, {L"shadow.opacity", L"0"}, {L"halo.opacity", L"0"}};
    const std::map<std::wstring, std::wstring> dressed = {{L"p1.size", L"24"}, {L"plate", L"true"}, {L"reflection.edge", L"bottom"},
                                                          {L"reflection.angle", L"-20"}, {L"reflection.blur", L"0.05"}};
    const uint64_t utc = 134070000000000000ull;
    // Shown first at `t`, as the lock screen first shows it: set at the clock's own time, then
    // evaluated afresh at `t`, so that nothing eases from one to the other.
    auto start = [&](Canvas &k, const std::map<std::wstring, std::wstring> &values, const SYSTEMTIME &t) {
        k.view.SetData(data::Sample(utc));
        k.view.Set(std::make_shared<alc::Instance>(clock.format2, values), ClockStyle{}, kUs);
        k.view.Restart();
        k.view.Tick(t, utc);
    };
    const char *dump = std::getenv("ANIMELOGON_DUMP");
    for (const std::wstring effect : {L"flip", L"fade", L"none"})
        for (const auto *look : {&bare, &dressed}) {
            Both both;
            both.name = "clock_flip-" + ToUtf8(effect) + (look == &bare ? "-bare" : "-dressed");
            CHECK(both.Ready(false));
            std::map<std::wstring, std::wstring> values = *look;
            values[L"change.effect"] = effect;
            for (Canvas *k : {&both.apart, &both.whole}) start(*k, values, at(9, 59, 30));
            both.At(0.0);
            const std::vector<uint8_t> before = both.apart.Draw();
            // Shown for the first time, it shows the time as it is, not flipping to it.
            CHECK(!both.apart.view.Animating());
            both.Tick(at(10, 0, 0), 1.0);
            const bool moves = effect != L"none", flips = effect == L"flip";
            CHECK(both.apart.view.Animating() == moves);
            auto most = [](const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
                int d = a.size() == b.size() ? 0 : 256;
                for (size_t i = 0; i < a.size() && i < b.size(); ++i) d = std::max(d, std::abs((int)a[i] - (int)b[i]));
                return d;
            };
            // A flip begins as the old time stood: nothing of the new one shows through the translucent
            // card that covers it, nor is the card's colour laid over itself.
            if (flips) {
                both.At(1.0);
                const int d = most(both.apart.Draw(), before);
                if (d > 2) std::printf("  %s: the flip's first moment differs from the old time by %d\n", both.name.c_str(), d);
                CHECK(d <= 2);
            }
            std::vector<uint8_t> quarter;
            for (int f = 0; f < 60; ++f) {
                both.At(1.0 + f / 60.0);
                const std::vector<uint8_t> a = both.apart.Draw();
                if (f == 9) quarter = a;
                // With ANIMELOGON_DUMP set, a frame every tenth of a second of the bare flip and fade.
                if (dump && look == &bare && moves && f % 6 == 0) {
                    std::vector<uint8_t> png;
                    std::wstring why;
                    char file[64];
                    snprintf(file, sizeof file, "/%s-%02d.png", both.name.c_str(), f / 6);
                    if (image::EncodePng((int)Canvas::kWidth, (int)Canvas::kHeight, a.data(), a.size(), &png, &why))
                        std::ofstream(std::string(dump) + file, std::ios::binary).write((const char *)png.data(), (std::streamsize)png.size());
                }
            }
            CHECK(!both.apart.view.Animating());
            char what[96];
            snprintf(what, sizeof what, "clock_flip, %ls, %s", effect.c_str(), look == &bare ? "bare" : "dressed");
            both.Say(what);
            // On its way the picture is neither the old time nor the new one; then it is the new one,
            // as drawn when first shown at 10:00 but for rounding.
            Canvas fresh;
            CHECK(fresh.Ready());
            start(fresh, values, at(10, 0, 0));
            const std::vector<uint8_t> after = fresh.Draw(), settled = both.apart.Draw();
            const int off = most(after, settled);
            if (off) std::printf("  %s: settled differs from a fresh 10:00 by %d\n", both.name.c_str(), off);
            CHECK(before != after && off <= 2);
            if (moves) CHECK(quarter != before && quarter != after);
            // A fade is laid out and painted as it starts and as it ends, not for each frame of it. A
            // flip is for each frame while it runs, as what moves in it moves inside a window, and not
            // once it has ended. Either way it is drawn as a redraw would draw it.
            if (flips) CHECK(both.apartBuilds == both.wholeBuilds && both.apartBuilds >= 30 && both.apartBuilds <= 42);
            else if (moves) CHECK(both.apartBuilds <= 4 && both.wholeBuilds >= 30 && both.layers > 0);
            else CHECK(both.apartBuilds == both.wholeBuilds && both.apartBuilds <= 2 && both.layers == 0);
            CHECK(both.off == 0 && both.last == 0);
        }

    // The seconds, flipping each second for three seconds, over nothing as the lock screen draws:
    // built for each frame of a flip and not between them.
    Both both;
    CHECK(both.Ready(true));
    std::map<std::wstring, std::wstring> values = bare;
    values[L"content.seconds"] = L"true";
    for (Canvas *k : {&both.apart, &both.whole}) start(*k, values, at(9, 59, 57));
    both.At(0.0);
    for (int s = 1; s <= 3; ++s) {
        both.Tick(at(s < 3 ? 9 : 10, s < 3 ? 59 : 0, (WORD)((57 + s) % 60)), s);
        for (int f = 0; f < 60; ++f) both.At(s + f / 60.0);
    }
    both.Say("clock_flip, seconds, over nothing");
    CHECK(both.apartBuilds == both.wholeBuilds && both.apartBuilds >= 90 && both.apartBuilds <= 3 * 42 && both.off == 0 && both.last == 0);
}

TEST(alcmotion_the_record_turns_as_the_panel_is_put_together) {
    // The built-in record, drawn as large as on a 1080p display: playing for two seconds, paused for
    // two, then playing again. Its label turns 33.3 times a minute while it plays and holds its angle
    // while paused, taking up from there; its arm swings off the grooves as it pauses and back as it
    // plays. Drawn both with what moves drawn apart and with the panel built again for each frame.
    skin::Skin vinyl;
    CHECK(BuiltInComponent(L"vinyl", &vinyl) && vinyl.format2);
    if (!vinyl.format2) return;
    // Where the energy saver pauses the components' animation, it holds still as a whole.
    CHECK(vinyl.format2->paused == alc::Paused::Pause);
    const uint64_t utc = 134070000000000000ull;
    data::Snapshot paused = data::Sample(utc);
    paused.media.state = data::MediaState::Paused;
    // The label's angle and the arm's, as drawn last: the element that plays keyframes, and the one
    // that turns without.
    auto angles = [](Canvas &k, float *label, float *arm) {
        *label = *arm = -1.0f;
        const skin::Resolved &drawn = k.view.Drawn();
        if (drawn.panels.empty() || !drawn.panels[0].root) return;
        boxes::Find(*drawn.panels[0].root, [&](const skin::Box &b) {
            if (b.kind == skin::Box::Kind::Element && b.style.rotate) (b.animations.empty() ? *arm : *label) = *b.style.rotate;
            return false;
        });
    };
    // The label's angle after `seconds` of playing: a turn in 60 / 33.3 seconds.
    auto turned = [](double seconds) { return (float)std::fmod(seconds * 33.3 / 60.0 * 360.0, 360.0); };
    auto about = [](float a, float b) { return std::fabs(a - b) < 1.0f; };
    Both both;
    both.name = "vinyl";
    CHECK(both.Ready(false));
    both.Set(vinyl.format2, {{L"p1.size", L"18"}}, AtSecond(30));
    float label = 0, arm = 0;
    both.At(0.0);
    angles(both.apart, &label, &arm);
    CHECK(about(label, 0.0f) && about(arm, 24.0f));
    // Playing: the label turns, the panel laid out and painted once rather than for every frame.
    for (int f = 1; f <= 120; ++f) both.At(f / 60.0);
    angles(both.apart, &label, &arm);
    if (!about(label, turned(2.0))) std::printf("  vinyl: the label at %.1f degrees after 2 s, not %.1f\n", label, turned(2.0));
    CHECK(about(label, turned(2.0)) && about(arm, 24.0f) && both.apart.view.Animating());
    both.Say("vinyl, playing");
    CHECK(both.off == 0 && both.apartBuilds <= 2 && both.wholeBuilds >= 100 && both.layers > 0);
    // Paused: the label stays where it was, the arm swings to just past the edge, built as the swing
    // starts and as it ends; then there is nothing to draw.
    const unsigned apart = both.apartBuilds, whole = both.wholeBuilds;
    for (Canvas *k : {&both.apart, &both.whole}) k->view.SetData(paused);
    both.Tick(AtSecond(30), 2.0);
    for (int f = 0; f <= 60; ++f) both.At(2.0 + f / 60.0);
    angles(both.apart, &label, &arm);
    CHECK(about(label, turned(2.0)) && about(arm, 5.0f) && !both.apart.view.Animating());
    both.Say("vinyl, pausing");
    CHECK(both.off == 0 && both.apartBuilds - apart <= 4 && both.wholeBuilds - whole >= 40);
    const std::vector<uint8_t> still = both.apart.Draw();
    both.At(4.0);
    CHECK(both.apart.Draw() == still);
    // Playing again from 4 s: the label takes up from its angle, the arm swings back.
    for (Canvas *k : {&both.apart, &both.whole}) k->view.SetData(data::Sample(utc));
    both.Tick(AtSecond(30), 4.0);
    for (int f = 0; f <= 60; ++f) both.At(4.0 + f / 60.0);
    angles(both.apart, &label, &arm);
    if (!about(label, turned(3.0))) std::printf("  vinyl: the label at %.1f degrees after 3 s of playing, not %.1f\n", label, turned(3.0));
    CHECK(about(label, turned(3.0)) && about(arm, 24.0f) && both.apart.view.Animating());
    both.Say("vinyl, playing again");
    CHECK(both.off == 0);
}

TEST(alcmotion_glass_blurs_and_blend_mixes_what_is_under) {
    // Stripes one pixel wide: blurred, they average to grey.
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.resize((size_t)640 * 360 * 4);
    for (UINT y = 0; y < 360; ++y)
        for (UINT x = 0; x < 640; ++x) {
            uint8_t *p = &background.bgra[((size_t)y * 640 + x) * 4];
            const uint8_t v = (x % 2) ? 255 : 0;
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
        }
    SkinPreview preview;
    auto draw = [&](const std::wstring &markup, Picture *out, std::vector<SkinView::Bound> *bounds) {
        const auto c = Compile(markup);
        return c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true,
                                   ClockStyle{}, kUs, Friday(), out, bounds);
    };
    Picture glass;
    std::vector<SkinView::Bound> bounds;
    CHECK(draw(L"<div anchor=\"center\" size=\"10\" style=\"padding: 1em 2em; border-radius: 0.3em; backdrop-filter: blur(0.15em)\">"
               L"<p style=\"color: #FF0000\">.</p></div>",
               &glass, &bounds));
    // Inside the plate, beside the dot: grey, not stripes.
    const D2D1_RECT_F p = bounds.empty() ? D2D1::RectF() : bounds[0].rect;
    const int y = (int)std::lround((p.top + p.bottom) / 2), x = (int)std::lround(p.left + 0.5f * 36);
    if (y > 0 && y < 360 && x > 1 && x < 638) {
        const uint8_t *a = &glass.bgra[((size_t)y * 640 + x) * 4], *b = &glass.bgra[((size_t)y * 640 + x + 1) * 4];
        CHECK(std::abs((int)a[1] - (int)b[1]) < 40 && a[1] > 80 && a[1] < 180);
    } else {
        CHECK(false);
    }
    // Far from it: the stripes as they were.
    const uint8_t *far0 = &glass.bgra[(10 * 640 + 10) * 4], *far1 = &glass.bgra[(10 * 640 + 11) * 4];
    CHECK(std::abs((int)far0[1] - (int)far1[1]) > 200);

    // Multiplied over the stripes, red leaves the white ones red and the black ones black.
    Picture multiplied;
    CHECK(draw(L"<div anchor=\"center\" size=\"20\" style=\"mix-blend-mode: multiply\"><div style=\"width: 2em; height: 2em; background: #FF0000\"></div></div>",
               &multiplied, nullptr));
    const uint8_t *white = &multiplied.bgra[(180 * 640 + 321) * 4], *black = &multiplied.bgra[(180 * 640 + 320) * 4];
    CHECK(white[2] > 240 && white[1] < 20 && white[0] < 20);
    CHECK(black[2] < 20 && black[1] < 20);
}

TEST(alcmotion_glass_over_nothing_takes_the_place_of_what_is_under_it) {
    // Drawn over nothing, as the settings app draws a layer of components for a wallpaper it plays
    // itself: under the glass, stripes of white and of nothing. The glass takes their place with
    // their blur, an even half-white, rather than laying it over them, through which the white
    // stripes would still show.
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (UINT y = 0; y < 360; ++y)
        for (UINT x = 1; x < 640; x += 2) {
            uint8_t *p = &background.bgra[((size_t)y * 640 + x) * 4];
            p[0] = p[1] = p[2] = p[3] = 255;
        }
    SkinPreview preview;
    const auto c = Compile(L"<div anchor=\"center\" size=\"10\" style=\"padding: 1em 2em; backdrop-filter: blur(0.15em)\">"
                           L"<p style=\"color: #FF0000\">.</p></div>");
    Picture out;
    std::vector<SkinView::Bound> bounds;
    CHECK(c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true,
                              ClockStyle{}, kUs, Friday(), &out, &bounds, true) &&
          !bounds.empty());
    if (bounds.empty()) return;
    const D2D1_RECT_F p = bounds[0].rect;
    const int y = (int)std::lround((p.top + p.bottom) / 2), x = (int)std::lround(p.left + 0.5f * 36);
    if (y > 0 && y < 360 && x > 1 && x < 638) {
        const uint8_t *a = &out.bgra[((size_t)y * 640 + x) * 4], *b = &out.bgra[((size_t)y * 640 + x + 1) * 4];
        if (std::abs((int)a[3] - (int)b[3]) >= 40) std::printf("  glass over nothing: alpha %d beside %d\n", a[3], b[3]);
        CHECK(std::abs((int)a[3] - (int)b[3]) < 40 && a[3] > 80 && a[3] < 180);
    } else {
        CHECK(false);
    }
    // Far from it, the stripes as they were.
    CHECK(out.bgra[(10 * 640 + 10) * 4 + 3] == 0 && out.bgra[(10 * 640 + 11) * 4 + 3] == 255);
}

TEST(alcmotion_glass_is_told_and_gathers_from_beside_it) {
    // A box of glass on black: told where it is, with its corners and its filters in pixels, for a
    // page that lays a picture of it over a wallpaper of its own (SkinView::Glasses).
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    SkinPreview preview;
    const auto c = Compile(L"<div anchor=\"center\" size=\"10\" style=\"padding: 1em 2em; border-radius: 0.5em; "
                           L"backdrop-filter: blur(0.5em) saturate(1.5)\"><p style=\"color: #FF0000\">.</p></div>");
    auto draw = [&](Picture *out, std::vector<SkinView::Bound> *bounds) {
        return c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true,
                                   ClockStyle{}, kUs, Friday(), out, bounds);
    };
    Picture out;
    std::vector<SkinView::Bound> bounds;
    CHECK(draw(&out, &bounds) && !bounds.empty());
    if (bounds.empty()) return;
    const D2D1_RECT_F box = bounds[0].rect;
    const std::vector<SkinView::Glass> told = preview.Glasses();
    CHECK(told.size() == 1);
    if (told.size() == 1) {
        const D2D1_RECT_F &g = told[0].area.rect;
        CHECK(std::abs(g.left - box.left) < 1.0f && std::abs(g.top - box.top) < 1.0f && std::abs(g.right - box.right) < 1.0f &&
              std::abs(g.bottom - box.bottom) < 1.0f);
        // The panel's em is 10 % of 360 pixels.
        CHECK(std::abs(told[0].area.radiusX - 18.0f) < 0.01f && std::abs(told[0].area.radiusY - 18.0f) < 0.01f);
        CHECK(told[0].filter == L"blur(18.00px) saturate(1.5000)");
        CHECK(told[0].opacity == 1.0f);
    }

    // White beside its left edge, black under it: the blur gathers the white into the glass's own
    // edge, as it would from anything beside it, rather than stopping at the edge.
    const int left = (int)std::lround(box.left), middle = (int)std::lround((box.top + box.bottom) / 2);
    for (UINT y = 0; y < 360; ++y)
        for (int x = 0; x < left && x < 640; ++x) {
            uint8_t *p = &background.bgra[((size_t)y * 640 + x) * 4];
            p[0] = p[1] = p[2] = 255;
        }
    CHECK(draw(&out, nullptr));
    if (left + 2 < 640 && middle > 0 && middle < 360) {
        const uint8_t *edge = &out.bgra[((size_t)middle * 640 + left + 2) * 4];
        if (edge[1] <= 60) std::printf("  glass: %d just inside the edge, beside white\n", edge[1]);
        CHECK(edge[1] > 60);
    }
}

TEST(alcmotion_a_bevel_bends_what_is_under_glass) {
    // A plate of liquid glass, clear of all it has but its bevel, over black with one white line down it, as
    // far in from the plate's left edge as the very edge is told to show.
    const auto c = Compile(L"<settings><backdrop opacity=\"1\" shape=\"plate\" fill=\"liquid\" glass-tint=\"0\" sheen=\"0\" dispersion=\"0\" radius=\"0.2\"/></settings>"
                           L"<div anchor=\"center\" size=\"10\" extend=\"backdrop\" style=\"width: 8em; height: 5em\"></div>");
    CHECK(c != nullptr);
    if (!c) return;
    const auto drawn = [&](const std::map<std::wstring, std::wstring> &values, const std::function<bool(double, double)> &white, Picture *out) {
        Picture background;
        background.width = 1280, background.height = 720;
        background.bgra.assign((size_t)1280 * 720 * 4, 0);
        for (UINT y = 0; y < 720; ++y)
            for (UINT x = 0; x < 1280; ++x) {
                uint8_t *p = &background.bgra[((size_t)y * 1280 + x) * 4];
                p[0] = p[1] = p[2] = white && white(x + 0.5, y + 0.5) ? 255 : 0, p[3] = 255;
            }
        SkinPreview preview;
        std::vector<SkinView::Glass> told;
        if (preview.Render(background, std::make_shared<alc::Instance>(c, values), true, ClockStyle{}, kUs, Friday(), out)) told = preview.Glasses();
        CHECK(told.size() <= 1);
        return told.empty() ? SkinView::Glass{} : told[0];
    };
    for (const wchar_t *turn : {L"0", L"90", L"25"}) {
        Picture out;
        const SkinView::Glass g = drawn({{L"p1.rotate", turn}}, nullptr, &out);
        const D2D1_RECT_F &r = g.area.rect;
        const double cx = (r.left + r.right) / 2.0, cy = (r.top + r.bottom) / 2.0, left = (r.left - r.right) / 2.0;
        const double angle = g.rotate * 3.14159265358979 / 180.0, cosine = std::cos(angle), sine = std::sin(angle);
        CHECK(g.lens && g.lens.width > 8.0f && g.lens.bend > g.lens.width && g.filter.empty());
        // Across the plate from its left edge, whichever way that is now.
        const auto line = [&](double x, double y) { return std::abs((x - cx) * cosine + (y - cy) * sine - (left + g.lens.bend - 1.0)) < 3.0; };
        // How white it is `in` pixels in from that edge, half way along it.
        const auto at = [&](const Picture &p, double in) {
            const double u = left + in;
            const size_t i = ((size_t)std::floor(cy + u * sine) * 1280 + (size_t)std::floor(cx + u * cosine)) * 4;
            return i + 1 < p.bgra.size() ? (int)p.bgra[i + 1] : -1;
        };
        drawn({{L"p1.rotate", turn}}, line, &out);
        if (at(out, 2.5) <= 150) std::printf("  bevel turned %ls: %d at its edge, the line %.1f in\n", turn, at(out, 2.5), g.lens.bend);
        CHECK(at(out, 2.5) > 150);                       // the edge shows the line
        CHECK(at(out, g.lens.bend - 1.0) > 200);         // which is seen where it is as well, past the bevel
        CHECK(at(out, g.lens.bend + 12.0) < 20 && at(out, -4.0) < 20);
        // Flat and without a blur, it is no glass, and shows it there alone.
        CHECK(!drawn({{L"p1.rotate", turn}, {L"backdrop.refraction", L"0"}}, line, &out).lens);
        CHECK(at(out, 2.5) < 20 && at(out, g.lens.bend - 1.0) > 200);
    }
    // On a plate too small for it the bevel is smaller, and what it bends stays on its own side of the middle.
    const auto thin = Compile(L"<settings><backdrop opacity=\"1\" shape=\"plate\" fill=\"liquid\" refraction=\"2\" padding-x=\"0\" padding-y=\"0\"/></settings>"
                               L"<div anchor=\"center\" size=\"4\" extend=\"backdrop\" style=\"width: 8em; height: 1em\"></div>");
    Picture background, out;
    background.width = 1280, background.height = 720;
    background.bgra.assign((size_t)1280 * 720 * 4, 255);
    SkinPreview preview;
    CHECK(thin && preview.Render(background, std::make_shared<alc::Instance>(thin, std::map<std::wstring, std::wstring>{}), true, ClockStyle{}, kUs, Friday(), &out));
    const std::vector<SkinView::Glass> told = preview.Glasses();
    CHECK(told.size() == 1);
    if (told.size() != 1) return;
    const float half = (told[0].area.rect.bottom - told[0].area.rect.top) / 2.0f;
    CHECK(told[0].lens && told[0].lens.width < half && told[0].lens.bend <= half);
}

TEST(alcmotion_images_fit_and_mask) {
    // Images come from the component's folder; here a red strip 4:1 drawn into a square box.
    struct Strip : alc::Images {
        bool Load(const std::wstring &, int *w, int *h, std::vector<uint8_t> *bgra) const override {
            *w = 40, *h = 10;
            bgra->assign((size_t)40 * 10 * 4, 0);
            for (size_t i = 0; i < bgra->size(); i += 4) (*bgra)[i + 2] = (*bgra)[i + 3] = 255;
            return true;
        }
    };
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    SkinPreview preview;
    auto reds = [&](const std::wstring &style) {
        const auto c = Compile(L"<div anchor=\"center\" size=\"20\"><img src=\"assets/a.png\" style=\"width: 2em; height: 2em; " + style + L"\"/></div>");
        Picture out;
        int n = 0;
        if (c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}, std::make_shared<Strip>()),
                                true, ClockStyle{}, kUs, Friday(), &out))
            for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) n += out.bgra[i + 2] > 128;
        return n;
    };
    const float em = 72.0f;
    const int contain = reds(L"object-fit: contain");
    const int cover = reds(L"object-fit: cover");
    const int circle = reds(L"object-fit: cover; border-radius: 50%");
    CHECK(Near((float)contain, 2 * em * 0.5f * em, 300.0f));  // a 4:1 strip across the square
    CHECK(Near((float)cover, 4 * em * em, 400.0f));           // the whole square
    CHECK(Near((float)circle, 3.14159f * em * em, 400.0f));   // the circle inside it
}

TEST(alcmotion_images_keep_both_written_sides_in_flex) {
    // A red square picture in a box 4em wide and 1em tall, stretched to fill it: written both ways,
    // the box keeps both sides in a block, a row and a column alike. Only a side left auto follows
    // the picture's own proportions.
    struct Square : alc::Images {
        bool Load(const std::wstring &, int *w, int *h, std::vector<uint8_t> *bgra) const override {
            *w = 10, *h = 10;
            bgra->assign((size_t)10 * 10 * 4, 0);
            for (size_t i = 0; i < bgra->size(); i += 4) (*bgra)[i + 2] = (*bgra)[i + 3] = 255;
            return true;
        }
    };
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    SkinPreview preview;
    auto reds = [&](const std::wstring &parent, const std::wstring &style) {
        const auto c = Compile(L"<div anchor=\"center\" size=\"20\" style=\"" + parent + L"\"><img src=\"assets/a.png\" style=\"object-fit: fill; " +
                               style + L"\"/></div>");
        Picture out;
        int n = 0;
        if (c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}, std::make_shared<Square>()),
                                true, ClockStyle{}, kUs, Friday(), &out))
            for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) n += out.bgra[i + 2] > 128;
        return n;
    };
    const float em = 72.0f, band = 4 * em * em;
    for (const wchar_t *parent : {L"display: block", L"display: flex", L"display: flex; flex-direction: column",
                                  L"display: flex; flex-direction: column; align-items: center"}) {
        const int both = reds(parent, L"width: 4em; height: 1em");
        const int ratio = reds(parent, L"width: 4em; height: 1em; aspect-ratio: 1");
        if (!Near((float)both, band, 400.0f) || !Near((float)ratio, band, 400.0f))
            std::printf("  %ls: %d and %d red pixels, %d wanted\n", parent, both, ratio, (int)band);
        CHECK(Near((float)both, band, 400.0f));
        CHECK(Near((float)ratio, band, 400.0f));
    }
    // A width alone: as tall as the square picture makes it, in a row too.
    CHECK(Near((float)reds(L"display: flex; align-items: flex-start", L"width: 2em"), 4 * em * em, 400.0f));
}

namespace {

// Four by four pixels: red for a tenth of a second, then blue for a fifth, round and round.
const std::vector<uint8_t> kTwoFrameGif = {
    0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x04, 0x00, 0x04, 0x00, 0x91, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00,
    0xFF, 0x00, 0x00, 0x00, 0x00, 0x21, 0xFF, 0x0B, 0x4E, 0x45, 0x54, 0x53, 0x43, 0x41, 0x50, 0x45, 0x32, 0x2E, 0x30, 0x03,
    0x01, 0x00, 0x00, 0x00, 0x21, 0xF9, 0x04, 0x04, 0x0A, 0x00, 0x00, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x04,
    0x00, 0x00, 0x02, 0x0A, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x00, 0x01, 0x02, 0x05, 0x00, 0x21, 0xF9, 0x04, 0x04, 0x14,
    0x00, 0x00, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x04, 0x00, 0x00, 0x02, 0x0A, 0x4C, 0x98, 0x30, 0x61, 0xC2,
    0x84, 0x09, 0x13, 0x26, 0x05, 0x00, 0x3B};

// A component's images as the GIF above decodes, frame by frame.
struct Animated : alc::Images {
    std::vector<image::Picture> frames;
    std::vector<int> delays;
    Animated() {
        std::wstring why;
        DecodeFrames(L"assets/a.gif", kTwoFrameGif, &frames, &delays, &why);
    }
    bool Load(const std::wstring &asset, int *w, int *h, std::vector<uint8_t> *bgra) const override { return LoadFrame(asset, 0, w, h, bgra); }
    std::vector<int> Delays(const std::wstring &) const override { return delays; }
    bool LoadFrame(const std::wstring &, size_t index, int *w, int *h, std::vector<uint8_t> *bgra) const override {
        if (index >= frames.size()) return false;
        *w = frames[index].width, *h = frames[index].height, *bgra = frames[index].bgra;
        return true;
    }
};

}  // namespace

TEST(alcmotion_gif_frames_decode_store_and_play) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::vector<image::Picture> frames;
    std::vector<int> delays;
    std::wstring why;
    CHECK(DecodeFrames(L"assets/a.gif", kTwoFrameGif, &frames, &delays, &why) && frames.size() == 2);
    CHECK(delays == std::vector<int>({100, 200}));
    if (frames.size() == 2) {
        CHECK(frames[0].width == 4 && frames[0].height == 4 && frames[1].width == 4);
        CHECK(frames[0].bgra[2] == 255 && frames[0].bgra[0] == 0 && frames[0].bgra[3] == 255);  // red
        CHECK(frames[1].bgra[0] == 255 && frames[1].bgra[2] == 0);                             // blue
    }
    // A still picture is one frame.
    std::vector<uint8_t> png, white((size_t)4 * 4 * 4, 255);
    CHECK(image::EncodePng(4, 4, white.data(), white.size(), &png, &why));
    CHECK(DecodeFrames(L"assets/w.png", png, &frames, &delays, &why) && frames.size() == 1 && delays.empty());

    // Where an import keeps the frames, and what the elevated helper lets be there.
    CHECK(alc::FrameFile(L"D:\\c", L"assets/a.gif", 0) == L"D:\\c\\images\\a.gif.bmp");
    CHECK(alc::FrameFile(L"D:\\c", L"assets/x/a.gif", 2) == L"D:\\c\\images\\x\\a.gif.2.bmp");
    CHECK(alc::DelaysFile(L"D:\\c", L"assets/a.gif") == L"D:\\c\\images\\a.gif.frames");
    CHECK(alc::ImagePartOf(L"images/a.gif.bmp") == alc::ImagePart::Image);
    CHECK(alc::ImagePartOf(L"images/x/a.gif.17.bmp") == alc::ImagePart::Frame);
    CHECK(alc::ImagePartOf(L"images/a.gif.frames") == alc::ImagePart::Delays);
    CHECK(alc::ImagePartOf(L"images/a.gif.256.bmp") == alc::ImagePart::None);  // more frames than may be
    CHECK(alc::ImagePartOf(L"images/a.gif.01.bmp") == alc::ImagePart::None);
    CHECK(alc::ImagePartOf(L"images/a.gif.0.bmp") == alc::ImagePart::None);  // the first frame has no number
    CHECK(alc::ImagePartOf(L"images/a.txt.frames") == alc::ImagePart::None);
    CHECK(alc::ImagePartOf(L"images/a.gif.x.bmp") == alc::ImagePart::None);
    CHECK(alc::ImagePartOf(L"images/../a.gif.bmp") == alc::ImagePart::None);
    CHECK(alc::ImagePartOf(L"assets/a.gif") == alc::ImagePart::None);
    std::vector<int> d;
    CHECK(alc::ParseDelays("100\n200\n", &d) && d == std::vector<int>({100, 200}));
    CHECK(alc::WriteDelays({100, 200}) == "100\n200\n");
    CHECK(!alc::ParseDelays("100\n", &d));          // one frame is no animation
    CHECK(!alc::ParseDelays("100\n200", &d));       // every line ends
    CHECK(!alc::ParseDelays("5\n100\n", &d));       // too short a time
    CHECK(!alc::ParseDelays("0100\n100\n", &d));
    CHECK(!alc::ParseDelays("100\r\n200\n", &d));
    CHECK(!alc::ParseDelays("100\n\n200\n", &d));
    CHECK(!alc::ParseDelays("70000\n100\n", &d));

    // It plays round and round on the clock, drawn again only when its frame changes.
    Canvas c;
    CHECK(c.Show(L"<div anchor=\"center\" size=\"20\"><img src=\"assets/a.gif\" style=\"height: 2em\"/></div>", 50,
                 std::make_shared<Animated>()));
    auto colour = [&](const std::vector<uint8_t> &px) {
        const size_t i = ((size_t)(Canvas::kHeight / 2) * Canvas::kWidth + Canvas::kWidth / 2) * 4;
        return px.size() > i + 2 ? (px[i + 2] > 200 ? L'r' : px[i] > 200 ? L'b' : L'?') : L'-';
    };
    c.clock = 0.0;
    CHECK(colour(c.Draw()) == L'r' && !c.view.Animating());
    c.clock = 0.05;
    CHECK(!c.view.Animating());
    c.clock = 0.15;
    CHECK(c.view.Animating() && colour(c.Draw()) == L'b' && !c.view.Animating());
    c.clock = 0.35;  // a tenth and a fifth: round again
    CHECK(c.view.Animating() && colour(c.Draw()) == L'r');
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(alcmotion_panels_take_the_users_place_and_size) {
    // How a panel may be resized is a word.
    CHECK(Fails(L"<div resize={\"none\"}>a</div>", L"resize is scale, none or free"));
    CHECK(Fails(L"<div resize=\"stretch\">a</div>", L"resize is scale, none or free"));
    CHECK(Fails(L"<div label={\"Clock\"}>a</div>", L"a panel's label is written as words"));
    CHECK(Fails(L"<div><p anchor=\"top\">a</p></div>", L"is a panel's: write it on a <div> at the top of the markup"));
    // What a panel holds reads its box; nothing outside a panel does.
    CHECK(Fails(L"{#if Panel.width}<div>a</div>{/if}", L"Panel is not something the markup reads"));

    // The panels in the order written, those in blocks counted.
    const auto c = Compile(L"<div label=\"Clock\">a</div>"
                           L"{#if false}<div resize=\"none\">b</div>{/if}"
                           L"<div resize=\"free\" width=\"3\" height=\"2\" anchor=\"bottom-right\" size={4 + 2}>"
                           L"<div style=\"width: 1em; height: 1em; background: #FF0000\" "
                           L"style:margin-left={Panel.width / 2 - 0.5 .. 'em'} style:margin-top={Panel.height / 2 - 0.5 .. 'em'}></div>"
                           L"</div>");
    CHECK(c && c->panels.size() == 3);
    if (!c || c->panels.size() != 3) return;
    CHECK(c->panels[0].label == L"Clock" && c->panels[0].resize == alc::Resize::Scale);
    CHECK(c->panels[1].resize == alc::Resize::None && c->panels[2].resize == alc::Resize::Free);
    CHECK(alc::IsPlacement(*c, L"p1.anchor") && alc::IsPlacement(*c, L"p1.size") && !alc::IsPlacement(*c, L"p1.width"));
    CHECK(alc::IsPlacement(*c, L"p2.offset-x") && alc::IsPlacement(*c, L"p2.margin") && !alc::IsPlacement(*c, L"p2.size"));
    CHECK(alc::IsPlacement(*c, L"p3.width") && alc::IsPlacement(*c, L"p3.height") && alc::IsPlacement(*c, L"p3.size"));
    for (const wchar_t *key : {L"p4.anchor", L"p0.anchor", L"p01.anchor", L"p1.opacity", L"p1.l1.t1.color", L"p1", L"p1."})
        CHECK(!alc::IsPlacement(*c, key));

    // What the settings app lists, takes and shows: the user's value, else what the markup gives
    // the panel now, else the default.
    const skin::Skin s = skin::FromFormat2(c, L"");
    const std::vector<skin::Part> parts = skin::Parts(s);
    CHECK(parts.size() == 3);
    if (parts.size() != 3) return;
    auto keys = [](const skin::Part &p) {
        std::wstring out;
        for (const skin::Adjustment &a : p.adjustments) out += a.key.substr(a.key.find(L'.') + 1) + L" ";
        return out;
    };
    CHECK(parts[0].key == L"p1" && parts[0].label == L"Clock" && parts[1].label == L"面板 2");
    // Every panel can be turned and tilted, and its entrance delayed, as it can be moved, whatever it says about its size.
    CHECK(keys(parts[0]) == L"anchor offset-x offset-y margin size rotate rotate-y rotate-x perspective plane reflection-plane delay pin ");
    CHECK(keys(parts[1]) == L"anchor offset-x offset-y margin rotate rotate-y rotate-x perspective plane reflection-plane delay pin ");
    CHECK(keys(parts[2]) == L"anchor offset-x offset-y margin size width height rotate rotate-y rotate-x perspective plane reflection-plane delay pin ");
    CHECK(skin::Accepts(s, L"p3.width", L"5") && !skin::Accepts(s, L"p3.width", L"500"));
    CHECK(skin::Accepts(s, L"p1.anchor", L"bottom-left") && !skin::Accepts(s, L"p1.anchor", L"middle"));
    CHECK(!skin::Accepts(s, L"p2.size", L"10") && !skin::Accepts(s, L"p1.l1.t1.color", L"#FF0000"));
    auto adjustment = [&](const std::wstring &key) {
        for (const skin::Part &p : parts)
            for (const skin::Adjustment &a : p.adjustments)
                if (a.key == key) return a;
        return skin::Adjustment{};
    };
    CHECK(skin::Effective(s, {}, adjustment(L"p3.size")) == L"6");
    CHECK(skin::Effective(s, {}, adjustment(L"p3.anchor")) == L"bottom-right");
    CHECK(skin::Effective(s, {}, adjustment(L"p3.width")) == L"3");
    CHECK(skin::Effective(s, {}, adjustment(L"p1.margin")) == L"7");
    CHECK(skin::Effective(s, {}, adjustment(L"p2.anchor")) == L"top");  // not drawn now
    CHECK(skin::Effective(s, {{L"p3.size", L"8"}}, adjustment(L"p3.size")) == L"8");
    // A panel not drawn now shows what its markup writes as plain values, and the default where it
    // writes an expression or nothing.
    const auto hidden = Compile(L"{#if false}<div anchor=\"center\" size=\"6\" margin={2 + 2}>a</div>{/if}");
    CHECK(hidden && hidden->panels.size() == 1);
    if (hidden && hidden->panels.size() == 1) {
        const skin::Skin h = skin::FromFormat2(hidden, L"");
        const std::vector<skin::Part> hp = skin::Parts(h);
        auto effective = [&](const std::wstring &key) {
            for (const skin::Adjustment &a : hp.front().adjustments)
                if (a.key == key) return skin::Effective(h, {}, a);
            return std::wstring(L"none");
        };
        CHECK(effective(L"p1.size") == L"6" && effective(L"p1.anchor") == L"center");
        CHECK(effective(L"p1.margin") == skin::Effective(s, {}, adjustment(L"p2.margin")));
        CHECK(effective(L"p1.offset-x") == L"0");
    }

    // Rendered: the user's values win over the markup's, a size the panel does not let change
    // stays, and each panel says which of the markup's it is.
    const auto d = Compile(L"<div resize=\"none\" size=\"5\">a</div>"
                           L"{#if false}<div>b</div>{/if}"
                           L"<div anchor=\"top\">c</div>");
    CHECK(d != nullptr);
    if (!d) return;
    const skin::Resolved r = alc::Instance(d, {{L"p1.size", L"30"}, {L"p1.anchor", L"left"}, {L"p3.offset-x", L"12.5"}}).Render(At());
    CHECK(r.panels.size() == 2);
    if (r.panels.size() == 2) {
        CHECK(r.panels[0].part == 1 && r.panels[0].size == 5.0f && r.panels[0].anchor == 3);
        CHECK(r.panels[1].part == 3 && r.panels[1].offsetX == 12.5f);
    }

    // Drawn: moved, made larger and its box widened, what it holds placed by the new box.
    const std::wstring box = L"<div resize=\"free\" width=\"2\" height=\"2\" anchor=\"top-left\" margin=\"0\" size=\"10\">"
                             L"<div style=\"margin-top: 0.5em; width: 1em; height: 1em; background: #FF0000\" "
                             L"style:margin-left={Panel.width - 1 .. 'em'}></div></div>";
    Canvas plain;
    CHECK(plain.Show(box));
    plain.Draw();
    const D2D1_RECT_F was = plain.BoundOf(L"p1");
    CHECK(Near(was.left, 0, 1.5f) && Near(was.right - was.left, 72, 1.5f));
    Canvas placed;
    CHECK(placed.Show(box, 50, nullptr, {{L"p1.anchor", L"center"}, {L"p1.size", L"20"}, {L"p1.width", L"4"}}));
    const std::vector<uint8_t> px = placed.Draw();
    const float em = Canvas::kHeight * 0.2f;
    const D2D1_RECT_F now = placed.BoundOf(L"p1");
    const Spot red = Where(px, Red);
    CHECK(Near(now.right - now.left, 4 * em, 1.5f) && Near(now.bottom - now.top, 2 * em, 1.5f));
    CHECK(Near(now.left, Canvas::kWidth / 2.0f - 2 * em, 1.5f) && Near(now.top, Canvas::kHeight / 2.0f - em, 1.5f));
    CHECK(Near((red.left + red.right) / 2.0f, now.left + 3.5f * em, 1.5f));

    // A panel's bounds carry its key: the first written is hidden, so the one drawn is p2.
    Canvas second;
    CHECK(second.Show(L"{#if false}<div>a</div>{/if}<div>b</div>"));
    second.Draw();
    const D2D1_RECT_F p1 = second.BoundOf(L"p1"), p2 = second.BoundOf(L"p2");
    CHECK(p1.right <= p1.left && p2.right > p2.left);
}

TEST(alcmotion_panels_turn) {
    // A panel's turn is degrees from -180 to 180; an expression is checked when it is drawn.
    CHECK(Fails(L"<div rotate=\"400\">a</div>", L"is not a value for rotate on a panel"));
    CHECK(Fails(L"<div rotate=\"10deg\">a</div>", L"is not a value for rotate on a panel"));
    CHECK(Compile(L"<div rotate=\"-12\">a</div>") != nullptr && Compile(L"<div rotate={3 * 4}>a</div>") != nullptr);
    // Only a panel takes it: the elements in it are turned by CSS.
    CHECK(Compile(L"<div><p rotate=\"10\">a</p></div>") == nullptr);

    // Every panel can be turned, one that cannot be resized too; the user's turn wins over the
    // markup's, which wins over none.
    const auto c = Compile(L"<div rotate=\"-12\">a</div><div resize=\"none\">b</div>");
    CHECK(c && c->panels.size() == 2);
    if (!c || c->panels.size() != 2) return;
    CHECK(alc::IsPlacement(*c, L"p1.rotate") && alc::IsPlacement(*c, L"p2.rotate"));
    const skin::Skin s = skin::FromFormat2(c, L"");
    CHECK(skin::Accepts(s, L"p2.rotate", L"-180") && skin::Accepts(s, L"p2.rotate", L"37.5") && !skin::Accepts(s, L"p2.rotate", L"181"));
    skin::Adjustment turn1, turn2;
    for (const skin::Part &p : skin::Parts(s))
        for (const skin::Adjustment &a : p.adjustments) {
            if (a.key == L"p1.rotate") turn1 = a;
            if (a.key == L"p2.rotate") turn2 = a;
        }
    CHECK(turn1.min == -180 && turn1.max == 180 && turn1.label == L"旋转");
    CHECK(skin::Effective(s, {}, turn1) == L"-12" && skin::Effective(s, {}, turn2) == L"0");
    CHECK(skin::Effective(s, {{L"p1.rotate", L"30"}}, turn1) == L"30");
    const skin::Resolved r = alc::Instance(c, {{L"p2.rotate", L"45"}}).Render(At());
    CHECK(r.panels.size() == 2 && r.panels[0].rotate == -12.0f && r.panels[1].rotate == 45.0f);

    // settings.ini keeps a placement's turn, and a free panel's box, as it keeps its place: the lock
    // screen reads them from there.
    CHECK(theme::IsSetKey(L"p1.rotate") && theme::IsSetKey(L"p12.width") && theme::IsSetKey(L"p2.height"));
    CHECK(!theme::IsSetKey(L"p0.rotate") && !theme::IsSetKey(L"p01.rotate") && !theme::IsSetKey(L"p1.l1.rotate") && !theme::IsSetKey(L"p1.rotate.x"));
    std::vector<std::wstring> problems;
    const Settings read = ParseSettings(L"theme = default\ntheme.default.clock.p1.rotate = -12\ntheme.default.box.p1.width = 4\n"
                                        L"theme.default.box.p1.height = 2.5\n", &problems);
    CHECK(problems.empty());
    const auto o = read.themeOverrides.find(L"default");
    CHECK(o != read.themeOverrides.end());
    if (o != read.themeOverrides.end()) {
        const auto clock = o->second.instances.find(L"clock"), box = o->second.instances.find(L"box");
        CHECK(clock != o->second.instances.end() && clock->second.values.count(L"p1.rotate") && clock->second.values.at(L"p1.rotate") == L"-12");
        CHECK(box != o->second.instances.end() && box->second.values.count(L"p1.width") && box->second.values.count(L"p1.height"));
    }

    // A bar 4 em wide and 1 em tall, held by its middle, stands up when turned a quarter about that
    // middle, which stays where its anchor holds it: what it covers is then 1 em wide and 4 em tall,
    // while its frame, the box as if not turned, stays 4 em wide, and the points held at its anchor
    // are the frame's.
    const std::wstring bar = L"<div anchor=\"center\" size=\"20\"><div style=\"width: 4em; height: 1em; background: #FF0000\"></div></div>";
    const float em = Canvas::kHeight * 0.2f;
    for (const float degrees : {0.0f, 90.0f, 30.0f}) {
        Canvas canvas;
        CHECK(canvas.Show(bar, 50, nullptr, {{L"p1.rotate", std::to_wstring(degrees)}}));
        const std::vector<uint8_t> px = canvas.Draw();
        const Spot red = Where(px, Red);
        const std::vector<SkinView::Bound> bounds = canvas.view.Bounds(0);
        CHECK(bounds.size() == 1);
        if (bounds.size() != 1) continue;
        const SkinView::Bound &b = bounds[0];
        const float rad = degrees * 3.14159265f / 180.0f;
        const float wide = 4 * em * std::fabs(std::cos(rad)) + em * std::fabs(std::sin(rad));
        const float tall = 4 * em * std::fabs(std::sin(rad)) + em * std::fabs(std::cos(rad));
        CHECK(Near((float)red.Width(), wide, 3.0f) && Near((float)red.Height(), tall, 3.0f));
        CHECK(Near((red.left + red.right + 1) / 2.0f, Canvas::kWidth / 2.0f, 1.5f) && Near((red.top + red.bottom + 1) / 2.0f, Canvas::kHeight / 2.0f, 1.5f));
        CHECK(b.rotate == degrees);
        CHECK(Near(b.rect.right - b.rect.left, wide, 1.5f) && Near(b.rect.bottom - b.rect.top, tall, 1.5f));
        CHECK(Near(b.frame.right - b.frame.left, 4 * em, 1.5f) && Near(b.frame.bottom - b.frame.top, em, 1.5f));
        CHECK(Near((b.frame.left + b.frame.right) / 2.0f, Canvas::kWidth / 2.0f, 1.0f) && Near(b.holdX[1], Canvas::kWidth / 2.0f, 1.0f));
        CHECK(b.holds && Near(b.holdX[0], b.frame.left, 0.01f) && Near(b.holdY[2], b.frame.bottom, 0.01f));
    }

    // Turned so that it would leave the display, it is kept on as anything is: by what it covers,
    // not by its frame. A bar 8 em long held by the middle of its left side and stood up hangs from
    // that point, 1 em across and 8 down, more than the display's 5 em: it hangs past the bottom
    // edge, from the middle down, as a panel longer than the display is placed where it is put.
    // Held a tenth of the display's width past its left edge, all of it would be off; it is kept on
    // by a quarter of what it covers.
    Canvas edge;
    CHECK(edge.Show(L"<div anchor=\"left\" margin=\"0\" size=\"20\"><div style=\"width: 8em; height: 1em; background: #FF0000\"></div></div>", 50,
                    nullptr, {{L"p1.rotate", L"90"}, {L"p1.offset-x", L"-10"}}));
    const Spot stood = Where(edge.Draw(), Red);
    CHECK(stood.left == 0 && Near((float)stood.Width(), em / 4.0f, 2.0f));
    CHECK(Near((float)stood.top, Canvas::kHeight / 2.0f, 1.5f) && stood.bottom >= (int)Canvas::kHeight - 2);

    // Glass under a turned box is told turned, about its own middle, as large as the box.
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    SkinPreview preview;
    const auto glass = Compile(L"<div anchor=\"center\" size=\"10\" style=\"width: 6em; height: 2em; border-radius: 0.5em; "
                               L"backdrop-filter: blur(0.5em)\"></div>");
    Picture out;
    std::vector<SkinView::Bound> placed;
    CHECK(glass && preview.Render(background, std::make_shared<alc::Instance>(glass, std::map<std::wstring, std::wstring>{{L"p1.rotate", L"-30"}}),
                                  true, ClockStyle{}, kUs, Friday(), &out, &placed));
    const std::vector<SkinView::Glass> told = preview.Glasses();
    CHECK(told.size() == 1);
    if (told.size() == 1) {
        const D2D1_RECT_F &g = told[0].area.rect;
        CHECK(Near(told[0].rotate, -30.0f, 0.01f));
        CHECK(Near(g.right - g.left, 216.0f, 0.5f) && Near(g.bottom - g.top, 72.0f, 0.5f));  // 6 em by 2, at 36 px
        CHECK(Near((g.left + g.right) / 2.0f, 320.0f, 1.0f) && Near((g.top + g.bottom) / 2.0f, 180.0f, 1.0f));
        CHECK(Near(told[0].area.radiusX, 18.0f, 0.01f));
    }
}

TEST(alcmotion_a_panels_entrance_waits_the_persons_delay) {
    // A panel's delay is seconds from 0 to 60; only a panel takes it.
    CHECK(Fails(L"<div delay=\"61\">a</div>", L"is not a value for delay on a panel"));
    CHECK(Fails(L"<div delay=\"-1\">a</div>", L"is not a value for delay on a panel"));
    CHECK(Compile(L"<div delay=\"2.5\">a</div>") != nullptr && Compile(L"<div delay={1 + 1}>a</div>") != nullptr);
    CHECK(Compile(L"<div><p delay=\"1\">a</p></div>") == nullptr);

    // Every panel has it, one that cannot be resized too, at 0 unless the markup or the person
    // says otherwise; the theme page offers it in hundredths of a second.
    const auto c = Compile(L"<div delay=\"1.5\">a</div><div resize=\"none\">b</div>");
    CHECK(c && c->panels.size() == 2);
    if (!c || c->panels.size() != 2) return;
    CHECK(alc::IsPlacement(*c, L"p1.delay") && alc::IsPlacement(*c, L"p2.delay") && !alc::IsPlacement(*c, L"p3.delay"));
    const skin::Skin s = skin::FromFormat2(c, L"");
    CHECK(skin::Accepts(s, L"p2.delay", L"0") && skin::Accepts(s, L"p2.delay", L"60") && skin::Accepts(s, L"p2.delay", L"0.01"));
    CHECK(!skin::Accepts(s, L"p2.delay", L"60.5") && !skin::Accepts(s, L"p2.delay", L"-0.5") && !skin::Accepts(s, L"p2.delay", L"1s"));
    skin::Adjustment wait1, wait2;
    for (const skin::Part &p : skin::Parts(s))
        for (const skin::Adjustment &a : p.adjustments) {
            if (a.key == L"p1.delay") wait1 = a;
            if (a.key == L"p2.delay") wait2 = a;
        }
    CHECK(wait1.min == 0 && wait1.max == 60 && wait1.step == 0.01 && wait1.label == L"延迟");
    CHECK(skin::Effective(s, {}, wait1) == L"1.5" && skin::Effective(s, {}, wait2) == L"0");
    CHECK(skin::Effective(s, {{L"p2.delay", L"3.25"}}, wait2) == L"3.25");
    const skin::Resolved r = alc::Instance(c, {{L"p2.delay", L"4"}}).Render(At());
    CHECK(r.panels.size() == 2 && r.panels[0].delay == 1.5f && r.panels[1].delay == 4.0f);

    // A theme and settings.ini keep it as they keep a panel's turn.
    CHECK(theme::IsSetKey(L"p1.delay") && theme::IsSetKey(L"p12.delay") && !theme::IsSetKey(L"p0.delay") && !theme::IsSetKey(L"p1.l1.delay"));
    std::vector<std::wstring> problems;
    const Settings read = ParseSettings(L"theme = default\ntheme.default.clock.p1.delay = 2.75\n", &problems);
    CHECK(problems.empty());
    const auto o = read.themeOverrides.find(L"default");
    CHECK(o != read.themeOverrides.end());
    if (o != read.themeOverrides.end()) {
        const auto clock = o->second.instances.find(L"clock");
        CHECK(clock != o->second.instances.end() && clock->second.values.count(L"p1.delay") && clock->second.values.at(L"p1.delay") == L"2.75");
    }

    // On the logon screen nothing of the panel shows until its wait is over; then it comes in after
    // its own enter-delay, over its enter-duration. Previews and stills (a negative time) show it in
    // place whatever it waits.
    const std::wstring square = L"<div anchor=\"center\" size=\"20\" enter-delay=\"0.5\" enter-duration=\"0.4\">"
                                L"<div style=\"width: 2em; height: 2em; background: #FF0000\"></div></div>";
    {
        Canvas canvas;
        CHECK(canvas.Show(square, 50, nullptr, {{L"p1.delay", L"2"}}));
        canvas.view.SetEntrance(-1.0f);
        CHECK(Canvas::Reddest(canvas.Draw()) > 240 && !canvas.view.Entering());
        canvas.view.SetEntrance(2.4f);
        CHECK(Canvas::Reddest(canvas.Draw()) < 8 && canvas.view.Entering());
        canvas.view.SetEntrance(2.7f);
        const int halfway = Canvas::Reddest(canvas.Draw());
        CHECK(halfway > 8 && halfway < 240 && canvas.view.Entering());
        canvas.view.SetEntrance(2.95f);
        CHECK(Canvas::Reddest(canvas.Draw()) > 240 && !canvas.view.Entering());
        // Without the person's delay, the same panel is in by then.
        CHECK(canvas.Show(square));
        canvas.view.SetEntrance(0.95f);
        CHECK(Canvas::Reddest(canvas.Draw()) > 240 && !canvas.view.Entering());
    }

    // What the panel plays starts when its wait is over, however long it was evaluated before: a
    // fade of 1 s that plays once is half way at 2.5 s after the wallpaper came up when the panel
    // waits 2 s. The panel's own enter-delay holds back only its entrance, as it always has.
    const std::wstring fading = L"<div anchor=\"center\" size=\"20\" enter=\"none\"><div class=\"b\"></div></div>"
                                L"<style>.b { width: 2em; height: 2em; background: #FF0000; opacity: 0;"
                                L" animation: show 1s linear forwards } @keyframes show { from { opacity: 0 } to { opacity: 1 } }</style>";
    for (const bool waits : {true, false}) {
        Canvas canvas;
        canvas.clock = 100.0;  // the moment the wallpaper came up
        CHECK(canvas.Show(fading, 50, nullptr, {{waits ? L"p1.delay" : L"p1.dummy", L"2"}}));
        for (const double t : {0.0, 0.5, 1.0, 1.5, 1.98}) {
            canvas.clock = 100.0 + t;
            canvas.view.SetEntrance((float)t);
            const int shown = Canvas::Reddest(canvas.Draw());
            CHECK(waits ? shown < 8 : t < 1.0 || shown > 240);
        }
        canvas.clock = 102.5;
        canvas.view.SetEntrance(2.5f);
        const int now = Canvas::Reddest(canvas.Draw());
        CHECK(waits ? Near((float)now, 128.0f, 12.0f) : now > 240);
        canvas.clock = 103.2;
        canvas.view.SetEntrance(3.2f);
        CHECK(Canvas::Reddest(canvas.Draw()) > 240);
    }
}

TEST(alcmotion_a_turned_panel_turns_about_the_point_its_anchor_holds) {
    // A panel held by the middle of its left side and turned a quarter turns about that point: a bar
    // 1 or 2 em long hangs down from it, its top where the anchor puts it however long it is, as a
    // panel not turned grows away from the point its anchor holds.
    const float em = Canvas::kHeight * 0.2f;
    for (const int length : {1, 2}) {
        Canvas canvas;
        const std::wstring bar = L"<div anchor=\"left\" margin=\"0\" size=\"20\"><div style=\"width: " + std::to_wstring(length) +
                                 L"em; height: 1em; background: #FF0000\"></div></div>";
        CHECK(canvas.Show(bar, 50, nullptr, {{L"p1.rotate", L"90"}}));
        const Spot red = Where(canvas.Draw(), Red);
        CHECK(Near((float)red.top, Canvas::kHeight / 2.0f, 1.5f) && Near((float)red.Height(), length * em, 3.0f));
        CHECK(red.left <= 1 && Near((float)red.Width(), em / 2.0f, 3.0f));  // half of it past the left edge
        // Its frame is told as a box turned about its own middle: the middle is where the bar's is, and
        // the frame's point at the anchor, turned about that middle, is the anchor's point.
        const std::vector<SkinView::Bound> bounds = canvas.view.Bounds(0);
        CHECK(bounds.size() == 1);
        if (bounds.size() != 1) continue;
        const SkinView::Bound &b = bounds[0];
        const float mx = (b.frame.left + b.frame.right) / 2.0f, my = (b.frame.top + b.frame.bottom) / 2.0f;
        CHECK(Near(mx, 0.0f, 1.5f) && Near(my, Canvas::kHeight / 2.0f + length * em / 2.0f, 1.5f));
        // (holdX[0], holdY[1]) turned a quarter clockwise about the middle.
        const float hx = mx - (b.holdY[1] - my), hy = my + (b.holdX[0] - mx);
        CHECK(Near(hx, 0.0f, 1.5f) && Near(hy, Canvas::kHeight / 2.0f, 1.5f));
    }
}

namespace {

// A red box 3 em by 1 in the middle of the display, an em being 40 percent of its height.
const wchar_t *const kTilted = L"<div anchor=\"center\" size=\"40\"><div style=\"width: 3em; height: 1em; background: #FF0000\"></div></div>";

// How many red pixels a column, or a row, of a picture has.
int RedIn(const std::vector<uint8_t> &px, int at, bool column) {
    int n = 0;
    for (int i = 0; i < (int)(column ? Canvas::kHeight : Canvas::kWidth); ++i) {
        const size_t p = ((size_t)(column ? i : at) * Canvas::kWidth + (column ? at : i)) * 4;
        if (p + 2 < px.size() && Red(px[p], px[p + 1], px[p + 2])) ++n;
    }
    return n;
}

bool RedAt(const std::vector<uint8_t> &px, double x, double y) {
    const int c = (int)std::floor(x), r = (int)std::floor(y);
    if (c < 0 || r < 0 || c >= (int)Canvas::kWidth || r >= (int)Canvas::kHeight || px.empty()) return false;
    const size_t p = ((size_t)r * Canvas::kWidth + c) * 4;
    return Red(px[p], px[p + 1], px[p + 2]);
}

}  // namespace

TEST(alcmotion_a_tilted_panel_is_seen_in_perspective) {
    const float em = Canvas::kHeight * 0.4f;
    // Its right goes away: smaller there, larger on the left, and narrower than it is flat.
    Canvas right;
    CHECK(right.Show(kTilted, 50, nullptr, {{L"p1.rotate-y", L"45"}}));
    const std::vector<uint8_t> away = right.Draw();
    const Spot spot = Where(away, Red);
    CHECK(spot.count > 0 && spot.Width() < 3 * em * 0.8f);
    const int tall = RedIn(away, spot.left + 3, true), low = RedIn(away, spot.right - 3, true);
    CHECK(tall > (int)em + 8 && low < (int)em - 8 && low > 40);
    // Its top goes away: the same of its rows.
    Canvas top;
    CHECK(top.Show(kTilted, 50, nullptr, {{L"p1.rotate-x", L"45"}}));
    const std::vector<uint8_t> back = top.Draw();
    const Spot lying = Where(back, Red);
    CHECK(lying.count > 0 && lying.Height() < em * 0.8f);
    CHECK(RedIn(back, lying.top + 3, false) + 8 < RedIn(back, lying.bottom - 3, false));
    // Without perspective both ends are as large as it is flat, and it is as narrow as its angle makes it.
    Canvas flat;
    CHECK(flat.Show(kTilted, 50, nullptr, {{L"p1.rotate-y", L"60"}, {L"p1.perspective", L"0"}}));
    const std::vector<uint8_t> even = flat.Draw();
    const Spot box = Where(even, Red);
    CHECK(Near((float)box.Width(), 1.5f * em, 3.0f) && Near((float)box.Height(), em, 3.0f));
    CHECK(std::abs(RedIn(even, box.left + 3, true) - RedIn(even, box.right - 3, true)) <= 2);
}

TEST(alcmotion_a_tilted_panels_bounds_say_where_it_is_seen) {
    // Turned in its own plane first, then tilted: its box drawn flat, its turn about that box's middle and how
    // it is seen say where each corner is, as the settings app and the pointer take them.
    Canvas canvas;
    CHECK(canvas.Show(kTilted, 50, nullptr, {{L"p1.rotate", L"20"}, {L"p1.rotate-x", L"30"}, {L"p1.rotate-y", L"-40"}, {L"p1.perspective", L"1.5"}}));
    const std::vector<uint8_t> px = canvas.Draw();
    const std::vector<SkinView::Bound> bounds = canvas.view.Bounds(0);
    CHECK(bounds.size() == 1 && bounds[0].tilt);
    if (bounds.size() != 1 || !bounds[0].tilt) return;
    const SkinView::Bound &b = bounds[0];
    const Spot red = Where(px, Red);
    CHECK(Near(b.rect.left, (float)red.left, 2.5f) && Near(b.rect.right, (float)red.right + 1, 2.5f) &&
          Near(b.rect.top, (float)red.top, 2.5f) && Near(b.rect.bottom, (float)red.bottom + 1, 2.5f));
    const tilt::Projection seen = b.tilt->On();
    const double mx = (b.frame.left + b.frame.right) / 2.0, my = (b.frame.top + b.frame.bottom) / 2.0;
    const double a = b.rotate * 3.14159265358979 / 180.0, c = std::cos(a), s = std::sin(a);
    const double w = (b.frame.right - b.frame.left) / 2.0, h = (b.frame.bottom - b.frame.top) / 2.0;
    for (const double x : {-1.0, 1.0})
        for (const double y : {-1.0, 1.0}) {
            const auto at = [&](double share) {
                const double dx = x * w * share, dy = y * h * share;
                return seen.At(mx + dx * c - dy * s, my + dx * s + dy * c);
            };
            const tilt::Point in = at(0.95), out = at(1.05);
            CHECK(RedAt(px, in.x, in.y) && !RedAt(px, out.x, out.y));
            // And back to the panel drawn flat.
            const tilt::Point flat = b.tilt->Flat(in.x, in.y);
            CHECK(Near((float)flat.x, (float)(mx + x * w * 0.95 * c - y * h * 0.95 * s), 0.01f));
            CHECK(Near((float)flat.y, (float)(my + x * w * 0.95 * s + y * h * 0.95 * c), 0.01f));
        }
    // One not tilted says nothing of it, and is drawn as it always was whatever its perspective is.
    Canvas plain, set;
    CHECK(plain.Show(kTilted) && set.Show(kTilted, 50, nullptr, {{L"p1.rotate-x", L"0"}, {L"p1.perspective", L"2.5"}}));
    CHECK(plain.Draw() == set.Draw() && set.view.Bounds(0).size() == 1 && !set.view.Bounds(0)[0].tilt);
}

TEST(alcmotion_a_tilted_panel_keeps_the_point_its_anchor_holds) {
    // Held by the middle of its left side, at the display's edge: that point stays there however long the bar
    // is and however far it is tilted.
    for (const int length : {1, 2})
        for (const wchar_t *turn : {L"-60", L"30", L"60"}) {
            Canvas canvas;
            const std::wstring bar = L"<div anchor=\"left\" margin=\"0\" offset-x=\"10\" size=\"20\"><div style=\"width: " + std::to_wstring(length) +
                                     L"em; height: 1em; background: #FF0000\"></div></div>";
            CHECK(canvas.Show(bar, 50, nullptr, {{L"p1.rotate-y", turn}}));
            const Spot red = Where(canvas.Draw(), Red);
            CHECK(Near((float)red.left, Canvas::kWidth * 0.1f, 2.0f) && Near((red.top + red.bottom) / 2.0f, Canvas::kHeight / 2.0f, 2.0f));
        }
    // Seen so close by that its near end would pass the viewer, it is seen from as far as keeps that end no
    // more than three times as large.
    Canvas close;
    CHECK(close.Show(L"<div anchor=\"center\" size=\"5\"><div style=\"width: 20em; height: 1em; background: #FF0000\"></div></div>", 50, nullptr,
                     {{L"p1.rotate-y", L"75"}, {L"p1.perspective", L"3"}}));
    const std::vector<uint8_t> px = close.Draw();
    const Spot red = Where(px, Red);
    const float em = Canvas::kHeight * 0.05f;
    CHECK(red.count > 0 && red.Height() > 2.5f * em && red.Height() <= 3.0f * em + 2.0f);
}

TEST(alcmotion_a_tilted_panel_seen_from_close_by_is_whole) {
    // So close that the room its shadow has reaches past the viewer: the image kept of it once it is at rest has
    // all of it, and what it reaches is said so.
    const std::wstring wide = L"<settings><shadow blur=\"0.2\" opacity=\"0.5\"/></settings><div extend=\"shadow\" anchor=\"center\" size=\"8\">"
                              L"<div style=\"width: 14em; height: 1em; background: #FF0000\"></div></div>";
    for (const auto &[across, down] : {std::pair{L"75", L"0"}, std::pair{L"-60", L"-40"}, std::pair{L"-70", L"60"}}) {
        Canvas canvas;
        CHECK(canvas.Show(wide, 50, nullptr, {{L"p1.rotate-y", across}, {L"p1.rotate-x", down}, {L"p1.perspective", L"3"}}));
        const Spot first = Where(canvas.Draw(), Red);
        for (int i = 0; i < 3; ++i) canvas.Draw();
        const Spot kept = Where(canvas.Draw(), Red);
        CHECK(canvas.view.ComposedBytes() > 0 && first.count > 500 && std::abs(kept.count - first.count) < first.count / 50 + 20);
        CHECK(std::abs(kept.left - first.left) <= 1 && std::abs(kept.right - first.right) <= 1 && std::abs(kept.top - first.top) <= 1 &&
              std::abs(kept.bottom - first.bottom) <= 1);
        D2D1_RECT_F reach{};
        CHECK(canvas.view.Reach(0, &reach) && reach.left <= first.left && reach.right >= first.right && reach.top <= first.top && reach.bottom >= first.bottom);
    }
}

TEST(alcmotion_a_tilted_panels_glass_and_reflection_are_tilted_with_it) {
    Canvas canvas;
    const std::wstring glass = L"<settings><reflection edge=\"bottom\" opacity=\"1\" gap=\"0\"/></settings><div extend=\"reflection\" anchor=\"center\" size=\"20\">"
                               L"<div style=\"width: 4em; height: 1em; backdrop-filter: blur(0.2em); background: #FF0000\"></div></div>";
    CHECK(canvas.Show(glass, 50, nullptr, {{L"p1.rotate-y", L"50"}}));
    const std::vector<uint8_t> px = canvas.Draw();
    const std::vector<SkinView::Glass> told = canvas.view.Glasses(0);
    const std::vector<SkinView::Bound> bounds = canvas.view.Bounds(0);
    CHECK(told.size() == 1 && told[0].tilt && bounds.size() == 1 && bounds[0].tilt);
    if (bounds.size() != 1 || !bounds[0].tilt) return;
    // Just under the box, on the panel's own plane, its reflection; as far past its sides there, nothing.
    const D2D1_RECT_F &f = bounds[0].frame;
    const tilt::Projection seen = bounds[0].tilt->On();
    const double w = f.right - f.left, h = f.bottom - f.top;
    const auto red = [&](double x, double y) {
        const tilt::Point p = seen.At(f.left + x * w, f.top + y * h);
        const size_t i = ((size_t)p.y * Canvas::kWidth + (size_t)p.x) * 4;
        return i + 2 < px.size() ? (int)px[i + 2] : -1;
    };
    for (const double x : {0.05, 0.5, 0.95}) CHECK(red(x, 0.5) > 200 && red(x, 1.08) > 60);
    CHECK(red(-0.03, 1.08) < 20 && red(1.03, 1.08) < 20);
}

TEST(alcmotion_a_panel_laid_on_a_plane_is_seen_there) {
    // About its middle, 3 em by 1: narrower, its right end larger and lower, its sides upright.
    const tilt::Plane plane{0.8, 0.0, 0.1, 1.0, -0.15, 0.0};
    Canvas canvas;
    CHECK(canvas.Show(kTilted, 50, nullptr, {{L"p1.plane", L"0.8 0 0.1 1 -0.15 0"}, {L"p1.rotate-y", L"60"}}));
    const std::vector<uint8_t> px = canvas.Draw();
    const std::vector<SkinView::Bound> bounds = canvas.view.Bounds(0);
    CHECK(bounds.size() == 1 && bounds[0].tilt && Near(bounds[0].em, Canvas::kHeight * 0.4f, 0.01f));
    if (bounds.size() != 1 || !bounds[0].tilt) return;
    const double em = Canvas::kHeight * 0.4, cx = Canvas::kWidth / 2.0, cy = Canvas::kHeight / 2.0;
    const tilt::Projection seen = bounds[0].tilt->On();
    for (const double x : {-1.5, 1.5})
        for (const double y : {-0.5, 0.5}) {
            const tilt::Point want = plane.At(x, y), told = seen.At(cx + x * em, cy + y * em), in = plane.At(x * 0.96, y * 0.96), out = plane.At(x * 1.04, y * 1.04);
            CHECK(Near((float)told.x, (float)(cx + want.x * em), 1.0f) && Near((float)told.y, (float)(cy + want.y * em), 1.0f));
            CHECK(RedAt(px, cx + in.x * em, cy + in.y * em) && !RedAt(px, cx + out.x * em, cy + out.y * em));
            const tilt::Point back = bounds[0].tilt->Flat(told.x, told.y);
            CHECK(Near((float)back.x, (float)(cx + x * em), 0.05f) && Near((float)back.y, (float)(cy + y * em), 0.05f));
        }
    // Moved to another plane it is not laid out again, and is drawn as one that was there from the start.
    Canvas moved;
    CHECK(moved.Show(kTilted, 50, nullptr, {{L"p1.plane", L"1 0 0 1 0 0"}}));
    moved.Draw();
    CHECK(moved.Show(kTilted, 50, nullptr, {{L"p1.plane", L"0.8 0 0.1 1 -0.15 0"}}));
    CHECK(moved.Draw() == px);
}

TEST(alcmotion_a_panels_corners_are_those_of_its_plate) {
    // A plate behind it reaches past its box: what its corners are taken from has it, where the box itself is,
    // turned, tilted or neither.
    const std::wstring plated = L"<settings><backdrop shape=\"plate\" fill=\"color\" color=\"#00FF00\" opacity=\"1\" radius=\"0\" padding-x=\"0.5\" padding-y=\"0.25\"/></settings>"
                                L"<div extend=\"backdrop\" anchor=\"top-left\" offset-x=\"20\" offset-y=\"20\" margin=\"0\" size=\"20\"><div style=\"width: 3em; height: 1em; background: #FF0000\"></div></div>";
    const float em = Canvas::kHeight * 0.2f;
    for (const auto &values : std::vector<std::map<std::wstring, std::wstring>>{{}, {{L"p1.rotate", L"30"}}, {{L"p1.plane", L"0.8 0 0.1 1 -0.05 0"}}, {{L"p1.plane", L"0.8 0 0.1 1 -0.05 0"}, {L"p1.rotate", L"20"}}}) {
        Canvas canvas;
        CHECK(canvas.Show(plated, 50, nullptr, values));
        const std::vector<uint8_t> px = canvas.Draw();
        const std::vector<SkinView::Bound> bounds = canvas.view.Bounds(0);
        CHECK(bounds.size() == 1);
        if (bounds.size() != 1) return;
        const SkinView::Bound &b = bounds[0];
        CHECK(Near(b.around.left, b.frame.left - 0.5f * em, 1.0f) && Near(b.around.right, b.frame.right + 0.5f * em, 1.0f) &&
              Near(b.around.top, b.frame.top - 0.25f * em, 1.0f) && Near(b.around.bottom, b.frame.bottom + 0.25f * em, 1.0f));
        const double mx = (b.frame.left + b.frame.right) / 2.0, my = (b.frame.top + b.frame.bottom) / 2.0;
        const double a = b.rotate * 3.14159265358979 / 180.0, c = std::cos(a), s = std::sin(a);
        const double w = (b.around.right - b.around.left) / 2.0, h = (b.around.bottom - b.around.top) / 2.0;
        const auto green = [&](double x, double y) {
            tilt::Point p{mx + x * w * c - y * h * s, my + x * w * s + y * h * c};
            if (b.tilt) p = b.tilt->On().At(p.x, p.y);
            const size_t i = ((size_t)p.y * Canvas::kWidth + (size_t)p.x) * 4;
            return i + 2 < px.size() && px[i + 1] > 200 && px[i + 2] < 60;
        };
        for (const double x : {-1.0, 1.0})
            for (const double y : {-1.0, 1.0}) CHECK(green(x * 0.97, y * 0.94) && !green(x * 1.03, y * 1.06));
    }
    // Without one, its own box.
    Canvas plain;
    CHECK(plain.Show(kTilted));
    plain.Draw();
    const std::vector<SkinView::Bound> own = plain.view.Bounds(0);
    CHECK(own.size() == 1 && own[0].around.left == own[0].frame.left && own[0].around.bottom == own[0].frame.bottom);
}

TEST(alcmotion_a_panel_on_a_plane_grows_along_it) {
    // Held at its left end: however long it is, that end stays as it is, and the rest lies on the same plane.
    const auto bar = [](int length) {
        return L"<div anchor=\"left\" margin=\"0\" offset-x=\"10\" size=\"20\"><div style=\"width: " + std::to_wstring(length) + L"em; height: 1em; background: #FF0000\"></div></div>";
    };
    Canvas one, two;
    const std::map<std::wstring, std::wstring> values{{L"p1.plane", L"0.9 0 0.2 1 0.1 0"}};
    CHECK(one.Show(bar(1), 50, nullptr, values) && two.Show(bar(3), 50, nullptr, values));
    const std::vector<uint8_t> a = one.Draw(), b = two.Draw();
    const Spot s = Where(a, Red), l = Where(b, Red);
    CHECK(s.count > 0 && l.Width() > s.Width() * 3 / 2 && s.left == l.left);
    for (int x = s.left + 2; x < s.right - 2; x += 5) CHECK(std::abs(RedIn(a, x, true) - RedIn(b, x, true)) <= 1);
    // Grown past where its plane reaches the viewer, all of it is still seen.
    Canvas close;
    CHECK(close.Show(bar(3), 50, nullptr, {{L"p1.plane", L"0.3 0 0 0.3 -0.5 0"}}));
    const Spot whole = Where(close.Draw(), Red);
    CHECK(whole.count > 0 && whole.left > 0 && close.view.Bounds(0).size() == 1 && close.view.Bounds(0)[0].tilt &&
          close.view.Bounds(0)[0].tilt->On().At(Canvas::kWidth * 0.1 + 3 * Canvas::kHeight * 0.2, Canvas::kHeight / 2.0).x > whole.left);
}

TEST(alcmotion_a_tilted_spectrum_is_as_wide_as_it_is_set) {
    // Flat, the built-in spectrum is no wider than the display; tilted, it is seen narrower than it is, so it is
    // as wide as it is set, at its own size and at a larger one, and no less high for it.
    skin::Skin s;
    CHECK(BuiltInComponent(L"spectrum", &s) && s.format2);
    if (!s.format2) return;
    const float W = (float)Canvas::kWidth, H = (float)Canvas::kHeight;
    const auto drawn = [&](std::map<std::wstring, std::wstring> values, const wchar_t *size, const wchar_t *width) {
        values[L"p1.size"] = size, values[L"width"] = width;
        Canvas canvas;
        SkinView::Bound none;
        if (!canvas.Ready()) return none;
        canvas.view.Set(std::make_shared<alc::Instance>(s.format2, values), ClockStyle{}, kUs);
        canvas.view.Tick(Friday(), 1);
        canvas.Draw();
        const auto bounds = canvas.view.Bounds(0);
        return bounds.empty() ? none : bounds.front();
    };
    const std::map<std::wstring, std::wstring> angles{{L"p1.rotate-y", L"-51"}, {L"p1.perspective", L"0.15"}}, plane{{L"p1.plane", L"0.6 0 0 1 0.01 0"}};
    for (const auto &[size, width] : {std::pair{L"6", L"60"}, std::pair{L"20", L"27"}, std::pair{L"20", L"30"}}) {
        const float em = H * std::wcstof(size, nullptr) / 100.0f, set = em * std::wcstof(width, nullptr);
        const SkinView::Bound flat = drawn({}, size, width);
        CHECK(Near(flat.rect.right - flat.rect.left, W, 1.5f) && Near(flat.rect.bottom - flat.rect.top, em, 1.5f));
        for (const auto &tilted : {angles, plane}) {
            const SkinView::Bound b = drawn(tilted, size, width);
            CHECK(b.tilt && Near(b.frame.right - b.frame.left, set, 2.0f) && Near(b.frame.bottom - b.frame.top, em, 1.5f));
            CHECK(b.rect.right - b.rect.left > 0.5f * set && b.rect.right - b.rect.left < 0.75f * set);
        }
    }
    // Up to four times the display, which it is not made less high for either.
    const SkinView::Bound most = drawn(angles, L"20", L"80");
    CHECK(Near(most.frame.right - most.frame.left, 4.0f * W, 2.0f) && Near(most.frame.bottom - most.frame.top, 0.2f * H, 1.5f));
}

TEST(alcmotion_a_tilted_panel_is_drawn_from_end_to_end) {
    // Four times as long as the display and tilted so far that it is seen about as long: both ends are there,
    // which lie far past the display flat.
    {
        Canvas canvas;
        CHECK(canvas.Show(L"<div anchor=\"center\" margin=\"0\" size=\"5\" style=\"width: 14.2em; height: 1em; background: #FF0000\"></div>", 50,
                          nullptr, {{L"p1.size", L"50"}, {L"p1.rotate-y", L"75"}, {L"p1.perspective", L"0"}}));
        const Spot red = Where(canvas.Draw(), Red);
        CHECK(red.left == 0 && red.right == (int)Canvas::kWidth - 1);
    }
    // Enlarged by its plane on a display so wide that one as many times as wide is past what a bitmap can be: what
    // lies flat past the display's left end is seen on it.
    {
        Canvas canvas;
        CHECK(canvas.Show(L"<div anchor=\"left\" margin=\"0\" offset-x=\"-5\" size=\"10\" style=\"width: 160em; height: 1em; background: #FF0000\"></div>",
                          50, nullptr, {{L"p1.plane", L"4 0 0 4 0 0"}}));
        const std::vector<uint8_t> px = canvas.Draw(4000, 60);
        const Spot red = Where(px, Red);
        CHECK(red.left == 0 && red.right == (int)Canvas::kWidth - 1 && Near((float)red.Height(), 24.0f, 1.5f));
    }
    // One longer than a bitmap can be is drawn whole, less finely: seen half as long as its 24000 pixels, held at
    // 12100, its left end is at 100.
    {
        Canvas canvas;
        CHECK(canvas.Show(L"<div anchor=\"right\" margin=\"0\" offset-x=\"101.6667\" size=\"10\" style=\"width: 450em; height: 0.5em; background: #FF0000\"></div>",
                          50, nullptr, {{L"p1.size", L"100"}, {L"p1.rotate-y", L"60"}, {L"p1.perspective", L"0"}}));
        const Spot red = Where(canvas.Draw(6000, 60), Red);
        CHECK(Near((float)red.left, 100.0f, 3.0f) && red.right == (int)Canvas::kWidth - 1);
    }
}

TEST(alcmotion_a_panel_enlarged_by_its_plane_is_drawn_as_finely) {
    const std::wstring bar = L"<div anchor=\"center\" size=\"5\"><div style=\"width: 4em; height: 1em; background: #FF0000\"></div></div>";
    Canvas plain, large;
    CHECK(plain.Show(bar, 50, nullptr, {{L"p1.plane", L"1 0 0 1 0 0"}}) && large.Show(bar, 50, nullptr, {{L"p1.plane", L"4 0 0 4 0 0"}}));
    plain.Draw(), large.Draw();
    CHECK(large.view.PanelBytes() > plain.view.PanelBytes() * 6);
    // And made so once it is, not only from the start.
    CHECK(plain.Show(bar, 50, nullptr, {{L"p1.plane", L"4 0 0 4 0 0"}}));
    plain.Draw();
    CHECK(plain.view.PanelBytes() == large.view.PanelBytes());
}

TEST(alcmotion_a_reflection_is_laid_by_its_far_corners) {
    // Beyond the bottom edge, 4 em long, one em out: shorter, its far side to the left and wider.
    const std::wstring mirrored = L"<settings><reflection edge=\"bottom\" opacity=\"1\" length=\"1\" gap=\"0\" angle=\"40\"/></settings><div extend=\"reflection\" anchor=\"center\" size=\"20\">"
                                  L"<div style=\"width: 4em; height: 1em; background: #FF0000\"></div></div>";
    const tilt::Lie lie{-0.8, 0.6, -0.2};
    // Blurred, it is softened as it lies on the panel before that is tilted; otherwise seen so at once.
    for (const auto &[tilted, blur] : {std::pair{false, L"0"}, std::pair{true, L"0"}, std::pair{true, L"0.02"}}) {
        Canvas canvas;
        std::map<std::wstring, std::wstring> values{{L"p1.reflection-plane", L"-0.8 0.6 -0.2"}, {L"reflection.blur", blur}};
        if (tilted) values[L"p1.plane"] = L"0.8 0 0.1 1 -0.02 0";
        CHECK(canvas.Show(mirrored, 50, nullptr, values));
        for (int i = 0; i < 4; ++i) canvas.Draw();
        const std::vector<uint8_t> px = canvas.Draw();
        const std::vector<SkinView::Bound> bounds = canvas.view.Bounds(0);
        CHECK(bounds.size() == 1 && bounds[0].mirrored && bounds[0].tilt.has_value() == tilted);
        if (bounds.size() != 1 || !bounds[0].mirrored) return;
        const SkinView::Bound::Mirrored &m = *bounds[0].mirrored;
        const double em = Canvas::kHeight * 0.2;
        CHECK(Near((float)m.length, (float)(4 * em), 1.5f) && Near((float)m.across, (float)em, 1.5f) && m.outward.y > 0.99 && m.along.x > 0.99);
        CHECK(Near((float)m.lie.s, -0.8f, 1e-4f) && Near((float)m.lie.b, 0.6f, 1e-4f) && Near((float)(m.lie.c * em), -0.2f, 1e-4f));
        const auto red = [&](double u, double d) {  // em along from the edge's middle and beyond it, on the mirrored box
            const tilt::Point p = lie.On().At(u, d);
            tilt::Point at{m.from.x + m.length / 2 + p.x * em, m.from.y + p.y * em};
            if (tilted) at = bounds[0].tilt->On().At(at.x, at.y);
            const size_t i = ((size_t)at.y * Canvas::kWidth + (size_t)at.x) * 4;
            return i + 2 < px.size() ? (int)px[i + 2] : -1;
        };
        for (const double u : {-1.9, 0.0, 1.9}) CHECK(red(u, 0.1) > 120 && red(u, 0.4) > 60);
        for (const double u : {-2.15, 2.15}) CHECK(red(u, 0.1) < 20 && red(u, 0.4) < 20);
    }
}

// A reflection laid far past the display and blurred takes a larger picture than Direct2D makes: the panel it is of is
// left out, and the ones before and after it are drawn, the first time and from then on.
TEST(alcmotion_a_panel_that_cannot_be_drawn_is_left_out_alone) {
    const auto square = [](const char *place, const char *colour, const char *more) {
        return std::string("<div ") + more + " anchor=\"" + place + "\" size=\"10\"><div style=\"width: 3em; height: 1.4em; background: " + colour + "\"></div></div>";
    };
    const std::wstring markup = FromUtf8("<settings><reflection edge=\"right\" opacity=\"1\" length=\"1\" blur=\"0.5\" angle=\"17\" perspective=\"2.8\" skew=\"48\"/></settings>" +
                                         square("top-left", "#FF0000", "") + square("bottom-left", "#00FF00", "extend=\"reflection\"") +
                                         square("top-right", "#0000FF", ""));
    const std::map<std::wstring, std::wstring> beyond{{L"p2.plane", L"1.026589 -0.599111 -0.187639 2.370844 0.077876 -0.105283"},
                                                   {L"p2.reflection-plane", L"75 2.8 0.35"}, {L"p2.size", L"40"}};
    Canvas canvas;
    CHECK(canvas.Show(markup, 50, nullptr, beyond));
    for (int i = 0; i < 4; ++i) {
        const std::vector<uint8_t> px = canvas.Draw();
        CHECK(!px.empty() && Where(px, Red).count > 1000 && Where(px, Blue).count > 1000);
    }
    CHECK(canvas.view.LeftOut() == 1);
    // Laid otherwise, it is there again.
    CHECK(canvas.Show(markup));
    const std::vector<uint8_t> px = canvas.Draw();
    CHECK(canvas.view.LeftOut() == 0 && Where(px, Red).count > 1000 && Where(px, Green).count > 1000 && Where(px, Blue).count > 1000);
}

// Light that reaches far is worked out on a smaller picture (boxview.cpp Light): on a large display it is the light
// of a small one, larger.
TEST(alcmotion_a_glow_is_the_same_on_a_display_of_any_size) {
    for (const auto &[radius, spread] : {std::pair{L"2", L"0"}, std::pair{L"0.6", L"0.5"}, std::pair{L"2", L"0.5"}}) {
        Canvas canvas;
        CHECK(canvas.Show(L"<settings><glow strength=\"1\"/></settings><div extend=\"glow\" anchor=\"top-left\" margin=\"0\" size=\"10\">"
                          L"<div style=\"width: 1em; height: 1em; background: #FF0000\"></div></div>", 50, nullptr,
                          {{L"glow.radius", radius}, {L"glow.spread", spread}}));
        const std::vector<uint8_t> little = canvas.Draw();
        constexpr UINT kTimes = 4;
        const std::vector<uint8_t> large = canvas.Draw(Canvas::kWidth * kTimes, Canvas::kHeight * kTimes);
        CHECK(!little.empty() && !large.empty());
        if (little.empty() || large.empty()) return;
        int most = 0, apart = 0;
        for (UINT y = 4; y < Canvas::kHeight / kTimes; y += 5)
            for (UINT x = 4; x < Canvas::kWidth / kTimes; x += 5) {
                const int a = little[((size_t)y * Canvas::kWidth + x) * 4 + 2];
                const int b = large[((size_t)(y * kTimes + 2) * Canvas::kWidth + x * kTimes + 2) * 4 + 2];
                if (x > 44 || y > 44) most = std::max(most, a);
                apart = std::max(apart, std::abs(a - b));
            }
        std::printf("  radius %ls, spread %ls: up to %d beside it, %d apart\n", radius, spread, most, apart);
        CHECK(most > 40 && apart <= 14);
    }
}

// Tilted over the display's edge, with light round it, a panel that stands still is the same the first time and each
// time after, when it is drawn from the picture kept of it.
TEST(alcmotion_a_tilted_panel_cut_at_the_edge_stays_as_it_was_drawn) {
    Canvas canvas;
    CHECK(canvas.Show(L"<settings><glow strength=\"1\"/></settings><div extend=\"glow\" anchor=\"top-left\" margin=\"0\" offset-x=\"-4\" size=\"40\" rotate-y=\"30\">"
                      L"<div style=\"width: 1em; height: 1em; background: #FF0000\"></div></div>"));
    const std::vector<uint8_t> first = canvas.Draw();
    CHECK(Where(first, Red).left == 0 && Where(first, Red).count > 1000);
    for (int i = 0; i < 4; ++i) {
        const std::vector<uint8_t> again = canvas.Draw();
        int apart = again.size() == first.size() ? 0 : 255;
        for (size_t at = 0; at < again.size() && at < first.size(); ++at) apart = std::max(apart, std::abs(again[at] - first[at]));
        CHECK(apart <= 2);
    }
    CHECK(canvas.view.ComposedBytes() > 0);
}

TEST(alcmotion_a_panels_plane_is_none_or_six_numbers_that_can_be_seen) {
    const auto c = Compile(L"<div plane=\"0.8 0 0.1 0.9 0.02 0\">a</div>");
    CHECK(c != nullptr);
    if (!c) return;
    const skin::Skin s = skin::FromFormat2(c, L"");
    for (const wchar_t *good : {L"none", L"1 0 0 1 0 0", L"0.642238 0 0.033471 1.030405 -0.019676 0"}) CHECK(skin::Accepts(s, L"p1.plane", good));
    // Too few, too many, inside out, flattened, or past what corners could be dragged to.
    for (const wchar_t *bad : {L"", L"1 0 0 1 0", L"1 0 0 1 0 0 0", L"-1 0 0 1 0 0", L"1 1 1 1 0 0", L"200 0 0 1 0 0", L"1 0 0 1 11 0", L"a 0 0 1 0 0"})
        CHECK(!skin::Accepts(s, L"p1.plane", bad));
    CHECK(skin::Accepts(s, L"p1.reflection-plane", L"-1.4 0.26 -0.27") && skin::Accepts(s, L"p1.reflection-plane", L"none"));
    for (const wchar_t *bad : {L"-1.4 0.26", L"0 0 0", L"0 -1 0", L"0 1 11"}) CHECK(!skin::Accepts(s, L"p1.reflection-plane", bad));
    std::map<std::wstring, std::wstring> offered;
    for (const skin::Part &p : skin::Parts(s))
        for (const skin::Adjustment &a : p.adjustments) offered[a.key] = skin::Effective(s, {}, a);
    CHECK(offered[L"p1.plane"] == L"0.8 0 0.1 0.9 0.02 0" && offered[L"p1.reflection-plane"] == L"none");
    CHECK(theme::IsSetKey(L"p1.plane") && theme::IsSetKey(L"p12.reflection-plane") && !theme::IsSetKey(L"p1.planes"));
}

TEST(alcmotion_a_panels_tilt_is_set_within_its_limits) {
    const auto c = Compile(L"<div rotate-x=\"10\" rotate-y=\"-20\" perspective=\"0.5\">a</div>");
    CHECK(c != nullptr);
    if (!c) return;
    const skin::Skin s = skin::FromFormat2(c, L"");
    CHECK(skin::Accepts(s, L"p1.rotate-x", L"-75") && skin::Accepts(s, L"p1.rotate-y", L"75") && !skin::Accepts(s, L"p1.rotate-y", L"76"));
    CHECK(skin::Accepts(s, L"p1.perspective", L"3") && !skin::Accepts(s, L"p1.perspective", L"3.1") && !skin::Accepts(s, L"p1.perspective", L"-1"));
    // As the markup gives them, offered to the person.
    std::map<std::wstring, std::wstring> offered;
    for (const skin::Part &p : skin::Parts(s))
        for (const skin::Adjustment &a : p.adjustments) offered[a.key] = skin::Effective(s, {}, a);
    CHECK(offered[L"p1.rotate-x"] == L"10" && offered[L"p1.rotate-y"] == L"-20" && offered[L"p1.perspective"] == L"0.5");
    CHECK(Fails(L"<div rotate-x=\"80\">a</div>", L"is not a value for rotate-x on a panel"));
}

TEST(alcmotion_pinned_panels_stand_as_far_apart_on_a_display_of_any_shape) {
    // Whether a panel is pinned to its anchor is the person's to say, and the component's before that.
    CHECK(Fails(L"<div pin=\"yes\">a</div>", L"is not a value for pin on a panel"));
    CHECK(Compile(L"<div><p pin=\"true\">a</p></div>") == nullptr);
    const auto c = Compile(L"<div pin=\"true\">a</div><div resize=\"none\">b</div>");
    CHECK(c != nullptr);
    if (!c) return;
    const skin::Skin s = skin::FromFormat2(c, L"");
    CHECK(skin::Accepts(s, L"p2.pin", L"true") && skin::Accepts(s, L"p1.pin", L"false") && !skin::Accepts(s, L"p1.pin", L"1"));
    std::map<std::wstring, std::wstring> offered;
    for (const skin::Part &p : skin::Parts(s))
        for (const skin::Adjustment &a : p.adjustments) offered[a.key] = skin::Effective(s, {}, a);
    CHECK(offered[L"p1.pin"] == L"true" && offered[L"p2.pin"] == L"false");
    CHECK(theme::IsSetKey(L"p1.pin") && theme::IsSetKey(L"p12.pin") && !theme::IsSetKey(L"p1.l1.pin") && !theme::IsSetKey(L"p1.pins"));
    std::vector<std::wstring> problems;
    const Settings read = ParseSettings(L"theme = default\ntheme.default.clock.p1.pin = true\n", &problems);
    CHECK(problems.empty() && read.themeOverrides.at(L"default").instances.at(L"clock").values.at(L"p1.pin") == L"true");

    // Three in a row from a corner, each 3 em wide: on every shape of display the first as far from the corner
    // and the others as far from it, in shares of the height, which what is not pinned does not do.
    const std::wstring row = L"<div anchor=\"bottom-left\" size=\"5\" style=\"width: 3em; height: 1em; background: #FF0000\"></div>"
                             L"<div anchor=\"bottom-left\" size=\"5\" offset-x=\"20\" style=\"width: 3em; height: 1em; background: #FF0000\"></div>"
                             L"<div anchor=\"bottom-left\" size=\"5\" offset-x=\"40\" style=\"width: 3em; height: 1em; background: #FF0000\"></div>";
    auto gaps = [&](bool pin, UINT width, UINT height) {
        std::map<std::wstring, std::wstring> set;
        if (pin) set = {{L"p1.pin", L"true"}, {L"p2.pin", L"true"}, {L"p3.pin", L"true"}};
        Canvas canvas;
        CHECK(canvas.Show(row, 50, nullptr, set));
        canvas.Draw(width, height);
        const D2D1_RECT_F a = canvas.BoundOf(L"p1"), b = canvas.BoundOf(L"p2"), d = canvas.BoundOf(L"p3");
        const float h = (float)height;
        return std::array<float, 4>{a.left / h, (b.left - a.right) / h, (d.left - b.right) / h, (h - a.bottom) / h};
    };
    for (const auto &[width, height] : {std::pair<UINT, UINT>{640, 360}, {640, 274}, {480, 360}, {576, 360}, {270, 360}}) {
        const std::array<float, 4> g = gaps(true, width, height);
        const float pixel = 1.5f / (float)height;
        CHECK(Near(g[0], 0.07f, pixel) && Near(g[1], 0.05f, pixel) && Near(g[2], 0.05f, pixel) && Near(g[3], 0.07f, pixel));
    }
    CHECK(gaps(false, 640, 274)[1] > gaps(false, 480, 360)[1] + 0.1f);

    // Held at the right, at the middle and on its own, by the same rule.
    for (const auto &[anchor, left] : {std::pair<const wchar_t *, float>{L"top-right", 480.0f - 0.07f * 360 - 54 - 36}, {L"center", 240.0f - 27 - 36}}) {
        Canvas canvas;
        CHECK(canvas.Show(L"<div size=\"5\" pin=\"true\" offset-x=\"-10\" style=\"width: 3em; height: 1em; background: #FF0000\"></div>", 50, nullptr, {{L"p1.anchor", anchor}}));
        canvas.Draw(480, 360);
        CHECK(Near(canvas.BoundOf(L"p1").left, left, 1.5f));
    }
}

TEST(alcmotion_panels_may_be_far_larger_than_the_display) {
    // A format 2 panel's size goes to 200 (percent of the display's height) and its offsets to 500
    // percent either way, so that it can be several displays large and placed far past the edges.
    const auto c = Compile(L"<div>a</div>");
    CHECK(c != nullptr);
    if (!c) return;
    const skin::Skin s = skin::FromFormat2(c, L"");
    CHECK(skin::Accepts(s, L"p1.size", L"200") && skin::Accepts(s, L"p1.size", L"1") && !skin::Accepts(s, L"p1.size", L"200.5"));
    CHECK(skin::Accepts(s, L"p1.offset-x", L"-500") && skin::Accepts(s, L"p1.offset-y", L"500") && !skin::Accepts(s, L"p1.offset-x", L"501"));
    CHECK(skin::Accepts(s, L"p1.size", L"50") && skin::Accepts(s, L"p1.offset-y", L"-50"));  // what was valid still is
    double sizeMax = 0, offsetMax = 0;
    for (const skin::Part &p : skin::Parts(s))
        for (const skin::Adjustment &a : p.adjustments) {
            if (a.key == L"p1.size") sizeMax = a.max;
            if (a.key == L"p1.offset-x") offsetMax = a.max;
        }
    CHECK(sizeMax == 200 && offsetMax == 500);
    CHECK(Compile(L"<div size=\"150\" offset-x=\"-300\">a</div>") != nullptr);
    CHECK(Fails(L"<div size=\"201\">a</div>", L"is not a value for size on a panel"));

    const float W = (float)Canvas::kWidth, H = (float)Canvas::kHeight;
    auto boundOf = [](Canvas &canvas) {
        const std::vector<SkinView::Bound> b = canvas.view.Bounds(0);
        return b.empty() ? D2D1::RectF() : b[0].rect;
    };
    // A square three displays high, held by its middle: placed by its offsets as a smaller one is,
    // rather than centred on the display as it was.
    const std::wstring square = L"<div anchor=\"center\" size=\"10\" style=\"width: 3em; height: 3em; background: #FF0000\"></div>";
    {
        Canvas canvas;
        CHECK(canvas.Show(square, 50, nullptr, {{L"p1.size", L"100"}, {L"p1.offset-y", L"100"}}));
        canvas.Draw();
        const D2D1_RECT_F b = boundOf(canvas);
        CHECK(Near(b.top, 0.0f, 1.5f) && Near(b.bottom - b.top, 3.0f * H, 2.0f) && Near((b.left + b.right) / 2.0f, W / 2.0f, 1.5f));
    }
    // Sent far past an edge, a quarter of the display stays covered.
    {
        Canvas canvas;
        CHECK(canvas.Show(square, 50, nullptr, {{L"p1.size", L"100"}, {L"p1.offset-y", L"500"}}));
        const Spot red = Where(canvas.Draw(), Red);
        CHECK(Near(boundOf(canvas).top, 0.75f * H, 1.5f) && Near((float)red.top, 0.75f * H, 1.5f) && red.bottom == (int)H - 1);
    }
    {
        Canvas canvas;
        CHECK(canvas.Show(square, 50, nullptr, {{L"p1.size", L"100"}, {L"p1.offset-x", L"-200"}}));
        const Spot red = Where(canvas.Draw(), Red);
        CHECK(Near(boundOf(canvas).right, 0.25f * W, 1.5f) && red.left == 0 && Near((float)red.right + 1.0f, 0.25f * W, 1.5f));
    }
    // At most four displays each way: larger, it is drawn smaller to fit, about where it is held.
    {
        Canvas canvas;
        CHECK(canvas.Show(square, 50, nullptr, {{L"p1.size", L"200"}}));
        canvas.Draw();
        const D2D1_RECT_F b = boundOf(canvas);
        CHECK(Near(b.bottom - b.top, 4.0f * H, 3.0f) && Near((b.top + b.bottom) / 2.0f, H / 2.0f, 1.5f));
    }
    // A panel as wide as the display is centred on it whatever it is placed by, as a band or a spectrum
    // across the whole display always was; one a little narrower hangs past the edge its offsets put it at.
    {
        Canvas canvas;
        CHECK(canvas.Show(L"<div anchor=\"bottom-left\" margin=\"0\" size=\"10\" style=\"width: 100vw; height: 1em; background: #FF0000\"></div>", 50,
                          nullptr, {{L"p1.offset-x", L"10"}}));
        const Spot red = Where(canvas.Draw(), Red);
        CHECK(red.left == 0 && red.right == (int)W - 1 && Near(boundOf(canvas).left, 0.0f, 0.5f));
    }
    // Across a display taller than wide a panel keeps within its margins, as it did: a theme made on a
    // landscape display is brought in on a portrait one. Down it, it may still be larger.
    {
        Canvas canvas;
        CHECK(canvas.Show(square, 50, nullptr, {{L"p1.size", L"100"}}));
        canvas.Draw(200, 360);
        const D2D1_RECT_F b = boundOf(canvas);
        CHECK(Near(b.right - b.left, 200.0f - 2.0f * 0.07f * 200.0f, 2.0f) && Near(b.left, 0.07f * 200.0f, 1.5f));
    }
    // A panel far wider than the display keeps in its bitmap only what can come onto the display, with
    // room round it; what shows is the same.
    {
        Canvas canvas;
        const std::wstring band = L"<div anchor=\"left\" margin=\"0\" size=\"5\" style=\"width: 12em; height: 1em; background: #FF0000\"></div>";
        CHECK(canvas.Show(band, 50, nullptr, {{L"p1.size", L"50"}, {L"p1.offset-x", L"-100"}}));
        const Spot red = Where(canvas.Draw(), Red);
        const D2D1_RECT_F b = boundOf(canvas);
        CHECK(Near(b.left, -W, 1.5f) && Near(b.right - b.left, 12.0f * 0.5f * H, 2.0f));
        CHECK(red.left == 0 && red.right == (int)W - 1 && Near((float)red.Height(), 0.5f * H, 1.5f));
        const size_t whole = (size_t)(12.0f * 0.5f * H) * (size_t)(0.5f * H) * 4;
        CHECK(canvas.view.PanelBytes() > 0 && canvas.view.PanelBytes() < whole * 3 / 4);
    }
    // And no more than a bitmap can be: on a display so wide that the room round it is past that, the
    // panel is still drawn; the picture holds that display's left end.
    {
        Canvas canvas;
        const std::wstring band = L"<div anchor=\"center\" margin=\"0\" size=\"10\" style=\"width: 500em; height: 0.5em; background: #FF0000\"></div>";
        CHECK(canvas.Show(band, 50, nullptr, {{L"p1.size", L"100"}}));
        const Spot red = Where(canvas.Draw(9000, 60), Red);
        const D2D1_RECT_F b = boundOf(canvas);
        CHECK(Near(b.right - b.left, 30000.0f, 4.0f) && Near((b.left + b.right) / 2.0f, 4500.0f, 2.0f));
        CHECK(red.left == 0 && red.right == (int)W - 1 && Near((float)red.Height(), 30.0f, 1.5f));
    }
    // What does not fit at the component's own size is drawn smaller to fit, as it always was: a frame
    // made for a wider display, a long title. Made larger than that it grows from there as many times as
    // it was made larger, past the display's edges, without a jump; made smaller, it stays within them.
    {
        const std::wstring frame = L"<div anchor=\"center\" margin=\"0\" size=\"10\" resize=\"free\" width=\"20\" height=\"2\""
                                   L" style=\"background: #FF0000\"></div>";  // 720 pixels across 640
        auto wide = [&](const std::map<std::wstring, std::wstring> &values) {
            Canvas canvas;
            if (!canvas.Show(frame, 50, nullptr, values)) return -1.0f;
            canvas.Draw();
            const D2D1_RECT_F b = boundOf(canvas);
            return b.right - b.left;
        };
        CHECK(Near(wide({}), W, 1.5f));
        CHECK(Near(wide({{L"p1.size", L"10"}, {L"p1.width", L"20"}}), W, 1.5f));  // set to what it is
        CHECK(Near(wide({{L"p1.size", L"10.1"}}), 1.01f * W, 1.5f));
        CHECK(Near(wide({{L"p1.size", L"15"}}), 1.5f * W, 2.0f));
        CHECK(Near(wide({{L"p1.width", L"30"}}), 1.5f * W, 2.0f));
        CHECK(Near(wide({{L"p1.size", L"9"}}), W, 1.5f));       // 648 pixels
        CHECK(Near(wide({{L"p1.size", L"5"}}), 360.0f, 1.5f));  // as it is made, where that fits
    }
    // Rising in, a panel that hangs far past the top shows what lies above the display on the way.
    {
        Canvas canvas;
        const std::wstring tall = L"<div anchor=\"top\" margin=\"0\" size=\"100\" enter=\"rise\" enter-duration=\"1\""
                                  L" style=\"width: 1em; height: 4em; background: #FF0000\"></div>";
        CHECK(canvas.Show(tall, 50, nullptr, {{L"p1.offset-y", L"-250"}}));
        canvas.view.SetEntrance(0.2f);
        const std::vector<uint8_t> px = canvas.Draw();
        auto red = [&](int y) { return (int)px[((size_t)y * Canvas::kWidth + Canvas::kWidth / 2) * 4 + 2]; };
        CHECK(red(200) > 0 && std::abs(red(0) - red(200)) <= 2);
    }
}

TEST(alcmotion_a_panel_larger_than_the_display_keeps_what_can_be_seen_of_it) {
    // Three displays high, held by its middle, with a bar down each side that lies wholly past the display's edge: light
    // from the bars comes in over it. One that zooms in keeps much more round the display, and both show the same.
    const std::wstring glow = L"<settings><glow strength=\"3\" radius=\"0.4\" softness=\"1\"/></settings><div extend=\"glow\" anchor=\"center\" margin=\"0\" size=\"10\" enter=\"",
                       bars = L"\" style=\"width: 3em; height: 3em; display: flex; justify-content: space-between\">"
                              L"<div style=\"width: 0.5em; background: #FF0000\"></div><div style=\"width: 0.5em; background: #FF0000\"></div></div>";
    Canvas fades, zooms;
    CHECK(fades.Show(glow + L"fade" + bars, 50, nullptr, {{L"p1.size", L"100"}}) && zooms.Show(glow + L"zoom" + bars, 50, nullptr, {{L"p1.size", L"100"}}));
    const std::vector<uint8_t> a = fades.Draw(), b = zooms.Draw();
    CHECK(a.size() == b.size() && !a.empty());
    int most = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) most = std::max(most, std::abs((int)a[i] - (int)b[i]));
    CHECK(most <= 6);  // a wide blur of Direct2D comes out some levels apart by where in its picture it lies
    const auto red = [&](int x) { return (int)a[((size_t)(Canvas::kHeight / 2) * Canvas::kWidth + x) * 4 + 2]; };
    CHECK(red(2) > 20 && red(Canvas::kWidth - 3) > 20 && red(Canvas::kWidth / 2) < 4);
    CHECK(fades.view.PanelBytes() > 0 && fades.view.PanelBytes() * 2 < zooms.view.PanelBytes());
    std::printf("      %zu KB of %zu, %d at most apart\n", fades.view.PanelBytes() / 1024, zooms.view.PanelBytes() / 1024, most);
}

TEST(alcmotion_buttons_press_and_follow_the_pointer) {
    // What a button does it calls: a built-in method, a function of a script.
    CHECK(Fails(L"<div><button>a</button></div>", L"a <button> calls something: on:click={...}"));
    CHECK(Fails(L"<div><button action=\"launch\">a</button></div>", L"a button calls what it does: on:click={Media.pause()}"));
    CHECK(Fails(L"<div><button wheel-up=\"wake\">a</button></div>", L"a button calls what it does"));
    CHECK(Fails(L"<div><button on:click={Component.setPage(2)}>a</button></div>", L"Component.setPage takes one value it can carry out"));
    CHECK(Fails(L"<div><button on:click={System.setVolume(2)}>a</button></div>", L"System.setVolume is not declared"));
    CHECK(Fails(L"<div><button on:click={Screen.wake(1)}>a</button></div>", L"Screen.wake takes no arguments"));
    CHECK(Fails(L"<div><button on:click={Theme.launch()}>a</button></div>", L"Theme.launch is not a method AnimeLogon has"));
    // States are the sheet's.
    CHECK(Fails(L"<div><button on:click={Screen.wake()} hover:opacity=\"1\">a</button></div>", L"button:hover"));
    CHECK(Fails(L"<div><button on:click={Screen.wake()} pressed:scale=\"0.9\">a</button></div>", L"button:active"));
    auto parses = [](const std::wstring &meta) {
        alc::Component c;
        return alc::Parse(ToUtf8(meta + L"<div>a</div>"), &c, nullptr) ? c.pages : -1;
    };
    CHECK(parses(L"<meta format=\"2\" name=\"T\" pages=\"3\"/>") == 3 && parses(L"<meta format=\"2\" name=\"T\" pages=\"0\"/>") == -1);
    CHECK(parses(L"<meta format=\"2\" name=\"T\" pages=\"21\"/>") == -1 && parses(L"<meta format=\"2\" name=\"T\"/>") == 1);

    // Pages go round.
    CHECK(alc::PageAfter(L"component.page.next", 3, 3) == 1 && alc::PageAfter(L"component.page.previous", 1, 3) == 3);
    CHECK(alc::PageAfter(L"component.page.set:2", 3, 3) == 2 && alc::PageAfter(L"wake", 2, 3) == 2);
    CHECK(alc::IsAction(L"component.page.set:3", 3) && !alc::IsAction(L"component.page.set:4", 3) && !alc::IsAction(L"component.page.set:01", 3));

    // Evaluated with the page, and as the pointer has the button: hovered, held down.
    auto c = std::make_shared<alc::Component>();
    std::wstring error;
    CHECK(alc::Parse(ToUtf8(L"<meta format=\"2\" name=\"T\" pages=\"3\"/>"
                            L"<div><p><button on:click={Component.nextPage()} on:longpress={Screen.wake()}>"
                            L"<span class=\"dot\"></span>Next {Component.page}/{Component.pages}</button></p></div>"
                            L"<style>button { opacity: 1 } button:hover { opacity: 0.8 } button:active { scale: 0.9 }"
                            L" .dot { display: inline-block; width: 1em; height: 1em; background: #FFFFFF }"
                            L" button:active .dot { background: #FF0000 }</style>"),
                     c.get(), &error));
    if (!error.empty()) std::printf("  %ls\n", error.c_str());
    alc::Moment m = At();
    m.page = 2;
    const skin::Resolved still = alc::Instance(c, {}).Render(m);
    CHECK(still.buttons.size() == 1 && still.panels.size() == 1);
    if (still.buttons.size() != 1 || still.panels.size() != 1) return;
    const std::wstring key = still.buttons[0].key;
    CHECK(still.buttons[0].action == L"component.page.next" && still.buttons[0].longpress == L"wake");
    const skin::Box *button = boxes::First(still, L"button");
    CHECK(button && button->button == 0 && boxes::TextOf(*button) == L"Next 2/3" && button->style.opacity == 1.0f && !button->style.scale);
    m.hovered = {key};
    const skin::Resolved hovered = alc::Instance(c, {}).Render(m);
    CHECK(boxes::First(hovered, L"button")->style.opacity == 0.8f && !boxes::First(hovered, L"button")->style.scale);
    m.pressed = key;
    const skin::Resolved pressed = alc::Instance(c, {}).Render(m);
    const skin::Box *held = boxes::First(pressed, L"button"), *dot = boxes::First(pressed, L"span");
    CHECK(held && held->style.opacity == 0.8f && held->style.scale && held->style.scale->first == 0.9f);
    CHECK(dot && dot->style.backgroundColor.Argb() == 0xFFFF0000u);

    // Drawn: each button can be pressed where it is.
    Canvas flow;
    CHECK(flow.Show(L"<div anchor=\"top-left\" margin=\"0\" size=\"20\"><p>A<button on:click={Screen.wake()} "
                    L"style=\"display: inline-block; width: 1em; height: 1em; margin-left: 1em; background: #FF0000\"></button></p></div>"));
    const Spot square = Where(flow.Draw(), Red);
    const std::vector<SkinView::Region> regions = flow.view.Regions(0);
    CHECK(regions.size() == 1);
    if (regions.size() == 1) {
        CHECK(regions[0].button.action == L"wake");
        CHECK(Near(regions[0].rect.left, (float)square.left, 1.5f) && Near(regions[0].rect.right, square.right + 1.0f, 1.5f));
    }
    Canvas placed;
    CHECK(placed.Show(L"<div anchor=\"top-left\" margin=\"0\" size=\"20\"><div style=\"position: relative; width: 4em; height: 4em\">"
                      L"<button on:click={Component.nextPage()} class=\"b\"></button></div></div>"
                      L"<style>.b { position: absolute; left: 2.5em; top: 0.5em; width: 1em; height: 1em; background: #FF0000;"
                      L" transition: scale 0.5s linear } .b:active { scale: 0.5 }</style>"));
    placed.Draw();
    const std::vector<SkinView::Region> there = placed.view.Regions(0);
    const float em = Canvas::kHeight * 0.2f;
    CHECK(there.size() == 1);
    if (there.size() == 1) CHECK(Near((there[0].rect.left + there[0].rect.right) / 2, 3 * em, 1.5f) && Near(there[0].rect.right - there[0].rect.left, em, 1.5f));
    // Held down, it shrinks as :active says, easing there.
    placed.view.SetPointer(1, {}, there.empty() ? L"" : there[0].button.key);
    placed.view.Tick(Friday(), 1);
    placed.clock += 1.0;
    const Spot shrunk = Where(placed.Draw(), Red);
    CHECK(Near((float)shrunk.Width(), 0.5f * em, 2.0f));
}

TEST(alcmotion_sliders_set_what_they_bind) {
    // A slider sets a value AnimeLogon can set, named alone; it holds nothing, and is not in a button.
    CHECK(Fails(L"<div><input type=\"range\"></div>", L"a slider needs bind:value"));
    CHECK(Fails(L"<div><input type=\"range\" bind:value={Battery.level}></div>",
                L"a slider sets System.volume, System.brightness, Media.progress or Wallpaper.volume"));
    CHECK(Fails(L"<div><input type=\"range\" bind:value={System.volume * 2}></div>", L"a slider sets System.volume"));
    CHECK(Fails(L"<div><input type=\"text\" bind:value={System.volume}></div>", L"type=\"range\""));
    CHECK(Fails(L"<div><button on:click={Screen.wake()}><input type=\"range\" bind:value={System.volume}></button></div>", L"a button holds no buttons or sliders"));
    CHECK(Fails(L"<div><input type=\"range\" bind:value={System.volume} step=\"3\"></div>", L"a slider's step is a share of its length"));
    CHECK(Fails(L"<div><p><input type=\"range\" bind:value={ System.brightness }></p></div>",
                L"a slider on System.brightness: System.setBrightness is not declared: add brightness to <system allow>"));
    CHECK(Compile(L"<permissions><system allow=\"brightness\" description=\"b\"/></permissions>"
                  L"<div><p><input type=\"range\" bind:value={ System.brightness } step=\"0.1\"></p></div>") != nullptr);

    // The system actions, written as words.
    alc::SystemAction a;
    CHECK(alc::ParseSystemAction(L"system.volume.step:+5", &a) && a.what == alc::SystemAction::What::Volume &&
          a.how == alc::SystemAction::How::Step && a.amount == 5);
    CHECK(alc::ParseSystemAction(L"system.brightness.step:-10", &a) && a.what == alc::SystemAction::What::Brightness && a.amount == -10);
    CHECK(alc::ParseSystemAction(L"system.volume.set:0", &a) && a.how == alc::SystemAction::How::Set && a.amount == 0);
    CHECK(alc::ParseSystemAction(L"system.brightness.set:100", &a) && a.amount == 100);
    CHECK(alc::ParseSystemAction(L"system.mute.toggle", &a) && a.what == alc::SystemAction::What::Mute);
    // A component cannot turn the displays off: display.off is no action, Screen.displayOff no method.
    for (const wchar_t *bad : {L"system.volume.step:5", L"system.volume.step:+0", L"system.volume.step:+101", L"system.volume.set:101",
                               L"system.volume.set:05", L"system.volume.set:-1", L"system.volume.set:", L"System.mute.on",
                               L"System.brightness", L"display.on", L"display.off", L"system.volume.step:+5 "})
        CHECK(!alc::ParseSystemAction(bad, nullptr) && !alc::IsAction(bad, 1));
    CHECK(alc::IsAction(L"system.volume.step:-2", 1));
    CHECK(!alc::IsMethod(L"Screen.displayOff") && alc::MethodArgs(L"Screen.displayOff") == -1);
    const std::vector<std::wstring> methods = alc::MethodNames();
    CHECK(std::find(methods.begin(), methods.end(), L"Screen.displayOff") == methods.end() &&
          std::find(methods.begin(), methods.end(), L"Screen.wake") != methods.end());
    CHECK(Fails(L"<div><button on:click={Screen.displayOff()}>a</button></div>", L"Screen.displayOff is not a method AnimeLogon has"));
    CHECK(Fails(L"<div><button on:pointerdown={Screen.displayOff()}>a</button></div>", L"Screen.displayOff"));
    CHECK(Fails(L"<permissions><keys key=\"space\" action={Screen.displayOff()} description=\"Dark\"/></permissions><div></div>",
                L"not Screen.displayOff"));
    const auto plain = Compile(L"<div></div>");
    CHECK(plain && !alc::MayAct(*plain, L"display.off") && alc::MayAct(*plain, L"wake"));  // nor its frontend script
    CHECK(Compile(L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions><div><p><button on:click={System.toggleMute()} "
                  L"on:wheel-up={System.stepVolume(0.02)} on:wheel-down={System.stepVolume(-0.02)} on:longpress={Screen.wake()}>a</button></p></div>") != nullptr);

    // Evaluated: filled to the value, a button of its own that sets it.
    data::Snapshot d;
    d.system.volume = 0.4f;
    d.system.mute = true;
    d.system.device = L"Speakers";
    d.system.brightness = 0.75f;
    auto c = std::make_shared<alc::Component>();
    CHECK(alc::Parse(ToUtf8(kMeta + L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions>"
                                    L"<div><p>{System.volume} {System.mute} {System.device} {System.brightness}</p>"
                                    L"<input type=\"range\" bind:value={System.volume} step=\"0.1\" style=\"width: 4em\"></div>"),
                     c.get(), nullptr));
    CHECK(alc::Instance(c, {}).reads().system);
    alc::Moment m = At(&d);
    const skin::Resolved r = alc::Instance(c, {}).Render(m);
    CHECK(r.panels.size() == 1 && r.buttons.size() == 1);
    if (r.panels.size() != 1 || r.buttons.size() != 1) return;
    CHECK(boxes::Words(r) == L"0.4 true Speakers 0.75");
    const skin::Box *s = boxes::First(r, L"input");
    CHECK(s && s->button == 0 && Near(s->fraction, 0.4f, 0.001f) && s->style.width.rem == 4.0f);
    CHECK(r.buttons[0].binds == L"system.volume" && r.buttons[0].step == 0.1f && r.buttons[0].action.empty());
    // With nothing known it is empty, and System.* has nothing to say.
    const skin::Resolved unknown = alc::Instance(c, {}).Render(At());
    CHECK(unknown.panels.size() == 1 && boxes::First(unknown, L"input") && boxes::First(unknown, L"input")->fraction <= 0.0f &&
          boxes::Words(unknown).empty());
    CHECK(!alc::Instance(Compile(L"<div>a</div>"), {}).reads().system);
    CHECK(!alc::Instance(Compile(L"<div><button on:click={Screen.wake()}>a</button></div>"), {}).reads().system);

    // Drawn: pressed along its track, at least kGrip em tall, its ends where the track's are.
    Canvas flow;
    CHECK(flow.Show(L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions>"
                    L"<div anchor=\"top-left\" margin=\"0\" size=\"20\"><p>A<input type=\"range\" bind:value={System.volume} "
                    L"style=\"width: 4em; height: 0.1em; margin-left: 1em; accent-color: #FF0000\"></p></div>"));
    flow.Draw();
    const float em = Canvas::kHeight * 0.2f;
    const std::vector<SkinView::Region> regions = flow.view.Regions(0);
    CHECK(regions.size() == 1);
    if (regions.size() == 1) {
        const SkinView::Region &g = regions[0];
        CHECK(g.button.binds == L"system.volume");
        CHECK(Near(g.to.x - g.from.x, 4 * em, 1.5f) && Near(g.from.y, g.to.y, 0.5f));
        CHECK(g.rect.bottom - g.rect.top >= SkinView::kGrip * em - 1.0f && g.rect.left <= g.from.x + 0.5f && g.rect.right >= g.to.x - 0.5f);
    }
    // Turned upright, empty at the bottom: its ends are one above the other.
    Canvas upright;
    CHECK(upright.Show(L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions>"
                       L"<div anchor=\"top-left\" margin=\"0\" size=\"20\"><div style=\"position: relative; width: 4em; height: 4em\">"
                       L"<input type=\"range\" bind:value={System.volume} style=\"position: absolute; left: 0.5em; top: 1.95em; width: 3em; height: 0.1em; rotate: -90deg\"></div></div>"));
    upright.Draw();
    const std::vector<SkinView::Region> standing = upright.view.Regions(0);
    CHECK(standing.size() == 1);
    if (standing.size() == 1) {
        const SkinView::Region &g = standing[0];
        CHECK(Near(g.from.x, g.to.x, 1.0f) && Near(g.from.y - g.to.y, 3 * em, 1.5f));
        CHECK(Near((g.from.x + g.to.x) / 2, 2 * em, 1.5f) && Near((g.from.y + g.to.y) / 2, 2 * em, 1.5f));
    }
}

TEST(alcmotion_wallpaper_actions_and_data) {
    // The wallpaper's own actions, written as words.
    alc::WallpaperAction a;
    CHECK(alc::ParseWallpaperAction(L"wallpaper.volume.step:+10", &a) && a.what == alc::WallpaperAction::What::Volume && !a.set &&
          a.amount == 10);
    CHECK(alc::ParseWallpaperAction(L"wallpaper.volume.step:-5", &a) && a.amount == -5);
    CHECK(alc::ParseWallpaperAction(L"wallpaper.volume.set:0", &a) && a.set && a.amount == 0);
    CHECK(alc::ParseWallpaperAction(L"wallpaper.volume.set:100", &a) && a.set && a.amount == 100);
    CHECK(alc::ParseWallpaperAction(L"wallpaper.mute.toggle", &a) && a.what == alc::WallpaperAction::What::Mute);
    for (const wchar_t *bad : {L"wallpaper.volume.step:5", L"wallpaper.volume.step:+0", L"wallpaper.volume.set:101", L"wallpaper.volume.set:07",
                               L"Wallpaper.volume", L"Wallpaper.mute", L"Wallpaper.sound.toggle", L"wallpaper.pause.toggle", L"wallpaper",
                               L"wallpaper.toggle", L"wallpaper.play", L"wallpaper.pause",
                               L"theme.next", L"theme.previous", L"theme.next:2", L"theme.random", L"scene.set:speed=2"})
        CHECK(!alc::ParseWallpaperAction(bad, nullptr) && !alc::IsAction(bad, 1));
    CHECK(alc::IsAction(L"wallpaper.mute.toggle", 1));
    CHECK(alc::IsBindable(L"Wallpaper.volume") && !alc::IsBindable(L"Wallpaper.mute"));
    CHECK(Compile(L"<permissions><keys key=\"right\" action={Component.nextPage()} description=\"right\"/></permissions><div><p><button on:click={Component.previousPage()}>a</button>"
                  L"<button on:click={Wallpaper.toggleMute()} on:longpress={Wallpaper.setVolume(0.5)}>b</button></p></div>") != nullptr);
    // A component never holds the wallpaper still, nor shows another theme: which theme is up is
    // AnimeLogon's to say.
    for (const wchar_t *refused : {L"Wallpaper.toggle()", L"Wallpaper.pause()", L"Wallpaper.play()", L"Theme.next()", L"Theme.previous()"}) {
        std::wstring why;
        CHECK(Compile(std::wstring(L"<div><p><button on:click={") + refused + L"}>b</button></p></div>", &why) == nullptr &&
              why.find(L"is not a method AnimeLogon has") != std::wstring::npos);
    }

    // Evaluated: what the wallpaper is now, and a slider on the music's level.
    const auto c = Compile(L"<div><p>{Wallpaper.volume} {Wallpaper.mute}</p>"
                           L"<input type=\"range\" bind:value={Wallpaper.volume} step=\"0.05\"></div>");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(!alc::Instance(c, {}).reads().system && !alc::Instance(c, {}).reads().media);
    data::Snapshot d;
    d.wallpaper.volume = 0.7f;
    d.wallpaper.mute = true;
    const skin::Resolved r = alc::Instance(c, {}).Render(At(&d));
    CHECK(r.panels.size() == 1 && r.buttons.size() == 1);
    if (r.panels.size() != 1 || r.buttons.size() != 1) return;
    CHECK(boxes::Words(r) == L"0.7 true");
    CHECK(boxes::First(r, L"input") && Near(boxes::First(r, L"input")->fraction, 0.7f, 0.001f) && r.buttons[0].binds == L"wallpaper.volume" &&
          r.buttons[0].step == 0.05f);
    // Without music its level and mute are nil.
    d.wallpaper = data::Wallpaper{};
    CHECK(boxes::Words(alc::Instance(c, {}).Render(At(&d))).empty());
    CHECK(boxes::Words(alc::Instance(c, {}).Render(At())).empty());
}

TEST(alcmotion_sounds_come_in) {
    // Written: a <sound> in an element, a sound in assets/ named outright; a button's sound too.
    CHECK(Compile(L"<div><sound src=\"assets/chime.wav\" volume=\"0.5\"/><p><sound src=\"assets/a.mp3\" volume={Settings.x}/></p></div>") ==
          nullptr);  // no setting x
    CHECK(Compile(L"<div><sound src=\"assets/chime.wav\" volume=\"0.5\"/><p><sound src=\"assets/a.mp3\"/></p>"
                  L"<p><button on:click={Screen.wake()} sound=\"assets/click.wav\">a</button></p></div>") != nullptr);
    CHECK(Fails(L"<div><sound/></div>", L"a <sound> needs a src in assets/"));
    CHECK(Fails(L"<div><sound src=\"assets/sun.png\"/></div>", L"a <sound> needs a src in assets/"));
    CHECK(Fails(L"<div><sound src=\"assets/{x}.wav\"/></div>", L"a <sound> needs a src in assets/"));
    CHECK(Fails(L"<div><sound src=\"assets/a.wav\" volume=\"2\"/></div>", L"volume"));
    CHECK(Fails(L"<div><sound src=\"assets/a.wav\" loop=\"true\"/></div>", L"loop"));
    CHECK(Fails(L"<sound src=\"assets/a.wav\"/>", L"<sound>"));
    CHECK(Fails(L"<div><p><button on:click={Screen.wake()} sound=\"assets/a.png\">a</button></p></div>", L"a button's sound is a sound in assets/"));

    // Evaluated: what is in the component this time, each known by its key.
    const auto c = Compile(L"<div><p><button on:click={Screen.wake()} sound=\"assets/click.wav\">a</button></p>"
                           L"{#if Battery.percent < 20}<sound src=\"assets/low.wav\" volume=\"0.5\"/>{/if}</div>");
    CHECK(c != nullptr);
    if (!c) return;
    data::Snapshot d;
    d.battery.state = data::BatteryState::Discharging;
    d.battery.percent = 50;
    skin::Resolved r = alc::Instance(c, {}).Render(At(&d));
    CHECK(r.buttons.size() == 1 && r.buttons[0].sound == L"assets/click.wav" && r.sounds.empty());
    d.battery.percent = 10;
    r = alc::Instance(c, {}).Render(At(&d));
    CHECK(r.sounds.size() == 1 && r.sounds[0].asset == L"assets/low.wav" && r.sounds[0].volume == 0.5f && !r.sounds[0].key.empty());

    // On the screen: a sound plays as it comes in, not when the component first shows.
    Canvas low;
    CHECK(low.Show(L"<div>{#if Battery.percent < 20}<sound src=\"assets/low.wav\" volume=\"0.5\"/>{/if}<p>a</p></div>", 10));
    CHECK(low.view.TakeSounds().empty());  // there from the start
    low.SetBattery(50);
    CHECK(low.view.TakeSounds().empty());
    low.SetBattery(15);
    std::vector<skin::Sound> came = low.view.TakeSounds();
    CHECK(came.size() == 1 && came[0].asset == L"assets/low.wav" && came[0].volume == 0.5f);
    CHECK(low.view.TakeSounds().empty());  // taken
    low.SetBattery(12);
    CHECK(low.view.TakeSounds().empty());  // still there: it does not come in again
    low.SetBattery(60);
    low.SetBattery(5);
    CHECK(low.view.TakeSounds().size() == 1);
    // Without an imported folder there is nothing to play it from.
    CHECK(low.view.SoundPath(L"assets/low.wav").empty());
}

TEST(alcmotion_keys_that_act_on_the_machine_read_it) {
    // A key's action needs what carries it out, as a button's does; what plays is read only where
    // <permissions> says so.
    const auto media = Compile(L"<permissions><keys key=\"space\" action={Media.toggle()} description=\"Pauses\"/>"
                               L"<media allow=\"toggle\" description=\"Pauses\"/></permissions><div></div>");
    const auto volume = Compile(L"<permissions><keys key=\"up\" action={System.stepVolume(0.05)} description=\"Louder\"/>"
                                L"<system allow=\"volume\" description=\"Louder\"/></permissions><div></div>");
    const auto page = Compile(L"<permissions><keys key=\"space\" action={Component.nextPage()} description=\"Next\"/></permissions><div></div>");
    CHECK(media && volume && page);
    if (!media || !volume || !page) return;
    const alc::Reads m = alc::Instance(media, {}).reads(), v = alc::Instance(volume, {}).reads(), p = alc::Instance(page, {}).reads();
    CHECK(m.controlsMedia && m.media && !m.system);  // what controls it starts the media session
    CHECK(v.system && !v.media);
    CHECK(!p.system && !p.media && !p.controlsMedia);
}

TEST(alcmotion_media_controls_read_what_plays) {
    // A slider on where the track is, and buttons that ask things of what plays.
    const auto c = Compile(L"<permissions><media allow=\"read previous toggle seek progress\" description=\"What plays\"/></permissions>"
                           L"<div><p><button on:click={Media.previous()}>a</button>"
                           L"<button on:click={Media.toggle()} on:wheel-up={Media.seek(10)} on:wheel-down={Media.seek(-10)}>b</button>"
                           L"<input type=\"range\" bind:value={Media.progress}></p></div>");
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Reads reads = alc::Instance(c, {}).reads();
    CHECK(reads.controlsMedia && reads.media && reads.playback && !reads.system);
    data::Snapshot d;
    d.media.state = data::MediaState::Paused;
    d.media.title = L"Song";
    d.media.position = 30.0;
    d.media.duration = 120.0;
    const skin::Resolved r = alc::Instance(c, {}).Render(At(&d));
    CHECK(r.buttons.size() == 3 && r.panels.size() == 1);
    if (r.buttons.size() != 3 || r.panels.size() != 1) return;
    CHECK(r.buttons[2].binds == L"media.progress" && boxes::First(r, L"input") && Near(boxes::First(r, L"input")->fraction, 0.25f, 0.001f));
    CHECK(Fails(L"<div><input type=\"range\" bind:value={Media.position}></div>", L"Media.progress or Wallpaper.volume, not Media.position"));
}

TEST(alcmotion_days_count_from_today_in_the_clocks_language) {
    // Friday 27 November 2026, in English.
    const auto c = Compile(LR"(<settings><date id="day" label="Day" default="2027-01-01"/></settings>
<div><p>{days(Settings.day)}</p><p>{days("2026-11-27")}</p><p>{days("2026-11-20")}</p><p>{days("2026-02-30") or "none"}</p><p>{Time.language}</p></div>)");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(boxes::Words(alc::Instance(c, {}).Render(At())) == L"35|0|-7|none|en-US");
    CHECK(boxes::Words(alc::Instance(c, {{L"day", L"2028-02-29"}}).Render(At())).rfind(L"459|", 0) == 0);
    CHECK(Fails(L"<div>{days()}</div>", L"days"));
}

TEST(alcmotion_settings_tree_and_ready_made_groups) {
    // The page's tree: top-level settings, a switch with what it shows under it, a group as a card,
    // <properties> with a group of its own and ready-made groups, and defaults that follow others.
    const auto c = Compile(LR"(<settings>
  <font id="font" label="Font"/>
  <color id="color" label="Colour" default="#FFEEDD"/>
  <toggle id="hide" label="Hide in silence" default="false">
    <number id="idle" label="Opacity in silence" while="off" default="1" min="0" max="1" step="0.01"/>
  </toggle>
  <colors id="colors" label="Colours" default="#8FD3FF 0%, #F3A6FF 100%"/>
  <group id="content" label="Shows">
    <toggle id="date" label="Date" default="true"/>
    <date id="day" label="Day" default="2027-01-01"/>
  </group>
  <animation delay="0.2"/>
  <properties>
    <group id="date" label="Date" toggle={Settings.content.date}>
      <color id="color" label="Colour" default={Settings.color}/>
      <number id="size" label="Size" default="0.4" min="0.05" max="2" step="0.01"/>
    </group>
    <shadow blur="0.06" opacity="0.25" y="0.02" color={Settings.date.color}/>
    <shadow id="glow" label="Glow" opacity="0.5" blur="0.2"/>
    <backdrop opacity="0.3" shape="plate" padding-x="0.8"/>
  </properties>
</settings>
<div size="10" extend="animation shadow glow backdrop">
  <p style:color={Settings.color}>a</p>
  {#if Settings.content.date}<p style:color={Settings.date.color} style:font-size={Settings.date.size .. 'em'}>{Settings.content.day}</p>{/if}
</div>)");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(c->groups.size() == 6);
    const alc::Setting *idle = c->FindSetting(L"idle"), *dateColour = c->FindSetting(L"date.color");
    CHECK(idle && idle->parent == L"hide" && idle->whileOff && idle->group.empty());
    CHECK(dateColour && dateColour->name == L"color" && dateColour->group == L"date" && dateColour->follows == L"color");
    CHECK(c->FindGroup(L"date") && c->FindGroup(L"date")->properties && c->FindGroup(L"date")->toggle == L"content.date");
    CHECK(c->FindGroup(L"content") && !c->FindGroup(L"content")->properties);
    CHECK(c->FindSetting(L"backdrop.padding_x") && c->FindSetting(L"backdrop.padding_x")->fallback == L"0.8");
    CHECK(c->FindSetting(L"shadow.color") && c->FindSetting(L"shadow.color")->follows == L"date.color");
    CHECK(c->FindSetting(L"animation.effect") && c->FindSetting(L"animation.effect")->kind == alc::SettingKind::Choice);

    // Defaults follow: the date's colour is the component's until set, and the shadow's the date's.
    std::map<std::wstring, std::wstring> values;
    CHECK(alc::EffectiveText(*c, values, *dateColour) == L"#FFEEDD");
    values[L"color"] = L"#112233";
    CHECK(alc::EffectiveText(*c, values, *c->FindSetting(L"shadow.color")) == L"#112233");
    values[L"date.color"] = L"#445566";
    CHECK(alc::EffectiveText(*c, values, *c->FindSetting(L"shadow.color")) == L"#445566");
    const expr::Value settings = alc::SettingsTable(*c, values);
    CHECK(settings.table() && settings.table()->Field(L"date").table() &&
          settings.table()->Field(L"date").table()->Field(L"color").string() == L"#445566");
    CHECK(settings.table()->Field(L"content").table()->Field(L"day").string() == L"2027-01-01");

    // The panel is drawn with what it extends: the person's animation, two shadows in the order
    // named, the backdrop.
    values[L"animation.effect"] = L"rise";
    values[L"glow.opacity"] = L"0.7";
    const skin::Resolved r = alc::Instance(c, values).Render(At());
    CHECK(r.panels.size() == 1);
    if (r.panels.size() != 1) return;
    const skin::Panel &p = r.panels[0];
    CHECK(p.enter == skin::Enter::Rise && Near(p.enterDelay, 0.2f, 0.001f));
    CHECK(p.shadows.size() == 2 && Near(p.shadows[0].opacity, 0.25f, 0.001f) && Near(p.shadows[1].opacity, 0.7f, 0.001f));
    CHECK(boxes::Words(r) == L"a|2027-01-01");
    CHECK(Near(p.backdrop, 0.3f, 0.001f) && p.backdropShape == skin::Shape::Plate && Near(p.backdropPaddingX, 0.8f, 0.001f));
    // Turned off, the date's row goes.
    values[L"content.date"] = L"off";
    CHECK(boxes::Words(alc::Instance(c, values).Render(At())) == L"a");

    // What is not taken.
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\"><group id=\"h\" label=\"H\"><toggle id=\"t\" label=\"T\"/></group></group></settings>",
                L"not in another group"));
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\"/></settings>", L"holds no settings"));
    CHECK(Fails(L"<settings><color id=\"g\" label=\"C\"/><group id=\"g\" label=\"G\"><toggle id=\"t\" label=\"T\"/></group></settings>",
                L"there is a setting called g already"));
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\"><shadow/></group></settings>", L"not in a group or a toggle"));
    CHECK(Fails(L"<settings><properties/><properties/></settings>", L"<properties> is written once"));
    CHECK(Fails(L"<settings><number id=\"n\" label=\"N\" while=\"off\"/></settings>", L"while is for a setting written in a <toggle>"));
    CHECK(Fails(L"<settings><toggle id=\"t\" label=\"T\"><toggle id=\"u\" label=\"U\"><number id=\"n\" label=\"N\"/></toggle></toggle></settings>",
                L"a toggle in a toggle holds nothing"));
    // Settings in an option hold none of their own, and the options of a choice in a switch or in
    // an option hold none.
    CHECK(Fails(L"<settings><choice id=\"c\" label=\"C\"><option value=\"a\" label=\"A\"><toggle id=\"u\" label=\"U\">"
                L"<number id=\"n\" label=\"N\"/></toggle></option></choice></settings>",
                L"a toggle in an <option> holds nothing"));
    CHECK(Fails(L"<settings><toggle id=\"t\" label=\"T\"><choice id=\"c\" label=\"C\"><option value=\"a\" label=\"A\">"
                L"<number id=\"n\" label=\"N\"/></option></choice></toggle></settings>",
                L"the options of a choice in a toggle hold nothing"));
    CHECK(Fails(L"<settings><choice id=\"c\" label=\"C\"><option value=\"a\" label=\"A\"><choice id=\"d\" label=\"D\">"
                L"<option value=\"x\" label=\"X\"><number id=\"n\" label=\"N\"/></option></choice></option></choice></settings>",
                L"the options of a choice in an <option> hold nothing"));
    CHECK(Fails(L"<settings><choice id=\"c\" label=\"C\"><option value=\"a\" label=\"A\"><number id=\"n\" label=\"N\" while=\"off\"/>"
                L"</option></choice></settings>",
                L"one written in an <option> shows while that option is chosen"));
    CHECK(Fails(L"<settings><choice id=\"c\" label=\"C\"><option value=\"a\" label=\"A\"><group id=\"g\" label=\"G\"/></option></choice></settings>",
                L"an <option> holds settings, not <group>"));
    CHECK(Fails(L"<settings><choice id=\"c\" label=\"C\"><option value=\"a\" label=\"A\"><shadow/></option></choice></settings>",
                L"an <option> holds settings, not <shadow>"));
    CHECK(Fails(L"<settings><choice id=\"c\" label=\"C\"><option value=\"a\" label=\"A\"><number id=\"c\" label=\"N\"/></option></choice></settings>",
                L"the setting c is declared twice"));
    CHECK(Fails(L"<settings><choice id=\"c\" label=\"C\"><option value=\"a\" label=\"A\"><number id=\"n\" label=\"N\"/></option>"
                L"<option value=\"b\" label=\"B\"><number id=\"n\" label=\"N\"/></option></choice></settings>",
                L"the setting n is declared twice"));
    CHECK(Fails(L"<settings><number id=\"n\" label=\"N\"><number id=\"m\" label=\"M\"/></number></settings>",
                L"only a toggle or an <option> holds settings"));
    CHECK(Fails(L"<settings><color id=\"a\" label=\"A\" default={Settings.b}/></settings>", L"which is not a setting"));
    CHECK(Fails(L"<settings><color id=\"a\" label=\"A\" default={Settings.n}/><number id=\"n\" label=\"N\"/></settings>", L"a setting of another kind"));
    CHECK(Fails(L"<settings><color id=\"a\" label=\"A\" default={Settings.b}/><color id=\"b\" label=\"B\" default={Settings.a}/></settings>",
                L"go round in a loop"));
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\" toggle={Settings.n}><number id=\"x\" label=\"X\"/></group><number id=\"n\" label=\"N\"/></settings>",
                L"which is not a <toggle>"));
    CHECK(Fails(L"<settings><date id=\"d\" label=\"D\"/></settings>", L"a date needs a default"));
    CHECK(Fails(L"<settings><colors id=\"d\" label=\"D\" default=\"red\"/></settings>", L"not a value it can take"));
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\"><toggle id=\"t\" label=\"T\"/></group></settings><div extend=\"g\">a</div>",
                L"is a <group> of the component's own"));
    CHECK(Fails(L"<settings><animation/><animation id=\"b\"/></settings><div extend=\"animation b\">a</div>", L"names one <animation/>"));
    CHECK(Fails(L"<settings><shadow/></settings><div extend=\"shadow shadow\">a</div>", L"names shadow twice"));
    CHECK(Fails(L"<settings><shadow/></settings><div><p extend=\"shadow\">a</p></div>", L"is a panel's"));
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\"><toggle id=\"t\" label=\"T\"/></group></settings><div>{Settings.g.u}</div>",
                L"the group g has no setting u"));
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\"><toggle id=\"t\" label=\"T\"/></group></settings><div>{Settings.t}</div>",
                L"there is no setting t"));
    std::wstring many = L"<settings>";
    for (int i = 0; i < 321; ++i) many += L"<toggle id=\"t" + std::to_wstring(i) + L"\" label=\"T\"/>";
    CHECK(Fails(many + L"</settings>", L"at most 320 settings"));
}

// The options of a choice hold the settings shown while each is chosen: read as the others where
// they are written, kept under their keys, in the order written after the choice, and told to the
// settings app with the option they show under.
TEST(alcmotion_settings_under_an_option) {
    const auto c = Compile(LR"(<settings>
  <choice id="look" label="Look" default="solid">
    <option value="solid" label="Solid"/>
    <option value="outline" label="Outline">
      <number id="stroke" label="Width" default="0.02" min="0.005" max="0.1" step="0.005"/>
    </option>
    <option value="gradient" label="Gradient">
      <colors id="gradient" label="Gradient" default="#FF0000 0%, #0000FF 100%"/>
      <choice id="direction" label="Direction" default="right">
        <option value="right" label="Right"/>
        <option value="down" label="Down"/>
      </choice>
    </option>
  </choice>
  <toggle id="plate" label="Plate" default="false">
    <number id="strength" label="Strength" default="0.3" min="0" max="1" step="0.01"/>
  </toggle>
  <group id="title" label="Title">
    <choice id="case" label="Case" default="none">
      <option value="none" label="As written"/>
      <option value="upper" label="Upper">
        <number id="tracking" label="Tracking" default="0.05" min="0" max="0.5" step="0.005"/>
      </option>
    </choice>
  </group>
</settings>
<div><p>{Settings.look} {Settings.stroke} {Settings.direction} {Settings.title.tracking}</p></div>)");
    CHECK(c != nullptr);
    if (!c) return;
    std::vector<std::wstring> order;
    for (const alc::Setting &s : c->settings) order.push_back(s.id);
    CHECK((order == std::vector<std::wstring>{L"look", L"stroke", L"gradient", L"direction", L"plate", L"strength", L"title.case", L"title.tracking"}));
    const alc::Setting *stroke = c->FindSetting(L"stroke"), *gradient = c->FindSetting(L"gradient");
    const alc::Setting *direction = c->FindSetting(L"direction"), *tracking = c->FindSetting(L"title.tracking");
    CHECK(stroke && stroke->parent == L"look" && stroke->whileOption == L"outline" && !stroke->whileOff && stroke->group.empty());
    CHECK(gradient && gradient->parent == L"look" && gradient->whileOption == L"gradient");
    CHECK(direction && direction->parent == L"look" && direction->whileOption == L"gradient" && direction->options.size() == 2);
    CHECK(tracking && tracking->parent == L"title.case" && tracking->whileOption == L"upper" && tracking->group == L"title");
    // A switch's settings have no option; the choice itself is under nothing and keeps its options.
    const alc::Setting *strength = c->FindSetting(L"strength"), *look = c->FindSetting(L"look");
    CHECK(strength && strength->parent == L"plate" && strength->whileOption.empty());
    CHECK(look && look->parent.empty() && look->whileOption.empty() && look->options.size() == 3 && look->options[1].value == L"outline");
    // The markup reads them all, whichever option is chosen.
    CHECK(boxes::Words(alc::Instance(c, {}).Render(At())) == L"solid 0.02 right 0.05");
    CHECK(boxes::Words(alc::Instance(c, {{L"look", L"outline"}, {L"stroke", L"0.05"}})
                           .Render(At())) == L"outline 0.05 right 0.05");
    // The settings app is told where each shows.
    const skin::Skin s = skin::FromFormat2(c, L"");
    const skin::Setting *shown = s.Find(L"stroke"), *cased = s.Find(L"title.tracking");
    CHECK(shown && shown->parent == L"look" && shown->whileOption == L"outline" && !shown->whileOff);
    CHECK(cased && cased->parent == L"title.case" && cased->whileOption == L"upper" && cased->group == L"title");
    CHECK(s.Find(L"strength") && s.Find(L"strength")->whileOption.empty());
    // Their words are the component's texts to translate.
    const std::vector<std::wstring> texts = alc::Texts(*c);
    for (const wchar_t *word : {L"Width", L"Gradient", L"Direction", L"Down", L"Tracking"})
        CHECK(std::find(texts.begin(), texts.end(), word) != texts.end());
}

// How the page shows a number: in a unit, and None at 0.
TEST(alcmotion_numbers_say_their_unit) {
    const auto c = Compile(L"<settings><number id=\"gap\" label=\"Gap\" default=\"0.35\" min=\"0\" max=\"1\" step=\"0.01\" unit=\"percent\"/>"
                           L"<number id=\"flow\" label=\"Flow\" default=\"0\" min=\"0\" max=\"30\" step=\"0.5\" unit=\"seconds\" zero=\"none\"/></settings>"
                           L"<div>{Settings.gap}</div>");
    CHECK(c && c->settings.size() == 2 && c->settings[0].unit == L"percent" && !c->settings[0].zeroNone);
    CHECK(c && c->settings[1].unit == L"seconds" && c->settings[1].zeroNone);
    CHECK(Fails(L"<settings><number id=\"n\" label=\"N\" unit=\"px\"/></settings>", L"unit is percent, em, seconds, hz, degrees, times or weight"));
    CHECK(Fails(L"<settings><color id=\"n\" label=\"N\" unit=\"em\"/></settings>", L"only a number takes a unit"));
    CHECK(Fails(L"<settings><number id=\"n\" label=\"N\" zero=\"off\"/></settings>", L"zero=\"none\""));
}

TEST(alcmotion_reflections_mirror_fade_and_fold) {
    // A ready-made group in <settings>, its defaults written out; never at the top of the file.
    CHECK(Fails(L"<reflection edge=\"bottom\"/><div>a</div>", L"a reflection is a ready-made group"));
    CHECK(Fails(L"<settings><reflection edge=\"under\"/></settings><div>a</div>", L"\"under\" is not a value for edge on <reflection>"));
    CHECK(Fails(L"<settings><reflection angle=\"80\"/></settings><div>a</div>", L"\"80\" is not a value for angle"));
    CHECK(Fails(L"<settings><reflection color=\"#FFFFFF\"/></settings><div>a</div>", L"<reflection> has no attribute color"));
    CHECK(Fails(L"<settings><reflection/><reflection/></settings><div>a</div>", L"there is a group called reflection already"));
    CHECK(Fails(L"<div extend=\"reflection\">a</div>", L"<settings> has no ready-made group reflection"));

    // A panel that names it in extend has it, as written with the user's values over it; one that
    // does not, has none.
    const auto c = Compile(L"<settings><properties><reflection edge=\"bottom\" opacity=\"0.5\" angle=\"-30\"/></properties></settings>"
                           L"<div extend=\"reflection\">a</div><div>b</div>");
    CHECK(c && c->groups.size() == 1 && c->settings.size() == 9);
    if (!c) return;
    CHECK(c->groups[0].preset == alc::Preset::Reflection && c->groups[0].properties && c->settings[0].id == L"reflection.edge");
    const skin::Resolved r = alc::Instance(c, {{L"reflection.edge", L"left"}, {L"reflection.blur", L"0.1"}, {L"reflection.gap", L"9"}})
                                 .Render(At());
    CHECK(r.panels.size() == 2);
    if (r.panels.size() != 2) return;
    const skin::Reflection &p = r.panels[0].reflection;
    CHECK(p.edge == skin::Edge::Left && p.opacity == 0.5f && p.angle == -30.0f && p.blur == 0.1f &&
          p.gap == 0.05f);  // a gap of 9 is out of range
    CHECK(r.panels[1].reflection == skin::Reflection{});

    // The settings app offers its nine settings, kept under reflection.<id>; the parts are the panels.
    const skin::Skin s = skin::FromFormat2(c, L"");
    CHECK(s.settings.size() == 9 && s.settings[0].group == L"reflection" && skin::Parts(s).size() == 2);
    CHECK(s.settings[0].kind == skin::SettingKind::Choice && s.settings[0].options.size() == 5 && s.settings[0].fallback == L"bottom");
    CHECK(skin::Accepts(s, L"reflection.angle", L"-75") && !skin::Accepts(s, L"reflection.angle", L"76"));
    CHECK(skin::Accepts(s, L"reflection.edge", L"right") && !skin::Accepts(s, L"reflection.edge", L"middle"));
    CHECK(!skin::Accepts(s, L"reflection.color", L"#FFFFFF"));
    CHECK(theme::IsSetKey(L"reflection.opacity") && !theme::IsSetKey(L"reflection.edge.x") && !theme::IsSetKey(L"Reflection.edge"));

    // Drawn: a red block 2 em by 1 em, mirrored right under its bottom edge, fading downwards.
    const std::wstring block = L"<settings><reflection/></settings>"
                               L"<div anchor=\"center\" margin=\"0\" size=\"20\" extend=\"reflection\"><div style=\"width: 2em; height: 1em; background: #FF0000\"></div></div>";
    const std::map<std::wstring, std::wstring> strong = {
        {L"reflection.edge", L"bottom"}, {L"reflection.opacity", L"1"}, {L"reflection.length", L"1"}, {L"reflection.gap", L"0"}};
    Canvas flat;
    CHECK(flat.Show(block, 50, nullptr, strong));
    const std::vector<uint8_t> px = flat.Draw();
    const D2D1_RECT_F box = flat.BoundOf(L"p1");
    CHECK(px.size() == (size_t)Canvas::kWidth * Canvas::kHeight * 4 && box.bottom > box.top);
    if (px.size() != (size_t)Canvas::kWidth * Canvas::kHeight * 4 || box.bottom <= box.top) return;
    auto red = [&](int x, int y) {
        return x >= 0 && y >= 0 && x < (int)Canvas::kWidth && y < (int)Canvas::kHeight ? (int)px[((size_t)y * Canvas::kWidth + x) * 4 + 2] : -1;
    };
    // How wide the red is in a row: its first and last columns redder than `over`.
    auto span = [&](const std::vector<uint8_t> &p, int y, int over) {
        int first = -1, last = -1;
        for (int x = 0; x < (int)Canvas::kWidth; ++x)
            if (p[((size_t)y * Canvas::kWidth + x) * 4 + 2] > over) {
                if (first < 0) first = x;
                last = x;
            }
        return first < 0 ? 0 : last - first + 1;
    };
    const int mid = (int)std::lround((box.left + box.right) / 2), bottom = (int)std::lround(box.bottom);
    const int height = (int)std::lround(box.bottom - box.top);
    CHECK(red(mid, bottom - 2) > 240);  // the block
    const int close = red(mid, bottom + 1), half = red(mid, bottom + height / 2), beyond = red(mid, bottom + height + 2);
    CHECK(close > 230 && half > 60 && half < 140 && beyond == 0);
    // Fading all the way.
    int falls = 0;
    for (int y = bottom + 1; y < bottom + height; ++y) falls += red(mid, y + 1) > red(mid, y);
    CHECK(falls == 0);
    CHECK(span(px, bottom + 2, 20) == (int)std::lround(box.right - box.left));
    CHECK(red(mid, (int)std::lround(box.top) - 3) == 0);  // nothing above
    D2D1_RECT_F reach{};
    CHECK(flat.view.Reach(0, &reach) && reach.bottom >= box.bottom + height);

    // Folded towards the viewer its far end is wider than its near end; folded away, narrower and
    // shorter. A wide block shows the perspective best.
    const std::wstring wide = L"<settings><reflection/></settings>"
                              L"<div anchor=\"center\" margin=\"0\" size=\"20\" extend=\"reflection\"><div style=\"width: 6em; height: 1em; background: #FF0000\"></div></div>";
    auto folded = [&](const wchar_t *angle, int *nearWidth, int *farWidth, int *rows, const wchar_t *perspective = L"1") {
        Canvas canvas;
        std::map<std::wstring, std::wstring> values = strong;
        values[L"reflection.angle"] = angle, values[L"reflection.perspective"] = perspective;
        if (!canvas.Show(wide, 50, nullptr, values)) return false;
        const std::vector<uint8_t> p = canvas.Draw();
        if (p.empty() || std::lround(canvas.BoundOf(L"p1").bottom) != bottom) return false;
        *rows = 0;
        for (int y = bottom; y < (int)Canvas::kHeight && span(p, y, 8) > 0; ++y) ++*rows;
        *nearWidth = span(p, bottom + 1, 8);
        *farWidth = span(p, bottom + std::max(1, *rows * 2 / 3), 8);
        return true;
    };
    int n0 = 0, f0 = 0, rows0 = 0, n1 = 0, f1 = 0, rows1 = 0;
    CHECK(folded(L"45", &n0, &f0, &rows0) && folded(L"-45", &n1, &f1, &rows1));
    std::printf("  folded +45: near %d far %d rows %d; -45: near %d far %d rows %d\n", n0, f0, rows0, n1, f1, rows1);
    CHECK(f0 > n0 + 4 && f1 < n1 - 4);
    CHECK(rows1 < height && rows1 > height / 3);
    // Without perspective it is as wide all the way, and as short folded either way; with more, its far end
    // is wider still.
    int n2 = 0, f2 = 0, rows2 = 0, n3 = 0, f3 = 0, rows3 = 0, n4 = 0, f4 = 0, rows4 = 0;
    CHECK(folded(L"45", &n2, &f2, &rows2, L"0") && folded(L"-45", &n3, &f3, &rows3, L"0") && folded(L"45", &n4, &f4, &rows4, L"2"));
    std::printf("  no perspective, +45: near %d far %d rows %d; -45: near %d far %d rows %d; twice, +45: near %d far %d\n", n2, f2, rows2, n3, f3,
                rows3, n4, f4);
    CHECK(std::abs(f2 - n2) <= 1 && std::abs(f3 - n3) <= 1 && std::abs(rows2 - rows3) <= 1 && rows2 < height && rows2 > height / 3);
    CHECK(f4 > f0 + 4);

    // Across the other edges too: to the left of the block, as strong as below it.
    Canvas left;
    std::map<std::wstring, std::wstring> sideways = strong;
    sideways[L"reflection.edge"] = L"left";
    CHECK(left.Show(block, 50, nullptr, sideways));
    const std::vector<uint8_t> side = left.Draw();
    const int y = (int)std::lround((box.top + box.bottom) / 2), x = (int)std::lround(box.left);
    CHECK(side.size() == px.size() && side[((size_t)y * Canvas::kWidth + x - 2) * 4 + 2] > 220 &&
          side[((size_t)y * Canvas::kWidth + x - 2 * height - 4) * 4 + 2] == 0);

    // A panel so tall that, folded far, it would reach the eye: it is enlarged no more than it can be shown,
    // and what it can touch stays within that (and a few pixels around the panel, enlarged too).
    Canvas tall;
    std::map<std::wstring, std::wstring> steep = strong;
    steep[L"reflection.edge"] = L"top", steep[L"reflection.angle"] = L"75", steep[L"reflection.perspective"] = L"3";
    CHECK(tall.Show(L"<settings><reflection/></settings><div anchor=\"bottom\" margin=\"0\" size=\"5\" extend=\"reflection\">"
                    L"<div style=\"width: 2em; height: 8em; background: #FF0000\"></div></div>", 50, nullptr, steep));
    const std::vector<uint8_t> drawn = tall.Draw();
    const D2D1_RECT_F stands = tall.BoundOf(L"p1");
    CHECK(drawn.size() == px.size() && tall.view.Reach(0, &reach) && reach.right - reach.left < 6.5f * (stands.right - stands.left) &&
          stands.top - reach.top < 5.5f * (stands.bottom - stands.top));
    if (drawn.size() == px.size()) CHECK(span(drawn, (int)std::lround(stands.top) - 3, 100) >= (int)(stands.right - stands.left) - 1);
}

TEST(alcmotion_a_reflection_turns_with_its_panel_or_stays_upright) {
    CHECK(Fails(L"<settings><reflection turn=\"30\"/></settings><div>a</div>", L"\"30\" is not a value for turn"));
    const auto c = Compile(L"<settings><reflection edge=\"bottom\" turn=\"true\"/></settings><div extend=\"reflection\">a</div>");
    CHECK(c != nullptr);
    if (!c) return;
    auto turns = [&](const std::map<std::wstring, std::wstring> &values) { return alc::Instance(c, values).Render(At()).panels[0].reflection.turn; };
    CHECK(turns({}) && !turns({{L"reflection.turn", L"off"}}) && !skin::Reflection{}.turn);
    CHECK(skin::Accepts(skin::FromFormat2(c, L""), L"reflection.turn", L"on") && theme::IsSetKey(L"reflection.turn"));

    // A block 4 em by 1, red on its left and blue on its right, in a component of 36 pixels to the em.
    const float em = Canvas::kHeight * 0.1f;
    // Its anchor's point is moved far enough in for all of it to be on the display however it is turned.
    auto block = [](const std::wstring &anchor, const wchar_t *extend) {
        const std::wstring in = anchor == L"top-left" ? L" offset-x=\"40\" offset-y=\"35\"" : anchor == L"right" ? L" offset-x=\"-30\"" : L"";
        return std::wstring(L"<settings><reflection/><backdrop id=\"plate\" shape=\"plate\" color=\"#00FF00\" opacity=\"1\" radius=\"0\""
                            L" padding-x=\"0.5\" padding-y=\"0.5\"/></settings><div anchor=\"") +
               anchor + L"\"" + in + L" margin=\"15\" size=\"10\" extend=\"" + extend +
               L"\"><div style=\"display: flex; width: 4em; height: 1em\"><div style=\"width: 2em; height: 1em; background: #FF0000\"></div>"
               L"<div style=\"width: 2em; height: 1em; background: #0000FF\"></div></div></div>";
    };
    struct Shown {
        std::vector<uint8_t> px;
        SkinView::Bound bound;
        D2D1_RECT_F reach{};
    };
    auto show = [&](const std::wstring &markup, float degrees, const wchar_t *turn, const wchar_t *side, Shown *out,
                    const std::map<std::wstring, std::wstring> &more = {}) {
        Canvas canvas;
        std::map<std::wstring, std::wstring> values = {{L"p1.rotate", std::to_wstring(degrees)}, {L"reflection.edge", side}, {L"reflection.turn", turn},
                                                       {L"reflection.opacity", L"1"}, {L"reflection.length", L"1"}, {L"reflection.gap", L"0"}};
        values.insert(more.begin(), more.end());
        if (!canvas.Show(markup, 50, nullptr, values)) return false;
        out->px = canvas.Draw();
        const std::vector<SkinView::Bound> bounds = canvas.view.Bounds(0);
        if (bounds.empty() || out->px.size() != (size_t)Canvas::kWidth * Canvas::kHeight * 4 || !canvas.view.Reach(0, &out->reach)) return false;
        out->bound = bounds[0];
        return true;
    };
    // The colour, red, green and blue, `x` and `y` em from the middle of the block, along it and across it as
    // it is turned when `along`, along the display otherwise.
    struct Colour {
        int r, g, b;
    };
    auto at = [&](const Shown &s, float x, float y, bool along) {
        const float a = along ? s.bound.rotate * 3.14159265f / 180.0f : 0.0f;
        const int px = (int)std::floor((s.bound.frame.left + s.bound.frame.right) / 2.0f + (x * std::cos(a) - y * std::sin(a)) * em);
        const int py = (int)std::floor((s.bound.frame.top + s.bound.frame.bottom) / 2.0f + (x * std::sin(a) + y * std::cos(a)) * em);
        if (px < 0 || py < 0 || px >= (int)Canvas::kWidth || py >= (int)Canvas::kHeight) return Colour{-1, -1, -1};
        const uint8_t *p = &s.px[((size_t)py * Canvas::kWidth + px) * 4];
        return Colour{p[2], p[1], p[0]};
    };
    auto none = [](const Colour &c) { return c.r == 0 && c.g == 0 && c.b == 0; };

    // With its panel, whatever the turn and whichever point the panel turns about: each end's reflection is
    // beyond that end's own edge, as strong as the other's.
    for (const wchar_t *anchor : {L"center", L"top-left", L"right"})
        for (const float degrees : {0.0f, 30.0f, -12.5f, 90.0f, -90.0f, 137.0f, 180.0f}) {
            Shown s;
            const bool shown = show(block(anchor, L"reflection"), degrees, L"true", L"bottom", &s);
            CHECK(shown);
            if (!shown) continue;
            const Colour red = at(s, -1.5f, 0.75f, true), blue = at(s, 1.5f, 0.75f, true);
            const bool right = red.r > 140 && red.r < 180 && red.b == 0 && blue.b > 140 && blue.b < 180 && blue.r == 0 &&
                               std::abs(red.r - blue.b) <= 8 && none(at(s, -1.5f, -0.7f, true)) && none(at(s, 1.5f, -0.7f, true)) &&
                               none(at(s, 0.0f, 1.7f, true)) && none(at(s, -2.2f, 0.75f, true)) && none(at(s, 2.2f, 0.75f, true));
            if (!right) std::printf("  %ls turned %.1f: red %d, blue %d\n", anchor, degrees, red.r, blue.b);
            CHECK(right);
            const Spot lit = Where(s.px, [](int b, int g, int r) { return b > 2 || g > 2 || r > 2; });
            CHECK(lit.left >= s.reach.left - 1 && lit.right <= s.reach.right + 1 && lit.top >= s.reach.top - 1 && lit.bottom <= s.reach.bottom + 1);
        }

    // Beyond another of its own edges: the red end's, at the block's left.
    Shown left;
    CHECK(show(block(L"center", L"reflection"), 30.0f, L"true", L"left", &left));
    if (!left.px.empty()) CHECK(at(left, -2.5f, 0.0f, true).r > 180 && none(at(left, 0.0f, 0.75f, true)) && none(at(left, 2.5f, 0.0f, true)));

    // Upright: mirrored straight down beyond the lowest point of the block, the nearer end stronger, and so
    // leaning the other way; nothing beyond the block's own edge.
    Shown upright;
    CHECK(show(block(L"center", L"reflection"), 30.0f, L"false", L"bottom", &upright));
    if (!upright.px.empty()) {
        const float lowest = 2.0f * 0.5f + 0.5f * 0.8660254f, down = 1.5f * 0.5f, across = 1.5f * 0.8660254f;
        const Colour red = at(upright, -across, 2 * lowest + down, false), blue = at(upright, across, 2 * lowest - down, false);
        CHECK(red.r > 10 && red.r < 60 && red.b == 0 && blue.b > 140 && blue.b < 190 && blue.r == 0);
        CHECK(none(at(upright, -1.5f, 0.75f, true)));
    }

    // Slanted, it goes to the panel's right the further out the more -- as far as it is out, at 45 degrees -- and
    // to its left for a negative slant, whichever way the panel is turned; joined to the panel's edge still. Where
    // red becomes blue, the middle of the block, tells how far it has gone.
    for (const float degrees : {0.0f, 30.0f, 90.0f, -90.0f, 180.0f})
        for (const bool rightwards : {true, false}) {
            Shown s;
            const bool shown = show(block(L"center", L"reflection"), degrees, L"true", L"bottom", &s, {{L"reflection.skew", rightwards ? L"45" : L"-45"}});
            CHECK(shown);
            if (!shown) continue;
            const float way = rightwards ? 1.0f : -1.0f;
            auto turnsBlueAt = [&](float out) {
                const Colour before = at(s, way * out - 0.12f, 0.5f + out, true), after = at(s, way * out + 0.12f, 0.5f + out, true);
                return before.r > 30 && before.b == 0 && after.b > 30 && after.r == 0;
            };
            CHECK(turnsBlueAt(0.06f) && turnsBlueAt(0.3f) && turnsBlueAt(0.6f));
            const Spot lit = Where(s.px, [](int b, int g, int r) { return b > 2 || g > 2 || r > 2; });
            CHECK(lit.left >= s.reach.left - 1 && lit.right <= s.reach.right + 1 && lit.top >= s.reach.top - 1 && lit.bottom <= s.reach.bottom + 1);
        }
    // Softened, it is slanted as much; and beyond a side edge it goes down.
    Shown soft, aside;
    CHECK(show(block(L"center", L"reflection"), 0.0f, L"false", L"bottom", &soft, {{L"reflection.skew", L"45"}, {L"reflection.blur", L"0.03"}}));
    if (!soft.px.empty()) CHECK(at(soft, 0.3f, 0.8f, false).r > 30 && at(soft, 0.9f, 1.1f, false).b > 30 && at(soft, 0.3f, 1.1f, false).b < 10);
    CHECK(show(block(L"center", L"reflection"), 0.0f, L"false", L"left", &aside, {{L"reflection.skew", L"45"}}));
    if (!aside.px.empty()) CHECK(at(aside, -3.0f, 1.3f, false).r > 100 && none(at(aside, -3.0f, -0.2f, false)));

    // A panel that is not turned has the same reflection either way.
    Shown on, off;
    CHECK(show(block(L"center", L"reflection"), 0.0f, L"true", L"bottom", &on) && show(block(L"center", L"reflection"), 0.0f, L"false", L"bottom", &off) &&
          on.px == off.px);

    // Beyond the plate it is on, and none of it over that plate.
    for (const float degrees : {30.0f, 90.0f}) {
        Shown plated;
        const bool shown = show(block(L"center", L"plate reflection"), degrees, L"true", L"bottom", &plated);
        CHECK(shown);
        if (!shown) continue;
        const Colour plate = at(plated, -1.5f, 0.75f, true), beyond = at(plated, -1.5f, 1.2f, true), red = at(plated, -1.5f, 1.9f, true);
        CHECK(plate.g == 255 && plate.r == 0 && beyond.g > 180 && beyond.g < 250 && beyond.r == 0 && red.r > 50 && red.g == 0);
    }
}

TEST(alcmotion_text_effects_reach_every_text_of_a_panel) {
    // <texteffects/>: an outline and a glow for the words of a panel that names it, unless an
    // element sets its own; nothing for a panel that does not.
    const auto c = Compile(LR"(<settings>
  <color id="color" label="Colour" default="#FFFFFF"/>
  <properties>
    <texteffects outline="0.04" glow-color={Settings.color}/>
  </properties>
</settings>
<div extend="texteffects">
  <p><span>a</span><span style="-webkit-text-stroke-width: 0.1em">b</span></p>
  <p><button on:click={Screen.wake()}>c</button></p>
</div>
<div anchor="bottom"><p>d</p></div>)");
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Group *g = c->FindGroup(L"texteffects");
    CHECK(g && g->preset == alc::Preset::TextEffects && g->properties);
    const alc::Setting *outline = c->FindSetting(L"texteffects.outline"), *colour = c->FindSetting(L"texteffects.outline_color");
    CHECK(outline && outline->fallback == L"0.04" && outline->unit == L"em" && outline->zeroNone);
    CHECK(colour && colour->kind == alc::SettingKind::Color && colour->fallback == L"#000000");
    CHECK(c->FindSetting(L"texteffects.glow_opacity") && c->FindSetting(L"texteffects.glow_opacity")->unit == L"percent");
    CHECK(c->FindSetting(L"texteffects.glow_color") && c->FindSetting(L"texteffects.glow_color")->follows == L"color");

    const skin::Resolved r =
        alc::Instance(c, {{L"texteffects.glow", L"0.3"}, {L"texteffects.glow_opacity", L"0.5"}, {L"color", L"#FF0000"}}).Render(At());
    CHECK(r.panels.size() == 2);
    const std::vector<const skin::Box *> spans = boxes::All(r, L"span");
    const skin::Box *button = boxes::First(r, L"button"), *other = boxes::First(r, L"p", 1);
    CHECK(spans.size() == 2 && button && other);
    if (spans.size() != 2 || !button || !other) return;
    // The panel's outline and glow reach every element's words, an element's own winning. The
    // outline is a stroke twice as wide, its inner half under the letters (paint-order: stroke).
    CHECK(Near(spans[0]->style.textStrokeWidth.rem, 0.08f, 0.001f) && spans[0]->style.textShadow.size() == 1);
    CHECK(Near(spans[1]->style.textStrokeWidth.rem, 0.1f, 0.001f) && spans[1]->style.textShadow.size() == 1);
    CHECK(Near(button->style.textStrokeWidth.rem, 0.08f, 0.001f));
    CHECK(other->style.textStrokeWidth.IsZero() && other->style.textShadow.empty());
    CHECK(Fails(L"<settings><texteffects outline=\"0.9\"/></settings><div extend=\"texteffects\">a</div>", L"outline"));
}
