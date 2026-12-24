// The new settings app's library (app/src/library.h) and its messages (json.h), against stores
// in memory.
#include "check.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>

#include "animelogon/alc.h"
#include "animelogon/components.h"
#include "animelogon/i18n.h"
#include "animelogon/material.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/previewdevice.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/theme.h"
#include "animelogon/wallhealth.h"
#include "animelogon/wallpaper.h"
#include "animelogon/text.h"

#include "answering.h"
#include "feedcards.h"
#include "format1_builtins.h"
#include "importable.h"
#include "json.h"
#include "library.h"
#include "livepanels.h"
#include "pictures.h"
#include "lockcontest.h"
#include "parts.h"
#include "restarts.h"
#include "staging.h"
#include "traymenu.h"

using namespace animelogon;

namespace {

const std::wstring kThemeT = L"aaaaaaaaaaaaaaaa";
const std::wstring kThemeU = L"bbbbbbbbbbbbbbbb";
const std::wstring kWallpaperX = L"1111111111111111";
const std::wstring kWallpaperY = L"2222222222222222";
const std::wstring kBattery = L"0a7b0a7b0a7b0a7b";
// The clock as 1.0 had it, in format 1: the component of most of these tests, as installed.
const std::wstring kClock1 = L"c1c1c1c1c1c1c1c1";

class FakeStore : public ThemeStore {
public:
    std::map<std::wstring, std::string> themes;
    std::map<std::wstring, std::string> components;
    std::map<std::wstring, WallpaperInfo> wallpapers;

    bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *why) const override {
        if (id == kDefaultTheme) return *t = theme::Default(), true;
        const auto it = themes.find(id);
        if (it == themes.end()) return false;
        return theme::Parse(it->second, theme::Form::Installed, t, why);
    }
    bool LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *) const override {
        const auto it = wallpapers.find(id);
        if (it == wallpapers.end()) return false;
        *info = it->second;
        return true;
    }
    bool LoadComponent(const std::wstring &id, skin::Skin *s, std::wstring *why) const override {
        if (IsBuiltInComponent(id)) return BuiltInComponent(id, s);
        const auto it = components.find(id);
        if (it == components.end()) return false;
        // A format 2 component's component.alc, or a format 1 component's XML.
        if (it->second.rfind("<meta", 0) == 0) {
            auto c = std::make_shared<alc::Component>();
            std::wstring error;
            if (!alc::Parse(it->second, c.get(), why ? why : &error)) return false;
            *s = skin::FromFormat2(std::move(c), L"");
            return true;
        }
        return skin::Parse(it->second, s, why);
    }
};

class FakeStores : public app::Stores {
public:
    FakeStore store;
    std::wstring settings = L"theme = " + kThemeT + L"\r\n";
    mutable std::wstring written;
    mutable int writes = 0;
    rotation::State rotationState;
    std::map<std::wstring, files::File> files;  // the library's sound files
    std::map<std::wstring, files::File> fonts;  // the library's font files, looked up by id only
    std::map<std::wstring, plugin::Run> runs;   // how each plugin's program last ended (plugin-runs.ini)
    std::map<std::wstring, files::File> media;  // the library's pictures and videos

    std::map<std::wstring, plugin::Run> PluginRuns() const override { return runs; }
    std::map<std::wstring, wallhealth::Entry> health;  // scene-health.ini
    std::map<std::wstring, wallhealth::Entry> WallpaperHealth() const override { return health; }

    bool LoadFile(const std::wstring &id, files::File *out) const override {
        const auto it = files.find(id);
        if (it == files.end()) return false;
        *out = it->second;
        return true;
    }
    bool LoadFont(const std::wstring &id, files::File *out) const override {
        const auto it = fonts.find(id);
        if (it == fonts.end()) return false;
        *out = it->second;
        return true;
    }
    bool LoadMedia(const std::wstring &id, files::File *out) const override {
        const auto it = media.find(id);
        if (it == media.end()) return false;
        *out = it->second;
        return true;
    }

    const ThemeStore &Store() const override { return store; }
    rotation::State ReadRotation() const override { return rotationState; }
    std::vector<ThemeEntry> Themes() const override {
        std::vector<ThemeEntry> list{{kDefaultTheme, L"默认", L"AnimeLogon", true}};
        for (const auto &[id, text] : store.themes) {
            theme::Theme t;
            if (theme::Parse(text, theme::Form::Installed, &t, nullptr)) list.push_back({id, t.name, t.author, false});
        }
        return list;
    }
    std::vector<WallpaperInfo> Wallpapers() const override {
        std::vector<WallpaperInfo> list;
        for (const auto &[id, w] : store.wallpapers) list.push_back(w);
        return list;
    }
    std::vector<ComponentEntry> Components() const override {
        std::vector<ComponentEntry> list{{kClockComponent, L"时钟", L"AnimeLogon", true}};
        for (const auto &[id, text] : store.components)
            if (id != kClock1) list.push_back({id, L"Battery", L"", false});
        return list;
    }
    Settings ReadSettings() const override { return ParseSettings(settings); }
    bool WriteSettings(const std::wstring &text) const override {
        written = text;
        ++writes;
        ++stamp;
        return true;
    }
    // settings.ini there but not read (too large, held by another program): the defaults stand in.
    bool unreadable = false;
    bool TryReadSettings(Settings *out, std::wstring *why) const override {
        if (unreadable && why) *why = L"settings.ini could not be read";
        *out = unreadable ? Settings{} : ReadSettings();
        return !unreadable;
    }
    // Moves on with each writing, this library's or another's (a test changing `settings`).
    mutable uint64_t stamp = 1;
    uint64_t SettingsStamp() const override { return stamp; }
};

WallpaperInfo Image(const std::wstring &id) {
    WallpaperInfo w;
    w.id = id;
    w.kind = WallpaperKind::Image;
    w.width = 3840;
    w.height = 2160;
    return w;
}

// Theme T: wallpaper X, 1.0's clock at the bottom left. Theme U: wallpaper Y, 1.0's clock as it comes.
FakeStores Stores() {
    FakeStores s;
    s.store.wallpapers[kWallpaperX] = Image(kWallpaperX);
    s.store.wallpapers[kWallpaperY] = Image(kWallpaperY);
    s.store.themes[kThemeT] = "<theme format=\"1\" name=\"T\"><wallpaper ref=\"1111111111111111\" fit=\"fill\"/>"
                              "<component id=\"clock\" ref=\"c1c1c1c1c1c1c1c1\"><set key=\"p1.anchor\" value=\"bottom-left\"/>"
                              "</component></theme>";
    s.store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                              "<component id=\"clock\" ref=\"c1c1c1c1c1c1c1c1\"/></theme>";
    s.store.components[kClock1] = ToUtf8(kFormat1Clock);
    s.store.components[kBattery] =
        "<component format=\"1\" name=\"Battery\"><settings><color id=\"accent\" label=\"A\" default=\"#FFFFFF\"/>"
        "</settings><panel anchor=\"top-right\" size=\"4\"><line><text value=\"{time}\" color=\"$accent\"/></line>"
        "</panel></component>";
    return s;
}

const skin::Values &Own(const app::Library &l, const std::wstring &theme, const std::wstring &instance) {
    static const skin::Values none;
    const ThemeOverrides &o = l.settings().OverridesFor(theme);
    const auto it = o.instances.find(instance);
    return it == o.instances.end() ? none : it->second.values;
}

// One value settings.ini holds for an instance, or empty when it holds none.
std::wstring Set(const app::Library &l, const std::wstring &theme, const std::wstring &instance, const std::wstring &key) {
    const skin::Values &values = Own(l, theme, instance);
    const auto it = values.find(key);
    return it == values.end() ? L"" : it->second;
}

// Whether this thread's previews draw on WARP, or on the Basic Render Driver a computer without a
// graphics card is given, rather than on a card.
bool PreviewsDrawOnTheProcessor() {
    const std::shared_ptr<PreviewDevice> shared = SharedPreviewDevice();
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter1;
    DXGI_ADAPTER_DESC1 d{};
    return shared && SUCCEEDED(shared->device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&adapter1)) &&
           SUCCEEDED(adapter1->GetDesc1(&d)) && ((d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || (d.VendorId == 0x1414 && d.DeviceId == 0x8c));
}

}  // namespace

// The Component data page has a card for each component of the library's themes that declares <feed>,
// a built-in one as an imported one, a hidden placement's too; then the other components with data
// that declare it, by name.
TEST(AppDataPageHasBuiltInComponentsCards) {
    const std::wstring id = L"testcards";
    CHECK(AddBuiltInForTests(id, "<meta format=\"2\" name=\"Cards\" category=\"tasks\"/>\n"
                                 "<feed><list id=\"tasks\" label=\"Tasks\"><text id=\"title\" label=\"Task\"/></list></feed>\n"
                                 "<div><p><span>{#each Feed.tasks as t}{t.title}{/each}</span></p></div>\n"));
    struct Gone {
        std::wstring id;
        ~Gone() { RemoveBuiltInForTests(id); }
    } gone{id};
    auto stores = Stores();
    const std::wstring other = L"0d0d0d0d0d0d0d0d", plain = L"0e0e0e0e0e0e0e0e";
    stores.store.components[other] = "<meta format=\"2\" name=\"Another\"/>\n<feed><text id=\"x\" label=\"X\"/></feed>\n"
                                     "<div><p><span>{Feed.x}</span></p></div>\n";
    stores.store.components[plain] = "<meta format=\"2\" name=\"Plain\"/>\n<div><p><span>x</span></p></div>\n";
    stores.store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                                   "<component id=\"clock\" ref=\"clock\"/><component id=\"notes\" ref=\"testcards\" visible=\"false\"/>"
                                   "</theme>";
    app::Library library(stores);
    const app::feedcards::Cards shown = app::feedcards::Of(library, {plain, other, id, L"clock"});
    CHECK(shown.cards.size() == 2 && shown.cards[0].component == id && shown.cards[1].component == other);
    CHECK(shown.held.size() == 1 && shown.held[0].first == kThemeU && shown.held[0].second == std::vector<std::wstring>{id});
}

// While the page may move things, the panels of the open theme that hold a spectrum are left out of
// its pictures (fully transparent, still in their places) and named, for the page to draw moving.
TEST(AppLeavesSpectraOutForThePageToMove) {
    auto stores = Stores();
    // A format 1 spectrum, as installed components (the stores here hold no built-in but the clock),
    // and the built-in one, written in format 2.
    stores.store.components[L"0c7c0c7c0c7c0c7c"] = ToUtf8(kFormat1Spectrum);
    std::string builtIn;
    CHECK(BuiltInSource(L"spectrum", &builtIn));
    stores.store.components[L"0a7a0a7a0a7a0a7a"] = builtIn;
    stores.store.components[L"0b7b0b7b0b7b0b7b"] =
        "<component format=\"1\" name=\"Two\"><panel><line><text value=\"{time}\"/></line></panel>"
        "<panel anchor=\"bottom-left\"><line><text value=\"{date}\"/><spectrum/></line></panel></component>";
    stores.store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                                   "<component id=\"clock\" ref=\"clock\"/><component id=\"two\" ref=\"0b7b0b7b0b7b0b7b\"/>"
                                   "<component id=\"bars\" ref=\"0c7c0c7c0c7c0c7c\"/>"
                                   "<component id=\"hidden\" ref=\"0c7c0c7c0c7c0c7c\" visible=\"false\"/>"
                                   "<component id=\"glass\" ref=\"0a7a0a7a0a7a0a7a\"/></theme>";
    app::Library library(stores);
    const app::LivePanels spectra(library);
    const theme::Theme t = library.Edited(kThemeU);
    const std::vector<std::wstring> moving = spectra.Panels(t);
    CHECK(moving == (std::vector<std::wstring>{L"two.p2", L"bars.p1", L"glass.p1"}));
    // The picture leaves them unseen, format 1 and 2 alike, but they keep their bounds, by which the
    // page picks and drags them; the clock and the time of the second are drawn.
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    app::Pictures pictures(library);
    Picture with, without;
    std::vector<app::Bound> all, bounded;
    CHECK(pictures.Theme(t, 960, 540, app::Draw::ComponentsOnly, &with, &all));
    CHECK(pictures.Theme(t, 960, 540, app::Draw::ComponentsOnly, &without, &bounded, nullptr, L"", nullptr, L"", &moving));
    auto box = [](const std::vector<app::Bound> &bounds, const std::wstring &instance, const std::wstring &key) {
        for (const app::Bound &b : bounds)
            if (b.instance == instance && b.key == key) return b.rect;
        return D2D1::RectF(0, 0, 0, 0);
    };
    // Whether anything is drawn within a box.
    auto drawn = [](const Picture &p, const D2D1_RECT_F &r) {
        for (LONG y = std::max(0L, (LONG)r.top); y < std::min((LONG)p.height, (LONG)r.bottom); ++y)
            for (LONG x = std::max(0L, (LONG)r.left); x < std::min((LONG)p.width, (LONG)r.right); ++x)
                if (p.bgra[((size_t)y * p.width + x) * 4 + 3]) return true;
        return false;
    };
    for (const auto &[instance, key] : std::vector<std::pair<std::wstring, std::wstring>>{{L"bars", L"p1"}, {L"two", L"p2"}, {L"glass", L"p1"}}) {
        const D2D1_RECT_F a = box(all, instance, key), b = box(bounded, instance, key);
        CHECK(b.right > b.left && b.bottom > b.top && a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom);
        if (!(drawn(with, a) && !drawn(without, b)))
            std::printf("  %ls.%ls: %g %g %g %g with %d without %d\n", instance.c_str(), key.c_str(), b.left, b.top, b.right, b.bottom,
                        (int)drawn(with, a), (int)drawn(without, b));
        CHECK(drawn(with, a) && !drawn(without, b));
    }
    CHECK(drawn(without, box(bounded, L"clock", L"p1")) && drawn(without, box(bounded, L"two", L"p1")));
    if (SUCCEEDED(co)) CoUninitialize();
}

// The page lays the frames of the panels that move over the picture of the others. A component over one that
// moves is therefore drawn from frames as well, whatever it holds, and is seen over it, as on the logon
// screen; one under it stays in the picture. Where the wallpaper is divided for components to lie in it, each
// level has a picture of its own, and only those on the same level are.
TEST(AppKeepsComponentsInTheirOrderRoundOneThatMoves) {
    auto stores = Stores();
    // A red box with an animation that changes nothing, so that each of its frames is the same, and a smaller
    // blue one in the middle of it.
    stores.store.components[L"0c8c0c8c0c8c0c8c"] =
        "<meta format=\"2\" name=\"Moves\"/><div class=\"box\" anchor=\"center\" size=\"10\"></div>"
        "<style>.box { width: 4rem; height: 2rem; background: #FF0000; animation: hold 2s linear infinite; }"
        " @keyframes hold { from { opacity: 1 } to { opacity: 1 } }</style>";
    stores.store.components[L"0d8d0d8d0d8d0d8d"] =
        "<meta format=\"2\" name=\"Still\"/>"
        "<div anchor=\"center\" size=\"10\" style=\"width: 2rem; height: 1rem; background: #0000FF\"></div>";
    const std::string moves = "<component id=\"moves\" ref=\"0c8c0c8c0c8c0c8c\"/>", still = "<component id=\"still\" ref=\"0d8d0d8d0d8d0d8d\"/>";
    const std::string head = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>";
    using Parts = std::vector<std::wstring>;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (const bool over : {true, false}) {
        stores.store.themes[kThemeU] = head + (over ? moves + still : still + moves) + "</theme>";
        app::Library library(stores);
        app::LivePanels live(library);
        app::Pictures pictures(library);
        const theme::Theme t = library.Edited(kThemeU);
        const Parts panels = live.Panels(t);
        CHECK(panels == (over ? Parts{L"moves.p1", L"still.p1"} : Parts{L"moves.p1"}));
        // Where nothing is to move all of them are in the picture, in their order there.
        CHECK(live.Panels(t, false, true).empty());
        app::Division division;
        division.cuts.resize(1);
        division.cuts[0].over = 1;  // a piece of the wallpaper between the two
        CHECK(live.Panels(t, true, false, &division) == Parts{L"moves.p1"});
        division.cuts[0].over = 2;  // one over both
        CHECK(live.Panels(t, true, false, &division) == panels);

        // As the page puts them together, the picture is the one drawn of all of them at once.
        constexpr UINT W = 960, H = 540;
        Picture whole, laid;
        CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &whole));
        CHECK(pictures.Theme(t, W, H, app::Draw::ComponentsOnly, &laid, nullptr, nullptr, L"", nullptr, L"", &panels));
        for (const std::wstring &part : panels) {
            Picture frame;
            RECT where{};
            int next = 0;
            CHECK(live.Frame(L"stage", t, part.substr(0, part.find(L'.')), 1, W, H, nullptr, true, &frame, &where, nullptr, &next));
            for (UINT y = 0; y < frame.height; ++y)
                for (UINT x = 0; x < frame.width; ++x) {
                    const uint8_t *s = &frame.bgra[((size_t)y * frame.width + x) * 4];
                    uint8_t *d = &laid.bgra[((size_t)(where.top + y) * W + where.left + x) * 4];
                    for (int c = 0; c < 4; ++c) d[c] = (uint8_t)std::min(255, s[c] + d[c] * (255 - s[3]) / 255);
                }
        }
        const uint8_t *middle = &laid.bgra[((size_t)(H / 2) * W + W / 2) * 4];
        CHECK(middle[3] == 255 && middle[over ? 0 : 2] == 255 && middle[over ? 2 : 0] == 0);
        int most = 0;
        for (size_t i = 0; i < whole.bgra.size() && i < laid.bgra.size(); ++i) most = std::max(most, std::abs(whole.bgra[i] - laid.bgra[i]));
        CHECK(whole.bgra.size() == laid.bgra.size() && most <= 2);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The panels that move on their own -- a CSS animation (the record's label, a recording dot), words
// scrolling round -- are left out of the stage's picture and drawn from frames, as the spectra are.
// While one moves, its next frame is worth asking for a step of the components' frame rate cap later,
// as the logon screen draws it for the power the machine is on; while nothing in a panel moves or
// changes, it is asked for only a few times a second and not drawn again. A frame is only the part
// that changed when that is small, and brings its glass. Energy saver pausing the components'
// animation stops them where they are.
TEST(AppDrawsPanelsThatMoveOnTheirOwnFromFrames) {
    auto stores = Stores();
    stores.settings += L"render_component_fps_battery = 15\r\n";
    // Two panels, the second turning: only it is drawn from frames, and only it moves there.
    stores.store.components[L"0d7d0d7d0d7d0d7d"] =
        "<meta format=\"2\" name=\"Two\"/>"
        "<div anchor=\"top-left\" size=\"5\"><span>A</span></div>"
        "<div anchor=\"bottom-right\" size=\"5\"><span class=\"turn\">B</span></div>"
        "<style>.turn { display: inline-block; animation: turn 2s linear infinite; }"
        " @keyframes turn { from { rotate: 0deg } to { rotate: 360deg } }</style>";
    stores.store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                                   "<component id=\"clock\" ref=\"clock\"/><component id=\"frame\" ref=\"hud\"/>"
                                   "<component id=\"two\" ref=\"0d7d0d7d0d7d0d7d\"/><component id=\"vinyl\" ref=\"vinyl\"/>"
                                   "<component id=\"hud\" ref=\"hud\"><set key=\"content.dot\" value=\"true\"/></component>"
                                   "<component id=\"glassy\" ref=\"vinyl\"><set key=\"plate\" value=\"true\"/></component>"
                                   "<component id=\"words\" ref=\"text\"><set key=\"content.title\" value=\"A title much too long "
                                   "to stand in the room it is given, so it goes round\"/><set key=\"layout.overflow\" value=\"marquee\"/></component>"
                                   "<component id=\"plain\" ref=\"text\"><set key=\"content.title\" value=\"Still\"/></component>"
                                   "</theme>";
    app::Library library(stores);
    app::LivePanels live(library);
    const theme::Theme t = library.Edited(kThemeU);
    const std::vector<std::wstring> moving = live.Panels(t);
    auto listed = [&](const std::wstring &part) { return std::find(moving.begin(), moving.end(), part) != moving.end(); };
    CHECK(listed(L"vinyl.p1") && listed(L"hud.p1") && listed(L"words.p1") && listed(L"two.p2"));
    CHECK(!listed(L"clock.p1") && !listed(L"frame.p1") && !listed(L"two.p1"));
    // What lies over one that moves is drawn from frames too, though nothing in it moves.
    CHECK(listed(L"plain.p1"));

    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Picture first, later;
    RECT where{}, whereLater{};
    bool same = false;
    int next = 0;
    // On mains power the components' cap is 60 frames a second, more than a preview draws: the record
    // turns, and its frames come a thirtieth of a second apart, each drawn afresh and other than the last.
    CHECK(live.Frame(L"stage", t, L"vinyl", 1, 960, 540, nullptr, true, &first, &where, &same, &next));
    CHECK(!same && next == 1000 / app::kLivePreviewFps && first.width > 0 && first.height > 0);
    Sleep(150);
    CHECK(live.Frame(L"stage", t, L"vinyl", 1, 960, 540, nullptr, true, &later, &whereLater, &same, &next));
    CHECK(!same && next == 1000 / app::kLivePreviewFps && EqualRect(&where, &whereLater));
    size_t moved = 0;
    for (size_t i = 0; i < first.bgra.size() && i < later.bgra.size(); ++i) moved += first.bgra[i] != later.bgra[i];
    CHECK(moved > 0);
    // The recording dot, switched on, blinks; the words scroll round. (Off, the dot is not there, and
    // the viewfinder, which moves not at all, is part of the picture: "frame" above.)
    for (const wchar_t *instance : {L"hud", L"words"}) {
        CHECK(live.Frame(L"stage", t, instance, 1, 960, 540, nullptr, true, &first, &where, &same, &next));
        CHECK(!same && next == 1000 / app::kLivePreviewFps);
    }
    // In the viewfinder only the dot changes from one frame to the next: the next frame is only that
    // part of it, where it goes in the frame (the one before given whole, as to a page just opened).
    CHECK(live.Frame(L"stage", t, L"hud", 1, 960, 540, nullptr, true, &first, &where, nullptr, &next));
    Sleep(150);
    RECT patch{};
    CHECK(live.Frame(L"stage", t, L"hud", 1, 960, 540, nullptr, true, &later, &whereLater, &same, &next, nullptr, &patch));
    CHECK(!same && EqualRect(&where, &whereLater) && !IsRectEmpty(&patch));
    CHECK((LONG)later.width == patch.right - patch.left && (LONG)later.height == patch.bottom - patch.top);
    CHECK((uint64_t)later.width * later.height * 20 < (uint64_t)(where.right - where.left) * (where.bottom - where.top));
    // Drawn over nothing, a frame's frosted plate shows nothing of the wallpaper: its glass comes with
    // it, for the page to draw under it. The record without a plate has none.
    std::vector<SkinView::Glass> glass;
    CHECK(live.Frame(L"stage", t, L"glassy", 1, 960, 540, nullptr, true, &first, &where, &same, &next, &glass));
    CHECK(!glass.empty() && glass[0].area.rect.right > glass[0].area.rect.left);
    CHECK(live.Frame(L"stage", t, L"vinyl", 1, 960, 540, nullptr, true, &first, &where, &same, &next, &glass));
    CHECK(glass.empty());
    // Each panel of a component alone: the second turns, the first, drawn apart from it, does not.
    CHECK(live.Frame(L"stage", t, L"two", 2, 960, 540, nullptr, true, &first, &where, &same, &next));
    CHECK(!same && next == 1000 / app::kLivePreviewFps && where.left > 480 && where.top > 270);
    CHECK(live.Frame(L"stage", t, L"two", 1, 960, 540, nullptr, true, &first, &where, &same, &next));
    CHECK(!same && next == app::kLiveIdleMs && where.right < 480 && where.bottom < 270);
    // A clock showing no seconds moves not at all: asked again in a while, and not drawn again. All within
    // one minute, which changes what it shows.
    SYSTEMTIME now{};
    GetLocalTime(&now);
    if (now.wSecond >= 50) Sleep((60 - now.wSecond) * 1000);
    CHECK(live.Frame(L"stage", t, L"clock", 1, 960, 540, nullptr, true, &first, &where, &same, &next));
    CHECK(!same && next == app::kLiveIdleMs && first.width > 0);
    CHECK(live.Frame(L"stage", t, L"clock", 1, 960, 540, nullptr, true, &later, &whereLater, &same, &next));
    CHECK(same && next == app::kLiveIdleMs);
    // A page that has not got the last frame (a preview opened again) gets it drawn all the same.
    CHECK(live.Frame(L"stage", t, L"clock", 1, 960, 540, nullptr, true, &later, &whereLater, nullptr, &next));
    // Drawn the second time from the image kept of it, it is the same pixel for pixel on a graphics
    // card. Drawn on the processor (a hosted runner has no card), its shadow is rounded a level either
    // way by where on a surface it falls, as in DrawnFromItsImage (alcmotion_tests.cpp).
    CHECK(later.width == first.width && later.height == first.height && later.bgra.size() == first.bgra.size());
    int most = 0;
    for (size_t i = 0; i < first.bgra.size() && i < later.bgra.size(); ++i)
        most = std::max(most, std::abs(first.bgra[i] - later.bgra[i]));
    CHECK(most <= (PreviewsDrawOnTheProcessor() ? 1 : 0));

    // On the battery its cap is what the settings say there: 15 frames a second here.
    live.SetPower(true, false);
    CHECK(live.Frame(L"stage", t, L"vinyl", 1, 960, 540, nullptr, true, &first, &where, &same, &next));
    CHECK(next == 1000 / 15);
    // Energy saver pauses the components' animation, and the record (paused="pause") stops where it
    // was: once drawn there, it is not drawn again.
    live.SetPower(true, true);
    CHECK(live.Frame(L"stage", t, L"vinyl", 1, 960, 540, nullptr, true, &first, &where, &same, &next));
    CHECK(next == app::kLiveIdleMs);
    Sleep(150);
    CHECK(live.Frame(L"stage", t, L"vinyl", 1, 960, 540, nullptr, true, &later, &whereLater, &same, &next));
    CHECK(same && next == app::kLiveIdleMs);
    // Its view is the stage's: the lock-screen preview's, with this computer's data (nothing plays,
    // the record rests), draws a still record and asks for nothing soon.
    live.SetPower(false, false);
    app::LockMoment quiet;
    quiet.data = data::Sample(0);
    quiet.data.media = {};
    CHECK(live.Frame(L"lock", t, L"vinyl", 1, 960, 540, &quiet, false, &first, &where, &same, &next));
    CHECK(next == app::kLiveIdleMs);
    CHECK(live.Frame(L"lock", t, L"vinyl", 1, 960, 540, &quiet, false, &later, &whereLater, &same, &next));
    CHECK(same && next == app::kLiveIdleMs);
    // Once something plays there, the record turns.
    app::LockMoment playing = quiet;
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    playing.data.media = data::Sample((uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime).media;
    CHECK(live.Frame(L"lock", t, L"vinyl", 1, 960, 540, &playing, false, &first, &where, &same, &next));
    CHECK(!same && next == 1000 / app::kLivePreviewFps);
    if (SUCCEEDED(co)) CoUninitialize();
}

// Panels may be drawn on a thread of their own, where their views live: what asks for one only says what it shows,
// and what comes is what drawing it at once gives.
TEST(AppDrawsMovingPanelsAside) {
    auto stores = Stores();
    stores.store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                                   "<component id=\"plain\" ref=\"text\"><set key=\"content.title\" value=\"Still\"/></component>"
                                   "<component id=\"vinyl\" ref=\"vinyl\"/></theme>";
    app::Library library(stores);
    const theme::Theme t = library.Edited(kThemeU);
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    app::LivePanels here(library), live(library);
    {
        app::Answering aside(window, WM_APP + 1);
        int letGo = 0;
        live.DrawAside([&](std::function<void()> job) {
            ++letGo;
            aside.Run(0, [job = std::move(job)] {
                job();
                return std::vector<uint8_t>();
            });
        });
        // What is drawn there, taken while it is still there: the next frame of the panel goes over it.
        const auto draw = [&](const std::wstring &instance, bool fresh, Picture *out, bool *drawn) {
            app::LivePanels::Drawn d;
            const auto job = live.Ask(L"stage", t, instance, 1, 960, 540, nullptr, false, fresh);
            *drawn = false;
            if (!job) return d;
            const HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            aside.Run(0, [&] {
                d = job();
                if (d.drawn && !d.same) *out = *d.picture;
                SetEvent(done);
                return std::vector<uint8_t>();
            });
            CHECK(WaitForSingleObject(done, 30000) == WAIT_OBJECT_0);
            CloseHandle(done);
            *drawn = d.drawn;
            return d;
        };
        Picture there, at;
        RECT where{};
        bool drawn = false;
        int next = 0;
        CHECK(here.Frame(L"stage", t, L"plain", 1, 960, 540, nullptr, false, &at, &where, nullptr, &next));
        app::LivePanels::Drawn d = draw(L"plain", true, &there, &drawn);
        CHECK(drawn && !d.same && d.next == app::kLiveIdleMs && EqualRect(&d.where, &where) && IsRectEmpty(&d.patch));
        CHECK(there.width == at.width && there.height == at.height && there.bgra.size() == at.bgra.size());
        int most = 0;
        for (size_t i = 0; i < at.bgra.size() && i < there.bgra.size(); ++i) most = std::max(most, std::abs(at.bgra[i] - there.bgra[i]));
        CHECK(most <= (PreviewsDrawOnTheProcessor() ? 1 : 0));
        // Nothing in it changed, and it is said so; asked for afresh, it is the whole of it again.
        CHECK(draw(L"plain", false, &there, &drawn).same && drawn);
        CHECK(!draw(L"plain", true, &there, &drawn).same && drawn && there.bgra.size() == at.bgra.size());
        d = draw(L"vinyl", true, &there, &drawn);
        CHECK(drawn && !d.same && d.next == 1000 / app::kLivePreviewFps);
        // Not one of the theme's: there is nothing to draw.
        draw(L"gone", true, &there, &drawn);
        CHECK(!drawn);
        // The views go where they were drawn, and are made again when they are asked for again.
        CHECK(letGo == 0);
        live.Forget();
        CHECK(letGo == 2);
        CHECK(!draw(L"plain", false, &there, &drawn).same && drawn);
        live.Forget();
    }
    DestroyWindow(window);
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(AppSceneEditsSaveUndoResetAndDescribeControls) {
    wchar_t temp[MAX_PATH]{}; GetTempPathW(MAX_PATH,temp);
    const std::wstring path=std::wstring(temp)+L"scene-values-"+RandomHex(6)+L".xml";
    const std::string xml="<scene format=\"2\" name=\"T\"><settings><group label=\"Look\">"
        "<color id=\"tint\" label=\"Tint\" default=\"#ff0000\"/><toggle id=\"glow\" label=\"Glow\" default=\"off\"/>"
        "<number id=\"amount\" label=\"Amount\" min=\"0\" max=\"1\" step=\"0.1\" default=\"0.5\" when=\"$glow\"/></group></settings>"
        "<assets><shader id=\"sky\" kind=\"layer\" file=\"shaders/sky.hlsl\"/></assets><layer source=\"sky\" full=\"true\"/></scene>";
    HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    CHECK(file != INVALID_HANDLE_VALUE); if (file == INVALID_HANDLE_VALUE) return;
    DWORD n=0; CHECK(WriteFile(file,xml.data(),(DWORD)xml.size(),&n,nullptr) && n == xml.size()); CloseHandle(file);
    struct Remove { std::wstring path; ~Remove() { DeleteFileW(path.c_str()); } } remove{path};
    auto stores=Stores(); auto &wp=stores.store.wallpapers[kWallpaperX]; wp.kind=WallpaperKind::Scene; wp.scenePath=path;
    app::Library library(stores); CHECK(library.Open(kThemeT));
    CHECK(library.SetValue(L"wallpaper",L"tint",L"#00ff00"));
    CHECK(library.SetValue(L"wallpaper",L"glow",L"on"));
    // Only a scene's own settings, with values they take; format 2 has no per-layer adjustments.
    CHECK(!library.SetValue(L"wallpaper",L"p1.size",L"25") && !library.SetValue(L"wallpaper",L"amount",L"nan"));
    CHECK(library.Modifications(kThemeT) == 2 && library.Save());
    const auto saved = ParseSettings(stores.written).OverridesFor(kThemeT).wallpaperValues;
    CHECK(saved.count(L"tint") && saved.at(L"tint") == L"#00ff00");
    CHECK(library.Undo() && library.settings().OverridesFor(kThemeT).wallpaperValues.size() == 1);
    CHECK(library.Redo() && library.settings().OverridesFor(kThemeT).wallpaperValues.size() == 2);
    json::Writer writer; library.WriteOpen(writer); json::Value opened;
    CHECK(json::Parse(writer.text(),&opened));
    CHECK(opened[L"wallpaper"][L"kind"].Str() == L"scene");
    const auto &settings=opened[L"wallpaper"][L"scene"][L"settings"];
    CHECK(settings.size() == 3 && opened[L"wallpaper"][L"scene"][L"parts"].size() == 0);
    // Grouped as the scene says, and shown only while what they depend on holds.
    CHECK(settings[2][L"group"].Str() == L"Look" && settings[2][L"shown"].Bool());
    CHECK(library.ClearValues(L"wallpaper",{L"tint",L"glow"}) && library.Modifications(kThemeT) == 0);
    CHECK(library.SetValue(L"wallpaper",L"tint",L"#00ff00"));
    CHECK(library.SetWallpaper(kWallpaperY) && library.settings().OverridesFor(kThemeT).wallpaperValues.empty());
}

TEST(AppScenePictureSettingsTakeLibraryPictures) {
    wchar_t temp[MAX_PATH]{}; GetTempPathW(MAX_PATH,temp);
    const std::wstring path=std::wstring(temp)+L"scene-picture-"+RandomHex(6)+L".xml";
    const std::string xml="<scene format=\"2\" name=\"T\"><settings><image id=\"hero\" label=\"Hero\" default=\"pic\"/></settings>"
        "<assets><image id=\"pic\" file=\"textures/pic.tex\"/></assets><layer source=\"$hero\"/></scene>";
    HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    CHECK(file != INVALID_HANDLE_VALUE); if (file == INVALID_HANDLE_VALUE) return;
    DWORD n=0; CHECK(WriteFile(file,xml.data(),(DWORD)xml.size(),&n,nullptr) && n == xml.size()); CloseHandle(file);
    struct Remove { std::wstring path; ~Remove() { DeleteFileW(path.c_str()); } } remove{path};
    auto stores=Stores(); auto &wp=stores.store.wallpapers[kWallpaperX]; wp.kind=WallpaperKind::Scene; wp.scenePath=path;
    app::Library library(stores); CHECK(library.Open(kThemeT));
    // A picture wallpaper from the library, or the scene's own picture; not a scene, nor what is not there.
    CHECK(library.SetValue(L"wallpaper",L"hero",kWallpaperY));
    CHECK(!library.SetValue(L"wallpaper",L"hero",kWallpaperX) && !library.SetValue(L"wallpaper",L"hero",L"3333333333333333"));
    json::Writer writer; library.WriteOpen(writer); json::Value opened;
    CHECK(json::Parse(writer.text(),&opened));
    const auto &hero=opened[L"wallpaper"][L"scene"][L"settings"][0];
    CHECK(hero[L"kind"].Str() == L"image" && hero[L"value"].Str() == kWallpaperY && hero[L"modified"].Bool());
    CHECK(hero[L"options"][0][L"value"].Str() == L"pic");
    bool offered = false;
    for (size_t i = 0; i < hero[L"options"].size(); ++i) offered = offered || hero[L"options"][i][L"value"].Str() == kWallpaperY;
    CHECK(offered);
    CHECK(library.SetValue(L"wallpaper",L"hero",L"pic") && library.settings().OverridesFor(kThemeT).wallpaperValues.empty());
}

// A web wallpaper's settings (websettings.h) are offered as a scene's: a switch as on or off, a note as
// words with nothing to set, a group's heading and labels in the window's language; a file the page
// reads not yet. They take what settings.xml says they take, and its theme says whether it takes clicks.
TEST(AppOffersAWebWallpapersSettings) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"web-settings-" + RandomHex(6) + L".xml";
    const std::string xml =
        "<web-settings format=\"1\"><group label=\"Look\" label.zh-Hans=\"外观\">"
        "<toggle id=\"on\" name=\"on\" label=\"On\" default=\"true\"/>"
        "<color id=\"tint\" name=\"tint\" label=\"Tint\" default=\"#0000FF\" when=\"on\"/></group>"
        "<note label=\"Made for the lock screen\"/>"
        "<number id=\"speed\" name=\"speed\" label=\"Speed\" min=\"0\" max=\"10\" step=\"0.5\" precision=\"1\" default=\"2.5\"/>"
        "<file id=\"picture\" name=\"picture\" label=\"Picture\" accept=\"image\"/></web-settings>";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD n = 0;
    CHECK(WriteFile(file, xml.data(), (DWORD)xml.size(), &n, nullptr) && n == xml.size());
    CloseHandle(file);
    struct Remove {
        std::wstring path;
        ~Remove() { DeleteFileW(path.c_str()); }
    } remove{path};
    auto stores = Stores();
    auto &wp = stores.store.wallpapers[kWallpaperX];
    wp.kind = WallpaperKind::Web;
    wp.webSettingsPath = path;
    wp.webPakPath = path;
    const std::wstring picture(64, L'a'), clip(64, L'b'), song(64, L'c');
    stores.media[picture] = files::File{picture, files::Kind::Image, L"sky.png"};
    stores.media[picture].format = L"png";
    stores.media[clip] = files::File{clip, files::Kind::Video, L"clip.webm"};
    stores.media[clip].format = L"webm";
    stores.files[song] = files::File{song, files::Kind::Audio, L"song.mp3", 30};
    app::Library library(stores);
    CHECK(library.Open(kThemeT));
    const auto values = [&] { return library.settings().OverridesFor(kThemeT).wallpaperValues; };

    // A file setting for a picture names one the library keeps, or none for the page's own.
    CHECK(library.SetValue(L"wallpaper", L"picture", picture) && values().at(L"picture") == picture);
    CHECK(!library.SetValue(L"wallpaper", L"picture", clip) && !library.SetValue(L"wallpaper", L"picture", song));
    CHECK(!library.SetValue(L"wallpaper", L"picture", std::wstring(64, L'd')));

    // A switch as the page's controls write it; a colour with its alpha opaque; nothing else.
    CHECK(library.SetValue(L"wallpaper", L"on", L"off") && values().at(L"on") == L"false");
    CHECK(library.SetValue(L"wallpaper", L"tint", L"#ff8000ff") && values().at(L"tint") == L"#FF8000");
    CHECK(!library.SetValue(L"wallpaper", L"tint", L"#ff800080") && !library.SetValue(L"wallpaper", L"speed", L"11"));
    CHECK(!library.SetValue(L"wallpaper", L"note.2", L"x") && !library.SetValue(L"wallpaper", L"nobody", L"1"));
    CHECK(library.SetValue(L"wallpaper", L"speed", L"2.5") && !values().count(L"speed"));  // the default is no value
    CHECK(library.SetValue(L"wallpaper", L"speed", L"7.5") && values().at(L"speed") == L"7.5");
    CHECK(library.ClearValues(L"wallpaper", {L"speed"}) && !values().count(L"speed"));

    // Taking clicks: kept only while on.
    CHECK(library.SetInteractive(true) && library.settings().OverridesFor(kThemeT).wallpaperInteractive == true);

    i18n::UseText(i18n::Lang::ZhHans, "{}", "{}");
    json::Writer writer;
    library.WriteOpen(writer);
    i18n::Use(i18n::Lang::ZhHans);
    json::Value opened;
    CHECK(json::Parse(writer.text(), &opened));
    const auto &scene = opened[L"wallpaper"][L"scene"];
    CHECK(opened[L"wallpaper"][L"kind"].Str() == L"web" && scene[L"web"].Bool() && scene[L"interactive"].Bool());
    const auto &settings = scene[L"settings"];
    CHECK(settings.size() == 5);
    if (settings.size() == 5) {
        CHECK(settings[4][L"kind"].Str() == L"file" && settings[4][L"accept"].Str() == L"image" &&
              settings[4][L"value"].Str() == picture && settings[4][L"fileName"].Str() == L"sky.png" && !settings[4][L"missing"].Bool());
        CHECK(settings[0][L"kind"].Str() == L"toggle" && settings[0][L"value"].Str() == L"off" && settings[0][L"modified"].Bool());
        CHECK(settings[0][L"group"].Str() == L"外观");
        // Its switch is off: the colour is not shown, as its condition says.
        CHECK(settings[1][L"kind"].Str() == L"color" && settings[1][L"value"].Str() == L"#FF8000" && !settings[1][L"shown"].Bool());
        CHECK(settings[2][L"kind"].Str() == L"note" && settings[2][L"label"].Str() == L"Made for the lock screen" &&
              settings[2][L"id"].Str() == L"note.2");
        CHECK(settings[3][L"kind"].Str() == L"number" && settings[3][L"value"].Str() == L"2.5" && settings[3][L"step"].Num() == 0.5);
    }
    // In the library's list too, for the lock-screen preview.
    json::Writer listed;
    listed.BeginObject();
    library.WriteLibrary(listed);
    listed.EndObject();
    json::Value lib;
    CHECK(json::Parse(listed.text(), &lib));
    bool interactive = false;
    for (size_t i = 0; i < lib[L"themes"].size(); ++i)
        if (lib[L"themes"][i][L"id"].Str() == kThemeT) interactive = lib[L"themes"][i][L"interactive"].Bool();
    CHECK(interactive);
    CHECK(library.SetInteractive(false) && !library.settings().OverridesFor(kThemeT).wallpaperInteractive.has_value());

    // How it fared on the logon screen: nothing while it never failed, then how often and why, and
    // whether it is stopped.
    const auto health = [&] {
        json::Writer w;
        library.WriteOpen(w);
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        return v[L"wallpaper"][L"health"];
    };
    CHECK(health().IsNull());
    stores.health[kWallpaperX] = {1, false, L"2026-12-03T09:30:00", L"web.exe reached its memory limit"};
    CHECK(health()[L"failures"].Num() == 1 && !health()[L"stopped"].Bool() && health()[L"when"].Str() == L"2026-12-03T09:30:00" &&
          health()[L"why"].Str() == L"web.exe reached its memory limit");
    stores.health[kWallpaperX].failures = 3;
    CHECK(health()[L"stopped"].Bool());
    stores.health[kWallpaperX].failures = 0;
    CHECK(health().IsNull());
    // A theme brought in to take clicks.
    library.MakeInteractive(kThemeU);
    CHECK(library.settings().OverridesFor(kThemeU).wallpaperInteractive == true);
}

// A plugin wallpaper's settings (plugin.h) are offered as a scene's, in the window's language, and
// take what the plugin takes: its file settings a library file of their kind, or none for its own.
TEST(AppOffersAPluginsSettings) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"plugin-settings-" + RandomHex(6) + L".xml";
    const std::string hash(64, '0');
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<plugin id=\"1111111111111111\" version=\"1.0.0\" contract=\"1\" key=\"1\">"
        "<name lang=\"en\" text=\"P\"/><scene width=\"3840\" height=\"2160\" still=\"still.png\" thumb=\"thumb.png\"/>"
        "<engine arch=\"" + ToUtf8(plugin::Architecture()) + "\" exe=\"engine/engine.exe\"/><timing prepare_after_desktop_ms=\"15000\"/>"
        "<settings><group label=\"Fangjian\"><tr lang=\"en\" label=\"Rooms\"/>"
        "<toggle id=\"room-a\" label=\"Jia\" default=\"on\"><tr lang=\"en\" label=\"Room A\"/></toggle></group>"
        "<toggle id=\"voice\" label=\"Yuyin\" default=\"off\"><tr lang=\"en\" label=\"Voice\" detail=\"Greetings\"/></toggle>"
        "<number id=\"volume\" label=\"Yinliang\" min=\"0\" max=\"100\" step=\"1\" default=\"50\" when=\"$voice\"/>"
        "<file id=\"music\" kind=\"audio\" label=\"Qumu\"/><file id=\"font\" kind=\"font\" label=\"Ziti\"/></settings>"
        "<migrate><key from=\"old-volume\" to=\"volume\"/></migrate><files>"
        "<file path=\"engine/engine.exe\" bytes=\"1\" sha256=\"" + hash + "\"/><file path=\"still.png\" bytes=\"1\" sha256=\"" + hash +
        "\"/><file path=\"thumb.png\" bytes=\"1\" sha256=\"" + hash + "\"/></files></plugin>";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD n = 0;
    CHECK(WriteFile(file, xml.data(), (DWORD)xml.size(), &n, nullptr) && n == xml.size());
    CloseHandle(file);
    struct Remove {
        std::wstring path;
        ~Remove() { DeleteFileW(path.c_str()); }
    } remove{path};
    auto stores = Stores();
    auto &wp = stores.store.wallpapers[kWallpaperX];
    wp.kind = WallpaperKind::Plugin;
    wp.pluginPath = path;
    wp.pluginVersion = L"1.0.0";
    const std::wstring sound(64, L'a'), font(64, L'b');
    stores.files[sound] = files::File{sound, files::Kind::Audio, L"song.mp3", 30};
    stores.fonts[font] = files::File{font, files::Kind::Font, L"hand.ttf", 0, L"Hand", L"ttf"};
    // A value kept under the id an earlier version gave the setting.
    stores.settings += L"theme." + kThemeT + L".wallpaper.old-volume = 80\r\n";
    app::Library library(stores);
    CHECK(library.Open(kThemeT));
    const auto values = [&] { return library.settings().OverridesFor(kThemeT).wallpaperValues; };

    // Values the settings take, and nothing else.
    CHECK(library.SetValue(L"wallpaper", L"voice", L"on"));
    CHECK(!library.SetValue(L"wallpaper", L"volume", L"200") && !library.SetValue(L"wallpaper", L"nobody", L"1"));
    CHECK(!library.SetValue(L"wallpaper", L"p1.size", L"25"));
    // A file setting names a library file of its kind.
    CHECK(library.SetValue(L"wallpaper", L"music", sound) && !library.SetValue(L"wallpaper", L"music", font));
    CHECK(library.SetValue(L"wallpaper", L"font", font) && !library.SetValue(L"wallpaper", L"font", sound));
    CHECK(!library.SetValue(L"wallpaper", L"music", std::wstring(64, L'c')) && !library.SetValue(L"wallpaper", L"music", L"x"));

    i18n::UseText(i18n::Lang::En, "{}", "{}");
    json::Writer writer;
    library.WriteOpen(writer);
    i18n::Use(i18n::Lang::ZhHans);
    json::Value opened;
    CHECK(json::Parse(writer.text(), &opened));
    CHECK(opened[L"wallpaper"][L"kind"].Str() == L"plugin" && opened[L"wallpaper"][L"scene"][L"plugin"].Bool());
    const auto &settings = opened[L"wallpaper"][L"scene"][L"settings"];
    CHECK(settings.size() == 5);
    // In the window's language where the plugin has one; the old id's value counts for the new one.
    CHECK(settings[0][L"label"].Str() == L"Room A" && settings[0][L"group"].Str() == L"Rooms" && settings[0][L"value"].Str() == L"on");
    CHECK(settings[1][L"label"].Str() == L"Voice" && settings[1][L"detail"].Str() == L"Greetings" && settings[1][L"modified"].Bool());
    CHECK(settings[2][L"value"].Str() == L"80" && settings[2][L"modified"].Bool() && settings[2][L"shown"].Bool());
    CHECK(settings[2][L"label"].Str() == L"Yinliang");
    CHECK(settings[3][L"kind"].Str() == L"sound" && settings[3][L"files"].Bool() && settings[3][L"fileName"].Str() == L"song.mp3");
    CHECK(settings[4][L"kind"].Str() == L"font" && settings[4][L"files"].Bool() && settings[4][L"value"].Str() == font);

    // Setting the default keeps no value, under either id.
    CHECK(library.SetValue(L"wallpaper", L"volume", L"50") && !values().count(L"volume") && !values().count(L"old-volume"));
    CHECK(library.SetValue(L"wallpaper", L"music", L"") && !values().count(L"music"));
    // The fonts list knows the theme shows the font file; once the file is gone, the plugin's own.
    const auto users = library.FileUsers();
    CHECK(users.count(font) && users.at(font) == std::vector<std::wstring>{kThemeT});
    CHECK(library.ForgetFont(font) == 1 && !values().count(L"font"));
    CHECK(library.ClearValues(L"wallpaper", {L"voice"}) && library.Modifications(kThemeT) == 0);
}

// A part's unique choice on the theme page: choosing a value another instance holds swaps the two,
// and choosing a shared value (plugin.h Setting::shared) swaps nothing.
TEST(AppSwapsAPartsUniqueChoiceButNotASharedOne) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"plugin-parts-" + RandomHex(6) + L".xml";
    const std::string hash(64, '0');
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<plugin id=\"1111111111111111\" version=\"1.0.0\" contract=\"1\">"
        "<name lang=\"en\" text=\"P\"/><scene width=\"3840\" height=\"2160\" still=\"still.png\" thumb=\"thumb.png\"/>"
        "<engine arch=\"" + ToUtf8(plugin::Architecture()) + "\" exe=\"engine/engine.exe\"/>"
        "<part id=\"character\" page=\"sign-in\" label=\"C\" aspect=\"0.5\" max=\"2\">"
        "<choice id=\"who\" label=\"Who\" default=\"auto\" unique=\"yes\"><option value=\"auto\" label=\"Auto\" shared=\"yes\"/>"
        "<option value=\"fox\" label=\"Fox\"/><option value=\"owl\" label=\"Owl\"/></choice></part><files>"
        "<file path=\"engine/engine.exe\" bytes=\"1\" sha256=\"" + hash + "\"/><file path=\"still.png\" bytes=\"1\" sha256=\"" + hash +
        "\"/><file path=\"thumb.png\" bytes=\"1\" sha256=\"" + hash + "\"/></files></plugin>";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD n = 0;
    CHECK(WriteFile(file, xml.data(), (DWORD)xml.size(), &n, nullptr) && n == xml.size());
    CloseHandle(file);
    struct Remove {
        std::wstring path;
        ~Remove() { DeleteFileW(path.c_str()); }
    } remove{path};
    auto stores = Stores();
    auto &wp = stores.store.wallpapers[kWallpaperX];
    wp.kind = WallpaperKind::Plugin;
    wp.pluginPath = path;
    wp.pluginVersion = L"1.0.0";
    // A second character, also automatic.
    stores.settings += L"theme." + kThemeT + L".wallpaper.character-2.part = character\r\n";
    app::Library library(stores);
    CHECK(library.Open(kThemeT));
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(xml, &m, &why));
    // Each instance's choice in effect, as the engine is told it.
    const auto who = [&](size_t i) {
        const std::vector<plugin::Instance> in = plugin::Instances(m, library.settings().OverridesFor(kThemeT).wallpaperValues);
        return i < in.size() ? in[i].values.at(L"who") : std::wstring();
    };
    // Named: the other, automatic, stays so.
    CHECK(library.SetValue(L"wallpaper", L"character.who", L"fox"));
    CHECK(who(0) == L"fox" && who(1) == L"auto");
    CHECK(library.SetValue(L"wallpaper", L"character-2.who", L"owl"));
    // The other's name: the two swap.
    CHECK(library.SetValue(L"wallpaper", L"character-2.who", L"fox"));
    CHECK(who(0) == L"owl" && who(1) == L"fox");
    // Automatic: nobody else moves.
    CHECK(library.SetValue(L"wallpaper", L"character-2.who", L"auto"));
    CHECK(who(0) == L"owl" && who(1) == L"auto");
    CHECK(library.SetValue(L"wallpaper", L"character.who", L"auto"));
    CHECK(who(0) == L"auto" && who(1) == L"auto");
}

TEST(AppJsonReadsMessages) {
    json::Value v;
    CHECK(json::Parse(L" {\"op\":\"setMany\",\"values\":{\"p1.anchor\":\"top\",\"n\":-1.5e2},\"live\":true,"
                      L"\"keys\":[\"a\",\"\\u65f6\\n\"],\"none\":null} ",
                      &v));
    CHECK(v[L"op"].Str() == L"setMany");
    CHECK(v[L"values"][L"p1.anchor"].Str() == L"top");
    CHECK(v[L"values"][L"n"].Num() == -150);
    CHECK(v[L"live"].Bool());
    CHECK(v[L"keys"].size() == 2 && v[L"keys"][1].Str() == L"时\n");
    CHECK(v[L"none"].IsNull() && v[L"missing"].IsNull() && v[L"op"][L"x"].IsNull());
    CHECK(v[L"values"].Members().size() == 2);
    for (const wchar_t *bad : {L"{\"a\":1,}", L"[01]", L"{\"a\"}", L"\"tab\there\"", L"[1] 2", L"{'a':1}", L"tru"})
        CHECK(!json::Parse(bad, &v));
    std::wstring deep(40, L'[');
    CHECK(!json::Parse(deep + std::wstring(40, L']'), &v));
}

TEST(AppJsonWritesWhatItReads) {
    json::Writer w;
    w.BeginObject().Member(L"text", L"a\"b\\c\n\x01").Member(L"n", 0.1).Member(L"i", 7).Member(L"b", false);
    w.Key(L"list").BeginArray().String(L"x").Null().Number(1e21).EndArray().EndObject();
    json::Value v;
    CHECK(json::Parse(w.text(), &v));
    CHECK(v[L"text"].Str() == L"a\"b\\c\n\x01");
    CHECK(v[L"n"].Num() == 0.1 && v[L"i"].Num() == 7 && !v[L"b"].Bool(true));
    CHECK(v[L"list"].size() == 3 && v[L"list"][1].IsNull() && v[L"list"][2].Num() == 1e21);
    CHECK(w.text().find(L"0.1,") != std::wstring::npos);  // the shortest spelling
}

TEST(AppImportOpensTheFileDialogOnTheKindChosen) {
    using namespace app::importable;
    CHECK(KindNamed(L"media") == Kind::Media);
    CHECK(KindNamed(L"scene") == Kind::Scene && KindNamed(L"package") == Kind::Package);
    // A message without a kind, or with one this version does not know, gets every kind.
    CHECK(KindNamed(L"") == Kind::Any && KindNamed(L"hologram") == Kind::Any && KindNamed(L"Media") == Kind::Any);
    CHECK(Patterns(kPackages) == L"*.altheme");
    CHECK(Patterns(kVideos) == L"*.mp4;*.mkv;*.mov;*.webm;*.avi;*.m4v;*.wmv");

    // A video or a picture, both at once and then each alone, as for a theme's own wallpaper.
    const std::vector<Filter> media = ThemeFilters(Kind::Media);
    CHECK(media.size() == 4 && std::string(media[0].name) == "filter.media" && media[0].patterns == Patterns(kPictures) + L";" + Patterns(kVideos));
    CHECK(media[1].patterns == Patterns(kPictures) && media[2].patterns == Patterns(kVideos) && media[3].patterns == L"*.*");
    const std::vector<Filter> scene = ThemeFilters(Kind::Scene);
    CHECK(scene.size() == 2 && std::string(scene[0].name) == "filter.scenes" && scene[0].patterns == L"*.alscene");
    const std::vector<Filter> package = ThemeFilters(Kind::Package);
    CHECK(package.size() == 2 && std::string(package[0].name) == "filter.themes" && package[0].patterns == L"*.altheme");

    // Every kind at once, as before kinds were asked for: all of them first, then each alone.
    const std::vector<Filter> any = ThemeFilters(Kind::Any);
    CHECK(any.size() == 6 && std::string(any[0].name) == "filter.importable");
    CHECK(any[0].patterns == Patterns(kPackages) + L";" + Patterns(kScenes) + L";" + Patterns(kPictures) + L";" + Patterns(kVideos));
    CHECK(std::string(any.back().name) == "filter.all");
    const std::vector<Filter> wallpaper = WallpaperFilters();
    CHECK(wallpaper.size() == 4 && wallpaper[0].patterns == Patterns(kPictures) + L";" + Patterns(kVideos));
    CHECK(wallpaper[0].patterns.find(L"altheme") == std::wstring::npos);
}

// The types listed under each kind are the ones the importer takes as that kind.
TEST(AppImportableTypesAreTheImportersOwn) {
    using namespace app::importable;
    for (const wchar_t *e : kPictures) CHECK(staging::LooksLikePicture(std::wstring(L"C:\\a.") + e));
    for (const wchar_t *e : kVideos) CHECK(!staging::LooksLikePicture(std::wstring(L"C:\\a.") + e));
}

// A theme's greeting follows its scene's suggestion until changed; only what differs is kept, a sound
// added to a greeting that has none turns it on, and the page is told what the scene offers.
TEST(AppLibraryGreetingFollowsTheSceneUntilChanged) {
    wchar_t temp[MAX_PATH]{}; GetTempPathW(MAX_PATH,temp);
    const std::wstring path=std::wstring(temp)+L"scene-greeting-"+RandomHex(6)+L".xml";
    const std::string xml="<scene format=\"2\" name=\"T\"><assets><sound id=\"hello\" file=\"sounds/hello.wav\" label=\"Hello\"/>"
        "<sound id=\"night\" file=\"sounds/night.wav\"/></assets><greeting sounds=\"hello\" volume=\"0.8\"/><fill/></scene>";
    HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    CHECK(file != INVALID_HANDLE_VALUE); if (file == INVALID_HANDLE_VALUE) return;
    DWORD n=0; CHECK(WriteFile(file,xml.data(),(DWORD)xml.size(),&n,nullptr) && n == xml.size()); CloseHandle(file);
    struct Remove { std::wstring path; ~Remove() { DeleteFileW(path.c_str()); } } remove{path};
    auto stores=Stores(); auto &wp=stores.store.wallpapers[kWallpaperX]; wp.kind=WallpaperKind::Scene; wp.scenePath=path;
    app::Library library(stores); CHECK(library.Open(kThemeT));
    auto g = library.Greeting(kThemeT);
    CHECK(g.on && g.sounds.size() == 1 && g.sounds[0].label == L"Hello" && std::abs(g.volume - 0.8f) < 1e-6);
    // Saying what the scene says keeps nothing.
    CHECK(library.SetGreeting(true) && library.SetGreetingVolume(0.8f, 0) && library.Modifications(kThemeT) == 0);
    CHECK(library.SetGreetingVolume(0.5f, 0) && library.AddGreetingSound(L"night") && library.Modifications(kThemeT) == 2);
    g = library.Greeting(kThemeT);
    CHECK(g.sounds.size() == 2 && g.sounds[1].ref == L"night");
    CHECK(!library.SetGreetingSounds({L"hello", L"hello"}) && !library.SetGreetingSounds({L"../x"}));
    CHECK(library.SetGreetingSounds({L"hello"}) && library.Modifications(kThemeT) == 1);
    CHECK(library.Save());
    const ThemeOverrides saved = ParseSettings(stores.written).OverridesFor(kThemeT);
    CHECK(saved.greetingVolume && !saved.greetingSounds && !saved.greeting);
    json::Writer writer; library.WriteOpen(writer); json::Value opened;
    CHECK(json::Parse(writer.text(),&opened));
    const auto &greeting = opened[L"greeting"];
    CHECK(greeting[L"on"].Bool() && greeting[L"volumeModified"].Bool() && greeting[L"sounds"].size() == 1);
    CHECK(greeting[L"offered"].size() == 1 && greeting[L"offered"][0][L"ref"].Str() == L"night" && greeting[L"suggested"].Bool());
    CHECK(library.ResetGreeting() && library.Modifications(kThemeT) == 0 && !library.ResetGreeting());
    // Without a scene: off and empty, and the first sound added turns it on.
    CHECK(library.SetWallpaper(kWallpaperY));
    g = library.Greeting(kThemeT);
    CHECK(!g.on && g.sounds.empty() && g.offered.empty());
    CHECK(library.AddGreetingSound(L"night"));
    const ThemeOverrides &o = library.settings().OverridesFor(kThemeT);
    CHECK(o.greeting && *o.greeting && o.greetingSounds && o.greetingSounds->size() == 1);
    // Undone in one step, both together.
    CHECK(library.Undo() && !library.settings().OverridesFor(kThemeT).greeting);
}

// A theme's own greeting (theme.xml <greeting>, as an imported theme package gives it) is what the
// theme page starts from and goes back to, over its scene's suggestion; its sounds count as named.
TEST(AppLibraryGreetingFollowsTheThemesOwn) {
    auto stores = Stores();
    const std::wstring mine(64, L'c'), other(64, L'd');
    stores.files[mine] = files::File{mine, files::Kind::Audio, L"Morning.wav", 2};
    stores.files[other] = files::File{other, files::Kind::Audio, L"Night.wav", 3};
    stores.store.themes[kThemeT] = "<theme format=\"2\" name=\"T\"><wallpaper ref=\"1111111111111111\" fit=\"fill\"/>"
                                   "<greeting volume=\"0.4\"><sound ref=\"" + ToUtf8(mine) + "\"/></greeting></theme>";
    app::Library library(stores);
    CHECK(library.Open(kThemeT));
    auto g = library.Greeting(kThemeT);
    CHECK(g.on && g.ownOn && g.sounds.size() == 1 && g.sounds[0].label == L"Morning.wav" && std::abs(g.volume - 0.4f) < 1e-6);
    CHECK(library.NamedFiles().count(mine));
    // Saying what the theme says keeps nothing; anything else is kept, and put back.
    CHECK(library.SetGreeting(true) && library.SetGreetingVolume(0.4f, 0) && library.SetGreetingSounds({mine}) &&
          library.Modifications(kThemeT) == 0);
    CHECK(library.AddGreetingSound(other) && library.SetGreeting(false) && library.Modifications(kThemeT) == 2);
    CHECK(!library.Greeting(kThemeT).Plays());
    CHECK(library.ResetGreeting() && library.Modifications(kThemeT) == 0 && library.Greeting(kThemeT).Plays());
    // A theme that leaves its greeting off starts off, its sounds listed; turning it on is the change.
    stores.store.themes[kThemeU] = "<theme format=\"2\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                                   "<greeting on=\"false\"><sound ref=\"" + ToUtf8(other) + "\"/></greeting></theme>";
    app::Library offLibrary(stores);
    CHECK(offLibrary.Open(kThemeU));
    g = offLibrary.Greeting(kThemeU);
    CHECK(!g.on && !g.ownOn && g.sounds.size() == 1 && g.sounds[0].label == L"Night.wav" && !g.Plays());
    CHECK(offLibrary.SetGreeting(true) && offLibrary.Modifications(kThemeU) == 1 && offLibrary.Greeting(kThemeU).Plays());
    CHECK(offLibrary.SetGreeting(false) && offLibrary.Modifications(kThemeU) == 0);
}

// A theme's background music follows the theme until changed: only what differs is kept, only music
// it can play is taken, and the page is told what plays and what the theme gives.
TEST(AppLibraryMusicFollowsTheThemeUntilChanged) {
    auto stores = Stores();
    WallpaperInfo &wp = stores.store.wallpapers[kWallpaperX];
    wp.kind = WallpaperKind::Video;
    wp.hasAudio = true;
    wp.audioPath = L"C:\\library\\wallpapers\\1111111111111111\\audio.wav";
    const std::wstring mine(64, L'c');
    files::File f;
    f.id = mine;
    f.name = L"Rain.mp3";
    f.seconds = 95;
    f.path = L"C:\\library\\files\\" + mine + L".wav";
    stores.files[mine] = f;
    app::Library library(stores);
    CHECK(library.Open(kThemeT));
    CHECK(library.Music(kThemeT).source == music::Source::Video);
    // Saying what the theme says keeps nothing.
    CHECK(library.SetMusic(L"video") && library.SetMusicVolume(1.0f, 0) && library.Modifications(kThemeT) == 0);
    CHECK(library.SetMusic(mine) && library.SetMusicVolume(0.25f, 0) && library.Modifications(kThemeT) == 2);
    music::Music m = library.Music(kThemeT);
    CHECK(m.source == music::Source::File && m.tracks.size() == 1 && m.tracks[0].label == L"Rain.mp3" && std::abs(m.volume - 0.25f) < 1e-6);
    CHECK(!library.SetMusic(L"music.mp3") && !library.SetMusic(std::wstring(64, L'd')) && !library.SetMusicVolume(1.5f, 0));
    CHECK(library.Save());
    const ThemeOverrides saved = ParseSettings(stores.written).OverridesFor(kThemeT);
    CHECK(saved.music && *saved.music == mine && saved.musicVolume && std::abs(*saved.musicVolume - 0.25f) < 1e-6);
    json::Writer writer;
    library.WriteOpen(writer);
    json::Value opened;
    CHECK(json::Parse(writer.text(), &opened));
    const auto &music = opened[L"music"];
    CHECK(music[L"source"].Str() == L"file" && music[L"tracks"].size() == 1 && music[L"tracks"][(size_t)0][L"file"].Str() == mine &&
          music[L"tracks"][(size_t)0][L"label"].Str() == L"Rain.mp3" && music[L"ownTracks"].size() == 0);
    CHECK(music[L"modified"].Bool() && music[L"volumeModified"].Bool() && music[L"own"].Str() == L"video");
    CHECK(music[L"videoHasSound"].Bool() && music[L"video"].Str() == kWallpaperX);
    CHECK(music[L"crossfade"].Num() == 1.0 && !music[L"crossfadeModified"].Bool());
    // A music file's crossfade, kept to tenths, and put back with the rest.
    CHECK(library.SetMusicCrossfade(2.04f, 0) && std::abs(library.Music(kThemeT).crossfade - 2.0f) < 1e-6);
    CHECK(!library.SetMusicCrossfade(6.0f, 0) && library.Modifications(kThemeT) == 3);
    CHECK(library.ResetMusic() && library.Modifications(kThemeT) == 0 && !library.ResetMusic());
    CHECK(library.SetMusic(L"none") && library.Music(kThemeT).source == music::Source::None);
    CHECK(library.Undo() && library.Music(kThemeT).source == music::Source::Video);
}

TEST(AppLibraryKeepsOnlyRealChanges) {
    FakeStores s = Stores();
    app::Library l(s);
    CHECK(l.Open(kThemeT));
    // The theme already puts the clock at the bottom left: saying so again is not an override.
    CHECK(l.SetValue(L"clock", L"p1.anchor", L"bottom-left"));
    CHECK(Own(l, kThemeT, L"clock").empty());
    CHECK(l.SetValue(L"clock", L"p1.anchor", L"top"));
    CHECK(Own(l, kThemeT, L"clock").at(L"p1.anchor") == L"top");
    CHECK(l.Modifications(kThemeT) == 1);
    CHECK(l.SetValue(L"clock", L"p1.anchor", L"bottom-left"));
    CHECK(!l.settings().themeOverrides.count(kThemeT));
    // Numbers compare by value.
    CHECK(l.SetValue(L"clock", L"p1.offset-x", L"0.0"));
    CHECK(Own(l, kThemeT, L"clock").empty());
}

// A font file the user removes: every theme that showed it shows the default font, the theme's own
// value covered by an empty one of the user's and the user's own value dropped, and the list of the
// themes each font file is shown by follows.
TEST(AppLibraryForgetsARemovedFont) {
    const std::wstring font(64, L'c');
    FakeStores s = Stores();
    s.store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                              "<component id=\"clock\" ref=\"clock\"><set key=\"font\" value=\"" + ToUtf8(font) +
                              "\"/></component></theme>";
    s.settings += L"theme." + kThemeT + L".clock.font = " + font + L"\r\n";
    app::Library l(s);
    std::map<std::wstring, std::vector<std::wstring>> users = l.FileUsers();
    CHECK(users.size() == 1 && users[font] == std::vector<std::wstring>({kThemeT, kThemeU}));
    CHECK(l.Open(kThemeT));
    CHECK(l.ForgetFont(std::wstring(64, L'd')) == 0);
    CHECK(l.ForgetFont(font) == 2);
    CHECK(!Own(l, kThemeT, L"clock").count(L"font"));
    CHECK(Own(l, kThemeU, L"clock").at(L"font").empty());
    CHECK(l.Edited(kThemeU).Find(L"clock")->sets.at(L"font").empty());
    CHECK(l.FileUsers().empty());
    // Written so, and read back so.
    CHECK(l.Save());
    std::vector<std::wstring> problems;
    const Settings back = ParseSettings(s.written, &problems);
    CHECK(problems.empty() && back.OverridesFor(kThemeU).instances.at(L"clock").values.at(L"font").empty());
    // On the open theme it is a step to undo, which shows the missing font again.
    CHECK(l.Undo() && Own(l, kThemeT, L"clock").at(L"font") == font);
}

TEST(AppLibraryRefusesWhatTheComponentDoesNotTake) {
    FakeStores s = Stores();
    app::Library l(s);
    CHECK(!l.SetValue(L"clock", L"p1.anchor", L"top"));  // nothing open
    CHECK(l.Open(kThemeT));
    CHECK(!l.SetValue(L"clock", L"p1.anchor", L"nowhere"));
    CHECK(!l.SetValue(L"clock", L"p9.anchor", L"top"));
    CHECK(!l.SetValue(L"clock", L"size", L"99"));
    CHECK(!l.SetValue(L"battery", L"accent", L"#FF0000"));
    CHECK(!l.SetValue(L"clock", L"color", L"#12345\n"));
    CHECK(!l.CanUndo());
}

TEST(AppLibrarySettingBringsBackWhatItFeeds) {
    FakeStores s = Stores();
    app::Library l(s);
    l.Open(kThemeT);
    CHECK(l.SetValue(L"clock", L"p1.size", L"12"));
    CHECK(l.SetValue(L"clock", L"size", L"14"));
    CHECK(!Own(l, kThemeT, L"clock").count(L"p1.size"));
    CHECK(Own(l, kThemeT, L"clock").at(L"size") == L"14");
    // Putting a panel's position back also puts back the setting that placed it.
    CHECK(l.SetValue(L"clock", L"position", L"top-left"));
    CHECK(l.ClearValues(L"clock", {L"p1.anchor"}));
    CHECK(!Own(l, kThemeT, L"clock").count(L"position"));
}

TEST(AppLibraryUndoesAGestureAsOneStep) {
    FakeStores s = Stores();
    app::Library l(s);
    l.Open(kThemeT);
    CHECK(l.SetValue(L"clock", L"p1.offset-x", L"1", 7));
    CHECK(l.SetValue(L"clock", L"p1.offset-x", L"2", 7));
    CHECK(l.SetValue(L"clock", L"p1.offset-y", L"3", 7));
    CHECK(l.SetValue(L"clock", L"color", L"#FFD27A"));
    CHECK(l.Undo());
    CHECK(!Own(l, kThemeT, L"clock").count(L"color"));
    CHECK(Own(l, kThemeT, L"clock").at(L"p1.offset-x") == L"2");
    CHECK(l.Undo());
    CHECK(Own(l, kThemeT, L"clock").empty());
    CHECK(!l.Undo());
    CHECK(l.Redo() && l.Redo());
    CHECK(Own(l, kThemeT, L"clock").at(L"color") == L"#FFD27A");
    CHECK(!l.Redo());
    CHECK(l.Reset() && !l.settings().themeOverrides.count(kThemeT));
    CHECK(l.Undo() && Own(l, kThemeT, L"clock").size() == 3);
}

// A page that fails as soon as it is loaded is loaded again three times, and then left.
TEST(AppStartsWhatEndsAgainThreeTimesAMinute) {
    app::Restarts r;
    int started = 0;
    for (uint64_t now = 1000; now < 30000; now += 500) started += r.Again(now);
    CHECK(started == 3);
    // Within any minute, not only while one end follows another: at 1000, 1500 and 2000 so far.
    CHECK(!r.Again(60999) && r.Again(61000) && !r.Again(61400) && r.Again(61500) && r.Again(62000) && !r.Again(62001));
    app::Restarts seldom;
    for (uint64_t now = 0; now < 3600000; now += 20000) CHECK(seldom.Again(now));
}

TEST(AppLibraryLeavesNoStepOfAGestureGivenUp) {
    FakeStores s = Stores();
    app::Library l(s);
    l.Open(kThemeT);
    CHECK(l.SetValue(L"clock", L"p1.offset-x", L"1") && l.SetValue(L"clock", L"p1.offset-x", L"2") && l.Undo());
    for (const wchar_t *x : {L"5", L"6", L"7"}) CHECK(l.SetValue(L"clock", L"p1.offset-x", x, 7));
    CHECK(!l.CanRedo() && !l.Cancel(8) && !l.Cancel(0) && l.Cancel(7) && !l.Cancel(7));
    CHECK(Own(l, kThemeT, L"clock").at(L"p1.offset-x") == L"1");
    // What could be redone before it still can, and before it there is the step there was.
    CHECK(l.Redo() && Own(l, kThemeT, L"clock").at(L"p1.offset-x") == L"2" && !l.CanRedo());
    CHECK(l.Undo() && l.Undo() && !l.CanUndo());
}

TEST(AppLibraryAddsHidesAndRemovesInstances) {
    FakeStores s = Stores();
    app::Library l(s);
    l.Open(kThemeT);
    CHECK(l.SetVisible(L"clock", false));
    CHECK(l.settings().OverridesFor(kThemeT).instances.at(L"clock").visible == false);
    CHECK(l.SetVisible(L"clock", true));
    CHECK(!l.settings().themeOverrides.count(kThemeT));
    const std::wstring second = l.AddInstance(kClockComponent);
    const std::wstring battery = l.AddInstance(kBattery);
    CHECK(second == L"clock-2");
    CHECK(battery == L"c0a7b0a7b");
    CHECK(l.Edited(kThemeT).components.size() == 3);
    CHECK(l.SetValue(battery, L"accent", L"#FF0000"));
    CHECK(!l.RemoveInstance(L"clock"));  // the theme's own can only be hidden
    CHECK(l.RemoveInstance(second));
    CHECK(l.Edited(kThemeT).components.size() == 2);
    for (size_t i = 0; i < theme::kMaxInstances; ++i) l.AddInstance(kClockComponent);
    CHECK(l.Edited(kThemeT).components.size() == theme::kMaxInstances);
    CHECK(l.AddInstance(kClockComponent).empty());
}

TEST(AppLibraryCopiesComponentsToOtherThemes) {
    FakeStores s = Stores();
    // Theme V has components of its own: a clock in green, and two batteries.
    const std::wstring kThemeV = L"cccccccccccccccc";
    s.store.themes[kThemeV] = "<theme format=\"1\" name=\"V\"><wallpaper ref=\"default\" fit=\"fill\"/>"
                              "<component id=\"clock\" ref=\"c1c1c1c1c1c1c1c1\"><set key=\"color\" value=\"#00FF00\"/></component>"
                              "<component id=\"b1\" ref=\"0a7b0a7b0a7b0a7b\"/><component id=\"b2\" ref=\"0a7b0a7b0a7b0a7b\"/>"
                              "</theme>";
    // U has its own wallpaper and clock edits already.
    s.settings += L"theme." + kThemeU + L".wallpaper = " + kWallpaperX + L"\r\ntheme." + kThemeU + L".clock.size = 14\r\n";
    app::Library l(s);
    CHECK(l.CopyComponents({kThemeU}) == 0);  // nothing open
    CHECK(l.Open(kThemeT));
    CHECK(l.SetValue(L"clock", L"p1.offset-x", L"3"));
    const std::wstring battery = l.AddInstance(kBattery);
    CHECK(l.SetValue(battery, L"accent", L"#FF0000"));
    const unsigned revision = l.Revision(kThemeU);
    // The open theme itself, one not installed and one named twice count once or not at all.
    CHECK(l.CopyComponents({kThemeU, kThemeV, kThemeT, L"dddddddddddddddd", kThemeU}) == 2);
    CHECK(l.Revision(kThemeU) > revision);

    // U shows T's components; its wallpaper stays, its own clock edit is gone.
    const theme::Theme u = l.Edited(kThemeU);
    CHECK(u.wallpaper == kWallpaperX);
    CHECK(u.components.size() == 2);
    const theme::Instance *uc = u.Find(L"clock");
    CHECK(uc && uc->sets == (skin::Values{{L"p1.anchor", L"bottom-left"}, {L"p1.offset-x", L"3"}}));
    const theme::Instance *ub = u.Find(battery);
    CHECK(ub && ub->ref == kBattery && ub->visible && ub->sets == (skin::Values{{L"accent", L"#FF0000"}}));

    // V's own instances take T's: its clock loses the green it was given, a battery takes T's, and
    // the battery left over is hidden, as the theme's own cannot be removed.
    const theme::Theme v = l.Edited(kThemeV);
    CHECK(v.components.size() == 3);
    const theme::Instance *vc = v.Find(L"clock");
    const skin::Skin clock = Format1Clock();
    CHECK(vc && vc->sets.at(L"color") == skin::ValueOf(*clock.Find(L"color"), {}));
    CHECK(vc && vc->sets.at(L"p1.anchor") == L"bottom-left" && vc->sets.at(L"p1.offset-x") == L"3");
    const theme::Instance *b1 = v.Find(L"b1"), *b2 = v.Find(L"b2");
    CHECK(b1 && b1->visible && b1->sets == (skin::Values{{L"accent", L"#FF0000"}}));
    CHECK(b2 && !b2->visible);

    // T and its undo are as they were; the copies are saved with everything else.
    CHECK(l.Edited(kThemeT).components.size() == 2 && l.CanUndo());
    CHECK(l.Save());
    const Settings saved = ParseSettings(s.written);
    CHECK(saved.OverridesFor(kThemeU).wallpaper == kWallpaperX);
    theme::Theme ownV;
    CHECK(s.store.LoadTheme(kThemeV, &ownV, nullptr));
    const theme::Theme savedV = theme::Edited(ownV, saved.OverridesFor(kThemeV));
    CHECK(savedV.components.size() == 3 && savedV.Find(L"b2") && !savedV.Find(L"b2")->visible);
}

// The order a theme's components are drawn in: a component added goes over the others, the page
// moves one at a time, and it is undone, saved, followed by removals and copies as any edit.
TEST(AppLibraryDrawsComponentsInTheOrderGiven) {
    FakeStores s = Stores();
    const std::wstring kOther = L"00aa00aa00aa00aa";
    s.store.components[kOther] = s.store.components[kBattery];
    app::Library l(s);
    auto ids = [&](const std::wstring &theme) {
        std::vector<std::wstring> v;
        for (const theme::Instance &i : l.Edited(theme).components) v.push_back(i.id);
        return v;
    };
    using Ids = std::vector<std::wstring>;
    CHECK(!l.MoveTo(L"clock", 0));  // nothing open
    CHECK(l.Open(kThemeT));
    // Added, over all the others: settings.ini keeps no order where it is the one they have anyway, and
    // one where the new instance's id would put it under one added before.
    const std::wstring battery = l.AddInstance(kBattery);
    CHECK(ids(kThemeT) == (Ids{L"clock", battery}) && !l.settings().OverridesFor(kThemeT).order);
    const std::wstring other = l.AddInstance(kOther);
    CHECK(other < battery);
    CHECK(ids(kThemeT) == (Ids{L"clock", battery, other}) && l.settings().OverridesFor(kThemeT).order);
    // Moved, past a hidden one too; the order kept names that one as well.
    CHECK(l.SetVisible(battery, false));
    CHECK(!l.MoveTo(L"nobody", 0) && !l.MoveTo(other, 2));  // where it is
    CHECK(l.MoveTo(other, 0));
    CHECK(ids(kThemeT) == (Ids{other, L"clock", battery}));
    CHECK(l.Undo() && ids(kThemeT) == (Ids{L"clock", battery, other}));
    CHECK(l.Redo() && ids(kThemeT) == (Ids{other, L"clock", battery}));
    // Removed, an instance leaves the order; back to the order they would have anyway, it is dropped.
    CHECK(l.RemoveInstance(other));
    CHECK(ids(kThemeT) == (Ids{L"clock", battery}) && !l.settings().OverridesFor(kThemeT).order);
    CHECK(l.MoveTo(battery, 0));
    // Saved and read back, as the logon screen reads it (ResolveTheme goes through theme::Edited).
    CHECK(l.Save());
    CHECK(s.written.find(L"theme." + kThemeT + L".order = " + battery + L",clock\r\n") != std::wstring::npos);
    const Settings saved = ParseSettings(s.written);
    theme::Theme own;
    CHECK(s.store.LoadTheme(kThemeT, &own, nullptr));
    const theme::Theme back = theme::Edited(own, saved.OverridesFor(kThemeT));
    CHECK(back.components.size() == 2 && back.components[0].id == battery && back.components[1].id == L"clock");
    // Given to another theme, the components keep their order there.
    CHECK(l.CopyComponents({kThemeU}) == 1);
    CHECK(ids(kThemeU) == (Ids{battery, L"clock"}));
}

namespace {

// A theme with two layers among its components: ring, hills, moon (hidden), girl, clock from the bottom up.
const std::wstring kThemeL = L"1a1a1a1a1a1a1a1a";
const std::string kHillsShape(64, 'a'), kGirlShape(64, 'b');
void AddLayered(FakeStores *s) {
    s->store.themes[kThemeL] =
        "<theme format=\"3\" name=\"L\"><wallpaper ref=\"" + ToUtf8(kWallpaperX) + "\" fit=\"fill\"/>"
        "<component id=\"ring\" ref=\"0a7b0a7b0a7b0a7b\"/>"
        "<layer id=\"hills\" name=\"The hills\" shape=\"" + kHillsShape + "\"/>"
        "<component id=\"moon\" ref=\"0a7b0a7b0a7b0a7b\" visible=\"false\"/>"
        "<layer id=\"girl\" name=\"Girl\" shape=\"" + kGirlShape + "\"/>"
        "<component id=\"clock\" ref=\"c1c1c1c1c1c1c1c1\"/></theme>";
}
using Ids = std::vector<std::wstring>;

}  // namespace

// The page is given the theme's layers and the whole stack, with where each item may go; it moves one item
// at a time, as theme::Moved has it.
TEST(AppLibraryGivesThePageTheStackAndMovesItsItems) {
    FakeStores s = Stores();
    AddLayered(&s);
    app::Library l(s);
    CHECK(!l.MoveTo(L"ring", 1));  // nothing open
    CHECK(l.Open(kThemeL));
    auto state = [&] {
        json::Writer w;
        l.WriteOpen(w);
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        return v;
    };
    json::Value v = state();
    const auto &layers = v[L"layers"].Items();
    CHECK(layers.size() == 2 && layers[0][L"id"].Str() == L"hills" && layers[0][L"name"].Str() == L"The hills");
    CHECK(layers[0][L"picture"].Str() == L"shape/" + kThemeL + L"/hills/aaaaaaaaaaaaaaaa.png" && layers[1][L"id"].Str() == L"girl");
    struct Want {
        const wchar_t *id, *kind;
        int lowest, highest, backward, forward;  // -1: null
    };
    auto is = [](const json::Value &stack, const std::vector<Want> &want) {
        bool same = stack.Items().size() == want.size();
        for (size_t n = 0; same && n < want.size(); ++n) {
            const json::Value &i = stack.Items()[n];
            auto step = [&](const wchar_t *key) { return i[key].IsNull() ? -1 : (int)i[key].Num(); };
            same = i[L"id"].Str() == want[n].id && i[L"kind"].Str() == want[n].kind && (int)i[L"lowest"].Num() == want[n].lowest &&
                   (int)i[L"highest"].Num() == want[n].highest && step(L"backward") == want[n].backward && step(L"forward") == want[n].forward;
            if (!same) std::printf("stack[%zu] differs\n", n);
        }
        return same;
    };
    // A layer passes no other layer; a step passes the hidden moon.
    CHECK(is(v[L"stack"], {{L"ring", L"component", 0, 4, -1, 1},
                           {L"hills", L"layer", 0, 2, 0, 2},
                           {L"moon", L"component", 0, 4, 1, 3},
                           {L"girl", L"layer", 2, 4, 2, 4},
                           {L"clock", L"component", 0, 4, 3, -1}}));
    // Up past both layers; held to where a layer may go; one step to undo each.
    CHECK(l.MoveTo(L"ring", 3) && l.Edited(kThemeL).Stack() == (Ids{L"hills", L"moon", L"girl", L"ring", L"clock"}));
    CHECK(*l.settings().OverridesFor(kThemeL).order == (Ids{L"hills", L"moon", L"girl", L"ring", L"clock"}));
    CHECK(l.MoveTo(L"hills", 99) && l.Edited(kThemeL).Stack() == (Ids{L"moon", L"hills", L"girl", L"ring", L"clock"}));
    CHECK(!l.MoveTo(L"hills", 4) && !l.MoveTo(L"nobody", 0) && !l.MoveTo(L"clock", 4));
    CHECK(l.Undo() && l.Undo() && !l.settings().OverridesFor(kThemeL).order && !l.CanUndo());
    CHECK(l.Redo() && l.Redo() && l.MoveTo(L"hills", 0) && l.MoveTo(L"ring", 0));
    CHECK(!l.settings().OverridesFor(kThemeL).order);  // the theme's own stack again
    // A theme without layers has a stack of its components alone.
    CHECK(l.Open(kThemeT));
    v = state();
    CHECK(v[L"layers"].Items().empty() && is(v[L"stack"], {{L"clock", L"component", 0, 0, -1, -1}}));
}

// Every change to a theme keeps its layers in the order settings.ini holds.
TEST(AppLibraryKeepsLayersThroughEveryChange) {
    FakeStores s = Stores();
    AddLayered(&s);
    app::Library l(s);
    auto stack = [&](const std::wstring &theme) { return l.Edited(theme).Stack(); };
    auto kept = [&](const std::wstring &theme) { return l.settings().OverridesFor(theme).order.value_or(Ids{}); };
    CHECK(l.Open(kThemeL));
    CHECK(l.NamedFiles().count(FromUtf8(kHillsShape)) && l.NamedFiles().count(FromUtf8(kGirlShape)));
    // Added, over everything.
    const std::wstring added = l.AddInstance(kBattery);
    CHECK(stack(kThemeL) == (Ids{L"ring", L"hills", L"moon", L"girl", L"clock", added}) && kept(kThemeL).empty());
    CHECK(l.MoveTo(added, 1));
    const Ids under{L"ring", added, L"hills", L"moon", L"girl", L"clock"};
    CHECK(stack(kThemeL) == under && kept(kThemeL) == under);
    const std::wstring second = l.AddInstance(kBattery);
    CHECK(stack(kThemeL).back() == second && stack(kThemeL).size() == 7);
    // Added at a place of the stack: one step, also where the layers are not shown.
    const std::wstring low = l.AddInstance(kBattery, 0);
    CHECK(stack(kThemeL).front() == low && stack(kThemeL).size() == 8 && kept(kThemeL) == stack(kThemeL));
    CHECK(l.Undo() && stack(kThemeL).size() == 7 && !l.Edited(kThemeL).Find(low));
    CHECK(l.AddInstance(kBattery, 99) == low && stack(kThemeL).back() == low && l.Undo());
    CHECK(l.SetWallpaper(kWallpaperY) && l.AddInstance(kBattery, 2) == low);
    CHECK(stack(kThemeL) == (Ids{L"ring", added, low, L"moon", L"clock", second}));
    CHECK(kept(kThemeL) == (Ids{L"ring", added, L"hills", low, L"moon", L"girl", L"clock", second}));
    CHECK(l.Undo() && l.Undo() && stack(kThemeL).size() == 7);
    // Values, hiding, the wallpaper's look, removal.
    CHECK(l.SetValue(L"ring", L"accent", L"#FF0000") && l.ClearValues(L"ring", {L"accent"}) && l.SetVisible(L"ring", false));
    CHECK(l.SetVisible(L"ring", true) && l.SetBlur(2.0f, 0) && l.SetFit(Scaling::Fit) && l.SetBrightness(0.5f, 0));
    CHECK(kept(kThemeL).size() == 7 && kept(kThemeL) == stack(kThemeL));
    CHECK(l.RemoveInstance(second) && stack(kThemeL) == under && kept(kThemeL) == under);
    // Another wallpaper shows no layers, but settings.ini keeps where they are, also through edits made
    // meanwhile: they are there again with the theme's own.
    CHECK(l.SetWallpaper(kWallpaperY) && l.Edited(kThemeL).layers.empty() && kept(kThemeL) == under);
    CHECK(stack(kThemeL) == (Ids{L"ring", added, L"moon", L"clock"}));
    CHECK(l.MoveTo(L"clock", 1) && kept(kThemeL) == (Ids{L"ring", L"clock", added, L"hills", L"moon", L"girl"}));
    CHECK(l.MoveTo(L"clock", 3) && kept(kThemeL) == (Ids{L"ring", added, L"hills", L"moon", L"clock", L"girl"}));
    CHECK(l.MoveTo(L"clock", 0) && kept(kThemeL) == (Ids{L"clock", L"ring", added, L"hills", L"moon", L"girl"}));
    CHECK(l.SetWallpaper(kWallpaperX) && stack(kThemeL) == (Ids{L"clock", L"ring", added, L"hills", L"moon", L"girl"}));
    // Saved and read back.
    CHECK(l.Save());
    CHECK(s.written.find(L"theme." + kThemeL + L".order = clock,ring," + added + L",hills,moon,girl\r\n") != std::wstring::npos);
    CHECK(l.Reset() && kept(kThemeL).empty() && stack(kThemeL) == (Ids{L"ring", L"hills", L"moon", L"girl", L"clock"}));
    CHECK(l.Undo() && stack(kThemeL).size() == 6);
}

// A layer's id is never an instance's: not of one added, of one copied from another theme, nor of one the
// person had added to the theme a new one takes the place of. The layers of a theme given another's
// components stay.
TEST(AppLibraryKeepsInstancesOffLayersIds) {
    FakeStores s = Stores();
    AddLayered(&s);
    const std::wstring kThemeV = L"cccccccccccccccc";
    s.store.themes[kThemeV] =
        "<theme format=\"3\" name=\"V\"><wallpaper ref=\"" + ToUtf8(kWallpaperX) + "\" fit=\"fill\"/>"
        "<component id=\"bar\" ref=\"0a7b0a7b0a7b0a7b\"/><layer id=\"clock\" name=\"A clock tower\" shape=\"" + kGirlShape + "\"/>"
        "<component id=\"top\" ref=\"0a7b0a7b0a7b0a7b\"/></theme>";
    app::Library l(s);
    CHECK(l.Open(kThemeV) && l.AddInstance(kClockComponent) == L"clock-2");
    CHECK(l.Edited(kThemeV).Stack() == (Ids{L"bar", L"clock", L"top", L"clock-2"}));
    // L's ring and hidden moon take the places of V's two, its clock is added; the tower stays over the bar.
    CHECK(l.Open(kThemeL) && l.CopyComponents({kThemeV}) == 1);
    CHECK(l.Edited(kThemeV).Stack() == (Ids{L"bar", L"clock", L"top", L"clock-2"}));
    CHECK(!l.Edited(kThemeV).Find(L"top")->visible && l.Edited(kThemeV).Find(L"clock-2")->ref == kClock1);
    // T's clock and one more go to V, which the person has given another stack: what is left over is
    // hidden at the bottom, and the tower stays over the bar.
    CHECK(l.Open(kThemeV) && l.MoveTo(L"clock", 2));
    CHECK(l.Edited(kThemeV).Stack() == (Ids{L"bar", L"top", L"clock", L"clock-2"}));
    CHECK(l.Open(kThemeT) && l.AddInstance(kBattery).size() && l.CopyComponents({kThemeV}) == 1);
    const theme::Theme v = l.Edited(kThemeV);
    CHECK(v.components.size() == 2 && v.layers.size() == 1 && v.layers[0].over == 2);
    // T, with a component added under the id V has a layer under, gives way to V.
    CHECK(l.Open(kThemeU) && l.settings().OverridesFor(kThemeU).instances.empty());
    FakeStores before = Stores();
    AddLayered(&before);
    before.settings += L"theme." + kThemeT + L".girl.ref = " + kBattery + L"\r\ntheme." + kThemeT + L".girl.accent = #FF0000\r\n" +
                       L"theme." + kThemeT + L".order = girl,clock\r\n";
    app::Library m(before);
    CHECK(m.Edited(kThemeT).Stack() == (Ids{L"girl", L"clock"}));
    m.Move(kThemeT, kThemeL);
    const theme::Theme now = m.Edited(kThemeL);
    CHECK(now.Find(L"girl-2") && now.Find(L"girl-2")->sets.at(L"accent") == L"#FF0000" && now.FindLayer(L"girl") && !now.Find(L"girl"));
    CHECK(now.components.front().id == L"girl-2" && now.components.size() == 4);
}

// A countdown added to a theme -- the open one or another -- counts down to the next 1 January rather
// than to its default date, which passes (components.h StartingValues); undone with the add. Other
// components are added with nothing of their own.
TEST(AppLibraryGivesAnAddedCountdownADayAhead) {
    FakeStores s = Stores();
    app::Library l(s);
    CHECK(l.Open(kThemeT));
    SYSTEMTIME before{}, after{};
    GetLocalTime(&before);
    const std::wstring id = l.AddInstance(L"countdown");
    const std::wstring other = l.AddInstanceTo(kThemeU, L"countdown");
    GetLocalTime(&after);
    // The day may turn between the two readings of the clock.
    auto ahead = [&](const std::wstring &target) {
        return target == StartingValues(L"countdown", before).at(L"target") || target == StartingValues(L"countdown", after).at(L"target");
    };
    CHECK(id == L"countdown" && ahead(Set(l, kThemeT, id, L"target")));
    CHECK(other == L"countdown" && ahead(Set(l, kThemeU, other, L"target")));
    const theme::Theme edited = l.Edited(kThemeT);
    const theme::Instance *added = edited.Find(id);
    CHECK(added && added->sets.count(L"target") && ahead(added->sets.at(L"target")));
    CHECK(Own(l, kThemeT, l.AddInstance(kBattery)).empty());
    CHECK(Own(l, kThemeT, l.AddInstance(L"date_card")).empty());
    CHECK(l.Undo() && l.Undo() && l.Undo() && !l.Edited(kThemeT).Find(id) && Own(l, kThemeT, id).empty());
    // Saved with the rest.
    CHECK(l.Redo() && l.Save());
    const std::wstring written = Set(l, kThemeT, id, L"target");
    CHECK(s.written.find(L"theme." + kThemeT + L"." + id + L".target = " + written + L"\r\n") != std::wstring::npos);
}

// A built-in component whose id has a "_" is placed as an instance whose id has a "-" there, as
// instance ids take no "_".
TEST(AppLibraryAddsBuiltInComponentsWhoseIdsHaveAnUnderscore) {
    FakeStores s = Stores();
    app::Library l(s);
    CHECK(l.Open(kThemeT));
    CHECK(l.AddInstance(L"date_card") == L"date-card");
    CHECK(l.AddInstance(L"date_card") == L"date-card-2");
    const theme::Theme t = l.Edited(kThemeT);
    CHECK(t.Find(L"date-card") && t.Find(L"date-card")->ref == L"date_card");
    CHECK(t.Find(L"date-card-2") && t.Find(L"date-card-2")->ref == L"date_card");
}

TEST(AppLibraryKeepsSettingsWithinTheirLimitWhenCopyingComponents) {
    FakeStores s = Stores();
    // A theme of 8 clocks with 100 values each: as overrides, about 60 KB for each theme given them.
    std::string big = "<theme format=\"1\" name=\"W\"><wallpaper ref=\"default\" fit=\"fill\"/>";
    for (int i = 1; i <= 8; ++i) {
        big += "<component id=\"i" + std::to_string(i) + "\" ref=\"clock\">";
        for (int k = 100; k < 200; ++k) big += "<set key=\"s" + std::to_string(k) + "\" value=\"" + std::string(40, 'a') + "\"/>";
        big += "</component>";
    }
    big += "</theme>";
    const std::wstring kThemeW = L"eeeeeeeeeeeeeeee";
    s.store.themes[kThemeW] = big;
    std::vector<std::wstring> targets;
    for (int i = 1; i <= 5; ++i) {
        const std::wstring id = L"f00000000000000" + std::to_wstring(i);
        s.store.themes[id] = "<theme format=\"1\" name=\"E\"><wallpaper ref=\"default\" fit=\"fill\"/></theme>";
        targets.push_back(id);
    }
    app::Library l(s);
    CHECK(l.Open(kThemeW) && l.Edited(kThemeW).components.size() == 8);
    CHECK(l.CopyComponents(targets) == -1);
    for (const std::wstring &id : targets) CHECK(!l.settings().themeOverrides.count(id));
    CHECK(l.CopyComponents({targets[0]}) == 1);
    CHECK(l.Edited(targets[0]).components.size() == 8);
    CHECK(ToUtf8(SerializeSettings(l.settings())).size() <= kMaxSettingsBytes);
}

TEST(AppLibraryWallpaperAndFit) {
    FakeStores s = Stores();
    app::Library l(s);
    l.Open(kThemeT);
    CHECK(!l.SetWallpaper(L"3333333333333333"));  // not installed
    CHECK(l.SetWallpaper(kWallpaperY));
    CHECK(l.Edited(kThemeT).wallpaper == kWallpaperY);
    CHECK(l.SetWallpaper(kWallpaperX));
    CHECK(!l.settings().themeOverrides.count(kThemeT));
    CHECK(l.SetFit(Scaling::Fit) && l.Edited(kThemeT).fit == Scaling::Fit);
    // Brightness: whole percents kept, the theme's own value clears the override, out of range refused.
    const int before = l.Modifications(kThemeT);
    CHECK(l.SetBrightness(0.69999f, 0) && l.Edited(kThemeT).brightness == 0.7f);
    CHECK(l.settings().themeOverrides.at(kThemeT).brightness == 0.7f && l.Modifications(kThemeT) == before + 1);
    CHECK(!l.SetBrightness(0.05f, 0) && !l.SetBrightness(1.5f, 0) && l.Edited(kThemeT).brightness == 0.7f);
    CHECK(l.SetBrightness(1.0f, 0) && !l.settings().themeOverrides.at(kThemeT).brightness);
    // Blur: tenths kept, none clears the override, out of range refused.
    CHECK(l.SetBlur(2.84f, 0) && l.Edited(kThemeT).blur == 2.8f && l.settings().themeOverrides.at(kThemeT).blur == 2.8f);
    CHECK(!l.SetBlur(-0.5f, 0) && !l.SetBlur(5.5f, 0) && l.Edited(kThemeT).blur == 2.8f);
    CHECK(l.SetBlur(0.0f, 0) && !l.settings().themeOverrides.at(kThemeT).blur);
    // The loop's crossfade: tenths kept, out of range refused, a cut kept as the user's, the theme's
    // own second clearing the override; the page is told what it is and what the theme gives.
    CHECK(l.SetCrossfade(1.26f, 0) && l.Edited(kThemeT).crossfade == 1.3f && l.settings().themeOverrides.at(kThemeT).crossfade == 1.3f);
    CHECK(!l.SetCrossfade(-0.1f, 0) && !l.SetCrossfade(5.5f, 0) && l.Edited(kThemeT).crossfade == 1.3f);
    {
        json::Writer writer;
        l.WriteOpen(writer);
        json::Value opened;
        CHECK(json::Parse(writer.text(), &opened));
        CHECK(opened[L"crossfade"].Num() == 1.3 && opened[L"crossfadeModified"].Bool() && opened[L"ownCrossfade"].Num() == 1.0);
    }
    CHECK(l.SetCrossfade(0.0f, 0) && l.settings().themeOverrides.at(kThemeT).crossfade == 0.0f && l.Edited(kThemeT).crossfade == 0.0f);
    CHECK(l.SetCrossfade(1.0f, 0) && !l.settings().themeOverrides.at(kThemeT).crossfade);
    CHECK(l.SetWallpaper(kNoWallpaper) && l.Edited(kThemeT).wallpaper == kNoWallpaper);
}

TEST(AppLibrarySetsTheMaterialOfAThemesPlates) {
    FakeStores s = Stores();
    app::Library l(s);
    CHECK(!l.SetMaterial(L"liquid"));  // nothing open
    CHECK(l.Open(kThemeT));
    const std::wstring plain = l.AddInstance(L"battery"), set = l.AddInstance(L"battery"), flip = l.AddInstance(L"clock_flip");
    CHECK(!plain.empty() && !set.empty() && !flip.empty());
    const int before = l.Modifications(kThemeT);
    // What the page is told of the theme, and of a component's `fill`.
    const auto opened = [&] {
        json::Writer writer;
        l.WriteOpen(writer);
        json::Value v;
        CHECK(json::Parse(writer.text(), &v));
        return v;
    };
    const auto told = [&](const std::wstring &instance, const std::wstring &key, const wchar_t *member) -> std::wstring {
        const json::Value v = opened();
        for (size_t i = 0; i < v[L"instances"].size(); ++i) {
            if (v[L"instances"][i][L"id"].Str() != instance) continue;
            const json::Value &settings = v[L"instances"][i][L"settings"];
            for (size_t n = 0; n < settings.size(); ++n)
                if (settings[n][L"id"].Str() == key) return settings[n][member].Str();
        }
        return L"?";
    };
    CHECK(opened()[L"material"].Str().empty() && !opened()[L"materialModified"].Bool() && opened()[L"ownMaterial"].Str().empty());
    const json::Value v = opened();
    std::vector<std::wstring> offered, themed;
    for (size_t i = 0; i < v[L"materials"][L"options"].size(); ++i) offered.push_back(v[L"materials"][L"options"][i][L"value"].Str());
    for (const material::Material &m : material::All())
        if (material::ForThemes(m.id)) themed.push_back(m.id);
    CHECK(offered == themed && !offered.empty());
    CHECK(told(plain, L"backdrop.fill", L"value") == L"acrylic" && told(plain, L"backdrop.fill", L"followsLabel").empty());

    CHECK(!l.SetMaterial(L"marble") && !l.SetMaterial(L"picture") && l.Modifications(kThemeT) == before);
    CHECK(l.SetMaterial(L"liquid") && l.Modifications(kThemeT) == before + 1 && l.settings().themeOverrides.at(kThemeT).material == L"liquid");
    CHECK(opened()[L"material"].Str() == L"liquid" && opened()[L"materialModified"].Bool());
    // A plate whose material nobody set follows, whichever element it is of.
    CHECK(told(plain, L"backdrop.fill", L"value") == L"liquid" && told(flip, L"card.fill", L"value") == L"liquid");
    CHECK(told(plain, L"backdrop.fill", L"follows") == skin::kThemeMaterial && told(plain, L"backdrop.fill", L"followsLabel") == i18n::Tr("inspector.material"));
    // Set for itself it does not: its own default too, which would be what it has were there none. Set to what
    // the theme's is, it follows again.
    CHECK(l.SetValue(set, L"backdrop.fill", L"acrylic") && told(set, L"backdrop.fill", L"value") == L"acrylic" && told(set, L"backdrop.fill", L"followsLabel").empty());
    CHECK(l.SetMaterial(L"light") && told(plain, L"backdrop.fill", L"value") == L"light" && told(set, L"backdrop.fill", L"value") == L"acrylic");
    CHECK(l.ClearValues(set, {L"backdrop.fill"}) && told(set, L"backdrop.fill", L"value") == L"light");
    CHECK(l.SetValue(set, L"backdrop.fill", L"clear") && l.SetValue(set, L"backdrop.fill", L"light") && !Own(l, kThemeT, set).count(L"backdrop.fill"));
    // Copied components are drawn as they were, so the theme they are copied to has the material too.
    CHECK(l.CopyComponents({kThemeU}) == 1 && l.Edited(kThemeU).material == L"light");
    for (const auto &[id, o] : l.settings().themeOverrides)
        for (const auto &[name, i] : o.instances) CHECK(!i.values.count(skin::kThemeMaterial));
    // Kept and read again, undone, and taken back.
    CHECK(l.Save() && s.written.find(L"theme." + kThemeT + L".material = light\r\n") != std::wstring::npos);
    CHECK(l.Undo() && l.Undo() && l.Undo() && l.Undo() && l.Undo() && l.Undo() && !l.settings().OverridesFor(kThemeT).material);
    CHECK(l.Redo() && l.Edited(kThemeT).material == L"liquid");
    CHECK(l.SetMaterial(L"") && !l.settings().OverridesFor(kThemeT).material && l.Modifications(kThemeT) == before);

    // A theme that has one: none, set by the person, is kept as theirs.
    FakeStores own = Stores();
    own.store.themes[kThemeT] = "<theme format=\"4\" name=\"T\"><wallpaper ref=\"1111111111111111\" fit=\"fill\"/><material ref=\"clear\"/></theme>";
    app::Library m(own);
    CHECK(m.Open(kThemeT) && m.Edited(kThemeT).material == L"clear" && m.Modifications(kThemeT) == 0);
    CHECK(m.SetMaterial(L"") && m.settings().themeOverrides.at(kThemeT).material == L"" && m.Modifications(kThemeT) == 1 && m.Edited(kThemeT).material.empty());
    CHECK(m.SetMaterial(L"clear") && m.Modifications(kThemeT) == 0);
    // One whose material this version does not have is as one without, and keeps it.
    own.store.themes[kThemeT] = "<theme format=\"4\" name=\"T\"><wallpaper ref=\"1111111111111111\" fit=\"fill\"/><material ref=\"marble\"/></theme>";
    app::Library later(own);
    CHECK(later.Open(kThemeT) && later.SetMaterial(L"liquid") && later.Modifications(kThemeT) == 1);
    CHECK(later.SetMaterial(L"") && later.Modifications(kThemeT) == 0 && later.Edited(kThemeT).material == L"marble");
}

TEST(AppLibraryAppliesForgetsAndMovesThemes) {
    FakeStores s = Stores();
    app::Library l(s);
    CHECK(l.Current() == kThemeT);
    CHECK(!l.Apply(L"cccccccccccccccc", L""));
    CHECK(l.Apply(kThemeU, L"") && l.settings().theme == kThemeU);
    CHECK(l.SetGlobal(L"monitorMode", L"per-monitor"));
    CHECK(l.Apply(kThemeT, L"00000000000000aa") && l.settings().screens.at(L"00000000000000aa") == kThemeT);
    l.Open(kThemeT);
    CHECK(l.SetValue(L"clock", L"color", L"#FF0000"));
    l.Move(kThemeT, L"dddddddddddddddd");
    CHECK(l.settings().screens.at(L"00000000000000aa") == L"dddddddddddddddd");
    CHECK(l.settings().themeOverrides.count(L"dddddddddddddddd") && !l.settings().themeOverrides.count(kThemeT));
    l.Forget(L"dddddddddddddddd");
    CHECK(l.settings().screens.empty() && l.settings().themeOverrides.empty());
    CHECK(l.Apply(kThemeT, L"all") && l.settings().theme == kThemeT);
}

TEST(AppLibrarySharedSettings) {
    FakeStores s = Stores();
    app::Library l(s);
    const unsigned before = l.Revision(kThemeU);
    CHECK(l.SetGlobal(L"clock.hours", L"12") && l.settings().clock.hours == ClockHours::H12);
    CHECK(l.Revision(kThemeU) > before);  // every theme's pictures change
    CHECK(!l.SetGlobal(L"clock.hours", L"13"));
    CHECK(l.SetGlobal(L"clock.language", L"ja-JP") && !l.SetGlobal(L"clock.language", L"xx-XX"));
    CHECK(l.SetGlobal(L"audio.volume", L"35") && l.settings().audio.volume == 35);
    CHECK(!l.SetGlobal(L"audio.volume", L"150"));
    CHECK(l.SetGlobal(L"components", L"false") && !l.settings().components);
    CHECK(!l.SetGlobal(L"components", L"maybe"));
    CHECK(!l.SetGlobal(L"screen.00000000000000aa", L"cccccccccccccccc"));
    CHECK(!l.SetGlobal(L"theme", kThemeU));  // not one of the shared settings
    // How scenes are drawn: each value as settings.ini writes it, anything else refused.
    CHECK(l.SetGlobal(L"render.quality", L"highest") && l.settings().render.quality == RenderQuality::Highest);
    CHECK(!l.SetGlobal(L"render.quality", L"ultra"));
    CHECK(l.SetGlobal(L"render.fps", L"display") && l.settings().render.fps == kFpsDisplay);
    CHECK(l.SetGlobal(L"render.fpsBattery", L"24") && l.settings().render.fpsOnBattery == 24);
    CHECK(l.SetGlobal(L"render.fpsSaver", L"still") && l.settings().render.fpsOnSaver == kFpsStill);
    CHECK(!l.SetGlobal(L"render.fps", L"10") && !l.SetGlobal(L"render.fps", L"fast"));
    CHECK(l.SetGlobal(L"render.videoMemory", L"1024") && l.settings().render.videoMemory == 1024);
    CHECK(l.SetGlobal(L"render.videoMemory", L"auto") && l.settings().render.videoMemory == 0);
    CHECK(!l.SetGlobal(L"render.videoMemory", L"64"));
    CHECK(l.SetGlobal(L"render.particles", L"40") && l.settings().render.particles == 40);
    CHECK(!l.SetGlobal(L"render.particles", L"5"));
    // The graphics card: `auto` or a card's ids, even one this computer does not have.
    CHECK(l.SetGlobal(L"render.gpu", L"10DE:2C02:16F11458") && l.settings().render.gpu == L"10de:2c02:16f11458");
    CHECK(!l.SetGlobal(L"render.gpu", L"NVIDIA GeForce RTX 5080") && l.settings().render.gpu == L"10de:2c02:16f11458");
    CHECK(l.SetGlobal(L"render.gpu", L"auto") && l.settings().render.gpu.empty());
    json::Writer library;
    library.BeginObject();
    l.WriteLibrary(library);
    library.EndObject();
    json::Value v;
    CHECK(json::Parse(library.text(), &v));
    const json::Value &render = v[L"settings"][L"render"];
    CHECK(render[L"quality"].Str() == L"highest" && render[L"fps"].Str() == L"display" && render[L"fpsBattery"].Str() == L"24");
    CHECK(render[L"fpsSaver"].Str() == L"still" && render[L"videoMemory"].Num() == 0 && render[L"particles"].Num() == 40);
    CHECK(render[L"gpu"].Str() == L"auto");
    CHECK(l.Save() && s.writes == 1);
    CHECK(s.written.find(L"clock_hours = 12") != std::wstring::npos);
    CHECK(s.written.find(L"audio_volume = 35") != std::wstring::npos);
    CHECK(s.written.find(L"render_quality = highest\r\nrender_fps = display\r\nrender_fps_battery = 24\r\n") != std::wstring::npos);
}

TEST(AppLibraryFindsWhatOnlyOneThemeUses) {
    FakeStores s = Stores();
    s.store.themes[L"eeeeeeeeeeeeeeee"] = "<theme format=\"1\" name=\"V\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                                          "<component id=\"b\" ref=\"0a7b0a7b0a7b0a7b\"/></theme>";
    app::Library l(s);
    std::vector<std::wstring> wallpapers, components;
    l.OnlyUsedBy(kThemeT, &wallpapers, &components);
    CHECK(wallpapers == std::vector<std::wstring>{kWallpaperX} && components.empty());
    wallpapers.clear();
    l.OnlyUsedBy(L"eeeeeeeeeeeeeeee", &wallpapers, &components);
    CHECK(wallpapers.empty());  // theme U shows it too
    CHECK(components == std::vector<std::wstring>{kBattery});
}

// The page plays a video wallpaper itself, from the file it is told: a video's own, an HDR video's SDR copy where
// this machine made one, and none for what it can only show as a picture. A page that is told of a file that is
// not there finds that its video does not play.
TEST(AppLibraryNamesTheFileThePagePlaysOfAVideo) {
    FakeStores s = Stores();
    // What the library's list and the open theme say of theme T's wallpaper.
    const auto said = [&](std::wstring *listed, std::wstring *opened) {
        app::Library l(s);
        if (!l.Open(kThemeT)) return false;
        json::Writer library, open;
        library.BeginObject();
        l.WriteLibrary(library);
        library.EndObject();
        l.WriteOpen(open);
        json::Value lib, o;
        if (!json::Parse(library.text(), &lib) || !json::Parse(open.text(), &o)) return false;
        *opened = o[L"wallpaper"][L"video"].Str();
        *listed = L"not listed";
        for (size_t i = 0; i < lib[L"themes"].size(); ++i)
            if (lib[L"themes"][i][L"id"].Str() == kThemeT) *listed = lib[L"themes"][i][L"wallpaperVideo"].Str();
        return true;
    };
    std::wstring listed, opened;
    // A picture.
    CHECK(said(&listed, &opened) && listed.empty() && opened.empty());
    // A video: its video.mp4.
    WallpaperInfo &w = s.store.wallpapers[kWallpaperX];
    w.kind = WallpaperKind::Video;
    w.videoPath = L"C:\\library\\wallpapers\\1111111111111111\\video.mp4";
    CHECK(said(&listed, &opened) && listed == L"video.mp4" && opened == L"video.mp4");
    // An HDR video is kept as hdr.mp4, which no browser is given: the SDR copy this machine made of it.
    w.hdr = L"pq";
    w.videoPath.clear();
    w.hdrVideoPath = L"C:\\library\\wallpapers\\1111111111111111\\hdr.mp4";
    w.fallbackPath = L"C:\\library\\wallpapers\\1111111111111111\\fallback.mp4";
    w.stillPath = w.imagePath = L"C:\\library\\wallpapers\\1111111111111111\\still.bmp";
    CHECK(said(&listed, &opened) && listed == L"fallback.mp4" && opened == L"fallback.mp4");
    // Without that copy the page has its still alone.
    w.fallbackPath.clear();
    CHECK(said(&listed, &opened) && listed.empty() && opened.empty());
    app::Library l(s);
    CHECK(l.PageVideo(kDefaultWallpaper).empty() && l.PageVideo(kNoWallpaper).empty() && l.PageVideo(L"9999999999999999").empty());
}

TEST(AppLibraryKeepsComponentsInstalledOnTheirOwn) {
    // Theme V's theme.xml names the battery: it came with V, and goes with V.
    FakeStores s = Stores();
    s.store.themes[L"eeeeeeeeeeeeeeee"] = "<theme format=\"1\" name=\"V\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                                          "<component id=\"b\" ref=\"0a7b0a7b0a7b0a7b\"/></theme>";
    app::Library l(s);
    CHECK(l.BroughtBy(kBattery) == L"eeeeeeeeeeeeeeee" && l.BroughtBy(kClockComponent).empty());
    CHECK(l.ComponentUsers(kBattery) == std::vector<std::wstring>{L"eeeeeeeeeeeeeeee"});
    // Added to theme T from the component library, T not open: no step to undo there, and deleting T
    // never takes it, as T's theme.xml does not name it.
    CHECK(!l.AddInstanceTo(kThemeT, kBattery).empty() && !l.AddInstanceTo(L"ffffffffffffffff", kBattery).size());
    CHECK(l.Edited(kThemeT).components.size() == 2 && l.ComponentUsers(kBattery).size() == 2);
    std::vector<std::wstring> wallpapers, components;
    l.OnlyUsedBy(kThemeT, &wallpapers, &components);
    CHECK(components.empty());
    // T shows it too, so V keeps it while T does; without T's, V would take it.
    l.OnlyUsedBy(L"eeeeeeeeeeeeeeee", &wallpapers, &components);
    CHECK(components.empty());
    l.Forget(kThemeT);
    l.OnlyUsedBy(L"eeeeeeeeeeeeeeee", &wallpapers, &components);
    CHECK(components == std::vector<std::wstring>{kBattery});
    // Installed on its own, it stays when the theme that names it goes, and settings.ini keeps that.
    CHECK(l.MarkStandalone(kBattery) && !l.MarkStandalone(kBattery) && !l.MarkStandalone(kClockComponent));
    components.clear();
    l.OnlyUsedBy(L"eeeeeeeeeeeeeeee", &wallpapers, &components);
    CHECK(components.empty() && l.BroughtBy(kBattery).empty());
    CHECK(l.Save() && s.written.find(L"\r\nstandalone_components = " + kBattery + L"\r\n") != std::wstring::npos);
    // The page is told where each component came from and which themes show it.
    json::Writer w;
    w.BeginObject();
    l.WriteLibrary(w);
    w.EndObject();
    json::Value v;
    CHECK(json::Parse(w.text(), &v));
    bool seen = false;
    for (const json::Value &c : v[L"components"].Items())
        if (c[L"id"].Str() == kBattery) {
            seen = true;
            CHECK(c[L"source"].Str() == L"standalone" && c[L"users"].size() == 1 && c[L"capabilities"].size() == 0);
        } else {
            // The built-in clock, which the built-in theme shows.
            CHECK(c[L"source"].Str() == L"builtin" && c[L"users"].size() >= 1);
        }
    CHECK(seen);
    CHECK(l.ForgetComponent(kBattery) && !l.ForgetComponent(kBattery) && l.settings().standaloneComponents.empty());
}

// The components a plugin brought to the library (plugin.h components/) go when it does, with its
// theme or without one, but not those a theme uses.
TEST(AppLibraryTakesAPluginsComponentsWithIt) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"plugin-components-" + RandomHex(6) + L".xml";
    const std::string hash(64, '0');
    auto file = [&](const char *name) { return std::string("<file path=\"") + name + "\" bytes=\"1\" sha256=\"" + hash + "\"/>"; };
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<plugin id=\"1111111111111111\" version=\"1.0.0\" contract=\"1\">"
        "<name lang=\"en\" text=\"P\"/><scene width=\"3840\" height=\"2160\" still=\"still.png\" thumb=\"thumb.png\"/>"
        "<engine arch=\"" + ToUtf8(plugin::Architecture()) + "\" exe=\"engine/engine.exe\"/><timing prepare_after_desktop_ms=\"15000\"/>"
        "<files>" + file("engine/engine.exe") + file("still.png") + file("thumb.png") + file("components/topbar.alcomp") +
        file("components/clock.alcomp") + file("components/gone.alcomp") + file("assets/face.otf") + "</files></plugin>";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD n = 0;
    CHECK(WriteFile(h, xml.data(), (DWORD)xml.size(), &n, nullptr) && n == xml.size());
    CloseHandle(h);
    struct Remove {
        std::wstring path;
        ~Remove() { DeleteFileW(path.c_str()); }
    } remove{path};

    // Theme T is plugin X's. X brought the top bar and a clock, both installed and the library's own;
    // components/gone.alcomp it lists is not installed. Theme V uses X's clock.
    FakeStores s = Stores();
    auto &x = s.store.wallpapers[kWallpaperX];
    x.kind = WallpaperKind::Plugin;
    x.pluginPath = path;
    x.pluginVersion = L"1.0.0";
    const std::wstring bar = PluginComponentId(kWallpaperX, L"topbar"), clock = PluginComponentId(kWallpaperX, L"clock");
    s.store.components[bar] = s.store.components[kBattery];
    s.store.components[clock] = s.store.components[kBattery];
    s.store.themes[L"eeeeeeeeeeeeeeee"] = "<theme format=\"1\" name=\"V\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                                          "<component id=\"c\" ref=\"" + ToUtf8(clock) + "\"/></theme>";
    app::Library l(s);
    CHECK(l.MarkStandalone(bar) && l.MarkStandalone(clock));

    // The component library page lists both as installed with X, by X's name, although they are on the
    // list of those installed on their own; the battery X did not bring is not.
    {
        json::Writer w;
        w.BeginObject();
        l.WriteLibrary(w);
        w.EndObject();
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        int brought = 0;
        for (const json::Value &c : v[L"components"].Items()) {
            const std::wstring id = c[L"id"].Str();
            if (id == bar || id == clock) {
                ++brought;
                CHECK(c[L"source"].Str() == L"plugin" && c[L"origin"].Str() == l.WallpaperName(kWallpaperX));
            } else {
                CHECK(c[L"source"].Str() != L"plugin");
            }
        }
        CHECK(brought == 2 && !l.WallpaperName(kWallpaperX).empty());
    }

    // Deleting T uninstalls X, which takes its top bar; the clock stays for V.
    std::vector<std::wstring> wallpapers, components;
    l.OnlyUsedBy(kThemeT, &wallpapers, &components);
    CHECK(wallpapers == std::vector<std::wstring>{kWallpaperX});
    CHECK(components == std::vector<std::wstring>{bar});
    // Removed without a theme, likewise.
    CHECK(l.PluginComponentsUnused(kWallpaperX) == std::vector<std::wstring>{bar});
    // Added to theme U from the library, the top bar stays too.
    CHECK(!l.AddInstanceTo(kThemeU, bar).empty());
    components.clear();
    l.OnlyUsedBy(kThemeT, &wallpapers, &components);
    CHECK(components.empty() && l.PluginComponentsUnused(kWallpaperX).empty());
    // A wallpaper that is no plugin brought nothing.
    CHECK(l.PluginComponentsUnused(kWallpaperY).empty());
}

TEST(AppLibraryBindsEachPluginToItsOneTheme) {
    // Theme T is wallpaper X's, and X is a plugin: T is that plugin's theme.
    FakeStores s = Stores();
    s.store.wallpapers[kWallpaperX].kind = WallpaperKind::Plugin;
    s.store.wallpapers[kWallpaperX].pluginVersion = L"1.0.0";
    app::Library l(s);
    CHECK(l.PluginOf(kThemeT) == kWallpaperX && l.PluginOf(kThemeU).empty() && l.PluginOf(L"default").empty());
    CHECK(l.IsPlugin(kWallpaperX) && !l.IsPlugin(kWallpaperY) && !l.IsPlugin(kNoWallpaper));
    // Its wallpaper stays the plugin.
    CHECK(l.Open(kThemeT));
    CHECK(!l.SetWallpaper(kWallpaperY) && !l.SetWallpaper(kNoWallpaper) && l.Edited(kThemeT).wallpaper == kWallpaperX);
    // No other theme takes the plugin.
    CHECK(l.Open(kThemeU));
    CHECK(!l.SetWallpaper(kWallpaperX) && l.Edited(kThemeU).wallpaper == kWallpaperY);
    CHECK(l.SetWallpaper(kNoWallpaper));
    // Deleting the theme uninstalls the plugin, which no other theme names.
    std::vector<std::wstring> wallpapers, components;
    l.OnlyUsedBy(kThemeT, &wallpapers, &components);
    CHECK(wallpapers == std::vector<std::wstring>{kWallpaperX});
    // The page is told which theme is a plugin's, and the plugin is not among the wallpapers offered.
    json::Writer w;
    w.BeginObject();
    l.WriteLibrary(w);
    w.EndObject();
    json::Value v;
    CHECK(json::Parse(w.text(), &v));
    bool tPlugin = false, uPlugin = true, offered = false;
    for (const json::Value &t : v[L"themes"].Items()) {
        if (t[L"id"].Str() == kThemeT) tPlugin = t[L"plugin"].Bool();
        if (t[L"id"].Str() == kThemeU) uPlugin = t[L"plugin"].Bool();
    }
    for (const json::Value &wp : v[L"wallpapers"].Items())
        if (wp[L"id"].Str() == kWallpaperX) offered = true;
    CHECK(tPlugin && !uPlugin && !offered);
}

// The settings page's list of plugins: what each says of itself, the theme bound to it, how its
// program last ended when that was this version, and the switch that keeps its program from running.
TEST(AppLibraryListsAndTurnsOffPlugins) {
    FakeStores s = Stores();
    WallpaperInfo &x = s.store.wallpapers[kWallpaperX];
    x.kind = WallpaperKind::Plugin;
    x.pluginVersion = L"1.1.0";
    x.importedAt = L"2026-11-28T09:30:00";
    x.bytes = 12345;
    s.runs[kWallpaperX] = {L"1.1.0", L"2026-11-28T10:00:00", L"exited", 1, L"the engine exited, code 5"};
    // A plugin turned off before, and another no longer installed.
    s.settings += L"disabled_plugins = " + kWallpaperX + L",cccccccccccccccc\r\n";
    app::Library l(s);
    using List = std::vector<std::wstring>;
    CHECK(l.settings().disabledPlugins == (List{kWallpaperX, L"cccccccccccccccc"}));
    // The one no longer installed is dropped, once.
    CHECK(l.DropRemovedPlugins() && !l.DropRemovedPlugins() && l.settings().disabledPlugins == List{kWallpaperX});
    const auto listed = [&]() {
        json::Writer w;
        w.BeginObject();
        l.WriteLibrary(w);
        w.EndObject();
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        CHECK(v[L"plugins"].size() == 1);
        return v[L"plugins"][0];
    };
    json::Value p = listed();
    CHECK(p[L"id"].Str() == kWallpaperX && p[L"version"].Str() == L"1.1.0" && p[L"installed"].Str() == L"2026-11-28T09:30:00");
    CHECK(p[L"bytes"].Num() == 12345 && p[L"author"].Str().empty() && p[L"disabled"].Bool());
    CHECK(p[L"themes"].size() == 1 && p[L"themes"][0].Str() == kThemeT);
    CHECK(p[L"run"][L"how"].Str() == L"exited" && p[L"run"][L"failures"].Num() == 1 && p[L"run"][L"what"].Str() == L"the engine exited, code 5");
    // Turned on and off again; only an installed plugin, and only true or false.
    CHECK(l.SetGlobal(L"plugin." + kWallpaperX, L"true") && l.settings().disabledPlugins.empty() && !listed()[L"disabled"].Bool());
    CHECK(!l.SetGlobal(L"plugin." + kWallpaperY, L"false") && !l.SetGlobal(L"plugin.cccccccccccccccc", L"false"));
    CHECK(!l.SetGlobal(L"plugin." + kWallpaperX, L"off"));
    CHECK(l.SetGlobal(L"plugin." + kWallpaperX, L"false") && l.SetGlobal(L"plugin." + kWallpaperX, L"false"));
    CHECK(l.settings().disabledPlugins == List{kWallpaperX});
    CHECK(l.Save() && s.written.find(L"\r\ndisabled_plugins = " + kWallpaperX + L"\r\n") != std::wstring::npos);
    // A run of another version says nothing of this one.
    s.runs[kWallpaperX].version = L"1.0.0";
    CHECK(listed()[L"run"].IsNull());
}

// The theme page says so once a plugin's program is no longer started, and offers another try; before
// that, with the plugin turned off, or of another version's runs, it says nothing.
TEST(AppLibraryTellsAPluginThatWasStopped) {
    FakeStores s = Stores();
    WallpaperInfo &x = s.store.wallpapers[kWallpaperX];
    x.kind = WallpaperKind::Plugin;
    x.pluginVersion = L"2.1.0";
    s.runs[kWallpaperX] = {L"2.1.0", L"2026-12-06T21:00:23", L"stalled", 2, L"no new frame for 5 s"};
    app::Library l(s);
    l.Open(kThemeT);
    const auto health = [&] {
        json::Writer w;
        l.WriteOpen(w);
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        return v[L"wallpaper"][L"health"];
    };
    CHECK(health().IsNull());
    s.runs[kWallpaperX].failures = 3;
    CHECK(health()[L"stopped"].Bool() && health()[L"failures"].Num() == 3 && health()[L"when"].Str() == L"2026-12-06T21:00:23" &&
          health()[L"why"].Str() == L"no new frame for 5 s");
    CHECK(l.SetGlobal(L"plugin." + kWallpaperX, L"false") && health().IsNull());
    CHECK(l.SetGlobal(L"plugin." + kWallpaperX, L"true") && !health().IsNull());
    s.runs[kWallpaperX].version = L"2.0.0";
    CHECK(health().IsNull());
}

TEST(AppLibraryDescribesTheOpenTheme) {
    FakeStores s = Stores();
    app::Library l(s);
    l.Open(kThemeT);
    CHECK(l.SetValue(L"clock", L"p1.anchor", L"top"));
    json::Writer w;
    l.WriteOpen(w);
    json::Value v;
    CHECK(json::Parse(w.text(), &v));
    CHECK(v[L"id"].Str() == kThemeT && v[L"name"].Str() == L"T" && v[L"canUndo"].Bool());
    CHECK(v[L"wallpaper"][L"kind"].Str() == L"image" && v[L"room"].Num() == (double)theme::kMaxInstances - 1);
    const json::Value &clock = v[L"instances"][0];
    CHECK(clock[L"label"].Str() == L"时钟" && clock[L"base"].Bool() && clock[L"panels"].Num() == 1);
    bool positionFolded = false, colorFolded = true;
    for (const json::Value &setting : clock[L"settings"].Items()) {
        if (setting[L"id"].Str() == L"position") positionFolded = setting[L"folded"].Bool();
        if (setting[L"id"].Str() == L"color") colorFolded = setting[L"folded"].Bool();
    }
    CHECK(positionFolded && !colorFolded);
    const json::Value &panel = clock[L"parts"][0];
    CHECK(panel[L"key"].Str() == L"p1" && panel[L"modified"].Bool());
    CHECK(panel[L"adjustments"][0][L"key"].Str() == L"p1.anchor" && panel[L"adjustments"][0][L"value"].Str() == L"top");
    CHECK(panel[L"adjustments"][0][L"options"].size() == 9);

    json::Writer library;
    library.BeginObject();
    l.WriteLibrary(library);
    library.EndObject();
    CHECK(json::Parse(library.text(), &v));
    CHECK(v[L"current"].Str() == kThemeT && v[L"themes"].size() == 3);
    CHECK(v[L"themes"][1][L"modifications"].Num() == 1 && v[L"themes"][1][L"summary"].Str() == L"时钟");
    CHECK(v[L"wallpapers"][0][L"id"].Str() == L"default" && v[L"wallpapers"][3][L"id"].Str() == L"none");
}

namespace {

// The open theme as the page is told it, and one of its instances, setting or part by id or key.
json::Value Opened(const app::Library &l) {
    json::Writer w;
    l.WriteOpen(w);
    json::Value v;
    CHECK(json::Parse(w.text(), &v));
    return v;
}
const json::Value *ById(const json::Value &list, const wchar_t *member, const std::wstring &id) {
    for (const json::Value &item : list.Items())
        if (item[member].Str() == id) return &item;
    return nullptr;
}
// The adjustment `key` among an instance's parts, or nothing when the parts do not offer it.
const json::Value *Offered(const json::Value &instance, const std::wstring &key) {
    for (const json::Value &part : instance[L"parts"].Items())
        if (const json::Value *a = ById(part[L"adjustments"], L"key", key)) return a;
    return nullptr;
}

}  // namespace

// A format 2 setting written in an option of a choice is told to the page with the choice it shows
// under and the option it shows for; one in a switch with no option; the choice itself under nothing.
// The built-in text and stacked clock components write theirs so.
TEST(AppLibraryTellsThePageTheOptionASettingShowsFor) {
    FakeStores s = Stores();
    std::string text, stacked;
    CHECK(BuiltInSource(L"text", &text) && BuiltInSource(L"clock_stacked", &stacked));
    s.store.components[L"0a1a0a1a0a1a0a1a"] = text;
    s.store.components[L"0b1b0b1b0b1b0b1b"] = stacked;
    s.store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                              "<component id=\"words\" ref=\"0a1a0a1a0a1a0a1a\"/><component id=\"time\" ref=\"0b1b0b1b0b1b0b1b\"/></theme>";
    app::Library l(s);
    l.Open(kThemeU);
    json::Value v = Opened(l);
    const json::Value *words = ById(v[L"instances"], L"id", L"words"), *time = ById(v[L"instances"], L"id", L"time");
    CHECK(words && time);
    if (!words || !time) return;
    auto setting = [](const json::Value &instance, const wchar_t *id) { return ById(instance[L"settings"], L"id", id); };
    auto under = [&](const json::Value &instance, const wchar_t *id, const wchar_t *parent, const wchar_t *option) {
        const json::Value *s = setting(instance, id);
        return s && (*s)[L"parent"].Str() == parent && (*s)[L"whileOption"].Str() == option && !(*s)[L"whileOff"].Bool();
    };
    CHECK(under(*words, L"stroke", L"look", L"outline"));
    CHECK(under(*words, L"gradient", L"look", L"gradient") && under(*words, L"gradient_direction", L"look", L"gradient"));
    CHECK(under(*words, L"layout.speed", L"layout.overflow", L"marquee") && under(*words, L"layout.leading", L"layout.overflow", L"wrap"));
    CHECK(setting(*words, L"layout.speed") && (*setting(*words, L"layout.speed"))[L"groupId"].Str() == L"layout");
    CHECK(setting(*words, L"look") && (*setting(*words, L"look"))[L"parent"].IsNull() && (*setting(*words, L"look"))[L"whileOption"].IsNull());
    CHECK(setting(*words, L"plate_strength") && (*setting(*words, L"plate_strength"))[L"parent"].Str() == L"plate" &&
          (*setting(*words, L"plate_strength"))[L"whileOption"].IsNull());
    CHECK(under(*time, L"gradient", L"look", L"gradient") && under(*time, L"gradient_direction", L"look", L"gradient"));
    // The outline's width serves two of the clock's styles, so it is under nothing.
    CHECK(setting(*time, L"stroke") && (*setting(*time, L"stroke"))[L"parent"].IsNull());
}

// The clock's backdrop switch is a switch with a slider for how strong the backdrop is, which shows
// while the switch is on and starts at the switch's own value; the backdrop's opacity is not offered
// again among the parts. Turning the switch clears the slider's value, and undo brings it back.
TEST(AppLibraryFoldsAStrengthIntoItsSwitch) {
    FakeStores s = Stores();
    app::Library l(s);
    l.Open(kThemeT);
    json::Value v = Opened(l);
    const json::Value *shade = ById(v[L"instances"][0][L"settings"], L"id", L"shade");
    CHECK(shade && (*shade)[L"value"].Str() == L"on");
    const json::Value &strength = (*shade)[L"strength"];
    CHECK(strength[L"key"].Str() == L"p1.b.opacity" && strength[L"when"].Str() == L"on");
    CHECK(strength[L"label"].Str() == L"浓度" && strength[L"control"].Str() == L"slider");
    CHECK(app::SameValue(strength[L"value"].Str(), L"0.22") && !strength[L"modified"].Bool());
    CHECK(strength[L"min"].Num() == 0 && strength[L"max"].Num() == 1);
    CHECK(!Offered(v[L"instances"][0], L"p1.b.opacity") && Offered(v[L"instances"][0], L"p1.b.color"));

    CHECK(l.SetValue(L"clock", L"p1.b.opacity", L"0.5", 3));
    v = Opened(l);
    const json::Value &moved = (*ById(v[L"instances"][0][L"settings"], L"id", L"shade"))[L"strength"];
    CHECK(app::SameValue(moved[L"value"].Str(), L"0.5") && moved[L"modified"].Bool());
    CHECK(app::SameValue(moved[L"own"].Str(), L"0.22"));
    CHECK(!Offered(v[L"instances"][0], L"p1.b.opacity"));
    // Back to the switch's own value is no override.
    CHECK(l.SetValue(L"clock", L"p1.b.opacity", L"0.22", 3));
    CHECK(Own(l, kThemeT, L"clock").empty());
    CHECK(l.SetValue(L"clock", L"p1.b.opacity", L"0.6", 4));

    CHECK(l.SetValue(L"clock", L"shade", L"off"));
    CHECK(!Own(l, kThemeT, L"clock").count(L"p1.b.opacity") && Own(l, kThemeT, L"clock").at(L"shade") == L"off");
    CHECK(app::SameValue((*ById(Opened(l)[L"instances"][0][L"settings"], L"id", L"shade"))[L"strength"][L"value"].Str(), L"0"));
    CHECK(l.Undo());
    CHECK(Own(l, kThemeT, L"clock").at(L"p1.b.opacity") == L"0.6" && !Own(l, kThemeT, L"clock").count(L"shade"));
    // Putting the switch's row back puts back both.
    CHECK(l.SetValue(L"clock", L"shade", L"off") && l.SetValue(L"clock", L"p1.b.opacity", L"0.4"));
    CHECK(Own(l, kThemeT, L"clock").size() == 2);
    CHECK(l.ClearValues(L"clock", {L"shade", L"p1.b.opacity"}));
    CHECK(Own(l, kThemeT, L"clock").empty());
}

// A component of someone's own: only a strength switch's value and what a switch shows or hides
// leave the parts. A switch that sets the weight of several texts, or one value to two levels
// neither of which is 0, leaves them where they are; turning the switch clears them.
TEST(AppLibraryKeepsWhatSwitchesFeedAmongTheParts) {
    const std::wstring kOwn = L"0c0c0c0c0c0c0c0c";
    FakeStores s = Stores();
    s.store.components[kOwn] =
        "<component format=\"1\" name=\"Own\"><settings>"
        "<toggle id=\"bold\" label=\"B\" default=\"on\" on=\"700\" off=\"400\"/>"
        "<toggle id=\"dim\" label=\"D\" default=\"on\" on=\"0.5\" off=\"0\"/>"
        "<toggle id=\"fade\" label=\"F\" default=\"on\" on=\"1\" off=\"0.5\"/>"
        "<toggle id=\"date\" label=\"E\" default=\"on\" on=\"true\" off=\"false\"/>"
        "</settings><panel anchor=\"top-right\" size=\"4\">"
        "<line><text value=\"{time}\" weight=\"$bold\" opacity=\"$fade\"/>"
        "<text value=\"{date}\" weight=\"$bold\" show=\"$date\"/></line>"
        "<shadow opacity=\"$dim\"/></panel></component>";
    app::Library l(s);
    l.Open(kThemeT);
    const std::wstring id = l.AddInstance(kOwn);
    CHECK(!id.empty());
    json::Value v = Opened(l);
    const json::Value *own = ById(v[L"instances"], L"id", id);
    CHECK(own != nullptr);
    CHECK(Offered(*own, L"p1.l1.t1.weight") && Offered(*own, L"p1.l1.t2.weight"));
    CHECK(Offered(*own, L"p1.l1.t1.opacity"));
    CHECK(!Offered(*own, L"p1.l1.t2.show") && !Offered(*own, L"p1.s1.opacity") && Offered(*own, L"p1.s1.blur"));
    const json::Value &settings = (*own)[L"settings"];
    const json::Value &dim = (*ById(settings, L"id", L"dim"))[L"strength"];
    CHECK(dim[L"key"].Str() == L"p1.s1.opacity" && dim[L"label"].Str() == L"浓度" && dim[L"when"].Str() == L"on");
    for (const wchar_t *plain : {L"bold", L"fade", L"date"}) CHECK((*ById(settings, L"id", plain))[L"strength"].IsNull());
    CHECK((*ById(settings, L"id", L"date"))[L"content"].Bool());

    CHECK(l.SetValue(id, L"p1.l1.t2.weight", L"300"));
    CHECK(l.SetValue(id, L"bold", L"off"));
    CHECK(!Own(l, kThemeT, id).count(L"p1.l1.t2.weight"));
    // Shown by hand against its switch, a part stays among the parts until it is put back.
    CHECK(l.SetValue(id, L"p1.l1.t2.show", L"false"));
    CHECK(Offered(*ById(Opened(l)[L"instances"], L"id", id), L"p1.l1.t2.show"));
}

// Changing the component's colour does not mark each text's colour as changed: putting a text's
// colour back would leave it as it is. Changing where the panel is placed does mark the panel's
// position, which puts that setting back too.
TEST(AppLibraryMarksChangedOnlyWhatCanBePutBack) {
    FakeStores s = Stores();
    app::Library l(s);
    l.Open(kThemeT);
    CHECK(l.SetValue(L"clock", L"color", L"#FFD27A"));
    json::Value v = Opened(l);
    const json::Value &clock = v[L"instances"][0];
    CHECK(Offered(clock, L"p1.l1.t1.color") && !(*Offered(clock, L"p1.l1.t1.color"))[L"modified"].Bool());
    CHECK((*Offered(clock, L"p1.l1.t1.color"))[L"value"].Str() == L"#FFD27A");
    for (const json::Value &part : clock[L"parts"].Items()) CHECK(!part[L"modified"].Bool());
    CHECK((*ById(clock[L"settings"], L"id", L"color"))[L"modified"].Bool());

    CHECK(l.SetValue(L"clock", L"position", L"top-left"));
    v = Opened(l);
    CHECK((*Offered(v[L"instances"][0], L"p1.anchor"))[L"modified"].Bool());
    CHECK(l.ClearValues(L"clock", {L"p1.anchor"}));
    CHECK(Own(l, kThemeT, L"clock").size() == 1 && Own(l, kThemeT, L"clock").count(L"color"));
}

// A value set by hand comes with what it would be otherwise, and is taken away when it is set to that: how the page
// puts a tilt or a turn back and the offsets that keep the middle in place with it, in one step.
TEST(AppLibrarySaysWhatAChangedValueWouldBeOtherwise) {
    const std::wstring kTilted = L"0c7c0c7c0c7c0c7d";
    FakeStores s = Stores();
    s.store.components[kTilted] = "<meta format=\"2\" name=\"Tilted\"/>\n<div rotate-y=\"20\"><p>x</p></div>\n";
    s.store.themes[kThemeU] = "<theme format=\"2\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                              "<component id=\"a\" ref=\"0c7c0c7c0c7c0c7d\"/>"
                              "<component id=\"b\" ref=\"0c7c0c7c0c7c0c7d\"><set key=\"p1.rotate-y\" value=\"-30\"/></component></theme>";
    app::Library l(s);
    l.Open(kThemeU);
    json::Value v = Opened(l);
    CHECK((*Offered(v[L"instances"][0], L"p1.rotate-y"))[L"own"].IsNull());
    for (const wchar_t *id : {L"a", L"b"}) CHECK(l.SetValue(id, L"p1.rotate-y", L"55"));
    v = Opened(l);
    const json::Value &a = *Offered(v[L"instances"][0], L"p1.rotate-y"), &b = *Offered(v[L"instances"][1], L"p1.rotate-y");
    CHECK(app::SameValue(a[L"value"].Str(), L"55") && app::SameValue(a[L"own"].Str(), L"20"));
    CHECK(app::SameValue(b[L"value"].Str(), L"55") && app::SameValue(b[L"own"].Str(), L"-30"));
    CHECK(l.SetValue(L"a", L"p1.rotate-y", a[L"own"].Str()) && l.SetValue(L"b", L"p1.rotate-y", b[L"own"].Str()));
    CHECK(Own(l, kThemeU, L"a").empty() && Own(l, kThemeU, L"b").empty());
}

// A setting that feeds one attribute and nothing else is all there is to that value: the spectrum's
// width, style, direction, bands, colours, gradient, flow, sensitivity and smoothing are offered with
// their settings and not again on the spectrum's part page. The setting shows the value in effect,
// takes what either of them takes (the part's wider ranges), writes the value itself where only it
// takes what is asked or where the theme sets it, and its reset puts back both. Placing settings and
// switches are as before.
TEST(AppLibraryOffersASettingInPlaceOfTheOneValueItFeeds) {
    const std::wstring kSpectrum = L"0c7c0c7c0c7c0c7c";
    FakeStores s = Stores();
    s.store.components[kSpectrum] = ToUtf8(kFormat1Spectrum);
    s.store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                              "<component id=\"bars\" ref=\"0c7c0c7c0c7c0c7c\"><set key=\"p1.l1.a1.bands\" value=\"32\"/></component></theme>";
    app::Library l(s);
    l.Open(kThemeU);
    json::Value v = Opened(l);
    const json::Value *bars = ById(v[L"instances"], L"id", L"bars");
    CHECK(bars != nullptr);
    if (!bars) return;
    const json::Value &settings = (*bars)[L"settings"];
    const std::pair<const wchar_t *, const wchar_t *> standFor[] = {
        {L"width", L"p1.l1.a1.length"}, {L"mode", L"p1.l1.a1.mode"},   {L"direction", L"p1.l1.a1.direction"},
        {L"bands", L"p1.l1.a1.bands"},  {L"colors", L"p1.l1.a1.colors"}, {L"gradient", L"p1.l1.a1.gradient"},
        {L"flow", L"p1.l1.a1.flow"},    {L"sensitivity", L"p1.l1.a1.sensitivity"}, {L"smoothing", L"p1.l1.a1.smoothing"}};
    for (const auto &[id, key] : standFor) {
        const json::Value *setting = ById(settings, L"id", id);
        CHECK(setting && (*setting)[L"adjusts"].Str() == key && !Offered(*bars, key));
    }
    // The spectrum's part keeps what no setting stands for.
    CHECK(Offered(*bars, L"p1.l1.a1.gap") && Offered(*bars, L"p1.l1.a1.height"));
    // Placing and switches as before.
    CHECK((*ById(settings, L"id", L"size"))[L"folded"].Bool() && (*ById(settings, L"id", L"size"))[L"adjusts"].IsNull());
    CHECK(!(*ById(settings, L"id", L"hide"))[L"strength"].IsNull() && (*ById(settings, L"id", L"hide"))[L"adjusts"].IsNull());
    // The wider of the two ranges, so that nothing the part offered goes out of reach.
    const json::Value &width = *ById(settings, L"id", L"width");
    CHECK(width[L"min"].Num() == 1 && width[L"max"].Num() == 80 && width[L"value"].Str() == L"13" && !width[L"modified"].Bool());
    // The theme's own value is the one in effect, and writing goes to it, which wins over the setting.
    const json::Value &bands = *ById(settings, L"id", L"bands");
    CHECK(bands[L"min"].Num() == 4 && bands[L"value"].Str() == L"32" && !bands[L"modified"].Bool());
    CHECK(l.SetValue(L"bars", L"bands", L"64"));
    CHECK(Set(l, kThemeU, L"bars", L"p1.l1.a1.bands") == L"64" && !Own(l, kThemeU, L"bars").count(L"bands"));
    CHECK((*ById((*ById(Opened(l)[L"instances"], L"id", L"bars"))[L"settings"], L"id", L"bands"))[L"value"].Str() == L"64");

    // Set on the part before (or by an older version), the value in effect shows with the setting.
    CHECK(l.SetValue(L"bars", L"p1.l1.a1.length", L"20"));
    const json::Value shown = *ById((*ById(Opened(l)[L"instances"], L"id", L"bars"))[L"settings"], L"id", L"width");
    CHECK(shown[L"value"].Str() == L"20" && shown[L"modified"].Bool());
    // Writing the setting puts the part's value back.
    CHECK(l.SetValue(L"bars", L"width", L"15"));
    CHECK(Set(l, kThemeU, L"bars", L"width") == L"15" && !Own(l, kThemeU, L"bars").count(L"p1.l1.a1.length"));
    // A width only the part takes goes to the part.
    CHECK(l.SetValue(L"bars", L"width", L"1.5"));
    CHECK(Set(l, kThemeU, L"bars", L"p1.l1.a1.length") == L"1.5" && Set(l, kThemeU, L"bars", L"width") == L"15");
    CHECK((*ById((*ById(Opened(l)[L"instances"], L"id", L"bars"))[L"settings"], L"id", L"width"))[L"value"].Str() == L"1.5");
    CHECK(!l.SetValue(L"bars", L"width", L"abc"));  // neither takes it
    // The setting's reset puts back both.
    CHECK(l.ClearValues(L"bars", {L"width", L"p1.l1.a1.length"}));
    CHECK(!Own(l, kThemeU, L"bars").count(L"width") && !Own(l, kThemeU, L"bars").count(L"p1.l1.a1.length"));

    // Someone's own component: the same rule. A colour that feeds two texts stays as it was, and so
    // do those texts' colours on their pages.
    const std::wstring kOwn = L"0d0d0d0d0d0d0d0d";
    s.store.components[kOwn] =
        "<component format=\"1\" name=\"Own\"><settings>"
        "<color id=\"tint\" label=\"T\" default=\"#FFFFFF\"/>"
        "<number id=\"fade\" label=\"F\" default=\"0.6\" min=\"0.2\" max=\"1\" step=\"0.1\"/>"
        "</settings><panel anchor=\"top\" size=\"4\">"
        "<line><text value=\"{time}\" color=\"$tint\"/><text value=\"{date}\" color=\"$tint\" opacity=\"$fade\"/></line>"
        "</panel></component>";
    app::Library own(s);
    own.Open(kThemeT);
    const std::wstring id = own.AddInstance(kOwn);
    CHECK(!id.empty());
    v = Opened(own);
    const json::Value *mine = ById(v[L"instances"], L"id", id);
    CHECK(mine != nullptr);
    if (!mine) return;
    const json::Value &fade = *ById((*mine)[L"settings"], L"id", L"fade");
    CHECK(fade[L"adjusts"].Str() == L"p1.l1.t2.opacity" && !Offered(*mine, L"p1.l1.t2.opacity") && fade[L"min"].Num() == 0);
    CHECK((*ById((*mine)[L"settings"], L"id", L"tint"))[L"adjusts"].IsNull());
    CHECK(Offered(*mine, L"p1.l1.t1.color") && Offered(*mine, L"p1.l1.t2.color"));
    CHECK(own.SetValue(id, L"fade", L"0.1") && Set(own, kThemeT, id, L"p1.l1.t2.opacity") == L"0.1");
}

// A placement of the built-in spectrum that 1.0 set under its format 1 keys -- in the theme's own
// file and in settings.ini -- shows those values under its keys now. Setting one takes its old key
// away, and putting it back leaves nothing of it behind.
TEST(AppLibraryMovesTheSpectrumsOldKeys) {
    FakeStores s = Stores();
    s.store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                              "<component id=\"bars\" ref=\"spectrum\"><set key=\"p1.l1.a1.gap\" value=\"0.5\"/></component></theme>";
    s.settings += L"theme." + kThemeU + L".bars.p1.s1.opacity = 0.6\r\ntheme." + kThemeU + L".bars.p1.l1.a1.bass = middle\r\n";
    app::Library l(s);
    l.Open(kThemeU);
    auto setting = [&](const std::wstring &id) {
        const json::Value v = Opened(l);
        const json::Value *bars = ById(v[L"instances"], L"id", L"bars");
        const json::Value *st = bars ? ById((*bars)[L"settings"], L"id", id) : nullptr;
        return st ? (*st)[L"value"].Str() + ((*st)[L"modified"].Bool() ? L" modified" : L"") : std::wstring(L"?");
    };
    CHECK(setting(L"spectrum.gap") == L"0.5");  // the theme's own, read under its key now
    CHECK(setting(L"shadow.opacity") == L"0.6 modified" && setting(L"spectrum.bass") == L"middle modified");
    CHECK(theme::Edited(l.Own(kThemeU), l.settings().OverridesFor(kThemeU)).Find(L"bars")->sets.count(L"spectrum.gap"));
    // Set under its key now, the value's old key goes.
    CHECK(l.SetValue(L"bars", L"shadow.opacity", L"0.4", 0));
    CHECK(Set(l, kThemeU, L"bars", L"shadow.opacity") == L"0.4" && Set(l, kThemeU, L"bars", L"p1.s1.opacity").empty());
    // Set back to the default, nothing stays: the old key does not come back in its place.
    CHECK(l.SetValue(L"bars", L"spectrum.bass", L"left", 0));
    CHECK(Set(l, kThemeU, L"bars", L"spectrum.bass").empty() && Set(l, kThemeU, L"bars", L"p1.l1.a1.bass").empty());
    CHECK(setting(L"spectrum.bass") == L"left");
    // Put back, the person's values are gone, old keys too.
    CHECK(l.ClearValues(L"bars", {L"shadow.opacity"}, 0));
    CHECK(Own(l, kThemeU, L"bars").empty() && setting(L"shadow.opacity") == L"0.25");
}

// The clock's values as 1.0 kept them, for the built-in theme's clock in settings.ini: shown under the
// keys they are now, gone with them when set or put back, so that put back the clock is as it comes.
TEST(AppLibraryMovesTheClocksOldKeys) {
    FakeStores s = Stores();
    for (const wchar_t *line : {L"position = top-left", L"size = 12", L"shade = on", L"p1.b.opacity = 0.5", L"p1.s1.color = #102030",
                                L"p1.l1.t2.hang = false", L"p1.l2.gap = 0.35", L"p1.l2.t1.color = #FFD27F", L"p1.enter = rise"})
        s.settings += std::wstring(L"theme.default.clock.") + line + L"\r\n";
    app::Library l(s);
    l.Open(kDefaultTheme);
    const json::Value v = Opened(l);
    auto setting = [&](const std::wstring &id) {
        const json::Value page = Opened(l);
        const json::Value *clock = ById(page[L"instances"], L"id", L"clock");
        const json::Value *st = clock ? ById((*clock)[L"settings"], L"id", id) : nullptr;
        return st ? (*st)[L"value"].Str() + ((*st)[L"modified"].Bool() ? L" modified" : L"") : std::wstring(L"?");
    };
    CHECK(setting(L"shade_strength") == L"0.5 modified" && setting(L"shadow.color") == L"#102030 modified");
    CHECK(setting(L"ampm.hang") == L"false modified" && setting(L"date.gap") == L"0.35 modified");
    CHECK(setting(L"date.color") == L"#FFD27F modified" && setting(L"animation.effect") == L"rise modified");
    // The built-in theme's own shade is off and its shadow indigo; the person's are shown over them.
    CHECK(setting(L"shade") == L"on modified");
    const theme::Theme e = l.Edited(kDefaultTheme);
    const theme::Instance *clock = e.Find(L"clock");
    CHECK(clock && clock->sets.count(L"p1.anchor") && clock->sets.at(L"p1.anchor") == L"top-left" && clock->sets.count(L"p1.size"));
    CHECK(clock && !clock->sets.count(L"position") && !clock->sets.count(L"p1.b.opacity") && !clock->sets.count(L"p1.l2.gap"));
    // Set under its key now, the old one goes.
    CHECK(l.SetValue(L"clock", L"date.gap", L"0.3", 0));
    CHECK(Set(l, kDefaultTheme, L"clock", L"date.gap") == L"0.3" && Set(l, kDefaultTheme, L"clock", L"p1.l2.gap").empty());
    // Put back, all of it goes, old keys too: the clock is as the built-in theme has it.
    std::vector<std::wstring> keys;
    for (const json::Value &st : (*ById(v[L"instances"], L"id", L"clock"))[L"settings"].Items()) keys.push_back(st[L"id"].Str());
    keys.push_back(L"p1.anchor");
    keys.push_back(L"p1.size");
    CHECK(l.ClearValues(L"clock", keys, 0));
    CHECK(Own(l, kDefaultTheme, L"clock").empty());
    CHECK(setting(L"shade") == L"off" && setting(L"shadow.color") == L"#34285F");
}

TEST(AppLibraryRemembersTheRecentThemes) {
    FakeStores s = Stores();
    app::Library l(s);
    using List = std::vector<std::wstring>;
    // A settings.ini from before the list: the theme in use is offered all the same, and stays
    // on the list when another takes its place.
    CHECK(l.Recent(5) == List{kThemeT});
    CHECK(l.Apply(kThemeU, L"") && l.settings().recent == (List{kThemeU, kThemeT}));
    CHECK(l.Apply(kDefaultTheme, L"") && l.Apply(kThemeU, L""));
    CHECK(l.settings().recent == (List{kThemeU, kDefaultTheme, kThemeT}));
    CHECK(l.Recent(2) == (List{kThemeU, kDefaultTheme}) && l.Recent(10).size() == 3);
    // Renamed, a theme keeps its place; removed, it leaves the list.
    l.Move(kThemeT, L"dddddddddddddddd");
    CHECK(l.settings().recent.back() == L"dddddddddddddddd");
    CHECK(l.Recent(10) == (List{kThemeU, kDefaultTheme}));  // not installed under that id here
    l.Forget(L"dddddddddddddddd");
    CHECK(l.settings().recent == (List{kThemeU, kDefaultTheme}));
    CHECK(l.Save() && s.written.find(L"\r\nrecent = " + kThemeU + L",default\r\n") != std::wstring::npos);
    // Choosing a theme for one display in per-monitor mode counts too.
    CHECK(l.SetGlobal(L"monitorMode", L"per-monitor"));
    CHECK(l.SetGlobal(L"screen.00000000000000aa", kThemeT) && l.settings().recent.front() == kThemeT);
    // The menu's size, and whether it is shown at all.
    CHECK(l.SetGlobal(L"trayRecent", L"3") && l.settings().trayRecent == 3);
    CHECK(!l.SetGlobal(L"trayRecent", L"0") && !l.SetGlobal(L"trayRecent", L"11") && !l.SetGlobal(L"trayRecent", L"2.5"));
    CHECK(l.SetGlobal(L"tray", L"false") && !l.settings().tray);
}

TEST(AppLibraryRemembersTheFavourites) {
    FakeStores s = Stores();
    app::Library l(s);
    using List = std::vector<std::wstring>;
    CHECK(l.settings().favorites.empty());
    // Marked in turn, each once; only installed themes, and only true or false.
    CHECK(l.SetGlobal(L"favorite." + kThemeU, L"true") && l.SetGlobal(L"favorite." + kThemeT, L"true"));
    CHECK(l.SetGlobal(L"favorite." + kThemeU, L"true") && l.settings().favorites == (List{kThemeU, kThemeT}));
    CHECK(!l.SetGlobal(L"favorite.eeeeeeeeeeeeeeee", L"true") && !l.SetGlobal(L"favorite." + kThemeT, L"yes"));
    CHECK(l.SetGlobal(L"favorite." + kThemeU, L"false") && l.settings().favorites == List{kThemeT});
    // A theme no longer installed can still be unmarked.
    CHECK(l.SetGlobal(L"favorite.eeeeeeeeeeeeeeee", L"false"));
    CHECK(l.Save() && s.written.find(L"\r\nfavorites = " + kThemeT + L"\r\n") != std::wstring::npos);
    // The page is told the installed ones.
    json::Writer w;
    w.BeginObject();
    l.WriteLibrary(w);
    w.EndObject();
    json::Value v;
    CHECK(json::Parse(w.text(), &v));
    CHECK(v[L"settings"][L"favorites"].size() == 1 && v[L"settings"][L"favorites"][0].Str() == kThemeT);
    // Renamed, a theme stays a favourite; removed, it is one no longer.
    l.Move(kThemeT, L"dddddddddddddddd");
    CHECK(l.settings().favorites == List{L"dddddddddddddddd"});
    l.Forget(L"dddddddddddddddd");
    CHECK(l.settings().favorites.empty());
}

// The themes as the page is given them, in the order the person arranged them in.
TEST(AppLibraryListsTheThemesAsArranged) {
    FakeStores s = Stores();
    app::Library l(s);
    using List = std::vector<std::wstring>;
    const auto listed = [&] {
        json::Writer w;
        w.BeginObject();
        l.WriteLibrary(w);
        w.EndObject();
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        List ids;
        for (const json::Value &t : v[L"themes"].Items()) ids.push_back(t[L"id"].Str());
        return ids;
    };
    List found;
    for (const ThemeEntry &e : l.themes()) found.push_back(e.id);
    CHECK(found.size() >= 3 && listed() == found);
    const List back(found.rbegin(), found.rend());
    const auto text = [](const List &ids) {
        std::wstring joined;
        for (const std::wstring &id : ids) joined += (joined.empty() ? L"" : L",") + id;
        return joined;
    };
    CHECK(l.SetGlobal(L"themeOrder", text(back)) && l.settings().themeOrder == back && listed() == back);
    CHECK(l.Save() && s.written.find(L"\r\ntheme_order = " + text(back) + L"\r\n") != std::wstring::npos);
    // One gone by now is passed over, one named twice has its first place, and one not named comes last.
    CHECK(l.SetGlobal(L"themeOrder", L"eeeeeeeeeeeeeeee," + back[0] + L"," + back[1] + L"," + back[0]));
    CHECK(l.settings().themeOrder == (List{back[0], back[1]}));
    List rest{back[0], back[1]};
    for (const std::wstring &id : found)
        if (id != back[0] && id != back[1]) rest.push_back(id);
    CHECK(listed() == rest);
    CHECK(!l.SetGlobal(L"themeOrder", L"") && !l.SetGlobal(L"themeOrder", L"eeeeeeeeeeeeeeee") && listed() == rest);
    // Renamed, a theme keeps its place; removed, it has none.
    CHECK(l.SetGlobal(L"themeOrder", kThemeU + L"," + kThemeT));
    l.Move(kThemeU, L"dddddddddddddddd");
    CHECK(l.settings().themeOrder == (List{L"dddddddddddddddd", kThemeT}));
    l.Forget(L"dddddddddddddddd");
    CHECK(l.settings().themeOrder == List{kThemeT});
}

TEST(AppLibraryKeepsTheThemeList) {
    FakeStores s = Stores();
    using List = std::vector<std::wstring>;
    s.settings = L"theme = " + kThemeT + L"\r\nrotation = true\r\nrotation_themes = " + kThemeT + L"," + kThemeU + L"\r\n";
    // The logon screen has moved on to U: that is the theme in use.
    s.rotationState.themes = {kThemeT, kThemeU};
    s.rotationState.current = kThemeU;
    s.rotationState.chosen = kThemeT;
    app::Library l(s);
    CHECK(l.Current() == kThemeU && l.Recent(5).front() == kThemeU);
    // The list as the page sets it: installed themes only, each once.
    CHECK(!l.SetGlobal(L"rotation.themes", kThemeT + L",cccccccccccccccc"));
    CHECK(!l.SetGlobal(L"rotation.themes", kThemeT + L"," + kThemeT));
    CHECK(l.SetGlobal(L"rotation.themes", kThemeU + L",default," + kThemeT) && l.settings().rotationThemes == (List{kThemeU, L"default", kThemeT}));
    CHECK(l.SetGlobal(L"rotation.minutes", L"15") && !l.SetGlobal(L"rotation.minutes", L"4") && !l.SetGlobal(L"rotation.minutes", L"7.5"));
    CHECK(l.SetGlobal(L"rotation.trigger", L"lock") && l.SetGlobal(L"rotation.order", L"shuffle") && !l.SetGlobal(L"rotation.order", L"random"));
    // The theme chosen last, chosen again after the list moved on from it: shown at once, and
    // settings.ini counts the choice for the logon screen.
    app::Library k(s);
    CHECK(k.Apply(kThemeT, L"") && k.settings().rotation && k.Current() == kThemeT && k.settings().themeChosen == 1);
    // A listed theme chosen by hand: the list goes on from it.
    CHECK(l.Apply(kDefaultTheme, L"") && l.settings().rotation && l.Current() == kDefaultTheme);
    // Switched off: the theme it had got to stays.
    app::Library m(s);
    CHECK(m.SetGlobal(L"rotation.on", L"false") && !m.settings().rotation && m.settings().theme == kThemeU && m.Current() == kThemeU);
    // A theme the list does not hold, chosen by hand: the list stops.
    app::Library n(s);
    CHECK(n.SetGlobal(L"rotation.themes", kThemeU) && n.Apply(kThemeT, L"") && !n.settings().rotation && n.Current() == kThemeT);
    // Stopped, a theme the list holds starts it again from that theme, once it has two to move through.
    CHECK(n.Apply(kThemeU, L"") && !n.settings().rotation && n.Current() == kThemeU);
    CHECK(n.SetGlobal(L"rotation.themes", kThemeU + L",default") && n.Apply(kThemeT, L"") && !n.settings().rotation);
    CHECK(n.Apply(L"default", L"") && n.settings().rotation && n.Current() == kDefaultTheme);
    // Started again while a theme the list does not hold is in use, the list takes over at once.
    CHECK(n.Apply(kThemeT, L"") && !n.settings().rotation);
    CHECK(n.SetGlobal(L"rotation.on", L"true") && n.settings().rotation && n.settings().theme == kThemeU && n.Current() == kThemeU);
    // Renamed and removed themes follow.
    app::Library o(s);
    o.Move(kThemeU, L"dddddddddddddddd");
    CHECK(o.settings().rotationThemes == (List{kThemeT, L"dddddddddddddddd"}));
    o.Forget(kThemeT);
    CHECK(o.settings().rotationThemes == (List{L"dddddddddddddddd"}));
    // What the page is told.
    json::Writer w;
    w.BeginObject();
    l.WriteLibrary(w);
    w.EndObject();
    const std::wstring text = w.text();
    CHECK(text.find(L"\"current\":\"default\"") != std::wstring::npos);
    CHECK(text.find(L"\"rotation\":{\"on\":true,\"trigger\":\"lock\",\"minutes\":15,\"order\":\"shuffle\"") != std::wstring::npos);
}

TEST(AppLibraryKeepsTheRotationsPeriods) {
    FakeStores s = Stores();
    using List = std::vector<std::wstring>;
    s.settings = L"theme = " + kThemeT + L"\r\nrotation = true\r\nrotation_themes = " + kThemeT + L"\r\n";
    app::Library l(s);
    // Added with a time and no themes; the page counts periods from 1, as settings.ini does.
    CHECK(l.SetGlobal(L"rotation.period.add", L"18:00-06:00") && l.settings().rotationPeriods.size() == 1);
    CHECK(!l.SetGlobal(L"rotation.period.add", L"25:00-06:00") && l.settings().rotationPeriods.size() == 1);
    CHECK(l.settings().rotationPeriods[0].themes.empty() && l.settings().rotationPeriods[0].trigger == RotationTrigger::Start);
    CHECK(l.SetGlobal(L"rotation.period.1.themes", kThemeU + L",default") &&
          l.settings().rotationPeriods[0].themes == (List{kThemeU, L"default"}));
    CHECK(!l.SetGlobal(L"rotation.period.1.themes", L"cccccccccccccccc") && !l.SetGlobal(L"rotation.period.1.themes", kThemeU + L"," + kThemeU));
    CHECK(l.SetGlobal(L"rotation.period.1.days", L"fri,sat") && l.settings().rotationPeriods[0].days == (1 << 4 | 1 << 5));
    CHECK(!l.SetGlobal(L"rotation.period.1.days", L""));
    CHECK(l.SetGlobal(L"rotation.period.1.trigger", L"interval") && l.SetGlobal(L"rotation.period.1.minutes", L"60") &&
          l.SetGlobal(L"rotation.period.1.order", L"shuffle") && !l.SetGlobal(L"rotation.period.1.minutes", L"4"));
    CHECK(l.SetGlobal(L"rotation.period.1.time", L"19:30-07:00") && l.settings().rotationPeriods[0].start == 19 * 60 + 30);
    CHECK(!l.SetGlobal(L"rotation.period.2.time", L"08:00-09:00") && !l.SetGlobal(L"rotation.period.0.time", L"08:00-09:00"));
    // Moved to the front: listed first, it holds where periods overlap.
    CHECK(l.SetGlobal(L"rotation.period.add", L"08:00-12:00") && l.SetGlobal(L"rotation.period.2.move", L"1"));
    CHECK(l.settings().rotationPeriods[0].start == 8 * 60 && l.settings().rotationPeriods[1].start == 19 * 60 + 30);
    CHECK(!l.SetGlobal(L"rotation.period.1.move", L"3"));
    // A period's theme chosen by hand keeps the rotation on.
    CHECK(l.Apply(kThemeU, L"") && l.settings().rotation);
    // The periods switched off are kept; on again, they are in force once more.
    CHECK(l.SetGlobal(L"rotation.periods", L"false") && !l.settings().rotationPeriodsOn && l.settings().rotationPeriods.size() == 2);
    {
        json::Writer w;
        w.BeginObject();
        l.WriteLibrary(w);
        w.EndObject();
        CHECK(w.text().find(L"\"periodsOn\":false") != std::wstring::npos && w.text().find(L"\"active\":0") != std::wstring::npos);
    }
    CHECK(!l.SetGlobal(L"rotation.periods", L"maybe") && l.SetGlobal(L"rotation.periods", L"true") && l.settings().rotationPeriodsOn);
    // Written as settings.ini keeps it, and told to the page.
    const Settings back = ParseSettings(SerializeSettings(l.settings()));
    CHECK(back.rotationPeriods == l.settings().rotationPeriods);
    json::Writer w;
    w.BeginObject();
    l.WriteLibrary(w);
    w.EndObject();
    CHECK(w.text().find(L"\"periods\":[{\"start\":\"08:00\",\"end\":\"12:00\",\"days\":127,\"themes\":[],\"trigger\":\"start\"") !=
          std::wstring::npos);
    CHECK(w.text().find(L"\"active\":") != std::wstring::npos && w.text().find(L"\"change\":{\"at\":") != std::wstring::npos);
    // Renamed and removed themes follow; a removed period takes its place with it.
    l.Move(kThemeU, L"dddddddddddddddd");
    CHECK(l.settings().rotationPeriods[1].themes == (List{L"dddddddddddddddd", L"default"}));
    l.Forget(L"dddddddddddddddd");
    CHECK(l.settings().rotationPeriods[1].themes == (List{L"default"}));
    CHECK(l.SetGlobal(L"rotation.period.1.remove", L"") && l.settings().rotationPeriods.size() == 1 &&
          l.settings().rotationPeriods[0].start == 19 * 60 + 30);
}

TEST(AppTrayMenuMarksWhatTheLogonScreenShows) {
    FakeStores s = Stores();
    s.settings = L"theme = " + kThemeT + L"\r\ntray_recent = 2\r\nrecent = " + kThemeU + L",default," + kThemeT + L"\r\n";
    app::Library one(s);
    MonitorInfo a, b;
    a.key = L"00000000000000aa";
    a.primary = true;
    a.rect = {0, 0, 1920, 1080};
    b.key = L"00000000000000bb";
    b.rect = {1920, 0, 3200, 1024};
    // The theme in use is offered even when it is not among the newest.
    app::TrayMenu m = app::MenuFor(one, {a, b});
    CHECK(m.displays.empty() && m.themes.size() == 2);
    CHECK(m.themes[0].id == kThemeT && m.themes[0].name == L"T" && m.themes[0].checked && m.themes[0].monitor.empty());
    CHECK(m.themes[1].id == kThemeU && !m.themes[1].checked);
    CHECK(app::ShowingNow(one, {a, b}) == L"T");

    // Per-monitor mode: a submenu for each display, each marking its own theme.
    s.settings += L"monitor_mode = per-monitor\r\nscreen.00000000000000aa = " + kThemeU + L"\r\n";
    app::Library each(s);
    m = app::MenuFor(each, {a, b});
    CHECK(m.themes.empty() && m.displays.size() == 2);
    CHECK(m.displays[0].label == L"显示器 1（主显示器）" && m.displays[1].label == L"显示器 2（主显示器右侧）");
    CHECK(m.displays[0].themes.size() == 2 && m.displays[0].themes[0].id == kThemeU && m.displays[0].themes[0].checked &&
          m.displays[0].themes[0].monitor == a.key);
    CHECK(m.displays[1].themes[1].id == kThemeT && m.displays[1].themes[1].checked && m.displays[1].themes[1].monitor == b.key);
    CHECK(app::ShowingNow(each, {a, b}) == L"每个屏幕单独设置主题");
    // With one display left, one list, and the choice goes on that display.
    m = app::MenuFor(each, {a});
    CHECK(m.displays.empty() && m.themes[0].id == kThemeU && m.themes[0].checked && m.themes[0].monitor == a.key);
    CHECK(app::ShowingNow(each, {a}) == L"U");
}

// Displays are told apart by the name Windows has for them, and by where each is beside the main one,
// which tells two of the same model apart.
TEST(AppTellsDisplaysApartByNameAndPlace) {
    auto display = [](const wchar_t *key, RECT rect, bool primary, const wchar_t *name = L"", const wchar_t *device = L"") {
        MonitorInfo m;
        m.key = key;
        m.rect = rect;
        m.primary = primary;
        m.name = name;
        m.gdiName = device;
        return m;
    };
    const std::vector<MonitorInfo> all{
        display(L"main", {0, 0, 1920, 1080}, true, L"DELL U2720Q", L"\\\\.\\DISPLAY2"),
        display(L"left", {-1280, 56, 0, 1080}, false, L"DELL U2720Q", L"\\\\.\\DISPLAY1"),
        display(L"above", {0, -1080, 1920, 0}, false, L"", L"\\\\.\\DISPLAY3"),
        display(L"below", {200, 1080, 1800, 2000}, false),
        // Off the corner, as far across as down in the main display's widths and heights: beside it.
        display(L"corner", {1920, 1080, 3840, 2160}, false),
        // Off the corner but further down than across: below it.
        display(L"low", {1000, 1200, 2920, 2280}, false)};
    const app::Place places[] = {app::Place::Main, app::Place::Left, app::Place::Above, app::Place::Below, app::Place::Right, app::Place::Below};
    for (size_t i = 0; i < all.size(); ++i) CHECK(app::PlaceOf(all[i], all) == places[i]);
    CHECK(std::wstring(app::PlaceName(app::Place::Left)) == L"left" && std::wstring(app::PlaceName(app::Place::Main)) == L"main");
    // Its own name; else Windows' number for it; else its place in the list.
    CHECK(app::DisplayName(all[0], 0) == L"DELL U2720Q");
    CHECK(app::DisplayName(all[2], 2) == L"显示器 3" && app::DisplayName(all[3], 3) == L"显示器 4");
    CHECK(app::DisplayLabel(all[1], all, 1) == L"DELL U2720Q（主显示器左侧）");
    // With none marked as the main one, the first is.
    std::vector<MonitorInfo> unmarked = all;
    for (MonitorInfo &m : unmarked) m.primary = false;
    CHECK(app::PlaceOf(unmarked[0], unmarked) == app::Place::Main && app::PlaceOf(unmarked[1], unmarked) == app::Place::Left);
}

// A lock screen picture another program put in place of the theme's is set back at once; only a
// program that keeps doing it is answered more slowly (app/src/lockcontest.h).
TEST(AppSetsTheLockScreenPictureBackAtOnceUnlessItIsFought) {
    using app::lockscreen::Contest;
    Contest c;
    // Once after each unlock, as Wallpaper Engine's lock screen override does: always at once.
    for (ULONGLONG t = 0; t < 10 * 60000; t += 15000) {
        CHECK(c.Allowed(t));
        c.SetBack(t);
    }
    // Every second: the first few at once, then once every half minute.
    Contest fought;
    ULONGLONG t = 0, last = 0;
    int at = 0;
    for (; t < 30000; t += 1000)
        if (fought.Allowed(t)) {
            fought.SetBack(t);
            last = t;
            ++at;
        }
    CHECK(at == (int)Contest::kMost);
    CHECK(!fought.Allowed(last + Contest::kSpanMs / 2 - 1));
    CHECK(fought.Allowed(last + Contest::kSpanMs / 2));
    // Still fought: the pace stays slow.
    fought.SetBack(last + Contest::kSpanMs / 2);
    CHECK(!fought.Allowed(last + Contest::kSpanMs / 2 + 1000));
    // A new picture of the theme's own starts afresh.
    fought.Reset();
    CHECK(fought.Allowed(last + Contest::kSpanMs / 2 + 1000));
    // Left alone for a minute, it is answered at once again.
    Contest calm;
    for (ULONGLONG s = 0; s < 5000; s += 1000) calm.SetBack(s);
    CHECK(!calm.Allowed(5000));
    CHECK(calm.Allowed(4000 + Contest::kSpanMs));
}

// settings.ini there but not read -- larger than it may be, held by another program -- is never written
// over with the defaults that stood in for it: saving is refused and the edit undone, until it is read.
TEST(AppRefusesToSaveSettingsItCouldNotRead) {
    FakeStores s = Stores();
    s.unreadable = true;
    app::Library l(s);
    CHECK(!l.settingsRead() && l.settings().theme == L"default");
    CHECK(l.Open(kThemeT) && l.SetValue(L"clock", L"p1.anchor", L"top") && l.CanUndo());
    CHECK(!l.Save() && l.refusal() == app::Library::Refusal::Unreadable && s.writes == 0);
    // Undone, and no step left that would bring it back.
    CHECK(l.settings().OverridesFor(kThemeT).instances.empty() && !l.CanUndo() && !l.CanRedo());
    CHECK(l.Apply(kThemeU, L"") && !l.Save() && l.settings().theme == L"default" && s.writes == 0);
    // Readable again: read before anything is saved, and saved as before.
    s.unreadable = false;
    l.RereadSettings();
    CHECK(l.settingsRead() && l.settings().theme == kThemeT);
    CHECK(l.Apply(kThemeU, L"") && l.Save() && l.refusal() == app::Library::Refusal::None && s.writes == 1);
    CHECK(ParseSettings(s.written).theme == kThemeU);
}

// settings.ini read once and then not -- grown too large, held by another program -- still shows what it
// held: the theme on the logon screen and the recent themes are not the defaults that stood in for it.
TEST(AppShowsWhatSettingsHeldWhileTheyCannotBeRead) {
    FakeStores s = Stores();
    s.settings = L"theme = " + kThemeT + L"\r\ntheme_chosen = 4\r\nrecent = " + kThemeT + L"," + kThemeU + L"\r\n";
    app::Library l(s);
    CHECK(l.settingsRead() && l.settings().theme == kThemeT);
    s.unreadable = true;
    ++s.stamp;
    CHECK(l.SettingsChanged());
    l.Reload();
    CHECK(!l.settingsRead() && l.settings().theme == kThemeT && l.settings().themeChosen == 4);
    CHECK(l.settings().recent == (std::vector<std::wstring>{kThemeT, kThemeU}));
    // Still not saved over, and what it held comes back after the refused change.
    CHECK(l.Apply(kThemeU, L"") && !l.Save() && l.refusal() == app::Library::Refusal::Unreadable && s.writes == 0);
    CHECK(l.settings().theme == kThemeT);
}

// Nor is it written past kMaxSettingsBytes, which nothing would read: the edit that would take it there
// is undone; one that takes it back under is saved.
TEST(AppRefusesToSaveSettingsPastTheirLimit) {
    FakeStores s = Stores();
    // Values for themes not installed, as settings.ini may keep: a little over the limit in all.
    for (int t = 0; ToUtf8(SerializeSettings(ParseSettings(s.settings))).size() <= kMaxSettingsBytes; ++t)
        for (int k = 0; k < 64; ++k)
            s.settings += L"theme." + Format(L"%016x", t + 1) + L".clock.k" + std::to_wstring(k) + L" = " +
                          std::wstring(100, L'v') + L"\r\n";
    app::Library l(s);
    CHECK(l.settingsRead() && l.Open(kThemeT) && l.SetValue(L"clock", L"p1.anchor", L"top"));
    CHECK(!l.Save() && l.refusal() == app::Library::Refusal::TooLarge && s.writes == 0);
    CHECK(l.settings().OverridesFor(kThemeT).instances.empty() && !l.CanUndo());
    // The values of one of those themes forgotten, it fits again.
    l.Forget(Format(L"%016x", 1));
    CHECK(l.Save() && s.writes == 1 && ToUtf8(s.written).size() <= kMaxSettingsBytes);
}

// What another window, the icon in another session or the installer wrote is told by settings.ini's
// stamp, and read again before this library saves over it; its own writing is not taken for theirs.
TEST(AppReadsSettingsOthersWroteBeforeItSaves) {
    FakeStores s = Stores();
    app::Library l(s);
    CHECK(!l.SettingsChanged());
    CHECK(l.Apply(kThemeU, L"") && l.Save() && !l.SettingsChanged());
    // Another session's window puts theme T on the logon screen.
    s.settings = L"theme = " + kThemeT + L"\r\ntheme_chosen = 7\r\nrecent = " + kThemeT + L"\r\n";
    ++s.stamp;
    CHECK(l.SettingsChanged());
    l.Reload();
    CHECK(!l.SettingsChanged() && l.settings().theme == kThemeT && l.settings().themeChosen == 7);
    // What this one saves next keeps what that one chose.
    CHECK(l.Open(kThemeU) && l.SetValue(L"clock", L"p1.anchor", L"bottom-right") && l.Save());
    const Settings saved = ParseSettings(s.written);
    CHECK(saved.theme == kThemeT && saved.themeChosen == 7 && saved.recent == std::vector<std::wstring>{kThemeT});
    CHECK(Set(l, kThemeU, L"clock", L"p1.anchor") == L"bottom-right");
    // Read again alone, after a prompt: the open theme and its steps stay.
    s.settings = L"theme = " + kThemeU + L"\r\n";
    ++s.stamp;
    l.RereadSettings();
    CHECK(l.settings().theme == kThemeU && !l.SettingsChanged() && l.open() == kThemeU && l.CanUndo());
}

// The same on disk, in a sandbox: settings.ini larger than it may be, or held by another program, is
// not read and not written over; one rewritten by another program is told by its stamp.
TEST(AppLeavesSettingsOnDiskItCouldNotRead) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring box = std::wstring(temp) + L"settings-read-" + RandomHex(6);
    paths::UseSandbox(box + L"\\");
    struct Leave {
        std::wstring box;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(box);
        }
    } leave{box};
    CHECK(paths::CreateDirectories(paths::DataDir()));
    const std::wstring path = paths::SettingsPath();
    auto put = [&](const std::string &bytes) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wrote = 0;
        CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size());
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    };
    auto read = [&] {
        std::vector<uint8_t> bytes;
        CHECK(secure::ReadFileBytes(path, &bytes, 4 * kMaxSettingsBytes));
        return std::string(bytes.begin(), bytes.end());
    };
    Settings s;
    std::wstring why;
    CHECK(TryLoadSettings(false, &s) == SettingsFile::Missing);
    put("theme = default\r\n");
    CHECK(TryLoadSettings(false, &s) == SettingsFile::Read);

    // Larger than it may be: the defaults stand in, and the window and the icon save nothing.
    const std::string big = "theme = default\r\nrecent = default\r\n" + std::string(kMaxSettingsBytes, '\n');
    put(big);
    CHECK(TryLoadSettings(false, &s, &why) == SettingsFile::Unreadable && why.find(L"larger") != std::wstring::npos);
    {
        app::Library l(app::DiskStores());
        CHECK(!l.settingsRead() && l.Apply(L"default", L"") && !l.Save());
        CHECK(l.refusal() == app::Library::Refusal::Unreadable && read() == big);
    }

    // Held by another program past the retries.
    put("theme = default\r\n");
    HANDLE held = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    CHECK(TryLoadSettings(false, &s) == SettingsFile::Unreadable);
    if (held != INVALID_HANDLE_VALUE) CloseHandle(held);

    // Rewritten by another program, and by the window itself.
    app::Library l(app::DiskStores());
    CHECK(l.settingsRead() && !l.SettingsChanged());
    CHECK(l.Apply(L"default", L"") && l.Save() && !l.SettingsChanged() && read().find("recent = default") != std::string::npos);
    put("theme = default\r\ntheme_chosen = 9\r\n");
    CHECK(l.SettingsChanged());
    l.Reload();
    CHECK(!l.SettingsChanged() && l.settings().themeChosen == 9);
}

// A copy of a theme takes along what settings.ini alone keeps of its edits: its greeting, its
// wallpaper's values and whether the wallpaper takes clicks.
TEST(AppCopyOfAThemeKeepsWhatOnlySettingsHold) {
    FakeStores s = Stores();
    const std::wstring prefix = L"theme." + kThemeT + L".";
    s.settings += prefix + L"greeting = false\r\n" + prefix + L"greeting-volume = 0.5\r\n" + prefix +
                  L"wallpaper_interactive = true\r\n" + prefix + L"wallpaper.tint = #00ff00\r\n" + prefix +
                  L"clock.p1.anchor = top\r\n";
    app::Library l(s);
    const ThemeOverrides edits = l.settings().OverridesFor(kThemeT);
    const std::wstring copy = L"cccccccccccccccc";
    CHECK(l.CarrySettingsOnly(edits, copy) && l.Save());
    const ThemeOverrides got = ParseSettings(s.written).OverridesFor(copy);
    CHECK(got.greeting == false && got.greetingVolume == 0.5f && got.wallpaperInteractive == true);
    CHECK(got.wallpaperValues == (skin::Values{{L"tint", L"#00ff00"}}));
    // The rest is in the copy's theme.xml (Edited), not kept twice.
    CHECK(got.instances.empty() && !got.wallpaper);
    // A theme with none of them gives nothing.
    CHECK(!l.CarrySettingsOnly(l.settings().OverridesFor(kThemeU), L"dddddddddddddddd"));
}

// Values a component no longer takes -- kept under keys 1.0's built-in components had and theirs now do
// not, or out of their range now -- change nothing: they do not make it modified, and resetting it, with
// the keys the page clears, takes them away.
TEST(AppInstanceIsNotModifiedByValuesItNoLongerTakes) {
    FakeStores s = Stores();
    s.store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                              "<component id=\"clock\" ref=\"clock\"/></theme>";
    const std::wstring prefix = L"theme." + kThemeU + L".clock.";
    s.settings += prefix + L"p1.l1.t1.hang = true\r\n" + prefix + L"p1.l1.t1.size = 3\r\n";
    app::Library l(s);
    CHECK(l.Open(kThemeU));
    auto clock = [&] {
        const json::Value opened = Opened(l);
        const json::Value *found = ById(opened[L"instances"], L"id", L"clock");
        CHECK(found);
        return found ? *found : json::Value{};
    };
    json::Value c = clock();
    std::vector<std::wstring> stale;
    for (const json::Value &k : c[L"stale"].Items()) stale.push_back(k.Str());
    CHECK(!c[L"modified"].Bool() && stale == (std::vector<std::wstring>{L"p1.l1.t1.hang", L"time.size"}));
    // A value it takes makes it modified; the others are still apart.
    CHECK(l.SetValue(L"clock", L"color", L"#FF0000"));
    c = clock();
    CHECK(c[L"modified"].Bool() && c[L"stale"].size() == 2);
    // The page's reset: its settings and parts, and the stale keys, which go with their old ones.
    std::vector<std::wstring> keys = stale;
    for (const json::Value &st : c[L"settings"].Items()) keys.push_back(st[L"id"].Str());
    CHECK(l.ClearValues(L"clock", keys) && Own(l, kThemeU, L"clock").empty());
    c = clock();
    CHECK(!c[L"modified"].Bool() && c[L"stale"].size() == 0);
}
