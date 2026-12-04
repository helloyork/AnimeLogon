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
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/css.h"
#include "animelogon/text.h"
#include "json.h"
#include "lspdocs.h"
#include "lspservice.h"
#include "lspsource.h"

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
    CHECK(first[L"range"][L"start"][L"line"].Num() == 5 && first[L"range"][L"start"][L"character"].Num() == 2);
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
