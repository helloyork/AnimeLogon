// Whether a newer AnimeLogon has been released, and a link to it that this PC can open.
//
// Each time the settings window opens, unless the person turned it off, it asks two places at
// once for the latest release: GitHub's API for the project's, and GitCode for the mirror's, which
// carries the same setup program for people GitHub is slow or closed to and catches up a few hours
// after each release. Neither needs an account. GitCode's API counts everybody without an account
// as one and refuses them all (429) for the rest of the hour once they have asked too often, so the
// mirror's latest SHA256SUMS.txt, which names the setup program, is read first and its API only when
// that gives nothing. A newer version is offered only with a link
// that answered just now: the setup program is asked for its first byte at each place that lists
// it, in the order the interface language suggests (the mirror first in Chinese), and the first
// that sends it is the link. Nothing but the program's name and version is sent.
//
// The same requests read what the Discover page shows in a version without Steam, and a notice for its
// title bar (DiscoverCheck below).
#pragma once

#include <windows.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace updates {

// A released version's numbers from "1.2.3" or "v1.2.3"; with `suffixed`, a build's own version
// may carry a pre-release suffix too ("1.2.3-rehearsal"), which is ignored. False otherwise.
bool ParseVersion(std::wstring_view text, bool suffixed, std::array<int, 3> *out);
// Whether `released` ("v1.2.4") is a later version than `own` ("1.2.3-beta1").
bool Newer(std::wstring_view released, std::wstring_view own);

// What a release API answered: the version its tag names ("1.2.3"), and whether its files include
// the setup program for that version ("AnimeLogon-1.2.3-setup.exe"). GitHub and GitCode answer
// alike for this much. False when the answer is not a release of a plain version.
struct Release {
    std::wstring version;
    bool setup = false;
};
bool ReadRelease(std::wstring_view json, Release *out);
// The same from a release's SHA256SUMS.txt ("<hash>  <file name>" a line), which names the setup
// program and is the last file to reach the mirror. False when it names no setup program of a plain
// version.
bool ReadSums(std::wstring_view sums, Release *out);
// Whether the mirror's latest release counts beside GitHub's. The mirror holds copies of GitHub's
// releases, made after each is published, so it is at most as new: a later version there is no
// release, and is not offered.
bool MirrorCounts(std::wstring_view github, std::wstring_view mirror);

// The places a release is found at.
struct Place {
    const wchar_t *host;          // the API's host
    const wchar_t *path;          // its latest release
    const wchar_t *sums;          // the latest release's SHA256SUMS.txt, read before the API is asked; or null
    const wchar_t *downloadBase;  // + "v<version>/AnimeLogon-<version>-setup.exe"
    const wchar_t *pageBase;      // + "v<version>": the release's page
    const wchar_t *releases;      // every release
};
extern const Place kGitHub, kGitCode;

// The setup program's link and its release page at a place.
std::wstring DownloadLink(const Place &place, const std::wstring &version);
std::wstring PageLink(const Place &place, const std::wstring &version);

enum class Outcome { Checking, Current, Newer, Failed };

struct Answer {
    Outcome outcome = Outcome::Checking;
    std::wstring version;   // the newer version, with Newer
    // Where it can be downloaded from, at the place that answered: empty when neither did.
    std::wstring download, page;
    std::wstring host;      // that place, as the page names it: github.com or gitcode.com
    const Place *place = nullptr;  // the place that answered first, for its list of releases
};

// One check, on a thread of its own. `done` is posted to `window` when it has its answer.
// Destroying it stops a check still running at once: its connections are closed under it.
class Check {
public:
    Check(std::wstring own, bool mirrorFirst, HWND window, UINT done);
    ~Check();
    Check(const Check &) = delete;
    Check &operator=(const Check &) = delete;

    Answer answer() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

// The person's switch, kept per account in HKCU\Software\AnimeLogon ("CheckForUpdates", 0 for off).
bool Enabled();
DWORD SetEnabled(bool on);

// --- the Discover page and the title bar's notice, without Steam -------------------------------
//
// A version without Steam has no Workshop to show on its Discover page. What the page shows instead
// is read from discover.json at the root of the repository's master branch, so that it can change
// without a new release:
//
//   {"format": 1,
//    "text":   {"zh-Hans": "...", "zh-Hant": "...", "en": "...", "ja": "..."},
//    "link":   "https://store.steampowered.com/app/<id>/AnimeLogon/",
//    "button": {"zh-Hans": "...", "en": "..."},
//    "titleBar": {"text": {"zh-Hans": "...", "en": "..."}, "link": "https://...", ...}}
//
// One line, and a button that opens `link`; `link` and `button` may be left out, and `text` and
// `button` may each be one string for every language. The page shows each in its own language
// (app/web/src/steam/DiscoverElsewhere.tsx).
//
// `titleBar` is a button in the title bar, where a newer version is offered: the Steam edition once it
// is on sale, or anything else there is to say. What it says, what it opens and when it shows are all
// written there:
//
//   "text"        its label, by language or one string for all
//   "link"        the page it opens; left out or empty, there is no button
//   "closeDays"   how many days closing it keeps it away, the day it is closed being the first: 1 (as
//                 when left out) for the rest of that day, 0 for a button that cannot be closed
//   "id"          a name for what it says: with another one it shows again to those who closed it
//   "withUpdate"  true to show beside a newer version's button; otherwise that one shows alone
//   "primary"     true for the accent color
//   "from"        when it begins to show, and
//   "until"       when it stops: "2027-03-01T17:00Z" in UTC, or "2027-03-01", a day on the PC's own
//                 clock, with `until` that day included
//
// It never shows with the check for a newer version turned off, nor in the Steam edition.
//
// The same file is on GitCode's mirror, for people GitHub is slow or closed to: the GitCode mirror
// workflow (.github/workflows/gitcode.yml) copies master's discover.json to the default branch there
// whenever it changes, and checks it every night. The two are asked one after the other, in the
// order the update check uses (the mirror first in Chinese), and the second only when the first
// gives no readable answer. GitCode's API, which may refuse everybody (above), is asked for the copy
// when neither did. Nothing but the program's name and version is sent.

// Whether `url` may be opened from discover.json: https, a host name of letters, digits, dots and
// hyphens with at most a port after it (no account, which could make it read as another host),
// printable ASCII only and nothing a browser's command line reads in another way (spaces, quotes,
// backslashes).
bool IsDiscoverLink(std::wstring_view url);

// Whether `url` is a page of Steam's store: IsDiscoverLink, on store.steampowered.com exactly, no
// port. The page then says that wallpapers are shared through Steam.
bool IsStoreLink(std::wstring_view url);

// What discover.json says.
struct DiscoverContent {
    // The line and the button's label, by language tag ("zh-Hans", "en"...); a tag of "" is one
    // string written for every language. Each is one line, at most kMostDiscoverLine characters.
    std::vector<std::pair<std::wstring, std::wstring>> text, button;
    std::wstring link;  // IsDiscoverLink, or empty for no button
    // The title bar's notice, as described above; none while `link` is empty.
    struct Notice {
        std::vector<std::pair<std::wstring, std::wstring>> text;
        std::wstring link, id;
        int closeDays = 1;
        bool withUpdate = false, primary = false;
        std::optional<ULONGLONG> from, until;  // FILETIME ticks, UTC: shown from `from` to just before `until`
    } notice;
};
constexpr size_t kMostDiscoverLine = 200;
constexpr int kMostCloseDays = 36500;

// Reads discover.json. False when `json` is not one (unreadable, not an object, no format number),
// so that the next place is asked; true otherwise, with what it says in `content`. A later format
// than this version reads says nothing to it; so does any member that is not as described above.
bool ReadDiscover(std::wstring_view json, DiscoverContent *content);

// Where discover.json is read from: GitHub's master branch, GitCode's copy of it, and that copy
// through GitCode's contents API, which answers with the file inside JSON (FromGitCodeContents).
extern const wchar_t *const kDiscoverUrls[3];

// The file in an answer of GitCode's contents API, {"type": "file", "encoding": "base64",
// "content": "..."}, or false when `answer` is not one.
bool FromGitCodeContents(std::wstring_view answer, std::string *file);

struct DiscoverAnswer {
    bool done = false;
    DiscoverContent content;
    std::wstring host;  // the place that answered (github.com, gitcode.com), or empty when none did
};

// A moment as `from` and `until` write it, in FILETIME ticks (UTC). A day alone is its first moment on
// this PC's clock, or with `dayEnds` the next day's. Nothing when `text` is neither.
std::optional<ULONGLONG> ReadMoment(std::wstring_view text, bool dayEnds);

// The person's closing of a notice: which one, and the day (LocalDay).
struct Closed {
    std::wstring id;
    LONGLONG day = 0;
};
// A day as a number, one more than the day before it.
LONGLONG LocalDay(const SYSTEMTIME &local);

// Whether the title bar shows the notice at `now` (FILETIME ticks, UTC), on the day `today`: there is
// one and it is its time, the check for a newer version is on, that check has ended without one unless
// the notice shows beside it, and the person has not closed it for today.
bool ShowsNotice(const DiscoverContent::Notice &notice, bool enabled, Outcome outcome, ULONGLONG now, LONGLONG today,
                 const std::optional<Closed> &closed);
// The same now, with what this account last closed: HKCU\Software\AnimeLogon, "NoticeClosed", as
// "<day> <id>".
bool ShowsNotice(const DiscoverContent::Notice &notice, Outcome outcome);
DWORD CloseNotice(const DiscoverContent::Notice &notice);

// One reading of discover.json, on a thread of its own; `done` is posted to `window` when it has its
// answer. GitCode's copy is asked first when `mirrorFirst`. With `file`, that file is read instead of
// the network (only for testing in the sandbox). Destroying it stops a reading still running at once.
class DiscoverCheck {
public:
    DiscoverCheck(std::wstring own, bool mirrorFirst, std::wstring file, HWND window, UINT done);
    ~DiscoverCheck();
    DiscoverCheck(const DiscoverCheck &) = delete;
    DiscoverCheck &operator=(const DiscoverCheck &) = delete;

    DiscoverAnswer answer() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

}  // namespace updates
