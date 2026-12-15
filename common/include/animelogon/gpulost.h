// Why a graphics device stopped working, for the logs. When Windows resets a graphics card -- some
// work on it took longer than Windows allows (a "TDR"), its driver failed, or it was updated or taken
// away -- every Direct3D device on that card stops, and the device's GetDeviceRemovedReason says how
// this one was caught up in it. A reset seen on the lock screen is then told apart in a user's logs:
// this device's own work hung the card, the card was reset over something else, or the driver went.
//
// Header-only and on Windows' own headers alone, so that the scene renderer, which runs sandboxed and
// links little, can say it too.
#pragma once

#include <windows.h>

#include <cwchar>
#include <string>

namespace animelogon::gpu {

// The name of a removed reason as Windows' headers spell it ("DXGI_ERROR_DEVICE_HUNG"); null for one
// this does not know.
inline const wchar_t *RemovedReasonName(HRESULT reason) {
    switch (reason) {
    case S_OK: return L"S_OK";
    case DXGI_ERROR_DEVICE_HUNG: return L"DXGI_ERROR_DEVICE_HUNG";
    case DXGI_ERROR_DEVICE_RESET: return L"DXGI_ERROR_DEVICE_RESET";
    case DXGI_ERROR_DEVICE_REMOVED: return L"DXGI_ERROR_DEVICE_REMOVED";
    case DXGI_ERROR_DRIVER_INTERNAL_ERROR: return L"DXGI_ERROR_DRIVER_INTERNAL_ERROR";
    case DXGI_ERROR_INVALID_CALL: return L"DXGI_ERROR_INVALID_CALL";
    case E_OUTOFMEMORY: return L"E_OUTOFMEMORY";
    default: return nullptr;
    }
}

// What that reason means, in a few words; null for one this does not know.
inline const wchar_t *RemovedReasonMeaning(HRESULT reason) {
    switch (reason) {
    case S_OK: return L"not removed";
    // Windows put the hang that made it reset the card down to this device's work.
    case DXGI_ERROR_DEVICE_HUNG: return L"the card stopped responding to this device's work and was reset";
    case DXGI_ERROR_DEVICE_RESET: return L"the card was reset over a faulty command";
    case DXGI_ERROR_DEVICE_REMOVED: return L"the card was taken away or disabled, or its driver updated or restarted";
    case DXGI_ERROR_DRIVER_INTERNAL_ERROR: return L"the card's driver failed";
    case DXGI_ERROR_INVALID_CALL: return L"the driver refused a call";
    case E_OUTOFMEMORY: return L"out of memory";
    default: return nullptr;
    }
}

// The name and code of a removed reason: "DXGI_ERROR_DEVICE_HUNG 0x887A0006", or the code alone.
inline std::wstring RemovedReasonCode(HRESULT reason) {
    wchar_t code[16];
    swprintf_s(code, L"0x%08X", (unsigned)reason);
    const wchar_t *name = RemovedReasonName(reason);
    return name ? std::wstring(name) + L" " + code : std::wstring(code);
}

// For a log line: "DXGI_ERROR_DEVICE_HUNG 0x887A0006 (the card stopped responding to this device's work
// and was reset)".
inline std::wstring RemovedReason(HRESULT reason) {
    const wchar_t *meaning = RemovedReasonMeaning(reason);
    return meaning ? RemovedReasonCode(reason) + L" (" + meaning + L")" : RemovedReasonCode(reason);
}

// The same, asked of a device: anything with GetDeviceRemovedReason (ID3D11Device, ID3D12Device).
template <class Device>
std::wstring RemovedReasonOf(Device *device) {
    return device ? RemovedReason(device->GetDeviceRemovedReason()) : std::wstring(L"no device");
}

}  // namespace animelogon::gpu
