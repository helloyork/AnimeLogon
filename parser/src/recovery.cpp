#include "recovery.h"

#include <algorithm>

#include "lspsource.h"

namespace animelogon::checker {

namespace {

constexpr size_t npos = std::wstring::npos;

bool Space(wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; }
bool WordChar(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_' || c == L'-'; }

// Writes spaces over [begin, end) of `text`, its line breaks kept; whether anything but white space was there.
bool Blank(std::wstring *text, size_t begin, size_t end) {
    end = std::min(end, text->size());
    bool any = false;
    for (size_t i = begin; i < end; ++i) {
        wchar_t &c = (*text)[i];
        if (c == L'\n' || c == L'\r') continue;
        if (!Space(c)) any = true;
        c = L' ';
    }
    return any;
}

void LineAround(const std::wstring &t, size_t at, size_t *start, size_t *end) {
    const size_t before = at == 0 ? npos : t.rfind(L'\n', at - 1);
    *start = before == npos ? 0 : before + 1;
    const size_t after = t.find(L'\n', at);
    *end = after == npos ? t.size() : after;
}

// The offset of `line` (from 1) and `column` (from 1, 0 when not known) in `t`. At the start of a line
// (the column unknown, or nothing but white space before it) a refusal is about what the line starts
// with, so the place moves past that white space.
size_t Place(const std::wstring &t, int line, int column) {
    size_t lineStart = 0;
    for (int l = 1; l < line; ++l) {
        const size_t nl = t.find(L'\n', lineStart);
        if (nl == npos) return t.size();
        lineStart = nl + 1;
    }
    size_t lineEnd = t.find(L'\n', lineStart);
    if (lineEnd == npos) lineEnd = t.size();
    size_t at = std::min(lineStart + static_cast<size_t>(column > 0 ? column - 1 : 0), lineEnd);
    if (std::all_of(t.begin() + static_cast<std::ptrdiff_t>(lineStart), t.begin() + static_cast<std::ptrdiff_t>(at), Space))
        while (at < lineEnd && Space(t[at])) ++at;
    return at;
}

size_t Extent(const lsp::Element &e) { return std::max(e.end, e.openEnd); }

// The innermost element whose extent holds `at`, the '<' of its start tag included; null at the top level.
const lsp::Element *Holding(const lsp::Element &e, size_t at) {
    for (const auto &c : e.children)
        if (c->start <= at && at < Extent(*c)) {
            const lsp::Element *inner = Holding(*c, at);
            return inner ? inner : c.get();
        }
    return nullptr;
}

// Every element whose start tag begins in [from, to), in the order they are written.
void StartingIn(const lsp::Element &e, size_t from, size_t to, std::vector<const lsp::Element *> *out) {
    for (const auto &c : e.children) {
        if (c->start >= to) return;
        if (c->start >= from) out->push_back(c.get());
        StartingIn(*c, from, to, out);
    }
}

// Past an attribute as written: its closing quote or brace, or its name when it has no value.
size_t AttributeEnd(const std::wstring &t, const lsp::Attribute &a) {
    const size_t pastName = a.nameStart + a.name.size();
    if (a.valueStart == pastName && a.valueEnd == pastName) return pastName;  // no value written
    if (a.valueEnd < t.size() && (t[a.valueEnd] == L'}' || t[a.valueEnd] == L'"' || t[a.valueEnd] == L'\'')) return a.valueEnd + 1;
    return std::max(a.valueEnd, pastName);
}

// Whether `words` hold `word` whole: not inside a longer name.
bool HasWord(const std::wstring &words, const std::wstring &word) {
    if (word.empty()) return false;
    for (size_t at = words.find(word); at != npos; at = words.find(word, at + 1)) {
        const bool before = at > 0 && WordChar(words[at - 1]);
        const bool after = at + word.size() < words.size() && WordChar(words[at + word.size()]);
        if (!before && !after) return true;
    }
    return false;
}

// Whether a refusal's words name `attribute` of `e`, as the readers write them: "<slider has no attribute
// maxx", "<slider step> ...", "<slider step=\"x\">", "the attribute step ...", "<div> takes color in CSS".
bool Names(const std::wstring &m, const lsp::Element &e, const std::wstring &attribute) {
    if (attribute.empty()) return false;
    for (const std::wstring &form : {L"<" + e.name + L" " + attribute + L">", L"<" + e.name + L" " + attribute + L"=",
                                     L"<" + e.name + L" " + attribute + L" ", L" " + attribute + L" in CSS"})
        if (m.find(form) != npos) return true;
    for (const std::wstring &lead : {std::wstring(L"attribute "), std::wstring(L"attribute: ")})
        for (size_t at = m.find(lead + attribute); at != npos; at = m.find(lead + attribute, at + 1)) {
            const size_t past = at + lead.size() + attribute.size();
            if (past >= m.size() || !WordChar(m[past])) return true;
        }
    return false;
}

// The block a delimiter belongs to: "if" for {#if ...}, {:else} or {/if}; empty for an expression.
std::wstring BlockName(const std::wstring &t, size_t open, wchar_t *mark) {
    size_t i = open + 1;
    while (i < t.size() && Space(t[i])) ++i;
    *mark = i < t.size() ? t[i] : 0;
    if (*mark != L'#' && *mark != L'/' && *mark != L':') return L"";
    std::wstring name;
    for (++i; i < t.size() && WordChar(t[i]); ++i) name += t[i];
    return name;
}

// Whether an element is a declaration rather than what is drawn: at the top level (but a panel), or a
// permission or an action of the namespace. A refusal naming one that was set aside whole is an echo.
bool Declaration(const lsp::Element &e) {
    if (e.parent && !e.parent->parent) return e.name != L"div" && e.name != L"style";
    const std::wstring section = lsp::Section(&e);
    return section == L"permissions" || section == L"namespace";
}

}  // namespace

bool Recovery::SetAside(const std::wstring &file, std::wstring *text, int line, int column, const std::wstring &message) {
    std::wstring &t = *text;
    const size_t at = Place(t, line, column);
    size_t lineStart = 0, lineEnd = 0;
    LineAround(t, at, &lineStart, &lineEnd);
    const auto root = lsp::Scan(t);

    // An end tag that closes nothing open: the tag alone.
    if (t.compare(at, 2, L"</") == 0) {
        const size_t gt = t.find(L'>', at);
        if (Blank(&t, at, gt == npos || gt > lineEnd ? lineEnd : gt + 1)) return any_ = true;
    }

    const lsp::Element *holding = Holding(*root, at);
    // An attribute: the one the place is in; else one the refusal names, of the element there or of another
    // whose start tag begins on the line (the readers say where a declaration's line starts).
    std::vector<const lsp::Element *> tags;
    if (holding && at < holding->openEnd) tags.push_back(holding);
    std::vector<const lsp::Element *> onLine;
    StartingIn(*root, lineStart, lineEnd, &onLine);
    for (const lsp::Element *e : onLine)
        if (std::find(tags.begin(), tags.end(), e) == tags.end()) tags.push_back(e);
    for (const bool byPlace : {true, false})
        for (const lsp::Element *e : tags)
            for (const lsp::Attribute &a : e->attributes) {
                const size_t end = AttributeEnd(t, a);
                if (byPlace ? !(a.nameStart <= at && at < end) : !Names(message, *e, a.name)) continue;
                const std::wstring value = a.value;
                if (!Blank(&t, a.nameStart, end)) continue;
                auto &list = tags_[file];
                auto tag = std::find_if(list.begin(), list.end(), [&](const Tag &g) { return g.start == e->start; });
                if (tag == list.end()) tag = list.insert(list.end(), Tag{e->start, e->openEnd, {}});
                tag->attributes.insert(a.name);
                if ((a.name == L"id" || a.name == L"name") && !a.braced && !value.empty() && std::all_of(value.begin(), value.end(), WordChar))
                    names_.insert(value);
                return any_ = true;
            }

    if (holding && at >= holding->openEnd) {
        const size_t contentEnd = lsp::ContentEnd(t, *holding);
        if (holding->name == L"style") {
            // The rule of the style sheet it is in.
            const size_t before = at == 0 ? npos : t.rfind(L'}', at - 1);
            const size_t from = before == npos || before < holding->openEnd ? holding->openEnd : before + 1;
            const size_t close = t.find(L'}', at);
            if (Blank(&t, from, close == npos || close >= contentEnd ? contentEnd : close + 1)) return any_ = true;
        } else if (holding->name != L"script") {
            // The expression it is in, or the delimiter of a block: {#if ...} with its {:else} and its {/if}.
            const auto groups = lsp::Groups(t, *holding);
            for (size_t g = 0; g < groups.size(); ++g) {
                const auto [open, close] = groups[g];
                if (at < open || at > close) continue;
                wchar_t mark = 0;
                const std::wstring block = BlockName(t, open, &mark);
                bool any = Blank(&t, open, close + 1);
                if (mark == L'#' && !block.empty()) {
                    int depth = 1;
                    for (size_t k = g + 1; k < groups.size() && depth > 0; ++k) {
                        wchar_t m = 0;
                        if (BlockName(t, groups[k].first, &m) != block) continue;
                        if (m == L'#') ++depth;
                        else if (m == L'/') --depth;
                        if (depth == 0 || (m == L':' && depth == 1)) any = Blank(&t, groups[k].first, groups[k].second + 1) || any;
                    }
                }
                if (any) return any_ = true;
                break;
            }
        }
    }

    // The element, or the one holding it when nothing of it is left.
    for (const lsp::Element *e = holding; e && e != root.get(); e = e->parent) {
        // What it declares is gone with it: what later refusals say of that is an echo.
        std::vector<const lsp::Element *> inside = {e};
        StartingIn(*e, e->start + 1, Extent(*e), &inside);
        std::vector<std::wstring> named, declared;
        for (const lsp::Element *x : inside) {
            for (const wchar_t *attribute : {L"id", L"name"})
                if (const lsp::Attribute *a = x->Find(attribute); a && !a->braced && !a->value.empty() &&
                                                                  std::all_of(a->value.begin(), a->value.end(), WordChar))
                    named.push_back(a->value);
            if (Declaration(*x)) declared.push_back(x->name);
        }
        if (!Blank(&t, e->start, Extent(*e))) continue;
        names_.insert(named.begin(), named.end());
        elements_.insert(declared.begin(), declared.end());
        return any_ = true;
    }
    // Text at the top level: the rest of its line.
    if (!holding && Blank(&t, at, lineEnd)) return any_ = true;
    return false;
}

bool Recovery::Echoes(const std::wstring &file, const std::wstring &text, int line, int column, const std::wstring &message) const {
    if (!any_) return false;
    const size_t at = Place(text, line, column);
    size_t lineStart = 0, lineEnd = 0;
    LineAround(text, at, &lineStart, &lineEnd);
    if (const auto list = tags_.find(file); list != tags_.end())
        for (const Tag &g : list->second)
            if ((g.start <= at && at < g.end) || (g.start >= lineStart && g.start < lineEnd))
                for (const std::wstring &attribute : g.attributes)
                    if (HasWord(message, attribute)) return true;
    // (A name of one letter would be found in too many words to tell.)
    for (const std::wstring &name : names_)
        if (name.size() > 1 && HasWord(message, name)) return true;
    for (const std::wstring &element : elements_)
        for (const wchar_t after : {L' ', L'>', L'/'})
            if (message.find(L"<" + element + after) != npos) return true;
    return false;
}

}  // namespace animelogon::checker
