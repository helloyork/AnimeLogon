// What the files of the settings window's Host (host.cpp and host_*.cpp) share apart from host.h: the
// window's own messages and timers, the page's origin, and the helpers more than one of them uses, which
// are defined in host.cpp.
#pragma once

#include "host.h"

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace app {

namespace hostshared {

constexpr wchar_t kOrigin[] = L"https://animelogon.invalid/";

constexpr UINT kImportProgress = WM_APP + 10;
constexpr UINT kImportDone = WM_APP + 11;
constexpr UINT kPageMessage = WM_APP + 12;
constexpr UINT kWorkshopFound = WM_APP + 13;
constexpr UINT kReveal = WM_APP + 14;  // the icon asked: the window comes forward
constexpr UINT kReread = WM_APP + 15;  // the icon changed settings.ini
constexpr UINT kExportDone = WM_APP + 17;
constexpr UINT kOpen = WM_APP + 18;  // a later start of the program asked to import a theme package
constexpr UINT kDiagnosticsDone = WM_APP + 22;
constexpr UINT kEnergySaver = WM_APP + 23;  // Windows' energy saver went on or off (data::WatchEnergySaver)
constexpr UINT kWarm = WM_APP + 24;  // the browser is starting: time to get the renderer ready
constexpr UINT kUpdateDone = WM_APP + 25;  // the check for a newer version has its answer (updates.h)
constexpr UINT kDiscoverDone = WM_APP + 26;  // discover.json has been read, or could not be (updates.h)

// The window's timers: the one that lets go of idle scene previews, the one that reads the
// displays again once a change of them has settled (Windows says so several times in a row), and
// the one that posts held messages again once no change waits for its prompt (Host::Hold), and
// the one that closes the window when the page has not answered that it may close (WM_CLOSE), and the
// one that starts the browser again when the app's last one was still closing (StartBrowser).
constexpr UINT_PTR kIdleTimer = 1, kDisplaysTimer = 2, kHeldTimer = 3, kCloseTimer = 4, kBrowserTimer = 5;

// A folder of Wallpaper Engine's wallpapers, read-only, so the page can show their previews and
// play their videos before they are imported: r0.workshop.animelogon.invalid for the first.
std::wstring WorkshopHost(size_t folder);

// A file dialog's list of filters, as OPENFILENAME takes it: each name, then its patterns.
std::wstring Filters(std::initializer_list<std::pair<std::wstring, const wchar_t *>> entries);

// The same, for the types of what is imported (importable.h), named in the page's language.
std::wstring FiltersOf(const std::vector<importable::Filter> &entries);

std::wstring PickFile(HWND owner, const wchar_t *filter, const wchar_t *extension, bool save,
                      const std::wstring &suggested);

// A name as a file name: the characters Windows does not allow become underscores.
std::wstring FileNameFor(const std::wstring &name);

bool EndsWith(const std::wstring &text, const wchar_t *suffix);

bool WriteBytes(const std::wstring &path, const std::string &bytes);

// One query parameter of a request's URI, or empty.
std::wstring Param(const std::wstring &query, const wchar_t *name);

UINT ParamSize(const std::wstring &query, const wchar_t *name, UINT fallback, UINT most);

bool IsWeb(const Library &library, const std::wstring &ref);

// The name Windows' sign-in screen shows for the person running this window: their full name
// when the account has one, else the account name.
std::wstring AccountName();

// The file of their account picture as the sign-in screen draws it (192 px), or empty when they
// have none and Windows draws its default one.
std::wstring AccountPicture();

// How a tilted panel is seen (tilt.h View), in the picture's pixels: its plane (a, b, d, e, g, h), the middle
// that is told about, how far it is moved.
void WriteTilt(json::Writer &w, const std::optional<animelogon::tilt::View> &tilt);

// One piece of a component's glass for the page (pictures.h Glass), in the picture's pixels: its
// instance, its box and corners, how visible it is, its filter as CSS, and its bevel's width, bend and split.
void WriteGlass(json::Writer &w, const Glass &g);

// What covers the components the page draws itself, by instance (Host::Covers); nothing when nothing does.
void WriteCovers(json::Writer &w, const std::map<std::wstring, std::wstring> &covers);

// Where the wallpaper is divided at its layers (parts.h): into how many `pieces` over the lowest part, and how many of
// them lie under each component that is shown, its place in `levels`.
void WriteLevels(json::Writer &w, const Division &division, const animelogon::theme::Theme &t);

// SharedFrame's: the body is JSON saying where in the shared memory the frame is.
constexpr const wchar_t *kSharedFrame = L"X-Scene-Shared: 1";

}  // namespace hostshared

// Each of Host's files uses them as it used them when they were all in host.cpp.
using namespace hostshared;

}  // namespace app
