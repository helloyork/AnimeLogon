// A web wallpaper shows a still before its page comes in, whenever its page cannot run, on the other
// displays after a wake, and in the sign-in background baked from it (bake.h). Its still.bmp is the
// page the import drew with its properties as they come, so for a theme that gives them values the
// overlay draws another with them, as the import drew still.bmp: in the sandbox at still.bmp's size,
// the first frame with something on it given a few seconds to settle (web::Sight). It is kept in the
// library (wallpaper.h WebStillPath), where the plan takes it in place of still.bmp (plan.h).
//
// Stills are drawn while the person at the console uses their desktop, as a scene's are, and a lock
// stops one: it is drawn afresh the next time the desktop is in use. None is begun while the display
// is dark (stillpace.h Display).
#pragma once

#include <windows.h>
#include <d3d11.h>

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "animelogon/webhost.h"
#include "plan.h"
#include "stillpace.h"

class WebStills {
public:
    static constexpr ULONGLONG kGiveUpMs = 15000;  // then the last frame it drew, or still.bmp

    WebStills();
    ~WebStills();
    WebStills(const WebStills &) = delete;
    WebStills &operator=(const WebStills &) = delete;

    // Starts drawing the first still `plan` wants, unless it is being drawn already. True while a
    // still is wanted and being drawn, so that the bake waits for it; false when every one there is,
    // or could not be drawn, and the plan shows still.bmp in its place.
    bool Want(const plan::Plan &plan, ID3D11Device *device);
    // Moves the drawing on. Without `allowed` (a lock, the desktop left) it stops. True when a still
    // has just been written, so that the background can be baked from it at once.
    bool Tick(bool allowed);

private:
    void Stop();
    void Fail(const std::wstring &why);

    std::unique_ptr<animelogon::web::Host> host_;
    animelogon::web::Sight sight_;
    std::vector<uint8_t> latest_;
    std::wstring path_, id_;
    ULONGLONG started_ = 0;
    std::set<std::wstring> failed_;
    stillpace::Pace pace_;
};
