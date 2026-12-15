#include "lspsource.h"

#include <algorithm>
#include <cwctype>
#include <iterator>

#include "animelogon/alc.h"

namespace animelogon::lsp {

namespace {

bool NameStart(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z'); }
bool NameChar(wchar_t c) { return NameStart(c) || (c >= L'0' && c <= L'9') || c == L'_' || c == L'-' || c == L':' || c == L'.'; }
bool Space(wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; }
bool IdentChar(wchar_t c) { return NameStart(c) || (c >= L'0' && c <= L'9') || c == L'_'; }
bool WordChar(wchar_t c) { return IdentChar(c) || c == L'-'; }

// Elements that hold nothing and need no end tag, as in HTML; and the two whose content is not markup.
bool Void(const std::wstring &name) { return name == L"br" || name == L"img" || name == L"input" || name == L"meta" || name == L"import"; }
bool Raw(const std::wstring &name) { return name == L"style" || name == L"script"; }

// Past the string literal starting at `at` (its quote), or the end.
size_t SkipString(const std::wstring &t, size_t at, size_t end) {
    const wchar_t q = t[at];
    for (size_t i = at + 1; i < end; ++i) {
        if (t[i] == L'\\') {
            ++i;
            continue;
        }
        if (t[i] == q) return i + 1;
    }
    return end;
}

// The '}' matching the '{' at `at`, string literals inside skipped; npos when there is none before `end`.
size_t MatchBrace(const std::wstring &t, size_t at, size_t end) {
    int depth = 0;
    for (size_t i = at; i < end;) {
        const wchar_t c = t[i];
        if (c == L'"' || c == L'\'') {
            i = SkipString(t, i, end);
            continue;
        }
        if (c == L'{') ++depth;
        if (c == L'}' && --depth == 0) return i;
        ++i;
    }
    return std::wstring::npos;
}

// Reads a start tag's attributes from `i` (past the name) into `e`, up to its '>' or "/>", or to a '<'
// or the end where it breaks off.
void ReadAttributes(const std::wstring &t, size_t i, Element *e) {
    const size_t n = t.size();
    for (;;) {
        while (i < n && Space(t[i])) ++i;
        if (i >= n) {
            e->openEnd = n;
            return;
        }
        if (t[i] == L'>') {
            e->tagComplete = true;
            e->openEnd = i + 1;
            return;
        }
        if (t.compare(i, 2, L"/>") == 0) {
            e->tagComplete = e->selfClosed = true;
            e->openEnd = i + 2;
            return;
        }
        if (t[i] == L'<') {
            e->openEnd = i;
            return;
        }
        Attribute a;
        a.nameStart = i;
        while (i < n && !Space(t[i]) && t[i] != L'=' && t[i] != L'>' && t[i] != L'<' && t.compare(i, 2, L"/>") != 0) a.name += t[i++];
        if (a.name.empty()) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < n && Space(t[j])) ++j;
        if (j < n && t[j] == L'=') {
            ++j;
            while (j < n && Space(t[j])) ++j;
            if (j < n && (t[j] == L'"' || t[j] == L'\'')) {
                // A quoted value may hold {expressions}, and they may hold strings in either quote.
                const wchar_t q = t[j];
                a.valueStart = j + 1;
                int depth = 0;
                size_t k = j + 1;
                while (k < n) {
                    const wchar_t c = t[k];
                    if (depth > 0 && (c == L'"' || c == L'\'')) {
                        k = SkipString(t, k, n);
                        continue;
                    }
                    if (c == L'{') ++depth;
                    if (c == L'}' && depth > 0) --depth;
                    if (depth == 0 && (c == q || c == L'<' || c == L'>')) break;
                    ++k;
                }
                a.valueEnd = k;
                a.value = t.substr(a.valueStart, k - a.valueStart);
                i = k < n && t[k] == q ? k + 1 : k;
            } else if (j < n && t[j] == L'{') {
                a.braced = true;
                a.valueStart = j + 1;
                const size_t close = MatchBrace(t, j, n);
                a.valueEnd = close == std::wstring::npos ? n : close;
                a.value = t.substr(a.valueStart, a.valueEnd - a.valueStart);
                i = close == std::wstring::npos ? n : close + 1;
            } else {
                a.valueStart = j;
                while (j < n && !Space(t[j]) && t[j] != L'>' && t[j] != L'<' && t.compare(j, 2, L"/>") != 0) ++j;
                a.valueEnd = j;
                a.value = t.substr(a.valueStart, j - a.valueStart);
                i = j;
            }
        } else {
            a.valueStart = a.valueEnd = i;
        }
        e->attributes.push_back(std::move(a));
    }
}

}  // namespace

size_t OffsetOf(const std::wstring &text, Position p) {
    size_t at = 0;
    for (int line = 0; line < p.line; ++line) {
        const size_t nl = text.find(L'\n', at);
        if (nl == std::wstring::npos) return text.size();
        at = nl + 1;
    }
    size_t lineEnd = text.find(L'\n', at);
    if (lineEnd == std::wstring::npos) lineEnd = text.size();
    return std::min(at + (size_t)std::max(p.character, 0), lineEnd);
}

Position PositionOf(const std::wstring &text, size_t offset) {
    offset = std::min(offset, text.size());
    Position p;
    size_t lineStart = 0;
    for (size_t i = 0; i < offset; ++i)
        if (text[i] == L'\n') {
            ++p.line;
            lineStart = i + 1;
        }
    p.character = (int)(offset - lineStart);
    return p;
}

const Attribute *Element::Find(const std::wstring &attribute) const {
    for (const Attribute &a : attributes)
        if (a.name == attribute) return &a;
    return nullptr;
}

std::wstring Element::Get(const std::wstring &attribute) const {
    const Attribute *a = Find(attribute);
    return a ? a->value : L"";
}

std::unique_ptr<Element> Scan(const std::wstring &t) {
    auto root = std::make_unique<Element>();
    const size_t n = t.size();
    root->end = n;
    root->tagComplete = root->ended = true;
    std::vector<Element *> open = {root.get()};
    size_t i = 0;
    while (i < n) {
        if (t.compare(i, 4, L"<!--") == 0) {
            const size_t close = t.find(L"-->", i + 4);
            i = close == std::wstring::npos ? n : close + 3;
            continue;
        }
        if (t[i] == L'<' && i + 1 < n && t[i + 1] == L'/') {
            size_t j = i + 2;
            std::wstring name;
            while (j < n && NameChar(t[j])) name += t[j++];
            while (j < n && t[j] != L'>' && t[j] != L'<') ++j;
            const size_t past = j < n && t[j] == L'>' ? j + 1 : j;
            // Closes the innermost open element of its name, and those it holds that were left open.
            for (size_t k = open.size(); k-- > 1;)
                if (open[k]->name == name) {
                    for (size_t m = open.size(); m-- > k + 1;) open[m]->end = i;
                    open[k]->end = past;
                    open[k]->ended = true;
                    open.resize(k);
                    break;
                }
            i = std::max(past, i + 2);
            continue;
        }
        if (t[i] == L'<' && i + 1 < n && NameStart(t[i + 1])) {
            auto e = std::make_unique<Element>();
            e->start = i;
            size_t j = i + 1;
            while (j < n && NameChar(t[j])) e->name += t[j++];
            e->nameEnd = j;
            ReadAttributes(t, j, e.get());
            Element *parent = open.back();
            e->parent = parent;
            Element *made = e.get();
            parent->children.push_back(std::move(e));
            if (made->selfClosed || !made->tagComplete || Void(made->name)) {
                made->end = made->openEnd;
                made->ended = made->tagComplete;
                i = std::max(made->openEnd, i + 1);
                continue;
            }
            if (Raw(made->name)) {
                const size_t close = t.find(L"</" + made->name, made->openEnd);
                if (close == std::wstring::npos) {
                    made->end = n;
                    i = n;
                } else {
                    const size_t gt = t.find(L'>', close);
                    made->end = gt == std::wstring::npos ? n : gt + 1;
                    made->ended = true;
                    i = made->end;
                }
                continue;
            }
            open.push_back(made);
            i = made->openEnd;
            continue;
        }
        if (t[i] == L'{') {
            // An expression in the markup: a '<' in it ({a < b}) starts no tag.
            const size_t close = MatchBrace(t, i, n);
            if (close != std::wstring::npos) {
                const size_t lt = t.find(L'<', i);
                // A brace never closed before the next tag is a typo in progress, not an expression.
                if (lt == std::wstring::npos || lt > close || t.find(L'\n', i) > close) {
                    i = close + 1;
                    continue;
                }
            }
        }
        ++i;
    }
    for (size_t k = 1; k < open.size(); ++k) open[k]->end = n;
    return root;
}

const Element *ElementAt(const Element &root, size_t offset) {
    for (const auto &c : root.children) {
        const bool inside = c->start < offset && (offset < c->end || (offset == c->end && !c->ended));
        if (inside) return ElementAt(*c, offset);
    }
    return &root;
}

std::wstring Section(const Element *e) {
    static const wchar_t *const kDeclarations[] = {L"settings", L"feed",   L"store", L"var",   L"permissions", L"properties",
                                                   L"namespace", L"strings", L"meta", L"fetch", L"signal"};
    for (const Element *x = e; x && x->parent; x = x->parent)
        for (const wchar_t *d : kDeclarations)
            if (x->name == d) return d;
    if (!e || !e->parent) return L"";
    return L"markup";
}

namespace {

// The identifier being typed before `offset`, and the dotted (or, in Lua, ':' joined) names before it.
void Chain(const std::wstring &t, size_t from, size_t offset, Context *c, bool lua) {
    c->start = from;
    size_t s = offset;
    while (s > from && IdentChar(t[s - 1])) --s;
    c->word = t.substr(s, offset - s);
    c->wordStart = s;
    size_t at = s;
    while (at > from && (t[at - 1] == L'.' || (lua && t[at - 1] == L':'))) {
        size_t b = at - 1;
        while (b > from && IdentChar(t[b - 1])) --b;
        if (b == at - 1) break;
        c->chain.insert(c->chain.begin(), t.substr(b, at - 1 - b));
        at = b;
    }
}

// Where in CSS: `from` is where the declarations start (past a rule's '{', or a style="..." value's
// start); `sheet` when it is the style sheet, where outside a rule's braces is a selector.
void InStyle(const std::wstring &t, size_t from, size_t offset, bool sheet, Context *c) {
    size_t start = from;
    bool inRule = !sheet;
    for (size_t i = from; i < offset; ++i) {
        if (t.compare(i, 2, L"/*") == 0) {
            const size_t close = t.find(L"*/", i + 2);
            if (close == std::wstring::npos || close + 2 > offset) {
                c->where = Where::Comment;
                return;
            }
            i = close + 1;
            start = i + 1;
            continue;
        }
        if (t[i] == L'{') inRule = true, start = i + 1;
        else if (t[i] == L'}') inRule = !sheet, start = i + 1;
        else if (t[i] == L';') start = i + 1;
    }
    if (!inRule) {
        c->where = Where::Text;
        return;
    }
    const std::wstring segment = t.substr(start, offset - start);
    const size_t colon = segment.find(L':');
    size_t s = offset;
    while (s > start && (WordChar(t[s - 1]))) --s;
    c->word = t.substr(s, offset - s);
    c->wordStart = s;
    if (colon == std::wstring::npos) {
        c->where = Where::Style;
        return;
    }
    std::wstring property = segment.substr(0, colon);
    property.erase(0, property.find_first_not_of(L" \t\r\n"));
    property.erase(property.find_last_not_of(L" \t\r\n") + 1);
    c->where = Where::StyleValue;
    c->property = property;
}

// Where in a run of markup text or an attribute value from `from` to `offset`: in an expression or
// not, a string in it ruled out.
bool InExpression(const std::wstring &t, size_t from, size_t offset, size_t *open) {
    std::vector<size_t> braces;
    wchar_t quote = 0;
    for (size_t i = from; i < offset; ++i) {
        const wchar_t c = t[i];
        if (quote) {
            if (c == L'\\') ++i;
            else if (c == quote) quote = 0;
            continue;
        }
        if (!braces.empty() && (c == L'"' || c == L'\'')) quote = c;
        else if (c == L'{') braces.push_back(i);
        else if (c == L'}' && !braces.empty()) braces.pop_back();
    }
    if (braces.empty() || quote) return false;
    *open = braces.back();
    return true;
}

}  // namespace

Context ContextAt(const std::wstring &t, const Element &root, size_t offset) {
    Context c;
    offset = std::min(offset, t.size());
    const Element *e = ElementAt(root, offset);
    c.element = e;
    const bool inTag = e->parent && offset > e->start && (offset < e->openEnd || (!e->tagComplete && offset <= e->openEnd));
    if (inTag) {
        c.tag = e->name;
        if (offset <= e->nameEnd) {
            c.where = Where::TagName;
            c.word = t.substr(e->start + 1, offset - e->start - 1);
            c.wordStart = e->start + 1;
            return c;
        }
        for (const Attribute &a : e->attributes) {
            if (a.valueEnd > a.valueStart || (a.valueStart > a.nameStart + a.name.size())) {
                if (offset >= a.valueStart && offset <= a.valueEnd && a.valueStart > a.nameStart + a.name.size()) {
                    c.attribute = a.name;
                    if (a.braced) {
                        c.where = Where::Expression;
                        Chain(t, a.valueStart, offset, &c, false);
                        return c;
                    }
                    size_t brace = 0;
                    if (InExpression(t, a.valueStart, offset, &brace)) {
                        c.where = Where::Expression;
                        Chain(t, brace + 1, offset, &c, false);
                        return c;
                    }
                    if (a.name == L"style") {
                        InStyle(t, a.valueStart, offset, false, &c);
                        return c;
                    }
                    c.where = Where::AttributeValue;
                    size_t s = offset;
                    while (s > a.valueStart && !Space(t[s - 1])) --s;
                    c.word = t.substr(s, offset - s);
                    c.wordStart = s;
                    return c;
                }
            }
            if (offset >= a.nameStart && offset <= a.nameStart + a.name.size()) {
                c.where = Where::AttributeName;
                c.word = t.substr(a.nameStart, offset - a.nameStart);
                c.wordStart = a.nameStart;
                return c;
            }
        }
        c.where = Where::AttributeName;
        size_t s = offset;
        while (s > e->nameEnd && NameChar(t[s - 1])) --s;
        c.word = t.substr(s, offset - s);
        c.wordStart = s;
        return c;
    }
    const size_t contentStart = e->parent ? e->openEnd : 0;
    if (e->name == L"style" && e->parent) {
        InStyle(t, contentStart, offset, true, &c);
        return c;
    }
    if (e->name == L"script" && e->parent) {
        c.where = Where::Script;
        c.service = e->Get(L"context") == L"service";
        // A comment to the end of the line, outside strings.
        size_t lineStart = t.rfind(L'\n', offset ? offset - 1 : 0);
        lineStart = lineStart == std::wstring::npos || lineStart < contentStart ? contentStart : lineStart + 1;
        for (size_t i = lineStart; i + 1 < offset;) {
            if (t[i] == L'"' || t[i] == L'\'') {
                const size_t past = SkipString(t, i, offset);
                if (past >= offset) return c.where = Where::Text, c;
                i = past;
                continue;
            }
            if (t[i] == L'-' && t[i + 1] == L'-') return c.where = Where::Comment, c;
            ++i;
        }
        Chain(t, contentStart, offset, &c, true);
        return c;
    }
    size_t segment = contentStart;
    for (const auto &child : e->children)
        if (child->end <= offset) segment = std::max(segment, child->end);
    const size_t comment = t.rfind(L"<!--", offset);
    if (comment != std::wstring::npos && comment >= segment) {
        const size_t close = t.find(L"-->", comment);
        if (close == std::wstring::npos || close + 3 > offset) return c.where = Where::Comment, c;
    }
    size_t s = offset;
    while (s > segment && NameChar(t[s - 1])) --s;
    if (s > segment && t[s - 1] == L'<') {
        c.where = Where::TagName;
        c.word = c.tag = t.substr(s, offset - s);
        c.wordStart = s;
        return c;
    }
    if (s > segment + 1 && t[s - 1] == L'/' && t[s - 2] == L'<') {
        c.where = Where::TagName;
        c.closing = true;
        c.word = c.tag = t.substr(s, offset - s);
        c.wordStart = s;
        return c;
    }
    size_t brace = 0;
    if (InExpression(t, segment, offset, &brace)) {
        c.where = Where::Expression;
        Chain(t, brace + 1, offset, &c, false);
        return c;
    }
    c.where = Where::Text;
    return c;
}

Word WordAt(const std::wstring &t, size_t offset) {
    Word w;
    offset = std::min(offset, t.size());
    size_t s = offset, e = offset;
    while (s > 0 && WordChar(t[s - 1])) --s;
    while (e < t.size() && WordChar(t[e])) ++e;
    w.start = s;
    w.end = e;
    w.text = t.substr(s, e - s);
    size_t at = s;
    while (at > 0 && (t[at - 1] == L'.' || t[at - 1] == L':')) {
        size_t b = at - 1;
        while (b > 0 && IdentChar(t[b - 1])) --b;
        if (b == at - 1) break;
        w.chain.insert(w.chain.begin(), t.substr(b, at - 1 - b));
        at = b;
    }
    return w;
}

namespace {

// Imports nest at most this deep, as the reader allows (alc.h kMaxImportDepth).
constexpr int kImportDepth = 8;

// The elements an <import file> stands for, or null.
const Element *Imported(const Element &e, const ImportedRoot &imported, int depth) {
    return e.name == L"import" && imported && depth < kImportDepth ? imported(e.Get(L"file")) : nullptr;
}

void Settings(const Element &e, const std::wstring &prefix, std::vector<Declared> *out, const ImportedRoot &imported, int depth) {
    for (const auto &child : e.children) {
        if (const Element *file = Imported(*child, imported, depth)) {
            Settings(*file, prefix, out, imported, depth + 1);
            continue;
        }
        std::wstring id = child->Get(L"id");
        // A ready-made group goes by its own name unless it is given an id, and holds settings as a group does.
        const bool readyMade = alc::IsReadyMade(child->name);
        if (id.empty() && readyMade) id = child->name;
        if (child->name == L"group" || readyMade) {
            if (id.empty()) continue;
            out->push_back({child->name, id, child->Get(L"label"), L"Settings." + prefix + id, child.get()});
            Settings(*child, prefix + id + L".", out, imported, depth);
            continue;
        }
        if (!id.empty()) out->push_back({child->name, id, child->Get(L"label"), L"Settings." + prefix + id, child.get()});
        // A toggle's and an option's settings are shown under it, and read at its own level.
        Settings(*child, prefix, out, imported, depth);
    }
}

void Entries(const Element &e, const std::wstring &root, std::vector<Declared> *out, const ImportedRoot &imported, int depth) {
    for (const auto &child : e.children) {
        if (const Element *file = Imported(*child, imported, depth)) {
            Entries(*file, root, out, imported, depth + 1);
            continue;
        }
        const std::wstring id = child->Get(L"id");
        if (!id.empty()) out->push_back({child->name, id, child->Get(L"label"), root.empty() ? id : root + L"." + id, child.get()});
    }
}

void TopLevel(const Element &level, std::vector<Declared> *out, const ImportedRoot &imported, int depth) {
    for (const auto &top : level.children) {
        if (const Element *file = Imported(*top, imported, depth)) {
            TopLevel(*file, out, imported, depth + 1);
            continue;
        }
        // <properties>, inside <settings>, is walked as any other element holding settings.
        if (top->name == L"settings") Settings(*top, L"", out, imported, depth);
        else if (top->name == L"feed") Entries(*top, L"Feed", out, imported, depth);
        else if (top->name == L"store") Entries(*top, L"Store", out, imported, depth);
        else if (top->name == L"var") Entries(*top, L"", out, imported, depth);
    }
}

}  // namespace

std::vector<Declared> Declarations(const Element &root) { return Declarations(root, {}); }

std::vector<Declared> Declarations(const Element &root, const ImportedRoot &imported) {
    std::vector<Declared> out;
    TopLevel(root, &out, imported, 0);
    return out;
}

std::vector<std::pair<std::wstring, size_t>> StyleClasses(const std::wstring &t, const Element &root) {
    std::vector<std::pair<std::wstring, size_t>> out;
    for (const auto &top : root.children) {
        if (top->name != L"style") continue;
        bool inRule = false;
        for (size_t i = top->openEnd; i < top->end && i < t.size(); ++i) {
            if (t.compare(i, 2, L"/*") == 0) {
                const size_t close = t.find(L"*/", i + 2);
                i = close == std::wstring::npos ? t.size() : close + 1;
                continue;
            }
            if (t[i] == L'{') inRule = true;
            else if (t[i] == L'}') inRule = false;
            else if (!inRule && t[i] == L'.' && i + 1 < t.size() && (NameStart(t[i + 1]) || t[i + 1] == L'_' || t[i + 1] == L'-')) {
                size_t j = i + 1;
                while (j < t.size() && WordChar(t[j])) ++j;
                const std::wstring name = t.substr(i + 1, j - i - 1);
                if (std::none_of(out.begin(), out.end(), [&](const auto &p) { return p.first == name; })) out.emplace_back(name, i + 1);
                i = j - 1;
            }
        }
    }
    return out;
}

namespace {

// Past a Lua long bracket ([[ ]], [==[ ]==]) opening at `at`, or `at` itself when none opens there.
size_t SkipLongBracket(const std::wstring &t, size_t at, size_t end) {
    if (at >= end || t[at] != L'[') return at;
    size_t i = at + 1;
    while (i < end && t[i] == L'=') ++i;
    if (i >= end || t[i] != L'[') return at;
    const std::wstring close = L"]" + std::wstring(i - at - 1, L'=') + L"]";
    const size_t found = t.find(close, i + 1);
    return found == std::wstring::npos || found + close.size() > end ? end : found + close.size();
}

bool CallsNothing(const std::wstring &word) {
    static const wchar_t *const kKeywords[] = {L"if", L"while", L"until", L"and", L"or", L"not", L"return", L"elseif", L"in", L"then", L"do", L"local"};
    return std::any_of(std::begin(kKeywords), std::end(kKeywords), [&](const wchar_t *k) { return word == k; });
}

}  // namespace

Call CallAt(const std::wstring &t, size_t from, size_t offset, bool lua) {
    struct Open {
        std::wstring callee;  // empty for a bracket or brace that calls nothing
        int commas = 0;
    };
    std::vector<Open> open;
    offset = std::min(offset, t.size());
    for (size_t i = from; i < offset;) {
        const wchar_t c = t[i];
        if (c == L'"' || c == L'\'') {
            i = SkipString(t, i, offset);
            continue;
        }
        if (lua && c == L'-' && i + 1 < offset && t[i + 1] == L'-') {
            const size_t past = SkipLongBracket(t, i + 2, offset);
            if (past != i + 2) {
                i = past;
            } else {
                const size_t eol = t.find(L'\n', i);
                i = eol == std::wstring::npos || eol > offset ? offset : eol;
            }
            continue;
        }
        if (lua && c == L'[') {
            const size_t past = SkipLongBracket(t, i, offset);
            if (past != i) {
                i = past;
                continue;
            }
        }
        if (c == L'(') {
            // The name before it, as written: letters, digits, '_', and '.' or ':' between them.
            size_t e = i;
            while (e > from && Space(t[e - 1])) --e;
            size_t s = e;
            while (s > from && (IdentChar(t[s - 1]) || t[s - 1] == L'.' || t[s - 1] == L':')) --s;
            std::wstring callee = t.substr(s, e - s);
            if (!callee.empty() && (callee[0] == L'.' || callee[0] == L':' || iswdigit(callee[0]) || CallsNothing(callee))) callee.clear();
            // function name(...) writes a function; it calls nothing.
            size_t b = s;
            while (b > from && Space(t[b - 1])) --b;
            if (b >= from + 8 && t.compare(b - 8, 8, L"function") == 0 && (b == from + 8 || !IdentChar(t[b - 9]))) callee.clear();
            open.push_back({callee});
        } else if (c == L'[' || c == L'{') {
            open.push_back({});
        } else if ((c == L')' || c == L']' || c == L'}') && !open.empty()) {
            open.pop_back();
        } else if (c == L',' && !open.empty()) {
            ++open.back().commas;
        }
        ++i;
    }
    for (auto it = open.rbegin(); it != open.rend(); ++it)
        if (!it->callee.empty()) return {it->callee, it->commas};
    return {};
}

namespace {

// Where the text of the script of that kind starts in `t`, and its text; npos when there is none.
size_t ScriptAt(const std::wstring &t, const Element &root, bool service, std::wstring *text) {
    for (const auto &top : root.children) {
        if (top->name != L"script" || (top->Get(L"context") == L"service") != service || !top->tagComplete) continue;
        size_t end = std::min(top->end, t.size());
        const size_t close = t.rfind(L"</script", end);
        if (close != std::wstring::npos && close >= top->openEnd) end = close;
        *text = t.substr(top->openEnd, end - top->openEnd);
        return top->openEnd;
    }
    text->clear();
    return std::wstring::npos;
}

}  // namespace

std::wstring ScriptText(const std::wstring &t, const Element &root, bool service) {
    std::wstring s;
    ScriptAt(t, root, service, &s);
    return s;
}

std::vector<ScriptFunction> ScriptFunctions(const std::wstring &t, const Element &root, bool service) {
    std::vector<ScriptFunction> out;
    std::wstring s;
    const size_t base = ScriptAt(t, root, service, &s);
    for (size_t at = s.find(L"function"); at != std::wstring::npos; at = s.find(L"function", at + 8)) {
        if ((at > 0 && IdentChar(s[at - 1])) || (at + 8 < s.size() && IdentChar(s[at + 8]))) continue;
        // Not a local one: what the markup and other scripts call is a global, or a field of one.
        size_t b = at;
        while (b > 0 && Space(s[b - 1])) --b;
        if (b >= 5 && s.compare(b - 5, 5, L"local") == 0) continue;
        size_t i = at + 8;
        while (i < s.size() && Space(s[i])) ++i;
        const size_t nameStart = i;
        while (i < s.size() && (IdentChar(s[i]) || s[i] == L'.' || s[i] == L':')) ++i;
        const std::wstring name = s.substr(nameStart, i - nameStart);
        while (i < s.size() && Space(s[i])) ++i;
        if (name.empty() || i >= s.size() || s[i] != L'(') continue;
        const size_t close = s.find(L')', i);
        if (close == std::wstring::npos) continue;
        // Its parameters with the spaces taken out, then one after each comma.
        std::wstring params;
        for (size_t k = i + 1; k < close; ++k) {
            if (Space(s[k])) continue;
            params += s[k];
            if (s[k] == L',') params += L' ';
        }
        if (std::none_of(out.begin(), out.end(), [&](const ScriptFunction &f) { return f.name == name; }))
            out.push_back({name, name + L"(" + params + L")", base + nameStart});
    }
    return out;
}

size_t ContentEnd(const std::wstring &t, const Element &e) {
    if (!e.parent) return std::min(e.end, t.size());
    if (e.ended && !e.selfClosed && e.end > e.openEnd) {
        const size_t close = t.rfind(L"</", e.end - 1);
        if (close != std::wstring::npos && close >= e.openEnd) return close;
    }
    return std::max(e.end, e.openEnd);
}

namespace {

size_t Extent(const Element &e) { return std::max(e.end, e.openEnd); }

// Walks `e`'s own content: each {...} group, each comment, each child, in the order written.
template <typename Group, typename Comment, typename Child>
void Content(const std::wstring &t, const Element &e, Group group, Comment comment, Child child) {
    const size_t end = ContentEnd(t, e);
    size_t next = 0;
    for (size_t i = e.openEnd; i < end;) {
        while (next < e.children.size() && Extent(*e.children[next]) <= i && e.children[next]->start < i) ++next;
        if (next < e.children.size() && e.children[next]->start <= i) {
            child(*e.children[next]);
            i = std::max(Extent(*e.children[next]), i + 1);
            ++next;
            continue;
        }
        if (t.compare(i, 4, L"<!--") == 0) {
            const size_t close = t.find(L"-->", i + 4);
            const size_t past = close == std::wstring::npos ? end : std::min(end, close + 3);
            comment(i, past);
            i = past;
            continue;
        }
        if (t[i] == L'{') {
            const size_t close = MatchBrace(t, i, end);
            if (close == std::wstring::npos) break;
            // A brace that Scan read tags after is a typo in progress, not an expression.
            if (next < e.children.size() && e.children[next]->start < close) {
                ++i;
                continue;
            }
            group(i, close);
            i = close + 1;
            continue;
        }
        ++i;
    }
}

bool IdentStart(wchar_t c) { return NameStart(c) || c == L'_'; }

std::vector<std::wstring> Parts(const std::wstring &path) {
    std::vector<std::wstring> out(1);
    for (wchar_t c : path) {
        if (c == L'.') out.emplace_back();
        else out.back() += c;
    }
    return out;
}

// In the code in [from, to), each name written with `parts` at its start (Settings.date.color.r for
// Settings.date), as the extent of its last part; strings passed over, and with `lua` Lua's comments
// and long brackets.
void Chains(const std::wstring &t, size_t from, size_t to, const std::vector<std::wstring> &parts, bool lua, std::vector<Mention> *out) {
    to = std::min(to, t.size());
    for (size_t i = from; i < to;) {
        const wchar_t c = t[i];
        if (c == L'"' || c == L'\'') {
            i = SkipString(t, i, to);
            continue;
        }
        if (lua && c == L'-' && i + 1 < to && t[i + 1] == L'-') {
            const size_t past = SkipLongBracket(t, i + 2, to);
            if (past != i + 2) {
                i = past;
            } else {
                const size_t eol = t.find(L'\n', i);
                i = eol == std::wstring::npos || eol > to ? to : eol;
            }
            continue;
        }
        if (lua && c == L'[') {
            const size_t past = SkipLongBracket(t, i, to);
            if (past != i) {
                i = past;
                continue;
            }
        }
        if (!IdentStart(c) || (i > from && (IdentChar(t[i - 1]) || t[i - 1] == L'.'))) {
            ++i;
            continue;
        }
        size_t at = i, part = 0;
        Mention last;
        bool same = true;
        for (;;) {
            const size_t s = at;
            while (at < to && IdentChar(t[at])) ++at;
            if (part < parts.size()) {
                same = t.compare(s, at - s, parts[part]) == 0;
                if (same && part + 1 == parts.size()) last = {s, at};
            }
            ++part;
            if (!same || part >= parts.size() || at + 1 >= to || t[at] != L'.' || !IdentStart(t[at + 1])) break;
            ++at;
        }
        if (same && part >= parts.size()) out->push_back(last);
        i = std::max(at, i + 1);
    }
}

void MentionsIn(const std::wstring &t, const Element &e, const std::vector<std::wstring> &parts, bool extend, std::vector<Mention> *out) {
    for (const Attribute &a : e.attributes) {
        // extend:<id>={...}
        if (extend && a.name.compare(0, 7, L"extend:") == 0 && a.name.compare(7, std::wstring::npos, parts.back()) == 0)
            out->push_back({a.nameStart + 7, a.nameStart + a.name.size()});
        if (a.braced) {
            Chains(t, a.valueStart, a.valueEnd, parts, false, out);
            continue;
        }
        if (extend && a.name == L"extend") {
            // The ready-made groups the element is drawn with, by their ids.
            for (size_t i = a.valueStart; i < a.valueEnd;) {
                while (i < a.valueEnd && Space(t[i])) ++i;
                const size_t s = i;
                while (i < a.valueEnd && !Space(t[i])) ++i;
                if (i > s && t.compare(s, i - s, parts.back()) == 0) out->push_back({s, i});
            }
            continue;
        }
        // {expressions} in a value written in quotes.
        for (size_t i = a.valueStart; i < a.valueEnd; ++i) {
            if (t[i] != L'{') continue;
            const size_t close = MatchBrace(t, i, a.valueEnd);
            if (close == std::wstring::npos) break;
            Chains(t, i + 1, close, parts, false, out);
            i = close;
        }
    }
    if (e.name == L"script") return Chains(t, e.openEnd, ContentEnd(t, e), parts, true, out);
    if (e.name == L"style") return;
    Content(
        t, e, [&](size_t open, size_t close) { Chains(t, open + 1, close, parts, false, out); }, [](size_t, size_t) {},
        [&](const Element &child) { MentionsIn(t, child, parts, extend, out); });
}

}  // namespace

std::vector<std::pair<size_t, size_t>> Groups(const std::wstring &t, const Element &e) {
    std::vector<std::pair<size_t, size_t>> out;
    Content(t, e, [&](size_t open, size_t close) { out.emplace_back(open, close); }, [](size_t, size_t) {}, [](const Element &) {});
    return out;
}

std::vector<Mention> Mentions(const std::wstring &t, const Element &root, const std::wstring &path, bool extend) {
    std::vector<Mention> out;
    const std::vector<std::wstring> parts = Parts(path);
    // extend names only what is straight in the settings: Settings.<id>.
    MentionsIn(t, root, parts, extend && parts.size() == 2 && parts[0] == L"Settings", &out);
    return out;
}

std::vector<Mention> LuaMentions(const std::wstring &t, const std::wstring &path) {
    std::vector<Mention> out;
    Chains(t, 0, t.size(), Parts(path), true, &out);
    return out;
}

namespace {

// Whether the text keeps some of its white space as written, as white-space: pre and its kin do (and
// white-space-collapse: preserve): re-indenting would then move what is drawn.
bool KeepsWhiteSpace(const std::wstring &t) {
    for (size_t at = t.find(L"white-space"); at != std::wstring::npos; at = t.find(L"white-space", at + 11)) {
        size_t end = at + 11;
        while (end < t.size() && t[end] != L';' && t[end] != L'}' && t[end] != L'"' && t[end] != L'\'' && t[end] != L'\n') ++end;
        const std::wstring value = t.substr(at + 11, end - at - 11);
        if (value.find(L"pre") != std::wstring::npos || value.find(L"break-spaces") != std::wstring::npos ||
            value.find(L"preserve") != std::wstring::npos || value.find(L'{') != std::wstring::npos)
            return true;
    }
    return false;
}

bool AllEnded(const Element &e) {
    if (!e.ended) return false;
    return std::all_of(e.children.begin(), e.children.end(), [](const auto &c) { return AllEnded(*c); });
}

// The block a group of the content opens (+1), goes on with ({:else}, 0 with `inside` set) or closes (-1).
int BlockStep(const std::wstring &t, size_t open, bool *middle) {
    size_t i = open + 1;
    while (i < t.size() && Space(t[i])) ++i;
    *middle = i < t.size() && t[i] == L':';
    if (i < t.size() && t[i] == L'#') return 1;
    if (i < t.size() && t[i] == L'/') return -1;
    return 0;
}

struct Layout {
    std::map<size_t, int> levels;                     // where a line may start -> its level
    std::vector<std::pair<size_t, size_t>> kept;      // (from, to]: a line starting inside is left as written
    std::vector<std::pair<size_t, int>> textLevels;   // [from: the level of text from there on, in order]
};

void Lay(const std::wstring &t, const Element &e, int level, Layout *l) {
    // `level` is e's own: its tags'. Its text and children are one step in, and one more in each block.
    if (e.parent) {
        l->levels[e.start] = level;
        for (const Attribute &a : e.attributes)
            if (a.valueEnd > a.valueStart) l->kept.emplace_back(a.valueStart - 1, a.valueEnd);
        // A start tag over several lines: the lines of its attributes one step in.
        if (e.openEnd > e.start) l->textLevels.emplace_back(e.start + 1, level + 1);
    }
    const size_t contentStart = e.openEnd, contentEnd = ContentEnd(t, e);
    // An element that holds nothing (<img/>, <br>) has no content to lay out.
    if (e.selfClosed || !e.tagComplete || e.end <= e.openEnd) return;
    if (e.name == L"script" || e.name == L"style") {
        if (contentEnd > contentStart) l->kept.emplace_back(contentStart - 1, contentEnd - 1);
    } else {
        int blocks = 0;
        l->textLevels.emplace_back(contentStart, level + 1);
        Content(
            t, e,
            [&](size_t open, size_t close) {
                bool middle = false;
                const int step = BlockStep(t, open, &middle);
                if (step < 0) blocks = std::max(0, blocks - 1);
                l->levels[open] = level + 1 + blocks - (middle ? 1 : 0);
                if (step > 0) ++blocks;
                l->kept.emplace_back(open, close);
                l->textLevels.emplace_back(close + 1, level + 1 + blocks);
            },
            [&](size_t from, size_t past) {
                l->levels[from] = level + 1 + blocks;
                if (past > from + 1) l->kept.emplace_back(from, past - 1);
            },
            [&](const Element &child) {
                Lay(t, child, level + 1 + blocks, l);
                l->textLevels.emplace_back(Extent(child), level + 1 + blocks);
            });
    }
    if (e.parent && e.ended && !e.selfClosed && contentEnd < e.end) {
        l->levels[contentEnd] = level;
        l->textLevels.emplace_back(e.end, level);
    }
}

}  // namespace

std::vector<Indent> Indentation(const std::wstring &t, const Element &root, int tabSize, bool spaces) {
    std::vector<Indent> out;
    if (!AllEnded(root) || KeepsWhiteSpace(t)) return out;
    Layout l;
    for (const auto &top : root.children) {
        Lay(t, *top, 0, &l);
        l.textLevels.emplace_back(Extent(*top), 0);
    }
    // Of two set at one place, the one set later (the deeper) holds.
    std::stable_sort(l.textLevels.begin(), l.textLevels.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    const std::wstring step = spaces ? std::wstring((size_t)std::clamp(tabSize, 1, 16), L' ') : L"\t";
    for (size_t lineStart = 0; lineStart < t.size();) {
        size_t lineEnd = t.find(L'\n', lineStart);
        if (lineEnd == std::wstring::npos) lineEnd = t.size();
        size_t first = lineStart;
        while (first < lineEnd && (t[first] == L' ' || t[first] == L'\t')) ++first;
        const bool blank = first >= lineEnd || t[first] == L'\r';
        const bool kept = std::any_of(l.kept.begin(), l.kept.end(), [&](const auto &k) { return first > k.first && first <= k.second; });
        if (!blank && !kept) {
            int level = 0;
            if (const auto it = l.levels.find(first); it != l.levels.end()) {
                level = it->second;
            } else {
                // Text, or an attribute on a line of its own: the level the last place before it set.
                const auto after = std::upper_bound(l.textLevels.begin(), l.textLevels.end(), first,
                                                    [](size_t at, const auto &x) { return at < x.first; });
                if (after != l.textLevels.begin()) level = std::prev(after)->second;
            }
            std::wstring with;
            for (int k = 0; k < level; ++k) with += step;
            if (t.compare(lineStart, first - lineStart, with) != 0) out.push_back({lineStart, first, with});
        }
        lineStart = lineEnd + 1;
    }
    return out;
}

}  // namespace animelogon::lsp
