// Web wallpapers on the logon screen: the theme setting that lets one take clicks, the plan that shows
// one by its still and then its page, its sound in the theme's music, the stills drawn with a theme's
// values, the counts of locks it failed on -- and, with the runtime, a run that comes in over its
// still, takes the pointer and clicks as its theme says, plays its sound and is counted when it fails.
#include "check.h"
#include "containers.h"
#include "heldfile.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>

#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/library.h"
#include "animelogon/music.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "animelogon/webhost.h"
#include "animelogon/webpak.h"
#include "animelogon/websettings.h"
#include "plan.h"
#include "wallhealth.h"
#include "webwalls.h"

using namespace animelogon;
using Microsoft::WRL::ComPtr;

namespace {

const std::wstring kWeb = L"7e7e7e7e7e7e7e7e";
const std::wstring kTheme = L"7a7a7a7a7a7a7a7a";

// A new directory under the temporary folder, for a sandbox's data.
std::wstring Scratch() {
    wchar_t temp[MAX_PATH + 1];
    GetTempPathW(ARRAYSIZE(temp), temp);
    std::wstring dir = temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-test-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring TempDir(const wchar_t *name) {
    wchar_t base[MAX_PATH]{};
    GetTempPathW(MAX_PATH, base);
    const std::wstring dir = std::wstring(base) + L"animelogon-" + name + L"-" + std::to_wstring(GetCurrentProcessId());
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

void Put(const std::wstring &path, const std::string &bytes) {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}

// A page's settings.xml: one toggle, `glow`, off unless set.
const char kSettings[] = R"(<web-settings format="1">
  <toggle id="glow" name="glow" label="Glow" default="false"/>
</web-settings>
)";

class Store : public ThemeStore {
public:
    std::map<std::wstring, std::string> themes;
    std::map<std::wstring, WallpaperInfo> wallpapers;
    std::set<std::wstring> pictures;
    bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *why) const override {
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
        return ::animelogon::LoadComponent(id, component, why);
    }
    bool HasPicture(const std::wstring &path) const override { return pictures.count(path) != 0; }
    std::map<std::wstring, std::wstring> stills;  // library file id -> path
    bool LoadStill(const std::wstring &id, std::wstring *path) const override {
        const auto it = stills.find(id);
        if (it == stills.end()) return false;
        *path = it->second;
        return true;
    }
};

// A store with one theme showing web wallpaper kWeb, whose files are in `dir`.
Store WebStore(const std::wstring &dir) {
    Store store;
    WallpaperInfo w;
    w.id = kWeb;
    w.kind = WallpaperKind::Web;
    w.width = 320;
    w.height = 180;
    w.webEntry = L"index.html";
    w.webPakPath = dir + L"\\web.pak";
    w.webSettingsPath = dir + L"\\settings.xml";
    w.imagePath = dir + L"\\still.bmp";
    store.wallpapers[kWeb] = w;
    store.themes[kTheme] = "<theme format=\"1\" name=\"W\"><wallpaper ref=\"" + ToUtf8(kWeb) + "\" fit=\"fill\"/></theme>";
    Put(dir + L"\\settings.xml", kSettings);
    return store;
}

std::vector<MonitorInfo> OneMonitor(LONG width = 320, LONG height = 180) {
    MonitorInfo m;
    m.key = L"00000000000000aa";
    m.rect = {0, 0, width, height};
    m.primary = true;
    return {m};
}

}  // namespace

// theme.<id>.wallpaper_interactive: off unless set, read and written back, and given to the plan.
TEST(WebWallpaperTakesClicksOnlyWhereItsThemeSays) {
    std::vector<std::wstring> problems;
    Settings s = ParseSettings(L"theme." + kTheme + L".wallpaper_interactive = true\ntheme.bbbbbbbbbbbbbbbb.wallpaper_interactive = "
                                                     L"false\ntheme.cccccccccccccccc.wallpaper_interactive = sometimes\n",
                               &problems);
    CHECK(s.OverridesFor(kTheme).wallpaperInteractive == true);
    CHECK(s.OverridesFor(L"bbbbbbbbbbbbbbbb").wallpaperInteractive == false);
    CHECK(!s.OverridesFor(L"cccccccccccccccc").wallpaperInteractive);
    CHECK(std::count_if(problems.begin(), problems.end(), [](const std::wstring &p) {
              return p.find(L"wallpaper_interactive") != std::wstring::npos;
          }) == 1);
    const std::wstring written = SerializeSettings(s);
    CHECK(written.find(L"theme." + kTheme + L".wallpaper_interactive = true\r\n") != std::wstring::npos);
    CHECK(written.find(L"theme.bbbbbbbbbbbbbbbb.wallpaper_interactive = false\r\n") != std::wstring::npos);
    CHECK(ParseSettings(written).OverridesFor(kTheme).wallpaperInteractive == true);

    const std::wstring dir = TempDir(L"webplan");
    const Store store = WebStore(dir);
    s.theme = kTheme;
    CHECK(ResolveTheme(s, L"", store).wallpaperInteractive);
    CHECK(plan::Build(s, OneMonitor(), store).displays[0].wallpaper.interactive);
    s.themeOverrides[kTheme].wallpaperInteractive.reset();
    CHECK(!ResolveTheme(s, L"", store).wallpaperInteractive);
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// The plan shows a web wallpaper by its still -- still.bmp, or the one drawn with the theme's values
// once it is there -- with what its page needs; its sound is the page's own.
TEST(PlanShowsAWebWallpaperByItsStillThenItsPage) {
    const std::wstring dir = TempDir(L"webplan2");
    Store store = WebStore(dir);
    Settings s = ParseSettings(L"theme = " + kTheme + L"\n");
    plan::Plan p = plan::Build(s, OneMonitor(), store);
    const plan::Wallpaper *w = &p.displays[0].wallpaper;
    CHECK(w->source == plan::Source::Web && w->id == kWeb && w->path == dir + L"\\still.bmp");
    CHECK(w->webPak == dir + L"\\web.pak" && w->webEntry == L"index.html" && w->webSettings == dir + L"\\settings.xml");
    CHECK(w->sceneWidth == 320 && w->sceneHeight == 180 && w->values.empty() && w->ownStill.empty() && !w->interactive);
    CHECK(plan::Describe(p.displays[0]).find(L"web wallpaper " + kWeb) != std::wstring::npos);
    // The page makes its own sound, the theme's music unless it says otherwise.
    CHECK(p.music.soundTrack && p.music.path == dir + L"\\web.pak");
    // It never gives way to the built-in wallpaper: its still is what stays.
    std::vector<plan::Wallpaper> shown{*w};
    CHECK(plan::ShowBuiltInInstead(&shown, kWeb).empty() && shown[0].source == plan::Source::Web);

    // A value the page's settings take, and one they do not; the one that is the default is left out.
    s = ParseSettings(L"theme = " + kTheme + L"\ntheme." + kTheme + L".wallpaper.glow = true\ntheme." + kTheme +
                      L".wallpaper.nothing = 1\n");
    p = plan::Build(s, OneMonitor(), store);
    w = &p.displays[0].wallpaper;
    CHECK(w->values.size() == 1 && w->values.at(L"glow") == L"true");
    const std::wstring own = WebStillPath(kTheme, kWeb, w->values);
    CHECK(!own.empty() && w->ownStill == own && w->path == dir + L"\\still.bmp");
    store.pictures.insert(own);
    CHECK(plan::Build(s, OneMonitor(), store).displays[0].wallpaper.path == own);
    s = ParseSettings(L"theme = " + kTheme + L"\ntheme." + kTheme + L".wallpaper.glow = false\n");
    CHECK(plan::Build(s, OneMonitor(), store).displays[0].wallpaper.ownStill.empty());
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// theme.<id>.still: a still chosen from the preview, read and written back; where the library keeps it
// as a still, the plan shows it in place of the page's own and of the one drawn with the theme's values,
// and none is drawn; otherwise it is reported and the page's own stands.
TEST(WebWallpaperShowsTheStillItsThemeChose) {
    const std::wstring chosen(64, L'c');
    std::vector<std::wstring> problems;
    Settings s = ParseSettings(L"theme = " + kTheme + L"\ntheme." + kTheme + L".still = " + chosen + L"\ntheme." + kTheme +
                                   L".wallpaper.glow = true\ntheme.bbbbbbbbbbbbbbbb.still = picture.bmp\n",
                               &problems);
    CHECK(s.OverridesFor(kTheme).still == chosen && !s.OverridesFor(L"bbbbbbbbbbbbbbbb").still);
    CHECK(std::count_if(problems.begin(), problems.end(), [](const std::wstring &p) { return p.find(L".still") != std::wstring::npos; }) == 1);
    CHECK(SerializeSettings(s).find(L"theme." + kTheme + L".still = " + chosen + L"\r\n") != std::wstring::npos);

    const std::wstring dir = TempDir(L"webchosen");
    Store store = WebStore(dir);
    problems.clear();
    CHECK(ResolveTheme(s, L"", store, &problems).still.empty());
    CHECK(std::count_if(problems.begin(), problems.end(), [](const std::wstring &p) { return p.find(L".still") != std::wstring::npos; }) == 1);
    const std::wstring file = dir + L"\\" + chosen + L".bmp";
    store.stills[chosen] = file;
    CHECK(ResolveTheme(s, L"", store).still == file);
    store.pictures.insert(file);
    store.pictures.insert(WebStillPath(kTheme, kWeb, {{L"glow", L"true"}}));
    const plan::Wallpaper w = plan::Build(s, OneMonitor(), store).displays[0].wallpaper;
    CHECK(w.path == file && w.ownStill == file);
    // Gone back to the first frame: the one drawn with the values again.
    s.themeOverrides[kTheme].still.reset();
    CHECK(plan::Build(s, OneMonitor(), store).displays[0].wallpaper.path == WebStillPath(kTheme, kWeb, {{L"glow", L"true"}}));
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

TEST(WebStillsAreNamedByTheThemeAndValues) {
    const std::map<std::wstring, std::wstring> glow{{L"glow", L"true"}}, dim{{L"glow", L"false"}};
    CHECK(WebStillPath(kTheme, kWeb, {}).empty() && WebStillPath(L"no", kWeb, glow).empty());
    const std::wstring a = WebStillPath(kTheme, kWeb, glow), b = WebStillPath(kTheme, kWeb, dim);
    CHECK(!a.empty() && a != b && a == WebStillPath(kTheme, kWeb, glow));
    // In the stills a theme keeps one of, under the theme's name; not a scene's with the same values.
    CHECK(a.rfind(StillsDir() + L"\\" + kTheme + L"-", 0) == 0 && a != SceneStillPath(kTheme, kWeb, glow));
}

TEST(MusicOfAWebWallpaperIsItsPagesSound) {
    WallpaperInfo w;
    w.kind = WallpaperKind::Web;
    w.webPakPath = L"C:\\x\\web.pak";
    CHECK(music::SoundTrackOf(w) == L"C:\\x\\web.pak");
    theme::Theme t;
    const music::Music m = music::Resolve(t, nullptr, &w, nullptr);
    CHECK(m.videoHasSound && m.source == music::Source::Video && m.Plays());
    ThemeOverrides none;
    none.music = kMusicNone;
    CHECK(!music::Resolve(t, &none, &w, nullptr).Plays());
}

// A wallpaper that fails three locks in a row shows its still until it is changed; one that failed
// waits for somebody to be at the desktop; a lock it plays through starts the count again.
TEST(WallpaperHealthCountsLocksInARow) {
    const std::wstring id = L"7f00000000000001";
    WallpaperHealth health;
    plan::Plan p;
    plan::Display d;
    d.wallpaper.source = plan::Source::Web;
    d.wallpaper.id = id;
    p.displays.push_back(d);
    health.Keep(p);
    CHECK(health.Failures(id) == 0 && !health.Blocked(id));
    CHECK(health.Fail(id) == 1 && health.Blocked(id));
    // Counted once until the desktop: played through, it is not cleared while it is blocked.
    health.Played(id);
    CHECK(health.Failures(id) == 1);
    CHECK(health.Unlocked() && !health.Blocked(id) && !health.Unlocked());
    CHECK(health.Fail(id) == 2 && health.Unlocked() && health.Fail(id) == 3 && health.Unlocked() && health.Fail(id) == 3);
    health.Unlocked();
    health.Played(id);
    CHECK(health.Failures(id) == 0);
    health.Fail(id);
    // Not shown any more: forgotten, and shown again it starts afresh.
    health.Keep(plan::Plan{});
    CHECK(health.Failures(id) == 0 && !health.Blocked(id));
}

// scene-health.ini: lines from before the time and reason were kept still read; a reason keeps its
// commas, loses its line breaks and is cut to length; lines of the wrong shape are skipped.
TEST(WallpaperHealthFileReadsOldAndNewLines) {
    namespace wh = animelogon::wallhealth;
    const std::wstring a = L"7f00000000000001", b = L"7f00000000000002", c = L"7f00000000000003";
    auto entries = wh::Parse("7f00000000000001=2,1\n7f00000000000002=3,0,2026-12-03T09:30:00,web.exe stopped (code 5, at once)\r\n"
                             "nonsense\n7f00000000000003=4,0\nDEFAULT=1,0\n7f00000000000003=1,0,yesterday,why");
    CHECK(entries.size() == 3);
    CHECK(entries[a].failures == 2 && entries[a].blocked && entries[a].when.empty() && entries[a].why.empty());
    CHECK(entries[b].failures == 3 && !entries[b].blocked && entries[b].when == L"2026-12-03T09:30:00" &&
          entries[b].why == L"web.exe stopped (code 5, at once)");
    // A time of the wrong shape is no time; the reason stays.
    CHECK(entries[c].failures == 1 && entries[c].when.empty() && entries[c].why == L"why");
    CHECK(wh::Parse(wh::Serialize(entries)).size() == 3 && wh::Parse(wh::Serialize(entries))[b].why == entries[b].why);
    entries[a].why = L"first\nsecond " + std::wstring(400, L'x');
    const auto back = wh::Parse(wh::Serialize(entries));
    CHECK(back.at(a).why.size() == wh::kMaxWhy && back.at(a).why.compare(0, 13, L"first second ") == 0);
}

// A retry the settings app asks for (the file changed under the overlay) is taken in at the next lock;
// counts an overlay could not write (one that is not elevated) stand while the file is as it read it.
TEST(WallpaperHealthTakesInARetry) {
    namespace wh = animelogon::wallhealth;
    const std::wstring scratch = Scratch(), id = L"7f00000000000001", other = L"7f00000000000002";
    paths::UseSandbox(scratch + L"\\box\\");
    CHECK(paths::CreateDirectories(paths::DataDir()));
    {
        std::map<std::wstring, wh::Entry> file;
        file[id] = {3, false, L"2026-12-03T09:30:00", L"the page showed nothing within fifteen seconds"};
        file[other] = {1, true, L"2026-12-03T09:31:00", L"web.exe reached its memory limit"};
        Put(wh::Path(), wh::Serialize(file));
        WallpaperHealth health;
        plan::Plan p;
        for (const std::wstring &w : {id, other}) {
            plan::Display d;
            d.wallpaper.source = plan::Source::Web;
            d.wallpaper.id = w;
            p.displays.push_back(d);
        }
        health.Keep(p);
        CHECK(health.Failures(id) == 3 && !health.Blocked(id) && health.Failures(other) == 1 && health.Blocked(other));
        CHECK(health.Unlocked() && health.Fail(other, L"again") == 2);
        health.Keep(p);
        CHECK(health.Failures(other) == 2);
        // As --retry-wallpaper leaves it: the next lock tries it again; the rest is as the file says.
        file.erase(id);
        Put(wh::Path(), wh::Serialize(file));
        CHECK(health.Failures(id) == 3);  // read at a lock, not in between
        health.Keep(p);
        CHECK(health.Failures(id) == 0 && health.Failures(other) == 1 && health.Blocked(other));
    }
    paths::UseSandbox(L"");
    secure::RemoveTree(scratch);
}

TEST(PageShowsSomethingOnceNotOneColour) {
    std::vector<uint8_t> pixels(64 * 36 * 4, 0);
    for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
    std::vector<uint8_t> bmp = bitmap::Build(64, 36, pixels.data(), pixels.size());
    CHECK(!web::HasContent(bmp, 64, 36));
    // A shade no eye tells apart is still one colour; a dot that stands out is something.
    bmp[bitmap::kHeaderBytes + (size_t)(17 * 64 + 31) * 4] = 6;
    CHECK(!web::HasContent(bmp, 64, 36));
    bmp[bitmap::kHeaderBytes + (size_t)(17 * 64 + 31) * 4 + 1] = 200;
    CHECK(web::HasContent(bmp, 64, 36));
    CHECK(!web::HasContent({}, 64, 36));
}

namespace {

// With the runtime: a page that plays a tone, listens to what plays and turns green when pressed, as the
// web wallpaper of a theme in a library of its own, on a 320 x 180 display. Not `ready`, having said why,
// where web.exe cannot show it here.
struct WebWallsPage {
    std::wstring program, dir;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    Store store;
    bool ready = false;

    explicit WebWallsPage(const wchar_t *name) {
        program = web::Program();
        const std::wstring runtime = program.substr(0, program.find_last_of(L'\\')) + L"\\libcef.dll";
        if (GetFileAttributesW(program.c_str()) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(runtime.c_str()) == INVALID_FILE_ATTRIBUTES) {
            std::printf("  skipped: no CEF runtime beside web.exe (configure with -DANIMELOGON_WEB_RUNTIME=ON)\n");
            return;
        }
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                     D3D11_SDK_VERSION, &device, nullptr, &context))) {
            std::printf("  skipped: no hardware adapter\n");
            return;
        }
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC description{};
        if (FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&description)) ||
            (description.VendorId == 0x1414 && description.DeviceId == 0x8c)) {
            std::printf("  skipped: the Basic Render Driver cannot share textures with the sandbox\n");
            return;
        }
        CHECK(LetContainersRead(program.substr(0, program.find_last_of(L'\\'))));
        dir = TempDir(name);
        const std::wstring folder = dir + L"\\page";
        library::UseForTests(dir + L"\\library");
        std::filesystem::create_directories(dir + L"\\library");
        // Red, with a blue band across its top: a page with something on it shows at once, where one that is
        // one colour all over would wait eight seconds to be sure (web::Sight), of the fifteen a run has to
        // show something -- too few on a busy machine.
        Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%;background:#c00}</style></head>
<body><div style="height:20px;background:#00c"></div><script>
addEventListener('mousedown', function () { document.body.style.background = '#0c0'; });
wallpaperRegisterAudioListener(function () {});
addEventListener('load', function () {
  var a = new AudioContext(), o = a.createOscillator(), g = a.createGain();
  g.gain.value = 0.5; o.connect(g); g.connect(a.destination); o.start();
});
</script></body></html>)");
        std::wstring why;
        CHECK(webpak::Pack(folder, dir + L"\\web.pak", nullptr, &why));
        store = WebStore(dir);
        ready = true;
    }
    ~WebWallsPage() {
        if (dir.empty()) return;
        library::UseForTests(L"");
        std::error_code ignored;
        std::filesystem::remove_all(dir, ignored);
    }
    WebWallsPage(const WebWallsPage &) = delete;
    WebWallsPage &operator=(const WebWallsPage &) = delete;

    // Ending a run takes Chromium a moment, aside -- some seconds on a busy machine: then the runs'
    // directories are gone too.
    bool Ended() const {
        for (const ULONGLONG until = GetTickCount64() + 40000; GetTickCount64() < until; Sleep(50)) {
            size_t left = 0;
            std::error_code none;
            for (const auto &e : std::filesystem::directory_iterator(dir + L"\\library\\web-runs", none)) left += e.path().filename().wstring().rfind(L"web-", 0) == 0;
            if (left == 0) return true;
        }
        return false;
    }
};

}  // namespace

TEST(WebWallpaperComesInOverItsStillAndTakesClicksAsItsThemeSays) {
    const WebWallsPage page(L"webwalls");
    if (!page.ready) return;
    const ComPtr<ID3D11Device> &device = page.device;
    const ComPtr<ID3D11DeviceContext> &context = page.context;
    const Store &store = page.store;

    // The middle of the page as the screen would show it: blue, green, red.
    auto middle = [&](const Presenter::Picture &p, uint8_t *bgr) {
        if (!p.scene) return false;
        ComPtr<ID3D11Resource> resource;
        p.scene->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(resource.As(&texture))) return false;
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        d.BindFlags = 0;
        d.MiscFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return false;
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
        const uint8_t *px = (const uint8_t *)m.pData + (size_t)(d.Height / 2) * m.RowPitch + (size_t)(d.Width / 2) * 4;
        bgr[0] = px[0], bgr[1] = px[1], bgr[2] = px[2];
        context->Unmap(staging.Get(), 0);
        return true;
    };

    for (const bool interactive : {true, false}) {
        Settings s = ParseSettings(L"theme = " + kTheme + L"\n" +
                                   (interactive ? L"theme." + kTheme + L".wallpaper_interactive = true\n" : L""));
        const plan::Plan plan = plan::Build(s, OneMonitor(), store);
        const plan::Wallpaper &w = plan.displays[0].wallpaper;
        WallpaperHealth health;
        WebWalls webs(health);
        webs.Prepare(plan);
        webs.Power(false, false);
        CHECK(!webs.Static(kWeb));
        webs.Begin(device.Get(), web::kEnglish);
        CHECK(webs.Running() && webs.Sounds(kWeb));
        // Until the page shows something only the still is there; then it comes in over half a second.
        CHECK(webs.Picture(w).kind == Presenter::Picture::Kind::Scene && !webs.Picture(w).scene);
        const ULONGLONG until = GetTickCount64() + 30000;
        while (GetTickCount64() < until && webs.Picture(w).sceneMix <= 0) {
            webs.Tick(true, kFpsDisplay);
            Sleep(10);
        }
        Presenter::Picture p = webs.Picture(w);
        CHECK(p.scene && p.sceneW == 320 && p.sceneH == 180 && p.sceneMix > 0 && p.sceneMix <= 1);
        uint8_t bgr[3]{};
        CHECK(middle(p, bgr) && bgr[2] > 150 && bgr[1] < 60);
        for (int i = 0; i < 60; ++i, Sleep(10)) webs.Tick(true, kFpsDisplay);
        CHECK(webs.Picture(w).sceneMix == 1.0f);
        // Its sound comes as the page plays it, and it listens to what plays.
        std::vector<float> pcm(4800 * 2);
        size_t heard = 0;
        for (int i = 0; i < 300 && heard < 4800; ++i, Sleep(10)) {
            webs.Tick(true, kFpsDisplay);
            heard += webs.Audio(kWeb, pcm.data(), 4800);
        }
        CHECK(heard >= 4800);
        CHECK(webs.Listens());
        std::vector<float> tone(web::kHearingSamples);
        for (size_t i = 0; i < tone.size(); ++i) tone[i] = 0.25f * (float)std::sin(2.0 * 3.14159265358979323846 * 1000.0 * (double)i / 48000.0);
        webs.Hear(tone.data(), tone.data(), tone.size(), 48000.0f);

        // No pointer until the settings let it have one; then a press goes to the page only if its
        // theme lets it take clicks (it declares no regions: all of it).
        POINT at{160, 90};
        CHECK(!webs.Down(at));
        webs.SetInput(true);
        webs.Move(&at);
        CHECK(webs.Down(at) == interactive && webs.Holding() == interactive);
        webs.Up(at);
        CHECK(!webs.Holding());
        CHECK(!webs.Down(POINT{400, 90}));  // off the page
        bool green = false;
        for (int i = 0; i < 200 && !green; ++i, Sleep(10)) {
            webs.Tick(true, kFpsDisplay);
            green = middle(webs.Picture(w), bgr) && bgr[1] > 150 && bgr[2] < 60;
        }
        CHECK(green == interactive);

        // A lock it played through; then one it fails on, which leaves its still for the rest of the
        // lock and waits for the desktop.
        webs.End();
        CHECK(!webs.Running() && health.Failures(kWeb) == 0);
        webs.Prepare(plan);
        webs.Power(false, false);
        webs.Begin(device.Get(), web::kEnglish);
        webs.Fail(kWeb, L"a test");
        CHECK(webs.Static(kWeb) && !webs.Running() && !webs.Sounds(kWeb) && !webs.Picture(w).scene);
        CHECK(health.Failures(kWeb) == 1 && health.Blocked(kWeb));
        webs.End();
        webs.Prepare(plan);
        webs.Begin(device.Get(), web::kEnglish);
        CHECK(webs.Static(kWeb) && !webs.Running());
        webs.End();
        health.Unlocked();
        webs.Prepare(plan);
        webs.Begin(device.Get(), web::kEnglish);
        CHECK(!webs.Static(kWeb) && webs.Running());
        webs.End();
    }
    // A frame rate setting of the still picture for this power state: no run at all.
    {
        Settings s = ParseSettings(L"theme = " + kTheme + L"\nrender_fps = still\n");
        const plan::Plan plan = plan::Build(s, OneMonitor(), store);
        WallpaperHealth health;
        WebWalls webs(health);
        webs.Prepare(plan);
        webs.Power(false, false);
        webs.Begin(device.Get(), web::kEnglish);
        CHECK(webs.Static(kWeb) && !webs.Running());
        webs.End();
    }
    CHECK(page.Ended());
}

// Windows takes its time over web.exe, as it may while it starts: the screen goes on with the still and
// nothing has failed, however long that is; a screen that ends first does not wait for it, and one that
// stays gets its page once web.exe is there. It holds the build's own web.exe, which it cannot while
// another test runs it and which no other test can start while it does, so it runs with nothing beside it.
SERIAL_TEST(WebWallpaperStillBeingMadeHoldsNobody) {
    const WebWallsPage page(L"webwalls-held");
    if (!page.ready) return;
    const ComPtr<ID3D11Device> &device = page.device;
    for (const bool stays : {false, true}) {
        Settings s = ParseSettings(L"theme = " + kTheme + L"\n");
        const plan::Plan plan = plan::Build(s, OneMonitor(), page.store);
        const plan::Wallpaper &w = plan.displays[0].wallpaper;
        WallpaperHealth health;
        WebWalls webs(health);
        webs.Prepare(plan);
        webs.Power(false, false);
        // Not while a run still closes: held back as it starts a process of its own, it could not end.
        CHECK(page.Ended());
        HeldFile held(page.program);
        CHECK(held.held());
        ULONGLONG longest = 0;
        auto timed = [&](auto what) {
            const ULONGLONG before = GetTickCount64();
            what();
            longest = std::max(longest, GetTickCount64() - before);
        };
        timed([&] { webs.Begin(device.Get(), web::kEnglish); });
        CHECK(held.Wanted(5000));
        for (int i = 0; i < 70; ++i, Sleep(10)) timed([&] { webs.Tick(i < 5, kFpsDisplay); });
        CHECK(webs.Running() && !webs.Static(kWeb) && !webs.Picture(w).scene && health.Failures(kWeb) == 0);
        if (stays) {
            held.Release();
            for (const ULONGLONG until = GetTickCount64() + 30000; GetTickCount64() < until && webs.Picture(w).sceneMix <= 0; Sleep(10))
                webs.Tick(true, kFpsDisplay);
            CHECK(webs.Picture(w).scene && webs.Picture(w).sceneMix > 0);
        }
        timed([&] { webs.End(); });
        // Had any of them waited for web.exe, it would not be back before the holder lets go, after half a
        // minute; without waiting, one has taken more than two seconds on a busy machine.
        CHECK(longest < 10000);
        CHECK(!webs.Running() && health.Failures(kWeb) == 0);
    }
    CHECK(page.Ended());
}
