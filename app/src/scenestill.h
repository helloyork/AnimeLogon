// A scene drawn once, at the moment its still is of, in as many pieces as asked for (scenepieces.h): for what
// shows it without moving, as a theme's cover does, and a scene in which nothing moves as it is built. Each
// call starts the isolated renderer and waits for it: for a thread other than the window's.
#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "animelogon/scenedraft.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenepieces.h"
#include "animelogon/scenestage.h"

namespace app::scenestill {

// The frame, opaque, and what belongs over it, the lowest first.
struct Still {
    int width = 0, height = 0;
    std::vector<uint8_t> back;
    std::vector<animelogon::scene::PiecePixels> pieces;
};

// A project's scene. `pieces` are the ids of the layers the pieces begin with, from the bottom: any number of
// them, as the renderer is asked again for those it has no room for. False with the reason, which is empty
// when it was cancelled.
bool Draw(const animelogon::scenedraft::State &scene, const animelogon::scenedraft::Source &pixels, int width, int height,
          const animelogon::scenegraph::Framing &framing, const std::vector<std::wstring> &pieces, const std::atomic<bool> &cancel, Still *out,
          std::wstring *why);
// A scene installed in `directory`, with `values` for its settings, as its still.bmp is drawn: the whole canvas, as
// large as said, or fitted to that size as `framing` says. At most scene::PiecesFor that size.
bool Draw(const std::wstring &directory, const animelogon::scenegraph::Values &values, int width, int height,
          const std::vector<std::wstring> &pieces, const std::atomic<bool> &cancel, Still *out, std::wstring *why,
          const animelogon::scenegraph::Framing &framing = {});

// Whether a picture can stand for the scene: nothing in it moves, whoever uses it can set nothing, and it
// neither looks at anything outside it nor places anything by the display.
bool IsPicture(const animelogon::scenegraph::Document &document);

}  // namespace app::scenestill
