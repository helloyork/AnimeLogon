// The components over the wallpaper -- every instance a theme places, each with its own values
// -- drawn with Direct2D on the presenter's device straight into each window's back buffer.
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/settings.h"
#include "animelogon/skinview.h"
#include "press.h"
#include "storefeed.h"
#include "workbudget.h"

class ComponentLayer {
public:
    // False leaves the wallpaper without components.
    bool Init(ID3D11Device *device);
    void Release();
    // Keeps the components to the logon screen's budget (workbudget.h), after Init and before Add:
    // each Tick evaluates them in turn until its share is spent and leaves the rest for the next, and
    // when they cannot keep up, the costliest are hidden for as long as this layer lives. An instance
    // added is first evaluated by a Tick, not by Add. Without it (previews, tools), every Tick
    // evaluates every instance.
    void LimitWork() { limited_ = true; }

    // Adds one instance as it is drawn, with the global clock style and regional format;
    // `index` is how Draw names it. False if it cannot be drawn.
    bool Add(const animelogon::skin::Resolved &drawing, const animelogon::ClockStyle &style,
             const animelogon::RegionalFormat &format, size_t *index);
    // The same for a format 2 component's placement; `component` is the component's id, whose store
    // it reads (SetStore).
    bool Add(std::shared_ptr<const animelogon::alc::Instance> instance, const animelogon::ClockStyle &style,
             const animelogon::RegionalFormat &format, size_t *index, const std::wstring &component = L"");
    size_t size() const { return views_.size(); }
    // These instances are gone from the screen for good, the theme they were in having given way to
    // another: nothing of them is kept, their pictures included. Their indices are not used again.
    void Retire(const std::vector<size_t> &instances);
    // Whether one of `instances` is still to be evaluated for the first time, and draws nothing until then.
    bool Unseen(const std::vector<size_t> &instances) const;

    // The battery, what is playing and the rest of the data, for every instance; an instance added
    // later starts from the last snapshot given, not from nothing.
    void SetData(const animelogon::data::Snapshot &snapshot);
    // The store block of the component `component` (componentdata.h), for each of its placements; one
    // added later starts from the last block given for its component.
    void SetStore(const std::wstring &component, const animelogon::expr::Value &store);
    // The ids of the secrets of `component` filled in (Secret.<id>), the same way.
    void SetSecrets(const std::wstring &component, const std::vector<std::wstring> &secrets);
    // Whether the backend of `component` is up (service.ready), for each of its placements; and the
    // buttons of `instance` whose call of the backend has not been answered yet, by key (pending:).
    void SetReady(const std::wstring &component, bool ready);
    void SetPending(size_t instance, const std::vector<std::wstring> &keys);
    // The variables of `instance`'s frontend script its markup reads, a table (SkinView::SetScript).
    void SetScript(size_t instance, const animelogon::expr::Value &variables);
    // Where the pictures components' stores name are read from (StorePictures::SetLoader): the
    // service's files unless a tool says otherwise; set before Add and SetStore.
    void SetPictureLoader(StorePictures::Loader loader) { pictureFiles_.SetLoader(std::move(loader)); }
    // Where the pictures components' <picture> settings name are read from, by library id: the
    // library's files (files::LoadPicture) unless a tool says otherwise; set before Add. Add reads
    // each once, at most kMaxChosenPictures different ones in all; its pixels are kept only until its
    // bitmap is made, as large as it is drawn (SharedPictures), and a larger one later reads it again.
    using ChosenLoader = std::function<bool(const std::wstring &id, animelogon::data::Picture *out, std::wstring *why)>;
    void SetChosenLoader(ChosenLoader loader) { chosenLoader_ = std::move(loader); }
    static constexpr size_t kMaxChosenPictures = 16;
    // The bitmaps of the pictures from data the instances show (tests, measurements); null before Init.
    const animelogon::SharedPictures *Pictures() const { return sharedPictures_.get(); }
    // The component `instance` places (its id), empty for format 1.
    std::wstring ComponentOf(size_t instance) const { return instance < components_.size() ? components_[instance] : std::wstring(); }
    // Who is at the screen, for every instance (SkinView::SetSession); set before Add.
    void SetSession(bool locked, const std::wstring &user);
    // What the output device plays, for every instance's spectra, once a frame; whether any
    // instance has one now. That is known only once an instance is evaluated -- under LimitWork, by a
    // Tick, not by Add -- and can change at any Tick, as a spectrum its markup shows by what it reads
    // comes and goes.
    void SetAudio(const animelogon::spectrum::Frame &frame);
    bool Listens() const;

    // The frame rate cap each instance keeps to now: `rateFor` gives it for a component's
    // <meta paused> (format 1: a spectrum's pauses, the rest are none), as settings.h
    // ComponentFrameRateNow does for the power state now. Once a tick, before SetAudio and Tick.
    // At kFpsStill an instance holds still: its clock stops where it was drawn, it takes no sound, and
    // what it reads is kept for it (Tick passes it by) until it moves again, when it catches up at once.
    // At a number its clock moves in steps of 1/cap, so it changes no more often than that however
    // often the screen is drawn.
    void SetRates(const std::function<int(animelogon::alc::Paused)> &rateFor);
    // The cap the screen is to be drawn at for the instances moving on their own -- easing,
    // transitions, <animate>, animated images, scrolling words, spectra: the fastest of theirs
    // (kFpsDisplay for the display's own rate), kFpsStill when none of them moves.
    int MotionRate() const;
    // What SetRates gave them, for the log: "2 at 60 fps, 1 held still".
    std::wstring DescribeRates() const;
    // Reads the time; returns true when the words of any instance that is not holding still changed,
    // or when the budget hid some (LimitWork).
    bool Tick();

    // How long ago the wallpaper came up, for each panel's way in (SkinView::SetEntrance), and
    // whether any panel is still coming in.
    void SetEntrance(float seconds);
    bool Entering() const;

    // The button under (`x`, `y`) of slot `slot`'s window, in its pixels, among the instances
    // `which` names there: the one drawn last, on top, wins. Only what takes presses counts (a
    // button, a slider, an element with on:pointerdown or on:pointerup). None where nothing does.
    std::optional<press::Hit> HitTest(size_t slot, float x, float y, const std::vector<size_t> &which) const;
    // Every button and element with pointer events under (`x`, `y`), as HitTest looks, the topmost
    // last: what the pointer is over (press::Router::Hover).
    std::vector<press::Hit> HoversAt(size_t slot, float x, float y, const std::vector<size_t> &which) const;
    // Where the pointer is, for what the instances' markup reads as Pointer: at (`x`, `y`) of slot
    // `slot`, where the instances `which` are; an instance with a panel there, or `holding` (the
    // instance whose element the pointer holds down), is told where it is over each of its panels on
    // that slot, every other is told it is nowhere. Null `at`: the pointer is nowhere.
    void SetPointerAt(std::optional<size_t> slot, float x, float y, const std::vector<size_t> &which, std::optional<size_t> holding);
    // What each instance's buttons show, as `router` has the pointer (press::Router), and where the
    // pointer is over its panels (SetPointerAt), for the next Tick.
    void SetPointer(const press::Router &router);
    // Carries out a page action (alc::PageAfter) for `instance`; true when its page changed.
    bool Turn(size_t instance, const std::wstring &action);
    // Everything `instance` last drew in slot `slot` can touch (SkinView::Reach); false when it drew
    // nothing there. And whether it is moving on its own, so must be drawn again: easing, playing a
    // transition or an animated image, scrolling words, a spectrum (the settings app's lock-screen
    // preview draws each instance apart).
    bool Reach(size_t instance, size_t slot, D2D1_RECT_F *area) const;
    bool Moving(size_t instance) const;
    // The cap `instance` keeps to now (SetRates): settings.h kFpsDisplay, so many frames a second, or
    // kFpsStill (the settings app's lock-screen preview asks for its frames that often).
    int Rate(size_t instance) const;
    // The glass `instance` last drew in slot `slot` (SkinView::Glasses): drawn over nothing, as the
    // lock-screen preview draws it, the page draws it over its wallpaper.
    std::vector<animelogon::SkinView::Glass> Glasses(size_t instance, size_t slot) const;
    // What `instance` is laid over what is under it with (skin::BlendOf), for the page to blend it there.
    animelogon::skin::Blend Blend(size_t instance) const;

    // A sound to play: the file it is kept in, and how loud, 0..1.
    struct Sound {
        std::wstring path;
        float volume = 1.0f;
    };
    // The <sound>s that came into the instances `which` names since this was last asked
    // (SkinView::TakeSounds); those that came into the others are let go.
    std::vector<Sound> TakeSounds(const std::vector<size_t> &which);
    // Where `instance`'s sound asset `asset` is kept to play (a button's sound); empty for none.
    std::wstring SoundPath(size_t instance, const std::wstring &asset) const;

    // Draws the instances `which` names, in that order, onto `surface`, a window's back
    // buffer. `slot` keeps one cache per window.
    // `coverage`: `surface` keeps the components' coverage in its alpha, premultiplied, for another
    // program to lay them over its own picture (plugins.h); a window's back buffer has no alpha to keep.
    bool Draw(IDXGISurface *surface, UINT width, UINT height, size_t slot, const std::vector<size_t> &which,
              float opacity = 1.0f, bool coverage = false);

private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> factory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2d_;
    // Each instance has its own device context; Direct2D shares the target between them, as
    // they come from one device. Null for an instance the budget hid: it is drawn, evaluated and
    // pressed no more, and what it had laid out is let go.
    std::vector<std::unique_ptr<animelogon::SkinView>> views_;
    // LimitWork's: the budget; for each view, how often a Tick changed it, and for each slot the
    // change its last draw there was for, so that the draw that lays a change out is counted.
    bool limited_ = false;
    WorkBudget budget_;
    std::vector<unsigned> changes_;
    std::vector<std::vector<unsigned>> drawnChange_;
    void Hide(const WorkBudget::Shed &shed);
    // For each view: how many pages its component has (format 1's one), and the page it shows.
    std::vector<int> pages_, page_;
    // SetPointerAt's, by instance: where the pointer is over each of its panels, empty for nowhere.
    std::vector<std::vector<std::pair<float, float>>> pointer_;
    std::vector<std::wstring> components_;  // for each view: its component's id, empty for format 1
    // For each view: its <meta paused>, the cap it keeps to now (SetRates), where its clock stopped
    // while it holds still, and the step of its cap it last took sound in.
    std::vector<animelogon::alc::Paused> paused_;
    std::vector<int> rate_;
    std::vector<double> heldAt_;
    std::vector<long long> heardStep_;
    double Clock(size_t view) const;
    void Added(size_t view, animelogon::alc::Paused paused);
    std::map<std::wstring, animelogon::expr::Value> stores_;
    std::map<std::wstring, std::vector<std::wstring>> secrets_;
    StorePictures pictureFiles_;
    std::map<std::wstring, std::shared_ptr<const StorePictures::Map>> storePictures_;
    // The pictures <picture> settings name, read once each, by library id, as the views get them:
    // without their pixels, which sharedPictures_ took (SharedPictures::Keep); those that could not be
    // read or were past kMaxChosenPictures; whether that was logged.
    ChosenLoader chosenLoader_;
    std::map<std::wstring, animelogon::data::Picture> chosen_;
    // The bitmaps of pictures from data, one for every view on d2d_ that shows the same picture: 64
    // frames of one photo hold one bitmap, as large as the largest of them draws it. A new one with
    // each device.
    std::shared_ptr<animelogon::SharedPictures> sharedPictures_;
    std::set<size_t> retired_;                      // the views Retire let go of
    std::vector<std::vector<std::wstring>> wants_;  // for each view: the ids of those its settings name
    std::set<std::wstring> unshown_;
    bool toldTooMany_ = false;
    const animelogon::data::Picture *Chosen(const std::wstring &id);
    std::map<std::wstring, bool> ready_;           // by component
    std::vector<std::vector<std::wstring>> pending_;  // for each view
    bool locked_ = false;
    std::wstring user_;
    std::optional<animelogon::data::Snapshot> data_;
};
