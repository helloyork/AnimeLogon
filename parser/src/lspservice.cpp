#include "lspservice.h"

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <functional>
#include <iterator>

#include "animelogon/alc.h"
#include "animelogon/components.h"
#include "animelogon/css.h"
#include "animelogon/text.h"
#include "checker.h"
#include "lspsource.h"
#include "project.h"

namespace fs = std::filesystem;

namespace animelogon::lsp {

namespace {

// The protocol's numbers for kinds of completion item, of symbol, and of diagnostic severity.
enum ItemKind { kMethod = 2, kFunction = 3, kField = 5, kVariable = 6, kClass = 7, kModule = 9, kProperty = 10, kValue = 12,
                kKeyword = 14, kFile = 17, kEnumMember = 20, kStruct = 22, kEvent = 23 };
enum SymbolKind { kSymFile = 1, kSymModule = 2, kSymNamespace = 3, kSymClass = 5, kSymProperty = 7, kSymField = 8,
                  kSymFunction = 12, kSymVariable = 13, kSymObject = 19, kSymKey = 20, kSymStruct = 23, kSymEvent = 24 };
constexpr int kInvalidParams = -32602, kMethodNotFound = -32601, kNotInitialized = -32002;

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

// The range a diagnostic marks: the word (or the tag) at its column, or the line's text without its
// indentation when it has no column.
std::wstring DiagnosticRange(const std::wstring &text, int line, int column) {
    if (line <= 0) return RangeJson(text, 0, 0);
    const size_t lineStart = OffsetOf(text, {line - 1, 0});
    size_t lineEnd = text.find(L'\n', lineStart);
    if (lineEnd == std::wstring::npos) lineEnd = text.size();
    if (lineEnd > lineStart && text[lineEnd - 1] == L'\r') --lineEnd;
    if (column <= 0) {
        size_t s = lineStart;
        while (s < lineEnd && (text[s] == L' ' || text[s] == L'\t')) ++s;
        return RangeJson(text, s, std::max(s, lineEnd));
    }
    const size_t s = std::min(lineStart + (size_t)column - 1, lineEnd);
    size_t e = s;
    if (e < lineEnd && text[e] == L'<') ++e;
    if (e < lineEnd && text[e] == L'/') ++e;
    while (e < lineEnd && (iswalnum(text[e]) || text[e] == L'_' || text[e] == L'-' || text[e] == L':' || text[e] == L'.')) ++e;
    if (e == s) e = std::min(s + 1, lineEnd);
    return RangeJson(text, s, e);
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
    std::wstring sort;  // sorts before those without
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
    std::vector<std::wstring> out;
    std::set<std::wstring> now;
    auto uriFor = [this](const fs::path &file) {
        for (const auto &[uri, d] : documents_)
            if (Same(d.path, file)) return uri;
        return UriOf(file);
    };
    for (const auto &[file, items] : byFile) {
        const std::wstring text = TextOf(file);
        const std::wstring uri = uriFor(file);
        now.insert(uri);
        std::wstring list;
        for (const Placed &i : items) {
            if (!list.empty()) list += L",";
            list += L"{\"range\":" + DiagnosticRange(text, i.line, i.column) + L",\"severity\":" + std::to_wstring(SeverityNumber(i.severity)) +
                    L",\"source\":\"AnimeLogon\",\"message\":" + Quote(i.message) + L"}";
        }
        out.push_back(L"{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":" + Quote(uri) +
                      L",\"diagnostics\":[" + list + L"]}}");
    }
    for (const std::wstring &uri : published_[p.root])
        if (!now.count(uri))
            out.push_back(L"{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":" + Quote(uri) +
                          L",\"diagnostics\":[]}}");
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
    const bool asks = method == L"textDocument/completion" || method == L"textDocument/hover" || method == L"textDocument/definition" ||
                      method == L"textDocument/documentSymbol";
    if (asks) {
        const auto it = documents_.find(params[L"textDocument"][L"uri"].Str());
        if (it == documents_.end()) return {Error(id, kInvalidParams, L"the document is not open")};
        const Document &d = it->second;
        // Only component.alc and the .alc files it imports are read here; other files get nothing.
        if (_wcsicmp(d.path.extension().c_str(), L".alc") != 0) return {Result(id, method == L"textDocument/completion" ? L"[]" : L"null")};
        if (method == L"textDocument/completion") return {Result(id, Complete(d, params))};
        if (method == L"textDocument/hover") return {Result(id, Hover(d, params))};
        if (method == L"textDocument/definition") return {Result(id, Definition(d, params))};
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
            if (c.attribute == L"class") {
                for (const auto &[name, at] : StyleClasses(t, *root)) items.push_back({name, kClass});
            } else if (c.attribute == L"category" && c.tag == L"meta") {
                for (const wchar_t *k : kComponentCategories) items.push_back({k, kEnumMember});
            } else if (c.attribute == L"context" && c.tag == L"script") {
                items.push_back({L"service", kEnumMember, L"the background script"});
            } else if (c.attribute == L"lang" && c.tag == L"script") {
                items.push_back({L"lua", kEnumMember});
            } else if ((c.attribute == L"src" || c.attribute == L"preview" || c.attribute == L"file") && project.kind == ::alc::ProjectKind::Component) {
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
            const std::vector<Declared> declared = Declarations(*root);
            if (c.chain.empty()) {
                const auto &roots = c.where == Where::Script ? alc::ReservedNames() : alc::DataRoots();
                for (const std::wstring &r : roots) {
                    const auto o = docs_.objects.find(r);
                    items.push_back({r, iswupper(r[0]) ? kModule : kFunction, L"", o != docs_.objects.end() ? Plain(o->second) : L""});
                }
                if (c.where == Where::Expression) items.push_back({L"t", kFunction, L"t(\"text\"): the component's own words, translated"});
                // A panel's own box and the pointer over it, read only inside a panel.
                if (c.where == Where::Expression && Section(c.element) == L"markup")
                    for (const wchar_t *r : {L"Panel", L"Pointer"}) items.push_back({r, kModule});
                for (const Declared &v : declared)
                    if (v.path == v.id) items.push_back({v.id, kVariable, L"<var> " + v.kind});
                break;
            }
            const std::wstring prefix = Join(c.chain, L".") + L".";
            if (c.chain[0] == L"Settings" || c.chain[0] == L"Feed" || c.chain[0] == L"Store") {
                for (const Declared &v : declared) {
                    if (v.path.rfind(prefix, 0) != 0) continue;
                    const std::wstring rest = v.path.substr(prefix.size());
                    if (rest.find(L'.') != std::wstring::npos) continue;
                    items.push_back({rest, v.kind == L"group" ? kModule : kField, L"<" + v.kind + L">" + (v.label.empty() ? L"" : L" " + v.label),
                                     DeclaredMarkdown(v)});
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
    if (e->parent && offset > e->start && offset <= e->nameEnd) {
        const std::wstring section = Section(e->parent);
        const ElementDoc *doc = FindElement(docs_, TableOf(section), e->name);
        if (!doc && (section.empty() || section == L"markup")) doc = FindElement(docs_, L"markup-elements", e->name);
        if (!doc) doc = FindElement(docs_, L"index-parts", e->name);
        return doc ? HoverJson(t, e->start + 1, e->nameEnd, ElementMarkdown(*doc)) : L"null";
    }
    const Word w = WordAt(t, offset);
    if (w.text.empty()) return L"null";
    const Context c = ContextAt(t, *root, w.end);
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
    const std::wstring path = Join(w.chain, L".") + L"." + w.text;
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
    if (!v || !v->element) return L"null";
    const Attribute *id = v->element->Find(L"id");
    return id ? here(id->valueStart, id->valueEnd) : here(v->element->start, v->element->openEnd);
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
