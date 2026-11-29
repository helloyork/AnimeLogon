// Signed plugins (plugin.h): the manifest, signatures and withdrawals, the plugin archive and the
// other archives' refusal of programs (package.h), and the elevated helper's install, in-place
// upgrade and removal (store.h), against a key made for each run. Nothing here is signed with a key
// a release build accepts.
#include "check.h"

#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>

#include <algorithm>
#include <map>
#include <set>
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
#include "animelogon/wallpaper.h"

#include "commit.h"
#include "scratch.h"
#include "store.h"

using namespace animelogon;

namespace {

// An ECDSA P-256 key pair made for this run.
class TestKey {
public:
    explicit TestKey(int number) {
        pub_.number = number;
        uint8_t blob[sizeof(BCRYPT_ECCKEY_BLOB) + 64] = {};
        ULONG n = 0;
        ok_ = BCryptOpenAlgorithmProvider(&alg_, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) == 0 &&
              BCryptGenerateKeyPair(alg_, &key_, 256, 0) == 0 && BCryptFinalizeKeyPair(key_, 0) == 0 &&
              BCryptExportKey(key_, nullptr, BCRYPT_ECCPUBLIC_BLOB, blob, sizeof(blob), &n, 0) == 0 && n == sizeof(blob);
        memcpy(pub_.x, blob + sizeof(BCRYPT_ECCKEY_BLOB), 32);
        memcpy(pub_.y, blob + sizeof(BCRYPT_ECCKEY_BLOB) + 32, 32);
    }
    ~TestKey() {
        if (key_) BCryptDestroyKey(key_);
        if (alg_) BCryptCloseAlgorithmProvider(alg_, 0);
    }
    bool ok() const { return ok_; }
    const plugin::Key &pub() const { return pub_; }
    std::vector<uint8_t> Sign(const std::string &message) const {
        uint8_t digest[32] = {};
        BCRYPT_ALG_HANDLE sha = nullptr;
        std::vector<uint8_t> sig(64);
        ULONG n = 0;
        if (BCryptOpenAlgorithmProvider(&sha, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
            BCryptHash(sha, nullptr, 0, (PUCHAR)message.data(), (ULONG)message.size(), digest, 32);
            BCryptCloseAlgorithmProvider(sha, 0);
        }
        BCryptSignHash(key_, nullptr, digest, 32, sig.data(), 64, &n, 0);
        return sig;
    }

private:
    BCRYPT_ALG_HANDLE alg_ = nullptr;
    BCRYPT_KEY_HANDLE key_ = nullptr;
    plugin::Key pub_;
    bool ok_ = false;
};

const char *kSettings =
    "  <settings>\n"
    "    <group label=\"Rooms\">\n"
    "      <tr lang=\"ja\" label=\"Heya\"/>\n"
    "      <toggle id=\"room-a\" label=\"A\" default=\"on\"><tr lang=\"en\" label=\"Room A\"/></toggle>\n"
    "      <toggle id=\"room-b\" label=\"B\" default=\"on\"/>\n"
    "    </group>\n"
    "    <toggle id=\"voice\" label=\"Voice\" detail=\"Greetings and replies\" default=\"off\"/>\n"
    "    <number id=\"volume\" label=\"Volume\" min=\"0\" max=\"100\" step=\"1\" default=\"50\" when=\"$voice\"/>\n"
    "    <choice id=\"lang\" label=\"Language\" default=\"zh\" when=\"$voice\">\n"
    "      <option value=\"zh\" label=\"Chinese\"><tr lang=\"ja\" label=\"Chugokugo\"/></option>\n"
    "      <option value=\"en\" label=\"English\"/>\n"
    "    </choice>\n"
    "    <file id=\"music\" kind=\"audio\" label=\"Music\" when=\"!$voice\"/>\n"
    "    <file id=\"font\" kind=\"font\" label=\"Font\" when=\"$lang=en\"/>\n"
    "  </settings>\n"
    "  <migrate><key from=\"old-volume\" to=\"volume\"/></migrate>\n";

// The plugin's still: a real picture, which installing turns into still.bmp. 8 x 4, one colour.
constexpr uint8_t kStillBgra[4] = {10, 20, 30, 255};
std::string StillPng() {
    std::vector<uint8_t> bgra;
    for (int i = 0; i < 8 * 4; ++i) bgra.insert(bgra.end(), kStillBgra, kStillBgra + 4);
    std::vector<uint8_t> png;
    std::wstring why;
    image::EncodePng(8, 4, bgra.data(), bgra.size(), &png, &why);
    return std::string(png.begin(), png.end());
}

struct FakePlugin {
    std::string id = "0123456789abcdef", version = "1.0.0";
    int contract = plugin::kContract, key = 7;
    // The program for each architecture, as <engine arch exe>.
    std::map<std::string, std::string> engines = {{ToUtf8(plugin::Architecture()), "engine/engine.exe"}};
    std::map<std::string, std::string> files = {
        {"engine/engine.exe", "MZ not really a program"},
        {"assets/room.bin", "the room"},
        {"still.png", StillPng()},
        {"thumb.png", "a thumbnail"},
    };

    std::string Manifest() const {
        std::string x = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<plugin id=\"" + id + "\" version=\"" + version +
                        "\" contract=\"" + std::to_string(contract) + "\" key=\"" + std::to_string(key) + "\">\n";
        x += "  <name lang=\"en\" text=\"A test plugin\"/>\n  <name lang=\"zh-Hans\" text=\"Test\"/>\n";
        x += "  <scene width=\"3840\" height=\"2160\" still=\"still.png\" thumb=\"thumb.png\"/>\n";
        for (const auto &[arch, exe] : engines) x += "  <engine arch=\"" + arch + "\" exe=\"" + exe + "\"/>\n";
        x += "  <timing prepare_after_desktop_ms=\"15000\"/>\n";
        x += kSettings;
        x += "  <files>\n";
        for (const auto &[path, bytes] : files)
            x += "    <file path=\"" + path + "\" bytes=\"" + std::to_string(bytes.size()) + "\" sha256=\"" +
                 ToUtf8(Sha256Of(bytes.data(), bytes.size())) + "\"/>\n";
        return x + "  </files>\n</plugin>\n";
    }
};

std::vector<uint8_t> Pack(const std::string &xml, const std::vector<uint8_t> *sig, const std::map<std::string, std::string> &files) {
    std::vector<package::Item> items;
    items.push_back({"plugin.xml", L"", std::vector<uint8_t>(xml.begin(), xml.end())});
    if (sig) items.push_back({"plugin.sig", L"", *sig});
    for (const auto &[path, bytes] : files) items.push_back({path, L"", std::vector<uint8_t>(bytes.begin(), bytes.end())});
    std::vector<uint8_t> out;
    std::wstring why;
    package::WritePluginToMemory(items, &out, &why);
    return out;
}

// The plugin's archive, signed by `key`.
std::vector<uint8_t> Signed(const FakePlugin &p, const TestKey &key) {
    const std::string xml = p.Manifest();
    const std::vector<uint8_t> sig = key.Sign(xml);
    return Pack(xml, &sig, p.files);
}

plugin::Trust TrustOf(const TestKey &key) {
    plugin::Trust t;
    t.keys.push_back(key.pub());
    return t;
}

bool Checks(std::vector<uint8_t> archive, const plugin::Trust &trust, std::wstring *why = nullptr) {
    plugin::Checked c;
    std::wstring local;
    return plugin::CheckArchiveBytes(std::move(archive), &c, why ? why : &local, trust);
}

bool Contains(const std::wstring &text, const wchar_t *part) { return text.find(part) != std::wstring::npos; }

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1];
    GetTempPathW(ARRAYSIZE(temp), temp);
    std::wstring dir = temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-plugin-test-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

// An import directory holding `archive` as the elevated helper expects it.
std::wstring Stage(const std::wstring &scratch, const std::vector<uint8_t> &archive) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    scratch::WriteFileBytes(dir + L"\\plugin.alplugin", archive.data(), archive.size());
    return dir;
}

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

}  // namespace

TEST(PluginManifestReads) {
    plugin::Manifest m;
    std::wstring why;
    const FakePlugin p;
    CHECK(plugin::ParseManifest(p.Manifest(), &m, &why));
    CHECK(m.id == L"0123456789abcdef" && m.version == L"1.0.0" && m.contract == plugin::kContract && m.key == 7);
    CHECK(m.engines.size() == 1 && m.engines.at(plugin::Architecture()) == "engine/engine.exe");
    CHECK(m.width == 3840 && m.height == 2160 && m.prepareAfterDesktopMs == 15000);
    CHECK(m.engine == "engine/engine.exe" && m.still == "still.png" && m.thumb == "thumb.png" && m.files.size() == 4);
    CHECK(m.Name(L"en") == L"A test plugin" && m.Name(L"ja") == L"Test");
    CHECK(m.settings.size() == 7);
    const plugin::Setting *a = m.FindSetting(L"room-a"), *volume = m.FindSetting(L"volume"), *lang = m.FindSetting(L"lang"),
                          *music = m.FindSetting(L"music");
    CHECK(a && a->group == L"Rooms" && a->groupTexts.at(L"ja") == L"Heya" && a->texts.at(L"en").label == L"Room A");
    CHECK(a && a->base.kind == skin::SettingKind::Toggle && a->base.fallback == L"on");
    CHECK(volume && volume->base.kind == skin::SettingKind::Number && volume->base.max == 100 && volume->when == L"$voice");
    CHECK(lang && lang->base.options.size() == 2 && lang->options.at(L"ja").at(L"zh") == L"Chugokugo");
    CHECK(music && music->file == L"audio" && music->base.fallback.empty() && music->group.empty());
    CHECK(m.migrate.size() == 1 && m.migrate[0].first == L"old-volume" && m.migrate[0].second == L"volume");
    // Values a theme may give.
    CHECK(a && plugin::Accepts(*a, L"off") && !plugin::Accepts(*a, L"false"));
    CHECK(volume && plugin::Accepts(*volume, L"0") && plugin::Accepts(*volume, L"62.5") && !plugin::Accepts(*volume, L"101"));
    CHECK(lang && plugin::Accepts(*lang, L"en") && !plugin::Accepts(*lang, L"fr"));
    CHECK(music && plugin::Accepts(*music, L"") && !plugin::Accepts(*music, L"C:\\music.wav"));
}

TEST(PluginManifestRefuses) {
    const std::string good = FakePlugin().Manifest();
    const auto refuses = [&](const std::string &from, const std::string &to) {
        std::string x = good;
        const size_t at = x.find(from);
        if (at == std::string::npos) return std::printf("  no %s in the manifest\n", from.c_str()), false;
        x.replace(at, from.size(), to);
        plugin::Manifest m;
        std::wstring why;
        return !plugin::ParseManifest(x, &m, &why) && !why.empty();
    };
    CHECK(refuses("<plugin id=\"0123456789abcdef\"", "<plugin id=\"0123456789ABCDEF\""));
    CHECK(refuses("version=\"1.0.0\"", "version=\"1.0.0-beta\""));
    CHECK(refuses("arch=\"", "arch=\"x86\" x=\""));
    CHECK(refuses("arch=\"", "arch=\"x86\" exe=\"engine/x86.exe\"/>\n  <engine arch=\""));
    // Each <engine> names its architecture, once; <plugin> no longer does.
    CHECK(refuses("key=\"7\">", "key=\"7\" arch=\"x64\">"));
    CHECK(refuses("<engine arch=\"" + ToUtf8(plugin::Architecture()) + "\" ", "<engine "));
    CHECK(refuses("<timing ", "<engine arch=\"" + ToUtf8(plugin::Architecture()) + "\" exe=\"engine/engine.exe\"/>\n  <timing "));
    CHECK(refuses("<plugin ", "<plugins "));
    CHECK(refuses("<timing ", "<extra/>\n  <timing "));
    CHECK(refuses("  <name lang=\"en\" text=\"A test plugin\"/>\n", "  <name lang=\"fr\" text=\"Un test\"/>\n"));
    CHECK(refuses("exe=\"engine/engine.exe\"/>", "exe=\"assets/room.bin\"/>"));
    CHECK(refuses("still=\"still.png\"", "still=\"missing.png\""));
    CHECK(refuses("<scene width=\"3840\"", "<scene width=\"0\""));
    CHECK(refuses("<file path=\"assets/room.bin\"", "<file path=\"../room.bin\""));
    CHECK(refuses("<file path=\"assets/room.bin\"", "<file path=\"thumb.png\""));
    CHECK(refuses("<toggle id=\"room-b\"", "<toggle id=\"room-a\""));
    CHECK(refuses("<toggle id=\"room-b\"", "<toggle id=\"room_b\""));
    CHECK(refuses("label=\"B\" default=\"on\"", "label=\"B\" default=\"true\""));
    CHECK(refuses("default=\"50\"", "default=\"150\""));
    CHECK(refuses("default=\"zh\"", "default=\"fr\""));
    CHECK(refuses("kind=\"audio\"", "kind=\"video\""));
    CHECK(refuses("when=\"!$voice\"", "when=\"$music\""));
    CHECK(refuses("when=\"!$voice\"", "when=\"$voice=maybe\""));
    CHECK(refuses("when=\"!$voice\"", "when=\"voice\""));
    CHECK(refuses("label=\"Voice\"", "label=\"" + std::string(49, 'v') + "\""));
    CHECK(refuses("to=\"volume\"", "to=\"nothing\""));
    CHECK(refuses("<group label=\"Rooms\">", "<group label=\"Rooms\"><group label=\"Inner\"/>"));
    std::string many = "  <settings>\n";
    for (int i = 0; i < 33; ++i) many += "    <toggle id=\"t" + std::to_string(i) + "\" label=\"T\" default=\"on\"/>\n";
    many += "  </settings>\n  <migrate/>\n";
    CHECK(refuses(kSettings, many));
}

TEST(PluginVersions) {
    CHECK(plugin::IsVersion(L"1") && plugin::IsVersion(L"1.8.0") && plugin::IsVersion(L"10.0.0.1"));
    CHECK(!plugin::IsVersion(L"") && !plugin::IsVersion(L"1..0") && !plugin::IsVersion(L"1.0.") && !plugin::IsVersion(L"1.2.3.4.5"));
    CHECK(!plugin::IsVersion(L"v1") && !plugin::IsVersion(L"1.0-rc"));
    CHECK(plugin::CompareVersions(L"1.8.0", L"1.8") == 0 && plugin::CompareVersions(L"1.9", L"1.10") < 0);
    CHECK(plugin::CompareVersions(L"2.0.0", L"1.99.99") > 0 && plugin::CompareVersions(L"1.8.0", L"1.8.0.1") < 0);
}

TEST(PluginArchiveVerifies) {
    TestKey key(7);
    CHECK(key.ok());
    const FakePlugin p;
    const plugin::Trust trust = TrustOf(key);
    std::wstring why;
    plugin::Checked c;
    CHECK(plugin::CheckArchiveBytes(Signed(p, key), &c, &why, trust));
    CHECK(c.manifest.id == L"0123456789abcdef" && c.signature.size() == 64);
    CHECK(c.sha256 == Sha256Of(c.xml.data(), c.xml.size()));
    // A release build has no key for it.
    CHECK(!Checks(Signed(p, key), plugin::Release(), &why) && Contains(why, L"key 7"));
}

TEST(PluginReleaseKeys) {
    const plugin::Trust &t = plugin::Release();
    CHECK(!t.keys.empty() && t.keys.front().number == 1);
    // Each loads as a point on the curve -- a made-up signature is refused as not matching, not as a
    // key that does not load -- and no number appears twice.
    const uint8_t madeUp[64] = {1, 2, 3};
    std::set<int> numbers;
    for (const plugin::Key &k : t.keys) {
        std::wstring why;
        CHECK(!plugin::Verify("plugin.xml", 10, madeUp, sizeof(madeUp), k.number, t, &why));
        CHECK(Contains(why, L"not signed"));
        CHECK(numbers.insert(k.number).second);
    }
}

TEST(PluginArchiveRefusesWhatDoesNotVerify) {
    TestKey key(7), other(7), second(8);
    const FakePlugin p;
    const plugin::Trust trust = TrustOf(key);
    std::wstring why;
    const std::string xml = p.Manifest();
    const std::vector<uint8_t> sig = key.Sign(xml);

    // Signed by another key with the same number, or not signed at all.
    CHECK(!Checks(Signed(p, other), trust, &why) && Contains(why, L"not signed"));
    CHECK(Pack(xml, nullptr, p.files).empty());
    std::vector<uint8_t> shortSig(sig.begin(), sig.begin() + 63);
    CHECK(!Checks(Pack(xml, &shortSig, p.files), trust, &why));
    // A manifest changed after signing.
    std::string changed = xml;
    changed.replace(changed.find("1.0.0"), 5, "1.0.1");
    CHECK(!Checks(Pack(changed, &sig, p.files), trust, &why) && Contains(why, L"not signed"));
    // A file changed, missing or added after signing.
    auto files = p.files;
    files["assets/room.bin"] = "the rooM";
    CHECK(!Checks(Pack(xml, &sig, files), trust, &why) && Contains(why, L"hash"));
    files = p.files;
    files["assets/room.bin"] = "the room, longer";
    CHECK(!Checks(Pack(xml, &sig, files), trust, &why) && Contains(why, L"size"));
    files = p.files;
    files.erase("assets/room.bin");
    CHECK(!Checks(Pack(xml, &sig, files), trust, &why) && Contains(why, L"missing"));
    files = p.files;
    files["engine/helper.dll"] = "MZ";
    CHECK(!Checks(Pack(xml, &sig, files), trust, &why) && Contains(why, L"not listed"));
    // Signed with a key this build does not have, or one withdrawn; a withdrawn manifest.
    FakePlugin eight = p;
    eight.key = 8;
    CHECK(!Checks(Signed(eight, second), trust, &why) && Contains(why, L"key 8"));
    plugin::Trust withdrawn = trust;
    withdrawn.revokedKeys.push_back(7);
    CHECK(!Checks(Signed(p, key), withdrawn, &why) && Contains(why, L"withdrawn"));
    withdrawn = trust;
    withdrawn.revokedManifests.push_back(Sha256Of(xml.data(), xml.size()));
    CHECK(!Checks(Pack(xml, &sig, p.files), withdrawn, &why) && Contains(why, L"withdrawn"));
    // Made for another architecture or contract, though properly signed.
    const std::string mine = ToUtf8(plugin::Architecture()), theirs = mine == "x64" ? "arm64" : "x64";
    FakePlugin arm = p;
    arm.engines = {{theirs, "engine/engine.exe"}};
    CHECK(!Checks(Signed(arm, key), trust, &why) && Contains(why, L"runs as"));
    // One package for both: each architecture starts its own program, and both are checked.
    FakePlugin both = p;
    both.engines = {{mine, "engine/" + mine + "/engine.exe"}, {theirs, "engine/" + theirs + "/engine.exe"}};
    both.files.erase("engine/engine.exe");
    both.files["engine/" + mine + "/engine.exe"] = "MZ this one";
    both.files["engine/" + theirs + "/engine.exe"] = "MZ the other";
    plugin::Checked checked;
    CHECK(plugin::CheckArchiveBytes(Signed(both, key), &checked, &why, trust));
    CHECK(checked.manifest.engines.size() == 2 && checked.manifest.engine == "engine/" + mine + "/engine.exe");
    files = both.files;
    files["engine/" + theirs + "/engine.exe"] = "MZ the othe!";
    const std::string bothXml = both.Manifest();
    const std::vector<uint8_t> bothSig = key.Sign(bothXml);
    CHECK(!Checks(Pack(bothXml, &bothSig, files), trust, &why) && Contains(why, L"hash"));
    FakePlugin later = p;
    later.contract = plugin::kContract + 1;
    CHECK(!Checks(Signed(later, key), trust, &why) && Contains(why, L"contract"));
    // A damaged archive: one byte of a file flipped behind the archive's back.
    std::vector<uint8_t> bytes = Signed(p, key);
    const std::string needle = "the room";
    const auto at = std::search(bytes.begin(), bytes.end(), needle.begin(), needle.end());
    CHECK(at != bytes.end());
    if (at != bytes.end()) *at ^= 1;
    CHECK(!Checks(bytes, trust, &why));
}

TEST(PluginFilesStayOutOfOtherArchives) {
    // No other kind of archive may carry a program or a plugin manifest.
    for (const char *name : {"plugin.xml", "plugin.sig", "engine/engine.exe", "engine.exe", "a.dll", "driver.sys", "assets/x.dll",
                             "assets/engine.exe", "lib/x.dll"})
        CHECK(!package::Classify(name, nullptr));
    TestKey key(7);
    const std::vector<uint8_t> archive = Signed(FakePlugin(), key);
    package::Reader r;
    std::wstring why;
    CHECK(!r.OpenBytes(archive, &why));
    CHECK(r.OpenPluginBytes(archive, &why));
    // And a plugin archive holds a manifest and a signature, whatever else it has.
    std::vector<uint8_t> out;
    CHECK(!package::WritePluginToMemory({{"engine/engine.exe", L"", {'M', 'Z'}}}, &out, &why));
    CHECK(!package::WritePluginToMemory({{"plugin.xml", L"", {'<'}}, {"has space.txt", L"", {'x'}}, {"plugin.sig", L"", {'s'}}},
                                        &out, &why));
}

TEST(PluginWallpaperInfoRoundTrips) {
    WallpaperInfo w;
    w.kind = WallpaperKind::Plugin;
    w.name = L"A plugin";
    w.width = 3840;
    w.height = 2160;
    w.importedAt = L"2026-11-28T12:00:00";
    w.pluginVersion = L"1.8.0";
    w.pluginContract = 1;
    w.sha256 = std::wstring(64, L'a');
    WallpaperInfo back;
    std::wstring why;
    CHECK(ParseWallpaperInfo(SerializeWallpaperInfo(w), &back, &why));
    CHECK(back.kind == WallpaperKind::Plugin && back.name == w.name && back.width == 3840 && back.height == 2160);
    CHECK(back.pluginVersion == L"1.8.0" && back.pluginContract == 1 && back.sha256 == w.sha256 && !back.hasAudio);
    CHECK(!ParseWallpaperInfo(L"type = plugin\r\nwidth = 10\r\nheight = 10\r\ncontract = 1\r\n", &back, &why));
    CHECK(!ParseWallpaperInfo(L"type = plugin\r\nwidth = 10\r\nheight = 10\r\nplugin_version = 1.0\r\n", &back, &why));
    // A video keeps no plugin fields.
    CHECK(ParseWallpaperInfo(L"type = video\r\nwidth = 10\r\nheight = 10\r\nframe_rate = 30/1\r\nduration_ms = 1000\r\nplugin_version = 1.0\r\ncontract = 1\r\n",
                             &back, &why));
    CHECK(back.kind == WallpaperKind::Video && back.pluginVersion.empty() && back.pluginContract == 0);
}

// The still a theme's next screen starts with is named by the room its engine queued, its version and
// the theme's values (contract 1, prepare mode): any of them changing names another file, in the
// theme's name, beside the scenes' stills.
TEST(PluginStillIsNamedByItsRoom) {
    const std::wstring theme = L"aaaaaaaaaaaaaaaa", id = L"5555555555555555";
    const std::map<std::wstring, std::wstring> values{{L"room-a", L"off"}};
    const std::wstring path = PluginStillPath(theme, id, L"1.8.0", 3, values);
    CHECK(!path.empty() && path == PluginStillPath(theme, id, L"1.8.0", 3, values));
    CHECK(path.rfind(StillsDir() + L"\\" + theme + L"-", 0) == 0 && path.size() == StillsDir().size() + 1 + 16 + 1 + 16 + 4);
    CHECK(path != PluginStillPath(theme, id, L"1.8.0", 4, values));
    CHECK(path != PluginStillPath(theme, id, L"1.8.1", 3, values));
    CHECK(path != PluginStillPath(theme, id, L"1.8.0", 3, {}));
    CHECK(path != PluginStillPath(theme, L"6666666666666666", L"1.8.0", 3, values));
    // Unlike a scene's, it has a name without values too: the room is still the engine's choice.
    CHECK(!PluginStillPath(theme, id, L"1.8.0", 0, {}).empty() && SceneStillPath(theme, id, {}).empty());
    CHECK(PluginStillPath(L"nope", id, L"1.8.0", 3, values).empty() && PluginStillPath(theme, L"nope", L"1.8.0", 3, values).empty());
    // Where the engine keeps a theme's state, and the room's record beside the still.
    CHECK(plugin::StateDir(id, theme) == plugin::StatesDir() + L"\\" + id + L"\\" + theme);
    CHECK(plugin::RoomPath(id, theme) == StillsDir() + L"\\" + theme + L"-" + id + L".room");
}

TEST(PluginRoomRecordRoundTrips) {
    plugin::Room r{42, "night_3"}, back;
    CHECK(plugin::ParseRoom(plugin::SerializeRoom(r), &back) && back.revision == 42 && back.name == "night_3");
    CHECK(plugin::ParseRoom("revision=7\n", &back) && back.revision == 7 && back.name.empty());
    CHECK(plugin::ParseRoom("room=x\r\nrevision=2147483647\r\nlater=1\r\n", &back) && back.revision == 2147483647 && back.name == "x");
    for (const char *bad : {"", "room=x\n", "revision=\n", "revision=-1\n", "revision=2147483648\n", "revision=1x\n",
                            "revision=1\nrevision=2\n", "revision=1\nroom=\x01\n", "revision 1\n"})
        CHECK(!plugin::ParseRoom(bad, &back));
    CHECK(!plugin::ParseRoom("revision=1\nroom=" + std::string(64, 'a') + "\n", &back));
    // Nothing is read for ids that are not ones.
    CHECK(!plugin::ReadRoom(L"..", L"aaaaaaaaaaaaaaaa", &back) && !plugin::ReadRoom(L"5555555555555555", L"..\\x", &back));
}

TEST(PluginEngineValues) {
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(FakePlugin().Manifest(), &m, &why));
    std::vector<std::wstring> dropped;
    // Every setting, at its default where the theme says nothing; files are left out.
    CHECK(plugin::EngineValues(m, {}, &dropped) == "room-a=on\nroom-b=on\nvoice=off\nvolume=50\nlang=zh\n");
    CHECK(dropped.empty());
    // The theme's values where the setting takes them, one under a renamed id for the new one; the
    // rest are dropped, and said.
    const std::string got = plugin::EngineValues(
        m, {{L"room-b", L"off"}, {L"old-volume", L"80"}, {L"lang", L"fr"}, {L"music", L"x"}, {L"nobody", L"1"}}, &dropped);
    CHECK(got == "room-a=on\nroom-b=off\nvoice=off\nvolume=80\nlang=zh\n");
    CHECK((dropped == std::vector<std::wstring>{L"lang", L"music", L"nobody"}));
    // The new id wins over the old.
    CHECK(plugin::EngineValues(m, {{L"old-volume", L"80"}, {L"volume", L"20"}}).find("volume=20\n") != std::string::npos);
}

TEST(PluginSettingsAsTheThemePageShowsThem) {
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(FakePlugin().Manifest(), &m, &why));
    const plugin::Setting *a = m.FindSetting(L"room-a"), *voice = m.FindSetting(L"voice"), *volume = m.FindSetting(L"volume"),
                          *lang = m.FindSetting(L"lang"), *music = m.FindSetting(L"music"), *font = m.FindSetting(L"font");
    CHECK(a && voice && volume && lang && music && font);
    if (!a || !voice || !volume || !lang || !music || !font) return;
    // The value in effect: the theme's where the setting takes it, an earlier id's for the new one
    // unless the new one has its own, the default otherwise.
    CHECK(plugin::ValueOf(m, {}, L"volume") == L"50" && plugin::ValueOf(m, {{L"volume", L"200"}}, L"volume") == L"50");
    CHECK(plugin::ValueOf(m, {{L"old-volume", L"80"}}, L"volume") == L"80");
    CHECK(plugin::ValueOf(m, {{L"old-volume", L"80"}, {L"volume", L"20"}}, L"volume") == L"20");
    CHECK(plugin::ValueOf(m, {}, L"music").empty() && plugin::ValueOf(m, {}, L"nobody").empty());
    CHECK(plugin::ValueOf(m, {{L"music", std::wstring(64, L'a')}}, L"music") == std::wstring(64, L'a'));
    // `when`: "$voice" while it is on, "!$voice" while it is off, "$lang=en" while English is chosen.
    CHECK(plugin::Shown(m, {}, *a) && plugin::Shown(m, {}, *voice));
    CHECK(!plugin::Shown(m, {}, *volume) && plugin::Shown(m, {{L"voice", L"on"}}, *volume));
    CHECK(plugin::Shown(m, {}, *music) && !plugin::Shown(m, {{L"voice", L"on"}}, *music));
    CHECK(!plugin::Shown(m, {{L"voice", L"on"}}, *font) && plugin::Shown(m, {{L"voice", L"on"}, {L"lang", L"en"}}, *font));
    // Texts in a language from their <tr>, else as written.
    CHECK(plugin::TextOf(*a, L"en").label == L"Room A" && plugin::TextOf(*a, L"ja").label == L"A");
    CHECK(plugin::TextOf(*voice, L"en").label == L"Voice" && plugin::TextOf(*voice, L"en").detail == L"Greetings and replies");
    CHECK(plugin::GroupOf(*a, L"ja") == L"Heya" && plugin::GroupOf(*a, L"en") == L"Rooms" && plugin::GroupOf(*voice, L"ja").empty());
    CHECK(plugin::OptionOf(*lang, lang->base.options[0], L"ja") == L"Chugokugo");
    CHECK(plugin::OptionOf(*lang, lang->base.options[0], L"en") == L"Chinese" && plugin::OptionOf(*lang, lang->base.options[1], L"ja") == L"English");
}

TEST(PluginEngineValuesNameLibraryFiles) {
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(FakePlugin().Manifest(), &m, &why));
    const std::wstring sound(64, L'a'), font(64, L'b'), gone(64, L'c');
    // Where the caller finds a library file of a kind, here from a list.
    std::map<std::wstring, std::wstring> known{{L"audio " + sound, L"D:\\library\\files\\" + sound + L".wav"},
                                               {L"font " + font, L"D:\\library\\files\\" + font + L".ttf"}};
    const plugin::FilePath find = [](const plugin::Setting &s, const std::wstring &id, void *context) -> std::wstring {
        const auto *list = static_cast<const std::map<std::wstring, std::wstring> *>(context);
        const auto it = list->find(s.file + L" " + id);
        return it == list->end() ? L"" : it->second;
    };
    // A file setting goes as the full path of the file it names.
    std::vector<std::wstring> dropped;
    const std::string got = plugin::EngineValues(m, {{L"music", sound}, {L"font", font}}, &dropped, find, &known);
    CHECK(got.find("music=D:\\library\\files\\" + std::string(64, 'a') + ".wav\n") != std::string::npos);
    CHECK(got.find("font=D:\\library\\files\\" + std::string(64, 'b') + ".ttf\n") != std::string::npos && dropped.empty());
    // A sound named for a font, or a file the library does not have, leaves the plugin its own, and is said.
    std::vector<std::wstring> own;
    const std::string mine = plugin::EngineValues(m, {{L"music", font}, {L"font", gone}}, &own, find, &known);
    CHECK(mine.find("music=") == std::string::npos && mine.find("font=") == std::string::npos);
    CHECK((own == std::vector<std::wstring>{L"music", L"font"}));
    // Nothing names a file: nothing goes, and nothing is said.
    std::vector<std::wstring> none;
    CHECK(plugin::EngineValues(m, {}, &none, find, &known).find("music=") == std::string::npos && none.empty());
    // Without a way to find files, none goes.
    CHECK(plugin::EngineValues(m, {{L"music", sound}}).find("music=") == std::string::npos);
}

TEST(PluginCommandLine) {
    std::vector<commit::Command> commands;
    const std::wstring dir = L"C:\\Users\\someone\\AppData\\Local\\AnimeLogon\\import\\0123456789ab";
    CHECK(commit::Parse({L"--commit-plugin", dir}, &commands) == commit::kOk);
    CHECK(commands.size() == 1 && commands[0].name == L"--commit-plugin" && commands[0].args.at(0) == dir);
    CHECK(commit::Parse({L"--commit-plugin", L"C:\\Windows\\Temp"}, &commands) == commit::kBadArgs);
    CHECK(commit::Parse({L"--commit-plugin"}, &commands) == commit::kBadArgs);
}

TEST(PluginInstallsUpgradesAndRefusesOlder) {
    const std::wstring scratch = ScratchDir();
    scratch::PlainTarget t(scratch + L"\\data");
    TestKey key(7);
    const plugin::Trust trust = TrustOf(key);
    FakePlugin p;
    const std::wstring id = L"0123456789abcdef";
    const std::wstring dir = store::In(t, WallpaperDir(id));
    store::PluginResult r;

    // Without the key, nothing is written.
    CHECK(store::CommitPlugin(t, Stage(scratch, Signed(p, key)), &r) == commit::kFailed);
    CHECK(!Exists(dir));

    CHECK(store::CommitPlugin(t, Stage(scratch, Signed(p, key)), &r, &trust) == commit::kOk);
    CHECK(r.id == id && r.version == L"1.0.0" && r.previousVersion.empty());
    CHECK(Exists(dir + L"\\engine\\engine.exe") && Exists(dir + L"\\assets\\room.bin") && Exists(dir + L"\\still.png"));
    CHECK(Exists(dir + L"\\plugin.xml") && Exists(dir + L"\\plugin.sig") && Exists(dir + L"\\wallpaper.ini"));
    CHECK(scratch::ReadText(dir + L"\\assets\\room.bin", 1024) == "the room");
    const std::string xml = p.Manifest();
    CHECK(scratch::ReadText(dir + L"\\plugin.xml", 1 << 20) == xml);
    WallpaperInfo info;
    std::wstring why;
    CHECK(ParseWallpaperInfo(FromUtf8(scratch::ReadText(dir + L"\\wallpaper.ini", 1 << 16)), &info, &why));
    CHECK(info.kind == WallpaperKind::Plugin && info.pluginVersion == L"1.0.0" && info.pluginContract == plugin::kContract);
    CHECK(info.name == L"Test" && info.width == 3840 && info.sha256 == Sha256Of(xml.data(), xml.size()));
    // Its still as the logon screen reads pictures: a canonical bitmap of the PNG's pixels.
    {
        std::vector<uint8_t> bmp;
        int w = 0, h = 0;
        CHECK(secure::ReadFileBytes(dir + L"\\still.bmp", &bmp, 1 << 20));
        CHECK(bmp.size() > bitmap::kHeaderBytes && bitmap::ReadSize(bmp.data(), bmp.size(), bmp.size(), &w, &h) && w == 8 && h == 4);
        const std::string png = StillPng();
        image::Picture expected;
        CHECK(image::NormalizeBytes((const uint8_t *)png.data(), png.size(), &expected, &why) == image::Status::Ok);
        CHECK(bmp == bitmap::Build(expected.width, expected.height, expected.bgra.data(), expected.bgra.size()));
    }
    // A plugin that lists a file of a name kept beside its own is refused.
    FakePlugin clash = p;
    clash.files["still.bmp"] = "mine";
    CHECK(store::CommitPlugin(t, Stage(scratch, Signed(clash, key)), &r, &trust) == commit::kFailed);
    // So is one whose still is no picture; what is installed stays. (A newer version, since the
    // same one is skipped before anything is read.)
    FakePlugin blank = p;
    blank.version = "1.0.1";
    blank.files["still.png"] = "not a picture";
    CHECK(store::CommitPlugin(t, Stage(scratch, Signed(blank, key)), &r, &trust) == commit::kFailed);
    CHECK(Exists(dir + L"\\still.bmp") && !Exists(dir + L".new"));

    // The same version again is skipped: nothing is written, not even a file that went missing.
    secure::RemoveTree(dir + L"\\assets");
    CHECK(store::CommitPlugin(t, Stage(scratch, Signed(p, key)), &r, &trust) == commit::kOk);
    CHECK(r.skipped && r.version == L"1.0.0" && r.previousVersion == L"1.0.0");
    CHECK(!Exists(dir + L"\\assets\\room.bin") && !Exists(dir + L".new"));

    // A newer version replaces it whole: a file it no longer has is gone, nothing is left beside it.
    FakePlugin newer = p;
    newer.version = "1.1.0";
    newer.files.erase("assets/room.bin");
    newer.files["assets/sub/new.bin"] = "a new room";
    CHECK(store::CommitPlugin(t, Stage(scratch, Signed(newer, key)), &r, &trust) == commit::kOk);
    CHECK(r.version == L"1.1.0" && r.previousVersion == L"1.0.0");
    CHECK(!Exists(dir + L"\\assets\\room.bin") && Exists(dir + L"\\assets\\sub\\new.bin"));
    CHECK(!Exists(dir + L".new") && !Exists(dir + L".old"));

    // An older version is refused, and what is installed stays.
    CHECK(store::CommitPlugin(t, Stage(scratch, Signed(p, key)), &r, &trust) == commit::kFailed);
    CHECK(Exists(dir + L"\\assets\\sub\\new.bin"));

    // A staging directory with anything else in it is refused.
    const std::wstring extra = Stage(scratch, Signed(newer, key));
    scratch::WriteFileBytes(extra + L"\\notes.txt", "x", 1);
    CHECK(store::CommitPlugin(t, extra, &r, &trust) == commit::kFailed);

    // An id that belongs to another kind of wallpaper is not taken over.
    FakePlugin squatter = p;
    squatter.id = "00000000000000aa";
    const std::wstring taken = store::In(t, WallpaperDir(L"00000000000000aa"));
    paths::CreateDirectories(taken);
    const std::string image = "type = image\r\nwidth = 4\r\nheight = 4\r\n";
    scratch::WriteFileBytes(taken + L"\\wallpaper.ini", image.data(), image.size());
    CHECK(store::CommitPlugin(t, Stage(scratch, Signed(squatter, key)), &r, &trust) == commit::kFailed);
    CHECK(scratch::ReadText(taken + L"\\wallpaper.ini", 1024) == image);

    // Removed like any wallpaper.
    CHECK(store::RemoveWallpaper(t, id) == commit::kOk);
    CHECK(!Exists(dir));
    secure::RemoveTree(scratch);
}

// What is under engine/ is written as a program the signed-in user may run, for the settings app's
// preview; everything else as any file of the library. On disk the program's ACL lets Users read and
// run it and nobody but Administrators and SYSTEM change it, which is still trusted.
TEST(PluginEngineIsWrittenAsAProgram) {
    struct Recording : scratch::PlainTarget {
        using scratch::PlainTarget::PlainTarget;
        mutable std::vector<std::wstring> programs;
        DWORD WriteProgram(const std::wstring &file, const void *bytes, size_t size) const override {
            programs.push_back(file.substr(file.find_last_of(L'\\') + 1));
            return WriteBytes(file, bytes, size);
        }
    };
    const std::wstring scratch = ScratchDir();
    Recording t(scratch + L"\\data");
    TestKey key(7);
    const plugin::Trust trust = TrustOf(key);
    FakePlugin p;
    p.files["engine/helper.dll"] = "MZ a library it loads";
    store::PluginResult r;
    CHECK(store::CommitPlugin(t, Stage(scratch, Signed(p, key)), &r, &trust) == commit::kOk);
    std::sort(t.programs.begin(), t.programs.end());
    CHECK((t.programs == std::vector<std::wstring>{L"engine.exe", L"helper.dll"}));
    CHECK(Exists(store::In(t, WallpaperDir(L"0123456789abcdef")) + L"\\assets\\room.bin"));
    // The program's ACL: Users read and execute (0x1200a9, as a directory of the library gives them),
    // and no ACE but SYSTEM's and Administrators' writes.
    PSECURITY_DESCRIPTOR sd = nullptr;
    CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(secure::kProgramFileSddl, SDDL_REVISION_1, &sd, nullptr));
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    CHECK(sd && GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present && dacl);
    int users = 0;
    for (DWORD i = 0; dacl && i < dacl->AceCount; ++i) {
        ACCESS_ALLOWED_ACE *ace = nullptr;
        if (!GetAce(dacl, i, (void **)&ace)) continue;
        PSID sid = &ace->SidStart;
        if (IsWellKnownSid(sid, WinBuiltinUsersSid)) {
            ++users;
            CHECK((ace->Mask & FILE_EXECUTE) && (ace->Mask & FILE_READ_DATA));
            CHECK(!(ace->Mask & (FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE | WRITE_DAC | WRITE_OWNER)));
        } else {
            CHECK(IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid));
        }
    }
    CHECK(users == 1);
    if (sd) LocalFree(sd);
    secure::RemoveTree(scratch);
}
