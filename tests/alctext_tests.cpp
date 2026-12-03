// A format 2 component's words in more than one language (alctext.h): <meta lang description>, its
// <strings> tables and what the reader refuses of them, the table each language reads, t() in the
// markup and in both scripts, Locale, and the words the settings app looks up.
#include "check.h"

#include <windows.h>

#include <cstdio>
#include <cwctype>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/alctext.h"
#include "animelogon/backendruntime.h"
#include "animelogon/capabilities.h"
#include "animelogon/components.h"
#include "animelogon/frontruntime.h"
#include "animelogon/i18n.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "boxes.h"

using namespace animelogon;

namespace {

bool Read(const std::wstring &text, alc::Component *out, std::wstring *error = nullptr, const alc::Imports &imports = {}) {
    std::wstring local;
    return alc::Parse(ToUtf8(text), out, error ? error : &local, imports);
}

std::wstring ErrorOf(const std::wstring &text, const alc::Imports &imports = {}) {
    alc::Component c;
    std::wstring error;
    return Read(text, &c, &error, imports) ? std::wstring() : error;
}

bool Fails(const std::wstring &text, const wchar_t *expected, const alc::Imports &imports = {}) {
    const std::wstring error = ErrorOf(text, imports);
    if (error.empty()) {
        std::printf("  read, but should not have: expected %ls\n", expected);
        return false;
    }
    if (error.find(expected) == std::wstring::npos) {
        std::printf("  unexpected error: %ls\n", error.c_str());
        return false;
    }
    return true;
}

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
    if (!Read(text, c.get(), &error)) {
        std::printf("  %ls\n", error.c_str());
        return nullptr;
    }
    return c;
}

const std::wstring kMeta = L"<meta format=\"2\" lang=\"zh-CN\" name=\"测试\"/>\n";

expr::Value Args(std::initializer_list<std::pair<const wchar_t *, expr::Value>> fields) {
    auto t = std::make_shared<expr::Table>();
    for (const auto &[k, v] : fields) t->fields[k] = v;
    return expr::Value::Of(std::move(t));
}

expr::Value Count(double n) { return Args({{L"count", expr::Value::Number(n)}}); }

// A moment of the lock screen in `locale`'s own regional format.
alc::Moment In(const std::wstring &locale) {
    alc::Moment m;
    GetLocalTime(&m.local);
    m.format = StandardFormat(locale);
    m.locked = true;
    return m;
}

std::wstring Drawn(const std::wstring &text, const std::wstring &locale) {
    const auto c = Compile(text);
    if (!c) return L"(did not read)";
    return boxes::Words(alc::Instance(c, {}).Render(In(locale)));
}

}  // namespace

// --- reading ---------------------------------------------------------------------------------------

TEST(StringsAreReadBesideTheComponentsMeta) {
    const auto c = Compile(kGreeting);
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(c->lang == L"zh-CN" && c->description == L"按一天中的时段问候。");
    CHECK(c->strings.size() == 3 && c->strings[0].lang == L"en" && c->strings[1].lang == L"ja" && c->strings[2].lang == L"zh-Hant");
    const alc::StringEntry *days = c->strings[0].Find(L"还有 {count} 天");
    CHECK(days && days->text == L"{count} days to go" && days->forms.size() == 1 && days->forms.at(L"one") == L"{count} day to go");
    CHECK(c->strings[1].Find(L"大小") == nullptr && c->strings[0].entries.size() == 6);
    // A component written without a language or a description has neither.
    alc::Component plain;
    CHECK(Read(L"<meta format=\"2\" name=\"x\"/><div><p>x</p></div>", &plain) && plain.lang.empty() && plain.description.empty());
}

TEST(StringsAreTrimmedDecodedAndJoinedOverLines) {
    alc::Component c;
    CHECK(Read(kMeta + L"<strings lang=\"en\">\n  <!-- a note -->\n"
                       L"  <string key=\"a &amp; b\" one=\"  one\n   line  \">\n     x &lt; y\n     and z  </string>\n"
                       L"  <string key=\"two  spaces\">kept  as  written</string>\n"
                       L"</strings>\n<div><p>x</p></div>",
               &c));
    CHECK(c.strings.size() == 1 && c.strings[0].entries.size() == 2);
    const alc::StringEntry *e = c.strings[0].Find(L"a & b");
    CHECK(e && e->text == L"x < y and z" && e->forms.at(L"one") == L"one line");
    CHECK(c.strings[0].Find(L"two  spaces") && c.strings[0].Find(L"two  spaces")->text == L"kept  as  written");
}

TEST(StringsChecksSayWhatIsWrongAndWhere) {
    const std::wstring div = L"<div><p>x</p></div>";
    // <meta lang> and <meta description>.
    CHECK(Fails(L"<meta format=\"2\" lang=\"english\" name=\"x\"/>" + div, L"<meta lang> is a BCP 47 language tag"));
    CHECK(Fails(L"<meta format=\"2\" lang=\"zh_CN\" name=\"x\"/>" + div, L"<meta lang> is a BCP 47 language tag"));
    CHECK(Fails(L"<meta format=\"2\" name=\"x\" description=\"\"/>" + div, L"<meta description> is plain text of 1 to 200 characters"));
    CHECK(Fails(L"<meta format=\"2\" name=\"x\" description=\"" + std::wstring(201, L'a') + L"\"/>" + div, L"1 to 200 characters"));
    CHECK(Fails(L"<meta format=\"2\" name=\"x\" description=\"two&#10;lines\"/>" + div, L"on one line"));
    alc::Component c;
    CHECK(Read(L"<meta format=\"2\" lang=\"zh-Hant-TW\" name=\"x\" description=\"" + std::wstring(200, L'a') + L"\"/>" + div, &c));
    // The tables: their language, one each, unique keys, the words written out.
    CHECK(Fails(kMeta + L"<strings><string key=\"a\">b</string></strings>" + div, L"<strings> names the language of its words"));
    CHECK(Fails(kMeta + L"<strings lang=\"en-\"><string key=\"a\">b</string></strings>" + div, L"<strings lang> is a BCP 47 language tag"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"a\">b</string></strings>\n<strings lang=\"EN\"><string key=\"a\">c</string></strings>" + div,
                L"line 3: <strings lang=\"EN\"> is the second table for en"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\">\n<string key=\"a\">b</string>\n<string key=\"a\">c</string></strings>" + div,
                L"line 4: the key \"a\" is in this table twice"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"\">b</string></strings>" + div, L"a <string> names its key"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string>b</string></strings>" + div, L"a <string> names its key"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"a\"/></strings>" + div, L"has its words between"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"a\">   </string></strings>" + div, L"the words of \"a\" is empty"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"a\">x <b>y</b></string></strings>" + div, L"write < in them as &lt;"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"a\">x & y</string></strings>" + div, L"a bare '&'"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><text key=\"a\">b</text></strings>" + div, L"<strings> holds <string key=\"...\">words</string>, not <text>"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\">words</strings>" + div, L"<strings> holds <string"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"a\" other=\"x\">b</string></strings>" + div, L"are the plural form other"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"a\" note=\"x\">b</string></strings>" + div, L"<string> has no attribute note"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"a\" one={x}>b</string></strings>" + div, L"is written out, not computed"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"a\" one=\"\">b</string></strings>" + div, L"the form one of \"a\" is empty"));
    // A component with tables says the language it is written in.
    CHECK(Fails(L"<meta format=\"2\" name=\"x\"/>\n<strings lang=\"en\"><string key=\"a\">b</string></strings>" + div,
                L"line 2: a component with <strings> says the language it is written in"));
    // A translation fills in only the placeholders of the words it translates: the key, or the words
    // of the table in the component's own language.
    CHECK(Fails(kMeta + L"<strings lang=\"en\">\n<string key=\"还有 {count} 天\">{n} days</string></strings>" + div,
                L"line 3: {n} in the en words of \"还有 {count} 天\" is not in the words they translate"));
    CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"还有 {count} 天\" one=\"{days} day\">{count} days</string></strings>" + div,
                L"{days} in the en words"));
    CHECK(Read(kMeta + L"<strings lang=\"zh-CN\"><string key=\"days.left\">还有 {count} 天</string></strings>"
                       L"<strings lang=\"en\"><string key=\"days.left\" one=\"{count} day\">{count} days</string></strings>" + div,
               &c));
    CHECK(Fails(kMeta + L"<strings lang=\"zh-CN\"><string key=\"days.left\">还有 {count} 天</string></strings>"
                        L"<strings lang=\"en\"><string key=\"days.left\">{n} days</string></strings>" + div,
                L"{n} in the en words of \"days.left\""));
    // Plural forms are those the table's language has (Windows' ICU says which).
    if (alc::HasPluralRules()) {
        CHECK(Fails(kMeta + L"<strings lang=\"ja\"><string key=\"还有 {count} 天\" one=\"x\">あと {count} 日</string></strings>" + div,
                    L"<string one> is not a plural form of ja, which has other"));
        CHECK(Fails(kMeta + L"<strings lang=\"en\"><string key=\"还有 {count} 天\" few=\"x\">{count} days</string></strings>" + div,
                    L"<string few> is not a plural form of en, which has one, other"));
        CHECK(Read(kMeta + L"<strings lang=\"pl\"><string key=\"还有 {count} 天\" one=\"{count} dzień\" few=\"{count} dni\" many=\"{count} dni\">"
                           L"{count} dnia</string></strings>" + div,
                   &c));
    } else {
        std::printf("  (Windows' ICU is not here: plural forms are not checked against the language)\n");
    }
    // Where tables may be: at the top of the file, after <meta>; a table imported whole.
    CHECK(Fails(L"<strings lang=\"en\"><string key=\"a\">b</string></strings>" + kMeta + div, L"must start with <meta"));
    CHECK(Fails(kMeta + L"<div><strings lang=\"en\"><string key=\"a\">b</string></strings></div>", L"<strings> belongs at the top of the file"));
    const alc::Imports one = [](const std::wstring &name, std::string *utf8, std::wstring *) {
        if (name != L"ja.alc") return false;
        *utf8 = "<string key=\"a\">b</string>\n";
        return true;
    };
    CHECK(Fails(kMeta + L"<strings lang=\"ja\"><import file=\"ja.alc\"/></strings>" + div, L"a <strings> table is imported whole", one));
}

TEST(StringsMayComeFromAFileTheComponentImports) {
    const std::map<std::wstring, std::string> files = {
        {L"strings-ja.alc", "<strings lang=\"ja\">\n  <string key=\"问候\">あいさつ</string>\n</strings>\n"},
        {L"strings-bad.alc", "<strings lang=\"ja\">\n  <string key=\"a\">b</string>\n  <string key=\"a\">c</string>\n</strings>\n"}};
    const alc::Imports imports = [&files](const std::wstring &name, std::string *utf8, std::wstring *) {
        const auto it = files.find(name);
        if (it == files.end()) return false;
        *utf8 = it->second;
        return true;
    };
    alc::Component c;
    std::wstring error;
    CHECK(Read(kMeta + L"<import file=\"strings-ja.alc\"/>\n<div><p>{t(\"问候\")}</p></div>", &c, &error, imports));
    CHECK(c.strings.size() == 1 && c.strings[0].lang == L"ja" && c.strings[0].Find(L"问候"));
    CHECK(c.imports == std::vector<std::wstring>{L"strings-ja.alc"});
    // What is wrong in it is said where it is.
    CHECK(Fails(kMeta + L"<import file=\"strings-bad.alc\"/>\n<div><p>x</p></div>", L"strings-bad.alc:3: the key \"a\" is in this table twice", imports));
}

// --- choosing a table -----------------------------------------------------------------------------

TEST(TablesAreChosenByLanguageScriptAndRegion) {
    const auto c = Compile(kGreeting);
    if (!c) { CHECK(false); return; }
    auto resolved = [&](const wchar_t *language) { return alc::ResolvedLanguage(*c, language); };
    // Traditional Chinese for Taiwan, Hong Kong and Macao; Simplified for the mainland and Singapore.
    CHECK(resolved(L"zh-TW") == L"zh-Hant" && resolved(L"zh-HK") == L"zh-Hant" && resolved(L"zh-MO") == L"zh-Hant");
    CHECK(resolved(L"zh-Hant-TW") == L"zh-Hant" && resolved(L"zh-Hant") == L"zh-Hant");
    CHECK(resolved(L"zh-CN") == L"zh-CN" && resolved(L"zh-SG") == L"zh-CN" && resolved(L"zh-Hans") == L"zh-CN" && resolved(L"zh") == L"zh-CN");
    CHECK(resolved(L"ja-JP") == L"ja" && resolved(L"ja") == L"ja" && resolved(L"en-GB") == L"en" && resolved(L"en_US") == L"en");
    // A language it has no table for reads English, then the words as written.
    CHECK(resolved(L"fr-FR") == L"en" && resolved(L"") == L"en");
    CHECK((alc::TableOrder(*c, L"ja-JP") == std::vector<int>{1, 0, alc::kWritten}));
    CHECK((alc::TableOrder(*c, L"zh-TW") == std::vector<int>{2, alc::kWritten, 0}));
    CHECK((alc::TableOrder(*c, L"zh-CN") == std::vector<int>{alc::kWritten, 2, 0}));

    // A Japanese reader of a component with only an English table reads English.
    alc::Component english;
    CHECK(Read(kMeta + L"<strings lang=\"en\"><string key=\"问候\">Greeting</string></strings><div><p>x</p></div>", &english));
    CHECK(alc::ResolvedLanguage(english, L"ja-JP") == L"en");
    // Traditional Chinese asked of a component that has Simplified only.
    alc::Component simplified;
    CHECK(Read(L"<meta format=\"2\" lang=\"en\" name=\"Hi\"/><strings lang=\"zh-Hans\"><string key=\"Hi\">你好</string></strings>"
               L"<div><p>x</p></div>",
               &simplified));
    CHECK(alc::ResolvedLanguage(simplified, L"zh-TW") == L"zh-Hans" && alc::ResolvedLanguage(simplified, L"fr") == L"en");
    // The same region first, then the language alone, then any region.
    alc::Component regions;
    CHECK(Read(L"<meta format=\"2\" lang=\"ja\" name=\"x\"/><strings lang=\"en-GB\"><string key=\"x\">colour</string></strings>"
               L"<strings lang=\"en\"><string key=\"x\">color</string></strings><strings lang=\"en-AU\"><string key=\"x\">colour, mate</string></strings>"
               L"<div><p>x</p></div>",
               &regions));
    CHECK(alc::ResolvedLanguage(regions, L"en-GB") == L"en-GB" && alc::ResolvedLanguage(regions, L"en-US") == L"en" &&
          alc::ResolvedLanguage(regions, L"en-AU") == L"en-AU" && alc::ResolvedLanguage(regions, L"ja-JP") == L"ja");
    CHECK(alc::IsLanguageTag(L"sr-Latn-RS") && alc::IsLanguageTag(L"de-CH-1996") && alc::IsLanguageTag(L"es-419"));
    CHECK(!alc::IsLanguageTag(L"x") && !alc::IsLanguageTag(L"en_GB") && !alc::IsLanguageTag(L"en--GB") && !alc::IsLanguageTag(L"english"));
    CHECK(alc::SameLanguageTag(L"zh-TW", L"zh-Hant-TW") && alc::SameLanguageTag(L"EN-gb", L"en-GB") && !alc::SameLanguageTag(L"zh-TW", L"zh-HK"));
}

TEST(AMissingWordIsLookedForDownTheSameTables) {
    const auto c = Compile(kGreeting);
    if (!c) { CHECK(false); return; }
    const expr::Value none;
    // Japanese has no 大小: English has; nobody has 中, which reads as written.
    CHECK(alc::Words(*c, L"ja-JP", L"早上好", none) == L"おはようございます");
    CHECK(alc::Words(*c, L"ja-JP", L"大小", none) == L"Size" && alc::Words(*c, L"ja-JP", L"中", none) == L"中");
    // Traditional Chinese without 大小 reads the Simplified words written before English.
    CHECK(alc::Words(*c, L"zh-TW", L"大小", none) == L"大小" && alc::Words(*c, L"zh-HK", L"早上好", none) == L"早安");
    CHECK(alc::Words(*c, L"de-DE", L"早上好", none) == L"Good morning" && alc::Words(*c, L"zh-CN", L"早上好", none) == L"早上好");
    alc::Found found;
    CHECK(alc::FindText(*c, L"ja", L"大小", &found) && found.lang == L"en" && found.entry->text == L"Size");
    CHECK(!alc::FindText(*c, L"zh-CN", L"大小", &found) && found.lang == L"zh-CN" && !found.entry);
    // A key that is not text: a number reads as Lua writes it; anything else is nil.
    CHECK(alc::Translate(*c, L"en", expr::Value::Number(3), none).string() == L"3");
    CHECK(alc::Translate(*c, L"en", expr::Value::Boolean(true), none).nil());
}

// --- placeholders and plurals ---------------------------------------------------------------------

TEST(PlaceholdersAreFilledFromTheArguments) {
    CHECK((alc::Placeholders(L"{count} of {total}, {count} again; {1} {} {a b} {x_1}") == std::vector<std::wstring>{L"count", L"total", L"x_1"}));
    CHECK(alc::Fill(L"{a} and {b} {c}", Args({{L"a", expr::Value::Number(1)}, {L"c", expr::Value::String(L"z")}})) == L"1 and {b} z");
    CHECK(alc::Fill(L"{a}", expr::Value()) == L"{a}" && alc::Fill(L"{{a}}", Args({{L"a", expr::Value::Number(2.5)}})) == L"{2.5}");
    const auto c = Compile(kGreeting);
    if (!c) { CHECK(false); return; }
    CHECK(alc::Words(*c, L"zh-CN", L"还有 {count} 天", Count(4)) == L"还有 4 天");
    CHECK(alc::Words(*c, L"zh-TW", L"还有 {count} 天", Count(4)) == L"還有 4 天");
}

// t() is nil past expr::kMaxString characters, as every string an expression makes, found out while
// it is being filled in; the scripts' t() and the settings app's words have no such limit.
TEST(TranslationLongerThanAnExpressionsStringIsNil) {
    std::wstring out;
    CHECK(alc::Fill(L"{a}-{a}", Args({{L"a", expr::Value::String(L"xyz")}}), 7, &out) && out == L"xyz-xyz");
    CHECK(!alc::Fill(L"{a}-{a}", Args({{L"a", expr::Value::String(L"xyz")}}), 6, &out));
    CHECK(!alc::Fill(L"abcdefgh", expr::Value(), 7, &out) && alc::Fill(L"abcdefgh", expr::Value(), 8, &out) && out == L"abcdefgh");
    const auto c = Compile(kGreeting);
    if (!c) { CHECK(false); return; }
    std::wstring key;
    for (int i = 0; i < 100; ++i) key += L"{a}";
    const expr::Value wide = Args({{L"a", expr::Value::String(std::wstring(41, L'x'))}});
    const expr::Value fits = Args({{L"a", expr::Value::String(std::wstring(40, L'x'))}});
    CHECK(alc::Translate(*c, L"en", expr::Value::String(key), wide).nil());
    CHECK(alc::Translate(*c, L"en", expr::Value::String(key), fits).string().size() == 4000);
    CHECK(alc::Words(*c, L"en", key, wide).size() == 4100);
}

TEST(PluralFormsFollowTheLanguagesRules) {
    const auto c = Compile(kGreeting);
    if (!c) { CHECK(false); return; }
    alc::Component pl;
    CHECK(Read(kMeta + L"<strings lang=\"pl\"><string key=\"还有 {count} 天\" one=\"{count} dzień\" few=\"{count} dni (few)\" many=\"{count} dni (many)\">"
                       L"{count} dnia</string></strings>"
                       L"<strings lang=\"ru\"><string key=\"还有 {count} 天\" one=\"{count} день\" few=\"{count} дня\" many=\"{count} дней\">"
                       L"{count} дня (other)</string></strings><div><p>x</p></div>",
               &pl));
    if (!alc::HasPluralRules()) {
        // Without ICU every count reads the body.
        std::printf("  (Windows' ICU is not here: only the body is checked)\n");
        CHECK(alc::Words(*c, L"en", L"还有 {count} 天", Count(1)) == L"1 days to go");
        return;
    }
    CHECK((alc::PluralCategories(L"en") == std::vector<std::wstring>{L"one", L"other"}));
    CHECK((alc::PluralCategories(L"ja") == std::vector<std::wstring>{L"other"}));
    CHECK((alc::PluralCategories(L"pl") == std::vector<std::wstring>{L"one", L"few", L"many", L"other"}));
    // English: one and other.
    CHECK(alc::Words(*c, L"en-US", L"还有 {count} 天", Count(1)) == L"1 day to go");
    CHECK(alc::Words(*c, L"en-US", L"还有 {count} 天", Count(3)) == L"3 days to go");
    CHECK(alc::Words(*c, L"en-US", L"还有 {count} 天", Count(0)) == L"0 days to go");
    CHECK(alc::Words(*c, L"en-US", L"还有 {count} 天", Args({{L"count", expr::Value::String(L"1")}})) == L"1 day to go");
    CHECK(alc::Words(*c, L"en-US", L"还有 {count} 天", expr::Value()) == L"{count} days to go");
    // Japanese: other alone.
    CHECK(alc::Words(*c, L"ja-JP", L"还有 {count} 天", Count(1)) == L"あと 1 日");
    // Polish and Russian: one, few, many, and other for fractions.
    CHECK(alc::Words(pl, L"pl-PL", L"还有 {count} 天", Count(1)) == L"1 dzień");
    CHECK(alc::Words(pl, L"pl-PL", L"还有 {count} 天", Count(3)) == L"3 dni (few)");
    CHECK(alc::Words(pl, L"pl-PL", L"还有 {count} 天", Count(5)) == L"5 dni (many)");
    CHECK(alc::Words(pl, L"pl-PL", L"还有 {count} 天", Count(22)) == L"22 dni (few)");
    CHECK(alc::Words(pl, L"pl-PL", L"还有 {count} 天", Count(1.5)) == L"1.5 dnia");
    CHECK(alc::Words(pl, L"ru-RU", L"还有 {count} 天", Count(21)) == L"21 день");
    CHECK(alc::Words(pl, L"ru-RU", L"还有 {count} 天", Count(2)) == L"2 дня");
    CHECK(alc::Words(pl, L"ru-RU", L"还有 {count} 天", Count(11)) == L"11 дней");
    CHECK(alc::PluralCategory(L"ru", 2.5) == L"other");
}

// --- t() and Locale in the markup -------------------------------------------------------------------

TEST(TheMarkupCallsTInTheLockScreensLanguage) {
    std::wstring text = kGreeting;
    text = text.substr(0, text.find(L"<div>")) +
           L"<div><p>{t(\"早上好\")}</p><p>{t(\"还有 {count} 天\", {count = 1})}</p><p>{t(\"还有 {count} 天\", {count = Settings.n})}</p>"
           L"{@const key = \"问\" .. \"候\"}<p>{t(key)}</p><p>{t(3)} {t(\"中\")}</p></div>";
    text.replace(text.find(L"<settings>"), 10, L"<settings><number id=\"n\" label=\"n\" default=\"5\" min=\"0\" max=\"9\"/>");
    CHECK(Drawn(text, L"en-US") == L"Good morning|1 day to go|5 days to go|Greeting|3 中");
    CHECK(Drawn(text, L"ja-JP") == L"おはようございます|あと 1 日|あと 5 日|あいさつ|3 中");
    CHECK(Drawn(text, L"zh-TW") == L"早安|還有 1 天|還有 5 天|問候|3 中");
    CHECK(Drawn(text, L"zh-CN") == L"早上好|还有 1 天|还有 5 天|问候|3 中");
    // t names nothing of its own: a block's names are still the markup's to choose.
    const std::wstring locals = kMeta + L"<strings lang=\"en\"><string key=\"a\">A</string></strings>"
                                        L"<div>{#each {'x', 'y'} as t}<p>{t} {t(\"a\")}</p>{/each}{@const t = 'z'}<p>{t}</p></div>";
    CHECK(Drawn(locals, L"en-US") == L"x A|y A|z");
    // Read as a value, t is refused; and it names nothing a script may set.
    CHECK(Fails(kMeta + L"<div><p>{t}</p></div>", L"t is the function that gives the component's words"));
    CHECK(Fails(kMeta + L"<var><number id=\"t\" default=\"1\"/></var><script lang=\"lua\">\n</script><div><p>x</p></div>",
                L"t is a reserved name"));
    CHECK(Fails(kMeta + L"<div><p>{t('a', 'b', 'c')}</p></div>", L"wrong number of arguments to t"));
}

TEST(LocaleSaysTheLanguageAndTheRegionsWays) {
    const ClockStyle automatic;
    alc::LocaleInfo us = alc::LocaleOf(StandardFormat(L"en-US"), automatic);
    CHECK(us.language == L"en-US" && us.region == L"US" && us.hour12 && us.firstWeekday == 7 && us.units == L"us");
    alc::LocaleInfo gb = alc::LocaleOf(StandardFormat(L"en-GB"), automatic);
    CHECK(gb.language == L"en-GB" && gb.region == L"GB" && !gb.hour12 && gb.firstWeekday == 1 && gb.units == L"metric");
    alc::LocaleInfo cn = alc::LocaleOf(StandardFormat(L"zh-CN"), automatic);
    CHECK(cn.region == L"CN" && !cn.hour12 && cn.firstWeekday == 1 && cn.units == L"metric");
    // The clock's own setting decides the hours.
    ClockStyle twelve;
    twelve.hours = ClockHours::H12;
    ClockStyle twentyFour;
    twentyFour.hours = ClockHours::H24;
    CHECK(alc::LocaleOf(StandardFormat(L"en-GB"), twelve).hour12 && !alc::LocaleOf(StandardFormat(L"en-US"), twentyFour).hour12);
    // What a component reads, and what comes back through a sandbox's messages.
    const auto c = Compile(kGreeting);
    if (!c) { CHECK(false); return; }
    const expr::Value v = alc::LocaleValue(gb, c.get());
    const expr::Table *t = v.table();
    CHECK(t && t->Field(L"language").string() == L"en-GB" && t->Field(L"resolved").string() == L"en" && t->Field(L"region").string() == L"GB");
    CHECK(t && t->Field(L"hour12").type() == expr::Value::Type::Boolean && !t->Field(L"hour12").boolean());
    CHECK(t && t->Field(L"firstWeekday").number() == 1 && t->Field(L"units").string() == L"metric");
    CHECK(alc::LocaleValue(gb, nullptr).table()->Field(L"resolved").nil());
    const alc::LocaleInfo back = alc::LocaleFrom(alc::LocaleValue(us, nullptr));
    CHECK(back.language == us.language && back.region == us.region && back.hour12 && back.firstWeekday == 7 && back.units == L"us");
    // In the markup, beside Time.language.
    const std::wstring markup = std::wstring(kGreeting).substr(0, std::wstring(kGreeting).find(L"<div>")) +
                                L"<div><p>{Locale.language} {Locale.resolved} {Locale.region} {Locale.hour12} {Locale.firstWeekday} "
                                L"{Locale.units} {Time.language}</p></div>";
    CHECK(Drawn(markup, L"ja-JP") == L"ja-JP ja JP false 7 metric ja-JP");
    CHECK(Drawn(markup, L"fr-FR") == L"fr-FR en FR false 1 metric fr-FR");
    CHECK(Drawn(markup, L"zh-HK").find(L"zh-HK zh-Hant HK") == 0);
}

// --- t() and Locale in the scripts ---------------------------------------------------------------

TEST(TheInterfaceScriptCallsTAndReadsLocale) {
    const std::wstring component = std::wstring(kGreeting).substr(0, std::wstring(kGreeting).find(L"<div>")) +
                                   L"<script lang=\"lua\">\n</script>\n<div><p>{morning}</p></div>";
    std::vector<front::Message> sent;
    front::Runtime runtime{7, [&](const front::Message &m) { sent.push_back(m); }, [] { return 100.0; }};
    front::Message m;
    m.kind = front::Kind::Start;
    m.component = L"c1";
    m.alc = ToUtf8(component);
    m.source =
        "morning = t('早上好')\n"
        "left = t('还有 {count} 天', {count = 1})\n"
        "local key = '问' .. '候'\n"
        "name = t(key)\n"
        "where = Locale.language .. ' ' .. Locale.resolved .. ' ' .. tostring(Locale.hour12) .. ' ' .. Locale.firstWeekday\n"
        "local t = 'mine'\n"
        "shadowed = t\n"
        "set = select(2, pcall(function() _G.t = 1 end))\n"
        "write = select(2, pcall(function() Locale.language = 'x' end))\n";
    m.line = 1;
    m.instructions = 2'000'000;
    m.memory = 16ull * 1024 * 1024;
    m.locked = true;
    m.locale = alc::LocaleValue(alc::LocaleOf(StandardFormat(L"en-GB"), ClockStyle{}), nullptr);
    front::PlacementScript p;
    p.instance = 7;
    p.watch = {L"morning", L"left", L"name", L"where", L"shadowed", L"set", L"write"};
    CHECK(runtime.Start(m, p));
    auto shown = [&](const wchar_t *name) {
        const auto it = runtime.Shown().find(name);
        return it == runtime.Shown().end() ? std::wstring(L"(none)") : expr::ToText(it->second);
    };
    CHECK(shown(L"morning") == L"Good morning" && shown(L"name") == L"Greeting" && shown(L"shadowed") == L"mine");
    CHECK(shown(L"left") == (alc::HasPluralRules() ? L"1 day to go" : L"1 days to go"));
    CHECK(shown(L"where") == L"en-GB en false 1");
    CHECK(shown(L"set").find(L"t is a reserved name") != std::wstring::npos);
    CHECK(shown(L"write").find(L"Locale is read-only") != std::wstring::npos);
    for (const front::Message &x : sent)
        if (x.kind == front::Kind::Failed) std::printf("  failed: %ls\n", x.text.c_str());
}

TEST(TheServiceScriptCallsTAndReadsLocale) {
    const std::wstring component = std::wstring(kGreeting).substr(0, std::wstring(kGreeting).find(L"<div>")) +
                                   L"<script lang=\"lua\" context=\"service\">\n</script>\n<div><p>x</p></div>";
    std::vector<backend::Message> sent;
    backend::Runtime runtime{[&](const backend::Message &m) { sent.push_back(m); }, [] { return 100.0; }};
    backend::Message m;
    m.kind = backend::Kind::Start;
    m.component = L"c1";
    m.bytes = ToUtf8(component);
    m.source = "function Service.say(n) return t('还有 {count} 天', {count = n}) .. ' / ' .. t('早上好') .. ' / ' .. Locale.resolved end\n"
               "function Service.set() local ok, why = pcall(function() t = 2 end) return why end\n";
    m.line = 1;
    m.instructions = 2'000'000;
    m.memory = 32ull * 1024 * 1024;
    m.locked = true;
    m.locale = alc::LocaleValue(alc::LocaleOf(StandardFormat(L"ja-JP"), ClockStyle{}), nullptr);
    CHECK(runtime.Start(m));
    backend::Message call;
    call.kind = backend::Kind::Call;
    call.id = 1;
    call.function = L"say";
    call.values = {expr::Value::Number(2)};
    runtime.Take(call);
    call.id = 2;
    call.function = L"set";
    call.values.clear();
    runtime.Take(call);
    std::map<uint64_t, backend::Message> replies;
    for (const backend::Message &x : sent)
        if (x.kind == backend::Kind::Reply) replies[x.id] = x;
    CHECK(replies.count(1) && replies[1].ok && replies[1].values.size() == 1 && replies[1].values[0].string() == L"あと 2 日 / おはようございます / ja");
    CHECK(replies.count(2) && replies[2].values.size() == 1 && replies[2].values[0].string().find(L"t is a reserved name") != std::wstring::npos);
    // Through the wire as through the parent: Locale goes with Start and Run.
    backend::Message back;
    CHECK(backend::Decode(backend::Encode(m), &back) && alc::LocaleFrom(back.locale).language == L"ja-JP");
    front::Message f;
    f.kind = front::Kind::Start;
    f.locale = m.locale;
    front::Message fback;
    CHECK(front::Decode(front::Encode(f), &fback) && alc::LocaleFrom(fback.locale).firstWeekday == 7);
}

// --- what the settings app shows ---------------------------------------------------------------------

TEST(TheSettingsAppLooksAComponentsWordsUpInItsOwnLanguage) {
    // A component of somebody's: written in Simplified Chinese, with English and Japanese tables.
    const auto c = Compile(std::wstring(L"<meta format=\"2\" lang=\"zh-CN\" name=\"天气\" description=\"显示天气。\"/>\n"
                                         L"<settings><color id=\"color\" label=\"颜色\" default=\"#ffffff\"/>"
                                         L"<toggle id=\"rain\" label=\"下雨提醒\" default=\"true\"/></settings>\n"
                                         L"<strings lang=\"en\"><string key=\"天气\">Weather</string><string key=\"显示天气。\">Shows the weather.</string>"
                                         L"<string key=\"下雨提醒\">Rain alert</string></strings>\n"
                                         L"<strings lang=\"ja\"><string key=\"天气\">天気</string></strings>\n<div><p>x</p></div>"));
    if (!c) { CHECK(false); return; }
    const i18n::Lang before = i18n::Current();
    // AnimeLogon's own words for a label the component has no translation of (res/locales label.*).
    i18n::UseText(i18n::Lang::En, R"({"label.颜色": "Color"})", "{}");
    CHECK(alc::InterfaceText(*c, L"天气") == L"Weather" && alc::InterfaceText(*c, L"显示天气。") == L"Shows the weather.");
    CHECK(alc::InterfaceText(*c, L"颜色") == L"Color" && alc::InterfaceText(*c, L"下雨提醒") == L"Rain alert");
    CHECK(alc::InterfaceText(*c, L"别的") == L"别的" && alc::InterfaceText(*c, L"").empty());
    i18n::UseText(i18n::Lang::Ja, R"({"label.颜色": "色"})", "{}");
    CHECK(alc::InterfaceText(*c, L"天气") == L"天気" && alc::InterfaceText(*c, L"显示天气。") == L"Shows the weather.");
    CHECK(alc::InterfaceText(*c, L"颜色") == L"色" && alc::InterfaceText(*c, L"下雨提醒") == L"Rain alert");
    i18n::UseText(i18n::Lang::ZhHant, R"({"label.颜色": "顏色"})", "{}");
    CHECK(alc::InterfaceText(*c, L"天气") == L"天气" && alc::InterfaceText(*c, L"颜色") == L"顏色");
    i18n::UseText(i18n::Lang::ZhHans, "{}", "{}");
    CHECK(alc::InterfaceText(*c, L"天气") == L"天气" && alc::InterfaceText(*c, L"颜色") == L"颜色");
    i18n::Use(before);
}

TEST(TheTextsTheSettingsAppTranslatesAreListed) {
    const auto c = Compile(LR"(<meta format="2" lang="zh-CN" name="待办" description="列出要做的事。"/>
<settings>
  <toggle id="done" label="显示已完成" detail="划掉的也显示" default="true"/>
  <choice id="order" label="顺序" default="new">
    <option value="new" label="最新在前"/>
    <option value="old" label="最早在前"/>
  </choice>
  <group id="look" label="外观">
    <color id="ink" label="颜色" default="#ffffff"/>
  </group>
  <properties>
    <shadow/>
  </properties>
</settings>
<feed>
  <note text="写下要做的事。"/>
  <list id="tasks" label="任务" detail="每行一件">
    <text id="title" label="标题"/>
    <choice id="when" label="时间"><option value="today" label="今天"/></choice>
  </list>
</feed>
<permissions>
  <keys key="space" action={Component.nextPage()} description="翻页"/>
  <http url="https://api.example.com/*" description="同步任务"/>
</permissions>
<script lang="lua" context="service">
</script>
<namespace name="you.todo">
  <action name="set" handler={Service.set} description="设置任务"/>
  <event name="ticked" description="勾选时"/>
</namespace>
<div label="列表" extend="shadow"><p>{Settings.order}</p></div>
)");
    if (!c) { CHECK(false); return; }
    const std::vector<std::wstring> expected = {L"待办", L"列出要做的事。", L"显示已完成", L"划掉的也显示", L"顺序", L"最新在前", L"最早在前",
                                                L"颜色", L"外观", L"列表", L"写下要做的事。", L"任务", L"每行一件", L"标题", L"时间",
                                                L"今天", L"翻页", L"同步任务", L"设置任务", L"勾选时"};
    const std::vector<std::wstring> texts = alc::Texts(*c);
    CHECK(texts == expected);
    if (texts != expected)
        for (const std::wstring &t : texts) std::printf("  %ls\n", t.c_str());
}

TEST(ThePermissionsAreToldInTheSettingsAppsLanguage) {
    // What a declaration is for, in the component's own words, translated; addresses as they are.
    const auto net = Compile(L"<meta format=\"2\" lang=\"zh-CN\" name=\"x\"/>\n<permissions><http url=\"https://api.example.com/*\" "
                             L"description=\"读取天气\"/></permissions>\n<script lang=\"lua\" context=\"service\">\n</script>\n"
                             L"<strings lang=\"en\"><string key=\"读取天气\">Reads the weather</string></strings>\n<div><p>x</p></div>");
    if (!net) { CHECK(false); return; }
    const i18n::Lang before = i18n::Current();
    const auto said = [&](const std::wstring &w) { return alc::InterfaceText(*net, w); };
    auto network = [&] {
        for (const alc::Capability &cap : alc::CapabilitiesOf(*net, said))
            if (cap.id == "network") return cap.details;
        return std::vector<std::wstring>{};
    };
    i18n::UseText(i18n::Lang::En, "{}", "{}");
    CHECK(network() == std::vector<std::wstring>{L"https://api.example.com/*\tReads the weather"});
    i18n::UseText(i18n::Lang::ZhHans, "{}", "{}");
    CHECK(network() == std::vector<std::wstring>{L"https://api.example.com/*\t读取天气"});
    i18n::Use(before);
}

TEST(EveryBuiltInTextIsTranslatedIntoEachInterfaceLanguage) {
    // Each word the settings app shows of a built-in component has an entry of its own in the
    // component's English, Japanese and Traditional Chinese tables: not the English table standing in
    // for another language, nor AnimeLogon's own label.* words, nor the Simplified Chinese as written.
    // Texts without a letter (numbers, signs) need none.
    const auto wordless = [](const std::wstring &text) {
        for (wchar_t ch : text)
            if (ch >= 128 || std::iswalpha(ch)) return false;
        return true;
    };
    int missing = 0;
    for (const std::wstring &id : BuiltInComponents()) {
        skin::Skin s;
        if (!BuiltInComponent(id, &s) || !s.format2) {
            std::printf("  %ls: not a format 2 component\n", id.c_str());
            CHECK(false);
            continue;
        }
        const alc::Component &c = *s.format2;
        for (const wchar_t *lang : {L"en", L"ja", L"zh-Hant"}) {
            const std::vector<int> order = alc::TableOrder(c, lang);
            for (const std::wstring &text : alc::Texts(c)) {
                if (wordless(text)) continue;
                alc::Found found;
                if (alc::FindText(c, order, text, &found) && alc::SameLanguageTag(found.lang, lang)) continue;
                if (++missing <= 40) std::printf("  %ls: no %ls for \"%s\"\n", id.c_str(), lang, ToUtf8(text).c_str());
            }
        }
    }
    CHECK(missing == 0);
}
