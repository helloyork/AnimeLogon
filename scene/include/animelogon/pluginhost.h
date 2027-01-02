// A plugin's engine (plugin.h) as a child process: started with the wire of pluginipc.h,
// its frames taken from the two shared textures into textures it cannot reach, and stopped.
//
// Unlike the scene renderer (scenehost.h) the engine is not sandboxed: it is a program an
// administrator chose to install, warned that it gets the whole computer, and it runs with the
// starting process's own token on its own desktop, because in host mode it takes the logon screen
// over and draws the password screen itself. What still holds:
// - it is in a job that ends it when this side goes, so it never outlives the process watching it;
// - it inherits exactly the handles it is given, and opens nothing of AnimeLogon's by name;
// - everything it writes into the shared memory is read as untrusted numbers and copied text.
#pragma once

#include <d3d11.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/pluginipc.h"

namespace animelogon::plugin {

struct Launch {
    std::wstring exe;      // the engine, inside the installed plugin
    std::wstring package;  // the installed plugin's directory, which the engine only reads
    std::wstring state;    // where it keeps what it remembers between screens; empty in preview
    std::wstring log;      // its log file
    pluginipc::Mode mode = pluginipc::Mode::Host;
    // The textures: the primary display's pixels in host mode. In prepare mode, which has none, the
    // still's size.
    int width = 0, height = 0;
    unsigned dpi = 96;
    float fps = 60;              // the frame rate cap; 0 for the display's own
    uint32_t quality = 0;        // RenderQuality
    uint64_t insertAfter = 0;    // host: the window it puts its own beneath when it takes over
    bool advance = false;        // prepare: queue another room for the next screen, not keep the one queued
    bool audio = false;          // preview: let its voice and music play
    // Host: the output device chosen in the sound settings (pluginipc.h Command::soundDevice), an
    // endpoint id; empty for none. One too long for the wire is left out, as if none were chosen.
    std::wstring soundDevice;
    // Prepare: where it writes the still of the room queued. Host: where it may write a fresh still of
    // the room it draws, before the wake (pluginipc.h Status::stillSequence).
    std::wstring stillOut;
    std::string values;          // UTF-8 `key=value` lines, at most pluginipc::kValuesMax bytes
    // How many layers plugin.xml lists (<layers>), when their cover is wanted with each frame, and in prepare
    // mode with the still; 0 for none (pluginipc.h Command::layerCount).
    uint32_t layers = 0;
    // Host: the layers that components lie directly under, a bit for each from the lowest: those are handed over
    // apart at the wake (Command::under).
    uint32_t under = 0;
    std::vector<pluginipc::Part> parts;  // the theme's parts (plugin.h EngineParts), at most kPartSlots
    std::wstring extra;          // further arguments, for a test engine
    // The engine's process is made on a thread of its own (making.h), and Engine::Arrive says when it is
    // there: for the lock screen, which must not wait.
    bool aside = false;
};

class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    // Makes the wire on `device`'s adapter and starts the engine. False, with `why`, if it could not
    // be started; it is then not running. Prepare mode draws nothing on the device and needs none.
    // With Launch::aside, true means only that its process is being made: until it has arrived there is
    // no pid, and it has not exited, drawn or said anything.
    bool Start(ID3D11Device *device, const Launch &launch, std::wstring *why);
    // Nonblocking. An engine made aside does not run until this has said once that it is here. Failed,
    // with `why`: it could not be made, and is not started any more.
    enum class Arrival { Waiting, Here, Failed };
    Arrival Arrive(std::wstring *why);
    // Asks it to leave and waits up to `waitMs`; ends it if it is still there. One still being made is
    // not waited for: it is ended, without having run, once it is made.
    void Stop(DWORD waitMs = 1000);
    // Only asks it to leave: Exited says when it has, and Stop is still to be called then.
    void AskToStop();
    // The host's screen comes back over the engine's window, or no longer does (Command::covering).
    void ComeBackOver(bool on);
    // Ends it at once.
    void Kill();
    bool Started() const;
    // Whether it has exited, and how.
    bool Exited(DWORD *code = nullptr) const;
    DWORD pid() const;

    // Nonblocking: takes a frame the engine released, back and (when the engine says the frame has
    // one) front, into textures of this side's own. True when there was a new frame.
    bool Poll();
    ID3D11ShaderResourceView *Back() const;   // null until the first frame
    ID3D11ShaderResourceView *Front() const;  // null while the newest frame has no front layer
    // How far its layers cover it, the lowest four and, as `n` 1, the rest; null while it came without that.
    ID3D11ShaderResourceView *Cover(uint32_t n = 0) const;
    int width() const;
    int height() const;
    unsigned taken() const;  // frames taken so far

    // What the engine says of itself.
    LONG state() const;
    LONG frames() const;
    LONG heartbeat() const;
    std::wstring error() const;  // Status::error, copied out; empty if none
    std::string room() const;
    LONG roomRevision() const;  // prepare: the revision of the room queued
    uint32_t prepareAgainMs() const;  // prepare: Status::prepareAgainMs, 0 for none
    // Host: the newest still the engine wrote to Launch::stillOut on the lock screen (Status::still*):
    // its sequence (even, above 0), revision and room. False while there is none, or while one is
    // being written.
    bool HostStill(LONG *sequence, LONG *revision, std::string *room) const;

    // Host mode: tells it the screen was woken, so it takes over. First `furniture` draws the
    // components onto the surface given, which is the furniture texture (pluginipc.h
    // Command::furniture), cleared, the textures' size; the engine draws them into its picture from
    // then on, if it can. Whatever `furniture` draws, or nothing, goes. With components under its layers
    // (Launch::under) it is called once for each of those too, `under` the layer, and -1 for those over all.
    using Furniture = void (*)(IDXGISurface *surface, UINT width, UINT height, int under, void *context);
    void Wake(Furniture furniture = nullptr, void *context = nullptr);
    // After a takeover: whether the engine draws the components handed to it at the wake.
    bool HasFurniture() const { return furniture() >= 0; }
    LONG furniture() const;  // Status::furniture
    bool TookOver() const { return state() == pluginipc::kTookOver; }
    // Replaces the values it draws with.
    void SetValues(const std::string &values);
    // Host mode: how loud its own sound may be, 0..1 (pluginipc.h Command::soundLevel), and its voice
    // (Command::voiceLevel).
    void SetSoundLevel(float level);
    void SetVoiceLevel(float level);
    // Preview mode: what it shows (the lock screen, or the sign-in screen with stand-in controls at
    // `mock`, pluginipc.h kMock* slots, in texture pixels), and the pointer over the preview.
    void SetPhase(pluginipc::Phase phase, const pluginipc::Rect *mock = nullptr, uint32_t count = 0);
    void Point(int x, int y, bool down);
    // Replaces where the theme's parts go (pluginipc.h Command::parts).
    void SetParts(const std::vector<pluginipc::Part> &parts);
    // Where the engine says it draws each part now (Status::drawn), slot for slot, a zero width for
    // one it does not draw. False, leaving `drawn` alone, while it is being written.
    bool Drawn(pluginipc::Rect drawn[pluginipc::kPartSlots]) const;

private:
    struct State;
    void Drop();
    std::unique_ptr<State> s_;
};

// One line for a log: what an engine's exit code means.
std::wstring DescribeExit(DWORD code);
// Whether an engine that has taken the screen over left as it may: woken and gone by (3), or told to
// stop (0). It may leave at any moment after the takeover, even while the lock screen is still fading
// out over its window. Before a takeover any exit is a failure, whatever its code, but for the one below.
bool LeftAsItMay(DWORD code);
// Whether an engine that left before anybody woke the screen may have left because the logon screen
// went: with exit code 0, while another desktop than the logon screen's was in front. Windows signing
// in by itself looks like that, and so does Windows' own lock screen in front of a screen still locked:
// only how the lock ends tells them apart.
bool MayHaveLeftWithTheScreen(DWORD code, bool woken, bool logonDesktopInFront);

}  // namespace animelogon::plugin
