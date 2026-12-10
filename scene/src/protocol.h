#pragma once
#include <windows.h>
#include <cstdint>
#include "animelogon/scenepieces.h"
#include "animelogon/scenestage.h"
namespace animelogon::scene::ipc {
// The parent and scene.exe are installed together; a renderer refuses a command of another version.
constexpr uint32_t kVersion = 11;
// The words of the state data, in this order, as the command carries them.
constexpr const wchar_t *kBatteryStates[] = {L"none", L"charging", L"discharging", L"plugged"};
constexpr const wchar_t *kPowerSources[] = {L"none", L"battery", L"mains"};
constexpr const wchar_t *kMediaStates[] = {L"none", L"playing", L"paused"};
// What Command::importing asks for: a scene drawn from its library files (0), a package's files
// turned into the library's first (kImportScene), or no scene at all but a component's Lottie
// animation drawn into frames (kBakeLottie, lottiebake.h DrawLottieFiles), which needs no graphics
// card and leaves the shared textures alone; or a scene being made (kLiveScene), whose input is no
// files but the updates that make and change it while it is drawn (liveupdates.h). A live scene has no
// video, so it is given no video texture.
constexpr uint32_t kImportScene = 1, kBakeLottie = 2, kLiveScene = 3;
struct Command {
    uint32_t version = kVersion, width = 0, height = 0, inputBytes = 0, outputBytes = 0, importing = 0;
    LUID adapter{};
    // How the scene is drawn (settings.h RenderSettings): the quality, the video memory limit in MB
    // (0: chosen from the graphics card) and the particle density in percent. For the automatic
    // quality, the tier the import trial chose.
    uint32_t quality = 0, videoMemory = 0, particles = 100;
    // The pieces the shared texture has room for beside the frame (scenepieces.h).
    uint32_t room = 0;
    uint32_t calibrated = 0, startFps = 60;
    float startScale = 1;
    volatile LONG stop = 0, running = 0, sequence = 0;
    volatile LONG redraw = 0;
    volatile LONG videoSequence = 0;
    // Written between two increments of `sequence`: odd while the parent writes.
    float fps = 60;  // the frame rate cap for now, frames a second
    double time = 0;
    float day = 0, wake = 0, battery = -1, progress = -1;
    float audio[4]{}, audioSmoothed[2][4]{};
    uint32_t month = 1, batteryState = 0, powerSource = 0, mediaState = 0;
    uint32_t fit = 0;  // how the stage lies on the display (settings.h Scaling), and the point of it fill keeps in view
    float focusX = .5f, focusY = .5f;
    // Framing::displays: left, top, right and bottom of each, in fractions of the canvas.
    uint32_t displayCount = 0;
    float displays[scenegraph::kMaxWallDisplays][4]{};
    // The ids of the nodes the scene's pieces begin with, each ended by a line feed.
    uint32_t piecesBytes = 0;
    char pieces[kMaxPieces * 33]{};
    uint32_t valuesBytes = 0;
    char values[16384]{};
};
struct Status {
    volatile LONG state = 0, frames = 0;
    volatile LONG sequence = 0;
    // The pieces of the frame in the shared texture, written while the frame is held.
    PiecesDrawn pieces;
    HRESULT result = S_OK;
    uint32_t normalizedBytes = 0;
    float milliseconds = 0, scale = 1, fps = 60;
    // The video memory the scene's textures take, and how many mipmap levels were left out of
    // them to keep within the limit.
    uint64_t textureBytes = 0;
    uint32_t reducedLevels = 0;
    wchar_t error[512]{};
    // A live scene's. How much of the updates has been read (liveupdates.h), so that the parent may write
    // there again; the newest update done with, shown or refused; and the one the frame in the shared
    // texture was drawn after, written while the frame is held.
    volatile LONG64 taken = 0;
    volatile LONG applied = 0, shown = 0;
    // The newest update refused, and why: the text is written first.
    volatile LONG refused = 0;
    wchar_t refusal[512]{};
    // The graphics card's memory this process uses, every picture, effect and frame of it together.
    volatile LONG64 videoMemoryUsed = 0;
};
}  // namespace animelogon::scene::ipc
