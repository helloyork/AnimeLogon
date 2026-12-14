// A plugin's still for a theme's next screen (animelogon/plugin.h, prepare mode of contract 1).
// The engine picks the room that screen will show and draws it, so that what comes before its first
// frame -- the still that covers the screen, the sign-in background baked from it (bake.h), the other
// displays -- is the room the engine then draws.
//
// - After a screen that showed a plugin, once somebody has used their desktop for as long as the
//   plugin's <timing> says without a break, its engine moves that theme on to another room
//   ("advance"): once a screen at most, however many screens came before it was done.
// - A theme whose still for its plugin's version, its values and the room queued is not there has it
//   drawn for the room already queued ("keep"): a plugin just installed or updated, values changed,
//   or no still yet.
// - An engine whose picture changes with the time of day says, as it writes a still, how long after
//   it wants the room drawn again (pluginipc.h Status::prepareAgainMs): once that has passed, while
//   somebody uses the desktop, the room queued is drawn again ("again"), not sooner than
//   kPrepareAgainMinMs after, so that the still and the sign-in background keep up with the hour
//   until the next screen. An advance or a keep for the theme takes its place. A lock before then
//   comes up on the still in its older light, from which the engine may run on to now.
// - Like the scene stills (scenestills.h) it is drawn only while somebody uses the desktop, is begun
//   only with the display on (stillpace.h Display), and the bake waits for it. A lock stops it; an
//   advance it stopped is made at the next desktop. Nothing starts while an engine still has the
//   password screen (plugins.h Tend): both use the theme's state directory.
// - The engine writes the still into the theme's state directory. It is checked, made canonical
//   (bitmap.h) and written into the library (wallpaper.h PluginStillPath), then the room's revision
//   beside it (plugin.h ReadRoom), from which the plan and the settings app name the still. A theme
//   keeps one still.
// - What the engine remembers of themes and plugins no longer installed is deleted.
// - While the screen is locked the light may move on past the still: the engine then writes a fresh
//   one on the lock screen, which plugins.h takes in the same way (StorePluginStill).
#pragma once

#include <windows.h>

#include <map>
#include <optional>
#include <set>
#include <string>

#include "animelogon/pluginhost.h"
#include "plan.h"
#include "stillpace.h"

// Takes the still an engine wrote to `out` -- the contract's 32-bit top-down BMP of `width` x
// `height` -- into the library as theme `theme`'s still of plugin `pluginId` at `version`, with
// `values` and `revision` (wallpaper.h PluginStillPath), and the room record beside it; the theme
// keeps no other still. With `layers`, how many plugin.xml lists, what the engine wrote beside it of how far they
// cover it (pluginipc.h Command::layerCount) goes beside it there (wallpaper.h PluginStillCovers); a still without
// that is taken all the same. `path` gets the library's file. False, with `why`, when the file is not one
// the contract allows or could not be written. Prepare mode's stills come this way, and the ones an
// engine writes on the lock screen (plugins.h).
bool StorePluginStill(const std::wstring &theme, const std::wstring &pluginId, const std::wstring &version,
                      const animelogon::skin::Values &values, const std::wstring &out, int width, int height, LONG revision,
                      const std::string &room, size_t layers, std::wstring *path, std::wstring *why);

class PluginStills {
public:
    // Longer than any still takes: an engine's first run on a cold machine can be slow.
    static constexpr ULONGLONG kGiveUpMs = 60000;

    PluginStills() = default;
    ~PluginStills();
    PluginStills(const PluginStills &) = delete;
    PluginStills &operator=(const PluginStills &) = delete;

    // An appearance showed `plan`: each theme there whose wallpaper is a plugin is moved on to
    // another room once the desktop has been used long enough.
    void Shown(const plan::Plan &plan);
    // Starts the first still that is due, unless one is being drawn: an advance whose wait is over,
    // else a still `plan` names that is not there, or lacks the cover its components need. True while one is being drawn, so that the bake
    // waits for it. `device` is the overlay's, on whose graphics card the engine draws the still, as it
    // will the screen. `busy`: an engine has the password screen, and nothing starts.
    bool Want(const plan::Plan &plan, ID3D11Device *device, bool busy);
    // Once a turn of the parked wait. Without `atDesktop` a still being drawn stops. True when a still
    // has just been written, so that the background can be baked from it at once.
    bool Tick(bool atDesktop);

private:
    struct Job {
        std::wstring theme;
        plan::Wallpaper wallpaper;
        bool advance = false;
        bool again = false;  // drawn again as the engine asked (Status::prepareAgainMs)
    };
    bool Start(const Job &job, ID3D11Device *device);
    bool Finish(DWORD code);
    void Fail(const std::wstring &why);
    void DeleteOut();  // what the engine wrote, or an earlier one left, at `out_`
    unsigned WaitFor(const plan::Wallpaper &w);
    void Prune();

    // Themes shown since they last moved on, with the wallpaper they showed.
    std::map<std::wstring, plan::Wallpaper> due_;
    // Themes whose engine asked for their room drawn again, with the tick it is due at.
    std::map<std::wstring, ULONGLONG> again_;
    std::optional<Job> job_;
    animelogon::plugin::Engine engine_;
    std::wstring out_;  // where the engine writes the still
    ULONGLONG startedAt_ = 0, deskSince_ = 0;
    // Stills that could not be drawn, by path: not tried again until the overlay starts afresh.
    std::set<std::wstring> failed_;
    stillpace::Pace pace_;
    // <timing prepare_after_desktop_ms>, by plugin directory and version.
    std::map<std::wstring, unsigned> waits_;
    bool pruned_ = false;
};
