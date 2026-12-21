// Format 2 written with HTML elements and CSS: the markup read and checked, evaluated into boxes
// with their computed styles, laid out, painted, and set in motion by CSS transitions and
// animations, on a clock the test turns.
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>

#include "animelogon/alcrender.h"
#include "animelogon/skinview.h"
#include "animelogon/spectrum.h"
#include "animelogon/text.h"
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
    if (Compile(markup, &error)) {
        std::printf("  read, but should not have: %ls\n", markup.c_str());
        return false;
    }
    if (error.find(part) == std::wstring::npos) std::printf("  unexpected error: %ls\n", error.c_str());
    return error.find(part) != std::wstring::npos;
}

SYSTEMTIME Friday() {
    SYSTEMTIME t{};
    t.wYear = 2026, t.wMonth = 11, t.wDay = 27, t.wDayOfWeek = 5, t.wHour = 21, t.wMinute = 5, t.wSecond = 30;
    return t;
}

data::Snapshot Battery(int percent) {
    data::Snapshot s;
    s.battery.state = data::BatteryState::Discharging;
    s.battery.percent = percent;
    return s;
}

skin::Resolved Render(const std::wstring &markup, int percent = 50) {
    const auto c = Compile(markup);
    if (!c) return {};
    const data::Snapshot data = Battery(percent);
    alc::Moment m;
    m.local = Friday();
    m.data = &data;
    m.format = kUs;
    m.locked = true;
    return alc::Instance(c, {}).Render(m);
}

// The first box in `b` (itself included) that `match` takes.
const skin::Box *Find(const skin::Box &b, const std::function<bool(const skin::Box &)> &match) {
    if (match(b)) return &b;
    for (const skin::Box &c : b.children)
        if (const skin::Box *found = Find(c, match)) return found;
    return nullptr;
}

const skin::Box *Tagged(const skin::Resolved &r, const std::wstring &tag, size_t panel = 0) {
    if (panel >= r.panels.size() || !r.panels[panel].root) return nullptr;
    return Find(*r.panels[panel].root, [&](const skin::Box &b) { return b.kind == skin::Box::Kind::Element && b.tag == tag; });
}

// The words a box holds, all of them.
std::wstring WordsOf(const skin::Box &b) {
    std::wstring out = b.kind == skin::Box::Kind::Text ? b.text : L"";
    for (const skin::Box &c : b.children) out += WordsOf(c);
    return out;
}

bool Near(float a, float b, float within) { return std::fabs(a - b) <= within; }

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

    bool Show(const std::wstring &markup, int percent = 50) {
        const auto c = Compile(markup);
        if (!c || !Ready()) return false;
        view.SetData(Battery(percent));
        view.Set(std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), ClockStyle{}, kUs);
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

// Where the pixels `match` takes are, on average, and how many there are.
struct Spot {
    int count = 0;
    float x = 0, y = 0;
    int left = INT_MAX, right = -1, top = INT_MAX, bottom = -1;
};
Spot Where(const std::vector<uint8_t> &px, const std::function<bool(int b, int g, int r)> &match) {
    Spot s;
    double sx = 0, sy = 0;
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        if (!match(px[i], px[i + 1], px[i + 2])) continue;
        const int x = (int)((i / 4) % Canvas::kWidth), y = (int)((i / 4) / Canvas::kWidth);
        ++s.count;
        sx += x, sy += y;
        s.left = std::min(s.left, x), s.right = std::max(s.right, x), s.top = std::min(s.top, y), s.bottom = std::max(s.bottom, y);
    }
    if (s.count) s.x = (float)(sx / s.count), s.y = (float)(sy / s.count);
    return s;
}
bool Red(int b, int g, int r) { return r > 200 && g < 60 && b < 60; }
bool Green(int b, int g, int r) { return g > 200 && r < 60 && b < 60; }

}  // namespace

TEST(alchtml_markup_is_read_and_evaluated_into_boxes) {
    const skin::Resolved r = Render(L"<div anchor=\"top-left\" size=\"6\" class=\"card\">"
                                    L"<p class=\"time\" class:low={Battery.percent < 20} style:color={'#00ff00'}>{Time.hour}</p>"
                                    L"<span>at <b>{Battery.percent}</b>%</span><br/><img src=\"assets/sun.png\"/></div>"
                                    L"<style>.card { display: flex; gap: 0.5em; padding: 2px } .time { color: red; font-size: 2em }"
                                    L" .low { color: blue } p { margin: 0 }</style>");
    CHECK(r.panels.size() == 1);
    if (r.panels.empty() || !r.panels[0].root) return;
    const skin::Panel &panel = r.panels[0];
    CHECK(panel.anchor == 0 && panel.size == 6.0f);
    const skin::Box &root = *panel.root;
    CHECK(root.tag == L"div" && root.style.display == css::Display::Flex);
    CHECK(root.style.columnGap.rem == 0.5f && root.style.padding[0].rem == 2.0f / 16.0f);
    const skin::Box *p = Tagged(r, L"p");
    CHECK(p && WordsOf(*p) == L"21");
    // style: is the element's own, over the sheet; the class it was not given is not applied.
    CHECK(p && p->style.color.Argb() == 0xFF00FF00u && p->style.fontSize.rem == 2.0f);
    const skin::Box *b = Tagged(r, L"b");
    CHECK(b && WordsOf(*b) == L"50" && b->style.fontWeight == 700);  // bolder, from the user agent's sheet
    CHECK(Tagged(r, L"img") && Tagged(r, L"img")->item && Tagged(r, L"img")->item->value == L"assets/sun.png");
    CHECK(Find(root, [](const skin::Box &x) { return x.kind == skin::Box::Kind::Break; }) != nullptr);
    // A class given by class: when its condition holds.
    const skin::Resolved low = Render(L"<div><p class=\"a\" class:low={Battery.percent < 20}>x</p></div>"
                                      L"<style>.low { color: blue }</style>", 10);
    CHECK(Tagged(low, L"p") && Tagged(low, L"p")->style.color.Argb() == 0xFF0000FFu);
    // Every top-level <div> is a panel; text-align follows its anchor unless written.
    const skin::Resolved two = Render(L"<div anchor=\"top-right\">a</div><div anchor=\"top-left\" style=\"text-align: center\">b</div>");
    CHECK(two.panels.size() == 2 && two.panels[0].root->style.textAlign == css::TextAlign::Right &&
          two.panels[1].root->style.textAlign == css::TextAlign::Center);
}

TEST(alchtml_refuses_what_it_does_not_take_where_it_is_written) {
    // The earlier elements are gone, with what to write instead.
    CHECK(Fails(L"<div><text>a</text></div>", L"<span>"));
    CHECK(Fails(L"<div><shape kind=\"circle\"/></div>", L"border-radius"));
    CHECK(Fails(L"<div><animate attribute=\"opacity\"/></div>", L"@keyframes"));
    CHECK(Fails(L"<div>a</div><panel><text>b</text></panel>", L"is written <div>"));
    CHECK(Fails(L"<p>a</p>", L"top of the markup"));
    // Style that does not read, where it is written.
    CHECK(Fails(L"<div style=\"colour: red\">a</div>", L"colour"));
    CHECK(Fails(L"<div>a</div><style>div { color: nope }</style>", L"color"));
    CHECK(Fails(L"<div>a</div><style>div { color: red !important }</style>", L"!important"));
    CHECK(Fails(L"<div>a</div><style>@media (min-width: 1px) { div { color: red } }</style>", L"@media"));
    CHECK(Fails(L"<div>a</div><style>div { display: grid }</style>", L"grid"));
    CHECK(Fails(L"<div style:colour={'red'}>a</div>", L"colour"));
    // Presses are a button's, as on:click; states are the sheet's.
    CHECK(Fails(L"<div><button on:press={Media.pause()}>x</button></div>", L"on:click"));
    CHECK(Fails(L"<div on:click={Media.pause()}>x</div>", L"button"));
    CHECK(Fails(L"<div><button on:click={Media.pause()} hover:opacity=\"0.5\">x</button></div>", L":hover"));
    CHECK(Compile(L"<permissions><media allow=\"pause\" description=\"Pauses\"/></permissions>"
                  L"<div><button on:click={Media.pause()}>x</button></div><style>button:hover { opacity: 0.5 }</style>") != nullptr);
    // A slider goes from 0 to 1.
    CHECK(Fails(L"<div><input type=\"range\" min=\"0\" max=\"100\" bind:value={System.volume}/></div>", L"0 to 1"));
    CHECK(Compile(L"<permissions><system allow=\"volume\" description=\"The volume\"/></permissions>"
                  L"<div><input type=\"range\" step=\"0.05\" bind:value={System.volume}/></div>") != nullptr);
}

TEST(alchtml_boxes_are_laid_out_and_painted) {
    Canvas canvas;
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\" style=\"display: flex; gap: 1rem\">"
                      L"<div style=\"width: 2rem; height: 1rem; background: #ff0000; border-radius: 0.5rem\"></div>"
                      L"<div style=\"width: 2rem; height: 1rem; background: #00ff00\"></div></div>"));
    const std::vector<uint8_t> px = canvas.Draw();
    CHECK(!px.empty());
    if (px.empty()) return;
    const Spot red = Where(px, Red), green = Where(px, Green);
    // 1 rem is a tenth of the 360-pixel height: 36 pixels.
    CHECK(red.count > 1500 && green.count > 2000);
    CHECK(red.x < green.x);                                  // a row, the first first
    CHECK(Near((float)(green.left - red.right), 36.0f, 3.0f));  // the gap between them
    CHECK(Near((float)(green.right - green.left + 1), 72.0f, 2.0f) && Near((float)(green.bottom - green.top + 1), 36.0f, 2.0f));
    // The red box's corners are rounded: its corner pixel is not drawn, its middle is.
    const size_t corner = ((size_t)red.top * Canvas::kWidth + red.left) * 4;
    CHECK(!Red(px[corner], px[corner + 1], px[corner + 2]));
    // The panel's bound is the root's box, in the middle of the picture.
    const D2D1_RECT_F bound = canvas.BoundOf(L"p1");
    CHECK(Near((bound.left + bound.right) / 2.0f, 320.0f, 2.0f) && Near(bound.right - bound.left, 5.0f * 36.0f, 3.0f));
    // One wider than the room between its margins is drawn smaller as a whole, not wrapped.
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\"><div style=\"width: 30rem; height: 1rem; background: #ff0000\"></div>"
                      L"<p style=\"color: #00ff00; margin: 0\">words that would wrap at the width of the display but do not</p></div>"));
    const std::vector<uint8_t> wide = canvas.Draw();
    const Spot whole = Where(wide, Red), words = Where(wide, Green);
    const float room = 640.0f - 2.0f * 0.07f * 360.0f;
    CHECK(Near((float)(whole.right - whole.left + 1), room, 4.0f));
    CHECK(words.count > 100 && words.bottom - words.top < 30);  // one line
}

TEST(alchtml_pointer_events_on_any_element) {
    // Any element drawn as a box of its own takes on:pointerdown, -up, -enter and -leave; one with a
    // press or a release takes presses, one only entered and left does not; a <button> takes them too.
    const std::wstring markup =
        L"<div anchor=\"center\" size=\"10\" on:pointerenter={Component.nextPage()} on:pointerleave={Component.previousPage()}>"
        L"<span on:pointerdown={Wallpaper.toggleMute()}>a</span>"
        L"<button on:click={Component.nextPage()} on:pointerup={Component.previousPage()}>b</button></div>"
        L"<style>div:hover { opacity: 0.5 }</style>";
    const skin::Resolved r = Render(markup);
    CHECK(r.buttons.size() == 3);
    if (r.buttons.size() != 3) return;
    CHECK(!r.buttons[0].presses && r.buttons[0].pointerEnter == L"component.page.next" && r.buttons[0].pointerLeave == L"component.page.previous");
    CHECK(r.buttons[1].presses && r.buttons[1].pointerDown == L"wallpaper.mute.toggle" && r.buttons[1].action.empty());
    CHECK(r.buttons[2].presses && r.buttons[2].action == L"component.page.next" && r.buttons[2].pointerUp == L"component.page.previous");
    const skin::Box *panel = r.panels.empty() ? nullptr : r.panels[0].root.get();
    const skin::Box *span = Tagged(r, L"span"), *button = Tagged(r, L"button");
    CHECK(panel && panel->pointer && panel->button == 0 && span && span->pointer && span->button == 1);
    CHECK(button && !button->pointer && button->button == 2);
    // Hovered, it takes :hover.
    const auto c = Compile(markup);
    alc::Moment m;
    m.local = Friday();
    m.format = kUs;
    m.hovered = {r.buttons[0].key};
    const skin::Resolved hovered = alc::Instance(c, {}).Render(m);
    CHECK(!hovered.panels.empty() && hovered.panels[0].root && hovered.panels[0].root->style.opacity == 0.5f);
    CHECK(panel && panel->style.opacity == 1.0f);

    // What a button holds is pressed as the button; a slider and an SVG's parts take none.
    CHECK(Fails(L"<div><button on:click={Component.nextPage()}><span on:pointerenter={Component.nextPage()}>x</span></button></div>", L"button itself"));
    CHECK(Fails(L"<div><input type=\"range\" bind:value={Wallpaper.volume} on:pointerdown={Component.nextPage()}/></div>", L"box of its own"));
    CHECK(Fails(L"<div><svg viewBox=\"0 0 1 1\"><circle cx=\"0.5\" cy=\"0.5\" r=\"0.5\" on:pointerup={Component.nextPage()}/></svg></div>",
                L"box of its own"));
    CHECK(Fails(L"<div on:hover={Component.nextPage()}>x</div>", L"on:pointerenter"));
}

TEST(alchtml_pointer_is_where_it_is_over_each_panel) {
    const std::wstring markup =
        L"<div anchor=\"top-left\" size=\"10\"><span style:opacity={Pointer and Pointer.x or 1}>a</span></div>"
        L"<div anchor=\"bottom-right\" size=\"10\"><span style:opacity={Pointer and Pointer.y or 1}>b</span></div>";
    const auto c = Compile(markup);
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Instance placed(c, {});
    CHECK(placed.reads().pointer);
    alc::Moment m;
    m.local = Friday();
    m.format = kUs;
    auto opacities = [&](const skin::Resolved &r) {
        std::vector<float> out;
        for (const skin::Panel &p : r.panels)
            if (p.root)
                if (const skin::Box *span = Find(*p.root, [](const skin::Box &b) { return b.tag == L"span"; })) out.push_back(span->style.opacity);
        return out;
    };
    // Elsewhere, nil.
    CHECK((opacities(placed.Render(m)) == std::vector<float>{1.0f, 1.0f}));
    // Over the placement: each panel reads where the pointer is over it.
    m.pointer = {{0.25f, 0.5f}, {-1.5f, 0.75f}};
    CHECK((opacities(placed.Render(m)) == std::vector<float>{0.25f, 0.75f}));
    // Markup that never reads it is not evaluated again as it moves.
    const auto plain = Compile(L"<div><span>a</span></div>");
    CHECK(plain && !alc::Instance(plain, {}).reads().pointer);

    // On the screen, each element with pointer events is where it can be hovered or pressed, and
    // the panels' boxes are where Pointer is measured from.
    Canvas canvas;
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\" style=\"display: flex; gap: 1rem\" on:pointerenter={Component.nextPage()}>"
                      L"<div style=\"width: 2rem; height: 1rem\" on:pointerdown={Component.nextPage()}></div>"
                      L"<button style=\"width: 2rem; height: 1rem\" on:click={Component.nextPage()}></button></div>"));
    canvas.Draw();
    const std::vector<SkinView::Region> regions = canvas.view.Regions(0);
    CHECK(regions.size() == 3);
    size_t pressing = 0;
    for (const SkinView::Region &region : regions) pressing += region.button.presses;
    CHECK(pressing == 2);
    const std::vector<SkinView::Bound> boxes = canvas.view.PanelBoxes(0);
    const D2D1_RECT_F bound = canvas.BoundOf(L"p1");
    CHECK(boxes.size() == 1 && boxes[0].frame.left == bound.left && boxes[0].frame.right == bound.right);
}

TEST(alchtml_mixed_lengths_and_inline_opacity) {
    Canvas canvas;
    // Insets that add a percentage of the containing block to a length: 4 by 2 rem (144 by 72
    // pixels), reaching 18 pixels past it at the sides and none at the top and bottom.
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\" style=\"width: 4rem; height: 2rem\">"
                      L"<div style=\"position: absolute; inset: calc(-50% + 1rem) calc(-25% + 0.5rem); background: #00ff00\"></div></div>"));
    const Spot box = Where(canvas.Draw(), Green);
    CHECK(Near((float)(box.right - box.left + 1), 180.0f, 2.0f) && Near((float)(box.bottom - box.top + 1), 72.0f, 2.0f));
    // A <span>'s opacity fades its words.
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\"><p style=\"color: #ff0000; font-size: 2rem\"><span style=\"opacity: 0.5\">88</span></p></div>"));
    int most = 0;
    const std::vector<uint8_t> px = canvas.Draw();
    for (size_t i = 0; i + 3 < px.size(); i += 4) most = std::max(most, (int)px[i + 2]);
    CHECK(most > 110 && most < 145);
}

TEST(alchtml_spectra_in_boxes_move_with_the_sound) {
    Canvas canvas;
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\"><spectrum bands=\"16\" style=\"width: 6rem; height: 2rem; color: #00ff00\"/></div>"));
    canvas.view.SettleAudio(spectrum::Sample());
    const std::vector<uint8_t> px = canvas.Draw();
    const Spot bars = Where(px, Green);
    CHECK(bars.count > 200);
    CHECK(bars.right - bars.left > 150);  // across most of its 216 pixels
}

TEST(alchtml_words_take_their_style_and_box) {
    Canvas canvas;
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\"><p style=\"color: #ff0000; font-size: 2rem\">88</p></div>"));
    std::vector<uint8_t> px = canvas.Draw();
    const Spot red = Where(px, Red);
    CHECK(red.count > 500);
    // As on the web, the words' box is the line's, taller than the figures; text-box trims it to them.
    const D2D1_RECT_F web = canvas.BoundOf(L"p1");
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\"><p style=\"color: #ff0000; font-size: 2rem; text-box: trim-both cap alphabetic\">88</p></div>"));
    px = canvas.Draw();
    const D2D1_RECT_F trimmed = canvas.BoundOf(L"p1");
    const Spot ink = Where(px, Red);
    CHECK(web.bottom - web.top > trimmed.bottom - trimmed.top + 10.0f);
    // Trimmed to the cap height and the baseline, the box is about as tall as the figures' ink.
    CHECK(Near(trimmed.bottom - trimmed.top, (float)(ink.bottom - ink.top + 1), 6.0f));
}

TEST(alchtml_css_animations_and_transitions_move) {
    Canvas canvas;
    // A keyframe animation: in from nothing over a second, then held.
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\"><div class=\"b\"></div></div>"
                      L"<style>.b { width: 2rem; height: 1rem; background: #ff0000; animation: in 1s linear both }"
                      L" @keyframes in { from { opacity: 0 } to { opacity: 1 } }</style>"));
    auto reddest = [](const std::vector<uint8_t> &px) {
        int most = 0;
        for (size_t i = 0; i + 3 < px.size(); i += 4) most = std::max(most, (int)px[i + 2]);
        return most;
    };
    canvas.clock = 0.0;
    const int start = reddest(canvas.Draw());
    canvas.clock = 0.5;
    const int half = reddest(canvas.Draw());
    canvas.clock = 3.0;
    const int end = reddest(canvas.Draw());
    CHECK(start < 20);
    CHECK(half > 100 && half < 160);
    CHECK(end > 240);
    CHECK(!canvas.view.Animating());  // over: nothing more to draw

    // A transition: the colour the battery chooses eases to its new value.
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\"><div class=\"b\" style=\"background-color: {Battery.percent > 50 and '#00ff00' or '#ff0000'}\"></div></div>"
                      L"<style>.b { width: 2rem; height: 1rem; transition: background-color 1s linear }</style>",
                      20));
    canvas.clock = 10.0;
    std::vector<uint8_t> px = canvas.Draw();
    CHECK(Where(px, Red).count > 2000);
    canvas.SetBattery(80);
    canvas.clock = 10.5;
    px = canvas.Draw();
    CHECK(canvas.view.Animating());
    // Halfway: neither red nor green yet, but both in part.
    const Spot mixed = Where(px, [](int b, int g, int r) { return r > 90 && r < 170 && g > 90 && g < 170 && b < 40; });
    CHECK(mixed.count > 2000);
    canvas.clock = 12.0;
    px = canvas.Draw();
    CHECK(Where(px, Green).count > 2000);
}

TEST(alchtml_ways_in_and_out_and_counting) {
    Canvas canvas;
    // A box that goes out with a transition stays, fading, until it is gone.
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\">{#if Battery.percent > 50}"
                      L"<div out:fade={{ duration = 1 }} style=\"width: 2rem; height: 1rem; background: #ff0000\"></div>{/if}"
                      L"<div style=\"width: 2rem; height: 1rem; background: #00ff00\"></div></div>",
                      80));
    canvas.clock = 5.0;
    CHECK(Where(canvas.Draw(), Red).count > 2000);
    canvas.SetBattery(20);
    canvas.clock = 5.5;
    std::vector<uint8_t> px = canvas.Draw();
    const Spot fading = Where(px, [](int b, int g, int r) { return r > 60 && r < 200 && g < 40 && b < 40; });
    CHECK(fading.count > 1500);
    canvas.clock = 7.0;
    px = canvas.Draw();
    CHECK(Where(px, Red).count == 0 && Where(px, Green).count > 2000);
}

// A spectrum's and a chart's own attributes are theirs, even where SVG has one of the same name: a
// spectrum's stroke is the width of its line, never a colour.
TEST(alchtml_a_spectrums_stroke_is_its_lines_width) {
    CHECK(Compile(L"<div><spectrum mode=\"line\" stroke=\"0.06\"/></div>\n") != nullptr);
    CHECK(Fails(L"<div><spectrum mode=\"line\" stroke=\"#FFFFFF\"/></div>\n", L"stroke"));
    CHECK(Fails(L"<div><spectrum stroke=\"2\"/></div>\n", L"stroke"));  // past its 1 em
    CHECK(Compile(L"<div><chart values=\"1 2 3\" stroke-width=\"0.06\" fill-opacity=\"0.3\"/></div>\n") != nullptr);
}

// Lengths that are each a number and together are none -- a padding and a margin of percentages so large
// that one comes to infinity and the other to its opposite -- have no layout: that panel is not drawn, and
// the others of the component are.
TEST(alchtml_a_layout_that_comes_to_no_number_is_not_drawn) {
    Canvas canvas;
    CHECK(canvas.Show(L"<div anchor=\"top-left\" size=\"10\" style=\"width: 4rem\"><div class=\"none\">"
                      L"<div style=\"width: 2rem; height: 1rem; background: #ff0000\"></div></div></div>"
                      L"<div anchor=\"bottom-right\" size=\"10\"><div style=\"width: 2rem; height: 1rem; background: #00ff00\"></div></div>"
                      L"<style>.none { padding-top: 3e38%; margin-top: -3e38% }</style>"));
    const std::vector<uint8_t> px = canvas.Draw();
    CHECK(!px.empty());
    CHECK(Where(px, Red).count == 0 && Where(px, Green).count > 1000);
    // Numerals past what a number holds are the largest it holds, and a length that comes to none is nothing.
    CHECK(canvas.Show(L"<div anchor=\"center\" size=\"10\"><div class=\"far\"></div></div>"
                      L"<style>.far { width: 2rem; height: 1rem; background: #00ff00; margin-left: calc(1e39px - 1e39px);"
                      L" border-radius: 1e999px }</style>"));
    CHECK(Where(canvas.Draw(), Green).count > 1000);
}
