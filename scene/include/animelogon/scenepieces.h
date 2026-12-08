// A scene handed over in pieces, so that components can lie between its layers (layers.h): the frame holds
// the layers below the lowest of them, opaque, and each piece what is above one place components lie at, up
// to the next. A piece's colour is the light its layers give, its alpha how far they cover: laid over what is
// there, components and all, with light + (1 - alpha) * there.
//
// The frame and its pieces travel in one shared texture, side by side, under one lock: whoever takes a frame
// takes the pieces of the same moment.
#pragma once
#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "animelogon/layers.h"

namespace animelogon::scene {

constexpr size_t kMaxPieces = layers::kMaxDivisions;

// How a texture of a frame and `room` pieces, each `width` x `height`, is laid out: one below another, in as
// few columns as a texture's sides allow.
struct PieceLayout {
    static constexpr int kMaxSide = 16384;                      // D3D11's
    static constexpr int64_t kMaxPixels = 128ll * 1024 * 1024;  // 512 MB
    int width = 0, height = 0, columns = 1, rows = 1;

    PieceLayout(int w, int h, size_t room) : width(w), height(h) {
        const int parts = 1 + (int)room;
        while (columns < parts && (int64_t)((parts + columns - 1) / columns) * h > kMaxSide) ++columns;
        rows = (parts + columns - 1) / columns;
    }
    int64_t TextureWidth() const { return (int64_t)width * columns; }
    int64_t TextureHeight() const { return (int64_t)height * rows; }
    bool Fits() const {
        return width > 0 && height > 0 && TextureWidth() <= kMaxSide && TextureHeight() <= kMaxSide && TextureWidth() * TextureHeight() <= kMaxPixels;
    }
    // Where part `i` is: 0 the frame, 1 the lowest piece.
    POINT At(size_t i) const { return {(LONG)(i / rows) * width, (LONG)(i % rows) * height}; }
};

// How many of `wanted` pieces a canvas this large can have. Fewer than wanted only on one larger than 4K.
inline size_t PiecesFor(int width, int height, size_t wanted) {
    size_t n = std::min(wanted, kMaxPieces);
    while (n && !PieceLayout(width, height, n).Fits()) --n;
    return n;
}

// What a renderer drew of them in a frame: how many, and the part of the canvas each reaches, outside which
// it is nothing.
struct PiecesDrawn {
    size_t count = 0;
    RECT reach[kMaxPieces]{};
};

// A piece read back: `area` of the canvas, rows without padding, B G R and cover; nothing outside it.
struct PiecePixels {
    RECT area{};
    std::vector<uint8_t> bgra;
};

}  // namespace animelogon::scene
