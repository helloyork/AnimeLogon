// A format 2 component's images decoded from its own files, as its import decodes them: pictures
// through WIC with their transparency kept, SVG drawn by Direct2D, animated GIF, APNG and WebP taken
// apart frame by frame, and Lottie animations drawn frame by frame by whoever is given to (the
// settings app's import hands them to the sandboxed scene renderer). Only the settings app and tools
// do this, as the signed-in person; the logon screen reads the canonical bitmaps the import wrote
// (alc::FolderImages) and never decodes a file.
#pragma once

#include <functional>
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
// an SVG) into premultiplied pixels, the longer side at most alc::kMaxImageSide. Needs COM. A Lottie
// animation is not decoded here (DecodeFrames).
bool DecodeAsset(const std::wstring &asset, const std::vector<uint8_t> &bytes, image::Picture *out, std::wstring *why);

// The most pixels an animated image's frames may have together once decoded; its frames are made
// smaller to fit, and it keeps at most alc::kMaxFrames of them.
constexpr size_t kMaxAnimatedPixels = alc::kMaxAnimatedPixels;

// An image as its import keeps it: one frame for a still image; for an animated one its frames, all
// of one size, with how long each shows in milliseconds and the parts it names (alc::Segment).
struct Animation {
    std::vector<image::Picture> frames;
    std::vector<int> delays;
    std::vector<alc::Segment> segments;
};

// Draws a Lottie animation's JSON into an Animation whose longer side is at most `side` pixels (and
// smaller where its frames would pass kMaxAnimatedPixels), or says why not.
using LottieBaker = std::function<bool(const std::vector<uint8_t> &json, int side, Animation *out, std::wstring *why)>;

// How large a Lottie animation is drawn, its longer side in pixels, for the largest share of the
// display's height its component draws it at (alc::ImageShare): as large as a 4K display shows it,
// half again for a panel the person makes larger, from kMinLottieSide to alc::kMaxImageSide.
// Nothing showing it (0) gives kLottieSideUnseen.
constexpr int kMinLottieSide = 128, kLottieSideUnseen = 256;
int LottieSide(float share);

// The frames of the image `asset` names: an animated GIF, APNG or WebP's frames as a browser shows
// them (each drawn over the frames before as it says), a Lottie animation's drawn by `lottie` at
// `side` pixels (none given: an error), a still image's one frame. Needs COM.
bool DecodeFrames(const std::wstring &asset, const std::vector<uint8_t> &bytes, Animation *out, std::wstring *why,
                  const LottieBaker &lottie = {}, int side = kLottieSideUnseen);
// The same, without the parts.
bool DecodeFrames(const std::wstring &asset, const std::vector<uint8_t> &bytes, std::vector<image::Picture> *frames,
                  std::vector<int> *delays, std::wstring *why);

// The images of the component whose folder is `dir`, read from its assets\ folder and decoded; a
// Lottie animation drawn by `lottie`, as large as the folder's component.alc shows it.
std::shared_ptr<const alc::Images> SourceImages(const std::wstring &dir, LottieBaker lottie = {});

}  // namespace animelogon
