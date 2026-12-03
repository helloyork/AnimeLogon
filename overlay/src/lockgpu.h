// The graphics card the lock screen draws on (animelogon/gpu.h), and with it every scene and web
// wallpaper it starts: the card `render_gpu` names, else the one Windows' graphics settings give
// AnimeLogon for the person signed in at the console. With nobody signed in, the start-up screen
// follows those settings as they stood for the last person who was, remembered in the data folder.
#pragma once

#include <windows.h>

#include <dxgi1_6.h>
#include <wrl/client.h>

#include <string>

#include "animelogon/gpu.h"

namespace lockgpu {

struct Pick {
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;  // null: Windows' default card
    LUID luid{};                                    // the card asked for; zero for Windows' default
    std::wstring why;                               // which card and why, for the log
};

// The card to draw on now; `choice` is settings.ini's `render_gpu`.
Pick Now(const std::wstring &choice);

bool SameCard(const LUID &a, const LUID &b);

// Notices, while the screen is parked, that the card to draw on is no longer the one the device was
// made on: settings.ini changed `render_gpu`, or another person signed in, or the person changed
// Windows' graphics settings. Cheap enough for every turn of the parked wait: settings.ini is read
// again only when it changed, and the cards are listed only when something they depend on did.
class Watch {
public:
    // True when the card Now would give is not `asked` (Pick::luid of the device in use); `why`
    // then says which it is.
    bool Changed(const LUID &asked, std::wstring *why);

private:
    FILETIME settingsAt_{};
    std::wstring choice_;
    std::wstring sid_;
    animelogon::gpu::Preference preference_ = animelogon::gpu::Preference::None;
    bool read_ = false;
};

}  // namespace lockgpu
