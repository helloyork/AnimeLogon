// Holding the display on while the lock screen is shown (settings.h `keep_display_on`).
//
// A locked console goes dark on a timeout of its own (the power setting "console lock display off
// timeout", about a minute), which turning display sleep off in the power plan does not reach. A
// PowerRequestDisplayRequired request held by this process -- SYSTEM, in the console session, on
// WinSta0\Winlogon -- keeps the panel lit past it: measured by locking and waiting with and without
// the request, and with nothing held the panel went dark after 50 s.
//
// The request is held only while the screen is covered and not yet woken, and while the panel is on:
// a request cannot light a dark panel, so one held there would only hide when it is let go. After a
// wake Windows' own timeout governs the password screen again. Every route off the logon screen ends
// the appearance, which lets the request go; the process ending lets it go as well.
#pragma once

#include <windows.h>

#include "animelogon/settings.h"

namespace displayhold {

// Whether the display is to be held on now: `mode` as settings.ini says, `onBattery` whether the
// machine runs on its battery, `covering` whether the screen is covered, not woken, with the panel on.
inline bool Wanted(animelogon::KeepDisplayOn mode, bool onBattery, bool covering) {
    if (!covering) return false;
    switch (mode) {
    case animelogon::KeepDisplayOn::Always: return true;
    case animelogon::KeepDisplayOn::PluggedIn: return !onBattery;
    default: return false;
    }
}

// The request itself, one per appearance. Hold() is cheap when nothing changes, so it is called on
// every tick of the frame loop. A machine that refuses the request is logged once by the caller
// (Hold returns false), is not asked again for the rest of the appearance (Refused), and goes dark
// the way it always did.
class Request {
public:
    Request() = default;
    Request(const Request &) = delete;
    Request &operator=(const Request &) = delete;
    ~Request() { Hold(false); }

    // Takes or lets go of the request. False when it was wanted and Windows would not grant it.
    bool Hold(bool want) {
        if (want == (handle_ != INVALID_HANDLE_VALUE)) return true;
        if (!want) {
            PowerClearRequest(handle_, PowerRequestDisplayRequired);
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
            return true;
        }
        if (refused_) return false;
        REASON_CONTEXT reason{};
        reason.Version = POWER_REQUEST_CONTEXT_VERSION;
        reason.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
        // What `powercfg /requests` prints beside it: somebody reading that list is asking what holds
        // their screen on, so it names the program.
        reason.Reason.SimpleReasonString = const_cast<LPWSTR>(L"AnimeLogon: lock screen kept on");
        HANDLE h = PowerCreateRequest(&reason);
        if (h == INVALID_HANDLE_VALUE) {
            refused_ = true;
            return false;
        }
        if (!PowerSetRequest(h, PowerRequestDisplayRequired)) {
            CloseHandle(h);
            refused_ = true;
            return false;
        }
        handle_ = h;
        return true;
    }
    bool Holding() const { return handle_ != INVALID_HANDLE_VALUE; }
    bool Refused() const { return refused_; }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    bool refused_ = false;  // asked and refused during this appearance
};

}  // namespace displayhold
