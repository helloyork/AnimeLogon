// What a theme package or a component written by hand, not by AnimeLogon, runs into as it is imported
// (staging.h) and installed (store.h).
#include "check.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcmanifest.h"
#include "animelogon/files.h"
#include "animelogon/image.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "commit.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"

using namespace animelogon;

namespace {

// A directory of the test's own, by its long name, removed with what it holds.
struct Scratch {
    std::wstring dir;
    Scratch() {
        wchar_t temp[MAX_PATH + 1], longer[32768];
        GetTempPathW(ARRAYSIZE(temp), temp);
        const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
        dir = n && n < ARRAYSIZE(longer) ? longer : temp;
        while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
        dir += L"\\animelogon-limits-" + RandomHex(6);
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    ~Scratch() { secure::RemoveTree(dir); }
    // An import directory in the shape the elevated commands accept.
    std::wstring Import() const {
        const std::wstring made = dir + L"\\AnimeLogon\\import\\" + RandomHex(6);
        paths::CreateDirectories(made);
        return made;
    }
};

struct Com {
    const HRESULT made = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com() {
        if (SUCCEEDED(made)) CoUninitialize();
    }
};

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
std::vector<uint8_t> Bytes(const std::string &text) { return {text.begin(), text.end()}; }

}  // namespace

// What a file of the library is shown by is always a name the elevated side takes, whatever it was made from.
TEST(FileNamesAreMadeAsTheyAreRead) {
    const std::wstring long1(200, L'a'), pairs = std::wstring(127, L'a') + L"\xD83C\xDFB5";
    for (const std::wstring &text : {std::wstring(L"AC/DC"), std::wstring(L"a\\b"), std::wstring(L" / "), std::wstring(L"\x7F\n"), std::wstring(),
                                     std::wstring(L"a / "), std::wstring(L"\tRain\x01 at sea "), long1, pairs, std::wstring(127, L'a') + L" b"}) {
        files::File f, back;
        f.name = files::ShownName(text, L"sound");
        f.seconds = 1;
        CHECK(files::Parse(files::Serialize(f), &back) && back.name == f.name);
    }
    CHECK(files::ShownName(L"AC/DC", L"sound") == L"ACDC" && files::ShownName(L"/", L"sound") == L"sound");
    CHECK(files::ShownName(L" Rain at sea.wav ", L"") == L"Rain at sea.wav" && files::ShownName(pairs, L"") == std::wstring(127, L'a'));
}

// A theme may have a slash in its name, and give its sounds names with one: they are shown without it.
TEST(ThemeNamedWithASlashComesInWithItsSounds) {
    if (!LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        std::printf("  skipped: no Media Foundation to decode the sounds\n");
        return;
    }
    const Com com;
    const Scratch s;
    const std::atomic<bool> cancel{false};
    const auto wav = [](uint8_t tone) {
        std::vector<uint8_t> pcm(48000 * 4, 0);
        for (size_t i = 0; i < pcm.size(); i += 8) pcm[i] = tone;
        return CanonicalWav(pcm.data(), pcm.size());
    };
    for (const bool several : {false, true}) {
        const scratch::PlainTarget t(s.dir + (several ? L"\\second" : L"\\first"));
        theme::Theme th;
        th.name = L"AC/DC";
        th.wallpaper = L"none";
        th.music = several ? L"music/one.wav,music/two.wav" : L"music.wav";
        if (several) th.musicNames = {L"Back / Black", L"T\\N\\T"};
        th.greeting.declared = true;
        th.greeting.sounds = {{L"greeting/hello.wav", L"Hello/Goodbye"}};
        std::vector<package::Item> items{{"theme.xml", L"", Bytes(theme::Normalize(th))}, {"greeting/hello.wav", L"", wav(9)}};
        if (several) items.push_back({"music/one.wav", L"", wav(5)}), items.push_back({"music/two.wav", L"", wav(7)});
        else items.push_back({"music.wav", L"", wav(5)});
        const std::wstring file = s.dir + (several ? L"\\several.altheme" : L"\\one.altheme"), dir = s.Import();
        std::wstring why;
        CHECK(package::Write(items, file, &why));
        const staging::Result r = staging::Package(file, dir, cancel, nullptr);
        if (!r.ok) std::printf("  %s\n", ToUtf8(r.error).c_str());
        CHECK(r.ok && r.name == L"AC/DC");
        store::PackageResult made;
        CHECK(store::CommitPackage(t, dir, &made) == commit::kOk);
        CHECK(made.musicIds.size() == (several ? 2u : 1u));
        files::File f;
        if (!made.musicIds.empty())
            CHECK(files::Parse(scratch::ReadText(store::In(t, files::InfoPath(made.musicIds[0])), files::kMaxInfoBytes), &f) &&
                  f.name == (several ? L"Back  Black" : L"ACDC"));
    }
}
