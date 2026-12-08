// Exporting a theme with its font files beside the package (exporter.h CopyFonts): what a font file says
// of itself (fonts.h), which fonts a theme uses, and the files the person gets.
#include "check.h"

#include <windows.h>

#include <atomic>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "animelogon/files.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "exporter.h"
#include "fontmaker.h"
#include "fonts.h"
#include "format1_builtins.h"

using namespace animelogon;
using fontmaker::Spec;

namespace {

const std::atomic<bool> kGoOn{false};

// A folder of a test's own, with font files as the library keeps them in lib\ and what is exported in out\.
struct Box {
    std::wstring root, lib, out;
    Box() {
        wchar_t temp[MAX_PATH + 1];
        GetTempPathW(ARRAYSIZE(temp), temp);
        root = std::wstring(temp) + L"animelogon-export-fonts-" + RandomHex(6);
        lib = root + L"\\lib";
        out = root + L"\\out";
        for (const std::wstring &d : {root, lib, out}) CreateDirectoryW(d.c_str(), nullptr);
    }
    ~Box() { secure::RemoveTree(root); }

    static bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) {
        const HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD n = 0;
        const bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, bytes.data(), (DWORD)bytes.size(), &n, nullptr) && n == bytes.size();
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        return ok;
    }
    static std::vector<uint8_t> Read(const std::wstring &path) {
        std::vector<uint8_t> bytes;
        secure::ReadFileBytes(path, &bytes, (size_t)files::kMaxFontBytes);
        return bytes;
    }
    files::File Keep(const std::vector<uint8_t> &bytes) const {
        files::File f;
        f.kind = files::Kind::Font;
        f.id = Sha256Of(bytes.data(), bytes.size());
        f.format = files::FontFormat(bytes.data(), bytes.size());
        f.family = fonts::FamilyOf(bytes.data(), bytes.size());
        f.path = lib + L"\\" + f.id + L"." + f.format;
        CHECK(Write(f.path, bytes));
        return f;
    }
    files::File Keep(const Spec &spec) const { return Keep(fontmaker::Font(spec)); }

    // Everything under out\, a folder with a backslash after it.
    std::set<std::wstring> Out(const std::wstring &under = L"") const {
        std::set<std::wstring> names;
        WIN32_FIND_DATAW fd;
        const HANDLE find = FindFirstFileW((out + L"\\" + under + L"*").c_str(), &fd);
        if (find == INVALID_HANDLE_VALUE) return names;
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            const bool dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            names.insert(under + name + (dir ? L"\\" : L""));
            if (dir) names.merge(Out(under + name + L"\\"));
        } while (FindNextFileW(find, &fd));
        FindClose(find);
        return names;
    }
};

using Names = std::set<std::wstring>;
using List = std::vector<std::wstring>;

}  // namespace

// A font file's family and style are read from its bytes. The style is left out where its fonts have
// different ones.
TEST(AFontFilesNameIsItsFamilyAndStyle) {
    auto describe = [](const std::vector<uint8_t> &bytes) { return fonts::Describe(bytes.data(), bytes.size()); };
    fonts::FileInfo info = describe(fontmaker::Font({L"Moon Sans", L"Regular", 400}));
    CHECK(info.family == L"Moon Sans" && info.style == L"Regular" && info.mayPassOn);
    info = describe(fontmaker::Font({L"Moon Sans", L"Bold", 700}));
    CHECK(info.family == L"Moon Sans" && info.style == L"Bold");
    info = describe(fontmaker::Collection({{L"Moon Sans JP", L"Bold", 700}, {L"Moon Sans SC", L"Bold", 700}}));
    CHECK(info.family == L"Moon Sans JP" && info.style == L"Bold" && info.mayPassOn);
    info = describe(fontmaker::Collection({{L"Moon Sans", L"Regular", 400}, {L"Moon Sans", L"Bold", 700}}));
    CHECK(info.family == L"Moon Sans" && info.style.empty());
    CHECK(describe(std::vector<uint8_t>(200, 7)).family.empty());
}

// Only a font that may be installed by whoever receives it is passed on, and a collection only when every
// font in it is.
TEST(AFontsEmbeddingPermissionsSayWhetherItMayBePassedOn) {
    auto may = [](const std::vector<uint8_t> &bytes) {
        const fonts::FileInfo info = fonts::Describe(bytes.data(), bytes.size());
        CHECK(!info.family.empty());
        return info.mayPassOn;
    };
    for (unsigned allowed : {0x0000u, 0x0001u, 0x0100u}) CHECK(may(fontmaker::Font({L"Moon", L"Regular", 400, allowed})));
    for (unsigned refused : {0x0002u, 0x0004u, 0x0008u, 0x000Cu, 0x0108u, 0x0200u}) CHECK(!may(fontmaker::Font({L"Moon", L"Regular", 400, refused})));
    CHECK(may(fontmaker::Font({L"Moon", L"Regular", 400, 0, false})));
    CHECK(!may(fontmaker::Collection({{L"Moon", L"Regular", 400, 0}, {L"Moon", L"Bold", 700, 2}})));
}

// One font file goes beside the package under the name people know it by, several into a folder named
// after the package; exporting again adds nothing.
TEST(FontFilesAreCopiedBesideThePackage) {
    const Box box;
    const std::wstring package = box.out + L"\\Lake v1.5.altheme";
    const files::File regular = box.Keep(Spec{L"Moon Sans", L"Regular", 400}), bold = box.Keep(Spec{L"Moon Sans", L"Bold", 700}),
                      both = box.Keep(fontmaker::Collection({{L"Star Serif", L"Regular", 400}, {L"Star Serif", L"Bold", 700}}));

    exporter::FontsCopied done = exporter::CopyFonts({}, package, kGoOn);
    CHECK(done.count == 0 && done.made.empty() && box.Out().empty());

    for (int again = 0; again < 2; ++again) {
        done = exporter::CopyFonts({bold}, package, kGoOn);
        CHECK(done.count == 1 && done.restricted.empty() && done.failed.empty() && done.made.size() == (again ? 0u : 1u));
        CHECK(box.Out() == Names{L"Moon Sans Bold.ttf"});
        CHECK(Box::Read(box.out + L"\\Moon Sans Bold.ttf") == Box::Read(bold.path));
    }
    exporter::TakeBack(done);  // which made nothing
    CHECK(box.Out() == Names{L"Moon Sans Bold.ttf"});
    DeleteFileW((box.out + L"\\Moon Sans Bold.ttf").c_str());

    const std::wstring folder = L"Lake v1.5 字体\\";
    const Names three{folder, folder + L"Moon Sans Regular.ttf", folder + L"Moon Sans Bold.ttf", folder + L"Star Serif.ttc"};
    for (int again = 0; again < 2; ++again) {
        done = exporter::CopyFonts({regular, bold, both}, package, kGoOn);
        CHECK(done.count == 3 && done.restricted.empty() && done.failed.empty() && done.made.size() == (again ? 0u : 4u));
        CHECK(box.Out() == three);
        CHECK(Box::Read(box.out + L"\\" + folder + L"Star Serif.ttc") == Box::Read(both.path));
    }
}

// Nothing that is there is overwritten: two fonts of one name are numbered, and so is one beside a file or
// a folder that has its name. Taking an export back leaves what was there before it.
TEST(FontFilesOverwriteNothing) {
    const Box box;
    const std::wstring package = box.out + L"\\Lake.altheme";
    const std::vector<uint8_t> mine{1, 2, 3};
    const files::File one = box.Keep(Spec{L"Moon", L"Regular", 400}), other = box.Keep(Spec{L"Moon", L"Regular", 400, 0x100});
    CHECK(one.id != other.id);
    CHECK(Box::Write(box.out + L"\\moon regular.ttf", mine));  // the same name to Windows
    CHECK(Box::Write(box.out + L"\\Lake 字体", mine));
    exporter::FontsCopied done = exporter::CopyFonts({one}, package, kGoOn);
    CHECK(done.count == 1);
    CHECK(box.Out() == Names({L"moon regular.ttf", L"Moon Regular (2).ttf", L"Lake 字体"}));
    exporter::TakeBack(done);
    CHECK(box.Out() == Names({L"moon regular.ttf", L"Lake 字体"}));

    const std::wstring folder = L"Lake 字体 (2)\\";
    const Names all{L"moon regular.ttf", L"Lake 字体", folder, folder + L"Moon Regular.ttf", folder + L"Moon Regular (2).ttf"};
    done = exporter::CopyFonts({one, other}, package, kGoOn);
    CHECK(done.count == 2 && box.Out() == all);
    // In another order the same two are there already.
    const exporter::FontsCopied again = exporter::CopyFonts({other, one}, package, kGoOn);
    CHECK(again.count == 2 && again.made.empty() && box.Out() == all);
    // A folder the person has put something into stays, with that in it.
    CHECK(Box::Write(box.out + L"\\" + folder + L"license.txt", mine));
    exporter::TakeBack(done);
    CHECK(box.Out() == Names({L"moon regular.ttf", L"Lake 字体", folder, folder + L"license.txt"}));
    CHECK(Box::Read(box.out + L"\\moon regular.ttf") == mine && Box::Read(box.out + L"\\Lake 字体") == mine);
}

// A font's name may have characters a file name cannot, or be one Windows keeps for a device.
TEST(FontFilesGetNamesWindowsTakes) {
    const Box box;
    const std::wstring package = box.out + L"\\Lake.altheme";
    auto name = [&](const Spec &spec) {
        const exporter::FontsCopied done = exporter::CopyFonts({box.Keep(spec)}, package, kGoOn);
        const Names out = box.Out();
        CHECK(done.count == 1 && out.size() == 1);
        exporter::TakeBack(done);
        return out.empty() ? L"" : *out.begin();
    };
    CHECK(name({L"Moon: \"Night\" <1>?", L"Regular"}) == L"Moon_ _Night_ _1__ Regular.ttf");
    CHECK(name({L"..\\Moon/Sans", L"Regular"}) == L"..-Moon-Sans Regular.ttf");
    CHECK(name({std::wstring(L"Moon") + (wchar_t)0x202E + L"gpj", L"Regular"}) == L"Moongpj Regular.ttf");
    CHECK(name({L"月光体", L"Regular"}) == L"月光体 Regular.ttf");
    CHECK(name({L"nul.1", L"Regular"}) == L"_nul.1 Regular.ttf");
}

// A font that may not be passed on is not copied and is named; the others are. What cannot be read or
// written is named too, and no empty folder stays.
TEST(FontFilesNotCopiedAreNamed) {
    const Box box;
    const std::wstring package = box.out + L"\\Lake.altheme";
    const files::File free = box.Keep(Spec{L"Moon", L"Regular", 400}), bold = box.Keep(Spec{L"Moon", L"Bold", 700}),
                      kept = box.Keep(Spec{L"Sun", L"Bold", 700, 2});
    exporter::FontsCopied done = exporter::CopyFonts({kept}, package, kGoOn);
    CHECK(done.count == 0 && done.restricted == List{L"Sun Bold"} && done.failed.empty() && box.Out().empty());
    // One left to copy goes beside the package, not into a folder.
    done = exporter::CopyFonts({kept, free}, package, kGoOn);
    CHECK(done.count == 1 && done.restricted == List{L"Sun Bold"} && box.Out() == Names{L"Moon Regular.ttf"});
    exporter::TakeBack(done);

    files::File gone = free;
    gone.path += L".gone";
    done = exporter::CopyFonts({gone}, package, kGoOn);
    CHECK(done.count == 0 && done.failed == List{L"Moon"} && box.Out().empty());
    // A folder that is not there takes neither a file nor a folder.
    for (const std::vector<files::File> &fonts : {std::vector<files::File>{free}, std::vector<files::File>{free, bold}}) {
        done = exporter::CopyFonts(fonts, box.out + L"\\none\\Lake.altheme", kGoOn);
        CHECK(done.count == 0 && done.failed.size() == fonts.size() && done.failed[0] == L"Moon Regular" && done.made.empty());
    }
    // Cancelled before it began, it writes nothing.
    const std::atomic<bool> cancelled{true};
    done = exporter::CopyFonts({free, bold}, package, cancelled);
    CHECK(done.count == 0 && done.made.empty() && box.Out().empty());
}

// The fonts a theme uses are what its components' font settings have: the person's value over the theme's,
// each once; those of the library apart from the installed ones, and one the library lacks in neither.
TEST(TheFontsAThemeUses) {
    struct Store : ThemeStore {
        theme::Theme theme;
        std::map<std::wstring, files::File> fonts;
        bool LoadTheme(const std::wstring &, theme::Theme *t, std::wstring *) const override { return *t = theme, true; }
        bool LoadWallpaper(const std::wstring &, WallpaperInfo *, std::wstring *) const override { return false; }
        bool LoadComponent(const std::wstring &id, skin::Skin *c, std::wstring *why) const override {
            if (id == L"clock") return *c = Format1Clock(), true;
            // One whose own default is a font file, as a plug-in's component may have.
            const std::string xml = "<component format=\"1\" name=\"Own\"><settings><font id=\"face\" label=\"Face\" default=\"" +
                                    std::string(64, 'c') + "\"/></settings><panel><line><text value=\"a\" font=\"$face\"/></line></panel></component>";
            return id == L"own" && skin::Parse(xml, c, why);
        }
        bool LoadFont(const std::wstring &id, files::File *f, std::wstring *) const override {
            const auto it = fonts.find(id);
            return it != fonts.end() && (*f = it->second, true);
        }
    } store;
    const std::wstring a(64, L'a'), b(64, L'b'), c(64, L'c'), missing(64, L'd'), id = L"1234567890abcdef";
    for (const std::wstring &f : {a, b, c}) store.fonts[f].id = f;
    auto used = [&](const Settings &settings) {
        const exporter::FontsUsed u = exporter::FontsOf(id, settings, store);
        List ids;
        for (const files::File &f : u.files) ids.push_back(f.id);
        return std::pair(ids, u.families);
    };
    store.theme.components = {{L"one", L"clock", true, {}}};
    CHECK(used({}) == std::pair(List{}, List{}));
    store.theme.components = {{L"one", L"clock", true, {{L"font", a}}},
                              {L"two", L"clock", false, {{L"font", b}}},
                              {L"three", L"clock", true, {{L"font", a}}},
                              {L"four", L"clock", true, {{L"font", L"Georgia"}}},
                              {L"five", L"clock", true, {{L"font", missing}}}};
    CHECK(used({}) == std::pair(List{a, b}, List{L"Georgia"}));
    Settings mine;
    mine.themeOverrides[id].instances[L"two"].values[L"font"] = L"Georgia";
    CHECK(used(mine) == std::pair(List{a}, List{L"Georgia"}));
    store.theme.components = {{L"one", L"own", true, {}}};
    CHECK(used({}) == std::pair(List{c}, List{}));
}

// A font Windows brings needs no mention, nor one that is not installed here.
TEST(AFontOfWindowsIsNotNamed) {
    CHECK(fonts::NotFromWindows({}).empty());
    CHECK(fonts::NotFromWindows({L"Arial", L"Segoe UI", L"No Such Font 7"}).empty());
}
