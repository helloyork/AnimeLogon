// Turns a decoded picture into the library's texture file (animelogon/texture.h): runs only inside
// the sandboxed renderer while a scene is imported.
#pragma once

#include <d3d11.h>
#include <cstdint>
#include <string>
#include <vector>

namespace animelogon::scene {

enum class TextureKind {
    Color,  // BC7, premultiplied alpha
    Mask,   // BC4: how strongly an effect applies, from the picture's brightness times its alpha
    Exact,  // uncompressed RGBA, premultiplied alpha
};

// Where a texture's pixels sit in the picture as its author made it, when they are not the whole
// picture at its own size: the part of it they cover, in its own pixels (texture::Info).
struct PictureRegion {
    uint32_t pictureWidth = 0, pictureHeight = 0;
    uint32_t x = 0, y = 0, width = 0, height = 0;
};

// `bgra` is straight-alpha B8G8R8A8, `stride` bytes per row, as WIC decodes pictures. The size is
// padded with transparent pixels to a multiple of 4 and every mipmap level down to 1x1 is made.
// BC7 is encoded on `device`'s graphics card; with no device, on WARP. Without a region the pixels
// are the whole picture.
bool EncodeTexture(ID3D11Device *device, const uint8_t *bgra, uint32_t width, uint32_t height, size_t stride,
                   TextureKind kind, std::vector<uint8_t> *out, std::wstring *why, const PictureRegion *region = nullptr);

}  // namespace animelogon::scene
