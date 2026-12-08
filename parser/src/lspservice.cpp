#include "lspservice.h"

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <functional>
#include <iterator>

#include "animelogon/alc.h"
#include "animelogon/css.h"
#include "animelogon/luascan.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "checker.h"
#include "lspsource.h"
#include "project.h"
#include "slips.h"
#include "vocabulary.h"

namespace fs = std::filesystem;

namespace animelogon::lsp {

namespace {

// The protocol's numbers for kinds of completion item, of symbol, and of diagnostic severity.
enum ItemKind { kMethod = 2, kFunction = 3, kField = 5, kVariable = 6, kClass = 7, kModule = 9, kProperty = 10, kValue = 12,
                kKeyword = 14, kFile = 17, kEnumMember = 20, kStruct = 22, kEvent = 23 };
enum SymbolKind { kSymFile = 1, kSymModule = 2, kSymNamespace = 3, kSymClass = 5, kSymProperty = 7, kSymField = 8,
                  kSymFunction = 12, kSymVariable = 13, kSymObject = 19, kSymKey = 20, kSymStruct = 23, kSymEvent = 24 };
constexpr int kInvalidParams = -32602, kMethodNotFound = -32601, kNotInitialized = -32002, kRequestFailed = -32803;

std::wstring Quote(const std::wstring &s) {
    json::Writer w;
    w.String(s);
    return w.text();
}

std::wstring IdText(const json::Value &id) {
    if (id.IsNumber()) return std::to_wstring((long long)id.Num());
    if (id.IsString()) return Quote(id.Str());
    return L"null";
}

std::wstring Result(const json::Value &id, const std::wstring &result) {
    return L"{\"jsonrpc\":\"2.0\",\"id\":" + IdText(id) + L",\"result\":" + result + L"}";
}

std::wstring Error(const json::Value &id, int code, const std::wstring &message) {
    return L"{\"jsonrpc\":\"2.0\",\"id\":" + IdText(id) + L",\"error\":{\"code\":" + std::to_wstring(code) + L",\"message\":" + Quote(message) +
           L"}}";
}

std::wstring PositionJson(Position p) { return Format(L"{\"line\":%d,\"character\":%d}", p.line, p.character); }

std::wstring RangeJson(const std::wstring &text, size_t start, size_t end) {
    return L"{\"start\":" + PositionJson(PositionOf(text, start)) + L",\"end\":" + PositionJson(PositionOf(text, end)) + L"}";
}

bool Same(const fs::path &a, const fs::path &b) { return _wcsicmp(a.lexically_normal().c_str(), b.lexically_normal().c_str()) == 0; }

// `file`'s name in `root`, with '/', or empty when it is not in it.
std::wstring Inside(const fs::path &root, const fs::path &file) {
    const std::wstring rel = file.lexically_normal().lexically_relative(root.lexically_normal()).generic_wstring();
    if (rel.empty() || rel == L"." || rel.rfind(L"..", 0) == 0) return L"";
    return rel;
}

const wchar_t *MainFile(::alc::ProjectKind kind) {
    switch (kind) {
        case ::alc::ProjectKind::Component: return L"component.alc";
        case ::alc::ProjectKind::Theme: return L"theme.xml";
        case ::alc::ProjectKind::Plugin: return L"plugin.xml";
        default: return L"";
    }
}

// The extent a diagnostic marks before what it says is looked at: the word (or the tag) at its column,
// or the line's text without its indentation when it has no column. A column in the indentation (the
// declarations' reader places a problem with an element at the start of its line) is the first thing
// written on the line.
std::pair<size_t, size_t> DiagnosticExtent(const std::wstring &text, int line, int column) {
    if (line <= 0) return {0, 0};
    const size_t lineStart = OffsetOf(text, {line - 1, 0});
    size_t lineEnd = text.find(L'\n', lineStart);
    if (lineEnd == std::wstring::npos) lineEnd = text.size();
    if (lineEnd > lineStart && text[lineEnd - 1] == L'\r') --lineEnd;
    size_t written = lineStart;
    while (written < lineEnd && (text[written] == L' ' || text[written] == L'\t')) ++written;
    if (column <= 0) return {written, std::max(written, lineEnd)};
    const size_t s = std::max(std::min(lineStart + (size_t)column - 1, lineEnd), written);
    size_t e = s;
    if (e < lineEnd && text[e] == L'<') ++e;
    if (e < lineEnd && text[e] == L'/') ++e;
    while (e < lineEnd && (iswalnum(text[e]) || text[e] == L'_' || text[e] == L'-' || text[e] == L':' || text[e] == L'.')) ++e;
    if (e == s) e = std::min(s + 1, lineEnd);
    return {s, e};
}

int SeverityNumber(checker::Severity s) {
    switch (s) {
        case checker::Severity::Error: return 1;
        case checker::Severity::Warning: return 2;
        default: return 3;
    }
}

// One completion item. `edit` replaces [from, to) of `text` with `insert` (the label when empty).
struct Item {
    std::wstring label;
    int kind = kKeyword;
    std::wstring detail, documentation, insert;
    std::wstring sort;       // sorts before those without
    bool snippet = false;    // `insert` is a snippet: $1 is where the cursor goes
    bool retrigger = false;  // completion is asked again once it is in (an attribute's value next)
};

std::wstring Items(const std::wstring &text, size_t from, size_t to, const std::vector<Item> &items) {
    json::Writer w;
    w.BeginObject().Member(L"isIncomplete", false).Key(L"items").BeginArray();
    std::set<std::wstring> seen;
    for (const Item &i : items) {
        if (!seen.insert(i.label).second) continue;
        w.BeginObject().Member(L"label", i.label).Member(L"kind", i.kind);
        if (!i.detail.empty()) w.Member(L"detail", i.detail);
        if (!i.documentation.empty()) w.Key(L"documentation").BeginObject().Member(L"kind", L"markdown").Member(L"value", i.documentation).EndObject();
        if (!i.sort.empty()) w.Member(L"sortText", i.sort + i.label);
        const Position a = PositionOf(text, from), b = PositionOf(text, to);
        w.Key(L"textEdit").BeginObject().Key(L"range").BeginObject();
        w.Key(L"start").BeginObject().Member(L"line", a.line).Member(L"character", a.character).EndObject();
        w.Key(L"end").BeginObject().Member(L"line", b.line).Member(L"character", b.character).EndObject();
        w.EndObject().Member(L"newText", i.insert.empty() ? i.label : i.insert).EndObject();
        if (i.snippet) w.Member(L"insertTextFormat", 2);
        if (i.retrigger) w.Key(L"command").BeginObject().Member(L"title", L"").Member(L"command", L"editor.action.triggerSuggest").EndObject();
        w.EndObject();
    }
    w.EndArray().EndObject();
    return w.text();
}

std::wstring HoverJson(const std::wstring &text, size_t from, size_t to, const std::wstring &markdown) {
    if (markdown.empty()) return L"null";
    json::Writer w;
    w.BeginObject().Key(L"contents").BeginObject().Member(L"kind", L"markdown").Member(L"value", markdown).EndObject();
    w.EndObject();
    std::wstring s = w.text();
    s.insert(s.size() - 1, L",\"range\":" + RangeJson(text, from, to));
    return s;
}

std::wstring ElementMarkdown(const ElementDoc &e) {
    std::wstring md = L"`" + e.written + L"`\n\n" + Plain(e.summary);
    if (!e.detail.empty()) md += L"\n\n" + Plain(e.detail);
    return md;
}

std::wstring CssMarkdown(const std::wstring &name, const CssDoc &c) {
    std::wstring md = L"`" + name + L"` · inherited: " + (c.inherited ? L"yes" : L"no") + L" · eases: " + (c.eases ? L"yes" : L"no");
    if (!c.notes.empty()) md += L"\n\n" + Plain(c.notes);
    return md;
}

// The words of a table's attributes column that name attributes: `min`, `max`, `step`...
std::vector<std::wstring> NamedAttributes(const std::wstring &cell) {
    std::vector<std::wstring> out;
    for (size_t i = cell.find(L'`'); i != std::wstring::npos;) {
        const size_t close = cell.find(L'`', i + 1);
        if (close == std::wstring::npos) break;
        const std::wstring q = cell.substr(i + 1, close - i - 1);
        if (!q.empty() && std::all_of(q.begin(), q.end(), [](wchar_t c) { return (c >= L'a' && c <= L'z') || c == L'-'; })) out.push_back(q);
        i = cell.find(L'`', close + 1);
    }
    return out;
}

std::wstring MethodMarkdown(const std::wstring &method) {
    const int args = alc::MethodArgs(method);
    std::wstring md = L"`" + method + (args ? L"(value)" : L"()") + L"`";
    const auto component = std::make_shared<alc::Component>();
    std::wstring declare;
    alc::MayCall(*component, method, &declare);
    if (component->permissions.Needs(method)) md += L"\n\n" + declare;
    return md;
}

const Declared *FindDeclared(const std::vector<Declared> &all, const std::wstring &path) {
    for (const Declared &d : all)
        if (d.path == path) return &d;
    return nullptr;
}

std::wstring Join(const std::vector<std::wstring> &parts, const std::wstring &by) {
    std::wstring s;
    for (size_t i = 0; i < parts.size(); ++i) s += (i ? by : L"") + parts[i];
    return s;
}

std::wstring DeclaredMarkdown(const Declared &d) {
    std::wstring md = L"`" + d.path + L"`: `<" + d.kind + L">`";
    if (!d.label.empty()) md += L" \"" + d.label + L"\"";
    const std::wstring def = d.element ? d.element->Get(L"default") : L"";
    if (!def.empty()) md += L"\n\ndefault: `" + def + L"`";
    return md;
}

// An attribute as written with `value`: name="value", or name={...} for a reference.
std::wstring WrittenAs(const AttributeWord &a, const std::wstring &value) {
    return a.name + (value.size() > 1 && value[0] == L'{' ? L"=" + value : L"=\"" + value + L"\"");
}

std::wstring AttributeMarkdown(const ElementWord &e, const AttributeWord &a) {
    std::wstring md = L"`" + a.name + L"` of `<" + e.name + L">`" + (a.required ? L" · required" : L"") + L"\n\n" + a.about;
    if (!a.values.empty()) {
        std::vector<std::wstring> v;
        for (const std::wstring &x : a.values) v.push_back(L"`" + x + L"`");
        md += std::wstring(a.several ? L"\n\nAny of, apart by spaces: " : L"\n\nOne of: ") + Join(v, L" ");
    }
    return md + L"\n\nFor example: `" + WrittenAs(a, a.example) + L"`";
}

// A completion item's detail for an attribute: the first of its values, or that it is required.
std::wstring ValuesDetail(const AttributeWord &a) {
    if (a.values.empty()) return a.required ? L"required" : L"";
    std::vector<std::wstring> first(a.values.begin(), a.values.begin() + std::min<size_t>(a.values.size(), 6));
    return Join(first, L" | ") + (a.values.size() > first.size() ? L" | …" : L"");
}

std::wstring ElementWordMarkdown(const ElementWord &e) { return L"`<" + e.name + L">`\n\n" + e.about; }

std::wstring LuaMarkdown(const LuaWord &w) {
    return L"`" + (w.signature.empty() ? w.name : w.signature) + L"`" + (w.lua ? L" · Lua" : L"") + L"\n\n" + w.about;
}

std::wstring FunctionMarkdown(const FunctionWord &f) { return L"`" + f.signature + L"`\n\n" + f.about; }

// What kind of item a Lua name is: a function, a table of them, or a value.
int LuaKind(const LuaWord &w) {
    if (!w.signature.empty()) return w.name.find(L'.') == std::wstring::npos ? kFunction : kMethod;
    return w.name.find(L'.') == std::wstring::npos ? kModule : kValue;
}

// A diagnostic's code, and what its quick fix needs, read from the readers' own words (alc.cpp,
// checker.cpp); the tests hold each of these to what the readers say.
struct Code {
    std::wstring code;
    std::vector<std::wstring> data;
};

Code Classify(const std::wstring &m) {
    constexpr size_t npos = std::wstring::npos;
    size_t at = 0;
    // "Media.cover is not declared: add cover to <media allow>"
    if ((at = m.find(L" is not declared: add ")) != npos) {
        const size_t word = at + 22, to = m.find(L" to <", word), end = to == npos ? npos : m.find(L" allow>", to);
        if (end != npos) return {L"permission", {m.substr(word, to - word), m.substr(to + 5, end - to - 5)}};
    }
    // "<span> has no attribute fade", "<shadow> has no attribute blurr: it takes id, label, ..."
    if (m.rfind(L"<", 0) == 0 && (at = m.find(L"> has no attribute ")) != npos) {
        const size_t name = at + 19;
        size_t end = name;
        while (end < m.size() && m[end] != L':' && m[end] != L' ') ++end;
        return {L"unknown-attribute", {m.substr(1, at - 1), m.substr(name, end - name)}};
    }
    // "<p> takes size in CSS now: style=\"font-size: ...\""
    if (m.rfind(L"<", 0) == 0 && (at = m.find(L"> takes ")) != npos) {
        const size_t name = at + 8, end = m.find(L" in CSS", name);
        if (end != npos) return {L"unknown-attribute", {m.substr(1, at - 1), m.substr(name, end - name)}};
    }
    if (m.find(L"a bare '&' (write &amp;)") != npos) return {L"bare-ampersand", {}};
    // The declarations' reader says the first, the markup's the second.
    if (m == L"an attribute value must be quoted" || m == L"an attribute value is quoted or in {braces}") return {L"unquoted", {}};
    if (m == L"<meta> needs format=\"2\"") return {L"meta-format", {}};
    if (m.rfind(L"the file must start with <meta format=\"2\"", 0) == 0) return {L"no-meta", {}};
    // "on:press is written on:click now"
    if ((at = m.find(L" is written ")) != npos && m.size() > at + 16 && m.compare(m.size() - 4, 4, L" now") == 0) {
        const std::wstring from = m.substr(0, at), to = m.substr(at + 12, m.size() - 4 - at - 12);
        if (from.find(L' ') == npos && to.find(L' ') == npos) return {L"renamed", {from, to}};
    }
    return {};
}

// The elements whose start tag is on the text from `from` to `to`: those that start there, and those
// whose start tag runs across it.
void TagsOn(const Element &e, size_t from, size_t to, std::vector<const Element *> *out) {
    for (const auto &c : e.children) {
        if (c->start >= to) break;
        if (std::max(c->openEnd, c->nameEnd) > from) out->push_back(c.get());
        if (c->end > from) TagsOn(*c, from, to, out);
    }
}

// The extent a problem marks. The readers place it at a line and a column, which is often where the
// element starts; when the problem is about something written there, that is marked instead: an
// attribute the element has not got, or has under an old name, by the attribute's name; a call made
// without the permission it needs, by the call.
std::pair<size_t, size_t> ProblemExtent(const std::wstring &text, const Element &root, int line, int column, const std::wstring &message, const Code &code) {
    const std::pair<size_t, size_t> placed = DiagnosticExtent(text, line, column);
    if (line <= 0) return placed;
    const size_t lineStart = OffsetOf(text, {line - 1, 0});
    size_t lineEnd = text.find(L'\n', lineStart);
    if (lineEnd == std::wstring::npos) lineEnd = text.size();
    if ((code.code == L"unknown-attribute" || code.code == L"renamed") && code.data.size() == 2) {
        std::vector<const Element *> tags;
        TagsOn(root, lineStart, lineEnd + 1, &tags);
        // The tag the column is in first, then the others on the line in their order.
        std::stable_partition(tags.begin(), tags.end(), [&](const Element *t) { return t->start <= placed.first && placed.first < std::max(t->openEnd, t->nameEnd); });
        const std::wstring &attribute = code.data[code.code == L"renamed" ? 0 : 1];
        // An element of the name the problem gives before any other with that attribute.
        for (int pass = 0; pass < 2; ++pass)
            for (const Element *t : tags) {
                if (pass == 0 && code.code == L"unknown-attribute" && t->name != code.data[0]) continue;
                if (const Attribute *a = t->Find(attribute)) return {a->nameStart, a->nameStart + a->name.size()};
            }
    } else if (code.code == L"permission") {
        // "Media.cover is not declared: add cover to <media allow>"
        const std::wstring call = message.substr(0, message.find(L" is not declared"));
        const size_t at = text.find(call, lineStart);
        if (!call.empty() && at != std::wstring::npos && at < lineEnd) return {at, at + call.size()};
    }
    return placed;
}

}  // namespace

fs::path PathOf(const std::wstring &uri) {
    if (uri.rfind(L"file://", 0) != 0) return {};
    std::wstring rest = uri.substr(7);
    std::string bytes;
    for (size_t i = 0; i < rest.size(); ++i) {
        if (rest[i] == L'%' && i + 2 < rest.size() && iswxdigit(rest[i + 1]) && iswxdigit(rest[i + 2])) {
            bytes.push_back((char)std::stoi(std::wstring(rest, i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            bytes += ToUtf8(std::wstring(1, rest[i]));
        }
    }
    std::wstring path = FromUtf8(bytes);
    if (path.size() >= 3 && path[0] == L'/' && path[2] == L':') path.erase(0, 1);  // "/d:/x" is "d:/x"
    else if (!path.empty() && path[0] != L'/') path = L"//" + path;                // "file://server/share" is a share
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (path.size() >= 2 && path[1] == L':') path[0] = (wchar_t)towupper(path[0]);
    return fs::path(path);
}

std::wstring UriOf(const fs::path &path) {
    std::wstring p = path.wstring();
    std::replace(p.begin(), p.end(), L'\\', L'/');
    if (p.rfind(L"//", 0) == 0) p.erase(0, 2);  // a share: its server is the authority
    else p = L"/" + p;
    std::wstring out = L"file://";
    for (unsigned char c : ToUtf8(p)) {
        if (isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~' || c == '/' || c == ':') out += (wchar_t)c;
        else out += Format(L"%%%02X", c);
    }
    return out;
}

Service::Service(Docs docs, std::wstring version) : docs_(std::move(docs)), version_(std::move(version)) {}

std::wstring Service::UriFor(const fs::path &file) const {
    for (const auto &[uri, d] : documents_)
        if (Same(d.path, file)) return uri;
    return UriOf(file);
}

std::wstring Service::TextOf(const fs::path &file) const {
    for (const auto &[uri, d] : documents_)
        if (Same(d.path, file)) return d.text;
    std::ifstream in(file, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() >= 3 && (uint8_t)bytes[0] == 0xEF && (uint8_t)bytes[1] == 0xBB && (uint8_t)bytes[2] == 0xBF) bytes.erase(0, 3);
    return FromUtf8(bytes);
}

void Service::Schedule(const fs::path &file, double at) {
    const ::alc::Project p = ::alc::FindProject(file);
    if (p.kind == ::alc::ProjectKind::None) return;
    // A change puts the check off until the typing stops; an open or a save asks for it now.
    due_[p.root] = at;
}

double Service::NextDue() const {
    double next = std::numeric_limits<double>::infinity();
    for (const auto &[root, at] : due_) next = std::min(next, at);
    return next;
}

std::vector<std::wstring> Service::RunDue(double now) {
    std::vector<std::wstring> out;
    std::vector<fs::path> roots;
    for (const auto &[root, at] : due_)
        if (at <= now) roots.push_back(root);
    for (const fs::path &root : roots) {
        due_.erase(root);
        for (std::wstring &m : Diagnose(root)) out.push_back(std::move(m));
    }
    return out;
}

std::vector<std::wstring> Service::Diagnose(const fs::path &root) {
    const ::alc::Project p = ::alc::FindProject(root);
    checker::Result r;
    if (p.kind == ::alc::ProjectKind::Component) {
        std::map<std::string, std::string> edited;
        for (const auto &[uri, d] : documents_) {
            const std::wstring name = Inside(p.root, d.path);
            if (!name.empty()) edited[ToUtf8(name)] = ToUtf8(d.text);
        }
        r = checker::CheckEdited(p.root, edited);
    } else if (p.kind == ::alc::ProjectKind::Theme || p.kind == ::alc::ProjectKind::Plugin) {
        r = checker::Check(p.root);
    } else {
        return {};
    }
    const fs::path main = p.root / MainFile(p.kind);
    struct Placed {
        int line, column;
        checker::Severity severity;
        std::wstring message;
    };
    std::map<fs::path, std::vector<Placed>> byFile;
    for (const checker::Diagnostic &d : r.report.items()) {
        fs::path file = d.file.empty() ? main : p.root / fs::path(d.file).make_preferred();
        std::error_code ec;
        if (fs::is_regular_file(file, ec)) {
            byFile[file].push_back({d.line, d.column, d.severity, d.message});
        } else {
            // In a file that is not there to mark (one inside an .alcomp a theme package carries): on the
            // project's own file, with its place in words.
            const std::wstring where = d.file + (d.line > 0 ? Format(L":%d", d.line) : L"");
            byFile[main].push_back({0, 0, d.severity, where + L": " + d.message});
        }
    }
    std::vector<std::wstring> lists;
    std::set<std::wstring> now;
    for (const auto &[file, items] : byFile) {
        const std::wstring text = TextOf(file);
        const auto root = Scan(text);
        const std::wstring uri = UriFor(file);
        now.insert(uri);
        std::wstring list;
        for (const Placed &i : items) {
            if (!list.empty()) list += L",";
            // A code where a quick fix can mend it, and what the fix needs.
            const Code code = Classify(i.message);
            const auto [from, to] = ProblemExtent(text, *root, i.line, i.column, i.message, code);
            list += L"{\"range\":" + RangeJson(text, from, to) + L",\"severity\":" + std::to_wstring(SeverityNumber(i.severity)) +
                    L",\"source\":\"AnimeLogon\",\"message\":" + Quote(i.message);
            if (!code.code.empty()) {
                std::wstring data;
                for (const std::wstring &x : code.data) data += (data.empty() ? L"" : L",") + Quote(x);
                list += L",\"code\":" + Quote(code.code) + L",\"data\":[" + data + L"]";
            }
            list += L"}";
        }
        lists.push_back(L"{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":" + Quote(uri) +
                        L",\"diagnostics\":[" + list + L"]}}");
    }
    // What was published before under a name not used now is emptied first: a file opened since is
    // named by the editor's own uri (d%3A where this wrote D:), which the editor takes for the same
    // file, so emptying the old name after would empty what was just published.
    std::vector<std::wstring> out;
    for (const std::wstring &uri : published_[p.root])
        if (!now.count(uri))
            out.push_back(L"{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":" + Quote(uri) +
                          L",\"diagnostics\":[]}}");
    for (std::wstring &l : lists) out.push_back(std::move(l));
    published_[p.root] = now;
    return out;
}

std::vector<std::wstring> Service::Handle(const json::Value &m, double now) {
    const std::wstring method = m[L"method"].Str();
    const json::Value &id = m[L"id"];
    const json::Value &params = m[L"params"];
    const bool request = !id.IsNull();
    if (method == L"initialize") {
        json::Writer w;
        w.BeginObject().Key(L"capabilities").BeginObject();
        w.Member(L"positionEncoding", L"utf-16");
        w.Key(L"textDocumentSync").BeginObject().Member(L"openClose", true).Member(L"change", 1);
        w.Key(L"save").BeginObject().Member(L"includeText", false).EndObject().EndObject();
        w.Key(L"completionProvider").BeginObject().Key(L"triggerCharacters").BeginArray();
        for (const wchar_t *c : {L"<", L".", L"{", L" ", L":", L"\"", L"/"}) w.String(c);
        w.EndArray().EndObject();
        w.Member(L"hoverProvider", true).Member(L"definitionProvider", true).Member(L"documentSymbolProvider", true);
        w.Key(L"signatureHelpProvider").BeginObject().Key(L"triggerCharacters").BeginArray();
        for (const wchar_t *c : {L"(", L","}) w.String(c);
        w.EndArray().EndObject();
        w.Key(L"codeActionProvider").BeginObject().Key(L"codeActionKinds").BeginArray();
        w.String(L"quickfix");
        w.EndArray().EndObject();
        w.Member(L"referencesProvider", true);
        w.Key(L"renameProvider").BeginObject().Member(L"prepareProvider", true).EndObject();
        w.Member(L"documentFormattingProvider", true);
        w.EndObject();
        w.Key(L"serverInfo").BeginObject().Member(L"name", L"AnimeLogon parser").Member(L"version", version_).EndObject();
        w.EndObject();
        return {Result(id, w.text())};
    }
    if (method == L"shutdown") {
        shutdown_ = true;
        return {Result(id, L"null")};
    }
    if (method == L"exit") {
        exited_ = true;
        return {};
    }
    if (method == L"textDocument/didOpen" || method == L"textDocument/didChange" || method == L"textDocument/didSave" ||
        method == L"textDocument/didClose") {
        const json::Value &doc = params[L"textDocument"];
        const std::wstring uri = doc[L"uri"].Str();
        const fs::path path = PathOf(uri);
        if (path.empty()) return {};
        if (method == L"textDocument/didOpen") {
            documents_[uri] = {path, doc[L"text"].Str(), doc[L"languageId"].Str()};
            Schedule(path, now);
        } else if (method == L"textDocument/didChange") {
            const auto it = documents_.find(uri);
            const auto &changes = params[L"contentChanges"].Items();
            if (it != documents_.end() && !changes.empty()) it->second.text = changes.back()[L"text"].Str();
            Schedule(path, now + kQuiet);
        } else if (method == L"textDocument/didSave") {
            Schedule(path, now);
        } else {
            documents_.erase(uri);
            // Checked again as saved: what was typed and thrown away says nothing any more.
            Schedule(path, now);
        }
        return {};
    }
    const bool names = method == L"textDocument/references" || method == L"textDocument/rename" || method == L"textDocument/prepareRename";
    if (names || method == L"textDocument/formatting") {
        const auto it = documents_.find(params[L"textDocument"][L"uri"].Str());
        if (it == documents_.end()) return {Error(id, kInvalidParams, L"the document is not open")};
        const Document &d = it->second;
        const bool markup = _wcsicmp(d.path.extension().c_str(), L".alc") == 0, lua = _wcsicmp(d.path.extension().c_str(), L".lua") == 0;
        if (method == L"textDocument/formatting") return {Result(id, markup ? Formatting(d, params) : L"[]")};
        // Names are found in component.alc, the .alc files beside it and the component's Lua files.
        if (!markup && !lua) return {Result(id, L"null")};
        if (method == L"textDocument/references") return {Result(id, References(d, params))};
        if (method == L"textDocument/prepareRename") return {Result(id, PrepareRename(d, params))};
        std::wstring edit, why;
        if (!Rename(d, params, &edit, &why)) return {Error(id, kRequestFailed, why)};
        return {Result(id, edit)};
    }
    const bool asks = method == L"textDocument/completion" || method == L"textDocument/hover" || method == L"textDocument/definition" ||
                      method == L"textDocument/documentSymbol" || method == L"textDocument/signatureHelp" || method == L"textDocument/codeAction";
    if (asks) {
        const auto it = documents_.find(params[L"textDocument"][L"uri"].Str());
        if (it == documents_.end()) return {Error(id, kInvalidParams, L"the document is not open")};
        const Document &d = it->second;
        // Only component.alc and the .alc files it imports are read here; other files get nothing.
        const bool list = method == L"textDocument/completion" || method == L"textDocument/codeAction";
        if (_wcsicmp(d.path.extension().c_str(), L".alc") != 0) return {Result(id, list ? L"[]" : L"null")};
        if (method == L"textDocument/completion") return {Result(id, Complete(d, params))};
        if (method == L"textDocument/hover") return {Result(id, Hover(d, params))};
        if (method == L"textDocument/definition") return {Result(id, Definition(d, params))};
        if (method == L"textDocument/signatureHelp") return {Result(id, Signature(d, params))};
        if (method == L"textDocument/codeAction") return {Result(id, Actions(d, params))};
        return {Result(id, Symbols(d))};
    }
    if (request) return {Error(id, kMethodNotFound, L"no method " + method)};
    return {};
}

// --- completion ---------------------------------------------------------------------------------

std::wstring Service::Complete(const Document &d, const json::Value &params) const {
    const std::wstring &t = d.text;
    const size_t offset = OffsetOf(t, {(int)params[L"position"][L"line"].Num(), (int)params[L"position"][L"character"].Num()});
    const auto root = Scan(t);
    const Context c = ContextAt(t, *root, offset);
    const std::wstring trigger = params[L"context"][L"triggerCharacter"].Str();
    std::vector<Item> items;
    const ::alc::Project project = ::alc::FindProject(d.path);
    // A space asks only where an attribute's name goes; the others only where they begin something.
    if (trigger == L" " && c.where != Where::AttributeName) return L"[]";
    switch (c.where) {
        case Where::TagName: {
            if (c.closing) {
                // The element left open where the end tag goes.
                const Element *e = c.element;
                while (e && e->parent && e->ended) e = e->parent;
                if (e && e->parent) items.push_back({e->name, kStruct, L"", L"", e->name + L">"});
                break;
            }
            const Element *in = c.element;
            if (in->parent && in->start + 1 == c.wordStart) in = in->parent;  // the element being named
            const std::wstring section = Section(in);
            const std::wstring table = TableOf(section);
            const auto docs = docs_.elements.find(table);
            if (docs != docs_.elements.end())
                for (const ElementDoc &e : docs->second) items.push_back({e.name, kStruct, Plain(e.summary), ElementMarkdown(e)});
            if (section.empty() || section == L"markup") {
                for (const std::wstring &e : alc::MarkupElements()) {
                    const ElementDoc *doc = FindElement(docs_, L"markup-elements", e);
                    items.push_back({e, kStruct, doc ? Plain(doc->summary) : L"", doc ? ElementMarkdown(*doc) : L""});
                }
            }
            if (section.empty()) items.push_back({L"style", kStruct, L"The style sheet, at the end of the file"});
            if (section == L"settings") items.push_back({L"group", kStruct, L"Settings read as Settings.<group>.<id>"});
            if (section == L"var") items.push_back({L"fetch", kStruct, L"A variable holding what it fetches"});
            if (section == L"namespace") {
                items.push_back({L"action", kStruct, L"An action other programs may call"});
                items.push_back({L"event", kStruct, L"An event sent to other programs"});
            }
            break;
        }
        case Where::AttributeName: {
            const Element *e = c.element;
            const std::wstring section = e && e->parent ? Section(e->parent) : L"";
            if (const ElementWord *word = FindWord(section, c.tag)) {
                // The attribute whose name is being typed, when it is one written already: a name
                // with a value after it is changed alone.
                const Attribute *typing = nullptr;
                for (const Attribute &a : e->attributes)
                    if (a.nameStart == c.wordStart) typing = &a;
                const bool valued = typing && typing->valueStart > typing->nameStart + typing->name.size();
                for (const AttributeWord &a : word->attributes) {
                    const Attribute *there = e->Find(a.name);
                    if (there && there != typing) continue;
                    Item i{a.name, a.name.rfind(L"on:", 0) == 0 ? kEvent : kProperty, ValuesDetail(a), AttributeMarkdown(*word, a)};
                    if (!valued) {
                        const bool reference = a.name.find(L':') != std::wstring::npos || (a.example.size() > 1 && a.example[0] == L'{');
                        i.insert = reference ? a.name + L"={$1}" : a.name + L"=\"$1\"";
                        i.snippet = true;
                        i.retrigger = !a.values.empty();
                    }
                    i.sort = a.required ? L"0" : L"1";
                    items.push_back(i);
                }
                break;
            }
            const std::wstring table = TableOf(section);
            if (section == L"settings" || section == L"feed" || section == L"store" || section == L"var") {
                for (const wchar_t *a : {L"id", L"label", L"default"}) items.push_back({a, kProperty});
                if (section == L"settings") items.push_back({L"detail", kProperty});
                if (const ElementDoc *doc = FindElement(docs_, table, c.tag))
                    for (const std::wstring &a : NamedAttributes(doc->detail)) items.push_back({a, kProperty});
            } else if (section.empty() && c.tag == L"div") {
                for (const std::wstring &a : alc::PanelAttributes()) items.push_back({a, kProperty, L"panel"});
            }
            if (section.empty() || section == L"markup") {
                items.push_back({L"class", kProperty});
                items.push_back({L"style", kProperty});
                const auto pointer = alc::PointerElements();
                if (std::find(pointer.begin(), pointer.end(), c.tag) != pointer.end())
                    for (const std::wstring &ev : alc::PointerEvents()) items.push_back({L"on:" + ev, kEvent});
            }
            break;
        }
        case Where::AttributeValue: {
            const Element *e = c.element;
            const ElementWord *word = FindWord(e && e->parent ? Section(e->parent) : L"", c.tag);
            const AttributeWord *a = word ? FindAttribute(*word, c.attribute) : nullptr;
            if (a && !a->values.empty()) {
                // The words it takes; where it takes several, those not written yet.
                std::set<std::wstring> written;
                if (a->several)
                    if (const Attribute *there = e->Find(c.attribute))
                        for (size_t i = 0; i < there->value.size();) {
                            const size_t space = there->value.find(L' ', i);
                            const size_t end = space == std::wstring::npos ? there->value.size() : space;
                            if (end > i) written.insert(there->value.substr(i, end - i));
                            i = end + 1;
                        }
                // An element's extend names what <settings> declares, by its id.
                std::vector<std::pair<std::wstring, std::wstring>> words;
                if (c.attribute == L"extend")
                    for (const Declared &x : Declarations(*root))
                        if (alc::IsReadyMade(x.kind) && x.kind != alc::PresetName(alc::Preset::DateTime) && (Section(e->parent).empty() || alc::ForAnyElement(x.kind))) words.emplace_back(x.id, L"<" + x.kind + L">");
                if (words.empty())
                    for (const std::wstring &v : a->values) words.emplace_back(v, L"");
                for (const auto &[v, detail] : words)
                    if (!written.count(v) || v == c.word) items.push_back({v, kEnumMember, detail, AttributeMarkdown(*word, *a)});
            } else if (c.attribute == L"class") {
                for (const auto &[name, at] : StyleClasses(t, *root)) items.push_back({name, kClass});
            } else if ((c.attribute == L"src" || c.attribute == L"preview" || c.attribute == L"file" || c.attribute == L"sound") &&
                       project.kind == ::alc::ProjectKind::Component) {
                std::error_code ec;
                const bool imports = c.attribute == L"file";
                const fs::path base = imports ? project.root : project.root / L"assets";
                for (auto it = fs::recursive_directory_iterator(base, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                    if (!it->is_regular_file(ec)) continue;
                    const std::wstring name = Inside(project.root, it->path());
                    if (imports ? (it->path().extension() == L".alc" && it->path().filename() != L"component.alc" && name.find(L'/') == std::wstring::npos)
                                : true)
                        items.push_back({name, kFile});
                    if (imports) it.disable_recursion_pending();
                }
            }
            break;
        }
        case Where::Expression:
        case Where::Script: {
            const bool script = c.where == Where::Script;
            // The background script has AnimeLogon's data only as Session and Time's two.
            const bool background = script && c.service;
            const unsigned which = background ? kBackground : kInterface;
            const std::vector<Declared> declared = Declarations(*root);
            // What the markup and the interface script read of the interface script, and what a script has of its own.
            const std::wstring own = ScriptText(t, *root, background);
            const std::vector<ScriptFunction> functions = ScriptFunctions(t, *root, background);
            if (c.chain.empty()) {
                if (script) {
                    for (const LuaWord &w : LuaWords())
                        if ((w.scripts & which) && w.name.find(L'.') == std::wstring::npos)
                            items.push_back({w.name, LuaKind(w), w.signature, LuaMarkdown(w), L"", w.lua ? L"2" : L"1"});
                } else {
                    for (const std::wstring &r : alc::DataRoots()) {
                        const auto o = docs_.objects.find(r);
                        items.push_back({r, kModule, L"", o != docs_.objects.end() ? Plain(o->second) : L""});
                    }
                    for (const FunctionWord &f : MarkupFunctions())
                        if (f.name.find(L'.') == std::wstring::npos) items.push_back({f.name, kFunction, f.signature, FunctionMarkdown(f)});
                    for (const wchar_t *r : {L"math", L"string"}) items.push_back({r, kModule});
                    // A panel's own box and the pointer over it, read only inside a panel.
                    if (Section(c.element) == L"markup")
                        for (const wchar_t *r : {L"Panel", L"Pointer"}) items.push_back({r, kModule});
                }
                // The script's own functions and globals: the markup reads the interface script's.
                for (const ScriptFunction &f : functions)
                    if (f.name.find_first_of(L".:") == std::wstring::npos) items.push_back({f.name, kFunction, f.signature, L"", L"", L"0"});
                for (const std::wstring &g : luascan::Globals(own)) items.push_back({g, kVariable, L"", L"", L"", L"0"});
                if (!background)
                    for (const Declared &v : declared)
                        if (v.path == v.id) items.push_back({v.id, kVariable, L"<var> " + v.kind, L"", L"", L"0"});
                break;
            }
            const std::wstring prefix = Join(c.chain, L".") + L".";
            const std::wstring &object = c.chain[0];
            if (c.chain.size() == 1 && object == L"Service") {
                // Calls of the background script: the functions it writes as Service.<name>.
                for (const ScriptFunction &f : ScriptFunctions(t, *root, true))
                    if (f.name.rfind(L"Service.", 0) == 0) items.push_back({f.name.substr(8), kFunction, f.signature});
                if (!background) items.push_back({L"ready", kField, L"true while the background script runs"});
                break;
            }
            if (c.chain.size() == 1 && (object == L"Signals" || object == L"Events" || object == L"Fetch" || object == L"Secret")) {
                // What the component declares under these names.
                std::function<void(const Element &)> walk = [&](const Element &e) {
                    for (const auto &child : e.children) {
                        const std::wstring &n = child->name, &parent = e.name;
                        if (object == L"Signals" && n == L"signal" && parent.empty())
                            items.push_back({child->Get(L"name"), kEvent, L"Signals." + child->Get(L"name") + L"(value, instance)"});
                        else if (object == L"Events" && n == L"event" && parent == L"namespace")
                            items.push_back({child->Get(L"name"), kEvent, L"Events." + child->Get(L"name") + L"(text)", child->Get(L"description")});
                        else if (object == L"Fetch" && n == L"fetch")
                            items.push_back({child->Get(L"id"), kField, L"<fetch type=\"" + child->Get(L"type") + L"\">"});
                        else if (object == L"Secret" && n == L"secret" && parent == L"feed")
                            items.push_back({child->Get(L"id"), kField, child->Get(L"label")});
                        walk(*child);
                    }
                };
                walk(*root);
                items.erase(std::remove_if(items.begin(), items.end(), [](const Item &i) { return i.label.empty(); }), items.end());
                break;
            }
            if (c.chain.size() == 1) {
                if (script) {
                    for (const LuaWord &w : LuaWords())
                        if ((w.scripts & which) && w.name.rfind(prefix, 0) == 0 && w.name.find(L'.', prefix.size()) == std::wstring::npos)
                            items.push_back({w.name.substr(prefix.size()), LuaKind(w), w.signature, LuaMarkdown(w)});
                } else {
                    for (const FunctionWord &f : MarkupFunctions())
                        if (f.name.rfind(prefix, 0) == 0) items.push_back({f.name.substr(prefix.size()), kFunction, f.signature, FunctionMarkdown(f)});
                }
            }
            // A script's Time is Time.at and Time.offset alone.
            if ((background && object != L"Session" && object != L"Store" && object != L"Feed") || (script && object == L"Time")) break;
            if (object == L"Settings" || object == L"Feed" || object == L"Store") {
                for (const Declared &v : declared) {
                    if (v.path.rfind(prefix, 0) != 0) continue;
                    const std::wstring rest = v.path.substr(prefix.size());
                    if (rest.find(L'.') != std::wstring::npos) continue;
                    items.push_back({rest, v.kind == L"group" || alc::IsReadyMade(v.kind) ? kModule : kField,
                                     L"<" + v.kind + L">" + (v.label.empty() ? L"" : L" " + v.label), DeclaredMarkdown(v)});
                }
                // The fields a ready-made group has, but those it leaves out and those written in it.
                if (const Declared *g = c.chain.size() == 2 ? FindDeclared(declared, Join(c.chain, L".")) : nullptr; g && alc::IsReadyMade(g->kind)) {
                    const std::wstring without = L" " + g->element->Get(L"without") + L" ";
                    for (const skin::PresetField &f : skin::PresetFields(g->kind)) {
                        std::wstring written = f.id;
                        std::replace(written.begin(), written.end(), L'_', L'-');
                        if (without.find(L" " + written + L" ") == std::wstring::npos && !FindDeclared(declared, prefix + f.id))
                            items.push_back({f.id, kField, L"<" + g->kind + L"> " + f.label});
                    }
                }
                break;
            }
            if (c.chain.size() == 1) {
                const auto fields = docs_.fields.find(c.chain[0]);
                if (fields != docs_.fields.end())
                    for (const FieldDoc &f : fields->second) items.push_back({f.name, kField, f.written, Plain(f.summary)});
                for (const std::wstring &mth : alc::MethodNames())
                    if (mth.rfind(prefix, 0) == 0) items.push_back({mth.substr(prefix.size()), kMethod, L"", MethodMarkdown(mth)});
            }
            break;
        }
        case Where::Style: {
            for (const std::wstring &p : css::PropertyNames()) {
                const auto doc = docs_.css.find(p);
                items.push_back({p, kProperty, L"", doc != docs_.css.end() ? CssMarkdown(p, doc->second) : L""});
            }
            break;
        }
        case Where::StyleValue: {
            const auto doc = docs_.css.find(c.property);
            if (doc != docs_.css.end())
                for (const std::wstring &v : doc->second.values) items.push_back({v, kValue});
            break;
        }
        default: break;
    }
    if (items.empty()) return L"[]";
    return Items(t, c.wordStart, offset, items);
}

// --- hover --------------------------------------------------------------------------------------

std::wstring Service::Hover(const Document &d, const json::Value &params) const {
    const std::wstring &t = d.text;
    const size_t offset = OffsetOf(t, {(int)params[L"position"][L"line"].Num(), (int)params[L"position"][L"character"].Num()});
    const auto root = Scan(t);
    const Element *e = ElementAt(*root, offset);
    // A tag's name: the element, as the section it is in has it.
    const std::wstring section = e->parent ? Section(e->parent) : L"";
    if (e->parent && offset > e->start && offset <= e->nameEnd) {
        const ElementDoc *doc = FindElement(docs_, TableOf(section), e->name);
        if (!doc && (section.empty() || section == L"markup")) doc = FindElement(docs_, L"markup-elements", e->name);
        if (!doc) doc = FindElement(docs_, L"index-parts", e->name);
        if (doc) return HoverJson(t, e->start + 1, e->nameEnd, ElementMarkdown(*doc));
        const ElementWord *word = FindWord(section, e->name);
        return word ? HoverJson(t, e->start + 1, e->nameEnd, ElementWordMarkdown(*word)) : L"null";
    }
    // An attribute's name: what it is, and the values it takes.
    if (e->parent && offset > e->nameEnd && offset < e->openEnd + 1)
        for (const Attribute &a : e->attributes)
            if (offset >= a.nameStart && offset <= a.nameStart + a.name.size()) {
                const ElementWord *word = FindWord(section, e->name);
                const AttributeWord *about = word ? FindAttribute(*word, a.name) : nullptr;
                return about ? HoverJson(t, a.nameStart, a.nameStart + a.name.size(), AttributeMarkdown(*word, *about)) : L"null";
            }
    const Word w = WordAt(t, offset);
    if (w.text.empty()) return L"null";
    const Context c = ContextAt(t, *root, w.end);
    // A script's names, and the markup's functions, before the data the markup reads under the same names.
    const std::wstring path = w.chain.empty() ? w.text : Join(w.chain, L".") + L"." + w.text;
    if (c.where == Where::Script)
        if (const LuaWord *lua = FindLua(path, c.service ? kBackground : kInterface)) return HoverJson(t, w.start, w.end, LuaMarkdown(*lua));
    if (c.where == Where::Expression)
        if (const FunctionWord *f = FindFunction(path)) return HoverJson(t, w.start, w.end, FunctionMarkdown(*f));
    if (c.where == Where::Script || c.where == Where::Expression) {
        // A function a script writes: Service.<name> of the background script, or one of the script's own.
        for (const ScriptFunction &f : ScriptFunctions(t, *root, true))
            if (f.name == path) return HoverJson(t, w.start, w.end, L"`" + f.signature + L"`\n\nA function of the background script.");
        if (!(c.where == Where::Script && c.service))
            for (const ScriptFunction &f : ScriptFunctions(t, *root, false))
                if (f.name == path) return HoverJson(t, w.start, w.end, L"`" + f.signature + L"`\n\nA function of the interface script.");
    }
    if (c.where == Where::Style || c.where == Where::StyleValue) {
        const auto doc = docs_.css.find(w.text);
        return doc != docs_.css.end() ? HoverJson(t, w.start, w.end, CssMarkdown(w.text, doc->second)) : L"null";
    }
    if (c.where != Where::Expression && c.where != Where::Script) return L"null";
    if (w.chain.empty()) {
        // An object of runtime data: what the reference says before its fields, and their names.
        const auto o = docs_.objects.find(w.text);
        const auto fields = docs_.fields.find(w.text);
        if (o != docs_.objects.end() || fields != docs_.fields.end()) {
            std::wstring md = L"`" + w.text + L"`";
            if (o != docs_.objects.end()) md += L"\n\n" + Plain(o->second);
            if (fields != docs_.fields.end()) {
                std::vector<std::wstring> names;
                for (const FieldDoc &f : fields->second) names.push_back(L"`" + f.written + L"`");
                md += L"\n\n" + Join(names, L", ");
            }
            return HoverJson(t, w.start, w.end, md);
        }
        for (const Declared &v : Declarations(*root))
            if (v.path == w.text) return HoverJson(t, w.start, w.end, DeclaredMarkdown(v));
        return L"null";
    }
    const std::vector<Declared> declared = Declarations(*root);
    if (const Declared *v = FindDeclared(declared, path)) return HoverJson(t, w.start, w.end, DeclaredMarkdown(*v));
    const auto methods = alc::MethodNames();
    if (std::find(methods.begin(), methods.end(), path) != methods.end()) return HoverJson(t, w.start, w.end, MethodMarkdown(path));
    if (w.chain.size() == 1) {
        const auto fields = docs_.fields.find(w.chain[0]);
        if (fields != docs_.fields.end())
            for (const FieldDoc &f : fields->second)
                if (f.name == w.text) return HoverJson(t, w.start, w.end, L"`" + w.chain[0] + L"." + f.written + L"`\n\n" + Plain(f.summary));
    }
    return L"null";
}

// --- definition ---------------------------------------------------------------------------------

std::wstring Service::Definition(const Document &d, const json::Value &params) const {
    const std::wstring &t = d.text;
    const size_t offset = OffsetOf(t, {(int)params[L"position"][L"line"].Num(), (int)params[L"position"][L"character"].Num()});
    const auto root = Scan(t);
    const std::wstring uri = params[L"textDocument"][L"uri"].Str();
    auto here = [&](size_t from, size_t to) { return L"{\"uri\":" + Quote(uri) + L",\"range\":" + RangeJson(t, from, to) + L"}"; };
    // A file an attribute names: an asset, the preview, a file imported.
    const Element *e = ElementAt(*root, offset);
    for (const Attribute &a : e->attributes) {
        if (a.braced || offset < a.valueStart || offset > a.valueEnd) continue;
        if (a.name == L"class") {
            const Word w = WordAt(t, offset);
            for (const auto &[name, at] : StyleClasses(t, *root))
                if (name == w.text) return here(at, at + name.size());
            return L"null";
        }
        if (a.name == L"src" || a.name == L"preview" || a.name == L"file" || a.name == L"sound") {
            const fs::path file = d.path.parent_path() / fs::path(a.value).make_preferred();
            std::error_code ec;
            if (!fs::is_regular_file(file, ec)) return L"null";
            return L"{\"uri\":" + Quote(UriOf(file)) + L",\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,\"character\":0}}}";
        }
    }
    const Word w = WordAt(t, offset);
    if (w.text.empty()) return L"null";
    const std::wstring path = w.chain.empty() ? w.text : Join(w.chain, L".") + L"." + w.text;
    const std::vector<Declared> declared = Declarations(*root);
    const Declared *v = FindDeclared(declared, path);
    if (!v || !v->element) {
        // A function a script writes, where it writes it.
        for (const bool service : {true, false})
            for (const ScriptFunction &f : ScriptFunctions(t, *root, service))
                if (f.name == path) return here(f.at, f.at + f.name.size());
        return L"null";
    }
    const Attribute *id = v->element->Find(L"id");
    return id ? here(id->valueStart, id->valueEnd) : here(v->element->start, v->element->openEnd);
}

// --- names across the component's files ---------------------------------------------------------

namespace {

// A file of the component, as the editor holds it.
struct Source {
    fs::path path;
    std::wstring text;
    std::unique_ptr<Element> root;  // .alc files only
};

// The component's files and what they declare, through the imports.
struct View {
    std::vector<Source> files;
    std::vector<Declared> declared;

    const Source *Find(const fs::path &path) const {
        for (const Source &s : files)
            if (Same(s.path, path)) return &s;
        return nullptr;
    }
    // The file an element was scanned from.
    const Source *Holding(const Element *e) const {
        while (e && e->parent) e = e->parent;
        for (const Source &s : files)
            if (s.root.get() == e) return &s;
        return nullptr;
    }
    const Declared *Declaring(const std::wstring &path) const {
        for (const Declared &x : declared)
            if (x.path == path) return &x;
        return nullptr;
    }
};

// component.alc and the .alc files beside it, and the Lua files under lib\.
View ViewOf(const fs::path &root, const std::function<std::wstring(const fs::path &)> &textOf) {
    View v;
    std::error_code ec;
    std::vector<fs::path> paths;
    for (auto it = fs::directory_iterator(root, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec) && _wcsicmp(it->path().extension().c_str(), L".alc") == 0) paths.push_back(it->path());
    const fs::path lib = root / L"lib";
    if (fs::is_directory(lib, ec))
        for (auto it = fs::recursive_directory_iterator(lib, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec) && _wcsicmp(it->path().extension().c_str(), L".lua") == 0) paths.push_back(it->path());
    std::sort(paths.begin(), paths.end());
    for (const fs::path &p : paths) {
        Source s{p, textOf(p), nullptr};
        if (_wcsicmp(p.extension().c_str(), L".alc") == 0) s.root = Scan(s.text);
        v.files.push_back(std::move(s));
    }
    if (const Source *main = v.Find(root / L"component.alc"))
        v.declared = Declarations(*main->root, [&v, &root](const std::wstring &file) -> const Element * {
            const Source *s = file.empty() ? nullptr : v.Find(root / fs::path(file));
            return s && s->root ? s->root.get() : nullptr;
        });
    return v;
}

// What is named at a place: a declaration's id, an element's extend naming a ready-made group, or a path
// an expression or a script reads (Settings.date.color, Feed.city, Store.items); and the name's extent.
struct Target {
    const Declared *declared = nullptr;
    size_t start = 0, end = 0;
};

Target TargetAt(const View &v, const Source &here, size_t offset) {
    if (here.root) {
        const Element *e = ElementAt(*here.root, offset);
        for (const Attribute &a : e->attributes) {
            if (const size_t id = a.nameStart + 7, end = a.nameStart + a.name.size(); a.name.compare(0, 7, L"extend:") == 0 && offset >= id && offset <= end) {
                const Declared *x = v.Declaring(L"Settings." + a.name.substr(7));
                return x ? Target{x, id, end} : Target{};
            }
            if (a.braced || offset < a.valueStart || offset > a.valueEnd) continue;
            if (a.name == L"id") {
                for (const Declared &x : v.declared)
                    if (x.element == e) return {&x, a.valueStart, a.valueEnd};
                return {};
            }
            if (a.name == L"extend") {
                size_t s = offset, end = offset;
                while (s > a.valueStart && !iswspace(here.text[s - 1])) --s;
                while (end < a.valueEnd && !iswspace(here.text[end])) ++end;
                if (const Declared *x = v.Declaring(L"Settings." + here.text.substr(s, end - s))) return {x, s, end};
            }
            return {};
        }
        const Context c = ContextAt(here.text, *here.root, offset);
        if (c.where != Where::Expression && c.where != Where::Script) return {};
    }
    const Word w = WordAt(here.text, offset);
    if (w.text.empty() || w.chain.empty() || (w.chain[0] != L"Settings" && w.chain[0] != L"Feed" && w.chain[0] != L"Store")) return {};
    if (const Declared *x = v.Declaring(Join(w.chain, L".") + L"." + w.text)) return {x, w.start, w.end};
    return {};
}

struct Place {
    const Source *file = nullptr;
    size_t start = 0, end = 0;
};

// Every place that names `x`: its declaration's id (with `declaration`), and what reads it.
std::vector<Place> PlacesOf(const View &v, const Declared &x, bool declaration) {
    std::vector<Place> out;
    if (declaration)
        if (const Source *s = v.Holding(x.element))
            if (const Attribute *id = x.element->Find(L"id")) out.push_back({s, id->valueStart, id->valueEnd});
    for (const Source &s : v.files)
        for (const Mention &m : s.root ? Mentions(s.text, *s.root, x.path, true) : LuaMentions(s.text, x.path)) out.push_back({&s, m.start, m.end});
    return out;
}

}  // namespace

std::wstring Service::References(const Document &d, const json::Value &params) const {
    const ::alc::Project project = ::alc::FindProject(d.path);
    if (project.kind != ::alc::ProjectKind::Component) return L"null";
    const View v = ViewOf(project.root, [this](const fs::path &p) { return TextOf(p); });
    const Source *here = v.Find(d.path);
    if (!here) return L"null";
    const size_t offset = OffsetOf(here->text, {(int)params[L"position"][L"line"].Num(), (int)params[L"position"][L"character"].Num()});
    const Target target = TargetAt(v, *here, offset);
    if (!target.declared) return L"null";
    std::wstring list;
    for (const Place &p : PlacesOf(v, *target.declared, params[L"context"][L"includeDeclaration"].Bool(true)))
        list += (list.empty() ? L"" : L",") + std::wstring(L"{\"uri\":") + Quote(UriFor(p.file->path)) + L",\"range\":" +
                RangeJson(p.file->text, p.start, p.end) + L"}";
    return L"[" + list + L"]";
}

std::wstring Service::PrepareRename(const Document &d, const json::Value &params) const {
    const ::alc::Project project = ::alc::FindProject(d.path);
    if (project.kind != ::alc::ProjectKind::Component) return L"null";
    const View v = ViewOf(project.root, [this](const fs::path &p) { return TextOf(p); });
    const Source *here = v.Find(d.path);
    if (!here) return L"null";
    const size_t offset = OffsetOf(here->text, {(int)params[L"position"][L"line"].Num(), (int)params[L"position"][L"character"].Num()});
    const Target target = TargetAt(v, *here, offset);
    if (!target.declared || !target.declared->element->Find(L"id")) return L"null";
    return L"{\"range\":" + RangeJson(here->text, target.start, target.end) + L",\"placeholder\":" + Quote(target.declared->id) + L"}";
}

bool Service::Rename(const Document &d, const json::Value &params, std::wstring *edit, std::wstring *why) const {
    const ::alc::Project project = ::alc::FindProject(d.path);
    if (project.kind != ::alc::ProjectKind::Component) return *why = L"only a component's names are renamed here", false;
    const View v = ViewOf(project.root, [this](const fs::path &p) { return TextOf(p); });
    const Source *here = v.Find(d.path);
    if (!here) return *why = L"the file is not one of the component's", false;
    const size_t offset = OffsetOf(here->text, {(int)params[L"position"][L"line"].Num(), (int)params[L"position"][L"character"].Num()});
    const Target target = TargetAt(v, *here, offset);
    if (!target.declared) return *why = L"only a setting's, a Feed module's or a Store key's id is renamed", false;
    if (!target.declared->element->Find(L"id"))
        return *why = L"<" + target.declared->kind + L"/> goes by its own name: give it an id to name it otherwise", false;
    const std::wstring name = params[L"newName"].Str();
    if (name == target.declared->id) return *edit = L"{\"changes\":{}}", true;
    if (!alc::IsSettingId(name)) return *why = L"an id is a lowercase letter, then lowercase letters, digits and _, at most 32", false;
    const std::wstring &path = target.declared->path;
    const std::wstring renamed = path.substr(0, path.size() - target.declared->id.size()) + name;
    if (v.Declaring(renamed)) return *why = renamed + L" is declared already", false;
    std::map<const Source *, std::vector<Place>> byFile;
    for (const Place &p : PlacesOf(v, *target.declared, true)) byFile[p.file].push_back(p);
    json::Writer w;
    w.BeginObject().Key(L"changes").BeginObject();
    for (const auto &[file, places] : byFile) {
        w.Key(UriFor(file->path)).BeginArray();
        for (const Place &p : places) {
            const Position a = PositionOf(file->text, p.start), b = PositionOf(file->text, p.end);
            w.BeginObject().Key(L"range").BeginObject();
            w.Key(L"start").BeginObject().Member(L"line", a.line).Member(L"character", a.character).EndObject();
            w.Key(L"end").BeginObject().Member(L"line", b.line).Member(L"character", b.character).EndObject();
            w.EndObject().Member(L"newText", name).EndObject();
        }
        w.EndArray();
    }
    w.EndObject().EndObject();
    *edit = w.text();
    return true;
}

// --- formatting ---------------------------------------------------------------------------------

std::wstring Service::Formatting(const Document &d, const json::Value &params) const {
    const json::Value &options = params[L"options"];
    const auto root = Scan(d.text);
    json::Writer w;
    w.BeginArray();
    for (const Indent &i : Indentation(d.text, *root, (int)options[L"tabSize"].Num(2), options[L"insertSpaces"].Bool(true))) {
        const Position a = PositionOf(d.text, i.start), b = PositionOf(d.text, i.end);
        w.BeginObject().Key(L"range").BeginObject();
        w.Key(L"start").BeginObject().Member(L"line", a.line).Member(L"character", a.character).EndObject();
        w.Key(L"end").BeginObject().Member(L"line", b.line).Member(L"character", b.character).EndObject();
        w.EndObject().Member(L"newText", i.with).EndObject();
    }
    w.EndArray();
    return w.text();
}

// --- signatures ---------------------------------------------------------------------------------

std::wstring Service::Signature(const Document &d, const json::Value &params) const {
    const std::wstring &t = d.text;
    const size_t offset = OffsetOf(t, {(int)params[L"position"][L"line"].Num(), (int)params[L"position"][L"character"].Num()});
    const auto root = Scan(t);
    const Context c = ContextAt(t, *root, offset);
    if (c.where != Where::Expression && c.where != Where::Script) return L"null";
    const bool script = c.where == Where::Script, background = script && c.service;
    const Call call = CallAt(t, c.start, offset, script);
    if (call.callee.empty()) return L"null";
    // How it is called: a name the script has, a function of the markup, a built-in method, a
    // function a script writes, or a signal or an event the component declares.
    std::wstring signature, about;
    if (script) {
        if (const LuaWord *w = FindLua(call.callee, background ? kBackground : kInterface); w && !w->signature.empty())
            signature = w->signature, about = w->about;
    } else if (const FunctionWord *f = FindFunction(call.callee)) {
        signature = f->signature, about = f->about;
    }
    const auto methods = alc::MethodNames();
    if (signature.empty() && !background && std::find(methods.begin(), methods.end(), call.callee) != methods.end()) {
        signature = call.callee + (alc::MethodArgs(call.callee) ? L"(value)" : L"()");
        // What it needs declared, where it needs anything.
        const std::wstring md = MethodMarkdown(call.callee);
        const size_t gap = md.find(L"\n\n");
        about = gap == std::wstring::npos ? L"A built-in method." : md.substr(gap + 2);
    }
    if (signature.empty()) {
        for (const ScriptFunction &f : ScriptFunctions(t, *root, true))
            if (f.name == call.callee) signature = f.signature, about = L"A function of the background script.";
        if (signature.empty() && !background)
            for (const ScriptFunction &f : ScriptFunctions(t, *root, false))
                if (f.name == call.callee) signature = f.signature, about = L"A function of the interface script.";
    }
    if (signature.empty() && background && call.callee.rfind(L"Signals.", 0) == 0) signature = call.callee + L"(value, instance)", about = L"Sends the signal to every placement, or to one.";
    if (signature.empty() && background && call.callee.rfind(L"Events.", 0) == 0) signature = call.callee + L"(text)", about = L"Sends the event to other programs.";
    if (signature.empty()) return L"null";
    const std::vector<std::wstring> parameters = Parameters(signature);
    int active = call.argument;
    if (!parameters.empty() && parameters.back() == L"..." && active >= (int)parameters.size()) active = (int)parameters.size() - 1;
    json::Writer w;
    w.BeginObject().Key(L"signatures").BeginArray().BeginObject().Member(L"label", signature);
    if (!about.empty()) w.Key(L"documentation").BeginObject().Member(L"kind", L"markdown").Member(L"value", Plain(about)).EndObject();
    w.Key(L"parameters").BeginArray();
    for (const std::wstring &p : parameters) w.BeginObject().Member(L"label", p).EndObject();
    w.EndArray().EndObject().EndArray().Member(L"activeSignature", 0).Member(L"activeParameter", active).EndObject();
    return w.text();
}

// --- quick fixes --------------------------------------------------------------------------------

namespace {

struct Edit {
    size_t from = 0, to = 0;
    std::wstring text;
};

// A value as JSON again: a diagnostic the editor sent, sent back with its fix.
void WriteValue(json::Writer *w, const json::Value &v) {
    if (v.IsString()) w->String(v.Str());
    else if (v.IsNumber()) w->Number(v.Num());
    else if (v.IsBool()) w->Bool(v.Bool());
    else if (v.IsArray()) {
        w->BeginArray();
        for (const json::Value &item : v.Items()) WriteValue(w, item);
        w->EndArray();
    } else if (v.IsObject()) {
        w->BeginObject();
        for (const auto &[key, member] : v.Members()) {
            w->Key(key);
            WriteValue(w, member);
        }
        w->EndObject();
    } else {
        w->Null();
    }
}

// Words for the install confirmation, for a permission a quick fix declares: the author's to change.
std::wstring DescriptionFor(const std::wstring &kind, const std::wstring &word) {
    if (word == L"volume") return L"Changes the volume";
    if (word == L"brightness") return L"Changes the brightness";
    if (kind == L"media") return word == L"read" ? L"Shows what plays" : word == L"cover" ? L"Shows the cover of what plays" : L"Controls what plays";
    if (kind == L"user") return L"Shows your account picture";
    if (kind == L"focus") return L"Shows whether focus is on";
    return L"Shows your " + kind;
}

std::wstring EditJson(const std::wstring &text, const Edit &e) {
    return L"{\"range\":" + RangeJson(text, e.from, e.to) + L",\"newText\":" + Quote(e.text) + L"}";
}

// One quick fix: `title`, with `edits` to the file at `uri` whose text is `text`, for `diagnostic`.
std::wstring ActionJson(const std::wstring &title, const std::wstring &uri, const std::wstring &text, const std::vector<Edit> &edits,
                        const json::Value &diagnostic, bool preferred) {
    std::wstring list;
    for (const Edit &e : edits) list += (list.empty() ? L"" : L",") + EditJson(text, e);
    json::Writer d;
    WriteValue(&d, diagnostic);
    return L"{\"title\":" + Quote(title) + L",\"kind\":\"quickfix\",\"diagnostics\":[" + d.text() + L"]," +
           (preferred ? L"\"isPreferred\":true," : L"") + L"\"edit\":{\"changes\":{" + Quote(uri) + L":[" + list + L"]}}}";
}

// The whole of an attribute as written, from the space before its name to past its closing quote or brace.
Edit Removal(const std::wstring &t, const Attribute &a) {
    size_t from = a.nameStart;
    while (from > 0 && (t[from - 1] == L' ' || t[from - 1] == L'\t')) --from;
    size_t to = std::max(a.valueEnd, a.nameStart + a.name.size());
    if (to < t.size() && a.valueEnd > a.nameStart + a.name.size() && (t[to] == L'"' || t[to] == L'\'' || t[to] == L'}')) ++to;
    return {from, to, L""};
}

}  // namespace

std::wstring Service::Actions(const Document &d, const json::Value &params) const {
    const std::wstring &t = d.text;
    const std::wstring uri = params[L"textDocument"][L"uri"].Str();
    const auto root = Scan(t);
    const ::alc::Project project = ::alc::FindProject(d.path);
    std::vector<std::wstring> actions;
    for (const json::Value &diagnostic : params[L"context"][L"diagnostics"].Items()) {
        if (diagnostic[L"source"].Str() != L"AnimeLogon") continue;
        const std::wstring code = diagnostic[L"code"].Str();
        std::vector<std::wstring> data;
        for (const json::Value &x : diagnostic[L"data"].Items()) data.push_back(x.Str());
        const json::Value &start = diagnostic[L"range"][L"start"];
        const size_t at = OffsetOf(t, {(int)start[L"line"].Num(), (int)start[L"character"].Num()});
        const Element *e = ElementAt(*root, std::min(at + 1, t.size()));
        // Some readers say where the line starts rather than the element: the element is the first
        // that starts on the line, when the one there has not got what the fix needs.
        if ((code == L"unknown-attribute" || code == L"renamed") && data.size() == 2 && !(code == L"unknown-attribute" && e->Find(data[1]))) {
            const size_t lt = t.find(L'<', at), eol = t.find(L'\n', at);
            if (lt != std::wstring::npos && (eol == std::wstring::npos || lt < eol)) e = ElementAt(*root, lt + 1);
        }
        if (code == L"permission" && data.size() == 2 && project.kind == ::alc::ProjectKind::Component) {
            // Declared in component.alc: added to the <permissions> entry there is, or a new one.
            const fs::path main = project.root / L"component.alc";
            const std::wstring text = TextOf(main);
            const auto top = Scan(text);
            const std::wstring &word = data[0], &kind = data[1];
            std::vector<Edit> edits;
            const Element *permissions = nullptr;
            for (const auto &p : top->children) {
                if (p->name != L"permissions") continue;
                if (!permissions) permissions = p.get();
                for (const auto &entry : p->children)
                    if (entry->name == kind && edits.empty()) {
                        const Attribute *allow = entry->Find(L"allow");
                        edits.push_back(allow ? Edit{allow->valueEnd, allow->valueEnd, (allow->value.empty() ? L"" : L" ") + word}
                                              : Edit{entry->nameEnd, entry->nameEnd, L" allow=\"" + word + L"\""});
                    }
            }
            const std::wstring entry = L"<" + kind + L" allow=\"" + word + L"\" description=\"" + DescriptionFor(kind, word) + L"\"/>";
            if (edits.empty() && permissions) edits.push_back({permissions->openEnd, permissions->openEnd, L"\n  " + entry});
            if (edits.empty()) {
                // After <meta>, the first line of the file.
                size_t after = 0;
                for (const auto &p : top->children)
                    if (p->name == L"meta") after = std::max(p->end, p->openEnd);
                const size_t eol = text.find(L'\n', after);
                after = eol == std::wstring::npos ? text.size() : eol + 1;
                edits.push_back({after, after, L"\n<permissions>\n  " + entry + L"\n</permissions>\n"});
            }
            actions.push_back(ActionJson(L"Add " + word + L" to <" + kind + L" allow>", UriOf(main), text, edits, diagnostic, true));
        } else if (code == L"unknown-attribute" && data.size() == 2 && e->parent) {
            const Attribute *a = e->Find(data[1]);
            if (!a) continue;
            // Another name the element takes, a letter or two off, as the one meant.
            if (const ElementWord *word = FindWord(Section(e->parent), e->name)) {
                std::vector<std::pair<size_t, std::wstring>> likely;
                for (const AttributeWord &w : word->attributes)
                    if (const size_t far_ = checker::WordDistance(w.name, a->name); !e->Find(w.name) && far_ <= 2) likely.emplace_back(far_, w.name);
                std::sort(likely.begin(), likely.end());
                for (size_t i = 0; i < likely.size() && i < 3; ++i)
                    actions.push_back(ActionJson(L"Change to " + likely[i].second, uri, t, {{a->nameStart, a->nameStart + a->name.size(), likely[i].second}}, diagnostic, i == 0));
            }
            actions.push_back(ActionJson(L"Remove " + a->name, uri, t, {Removal(t, *a)}, diagnostic, false));
        } else if (code == L"bare-ampersand" && at < t.size() && t[at] == L'&') {
            actions.push_back(ActionJson(L"Write &amp;", uri, t, {{at, at + 1, L"&amp;"}}, diagnostic, true));
        } else if (code == L"unquoted") {
            for (const Attribute &a : e->attributes)
                if (a.valueStart == at && !a.braced && a.valueEnd > a.valueStart)
                    actions.push_back(ActionJson(L"Put the value in quotes", uri, t, {{a.valueStart, a.valueStart, L"\""}, {a.valueEnd, a.valueEnd, L"\""}}, diagnostic, true));
        } else if (code == L"renamed" && data.size() == 2) {
            const size_t found = t.find(data[0], at);
            if (found != std::wstring::npos && found < std::max(e->openEnd, at + 1))
                actions.push_back(ActionJson(L"Change to " + data[1], uri, t, {{found, found + data[0].size(), data[1]}}, diagnostic, true));
        } else if (code == L"meta-format") {
            for (const auto &p : root->children) {
                if (p->name != L"meta") continue;
                const Attribute *format = p->Find(L"format");
                actions.push_back(ActionJson(L"Write format=\"2\"", uri, t,
                                             {format ? Edit{format->valueStart, format->valueEnd, L"2"} : Edit{p->nameEnd, p->nameEnd, L" format=\"2\""}}, diagnostic, true));
                break;
            }
        } else if (code == L"no-meta") {
            const std::wstring name = project.root.empty() ? L"Component" : project.root.filename().wstring();
            actions.push_back(ActionJson(L"Start the file with <meta>", uri, t, {{0, 0, L"<meta format=\"2\" name=\"" + name + L"\"/>\n"}}, diagnostic, true));
        }
    }
    return L"[" + Join(actions, L",") + L"]";
}

// --- outline ------------------------------------------------------------------------------------

namespace {

void Symbol(json::Writer *w, const std::wstring &t, const std::wstring &name, const std::wstring &detail, int kind, const Element &e,
            const std::function<void(json::Writer *)> &children = nullptr) {
    const Position a = PositionOf(t, e.start), b = PositionOf(t, std::max(e.end, e.openEnd));
    const Position sa = PositionOf(t, e.start + 1), sb = PositionOf(t, e.nameEnd);
    w->BeginObject().Member(L"name", name.empty() ? L"<" + e.name + L">" : name);
    if (!detail.empty()) w->Member(L"detail", detail);
    w->Member(L"kind", kind);
    auto range = [w](const wchar_t *key, Position x, Position y) {
        w->Key(key).BeginObject();
        w->Key(L"start").BeginObject().Member(L"line", x.line).Member(L"character", x.character).EndObject();
        w->Key(L"end").BeginObject().Member(L"line", y.line).Member(L"character", y.character).EndObject();
        w->EndObject();
    };
    range(L"range", a, b);
    range(L"selectionRange", sa, sb);
    if (children) {
        w->Key(L"children").BeginArray();
        children(w);
        w->EndArray();
    }
    w->EndObject();
}

void SettingSymbols(json::Writer *w, const std::wstring &t, const Element &e) {
    for (const auto &child : e.children) {
        const std::wstring id = child->Get(L"id");
        if (id.empty()) {
            SettingSymbols(w, t, *child);  // an <option>: its settings, at its level
            continue;
        }
        const bool group = child->name == L"group";
        Symbol(w, t, id, L"<" + child->name + L">" + (child->Get(L"label").empty() ? L"" : L" " + child->Get(L"label")),
               group ? kSymNamespace : kSymProperty, *child, [&](json::Writer *inner) { SettingSymbols(inner, t, *child); });
    }
}

}  // namespace

std::wstring Service::Symbols(const Document &d) const {
    const std::wstring &t = d.text;
    const auto root = Scan(t);
    json::Writer w;
    w.BeginArray();
    for (const auto &top : root->children) {
        const Element &e = *top;
        if (e.name == L"meta") {
            Symbol(&w, t, L"meta", e.Get(L"name"), kSymFile, e);
        } else if (e.name == L"settings") {
            Symbol(&w, t, L"settings", L"", kSymNamespace, e, [&](json::Writer *inner) { SettingSymbols(inner, t, e); });
        } else if (e.name == L"feed" || e.name == L"store" || e.name == L"var" || e.name == L"permissions" || e.name == L"namespace" ||
                   e.name == L"strings" || e.name == L"properties") {
            Symbol(&w, t, e.name, e.Get(L"name"), e.name == L"namespace" ? kSymNamespace : kSymStruct, e, [&](json::Writer *inner) {
                for (const auto &child : e.children) {
                    const std::wstring name = !child->Get(L"id").empty() ? child->Get(L"id") : child->Get(L"name");
                    const int kind = child->name == L"event" ? kSymEvent : child->name == L"action" ? kSymFunction : kSymField;
                    Symbol(inner, t, name.empty() ? L"<" + child->name + L">" : name, L"<" + child->name + L">", kind, *child);
                }
            });
        } else if (e.name == L"fetch" || e.name == L"signal") {
            const std::wstring name = !e.Get(L"id").empty() ? e.Get(L"id") : e.Get(L"name");
            Symbol(&w, t, e.name + (name.empty() ? L"" : L" " + name), L"", kSymEvent, e);
        } else if (e.name == L"script") {
            Symbol(&w, t, e.Get(L"context") == L"service" ? L"script (background)" : L"script (interface)", L"", kSymModule, e);
        } else if (e.name == L"style") {
            Symbol(&w, t, L"style", L"", kSymObject, e, [&](json::Writer *inner) {
                for (const auto &[name, at] : StyleClasses(t, *root)) {
                    Element rule;
                    rule.start = at - 1;
                    rule.nameEnd = at + name.size();
                    rule.openEnd = rule.end = rule.nameEnd;
                    Symbol(inner, t, L"." + name, L"", kSymClass, rule);
                }
            });
        } else if (e.name == L"import") {
            Symbol(&w, t, L"import " + e.Get(L"file"), L"", kSymFile, e);
        } else {
            const std::wstring label = e.Get(L"label"), cls = e.Get(L"class");
            Symbol(&w, t, e.name + (cls.empty() ? L"" : L"." + cls), label, kSymObject, e);
        }
    }
    w.EndArray();
    return w.text();
}

}  // namespace animelogon::lsp
