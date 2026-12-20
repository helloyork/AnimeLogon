// The bevel of a thick piece of glass (skin::Lens): what is under the glass, bent towards its edge. An effect
// of Direct2D's of our own, beside the built-in ones that blur it and make it more vivid.
#pragma once

#include <d2d1_1.h>
#include <wrl/client.h>

#include <vector>

#include "animelogon/tilt.h"

namespace animelogon::parts {

struct LensShape {
    float halfWidth = 0.0f, halfHeight = 0.0f;  // of the glass, in its own pixels
    float radius = 0.0f;                        // its corners
    float width = 0.0f;                         // how far in from its edge the bevel goes, at most to its middle
    float bend = 0.0f;                          // how far in what its very edge shows lies
    float split = 0.0f;                         // how much further for red and less far for blue, as a share
    tilt::Projection there;                     // from the glass's middle to `input`'s pixels
};

// `input`, an image of `width` by `height` pixels from (0, 0), as it is seen through the glass: over the glass
// alone. The effect is kept in `chain` until what it gives is drawn. Null when there is nothing to bend or the
// effect is not to be had.
Microsoft::WRL::ComPtr<ID2D1Image> LensOver(ID2D1DeviceContext *dc, ID2D1Image *input, float width, float height, const LensShape &shape,
                                            std::vector<Microsoft::WRL::ComPtr<ID2D1Effect>> *chain);

}  // namespace animelogon::parts
