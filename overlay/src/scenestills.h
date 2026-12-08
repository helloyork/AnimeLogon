// A scene shows a still before its first frame, whenever it cannot be drawn, on the other displays
// after a wake, and in the sign-in background baked from it (bake.h). A scene's still.bmp is drawn
// at import with the scene's default settings, so for a theme that gives them values the overlay
// draws another with them: the same size as still.bmp, at the same moment of the scene, at the
// highest quality, in the sandboxed renderer like any frame of the scene. It is kept in the library
// (wallpaper.h SceneStillPath), where the plan takes it in place of still.bmp (plan.h). For a theme with
// components between the scene's layers it draws the still once more, in pieces (SceneStillParts), for them
// to lie between until the scene moves.
//
// Stills are drawn while the person at the console uses their desktop, like the bake that waits for
// them, and a lock stops one: the lock's own scene comes first, and the still is drawn afresh the
// next time the desktop is in use. None is begun while the display is dark (stillpace.h Display).
#pragma once

#include <windows.h>
#include <d3d11.h>

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "plan.h"
#include "stillpace.h"

namespace animelogon::scene {
class Host;
}

// The first wallpaper in `plan` whose own still is wanted and is not drawn, leaving out those whose
// still could not be drawn (`failed`, by ownStill); null if there is none. After those, the first whose still
// is wanted in pieces (`failed` by the first of them), and then `*parts` is set.
const plan::Wallpaper *StillToDraw(const plan::Plan &plan, const std::set<std::wstring> &failed, bool *parts = nullptr);

// A theme keeps one still in the library, and that in pieces: deletes its others, given the one just written
// and those to keep beside it.
void KeepOnlyStill(const std::wstring &path, const std::vector<std::wstring> &also = {});

class SceneStills {
public:
    SceneStills();
    ~SceneStills();
    SceneStills(const SceneStills &) = delete;
    SceneStills &operator=(const SceneStills &) = delete;

    // Starts drawing the first still `plan` wants, unless it is being drawn already. True while a
    // still is wanted and being drawn, so that the bake waits for it; false when every one there is,
    // or could not be drawn, and the plan shows still.bmp in its place.
    bool Want(const plan::Plan &plan, ID3D11Device *device);
    // Moves the drawing on. Without `allowed` (a lock, the desktop left) it stops. True when a still
    // has just been written, so that the background can be baked from it at once.
    bool Tick(bool allowed);

private:
    void Fail(const std::wstring &why);

    std::unique_ptr<animelogon::scene::Host> host_;
    std::wstring path_, id_;
    std::vector<std::wstring> parts_;  // what is being drawn is these, the first of them `path_`
    std::vector<std::wstring> keep_;   // the theme's other stills that stay
    ULONGLONG started_ = 0;
    std::set<std::wstring> failed_;
    stillpace::Pace pace_;
    bool pruned_ = false;
};
