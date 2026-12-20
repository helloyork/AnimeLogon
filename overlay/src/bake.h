// The sign-in background follows the wallpaper of the primary display's theme -- the one the
// logon screen shows now, which the theme list may have moved to (rotation.h): the first frame of a
// video, an image's own pixels, each laid out as the display shows it, or for the built-in
// wallpaper the very background the installer writes; each at the theme's brightness and blur, the
// built-in one drawn afresh when either is asked for. It is baked while the session at the console
// is in use, and only when the result would differ: into background.png, the still the logon
// screen covers itself with first, and into a picture of its own for the signed-in person's agent
// to make their lock screen picture, which Windows draws behind its credential screen (signin.h).
// A theme whose wallpaper is "none" leaves the background as it is. The still of a scene that follows the time
// of day is drawn over as that moves on (momentstills.h), and the background is baked from it each time.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "animelogon/settings.h"
#include "plan.h"

namespace bake {

// Bakes and writes the background if the settings now call for a different one. Returns
// true if it wrote. With `preview`, writes the image there instead, unconditionally.
bool Refresh(const std::wstring &preview = {});
// The same for a primary display that has been planned already. Either on any thread with COM; a second waits for the first.
bool Of(const plan::Display &primary, const std::wstring &preview = {});

// The first frame of `video` as the display `rect` shows it, fitted to `canvas` by `fit` around
// `focus`, at the display's size: what the background would be if that display were the primary.
// B G R, 3 bytes a pixel, rows top to bottom. The caller has found the file administrators-only.
bool FirstFrameOn(const std::wstring &video, const RECT &canvas, const RECT &rect, animelogon::Scaling fit,
                  std::vector<uint8_t> *bgr, animelogon::Focus focus = {});

}  // namespace bake
