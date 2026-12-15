// Moving, sizing and turning a scene's layers by the pointer: from where it was pressed and where it is now,
// in the pixels of the picture of the scene (scenestage.h), to the attributes that put the layer there,
// whatever groups, turns and scales it is under.
//
// Reckoned with every motion at rest, so that what a drag makes does not depend on the moment it is made:
// a layer moves as its marks at rest do. A property that keys or data set rather than add to is moved by
// moving all the values they set.
//
// A group without a size of its own is as large as what it holds, and turns about a point of that: moving
// what is in it would move everything else there. So the groups round a layer are moved and sized with it
// just so that nothing but the layer moves. Only what fills such a group goes on filling it.
#pragma once

#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/scenestage.h"

namespace app::scenedrag {

// The picture the pointer is over.
struct Canvas {
    double width = 0, height = 0;  // pixels
    animelogon::scenegraph::Framing framing;
    animelogon::scenegraph::OwnSize own;
    // A rig of the scene by its asset's id, which what is attached to a bent layer is placed by; null when there is none.
    std::function<std::shared_ptr<const animelogon::rig::Rig>(const std::wstring &asset)> rig;
    animelogon::scenegraph::Reaches reaches;  // for the same
    // Where a point of the picture as the pointer is over it would be with everything at rest, for what goes with an
    // attached layer, that layer or one in an attached group: it is seen, and held, where what it is attached to has it
    // at that moment. Without it, or for a layer that is attached to nothing, it stays the point it is.
    std::function<animelogon::scenegraph::Affine(const std::wstring &layer)> still;
};

enum class Kind { Move, Size, Turn };
struct Drag {
    Kind kind = Kind::Move;
    std::vector<std::wstring> ids;            // one, except to move
    animelogon::scenegraph::Point from, to;   // pixels of the canvas
    // Size: the side or corner held, of n, s, w and e. `keep`: it keeps its shape. `middle`: its middle
    // stays where it is, and not what is opposite the handle.
    std::wstring handle;
    bool keep = false, middle = false;
    double step = 0;    // Turn: the degrees the angle comes to are a multiple of, or 0
    // A layer that fills what it is in (a background, nearly always) stays as it is unless this says
    // that it gets a place and a size of its own.
    bool free = false;
    // The scene's moment at which a property set by keys is set: the key there changes, or one is made there from what
    // the keys come to at that moment, and the other keys stay. Not a number: the keys all move together, as the
    // property would without them.
    double at = std::numeric_limits<double>::quiet_NaN();
    // And where keys along the input `by` are set, which no moment places: where that is held on the stage. Empty for none.
    std::wstring by;
    double byAt = 0;
    // The additive tracks that take what the drag changes of a layer's property, in place of what sets it: each is
    // changed by as much as, times the `weight` it has at that moment, makes the difference. A drag that would change one
    // without weight is refused.
    struct Onto {
        std::wstring id, property, track;
        double weight = 1;
    };
    std::vector<Onto> onto;
};

enum class Refusal {
    None,
    Gone,    // there is no such layer
    Fills,   // it fills what it is in, and `free` does not say otherwise
    Around,  // a group round it fills what it is in, and would become another size
    Not,     // it has no size to take hold of, or the drag is none
    Shape,   // where it is to go it could only be out of shape: turned in a group that is wider or higher than it was
};

// Makes the drag in `document`: in the attributes and motions of its nodes, not in its text, and only of the
// layers dragged and the groups they are in. Refused, the document is as it was.
Refusal Make(animelogon::scenegraph::Document *document, const Canvas &canvas, const Drag &drag);
// After the layer `id` was given another place or size by itself: puts the groups round it, as a drag does, so
// that nothing else is elsewhere than in `before`, which has the same layers.
Refusal Keep(animelogon::scenegraph::Document *document, const animelogon::scenegraph::Document &before, const Canvas &canvas, const std::wstring &id);
// After the layer `id` was placed by the screen instead of the stage, or the other way round (space): gives it the
// x and y with which it is where it was in `before` on this canvas.
Refusal Respace(animelogon::scenegraph::Document *document, const animelogon::scenegraph::Document &before, const Canvas &canvas, const std::wstring &id);
// After the layers `ids` were put into other groups, or out of them, or attached to a layer or no longer: gives them the places, sizes and turns, and
// the groups they came from and went to the ones, with which everything is where it was in `before`. What
// filled its group and would fill another part of the picture gets a place and size of its own. One that is no longer
// attached to a layer scaled unevenly could be out of shape: `close` takes the nearest to it there is instead of refusing.
Refusal Carry(animelogon::scenegraph::Document *document, const animelogon::scenegraph::Document &before, const Canvas &canvas, const std::vector<std::wstring> &ids,
              bool close = false);

// After a layer has become another size by itself, or shows a picture of another: what is attached to it is in the units of
// its box, and gets the numbers with which it covers the same part of it as in `before`. Every other change here sees to that
// itself. `was` has the pictures' sizes as they were, where they are others in `canvas`.
Refusal Follow(animelogon::scenegraph::Document *document, const animelogon::scenegraph::Document &before, const Canvas &canvas,
               const animelogon::scenegraph::OwnSize &was);

// How large a layer's box is at rest, in the units of what it is in; nothing for one that is not there or has no size.
animelogon::scenegraph::Size Box(const animelogon::scenegraph::Document &document, const Canvas &canvas, const std::wstring &id);

// Puts the layer `id`, which is new just after `over` and has the anchor, the turn and the scale of that, over the part
// of its box from `from` to `to`, in fractions of it. `before` is the document without it: nothing else is elsewhere.
Refusal Cover(animelogon::scenegraph::Document *document, const animelogon::scenegraph::Document &before, const Canvas &canvas, const std::wstring &id,
              const std::wstring &over, animelogon::scenegraph::Point from, animelogon::scenegraph::Point to);

// A number as a document writes it: at most four decimals, and no more than it needs.
std::wstring Text(double value);

}  // namespace app::scenedrag
