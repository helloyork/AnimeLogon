// Web wallpapers brought in (webimport.h) and installed (store.h): project.json read into settings,
// the video and sound web.exe cannot play counted, the staging checked again on the elevated side,
// the import directory on the install drive, and a folder imported end to end -- and, where the run
// names a folder of them (ANIMELOGON_WEB_IMPORT_FROM), Wallpaper Engine's own, each one installed and
// read back.
#include "check.h"
#include "containers.h"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/files.h"
#include "animelogon/i18n.h"
#include "animelogon/image.h"
#include "animelogon/library.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "animelogon/webhost.h"
#include "animelogon/webpak.h"
#include "animelogon/websettings.h"

#include "animelogon/package.h"
#include "commit.h"
#include "exporter.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"
#include "webimport.h"

using namespace animelogon;
namespace ws = animelogon::websettings;

namespace {

std::wstring ScratchIn(std::wstring base) {
    wchar_t longer[32768];
    const DWORD n = GetLongPathNameW(base.c_str(), longer, ARRAYSIZE(longer));
    if (n && n < ARRAYSIZE(longer)) base = longer;
    while (!base.empty() && base.back() == L'\\') base.pop_back();
    const std::wstring dir = base + L"\\animelogon-web-" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

std::wstring Scratch() {
    wchar_t temp[MAX_PATH + 1];
    GetTempPathW(ARRAYSIZE(temp), temp);
    return ScratchIn(temp);
}

// An import directory in the shape the elevated commands accept, under `root`.
std::wstring ImportDir(const std::wstring &root) {
    const std::wstring dir = root + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

bool Put(const std::wstring &path, const void *bytes, size_t size) {
    paths::CreateDirectories(path.substr(0, path.find_last_of(L'\\')));
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes, (DWORD)size, &wrote, nullptr) && wrote == size;
    CloseHandle(h);
    return ok;
}
bool Put(const std::wstring &path, const std::string &text) { return Put(path, text.data(), text.size()); }
bool Put(const std::wstring &path, const std::vector<uint8_t> &bytes) { return Put(path, bytes.data(), bytes.size()); }

std::vector<uint8_t> Get(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(path, &bytes, (size_t)1 << 30);
    return bytes;
}
std::string Text(const std::vector<uint8_t> &bytes) { return std::string(bytes.begin(), bytes.end()); }

// A canonical bitmap of one colour.
std::vector<uint8_t> Flat(int width, int height, uint8_t b, uint8_t g, uint8_t r) {
    std::vector<uint8_t> px((size_t)width * height * 4);
    for (size_t i = 0; i < px.size(); i += 4) px[i] = b, px[i + 1] = g, px[i + 2] = r, px[i + 3] = 255;
    return bitmap::Build(width, height, px.data(), px.size());
}

// The pixel at the middle of a canonical bitmap, B G R.
bool Middle(const std::vector<uint8_t> &bmp, uint8_t *b, uint8_t *g, uint8_t *r) {
    int width = 0, height = 0;
    if (!bitmap::ReadSize(bmp.data(), bmp.size(), bmp.size(), &width, &height)) return false;
    const size_t at = bitmap::kHeaderBytes + ((size_t)(height / 2) * width + width / 2) * 4;
    *b = bmp[at], *g = bmp[at + 1], *r = bmp[at + 2];
    return true;
}

// An MP4 box.
std::string Box(const char *type, const std::string &payload) {
    const uint32_t size = (uint32_t)(8 + payload.size());
    std::string out;
    for (int shift = 24; shift >= 0; shift -= 8) out += (char)(size >> shift);
    return out + std::string(type, 4) + payload;
}
// An MP4 with one track whose sample entry is `codec`.
std::string Mp4With(const char *codec) {
    const std::string entry = Box(codec, std::string(16, '\0'));
    const std::string stsd = Box("stsd", std::string("\0\0\0\0\0\0\0\1", 8) + entry);
    return Box("ftyp", "isom\0\0\0\0") + Box("moov", Box("trak", Box("mdia", Box("minf", Box("stbl", stsd))))) + Box("mdat", "xxxx");
}

// A web wallpaper staged by hand as the importer stages one: `folder` packed, `settings`, a still
// of width x height, and wallpaper.ini naming `page`; and theme.xml naming it as `ref`.
void StageByHand(const std::wstring &dir, const std::wstring &folder, const std::string &settings, int width, int height,
                 const std::wstring &page = L"index.html", const std::wstring &ref = L"wallpaper.alweb") {
    const std::wstring w = dir + L"\\wallpaper";
    paths::CreateDirectories(w);
    DeleteFileW((w + L"\\web.pak").c_str());
    webpak::Index index;
    std::wstring why;
    CHECK(webpak::Pack(folder, w + L"\\web.pak", &index, &why));
    CHECK(Put(w + L"\\settings.xml", settings));
    CHECK(Put(w + L"\\still.bmp", Flat(width, height, 10, 20, 30)));
    WallpaperInfo info;
    info.kind = WallpaperKind::Web;
    info.name = L"By hand";
    info.width = width;
    info.height = height;
    info.webEntry = page;
    info.webFiles = 999;      // not what the pack holds: the elevated side counts for itself
    info.webBytes = 1000000;  // nor this
    info.webOrigin = kWebFromFolder;
    CHECK(Put(w + L"\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(info))));
    theme::Theme t;
    t.name = L"By hand";
    t.wallpaper = ref;
    CHECK(Put(dir + L"\\theme.xml", theme::Normalize(t)));
}

const char kSettings[] =
    "<web-settings format=\"1\"><toggle id=\"on\" name=\"on\" label=\"On\" default=\"true\"/>"
    "<color id=\"tint\" name=\"tint\" label=\"Tint\" default=\"#0000FF\" when=\"on\"/></web-settings>";

const char kProject[] = R"({
 "title": "Arona <3",
 "file": "web\\index.html",
 "preview": "preview.gif",
 "type": "Web",
 "workshopid": "2959252463",
 "general": {
  "localization": {
   "en-us": {"ui_speed": "<b>Speed</b> of&nbsp;things", "ui_mode": "Mode", "ui_one": "One"},
   "zh-chs": {"ui_speed": "速度", "ui_one": "一"}
  },
  "properties": {
   "schemecolor": {"order": 0, "text": "ui_browse_properties_scheme_color", "type": "color", "value": "0.67 0.278 0.737"},
   "speed": {"order": 2, "text": "ui_speed", "type": "slider", "min": 0, "max": 10, "fraction": true, "value": 2.5,
             "condition": "showClock.value == true"},
   "showClock": {"order": 1, "text": "Show <i>clock</i>", "type": "bool", "value": true},
   "grp": {"order": 3, "text": "Look | 外观", "type": "group"},
   "Mode": {"order": 4, "text": "ui_mode", "type": "combo", "value": "2", "condition": "Mode.value == 1",
            "options": [{"label": "ui_one", "value": 1}, {"label": "Two", "value": 2}, {"label": "Again", "value": 2}]},
   "sep": {"order": 5, "text": " ", "type": "text"},
   "about": {"order": 6, "text": "<hr>About &amp; more", "type": "text"},
   "imgDir": {"order": 7, "type": "directory", "mode": "fetchall"},
   "bg": {"order": 8, "text": "Background", "type": "file", "fileType": "video", "condition": "imgDir.value != ''"},
   "name": {"order": 9, "text": "Name", "type": "textinput", "value": null},
   "emptygroup": {"order": 10, "text": "Nothing", "type": "group"},
   "bad-name": {"order": 11, "text": "x", "type": "bool", "value": true},
   "untyped": {"order": 12, "text": "x"}
  }
 }
})";

}  // namespace

TEST(WebProjectJsonBecomesSettings) {
    staging::WebProject p;
    std::wstring type, why;
    CHECK(staging::ReadWebProject(kProject, &p, &type, &why));
    if (!why.empty()) std::printf("  %ls\n", why.c_str());
    CHECK(p.title == L"Arona <3" && p.page == L"web/index.html" && p.preview == L"preview.gif" && p.wallpaperEngine);
    const ws::Document &d = p.settings;
    CHECK(d.settings.size() == 7 && d.groups.size() == 1);
    if (d.settings.size() != 7 || d.groups.size() != 1) return;
    const ws::Setting &color = d.settings[0], &clock = d.settings[1], &speed = d.settings[2], &mode = d.settings[3],
                      &about = d.settings[4], &bg = d.settings[5], &name = d.settings[6];
    CHECK(color.kind == ws::Kind::Color && color.id == L"schemecolor" && color.fallback == L"#AB47BC" &&
          color.label.In(i18n::Lang::En) == L"Scheme color" && color.label.In(i18n::Lang::ZhHans) == L"方案颜色");
    CHECK(clock.kind == ws::Kind::Toggle && clock.id == L"showclock" && clock.name == L"showClock" && clock.fallback == L"true" &&
          clock.label.In(i18n::Lang::Ja) == L"Show clock");
    CHECK(speed.kind == ws::Kind::Number && speed.precision == 2 && speed.step == 0.01 && speed.fallback == L"2.5" &&
          speed.when == L"showclock == true" && speed.label.In(i18n::Lang::En) == L"Speed of things" &&
          speed.label.In(i18n::Lang::ZhHans) == L"速度" && speed.label.In(i18n::Lang::ZhHant) == L"Speed of things");
    // The repeated option goes; a condition on itself is not understood, so it is always shown.
    CHECK(mode.kind == ws::Kind::Choice && mode.numeric && mode.options.size() == 2 && mode.fallback == L"2" && mode.when.empty() &&
          mode.options[0].label.In(i18n::Lang::ZhHans) == L"一" && mode.group == 0);
    CHECK(about.kind == ws::Kind::Note && about.label.In(i18n::Lang::En) == L"About & more" && about.group == 0);
    // A condition on a property there is no setting for (a directory) is not understood either.
    CHECK(bg.kind == ws::Kind::File && bg.accept == L"video" && bg.when.empty() && bg.group == 0);
    CHECK(name.kind == ws::Kind::Text && name.fallback.empty() && name.group == 0);
    CHECK(d.groups[0].label.In(i18n::Lang::En) == L"Look | 外观");
    // Written, it reads back as the elevated side reads it.
    ws::Document again;
    CHECK(ws::Parse(ws::Write(d), &again, &why) && ws::Write(again) == ws::Write(d));

    CHECK(!staging::ReadWebProject(R"({"type": "video", "file": "a.mp4"})", &p, &type, &why) && type == L"video");
    CHECK(!staging::ReadWebProject(R"({"type": "web", "file": "../index.html"})", &p, &type, &why) && type.empty());
    CHECK(!staging::ReadWebProject("{\"type\": ", &p, &type, &why));
    CHECK(staging::ReadWebProject("\xEF\xBB\xBF{}", &p, &type, &why) && p.page == L"index.html" && !p.wallpaperEngine &&
          p.settings.settings.empty());
}

// Words that are most of a megabyte of '&' without a ';' take no longer to read than any others: each is looked at only as
// far as the longest reference goes. Held against as many bytes of whole references, in the processor cycles of this
// thread, so that neither a fast machine nor a busy one changes the answer: looking to the end each time takes hundreds
// of times as many.
TEST(WebProjectLabelsFullOfAmpersandsAreReadAtOnce) {
    const auto cycles = [](const std::string &text) {
        const std::string json = R"({"type": "web", "file": "index.html", "general": {"properties": {"a": {"order": 0, "type": "bool", "value": true, "text": ")" +
                                 text + R"("}}}})";
        staging::WebProject p;
        std::wstring type, why;
        ULONG64 start = 0, end = 0;
        QueryThreadCycleTime(GetCurrentThread(), &start);
        CHECK(staging::ReadWebProject(json, &p, &type, &why));
        QueryThreadCycleTime(GetCurrentThread(), &end);
        CHECK(p.settings.settings.size() == 1 && p.settings.settings[0].label.fallback.find(L"&&&") == 0);
        return end - start;
    };
    std::string whole;
    while (whole.size() < 700000) whole += "&amp;";
    const ULONG64 usual = cycles(whole), bare = cycles(std::string(700000, '&'));
    std::printf("  %.1f million cycles, and %.1f for whole references\n", bare / 1e6, usual / 1e6);
    CHECK(bare < usual * 20);
}

TEST(WebImportCountsVideoAndSoundItCannotPlay) {
    const std::wstring root = Scratch();
    CHECK(Put(root + L"\\a.mp4", Mp4With("avc1")));
    CHECK(Put(root + L"\\b\\c.MP4", Mp4With("vp09")));
    CHECK(Put(root + L"\\d.m4a", Mp4With("mp4a")));
    CHECK(Put(root + L"\\e.aac", std::string("\xFF\xF1xxxx", 6)));
    CHECK(Put(root + L"\\f.webm", std::string("webm")));
    CHECK(Put(root + L"\\g.mp4", Mp4With("hvc1").substr(0, 30)));  // cut short: read as far as it goes
    const std::vector<std::string> paths = {"a.mp4", "b/c.MP4", "d.m4a", "e.aac", "f.webm", "g.mp4", "missing.mp4"};
    CHECK(staging::UnplayableMedia(root, paths) == 3);
    // Empty boxes before the movie: a few are looked past; a file of nothing but them is not read to
    // its end (a hundred million reads for a gigabyte of them), and what is past the limit is taken
    // as playable.
    const std::string empty("\0\0\0\x08" "free", 8);
    std::string few, many;
    for (int i = 0; i < 1000; ++i) few += empty;
    many.reserve(150000 * 8 + 200);
    for (int i = 0; i < 150000; ++i) many += empty;
    CHECK(Put(root + L"\\few.mp4", few + Mp4With("avc1")));
    CHECK(Put(root + L"\\many.mp4", many + Mp4With("avc1")));
    const ULONGLONG t0 = GetTickCount64();
    CHECK(staging::UnplayableMedia(root, {"few.mp4"}) == 1);
    CHECK(staging::UnplayableMedia(root, {"many.mp4"}) == 0);
    CHECK(GetTickCount64() - t0 < 10000);
    secure::RemoveTree(root);
}

TEST(CommitWebWallpaperChecksThePackAndWritesItsSettingsAfresh) {
    const std::wstring root = Scratch(), folder = root + L"\\page", dir = ImportDir(root);
    CHECK(Put(folder + L"\\index.html", "<!doctype html><script src=js/app.js></script>"));
    CHECK(Put(folder + L"\\js\\app.js", "document.body.style.background = 'red';"));
    CHECK(Put(folder + L"\\img\\a.png", std::string(1000, 'p')));
    StageByHand(dir, folder, kSettings, 4, 3);
    scratch::PlainTarget t(root + L"\\store");
    store::PackageResult r;
    CHECK(store::CommitPackage(t, dir, &r) == commit::kOk);
    const std::wstring installed = store::In(t, WallpaperDir(r.wallpaperId));
    const std::vector<uint8_t> pak = Get(dir + L"\\wallpaper\\web.pak");
    CHECK(!r.wallpaperId.empty() && Get(installed + L"\\web.pak") == pak);
    CHECK(Get(installed + L"\\still.bmp") == Flat(4, 3, 10, 20, 30));
    // settings.xml is the canonical form of what was staged; wallpaper.ini counts the pack itself.
    ws::Document d;
    std::wstring why;
    CHECK(ws::Parse(kSettings, &d, &why) && Text(Get(installed + L"\\settings.xml")) == ws::Write(d));
    WallpaperInfo info;
    CHECK(ParseWallpaperInfo(FromUtf8(Text(Get(installed + L"\\wallpaper.ini"))), &info, &why));
    CHECK(info.kind == WallpaperKind::Web && info.webFiles == 3 && info.webBytes == pak.size() && info.webEntry == L"index.html" &&
          info.sha256 == Sha256Of(pak.data(), pak.size()) && info.webOrigin == kWebFromFolder);
    const scratch::ScratchStore disk(t);
    WallpaperInfo loaded;
    CHECK(disk.LoadWallpaper(r.wallpaperId, &loaded, &why) && loaded.kind == WallpaperKind::Web &&
          loaded.imagePath == installed + L"\\still.bmp" && loaded.webPakPath == installed + L"\\web.pak");
    theme::Theme th;
    CHECK(disk.LoadTheme(r.themeId, &th, &why) && th.wallpaper == r.wallpaperId);
    // The same pack again is the wallpaper already installed.
    store::PackageResult again;
    CHECK(store::CommitPackage(t, dir, &again) == commit::kOk && again.wallpaperReused && again.wallpaperId == r.wallpaperId);
    // As a wallpaper alone: the same files staged in an import directory of their own.
    const std::wstring alone = ImportDir(root);
    for (const wchar_t *name : {L"wallpaper.ini", L"web.pak", L"settings.xml", L"still.bmp"})
        CHECK(CopyFileW((dir + L"\\wallpaper\\" + name).c_str(), (alone + L"\\" + name).c_str(), TRUE));
    CHECK(store::CommitWallpaper(t, NewWallpaperId(), alone) == commit::kOk);

    // What the elevated side refuses.
    auto refused = [&]() { return store::CommitPackage(t, dir) == commit::kFailed; };
    CHECK(Put(dir + L"\\wallpaper\\extra.txt", "x"));
    CHECK(refused());
    DeleteFileW((dir + L"\\wallpaper\\extra.txt").c_str());
    StageByHand(dir, folder, kSettings, 4, 3, L"missing.html");
    CHECK(refused());
    StageByHand(dir, folder, kSettings, 4, 3, L"js/app.js");  // not a page
    CHECK(refused());
    StageByHand(dir, folder, "<web-settings format=\"1\"><toggle id=\"x\"/></web-settings>", 4, 3);
    CHECK(refused());
    StageByHand(dir, folder, kSettings, 4, 3, L"index.html", L"wallpaper.alscene");
    CHECK(refused());
    StageByHand(dir, folder, kSettings, 4, 3);
    CHECK(Put(dir + L"\\wallpaper\\still.bmp", Flat(5, 3, 0, 0, 0)));  // not the size wallpaper.ini says
    CHECK(refused());
    StageByHand(dir, folder, kSettings, 4, 3);
    std::vector<uint8_t> longer = pak;
    longer.push_back(0);
    CHECK(Put(dir + L"\\wallpaper\\web.pak", longer));
    CHECK(refused());
    // And nothing of what it refused was written.
    size_t wallpapers = 0;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((store::In(t, WallpapersDir()) + L"\\*").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do wallpapers += IsWallpaperId(fd.cFileName);
        while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    CHECK(wallpapers == 2);
    secure::RemoveTree(root);
}

// A web wallpaper in a theme package (package.h .alweb): its web.pak as installed and its settings with
// the theme's values as their defaults; imported again, the same pack with those settings, the page and
// where it came from as the pack's project.json says, ready to install.
TEST(WebWallpaperGoesIntoAThemePackageAndComesBack) {
    const std::wstring root = Scratch(), folder = root + L"\\page", dir = ImportDir(root);
    CHECK(Put(folder + L"\\index.html", "<!doctype html><p>Packed</p>"));
    CHECK(Put(folder + L"\\project.json", R"({"title": "Packed", "type": "web", "file": "index.html", "workshopid": "12"})"));
    StageByHand(dir, folder, kSettings, 4, 3);
    scratch::PlainTarget t(root + L"\\store");
    store::PackageResult installed;
    CHECK(store::CommitPackage(t, dir, &installed) == commit::kOk);
    const scratch::ScratchStore disk(t);
    Settings settings;
    settings.themeOverrides[installed.themeId].wallpaperValues = {{L"tint", L"#FF0000"}, {L"nobody", L"x"}};
    const std::wstring work = root + L"\\work", packed = root + L"\\Packed.altheme";
    CHECK(paths::CreateDirectories(work));
    std::vector<package::Item> items;
    std::wstring error, why;
    CHECK(exporter::Build(installed.themeId, settings, disk, work, &items, &error) && package::Write(items, packed, &why));
    if (!error.empty() || !why.empty()) std::printf("  %ls%ls\n", error.c_str(), why.c_str());
    {
        package::Reader reader;
        CHECK(reader.Open(packed, &why) && reader.Wallpaper() && reader.Wallpaper()->name == "wallpaper.alweb");
        package::Reader inner;
        CHECK(inner.Open(work + L"\\wallpaper.alweb", &why) && inner.Entries().size() == 2 && inner.Find("web.pak") &&
              inner.Find("settings.xml"));
    }

    const std::wstring again = ImportDir(root);
    std::atomic<bool> cancel{false};
    const staging::Result r = staging::Package(packed, again, cancel, nullptr);
    CHECK(r.ok && r.name == L"By hand");
    if (!r.ok) std::printf("  %ls\n", r.error.c_str());
    CHECK(Get(again + L"\\wallpaper\\web.pak") == Get(dir + L"\\wallpaper\\web.pak"));
    ws::Document d;
    CHECK(ws::Parse(Text(Get(again + L"\\wallpaper\\settings.xml")), &d, &why) && d.Find(L"tint") &&
          d.Find(L"tint")->fallback == L"#FF0000" && d.Find(L"on") && d.Find(L"on")->fallback == L"true");
    WallpaperInfo info;
    CHECK(ParseWallpaperInfo(FromUtf8(Text(Get(again + L"\\wallpaper\\wallpaper.ini"))), &info, &why) &&
          info.webEntry == L"index.html" && info.webOrigin == kWebFromWallpaperEngine && info.webFiles == 2);
    // Only what is committed is staged.
    CHECK(GetFileAttributesW((again + L"\\wallpaper.alweb").c_str()) == INVALID_FILE_ATTRIBUTES);
    scratch::PlainTarget elsewhere(root + L"\\elsewhere");
    store::PackageResult second;
    CHECK(store::CommitPackage(elsewhere, again, &second) == commit::kOk && !second.wallpaperId.empty());
    // Back on the computer it came from: the same pack, but settings that carry the theme's tint, so a
    // wallpaper of its own that keeps them; with the very same settings, the installed one again.
    store::PackageResult home, same;
    CHECK(store::CommitPackage(t, again, &home) == commit::kOk && !home.wallpaperReused && home.wallpaperId != installed.wallpaperId);
    CHECK(store::CommitPackage(t, dir, &same) == commit::kOk && same.wallpaperReused && same.wallpaperId == installed.wallpaperId);

    // The archive holds exactly its two files, and no other archive holds them.
    package::Kind kind{};
    CHECK(package::Classify("web.pak", &kind) && kind == package::Kind::WebPak);
    CHECK(package::Classify("settings.xml", &kind) && kind == package::Kind::WebSettings);
    std::vector<uint8_t> out;
    CHECK(!package::WriteToMemory({{"web.pak", L"", {1}}}, &out, &why));
    CHECK(!package::WriteToMemory({{"theme.xml", L"", {'x'}}, {"web.pak", L"", {1}}, {"settings.xml", L"", {1}}}, &out, &why));
    CHECK(package::WriteToMemory({{"web.pak", L"", {1}}, {"settings.xml", L"", {1}}}, &out, &why));
    secure::RemoveTree(root);
}

// A picture or a video picked for a web wallpaper's page goes into the library's files\ byte for byte,
// under the SHA-256 of its bytes and the format its first bytes say, whatever file.ini says; what is
// neither, or not of the kind the setting takes, is refused on both sides.
TEST(CommitFileKeepsAPictureOrVideoForAPage) {
    files::File f;
    f.kind = files::Kind::Image;
    f.name = L"sky.png";
    f.format = L"png";
    files::File back;
    CHECK(files::Parse(files::Serialize(f), &back) && back.kind == files::Kind::Image && back.format == L"png" && back.name == L"sky.png");
    CHECK(!files::Parse("kind = image\r\nname = a.png\r\nformat = mp4\r\n", &back));
    CHECK(!files::Parse("kind = video\r\nname = a.mp4\r\n", &back));
    CHECK(files::Parse("kind = video\r\nname = a.webm\r\nformat = webm\r\n", &back) && back.kind == files::Kind::Video);
    CHECK(!files::Parse("kind = font\r\nname = a.ttf\r\nfamily = A\r\nformat = png\r\n", &back));
    const uint8_t gif[16] = {'G', 'I', 'F', '8', '9', 'a'}, webp[16] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'E', 'B', 'P'},
                  mp4[16] = {0, 0, 0, 24, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm'}, webm[16] = {0x1A, 0x45, 0xDF, 0xA3},
                  text[16] = {'h', 'e', 'l', 'l', 'o', ',', ' ', 'w', 'o', 'r', 'l', 'd'};
    CHECK(files::MediaFormat(gif, 16) == L"gif" && files::MediaFormat(webp, 16) == L"webp" && files::MediaFormat(mp4, 16) == L"mp4" &&
          files::MediaFormat(webm, 16) == L"webm" && files::MediaFormat(text, 16).empty() && files::MediaFormat(gif, 5).empty());

    const std::wstring root = Scratch(), dir = ImportDir(root);
    std::vector<uint8_t> png;
    {
        std::vector<uint8_t> px(4 * 4 * 4, 200);
        CHECK(image::EncodePng(4, 4, px.data(), px.size(), &png, nullptr));
    }
    CHECK(Put(root + L"\\sky.png", png));
    std::wstring id, kind;
    std::atomic<bool> cancel{false};
    staging::Result r = staging::PageFile(root + L"\\sky.png", dir, true, true, &id, &kind);
    CHECK(r.ok && r.name == L"sky.png" && kind == L"image" && id == Sha256Of(png.data(), png.size()));
    scratch::PlainTarget t(root + L"\\store");
    std::wstring kept;
    CHECK(store::CommitFile(t, dir, L"image", &kept) == commit::kOk && kept == id);
    CHECK(Get(store::In(t, files::MediaPath(id, L"png"))) == png);
    CHECK(files::Parse(Text(Get(store::In(t, files::InfoPath(id)))), &back) && back.kind == files::Kind::Image && back.format == L"png");
    // The same picture again is the same file.
    CHECK(store::CommitFile(t, dir, L"image", &kept) == commit::kOk && kept == id);
    // Staged as a picture, it is no video; a picture is not what a setting for a video takes, nor text anything.
    CHECK(store::CommitFile(t, dir, L"video") == commit::kFailed);
    const std::wstring other = ImportDir(root);
    CHECK(!staging::PageFile(root + L"\\sky.png", other, false, true, &id, &kind).ok);
    CHECK(Put(root + L"\\note.png", "hello, world, this is text"));
    CHECK(!staging::PageFile(root + L"\\note.png", other, true, true, &id, &kind).ok);
    CHECK(Put(dir + L"\\media.bin", "hello, world, this is text") && store::CommitFile(t, dir, L"image") == commit::kFailed);
    // A video, as its first bytes say.
    std::string video(mp4, mp4 + 16);
    video += std::string(64, 'v');
    CHECK(Put(root + L"\\clip.mp4", video));
    const std::wstring clips = ImportDir(root);
    r = staging::PageFile(root + L"\\clip.mp4", clips, false, true, &id, &kind);
    CHECK(r.ok && kind == L"video" && store::CommitFile(t, clips, L"video", &kept) == commit::kOk && kept == id);
    CHECK(Text(Get(store::In(t, files::MediaPath(id, L"mp4")))) == video);
    secure::RemoveTree(root);
}

TEST(WebImportIsTurnedAwayWhileItIsNotTaken) {
    if constexpr (!staging::kTakesWeb) {
        const std::wstring root = Scratch();
        CHECK(Put(root + L"\\page\\index.html", "<!doctype html>"));
        std::atomic<bool> cancel{false};
        const staging::Result r = staging::Web(root + L"\\page", false, ImportDir(root), cancel, nullptr);
        CHECK(!r.ok && !r.error.empty());
        secure::RemoveTree(root);
    }
}

TEST(WebImportDirIsOnTheInstallDrive) {
    const std::wstring root = Scratch(), install = root + L"\\AnimeLogon";
    CHECK(paths::CreateDirectories(install + L"\\Library"));
    library::UseForTests(install + L"\\Library");
    // No Import\ beside the library (an install from before there was one): the profile.
    const std::wstring before = staging::NewImportDir(true);
    CHECK(!before.empty() && before.find(root) == std::wstring::npos && store::IsImportDir(before));
    CHECK(paths::CreateDirectories(install + L"\\Import"));
    const std::wstring there = staging::NewImportDir(true), other = staging::NewImportDir(false);
    library::UseForTests(L"");
    CHECK(there.rfind(install + L"\\Import\\", 0) == 0 && store::IsImportDir(there));
    CHECK(!other.empty() && other.find(root) == std::wstring::npos);
    // And nothing but a web wallpaper goes there; a library in %ProgramData% keeps every import in the profile.
    const std::wstring plain = staging::NewImportDir(true);
    CHECK(plain.find(root) == std::wstring::npos);
    for (const std::wstring &d : {before, other, plain}) secure::RemoveTree(d);
    secure::RemoveTree(root);
}

// A folder of one's own, end to end: staged with web.exe drawing it where it can (its tint, given as a
// property, paints the page), the preview standing in where it cannot, then installed.
TEST(WebImportStagesAThemeThatInstalls) {
    const std::wstring program = web::Program();
    const std::wstring runtime = program.substr(0, program.find_last_of(L'\\')) + L"\\libcef.dll";
    const bool canDraw = GetFileAttributesW(runtime.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (canDraw) CHECK(LetContainersRead(program.substr(0, program.find_last_of(L'\\'))));
    else std::printf("  (no CEF runtime beside web.exe: the still is the preview)\n");
    const std::wstring root = Scratch(), folder = root + L"\\Tinted page", dir = ImportDir(root);
    CHECK(Put(folder + L"\\project.json", R"({"title": "Tinted", "type": "web", "file": "index.html", "preview": "preview.png",
 "general": {"properties": {"tint": {"order": 0, "text": "Tint", "type": "color", "value": "0 0 1"},
                            "speed": {"order": 1, "text": "Speed", "type": "slider", "min": 0, "max": 5, "value": 1}}}})"));
    CHECK(Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%}</style></head><body><script>
window.wallpaperPropertyListener = { applyUserProperties: function (p) {
  if (p.tint) { var c = p.tint.value.split(' ').map(function (v) { return Math.round(v * 255); });
                document.body.style.background = 'rgb(' + c.join(',') + ')'; } } };
</script></body></html>)"));
    const std::vector<uint8_t> red = [] {
        std::vector<uint8_t> px(8 * 8 * 4);
        for (size_t i = 0; i < px.size(); i += 4) px[i] = 0, px[i + 1] = 0, px[i + 2] = 255, px[i + 3] = 255;
        std::vector<uint8_t> png;
        image::EncodePng(8, 8, px.data(), px.size(), &png, nullptr);
        return png;
    }();
    CHECK(Put(folder + L"\\preview.png", red));
    std::atomic<bool> cancel{false};
    const ULONGLONG start = GetTickCount64();
    const staging::Origin origin{L"清梦", {L"Tinted, on the Workshop", L"3847536123"}};
    const staging::Result r = staging::WebForTests(folder, false, dir, cancel, nullptr, L"", origin);
    std::printf("  staged in %llu ms%s%ls\n", GetTickCount64() - start, r.warning.empty() ? "" : ": ", r.warning.c_str());
    CHECK(r.ok && r.name == L"Tinted");
    if (!r.ok) {
        std::printf("  %ls\n", r.error.c_str());
        secure::RemoveTree(root);
        return;
    }
    // Drawn, the page is the blue its tint says; otherwise the red preview stands in, and the person is told.
    uint8_t b = 0, g = 0, rr = 0;
    CHECK(Middle(Get(dir + L"\\wallpaper\\still.bmp"), &b, &g, &rr));
    if (r.warning.empty()) CHECK(b > 240 && g < 16 && rr < 16);
    // Told why: without the runtime, that it is not there; with it, that the page drew nothing in time,
    // that web.exe stopped, or that there was no graphics card to draw with.
    else if (!canDraw) CHECK(b < 16 && g < 16 && rr > 240 && r.warning == i18n::Tr("web_import.no_still_runtime"));
    else
        CHECK(b < 16 && g < 16 && rr > 240 &&
              (r.warning == i18n::Tr("web_import.no_still") || r.warning == i18n::Tr("web_import.no_still_stopped") ||
               r.warning == i18n::Tr("web_import.no_still_device")));
    if (canDraw && !r.warning.empty()) std::printf("  web.exe did not draw the page (a machine without a graphics card?)\n");
    if (!(b > 240 && g < 16 && rr < 16) && !(b < 16 && g < 16 && rr > 240)) std::printf("  the still shows %u,%u,%u (B,G,R)\n", b, g, rr);
    WallpaperInfo info;
    std::wstring why;
    CHECK(ParseWallpaperInfo(FromUtf8(Text(Get(dir + L"\\wallpaper\\wallpaper.ini"))), &info, &why) && info.kind == WallpaperKind::Web &&
          info.webOrigin == kWebFromFolder && info.webFiles == 3 && info.name == L"Tinted" && info.sourceName == L"Tinted page");
    ws::Document d;
    CHECK(ws::Parse(Text(Get(dir + L"\\wallpaper\\settings.xml")), &d, &why) && d.settings.size() == 2 && d.Find(L"tint") &&
          d.Find(L"tint")->fallback == L"#0000FF");
    scratch::PlainTarget t(root + L"\\store");
    store::PackageResult installed;
    CHECK(store::CommitPackage(t, dir, &installed) == commit::kOk && !installed.wallpaperId.empty());
    // Who made it and where it comes from are the theme's, installed.
    theme::Theme th;
    CHECK(theme::Parse(Text(Get(store::In(t, ThemeFilePath(installed.themeId)))), theme::Form::Installed, &th, nullptr) &&
          th.name == L"Tinted" && th.author == L"清梦" && th.credit.name == L"Tinted, on the Workshop" && th.credit.workshop == L"3847536123");
    secure::RemoveTree(root);
}

// Wallpaper Engine's web wallpapers, each brought in and installed, and read back: the pack holds
// every file of the folder byte for byte, the installed files are those staged, and settings.xml
// reads as it was written. Only where the run names a folder of them (a Steam library's
// ...\workshop\content\431960), as ANIMELOGON_WEB_IMPORT_FROM; ANIMELOGON_WEB_IMPORT_SCRATCH says
// where the copies go (they can be as large as the wallpapers). ANIMELOGON_WEB_IMPORT_STAGES keeps
// each stage there as it was before the commit, for an installed AnimeLogon's elevated helper to
// commit (animelogon.exe --commit-package, from a folder of the same shape).
TEST(WallpaperEnginesWebWallpapersImportAndReadBack) {
    wchar_t from[MAX_PATH]{}, base[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"ANIMELOGON_WEB_IMPORT_FROM", from, MAX_PATH)) {
        std::printf("  skipped: ANIMELOGON_WEB_IMPORT_FROM names no folder of Wallpaper Engine's wallpapers\n");
        return;
    }
    if (!GetEnvironmentVariableW(L"ANIMELOGON_WEB_IMPORT_SCRATCH", base, MAX_PATH)) GetTempPathW(MAX_PATH, base);
    const std::wstring program = web::Program();
    LetContainersRead(program.substr(0, program.find_last_of(L'\\')));
    const std::wstring root = ScratchIn(base);
    scratch::PlainTarget t(root + L"\\store");
    int imported = 0, drawn = 0;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((std::wstring(from) + L"\\*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring folder = std::wstring(from) + L"\\" + fd.cFileName;
        std::vector<uint8_t> project;
        staging::WebProject p;
        std::wstring type, why;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !secure::ReadFileBytes(folder + L"\\project.json", &project, 1 << 20) ||
            !staging::ReadWebProject(std::string_view((const char *)project.data(), project.size()), &p, &type, &why))
            continue;
        const std::wstring dir = ImportDir(root);
        std::atomic<bool> cancel{false};
        const ULONGLONG start = GetTickCount64();
        const staging::Result r = staging::WebForTests(folder, true, dir, cancel, nullptr);
        const ULONGLONG took = GetTickCount64() - start;
        CHECK(r.ok);
        if (!r.ok) {
            std::printf("  %ls: %ls\n", fd.cFileName, r.error.c_str());
            continue;
        }
        wchar_t stages[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"ANIMELOGON_WEB_IMPORT_STAGES", stages, MAX_PATH)) {
            std::error_code e;
            std::filesystem::copy(dir, std::wstring(stages) + dir.substr(dir.find_last_of(L'\\')),
                                  std::filesystem::copy_options::recursive, e);
            CHECK(!e);
        }
        store::PackageResult installed;
        CHECK(store::CommitPackage(t, dir, &installed) == commit::kOk);
        const std::wstring at = store::In(t, WallpaperDir(installed.wallpaperId));
        WallpaperInfo info;
        CHECK(ParseWallpaperInfo(FromUtf8(Text(Get(at + L"\\wallpaper.ini"))), &info, &why));
        // The pack: what was staged, its hash in wallpaper.ini, and every file of the folder in it as it is.
        const std::vector<uint8_t> pak = Get(at + L"\\web.pak");
        CHECK(pak == Get(dir + L"\\wallpaper\\web.pak") && info.sha256 == Sha256Of(pak.data(), pak.size()) && info.webBytes == pak.size());
        HANDLE h = CreateFileW((at + L"\\web.pak").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        webpak::Index index;
        CHECK(h != INVALID_HANDLE_VALUE && webpak::ReadIndex(h, &index, &why) && index.entries.size() == info.webFiles &&
              webpak::Find(index, ToUtf8(info.webEntry)));
        size_t same = 0;
        for (const webpak::Entry &e : index.entries) {
            std::wstring native = FromUtf8(e.path);
            std::replace(native.begin(), native.end(), L'/', L'\\');
            const std::vector<uint8_t> original = Get(folder + L"\\" + native);
            same += original.size() == e.size && (e.size == 0 || !memcmp(original.data(), pak.data() + e.offset, (size_t)e.size));
        }
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        CHECK(same == index.entries.size());
        // settings.xml as staged, and as it reads.
        ws::Document d;
        const std::string settings = Text(Get(at + L"\\settings.xml"));
        CHECK(settings == Text(Get(dir + L"\\wallpaper\\settings.xml")) && ws::Parse(settings, &d, &why) && ws::Write(d) == settings);
        int width = 0, height = 0;
        const std::vector<uint8_t> still = Get(at + L"\\still.bmp");
        CHECK(bitmap::ReadSize(still.data(), still.size(), still.size(), &width, &height) && width == info.width && height == info.height);
        ++imported;
        // Not drawn, the warning says why: one of the web_import.no_still* texts.
        const bool shown = r.warning.find(i18n::Tr("web_import.no_still")) == std::wstring::npos &&
                           r.warning.find(i18n::Tr("web_import.no_still_stopped")) == std::wstring::npos &&
                           r.warning.find(i18n::Tr("web_import.no_still_device")) == std::wstring::npos &&
                           r.warning.find(i18n::Tr("web_import.no_still_runtime")) == std::wstring::npos;
        drawn += shown;
        // Names and warnings as UTF-8: the C runtime's %ls stops at the first character its locale lacks.
        std::printf("  %-12ls %5u files %8.1f MB, %3zu settings, %dx%d %s, %5.1f s  %s%s\n", fd.cFileName, info.webFiles,
                    info.webBytes / 1048576.0, d.settings.size(), width, height,
                    shown ? "drawn" : "NOT drawn", took / 1000.0,
                    ToUtf8(info.name).c_str(), r.warning.empty() ? "" : ToUtf8(L" -- " + r.warning).c_str());
        // The stills, to look at, where the run asks for them (ANIMELOGON_WEB_IMPORT_STILLS).
        wchar_t keep[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"ANIMELOGON_WEB_IMPORT_STILLS", keep, MAX_PATH) && paths::CreateDirectories(keep))
            CHECK(Put(std::wstring(keep) + L"\\" + fd.cFileName + L".bmp", still));
        secure::RemoveTree(dir);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    std::printf("  %d web wallpaper(s) imported, %d drawn\n", imported, drawn);
    CHECK(imported > 0);
    secure::RemoveTree(root);
}

namespace {

// `bgra` (width x height, rows top to bottom) shrunk to `outWidth` x `outHeight`, each pixel the one
// nearest its middle, into `sheet` (`sheetWidth` wide) from column `x`.
void PutShrunk(const uint8_t *bgra, int width, int height, int outWidth, int outHeight, std::vector<uint8_t> *sheet, int sheetWidth, int x) {
    for (int y = 0; y < outHeight; ++y)
        for (int i = 0; i < outWidth; ++i) {
            const int sx = std::min(width - 1, (2 * i + 1) * width / (2 * outWidth)), sy = std::min(height - 1, (2 * y + 1) * height / (2 * outHeight));
            memcpy(sheet->data() + ((size_t)y * sheetWidth + x + i) * 4, bgra + ((size_t)sy * width + sx) * 4, 4);
        }
}

// The share of pixels of two frames of one size where a colour moved by more than 24 of 255.
double Differs(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
    if (a.size() != b.size() || a.empty()) return 1.0;
    size_t moved = 0;
    for (size_t i = 0; i + 3 < a.size(); i += 4)
        moved += std::abs(a[i] - b[i]) > 24 || std::abs(a[i + 1] - b[i + 1]) > 24 || std::abs(a[i + 2] - b[i + 2]) > 24;
    return (double)moved / (a.size() / 4);
}

}  // namespace

// With Wallpaper Engine's own wallpapers (ANIMELOGON_WEB_IMPORT_FROM, as above), each page as the
// logon screen and the previews run it, for what a person sees: the still drawn at import, the page
// with nothing playing, and the page hearing music. Each must show something; the numbers say
// whether it moves on its own and how much more it moves with music, which a page that follows the
// sound does. With ANIMELOGON_WEB_IMPORT_STILLS set, one picture per wallpaper goes there to look at:
// the still, the page in silence and the page hearing music, side by side.
TEST(WallpaperEnginesWebWallpapersShowMoveAndHear) {
    wchar_t from[MAX_PATH]{}, base[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"ANIMELOGON_WEB_IMPORT_FROM", from, MAX_PATH)) {
        std::printf("  skipped: ANIMELOGON_WEB_IMPORT_FROM names no folder of Wallpaper Engine's wallpapers\n");
        return;
    }
    if (!GetEnvironmentVariableW(L"ANIMELOGON_WEB_IMPORT_SCRATCH", base, MAX_PATH)) GetTempPathW(MAX_PATH, base);
    wchar_t keep[MAX_PATH]{};
    const bool keeping = GetEnvironmentVariableW(L"ANIMELOGON_WEB_IMPORT_STILLS", keep, MAX_PATH) && paths::CreateDirectories(keep);
    const std::wstring program = web::Program();
    LetContainersRead(program.substr(0, program.find_last_of(L'\\')));
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, &device, nullptr, nullptr))) {
        std::printf("  skipped: no hardware adapter\n");
        return;
    }
    const std::wstring root = ScratchIn(base);
    constexpr int kW = 1280, kH = 720;
    int run = 0, shown = 0;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((std::wstring(from) + L"\\*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring folder = std::wstring(from) + L"\\" + fd.cFileName;
        std::vector<uint8_t> project;
        staging::WebProject p;
        std::wstring type, why;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !secure::ReadFileBytes(folder + L"\\project.json", &project, 1 << 20) ||
            !staging::ReadWebProject(std::string_view((const char *)project.data(), project.size()), &p, &type, &why))
            continue;
        const std::wstring dir = ImportDir(root);
        std::atomic<bool> cancel{false};
        const staging::Result r = staging::WebForTests(folder, true, dir, cancel, nullptr);
        CHECK(r.ok);
        if (!r.ok) continue;
        WallpaperInfo info;
        ws::Document d;
        CHECK(ParseWallpaperInfo(FromUtf8(Text(Get(dir + L"\\wallpaper\\wallpaper.ini"))), &info, &why) &&
              ws::Parse(Text(Get(dir + L"\\wallpaper\\settings.xml")), &d, &why));
        // As the logon screen starts it: the properties' defaults, nothing playing.
        web::Options o;
        o.pak = dir + L"\\wallpaper\\web.pak";
        o.page = ToUtf8(info.webEntry);
        o.properties = ws::Properties(d, {});
        o.scratch = root;
        o.width = kW;
        o.height = kH;
        o.fps = 30;
        web::Host host;
        CHECK(host.Start(device.Get(), o, &why));
        ++run;
        auto frameAt = [&](ULONGLONG until, const std::function<void(ULONGLONG)> &meanwhile, std::vector<uint8_t> *pixels) {
            while (GetTickCount64() < until) {
                host.Poll();
                if (meanwhile) meanwhile(GetTickCount64());
                Sleep(10);
            }
            return host.Frames() > 0 && host.Pixels(pixels, &why);
        };
        // The first frame, then four seconds of silence: two frames half a second apart.
        const ULONGLONG start = GetTickCount64();
        while (GetTickCount64() - start < 20000 && host.Frames() <= 0 && host.Failed(&why, 5000) == web::Failure::None) {
            host.Poll();
            Sleep(10);
        }
        // Then three stretches of four seconds: silence, music, silence again. The music is a loud beat
        // of 120 ms every half second, heard as the logon screen hears it. In each stretch, after its
        // first second, a frame every quarter of a second, half of them in a beat: how much one differs
        // from the one before, on average, is how much the page moves. A page that follows the sound
        // moves more in the music than in either silence (the first may still be its opening).
        // The beat sounds like music, as loud as a loud moment of a song is to Wallpaper Engine (its
        // levels then average about 0.18, half the bands lit): a bass note, a chord over four octaves
        // and some noise, the same in both channels.
        constexpr double kPi = 3.14159265358979323846;
        auto beat = [&](double t) {
            double v = 0.4 * std::sin(2.0 * kPi * 55.0 * t);
            for (const double hz : {110.0, 220.0, 277.2, 329.6, 440.0, 554.4, 659.3, 880.0, 1318.5, 1760.0, 2637.0, 3520.0})
                v += 0.05 * std::sin(2.0 * kPi * hz * t);
            uint32_t h = (uint32_t)std::llround(t * 48000.0) * 2654435761u;
            h ^= h >> 15;
            h *= 2246822519u;
            h ^= h >> 13;
            return v + 0.0866 * ((double)h / 2147483648.0 - 1.0);
        };
        web::Hearing hearing;
        const ULONGLONG first = GetTickCount64();
        std::vector<float> sound(web::kHearingSamples);
        auto play = [&](ULONGLONG now) {
            for (size_t i = 0; i < sound.size(); ++i) {
                const double t = (double)(now - first) / 1000.0 - (double)(sound.size() - 1 - i) / 48000.0;
                sound[i] = t >= 0.0 && std::fmod(t, 0.5) < 0.12 ? (float)beat(t) : 0.0f;
            }
            float levels[web::kSpectrumBands];
            if (hearing.Hear(sound.data(), sound.data(), sound.size(), 48000.0f, now, levels)) host.Spectrum(levels);
        };
        std::vector<uint8_t> quiet, loud;
        double loudest = -1.0;
        auto stretch = [&](ULONGLONG from, bool music) {
            std::vector<uint8_t> last, now;
            double sum = 0.0;
            int n = 0;
            for (ULONGLONG at = from + 1060; at < from + 4000; at += 250) {
                if (!frameAt(at, music ? std::function<void(ULONGLONG)>(play) : nullptr, &now)) continue;
                if (!last.empty()) sum += Differs(now, last), ++n;
                if (!music) quiet = now;
                else if (!quiet.empty() && Differs(now, quiet) > loudest) loudest = Differs(now, quiet), loud = now;
                last.swap(now);
            }
            return n ? sum / n : 0.0;
        };
        const double before = stretch(first, false), heard = stretch(first + 4000, true), after = stretch(first + 8000, false);
        const double moving = std::max(before, after);
        const std::vector<uint8_t> &quiet2 = quiet;
        const web::Failure failed = host.Failed(&why, 5000);
        CHECK(failed == web::Failure::None);
        const bool content = host.Frames() > 0 && web::HasContent(bitmap::Build(kW, kH, quiet2.data(), quiet2.size()), kW, kH);
        CHECK(content);
        shown += content;
        std::printf("  %-12ls %s, moves %4.1f%% / %4.1f%% / %4.1f%% (silence, music, silence) %-13s %s%s\n", fd.cFileName,
                    content ? "shows something" : "SHOWS NOTHING", before * 100, heard * 100, after * 100,
                    heard > moving * 1.5 + 0.01 ? "follows music" : "", ToUtf8(info.name).c_str(),
                    failed == web::Failure::None ? "" : ToUtf8(L" -- stopped: " + why).c_str());
        host.Stop();
        if (keeping && quiet2.size() == (size_t)kW * kH * 4) {
            constexpr int kCell = kW / 2, kCellH = kH / 2;
            std::vector<uint8_t> sheet((size_t)kCell * 3 * kCellH * 4, 0);
            const std::vector<uint8_t> still = Get(dir + L"\\wallpaper\\still.bmp");
            int sw = 0, sh = 0;
            if (bitmap::ReadSize(still.data(), still.size(), still.size(), &sw, &sh))
                PutShrunk(still.data() + bitmap::kHeaderBytes, sw, sh, kCell, kCellH, &sheet, kCell * 3, 0);
            PutShrunk(quiet2.data(), kW, kH, kCell, kCellH, &sheet, kCell * 3, kCell);
            if (loud.size() == quiet2.size()) PutShrunk(loud.data(), kW, kH, kCell, kCellH, &sheet, kCell * 3, kCell * 2);
            CHECK(Put(std::wstring(keep) + L"\\" + fd.cFileName + L"-sheet.bmp", bitmap::Build(kCell * 3, kCellH, sheet.data(), sheet.size())));
        }
        secure::RemoveTree(dir);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    std::printf("  %d web wallpaper(s) run, %d showing something\n", run, shown);
    CHECK(run > 0);
    // Ending a run takes Chromium a moment, aside: then its directory goes with the rest.
    Sleep(3000);
    secure::RemoveTree(root);
}
