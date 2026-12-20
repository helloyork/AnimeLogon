// Web wallpapers on the logon screen: web.exe in the sandbox (animelogon/webhost.h), one run for each
// wallpaper and its values however many displays show it.
//
// - A run starts only once the screen is covered with the wallpaper's still, and never while the
//   overlay waits for a lock: a page held ready would keep a couple of hundred megabytes all along.
// - web.exe is made aside (making.h): while Windows starts, making it alone has taken ten seconds for a
//   library on another drive. The screen draws and answers meanwhile, and a run's time counts from when
//   web.exe runs.
// - The page comes in over the still, in half a second, once it first shows something (web::Sight):
//   until then the still stays.
// - A page that does not change draws no frames, so a run is watched by what web.exe says, not by
//   its frames: its main thread's heartbeat, its processes, the job's limits. Until the page shows
//   something it has kPrepareMs, more while Windows starts. A run that fails leaves its still up for the rest of the lock and
//   counts a failure; three locks in a row and the wallpaper shows its still from then on
//   (wallhealth.h, as scenes do).
// - Its sound goes to the logon screen's audio system as the wallpaper's sound track would
//   (audio.h); pointer input reaches it as the person's settings allow (Pointer, Press).
// - It ends with the lock: at the end of the wake, or whatever else ends the screen.
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/settings.h"
#include "animelogon/spectrum.h"
#include "animelogon/webhost.h"
#include "plan.h"
#include "presenter.h"
#include "wallhealth.h"

class WebWalls {
public:
    // From its start until the page shows something; while Windows starts, kPrepareStartingMs.
    static constexpr ULONGLONG kPrepareMs = 15000;
    static constexpr ULONGLONG kFadeMs = 500;       // the page coming in over the still
    static constexpr ULONGLONG kHeartbeatMs = 2000;
    // The largest page drawn: a 4K screen, as the import draws its still. A wall of displays larger
    // than that gets it scaled up.
    static constexpr int kMaxWidth = 3840, kMaxHeight = 2160;

    explicit WebWalls(WallpaperHealth &health) : health_(health) {}
    ~WebWalls();
    WebWalls(const WebWalls &) = delete;
    WebWalls &operator=(const WebWalls &) = delete;

    // The web wallpapers `plan` shows, for this lock. Nothing starts yet.
    void Prepare(const plan::Plan &plan);
    // Which frame rate cap applies for this lock, read as it starts (settings.h FrameRateNow): with
    // the still picture there is no run at all.
    void Power(bool onBattery, bool saver);
    // Starts each run, drawing on `device`, in `locale` (webhost.h kEnglish or kChinese), the page told
    // it is shown in `language` (webhost.h PageLanguage).
    void Begin(ID3D11Device *device, const std::string &locale, const std::string &language = "en-us");
    // Another theme takes the place of the one before on some displays while the screen is up: a page that is
    // still shown goes on, one that is not any more ends, and one that comes starts, as in Begin, whose
    // device and languages it takes.
    void Turn(const plan::Plan &plan);
    // Takes each run's newest frame, fades the page in once it shows something, and watches for
    // failure. `draw`: the screen is lit and drawn; `fps`: the wallpaper's cap now (kFpsStill holds
    // the page where it is). True when a picture on the screen changed.
    bool Tick(bool draw, int fps);
    // What a display showing `w` draws: its still, with the page over it as far as it has come in.
    Presenter::Picture Picture(const plan::Wallpaper &w) const;
    void Fail(const std::wstring &id, const std::wstring &why);
    void FailAll(const std::wstring &why);
    // Whether `id` shows its still for the rest of this lock: it failed, has failed too often, the
    // power state asks for the still picture, or it could not start.
    bool Static(const std::wstring &id) const;
    // Ends every run. Called when the screen ends.
    void End();
    bool Running() const;

    // Sound. Whether `id` runs and its page may make sound now; its sound written since the last
    // call, interleaved stereo at 48 kHz, at most `frames`.
    bool Sounds(const std::wstring &id) const;
    size_t Audio(const std::wstring &id, float *out, size_t frames);
    // Whether a page listens to what plays (Wallpaper Engine's audio listener); then the levels of
    // what is heard, at most every 31 ms.
    bool Listens() const;
    // What the lock screen hears, the latest `count` samples of each channel at `rate` (web::Hearing).
    void Hear(const float *left, const float *right, size_t count, float rate);
    // What plays, for the pages' media listeners (web::Playing), given to each page and to those that
    // start later.
    void SetMedia(const std::string &json);
    // No web wallpaper is shown.
    bool Empty() const { return runs_.empty(); }

    // Pointer input, `at` in desktop pixels; nothing unless SetInput turned it on. Move gives the page
    // under `at` the pointer and every other page a leave; null: it has gone.
    void SetInput(bool on) { input_ = on; }
    void Move(const POINT *at);
    // A press at `at` that the page under it takes -- its theme lets it take clicks, and `at` is in
    // a region it declared, or anywhere on it when it declared none -- goes to it: true. Its
    // release, wherever it is, goes there too.
    bool Down(POINT at);
    bool Holding() const { return held_ >= 0; }
    void Up(POINT at);
    // A wheel turned at `at` over a page that takes clicks there: true when it took it.
    bool Wheel(POINT at, float notches);

private:
    struct Run {
        std::wstring id;
        plan::Wallpaper wallpaper;   // as the first display showing it has it
        int width = 0, height = 0;   // the page's own pixels
        int canvasW = 0, canvasH = 0;  // the largest canvas showing it
        float scale = 1.0f;          // the page's pixels per CSS pixel
        std::unique_ptr<animelogon::web::Host> host;
        std::unique_ptr<animelogon::web::PageStorage> storage;  // the page's localStorage, the lock screen's
        animelogon::web::Sight sight;
        ULONGLONG started = 0, fade = 0;
        bool active = false, failed = false, blocked = false;
        bool starting = false;  // web.exe is being made; `started` is when it was asked for
        int failures = 0;
        unsigned frames = 0;
        int fps = -1;
        bool paused = false;
        bool frozen = false;  // its processes are suspended (web::Host::Tend), as last logged
        bool inside = false;  // the pointer was last over it
    };
    // Where a display's picture of a run is.
    struct Shown {
        size_t run = 0;
        RECT rect{}, canvas{};
        animelogon::Scaling fit = animelogon::Scaling::Fill;
        animelogon::Focus focus;
    };

    // The runs `plan` shows and where, in place of those there were.
    void Lay(const plan::Plan &plan);
    void Start(Run &r);
    // A run is over: it played its lock, if its page showed.
    void Leave(Run &r);
    // The run and its page's CSS pixels at `at`, or -1 off every page.
    int At(POINT at, float *x, float *y) const;
    bool Clickable(const Run &r, float x, float y) const;

    WallpaperHealth &health_;
    std::vector<Run> runs_;
    std::map<std::wstring, size_t> byKey_;
    std::vector<Shown> shown_;
    animelogon::RenderSettings render_;
    bool stillThisLock_ = false;
    bool live_ = false;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;  // Begin's, while the screen is up, and its languages
    std::string locale_, language_;
    bool input_ = false;
    int held_ = -1;  // the run a press went to, until its release
    animelogon::web::Hearing hearing_;
    std::string media_ = R"({"enabled":false})";  // what plays, as last given
    bool swept_ = false;  // the runs' directories left from an overlay that did not end its own
};
