// A component written in one language with <strings> tables for others, rewritten in one of those: its
// words where they are written, and no table but one in that language for the words an attribute or a
// string cannot hold by itself: plural forms, and a detail longer than one may be. A built-in component
// is written in Simplified Chinese, half of it tables; this is the one an author who reads English
// starts from (parser builtin <id> --lang en).
//
// The words are replaced in the text, so that everything else -- the comments, the layout -- stays as its
// author wrote it. A word is a key of the tables: an attribute's whole value (label="..."), or a string
// that t() is given, in its call (t("...")) or through a {@const} it names (t(months[Time.month])). Other
// strings stay as they are: a component may write words for each language itself.
#include "checker.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>

#include "animelogon/alc.h"
#include "animelogon/alctext.h"
#include "animelogon/exprtree.h"
#include "animelogon/text.h"

namespace animelogon::checker {
namespace {

// XML's entities, for an attribute's value and a <string>'s words.
std::wstring Decoded(std::wstring_view raw) {
    static const std::pair<const wchar_t *, wchar_t> kEntities[] = {
        {L"&amp;", L'&'}, {L"&lt;", L'<'}, {L"&gt;", L'>'}, {L"&quot;", L'"'}, {L"&apos;", L'\''}};
    std::wstring out;
    for (size_t i = 0; i < raw.size(); ++i) {
        bool entity = false;
        for (const auto &[name, c] : kEntities)
            if (raw.compare(i, wcslen(name), name) == 0) {
                out += c;
                i += wcslen(name) - 1;
                entity = true;
                break;
            }
        if (!entity) out += raw[i];
    }
    return out;
}

std::wstring Escaped(const std::wstring &words) {
    std::wstring out;
    for (wchar_t c : words) {
        if (c == L'&') out += L"&amp;";
        else if (c == L'<') out += L"&lt;";
        else if (c == L'"') out += L"&quot;";
        else out += c;
    }
    return out;
}

// The names of the {@const}s whose strings t() may be given: those its first arguments name, and those
// the {@const}s among them name in turn.
std::set<std::wstring> SpokenNames(const alc::Component &c) {
    std::set<std::wstring> names;
    const std::function<void(const expr::Expression &, int)> add = [&](const expr::Expression &e, int index) {
        if (index < 0) return;
        const expr::Node &n = e.nodes()[index];
        if (n.op == expr::Op::Name) names.insert(n.name);
        add(e, n.a);
        add(e, n.b);
        for (int item : n.items) add(e, item);
    };
    for (const expr::Expression &e : c.expressions)
        for (const expr::Node &n : e.nodes())
            if (n.op == expr::Op::Call && n.builtin == expr::Builtin::Translate) add(e, n.items[0]);
    const std::function<void(const std::vector<alc::Node> &)> consts = [&](const std::vector<alc::Node> &nodes) {
        for (const alc::Node &n : nodes) {
            if (n.kind == alc::Node::Kind::Const && names.count(n.item)) add(c.expressions[n.expression], c.expressions[n.expression].root());
            consts(n.children);
            for (const auto &b : n.branches) consts(b);
            consts(n.otherwise);
        }
    };
    for (size_t before = 0; before != names.size();) {
        before = names.size();
        consts(c.markup);
    }
    return names;
}

class Rewriter {
public:
    Rewriter(const std::wstring &text, const alc::Component &c, std::vector<int> order, std::wstring lang)
        : text_(text), c_(c), order_(std::move(order)), lang_(std::move(lang)), spoken_(SpokenNames(c)) {}

    std::wstring Run() {
        while (at_ < text_.size()) {
            if (At(L"<!--")) {
                // The comment before the tables is about them.
                const size_t end = After(L"-->");
                size_t next = end;
                while (next < text_.size() && iswspace(text_[next])) ++next;
                if (text_.compare(next, 8, L"<strings") == 0) at_ = next;
                else CopyTo(end);
            } else if (At(L"<strings")) {
                at_ = After(L"</strings>");
                while (at_ < text_.size() && iswspace(text_[at_])) ++at_;
            } else if (At(L"<style")) {
                CopyTo(After(L"</style>"));
            } else if (At(L"<script")) {
                Tag();
                Script();
            } else if (text_[at_] == L'<') {
                Tag();
            } else if (text_[at_] == L'{') {
                Expression();
            } else {
                out_ += text_[at_++];
            }
        }
        while (!out_.empty() && iswspace(out_.back())) out_.pop_back();
        out_ += eol();
        if (forms_.empty()) return std::move(out_);
        out_ += eol() + L"<!-- Words that change with a number, each with its forms, and those longer than a label or a detail may be:" + eol() +
                L"     shown for the words above that are their keys. -->" + eol() + eol() + L"<strings lang=\"" + lang_ + L"\">" + eol();
        for (const auto &[key, entry] : forms_) {
            out_ += L"  <string key=\"" + Escaped(key) + L"\"";
            if (alc::SameLanguageTag(entry.lang, lang_))
                for (const auto &[form, words] : entry.entry->forms) out_ += L" " + form + L"=\"" + Escaped(words) + L"\"";
            out_ += L">" + Escaped(entry.entry->text) + L"</string>" + eol();
        }
        out_ += L"</strings>" + eol();
        return std::move(out_);
    }

private:
    std::wstring eol() const { return text_.find(L"\r\n") != std::wstring::npos ? L"\r\n" : L"\n"; }
    bool At(const wchar_t *s) const { return text_.compare(at_, wcslen(s), s) == 0; }
    size_t After(const wchar_t *s) const {
        const size_t found = text_.find(s, at_);
        return found == std::wstring::npos ? text_.size() : found + wcslen(s);
    }
    void CopyTo(size_t end) {
        out_.append(text_, at_, end - at_);
        at_ = end;
    }

    // What `key` is in the language; false for what is not one of the component's words.
    bool Say(const std::wstring &key, std::wstring *words) {
        alc::Found found;
        if (!alc::FindText(c_, order_, key, &found) || !found.entry) return false;
        const alc::StringEntry &e = *found.entry;
        *words = e.text;
        if (e.forms.empty() || !alc::SameLanguageTag(found.lang, lang_)) return true;
        // Its forms stay in a table, under its words -- or under its own key, where the same words are
        // another key's without those forms.
        for (const alc::StringTable &t : c_.strings)
            if (t.lang == found.lang)
                for (const alc::StringEntry &other : t.entries)
                    if (other.text == e.text && other.forms != e.forms) *words = key;
        forms_[*words] = found;
        return true;
    }

    // The same for an attribute, which takes so many characters: longer words are shown from the table,
    // for as much of them as it takes -- their first sentences, or their first words.
    bool SayIn(const std::wstring &attribute, const std::wstring &key, std::wstring *words) {
        if (!Say(key, words)) return false;
        const size_t most = attribute == L"label" ? alc::kMaxLabel : attribute == L"detail" || attribute == L"description" ? 200 : SIZE_MAX;
        if (words->size() <= most) return true;
        size_t end = 0;
        for (size_t i = 0; i < most; ++i)
            if ((*words)[i] == L'\u3002' || ((*words)[i] == L'.' && (*words)[i + 1] == L' ')) end = i + 1;
        if (!end) end = std::min(most, words->rfind(L' ', most));
        alc::Found found;
        alc::FindText(c_, order_, key, &found);
        *words = words->substr(0, end);
        forms_[*words] = found;
        return true;
    }

    // <name attribute="..." other={...}>, at its '<'.
    void Tag() {
        const bool meta = At(L"<meta");
        std::wstring name;  // the attribute being read
        out_ += text_[at_++];
        while (at_ < text_.size() && text_[at_] != L'>') {
            const wchar_t c = text_[at_];
            if (c == L'{') {
                Expression();
            } else if (c == L'"' || c == L'\'') {
                const size_t open = at_;
                size_t end = open + 1;
                while (end < text_.size() && text_[end] != c) ++end;
                std::wstring words;
                const std::wstring value = Decoded(std::wstring_view(text_).substr(open + 1, end - open - 1));
                static const wchar_t *const kNames[] = {L"id", L"value", L"class", L"style", L"src", L"key"};
                const bool named = std::any_of(std::begin(kNames), std::end(kNames), [&](const wchar_t *n) { return name == n; });
                if (meta && name == L"lang") {
                    out_ += L"\"" + lang_ + L"\"";
                    at_ = end + 1;
                } else if (!named && SayIn(name, value, &words)) {
                    out_ += L"\"" + Escaped(words) + L"\"";
                    at_ = end + 1;
                } else {
                    // A value with expressions in it, whose strings may hold this quote.
                    out_ += text_[at_++];
                    while (at_ < text_.size() && text_[at_] != c) {
                        if (text_[at_] == L'{') Expression();
                        else out_ += text_[at_++];
                    }
                    if (at_ < text_.size()) out_ += text_[at_++];
                }
                name.clear();
            } else {
                if (iswspace(c)) name.clear();
                else if (c != L'=') name += c;
                out_ += text_[at_++];
            }
        }
        if (at_ < text_.size()) out_ += text_[at_++];
    }

    static bool IsNameChar(wchar_t c) { return iswalnum(c) || c == L'_' || c == L'.' || c == L':'; }

    // {...}, at its '{'.
    void Expression() {
        bool whole = false;  // a {@const} t() is given
        if (At(L"{@const ")) {
            size_t from = at_ + 8;
            while (from < text_.size() && iswspace(text_[from])) ++from;
            size_t to = from;
            while (to < text_.size() && IsNameChar(text_[to])) ++to;
            whole = spoken_.count(text_.substr(from, to - from)) > 0;
        }
        Code(text_.size(), whole);
    }

    // Lua from at_, up to `end` or the bracket that closes the one it starts with: the strings t() is given
    // in its first argument are words, and all of them where `whole`.
    void Code(size_t end, bool whole) {
        // The brackets open here: of a call of t(), and of one still in its first argument.
        struct Open {
            bool t = false, first = false;
        };
        std::vector<Open> open;
        const bool closes = text_[at_] == L'{';
        while (at_ < end) {
            const wchar_t c = text_[at_];
            if (!closes && At(L"--")) {
                CopyTo(std::min(end, text_.find(L'\n', at_)));
                continue;
            }
            if (c == L'"' || c == L'\'') {
                const auto call = std::find_if(open.rbegin(), open.rend(), [](const Open &o) { return o.t; });
                String(whole || (call != open.rend() && call->first));
                continue;
            }
            if (c == L'{' || c == L'[' || c == L'(') {
                const bool t = c == L'(' && at_ >= 1 && text_[at_ - 1] == L't' && (at_ < 2 || !IsNameChar(text_[at_ - 2]));
                open.push_back({t, t});
            } else if ((c == L'}' || c == L']' || c == L')') && !open.empty()) {
                open.pop_back();
            } else if (c == L',' && !open.empty()) {
                open.back().first = false;
            }
            out_ += text_[at_++];
            if (closes && open.empty()) return;
        }
    }

    // A script's text, up to its </script>.
    void Script() {
        if (at_ < text_.size()) Code(std::min(text_.size(), text_.find(L"</script>", at_)), false);
    }

    // A Lua string, at its quote: one of the component's words when `spoken`.
    void String(bool spoken) {
        const wchar_t quote = text_[at_];
        size_t end = at_ + 1;
        while (end < text_.size() && text_[end] != quote && text_[end] != L'\n') end += text_[end] == L'\\' ? 2 : 1;
        std::wstring words;
        if (end >= text_.size() || text_[end] != quote || !spoken || !Say(text_.substr(at_ + 1, end - at_ - 1), &words)) {
            CopyTo(std::min(text_.size(), end + 1));
            return;
        }
        out_ += quote;
        for (wchar_t c : words) {
            if (c == L'\\' || c == quote) out_ += L'\\';
            out_ += c;
        }
        out_ += quote;
        at_ = end + 1;
    }

    const std::wstring &text_;
    const alc::Component &c_;
    const std::vector<int> order_;
    const std::wstring lang_;
    const std::set<std::wstring> spoken_;
    size_t at_ = 0;
    std::wstring out_;
    std::map<std::wstring, alc::Found> forms_;  // what the table keeps, by its key there
};

// The language of a tag, without its script and region.
std::wstring LanguageOf(const std::wstring &tag) {
    std::wstring out = tag.substr(0, tag.find(L'-'));
    for (wchar_t &c : out) c = (wchar_t)towlower(c);
    return out;
}

}  // namespace

bool InOneLanguage(const std::string &source, const std::wstring &language, std::string *out, std::wstring *why) {
    alc::Component c;
    if (!alc::Parse(source, &c, why)) return false;
    const std::wstring resolved = alc::IsLanguageTag(language) ? alc::ResolvedLanguage(c, language) : L"";
    // A language it has no words in would be shown in English: not what was asked for.
    if (resolved.empty() || LanguageOf(resolved) != LanguageOf(language)) {
        *why = L"it has no words in \"" + language + L"\", only in " + c.lang;
        for (const alc::StringTable &t : c.strings)
            if (!alc::SameLanguageTag(t.lang, c.lang)) *why += L", " + t.lang;
        return false;
    }
    std::vector<int> order = alc::TableOrder(c, language);
    const std::wstring text = FromUtf8(source);
    const std::string made = ToUtf8(Rewriter(text, c, std::move(order), resolved).Run());
    // What it gives is a component, whatever the words.
    alc::Component again;
    if (!alc::Parse(made, &again, why)) return false;
    *out = made;
    return true;
}

}  // namespace animelogon::checker
