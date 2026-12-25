// Turns a user's video into a video wallpaper as the logon screen plays it: H.264 MP4, 48 kHz
// stereo PCM WAV and wallpaper.ini (wallpaper.h). Runs unelevated, so no decoder of user files
// ever runs as SYSTEM, and the logon screen only ever reads an MP4 written here.
//
// A picture that is already H.264 the logon screen can play is copied, after checking, rather than
// encoded again (Options::copy): seconds instead of minutes, and none of the picture lost.
//
// The video is converted on the graphics card where it has an H.264 encoder (NVENC, Quick Sync,
// AMF, Qualcomm's) through Media Foundation, decoding there too where the card can; frames stay in
// video memory from the decoder to the encoder. Where there is no such encoder (virtual machines,
// for one), where it cannot be set up, or where it fails partway, the whole video is converted
// again on the processor, as before. Either way the output is the same kind of file.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "animelogon/wallpaper.h"

namespace transcode {

struct Result {
    bool ok = false;
    std::wstring error;  // one line, for the settings app
    animelogon::WallpaperInfo info;  // kind video; no id and no sha256, which the elevated side fills in
    bool hardware = false;  // the video was encoded by the graphics card's encoder
    bool copied = false;    // the picture was copied as it is, not encoded again
    // Something the person should know about what was made, which did not stop it (an HDR video staged
    // without the SDR copy this machine would need, hdrimport.h): one sentence, or empty.
    std::wstring warning;
};

// Where the video's bytes are: a file of its own (`path`), or a stretch of a file that is already
// open (`file`, from `offset`, `size` bytes), such as a stored entry of a theme package, which is
// then read where it lies instead of being copied out first. The handle must stay open, and no one
// able to write the file, until Run returns.
struct Source {
    std::wstring path;                      // the file, or the file the stretch is in (for the log)
    HANDLE file = INVALID_HANDLE_VALUE;
    uint64_t offset = 0, size = 0;
    std::wstring name;                      // what wallpaper.ini records as the source; the file name when empty
};

enum class Path {
    Auto,      // the graphics card's encoder where there is one, the processor when it cannot be used
    Cpu,       // the processor only
    Hardware,  // the graphics card only, failing rather than falling back (for tests and tools)
};

struct Options {
    Path path = Path::Auto;
    // With Path::Auto, a picture that is already H.264 the logon screen plays -- the Baseline, Main
    // or High profile, 8-bit 4:2:0, progressive, no larger than 3840 on a side, no more than 60
    // frames a second and 100 Mbit/s -- is copied into video.mp4 as it is instead of being encoded
    // again, once every parameter set and slice header in it has been checked (h264.h). Anything
    // else, or anything the check refuses, is encoded as before.
    bool copy = true;
};

// `outputDir` receives video.mp4, audio.wav (when the source has sound) and wallpaper.ini, and
// nothing else. `progress` receives 0..1 (starting again from 0 if the conversion has to start
// again on the processor); `cancel` is checked between samples. Call with COM initialised.
Result Run(const std::wstring &sourcePath, const std::wstring &outputDir, const std::wstring &displayName,
           const std::atomic<bool> &cancel, const std::function<void(double)> &progress);
Result Run(const Source &source, const std::wstring &outputDir, const std::wstring &displayName,
           const std::atomic<bool> &cancel, const std::function<void(double)> &progress, const Options &options = {});

// Run, in a child process at below-normal priority: a conversion on the processor keeps every core
// busy, and Windows sets priority for a whole process, the codecs' own threads included, so only a
// process of its own lets the conversion give way to whatever the person is doing meanwhile. The
// child is `program` started with kChildSwitch (this program when `program` is empty), shares this
// process's log and language, and ends with it. Its result is Run's, read back from what it wrote.
// A child that crashes -- a graphics card's driver can, inside its encoder -- is followed by a second
// child that converts on the processor only, with `progress` starting again from 0. With `hdr`, the child
// runs hdrimport::Import instead of Run: an HDR video is staged as one, any other converted as Run does;
// `forHere` is Import's.
constexpr const wchar_t *kChildSwitch = L"--transcode";
Result RunApart(const Source &source, const std::wstring &outputDir, const std::wstring &displayName,
                const std::atomic<bool> &cancel, const std::function<void(double)> &progress,
                const std::wstring &program = L"", bool hdr = false, bool forHere = true);
// The child's side, given the arguments after kChildSwitch; returns its exit code.
int RunChild(const std::vector<std::wstring> &args);

// Whether Media Foundation is on this machine. Windows N without the Media Feature Pack has neither of its
// libraries; both are loaded only when first called, and a call into either then ends the process. So whatever is
// about to call Media Foundation asks this first, and says what Run says where it is missing.
bool MediaFoundationPresent();
// For the tests: from now on take it to be missing, as on such a machine, or no longer.
void TakeMediaFoundationForAbsent(bool absent);

// A short sound -- a scene's <sound> -- decoded whole to 48 kHz 16-bit stereo samples in memory, as
// the library keeps it (animelogon/wallpaper.h CanonicalWav). Unreadable: the file holds no sound that
// decodes. TooLong: it lasts longer than `maxSeconds`. Call with COM initialised.
enum class SoundResult { Ok, Unreadable, TooLong };
SoundResult DecodeSound(const std::wstring &path, double maxSeconds, std::vector<uint8_t> *pcm);

// The sound of a video, as Run writes it beside the picture: `wavPath`, 48 kHz 16-bit stereo PCM, the
// gaps in it filled with silence. False with an empty `error` when the video has no sound that decodes,
// or on cancel; with `error` (for the person) when the sound could not be written whole. Call with COM
// initialised and Media Foundation started.
bool WriteSound(const Source &source, const std::wstring &wavPath, const std::atomic<bool> &cancel, std::wstring *error);

// The graphics cards' H.264 encoders Media Foundation offers on this machine, by name, the one
// Run uses first. Call with COM initialised and Media Foundation started.
std::vector<std::wstring> HardwareEncoders();

// --- A video drawn here, frame by frame ---

// What EncodeDrawing encodes: `frames` frames of `width` x `height` (both even) at fpsNum / fpsDen
// frames a second, each drawn by `draw` when it is due.
struct Drawing {
    UINT32 width = 0, height = 0;
    UINT32 fpsNum = 30, fpsDen = 1;
    UINT32 frames = 0;
    UINT32 bitrate = 0;  // bits a second; 0 for Bitrate()'s
    // Draws frame `index` into `nv12`: `width` x `height` luma bytes, then the half-size plane of
    // interleaved Cb and Cr, in BT.709's limited range. Frames are asked for in order from 0, and from
    // 0 again when the processor takes over from the graphics card. False stops the encoding.
    std::function<bool(UINT32 index, uint8_t *nv12)> draw;
};

struct Drawn {
    bool ok = false;
    std::wstring error;       // one line, for the person
    bool hardware = false;    // encoded by the graphics card's encoder
    bool cancelled = false;
    bool drawFailed = false;  // `draw` said no
};

// Encodes `drawing` into `videoPath` as the importer encodes a video (Run): an H.264 picture in the
// same layout video.mp4 has (mp4copy.h), which remux::WithSound can give a sound track. On the
// graphics card where it has an encoder, on the processor otherwise and after the card fails partway,
// when every frame is drawn again. On failure nothing is left at `videoPath`. `progress` receives
// 0..1 as frames are encoded. Call with COM initialised.
Drawn EncodeDrawing(const Drawing &drawing, const std::wstring &videoPath, const std::atomic<bool> &cancel,
                    const std::function<void(double)> &progress, Path path = Path::Auto);

// --- The decisions Run makes, for the tests ---

// Bits per second for the H.264 track: about 0.12 bits per pixel per frame, within 4..60 Mbit/s.
UINT32 Bitrate(UINT32 width, UINT32 height, double fps);
// Frames from one IDR picture to the next: one second's worth, as Media Foundation's own encoder
// has always written.
UINT32 KeyFrameInterval(UINT32 fpsNum, UINT32 fpsDen);
// The frame rate a source's frames come at, from their timestamps (100 ns units, in any order: coded
// order puts B-frames out of order): the commonest gap between neighbours, as a common rate where it
// is within 0.5 % of one (60000/1001, 24...). False with fewer than 8 frames or no steady gap.
bool FrameRateFromTimes(std::vector<LONGLONG> times, UINT32 *num, UINT32 *den);
// Whether two frame rates differ by more than 3 %: by then the one the container gave is wrong.
bool RatesDiffer(UINT32 aNum, UINT32 aDen, UINT32 bNum, UINT32 bDen);
// Whether to start on the graphics card.
bool StartsOnHardware(Path path, bool hasHardwareEncoder);
// After the graphics card's attempt failed: whether to convert again on the processor. Not after a
// cancel, nor after a fault in the source itself that the processor would meet as well.
bool RetriesOnCpu(Path path, bool cancelled, bool sourceFault);

}  // namespace transcode
