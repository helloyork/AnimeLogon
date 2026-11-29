// A theme's focal point: <wallpaper focus>, theme.<id>.focus, and the one rule every picture of a
// wallpaper is placed by (placement.h) -- the logon screen's mapping (overlay/src/layout.h), the
// sign-in background and the other displays' stills drawn through it, and the settings app's
// pictures (app/src/pictures.cpp).
#include "check.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/placement.h"
#include "animelogon/settings.h"
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "layout.h"
#include "library.h"
#include "pictures.h"

using namespace animelogon;

namespace {

// Where the focal point lands on the canvas, along one axis.
double Lands(const placement::Placed &p, double fx, bool horizontal) {
    return horizontal ? p.left + fx * p.width : p.top + fx * p.height;
}

bool Near(double a, double b, double within = 0.01) { return std::fabs(a - b) <= within; }

std::string Theme(const std::string &format, const std::string &wallpaper) {
    return "<theme format=\"" + format + "\" name=\"t\">" + wallpaper + "</theme>";
}

bool Parses(const std::string &text, theme::Theme *out = nullptr) {
    theme::Theme t;
    const bool ok = theme::Parse(text, theme::Form::Installed, &t, nullptr);
    if (out) *out = t;
    return ok;
}

}  // namespace

// In the middle, every fit places a picture exactly as it was placed before there were focal points:
// centred, by (canvas - scaled) / 2 to the bit, so that no picture of a theme without one changes.
TEST(TheMiddleFocalPointCentresAsBefore) {
    for (float canvas : {1920.0f, 1080.0f, 3440.0f, 1366.0f})
        for (float scaled : {1920.0f, 2560.0f, 3413.3333f, 1079.5f, 7.0f})
            CHECK(placement::Offset(canvas, scaled, 0.5f) == (canvas - scaled) * 0.5f);
    // The logon screen's mapping, as it was computed before, to the bit, for each fit.
    const RECT canvas{0, 0, 1080, 1920}, window{0, 0, 1080, 1920}, wall{-1920, 0, 1920, 1080}, part{0, 0, 1920, 1080};
    for (Scaling s : {Scaling::Fill, Scaling::Fit, Scaling::Stretch})
        for (const auto &[c, w] : {std::make_pair(canvas, window), std::make_pair(wall, part)})
            for (const auto &[vw, vh] : {std::make_pair(1920, 1080), std::make_pair(1080, 1920), std::make_pair(3001, 997)}) {
                const layout::Mapping now = layout::Map(vw, vh, c, w, s);
                const float cw = (float)(c.right - c.left), ch = (float)(c.bottom - c.top);
                float ww = cw, hh = ch;
                if (s != Scaling::Stretch) {
                    const float sx = cw / (float)vw, sy = ch / (float)vh;
                    const float k = s == Scaling::Fill ? std::max(sx, sy) : std::min(sx, sy);
                    ww = (float)vw * k;
                    hh = (float)vh * k;
                }
                const float left = (float)(c.left - w.left) + (cw - ww) * 0.5f, top = (float)(c.top - w.top) + (ch - hh) * 0.5f;
                CHECK(now.scaleX == 1.0f / ww && now.scaleY == 1.0f / hh && now.offsetX == -left / ww && now.offsetY == -top / hh);
                // A focal point said in the middle is the same as none.
                const layout::Mapping said = layout::Map(vw, vh, c, w, s, Focus{0.5f, 0.5f});
                CHECK(said.offsetX == now.offsetX && said.offsetY == now.offsetY);
            }
}

// A 16:9 wallpaper on a portrait display: fill crops it from the sides, and the focal point comes to
// the middle of the display where the picture allows, and otherwise as near it as the edges allow --
// always in view.
TEST(AFocalPointStaysInViewOnAPortraitDisplay) {
    // 1920 x 1080 filling 1080 x 1920: scaled to 3413.3 x 1920.
    const placement::Placed middle = placement::Place(1920, 1080, 1080, 1920, Scaling::Fill);
    CHECK(Near(middle.width, 3413.333) && Near(middle.left, (1080 - 3413.333) / 2) && middle.top == 0);
    const placement::Placed third = placement::Place(1920, 1080, 1080, 1920, Scaling::Fill, Focus{0.3f, 0.5f});
    CHECK(Near(Lands(third, 0.3, true), 540, 0.05));  // in the middle
    // Near the edge: as far as the picture goes, the point still on the display.
    const placement::Placed edge = placement::Place(1920, 1080, 1080, 1920, Scaling::Fill, Focus{0.05f, 0.5f});
    CHECK(edge.left == 0 && Near(Lands(edge, 0.05, true), 170.67, 0.05));
    const placement::Placed right = placement::Place(1920, 1080, 1080, 1920, Scaling::Fill, Focus{1.0f, 0.5f});
    CHECK(Near(right.left, 1080 - 3413.333) && Near(Lands(right, 1.0, true), 1080, 0.05));
    // Up and down there is nothing to crop: the vertical focal point changes nothing.
    CHECK(placement::Place(1920, 1080, 1080, 1920, Scaling::Fill, Focus{0.3f, 0.1f}).top == 0);
}

// A 16:9 wallpaper on a 21:9 display is cropped at the top and bottom instead.
TEST(AFocalPointStaysInViewOnAnUltrawideDisplay) {
    // 1920 x 1080 filling 3440 x 1440: scaled to 3440 x 1935.
    const placement::Placed high = placement::Place(1920, 1080, 3440, 1440, Scaling::Fill, Focus{0.9f, 0.6f});
    CHECK(high.left == 0 && Near(high.height, 1935));
    CHECK(Near(Lands(high, 0.6, false), 720, 0.05));
    const placement::Placed top = placement::Place(1920, 1080, 3440, 1440, Scaling::Fill, Focus{0.5f, 0.1f});
    CHECK(top.top == 0 && Near(Lands(top, 0.1, false), 193.5, 0.05));
    const placement::Placed bottom = placement::Place(1920, 1080, 3440, 1440, Scaling::Fill, Focus{0.5f, 0.95f});
    CHECK(Near(bottom.top, 1440 - 1935) && Lands(bottom, 0.95, false) <= 1440);
}

// Spanning, the canvas is the wall: the focal point is kept in view on the wall, as near its middle
// as it can be.
TEST(AFocalPointStaysInViewOnAWallOfDisplays) {
    // Two 1920 x 1080 displays side by side, and a 16:9 wallpaper: scaled to 3840 x 2160.
    const placement::Placed wall = placement::Place(1920, 1080, 3840, 1080, Scaling::Fill, Focus{0.2f, 0.25f});
    CHECK(wall.left == 0 && Near(wall.width, 3840) && Near(Lands(wall, 0.25, false), 540, 0.05));
    // Three portrait displays side by side (3240 x 1920) and an ultrawide picture: cut at the sides.
    const placement::Placed three = placement::Place(5120, 1440, 3240, 1920, Scaling::Fill, Focus{0.7f, 0.5f});
    CHECK(three.top == 0 && Near(Lands(three, 0.7, true), 1620, 0.05));
    // The logon screen's mapping of each display's part of the wall agrees with it: the wall's left
    // display sees the picture start where Place says, and the right one the rest.
    const RECT canvas{0, 0, 3840, 1080}, left{0, 0, 1920, 1080}, right{1920, 0, 3840, 1080};
    const Focus f{0.2f, 0.25f};
    const layout::Mapping a = layout::Map(1920, 1080, canvas, left, Scaling::Fill, f), b = layout::Map(1920, 1080, canvas, right, Scaling::Fill, f);
    // Where the focal point is on each display: u = (x * scale + offset) is the point's own 0.2.
    CHECK(Near((0.25 - a.offsetY) / a.scaleY, 540, 0.1));
    CHECK(Near((0.2 - a.offsetX) / a.scaleX, 0.2 * 3840, 0.1) && Near((0.2 - b.offsetX) / b.scaleX, 0.2 * 3840 - 1920, 0.1));
}

// However the shapes and the point, fill keeps the point on the canvas and the canvas covered; fit
// and stretch ignore the point.
TEST(AFocalPointIsAlwaysInViewAndTheCanvasCovered) {
    const double shapes[][2] = {{1920, 1080}, {1080, 1920}, {3440, 1440}, {5120, 1440}, {1000, 1000}, {1366, 768}, {800, 1280}};
    for (const auto &pic : shapes)
        for (const auto &can : shapes)
            for (float fx : {0.0f, 0.1f, 0.33f, 0.5f, 0.77f, 1.0f})
                for (float fy : {0.0f, 0.42f, 1.0f}) {
                    const placement::Placed p = placement::Place(pic[0], pic[1], can[0], can[1], Scaling::Fill, Focus{fx, fy});
                    const double x = Lands(p, fx, true), y = Lands(p, fy, false);
                    CHECK(x >= -1e-6 && x <= can[0] + 1e-6 && y >= -1e-6 && y <= can[1] + 1e-6);
                    CHECK(p.left <= 1e-6 && p.top <= 1e-6 && p.left + p.width >= can[0] - 1e-6 && p.top + p.height >= can[1] - 1e-6);
                    for (Scaling s : {Scaling::Fit, Scaling::Stretch}) {
                        const placement::Placed q = placement::Place(pic[0], pic[1], can[0], can[1], s, Focus{fx, fy});
                        const placement::Placed c = placement::Place(pic[0], pic[1], can[0], can[1], s);
                        CHECK(q.left == c.left && q.top == c.top && q.width == c.width && q.height == c.height);
                    }
                }
}

// theme.xml says it on <wallpaper> in format 2, and only when it is not the middle; settings.ini
// overrides it per theme.
TEST(ThemesSayTheirFocalPoint) {
    theme::Theme t;
    CHECK(Parses(Theme("1", "<wallpaper ref=\"default\" fit=\"fill\"/>"), &t) && t.focus == Focus{});
    CHECK(theme::Normalize(t).find("focus") == std::string::npos && theme::Normalize(t).find("format=\"1\"") != std::string::npos);
    CHECK(Parses(Theme("2", "<wallpaper ref=\"default\" fit=\"fill\" focus=\"0.3,0.75\"/>"), &t) && t.focus == (Focus{0.3f, 0.75f}));
    // Written back as it came, and so a theme with one says format 2: an AnimeLogon from before
    // focal points then says the theme needs a newer one, rather than that it is damaged.
    const std::string text = theme::Normalize(t);
    CHECK(text.find("focus=\"0.3,0.75\"") != std::string::npos && text.find("format=\"2\"") != std::string::npos);
    theme::Theme again;
    CHECK(Parses(text, &again) && again.focus == t.focus);
    CHECK(!Parses(Theme("1", "<wallpaper ref=\"default\" fit=\"fill\" focus=\"0.3,0.75\"/>")));
    for (const char *bad : {"0.5", "0.5,", ",0.5", "-0.1,0.5", "0.5,1.2", "0.5;0.5", "0.5, 0.5", "a,b", "0.123456789,0.5", ""})
        CHECK(!Parses(Theme("2", std::string("<wallpaper ref=\"default\" fit=\"fill\" focus=\"") + bad + "\"/>")));
    CHECK(Parses(Theme("2", "<wallpaper ref=\"default\" fit=\"fit\" focus=\"0,1\"/>"), &t) && t.focus == (Focus{0.0f, 1.0f}));

    Focus f;
    CHECK(ParseFocus(L"0.25,0.5", &f) && f == (Focus{0.25f, 0.5f}) && FocusText(f) == L"0.25,0.5");
    CHECK(FocusText(Focus{0.3333333f, 0.6666667f}) == L"0.333,0.667");

    const Settings s = ParseSettings(L"theme = default\r\ntheme.default.focus = 0.2,0.8\r\ntheme.0123456789abcdef.focus = 2,0\r\n");
    CHECK(s.OverridesFor(L"default").focus == (Focus{0.2f, 0.8f}));
    CHECK(!s.OverridesFor(L"0123456789abcdef").focus);
    CHECK(SerializeSettings(s).find(L"theme.default.focus = 0.2,0.8") != std::wstring::npos);
    CHECK(ParseSettings(SerializeSettings(s)).OverridesFor(L"default").focus == (Focus{0.2f, 0.8f}));
    CHECK(theme::Edited(theme::Default(), s.OverridesFor(L"default")).focus == (Focus{0.2f, 0.8f}));
    CHECK(theme::Edited(theme::Default(), {}).focus == Focus{});
    // An AnimeLogon from before focal points reads settings.ini past the key as one it does not know.
    std::vector<std::wstring> problems;
    ParseSettings(L"theme = default\r\ntheme.default.focusing = 0.2,0.8\r\n", &problems);
    CHECK(problems.size() == 1);
}

namespace {

const std::wstring kFocusTheme = L"eeeeeeeeeeeeeeee", kPicture = L"ffffffffffffffff";

// One theme whose wallpaper is a picture of four vertical bands -- red, green, blue, white -- 400 x
// 100, so that which band shows says where the crop is.
class BandStore : public ThemeStore {
public:
    bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *why) const override {
        if (id == kDefaultTheme) return *t = theme::Default(), true;
        if (id != kFocusTheme) return false;
        return theme::Parse("<theme format=\"1\" name=\"B\"><wallpaper ref=\"ffffffffffffffff\" fit=\"fill\"/></theme>",
                            theme::Form::Installed, t, why);
    }
    bool LoadWallpaper(const std::wstring &, WallpaperInfo *, std::wstring *) const override { return false; }
    bool LoadComponent(const std::wstring &id, skin::Skin *s, std::wstring *) const override {
        if (id != kClockComponent) return false;
        *s = skin::Default();
        return true;
    }
};

class BandStores : public app::Stores {
public:
    BandStore store;
    std::vector<WallpaperInfo> wallpapers;
    const ThemeStore &Store() const override { return store; }
    std::vector<ThemeEntry> Themes() const override { return {{kDefaultTheme, L"默认", L"AnimeLogon", true}, {kFocusTheme, L"B", L"", false}}; }
    std::vector<WallpaperInfo> Wallpapers() const override { return wallpapers; }
    std::vector<ComponentEntry> Components() const override { return {{kClockComponent, L"时钟", L"AnimeLogon", true}}; }
    Settings ReadSettings() const override { return ParseSettings(L"theme = " + kFocusTheme + L"\r\n"); }
    bool WriteSettings(const std::wstring &) const override { return true; }
};

// Which band the picture shows at column x of its middle row: 0 red, 1 green, 2 blue, 3 white.
int Band(const Picture &p, UINT x) {
    const uint8_t *px = &p.bgra[((size_t)(p.height / 2) * p.width + x) * 4];
    if (px[0] > 200 && px[1] > 200 && px[2] > 200) return 3;
    return px[2] > 200 ? 0 : px[1] > 200 ? 1 : px[0] > 200 ? 2 : -1;
}

}  // namespace

// The settings app crops a picture by the same rule, in whole pixels; around the middle exactly as
// it always did. A square of the 4:1 picture shows one band, the band the focal point is in.
TEST(AppPicturesCropAroundTheFocalPoint) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"animelogon-bands-" + std::to_wstring(GetCurrentProcessId()) + L".bmp";
    std::vector<uint8_t> bgra(400 * 100 * 4);
    const uint8_t colours[4][3] = {{0, 0, 255}, {0, 255, 0}, {255, 0, 0}, {255, 255, 255}};
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 400; ++x)
            for (int c = 0; c < 3; ++c) bgra[((size_t)y * 400 + x) * 4 + c] = colours[x / 100][c];
    const std::vector<uint8_t> file = bitmap::Build(400, 100, bgra.data(), bgra.size());
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    const bool written = h != INVALID_HANDLE_VALUE && WriteFile(h, file.data(), (DWORD)file.size(), &wrote, nullptr) && wrote == file.size();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    CHECK(written);
    BandStores stores;
    WallpaperInfo w;
    w.id = kPicture;
    w.kind = WallpaperKind::Image;
    w.imagePath = path;
    w.width = 400;
    w.height = 100;
    stores.wallpapers.push_back(w);
    app::Library library(stores);
    app::Pictures pictures(library);
    Picture p;
    // Square: the picture scaled to 400 x 100 -> 64 tall is 256 wide, a quarter of it shown.
    CHECK(pictures.Wallpaper(kPicture, Scaling::Fill, 64, 64, &p, L"", Focus{0.125f, 0.5f}) && Band(p, 32) == 0);
    CHECK(pictures.Wallpaper(kPicture, Scaling::Fill, 64, 64, &p, L"", Focus{0.375f, 0.5f}) && Band(p, 32) == 1);
    CHECK(pictures.Wallpaper(kPicture, Scaling::Fill, 64, 64, &p, L"", Focus{0.625f, 0.5f}) && Band(p, 32) == 2);
    CHECK(pictures.Wallpaper(kPicture, Scaling::Fill, 64, 64, &p, L"", Focus{0.875f, 0.5f}) && Band(p, 32) == 3);
    // Past the end, as far as the picture goes: the white band at the right edge, red at the left.
    CHECK(pictures.Wallpaper(kPicture, Scaling::Fill, 64, 64, &p, L"", Focus{1.0f, 0.5f}) && Band(p, 60) == 3 && Band(p, 4) == 3);
    CHECK(pictures.Wallpaper(kPicture, Scaling::Fill, 64, 64, &p, L"", Focus{0.0f, 0.5f}) && Band(p, 4) == 0 && Band(p, 60) == 0);
    // The middle: centred, the seam between green and blue in the middle of the square.
    CHECK(pictures.Wallpaper(kPicture, Scaling::Fill, 64, 64, &p) && Band(p, 16) == 1 && Band(p, 48) == 2);
    // Fit ignores the focal point.
    Picture a, b;
    CHECK(pictures.Wallpaper(kPicture, Scaling::Fit, 64, 64, &a) && pictures.Wallpaper(kPicture, Scaling::Fit, 64, 64, &b, L"", Focus{0.0f, 0.0f}) &&
          a.bgra == b.bgra);
    // The theme's own focal point, through the theme's picture.
    theme::Theme t = library.Edited(kFocusTheme);
    t.focus = Focus{0.875f, 0.5f};
    CHECK(pictures.Theme(t, 64, 64, app::Draw::WallpaperOnly, &p) && Band(p, 32) == 3);
    DeleteFileW(path.c_str());
    if (SUCCEEDED(co)) CoUninitialize();
}

// The theme page sets it on the open theme: kept to thousandths, an override only where it differs
// from the theme's own, a step to undo; another wallpaper starts in the middle.
TEST(AppLibrarySetsTheFocalPoint) {
    BandStores stores;
    WallpaperInfo w;
    w.id = kPicture;
    w.kind = WallpaperKind::Image;
    w.width = 400;
    w.height = 100;
    stores.wallpapers.push_back(w);
    app::Library library(stores);
    CHECK(library.Open(kFocusTheme));
    CHECK(library.SetFocus(Focus{0.31249f, 0.7f}, 0) && library.Edited(kFocusTheme).focus == (Focus{0.312f, 0.7f}));
    CHECK(library.settings().OverridesFor(kFocusTheme).focus && library.Modifications(kFocusTheme) == 1);
    CHECK(!library.SetFocus(Focus{1.5f, 0.5f}, 0));
    // Back to the theme's own: no override left.
    CHECK(library.SetFocus(Focus{0.5f, 0.5f}, 0) && !library.settings().OverridesFor(kFocusTheme).focus);
    CHECK(library.Undo() && library.Edited(kFocusTheme).focus == (Focus{0.312f, 0.7f}));
    // One gesture, one step.
    CHECK(library.SetFocus(Focus{0.1f, 0.1f}, 7) && library.SetFocus(Focus{0.2f, 0.2f}, 7));
    CHECK(library.Undo() && library.Edited(kFocusTheme).focus == (Focus{0.312f, 0.7f}));
    // Another wallpaper: the point was of the other picture.
    CHECK(library.SetWallpaper(L"default") && library.Edited(kFocusTheme).focus == Focus{});
    CHECK(library.Undo() && library.Edited(kFocusTheme).focus == (Focus{0.312f, 0.7f}));
}
