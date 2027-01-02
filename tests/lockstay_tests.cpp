// keep_display_on and password_return: the settings keys, and the overlay's decisions on them
// (overlay/src/displayhold.h, overlay/src/passwordreturn.h). And when a lock screen that is up may show
// the theme of another time period (overlay/src/lockedturn.h).
#include "check.h"

#include "animelogon/settings.h"
#include "displayhold.h"
#include "lockedturn.h"
#include "passwordreturn.h"
#include "wayout.h"

using animelogon::KeepDisplayOn;
using animelogon::ParseSettings;
using animelogon::SerializeSettings;
using animelogon::Settings;

TEST(KeepDisplayOnAndPasswordReturnRoundTrip) {
    Settings s;
    s.keepDisplayOn = KeepDisplayOn::PluggedIn;
    s.passwordReturn = 30;
    std::vector<std::wstring> problems;
    const Settings t = ParseSettings(SerializeSettings(s), &problems);
    CHECK(problems.empty());
    CHECK(t.keepDisplayOn == KeepDisplayOn::PluggedIn && t.passwordReturn == 30);
    // Off and never unless settings.ini says otherwise: an upgraded machine behaves as before.
    CHECK(Settings{}.keepDisplayOn == KeepDisplayOn::Off && Settings{}.passwordReturn == 0);
    const Settings u = ParseSettings(L"", &problems);
    CHECK(u.keepDisplayOn == KeepDisplayOn::Off && u.passwordReturn == 0);
}

TEST(KeepDisplayOnAndPasswordReturnRejectWhatTheyDoNotKnow) {
    // One line read on its own: whether its value was taken, and what the setting is after it.
    int bad = 0;
    auto read = [&](const wchar_t *line) {
        std::vector<std::wstring> problems;
        const Settings s = ParseSettings(std::wstring(L"theme = default\r\n") + line + L"\r\n", &problems);
        bad += (int)problems.size();
        return s;
    };
    CHECK(read(L"keep_display_on = Always").keepDisplayOn == KeepDisplayOn::Always);
    CHECK(read(L"keep_display_on = plugged_in").keepDisplayOn == KeepDisplayOn::PluggedIn);
    CHECK(read(L"password_return = 0").passwordReturn == 0);
    CHECK(read(L"password_return = 5").passwordReturn == 5);
    CHECK(read(L"password_return = 3600").passwordReturn == 3600);
    CHECK(bad == 0);
    CHECK(read(L"keep_display_on = on").keepDisplayOn == KeepDisplayOn::Off);
    // Too short to type a password in, too long to mean anything, or not a number: the default stays.
    CHECK(read(L"password_return = 4").passwordReturn == 0);
    CHECK(read(L"password_return = 3601").passwordReturn == 0);
    CHECK(read(L"password_return = -30").passwordReturn == 0);
    CHECK(read(L"password_return = soon").passwordReturn == 0);
    CHECK(bad == 5);
}

TEST(PasswordReturnKeyIsOffUnlessSet) {
    using animelogon::PasswordReturnKey;
    std::vector<std::wstring> problems;
    CHECK(Settings{}.passwordReturnKey == PasswordReturnKey::None);
    CHECK(ParseSettings(L"theme = default\r\n", &problems).passwordReturnKey == PasswordReturnKey::None);
    Settings s;
    s.passwordReturnKey = PasswordReturnKey::Esc;
    CHECK(ParseSettings(SerializeSettings(s), &problems).passwordReturnKey == PasswordReturnKey::Esc);
    CHECK(ParseSettings(L"theme = default\r\npassword_return_key = Esc\r\n", &problems).passwordReturnKey == PasswordReturnKey::Esc);
    CHECK(problems.empty());
    CHECK(ParseSettings(L"theme = default\r\npassword_return_key = a\r\n", &problems).passwordReturnKey == PasswordReturnKey::None);
    CHECK(problems.size() == 1);
}

TEST(PasswordReturnKeyIsHeldOnlyOnThePasswordScreen) {
    using passwordreturn::HoldKey;
    CHECK(HoldKey(true, true, false, false, false, false));
    CHECK(!HoldKey(false, true, false, false, false, false));  // not set
    CHECK(!HoldKey(true, false, false, false, false, false));  // the lock screen is up
    CHECK(!HoldKey(true, true, true, false, true, false));     // signed in: it goes back to Windows
    CHECK(!HoldKey(true, true, false, true, true, false));     // Windows is shutting down
    CHECK(!HoldKey(true, true, false, false, false, true));    // the press that woke the screen, still down
    CHECK(HoldKey(true, true, false, false, true, true));      // the press it is held for
}

TEST(ScreenComesBackAsItWentBackwards) {
    using animelogon::WakeStyle;
    for (const WakeStyle style : {WakeStyle::Fade, WakeStyle::Zoom, WakeStyle::Slide, WakeStyle::Cut}) {
        const wayout::Look whole = wayout::At(style, 0.0f);
        CHECK(whole.opacity == 1.0f && whole.scale == 1.0f && whole.rise == 0.0f);
        const wayout::Look away = wayout::At(style, 1.0f);
        CHECK(away.opacity == 0.0f || away.rise == -1.0f);
    }
    CHECK(wayout::At(WakeStyle::Zoom, 0.5f).scale > 1.0f);
    CHECK(wayout::At(WakeStyle::Slide, 0.5f).opacity == 1.0f);
    CHECK(wayout::Returning(0.0, 0.5f) == 1.0f);
    CHECK(wayout::Returning(0.25, 0.5f) == 0.5f);
    CHECK(wayout::Returning(0.6, 0.5f) == 0.0f);
    CHECK(wayout::Returning(0.0, 0.0f) == 0.0f);
}

TEST(DisplayIsHeldOnlyWhileCoveredAndAsTheModeSays) {
    using displayhold::Wanted;
    CHECK(!Wanted(KeepDisplayOn::Off, false, true));
    CHECK(Wanted(KeepDisplayOn::Always, false, true));
    CHECK(Wanted(KeepDisplayOn::Always, true, true));
    CHECK(Wanted(KeepDisplayOn::PluggedIn, false, true));
    CHECK(!Wanted(KeepDisplayOn::PluggedIn, true, true));
    // Woken, or the panel already dark: never held, whatever the mode.
    CHECK(!Wanted(KeepDisplayOn::Always, false, false));
    CHECK(!Wanted(KeepDisplayOn::PluggedIn, false, false));
}

TEST(DisplayRequestIsTakenAndLetGo) {
    // A real request, held by this test process for a moment: Windows grants it to any process.
    displayhold::Request r;
    CHECK(!r.Holding());
    CHECK(r.Hold(true) && r.Holding());
    CHECK(r.Hold(true) && r.Holding());  // again: nothing changes
    CHECK(r.Hold(false) && !r.Holding());
    CHECK(r.Hold(false) && !r.Holding());
    CHECK(!r.Refused());
}

TEST(PasswordScreenIsCoveredAgainOnlyAfterAWakeLeftAlone) {
    using passwordreturn::Due;
    passwordreturn::Input in;
    in.seconds = 30;
    in.woke = true;
    in.idleMs = 30000;
    CHECK(Due(in));
    in.idleMs = 29999;
    CHECK(!Due(in));  // somebody touched something less than 30 s ago
    in.idleMs = 120000;
    in.seconds = 0;
    CHECK(!Due(in));  // never
    in.seconds = 30;
    in.woke = false;
    CHECK(!Due(in));  // started dismissed: after an abnormal end, or in a session "Switch user" opened
    in.woke = true;
    in.used = true;
    CHECK(!Due(in));  // signed in
    in.used = false;
    in.pluginHasScreen = true;
    CHECK(!Due(in));  // a plugin's engine has the password screen and decides for itself
}

TEST(LockedScreenTurnsToAnotherPeriodsThemeOnlyInNobodysWay) {
    using lockedturn::May;
    lockedturn::Input quiet;
    quiet.locked = true;
    quiet.idleMs = lockedturn::kQuietMs;
    quiet.upMs = lockedturn::kQuietMs;
    CHECK(May(quiet));

    lockedturn::Input in = quiet;
    in.locked = false;
    CHECK(!May(in));  // nobody is signed in: the picture behind the password box could not follow
    in = quiet;
    in.woke = true;
    CHECK(!May(in));
    in = quiet;
    in.busy = true;
    CHECK(!May(in));
    in = quiet;
    in.idleMs = lockedturn::kQuietMs - 1;
    CHECK(!May(in));  // somebody is at it
    in.lit = false;
    CHECK(May(in));  // in the dark nobody is: that input was what came before
    in.holding = true;
    CHECK(!May(in));
    in = quiet;
    in.upMs = lockedturn::kQuietMs - 1;
    CHECK(!May(in));  // it has only just come up
    in.lit = false;
    CHECK(May(in));
    in = quiet;
    in.holding = true;
    CHECK(!May(in));  // a slider held still
    in = quiet;
    in.waiting = true;
    CHECK(!May(in));

    // What somebody did on a component with a script is left alone for an hour, on a dark display too.
    in = quiet;
    in.touchedMs = 0;
    CHECK(!May(in));
    in.touchedMs = lockedturn::kTouchedMs - 1;
    CHECK(!May(in));
    in.lit = false;
    CHECK(!May(in));
    in.touchedMs = lockedturn::kTouchedMs;
    CHECK(May(in));
}
