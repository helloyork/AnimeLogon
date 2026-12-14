// The examples the Editor offers (examples.h): those in res/examples as install.exe carries them, each read and made into
// a project that is saved, opened again and built into a theme; and what happens where one is not whole.
#include "project_box.h"

#include <algorithm>
#include <filesystem>

#include "examples.h"

#include "animelogon/i18n.h"
#include "animelogon/image.h"
#include "animelogon/scenegraph.h"

using namespace projectbox;
using namespace app;
namespace fs = std::filesystem;
namespace sg = animelogon::scenegraph;

namespace {

std::wstring Shipped() {
    std::wstring dir = ANIMELOGON_EXAMPLES_DIR;
    std::replace(dir.begin(), dir.end(), L'/', L'\\');
    return dir;
}

// The window's language while a test looks at what things are called.
struct In {
    const i18n::Lang was = i18n::Current();
    explicit In(i18n::Lang l) { i18n::Use(l); }
    ~In() { i18n::Use(was); }
};

// A project of an example as Host::NewProject makes one, named after it.
bool New(Page &page, const std::wstring &dir, const std::wstring &id) {
    const std::wstring name = examples::Name(id);
    std::unique_ptr<project::Folder> f = project::Folder::New(Projects::NewDir(name));
    if (!f) return false;
    examples::Made made;
    const bool ok = examples::Make(dir, id, name, [&](const scenedraft::Pixels &p) { return f->Put(p); }, &made, &page.why) &&
                    staging::MediaOf(made.picture, L"", f->dir() + L"\\new", name).ok;
    if (!ok) {
        project::Folder::Discard(std::move(f));
        return false;
    }
    return page.Opened(page.projects.BeginStaged(std::move(f), name, &page.why, made.scene.moment));
}

}  // namespace

TEST(ExamplesAreAllThere) {
    const std::vector<examples::Example> all = examples::Installed(Shipped());
    CHECK(all.size() == 3);
    CHECK(all.size() == 3 && all[0].id == L"lake" && all[1].id == L"aurora" && all[2].id == L"snow");
    for (const examples::Example &e : all) {
        CHECK(!e.photographer.empty());
        image::Picture card;
        const std::vector<uint8_t> jpeg = examples::Card(Shipped(), e.id);
        CHECK(image::DecodeImage(jpeg.data(), jpeg.size(), 4096, &card, nullptr) == image::Status::Ok && card.width == 640 && card.height == 360);
        // Named in every language; every language has the same strings.
        for (const i18n::Lang l : i18n::kLanguages) {
            const In in(l);
            const std::wstring name = examples::Name(e.id);
            CHECK(!name.empty() && name.find(L"example.") == std::wstring::npos);
        }
        // So is everything of it that the list of layers shows. The pixels are named by their number here.
        const In in(i18n::Lang::En);
        const std::wstring name = examples::Name(e.id);
        examples::Made made;
        std::wstring why;
        int kept = 0;
        CHECK(examples::Make(Shipped(), e.id, name, [&](const scenedraft::Pixels &) { return std::to_wstring(++kept); }, &made, &why));
        if (!made.scene) continue;
        sg::Document d;
        CHECK(sg::Parse(made.scene.moment->scene.document, sg::Mode::Package, &d, &why) && d.name == name && d.author.empty());
        CHECK((size_t)kept == d.assets.size() && made.scene.moment->scene.pixels.size() == d.assets.size());
        CHECK(made.picture.width == 2560 && made.picture.height == 1440);
        for (const sg::Node &n : d.nodes) {
            CHECK(made.scene.moment->names.count(n.id) == 1);
            for (const sg::Effect &effect : n.effects) CHECK(made.scene.moment->names.count(effect.id) == 1);
        }
    }
}

TEST(ExampleBecomesAProjectAndATheme) {
    const bool draws = CanDraw();
    for (const wchar_t *id : {L"lake", L"aurora", L"snow"}) {
        Box box;
        Page page;
        CHECK(New(page, Shipped(), id));
        if (!page.projects.open()) continue;
        const std::wstring dir = page.projects.folder()->dir(), name = page.projects.folder()->info().name;
        CHECK(name == examples::Name(id));
        CHECK(page.projects.now().animation != nullptr);
        // It is the person's: changed, taken back, saved and read again as it was.
        const std::string first = page.Now();
        CHECK(page.Edit(L"{\"do\":\"set\",\"id\":\"layer-1\",\"values\":{\"opacity\":\"0.5\"}}") && page.Now() != first);
        CHECK(page.Undo() && page.Now() == first);
        page.Close();
        CHECK(page.Open(dir) && page.Now() == first);
        if (!draws) {
            page.Close();
            continue;
        }
        // And built, as a scene in a theme of its name.
        const auto taken = projectbuild::Take(*page.projects.folder(), page.projects.now(), page.library.settings());
        const std::wstring staged = staging::NewImportDir();
        const std::atomic<bool> cancel{false};
        const staging::Result r = projectbuild::Stage(*taken, staged, cancel, {});
        CHECK(r.ok);
        if (!r.ok) std::printf("  %s: %s\n", ToUtf8(id).c_str(), ToUtf8(r.error).c_str());
        std::wstring theme;
        const projectbuild::Window window = page.Window();
        CHECK(projectbuild::Commit(page.library, *page.projects.folder(), staged, window, &theme) == projectbuild::Outcome::Done);
        secure::RemoveTree(staged);
        theme::Theme t;
        WallpaperInfo info;
        CHECK(LoadTheme(theme, &t, nullptr) && t.name == name);
        CHECK(LoadWallpaper(t.wallpaper, &info) && info.kind == WallpaperKind::Scene);
        page.Close();
    }
}

TEST(ExampleThatIsNotWholeIsRefused) {
    Box box;
    const std::wstring dir = box.dir + L"\\examples";
    const auto again = [&] {
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::copy(Shipped(), dir, fs::copy_options::recursive, ec);
        return !ec;
    };
    const auto broken = [&](const std::wstring &id) {
        Page page;
        const std::wstring would = Projects::NewDir(examples::Name(id));
        const bool made = New(page, dir, id);
        // A sentence, and nothing left of the project.
        return !made && !page.why.empty() && !page.projects.open() && GetFileAttributesW(would.c_str()) == INVALID_FILE_ATTRIBUTES;
    };
    const auto offered = [&] {
        std::wstring ids;
        for (const examples::Example &e : examples::Installed(dir)) ids += e.id + L" ";
        return ids;
    };
    CHECK(again() && offered() == L"lake aurora snow ");
    // A mask gone.
    CHECK(DeleteFileW((dir + L"\\lake\\water.png").c_str()) && offered() == L"aurora snow " && broken(L"lake"));
    // A scene cut short.
    CHECK(scratch::WriteFileBytes(dir + L"\\aurora\\scene.xml", "<scene", 6) && offered() == L"snow " && broken(L"aurora"));
    // A picture that is there and is none is found out when it is opened.
    CHECK(scratch::WriteFileBytes(dir + L"\\snow\\mist.jpg", "mist", 4) && offered() == L"snow " && broken(L"snow"));
    // A name that is none of the program's own, and no way out of the folder.
    Page page;
    examples::Made made;
    const sceneedit::Keep keep = [](const scenedraft::Pixels &p) { return project::NameOf(p); };
    CHECK(again());
    CHECK(!examples::Make(dir, L"..\\examples\\lake", L"x", keep, &made, &page.why) && examples::Card(dir, L"..\\examples\\lake").empty());
    CHECK(!examples::Make(dir, L"lake", L"x", [](const scenedraft::Pixels &) { return std::wstring(); }, &made, &page.why) && !made.scene);
    // None installed: nothing to offer.
    CHECK(examples::Installed(box.dir + L"\\none").empty());
}
