// alc's own knowledge of an author's folders (alc/src/project.h): which folder is the project, its .alc
// work folder, the .gitignore line for it, and command lines that come back as they were given.
#include "check.h"

#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "project.h"

namespace fs = std::filesystem;

namespace {

struct Tree {
    fs::path root;
    Tree() {
        std::error_code ec;
        root = fs::temp_directory_path(ec) / (L"animelogon-alc-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        fs::create_directories(root, ec);
    }
    ~Tree() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void File(const fs::path &relative, const std::string &text = "") {
        std::error_code ec;
        fs::create_directories((root / relative).parent_path(), ec);
        std::ofstream(root / relative, std::ios::binary) << text;
    }
};

std::string Read(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

TEST(AlcFindsTheProjectFromAnyFolderInIt) {
    Tree t;
    t.File(L"repo/.git/HEAD", "ref");
    t.File(L"repo/clock/component.alc", "<meta/>");
    t.File(L"repo/clock/assets/moon.svg", "<svg/>");
    t.File(L"repo/evening/theme.xml", "<theme/>");
    t.File(L"repo/evening/components/day.xml", "<component/>");
    t.File(L"repo/notes/todo.md", "");

    const alc::Project fromAssets = alc::FindProject(t.root / L"repo/clock/assets");
    CHECK(fromAssets.kind == alc::ProjectKind::Component && fromAssets.root == t.root / L"repo/clock");
    const alc::Project fromFile = alc::FindProject(t.root / L"repo/clock/component.alc");
    CHECK(fromFile.kind == alc::ProjectKind::Component && fromFile.root == t.root / L"repo/clock");
    const alc::Project theme = alc::FindProject(t.root / L"repo/evening/components");
    CHECK(theme.kind == alc::ProjectKind::Theme && theme.root == t.root / L"repo/evening");
    // A plugin, and the theme it comes with, which is the plugin's and not a theme package of its own.
    t.File(L"repo/harbour/plugin.xml", "<plugin/>");
    t.File(L"repo/harbour/engine/x64/harbour.exe", "MZ");
    t.File(L"repo/harbour/theme/theme.xml", "<theme/>");
    const alc::Project plugin = alc::FindProject(t.root / L"repo/harbour/engine/x64");
    CHECK(plugin.kind == alc::ProjectKind::Plugin && plugin.root == t.root / L"repo/harbour");
    const alc::Project itsTheme = alc::FindProject(t.root / L"repo/harbour/theme");
    CHECK(itsTheme.kind == alc::ProjectKind::Plugin && itsTheme.root == t.root / L"repo/harbour");
    // Nothing up to the repository's root: the folder it was run in, and no higher.
    t.File(L"component.alc", "<meta/>");  // above the repository, not found through it
    const alc::Project none = alc::FindProject(t.root / L"repo/notes");
    CHECK(none.kind == alc::ProjectKind::None && none.root == t.root / L"repo/notes");
}

TEST(AlcKeepsItsWorkFolderAndTheGitignoreLineOnce) {
    Tree t;
    const fs::path dev = alc::WorkFolder(t.root, L"dev");
    CHECK(dev == t.root / L".alc" / L"dev" && fs::is_directory(dev));
    CHECK(fs::exists(t.root / L".alc" / L"README.txt"));

    // None yet: made with the one line.
    CHECK(alc::IgnoreWorkFolder(t.root));
    CHECK(Read(t.root / L".gitignore") == ".alc/\r\n");
    CHECK(alc::IgnoreWorkFolder(t.root));
    CHECK(Read(t.root / L".gitignore") == ".alc/\r\n");
    // One of the author's: added at the end, in its line endings, after a last line without one.
    t.File(L"other/.gitignore", "node_modules/\n*.log");
    CHECK(alc::IgnoreWorkFolder(t.root / L"other"));
    CHECK(Read(t.root / L"other/.gitignore") == "node_modules/\n*.log\n.alc/\n");
    // Said already, another way: left as it is.
    t.File(L"third/.gitignore", "/.alc\r\nbuild/\r\n");
    CHECK(alc::IgnoreWorkFolder(t.root / L"third"));
    CHECK(Read(t.root / L"third/.gitignore") == "/.alc\r\nbuild/\r\n");
}

TEST(AlcWritesCommandLinesThatComeBackAsGiven) {
    const std::vector<std::wstring> given = {L"check", L"C:\\My Components\\clock", L"", L"say \"hi\"", L"C:\\path with\\trailing\\",
                                             L"back\\\\slashes\\\"quote", L"--json"};
    const std::wstring line = alc::CommandLine(L"C:\\Program Files\\AnimeLogon\\parser.exe", given);
    int count = 0;
    LPWSTR *read = CommandLineToArgvW(line.c_str(), &count);
    CHECK(read && count == (int)given.size() + 1);
    if (read && count == (int)given.size() + 1) {
        CHECK(std::wstring(read[0]) == L"C:\\Program Files\\AnimeLogon\\parser.exe");
        for (size_t i = 0; i < given.size(); ++i) CHECK(std::wstring(read[i + 1]) == given[i]);
    }
    LocalFree(read);
    CHECK(alc::Quote(L"plain") == L"plain");
}
