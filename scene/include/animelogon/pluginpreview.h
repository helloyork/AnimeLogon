// A signed plugin wallpaper (plugin.h) as the settings app shows it: its program in preview mode,
// started as the person using the app, its frames read back into bitmaps for the page.
//
// - The installed plugin is checked as the logon screen checks it (CheckInstalled) before its
//   program runs, and the program it starts is the one checked.
// - The program writes nothing of AnimeLogon's: preview mode has no state directory, and the
//   library it reads from is administrators-only. Its own log goes where it is told.
// - It plays no sound unless asked.
// - Values change while it runs (SetValues), as a scene preview's do (scenepreview.h).
#pragma once

#include <d3d11.h>

#include <memory>
#include <string>
#include <vector>

#include "animelogon/pluginipc.h"
#include "animelogon/wallpaper.h"

namespace animelogon::plugin {

struct Launch;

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
              const std::wstring &log, std::wstring *why);
    // Starts `launch` (pluginhost.h) as it is, in preview mode, on `device` or else a hardware device
    // of its own: what Open does once the plugin is checked, and what a test does with a test engine.
    bool Start(ID3D11Device *device, const Launch &launch, std::wstring *why);
    void SetValues(const std::string &values);
    // What it shows: the lock screen, or the sign-in screen with stand-in controls (pluginipc.h).
    void SetPhase(pluginipc::Phase phase, const pluginipc::Rect *mock = nullptr, uint32_t count = 0);
    // The newest frame the program drew, as a canonical bitmap (bitmap.h): the one before when no
    // new one has come since. False until the first, and once it has failed.
    bool Frame(std::vector<uint8_t> *bitmap, std::wstring *why);
    bool Failed(std::wstring *why) const;

private:
    struct State;
    std::unique_ptr<State> s_;
};

}  // namespace animelogon::plugin
