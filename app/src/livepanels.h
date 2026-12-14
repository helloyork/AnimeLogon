// The panels of the settings app's previews that move, drawn here again and again with the logon
// screen's own renderer while the still pictures under them leave them out: on the theme page, in the
// lock-screen preview, and in the library's picture of the current theme. A panel moves when it holds
// a spectrum, which follows what this computer plays, or something that moves on its own
// (skin::MovesOnItsOwn: a CSS animation, an <animate>, words scrolling round), which a picture of one
// moment would show stopped. Each panel keeps a view of its own from one frame to the next, as the
// logon screen keeps one, and is drawn as often as the components' frame rate cap allows for the power
// the machine is on (settings.h ComponentFrameRateNow, its component's <meta paused>), but no more than
// kLivePreviewFps frames a second: the page asks for its next frame when the last one says (Frame's
// `next`), and a panel in which nothing moves and nothing changed is not drawn again. A web wallpaper's page that listens to what plays hears the same
// sound (Heard), and the default output is listened to only while the page keeps asking, stopping a
// few seconds after it stops.
//
// What a panel shows is settled where it is asked for, on the window's thread; drawing it and reading it
// back from the graphics card, which for a panel as large as the display takes several milliseconds, may be
// done on another (Ask), so that neither the window nor the wallpaper's frames wait for it.
#pragma once

#include <windows.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/audiocapture.h"
#include "animelogon/skinpreview.h"
#include "animelogon/spectrum.h"
#include "animelogon/theme.h"

namespace app {

class Library;
struct Division;
struct LockMoment;

// How long after a frame of a panel in which nothing moves the page asks again, in milliseconds: soon
// enough for a spectrum to rise as music starts and an animation to start as what it reads changes.
constexpr int kLiveIdleMs = 250;
// The most frames a second a moving panel is drawn in a preview, whatever the components' cap: what the
// lock screen's components move at on mains power unless that is changed. A faster display gets no more,
// as every frame is read back from the graphics card and copied for the page: at sixty a second a spectrum
// as large as a 2560 x 1440 display takes about 40% of a processor more than at thirty.
constexpr int kLivePreviewFps = 60;

class LivePanels {
public:
    explicit LivePanels(const Library &library) : library_(library) {}

    // Where panels are drawn from now on: `aside` runs what it is given on one thread, one after another, always the
    // same, and what Ask returns has to be run there too. Views no longer needed are let go of there. Until it is
    // set, everything is done on the thread that asks.
    void DrawAside(std::function<void(std::function<void()>)> aside) { aside_ = std::move(aside); }

    // The panels of `theme`'s visible instances that hold a spectrum or move on their own, as
    // "<instance>.p<n>" (a format 2 one by its place among its markup's panels): the still pictures
    // leave them unseen (Pictures::Theme), in their places, and the page lays the moving ones over
    // them. With `blending`, for a picture of the components alone over a wallpaper the page plays,
    // those that blend with the wallpaper too (skin::Panel::blend): in that picture they would have
    // nothing to blend with, so the page blends each from frames of its own. Without `moving`, where
    // nothing is to move, only those of them that are still.
    // With each of them every panel higher in the theme's order, whatever it holds: left in the picture, it
    // would be seen under the frames laid over that. `division`: how the wallpaper is divided for the
    // components to lie in it, if it is -- each level has a picture of its own, so only those on the same one.
    std::vector<std::wstring> Panels(const animelogon::theme::Theme &theme, bool moving = true, bool blending = false,
                                     const Division *division = nullptr) const;

    // Panel `panel` (from 1) of instance `instance` of `theme`, as a display of `width` x `height`
    // shows it: the part of the picture it can touch, premultiplied, and where that is (`where`; an
    // empty picture and rectangle while it draws nothing). With `lock`, its data and person, as the
    // lock-screen preview shows them; without, made-up values, as the theme page and the library show
    // them, and on the theme page (`samples`) a <picture> with none chosen showing the sample, as the
    // still pictures do. `stream` keeps its view apart from other streams of the same panel (the theme
    // page's, the lock-screen preview's, the library's). `same`, if given: nothing in it changed since
    // the frame given last, which is not drawn again (`out` and `where` are left alone); without it the
    // frame is drawn whatever it is, for a page that has not got the last one. `next`: in how
    // many milliseconds the next frame is worth asking for -- a step of its frame rate cap while it
    // moves (kLivePreviewFps at most), kLiveIdleMs while it does not. False when it is not one of the
    // theme's, or cannot be drawn. `glasses`, if given, gets the glass of a frame drawn, in the
    // picture's pixels (SkinView::Glasses), which shows nothing drawn over nothing: the page draws it.
    // `patch`, if given (with `same`): only the part of the frame that changed since the last one
    // given, where it lies in the frame (LivePreview::Draw); empty for the whole frame. `blend`, if given:
    // what the page is to lay it over what is under it with, also where nothing else changed.
    bool Frame(const std::wstring &stream, const animelogon::theme::Theme &theme, const std::wstring &instance, size_t panel,
               UINT width, UINT height, const LockMoment *lock, bool samples, animelogon::Picture *out, RECT *where, bool *same,
               int *next, std::vector<animelogon::SkinView::Glass> *glasses = nullptr, RECT *patch = nullptr,
               animelogon::skin::Blend *blend = nullptr);

    // Frame's answer, its picture left where it is: the whole of the panel as it is now (LivePreview::Latest),
    // until the next of its frames is drawn; of it only `patch` changed, unless that is empty. None of it
    // while `drawn` is false, and only `next` and `blend` count where it is the `same`.
    struct Drawn {
        bool drawn = false, same = false;
        int next = kLiveIdleMs;
        int rate = 0;  // while it moves: the steps a second it is drawn at (LivePreview::SetRate)
        const animelogon::Picture *picture = nullptr;
        RECT where{}, patch{};
        std::vector<animelogon::SkinView::Glass> glasses;
        animelogon::skin::Blend blend = animelogon::skin::Blend::Normal;
    };
    // Frame in two steps: what the panel shows, taken now, and what draws it, to be run where DrawAside says.
    // `fresh`: the whole of it, whatever it is, for a page that has not got the last one. Nothing to run when
    // it is not one of the theme's.
    std::function<Drawn()> Ask(const std::wstring &stream, const animelogon::theme::Theme &theme, const std::wstring &instance, size_t panel,
                               UINT width, UINT height, const LockMoment *lock, bool samples, bool fresh);

    // The power the machine is on, which picks the components' frame rate cap; on mains power, not
    // saving energy, until told.
    void SetPower(bool onBattery, bool energySaver) { onBattery_ = onBattery, saver_ = energySaver; }

    // What this computer plays now, as the spectra hear it: asking for it keeps the default output
    // listened to, as asking for a frame does. Silence until it opens.
    const animelogon::spectrum::Frame &Heard();
    // The same sound's latest `count` samples, the left and the right channel apart, and their rate,
    // for a web wallpaper's page (web::Hearing). False until the output is open: silence.
    bool Channels(size_t count, std::vector<float> *left, std::vector<float> *right, float *rate);

    // Stops listening once no spectrum has been asked for in a while, and lets go of panels no longer
    // drawn. Called every half second or so.
    void Idle();
    // Lets go of every panel: the next frame of each starts it afresh, with the library's font files as they are.
    void Forget();

private:
    // A panel's view, touched only where it is drawn.
    struct View {
        std::unique_ptr<animelogon::LivePreview> preview;
        std::function<void(animelogon::LivePreview &)> show;  // gives a view what the panel shows
        unsigned shown = 0;                                   // the Entry::set it was given last
    };
    struct Entry {
        std::shared_ptr<View> view = std::make_shared<View>();
        unsigned set = 0;        // counts what it was set up to show
        std::wstring signature;  // what that is: the component, its values, the size, the clock settings
        int paused = 0;          // its component's <meta paused> (alc::Paused)
        bool listens = false;    // it holds a spectrum
        animelogon::data::Snapshot sample;  // the made-up data it shows, made when it was set up
        ULONGLONG used = 0;
    };

    void LetGo(Entry *entry);

    const Library &library_;
    std::function<void(std::function<void()>)> aside_;
    std::map<std::wstring, Entry> views_;
    bool onBattery_ = false, saver_ = false;
    animelogon::AudioCapture capture_;
    animelogon::spectrum::Analyzer analyzer_;
    animelogon::spectrum::Frame heard_;
    std::vector<float> samples_;
    ULONGLONG asked_ = 0, analysed_ = 0;
};

}  // namespace app
