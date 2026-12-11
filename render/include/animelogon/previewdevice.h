// What components' previews draw on: a Direct3D device with Direct2D on it, on the graphics card the
// lock screen draws on for the person running this program (gpu.h). Each thread has one, shared by
// all that draw there for as long as any of them holds it. Making a device takes about a tenth of a
// second, more where the card has to be woken for it, and a theme's page draws every panel that moves
// with a preview of its own: one device each stalled the window as they came and went.
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <memory>

namespace animelogon {

struct PreviewDevice {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<ID2D1Factory1> factory;
    Microsoft::WRL::ComPtr<ID2D1Device> d2d;

    // Nothing can be drawn on it any more (its card went away or was reset), or the card was to be
    // chosen again since it was made (ChooseCardAgain): whoever holds it lets go of it, with all they
    // made on it, and asks for another. The first time it is found lost, the log says why (gpulost.h).
    bool Stale() const;

    long chosen = 0;  // how often the card had been chosen again when it was made
    mutable std::atomic<bool> told{false};  // its loss has been logged
};

// This thread's device, made when nobody here holds one or the one held is stale; WARP's where there
// is no graphics card. Null when there is no Direct3D or Direct2D at all.
std::shared_ptr<PreviewDevice> SharedPreviewDevice();
// A device as SharedPreviewDevice makes one, made on whatever thread calls this, for another thread to take
// (AdoptPreviewDevice); null when there is none to be had.
std::shared_ptr<PreviewDevice> MakePreviewDevice();
// `device`, made elsewhere, is this thread's from now on (SharedPreviewDevice gives it) for as long as anybody holds
// it and it is not stale: a window's thread is then not held while a device is made, which may take a third of a
// second. Only this thread draws with it from then on.
void AdoptPreviewDevice(const std::shared_ptr<PreviewDevice> &device);

// Another card was chosen (settings.ini's `render_gpu`): every device made before is stale.
void ChooseCardAgain();

}  // namespace animelogon
