// Drawing a format 2 component (alc.h): its markup evaluated, for one placement at one moment,
// into the panels, lines and texts the component renderer draws (skin::Resolved). The screen
// evaluates a placement again whenever something it reads changes: the minute, or the second if
// it reads seconds; the battery; what is playing.
//
// What the markup reads, besides its own {#each} and {@const} names, under reserved names
// (alc::IsReserved):
//   Time      hour, minute, second, year, month, day, weekday (1 Monday .. 7 Sunday) as numbers;
//             text, ampm, date, long, dayname, monthname as words in the clock's style and
//             language, the same words format 1's {time}, {ampm}, {date}, {date.long}, {weekday}
//             and {month} give. offset, this computer's offset from UTC in minutes. at(zone), a
//             function: the time in a time zone (zones.h At) -- a Windows id or an IANA name.
//   Battery   percent (0..100), level (0..1), secondsLeft, saver; state (none, charging,
//             discharging, plugged); remaining, remainingLong, status and glyph as words.
//   Power     source (none, battery, mains); status as words.
//   Media     state (none, playing, paused); title, artist, album, app; position and duration in
//             seconds, progress (0..1); positionText, durationText, glyph and status as words.
//             cover, the picture of what plays (IsDataPicture), while its app gives one.
//   Session   state ("locked" while somebody signed in has locked the computer, else "startup");
//             user, the signed-in person's name while locked.
//   User      picture, their account picture (IsDataPicture), while locked and they have one.
//   Notifications  count, those in the person's notification centre, and latest, a list of the
//             newest (data::kMaxLatest at most) each {app, title, text, minutesAgo}; while locked.
//   Calendar  the next event of the person's calendars that has not ended, within a week: title,
//             location, allDay, minutes (until it starts, 0 once it has), ongoing, time (its start
//             in the clock's style; not for an all-day one), dayname, today; while locked.
//   Focus     active (a focus session runs) and doNotDisturb; while locked.
//   Settings  the placement's values for the component's settings (alc::ValueOf); a place, here and
//             in the Feed, named in the clock's language (alcplaces.h). A <picture> is the data
//             picture "file#<id>" while the moment carries its pixels (Moment::pictures), nil
//             otherwise.
//   Component page, the placement's page on the screen (from 1), and pages (<meta pages>).
//   Pointer   inside a panel: x and y, where the pointer is as shares of that panel's box (0,0 its
//             top left, 1,1 its bottom right, beyond them outside it). Only while the pointer is
//             over one of the placement's panels or holds one of its elements down; nil otherwise,
//             and always nil where nothing interactive is taken (Moment::pointer).
//   Feed, Store  the component's own data (componentdata.h), the same for every placement of it:
//             Feed the keys its Feed modules fill, Store its <store>'s, the result of each <fetch>
//             in <var> by its id and Fetch how fetching went -- for one made once per setting,
//             this placement's.
//             A "picture#..." value in it is a picture the component's backend made, which an
//             <image src> shows (IsDataPicture, Moment::pictures).
//   Service   ready: whether the component's backend is up to take calls.
// A component with a frontend script also reads the script's globals by their bare names
// (Component::variables), as the script last left them; those come first, though they never share a
// name with the roots above (a script cannot set a reserved name).
// Whatever has no value is nil, and words that would be empty are nil too, so `a or b` falls back.
#pragma once

#include <windows.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/clock.h"
#include "animelogon/data.h"
#include "animelogon/skin.h"

namespace animelogon::alc {

// Everything a component's markup reads besides its settings, at one moment.
struct Moment {
    SYSTEMTIME local{};  // the time on the clock
    uint64_t utc = 0;    // the same moment as UTC FILETIME ticks, for how far playback has got
    const data::Snapshot *data = nullptr;  // the battery and what is playing; null: neither
    ClockStyle style;                      // what the clock says
    RegionalFormat format;                 // in the style's language already (FormatFor)
    std::wstring date;                     // a pattern (timeformat.h) Time.date is written by; empty for the style's date. Instance sets it, for a <datetime/>
    bool locked = false;                   // session.state
    std::wstring user;                     // session.user, while locked
    // The placement's own state on the screen: its page (component.page), the elements the pointer
    // is over (its <button>s and the elements with pointer events, by key, skin::Button::key) and the
    // one held down, empty for none. They take :hover and :active.
    int page = 1;
    std::vector<std::wstring> hovered;
    std::wstring pressed;
    // Where the pointer is over each panel the placement draws, in the order it draws them
    // (skin::Resolved::panels), as shares of the panel's box: what Pointer reads inside it. Empty,
    // and Pointer nil, while the pointer is neither over one of its panels nor holding one of its
    // elements down. A panel past its end reads nil.
    std::vector<std::pair<float, float>> pointer;
    // The component's store block (componentdata.h), a table; null reads as an empty one.
    const expr::Value *store = nullptr;
    // The ids of its secrets the person filled in: Secret.<id> reads "<secret id>" for each, nil for
    // the rest; null: none filled in.
    const std::vector<std::wstring> *secrets = nullptr;
    // The pictures its backend made that the store names ("picture#..." values, IsDataPicture), as the
    // screen read them (componentdata.h ReadPictureFile), and those its <picture> settings name
    // ("file#<library id>", PictureValue), as the screen read them from the library (files.h
    // LoadPicture), by that value; null: none. A <picture> setting whose picture is not among them reads
    // as nil.
    const std::map<std::wstring, data::Picture> *pictures = nullptr;
    // Whether a <picture> setting with none chosen reads as kSamplePicture, whose pixels `pictures`
    // then holds under that value: the component library's card and the theme page's stage, which show
    // a component before a picture is chosen for it. Never on the lock screen or its previews.
    bool samples = false;
    // Whether its backend is up (service.ready), and the <button>s whose call has not been answered
    // yet, by key: they take their pending: attributes.
    bool ready = false;
    std::vector<std::wstring> pending;
    // The frontend script's variables the markup reads (Component::variables), by name, as the
    // placement's script last gave them: a table; null reads every variable as nil.
    const expr::Value *script = nullptr;
};

// Which parts of a moment a component's markup reads, so it is evaluated again only when they
// change. ReadsOf says what it can read, from its source; Instance::Render what one evaluation did
// read of the clock and the data, which the screen follows between evaluations.
struct Reads {
    bool seconds = false;   // time.second, or the whole time table
    bool playback = false;  // where playback is (Media.position, progress, positionText)
    bool battery = false;   // battery.* or power.*
    bool media = false;
    bool session = false;
    bool audio = false;  // it has a spectrum
    // System.volume, .mute, .device or .brightness, a slider that sets one, a button or key that
    // calls a System method, or a <permissions><system> its frontend script may use.
    bool system = false;
    // How busy the machine is, which its counters say: System.cpu, .memory, .memoryUsed,
    // .memoryTotal, .disk, .diskFree, .diskTotal, .gpu, or the histories .cpuHistory, .memoryHistory
    // and .gpuHistory.
    bool machine = false;
    // System.restart, whether a restart waits to finish updates, and System.uptime, the seconds since
    // Windows started (data::kBootPart): read without the counters. Uptime counts on each second, so
    // a component that reads it is evaluated each second, as one that reads Time.second.
    bool restart = false;
    bool uptime = false;
    bool network = false;   // network.*
    bool keyboard = false;  // keyboard.*
    bool store = false;     // store.*
    bool service = false;   // service.ready, or a button that calls the backend (pending:)
    // A slider on media.progress or a button or key with a media action (alc::MediaAction): `media`
    // too, since what it does depends on what plays.
    bool controlsMedia = false;
    // media.cover (`media` too), and user.picture: pictures the signed-in person's agent sends only
    // while a component of a theme in use reads them (IsDataPicture).
    bool cover = false;
    bool picture = false;
    // notifications.*, calendar.*, focus.*: what the signed-in person's agent reads and sends only
    // while a component of a theme in use reads them (sessiondata.h).
    bool notifications = false;
    bool calendar = false;
    bool focus = false;
    bool sessionData() const { return notifications || calendar || focus; }
    // Variables of its frontend script (Component::variables).
    bool script = false;
    // Pointer.*: it is evaluated again as the pointer moves over it.
    bool pointer = false;
};
// What a component's markup reads, from the paths of its expressions and the elements it has, and
// what its <permissions> declares (the signed-in person's own data only from there).
Reads ReadsOf(const Component &component);

// What a frontend script reads as data (alc::ScriptData): a table of the parts named, each the same
// table the markup reads under that root at `moment` (battery, power, media, system, network,
// keyboard, wallpaper, user).
expr::Value DataOf(const Moment &moment, const std::vector<std::wstring> &parts);

// The most one evaluation draws. What lies beyond is left out: these are limits against a
// component that runs away, not part of what a component may say.
constexpr size_t kMaxPanels = 32;    // panels
constexpr size_t kMaxRepeats = 1000; // times one {#each} repeats its body
constexpr size_t kMaxWords = 4096;   // characters of one text
constexpr size_t kMaxAllWords = 65536;  // characters of all the texts of one evaluation
constexpr size_t kMaxButtons = 64;   // buttons of one evaluation
// Steps one evaluation may take (expr::Budget): each step of an expression, each time an {#each}
// goes round and each element or words the markup reaches. What is past the last is not drawn.
constexpr int kRenderSteps = 200000;

// Where a component's images come from, by the asset path its markup names (assets/...): the
// canonical bitmaps its import wrote, as the logon screen reads them (FolderImages), or the files
// themselves, decoded, in tools.
class Images {
public:
    virtual ~Images() = default;
    // The image, premultiplied BGRA rows top to bottom, its longer side at most kMaxImageSide;
    // false when there is none. An animated image's first frame.
    virtual bool Load(const std::wstring &asset, int *width, int *height, std::vector<uint8_t> *bgra) const = 0;
    // An animated image: how long each of its frames shows, in milliseconds, two or more; empty
    // for a still one.
    virtual std::vector<int> Delays(const std::wstring &) const { return {}; }
    // Its frame `index`, from 0 (Load's), as Load gives the first.
    virtual bool LoadFrame(const std::wstring &asset, size_t index, int *width, int *height, std::vector<uint8_t> *bgra) const {
        return index == 0 && Load(asset, width, height, bgra);
    }
    // An animated image's named parts (a Lottie animation's markers), by its frames; none for most.
    virtual std::vector<Segment> Segments(const std::wstring &) const { return {}; }
    // Where the imported folder keeps the sound asset `asset` (alc::SoundFile), to play; empty where
    // none is kept, as for a component not imported.
    virtual std::wstring SoundPath(const std::wstring &) const { return {}; }
};
// The canonical bitmaps in an imported component's folder (ImageFile), administrators-only files.
std::shared_ptr<const Images> FolderImages(const std::wstring &componentDir);

struct BackdropBoxes;  // a ready-made backdrop as boxes (common/src/alcgroups.h)

// One placement of a component: the component and the values its settings have there.
class Instance {
public:
    // `values` by setting id, as settings.ini and the theme keep them; values a setting cannot
    // take fall back to its default. `images` are the component's; without them none is drawn.
    Instance(std::shared_ptr<const Component> component, const std::map<std::wstring, std::wstring> &values,
             std::shared_ptr<const Images> images = nullptr);

    // `read`, if given, gets what this evaluation read of the clock and the data: Time.second,
    // where playback is, uptime, and each part of the data, from the fields its expressions read
    // (expr::Watch). A part it did not read cannot have changed what it drew. Anything other than a
    // field read by its written name -- a root used as a value, through a computed key, iterated --
    // counts as reading all of that root. What it says of the store, the session, the pointer,
    // sounds, spectra and scripts is reads()'s.
    skin::Resolved Render(const Moment &moment, Reads *read = nullptr) const;
    // Where the markup itself puts its panels and how large, at `moment`, before what the user
    // set (IsPlacement): by placement key, for each attribute a panel drawn then writes.
    std::map<std::wstring, std::wstring> Authored(const Moment &moment) const;
    const Reads &reads() const { return reads_; }
    const Component &component() const { return *component_; }
    const Images *images() const { return images_.get(); }
    // The library ids of the pictures this placement's <picture> settings name (PicturesOf): what the
    // screen reads from the library for it, under their "file#..." values (Moment::pictures).
    const std::vector<std::wstring> &pictures() const { return pictures_; }
    // Whether it has a <picture> setting with none chosen, which the component library's card and the
    // theme page's stage show the sample in (Moment::samples).
    bool unchosen() const { return unchosen_; }

    // A ready-made group as this placement has it: what it is, each of its values in effect by the
    // attribute it is drawn as (ReadyMadeValues), and what of it is drawn, made once (alcgroups.h).
    struct ReadyMade {
        Preset preset = Preset::None;
        skin::Evaluated attributes;
        // A text style whose own switch is off (Group::shows): what extends it is not there at all.
        bool hidden = false;
        std::vector<css::Declaration> css;  // text style, text effects, blend: below the sheet's rules
        bool cutsShort = false;             // a text style with a width its words are cut short at
        std::shared_ptr<const css::Gradient> letters;  // text effects: the gradient of the words; null for none
        bool across = false;                           // one for all of them
        std::shared_ptr<const BackdropBoxes> backdrop;  // null while its switch is off
    };
    // The user's values for the panels (IsPlacement), which win over what the markup writes; and
    // the ready-made groups by id, which a panel's extend names.
    struct Placements {
        std::map<const Node *, size_t> index;  // each <panel> node, its place in Component::panels
        std::vector<std::vector<std::pair<std::wstring, std::wstring>>> values;  // by that place
        std::map<std::wstring, ReadyMade> presets;
    };

private:
    // `moment` with the date's format and the language this placement has of its own (<datetime/>); `moment`
    // itself where it has none, `own` the room for one otherwise.
    const Moment &Own(const Moment &moment, Moment *own) const;

    std::shared_ptr<const Component> component_;
    std::shared_ptr<const Images> images_;
    std::wstring date_, language_;  // the pattern and the language of its <datetime/>; empty for the clock settings'
    expr::Value settings_;  // a table, as SettingsTable makes it
    std::vector<std::wstring> pictures_;
    bool unchosen_ = false;
    // For each <fetch> made once per setting, the entry under its id this placement reads
    // (SourceKeys, StoreView).
    std::vector<std::pair<std::wstring, std::wstring>> views_;
    Reads reads_;
    // Each element of the markup by its place in it, from 1, for the keys that know an element
    // again from one evaluation to the next (skin::Live::key).
    std::map<const Node *, int> ids_;
    Placements placements_;
};

}  // namespace animelogon::alc
