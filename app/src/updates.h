// Whether a newer AnimeLogon has been released, and a link to it that this PC can open.
//
// Each time the settings window opens, unless the person turned it off, it asks two places at
// once for the latest release: GitHub's API for the project's, and GitCode's for the mirror's,
// which carries the same setup program for people GitHub is slow or closed to and catches up a few
// hours after each release. Neither needs an account. A newer version is offered only with a link
// that answered just now: the setup program is asked for its first byte at each place that lists
// it, in the order the interface language suggests (the mirror first in Chinese), and the first
// that sends it is the link. Nothing but the program's name and version is sent.
//
// The same requests read what the Discover page shows in a version without Steam (DiscoverCheck below).
#pragma once

#include <windows.h>

#include <array>
#include <memory>
#include <string>
#include <string_view>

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

// The places a release is found at.
struct Place {
    const wchar_t *host;          // the API's host
    const wchar_t *path;          // its latest release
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

// --- the Discover page without Steam ---------------------------------------------------------
//
// A version without Steam has no Workshop to show on its Discover page. What the page shows instead
// is read from discover.json at the root of the repository's master branch, so that it can change
// without a new release: {"format": 1, "store": "https://store.steampowered.com/app/<id>/..."}, or
// an empty store for none. GitHub is asked first and GitCode's mirror only when GitHub gives no
// readable answer. Nothing but the program's name and version is sent.

// Whether `url` is a page of Steam's store: https, on store.steampowered.com exactly (no port, no
// account), printable ASCII only. Nothing else is opened from discover.json.
bool IsStoreLink(std::wstring_view url);

// Reads discover.json. False when `json` is not one (unreadable, not an object, no format number),
// so that the next place is asked; true otherwise, with the store page in `store` when it names one
// this version can use: format 1 and IsStoreLink. A later format is read as naming none.
bool ReadDiscover(std::wstring_view json, std::wstring *store);

// Where discover.json is read from, in order.
extern const wchar_t *const kDiscoverUrls[2];

struct DiscoverAnswer {
    bool done = false;
    std::wstring store;  // the Steam store's page, or empty
    std::wstring host;   // the place that answered (github.com, gitcode.com), or empty when none did
};

// One reading of discover.json, on a thread of its own; `done` is posted to `window` when it has its
// answer. With `file`, that file is read instead of the network (only for testing in the sandbox).
// Destroying it stops a reading still running at once.
class DiscoverCheck {
public:
    DiscoverCheck(std::wstring own, std::wstring file, HWND window, UINT done);
    ~DiscoverCheck();
    DiscoverCheck(const DiscoverCheck &) = delete;
    DiscoverCheck &operator=(const DiscoverCheck &) = delete;

    DiscoverAnswer answer() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

}  // namespace updates
