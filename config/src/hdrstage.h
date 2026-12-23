// An HDR video wallpaper made from someone's AV1 or VP9 file of 10 bits (wallpaper.h): its packets taken out
// of whatever container holds them by video.exe in its sandbox (animelogon/videohost.h Demux), never by this
// process; each made into a sample as mp4copy's Writer lays an hdr.mp4 out -- AV1's OBUs each with its length,
// without temporal delimiters or padding, the sequence header at the head of every key frame; VP9's frames as
// they are -- and checked as the elevated side will check them (hdrstream.h); then the file checked whole
// (mp4copy::CheckHdr). Nothing is decoded here and nothing encoded again: the picture is the source's own.
#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <string>

#include "animelogon/wallpaper.h"
#include "mp4copy.h"

namespace hdrstage {

// What about a video Remux refused is something the person can change by converting it; anything else -- a file that
// is broken, or no AV1 or VP9 video -- is Other.
enum class Refusal {
    Other,
    Format,   // not 10 bits, 4:2:0
    Colours,  // not BT.2020 with PQ or HLG
    Size,     // an odd width or height, or one past 8192: Result::width and height
    Rate,     // more pictures a second than mp4copy::kMostPicturesASecond
    Times,    // pictures shown at the same time, or before the one they follow, beyond what Remux puts right
};

struct Result {
    animelogon::WallpaperInfo info;  // kind video with hdr and codec; no id, no sha256, no sound
    mp4copy::Facts facts;            // what CheckHdr found in the file written
    Refusal refusal = Refusal::Other;  // when Remux returns false
    uint32_t width = 0, height = 0;    // for Refusal::Size
};

struct Options {
    // The mastering display and content light level known from elsewhere (the file an encoder made this one
    // from), written where neither the container nor the stream says them. Its other fields are not used.
    const mp4copy::Colour *known = nullptr;
    // Checked between packets: set, the remuxing stops and nothing is left at `hdrMp4`.
    const std::atomic<bool> *cancel = nullptr;
    // 0..1 as the packets come, by their times against the length the container gives.
    std::function<void(double)> progress;
    // AV1 only: the size every frame has, where the encoder that made the file declared a padded one in the sequence
    // header (hdrstream.h SetMaxFrameSize) -- a graphics card's encoder given 1080 lines says 1088. 0: as it says.
    uint32_t frameWidth = 0, frameHeight = 0;
};

// Writes `hdrMp4` from `source` (a handle the caller keeps open). False with `why` and Result::refusal when the
// source is not an AV1 or VP9 video of 10 bits, 4:2:0, in BT.2020 colours with PQ or HLG, of an even size up to 8192
// each way and at most mp4copy::kMostPicturesASecond, or video.exe cannot read it. A mastering display it names that no
// hdr.mp4 may name (mp4copy::MasteringHolds) is left out. A picture whose time is that of the one before it, or earlier
// by less than a picture lasts, as some recorders write now and then, is shown right after that one instead.
bool Remux(HANDLE source, const std::wstring &sourceName, const std::wstring &hdrMp4, Result *result, std::wstring *why,
           const Options &options = {});

// The HDR10 metadata AV1 carries in its metadata OBUs (AV1 specification 5.8.3, 5.8.4), in mp4copy's units.
// Exposed for the tests.
bool ReadAv1Metadata(const uint8_t *payload, size_t size, mp4copy::Colour *colour);

}  // namespace hdrstage
