// Turns a picture the user chose into the pixels of an image wallpaper, ready for
// bitmap::Build. WIC decodes it: png, jpg, webp, bmp, gif, tiff, and heic or anything else
// for which a codec is installed.
//
// Runs only in the settings app, as the signed-in user. The logon screen (SYSTEM) never
// calls this: an image decoder parsing bytes from anywhere is exactly what must not run
// there. It reads only the canonical bitmap this output becomes (bitmap.h).
//
// What it does:
//   - takes the first frame of an animated or multi-page file; a GIF frame smaller than
//     its canvas is placed on the canvas as the format says;
//   - turns the picture upright by its EXIF orientation (and HEIF's equivalent);
//   - flattens any transparency over black, so every pixel is opaque;
//   - scales down, never up, with a high-quality filter, so the longer side is at most
//     7680 and the shorter at most 4320 (bitmap.h's limits). Colour profiles are not
//     applied: pixels are taken as sRGB.
// What it refuses, before decoding any pixels:
//   - a source file over kMaxSourceBytes;
//   - a frame (or GIF canvas) wider or taller than kMaxSourceSide, or with more than
//     kMaxSourcePixels pixels.
//
// Initialises COM on the calling thread for the duration of the call if it is not
// initialised yet, so it may be called from any thread.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace animelogon::files {
struct Shape;
}

namespace animelogon::image {

constexpr uint64_t kMaxSourceBytes = 256ull * 1024 * 1024;
constexpr uint32_t kMaxSourceSide = 65535;
constexpr uint64_t kMaxSourcePixels = 128ull * 1024 * 1024;  // for example 16384 x 8192

enum class Status {
    Ok,
    CannotOpen,     // the file is missing, unreadable or in use
    TooLarge,       // over kMaxSourceBytes
    NotAnImage,     // no installed codec recognises it
    TooManyPixels,  // over kMaxSourceSide or kMaxSourcePixels
    Failed,         // recognised, but decoding or scaling failed
};

struct Picture {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;  // width * height * 4 bytes, rows top to bottom, A = 255
};

// The size a width x height picture is scaled to: the same size when it fits the limits,
// otherwise the largest size with the same aspect ratio (rounded, at least 1) that does.
void FitSize(uint32_t width, uint32_t height, int *outWidth, int *outHeight);

// Decodes the file at `path`. Writers are kept out of it while it is read. On failure
// `out` is left empty and `why` says what happened, in one line for the log.
Status Normalize(const std::wstring &path, Picture *out, std::wstring *why);

// The same for a file already in memory.
Status NormalizeBytes(const uint8_t *bytes, size_t size, Picture *out, std::wstring *why);

// An HDR picture as an image wallpaper keeps it (hdrstill.h): its pixels in the 32-bit words image.dds holds,
// BT.2020 PQ code values, rows top to bottom.
struct HdrPicture {
    int width = 0;
    int height = 0;
    std::vector<uint32_t> pixels;
};

// The light of a picture brighter than SDR white: one whose decoder hands its pixels over as floating or
// fixed-point numbers -- linear scRGB, as a JPEG XR that Windows saves of an HDR screen holds them, and as the AV1 and
// HEIF extensions from the Microsoft Store hand over an AVIF or HEIF picture whose colour box says PQ -- or as the
// HDR10 signal itself, with any colour past 1.0 in scRGB. Taken as Normalize takes a picture: its first frame,
// flattened over black, scaled down (by area, nothing overshooting) within bitmap.h's limits and turned upright;
// past BT.2020 and 10,000 nits it is held there. `hdr` is set false, with Ok and `out` empty, for any other
// picture -- one of eight bits, or of floats that never pass SDR white -- which Normalize then takes as before.
// The refusals are Normalize's.
Status DecodeHdr(const std::wstring &path, HdrPicture *out, bool *hdr, std::wstring *why);
Status DecodeHdrBytes(const uint8_t *bytes, size_t size, HdrPicture *out, bool *hdr, std::wstring *why);

// Whether a HEIF or AVIF file says its light is HDR (an nclx colour box whose transfer is PQ or HLG): for one that
// the installed decoder hands over only in eight bits (HLG, or an older extension), brought within SDR, which
// DecodeHdr then takes for an SDR picture.
// Reads no more than the first 1 MiB of the file.
bool SaysHdr(const std::wstring &path);
bool SaysHdrBytes(const uint8_t *bytes, size_t size);

// An HDR still's image.dds (all of it) as a JPEG XR of its light in linear scRGB, 64-bit RGBA half floats,
// encoded without loss of what half floats hold: what a theme package carries (theme.h kHdrStillWallpaper), and
// DecodeHdr reads back to within a code of the same pixels.
bool EncodeHdrJxr(const uint8_t *file, size_t bytes, std::vector<uint8_t> *jxr, std::wstring *why);

// A component's image (alc.h), decoded the same way but keeping its transparency: `out` is
// premultiplied BGRA (each colour already weighted by its alpha), scaled down so its longer side
// is at most `maxSide`. A frame of more than `maxPixels` pixels is refused before it is decoded (a
// component's backend decodes in a process of little memory).
Status DecodeImage(const uint8_t *bytes, size_t size, int maxSide, Picture *out, std::wstring *why,
                   uint64_t maxPixels = kMaxSourcePixels);

// A picture for a component's <picture> setting (files.h), from an image file's bytes: decoded as
// DecodeImage decodes it, its longer side at most files::kMaxPictureSide, into the file the library
// keeps it as (`file`, the canonical bitmap of bitmap::BuildPremultiplied) and that file's id, the
// SHA-256 of its bytes. `pixels` (optional) gets the premultiplied pixels. Failed when the bitmap
// cannot be made of what was decoded.
Status DecodeChosenPicture(const uint8_t *bytes, size_t size, std::vector<uint8_t> *file, std::wstring *id, Picture *pixels,
                           std::wstring *why);

// A layer's shape (files.h), from an image file's bytes: decoded as DecodeImage decodes it, its longer
// side at most files::kMaxShapeSide. A picture with any transparency gives its alpha, so that a cut-out
// of a character serves as its shape; an opaque one its brightness, white where the layer is and black
// where it is not. `file` gets the file the library keeps it as (files::BuildShape) and
// `id` that file's id, the SHA-256 of its bytes; `shape` (optional) its pixels. With `own` the picture is a
// layer by itself instead: its four channels are taken just as they are, and it may be no larger than that.
Status DecodeShape(const uint8_t *bytes, size_t size, std::vector<uint8_t> *file, std::wstring *id, files::Shape *shape,
                  std::wstring *why, bool own = false);

// A PNG of opaque pixels (`bgra` as Picture holds them; the fourth byte is ignored), written
// as 8-bit RGB without interlacing, for exporting an image wallpaper. The same pixels give the
// same bytes. Normalize reads it back to exactly these pixels.
bool EncodePng(int width, int height, const uint8_t *bgra, size_t bgraBytes, std::vector<uint8_t> *png,
               std::wstring *why);
// A PNG of premultiplied pixels (`bgra` as DecodeImage gives them), with their transparency: 8-bit
// RGBA with straight alpha, or 8-bit RGB as EncodePng writes it when every pixel is opaque, without
// interlacing, for exporting a picture a component's <picture> setting names. The same pixels give the
// same bytes. DecodeImage reads an opaque one back to exactly these pixels, and one with transparency
// to pixels within a level or so of them.
bool EncodePremultipliedPng(int width, int height, const uint8_t *bgra, size_t bgraBytes, std::vector<uint8_t> *png,
                            std::wstring *why);
// A layer's shape as a PNG, 8-bit greyscale without interlacing, for exporting a theme; a layer by itself as
// 8-bit RGBA, whose alpha is what it covers and whose colours are its light as it is, not divided by that. The
// same shape gives the same bytes, and DecodeShape reads it back to exactly this shape.
bool EncodeShapePng(const files::Shape &shape, std::vector<uint8_t> *png, std::wstring *why);
// A PNG of pixels whose colours are not weighted by their alpha, 8-bit RGBA without interlacing: the colours of
// wholly transparent pixels are in it too. DecodeStraightPng reads it back to exactly these pixels, which a picture
// decoded as DecodeImage decodes it is not.
bool EncodeStraightPng(int width, int height, const uint8_t *bgra, size_t bgraBytes, std::vector<uint8_t> *png, std::wstring *why);
// A small PNG from anywhere, its four channels taken just as they are. Refuses any other kind of file, and one wider
// or taller than `maxSide`, before a pixel is decoded; never scales.
Status DecodeStraightPng(const uint8_t *bytes, size_t size, int maxSide, Picture *out, std::wstring *why);

}  // namespace animelogon::image
