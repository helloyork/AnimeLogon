// An HDR video wallpaper made from someone's AV1 or VP9 file of 10 bits (wallpaper.h): its packets taken out
// of whatever container holds them by video.exe in its sandbox (animelogon/videohost.h Demux), never by this
// process; each made into a sample as mp4copy's Writer lays an hdr.mp4 out -- AV1's OBUs each with its length,
// without temporal delimiters or padding, the sequence header at the head of every key frame; VP9's frames as
// they are -- and checked as the elevated side will check them (hdrstream.h); then the file checked whole
// (mp4copy::CheckHdr). Nothing is decoded here and nothing encoded again: the picture is the source's own.
#pragma once

#include <windows.h>

#include <string>

#include "animelogon/wallpaper.h"
#include "mp4copy.h"

namespace hdrstage {

struct Result {
    animelogon::WallpaperInfo info;  // kind video with hdr and codec; no id, no sha256, no sound
    mp4copy::Facts facts;            // what CheckHdr found in the file written
};

// Writes `hdrMp4` from `source` (a handle the caller keeps open). False with `why` when the source is not an
// AV1 or VP9 video of 10 bits, 4:2:0, in BT.2020 colours with PQ or HLG, or video.exe cannot read it.
bool Remux(HANDLE source, const std::wstring &sourceName, const std::wstring &hdrMp4, Result *result, std::wstring *why);

// The HDR10 metadata AV1 carries in its metadata OBUs (AV1 specification 5.8.3, 5.8.4), in mp4copy's units.
// Exposed for the tests.
bool ReadAv1Metadata(const uint8_t *payload, size_t size, mp4copy::Colour *colour);

}  // namespace hdrstage
