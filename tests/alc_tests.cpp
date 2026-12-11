// Reading format 2 components (component.alc): sections, markup, blocks and the names they use.
#include <map>
#include <string>
#include <vector>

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

// What `nodes` holds besides white space: HTML keeps the spaces between elements where words may be.
std::vector<const Node *> Solid(const std::vector<Node> &nodes) {
    std::vector<const Node *> out;
    for (const Node &n : nodes) {
        bool blank = n.kind == Node::Kind::Text && n.expressions.empty();
        for (const std::wstring &t : n.texts)
            for (wchar_t c : t) blank = blank && (c == L' ' || c == L'\n' || c == L'\t' || c == L'\r');
        if (!blank) out.push_back(&n);
    }
    return out;
}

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
  <div anchor="top-right" size="4">
    {@const w = Store.weather and Store.weather[Settings.where.id .. "/" .. Settings.units]}
    {#if w}
      <p transition:fade>
        <img src="assets/{w.sky}.svg"/>
        <span>{math.floor(w.temp + 0.5)}°</span>
      </p>
    {:else}
      <p style="opacity: 0.6">--°</p>
    {/if}
  </div>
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
<div anchor="top-left" size="3">
  {#if Session.state == "locked"}
    {#each Feed.tasks as t, i}
      {#if i <= Settings.rows}
        <button on:click={Service.finish(i)} class:done={t.done} transition:fade>
          <span>{t.title}</span>
        </button>
      {/if}
    {:else}
      <p class="hint">在 Feed 里写下今天的待办</p>
    {/each}
  {:else if Store.left and Store.left > 0}
    <p>今天还有 {Store.left} 件事</p>
  {/if}
</div>
<style>
  .done { opacity: 0.45; text-decoration: line-through; }
  button:active { scale: 0.97; }
  button:state(pending) { opacity: 0.6; }
  .hint { opacity: 0.6; }
</style>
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
    // Spaces alone between elements are nothing at the top of the markup; inside an element where
    // words may be, they are kept (Solid leaves them out).
    CHECK(guard.branches[0].size() == 1);
    const Node &panel = guard.branches[0][0];
    CHECK(panel.kind == Node::Kind::Element && panel.name == L"div");
    CHECK(panel.Find(L"anchor")->literal == L"top-right");
    const std::vector<const Node *> held = Solid(panel.children);
    CHECK(held.size() == 2);
    if (held.size() != 2) return;
    CHECK(held[0]->kind == Node::Kind::Const && held[0]->item == L"w");
    const Node &inner = *held[1];
    CHECK(inner.kind == Node::Kind::If && Solid(inner.otherwise).size() == 1);
    const std::vector<const Node *> rows = Solid(inner.branches[0]);
    CHECK(rows.size() == 1);
    if (rows.empty()) return;
    const Node &row = *rows[0];
    CHECK(row.name == L"p" && row.directives.size() == 1 && row.directives[0].kind == alc::Directive::Kind::Transition);
    CHECK(row.directives[0].value.name == L"fade" && !row.directives[0].hasValue);
    const std::vector<const Node *> parts = Solid(row.children);
    CHECK(parts.size() == 2);
    if (parts.size() != 2) return;
    const alc::Attribute *src = parts[0]->Find(L"src");
    CHECK(parts[0]->name == L"img" && src && src->kind == alc::Attribute::Kind::Template);
    CHECK(src && src->texts.size() == 2 && src->texts[0] == L"assets/" && src->texts[1] == L".svg");
    const Node &text = *parts[1];
    CHECK(text.name == L"span" && text.children.size() == 1 && text.children[0].kind == Node::Kind::Text);
    CHECK(text.children.size() == 1 && text.children[0].texts.size() == 2 && text.children[0].texts[1] == L"°");
}

TEST(alc_reads_a_todo_component) {
    alc::Component c;
    std::wstring error;
    CHECK(Read(kTodo, &c, &error));
    if (!error.empty()) std::printf("  %ls\n", error.c_str());
    CHECK(c.feed.size() == 1 && c.feed[0].kind == alc::ModuleKind::List && c.feed[0].fields.size() == 2);
    CHECK(c.sheet.rules.size() == 4);
    if (c.markup.empty() || Solid(c.markup[0].children).empty()) return;
    const Node &guard = *Solid(c.markup[0].children)[0];
    CHECK(guard.branches.size() == 2);  // {#if} and {:else if}
    if (guard.branches.size() != 2 || Solid(guard.branches[0]).empty()) return;
    const Node &each = *Solid(guard.branches[0])[0];
    CHECK(each.kind == Node::Kind::Each && each.item == L"t" && each.index == L"i");
    CHECK(Solid(each.otherwise).size() == 1);
    if (Solid(each.children).empty() || Solid(Solid(each.children)[0]->branches[0]).empty()) return;
    const Node &button = *Solid(Solid(each.children)[0]->branches[0])[0];
    CHECK(button.name == L"button" && button.directives.size() == 3);
    if (button.directives.size() != 3) return;
    const alc::Directive &press = button.directives[0];
    CHECK(press.kind == alc::Directive::Kind::On && press.value.name == L"click");
    CHECK(c.expressions[press.value.expression].callee() == L"Service.finish");
    CHECK(button.directives[1].kind == alc::Directive::Kind::Class && button.directives[1].value.name == L"done");
    CHECK(button.directives[2].kind == alc::Directive::Kind::Transition);
}

TEST(alc_text_keeps_its_spaces_and_decodes) {
    alc::Component c;
    CHECK(Read(kMeta + L"<div><p>\n   Hello,\n   {Session.user} &amp; &#x263A;   </p></div>", &c));
    if (c.markup.empty() || c.markup[0].children.empty()) return;
    const Node &text = c.markup[0].children[0];
    CHECK(text.name == L"p" && text.children.size() == 1);
    if (text.children.empty()) return;
    const Node &words = text.children[0];
    CHECK(words.texts.size() == 2);
    if (words.texts.size() != 2) return;
    CHECK(words.texts[0] == L"\n   Hello,\n   ");
    CHECK(words.texts[1] == L" & \x263A   ");
    CHECK(Read(kMeta + L"<div>\n  <p>\n  </p>\n</div>", &c));
    CHECK(c.markup.size() == 1 && Solid(c.markup[0].children).size() == 1);
}

TEST(alc_attribute_values) {
    alc::Component c;
    CHECK(Read(kMeta + L"<div size=\"4\" style:opacity={Battery.level} margin=\"{Battery.level}\" anchor='x {Time.hour} y'><p></p></div>", &c));
    const Node &panel = c.markup[0];
    CHECK(panel.Find(L"size")->kind == alc::Attribute::Kind::Literal);
    CHECK(panel.directives.size() == 1 && panel.directives[0].kind == alc::Directive::Kind::Style && panel.directives[0].value.kind == alc::Attribute::Kind::Expression);
    CHECK(panel.Find(L"margin")->kind == alc::Attribute::Kind::Expression);  // "{x}" is {x}
    CHECK(panel.Find(L"anchor")->kind == alc::Attribute::Kind::Template);
    CHECK(Read(kMeta + L"<div><p><span>{\"}\" .. '{'}</span></p></div>", &c));  // braces in strings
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
                       L"<div><p><button on:click={next}><span>{page}</span></button></p></div>",
               &c));
    CHECK(c.frontend && c.frontend->source.find(L"function next()") != std::wstring::npos);
    CHECK(Fails(kMeta + L"<div><p><span>{page}</span></p></div>", L"unknown name page"));
}

TEST(alc_rejects_bad_files) {
    CHECK(Fails(L"<div></div>", L"must start with <meta"));
    CHECK(Fails(L"<settings/>" + kMeta, L"must start with <meta"));
    CHECK(Fails(L"<meta format=\"1\" name=\"x\"/>", L"component.xml"));
    CHECK(Fails(L"<meta format=\"3\" name=\"x\"/>", L"newer AnimeLogon"));
    CHECK(Fails(L"<meta format=\"2\"/>", L"needs a name"));
    CHECK(Fails(kMeta + kMeta, L"<meta> must come first"));
    CHECK(Fails(kMeta + L"<div><blink></blink></div>", L"unknown element <blink>"));
    CHECK(Fails(kMeta + L"<span>x</span>", L"a panel is a <div> at the top of the markup"));
    CHECK(Fails(kMeta + L"<div><span><div></div></span></div>", L"<span>"));
    CHECK(Fails(kMeta + L"hello", L"words go inside an element"));
    CHECK(Fails(kMeta + L"<div><p><span>{nosuch}</span></p></div>", L"unknown name nosuch"));
    CHECK(Fails(kMeta + L"<div><p><span>{Settings.nosuch}</span></p></div>", L"no setting nosuch"));
    CHECK(Fails(kMeta + L"<div><p><button on:click={Service.go()}></button></p></div>", L"needs a backend script"));
    CHECK(Fails(kMeta + L"<div><p><button on:click={go()}></button></p></div>", L"needs a frontend script"));
    CHECK(Fails(kMeta + L"<div><p><button on:click></button></p></div>", L"needs a handler"));
    CHECK(Fails(kMeta + L"<div><p><span>{Service.go}</span></p></div>", L"called in a handler"));
    CHECK(Fails(kMeta + L"{#if true}<div></div>", L"{#if} is not closed with {/if}"));
    CHECK(Fails(kMeta + L"<div>{#if true}</div>{/if}", L"{/if} is expected before </div>"));
    CHECK(Fails(kMeta + L"{:else}", L"is not inside a block"));
    CHECK(Fails(kMeta + L"<div></p>", L"</div> is expected before </p>"));
    CHECK(Fails(kMeta + L"<div size=\"1\" size=\"2\"></div>", L"written twice"));
    CHECK(Fails(kMeta + L"<div foo:bar=\"1\"></div>", L"unknown directive foo:"));
    CHECK(Fails(kMeta + L"<div><settings/></div>", L"belongs at the top"));
    // Every component's store is shared by the whole machine, so there is no separate public part.
    CHECK(Fails(kMeta + L"<public label=\"x\"/>", L"unknown element <public>"));
    CHECK(Fails(kMeta + L"<div><p><span>{public.left}</span></p></div>", L"unknown name public"));
    CHECK(Fails(kMeta + L"<div><p><span>&nbsp;</span></p></div>", L"unknown entity"));
    CHECK(Fails(kMeta + L"<script lang=\"lua\"></script><script lang=\"lua\"></script>", L"one frontend script"));
    CHECK(Fails(kMeta + L"<script lang=\"js\"></script>", L"lang=\"lua\""));
    CHECK(Fails(kMeta + L"<settings><number id=\"x\" label=\"x\" default=\"200\"/></settings>", L"default of x"));
    CHECK(Fails(kMeta + L"<settings><number id=\"x\" label=\"x\"/><toggle id=\"x\" label=\"y\"/></settings>", L"declared twice"));
    CHECK(Fails(kMeta + L"<settings><place id=\"p\" label=\"p\"/></settings>", L"a place needs a default"));
    CHECK(Fails(kMeta + L"<settings/><settings/>", L"written twice"));
    CHECK(Fails(kMeta + L"<feed><list id=\"l\" label=\"l\"><secret id=\"s\" label=\"s\"/></list></feed>", L"a list's items hold"));
    CHECK(Fails(kMeta + L"<permissions><http url=\"https://a.com/*\"/></permissions>", L"<http> needs a description"));
    CHECK(Fails(kMeta + L"<channel listen=\"a\" label=\"x\"/>", L"declared in <namespace name="));
    CHECK(Fails(kMeta + L"<div><p><span>{1 +}</span></p></div>", L"line 2: {1 +}"));
    CHECK(Fails(kMeta + L"{#each Feed.tasks}<div></div>{/each}", L"names the item"));
    CHECK(Fails(kMeta + L"<div><p><span>{'open}</span></p></div>", L"not closed"));
    // A panel takes the attributes that place it; its look is CSS.
    CHECK(Fails(kMeta + L"<div color=\"#FFFFFF\"></div>", L"takes color in CSS"));
    CHECK(Fails(kMeta + L"<div anchor=\"middle\"></div>", L"is not a value for anchor"));
    CHECK(Fails(kMeta + L"<div size=\"$big\"></div>", L"is not a value for size"));
    CHECK(Fails(kMeta + L"<div><p anchor=\"top\"></p></div>", L"anchor"));
    // What would move it is its anchor's; position: relative only makes it the box its absolutely
    // positioned elements are placed in.
    alc::Component c;
    CHECK(Read(kMeta + L"<div style=\"position: relative\"></div>", &c));
    CHECK(Fails(kMeta + L"<div style=\"position: absolute\"></div>", L"a panel is placed by its anchor"));
    CHECK(Fails(kMeta + L"<div style=\"left: 1em\"></div>", L"a panel is placed by its anchor"));
    CHECK(Fails(kMeta + L"<div style=\"margin: 1rem\"></div>", L"not by margin in its style: <div anchor=\"center\" margin=\"7\">"));
    // A panel the person resizes freely has the box they resize; any other is sized by CSS.
    CHECK(Read(kMeta + L"<div resize=\"free\" width=\"3\" height=\"2\"></div>", &c));
    CHECK(Fails(kMeta + L"<div width=\"3\"></div>", L"takes width in CSS"));
    CHECK(Fails(kMeta + L"<div resize=\"free\" width=\"-1\"></div>", L"is not a value for width on a panel"));
}

TEST(alc_refuses_the_earlier_elements_with_what_to_write) {
    CHECK(Fails(kMeta + L"<panel></panel>", L"<panel> is written <div> now"));
    CHECK(Fails(kMeta + L"<div><line></line></div>", L"<line> outside an <svg> is the old row"));
    CHECK(Fails(kMeta + L"<div><text>x</text></div>", L"<text> is gone"));
    CHECK(Fails(kMeta + L"<div><image src=\"assets/a.png\"/></div>", L"<image> is <img src=\"...\"> now"));
    CHECK(Fails(kMeta + L"<div><shape/></div>", L"<shape> is a <div> with a background"));
    CHECK(Fails(kMeta + L"<div><bar value=\"0.5\"/></div>", L"<bar> is two <div>s now"));
    CHECK(Fails(kMeta + L"<div><slider bind:value={System.volume}/></div>", L"<slider> is <input type=\"range\" bind:value={...}> now"));
    CHECK(Fails(kMeta + L"<div><backdrop/></div>", L"<backdrop> is CSS now"));
    CHECK(Fails(kMeta + L"<div><shadow/></div>", L"<shadow> is CSS now"));
    CHECK(Fails(kMeta + L"<div><animate/></div>", L"<animate> is CSS now"));
    CHECK(Fails(kMeta + L"<div><button on:press={Screen.wake()}>x</button></div>", L"on:press is written on:click now"));
    CHECK(Fails(kMeta + L"<div><button on:click={Screen.wake()} hover:opacity=\"1\">x</button></div>", L"button:hover"));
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
               L"</permissions>\n<div></div>",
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
        return kMeta + L"<permissions><keys " + attributes + L"/></permissions><div></div>";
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
    CHECK(Fails(key(L"key=\"space\" action={Screen.wake()} description=\"x\"/><keys key=\"space\" action={Component.nextPage()} description=\"y\""),
                L"the key space is taken twice"));
    std::wstring many = kMeta + L"<permissions>";
    for (wchar_t k = L'a'; k <= L'i'; ++k) many += L"<keys key=\"" + std::wstring(1, k) + L"\" action={Screen.wake()} description=\"x\"/>";
    CHECK(Fails(many + L"</permissions><div></div>", L"at most 8 keys"));
}

TEST(alc_reads_the_elements_that_draw) {
    alc::Component c;
    std::wstring error;
    CHECK(Read(kMeta + L"<settings><properties><shadow/></properties></settings><div anchor=\"bottom-left\" enter=\"rise\" extend=\"shadow\"><p style=\"margin-top: 0.5em\"><span>x</span>"
                       L"<span class=\"track\"><span class=\"fill\" style=\"width: 50%\"></span></span>"
                       L"<spectrum bands=\"32\" mode=\"line\"/></p></div>",
               &c, &error));
    if (!error.empty()) std::printf("  %ls\n", error.c_str());
    if (c.markup.empty()) return;
    const Node &panel = c.markup[0];
    CHECK(panel.children.size() == 1 && panel.children[0].name == L"p" && panel.children[0].children.size() == 3);
    CHECK(Read(kMeta + L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>"
                       L"<div anchor=\"{'top'}\"><span style:width={Media.progress * 100 .. '%'}></span></div>",
               &c));
}

TEST(alc_locals_follow_blocks) {
    alc::Component c;
    // {#each} names are seen only inside its body; {@const} names by what follows them.
    CHECK(Fails(kMeta + L"<div>{#each Feed.tasks as task}<p></p>{/each}<p><span>{task}</span></p></div>", L"unknown name task"));
    // Outside the block that names it, t is the function of the component's words.
    CHECK(Fails(kMeta + L"<div>{#each Feed.tasks as t}<p></p>{/each}<p><span>{t}</span></p></div>", L"t is the function"));
    CHECK(Fails(kMeta + L"<div><p><span>{w}</span></p>{@const w = 1}</div>", L"unknown name w"));
    CHECK(Read(kMeta + L"<div>{@const w = 1}<p><span>{w}</span></p></div>", &c));
    CHECK(Read(kMeta + L"<div>{#each Feed.tasks as t, i}<p><span>{i}. {t.title}</span></p>{/each}</div>", &c));
}

TEST(alc_chart_needs_values_it_can_read) {
    CHECK(Fails(kMeta + L"<div><p><chart kind=\"bar\"/></p></div>", L"a <chart> needs its values"));
    CHECK(Fails(kMeta + L"<div><p><chart values=\"1 two 3\"/></p></div>", L"is not a value for values"));
    CHECK(Fails(kMeta + L"<div><p><chart values=\"1 2\" kind=\"pie\"/></p></div>", L"is not a value for kind"));
    CHECK(Fails(kMeta + L"<div><p><chart values=\"1 2\" bars=\"3\"/></p></div>", L"has no attribute bars"));
    alc::Component c;
    CHECK(Read(kMeta + L"<div><p><chart values=\"1, 2 - 4\" kind=\"area\" smooth=\"true\" count=\"60\" min=\"0\" max=\"5\"/>"
                       L"<chart values={System.cpuHistory}/></p></div>",
               &c));
}

// --- <import> -------------------------------------------------------------------------------------

namespace {

// Reads `main` with the files of `files` beside it.
bool ReadWith(const std::wstring &main, const std::map<std::wstring, std::wstring> &files, alc::Component *out, std::wstring *error,
              std::string *expanded = nullptr) {
    const alc::Imports imports = [&](const std::wstring &name, std::string *utf8, std::wstring *why) {
        const auto it = files.find(name);
        if (it == files.end()) {
            *why = L"there is no such file beside component.alc";
            return false;
        }
        *utf8 = ToUtf8(it->second);
        return true;
    };
    std::wstring local;
    return alc::Parse(ToUtf8(main), out, error ? error : &local, imports, expanded);
}

bool ImportFails(const std::wstring &main, const std::map<std::wstring, std::wstring> &files, const wchar_t *expected) {
    alc::Component c;
    std::wstring error;
    if (ReadWith(main, files, &c, &error)) return false;
    if (error.find(expected) == std::wstring::npos) {
        std::printf("  unexpected error: %ls\n", error.c_str());
        return false;
    }
    return true;
}

}  // namespace

TEST(alc_imports_put_a_files_text_in_its_place) {
    const std::map<std::wstring, std::wstring> files = {
        {L"feed.alc", L"<feed>\n  <text id=\"city\" label=\"City\"/>\n  <import file=\"more.alc\"/>\n</feed>\n"},
        {L"more.alc", L"<secret id=\"token\" label=\"Token\"/>\n"},
        {L"service.alc", L"<script lang=\"lua\" context=\"service\">\nStore.n = 1\n</script>\n"},
        {L"row.alc", L"<p><span>{Feed.city}</span></p>\n"},
    };
    const std::wstring main = kMeta + L"<import file=\"feed.alc\"/>\n<store><number id=\"n\"/></store>\n<import file=\"service.alc\"/>\n"
                                      L"<permissions><http url=\"https://a.example/*\" description=\"a\"/></permissions>\n"
                                      L"<div>\n  <import file=\"row.alc\"/>\n  <import file=\"row.alc\"/>\n</div>\n";
    alc::Component c;
    std::wstring error;
    std::string expanded;
    CHECK(ReadWith(main, files, &c, &error, &expanded));
    if (!error.empty()) std::printf("  %ls\n", error.c_str());
    // A section's children, a whole section, the scripts and the markup, each where it is imported.
    CHECK(c.feed.size() == 2 && c.feed[0].id == L"city" && c.feed[1].id == L"token");
    CHECK(c.backend && c.backend->file == L"service.alc" && c.backend->line == 1 && c.backend->source.find(L"Store.n = 1") != std::wstring::npos);
    CHECK((c.imports == std::vector<std::wstring>{L"feed.alc", L"more.alc", L"service.alc", L"row.alc"}));
    CHECK(c.markup.size() == 1 && Solid(c.markup[0].children).size() == 2);
    // What a sandbox reads again: every import in place, read without the files.
    CHECK(expanded.find("<import") == std::string::npos && expanded.find("Store.n = 1") != std::string::npos);
    alc::Component again;
    CHECK(alc::Parse(expanded, &again, &error) && again.feed.size() == 2 && again.imports.empty() && again.backend && again.backend->file.empty());
    // Nothing in a script is an import.
    alc::Component script;
    CHECK(Read(kMeta + L"<script lang=\"lua\" context=\"service\">\nlocal s = '<import file=\"x.alc\"/>'\n</script>\n<div><p><span>x</span></p></div>",
               &script) &&
          script.backend && script.backend->source.find(L"<import") != std::wstring::npos && script.imports.empty());
}

TEST(alc_imports_say_which_file_and_line_is_wrong) {
    // In a file imported, its own line; after an import, component.alc's.
    CHECK(ImportFails(kMeta + L"<import file=\"bad.alc\"/>\n<div><p><span>x</span></p></div>",
                      {{L"bad.alc", L"<feed>\n  <nonsense id=\"x\" label=\"x\"/>\n</feed>\n"}}, L"bad.alc:2: "));
    CHECK(ImportFails(kMeta + L"<import file=\"three.alc\"/>\n<div><p><span>{nope}</span></p></div>",
                      {{L"three.alc", L"<store>\n<number id=\"a\"/>\n</store>\n"}}, L"line 3: "));
    // Whole elements only, read where they stand.
    CHECK(ImportFails(kMeta + L"<import file=\"open.alc\"/>\n", {{L"open.alc", L"<div><p><span>x</span></p>"}}, L"open.alc:1: "));
    CHECK(ImportFails(kMeta + L"<div><p><span>x</span></p><import file=\"close.alc\"/>\n",
                      {{L"close.alc", L"</div>"}}, L"closes what the file did not open"));
    CHECK(ImportFails(kMeta + L"<feed><import file=\"close.alc\"/></feed><div><p><span>x</span></p></div>",
                      {{L"close.alc", L"</feed>"}}, L"closes what the file did not open"));
    CHECK(ImportFails(kMeta + L"<import file=\"meta.alc\"/>\n<div><p><span>x</span></p></div>",
                      {{L"meta.alc", L"<meta format=\"2\" name=\"x\" author=\"x\"/>"}}, L"meta.alc:1: <meta> must come first"));
    CHECK(ImportFails(L"<import file=\"a.alc\"/>\n" + kMeta, {{L"a.alc", L""}}, L"must start with <meta"));
}

// Each part of a path an asset is named by is a name a file may have on Windows 10, whatever the
// extension and case: con, prn, aux, nul, com1 to com9 and lpt1 to lpt9 are its devices' names.
TEST(alc_assets_never_have_a_devices_name) {
    for (const wchar_t *name : {L"con", L"CON", L"nul.png", L"Aux.tar.gz", L"com1", L"LPT9.wav", L"prn "})
        CHECK(alc::IsDeviceName(name));
    for (const wchar_t *name : {L"console", L"com0", L"com10", L"lpt", L"nul_", L"xcon", L"", L".con"})
        CHECK(!alc::IsDeviceName(name));
    CHECK(alc::DeviceNameIn(L"assets/icons/Nul.png") == L"Nul.png" && alc::DeviceNameIn(L"assets/com3/a.png") == L"com3" &&
          alc::DeviceNameIn(L"assets/a.png").empty());
    for (const wchar_t *path : {L"assets/con.png", L"assets/AUX.svg", L"assets/lpt1/sun.png", L"assets/nul.wav"})
        CHECK(!alc::IsAssetPath(path));
    CHECK(alc::IsAssetPath(L"assets/console.png") && alc::IsAssetPath(L"assets/com0/sun.png"));
    CHECK(Fails(kMeta + L"<div><p><img src=\"assets/icons/con.png\"/></p></div>", L"src assets/icons/con.png: con is a name Windows keeps for a device"));
    CHECK(Fails(kMeta + L"<div><p><sound src=\"assets/nul.wav\"/>x</p></div>", L"nul is a name Windows keeps for a device"));
    CHECK(Fails(kMeta + L"<div><p><button on:click={Screen.wake()} sound=\"assets/com2.wav\">x</button></p></div>", L"com2 is a name Windows keeps"));
}

TEST(alc_imports_are_files_beside_it_never_itself) {
    const std::wstring panel = L"<div><p><span>x</span></p></div>";
    for (const wchar_t *name : {L"../x.alc", L"Feed.alc", L"x.xml", L"sub/x.alc", L"component.alc", L"x y.alc", L".alc"})
        CHECK(ImportFails(kMeta + L"<import file=\"" + name + L"\"/>" + panel, {}, L"names a .alc file beside component.alc"));
    CHECK(ImportFails(kMeta + L"<import file=\"\"/>" + panel, {}, L"<import> names a file"));
    CHECK(ImportFails(kMeta + L"<import file={Settings.x}/>" + panel, {}, L"<import file> is written out, not computed"));
    CHECK(ImportFails(kMeta + L"<import file=\"a.alc\" x=\"1\"/>" + panel, {{L"a.alc", L""}}, L"has no attribute x"));
    CHECK(ImportFails(kMeta + L"<import file=\"a.alc\"></import>" + panel, {{L"a.alc", L""}}, L"<import> holds nothing"));
    CHECK(ImportFails(kMeta + L"<import file=\"nothing.alc\"/>" + panel, {}, L"nothing.alc cannot be read: there is no such file"));
    // A name Windows keeps for a device, which Windows 10 opens instead of a file: refused as that.
    for (const wchar_t *name : {L"con.alc", L"nul.alc", L"com1.alc", L"lpt9.alc", L"aux.alc", L"prn.alc"}) {
        CHECK(!alc::IsImportName(name));
        CHECK(ImportFails(kMeta + L"<import file=\"" + name + L"\"/>" + panel, {{name, L""}}, L"is a name Windows keeps for a device"));
    }
    CHECK(alc::IsImportName(L"console.alc") && alc::IsImportName(L"com10.alc") && alc::IsImportName(L"conn.alc"));
    // Without the files: refused, not passed over.
    CHECK(Fails(kMeta + L"<import file=\"a.alc\"/>" + panel, L"which are not here"));
    // Never through itself, nor deeper than 8.
    CHECK(ImportFails(kMeta + L"<import file=\"a.alc\"/>" + panel, {{L"a.alc", L"<import file=\"a.alc\"/>"}}, L"a.alc imports itself"));
    CHECK(ImportFails(kMeta + L"<import file=\"a.alc\"/>" + panel, {{L"a.alc", L"<import file=\"b.alc\"/>"}, {L"b.alc", L"<import file=\"a.alc\"/>"}},
                      L"b.alc:1: a.alc imports itself"));
    auto chain = [](int n) {
        std::map<std::wstring, std::wstring> files;
        for (int i = 1; i < n; ++i) files[L"f" + std::to_wstring(i) + L".alc"] = L"<import file=\"f" + std::to_wstring(i + 1) + L".alc\"/>";
        files[L"f" + std::to_wstring(n) + L".alc"] = L"<store><number id=\"a\"/></store>";
        return files;
    };
    alc::Component deep;
    CHECK(ReadWith(kMeta + L"<import file=\"f1.alc\"/>" + panel, chain(8), &deep, nullptr) && deep.store.size() == 1 && deep.imports.size() == 8);
    CHECK(ImportFails(kMeta + L"<import file=\"f1.alc\"/>" + panel, chain(9), L"imports nest at most 8 deep"));
    // 512 KB in all.
    CHECK(ImportFails(kMeta + L"<import file=\"big.alc\"/>" + panel, {{L"big.alc", std::wstring(520 * 1024, L' ')}}, L"at most 512 KB together"));
}
