// A scene shows a still before its first frame, whenever it cannot be drawn, on the other displays
// after a wake, and in the sign-in background baked from it (bake.h). A scene's still.bmp is drawn
// at import with the scene's default settings, so for a theme that gives them values the overlay
// draws another with them: the same size as still.bmp, at the same moment of the scene, at the
// highest quality, in the sandboxed renderer like any frame of the scene. It is kept in the library
// (wallpaper.h SceneStillPath), where the plan takes it in place of still.bmp (plan.h). For a theme with
// components between the scene's layers it draws the still once more, in pieces (SceneStillParts), for them
// to lie between until the scene moves.
//
// A scene that follows the time of day, the date or the battery has another still besides: the scene as it looks now
// (plan.h Wallpaper::momentStill), which is what stands in for it. The first one is drawn here, and so are those that
// come after where no renderer is kept for the scene; otherwise momentstills.h keeps it.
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

#include "animelogon/scenegraph.h"
#include "plan.h"
#include "stillpace.h"

namespace animelogon::scene {
class Host;
}

// Which of a scene's stills: the one that stands in for the scene as it looks now (plan::Wallpaper::momentStill), the one
// with its theme's values (ownStill), or what stands in for the scene, in pieces (stillParts).
enum class StillKind { Moment, Own, Parts };
// The inputs a still of a scene is drawn at as it looks now, at the moment of the scene its author chose (`still`): the
// local time and date and the battery. Nothing plays and nothing is heard, as when a lock begins.
animelogon::scenegraph::Inputs StillNow(double still);

// The first wallpaper in `plan` one of whose stills is wanted and not there, and which (`kind`), leaving out those that
// could not be drawn (`failed`, by path; pieces by the first of them); null if there is none. First those as the scenes
// look now, then those with a theme's values, then those in pieces, which are passed over without `kind`. One of
// `stale` counts as not there.
const plan::Wallpaper *StillToDraw(const plan::Plan &plan, const std::set<std::wstring> &failed, StillKind *kind = nullptr,
                                   const std::set<std::wstring> &stale = {});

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
    // or could not be drawn, and the plan shows still.bmp in its place. `stale`: those to be drawn again.
    bool Want(const plan::Plan &plan, ID3D11Device *device, const std::set<std::wstring> &stale = {});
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
