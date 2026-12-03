// A theme's own greeting (theme.h <greeting>) and the sounds a theme package carries for it
// (package.h greeting/<name>.<ext>): the format, the package's entries, the theme's own greeting
// coming before its scene's suggestion, the elevated helper keeping a package's sounds in the library,
// and a theme exported with the greeting it plays and imported again.
#include "check.h"

#include <windows.h>
#include <objbase.h>

#include <atomic>
#include <cmath>
#include <string>
#include <vector>

#include "animelogon/files.h"
#include "animelogon/greeting.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/scenegraph.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "commit.h"
#include "exporter.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"

using namespace animelogon;

namespace {

const std::wstring kA(64, L'a'), kB(64, L'b');
constexpr auto npos = std::string::npos;

std::string ThemeText(const std::string &format, const std::string &body) {
    return "<theme format=\"" + format + "\" name=\"T\"><wallpaper ref=\"default\" fit=\"fill\"/>" + body + "</theme>";
}

bool Parses(const std::string &text, theme::Form form, theme::Theme *out = nullptr) {
    theme::Theme t;
    std::wstring why;
    const bool ok = theme::Parse(text, form, &t, &why);
    if (out) *out = t;
    return ok;
}

std::string Sound(const std::string &ref, const std::string &more = "") { return "<sound ref=\"" + ref + "\"" + more + "/>"; }

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-greeting-package-" + RandomHex(6);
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

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

void Age(const std::wstring &path) {
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    FILETIME old{};
    old.dwHighDateTime = 0x01D00000;
    SetFileTime(h, nullptr, nullptr, &old);
    CloseHandle(h);
}

// A canonical WAV (wallpaper.h) of `seconds` whose samples are all `value`: a different value is a
// different sound.
std::vector<uint8_t> Wav(double seconds, uint8_t value) {
    std::vector<uint8_t> samples((size_t)(48000 * seconds) * 4, value);
    return CanonicalWav(samples.data(), samples.size());
}

// A package-form theme whose greeting names `refs`, at `volume`.
theme::Theme GreetingTheme(const std::vector<std::wstring> &refs, float volume = 1.0f) {
    theme::Theme t;
    t.name = L"Hello";
    t.greeting.declared = true;
    t.greeting.volume = volume;
    for (const std::wstring &ref : refs) t.greeting.sounds.push_back({ref, L""});
    return t;
}

// A staging for --commit-package of `th` (package form) with greeting\1\ .. greeting\<n>\, one for
// each of `sounds`, named "Sound <n>".
std::wstring Stage(const std::wstring &root, const theme::Theme &th, const std::vector<std::vector<uint8_t>> &sounds) {
    const std::wstring dir = ImportDir(root);
    WriteAll(dir + L"\\theme.xml", theme::Normalize(th));
    for (size_t n = 0; n < sounds.size(); ++n) {
        const std::wstring sub = dir + L"\\greeting\\" + std::to_wstring(n + 1);
        paths::CreateDirectories(sub);
        files::File f;
        f.name = L"Sound " + std::to_wstring(n + 1);
        f.seconds = 1;  // worked out again from the sound
        WriteAll(sub + L"\\sound.wav", sounds[n]);
        WriteAll(sub + L"\\file.ini", files::Serialize(f));
    }
    return dir;
}

}  // namespace

TEST(GreetingInTheThemeFormat) {
    theme::Theme t;
    const std::string a = ToUtf8(kA), b = ToUtf8(kB);
    // Installed: library files, at a volume of its own.
    CHECK(Parses(ThemeText("2", "<greeting volume=\"0.7\">" + Sound(a) + Sound(b) + "</greeting>"), theme::Form::Installed, &t));
    CHECK(t.greeting.declared && std::abs(t.greeting.volume - 0.7f) < 1e-6 && t.greeting.sounds.size() == 2 &&
          t.greeting.sounds[0].ref == kA && t.greeting.sounds[1].ref == kB && t.greeting.sounds[0].name.empty());
    // In a package: its files, each with what it is shown as once imported.
    CHECK(Parses(ThemeText("2", "<greeting>" + Sound("greeting/morning.wav", " name=\"早上好.wav\"") + Sound("greeting/2.flac") +
                                    "</greeting>"),
                 theme::Form::Package, &t));
    CHECK(t.greeting.sounds.size() == 2 && t.greeting.sounds[0].name == L"早上好.wav" && t.greeting.volume == 1.0f);
    CHECK(theme::PackageFiles(t) == (std::vector<std::wstring>{L"greeting/morning.wav", L"greeting/2.flac"}));
    for (const char *ref : {"greeting/a.wav", "greeting/a.mp3", "greeting/a.m4a", "greeting/a.flac", "greeting/0_x-y.wav"})
        CHECK(theme::IsPackageGreetingRef(FromUtf8(ref)));
    for (const char *ref : {"greeting/A.wav", "greeting/a.ogg", "greeting/.wav", "greeting/-a.wav", "greeting/con.wav", "greeting/a/b.wav",
                            "greetings/a.wav", "greeting/a.wav.wav2", "music.wav", "greeting/"})
        CHECK(!theme::IsPackageGreetingRef(FromUtf8(ref)));
    CHECK(!theme::IsPackageGreetingRef(L"greeting/" + std::wstring(33, L'a') + L".wav"));
    // Without one: no greeting of its own.
    CHECK(Parses(ThemeText("2", ""), theme::Form::Installed, &t) && !t.greeting.declared && t.greeting.sounds.empty());
    // Refused: in format 1, twice, empty, more than 16 sounds, a sound twice, a ref of the other form,
    // a name where the library keeps it, anything else on it or in it.
    CHECK(!Parses(ThemeText("1", "<greeting>" + Sound(a) + "</greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting>" + Sound(a) + "</greeting><greeting>" + Sound(b) + "</greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting/>"), theme::Form::Installed));
    std::string many;
    for (int n = 0; n < 17; ++n) many += Sound("greeting/" + std::to_string(n) + ".wav");
    CHECK(!Parses(ThemeText("2", "<greeting>" + many + "</greeting>"), theme::Form::Package));
    CHECK(Parses(ThemeText("2", "<greeting>" + many.substr(many.find("/>") + 2) + "</greeting>"), theme::Form::Package));
    CHECK(!Parses(ThemeText("2", "<greeting>" + Sound(a) + Sound(a) + "</greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting>" + Sound("greeting/a.wav") + "</greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting>" + Sound(a) + "</greeting>"), theme::Form::Package));
    CHECK(!Parses(ThemeText("2", "<greeting>" + Sound(a, " name=\"x\"") + "</greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting>" + Sound("greeting/a.wav", " name=\"\"") + "</greeting>"), theme::Form::Package));
    CHECK(!Parses(ThemeText("2", "<greeting>" + Sound("greeting/a.wav", " name=\"" + std::string(129, 'x') + "\"") + "</greeting>"),
                  theme::Form::Package));
    CHECK(Parses(ThemeText("2", "<greeting>" + Sound("greeting/a.wav", " name=\"" + std::string(128, 'x') + "\"") + "</greeting>"),
                 theme::Form::Package));
    CHECK(!Parses(ThemeText("2", "<greeting volume=\"1.5\">" + Sound(a) + "</greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting on=\"yes\">" + Sound(a) + "</greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting enabled=\"true\">" + Sound(a) + "</greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting>" + Sound(a, " volume=\"1\"") + "</greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting><set key=\"a\" value=\"1\"/></greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting><sound ref=\"" + a + "\"><sound ref=\"" + b + "\"/></sound></greeting>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<greeting><sound/></greeting>"), theme::Form::Installed));
    // Written as format 2, so that an AnimeLogon from before it says the theme needs a newer one; read
    // back the same.
    CHECK(Parses(ThemeText("2", "<greeting volume=\"0.25\">" + Sound("greeting/b.m4a", " name=\"Night &amp; day\"") + "</greeting>"),
                 theme::Form::Package, &t));
    const std::string text = theme::Normalize(t);
    CHECK(text.find("format=\"2\"") != npos && text.find("<greeting volume=\"0.25\">") != npos &&
          text.find("<sound ref=\"greeting/b.m4a\" name=\"Night &amp; day\"/>") != npos);
    theme::Theme back;
    CHECK(Parses(text, theme::Form::Package, &back) && back.greeting.sounds.size() == 1 && back.greeting.sounds[0].name == L"Night & day" &&
          std::abs(back.greeting.volume - 0.25f) < 1e-6);
    theme::Theme plain;
    CHECK(Parses(ThemeText("2", ""), theme::Form::Installed, &plain) && theme::Normalize(plain).find("format=\"1\"") != npos &&
          theme::Normalize(plain).find("<greeting") == npos);
    // On unless it says otherwise; a greeting the theme leaves off keeps its sounds, and says so.
    CHECK(back.greeting.on && text.find(" on=") == npos);
    CHECK(Parses(ThemeText("2", "<greeting on=\"true\">" + Sound(a) + "</greeting>"), theme::Form::Installed, &t) && t.greeting.on);
    CHECK(Parses(ThemeText("2", "<greeting on=\"false\" volume=\"0.5\">" + Sound(a) + Sound(b) + "</greeting>"), theme::Form::Installed, &t));
    CHECK(!t.greeting.on && t.greeting.sounds.size() == 2 && std::abs(t.greeting.volume - 0.5f) < 1e-6);
    CHECK(theme::Normalize(t).find("<greeting on=\"false\" volume=\"0.5\">") != npos);
    CHECK(!Parses(ThemeText("2", "<greeting on=\"false\"/>"), theme::Form::Installed));
}

TEST(GreetingRefsBetweenPackageAndLibrary) {
    theme::Theme t;
    std::wstring why;
    CHECK(Parses(ThemeText("2", "<greeting volume=\"0.5\">" + Sound("greeting/a.wav", " name=\"A\"") + Sound("greeting/b.mp3") +
                                    Sound("greeting/c.flac") + "</greeting>"),
                 theme::Form::Package, &t));
    // Each file needs the library file it was kept as.
    theme::Theme in = t;
    CHECK(!theme::ToInstalled(&in, L"", {}, &why));
    CHECK(!theme::ToInstalled(&in, L"", {}, &why, L"", {{L"greeting/a.wav", kA}, {L"greeting/b.mp3", kB}}));
    CHECK(!theme::ToInstalled(&in, L"", {}, &why, L"", {{L"greeting/a.wav", kA}, {L"greeting/b.mp3", kB}, {L"greeting/c.flac", L"x"}}));
    CHECK(in.greeting.sounds[0].ref == L"greeting/a.wav");
    // Two files of one sound are one library file, played as one sound; the names stay with the library.
    CHECK(theme::ToInstalled(&in, L"", {}, &why, L"", {{L"greeting/a.wav", kA}, {L"greeting/b.mp3", kB}, {L"greeting/c.flac", kA}}));
    CHECK(in.greeting.sounds.size() == 2 && in.greeting.sounds[0].ref == kA && in.greeting.sounds[1].ref == kB &&
          in.greeting.sounds[0].name.empty() && std::abs(in.greeting.volume - 0.5f) < 1e-6);
    CHECK(Parses(theme::Normalize(in), theme::Form::Installed));
    // An installed theme is exported with its greeting written afresh, never with library ids in it.
    theme::Theme out = in;
    CHECK(!theme::ToPackage(&out, L"", {}, &why));
    CHECK(theme::ToPackage(&t, L"", {}, &why) && t.greeting.sounds[0].ref == L"greeting/a.wav");
}

TEST(GreetingOfTheThemeComesBeforeItsScenes) {
    scenegraph::Document d;
    std::wstring why;
    CHECK(scenegraph::Parse("<scene format=\"2\" name=\"s\"><assets><sound id=\"hello\" file=\"voice/hello.wav\"/></assets>"
                            "<greeting sounds=\"hello\" volume=\"0.8\"/><fill/></scene>",
                            scenegraph::Mode::Package, &d, &why));
    auto files = [](const std::wstring &id, files::File *f) {
        if (id != kA) return false;
        f->id = id;
        f->name = L"Morning.wav";
        f->seconds = 2;
        f->path = L"C:\\lib\\files\\" + id + L".wav";
        return true;
    };
    theme::Greeting own;
    own.declared = true;
    own.volume = 0.5f;
    own.sounds = {{kA, L""}};
    // The theme's own over the scene's suggestion, the scene's sounds still offered.
    greeting::Greeting g = greeting::Resolve(&d, L"C:\\lib\\wallpapers\\x", nullptr, files, &own);
    CHECK(g.Plays() && g.ownOn && std::abs(g.ownVolume - 0.5f) < 1e-6 && g.ownSounds == std::vector<std::wstring>{kA});
    CHECK(g.sounds.size() == 1 && g.sounds[0].label == L"Morning.wav" && !g.sounds[0].scene && g.offered.size() == 1);
    // Without one, the scene's suggestion; with no scene either, nothing.
    theme::Greeting none;
    CHECK(greeting::Resolve(&d, L"", nullptr, files, &none).ownSounds == std::vector<std::wstring>{L"hello"});
    CHECK(greeting::Resolve(nullptr, L"", nullptr, files, &own).Plays());
    CHECK(!greeting::Resolve(nullptr, L"", nullptr, files, &none).ownOn);
    // One the theme leaves off has its sounds there for the person to turn on.
    theme::Greeting off = own;
    off.on = false;
    g = greeting::Resolve(&d, L"", nullptr, files, &off);
    CHECK(!g.on && !g.ownOn && !g.Plays() && g.sounds.size() == 1 && g.ownSounds == std::vector<std::wstring>{kA});
    ThemeOverrides turned;
    turned.greeting = true;
    CHECK(greeting::Resolve(&d, L"", &turned, files, &off).Plays());
    // The person's choices over the theme's.
    ThemeOverrides o;
    o.greeting = false;
    CHECK(!greeting::Resolve(nullptr, L"", &o, files, &own).Plays());
    o = ThemeOverrides{};
    o.greetingSounds = std::vector<std::wstring>{L"hello"};
    o.greetingVolume = 0.2f;
    g = greeting::Resolve(&d, L"C:\\lib\\wallpapers\\x", &o, files, &own);
    CHECK(g.Plays() && g.sounds.size() == 1 && g.sounds[0].scene && std::abs(g.volume - 0.2f) < 1e-6);
}

TEST(GreetingPackageEntries) {
    package::Kind k = package::Kind::Theme;
    for (const char *name : {"greeting/a.wav", "greeting/a.mp3", "greeting/hello-1.m4a", "greeting/x_2.flac"})
        CHECK(package::Classify(name, &k) && k == package::Kind::Greeting);
    for (const char *name : {"greeting/a.ogg", "greeting/A.wav", "greeting/a/b.wav", "greeting.wav"}) CHECK(!package::Classify(name, &k) || k != package::Kind::Greeting);
    const std::string xml = theme::Normalize(GreetingTheme({L"greeting/a.wav", L"greeting/b.mp3"}));
    std::vector<package::Item> items{{"greeting/b.mp3", L"", std::vector<uint8_t>(64, 2)},
                                     {"theme.xml", L"", std::vector<uint8_t>(xml.begin(), xml.end())},
                                     {"greeting/a.wav", L"", std::vector<uint8_t>(64, 1)}};
    std::vector<uint8_t> zip;
    std::wstring why;
    CHECK(package::WriteToMemory(items, &zip, &why));
    package::Reader reader;
    CHECK(reader.OpenBytes(zip, &why) && reader.Greetings().size() == 2 && reader.Entries().front().name == "theme.xml" &&
          reader.Entries().back().kind == package::Kind::Greeting);
    // At most 16, each at most 32 MB.
    for (int n = 0; n < 15; ++n) items.push_back({"greeting/" + std::to_string(n) + ".wav", L"", std::vector<uint8_t>(8, 3)});
    std::vector<uint8_t> many;
    const bool written = package::WriteToMemory(items, &many, &why);
    package::Reader again;
    CHECK(!written || !again.OpenBytes(many, &why));
    std::vector<uint8_t> large;
    const bool big = package::WriteToMemory({{"theme.xml", L"", std::vector<uint8_t>(xml.begin(), xml.end())},
                                             {"greeting/a.wav", L"", std::vector<uint8_t>(package::kMaxGreetingBytes + 1, 0)}},
                                            &large, &why);
    package::Reader huge;
    CHECK(!big || !huge.OpenBytes(large, &why));
}

TEST(GreetingCommitKeepsAPackagesSoundsInTheLibrary) {
    const std::wstring root = ScratchDir();
    scratch::PlainTarget t(root + L"\\store");
    const std::vector<uint8_t> one = Wav(1, 3), two = Wav(0.5, 9);
    const std::wstring idOne = Sha256Of(one.data(), one.size()), idTwo = Sha256Of(two.data(), two.size());
    const theme::Theme th = GreetingTheme({L"greeting/1.wav", L"greeting/2.wav"}, 0.6f);

    store::PackageResult r;
    CHECK(store::CommitPackage(t, Stage(root, th, {one, two}), &r) == commit::kOk);
    const std::wstring firstTheme = r.themeId;
    theme::Theme back;
    CHECK(Parses(scratch::ReadText(store::In(t, ThemeFilePath(r.themeId)), theme::kMaxBytes), theme::Form::Installed, &back));
    CHECK(back.greeting.declared && std::abs(back.greeting.volume - 0.6f) < 1e-6 && back.greeting.sounds.size() == 2 &&
          back.greeting.sounds[0].ref == idOne && back.greeting.sounds[1].ref == idTwo);
    CHECK(ReadAll(store::In(t, files::SoundPath(idOne))) == one && ReadAll(store::In(t, files::SoundPath(idTwo))) == two);
    files::File f;
    CHECK(files::Parse(scratch::ReadText(store::In(t, files::InfoPath(idTwo)), files::kMaxInfoBytes), &f) && f.name == L"Sound 2" &&
          std::abs(f.seconds - 0.5) < 1e-6);
    CHECK(back.greeting.on);
    // One the theme leaves off is kept off, with its sounds.
    theme::Theme offTheme = th;
    offTheme.greeting.on = false;
    CHECK(store::CommitPackage(t, Stage(root, offTheme, {one, two}), &r) == commit::kOk);
    CHECK(Parses(scratch::ReadText(store::In(t, ThemeFilePath(r.themeId)), theme::kMaxBytes), theme::Form::Installed, &back) &&
          !back.greeting.on && back.greeting.sounds.size() == 2);
    CHECK(store::RemoveTheme(t, r.themeId) == commit::kOk);
    // The same sound twice is one sound.
    CHECK(store::CommitPackage(t, Stage(root, th, {one, one}), &r) == commit::kOk);
    CHECK(Parses(scratch::ReadText(store::In(t, ThemeFilePath(r.themeId)), theme::kMaxBytes), theme::Form::Installed, &back) &&
          back.greeting.sounds.size() == 1 && back.greeting.sounds[0].ref == idOne);
    const std::wstring sameTheme = r.themeId;
    // Sounds named but not staged, staged but not named, one too many, or not a sound, are refused.
    CHECK(store::CommitPackage(t, Stage(root, th, {one})) == commit::kFailed);
    CHECK(store::CommitPackage(t, Stage(root, th, {one, two, two})) == commit::kFailed);
    theme::Theme silent;
    silent.name = L"Silent";
    CHECK(store::CommitPackage(t, Stage(root, silent, {one})) == commit::kFailed);
    CHECK(store::CommitPackage(t, Stage(root, th, {one, std::vector<uint8_t>(100, 1)})) == commit::kFailed);
    // An installed theme whose greeting names a file the library does not have is refused.
    const std::wstring loose = ImportDir(root);
    theme::Theme missing = back;
    missing.name = L"Missing";
    missing.greeting.sounds = {{kB, L""}};
    WriteAll(loose + L"\\theme.xml", theme::Normalize(missing));
    CHECK(store::CommitTheme(t, L"2222222222222222", loose) == commit::kFailed);
    missing.greeting.sounds = {{idTwo, L""}};
    WriteAll(loose + L"\\theme.xml", theme::Normalize(missing));
    CHECK(store::CommitTheme(t, L"2222222222222222", loose) == commit::kOk);
    // A sound a theme's greeting names stays though settings.ini names none; once no theme does, it goes.
    for (const std::wstring &id : {idOne, idTwo}) {
        Age(store::In(t, files::SoundPath(id)));
        Age(store::In(t, files::InfoPath(id)));
    }
    CHECK(WriteAll(root + L"\\store\\settings.ini", std::string("theme = default\r\n")));
    store::RemoveUnnamedFiles(t);
    CHECK(Exists(store::In(t, files::SoundPath(idOne))) && Exists(store::In(t, files::SoundPath(idTwo))));
    CHECK(store::RemoveTheme(t, L"2222222222222222") == commit::kOk && Exists(store::In(t, files::SoundPath(idTwo))));
    CHECK(store::RemoveTheme(t, firstTheme) == commit::kOk);
    CHECK(!Exists(store::In(t, files::SoundPath(idTwo))) && Exists(store::In(t, files::SoundPath(idOne))));
    CHECK(store::RemoveTheme(t, sameTheme) == commit::kOk && !Exists(store::In(t, files::SoundPath(idOne))));
    secure::RemoveTree(root);
}

// A theme goes out with its greeting as the theme page shows it -- the theme's own, or the person's
// choice over it, on or off -- each sound as the library's WAV byte for byte, and comes back in as the
// same library files.
TEST(AThemeIsExportedWithTheGreetingItPlaysAndImportedAgain) {
    const std::wstring root = ScratchDir();
    scratch::PlainTarget t(root + L"\\store");
    scratch::ScratchStore disk(t);
    const std::vector<uint8_t> one = Wav(1, 3), two = Wav(0.5, 9);
    const std::wstring idOne = Sha256Of(one.data(), one.size()), idTwo = Sha256Of(two.data(), two.size());
    store::PackageResult r;
    CHECK(store::CommitPackage(t, Stage(root, GreetingTheme({L"greeting/1.wav", L"greeting/2.wav"}, 0.6f), {one, two}), &r) == commit::kOk);
    const std::wstring work = root + L"\\work";
    CreateDirectoryW(work.c_str(), nullptr);

    // As the theme gives it.
    Settings settings;
    std::vector<package::Item> items;
    std::wstring error;
    CHECK(exporter::Build(r.themeId, settings, disk, work, &items, &error));
    CHECK(items.size() == 3 && items[1].name == "greeting/1.wav" && items[1].file == store::In(t, files::SoundPath(idOne)) &&
          items[2].name == "greeting/2.wav" && items[2].file == store::In(t, files::SoundPath(idTwo)));
    std::string xml(items[0].bytes.begin(), items[0].bytes.end());
    CHECK(xml.find("format=\"2\"") != npos && xml.find("<greeting volume=\"0.6\">") != npos &&
          xml.find("<sound ref=\"greeting/1.wav\" name=\"Sound 1\"/>") != npos);
    // The person's choice over it: one sound, louder.
    ThemeOverrides &o = settings.themeOverrides[r.themeId];
    o.greetingSounds = std::vector<std::wstring>{idTwo};
    o.greetingVolume = 1.0f;
    CHECK(exporter::Build(r.themeId, settings, disk, work, &items, &error));
    xml.assign(items[0].bytes.begin(), items[0].bytes.end());
    CHECK(items.size() == 2 && items[1].file == store::In(t, files::SoundPath(idTwo)) && xml.find("<greeting>") != npos &&
          xml.find("name=\"Sound 2\"") != npos);
    // Turned off: its sounds all the same, and off.
    o.greeting = false;
    CHECK(exporter::Build(r.themeId, settings, disk, work, &items, &error) && items.size() == 2);
    xml.assign(items[0].bytes.begin(), items[0].bytes.end());
    CHECK(xml.find("<greeting on=\"false\">") != npos && items[1].file == store::In(t, files::SoundPath(idTwo)));
    // Left with no sound: none.
    o.greeting = true;
    o.greetingSounds = std::vector<std::wstring>{kB};
    CHECK(exporter::Build(r.themeId, settings, disk, work, &items, &error) && items.size() == 1);
    o.greeting = false;
    CHECK(exporter::Build(r.themeId, settings, disk, work, &items, &error) && items.size() == 1);
    xml.assign(items[0].bytes.begin(), items[0].bytes.end());
    CHECK(xml.find("<greeting") == npos);

    // Imported again, the same sounds are the same library files.
    o = ThemeOverrides{};
    CHECK(exporter::Build(r.themeId, settings, disk, work, &items, &error));
    const std::wstring packed = root + L"\\again.altheme";
    std::wstring why;
    CHECK(package::Write(items, packed, &why));
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (!LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        std::printf("  skipped: no Media Foundation to decode the sounds\n");
    } else {
        std::atomic<bool> cancel{false};
        const std::wstring dir = ImportDir(root);
        const staging::Result s = staging::Package(packed, dir, cancel, nullptr);
        CHECK(s.ok);
        if (!s.ok) std::wprintf(L"    %s\n", s.error.c_str());
        CHECK(ReadAll(dir + L"\\greeting\\1\\sound.wav") == one && ReadAll(dir + L"\\greeting\\2\\sound.wav") == two);
        files::File f;
        CHECK(files::Parse(scratch::ReadText(dir + L"\\greeting\\1\\file.ini", files::kMaxInfoBytes), &f) && f.name == L"Sound 1");
        store::PackageResult again;
        CHECK(store::CommitPackage(t, dir, &again) == commit::kOk && again.themeId != r.themeId);
        theme::Theme back;
        CHECK(Parses(scratch::ReadText(store::In(t, ThemeFilePath(again.themeId)), theme::kMaxBytes), theme::Form::Installed, &back));
        CHECK(back.greeting.sounds.size() == 2 && back.greeting.sounds[0].ref == idOne && back.greeting.sounds[1].ref == idTwo &&
              std::abs(back.greeting.volume - 0.6f) < 1e-6);
        // A package naming a sound it does not carry, or carrying one it does not name, is refused.
        std::vector<package::Item> fewer(items.begin(), items.end() - 1);
        CHECK(package::Write(fewer, packed, &why));
        CHECK(!staging::Package(packed, ImportDir(root), cancel, nullptr).ok);
        std::vector<package::Item> more = items;
        more.push_back({"greeting/9.wav", L"", one});
        CHECK(package::Write(more, packed, &why));
        CHECK(!staging::Package(packed, ImportDir(root), cancel, nullptr).ok);
        // A sound longer than a greeting's is refused.
        std::vector<package::Item> longer = items;
        longer[1].file.clear();
        longer[1].bytes = Wav(scenegraph::kMaxSoundSeconds + 1, 3);
        CHECK(package::Write(longer, packed, &why));
        CHECK(!staging::Package(packed, ImportDir(root), cancel, nullptr).ok);
    }
    if (com == S_OK || com == S_FALSE) CoUninitialize();
    secure::RemoveTree(root);
}
