// The stills of scenes that follow the time of day (overlay/src/momentstills.h): when a frame is looked at, what counts as
// looking alike, and one drawn over by the renderer that is kept for the lock, in a library of the test's own.
#include "check.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/layers.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/signin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "bake.h"
#include "momentstills.h"
#include "picture.h"
#include "plan.h"
#include "presenter.h"
#include "scenes.h"
#include "scenestills.h"
#include "scratch.h"

using namespace animelogon;
using namespace momentstills;

namespace {

std::vector<uint8_t> Plain(int width, int height, uint8_t b, uint8_t g, uint8_t r, uint8_t a = 255) {
    std::vector<uint8_t> p((size_t)width * height * 4);
    for (size_t i = 0; i < p.size(); i += 4) p[i] = b, p[i + 1] = g, p[i + 2] = r, p[i + 3] = a;
    return p;
}

std::wstring Scratch() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    return dir + L"\\animelogon-moments-" + RandomHex(6);
}

bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) { return scratch::WriteFileBytes(path, bytes.data(), bytes.size()); }
bool Write(const std::wstring &path, const std::string &text) { return scratch::WriteFileBytes(path, text.data(), text.size()); }

// As if the file had been written half a day ago.
void HalfADayOld(const std::wstring &path) {
    const HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER at{{now.dwLowDateTime, now.dwHighDateTime}};
    at.QuadPart -= 12ull * 3600 * 10000000;
    const FILETIME then{at.LowPart, at.HighPart};
    CHECK(h != INVALID_HANDLE_VALUE && SetFileTime(h, nullptr, nullptr, &then));
    CloseHandle(h);
}

struct Library {
    std::wstring box = Scratch();
    std::wstring scene, theme;
    Library(const std::string &body, const std::string &components) {
        CreateDirectoryW(box.c_str(), nullptr);
        paths::UseSandbox(box);
        const std::vector<uint8_t> pixels = Plain(320, 180, 0, 0, 0), still = bitmap::Build(320, 180, pixels.data(), pixels.size());
        WallpaperInfo w;
        w.id = scene = NewWallpaperId();
        w.kind = WallpaperKind::Scene;
        w.name = w.sourceName = L"s.alscene";
        w.importedAt = L"2026-12-13T12:00:00";
        w.width = 320;
        w.height = 180;
        w.sceneTrialWidth = 640;
        w.sceneTrialHeight = 360;
        w.sceneFps = 60;
        w.sceneScale = 100;
        w.sceneP95Us = 500;
        w.sha256 = Sha256Of(still.data(), still.size());
        paths::CreateDirectories(WallpaperDir(w.id));
        paths::CreateDirectories(StillsDir());
        paths::CreateDirectories(signin::Dir());
        Write(WallpaperDir(w.id) + L"\\scene.xml", "<scene format=\"3\" name=\"s\" width=\"320\" height=\"180\">" + body + "</scene>");
        Write(WallpaperDir(w.id) + L"\\still.bmp", still);
        Write(WallpaperInfoPath(w.id), ToUtf8(SerializeWallpaperInfo(w)));
        theme = NewThemeId();
        paths::CreateDirectories(ThemeDir(theme));
        Write(ThemeDir(theme) + L"\\theme.xml",
              "<theme format=\"3\" name=\"T\"><wallpaper ref=\"" + ToUtf8(w.id) + "\" fit=\"fill\"/>" + components + "</theme>");
    }
    ~Library() {
        paths::UseSandbox(L"");
        secure::RemoveTree(box);
    }
    plan::Plan Plan() const {
        Settings s;
        s.theme = theme;
        MonitorInfo m;
        m.rect = {0, 0, 640, 360};
        m.primary = true;
        m.key = L"00000000000000aa";
        return plan::Build(s, {m}, DiskStore());
    }
};

// What a scene that is as light as the day is far looks like now, 0 to 255: from black at midnight to white a day later.
double Now() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    return (t.wHour * 60 + t.wMinute) / 1440.0 * 255;
}
double Middle(const picture::Image &i) { return i.bgra.empty() ? -1 : i.bgra[((size_t)i.height / 2 * i.width + i.width / 2) * 4]; }

}  // namespace

TEST(AStillOfTheMomentIsLookedAtSoonAfterMuchHasMoved) {
    Rhythm r;
    // Nothing has moved: never. The first time something has: at once.
    CHECK(!r.Due(0, 1000000) && r.Due(1e-6, 5000) && r.Due(1, 5000));
    r.Looked(5000);
    CHECK(!r.Due(1, 5000 + Rhythm::kSoonMs - 1) && r.Due(1, 5000 + Rhythm::kSoonMs) && r.Due(Rhythm::kMuch, 5000 + Rhythm::kSoonMs));
    CHECK(!r.Due(Rhythm::kMuch / 2, 5000 + Rhythm::kLaterMs - 1) && r.Due(Rhythm::kMuch / 2, 5000 + Rhythm::kLaterMs));
    CHECK(!r.Due(0, 5000 + 100 * Rhythm::kLaterMs));
}

TEST(TwoStillsLookAlikeUntilACellOfThemDoesNot) {
    std::vector<uint8_t> a = Plain(640, 360, 40, 80, 120);
    const Look look = LookOf(a.data(), 640, 360);
    CHECK(Differ(look, look) == 0 && std::abs(look.cells[0] - 40) < 0.01 && std::abs(look.cells[2] - 120) < 0.01);
    // The same at another size; one much smaller than the grid is no worse.
    CHECK(Differ(look, LookOf(Plain(1920, 1080, 40, 80, 120).data(), 1920, 1080)) < 0.01);
    CHECK(Differ(look, LookOf(Plain(3, 2, 40, 80, 120).data(), 3, 2)) < 0.01);
    // A patch a thirty-second of the width wide counts as it is, however little that is of the whole.
    for (int y = 100; y < 140; ++y)
        for (int x = 200; x < 240; ++x) a[((size_t)y * 640 + x) * 4 + 1] = 200;
    CHECK(Differ(look, LookOf(a.data(), 640, 360)) > 100);
}

TEST(AFrameAndItsPiecesMakeTheWholeStill) {
    // Half covering, all light, and nothing at all.
    const auto under = Plain(4, 2, 100, 100, 100), half = Plain(4, 2, 50, 0, 0, 128), light = Plain(4, 2, 200, 10, 0, 0), none = Plain(4, 2, 0, 0, 0, 0);
    const std::vector<uint8_t> whole = Whole({under, half, light, none});
    CHECK(whole.size() == 32 && std::abs(whole[0] - 255) < 2 && std::abs(whole[1] - 60) < 2 && std::abs(whole[2] - 50) < 2);
    CHECK(Whole({under}) == under && Whole({}).empty() && Whole({under, Plain(2, 2, 0, 0, 0)}).empty());
}

TEST(AStillIsMadeSmallerByTheMeanOfItsPixels) {
    int w = 4, h = 2;
    std::vector<uint8_t> p = Plain(4, 2, 0, 0, 0);
    p[0] = p[4 * 4] = 200;  // the left column's blue
    const std::vector<uint8_t> out = Smaller(p, &w, &h, 2, 1);
    CHECK(w == 2 && h == 1 && out.size() == 8 && out[0] == 100 && out[4] == 0 && out[3] == 255);
    // To a size that is no whole part of it, and never larger.
    w = 1920, h = 1200;
    const std::vector<uint8_t> third = Smaller(Plain(1920, 1200, 7, 8, 9, 100), &w, &h, 1707, 1067);
    CHECK(w == 1707 && h == 1067 && third.size() == (size_t)1707 * 1067 * 4 && third[4] == 7 && third[third.size() - 1] == 100);
    w = 4, h = 2;
    CHECK(Smaller(p, &w, &h, 4, 2) == p && Smaller(p, &w, &h, 8, 8) == p && w == 4 && h == 2);
}

// From end to end but for the screen: a still half a day old is drawn over by the renderer kept for the lock, with the
// pieces it is wanted in, and the background given to Windows follows it; then nothing more is written.
TEST(AStillOfAnotherTimeOfDayIsDrawnOverAsTheSceneLooksNow) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (const bool divided : {false, true}) {
        Library library("<fill id=\"night\" color=\"#000000\"/><fill id=\"day\" color=\"#FFFFFF\"><drive property=\"opacity\" by=\"clock.day\" from=\"0\" to=\"1\"/></fill>",
                        divided ? "<component id=\"a\" ref=\"clock\"/><layer id=\"day\" name=\"Day\"/>" : "");
        plan::Plan p = library.Plan();
        CHECK(p.displays.size() == 1);
        if (p.displays.size() != 1) return;
        const std::wstring still = p.displays[0].wallpaper.momentStill;
        CHECK(!still.empty() && p.displays[0].wallpaper.stillParts.size() == (divided ? 2u : 0u));
        // One nobody could take for the scene at any time.
        const std::vector<uint8_t> wrong = Plain(320, 180, 255, 0, 255);
        Write(still, bitmap::Build(320, 180, wrong.data(), wrong.size()));
        HalfADayOld(still);
        for (const std::wstring &part : p.displays[0].wallpaper.stillParts) Write(part, bitmap::BuildPiece(320, 180, wrong.data(), wrong.size()));
        p = library.Plan();
        CHECK(p.displays[0].wallpaper.path == still && p.displays[0].wallpaper.hasStillParts == divided);

        Presenter presenter;
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        std::wstring why;
        if (!scene::Device(&device, &why) || !presenter.UseDevice(device.Get())) {
            std::printf("  skipped: no graphics card\n");
            break;
        }
        WallpaperHealth health;
        Scenes scenes(health);
        scenes.Prepare(presenter, p);
        MomentStills stills;
        stills.Keep(p);
        CHECK(!stills.Empty() && stills.Stale().empty());
        const auto turn = [&](MomentStills &of, ULONGLONG most, bool live = false, const std::wstring &given = {}) {
            for (const ULONGLONG until = GetTickCount64() + most; GetTickCount64() < until; Sleep(5)) {
                scenes.Tick({}, false, 60, kFpsDisplay);
                if (of.Tick(scenes, live ? nullptr : &presenter, true)) return true;
                if (scenes.Static(p.displays[0].wallpaper.id) || (!given.empty() && presenter.Given(given))) break;
                if (!of.Busy()) of.Soon();
            }
            return false;
        };
        const bool drawn = turn(stills, 20000);
        if (!drawn && scenes.Static(p.displays[0].wallpaper.id)) {
            std::printf("  skipped: the renderer could not start here\n");
            break;
        }
        CHECK(drawn);
        const double now = Now();
        picture::Image image;
        CHECK(picture::ReadImage(still, &image, &why) && image.width == 320 && image.height == 180 && std::abs(Middle(image) - now) < 3);
        if (divided) {
            std::vector<uint8_t> under, over;
            CHECK(secure::ReadFileBytes(p.displays[0].wallpaper.stillParts[0], &under, 1 << 20) && secure::ReadFileBytes(p.displays[0].wallpaper.stillParts[1], &over, 1 << 20));
            CHECK(under.size() == over.size() && under.size() == bitmap::kHeaderBytes + 320 * 180 * 4);
            if (under.size() == over.size() && over.size() > bitmap::kHeaderBytes + 4)
                CHECK(under[bitmap::kHeaderBytes] == 0 && std::abs(over[bitmap::kHeaderBytes] - now) < 3 && std::abs(over[bitmap::kHeaderBytes + 3] - now) < 3);
        }
        signin::Want want;
        const bool handed = signin::Load(&want, &why);
        if (!handed) std::wprintf(L"  %s\n", why.c_str());
        CHECK(handed && want.key.find(L" written ") != std::wstring::npos && GetFileAttributesW(want.image.c_str()) != INVALID_FILE_ATTRIBUTES);
        // It looks as it should now.
        CHECK(!turn(stills, 1500));
        signin::Want after;
        CHECK(signin::Load(&after, &why) && after.key == want.key);
        // The picture for the whole computer is a copy of it, which stays as the scene moves on.
        const std::wstring computer = bake::ForComputer(p.displays[0]);
        CHECK(!computer.empty() && computer != want.image && GetFileAttributesW(computer.c_str()) != INVALID_FILE_ATTRIBUTES);
        // Drawn over once more, the picture handed over before is gone: there is one of a scene.
        Write(still, bitmap::Build(320, 180, wrong.data(), wrong.size()));
        HalfADayOld(still);
        MomentStills again;
        again.Keep(p);
        CHECK(turn(again, 10000) && signin::Load(&after, &why) && after.key != want.key && GetFileAttributesW(after.image.c_str()) != INVALID_FILE_ATTRIBUTES &&
              GetFileAttributesW(want.image.c_str()) == INVALID_FILE_ATTRIBUTES);
        CHECK(bake::ForComputer(p.displays[0]) == computer && GetFileAttributesW(computer.c_str()) != INVALID_FILE_ATTRIBUTES);
        // One that is a little off: at the desktop the presenter is given the new one and nothing is written; once the
        // screen is up the file follows, at once.
        const uint8_t off = (uint8_t)(now < 128 ? now + 8 : now - 8);
        const std::vector<uint8_t> close = Plain(320, 180, off, off, off);
        Write(still, bitmap::Build(320, 180, close.data(), close.size()));
        HalfADayOld(still);
        const std::wstring held = divided ? p.displays[0].wallpaper.stillParts[0] : still;
        again.Load(presenter);
        MomentStills third;
        third.Keep(p);
        const parkedplan::Stamp file = parkedplan::StampOf(still);
        CHECK(!presenter.Given(held) && !turn(third, 10000, false, held) && presenter.Given(held) && parkedplan::StampOf(still) == file);
        third.Load(presenter);
        CHECK(presenter.Given(held));
        CHECK(turn(third, 10000, true) && parkedplan::StampOf(still) != file && picture::ReadImage(still, &image, &why) && std::abs(Middle(image) - Now()) < 3);
        third.Load(presenter);
        CHECK(!presenter.Given(held) && !turn(third, 1000, true));
    }
    CoUninitialize();
}

// Windows is slow with a picture named for the whole computer that it has not seen: a plugin's theme keeps the one it has
// while its engine goes from room to room, and gets another with other values, another look or another theme.
TEST(ThePictureForTheWholeComputerStaysWhileAPluginChangesRooms) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // the pictures are encoded through WIC
    Library library("", "");
    plan::Display d;
    d.themeId = library.theme;
    d.rect = d.canvas = {0, 0, 320, 180};
    d.wallpaper.source = plan::Source::Plugin;
    d.wallpaper.id = library.scene;
    d.wallpaper.pluginVersion = L"1.0";
    d.wallpaper.values[L"light"] = L"1";
    const auto room = [&](long revision, uint8_t shade) {
        d.wallpaper.path = d.wallpaper.ownStill = PluginStillPath(d.themeId, d.wallpaper.id, d.wallpaper.pluginVersion, revision, d.wallpaper.values);
        const std::vector<uint8_t> pixels = Plain(320, 180, shade, shade, shade);
        Write(d.wallpaper.path, bitmap::Build(320, 180, pixels.data(), pixels.size()));
    };
    const auto there = [](const std::wstring &path) { return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; };
    std::wstring why;
    signin::Want one, two;
    room(1, 40);
    CHECK(bake::ForComputer(d).empty());  // nothing baked yet
    CHECK(bake::Of(d) && signin::Load(&one, &why));
    const std::wstring first = bake::ForComputer(d);
    CHECK(there(first));
    // Enough rooms for the ones before to be deleted from the agent's pictures.
    for (long r = 2; r < 2 + (long)signin::kKeep + 2; ++r) {
        room(r, (uint8_t)(40 + r));
        CHECK(bake::ForComputer(d) == first && bake::Of(d) && bake::ForComputer(d) == first);
    }
    CHECK(signin::Load(&two, &why) && two.image != one.image && there(two.image) && !there(one.image) && there(first));
    // Other values: none until the background is baked with them.
    d.wallpaper.values[L"light"] = L"2";
    room(20, 90);
    CHECK(bake::ForComputer(d).empty() && bake::Of(d));
    const std::wstring lit = bake::ForComputer(d);
    CHECK(there(lit) && lit != first);
    d.wallpaper.blur = 2;
    CHECK(bake::ForComputer(d).empty() && bake::Of(d));
    const std::wstring blurred = bake::ForComputer(d);
    CHECK(there(blurred) && blurred != lit);
    bake::KeepForComputer(blurred);
    CHECK(there(blurred) && !there(lit) && !there(first) && signin::Load(&two, &why) && there(two.image));
    bake::KeepForComputer({});
    CHECK(!there(blurred) && there(two.image));
    CoUninitialize();
}
