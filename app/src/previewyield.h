// The settings app's previews giving way to other programs' sound, as the logon screen's music does
// (settings.ini video_audio_yield, animelogon/soundyield.h): the lock-screen preview's music, a web
// wallpaper's page and a plugin's program fall silent while another program makes sound on this
// person's default output, and come back a few seconds after it stops.
//
// Only while a preview plays sound (Want) does a thread look at the output's audio sessions, five times
// a second; it stops once nothing has wanted it for a while (Idle). The app's own sound -- this process
// and the processes it started, its WebView2 pages and a plugin's program among them -- is its own,
// never another program's.
#pragma once

#include <windows.h>

#include <memory>

#include "animelogon/soundyield.h"

class PreviewYield {
public:
    PreviewYield() = default;
    ~PreviewYield();
    PreviewYield(const PreviewYield &) = delete;
    PreviewYield &operator=(const PreviewYield &) = delete;

    // A preview plays sound now (`sounding`), or would: watch for the next few seconds.
    void Want(bool sounding = true);
    // How loud the previews' sound may be now, 0..1: falling to 0 over half a second while other
    // programs make sound, back to 1 over a second and a half once they have been quiet a while.
    float Level();
    // Whether they give way now.
    bool Yielding();
    // Whether a preview has played sound, or would have, within the last `ms` (Want).
    bool Wanted(ULONGLONG ms) const { return shared_ && GetTickCount64() - wanted_ < ms; }
    // Stops watching once nothing has wanted it for kIdleMs; from a timer.
    void Idle();

    static constexpr ULONGLONG kIdleMs = 3000;

private:
    struct Shared;
    void Advance();

    std::shared_ptr<Shared> shared_;
    soundyield::Rule rule_;
    uint64_t looksTaken_ = 0;
    bool sounding_ = false;
    ULONGLONG wanted_ = 0;  // when Want was last called
    float duck_ = 1.0f, from_ = 1.0f, to_ = 1.0f;
    ULONGLONG fadeAt_ = 0, fadeMs_ = 0;
};
