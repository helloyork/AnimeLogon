// A format 2 component's own data: the patterns a Feed text may carry, the <feed> section and its
// modules' rules, the store's strict binary form and limits, the write path the service takes, the
// pipe's messages, and what markup and settings read from the store.
#include <cmath>
#include <limits>
#include <string>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/componentdata.h"
#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/pattern.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "boxes.h"
#include "check.h"

using namespace animelogon;
using expr::Value;

namespace {

bool Matches(const wchar_t *pattern, const wchar_t *text) {
    pattern::Pattern p;
    std::wstring why;
    if (!p.Compile(pattern, &why)) {
        std::printf("  %ls: %ls\n", pattern, why.c_str());
        return false;
    }
    return p.Matches(text);
}

std::wstring PatternError(const std::wstring &text) {
    pattern::Pattern p;
    std::wstring why;
    return p.Compile(text, &why) ? std::wstring() : why;
}

const std::wstring kMeta = L"<meta format=\"2\" name=\"t\"/>\n";

std::wstring ReadError(const std::wstring &text, alc::Component *out = nullptr) {
    alc::Component c;
    std::wstring error;
    const bool ok = alc::Parse(ToUtf8(text), out ? out : &c, &error);
    return ok ? std::wstring() : error;
}

bool Refused(const std::wstring &text, const wchar_t *expected) {
    const std::wstring error = ReadError(text);
    if (error.find(expected) != std::wstring::npos && !error.empty()) return true;
    std::printf("  expected \"%ls\", got \"%ls\"\n", expected, error.c_str());
    return false;
}

Value Str(const std::wstring &s) { return Value::String(s); }
Value Num(double n) { return Value::Number(n); }
Value Bool(bool b) { return Value::Boolean(b); }
Value List(std::vector<Value> items) {
    expr::Table t;
    t.list = std::move(items);
    return Value::Of(std::make_shared<const expr::Table>(std::move(t)));
}
Value Map(std::map<std::wstring, Value, std::less<>> fields) {
    expr::Table t;
    t.fields = std::move(fields);
    return Value::Of(std::make_shared<const expr::Table>(std::move(t)));
}

const wchar_t *const kTodo = LR"(<meta format="2" name="Todo"/>
<settings>
  <number id="rows" label="Rows" default="6" min="1" max="20"/>
  <choice id="list" label="List" from={Feed.lists.name}/>
</settings>
<feed>
  <note label="How" text="Write today's tasks. More at https://example.com/help."/>
  <list id="tasks" label="Tasks" max="3">
    <text id="title" label="Task" max="20" required="true"/>
    <toggle id="done" label="Done"/>
    <date id="due" label="Due" min="2026-01-01"/>
  </list>
  <list id="lists" label="Lists">
    <text id="name" label="Name" max="20"/>
  </list>
  <text id="code" label="Code" pattern="[A-Z]{2}\d{2,3}"/>
  <number id="count" label="Count" min="0" max="10" step="0.5"/>
  <choice id="mode" label="Mode" required="true">
    <option value="a" label="A"/>
    <option value="b" label="B"/>
  </choice>
  <time id="at" label="At" min="06:00" max="22:00"/>
  <place id="home" label="Home"/>
  <status id="sync" label="Last sync"/>
  <text id="mirror" label="Mirror" readonly="true"/>
</feed>
<store>
  <number id="left" min="0"/>
</store>
<div>
  {#each Feed.tasks as t, i}
    <p><span>{i}. {t.title}</span></p>
  {:else}
    <p><span>nothing</span></p>
  {/each}
</div>
)";

alc::Component Todo() {
    alc::Component c;
    const std::wstring error = ReadError(kTodo, &c);
    if (!error.empty()) std::printf("  %ls\n", error.c_str());
    return c;
}

componentdata::Change Set(const std::wstring &key, Value v) { return {key, false, std::move(v)}; }
componentdata::Change Remove(const std::wstring &key) { return {key, true, {}}; }

// Applies `changes` from `source` to `current`; the reason it was refused, or empty when it was taken.
std::wstring Applied(const alc::Component &c, const Value &current, std::vector<componentdata::Change> changes, Value *next,
                     componentdata::Source source = componentdata::Source::Feed,
                     componentdata::Block block = componentdata::Block::Store) {
    componentdata::Write w;
    w.source = source;
    w.block = block;
    w.changes = std::move(changes);
    std::wstring why;
    Value out;
    return componentdata::Apply(c, current, w, next ? next : &out, nullptr, &why) ? std::wstring() : why;
}

}  // namespace

TEST(PatternsMatchTheWholeTextAsJavaScriptWould) {
    CHECK(Matches(L"[A-Z]{2}\\d{2,3}", L"AB12"));
    CHECK(Matches(L"[A-Z]{2}\\d{2,3}", L"AB123"));
    CHECK(!Matches(L"[A-Z]{2}\\d{2,3}", L"AB1234"));
    CHECK(!Matches(L"[A-Z]{2}\\d{2,3}", L"xAB12"));  // the whole text, always
    CHECK(Matches(L"^abc$", L"abc"));
    CHECK(Matches(L"a|bc|d", L"bc"));
    CHECK(!Matches(L"a|bc|d", L"b"));
    CHECK(Matches(L"(ab)+c?", L"ababc"));
    CHECK(Matches(L"(?:ab)*", L""));
    CHECK(Matches(L"[^,]+(,[^,]+)*", L"a,bb,c"));
    CHECK(!Matches(L"[^,]+(,[^,]+)*", L"a,,c"));
    CHECK(Matches(L"\\w+@\\w+\\.\\w{2,}", L"me@site.org"));
    CHECK(Matches(L"\\s*\\S+\\s*", L"  x  "));
    CHECK(Matches(L"\\$\\d+\\.\\d\\d", L"$3.50"));
    CHECK(Matches(L"[a-c-]+", L"a-b-c"));
    CHECK(Matches(L".", L"\U0001F600"));  // one character beyond the Basic Multilingual Plane
    CHECK(Matches(L"\u4e00{2}", L"\u4e00\u4e00"));
    CHECK(Matches(L"a{0}", L""));
    CHECK(Matches(L"x*?y", L"xxy"));  // lazy changes nothing for the whole text
    // Ill-formed or beyond what is taken.
    CHECK(!PatternError(L"(ab").empty());
    CHECK(!PatternError(L"ab)").empty());
    CHECK(!PatternError(L"*a").empty());
    CHECK(!PatternError(L"a**").empty());
    CHECK(!PatternError(L"[z-a]").empty());
    CHECK(!PatternError(L"a{101}").empty());
    CHECK(!PatternError(L"a{3,2}").empty());
    CHECK(!PatternError(L"\\1").empty());
    CHECK(!PatternError(L"(?=a)").empty());
    CHECK(!PatternError(L"a^b").empty());
    CHECK(!PatternError(L"a}").empty());
    CHECK(!PatternError(std::wstring(201, L'a')).empty());
    CHECK(PatternError(L"(a{100}){100}").find(L"too large") != std::wstring::npos);
}

TEST(PatternsTakeTimeInProportionToTheText) {
    // What makes a backtracking matcher run for ever is matched here at once.
    pattern::Pattern p;
    CHECK(p.Compile(L"(a*)*b", nullptr));
    CHECK(!p.Matches(std::wstring(5000, L'a')));
    CHECK(p.Compile(L"(a|aa)+$", nullptr));
    CHECK(p.Matches(std::wstring(4000, L'a')));
}

TEST(FeedSectionReadsItsModules) {
    const alc::Component c = Todo();
    CHECK(c.feed.size() == 10);
    CHECK(c.feed[0].kind == alc::ModuleKind::Note && c.feed[0].id.empty() && c.feed[0].text.find(L"https://") != std::wstring::npos);
    const alc::FeedModule *tasks = alc::FindModule(c.feed, L"tasks");
    CHECK(tasks && tasks->kind == alc::ModuleKind::List && tasks->items == 3 && tasks->fields.size() == 3);
    CHECK(tasks && tasks->fields[0].required && tasks->fields[0].length == 20 && tasks->fields[2].from == L"2026-01-01");
    const alc::FeedModule *count = alc::FindModule(c.feed, L"count");
    CHECK(count && count->hasMin && count->min == 0 && count->max == 10 && count->step == 0.5);
    CHECK(alc::FindModule(c.feed, L"mirror")->readonly);
    CHECK(c.settings[1].from == L"Feed.lists.name" && c.settings[1].fallback.empty());
}

TEST(FeedSectionRefusesWhatItDoesNotTake) {
    CHECK(Refused(kMeta + L"<feed><secret id=\"t\" label=\"t\" bind=\"https://a.example/*\"/></feed>", L"has no attribute bind"));
    CHECK(ReadError(kMeta + L"<feed><host id=\"h\" label=\"h\"/></feed>").empty());
    CHECK(Refused(kMeta + L"<feed><list id=\"l\" label=\"l\"><secret id=\"s\" label=\"s\"/></list></feed>", L"a list's items hold"));
    CHECK(Refused(kMeta + L"<feed><list id=\"l\" label=\"l\"><list id=\"m\" label=\"m\"><text id=\"t\" label=\"t\"/></list></list></feed>", L"a list's items hold"));
    CHECK(Refused(kMeta + L"<feed><list id=\"l\" label=\"l\"><status id=\"s\" label=\"s\"/></list></feed>", L"a list's items hold"));
    CHECK(Refused(kMeta + L"<feed><list id=\"l\" label=\"l\"/></feed>", L"needs fields"));
    CHECK(Refused(kMeta + L"<feed><list id=\"l\" label=\"l\"><text id=\"t\" label=\"t\" readonly=\"true\"/></list></feed>", L"the list itself may be readonly"));
    CHECK(Refused(kMeta + L"<feed><widget id=\"w\" label=\"w\"/></feed>", L"unknown Feed module <widget>"));
    CHECK(Refused(kMeta + L"<feed><text id=\"t\"/></feed>", L"needs a label"));
    CHECK(Refused(kMeta + L"<feed><text id=\"T\" label=\"t\"/></feed>", L"an id of lowercase"));
    CHECK(Refused(kMeta + L"<feed><text id=\"t\" label=\"t\"/><toggle id=\"t\" label=\"u\"/></feed>", L"declared twice"));
    CHECK(Refused(kMeta + L"<feed><text id=\"t\" label=\"t\" max=\"0\"/></feed>", L"whole number from 1 to 16384"));
    CHECK(Refused(kMeta + L"<feed><text id=\"t\" label=\"t\" pattern=\"(a\"/></feed>", L"the pattern of t"));
    CHECK(Refused(kMeta + L"<feed><text id=\"t\" label=\"t\" step=\"1\"/></feed>", L"has no attribute step"));
    CHECK(Refused(kMeta + L"<feed><toggle id=\"t\" label=\"t\" required=\"true\"/></feed>", L"has no attribute required"));
    CHECK(Refused(kMeta + L"<feed><number id=\"n\" label=\"n\" min=\"5\" max=\"1\"/></feed>", L"not a range"));
    CHECK(Refused(kMeta + L"<feed><date id=\"d\" label=\"d\" min=\"2026-13-01\"/></feed>", L"are dates"));
    CHECK(Refused(kMeta + L"<feed><time id=\"d\" label=\"d\" max=\"24:00\"/></feed>", L"are times"));
    CHECK(Refused(kMeta + L"<feed><choice id=\"c\" label=\"c\"/></feed>", L"needs options"));
    CHECK(Refused(kMeta + L"<feed><text id=\"t\" label=\"t\" required=\"yes\"/></feed>", L"true or false"));
    CHECK(Refused(kMeta + L"<feed><note label=\"n\"/></feed>", L"needs a text"));
    CHECK(Refused(kMeta + L"<feed><note id=\"n\" text=\"n\"/></feed>", L"has no attribute id"));
    // One id is a placement's setting or the component's data, never both.
    CHECK(Refused(kMeta + L"<settings><text id=\"x\" label=\"x\"/></settings><feed><text id=\"x\" label=\"x\"/></feed>", L"both a setting and a Feed module"));
    CHECK(Refused(kMeta + L"<feed><text id=\"x\" label=\"x\"/></feed><settings><text id=\"x\" label=\"x\"/></settings>", L"both a setting and a Feed module"));
    // A choice from the store names it.
    CHECK(Refused(kMeta + L"<settings><choice id=\"c\" label=\"c\" from=\"lists\"/></settings>", L"from names a Feed module"));
    CHECK(Refused(kMeta + L"<settings><choice id=\"c\" label=\"c\" from={Feed.a.b.c}/></settings>", L"from names a Feed module"));
    CHECK(Refused(kMeta + L"<settings><number id=\"c\" label=\"c\" from={Feed.a}/></settings>", L"only a choice"));
    CHECK(ReadError(kMeta + L"<settings><choice id=\"c\" label=\"c\" from={Feed.tags}/></settings>").empty());
}

TEST(MetaSaysTheComponentsKindPreviewAndPause) {
    alc::Component c;
    CHECK(ReadError(L"<meta format=\"2\" name=\"t\" category=\"weather\" preview=\"assets/preview.png\"/>\n", &c).empty());
    CHECK(c.category == L"weather" && c.preview == L"assets/preview.png");
    // A kind a later version knows is kept as written; the library shows it as other.
    CHECK(ReadError(L"<meta format=\"2\" name=\"t\" category=\"games\"/>\n", &c).empty() && c.category == L"games");
    CHECK(!IsComponentCategory(L"games") && IsComponentCategory(L"weather"));
    CHECK(Refused(L"<meta format=\"2\" name=\"t\" category=\"Time\"/>\n", L"lowercase letters"));
    CHECK(Refused(L"<meta format=\"2\" name=\"t\" category=\"\"/>\n", L"lowercase letters"));
    CHECK(Refused(L"<meta format=\"2\" name=\"t\" preview=\"preview.png\"/>\n", L"names an image"));
    CHECK(Refused(L"<meta format=\"2\" name=\"t\" preview=\"assets/sound.wav\"/>\n", L"names an image"));
    // What it does while energy saver pauses the components' animation: none unless it says.
    CHECK(c.paused == alc::Paused::None);
    CHECK(ReadError(L"<meta format=\"2\" name=\"t\" paused=\"pause\"/>\n", &c).empty() && c.paused == alc::Paused::Pause);
    CHECK(ReadError(L"<meta format=\"2\" name=\"t\" paused=\"use-battery-fps\"/>\n", &c).empty() && c.paused == alc::Paused::BatteryRate);
    CHECK(ReadError(L"<meta format=\"2\" name=\"t\" paused=\"none\"/>\n", &c).empty() && c.paused == alc::Paused::None);
    CHECK(Refused(L"<meta format=\"2\" name=\"t\" paused=\"stop\"/>\n", L"paused is none, pause or use-battery-fps, not \"stop\""));
    CHECK(Refused(L"<meta format=\"2\" name=\"t\" paused={x}/>\n", L"is written out, not computed"));
    // The built-in ones, which cannot say it, have their kinds all the same.
    for (const ComponentEntry &e : ListComponents())
        if (e.builtIn) CHECK(IsComponentCategory(e.category) && e.installed == 0);
    // The built-in spectrum moves only with the sound, so it holds still when energy saver pauses
    // the components' animation, as the settings page says and as a format 1 spectrum always did.
    // So do the others that keep moving on their own: the ring spectrum, the turning record, the
    // viewfinder, and the text component's words that scroll round (text-overflow: -al-marquee).
    for (const wchar_t *id : {L"spectrum", L"spectrum_ring", L"vinyl", L"hud", L"text"}) {
        skin::Skin moving;
        CHECK(BuiltInComponent(id, &moving) && moving.format2 && moving.format2->paused == alc::Paused::Pause);
    }
}

TEST(FeedModulesGiveSamplesForTheLibrary) {
    alc::Component c;
    CHECK(ReadError(kMeta + L"<feed>"
                            L"<text id=\"city\" label=\"c\" sample=\"Shanghai\"/>"
                            L"<number id=\"days\" label=\"d\" min=\"0\" sample=\"33\"/>"
                            L"<toggle id=\"on\" label=\"o\" sample=\"true\"/>"
                            L"<place id=\"home\" label=\"h\" sample=\"31.23,121.47,Shanghai, China\"/>"
                            L"<choice id=\"mood\" label=\"m\" sample=\"calm\"><option value=\"calm\" label=\"Calm\"/></choice>"
                            L"<text id=\"none\" label=\"n\"/>"
                            L"<list id=\"tasks\" label=\"t\"><text id=\"title\" label=\"t\" required=\"true\"/><toggle id=\"done\" label=\"d\"/>"
                            L"<item title=\"Write\" done=\"true\"/><item title=\"Read\"/></list>"
                            L"</feed>", &c).empty());
    const Value store = alc::SampleStore(c.feed);
    const expr::Table *t = store.table();
    CHECK(t && t->fields.size() == 6 && t->Field(L"none").nil());
    CHECK(t && t->Field(L"city").string() == L"Shanghai" && t->Field(L"days").number() == 33 && t->Field(L"on").boolean());
    CHECK(t && t->Field(L"home").table()->Field(L"name").string() == L"Shanghai, China" && t->Field(L"home").table()->Field(L"lon").number() == 121.47);
    const expr::Table *tasks = t ? t->Field(L"tasks").table() : nullptr;
    CHECK(tasks && tasks->list.size() == 2 && tasks->list[0].table()->Field(L"done").boolean() && tasks->list[1].table()->Field(L"done").nil());
    // A sample is a value the module takes.
    CHECK(Refused(kMeta + L"<feed><number id=\"n\" label=\"n\" max=\"5\" sample=\"6\"/></feed>", L"the sample of n"));
    CHECK(Refused(kMeta + L"<feed><toggle id=\"o\" label=\"o\" sample=\"yes\"/></feed>", L"the sample of o"));
    CHECK(Refused(kMeta + L"<feed><choice id=\"c\" label=\"c\" sample=\"x\"><option value=\"a\" label=\"A\"/></choice></feed>", L"the sample of c"));
    CHECK(Refused(kMeta + L"<feed><place id=\"p\" label=\"p\" sample=\"north\"/></feed>", L"the sample of p"));
    CHECK(Refused(kMeta + L"<feed><list id=\"l\" label=\"l\" sample=\"x\"><text id=\"t\" label=\"t\"/></list></feed>", L"has no attribute sample"));
    CHECK(Refused(kMeta + L"<feed><list id=\"l\" label=\"l\"><text id=\"t\" label=\"t\" sample=\"x\"/></list></feed>", L"has no attribute sample"));
    CHECK(Refused(kMeta + L"<feed><list id=\"l\" label=\"l\"><text id=\"t\" label=\"t\" required=\"true\"/><item/></list></feed>", L"needs t"));
    CHECK(Refused(kMeta + L"<feed><list id=\"l\" label=\"l\"><text id=\"t\" label=\"t\"/><item u=\"x\"/></list></feed>", L"has no field u"));
    CHECK(Refused(kMeta + L"<feed><note text=\"n\" sample=\"x\"/></feed>", L"has no attribute sample"));
}

TEST(FeedModulesCheckTheirValues) {
    const alc::Component c = Todo();
    auto ok = [&](const wchar_t *id, const Value &v) { return alc::IsModuleValue(*alc::FindModule(c.feed, id), v, nullptr); };
    CHECK(ok(L"code", Str(L"AB12")) && ok(L"code", Str(L"")) && !ok(L"code", Str(L"ab12")) && !ok(L"code", Num(12)));
    CHECK(ok(L"count", Num(2.5)) && !ok(L"count", Num(2.25)) && !ok(L"count", Num(11)) && !ok(L"count", Str(L"2")));
    CHECK(ok(L"mode", Str(L"b")) && !ok(L"mode", Str(L"c")) && !ok(L"mode", Str(L"")));
    CHECK(ok(L"at", Str(L"06:00")) && !ok(L"at", Str(L"05:59")) && !ok(L"at", Str(L"6:00")) && !ok(L"at", Str(L"12:60")));
    CHECK(ok(L"home", Map({{L"lat", Num(31.2)}, {L"lon", Num(121.5)}, {L"name", Str(L"Shanghai")}})));
    CHECK(ok(L"home", Map({{L"lat", Num(31.2)}, {L"lon", Num(121.5)}})));
    CHECK(!ok(L"home", Map({{L"lat", Num(91)}, {L"lon", Num(0)}})));
    CHECK(!ok(L"home", Map({{L"lat", Num(1)}, {L"lon", Num(0)}, {L"zoom", Num(3)}})));
    CHECK(ok(L"sync", Str(L"10:32\nok")) && !ok(L"sync", Num(1)));
    // A list: its length, each item a table, each field by its own rules; fields it does not declare
    // are the backend's to keep.
    const Value item = Map({{L"title", Str(L"Milk")}, {L"done", Bool(false)}, {L"remote", Num(77)}});
    CHECK(ok(L"tasks", List({item, item, item})));
    CHECK(!ok(L"tasks", List({item, item, item, item})));
    CHECK(!ok(L"tasks", List({Map({{L"done", Bool(true)}})})));  // the title is required
    CHECK(!ok(L"tasks", List({Map({{L"title", Str(L"")}})})));
    CHECK(!ok(L"tasks", List({Map({{L"title", Str(L"x")}, {L"due", Str(L"2025-12-31")}})})));
    CHECK(!ok(L"tasks", List({Str(L"Milk")})));
    CHECK(!ok(L"tasks", Map({{L"title", Str(L"x")}})));
    CHECK(ok(L"tasks", List({})));
    std::wstring why;
    alc::IsModuleValue(*alc::FindModule(c.feed, L"tasks"), List({Map({{L"title", Str(std::wstring(21, L'x'))}})}), &why);
    CHECK(why.find(L"item 1 of tasks") != std::wstring::npos);
}

TEST(StoreBlocksRoundTripInTheirStrictForm) {
    const Value block = Map({{L"tasks", List({Map({{L"title", Str(L"牛奶 \U0001F95B")}, {L"done", Bool(true)}}), Map({})})},
                             {L"n", Num(-2.5)},
                             {L"zero", Num(-0.0)},
                             {L"empty", Str(L"")}});
    const std::string bytes = componentdata::Serialize(block);
    CHECK(!bytes.empty() && bytes.compare(0, 4, "ALS1") == 0);
    Value back;
    std::wstring why;
    CHECK(componentdata::Deserialize(bytes, &back, &why));
    CHECK(componentdata::Serialize(back) == bytes);
    const expr::Table *t = back.table();
    CHECK(t && t->Field(L"tasks").table()->list[0].table()->Field(L"title").string() == L"牛奶 \U0001F95B");
    CHECK(t && t->Field(L"n").number() == -2.5 && !std::signbit(t->Field(L"zero").number()));
    // The empty block, and a file that is not one.
    CHECK(componentdata::Deserialize(componentdata::Serialize(componentdata::EmptyBlock()), &back, nullptr));
    CHECK(!componentdata::Deserialize("ALS1", &back, nullptr));
    CHECK(!componentdata::Deserialize(bytes + "x", &back, &why) && why.find(L"goes on") != std::wstring::npos);
    CHECK(!componentdata::Deserialize("XLS1" + bytes.substr(4), &back, nullptr));
    CHECK(!componentdata::Deserialize(bytes.substr(0, bytes.size() - 1), &back, nullptr));
    // A list as a block, keys out of order or twice, a count not in its shortest form, an unknown kind.
    CHECK(!componentdata::Deserialize(std::string("ALS1L\x01T", 7), &back, nullptr));
    CHECK(!componentdata::Deserialize(std::string("ALS1M\x02\x01" "bT\x01" "aT", 12), &back, nullptr));
    CHECK(!componentdata::Deserialize(std::string("ALS1M\x02\x01" "aT\x01" "aT", 12), &back, nullptr));
    CHECK(componentdata::Deserialize(std::string("ALS1M\x02\x01" "aT\x01" "bF", 12), &back, nullptr));
    CHECK(!componentdata::Deserialize(std::string("ALS1M\x81\x00\x01" "aT", 10), &back, nullptr));
    CHECK(!componentdata::Deserialize(std::string("ALS1M\x01\x01" "aX", 9), &back, nullptr));
    // Not finite, not UTF-8, a null character.
    CHECK(!componentdata::Deserialize(std::string("ALS1M\x01\x01" "aN\x00\x00\x00\x00\x00\x00\xF0\x7F", 17), &back, nullptr));
    CHECK(!componentdata::Deserialize(std::string("ALS1M\x01\x01" "aS\x01\xFF", 11), &back, nullptr));
    CHECK(!componentdata::Deserialize(std::string("ALS1M\x01\x01" "aS\x01\x00", 11), &back, nullptr));
}

TEST(StoreBlocksKeepToTheirLimits) {
    CHECK(!componentdata::IsValue(Value()));
    CHECK(!componentdata::IsValue(Num(std::numeric_limits<double>::infinity())));
    CHECK(componentdata::IsValue(Str(std::wstring(componentdata::kMaxString, L'a'))));
    CHECK(!componentdata::IsValue(Str(std::wstring(componentdata::kMaxString + 1, L'a'))));
    CHECK(!componentdata::IsValue(Str(L"\u4e00" + std::wstring(componentdata::kMaxString / 3, L'\u4e00'))));  // bytes, in UTF-8
    CHECK(!componentdata::IsValue(Str(std::wstring(L"a\0b", 3))));
    CHECK(!componentdata::IsValue(Map({{L"", Num(1)}})));
    CHECK(!componentdata::IsValue(Map({{std::wstring(129, L'k'), Num(1)}})));
    CHECK(!componentdata::IsValue(Map({{L"a\nb", Num(1)}})));
    expr::Table both;
    both.list.push_back(Num(1));
    both.fields[L"a"] = Num(2);
    CHECK(!componentdata::IsValue(Value::Of(std::make_shared<const expr::Table>(both))));
    Value deep = Num(1);
    for (int i = 0; i < componentdata::kMaxDepth; ++i) deep = List({deep});
    CHECK(componentdata::IsValue(deep));  // 16 lists inside one another
    CHECK(!componentdata::IsValue(List({deep})));
    std::vector<Value> many(componentdata::kMaxItems + 1, Num(1));
    CHECK(!componentdata::IsValue(List(many)));
    // A block written larger than 1 MB is no block.
    std::vector<Value> big(40, Str(std::wstring(30000, L'x')));
    CHECK(componentdata::Serialize(Map({{L"big", List(big)}})).empty());
}

TEST(TheFeedWritesOnlyItsOwnModules) {
    const alc::Component c = Todo();
    const Value empty = componentdata::EmptyBlock();
    Value next;
    CHECK(Applied(c, empty, {Set(L"code", Str(L"AB12")), Set(L"count", Num(3))}, &next).empty());
    CHECK(next.table()->Field(L"code").string() == L"AB12" && next.table()->Field(L"count").number() == 3);
    CHECK(Applied(c, empty, {Set(L"left", Num(3))}, nullptr).find(L"not one of the component's Feed modules") != std::wstring::npos);
    CHECK(Applied(c, empty, {Set(L"sync", Str(L"now"))}, nullptr).find(L"filled in by the component") != std::wstring::npos);
    CHECK(Applied(c, empty, {Set(L"mirror", Str(L"x"))}, nullptr).find(L"filled in by the component") != std::wstring::npos);
    CHECK(!Applied(c, empty, {Set(L"code", Str(L"nope"))}, nullptr).empty());
    CHECK(Applied(c, empty, {Remove(L"mode")}, nullptr).find(L"cannot be empty") != std::wstring::npos);
    CHECK(!Applied(c, empty, {Set(L"code", Str(L"AB12")), Set(L"code", Str(L"CD34"))}, nullptr).empty());
    // None of a write is taken unless all of it is.
    CHECK(!Applied(c, empty, {Set(L"code", Str(L"AB12")), Set(L"count", Num(99))}, &next).empty());
    // The Feed never writes a component's private data.
    CHECK(Applied(c, empty, {Set(L"code", Str(L"AB12"))}, nullptr, componentdata::Source::Feed, componentdata::Block::Private)
              .find(L"only the component's backend") != std::wstring::npos);
}

TEST(AnEarlierVersionsDataIsReadAsTheComponentTakesItNow) {
    alc::Component c;
    CHECK(ReadError(kMeta + LR"(<feed>
  <list id="items" label="Items" max="2"><text id="title" label="Title" required="true"/></list>
  <number id="count" label="Count" max="9"/>
  <text id="city" label="City"/>
</feed>
<store><number id="n" default="1"/></store>
<div><span>{Feed.city}</span></div>)", &c).empty());
    auto item = [](const wchar_t *key, Value v) {
        auto t = std::make_shared<expr::Table>();
        t->fields[key] = std::move(v);
        return Value::Of(t);
    };
    auto block = std::make_shared<expr::Table>();
    const Value a = item(L"title", Str(L"a")), b = item(L"title", Str(L"b"));
    // Items this version does not take, and those beyond its most, go; a value of another kind goes whole.
    block->fields[L"items"] = List({a, item(L"name", Str(L"old")), b, item(L"title", Str(L"c"))});
    block->fields[L"count"] = Str(L"three");
    block->fields[L"city"] = Str(L"Kyoto");
    block->fields[L"gone"] = Num(1);
    block->fields[L"n"] = Str(L"x");
    const Value now = componentdata::Fitting(c, Value::Of(block));
    const expr::Table *t = now.table();
    CHECK(t->fields.size() == 2 && t->Field(L"city").string() == L"Kyoto" && t->Field(L"items").table()->list.size() == 2);
    CHECK(t->Field(L"items").table()->list[1].table()->Field(L"title").string() == L"b");
    // The lock screen reads it the same way.
    Value feed, store;
    alc::SplitStore(c, Value::Of(block), &feed, &store);
    CHECK(feed.table()->fields.size() == 2 && feed.table()->Field(L"count").nil() && store.table()->Field(L"n").number() == 1);
    // What this version wrote comes back as it is.
    CHECK(componentdata::Serialize(componentdata::Fitting(c, now)) == componentdata::Serialize(now));
}

TEST(EveryWriterKeepsToTheModulesRules) {
    const alc::Component c = Todo();
    const Value empty = componentdata::EmptyBlock();
    Value next;
    using componentdata::Source;
    using componentdata::Block;
    // The backend writes keys of its own and what the Feed page only shows, by the same rules.
    CHECK(Applied(c, empty, {Set(L"left", Num(3)), Set(L"sync", Str(L"10:32")), Set(L"mirror", Str(L"x"))}, &next, Source::Backend).empty());
    CHECK(next.table()->Field(L"left").number() == 3);
    CHECK(!Applied(c, empty, {Set(L"count", Num(99))}, nullptr, Source::Backend).empty());
    CHECK(!Applied(c, empty, {Set(L"tasks", List({Str(L"x")}))}, nullptr, Source::Screen).empty());
    CHECK(Applied(c, empty, {Set(L"tasks", List({Map({{L"title", Str(L"x")}})}))}, nullptr, Source::Screen).empty());
    CHECK(!Applied(c, empty, {Set(L"x", Num(1))}, nullptr, Source::Screen, Block::Private).empty());
    // Its private block has no modules to keep to.
    CHECK(Applied(c, empty, {Set(L"count", Str(L"cursor-77"))}, &next, Source::Backend, Block::Private).empty());
    // The store holds what the component declares, nothing else, whoever writes; its frontend writes
    // the Store and the Feed as its backend does, its private block never.
    CHECK(Applied(c, empty, {Set(L"other", Num(1))}, nullptr, Source::Backend).find(L"Store has no key other") != std::wstring::npos);
    CHECK(Applied(c, empty, {Set(L"left", Str(L"x"))}, nullptr, Source::Screen).find(L"Store.left holds a number") != std::wstring::npos);
    CHECK(!Applied(c, empty, {Set(L"left", Num(-1))}, nullptr, Source::Screen).empty());
    CHECK(Applied(c, empty, {Set(L"left", Num(2)), Set(L"count", Num(1))}, &next, Source::Screen).empty());
    CHECK(!Applied(c, empty, {Set(L"x", Num(1))}, nullptr, Source::Screen, Block::Private).empty());
}

TEST(AWriteSaysWhatItChanged) {
    const alc::Component c = Todo();
    componentdata::Write w;
    w.changes = {Set(L"code", Str(L"AB12")), Set(L"count", Num(1))};
    Value one, two;
    std::vector<std::wstring> changed;
    CHECK(componentdata::Apply(c, componentdata::EmptyBlock(), w, &one, &changed, nullptr) && changed.size() == 2);
    w.changes = {Set(L"code", Str(L"AB12")), Remove(L"count"), Remove(L"at")};
    CHECK(componentdata::Apply(c, one, w, &two, &changed, nullptr));
    CHECK(changed.size() == 1 && changed[0] == L"count");
    CHECK(two.table()->fields.size() == 1);
}

TEST(ThePipesMessagesAreReadAsStrictlyAsTheFiles) {
    componentdata::Request q;
    q.op = componentdata::Request::Op::Write;
    q.component = L"0123456789abcdef";
    q.changes = {Set(L"tasks", List({Map({{L"title", Str(L"x")}})})), Remove(L"code")};
    const std::string bytes = componentdata::EncodeRequest(q);
    componentdata::Request back;
    std::wstring why;
    CHECK(componentdata::DecodeRequest(bytes, &back, &why));
    CHECK(back.op == q.op && back.component == q.component && back.changes.size() == 2 && back.changes[1].remove);
    CHECK(!componentdata::DecodeRequest(bytes + "x", &back, nullptr));
    CHECK(!componentdata::DecodeRequest(bytes.substr(0, bytes.size() - 1), &back, nullptr));
    q.component = L"clock";  // a built-in component keeps data too
    CHECK(componentdata::DecodeRequest(componentdata::EncodeRequest(q), &back, nullptr) && back.component == L"clock");
    q.component = L"weather";  // no component's id
    CHECK(!componentdata::DecodeRequest(componentdata::EncodeRequest(q), &back, nullptr));
    q.component = L"..\\x";
    CHECK(!componentdata::DecodeRequest(componentdata::EncodeRequest(q), &back, nullptr));
    componentdata::Request list;
    list.op = componentdata::Request::Op::List;
    CHECK(componentdata::DecodeRequest(componentdata::EncodeRequest(list), &back, nullptr) && back.op == componentdata::Request::Op::List);

    componentdata::Answer a;
    a.ok = true;
    a.block = Map({{L"code", Str(L"AB12")}});
    componentdata::Answer got;
    CHECK(componentdata::DecodeAnswer(componentdata::EncodeAnswer(componentdata::Request::Op::Read, a), componentdata::Request::Op::Read, &got, nullptr));
    CHECK(got.ok && got.block.table()->Field(L"code").string() == L"AB12");
    a.components = {L"0123456789abcdef"};
    CHECK(componentdata::DecodeAnswer(componentdata::EncodeAnswer(componentdata::Request::Op::List, a), componentdata::Request::Op::List, &got, nullptr));
    CHECK(got.components.size() == 1);
    componentdata::Answer no;
    no.why = L"refused";
    CHECK(componentdata::DecodeAnswer(componentdata::EncodeAnswer(componentdata::Request::Op::Write, no), componentdata::Request::Op::Write, &got, nullptr));
    CHECK(!got.ok && got.why == L"refused");
}

TEST(MarkupReadsTheStore) {
    const auto c = std::make_shared<const alc::Component>(Todo());
    const alc::Instance instance(c, {});
    CHECK(instance.reads().store);
    alc::Moment m;
    // No store yet: the component's own fallback.
    skin::Resolved r = instance.Render(m);
    CHECK(r.panels.size() == 1 && boxes::Words(r) == L"nothing");
    const Value store = Map({{L"tasks", List({Map({{L"title", Str(L"Milk")}}), Map({{L"title", Str(L"Bread")}})})}});
    m.store = &store;
    r = instance.Render(m);
    CHECK(boxes::All(r, L"p").size() == 2 && boxes::TextOf(*boxes::All(r, L"p")[1]) == L"2. Bread");
}

TEST(AChoiceTakesItsOptionsFromTheStore) {
    const alc::Component c = Todo();
    const alc::Setting &list = c.settings[1];
    CHECK(alc::IsValue(list, L"") && alc::IsValue(list, L"Home") && !alc::IsValue(list, std::wstring(65, L'x')));
    CHECK(alc::ValueOf(list, nullptr).nil());
    const std::wstring home = L"Home";
    CHECK(alc::ValueOf(list, &home).string() == L"Home");
    const Value store = Map({{L"lists", List({Map({{L"name", Str(L"Home")}}), Map({{L"name", Str(L"Work")}}), Map({{L"name", Str(L"Home")}}),
                                              Map({{L"name", Str(L"")}}), Map({{L"other", Str(L"x")}}), Map({{L"name", Num(7)}})})}});
    const std::vector<alc::Option> options = alc::OptionsFrom(list, store);
    CHECK(options.size() == 3 && options[0].value == L"Home" && options[1].value == L"Work" && options[2].value == L"7");
    alc::Setting words = list;
    words.from = L"Feed.tags";
    CHECK(alc::OptionsFrom(words, Map({{L"tags", List({Str(L"a"), Str(L"b")})}})).size() == 2);
    CHECK(alc::OptionsFrom(words, componentdata::EmptyBlock()).empty());
    // The settings app's preview finds the store where it is given one.
    skin::UsePreviewStores([&](const std::wstring &folder) {
        return folder == L"X:\\todo" ? std::make_shared<const Value>(store) : nullptr;
    });
    const skin::Skin s = skin::FromFormat2(std::make_shared<const alc::Component>(c), L"X:\\todo");
    const skin::Setting *offered = s.Find(L"list");
    CHECK(offered && offered->options.size() == 3);
    skin::UsePreviewStores(nullptr);
    CHECK(skin::FromFormat2(std::make_shared<const alc::Component>(c), L"X:\\todo").Find(L"list")->options.empty());
}

// The service's whole path for an installed component, here on a sandbox's copy (whose files count as
// administrators-only): a Feed write is checked and kept in the component's folder, read back, and
// listed; a refused one changes nothing; a component that is format 1 or not there keeps no data, and
// a built-in one (builtin_data_tests.cpp) only what its own modules take.
TEST(TheServiceKeepsAComponentsStoreInItsFolder) {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring box = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!box.empty() && box.back() == L'\\') box.pop_back();
    box += L"\\animelogon-store-" + std::to_wstring(GetCurrentProcessId());
    paths::UseSandbox(box + L"\\");
    struct Leave {
        std::wstring dir;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(dir);
        }
    } leave{box};
    const std::wstring id = L"0123456789abcdef", old = L"fedcba9876543210";
    CHECK(paths::CreateDirectories(ComponentDir(id)) && paths::CreateDirectories(ComponentDir(old)));
    const std::string alc = ToUtf8(kTodo);
    HANDLE h = CreateFileW(ComponentAlcPath(id).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD wrote = 0;
    CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, alc.data(), (DWORD)alc.size(), &wrote, nullptr));
    CloseHandle(h);
    const std::string xml = "<component name=\"old\"><panel><line><text value=\"x\"/></line></panel></component>";
    h = CreateFileW(ComponentFilePath(old).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, xml.data(), (DWORD)xml.size(), &wrote, nullptr));
    CloseHandle(h);

    componentdata::Request q;
    q.op = componentdata::Request::Op::Write;
    q.component = id;
    q.changes = {Set(L"code", Str(L"AB12")), Set(L"tasks", List({Map({{L"title", Str(L"Milk")}})}))};
    componentdata::Answer a = componentdata::Serve(q, false);
    CHECK(a.ok && a.block.table() && a.block.table()->fields.size() == 2);
    CHECK(GetFileAttributesW(componentdata::StorePath(id).c_str()) != INVALID_FILE_ATTRIBUTES);
    Value kept;
    CHECK(componentdata::ReadBlock(componentdata::StorePath(id), &kept) && kept.table()->Field(L"code").string() == L"AB12");
    // Refused: nothing changes.
    q.changes = {Set(L"code", Str(L"CD34")), Set(L"count", Num(99))};
    a = componentdata::Serve(q, false);
    CHECK(!a.ok && !a.why.empty());
    componentdata::Request read;
    read.op = componentdata::Request::Op::Read;
    read.component = id;
    a = componentdata::Serve(read, false);
    CHECK(a.ok && a.block.table()->Field(L"code").string() == L"AB12");
    componentdata::Request list;
    list.op = componentdata::Request::Op::List;
    a = componentdata::Serve(list, false);
    CHECK(a.ok && a.components.size() == 1 && a.components[0] == id);
    // The backend's private block is apart from the store.
    componentdata::Write w;
    w.source = componentdata::Source::Backend;
    w.block = componentdata::Block::Private;
    w.changes = {Set(L"cursor", Str(L"77"))};
    CHECK(componentdata::Commit(id, w, false, nullptr, nullptr));
    CHECK(componentdata::ReadBlock(componentdata::PrivatePath(id), &kept) && kept.table()->Field(L"cursor").string() == L"77");
    CHECK(componentdata::ReadBlock(componentdata::StorePath(id), &kept) && kept.table()->Field(L"cursor").nil());
    // Emptied, the store's file goes.
    q.changes = {Remove(L"code"), Remove(L"tasks")};
    CHECK(componentdata::Serve(q, false).ok);
    CHECK(GetFileAttributesW(componentdata::StorePath(id).c_str()) == INVALID_FILE_ATTRIBUTES);
    // No data for these.
    q.changes = {Set(L"code", Str(L"AB12"))};
    q.component = old;
    CHECK(!componentdata::Serve(q, false).ok);
    q.component = L"00000000000000aa";
    CHECK(!componentdata::Serve(q, false).ok);
    q.component = L"clock";
    const componentdata::Answer clock = componentdata::Serve(q, false);
    CHECK(!clock.ok && clock.why.find(L"code") != std::wstring::npos);
    // A damaged file is refused rather than read.
    h = CreateFileW(componentdata::StorePath(id).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, "ALS1M", 5, &wrote, nullptr));
    CloseHandle(h);
    CHECK(!componentdata::ReadBlock(componentdata::StorePath(id), &kept));
    CHECK(!componentdata::Serve(read, false).ok);
}

TEST(StoreAndVarDeclareWhatTheyHoldAndTheirDefaults) {
    alc::Component c;
    const std::wstring meta = L"<meta format=\"2\" name=\"S\"/>\n";
    const std::wstring panel = L"<div><p><span>x</span></p></div>";
    CHECK(ReadError(meta + LR"(<feed><text id="city" label="City"/></feed>
<store>
  <number id="ticked" default="0" min="0"/>
  <text id="day" default="" max="10"/>
  <toggle id="muted"/>
  <list id="history" max="2"><text id="title" max="5"/><number id="at"/><item title="first" at="1"/></list>
  <list id="tags"><text/><item value="a"/></list>
  <record id="today"><number id="high" default="20"/><number id="low"/></record>
  <map id="weather" max="2"><number id="temp"/></map>
</store>)" + panel, &c).empty());
    CHECK(c.store.size() == 7 && c.store[0].fallback.number() == 0 && c.store[1].fallback.string().empty() && c.store[2].fallback.nil());
    CHECK(c.store[3].fallback.table()->list.size() == 1 && c.store[3].fallback.table()->list[0].table()->Field(L"title").string() == L"first");
    CHECK(c.store[4].fallback.table()->list[0].string() == L"a");
    CHECK(c.store[5].fallback.table()->Field(L"high").number() == 20 && c.store[5].fallback.table()->Field(L"low").nil());
    CHECK(c.store[6].fallback.table() && c.store[6].fallback.table()->fields.empty());
    // What each key takes, and where a value goes wrong.
    std::wstring why;
    const alc::Entry *history = alc::FindEntry(c.store, L"history");
    CHECK(!alc::IsEntryValue(*history, List({Map({{L"title", Str(L"ok")}}), Map({{L"title", Num(2)}})}), L"Store.history", &why) &&
          why == L"Store.history[2].title holds text");
    CHECK(!alc::IsEntryValue(*history, List({Map({{L"other", Str(L"x")}})}), L"Store.history", &why) && why.find(L"has no field other") != std::wstring::npos);
    CHECK(!alc::IsEntryValue(*history, List({Map({}), Map({}), Map({})}), L"Store.history", &why) && why.find(L"at most 2 items") != std::wstring::npos);
    CHECK(!alc::IsEntryValue(*alc::FindEntry(c.store, L"day"), Str(L"far too long"), L"", &why));
    CHECK(!alc::IsEntryValue(*alc::FindEntry(c.store, L"ticked"), Num(-1), L"", &why) && why == L"ticked is out of its range");
    const alc::Entry *weather = alc::FindEntry(c.store, L"weather");
    CHECK(alc::IsEntryValue(*weather, Map({{L"1/c", Map({{L"temp", Num(3)}})}}), L"", nullptr));
    CHECK(!alc::IsEntryValue(*weather, Map({{L"a", Map({})}, {L"b", Map({})}, {L"c", Map({})}}), L"", nullptr));
    CHECK(!alc::IsEntryValue(*weather, List({Map({})}), L"", nullptr));
    // As the markup and the scripts read the block: the Feed's keys and the declared ones, a declared
    // key that holds what its entry does not take reading as its default, keys nothing declares left out.
    expr::Value feed, store;
    alc::SplitStore(c, Map({{L"city", Str(L"Paris")}, {L"ticked", Str(L"no")}, {L"muted", Value::Boolean(true)}, {L"gone", Num(1)}}), &feed, &store);
    CHECK(feed.table()->fields.size() == 1 && feed.table()->Field(L"city").string() == L"Paris");
    CHECK(store.table()->Field(L"ticked").number() == 0 && store.table()->Field(L"muted").boolean() && store.table()->Field(L"gone").nil());
    CHECK(store.table()->Field(L"history").table()->list.size() == 1);
    // What a declaration may not say.
    CHECK(Refused(meta + L"<feed><text id=\"day\" label=\"D\"/></feed><store><text id=\"day\"/></store>" + panel, L"is also a Feed module"));
    CHECK(Refused(meta + L"<store><number id=\"a\"/><text id=\"a\"/></store>" + panel, L"declared twice"));
    CHECK(Refused(meta + L"<store><number id=\"a\" default=\"x\"/></store>" + panel, L"the default of a"));
    CHECK(Refused(meta + L"<store><number id=\"Bad\"/></store>" + panel, L"needs an id"));
    CHECK(Refused(meta + L"<store><list id=\"l\"/></store>" + panel, L"declares its fields"));
    CHECK(Refused(meta + L"<store><record id=\"r\"><number id=\"a\"/><item a=\"1\"/></record></store>" + panel, L"only a <list> has <item>s"));
    CHECK(Refused(meta + L"<store><map id=\"m\"><number/><item value=\"1\"/></map></store>" + panel, L"only a <list> has <item>s"));
    CHECK(Refused(meta + L"<store><list id=\"l\"><text/><number id=\"n\"/></list></store>" + panel, L"one field without an id"));
    CHECK(Refused(meta + L"<store><number id=\"n\" default={x}/></store>" + panel, L"is written out, not computed"));
    CHECK(Refused(meta + L"<store><blob id=\"b\"/></store>" + panel, L"is not a kind of value"));
    CHECK(Refused(meta + L"<store><list id=\"a\"><list id=\"b\"><list id=\"c\"><list id=\"d\"><list id=\"e\"><number id=\"f\"/>"
                         L"</list></list></list></list></list></store>" + panel, L"nest at most four deep"));
}
