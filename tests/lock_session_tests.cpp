// The lock-screen preview's components that take input (app/src/locksession.h): what takes input,
// where a press lands and what it comes to, keys, and what the components ask of the machine shown
// rather than done.
#include <windows.h>

#include <memory>
#include <string>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/text.h"
#include "check.h"
#include "locksession.h"

using namespace animelogon;

namespace {

const RegionalFormat kUs{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
constexpr UINT kWidth = 640, kHeight = 360;

std::shared_ptr<const alc::Component> Compile(const std::wstring &text) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(text), c.get(), &why)) {
        std::printf("  %ls\n", why.c_str());
        return nullptr;
    }
    return c;
}

// A red square of a button at the top left, a fifth of the display's height, doing `does`.
std::wstring Square(const std::wstring &does, const std::wstring &extra = L"") {
    return L"<meta format=\"2\" name=\"T\" pages=\"3\"/>" + extra +
           L"<div anchor=\"top-left\" margin=\"0\" size=\"20\"><p><button " + does +
           L" style=\"display: inline-block; width: 2em; height: 1em; background: #FF0000\">{Component.page}</button></p></div>";
}

// A session with the one component placed once on a display of kWidth x kHeight.
std::unique_ptr<app::LockSession> Open(const std::shared_ptr<const alc::Component> &c) {
    if (!c) return nullptr;
    app::LivePlacement p;
    p.instance = L"a";
    p.component = L"0000000000000abc";
    p.drawing = std::make_shared<const alc::Instance>(c, std::map<std::wstring, std::wstring>{});
    std::vector<app::LivePlacement> placements;
    placements.push_back(std::move(p));
    auto session = std::make_unique<app::LockSession>();
    if (!session->Open(std::move(placements), kWidth, kHeight, {}, ClockStyle{}, kUs, L"Someone")) return nullptr;
    return session;
}

// The middle of what the placement draws.
bool Middle(app::LockSession &s, float *x, float *y) {
    Picture p;
    RECT where{};
    bool same = false, moving = false;
    if (!s.Frame(L"a", &p, &where, &same, &moving) || IsRectEmpty(&where)) return false;
    *x = (where.left + where.right) / 2.0f;
    *y = (where.top + where.bottom) / 2.0f;
    return true;
}

// Whether the placement now looks other than it did when last drawn.
bool Changed(app::LockSession &s) {
    Picture p;
    RECT where{};
    bool same = false, moving = false;
    return s.Frame(L"a", &p, &where, &same, &moving) && !same;
}

using Input = app::LockSession::Input;
using Device = app::LockSession::Device;

}  // namespace

TEST(LockPreviewKnowsWhichComponentsTakeInput) {
    const auto plain = Compile(L"<meta format=\"2\" name=\"T\"/><div><p>Hello</p></div>");
    const auto button = Compile(Square(L"on:click={Component.nextPage()}"));
    const auto hovered = Compile(L"<meta format=\"2\" name=\"T\"/><div><p><span on:pointerenter={Theme.next()}>a</span></p></div>");
    const auto keys = Compile(L"<meta format=\"2\" name=\"T\" pages=\"2\"/><permissions><keys key=\"space\" action={Component.nextPage()}"
                              L" description=\"Turns the page\"/></permissions><div><p>a</p></div>");
    CHECK(plain && !app::TakesInput(*plain));
    CHECK(button && app::TakesInput(*button));
    CHECK(hovered && app::TakesInput(*hovered));
    CHECK(keys && app::TakesInput(*keys));
}

TEST(LockPreviewPressesAButtonAndWakesElsewhere) {
    auto s = Open(Compile(Square(L"on:click={Component.nextPage()}")));
    CHECK(s != nullptr);
    if (!s) return;
    float x = 0, y = 0;
    CHECK(Middle(*s, &x, &y));
    // Pressed and let go on it: the component took it, and its page turned.
    app::LockSession::Answer a = s->Pointer(Input::Move, Device::Mouse, x, y, 0);
    CHECK(!a.wake);
    a = s->Pointer(Input::Down, Device::Mouse, x, y, 0);
    CHECK(a.took && !a.wake);
    a = s->Pointer(Input::Up, Device::Mouse, x, y, 0);
    CHECK(!a.wake);
    s->Tick();
    CHECK(Changed(*s));
    // Pressed where nothing takes it: the screen wakes.
    a = s->Pointer(Input::Down, Device::Mouse, kWidth - 10.0f, kHeight - 10.0f, 0);
    CHECK(a.wake && !a.took);
    // Off the picture altogether, the same.
    a = s->Pointer(Input::Down, Device::Mouse, -5.0f, -5.0f, 0);
    CHECK(a.wake);
}

TEST(LockPreviewShowsWhatIsAskedOfTheMachine) {
    // The display turning off is only said; so is another theme.
    auto off = Open(Compile(Square(L"on:click={Screen.displayOff()}")));
    float x = 0, y = 0;
    CHECK(off && Middle(*off, &x, &y));
    if (off) {
        off->Pointer(Input::Down, Device::Mouse, x, y, 0);
        const app::LockSession::Answer a = off->Pointer(Input::Up, Device::Mouse, x, y, 0);
        CHECK(a.dark && !a.wake);
    }
    auto next = Open(Compile(Square(L"on:click={Theme.next()}")));
    CHECK(next && Middle(*next, &x, &y));
    if (next) {
        next->Pointer(Input::Down, Device::Mouse, x, y, 0);
        const app::LockSession::Answer a = next->Pointer(Input::Up, Device::Mouse, x, y, 0);
        CHECK(a.themeStep == 1 && !a.wake);
    }
    // A slider on the volume moves in what the component is shown, with no machine to set.
    auto volume = Open(Compile(L"<meta format=\"2\" name=\"T\"/><permissions><system allow=\"volume\" description=\"v\"/></permissions>"
                               L"<div anchor=\"top-left\" margin=\"0\" size=\"20\"><p><input type=\"range\" bind:value={System.volume}"
                               L" style=\"width: 4em\"></p><p>{System.volume}</p></div>"));
    CHECK(volume != nullptr);
    if (volume) {
        data::Snapshot now;
        now.system.volume = 0.5f;
        volume->SetData(now);
        volume->Tick();
        Changed(*volume);
        Picture p;
        RECT where{};
        bool same = false, moving = false;
        CHECK(volume->Frame(L"a", &p, &where, &same, &moving));
        // The track is the top line; pressed near its left end, the level drops and what shows changes.
        const float y0 = where.top + (where.bottom - where.top) * 0.2f;
        const app::LockSession::Answer a = volume->Pointer(Input::Down, Device::Mouse, where.left + 4.0f, y0, 0);
        CHECK(a.took && !a.wake);
        volume->Pointer(Input::Up, Device::Mouse, where.left + 4.0f, y0, 0);
        volume->Tick();
        CHECK(Changed(*volume));
    }
}

TEST(LockPreviewGivesAComponentOneKey) {
    auto s = Open(Compile(L"<meta format=\"2\" name=\"T\" pages=\"2\"/><permissions><keys key=\"space\" action={Component.nextPage()}"
                          L" description=\"Turns the page\"/></permissions><div anchor=\"top-left\" margin=\"0\" size=\"20\"><p>{Component.page}</p></div>"));
    CHECK(s != nullptr);
    if (!s) return;
    CHECK(s->Keys().size() == 1 && s->Keys()[0] == VK_SPACE);
    // Another key wakes the screen; the one it takes goes to it once, then wakes it too.
    CHECK(s->Key('A').wake);
    const app::LockSession::Answer first = s->Key(VK_SPACE);
    CHECK(first.took && !first.wake);
    CHECK(s->Key(VK_SPACE).wake);
}

TEST(LockPreviewLongPressDoesItsAction) {
    auto s = Open(Compile(Square(L"on:click={Component.nextPage()} on:longpress={Screen.wake()}")));
    float x = 0, y = 0;
    CHECK(s && Middle(*s, &x, &y));
    if (!s) return;
    CHECK(s->Pointer(Input::Down, Device::Mouse, x, y, 0).took);
    CHECK(!s->Tick().wake);
    Sleep(700);
    CHECK(s->Tick().wake);
}

TEST(LockPreviewStepsThroughThemesAsTheLogonScreen) {
    const std::vector<std::wstring> library{L"a", L"b", L"c"};
    CHECK(app::StepTheme({}, library, L"a", true) == L"b");
    CHECK(app::StepTheme({}, library, L"a", false) == L"c");
    // The favourites first.
    CHECK(app::StepTheme({L"c"}, library, L"c", true) == L"a");
    CHECK(app::StepTheme({}, {L"a"}, L"a", true).empty());
}
