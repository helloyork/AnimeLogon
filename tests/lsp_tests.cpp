// The language server (parser lsp): the reference's words it shows and that they name only what the
// readers take (lspdocs.h), its lenient reading of a component.alc being typed (lspsource.h), and its
// answers and checks (lspservice.h).
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/backendruntime.h"
#include "animelogon/backendwire.h"
#include "animelogon/components.h"
#include "animelogon/css.h"
#include "animelogon/expr.h"
#include "animelogon/frontruntime.h"
#include "animelogon/frontwire.h"
#include "animelogon/luaenv.h"
#include "animelogon/text.h"
#include "checker.h"
#include "json.h"
#include "lauxlib.h"
#include "lua.h"
#include "lspdocs.h"
#include "lspservice.h"
#include "lspsource.h"
#include "vocabulary.h"

using namespace animelogon;
using namespace animelogon::lsp;
namespace fs = std::filesystem;

namespace {

std::string ReadBytes(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

const Docs &TheDocs() {
    static const Docs docs = ReadDocs(ReadBytes(fs::path(ANIMELOGON_REFERENCE_DIR) / L"format-2.md"), ReadBytes(fs::path(ANIMELOGON_REFERENCE_DIR) / L"css.md"));
    return docs;
}

bool Has(const std::vector<std::wstring> &v, const std::wstring &s) { return std::find(v.begin(), v.end(), s) != v.end(); }

// Whether `name` is among `known`, saying which when it is not.
bool Known(const std::vector<std::wstring> &known, const std::wstring &name) {
    if (Has(known, name)) return true;
    std::printf("  not known to the readers: %s\n", ToUtf8(name).c_str());
    return false;
}

// A context at the place of the '|' in `marked`, which is taken out.
Context At(const std::wstring &marked) {
    const size_t at = marked.find(L'|');
    const std::wstring text = marked.substr(0, at) + marked.substr(at + 1);
    static std::wstring kept;
    static std::unique_ptr<Element> root;
    kept = text;
    root = Scan(kept);
    return ContextAt(kept, *root, at);
}

struct Folder {
    fs::path root;
    Folder() {
        std::error_code ec;
        root = fs::temp_directory_path(ec) / (L"animelogon-lsp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        fs::create_directories(root / L"assets", ec);
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void File(const std::wstring &name, const std::string &bytes) const {
        std::ofstream(root / name, std::ios::binary) << bytes;
    }
};

json::Value Parsed(const std::wstring &text) {
    json::Value v;
    json::Parse(text, &v);
    return v;
}

}  // namespace

TEST(LspReadsTheReferenceAndItNamesOnlyWhatTheReadersTake) {
    const Docs &d = TheDocs();
    CHECK(FindElement(d, L"index-parts", L"settings") && FindElement(d, L"index-parts", L"script"));
    // The two kinds of <script> are one element, told in one description.
    const ElementDoc *script = FindElement(d, L"index-parts", L"script");
    CHECK(script->written.find(L"context=\"service\"") != std::wstring::npos && script->summary.find(L"interface script") != std::wstring::npos);
    const ElementDoc *number = FindElement(d, L"settings-kinds", L"number");
    CHECK(number && number->detail.find(L"`min`") != std::wstring::npos);
    CHECK(FindElement(d, L"data-feed", L"secret") && FindElement(d, L"permissions-permissions", L"http"));
    CHECK(d.fields.count(L"Time") && d.fields.count(L"Battery") && d.fields.count(L"Power") && d.fields.count(L"Media"));
    const auto &battery = d.fields.at(L"Battery");
    CHECK(std::any_of(battery.begin(), battery.end(), [](const FieldDoc &f) { return f.name == L"percent"; }));
    const auto &time = d.fields.at(L"Time");
    CHECK(std::any_of(time.begin(), time.end(), [](const FieldDoc &f) { return f.name == L"at" && f.written == L"at(zone)"; }));
    CHECK(d.css.count(L"display") && Has(d.css.at(L"display").values, L"flex") && d.css.at(L"color").inherited);
    // What the reference describes, the readers take: its markup elements, the objects of runtime
    // data and the CSS properties are all names the readers know.
    const std::vector<std::wstring> markup = alc::MarkupElements();
    for (const ElementDoc &e : d.elements.at(L"markup-elements")) {
        if (e.name == L"style") continue;
        CHECK(Known(markup, e.name));
    }
    for (const auto &[object, fields] : d.fields) CHECK(Known(alc::ReservedNames(), object));
    const std::vector<std::wstring> properties = css::PropertyNames();
    for (const auto &[name, doc] : d.css) CHECK(Known(properties, name));
    CHECK(Plain(L"see [Settings](#settings) and [Data](#data).") == L"see Settings and Data.");
}

TEST(LspFindsItsWayRoundAComponentBeingTyped) {
    Context c = At(L"<settings>\n  <tog|");
    CHECK(c.where == Where::TagName && c.word == L"tog" && Section(c.element->parent) == L"settings");
    c = At(L"<settings>\n  <toggle id=\"a\" |/>\n</settings>");
    CHECK(c.where == Where::AttributeName && c.tag == L"toggle");
    c = At(L"<div class=\"clock ro|\"></div>");
    CHECK(c.where == Where::AttributeValue && c.attribute == L"class" && c.word == L"ro");
    c = At(L"<div>\n  <p>{Settings.date.co|}</p>\n</div>");
    CHECK(c.where == Where::Expression && c.word == L"co" && c.chain == std::vector<std::wstring>({L"Settings", L"date"}));
    c = At(L"<div anchor={Settings.cor|} size=\"9\"></div>");
    CHECK(c.where == Where::Expression && c.attribute == L"anchor" && c.chain == std::vector<std::wstring>({L"Settings"}));
    c = At(L"<p style=\"width: {Battery.le|}%\"></p>");
    CHECK(c.where == Where::Expression && c.chain == std::vector<std::wstring>({L"Battery"}));
    c = At(L"<p style=\"font-we|\"></p>");
    CHECK(c.where == Where::Style && c.word == L"font-we");
    c = At(L"<style>\n  .row { display: fl| }\n</style>");
    CHECK(c.where == Where::StyleValue && c.property == L"display" && c.word == L"fl");
    c = At(L"<style>\n  .ro| { display: flex; }\n</style>");
    CHECK(c.where == Where::Text);
    c = At(L"<script lang=\"lua\" context=\"service\">\n  local x = Session.ac|\n</script>");
    CHECK(c.where == Where::Script && c.service && c.chain == std::vector<std::wstring>({L"Session"}));
    c = At(L"<script lang=\"lua\">\n  -- Time.|\n</script>");
    CHECK(c.where == Where::Comment);
    c = At(L"<div>\n  <p>{t(\"Hel|\")}</p>\n</div>");
    CHECK(c.where == Where::Text);  // in a string: nothing to complete
    c = At(L"<div>\n  <p>a {a < b} c</p>\n  </|");
    CHECK(c.where == Where::TagName && c.closing);
    // A tag left open is closed where an enclosing one closes.
    const std::wstring text = L"<settings>\n  <group id=\"date\">\n    <color id=\"color\" label=\"Ink\"/>\n</settings>\n<feed>\n  <text id=\"city\"/>\n</feed>";
    const auto root = Scan(text);
    std::vector<std::wstring> paths;
    for (const Declared &d : Declarations(*root)) paths.push_back(d.path);
    CHECK(paths == std::vector<std::wstring>({L"Settings.date", L"Settings.date.color", L"Feed.city"}));
    CHECK(PositionOf(L"a\nbc\r\nd", 6).line == 2 && OffsetOf(L"a\nbc\r\nd", {1, 1}) == 3);
}

TEST(LspNamesFilesByTheirUris) {
    const fs::path p = L"D:\\My Components\\h\x00E9llo\\component.alc";
    const std::wstring uri = UriOf(p);
    CHECK(uri == L"file:///D:/My%20Components/h%C3%A9llo/component.alc");
    CHECK(PathOf(uri) == p);
    CHECK(PathOf(L"file:///d%3A/My%20Components/h%C3%A9llo/component.alc") == p);
    CHECK(PathOf(L"file://server/share/x.alc") == fs::path(L"\\\\server\\share\\x.alc"));
}

TEST(LspChecksWhatIsTypedAndAnswers) {
    Folder f;
    const std::string good = "<meta format=\"2\" name=\"T\" category=\"time\"/>\n<settings>\n  <color id=\"ink\" label=\"Ink\" default=\"#FFFFFF\"/>\n</settings>\n"
                             "<div anchor=\"bottom-left\" class=\"t\" style:color={Settings.ink}>\n  <p>{Time.text}</p>\n</div>\n<style>\n  .t { opacity: 1; }\n</style>\n";
    f.File(L"component.alc", good);
    Service s(TheDocs(), L"1.2.0");
    const std::wstring uri = UriOf(f.root / L"component.alc");
    std::vector<std::wstring> out = s.Handle(Parsed(L"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}"), 0);
    CHECK(out.size() == 1 && Parsed(out[0])[L"result"][L"serverInfo"][L"version"].Str() == L"1.2.0");
    // What is typed, not saved, is checked once the typing stops.
    std::wstring bad = FromUtf8(good);
    bad.replace(bad.find(L"<p>"), 3, L"<p fade=\"1\">");
    json::Writer open;
    open.BeginObject().Member(L"jsonrpc", L"2.0").Member(L"method", L"textDocument/didOpen").Key(L"params").BeginObject();
    open.Key(L"textDocument").BeginObject().Member(L"uri", uri).Member(L"languageId", L"alc").Member(L"version", 1).Member(L"text", bad);
    open.EndObject().EndObject().EndObject();
    CHECK(s.Handle(Parsed(open.text()), 10).empty());
    CHECK(s.NextDue() == 10);
    out = s.RunDue(10);
    CHECK(out.size() == 1);
    const json::Value note = Parsed(out.empty() ? L"" : out[0]);
    CHECK(note[L"method"].Str() == L"textDocument/publishDiagnostics" && note[L"params"][L"uri"].Str() == uri);
    const json::Value &first = note[L"params"][L"diagnostics"][size_t(0)];
    CHECK(first[L"severity"].Num() == 1 && first[L"message"].Str().find(L"fade") != std::wstring::npos);
    // It marks the attribute the element has not got.
    CHECK(first[L"range"][L"start"][L"line"].Num() == 5 && first[L"range"][L"start"][L"character"].Num() == 5 && first[L"range"][L"end"][L"character"].Num() == 9);
    // Mended in the editor: the problem goes, as soon as the typing stops.
    json::Writer change;
    change.BeginObject().Member(L"jsonrpc", L"2.0").Member(L"method", L"textDocument/didChange").Key(L"params").BeginObject();
    change.Key(L"textDocument").BeginObject().Member(L"uri", uri).Member(L"version", 2).EndObject();
    change.Key(L"contentChanges").BeginArray().BeginObject().Member(L"text", FromUtf8(good)).EndObject().EndArray();
    change.EndObject().EndObject();
    s.Handle(Parsed(change.text()), 20);
    CHECK(s.RunDue(20).empty() && s.NextDue() == 20 + Service::kQuiet);
    out = s.RunDue(21);
    CHECK(out.size() == 1 && Parsed(out[0])[L"params"][L"diagnostics"].Items().empty());
    // Completion of a setting's id, and a description of it.
    const std::wstring line5 = L"  <p>{Time.text}</p>";
    auto ask = [&](const wchar_t *method, int line, int character) {
        json::Writer w;
        w.BeginObject().Member(L"jsonrpc", L"2.0").Member(L"id", 7).Member(L"method", method).Key(L"params").BeginObject();
        w.Key(L"textDocument").BeginObject().Member(L"uri", uri).EndObject();
        w.Key(L"position").BeginObject().Member(L"line", line).Member(L"character", character).EndObject();
        w.EndObject().EndObject();
        const std::vector<std::wstring> r = s.Handle(Parsed(w.text()), 30);
        return r.empty() ? json::Value() : Parsed(r[0])[L"result"];
    };
    const json::Value items = ask(L"textDocument/completion", 4, 61)[L"items"];
    CHECK(items.Items().size() == 1 && items[size_t(0)][L"label"].Str() == L"ink");
    const json::Value fields = ask(L"textDocument/completion", 5, 11)[L"items"];
    CHECK(std::any_of(fields.Items().begin(), fields.Items().end(), [](const json::Value &i) { return i[L"label"].Str() == L"hour"; }));
    CHECK(ask(L"textDocument/hover", 4, 59)[L"contents"][L"value"].Str().find(L"<color>") != std::wstring::npos);
    CHECK(ask(L"textDocument/definition", 4, 59)[L"range"][L"start"][L"line"].Num() == 2);
    // Done: shutdown, then exit with 0.
    s.Handle(Parsed(L"{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"shutdown\"}"), 40);
    s.Handle(Parsed(L"{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}"), 40);
    CHECK(s.exited() && s.exitCode() == 0);
}

// --- the vocabulary -------------------------------------------------------------------------------

namespace {

// `sample` with `attributes` where its '@' is, read by the readers: whether it is taken, saying why
// not when it is not. An <import> reads a small Feed.
bool Takes(const std::wstring &sample, const std::wstring &attributes, const std::wstring &what) {
    std::wstring text = sample;
    const size_t at = text.find(L'@');
    if (at == std::wstring::npos) {
        std::printf("  %s: its sample has no @\n", ToUtf8(what).c_str());
        return false;
    }
    text.replace(at, 1, attributes);
    const alc::Imports imports = [](const std::wstring &, std::string *utf8, std::wstring *) {
        *utf8 = "<feed>\n<text id=\"city\" label=\"City\"/>\n</feed>\n";
        return true;
    };
    alc::Component c;
    std::wstring why;
    if (alc::Parse(ToUtf8(text), &c, &why, imports)) return true;
    std::printf("  %s refused: %s\n", ToUtf8(what).c_str(), ToUtf8(why).c_str());
    return false;
}

std::wstring Written(const std::wstring &name, const std::wstring &value) {
    return L" " + name + (value.size() > 1 && value[0] == L'{' ? L"=" + value : L"=\"" + value + L"\"");
}

}  // namespace

TEST(LspVocabularyNamesOnlyWhatTheReadersTake) {
    size_t tried = 0;
    for (const ElementWord &e : Elements()) {
        const std::wstring where = (e.section.empty() ? L"top" : e.section) + L" <" + e.name + L">";
        CHECK(!e.about.empty());
        // The element with what it needs, but what its sample's tag already writes.
        auto needed = [&](const std::wstring &sample, const std::wstring &but) {
            const size_t at = sample.find(L'@');
            const size_t lt = sample.rfind(L'<', at);
            const std::wstring tag = at == std::wstring::npos || lt == std::wstring::npos ? L"" : sample.substr(lt, at - lt);
            std::wstring out;
            for (const AttributeWord &b : e.attributes)
                if (b.required && b.name != but && tag.find(L" " + b.name + L"=") == std::wstring::npos) out += Written(b.name, b.example);
            return out;
        };
        CHECK(Takes(e.sample, needed(e.sample, L""), where));
        // Each attribute, with its example and with each value it lists.
        for (const AttributeWord &a : e.attributes) {
            CHECK(!a.about.empty() && !a.example.empty());
            const std::wstring &sample = a.sample.empty() ? e.sample : a.sample;
            const std::wstring others = needed(sample, a.name);
            std::vector<std::wstring> values = {a.example};
            for (const std::wstring &v : a.values)
                if (v != a.example) values.push_back(v);
            for (const std::wstring &v : values) {
                CHECK(Takes(sample, others + Written(a.name, v), where + L" " + a.name + L"=" + v));
                ++tried;
            }
        }
    }
    CHECK(tried > 300);
    CHECK(FindWord(L"properties", L"number") == FindWord(L"settings", L"number") && FindWord(L"", L"div") != FindWord(L"markup", L"div"));
    CHECK(Parameters(L"every(seconds, fn)") == std::vector<std::wstring>({L"seconds", L"fn"}) && Parameters(L"os.clock()").empty());
}

TEST(LspVocabularyHasAllTheReadersList) {
    // Every element markup may hold, every panel attribute, every category.
    for (const std::wstring &e : alc::MarkupElements()) {
        if (!FindWord(L"markup", e)) std::printf("  no word for <%s>\n", ToUtf8(e).c_str());
        CHECK(FindWord(L"markup", e) != nullptr);
    }
    const ElementWord *panel = FindWord(L"", L"div");
    for (const std::wstring &a : alc::PanelAttributes()) CHECK(FindAttribute(*panel, a) != nullptr);
    const ElementWord *meta = FindWord(L"", L"meta");
    for (const wchar_t *c : kComponentCategories) CHECK(Has(FindAttribute(*meta, L"category")->values, c));
    for (const std::wstring &e : alc::PointerElements())
        for (const std::wstring &ev : alc::PointerEvents()) CHECK(FindAttribute(*FindWord(L"markup", e), L"on:" + ev) != nullptr);
    // The markup's functions: those expressions call, both ways, each signature taking as many as it may.
    const std::vector<expr::FunctionInfo> functions = expr::Functions();
    CHECK(functions.size() == MarkupFunctions().size());
    for (const expr::FunctionInfo &f : functions) {
        const FunctionWord *w = FindFunction(f.name);
        if (!w) std::printf("  no word for the function %s\n", ToUtf8(f.name).c_str());
        CHECK(w != nullptr);
        if (!w) continue;
        const std::vector<std::wstring> p = Parameters(w->signature);
        const bool any = !p.empty() && p.back() == L"...";
        CHECK(any ? f.max == -1 : (int)p.size() == f.max);
    }
}

namespace {

// What each of `names` is in the script `state` runs, by name: "nil", "table", "function"...
std::map<std::wstring, std::string> TypesIn(luaenv::State *state, const std::vector<std::wstring> &names) {
    std::map<std::wstring, std::string> out;
    if (!state) return out;
    std::string list;
    for (const std::wstring &n : names) list += "'" + ToUtf8(n) + "',";
    const std::string probe = "local out = {}\nfor _, name in ipairs({" + list + "}) do\n  local v = _G\n"
                              "  for part in name:gmatch('[^.]+') do\n    if type(v) == 'table' then v = rawget(v, part) or v[part] else v = nil end\n  end\n"
                              "  out[#out + 1] = name .. '=' .. type(v)\nend\nreturn table.concat(out, '\\n')";
    std::string error;
    if (!state->Load(probe, "probe", 1, &error)) {
        std::printf("  the probe does not compile: %s\n", error.c_str());
        return out;
    }
    state->Arm(2'000'000);
    lua_State *L = state->L();
    const int status = lua_pcall(L, 0, 1, 0);
    state->Disarm();
    const std::string text = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    if (status != LUA_OK) {
        std::printf("  the probe failed: %s\n", text.c_str());
        return out;
    }
    size_t at = 0;
    while (at < text.size()) {
        size_t eol = text.find('\n', at);
        if (eol == std::string::npos) eol = text.size();
        const std::string line = text.substr(at, eol - at);
        const size_t eq = line.rfind('=');
        out[FromUtf8(line.substr(0, eq))] = line.substr(eq + 1);
        at = eol + 1;
    }
    return out;
}

}  // namespace

TEST(LspLuaWordsAreThereInTheirScripts) {
    std::vector<std::wstring> names;
    for (const LuaWord &w : LuaWords()) names.push_back(w.name);
    for (const std::wstring &r : alc::ReservedNames()) names.push_back(r);
    // The background script, as backend.exe starts it.
    backend::Runtime background([](const backend::Message &) {}, [] { return 100.0; });
    backend::Message start;
    start.kind = backend::Kind::Start;
    start.component = L"c1";
    start.source = "x = 1";
    start.line = 1;
    start.instructions = 2'000'000;
    start.memory = 32ull * 1024 * 1024;
    start.locked = true;
    start.user = L"alt";
    CHECK(background.Start(start));
    const auto back = TypesIn(background.state(), names);
    // The interface script, as frontend.exe starts it for a placement.
    front::Runtime interface(7, [](const front::Message &) {}, [] { return 100.0; });
    front::Message open;
    open.kind = front::Kind::Start;
    open.component = L"c1";
    open.source = "x = 1";
    open.line = 1;
    auto block = std::make_shared<expr::Table>();
    block->fields[L"Feed"] = expr::Value::Of(std::make_shared<expr::Table>());
    block->fields[L"Store"] = expr::Value::Of(std::make_shared<expr::Table>());
    open.store = expr::Value::Of(block);
    open.instructions = 2'000'000;
    open.memory = 16ull * 1024 * 1024;
    open.locked = true;
    open.user = L"alt";
    front::PlacementScript placement;
    placement.instance = 7;
    CHECK(interface.Start(open, placement));
    const auto front = TypesIn(interface.state(), names);
    CHECK(!back.empty() && !front.empty());
    auto is = [](const std::map<std::wstring, std::string> &types, const std::wstring &name) {
        const auto it = types.find(name);
        return it != types.end() && it->second != "nil";
    };
    // Every word is there in each script it is said to be in; the background script has Fetch only
    // once the component declares a <fetch>, which this one does not.
    for (const LuaWord &w : LuaWords()) {
        CHECK(!w.about.empty());
        const bool declared = w.name == L"Fetch";
        if ((w.scripts & kBackground) && !declared && !is(back, w.name)) std::printf("  not in the background script: %s\n", ToUtf8(w.name).c_str());
        if ((w.scripts & kInterface) && !is(front, w.name)) std::printf("  not in the interface script: %s\n", ToUtf8(w.name).c_str());
        CHECK(!(w.scripts & kBackground) || declared || is(back, w.name));
        CHECK(!(w.scripts & kInterface) || is(front, w.name));
        // A signature is the name called.
        CHECK(w.signature.empty() || w.signature.rfind(w.name + L"(", 0) == 0);
    }
    // And every name AnimeLogon reserves that a script has, it has a word for.
    for (const std::wstring &r : alc::ReservedNames()) {
        if (is(back, r) && !FindLua(r, kBackground)) std::printf("  no word for %s in the background script\n", ToUtf8(r).c_str());
        if (is(front, r) && !FindLua(r, kInterface)) std::printf("  no word for %s in the interface script\n", ToUtf8(r).c_str());
        CHECK(!is(back, r) || FindLua(r, kBackground));
        CHECK(!is(front, r) || FindLua(r, kInterface));
    }
}

// --- completion, signatures and quick fixes ---------------------------------------------------------

namespace {

// An editor with one component open: what it asks and what comes back.
struct Editor {
    Folder folder;
    Service service{TheDocs(), L"1.2.0"};
    std::wstring uri, text;

    // Opens `marked` as component.alc; the place of its '|', taken out, is `at`.
    explicit Editor(const std::wstring &marked) {
        at = marked.find(L'|');
        text = at == std::wstring::npos ? marked : marked.substr(0, at) + marked.substr(at + 1);
        folder.File(L"component.alc", ToUtf8(text));
        uri = UriOf(folder.root / L"component.alc");
        json::Writer open;
        open.BeginObject().Member(L"jsonrpc", L"2.0").Member(L"method", L"textDocument/didOpen").Key(L"params").BeginObject();
        open.Key(L"textDocument").BeginObject().Member(L"uri", uri).Member(L"languageId", L"alc").Member(L"version", 1).Member(L"text", text);
        open.EndObject().EndObject().EndObject();
        service.Handle(Parsed(open.text()), 0);
    }
    size_t at = 0;

    json::Value Ask(const wchar_t *method, const std::wstring &extra = L"") { return Answer(method, extra)[L"result"]; }
    // The whole response, its error when there is one.
    json::Value Answer(const wchar_t *method, const std::wstring &extra = L"") {
        const Position p = PositionOf(text, at);
        const std::wstring body = L"{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"" + std::wstring(method) + L"\",\"params\":{\"textDocument\":{\"uri\":" +
                                  JsonString(uri) + L"},\"position\":{\"line\":" + std::to_wstring(p.line) + L",\"character\":" +
                                  std::to_wstring(p.character) + L"}" + extra + L"}}";
        const std::vector<std::wstring> out = service.Handle(Parsed(body), 1);
        return out.empty() ? json::Value() : Parsed(out[0]);
    }
    static std::wstring JsonString(const std::wstring &s) {
        json::Writer w;
        w.String(s);
        return w.text();
    }
    // (The answer is kept while its items are read: a loop over a temporary's insides would read freed memory.)
    std::vector<std::wstring> Labels() {
        std::vector<std::wstring> out;
        const json::Value answer = Ask(L"textDocument/completion");
        for (const json::Value &i : answer[L"items"].Items()) out.push_back(i[L"label"].Str());
        return out;
    }
    json::Value Item(const std::wstring &label) {
        const json::Value answer = Ask(L"textDocument/completion");
        for (const json::Value &i : answer[L"items"].Items())
            if (i[L"label"].Str() == label) return i;
        return {};
    }
    // The diagnostics the check publishes for component.alc, as JSON texts.
    std::vector<std::wstring> Diagnostics() {
        std::vector<std::wstring> out;
        for (const std::wstring &m : service.RunDue(100)) {
            const json::Value note = Parsed(m);
            if (note[L"params"][L"uri"].Str() != uri) continue;
            for (const json::Value &d : note[L"params"][L"diagnostics"].Items()) {
                // Only what the editor sends back: the range, message, source, code and data.
                json::Writer w;
                w.BeginObject().Key(L"range").BeginObject();
                for (const wchar_t *end : {L"start", L"end"})
                    w.Key(end).BeginObject().Member(L"line", (int)d[L"range"][end][L"line"].Num()).Member(L"character", (int)d[L"range"][end][L"character"].Num()).EndObject();
                w.EndObject().Member(L"message", d[L"message"].Str()).Member(L"source", d[L"source"].Str());
                if (d[L"code"].IsString()) {
                    w.Member(L"code", d[L"code"].Str()).Key(L"data").BeginArray();
                    for (const json::Value &x : d[L"data"].Items()) w.String(x.Str());
                    w.EndArray();
                }
                w.EndObject();
                out.push_back(w.text());
            }
        }
        return out;
    }
    // The quick fixes for `diagnostic`.
    json::Value Fixes(const std::wstring &diagnostic) {
        const std::wstring body = L"{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/codeAction\",\"params\":{\"textDocument\":{\"uri\":" +
                                  JsonString(uri) + L"},\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,\"character\":0}}," +
                                  L"\"context\":{\"diagnostics\":[" + diagnostic + L"]}}}";
        const std::vector<std::wstring> out = service.Handle(Parsed(body), 1);
        return out.empty() ? json::Value() : Parsed(out[0])[L"result"];
    }
    // The text with a fix's edits to it made.
    std::wstring Applied(const json::Value &fix) const {
        std::vector<std::pair<std::pair<size_t, size_t>, std::wstring>> edits;
        for (const auto &[file, list] : fix[L"edit"][L"changes"].Members())
            for (const json::Value &e : list.Items()) {
                const json::Value &r = e[L"range"];
                edits.push_back({{OffsetOf(text, {(int)r[L"start"][L"line"].Num(), (int)r[L"start"][L"character"].Num()}),
                                  OffsetOf(text, {(int)r[L"end"][L"line"].Num(), (int)r[L"end"][L"character"].Num()})},
                                 e[L"newText"].Str()});
            }
        std::sort(edits.begin(), edits.end(), [](const auto &a, const auto &b) { return a.first.first > b.first.first; });
        std::wstring out = text;
        for (const auto &[range, with] : edits) out.replace(range.first, range.second - range.first, with);
        return out;
    }
};

// The first quick fix for the one problem in `text`, its code `code`: what the text becomes, empty
// when there is no such problem or fix.
std::wstring Mended(const std::wstring &text, const wchar_t *code, std::wstring *title = nullptr) {
    Editor e(text);
    const std::vector<std::wstring> found = e.Diagnostics();
    for (const std::wstring &d : found) {
        if (Parsed(d)[L"code"].Str() != code) continue;
        const json::Value fixes = e.Fixes(d);
        if (fixes.Items().empty()) return L"";
        if (title) *title = fixes[size_t(0)][L"title"].Str();
        return e.Applied(fixes[size_t(0)]);
    }
    for (const std::wstring &d : found) std::printf("  found instead: %s\n", ToUtf8(d).c_str());
    return L"";
}

bool Reads(const std::wstring &text) {
    alc::Component c;
    std::wstring why;
    if (alc::Parse(ToUtf8(text), &c, &why)) return true;
    std::printf("  still refused: %s\n", ToUtf8(why).c_str());
    return false;
}

const std::wstring kTop = L"<meta format=\"2\" name=\"T\"/>\n";

}  // namespace

TEST(LspCompletesAttributesAndTheirValues) {
    {
        Editor e(kTop + L"<div anc|></div>\n");
        const json::Value anchor = e.Item(L"anchor");
        CHECK(anchor[L"textEdit"][L"newText"].Str() == L"anchor=\"$1\"" && anchor[L"insertTextFormat"].Num() == 2);
        CHECK(anchor[L"command"][L"command"].Str() == L"editor.action.triggerSuggest");
        CHECK(Has(e.Labels(), L"extend") && Has(e.Labels(), L"on:pointerdown"));
    }
    {
        // What is written already is not offered again; a reference is written in braces.
        Editor e(kTop + L"<div anchor=\"top\" |></div>\n");
        CHECK(!Has(e.Labels(), L"anchor") && Has(e.Labels(), L"size"));
        Editor b(kTop + L"<script lang=\"lua\">function f() end</script>\n<div>\n  <button |>x</button>\n</div>\n");
        CHECK(b.Item(L"on:click")[L"textEdit"][L"newText"].Str() == L"on:click={$1}");
    }
    {
        Editor e(kTop + L"<div anchor=\"|\"></div>\n");
        CHECK(Has(e.Labels(), L"bottom-left") && Has(e.Labels(), L"center"));
        Editor s(kTop + L"<settings>\n<shadow/>\n<backdrop/>\n</settings>\n<div extend=\"shadow |\"></div>\n");
        CHECK(Has(s.Labels(), L"backdrop") && !Has(s.Labels(), L"shadow"));
        // The ready-made groups <settings> declares, by their ids: an element in a panel takes those for any element.
        const std::wstring looks = kTop + L"<settings>\n<textstyle id=\"title\" label=\"Title\" without=\"max\">\n<number id=\"gap\" label=\"Gap\"/>\n</textstyle>\n"
                                          L"<shadow/>\n</settings>\n";
        Editor p(looks + L"<div>\n<p extend=\"|\">x</p>\n</div>\n");
        CHECK(Has(p.Labels(), L"title") && !Has(p.Labels(), L"shadow") && !Has(p.Labels(), L"backdrop"));
        // The fields one has, without those it leaves out, and the component's own in it.
        Editor f(looks + L"<div>\n<p>{Settings.title.|}</p>\n</div>\n");
        CHECK(Has(f.Labels(), L"weight") && Has(f.Labels(), L"gap") && !Has(f.Labels(), L"max"));
        Editor o(looks + L"<div>\n<p>{Settings.shadow.|}</p>\n</div>\n");
        CHECK(Has(o.Labels(), L"blur"));
    }
    {
        // A setting's attributes, and their values.
        Editor e(kTop + L"<settings>\n  <number id=\"n\" label=\"N\" default=\"1\" u|/>\n</settings>\n");
        CHECK(Has(e.Labels(), L"unit") && Has(e.Labels(), L"while") && !Has(e.Labels(), L"default"));
        Editor v(kTop + L"<settings>\n  <number id=\"n\" label=\"N\" default=\"1\" unit=\"|\"/>\n</settings>\n");
        CHECK(Has(v.Labels(), L"percent") && Has(v.Labels(), L"weight"));
        Editor p(kTop + L"<permissions>\n  <media allow=\"read |\"/>\n</permissions>\n");
        CHECK(Has(p.Labels(), L"cover") && !Has(p.Labels(), L"read"));
    }
    {
        // Described: an attribute, and the element where the reference has no row for it.
        Editor e(kTop + L"<div anch|or=\"top\"></div>\n");
        CHECK(e.Ask(L"textDocument/hover")[L"contents"][L"value"].Str().find(L"Where on the screen") != std::wstring::npos);
        Editor f(kTop + L"<feed>\n  <ti|me id=\"t\" label=\"T\"/>\n</feed>\n");
        CHECK(f.Ask(L"textDocument/hover")[L"contents"][L"value"].Str().find(L"HH:MM") != std::wstring::npos);
    }
}

TEST(LspCompletesScriptsAndShowsSignatures) {
    const std::wstring scripts = kTop + L"<script lang=\"lua\" context=\"service\">\nfunction Service.setTasks(text, caller) end\n</script>\n";
    {
        Editor e(scripts + L"<script lang=\"lua\">\nlocal t = json.|\n</script>\n");
        CHECK(Has(e.Labels(), L"decode") && Has(e.Labels(), L"encode"));
        Editor b(kTop + L"<script lang=\"lua\" context=\"service\">\non|\n</script>\n");
        CHECK(Has(b.Labels(), L"onStop") && Has(b.Labels(), L"onInstances") && Has(b.Labels(), L"onChange") && !Has(b.Labels(), L"Battery"));
        Editor i(kTop + L"<script lang=\"lua\">\non|\n</script>\n");
        CHECK(Has(i.Labels(), L"onChange") && !Has(i.Labels(), L"onStop") && Has(i.Labels(), L"Battery") && Has(i.Labels(), L"string"));
        // A script's Time is at and offset alone.
        Editor t(kTop + L"<script lang=\"lua\">\nlocal x = Time.|\n</script>\n");
        CHECK(Has(t.Labels(), L"at") && Has(t.Labels(), L"offset") && !Has(t.Labels(), L"hour"));
    }
    {
        // The background script's functions, where the markup and the interface script call them.
        Editor e(scripts + L"<div>\n  <p>{Service.|}</p>\n</div>\n");
        CHECK(Has(e.Labels(), L"setTasks") && Has(e.Labels(), L"ready"));
        Editor f(kTop + L"<div>\n  <p>{cl|}</p>\n</div>\n");
        CHECK(f.Item(L"clamp")[L"detail"].Str() == L"clamp(x, lo, hi)");
    }
    {
        Editor e(kTop + L"<div>\n  <p>{clamp(Battery.percent, |)}</p>\n</div>\n");
        const json::Value help = e.Ask(L"textDocument/signatureHelp");
        CHECK(help[L"signatures"][size_t(0)][L"label"].Str() == L"clamp(x, lo, hi)" && help[L"activeParameter"].Num() == 1);
        Editor s(kTop + L"<script lang=\"lua\" context=\"service\">\nevery(5, function() print(\"a, b\", |) end)\n</script>\n");
        const json::Value inner = s.Ask(L"textDocument/signatureHelp");
        CHECK(inner[L"signatures"][size_t(0)][L"label"].Str() == L"print(...)" && inner[L"activeParameter"].Num() == 0);
        Editor c(scripts + L"<script lang=\"lua\">\nService.setTasks(\"[]\", |)\n</script>\n");
        CHECK(c.Ask(L"textDocument/signatureHelp")[L"signatures"][size_t(0)][L"label"].Str() == L"Service.setTasks(text, caller)");
        Editor m(kTop + L"<div>\n  <p>{Media.seek(|)}</p>\n</div>\n");
        CHECK(m.Ask(L"textDocument/signatureHelp")[L"signatures"][size_t(0)][L"label"].Str() == L"Media.seek(value)");
        // Writing a function calls nothing.
        Editor w(kTop + L"<script lang=\"lua\">\nfunction turn(a, |\n</script>\n");
        CHECK(w.Ask(L"textDocument/signatureHelp").IsNull());
        // And a function a script writes is where definition goes.
        Editor d(scripts + L"<div>\n  <button on:click={Service.set|Tasks(\"x\")}>x</button>\n</div>\n");
        CHECK(d.Ask(L"textDocument/definition")[L"range"][L"start"][L"line"].Num() == 2);
    }
}

TEST(LspQuickFixesMendWhatTheReadersSay) {
    std::wstring title;
    // A permission not declared: added to <permissions>, made if there is none.
    std::wstring fixed = Mended(kTop + L"<div>\n  <img src={Media.cover}/>\n</div>\n", L"permission", &title);
    CHECK(title == L"Add cover to <media allow>" && Reads(fixed));
    fixed = Mended(kTop + L"<permissions>\n  <media allow=\"read\" description=\"Shows what plays\"/>\n</permissions>\n<div>\n  <img src={Media.cover}/>\n</div>\n",
                   L"permission");
    CHECK(fixed.find(L"allow=\"read cover\"") != std::wstring::npos && Reads(fixed));
    // An attribute the element does not take: the one meant, a letter off, or taken out.
    fixed = Mended(kTop + L"<div anchr=\"top\">x</div>\n", L"unknown-attribute", &title);
    CHECK(title == L"Change to anchor" && fixed.find(L"anchor=\"top\"") != std::wstring::npos && Reads(fixed));
    fixed = Mended(kTop + L"<div>\n  <p fade=\"1\">x</p>\n</div>\n", L"unknown-attribute", &title);
    CHECK(title == L"Remove fade" && fixed.find(L"<p>x</p>") != std::wstring::npos && Reads(fixed));
    fixed = Mended(kTop + L"<settings>\n  <shadow blurr=\"0.1\"/>\n</settings>\n<div extend=\"shadow\">x</div>\n", L"unknown-attribute", &title);
    CHECK(title == L"Change to blur" && Reads(fixed));
    // A bare &, a value not in quotes, a name written otherwise now.
    CHECK(Reads(Mended(kTop + L"<div>\n  <p>salt & pepper</p>\n</div>\n", L"bare-ampersand")));
    CHECK(Reads(Mended(kTop + L"<div anchor=top>x</div>\n", L"unquoted")));
    fixed = Mended(kTop + L"<script lang=\"lua\">function f() end</script>\n<div>\n  <button on:press={f()}>x</button>\n</div>\n", L"renamed", &title);
    CHECK(title == L"Change to on:click" && Reads(fixed));
    // No <meta>, or no format in it.
    CHECK(Reads(Mended(L"<div>x</div>\n", L"no-meta")));
    CHECK(Reads(Mended(L"<meta name=\"T\"/>\n<div>x</div>\n", L"meta-format")));
}

// --- every mistake at once, names across files, formatting ---------------------------------------

namespace {

// The errors a check of `folder` finds, each as "file:line: message".
std::vector<std::wstring> Errors(const fs::path &folder, checker::Result *result = nullptr) {
    const checker::Result r = checker::Check(folder);
    std::vector<std::wstring> out;
    for (const checker::Diagnostic &d : r.report.items())
        if (d.severity == checker::Severity::Error) out.push_back(d.file + L":" + std::to_wstring(d.line) + L": " + d.message);
    if (result) *result = r;
    return out;
}

// Whether `found` is `expected`, saying what was found when it is not.
bool SaysJust(const std::vector<std::wstring> &found, const std::vector<std::wstring> &expected) {
    if (found == expected) return true;
    for (const std::wstring &e : found) std::printf("  said: %s\n", ToUtf8(e).c_str());
    return false;
}

// `text` with a list of text edits made.
std::wstring Edited(std::wstring text, const json::Value &edits) {
    std::vector<std::pair<std::pair<size_t, size_t>, std::wstring>> list;
    for (const json::Value &e : edits.Items()) {
        const json::Value &r = e[L"range"];
        list.push_back({{OffsetOf(text, {(int)r[L"start"][L"line"].Num(), (int)r[L"start"][L"character"].Num()}),
                         OffsetOf(text, {(int)r[L"end"][L"line"].Num(), (int)r[L"end"][L"character"].Num()})},
                        e[L"newText"].Str()});
    }
    std::sort(list.begin(), list.end(), [](const auto &a, const auto &b) { return a.first.first > b.first.first; });
    for (const auto &[range, with] : list) text.replace(range.first, range.second - range.first, with);
    return text;
}

// The files a workspace edit changes, by name, with its edits made; component.alc as the editor holds it.
std::map<std::wstring, std::wstring> Renamed(const Editor &e, const json::Value &edit) {
    std::map<std::wstring, std::wstring> out;
    for (const auto &[uri, list] : edit[L"changes"].Members()) {
        const fs::path path = PathOf(uri);
        const std::wstring name = path.lexically_relative(e.folder.root).generic_wstring();
        out[name] = Edited(name == L"component.alc" ? e.text : FromUtf8(ReadBytes(path)), list);
    }
    return out;
}

size_t Count(const std::wstring &text, const std::wstring &part) {
    size_t n = 0;
    for (size_t at = text.find(part); at != std::wstring::npos; at = text.find(part, at + 1)) ++n;
    return n;
}

}  // namespace

TEST(LspChecksSayEveryMistakeAtOnce) {
    {
        // Each where it is, in the order of the lines, whatever order the reader came to them in.
        Folder f;
        f.File(L"component.alc", ToUtf8(kTop + L"<settings>\n"
                                               L"  <color id=\"ink\" label=\"Ink\" default=\"#FFFFFF\" colour=\"x\"/>\n"
                                               L"  <toggle id=\"seconds\" label=\"Seconds\" default=\"false\"/>\n"
                                               L"</settings>\n"
                                               L"<div anchor=\"top-left\" style:color={Settings.ink}>\n"
                                               L"  <p colr=\"red\">{Time.text}</p>\n"
                                               L"  {#if Settings.secondz}\n"
                                               L"    <p>{Time.second} & more</p>\n"
                                               L"  {/if}\n"
                                               L"  <p>{Time.dat(}</p>\n"
                                               L"  <img src=logo.png/>\n"
                                               L"</div>\n"
                                               L"<style>\n"
                                               L"  .a { align-items: baselin; }\n"
                                               L"  .b { opacity: 1; }\n"
                                               L"</style>\n"));
        CHECK(SaysJust(Errors(f.root), {L"component.alc:3: <color> has no attribute colour", L"component.alc:7: <p> has no attribute colr",
                                        L"component.alc:8: there is no setting secondz", L"component.alc:9: a bare '&' (write &amp;)",
                                        L"component.alc:11: {Time.dat(}: at character 10: an expression is missing",
                                        L"component.alc:12: an attribute value is quoted or in {braces}",
                                        L"component.alc:15: align-items: this alignment is not one CSS gives here"}));
    }
    {
        // What only echoes a mistake set aside is not said again: a setting whose id is refused is not
        // also missing where it is read, nor a permission refused also undeclared where it is used. A
        // file imported is read on too, in its own lines.
        Folder f;
        f.File(L"component.alc", ToUtf8(kTop + L"<settings>\n  <toggle id=\"Seconds\" label=\"Seconds\" default=\"false\"/>\n</settings>\n"
                                               L"<permissions>\n  <media allow=\"cover\"/>\n</permissions>\n<import file=\"more.alc\"/>\n"
                                               L"<div anchor=\"top-left\">\n  {#if Settings.Seconds}\n    <p>{Time.second}</p>\n  {/if}\n"
                                               L"  <img src={Media.cover}/>\n  <p>{Feed.city}</p>\n</div>\n"));
        f.File(L"more.alc", "<feed>\n  <text id=\"city\" label=\"City\" placeholder=\"x\" colour=\"y\"/>\n</feed>\n");
        CHECK(SaysJust(Errors(f.root), {L"component.alc:3: a setting needs an id of lowercase letters, digits and _: seconds rather than Seconds",
                                        L"component.alc:6: <media> needs a description of at most 200 characters saying what it is for",
                                        L"more.alc:2: <text> has no attribute placeholder", L"more.alc:2: <text> has no attribute colour"}));
    }
    {
        // Once the rest reads, what the checks after the reading find is said as well.
        Folder f;
        f.File(L"component.alc", "<meta format=\"2\" name=\"T\" preview=\"assets/none.png\"/>\n<div anchor=\"top-left\">\n  <p fade=\"1\">x</p>\n</div>\n");
        CHECK(SaysJust(Errors(f.root), {L"component.alc:3: <p> has no attribute fade",
                                        L"component.alc:0: <meta preview=\"assets/none.png\"> names an image that is not there"}));
    }
    {
        // Twenty at most.
        std::wstring many = kTop + L"<div anchor=\"top-left\">\n";
        for (int i = 0; i < 25; ++i) many += L"  <p fade=\"1\">x</p>\n";
        Folder f;
        f.File(L"component.alc", ToUtf8(many + L"</div>\n"));
        CHECK(Errors(f.root).size() == 20);
    }
    {
        // A component that reads is checked as before: nothing set aside, what it is said.
        Folder f;
        f.File(L"component.alc", ToUtf8(kTop + L"<div anchor=\"top-left\">\n  <p>{Time.text}</p>\n</div>\n"));
        checker::Result r;
        CHECK(Errors(f.root, &r).empty() && r.summary.find(L"format 2 component") == 0);
    }
}

TEST(LspFindsAndRenamesWhatAComponentDeclares) {
    const std::wstring component = kTop + L"<settings>\n"
                                          L"  <group id=\"date\" label=\"Date\">\n"
                                          L"    <color id=\"color\" label=\"Colour\" default=\"#FFFFFF\"/>\n"
                                          L"  </group>\n"
                                          L"  <group id=\"time\" label=\"Time\">\n"
                                          L"    <color id=\"color\" label=\"Colour\" default=\"#FFFFFF\"/>\n"
                                          L"  </group>\n"
                                          L"  <properties>\n"
                                          L"    <shadow id=\"near\" label=\"Near\" blur=\"0.04\" opacity=\"0.5\"/><backdrop id=\"plate\"/>\n"
                                          L"  </properties>\n"
                                          L"</settings>\n"
                                          L"<import file=\"feed.alc\"/>\n"
                                          L"<store>\n  <number id=\"left\" default=\"0\"/>\n</store>\n"
                                          L"<div anchor=\"top-left\" extend=\"near\" extend:plate={true} style:color={Settings.date.color}>\n"
                                          L"  <p style=\"color: {Settings.date.color}\">{Settings.time.color} {Feed.city} Settings.date.color</p>\n"
                                          L"  <p>{Store.left}</p>\n"
                                          L"</div>\n"
                                          L"<script lang=\"lua\">\n"
                                          L"-- Settings.date.color, in a comment\n"
                                          L"function shade() return Settings.date.color, \"Settings.date.color\" end\n"
                                          L"</script>\n"
                                          L"<script lang=\"lua\" context=\"service\">\n"
                                          L"Store.left = 1\n"
                                          L"</script>\n";
    Editor e(component);
    e.folder.File(L"feed.alc", "<feed>\n  <text id=\"city\" label=\"City\"/>\n</feed>\n");
    std::error_code ec;
    fs::create_directories(e.folder.root / L"lib", ec);
    e.folder.File(L"lib\\util.lua", "return { left = function() return Store.left end }\n");
    const std::wstring withDeclaration = L",\"context\":{\"includeDeclaration\":true}";
    auto places = [&](size_t at) {
        e.at = at;
        const json::Value found = e.Ask(L"textDocument/references", withDeclaration);
        std::vector<std::wstring> out;
        for (const json::Value &l : found.Items())
            out.push_back(PathOf(l[L"uri"].Str()).filename().wstring() + L":" + std::to_wstring((int)l[L"range"][L"start"][L"line"].Num()));
        return out;
    };
    auto rename = [&](size_t at, const std::wstring &to) {
        e.at = at;
        return e.Answer(L"textDocument/rename", L",\"newName\":" + Editor::JsonString(to));
    };
    // A setting: its declaration and where expressions and the interface script read it; not another
    // group's setting of the same id, nor text, a comment or a string.
    const size_t color = e.text.find(L"{Settings.date.color}") + 15;
    CHECK(SaysJust(places(color), {L"component.alc:3", L"component.alc:16", L"component.alc:17", L"component.alc:22"}));
    const json::Value prepared = e.Ask(L"textDocument/prepareRename");
    CHECK(prepared[L"placeholder"].Str() == L"color" && prepared[L"range"][L"start"][L"line"].Num() == 16);
    auto files = Renamed(e, rename(color, L"ink")[L"result"]);
    const std::wstring &inked = files[L"component.alc"];
    CHECK(files.size() == 1 && Count(inked, L"Settings.date.ink") == 3 && Count(inked, L"id=\"ink\"") == 1 && Count(inked, L"id=\"color\"") == 1);
    CHECK(Count(inked, L"{Settings.time.color}") == 1 && Count(inked, L"Settings.date.color") == 3);
    // A group: its id, and the part of every path that names it.
    files = Renamed(e, rename(e.text.find(L"Settings.date.color}") + 10, L"day")[L"result"]);
    CHECK(Count(files[L"component.alc"], L"Settings.day.color") == 3 && Count(files[L"component.alc"], L"<group id=\"day\"") == 1);
    // A ready-made group, which a panel's extend names.
    const size_t shadow = e.text.find(L"extend=\"near\"") + 9;
    CHECK(SaysJust(places(shadow), {L"component.alc:9", L"component.alc:16"}));
    files = Renamed(e, rename(shadow, L"close")[L"result"]);
    CHECK(Count(files[L"component.alc"], L"near") == 0 && Count(files[L"component.alc"], L"close") == 2);
    const size_t plate = e.text.find(L"extend:plate") + 8;
    CHECK(SaysJust(places(plate), {L"component.alc:9", L"component.alc:16"}));
    CHECK(Count(Renamed(e, rename(plate, L"card")[L"result"])[L"component.alc"], L"extend:card={true}") == 1);
    // A Feed module declared in a file imported, and a Store key the scripts and lib\ read.
    const size_t city = e.text.find(L"{Feed.city}") + 7;
    CHECK(SaysJust(places(city), {L"feed.alc:1", L"component.alc:17"}));
    files = Renamed(e, rename(city, L"town")[L"result"]);
    CHECK(files.size() == 2 && Count(files[L"feed.alc"], L"id=\"town\"") == 1 && Count(files[L"component.alc"], L"{Feed.town}") == 1);
    const size_t left = e.text.find(L"{Store.left}") + 8;
    CHECK(SaysJust(places(left), {L"component.alc:14", L"component.alc:18", L"component.alc:25", L"util.lua:0"}));
    // From the declaration itself too.
    CHECK(places(e.text.find(L"id=\"left\"") + 5).size() == 4);
    // Not to an id that is not one, nor to one declared beside it; and nothing else is renamed.
    CHECK(rename(color, L"Ink")[L"error"][L"message"].Str().find(L"lowercase") != std::wstring::npos);
    CHECK(rename(e.text.find(L"Settings.date.color}") + 10, L"time")[L"error"][L"message"].Str() == L"Settings.time is declared already");
    e.at = e.text.find(L"top-left") + 2;
    CHECK(e.Ask(L"textDocument/prepareRename").IsNull() && e.Ask(L"textDocument/references", withDeclaration).IsNull());
}

TEST(LspFormatsTheMarkupAndLeavesTheRestAsWritten) {
    const std::wstring messy = L"<meta format=\"2\" name=\"T\"/>\n"
                               L"<settings>\n"
                               L"<toggle id=\"seconds\" label=\"Seconds\" default=\"false\"/>\n"
                               L"    <color id=\"ink\" label=\"Ink\"\n"
                               L"  default=\"#FFFFFF\"/>\n"
                               L"</settings>\n"
                               L"<div anchor=\"top-left\" class=\"t\">\n"
                               L"<p>\n"
                               L"{#if Settings.seconds}\n"
                               L"<span>{Time.second}</span>\n"
                               L"{:else}\n"
                               L"<span>no</span>\n"
                               L"{/if}\n"
                               L"</p>\n"
                               L"      <!-- a comment\n"
                               L"   kept as written -->\n"
                               L"<p class=\"t\n"
                               L"   u\">x</p>\n"
                               L"        text\n"
                               L"</div>\n"
                               L"<script lang=\"lua\">\n"
                               L"local s = [[\n"
                               L"  keep\n"
                               L"]]\n"
                               L"    function f() end\n"
                               L"</script>\n"
                               L"<style>\n"
                               L"    .t { opacity: 1; }\n"
                               L"</style>\n";
    const std::wstring tidy = L"<meta format=\"2\" name=\"T\"/>\n"
                              L"<settings>\n"
                              L"  <toggle id=\"seconds\" label=\"Seconds\" default=\"false\"/>\n"
                              L"  <color id=\"ink\" label=\"Ink\"\n"
                              L"    default=\"#FFFFFF\"/>\n"
                              L"</settings>\n"
                              L"<div anchor=\"top-left\" class=\"t\">\n"
                              L"  <p>\n"
                              L"    {#if Settings.seconds}\n"
                              L"      <span>{Time.second}</span>\n"
                              L"    {:else}\n"
                              L"      <span>no</span>\n"
                              L"    {/if}\n"
                              L"  </p>\n"
                              L"  <!-- a comment\n"
                              L"   kept as written -->\n"
                              L"  <p class=\"t\n"
                              L"   u\">x</p>\n"
                              L"  text\n"
                              L"</div>\n"
                              L"<script lang=\"lua\">\n"
                              L"local s = [[\n"
                              L"  keep\n"
                              L"]]\n"
                              L"    function f() end\n"
                              L"</script>\n"
                              L"<style>\n"
                              L"    .t { opacity: 1; }\n"
                              L"</style>\n";
    const std::wstring spaces = L",\"options\":{\"tabSize\":2,\"insertSpaces\":true}";
    Editor e(messy);
    const std::wstring formatted = Edited(e.text, e.Ask(L"textDocument/formatting", spaces));
    if (formatted != tidy) std::printf("  formatted:\n%s\n", ToUtf8(formatted).c_str());
    CHECK(formatted == tidy);
    // Formatted again, nothing changes; with tabs, each step is one.
    Editor again(tidy);
    CHECK(again.Ask(L"textDocument/formatting", spaces).Items().empty());
    const std::wstring tabbed = Edited(again.text, again.Ask(L"textDocument/formatting", L",\"options\":{\"tabSize\":4,\"insertSpaces\":false}"));
    CHECK(tabbed.find(L"\n\t<p>\n\t\t{#if Settings.seconds}\n\t\t\t<span>") != std::wstring::npos);
    // Nothing where white space is kept as written, or an element is left open.
    Editor pre(messy + L"<style>\n  .u { white-space: pre-line; }\n</style>\n");
    CHECK(pre.Ask(L"textDocument/formatting", spaces).Items().empty());
    Editor open(L"<meta format=\"2\" name=\"T\"/>\n<div anchor=\"top-left\">\n<p>\n</div>\n");
    CHECK(open.Ask(L"textDocument/formatting", spaces).Items().empty());
}

TEST(LspMarksWhatAProblemIsAboutInEveryFile) {
    Editor e(kTop + L"<settings>\n"
                    L"  <color id=\"ink\" lable=\"Ink\" default=\"#FFFFFF\"/>\n"
                    L"</settings>\n"
                    L"<import file=\"feed.alc\"/>\n"
                    L"<div anchor=\"top-left\">\n"
                    L"  <p class=\"a\" clas=\"b\">{Feed.city}</p>\n"
                    L"  <button on:click={Media.toggle()}>Play</button>\n"
                    L"</div>\n");
    const std::wstring feed = L"<feed>\n  <text id=\"city\" label=\"City\" maxx=\"40\"/>\n</feed>\n";
    e.folder.File(L"feed.alc", ToUtf8(feed));
    // What each problem published marks of its file's text, by its message.
    struct Note {
        std::wstring uri;
        std::map<std::wstring, std::wstring> marks;
    };
    auto notes = [](const std::vector<std::wstring> &published, const std::wstring &text) {
        std::vector<Note> out;
        for (const std::wstring &m : published) {
            const json::Value note = Parsed(m);
            Note n{note[L"params"][L"uri"].Str(), {}};
            for (const json::Value &d : note[L"params"][L"diagnostics"].Items()) {
                const json::Value &r = d[L"range"];
                const size_t from = OffsetOf(text, {(int)r[L"start"][L"line"].Num(), (int)r[L"start"][L"character"].Num()});
                const size_t to = OffsetOf(text, {(int)r[L"end"][L"line"].Num(), (int)r[L"end"][L"character"].Num()});
                n.marks[d[L"message"].Str()] = text.substr(from, to - from);
            }
            out.push_back(n);
        }
        return out;
    };
    const std::vector<std::wstring> first = e.service.RunDue(100);
    const std::wstring feedUri = UriOf(e.folder.root / L"feed.alc");
    std::map<std::wstring, std::wstring> inComponent, inFeed;
    for (const Note &n : notes(first, e.text))
        if (n.uri == e.uri) inComponent = n.marks;
    for (const Note &n : notes(first, feed))
        if (n.uri == feedUri) inFeed = n.marks;
    // An attribute the element has not got marks the attribute, not the tag; a call without its
    // permission marks the call; a problem the declarations' reader places at the start of a line marks
    // what is written there, not its indentation.
    CHECK(inComponent[L"<color> has no attribute lable"] == L"lable");
    CHECK(inComponent[L"<p> has no attribute clas"] == L"clas");
    CHECK(inComponent[L"Media.toggle is not declared: add toggle to <media allow>"] == L"Media.toggle");
    CHECK(!inComponent.count(L"the setting ink needs a label") || inComponent[L"the setting ink needs a label"] == L"<color");
    CHECK(inFeed[L"<text> has no attribute maxx"] == L"maxx");
    // Opened in the editor under its own name for the file (d%3A where the server wrote D:), the
    // imported file keeps its problem: the old name is emptied before the new one is published, as an
    // editor that takes both for the same file would otherwise empty what it was just given.
    std::wstring editorUri = feedUri;
    if (editorUri.size() > 9 && editorUri[9] == L':') editorUri = editorUri.substr(0, 8) + (wchar_t)towlower(editorUri[8]) + L"%3A" + editorUri.substr(10);
    CHECK(editorUri != feedUri && PathOf(editorUri) == PathOf(feedUri));
    json::Writer open;
    open.BeginObject().Member(L"jsonrpc", L"2.0").Member(L"method", L"textDocument/didOpen").Key(L"params").BeginObject();
    open.Key(L"textDocument").BeginObject().Member(L"uri", editorUri).Member(L"languageId", L"alc").Member(L"version", 1).Member(L"text", feed);
    open.EndObject().EndObject().EndObject();
    e.service.Handle(Parsed(open.text()), 200);
    const std::vector<Note> again = notes(e.service.RunDue(200), feed);
    size_t emptied = again.size(), published = again.size();
    for (size_t i = 0; i < again.size(); ++i) {
        if (again[i].uri == feedUri && again[i].marks.empty()) emptied = i;
        if (again[i].uri == editorUri && again[i].marks.count(L"<text> has no attribute maxx")) published = i;
    }
    CHECK(emptied < published && published < again.size());
}

// What is accepted and then not shown (slips.h) is underlined as a warning, at its expression, and offers
// none of the fixes for what is refused.
TEST(LspWarnsOfWhatIsNotShown) {
    Editor e(kTop + L"<settings>\n"
                    L"  <number id=\"size\" label=\"Size\" default=\"0.5\"/>\n"
                    L"  <font id=\"font\" label=\"Font\" default=\"\"/>\n"
                    L"</settings>\n"
                    L"<div anchor=\"top-left\">\n"
                    L"  <p style=\"font-size: {Settings.size}\">{Time.txt}</p>\n"
                    L"  <p style=\"font-family: {Settings.font}\">x</p>\n"
                    L"  <p style=\"width: {Battery.percent}%\">x</p>\n"
                    L"</div>\n");
    std::vector<std::wstring> marks;
    for (const std::wstring &m : e.service.RunDue(100)) {
        const json::Value note = Parsed(m);
        for (const json::Value &d : note[L"params"][L"diagnostics"].Items()) {
            if (d[L"severity"].Num() == 3) continue;  // a note
            CHECK(d[L"severity"].Num() == 2 && d[L"code"].Str().empty());
            const json::Value &r = d[L"range"];
            const size_t from = OffsetOf(e.text, {(int)r[L"start"][L"line"].Num(), (int)r[L"start"][L"character"].Num()});
            marks.push_back(e.text.substr(from, 8));
        }
    }
    CHECK(SaysJust(marks, {L"<number ", L"{Setting", L"{Time.tx", L"{Setting", L"{Battery"}));
}
