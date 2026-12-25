// What a theme package or a component written by hand, not by AnimeLogon, runs into as it is imported
// (staging.h) and installed (store.h).
#include "check.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <functional>
#include <new>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcmanifest.h"
#include "animelogon/files.h"
#include "animelogon/i18n.h"
#include "animelogon/image.h"
#include "animelogon/log.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "commit.h"
#include "junction.h"
#include "leftimports.h"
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

namespace {

// Every byte in the files under `dir`, and how many files there are.
uint64_t Held(const std::wstring &dir, size_t *files = nullptr) {
    uint64_t total = 0;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return 0;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) total += Held(dir + L"\\" + name, files);
        else {
            total += ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            if (files) ++*files;
        }
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return total;
}

// A picture of one colour, `side` pixels each way: hundreds of bytes, and four for each pixel once decoded.
std::vector<uint8_t> Flat(int side, uint8_t shade) {
    std::vector<uint8_t> pixels((size_t)side * side * 4, shade), png;
    for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
    CHECK(image::EncodePng(side, side, pixels.data(), pixels.size(), &png, nullptr));
    return png;
}

// The archive of a component named `name` with `pictures` of them.
std::vector<uint8_t> Alcomp(const std::string &name, int pictures, int side = 256) {
    const std::string text = "<meta format=\"2\" name=\"" + name + "\"/>\n<div><span>1</span></div>\n";
    alc::Component c;
    std::wstring why;
    CHECK(alc::Parse(text, &c, &why));
    const std::vector<uint8_t> png = Flat(side, (uint8_t)name.size());
    std::vector<package::Item> items{{"component.alc", L"", Bytes(text)}, {"manifest.json", L"", Bytes(alc::PackageManifest(c, text))}};
    for (int i = 0; i < pictures; ++i) items.push_back({"assets/p" + std::to_string(i) + ".png", L"", png});
    std::vector<uint8_t> zip;
    CHECK(package::WriteToMemory(items, &zip, &why));
    return zip;
}

bool Put(const std::wstring &path, const std::vector<uint8_t> &bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
    CloseHandle(h);
    return ok;
}

// A theme package in `file` that places each of `components`, named components/<its key>.alcomp.
void Pack(const std::wstring &file, const std::vector<std::pair<std::string, std::vector<uint8_t>>> &components) {
    theme::Theme t;
    t.name = L"Many";
    t.wallpaper = L"none";
    std::vector<package::Item> items;
    for (const auto &[name, zip] : components) {
        const std::string entry = "components/" + name + ".alcomp";
        t.components.push_back({FromUtf8(name), FromUtf8(entry), true, {}});
        items.push_back({entry, L"", zip});
    }
    items.insert(items.begin(), {"theme.xml", L"", Bytes(theme::Normalize(t))});
    std::wstring why;
    CHECK(package::Write(items, file, &why));
    if (!why.empty()) std::printf("  %s\n", ToUtf8(why).c_str());
}

}  // namespace

// What a component comes to is counted as it is decoded: at its limit it is taken, and past it nothing more is written.
TEST(ComponentIsStagedNoLargerThanItMayBe) {
    CHECK(format2::Limits{}.files == 1024 && format2::Limits{}.bytes == 512ull << 20 && format2::Limits{}.package == 1ull << 30);
    const Com com;
    const Scratch s;
    const std::wstring file = s.dir + L"\\flat.alcomp", whole = s.Import();
    const std::vector<uint8_t> zip = Alcomp("Flat", 10);
    CHECK(Put(file, zip));
    CHECK(staging::Component(file, whole).ok);
    size_t files = 0;
    const uint64_t all = Held(whole, &files), one = 54 + 256 * 256 * 4;
    CHECK(files == 21 && all > 10 * one);
    format2::Limits limits;
    limits.bytes = all;
    limits.files = files - 1;  // component.alc is not among them
    CHECK(staging::Component(file, s.Import(), L"", limits).ok);

    limits.bytes = all - 1;
    std::wstring dir = s.Import();
    staging::Result r = staging::Component(file, dir, L"", limits);
    CHECK(!r.ok && r.error == i18n::Tr("component.error.decoded_size", {{L"max", L"2 MB"}}));
    CHECK(Held(dir) < limits.bytes && Held(dir) + one + zip.size() > limits.bytes);

    limits.bytes = one * 4;
    dir = s.Import();
    CHECK(!staging::Component(file, dir, L"", limits).ok);
    std::printf("  an archive of %zu bytes that decodes to %llu: %llu written before it was refused at %llu\n", zip.size(), all, Held(dir), limits.bytes);
    CHECK(Held(dir) <= limits.bytes && Held(dir) + one + zip.size() > limits.bytes);

    limits = {};
    limits.files = 7;
    dir = s.Import();
    r = staging::Component(file, dir, L"", limits);
    files = 0;
    Held(dir, &files);
    CHECK(!r.ok && r.error == i18n::Tr("component.error.decoded_files", {{L"n", L"7"}}) && files == 7);
}

// All of a package's components together have a limit too, on the side that stages them and again on the elevated one.
TEST(PackageComponentsAreHeldToATotal) {
    const Com com;
    const Scratch s;
    const std::atomic<bool> cancel{false};
    const std::wstring file = s.dir + L"\\many.altheme";
    Pack(file, {{"a", Alcomp("A", 3)}, {"b", Alcomp("Bb", 3)}, {"c", Alcomp("Ccc", 3)}});
    const std::wstring whole = s.Import();
    CHECK(staging::Package(file, whole, cancel, nullptr).ok);
    const uint64_t all = Held(whole + L"\\components"), each = Held(whole + L"\\components\\a");
    format2::Limits limits;
    limits.package = all;
    CHECK(staging::Package(file, s.Import(), cancel, nullptr, L"", limits).ok);
    const scratch::PlainTarget t(s.dir + L"\\data");
    limits.package = all - 1;
    std::wstring dir = s.Import();
    const staging::Result r = staging::Package(file, dir, cancel, nullptr, L"", limits);
    CHECK(!r.ok && r.error == i18n::Tr("package.error.decoded_size", {{L"max", L"2 MB"}}));
    CHECK(Held(dir) <= limits.package && !Exists(dir + L"\\components\\c\\component.alc") && !Exists(dir + L"\\theme.xml"));
    // Staged all the same, by a program that does not count.
    CHECK(store::CommitPackage(t, whole, nullptr, limits) == commit::kFailed && Held(t.Root()) == 0);
    limits.package = each - 1;  // the first alone
    CHECK(store::CommitPackage(t, whole, nullptr, limits) == commit::kFailed && Held(t.Root()) == 0);
    limits.package = all;
    store::PackageResult made;
    CHECK(store::CommitPackage(t, whole, &made, limits) == commit::kOk && made.components.size() == 3);
}

// Running out of memory is a failed import, with words for the person, and a failed helper; never the end of the program
// that asked.
TEST(ImportWithoutTheMemoryForItFails) {
    const auto out = []() -> staging::Result { throw std::bad_alloc(); };
    // What std::thread throws when Windows has no memory for another thread.
    const auto noThread = []() -> staging::Result { throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again)); };
    for (const std::function<staging::Result()> &work : {std::function<staging::Result()>(out), std::function<staging::Result()>(noThread)}) {
        const staging::Result r = staging::Guarded(work);
        CHECK(!r.ok && r.error == i18n::Tr("error.memory"));
    }
    CHECK(commit::Contained([]() -> int { throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again)); }) ==
          commit::kFailed);
    const staging::Result fine = staging::Guarded([] {
        staging::Result made;
        made.ok = true;
        made.name = L"Sky";
        return made;
    });
    CHECK(fine.ok && fine.name == L"Sky" && fine.error.empty());
    CHECK(commit::Contained([]() -> int { throw std::bad_alloc(); }) == commit::kFailed);
    CHECK(commit::Contained([] { return (int)commit::kBadArgs; }) == commit::kBadArgs);
}

// Stopped from the busy bar, an import goes no further than what it is at: not on to a package's next component, nor to
// a component's next picture.
TEST(ImportStoppedAtAComponentGoesNoFurther) {
    const Com com;
    const Scratch s;
    const std::wstring file = s.dir + L"\\many.altheme", one = s.dir + L"\\one.alcomp";
    // The first is read in no time; the second takes seconds.
    const std::vector<uint8_t> large = Alcomp("Bb", 24, 2048);
    Pack(file, {{"a", Alcomp("A", 1, 16)}, {"b", large}, {"c", Alcomp("Ccc", 1, 16)}});
    CHECK(Put(one, large));
    const std::wstring dir = s.Import(), alone = s.Import();
    // Sets `cancel` as soon as `path` is there.
    const auto once = [](const std::wstring &path, std::atomic<bool> &cancel, const std::atomic<bool> &done) {
        while (!Exists(path) && !done) Sleep(1);
        cancel = true;
    };
    for (const bool package : {true, false}) {
        std::atomic<bool> cancel{false}, done{false};
        std::thread stop(once, package ? dir + L"\\components\\b\\images" : alone + L"\\images", std::ref(cancel), std::ref(done));
        const staging::Result r = package ? staging::Package(file, dir, cancel, nullptr) : staging::Component(one, alone, L"", {}, &cancel);
        done = true;
        stop.join();
        CHECK(!r.ok && r.error == i18n::Tr("error.cancelled"));
    }
    CHECK(Exists(dir + L"\\components\\a\\component.alc") && !Exists(dir + L"\\components\\b\\component.alc") &&
          !Exists(dir + L"\\components\\c") && !Exists(dir + L"\\theme.xml"));
    CHECK(!Exists(alone + L"\\component.alc"));
    // Stopped before it began, nothing is staged.
    const std::atomic<bool> stopped{true};
    const std::wstring none = s.Import();
    CHECK(!staging::Package(file, none, stopped, nullptr).ok && Held(none) == 0);
}

// What an import that was cut short left goes a day later; nothing else that is there does.
TEST(ImportsCutShortAreRemovedADayLater) {
    const Scratch s;
    const std::wstring base = s.dir + L"\\import", beside = s.dir + L"\\Import2", outside = s.dir + L"\\outside";
    for (const std::wstring &dir : {base, beside, outside}) CreateDirectoryW(dir.c_str(), nullptr);
    CHECK(Put(outside + L"\\kept.txt", Bytes("kept")));
    // Last written to `hours` ago; a link itself, not what it leads to.
    const auto age = [](const std::wstring &path, int hours) {
        const HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const uint64_t then = (((uint64_t)now.dwHighDateTime << 32) | now.dwLowDateTime) - hours * 3600ull * 10'000'000;
        const FILETIME t{(DWORD)then, (DWORD)(then >> 32)};
        CHECK(h != INVALID_HANDLE_VALUE && SetFileTime(h, nullptr, nullptr, &t));
        CloseHandle(h);
    };
    const auto staged = [&](const std::wstring &dir, int hours) {
        CHECK(paths::CreateDirectories(dir + L"\\components\\a") && Put(dir + L"\\components\\a\\component.alc", Bytes("x")));
        age(dir, hours);
        return dir;
    };
    const std::wstring old = staged(base + L"\\0123456789ab", 25), there = staged(beside + L"\\abcdefabcdef", 24 * 90);
    const std::wstring fresh = staged(base + L"\\0123456789ac", 23), made = staged(base + L"\\0123456789ad", 0);
    std::vector<std::wstring> others;
    for (const wchar_t *name : {L"0123456789AB0", L"0123456789a", L"0123456789ag", L"ABCDEFABCDEF", L"0123456789af-source", L"notes"})
        others.push_back(staged(base + L"\\" + name, 48));
    const std::wstring file = base + L"\\0123456789ae", link = base + L"\\0123456789af";
    CHECK(Put(file, Bytes("x")) && MakeJunction(link, outside));
    age(file, 48);
    age(link, 48);

    std::atomic<bool> stop{true};
    CHECK(leftimports::Remove({base, beside}, stop) == 0 && Exists(old));
    stop = false;
    CHECK(leftimports::Remove({base, beside, s.dir + L"\\missing"}, stop) == 2 && !Exists(old) && !Exists(there));
    CHECK(Held(fresh) == 1 && Held(made) == 1 && Exists(file) && Exists(link) && Exists(outside + L"\\kept.txt"));
    for (const std::wstring &other : others) CHECK(Held(other) == 1);
    RemoveDirectoryW(link.c_str());
}

// The .alc files beside a component.alc are counted before they are read, not once all are held: a great many are refused
// as too many, and a few large ones once they come to too much, although component.alc names none of them.
TEST(ComponentFilesBesideItAreCountedAsTheyAreRead) {
    const Com com;
    const Scratch s;
    const std::wstring file = s.dir + L"\\plain.altheme", dir = s.Import(), log = s.dir + L"\\helper.log", before = animelogon::log::Path();
    Pack(file, {{"a", Alcomp("A", 0)}});
    CHECK(staging::Package(file, dir, std::atomic<bool>{false}, nullptr).ok);
    for (int i = 0; i < 6; ++i) CHECK(Put(dir + L"\\components\\a\\part" + std::to_wstring(i) + L".alc", std::vector<uint8_t>(1000, ' ')));
    const scratch::PlainTarget t(s.dir + L"\\data");
    // What the helper said as it refused it under `limits`.
    const auto said = [&](const format2::Limits &limits) {
        DeleteFileW(log.c_str());
        animelogon::log::Open(log);
        CHECK(store::CommitPackage(t, dir, nullptr, limits) == commit::kFailed && Held(t.Root()) == 0);
        animelogon::log::Open(before);
        std::vector<uint8_t> bytes;
        CHECK(secure::ReadFileBytes(log, &bytes, 1 << 20));
        return std::string(bytes.begin(), bytes.end());
    };
    format2::Limits limits;
    CHECK(said(limits).find("does not import it") != std::string::npos);
    limits.files = 5;
    CHECK(said(limits).find("too many files") != std::string::npos);
    limits = {};
    limits.bytes = 3000;
    CHECK(said(limits).find("the component is too large") != std::string::npos);
}
