// A plugin wallpaper (plugin.h) as the settings app shows it: its program in preview mode,
// started as the person using the app, its frames read back into bitmaps for the page.
//
// - The installed plugin is checked as the logon screen checks it (CheckInstalled) before its
//   program runs, and the program it starts is the one checked.
// - The program writes nothing of AnimeLogon's: preview mode has no state directory, and the
//   library it reads from is administrators-only. Its own log goes where it is told.
// - It plays no sound unless asked (Open's `audio`), which it can only be when it starts.
// - Values change while it runs (SetValues), as a scene preview's do (scenepreview.h), and so do
//   what it shows (SetPhase) and the pointer over it (Point).
#pragma once

#include <d3d11.h>

#include <memory>
#include <string>
#include <vector>

#include "animelogon/pluginipc.h"
#include "animelogon/scenepieces.h"
#include "animelogon/wallpaper.h"

namespace animelogon::plugin {

struct Launch;

// One frame of the program's, read back: B G R A, premultiplied, rows top to bottom, no padding.
struct Layers {
    int width = 0, height = 0;
    std::vector<uint8_t> back;   // the whole picture: opaque on the lock screen, the characters over nothing on the sign-in screen
    std::vector<uint8_t> front;  // the characters alone, for the components to go under; empty when the frame has none
    // How far the layers of the plugin's picture cover each pixel of back (pluginipc.h Command::layerCount), B G R A as
    // the channels lie: R the lowest layer and those over it. The second one's are those from the fifth layer on, empty
    // with fewer. Both are for a plugin that has none, and on the sign-in screen.
    std::vector<uint8_t> cover[pluginipc::kCovers];
    std::vector<scene::PiecePixels> pieces;  // a scene's, for the components between them, the lowest first
    // Drawn once the program had been told the phase asked for last (SetPhase): a frame or two
    // after a change still shows the phase before it.
    bool current = true;
    // Where the program says it draws each part (pluginipc.h Status::drawn, slot for slot with what
    // SetParts gave), as it said when this frame was taken; a zero width for one not drawn.
    pluginipc::Rect drawn[pluginipc::kPartSlots]{};
};

class Preview {
public:
    // A program that has not drawn by then is taken as failed.
    static constexpr unsigned long long kFirstFrameMs = 60000;

    Preview();
    ~Preview();
    Preview(const Preview &) = delete;
    Preview &operator=(const Preview &) = delete;

    // Starts `wallpaper`'s program drawing `width` x `height` with `values` (EngineValues), as the
    // primary display would at `dpi`, writing its log to `log`.
    bool Open(const WallpaperInfo &wallpaper, int width, int height, unsigned dpi, const std::string &values,
              const std::wstring &log, bool audio, std::wstring *why);
    // Starts `launch` (pluginhost.h) as it is, in preview mode, on `device` or else a hardware device
    // of its own: what Open does once the plugin is checked, and what a test does with a test engine.
    bool Start(ID3D11Device *device, const Launch &launch, std::wstring *why);
    void SetValues(const std::string &values);
    // What it shows: the lock screen, or the sign-in screen with stand-in controls (pluginipc.h).
    void SetPhase(pluginipc::Phase phase, const pluginipc::Rect *mock = nullptr, uint32_t count = 0);
    // The pointer over it, in its pixels ((-1, -1) when outside), and whether the button is down.
    void Point(int x, int y, bool down);
    // How loud its sound may be, 0..1, when it was started with sound (pluginipc.h Command::soundLevel).
    void SetSoundLevel(float level);
    // Where the theme's parts go (plugin.h EngineParts), in its pixels.
    void SetParts(const std::vector<pluginipc::Part> &parts);
    // The newest frame the program drew: the one before when no new one has come since, `fresh`
    // saying which. Null until the first, and once it has failed. It is this preview's own and stays
    // as it is until the next call, which reads the next frame into the same buffers.
    const Layers *Frame(bool *fresh, std::wstring *why);
    bool Failed(std::wstring *why) const;

private:
    struct State;
    std::unique_ptr<State> s_;
};

}  // namespace animelogon::plugin
