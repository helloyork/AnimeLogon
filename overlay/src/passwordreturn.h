// Covering the password screen again after a wake that went nowhere (settings.h `password_return`).
//
// Once somebody wakes the lock screen, the overlay parks and Windows' password screen is left up
// until the session is used. Windows itself never goes back to a lock screen from there: AnimeLogon
// turns its lock screen off (NoLockScreen), so the password box stays until the panel goes dark.
// With `password_return` set, the parked overlay covers the screen again once nobody has given any
// input for that many seconds, exactly as a fresh lock would; the next key or click wakes it as
// before, and that key is withheld from the password box as any wake key is.
//
// It applies only to a wake in this process. An overlay started already dismissed -- after one that
// ended abnormally, or in a session that "Switch user" opened -- leaves Windows' screen up as it
// always has, so a crash on the password screen can never turn into a cover over somebody typing.
// Nor while a plugin's engine has the password screen: the engine decides when it goes back to its
// own idle picture (plugins.h), and the overlay covers again then.
//
// The key (settings.h `password_return_key`) covers the screen again at once. Somebody asks for it, so it
// does so after any dismissal: in an overlay started dismissed too, and over a plugin's engine, which stays
// beneath until the screen has come back whole (plugins.h Replace). It is a hotkey (RegisterHotKey), held
// only while the password screen is up after a dismissal: Windows tells the overlay of that one key, and the
// overlay sees nothing else that is typed there.
#pragma once

#include <cstdint>

namespace passwordreturn {

struct Input {
    int seconds = 0;              // `password_return`; 0 never
    bool woke = false;            // the dismissal was a wake in this process
    bool used = false;            // the session is in use: signed in and unlocked, or not on the logon desktop
    bool pluginHasScreen = false; // a plugin's engine took the password screen over at the wake
    uint32_t idleMs = 0;          // since the last input of any kind (GetLastInputInfo)
};

// Whether the key that covers the password screen again is to be held now. `down`: that key is down
// already -- the very press that woke the screen, say -- whose repeats are no new press; one already `held`
// stays so.
inline bool HoldKey(bool wanted, bool dismissed, bool used, bool goingDown, bool held, bool down) {
    return wanted && dismissed && !used && !goingDown && (held || !down);
}

// Whether the parked overlay is to cover the password screen again now.
inline bool Due(const Input &in) {
    if (in.seconds <= 0 || !in.woke || in.used || in.pluginHasScreen) return false;
    return in.idleMs >= (uint32_t)in.seconds * 1000u;
}

}  // namespace passwordreturn
