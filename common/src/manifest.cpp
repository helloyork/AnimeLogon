#include "animelogon/manifest.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>

namespace animelogon::manifest {
namespace {

// --- writing ----------------------------------------------------------------------------------------

std::string Utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)std::max(n, 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), n, nullptr, nullptr);
    return out;
}

void Quote(std::string *out, std::wstring_view text) {
    out->push_back('"');
    for (char c : Utf8(text)) {
        const unsigned char u = (unsigned char)c;
        if (c == '"') *out += "\\\"";
        else if (c == '\\') *out += "\\\\";
        else if (c == '\n') *out += "\\n";
        else if (c == '\r') *out += "\\r";
        else if (c == '\t') *out += "\\t";
        else if (u < 0x20 || u == 0x7F) {
            char buf[8];
            snprintf(buf, sizeof buf, "\\u%04x", u);
            *out += buf;
        } else {
            out->push_back(c);
        }
    }
    out->push_back('"');
}

// --- reading: strict JSON into a small tree -----------------------------------------------------------

struct Node {
    enum class Type { Null, Bool, Number, String, Array, Object } type = Type::Null;
    bool flag = false;
    double number = 0;
    std::wstring text;
    std::vector<Node> items;
    std::vector<std::pair<std::wstring, Node>> members;

    const Node *Member(std::wstring_view key) const {
        for (const auto &[k, v] : members)
            if (k == key) return &v;
        return nullptr;
    }
};

class Parser {
public:
    explicit Parser(std::string_view text) : s_(text) {}

    bool Run(Node *out, std::wstring *why) {
        Space();
        if (!Value(out, 0)) return Failed(why);
        Space();
        if (at_ != s_.size()) {
            message_ = L"there is more after the object";
            return Failed(why);
        }
        return true;
    }

private:
    bool Failed(std::wstring *why) const {
        if (why) *why = L"manifest.json is not valid JSON: " + message_ + L" (at byte " + std::to_wstring(at_) + L")";
        return false;
    }
    bool Fail(const wchar_t *message) {
        message_ = message;
        return false;
    }
    void Space() {
        while (at_ < s_.size() && (s_[at_] == ' ' || s_[at_] == '\t' || s_[at_] == '\n' || s_[at_] == '\r')) ++at_;
    }
    bool Word(const char *word) {
        const size_t n = strlen(word);
        if (s_.compare(at_, n, word) != 0) return false;
        at_ += n;
        return true;
    }

    bool Value(Node *out, int depth) {
        if (depth > 16) return Fail(L"it nests too deeply");
        if (at_ >= s_.size()) return Fail(L"it ends early");
        const char c = s_[at_];
        if (c == '{') return Object(out, depth);
        if (c == '[') return Array(out, depth);
        if (c == '"') {
            out->type = Node::Type::String;
            return String(&out->text);
        }
        if (Word("true")) return out->type = Node::Type::Bool, out->flag = true, true;
        if (Word("false")) return out->type = Node::Type::Bool, out->flag = false, true;
        if (Word("null")) return out->type = Node::Type::Null, true;
        if (c == '-' || (c >= '0' && c <= '9')) return Number(out);
        return Fail(L"a value is expected");
    }

    bool Object(Node *out, int depth) {
        out->type = Node::Type::Object;
        ++at_;
        Space();
        if (at_ < s_.size() && s_[at_] == '}') return ++at_, true;
        while (true) {
            Space();
            if (at_ >= s_.size() || s_[at_] != '"') return Fail(L"a member's name is expected");
            std::wstring key;
            if (!String(&key)) return false;
            for (const auto &m : out->members)
                if (m.first == key) return Fail(L"a member is written twice");
            Space();
            if (at_ >= s_.size() || s_[at_] != ':') return Fail(L"':' is expected");
            ++at_;
            Space();
            Node v;
            if (!Value(&v, depth + 1)) return false;
            out->members.emplace_back(std::move(key), std::move(v));
            Space();
            if (at_ < s_.size() && s_[at_] == ',') {
                ++at_;
                continue;
            }
            if (at_ < s_.size() && s_[at_] == '}') return ++at_, true;
            return Fail(L"',' or '}' is expected");
        }
    }

    bool Array(Node *out, int depth) {
        out->type = Node::Type::Array;
        ++at_;
        Space();
        if (at_ < s_.size() && s_[at_] == ']') return ++at_, true;
        while (true) {
            Space();
            Node v;
            if (!Value(&v, depth + 1)) return false;
            if (out->items.size() >= 4096) return Fail(L"a list is too long");
            out->items.push_back(std::move(v));
            Space();
            if (at_ < s_.size() && s_[at_] == ',') {
                ++at_;
                continue;
            }
            if (at_ < s_.size() && s_[at_] == ']') return ++at_, true;
            return Fail(L"',' or ']' is expected");
        }
    }

    bool Number(Node *out) {
        const size_t start = at_;
        if (s_[at_] == '-') ++at_;
        if (at_ >= s_.size() || !(s_[at_] >= '0' && s_[at_] <= '9')) return Fail(L"a number is expected");
        if (s_[at_] == '0') ++at_;
        else
            while (at_ < s_.size() && s_[at_] >= '0' && s_[at_] <= '9') ++at_;
        if (at_ < s_.size() && s_[at_] == '.') {
            ++at_;
            if (at_ >= s_.size() || !(s_[at_] >= '0' && s_[at_] <= '9')) return Fail(L"a digit is expected");
            while (at_ < s_.size() && s_[at_] >= '0' && s_[at_] <= '9') ++at_;
        }
        if (at_ < s_.size() && (s_[at_] == 'e' || s_[at_] == 'E')) {
            ++at_;
            if (at_ < s_.size() && (s_[at_] == '+' || s_[at_] == '-')) ++at_;
            if (at_ >= s_.size() || !(s_[at_] >= '0' && s_[at_] <= '9')) return Fail(L"a digit is expected");
            while (at_ < s_.size() && s_[at_] >= '0' && s_[at_] <= '9') ++at_;
        }
        out->type = Node::Type::Number;
        out->number = strtod(std::string(s_.substr(start, at_ - start)).c_str(), nullptr);
        return true;
    }

    bool Hex4(unsigned *out) {
        if (at_ + 4 > s_.size()) return Fail(L"\\u needs four hex digits");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[at_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else return Fail(L"\\u needs four hex digits");
        }
        *out = v;
        return true;
    }

    // A string, its UTF-8 checked and widened.
    bool String(std::wstring *out) {
        ++at_;  // '"'
        std::string bytes;
        while (true) {
            if (at_ >= s_.size()) return Fail(L"a string is not closed");
            const char c = s_[at_++];
            if (c == '"') break;
            if ((unsigned char)c < 0x20) return Fail(L"a string holds a control character");
            if (c != '\\') {
                bytes.push_back(c);
                continue;
            }
            if (at_ >= s_.size()) return Fail(L"a string is not closed");
            const char e = s_[at_++];
            switch (e) {
            case '"': bytes.push_back('"'); break;
            case '\\': bytes.push_back('\\'); break;
            case '/': bytes.push_back('/'); break;
            case 'b': bytes.push_back('\b'); break;
            case 'f': bytes.push_back('\f'); break;
            case 'n': bytes.push_back('\n'); break;
            case 'r': bytes.push_back('\r'); break;
            case 't': bytes.push_back('\t'); break;
            case 'u': {
                unsigned cp = 0;
                if (!Hex4(&cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    unsigned low = 0;
                    if (!Word("\\u") || !Hex4(&low) || low < 0xDC00 || low > 0xDFFF) return Fail(L"a lone surrogate");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return Fail(L"a lone surrogate");
                }
                if (cp == 0) return Fail(L"a string holds a null character");
                // As UTF-8.
                if (cp < 0x80) bytes.push_back((char)cp);
                else if (cp < 0x800) bytes += {(char)(0xC0 | (cp >> 6)), (char)(0x80 | (cp & 0x3F))};
                else if (cp < 0x10000) bytes += {(char)(0xE0 | (cp >> 12)), (char)(0x80 | ((cp >> 6) & 0x3F)), (char)(0x80 | (cp & 0x3F))};
                else bytes += {(char)(0xF0 | (cp >> 18)), (char)(0x80 | ((cp >> 12) & 0x3F)), (char)(0x80 | ((cp >> 6) & 0x3F)), (char)(0x80 | (cp & 0x3F))};
                break;
            }
            default: return Fail(L"an unknown escape");
            }
        }
        out->clear();
        if (bytes.empty()) return true;
        const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), (int)bytes.size(), nullptr, 0);
        if (n <= 0) return Fail(L"a string is not UTF-8");
        out->resize((size_t)n);
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), (int)bytes.size(), out->data(), n);
        return true;
    }

    std::string_view s_;
    size_t at_ = 0;
    std::wstring message_;
};

std::wstring Language(std::wstring_view tag) {
    std::wstring l(tag.substr(0, tag.find_first_of(L"-_")));
    for (wchar_t &c : l) c = (wchar_t)towlower(c);
    return l;
}

bool SameTag(std::wstring_view a, std::wstring_view b) { return a.size() == b.size() && _wcsnicmp(a.data(), b.data(), a.size()) == 0; }

}  // namespace

const Text *Manifest::TextFor(std::wstring_view tag) const {
    for (const Text &t : text)
        if (SameTag(t.lang, tag)) return &t;
    for (const Text &t : text)
        if (!tag.empty() && Language(t.lang) == Language(tag)) return &t;
    return text.empty() ? nullptr : &text.front();
}

std::string Write(const Manifest &m) {
    std::string out = "{\n";
    out += "  \"manifest\": " + std::to_string(m.version) + ",\n";
    out += "  \"format\": " + std::to_string(m.format) + ",\n";
    out += "  \"lang\": ";
    Quote(&out, m.lang);
    out += ",\n  \"text\": [";
    for (size_t i = 0; i < m.text.size(); ++i) {
        out += i ? ",\n    {\"lang\": " : "\n    {\"lang\": ";
        Quote(&out, m.text[i].lang);
        out += ", \"name\": ";
        Quote(&out, m.text[i].name);
        out += ", \"description\": ";
        Quote(&out, m.text[i].description);
        out += "}";
    }
    out += m.text.empty() ? "],\n" : "\n  ],\n";
    for (const auto &[key, value] : {std::pair{"author", &m.author}, {"category", &m.category}, {"preview", &m.preview}}) {
        out += std::string("  \"") + key + "\": ";
        Quote(&out, *value);
        out += ",\n";
    }
    out += "  \"permissions\": [";
    for (size_t i = 0; i < m.permissions.size(); ++i) {
        out += i ? ",\n    {\"id\": " : "\n    {\"id\": ";
        Quote(&out, m.permissions[i].id);
        out += ", \"of\": [";
        for (size_t k = 0; k < m.permissions[i].of.size(); ++k) {
            if (k) out += ", ";
            Quote(&out, m.permissions[i].of[k]);
        }
        out += "]}";
    }
    out += m.permissions.empty() ? "],\n" : "\n  ],\n";
    out += "  \"sha256\": ";
    Quote(&out, m.sha256);
    out += "\n}\n";
    return out;
}

bool Read(std::string_view utf8, Manifest *out, std::wstring *why) {
    *out = Manifest{};
    auto fail = [&](const std::wstring &what) {
        if (why) *why = L"manifest.json " + what;
        return false;
    };
    if (utf8.size() > kMaxBytes) return fail(L"is larger than 256 KB");
    if (utf8.size() >= 3 && (unsigned char)utf8[0] == 0xEF && (unsigned char)utf8[1] == 0xBB && (unsigned char)utf8[2] == 0xBF)
        return fail(L"starts with a byte order mark");
    Node root;
    if (!Parser(utf8).Run(&root, why)) return false;
    if (root.type != Node::Type::Object) return fail(L"is not one JSON object");
    auto number = [&](const wchar_t *key, int *into) {
        const Node *n = root.Member(key);
        if (!n || n->type != Node::Type::Number || n->number != (int)n->number) return fail(L"has no whole number \"" + std::wstring(key) + L"\"");
        *into = (int)n->number;
        return true;
    };
    auto text = [&](const Node &object, const wchar_t *key, std::wstring *into, const std::wstring &where) {
        const Node *n = object.Member(key);
        if (!n || n->type != Node::Type::String) return fail(L"has no text \"" + std::wstring(key) + L"\"" + where);
        *into = n->text;
        return true;
    };
    if (!number(L"manifest", &out->version)) return false;
    if (out->version > kVersion) return fail(L"is of a later version (" + std::to_wstring(out->version) + L"): it needs a newer AnimeLogon");
    if (out->version < 1) return fail(L"has no version AnimeLogon knows");
    if (!number(L"format", &out->format) || !text(root, L"lang", &out->lang, L"")) return false;
    const Node *texts = root.Member(L"text");
    if (!texts || texts->type != Node::Type::Array) return fail(L"has no list \"text\"");
    for (const Node &t : texts->items) {
        if (t.type != Node::Type::Object) return fail(L"has an item of \"text\" that is not an object");
        Text item;
        if (!text(t, L"lang", &item.lang, L" in an item of \"text\"") || !text(t, L"name", &item.name, L" in an item of \"text\"") ||
            !text(t, L"description", &item.description, L" in an item of \"text\""))
            return false;
        out->text.push_back(std::move(item));
    }
    if (!text(root, L"author", &out->author, L"") || !text(root, L"category", &out->category, L"") ||
        !text(root, L"preview", &out->preview, L""))
        return false;
    const Node *permissions = root.Member(L"permissions");
    if (!permissions || permissions->type != Node::Type::Array) return fail(L"has no list \"permissions\"");
    for (const Node &p : permissions->items) {
        if (p.type != Node::Type::Object) return fail(L"has an item of \"permissions\" that is not an object");
        Permission item;
        if (!text(p, L"id", &item.id, L" in an item of \"permissions\"")) return false;
        const Node *of = p.Member(L"of");
        if (!of || of->type != Node::Type::Array) return fail(L"has no list \"of\" in an item of \"permissions\"");
        for (const Node &o : of->items) {
            if (o.type != Node::Type::String) return fail(L"has an item of \"of\" that is not text");
            item.of.push_back(o.text);
        }
        out->permissions.push_back(std::move(item));
    }
    if (!text(root, L"sha256", &out->sha256, L"")) return false;
    if (out->sha256.size() != 64 || out->sha256.find_first_not_of(L"0123456789abcdef") != std::wstring::npos)
        return fail(L"has no SHA-256 of component.alc in 64 lowercase hex digits");
    return true;
}

bool Same(const Manifest &got, const Manifest &expected, std::wstring *why) {
    auto differ = [&](const std::wstring &what) {
        if (why) *why = L"its manifest.json does not say what the component does: " + what;
        return false;
    };
    if (got.sha256 != expected.sha256) return differ(L"it was written for another component.alc (its sha256 differs)");
    if (got.format != expected.format) return differ(L"format");
    if (got.lang != expected.lang) return differ(L"lang");
    if (got.text.size() != expected.text.size()) return differ(L"the languages in \"text\"");
    for (size_t i = 0; i < got.text.size(); ++i) {
        const Text &a = got.text[i], &b = expected.text[i];
        if (a.lang != b.lang) return differ(L"the languages in \"text\"");
        if (a.name != b.name) return differ(L"the name in " + b.lang);
        if (a.description != b.description) return differ(L"the description in " + b.lang);
    }
    if (got.author != expected.author) return differ(L"author");
    if (got.category != expected.category) return differ(L"category");
    if (got.preview != expected.preview) return differ(L"preview");
    if (got.permissions.size() != expected.permissions.size()) return differ(L"permissions");
    for (size_t i = 0; i < got.permissions.size(); ++i)
        if (got.permissions[i].id != expected.permissions[i].id || got.permissions[i].of != expected.permissions[i].of)
            return differ(L"permissions (" + expected.permissions[i].id + L")");
    return true;
}

}  // namespace animelogon::manifest
