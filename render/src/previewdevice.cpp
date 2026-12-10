#include "animelogon/previewdevice.h"

#include <atomic>

#include "animelogon/gpu.h"

using Microsoft::WRL::ComPtr;

namespace animelogon {
namespace {

std::atomic<long> g_chosen{0};

// This thread's device, while anybody holds it.
thread_local std::weak_ptr<PreviewDevice> t_held;

}  // namespace

bool PreviewDevice::Stale() const { return chosen != g_chosen.load() || device->GetDeviceRemovedReason() != S_OK; }

std::shared_ptr<PreviewDevice> SharedPreviewDevice() {
    if (std::shared_ptr<PreviewDevice> made = t_held.lock(); made && !made->Stale()) return made;
    std::shared_ptr<PreviewDevice> made = MakePreviewDevice();
    if (made) t_held = made;
    return made;
}

void AdoptPreviewDevice(const std::shared_ptr<PreviewDevice> &device) {
    if (device && !device->Stale()) t_held = device;
}

std::shared_ptr<PreviewDevice> MakePreviewDevice() {
    auto made = std::make_shared<PreviewDevice>();
    // Read before the card is: one chosen meanwhile leaves this device stale rather than
    // used on the old one.
    made->chosen = g_chosen.load();
    ComPtr<IDXGIDevice> dxgi;
    const D2D1_FACTORY_OPTIONS options{};
    if (FAILED(gpu::DeviceForThisPerson(true, &made->device, &made->context)) || FAILED(made->device.As(&dxgi)) ||
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                                 reinterpret_cast<void **>(made->factory.GetAddressOf()))) ||
        FAILED(made->factory->CreateDevice(dxgi.Get(), &made->d2d)))
        return nullptr;
    return made;
}

void ChooseCardAgain() { ++g_chosen; }

}  // namespace animelogon
