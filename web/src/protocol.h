// What a parent (the overlay, the settings app) and web.exe share while a web wallpaper runs.
//
// The parent makes, and hands to web.exe by inheritance:
//   - this block, a file mapping web.exe may read and write;
//   - two textures (B8G8R8A8, NT handles, keyed mutex) on the parent's graphics card, which web.exe
//     draws the page's frames into in turn;
//   - the wallpaper's web.pak, open for reading;
//   - the library's files the page's properties name (Block::files), each open for reading.
// Their handle values are on web.exe's command line: --al-block=<h> --al-textures=<h>,<h> --al-pak=<h>,
// with --al-cache=<directory> where Chromium may keep what it writes while it runs.
//
// The page's localStorage is kept by the parent, not by Chromium, which keeps nothing between runs
// here: the parent writes what was stored last time into `storage` before web.exe starts, and web.exe
// writes it there again, whole, each time the page has changed it (shim.js), for the parent to keep.
//
// Frames: web.exe acquires a texture's keyed mutex with key 0, copies the frame in, writes the
// frame's sequence number into textureSequence, releases with key 1 and bumps `frames`. The parent
// acquires whatever textures it can with key 1, keeps the one with the higher sequence and releases
// both with key 0. A frame that finds neither texture free is dropped (counted).
//
// Fields marked "written ... between two increments of `x`" are a sequence lock: `x` is odd while
// they are written, and a reader that saw it change keeps its old copy.
#pragma once
#include <windows.h>

#include <cstdint>

namespace animelogon::web::ipc {

// web.exe and its parents are installed together; web.exe refuses a block of another version.
constexpr uint32_t kVersion = 5;
constexpr uint32_t kTextures = 2;
constexpr uint32_t kRingFrames = 48000 * 2;  // two seconds of sound at 48 kHz
constexpr uint32_t kRingChannels = 2;
constexpr uint32_t kMaxPointer = 64;
constexpr uint32_t kMaxRegions = 32;
constexpr uint32_t kSpectrumBands = 128;  // as Wallpaper Engine's audio listener: 64 left, 64 right
constexpr uint32_t kMaxProperties = 256 * 1024;
constexpr uint32_t kMaxEntryBytes = 512;
constexpr int kMaxFps = 60;  // Chromium's own limit for windowless frames
constexpr uint32_t kMaxFiles = 16;
constexpr uint32_t kMaxFileName = 80;
// The most a page's localStorage takes as JSON. The page may store 5 MB counted as browsers count it
// (two bytes a character, shim.js); written out as JSON that is at most three times as long.
constexpr uint32_t kMaxStorage = 16 * 1024 * 1024;
// The most what plays takes as JSON, its cover's picture as a data: URL with it.
constexpr uint32_t kMaxMedia = 1024 * 1024;

// Block::flags.
constexpr uint32_t kIgnoreGpuBlocklist = 1;  // use the graphics card even where Chromium refuses it

// Block::state.
constexpr LONG kStarting = 0, kBrowser = 1, kDrawing = 2, kFailed = -1;

// Pointer::kind.
constexpr uint32_t kMove = 0, kDown = 1, kUp = 2, kLeave = 3, kWheel = 4;

struct Pointer {
    uint32_t kind = kMove;
    float x = 0, y = 0;  // CSS pixels of the view
    float delta = 0;     // kWheel: how far, in wheel notches (positive: away from the user)
};

// One of the library's files the page is given (files.h): its handle in web.exe, how long it is, and
// the name the page asks for it by, "<sha256>.<extension>" (files.h PageName).
struct File {
    uint64_t handle = 0;
    uint64_t size = 0;
    char name[kMaxFileName]{};
};

struct Region {
    float x = 0, y = 0, width = 0, height = 0;  // CSS pixels of the view
};

struct Block {
    // Written by the parent before web.exe starts.
    uint32_t version = kVersion;
    uint32_t width = 0, height = 0;  // device pixels
    float scale = 1;                 // device pixels per CSS pixel
    LUID adapter{};
    uint32_t flags = 0;
    char entry[kMaxEntryBytes]{};    // the page: a path in the pack, UTF-8
    char locale[16]{};               // "en-US" or "zh-CN"
    char language[16]{};             // the page's, as Wallpaper Engine names it: "en-us", "zh-chs", "zh-cht" or "ja-jp"
    uint32_t fileCount = 0;
    File files[kMaxFiles];

    // Written by the parent at any time.
    volatile LONG stop = 0;    // 1: close and end
    volatile LONG paused = 0;  // 1: stop drawing and tell the page it is paused
    volatile LONG fps = 60;    // the frame rate cap, 1..kMaxFps
    volatile LONG pointerWritten = 0;  // pointer events ever written; pointer[n % kMaxPointer]
    Pointer pointer[kMaxPointer];
    volatile LONG spectrumSequence = 0;  // spectrum written between two increments
    float spectrum[kSpectrumBands]{};
    volatile LONG propertiesSequence = 0;  // properties written between two increments
    uint32_t propertiesBytes = 0;
    char properties[kMaxProperties]{};  // a JSON object for wallpaperPropertyListener.applyUserProperties

    // What plays, for Wallpaper Engine's media listeners (shim.js): a JSON object (webhost.h Playing),
    // written between two increments of mediaSequence; none while it is 0. Left uninitialised as
    // `storage` is.
    volatile LONG mediaSequence = 0;
    uint32_t mediaBytes = 0;
    char media[kMaxMedia];

    // The page's localStorage, a JSON object of strings: the parent's before web.exe starts, then
    // web.exe's, written between two increments of storageSequence each time the page changes it.
    volatile LONG storageSequence = 0;
    uint32_t storageBytes = 0;
    // Left uninitialised (host.cpp builds the block by default-initialisation): the mapping comes
    // zeroed, and only the pages written are ever touched.
    char storage[kMaxStorage];

    // Written by web.exe.
    volatile LONG state = kStarting;
    volatile LONG heartbeat = 0;  // bumped about four times a second while its main thread runs
    volatile LONG frames = 0;
    volatile LONG64 textureSequence[kTextures]{};  // written while holding that texture
    volatile LONG64 dropped = 0;
    // The sequence the first frame drawn after the page loaded (or failed to) has; 0 until it has.
    volatile LONG64 loadedSequence = 0;
    volatile LONG softwareFrames = 0;  // frames Chromium drew without the graphics card
    volatile LONG unresponsive = 0;    // times the page's process stopped answering
    volatile LONG gone = 0;            // times the page's process ended
    volatile LONG listens = 0;         // 1 once the page has registered an audio listener
    volatile LONG audioChannels = 0, audioRate = 0;
    volatile LONG64 audioWritten = 0;  // sound frames ever written; ring[n % kRingFrames]
    float audio[kRingFrames * kRingChannels]{};
    volatile LONG regionsSequence = 0;  // regions written between two increments
    uint32_t regionCount = 0;
    Region regions[kMaxRegions];
    wchar_t error[256]{};
};

}  // namespace animelogon::web::ipc
