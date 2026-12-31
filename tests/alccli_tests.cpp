// alc's own knowledge of an author's folders (alc/src/project.h): which folder is the project, its .alc
// work folder, the .gitignore line for it, and command lines that come back as they were given; and the
// line typed into alc dev's console (alc/src/lineedit.h); and who signed the file alc update downloads
// (alc/src/signer.h).
#include "check.h"

#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "lineedit.h"
#include "project.h"
#include "signer.h"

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

TEST(AlcConsoleTakesWordsAndTheRestOfTheLineAsTyped) {
    using V = std::vector<std::wstring>;
    auto split = [](const std::wstring &line) { return alc::SplitLine(line, alc::WordsBeforeRest(line)); };
    CHECK(split(L"  feed   get  ") == V({L"feed", L"get"}));
    CHECK(split(L"feed get weather") == V({L"feed", L"get", L"weather"}));
    // JSON and text need no quoting: past the command's words, the rest is one argument.
    CHECK(split(L"feed set weather {\"temp\": 3, \"sky\": \"clear\"}  ") == V({L"feed", L"set", L"weather", L"{\"temp\": 3, \"sky\": \"clear\"}"}));
    CHECK(split(L"call clock say  hello there ") == V({L"call", L"clock", L"say", L"hello there"}));
    CHECK(split(L"secret weather abc def") == V({L"secret", L"weather", L"abc def"}));
    CHECK(split(L"secret weather --clear") == V({L"secret", L"weather", L"--clear"}));
    CHECK(split(L"call clock refresh") == V({L"call", L"clock", L"refresh"}));
    // Quotes keep a word's spaces where every argument is a word.
    CHECK(split(L"listen \"my space\" tick --once") == V({L"listen", L"my space", L"tick", L"--once"}));
    CHECK(split(L"   ").empty());
    CHECK(alc::WordsBeforeRest(L"feed get x") == SIZE_MAX && alc::WordsBeforeRest(L"feed set x {}") == 3);
    CHECK(alc::WordsBeforeRest(L"secret m v") == 2 && alc::WordsBeforeRest(L"call a b c") == 3 && alc::WordsBeforeRest(L"shot") == SIZE_MAX);
}

TEST(AlcConsoleEditsTheLineAsTheKeysSay) {
    alc::LineEdit e;
    e.Insert(L"fed");
    e.Left();
    e.Insert(L"e");
    CHECK(e.text() == L"feed" && e.cursor() == 3);
    e.Home();
    e.Delete();
    e.End();
    e.Backspace();
    CHECK(e.text() == L"ee" && e.cursor() == 2);
    e.Clear();
    e.Insert(L"feed set weather");
    e.WordLeft();
    CHECK(e.cursor() == 9);
    e.WordLeft();
    e.WordRight();
    CHECK(e.cursor() == 8);
    e.End();
    e.DeleteWordLeft();
    CHECK(e.text() == L"feed set ");
    // A character outside the Basic Multilingual Plane is one step, and two columns.
    e.Clear();
    e.Insert(L"a\U0001F600b");
    e.Left();
    e.Left();
    CHECK(e.cursor() == 1);
    e.Delete();
    CHECK(e.text() == L"ab");
    CHECK(alc::Columns(L"ab\x4E2D\x6587\U0001F600") == 8 && alc::Columns(L"\xFF21") == 2);
    e.Clear();
    // The lines typed before, and what was being typed coming back past the newest.
    e.Insert(L"one");
    CHECK(e.Take() == L"one");
    e.Insert(L"two");
    e.Take();
    e.Insert(L"two");
    e.Take();  // the same again: kept once
    e.Insert(L"   ");
    e.Take();  // nothing: not kept
    e.Insert(L"th");
    e.Older();
    CHECK(e.text() == L"two");
    e.Older();
    CHECK(e.text() == L"one");
    e.Older();
    CHECK(e.text() == L"one");
    e.Newer();
    e.Newer();
    CHECK(e.text() == L"th" && e.cursor() == 2);
}

TEST(AlcConsoleCompletesTheCommand) {
    const std::vector<std::wstring> commands = {L"feed", L"secret", L"call", L"listen", L"unlisten", L"reload", L"shot"};
    alc::LineEdit e;
    e.Insert(L"fe");
    CHECK(e.Complete(commands) && e.text() == L"feed " && e.cursor() == 5);
    e.Clear();
    e.Insert(L"s");
    CHECK(!e.Complete(commands) && e.text() == L"s");  // secret and shot share no more than that
    e.Insert(L"h");
    CHECK(e.Complete(commands) && e.text() == L"shot ");
    // Only the first word.
    e.Clear();
    e.Insert(L"feed g");
    CHECK(!e.Complete(commands) && e.text() == L"feed g");
    // In the middle of a line that goes on, no second space.
    e.Clear();
    e.Insert(L"ca clock tick");
    e.Home();
    e.WordRight();
    CHECK(e.Complete(commands) && e.text() == L"call clock tick" && e.cursor() == 4);
}

TEST(AlcTellsWhoSignedAProgram) {
    wchar_t self[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    // The loader beside the tests carries Microsoft's signature; the tests themselves carry none.
    std::wstring why;
    const std::wstring loader = (fs::path(self).parent_path() / L"WebView2Loader.dll").wstring();
    CHECK(alc::TrustedSigner(loader, INVALID_HANDLE_VALUE, &why) == L"Microsoft Corporation");
    if (!why.empty()) std::printf("  %ls\n", why.c_str());
    HANDLE held = CreateFileW(loader.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE && alc::TrustedSigner(loader, held, &why) == L"Microsoft Corporation");
    if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
    why.clear();
    CHECK(alc::TrustedSigner(self, INVALID_HANDLE_VALUE, &why).empty() && why == L"it carries no signature");
    // The same file with a byte changed: the signature is there, and Windows does not trust it.
    Tree t;
    std::string bytes = Read(loader);
    CHECK(bytes.size() > 0x400);
    if (bytes.size() > 0x400) bytes[0x400] ^= 0x01;
    t.File(L"changed.dll", bytes);
    why.clear();
    CHECK(alc::TrustedSigner((t.root / L"changed.dll").wstring(), INVALID_HANDLE_VALUE, &why).empty() && why.find(L"not one Windows trusts") != std::wstring::npos);
}

TEST(AlcUpdateTakesOnlyAFileSignedAsItIs) {
    std::wstring why;
    // An alc built from source carries no signature and takes what its source lists.
    CHECK(alc::UpdateMayReplace(false, L"", L"", L"", L"it carries no signature", L"alc-x64.exe", &why) && why.empty());
    CHECK(alc::UpdateMayReplace(false, L"", L"", L"Somebody", L"", L"alc-x64.exe", &why));
    // A signed one takes a file signed under the same name,
    CHECK(alc::UpdateMayReplace(true, L"Nomen", L"", L"Nomen", L"", L"alc-x64.exe", &why) && why.empty());
    // not one that carries no signature, one Windows does not trust, or somebody else's;
    CHECK(!alc::UpdateMayReplace(true, L"Nomen", L"", L"", L"it carries no signature", L"alc-x64.exe", &why));
    CHECK(why == L"alc-x64.exe is not signed as this alc is: it carries no signature");
    CHECK(!alc::UpdateMayReplace(true, L"Nomen", L"", L"Somebody", L"", L"alc-arm64.exe", &why));
    CHECK(why == L"alc-arm64.exe is signed by Somebody, not by Nomen as this alc is");
    CHECK(!alc::UpdateMayReplace(true, L"Nomen", L"", L"nomen", L"", L"alc-x64.exe", &why));
    // and one whose own signer Windows cannot tell takes none.
    CHECK(!alc::UpdateMayReplace(true, L"", L"its signature is not one Windows trusts (0x800b0109)", L"Nomen", L"", L"alc-x64.exe", &why));
    CHECK(why.find(L"this alc is signed, but its signature is not one Windows trusts") == 0);
}
