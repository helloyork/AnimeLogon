// The overlay's plan of what each display shows, and how it reads still wallpapers.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/background.h"
#include "animelogon/bitmap.h"
#include "animelogon/clock.h"
#include "animelogon/components.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "layout.h"
#include "picture.h"
#include "plan.h"
#include "scenestills.h"
#include "soundloop.h"

using namespace animelogon;

namespace {

const std::wstring kVideoX = L"1111111111111111";
const std::wstring kVideoY = L"2222222222222222";
const std::wstring kImage = L"3333333333333333";
const std::string kImageText = "3333333333333333";
const std::wstring kThemeT = L"aaaaaaaaaaaaaaaa";  // the image, fit, the clock moved
const std::wstring kThemeU = L"bbbbbbbbbbbbbbbb";  // no wallpaper, no components
const std::wstring kThemeV = L"cccccccccccccccc";  // the video Y, two clocks

// The stores, in memory, counting how often a theme is loaded. Built-ins come from the real
// functions, which never touch the disk.
class FakeStore : public ThemeStore {
public:
    std::map<std::wstring, std::string> themes;
    std::map<std::wstring, WallpaperInfo> wallpapers;
    mutable int themeLoads = 0;

    bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *why) const override {
        ++themeLoads;
        if (id == kDefaultTheme) return ::animelogon::LoadTheme(id, t, why);
        const auto it = themes.find(id);
        if (it == themes.end()) return *why = L"no such theme", false;
        return theme::Parse(it->second, theme::Form::Installed, t, why);
    }
    bool LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *why) const override {
        if (id == kDefaultWallpaper) return ::animelogon::LoadWallpaper(id, info, why);
        const auto it = wallpapers.find(id);
        if (it == wallpapers.end()) return *why = L"no such wallpaper", false;
        *info = it->second;
        return true;
    }
    bool LoadComponent(const std::wstring &id, skin::Skin *component, std::wstring *why) const override {
        if (id == kClockComponent) return ::animelogon::LoadComponent(id, component, why);
        return *why = L"no such component", false;
    }
    // A plugin's queued room for a theme, by "<plugin id> <theme id>".
    std::map<std::wstring, long> rooms;
    bool PluginRoom(const std::wstring &pluginId, const std::wstring &themeId, long *revision) const override {
        const auto it = rooms.find(pluginId + L" " + themeId);
        if (it == rooms.end()) return false;
        *revision = it->second;
        return true;
    }
};

// What a planned component draws: a format 1 one's drawing, a format 2 one's placement as it is now.
skin::Resolved Drawn(const plan::Component &c) {
    if (!c.format2) return c.drawing;
    alc::Moment m;
    GetLocalTime(&m.local);
    m.format = StandardFormat(L"en-US");
    return c.format2->Render(m);
}

WallpaperInfo Video(const std::wstring &id, bool sound) {
    WallpaperInfo w;
    w.id = id;
    w.kind = WallpaperKind::Video;
    w.width = 1920;
    w.height = 1080;
    w.hasAudio = sound;
    w.videoPath = L"C:\\ProgramData\\AnimeLogon\\wallpapers\\" + id + L"\\video.mp4";
    if (sound) w.audioPath = L"C:\\ProgramData\\AnimeLogon\\wallpapers\\" + id + L"\\audio.wav";
    return w;
}

// The stores of a machine AnimeLogon was installed on: the bundled wallpaper is there.
FakeStore Store() {
    FakeStore store;
    store.wallpapers[kBundledWallpaper] = Video(kBundledWallpaper, false);
    store.wallpapers[kVideoX] = Video(kVideoX, true);
    store.wallpapers[kVideoY] = Video(kVideoY, false);
    WallpaperInfo image;
    image.id = kImage;
    image.kind = WallpaperKind::Image;
    image.width = 3840;
    image.height = 2160;
    image.imagePath = L"C:\\ProgramData\\AnimeLogon\\wallpapers\\" + kImage + L"\\image.bmp";
    store.wallpapers[kImage] = image;
    store.themes[kThemeT] = "<theme format=\"1\" name=\"T\"><wallpaper ref=\"" + kImageText +
                            "\" fit=\"fit\"/><component id=\"clock\" ref=\"clock\">"
                            "<set key=\"position\" value=\"bottom-left\"/></component></theme>";
    store.themes[kThemeU] = "<theme format=\"1\" name=\"U\"><wallpaper ref=\"none\" fit=\"stretch\"/></theme>";
    store.themes[kThemeV] = "<theme format=\"1\" name=\"V\"><wallpaper ref=\"2222222222222222\" fit=\"fill\"/>"
                            "<component id=\"clock\" ref=\"clock\"/>"
                            "<component id=\"corner\" ref=\"clock\"><set key=\"position\" value=\"bottom-right\"/>"
                            "<set key=\"size\" value=\"5\"/></component></theme>";
    return store;
}

MonitorInfo Monitor(const wchar_t *key, LONG left, LONG top, LONG right, LONG bottom, bool primary) {
    MonitorInfo m;
    m.key = key;
    m.rect = {left, top, right, bottom};
    m.primary = primary;
    return m;
}

// Two side by side, the primary on the left, and a third below them.
std::vector<MonitorInfo> Monitors(size_t n = 2) {
    std::vector<MonitorInfo> all = {Monitor(L"00000000000000aa", 0, 0, 1920, 1080, true),
                                    Monitor(L"00000000000000bb", 1920, 0, 3840, 1080, false),
                                    Monitor(L"00000000000000cc", 0, 1080, 2560, 2520, false)};
    all.resize(n);
    return all;
}

bool Same(const RECT &a, const RECT &b) { return EqualRect(&a, &b) != FALSE; }

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-test-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

bool WriteAll(const std::wstring &path, const std::vector<uint8_t> &bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = bytes.empty() || (WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size());
    CloseHandle(h);
    return ok;
}

uint32_t Big32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// The filtered rows of background::Render()'s PNG: its IDAT holds stored deflate blocks only.
std::vector<uint8_t> RenderRows() {
    const std::vector<uint8_t> png = background::Render();
    std::vector<uint8_t> raw;
    for (size_t at = 8; at + 12 <= png.size();) {
        const uint32_t length = Big32(&png[at]);
        if (std::string((const char *)&png[at + 4], 4) == "IDAT") {
            size_t z = at + 8 + 2;  // after the zlib header
            for (bool last = false; !last;) {
                last = png[z] & 1;
                const size_t n = png[z + 1] | (size_t)png[z + 2] << 8;
                raw.insert(raw.end(), png.begin() + (std::ptrdiff_t)z + 5, png.begin() + (std::ptrdiff_t)(z + 5 + n));
                z += 5 + n;
            }
        }
        at += 12 + length;
    }
    return raw;
}

}  // namespace

TEST(PlanCoversEveryDisplayWithoutATheme) {
    const FakeStore store = Store();
    // No usable theme: every display shows the built-in theme, the bundled wallpaper and the clock.
    for (const std::wstring &text : {std::wstring(L""), std::wstring(L"theme = zzzz\r\n"),
                                     std::wstring(L"theme = dddddddddddddddd\r\n"),
                                     std::wstring(L"video = 1111111111111111\r\nclock = false\r\n")}) {
        const plan::Plan p = plan::Build(ParseSettings(text), Monitors(), store);
        CHECK(p.displays.size() == 2 && p.componentDisplays == ComponentDisplays::Auto);
        for (const plan::Display &d : p.displays) {
            CHECK(d.themeId == L"default" && d.wallpaper.source == plan::Source::Video &&
                  d.wallpaper.id == kBundledWallpaper && Same(d.canvas, d.rect));
            CHECK(d.components.size() == 1 && d.components[0].key == L"theme default/clock");
        }
        CHECK(p.displays[0].primary && p.displays[0].showComponents && !p.displays[1].showComponents);
    }
    // A theme that is not installed is reported once, however many displays show it.
    Settings s;
    s.theme = L"dddddddddddddddd";
    plan::Plan p = plan::Build(s, Monitors(3), store);
    CHECK(p.problems.size() == 1);
    // Per-monitor, a display naming a theme that is not there shows the built-in one; spanning
    // puts the primary display's wallpaper across the wall.
    s.theme = kThemeV;
    s.monitorMode = MonitorMode::PerMonitor;
    s.screens[L"00000000000000bb"] = L"dddddddddddddddd";
    p = plan::Build(s, Monitors(), store);
    CHECK(p.displays[0].themeId == kThemeV && p.displays[0].wallpaper.source == plan::Source::Video);
    CHECK(p.displays[1].themeId == L"default" && p.displays[1].wallpaper.id == kBundledWallpaper);
    CHECK(p.problems.size() == 1);
    s.monitorMode = MonitorMode::Span;
    p = plan::Build(s, Monitors(), store);
    const RECT wall{0, 0, 3840, 1080};
    for (const plan::Display &d : p.displays) CHECK(d.wallpaper.id == kVideoY && Same(d.canvas, wall));
    CHECK(plan::Build(s, {}, store).displays.empty());
}

TEST(PlanThemeWallpapers) {
    const FakeStore store = Store();
    Settings s;
    s.theme = kThemeT;
    plan::Plan p = plan::Build(s, Monitors(), store);
    CHECK(p.displays.size() == 2);
    for (const plan::Display &d : p.displays) {
        CHECK(d.themeId == kThemeT);
        CHECK(d.wallpaper.source == plan::Source::Image && d.wallpaper.id == kImage);
        CHECK(d.wallpaper.path == store.wallpapers.at(kImage).imagePath && d.wallpaper.fit == Scaling::Fit);
        CHECK(d.components.size() == 1 && d.components[0].key == L"theme " + kThemeT + L"/clock");
        // The theme's own set moved it.
        CHECK(d.components.size() == 1 && Drawn(d.components[0]).panels.size() == 1 &&
              Drawn(d.components[0]).panels[0].anchor == 6);
    }
    // "none": black, and nothing to draw over it.
    s.theme = kThemeU;
    p = plan::Build(s, Monitors(), store);
    CHECK(p.displays.size() == 2 && p.displays[0].wallpaper.source == plan::Source::None);
    CHECK(p.displays[0].components.empty() && p.displays[0].wallpaper.fit == Scaling::Stretch);
    // The built-in theme: the bundled wallpaper, a video.
    s.theme = L"default";
    p = plan::Build(s, Monitors(), store);
    CHECK(p.displays[0].wallpaper.source == plan::Source::Video && p.displays[0].wallpaper.id == kBundledWallpaper);
    CHECK(!p.displays[0].wallpaper.path.empty() && p.displays[0].components.size() == 1);
    // The built-in wallpaper: the gradient, drawn without a file.
    s.themeOverrides[L"default"].wallpaper = L"default";
    p = plan::Build(s, Monitors(), store);
    CHECK(p.displays[0].wallpaper.source == plan::Source::Gradient && p.displays[0].wallpaper.id == L"default");
    CHECK(p.displays[0].wallpaper.path.empty() && p.displays[0].components.size() == 1);
    s.themeOverrides.erase(L"default");
    // A video, two instances of one component.
    s.theme = kThemeV;
    p = plan::Build(s, Monitors(), store);
    CHECK(p.displays[0].wallpaper.source == plan::Source::Video && p.displays[0].wallpaper.id == kVideoY);
    CHECK(p.displays[0].components.size() == 2);
    if (p.displays[0].components.size() == 2) {
        const plan::Component &a = p.displays[0].components[0], &b = p.displays[0].components[1];
        CHECK(a.instance == L"clock" && b.instance == L"corner" && a.component == L"clock" && b.component == L"clock");
        const skin::Resolved x = Drawn(a), y = Drawn(b);
        CHECK(a.key != b.key && x.panels.size() == 1 && y.panels.size() == 1);
        CHECK(!x.panels.empty() && !y.panels.empty() && x.panels[0].anchor == 1 && y.panels[0].anchor == 8);
        CHECK(!x.panels.empty() && !y.panels.empty() && x.panels[0].size == 10.0f && y.panels[0].size == 5.0f);
    }
    // A hidden instance is not drawn.
    s.themeOverrides[kThemeV].instances[L"corner"].visible = false;
    p = plan::Build(s, Monitors(), store);
    CHECK(p.displays[0].components.size() == 1 && p.displays[0].components[0].instance == L"clock");
    // A video with sound brings its audio.wav; one without has none.
    CHECK(p.displays[0].wallpaper.audioPath.empty());
    s.themeOverrides[kThemeV].wallpaper = kVideoX;
    p = plan::Build(s, Monitors(), store);
    CHECK(p.displays[0].wallpaper.id == kVideoX && p.displays[0].wallpaper.path == store.wallpapers.at(kVideoX).videoPath);
    CHECK(p.displays[0].wallpaper.audioPath == store.wallpapers.at(kVideoX).audioPath &&
          !p.displays[0].wallpaper.audioPath.empty());
}

TEST(PlanComponentDisplays) {
    const FakeStore store = Store();
    Settings s;
    s.theme = kThemeV;
    plan::Plan p = plan::Build(s, Monitors(3), store);
    CHECK(p.componentDisplays == ComponentDisplays::Auto);
    CHECK(p.displays[0].showComponents && !p.displays[1].showComponents && !p.displays[2].showComponents);
    s.componentDisplays = ComponentDisplays::All;
    p = plan::Build(s, Monitors(3), store);
    for (const plan::Display &d : p.displays) CHECK(d.showComponents && d.components.size() == 2);
    s.componentDisplays = ComponentDisplays::Primary;
    p = plan::Build(s, Monitors(3), store);
    CHECK(p.displays[0].showComponents && !p.displays[2].showComponents);
    s.components = false;
    p = plan::Build(s, Monitors(3), store);
    CHECK(p.displays.size() == 3);
    for (const plan::Display &d : p.displays) CHECK(d.components.empty() && d.wallpaper.source == plan::Source::Video);
}

TEST(PlanMonitorModes) {
    FakeStore store = Store();
    Settings s;
    s.theme = kThemeT;
    // Spanning: the primary display's wallpaper across the wall; components per display.
    s.monitorMode = MonitorMode::Span;
    s.screens[L"00000000000000bb"] = kThemeV;  // ignored unless per-monitor
    plan::Plan p = plan::Build(s, Monitors(3), store);
    const RECT wall{0, 0, 3840, 2520};
    for (const plan::Display &d : p.displays) {
        CHECK(d.wallpaper.source == plan::Source::Image && d.wallpaper.id == kImage && Same(d.canvas, wall));
        CHECK(d.themeId == kThemeT && d.components.size() == 1 && !Same(d.rect, wall));
    }
    // Duplicating: the same theme everywhere, each display its own canvas; resolved once.
    s.monitorMode = MonitorMode::Duplicate;
    store.themeLoads = 0;
    p = plan::Build(s, Monitors(3), store);
    CHECK(store.themeLoads == 1);
    for (const plan::Display &d : p.displays) CHECK(d.themeId == kThemeT && Same(d.canvas, d.rect));
    // Per-monitor: each display its own theme; displays naming the same thing resolve once.
    s.monitorMode = MonitorMode::PerMonitor;
    s.screens[L"00000000000000aa"] = kThemeU;
    s.screens[L"00000000000000cc"] = kThemeU;
    store.themeLoads = 0;
    p = plan::Build(s, Monitors(3), store);
    CHECK(store.themeLoads == 2);
    CHECK(p.displays[0].themeId == kThemeU && p.displays[0].wallpaper.source == plan::Source::None);
    CHECK(p.displays[1].themeId == kThemeV && p.displays[1].wallpaper.id == kVideoY);
    CHECK(p.displays[2].themeId == kThemeU && Same(p.displays[2].canvas, p.displays[2].rect));
    CHECK(p.displays[1].components.size() == 2 && p.displays[1].components[0].key == L"theme " + kThemeV + L"/clock");
    // A display with no screen of its own shows `theme`.
    s.screens.erase(L"00000000000000cc");
    p = plan::Build(s, Monitors(3), store);
    CHECK(p.displays[2].themeId == kThemeT && p.displays[2].wallpaper.source == plan::Source::Image);
    // The log line names the theme, the wallpaper and the components.
    CHECK(plan::Describe(p.displays[1]).find(L"theme " + kThemeV) != std::wstring::npos);
    CHECK(plan::Describe(p.displays[1]).find(L"video " + kVideoY) != std::wstring::npos);
    CHECK(plan::Describe(p.displays[1]).find(L"2 component(s)") != std::wstring::npos);
    CHECK(plan::Describe(p.displays[0]).find(L"no wallpaper (black)") != std::wstring::npos);
}

TEST(UnshowableWallpaperGivesWayToTheBuiltInOne) {
    FakeStore store = Store();
    store.themes[L"dddddddddddddddd"] = "<theme format=\"1\" name=\"D\"><wallpaper ref=\"1111111111111111\" fit=\"fit\"/></theme>";
    auto wallpapers = [](const plan::Plan &p) {
        std::vector<plan::Wallpaper> out;
        for (const plan::Display &d : p.displays) out.push_back(d.wallpaper);
        return out;
    };
    // One video on three displays: all three change, each keeping its fit; then nothing is left.
    Settings s;
    s.theme = kThemeV;
    std::vector<plan::Wallpaper> shown = wallpapers(plan::Build(s, Monitors(3), store));
    std::vector<size_t> changed = plan::ShowBuiltInInstead(&shown, kVideoY);
    CHECK(changed.size() == 3);
    for (const plan::Wallpaper &w : shown) {
        CHECK(w.source == plan::Source::Gradient && w.id == L"default" && w.fit == Scaling::Fill);
        CHECK(w.path.empty() && w.audioPath.empty());
    }
    CHECK(plan::ShowBuiltInInstead(&shown, kVideoY).empty());
    CHECK(plan::ShowBuiltInInstead(&shown, L"default").empty());  // the built-in one is never replaced

    // Per-monitor: only the displays showing that wallpaper; a video with sound loses its sound.
    s.monitorMode = MonitorMode::PerMonitor;
    s.screens[L"00000000000000aa"] = kThemeU;              // none
    s.screens[L"00000000000000bb"] = L"dddddddddddddddd";  // video X, with sound, fit
    s.screens[L"00000000000000cc"] = kThemeT;              // the image, fit
    shown = wallpapers(plan::Build(s, Monitors(3), store));
    CHECK(shown.size() == 3 && shown[1].source == plan::Source::Video && !shown[1].audioPath.empty());
    changed = plan::ShowBuiltInInstead(&shown, kVideoX);
    CHECK(changed.size() == 1 && changed[0] == 1);
    CHECK(shown[1].source == plan::Source::Gradient && shown[1].audioPath.empty() && shown[1].fit == Scaling::Fit);
    CHECK(shown[0].source == plan::Source::None && shown[2].source == plan::Source::Image);
    // An image that cannot be read, likewise; "none" and an id nobody shows change nothing.
    changed = plan::ShowBuiltInInstead(&shown, kImage);
    CHECK(changed.size() == 1 && changed[0] == 2 && shown[2].source == plan::Source::Gradient && shown[2].fit == Scaling::Fit);
    CHECK(plan::ShowBuiltInInstead(&shown, L"").empty() && plan::ShowBuiltInInstead(&shown, kVideoY).empty());
    CHECK(shown[0].source == plan::Source::None);
}

TEST(GradientIsTheInstalledBackground) {
    // At the installed size, exactly the picture Render() encodes.
    const std::vector<uint8_t> rows = RenderRows();
    const std::vector<uint8_t> pixels = background::Pixels(background::kWidth, background::kHeight);
    const size_t stride = 1 + (size_t)background::kWidth * 3;
    CHECK(rows.size() == stride * background::kHeight);
    CHECK(pixels.size() == (size_t)background::kWidth * background::kHeight * 4);
    bool same = rows.size() == stride * background::kHeight;
    for (int y = 0; same && y < background::kHeight; ++y)
        for (int x = 0; same && x < background::kWidth; ++x) {
            const uint8_t *rgb = &rows[y * stride + 1 + (size_t)x * 3];
            const uint8_t *bgra = &pixels[((size_t)y * background::kWidth + x) * 4];
            same = rows[y * stride] == 0 && bgra[0] == rgb[2] && bgra[1] == rgb[1] && bgra[2] == rgb[0] && bgra[3] == 255;
        }
    CHECK(same);
    // At another size, the same colours from top to bottom, every column alike.
    const std::vector<uint8_t> big = background::Pixels(3, 2160);
    CHECK(big.size() == 3 * 2160 * 4);
    CHECK(big[0] == 28 && big[1] == 20 && big[2] == 18 && big[3] == 255);
    const size_t last = (size_t)2159 * 3 * 4;
    CHECK(big[last] == 10 && big[last + 1] == 7 && big[last + 2] == 6);
    CHECK(std::equal(big.begin(), big.begin() + 4, big.begin() + 8));
    CHECK(background::Pixels(0, 10).empty() && background::Pixels(4, 1).size() == 16);
    // The overlay draws one column, as tall as the canvas up to a limit.
    const picture::Image column = picture::GradientColumn(1080);
    CHECK(column.width == 1 && column.height == 1080 && column.bgra == background::Pixels(1, 1080));
    CHECK(picture::GradientColumn(20000).height == picture::kMaxGradientRows);
    CHECK(picture::GradientColumn(0).height == 1);
}

TEST(ReadImageTakesOnlyCanonicalBitmaps) {
    const std::wstring dir = ScratchDir();
    // 3 x 2, with a fourth byte that is not 255: the file says 255.
    std::vector<uint8_t> bgra(3 * 2 * 4);
    for (size_t i = 0; i < bgra.size(); ++i) bgra[i] = (uint8_t)(i * 7 + 1);
    const std::vector<uint8_t> file = bitmap::Build(3, 2, bgra.data(), bgra.size());
    CHECK(file.size() == bitmap::kHeaderBytes + bgra.size());
    const std::wstring good = dir + L"\\image.bmp";
    CHECK(WriteAll(good, file));
    picture::Image image;
    std::wstring why;
    CHECK(picture::ReadImage(good, &image, &why));
    CHECK(image.width == 3 && image.height == 2);
    CHECK(image.bgra.size() == bgra.size() &&
          std::equal(image.bgra.begin(), image.bgra.end(), file.begin() + bitmap::kHeaderBytes));
    CHECK(image.bgra.size() == bgra.size() && image.bgra[3] == 255 && image.bgra[0] == bgra[0]);

    auto refused = [&](const std::vector<uint8_t> &bytes) {
        const std::wstring path = dir + L"\\bad.bmp";
        WriteAll(path, bytes);
        picture::Image out;
        out.width = 99;
        std::wstring reason;
        const bool read = picture::ReadImage(path, &out, &reason);
        return !read && out.width == 99 && !reason.empty();
    };
    std::vector<uint8_t> longer = file;
    longer.push_back(0);
    CHECK(refused(longer));
    std::vector<uint8_t> shorter(file.begin(), file.end() - 1);
    CHECK(refused(shorter));
    std::vector<uint8_t> upright = file;  // a positive height: rows bottom to top
    upright[22] = 2, upright[23] = upright[24] = upright[25] = 0;
    CHECK(refused(upright));
    std::vector<uint8_t> packed = file;  // 24-bit
    packed[28] = 24;
    CHECK(refused(packed));
    CHECK(refused({}));
    CHECK(refused(std::vector<uint8_t>(file.begin(), file.begin() + bitmap::kHeaderBytes)));

    picture::Image none;
    CHECK(!picture::ReadImage(dir + L"\\missing.bmp", &none, &why) && !why.empty());
    CHECK(!picture::ReadImage(dir, &none, &why));
    CHECK(!picture::ReadImage(L"relative\\image.bmp", &none, &why));
    CHECK(secure::RemoveTree(dir) == ERROR_SUCCESS);
}

// A picture in another light, as a shader darkening by gain and bias writes it: rounded, held to
// 0-255, alpha untouched; gain 1 and offset 0 leave it as it is.
TEST(LightDarkensAsTheShaderDoes) {
    picture::Image image;
    image.width = 2, image.height = 1;
    image.bgra = {0, 2, 100, 255, 255, 200, 4, 128};
    picture::Image same = image;
    picture::Light(&same, 1.0f, 0.0f);
    CHECK(same.bgra == image.bgra);
    picture::Light(&image, 0.8203f, -3.36f);
    // 0 and 2 go below zero; 100 -> 78.67 -> 79; 255 -> 205.82 -> 206; 200 -> 160.7 -> 161; 4 -> -0.08 -> 0.
    CHECK((image.bgra == std::vector<uint8_t>{0, 0, 79, 255, 206, 161, 0, 128}));
}

TEST(ComposePlacesAnImageAsTheShaderDoes) {
    // 2 x 1: red, blue.
    picture::Image image;
    image.width = 2;
    image.height = 1;
    image.bgra = {0, 0, 255, 255, 255, 0, 0, 255};
    const RECT window{0, 0, 4, 4};
    // Fit: the image is 4 x 2 in the middle of the 4 x 4 window, with black above and below.
    const layout::Mapping fit = layout::Map(2, 1, window, window, Scaling::Fit);
    const std::vector<uint8_t> a = picture::Compose(image, fit, 4, 4, 4, 4);
    CHECK(a.size() == 4 * 4 * 3);
    auto at = [&](const std::vector<uint8_t> &bgr, int x, int y, int c) { return bgr[((size_t)y * 4 + x) * 3 + c]; };
    CHECK(at(a, 0, 0, 0) == 0 && at(a, 0, 0, 1) == 0 && at(a, 0, 0, 2) == 0);
    CHECK(at(a, 3, 3, 0) == 0 && at(a, 3, 3, 2) == 0);
    CHECK(at(a, 0, 1, 2) == 255 && at(a, 0, 1, 0) == 0);    // the red end
    CHECK(at(a, 3, 2, 0) == 255 && at(a, 3, 2, 2) == 0);    // the blue end
    CHECK(at(a, 1, 1, 2) > at(a, 1, 1, 0) && at(a, 2, 1, 0) > at(a, 2, 1, 2));  // blended between
    CHECK(picture::Compose(image, fit, 4, 4, 4, 4) == a);
    // Fill and stretch cover the whole window.
    for (Scaling s : {Scaling::Fill, Scaling::Stretch}) {
        const std::vector<uint8_t> b = picture::Compose(image, layout::Map(2, 1, window, window, s), 4, 4, 4, 4);
        bool covered = true;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) covered = covered && (at(b, x, y, 0) != 0 || at(b, x, y, 2) != 0);
        CHECK(covered);
    }
    // Drawn smaller than the window, it samples the window at the smaller grid.
    const std::vector<uint8_t> half = picture::Compose(image, layout::Map(2, 1, window, window, Scaling::Stretch), 4, 4, 2, 2);
    CHECK(half.size() == 2 * 2 * 3 && half[2] > half[0] && half[3] > half[5]);
}

// One background music plays: the primary display's theme's, its wallpaper's sound track unless the
// theme or the user says otherwise.
TEST(PlanPlaysThePrimaryDisplaysMusic) {
    FakeStore store = Store();
    const std::wstring withSound = L"dddddddddddddddd";
    store.themes[withSound] = "<theme format=\"1\" name=\"D\"><wallpaper ref=\"1111111111111111\" fit=\"fill\"/></theme>";
    Settings s;
    s.theme = withSound;
    plan::Plan p = plan::Build(s, Monitors(), store);
    CHECK(p.music.soundTrack && p.music.path == store.wallpapers[kVideoX].audioPath && p.music.volume == 1.0f);
    s.themeOverrides[withSound].musicVolume = 0.25f;
    CHECK(plan::Build(s, Monitors(), store).music.volume == 0.25f);
    s.themeOverrides[withSound].music = L"none";
    CHECK(plan::Build(s, Monitors(), store).music.path.empty());
    s.themeOverrides.clear();
    // A wallpaper without sound, or a file the library does not have, gives none.
    s.theme = kThemeV;
    CHECK(plan::Build(s, Monitors(), store).music.path.empty());
    s.themeOverrides[kThemeV].music = std::wstring(64, L'a');
    CHECK(plan::Build(s, Monitors(), store).music.path.empty());
    s.themeOverrides.clear();
    // Per monitor, only the primary display's theme counts.
    s.monitorMode = MonitorMode::PerMonitor;
    s.screens[L"00000000000000bb"] = withSound;
    CHECK(plan::Build(s, Monitors(), store).music.path.empty());
    s.theme = withSound;
    s.screens[L"00000000000000bb"] = kThemeV;
    CHECK(plan::Build(s, Monitors(), store).music.soundTrack);
}

// A plugin is shown by its still until its engine draws (plugins.h), with the theme's values as they
// are: the overlay checks them against plugin.xml when it starts the engine.
TEST(PlanShowsAPluginByItsStill) {
    FakeStore store = Store();
    const std::wstring id = L"5555555555555555", dir = L"C:\\ProgramData\\AnimeLogon\\wallpapers\\" + id;
    WallpaperInfo w;
    w.id = id;
    w.kind = WallpaperKind::Plugin;
    w.width = 3840;
    w.height = 2160;
    w.pluginVersion = L"1.8.0";
    w.pluginContract = 1;
    w.pluginCoverGain = 0.8203f;
    w.pluginCoverOffset = -3.36f;
    w.pluginPath = dir + L"\\plugin.xml";
    w.imagePath = dir + L"\\still.bmp";
    store.wallpapers[id] = w;
    store.themes[kThemeT] = "<theme format=\"1\" name=\"T\"><wallpaper ref=\"5555555555555555\" fit=\"fill\"/></theme>";
    const plan::Plan p =
        plan::Build(ParseSettings(L"theme = " + kThemeT + L"\ntheme." + kThemeT + L".wallpaper.room-a = off\n"), Monitors(1), store);
    const plan::Wallpaper &shown = p.displays[0].wallpaper;
    CHECK(shown.source == plan::Source::Plugin && shown.id == id && shown.path == w.imagePath);
    CHECK(shown.pluginDir == dir && shown.pluginVersion == L"1.8.0" && shown.sceneWidth == 3840 && shown.sceneHeight == 2160);
    CHECK(shown.values.size() == 1 && shown.values.at(L"room-a") == L"off");
    // The screen is covered with the still in the light its engine starts at (plugin.h <scene cover>).
    CHECK(shown.coverGain == 0.8203f && shown.coverOffset == -3.36f);
    CHECK(plan::Describe(p.displays[0]).find(L"plugin " + id) != std::wstring::npos);
    // It never gives way to the built-in wallpaper as a video or an image that cannot be shown does:
    // its still is what stays.
    std::vector<plan::Wallpaper> wallpapers{shown};
    CHECK(plan::ShowBuiltInInstead(&wallpapers, id).empty() && wallpapers[0].source == plan::Source::Plugin);
    // The still its engine draws for the room it queued is named before it is there, and shown once it
    // is; another room is another name.
    const Settings settings = ParseSettings(L"theme = " + kThemeT + L"\ntheme." + kThemeT + L".wallpaper.room-a = off\n");
    CHECK(shown.ownStill == PluginStillPath(kThemeT, id, L"1.8.0", 0, shown.values));
    store.rooms[id + L" " + kThemeT] = 4;
    struct Drawn : FakeStore {
        std::wstring there;
        bool HasPicture(const std::wstring &p) const override { return p == there; }
    } drawn;
    static_cast<FakeStore &>(drawn) = store;
    drawn.there = PluginStillPath(kThemeT, id, L"1.8.0", 4, shown.values);
    const plan::Wallpaper own = plan::Build(settings, Monitors(1), drawn).displays[0].wallpaper;
    CHECK(own.ownStill == drawn.there && own.path == drawn.there);
    drawn.rooms[id + L" " + kThemeT] = 5;
    const plan::Wallpaper next = plan::Build(settings, Monitors(1), drawn).displays[0].wallpaper;
    CHECK(next.ownStill != drawn.there && next.path == w.imagePath);
}

// A theme's brightness reaches the display it is on, from theme.xml or from settings.ini.
TEST(PlanCarriesTheThemesBrightness) {
    FakeStore store = Store();
    store.themes[L"dddddddddddddddd"] =
        "<theme format=\"1\" name=\"D\"><wallpaper ref=\"default\" fit=\"fill\" brightness=\"0.4\"/></theme>";
    Settings s;
    s.theme = L"dddddddddddddddd";
    plan::Plan p = plan::Build(s, Monitors(1), store);
    CHECK(p.displays.size() == 1 && p.displays[0].wallpaper.brightness == 0.4f);
    CHECK(plan::Describe(p.displays[0]).find(L"at 0.4 brightness") != std::wstring::npos);
    s.themeOverrides[L"dddddddddddddddd"].brightness = 0.8f;
    p = plan::Build(s, Monitors(1), store);
    CHECK(p.displays[0].wallpaper.brightness == 0.8f);
    // At full brightness the log line is as it always was.
    s.theme = kThemeT;
    p = plan::Build(s, Monitors(1), store);
    CHECK(p.displays[0].wallpaper.brightness == kBrightness && plan::Describe(p.displays[0]).find(L"brightness") == std::wstring::npos);
}

TEST(PlanCarriesTheThemesBlur) {
    FakeStore store = Store();
    store.themes[L"dddddddddddddddd"] =
        "<theme format=\"1\" name=\"D\"><wallpaper ref=\"default\" fit=\"fill\" blur=\"2.5\"/></theme>";
    Settings s;
    s.theme = L"dddddddddddddddd";
    plan::Plan p = plan::Build(s, Monitors(1), store);
    CHECK(p.displays[0].wallpaper.blur == 2.5f && plan::Describe(p.displays[0]).find(L"blurred by 2.5%") != std::wstring::npos);
    std::vector<plan::Wallpaper> shown = {p.displays[0].wallpaper};
    shown[0].source = plan::Source::Video;
    shown[0].id = L"1111111111111111";
    CHECK(plan::ShowBuiltInInstead(&shown, L"1111111111111111").size() == 1 && shown[0].blur == 2.5f);
}

TEST(SoundTrackLoopsAtTheVideosLength) {
    // A track 32 ms longer than its 12 s video -- the AAC lead-in and padding -- is cut to it.
    CHECK(soundloop::LoopFrames(577536, 12.0, 48000) == 576000);
    // One shorter is filled out with silence to it.
    CHECK(soundloop::LoopFrames(575000, 12.0, 48000) == 576000);
    // Without the video's length, or with one too far off to be the same recording, the file's
    // own length stands.
    CHECK(soundloop::LoopFrames(577536, 0.0, 48000) == 577536);
    CHECK(soundloop::LoopFrames(577536, 30.0, 48000) == 577536);
}

// A scene's still with its theme's values: where it is kept, one name per theme and values.
TEST(SceneStillPathNamesOnePicturePerThemeAndValues) {
    const std::wstring scene = L"4444444444444444";
    const skin::Values tinted{{L"tint", L"#00ff00"}}, other{{L"tint", L"#0000ff"}};
    const std::wstring path = SceneStillPath(kThemeT, scene, tinted);
    const size_t at = path.rfind(L"\\stills\\" + kThemeT + L"-");
    CHECK(at != std::wstring::npos && path.size() == at + 8 + kThemeT.size() + 1 + 16 + 4 && path.substr(path.size() - 4) == L".bmp");
    CHECK(path == SceneStillPath(kThemeT, scene, tinted));
    CHECK(path != SceneStillPath(kThemeT, scene, other) && path != SceneStillPath(kThemeT, L"5555555555555555", tinted));
    const std::wstring u = SceneStillPath(kThemeU, scene, tinted);
    CHECK(u.find(L"\\stills\\" + kThemeU + L"-") != std::wstring::npos && u.substr(u.size() - 21) == path.substr(path.size() - 21));
    // The scene's own still.bmp has its defaults; nothing else is wanted then.
    CHECK(SceneStillPath(kThemeT, scene, {}).empty());
    CHECK(!SceneStillPath(kDefaultTheme, scene, tinted).empty());
    CHECK(SceneStillPath(L"..\\x", scene, tinted).empty() && SceneStillPath(kThemeT, L"default", tinted).empty());
}

// A theme that gives its scene's settings values shows the scene's still drawn with them once the
// overlay has drawn it, and still.bmp until then; the stills module draws the one not yet drawn.
TEST(PlanTakesTheSceneStillDrawnWithTheThemesValues) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"plan-scene-" + RandomHex(6) + L".xml";
    const std::string xml = "<scene format=\"2\" name=\"S\"><settings><color id=\"tint\" label=\"Tint\" default=\"#ff0000\"/></settings>"
        "<assets><shader id=\"sky\" kind=\"layer\" file=\"shaders/sky.hlsl\"/></assets><layer source=\"sky\" full=\"true\"/></scene>";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD n = 0;
    CHECK(WriteFile(file, xml.data(), (DWORD)xml.size(), &n, nullptr) && n == xml.size());
    CloseHandle(file);
    struct Remove { std::wstring path; ~Remove() { DeleteFileW(path.c_str()); } } remove{path};

    struct Pictures : FakeStore {
        std::set<std::wstring> drawn;
        bool HasPicture(const std::wstring &p) const override { return drawn.count(p) != 0; }
    } store;
    static_cast<FakeStore &>(store) = Store();
    const std::wstring scene = L"4444444444444444";
    WallpaperInfo w;
    w.id = scene;
    w.kind = WallpaperKind::Scene;
    w.width = 2560;
    w.height = 1440;
    w.scenePath = path;
    w.imagePath = L"C:\\ProgramData\\AnimeLogon\\wallpapers\\" + scene + L"\\still.bmp";
    store.wallpapers[scene] = w;
    store.themes[kThemeT] = "<theme format=\"1\" name=\"T\"><wallpaper ref=\"4444444444444444\" fit=\"fill\"/></theme>";

    // Without values: still.bmp, and nothing to draw.
    Settings plain = ParseSettings(L"theme = " + kThemeT + L"\n");
    plan::Plan p = plan::Build(plain, Monitors(1), store);
    CHECK(p.displays[0].wallpaper.source == plan::Source::Scene && p.displays[0].wallpaper.ownStill.empty());
    CHECK(p.displays[0].wallpaper.path == w.imagePath && StillToDraw(p, {}) == nullptr);
    // The scene's own default is no value: nothing to draw either.
    p = plan::Build(ParseSettings(L"theme = " + kThemeT + L"\ntheme." + kThemeT + L".wallpaper.tint = #ff0000\n"), Monitors(1),
                    store);
    CHECK(p.displays[0].wallpaper.ownStill.empty() && p.displays[0].wallpaper.values.empty());

    // With values: still.bmp until the still with them is drawn, then that.
    Settings tinted = ParseSettings(L"theme = " + kThemeT + L"\ntheme." + kThemeT + L".wallpaper.tint = #00ff00\n");
    p = plan::Build(tinted, Monitors(1), store);
    const plan::Wallpaper &wanted = p.displays[0].wallpaper;
    CHECK(wanted.ownStill == SceneStillPath(kThemeT, scene, {{L"tint", L"#00ff00"}}));
    CHECK(wanted.path == w.imagePath && wanted.sceneWidth == 2560 && wanted.sceneHeight == 1440);
    CHECK(StillToDraw(p, {}) == &wanted && StillToDraw(p, {wanted.ownStill}) == nullptr);
    store.drawn.insert(wanted.ownStill);
    p = plan::Build(tinted, Monitors(1), store);
    CHECK(p.displays[0].wallpaper.path == p.displays[0].wallpaper.ownStill && StillToDraw(p, {}) == nullptr);
}

// A scene that follows the time of day stands in for itself as it looks now, in a file that only such a scene has; the
// one with its theme's values is then the library's.
TEST(PlanTakesTheSceneStillOfTheMomentWhereTheSceneFollowsIt) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"plan-moment-" + RandomHex(6) + L".xml";
    const auto write = [&](const std::string &body) {
        const std::string xml = "<scene format=\"2\" name=\"S\"><settings><color id=\"tint\" label=\"Tint\" default=\"#ff0000\"/></settings>" + body + "</scene>";
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD n = 0;
        CHECK(file != INVALID_HANDLE_VALUE && WriteFile(file, xml.data(), (DWORD)xml.size(), &n, nullptr) && n == xml.size());
        CloseHandle(file);
    };
    struct Remove { std::wstring path; ~Remove() { DeleteFileW(path.c_str()); } } remove{path};
    struct Pictures : FakeStore {
        std::set<std::wstring> drawn;
        bool HasPicture(const std::wstring &p) const override { return drawn.count(p) != 0; }
    } store;
    static_cast<FakeStore &>(store) = Store();
    const std::wstring scene = L"4444444444444444";
    WallpaperInfo w;
    w.id = scene;
    w.kind = WallpaperKind::Scene;
    w.width = 1920;
    w.height = 1080;
    w.scenePath = path;
    w.imagePath = L"C:\\ProgramData\\AnimeLogon\\wallpapers\\" + scene + L"\\still.bmp";
    store.wallpapers[scene] = w;
    store.themes[kThemeT] = "<theme format=\"1\" name=\"T\"><wallpaper ref=\"4444444444444444\" fit=\"fill\"/></theme>";
    const Settings plain = ParseSettings(L"theme = " + kThemeT + L"\n");
    const Settings tinted = ParseSettings(L"theme = " + kThemeT + L"\ntheme." + kThemeT + L".wallpaper.tint = #00ff00\n");
    const std::string still = "<fill color=\"$tint\"/>", follows = "<fill color=\"$tint\"><drive property=\"opacity\" by=\"clock.day\" from=\"0\" to=\"1\"/></fill>";

    // One that does not follow it has the files it always had.
    write(still);
    plan::Plan p = plan::Build(tinted, Monitors(1), store);
    const std::wstring own = SceneStillPath(kThemeT, scene, {{L"tint", L"#00ff00"}});
    CHECK(!p.displays[0].wallpaper.follows && p.displays[0].wallpaper.momentStill.empty() && p.displays[0].wallpaper.ownStill == own);
    CHECK(!p.displays[0].wallpaper.stillFramed && plan::Build(plain, Monitors(1), store).displays[0].wallpaper.ownStill.empty());

    // One that does: its own, without values too, at the display's shape.
    write(follows);
    StillKind kind = StillKind::Parts;
    p = plan::Build(plain, Monitors(1), store);
    const std::wstring moment = p.displays[0].wallpaper.momentStill;
    CHECK(p.displays[0].wallpaper.follows.scene && moment.find(L"\\stills\\" + kThemeT + L"-") != std::wstring::npos);
    CHECK(p.displays[0].wallpaper.stillFramed && p.displays[0].wallpaper.ownStill.empty() && p.displays[0].wallpaper.path == w.imagePath);
    CHECK(StillToDraw(p, {}, &kind) == &p.displays[0].wallpaper && kind == StillKind::Moment && !StillToDraw(p, {moment}, &kind));
    store.drawn.insert(moment);
    p = plan::Build(plain, Monitors(1), store);
    CHECK(p.displays[0].wallpaper.path == moment && !StillToDraw(p, {}, &kind));
    CHECK(StillToDraw(p, {}, &kind, {moment}) && kind == StillKind::Moment && !StillToDraw(p, {moment}, &kind, {moment}));

    // With values both, the one of the moment first; the other, under the name the library knows, stands in until it is there.
    p = plan::Build(tinted, Monitors(1), store);
    const std::wstring tintedMoment = p.displays[0].wallpaper.momentStill;
    CHECK(tintedMoment != moment && tintedMoment != own && p.displays[0].wallpaper.ownStill == own && p.displays[0].wallpaper.path == w.imagePath);
    CHECK(StillToDraw(p, {}, &kind) && kind == StillKind::Moment);
    store.drawn.insert(own);
    p = plan::Build(tinted, Monitors(1), store);
    CHECK(p.displays[0].wallpaper.path == own && StillToDraw(p, {}, &kind) && kind == StillKind::Moment);
    store.drawn.insert(tintedMoment);
    store.drawn.erase(own);
    p = plan::Build(tinted, Monitors(1), store);
    CHECK(p.displays[0].wallpaper.path == tintedMoment && StillToDraw(p, {}, &kind) && kind == StillKind::Own);

    // One that is placed by the display besides: the library draws its own then.
    write(follows + "<fill id=\"tag\" color=\"#FF2020\" anchor=\"top-right\" space=\"screen\" width=\"16\" height=\"9\" x=\"-5\" y=\"5\"/>");
    p = plan::Build(tinted, Monitors(1), store);
    CHECK(!p.displays[0].wallpaper.momentStill.empty() && p.displays[0].wallpaper.ownStill.empty());
}

// A scene that places something by the display is right only at the shape it is drawn for, so its still is drawn for
// each display's shape, fitted as the theme says, even with no values; one that places nothing so keeps still.bmp.
TEST(PlanDrawsTheStillOfASceneThatPlacesByTheDisplayForEachShape) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"plan-screen-" + RandomHex(6) + L".xml";
    const std::string xml = "<scene format=\"2\" name=\"S\"><assets><shader id=\"sky\" kind=\"layer\" file=\"shaders/sky.hlsl\"/></assets>"
        "<layer source=\"sky\" full=\"true\"/>"
        "<fill id=\"tag\" color=\"#FF2020\" anchor=\"top-right\" space=\"screen\" width=\"16\" height=\"9\" x=\"-5\" y=\"5\"/></scene>";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD n = 0;
    CHECK(WriteFile(file, xml.data(), (DWORD)xml.size(), &n, nullptr) && n == xml.size());
    CloseHandle(file);
    struct Remove { std::wstring path; ~Remove() { DeleteFileW(path.c_str()); } } remove{path};

    struct Pictures : FakeStore {
        std::set<std::wstring> drawn;
        bool HasPicture(const std::wstring &p) const override { return drawn.count(p) != 0; }
    } store;
    static_cast<FakeStore &>(store) = Store();
    const std::wstring scene = L"4444444444444444";
    WallpaperInfo w;
    w.id = scene;
    w.kind = WallpaperKind::Scene;
    w.width = 1920;
    w.height = 1080;
    w.scenePath = path;
    w.imagePath = L"C:\\ProgramData\\AnimeLogon\\wallpapers\\" + scene + L"\\still.bmp";
    store.wallpapers[scene] = w;
    store.themes[kThemeT] = "<theme format=\"1\" name=\"T\"><wallpaper ref=\"4444444444444444\" fit=\"fill\"/></theme>";

    // A wide display and a tall one beside it.
    const std::vector<MonitorInfo> two{Monitor(L"00000000000000aa", 0, 0, 2560, 1080, true), Monitor(L"00000000000000bb", 2560, 0, 3640, 1920, false)};
    const Settings plain = ParseSettings(L"theme = " + kThemeT + L"\n");
    plan::Plan p = plan::Build(plain, two, store);
    CHECK(p.displays.size() == 2);
    if (p.displays.size() != 2) return;
    const plan::Wallpaper &wide = p.displays[0].wallpaper, &tall = p.displays[1].wallpaper;
    CHECK(!wide.ownStill.empty() && !tall.ownStill.empty() && wide.ownStill != tall.ownStill);
    CHECK(wide.ownStill != SceneStillPath(kThemeT, scene, {{L"x", L"1"}}) && wide.ownStill.find(L"\\stills\\" + kThemeT + L"-") != std::wstring::npos);
    // The display's shape, with about as many pixels as the scene: drawn fitted, as on the display.
    CHECK(wide.stillFramed && tall.stillFramed && tall.stillWidth == 1080 && tall.stillHeight == 1920);
    CHECK(std::abs((double)wide.stillWidth / wide.stillHeight - 2560.0 / 1080) < 0.002 && std::abs(wide.stillWidth * wide.stillHeight - 1920 * 1080) < 4000);
    // Each is drawn, until it is, with still.bmp in its place.
    CHECK(wide.path == w.imagePath && StillToDraw(p, {}) == &wide && StillToDraw(p, {wide.ownStill}) == &tall);
    store.drawn.insert(wide.ownStill);
    store.drawn.insert(tall.ownStill);
    p = plan::Build(plain, two, store);
    CHECK(p.displays[0].wallpaper.path == p.displays[0].wallpaper.ownStill && p.displays[1].wallpaper.path == p.displays[1].wallpaper.ownStill);
    CHECK(StillToDraw(p, {}) == nullptr);
    // Another fit is another picture.
    store.themes[kThemeT] = "<theme format=\"1\" name=\"T\"><wallpaper ref=\"4444444444444444\" fit=\"fit\"/></theme>";
    CHECK(plan::Build(plain, two, store).displays[0].wallpaper.ownStill != p.displays[0].wallpaper.ownStill);
    store.themes[kThemeT] = "<theme format=\"1\" name=\"T\"><wallpaper ref=\"4444444444444444\" fit=\"fill\"/></theme>";

    // Spanning, a wall whose displays cover the box round them says nothing of where they are; an L of three, with a
    // corner nobody sees, gives the scene its displays (the primary first) and is another picture than the full grid.
    const Settings span = ParseSettings(L"theme = " + kThemeT + L"\nmonitor_mode = span\n");
    const plan::Plan row = plan::Build(span, {Monitor(L"00000000000000aa", 0, 0, 1920, 1080, true), Monitor(L"00000000000000bb", 1920, 0, 3840, 1080, false)}, store);
    CHECK(row.displays.size() == 2 && row.displays[0].wallpaper.wall.empty() && row.displays[0].wallpaper.Framing().displays.empty());
    // The wide display beside the tall one leaves the corner under it to nobody.
    CHECK(plan::Build(span, two, store).displays[0].wallpaper.wall.size() == 2);
    const std::vector<MonitorInfo> l{Monitor(L"00000000000000aa", 1920, 0, 3840, 1080, true), Monitor(L"00000000000000bb", 0, 0, 1920, 1080, false),
                                     Monitor(L"00000000000000cc", 0, 1080, 1920, 2160, false)};
    std::vector<MonitorInfo> grid = l;
    grid.push_back(Monitor(L"00000000000000dd", 1920, 1080, 3840, 2160, false));
    const plan::Plan onL = plan::Build(span, l, store), onGrid = plan::Build(span, grid, store);
    CHECK(onL.displays.size() == 3 && onGrid.displays.size() == 4);
    if (onL.displays.size() != 3 || onGrid.displays.size() != 4) return;
    const plan::Wallpaper &lw = onL.displays[2].wallpaper;
    CHECK((lw.wall.size() == 3 && lw.wall[0] == scenegraph::Area{.5, 0, 1, .5} && lw.wall[1] == scenegraph::Area{0, 0, .5, .5}));
    CHECK(lw.Framing().displays == lw.wall && onL.displays[0].wallpaper.wall == lw.wall && onGrid.displays[0].wallpaper.wall.empty());
    CHECK(lw.stillWidth == onGrid.displays[0].wallpaper.stillWidth && !lw.ownStill.empty() && lw.ownStill != onGrid.displays[0].wallpaper.ownStill);

    // Placing nothing by the display: still.bmp at every shape, as before.
    const std::string staged = "<scene format=\"2\" name=\"S\"><assets><shader id=\"sky\" kind=\"layer\" file=\"shaders/sky.hlsl\"/></assets>"
        "<layer source=\"sky\" full=\"true\"/><fill id=\"tag\" color=\"#FF2020\" width=\"16\" height=\"9\"/></scene>";
    file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE && WriteFile(file, staged.data(), (DWORD)staged.size(), &n, nullptr) && n == staged.size());
    CloseHandle(file);
    p = plan::Build(plain, two, store);
    CHECK(p.displays[1].wallpaper.ownStill.empty() && !p.displays[1].wallpaper.stillFramed && p.displays[1].wallpaper.stillWidth == 1920);
}

// settings.ini is any account's to write and what cannot be read in it goes into the machine's log, which the
// lock screen's program writes: a key that is not one is shown cut short, with nothing in it that would end the
// line it is written on.
TEST(SettingsShowABadKeyShortAndOnOneLine) {
    std::vector<std::wstring> problems;
    ParseSettings(L"theme = default\n" + std::wstring(5000, L'k') + L" = 1\nfo\ro\x2028x = 1\naudio\x7 = on\naudio_volume\x1b[2J = 400\n", &problems);
    CHECK(problems.size() == 4);
    for (const std::wstring &p : problems) {
        CHECK(p.size() < 200);
        CHECK(std::none_of(p.begin(), p.end(), [](wchar_t c) { return c < 0x20 || c == 0x7F || c == 0x2028; }));
    }
    CHECK(problems.size() == 4 && problems[0].find(L"kkk...'") != std::wstring::npos && problems[1].find(L"'fo?o?x'") != std::wstring::npos);
}
