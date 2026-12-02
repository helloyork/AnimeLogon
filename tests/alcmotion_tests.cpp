// Format 2's motion and finer drawing: elements turned and placed freely, path shapes, image fits,
// words wrapped, outlined and glowing, glass and blending; and what moves on its own -- attributes
// easing toward new values, transitions, <animate>, scrolling words -- drawn on a clock the test
// sets.
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

#include "animelogon/alcrender.h"
#include "animelogon/componentimages.h"
#include "animelogon/image.h"
#include "animelogon/skinpreview.h"
#include "animelogon/skinview.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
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
        view.SetClock([this] { return clock; });
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = kWidth, desc.Height = kHeight, desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<IDXGISurface> surface;
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture_)) || FAILED(texture_.As(&surface)) ||
            FAILED(view.context()->CreateBitmapFromDxgiSurface(surface.Get(), &props, &target_)))
            return false;
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, &staging_));
    }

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

    // The picture at the clock's time, B G R A, black where nothing is drawn.
    std::vector<uint8_t> Draw() {
        std::vector<uint8_t> out;
        ID2D1DeviceContext *dc = view.context();
        dc->SetTarget(target_.Get());
        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(0, 0, 0, 1));
        dc->EndDraw();
        dc->SetTarget(nullptr);
        if (!view.Draw(target_.Get(), kWidth, kHeight, 0)) return out;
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

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11Texture2D> texture_, staging_;
    ComPtr<ID2D1Bitmap1> target_;
};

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
    CHECK(Compile(L"<panel><text rotate=\"10\" scale=\"1.5\" dx=\"0.2\" dy=\"-0.1\" origin=\"bottom-left\">a</text></panel>") != nullptr);
    CHECK(Compile(L"<panel layout=\"free\" width=\"4\" height=\"4\"><shape x=\"2\" y=\"2\" kind=\"path\" d=\"M0 0 L1 1 Z\" "
                  L"viewbox=\"0 0 1 1\" dash=\"0.1 0.05\" colors=\"#FF0000 0%, #0000FF 100%\" angle=\"45\"/></panel>") != nullptr);
    CHECK(Compile(L"<panel blend=\"multiply\"><backdrop shape=\"plate\" blur=\"0.3\" opacity=\"0.2\"/><text lines=\"3\" max=\"8\" "
                  L"overflow=\"scroll\" scroll-speed=\"3\" outline=\"0.05\" outline-color=\"#000000\" glow=\"0.2\">a</text>"
                  L"<image src=\"assets/a.png\" fit=\"cover\" mask=\"ellipse\"/></panel>") != nullptr);
    CHECK(Fails(L"<panel><shape kind=\"path\" d=\"Q1\"/></panel>", L"is not a value for d"));
    CHECK(Fails(L"<panel><shape kind=\"path\" viewbox=\"0 0 0 1\"/></panel>", L"is not a value for viewbox"));
    CHECK(Fails(L"<panel layout=\"grid\"><text>a</text></panel>", L"is not a value for layout"));
    // <animate> names an attribute its element can animate, with values that attribute takes.
    CHECK(Compile(L"<panel><text>a<animate attribute=\"opacity\" values=\"0; 1; 0.5\" duration=\"2\" repeat=\"forever\" "
                  L"direction=\"alternate\" easing=\"linear\"/></text><shape><animate attribute=\"color\" from=\"#FF0000\" "
                  L"to=\"#0000FF\"/></shape><animate attribute=\"offset-x\" from=\"0\" to=\"10\"/></panel>") != nullptr);
    CHECK(Fails(L"<panel><text>a<animate attribute=\"font\" from=\"a\" to=\"b\"/></text></panel>", L"no attribute font that can be animated"));
    CHECK(Fails(L"<panel><text>a<animate attribute=\"opacity\" from=\"0\" to=\"red\"/></text></panel>", L"not two to 64 values"));
    CHECK(Fails(L"<panel><text>a<animate attribute=\"opacity\" to=\"1\"/></text></panel>", L"needs values"));
    CHECK(Fails(L"<panel><text>a<animate from=\"0\" to=\"1\"/></text></panel>", L"names the attribute"));
    CHECK(Fails(L"<panel><text>a<animate attribute=\"opacity\" from=\"0\" to=\"1\">x</animate></text></panel>", L"holds nothing"));
    CHECK(Fails(L"<panel><text>a<animate attribute=\"opacity\" from=\"0\" to=\"1\" repeat=\"0\"/></text></panel>",
                L"is not a value for repeat"));
    // Transitions are fade, rise or zoom, with their seconds in a table.
    CHECK(Compile(L"<panel transition:fade><line in:rise={{ duration = 0.5 }} out:zoom><text>a</text></line></panel>") != nullptr);
    CHECK(Fails(L"<panel transition:slide><text>a</text></panel>", L"fade, rise or zoom"));
    CHECK(Fails(L"<panel in:fade=\"0.3\"><text>a</text></panel>", L"{{ duration"));
    CHECK(Fails(L"<panel><backdrop transition:fade opacity=\"0.2\"/><text>a</text></panel>", L"has no transition"));
}

TEST(alcmotion_evaluation_keeps_elements_apart_and_says_what_moves) {
    data::Snapshot s = Battery(40);
    const skin::Resolved r = Render(
        L"<panel transition:fade={{ duration = 0.8, delay = 0.1 }}>"
        L"{#each {1, 2} as n}<line in:rise><text size={tween(n, 2)} color={spring('#FF0000')}>{n}"
        L"<animate attribute=\"dx\" values=\"0; 1\" duration=\"3\"/></text></line>{/each}"
        L"<line><bar value={tween(Battery.level, 0.5)}/><text>{tween(Battery.percent, 1)}</text></line></panel>",
        &s);
    CHECK(r.panels.size() == 1 && r.panels[0].lines.size() == 3);
    if (r.panels.size() != 1 || r.panels[0].lines.size() != 3) return;
    const skin::Panel &p = r.panels[0];
    CHECK(p.live.key == L"e1" && p.live.in.kind == skin::Enter::Fade && p.live.out.kind == skin::Enter::Fade);
    CHECK(Near(p.live.in.duration, 0.8f, 1e-6f) && Near(p.live.in.delay, 0.1f, 1e-6f));
    // Each time round its own key.
    CHECK(p.lines[0].live.key == L"e2/1" && p.lines[1].live.key == L"e2/2" && p.lines[0].texts[0].live.key == L"e3/1");
    CHECK(p.lines[0].live.in.kind == skin::Enter::Rise && p.lines[0].live.out.kind == skin::Enter::None);
    const skin::Text &t = p.lines[1].texts[0];
    CHECK(t.size == 2.0f && t.color == 0xFFFF0000u && t.value == L"2");
    CHECK(t.live.motions.size() == 2 && t.live.motions[0].attribute == L"size" && !t.live.motions[0].spring &&
          t.live.motions[0].seconds == 2.0f && t.live.motions[1].attribute == L"color" && t.live.motions[1].spring);
    CHECK(t.live.animations.size() == 1 && t.live.animations[0].attribute == L"dx" && t.live.animations[0].values.size() == 2 &&
          t.live.animations[0].duration == 3.0f && t.live.animations[0].repeat == 1);
    const skin::Line &last = p.lines[2];
    CHECK(last.texts[0].bar && Near(last.texts[0].fraction, 0.4f, 1e-6f) && last.texts[0].live.motions.size() == 1 &&
          last.texts[0].live.motions[0].attribute == L"value");
    CHECK(last.texts[1].counts && last.texts[1].number == 40.0 && last.texts[1].decimals == 0 &&
          last.texts[1].live.motions.size() == 1 && last.texts[1].live.motions[0].attribute == L"#");
    // A free panel's element straight in it is a line of its own, which it places.
    const skin::Resolved f = Render(L"<panel layout=\"free\"><shape x=\"1\" y=\"2\" origin=\"top\" out:fade/><text x=\"3\">a</text></panel>");
    CHECK(f.panels.size() == 1 && f.panels[0].free && f.panels[0].lines.size() == 2);
    if (f.panels.size() == 1 && f.panels[0].lines.size() == 2) {
        const skin::Line &l = f.panels[0].lines[0];
        CHECK(l.wraps && l.texts.size() == 1 && l.texts[0].live.x == 1.0f && l.texts[0].live.y == 2.0f && l.texts[0].live.origin == 1);
        CHECK(l.live.out.kind == skin::Enter::Fade && l.texts[0].live.out.kind == skin::Enter::None);
        CHECK(l.live.key == l.texts[0].live.key + L"/line");
    }
}

TEST(alcmotion_attributes_ease_toward_new_values) {
    Canvas c;
    CHECK(c.Show(L"<panel anchor=\"center\" size=\"20\"><line><shape kind=\"rect\" width={tween((Battery.level or 0) * 4, 1)} "
                 L"height=\"1\" color=\"#FF0000\"/></line></panel>",
                 25));
    c.Draw();
    const float px = Canvas::kHeight * 0.2f;
    auto width = [&] { return c.BoundOf(L"p1.l1.s1").right - c.BoundOf(L"p1.l1.s1").left; };
    CHECK(Near(width(), px, 2.0f));  // first drawn where it is, not eased in
    CHECK(!c.view.Animating());
    c.SetBattery(75);
    c.Draw();
    CHECK(Near(width(), px, 2.0f) && c.view.Animating());  // on its way
    c.clock = 0.5;
    c.Draw();
    CHECK(Near(width(), px * (1.0f + 2.0f * 0.875f), 2.0f));  // eased out: 1 - (1 - 0.5)^3
    c.clock = 1.0;
    c.Draw();
    CHECK(Near(width(), px * 3.0f, 2.0f) && !c.view.Animating());

    // A spring overshoots and settles.
    CHECK(c.Show(L"<panel anchor=\"center\" size=\"20\"><line><shape kind=\"rect\" width={spring((Battery.level or 0) * 4, 0.2, 0.3)} "
                 L"height=\"1\"/></line></panel>",
                 25));
    c.clock = 10.0;
    c.Draw();
    c.SetBattery(75);
    float most = 0.0f;
    for (int frame = 1; frame <= 240; ++frame) {
        c.clock = 10.0 + frame / 60.0;
        c.Draw();
        most = std::max(most, c.view.Drawn().panels[0].lines[0].texts[0].length);
    }
    CHECK(most > 3.05f);
    CHECK(Near(c.view.Drawn().panels[0].lines[0].texts[0].length, 3.0f, 0.01f) && !c.view.Animating());

    // A number written as the words counts its way there.
    CHECK(c.Show(L"<panel anchor=\"center\"><text>{tween(Battery.percent, 1)}</text></panel>", 20));
    c.clock = 20.0;
    c.Draw();
    c.SetBattery(60);
    c.clock = 20.5;
    c.Draw();
    CHECK(c.view.Drawn().panels[0].lines[0].texts[0].value == L"55");  // 20 + 40 * 0.875
    c.clock = 21.5;
    c.Draw();
    CHECK(c.view.Drawn().panels[0].lines[0].texts[0].value == L"60");
}

TEST(alcmotion_transitions_bring_elements_in_and_take_them_out) {
    Canvas c;
    const std::wstring markup = L"{#if Battery.percent > 50}<panel anchor=\"center\" size=\"20\" transition:fade={{ duration = 1 }}>"
                                L"<line><shape kind=\"rect\" width=\"2\" height=\"2\" color=\"#FF0000\"/></line></panel>{/if}";
    CHECK(c.Show(markup, 75));
    CHECK(Canvas::Reddest(c.Draw()) == 255);  // there from the first, without its way in
    c.SetBattery(25);                        // hidden: goes out over a second
    CHECK(Canvas::Reddest(c.Draw()) == 255 && c.view.Animating());
    c.clock = 0.5;
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 128.0f, 6.0f));
    c.clock = 1.0;
    CHECK(Canvas::Reddest(c.Draw()) == 0 && c.view.Drawn().panels.empty() && !c.view.Animating());
    c.clock = 2.0;
    c.SetBattery(80);  // shown again: comes in
    CHECK(Canvas::Reddest(c.Draw()) == 0 && c.view.Animating());
    c.clock = 2.5;
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 128.0f, 6.0f));
    c.clock = 3.0;
    CHECK(Canvas::Reddest(c.Draw()) == 255 && !c.view.Animating());

    // A line rising in among others; an element going out keeps its place until it is gone.
    CHECK(c.Show(L"<panel anchor=\"center\" size=\"10\">{#if Battery.percent > 50}<line in:rise out:fade={{ duration = 0.4 }}>"
                 L"<text>up</text></line>{/if}<line><text>stays</text></line></panel>",
                 25));
    c.clock = 5.0;
    c.Draw();
    c.SetBattery(75);
    c.Draw();
    CHECK(c.view.Drawn().panels[0].lines.size() == 2 && c.view.Drawn().panels[0].lines[0].live.fade == 0.0f);
    c.clock = 5.15;
    c.Draw();
    const skin::Line &rising = c.view.Drawn().panels[0].lines[0];
    CHECK(rising.live.fade > 0.0f && rising.live.fade < 1.0f && rising.live.dy > 0.0f);
    c.clock = 6.0;
    c.Draw();
    c.SetBattery(25);
    c.clock = 6.2;
    c.Draw();
    CHECK(c.view.Drawn().panels[0].lines.size() == 2 && c.view.Drawn().panels[0].lines[0].live.leaving == 6.0);
    c.clock = 6.5;
    c.Draw();
    CHECK(c.view.Drawn().panels[0].lines.size() == 1 && c.view.Drawn().panels[0].lines[0].texts[0].value == L"stays");
}

TEST(alcmotion_animate_plays_keyframes) {
    Canvas c;
    CHECK(c.Show(L"<panel anchor=\"center\" size=\"20\"><line><shape kind=\"rect\" width=\"2\" height=\"2\" color=\"#FF0000\">"
                 L"<animate attribute=\"opacity\" values=\"0; 1\" duration=\"2\" repeat=\"forever\" easing=\"linear\"/></shape></line></panel>"));
    auto opacity = [&] { return c.view.Drawn().panels[0].lines[0].texts[0].opacity; };
    c.Draw();
    CHECK(Near(opacity(), 0.0f, 1e-3f) && c.view.Animating());
    c.clock = 1.0;
    CHECK(Near((float)Canvas::Reddest(c.Draw()), 128.0f, 6.0f));
    c.clock = 2.5;
    c.Draw();
    CHECK(Near(opacity(), 0.25f, 1e-3f));  // round again
    // Backwards every other time, twice, then the end holds; and a delay before it starts.
    CHECK(c.Show(L"<panel anchor=\"center\"><text>a<animate attribute=\"dx\" values=\"0; 1; 3\" duration=\"1\" delay=\"0.5\" "
                 L"repeat=\"2\" direction=\"alternate\" easing=\"linear\"/></text></panel>"));
    auto dx = [&] { return c.view.Drawn().panels[0].lines[0].texts[0].live.dx; };
    c.clock = 10.0;  // born at 2.5, when it was shown
    c.Draw();
    CHECK(Near(dx(), 0.0f, 1e-3f) && !c.view.Animating());
    CHECK(c.Show(L"<panel anchor=\"center\"><text>a<animate attribute=\"dx\" values=\"0; 1; 3\" duration=\"1\" delay=\"0.5\" "
                 L"repeat=\"2\" direction=\"alternate\" easing=\"linear\"/></text></panel>"));
    c.Draw();
    CHECK(dx() == 0.0f && c.view.Animating());
    c.clock = 10.25;  // in its delay
    c.Draw();
    CHECK(dx() == 0.0f);
    c.clock = 10.75;  // a quarter in: half way to the middle value
    c.Draw();
    CHECK(Near(dx(), 0.5f, 1e-3f));
    c.clock = 11.25;  // three quarters in
    c.Draw();
    CHECK(Near(dx(), 2.0f, 1e-3f));
    c.clock = 11.75;  // the second time, backwards: a quarter in
    c.Draw();
    CHECK(Near(dx(), 2.0f, 1e-3f));
    c.clock = 13.0;
    c.Draw();
    CHECK(Near(dx(), 0.0f, 1e-3f) && !c.view.Animating());
    // A colour, through its channels.
    c.clock = 20.0;
    CHECK(c.Show(L"<panel anchor=\"center\" size=\"20\"><line><shape kind=\"rect\" width=\"2\" height=\"2\">"
                 L"<animate attribute=\"color\" from=\"#000000\" to=\"#FF0000\" duration=\"2\" easing=\"linear\"/></shape></line></panel>"));
    c.Draw();
    c.clock = 21.0;
    c.Draw();
    CHECK(c.view.Drawn().panels[0].lines[0].texts[0].color == 0xFF800000u);
}

TEST(alcmotion_words_scroll_only_when_wider_than_their_room) {
    Canvas c;
    CHECK(c.Show(L"<panel anchor=\"center\" size=\"10\"><text max=\"3\" overflow=\"scroll\" color=\"#FF0000\">"
                 L"A title much too long for its room</text></panel>"));
    c.Draw();
    CHECK(c.view.Animating());
    const D2D1_RECT_F room = c.BoundOf(L"p1.l1.t1");
    CHECK(Near(room.right - room.left, 3 * 36.0f, 2.0f));
    // Its words move through the room once the pause is over, and stay inside it.
    c.clock = 0.2;
    const std::vector<uint8_t> before = c.Draw();
    c.clock = 2.5;
    const std::vector<uint8_t> later = c.Draw();
    CHECK(before != later);
    bool outside = false;
    for (UINT y = 0; y < Canvas::kHeight; ++y)
        for (UINT x = 0; x < Canvas::kWidth; ++x)
            if (later[((size_t)y * Canvas::kWidth + x) * 4 + 2] > 128 && (x + 1 < room.left || x > room.right + 1)) outside = true;
    CHECK(!outside);
    CHECK(c.Show(L"<panel anchor=\"center\" size=\"10\"><text max=\"30\" overflow=\"scroll\">Short</text></panel>"));
    c.Draw();
    CHECK(!c.view.Animating());
}

TEST(alcmotion_free_panels_place_and_turn_elements) {
    Canvas c;
    // A 4 em square box: one shape at its middle, one turned a quarter about its own bottom.
    CHECK(c.Show(L"<panel anchor=\"top-left\" margin=\"0\" size=\"20\" layout=\"free\" width=\"4\" height=\"4\">"
                 L"<shape kind=\"rect\" x=\"2\" y=\"2\" width=\"1\" height=\"1\" color=\"#FF0000\"/>"
                 L"<shape kind=\"rect\" x=\"2\" y=\"2\" width=\"0.2\" height=\"2\" origin=\"bottom\" rotate=\"90\" color=\"#00FF00\"/>"
                 L"<shape kind=\"rect\" x=\"0\" y=\"0\" width=\"0.5\" height=\"0.5\" origin=\"top-left\" dy=\"0.5\" color=\"#0000FF\"/>"
                 L"</panel>"));
    const std::vector<uint8_t> px = c.Draw();
    const float em = Canvas::kHeight * 0.2f;
    const D2D1_RECT_F whole = c.BoundOf(L"p1"), red = c.BoundOf(L"p1.l1.s1");
    CHECK(Near(whole.right - whole.left, 4 * em, 1.5f) && Near(whole.bottom - whole.top, 4 * em, 1.5f));
    CHECK(Near((red.left + red.right) / 2 - whole.left, 2 * em, 1.5f) && Near(red.right - red.left, em, 1.5f));
    auto at = [&](float x, float y, int channel) {
        const size_t i = ((size_t)std::lround(whole.top + y * em) * Canvas::kWidth + (size_t)std::lround(whole.left + x * em)) * 4;
        return (int)px[i + channel];
    };
    CHECK(at(2.0f, 1.8f, 2) > 200);   // the red square's middle
    CHECK(at(2.9f, 2.0f, 1) > 200);   // the green bar, turned to lie to the right of the middle
    CHECK(at(2.0f, 1.2f, 1) < 50);    // not standing above it
    CHECK(at(0.25f, 0.75f, 0) > 200); // the blue square, moved down half an em
    CHECK(at(0.25f, 0.2f, 0) < 50);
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
    Picture one, three;
    std::vector<SkinView::Bound> b1, b3;
    const std::wstring words = L"These words are far too many for one line of this width";
    CHECK(draw(L"<panel anchor=\"center\" size=\"8\"><line><text max=\"6\">" + words + L"</text></line><line><text>next</text></line></panel>", &one, &b1));
    CHECK(draw(L"<panel anchor=\"center\" size=\"8\"><line><text max=\"6\" lines=\"3\">" + words +
                   L"</text></line><line><text>next</text></line></panel>",
               &three, &b3));
    auto rect = [](const std::vector<SkinView::Bound> &b, const std::wstring &key) {
        for (const SkinView::Bound &x : b)
            if (x.key == key) return x.rect;
        return D2D1::RectF();
    };
    const D2D1_RECT_F single = rect(b1, L"p1.l1.t1"), wrapped = rect(b3, L"p1.l1.t1");
    CHECK(Near(wrapped.bottom - wrapped.top, 3 * (single.bottom - single.top), 4.0f));  // three lines
    CHECK(wrapped.right - wrapped.left <= 6 * 360 * 0.08f + 1.0f);
    // The line after it is set from its last line: two lines further down than after one line.
    const float after1 = rect(b1, L"p1.l2.t1").top - single.top, after3 = rect(b3, L"p1.l2.t1").top - wrapped.top;
    CHECK(Near(after3 - after1, 2 * (single.bottom - single.top), 3.0f));

    Picture outlined, glowing;
    CHECK(draw(L"<panel anchor=\"center\" size=\"20\"><text weight=\"bold\" color=\"#000000\" outline=\"0.05\" outline-color=\"#00FF00\">HH</text></panel>",
               &outlined, nullptr));
    CHECK(draw(L"<panel anchor=\"center\" size=\"20\"><text weight=\"bold\" color=\"#000000\" glow=\"0.3\" glow-color=\"#0000FF\" glow-opacity=\"1\">HH</text></panel>",
               &glowing, nullptr));
    int green = 0, blue = 0;
    for (size_t i = 0; i + 3 < outlined.bgra.size(); i += 4) green += outlined.bgra[i + 1] > 200 && outlined.bgra[i + 2] < 60;
    for (size_t i = 0; i + 3 < glowing.bgra.size(); i += 4) blue += glowing.bgra[i] > 60 && glowing.bgra[i + 2] < 40;
    CHECK(green > 300);
    CHECK(blue > 1000);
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
    CHECK(draw(L"<panel anchor=\"center\" size=\"10\"><backdrop shape=\"plate\" blur=\"0.3\" opacity=\"0\" padding-x=\"2\" padding-y=\"1\"/>"
               L"<text color=\"#FF0000\">.</text></panel>",
               &glass, &bounds));
    // Inside the plate, beside the dot: grey, not stripes.
    const D2D1_RECT_F p = bounds.empty() ? D2D1::RectF() : bounds[0].rect;
    const int y = (int)std::lround(p.bottom + 10), x = (int)std::lround(p.left - 20);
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
    CHECK(draw(L"<panel anchor=\"center\" size=\"20\" blend=\"multiply\"><shape kind=\"rect\" width=\"2\" height=\"2\" color=\"#FF0000\"/></panel>",
               &multiplied, nullptr));
    const uint8_t *white = &multiplied.bgra[(180 * 640 + 321) * 4], *black = &multiplied.bgra[(180 * 640 + 320) * 4];
    CHECK(white[2] > 240 && white[1] < 20 && white[0] < 20);
    CHECK(black[2] < 20 && black[1] < 20);
}

TEST(alcmotion_images_fit_and_mask) {
    // Images come from the component's folder; here a red square drawn into a 4:1 box.
    struct Red : alc::Images {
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
    auto reds = [&](const std::wstring &image) {
        const auto c = Compile(L"<panel anchor=\"center\" size=\"20\">" + image + L"</panel>");
        Picture out;
        int n = 0;
        if (c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}, std::make_shared<Red>()),
                                true, ClockStyle{}, kUs, Friday(), &out))
            for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) n += out.bgra[i + 2] > 128;
        return n;
    };
    const float em = 72.0f;
    const int contain = reds(L"<image src=\"assets/a.png\" size=\"2\" width=\"2\"/>");
    const int cover = reds(L"<image src=\"assets/a.png\" size=\"2\" width=\"2\" fit=\"cover\"/>");
    const int circle = reds(L"<image src=\"assets/a.png\" size=\"2\" width=\"2\" fit=\"cover\" mask=\"ellipse\"/>");
    CHECK(Near((float)contain, 2 * em * 0.5f * em, 300.0f));      // a 4:1 strip across the square
    CHECK(Near((float)cover, 4 * em * em, 400.0f));               // the whole square
    CHECK(Near((float)circle, 3.14159f * em * em, 400.0f));       // the circle inside it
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
    CHECK(c.Show(L"<panel anchor=\"center\" size=\"20\"><image src=\"assets/a.gif\" size=\"2\"/></panel>", 50,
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
    // How a panel may be resized is a word, and only a free panel has a box to change.
    CHECK(Fails(L"<panel resize={\"none\"}><text>a</text></panel>", L"resize is scale, none or free"));
    CHECK(Fails(L"<panel resize=\"stretch\"><text>a</text></panel>", L"is not a value for resize"));
    CHECK(Fails(L"<panel resize=\"free\"><text>a</text></panel>", L"resize=\"free\" is for a panel with layout=\"free\""));
    CHECK(Fails(L"<panel label={\"Clock\"}><text>a</text></panel>", L"a panel's label is written as words"));
    // What a panel holds reads its box; nothing outside a panel does.
    CHECK(Fails(L"{#if Panel.width}<panel><text>a</text></panel>{/if}", L"Panel is not something the markup reads"));

    // The panels in the order written, those in blocks counted.
    const auto c = Compile(L"<panel label=\"Clock\"><text>a</text></panel>"
                           L"{#if false}<panel resize=\"none\"><text>b</text></panel>{/if}"
                           L"<panel layout=\"free\" width=\"3\" height=\"2\" resize=\"free\" anchor=\"bottom-right\" size={4 + 2}>"
                           L"<shape kind=\"rect\" x={Panel.width / 2} y={Panel.height / 2} width=\"1\" height=\"1\" color=\"#FF0000\"/>"
                           L"</panel>");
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
    CHECK(keys(parts[0]) == L"anchor offset-x offset-y margin size ");
    CHECK(keys(parts[1]) == L"anchor offset-x offset-y margin ");
    CHECK(keys(parts[2]) == L"anchor offset-x offset-y margin size width height ");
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

    // Rendered: the user's values win over the markup's, a size the panel does not let change
    // stays, and each panel says which of the markup's it is.
    const auto d = Compile(L"<panel resize=\"none\" size=\"5\"><text>a</text></panel>"
                           L"{#if false}<panel><text>b</text></panel>{/if}"
                           L"<panel anchor=\"top\"><text>c</text></panel>");
    CHECK(d != nullptr);
    if (!d) return;
    const skin::Resolved r = alc::Instance(d, {{L"p1.size", L"30"}, {L"p1.anchor", L"left"}, {L"p3.offset-x", L"12.5"}}).Render(At());
    CHECK(r.panels.size() == 2);
    if (r.panels.size() == 2) {
        CHECK(r.panels[0].part == 1 && r.panels[0].size == 5.0f && r.panels[0].anchor == 3);
        CHECK(r.panels[1].part == 3 && r.panels[1].offsetX == 12.5f);
    }

    // Drawn: moved, made larger and its box widened, what it holds placed by the new box.
    const std::wstring box = L"<panel layout=\"free\" width=\"2\" height=\"2\" resize=\"free\" anchor=\"top-left\" margin=\"0\" size=\"10\">"
                             L"<shape kind=\"rect\" x={Panel.width - 0.5} y=\"1\" width=\"1\" height=\"1\" color=\"#FF0000\"/></panel>";
    Canvas plain;
    CHECK(plain.Show(box));
    plain.Draw();
    const D2D1_RECT_F was = plain.BoundOf(L"p1");
    CHECK(Near(was.left, 0, 1.5f) && Near(was.right - was.left, 72, 1.5f));
    Canvas placed;
    CHECK(placed.Show(box, 50, nullptr, {{L"p1.anchor", L"center"}, {L"p1.size", L"20"}, {L"p1.width", L"4"}}));
    placed.Draw();
    const float em = Canvas::kHeight * 0.2f;
    const D2D1_RECT_F now = placed.BoundOf(L"p1"), red = placed.BoundOf(L"p1.l1.s1");
    CHECK(Near(now.right - now.left, 4 * em, 1.5f) && Near(now.bottom - now.top, 2 * em, 1.5f));
    CHECK(Near(now.left, Canvas::kWidth / 2.0f - 2 * em, 1.5f) && Near(now.top, Canvas::kHeight / 2.0f - em, 1.5f));
    CHECK(Near((red.left + red.right) / 2, now.left + 3.5f * em, 1.5f));

    // A panel's bounds carry its key: the first written is hidden, so the one drawn is p2.
    Canvas second;
    CHECK(second.Show(L"{#if false}<panel><text>a</text></panel>{/if}<panel><text>b</text></panel>"));
    second.Draw();
    const D2D1_RECT_F p1 = second.BoundOf(L"p1"), p2 = second.BoundOf(L"p2");
    CHECK(p1.right <= p1.left && p2.right > p2.left);
}

TEST(alcmotion_buttons_press_and_follow_the_pointer) {
    // What a button does it calls: a built-in method, a function of a script.
    CHECK(Fails(L"<panel><button><text>a</text></button></panel>", L"a <button> calls something: on:press={...}"));
    CHECK(Fails(L"<panel><button action=\"launch\"><text>a</text></button></panel>", L"a button calls what it does: on:press={Media.pause()}"));
    CHECK(Fails(L"<panel><button wheel-up=\"wake\"><text>a</text></button></panel>", L"on:wheel-up={Media.pause()}, not wheel-up=\"...\""));
    CHECK(Fails(L"<panel><button on:press={Component.setPage(2)}><text>a</text></button></panel>", L"Component.setPage takes one value it can carry out"));
    CHECK(Fails(L"<panel><button on:press={System.setVolume(2)}><text>a</text></button></panel>", L"System.setVolume is not declared"));
    CHECK(Fails(L"<panel><button on:press={Screen.wake(1)}><text>a</text></button></panel>", L"Screen.wake takes no arguments"));
    CHECK(Fails(L"<panel><button on:press={Theme.launch()}><text>a</text></button></panel>", L"Theme.launch is not a method AnimeLogon has"));
    CHECK(Fails(L"<panel><button on:press={Screen.wake()} color=\"#FFFFFF\"><text>a</text></button></panel>", L"<button> has no attribute color"));
    // States belong to buttons, and change what can ease.
    CHECK(Fails(L"<panel><text hover:opacity=\"1\">a</text></panel>", L"hover: works on a <button>, what it holds, and a <slider>"));
    CHECK(Fails(L"<panel><button on:press={Screen.wake()} pressed:color=\"#FFFFFF\"><text>a</text></button></panel>",
                L"is not an attribute that can change on <button>"));
    CHECK(Fails(L"<panel><button on:press={Screen.wake()}><text pressed:opacity=\"2\">a</text></button></panel>", L"is not a value for opacity"));
    auto parses = [](const std::wstring &meta) {
        alc::Component c;
        return alc::Parse(ToUtf8(meta + L"<panel><text>a</text></panel>"), &c, nullptr) ? c.pages : -1;
    };
    CHECK(parses(L"<meta format=\"2\" name=\"T\" pages=\"3\"/>") == 3 && parses(L"<meta format=\"2\" name=\"T\" pages=\"0\"/>") == -1);
    CHECK(parses(L"<meta format=\"2\" name=\"T\" pages=\"21\"/>") == -1 && parses(L"<meta format=\"2\" name=\"T\"/>") == 1);

    // Pages go round.
    CHECK(alc::PageAfter(L"component.page.next", 3, 3) == 1 && alc::PageAfter(L"component.page.previous", 1, 3) == 3);
    CHECK(alc::PageAfter(L"component.page.set:2", 3, 3) == 2 && alc::PageAfter(L"wake", 2, 3) == 2);
    CHECK(alc::IsAction(L"component.page.set:3", 3) && !alc::IsAction(L"component.page.set:4", 3) && !alc::IsAction(L"component.page.set:01", 3));

    // Evaluated with the page, and as the pointer has the button: hovered, held down.
    auto c = std::make_shared<alc::Component>();
    CHECK(alc::Parse(ToUtf8(L"<meta format=\"2\" name=\"T\" pages=\"3\"/>"
                            L"<panel><line><button on:press={Component.nextPage()} on:longpress={Screen.wake()} hover:opacity=\"0.8\" pressed:scale=\"0.9\">"
                            L"<shape kind=\"rect\" width=\"1\" height=\"1\" color=\"#FFFFFF\" pressed:color=\"#FF0000\"/>"
                            L"<text>Next {Component.page}/{Component.pages}</text></button></line></panel>"),
                     c.get(), nullptr));
    alc::Moment m = At();
    m.page = 2;
    const skin::Resolved still = alc::Instance(c, {}).Render(m);
    CHECK(still.buttons.size() == 1 && still.panels.size() == 1);
    if (still.buttons.size() != 1 || still.panels.size() != 1) return;
    const std::wstring key = still.buttons[0].key;
    CHECK(still.buttons[0].action == L"component.page.next" && still.buttons[0].longpress == L"wake");
    const skin::Line &line = still.panels[0].lines[0];
    CHECK(line.texts.size() == 2 && line.texts[0].button == 0 && line.texts[1].button == 0);
    CHECK(line.texts[1].value == L"Next 2/3" && line.texts[0].opacity == 1.0f && line.texts[0].live.scale == 1.0f);
    m.hovered = {key};
    const skin::Resolved hovered = alc::Instance(c, {}).Render(m);
    CHECK(hovered.panels[0].lines[0].texts[1].opacity == 0.8f && hovered.panels[0].lines[0].texts[0].live.scale == 1.0f);
    m.pressed = key;
    const skin::Resolved pressed = alc::Instance(c, {}).Render(m);
    const skin::Text &shape = pressed.panels[0].lines[0].texts[0];
    CHECK(shape.opacity == 0.8f && shape.live.scale == 0.9f && shape.color == 0xFFFF0000u);
    // What a state changes eases there and back.
    auto eases = [&](const skin::Text &t, const wchar_t *name) {
        return std::any_of(t.live.motions.begin(), t.live.motions.end(), [&](const skin::Motion &x) { return x.attribute == name && x.seconds > 0.0f; });
    };
    CHECK(eases(line.texts[0], L"opacity") && eases(line.texts[0], L"scale") && eases(line.texts[0], L"color"));
    CHECK(eases(line.texts[1], L"opacity") && !eases(line.texts[1], L"color"));

    // In a free panel a button is a line of its own, placed by its x and y.
    const skin::Resolved free = Render(L"<panel layout=\"free\" width=\"4\" height=\"4\"><button x=\"2\" y=\"1\" on:press={Screen.wake()}>"
                                       L"<shape kind=\"ellipse\" width=\"1\" height=\"1\"/></button></panel>");
    CHECK(free.buttons.size() == 1 && free.panels.size() == 1 && free.panels[0].lines.size() == 1);
    if (free.panels.size() == 1 && free.panels[0].lines.size() == 1) {
        const skin::Line &l = free.panels[0].lines[0];
        CHECK(l.button == 0 && l.live.x == 2.0f && l.live.y == 1.0f && !l.wraps);
    }

    // Drawn: each button can be pressed where what it holds is.
    Canvas flow;
    CHECK(flow.Show(L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions>" L"<panel anchor=\"top-left\" margin=\"0\" size=\"20\"><line><text>A</text>"
                    L"<button on:press={Screen.wake()}><shape kind=\"rect\" width=\"1\" height=\"1\" space=\"1\" color=\"#FF0000\"/></button></line></panel>"));
    flow.Draw();
    const std::vector<SkinView::Region> regions = flow.view.Regions(0);
    const D2D1_RECT_F square = flow.BoundOf(L"p1.l1.s1");
    CHECK(regions.size() == 1);
    if (regions.size() == 1) {
        CHECK(regions[0].button.action == L"wake");
        CHECK(Near(regions[0].rect.left, square.left, 0.5f) && Near(regions[0].rect.right, square.right, 0.5f));
    }
    Canvas placed;
    CHECK(placed.Show(L"<panel anchor=\"top-left\" margin=\"0\" size=\"20\" layout=\"free\" width=\"4\" height=\"4\">"
                      L"<button x=\"3\" y=\"1\" on:press={Component.nextPage()} pressed:scale=\"0.5\">"
                      L"<shape kind=\"rect\" width=\"1\" height=\"1\" color=\"#FF0000\"/></button></panel>"));
    placed.Draw();
    const std::vector<SkinView::Region> there = placed.view.Regions(0);
    const float em = Canvas::kHeight * 0.2f;
    CHECK(there.size() == 1);
    if (there.size() == 1) CHECK(Near((there[0].rect.left + there[0].rect.right) / 2, 3 * em, 1.5f) && Near(there[0].rect.right - there[0].rect.left, em, 1.5f));
    // Held down, it shrinks as its pressed: says, easing there.
    placed.view.SetPointer(1, {}, there.empty() ? L"" : there[0].button.key);
    placed.view.Tick(Friday(), 1);
    placed.clock += 1.0;
    placed.Draw();
    const skin::Resolved &now = placed.view.Drawn();
    CHECK(!now.panels.empty() && !now.panels[0].lines.empty() && Near(now.panels[0].lines[0].texts[0].live.scale, 0.5f, 0.01f));
}

TEST(alcmotion_sliders_set_what_they_bind) {
    // A slider sets a value AnimeLogon can set, named alone; it holds nothing and sits where an
    // inline element does, though not in a button.
    CHECK(Fails(L"<panel><slider/></panel>", L"a <slider> needs bind:value"));
    CHECK(Fails(L"<panel><slider bind:value={Battery.level}/></panel>",
                L"a <slider> sets System.volume, System.brightness, Media.progress or Wallpaper.volume"));
    CHECK(Fails(L"<panel><slider bind:value={System.volume * 2}/></panel>", L"a <slider> sets System.volume"));
    CHECK(Fails(L"<panel><slider bind:value={System.volume}></slider></panel>", L"<slider> holds nothing"));
    CHECK(Fails(L"<panel><button on:press={Screen.wake()}><slider bind:value={System.volume}/></button></panel>", L"<button> cannot hold <slider>"));
    CHECK(Fails(L"<panel><slider bind:value={System.volume} value=\"0.5\"/></panel>", L"<slider> has no attribute value"));
    CHECK(Fails(L"<panel><slider bind:value={System.volume} thumb=\"3\"/></panel>", L"is not a value for thumb"));
    CHECK(Fails(L"<panel><slider bind:value={System.volume} hover:color=\"#FF0000\" pressed:step=\"0.1\"/></panel>",
                L"pressed:step is not an attribute that can change on <slider>"));
    CHECK(Fails(L"<panel><line><slider bind:value={ System.brightness }/></line></panel>",
                L"a slider on System.brightness: System.setBrightness is not declared: add brightness to <system allow>"));
    CHECK(Compile(L"<permissions><system allow=\"brightness\" description=\"b\"/></permissions>"
                  L"<panel><line><slider bind:value={ System.brightness } thumb=\"0.4\" hover:thumb=\"0.5\"/></line></panel>") != nullptr);

    // The system actions, written as words.
    alc::SystemAction a;
    CHECK(alc::ParseSystemAction(L"system.volume.step:+5", &a) && a.what == alc::SystemAction::What::Volume &&
          a.how == alc::SystemAction::How::Step && a.amount == 5);
    CHECK(alc::ParseSystemAction(L"system.brightness.step:-10", &a) && a.what == alc::SystemAction::What::Brightness && a.amount == -10);
    CHECK(alc::ParseSystemAction(L"system.volume.set:0", &a) && a.how == alc::SystemAction::How::Set && a.amount == 0);
    CHECK(alc::ParseSystemAction(L"system.brightness.set:100", &a) && a.amount == 100);
    CHECK(alc::ParseSystemAction(L"system.mute.toggle", &a) && a.what == alc::SystemAction::What::Mute);
    CHECK(alc::ParseSystemAction(L"display.off", &a) && a.what == alc::SystemAction::What::Display);
    for (const wchar_t *bad : {L"system.volume.step:5", L"system.volume.step:+0", L"system.volume.step:+101", L"system.volume.set:101",
                               L"system.volume.set:05", L"system.volume.set:-1", L"system.volume.set:", L"System.mute.on",
                               L"System.brightness", L"display.on", L"system.volume.step:+5 "})
        CHECK(!alc::ParseSystemAction(bad, nullptr) && !alc::IsAction(bad, 1));
    CHECK(alc::IsAction(L"display.off", 1) && alc::IsAction(L"system.volume.step:-2", 1));
    CHECK(Compile(L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions>" L"<panel><line><button on:press={System.toggleMute()} on:wheel-up={System.stepVolume(0.02)} "
                  L"on:wheel-down={System.stepVolume(-0.02)} on:longpress={Screen.displayOff()}><text>a</text></button></line></panel>") != nullptr);

    // Evaluated: drawn as a bar filled to the value, a button of its own that sets it.
    data::Snapshot d;
    d.system.volume = 0.4f;
    d.system.mute = true;
    d.system.device = L"Speakers";
    d.system.brightness = 0.75f;
    auto c = std::make_shared<alc::Component>();
    CHECK(alc::Parse(ToUtf8(kMeta + L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions>"
                                    L"<panel><line><text>{System.volume} {System.mute} {System.device} {System.brightness}</text>"
                                    L"<slider bind:value={System.volume} length=\"4\" thumb=\"0.3\" step=\"0.1\" hover:thumb=\"0.5\" "
                                    L"pressed:thickness=\"0.3\"/></line></panel>"),
                     c.get(), nullptr));
    CHECK(alc::Instance(c, {}).reads().system);
    alc::Moment m = At(&d);
    const skin::Resolved r = alc::Instance(c, {}).Render(m);
    CHECK(r.panels.size() == 1 && r.buttons.size() == 1);
    if (r.panels.size() != 1 || r.buttons.size() != 1) return;
    const skin::Line &line = r.panels[0].lines[0];
    CHECK(line.texts.size() == 2 && line.texts[0].value == L"0.4 true Speakers 0.75");
    const skin::Text &s = line.texts[1];
    CHECK(s.slider && s.bar && s.button == 0 && Near(s.fraction, 0.4f, 0.001f) && s.length == 4.0f && s.thumb == 0.3f);
    CHECK(r.buttons[0].binds == L"system.volume" && r.buttons[0].step == 0.1f && r.buttons[0].action.empty());
    // Hovered and held, its own hover: and pressed: change it.
    m.pressed = r.buttons[0].key;
    m.hovered = {m.pressed};
    const skin::Text &held = alc::Instance(c, {}).Render(m).panels[0].lines[0].texts[1];
    CHECK(held.thumb == 0.5f && held.thickness == 0.3f);
    // With nothing known it is empty, and system.* has nothing to say.
    const skin::Resolved unknown = alc::Instance(c, {}).Render(At());
    CHECK(unknown.panels.size() == 1 && unknown.panels[0].lines[0].texts[1].fraction == 0.0f &&
          unknown.panels[0].lines[0].texts[0].value == L"   ");
    CHECK(!alc::Instance(Compile(L"<panel><text>a</text></panel>"), {}).reads().system);
    CHECK(!alc::Instance(Compile(L"<panel><button on:press={Screen.displayOff()}><text>a</text></button></panel>"), {}).reads().system);

    // Drawn: pressed along its track, at least kGrip em tall, its ends where the track's are.
    Canvas flow;
    CHECK(flow.Show(L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions>" L"<panel anchor=\"top-left\" margin=\"0\" size=\"20\"><line><text>A</text>"
                    L"<slider bind:value={System.volume} length=\"4\" thickness=\"0.1\" space=\"1\" color=\"#FF0000\"/></line></panel>"));
    flow.Draw();
    const float em = Canvas::kHeight * 0.2f;
    const std::vector<SkinView::Region> regions = flow.view.Regions(0);
    const D2D1_RECT_F bar = flow.BoundOf(L"p1.l1.r1");
    CHECK(regions.size() == 1);
    if (regions.size() == 1) {
        const SkinView::Region &g = regions[0];
        CHECK(g.button.binds == L"system.volume");
        CHECK(Near(g.to.x - g.from.x, 4 * em, 1.5f) && Near(g.from.y, g.to.y, 0.5f) && Near(g.to.x, bar.right, 1.5f));
        CHECK(g.rect.bottom - g.rect.top >= SkinView::kGrip * em - 1.0f && g.rect.left < g.from.x && g.rect.right > g.to.x);
    }
    // Turned upright in a free panel, empty at the bottom: its ends are one above the other.
    Canvas upright;
    CHECK(upright.Show(L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions>"
                       L"<panel anchor=\"top-left\" margin=\"0\" size=\"20\" layout=\"free\" width=\"4\" height=\"4\">"
                       L"<slider x=\"2\" y=\"2\" rotate=\"-90\" bind:value={System.volume} length=\"3\" thumb=\"0.4\"/></panel>"));
    upright.Draw();
    const std::vector<SkinView::Region> standing = upright.view.Regions(0);
    CHECK(standing.size() == 1);
    if (standing.size() == 1) {
        const SkinView::Region &g = standing[0];
        CHECK(Near(g.from.x, g.to.x, 1.0f) && Near(g.from.y - g.to.y, 3 * em, 1.5f));
        CHECK(Near((g.from.x + g.to.x) / 2, 2 * em, 1.5f) && Near((g.from.y + g.to.y) / 2, 2 * em, 1.5f));
        CHECK(g.rect.bottom - g.rect.top > 3 * em && g.rect.right - g.rect.left >= SkinView::kGrip * em - 1.0f);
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
                               L"theme.next:2", L"theme.random", L"scene.set:speed=2"})
        CHECK(!alc::ParseWallpaperAction(bad, nullptr) && !alc::IsAction(bad, 1));
    CHECK(alc::IsAction(L"theme.next", 1) && alc::IsAction(L"theme.previous", 1) && alc::IsAction(L"wallpaper.mute.toggle", 1));
    CHECK(alc::IsBindable(L"Wallpaper.volume") && !alc::IsBindable(L"Wallpaper.mute"));
    CHECK(Compile(L"<permissions><keys key=\"right\" action={Theme.next()} description=\"right\"/></permissions><panel><line><button on:press={Theme.previous()}><text>a</text></button>"
                  L"<button on:press={Wallpaper.toggleMute()} on:longpress={Wallpaper.setVolume(0.5)}><text>b</text></button></line></panel>") != nullptr);
    // A component never holds the wallpaper still.
    for (const wchar_t *held : {L"Wallpaper.toggle()", L"Wallpaper.pause()", L"Wallpaper.play()"}) {
        std::wstring why;
        CHECK(Compile(std::wstring(L"<panel><line><button on:press={") + held + L"}><text>b</text></button></line></panel>", &why) == nullptr &&
              why.find(L"is not a method AnimeLogon has") != std::wstring::npos);
    }

    // Evaluated: what the wallpaper is now, and a slider on the music's level.
    const auto c = Compile(L"<panel><line><text>{Wallpaper.volume} {Wallpaper.mute}</text>"
                           L"<slider bind:value={Wallpaper.volume} step=\"0.05\"/></line></panel>");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(!alc::Instance(c, {}).reads().system && !alc::Instance(c, {}).reads().media);
    data::Snapshot d;
    d.wallpaper.volume = 0.7f;
    d.wallpaper.mute = true;
    const skin::Resolved r = alc::Instance(c, {}).Render(At(&d));
    CHECK(r.panels.size() == 1 && r.buttons.size() == 1);
    if (r.panels.size() != 1 || r.buttons.size() != 1) return;
    CHECK(r.panels[0].lines[0].texts[0].value == L"0.7 true");
    CHECK(Near(r.panels[0].lines[0].texts[1].fraction, 0.7f, 0.001f) && r.buttons[0].binds == L"wallpaper.volume" &&
          r.buttons[0].step == 0.05f);
    // Without music its level and mute are nil.
    d.wallpaper = data::Wallpaper{};
    CHECK(alc::Instance(c, {}).Render(At(&d)).panels[0].lines[0].texts[0].value == L" ");
    CHECK(alc::Instance(c, {}).Render(At()).panels[0].lines[0].texts[0].value == L" ");
}

TEST(alcmotion_sounds_come_in) {
    // Written: a <sound> in a panel or a line, a sound in assets/ named outright; a button's sound too.
    CHECK(Compile(L"<panel><sound src=\"assets/chime.wav\" volume=\"0.5\"/><line><sound src=\"assets/a.mp3\" volume={Settings.x}/></line></panel>") ==
          nullptr);  // no setting x
    CHECK(Compile(L"<panel><sound src=\"assets/chime.wav\" volume=\"0.5\"/><line><sound src=\"assets/a.mp3\"/></line>"
                  L"<line><button on:press={Screen.wake()} sound=\"assets/click.wav\"><text>a</text></button></line></panel>") != nullptr);
    CHECK(Fails(L"<panel><sound/></panel>", L"a <sound> needs a src in assets/"));
    CHECK(Fails(L"<panel><sound src=\"assets/sun.png\"/></panel>", L"a <sound> needs a src in assets/"));
    CHECK(Fails(L"<panel><sound src=\"assets/{x}.wav\"/></panel>", L"a <sound> needs a src in assets/"));
    CHECK(Fails(L"<panel><sound src=\"assets/a.wav\" volume=\"2\"/></panel>", L"is not a value for volume on <sound>"));
    CHECK(Fails(L"<panel><sound src=\"assets/a.wav\" loop=\"true\"/></panel>", L"<sound> has no attribute loop"));
    CHECK(Fails(L"<panel><sound src=\"assets/a.wav\" transition:fade/></panel>", L"a <sound> has no directives"));
    CHECK(Fails(L"<panel><sound src=\"assets/a.wav\"></sound></panel>", L"<sound> holds nothing"));
    CHECK(Fails(L"<sound src=\"assets/a.wav\"/>", L"<sound>"));
    CHECK(Fails(L"<panel><line><button on:press={Screen.wake()}><sound src=\"assets/a.wav\"/></button></line></panel>", L"<button> cannot hold <sound>"));
    CHECK(Fails(L"<panel><line><button on:press={Screen.wake()} sound=\"assets/a.png\"><text>a</text></button></line></panel>",
                L"a button's sound is a sound in assets/"));

    // Evaluated: what is in the component this time, each known by its key.
    const auto c = Compile(L"<panel><line><button on:press={Screen.wake()} sound=\"assets/click.wav\"><text>a</text></button></line>"
                           L"{#if Battery.percent < 20}<sound src=\"assets/low.wav\" volume=\"0.5\"/>{/if}</panel>");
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
    CHECK(low.Show(L"<panel>{#if Battery.percent < 20}<sound src=\"assets/low.wav\" volume=\"0.5\"/>{/if}<line><text>a</text></line></panel>", 10));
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
                               L"<media allow=\"toggle\" description=\"Pauses\"/></permissions><panel/>");
    const auto volume = Compile(L"<permissions><keys key=\"up\" action={System.stepVolume(0.05)} description=\"Louder\"/>"
                                L"<system allow=\"volume\" description=\"Louder\"/></permissions><panel/>");
    const auto page = Compile(L"<permissions><keys key=\"space\" action={Component.nextPage()} description=\"Next\"/></permissions><panel/>");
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
                           L"<panel><line><button on:press={Media.previous()}><text>a</text></button>"
                           L"<button on:press={Media.toggle()} on:wheel-up={Media.seek(10)} on:wheel-down={Media.seek(-10)}><text>b</text></button>"
                           L"<slider bind:value={Media.progress}/></line></panel>");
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
    CHECK(r.buttons[2].binds == L"media.progress" && Near(r.panels[0].lines[0].texts[2].fraction, 0.25f, 0.001f));
    CHECK(Fails(L"<panel><slider bind:value={Media.position}/></panel>", L"Media.progress or Wallpaper.volume, not Media.position"));
}

TEST(alcmotion_days_count_from_today_in_the_clocks_language) {
    // Friday 27 November 2026, in English.
    const auto c = Compile(LR"(<settings><date id="day" label="Day" default="2027-01-01"/></settings>
<panel><line><text>{days(Settings.day)}</text><text>{days("2026-11-27")}</text><text>{days("2026-11-20")}</text><text>{days("2026-02-30") or "none"}</text><text>{Time.language}</text></line></panel>)");
    CHECK(c != nullptr);
    if (!c) return;
    const skin::Resolved r = alc::Instance(c, {}).Render(At());
    CHECK(r.panels.size() == 1 && r.panels[0].lines[0].texts.size() == 5);
    if (r.panels.size() != 1 || r.panels[0].lines[0].texts.size() != 5) return;
    const auto &t = r.panels[0].lines[0].texts;
    CHECK(t[0].value == L"35" && t[1].value == L"0" && t[2].value == L"-7" && t[3].value == L"none" && t[4].value == L"en-US");
    CHECK(alc::Instance(c, {{L"day", L"2028-02-29"}}).Render(At()).panels[0].lines[0].texts[0].value == L"459");
    CHECK(Fails(L"<panel><text>{days()}</text></panel>", L"days"));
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
<panel size="10" extend="animation shadow glow backdrop">
  <line><text color={Settings.color}>a</text></line>
  {#if Settings.content.date}<line><text color={Settings.date.color} size={Settings.date.size}>{Settings.content.day}</text></line>{/if}
</panel>)");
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
    CHECK(p.lines.size() == 2 && p.lines[1].texts.size() == 1 && p.lines[1].texts[0].value == L"2027-01-01");
    CHECK(Near(p.backdrop, 0.3f, 0.001f) && p.backdropShape == skin::Shape::Plate && Near(p.backdropPaddingX, 0.8f, 0.001f));
    // Turned off, the date's line goes.
    values[L"content.date"] = L"off";
    CHECK(alc::Instance(c, values).Render(At()).panels[0].lines.size() == 1);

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
    CHECK(Fails(L"<settings><color id=\"a\" label=\"A\" default={Settings.b}/></settings>", L"which is not a setting"));
    CHECK(Fails(L"<settings><color id=\"a\" label=\"A\" default={Settings.n}/><number id=\"n\" label=\"N\"/></settings>", L"a setting of another kind"));
    CHECK(Fails(L"<settings><color id=\"a\" label=\"A\" default={Settings.b}/><color id=\"b\" label=\"B\" default={Settings.a}/></settings>",
                L"go round in a loop"));
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\" toggle={Settings.n}><number id=\"x\" label=\"X\"/></group><number id=\"n\" label=\"N\"/></settings>",
                L"which is not a <toggle>"));
    CHECK(Fails(L"<settings><date id=\"d\" label=\"D\"/></settings>", L"a date needs a default"));
    CHECK(Fails(L"<settings><colors id=\"d\" label=\"D\" default=\"red\"/></settings>", L"not a value it can take"));
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\"><toggle id=\"t\" label=\"T\"/></group></settings><panel extend=\"g\"><text>a</text></panel>",
                L"is a <group> of the component's own"));
    CHECK(Fails(L"<settings><animation/><animation id=\"b\"/></settings><panel extend=\"animation b\"><text>a</text></panel>", L"names one <animation/>"));
    CHECK(Fails(L"<settings><shadow/></settings><panel extend=\"shadow shadow\"><text>a</text></panel>", L"names shadow twice"));
    CHECK(Fails(L"<settings><shadow/></settings><panel><line extend=\"shadow\"><text>a</text></line></panel>", L"extend is written on a <panel>"));
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\"><toggle id=\"t\" label=\"T\"/></group></settings><panel><text>{Settings.g.u}</text></panel>",
                L"the group g has no setting u"));
    CHECK(Fails(L"<settings><group id=\"g\" label=\"G\"><toggle id=\"t\" label=\"T\"/></group></settings><panel><text>{Settings.t}</text></panel>",
                L"there is no setting t"));
    std::wstring many = L"<settings>";
    for (int i = 0; i < 257; ++i) many += L"<toggle id=\"t" + std::to_wstring(i) + L"\" label=\"T\"/>";
    CHECK(Fails(many + L"</settings>", L"at most 256 settings"));
}

// How the page shows a number: in a unit, and None at 0.
TEST(alcmotion_numbers_say_their_unit) {
    const auto c = Compile(L"<settings><number id=\"gap\" label=\"Gap\" default=\"0.35\" min=\"0\" max=\"1\" step=\"0.01\" unit=\"percent\"/>"
                           L"<number id=\"flow\" label=\"Flow\" default=\"0\" min=\"0\" max=\"30\" step=\"0.5\" unit=\"seconds\" zero=\"none\"/></settings>"
                           L"<panel><text>{Settings.gap}</text></panel>");
    CHECK(c && c->settings.size() == 2 && c->settings[0].unit == L"percent" && !c->settings[0].zeroNone);
    CHECK(c && c->settings[1].unit == L"seconds" && c->settings[1].zeroNone);
    CHECK(Fails(L"<settings><number id=\"n\" label=\"N\" unit=\"px\"/></settings>", L"unit is percent, em, seconds, hz, degrees, times or weight"));
    CHECK(Fails(L"<settings><color id=\"n\" label=\"N\" unit=\"em\"/></settings>", L"only a number takes a unit"));
    CHECK(Fails(L"<settings><number id=\"n\" label=\"N\" zero=\"off\"/></settings>", L"zero=\"none\""));
}

TEST(alcmotion_reflections_mirror_fade_and_fold) {
    // A ready-made group in <settings>, its defaults written out; no longer at the top of the file.
    CHECK(Fails(L"<reflection edge=\"bottom\"/><panel><text>a</text></panel>", L"a reflection is a ready-made group"));
    CHECK(Fails(L"<settings><reflection edge=\"under\"/></settings><panel><text>a</text></panel>", L"\"under\" is not a value for edge on <reflection>"));
    CHECK(Fails(L"<settings><reflection angle=\"80\"/></settings><panel><text>a</text></panel>", L"\"80\" is not a value for angle"));
    CHECK(Fails(L"<settings><reflection color=\"#FFFFFF\"/></settings><panel><text>a</text></panel>", L"<reflection> has no attribute color"));
    CHECK(Fails(L"<settings><reflection/><reflection/></settings><panel><text>a</text></panel>", L"there is a group called reflection already"));
    CHECK(Fails(L"<panel><reflection edge=\"bottom\"/><text>a</text></panel>", L"<reflection> belongs at the top of the file"));
    CHECK(Fails(L"<panel extend=\"reflection\"><text>a</text></panel>", L"<settings> has no ready-made group reflection"));

    // A panel that names it in extend has it, as written with the user's values over it; one that
    // does not, has none.
    const auto c = Compile(L"<settings><properties><reflection edge=\"bottom\" opacity=\"0.5\" angle=\"-30\"/></properties></settings>"
                           L"<panel extend=\"reflection\"><text>a</text></panel><panel><text>b</text></panel>");
    CHECK(c && c->groups.size() == 1 && c->settings.size() == 6);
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

    // The settings app offers its six settings, kept under reflection.<id>; the parts are the panels.
    const skin::Skin s = skin::FromFormat2(c, L"");
    CHECK(s.settings.size() == 6 && s.settings[0].group == L"reflection" && skin::Parts(s).size() == 2);
    CHECK(s.settings[0].kind == skin::SettingKind::Choice && s.settings[0].options.size() == 5 && s.settings[0].fallback == L"bottom");
    CHECK(skin::Accepts(s, L"reflection.angle", L"-75") && !skin::Accepts(s, L"reflection.angle", L"76"));
    CHECK(skin::Accepts(s, L"reflection.edge", L"right") && !skin::Accepts(s, L"reflection.edge", L"middle"));
    CHECK(!skin::Accepts(s, L"reflection.color", L"#FFFFFF"));
    CHECK(theme::IsSetKey(L"reflection.opacity") && !theme::IsSetKey(L"reflection.edge.x") && !theme::IsSetKey(L"Reflection.edge"));

    // Drawn: a red block 2 em by 1 em, mirrored right under its bottom edge, fading downwards.
    const std::wstring block = L"<settings><reflection/></settings>"
                               L"<panel anchor=\"center\" margin=\"0\" size=\"20\" extend=\"reflection\"><shape kind=\"rect\" width=\"2\" height=\"1\" color=\"#FF0000\"/></panel>";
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
    CHECK(close > 230 && half > 60 && half < 120 && beyond == 0);
    // Fading all the way (the first row mirrors the block's own soft edge).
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
                              L"<panel anchor=\"center\" margin=\"0\" size=\"20\" extend=\"reflection\"><shape kind=\"rect\" width=\"6\" height=\"1\" color=\"#FF0000\"/></panel>";
    auto folded = [&](const wchar_t *angle, int *nearWidth, int *farWidth, int *rows) {
        Canvas canvas;
        std::map<std::wstring, std::wstring> values = strong;
        values[L"reflection.angle"] = angle;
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

    // Across the other edges too: to the left of the block, as strong as below it.
    Canvas left;
    std::map<std::wstring, std::wstring> sideways = strong;
    sideways[L"reflection.edge"] = L"left";
    CHECK(left.Show(block, 50, nullptr, sideways));
    const std::vector<uint8_t> side = left.Draw();
    const int y = (int)std::lround((box.top + box.bottom) / 2), x = (int)std::lround(box.left);
    CHECK(side.size() == px.size() && side[((size_t)y * Canvas::kWidth + x - 2) * 4 + 2] > 220 &&
          side[((size_t)y * Canvas::kWidth + x - 2 * height - 4) * 4 + 2] == 0);
}

TEST(alcmotion_text_effects_reach_every_text_of_a_panel) {
    // <texteffects/>: an outline and a glow for each text of a panel that names it, in its lines and
    // its buttons, unless the text writes its own; nothing for a bar, nor for a panel that does not.
    const auto c = Compile(LR"(<settings>
  <color id="color" label="Colour" default="#FFFFFF"/>
  <properties>
    <texteffects outline="0.04" glow-color={Settings.color}/>
  </properties>
</settings>
<panel extend="texteffects">
  <line><text>a</text><text outline="0.1" glow="0.2">b</text><bar value="0.5"/></line>
  <line><button on:press={Screen.wake()}><text>c</text></button></line>
</panel>
<panel anchor="bottom"><line><text>d</text></line></panel>)");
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
    CHECK(r.panels.size() == 2 && r.panels[0].lines.size() == 2);
    if (r.panels.size() != 2 || r.panels[0].lines.size() != 2 || r.panels[0].lines[0].texts.size() != 3) return;
    const skin::Text &a = r.panels[0].lines[0].texts[0], &b = r.panels[0].lines[0].texts[1], &bar = r.panels[0].lines[0].texts[2];
    CHECK(Near(a.outline, 0.04f, 0.001f) && a.outlineColor == 0xFF000000 && Near(a.outlineOpacity, 1.0f, 0.001f));
    CHECK(Near(a.glow, 0.3f, 0.001f) && a.glowColor == 0xFFFF0000 && Near(a.glowOpacity, 0.5f, 0.001f));
    // Its own outline and glow, the rest the panel's.
    CHECK(Near(b.outline, 0.1f, 0.001f) && Near(b.glow, 0.2f, 0.001f) && b.glowColor == 0xFFFF0000);
    CHECK(bar.bar && bar.outline == 0.0f && bar.glow == 0.0f);
    CHECK(!r.panels[0].lines[1].texts.empty() && Near(r.panels[0].lines[1].texts[0].outline, 0.04f, 0.001f));
    CHECK(!r.panels[1].lines.empty() && r.panels[1].lines[0].texts[0].outline == 0.0f && r.panels[1].lines[0].texts[0].glow == 0.0f);
    CHECK(Fails(L"<settings><texteffects outline=\"0.9\"/></settings><panel extend=\"texteffects\"><text>a</text></panel>", L"outline"));
}
