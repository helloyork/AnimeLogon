// The manifest.json a packed format 2 component carries (manifest.h, alcmanifest.h): what it says of
// the component in each language, reading it back without the component, an import refusing one that
// disagrees, and packing writing it and refusing one written by hand.
#include "check.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alcmanifest.h"
#include "animelogon/manifest.h"
#include "animelogon/package.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "checker.h"

using namespace animelogon;
namespace fs = std::filesystem;

namespace {

// A built-in component as they are written: in Simplified Chinese, with English, Japanese and
// Traditional Chinese tables, a placeholder and a plural.
const wchar_t *const kGreeting = LR"(<meta format="2" lang="zh-CN" name="问候" description="按一天中的时段问候。" author="AnimeLogon" category="text"/>
<settings>
  <color id="color" label="颜色" default="#ffffff"/>
  <choice id="size" label="大小" detail="文字的大小" default="m">
    <option value="s" label="小"/>
    <option value="m" label="中"/>
  </choice>
</settings>
<strings lang="en">
  <string key="问候">Greeting</string>
  <string key="按一天中的时段问候。">Greets you for the time of day.</string>
  <string key="早上好">Good morning</string>
  <string key="还有 {count} 天" one="{count} day to go">{count} days to go</string>
  <string key="大小">Size</string>
  <string key="小">Small</string>
</strings>
<strings lang="ja">
  <string key="问候">あいさつ</string>
  <string key="早上好">おはようございます</string>
  <string key="还有 {count} 天">あと {count} 日</string>
</strings>
<strings lang="zh-Hant">
  <string key="问候">問候</string>
  <string key="早上好">早安</string>
  <string key="还有 {count} 天">還有 {count} 天</string>
</strings>
<div><p>{t("早上好")}</p></div>
)";

std::shared_ptr<const alc::Component> Compile(const std::wstring &text) {
    auto c = std::make_shared<alc::Component>();
    std::wstring error;
    if (!alc::Parse(ToUtf8(text), c.get(), &error)) {
        std::printf("  %ls\n", error.c_str());
        return nullptr;
    }
    return c;
}

// A folder of its own under the temporary folder, removed when the test ends.
struct Folder {
    fs::path path;
    Folder() {
        std::error_code ec;
        static int count = 0;
        path = fs::temp_directory_path(ec) / (L"animelogon-manifest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++count));
        fs::create_directories(path, ec);
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void Write(const fs::path &file, const std::string &text) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream(file, std::ios::binary | std::ios::trunc).write(text.data(), (std::streamsize)text.size());
}

bool HasError(const checker::Result &r, const wchar_t *words) {
    for (const checker::Diagnostic &d : r.report.items())
        if (d.severity == checker::Severity::Error && d.message.find(words) != std::wstring::npos) return true;
    return false;
}

}  // namespace

TEST(TheManifestSaysWhatTheComponentSaysInEachLanguage) {
    const std::string alcText = ToUtf8(kGreeting);
    const auto c = Compile(kGreeting);
    if (!c) { CHECK(false); return; }
    const manifest::Manifest m = alc::ManifestOf(*c, alcText);
    CHECK(m.version == 1 && m.format == 2 && m.lang == L"zh-CN" && m.author == L"AnimeLogon" && m.category == L"text" && m.preview.empty());
    CHECK(m.text.size() == 4);
    if (m.text.size() == 4) {
        CHECK(m.text[0].lang == L"zh-CN" && m.text[0].name == L"问候" && m.text[0].description == L"按一天中的时段问候。");
        CHECK(m.text[1].lang == L"en" && m.text[1].name == L"Greeting" && m.text[1].description == L"Greets you for the time of day.");
        // Japanese has no description of its own: what a Japanese reader sees, English.
        CHECK(m.text[2].lang == L"ja" && m.text[2].name == L"あいさつ" && m.text[2].description == L"Greets you for the time of day.");
        // Traditional Chinese reads the words as written before English.
        CHECK(m.text[3].lang == L"zh-Hant" && m.text[3].name == L"問候" && m.text[3].description == L"按一天中的时段问候。");
    }
    CHECK(m.sha256 == Sha256Of(alcText.data(), alcText.size()) && m.permissions.empty());
    CHECK(m.TextFor(L"ja-JP") == &m.text[2] && m.TextFor(L"zh-Hant") == &m.text[3] && m.TextFor(L"fr") == &m.text[0]);
    // The file, read back without the component.
    const std::string json = alc::PackageManifest(*c, alcText);
    CHECK(json == manifest::Write(m) && json.find("\"manifest\": 1") != std::string::npos && json.back() == '\n');
    manifest::Manifest back;
    std::wstring why;
    CHECK(manifest::Read(json, &back, &why) && manifest::Same(back, m, &why) && back.text[1].name == L"Greeting");
    CHECK(alc::CheckManifest(*c, alcText, json, &why));
    // What it may do, and what it is about.
    const std::string netText = ToUtf8(L"<meta format=\"2\" name=\"Net\"/>\n<permissions><http url=\"https://api.example.com/*\" description=\"x\"/>"
                                       L"<keys key=\"space\" action={Component.nextPage()} description=\"Turn\"/></permissions>\n"
                                       L"<script lang=\"lua\" context=\"service\">\n</script>\n<div><p>x</p></div>");
    alc::Component net;
    CHECK(alc::Parse(netText, &net, &why));
    const manifest::Manifest n = alc::ManifestOf(net, netText);
    CHECK(n.lang.empty() && n.text.size() == 1 && n.text[0].lang.empty() && n.text[0].name == L"Net" && n.text[0].description.empty());
    std::map<std::wstring, std::vector<std::wstring>> about;
    for (const manifest::Permission &p : n.permissions) about[p.id] = p.of;
    CHECK(about.count(L"keys") && about[L"keys"] == std::vector<std::wstring>{L"space"});
    CHECK(about.count(L"network") && about[L"network"] == std::vector<std::wstring>{L"https://api.example.com/*"});
    CHECK(about.count(L"backend") && about[L"backend"].empty());
}

TEST(AManifestThatDisagreesIsRefused) {
    const std::string alcText = ToUtf8(kGreeting);
    const auto c = Compile(kGreeting);
    if (!c) { CHECK(false); return; }
    const std::string json = alc::PackageManifest(*c, alcText);
    std::wstring why;
    auto refused = [&](std::string text, const wchar_t *words) {
        why.clear();
        if (alc::CheckManifest(*c, alcText, text, &why)) return false;
        if (why.find(words) != std::wstring::npos) return true;
        std::printf("  refused for: %ls\n", why.c_str());
        return false;
    };
    auto changed = [&](const std::string &from, const std::string &to) {
        std::string text = json;
        const size_t at = text.find(from);
        if (at != std::string::npos) text.replace(at, from.size(), to);
        return text;
    };
    CHECK(refused(changed("\"Greeting\"", "\"Hello\""), L"the name in en"));
    CHECK(refused(changed("\"category\": \"text\"", "\"category\": \"time\""), L"category"));
    CHECK(refused(changed("\"permissions\": []", "\"permissions\": [{\"id\": \"backend\", \"of\": []}]"), L"permissions"));
    CHECK(refused(changed("\"lang\": \"ja\"", "\"lang\": \"ko\""), L"the languages in \"text\""));
    // Written for another component.alc.
    CHECK(!alc::CheckManifest(*c, alcText + " ", json, &why) && why.find(L"sha256") != std::wstring::npos);
    // Not a manifest at all, or not as this version writes one.
    CHECK(refused("", L"not valid JSON"));
    CHECK(refused("\xEF\xBB\xBF" + json, L"byte order mark"));
    CHECK(refused(changed("\"manifest\": 1", "\"manifest\": 2"), L"later version"));
    CHECK(refused(changed("\"sha256\": \"", "\"sha256\": \"X"), L"64 lowercase hex digits"));
    CHECK(refused("[]", L"is not one JSON object"));
    CHECK(refused(changed("\"author\"", "\"writer\""), L"has no text \"author\""));
    CHECK(refused(json + "{", L"there is more after the object"));
    // A later version's members are passed over.
    CHECK(alc::CheckManifest(*c, alcText, changed("\"format\": 2,", "\"format\": 2, \"store\": {\"tags\": [1, 2.5e3, null, true]},"), &why));
}

TEST(PackingWritesTheManifestAndRefusesOneWrittenByHand) {
    Folder f;
    const fs::path folder = f.path / L"greeting";
    Write(folder / L"component.alc", ToUtf8(kGreeting));
    const checker::Result packed = checker::Pack(folder, f.path / L"greeting.alcomp");
    CHECK(packed.ok());
    package::Reader reader;
    std::wstring why;
    CHECK(reader.Open((f.path / L"greeting.alcomp").wstring(), &why));
    const package::Entry *entry = reader.Find("manifest.json");
    CHECK(entry && entry->kind == package::Kind::Manifest);
    std::vector<uint8_t> bytes;
    if (entry) CHECK(reader.Read(*entry, manifest::kMaxBytes, &bytes, &why));
    const auto c = Compile(kGreeting);
    CHECK(c && std::string(bytes.begin(), bytes.end()) == alc::PackageManifest(*c, ToUtf8(kGreeting)));
    reader.Close();
    // What it packed is what the import takes.
    CHECK(checker::Check(f.path / L"greeting.alcomp").ok());
    // A folder that holds one of its own is not packed, nor checked.
    Write(folder / L"manifest.json", "{\"manifest\": 1}");
    const checker::Result handWritten = checker::Pack(folder, f.path / L"again.alcomp");
    CHECK(!handWritten.ok() && HasError(handWritten, L"manifest.json is written when the component is packed"));
    CHECK(!fs::exists(f.path / L"again.alcomp"));
    CHECK(!checker::Check(folder).ok());
    // A package without one, or with one for something else, is refused as the import refuses it.
    std::vector<uint8_t> zip;
    const std::string alcText = ToUtf8(kGreeting);
    CHECK(package::WriteToMemory({{"component.alc", L"", std::vector<uint8_t>(alcText.begin(), alcText.end())}}, &zip, &why));
    Write(f.path / L"bare.alcomp", std::string(zip.begin(), zip.end()));
    CHECK(HasError(checker::Check(f.path / L"bare.alcomp"), L"the package has no manifest.json"));
    const std::string other = "{\"manifest\": 1}";
    CHECK(package::WriteToMemory({{"component.alc", L"", std::vector<uint8_t>(alcText.begin(), alcText.end())},
                                  {"manifest.json", L"", std::vector<uint8_t>(other.begin(), other.end())}},
                                 &zip, &why));
    Write(f.path / L"wrong.alcomp", std::string(zip.begin(), zip.end()));
    CHECK(HasError(checker::Check(f.path / L"wrong.alcomp"), L"manifest.json has no whole number \"format\""));
    // Only a component archive holds one, and only one.
    package::Kind kind = package::Kind::Theme;
    CHECK(package::Classify("manifest.json", &kind) && kind == package::Kind::Manifest);
    CHECK(!package::WriteToMemory({{"theme.xml", L"", std::vector<uint8_t>{'<', 'x', '/', '>'}},
                                   {"manifest.json", L"", std::vector<uint8_t>(other.begin(), other.end())}},
                                  &zip, &why));
}
