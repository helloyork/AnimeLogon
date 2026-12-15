// Which graphics card draws the lock screen, the start-up screen and the settings app's previews.
// `render_gpu` in settings.ini names a card, or leaves the choice to Windows' graphics settings
// (Settings > System > Display > Graphics), as they stand for AnimeLogon's programs. Windows keeps
// those per person, so a program running as SYSTEM, as the lock screen does, does not get them
// applied by itself: it reads the person's own (WindowsPreference) and asks for that card (Pick).
// When nothing is chosen there either, it is the card the main display is connected to. Windows'
// default for a program is not always that one, nor the same for every program: on a notebook whose
// panel is on the integrated graphics, the lock screen was given the dedicated card and the settings
// app the integrated one.
#pragma once

#include <windows.h>

#include <dxgi1_6.h>
#include <wrl/client.h>

#include <string>
#include <string_view>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace animelogon::gpu {

// A card as `render_gpu` names it: its PCI vendor, device and subsystem ids in lowercase hex,
// "vvvv:dddd:ssssssss". Unlike the LUID Windows gives a card each time it starts, it stays the same
// across restarts and driver updates. Two cards of one make and board share it; the first Windows
// lists is the one taken.
std::wstring IdOf(const DXGI_ADAPTER_DESC1 &d);
bool IsId(std::wstring_view text);

struct Card {
    std::wstring id;    // IdOf
    std::wstring name;  // as Windows names the card (Device Manager, Task Manager)
};
// The cards of this computer that draw, in Windows' order, one for each id. Windows' software
// renderer and Microsoft's own adapters (remote desktop's, the basic display driver's) are left out.
std::vector<Card> Cards();

// What Windows' graphics settings ask for a program.
enum class Preference { None, PowerSaving, HighPerformance };
// The preference in the data of one entry of Software\Microsoft\DirectX\UserGpuPreferences in a
// person's hive ("GpuPreference=2;" and the like): None for data without it, `0` (Windows decides)
// or a value this does not know.
Preference ParsePreference(std::wstring_view data);
// The preference a person gave AnimeLogon there, `hive` being HKCU or HKU\<their SID>: the entry for
// the lock screen's program, else the settings app's, in the install folder or beside this program;
// else the one given while the programs were on the library's drive (library.h), before an update
// moved them: Windows keeps these by a program's path.
Preference WindowsPreference(HKEY hive);
// As the start-up screen remembers it: `none`, `power_saving`, `high_performance`.
const wchar_t *ToString(Preference p);
bool Parse(std::wstring_view text, Preference *p);

// The adapter the main display is connected to. False, `luid` left as it was, with no display on or
// where Windows does not say (a session that is not the console's). Asked of Windows' display
// configuration, not of DXGI: to a program whose default is the dedicated card of such a notebook, DXGI
// lists the panel as that card's own, although the integrated graphics drive it.
bool MainDisplayAdapter(LUID *luid);

// An adapter as DXGI lists it: `draws` for a card, not for what Cards leaves out.
struct Adapter {
    LUID luid{};
    std::wstring id;  // IdOf
    bool draws = false;
};
// Which of `listed`, in Windows' order, to draw on for a display connected to `display`: the first with
// that adapter's id, since a virtual display's driver lists the card it draws on a second time, under
// another LUID. -1 when there is nothing to choose, the computer having one card, and when the display is
// on none of them.
int ForDisplay(const std::vector<Adapter> &listed, const LUID &display);

// The card to draw on: the one `choice` (`render_gpu`; empty for automatic) names when this computer
// has it, else the one `preference` asks Windows for, else the main display's (ForDisplay); null for
// Windows' own first card, which a device made without naming one is on. `why` says which and why, for
// a log.
Microsoft::WRL::ComPtr<IDXGIAdapter1> Pick(std::wstring_view choice, Preference preference, std::wstring *why = nullptr);
// Pick for the person running this program, by settings.ini and their own graphics settings: the
// card the settings app's previews draw on, so that they look as the lock screen will.
Microsoft::WRL::ComPtr<IDXGIAdapter1> ForThisPerson(std::wstring *why = nullptr);
// A Direct3D device on that card, ready for Direct2D; on Windows' default card when none is asked for
// or the one asked for makes none, and then, with `software`, on Windows' software renderer. Every
// device the settings app and its imports draw on is made here: one made on another card than the rest
// wakes that card, and keeps both at work.
HRESULT DeviceForThisPerson(bool software, ID3D11Device **device, ID3D11DeviceContext **context = nullptr);

// The name of the card Pick gave, Windows' first for null; empty without any.
std::wstring NameOf(IDXGIAdapter1 *adapter);
// The card's LUID, which a child drawing for this process is given (scene.exe, web.exe); zero for null.
LUID LuidOf(IDXGIAdapter1 *adapter);
// The argument that has a browser (WebView2) draw on that card, `--use-adapter-luid=<high>,<low>`;
// empty for null, which leaves the choice to the browser.
std::wstring BrowserArgument(IDXGIAdapter1 *adapter);

}  // namespace animelogon::gpu
