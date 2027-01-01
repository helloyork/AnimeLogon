#include "check.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <shellapi.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/i18n.h"
#include "animelogon/background.h"
#include "animelogon/gpu.h"
#include "animelogon/library.h"
#include "animelogon/machine.h"
#include "animelogon/others.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "junction.h"
#include "transcode.h"

using namespace animelogon;

// What a sandboxed child says goes into a log as one line, however it is written and wherever it ends.
TEST(WhatAChildSaysStaysOnOneLine) {
    const wchar_t lines[] = L"no texture\r\n2026-12-20 overlay: signed in\x2028\x202E" L"back\x85\ttab";
    CHECK(animelogon::ChildText(lines, std::size(lines)) == L"no texture  2026-12-20 overlay: signed in  back  tab");
    const wchar_t unended[4] = {L'a', L'b', L'c', L'd'};
    CHECK(animelogon::ChildText(unended, std::size(unended)) == L"abcd");
    CHECK(animelogon::ChildText(L"", 1).empty());
}

// The service starts with an early group only from the drive Windows is on (machine.h).
TEST(ServiceGroupOnlyOnTheWindowsDrive) {
    wchar_t windows[MAX_PATH]{};
    CHECK(GetSystemWindowsDirectoryW(windows, MAX_PATH) > 0);
    const std::wstring own(1, windows[0]), other = towupper(windows[0]) == L'D' ? L"E" : L"D";
    const std::wstring lower(1, (wchar_t)towlower(windows[0]));
    CHECK(std::wstring(machine::ServiceGroup(own + L":\\Program Files\\AnimeLogon\\launcher.exe")) == L"ProfSvc_Group");
    CHECK(std::wstring(machine::ServiceGroup(lower + L":\\AnimeLogon\\launcher.exe")) == L"ProfSvc_Group");
    CHECK(std::wstring(machine::ServiceGroup(other + L":\\AnimeLogon\\launcher.exe")).empty());
    CHECK(std::wstring(machine::ServiceGroup(L"\\\\server\\share\\launcher.exe")).empty());
    CHECK(std::wstring(machine::ServiceGroup(L"")).empty());
}

// Every install gives the service these permissions: only SYSTEM and Administrators may start, stop,
// reconfigure or send it a control of its own (kServiceControlRestore among them); signed-in
// accounts may only ask how it is, as the settings app and the icon do.
TEST(OnlyAdministratorsControlTheService) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(machine::kServiceSddl, SDDL_REVISION_1, &sd, nullptr));
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    CHECK(sd && GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present && dacl);
    constexpr DWORD kAsk = SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_ENUMERATE_DEPENDENTS | SERVICE_INTERROGATE | READ_CONTROL;
    int admins = 0, asking = 0, other = 0;
    for (DWORD i = 0; dacl && i < dacl->AceCount; ++i) {
        ACCESS_ALLOWED_ACE *ace = nullptr;
        if (!GetAce(dacl, i, reinterpret_cast<void **>(&ace)) || ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) {
            ++other;
            continue;
        }
        const PSID sid = &ace->SidStart;
        if (IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid)) {
            CHECK(ace->Mask == SERVICE_ALL_ACCESS);
            ++admins;
        } else if (IsWellKnownSid(sid, WinInteractiveSid) || IsWellKnownSid(sid, WinAuthenticatedUserSid)) {
            CHECK(ace->Mask == kAsk);
            ++asking;
        } else {
            ++other;
        }
    }
    CHECK(admins == 2 && asking == 2 && other == 0);
    if (sd) LocalFree(sd);
}

TEST(ParseIntRejectsGarbage) {
    long long v = 0;
    CHECK(ParseInt(L" 42 ", &v) && v == 42);
    CHECK(ParseInt(L"-7", &v) && v == -7);
    CHECK(!ParseInt(L"4x", &v));
    CHECK(!ParseInt(L"", &v));
    CHECK(!ParseInt(L"99999999999999999999", &v));
}

// The settings app asks without administrator rights, whatever is installed here.
TEST(OtherLogonProgramsAreFoundWithoutRights) {
    const std::vector<others::Program> found = others::Installed();
    for (const others::Program &p : found) CHECK(!p.name.empty() && p.name.size() <= 80);
    bool anyOn = false;
    for (const others::Program &p : found) anyOn = anyOn || p.on;
    CHECK(others::AnyOn() == anyOn);
}

TEST(HashKeyIsStable) {
    CHECK(HashKey(L"") == L"cbf29ce484222325");
    CHECK(HashKey(L"\\\\?\\DISPLAY#ABC#1") == HashKey(L"\\\\?\\DISPLAY#ABC#1"));
    CHECK(HashKey(L"a") != HashKey(L"b"));
}

TEST(SettingsRoundTrip) {
    Settings s;
    s.monitorMode = MonitorMode::PerMonitor;
    s.theme = L"0123456789abcdef";
    s.screens[L"00000000000000aa"] = L"fedcba9876543210";
    s.audio.enabled = true;
    s.audio.device = L"{0.0.0.00000000}.{guid}";
    s.audio.volume = 55;
    s.audio.music.enabled = false;
    s.audio.music.volume = 30;
    s.audio.musicYields = false;
    s.componentInput = false;
    s.restartSignIn = false;
    s.signInBackgroundForAll = true;
    s.disabledPlugins = {L"00000000c0ffee01", L"00000000c0ffee02"};
    s.standaloneComponents = {L"0123456789abcdef", L"fedcba9876543210"};
    std::vector<std::wstring> problems;
    const Settings t = ParseSettings(SerializeSettings(s), &problems);
    CHECK(problems.empty());
    CHECK(t.disabledPlugins == s.disabledPlugins && Settings{}.disabledPlugins.empty());
    CHECK(t.standaloneComponents == s.standaloneComponents && Settings{}.standaloneComponents.empty());
    // Only imported components' ids, each once.
    CHECK(ParseSettings(L"standalone_components = 0123456789abcdef,default,clock,0123456789abcdef\r\n", &problems).standaloneComponents ==
          std::vector<std::wstring>{L"0123456789abcdef"});
    problems.clear();
    // Only plugin ids, each once.
    const Settings u = ParseSettings(L"disabled_plugins = 00000000c0ffee01, nope,00000000c0ffee01\r\n", &problems);
    CHECK(u.disabledPlugins == std::vector<std::wstring>{L"00000000c0ffee01"} && !problems.empty());
    CHECK(t.monitorMode == MonitorMode::PerMonitor);
    CHECK(!t.componentInput && Settings{}.componentInput);
    // On unless it is turned off.
    CHECK(t.signInBackgroundForAll && !Settings{}.signInBackgroundForAll && !ParseSettings(L"", &problems).signInBackgroundForAll);
    CHECK(!t.restartSignIn && Settings{}.restartSignIn && ParseSettings(L"", &problems).restartSignIn);
    CHECK(t.theme == s.theme);
    CHECK(t.screens.size() == 1 && t.screens.at(L"00000000000000aa") == L"fedcba9876543210");
    CHECK(t.audio.enabled && t.audio.device == s.audio.device && t.audio.volume == 55);
    CHECK(!t.audio.music.enabled && t.audio.music.volume == 30);
    CHECK(!t.audio.musicYields);
}

TEST(SettingsDefaultsAreConservative) {
    const Settings s = ParseSettings(L"");
    CHECK(!s.audio.enabled);
    // The video's sound gives way to other sound unless told otherwise.
    CHECK(s.audio.musicYields);
    CHECK(s.monitorMode == MonitorMode::Duplicate);
    CHECK(s.theme == L"default" && s.screens.empty());
}

TEST(SettingsRejectBadValues) {
    std::vector<std::wstring> problems;
    const Settings s =
        ParseSettings(L"theme = default\naudio = maybe\nvideo = ../../x\naudio_volume = 400\nscreen.zz = 1\nfoo = 1\n", &problems);
    CHECK(problems.size() == 5);
    CHECK(!s.audio.enabled);
    CHECK(s.audio.volume == 80);
    CHECK(s.screens.empty());
}

// The sign-in background must be byte-identical across versions; see background.h.
TEST(BackgroundBytesNeverChange) {
    const std::vector<uint8_t> a = background::Render();
    const std::vector<uint8_t> b = background::Render();
    CHECK(a == b);
    std::wstring bytes(a.begin(), a.end());
    const std::wstring hash = HashKey(bytes);
    if (hash != L"217c6c415a1511ef") std::printf("  background hash %ls, %zu bytes\n", hash.c_str(), a.size());
    CHECK(hash == L"217c6c415a1511ef");
}

TEST(PlainAbsolutePaths) {
    CHECK(paths::IsPlainAbsolute(L"C:\\"));
    CHECK(paths::IsPlainAbsolute(L"C:\\Users\\a\\AppData\\Local\\AnimeLogon\\import\\0123456789ab"));
    CHECK(!paths::IsPlainAbsolute(L""));
    CHECK(!paths::IsPlainAbsolute(L"relative\\path"));
    CHECK(!paths::IsPlainAbsolute(L"C:relative"));
    CHECK(!paths::IsPlainAbsolute(L"C:\\a\\..\\b"));
    CHECK(!paths::IsPlainAbsolute(L"C:\\a\\.\\b"));
    CHECK(!paths::IsPlainAbsolute(L"C:\\a\\\\b"));
    CHECK(!paths::IsPlainAbsolute(L"C:\\a\\"));
    CHECK(!paths::IsPlainAbsolute(L"C:\\a/b"));
    CHECK(!paths::IsPlainAbsolute(L"C:\\a\\b:stream"));
    CHECK(!paths::IsPlainAbsolute(L"C:\\a\\b."));
    CHECK(!paths::IsPlainAbsolute(L"C:\\a\\b "));
    CHECK(!paths::IsPlainAbsolute(L"\\\\?\\C:\\a"));
    CHECK(!paths::IsPlainAbsolute(L"\\\\server\\share\\a"));
}

TEST(PathsWithin) {
    const std::wstring root = L"C:\\ProgramData\\AnimeLogon";
    CHECK(paths::IsWithin(root, root));
    CHECK(paths::IsWithin(L"C:\\ProgramData\\AnimeLogon\\videos\\x", root));
    CHECK(paths::IsWithin(L"c:\\programdata\\animelogon\\LOGS", root));
    CHECK(!paths::IsWithin(L"C:\\ProgramData\\AnimeLogonX", root));
    CHECK(!paths::IsWithin(L"C:\\ProgramData", root));
    CHECK(!paths::IsWithin(L"C:\\ProgramData\\AnimeLogon\\..\\Other", root));
    CHECK(paths::IsWithin(L"C:\\Program Files\\AnimeLogon", L"C:\\Program Files"));
    CHECK(paths::IsWithin(L"D:\\x", L"D:\\"));
    CHECK(!paths::IsWithin(L"D:\\x", L"C:\\"));
}

namespace {

std::vector<uint8_t> Wav(uint32_t dataBytes) {
    std::vector<uint8_t> w(kWavHeaderBytes + dataBytes, 0);
    auto put32 = [&](size_t at, uint32_t v) { std::memcpy(w.data() + at, &v, 4); };
    auto put16 = [&](size_t at, uint16_t v) { std::memcpy(w.data() + at, &v, 2); };
    std::memcpy(w.data(), "RIFF", 4);
    put32(4, 36 + dataBytes);
    std::memcpy(w.data() + 8, "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);
    put16(22, 2);
    put32(24, 48000);
    put32(28, 192000);
    put16(32, 4);
    put16(34, 16);
    std::memcpy(w.data() + 36, "data", 4);
    put32(40, dataBytes);
    return w;
}

}  // namespace

TEST(CanonicalWav) {
    const std::vector<uint8_t> good = Wav(400);
    CHECK(IsCanonicalWav(good.data(), good.size(), good.size()));
    CHECK(!IsCanonicalWav(good.data(), good.size(), good.size() + 4));  // trailing bytes
    CHECK(!IsCanonicalWav(good.data(), 43, good.size()));
    const std::vector<uint8_t> empty = Wav(0);
    CHECK(!IsCanonicalWav(empty.data(), empty.size(), empty.size()));
    const std::vector<uint8_t> odd = Wav(402);
    CHECK(!IsCanonicalWav(odd.data(), odd.size(), odd.size()));
    std::vector<uint8_t> mono = Wav(400);
    mono[22] = 1;
    CHECK(!IsCanonicalWav(mono.data(), mono.size(), mono.size()));
    std::vector<uint8_t> rate = Wav(400);
    rate[24] = 0x44;  // 44100 would be 0xAC44
    CHECK(!IsCanonicalWav(rate.data(), rate.size(), rate.size()));
    std::vector<uint8_t> riff = Wav(400);
    riff[4] ^= 1;
    CHECK(!IsCanonicalWav(riff.data(), riff.size(), riff.size()));
}

TEST(Mp4Head) {
    const uint8_t mp4[12] = {0, 0, 0, 0x18, 'f', 't', 'y', 'p', 'm', 'p', '4', '2'};
    CHECK(LooksLikeMp4(mp4, sizeof(mp4)));
    CHECK(!LooksLikeMp4(mp4, 8));
    const uint8_t other[12] = {0, 0, 0, 0x18, 'm', 'o', 'o', 'v', 0, 0, 0, 0};
    CHECK(!LooksLikeMp4(other, sizeof(other)));
}

namespace {

// A fresh directory under %TEMP%, in its long form so final paths compare equal.
std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-test-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

bool WriteSmall(const std::wstring &path, const char *text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, text, (DWORD)std::strlen(text), &wrote, nullptr) != FALSE;
    CloseHandle(h);
    return ok;
}

}  // namespace

TEST(OpenPlainFileRefusesLinks) {
    const std::wstring dir = ScratchDir();
    const std::wstring file = dir + L"\\a.txt";
    CHECK(WriteSmall(file, "hello"));
    std::wstring why;
    HANDLE h = secure::OpenPlainFile(file, &why);
    CHECK(h != INVALID_HANDLE_VALUE);
    std::vector<uint8_t> bytes;
    CHECK(h != INVALID_HANDLE_VALUE && secure::ReadHandleBytes(h, &bytes, 64) && bytes.size() == 5);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);

    // A second name for the same file.
    const std::wstring link = dir + L"\\b.txt";
    CHECK(CreateHardLinkW(link.c_str(), file.c_str(), nullptr));
    h = secure::OpenPlainFile(file, &why);
    CHECK(h == INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);

    h = secure::OpenPlainFile(dir + L"\\sub\\..\\a.txt", &why);
    CHECK(h == INVALID_HANDLE_VALUE);
    h = secure::OpenPlainFile(dir, &why);
    CHECK(h == INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);

    CHECK(secure::RemoveTree(dir) == ERROR_SUCCESS);
    CHECK(GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES);
}

TEST(RemoveTreeRemovesNested) {
    const std::wstring dir = ScratchDir();
    CHECK(CreateDirectoryW((dir + L"\\a").c_str(), nullptr));
    CHECK(CreateDirectoryW((dir + L"\\a\\b").c_str(), nullptr));
    CHECK(WriteSmall(dir + L"\\a\\b\\c.txt", "x"));
    CHECK(WriteSmall(dir + L"\\d.txt", "y"));
    SetFileAttributesW((dir + L"\\d.txt").c_str(), FILE_ATTRIBUTE_READONLY);
    CHECK(secure::RemoveTree(dir) == ERROR_SUCCESS);
    CHECK(GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(secure::RemoveTree(dir) == ERROR_SUCCESS);  // already gone
}

// A junction or a symbolic link in a tree goes as the link, at any depth; what it leads to stays.
// So does a tree that is itself a link. Junctions need no privilege; symbolic links are made where
// the account may (Developer Mode, or elevated).
TEST(RemoveTreeDeletesLinksNotWhatTheyLeadTo) {
    const std::wstring box = ScratchDir();
    const std::wstring tree = box + L"\\tree", outside = box + L"\\outside", canary = outside + L"\\canary.txt";
    CHECK(CreateDirectoryW(tree.c_str(), nullptr) && CreateDirectoryW(outside.c_str(), nullptr));
    CHECK(CreateDirectoryW((outside + L"\\inner").c_str(), nullptr) && WriteSmall(outside + L"\\inner\\deep.txt", "deep"));
    CHECK(WriteSmall(canary, "still here"));
    CHECK(CreateDirectoryW((tree + L"\\a").c_str(), nullptr) && CreateDirectoryW((tree + L"\\a\\b").c_str(), nullptr));
    CHECK(WriteSmall(tree + L"\\a\\b\\c.txt", "x"));
    CHECK(WriteSmall(tree + L"\\top.txt", "y"));
    SetFileAttributesW((tree + L"\\top.txt").c_str(), FILE_ATTRIBUTE_READONLY);
    CHECK(MakeJunction(tree + L"\\junction", outside));
    CHECK(MakeJunction(tree + L"\\a\\b\\deeper", outside));
    const bool fileLink = CreateSymbolicLinkW((tree + L"\\a\\file-link").c_str(), canary.c_str(),
                                              SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
    const bool dirLink = CreateSymbolicLinkW((tree + L"\\a\\dir-link").c_str(), outside.c_str(),
                                             SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
    CHECK(secure::RemoveTree(tree) == ERROR_SUCCESS);
    CHECK(GetFileAttributesW(tree.c_str()) == INVALID_FILE_ATTRIBUTES);
    std::vector<uint8_t> bytes;
    CHECK(secure::ReadFileBytes(canary, &bytes, 64) && std::string(bytes.begin(), bytes.end()) == "still here");
    CHECK(GetFileAttributesW((outside + L"\\inner\\deep.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    if (!fileLink || !dirLink) std::printf("  (symbolic links not made here: the junctions stood in)\n");
    // A tree that is a junction itself: the junction goes, nothing in what it leads to.
    CHECK(MakeJunction(box + L"\\top", outside));
    CHECK(secure::RemoveTree(box + L"\\top") == ERROR_SUCCESS);
    CHECK(GetFileAttributesW((box + L"\\top").c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(GetFileAttributesW(canary.c_str()) != INVALID_FILE_ATTRIBUTES);
    CHECK(GetFileAttributesW((outside + L"\\inner\\deep.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    CHECK(secure::RemoveTree(box) == ERROR_SUCCESS);
    CHECK(GetFileAttributesW(box.c_str()) == INVALID_FILE_ATTRIBUTES);
}

namespace {

bool SameFile(HANDLE a, HANDLE b) {
    FILE_ID_INFO x{}, y{};
    return GetFileInformationByHandleEx(a, FileIdInfo, &x, sizeof(x)) && GetFileInformationByHandleEx(b, FileIdInfo, &y, sizeof(y)) &&
           x.VolumeSerialNumber == y.VolumeSerialNumber && !std::memcmp(&x.FileId, &y.FileId, sizeof(x.FileId));
}

HANDLE OpenDirectory(const std::wstring &dir) {
    return CreateFileW(dir.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
}

std::wstring DaclText(const std::wstring &file) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(file.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, nullptr, &sd) != ERROR_SUCCESS)
        return L"?";
    wchar_t *text = nullptr;
    std::wstring out = L"?";
    if (ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr) && text) {
        out = text;
        LocalFree(text);
    }
    LocalFree(sd);
    return out;
}

}  // namespace

// A directory somebody else made, or may change, is never reused: whoever made it may hold a handle
// with WRITE_DAC or DELETE that a new owner and DACL would not take away. It is set aside and deleted
// -- a link in it not followed -- and a new one made that administrators hold. One they hold already
// is kept with what is in it. Elevated only (a CI runner): making an administrators' directory takes it.
TEST(SecureDirectoryDoesNotReuseADirectorySomebodyElseMade) {
    if (!machine::IsElevated()) return;
    const std::wstring box = ScratchDir(), dir = box + L"\\held", outside = box + L"\\outside";
    CHECK(CreateDirectoryW(outside.c_str(), nullptr) && WriteSmall(outside + L"\\canary.txt", "still here"));
    PSECURITY_DESCRIPTOR open = nullptr;
    CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;WD)", SDDL_REVISION_1, &open, nullptr));
    SECURITY_ATTRIBUTES sa{sizeof(sa), open, FALSE};
    CHECK(CreateDirectoryW(dir.c_str(), &sa));
    LocalFree(open);
    CHECK(WriteSmall(dir + L"\\planted.txt", "planted") && MakeJunction(dir + L"\\junction", outside));
    // A handle somebody opened on it before.
    HANDLE before = OpenDirectory(dir);
    CHECK(before != INVALID_HANDLE_VALUE);
    CHECK(secure::SecureDirectory(dir) == ERROR_SUCCESS);
    HANDLE after = OpenDirectory(dir);
    CHECK(after != INVALID_HANDLE_VALUE && !SameFile(before, after));
    CHECK(GetFileAttributesW((dir + L"\\planted.txt").c_str()) == INVALID_FILE_ATTRIBUTES);
    std::wstring why;
    CHECK(secure::IsTrustedDirectory(dir, &why));
    // Nothing set aside is left beside it, and what the junction in it led to is untouched.
    WIN32_FIND_DATAW f;
    HANDLE find = FindFirstFileW((box + L"\\held.*.old").c_str(), &f);
    CHECK(find == INVALID_HANDLE_VALUE);
    if (find != INVALID_HANDLE_VALUE) FindClose(find);
    CHECK(GetFileAttributesW((outside + L"\\canary.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    // Held by administrators now: kept as it is, with what is in it.
    CHECK(WriteSmall(dir + L"\\kept.txt", "kept"));
    CHECK(secure::SecureDirectory(dir) == ERROR_SUCCESS);
    HANDLE again = OpenDirectory(dir);
    CHECK(again != INVALID_HANDLE_VALUE && SameFile(after, again));
    CHECK(GetFileAttributesW((dir + L"\\kept.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    for (HANDLE h : {before, after, again})
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    CHECK(secure::RemoveTree(box) == ERROR_SUCCESS);
}

// What SecureDirectory set aside and could not delete then, because a program in it was running, is deleted
// the next time: only names exactly as it makes them, "<name>.<12 hex digits>.old" beside the directory,
// and a link among them as a link. The second half, which makes administrators' directories, runs
// elevated only (a CI runner).
TEST(WhatWasSetAsideIsDeletedTheNextTime) {
    const std::wstring box = ScratchDir(), dir = box + L"\\held", outside = box + L"\\outside";
    CHECK(CreateDirectoryW(outside.c_str(), nullptr) && WriteSmall(outside + L"\\canary.txt", "still here"));
    const std::wstring aside = box + L"\\held.0123456789ab.old", linkAside = box + L"\\held.abcdef012345.old";
    CHECK(paths::CreateDirectories(aside + L"\\inner") && WriteSmall(aside + L"\\inner\\x.txt", "x"));
    CHECK(MakeJunction(aside + L"\\junction", outside) && MakeJunction(linkAside, outside));
    const wchar_t *others[] = {L"held.ABCDEF000000.old", L"held.0123456789a.old", L"held.0123456789abc.old",
                               L"held.0123456789ab.old.txt", L"other.0123456789ab.old", L"held.0123456789ab.older", L"held.0123456789ag.old"};
    for (const wchar_t *name : others) CHECK(WriteSmall(box + L"\\" + name, "kept"));
    CHECK(secure::RemoveSetAside(dir) == ERROR_SUCCESS);
    CHECK(GetFileAttributesW(aside.c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(GetFileAttributesW(linkAside.c_str()) == INVALID_FILE_ATTRIBUTES);
    for (const wchar_t *name : others) CHECK(GetFileAttributesW((box + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES);
    std::vector<uint8_t> bytes;
    CHECK(secure::ReadFileBytes(outside + L"\\canary.txt", &bytes, 64) && std::string(bytes.begin(), bytes.end()) == "still here");
    CHECK(secure::RemoveSetAside(box + L"\\missing\\held") == ERROR_SUCCESS);

    if (machine::IsElevated()) {
        // How many directories beside `dir` are named as set aside.
        auto setAside = [&] {
            int n = 0;
            WIN32_FIND_DATAW f;
            HANDLE find = FindFirstFileW((dir + L".*.old").c_str(), &f);
            if (find == INVALID_HANDLE_VALUE) return 0;
            do {
                const std::wstring name = f.cFileName;
                n += (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && name.size() == 21 &&
                     name.find_first_not_of(L"0123456789abcdef", 5) == 17;
            } while (FindNextFileW(find, &f));
            FindClose(find);
            return n;
        };
        PSECURITY_DESCRIPTOR open = nullptr;
        CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;WD)", SDDL_REVISION_1, &open, nullptr));
        SECURITY_ATTRIBUTES sa{sizeof(sa), open, FALSE};
        CHECK(CreateDirectoryW(dir.c_str(), &sa));
        LocalFree(open);
        // A program somebody runs from it, here a library mapped as an image: no handle is open in the
        // directory, so it can be renamed aside, but the mapped file cannot be deleted while it is mapped.
        // (An open handle in it would keep the directory from being renamed at all.)
        wchar_t system[MAX_PATH] = {};
        GetSystemDirectoryW(system, MAX_PATH);
        CHECK(CopyFileW((std::wstring(system) + L"\\version.dll").c_str(), (dir + L"\\running.dll").c_str(), TRUE));
        HMODULE running = LoadLibraryExW((dir + L"\\running.dll").c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        CHECK(running != nullptr);
        CHECK(secure::SecureDirectory(dir) == ERROR_SUCCESS);
        CHECK(setAside() == 1);
        std::wstring why;
        CHECK(secure::IsTrustedDirectory(dir, &why));
        if (running) FreeLibrary(running);
        // The next time, it goes; the directory, administrators' now, stays.
        CHECK(secure::SecureDirectory(dir) == ERROR_SUCCESS);
        CHECK(setAside() == 0);
        CHECK(secure::IsTrustedDirectory(dir, &why));
    }
    CHECK(secure::RemoveTree(box) == ERROR_SUCCESS);
}

// The grant that lets the settings app rewrite settings.ini changes only a plain file with one name
// that administrators own, through the handle it checked; anything else keeps its permissions.
TEST(GrantUsersWriteChangesOnlyAnAdministratorsPlainFile) {
    const std::wstring box = ScratchDir(), file = box + L"\\settings.ini", second = box + L"\\second.ini";
    CHECK(WriteSmall(file, "theme = default\n"));
    CHECK(CreateHardLinkW(second.c_str(), file.c_str(), nullptr));
    const std::wstring before = DaclText(file);
    CHECK(secure::GrantUsersWrite(file) == ERROR_ACCESS_DENIED);  // two names (and, unelevated, this account's)
    CHECK(DaclText(file) == before);
    CHECK(DeleteFileW(second.c_str()));
    if (!machine::IsElevated()) {
        CHECK(secure::GrantUsersWrite(file) == ERROR_ACCESS_DENIED);  // owned by this account, not administrators
        CHECK(DaclText(file) == before);
    } else {
        // Elevated, what this process makes is the Administrators group's.
        CHECK(secure::GrantUsersWrite(file) == ERROR_SUCCESS);
        CHECK(DaclText(file) != before && DaclText(file).find(L";;;BU)") != std::wstring::npos);
    }
    CHECK(secure::GrantUsersWrite(box) == ERROR_ACCESS_DENIED);  // a directory
    CHECK(secure::RemoveTree(box) == ERROR_SUCCESS);
}

TEST(LanguagesComeFromWindowsLocaleNames) {
    using i18n::Lang;
    Lang l = Lang::En;
    CHECK(i18n::FromLocaleName(L"zh-CN", &l) && l == Lang::ZhHans);
    CHECK(i18n::FromLocaleName(L"zh-SG", &l) && l == Lang::ZhHans);
    CHECK(i18n::FromLocaleName(L"zh-TW", &l) && l == Lang::ZhHant);
    CHECK(i18n::FromLocaleName(L"zh-HK", &l) && l == Lang::ZhHant);
    CHECK(i18n::FromLocaleName(L"zh-Hant-MO", &l) && l == Lang::ZhHant);
    CHECK(i18n::FromLocaleName(L"zh-Hans-HK", &l) && l == Lang::ZhHans);
    CHECK(i18n::FromLocaleName(L"ja-JP", &l) && l == Lang::Ja);
    CHECK(i18n::FromLocaleName(L"en-GB", &l) && l == Lang::En);
    CHECK(!i18n::FromLocaleName(L"ko-KR", &l));
    CHECK(!i18n::FromLocaleName(L"jam", &l));  // a language whose code merely starts the same
    CHECK(i18n::FromTag(L"zh-hant", &l) && l == Lang::ZhHant && !i18n::FromTag(L"zh", &l));
}

TEST(FollowingWindowsOutranksTheInstallersLanguage) {
    using i18n::Lang;
    Lang l = Lang::En;
    // The person's language wins; with none, the installer's for the machine.
    CHECK(i18n::Resolve(L"ja", L"zh-Hans", &l) && l == Lang::Ja);
    CHECK(i18n::Resolve(L"", L"zh-Hans", &l) && l == Lang::ZhHans);
    // Following Windows is a choice of its own: the installer's language no longer applies.
    CHECK(!i18n::Resolve(i18n::kFollowWindows, L"zh-Hans", &l));
    CHECK(!i18n::Resolve(L"", L"", &l));
    CHECK(!i18n::Resolve(L"nonsense", L"", &l));
    // The settings page shows the language in use as chosen, and "follow Windows" only when it is so.
    CHECK(i18n::ShownChoice(L"", L"zh-Hans") == L"zh-Hans");
    CHECK(i18n::ShownChoice(L"en", L"zh-Hans") == L"en");
    CHECK(i18n::ShownChoice(i18n::kFollowWindows, L"zh-Hans").empty());
    CHECK(i18n::ShownChoice(L"", L"").empty());
}

TEST(TheInstallersLanguageKeptByAnUninstallIsReadBack) {
    // In a sandbox, whose data folder stands in for %ProgramData%\AnimeLogon.
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring box = std::wstring(temp) + L"kept-language-" + std::to_wstring(GetCurrentProcessId());
    paths::UseSandbox(box + L"\\");
    const std::wstring file = i18n::KeptMachineChoicePath();
    CHECK(file == box + L"\\ProgramData\\AnimeLogon\\installer-language.txt");
    CHECK(i18n::KeptMachineChoice().empty());  // none kept
    paths::CreateDirectories(paths::DataDir());
    auto keep = [&](const char *text) {
        HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD wrote = 0;
        WriteFile(h, text, (DWORD)strlen(text), &wrote, nullptr);
        CloseHandle(h);
    };
    keep("ja");
    CHECK(i18n::KeptMachineChoice() == L"ja");
    keep("zh-hant\r\n");
    CHECK(i18n::KeptMachineChoice() == L"zh-Hant");
    keep("ko");
    CHECK(i18n::KeptMachineChoice().empty());  // not a language AnimeLogon has
    paths::UseSandbox(L"");
    secure::RemoveTree(box);
}

TEST(StringsFallBackToSimplifiedChineseAndFillTheirPlaces) {
    i18n::UseText(i18n::Lang::En, R"({"a": "One {n} of {total}", "esc": "q\"é\n"})",
                  u8R"({"a": "第 {n} 个", "only.zh": "仅中文", "label.面板 {n}": "面板 {n}", "label.颜色": "颜色"})");
    CHECK(i18n::Tr("a", {{L"n", L"2"}, {L"total", L"5"}}) == L"One 2 of 5");
    CHECK(i18n::Tr("esc") == L"q\"é\n");
    CHECK(i18n::Tr("only.zh") == L"仅中文");
    CHECK(i18n::Tr("not.there") == L"not.there" && !i18n::Has("not.there"));
    // A label the files carry, numbered or not; one they lack as written.
    CHECK(i18n::Label(L"面板 3") == L"面板 3" && i18n::Label(L"颜色") == L"颜色");
    CHECK(i18n::Label(L"Mine") == L"Mine");
    i18n::UseText(i18n::Lang::En, R"({"label.面板 {n}": "Panel {n}"})", "{}");
    CHECK(i18n::Label(L"面板 12") == L"Panel 12");
    CHECK(!i18n::ParseTable("[]", [](void *, std::string_view, const std::wstring &) {}, nullptr));
    CHECK(!i18n::ParseTable(R"({"a": 1})", [](void *, std::string_view, const std::wstring &) {}, nullptr));
    i18n::Use(i18n::Lang::ZhHans);
}

int main(int argc, char **argv) {
    // The transcoder's child process, which the tests start from this program (transcode.h).
    if (argc >= 2 && !std::strcmp(argv[1], "--transcode")) {
        int n = 0;
        wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &n);
        std::vector<std::wstring> args;
        for (int i = 2; wide && i < n; ++i) args.push_back(wide[i]);
        if (wide) LocalFree(wide);
        // ConversionThatCrashesIsDoneAgainOnTheProcessor: a child that dies as a driver's integer
        // division by zero would, unless it was asked to convert on the processor.
        if (GetEnvironmentVariableW(L"ANIMELOGON_TEST_CHILD_CRASHES", nullptr, 0) && (args.empty() || args.back() != L"cpu"))
            TerminateProcess(GetCurrentProcess(), 0xC0000094);
        return transcode::RunChild(args);
    }
    // --dump-background <file>: writes the PNG, for looking at it.
    if (argc == 3 && !std::strcmp(argv[1], "--dump-background")) {
        const std::vector<uint8_t> png = background::Render();
        FILE *f = std::fopen(argv[2], "wb");
        if (!f) return 1;
        std::fwrite(png.data(), 1, png.size(), f);
        std::fclose(f);
        return 0;
    }
    // The strings in the language the expectations are written in, whatever this machine shows.
    i18n::Use(i18n::Lang::ZhHans);
    return check::RunAll(argc, argv);
}

TEST(SettingsKeepHowScenesAreDrawn) {
    const Settings d = ParseSettings(L"theme = default\r\n");
    CHECK(d.render.quality == RenderQuality::Auto && d.render.fps == kRenderFps && d.render.videoMemory == 0);
    CHECK(d.render.fpsOnBattery == kRenderFpsBattery && d.render.fpsOnSaver == kFpsStill && d.render.particles == 100);
    Settings s;
    s.render = {RenderQuality::Highest, kFpsDisplay, 144, 24, 2048, 40};
    std::vector<std::wstring> problems;
    const Settings t = ParseSettings(SerializeSettings(s), &problems);
    CHECK(problems.empty());
    CHECK(t.render.quality == RenderQuality::Highest && t.render.fps == kFpsDisplay && t.render.videoMemory == 2048);
    CHECK(t.render.fpsOnBattery == 144 && t.render.fpsOnSaver == 24 && t.render.particles == 40);
    CHECK(SerializeSettings(s).find(L"render_fps = display\r\n") != std::wstring::npos);
    CHECK(SerializeSettings(Settings{}).find(L"render_fps_saver = still\r\n") != std::wstring::npos);
    // Each power state has its own cap; energy saver wins, then the battery.
    CHECK(FrameRateNow(s.render, false, false) == kFpsDisplay && FrameRateNow(s.render, true, false) == 144);
    CHECK(FrameRateNow(s.render, true, true) == 24 && FrameRateNow(s.render, false, true) == 24);
    // Values out of range or unknown keep the defaults and are reported.
    const Settings bad = ParseSettings(L"theme = default\r\nrender_quality = ultra\r\nrender_fps = 10\r\n"
                                       L"render_video_memory = 64\r\nrender_particles = 0\r\nrender_fps_battery = half\r\n"
                                       L"render_fps_saver = 241\r\n", &problems);
    CHECK(problems.size() == 6 && bad.render.quality == RenderQuality::Auto && bad.render.fps == kRenderFps);
    CHECK(bad.render.videoMemory == 0 && bad.render.particles == 100);
    CHECK(bad.render.fpsOnBattery == kRenderFpsBattery && bad.render.fpsOnSaver == kFpsStill);
}

TEST(SettingsNameTheGraphicsCardByItsIds) {
    CHECK(ParseSettings(L"theme = default\r\n").render.gpu.empty());
    CHECK(SerializeSettings(Settings{}).find(L"render_gpu = auto\r\n") != std::wstring::npos);
    std::vector<std::wstring> problems;
    const Settings t = ParseSettings(L"theme = default\r\nrender_gpu = 10DE:2C02:16F11458\r\n", &problems);
    CHECK(problems.empty() && t.render.gpu == L"10de:2c02:16f11458");
    CHECK(SerializeSettings(t).find(L"render_gpu = 10de:2c02:16f11458\r\n") != std::wstring::npos);
    CHECK(ParseSettings(L"theme = default\r\nrender_gpu = auto\r\n").render.gpu.empty());
    // A card's name, or ids of another shape, are not taken: the card stays automatic.
    const Settings bad = ParseSettings(L"theme = default\r\nrender_gpu = NVIDIA GeForce RTX 5080\r\nrender_gpu = 10de-2c02-16f11458\r\n", &problems);
    CHECK(problems.size() == 2 && bad.render.gpu.empty());
}

TEST(WindowsGraphicsSettingsForAnimeLogonAreReadFromThePersonsHive) {
    using gpu::Preference;
    // One entry's data: `name=value;` after one another, as Windows writes them.
    CHECK(gpu::ParsePreference(L"GpuPreference=2;") == Preference::HighPerformance);
    CHECK(gpu::ParsePreference(L"AutoHDREnable=2097;GpuPreference=1;") == Preference::PowerSaving);
    CHECK(gpu::ParsePreference(L"GpuPreference=2") == Preference::HighPerformance);
    CHECK(gpu::ParsePreference(L"GpuPreference=0;") == Preference::None);
    CHECK(gpu::ParsePreference(L"GpuPreference=7;") == Preference::None);
    CHECK(gpu::ParsePreference(L"AutoHDREnable=2097;") == Preference::None);
    CHECK(gpu::ParsePreference(L"XGpuPreference=2;") == Preference::None);
    for (const Preference p : {Preference::None, Preference::PowerSaving, Preference::HighPerformance}) {
        Preference q = Preference::None;
        CHECK(gpu::Parse(gpu::ToString(p), &q) && q == p);
    }
    // A card's id: PCI vendor, device and subsystem.
    DXGI_ADAPTER_DESC1 d{};
    d.VendorId = 0x10DE, d.DeviceId = 0x2C02, d.SubSysId = 0x16F11458;
    CHECK(gpu::IdOf(d) == L"10de:2c02:16f11458" && gpu::IsId(gpu::IdOf(d)));
    CHECK(!gpu::IsId(L"10de:2c02") && !gpu::IsId(L"10DE:2C02:16F11458") && !gpu::IsId(L"10de-2c02-16f11458"));

    // The entries are named by the program's full path: the lock screen's first, then the settings
    // app's; one that keeps only other settings says nothing about the card.
    const std::wstring scratch = L"Software\\AnimeLogonTests\\gpu-" + std::to_wstring(GetCurrentProcessId());
    RegDeleteTreeW(HKEY_CURRENT_USER, scratch.c_str());
    HKEY hive = nullptr, entries = nullptr;
    CHECK(RegCreateKeyExW(HKEY_CURRENT_USER, scratch.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &hive, nullptr) == ERROR_SUCCESS);
    CHECK(gpu::WindowsPreference(hive) == Preference::None);
    CHECK(RegCreateKeyExW(hive, L"Software\\Microsoft\\DirectX\\UserGpuPreferences", 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &entries, nullptr) == ERROR_SUCCESS);
    auto put = [&](const wchar_t *program, const std::wstring &data) {
        const std::wstring name = paths::ModuleDir() + program;  // ModuleDir ends with a backslash
        RegSetValueExW(entries, name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE *>(data.c_str()), (DWORD)((data.size() + 1) * sizeof(wchar_t)));
    };
    put(L"animelogon.exe", L"GpuPreference=2;");
    CHECK(gpu::WindowsPreference(hive) == Preference::HighPerformance);
    put(L"overlay.exe", L"AutoHDREnable=2097;");
    CHECK(gpu::WindowsPreference(hive) == Preference::HighPerformance);
    put(L"overlay.exe", L"GpuPreference=1;");
    CHECK(gpu::WindowsPreference(hive) == Preference::PowerSaving);
    // With the programs once on the library's drive: what was given them there counts until the ones
    // where they are now are given something.
    library::UseForTests(L"Q:\\AnimeLogon\\Library");
    const std::wstring before = L"GpuPreference=2;";
    RegSetValueExW(entries, L"Q:\\AnimeLogon\\overlay.exe", 0, REG_SZ, reinterpret_cast<const BYTE *>(before.c_str()), (DWORD)((before.size() + 1) * sizeof(wchar_t)));
    CHECK(gpu::WindowsPreference(hive) == Preference::PowerSaving);
    for (const wchar_t *program : {L"overlay.exe", L"animelogon.exe"}) RegDeleteValueW(entries, (paths::ModuleDir() + program).c_str());
    CHECK(gpu::WindowsPreference(hive) == Preference::HighPerformance);
    library::UseForTests(L"");
    CHECK(gpu::WindowsPreference(hive) == Preference::None);
    RegCloseKey(entries);
    RegCloseKey(hive);
    RegDeleteTreeW(HKEY_CURRENT_USER, scratch.c_str());
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\AnimeLogonTests");  // only once no other run's key is under it

    // A card this computer does not have is passed over for what Windows' settings ask.
    std::wstring why;
    gpu::Pick(L"ffff:ffff:ffffffff", Preference::None, &why);
    CHECK(why.find(L"is not in this computer") != std::wstring::npos);
    // Every card listed is found again by its id.
    for (const gpu::Card &c : gpu::Cards()) {
        CHECK(gpu::IsId(c.id) && !c.name.empty());
        CHECK(gpu::NameOf(gpu::Pick(c.id, Preference::None).Get()) == c.name);
    }
}

TEST(AutomaticIsTheCardTheMainDisplayIsConnectedTo) {
    const auto luid = [](DWORD low) { return LUID{low, 0}; };
    const gpu::Adapter intel{luid(0xF754), L"8086:7d67:380917aa", true}, nvidia{luid(0x1188C), L"10de:2d19:380917aa", true};
    const gpu::Adapter software{luid(0x117F4), L"1414:008c:00000000", false};
    // A notebook with its panel on the integrated graphics: that card, whichever of the two Windows lists
    // first for the program, the lock screen's having the dedicated one first.
    CHECK(gpu::ForDisplay({intel, nvidia, software}, intel.luid) == 0);
    CHECK(gpu::ForDisplay({nvidia, intel, software}, intel.luid) == 1);
    // Its main display now one connected to the dedicated card.
    CHECK(gpu::ForDisplay({intel, nvidia, software}, nvidia.luid) == 1);
    // One card: nothing to choose, also when a virtual display's driver lists it a second time.
    gpu::Adapter again = nvidia;
    again.luid = luid(0x37ADF);
    CHECK(gpu::ForDisplay({nvidia, software}, nvidia.luid) == -1);
    CHECK(gpu::ForDisplay({nvidia, again, software}, again.luid) == -1);
    // That display being the main one, beside another card: the card itself, as its id names it.
    CHECK(gpu::ForDisplay({intel, nvidia, again, software}, again.luid) == 1);
    // A display on no card (the basic display driver's, an adapter DXGI does not list), and no card at all.
    CHECK(gpu::ForDisplay({intel, nvidia, software}, software.luid) == -1);
    CHECK(gpu::ForDisplay({intel, nvidia, software}, luid(1)) == -1);
    CHECK(gpu::ForDisplay({software}, software.luid) == -1 && gpu::ForDisplay({}, luid(0)) == -1);

    // On this computer: the card automatic gives is the display's, and with one card none is named.
    LUID display = luid(7);
    const bool shown = gpu::MainDisplayAdapter(&display);
    CHECK(shown || (display.LowPart == 7 && display.HighPart == 0));
    std::wstring why;
    const auto card = gpu::Pick(L"", gpu::Preference::None, &why);
    if (card) CHECK(shown && gpu::Cards().size() > 1 && why.rfind(L"the main display's card (", 0) == 0);
    else CHECK(why.rfind(L"Windows' default card (", 0) == 0);
    if (gpu::Cards().size() < 2) CHECK(!card);
}

TEST(SettingsKeepTheComponentsFrameRatesApartFromTheWallpapers) {
    const Settings d = ParseSettings(L"theme = default\r\n");
    CHECK(d.render.componentFps == kRenderFps && d.render.componentFpsOnBattery == kRenderFpsBattery);
    CHECK(d.render.componentFpsOnSaver == kFpsStill);
    Settings s;
    s.render.fps = 15;
    s.render.componentFps = 120;
    s.render.componentFpsOnBattery = kFpsDisplay;
    s.render.componentFpsOnSaver = 24;
    std::vector<std::wstring> problems;
    const std::wstring text = SerializeSettings(s);
    const Settings t = ParseSettings(text, &problems);
    CHECK(problems.empty());
    CHECK(t.render.fps == 15 && t.render.componentFps == 120 && t.render.componentFpsOnBattery == kFpsDisplay);
    CHECK(t.render.componentFpsOnSaver == 24);
    CHECK(text.find(L"render_component_fps = 120\r\nrender_component_fps_battery = display\r\nrender_component_fps_saver = 24\r\n") !=
          std::wstring::npos);
    // Only energy saver's may pause animation: `still` on mains or the battery keeps the default.
    const Settings bad = ParseSettings(L"theme = default\r\nrender_component_fps = still\r\nrender_component_fps_battery = still\r\n"
                                       L"render_component_fps_saver = still\r\n", &problems);
    CHECK(problems.size() == 2 && bad.render.componentFps == kRenderFps && bad.render.componentFpsOnBattery == kRenderFpsBattery);
    CHECK(bad.render.componentFpsOnSaver == kFpsStill);
    int fps = 0;
    CHECK(ParseComponentFps(L"45", &fps) && fps == 45 && !ParseComponentFps(L"still", &fps) && ParseRenderFps(L"still", &fps));
}

TEST(AComponentKeepsTheCapItsPausedSays) {
    RenderSettings r;
    r.componentFps = 60;
    r.componentFpsOnBattery = 30;
    r.componentFpsOnSaver = kFpsStill;
    using alc::Paused;
    // Off energy saver every component keeps the power source's cap, whatever it says.
    for (Paused p : {Paused::None, Paused::Pause, Paused::BatteryRate}) {
        CHECK(ComponentFrameRateNow(r, false, false, p) == 60);
        CHECK(ComponentFrameRateNow(r, true, false, p) == 30);
    }
    // Energy saver pausing animation: none keeps the power source's, pause holds still,
    // use-battery-fps keeps the battery's even plugged in.
    CHECK(ComponentFrameRateNow(r, false, true, Paused::None) == 60);
    CHECK(ComponentFrameRateNow(r, true, true, Paused::None) == 30);
    CHECK(ComponentFrameRateNow(r, false, true, Paused::Pause) == kFpsStill);
    CHECK(ComponentFrameRateNow(r, true, true, Paused::Pause) == kFpsStill);
    CHECK(ComponentFrameRateNow(r, false, true, Paused::BatteryRate) == 30);
    // Energy saver with a number: every component keeps it.
    r.componentFpsOnSaver = 15;
    for (Paused p : {Paused::None, Paused::Pause, Paused::BatteryRate}) CHECK(ComponentFrameRateNow(r, false, true, p) == 15);
    // The wallpaper's caps are its own.
    r.fpsOnSaver = 24;
    CHECK(FrameRateNow(r, false, true) == 24);
}

TEST(SettingsKeepTheTrayAndTheRecentThemes) {
    const Settings d = ParseSettings(L"theme = default\r\n");
    CHECK(d.tray && d.trayRecent == kTrayRecent && d.recent.empty());
    Settings s;
    s.tray = false;
    s.trayRecent = 8;
    s.recent = {L"0123456789abcdef", L"default"};
    s.themeOrder = {L"default", L"0123456789abcdef"};
    std::vector<std::wstring> problems;
    const Settings t = ParseSettings(SerializeSettings(s), &problems);
    CHECK(problems.empty());
    CHECK(!t.tray && t.trayRecent == 8 && t.recent == s.recent && t.themeOrder == s.themeOrder);
    // What is not a theme's id is left out, the rest kept in order once; a count out of range
    // keeps the default.
    problems.clear();
    const Settings u = ParseSettings(
        L"theme = default\r\ntray_recent = 11\r\nrecent = 0123456789abcdef, ../x,default,0123456789abcdef\r\n", &problems);
    CHECK(problems.size() == 2);
    CHECK(u.trayRecent == kTrayRecent);
    CHECK(u.recent == (std::vector<std::wstring>{L"0123456789abcdef", L"default"}));
    std::wstring many = L"theme = default\r\nrecent = ";
    for (int i = 1; i <= 12; ++i) {
        wchar_t id[17];
        swprintf_s(id, L"%016x", i);
        many += (i > 1 ? L"," : L"") + std::wstring(id);
    }
    const Settings v = ParseSettings(many);
    CHECK(v.recent.size() == kRecentMax && v.recent.front() == L"0000000000000001");
    CHECK(ParseSettings(L"theme = default\r\nrecent = \r\n").recent.empty());
}
