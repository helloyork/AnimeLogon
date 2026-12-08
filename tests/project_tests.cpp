// An author's projects: their folders (app/src/projectfolder.h), the window's library over one (projects.h), and
// building one into a sandbox's library (projectbuild.h) through the same importer and the same commands
// the elevated helper runs.
#include "project_box.h"

#include <wrl/client.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <thread>

#include "animelogon/files.h"
#include "animelogon/scenehost.h"
#include "animelogon/sha256.h"
#include "junction.h"

using namespace projectbox;
using namespace app;
namespace fs = std::filesystem;
using project::Moment;
using projectbuild::Outcome;
using scenedraft::Pixels;

namespace {

std::string Bytes(const std::wstring &path) {
    std::vector<uint8_t> b;
    return secure::ReadFileBytes(path, &b, 1 << 28) ? std::string(b.begin(), b.end()) : std::string("none");
}
// Every file under a folder with what it holds, but for the locks, which hold nothing.
std::map<std::wstring, std::string> Everything(const std::wstring &dir) {
    std::map<std::wstring, std::string> all;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec) && it->path().filename() != L"lock") all[it->path().wstring().substr(dir.size())] = Bytes(it->path().wstring());
    return all;
}

Pixels Mask(int side, uint8_t seed) {
    Pixels p;
    p.format = scenedraft::Format::Mask;
    p.width = p.height = side;
    p.bytes.resize((size_t)side * side);
    for (size_t i = 0; i < p.bytes.size(); ++i) p.bytes[i] = (uint8_t)((i / side) % 64 < 8 ? seed : 0);
    return p;
}

Moment Of(const std::string &edits, const std::wstring &pixels = L"") {
    Moment m = Projects::Plain();
    m.edits = project::Text(edits);
    if (!pixels.empty()) {
        auto a = std::make_shared<project::Animation>();
        a->scene.document = "<scene/>\n\nline\n";
        a->scene.pixels[L"mask-1"] = pixels;
        a->names[L"layer-1"] = L"头发 = a b";
        m.animation = a;
    }
    return m;
}

// Scenes are imported by scene.exe, which needs a real graphics adapter, as hosted runners have none.
bool CanImport() {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC d{};
    std::wstring why;
    if (scene::Device(&device, &why) && SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&d)) &&
        !(d.VendorId == 0x1414 && d.DeviceId == 0x8c))
        return true;
    std::printf("  skipped: no hardware adapter to import a scene with\n");
    return false;
}

std::vector<std::wstring> Built(const std::wstring &name) {
    std::vector<std::wstring> ids;
    for (const ThemeEntry &e : ListThemes())
        if (e.name == name) ids.push_back(e.id);
    return ids;
}
// The library's wallpapers that came from no one but a project.
std::vector<WallpaperInfo> Made() {
    std::vector<WallpaperInfo> list = ListWallpapers();
    list.erase(std::remove_if(list.begin(), list.end(), [](const WallpaperInfo &w) { return w.builtIn || w.id == kPicture || w.id == kOther; }), list.end());
    return list;
}

}  // namespace

TEST(ProjectPixelsAreKeptExactly) {
    Pixels color;
    color.width = 33;
    color.height = 7;
    for (int i = 0; i < 33 * 7 * 4; ++i) color.bytes.push_back((uint8_t)(i * 7919 >> 3));
    Pixels rig;  // the bytes of a rig's file, which pass through here unread
    rig.format = scenedraft::Format::Rig;
    rig.width = 100001;
    rig.height = 1;
    for (int i = 0; i < rig.width; ++i) rig.bytes.push_back((uint8_t)(i * i >> 7));
    for (const Pixels &p : {color, Mask(512, 255), Mask(1, 3), rig}) {
        const std::wstring name = project::NameOf(p);
        std::vector<uint8_t> file = project::Pack(p);
        Pixels back;
        CHECK(name.size() == 64 && project::Unpack(file, name, &back) && back.format == p.format && back.width == p.width && back.bytes == p.bytes);
        // Under another name or cut short they are not those pixels; changed, they never pass for others.
        CHECK(!project::Unpack(file, std::wstring(64, L'0'), &back));
        for (size_t i = 0; i < file.size(); i += 1 + file.size() / 50) {
            file[i] ^= 1;
            CHECK(!project::Unpack(file, name, &back) || back.bytes == p.bytes);
            file[i] ^= 1;
        }
        file.resize(file.size() / 2);
        CHECK(!project::Unpack(file, name, &back));
    }
    CHECK(project::Pack(Mask(512, 255)).size() < 512 * 512 / 10);
    // The same bytes of another shape are other pixels.
    Pixels turned = color;
    std::swap(turned.width, turned.height);
    CHECK(project::NameOf(turned) != project::NameOf(color));
    turned.width = 5;
    CHECK(project::NameOf(turned).empty() && project::Pack(turned).empty());
}

TEST(ProjectStateAndInfoReadBack) {
    for (const Moment &m : {Of(""), Of("clock.p1.offset-x = 4\nfit = fit\n"), Of("x = 1\n", std::wstring(64, L'a'))}) {
        const std::string text = project::Serialize(m);
        Moment back;
        CHECK(project::Parse(text, &back) && back == m);
        // Anything missing from it, or anywhere changed in it, and it is not a state.
        for (size_t i = 0; i < text.size(); ++i) {
            CHECK(!project::Parse(std::string_view(text).substr(0, i), &back));
            std::string other = text;
            other[i] ^= 4;
            CHECK(!project::Parse(other, &back));
        }
    }
    project::Info info{L"0123456789abcdef", L"A = b海", L"00000000000000c1", {L"00000000000000c3", L"00000000000000c4"}, L"3141592653"}, read;
    CHECK(project::ParseInfo(project::SerializeInfo(info), &read) && read == info);
    info.old.clear();
    info.built = info.item = L"";
    CHECK(project::ParseInfo(project::SerializeInfo(info), &read) && read == info);
    CHECK(!project::ParseInfo("format = 2\r\nid = 0123456789abcdef\r\n", &read) && !project::ParseInfo("", &read) && !project::ParseInfo("format = 1\r\n", &read));
    // What a theme's page changes goes there and back by settings.ini's own words.
    ThemeOverrides o;
    o.wallpaper = kOther;
    o.brightness = 0.49f;
    o.order = std::vector<std::wstring>{L"b", L"clock"};
    o.instances[L"clock"].values[L"p1.offset-x"] = L"4";
    const std::string edits = EditsOf(o);
    CHECK(edits.find("brightness = 0.49") != std::string::npos && EditsOf(OverridesOf(edits)) == edits && EditsOf({}).empty());
    CHECK(OverridesOf(edits).wallpaper == kOther && OverridesOf(edits).instances.at(L"clock").values.at(L"p1.offset-x") == L"4");
    Moment named = Of("wallpaper = " + ToUtf8(kOther) + "\nmusic = " + std::string(64, 'c') + "," + std::string(64, 'd') + "\nx = " + std::string(17, 'a') + "\n");
    CHECK(project::Named(named) == (std::set<std::wstring>{kOther, std::wstring(64, L'c'), std::wstring(64, L'd')}));
}

TEST(ProjectFolderHasOneWriter) {
    const Box box;
    const std::wstring dir = box.dir + L"\\p";
    std::wstring first, second;
    int w = 0, h = 0;
    {
        std::unique_ptr<project::Folder> f = project::Folder::New(dir);
        CHECK(f && f->writable());
        if (!f) return;
        // Not a project until it is whole.
        first = f->Put(Mask(64, 1));
        CHECK(!first.empty() && f->Write(Of("", first)) && !project::Folder::Open(dir));
        project::Info info;
        info.id = L"0123456789abcdef";
        CHECK(f->Change(info));
        // Whoever else opens it reads it, and what they read stays while they have it open.
        std::unique_ptr<project::Folder> reader = project::Folder::Open(dir);
        CHECK(reader && !reader->writable() && reader->state() == Of("", first) && reader->Get(first)->bytes == Mask(64, 1).bytes);
        CHECK(!reader->Write(Of("x = 1\n")) && !reader->Change({}) && reader->Put(Mask(64, 9)).empty());
        second = f->Put(Mask(64, 2));
        CHECK(f->Write(Of("", second)));
        f->Tidy();
        CHECK(project::Folder::Open(dir)->state() == Of("", second) && reader->SizeOf(first, &w, &h) && w == 64);
        reader.reset();
        // Alone: what the state does not name goes, and nothing that is not the project's.
        CHECK(scratch::WriteFileBytes(dir + L"\\notes.txt", "mine", 4) && scratch::WriteFileBytes(dir + L"\\pixels\\notes.txt", "mine", 4));
        f->Tidy();
        CHECK(!f->SizeOf(first, &w, &h) && f->SizeOf(second, &w, &h) && !f->Get(first));
    }
    // The next window writes it. What an unfinished write left is neither read nor kept.
    CHECK(scratch::WriteFileBytes(dir + L"\\state.new", "half", 4));
    std::unique_ptr<project::Folder> f = project::Folder::Open(dir);
    CHECK(f && f->writable() && f->state() == Of("", second));
    f->Tidy();
    CHECK(Bytes(dir + L"\\state.new") == "none" && Bytes(dir + L"\\notes.txt") == "mine" && Bytes(dir + L"\\pixels\\notes.txt") == "mine");
    // A file another program holds: the old state stays, and the write says so; let go, it goes through.
    HANDLE held = CreateFileW((dir + L"\\state").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(!f->Write(Of("x = 1\n")) && f->state() == Of("", second));
    CloseHandle(held);
    CHECK(project::Folder::Open(dir)->state() == Of("", second) && f->Write(Of("x = 1\n")));
    // Not in a folder with something in it; and one given up leaves what is not its own.
    CHECK(!project::Folder::New(dir));
    std::unique_ptr<project::Folder> given = project::Folder::New(box.dir + L"\\q");
    CHECK(given && scratch::WriteFileBytes(box.dir + L"\\q\\mine.txt", "mine", 4) && !given->Put(Mask(4, 4)).empty());
    project::Folder::Discard(std::move(given));
    CHECK(Everything(box.dir + L"\\q").size() == 1);
}

// Read over and over while it is written over and over: always one of the states written, whole, with
// its pixels there.
TEST(ProjectIsWholeWheneverItIsRead) {
    const Box box;
    const std::wstring dir = box.dir + L"\\p";
    std::unique_ptr<project::Folder> f = project::Folder::New(dir);
    CHECK(f);
    if (!f) return;
    auto write = [&](int n) { return f->Write(Of(std::to_string(n) + std::string(n % 7 * 1000, '.'), f->Put(Mask(32, (uint8_t)n)))); };
    project::Info info;
    info.id = L"0123456789abcdef";
    CHECK(write(1) && f->Change(info));
    std::atomic<bool> stop{false};
    std::atomic<int> reads{0}, bad{0};
    std::thread reader([&] {
        while (!stop) {
            const std::unique_ptr<project::Folder> r = project::Folder::Open(dir);
            const scenedraft::PixelsRef p = r ? r->Get(r->state().animation->scene.pixels.at(L"mask-1")) : nullptr;
            if (!p || p->bytes[0] != (uint8_t)atoi(r->state().edits->c_str())) ++bad;
            ++reads;
        }
    });
    bool ok = true;
    for (int n = 2; n < 250; ++n) ok = write(n) && ok;
    stop = true;
    reader.join();
    CHECK(ok && bad == 0 && reads > 20);
}

// The clock moved, the picture animated, an effect added, the clock moved, the effect changed: undone in
// that order, on disk as in the window, and settings.ini never written.
TEST(ProjectUndoesEverythingInOrder) {
    const Box box;
    const std::string ini = Bytes(paths::SettingsPath());
    WIN32_FILE_ATTRIBUTE_DATA before{}, after{};
    GetFileAttributesExW(paths::SettingsPath().c_str(), GetFileExInfoStandard, &before);
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.library.open() == page.projects.id());
    const std::wstring dir = page.projects.folder()->dir();
    CHECK(dir == box.dir + L"\\Documents\\AnimeLogon\\Projects\\Harbour" && Projects::Recent() == std::vector<std::wstring>{dir});
    const std::vector<std::function<bool()>> edits{
        [&] { return page.Clock(L"4"); },
        [&] { return page.Animate(); },
        [&] { return page.Edit(LR"({"do":"effectAdd","id":"layer-1","type":"bend"})"); },
        [&] { return page.Clock(L"9"); },
        [&] { return page.Edit(LR"({"do":"effectSet","effect":"bend-1","values":{"strength":0.9}})"); },
    };
    auto disk = [&] { return project::Serialize(project::Folder::Open(dir)->state()); };
    auto clock = [&] {
        const theme::Theme t = page.library.Edited(page.projects.id());
        const auto &sets = t.Find(L"clock")->sets;
        const auto it = sets.find(L"p1.offset-x");
        return it == sets.end() ? std::wstring() : it->second;
    };
    std::vector<std::string> was{page.Now()};
    std::vector<std::wstring> at{clock()};
    for (const auto &edit : edits) {
        CHECK(edit() && page.Now() != was.back() && disk() == page.Now());
        was.push_back(page.Now());
        at.push_back(clock());
    }
    CHECK(at[1] == L"4" && at[3] == L"4" && at[4] == L"9" && page.projects.now().animation);
    for (size_t i = edits.size(); i-- > 0;) CHECK(page.Undo() && page.Now() == was[i] && disk() == was[i] && clock() == at[i]);
    CHECK(!page.projects.CanUndo() && !page.Undo() && !page.projects.now().animation);
    for (size_t i = 1; i < was.size(); ++i) CHECK(page.Redo() && page.Now() == was[i] && disk() == was[i] && clock() == at[i]);
    CHECK(!page.projects.CanRedo());

    // A gesture is one step, over the scene as over the components; edits that change nothing are none.
    for (int i = 1; i <= 9; ++i) CHECK(page.Edit(Format(LR"({"do":"effectSet","effect":"bend-1","values":{"strength":0.%d}})", i), 77));
    CHECK(page.Edit(LR"({"do":"effectSet","effect":"bend-1","values":{"strength":0.9}})") && page.Undo() && page.Now() == was[5]);
    for (const wchar_t *x : {L"1", L"2", L"3"}) CHECK(page.Clock(x, 78));
    CHECK(page.Undo() && page.Now() == was[5]);
    // A slider let go of nowhere is taken with the next thing done, as a step before it.
    page.projects.Gesture(79);
    CHECK(page.library.SetValue(L"clock", L"p1.offset-x", L"7", 79) && page.Now() == was[5]);
    CHECK(page.Edit(LR"({"do":"add","kind":"fill"})") && page.Undo() && clock() == L"7" && page.projects.now().animation->scene == project::Folder::Open(dir)->state().animation->scene);
    CHECK(page.Undo() && page.Now() == was[5]);
    // Several at once are one step or none.
    CHECK(!page.Edit(LR"({"do":"add","kind":"fill"},{"do":"remove","ids":["nobody"]})") && page.Now() == was[5] && !page.why.empty());
    CHECK(page.Edit(LR"({"do":"add","kind":"fill"},{"do":"rename","id":"fill-1","name":"Sky"})") && page.Undo() && page.Now() == was[5]);

    // Another wallpaper takes the scene's place, and the project keeps it for itself.
    CHECK(page.Edited(page.library.SetWallpaper(kOther)) && !page.projects.now().animation && Bytes(dir + L"\\wallpapers\\" + kOther + L"\\image.bmp") != "none");
    CHECK(page.Undo() && page.Now() == was[5] && page.projects.now().animation);

    // Closed, only what the project shows is kept.
    CHECK(page.Edit(LR"({"do":"maskAdd","id":"bend-1","width":16,"height":16,"fill":7})") && page.Edit(LR"({"do":"maskFill","asset":"mask-1","width":16,"height":16,"fill":8})"));
    CHECK(page.Undo() && Everything(dir + L"\\pixels").size() == 3);
    const std::string last = page.Now();
    page.Close();
    CHECK(Everything(dir + L"\\pixels").size() == 2 && Bytes(dir + L"\\wallpapers\\" + kOther + L"\\image.bmp") == "none" && page.library.open().empty());
    CHECK(page.Open(dir) && page.Now() == last && !page.projects.CanUndo());
    GetFileAttributesExW(paths::SettingsPath().c_str(), GetFileExInfoStandard, &after);
    CHECK(Bytes(paths::SettingsPath()) == ini && !CompareFileTime(&before.ftLastWriteTime, &after.ftLastWriteTime));
}

// A project and an installed theme that show the same picture, both in one window.
TEST(ProjectAndInstalledThemesAreApart) {
    const Box box;
    Page page;
    CHECK(page.library.Open(kTheme) && page.Clock(L"2"));
    CHECK(page.Opened(page.projects.Begin(project::Folder::New(box.dir + L"\\p"), Projects::FromTheme(page.library, kTheme), L"Mine", &page.why)));
    const std::wstring id = page.projects.id();
    const std::string start = page.Now();
    auto clock = [&](const std::wstring &theme) { return page.library.Edited(theme).Find(L"clock")->sets.at(L"p1.offset-x"); };
    CHECK(id != kTheme && clock(id) == L"2" && Bytes(box.dir + L"\\p\\wallpapers\\" + kPicture + L"\\image.bmp") == Bytes(WallpaperImagePath(kPicture)));
    CHECK(page.Clock(L"5") && clock(kTheme) == L"2" && page.Animate());
    const std::string mine = page.Now(), ini = Bytes(paths::SettingsPath());
    CHECK(ini.find(ToUtf8(id)) == std::string::npos);
    // The installed theme customised meanwhile, and undone by its own steps.
    CHECK(page.library.Open(kTheme) && page.Clock(L"8") && clock(id) == L"5" && page.Now() == mine && Bytes(paths::SettingsPath()) != ini);
    CHECK(page.library.CanUndo() && page.library.Undo() && page.library.Save() && clock(kTheme) == L"2" && page.Now() == mine && Bytes(paths::SettingsPath()) == ini);
    // Back on the project, everything it can undo is there.
    CHECK(page.library.Open(id) && page.Undo() && page.Undo() && page.Now() == start && clock(kTheme) == L"2");
    // Put on the logon screen, as nothing here offers, it is refused before settings.ini is touched.
    CHECK(page.library.Apply(id, L"") && !page.library.Save() && Bytes(paths::SettingsPath()) == ini);
    page.library.RereadSettings();
    // What the installed theme used going from the library leaves the project whole.
    secure::RemoveTree(WallpaperDir(kPicture));
    page.library.Reload();
    WallpaperInfo w;
    CHECK(page.projects.Store().LoadWallpaper(kPicture, &w, nullptr) && page.Animate());
}

TEST(ProjectBuiltIntoTheLibrary) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Clock(L"4"));
    // Declined, or failed: nothing anywhere has changed.
    const auto everything = Everything(box.dir);
    for (const int answer : {(int)commit::kDeclined, (int)commit::kFailed}) {
        page.answer = answer;
        CHECK(page.Build() == (answer == commit::kDeclined ? Outcome::Declined : Outcome::Failed) && Everything(box.dir) == everything);
    }
    page.answer = -1;
    const std::string ini = Bytes(paths::SettingsPath());
    std::wstring first, second;
    CHECK(page.Build(&first) == Outcome::Done);
    CHECK(Built(L"Harbour") == std::vector<std::wstring>{first} && page.projects.folder()->info().built == first && Bytes(paths::SettingsPath()) == ini);
    theme::Theme t;
    CHECK(LoadTheme(first, &t, nullptr) && t.Find(L"clock")->sets.at(L"p1.offset-x") == L"4" && Made().size() == 1 && Made()[0].kind == WallpaperKind::Image);

    // Put on the logon screen and in the theme list, and adjusted there; then built again.
    {
        Library other(DiskStores());
        CHECK(other.Apply(first, L"") && other.Open(first) && other.SetBrightness(0.5f, 0) && other.SetGlobal(L"rotation.themes", kTheme + L"," + first) && other.Save());
    }
    page.library.RereadSettings();
    CHECK(page.Clock(L"6") && page.Build(&second) == Outcome::Done && second != first);
    const Settings s = LoadSettings(false);
    CHECK(Built(L"Harbour") == std::vector<std::wstring>{second} && Made().size() == 1 && s.theme == second && s.OverridesFor(second).brightness == 0.5f);
    CHECK(std::find(s.rotationThemes.begin(), s.rotationThemes.end(), first) == s.rotationThemes.end());
    CHECK(LoadTheme(second, &t, nullptr) && t.Find(L"clock")->sets.at(L"p1.offset-x") == L"6" && page.projects.folder()->info().old.empty());

    // settings.ini that cannot be written takes the new theme out again.
    SetFileAttributesW(paths::SettingsPath().c_str(), FILE_ATTRIBUTE_READONLY);
    CHECK(page.Build() == Outcome::NotSaved && Built(L"Harbour") == std::vector<std::wstring>{second} && page.projects.folder()->info().built == second);
    SetFileAttributesW(paths::SettingsPath().c_str(), FILE_ATTRIBUTE_NORMAL);
    page.library.RereadSettings();
    CHECK(page.library.settings().theme == second);

    // Renamed, the theme is called so; deleted from the library, it is built afresh.
    CHECK(page.projects.Rename(L" Quay ", &page.why) && !page.projects.Rename(L" ", &page.why));
    page.library.Reload();
    secure::RemoveTree(ThemeDir(second));
    page.library.Reload();
    CHECK(page.Build() == Outcome::Done && Built(L"Quay").size() == 1 && Built(L"Harbour").empty());

    // Another window imports a theme of the same name meanwhile: which is which cannot be told, so the
    // project keeps the one it had, and no theme is removed, then or at the next building.
    const std::wstring had = page.projects.folder()->info().built, stranger = L"00000000000000c1";
    page.meanwhile = [&] {
        CHECK(paths::CreateDirectories(ThemeDir(stranger)) && CopyFileW(ThemeFilePath(had).c_str(), ThemeFilePath(stranger).c_str(), FALSE));
        page.meanwhile = nullptr;
    };
    CHECK(page.Build() == Outcome::Failed && page.projects.folder()->info().built == had && Built(L"Quay").size() == 3);
    CHECK(page.Build() == Outcome::Done && Built(L"Quay").size() == 3 && LoadTheme(stranger, &t, nullptr) && !LoadTheme(had, &t, nullptr));
}

TEST(ProjectWithASceneBuiltAndWritten) {
    if (!CanImport()) return;
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate() && page.Clock(L"4"));
    CHECK(page.Edit(LR"({"do":"effectAdd","id":"layer-1","type":"bend"},{"do":"maskAdd","id":"bend-1","width":64,"height":36,"fill":128})"));
    std::wstring first, second;
    CHECK(page.Build(&first) == Outcome::Done && Made().size() == 1 && Made()[0].kind == WallpaperKind::Scene);
    CHECK(page.Edit(LR"({"do":"effectSet","effect":"bend-1","values":{"strength":0.9}})") && page.Build(&second) == Outcome::Done);
    CHECK(Built(L"Harbour") == std::vector<std::wstring>{second} && Made().size() == 1);
    scenegraph::Document d;
    CHECK(page.library.LoadScene(second, &d) && d.nodes[0].effects[0].params == (scenegraph::Attributes{{L"strength", L"0.9"}}));

    // The folder copied elsewhere and the first one gone: the same project, and the same theme from it.
    const std::wstring dir = page.projects.folder()->dir(), copy = box.dir + L"\\elsewhere\\copy";
    const std::string last = page.Now();
    page.Close();
    fs::create_directories(copy);
    fs::copy(dir, copy, fs::copy_options::recursive);
    secure::RemoveTree(dir);
    CHECK(page.Open(copy) && page.Now() == last && Projects::Recent() == std::vector<std::wstring>{copy});
    CHECK(page.Build() == Outcome::Done && Built(L"Harbour").size() == 1 && Made().size() == 1);

    // Written to a file: what an importer reads, but for the scene it does not take from outside yet.
    const auto taken = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
    const std::wstring file = box.dir + L"\\out.altheme";
    const std::atomic<bool> cancel{false};
    CHECK(taken && projectbuild::WriteTheme(*taken, file, false, cancel, &page.why));
    package::Reader reader, scene;
    std::vector<uint8_t> bytes;
    CHECK(reader.Open(file, &page.why) && reader.Wallpaper() && reader.Wallpaper()->name == "wallpaper.alscene");
    CHECK(reader.Read(*reader.Wallpaper(), 1 << 28, &bytes, &page.why) && scene.OpenBytes(std::move(bytes), &page.why) && scene.Find("pictures/image-1.png") && scene.Find("masks/mask-1.png"));
    const std::wstring import = staging::NewImportDir();
    CHECK(staging::Package(file, import, cancel, {}).ok == staging::kTakesScenes);

    // What is hidden is left out, with the files only it used.
    CHECK(page.Edit(LR"({"do":"effectSet","effect":"bend-1","values":{"hidden":true}})"));
    const auto without = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
    package::Reader less, shown;
    CHECK(without && projectbuild::WriteTheme(*without, box.dir + L"\\less.altheme", false, cancel, &page.why) && less.Open(box.dir + L"\\less.altheme", &page.why) && less.Wallpaper());
    std::vector<uint8_t> xml;
    CHECK(less.Read(*less.Wallpaper(), 1 << 28, &bytes, &page.why) && shown.OpenBytes(std::move(bytes), &page.why) && shown.Find("pictures/image-1.png") && !shown.Find("masks/mask-1.png"));
    CHECK(shown.Find("scene.xml") && shown.Read(*shown.Find("scene.xml"), 1 << 20, &xml, &page.why));
    CHECK(std::string(xml.begin(), xml.end()).find("hidden") == std::string::npos && std::string(xml.begin(), xml.end()).find("bend") == std::string::npos);
    secure::RemoveTree(import);
}

// A project of an installed theme keeps what the theme uses, and builds with it once it is gone.
TEST(ProjectKeepsWhatItsThemeUses) {
    const Box box;
    // A second of sound, as the library keeps one.
    const std::vector<uint8_t> pcm(48000 * 4, 7), wav = CanonicalWav(pcm.data(), pcm.size());
    files::File sound;
    sound.name = L"tune.wav";
    sound.seconds = 1;
    const std::wstring music = Sha256Of(wav.data(), wav.size());
    const std::string info = files::Serialize(sound);
    CHECK(paths::CreateDirectories(files::Dir()) && scratch::WriteFileBytes(files::SoundPath(music), wav.data(), wav.size()) &&
          scratch::WriteFileBytes(files::InfoPath(music), info.data(), info.size()));
    Page page;
    CHECK(page.library.Open(kTheme) && page.library.SetMusic(music) && page.library.Save());
    CHECK(page.Opened(page.projects.Begin(project::Folder::New(box.dir + L"\\p"), Projects::FromTheme(page.library, kTheme), L"Mine", &page.why)));
    CHECK(Bytes(box.dir + L"\\p\\files\\" + music + L".wav") == std::string(wav.begin(), wav.end()));
    page.library.Open(kTheme);
    CHECK(page.library.Reset() && page.library.Save());
    secure::RemoveTree(files::Dir());
    page.library.Reload();
    std::wstring built;
    CHECK(page.library.Music(page.projects.id()).source == music::Source::File && page.Build(&built) == Outcome::Done);
    theme::Theme t;
    CHECK(LoadTheme(built, &t, nullptr) && files::IsFileId(t.music));
}

// A project of a theme with a layer: the layer's shape is the project's as well, and stays when the library
// loses it; the layer and the components are moved, and a component added at a place, each in one step to
// undo; built, the theme has them so.
TEST(ProjectKeepsItsThemesLayers) {
    const Box box;
    files::Shape shape;
    shape.width = 64;
    shape.height = 36;
    shape.pixels.assign(64 * 36, 0);
    std::fill(shape.pixels.begin() + 64 * 12, shape.pixels.begin() + 64 * 24, (uint8_t)255);
    const std::vector<uint8_t> bytes = files::BuildShape(shape);
    const std::wstring id = Sha256Of(bytes.data(), bytes.size());
    files::File info;
    info.kind = files::Kind::Shape;
    info.name = L"middle";
    info.width = 64;
    info.height = 36;
    const std::string ini = files::Serialize(info);
    CHECK(paths::CreateDirectories(files::Dir()) && scratch::WriteFileBytes(files::ShapePath(id), bytes.data(), bytes.size()) &&
          scratch::WriteFileBytes(files::InfoPath(id), ini.data(), ini.size()));
    theme::Theme t;
    CHECK(LoadTheme(kTheme, &t, nullptr));
    theme::Layer layer;
    layer.id = L"middle";
    layer.name = L"The middle";
    layer.shape = id;
    layer.over = t.components.size();
    t.layers.push_back(layer);
    const std::string xml = theme::Normalize(t);
    CHECK(scratch::WriteFileBytes(ThemeDir(kTheme) + L"\\theme.xml", xml.data(), xml.size()));

    // The folder the project is put in is another one behind a junction, as where Documents was moved.
    CHECK(paths::CreateDirectories(box.dir + L"\\real") && MakeJunction(box.dir + L"\\moved", box.dir + L"\\real"));
    const std::wstring dir = box.dir + L"\\moved\\p";
    Page page;
    CHECK(page.Opened(page.projects.Begin(project::Folder::New(dir), Projects::FromTheme(page.library, kTheme), L"Mine", &page.why)));
    CHECK(Bytes(dir + L"\\files\\" + id + L".shape") == std::string(bytes.begin(), bytes.end()));
    secure::RemoveTree(files::Dir());
    page.library.Reload();
    files::File kept;
    files::Shape read;
    std::wstring why;
    CHECK(page.projects.Store().LoadShape(id, &kept, &why) && files::ReadShape(kept.path, &read, &why) && read.pixels == shape.pixels);

    using Ids = std::vector<std::wstring>;
    const std::wstring own = page.projects.id();
    auto stack = [&] { return page.library.Edited(own).Stack(); };
    CHECK(page.library.open() == own && stack() == (Ids{L"clock", L"middle"}));
    const std::wstring added = page.library.AddInstance(L"moon", 1);
    CHECK(added == L"moon" && page.library.Save() && stack() == (Ids{L"clock", L"moon", L"middle"}));
    CHECK(page.projects.Undo(page.library) && stack() == (Ids{L"clock", L"middle"}));
    CHECK(page.projects.Redo(page.library) && stack() == (Ids{L"clock", L"moon", L"middle"}));
    CHECK(page.library.MoveTo(L"middle", 0) && page.library.Save() && page.library.MoveTo(L"moon", 0) && page.library.Save());
    CHECK(stack() == (Ids{L"moon", L"middle", L"clock"}));
    std::wstring built;
    CHECK(page.Build(&built) == Outcome::Done && LoadTheme(built, &t, &why));
    CHECK(t.Stack() == (Ids{L"moon", L"middle", L"clock"}) && t.layers[0].name == L"The middle" && files::LoadShapeInfo(t.layers[0].shape, &kept, &why));
}

TEST(ProjectReadsAPictureFile) {
    const Box box;
    const Page page;
    std::wstring why;
    const scenedraft::PixelsRef p = projectbuild::ReadPicture(box.file, &why);
    CHECK(p && p->width == 640 && p->height == 360 && p->format == scenedraft::Format::Color);
    CHECK(!projectbuild::ReadPicture(paths::SettingsPath(), &why) && !why.empty());
}
