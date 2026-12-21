// image.dds: the on-disk form of an HDR still (an image wallpaper with `hdr = pq` in its wallpaper.ini,
// wallpaper.h). The settings app decodes the person's picture as them (image.h DecodeHdr) and stores its
// light in this one fixed layout, which the elevated helper checks byte for byte against its header and
// the logon screen, as SYSTEM, hands to Direct3D as it is: no image decoder runs on either side. It is a
// DirectDraw Surface of one format, the HDR10 signal of a still: BT.2020 primaries, SMPTE ST 2084 (PQ),
// full range, ten bits a channel.
//
// The layout, and nothing else:
//   "DDS ", 4 bytes.
//   DDS_HEADER, 124 bytes: dwSize 124, dwFlags CAPS | HEIGHT | WIDTH | PITCH | PIXELFORMAT (0x100F),
//                          dwHeight, dwWidth, dwPitchOrLinearSize = width * 4, every other field 0 but
//                          the pixel format -- dwSize 32, dwFlags FOURCC (4), dwFourCC "DX10", the rest 0
//                          -- and dwCaps TEXTURE (0x1000).
//   DDS_HEADER_DXT10, 20 bytes: dxgiFormat DXGI_FORMAT_R10G10B10A2_UNORM (24), resourceDimension TEXTURE2D
//                          (3), miscFlag 0, arraySize 1, miscFlags2 DDS_ALPHA_MODE_OPAQUE (3).
//   width * height * 4 bytes of pixels, rows top to bottom, no padding: each a little-endian 32-bit word
//   holding R in bits 0-9, G in 10-19 and B in 20-29 (PQ code values 0-1023 of BT.2020 light, 1023 being
//   10,000 nits) and 3 in bits 30-31. Readers draw it opaque whatever the top two bits say.
// The file is exactly 148 + width * height * 4 bytes long; width and height within bitmap.h's limits, so
// at most as large as an image.bmp of the same size.
//
// Beside it the wallpaper keeps still.bmp, its picture brought within SDR (ToSdr) for whatever shows an
// SDR picture of it: the settings app, the sign-in background, an SDR display. wallpaper.ini's hdr_peak is
// the brightest it holds (Peak), which brings it within a display's brightness as it is shown.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace animelogon::hdrstill {

constexpr size_t kHeaderBytes = 148;
// The nits PQ's full scale stands for.
constexpr float kMaxNits = 10000.0f;
// What scRGB's 1.0 is: the SDR white of linear sRGB light as WIC hands an HDR picture over.
constexpr float kScRgbNits = 80.0f;
// The brightness an HDR picture's diffuse white is taken at for an SDR picture of it (BT.2408), which
// becomes that picture's white: what overlay/src/displaylight.h takes for an SDR display.
constexpr float kSdrReferenceNits = 203.0f;

// The 148-byte header of a width x height file. False, with `header` untouched, outside bitmap.h's limits.
bool MakeHeader(int width, int height, uint8_t header[kHeaderBytes]);

// The width and height of a file `fileBytes` long whose first `headerBytes` bytes are `header`, when that
// is exactly the layout above and the size is the one it declares. False, with both left alone, otherwise.
bool ReadSize(const uint8_t *header, size_t headerBytes, uint64_t fileBytes, int *width, int *height);

// The whole file of a picture of linear scRGB light (BT.709 primaries, 1.0 = 80 nits; `rgba` holds four
// floats a pixel, rows top to bottom, the fourth ignored): turned into BT.2020, held within 0 and 10,000
// nits, and PQ-encoded to the nearest code. Empty for a size outside the limits or the wrong count.
std::vector<uint8_t> Build(int width, int height, const float *rgba, size_t floats);

// The whole file of `pixels`, words as Encode makes them (the top two bits are set to 3). Empty for a size
// outside the limits or the wrong count.
std::vector<uint8_t> FromPixels(int width, int height, const uint32_t *pixels, size_t count);

// One pixel of linear scRGB light as the file holds it, and back.
uint32_t Encode(const float scrgb[3]);
void ScRgbOf(uint32_t pixel, float scrgb[3]);

// The light of one pixel of the file, BT.2020 nits for each channel.
void NitsOf(uint32_t pixel, float nits[3]);

// The brightest a whole file (as ReadSize takes it) holds: the brightest channel of any pixel in BT.709
// nits, as a display is handed it, rounded up to whole nits and at least 1. 0 for a file that is not one.
int Peak(const uint8_t *file, size_t bytes);

// An SDR picture of a whole file: its light brought within kSdrReferenceNits by BT.2390's curve from
// `peak` nits (overlay/src/displaylight.h FromPqTo for an SDR display), sRGB-encoded, B G R A with A 255,
// rows top to bottom -- what bitmap::Build takes. Empty for a file that is not one.
std::vector<uint8_t> ToSdr(const uint8_t *file, size_t bytes, int peak);

// ---- The maths, the same as overlay/src/displaylight.h's ----
float PqToNits(float code);  // a PQ value 0..1 to nits
float NitsToPq(float nits);
float ToneMap(float nits, float sourcePeak, float targetPeak);  // BT.2390's EETF
float LinearToSrgb(float linear);

}  // namespace animelogon::hdrstill
