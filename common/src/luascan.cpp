#include "animelogon/luascan.h"

#include <algorithm>

namespace animelogon::luascan {
namespace {

bool NameStart(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_'; }
bool NameChar(wchar_t c) { return NameStart(c) || (c >= L'0' && c <= L'9'); }
bool Digit(wchar_t c) { return c >= L'0' && c <= L'9'; }

bool Keyword(const std::wstring &w) {
    static const wchar_t *const kKeywords[] = {L"and",   L"break", L"do",       L"else", L"elseif", L"end",   L"false", L"for",
                                               L"function", L"goto", L"if",     L"in",   L"local",  L"nil",   L"not",   L"or",
                                               L"repeat", L"return", L"then",   L"true", L"until",  L"while"};
    return std::find(std::begin(kKeywords), std::end(kKeywords), w) != std::end(kKeywords);
}

// A long bracket's level at `at` ("[[" is 0, "[==[" is 2), or -1 where none opens.
int LongOpen(std::wstring_view s, size_t at) {
    if (at >= s.size() || s[at] != L'[') return -1;
    size_t i = at + 1;
    int level = 0;
    while (i < s.size() && s[i] == L'=') ++level, ++i;
    return i < s.size() && s[i] == L'[' ? level : -1;
}

// Past the long bracket of `level` that opens at `at`; the end of the text when it never closes.
size_t LongClose(std::wstring_view s, size_t at, int level, int *line, std::wstring *words) {
    size_t i = at + level + 2;
    // A newline right after the opening bracket is not part of the string.
    if (i < s.size() && s[i] == L'\r') ++i;
    if (i < s.size() && s[i] == L'\n') ++i, ++*line;
    while (i < s.size()) {
        if (s[i] == L']') {
            size_t j = i + 1;
            int n = 0;
            while (j < s.size() && s[j] == L'=') ++n, ++j;
            if (n == level && j < s.size() && s[j] == L']') return j + 1;
        }
        if (s[i] == L'\n') ++*line;
        if (words) words->push_back(s[i]);
        ++i;
    }
    return s.size();
}

}  // namespace

std::vector<Token> Tokens(std::wstring_view s) {
    std::vector<Token> out;
    int line = 1;
    size_t i = 0;
    while (i < s.size()) {
        const wchar_t c = s[i];
        if (c == L'\n') {
            ++line;
            ++i;
            continue;
        }
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\f' || c == L'\v') {
            ++i;
            continue;
        }
        // Comments: -- to the end of the line, or a long bracket.
        if (c == L'-' && i + 1 < s.size() && s[i + 1] == L'-') {
            const int level = LongOpen(s, i + 2);
            if (level >= 0) {
                i = LongClose(s, i + 2, level, &line, nullptr);
            } else {
                while (i < s.size() && s[i] != L'\n') ++i;
            }
            continue;
        }
        Token t;
        t.line = line;
        if (NameStart(c)) {
            size_t j = i;
            while (j < s.size() && NameChar(s[j])) ++j;
            t.text.assign(s.substr(i, j - i));
            t.kind = Keyword(t.text) ? Token::Kind::Keyword : Token::Kind::Name;
            i = j;
        } else if (Digit(c) || (c == L'.' && i + 1 < s.size() && Digit(s[i + 1]))) {
            size_t j = i;
            while (j < s.size()) {
                const wchar_t d = s[j];
                // An exponent's sign belongs to the number: 1e-3, 0x1p+4.
                if ((d == L'+' || d == L'-') && j > i && (s[j - 1] == L'e' || s[j - 1] == L'E' || s[j - 1] == L'p' || s[j - 1] == L'P')) {
                    ++j;
                    continue;
                }
                if (!NameChar(d) && d != L'.') break;
                ++j;
            }
            t.kind = Token::Kind::Number;
            t.text.assign(s.substr(i, j - i));
            i = j;
        } else if (c == L'"' || c == L'\'') {
            size_t j = i + 1;
            while (j < s.size() && s[j] != c && s[j] != L'\n') {
                if (s[j] == L'\\' && j + 1 < s.size()) {
                    const wchar_t e = s[j + 1];
                    switch (e) {
                        case L'n': t.text.push_back(L'\n'); break;
                        case L't': t.text.push_back(L'\t'); break;
                        case L'\\': case L'"': case L'\'': t.text.push_back(e); break;
                        case L'\n': t.text.push_back(L'\n'), ++line; break;
                        default: t.text.push_back(L'\\'), t.text.push_back(e); break;
                    }
                    j += 2;
                    continue;
                }
                t.text.push_back(s[j++]);
            }
            if (j >= s.size() || s[j] != c) break;  // not closed: it does not compile
            t.kind = Token::Kind::String;
            i = j + 1;
        } else if (const int level = LongOpen(s, i); level >= 0) {
            t.kind = Token::Kind::String;
            i = LongClose(s, i, level, &line, &t.text);
        } else {
            static const wchar_t *const kLong[] = {L"...", L"==", L"~=", L"<=", L">=", L"..", L"::", L"//", L"<<", L">>"};
            t.kind = Token::Kind::Symbol;
            t.text.assign(1, c);
            for (const wchar_t *sym : kLong) {
                const size_t n = wcslen(sym);
                if (s.substr(i, n) == sym) {
                    t.text = sym;
                    break;
                }
            }
            i += t.text.size();
        }
        out.push_back(std::move(t));
    }
    return out;
}

namespace {

bool Is(const std::vector<Token> &t, size_t i, Token::Kind kind, const wchar_t *text = nullptr) {
    return i < t.size() && t[i].kind == kind && (!text || t[i].text == text);
}

}  // namespace

std::set<std::wstring> Globals(std::wstring_view source) {
    const std::vector<Token> t = Tokens(source);
    std::set<std::wstring> out;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i].kind != Token::Kind::Name) continue;
        const bool after = i > 0;
        // name = value, as a statement: not a.name, a:name, a table's field ({ name = } or , name =),
        // and not after local.
        if (Is(t, i + 1, Token::Kind::Symbol, L"=")) {
            if (after && t[i - 1].kind == Token::Kind::Symbol &&
                (t[i - 1].text == L"." || t[i - 1].text == L":" || t[i - 1].text == L"," || t[i - 1].text == L"{" || t[i - 1].text == L"("))
                continue;
            // local name = ..., and a numeric for's own variable.
            if (after && (Is(t, i - 1, Token::Kind::Keyword, L"local") || Is(t, i - 1, Token::Kind::Keyword, L"for"))) continue;
            out.insert(t[i].text);
            continue;
        }
        // function name(, not local function name( and not function a.name(.
        if (after && Is(t, i - 1, Token::Kind::Keyword, L"function") && Is(t, i + 1, Token::Kind::Symbol, L"(") &&
            !(i > 1 && Is(t, i - 2, Token::Kind::Keyword, L"local")))
            out.insert(t[i].text);
    }
    return out;
}

std::set<std::wstring> Locals(std::wstring_view source) {
    const std::vector<Token> t = Tokens(source);
    std::set<std::wstring> out;
    for (size_t i = 0; i + 1 < t.size(); ++i) {
        if (!Is(t, i, Token::Kind::Keyword, L"local")) continue;
        size_t j = i + 1;
        if (Is(t, j, Token::Kind::Keyword, L"function")) {
            if (Is(t, j + 1, Token::Kind::Name)) out.insert(t[j + 1].text);
            continue;
        }
        // local a <const>, b = ...
        while (Is(t, j, Token::Kind::Name)) {
            out.insert(t[j].text);
            ++j;
            if (Is(t, j, Token::Kind::Symbol, L"<")) j += 3;  // <const> or <close>
            if (!Is(t, j, Token::Kind::Symbol, L",")) break;
            ++j;
        }
    }
    return out;
}

std::vector<std::wstring> LiteralCalls(std::wstring_view source, std::wstring_view function) {
    const std::vector<Token> t = Tokens(source);
    std::vector<std::wstring> out;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i].kind != Token::Kind::Name || t[i].text != function) continue;
        if (i > 0 && ((t[i - 1].kind == Token::Kind::Symbol && (t[i - 1].text == L"." || t[i - 1].text == L":")) ||
                      Is(t, i - 1, Token::Kind::Keyword, L"function")))
            continue;
        if (Is(t, i + 1, Token::Kind::String)) out.push_back(t[i + 1].text);
        else if (Is(t, i + 1, Token::Kind::Symbol, L"(") && Is(t, i + 2, Token::Kind::String) &&
                 (Is(t, i + 3, Token::Kind::Symbol, L")") || Is(t, i + 3, Token::Kind::Symbol, L",")))
            out.push_back(t[i + 2].text);
    }
    return out;
}

std::set<std::wstring> FieldsOf(std::wstring_view source, std::wstring_view root, bool *whole) {
    const std::vector<Token> t = Tokens(source);
    std::set<std::wstring> out;
    if (whole) *whole = false;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i].kind != Token::Kind::Name || t[i].text != root) continue;
        // a.data and a:data are another table's; { data = } is a field's name.
        if (i > 0 && t[i - 1].kind == Token::Kind::Symbol && (t[i - 1].text == L"." || t[i - 1].text == L":")) continue;
        if (Is(t, i + 1, Token::Kind::Symbol, L"=") && i > 0 && t[i - 1].kind == Token::Kind::Symbol &&
            (t[i - 1].text == L"{" || t[i - 1].text == L","))
            continue;
        if (Is(t, i + 1, Token::Kind::Symbol, L".") && Is(t, i + 2, Token::Kind::Name)) out.insert(t[i + 2].text);
        else if (whole) *whole = true;
    }
    return out;
}

}  // namespace animelogon::luascan
