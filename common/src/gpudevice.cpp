// Apart from gpu.cpp, which programs that never draw use for settings.ini's `render_gpu`: only what
// draws is linked to Direct3D.
#include <windows.h>

#include <d3d11.h>

#include "animelogon/gpu.h"

using Microsoft::WRL::ComPtr;

namespace animelogon::gpu {

HRESULT DeviceForThisPerson(bool software, ID3D11Device **device, ID3D11DeviceContext **context) {
    *device = nullptr;
    if (context) *context = nullptr;
    const ComPtr<IDXGIAdapter1> card = ForThisPerson();
    HRESULT hr = E_FAIL;
    const auto make = [&](IDXGIAdapter *adapter, D3D_DRIVER_TYPE type) {
        hr = D3D11CreateDevice(adapter, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, device,
                               nullptr, context);
        return SUCCEEDED(hr);
    };
    // A device made on a named card takes the driver type `unknown`.
    if (card && make(card.Get(), D3D_DRIVER_TYPE_UNKNOWN)) return hr;
    if (make(nullptr, D3D_DRIVER_TYPE_HARDWARE)) return hr;
    if (software) make(nullptr, D3D_DRIVER_TYPE_WARP);
    return hr;
}

}  // namespace animelogon::gpu
