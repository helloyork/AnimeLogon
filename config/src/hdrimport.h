// An HDR video brought in by the settings app becomes an HDR video wallpaper (animelogon/wallpaper.h) instead of
// being converted to SDR, which is what transcode.h does with every other video. Runs as the signed-in user.
//
// A video is taken for HDR when it is
//  - AV1 or VP9 whose light is PQ or HLG, as video.exe reads its container in its sandbox (videohost.h Demux) and
//    the AV1 sequence header says: its packets are laid out again as hdr.mp4 (hdrstage.h), never decoded or
//    encoded again; or
//  - HEVC whose light Media Foundation says is PQ or HLG: decoded by Windows' HEVC Video Extensions and encoded to
//    AV1 of 10 bits by the graphics card's own AV1 encoder, its light, colours and HDR10 metadata kept, then laid
//    out the same way. No AV1 encoder of this program's own is used: a machine whose card has none refuses it.
// A 10-bit AV1, VP9 or HEVC video whose light is not PQ or HLG, and anything else, is SDR and is converted as before.
//
// Beside hdr.mp4 the import makes, on this machine, what it shows of the video where video.exe cannot play it,
// neither of which is part of what the wallpaper is (the elevated side hashes neither):
//  - still.bmp, the first frame as an SDR display shows it (SdrPicture), decoded by video.exe on the card the
//    lock screen draws on (gpu.h), or else by Media Foundation;
//  - fallback.mp4, only when video.exe cannot decode the video on that card: the whole video decoded by Media
//    Foundation -- with the Microsoft Store's AV1 and VP9 extensions, which this user can use though the lock
//    screen's SYSTEM never sees them -- tone mapped as the lock screen maps it for an SDR display, and encoded as
//    H.264 as transcode.h encodes a drawing.
// Where neither can be made the import still goes ahead, and Result::warning says what the lock screen shows on
// this machine instead. The sound becomes audio.wav, as transcode.h writes it.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "animelogon/wallpaper.h"
#include "mp4copy.h"
#include "transcode.h"

namespace hdrimport {

enum class Kind {
    Sdr,   // converted as transcode.h converts any video
    Hdr,   // AV1 or VP9, PQ or HLG
    Hevc,  // HEVC, PQ or HLG
};

struct Probed {
    Kind kind = Kind::Sdr;
    std::wstring what;     // for the log
    mp4copy::Colour known;  // an HEVC video's light and HDR10 metadata, as Media Foundation reads them
};

// What `source` is. A stretch of an open file (transcode::Source::file) is always Sdr: a theme package's HDR
// video is taken out of it first. Needs COM.
Probed Probe(const transcode::Source &source);

// The settings app's import of a video into `outputDir`: an HDR one staged as an HDR video wallpaper --
// hdr.mp4, audio.wav when it has sound, still.bmp, fallback.mp4 when this machine needs one, and wallpaper.ini --
// any other converted by transcode::Run (`path` as transcode::Options::path). Result::info.hdr says which became
// of it. Without `forHere`, for a video that is only tried, still.bmp and fallback.mp4 are not made. Needs COM.
transcode::Result Import(const transcode::Source &source, const std::wstring &outputDir, const std::wstring &displayName,
                         const std::atomic<bool> &cancel, const std::function<void(double)> &progress,
                         transcode::Path path = transcode::Path::Auto, bool forHere = true);

// What an HDR video's frames look like on an SDR display, as the lock screen draws them there
// (overlay/shaders/video.hlsl HdrRgb with a display of 203 nits): BT.2020 Y'CbCr of 10 bits, PQ or HLG, to
// light, into BT.709 desaturated rather than clipped, tone mapped by BT.2390 from the source's brightest to SDR
// white, and sRGB-encoded.
class SdrPicture {
public:
    SdrPicture(animelogon::HdrTransfer transfer, bool fullRange, float sourcePeak);

    // One pixel's sRGB R, G and B, 0..1, from its 10-bit code values.
    void Rgb(int y, int cb, int cr, float rgb[3]) const;
    // A P010 frame -- `luma` rows of `width` 16-bit samples, `chroma` rows of interleaved Cb and Cr at half the
    // height, both `pitch` bytes a row, the code value in each sample's top ten bits -- as B G R A, A 255, rows
    // top to bottom: what bitmap::Build takes.
    void Bgra(const uint8_t *luma, const uint8_t *chroma, size_t pitch, int width, int height, uint8_t *bgra) const;
    // The same frame as NV12 in BT.709's limited range, `outWidth` x `outHeight` (even; the frame's own size or
    // smaller, each output pixel taken from the source pixel it falls on): what transcode::Drawing::draw fills.
    void Nv12(const uint8_t *luma, const uint8_t *chroma, size_t pitch, int width, int height, uint8_t *nv12, int outWidth,
              int outHeight) const;

private:
    void Light(int y, int cb, int cr, float rgb[3]) const;
    bool hlg_, full_;
    float peak_;
    float kneeNits_;               // below it, BT.2390 leaves light as it is
    std::vector<float> signal_;    // a signal of 0..1 to nits (PQ) or to scene light (HLG)
    std::vector<float> scale_;     // from kneeNits_ to peak_: what the brightest channel is multiplied by
    std::vector<float> srgb_;      // linear 0..1 to sRGB 0..1
};

// The brightest an HDR video's light is taken to reach, as the lock screen takes it (overlay/src/hdrvideo.cpp
// SourcePeak): HLG's 1000 nits; else the mastering display's peak, else the brightest content, else 1000.
float SourcePeak(const mp4copy::Colour &colour);

// Whether Media Foundation offers a graphics card's AV1 encoder here, which an HEVC video needs. Needs COM.
bool HasAv1Encoder();

// For the tests and tools, on a machine whose card decodes the video: from now on take it that video.exe cannot,
// so that the SDR copy is made as on a machine where it cannot.
void TakeTheCardForUnableToDecode(bool unable);

}  // namespace hdrimport
