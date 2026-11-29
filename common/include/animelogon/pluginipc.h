// The wire between AnimeLogon and a plugin's engine (plugin.h): contract 1. The engine is
// built elsewhere and reads these same structures, so their layout is the contract itself -- fields
// are only ever added at the end, and a change that cannot be made so raises kContract.
//
// How the pieces travel, as for the scene renderer (scene/src/host.cpp): AnimeLogon creates two file
// mappings (Command, Status) and, for the modes that draw, two shared textures with keyed mutexes;
// it marks the handles inheritable and writes their values on the engine's command line after
// `--ipc`. The engine never creates any of them and never opens anything by name.
//
//   engine.exe --host|--prepare|--preview --contract 1 --package <dir> --state <dir>
//              --log <file> [--still-out <file>] --ipc <command> <status> [<back> <front>]
//
// Textures: B8G8R8A8_UNORM, premultiplied, RENDER_TARGET | SHADER_RESOURCE, SHARED_NTHANDLE |
// SHARED_KEYEDMUTEX, Command::width x height. The engine takes key 0, draws, releases key 1;
// AnimeLogon takes key 1 without waiting, copies, releases key 0. A frame not taken yet is not
// overwritten: the engine skips drawing rather than block its own loop.
//
// Back is the whole picture; front is only the characters, for the components to go between the
// two (Status::front says whether this frame has one).
//
// Host mode has a third texture, the furniture (Command::furniture), going the other way: AnimeLogon
// draws its components into it when the screen is woken, and the engine draws them into its own
// picture from then on, so that they stay while the plugin's picture does and leave with it.
#pragma once

#include <windows.h>

#include <cstdint>

namespace animelogon::pluginipc {

constexpr uint32_t kContract = 1;

enum class Mode : uint32_t { None = 0, Host = 1, Prepare = 2, Preview = 3 };

enum class Phase : uint32_t { Lock = 0, Credential = 1 };

// Status::state.
enum : LONG {
    kStarting = 0,  // loading; nothing drawn yet
    kFrames = 1,    // frames are arriving in the textures
    kTookOver = 2,  // host mode: the engine's own window is on screen; AnimeLogon's may go
    kFailed = 3,    // see Status::result and Status::error; the engine is leaving
    kPrepared = 4,  // prepare mode: the still is written and Status::room is final
    // Host mode, after kTookOver: nobody came to the password screen and the engine is back at its
    // idle picture, which it keeps showing, watching no input of its own, until it is stopped (it
    // then exits with 0). AnimeLogon covers the screen again, as it covers a new logon screen.
    kIdle = 5,
};

// Where the preview's stand-in sign-in controls are, in texture pixels. Slots, not a list, so that
// a host which knows fewer of them leaves the rest zero.
enum : uint32_t {
    kMockAvatar = 0,
    kMockUserName = 1,
    kMockPassword = 2,
    kMockOptions = 3,  // "Sign-in options"
    kMockCorner = 4,   // the power and accessibility buttons, bottom right
    kMockSlots = 8,
};

struct Rect {
    int32_t x = 0, y = 0, w = 0, h = 0;
};

constexpr uint32_t kValuesMax = 16384;

// AnimeLogon -> engine. What the engine reads more than once -- the values, the phase, the mock
// rectangles -- is written between two increments of `sequence`, odd while writing, so the engine
// copies them only when it reads the same even number before and after. `wake` and `stop` are
// written by themselves.
struct Command {
    uint32_t contract = kContract;
    uint32_t size = sizeof(Command);
    uint32_t mode = 0;               // Mode
    uint32_t width = 0, height = 0;  // the textures; the still, for prepare
    uint32_t dpi = 96;
    LUID adapter{};                  // the textures' adapter; zero for the default one
    float fps = 60;                  // the frame rate cap; 0 for the display's own
    uint32_t quality = 0;            // reserved: RenderQuality
    uint32_t advance = 0;            // prepare: 1 draws the next room, 0 keeps it
    uint32_t audio = 0;              // preview: 1 lets voice and music play
    uint64_t insertAfter = 0;        // host: AnimeLogon's window on the primary display
    volatile LONG stop = 0;          // nonzero: leave now
    volatile LONG running = 1;       // reserved: 0 holds the last frame
    volatile LONG wake = 0;          // host: nonzero once woken; take over
    volatile LONG sequence = 0;
    uint32_t phase = 0;              // preview: Phase
    uint32_t mockCount = 0;
    Rect mock[kMockSlots]{};
    // Preview: the pointer over it, in texture pixels, and whether the button is down. Written like
    // `sequence`, once per event; the engine reads the newest state once a frame.
    volatile LONG pointerSequence = 0;
    int32_t pointerX = 0, pointerY = 0;
    uint32_t pointerDown = 0;
    uint32_t valuesBytes = 0;
    char values[kValuesMax]{};  // UTF-8 `key=value` lines: the theme's values for the plugin's settings
    // Host: the furniture, the components as they stand at the wake. The value of an inheritable
    // texture handle -- B8G8R8A8_UNORM premultiplied, Command::width x height, SHARED_NTHANDLE |
    // SHARED_KEYEDMUTEX -- passed in the handle list but not on the command line; 0 for none.
    // AnimeLogon takes key 0, draws the components, releases key 1, then writes `wake`. An engine
    // that draws them takes key 1 when it sees the wake, copies them, releases key 0, draws them into
    // its picture from that frame on, and says so in Status::furniture before kTookOver. Added at the
    // end, so `size` tells an engine whether it is there.
    uint64_t furniture = 0;
};
static_assert(sizeof(Command) == 16624 && offsetof(Command, furniture) == 16616, "the contract's Command layout");

// Engine -> AnimeLogon.
struct Status {
    uint32_t contract = kContract;
    uint32_t size = sizeof(Status);
    volatile LONG state = kStarting;
    volatile LONG frames = 0;        // frames released to AnimeLogon (key 1)
    volatile LONG heartbeat = 0;     // moved on by the engine's frame thread, at least once a second
    volatile LONG front = 0;         // 1: the frame just released has a front layer
    volatile LONG roomRevision = 0;  // prepare: moved on whenever the next screen's picture changes
    volatile LONG wakeSeen = 0;      // host: the Command::wake value acted on
    uint64_t tookOverTick = 0;       // host: GetTickCount64 when kTookOver was set
    HRESULT result = S_OK;
    char room[64]{};                 // what is drawn now (host, preview) or next (prepare)
    wchar_t error[512]{};
    // Host: -1 unless the engine draws the furniture (Command::furniture) into its picture. From the
    // wake on, when it does, how much of them shows, in thousandths: 1000 while its picture is up,
    // falling to 0 as that picture leaves. Set before kTookOver, so that AnimeLogon, seeing kTookOver
    // with this at 0 or more, knows its components are on the engine's window already and goes at
    // once instead of fading them out over the frame it has. AnimeLogon writes -1 when it makes the
    // mapping; it fits where the structure had padding, so `size` does not change and the -1 is
    // what tells an engine that knows nothing of it.
    volatile LONG furniture = -1;
};
static_assert(sizeof(Status) == 1136 && offsetof(Status, furniture) == 1132, "the contract's Status layout");

// How an engine ends.
constexpr DWORD kExitNotWoken = 0;    // nobody woke the screen: told to stop, or the device was lost
constexpr DWORD kExitNoDevice = 2;    // no Direct3D device at the start
constexpr DWORD kExitDismissed = 3;   // woken, and the screen has gone by
constexpr DWORD kExitBadCall = 4;     // the command line or the mappings were unusable

}  // namespace animelogon::pluginipc
