// The logon screen's component layer under its budget (overlay/src/componentlayer.h): whether its
// instances have a spectrum, which the overlay's frame loop asks after each Tick to know when to start
// listening to the output device; and what the photos its frames show cost it.
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cmath>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/text.h"
#include "animelogon/tilt.h"
#include "check.h"
#include "componentlayer.h"

using namespace animelogon;
using Microsoft::WRL::ComPtr;

namespace {

const RegionalFormat kUs{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};

std::shared_ptr<const alc::Component> Compile(const std::wstring &text) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(text), c.get(), &why)) {
        std::printf("  %ls\n", why.c_str());
        return nullptr;
    }
    return c;
}

data::Snapshot Battery(int percent) {
    data::Snapshot s;
    s.battery.state = data::BatteryState::Discharging;
    s.battery.percent = percent;
    return s;
}

// A layer on a device of its own, kept to the logon screen's budget, with `markup` placed once.
struct Layer {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComponentLayer layer;

    bool Open(const std::wstring &markup) {
        for (D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
            if (SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                            device.ReleaseAndGetAddressOf(), nullptr, context.ReleaseAndGetAddressOf())))
                break;
        if (!device || !layer.Init(device.Get())) return false;
        layer.LimitWork();
        const auto component = Compile(L"<meta format=\"2\" name=\"T\"/>" + markup);
        if (!component) return false;
        size_t index = 0;
        return layer.Add(std::make_shared<const alc::Instance>(component, std::map<std::wstring, std::wstring>{}), ClockStyle{}, kUs,
                         &index, L"0000000000000abc");
    }
};

}  // namespace

// Under the budget an instance is first evaluated by a Tick, not when it is added: its spectrum is
// known from the first Tick on, which is when the screen starts listening to what plays.
TEST(ComponentLayerHasAFormat2SpectrumFromItsFirstTick) {
    Layer l;
    CHECK(l.Open(L"<div anchor=\"bottom\" size=\"10\"><spectrum bands=\"16\"/></div>"));
    l.layer.Tick();
    CHECK(l.layer.Listens());
}

// A theme gives way to another while the screen is up: its instances are let go of, spectrum and all, the
// others keep their places and their state, and those that come are evaluated at the next Tick, from the
// data the layer has.
TEST(ComponentLayerLetsGoOfInstancesAndTakesOthersIn) {
    Layer l;
    CHECK(l.Open(L"<div anchor=\"bottom\" size=\"10\"><spectrum bands=\"16\"/></div>"));
    const auto words = Compile(L"<meta format=\"2\" name=\"W\"/><div anchor=\"center\" size=\"10\"><p>{Battery.percent}</p></div>");
    CHECK(words);
    if (!words) return;
    const auto add = [&](size_t *index) {
        return l.layer.Add(std::make_shared<const alc::Instance>(words, std::map<std::wstring, std::wstring>{}), ClockStyle{}, kUs, index,
                           L"0000000000000def");
    };
    size_t stays = 0, comes = 0;
    CHECK(add(&stays) && stays == 1);
    l.layer.SetData(Battery(20));
    CHECK(l.layer.Unseen({0, 1}));
    l.layer.Tick();
    CHECK(l.layer.Listens() && !l.layer.Unseen({0, 1}));
    l.layer.Retire({0});
    CHECK(!l.layer.Listens() && l.layer.size() == 2);
    CHECK(l.layer.DescribeRates().find(L"hidden") == std::wstring::npos);
    CHECK(add(&comes) && comes == 2);
    CHECK(l.layer.Unseen({1, 2}) && !l.layer.Unseen({0, 1}));
    l.layer.Tick();
    CHECK(!l.layer.Unseen({0, 1, 2}));
    // What is meant for one that left reaches nothing.
    l.layer.SetPending(0, {L"e1"});
    l.layer.SetScript(0, expr::Value());
    l.layer.Tick();
    CHECK(l.layer.size() == 3);
}

// A spectrum the markup shows by what it reads comes only once that does, at a later Tick: the screen
// asks after every Tick until one has come.
TEST(ComponentLayerHasASpectrumOnceWhatShowsItComes) {
    Layer l;
    CHECK(l.Open(L"<div anchor=\"bottom\" size=\"10\"><p>{Battery.percent}</p>{#if Battery.percent > 50}<spectrum bands=\"16\"/>{/if}</div>"));
    l.layer.SetData(Battery(20));
    l.layer.Tick();
    CHECK(!l.layer.Listens());
    l.layer.SetData(Battery(80));
    l.layer.Tick();
    CHECK(l.layer.Listens());
}

namespace {

// A photo frame: the photo, cut to fill a 2em square in the middle of the screen, as the built-in
// frame shows one.
const wchar_t *const kFrame = LR"(<settings><picture id="photo" label="Photo"/></settings>
<div anchor="center" size="20">{#if Settings.photo}<img src={Settings.photo} style="width: 2em; height: 2em; object-fit: cover"/>{/if}</div>)";

// The same photo as a CSS background filling the same square.
const wchar_t *const kBackground = LR"(<settings><picture id="photo" label="Photo"/></settings>
<div anchor="center" size="20"><p style="width: 2em; height: 2em; background: url({Settings.photo}) center / cover"></p></div>)";

// A photo `w` x `h` as the library gives it: its left half red, its right half blue.
data::Picture HalvedPhoto(int w, int h) {
    auto pixels = std::make_shared<std::vector<uint8_t>>((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t *p = pixels->data() + ((size_t)y * w + x) * 4;
            const bool red = x < w / 2;
            p[0] = red ? 0 : 255, p[1] = 0, p[2] = red ? 255 : 0, p[3] = 255;
        }
    data::Picture picture;
    picture.width = w;
    picture.height = h;
    picture.id = data::PictureId(w, h, pixels->data(), pixels->size());
    picture.bgra = std::move(pixels);
    return picture;
}

// A window's back buffer `w` x `h` on `device`, black; the red and blue pixels drawn on it.
struct Window {
    UINT w = 0, h = 0;
    ComPtr<ID3D11Texture2D> texture, staging;
    ComPtr<IDXGISurface> surface;

    bool Open(ID3D11Device *device, UINT width, UINT height) {
        w = width, h = height;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w, desc.Height = h, desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        const std::vector<uint8_t> black((size_t)w * h * 4, 0);
        const D3D11_SUBRESOURCE_DATA init{black.data(), w * 4, 0};
        if (FAILED(device->CreateTexture2D(&desc, &init, &texture)) || FAILED(texture.As(&surface))) return false;
        desc.BindFlags = 0, desc.Usage = D3D11_USAGE_STAGING, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging));
    }
    void Count(ID3D11DeviceContext *context, int *red, int *blue) {
        *red = *blue = 0;
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return;
        for (UINT y = 0; y < h; ++y) {
            const uint8_t *row = (const uint8_t *)map.pData + (size_t)y * map.RowPitch;
            for (UINT x = 0; x < w; ++x) {
                const uint8_t *px = row + (size_t)x * 4;
                *red += px[2] > 200 && px[1] < 40 && px[0] < 40;
                *blue += px[0] > 200 && px[1] < 40 && px[2] < 40;
            }
        }
        context->Unmap(staging.Get(), 0);
    }
};

// A layer as the logon screen's, with `frames` frames of the photo `id` placed, its photos read by
// `loader`.
struct PhotoLayer {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComponentLayer layer;
    std::vector<size_t> placed;

    bool Open(ComponentLayer::ChosenLoader loader, const std::wstring &id, int frames, const wchar_t *markup = kFrame) {
        for (D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
            if (SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                            device.ReleaseAndGetAddressOf(), nullptr, context.ReleaseAndGetAddressOf())))
                break;
        if (!device || !layer.Init(device.Get())) return false;
        layer.LimitWork();
        layer.SetChosenLoader(std::move(loader));
        const auto component = Compile(L"<meta format=\"2\" name=\"Frame\"/>" + std::wstring(markup));
        if (!component) return false;
        for (int i = 0; i < frames; ++i) {
            size_t index = 0;
            if (!layer.Add(std::make_shared<const alc::Instance>(component, std::map<std::wstring, std::wstring>{{L"photo", id}}),
                           ClockStyle{}, kUs, &index, L"0000000000000def"))
                return false;
            placed.push_back(index);
        }
        return true;
    }
    // Draws them on a window `w` x `h` (slot `slot`); its red and blue pixels.
    bool Draw(size_t slot, UINT w, UINT h, int *red, int *blue) {
        Window window;
        if (!window.Open(device.Get(), w, h) || !layer.Draw(window.surface.Get(), w, h, slot, placed)) return false;
        window.Count(context.Get(), red, blue);
        return true;
    }
};

}  // namespace

// A button of a tilted panel is pressed where it is seen: at the ends of its wide plate, which its tilt brings
// nearer on the left and takes away on the right, and not past them.
TEST(ComponentLayerFindsATiltedPanelsButtonWhereItIsSeen) {
    Layer l;
    CHECK(l.Open(L"<div anchor=\"center\" size=\"20\" rotate-y=\"60\" perspective=\"2\"><button on:click={Screen.wake()}>"
                 L"<div style=\"width: 6em; height: 1em; background: #FF0000\"></div></button></div>"));
    l.layer.Tick();
    Window window;
    CHECK(window.Open(l.device.Get(), 1280, 720) && l.layer.Draw(window.surface.Get(), 1280, 720, 0, {0}));
    // As tilt.h says it: an em of 144 pixels, the eye 12 em away, twice as near for its perspective.
    const animelogon::tilt::Projection seen =
        animelogon::tilt::Of(0, 60, 2, 144, {640, 360}, {640, 360}, {640 - 432, 360 - 72, 640 + 432, 360 + 72}).On();
    const auto at = [&](double x, double y) {
        const animelogon::tilt::Point p = seen.At(640 + x * 432, 360 + y * 72);
        return l.layer.HitTest(0, (float)p.x, (float)p.y, {0});
    };
    for (const double x : {-0.97, 0.0, 0.97})
        for (const double y : {-0.9, 0.9}) CHECK(at(x, y) && at(x, y)->button.action == L"wake");
    CHECK(!at(-1.05, 0) && !at(1.05, 0) && !at(-0.97, 1.2) && !at(0.97, -1.2));
}

// A photo on the logon screen costs about the bitmap it is drawn from: one bitmap for every frame
// showing it, with the pixels it is drawn with rather than all of the photo's, and none of the
// photo's own pixels kept once that is made. Drawn larger later (a display of another size), it is
// read again and made larger, once.
TEST(APhotoOnTheLogonScreenKeepsOnlyTheBitmapItIsDrawnWith) {
    const std::wstring id(64, L'a');
    int reads = 0;
    auto loader = [&](const std::wstring &which, data::Picture *out, std::wstring *) {
        ++reads;
        if (which != id) return false;
        *out = HalvedPhoto(1600, 1200);
        return true;
    };
    PhotoLayer l;
    CHECK(l.Open(loader, id, 3));
    if (l.placed.size() != 3) return;
    const SharedPictures *shared = l.layer.Pictures();
    const size_t whole = (size_t)1600 * 1200 * 4;
    CHECK(reads == 1 && shared->KeptBytes() == whole && shared->Count() == 0);

    // 640 x 360: the frame is 144 pixels square, the photo 192 x 144 in it (cut at its sides), its
    // halves 72 pixels wide each in the frame.
    l.layer.Tick();
    int red = 0, blue = 0;
    CHECK(l.Draw(0, 640, 360, &red, &blue));
    const float half = 72.0f * 144.0f;
    CHECK(std::abs(red - half) < 400.0f && std::abs(blue - half) < 400.0f);
    CHECK(shared->Count() == 1);
    // As many pixels as it is drawn with, and some room: far fewer than the photo's.
    const size_t drawn = (size_t)192 * 144 * 4;
    CHECK(shared->BitmapBytes() >= drawn && shared->BitmapBytes() <= drawn * 3 && shared->BitmapBytes() * 20 < whole);
    // The pixels go at the next Tick, once every display has drawn.
    CHECK(shared->KeptBytes() == whole);
    l.layer.Tick();
    CHECK(shared->KeptBytes() == 0 && reads == 1);

    // Drawn again as large, nothing is read again.
    CHECK(l.Draw(0, 640, 360, &red, &blue));
    CHECK(std::abs(red - half) < 400.0f && std::abs(blue - half) < 400.0f && reads == 1);

    // On a display three times as large, the frame is 432 pixels square: the photo is read again,
    // once, and drawn sharp from a larger bitmap; its pixels are not kept after.
    const size_t before = shared->BitmapBytes();
    CHECK(l.Draw(1, 1920, 1080, &red, &blue));
    const float larger = 216.0f * 432.0f;
    CHECK(std::abs(red - larger) < 1200.0f && std::abs(blue - larger) < 1200.0f);
    CHECK(reads == 2 && shared->Count() == 1 && shared->BitmapBytes() > before && shared->BitmapBytes() * 2 < whole);
    l.layer.Tick();
    CHECK(shared->KeptBytes() == 0);
    CHECK(l.Draw(0, 640, 360, &red, &blue) && l.Draw(1, 1920, 1080, &red, &blue));
    CHECK(reads == 2 && std::abs(red - larger) < 1200.0f);
}

// A photo that can't be read again for a larger bitmap -- gone from the library, or no memory for it
// -- is drawn from the smaller one it has rather than not at all, and the screen goes on; one that
// can't be read in the first place is not shown.
TEST(APhotoThatCannotBeReadAgainIsDrawnFromTheBitmapItHas) {
    const std::wstring id(64, L'b');
    for (int how = 0; how < 2; ++how) {
        int reads = 0;
        auto loader = [&](const std::wstring &, data::Picture *out, std::wstring *why) {
            if (++reads == 1) {
                *out = HalvedPhoto(1600, 1200);
                return true;
            }
            if (how == 1) throw std::bad_alloc();
            *why = L"gone";
            return false;
        };
        PhotoLayer l;
        CHECK(l.Open(loader, id, 1));
        if (l.placed.empty()) return;
        l.layer.Tick();
        int red = 0, blue = 0;
        CHECK(l.Draw(0, 640, 360, &red, &blue));
        l.layer.Tick();
        const size_t first = l.layer.Pictures()->BitmapBytes();
        CHECK(first > 0 && l.layer.Pictures()->KeptBytes() == 0);
        CHECK(l.Draw(1, 1920, 1080, &red, &blue));
        const float larger = 216.0f * 432.0f;
        CHECK(reads == 2 && std::abs(red - larger) < 2000.0f && std::abs(blue - larger) < 2000.0f);
        CHECK(l.layer.Pictures()->BitmapBytes() == first);
    }
    // Without the memory to read it at all, the frame shows nothing.
    auto none = [](const std::wstring &, data::Picture *, std::wstring *) -> bool { throw std::bad_alloc(); };
    PhotoLayer l;
    CHECK(l.Open(none, id, 1));
    l.layer.Tick();
    int red = 0, blue = 0;
    CHECK(l.Draw(0, 640, 360, &red, &blue) && red == 0 && blue == 0 && l.layer.Pictures()->Count() == 0);
}

// A photo drawn as a CSS background on the logon screen is made only as large as it is drawn too, and
// still fills its box as the layer says: its halves 72 pixels wide each in the 144-pixel square.
TEST(APhotoAsABackgroundOnTheLogonScreenIsMadeAsLargeAsItIsDrawn) {
    const std::wstring id(64, L'c');
    auto loader = [&](const std::wstring &, data::Picture *out, std::wstring *) {
        *out = HalvedPhoto(1600, 1200);
        return true;
    };
    PhotoLayer l;
    CHECK(l.Open(loader, id, 2, kBackground));
    if (l.placed.size() != 2) return;
    l.layer.Tick();
    int red = 0, blue = 0;
    CHECK(l.Draw(0, 640, 360, &red, &blue));
    const float half = 72.0f * 144.0f;
    CHECK(std::abs(red - half) < 400.0f && std::abs(blue - half) < 400.0f);
    const SharedPictures *shared = l.layer.Pictures();
    const size_t drawn = (size_t)192 * 144 * 4;
    CHECK(shared->Count() == 1 && shared->BitmapBytes() >= drawn && shared->BitmapBytes() <= drawn * 3);
    l.layer.Tick();
    CHECK(shared->KeptBytes() == 0);
    CHECK(l.Draw(0, 640, 360, &red, &blue) && std::abs(red - half) < 400.0f && std::abs(blue - half) < 400.0f);
}
