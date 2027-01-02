// The input of a live screen: raw input and a pen or finger waking it, the components' buttons, keys
// and sliders (press.h), and the web wallpapers' pointer; and the window procedure of every window the
// overlay makes, which also hears of the session locking, the display's power, the displays changing
// and Windows shutting down.

#include "overlay.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "animelogon/alctext.h"
#include "animelogon/components.h"
#include "animelogon/fronthost.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"

#include "events.h"
#include "inputsink.h"
#include "keyhook.h"

namespace overlay {

// The components' buttons (press.h): the screen's presenter and components while it is up and
// they take presses (settings.ini `component_input`); null otherwise.
press::Router g_press;
Presenter *g_pressPresenter = nullptr;
ComponentLayer *g_pressLayer = nullptr;
// The pen or finger holding a button down, and what it is.
UINT32 g_pressPointer = 0;
press::Device g_pressDevice = press::Device::Mouse;
// The mouse moved by a packet without a position of its own: the cursor is asked again once a frame
// (SettlePointer), as it may not yet have reached where that packet takes it when the packet is read.
bool g_pointerUnsettled = false;
// What sets the volume and brightness for them, while a component reads or sets those, and what
// asks things of what plays.
SystemControl *g_pressSystem = nullptr;
MediaControl *g_pressMedia = nullptr;
// The link to the service for the components' backends while the screen is up, and for each instance
// (ComponentLayer's index) the component it places, its id in its theme, and that theme.
ServiceCalls *g_pressCalls = nullptr;
std::vector<PressCaller> g_pressCallers;
// What each key the components take does (<keys>), by virtual-key code: that of the first instance
// that takes it, the primary display's theme's in its order first. The keyboard hook gives one
// press of one of them to a component each time the screen comes up (keyhook.h).
std::map<DWORD, press::Outcome> g_pressKeys;
// The components' frontend scripts while the screen is up (fronthost.h): their buttons' handlers,
// keys and sliders go to them.
animelogon::front::Screen *g_pressFronts = nullptr;
// The web wallpapers while the screen is up and the settings let what is on it be used: the pointer
// reaches the page under it, and a press the page takes there goes to it (webwalls.h). The pen or
// finger a page has, until it lifts.
WebWalls *g_webs = nullptr;
UINT32 g_webPointer = 0;

// The displays with a web wallpaper, and the theme each shows.
std::vector<std::pair<RECT, std::wstring>> g_webThemes;
// When somebody last pressed a component that has a script, or a web wallpaper, of each theme on this
// screen: what they did there may be kept nowhere else (lockedturn.h).
std::map<std::wstring, ULONGLONG> g_touched;

WebWalls *Webs() { return g_overlay.woke ? nullptr : g_webs; }

void TouchedScript(size_t instance) {
    if (g_pressFronts && instance < g_pressCallers.size() && !g_pressFronts->Variables(instance).nil())
        g_touched[g_pressCallers[instance].theme] = GetTickCount64();
}

void TouchedPage(POINT at) {
    for (const auto &[display, theme] : g_webThemes)
        if (PtInRect(&display, at)) g_touched[theme] = GetTickCount64();
}

// Whether `at` is where a pen or finger starts the swipe up that wakes the screen whatever is under
// it: near the bottom edge of its display (press.h).
bool SwipeStartsAt(POINT at) {
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi)) return true;
    const LONG height = mi.rcMonitor.bottom - mi.rcMonitor.top;
    return at.y >= mi.rcMonitor.bottom - (LONG)(press::kSwipeStarts * height);
}

bool Pressing() { return g_pressPresenter && g_pressLayer && !g_overlay.woke; }

std::optional<press::Hit> PressableAt(POINT at, RECT *display) {
    return Pressing() ? g_pressPresenter->PressableAt(at, display) : std::nullopt;
}

// A wallpaper action (alc::WallpaperAction), for as long as the screen is up. Setting the music's
// level unmutes it, as the system volume does.
void DoWallpaper(const animelogon::alc::WallpaperAction &a) {
    using What = animelogon::alc::WallpaperAction::What;
    switch (a.what) {
    case What::Volume:
        g_overlay.wallpaperLevel =
            std::clamp(a.set ? (float)a.amount / 100.0f : g_overlay.wallpaperLevel + (float)a.amount / 100.0f, 0.0f, 1.0f);
        g_overlay.wallpaperMute = false;
        break;
    case What::Mute:
        g_overlay.wallpaperMute = !g_overlay.wallpaperMute;
        break;
    }
    g_music.SetLevel(g_overlay.wallpaperMute ? 0.0f : g_overlay.wallpaperLevel);
}

// What the log says of a key press a component took: not which function or action it led to, which a
// component with one for each of its keys would give the key away by.
constexpr const wchar_t *kKeyTaken = L"components: a key press went to a component -- the one this time";

// Carries out what pressing answered; `what` names, for the log, what woke the screen. `key`: it is
// a key press a component took, of which the log says no more than kKeyTaken.
// `script`: a frontend script asked for the action (a built-in method), already checked against its
// <permissions>. `event`: an element's pointer event (press::Router::TakeEvents), not logged, as the
// pointer moving about the screen makes them.
void Act(const press::Outcome &o, const wchar_t *what, bool key, bool script, bool event) {
    if (o.wake) {
        g_press.Cancel();
        Wake(what);
    } else if (o.call.script && !o.call.function.empty() && g_pressLayer) {
        // A function of the component's frontend script; its arguments may be someone's own words.
        if (key) ALOG(L"%s", kKeyTaken);
        else if (!event) ALOG(L"components: a button -- the frontend script's %s", o.call.function.c_str());
        if (!o.sound.empty()) g_music.PlayEffect(g_pressLayer->SoundPath(o.instance, o.sound), 1.0f);
        if (!event) TouchedScript(o.instance);
        if (g_pressFronts) g_pressFronts->Event(o.instance, o.call.function, o.call.args);
    } else if (!o.action.empty() && g_pressLayer && g_pressFronts && g_pressFronts->Bind(o.instance, o.action)) {
        // A slider on a variable of the frontend script: it shows the new value at once.
        TouchedScript(o.instance);
        g_pressLayer->SetScript(o.instance, g_pressFronts->Variables(o.instance));
    } else if (!o.call.function.empty() && g_pressLayer) {
        // A call of the component's backend: what it does comes back as the component's store, and
        // the button shows its pending: until the answer. Its arguments may be someone's own words:
        // not logged.
        if (key) ALOG(L"%s", kKeyTaken);
        else if (!event) ALOG(L"components: a button -- service.%s", o.call.function.c_str());
        if (!o.sound.empty()) g_music.PlayEffect(g_pressLayer->SoundPath(o.instance, o.sound), 1.0f);
        if (g_pressCalls && o.instance < g_pressCallers.size()) {
            g_pressCalls->Call(o.instance, o.button, g_pressCallers[o.instance].component, g_pressCallers[o.instance].instance, o.call);
            g_pressLayer->SetPending(o.instance, g_pressCalls->Pending(o.instance));
        }
    } else if (!o.action.empty() && g_pressLayer) {
        animelogon::alc::SystemAction system;
        animelogon::alc::MediaAction media;
        animelogon::alc::WallpaperAction wallpaper;
        const bool isSystem = animelogon::alc::ParseSystemAction(o.action, &system);
        const bool isMedia = !isSystem && animelogon::alc::ParseMediaAction(o.action, &media);
        const bool isWallpaper = !isSystem && !isMedia && animelogon::alc::ParseWallpaperAction(o.action, &wallpaper);
        // A slider sets its value at each whole percent it is dragged through: not logged one by one.
        const bool dragged = (isSystem && system.how == animelogon::alc::SystemAction::How::Set) ||
                             (isMedia && media.what == animelogon::alc::MediaAction::What::Progress && !media.relative) ||
                             (isWallpaper && wallpaper.what == animelogon::alc::WallpaperAction::What::Volume && wallpaper.set);
        if (key) ALOG(L"%s", kKeyTaken);
        else if (!dragged && !event) ALOG(L"components: %s -- %s", script ? L"a frontend script" : L"a button", o.action.c_str());
        // The button's sound, as it does what it says (heard only when the settings let components be).
        if (!o.sound.empty()) g_music.PlayEffect(g_pressLayer->SoundPath(o.instance, o.sound), 1.0f);
        if (o.action == L"wake") {
            g_press.Cancel();
            Wake(key ? L"a component's key" : script ? L"a component's script" : L"a component's button");
        } else if (isSystem) {
            if (g_pressSystem) g_pressSystem->Do(system);
        } else if (isMedia) {
            if (g_pressMedia) g_pressMedia->Do(o.action, media);
        } else if (isWallpaper) {
            DoWallpaper(wallpaper);
        } else {
            g_pressLayer->Turn(o.instance, o.action);
        }
    }
    if (g_pressLayer) g_pressLayer->SetPointer(g_press);
}

// Carries out the pointer events the router has made (press::Router::TakeEvents): elements'
// on:pointerdown, on:pointerup, on:pointerenter and on:pointerleave, in order. One that wakes the
// screen ends them.
void ActEvents() {
    for (const press::Outcome &e : g_press.TakeEvents()) {
        if (!Pressing()) return;
        Act(e, L"", false, false, true);
    }
}

// The pointer -- the mouse, or a pen or finger -- is at `at`: what it is over (press::Router::Hover)
// and where it is for the components' Pointer. Null: it has gone, a finger lifted or a pen out of
// range, and what it was over is left where it was last.
void PointTo(const POINT *at) {
    static POINT last{};
    if (!Pressing()) return;
    if (at) last = *at;
    g_press.Hover(at ? g_pressPresenter->HoversAt(*at) : std::vector<press::Hit>{}, last);
    g_pressPresenter->PointerAt(at, g_press.HoldingInstance());
    ActEvents();
    if (g_pressLayer) g_pressLayer->SetPointer(g_press);
}

// A raw packet before it is looked at for a wake (inputsink::Filter). The key press the keyboard
// hook gave a component is spent. Of the mouse's: a press at a dark display only lights it, and
// the left button pressed on a component's button goes to the button; the cursor says where.
// Everything else wakes the screen as it always did.
bool RouteRaw(RAWINPUT &input, DWORD tick) {
    if (input.header.dwType == RIM_TYPEKEYBOARD)
        return input.header.dwSize >= offsetof(RAWINPUT, data) + sizeof(RAWKEYBOARD) &&
               wake::OfGivenKey(keyhook::State().given.load(), keyhook::State().givenUp.load(), input.data.keyboard.VKey, tick);
    if (input.header.dwType != RIM_TYPEMOUSE || !g_overlay.intent.Fresh(tick)) return false;
    USHORT &flags = input.data.mouse.usButtonFlags;
    constexpr USHORT kDowns = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_MIDDLE_BUTTON_DOWN |
                              RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN;
    if (!g_overlay.displayOn) {
        flags &= ~kDowns;
        return false;
    }
    const bool pressing = Pressing();
    WebWalls *webs = Webs();
    if (!pressing && !webs) return false;
    POINT at{};
    if (input.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) {
        const bool all = (input.data.mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
        RECT screen{};
        screen.left = all ? GetSystemMetrics(SM_XVIRTUALSCREEN) : 0;
        screen.top = all ? GetSystemMetrics(SM_YVIRTUALSCREEN) : 0;
        screen.right = screen.left + GetSystemMetrics(all ? SM_CXVIRTUALSCREEN : SM_CXSCREEN);
        screen.bottom = screen.top + GetSystemMetrics(all ? SM_CYVIRTUALSCREEN : SM_CYSCREEN);
        at = press::AbsolutePoint(input.data.mouse.lLastX, input.data.mouse.lLastY, screen);
    } else {
        if (!GetCursorPos(&at)) return false;
        g_pointerUnsettled = true;
    }
    RECT display{};
    const std::optional<press::Hit> hit = PressableAt(at, &display);
    if (pressing) {
        PointTo(&at);
        Act(g_press.Move(press::Device::Mouse, at, hit), L"");
    }
    // A component's element over the wallpaper has the pointer there: the page under it hears the
    // pointer leave.
    if (webs) webs->Move(hit ? nullptr : &at);
    if (pressing && (flags & RI_MOUSE_LEFT_BUTTON_DOWN) && !g_press.Holding()) {
        const press::Outcome o = g_press.Down(press::Device::Mouse, at, hit, display, PreciseSeconds());
        if (!o.wake) {
            flags &= ~RI_MOUSE_LEFT_BUTTON_DOWN;  // the button has it
            g_pressDevice = press::Device::Mouse;
            if (hit) TouchedScript(hit->instance);
            ActEvents();  // its on:pointerdown first
            Act(o, L"");
        }
    }
    // A press no component has goes to the web wallpaper under it, if it takes clicks there.
    if (webs && !hit && (flags & RI_MOUSE_LEFT_BUTTON_DOWN) && !g_press.Holding() && webs->Down(at)) {
        flags &= ~RI_MOUSE_LEFT_BUTTON_DOWN;  // the page has it
        TouchedPage(at);
    }
    if (flags & RI_MOUSE_LEFT_BUTTON_UP) {
        if (pressing) {
            const press::Outcome o = g_press.Up(press::Device::Mouse, at, hit);
            ActEvents();  // the on:pointerup of what was pressed, before the press counts
            Act(o, L"");
            PointTo(&at);  // nothing is held now: Pointer is only where the pointer is
        }
        if (webs && webs->Holding() && g_webPointer == 0) webs->Up(at);
    }
    if (flags & RI_MOUSE_WHEEL) {
        const SHORT turned = (SHORT)input.data.mouse.usButtonData;
        if (!hit && webs && webs->Wheel(at, (float)turned / WHEEL_DELTA)) TouchedPage(at);
        else if (pressing) Act(g_press.Wheel(hit, turned), L"");
    }
    if (pressing && (flags & (kDowns & ~RI_MOUSE_LEFT_BUTTON_DOWN))) g_press.Cancel();
    return false;
}

// Once a frame after the mouse moved by a relative packet: where the cursor has got to by now, so
// that what is hovered (and a slider being dragged) ends where the pointer did.
void SettlePointer() {
    if (!g_pointerUnsettled) return;
    g_pointerUnsettled = false;
    POINT at{};
    WebWalls *webs = Webs();
    if ((!Pressing() && !webs) || !GetCursorPos(&at)) return;
    RECT display{};
    const std::optional<press::Hit> hit = PressableAt(at, &display);
    if (Pressing()) {
        PointTo(&at);
        Act(g_press.Move(press::Device::Mouse, at, hit), L"");
    }
    if (webs) webs->Move(hit ? nullptr : &at);
}

// A pen or finger on the screen (WM_POINTERDOWN, -UPDATE, -UP): where it is, and which device.
bool PointerAt(WPARAM wp, POINT *at, press::Device *device) {
    POINTER_INFO info{};
    if (!GetPointerInfo(GET_POINTERID_WPARAM(wp), &info)) return false;
    *at = info.ptPixelLocation;
    *device = info.pointerType == PT_PEN ? press::Device::Pen : press::Device::Touch;
    return true;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK) g_overlay.lockNotified = true;
        else if (wp == WTS_SESSION_UNLOCK || wp == WTS_SESSION_LOGON || wp == WTS_SESSION_LOGOFF)
            g_overlay.lockNotified = false;
        return 0;
    case WM_INPUT:
        if (hwnd == g_overlay.inputWindow) {
            if (inputsink::ReadMessage(reinterpret_cast<HRAWINPUT>(lp), g_overlay.intent, (DWORD)GetMessageTime(), RouteRaw))
                Wake(L"a press seen by raw input");
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_POINTERDOWN: {
        // A pen or a finger touching the screen wakes it as a click does, on whichever of the
        // windows it touched; nothing is withheld. A pen hovering or coming into range sends no
        // WM_POINTERDOWN. The mouse is left to raw input: without EnableMouseInPointer it sends
        // no pointer messages, and a touchpad's clicks are mouse clicks. At a dark display it
        // only lights it; on a component's button it presses the button.
        POINTER_INPUT_TYPE type = PT_POINTER;
        const bool penOrTouch = GetPointerType(GET_POINTERID_WPARAM(wp), &type) && (type == PT_PEN || type == PT_TOUCH);
        const DWORD tick = (DWORD)GetMessageTime();
        if (penOrTouch && g_overlay.intent.Fresh(tick)) {
            if (!g_overlay.displayOn) return DefWindowProcW(hwnd, msg, wp, lp);
            POINT at{};
            press::Device device = press::Device::Touch;
            RECT display{};
            if (Pressing() && !g_press.Holding() && PointerAt(wp, &at, &device))
                if (const std::optional<press::Hit> hit = PressableAt(at, &display)) {
                    g_pressPointer = GET_POINTERID_WPARAM(wp);
                    g_pressDevice = device;
                    PointTo(&at);  // what it touched is entered first, as on a web page
                    const press::Outcome o = g_press.Down(device, at, hit, display, PreciseSeconds());
                    if (!o.wake) TouchedScript(hit->instance);
                    ActEvents();
                    Act(o, L"");
                    return DefWindowProcW(hwnd, msg, wp, lp);
                }
            // On a web wallpaper that takes clicks there, away from the bottom edge where the swipe up
            // starts, the pen or finger is the page's until it lifts.
            WebWalls *webs = Webs();
            if (webs && !webs->Holding() && !g_press.Holding() && PointerAt(wp, &at, &device) && !SwipeStartsAt(at) &&
                !PressableAt(at, nullptr) && webs->Down(at)) {
                g_webPointer = GET_POINTERID_WPARAM(wp);
                TouchedPage(at);
                return DefWindowProcW(hwnd, msg, wp, lp);
            }
        }
        if (g_overlay.intent.ObservePointer(penOrTouch, tick))
            Wake(type == PT_PEN ? L"a pen touching the screen" : L"a touch on the screen");
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_POINTERUPDATE:
    case WM_POINTERUP: {
        // The pen or finger holding a button: it may slide off it, swipe up from the bottom edge,
        // or let go.
        POINT at{};
        press::Device device = press::Device::Touch;
        // The pen or finger a web wallpaper's page has goes on to it until it lifts.
        if (g_webPointer && GET_POINTERID_WPARAM(wp) == g_webPointer) {
            WebWalls *webs = Webs();
            if (webs && PointerAt(wp, &at, &device)) {
                webs->Move(&at);
                if (msg == WM_POINTERUP) webs->Up(at);
            }
            if (msg == WM_POINTERUP || !webs) g_webPointer = 0;
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        if (g_press.Holding() && g_pressDevice != press::Device::Mouse && GET_POINTERID_WPARAM(wp) == g_pressPointer &&
            PointerAt(wp, &at, &device)) {
            const std::optional<press::Hit> hit = PressableAt(at, nullptr);
            if (msg == WM_POINTERUP) {
                g_pressPointer = 0;
                const press::Outcome o = g_press.Up(g_pressDevice, at, hit);
                ActEvents();
                Act(o, L"");
                // A lifted finger is over nothing; a pen goes on hovering where it is.
                PointTo(g_pressDevice == press::Device::Touch ? nullptr : &at);
            } else {
                PointTo(&at);
                Act(g_press.Move(g_pressDevice, at, hit), L"a swipe up from the bottom edge");
            }
        } else if (msg == WM_POINTERUPDATE && !g_press.Holding() && (Pressing() || Webs())) {
            // A pen hovering over the screen, not touching it, hovers as the mouse does; it never wakes.
            POINTER_INFO info{};
            if (GetPointerInfo(GET_POINTERID_WPARAM(wp), &info) && info.pointerType == PT_PEN &&
                !(info.pointerFlags & POINTER_FLAG_INCONTACT)) {
                at = info.ptPixelLocation;
                if (Pressing()) PointTo(&at);
                if (WebWalls *webs = Webs()) webs->Move(PressableAt(at, nullptr) ? nullptr : &at);
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_POINTERLEAVE: {
        // A hovering pen gone out of range is over nothing any more.
        POINTER_INPUT_TYPE type = PT_POINTER;
        if (!g_press.Holding() && Pressing() && GetPointerType(GET_POINTERID_WPARAM(wp), &type) && type == PT_PEN) PointTo(nullptr);
        if (WebWalls *webs = Webs(); webs && !g_webPointer && GetPointerType(GET_POINTERID_WPARAM(wp), &type) && type == PT_PEN)
            webs->Move(nullptr);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case keyhook::kWakeMessage:  // a withheld wake key, from the hook thread
        Wake(L"the wake key, withheld");
        return 0;
    case keyhook::kTakeMessage: {  // a key press the hook gave a component; the screen stays up
        const auto it = g_pressKeys.find((DWORD)wp);
        if (Pressing() && it != g_pressKeys.end()) Act(it->second, L"", true);
        return 0;
    }
    case WM_HOTKEY:
        if (wp == kReturnHotkeyId) g_overlay.returnAsked = true;
        if (wp == kRescueHotkeyId) {
            ALOG(L"rescue: Ctrl+Alt+F11 -- taking the video off and pausing it");
            g_overlay.leaving = true;
            animelogon::machine::WritePausedMarker(L"Ctrl+Alt+F11 on the logon screen");
            PostQuitMessage(0);
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_POWERSETTINGCHANGE && lp) {
            const auto *s = reinterpret_cast<const POWERBROADCAST_SETTING *>(lp);
            if (IsEqualGUID(s->PowerSetting, kConsoleDisplayState) && s->DataLength >= sizeof(DWORD)) {
                const DWORD state = *reinterpret_cast<const DWORD *>(s->Data);
                const bool on = state != 0;  // 0 off, 1 on, 2 dimmed (on)
                if (on != g_overlay.displayOn) {
                    g_overlay.displayOn = on;
                    keyhook::State().displayOff.store(!on);
                    if (!on) {
                        LASTINPUTINFO li{sizeof(li), 0};
                        g_overlay.displayOffInput = GetLastInputInfo(&li) ? li.dwTime : 0;
                        g_overlay.displayOffAt = GetTickCount64();
                        keyhook::DarkenLatch();
                    } else {
                        ALOG(L"power: the display is on again after %llu ms",
                             g_overlay.displayOffAt ? GetTickCount64() - g_overlay.displayOffAt : 0ull);
                    }
                }
            }
        }
        return TRUE;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        g_overlay.displaysChanged = true;
        return msg == WM_DPICHANGED ? 0 : DefWindowProcW(hwnd, msg, wp, lp);
    case WM_ENDSESSION:
        // Off the screen, and alive: an overlay that exited here would be replaced by the
        // launcher, and the replacement, finding nobody signed in on the logon desktop, would
        // cover Windows' shutdown or update screen. The flag tells every overlay, this one's
        // successors included, until the shutdown is over or visibly cancelled.
        if (wp && !(lp & ENDSESSION_LOGOFF)) {
            ALOG(L"shutdown: WM_ENDSESSION -- off the screen until Windows is back");
            g_overlay.endingSession = true;
            events::Signal(events::kGoingDown, true);
        }
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

}  // namespace overlay
