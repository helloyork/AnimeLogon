#include "lspsource.h"

#include <algorithm>
#include <cwctype>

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

void Settings(const Element &e, const std::wstring &prefix, std::vector<Declared> *out) {
    for (const auto &child : e.children) {
        const std::wstring id = child->Get(L"id");
        if (child->name == L"group") {
            if (id.empty()) continue;
            out->push_back({L"group", id, child->Get(L"label"), L"Settings." + prefix + id, child.get()});
            Settings(*child, prefix + id + L".", out);
            continue;
        }
        if (!id.empty()) out->push_back({child->name, id, child->Get(L"label"), L"Settings." + prefix + id, child.get()});
        // A toggle's and an option's settings are shown under it, and read at its own level.
        Settings(*child, prefix, out);
    }
}

}  // namespace

std::vector<Declared> Declarations(const Element &root) {
    std::vector<Declared> out;
    for (const auto &top : root.children) {
        if (top->name == L"settings") Settings(*top, L"", &out);
        const bool feed = top->name == L"feed", store = top->name == L"store", var = top->name == L"var";
        if (!feed && !store && !var) continue;
        for (const auto &child : top->children) {
            const std::wstring id = child->Get(L"id");
            if (id.empty()) continue;
            const std::wstring path = feed ? L"Feed." + id : store ? L"Store." + id : id;
            out.push_back({child->name, id, child->Get(L"label"), path, child.get()});
        }
    }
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

}  // namespace animelogon::lsp
