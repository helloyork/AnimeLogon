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

// Decodes the bytes of the asset `asset` names (alc::IsAssetPath; its extension says whether it is
// an SVG) into premultiplied pixels, the longer side at most alc::kMaxImageSide. Needs COM.
bool DecodeAsset(const std::wstring &asset, const std::vector<uint8_t> &bytes, image::Picture *out, std::wstring *why);

// The images of the component whose folder is `dir`, read from its assets\ folder and decoded.
std::shared_ptr<const alc::Images> SourceImages(const std::wstring &dir);

}  // namespace animelogon
