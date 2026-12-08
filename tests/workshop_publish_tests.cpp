// Publishing a theme to the Steam Workshop, up to what Steam is given (app/src/workshop_publish.h): the
// publish dialog's answers, a theme's tags as it says them itself, and the folder that is uploaded, read
// back as the library reads an item's.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/package.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/version.h"
#include "animelogon/wallpaper.h"

#include "exporter.h"
#include "format1_builtins.h"
#include "json.h"
#include "scratch.h"
#include "staging.h"
#include "steam_workshop.h"
#include "workshop_publish.h"

using namespace animelogon;
namespace sw = app::steam_workshop;
namespace wp = app::workshop_publish;

namespace {

const std::wstring kTheme = L"7b7b7b7b7b7b7b7b", kImage = L"2222222222222222", kOwn = L"3333333333333333", kDial = L"4444444444444444", kSong = std::wstring(64, L'a');

// A theme on a picture, with a clock of its own.
class Store : public ThemeStore {
public:
    theme::Theme theme;
    WallpaperInfo wallpaper;
    skin::Skin clock;
    bool song = false;
    std::wstring dial;  // the folder of a format 2 component, kDial

    explicit Store(const std::wstring &dir) {
        theme.name = L"夜樱";
        theme.wallpaper = kImage;
        theme.components.push_back({L"clock", kOwn, true, {}});
        std::wstring why;
        CHECK(skin::Parse(ToUtf8(kFormat1Clock), &clock, &why));
        wallpaper.id = kImage;
        wallpaper.kind = WallpaperKind::Image;
        wallpaper.width = 2560;
        wallpaper.height = 1080;
        wallpaper.imagePath = dir + L"\\image.bmp";
        const std::vector<uint8_t> pixels((size_t)2560 * 1080 * 4, 0xFF);
        const std::vector<uint8_t> bmp = bitmap::Build(2560, 1080, pixels.data(), pixels.size());
        CHECK(scratch::WriteFileBytes(wallpaper.imagePath, bmp.data(), bmp.size()));
    }
    bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *) const override {
        if (id == kTheme) *t = theme;
        return id == kTheme;
    }
    bool LoadWallpaper(const std::wstring &id, WallpaperInfo *w, std::wstring *) const override {
        if (id == kImage) *w = wallpaper;
        return id == kImage;
    }
    bool LoadComponent(const std::wstring &id, skin::Skin *s, std::wstring *) const override {
        if (id == kDial && !dial.empty()) {
            auto parsed = std::make_shared<alc::Component>();
            std::vector<uint8_t> bytes;
            CHECK(secure::ReadFileBytes(dial + L"\\component.alc", &bytes, alc::kMaxBytes));
            CHECK(alc::Parse(std::string_view((const char *)bytes.data(), bytes.size()), parsed.get(), nullptr));
            s->format2 = parsed;
            s->folder = dial;
            return true;
        }
        if (id != kOwn) return false;
        *s = clock;
        return true;
    }
    bool LoadSound(const std::wstring &id, files::File *f, std::wstring *) const override {
        if (!song || id != kSong) return false;
        f->id = id;
        f->path = L"song.wav";
        return true;
    }
};

struct Dir {
    std::wstring path = exporter::NewWorkDir();
    ~Dir() { secure::RemoveTree(path); }
};

json::Value Page(const std::wstring &text) {
    json::Value v;
    CHECK(json::Parse(text, &v));
    return v;
}

const std::wstring kAnswers = LR"({"item":"","title":" 夜樱 ","description":"One\r\ntwo\n","changeNote":"","visibility":"friends",)"
                              LR"("genre":"Landscape","sexual":"suggestive","violence":"none","preview":"drawn","pictures":false,"rights":true})";

std::wstring With(const std::wstring &from, const std::wstring &to) {
    std::wstring text = kAnswers;
    const size_t at = text.find(from);
    CHECK(at != std::wstring::npos);
    return text.replace(at, from.size(), to);
}

bool Has(const std::vector<std::wstring> &list, const wchar_t *what) { return std::find(list.begin(), list.end(), what) != list.end(); }

}  // namespace

TEST(AnItemsDetailsChangeWithoutItsFiles) {
    auto parse = [](const wchar_t *more, wp::Form *f) {
        json::Value v;
        CHECK(json::Parse(std::wstring(LR"({"item":"700","title":" Night ","description":"a\r\nb","visibility":"private","genre":"Anime")") + more + L"}", &v));
        return wp::ParseDetails(v, f);
    };
    wp::Form f;
    // Nothing is said about rights or the two questions: the item keeps its rating.
    CHECK(parse(LR"(,"preview":"kept")", &f) && f.item == L"700" && f.title == L"Night" && f.description == L"a\nb" && !f.rated);
    const std::vector<std::wstring> tags = {L"Theme", L"Video", L"Landscape", L"4K", L"Questionable"};
    CHECK(wp::Retagged(tags, f) == (std::vector<std::wstring>{L"Theme", L"Video", L"4K", L"Questionable", L"Anime"}));
    // Rated again, both are answered.
    CHECK(parse(LR"(,"preview":"own","rerate":true,"sexual":"none","violence":"severe")", &f) && f.rated);
    CHECK(wp::Retagged(tags, f) == (std::vector<std::wstring>{L"Theme", L"Video", L"4K", L"Anime", L"Mature"}));
    CHECK(!parse(LR"(,"preview":"own","rerate":true,"sexual":"none")", &f));
    // Its preview cannot be drawn without its theme, and it is an item that exists.
    CHECK(!parse(LR"(,"preview":"drawn")", &f) && !parse(LR"(,"preview":"kept","item":"")", &f));
}

TEST(PublishTakesOnlyWhatTheWorkshopTakes) {
    wp::Form f;
    CHECK(wp::ParseForm(Page(kAnswers), &f));
    CHECK(f.title == L"夜樱" && f.description == L"One\ntwo" && f.item.empty() && f.visibility == L"friends" && f.genre == L"Landscape");
    CHECK(f.sexual == sw::Sexual::Suggestive && f.violence == sw::Violence::None && !f.pictures);
    CHECK(wp::ParseForm(Page(With(L"\"item\":\"\"", L"\"item\":\"700\"")), &f) && f.item == L"700");
    // The author's word that they may share it, and each answer, is needed.
    CHECK(!wp::ParseForm(Page(With(L"\"rights\":true", L"\"rights\":false")), &f));
    CHECK(!wp::ParseForm(Page(With(L"\"suggestive\"", L"\"\"")), &f));
    CHECK(!wp::ParseForm(Page(With(L"\"violence\":\"none\"", L"\"violence\":\"lots\"")), &f));
    CHECK(!wp::ParseForm(Page(With(L"Landscape", L"Video")), &f));
    CHECK(!wp::ParseForm(Page(With(L"friends", L"everyone")), &f));
    CHECK(!wp::ParseForm(Page(With(L"\"item\":\"\"", L"\"item\":\"..\\\\7\"")), &f));
    CHECK(!wp::ParseForm(Page(With(L" 夜樱 ", L"  ")), &f));
    // The preview drawn, the author's own, or with an update only, the one the item has.
    CHECK(wp::ParseForm(Page(With(L"\"drawn\"", L"\"own\"")), &f) && f.preview == wp::Preview::Own);
    CHECK(!wp::ParseForm(Page(With(L"\"drawn\"", L"\"kept\"")), &f) && !wp::ParseForm(Page(With(L"\"drawn\"", L"\"\"")), &f));
    // 128 bytes of UTF-8 for a title: 42 of these characters, not 43.
    CHECK(wp::ParseForm(Page(With(L" 夜樱 ", std::wstring(42, L'夜'))), &f));
    CHECK(!wp::ParseForm(Page(With(L" 夜樱 ", std::wstring(43, L'夜'))), &f));
}

TEST(AThemeSaysItsOwnTags) {
    Dir dir;
    Store store(dir.path);
    Settings settings;
    sw::ThemeFacts facts = wp::FactsOf(kTheme, settings, store);
    CHECK(facts.wallpaper == sw::Wallpaper::Picture && facts.width == 2560 && facts.height == 1080);
    CHECK(facts.components && !facts.sound && !facts.greeting && !facts.customizable);
    // As the person has it now: the clock hidden, and music of their own.
    store.song = true;
    settings.themeOverrides[kTheme].music = kSong;
    settings.themeOverrides[kTheme].instances[L"clock"].visible = false;
    facts = wp::FactsOf(kTheme, settings, store);
    CHECK(facts.sound && !facts.components);
    // A page's own sound is not known of; music over it is.
    store.song = false;
    store.wallpaper.kind = WallpaperKind::Web;
    store.wallpaper.webPakPath = L"web.pak";
    CHECK(!wp::FactsOf(kTheme, settings, store).sound);
    store.song = true;
    CHECK(wp::FactsOf(kTheme, settings, store).sound);
}

TEST(WhatIsUploadedIsAnItemTheLibraryReads) {
    Dir dir;
    Store store(dir.path);
    const std::wstring cover = dir.path + L"\\cover.jpg";
    CHECK(scratch::WriteFileBytes(cover, "jpeg", 4));
    wp::Form form;
    CHECK(wp::ParseForm(Page(kAnswers), &form));
    const std::atomic<bool> go{false}, stop{true};
    {
        Dir work;
        const wp::Made made = wp::MakeFolder(kTheme, form, Settings(), store, cover, work.path, go);
        CHECK(made.ok && made.error.empty());
        const sw::Folder folder = sw::Inspect(made.folder);
        CHECK(folder.contents == sw::Contents::Ok);
        CHECK(folder.item.title == L"夜樱" && folder.item.description == L"One\ntwo" && folder.item.preview == L"preview.jpg");
        CHECK(folder.item.app == L"" ANIMELOGON_VERSION && folder.item.tags == made.item.tags && folder.item.descriptors.empty());
        for (const wchar_t *tag : {L"Theme", L"Picture", L"Landscape", L"1080p", L"Ultrawide", L"Components", L"Custom components", L"Questionable"})
            CHECK(Has(folder.item.tags, tag));
        CHECK(folder.item.tags.size() == 8);
        CHECK(GetFileAttributesW((made.folder + L"\\preview.jpg").c_str()) != INVALID_FILE_ATTRIBUTES);
        // Nothing else is in it: what the exporter made on the way stays out.
        WIN32_FIND_DATAW fd;
        int files = 0;
        HANDLE find = FindFirstFileW((made.folder + L"\\*").c_str(), &fd);
        CHECK(find != INVALID_HANDLE_VALUE);
        do files += !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        while (FindNextFileW(find, &fd));
        FindClose(find);
        CHECK(files == 3);
        package::Reader reader;
        std::wstring why;
        CHECK(reader.Open(folder.package, &why));
    }
    {
        // An animation of the author's keeps its kind; an item that keeps its preview is given none.
        const std::wstring gif = dir.path + L"\\own.gif";
        CHECK(scratch::WriteFileBytes(gif, "GIF8", 4));
        Dir work, other;
        const wp::Made moving = wp::MakeFolder(kTheme, form, Settings(), store, gif, work.path, go);
        CHECK(moving.ok && moving.item.preview == L"preview.gif" && sw::Inspect(moving.folder).contents == sw::Contents::Ok);
        CHECK(GetFileAttributesW((moving.folder + L"\\preview.gif").c_str()) != INVALID_FILE_ATTRIBUTES);
        const wp::Made kept = wp::MakeFolder(kTheme, form, Settings(), store, L"", other.path, go);
        CHECK(kept.ok && kept.item.preview.empty() && sw::Inspect(kept.folder).contents == sw::Contents::Ok);
    }
    {
        Dir work;
        const wp::Made made = wp::MakeFolder(kTheme, form, Settings(), store, cover, work.path, stop);
        CHECK(!made.ok && made.error.empty());
    }
    {
        Dir work;
        const wp::Made made = wp::MakeFolder(kTheme, form, Settings(), store, dir.path + L"\\none.jpg", work.path, go);
        CHECK(!made.ok && !made.error.empty());
    }
}

TEST(AComponentIsUploadedAsItsOwnPackage) {
    Dir dir, work;
    Store store(dir.path);
    const std::string source = "<meta format=\"2\" name=\"Dial\" category=\"time\"/>\n<div><span>12</span></div>\n";
    CHECK(scratch::WriteFileBytes(dir.path + L"\\component.alc", source.data(), source.size()));
    store.dial = dir.path;
    const std::wstring cover = dir.path + L"\\cover.jpg";
    CHECK(scratch::WriteFileBytes(cover, "jpeg", 4));
    // It has no genre, whatever the page says.
    wp::Form form;
    CHECK(!wp::ParseForm(Page(With(L"Landscape", L"")), &form) && wp::ParseForm(Page(With(L"Landscape", L"")), &form, sw::Kind::Component));
    CHECK(wp::ParseForm(Page(kAnswers), &form, sw::Kind::Component) && form.genre.empty() && form.kind == sw::Kind::Component);
    const wp::Made made = wp::MakeComponentFolder(kDial, form, store, cover, work.path);
    CHECK(made.ok);
    const sw::Folder folder = sw::Inspect(made.folder);
    CHECK(folder.contents == sw::Contents::Ok && folder.item.kind == sw::Kind::Component && folder.item.preview == L"preview.jpg");
    CHECK(folder.item.tags == (std::vector<std::wstring>{L"Component", L"Time and date", L"Questionable"}));
    // What is uploaded is what the importer takes.
    const std::wstring staged = staging::NewImportDir();
    CHECK(!staged.empty() && staging::Component(folder.package, staged).ok);
    secure::RemoveTree(staged);
    // Its details change without a genre, and its category stays.
    form.rated = false;
    CHECK(wp::Retagged(folder.item.tags, form) == folder.item.tags);
    // One in the old format has no package of its own.
    Dir other;
    CHECK(!wp::MakeComponentFolder(kOwn, form, store, cover, other.path).ok);
}

TEST(OnlyAComponentOfOnesOwnIsPublished) {
    sw::Records r;
    r.installed[L"800"] = {kDial, L"Theirs", 1, 1, sw::Kind::Component};
    r.installed[L"801"] = {kOwn, L"Mine, back from the Workshop", 1, 1, sw::Kind::Component};
    r.published[L"801"] = {kOwn, 5, sw::Kind::Component};
    const auto refusal = [&r](const std::wstring &id, bool builtIn, bool plugin, bool brought, bool format2) {
        return sw::RefusalFor(sw::ComponentSource{id, builtIn, plugin, brought, format2}, r);
    };
    CHECK(refusal(kImage, false, false, false, true) == sw::Refusal::None && refusal(kOwn, false, false, false, true) == sw::Refusal::None);
    CHECK(refusal(kDial, false, false, false, true) == sw::Refusal::Subscribed);
    CHECK(refusal(L"clock", true, false, false, true) == sw::Refusal::BuiltIn && refusal(kImage, false, true, true, true) == sw::Refusal::Plugin);
    CHECK(refusal(kImage, false, false, true, true) == sw::Refusal::Brought && refusal(kImage, false, false, false, false) == sw::Refusal::OldFormat);
}

TEST(AThemeRewrittenUnderANewIdKeepsItsItems) {
    sw::Records r;
    r.published[L"700"] = {kTheme, 5, sw::Kind::Theme};
    r.published[L"701"] = {kTheme, 5, sw::Kind::Component};
    r.installed[L"800"] = {kTheme, L"Theirs", 1, 1, sw::Kind::Theme};
    CHECK(r.Move(sw::Kind::Theme, kTheme, kOwn));
    CHECK(r.ItemOf(sw::Kind::Theme, kOwn) == L"700" && r.ItemOf(sw::Kind::Theme, kTheme).empty());
    CHECK(r.ItemOf(sw::Kind::Component, kTheme) == L"701" && r.installed[L"800"].id == kOwn);
    CHECK(!r.Move(sw::Kind::Theme, kTheme, kOwn));
}
