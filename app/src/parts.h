// A wallpaper in parts, for components to lie between its layers (layers.h): where a theme's is divided, and the
// arithmetic the settings app's pictures place, darken and blur the parts with, so that they show what the logon
// screen does.
#pragma once

#include <windows.h>

#include <cstddef>
#include <string>
#include <vector>

#include "animelogon/files.h"
#include "animelogon/placement.h"
#include "animelogon/pluginpreview.h"
#include "animelogon/scenepieces.h"
#include "animelogon/settings.h"
#include "animelogon/skinpreview.h"
#include "animelogon/theme.h"

#include "wall.h"

namespace app {

class Library;

// The piece of a plugin's picture that stands for a layer and those over it up to the next piece: where channel `of` of
// the picture's cover (pluginipc.h Command::layerCount) covers it, past what `above`, the next piece's, does; -1 for
// the topmost.
struct Covering {
    int of = 0, above = -1;
};

// Where a theme's wallpaper is divided. Hiding a component changes nothing of it.
struct Division {
    struct Cut {
        std::wstring layer;             // the one the piece begins with
        size_t over = 0;                // how many of the theme's components lie under it, the hidden ones too
        std::vector<std::wstring> own;  // layers by themselves: the files of those in the piece, by library id
        int channel = -1;               // a plugin's layer: the channel of its picture's cover that is its own
    };
    std::vector<Cut> cuts;  // from the bottom
    bool scene = false;     // the pieces are its renderer's, rather than kept in files
    bool plugin = false;    // its engine's picture, whose cover says how far each layer covers it (pluginipc.h)

    bool any() const { return !cuts.empty(); }
    // How many of the pieces lie under the theme's component `n`.
    size_t LevelOf(size_t n) const;
    // What the pieces are asked for by (scene::Inputs::pieces).
    std::vector<std::wstring> Layers() const;
    // Without the cuts that have no component that is shown between them and the one before: what it takes to
    // draw `theme` once.
    Division For(const animelogon::theme::Theme &theme) const;
    // A plugin's: what its picture's cover is read by for each piece.
    std::vector<Covering> Coverings() const;
};
// None for a theme whose layers are shapes, or which has none. `theme` is `themeId` as it is drawn; a project's
// scene, which is not in the library, has the layers the project says.
Division DivisionOf(const Library &library, const std::wstring &themeId, const animelogon::theme::Theme &theme);

struct Parts {
    // Opaque: what lies under the lowest piece. `whole`: everything, the pieces too, which are layers by themselves.
    animelogon::Picture back;
    // As large as `back`, the lowest first: B G R the light each gives and A how far it covers.
    std::vector<animelogon::Picture> pieces;
    bool whole = false;
    bool placed = false;  // drawn for a display of its shape already
    // Or, in place of `pieces`, how far the layers of a plugin's picture cover `back`, which is the whole of it, as large
    // and in B G R A as its engine says it, and the pieces there are to be of it: they are made where the picture is as
    // large as it is shown, and blurred (PlaceParts), as the logon screen makes them.
    std::vector<animelogon::Picture> covers;
    std::vector<Covering> coverings;

    size_t Pieces() const { return covers.empty() ? pieces.size() : coverings.size(); }
};

// Where a channel of a plugin's cover is: in which of its pictures, and at which byte of a pixel there, B G R A.
struct CoverChannel {
    size_t picture, byte;
};
CoverChannel ChannelAt(int channel);
// How far a pixel belongs to a Covering's piece, by what its channels `of` and `above` say there, the second 0 without
// one: what is left of the piece once those over it are laid over it, as the logon screen's shader works it out
// (video.hlsl ThroughCover).
uint8_t CoveredBy(int of, int above);

// The parts of a frame `width` x `height`, opaque, with its `pieces`.
Parts PartsOf(int width, int height, const std::vector<uint8_t> &back, const std::vector<animelogon::scene::PiecePixels> &pieces);
// A frame with its pieces laid over it, as a bitmap (bitmap.h).
std::vector<uint8_t> WholeBitmap(const animelogon::plugin::Layers &frame);
// A layer by itself as a piece `width` x `height`.
animelogon::Picture PieceOf(const animelogon::files::Shape &own, UINT width, UINT height);
// Makes the parts as large as said.
bool ScaleParts(const Parts &from, UINT width, UINT height, Parts *out);
// The parts on a display `width` x `height`, where PlaceWallpaper puts the picture they are, at the theme's brightness
// and blurred as BlurWallpaper blurs it: laid over one another they give what it gives. Never `whole`.
bool PlaceParts(const Parts &from, animelogon::Scaling fit, animelogon::Focus focus, float brightness, float blurPercent,
                UINT width, UINT height, const std::vector<Screen> &screens, Parts *out);

// Blurs a frame `width` x `height` that comes with its pieces as PlaceParts does, only where each piece reaches: for
// frames that follow one another. Their areas grow by as far as the blur does.
void BlurFrame(std::vector<uint8_t> *back, std::vector<animelogon::scene::PiecePixels> *pieces, UINT width, UINT height, float blurPercent,
               const std::vector<Screen> &screens);

}  // namespace app
