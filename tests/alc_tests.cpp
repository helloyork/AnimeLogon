// Reading format 2 components (component.alc): sections, markup, blocks and the names they use.
#include <string>

#include "animelogon/alc.h"
#include "animelogon/text.h"
#include "check.h"

using namespace animelogon;
using alc::Node;

namespace {

bool Read(const std::wstring &text, alc::Component *out, std::wstring *error = nullptr) {
    std::wstring local;
    return alc::Parse(ToUtf8(text), out, error ? error : &local);
}

// The error reading `text` gives, or empty when it reads.
std::wstring ErrorOf(const std::wstring &text) {
    alc::Component c;
    std::wstring error;
    return Read(text, &c, &error) ? std::wstring() : error;
}

bool Fails(const std::wstring &text, const wchar_t *expected) {
    const std::wstring error = ErrorOf(text);
    if (error.empty()) return false;
    if (error.find(expected) == std::wstring::npos) {
        std::printf("  unexpected error: %ls\n", error.c_str());
        return false;
    }
    return true;
}

const std::wstring kMeta = L"<meta format=\"2\" name=\"Test\" author=\"someone\"/>\n";

const wchar_t *const kWeather = LR"(<meta format="2" name="天气" author="someone"/>

<settings>
  <place id="where" label="地点" default="31.23,121.47"/>
  <choice id="units" label="温度单位" default="celsius">
    <option value="celsius" label="摄氏"/>
    <option value="fahrenheit" label="华氏"/>
  </choice>
</settings>

<permissions>
  <http url="https://api.open-meteo.com/v1/*" description="读取天气"/>
</permissions>

<script lang="lua" context="service">
  local function refresh()
    if a < b and c > d then end   -- markup characters in a script stay as they are
  end
</script>

{#if Session.state == "locked"}
  <panel anchor="top-right" size="4">
    {@const w = Store.weather and Store.weather[Settings.where.id .. "/" .. Settings.units]}
    {#if w}
      <line transition:fade>
        <image src="assets/{w.sky}.svg"/>
        <text>{math.floor(w.temp + 0.5)}°</text>
      </line>
    {:else}
      <line><text opacity="0.6">--°</text></line>
    {/if}
  </panel>
{/if}
)";

const wchar_t *const kTodo = LR"(<meta format="2" name="今日待办"/>
<settings>
  <number id="rows" label="最多显示几条" default="6" min="1" max="20"/>
</settings>
<feed>
  <list id="tasks" label="待办" max="100">
    <text id="title" label="内容" max="200" required="true"/>
    <toggle id="done" label="已完成"/>
  </list>
</feed>
<script lang="lua" context="service">
  function Service.finish(i) return true end
</script>
<panel anchor="top-left" size="3">
  {#if Session.state == "locked"}
    {#each Feed.tasks as t, i}
      {#if i <= Settings.rows}
        <button on:press={Service.finish(i)} pressed:scale="0.97" pending:opacity="0.6">
          <text opacity={t.done and 0.45 or 1} strike={t.done}>{t.title}</text>
        </button>
      {/if}
    {:else}
      <text opacity="0.6">在 Feed 里写下今天的待办</text>
    {/each}
  {:else if Store.left and Store.left > 0}
    <line><text>今天还有 {Store.left} 件事</text></line>
  {/if}
</panel>
)";

}  // namespace

TEST(alc_reads_a_weather_component) {
    alc::Component c;
    std::wstring error;
    CHECK(Read(kWeather, &c, &error));
    if (!error.empty()) std::printf("  %ls\n", error.c_str());
    CHECK(c.name == L"天气" && c.author == L"someone");
    CHECK(c.settings.size() == 2);
    CHECK(c.settings[0].kind == alc::SettingKind::Place);
    CHECK(c.settings[1].options.size() == 2);
    CHECK(c.network.size() == 1 && c.network[0].url == L"https://api.open-meteo.com/v1/*" && c.network[0].module.empty());
    CHECK(c.backend && !c.frontend);
    CHECK(c.backend->source.find(L"if a < b and c > d then end") != std::wstring::npos);
    CHECK(c.backend->line == 15);  // the script's first line is the rest of the <script> line
    CHECK(c.markup.size() == 1);
    const Node &guard = c.markup[0];
    CHECK(guard.kind == Node::Kind::If && guard.branches.size() == 1);
    const Node &panel = guard.branches[0][0];
    CHECK(panel.kind == Node::Kind::Element && panel.name == L"panel");
    CHECK(panel.Find(L"anchor")->literal == L"top-right");
    CHECK(panel.children.size() == 2);
    CHECK(panel.children[0].kind == Node::Kind::Const && panel.children[0].item == L"w");
    const Node &inner = panel.children[1];
    CHECK(inner.kind == Node::Kind::If && inner.otherwise.size() == 1);
    const Node &line = inner.branches[0][0];
    CHECK(line.directives.size() == 1 && line.directives[0].kind == alc::Directive::Kind::Transition);
    CHECK(line.directives[0].value.name == L"fade" && !line.directives[0].hasValue);
    const Node &image = line.children[0];
    const alc::Attribute *src = image.Find(L"src");
    CHECK(src && src->kind == alc::Attribute::Kind::Template);
    CHECK(src->texts.size() == 2 && src->texts[0] == L"assets/" && src->texts[1] == L".svg");
    const Node &text = line.children[1];
    CHECK(text.children.size() == 1 && text.children[0].kind == Node::Kind::Text);
    CHECK(text.children[0].texts.size() == 2 && text.children[0].texts[1] == L"°");
}

TEST(alc_reads_a_todo_component) {
    alc::Component c;
    std::wstring error;
    CHECK(Read(kTodo, &c, &error));
    if (!error.empty()) std::printf("  %ls\n", error.c_str());
    CHECK(c.feed.size() == 1 && c.feed[0].kind == alc::ModuleKind::List && c.feed[0].fields.size() == 2);
    const Node &panel = c.markup[0];
    const Node &guard = panel.children[0];
    CHECK(guard.branches.size() == 2);  // {#if} and {:else if}
    const Node &each = guard.branches[0][0];
    CHECK(each.kind == Node::Kind::Each && each.item == L"t" && each.index == L"i");
    CHECK(each.otherwise.size() == 1);
    const Node &button = each.children[0].branches[0][0];
    CHECK(button.name == L"button" && button.directives.size() == 3);
    const alc::Directive &press = button.directives[0];
    CHECK(press.kind == alc::Directive::Kind::On && press.value.name == L"press");
    CHECK(c.expressions[press.value.expression].callee() == L"Service.finish");
    CHECK(button.directives[2].kind == alc::Directive::Kind::Pending);
}

TEST(alc_text_collapses_spaces_and_decodes) {
    alc::Component c;
    CHECK(Read(kMeta + L"<panel><line><text>\n   Hello,\n   {Session.user} &amp; &#x263A;   </text></line></panel>", &c));
    const Node &text = c.markup[0].children[0].children[0];
    CHECK(text.children.size() == 1);
    const Node &words = text.children[0];
    CHECK(words.texts.size() == 2);
    CHECK(words.texts[0] == L"Hello, ");
    CHECK(words.texts[1] == L" & \x263A");
    CHECK(Read(kMeta + L"<panel>\n  <line>\n  </line>\n</panel>", &c));  // spaces between elements are nothing
}

TEST(alc_attribute_values) {
    alc::Component c;
    CHECK(Read(kMeta + L"<panel size=\"4\" opacity={Battery.level} margin=\"{Battery.level}\" anchor='x {Time.hour} y'><line/></panel>", &c));
    const Node &panel = c.markup[0];
    CHECK(panel.Find(L"size")->kind == alc::Attribute::Kind::Literal);
    CHECK(panel.Find(L"opacity")->kind == alc::Attribute::Kind::Expression);
    CHECK(panel.Find(L"margin")->kind == alc::Attribute::Kind::Expression);  // "{x}" is {x}
    CHECK(panel.Find(L"anchor")->kind == alc::Attribute::Kind::Template);
    CHECK(Read(kMeta + L"<panel><line><text hang>x</text></line></panel>", &c));
    CHECK(c.markup[0].children[0].children[0].Find(L"hang")->literal == L"true");
    CHECK(Read(kMeta + L"<panel><line><text>{\"}\" .. '{'}</text></line></panel>", &c));  // braces in strings
}

TEST(alc_settings_values) {
    alc::Component c;
    CHECK(Read(kWeather, &c));
    const alc::Setting &where = c.settings[0];
    const expr::Value place = alc::ValueOf(where, nullptr);
    CHECK(place.table() && place.table()->Field(L"lat").number() == 31.23);
    CHECK(place.table()->Field(L"id").string() == L"31.23,121.47");
    const std::wstring tokyo = L"35.68,139.69";
    CHECK(alc::ValueOf(where, &tokyo).table()->Field(L"lon").number() == 139.69);
    const std::wstring bad = L"100,0";
    CHECK(!alc::IsValue(where, bad));
    CHECK(alc::ValueOf(where, &bad).table()->Field(L"lat").number() == 31.23);  // the default instead
    CHECK(Read(kTodo, &c));
    const alc::Setting &rows = c.settings[0];
    CHECK(alc::ValueOf(rows, nullptr).number() == 6);
    const std::wstring tooMany = L"50";
    CHECK(alc::ValueOf(rows, &tooMany).number() == 6);
    CHECK(Read(kMeta + L"<settings><toggle id=\"sec\" label=\"秒\"/><color id=\"ink\" label=\"颜色\"/></settings>", &c));
    CHECK(alc::ValueOf(c.settings[0], nullptr).type() == expr::Value::Type::Boolean);
    CHECK(alc::ValueOf(c.settings[1], nullptr).string() == L"#FFFFFF");
}

TEST(alc_frontend_script_names) {
    alc::Component c;
    // With a frontend script, names the markup does not know are taken to be its variables.
    CHECK(Read(kMeta + L"<script lang=\"lua\">page = 1\nfunction next() page = page + 1 end</script>"
                       L"<panel><line><button on:press={next}><text>{page}</text></button></line></panel>",
               &c));
    CHECK(c.frontend && c.frontend->source.find(L"function next()") != std::wstring::npos);
    CHECK(Fails(kMeta + L"<panel><line><text>{page}</text></line></panel>", L"unknown name page"));
}

TEST(alc_rejects_bad_files) {
    CHECK(Fails(L"<panel/>", L"must start with <meta"));
    CHECK(Fails(L"<settings/>" + kMeta, L"must start with <meta"));
    CHECK(Fails(L"<meta format=\"1\" name=\"x\"/>", L"component.xml"));
    CHECK(Fails(L"<meta format=\"3\" name=\"x\"/>", L"newer AnimeLogon"));
    CHECK(Fails(L"<meta format=\"2\"/>", L"needs a name"));
    CHECK(Fails(kMeta + kMeta, L"<meta> must come first"));
    CHECK(Fails(kMeta + L"<panel><blink/></panel>", L"unknown element <blink>"));
    CHECK(Fails(kMeta + L"<text>x</text>", L"inside a <panel>"));
    CHECK(Fails(kMeta + L"<panel><line><line/></line></panel>", L"<line> cannot hold <line>"));
    CHECK(Fails(kMeta + L"<panel>hello</panel>", L"words go inside <text>"));
    CHECK(Fails(kMeta + L"<panel><line><text><image/></text></line></panel>", L"holds words, and <animate>, not elements"));
    CHECK(Fails(kMeta + L"<panel><line><text>{nosuch}</text></line></panel>", L"unknown name nosuch"));
    CHECK(Fails(kMeta + L"<panel><line><text>{Settings.nosuch}</text></line></panel>", L"no setting nosuch"));
    CHECK(Fails(kMeta + L"<panel><line><button on:press={Service.go()}/></line></panel>", L"needs a backend script"));
    CHECK(Fails(kMeta + L"<panel><line><button on:press={go()}/></line></panel>", L"needs a frontend script"));
    CHECK(Fails(kMeta + L"<panel><line><button on:press/></line></panel>", L"needs a handler"));
    CHECK(Fails(kMeta + L"<panel><line><text>{Service.go}</text></line></panel>", L"called in a handler"));
    CHECK(Fails(kMeta + L"{#if true}<panel/>", L"{#if} is not closed with {/if}"));
    CHECK(Fails(kMeta + L"<panel>{#if true}</panel>{/if}", L"{/if} is expected before </panel>"));
    CHECK(Fails(kMeta + L"{:else}", L"is not inside a block"));
    CHECK(Fails(kMeta + L"<panel></line>", L"</panel> is expected before </line>"));
    CHECK(Fails(kMeta + L"<panel size=\"1\" size=\"2\"/>", L"written twice"));
    CHECK(Fails(kMeta + L"<panel foo:bar=\"1\"/>", L"unknown directive foo:"));
    CHECK(Fails(kMeta + L"<panel><settings/></panel>", L"belongs at the top"));
    // Every component's store is shared by the whole machine, so there is no separate public part.
    CHECK(Fails(kMeta + L"<public label=\"x\"/>", L"unknown element <public>"));
    CHECK(Fails(kMeta + L"<panel><line><text>{public.left}</text></line></panel>", L"unknown name public"));
    CHECK(Fails(kMeta + L"<panel><line><text>&nbsp;</text></line></panel>", L"unknown entity"));
    CHECK(Fails(kMeta + L"<script lang=\"lua\"></script><script lang=\"lua\"></script>", L"one frontend script"));
    CHECK(Fails(kMeta + L"<script lang=\"js\"></script>", L"lang=\"lua\""));
    CHECK(Fails(kMeta + L"<settings><number id=\"x\" label=\"x\" default=\"200\"/></settings>", L"default of x"));
    CHECK(Fails(kMeta + L"<settings><number id=\"x\" label=\"x\"/><toggle id=\"x\" label=\"y\"/></settings>", L"declared twice"));
    CHECK(Fails(kMeta + L"<settings><place id=\"p\" label=\"p\"/></settings>", L"a place needs a default"));
    CHECK(Fails(kMeta + L"<settings/><settings/>", L"written twice"));
    CHECK(Fails(kMeta + L"<feed><list id=\"l\" label=\"l\"><secret id=\"s\" label=\"s\" bind=\"https://a.example/*\"/></list></feed>", L"a list's items hold"));
    CHECK(Fails(kMeta + L"<permissions><http url=\"https://a.com/*\"/></permissions>", L"<http> needs a description"));
    CHECK(Fails(kMeta + L"<channel listen=\"a\" label=\"x\"/>", L"declared in <namespace name="));
    CHECK(Fails(kMeta + L"<panel><line><text>{1 +}</text></line></panel>", L"line 2: {1 +}"));
    CHECK(Fails(kMeta + L"{#each Feed.tasks}<panel/>{/each}", L"names the item"));
    CHECK(Fails(kMeta + L"<panel><line><text>{'open}</text></line></panel>", L"not closed"));
    // Format 1's elements take format 1's attributes, written the same way.
    CHECK(Fails(kMeta + L"<panel><line><text value=\"x\">y</text></line></panel>", L"holds its words inside it"));
    CHECK(Fails(kMeta + L"<panel color=\"#FFFFFF\"/>", L"<panel> has no attribute color"));
    CHECK(Fails(kMeta + L"<panel anchor=\"middle\"/>", L"is not a value for anchor"));
    CHECK(Fails(kMeta + L"<panel size=\"$big\"/>", L"is not a value for size"));
    CHECK(Fails(kMeta + L"<panel><line when=\"Media.title\"/></panel>", L"<line> has no attribute when"));
    CHECK(Fails(kMeta + L"<panel><line><bar/></line></panel>", L"needs a value from 0 to 1"));
    CHECK(Fails(kMeta + L"<panel><shadow></shadow></panel>", L"holds nothing"));
    CHECK(Fails(kMeta + L"<panel><line><shadow/></line></panel>", L"<line> cannot hold <shadow>"));
}

TEST(alc_keys_name_a_key_and_what_it_calls) {
    alc::Component c;
    std::wstring error;
    CHECK(Read(L"<meta format=\"2\" name=\"Keys\" pages=\"2\"/>\n<permissions>\n"
               L"<keys key=\"space\" action={Component.nextPage()} description=\"Shows the next page\"/>\n"
               L"<keys key=\"f5\" action={Media.toggle()} description=\"Pauses what plays\"/>\n"
               L"<media allow=\"toggle\" description=\"Pauses what plays\"/>\n"
               L"<system allow=\"volume\" description=\"Turns the volume up\"/>\n"
               L"<keys key=\"q\" action={System.stepVolume(0.05)} description=\"Turns the volume up\"/>\n"
               L"</permissions>\n<panel/>",
               &c, &error));
    if (!error.empty()) std::printf("  %ls\n", error.c_str());
    CHECK(c.keys.size() == 3);
    if (c.keys.size() == 3) {
        CHECK(c.keys[0].key == L"space" && c.keys[0].code == 0x20 && c.keys[0].action == L"component.page.next");
        CHECK(c.keys[0].description == L"Shows the next page");
        CHECK(c.keys[1].code == 0x74 && c.keys[1].action == L"media.toggle");
        CHECK(c.keys[2].code == 'Q' && c.keys[2].action == L"system.volume.step:+5");
    }
    CHECK(alc::KeyCode(L"a") == 'A' && alc::KeyCode(L"z") == 'Z' && alc::KeyCode(L"0") == '0' && alc::KeyCode(L"9") == '9');
    CHECK(alc::KeyCode(L"enter") == 0x0D && alc::KeyCode(L"pagedown") == 0x22 && alc::KeyCode(L"down") == 0x28);
    CHECK(alc::KeyCode(L"f1") == 0x70 && alc::KeyCode(L"f10") == 0x79 && alc::KeyCode(L"f12") == 0x7B && alc::KeyCode(L"f24") == 0x87);
    // F11 always wakes the screen; nor are there keys beyond these names.
    for (const wchar_t *no : {L"f11", L"f25", L"f0", L"f05", L"f1x", L"A", L"Space", L"esc", L"shift", L"volumeup", L"", L"aa"})
        CHECK(alc::KeyCode(no) == 0);

    auto key = [](const std::wstring &attributes) {
        return kMeta + L"<permissions><keys " + attributes + L"/></permissions><panel/>";
    };
    for (const wchar_t *no : {L"esc", L"escape", L"f11", L"fn"})
        CHECK(Fails(key(L"key=\"" + std::wstring(no) + L"\" action={Screen.wake()} description=\"x\""), L"always wake the lock screen"));
    CHECK(Fails(key(L"key=\"shift\" action={Screen.wake()} description=\"x\""), L"<keys key> names a key"));
    CHECK(Fails(key(L"key=\"Space\" action={Screen.wake()} description=\"x\""), L"not Space"));
    CHECK(Fails(key(L"key=\"space\" action={Component.setPage(2)} description=\"x\""), L"Component.setPage takes one value it can carry out"));
    CHECK(Fails(key(L"key=\"space\" action={Service.go()} description=\"x\""), L"Service.go needs a backend script"));
    CHECK(Fails(key(L"key=\"space\" action=\"wake\" description=\"x\""), L"<keys action> calls something"));
    CHECK(Fails(key(L"key=\"space\" description=\"x\""), L"<keys action> calls something"));
    CHECK(Fails(key(L"key=\"space\" action={Screen.wake()}"), L"<keys> needs a description"));
    CHECK(Fails(key(L"key=\"space\" action={Screen.wake()} description=\"x\" when=\"y\""), L"<keys> has no attribute when"));
    CHECK(Fails(key(L"key=\"space\" action={Screen.wake()} description=\"x\"/><keys key=\"space\" action={Theme.next()} description=\"y\""),
                L"the key space is taken twice"));
    std::wstring many = kMeta + L"<permissions>";
    for (wchar_t k = L'a'; k <= L'i'; ++k) many += L"<keys key=\"" + std::wstring(1, k) + L"\" action={Screen.wake()} description=\"x\"/>";
    CHECK(Fails(many + L"</permissions><panel/>", L"at most 8 keys"));
}

TEST(alc_reads_format_1_elements) {
    alc::Component c;
    CHECK(Read(kMeta + L"<panel anchor=\"bottom-left\" enter=\"rise\"><shadow blur=\"0.2\"/><backdrop opacity=\"0.3\" shape=\"plate\"/>"
                       L"<line gap=\"0.5\"><text strike weight=\"semibold\" figures=\"tabular\">x</text><bar value=\"0.5\"/>"
                       L"<spectrum bands=\"32\" mode=\"line\"/></line></panel>",
               &c));
    const Node &panel = c.markup[0];
    CHECK(panel.children.size() == 3 && panel.children[0].name == L"shadow" && panel.children[1].name == L"backdrop");
    CHECK(Read(kMeta + L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>" L"<panel opacity={Battery.level} anchor=\"{'top'}\"><line><bar value={Media.progress}/></line></panel>", &c));
}

TEST(alc_locals_follow_blocks) {
    alc::Component c;
    // {#each} names are seen only inside its body; {@const} names by what follows them.
    CHECK(Fails(kMeta + L"<panel>{#each Feed.tasks as t}<line/>{/each}<line><text>{t}</text></line></panel>", L"unknown name t"));
    CHECK(Fails(kMeta + L"<panel><line><text>{w}</text></line>{@const w = 1}</panel>", L"unknown name w"));
    CHECK(Read(kMeta + L"<panel>{@const w = 1}<line><text>{w}</text></line></panel>", &c));
    CHECK(Read(kMeta + L"<panel>{#each Feed.tasks as t, i}<line><text>{i}. {t.title}</text></line>{/each}</panel>", &c));
}

TEST(alc_chart_needs_values_it_can_read) {
    CHECK(Fails(kMeta + L"<panel><line><chart kind=\"bar\"/></line></panel>", L"a <chart> needs its values"));
    CHECK(Fails(kMeta + L"<panel><line><chart values=\"1 two 3\"/></line></panel>", L"is not a value for values"));
    CHECK(Fails(kMeta + L"<panel><line><chart values=\"1 2\" kind=\"pie\"/></line></panel>", L"is not a value for kind"));
    CHECK(Fails(kMeta + L"<panel><line><chart values=\"1 2\" bars=\"3\"/></line></panel>", L"has no attribute bars"));
    alc::Component c;
    CHECK(Read(kMeta + L"<panel><line><chart values=\"1, 2 - 4\" kind=\"area\" smooth=\"true\" count=\"60\" min=\"0\" max=\"5\"/>"
                       L"<chart values={System.cpuHistory}/></line></panel>",
               &c));
}
