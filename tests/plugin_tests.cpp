// Plugins (plugin.h): the manifest, the plugin archive and the other archives' refusal of programs
// (package.h), the elevated helper's install, in-place upgrade and removal (store.h), and the check
// an installed plugin passes before its program starts, and who vouches for a plugin: a plugin.sig by
// one of the maintainer's keys, or a plugin.xml the build knows.
#include "check.h"

#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "animelogon/alcmanifest.h"
#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/image.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"

#include "animelogon/files.h"
#include "animelogon/theme.h"

#include "commit.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"

using namespace animelogon;

namespace {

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
    int contract = plugin::kContract;
    // `key`, which earlier plugins carry and which is ignored; empty leaves it out.
    std::string key, author = "Someone";
    // Its <part> elements, written after the settings.
    std::string parts;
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
                        "\" contract=\"" + std::to_string(contract) + "\"" + (key.empty() ? "" : " key=\"" + key + "\"") + ">\n";
        x += "  <name lang=\"en\" text=\"A test plugin\"/>\n  <name lang=\"zh-Hans\" text=\"Test\"/>\n";
        if (!author.empty()) x += "  <author text=\"" + author + "\"/>\n";
        x += "  <scene width=\"3840\" height=\"2160\" still=\"still.png\" thumb=\"thumb.png\"/>\n";
        for (const auto &[arch, exe] : engines) x += "  <engine arch=\"" + arch + "\" exe=\"" + exe + "\"/>\n";
        x += "  <timing prepare_after_desktop_ms=\"15000\"/>\n";
        x += kSettings;
        x += parts;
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

// The plugin's archive, as plugins are made now: no plugin.sig.
std::vector<uint8_t> Packed(const FakePlugin &p) { return Pack(p.Manifest(), nullptr, p.files); }

bool Checks(std::vector<uint8_t> archive, std::wstring *why = nullptr) {
    plugin::Checked c;
    std::wstring local;
    return plugin::CheckArchiveBytes(std::move(archive), &c, why ? why : &local);
}

bool Contains(const std::wstring &text, const wchar_t *part) { return text.find(part) != std::wstring::npos; }

// A P-256 key made for a test, as the maintainer's keys are made (tools/plugin_sign.cpp), and its
// signatures of plugin.xml.
struct TestKey {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    plugin::Key pub;
    TestKey() {
        BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0);
        BCryptGenerateKeyPair(alg, &key, 256, 0);
        BCryptFinalizeKeyPair(key, 0);
        uint8_t blob[sizeof(BCRYPT_ECCKEY_BLOB) + 64];
        ULONG n = 0;
        BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB, blob, sizeof(blob), &n, 0);
        memcpy(pub.x, blob + sizeof(BCRYPT_ECCKEY_BLOB), 32);
        memcpy(pub.y, blob + sizeof(BCRYPT_ECCKEY_BLOB) + 32, 32);
    }
    ~TestKey() {
        if (key) BCryptDestroyKey(key);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }
    std::vector<uint8_t> Sign(const std::string &xml) const {
        uint8_t digest[32];
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)xml.data(), (ULONG)xml.size(), digest, sizeof(digest));
        std::vector<uint8_t> sig(64);
        ULONG n = 0;
        BCryptSignHash(key, nullptr, digest, sizeof(digest), sig.data(), 64, &n, 0);
        return sig;
    }
    plugin::Trust Trusting() const {
        plugin::Trust t;
        t.keys.push_back(pub);
        return t;
    }
};

// plugin::CheckInstalled, saying why when it refuses.
bool Installed(const std::wstring &dir, plugin::Manifest *m, std::wstring *why) {
    if (plugin::CheckInstalled(dir, m, why)) return true;
    std::printf("  %ls: %ls\n", dir.c_str(), why->c_str());
    return false;
}

// The temporary directory by its long name: GitHub's runners give it as C:\Users\RUNNER~1\..., and
// an installed plugin's program is opened only by the name it really has (secure::OpenPlainFile).
std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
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

// A font Windows has, for a plugin's theme to name.
std::string WindowsFont(const wchar_t *name) {
    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows, MAX_PATH);
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(std::wstring(windows) + L"\\Fonts\\" + name, &bytes, (size_t)files::kMaxFontBytes);
    return std::string(bytes.begin(), bytes.end());
}

// A format 2 component, packed as a theme package carries one: an .alcomp of component.alc and the
// manifest.json packing writes -- or, `manifested` false, of component.alc alone, which the import
// refuses. `fontDefault` is its font setting's default.
std::string Alcomp(bool manifested = true, const std::string &fontDefault = "") {
    const std::string alc =
        "<meta format=\"2\" name=\"Clock\" author=\"Test\"/>\n"
        "<settings>\n  <font id=\"font\" label=\"Font\" default=\"" + fontDefault + "\"/>\n</settings>\n"
        "<div anchor=\"top\" size=\"12\" style=\"width: 4em; height: 2em\">\n"
        "  <span style:font-family={Settings.font ~= '' and Settings.font or nil}>{Time.text}</span>\n</div>\n";
    alc::Component c;
    std::wstring why;
    alc::Parse(alc, &c, &why);
    const std::string manifest = alc::PackageManifest(c, alc);
    std::vector<package::Item> items = {{"component.alc", L"", std::vector<uint8_t>(alc.begin(), alc.end())}};
    if (manifested) items.push_back({"manifest.json", L"", std::vector<uint8_t>(manifest.begin(), manifest.end())});
    std::vector<uint8_t> out;
    package::WriteToMemory(items, &out, &why);
    return std::string(out.begin(), out.end());
}

}  // namespace

TEST(PluginManifestReads) {
    plugin::Manifest m;
    std::wstring why;
    const FakePlugin p;
    CHECK(plugin::ParseManifest(p.Manifest(), &m, &why));
    CHECK(m.id == L"0123456789abcdef" && m.version == L"1.0.0" && m.contract == plugin::kContract && m.author == L"Someone");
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

// A plugin may say the light its program's first frame starts at (<scene cover>), and give a toggle a
// picture, which the theme page shows it as a tile with.
TEST(PluginManifestTakesACoverAndPictures) {
    const std::string good = FakePlugin().Manifest();
    const auto with = [](std::string x, const std::string &from, const std::string &to) {
        const size_t at = x.find(from);
        if (at != std::string::npos) x.replace(at, from.size(), to);
        return x;
    };
    std::string x = with(good, "thumb=\"thumb.png\"/>", "thumb=\"thumb.png\" cover=\"0.8203 -3.36\"/>");
    x = with(x, "<toggle id=\"room-a\"", "<toggle id=\"room-a\" image=\"thumb.png\"");
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(x, &m, &why));
    CHECK(m.coverGain == 0.8203f && m.coverOffset == -3.36f);
    const plugin::Setting *a = m.FindSetting(L"room-a"), *b = m.FindSetting(L"room-b");
    CHECK(a && a->image == "thumb.png" && b && b->image.empty());
    // Without them: the still as it is, and no pictures.
    plugin::Manifest plain;
    CHECK(plugin::ParseManifest(good, &plain, &why) && plain.coverGain == 1.0f && plain.coverOffset == 0.0f);
    const auto refused = [](const std::string &y) {
        plugin::Manifest r;
        std::wstring w;
        return !plugin::ParseManifest(y, &r, &w) && !w.empty();
    };
    CHECK(refused(with(x, "cover=\"0.8203 -3.36\"", "cover=\"0 -3.36\"")));
    CHECK(refused(with(x, "cover=\"0.8203 -3.36\"", "cover=\"1.5 0\"")));
    CHECK(refused(with(x, "cover=\"0.8203 -3.36\"", "cover=\"0.8203\"")));
    CHECK(refused(with(x, "cover=\"0.8203 -3.36\"", "cover=\"0.8203 -90\"")));
    CHECK(refused(with(x, "image=\"thumb.png\"", "image=\"missing.png\"")));
    CHECK(refused(with(x, "image=\"thumb.png\"", "image=\"assets/room.bin\"")));
    // Only a toggle has a picture.
    CHECK(refused(with(x, "<number id=\"volume\"", "<number id=\"volume\" image=\"thumb.png\"")));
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
    CHECK(refuses("contract=\"1\">", "contract=\"1\" arch=\"x64\">"));
    // <author> once, with only its text, of 1 to 64 printable characters.
    CHECK(refuses("<author text=\"Someone\"/>", "<author text=\"Someone\"/><author text=\"Else\"/>"));
    CHECK(refuses("<author text=\"Someone\"/>", "<author text=\"\"/>"));
    CHECK(refuses("<author text=\"Someone\"/>", "<author text=\"" + std::string(65, 'a') + "\"/>"));
    CHECK(refuses("<author text=\"Someone\"/>", "<author text=\"Someone\" url=\"x\"/>"));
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
    // As many settings as plugin::kMaxSettings, and no more.
    const auto toggles = [](int n) {
        std::string list = "  <settings>\n";
        for (int i = 0; i < n; ++i) list += "    <toggle id=\"t" + std::to_string(i) + "\" label=\"T\" default=\"on\"/>\n";
        return list + "  </settings>\n  <migrate/>\n";
    };
    CHECK(refuses(kSettings, toggles((int)plugin::kMaxSettings + 1)));
    plugin::Manifest full;
    std::wstring why;
    std::string x = FakePlugin().Manifest();
    x.replace(x.find(kSettings), std::string(kSettings).size(), toggles((int)plugin::kMaxSettings));
    CHECK(plugin::kMaxSettings == 128 && plugin::ParseManifest(x, &full, &why) && full.settings.size() == 128);
}

const char *kCharacter =
    "  <part id=\"character\" page=\"sign-in\" label=\"Character\" aspect=\"0.5\"><tr lang=\"ja\" label=\"Kyara\"/></part>\n";

TEST(PluginManifestReadsParts) {
    FakePlugin p;
    p.parts = kCharacter;
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(p.Manifest(), &m, &why));
    CHECK(m.parts.size() == 1 && m.FindPart(L"character") && !m.FindPart(L"nobody"));
    if (m.parts.size() == 1) {
        const plugin::Part &c = m.parts[0];
        CHECK(c.page == plugin::Page::Credential && c.aspect == 0.5 && c.label == L"Character");
        CHECK(plugin::LabelOf(c, L"ja") == L"Kyara" && plugin::LabelOf(c, L"en") == L"Character");
    }
    // Without parts, none.
    CHECK(plugin::ParseManifest(FakePlugin().Manifest(), &m, &why) && m.parts.empty());
    const auto refuses = [&](const std::string &parts) {
        FakePlugin q;
        q.parts = parts;
        plugin::Manifest n;
        std::wstring said;
        return !plugin::ParseManifest(q.Manifest(), &n, &said) && !said.empty();
    };
    const auto part = [](const std::string &attributes) { return "  <part " + attributes + "/>\n"; };
    // Only the sign-in screen holds parts in this contract.
    CHECK(refuses(part("id=\"a\" page=\"lock\" label=\"A\" aspect=\"1\"")));
    CHECK(refuses(part("id=\"a\" page=\"desktop\" label=\"A\" aspect=\"1\"")));
    CHECK(refuses(part("id=\"a\" label=\"A\" aspect=\"1\"")));
    CHECK(refuses(part("id=\"p1\" page=\"sign-in\" label=\"A\" aspect=\"1\"")));
    CHECK(refuses(part("id=\"Big\" page=\"sign-in\" label=\"A\" aspect=\"1\"")));
    CHECK(refuses(part("id=\"1a\" page=\"sign-in\" label=\"A\" aspect=\"1\"")));
    CHECK(refuses(part("id=\"abcdefghijklmnopq\" page=\"sign-in\" label=\"A\" aspect=\"1\"")));
    CHECK(refuses(part("id=\"a\" page=\"sign-in\" label=\"\" aspect=\"1\"")));
    CHECK(refuses(part("id=\"a\" page=\"sign-in\" label=\"A\"")));
    CHECK(refuses(part("id=\"a\" page=\"sign-in\" label=\"A\" aspect=\"0\"")));
    CHECK(refuses(part("id=\"a\" page=\"sign-in\" label=\"A\" aspect=\"21\"")));
    CHECK(refuses(part("id=\"a\" page=\"sign-in\" label=\"A\" aspect=\"1\" size=\"3\"")));
    CHECK(refuses(std::string(kCharacter) + kCharacter));
    CHECK(refuses("  <part id=\"a\" page=\"sign-in\" label=\"A\" aspect=\"1\"><option value=\"x\" label=\"X\"/></part>\n"));
    std::string nine;
    for (int i = 0; i < 9; ++i) nine += part("id=\"a" + std::to_string(i) + "\" page=\"sign-in\" label=\"A\" aspect=\"1\"");
    CHECK(refuses(nine));
    CHECK(!refuses(nine.substr(nine.find("  <part", 1))));
}

// Where a part goes, as the theme says it: the theme page and the logon screen place a part as a
// component's panel is placed, at least a quarter of it kept on the display.
// What its picture is made of over its lowest part (<layers>), for a theme's components to go between.
TEST(PluginManifestReadsLayers) {
    FakePlugin p;
    const std::string layers =
        "  <layers replaces=\"high-character\">\n    <layer id=\"people\" label=\"People\"><tr lang=\"ja\" label=\"Hito\"/></layer>\n"
        "    <layer id=\"desks\" label=\"Desks\"/>\n  </layers>\n";
    p.parts = layers;
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(p.Manifest(), &m, &why));
    CHECK(m.layers.size() == 2 && m.layers[0].id == L"people" && m.layers[1].id == L"desks" && m.layersReplace == L"high-character");
    CHECK(plugin::LabelOf(m.layers[0], L"ja") == L"Hito" && plugin::LabelOf(m.layers[0], L"en") == L"People");
    // The value the layers replace is left over from an earlier version: not one the engine is given, and nothing to report.
    std::vector<std::wstring> dropped;
    plugin::EngineValues(m, {{L"high-character", L"off"}, {L"gone", L"1"}}, &dropped);
    CHECK(dropped == (std::vector<std::wstring>{L"gone"}));
    p.parts.clear();
    CHECK(plugin::ParseManifest(p.Manifest(), &m, &why) && m.layers.empty() && m.layersReplace.empty());
    const auto refuses = [&](const std::string &from, const std::string &to) {
        p.parts = layers;
        const size_t at = p.parts.find(from);
        if (at == std::string::npos) return false;
        p.parts.replace(at, from.size(), to);
        plugin::Manifest r;
        std::wstring w;
        return !plugin::ParseManifest(p.Manifest(), &r, &w) && !w.empty();
    };
    CHECK(refuses("id=\"desks\"", "id=\"people\"") && refuses("id=\"desks\"", "id=\"Desks\"") && refuses("id=\"desks\"", "id=\"wallpaper\""));
    CHECK(refuses("label=\"Desks\"", "label=\"\"") && refuses("label=\"Desks\"", "label=\"Desks\" over=\"1\"") && refuses("lang=\"ja\"", "lang=\"fr\""));
    CHECK(refuses("replaces=\"high-character\"", "replaces=\"volume\"") && refuses("replaces", "replace") && refuses("<layer id=\"desks\"", "<part id=\"desks\""));
    // The lowest may start behind a theme's components, none over one that does not.
    p.parts = layers;
    p.parts.replace(p.parts.find("id=\"people\""), 11, "id=\"people\" behind=\"yes\"");
    CHECK(plugin::ParseManifest(p.Manifest(), &m, &why) && m.layers[0].behind && !m.layers[1].behind);
    CHECK(refuses("id=\"desks\"", "id=\"desks\" behind=\"yes\"") && refuses("id=\"people\"", "id=\"people\" behind=\"1\""));
    std::string more;
    for (const char *id : {"c", "d", "e", "f", "g", "h"}) more += std::string("<layer id=\"") + id + "\" label=\"L\"/>";
    CHECK(refuses("  </layers>", more + "<layer id=\"i\" label=\"I\"/></layers>") && !refuses("  </layers>", more + "</layers>"));
    p.parts = "<layers/>";
    CHECK(!plugin::ParseManifest(p.Manifest(), &m, &why));
    p.parts = layers + layers;
    CHECK(!plugin::ParseManifest(p.Manifest(), &m, &why));
}

TEST(PluginPartsArePlaced) {
    FakePlugin p;
    p.parts = kCharacter;
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(p.Manifest(), &m, &why));
    if (m.parts.empty()) return;
    CHECK(plugin::IsPartKey(L"character.anchor") && plugin::IsPartKey(L"a-1.size") && plugin::IsPartKey(L"character.offset-y"));
    CHECK(!plugin::IsPartKey(L"character") && !plugin::IsPartKey(L"p1.anchor") && !plugin::IsPartKey(L"a.b.size") &&
          !plugin::IsPartKey(L"Character.size") && !plugin::IsPartKey(L"character.Who"));
    // By shape, any of an instance's names: a placement key, one of its settings, `part`.
    CHECK(plugin::IsPartKey(L"character.width") && plugin::IsPartKey(L"character-2.part"));
    CHECK(!plugin::AcceptsPartValue(m, L"character.width", L"3"));
    // Placed by the engine until the theme gives all four.
    std::vector<pluginipc::Part> slots = plugin::EngineParts(m, {}, 1920, 1080);
    CHECK(slots.size() == 1 && !strcmp(slots[0].id, "character") && slots[0].kind == 0 && slots[0].flags == 0 &&
          slots[0].page == (uint32_t)pluginipc::Phase::Credential);
    std::map<std::wstring, std::wstring> v = {{L"character.anchor", L"bottom-left"}, {L"character.offset-x", L"10"}, {L"character.offset-y", L"0"}};
    CHECK(!plugin::Placed(m, v, L"character"));
    v[L"character.size"] = L"80";
    CHECK(plugin::Placed(m, v, L"character"));
    // 80 % of 1080 tall, half as wide; its bottom left corner at the display's, 10 % of the width in.
    pluginipc::Rect box;
    CHECK(plugin::BoxOf(m, v, L"character", 1920, 1080, &box) && box.x == 192 && box.y == 216 && box.w == 432 && box.h == 864);
    slots = plugin::EngineParts(m, v, 1920, 1080);
    CHECK(slots.size() == 1 && slots[0].flags == pluginipc::kPartPlaced && slots[0].box.x == 192 && slots[0].box.h == 864);
    // In the middle, its own middle there.
    v = {{L"character.anchor", L"center"}, {L"character.offset-x", L"0"}, {L"character.offset-y", L"0"}, {L"character.size", L"50"}};
    CHECK(plugin::BoxOf(m, v, L"character", 1920, 1080, &box) && box.x == 825 && box.y == 270 && box.w == 270 && box.h == 540);
    // Past the right edge, a quarter of it stays on.
    v = {{L"character.anchor", L"right"}, {L"character.offset-x", L"50"}, {L"character.offset-y", L"0"}, {L"character.size", L"100"}};
    CHECK(plugin::BoxOf(m, v, L"character", 1920, 1080, &box) && box.x == 1785 && box.y == 0 && box.w == 540);
    // Taller than the display, it stays where it is put, running off the bottom, rather than being
    // centred on the display as a panel would be: 1.4 times as tall as the screen, its top 3 % down.
    v = {{L"character.anchor", L"bottom"}, {L"character.offset-x", L"0"}, {L"character.offset-y", L"43"}, {L"character.size", L"140"}};
    CHECK(plugin::BoxOf(m, v, L"character", 1920, 1080, &box) && box.h == 1512 && box.y == 32 && box.x == 582);
    // Its offsets reach 100, and a quarter of it still stays on.
    v[L"character.offset-y"] = L"100";
    CHECK(plugin::BoxOf(m, v, L"character", 1920, 1080, &box) && box.y == 648);
    v[L"character.size"] = L"50";
    CHECK(plugin::BoxOf(m, v, L"character", 1920, 1080, &box) && box.y == 1080 - 135);
    // A value it does not take leaves it to the engine.
    for (const auto &[key, bad] : std::vector<std::pair<std::wstring, std::wstring>>{
             {L"character.size", L"300"}, {L"character.size", L"1"}, {L"character.anchor", L"middle"}, {L"character.offset-x", L"101"},
             {L"character.offset-y", L"x"}}) {
        std::map<std::wstring, std::wstring> w = v;
        w[key] = bad;
        CHECK(!plugin::Placed(m, w, L"character") && !plugin::AcceptsPartValue(m, key, bad));
    }
    CHECK(!plugin::AcceptsPartValue(m, L"partner.size", L"50") && plugin::AcceptsPartValue(m, L"character.size", L"50"));
    // A part held once has no second instance.
    CHECK(!plugin::AcceptsPartValue(m, L"character-2.size", L"50") && !plugin::KindOf(m, L"character-2"));
}

// A part a theme may hold twice, with a choice of who, each held once (a second character): the first
// takes the package's default, another the one left, and choosing the other's swaps them.
const char *kTwoCharacters =
    "  <part id=\"character\" page=\"sign-in\" label=\"Character\" aspect=\"0.5\" max=\"2\">\n"
    "    <choice id=\"who\" label=\"Who\" default=\"owl\" unique=\"yes\">\n"
    "      <option value=\"fox\" label=\"Fox\"/><option value=\"owl\" label=\"Owl\"/>\n"
    "    </choice>\n"
    "    <toggle id=\"talks\" label=\"Talks\" default=\"on\"/>\n"
    "  </part>\n";

TEST(PluginPartsHoldInstances) {
    FakePlugin p;
    p.parts = kTwoCharacters;
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(p.Manifest(), &m, &why));
    if (m.parts.size() != 1) return;
    CHECK(m.parts[0].max == 2 && m.parts[0].settings.size() == 2 && m.parts[0].FindSetting(L"who")->unique);
    // The first is always there, with the package's default.
    std::map<std::wstring, std::wstring> v;
    std::vector<plugin::Instance> in = plugin::Instances(m, v);
    CHECK(in.size() == 1 && in[0].id == L"character" && !in[0].added && in[0].values.at(L"who") == L"owl");
    // The next takes the one left.
    std::wstring id;
    std::map<std::wstring, std::wstring> start;
    CHECK(plugin::NextInstance(m, v, L"character", &id, &start) && id == L"character-2" && start.at(L"who") == L"fox");
    v[id + L".part"] = L"character";
    for (const auto &[k, x] : start) v[id + L"." + k] = x;
    in = plugin::Instances(m, v);
    CHECK(in.size() == 2 && in[1].id == L"character-2" && in[1].added && in[1].values.at(L"who") == L"fox");
    CHECK(!plugin::NextInstance(m, v, L"character", nullptr, nullptr));  // two at most
    // A value another holds is not held twice: the later one takes what is left.
    v[L"character.who"] = L"fox";
    in = plugin::Instances(m, v);
    CHECK(in[0].values.at(L"who") == L"fox" && in[1].values.at(L"who") == L"owl");
    // The engine is told both, each with its own settings.
    const std::string text = plugin::EngineValues(m, v);
    CHECK(text.find("character.who=fox\n") != std::string::npos && text.find("character-2.who=owl\n") != std::string::npos &&
          text.find("character-2.talks=on\n") != std::string::npos);
    std::vector<std::wstring> dropped;
    plugin::EngineValues(m, v, &dropped);
    CHECK(dropped.empty());
    const std::vector<pluginipc::Part> slots = plugin::EngineParts(m, v, 1920, 1080);
    CHECK(slots.size() == 2 && !strcmp(slots[1].id, "character-2") && slots[1].kind == 0);
    // Kinds and values by the manifest.
    CHECK(plugin::KindOf(m, L"character-2") && !plugin::KindOf(m, L"character-3") && !plugin::KindOf(m, L"character-02"));
    CHECK(plugin::AcceptsPartValue(m, L"character-2.part", L"character") && !plugin::AcceptsPartValue(m, L"character.part", L"character"));
    CHECK(plugin::AcceptsPartValue(m, L"character-2.who", L"fox") && !plugin::AcceptsPartValue(m, L"character-2.who", L"cat"));
    // Without its part key, an instance past the first is not there.
    v.erase(L"character-2.part");
    CHECK(plugin::Instances(m, v).size() == 1);
    // What a part may not hold.
    const auto refuses = [&](const std::string &parts) {
        FakePlugin q;
        q.parts = parts;
        plugin::Manifest n;
        std::wstring said;
        return !plugin::ParseManifest(q.Manifest(), &n, &said) && !said.empty();
    };
    const auto part = [](const std::string &attributes, const std::string &inside) {
        return "  <part id=\"c\" page=\"sign-in\" label=\"C\" aspect=\"1\" " + attributes + ">" + inside + "</part>\n";
    };
    CHECK(refuses(part("max=\"0\"", "")) && refuses(part("max=\"9\"", "")));
    CHECK(refuses(part("max=\"5\"", "") + "  <part id=\"d\" page=\"sign-in\" label=\"D\" aspect=\"1\" max=\"4\"/>\n"));
    CHECK(refuses(part("", "<toggle id=\"anchor\" label=\"A\" default=\"on\"/>")));
    CHECK(refuses(part("", "<toggle id=\"part\" label=\"A\" default=\"on\"/>")));
    CHECK(refuses(part("", "<file id=\"f\" kind=\"font\" label=\"F\"/>")));
    CHECK(refuses(part("", "<toggle id=\"t\" label=\"T\" default=\"on\" when=\"$t\"/>")));
    CHECK(refuses(part("", "<toggle id=\"t\" label=\"T\" default=\"on\" unique=\"yes\"/>")));
    CHECK(refuses(part("", "<toggle id=\"t\" label=\"T\" default=\"on\"/><toggle id=\"t\" label=\"T\" default=\"off\"/>")));
    CHECK(!refuses(part("max=\"4\"", "") + "  <part id=\"d\" page=\"sign-in\" label=\"D\" aspect=\"1\" max=\"4\"/>\n"));
    // `shared` is for an option of a unique choice only.
    CHECK(refuses(part("", "<choice id=\"w\" label=\"W\" default=\"a\"><option value=\"a\" label=\"A\" shared=\"yes\"/></choice>")));
    CHECK(refuses(part("", "<choice id=\"w\" label=\"W\" default=\"a\" unique=\"yes\"><option value=\"a\" label=\"A\" shared=\"maybe\"/></choice>")));
}

// A unique choice with a shared option, "whoever the scene has": any number of instances hold it, a
// new instance takes it as the first value free, and it never moves another instance off its value.
TEST(PluginPartsShareAnOption) {
    FakePlugin p;
    p.parts =
        "  <part id=\"character\" page=\"sign-in\" label=\"Character\" aspect=\"0.5\" max=\"2\">\n"
        "    <choice id=\"who\" label=\"Who\" default=\"auto\" unique=\"yes\">\n"
        "      <option value=\"auto\" label=\"Automatic\" shared=\"yes\"/><option value=\"fox\" label=\"Fox\"/>\n"
        "      <option value=\"owl\" label=\"Owl\" shared=\"no\"/>\n"
        "    </choice>\n"
        "  </part>\n";
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(p.Manifest(), &m, &why));
    if (m.parts.size() != 1) return;
    const plugin::Setting *who = m.parts[0].FindSetting(L"who");
    CHECK(who && who->unique && who->shared.size() == 1 && who->shared.count(L"auto"));
    std::map<std::wstring, std::wstring> v;
    CHECK(plugin::Instances(m, v)[0].values.at(L"who") == L"auto");
    // The next takes the shared value too: the first that is free.
    std::wstring id;
    std::map<std::wstring, std::wstring> start;
    CHECK(plugin::NextInstance(m, v, L"character", &id, &start) && id == L"character-2" && start.at(L"who") == L"auto");
    v[id + L".part"] = L"character";
    v[id + L".who"] = L"auto";
    std::vector<plugin::Instance> in = plugin::Instances(m, v);
    CHECK(in.size() == 2 && in[0].values.at(L"who") == L"auto" && in[1].values.at(L"who") == L"auto");
    // A name is still held once; beside it the other may be either the shared value or the other name.
    v[L"character.who"] = L"fox";
    in = plugin::Instances(m, v);
    CHECK(in[0].values.at(L"who") == L"fox" && in[1].values.at(L"who") == L"auto");
    v[L"character-2.who"] = L"fox";
    in = plugin::Instances(m, v);
    CHECK(in[0].values.at(L"who") == L"fox" && in[1].values.at(L"who") == L"auto");
}

// A part's placement is not one of the plugin's settings: it does not reach the engine as a value,
// and it names no other still, since no still shows the sign-in screen.
TEST(PluginPartsAreNotSettings) {
    FakePlugin p;
    p.parts = kCharacter;
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(p.Manifest(), &m, &why));
    const std::map<std::wstring, std::wstring> placed = {{L"room-b", L"off"}, {L"character.anchor", L"bottom"},
                                                         {L"character.offset-x", L"0"}, {L"character.offset-y", L"0"},
                                                         {L"character.size", L"80"}, {L"ghost.size", L"50"}};
    std::vector<std::wstring> dropped;
    CHECK(plugin::EngineValues(m, placed, &dropped) == plugin::EngineValues(m, {{L"room-b", L"off"}}));
    CHECK((dropped == std::vector<std::wstring>{L"ghost.size"}));
    const std::wstring theme = L"aaaaaaaaaaaaaaaa", id = L"5555555555555555";
    CHECK(PluginStillPath(theme, id, L"1.0", 1, placed) == PluginStillPath(theme, id, L"1.0", 1, {{L"room-b", L"off"}}));
    // settings.ini keeps a part's placement among the plugin's values, and nothing else of the kind.
    const Settings s = ParseSettings(
        L"theme.aaaaaaaaaaaaaaaa.wallpaper.character.anchor = bottom\r\n"
        L"theme.aaaaaaaaaaaaaaaa.wallpaper.character.size = 80\r\n"
        L"theme.aaaaaaaaaaaaaaaa.wallpaper.character.width = 3\r\n"
        L"theme.aaaaaaaaaaaaaaaa.wallpaper.Big.anchor = top\r\n");
    const skin::Values &kept = s.OverridesFor(theme).wallpaperValues;
    CHECK(kept.size() == 3 && kept.count(L"character.anchor") && kept.count(L"character.width") && kept.at(L"character.size") == L"80");
    CHECK(SerializeSettings(s).find(L"theme.aaaaaaaaaaaaaaaa.wallpaper.character.anchor = bottom") != std::wstring::npos);
}

TEST(PluginVersions) {
    CHECK(plugin::IsVersion(L"1") && plugin::IsVersion(L"1.8.0") && plugin::IsVersion(L"10.0.0.1"));
    CHECK(!plugin::IsVersion(L"") && !plugin::IsVersion(L"1..0") && !plugin::IsVersion(L"1.0.") && !plugin::IsVersion(L"1.2.3.4.5"));
    CHECK(!plugin::IsVersion(L"v1") && !plugin::IsVersion(L"1.0-rc"));
    CHECK(plugin::CompareVersions(L"1.8.0", L"1.8") == 0 && plugin::CompareVersions(L"1.9", L"1.10") < 0);
    CHECK(plugin::CompareVersions(L"2.0.0", L"1.99.99") > 0 && plugin::CompareVersions(L"1.8.0", L"1.8.0.1") < 0);
}

TEST(PluginArchiveNeedsNoSignature) {
    const FakePlugin p;
    std::wstring why;
    plugin::Checked c;
    // As plugins are made now: nothing but plugin.xml and its files.
    CHECK(plugin::CheckArchiveBytes(Packed(p), &c, &why));
    CHECK(c.manifest.id == L"0123456789abcdef" && c.sha256 == Sha256Of(c.xml.data(), c.xml.size()));
    // As earlier plugins were made: a key number in plugin.xml and a plugin.sig beside it, whatever
    // it holds, are taken and ignored.
    FakePlugin legacy = p;
    legacy.key = "1";
    const std::string xml = legacy.Manifest();
    const std::vector<uint8_t> sig(64, 0x5a), shortSig(3, 1);
    CHECK(Checks(Pack(xml, &sig, p.files), &why));
    CHECK(Checks(Pack(xml, &shortSig, p.files), &why));
    // Without <author>, too.
    FakePlugin anonymous = p;
    anonymous.author.clear();
    CHECK(plugin::CheckArchiveBytes(Packed(anonymous), &c, &why) && c.manifest.author.empty());
}

TEST(PluginArchiveRefusesWhatIsNotWhole) {
    const FakePlugin p;
    std::wstring why;
    const std::string xml = p.Manifest();
    // A file changed, missing or added after plugin.xml was written.
    auto files = p.files;
    files["assets/room.bin"] = "the rooM";
    CHECK(!Checks(Pack(xml, nullptr, files), &why) && Contains(why, L"hash"));
    files = p.files;
    files["assets/room.bin"] = "the room, longer";
    CHECK(!Checks(Pack(xml, nullptr, files), &why) && Contains(why, L"size"));
    files = p.files;
    files.erase("assets/room.bin");
    CHECK(!Checks(Pack(xml, nullptr, files), &why) && Contains(why, L"missing"));
    files = p.files;
    files["engine/helper.dll"] = "MZ";
    CHECK(!Checks(Pack(xml, nullptr, files), &why) && Contains(why, L"not listed"));
    // A plugin.sig larger than any signature was is not one.
    const std::vector<uint8_t> longSig(65, 1);
    CHECK(!Checks(Pack(xml, &longSig, p.files), &why));
    // Made for another architecture or contract.
    const std::string mine = ToUtf8(plugin::Architecture()), theirs = mine == "x64" ? "arm64" : "x64";
    FakePlugin arm = p;
    arm.engines = {{theirs, "engine/engine.exe"}};
    CHECK(!Checks(Packed(arm), &why) && Contains(why, L"runs as"));
    // One package for both: each architecture starts its own program, and both are checked.
    FakePlugin both = p;
    both.engines = {{mine, "engine/" + mine + "/engine.exe"}, {theirs, "engine/" + theirs + "/engine.exe"}};
    both.files.erase("engine/engine.exe");
    both.files["engine/" + mine + "/engine.exe"] = "MZ this one";
    both.files["engine/" + theirs + "/engine.exe"] = "MZ the other";
    plugin::Checked checked;
    CHECK(plugin::CheckArchiveBytes(Packed(both), &checked, &why));
    CHECK(checked.manifest.engines.size() == 2 && checked.manifest.engine == "engine/" + mine + "/engine.exe");
    files = both.files;
    files["engine/" + theirs + "/engine.exe"] = "MZ the othe!";
    CHECK(!Checks(Pack(both.Manifest(), nullptr, files), &why) && Contains(why, L"hash"));
    FakePlugin later = p;
    later.contract = plugin::kContract + 1;
    CHECK(!Checks(Packed(later), &why) && Contains(why, L"contract"));
    // A damaged archive: one byte of a file flipped behind the archive's back.
    std::vector<uint8_t> bytes = Packed(p);
    const std::string needle = "the room";
    const auto at = std::search(bytes.begin(), bytes.end(), needle.begin(), needle.end());
    CHECK(at != bytes.end());
    if (at != bytes.end()) *at ^= 1;
    CHECK(!Checks(bytes, &why));
}

TEST(PluginFilesStayOutOfOtherArchives) {
    // No other kind of archive may carry a program or a plugin manifest.
    for (const char *name : {"plugin.xml", "plugin.sig", "engine/engine.exe", "engine.exe", "a.dll", "driver.sys", "assets/x.dll",
                             "assets/engine.exe", "lib/x.dll"})
        CHECK(!package::Classify(name, nullptr));
    const std::vector<uint8_t> archive = Packed(FakePlugin());
    package::Reader r;
    std::wstring why;
    CHECK(!r.OpenBytes(archive, &why));
    CHECK(r.OpenPluginBytes(archive, &why));
    // And a plugin archive holds a manifest, whatever else it has, and names a plugin may use.
    std::vector<uint8_t> out;
    CHECK(!package::WritePluginToMemory({{"engine/engine.exe", L"", {'M', 'Z'}}}, &out, &why));
    CHECK(!package::WritePluginToMemory({{"plugin.xml", L"", {'<'}}, {"has space.txt", L"", {'x'}}}, &out, &why));
    CHECK(package::WritePluginToMemory({{"plugin.xml", L"", {'<'}}, {"engine/engine.exe", L"", {'M', 'Z'}}}, &out, &why));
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

// What the logon screen writes after each run of a plugin's program, which the settings app lists.
TEST(PluginRunsRoundTrip) {
    std::map<std::wstring, plugin::Run> runs;
    runs[L"0123456789abcdef"] = {L"1.2.0", L"2026-11-28T09:30:00", L"unresponsive", 2, L"no heartbeat for 10 s, on the password screen"};
    runs[L"00000000c0ffee01"] = {L"1.0", L"2026-11-27T23:59:59", L"ended", 0, L""};
    const std::map<std::wstring, plugin::Run> back = plugin::ParseRuns(ToUtf8(plugin::SerializeRuns(runs)));
    CHECK(back.size() == 2);
    const plugin::Run &r = back.at(L"0123456789abcdef");
    CHECK(r.version == L"1.2.0" && r.when == L"2026-11-28T09:30:00" && r.how == L"unresponsive" && r.failures == 2);
    CHECK(r.what == L"no heartbeat for 10 s, on the password screen");
    CHECK(back.at(L"00000000c0ffee01").how == L"ended" && back.at(L"00000000c0ffee01").what.empty());
    // Lines that do not read are left out; the others stay.
    const std::map<std::wstring, plugin::Run> some = plugin::ParseRuns(
        "0123456789abcdef = 1.0,2026-11-28T09:30:00,exploded,0,x\r\n"
        "0123456789abcde = 1.0,2026-11-28T09:30:00,ended,0,x\r\n"
        "00000000c0ffee01 = 1.0,2026-11-28 09:30:00,ended,0,x\r\n"
        "00000000c0ffee02 = 1.0,2026-11-28T09:30:00,failed,4,x\r\n"
        "00000000c0ffee03 = 1.0,2026-11-28T09:30:00,failed\r\n"
        "00000000c0ffee04 = 2.0,2026-11-28T09:30:00,refused,3,plugin.xml is not the one that was installed\r\n");
    CHECK(some.size() == 1 && some.at(L"00000000c0ffee04").how == L"refused" && some.at(L"00000000c0ffee04").failures == 3);
}

// The count that keeps a plugin from starting, as the logon screen keeps it between screens.
TEST(PluginHealthRoundTrip) {
    plugin::Health h;
    CHECK(plugin::SerializeHealth({L"0123456789abcdef", L"2.1.0", 3}) == "0123456789abcdef=2.1.0,3\n");
    CHECK(plugin::ParseHealth("0123456789abcdef=2.1.0,3\n", &h) && h.id == L"0123456789abcdef" && h.version == L"2.1.0" && h.failures == 3);
    CHECK(plugin::ParseHealth("00000000c0ffee01=1.0,0\r\n", &h) && h.id == L"00000000c0ffee01" && h.failures == 0);
    for (const char *bad : {"", "0123456789abcdef", "0123456789abcdef=2.1.0", "0123456789abcdef=2.1.0,4", "0123456789abcdef=2.1.0,-1",
                            "0123456789abcdef=x,1", "default=1.0,1", "0123456789abcdef=2.1.0,"}) {
        CHECK(!plugin::ParseHealth(bad, &h));
        CHECK(h.id == L"00000000c0ffee01");
    }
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

// A colour setting: "#RRGGBB" or "#RRGGBBAA", the theme page's colour field; given to the program as
// the theme holds it, or its default.
TEST(PluginManifestTakesAColour) {
    const auto with = [](std::string x, const std::string &from, const std::string &to) {
        const size_t at = x.find(from);
        if (at != std::string::npos) x.replace(at, from.size(), to);
        return x;
    };
    const std::string colour = "    <color id=\"ink\" label=\"Ink\" detail=\"Of the caption\" default=\"#0000008C\" when=\"$voice\">"
                               "<tr lang=\"ja\" label=\"Iro\"/></color>\n";
    const std::string x = with(FakePlugin().Manifest(), "    <file id=\"music\"", colour + "    <file id=\"music\"");
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(x, &m, &why));
    const plugin::Setting *ink = m.FindSetting(L"ink");
    CHECK(ink && ink->base.kind == skin::SettingKind::Color && ink->base.fallback == L"#0000008C" && ink->file.empty());
    if (!ink) return;
    CHECK(ink->when == L"$voice" && plugin::TextOf(*ink, L"ja").label == L"Iro" && plugin::TextOf(*ink, L"en").detail == L"Of the caption");
    CHECK(!plugin::Shown(m, {}, *ink) && plugin::Shown(m, {{L"voice", L"on"}}, *ink));
    CHECK(plugin::Accepts(*ink, L"#BEDDEE") && plugin::Accepts(*ink, L"#dceef7cc") && plugin::Accepts(*ink, L"#00000000"));
    CHECK(!plugin::Accepts(*ink, L"BEDDEE") && !plugin::Accepts(*ink, L"#BED") && !plugin::Accepts(*ink, L"#BEDDEEC") &&
          !plugin::Accepts(*ink, L"#BEDDEG") && !plugin::Accepts(*ink, L"") && !plugin::Accepts(*ink, L"#BEDDEE "));
    // To the program: its default, the theme's colour, and the default again for one it does not take.
    std::vector<std::wstring> dropped;
    CHECK(plugin::EngineValues(m, {}, &dropped).find("ink=#0000008C\n") != std::string::npos && dropped.empty());
    CHECK(plugin::EngineValues(m, {{L"ink", L"#102030FF"}}, &dropped).find("ink=#102030FF\n") != std::string::npos && dropped.empty());
    CHECK(plugin::EngineValues(m, {{L"ink", L"blue"}}, &dropped).find("ink=#0000008C\n") != std::string::npos);
    CHECK((dropped == std::vector<std::wstring>{L"ink"}));
    CHECK(plugin::ValueOf(m, {{L"ink", L"#FFFFFF"}}, L"ink") == L"#FFFFFF" && plugin::ValueOf(m, {{L"ink", L"#FFF"}}, L"ink") == L"#0000008C");

    const auto refused = [](const std::string &y) {
        plugin::Manifest r;
        std::wstring w;
        return !plugin::ParseManifest(y, &r, &w) && !w.empty();
    };
    // A default it would take, always.
    CHECK(refused(with(x, "default=\"#0000008C\"", "default=\"#000\"")));
    CHECK(refused(with(x, "default=\"#0000008C\"", "default=\"black\"")));
    CHECK(refused(with(x, " default=\"#0000008C\"", "")));
    CHECK(refused(with(x, "default=\"#0000008C\"", "default=\"#0000008C\" min=\"0\"")));
    // Not something `when` can name, and not a part's own setting.
    CHECK(refused(with(x, "when=\"!$voice\"", "when=\"$ink\"")));
    FakePlugin p;
    p.parts = "  <part id=\"character\" page=\"sign-in\" label=\"Character\" aspect=\"0.5\">" + colour + "</part>\n";
    CHECK(refused(p.Manifest()));
}

TEST(PluginManifestGroupIsAPageOfItsOwn) {
    const auto with = [](std::string x, const std::string &from, const std::string &to) {
        const size_t at = x.find(from);
        if (at != std::string::npos) x.replace(at, from.size(), to);
        return x;
    };
    // A group that is a page of its own, with a setting shown while a choice holds another value.
    const std::string menu =
        "    <group label=\"Caption\" menu=\"yes\"><tr lang=\"ja\" label=\"Jimaku\"/>\n"
        "      <choice id=\"fill\" label=\"Fill\" default=\"color\" when=\"$voice\">"
        "<option value=\"color\" label=\"Solid\"/><option value=\"glass\" label=\"Glass\"/></choice>\n"
        "      <number id=\"blur\" label=\"Blur\" min=\"0\" max=\"2\" default=\"1\" when=\"!$fill=color\"/>\n"
        "    </group>\n";
    const std::string x = with(FakePlugin().Manifest(), "    <file id=\"music\"", menu + "    <file id=\"music\"");
    plugin::Manifest m;
    std::wstring why;
    CHECK(plugin::ParseManifest(x, &m, &why));
    const plugin::Setting *fill = m.FindSetting(L"fill"), *blur = m.FindSetting(L"blur"), *a = m.FindSetting(L"room-a"),
                          *voice = m.FindSetting(L"voice");
    CHECK(fill && blur && a && voice);
    if (!fill || !blur || !a || !voice) return;
    CHECK(fill->menu && blur->menu && !a->menu && !voice->menu);
    CHECK(plugin::GroupOf(*blur, L"ja") == L"Jimaku" && plugin::GroupOf(*blur, L"en") == L"Caption");
    // "!$fill=color" while the fill is another; and only while the fill is shown itself, which it is
    // while the voice is on.
    CHECK(!plugin::Shown(m, {{L"voice", L"on"}}, *blur));
    CHECK(plugin::Shown(m, {{L"voice", L"on"}, {L"fill", L"glass"}}, *blur));
    CHECK(!plugin::Shown(m, {{L"fill", L"glass"}}, *blur) && !plugin::Shown(m, {{L"fill", L"glass"}}, *fill));
    CHECK(plugin::Shown(m, {{L"voice", L"on"}}, *fill));
    // The group is only how the page shows them: the program has their values as any other's.
    CHECK(plugin::EngineValues(m, {{L"fill", L"glass"}}).find("fill=glass\nblur=1\n") != std::string::npos);

    const auto refused = [](const std::string &y) {
        plugin::Manifest r;
        std::wstring w;
        return !plugin::ParseManifest(y, &r, &w) && !w.empty();
    };
    CHECK(!refused(with(x, "menu=\"yes\"", "menu=\"no\"")));
    CHECK(refused(with(x, "menu=\"yes\"", "menu=\"maybe\"")));
    CHECK(refused(with(x, "menu=\"yes\"", "menu=\"yes\" id=\"caption\"")));
    CHECK(refused(with(x, "label=\"Caption\" ", "")));
    CHECK(refused(with(x, "when=\"!$fill=color\"", "when=\"!$fill=clear\"")));
    // Settings that name each other in a ring are read, and shown or not without going round forever.
    const std::string ring = with(with(x, "default=\"color\" when=\"$voice\"", "default=\"color\" when=\"$lang=en\""),
                                  "default=\"zh\" when=\"$voice\"", "default=\"zh\" when=\"!$fill=color\"");
    plugin::Manifest r;
    CHECK(plugin::ParseManifest(ring, &r, &why));
    const plugin::Setting *lang = r.FindSetting(L"lang");
    CHECK(lang && !plugin::Shown(r, {}, *lang));
    if (lang) CHECK(plugin::Shown(r, {{L"lang", L"en"}, {L"fill", L"glass"}}, *lang));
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
    // What tells that the plugin plays sound: a volume by its id, and an audio file, not a font.
    CHECK(plugin::IsSound(*volume) && plugin::IsSound(*music));
    CHECK(!plugin::IsSound(*voice) && !plugin::IsSound(*lang) && !plugin::IsSound(*font) && !plugin::IsSound(*a));
    plugin::Setting named = *volume;
    named.base.id = L"voice-volume";
    CHECK(plugin::IsSound(named));
    for (const wchar_t *id : {L"volumes", L"volume-step", L"-volume", L"myvolume", L"scale"}) {
        named.base.id = id;
        CHECK(!plugin::IsSound(named));
    }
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
    FakePlugin p;
    const std::wstring id = L"0123456789abcdef";
    const std::wstring dir = store::In(t, WallpaperDir(id));
    store::PluginResult r;

    // By a program without a signature, as this one is, any plugin is installed: one whose plugin.sig
    // signs nothing too. The plugin.sig it came with is kept beside it, as it came.
    const std::vector<uint8_t> sig(64, 7);
    CHECK(store::CommitPlugin(t, Stage(scratch, Pack(p.Manifest(), &sig, p.files)), &r) == commit::kOk);
    CHECK(r.id == id && r.version == L"1.0.0" && r.previousVersion.empty());
    CHECK(Exists(dir + L"\\engine\\engine.exe") && Exists(dir + L"\\assets\\room.bin") && Exists(dir + L"\\still.png"));
    CHECK(Exists(dir + L"\\plugin.xml") && Exists(dir + L"\\plugin.sig") && Exists(dir + L"\\wallpaper.ini"));
    {
        std::vector<uint8_t> kept;
        CHECK(secure::ReadFileBytes(dir + L"\\plugin.sig", &kept, 64) && kept == sig);
    }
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
    CHECK(store::CommitPlugin(t, Stage(scratch, Packed(clash)), &r) == commit::kFailed);
    // So is one whose still is no picture; what is installed stays. (A newer version, since the
    // same one is skipped before anything is read.)
    FakePlugin blank = p;
    blank.version = "1.0.1";
    blank.files["still.png"] = "not a picture";
    CHECK(store::CommitPlugin(t, Stage(scratch, Packed(blank)), &r) == commit::kFailed);
    CHECK(Exists(dir + L"\\still.bmp") && !Exists(dir + L".new"));

    // The same version again is skipped: nothing is written, not even a file that went missing.
    secure::RemoveTree(dir + L"\\assets");
    CHECK(store::CommitPlugin(t, Stage(scratch, Packed(p)), &r) == commit::kOk);
    CHECK(r.skipped && r.version == L"1.0.0" && r.previousVersion == L"1.0.0");
    CHECK(!Exists(dir + L"\\assets\\room.bin") && !Exists(dir + L".new"));

    // A newer version replaces it whole: a file it no longer has is gone, nothing is left beside it.
    FakePlugin newer = p;
    newer.version = "1.1.0";
    newer.files.erase("assets/room.bin");
    newer.files["assets/sub/new.bin"] = "a new room";
    CHECK(store::CommitPlugin(t, Stage(scratch, Packed(newer)), &r) == commit::kOk);
    CHECK(r.version == L"1.1.0" && r.previousVersion == L"1.0.0");
    CHECK(!Exists(dir + L"\\assets\\room.bin") && Exists(dir + L"\\assets\\sub\\new.bin"));
    CHECK(!Exists(dir + L".new") && !Exists(dir + L".old"));

    // An older version is refused, and what is installed stays.
    CHECK(store::CommitPlugin(t, Stage(scratch, Packed(p)), &r) == commit::kFailed);
    CHECK(Exists(dir + L"\\assets\\sub\\new.bin"));

    // A staging directory with anything else in it is refused.
    const std::wstring extra = Stage(scratch, Packed(newer));
    scratch::WriteFileBytes(extra + L"\\notes.txt", "x", 1);
    CHECK(store::CommitPlugin(t, extra, &r) == commit::kFailed);

    // An id that belongs to another kind of wallpaper is not taken over.
    FakePlugin squatter = p;
    squatter.id = "00000000000000aa";
    const std::wstring taken = store::In(t, WallpaperDir(L"00000000000000aa"));
    paths::CreateDirectories(taken);
    const std::string image = "type = image\r\nwidth = 4\r\nheight = 4\r\n";
    scratch::WriteFileBytes(taken + L"\\wallpaper.ini", image.data(), image.size());
    CHECK(store::CommitPlugin(t, Stage(scratch, Packed(squatter)), &r) == commit::kFailed);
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
    FakePlugin p;
    p.files["engine/helper.dll"] = "MZ a library it loads";
    store::PluginResult r;
    CHECK(store::CommitPlugin(t, Stage(scratch, Packed(p)), &r) == commit::kOk);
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

// Before its program starts, an installed plugin is held to what was installed: the plugin.xml whose
// SHA-256 the elevated helper recorded in wallpaper.ini, and the program files that plugin.xml lists.
// Here the files count as administrators-only because they are in a sandbox (paths.h), as they are
// for a settings window started with --sandbox.
// The theme a plugin comes with (plugin.h, theme/): theme.xml as a theme package's, naming no wallpaper,
// with its component files under theme/ and its fonts named by the SHA-256 of files the plugin lists;
// staged as a theme package is (staging::PluginTheme), so the settings app can install it with the
// plugin as its wallpaper.
TEST(PluginComesWithItsTheme) {
    const std::wstring scratch = ScratchDir();
    const std::string font = WindowsFont(L"arial.ttf");
    CHECK(!font.empty());
    const std::wstring fontId = Sha256Of(font.data(), font.size());
    auto themed = [&](const std::string &wallpaper, const std::string &extra, const std::string &clock = Alcomp()) {
        FakePlugin p;
        p.files["assets/face.ttf"] = font;
        p.files["theme/theme.xml"] =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<theme format=\"2\" name=\"Its own\">\n"
            "  <wallpaper ref=\"" + wallpaper + "\" fit=\"fill\"/>\n"
            "  <component id=\"clock\" ref=\"components/clock.alcomp\">\n"
            "    <set key=\"font\" value=\"" + ToUtf8(fontId) + "\"/>\n  </component>\n"
            "  <component id=\"plain\" ref=\"clock\"/>\n</theme>\n";
        p.files["theme/components/clock.alcomp"] = clock;
        if (!extra.empty()) p.files[extra] = "x";
        const std::vector<uint8_t> archive = Packed(p);
        const std::wstring path = scratch + L"\\" + RandomHex(4) + L".alplugin";
        scratch::WriteFileBytes(path, archive.data(), archive.size());
        return path;
    };
    auto dir = [&] {
        const std::wstring d = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
        paths::CreateDirectories(d);
        return d;
    };

    // Staged as a theme package's parts: theme.xml named as asked, the format 2 component in its own
    // folder, and the font the value names, taken from the plugin's own file.
    std::wstring d = dir();
    bool has = false;
    staging::Result r = staging::PluginTheme(themed("none", ""), d, L"Named", &has);
    CHECK(has && r.ok && r.name == L"Named");
    std::vector<uint8_t> bytes;
    theme::Theme t;
    std::wstring why;
    CHECK(secure::ReadFileBytes(d + L"\\theme.xml", &bytes, theme::kMaxBytes) &&
          theme::Parse(std::string_view((const char *)bytes.data(), bytes.size()), theme::Form::Package, &t, &why));
    CHECK(t.name == L"Named" && t.wallpaper == L"none" && t.components.size() == 2);
    CHECK(Exists(d + L"\\components\\clock\\component.alc"));
    CHECK(Exists(d + L"\\fonts\\" + fontId + L"\\font.bin") && Exists(d + L"\\fonts\\" + fontId + L"\\file.ini"));

    // Without a theme: nothing, and no error.
    has = true;
    {
        const std::vector<uint8_t> plain = Packed(FakePlugin{});
        scratch::WriteFileBytes(scratch + L"\\plain.alplugin", plain.data(), plain.size());
    }
    r = staging::PluginTheme(scratch + L"\\plain.alplugin", dir(), L"", &has);
    CHECK(!has && !r.ok && r.error.empty());

    // Refused: a wallpaper of its own, a file under theme/ that theme.xml does not name.
    r = staging::PluginTheme(themed("default", ""), dir(), L"", &has);
    CHECK(has && !r.ok && !r.error.empty());
    r = staging::PluginTheme(themed("none", "theme/notes.txt"), dir(), L"", &has);
    CHECK(has && !r.ok);
    // Refused: a component archive without the manifest.json that packing writes, as a theme
    // package's would be. The plugin itself still checks: the parser stages the theme to say so.
    const std::wstring unpacked = themed("none", "", Alcomp(false));
    {
        plugin::Checked c;
        CHECK(plugin::CheckArchive(unpacked, &c, &why));
    }
    r = staging::PluginTheme(unpacked, dir(), L"", &has);
    CHECK(has && !r.ok && !r.error.empty());
    secure::RemoveTree(scratch);
}

TEST(PluginBringsComponentsToTheLibrary) {
    const std::wstring scratch = ScratchDir();
    const std::string font = WindowsFont(L"arial.ttf");
    CHECK(!font.empty());
    const std::wstring fontId = Sha256Of(font.data(), font.size());
    auto bringing = [&](const std::map<std::string, std::string> &extra) {
        FakePlugin p;
        p.files["assets/face.ttf"] = font;
        for (const auto &[name, bytes] : extra) p.files[name] = bytes;
        const std::vector<uint8_t> archive = Packed(p);
        const std::wstring path = scratch + L"\\" + RandomHex(4) + L".alplugin";
        scratch::WriteFileBytes(path, archive.data(), archive.size());
        return path;
    };
    auto dir = [&] {
        const std::wstring d = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
        paths::CreateDirectories(d);
        return d;
    };

    // Each component staged in its own folder, and the font its font setting defaults to taken from
    // the plugin's own file.
    std::wstring d = dir();
    bool has = false;
    std::vector<std::wstring> names;
    staging::Result r = staging::PluginComponents(
        bringing({{"components/bar.alcomp", Alcomp(true, ToUtf8(fontId))}, {"components/plain.alcomp", Alcomp()}}), d, &names, &has);
    CHECK(has && r.ok && r.plugin == L"0123456789abcdef");
    CHECK(names.size() == 2 && std::find(names.begin(), names.end(), L"bar") != names.end() &&
          std::find(names.begin(), names.end(), L"plain") != names.end());
    CHECK(Exists(d + L"\\components\\bar\\component.alc") && Exists(d + L"\\components\\plain\\component.alc"));
    CHECK(Exists(d + L"\\fonts\\" + fontId + L"\\font.bin") && Exists(d + L"\\fonts\\" + fontId + L"\\file.ini"));

    // A default naming a font the plugin does not carry: the component alone.
    d = dir();
    const std::string elsewhere(64, 'a');
    r = staging::PluginComponents(bringing({{"components/bar.alcomp", Alcomp(true, elsewhere)}}), d, &names, &has);
    CHECK(has && r.ok && names.size() == 1 && !Exists(d + L"\\fonts"));

    // None: nothing, and no error.
    r = staging::PluginComponents(bringing({}), dir(), &names, &has);
    CHECK(!has && !r.ok && r.error.empty() && names.empty());

    // Refused: another file under components/, a component archive packing did not write.
    r = staging::PluginComponents(bringing({{"components/bar.alcomp", Alcomp()}, {"components/notes.txt", "x"}}), dir(), &names, &has);
    CHECK(has && !r.ok && !r.error.empty());
    r = staging::PluginComponents(bringing({{"components/bar.alcomp", Alcomp(false)}}), dir(), &names, &has);
    CHECK(has && !r.ok && !r.error.empty());

    // The id each is installed under: the same for every version, its own for each plugin and name.
    const std::wstring id = PluginComponentId(L"0123456789abcdef", L"bar");
    CHECK(id.size() == 16 && IsComponentId(id) && !IsBuiltInComponent(id));
    CHECK(id == PluginComponentId(L"0123456789abcdef", L"bar"));
    CHECK(id != PluginComponentId(L"0123456789abcdef", L"plain") && id != PluginComponentId(L"fedcba9876543210", L"bar"));
    secure::RemoveTree(scratch);
}

TEST(PluginInstalledIsHeldToWhatWasInstalled) {
    const std::wstring scratch = ScratchDir();
    paths::UseSandbox(scratch + L"\\");
    struct Leave {
        std::wstring dir;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(dir);
        }
    } leave{scratch};
    scratch::PlainTarget t(scratch + L"\\data");
    FakePlugin p;
    const std::wstring id = L"0123456789abcdef";
    store::PluginResult r;
    CHECK(store::CommitPlugin(t, Stage(scratch, Packed(p)), &r) == commit::kOk);
    const std::wstring dir = store::In(t, WallpaperDir(id));
    plugin::Manifest m;
    std::wstring why;
    CHECK(Installed(dir, &m, &why) && m.id == id && m.version == L"1.0.0");

    // The program changed after it was installed: refused, and put back, taken again.
    const std::string program = p.files.at("engine/engine.exe");
    scratch::WriteFileBytes(dir + L"\\engine\\engine.exe", "MZ something else", 17);
    CHECK(!plugin::CheckInstalled(dir, &m, &why) && Contains(why, L"engine/engine.exe"));
    scratch::WriteFileBytes(dir + L"\\engine\\engine.exe", program.data(), program.size());
    CHECK(Installed(dir, &m, &why));

    // plugin.xml rewritten to list another program, and that program put beside it: whole in itself,
    // but not what was installed.
    FakePlugin other = p;
    other.files["engine/engine.exe"] = "MZ another program";
    const std::string xml = other.Manifest();
    scratch::WriteFileBytes(dir + L"\\plugin.xml", xml.data(), xml.size());
    scratch::WriteFileBytes(dir + L"\\engine\\engine.exe", other.files["engine/engine.exe"].data(), other.files["engine/engine.exe"].size());
    CHECK(!plugin::CheckInstalled(dir, &m, &why) && Contains(why, L"plugin.xml"));

    // Installed again, and its record of what was installed lost: refused until it is installed again.
    secure::RemoveTree(dir);
    CHECK(store::CommitPlugin(t, Stage(scratch, Packed(p)), &r) == commit::kOk && !r.skipped);
    CHECK(Installed(dir, &m, &why));
    WallpaperInfo info;
    CHECK(ParseWallpaperInfo(FromUtf8(scratch::ReadText(dir + L"\\wallpaper.ini", 1 << 16)), &info, &why));
    info.sha256.clear();
    const std::string ini = ToUtf8(SerializeWallpaperInfo(info));
    scratch::WriteFileBytes(dir + L"\\wallpaper.ini", ini.data(), ini.size());
    CHECK(!plugin::CheckInstalled(dir, &m, &why) && Contains(why, L"install it again"));
}

TEST(PluginSignatureVouches) {
    const FakePlugin p;
    const std::string xml = p.Manifest();
    const TestKey key, other;
    const std::vector<uint8_t> good = key.Sign(xml), stranger = other.Sign(xml);
    const plugin::Trust trust = key.Trusting();
    std::wstring why;
    plugin::Checked c;
    // Signed by a key the build has: whole, and vouched for.
    CHECK(plugin::CheckArchiveBytes(Pack(xml, &good, p.files), &c, &why, trust) && c.vouched && c.signature == good);
    // By another key, by none, or a signature of something else: as whole, and not vouched for.
    CHECK(plugin::CheckArchiveBytes(Pack(xml, &stranger, p.files), &c, &why, trust) && !c.vouched);
    CHECK(plugin::CheckArchiveBytes(Packed(p), &c, &why, trust) && !c.vouched && c.signature.empty());
    FakePlugin changed = p;
    changed.version = "1.0.1";
    CHECK(plugin::CheckArchiveBytes(Pack(changed.Manifest(), &good, p.files), &c, &why, trust) && !c.vouched);
    std::vector<uint8_t> flipped = good;
    flipped[10] ^= 1;
    CHECK(plugin::CheckArchiveBytes(Pack(xml, &flipped, p.files), &c, &why, trust) && !c.vouched);
    // Known by its plugin.xml, as the plugins released before signing are: vouched for without one.
    plugin::Trust known;
    known.known.push_back(Sha256Of(xml.data(), xml.size()));
    CHECK(plugin::CheckArchiveBytes(Packed(p), &c, &why, known) && c.vouched);
    // Withdrawn: not vouched for, signed or known.
    plugin::Trust withdrawn = trust;
    withdrawn.known = known.known;
    withdrawn.withdrawn = known.known;
    CHECK(plugin::CheckArchiveBytes(Pack(xml, &good, p.files), &c, &why, withdrawn) && !c.vouched);
    // A hash that is not plugin.xml's is not believed.
    const std::vector<uint8_t> bytes(xml.begin(), xml.end());
    CHECK(plugin::Vouched(bytes, Sha256Of(bytes.data(), bytes.size()), {}, known));
    CHECK(!plugin::Vouched(bytes, known.known[0].substr(0, 63) + L"0", {}, known));
    // The build's own list holds no plugin made here.
    CHECK(plugin::CheckArchiveBytes(Pack(xml, &good, p.files), &c, &why) && !c.vouched);
    for (const std::wstring &sha : plugin::Maintainer().known) CHECK(sha.size() == 64);
}

TEST(PluginMaintainerKeyIsTheOneMade) {
    // The key the build trusts is the one plugin_sign printed when it was made, byte for byte, and
    // Windows takes it as a P-256 point: a slip in copying it would leave no plugin vouched for.
    const plugin::Trust &trust = plugin::Maintainer();
    CHECK(trust.keys.size() == 1);
    for (const plugin::Key &k : trust.keys) {
        uint8_t xy[64];
        memcpy(xy, k.x, 32);
        memcpy(xy + 32, k.y, 32);
        CHECK(Sha256Of(xy, sizeof xy) == L"86c7a949bdcee7f0d6a121cb4a9e2536db42742847416825f641e4aaf2632a73");
        BCRYPT_ALG_HANDLE alg = nullptr;
        CHECK(BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0)));
        std::vector<uint8_t> blob(sizeof(BCRYPT_ECCKEY_BLOB) + 64);
        auto *head = reinterpret_cast<BCRYPT_ECCKEY_BLOB *>(blob.data());
        head->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
        head->cbKey = 32;
        memcpy(blob.data() + sizeof(BCRYPT_ECCKEY_BLOB), xy, 64);
        BCRYPT_KEY_HANDLE key = nullptr;
        CHECK(BCRYPT_SUCCESS(BCryptImportKeyPair(alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, blob.data(), static_cast<ULONG>(blob.size()), 0)));
        if (key) BCryptDestroyKey(key);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }
}

TEST(PluginInstalledIsHeldToItsSignatureWhenAsked) {
    const std::wstring scratch = ScratchDir();
    paths::UseSandbox(scratch + L"\\");
    struct Leave {
        std::wstring dir;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(dir);
        }
    } leave{scratch};
    scratch::PlainTarget t(scratch + L"\\data");
    FakePlugin p;
    const std::string xml = p.Manifest();
    const TestKey key;
    const std::vector<uint8_t> sig = key.Sign(xml);
    const plugin::Trust trust = key.Trusting(), none;
    store::PluginResult r;
    CHECK(store::CommitPlugin(t, Stage(scratch, Pack(xml, &sig, p.files)), &r) == commit::kOk);
    const std::wstring dir = store::In(t, WallpaperDir(L"0123456789abcdef"));
    plugin::Manifest m;
    std::wstring why;
    // Asked only of a program that carries a signature: by the plugin.sig kept beside it.
    CHECK(plugin::CheckInstalled(dir, &m, &why, trust, true));
    CHECK(!plugin::CheckInstalled(dir, &m, &why, none, true) && why == plugin::kNotVouched);
    CHECK(plugin::CheckInstalled(dir, &m, &why, none, false));
    // Its plugin.sig gone, or another put in its place: no longer vouched for.
    const std::vector<uint8_t> wrong(64, 1);
    scratch::WriteFileBytes(dir + L"\\plugin.sig", (const char *)wrong.data(), wrong.size());
    CHECK(!plugin::CheckInstalled(dir, &m, &why, trust, true) && why == plugin::kNotVouched);
    DeleteFileW((dir + L"\\plugin.sig").c_str());
    CHECK(!plugin::CheckInstalled(dir, &m, &why, trust, true) && why == plugin::kNotVouched);
    // Known by its plugin.xml, it needs none.
    plugin::Trust known;
    known.known.push_back(Sha256Of(xml.data(), xml.size()));
    CHECK(plugin::CheckInstalled(dir, &m, &why, known, true));
    // Withdrawn, it is started by no build.
    known.withdrawn = known.known;
    CHECK(!plugin::CheckInstalled(dir, &m, &why, known, false) && Contains(why, L"withdrawn"));
}

// How long the check takes before an engine starts, which the logon screen waits for: printed, for
// a program of 64 MB under engine/ -- larger than an engine and the libraries it loads usually are.
TEST(PluginInstalledCheckIsQuick) {
    const std::wstring scratch = ScratchDir();
    paths::UseSandbox(scratch + L"\\");
    struct Leave {
        std::wstring dir;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(dir);
        }
    } leave{scratch};
    scratch::PlainTarget t(scratch + L"\\data");
    FakePlugin p;
    std::string program(64 << 20, '\0');
    for (size_t i = 0; i < program.size(); i += 4096) program[i] = (char)(i * 2654435761u >> 24);
    p.files["engine/engine.exe"] = program;
    store::PluginResult r;
    CHECK(store::CommitPlugin(t, Stage(scratch, Packed(p)), &r) == commit::kOk);
    const std::wstring dir = store::In(t, WallpaperDir(L"0123456789abcdef"));
    plugin::Manifest m;
    std::wstring why;
    double fastest = 1e9;
    for (int i = 0; i < 3; ++i) {
        const auto start = std::chrono::steady_clock::now();
        CHECK(Installed(dir, &m, &why));
        fastest = std::min(fastest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    std::printf("  checking an installed plugin with a 64 MB program takes %.1f ms\n", fastest);
    CHECK(fastest < 2000);
}

// What the uninstaller and the elevated helper end before a plugin's files go: every program running
// from under the directory, and nothing beside it -- a directory whose name only begins the same is
// another directory.
TEST(PluginProgramsAreEndedFromUnderTheirDirectoryOnly) {
    const std::wstring scratch = ScratchDir();
    const std::wstring inside = scratch + L"\\wallpapers", beside = scratch + L"\\wallpapers2";
    paths::CreateDirectories(inside + L"\\0123456789abcdef\\engine\\x64");
    paths::CreateDirectories(beside);
    const std::wstring a = inside + L"\\0123456789abcdef\\engine\\x64\\engine.exe", b = beside + L"\\engine.exe";
    CHECK(CopyFileW(ANIMELOGON_FAKE_ENGINE, a.c_str(), FALSE));
    CHECK(CopyFileW(ANIMELOGON_FAKE_ENGINE, b.c_str(), FALSE));
    // Suspended, they stay until ended, as a parked desktop cover does.
    auto start = [](const std::wstring &exe) {
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        std::wstring line = L"\"" + exe + L"\"";
        if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr,
                            nullptr, &si, &pi))
            return HANDLE(nullptr);
        CloseHandle(pi.hThread);
        return pi.hProcess;
    };
    HANDLE pa = start(a), pb = start(b);
    CHECK(pa && pb);
    int ended = -1;
    CHECK(plugin::EndProcessesIn(inside, 5000, &ended));
    CHECK(ended == 1);
    CHECK(pa && WaitForSingleObject(pa, 0) == WAIT_OBJECT_0);
    CHECK(pb && WaitForSingleObject(pb, 0) == WAIT_TIMEOUT);
    // Nothing left to end: none counted, and an empty directory names none.
    CHECK(plugin::EndProcessesIn(inside, 5000, &ended) && ended == 0);
    CHECK(plugin::EndProcessesIn(L"", 5000, &ended) && ended == 0);
    if (pb) {
        TerminateProcess(pb, 1);
        WaitForSingleObject(pb, 5000);
        CloseHandle(pb);
    }
    if (pa) CloseHandle(pa);
    secure::RemoveTree(scratch);
}
