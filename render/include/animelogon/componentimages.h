// A format 2 component's images decoded from its own files, as its import decodes them: pictures
// through WIC with their transparency kept, SVG drawn by Direct2D. Only the settings app and tools
// do this, as the signed-in person; the logon screen reads the canonical bitmaps the import wrote
// (alc::FolderImages) and never decodes a file.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/image.h"

namespace animelogon {

// How large an SVG is drawn: its longer side, in pixels.
constexpr int kSvgSide = 512;
// The most bytes an asset file may have.
constexpr size_t kMaxAssetBytes = 32u * 1024 * 1024;

// Decodes the bytes of the image `asset` names (alc::IsImagePath; its extension says whether it is
// an SVG) into premultiplied pixels, the longer side at most alc::kMaxImageSide. Needs COM.
bool DecodeAsset(const std::wstring &asset, const std::vector<uint8_t> &bytes, image::Picture *out, std::wstring *why);

// The most pixels an animated image's frames may have together once decoded; its frames are made
// smaller to fit, and it keeps at most alc::kMaxFrames of them.
constexpr size_t kMaxAnimatedPixels = 24u * 1024 * 1024;
// The same for an animated GIF: each of its frames as a browser shows it (drawn over the frames
// before as each says), all of one size, with how long each shows in milliseconds. A still image,
// or anything but a GIF, gives one frame and no delays.
bool DecodeFrames(const std::wstring &asset, const std::vector<uint8_t> &bytes, std::vector<image::Picture> *frames,
                  std::vector<int> *delays, std::wstring *why);

// The images of the component whose folder is `dir`, read from its assets\ folder and decoded.
std::shared_ptr<const alc::Images> SourceImages(const std::wstring &dir);

}  // namespace animelogon
