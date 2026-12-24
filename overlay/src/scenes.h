#pragma once
#include <map>
#include <memory>
#include <set>
#include "animelogon/scenehost.h"
#include "presenter.h"
#include "stallclock.h"
#include "wallhealth.h"
// Renderers survive an appearance. A failure is counted once per lock, and stored (wallhealth.h) so a
// graphics reset followed by a new overlay does not erase the consecutive-failure limit.
// scene.exe is made aside (making.h), as while Windows starts that alone can take ten seconds: the screen
// is covered, draws and answers meanwhile, and a scene's time counts from when scene.exe runs.
class Scenes {
public:
    explicit Scenes(WallpaperHealth &health) : health_(health) {}
    void Prepare(Presenter &presenter, const plan::Plan &plan);
    // Which of the user's frame rate caps applies for this lock, read as it starts: a still picture
    // chosen for it holds for the whole lock. Before anything asks Static().
    void Power(bool onBattery, bool saver);
    void Begin();
    // Another theme takes the place of the one before on some displays while the screen is up, `plan` as
    // Prepare takes it: a scene that is still shown as it was goes on, one that is not any more has played
    // its lock, and one that comes begins now, at `at` seconds of the clock Tick gives the scenes, which is
    // its start.
    void Turn(Presenter &presenter, const plan::Plan &plan, double at);
    // `fps` is the frame rate cap for the power state now (settings.h FrameRateNow): a scene stops
    // where it is while it is kFpsStill.
    bool Tick(const animelogon::scene::Inputs &inputs, bool draw, float refresh, int fps);
    void Pause();
    void End();
    void Unlocked();
    void Fail(const std::wstring &id, const std::wstring &why);
    void FailAll(const std::wstring &why);
    bool Static(const std::wstring &id) const;
    // Whether a scene playing this lock follows the sound, so the sound is listened to.
    bool Listens() const;
    // `canvas`: the display's, or the whole wall's, as the plan has it.
    Presenter::Picture Picture(const plan::Wallpaper &wallpaper, const RECT &canvas) const;
    void Video(const std::wstring &id, Presenter &presenter, const VideoPlayer::Frame &frame, int width, int height);
    // A frame on the side (scenehost.h Sketch) of `wallpaper` on `canvas` as it is at `data`, for a still of it
    // (momentstills.h), from the renderer that is kept for the lock: whether there is one, which may still be getting
    // ready; asking for the frame, which is refused while the screen shows the scene held still or still coming in, as
    // its still is what is seen then; and taking it. Any being drawn are let go of as a lock begins and as it ends.
    bool Keeps(const plan::Wallpaper &wallpaper, const RECT &canvas) const;
    bool Sketch(const plan::Wallpaper &wallpaper, const RECT &canvas, const animelogon::scenegraph::Inputs &data);
    animelogon::scene::Host::Sketched TakeSketch(const plan::Wallpaper &wallpaper, const RECT &canvas,
                                                 std::vector<std::vector<uint8_t>> *parts, int *width, int *height);
    void DropSketches();
private:
    // A scene with its theme's values, as it lies on displays of one shape: a scene is drawn for the
    // display it is on, so one on displays of different shapes has a renderer for each shape.
    struct Entry {
        std::wstring id;
        animelogon::skin::Values values;
        animelogon::scenegraph::Framing framing;
        std::vector<std::wstring> pieces;  // the layers it is divided at (plan::Wallpaper::Pieces)
        std::unique_ptr<animelogon::scene::Host> host;
        int width = 0, height = 0, failures = 0;
        ULONGLONG last = 0, fade = 0;
        bool failed = false, active = false, everReady = false;
        bool starting = false;  // scene.exe is still being made, since `asked`
        ULONGLONG asked = 0;
        bool blocked = false;
        bool staticOnly = false;
        bool hears = false;  // the scene reads audio.* (scenegraph::ReadsSound)
        // How far its light goes, times SDR white (scenegraph::Brightest): past 1, its frames come in half floats and
        // are brought onto each display by the presenter.
        double light = 1;
        unsigned frames = 0; // new frames this lock, for the log
        double from = 0.0;   // where its own time starts on the clock Tick gives: not 0 for one that came in a Turn
        // The quality, video memory and particle settings the renderer was started with.
        int quality = -1, videoMemory = -1, particles = -1;
        // The video goes over whole: the renderer fits it into its node.
        animelogon::Scaling fit = animelogon::Scaling::Stretch;
    };
    // A scene starts with the screen, or in a Turn; and has played as far as it will.
    void Enter(Entry &e, double at);
    void Leave(Entry &e);
    // Takes a scene.exe that has been made. True once it runs; false while it is being made, and when it
    // could not be, which has then been counted if the scene plays this lock.
    bool Arrived(Entry &e, ULONGLONG now);
    std::map<std::wstring, Entry> entries_;
    animelogon::RenderSettings render_;
    // The power state at the start of this lock asked for the still picture.
    bool stillThisLock_ = false;
    bool live_ = false;
    bool moving_ = false;  // at the last Tick
    // The turns of the loop the scenes are looked at on while they run: one long after the one before
    // is the machine having stopped, not a scene (stallclock.h).
    stallclock::Looks looks_;
    WallpaperHealth &health_;
};
