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
// two (Status::front says whether this frame has one). For a plugin whose plugin.xml has <layers>, front
// carries instead how far each of them covers each pixel of back (Command::layerCount), and AnimeLogon
// shows back itself again there, over the components under the layer.
//
// Host mode has another texture, the furniture (Command::furniture), going the other way: AnimeLogon
// draws its components into it when the screen is woken, and the engine draws them into its own
// picture from then on, so that they stay while the plugin's picture does and leave with it.
//
// In host mode --still-out names where the engine may write a fresh still of the room it draws while
// the screen is locked (Status::stillSequence), which prepare mode would only draw at the desktop.
//
// Parts (Command::parts) are things the engine draws that the person places on a page of the theme
// as they place components: AnimeLogon says where each goes, the engine draws it there and says where
// it drew it (Status::drawn). A theme has two pages, the lock screen and the sign-in screen, which a
// Phase names; the wire carries a page for every part, whichever pages plugin.h lets parts be on.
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

// The layers of the engine's picture (plugin.xml <layers>): their cover is in as many textures as it takes, a
// channel for each (Command::layerCount).
constexpr uint32_t kCoverChannels = 4, kCovers = 2, kLayerSlots = kCovers * kCoverChannels;
constexpr uint32_t CoversOf(uint32_t layers) { return (layers + kCoverChannels - 1) / kCoverChannels; }
// After the path of --still-out: where the still's cover is written, the lowest four layers' and the rest's.
constexpr const wchar_t *kCoverSuffixes[kCovers] = {L".cover", L".cover2"};

constexpr uint32_t kValuesMax = 16384;
// Command::soundDevice, in characters with its ending 0. An endpoint id is about 55 characters.
constexpr uint32_t kSoundDeviceMax = 256;

// A part of the theme's (plugin.xml <part>), as Command::parts carries it.
constexpr uint32_t kPartSlots = 8;
enum : uint32_t {
    // `box` is where AnimeLogon places the part. Without it the engine places the part as it would
    // by itself, as it does until the person first moves it.
    kPartPlaced = 1,
};
struct Part {
    // The part's name in the theme, printable ASCII ending in 0. Each slot's is its own: today the
    // <part id> of plugin.xml, as a theme has each part once; `kind` says which <part> it is.
    char id[32]{};
    uint32_t kind = 0;   // which <part> of plugin.xml, from 0 in the order it lists them
    uint32_t page = 0;   // Phase: the page it is on, the lock screen (0) or the sign-in screen (1)
    uint32_t flags = 0;  // kPart*
    uint32_t reserved = 0;
    Rect box{};          // where it goes, in texture pixels, when kPartPlaced; it may run past the edges
};
static_assert(sizeof(Part) == 64, "the contract's Part layout");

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
    LUID adapter{};                  // the textures' adapter, the still's for prepare; zero for the default one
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
    // The theme's parts, `partCount` slots of `parts`. Written like `values`, between two increments
    // of `sequence`: fixed for the run in host and prepare modes, changed as the person moves them in
    // preview. Added at the end, so `size` tells an engine whether they are there.
    uint32_t partCount = 0;
    uint32_t partsReserved = 0;
    Part parts[kPartSlots]{};
    // The engine's sound: `soundLevel`, `voiceLevel` and `soundDevice` below, and `audio` above for a
    // preview. AnimeLogon decides whether a plugin is heard, how loud and where, as it decides for its
    // own sound, and each of these fields carries one of its sound settings (settings.ini, whose keys are
    // public) as AnimeLogon applies it; the engine's own settings decide what it plays, and how loud its
    // voice and its music are against each other. The levels are worked out by AnimeLogon -- its volume,
    // its switch, giving way to other programs -- so the engine only multiplies by them, and a change to
    // how they are worked out is made in AnimeLogon alone. Each was added at the end, so an engine finds
    // it only where `size` reaches it; with one missing, from an older AnimeLogon, the engine does as
    // the field says. Every AnimeLogon that runs plugins (1.2.0 on) has both levels.
    //
    // How loud the engine's own sound -- its music and the rest, and its voice too while `voiceLevel` is
    // not there -- may be, in thousandths of what its own settings make it: settings.ini `audio`,
    // `audio_volume` and `video_audio_yield`. Host: 0 with AnimeLogon's sound switched off and its volume
    // otherwise. Host and preview (a preview started with `audio`): falling to 0 while another program
    // makes sound on the output and coming back once that has stopped. It moves over fractions of a
    // second, as a fade, and the engine applies it as it reads it, every frame. Written by itself. 1000
    // until AnimeLogon first writes it, and in prepare mode.
    volatile LONG soundLevel = 1000;
    uint32_t soundReserved = 0;
    // How loud a voice -- a character speaking -- may be, in thousandths of what the engine's own
    // settings make it: as `soundLevel`, but never falling for another program's sound (settings.ini
    // `audio` and `audio_volume`). A voice is not background: the person hears it over whatever else
    // plays, which only the music gives way to. Host: 0 with AnimeLogon's sound switched off and its
    // volume otherwise; preview: 1000. Written by itself. An engine that finds it missing applies
    // `soundLevel` to its voice as well.
    volatile LONG voiceLevel = 1000;
    uint32_t voiceReserved = 0;
    // Host: the output device chosen in AnimeLogon's sound settings, settings.ini `audio_device` as it
    // stands: the endpoint id Windows gives it (IMMDevice::GetId), ending in 0; empty when none is chosen
    // (`auto`). The engine's sound -- its music and its voice -- goes there while it is connected, as
    // AnimeLogon's own does, so that a person who chose speakers hears the plugin from the speakers.
    // While it is not connected, and when it is empty, the engine plays where it would by itself (the
    // signed-in person's default output). Written once, before the engine starts; empty in preview and
    // prepare, where nothing is chosen for the engine. Missing, from AnimeLogon 1.2.1 or older, the
    // engine in host mode may read `audio_device` from %ProgramData%\AnimeLogon\settings.ini itself
    // (UTF-8 `key = value` lines, `#` or `;` beginning a comment; `auto`, or no such line, is none),
    // which is what this field would say: an engine that follows the setting then follows it under that
    // AnimeLogon too.
    wchar_t soundDevice[kSoundDeviceMax]{};
    // The layers plugin.xml lists (<layers>), for the components that lie under them: 0, or how many it
    // lists when AnimeLogon wants their cover with each frame. Fixed for the run. In host mode it is wanted
    // only when a component lies under a layer, as it takes the engine work and nothing else needs it; in
    // prepare mode and in a preview always.
    //
    // The cover is how much of each pixel of back, as it is seen, belongs to a layer or to one over it:
    // channel k of the front texture -- R for the lowest layer in plugin.xml, then G, B and A -- is layer k
    // and those over it together, 0 to 255, never more than the channel before it; 0 in the channels past
    // layerCount. So a character behind a desk is in R wherever either is seen, and the desk alone in G;
    // where the desk hides the character nothing of the character counts. It covers what lies on the lock
    // screen with the frame it comes with, light and all, so what only adds light is no part of it. The
    // engine draws it into front, under the same keys, and says 2 in Status::front; a frame without one
    // says 0, and then the components lie over everything.
    //
    // With more than four layers the fifth and those after it are in the channels of `cover2` likewise, a texture
    // as front is, under the same keys: its R is never more than front's A. Status::front speaks for both.
    //
    // The still has a cover too, in prepare mode and where host mode writes a fresh one: a bitmap as the
    // still is, laid out and sized alike, whose B, G, R and A are the channels above, at the path of
    // --still-out with `.cover` after it, and with more than four layers another with `.cover2` after it. They
    // are put in place before the still is.
    uint32_t layerCount = 0;
    uint32_t layersReserved = 0;
    // Host: the components under each layer and over the one below it, as `furniture` carries those over
    // all the layers: handles of the same kind, handed over and taken the same way, at the same wake; 0
    // where no component lies. With layerCount 0 they are all 0, and `furniture` carries every component.
    // The engine draws those of `under[k]` into its picture where its layer k and those over it leave the
    // picture free -- each pixel of them times 1 minus what layer k's channel of the cover says at that
    // moment -- from the lowest up, then `furniture`. Status::furniture speaks for all of them.
    uint64_t under[kLayerSlots]{};
    // The cover of the fifth layer and those after it (layerCount): the value of an inheritable handle of a
    // texture as front is, in the handle list but not on the command line. 0 with four layers or fewer, and in
    // prepare mode, where the engine writes files.
    uint64_t cover2 = 0;
    // Host, after kTookOver: nonzero while AnimeLogon's screen comes back over the engine's window, from
    // before the first of it shows until the engine is asked to leave; 0 again when it went away before it
    // had covered that window, which then has the password screen as before. Meanwhile the engine draws on
    // and leaves its window where it is among the others: one that keeps its window on top of the rest does
    // not put it above AnimeLogon's. Written by itself. Added at the end, so `size` tells an engine whether
    // it is there; with an engine that does not know it, AnimeLogon puts its own windows on top again.
    volatile LONG covering = 0;
    uint32_t coveringReserved = 0;
};
static_assert(sizeof(Command) == 17760 && offsetof(Command, covering) == 17752 && offsetof(Command, furniture) == 16616 && offsetof(Command, parts) == 16632 &&
                  offsetof(Command, soundLevel) == 17144 && offsetof(Command, voiceLevel) == 17152 &&
                  offsetof(Command, soundDevice) == 17160 && offsetof(Command, layerCount) == 17672 && offsetof(Command, under) == 17680 &&
                  offsetof(Command, cover2) == 17744,
              "the contract's Command layout");

// Engine -> AnimeLogon.
struct Status {
    uint32_t contract = kContract;
    uint32_t size = sizeof(Status);
    volatile LONG state = kStarting;
    volatile LONG frames = 0;        // frames released to AnimeLogon (key 1)
    volatile LONG heartbeat = 0;     // moved on by the engine's frame thread, at least once a second
    // What front holds with the frame just released: 0 nothing, 1 a front layer, 2 the cover of plugin.xml's
    // layers (Command::layerCount).
    volatile LONG front = 0;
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
    // Where the engine draws each part, slot for slot with Command::parts, in texture pixels; a zero
    // width for one it does not draw now, as a part of the page not shown. Written between two
    // increments of `partsSequence`, odd while writing. The settings app shows the parts there for
    // the person to move; the logon screen does not read it.
    volatile LONG partsSequence = 0;
    // Prepare: 0, or how long after this still the engine wants the room it queued drawn again,
    // in milliseconds, for a picture that changes with the time of day. AnimeLogon draws it again
    // once that long has passed, while somebody uses the desktop, and not sooner than
    // kPrepareAgainMinMs after; an advance due first takes its place. It fits where the structure had
    // padding, which AnimeLogon writes 0, so an engine that knows nothing of it asks for nothing.
    uint32_t prepareAgainMs = 0;
    Rect drawn[kPartSlots]{};
    // Host, before the wake: a still the engine wrote to --still-out because the one the screen came
    // up on no longer shows what it draws -- the light moved on while the screen stayed locked, or the
    // room went over to the other side of the day. The room it draws now, lit for now, as prepare mode
    // would draw it. The engine first puts the still in place -- written under another name and
    // renamed over --still-out, so that it is never read half written -- then writes `stillRevision`
    // and `stillRoom`, that still's revision and room as `roomRevision` and `room` are a prepared
    // one's, between two increments of `stillSequence`: odd while it writes them, even once both are.
    // AnimeLogon takes it into the library as the theme's still and bakes the sign-in background from
    // it at once, so that the password screen behind the wake shows the room on the screen.
    // Only an engine given --still-out in host mode writes these, and only where the Status AnimeLogon
    // made reaches them: its `size` as AnimeLogon wrote it, read before the engine writes its own.
    // An engine writes one for a room at most once every kPrepareAgainMinMs. Added at the end.
    volatile LONG stillSequence = 0;
    volatile LONG stillRevision = 0;
    char stillRoom[64]{};
};
constexpr uint32_t kPrepareAgainMinMs = 2 * 60 * 1000;
static_assert(sizeof(Status) == 1344 && offsetof(Status, furniture) == 1132 && offsetof(Status, prepareAgainMs) == 1140 &&
                  offsetof(Status, drawn) == 1144 && offsetof(Status, stillSequence) == 1272 &&
                  offsetof(Status, stillRoom) == 1280,
              "the contract's Status layout");

// How an engine ends.
constexpr DWORD kExitNotWoken = 0;    // nobody woke the screen: told to stop, or the device was lost
constexpr DWORD kExitNoDevice = 2;    // no Direct3D device at the start
constexpr DWORD kExitDismissed = 3;   // woken, and the screen has gone by
constexpr DWORD kExitBadCall = 4;     // the command line or the mappings were unusable

}  // namespace animelogon::pluginipc
