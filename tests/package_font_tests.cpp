// Font files in theme packages (package.h): which entries name them, importing a package that
// carries them into the library's files\ (staging::Package, store::CommitPackage), and exporting a
// theme with them only when asked (exporter::Build).
#include "check.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <string>
#include <vector>

#include "animelogon/files.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "commit.h"
#include "exporter.h"
#include "format1_builtins.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"

using namespace animelogon;

namespace {

std::vector<uint8_t> WindowsFont(const wchar_t *name) {
    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows, MAX_PATH);
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(std::wstring(windows) + L"\\Fonts\\" + name, &bytes, (size_t)files::kMaxFontBytes);
    return bytes;
}

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-package-fonts-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring ImportDir(const std::wstring &scratch) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

bool WriteAll(const std::wstring &path, const void *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes, (DWORD)size, &wrote, nullptr) && wrote == size;
    CloseHandle(h);
    return ok;
}
bool WriteAll(const std::wstring &path, const std::vector<uint8_t> &bytes) { return WriteAll(path, bytes.data(), bytes.size()); }
bool WriteAll(const std::wstring &path, const std::string &text) { return WriteAll(path, text.data(), text.size()); }

std::vector<uint8_t> ReadAll(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(path, &bytes, 64 * 1024 * 1024);
    return bytes;
}

std::vector<uint8_t> Bytes(const std::string &text) { return std::vector<uint8_t>(text.begin(), text.end()); }

// A theme of the built-in clock whose font is `font`, or the default font.
theme::Theme ClockTheme(const std::wstring &font) {
    theme::Theme t;
    t.name = L"Fonts";
    theme::Instance clock{L"clock", L"clock", true, {}};
    if (!font.empty()) clock.sets[L"font"] = font;
    t.components.push_back(clock);
    return t;
}

// A package of `t` with `entries` beside its theme.xml, written to a file in `dir`.
std::wstring PackageOf(const std::wstring &dir, const theme::Theme &t, std::vector<package::Item> entries) {
    entries.insert(entries.begin(), {"theme.xml", L"", Bytes(theme::Normalize(t))});
    std::vector<uint8_t> zip;
    std::wstring why;
    if (!package::WriteToMemory(entries, &zip, &why)) return L"";
    const std::wstring path = dir + L"\\" + RandomHex(4) + L".altheme";
    return WriteAll(path, zip) ? path : L"";
}

}  // namespace

// A font file's entry is fonts/<the SHA-256 of its bytes>.<ttf|otf|ttc>, at most kMaxFonts of them,
// and the writer puts them last.
TEST(APackagesFontEntriesAreNamedByTheirHash) {
    const std::string id(64, 'c');
    package::Kind k = package::Kind::Theme;
    std::wstring wid, format;
    CHECK(package::Classify("fonts/" + id + ".ttf", &k) && k == package::Kind::Font);
    CHECK(package::IsFontEntry("fonts/" + id + ".otc", nullptr) == false);
    CHECK(package::IsFontEntry("fonts/" + id + ".ttc", &wid, &format) && wid == std::wstring(64, L'c') && format == L"ttc");
    CHECK(!package::Classify("fonts/" + id.substr(1) + ".ttf", &k));        // 63 digits
    CHECK(!package::Classify("fonts/" + std::string(64, 'C') + ".ttf", &k));  // uppercase
    CHECK(!package::Classify("fonts/" + id + ".woff", &k));
    CHECK(!package::Classify("fonts/pingfang.ttf", &k));
    CHECK(!package::Classify("font/" + id + ".ttf", &k));

    const std::string xml = theme::Normalize(ClockTheme(std::wstring(64, L'c')));
    std::vector<package::Item> items{{"fonts/" + id + ".ttf", L"", std::vector<uint8_t>(64, 1)}, {"theme.xml", L"", Bytes(xml)}};
    std::vector<uint8_t> zip;
    std::wstring why;
    CHECK(package::WriteToMemory(items, &zip, &why));
    package::Reader reader;
    CHECK(reader.OpenBytes(zip, &why) && reader.Fonts().size() == 1 && reader.Entries().back().kind == package::Kind::Font);
    // More than kMaxFonts is refused.
    for (size_t n = 0; n < package::kMaxFonts; ++n) {
        std::string other = id;
        other[0] = "0123456789abcdef"[n];
        items.push_back({"fonts/" + other + ".otf", L"", std::vector<uint8_t>(8, 2)});
    }
    std::vector<uint8_t> many;
    const bool written = package::WriteToMemory(items, &many, &why);
    package::Reader again;
    CHECK(!written || !again.OpenBytes(many, &why));
}

// A package's font file, named by a value of its theme's components, goes into the library's files\
// byte for byte, and the theme keeps naming it; a font no value names, or whose bytes are not what
// its name says, is refused, by the importer and again by the elevated side.
TEST(APackagesFontFilesGoIntoTheLibrary) {
    const std::vector<uint8_t> arial = WindowsFont(L"arial.ttf");
    CHECK(!arial.empty());
    if (arial.empty()) return;
    const std::wstring id = Sha256Of(arial.data(), arial.size());
    const std::string entry = "fonts/" + ToUtf8(id) + ".ttf";
    const std::wstring root = ScratchDir();
    scratch::PlainTarget t(root + L"\\store");
    std::atomic<bool> cancel{false};

    const std::wstring path = PackageOf(root, ClockTheme(id), {{entry, L"", arial}});
    const std::wstring dir = ImportDir(root);
    staging::Result r = staging::Package(path, dir, cancel, nullptr);
    CHECK(r.ok);
    CHECK(ReadAll(dir + L"\\fonts\\" + id + L"\\font.bin") == arial);
    files::File staged;
    CHECK(files::Parse(scratch::ReadText(dir + L"\\fonts\\" + id + L"\\file.ini", files::kMaxInfoBytes), &staged) &&
          staged.kind == files::Kind::Font && staged.family == L"Arial" && staged.format == L"ttf");
    store::PackageResult pr;
    CHECK(store::CommitPackage(t, dir, &pr) == commit::kOk);
    CHECK(ReadAll(store::In(t, files::FontPath(id, L"ttf"))) == arial);
    theme::Theme back;
    std::wstring why;
    CHECK(theme::Parse(scratch::ReadText(store::In(t, ThemeFilePath(pr.themeId)), theme::kMaxBytes), theme::Form::Installed, &back, &why) &&
          back.components.size() == 1 && back.components[0].sets[L"font"] == id);

    // The importer refuses a font no value names, and one whose bytes are not what its name says.
    r = staging::Package(PackageOf(root, ClockTheme(L""), {{entry, L"", arial}}), ImportDir(root), cancel, nullptr);
    CHECK(!r.ok);
    const std::wstring wrong(64, L'd');
    r = staging::Package(PackageOf(root, ClockTheme(wrong), {{"fonts/" + ToUtf8(wrong) + ".ttf", L"", arial}}), ImportDir(root), cancel, nullptr);
    CHECK(!r.ok);
    // A package naming a font it does not carry is imported: the library may have it, or the
    // default font stands in.
    r = staging::Package(PackageOf(root, ClockTheme(wrong), {}), ImportDir(root), cancel, nullptr);
    CHECK(r.ok);

    // The elevated side refuses the same, staged by hand.
    auto stage = [&](const theme::Theme &th, const std::wstring &folder, const std::vector<uint8_t> &bytes) {
        const std::wstring d = ImportDir(root);
        WriteAll(d + L"\\theme.xml", theme::Normalize(th));
        paths::CreateDirectories(d + L"\\fonts\\" + folder);
        files::File f;
        f.kind = files::Kind::Font;
        f.name = L"Arial.ttf";
        f.family = L"Arial";
        f.format = L"ttf";
        WriteAll(d + L"\\fonts\\" + folder + L"\\font.bin", bytes);
        WriteAll(d + L"\\fonts\\" + folder + L"\\file.ini", files::Serialize(f));
        return d;
    };
    CHECK(store::CommitPackage(t, stage(ClockTheme(id), id, arial)) == commit::kOk);
    CHECK(store::CommitPackage(t, stage(ClockTheme(L""), id, arial)) == commit::kFailed);
    CHECK(store::CommitPackage(t, stage(ClockTheme(wrong), wrong, arial)) == commit::kFailed);
    std::vector<uint8_t> text = Bytes("not a font at all");
    const std::wstring textId = Sha256Of(text.data(), text.size());
    CHECK(store::CommitPackage(t, stage(ClockTheme(textId), textId, text)) == commit::kFailed);
    secure::RemoveTree(root);
}

// A theme is exported with the font files its values name only when asked, as publishing to the
// Steam Workshop will ask; otherwise its values still name them and no file goes in.
TEST(AThemeIsExportedWithItsFontFilesOnlyWhenAsked) {
    struct Store : ThemeStore {
        theme::Theme theme;
        std::wstring fontId, fontPath;
        bool LoadTheme(const std::wstring &, theme::Theme *t, std::wstring *) const override { return *t = theme, true; }
        bool LoadWallpaper(const std::wstring &, WallpaperInfo *, std::wstring *) const override { return false; }
        bool LoadComponent(const std::wstring &id, skin::Skin *c, std::wstring *) const override {
            if (id != L"clock") return false;
            *c = Format1Clock();
            return true;
        }
        bool LoadFont(const std::wstring &id, files::File *f, std::wstring *) const override {
            if (id != fontId) return false;
            f->id = id;
            f->kind = files::Kind::Font;
            f->family = L"Arial";
            f->format = L"ttf";
            f->path = fontPath;
            return true;
        }
    } store;
    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows, MAX_PATH);
    store.fontPath = std::wstring(windows) + L"\\Fonts\\arial.ttf";
    store.fontId = std::wstring(64, L'e');
    store.theme = ClockTheme(L"");
    // The person's own font for the clock, from settings.ini.
    Settings settings;
    settings.themeOverrides[L"1234567890abcdef"].instances[L"clock"].values[L"font"] = store.fontId;
    const std::wstring work = ScratchDir();
    std::vector<package::Item> items;
    std::wstring error;
    CHECK(exporter::Build(L"1234567890abcdef", settings, store, work, &items, &error));
    CHECK(items.size() == 1 && items[0].name == "theme.xml");
    const std::string xml(items[0].bytes.begin(), items[0].bytes.end());
    CHECK(xml.find(ToUtf8(store.fontId)) != std::string::npos);
    CHECK(exporter::Build(L"1234567890abcdef", settings, store, work, &items, &error, true));
    CHECK(items.size() == 2 && items[1].name == "fonts/" + ToUtf8(store.fontId) + ".ttf" && items[1].file == store.fontPath);
    // A font the library does not have stays out; its value still names it.
    store.fontId = std::wstring(64, L'f');
    CHECK(exporter::Build(L"1234567890abcdef", settings, store, work, &items, &error, true) && items.size() == 1);
    secure::RemoveTree(work);
}
