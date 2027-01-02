// A plugin's engine on the logon screen (animelogon/plugin.h, animelogon/pluginhost.h, host
// mode of contract 1). One engine per appearance at most: the primary display's plugin, else the
// first display's.
//
// - The screen is covered with the plugin's still (plan.h), as with any picture. Begin then verifies
//   the installed plugin again and starts its engine on this desktop, beneath our windows. Its
//   frames take over from the still with a crossfade once they come; until then the still stays, up
//   to kFirstFrameMs -- a cold machine's first run has been seen to take 44 s.
// - The engine's process is made aside (making.h): while Windows starts, that alone has taken ten
//   seconds for a library on another drive. The screen draws and answers meanwhile, and no time limit
//   counts until the engine runs. A screen that is woken or ends first lets go of it: it never runs,
//   and that is no failure.
// - A failure leaves the still for the rest of the lock: the engine exits or says it failed, or no
//   new frame for kStallMs while its desktop is on the glass. It is not while the display is dark, nor
//   while another desktop is in front: where Windows' own lock screen is not turned off, it comes up on
//   the user's desktop, over the logon screen's, and stays until somebody dismisses it.
// - Nobody has to wake the screen for it to go: Windows may sign in by itself. The engine sees that for
//   itself and may leave, with exit code 0, before the overlay does. One that leaves like that while
//   another desktop is in front is judged when the lock ends (End): it ended as it should if the logon
//   screen went, and failed if the screen was still locked.
// - Three locks in a row that failed, and it is not started again until the settings app asks for
//   another try (--retry-wallpaper), another version is installed or the theme stops showing it. A
//   first frame that never came is not counted.
// - The components go between the engine's two layers: back (the whole picture), the components,
//   then front (only its characters), when the frame has one.
// - Woken, with the engine drawing on the primary display: Wake tells it and the screen's own wake
//   transition does not run. The engine puts its window beneath ours and says it took over; ours
//   go at once. If it has not within kHandoverMs, it is ended and the screen gives way as any
//   theme's does.
// - The wake goes to the engine as ours begin to give way, and with it the components on the primary
//   display as they stand then (pluginipc.h Command::furniture). An engine that draws them into its own
//   picture keeps them there while that picture stays and lets them leave with it, so once it took
//   over, the primary display's window goes at once (Presenter::HidePrimary). With one that does not,
//   ours fade out over its window as the theme says, components and all.
// - The components come in with the engine's first frame rather than with the still before it, as
//   they would with the picture the engine draws (FirstFrameDue); not later than kEntranceWaitMs
//   after the screen came up, whatever the engine does.
// - After a takeover the engine has the password screen until it exits (it does once the desktop
//   is reached). It may also leave straight away, even before ours have faded out over its window:
//   with exit code 3 or 0 that is an end as it should be, not a failure. The parked overlay watches it (Tend): no heartbeat for kHeartbeatMs ends it, and
//   Windows' own screen shows, counted as dismissed as any abnormal ending is. Failing on the password
//   screen -- no heartbeat, or an exit code other than 3 or 0 -- counts towards the three locks in a
//   row as failing before the wake does: a lock ends the run of failures only once its engine is gone
//   without failing. An engine back at its idle picture with nobody there (Idle) has the screen
//   covered again, as a new logon screen is; it is replaced by a fresh one then.
// - Its own sound is its own: AnimeLogon's background music does not play with it (plan.h).
// - A plugin the settings app has disabled (settings.h `disabled_plugins`) is not started: its theme
//   keeps the still, and wakes as any theme does.
// - How each run ended goes into plugin-runs.ini (plugin.h RecordRun), which the settings app lists.
// - Before the wake the engine may write a fresh still of the room it draws (pluginipc.h
//   Status::stillSequence): the light moved on while the screen stayed locked, so the still the
//   screen came up on, and the sign-in background baked from it at the desktop, show another light.
//   It is taken into the library as prepare mode's are (pluginstills.h StorePluginStill) and the
//   background is baked from it at once, off the screen's thread, so that the password screen behind
//   the wake is the room on the screen: Windows fades its credential screen's background over to a
//   lock screen picture changed while it is locked (the agent sets it, animelogon/signin.h). One
//   every kStillGapMs at most; none after the wake, when the password screen is in view.
#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <thread>

#include "animelogon/pluginhost.h"
#include "animelogon/settings.h"
#include "plan.h"
#include "presenter.h"

class Plugins {
public:
    static constexpr ULONGLONG kFirstFrameMs = 60000;
    // A frame of well over a second has been seen from a working engine, on integrated graphics at
    // 2880x1800: these tell one that is stuck from one that is slow. Until kStallMs is up the last frame
    // stays, with the components over it, which looks like the still that follows; until kHandoverMs is,
    // somebody waits for the password box.
    static constexpr ULONGLONG kStallMs = 5000;
    static constexpr ULONGLONG kHandoverMs = 3000;
    static constexpr ULONGLONG kHeartbeatMs = 10000;
    // How long an engine may stay on after the screen was used (signed in, unlocked) before it is
    // stopped: it leaves by itself as soon as its desktop is not the one on the glass.
    static constexpr ULONGLONG kAfterUseMs = 15000;
    static constexpr ULONGLONG kFadeMs = 400;
    static constexpr ULONGLONG kEntranceWaitMs = 2000;
    static constexpr ULONGLONG kPartMs = 1000;
    // At most one still from the lock screen this often, whatever the engine writes.
    static constexpr ULONGLONG kStillGapMs = 30000;
    static constexpr const wchar_t *kHostStillName = L"host-still.bmp";

    Plugins() = default;
    ~Plugins();
    Plugins(const Plugins &) = delete;
    Plugins &operator=(const Plugins &) = delete;

    // Before the screen is covered: the plugin this appearance plays, if any.
    void Prepare(const plan::Plan &plan);
    // Once the screen is covered: starts the engine. `fps` is the frame rate cap for this lock
    // (settings.h FrameRateNow); the still picture setting keeps the still. `soundDevice` is the output
    // device chosen in the sound settings (AudioSettings::device), empty for none: the engine's sound
    // goes there while it is connected (pluginipc.h Command::soundDevice).
    void Begin(ID3D11Device *device, HWND insertAfter, int fps, animelogon::RenderQuality quality,
               const std::wstring &soundDevice);
    // The screen comes back over the engine that has the password screen, if one has, or went again before it was whole:
    // meanwhile that engine does not put its window above ours (pluginipc.h Command::covering). One that does not
    // know this does so twice a second; ours are put back on top at every turn (Appearance::Turn).
    void ComeBackOver(bool on);
    // The engine beneath a screen that came back is still to leave.
    bool Leaving() const { return live_ && partBy_ != 0; }
    // As Begin, once the screen is back whole over an engine that has the password screen (Watching): that
    // one is asked to leave, and the new one starts once it has, at most kPartMs later. Its still shows
    // meanwhile. Until this is called the one before keeps the password screen, and is watched on if the
    // screen goes again first.
    void Replace(ID3D11Device *device, HWND insertAfter, int fps, animelogon::RenderQuality quality,
                 const std::wstring &soundDevice);
    // Another theme takes the place of the one before on some displays while the screen is up: the engine
    // goes on if it still draws for the display it did, as it did. Otherwise its lock ends here, and the
    // one `plan` asks for, if any, starts with what Begin takes once it has left -- at most kPartMs later;
    // its still shows meanwhile. True when the engine is not the one there was.
    bool Turn(const plan::Plan &plan, ID3D11Device *device, HWND insertAfter, int fps, animelogon::RenderQuality quality,
              const std::wstring &soundDevice);
    // Once a tick while the screen is up; `onGlass` while the logon screen's desktop is the one in
    // front. True when the picture changed.
    bool Tick(bool displayOn, bool onGlass);
    // What a display showing plugin wallpaper `w` draws: its still, with the engine's frames over it.
    Presenter::Picture Picture(const plan::Wallpaper &w) const;
    // The engine is drawing on the primary display, so a wake goes to it.
    bool Drawing() const;

    // Woken: tells the engine, handing it the components that `presenter` draws on the primary
    // display. False when there is none to take over.
    bool Wake(Presenter &presenter);
    // After it took over: whether the engine has the components in its picture.
    bool HasComponents() const;
    // Its first frame is still to come, so the components wait for it.
    bool FirstFrameDue() const;
    enum class Handover { Waiting, TookOver, Failed };
    // After Wake, once a tick.
    Handover Handing();

    // The appearance is over. An engine that took the screen over is kept, and watched; any other
    // is stopped. `logonGone` when it is over because the logon screen went without anybody waking it.
    void End(bool logonGone = false);
    // The graphics device was reset: the engine's textures are gone with it.
    void FailAll(const std::wstring &why);

    // Once a turn of the parked wait: watches an engine that has the password screen. `used` once
    // the session is in use again.
    void Tend(bool used);
    bool Watching() const { return watching_; }
    // A still from the lock screen is being taken in, and the background baked from it.
    bool TakingStill() const { return stillBusy_; }
    // The engine's process while it runs, else 0.
    DWORD EnginePid() const;
    // How loud the engine may play its own sound, 0..1 (pluginipc.h Command::soundLevel): what
    // AnimeLogon's sound settings and other programs' sound leave it (AudioSystem::EngineLevel); and
    // its voice (Command::voiceLevel), which other programs' sound leaves alone
    // (AudioSystem::EngineVoiceLevel).
    void SetSoundLevel(float level, float voice);
    // The engine watched went back to its idle picture with nobody at the password screen: the screen
    // is to be covered again.
    bool Idle() const { return watching_ && idle_; }

private:
    struct Chosen {
        std::wstring id, version, dir, theme;
        animelogon::skin::Values values;
        bool primary = false;
        int width = 0, height = 0;
        // As Launch::layers and Launch::under: its layers' cover where a component lies under one on any display
        // that shows it, and the layers that do on the display it draws for.
        uint32_t layers = 0, under = 0;
    };
    // What `plan` shows, if a plugin: its engine, and what that is to draw.
    static std::optional<Chosen> Choose(const plan::Plan &plan);
    // The engine's process once it has been made: lets it run, or fails the lock when it could not be
    // made. False while there is none to look at.
    bool Arrived(ULONGLONG now);
    // `how` is a plugin::Run's; empty records nothing, for an end that is not the plugin's doing.
    void Fail(const wchar_t *how, const std::wstring &why, bool counted);
    void Record(const wchar_t *how, const std::wstring &what);
    // The engine that took the screen over has gone, `where` for the log: as it may
    // (plugin::LeftAsItMay), which ends its run as it should, or otherwise, a failed lock.
    void Left(DWORD code, const wchar_t *where);
    void Count();
    // A lock that went well ends the run of failures.
    void Clear();
    // Reads plugin-health.ini, and takes in what it says when someone else changed it since this
    // overlay last read or wrote it. One that cannot be written leaves the counts in memory standing.
    void Load();
    void Save();
    // A still the engine wrote on the lock screen, newer than the last taken: taken into the library
    // and the sign-in background baked from it, on a thread of its own.
    void TakeStill();
    // Waits for that thread, if it runs.
    void JoinStill();

    std::optional<Chosen> chosen_;
    animelogon::plugin::Engine engine_;
    bool live_ = false, failed_ = false, woken_ = false, tookOver_ = false, watching_ = false, idle_ = false;
    bool starting_ = false;  // the engine's process is being made
    // An engine whose lock ended in a Turn is leaving, until then at the latest; and what starts after it.
    ULONGLONG partBy_ = 0;
    std::function<void()> after_;
    bool away_ = false;  // another desktop was in front at the latest tick
    bool leftAway_ = false;  // the engine left by itself with another desktop in front: End judges it
    ULONGLONG startedAt_ = 0, lastTick_ = 0, lastFrame_ = 0, fade_ = 0, wokeAt_ = 0;
    unsigned frames_ = 0;
    // Watching after a takeover.
    LONG beat_ = 0;
    ULONGLONG beatAt_ = 0, tendAt_ = 0, usedAt_ = 0;
    // Failed locks in a row, for the plugin and version chosen; kept in plugin-health.ini (plugin.h
    // Health), whose text as last read or written is healthText_.
    int failures_ = 0;
    bool healthRead_ = false;
    std::wstring healthId_, healthVersion_;
    std::string healthText_;
    // Stills from the lock screen: where the engine writes them, the sequence of the last one taken,
    // when it was taken, and the thread taking it.
    std::wstring stillOut_;
    LONG stillSeen_ = 0;
    ULONGLONG stillAt_ = 0;
    std::thread stillWork_;
    std::atomic<bool> stillBusy_{false};
};
