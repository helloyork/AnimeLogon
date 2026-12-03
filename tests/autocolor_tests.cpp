// The colours a theme's components start with, chosen from its wallpaper (render autocolor.h): what
// is measured under a panel, what is chosen for it, a new theme made from a wallpaper, and the values
// that follow when the wallpaper of a theme is changed (app/src/library.h SetWallpaper).
#include "check.h"

#include <windows.h>
#include <objbase.h>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "animelogon/autocolor.h"
#include "animelogon/text.h"

#include "format1_builtins.h"
#include "animelogon/components.h"
#include "animelogon/settings.h"
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/theme.h"

#include "library.h"

using namespace animelogon;

namespace {

Picture Solid(UINT w, UINT h, uint8_t r, uint8_t g, uint8_t b) {
    Picture p;
    p.width = w;
    p.height = h;
    p.bgra.resize((size_t)w * h * 4);
    for (size_t i = 0; i < p.bgra.size(); i += 4) p.bgra[i] = b, p.bgra[i + 1] = g, p.bgra[i + 2] = r, p.bgra[i + 3] = 255;
    return p;
}

// Squares of black and white `cell` pixels across: as busy as a picture gets.
Picture Checks(UINT w, UINT h, UINT cell) {
    Picture p = Solid(w, h, 0, 0, 0);
    for (UINT y = 0; y < h; ++y)
        for (UINT x = 0; x < w; ++x)
            if (((x / cell) + (y / cell)) % 2)
                for (int c = 0; c < 3; ++c) p.bgra[((size_t)y * w + x) * 4 + c] = 255;
    return p;
}

autocolor::Shape Display(int w, int h) {
    autocolor::Shape s;
    s.canvasW = w, s.canvasH = h;
    s.display = {0, 0, w, h};
    return s;
}

// A value of `values`, or nothing.
std::wstring Get(const skin::Values &values, const std::wstring &key) {
    const auto it = values.find(key);
    return it == values.end() ? L"" : it->second;
}

autocolor::Region Region(float level, float detail, float L = 80, float a = 10, float b = -20) {
    autocolor::Region r;
    r.level = level, r.detail = detail, r.L = L, r.a = a, r.b = b;
    r.measured = true;
    return r;
}

}  // namespace

// Light or dark, calm or busy, as measured under the panel; and where the picture lies, as the fit
// and focal point place it.
TEST(AutocolorMeasuresWhatLiesUnderAPanel) {
    const autocolor::Shape shape = Display(1920, 1080);
    const D2D1_RECT_F box = D2D1::RectF(800, 100, 1120, 260);
    const autocolor::Region white = autocolor::Measure({Solid(64, 36, 255, 255, 255)}, shape, Scaling::Fill, {}, box);
    CHECK(white.measured && white.level > 0.99f && white.detail < 0.01f && std::fabs(white.L - 100) < 0.5f);
    const autocolor::Region black = autocolor::Measure({Solid(64, 36, 0, 0, 0)}, shape, Scaling::Fill, {}, box);
    CHECK(black.measured && black.level < 0.01f && black.detail < 0.01f);
    // Squares about as large as the cells it measures by: very busy.
    const autocolor::Region busy = autocolor::Measure({Checks(1920, 1080, 40)}, shape, Scaling::Fill, {}, box);
    CHECK(busy.detail > 10.0f);
    // A colour comes through as its hue: red is a positive a*.
    const autocolor::Region red = autocolor::Measure({Solid(64, 36, 200, 30, 30)}, shape, Scaling::Fill, {}, box);
    CHECK(red.a > 40.0f && std::fabs(red.b) < red.a);
    // A wallpaper white on its left and black on its right, on a portrait display: what the panel
    // stands over follows the focal point.
    Picture halves = Solid(400, 100, 0, 0, 0);
    for (UINT y = 0; y < 100; ++y)
        for (UINT x = 0; x < 200; ++x)
            for (int c = 0; c < 3; ++c) halves.bgra[((size_t)y * 400 + x) * 4 + c] = 255;
    const autocolor::Shape portrait = Display(1080, 1920);
    const D2D1_RECT_F middle = D2D1::RectF(400, 200, 680, 400);
    CHECK(autocolor::Measure({halves}, portrait, Scaling::Fill, Focus{0.1f, 0.5f}, middle).level > 0.99f);
    CHECK(autocolor::Measure({halves}, portrait, Scaling::Fill, Focus{0.9f, 0.5f}, middle).level < 0.01f);
    // Several frames: their measures averaged.
    const autocolor::Region both = autocolor::Measure({Solid(64, 36, 255, 255, 255), Solid(64, 36, 0, 0, 0)}, shape, Scaling::Fill, {}, box);
    CHECK(std::fabs(both.level - 0.5f) < 0.01f);
    // Nothing to measure: nothing measured.
    CHECK(!autocolor::Measure({}, shape, Scaling::Fill, {}, box).measured);
}

// What is chosen for the clock: nothing over a dark, calm picture; over a light one its dark shade
// goes and a shadow in a deep shade of the picture's colour lifts the white words; over a light, busy
// one the shade stays; over a dark, busy one a tight dark shadow edges them.
TEST(AutocolorChoosesTheClocksLook) {
    const skin::Skin &clock = Format1Clock();
    CHECK(autocolor::Choose(clock, {}, {Region(0.05f, 1.0f)}).empty());
    const skin::Values light = autocolor::Choose(clock, {}, {Region(0.7f, 0.5f)});
    CHECK(light.count(L"shade") && light.at(L"shade") == L"off");
    CHECK(light.count(L"p1.s1.opacity") && light.count(L"p1.s1.color") && light.count(L"p1.s1.blur"));
    CHECK(!light.count(L"color"));  // the words stay white
    // A lavender picture's shadow is a deep violet, not black or grey.
    const std::wstring shade = light.at(L"p1.s1.color");
    const int r = std::stoi(shade.substr(1, 2), nullptr, 16), b = std::stoi(shade.substr(5, 2), nullptr, 16);
    CHECK(b > r && r + b < 250);
    // Everything chosen is something the clock takes, and only what changes it.
    for (const auto &[key, value] : light) CHECK(skin::Accepts(clock, key, value));
    CHECK(autocolor::Choose(clock, light, {Region(0.7f, 0.5f)}).size() <= 1);
    const skin::Values busy = autocolor::Choose(clock, {}, {Region(0.7f, 9.0f)});
    CHECK(!busy.count(L"shade") && busy.count(L"p1.s1.opacity"));
    CHECK(std::stof(busy.at(L"p1.s1.opacity")) > std::stof(light.at(L"p1.s1.opacity")));
    const skin::Values night = autocolor::Choose(clock, {}, {Region(0.05f, 9.0f, 10, 2, -10)});
    CHECK(!night.count(L"shade") && night.count(L"p1.s1.opacity") && night.count(L"p1.s1.color"));
    // Lighter pictures get stronger shadows, within bounds.
    const float faint = std::stof(autocolor::Choose(clock, {}, {Region(0.2f, 0.5f)}).at(L"p1.s1.opacity"));
    const float strong = std::stof(autocolor::Choose(clock, {}, {Region(0.95f, 0.5f)}).at(L"p1.s1.opacity"));
    CHECK(faint >= 0.35f && strong <= 0.55f && faint < strong);
    // A panel nothing was measured under is left alone.
    CHECK(autocolor::Choose(clock, {}, {autocolor::Region{}}).empty());
    // The others weighed: dark words, and neutral shadows.
    autocolor::Rules dark;
    dark.darkWords = true;
    const skin::Values words = autocolor::Choose(clock, {}, {Region(0.7f, 0.5f)}, dark);
    CHECK(words.count(L"color") && words.at(L"color") != L"#FFFFFF" && words.at(L"p1.s1.color") == L"#FFFFFF");
    autocolor::Rules neutral;
    neutral.tinted = false;
    CHECK(autocolor::Choose(clock, {}, {Region(0.7f, 0.5f)}, neutral).at(L"p1.s1.color") == L"#1A1A1A");
}

// A built-in component with dark shadows of its own: over a light picture they take the picture's
// shade rather than being made stronger, and its plate is left as it is.
// A format 1 component's shadows and backdrop by their keys: the battery as 1.0 had it.
TEST(AutocolorRecoloursTheShadowsAComponentHas) {
    skin::Skin battery;
    CHECK(skin::Parse(ToUtf8(kFormat1Battery), &battery, nullptr));
    const skin::Values light = autocolor::Choose(battery, {}, {Region(0.7f, 0.5f)});
    CHECK(light.count(L"p1.s1.color") && light.count(L"p1.s2.color") && !light.count(L"p1.s1.opacity") && !light.count(L"plate"));
    CHECK(autocolor::Choose(battery, {}, {Region(0.05f, 1.0f)}).empty());
    // What it may touch, and what it never does.
    CHECK(autocolor::Chooses(Format1Clock(), L"shade") && autocolor::Chooses(battery, L"plate"));
    CHECK(autocolor::Chooses(battery, L"p1.s2.color") && autocolor::Chooses(battery, L"p1.b.opacity"));
    CHECK(!autocolor::Chooses(battery, L"color") && !autocolor::Chooses(battery, L"position") && !autocolor::Chooses(battery, L"p1.size"));
    const skin::Values untouched = autocolor::Untouched(Format1Clock(), {{L"shade", L"off"}, {L"position", L"bottom-left"}});
    CHECK(untouched.size() == 1 && untouched.count(L"position"));
}

// A format 2 component's ready-made shadows and backdrop, by the groups its panel extends: the built-in
// spectrum's shadow takes the picture's shade over a light wallpaper, and is turned on over a dark,
// busy one; nothing else of it is touched.
TEST(AutocolorRecoloursAFormat2ComponentsReadyMadeShadow) {
    skin::Skin spectrum;
    CHECK(BuiltInComponent(L"spectrum", &spectrum) && spectrum.format2);
    const skin::Values light = autocolor::Choose(spectrum, {}, {Region(0.7f, 0.5f)});
    CHECK(light.size() == 1 && light.count(L"shadow.color"));
    // Its own blur and offset are already what a dark, busy picture asks for.
    const skin::Values off = autocolor::Choose(spectrum, {{L"shadow.opacity", L"0"}}, {Region(0.05f, 5.0f)});
    CHECK(off.size() == 2 && off.count(L"shadow.opacity") && off.count(L"shadow.color"));
    CHECK(autocolor::Chooses(spectrum, L"shadow.color") && autocolor::Chooses(spectrum, L"shadow.y"));
    CHECK(!autocolor::Chooses(spectrum, L"shadow.x") && !autocolor::Chooses(spectrum, L"colors") && !autocolor::Chooses(spectrum, L"spectrum.gap"));
    CHECK(!autocolor::Chooses(spectrum, L"p1.s1.color") && !autocolor::Chooses(spectrum, L"animation.effect"));
}

// The whole of it for a new theme: the clock placed on the display, measured where it lands, and the
// values written into the theme as its own, keeping any it had.
TEST(AutocolorGivesANewThemesClockItsLook) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SkinPreview preview;
    auto load = [](const std::wstring &id, skin::Skin *s) { return BuiltInComponent(id, s); };
    theme::Theme light;
    light.components.push_back({kClockComponent, kClockComponent, true, {{L"shadow.blur", L"0.2"}}});
    autocolor::ForTheme(preview, &light, {Solid(160, 90, 230, 220, 245)}, Display(1920, 1080), load);
    const skin::Values &sets = light.components[0].sets;
    // It comes without its shade (1.1), so only its shadow takes the picture's colour.
    CHECK(!sets.count(L"shade") && sets.count(L"shadow.color"));
    CHECK(sets.at(L"shadow.blur") == L"0.2");  // its own value stays
    // The result is a theme the format takes.
    light.name = L"L";
    theme::Theme parsed;
    CHECK(theme::Parse(theme::Normalize(light), theme::Form::Installed, &parsed, nullptr));
    theme::Theme dark;
    dark.components.push_back({kClockComponent, kClockComponent, true, {}});
    autocolor::ForTheme(preview, &dark, {Solid(160, 90, 10, 12, 20)}, Display(1920, 1080), load);
    CHECK(dark.components[0].sets.empty());
    // The clock's own place decides what it is measured over: white at the top, black below.
    Picture split = Solid(160, 90, 0, 0, 0);
    for (size_t i = 0; i < (size_t)160 * 30 * 4; ++i) split.bgra[i] = 255;
    theme::Theme top, bottom;
    top.components.push_back({kClockComponent, kClockComponent, true, {{L"p1.anchor", L"top"}}});
    bottom.components.push_back({kClockComponent, kClockComponent, true, {{L"p1.anchor", L"bottom"}}});
    autocolor::ForTheme(preview, &top, {split}, Display(1920, 1080), load);
    autocolor::ForTheme(preview, &bottom, {split}, Display(1920, 1080), load);
    CHECK(top.components[0].sets.count(L"shadow.color") && !bottom.components[0].sets.count(L"shadow.color"));
    // What it may touch of the clock: the switch of its shade and its shadow; not its other switches.
    skin::Skin clock;
    CHECK(BuiltInComponent(kClockComponent, &clock));
    CHECK(autocolor::Chooses(clock, L"shade") && autocolor::Chooses(clock, L"shadow.color"));
    CHECK(!autocolor::Chooses(clock, L"date.show") && !autocolor::Chooses(clock, L"shade_strength") && !autocolor::Chooses(clock, L"color"));
    if (SUCCEEDED(co)) CoUninitialize();
}

// A built-in component's card -- a plate that blurs what is under it -- is part of its look: over a
// light, calm picture it stays on (D242). Without its blur the plate is a shade under the words and is
// taken away there, as is the same component's when it is not built in.
TEST(AutocolorLeavesABuiltInComponentsCard) {
    skin::Skin battery;
    CHECK(BuiltInComponent(L"battery", &battery) && battery.format2 && battery.builtIn);
    const skin::Values light = autocolor::Choose(battery, {}, {Region(0.7f, 0.5f)});
    CHECK(!light.count(L"plate"));
    CHECK(autocolor::Choose(battery, {{L"backdrop.blur", L"0"}}, {Region(0.7f, 0.5f)}).count(L"plate"));
    skin::Skin copy = battery;
    copy.builtIn = false;
    const skin::Values theirs = autocolor::Choose(copy, {}, {Region(0.7f, 0.5f)});
    CHECK(theirs.count(L"plate") && theirs.at(L"plate") == L"off");
    // The switch is still one it may set, for the plate without a blur.
    CHECK(autocolor::Chooses(battery, L"plate"));
}

namespace {

const std::wstring kPicked = L"abababababababab";

// A theme whose clock has a value its author gave a shadow, and one chosen for its wallpaper, under the
// keys 1.0 kept them under.
class PickedStore : public ThemeStore {
public:
    bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *why) const override {
        if (id == kDefaultTheme) return *t = theme::Default(), true;
        if (id != kPicked) return false;
        return theme::Parse("<theme format=\"1\" name=\"P\"><wallpaper ref=\"default\" fit=\"fill\"/>"
                            "<component id=\"clock\" ref=\"clock\"><set key=\"shade\" value=\"on\"/>"
                            "<set key=\"p1.s1.color\" value=\"#112233\"/><set key=\"p1.s1.y\" value=\"0.05\"/></component></theme>",
                            theme::Form::Installed, t, why);
    }
    bool LoadWallpaper(const std::wstring &, WallpaperInfo *, std::wstring *) const override { return false; }
    bool LoadComponent(const std::wstring &id, skin::Skin *s, std::wstring *) const override {
        return id == kClockComponent && BuiltInComponent(id, s);
    }
};

class PickedStores : public app::Stores {
public:
    PickedStore store;
    const ThemeStore &Store() const override { return store; }
    std::vector<ThemeEntry> Themes() const override { return {{kDefaultTheme, L"默认", L"AnimeLogon", true}, {kPicked, L"P", L"", false}}; }
    std::vector<WallpaperInfo> Wallpapers() const override { return {}; }
    std::vector<ComponentEntry> Components() const override { return {{kClockComponent, L"时钟", L"AnimeLogon", true}}; }
    Settings ReadSettings() const override { return ParseSettings(L"theme = " + kPicked + L"\r\n"); }
    bool WriteSettings(const std::wstring &) const override { return true; }
};

}  // namespace

// Another wallpaper: the values chosen for the old one that the person has not changed follow the
// new one; the person's own stay; one the new wallpaper wants nothing for goes back to the
// component's own look; a value the theme's author gave stays whatever is chosen.
TEST(AppLibraryLetsChosenColoursFollowANewWallpaper) {
    PickedStores stores;
    app::Library library(stores);
    CHECK(library.Open(kPicked));
    // The person set the shadow's blur; nobody touched its colour or opacity.
    CHECK(library.SetValue(L"clock", L"shadow.blur", L"0.3"));
    // The theme's shade and shadow colour are what is chosen for its own wallpaper; its shadow's
    // offset is its author's.
    const skin::Values light = {{L"shade", L"on"}, {L"shadow.color", L"#112233"}, {L"shadow.blur", L"0.09"}, {L"shadow.y", L"0.02"}};
    const skin::Values other = {{L"shadow.color", L"#445566"}, {L"shadow.blur", L"0.09"}, {L"shadow.opacity", L"0.5"}, {L"shadow.y", L"0.03"}};
    app::Rechosen r;
    r.instances[L"clock"] = {light, light, other};
    CHECK(library.SetWallpaper(L"none", &r));
    const auto overrides = [&] {
        const auto &instances = library.settings().OverridesFor(kPicked).instances;
        return instances.count(L"clock") ? instances.at(L"clock").values : skin::Values{};
    };
    skin::Values shown = library.Edited(kPicked).Find(L"clock")->sets;
    CHECK(Get(shown, L"shadow.color") == L"#445566" && Get(shown, L"shadow.opacity") == L"0.5");
    CHECK(Get(shown, L"shadow.blur") == L"0.3");
    // Wanted for nothing: the shade back as the clock has it (off), the author's offset as it was.
    CHECK(Get(shown, L"shade") == L"off" && Get(shown, L"shadow.y") == L"0.05" && !overrides().count(L"shadow.y"));
    // Back again: what was chosen for the second wallpaper, which nobody changed, follows back, and
    // the theme shows what it gives with no overrides but the person's.
    app::Rechosen back;
    back.instances[L"clock"] = {light, other, light};
    CHECK(library.SetWallpaper(L"default", &back));
    const skin::Values mine = overrides();
    CHECK(mine.size() == 1 && Get(mine, L"shadow.blur") == L"0.3");
    // One step each to undo.
    CHECK(library.Undo() && Get(library.Edited(kPicked).Find(L"clock")->sets, L"shadow.color") == L"#445566");
    CHECK(library.Undo() && Get(library.Edited(kPicked).Find(L"clock")->sets, L"shadow.color") == L"#112233");
    // A value the person set since stays when the wallpaper changes again.
    CHECK(library.SetWallpaper(L"none", &r) && library.SetValue(L"clock", L"shadow.color", L"#ABCDEF"));
    CHECK(library.SetWallpaper(L"default", &back) && Get(overrides(), L"shadow.color") == L"#ABCDEF");
}
