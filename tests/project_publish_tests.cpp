// A project on its way to the Steam Workshop: which project a copied folder is, its theme packed without the
// library having it (app/src/projectbuild.h Pack), the folder that is uploaded (workshop_publish.h) imported as
// whoever subscribes to it gets it, and the picture drawn for it (themepreview.h).
#include "project_box.h"

#include <wrl/client.h>

#include <algorithm>
#include <filesystem>
#include <map>

#include "animelogon/files.h"
#include "animelogon/scenehost.h"
#include "animelogon/sha256.h"
#include "animelogon/skinpreview.h"
#include "steam_workshop.h"
#include "themepreview.h"
#include "workshop_publish.h"

using namespace projectbox;
using namespace app;
namespace fs = std::filesystem;
namespace sw = app::steam_workshop;
namespace wp = app::workshop_publish;

namespace {

std::map<std::wstring, std::string> Everything(const std::wstring &dir) {
    std::map<std::wstring, std::string> all;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::vector<uint8_t> b;
        if (it->is_regular_file(ec) && it->path().filename() != L"lock" && secure::ReadFileBytes(it->path().wstring(), &b, 1 << 28))
            all[it->path().wstring().substr(dir.size())] = std::string(b.begin(), b.end());
    }
    return all;
}

std::unique_ptr<projectbuild::Snapshot> Take(Page &page) {
    return projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
}

wp::Form Filled() {
    wp::Form f;
    f.title = L"Harbour";
    f.visibility = L"private";
    f.genre = L"Landscape";
    return f;
}

bool Has(const std::vector<std::wstring> &list, const wchar_t *what) { return std::find(list.begin(), list.end(), what) != list.end(); }

}  // namespace

// A moved folder is the project it was, and so is a copy on another computer. A copy of one that is still there
// is another project, which keeps the first one's item only to be asked about.
TEST(ProjectCopiedIsAnotherProject) {
    const Box box;
    Page page;
    CHECK(page.Opened(page.projects.Begin(project::Folder::New(box.dir + L"\\first"), Projects::Plain(), L"First", &page.why)));
    project::Info info = page.projects.folder()->info();
    const std::wstring id = info.id;
    info.built = kTheme;
    info.old = {kOther};
    info.item = L"700";
    info.itemOf = id;
    CHECK(page.projects.folder()->Change(info));
    project::Info read;
    CHECK(project::ParseInfo(project::SerializeInfo(info), &read) && read == info && read.OwnItem());
    const std::string state = page.Now();
    page.Close();

    fs::copy(box.dir + L"\\first", box.dir + L"\\copy", fs::copy_options::recursive);
    CHECK(page.Open(box.dir + L"\\copy"));
    const project::Info copy = page.projects.folder()->info();
    CHECK(copy.id != id && copy.built.empty() && copy.old.empty() && copy.item == L"700" && copy.itemOf == id && !copy.OwnItem());
    CHECK(page.projects.id() == copy.id && page.Now() == state && page.library.Entry(copy.id));
    page.Close();
    // The first is untouched, and either keeps its id from now on, however its path is written.
    CHECK(page.Open(box.dir + L"\\first") && page.projects.folder()->info() == info);
    page.Close();
    CHECK(page.Open(box.dir + L"\\copy") && page.projects.folder()->info() == copy);
    page.Close();
    CHECK(page.Open(box.dir + L"\\copy\\..\\FIRST") && page.projects.folder()->info() == info);
    page.Close();

    fs::rename(box.dir + L"\\first", box.dir + L"\\moved");
    CHECK(page.Open(box.dir + L"\\moved") && page.projects.folder()->info() == info);
    page.Close();
    // Where no project was opened before.
    DeleteFileW((paths::UserDataDir() + L"\\projects.txt").c_str());
    fs::copy(box.dir + L"\\moved", box.dir + L"\\elsewhere", fs::copy_options::recursive);
    CHECK(page.Open(box.dir + L"\\elsewhere") && page.projects.folder()->info() == info && page.projects.folder()->info().OwnItem());
}

// A folder prepared with the id of a theme in the library is a project of its own: nothing kept for the theme by its id
// is taken for the project's, whatever is done with it.
TEST(ProjectWithAnInstalledThemesIdIsAnother) {
    const Box box;
    Page page;
    // The theme is on the logon screen, a favourite and in the rotation, adjusted, and published.
    CHECK(page.library.Open(kTheme) && page.library.SetBrightness(0.5f, 0) && page.library.Save());
    page.library.Close();
    Settings set = LoadSettings(false);
    set.favorites = {kTheme};
    set.rotationThemes = {kTheme};
    const std::string text = ToUtf8(SerializeSettings(set));
    CHECK(scratch::WriteFileBytes(paths::SettingsPath(), text.data(), text.size()));
    page.library.Reload();
    steam_workshop::Records records;
    records.published[L"700"] = {kTheme, 1, steam_workshop::Kind::Theme};
    CHECK(paths::CreateDirectories(paths::UserDataDir()) && steam_workshop::SaveRecords(steam_workshop::RecordsPath(), records));

    const auto bytes = [](const std::wstring &path) {
        std::vector<uint8_t> b;
        CHECK(secure::ReadFileBytes(path, &b, 1 << 20) && !b.empty());
        return b;
    };
    CHECK(page.New(box.file, L"Harbour"));
    const std::wstring dir = page.projects.folder()->dir();
    page.Close();
    const std::vector<uint8_t> settings = bytes(paths::SettingsPath()), theme = bytes(ThemeFilePath(kTheme));
    // `readable`: whether the theme's file reads; the id is taken all the same.
    for (const bool readable : {true, false}) {
        if (!readable) CHECK(scratch::WriteFileBytes(ThemeFilePath(kTheme), "?", 1));
        project::Info info;
        CHECK(project::ReadInfo(dir, &info));
        info.id = info.itemOf = info.built = kTheme;
        info.old = {kTheme};
        info.item = L"700";
        const std::string prepared = project::SerializeInfo(info);
        CHECK(scratch::WriteFileBytes(dir + L"\\project.ini", prepared.data(), prepared.size()));

        CHECK(page.Open(dir));
        info = page.projects.folder()->info();
        CHECK(info.id != kTheme && page.projects.id() == info.id && info.built.empty() && info.old.empty() && info.item.empty() && info.itemOf.empty());
        CHECK(records.ItemOf(steam_workshop::Kind::Theme, info.id).empty());
        CHECK(page.Clock(readable ? L"4" : L"5") && bytes(paths::SettingsPath()) == settings);
        if (readable) {
            std::wstring made;
            CHECK(page.Build(&made) == app::projectbuild::Outcome::Done && made != kTheme);
            // What the window does with the records once a project is built.
            CHECK(!records.Move(steam_workshop::Kind::Theme, info.id, made) && records.ItemOf(steam_workshop::Kind::Theme, kTheme) == L"700");
            theme::Theme t;
            CHECK(LoadTheme(kTheme, &t, nullptr) && bytes(ThemeFilePath(kTheme)) == theme);
        }
        page.Close();
        CHECK(bytes(paths::SettingsPath()) == settings);
        // It keeps the id it was given.
        CHECK(page.Open(dir) && page.projects.id() == info.id);
        page.Close();
    }
}

// Nor of a theme only settings.ini still knows, as while the library's drive is off; nor are the ids of what else is there.
TEST(ProjectWithAnIdFromSettingsIsAnother) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour"));
    const std::wstring dir = page.projects.folder()->dir(), id = page.projects.id(), gone = L"00000000000000c5";
    page.Close();
    const auto text = [] {
        std::vector<uint8_t> b;
        CHECK(secure::ReadFileBytes(paths::SettingsPath(), &b, 1 << 20));
        return std::string(b.begin(), b.end());
    };
    const auto write = [](const Settings &s) {
        const std::string t = ToUtf8(SerializeSettings(s));
        CHECK(scratch::WriteFileBytes(paths::SettingsPath(), t.data(), t.size()));
    };
    const Settings plain = LoadSettings(false);
    for (int how = 0; how < 4; ++how) {
        project::Info info;
        CHECK(project::ReadInfo(dir, &info));
        info.id = gone;
        const std::string prepared = project::SerializeInfo(info);
        CHECK(scratch::WriteFileBytes(dir + L"\\project.ini", prepared.data(), prepared.size()));
        Settings s = plain;
        if (how == 0) s.themeOverrides[gone].brightness = 0.5f;
        if (how == 1) s.favorites = {gone};
        if (how == 2) s.rotationThemes = {kTheme, gone};
        // The id within a longer one, and not a theme's.
        if (how == 3) s.themeOverrides[kTheme].instances[L"clock"].values[L"p1.font"] = L"ab" + gone + std::wstring(46, L'c');
        write(s);
        const std::string before = text();
        if (how == 3) CHECK(before.find(ToUtf8(gone)) != std::string::npos);
        CHECK(page.Open(dir) && (page.projects.id() == gone) == (how == 3));
        CHECK(!page.library.settings().OverridesFor(page.projects.id()).brightness);
        // It is saved, and what else is changed too.
        CHECK(page.Clock(std::to_wstring(how + 2).c_str()) && text() == before);
        CHECK(page.library.SetGlobal(L"favorite." + kTheme, L"true") && page.library.Save() && text() != before);
        page.Close();
    }
    // Adjustments that come to be there under its id are neither shown as its own nor taken away.
    write(plain);
    CHECK(page.Open(dir) && page.projects.id() == gone);
    Settings s = plain;
    s.themeOverrides[gone].brightness = 0.25f;
    write(s);
    page.library.Reload();
    CHECK(!page.library.settings().OverridesFor(gone).brightness);
    CHECK(page.Clock(L"7") && page.library.SetGlobal(L"favorite." + kTheme, L"true") && page.library.Save());
    CHECK(LoadSettings(false).OverridesFor(gone).brightness == 0.25f && LoadSettings(false).OverridesFor(gone).instances.empty());
}

// Which item a project is published over is what this computer knows, not what its folder says.
TEST(ProjectsItemIsTheOnePublishedFromItHere) {
    const std::wstring id = L"00000000000000c1", theme = L"00000000000000c2", other = L"00000000000000c3", here = L"D:\\here", away = L"E:\\away";
    project::Info info;
    info.id = info.itemOf = id;
    info.item = L"700";
    sw::Records records;
    builtthemes::Record built;
    const auto is = [&](const wchar_t *item, bool copied) {
        const wp::ProjectItem i = wp::ItemOfProject(info, here, records, built);
        return i.item == item && i.copied == copied && (item == std::wstring() || wp::PublishedFrom(info, here, item, records, built) == !copied);
    };
    // Its folder alone says so: moved to another computer, or prepared by somebody.
    CHECK(is(L"700", true));
    // Another theme's item, or another kind's.
    records.published[L"700"] = {other, 1, sw::Kind::Theme};
    CHECK(is(L"700", true));
    records.published[L"700"] = {id, 1, sw::Kind::Component};
    CHECK(is(L"700", true));
    // Published from a project of its id, but nobody knows where, or somewhere else: whether its folder names it or not.
    records.published[L"700"] = {id, 1, sw::Kind::Theme};
    CHECK(is(L"700", true));
    built.Publish(id, L"700", away);
    CHECK(is(L"700", true));
    info.item = info.itemOf = L"";
    CHECK(is(L"700", true));
    // Published from it here, as after a first upload that failed.
    built.Publish(id, L"700", here);
    CHECK(is(L"700", false));
    // What is known here goes before what the folder says.
    info.item = L"800";
    info.itemOf = id;
    CHECK(is(L"700", false) && !wp::PublishedFrom(info, here, L"800", records, built));

    // Published as the theme built from it, here or elsewhere.
    built.items.clear();
    info.item = info.itemOf = L"";
    records.published[L"700"] = {theme, 1, sw::Kind::Theme};
    CHECK(is(L"", false));
    built.Add(id, theme, away);
    CHECK(is(L"700", true));
    built.Add(id, theme, here);
    CHECK(is(L"700", false));
    // A copy names the first one's; and with nothing known there is none.
    info.id = other;
    info.item = L"700";
    info.itemOf = id;
    CHECK(is(L"700", true));
    info.item.clear();
    CHECK(is(L"", false));

    // Built again, its items are the new theme's, but not those published from a project of its id elsewhere.
    const std::wstring next = L"00000000000000c4";
    records.published = {{L"700", {theme, 1, sw::Kind::Theme}}, {L"701", {id, 1, sw::Kind::Theme}}, {L"702", {id, 1, sw::Kind::Theme}}};
    built = {};
    built.Publish(id, L"701", away);
    built.Publish(id, L"702", here);
    CHECK(wp::MoveItems(id, here, theme, next, built, &records));
    CHECK(records.published[L"700"].id == next && records.published[L"701"].id == id && records.published[L"702"].id == next);
    CHECK(!wp::MoveItems(id, here, L"", next, built, &records));
}

// Those published before there was a record are taken from workshop.ini, for the projects opened here before.
TEST(ProjectsItemsAreFilledOnce) {
    const Box box;
    Page page;
    const std::wstring dir = box.dir + L"\\one";
    CHECK(page.Opened(page.projects.Begin(project::Folder::New(dir), Projects::Plain(), L"One", &page.why)));
    std::wstring theme;
    CHECK(page.Build(&theme) == app::projectbuild::Outcome::Done);
    project::Info info = page.projects.folder()->info();
    info.item = L"701";
    info.itemOf = info.id;
    CHECK(page.projects.folder()->Change(info));
    page.Close();
    sw::Records records;
    records.published = {{L"700", {info.id, 1, sw::Kind::Theme}}, {L"701", {theme, 1, sw::Kind::Theme}}, {L"702", {kTheme, 1, sw::Kind::Theme}}};
    CHECK(sw::SaveRecords(sw::RecordsPath(), records) && DeleteFileW(builtthemes::Path().c_str()) && page.Open(dir));
    const builtthemes::Record built = builtthemes::Load();
    const std::wstring here = builtthemes::RealFolder(dir);
    CHECK(built.items.size() == 2 && built.PublishedIn(info.id, L"700", here) && built.PublishedIn(info.id, L"701", here) && built.BuiltIn(info.id, theme, here));
    // A project moved, and said to be: what was published from it is its own again.
    page.Close();
    const std::wstring moved = box.dir + L"\\moved";
    fs::rename(dir, moved);
    CHECK(page.Open(moved) && wp::ItemOfProject(info, builtthemes::RealFolder(moved), records, builtthemes::Load()).copied);
    CHECK(page.Build(&theme) == app::projectbuild::Outcome::Done && page.questions.size() == 1);
    const std::wstring there = builtthemes::RealFolder(moved);
    CHECK(!wp::ItemOfProject(page.projects.folder()->info(), there, records, builtthemes::Load()).copied);
    // Only the theme's: one published as the project itself was not asked about.
    CHECK(wp::PublishedFrom(info, there, L"701", records, builtthemes::Load()) && !wp::PublishedFrom(info, there, L"700", records, builtthemes::Load()));
    records.published.erase(L"701");
    info.item = info.itemOf = L"";
    const wp::ProjectItem asked = wp::ItemOfProject(info, there, records, builtthemes::Load());
    CHECK(asked.copied && asked.item == L"700");
}

// Any number of projects opened since, the first one is still known.
TEST(ProjectCopiedLongAfterItWasOpened) {
    const Box box;
    Page page;
    const auto make = [&](const std::wstring &name) {
        return page.Opened(page.projects.Begin(project::Folder::New(box.dir + L"\\" + name), Projects::Plain(), name, &page.why));
    };
    CHECK(make(L"first"));
    const std::wstring id = page.projects.id();
    for (int n = 0; n < 25; ++n) CHECK(make(L"p" + std::to_wstring(n)));
    page.Close();
    CHECK(Projects::Recent().size() == 20);
    fs::copy(box.dir + L"\\first", box.dir + L"\\copy", fs::copy_options::recursive);
    CHECK(page.Open(box.dir + L"\\copy") && page.projects.id() != id);
}

// Taken off the list of recent ones, a project is as it was, and known all the same; opened again, it is listed.
TEST(ProjectTakenOffTheList) {
    const Box box;
    Page page;
    using List = std::vector<std::wstring>;
    const std::wstring a = box.dir + L"\\a", b = box.dir + L"\\b";
    for (const std::wstring &dir : {a, b}) CHECK(page.Opened(page.projects.Begin(project::Folder::New(dir), Projects::Plain(), L"One", &page.why)));
    const std::wstring id = page.projects.id();
    page.Close();
    CHECK(Projects::Recent() == (List{b, a}));
    Projects::Unlist(b);
    CHECK(Projects::Recent() == List{a} && Projects::Known() == (List{b, a}));
    project::Info info;
    CHECK(project::ReadInfo(b, &info) && info.id == id);
    // A copy of it is told from it still.
    fs::copy(b, box.dir + L"\\copy", fs::copy_options::recursive);
    CHECK(page.Open(box.dir + L"\\copy") && page.projects.id() != id);
    page.Close();
    CHECK(Projects::Recent() == (List{box.dir + L"\\copy", a}));
    CHECK(page.Open(b) && page.projects.id() == id);
    page.Close();
    CHECK(Projects::Recent() == (List{b, box.dir + L"\\copy", a}));
}

// What a folder says of itself is held to what the program would have written.
TEST(ProjectInfoIsCleaned) {
    const auto read = [](const std::wstring &name, const std::string &more = "") {
        project::Info info;
        CHECK(project::ParseInfo("format = 1\r\nid = 00000000000000c1\r\nname = " + ToUtf8(name) + "\r\n" + more, &info));
        return info;
    };
    CHECK(read(L"Harbour").name == L"Harbour" && read(L"\x202E" L"gnp.exe\x2066 a\x0007" L"b").name == L"gnp.exe a b");
    CHECK(read(std::wstring(500, L'x')).name == std::wstring(theme::kMaxLabel, L'x'));
    CHECK(read(std::wstring(theme::kMaxLabel - 1, L'x') + L"\xD83D\xDE00").name == std::wstring(theme::kMaxLabel - 1, L'x'));
    const std::wstring unnamed = read(L"").name;
    CHECK(!unnamed.empty() && read(L"\x200F\x202E  ").name == unnamed);
    CHECK(read(L"a", "item = 700\r\n").item == L"700" && read(L"a", "item = " + std::string(300, '7') + "\r\n").item.empty() && read(L"a", "item = 0\r\n").item.empty());
}

// One of the recent ones is given another name without being opened here.
TEST(ProjectRenamedFromTheList) {
    const Box box;
    Page page;
    const std::wstring a = box.dir + L"\\a", b = box.dir + L"\\b";
    for (const std::wstring &dir : {a, b}) CHECK(page.Opened(page.projects.Begin(project::Folder::New(dir), Projects::Plain(), L"One", &page.why)));
    const auto name = [](const std::wstring &dir) {
        project::Info info;
        return project::ReadInfo(dir, &info) ? info.name : std::wstring();
    };
    const std::wstring id = page.projects.id();
    CHECK(page.projects.Rename(a, L" Two ", &page.why) && name(a) == L"Two" && name(b) == L"One" && page.projects.id() == id);
    // The one open here is renamed as it is from its page.
    CHECK(page.projects.Rename(b, L"Three", &page.why) && name(b) == L"Three" && page.projects.folder()->info().name == L"Three");
    page.why.clear();
    CHECK(!page.projects.Rename(a, L"  ", &page.why) && !page.why.empty() && name(a) == L"Two");
    page.why.clear();
    CHECK(!page.projects.Rename(box.dir + L"\\none", L"Four", &page.why) && !page.why.empty());
    // Another window has it.
    const std::unique_ptr<project::Folder> held = project::Folder::Open(a);
    page.why.clear();
    CHECK(held && held->writable() && !page.projects.Rename(a, L"Five", &page.why) && !page.why.empty() && name(a) == L"Two");
}

TEST(ProjectPublishedAsWhoeverGetsItHasIt) {
    if (!CanDraw()) return;
    const Box box;
    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows, MAX_PATH);
    std::vector<uint8_t> arial;
    CHECK(secure::ReadFileBytes(std::wstring(windows) + L"\\Fonts\\arial.ttf", &arial, (size_t)files::kMaxFontBytes));
    const std::wstring font = Sha256Of(arial.data(), arial.size());
    files::File f;
    f.kind = files::Kind::Font;
    f.name = L"arial.ttf";
    f.family = L"Arial";
    f.format = L"ttf";
    const std::string fontInfo = files::Serialize(f);
    CHECK(paths::CreateDirectories(files::Dir()) && scratch::WriteFileBytes(files::FontPath(font, L"ttf"), arial.data(), arial.size()) &&
          scratch::WriteFileBytes(files::InfoPath(font), fontInfo.data(), fontInfo.size()));
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate() && page.Clock(L"4") && page.Edited(page.library.SetValue(L"clock", L"font", font, 0)));
    CHECK(page.Edit(LR"({"do":"add","kind":"fill","color":"#802040"},{"do":"rename","id":"fill-1","name":"Pier"},{"do":"set","id":"fill-1","values":{"width":600,"height":1080}})"));
    CHECK(projectbuild::BuiltAsScene(*page.projects.folder(), page.projects.now()) == projectbuild::AsScene::No);
    const std::wstring project = page.projects.folder()->dir(), work = box.dir + L"\\work";
    const auto library = Everything(paths::DataDir()), folder = Everything(project), person = Everything(paths::UserDataDir());
    const std::string now = page.Now();
    const auto untouched = [&] {
        return Everything(paths::DataDir()) == library && Everything(project) == folder && Everything(paths::UserDataDir()) == person && page.Now() == now;
    };
    CHECK(CreateDirectoryW(work.c_str(), nullptr));

    // Given up, it leaves nothing but what the caller removes.
    auto taken = Take(page);
    const std::atomic<bool> stop{true}, cancel{false};
    projectbuild::Packed packed = projectbuild::Pack(*taken, work + L"\\packed", false, stop);
    CHECK(!packed.ok && packed.error.empty() && untouched());
    // And again in the same place.
    packed = projectbuild::Pack(*taken, work + L"\\packed", false, cancel);
    if (!packed.ok) std::printf("  not packed: %s\n", ToUtf8(packed.error).c_str());
    CHECK(packed.ok && untouched());

    // Its picture is drawn from what was packed.
    const std::wstring cover = work + L"\\cover.jpg";
    paths::UseSandbox(packed.root);
    const themepreview::Made drawn = themepreview::Cover({}, packed.theme, DiskStore(), cover, true);
    paths::UseSandbox(box.dir);
    CHECK(drawn.ok);

    const wp::Made made = wp::MakeProjectFolder(packed, Filled(), page.library.settings(), cover, work);
    CHECK(made.ok && sw::Inspect(made.folder).contents == sw::Contents::Ok && made.item.title == L"Harbour");
    CHECK(Has(made.item.tags, L"Picture") && Has(made.item.tags, L"Landscape") && untouched());
    size_t uploaded = 0;
    for (const auto &e : fs::directory_iterator(made.folder)) uploaded += e.exists() ? 1 : 0;
    CHECK(uploaded == 3);  // the package, its picture and workshop.json

    // As a subscriber's library has it.
    const std::wstring import = staging::NewImportDir();
    const scratch::PlainTarget theirs(box.dir + L"\\theirs");
    store::PackageResult result;
    CHECK(staging::Package(made.folder + L"\\" + workshop_item::PackageName(workshop_item::Kind::Theme), import, cancel, {}).ok &&
          store::CommitPackage(theirs, import, &result) == commit::kOk);
    secure::RemoveTree(import);
    theme::Theme t;
    CHECK(scratch::ScratchStore(theirs).LoadTheme(result.themeId, &t, nullptr) && t.name == L"Harbour");
    CHECK(t.layers.size() == 1 && t.layers[0].own && t.layers[0].name == L"Pier");
    const theme::Instance *clock = t.Find(L"clock");
    CHECK(clock && clock->sets.count(L"p1.offset-x") && clock->sets.at(L"p1.offset-x") == L"4" && clock->sets.at(L"font") == font);
    std::vector<uint8_t> carried;
    CHECK(secure::ReadFileBytes(store::In(theirs, files::FontPath(font, L"ttf")), &carried, (size_t)files::kMaxFontBytes) && carried == arial);

    // Every step of the project can still be undone.
    taken.reset();
    CHECK(page.Undo() && page.Redo() && page.Now() == now);
}

// While nobody could install it, a project whose theme has a scene is not published; staging::kTakesScenes alone
// says whether anybody can.
TEST(ProjectWithASceneIsPublishedOnceScenesAreTaken) {
    if (!CanDraw()) return;
    using projectbuild::AsScene;
    const Box box;
    Page page;
    const auto as = [&] { return projectbuild::BuiltAsScene(*page.projects.folder(), page.projects.now()); };
    CHECK(page.New(box.file, L"Harbour") && as() == AsScene::No && page.Animate() && as() == AsScene::No);
    CHECK(page.Edit(LR"({"do":"add","kind":"fill","color":"#802040"},{"do":"set","id":"fill-1","values":{"width":1920,"height":1080}})") && as() == AsScene::No);
    CHECK(page.Edited(!page.library.AddInstance(L"battery", 0).empty()));
    CHECK(page.library.Edited(page.projects.id()).Stack() == (std::vector<std::wstring>{L"battery", L"fill-1", L"clock"}));
    CHECK(page.Edit(LR"({"do":"add","kind":"particles","preset":"petals"})") && as() == AsScene::Moves);
    // Hidden, it is not built, and nothing moves.
    CHECK(page.Edit(LR"({"do":"set","id":"particles-1","values":{"hidden":true}})") && as() == AsScene::No && page.Undo() && as() == AsScene::Moves);
    sw::ThemeSource source;
    source.id = page.projects.id();
    source.scene = true;
    CHECK(sw::RefusalFor(source, {}, false) == sw::Refusal::Scene && sw::RefusalFor(source, {}, true) == sw::Refusal::None);

    const std::wstring work = box.dir + L"\\work";
    CHECK(CreateDirectoryW(work.c_str(), nullptr));
    const std::atomic<bool> cancel{false};
    const projectbuild::Packed packed = projectbuild::Pack(*Take(page), work + L"\\packed", false, cancel);
    CHECK(packed.ok == staging::kTakesScenes && packed.error.empty() == staging::kTakesScenes);
    if (packed.ok) {
        paths::UseSandbox(packed.root);
        const bool drawn = themepreview::Cover({}, packed.theme, DiskStore(), work + L"\\cover.jpg", true).ok;
        paths::UseSandbox(box.dir);
        CHECK(drawn);
        const wp::Made made = wp::MakeProjectFolder(packed, Filled(), page.library.settings(), work + L"\\cover.jpg", work);
        CHECK(made.ok && sw::Inspect(made.folder).contents == sw::Contents::Ok);
    }

    // The picture of a theme with a scene, whatever it is drawn for: the battery is behind the layer over it.
    std::wstring built;
    CHECK(page.Build(&built) == projectbuild::Outcome::Done);
    Settings with, without;
    without.themeOverrides[built].instances[L"battery"].visible = false;
    Picture a, b;
    CHECK(themepreview::Cover(with, built, DiskStore(), work + L"\\a.jpg").ok && LoadPicture(work + L"\\a.jpg", 0, &a));
    CHECK(themepreview::Cover(without, built, DiskStore(), work + L"\\b.jpg").ok && LoadPicture(work + L"\\b.jpg", 0, &b));
    int off = a.bgra.size() == b.bgra.size() ? 0 : 999;
    for (size_t i = 0; i < a.bgra.size() && i < b.bgra.size(); ++i) off = std::max(off, std::abs(a.bgra[i] - b.bgra[i]));
    std::printf("  the battery behind a layer changes the picture by %d\n", off);
    CHECK(off <= 8);
}
