// The logon screen's component layer under its budget (overlay/src/componentlayer.h): whether its
// instances have a spectrum, which the overlay's frame loop asks after each Tick to know when to start
// listening to the output device.
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <map>
#include <memory>
#include <string>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/text.h"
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
