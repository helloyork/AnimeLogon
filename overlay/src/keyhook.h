// The low-level keyboard hook that withholds the wake key (see wake.h). It runs on its own
// thread, which does nothing but pump messages, so it answers within the system's hook
// timeout even while the render thread is busy. It is installed only while the video is up
// or about to come back, and removed otherwise.
//
// Privacy: it withholds at most one key per screen -- the one that wakes it -- and one press of a
// key a component on the screen takes (<keys>), which goes to the component instead: only the
// keys components name are looked at for that, and one press in all each time the screen comes
// up. Every other key passes straight to Windows untouched. Withheld keys are counted, never
// recorded by identity.
#pragma once

#include <windows.h>

#include <atomic>

#include "wake.h"

namespace keyhook {

// Posted to the notify window when a withheld key wakes the screen.
constexpr UINT kWakeMessage = WM_APP + 1;
// Posted to the notify window when a key press goes to a component; wParam is the key.
constexpr UINT kTakeMessage = WM_APP + 2;

struct Shared {
    std::atomic<bool> armed{false};      // the video is up and nobody has woken it yet
    std::atomic<bool> displayOff{false};
    std::atomic<HWND> notify{nullptr};
    std::atomic<long> withheld{0};       // counted, never named
    // The key whose press went to a component on this screen, and when it was let go (the hook's
    // tick count; 0 while it is down): raw input must not take that press for a wake
    // (wake::OfGivenKey).
    std::atomic<DWORD> given{0}, givenUp{0};
};

Shared &State();

bool Install();
void Uninstall();
bool Installed();

// A new screen: the one key is not spent yet, nor the one press a component may take.
void ResetLatch();
// The keys the components on the screen take (none: every key as if no component were there).
void Subscribe(const wake::KeySet &keys);
// The panel went dark: the next key lights it rather than waking.
void DarkenLatch();

}  // namespace keyhook
