// What the elevated helper refuses to be used for (store.h, commit.h): an entry that only says it is a
// plugin, a staged plugin archive reached through a link, removals while the data directory is not
// trusted, an import directory another account made; and the debug privilege that ending a plugin's
// programs turns on, put back afterwards (plugin.h EndProcessesIn).
#include "check.h"

#include <windows.h>

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/image.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "commit.h"
#include "h264_fixture.h"
#include "junction.h"
#include "scratch.h"
#include "store.h"

using namespace animelogon;

namespace {

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-elevated-test-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

// An import directory in the shape the elevated commands accept, under `scratch`.
std::wstring ImportDir(const std::wstring &scratch) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool Write(const std::wstring &path, const std::string &bytes) { return scratch::WriteFileBytes(path, bytes.data(), bytes.size()); }
bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) { return scratch::WriteFileBytes(path, bytes.data(), bytes.size()); }

const std::wstring kPluginId = L"0123456789abcdef";

// A plugin of `version`, packed as an .alplugin: an engine, a still picture and nothing else.
std::vector<uint8_t> PluginArchive(const std::string &version) {
    std::vector<uint8_t> bgra;
    for (int i = 0; i < 8 * 4; ++i) bgra.insert(bgra.end(), {10, 20, 30, 255});
    std::vector<uint8_t> png;
    std::wstring why;
    image::EncodePng(8, 4, bgra.data(), bgra.size(), &png, &why);
    const std::map<std::string, std::string> files = {{"engine/engine.exe", "MZ not really a program"},
                                                      {"still.png", std::string(png.begin(), png.end())},
                                                      {"thumb.png", "a thumbnail"}};
    std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<plugin id=\"" + ToUtf8(kPluginId) + "\" version=\"" + version +
                      "\" contract=\"" + std::to_string(plugin::kContract) + "\">\n";
    xml += "  <name lang=\"en\" text=\"Test\"/>\n";
    xml += "  <scene width=\"3840\" height=\"2160\" still=\"still.png\" thumb=\"thumb.png\"/>\n";
    xml += "  <engine arch=\"" + ToUtf8(plugin::Architecture()) + "\" exe=\"engine/engine.exe\"/>\n";
    xml += "  <files>\n";
    for (const auto &[path, bytes] : files)
        xml += "    <file path=\"" + path + "\" bytes=\"" + std::to_string(bytes.size()) + "\" sha256=\"" +
               ToUtf8(Sha256Of(bytes.data(), bytes.size())) + "\"/>\n";
    xml += "  </files>\n</plugin>\n";
    std::vector<package::Item> items = {{"plugin.xml", L"", std::vector<uint8_t>(xml.begin(), xml.end())}};
    for (const auto &[path, bytes] : files) items.push_back({path, L"", std::vector<uint8_t>(bytes.begin(), bytes.end())});
    std::vector<uint8_t> out;
    package::WritePluginToMemory(items, &out, &why);
    return out;
}

// An import directory holding `archive` as --commit-plugin expects it.
std::wstring StagePlugin(const std::wstring &scratch, const std::vector<uint8_t> &archive) {
    const std::wstring dir = ImportDir(scratch);
    Write(dir + L"\\plugin.alplugin", archive);
    return dir;
}

// A 1920 x 1080 video.mp4 the elevated side checks in full, made once.
const std::vector<uint8_t> &Mp4() {
    static const std::vector<uint8_t> bytes = [] {
        wchar_t temp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, temp);
        return h264fixture::VideoMp4(std::wstring(temp) + L"animelogon-video-" + RandomHex(6) + L".mp4");
    }();
    return bytes;
}

// wallpaper.ini for a 1920 x 1080 video, or for what says it is a plugin of `version` the same size.
std::string VideoIni() {
    WallpaperInfo w;
    w.kind = WallpaperKind::Video;
    w.width = 1920, w.height = 1080;
    w.frameRateNum = 30, w.frameRateDen = 1, w.durationMs = 1000;
    return ToUtf8(SerializeWallpaperInfo(w));
}
std::string PluginIni(const std::wstring &version, const std::wstring &sha256 = L"") {
    WallpaperInfo w;
    w.kind = WallpaperKind::Plugin;
    w.width = 1920, w.height = 1080;
    w.pluginVersion = version, w.pluginContract = plugin::kContract;
    w.sha256 = sha256;
    return ToUtf8(SerializeWallpaperInfo(w));
}

bool ReadInfo(const store::Target &t, const std::wstring &id, WallpaperInfo *w) {
    std::wstring why;
    return ParseWallpaperInfo(FromUtf8(scratch::ReadText(store::In(t, WallpaperInfoPath(id)), 1 << 16)), w, &why);
}

// The state of a privilege in this process's token: -1 not held, 0 held and off, 1 on.
int PrivilegeState(const wchar_t *name) {
    LUID luid{};
    HANDLE token = nullptr;
    if (!LookupPrivilegeValueW(nullptr, name, &luid) || !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return -1;
    DWORD size = 0;
    GetTokenInformation(token, TokenPrivileges, nullptr, 0, &size);
    std::vector<uint8_t> info(size);
    int state = -1;
    if (size && GetTokenInformation(token, TokenPrivileges, info.data(), size, &size)) {
        const auto *p = reinterpret_cast<const TOKEN_PRIVILEGES *>(info.data());
        for (DWORD i = 0; i < p->PrivilegeCount; ++i)
            if (p->Privileges[i].Luid.LowPart == luid.LowPart && p->Privileges[i].Luid.HighPart == luid.HighPart)
                state = (p->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) ? 1 : 0;
    }
    CloseHandle(token);
    return state;
}

bool SetPrivilege(const wchar_t *name, bool on) {
    LUID luid{};
    HANDLE token = nullptr;
    if (!LookupPrivilegeValueW(nullptr, name, &luid) || !OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) return false;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = on ? SE_PRIVILEGE_ENABLED : 0;
    const bool ok = AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(token);
    return ok;
}

}  // namespace

// --commit-wallpaper and --commit-package take the kinds they check, and a plugin only through
// --commit-plugin: a staged wallpaper.ini that says it is a plugin is refused, and nothing written,
// though the same video staged as a video is taken.
TEST(AStagedWallpaperThatSaysItIsAPluginIsRefused) {
    const std::wstring scratch = ScratchDir();
    scratch::PlainTarget t(scratch + L"\\data");
    const std::wstring squat = ImportDir(scratch);
    CHECK(Write(squat + L"\\wallpaper.ini", PluginIni(L"9.9.9")) && Write(squat + L"\\video.mp4", Mp4()));
    CHECK(store::CommitWallpaper(t, kPluginId, squat) == commit::kFailed);
    CHECK(!Exists(store::In(t, WallpaperDir(kPluginId))));
    // The same video as what it is.
    const std::wstring video = ImportDir(scratch);
    CHECK(Write(video + L"\\wallpaper.ini", VideoIni()) && Write(video + L"\\video.mp4", Mp4()));
    CHECK(store::CommitWallpaper(t, L"fedcba9876543210", video) == commit::kOk);
    WallpaperInfo w;
    CHECK(ReadInfo(t, L"fedcba9876543210", &w) && w.kind == WallpaperKind::Video);

    // In a theme package, whose theme.xml names a picture: refused, though the same package with the
    // picture staged as one is taken.
    const auto package = [&](bool squatting) {
        const std::wstring dir = ImportDir(scratch);
        theme::Theme th;
        th.name = L"Squat";
        th.author = L"Tester";
        th.wallpaper = L"wallpaper.png";
        CHECK(Write(dir + L"\\theme.xml", theme::Normalize(th)));
        CHECK(CreateDirectoryW((dir + L"\\wallpaper").c_str(), nullptr));
        if (squatting) {
            CHECK(Write(dir + L"\\wallpaper\\wallpaper.ini", PluginIni(L"9.9.9")) && Write(dir + L"\\wallpaper\\video.mp4", Mp4()));
        } else {
            WallpaperInfo picture;
            picture.kind = WallpaperKind::Image;
            picture.width = 8, picture.height = 4;
            const std::vector<uint8_t> bgra(8 * 4 * 4, 255);
            CHECK(Write(dir + L"\\wallpaper\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(picture))) &&
                  Write(dir + L"\\wallpaper\\image.bmp", bitmap::Build(8, 4, bgra.data(), bgra.size())));
        }
        return dir;
    };
    store::PackageResult r;
    CHECK(store::CommitPackage(t, package(true), &r) == commit::kFailed && r.themeId.empty());
    const auto plugins = [&] {
        size_t n = 0;
        WIN32_FIND_DATAW fd;
        const HANDLE find = FindFirstFileW((store::In(t, WallpapersDir()) + L"\\*").c_str(), &fd);
        if (find == INVALID_HANDLE_VALUE) return n;
        do {
            WallpaperInfo info;
            if (fd.cFileName[0] != L'.' && ReadInfo(t, fd.cFileName, &info) && info.kind == WallpaperKind::Plugin) ++n;
        } while (FindNextFileW(find, &fd));
        FindClose(find);
        return n;
    };
    CHECK(plugins() == 0);
    CHECK(store::CommitPackage(t, package(false), &r) == commit::kOk && !r.themeId.empty() && !r.wallpaperId.empty());
    CHECK(ReadInfo(t, r.wallpaperId, &w) && w.kind == WallpaperKind::Image && plugins() == 0);
    secure::RemoveTree(scratch);
}

// An entry under a plugin's id that only says it is a plugin -- as an earlier AnimeLogon could write
// from --commit-wallpaper -- neither keeps the plugin out as older nor passes for it installed: it is
// replaced as though there were none. A plugin that was installed is still held to its version.
TEST(APluginIsNotKeptFromItsIdByAnEntryThatOnlySaysItIsOne) {
    const std::wstring scratch = ScratchDir();
    scratch::PlainTarget t(scratch + L"\\data");
    const std::wstring dir = store::In(t, WallpaperDir(kPluginId));
    const auto squat = [&](const std::string &ini, const std::string *xml) {
        secure::RemoveTree(dir);
        CHECK(t.MakeDirectory(t.Root()) == ERROR_SUCCESS && t.MakeDirectory(store::In(t, WallpapersDir())) == ERROR_SUCCESS &&
              t.MakeDirectory(dir) == ERROR_SUCCESS);
        CHECK(t.WriteBytes(dir + L"\\video.mp4", Mp4().data(), Mp4().size()) == ERROR_SUCCESS);
        if (xml) CHECK(t.WriteBytes(dir + L"\\plugin.xml", xml->data(), xml->size()) == ERROR_SUCCESS);
        CHECK(t.WriteBytes(dir + L"\\wallpaper.ini", ini.data(), ini.size()) == ERROR_SUCCESS);
    };
    const std::vector<uint8_t> v1 = PluginArchive("1.0.0");
    store::PluginResult r;
    WallpaperInfo w;

    // A newer version claimed, with no plugin.xml at all.
    squat(PluginIni(L"9.9.9"), nullptr);
    CHECK(store::CommitPlugin(t, StagePlugin(scratch, v1), &r) == commit::kOk);
    CHECK(!r.skipped && r.version == L"1.0.0" && r.previousVersion.empty());
    CHECK(ReadInfo(t, kPluginId, &w) && w.kind == WallpaperKind::Plugin && w.pluginVersion == L"1.0.0");
    CHECK(Exists(dir + L"\\plugin.xml") && Exists(dir + L"\\engine\\engine.exe") && !Exists(dir + L"\\video.mp4"));
    const std::string real = scratch::ReadText(dir + L"\\plugin.xml", 1 << 20);
    // The plugin installed: the same version is left as it is, an older one refused.
    CHECK(store::CommitPlugin(t, StagePlugin(scratch, v1), &r) == commit::kOk && r.skipped);
    CHECK(store::CommitPlugin(t, StagePlugin(scratch, PluginArchive("0.9.0")), &r) == commit::kFailed);
    CHECK(ReadInfo(t, kPluginId, &w) && w.pluginVersion == L"1.0.0");

    // The same version claimed, with a plugin.xml that is not the one recorded.
    const std::string other = real + " ";
    squat(PluginIni(L"1.0.0", Sha256Of(real.data(), real.size())), &other);
    CHECK(store::CommitPlugin(t, StagePlugin(scratch, v1), &r) == commit::kOk && !r.skipped && r.previousVersion.empty());
    CHECK(scratch::ReadText(dir + L"\\plugin.xml", 1 << 20) == real && !Exists(dir + L"\\video.mp4"));
    // The recorded plugin.xml, but another plugin's: it names another id.
    std::string elsewhere = real;
    const size_t at = elsewhere.find(ToUtf8(kPluginId));
    CHECK(at != std::string::npos);
    if (at == std::string::npos) {
        secure::RemoveTree(scratch);
        return;
    }
    elsewhere.replace(at, kPluginId.size(), "00000000000000aa");
    squat(PluginIni(L"1.0.0", Sha256Of(elsewhere.data(), elsewhere.size())), &elsewhere);
    CHECK(store::CommitPlugin(t, StagePlugin(scratch, v1), &r) == commit::kOk && !r.skipped && r.previousVersion.empty());
    CHECK(scratch::ReadText(dir + L"\\plugin.xml", 1 << 20) == real);
    secure::RemoveTree(scratch);
}

// The elevated helper opens a staged plugin archive as it opens every staged file
// (secure::OpenPlainFile): not through a link, nor a file with a second name someone could change
// it by, and the reader takes that handle. The settings window, which opens what the person picked,
// opens one as it always did.
TEST(TheHelperOpensAStagedPluginArchiveOnlyByItsOwnName) {
    const std::wstring scratch = ScratchDir();
    scratch::PlainTarget t(scratch + L"\\data");
    store::PluginResult r;
    const std::wstring dir = StagePlugin(scratch, PluginArchive("1.0.0"));
    const std::wstring archive = dir + L"\\plugin.alplugin", second = scratch + L"\\elsewhere.alplugin";
    CHECK(CreateHardLinkW(second.c_str(), archive.c_str(), nullptr));
    CHECK(store::CommitPlugin(t, dir, &r) == commit::kFailed && !Exists(store::In(t, WallpaperDir(kPluginId))));
    plugin::Checked picked;
    std::wstring why;
    CHECK(plugin::CheckArchive(archive, &picked, &why));
    picked = {};
    CHECK(DeleteFileW(second.c_str()));
    CHECK(store::CommitPlugin(t, dir, &r) == commit::kOk && Exists(store::In(t, WallpaperDir(kPluginId)) + L"\\plugin.xml"));

    // The handle is the reader's: no one writes the file while the reader has it, and it is closed
    // with the reader -- and at once when the archive is refused.
    {
        plugin::Checked c;
        CHECK(plugin::CheckArchiveHandle(secure::OpenPlainFile(archive, &why), &c, &why));
        const HANDLE w = CreateFileW(archive.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(w == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION);
        if (w != INVALID_HANDLE_VALUE) CloseHandle(w);
    }
    CHECK(DeleteFileW(archive.c_str()));
    const std::wstring junk = dir + L"\\junk.alplugin";
    CHECK(Write(junk, std::string("not an archive")));
    {
        plugin::Checked c;
        CHECK(!plugin::CheckArchiveHandle(secure::OpenPlainFile(junk, &why), &c, &why) && !why.empty());
        CHECK(DeleteFileW(junk.c_str()));
    }
    CHECK(!plugin::CheckArchiveHandle(INVALID_HANDLE_VALUE, &picked, &why));
    secure::RemoveTree(scratch);
}

// Removing an entry and locking the Feed page wait, as committing does, for a data directory that
// may be written into (Target::Ready): refused, nothing is touched.
TEST(RemovingWaitsForADataDirectoryThatMayBeWritten) {
    struct Unready : scratch::PlainTarget {
        using scratch::PlainTarget::PlainTarget;
        bool Ready(std::wstring *why) const override {
            if (why) *why = L"is not trusted";
            return false;
        }
    };
    const std::wstring scratch = ScratchDir();
    Unready t(scratch + L"\\data");
    const std::wstring wallpaper = store::In(t, WallpaperDir(kPluginId)), component = store::In(t, ComponentDir(kPluginId)),
                       theme = store::In(t, ThemeDir(kPluginId));
    for (const std::wstring &d : {wallpaper, component, theme}) CHECK(paths::CreateDirectories(d) && Write(d + L"\\kept", std::string("x")));
    CHECK(store::RemoveWallpaper(t, kPluginId) == commit::kFailed && Exists(wallpaper + L"\\kept"));
    CHECK(store::RemoveComponent(t, kPluginId) == commit::kFailed && Exists(component + L"\\kept"));
    CHECK(store::RemoveTheme(t, kPluginId) == commit::kFailed && Exists(theme + L"\\kept"));
    CHECK(store::SetFeedLock(t, true) == commit::kFailed && store::SetFeedLock(t, false) == commit::kFailed);
    // The bundled wallpaper is never removed, and naming it fails nothing, ready or not.
    CHECK(store::RemoveWallpaper(t, kBundledWallpaper) == commit::kOk);
    // Ready, they go.
    scratch::PlainTarget ready(scratch + L"\\data");
    CHECK(store::RemoveWallpaper(ready, kPluginId) == commit::kOk && !Exists(wallpaper));
    CHECK(store::RemoveComponent(ready, kPluginId) == commit::kOk && !Exists(component));
    CHECK(store::RemoveTheme(ready, kPluginId) == commit::kOk && !Exists(theme));
    secure::RemoveTree(scratch);
}

// Ending a plugin's programs turns the debug privilege on only while it does: afterwards the token is
// as it was, whether the privilege was off or on. (Without the privilege, as an unelevated run is,
// there is nothing to turn on, and nothing changes either.)
TEST(EndingAPluginsProgramsPutsTheDebugPrivilegeBack) {
    const std::wstring scratch = ScratchDir();
    const int was = PrivilegeState(SE_DEBUG_NAME);
    if (was < 0) std::printf("  (not elevated: this process does not hold the debug privilege)\n");
    for (const bool on : {false, true}) {
        if (was >= 0) CHECK(SetPrivilege(SE_DEBUG_NAME, on));
        const int before = PrivilegeState(SE_DEBUG_NAME);
        int ended = -1;
        CHECK(plugin::EndProcessesIn(scratch, 1000, &ended) && ended == 0);
        CHECK(PrivilegeState(SE_DEBUG_NAME) == before);
    }
    if (was >= 0) SetPrivilege(SE_DEBUG_NAME, was == 1);
    secure::RemoveTree(scratch);
}

// The elevated side takes an import directory only from the account that made it: the one that
// asked for the command (commit.h StagedBy), read without following a link.
TEST(TheElevatedSideTakesOnlyImportDirectoriesTheAskerMade) {
    const std::wstring scratch = ScratchDir();
    const std::vector<std::wstring> me = commit::AccountsOf(GetCurrentProcess());
    CHECK(!me.empty() && me[0].rfind(L"S-1-5-", 0) == 0);
    CHECK(commit::AccountsOf(nullptr).empty());
    const std::wstring dir = ImportDir(scratch);
    std::wstring why;
    CHECK(commit::StagedBy(dir, me, &why));
    CHECK(!commit::StagedBy(dir, {L"S-1-5-18"}, &why) && why.find(L"owned by") != std::wstring::npos);
    CHECK(!commit::StagedBy(dir, {}, &why));
    // A junction in its place, to a directory this account made: the junction is no directory.
    const std::wstring link = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    CHECK(MakeJunction(link, dir) && !commit::StagedBy(link, me, &why));
    // A file, and nothing at all.
    const std::wstring file = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    CHECK(Write(file, std::string("x")) && !commit::StagedBy(file, me, &why));
    CHECK(!commit::StagedBy(scratch + L"\\AnimeLogon\\import\\" + RandomHex(6), me, &why));

    // Through a command line: another account's directory is refused before anything runs, this
    // one's taken. Who asked could not be read: taken, and the log says it was not checked.
    scratch::PlainTarget t(scratch + L"\\data");
    const std::wstring theme = store::In(t, ThemeDir(kPluginId));
    CHECK(paths::CreateDirectories(theme) && Write(theme + L"\\theme.xml", std::string("<theme/>")));
    CHECK(Write(dir + L"\\wallpaper.ini", VideoIni()) && Write(dir + L"\\video.mp4", Mp4()));
    const std::wstring line = L"--remove-theme " + kPluginId + L" --commit-wallpaper fedcba9876543210 " + commit::Quote(dir);
    CHECK(commit::RunLine(line, t, {L"S-1-5-18"}) == commit::kBadArgs);
    CHECK(Exists(theme) && !Exists(store::In(t, WallpaperDir(L"fedcba9876543210"))));
    CHECK(commit::ServeLine(line, t, {L"S-1-5-18"}) == commit::kBadArgs && Exists(theme));
    CHECK(commit::RunLine(line, t, me) == commit::kOk);
    CHECK(!Exists(theme) && Exists(store::In(t, WallpaperDir(L"fedcba9876543210"))));
    CHECK(commit::RunLine(L"--remove-wallpaper fedcba9876543210", t, {L"S-1-5-18"}) == commit::kOk);  // names no directory
    CHECK(commit::RunLine(L"--commit-wallpaper fedcba9876543210 " + commit::Quote(dir), t, {}) == commit::kOk);
    secure::RemoveTree(scratch);
}
