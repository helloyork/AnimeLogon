// The part of a decoded video frame that is its picture, as the frame's media type says it: the frame is padded to
// whole macroblocks. What the type says comes from the file, so it is held to the frame.
#pragma once

#include <algorithm>
#include <cstdint>

namespace animelogon {

struct Aperture {
    uint32_t left = 0, top = 0, width = 0, height = 0;
};

// Of a frame of `width` x `height`, neither 0: the part `across` x `down` at `x`, `y` as far as it is inside; at least a
// pixel. One of no size is the whole frame.
inline Aperture ApertureIn(uint32_t width, uint32_t height, int x, int y, long across, long down) {
    if (across <= 0 || down <= 0) return {0, 0, width, height};
    const uint32_t left = std::min((uint32_t)std::max(0, x), width - 1), top = std::min((uint32_t)std::max(0, y), height - 1);
    return {left, top, std::min((uint32_t)across, width - left), std::min((uint32_t)down, height - top)};
}

}  // namespace animelogon
