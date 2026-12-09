// The library's Steam Workshop items (app/src/steam_workshop.h) and the settings app's reading of
// the Steam helper's output (app/src/steam_client.h Lines): workshop.ini, an item's folder, what
// state an item is shown in, and which of the installed wallpapers and components an update may
// take away with the theme it replaces, against store.cpp's own finding of them.
#include "check.h"

#include <windows.h>

#include <set>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "commit.h"
#include "format1_builtins.h"
#include "json.h"
#include "scratch.h"
#include "staging.h"
#include "steam_client.h"
#include "steam_workshop.h"
#include "store.h"

using namespace animelogon;
namespace sw = app::steam_workshop;
namespace wi = app::workshop_item;

namespace {

std::wstring Scratch() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-workshop-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

bool Write(const std::wstring &path, const void *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes, (DWORD)size, &wrote, nullptr) && wrote == size;
    CloseHandle(h);
    return ok;
}
bool Write(const std::wstring &path, const std::string &text) { return Write(path, text.data(), text.size()); }
bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) { return Write(path, bytes.data(), bytes.size()); }

void SetTime(const std::wstring &path, long long unix) {
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const unsigned long long ticks = (unsigned long long)unix * 10000000ull + 116444736000000000ull;
    FILETIME ft{(DWORD)ticks, (DWORD)(ticks >> 32)};
    SetFileTime(h, nullptr, nullptr, &ft);
    CloseHandle(h);
}

std::vector<uint8_t> Bmp(int w, int h, uint8_t seed) {
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    for (size_t i = 0; i < bgra.size(); ++i) bgra[i] = (i % 4 == 3) ? 255 : (uint8_t)(i * 5 + seed);
    return bitmap::Build(w, h, bgra.data(), bgra.size());
}

// A package staged as the importer stages one: an image wallpaper and one component.
std::wstring StagePackage(const std::wstring &scratch, uint8_t picture, const std::string &component) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir + L"\\wallpaper");
    paths::CreateDirectories(dir + L"\\components");
    theme::Theme t;
    t.name = L"Seaside";
    t.wallpaper = L"wallpaper.png";
    t.components.push_back({L"clock", L"clock", true, {}});
    t.components.push_back({L"badge", L"components/badge.xml", true, {}});
    CHECK(Write(dir + L"\\theme.xml", theme::Normalize(t)));
    WallpaperInfo info;
    info.kind = WallpaperKind::Image;
    info.name = L"Seaside";
    info.width = 8;
    info.height = 6;
    CHECK(Write(dir + L"\\wallpaper\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(info))));
    CHECK(Write(dir + L"\\wallpaper\\image.bmp", Bmp(8, 6, picture)));
    CHECK(Write(dir + L"\\components\\badge.xml", component));
    return dir;
}

// The clock under another name: a component of its own.
std::string Component(const std::string &name) {
    std::string text = ToUtf8(kFormat1Clock);
    const std::string from = u8"name=\"时钟\"";
    text.replace(text.find(from), from.size(), "name=\"" + name + "\"");
    return text;
}

}  // namespace

TEST(SteamItemIdsAreWholeNumbersAsTheHelperWritesThem) {
    using app::steam::IsItemId;
    CHECK(IsItemId(L"3100000001") && IsItemId(L"1") && IsItemId(L"18446744073709551615"));
    CHECK(!IsItemId(L"") && !IsItemId(L"0") && !IsItemId(L"012") && !IsItemId(L"18446744073709551616"));
    CHECK(!IsItemId(L"12a") && !IsItemId(L"-5") && !IsItemId(L"..\\x") && !IsItemId(L"123456789012345678901"));
}

TEST(SteamHelperOutputIsCutIntoLinesWhereverItIsSplit) {
    app::steam::Lines lines(16);
    std::string line;
    // A line in pieces, one with a '\r' before its end, and two at once.
    lines.Feed("{\"id\"", 5);
    CHECK(!lines.Next(&line));
    lines.Feed(":1}\r", 4);
    CHECK(!lines.Next(&line));
    lines.Feed("\n{\"a\":2}\n{\"b\":3}\n{", 19);
    CHECK(lines.Next(&line) && line == "{\"id\":1}");
    CHECK(lines.Next(&line) && line == "{\"a\":2}");
    CHECK(lines.Next(&line) && line == "{\"b\":3}");
    CHECK(!lines.Next(&line));
    // Longer than the limit: dropped whole, and the lines after it still come.
    const std::string longer = "}" + std::string(40, 'x') + "\nok\n";
    lines.Feed(longer.data(), longer.size());
    CHECK(lines.Next(&line) && line == "ok" && lines.dropped() == 1);
    CHECK(!lines.Next(&line));
    lines.Feed("\n", 1);
    CHECK(lines.Next(&line) && line.empty());
}

TEST(WorkshopIniKeepsWhatWasInstalledAndPublished) {
    using Kind = sw::Kind;
    sw::Records r;
    r.installed[L"3100000001"] = {L"0123456789abcdef", L"夜樱\nNight Sakura", 1762000000, 1762000123};
    r.installed[L"42"] = {L"fedcba9876543210", L"", 0, 0, Kind::Component};
    r.installed[L"0"] = {L"0123456789abcdef", L"not an item", 1, 1};  // not an item id: not written
    r.installed[L"77"] = {L"..\\..\\x", L"not a theme", 1, 1};        // not a theme id: not written
    r.published[L"500"] = {L"00000000000000aa", 100};
    r.published[L"501"] = {L"00000000000000aa", 200};
    r.published[L"502"] = {L"00000000000000aa", 300, Kind::Component};
    r.published[L"503"] = {L"x", 1};
    const sw::Records back = sw::ParseRecords(sw::FormatRecords(r));
    CHECK(back.installed.size() == 2 && back.published.size() == 3);
    const sw::Record night = back.installed.at(L"3100000001");
    CHECK(night.id == L"0123456789abcdef" && night.title == L"夜樱 Night Sakura" && night.kind == Kind::Theme);
    CHECK(night.updated == 1762000000 && night.file == 1762000123);
    CHECK(back.installed.at(L"42").id == L"fedcba9876543210" && back.installed.at(L"42").kind == Kind::Component);
    // The item a theme was published as: the latest; a component of the same id is another thing.
    CHECK(back.ItemOf(Kind::Theme, L"00000000000000aa") == L"501" && back.ItemOf(Kind::Component, L"00000000000000aa") == L"502");
    CHECK(back.ItemOf(Kind::Theme, L"0123456789abcdef").empty());  // installed, not published

    // Hand-made: a byte order mark, comments, unknown sections and keys, sections without an id.
    const sw::Records odd = sw::ParseRecords(
        L"\xFEFF; note\n[installed 5]\ntheme = 00000000000000aa\nupdated = 9\ncolour = red\n\n[published 6]\ntheme = 00000000000000bb\n"
        L"[liked 6]\ntheme = 00000000000000ee\n[published 10]\ntime = 4\n"
        L"[installed 7]\nupdated = 3\n[installed 8\ntheme = 00000000000000cc\n[installed 9]\r\ntheme=00000000000000dd\r\nfile = -4\r\n");
    CHECK(odd.installed.size() == 2 && odd.installed.at(L"5").id == L"00000000000000aa" && odd.installed.at(L"5").updated == 9);
    CHECK(odd.installed.at(L"9").id == L"00000000000000dd" && odd.installed.at(L"9").file == 0);
    CHECK(odd.published.size() == 1 && odd.published.at(L"6").id == L"00000000000000bb" && odd.published.at(L"6").time == 0);

    // On disk, replaced whole; a missing file reads as nothing installed.
    const std::wstring dir = Scratch();
    const std::wstring path = dir + L"\\sub\\workshop.ini";
    CHECK(sw::LoadRecords(path).installed.empty());
    CHECK(sw::SaveRecords(path, r));
    CHECK(sw::LoadRecords(path).installed.size() == 2 && sw::LoadRecords(path).published.size() == 3);
    r.installed.erase(L"42");
    CHECK(sw::SaveRecords(path, r) && sw::LoadRecords(path).installed.size() == 1);
    CHECK(GetFileAttributesW((path + L".new").c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(sw::RecordsPath() == paths::UserDataDir() + L"\\workshop.ini");
    secure::RemoveTree(dir);
}

TEST(WorkshopJsonSaysWhatAnItemIs) {
    wi::Description d;
    d.title = L"夜樱 \"Night\"";
    d.description = L"[b]Loops[/b]\r\nwith rain";
    d.preview = L"preview.jpg";
    d.tags = {L"Theme", L"Video", L"4K", L"Questionable"};
    d.app = L"1.3.0";
    const std::string text = wi::Write(d);
    CHECK(!text.empty() && text == wi::Write(d));
    wi::Description back;
    CHECK(wi::Read(text, &back) == wi::Reading::Ok);
    CHECK(back.kind == wi::Kind::Theme && back.title == d.title && back.description == d.description && back.preview == d.preview);
    CHECK(back.tags == d.tags && back.descriptors.empty() && back.app == d.app);

    // Its rating, by the rule Steam's items go by: the strictest tag; Mature without one or with a descriptor.
    CHECK(std::wstring(wi::RatingOf(back)) == L"Questionable");
    back.descriptors = {L"violenceGore"};
    CHECK(std::wstring(wi::RatingOf(back)) == L"Mature");
    back.descriptors.clear();
    back.tags = {L"Theme"};
    CHECK(std::wstring(wi::RatingOf(back)) == L"Mature");

    // What is not an item's is not written.
    for (auto spoil : std::vector<void (*)(wi::Description &)>{
             [](wi::Description &x) { x.title = L"  "; }, [](wi::Description &x) { x.title = L"two\nlines"; },
             [](wi::Description &x) { x.title = std::wstring(129, L'x'); }, [](wi::Description &x) { x.description = std::wstring(8000, L'x'); },
             [](wi::Description &x) { x.preview = L"..\\preview.jpg"; }, [](wi::Description &x) { x.tags = {L"a,b"}; },
             [](wi::Description &x) { x.tags.assign(33, L"x"); }}) {
        wi::Description bad = d;
        spoil(bad);
        CHECK(wi::Write(bad).empty());
    }

    // Nor read; members of a later version are passed over, a later layout or kind is named as such.
    auto with = [](const char *kind, const char *version, const char *more) {
        return std::string("{\"workshop\":") + version + ",\"kind\":\"" + kind +
               "\",\"title\":\"T\",\"description\":\"\",\"preview\":\"\",\"tags\":[],\"descriptors\":[],\"app\":\"\"" + more + "}";
    };
    CHECK(wi::Read(with("component", "1", ",\"colour\":3"), &back) == wi::Reading::Ok && back.kind == wi::Kind::Component);
    CHECK(wi::Read(with("theme", "2", ""), &back) == wi::Reading::Newer && wi::Read(with("plugin", "1", ""), &back) == wi::Reading::Newer);
    CHECK(wi::Read(with("theme", "0", ""), &back) == wi::Reading::Damaged && wi::Read(with("theme", "1.5", ""), &back) == wi::Reading::Damaged);
    CHECK(wi::Read("{\"workshop\":1,\"kind\":\"theme\",\"title\":\"T\"}", &back) == wi::Reading::Damaged && back.title.empty());
    CHECK(wi::Read("", &back) == wi::Reading::Damaged && wi::Read("[]", &back) == wi::Reading::Damaged);
    CHECK(wi::Read(with("theme", "1", "") + std::string(wi::kMaxBytes, ' '), &back) == wi::Reading::Damaged);

    wi::Kind kind = wi::Kind::Theme;
    CHECK(wi::KindOf({L"video", L"component"}, &kind) && kind == wi::Kind::Component);
    CHECK(!wi::KindOf({L"Video"}, &kind) && !wi::KindOf({L"Theme", L"Component"}, &kind));
}

TEST(WorkshopItemFolderHoldsADescriptionAndItsPackage) {
    const std::wstring dir = Scratch();
    CHECK(sw::Inspect(dir + L"\\missing").contents == sw::Contents::Missing);
    CHECK(sw::Inspect(L"").contents == sw::Contents::Missing);
    const std::wstring item = dir + L"\\3100000001";
    CreateDirectoryW(item.c_str(), nullptr);
    CHECK(Write(item + L"\\theme.altheme", std::string("0123456789")));
    SetTime(item + L"\\theme.altheme", 1762000123);
    CHECK(sw::Inspect(item).contents == sw::Contents::Undescribed);  // a package alone is not an item
    CHECK(Write(item + L"\\workshop.json", std::string("{}")));
    CHECK(sw::Inspect(item).contents == sw::Contents::Undescribed);
    CHECK(Write(item + L"\\workshop.json", std::string("{\"workshop\":9}")));
    CHECK(sw::Inspect(item).contents == sw::Contents::Newer);

    wi::Description d;
    d.title = L"Night";
    CHECK(Write(item + L"\\workshop.json", wi::Write(d)));
    CHECK(Write(item + L"\\second.altheme", std::string("x")));  // other files are passed over
    sw::Folder f = sw::Inspect(item);
    CHECK(f.contents == sw::Contents::Ok && f.package == item + L"\\theme.altheme" && f.size == 10 && f.time == 1762000123);
    CHECK(f.item.title == L"Night");
    // Its preview, by the name it gives, when there is such a file that Steam would have taken.
    CHECK(f.preview.empty());
    d.preview = L"preview.png";
    CHECK(Write(item + L"\\workshop.json", wi::Write(d)) && sw::Inspect(item).preview.empty());
    CHECK(Write(item + L"\\preview.png", std::string("png")) && sw::Inspect(item).preview == item + L"\\preview.png");
    CHECK(Write(item + L"\\preview.png", std::string(1024 * 1024 + 1, 'x')) && sw::Inspect(item).preview.empty());
    // A component's package is another file.
    d.kind = wi::Kind::Component;
    CHECK(Write(item + L"\\workshop.json", wi::Write(d)));
    f = sw::Inspect(item);
    CHECK(f.contents == sw::Contents::None && f.package.empty() && f.item.kind == wi::Kind::Component);
    // A folder by the package's name is not one.
    CreateDirectoryW((item + L"\\component.alcomp").c_str(), nullptr);
    CHECK(sw::Inspect(item).contents == sw::Contents::NotPlain);
    CHECK(std::string(sw::ProblemKey(sw::Contents::Newer)) == "steam.problem.newer");
    CHECK(std::string(sw::ProblemKey(sw::Contents::Ok)).empty());

    // What an item is, by its folder first, then by its tags.
    sw::Item listed;
    CHECK(sw::KindOf(listed, f) == sw::Kind::Component && sw::KindOf(listed, {}) == sw::Kind::Theme);
    listed.tags = {L"Component", L"Weather"};
    CHECK(sw::KindOf(listed, {}) == sw::Kind::Component);

    // Without Steam, the items are the folders named by item ids, each once.
    CreateDirectoryW((dir + L"\\3100000002").c_str(), nullptr);
    const std::wstring second = dir + L"\\library2";
    CreateDirectoryW(second.c_str(), nullptr);
    CreateDirectoryW((second + L"\\3100000001").c_str(), nullptr);
    CreateDirectoryW((second + L"\\99").c_str(), nullptr);
    CreateDirectoryW((second + L"\\notes").c_str(), nullptr);
    const std::vector<sw::Item> found = sw::FromFolders({dir, second, dir + L"\\none"});
    CHECK(found.size() == 3 && found[0].id == L"99" && found[1].id == L"3100000001" && found[2].id == L"3100000002");
    CHECK(found[1].folder == item && found[1].subscribed && found[1].installed && found[1].timeUpdated == 0);
    secure::RemoveTree(dir);
}

TEST(WorkshopItemsComeFromTheHelpersSubscribedAnswer) {
    json::Value answer;
    CHECK(json::Parse(LR"({"id":5,"ok":true,"details":true,"items":[
        {"id":"3100000001","state":{"subscribed":true,"installed":true,"needsUpdate":false,"downloading":false,"downloadPending":false},
         "folder":"D:\\Steam\\3100000001","sizeOnDisk":182000000,"timeStamp":1762000000,"title":"Night","timeUpdated":1762000000,
         "preview":"https://images.steamusercontent.com/ugc/1/","tags":["Theme","Video"],"descriptors":["violenceGore"],"rating":"Mature"},
        {"id":"3100000002","state":{"subscribed":true,"installed":false,"needsUpdate":false,"downloading":false,"downloadPending":true},
         "rating":"Adult"},
        {"id":"not a number","state":{}}]})", &answer));
    const std::vector<sw::Item> items = sw::FromSubscribed(answer);
    CHECK(items.size() == 2);
    CHECK(items[0].id == L"3100000001" && items[0].installed && !items[0].downloading && items[0].folder == L"D:\\Steam\\3100000001");
    CHECK(items[0].title == L"Night" && items[0].timeUpdated == 1762000000 && items[0].sizeOnDisk == 182000000);
    CHECK(items[0].descriptors.size() == 1 && items[0].descriptors[0] == L"violenceGore" && items[0].rating == L"Mature");
    CHECK(!items[1].installed && items[1].downloading && items[1].title.empty() && items[1].timeUpdated == 0);
    CHECK(items[0].tags.size() == 2 && items[1].tags.empty());
    CHECK(items[1].rating.empty());  // not one of the Workshop's ratings
}

TEST(PublishedTagsFollowTheThemeAndItsAuthor) {
    using Tags = std::vector<std::wstring>;
    sw::ThemeFacts f;
    f.wallpaper = sw::Wallpaper::Video;
    f.width = 3840;
    f.height = 2160;
    f.sound = f.greeting = true;
    f.genre = L"Anime";
    f.rating = L"Everyone";
    CHECK(sw::TagsFor(f) == (Tags{L"Theme", L"Video", L"Anime", L"4K", L"Sound", L"Greeting", L"Everyone"}));
    // By the shorter side: 1440 is 1440p, just under is 1080p, under 1080 none.
    f = {};
    f.wallpaper = sw::Wallpaper::Picture;
    f.width = 2560;
    f.height = 1440;
    f.components = f.customComponents = true;
    f.rating = L"Questionable";
    CHECK(sw::TagsFor(f) == (Tags{L"Theme", L"Picture", L"1440p", L"Components", L"Custom components", L"Questionable"}));
    f.height = 1439;
    CHECK(sw::TagsFor(f)[2] == L"1080p");
    f.components = f.customComponents = false;
    f.width = 1280;
    f.height = 720;
    CHECK(sw::TagsFor(f) == (Tags{L"Theme", L"Picture", L"Questionable"}));
    // Upright, it is the size it would be lying.
    f.width = 1080;
    f.height = 1920;
    CHECK(sw::TagsFor(f) == (Tags{L"Theme", L"Picture", L"1080p", L"Portrait", L"Questionable"}));
    // Ultrawide from 2.2 times as wide as high.
    f.width = 2376;
    f.height = 1080;
    CHECK(sw::TagsFor(f) == (Tags{L"Theme", L"Picture", L"1080p", L"Ultrawide", L"Questionable"}));
    f.width = 2375;
    CHECK(sw::TagsFor(f) == (Tags{L"Theme", L"Picture", L"1080p", L"Questionable"}));
    // A web wallpaper has no size of its own; a theme without a wallpaper has neither type nor size.
    f.wallpaper = sw::Wallpaper::Web;
    f.customizable = true;
    CHECK(sw::TagsFor(f) == (Tags{L"Theme", L"Web", L"Dynamic resolution", L"Customizable", L"Questionable"}));
    // A scene is drawn at the display's resolution: only its shape is a tag.
    f.wallpaper = sw::Wallpaper::Scene;
    f.width = 3840;
    f.height = 2160;
    CHECK(sw::TagsFor(f) == (Tags{L"Theme", L"Scene", L"Customizable", L"Questionable"}));
    f.width = 1080;
    f.height = 1920;
    CHECK(sw::TagsFor(f) == (Tags{L"Theme", L"Scene", L"Portrait", L"Customizable", L"Questionable"}));
    f.customizable = false;
    f.wallpaper = sw::Wallpaper::None;
    CHECK(sw::TagsFor(f) == (Tags{L"Theme", L"Questionable"}));
    // A genre or rating that is not one of the Workshop's is left out, for the dialog to ask for.
    f.genre = L"anime";
    f.rating = L"mature";
    CHECK(sw::TagsFor(f) == (Tags{L"Theme"}));
    CHECK(sw::IsRating(L"Everyone") && sw::IsRating(L"Questionable") && !sw::IsRating(L"") && !sw::IsRating(L"Adult"));

    CHECK(sw::ComponentTagsFor(L"weather", L"Everyone") == (Tags{L"Component", L"Weather", L"Everyone"}));
    CHECK(sw::ComponentTagsFor(L"", L"Everyone") == (Tags{L"Component", L"Uncategorized", L"Everyone"}));
}

TEST(EveryTagPublishedIsInTheWorkshopsList) {
    std::vector<uint8_t> bytes;
    json::Value list;
    CHECK(secure::ReadFileBytes(L"" ANIMELOGON_STEAM_TAGS, &bytes, 65536));
    CHECK(json::Parse(FromUtf8(std::string_view((const char *)bytes.data(), bytes.size())), &list));
    std::set<std::wstring> listed;
    size_t count = 0;
    for (const auto &[group, tags] : list.Members())
        for (const json::Value &t : tags.Items()) {
            listed.insert(t.Str());
            ++count;
        }
    CHECK(listed.size() == count);  // Steam's tags are in no groups: none may be in two here

    // Everything a theme or component can be published with, and nothing else is in the list.
    std::set<std::wstring> made;
    auto add = [&made](const std::vector<std::wstring> &tags) { made.insert(tags.begin(), tags.end()); };
    for (const wchar_t *genre : sw::kGenres)
        for (sw::Wallpaper w : {sw::Wallpaper::Picture, sw::Wallpaper::Video, sw::Wallpaper::Web, sw::Wallpaper::Scene})
            for (auto [width, height] : {std::pair{3840, 2160}, {3440, 1440}, {1080, 1920}}) {
                sw::ThemeFacts f;
                f.wallpaper = w;
                f.width = width;
                f.height = height;
                f.sound = f.greeting = f.components = f.customComponents = f.customizable = true;
                f.genre = genre;
                add(sw::TagsFor(f));
            }
    add(sw::ComponentTagsFor(L"", L""));
    for (const wchar_t *category : kComponentCategories) add(sw::ComponentTagsFor(category, L""));
    for (sw::Sexual s : {sw::Sexual::None, sw::Sexual::Suggestive, sw::Sexual::Nudity}) made.insert(sw::RatingFor(s, sw::Violence::None).rating);
    CHECK(made == listed);
}

TEST(AnItemsRatingFollowsFromWhatItShows) {
    using S = sw::Sexual;
    using V = sw::Violence;
    using Names = std::vector<std::wstring>;
    CHECK(sw::RatingFor(S::None, V::None).rating == L"Everyone" && sw::RatingFor(S::None, V::None).descriptors.empty());
    CHECK(sw::RatingFor(S::Suggestive, V::None).rating == L"Questionable" && sw::RatingFor(S::None, V::Mild).rating == L"Questionable");
    // Steam is told nothing of what is mild: an item with a descriptor counts as Mature.
    CHECK(sw::RatingFor(S::Suggestive, V::Mild).descriptors.empty());
    CHECK(sw::RatingFor(S::Nudity, V::None).rating == L"Mature" && sw::RatingFor(S::Nudity, V::Mild).descriptors == (Names{L"nuditySexual"}));
    CHECK(sw::RatingFor(S::Explicit, V::Severe).rating == L"Mature");
    CHECK(sw::RatingFor(S::Explicit, V::Severe).descriptors == (Names{L"adultOnlySexual", L"violenceGore"}));
}

TEST(OnlyAThemeItsAuthorMadeIsPublished) {
    using R = sw::Refusal;
    sw::Records records;
    records.installed[L"700"] = {L"00000000000000aa", L"Theirs", 1, 1};
    records.installed[L"701"] = {L"00000000000000bb", L"Mine", 1, 1};
    records.published[L"701"] = {L"00000000000000cc", 1};
    sw::ThemeSource t;
    t.id = L"0123456789abcdef";
    CHECK(sw::RefusalFor(t, records) == R::None);
    t.id = L"00000000000000aa";
    CHECK(sw::RefusalFor(t, records) == R::Subscribed);
    t.id = L"00000000000000bb";  // one's own item, installed back from the Workshop
    CHECK(sw::RefusalFor(t, records) == R::None);
    t.workshop = L"2521694813";
    CHECK(sw::RefusalFor(t, records) == R::Credited);
    t.scene = true;
    CHECK(sw::RefusalFor(t, records) == (staging::kTakesScenes ? R::Credited : R::Scene));
    t.plugin = true;
    CHECK(sw::RefusalFor(t, records) == R::Plugin);
    t.builtIn = true;
    CHECK(sw::RefusalFor(t, records) == R::BuiltIn);
}

TEST(APackageCarriesComponentsOfItsOwnOnlyWithComponentEntries) {
    std::vector<package::Item> items{{"theme.xml", L"", {}}, {"wallpaper.png", L"", {}}};
    CHECK(!sw::CarriesOwnComponents(items));
    items.push_back({"components/mine.xml", L"", {}});
    CHECK(sw::CarriesOwnComponents(items));
}

TEST(WorkshopItemStateFollowsSteamTheFolderAndWorkshopIni) {
    using S = sw::State;
    sw::Item item;
    item.id = L"3100000001";
    item.subscribed = true;
    item.installed = true;
    item.timeUpdated = 200;
    sw::Folder ok;
    ok.contents = sw::Contents::Ok;
    ok.time = 50;
    sw::Folder bare;
    bare.contents = sw::Contents::None;
    const sw::Folder missing;
    sw::Record record{L"0123456789abcdef", L"Night", 200, 50};

    // Not installed.
    CHECK(sw::StateOf(item, ok, nullptr, false) == S::NotInstalled);
    CHECK(sw::StateOf(item, bare, nullptr, false) == S::Unreadable);
    CHECK(sw::StateOf(item, missing, nullptr, false) == S::NotDownloaded);
    sw::Item notDownloaded = item;
    notDownloaded.installed = false;
    CHECK(sw::StateOf(notDownloaded, ok, nullptr, false) == S::NotDownloaded);
    sw::Item downloading = notDownloaded;
    downloading.downloading = true;
    CHECK(sw::StateOf(downloading, missing, nullptr, false) == S::Downloading);
    // A record whose theme was deleted since counts for nothing.
    CHECK(sw::StateOf(item, ok, &record, false) == S::NotInstalled);

    // Installed.
    CHECK(sw::StateOf(item, ok, &record, true) == S::Installed);
    CHECK(sw::Installable(S::NotInstalled) && sw::Installable(S::Update) && !sw::Installable(S::Installed));
    // Steam has a newer version: downloading it first, then ready to install over the old one.
    sw::Item newer = item;
    newer.timeUpdated = 300;
    newer.needsUpdate = true;
    CHECK(sw::StateOf(newer, ok, &record, true) == S::Downloading);
    newer.needsUpdate = false;
    CHECK(sw::StateOf(newer, ok, &record, true) == S::Update);
    CHECK(sw::StateOf(newer, bare, &record, true) == S::Unreadable);
    // Without Steam's times, by the package having been written since.
    sw::Item offline = item;
    offline.timeUpdated = 0;
    CHECK(sw::StateOf(offline, ok, &record, true) == S::Installed);
    sw::Folder rewritten = ok;
    rewritten.time = 60;
    CHECK(sw::StateOf(offline, rewritten, &record, true) == S::Update);
    // Steam's times decide when both are known, whatever the file's time.
    CHECK(sw::StateOf(item, rewritten, &record, true) == S::Installed);
    // No longer subscribed to: the theme stays, as unsubscribed.
    sw::Item gone = item;
    gone.subscribed = false;
    CHECK(sw::StateOf(gone, missing, &record, true) == S::Unsubscribed);
    CHECK(std::wstring(sw::NameOf(S::Unsubscribed)) == L"unsubscribed" && std::wstring(sw::NameOf(S::NotInstalled)) == L"notInstalled");
}

TEST(AnUpdateTakesAwayOnlyWhatTheStagedPackagesDoNotUseAgain) {
    const std::wstring scratch = Scratch();
    scratch::PlainTarget t(scratch + L"\\data");
    // The installed version: its picture and its component.
    store::PackageResult old;
    CHECK(store::CommitPackage(t, StagePackage(scratch, 1, Component("Badge")), &old) == commit::kOk);
    WallpaperInfo installed;
    std::vector<uint8_t> ini;
    CHECK(secure::ReadFileBytes(store::In(t, WallpaperInfoPath(old.wallpaperId)), &ini, 65536));
    CHECK(ParseWallpaperInfo(FromUtf8(std::string(ini.begin(), ini.end())), &installed));
    const std::string installedComponent = sw::NormalizedComponent(store::In(t, ComponentFilePath(old.components[L"components/badge.xml"])));
    CHECK(!installed.sha256.empty() && !installedComponent.empty());

    // Its update with the same picture and another component: the picture is used again.
    const std::wstring same = StagePackage(scratch, 1, Component("Badge 2"));
    CHECK(sw::StagedWallpaperHash(same + L"\\wallpaper") == installed.sha256);
    sw::Reuse r = sw::StagedReuse({same});
    CHECK(!r.MayRemoveWallpaper(installed.sha256) && r.MayRemoveComponent(installedComponent));
    // And store.cpp agrees.
    store::PackageResult update;
    CHECK(store::CommitPackage(t, same, &update) == commit::kOk && update.wallpaperReused && update.componentsReused.empty());

    // Another picture and the same component: the component is used again, the picture may go.
    const std::wstring other = StagePackage(scratch, 9, Component("Badge"));
    r = sw::StagedReuse({other});
    CHECK(r.MayRemoveWallpaper(installed.sha256) && !r.MayRemoveComponent(installedComponent));
    store::PackageResult third;
    CHECK(store::CommitPackage(t, other, &third) == commit::kOk && !third.wallpaperReused && third.componentsReused.size() == 1);

    // Several staged together: what any of them uses again stays.
    r = sw::StagedReuse({same, other});
    CHECK(!r.MayRemoveWallpaper(installed.sha256) && !r.MayRemoveComponent(installedComponent));
    // One that cannot be looked at: nothing is taken away.
    const std::wstring scene = StagePackage(scratch, 3, Component("X"));
    DeleteFileW((scene + L"\\wallpaper\\image.bmp").c_str());
    r = sw::StagedReuse({scene});
    CHECK(!r.wallpapersKnown && !r.MayRemoveWallpaper(installed.sha256));
    CHECK(sw::StagedReuse({}).MayRemoveWallpaper(installed.sha256) && !sw::Reuse().MayRemoveWallpaper(L""));
    secure::RemoveTree(scratch);
}
