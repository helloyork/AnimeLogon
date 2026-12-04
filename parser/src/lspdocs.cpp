#include "lspdocs.h"

#include <algorithm>
#include <sstream>

#include "animelogon/text.h"

namespace animelogon::lsp {

namespace {

std::wstring Trim(const std::wstring &s) {
    const size_t a = s.find_first_not_of(L" \t\r");
    if (a == std::wstring::npos) return L"";
    return s.substr(a, s.find_last_not_of(L" \t\r") - a + 1);
}

// A table row's cells, the first and last (outside the bars) dropped. A bar in backticks is a cell's.
std::vector<std::wstring> Cells(const std::wstring &line) {
    std::vector<std::wstring> cells;
    std::wstring cell;
    bool code = false;
    for (size_t i = 1; i < line.size(); ++i) {
        const wchar_t c = line[i];
        if (c == L'`') code = !code;
        if (c == L'|' && !code) {
            cells.push_back(Trim(cell));
            cell.clear();
            continue;
        }
        cell += c;
    }
    return cells;
}

// What is in backticks in `cell`, in order.
std::vector<std::wstring> Quoted(const std::wstring &cell) {
    std::vector<std::wstring> out;
    for (size_t i = cell.find(L'`'); i != std::wstring::npos;) {
        const size_t close = cell.find(L'`', i + 1);
        if (close == std::wstring::npos) break;
        out.push_back(cell.substr(i + 1, close - i - 1));
        i = cell.find(L'`', close + 1);
    }
    return out;
}

bool Letter(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z'); }

// The element a written tag names: "<script lang=...>" gives "script", "<http url>" "http".
std::wstring TagName(const std::wstring &written) {
    if (written.size() < 2 || written[0] != L'<' || !Letter(written[1])) return L"";
    size_t e = 1;
    while (e < written.size() && (Letter(written[e]) || (written[e] >= L'0' && written[e] <= L'9') || written[e] == L'-')) ++e;
    return written.substr(1, e - 1);
}

const wchar_t *const kElementTables[] = {L"index-parts",         L"markup-elements", L"settings-kinds", L"settings-ready-made",
                                         L"data-feed",           L"data-store",      L"permissions-permissions"};

}  // namespace

std::wstring Plain(const std::wstring &markdown) {
    std::wstring out;
    for (size_t i = 0; i < markdown.size(); ++i) {
        if (markdown[i] == L'[') {
            const size_t close = markdown.find(L"](", i);
            const size_t end = close == std::wstring::npos ? close : markdown.find(L')', close);
            if (close != std::wstring::npos && end != std::wstring::npos && markdown.find(L'\n', i) > end) {
                out += markdown.substr(i + 1, close - i - 1);
                i = end;
                continue;
            }
        }
        out += markdown[i];
    }
    return out;
}

Docs ReadDocs(const std::string &format2, const std::string &cssText) {
    Docs d;
    {
        std::wistringstream in(FromUtf8(format2));
        std::wstring line, anchor, object;
        // In Runtime data, outside a part of an object's fields (Time.at's, under a ####).
        bool runtime = false, fields = false, header = true;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == L'\r') line.pop_back();
            if (line.rfind(L"<a id=\"", 0) == 0) {
                anchor = line.substr(7, line.find(L'"', 7) - 7);
                continue;
            }
            if (line.rfind(L"## ", 0) == 0) {
                runtime = fields = anchor == L"runtime-data";
                object.clear();
                continue;
            }
            if (line.rfind(L"### ", 0) == 0) {
                // "### Time" is one object's, whose rows name its fields alone; "### Battery and Power"
                // is several objects', whose rows name each field with its object.
                object.clear();
                fields = runtime;
                const std::wstring name = Trim(line.substr(4));
                if (runtime && !name.empty() && std::all_of(name.begin(), name.end(), Letter)) object = name;
                continue;
            }
            if (line.rfind(L"#### ", 0) == 0) {
                object.clear();
                fields = false;  // a part of an object's fields (Time.at's), not the object's own
                continue;
            }
            if (line.rfind(L"|", 0) != 0) {
                header = true;
                // The words between an object's heading and its table.
                if (!object.empty() && !Trim(line).empty() && !d.objects.count(object) && !d.fields.count(object))
                    d.objects[object] = Trim(line);
                continue;
            }
            if (header) {
                header = false;  // a table's first row names its columns
                continue;
            }
            if (line.rfind(L"|---", 0) == 0 || line.rfind(L"| ---", 0) == 0) continue;
            const std::vector<std::wstring> cells = Cells(line);
            if (cells.size() < 2) continue;
            if (fields) {
                for (const std::wstring &q : Quoted(cells[0])) {
                    std::wstring owner = object, name = q.substr(0, q.find(L'(')), written = q;
                    const size_t dot = name.find(L'.');
                    if (dot != std::wstring::npos) {
                        owner = name.substr(0, dot);
                        name = name.substr(dot + 1);
                        written = q.substr(dot + 1);
                    }
                    const auto ident = [](wchar_t c) { return Letter(c) || (c >= L'0' && c <= L'9') || c == L'_'; };
                    if (owner.empty() || name.empty() || !std::all_of(name.begin(), name.end(), ident) || !std::all_of(owner.begin(), owner.end(), ident))
                        continue;
                    d.fields[owner].push_back({name, written, cells[1]});
                }
                continue;
            }
            if (std::find(std::begin(kElementTables), std::end(kElementTables), anchor) == std::end(kElementTables)) continue;
            for (const std::wstring &q : Quoted(cells[0])) {
                const std::wstring name = TagName(q);
                if (name.empty()) continue;
                std::vector<ElementDoc> &table = d.elements[anchor];
                const auto same = std::find_if(table.begin(), table.end(), [&](const ElementDoc &e) { return e.name == name; });
                // Two rows of one element (the two kinds of <script>) are told in one description.
                if (same != table.end()) {
                    same->summary += L"\n\n" + q + L": " + cells[1];
                    continue;
                }
                table.push_back({name, q, cells[1], cells.size() > 2 ? cells[2] : L""});
            }
        }
    }
    {
        std::wistringstream in(FromUtf8(cssText));
        std::wstring line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == L'\r') line.pop_back();
            if (line.rfind(L"| `", 0) != 0) continue;
            const std::vector<std::wstring> cells = Cells(line);
            if (cells.size() < 3) continue;
            const std::vector<std::wstring> names = Quoted(cells[0]);
            if (names.empty()) continue;
            CssDoc doc;
            doc.inherited = cells[1] == L"yes";
            doc.eases = cells[2] == L"yes";
            doc.notes = cells.size() > 3 ? cells[3] : L"";
            for (const std::wstring &v : Quoted(doc.notes))
                if (!v.empty() && std::all_of(v.begin(), v.end(), [](wchar_t c) { return Letter(c) || c == L'-'; })) doc.values.push_back(v);
            for (const std::wstring &n : names) d.css[n] = doc;
        }
    }
    return d;
}

std::wstring TableOf(const std::wstring &section) {
    if (section.empty()) return L"index-parts";
    if (section == L"settings") return L"settings-kinds";
    if (section == L"properties") return L"settings-ready-made";
    if (section == L"feed") return L"data-feed";
    if (section == L"store" || section == L"var") return L"data-store";
    if (section == L"permissions") return L"permissions-permissions";
    if (section == L"markup") return L"markup-elements";
    return L"";
}

const ElementDoc *FindElement(const Docs &docs, const std::wstring &table, const std::wstring &name) {
    const auto t = docs.elements.find(table);
    if (t == docs.elements.end()) return nullptr;
    for (const ElementDoc &e : t->second)
        if (e.name == name) return &e;
    return nullptr;
}

}  // namespace animelogon::lsp
