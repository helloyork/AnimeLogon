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
#include "animelogon/image.h"
#include "animelogon/layers.h"
#include "animelogon/library.h"
#include "animelogon/scenehost.h"
#include "animelogon/sha256.h"
#include "builtthemes.h"
#include "junction.h"
#include "pictures.h"
#include "sceneimport.h"
#include "stagedcapabilities.h"
#include "store.h"
#include "scenestill.h"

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

// The stack of the page's theme, checked against the scene: its layers with their names, each once, in the
// scene's order, and the components the theme has.
std::vector<std::wstring> StackOf(const Page &page) {
    const theme::Theme t = page.library.Edited(page.projects.id());
    const std::vector<sceneedit::Top> tops = LayersOf(page.projects.now());
    bool agree = t.layers.size() + 1 == tops.size();
    for (size_t n = 0; agree && n < t.layers.size(); ++n) agree = t.layers[n].id == tops[n + 1].id && t.layers[n].name == tops[n + 1].name && t.layers[n].OfScene() && !t.Find(t.layers[n].id);
    CHECK(agree);
    // What the project keeps says the same as what the library holds.
    theme::Theme own;
    const std::vector<std::wstring> stack = t.Stack();
    CHECK(ProjectStore(page.projects.folder()->dir(), page.projects.folder()->info(), page.projects.now()).LoadTheme(page.projects.id(), &own, nullptr) &&
          theme::Edited(own, OverridesOf(*page.projects.now().edits)).Stack() == stack);
    return stack;
}
std::wstring Words(const std::vector<std::wstring> &ids) {
    std::wstring all;
    for (const std::wstring &id : ids) all += id + L" ";
    return all;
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

// The same pixels put by several threads at once, as the window's and one that cuts a layer out: each is told that they are
// there, and they are.
TEST(ProjectTakesTheSamePixelsFromSeveralThreadsAtOnce) {
    const Box box;
    const std::unique_ptr<project::Folder> f = project::Folder::New(box.dir + L"\\p");
    CHECK(f);
    if (!f) return;
    int refused = 0, damaged = 0;
    for (int round = 0; round < 40; ++round) {
        const Pixels p = Mask(256, (uint8_t)round);
        std::atomic<int> ready = 0, none = 0;
        std::vector<std::thread> threads;
        for (int i = 0; i < 4; ++i)
            threads.emplace_back([&] {
                for (++ready; ready < 4;) std::this_thread::yield();
                if (f->Put(p) != project::NameOf(p)) ++none;
            });
        for (std::thread &t : threads) t.join();
        refused += none;
        const scenedraft::PixelsRef there = f->Get(project::NameOf(p));
        damaged += !there || there->bytes != p.bytes;
    }
    CHECK(refused == 0 && damaged == 0);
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

// A later version may write a scene or a theme this one does not read: the project is refused, as it is on the
// disk, rather than opened with nothing in it, and the one that was open stays open.
TEST(ProjectOfALaterVersionIsRefused) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate() && page.Edit(LR"({"do":"add","kind":"fill"})"));
    const std::wstring dir = page.projects.folder()->dir();
    const project::Moment whole = page.projects.now();
    page.Close();
    const auto write = [&](const project::Moment &m) {
        const std::unique_ptr<project::Folder> f = project::Folder::Open(dir);
        return f && f->Write(m);
    };
    auto later = std::make_shared<project::Animation>(*whole.animation);
    std::string &document = later->scene.document;
    const size_t fill = document.find("<fill ");
    CHECK(fill != std::string::npos);
    if (fill == std::string::npos) return;
    document.insert(fill + 6, "shimmer=\"1\" ");
    project::Moment scene = whole, theme = whole;
    scene.animation = later;
    theme.theme = project::Text("<theme format=\"9\" name=\"Harbour\"><wallpaper ref=\"none\" fit=\"fill\"/></theme>");
    CHECK(page.New(box.file, L"Other"));
    const std::wstring other = page.projects.id();
    for (const project::Moment &m : {scene, theme}) {
        CHECK(write(m));
        CHECK(!page.projects.Open(dir, &page.why) && page.projects.id() == other);
        const std::unique_ptr<project::Folder> f = project::Folder::Open(dir);
        CHECK(f && f->state() == m);
    }
    page.Close();
    CHECK(write(whole) && page.Open(dir) && page.projects.now() == whole);
}

// States written aside, as a stroke of the bones' brush writes them: the last asked for is the one on the disk,
// whatever is read or written here next waits for it, one that cannot be written says so on the writing thread, and
// one asked for just before the folder is let go of is written all the same.
TEST(ProjectStatesWrittenAsideInOrder) {
    const Box box;
    const std::wstring dir = box.dir + L"\\p";
    std::unique_ptr<project::Folder> f = project::Folder::New(dir);
    CHECK(f);
    if (!f) return;
    project::Info info;
    info.id = L"0123456789abcdef";
    const std::wstring pixels = f->Put(Mask(32, 1));
    CHECK(f->Write(Of("0", pixels)) && f->Change(info));
    const DWORD here = GetCurrentThreadId();
    std::atomic<int> failed{0};
    std::atomic<DWORD> failedOn{0};
    const auto fail = [&] {
        failedOn = GetCurrentThreadId();
        ++failed;
    };
    for (int n = 1; n <= 60; ++n) f->WriteAside(Of(std::to_string(n) + std::string(n % 5 * 3000, '.'), pixels), fail);
    CHECK(f->state() == Of("60", pixels) && failed == 0);
    CHECK(project::Folder::Open(dir)->state() == Of("60", pixels));
    // Written here after it, this one is the last.
    f->WriteAside(Of("61", pixels), fail);
    CHECK(f->Write(Of("62", pixels)) && project::Folder::Open(dir)->state() == Of("62", pixels));
    // Held by another program: not written, and said on the thread that tried; the state stays as it was.
    HANDLE held = CreateFileW((dir + L"\\state").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    f->WriteAside(Of("63", pixels), fail);
    CHECK(f->state() == Of("62", pixels) && failed == 1 && failedOn != here && failedOn != 0);
    CloseHandle(held);
    CHECK(project::Folder::Open(dir)->state() == Of("62", pixels));
    // The sizes of its pixels are read from the disk once, and forgotten for those that go.
    const std::wstring other = f->Put(Mask(16, 2));
    int w = 0, h = 0;
    CHECK(f->SizeOf(other, &w, &h) && w == 16 && f->VideoBytes(other) > 0 && f->SizeOf(other, &w, &h) && h == 16);
    f->Tidy();
    CHECK(!f->SizeOf(other, &w, &h) && f->VideoBytes(other) == 0 && f->SizeOf(pixels, &w, &h) && w == 32);
    // Asked for and let go of at once.
    f->WriteAside(Of("64", pixels), fail);
    f.reset();
    CHECK(project::Folder::Open(dir)->state() == Of("64", pixels) && failed == 1);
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
    // Undo and redo come back to the number each moment had.
    auto moment = [&] {
        json::Writer w;
        json::Value v;
        page.projects.Write(w, true);
        return json::Parse(w.text(), &v) && v[L"moment"].IsNumber() ? (int)v[L"moment"].Num() : -1;
    };
    auto clock = [&] {
        const theme::Theme t = page.library.Edited(page.projects.id());
        const auto &sets = t.Find(L"clock")->sets;
        const auto it = sets.find(L"p1.offset-x");
        return it == sets.end() ? std::wstring() : it->second;
    };
    std::vector<std::string> was{page.Now()};
    std::vector<std::wstring> at{clock()};
    std::vector<int> moments{moment()};
    for (const auto &edit : edits) {
        CHECK(edit() && page.Now() != was.back() && disk() == page.Now() && moment() > moments.back());
        was.push_back(page.Now());
        moments.push_back(moment());
        at.push_back(clock());
    }
    CHECK(at[1] == L"4" && at[3] == L"4" && at[4] == L"9" && page.projects.now().animation);
    for (size_t i = edits.size(); i-- > 0;) CHECK(page.Undo() && page.Now() == was[i] && disk() == was[i] && clock() == at[i] && moment() == moments[i]);
    CHECK(!page.projects.CanUndo() && !page.Undo() && !page.projects.now().animation);
    for (size_t i = 1; i < was.size(); ++i) CHECK(page.Redo() && page.Now() == was[i] && disk() == was[i] && clock() == at[i] && moment() == moments[i]);
    CHECK(!page.projects.CanRedo());

    // A gesture is one step, over the scene as over the components; edits that change nothing are none.
    for (int i = 1; i <= 9; ++i) CHECK(page.Edit(Format(LR"({"do":"effectSet","effect":"bend-1","values":{"strength":0.%d}})", i), 77));
    CHECK(page.Edit(LR"({"do":"effectSet","effect":"bend-1","values":{"strength":0.9}})") && page.Undo() && page.Now() == was[5]);
    for (const wchar_t *x : {L"1", L"2", L"3"}) CHECK(page.Clock(x, 78));
    CHECK(page.Undo() && page.Now() == was[5]);
    // One given up leaves none, and what could be redone before it still can: of the scene, and of a component as
    // it is moved, not saved yet.
    CHECK(page.Undo() && page.projects.CanRedo());
    const std::string standing = page.Now();
    const std::wstring where = clock();
    for (int i = 1; i <= 3; ++i) CHECK(page.Edit(Format(LR"({"do":"add","kind":"fill","color":"#00000%d"})", i), 80));
    CHECK(page.Now() != standing && !page.projects.CanRedo() && !page.projects.Cancel(page.library, 81));
    CHECK(page.projects.Cancel(page.library, 80) && page.Now() == standing && page.projects.CanRedo() && !page.projects.Cancel(page.library, 80));
    page.projects.Gesture(82);
    CHECK(page.library.SetValue(L"clock", L"p1.offset-x", L"17", 82) && page.projects.Cancel(page.library, 82) && page.Now() == standing);
    CHECK(clock() == where);
    CHECK(page.Redo() && page.Now() == was[5]);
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

// Undo and redo say what the step they take back or make again was called: by the message that made it, or by another of
// its gesture; a picture made a scene first is called what is then done to it.
TEST(ProjectStepsAreCalledWhatThePageCalledThem) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.projects.UndoStep().empty() && page.projects.RedoStep().empty());
    page.projects.Gesture(5, L"Add bend");
    CHECK(page.projects.Animate(page.library, &page.why));
    json::Value v;
    CHECK(json::Parse(LR"([{"do":"effectAdd","id":"layer-1","type":"bend"}])", &v) && page.projects.Edit(page.library, v.Items(), &page.made, &page.why));
    CHECK(page.projects.UndoStep() == L"Add bend");
    // A later message of the gesture that says nothing keeps the name; the next gesture has its own, or none.
    CHECK(page.Edit(LR"({"do":"effectSet","effect":"bend-1","values":{"strength":0.2}})", 5) && page.projects.UndoStep() == L"Add bend");
    CHECK(page.Edit(LR"({"do":"effectSet","effect":"bend-1","values":{"strength":0.3}})", 6) && page.projects.UndoStep().empty());
    page.projects.Gesture(7, L"Change bend");
    CHECK(json::Parse(LR"([{"do":"effectSet","effect":"bend-1","values":{"strength":0.4}}])", &v) && page.projects.Edit(page.library, v.Items(), &page.made, &page.why));
    CHECK(page.Undo() && page.projects.RedoStep() == L"Change bend" && page.projects.UndoStep().empty());
    CHECK(page.Undo() && page.projects.RedoStep().empty() && page.projects.UndoStep() == L"Add bend");
    CHECK(page.Redo() && page.Redo() && page.projects.UndoStep() == L"Change bend" && !page.projects.CanRedo());
    // A slider on the theme's page: the library keeps what it moves until it is let go of, and the step then made
    // is called what the slider's messages were.
    page.projects.Gesture(9, L"Move clock", true);
    CHECK(page.library.SetValue(L"clock", L"p1.offset-x", L"7", 9));
    page.projects.Gesture(9, L"Move clock", true);
    CHECK(page.library.SetValue(L"clock", L"p1.offset-x", L"8", 9));
    page.projects.Commit();
    CHECK(page.library.Save() && page.projects.UndoStep() == L"Move clock");
    // Let go of after something else, it is called nothing rather than what that was.
    page.projects.Gesture(11, L"Move clock", true);
    CHECK(page.library.SetValue(L"clock", L"p1.offset-x", L"9", 11));
    page.projects.Gesture(0);
    page.projects.Commit();
    CHECK(page.library.Save() && page.projects.UndoStep().empty());
    // A component added under every layer and then put where it is seen, in the gesture it was added in, with what
    // the page asks between them: one step, called what adding it was, which takes it away entirely.
    const size_t before = page.library.Edited(page.projects.id()).components.size();
    page.projects.Gesture(13, L"Add clock");
    const std::wstring added = page.library.AddInstance(kClockComponent, 0);
    CHECK(!added.empty() && page.Edited(true) && page.projects.UndoStep() == L"Add clock");
    page.projects.Gesture(0);
    page.projects.Gesture(13, L"Move clock");
    CHECK(page.Edited(page.library.SetValue(added, L"p1.offset-x", L"-20", 13)) && page.projects.UndoStep() == L"Add clock");
    CHECK(page.library.Edited(page.projects.id()).components.size() == before + 1);
    CHECK(page.Undo() && page.projects.RedoStep() == L"Add clock" && page.projects.UndoStep().empty());
    CHECK(page.library.Edited(page.projects.id()).components.size() == before);
}

// Edits shown one after another in a gesture, each made to the scene as it was when the gesture began: what the one before
// added is not under the next, and letting go of the last is one step.
TEST(ProjectEditsCanBeMadeToWhatTheGestureBeganWith) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.projects.Animate(page.library, &page.why));
    CHECK(page.Edit(LR"({"do":"effectAdd","id":"layer-1","type":"bend"})"));
    const std::string was = page.Now();
    const auto show = [&](const wchar_t *period, bool live) {
        json::Value v;
        page.projects.Gesture(21, std::wstring(L"Try ") + period, live);
        return json::Parse(Format(LR"([{"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"bend-1.strength","amplitude":"0.1","period":"%s"}}])", period), &v) &&
               page.projects.Edit(page.library, v.Items(), &page.made, &page.why, {}, false, true);
    };
    const auto waves = [&] {
        size_t n = 0;
        const std::string now = page.Now();
        for (size_t at = now.find("<wave"); at != std::string::npos; at = now.find("<wave", at + 1)) ++n;
        return n;
    };
    CHECK(show(L"2", true) && show(L"3", true) && waves() == 1);
    CHECK(show(L"4", false) && waves() == 1 && page.Now().find("period=\"4\"") != std::string::npos);
    CHECK(page.projects.UndoStep() == L"Try 4");
    CHECK(page.Undo() && page.Now() == was && page.Redo() && waves() == 1);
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
    if (!CanDraw()) return;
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

    // The folder copied elsewhere and the first one gone: the same project, and the same theme from it, once the person
    // has said so.
    const std::wstring dir = page.projects.folder()->dir(), copy = box.dir + L"\\elsewhere\\copy";
    const std::string last = page.Now();
    page.Close();
    fs::create_directories(copy);
    fs::copy(dir, copy, fs::copy_options::recursive);
    secure::RemoveTree(dir);
    CHECK(page.Open(copy) && page.Now() == last && Projects::Recent() == std::vector<std::wstring>{copy});
    CHECK(page.questions.empty() && page.Build() == Outcome::Done && Built(L"Harbour").size() == 1 && Made().size() == 1);
    CHECK(page.questions == std::vector<std::wstring>{second} && page.Build() == Outcome::Done && page.questions.size() == 1 && Built(L"Harbour").size() == 1);

    // Written to a file: what an importer reads, and takes while it takes scenes.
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

    // What is hidden is left out, with the files only it used. Without anything that moves it would be a picture.
    CHECK(page.Edit(LR"({"do":"effectSet","effect":"bend-1","values":{"hidden":true}},{"do":"add","kind":"particles","preset":"dust"})"));
    const auto without = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
    package::Reader less, shown;
    CHECK(without && projectbuild::WriteTheme(*without, box.dir + L"\\less.altheme", false, cancel, &page.why) && less.Open(box.dir + L"\\less.altheme", &page.why) && less.Wallpaper());
    std::vector<uint8_t> xml;
    CHECK(less.Read(*less.Wallpaper(), 1 << 28, &bytes, &page.why) && shown.OpenBytes(std::move(bytes), &page.why) && shown.Find("pictures/image-1.png") && !shown.Find("masks/mask-1.png"));
    CHECK(shown.Find("scene.xml") && shown.Read(*shown.Find("scene.xml"), 1 << 20, &xml, &page.why));
    CHECK(std::string(xml.begin(), xml.end()).find("hidden") == std::string::npos && std::string(xml.begin(), xml.end()).find("bend") == std::string::npos);
    secure::RemoveTree(import);
}

// A draft's pictures and masks take at most what a scene made of them may have, and past it nothing is added; what
// has too much can still lose some.
TEST(ProjectTakesNoMoreThanASceneMayHave) {
    using scenedraft::VideoBytes;
    using F = scenedraft::Format;
    CHECK(VideoBytes(4, 2, F::Color) == (8 + 2 + 1) * 4 && VideoBytes(1, 1, F::Mask) == 1 && VideoBytes(900, 1, F::Rig) == 0);
    static_assert(scenedraft::kMaxVideoBytes / 2 <= scenegraph::kMaxTextureBytes);
    static_assert((uint64_t)scenedraft::kMaxSide * scenedraft::kMaxSide * 4 < scenegraph::kMaxPictureBytes);
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    Pixels large;
    large.width = large.height = 8192;
    large.bytes.assign((size_t)8192 * 8192 * 4, 255);
    for (int i = 0; i < 2; ++i) CHECK(page.projects.Picture(page.library, large, {}, L"", &page.made, &page.why));
    const std::vector<std::wstring> last = page.made;
    const project::Moment before = page.projects.now();
    large.bytes[0] = 1;
    CHECK(page.projects.Picture(page.library, large, {}, L"", &page.made, &page.why) == false && page.projects.now() == before);
    std::printf("  %s\n", ToUtf8(page.why).c_str());
    CHECK(page.why.find(L"1024 MB") != std::wstring::npos);
    large.height = 1024;
    large.bytes.resize((size_t)8192 * 1024 * 4);
    CHECK(page.projects.Picture(page.library, large, {}, L"", &page.made, &page.why));
}

// A project as large as the Editor takes (scenedraft::kMaxVideoBytes), of pictures that hardly compress: built into
// the library, and out as a package and in again. It writes some gigabytes and takes a minute or two, so it only
// runs when ANIMELOGON_LARGE_PROJECT is set: to "opaque" or, for pictures whose transparency is grain too, "soft".
TEST(ProjectAtTheLimitGoesOutAndInAgain) {
    const char *kind = std::getenv("ANIMELOGON_LARGE_PROJECT");
    if (!kind || !*kind || !CanDraw()) return;
    const bool soft = !std::strcmp(kind, "soft");
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    uint32_t state = 1;
    const auto grain = [&](int width, int height) {
        Pixels p;
        p.width = width;
        p.height = height;
        p.bytes.resize((size_t)width * height * 4);
        for (size_t i = 0; i < p.bytes.size(); i += 4) {
            state ^= state << 13, state ^= state >> 17, state ^= state << 5;
            std::memcpy(&p.bytes[i], &state, 4);
            if (!soft) p.bytes[i + 3] = 255;
        }
        return p;
    };
    const ULONGLONG from = GetTickCount64();
    const auto since = [from] { return (GetTickCount64() - from) / 1000.0; };
    for (const int height : {8192, 8192, 8100}) CHECK(page.projects.Picture(page.library, grain(8192, height), {}, L"", &page.made, &page.why));
    CHECK(page.Edit(LR"({"do":"add","kind":"particles","preset":"dust"})"));
    std::printf("  made after %.0f s\n", since());
    const auto taken = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
    const std::atomic<bool> cancel{false};
    const std::wstring staged = staging::NewImportDir();
    const staging::Result r = projectbuild::Stage(*taken, staged, cancel, {});
    std::printf("  staged after %.0f s: %s\n", since(), r.ok ? "ok" : ToUtf8(r.error).c_str());
    CHECK(r.ok);
    secure::RemoveTree(staged);
    const std::wstring file = box.dir + L"\\out.altheme";
    const bool written = projectbuild::WriteTheme(*taken, file, true, cancel, &page.why);
    std::printf("  written after %.0f s: %s\n", since(), written ? "ok" : ToUtf8(page.why).c_str());
    CHECK(written);
    if (!written) return;
    package::Reader reader;
    CHECK(reader.Open(file, &page.why) && reader.Wallpaper());
    if (!reader.Wallpaper()) return;
    const std::wstring again = staging::NewImportDir();
    const staging::Result in = staging::SceneFromPackage(reader, *reader.Wallpaper(), again, L"Harbour", cancel, {});
    std::printf("  %u MB, in again after %.0f s: %s\n", reader.Wallpaper()->size >> 20, since(), in.ok ? "ok" : ToUtf8(in.error).c_str());
    CHECK(in.ok && GetFileAttributesW((again + L"\\wallpaper.alscene").c_str()) == INVALID_FILE_ATTRIBUTES);
    secure::RemoveTree(again);
}

int Off(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
    int most = a.size() == b.size() ? 0 : 999;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i)
        if (i % 4 != 3) most = std::max(most, std::abs(a[i] - b[i]));
    return most;
}

// The layers of a scene are those of the theme built from it, the hidden ones left out; whoever has the theme
// moves components between them, and the layers stay in their order.
TEST(ProjectBuiltWithItsScenesLayers) {
    if (!CanDraw()) return;
    using Ids = std::vector<std::wstring>;
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    CHECK(page.Edit(LR"({"do":"add","kind":"fill","color":"#802040"},{"do":"set","id":"fill-1","values":{"width":1920,"height":1080}},{"do":"add","kind":"group"},{"do":"add","kind":"particles","preset":"petals"})"));
    CHECK(page.Edit(LR"({"do":"rename","id":"particles-1","name":"Petals"},{"do":"set","id":"group-1","values":{"hidden":true}})"));
    CHECK(page.Edited(!page.library.AddInstance(L"battery", 0).empty()) && page.Edited(page.library.MoveTo(L"clock", 2)));
    CHECK(Words(StackOf(page)) == L"battery fill-1 clock group-1 particles-1 ");
    std::wstring built;
    CHECK(page.Build(&built) == Outcome::Done && Made().size() == 1 && Made()[0].kind == WallpaperKind::Scene);
    theme::Theme t;
    CHECK(LoadTheme(built, &t, nullptr) && t.Stack() == (Ids{L"battery", L"fill-1", L"clock", L"particles-1"}) && t.layers[0].OfScene() && t.layers[1].name == L"Petals");
    Settings s;
    s.theme = built;
    std::vector<std::wstring> problems;
    const ResolvedTheme r = ResolveTheme(s, L"", &problems);
    CHECK(problems.empty() && r.layers.size() == 2 && r.layers[0].id == L"fill-1" && r.layers[1].id == L"particles-1");
    // Its picture has neither the battery nor the clock, which layers lie over, until the scene has been drawn in parts:
    // then the clock, and the battery, with the second layer all over it, not at all.
    page.library.Reload();
    Pictures pictures(page.library);
    theme::Theme without = t, bare = t;
    for (theme::Instance &i : without.components) i.visible = i.id != L"battery";
    for (theme::Instance &i : bare.components) i.visible = false;
    const auto drawn = [&](const theme::Theme &of) {
        Picture p;
        CHECK(pictures.Theme(of, 960, 540, Draw::Everything, &p, nullptr, nullptr, L"", nullptr, built));
        return p.bgra;
    };
    const std::vector<uint8_t> before = drawn(t);
    CHECK(Off(before, drawn(bare)) == 0 && pictures.Drawn().empty());
    pictures.Wait();
    CHECK(pictures.Drawn() == Ids{built} && pictures.Drawn().empty());
    for (const theme::Theme *of : {&t, &without}) {
        drawn(*of);
        pictures.Wait();
        drawn(*of);
    }
    CHECK(Off(drawn(t), drawn(without)) <= 1 && Off(drawn(t), before) > 40);
    // As a person who has the theme.
    Page other;
    CHECK(other.library.Open(built) && other.Edited(other.library.MoveTo(L"battery", 2)) && other.library.Edited(built).Stack() == (Ids{L"fill-1", L"clock", L"battery", L"particles-1"}));
    CHECK(other.Edited(other.library.MoveTo(L"particles-1", 0)) && other.library.Edited(built).Stack() == (Ids{L"fill-1", L"particles-1", L"clock", L"battery"}));
    // Built again, what they moved is where they moved it.
    page.library.Reload();
    CHECK(page.Edit(LR"({"do":"rename","id":"particles-1","name":"Snow"})") && page.Build(&built) == Outcome::Done);
    CHECK(page.library.Edited(built).Stack() == (Ids{L"fill-1", L"particles-1", L"clock", L"battery"}) && page.library.Edited(built).layers[1].name == L"Snow");
}

// A scene in which nothing moves is built as a picture, and each of its layers by itself: more than the
// renderer gives at once, and no more than a theme has.
TEST(ProjectWithoutMotionBuiltAsAPicture) {
    if (!CanDraw()) return;
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    for (int n = 1; n <= 10; ++n) {
        const std::wstring id = L"fill-" + std::to_wstring(n);
        const wchar_t *const blends[]{L"normal", L"add", L"screen", L"normal"};
        CHECK(page.Edit(LR"({"do":"add","kind":"fill","color":"#)" + std::to_wstring(100000 + n * 81234) + LR"("},{"do":"set","id":")" + id + LR"(","values":{"width":500,"height":400,"x":)" +
                        std::to_wstring(300 + n * 120) + LR"(,"opacity":0.8,"blend":")" + blends[n % 4] + LR"("}})"));
        if (n == 3 || n == 8) CHECK(page.Edit(LR"({"do":"effectAdd","id":")" + id + LR"(","type":"blur","values":{"radius":0.02}})"));
    }
    CHECK(page.Edited(page.library.MoveTo(L"clock", 5)) && page.Edit(LR"({"do":"set","id":"fill-9","values":{"hidden":true}})"));
    const project::Moment before = page.projects.now();
    std::wstring built;
    CHECK(page.Build(&built) == Outcome::Done && Made().size() == 1 && Made()[0].kind == WallpaperKind::Image);
    CHECK(page.projects.now() == before && page.projects.now().animation);
    theme::Theme t;
    CHECK(LoadTheme(built, &t, nullptr) && Words(t.Stack()) == L"fill-2 fill-3 fill-4 fill-5 clock fill-6 fill-7 fill-8 fill-10 " && t.layers.size() == theme::kMaxLayers);
    std::vector<files::Shape> shapes(t.layers.size());
    for (size_t i = 0; i < shapes.size(); ++i) {
        files::File file;
        CHECK(t.layers[i].own && page.projects.Store().LoadShape(t.layers[i].shape, &file, nullptr) && files::ReadShape(file.path, &shapes[i], nullptr) && shapes[i].own);
    }
    // What the scene shows, the picture shows, and so do its layers laid over what is under them.
    const scenedraft::PixelsRef picture = projectbuild::ReadWallpaper(Made()[0]);
    CHECK(picture && picture->width == 1920 && picture->height == 1080);
    const std::atomic<bool> cancel{false};
    const scenedraft::Source pixels = [&](const std::wstring &name) { return page.projects.folder()->Get(name); };
    scenestill::Still scene;
    std::wstring why;
    CHECK(scenestill::Draw(page.projects.now().animation->scene, pixels, 1920, 1080, {}, {L"fill-1"}, cancel, &scene, &why) && scene.pieces.size() == 1);
    std::vector<uint8_t> over = scene.back, placed((size_t)1920 * 1080 * 4);
    for (const files::Shape &shape : shapes) {
        std::fill(placed.begin(), placed.end(), (uint8_t)0);
        for (int y = 0; y < shape.areaHeight; ++y)
            std::copy_n(&shape.pixels[(size_t)y * shape.areaWidth * 4], (size_t)shape.areaWidth * 4, &placed[((size_t)(shape.top + y) * 1920 + shape.left) * 4]);
        layers::LayOver(over.data(), placed.data(), (size_t)1920 * 1080);
    }
    scenestill::Still whole;
    CHECK(scenestill::Draw(page.projects.now().animation->scene, pixels, 1920, 1080, {}, {}, cancel, &whole, &why));
    std::printf("  the picture is %d off the scene, its layers laid over one another %d\n", Off(picture->bytes, whole.back), Off(over, whole.back));
    CHECK(Off(picture->bytes, whole.back) <= 2 && Off(over, whole.back) <= 2);
    // Nothing of it needs a scene, so anyone can import it.
    const auto taken = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
    const std::wstring file = box.dir + L"\\out.altheme", import = staging::NewImportDir();
    CHECK(taken && projectbuild::WriteTheme(*taken, file, false, cancel, &page.why) && staging::Package(file, import, cancel, {}).ok);
    secure::RemoveTree(import);
    // Made a project of again, its layers are the scene's.
    Page again;
    CHECK(again.Opened(again.projects.Begin(project::Folder::New(box.dir + L"\\again"), Projects::FromTheme(again.library, built), L"Again", &again.why)) && again.Animate());
    CHECK(StackOf(again) == t.Stack());
    // With something that moves it is a scene.
    CHECK(page.Edit(LR"({"do":"effectAdd","id":"fill-3","type":"bend"})") && page.Build(&built) == Outcome::Done && LoadTheme(built, &t, nullptr) && t.layers[0].OfScene());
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

// What the components a project brings can do is asked about while the library does not have them, and only then: not
// of the author's own, and not again once they came in with the first building, under an id of the library's.
TEST(ProjectBuiltAsksOnlyOfComponentsTheLibraryLacks) {
    const Box box;
    const std::wstring id = L"00000000000000d1";
    const scratch::PlainTarget disk(paths::DataDir());
    Page page;
    const auto install = [&](const std::string &words) {
        const std::wstring file = box.dir + L"\\cover\\component.alc", dir = staging::NewImportDir();
        const std::string text = "<meta format=\"2\" name=\"Cover\"/>\n<permissions><media allow=\"read cover\" description=\"" + words +
                                 "\"/></permissions><div><p><img src={Media.cover}/></p></div>";
        CHECK(paths::CreateDirectories(box.dir + L"\\cover") && scratch::WriteFileBytes(file, text.data(), text.size()) &&
              staging::Component(file, dir).ok);
        secure::RemoveTree(ComponentDir(id));
        CHECK(store::CommitComponent(disk, id, dir) == commit::kOk);
        secure::RemoveTree(dir);
        page.library.Reload();
    };
    install("What plays");
    CHECK(page.library.Open(kTheme) && !page.library.AddInstance(id).empty() && page.library.Save());
    CHECK(page.Opened(page.projects.Begin(project::Folder::New(box.dir + L"\\p"), Projects::FromTheme(page.library, kTheme), L"Mine", &page.why)));
    CHECK(Bytes(box.dir + L"\\p\\components\\" + id + L"\\component.alc").find("What plays") != std::string::npos);

    const std::atomic<bool> going{false}, stopped{true};
    std::vector<ComponentCapabilities> list;
    const auto staged = [&] {
        const auto taken = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
        const std::wstring dir = staging::NewImportDir();
        const std::atomic<bool> cancel{false};
        CHECK(taken && projectbuild::Stage(*taken, dir, cancel, {}).ok);
        // Each is staged under the id the project's theme names it by.
        CHECK(Bytes(dir + L"\\components\\" + id + L"\\component.alc") != "none");
        list.clear();
        return dir;
    };
    // The library has it.
    std::wstring dir = staged();
    CHECK(BuildCapabilities(dir, &list, going) && list.empty());
    // It is not the id that counts: with other files under it, what is staged was never confirmed.
    install("What plays, and more");
    CHECK(BuildCapabilities(dir, &list, going) && list.size() == 1);
    secure::RemoveTree(dir);
    // But then the library's own files are those a project is built with, not the project's older ones.
    dir = staged();
    CHECK(Bytes(dir + L"\\components\\" + id + L"\\component.alc").find("and more") != std::string::npos);
    CHECK(BuildCapabilities(dir, &list, going) && list.empty());
    secure::RemoveTree(dir);

    // Only the project has it, as when its folder was given to somebody.
    CHECK(page.library.Open(kTheme) && page.library.Reset() && page.library.Save());
    secure::RemoveTree(ComponentDir(id));
    page.library.Reload();
    CHECK(page.library.Open(page.projects.id()));
    dir = staged();
    CHECK(BuildCapabilities(dir, &list, going) && list.size() == 1 && list[0].name == L"Cover" && list[0].capabilities.size() == 2);
    // Stopped, it says nothing of what there is to ask.
    list.clear();
    CHECK(!BuildCapabilities(dir, &list, stopped) && list.empty());
    // One that cannot be read is no reason to go on without asking.
    CHECK(scratch::WriteFileBytes(dir + L"\\components\\" + id + L"\\component.alc", "<div>", 5) && !BuildCapabilities(dir, &list, going) && list.empty());
    secure::RemoveTree(dir);

    // Built, the library has it under another id, and it is asked about no more, however often the project is built.
    for (int i = 0; i < 2; ++i) {
        std::wstring built;
        theme::Theme t;
        CHECK(page.Build(&built) == Outcome::Done && LoadTheme(built, &t, nullptr));
        CHECK(std::any_of(t.components.begin(), t.components.end(), [&](const theme::Instance &c) { return !IsBuiltInComponent(c.ref) && c.ref != id; }));
        dir = staged();
        CHECK(BuildCapabilities(dir, &list, going) && list.empty());
        secure::RemoveTree(dir);
    }
}

// A project of a theme with a layer: the layer's shape is the project's as well, and stays when the library
// loses it; the layer and the components are moved, and a component added at a place, each in one step to
// undo; built, the theme has them so.
TEST(ProjectStackFollowsItsScene) {
    using Ids = std::vector<std::wstring>;
    const auto to = [](const Ids &stack, const Ids &was, const Ids &now) {
        std::wstring all;
        for (const std::wstring &id : Restacked(stack, was, now)) all += id + L" ";
        return all;
    };
    const Ids was{L"bg", L"a", L"b"}, stack{L"bg", L"1", L"a", L"2", L"b", L"3"};
    CHECK(to(stack, was, was) == L"bg 1 a 2 b 3 ");
    // A new one lies directly over the one under it; one that goes leaves its components where they are.
    CHECK(to(stack, was, {L"bg", L"a", L"n", L"b"}) == L"bg 1 a n 2 b 3 " && to(stack, was, {L"bg", L"a", L"b", L"n"}) == L"bg 1 a 2 b n 3 ");
    CHECK(to(stack, was, {L"bg", L"n", L"a", L"b"}) == L"bg n 1 a 2 b 3 " && to(stack, was, {L"bg", L"b"}) == L"bg 1 2 b 3 " && to(stack, was, {L"bg"}) == L"bg 1 2 3 ");
    // A group is where its topmost was, and what it held where it was.
    CHECK(to(stack, was, {L"bg", L"g"}) == L"bg 1 2 g 3 " && to({L"bg", L"1", L"g", L"2"}, {L"bg", L"g"}, was) == L"bg 1 a b 2 ");
    // Nothing is under the background, whichever layer that is.
    CHECK(to(stack, was, {L"a", L"b"}) == L"a 1 2 b 3 " && to(stack, was, {L"n", L"bg", L"a", L"b"}) == L"n bg 1 a 2 b 3 " && to(stack, was, {L"a", L"b", L"bg"}) == L"a 1 2 b bg 3 ");
    CHECK(to({L"", L"1", L"a", L"2"}, {L"", L"a"}, {L"layer-1", L"a"}) == L"layer-1 1 a 2 ");
}

// What is cut out lies directly over the layer it was cut from and under the components there; that is one step.
TEST(ProjectLayersCutOutLieUnderTheComponents) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate() && page.Edit(LR"({"do":"add","kind":"fill"})"));
    CHECK(page.Edited(!page.library.AddInstance(L"battery").empty()) && page.Edited(page.library.MoveTo(L"clock", 0)));
    CHECK(Words(StackOf(page)) == L"clock fill-1 battery ");
    Pixels front{scenedraft::Format::Color, 40, 30, std::vector<uint8_t>(40 * 30 * 4, 255)};
    const sceneedit::CutPart cut{L"layer-1", page.projects.folder()->Put(front), L"", {-2, 10, 38, 40}, 640, 360};
    const scenedrag::Canvas canvas{1920, 1080, {}, [](const scenegraph::Placed &) { return scenegraph::Size{640, 360}; }};
    const std::string before = page.Now();
    page.projects.Gesture(40);
    CHECK(page.projects.CutOut(page.library, cut, canvas, &page.made, &page.why) && page.made.size() == 1);
    const std::wstring made = page.made.empty() ? L"" : page.made[0];
    CHECK(Words(StackOf(page)) == made + L" clock fill-1 battery ");
    // A component goes under it, and all of it is taken back.
    page.projects.Gesture(0);
    CHECK(page.Edited(page.library.MoveTo(L"battery", 0)) && Words(StackOf(page)) == L"battery " + made + L" clock fill-1 ");
    CHECK(page.Undo() && Words(StackOf(page)) == made + L" clock fill-1 battery ");
    CHECK(page.Undo() && Words(StackOf(page)) == L"clock fill-1 battery " && page.Now() == before);
}

TEST(ProjectLayersAreTheThemes) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && StackOf(page) == std::vector<std::wstring>{L"clock"} && page.Animate() && Words(StackOf(page)) == L"clock ");
    CHECK(page.Edit(LR"({"do":"add","kind":"fill"},{"do":"add","kind":"group"},{"do":"add","kind":"particles","preset":"petals"})"));
    CHECK(Words(StackOf(page)) == L"fill-1 group-1 particles-1 clock " && page.projects.StackChanged() && !page.projects.StackChanged());
    CHECK(sceneedit::Tops(*page.projects.now().animation).back().name == i18n::Tr("particles.petals"));
    // A component goes between any two, and a layer past others, which moves it in the scene in the same step.
    CHECK(page.Edited(page.library.MoveTo(L"clock", 1)) && Words(StackOf(page)) == L"fill-1 clock group-1 particles-1 ");
    const std::string before = page.Now();
    CHECK(page.projects.MoveTo(page.library, L"fill-1", 3) && Words(StackOf(page)) == L"clock group-1 particles-1 fill-1 " && page.Undo() && page.Now() == before);
    CHECK(page.projects.MoveTo(page.library, L"particles-1", 0) && Words(StackOf(page)) == L"particles-1 fill-1 clock group-1 " && page.Undo() && Words(StackOf(page)) == L"fill-1 clock group-1 particles-1 ");
    // Past a component alone, the scene stays as it is.
    const project::AnimationRef scene = page.projects.now().animation;
    CHECK(page.projects.MoveTo(page.library, L"fill-1", 1) && Words(StackOf(page)) == L"clock fill-1 group-1 particles-1 " && *page.projects.now().animation == *scene && page.Undo());
    CHECK(!page.projects.MoveTo(page.library, L"fill-1", 0) && !page.projects.MoveTo(page.library, L"layer-1", 2) && !page.projects.MoveTo(page.library, L"clock", 0));
    // The page is told that they may.
    json::Writer w;
    w.BeginObject();
    page.library.WriteOpen(w);
    w.EndObject();
    CHECK(w.text().find(LR"({"id":"fill-1","kind":"layer","lowest":0,"highest":3)") != std::wstring::npos);
    // Over an item named, several at once, and a new one.
    CHECK(page.Edit(LR"({"do":"move","ids":["fill-1","particles-1"],"over":"clock"})") && Words(StackOf(page)) == L"clock fill-1 particles-1 group-1 ");
    CHECK(page.Edit(LR"({"do":"move","ids":["group-1"],"over":""})") && Words(StackOf(page)) == L"group-1 clock fill-1 particles-1 ");
    CHECK(page.Edit(LR"({"do":"add","kind":"fill","over":"clock"})") && Words(StackOf(page)) == L"group-1 clock fill-2 fill-1 particles-1 ");
    CHECK(page.Edit(LR"({"do":"move","ids":["fill-2"],"parent":"group-1","at":-1})") && Words(StackOf(page)) == L"group-1 clock fill-1 particles-1 ");
    CHECK(page.Edit(LR"({"do":"move","ids":["fill-2"],"over":"clock"})") && Words(StackOf(page)) == L"group-1 clock fill-2 fill-1 particles-1 ");
    CHECK(!page.Edit(LR"({"do":"move","ids":["fill-2"],"over":"nobody"})") && page.Edit(LR"({"do":"rename","id":"fill-1","name":"The sky, red at first and then darker and darker"})"));
    CHECK(page.library.Edited(page.projects.id()).FindLayer(L"fill-1")->name.size() == theme::kMaxLabel);
    CHECK(page.Edit(LR"({"do":"rename","id":"fill-1","name":"Sky"},{"do":"set","id":"fill-1","values":{"hidden":true}})") && Words(StackOf(page)) == L"group-1 clock fill-2 fill-1 particles-1 ");
    // It is so when it is opened again.
    const std::wstring dir = page.projects.folder()->dir();
    page.Close();
    CHECK(page.Open(dir) && Words(StackOf(page)) == L"group-1 clock fill-2 fill-1 particles-1 ");
    // Another wallpaper has none of them, until it is undone.
    CHECK(page.Edited(page.library.SetWallpaper(kOther)) && !page.projects.now().animation && Words(StackOf(page)) == L"clock ");
    CHECK(page.Undo() && Words(StackOf(page)) == L"group-1 clock fill-2 fill-1 particles-1 " && page.Redo());
    // That one animated, they are its own.
    CHECK(page.Animate() && page.Edit(LR"({"do":"add","kind":"fill"})") && Words(StackOf(page)) == L"fill-1 clock " && page.library.Edited(page.projects.id()).wallpaper == kOther);
}

// What the theme would be is worked out once a drag has ended, and not at each of its steps.
TEST(ProjectSaysWhatItsThemeIsOnceADragHasEnded) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    const auto said = [&](bool dragging) {
        json::Writer w;
        page.projects.Write(w, dragging);
        const std::wstring &t = w.text();
        const size_t at = t.find(L"\"asScene\":\"") + 11;
        return t.substr(at, t.find(L'"', at) - at);
    };
    CHECK(said(true) == L"" && page.Edit(LR"({"do":"add","kind":"particles","preset":"petals"})"));
    CHECK(said(true) == L"" && said(false) == L"moves" && said(true) == L"moves");
    CHECK(page.Undo() && said(true) == L"moves" && said(false) == L"");
}

// A layer never has the id of a component, whichever of them came first.
TEST(ProjectLayersHaveIdsOfTheirOwn) {
    const Box box;
    Page page;
    Moment m = Projects::Plain();
    theme::Theme t;
    CHECK(theme::Parse(*m.theme, theme::Form::Installed, &t, nullptr));
    t.wallpaper = kPicture;
    t.components[0].id = L"fill-1";
    t.components.push_back({L"layer-1", kClockComponent, true, {}});
    m.theme = project::Text(theme::Normalize(t));
    CHECK(page.Opened(page.projects.Begin(project::Folder::New(Projects::NewDir(L"Ids")), m, L"Ids", &page.why)) && page.Animate());
    CHECK(Words(StackOf(page)) == L"fill-1 layer-1 " && LayersOf(page.projects.now()).front().id == L"layer-2");
    CHECK(page.Edit(LR"({"do":"add","kind":"fill"},{"do":"rename","id":"layer-2","name":"Ground"})") && page.made == std::vector<std::wstring>{L"fill-2"});
    CHECK(Words(StackOf(page)) == L"fill-2 fill-1 layer-1 " && LayersOf(page.projects.now()).front().name == L"Ground");
}

// Any edits of the scene and of the theme, mixed and undone: the stack and the scene agree after each, and a
// component is still over the layers it was over and under those it was under.
TEST(ProjectStackStaysInStep) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    unsigned seed = 20261208;
    const auto below = [&seed](size_t n) {
        seed = seed * 1664525u + 1013904223u;
        return (size_t)((seed >> 8) % (n ? n : 1));
    };
    struct Seen {
        std::string now;
        std::vector<std::wstring> stack;
    };
    std::vector<Seen> steps{{page.Now(), StackOf(page)}};
    size_t at = 0, edits = 0, refused = 0, undone = 0, moved = 0, most = 0;
    const std::wstring id = page.projects.id();
    while (edits < 2000) {
        const std::vector<sceneedit::Top> tops = LayersOf(page.projects.now());
        const std::vector<std::wstring> stack = StackOf(page);
        most = std::max(most, stack.size());
        const std::wstring top = tops[below(tops.size())].id, other = tops[below(tops.size())].id, item = stack.empty() ? L"" : stack[below(stack.size())];
        const auto quoted = [](const std::wstring &s) { return L"\"" + s + L"\""; };
        std::vector<std::wstring> groups;
        for (const sceneedit::Top &l : tops)
            if (l.id.compare(0, 5, L"group") == 0) groups.push_back(l.id);
        const size_t what = below(16);
        bool ok = false, moves = false;
        if (what <= 2 && tops.size() < 24) {
            const wchar_t *const kinds[]{LR"("fill")", LR"("group")", LR"("particles","preset":"dust")"};
            ok = page.Edit(std::wstring(LR"({"do":"add","kind":)") + kinds[below(3)] + (below(2) ? LR"(,"over":)" + quoted(item) : LR"(,"at":)" + std::to_wstring(below(tops.size() + 1))) + L"}");
        } else if (what == 3) {
            ok = page.Edit(LR"({"do":"remove","ids":[)" + quoted(top) + (below(3) ? L"" : L"," + quoted(other)) + L"]}");
        } else if (what == 4) {
            ok = page.Edit(LR"({"do":"duplicate","id":)" + quoted(top) + L"}");
        } else if (what == 5) {
            ok = page.Edit(LR"({"do":"group","ids":[)" + quoted(top) + L"," + quoted(other) + L"]}");
        } else if (what == 6 && !groups.empty()) {
            ok = page.Edit(LR"({"do":"ungroup","id":)" + quoted(groups[below(groups.size())]) + L"}");
        } else if (what == 7 && !groups.empty()) {
            ok = page.Edit(LR"({"do":"move","ids":[)" + quoted(top) + LR"(],"parent":)" + quoted(groups[below(groups.size())]) + LR"(,"at":-1})");
        } else if (what == 8) {
            moves = true;
            ok = page.Edit(LR"({"do":"move","ids":[)" + quoted(top) + L"," + quoted(other) + LR"(],"over":)" + quoted(below(4) ? item : L"") + L"}");
            // They are where they were put, unless the background moved.
            if (ok && top != tops[0].id && other != tops[0].id && item != top && item != other && !item.empty()) ++moved;
        } else if (what == 9) {
            moves = true;
            const size_t to = below(stack.size());
            const bool layer = page.library.Edited(id).FindLayer(item) != nullptr;
            ok = layer ? page.projects.MoveTo(page.library, item, to) && page.projects.Save() : page.Edited(page.library.MoveTo(item, to));
            if (ok) CHECK(StackOf(page)[to] == item);
        } else if (what == 10 && page.library.Edited(id).components.size() < 12) {
            moves = true;
            ok = page.Edited(!page.library.AddInstance(below(2) ? L"battery" : kClockComponent, below(2) ? std::optional<size_t>(below(stack.size() + 1)) : std::nullopt).empty());
        } else if (what == 11) {
            moves = true;
            ok = page.Edited(page.library.RemoveInstance(item));
        } else if (what == 12) {
            ok = page.Edit(LR"({"do":"rename","id":)" + quoted(top) + LR"(,"name":"N)" + std::to_wstring(edits) + L"\"}");
        } else if (what == 13) {
            ok = page.Edit(LR"({"do":"set","id":)" + quoted(top) + LR"(,"values":{"hidden":)" + (below(2) ? L"true" : L"null") + L"}}");
        } else {
            // Back a few steps, or forward again.
            const bool back = below(3) != 0;
            for (size_t n = 1 + below(5); n-- > 0 && (back ? at > 0 : at + 1 < steps.size());) {
                CHECK(back ? page.Undo() : page.Redo());
                at += back ? -1 : 1;
                ++undone;
                if (page.Now() != steps[at].now || StackOf(page) != steps[at].stack) {
                    std::printf("  step %zu of %zu is not what it was\n", at, steps.size());
                    CHECK(false);
                    return;
                }
            }
            continue;
        }
        ++edits;
        refused += !ok;
        const std::vector<std::wstring> now = StackOf(page);
        if (!ok) CHECK(now == stack && page.Now() == steps[at].now);
        if (ok && !moves) {
            const theme::Theme t = page.library.Edited(id);
            const auto place = [](const std::vector<std::wstring> &in, const std::wstring &i) { return (size_t)(std::find(in.begin(), in.end(), i) - in.begin()); };
            size_t wrong = 0;
            for (const theme::Instance &c : t.components)
                for (const std::wstring &l : stack)
                    if (place(now, l) < now.size()) wrong += (place(stack, l) < place(stack, c.id)) != (place(now, l) < place(now, c.id));
            if (wrong) std::printf("  %zu wrong: %s-> %s\n", wrong, ToUtf8(Words(stack)).c_str(), ToUtf8(Words(now)).c_str());
            CHECK(!wrong);
        }
        if (page.Now() == steps[at].now) continue;
        steps.resize(at + 1);
        steps.push_back({page.Now(), now});
        // Undo holds so many.
        if (steps.size() > 201) steps.erase(steps.begin());
        at = steps.size() - 1;
    }
    std::printf("  %zu edits, %zu of them refused, %zu steps undone or redone, up to %zu in the stack\n", edits, refused, undone, most);
    CHECK(refused < edits / 3 && undone > 200 && moved > 10);
}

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
    // Animated, the layer is one of the scene: the picture where its shape has it.
    CHECK(page.Animate() && StackOf(page) == (Ids{L"moon", L"middle", L"clock"}) && page.library.Edited(own).layers[0].name == L"The middle");
    const std::map<std::wstring, std::wstring> pixels = page.projects.now().animation->scene.pixels;
    const auto mask = std::find_if(pixels.begin(), pixels.end(), [](const auto &p) { return p.first.compare(0, 4, L"mask") == 0; });
    const scenedraft::PixelsRef cut = mask == pixels.end() ? nullptr : page.projects.folder()->Get(mask->second);
    CHECK(pixels.size() == 2 && cut && cut->width == 64 && cut->height == 36 && cut->bytes == shape.pixels);
    CHECK(page.Undo() && stack() == (Ids{L"moon", L"middle", L"clock"}) && !page.library.Edited(own).layers[0].OfScene());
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

// What a project's folder says it was built as is somebody else's word when they made the folder: a theme that was not
// built from this very project here keeps its settings and its place, and stays.
TEST(ProjectReplacesOnlyWhatWasBuiltFromItHere) {
    const Box box;
    Page page;
    // The person's own project, built and put on the logon screen, with something adjusted there.
    CHECK(page.New(box.file, L"Harbour"));
    std::wstring mine;
    CHECK(page.Build(&mine) == Outcome::Done);
    const std::wstring first = page.projects.id(), dir = page.projects.folder()->dir();
    CHECK(builtthemes::Load().themes == (std::map<std::wstring, std::vector<std::wstring>>{{first, {mine}}}));
    page.Close();
    CHECK(page.library.Apply(mine, L"") && page.library.Open(mine) && page.library.SetBrightness(0.5f, 0) && page.library.Save());
    page.library.Close();

    // It comes back from somebody else as another project, which still names the theme, and an installed one as an earlier.
    const std::wstring returned = box.dir + L"\\returned";
    fs::copy(dir, returned, fs::copy_options::recursive);
    const std::string settings = Bytes(paths::SettingsPath());
    const auto prepare = [&](const std::wstring &built, const std::vector<std::wstring> &old) {
        project::Info info;
        CHECK(project::ReadInfo(returned, &info));
        info.id = L"00000000000000e1";
        info.name = L"Gift";
        info.built = built;
        info.old = old;
        const std::string text = project::SerializeInfo(info);
        CHECK(scratch::WriteFileBytes(returned + L"\\project.ini", text.data(), text.size()));
    };
    std::wstring gift, replaced = L"-";
    const auto build = [&] {
        const auto taken = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
        const std::wstring import = staging::NewImportDir();
        const std::atomic<bool> cancel{false};
        CHECK(taken && projectbuild::Stage(*taken, import, cancel, {}).ok);
        const Outcome outcome = projectbuild::Commit(page.library, *page.projects.folder(), import, page.Window(), &gift, &replaced);
        secure::RemoveTree(import);
        return outcome;
    };
    theme::Theme t;
    prepare(mine, {kTheme, mine});
    CHECK(page.Open(returned) && page.projects.id() == L"00000000000000e1" && page.projects.folder()->info().built == mine);
    page.asked.clear();
    CHECK(build() == Outcome::Done && gift != mine && replaced.empty() && page.asked.size() == 1);
    CHECK(LoadTheme(mine, &t, nullptr) && LoadTheme(kTheme, &t, nullptr) && Bytes(paths::SettingsPath()) == settings);
    // The folder names it no more, so no later building goes back to it.
    CHECK(page.projects.folder()->info().built == gift && page.projects.folder()->info().old.empty());
    // What was built from it here is replaced, as ever.
    const std::wstring before = gift;
    CHECK(build() == Outcome::Done && replaced == before && !LoadTheme(before, &t, nullptr) && LoadTheme(mine, &t, nullptr) && LoadTheme(kTheme, &t, nullptr));
    CHECK(Bytes(paths::SettingsPath()) == settings);
    page.Close();

    // The person's own goes on replacing its own, with what was adjusted on it.
    std::wstring next;
    CHECK(page.Open(dir) && page.projects.id() == first && page.Build(&next) == Outcome::Done && !LoadTheme(mine, &t, nullptr));
    CHECK(LoadSettings(false).theme == next && LoadSettings(false).OverridesFor(next).brightness == 0.5f);
    CHECK(builtthemes::Load().themes == (std::map<std::wstring, std::vector<std::wstring>>{{first, {next}}, {L"00000000000000e1", {gift}}}));
}

// Without a record of it that can be read, a theme built before stays beside the new one; the building goes on. A record
// that is there and cannot be read is not written over, as it may say what other projects were built as.
TEST(ProjectBuiltWithoutARecordLeavesTheThemeBefore) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour"));
    std::wstring last;
    CHECK(page.Build(&last) == Outcome::Done);
    const std::wstring path = builtthemes::Path(), line = page.projects.id() + L" = ";
    size_t kept = 1;
    theme::Theme t;
    for (const int how : {0, 1, 2}) {
        if (how == 2) CHECK(page.Build(&last) == Outcome::Done && Built(L"Harbour").size() == kept);
        const std::string text = how == 1 ? std::string("\x01\xFF[=\n==\r\n") + ToUtf8(page.projects.id()) + " = ../../x " + std::string(16, 'Z')
                                          : ToUtf8(line + last + L"\r\n") + std::string(builtthemes::kMaxBytes, ' ');
        if (how == 0) CHECK(DeleteFileW(path.c_str()));
        else CHECK(scratch::WriteFileBytes(path, text.data(), text.size()));
        CHECK(builtthemes::Load().themes.empty());
        const std::wstring was = last;
        CHECK(page.Build(&last) == Outcome::Done && LoadTheme(was, &t, nullptr) && Built(L"Harbour").size() == ++kept);
        // From then on it is replaced again.
        if (how != 2) CHECK(builtthemes::Load().Has(page.projects.id(), last));
        else CHECK(Bytes(path) == text);
    }
    // Another program holds it open.
    const std::wstring here = builtthemes::RealFolder(page.projects.folder()->dir());
    const std::string whole = ToUtf8(line + last + L"\r\n00000000000000e2 = " + last + L"\r\n" + page.projects.id() + L" " + last + L" = " + here + L"\r\n");
    CHECK(scratch::WriteFileBytes(path, whole.data(), whole.size()) && builtthemes::Load().themes.size() == 2);
    const HANDLE held = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    bool changed = false;
    CHECK(!builtthemes::Change([&](builtthemes::Record *) { changed = true; }) && !changed);
    CHECK(page.Build(&last) == Outcome::Done && Built(L"Harbour").size() == ++kept);
    CloseHandle(held);
    CHECK(Bytes(path) == whole);
    // Once it can be read, what is built is recorded again, beside the rest.
    CHECK(page.Build(&last) == Outcome::Done && Built(L"Harbour").size() == ++kept && builtthemes::Load().Has(page.projects.id(), last));
    CHECK(page.Build(&last) == Outcome::Done && Built(L"Harbour").size() == kept);

    // One no longer in the library is forgotten the next time anything is built.
    CHECK(DeleteFileW(path.c_str()) && builtthemes::Load().themes.empty());
    CHECK(builtthemes::Change([&](builtthemes::Record *r) {
        r->Add(L"00000000000000e2", L"00000000000000e3");
        r->Add(page.projects.id(), L"00000000000000e4");
    }));
    CHECK(builtthemes::Load().themes.size() == 2 && page.Build(&last) == Outcome::Done);
    CHECK(builtthemes::Load().themes == (std::map<std::wstring, std::vector<std::wstring>>{{page.projects.id(), {last}}}));
}

// Projects opened here before there was a record are taken at their word once: when the next one is opened.
TEST(BuiltThemesAreFilledOnceFromTheProjectsOpenedBefore) {
    const Box box;
    Page page;
    const auto make = [&](const std::wstring &name) {
        return page.Opened(page.projects.Begin(project::Folder::New(box.dir + L"\\" + name), Projects::Plain(), name, &page.why));
    };
    const std::wstring path = builtthemes::Path();
    // Nobody had any project: a record all the same.
    CHECK(make(L"one") && !Bytes(path).empty() && builtthemes::Load().themes.empty());
    std::wstring built, next;
    CHECK(page.Build(&built) == Outcome::Done);
    const std::wstring id = page.projects.id(), one = page.projects.folder()->dir();
    page.Close();
    // Those that give nothing: one that shares its id with another folder, one with a theme's id, one of a theme that is
    // not there, and one whose folder cannot be read.
    const auto say = [&](const std::wstring &name, const std::wstring &as, const std::wstring &theme) {
        project::Info info;
        CHECK(project::ReadInfo(box.dir + L"\\" + name, &info));
        info.id = as;
        info.built = theme;
        const std::string text = project::SerializeInfo(info);
        CHECK(scratch::WriteFileBytes(box.dir + L"\\" + name + L"\\project.ini", text.data(), text.size()));
    };
    for (const wchar_t *name : {L"two", L"three", L"four", L"five", L"six"}) CHECK(make(name));
    page.Close();
    say(L"two", L"00000000000000e2", kTheme);
    say(L"three", L"00000000000000e2", kTheme);
    say(L"four", kTheme, kTheme);
    say(L"five", L"00000000000000e5", L"00000000000000e6");
    CHECK(DeleteFileW((box.dir + L"\\six\\project.ini").c_str()));

    // As before the update. Somebody else's folder, opened first of all after it, is not among them.
    const std::wstring gift = box.dir + L"\\gift";
    fs::copy(one, gift, fs::copy_options::recursive);
    say(L"gift", L"00000000000000e7", kTheme);
    CHECK(DeleteFileW(path.c_str()) && page.Open(gift));
    CHECK(builtthemes::Load().themes == (std::map<std::wstring, std::vector<std::wstring>>{{id, {built}}}));
    CHECK(page.Open(one) && page.Build(&next) == Outcome::Done);
    theme::Theme t;
    CHECK(!LoadTheme(built, &t, nullptr) && LoadTheme(next, &t, nullptr) && LoadTheme(kTheme, &t, nullptr));
    page.Close();

    // Listed in two ways, it is one all the same. Where the record cannot be written, what is opened is not known after.
    const std::wstring list = paths::UserDataDir() + L"\\projects.txt";
    std::wstring upper = one;
    CharUpperW(upper.data());
    const std::string twice = ToUtf8(one + L"\r\n" + upper + L"\r\n");
    CHECK(scratch::WriteFileBytes(list, twice.data(), twice.size()) && DeleteFileW(path.c_str()));
    CHECK(paths::CreateDirectories(path + L".new\\in the way") && page.Open(gift));
    CHECK(GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && Bytes(list) == twice);
    page.Close();
    secure::RemoveTree(path + L".new");
    CHECK(page.Open(gift) && builtthemes::Load().themes == (std::map<std::wstring, std::vector<std::wstring>>{{id, {next}}}) && Bytes(list) != twice);
    page.Close();

    // One that is there is never filled again, empty or not to be read.
    for (const std::string &text : {std::string("; nothing\r\n"), std::string(builtthemes::kMaxBytes + 1, ' ')}) {
        CHECK(scratch::WriteFileBytes(path, text.data(), text.size()) && page.Open(one));
        CHECK(Bytes(path) == text && builtthemes::Load().themes.empty());
        page.Close();
    }
}

// A theme built from the project in another folder is replaced only once the person has said so.
TEST(ProjectInAnotherFolderAsksBeforeItReplaces) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour"));
    std::wstring first, second, third;
    CHECK(page.Build(&first) == Outcome::Done && page.Build(&first) == Outcome::Done && page.questions.empty());
    const std::wstring id = page.projects.id(), dir = page.projects.folder()->dir(), away = box.dir + L"\\away", copy = box.dir + L"\\copy";
    page.Close();
    // The same folder written another way.
    std::wstring upper = dir;
    CharUpperW(upper.data());
    CHECK(page.Open(upper + L"\\..\\HARBOUR") && page.Build(&first) == Outcome::Done && page.questions.empty());
    page.Close();
    CHECK(builtthemes::SameFolder(builtthemes::RealFolder(dir), builtthemes::RealFolder(upper + L"\\")) && !builtthemes::SameFolder(L"", L""));

    // A copy, opened while the original is not there: declined, it is built beside, and is not asked again.
    fs::copy(dir, copy, fs::copy_options::recursive);
    fs::rename(dir, away);
    CHECK(Projects::Recent().empty() && page.Open(copy) && page.projects.id() == id);
    page.replace = false;
    theme::Theme t;
    CHECK(page.Build(&second) == Outcome::Done && page.questions == std::vector<std::wstring>{first} && LoadTheme(first, &t, nullptr));
    CHECK(page.Build(&second) == Outcome::Done && page.questions.size() == 1 && Built(L"Harbour").size() == 2);
    page.Close();
    // The original comes back, where it was: it is the project still, and the copy another one.
    fs::rename(away, dir);
    CHECK(page.Open(dir) && page.projects.id() == id && page.Build(&third) == Outcome::Done && page.questions.size() == 1);
    CHECK(!LoadTheme(first, &t, nullptr) && LoadTheme(second, &t, nullptr));
    CHECK(page.Open(copy) && page.projects.id() != id);
    page.Close();

    // Moved for good: asked once.
    fs::rename(dir, away);
    CHECK(page.Open(away) && page.projects.id() == id);
    page.replace = true;
    const std::wstring was = third;
    CHECK(page.Build(&third) == Outcome::Done && page.questions == (std::vector<std::wstring>{first, was}) && !LoadTheme(was, &t, nullptr));
    CHECK(page.Build(&third) == Outcome::Done && page.questions.size() == 2 && LoadTheme(second, &t, nullptr));
}

// A project that cannot be read for now is not listed, and is known again once it can be.
TEST(ProjectThatCannotBeReadStaysKnown) {
    const Box box;
    Page page;
    using List = std::vector<std::wstring>;
    const auto make = [&](const std::wstring &name) {
        return page.Opened(page.projects.Begin(project::Folder::New(box.dir + L"\\" + name), Projects::Plain(), name, &page.why));
    };
    const std::wstring a = box.dir + L"\\a", b = box.dir + L"\\b", c = box.dir + L"\\c";
    CHECK(make(L"a"));
    const std::wstring id = page.projects.id();
    CHECK(make(L"b"));
    page.Close();
    fs::rename(a, box.dir + L"\\away");
    CHECK(make(L"c") && Projects::Recent() == (List{c, b}) && Projects::Known() == (List{c, b}));
    page.Close();
    Projects::Unlist(b);
    fs::rename(box.dir + L"\\away", a);
    CHECK(Projects::Recent() == (List{c, a}) && Projects::Known() == (List{c, b, a}));
    fs::copy(a, box.dir + L"\\copy", fs::copy_options::recursive);
    CHECK(page.Open(box.dir + L"\\copy") && page.projects.id() != id);
    page.Close();
    // Of more than are kept, those that are not there go first.
    std::string text = Bytes(paths::UserDataDir() + L"\\projects.txt");
    for (int n = 0; n < 300; ++n) text = ToUtf8(box.dir + L"\\gone" + std::to_wstring(n) + L"\r\n") + text;
    CHECK(scratch::WriteFileBytes(paths::UserDataDir() + L"\\projects.txt", text.data(), text.size()));
    CHECK(page.Open(b) && Projects::Known() == (List{b, box.dir + L"\\copy", c, a}));
    const std::string kept = Bytes(paths::UserDataDir() + L"\\projects.txt");
    CHECK(std::count(kept.begin(), kept.end(), '\n') == 54);
    // Those on a drive that is not there are kept too.
    page.Close();
    wchar_t letter = L'D';
    while (letter < L'Z' && (GetLogicalDrives() & (1u << (letter - L'A')))) ++letter;
    text = ToUtf8(std::wstring(1, letter) + L":\\far\r\n" + b + L"\r\n");
    CHECK(scratch::WriteFileBytes(paths::UserDataDir() + L"\\projects.txt", text.data(), text.size()));
    CHECK(Projects::Recent() == List{b} && page.Open(c));
    CHECK(Bytes(paths::UserDataDir() + L"\\projects.txt").find(ToUtf8(std::wstring(1, letter) + L":\\far\r\n")) != std::string::npos);
}

// Another window builds a project while this one waits for permission to remove a theme: what it records is kept.
TEST(ProjectBuiltWhileAnotherWindowBuilds) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour"));
    const std::wstring other = L"00000000000000e2", theirs = L"00000000000000e3";
    std::wstring last;
    CHECK(page.Build() == Outcome::Done);
    page.asked.clear();
    page.meanwhile = [&] {
        if (page.asked.size() != 2) return;
        const std::string text = Bytes(ThemeFilePath(kTheme));
        CHECK(paths::CreateDirectories(ThemeDir(theirs)) && scratch::WriteFileBytes(ThemeFilePath(theirs), text.data(), text.size()));
        CHECK(builtthemes::Change([&](builtthemes::Record *r) { r->Add(other, theirs); }));
    };
    CHECK(page.Build(&last) == Outcome::Done && page.asked.size() == 2);
    CHECK(builtthemes::Load().themes == (std::map<std::wstring, std::vector<std::wstring>>{{page.projects.id(), {last}}, {other, {theirs}}}));
}

TEST(BuiltThemesAreBounded) {
    const auto id = [](int n) { return Format(L"%016x", n); };
    builtthemes::Record r;
    for (int i = 0; i < 40; ++i) r.Add(id(1), id(100 + i));
    CHECK(r.themes[id(1)].size() == builtthemes::kMaxThemes && r.Has(id(1), id(139)) && !r.Has(id(1), id(100)) && !r.Has(id(2), id(139)));
    r.Add(id(1), L"..");
    r.Add(L"x", id(1));
    CHECK(r.themes.size() == 1 && !r.Has(id(1), L"..") && !r.Has(L"", L""));
    for (int i = 0; i < 1100; ++i)
        for (int k = 0; k < 16; ++k) r.Add(id(2 + i), id(5000 + k));
    CHECK(r.themes.size() == builtthemes::kMaxProjects && ToUtf8(builtthemes::Format(r)).size() < builtthemes::kMaxBytes);
    CHECK(builtthemes::Parse(builtthemes::Format(r)) == r);

    // With folders and items, and no more of them than fit.
    builtthemes::Record f;
    const std::wstring folder = L"\\\\?\\Volume{0}\\My = projects\\\x6d77";
    f.Add(id(1), id(2), folder);
    f.Add(id(1), id(3));
    f.Publish(id(1), L"700", folder);
    f.Publish(id(1), L"seven", folder);
    CHECK(f.items.size() == 1 && builtthemes::Parse(builtthemes::Format(f)) == f);
    CHECK(f.BuiltIn(id(1), id(2), folder) && !f.BuiltIn(id(1), id(3), folder) && !f.BuiltIn(id(1), id(3), L"") && !f.BuiltIn(id(1), id(2), folder + L"x"));
    // A home that did not fit is where the rest says.
    CHECK(builtthemes::Parse(id(1) + L" = " + id(2) + L"\r\n" + id(1) + L" " + id(2) + L" = " + folder + L"\r\nhome " + id(9) + L" = x\r\n").homes ==
          (std::map<std::wstring, std::wstring>{{id(1), folder}, {id(9), L"x"}}));
    // Moved: the items named, and the home if it was there.
    builtthemes::Record m = f;
    m.Publish(id(1), L"701", folder);
    m.Moved(id(1), id(2), {L"701", L"999"}, L"there");
    CHECK(m.homes[id(1)] == L"there" && m.PublishedIn(id(1), L"701", L"there") && m.PublishedIn(id(1), L"700", folder));
    m.Add(id(1), id(4), folder);
    m.Moved(id(1), id(4), {}, L"elsewhere");
    CHECK(m.homes[id(1)] == L"there");
    CHECK(f.PublishedIn(id(1), L"700", folder) && !f.PublishedIn(id(2), L"700", folder));
    f.Prune([&](const std::wstring &t) { return t == id(3); });
    CHECK(f.folders.empty() && f.themes.size() == 1);
    for (int i = 0; i < 1100; ++i) f.Add(id(2 + i), id(5000), folder + std::wstring(1000, L'x')), f.Publish(id(1), std::to_wstring(1000 + i), folder);
    CHECK(f.items.size() == builtthemes::kMaxItems && f.folders.size() <= builtthemes::kMaxProjects);
    CHECK(ToUtf8(builtthemes::Format(f)).size() <= builtthemes::kMaxBytes && builtthemes::Parse(builtthemes::Format(f)).themes == f.themes);
}

// What is in a folder, files by what they hold.
static std::map<std::wstring, std::string> Whole(const std::wstring &dir) {
    std::map<std::wstring, std::string> all;
    for (const fs::directory_entry &e : fs::recursive_directory_iterator(dir)) all[e.path().wstring()] = e.is_directory() ? "folder" : Bytes(e.path().wstring());
    return all;
}

// A project with a link in its folder is not opened, whatever the link is, and nothing is made there or taken away.
TEST(ProjectWithALinkInItsFolderIsNotOpened) {
    const Box box;
    Page page;
    CHECK(page.New(box.file, L"Harbour"));
    const std::wstring dir = page.projects.folder()->dir(), away = box.dir + L"\\away";
    page.Close();
    CHECK(paths::CreateDirectories(away) && scratch::WriteFileBytes(away + L"\\" + std::wstring(64, L'd'), "keep", 4) && DeleteFileW((dir + L"\\lock").c_str()));
    const auto elsewhere = Whole(away);
    const std::wstring wallpaper = fs::directory_iterator(dir + L"\\wallpapers")->path().filename().wstring();
    CHECK(paths::CreateDirectories(dir + L"\\pixels") && paths::CreateDirectories(dir + L"\\wallpapers\\" + wallpaper + L"\\more"));
    for (const std::wstring &name : {std::wstring(L"pixels"), std::wstring(L"files"), std::wstring(L"components"), std::wstring(L"new"), std::wstring(L"lock"), std::wstring(L"state.new"),
                                     L"pixels\\" + std::wstring(64, L'a'), L"wallpapers\\" + wallpaper + L"\\more\\in"}) {
        const std::wstring path = dir + L"\\" + name, aside = box.dir + L"\\aside";
        const bool there = MoveFileW(path.c_str(), aside.c_str()) != 0;
        CHECK(MakeJunction(path, away));
        const auto before = Whole(dir);
        page.why.clear();
        CHECK(!page.Open(dir) && page.why.find(L"「" + name + L"」") != std::wstring::npos);
        page.why.clear();
        CHECK(!page.projects.Rename(dir, L"Other", &page.why) && page.why.find(L"「" + name + L"」") != std::wstring::npos);
        page.Close();
        CHECK(Whole(dir) == before && Whole(away) == elsewhere);
        // The lists still say what it is: that only reads.
        project::Info info;
        CHECK(project::ReadInfo(dir, &info) && info.name == L"Harbour");
        CHECK(RemoveDirectoryW(path.c_str()) && (!there || MoveFileW(aside.c_str(), path.c_str())));
    }
    // What is the person's own there may be one, and so may the folder.
    CHECK(MakeJunction(dir + L"\\my notes", away) && MakeJunction(box.dir + L"\\link", dir));
    CHECK(page.Open(box.dir + L"\\link") && page.Clock(L"3"));
    page.Close();
    CHECK(Whole(away) == elsewhere && page.Open(dir));
    page.Close();
    // A folder that is no project is said to be none.
    page.why.clear();
    CHECK(paths::CreateDirectories(box.dir + L"\\none") && MakeJunction(box.dir + L"\\none\\files", away) && !page.Open(box.dir + L"\\none") && page.why.find(L"files") == std::wstring::npos);
}

// Nothing in a project's folder is written or deleted through a link that comes to be there while it is open: what the
// link leads to stays as it was.
TEST(ProjectWritesAndDeletesNothingThroughAFolderThatIsALink) {
    const Box box;
    const std::wstring dir = box.dir + L"\\p", away = box.dir + L"\\away", id = L"00000000000000e1", file(64, L'c'), stale(64, L'd');
    const auto put = [](const std::wstring &path, const std::string &text) { return scratch::WriteFileBytes(path, text.data(), text.size()); };
    // The library has a file, and the pictures of the box.
    const std::wstring library = animelogon::library::Dir();
    CHECK(paths::CreateDirectories(library + L"\\files") && put(library + L"\\files\\" + file + L".wav", "sound") && put(library + L"\\files\\" + file + L".ini", "ini"));
    CHECK(fs::exists(library + L"\\wallpapers\\" + kPicture));
    // Named as a project's own, though not of this one.
    CHECK(paths::CreateDirectories(away + L"\\" + id) && put(away + L"\\" + stale, "keep") && put(away + L"\\" + id + L"\\a", "keep") &&
          put(away + L"\\" + stale + L".new", "keep"));
    const auto before = Whole(away);

    std::unique_ptr<project::Folder> f = project::Folder::New(dir);
    project::Info info;
    info.id = L"00000000000000c1";
    info.name = L"Mine";
    project::Moment m = Projects::Plain();
    CHECK(f && f->Write(m) && f->Change(info));
    for (const wchar_t *name : {L"\\pixels", L"\\files", L"\\wallpapers", L"\\components"}) CHECK(MakeJunction(dir + name, away));
    f->Tidy();
    CHECK(Whole(away) == before);
    scenedraft::Pixels p;
    p.width = p.height = 1;
    p.bytes = {1, 2, 3, 255};
    CHECK(f->Put(p).empty() && Whole(away) == before);
    // Nor is a folder made where a link leads that leads to nothing.
    CHECK(RemoveDirectoryW((dir + L"\\pixels").c_str()) && MakeJunction(dir + L"\\pixels", away + L"\\gone") && f->Put(p).empty() && Whole(away) == before);
    theme::Theme t;
    CHECK(theme::Parse(*m.theme, theme::Form::Installed, &t, nullptr));
    t.wallpaper = kPicture;
    t.components[0].sets[L"font"] = file;
    m.theme = project::Text(theme::Normalize(t));
    CHECK(project::Named(m).count(file) && project::Named(m).count(kPicture));
    CHECK(!f->Gather(m, library) && Whole(away) == before);
    CHECK(MakeJunction(dir + L"\\new", away) && f->Staging().empty() && paths::CreateDirectories(away + L"\\wallpaper") && !f->TakeStaged(id) && fs::exists(away + L"\\wallpaper"));
    CHECK(RemoveDirectoryW((away + L"\\wallpaper").c_str()));

    // With folders of its own it does all of it.
    for (const wchar_t *name : {L"\\pixels", L"\\files", L"\\wallpapers", L"\\components", L"\\new"}) CHECK(RemoveDirectoryW((dir + name).c_str()));
    const std::wstring pixels = f->Put(p);
    CHECK(!pixels.empty() && f->Gather(m, library) && f->Write(m));
    CHECK(Bytes(dir + L"\\files\\" + file + L".wav") == "sound" && fs::exists(dir + L"\\wallpapers\\" + kPicture + L"\\image.bmp"));
    CHECK(put(dir + L"\\files\\" + stale + L".wav", "x"));
    f->Tidy();
    CHECK(!fs::exists(dir + L"\\pixels\\" + pixels) && !fs::exists(dir + L"\\files\\" + stale + L".wav") && fs::exists(dir + L"\\files\\" + file + L".ini"));
    // Links among what it deletes and discards go themselves.
    CHECK(MakeJunction(dir + L"\\wallpapers\\" + id, away) && MakeJunction(dir + L"\\wallpapers\\" + kPicture + L"\\in", away));
    f->Tidy();
    CHECK(!fs::exists(dir + L"\\wallpapers\\" + id) && Whole(away) == before);
    CHECK(RemoveDirectoryW((dir + L"\\components").c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND);
    CHECK(MakeJunction(dir + L"\\components", away));
    project::Folder::Discard(std::move(f));
    CHECK(!fs::exists(dir) && Whole(away) == before);
}

// Nor through a file: a name that leads to another file, or is another name of it, is replaced.
TEST(ProjectWritesNothingThroughAFileThatIsALink) {
    const Box box;
    const std::wstring dir = box.dir + L"\\p", other = box.dir + L"\\other.txt", file(64, L'c'), library = animelogon::library::Dir();
    const auto put = [](const std::wstring &path, const std::string &text) { return scratch::WriteFileBytes(path, text.data(), text.size()); };
    CHECK(paths::CreateDirectories(library + L"\\files") && put(library + L"\\files\\" + file + L".ini", "ini"));
    std::unique_ptr<project::Folder> f = project::Folder::New(dir);
    project::Info info;
    info.id = L"00000000000000c1";
    info.name = L"Mine";
    project::Moment m = Projects::Plain();
    CHECK(f && f->Write(m) && f->Change(info) && paths::CreateDirectories(dir + L"\\files") && paths::CreateDirectories(dir + L"\\pixels"));
    const auto hard = [&](const std::wstring &link) { return CreateHardLinkW(link.c_str(), other.c_str(), nullptr) != 0; };
    const auto soft = [&](const std::wstring &link) { return CreateSymbolicLinkW(link.c_str(), other.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0; };
    CHECK(put(other, "mine"));
    CHECK(soft(box.dir + L"\\probe") || std::printf("  symbolic links cannot be made here: hard links only\n"));
    const bool softly = DeleteFileW((box.dir + L"\\probe").c_str()) != 0;
    int turn = 0;
    for (const std::function<bool(const std::wstring &)> &link : {std::function<bool(const std::wstring &)>(hard), std::function<bool(const std::wstring &)>(soft)}) {
        if (turn && !softly) break;
        ++turn;
        scenedraft::Pixels p;
        p.width = p.height = 1;
        p.bytes = {1, 2, (uint8_t)turn, 255};
        theme::Theme t;
        CHECK(theme::Parse(*m.theme, theme::Form::Installed, &t, nullptr));
        t.author = L"Author " + std::to_wstring(turn);
        t.components[0].sets[L"font"] = file;
        m.theme = project::Text(theme::Normalize(t));
        info.name = t.author;
        // Both what is written first and what it takes the place of.
        for (const wchar_t *name : {L"\\state", L"\\project.ini", L"\\picture.png"}) {
            DeleteFileW((dir + name).c_str());
            CHECK(link(dir + name) && link(dir + name + L".new"));
        }
        const std::wstring kept = dir + L"\\files\\" + file + L".ini";
        DeleteFileW(kept.c_str());
        CHECK(link(kept + L".new") && link(dir + L"\\pixels\\" + project::NameOf(p) + L".new"));
        CHECK(f->Write(m) && f->Change(info) && f->WritePicture({1, 2, 3}) && !f->Put(p).empty() && Bytes(other) == "mine");
        f->Tidy();  // which looks in the library again
        CHECK(link(kept + L".new") && f->Gather(m, library) && Bytes(kept) == "ini" && Bytes(other) == "mine");
        CHECK(Bytes(dir + L"\\picture.png") == "\1\2\3" && project::Serialize(m).size() == Bytes(dir + L"\\state").size());
        project::Info read;
        CHECK(project::ReadInfo(dir, &read) && read == info);
    }
    // What holds the project for a window is a file of its own too.
    f.reset();
    CHECK(DeleteFileW((dir + L"\\lock").c_str()) && hard(dir + L"\\lock") && !project::Folder::Open(dir));
    if (softly) {
        CHECK(DeleteFileW(other.c_str()) && DeleteFileW((dir + L"\\lock").c_str()) && soft(dir + L"\\lock"));
        CHECK(!project::Folder::Open(dir) && !fs::exists(other));
    }
    DeleteFileW((dir + L"\\lock").c_str());
    CHECK(project::Folder::Open(dir));
}

// A file of the project's that is a link is not packed: what it leads to is not the project's to give away. And a file is
// written only when it reads as a theme.
TEST(ProjectPacksNoLinks) {
    const Box box;
    Page page;
    const std::wstring id = L"00000000000000d3", font(64, L'b');
    CHECK(page.New(box.file, L"Harbour"));
    const std::wstring dir = page.projects.folder()->dir(), out = box.dir + L"\\out.altheme";
    const std::atomic<bool> cancel{false};
    const auto write = [&] {
        const auto taken = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
        page.why.clear();
        return taken && projectbuild::WriteTheme(*taken, out, true, cancel, &page.why);
    };
    const auto files = [&] { return std::distance(fs::directory_iterator(box.dir), fs::directory_iterator()); };
    CHECK(write());
    const std::string good = Bytes(out);
    const auto before = files();
    const std::wstring wallpaper = page.projects.Wallpapers().empty() ? L"" : page.library.Edited(page.projects.id()).wallpaper;
    const std::wstring folder = L"wallpapers\\" + wallpaper, image = folder + L"\\image.bmp";
    CHECK(GetFileAttributesW((dir + L"\\" + image).c_str()) != INVALID_FILE_ATTRIBUTES);
    // A second name of a file elsewhere, though it is a picture. What was exported before stays.
    const std::wstring away = box.dir + L"\\away.bmp";
    CHECK(MoveFileW((dir + L"\\" + image).c_str(), away.c_str()) && CreateHardLinkW((dir + L"\\" + image).c_str(), away.c_str(), nullptr));
    CHECK(!write() && page.why.find(image) != std::wstring::npos && Bytes(out) == good);
    CHECK(DeleteFileW((dir + L"\\" + image).c_str()) && MoveFileW(away.c_str(), (dir + L"\\" + image).c_str()) && write());
    // A folder that is elsewhere.
    CHECK(MoveFileW((dir + L"\\" + folder).c_str(), away.c_str()));
    CHECK(_wsystem((L"mklink /J \"" + dir + L"\\" + folder + L"\" \"" + away + L"\" >nul").c_str()) == 0);
    CHECK(!write() && page.why.find(folder) != std::wstring::npos && Bytes(out) == good);
    CHECK(RemoveDirectoryW((dir + L"\\" + folder).c_str()) && MoveFileW(away.c_str(), (dir + L"\\" + folder).c_str()) && write());
    // Through a link to the whole project it is packed as ever: the folder is the author's.
    const std::wstring link = box.dir + L"\\link";
    page.Close();
    CHECK(_wsystem((L"mklink /J \"" + link + L"\" \"" + dir + L"\" >nul").c_str()) == 0);
    CHECK(page.Open(link) && write());
    page.Close();
    CHECK(RemoveDirectoryW(link.c_str()) && page.Open(dir));
    // Not a picture: nothing is written, and nothing is left of what was tried.
    std::string bytes = Bytes(dir + L"\\" + image);
    CHECK(scratch::WriteFileBytes(dir + L"\\" + image, "secret", 6));
    CHECK(!write() && !page.why.empty() && Bytes(out) == good && files() == before);
    CHECK(scratch::WriteFileBytes(dir + L"\\" + image, bytes.data(), bytes.size()) && write() && files() == before);
}

// Other themes are given a project's components only when the library has them and what they show.
TEST(ProjectsOwnComponentsAreToldFromTheLibrarys) {
    const Box box;
    const std::wstring id = L"00000000000000d1", folder = box.dir + L"\\counter", file(64, L'a');
    const scratch::PlainTarget disk(paths::DataDir());
    const std::string text = "<meta format=\"2\" name=\"Counter\"/>\n<div><p><span>1</span></p></div>";
    CHECK(paths::CreateDirectories(folder) && scratch::WriteFileBytes(folder + L"\\component.alc", text.data(), text.size()));
    const std::wstring dir = staging::NewImportDir();
    CHECK(staging::Component(folder + L"\\component.alc", dir).ok && store::CommitComponent(disk, id, dir) == commit::kOk);
    secure::RemoveTree(dir);
    Page page;
    page.library.Reload();
    CHECK(page.library.Open(kTheme) && !page.library.AddInstance(id).empty() && page.library.Save());
    CHECK(page.Opened(page.projects.Begin(project::Folder::New(box.dir + L"\\p"), Projects::FromTheme(page.library, kTheme), L"Mine", &page.why)));
    theme::Theme shown = page.library.Edited(page.projects.id());
    CHECK(shown.components.size() == 2 && !page.projects.OnlyHere(shown));
    // A file one of them shows.
    shown.components[0].sets[L"picture"] = file;
    CHECK(!page.projects.OnlyHere(shown));
    CHECK(paths::CreateDirectories(box.dir + L"\\p\\files") && scratch::WriteFileBytes(box.dir + L"\\p\\files\\" + file + L".ini", "x", 1) && page.projects.OnlyHere(shown));
    CHECK(paths::CreateDirectories(paths::DataDir() + L"\\files") && scratch::WriteFileBytes(files::InfoPath(file), "x", 1) && !page.projects.OnlyHere(shown));
    // The component itself.
    secure::RemoveTree(ComponentDir(id));
    CHECK(page.projects.OnlyHere(shown));
    secure::RemoveTree(box.dir + L"\\p\\components");
    CHECK(!page.projects.OnlyHere(shown));
}

// A component's namespace is its own, but the library's own copy of a component is no other: a package that brings the
// same files is taken, and uses the one installed. One of other files is refused, as is one that would be installed.
TEST(ComponentWithANamespaceIsUsedAgainByPackagesAndProjects) {
    const Box box;
    const std::wstring id = L"00000000000000d1", folder = box.dir + L"\\counter";
    const scratch::PlainTarget disk(paths::DataDir());
    const std::atomic<bool> cancel{false};
    Page page;
    CHECK(paths::CreateDirectories(folder + L"\\assets"));
    const auto write = [&](const std::string &answer) {
        const std::string text = "<meta format=\"2\" name=\"Counter\"/>\n<namespace name=\"test.counter\"><action name=\"count\" "
                                 "handler={Service.count} description=\"Counts\"/></namespace>\n<script lang=\"lua\" context=\"service\">\n"
                                 "function Service.count() return \"" + answer + "\" end\n</script>\n<div><p><span>1</span></p></div>";
        CHECK(scratch::WriteFileBytes(folder + L"\\component.alc", text.data(), text.size()));
    };
    std::vector<uint8_t> png;
    CHECK(image::EncodePng(8, 8, std::vector<uint8_t>(8 * 8 * 4, 255).data(), 8 * 8 * 4, &png, nullptr));
    CHECK(scratch::WriteFileBytes(folder + L"\\assets\\dot.png", png.data(), png.size()));
    const auto counters = [] {
        size_t n = 0;
        for (const ComponentEntry &e : ListComponents()) n += e.format2 && e.format2->space.name == L"test.counter";
        return n;
    };
    // On its own it is installed, as a new component.
    write("1");
    std::wstring dir = staging::NewImportDir();
    CHECK(staging::Component(folder + L"\\component.alc", dir).ok && store::CommitComponent(disk, id, dir) == commit::kOk && counters() == 1);
    secure::RemoveTree(dir);
    // So a second time it would be a second one with the namespace.
    dir = staging::NewImportDir();
    CHECK(!staging::Component(folder + L"\\component.alc", dir).ok);
    secure::RemoveTree(dir);

    // A project with it, the author's own library having it.
    page.library.Reload();
    CHECK(page.library.Open(kTheme) && !page.library.AddInstance(id).empty() && page.library.Save());
    CHECK(page.Opened(page.projects.Begin(project::Folder::New(box.dir + L"\\p"), Projects::FromTheme(page.library, kTheme), L"Mine", &page.why)));
    CHECK(page.Build() == Outcome::Done && page.Build() == Outcome::Done && counters() == 1);
    // The package it is given to others as, brought in where the component is.
    const std::wstring file = box.dir + L"\\mine.altheme";
    const auto taken = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
    CHECK(taken && projectbuild::WriteTheme(*taken, file, false, cancel, &page.why));
    dir = staging::NewImportDir();
    store::PackageResult made;
    CHECK(staging::Package(file, dir, cancel, {}).ok && store::CommitPackage(disk, dir, &made) == commit::kOk);
    CHECK(made.componentsReused == std::vector<std::wstring>{id} && counters() == 1);
    secure::RemoveTree(dir);

    // Only the project has it: built twice, the library has one.
    CHECK(page.library.Open(kTheme) && page.library.Reset() && page.library.Save());
    secure::RemoveTree(ComponentDir(id));
    page.library.Reload();
    CHECK(counters() == 0 && page.library.Open(page.projects.id()));
    CHECK(page.Build() == Outcome::Done && counters() == 1 && page.Build() == Outcome::Done && counters() == 1);

    // Another component that took the namespace: neither a package nor a project gets past it.
    for (const ComponentEntry &e : ListComponents())
        if (!e.builtIn) secure::RemoveTree(ComponentDir(e.id));
    write("2");
    dir = staging::NewImportDir();
    CHECK(staging::Component(folder + L"\\component.alc", dir).ok && store::CommitComponent(disk, L"00000000000000d2", dir) == commit::kOk && counters() == 1);
    secure::RemoveTree(dir);
    dir = staging::NewImportDir();
    const staging::Result refused = staging::Package(file, dir, cancel, {});
    CHECK(!refused.ok && refused.error.find(L"test.counter") != std::wstring::npos && !fs::exists(dir + L"\\theme.xml"));
    secure::RemoveTree(dir);
    // Written out it is all the same: whoever gets it may have no such component.
    const auto still = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
    CHECK(still && projectbuild::WriteTheme(*still, box.dir + L"\\still.altheme", false, cancel, &page.why));
}
