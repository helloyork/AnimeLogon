// The parent's side of a web wallpaper: starts web.exe in the sandbox (sandbox.h) on a web.pak,
// takes its frames, sound and clickable regions, and gives it pointer input, the frame rate, the
// audio levels and the wallpaper's properties (web/src/protocol.h).
//
// web.exe is several processes (Chromium's): the job holds up to Options::processes of them and
// Options::memory for all together. The container may write only in a directory of its own, made
// for the run under Options::scratch and removed when it ends.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/data.h"
#include "animelogon/i18n.h"
#include "animelogon/spectrum.h"
#include "animelogon/websettings.h"

namespace animelogon::web {

// What Host::Pointer takes as its kind.
enum : uint32_t { kPointerMove = 0, kPointerDown = 1, kPointerUp = 2, kPointerLeave = 3, kPointerWheel = 4 };
constexpr int kMaxFps = 60;               // Chromium's own limit for windowless frames
constexpr size_t kSpectrumBands = 128;    // Host::Spectrum's levels: 64 for the left channel, then 64 for the right
// The most a page's localStorage takes, as the JSON object Options::storage and Host::Stored hold.
constexpr size_t kMaxStorage = 16 * 1024 * 1024;
// The most what plays takes, as Host::SetMedia's JSON object.
constexpr size_t kMaxMedia = 1024 * 1024;

// Locale codes web.exe knows; anything else is taken as English.
constexpr const char *kEnglish = "en-US";
constexpr const char *kChinese = "zh-CN";

// The library's files a page is given (Options::files): by the name the page knows each by (files.h
// PageName), and where it is.
using Files = std::vector<std::pair<std::string, std::wstring>>;

struct Options {
    std::wstring pak;               // the wallpaper's web.pak
    std::string page = "index.html";  // the page in it
    std::string properties = "{}";  // a JSON object for wallpaperPropertyListener.applyUserProperties
    std::wstring scratch;           // where the run's own directory is made (and removed)
    int width = 0, height = 0;      // device pixels
    float scale = 1;                // device pixels per CSS pixel
    int fps = 60;                   // the frame rate cap, 1..60
    std::string locale = kEnglish;
    std::string language = "en-us";  // PageLanguage
    bool ignoreGpuBlocklist = false;  // use the graphics card even where Chromium refuses it
    int processes = 10;
    unsigned long long memory = 3ull << 30;
    // The most of the whole processor its processes may use together, 1..100 (0: no cap), so that a
    // heavy page leaves the screen it is on, and the machine, room to answer.
    int cpuPercent = 50;
    std::wstring program;           // web.exe; empty: web\web.exe beside the running program
    // What the page's file properties name (PageFiles), at most 16, which it reads at
    // animelogon-files/<name> beside its page or at file:///animelogon-files/<name> (PageFileUrl).
    Files files;
    // What the page's localStorage holds as it starts: a JSON object of strings, as Host::Stored gave
    // it last time (PageStorage). Anything else starts it empty.
    std::string storage = "{}";
    // web.exe's process is made on a thread of its own (making.h), and Host::Arrive says when it is
    // there: for the lock screen, which must not wait.
    bool aside = false;
};

// The language a page is told it is shown in, as Wallpaper Engine names it (applyGeneralProperties'
// `language`, which pages pick their own words by): "zh-chs", "zh-cht", "ja-jp" or "en-us".
const char *PageLanguage(i18n::Lang lang);

// The library's files the values give a page's file properties (websettings.h): each one the library
// keeps for a page (files.h LoadForPage), once.
Files PageFiles(const websettings::Document &document, const websettings::Values &values);
// What a file property's value becomes for the page (websettings.h Properties): "animelogon-files/<name>"
// for a file the library keeps for a page, which the page may open as it is, beside its page, or
// after "file:///", as Wallpaper Engine's pages open a file's path; empty for anything else.
std::wstring PageFileUrl(const std::wstring &fileId);

struct Region {
    float x = 0, y = 0, width = 0, height = 0;  // CSS pixels
};

// What happened to a run that failed (Host::Failed).
enum class Failure { None, Exited, Refused, Stopped, Crashed, Gone, Unresponsive, Limit };

class Host {
public:
    Host();
    ~Host();
    Host(const Host &) = delete;
    Host &operator=(const Host &) = delete;

    // With Options::aside, true means only that web.exe is being made: until it has arrived it has
    // drawn nothing, and has not failed. What it is told meanwhile it finds when it starts.
    bool Start(ID3D11Device *device, const Options &options, std::wstring *why);
    // Non-blocking. A web.exe made aside does not run until this has said once that it is here.
    enum class Arrival { Waiting, Here, Failed };
    Arrival Arrive(std::wstring *why);
    // Ends web.exe and its processes and removes the run's directory. What the page stored as it
    // closed is still there for Stored. One still being made is waited for, however long that takes.
    void Stop();

    // Takes the newest frame, if web.exe has drawn one since; non-blocking.
    bool Poll();
    // The last frame taken, in a texture web.exe cannot reach; null before the first.
    ID3D11ShaderResourceView *View() const;
    ID3D11Texture2D *Texture() const;
    // The last frame as a canonical bitmap (bitmap.h); empty before the first.
    std::vector<uint8_t> Bitmap(std::wstring *why) const;
    // The last frame's pixels alone, width() x height(), B G R A with A 255, rows top to bottom, into
    // `bgra`; false before the first.
    bool Pixels(std::vector<uint8_t> *bgra, std::wstring *why) const;
    LONG Frames() const;          // frames taken
    // The last frame taken was drawn after the page had loaded, its files and all.
    bool Loaded() const;
    bool Drawing() const;         // web.exe has handed over a frame
    bool SoftwareFrames() const;  // Chromium is drawing without the graphics card
    // Whether the run has failed, and how; `why` says what web.exe or the job reported.
    // `heartbeatMs`: how long web.exe's main thread may stay silent once it has started.
    Failure Failed(std::wstring *why, unsigned heartbeatMs = 2000);
    // What web.exe last said went wrong, if anything, though the run goes on: frames of Chromium's it
    // could not take, say, for a run that shows nothing. Empty when it said nothing.
    std::wstring Said() const;

    // Tells the page it is paused, and web.exe to draw nothing; Tend then freezes it.
    void SetPaused(bool paused);
    // Called regularly: once the page has been paused for half a second, web.exe's processes are
    // suspended, so that nothing in it runs -- not its timers, not its sound or video, which go on
    // from where they were when it is unpaused -- until SetPaused(false) resumes them.
    void Tend(unsigned long long now);
    bool Frozen() const;
    void SetFps(int fps);
    // Pointer input in CSS pixels, a kPointer* kind; `delta` for a wheel, in notches (positive: away
    // from the person).
    void Pointer(uint32_t kind, float x, float y, float delta = 0);
    // kSpectrumBands levels between 0 and 1, the first half the left channel.
    void Spectrum(const float *levels);
    // Whether the page has asked for those levels (Wallpaper Engine's audio listener).
    bool Listens() const;
    // Properties that changed: a JSON object.
    void SetProperties(const std::string &json);
    // What plays, for the page's media listeners: Playing's JSON object. Given again only when it
    // has changed.
    void SetMedia(const std::string &json);
    // What the page's localStorage holds, whole, if the page has changed it since the last call: a
    // JSON object of strings as web.exe wrote it, at most kMaxStorage. web.exe's word, which a page
    // that has taken it over may make anything: it is kept, and checked when given back.
    bool Stored(std::string *json);
    // Sound written since the last call, interleaved stereo float at Rate(); at most `frames`.
    size_t Audio(float *out, size_t frames);
    // Drops the sound written so far, unread.
    void Discard();
    int Rate() const;
    std::vector<Region> Regions() const;
    int width() const;
    int height() const;

private:
    struct State;
    std::unique_ptr<State> s_;
    std::string closingStorage_;  // what the page stored as it closed, not yet taken by Stored
    bool closingStored_ = false;
};

// What a page's audio listener is given of a sound heard (Host::Spectrum), made as Wallpaper Engine
// makes it, measured against Wallpaper Engine itself (hearing.inc): the left channel's 64 levels, then
// the right's, from the latest kHearingSamples samples of each, transformed with no window; each level
// the largest of the bins it answers to, times their weights; linear in amplitude -- half as loud,
// half the level -- and well above 1 in the treble, where Wallpaper Engine's are too; nothing smoothed
// from one call to the next; and about 32 times a second. The components' spectra and the scenes hear
// the same sound their own way (spectrum.h). The logon screen gives it what the lock screen hears, the
// settings app's previews what this computer plays, so that a page moves alike in both.
constexpr size_t kHearingSamples = 2048;
class Hearing {
public:
    // The levels of `left` and `right`, each the latest `count` samples at `rate` Hz, oldest first
    // (fewer than kHearingSamples are read with silence before them); true, with them in `levels`
    // (kSpectrumBands), when they are to be given now: at most every 31 ms, as Wallpaper Engine gives
    // them.
    bool Hear(const float *left, const float *right, size_t count, float rate, unsigned long long now, float *levels);
    // One channel's 64 levels.
    void Levels(const float *samples, size_t count, float rate, float *levels);

private:
    std::vector<float> re_, im_;
    unsigned long long givenAt_ = 0;
    bool given_ = false;
};

// Takes sound from a ring of `ringFrames` interleaved stereo frames that web.exe writes into: what it
// says it has `written` in all since `*read`, at most `frames`, into `out`, and moves `*read` on.
// `written` is web.exe's word, and a page may have taken web.exe over: a count that went back is
// taken as where reading goes on from, one more than a ring ahead loses what the ring no longer
// holds, and nothing is read outside the ring or written outside `out` whatever it says.
size_t TakeSound(const float *ring, size_t ringFrames, long long written, unsigned long long *read, float *out, size_t frames);

// What plays, as a page's Wallpaper Engine media listeners are told it (Host::SetMedia, shim.js): a
// JSON object with whether media is given at all ("enabled", false where the settings' Media switch is
// off, on the boot screen and in previews other than the lock screen's), its state (0 stopped, 1
// playing, 2 paused, Wallpaper Engine's wallpaperMediaIntegration), title, artist and album, position
// and duration in seconds, and its cover as a PNG data: URL, at most 256 pixels a side, with colours
// taken from it.
class Playing {
public:
    // `now`: UTC FILETIME ticks, which the position is moved on to while it plays. Needs COM for the
    // cover's PNG.
    std::string Json(bool enabled, const data::Media &media, const data::Picture &cover, unsigned long long now);

private:
    uint64_t coverId_ = 0;
    std::string thumbnail_;  // the cover's members of the JSON object, made when it changes
};

// A page's localStorage between runs (Options::storage, Host::Stored), in one file: each wallpaper
// keeps one for the lock and logon screens, written by the overlay, and one in each account for the
// settings app's previews (wallpaper.h PageStoragePath, UserPageStoragePath). Written at most every
// two seconds while the page changes it, and when the page ends.
class PageStorage {
public:
    // `machine`: the file is the overlay's, written through an administrators-only file
    // (secure::WriteBytes) into a directory made administrators-only; otherwise it is an account's
    // own, written with the permissions its directory gives.
    PageStorage(std::wstring path, bool machine);
    ~PageStorage();  // writes what is still to be written
    PageStorage(const PageStorage &) = delete;
    PageStorage &operator=(const PageStorage &) = delete;

    // What the file holds, for Options::storage: "{}" when there is none, it cannot be read or it is
    // longer than kMaxStorage.
    std::string Load() const;
    // Takes what the page stores now from `host`, and writes it when it is due.
    void Tend(Host &host, unsigned long long now);
    // Writes what is still to be written.
    void Flush();

private:
    std::wstring path_;
    bool machine_;
    std::string pending_;
    bool dirty_ = false;
    unsigned long long writtenAt_ = 0;
};

// Where web.exe is for this program: web\web.exe beside it, or, for an installed program whose library
// is on a drive of its own, in that drive's folder (library::Folder), where the installer puts the
// runtime because of its size.
std::wstring Program();
// The same for the program in `own` (ending with a backslash), AnimeLogon being installed in
// `installDir` and `folder` being that drive's folder; either may be empty.
std::wstring ProgramFor(const std::wstring &own, const std::wstring &installDir, const std::wstring &folder);

// Whether a canonical bitmap (bitmap.h) of a page, `width` x `height`, shows something: 64 x 36
// points across it are not all one colour.
bool HasContent(const std::vector<uint8_t> &bmp, int width, int height);

// When a run's page shows what it is going to show, from its frames drawn once it has loaded (frames
// of a page still loading are not looked at, unless it has not loaded kLoadMs after its first frame):
// the first one with something on it (HasContent) -- the page's first frame, which its still is --
// or, a page that is one colour all over, once it has kept that colour for kSteadyMs. A page shows
// nothing until it has drawn a frame.
class Sight {
public:
    static constexpr unsigned long long kLookMs = 250;
    static constexpr unsigned long long kStillLookMs = 50;  // how often a still being taken looks
    static constexpr unsigned long long kSteadyMs = 8000;
    static constexpr unsigned long long kLoadMs = 10000;
    enum class Saw { Nothing, Content, OneColour };

    // Looks at the host's last frame, if it is a new one, at most once every `everyMs`: what it
    // showed, and in `bitmap` that frame (left alone when it did not look). Each look copies the frame
    // off the graphics card, so a caller stops looking once it has what it waits for.
    Saw Look(const Host &host, unsigned long long now, std::vector<uint8_t> *bitmap = nullptr,
             unsigned long long everyMs = kLookMs);
    // When a frame first showed something; 0 while none has.
    unsigned long long content() const { return content_; }
    // Before any frame showed something: the page has been one colour all over for kSteadyMs.
    bool Steady(unsigned long long now) const;
    bool Shows(unsigned long long now) const { return content_ || Steady(now); }

private:
    unsigned long long looked_ = 0, content_ = 0, steady_ = 0, first_ = 0;
    long lookedFrames_ = 0;
    uint32_t colour_ = 0;
    bool seen_ = false;
};

}  // namespace animelogon::web
