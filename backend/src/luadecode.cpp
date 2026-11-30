// xml.decode, rss.decode and ics.decode for component scripts (luaenv.h): text a script fetched --
// an XML document, an RSS or Atom feed, an iCalendar file -- read into Lua values. Like json.decode
// they read text from anywhere, so they keep to bounds whatever the text is: at most
// kMaxDecodeBytes, elements nested at most kMaxXmlDepth deep, so many elements, attributes, events
// and occurrences. Each reads the text in one pass; recurring events are expanded only inside the
// window the script gives, with a bounded amount of work in all. Nothing is fetched, no DTD is read
// and no entity is expanded but XML's five and numeric character references. Text that breaks its
// format is refused (nil and why) rather than guessed at.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>

#include "lauxlib.h"
#include "lua.h"

#include "animelogon/luaenv.h"

namespace animelogon::luaenv {
namespace {

// --- text ------------------------------------------------------------------------------------

// Whether `s` is UTF-8: no overlong forms, no surrogates, nothing past U+10FFFF.
bool IsUtf8(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        int n = 0;
        unsigned long cp = 0;
        if (c >= 0xC2 && c <= 0xDF) n = 1, cp = c & 0x1F;
        else if (c >= 0xE0 && c <= 0xEF) n = 2, cp = c & 0x0F;
        else if (c >= 0xF0 && c <= 0xF4) n = 3, cp = c & 0x07;
        else return false;
        if (s.size() - i <= (size_t)n) return false;
        for (int k = 1; k <= n; ++k) {
            const unsigned char d = (unsigned char)s[i + k];
            if ((d & 0xC0) != 0x80) return false;
            cp = cp << 6 | (d & 0x3F);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += n + 1;
    }
    return true;
}

void AppendUtf8(std::string &out, unsigned long cp) {
    if (cp < 0x80) out += (char)cp;
    else if (cp < 0x800) out += (char)(0xC0 | cp >> 6), out += (char)(0x80 | (cp & 0x3F));
    else if (cp < 0x10000)
        out += (char)(0xE0 | cp >> 12), out += (char)(0x80 | (cp >> 6 & 0x3F)), out += (char)(0x80 | (cp & 0x3F));
    else
        out += (char)(0xF0 | cp >> 18), out += (char)(0x80 | (cp >> 12 & 0x3F)), out += (char)(0x80 | (cp >> 6 & 0x3F)),
            out += (char)(0x80 | (cp & 0x3F));
}

// Windows-1252's characters for 0x80..0x9F (0 where it has none); ISO 8859-1 maps them to C1
// controls, which XML refuses anyway, so both read through this table.
const unsigned short kCp1252[32] = {0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                    0x2039, 0x0152, 0,      0x017D, 0,      0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return out;
}

bool Space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// `s` cut to at most `chars` characters, on a character's boundary.
std::string Cut(std::string s, size_t chars) {
    size_t count = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (((unsigned char)s[i] & 0xC0) == 0x80) continue;
        if (count++ == chars) {
            s.resize(i);
            break;
        }
    }
    return s;
}

// --- XML -------------------------------------------------------------------------------------

constexpr size_t kMaxElements = 100000;
constexpr size_t kMaxAttributes = 32;  // of one element
constexpr size_t kMaxName = 256;       // bytes of a name

struct Element {
    std::string name;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::vector<size_t> children;
    std::string text;  // its own character data, CDATA sections included, in order
};

// The text as UTF-8: a UTF-8 byte order mark dropped, and a document that says it is ISO 8859-1 or
// Windows-1252 turned into UTF-8. Anything else that is not UTF-8 is refused.
bool AsUtf8(std::string_view in, std::string *storage, std::string_view *out, std::string *why) {
    if (in.size() >= 3 && (unsigned char)in[0] == 0xEF && (unsigned char)in[1] == 0xBB && (unsigned char)in[2] == 0xBF) in.remove_prefix(3);
    if (in.size() >= 2 && (((unsigned char)in[0] == 0xFF && (unsigned char)in[1] == 0xFE) ||
                           ((unsigned char)in[0] == 0xFE && (unsigned char)in[1] == 0xFF) || in[0] == 0 || in[1] == 0)) {
        *why = "the text is UTF-16, which is not read";
        return false;
    }
    std::string encoding;
    if (in.substr(0, 5) == "<?xml") {
        const size_t end = in.find("?>");
        if (end == std::string_view::npos || end > 1024) {
            *why = "the XML declaration is not closed";
            return false;
        }
        const std::string_view declaration = in.substr(0, end);
        const size_t at = declaration.find("encoding");
        if (at != std::string_view::npos) {
            size_t i = at + 8;
            while (i < declaration.size() && Space(declaration[i])) ++i;
            if (i < declaration.size() && declaration[i] == '=') ++i;
            while (i < declaration.size() && Space(declaration[i])) ++i;
            if (i < declaration.size() && (declaration[i] == '"' || declaration[i] == '\'')) {
                const char q = declaration[i];
                const size_t close = declaration.find(q, i + 1);
                if (close != std::string_view::npos) encoding = Lower(declaration.substr(i + 1, close - i - 1));
            }
        }
    }
    const bool single = encoding == "iso-8859-1" || encoding == "latin1" || encoding == "latin-1" || encoding == "windows-1252" ||
                        encoding == "cp1252";
    if (!encoding.empty() && !single && encoding != "utf-8" && encoding != "utf8" && encoding != "us-ascii" && encoding != "ascii") {
        *why = "the text is in " + encoding + ", not UTF-8, ISO 8859-1 or Windows-1252";
        return false;
    }
    if (single) {
        storage->clear();
        storage->reserve(in.size() + in.size() / 4);
        for (char ch : in) {
            const unsigned char c = (unsigned char)ch;
            if (c < 0x80) *storage += (char)c;
            else if (c < 0xA0 && encoding.find("1252") != std::string::npos && kCp1252[c - 0x80]) AppendUtf8(*storage, kCp1252[c - 0x80]);
            else AppendUtf8(*storage, c);
        }
        *out = *storage;
        return true;
    }
    if (!IsUtf8(in)) {
        *why = "the text is not UTF-8";
        return false;
    }
    *out = in;
    return true;
}

class XmlReader {
public:
    explicit XmlReader(std::string_view s) : s_(s) {}

    bool Run(std::vector<Element> *out) {
        out_ = out;
        out_->clear();
        std::vector<size_t> open;
        bool rooted = false;
        while (at_ < n()) {
            if (s_[at_] != '<') {
                if (open.empty()) {
                    if (!Space(s_[at_])) return Fail("text outside the root element");
                    ++at_;
                    continue;
                }
                if (!Text(&(*out_)[open.back()].text)) return false;
                continue;
            }
            if (Starts("<!--")) {
                const size_t end = s_.find("-->", at_ + 4);
                if (end == std::string_view::npos) return Fail("a comment is not closed");
                at_ = end + 3;
                continue;
            }
            if (Starts("<![CDATA[")) {
                if (open.empty()) return Fail("a CDATA section outside the root element");
                const size_t end = s_.find("]]>", at_ + 9);
                if (end == std::string_view::npos) return Fail("a CDATA section is not closed");
                if (!Chars(s_.substr(at_ + 9, end - at_ - 9))) return false;
                (*out_)[open.back()].text.append(s_.substr(at_ + 9, end - at_ - 9));
                at_ = end + 3;
                continue;
            }
            if (Starts("<!")) return Fail("a DTD or a declaration, which is not read");
            if (Starts("<?")) {
                const size_t end = s_.find("?>", at_ + 2);
                if (end == std::string_view::npos) return Fail("a processing instruction is not closed");
                at_ = end + 2;
                continue;
            }
            if (Starts("</")) {
                at_ += 2;
                std::string name;
                if (!Name(&name)) return false;
                while (at_ < n() && Space(s_[at_])) ++at_;
                if (at_ >= n() || s_[at_] != '>') return Fail("'>' missing after </" + name);
                ++at_;
                if (open.empty() || (*out_)[open.back()].name != name) return Fail("</" + name + "> closes nothing open");
                open.pop_back();
                continue;
            }
            // An element.
            ++at_;
            if (open.empty() && rooted) return Fail("a second root element");
            if (out_->size() >= kMaxElements) return Fail("more than 100000 elements");
            if (open.size() >= (size_t)kMaxJsonDepth) return Fail("elements nested too deep");
            Element e;
            if (!Name(&e.name)) return false;
            bool closed = false;
            for (;;) {
                const size_t before = at_;
                while (at_ < n() && Space(s_[at_])) ++at_;
                if (at_ >= n()) return Fail("a tag is not closed");
                if (s_[at_] == '>') {
                    ++at_;
                    break;
                }
                if (s_[at_] == '/') {
                    if (at_ + 1 >= n() || s_[at_ + 1] != '>') return Fail("'/' in a tag not before '>'");
                    at_ += 2;
                    closed = true;
                    break;
                }
                if (before == at_) return Fail("attributes are apart");
                std::string name, value;
                if (!Name(&name)) return false;
                while (at_ < n() && Space(s_[at_])) ++at_;
                if (at_ >= n() || s_[at_] != '=') return Fail("'=' missing after the attribute " + name);
                ++at_;
                while (at_ < n() && Space(s_[at_])) ++at_;
                if (!Value(&value)) return false;
                if (e.attributes.size() >= kMaxAttributes) return Fail("an element has more than 32 attributes");
                for (const auto &[k, v] : e.attributes)
                    if (k == name) return Fail("the attribute " + name + " is there twice");
                e.attributes.emplace_back(std::move(name), std::move(value));
            }
            const size_t index = out_->size();
            if (!open.empty()) (*out_)[open.back()].children.push_back(index);
            out_->push_back(std::move(e));
            rooted = true;
            if (!closed) open.push_back(index);
        }
        if (!open.empty()) return Fail("<" + (*out_)[open.back()].name + "> is not closed");
        if (!rooted) return Fail("there is no element");
        return true;
    }

    std::string why() const {
        size_t line = 1;
        for (size_t i = 0; i < std::min(at_, n()); ++i) line += s_[i] == '\n';
        return why_ + " (line " + std::to_string(line) + ")";
    }

private:
    size_t n() const { return s_.size(); }
    bool Fail(const std::string &w) {
        if (why_.empty()) why_ = w;
        return false;
    }
    bool Starts(const char *w) const { return s_.compare(at_, std::strlen(w), w) == 0; }
    static bool NameStart(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || c >= 0x80; }
    static bool NameChar(unsigned char c) { return NameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.'; }
    bool Name(std::string *out) {
        const size_t start = at_;
        if (at_ >= n() || !NameStart((unsigned char)s_[at_])) return Fail("a name expected");
        while (at_ < n() && NameChar((unsigned char)s_[at_])) ++at_;
        if (at_ - start > kMaxName) return Fail("a name longer than 256 bytes");
        out->assign(s_.substr(start, at_ - start));
        return true;
    }
    // Control characters but tab and line ends are not XML.
    bool Chars(std::string_view text) {
        for (char ch : text) {
            const unsigned char c = (unsigned char)ch;
            if (c < 0x20 && c != '\t' && c != '\n' && c != '\r') return Fail("a control character");
        }
        return true;
    }
    // A reference after '&': one of the five, or a character's number.
    bool Reference(std::string &out) {
        const size_t semi = s_.find(';', at_);
        if (semi == std::string_view::npos || semi - at_ > 12) return Fail("'&' that starts no reference");
        const std::string_view name = s_.substr(at_ + 1, semi - at_ - 1);
        at_ = semi + 1;
        if (name == "lt") return out += '<', true;
        if (name == "gt") return out += '>', true;
        if (name == "amp") return out += '&', true;
        if (name == "quot") return out += '"', true;
        if (name == "apos") return out += '\'', true;
        if (name.size() >= 2 && name[0] == '#') {
            const bool hex = name[1] == 'x';
            const std::string_view digits = name.substr(hex ? 2 : 1);
            if (digits.empty()) return Fail("an empty character reference");
            unsigned long cp = 0;
            for (char d : digits) {
                int v = -1;
                if (d >= '0' && d <= '9') v = d - '0';
                else if (hex && d >= 'a' && d <= 'f') v = d - 'a' + 10;
                else if (hex && d >= 'A' && d <= 'F') v = d - 'A' + 10;
                if (v < 0) return Fail("a character reference that is not a number");
                cp = cp * (hex ? 16 : 10) + (unsigned long)v;
                if (cp > 0x10FFFF) return Fail("a character reference past U+10FFFF");
            }
            if ((cp < 0x20 && cp != 9 && cp != 10 && cp != 13) || (cp >= 0xD800 && cp <= 0xDFFF) || cp == 0xFFFE || cp == 0xFFFF)
                return Fail("a character reference to a character XML does not have");
            AppendUtf8(out, cp);
            return true;
        }
        return Fail("the entity &" + std::string(name) + "; is not one XML has without a DTD");
    }
    bool Text(std::string *out) {
        while (at_ < n() && s_[at_] != '<') {
            const char c = s_[at_];
            if (c == '&') {
                if (!Reference(*out)) return false;
                continue;
            }
            if ((unsigned char)c < 0x20 && c != '\t' && c != '\n' && c != '\r') return Fail("a control character");
            *out += c;
            ++at_;
        }
        return true;
    }
    bool Value(std::string *out) {
        if (at_ >= n() || (s_[at_] != '"' && s_[at_] != '\'')) return Fail("an attribute's value is not quoted");
        const char q = s_[at_++];
        for (;;) {
            if (at_ >= n()) return Fail("an attribute's value is not closed");
            const char c = s_[at_];
            if (c == q) break;
            if (c == '<') return Fail("'<' in an attribute's value");
            if (c == '&') {
                if (!Reference(*out)) return false;
                continue;
            }
            if ((unsigned char)c < 0x20 && !Space(c)) return Fail("a control character");
            *out += Space(c) ? ' ' : c;  // as XML normalises an attribute's value
            ++at_;
        }
        ++at_;
        return true;
    }

    std::string_view s_;
    size_t at_ = 0;
    std::vector<Element> *out_ = nullptr;
    std::string why_;
};

bool ReadXml(std::string_view input, std::vector<Element> *out, std::string *why) {
    std::string storage;
    std::string_view text;
    if (!AsUtf8(input, &storage, &text, why)) return false;
    XmlReader reader(text);
    if (reader.Run(out)) return true;
    *why = reader.why();
    return false;
}

bool AllSpace(const std::string &s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return Space(c); });
}

void PushElement(lua_State *L, const std::vector<Element> &all, size_t i) {
    luaL_checkstack(L, 6, "elements nested too deep");
    const Element &e = all[i];
    lua_createtable(L, 0, 4);
    lua_pushlstring(L, e.name.data(), e.name.size());
    lua_setfield(L, -2, "name");
    lua_createtable(L, 0, (int)e.attributes.size());
    for (const auto &[k, v] : e.attributes) {
        lua_pushlstring(L, k.data(), k.size());
        lua_pushlstring(L, v.data(), v.size());
        lua_rawset(L, -3);
    }
    lua_setfield(L, -2, "attr");
    if (AllSpace(e.text)) lua_pushliteral(L, "");
    else lua_pushlstring(L, e.text.data(), e.text.size());
    lua_setfield(L, -2, "text");
    lua_createtable(L, (int)e.children.size(), 0);
    for (size_t k = 0; k < e.children.size(); ++k) {
        PushElement(L, all, e.children[k]);
        lua_rawseti(L, -2, (lua_Integer)(k + 1));
    }
    lua_setfield(L, -2, "children");
}

int Refuse(lua_State *L, const std::string &why) {
    lua_pushnil(L);
    lua_pushlstring(L, why.data(), why.size());
    return 2;
}

int XmlDecode(lua_State *L) {
    size_t n = 0;
    const char *s = luaL_checklstring(L, 1, &n);
    if (n > kMaxDecodeBytes) return Refuse(L, "the text is too long");
    std::vector<Element> all;
    std::string why;
    if (!ReadXml(std::string_view(s, n), &all, &why)) return Refuse(L, why);
    PushElement(L, all, 0);
    return 1;
}

// --- dates -----------------------------------------------------------------------------------

// Days from 1970-01-01 to y-m-d of the proleptic Gregorian calendar, and back (H. Hinnant's).
int64_t DaysFromCivil(int64_t y, int m, int d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
void CivilFromDays(int64_t z, int64_t *y, int *m, int *d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = yoe + era * 400 + (*m <= 2);
}
int64_t FloorDiv(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }
// 0 Monday .. 6 Sunday; 1970-01-01 was a Thursday.
int Weekday(int64_t days) { return (int)(((days + 3) % 7 + 7) % 7); }
bool Leap(int64_t y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
int DaysIn(int64_t y, int m) {
    static const int k[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && Leap(y) ? 29 : k[m - 1];
}
bool ValidDate(int64_t y, int m, int d) { return y >= 1 && y <= 9999 && m >= 1 && m <= 12 && d >= 1 && d <= DaysIn(y, m); }

int Digits(std::string_view s, size_t at, size_t count) {
    if (at + count > s.size()) return -1;
    int v = 0;
    for (size_t i = 0; i < count; ++i) {
        const char c = s[at + i];
        if (c < '0' || c > '9') return -1;
        v = v * 10 + (c - '0');
    }
    return v;
}

// An RFC 3339 / ISO 8601 date and time (Atom, dc:date): YYYY-MM-DD, then optionally THH:MM[:SS[.f]]
// and Z or +HH:MM; without a zone, UTC. Unix seconds.
bool ParseIsoDate(std::string_view s, int64_t *out) {
    while (!s.empty() && Space(s.front())) s.remove_prefix(1);
    while (!s.empty() && Space(s.back())) s.remove_suffix(1);
    const int y = Digits(s, 0, 4), m = Digits(s, 5, 2), d = Digits(s, 8, 2);
    if (y < 0 || m < 0 || d < 0 || s.size() < 10 || s[4] != '-' || s[7] != '-' || !ValidDate(y, m, d)) return false;
    int64_t t = DaysFromCivil(y, m, d) * 86400;
    size_t i = 10;
    if (i < s.size() && (s[i] == 'T' || s[i] == 't' || s[i] == ' ')) {
        const int hh = Digits(s, i + 1, 2), mm = Digits(s, i + 4, 2);
        if (hh < 0 || mm < 0 || i + 3 >= s.size() || s[i + 3] != ':' || hh > 23 || mm > 59) return false;
        t += hh * 3600 + mm * 60;
        i += 6;
        if (i < s.size() && s[i] == ':') {
            const int ss = Digits(s, i + 1, 2);
            if (ss < 0 || ss > 60) return false;
            t += std::min(ss, 59);
            i += 3;
            if (i < s.size() && (s[i] == '.' || s[i] == ',')) {
                ++i;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
            }
        }
        if (i < s.size() && (s[i] == 'Z' || s[i] == 'z')) {
            ++i;
        } else if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
            const int sign = s[i] == '-' ? -1 : 1;
            const int oh = Digits(s, i + 1, 2);
            int om = -1;
            size_t end = 0;
            if (i + 3 < s.size() && s[i + 3] == ':') om = Digits(s, i + 4, 2), end = i + 6;
            else om = Digits(s, i + 3, 2), end = i + 5;
            if (oh < 0 || om < 0 || oh > 23 || om > 59) return false;
            t -= sign * (oh * 3600 + om * 60);
            i = end;
        }
    }
    if (i != s.size()) return false;
    *out = t;
    return true;
}

// An RFC 822 date (RSS's pubDate): [Day,] DD Mon YYYY HH:MM[:SS] zone. Two-digit years are taken as
// RFC 2822 says; a missing zone is UTC.
bool ParseRfc822Date(std::string_view s, int64_t *out) {
    std::vector<std::string> words;
    std::string word;
    for (char c : s) {
        if (Space(c) || c == ',') {
            if (!word.empty()) words.push_back(std::move(word)), word.clear();
        } else {
            word += c;
        }
        if (words.size() > 8) return false;
    }
    if (!word.empty()) words.push_back(std::move(word));
    size_t w = 0;
    if (!words.empty() && !words[0].empty() && !(words[0][0] >= '0' && words[0][0] <= '9')) ++w;  // the day's name
    if (words.size() < w + 4) return false;
    const std::string &dw = words[w], mon = Lower(words[w + 1]), &yw = words[w + 2], &tw = words[w + 3];
    static const char *const kMonths[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
    int m = 0;
    for (int i = 0; i < 12; ++i)
        if (mon.compare(0, 3, kMonths[i]) == 0 && mon.size() >= 3) m = i + 1;
    const int d = dw.size() <= 2 ? Digits(dw, 0, dw.size()) : -1;
    int y = yw.size() == 4 ? Digits(yw, 0, 4) : yw.size() == 2 ? Digits(yw, 0, 2) : -1;
    if (yw.size() == 2 && y >= 0) y += y < 50 ? 2000 : 1900;
    if (!m || d < 0 || y < 0 || !ValidDate(y, m, d)) return false;
    const int hh = Digits(tw, 0, 2), mm = Digits(tw, 3, 2);
    if (hh < 0 || mm < 0 || tw.size() < 5 || tw[2] != ':' || hh > 23 || mm > 59) return false;
    int ss = 0;
    if (tw.size() == 8 && tw[5] == ':') ss = Digits(tw, 6, 2);
    else if (tw.size() != 5) return false;
    if (ss < 0 || ss > 60) return false;
    int64_t t = DaysFromCivil(y, m, d) * 86400 + hh * 3600 + mm * 60 + std::min(ss, 59);
    if (words.size() > w + 4) {
        const std::string zone = words[w + 4];
        const std::string z = Lower(zone);
        int offset = 0;
        if ((zone[0] == '+' || zone[0] == '-') && zone.size() == 5) {
            const int oh = Digits(zone, 1, 2), om = Digits(zone, 3, 2);
            if (oh < 0 || om < 0 || om > 59) return false;
            offset = (zone[0] == '-' ? -1 : 1) * (oh * 60 + om);
        } else if (z == "gmt" || z == "ut" || z == "utc" || z == "z") {
            offset = 0;
        } else {
            static const struct {
                const char *name;
                int minutes;
            } kZones[] = {{"est", -300}, {"edt", -240}, {"cst", -360}, {"cdt", -300}, {"mst", -420}, {"mdt", -360}, {"pst", -480}, {"pdt", -420}};
            bool known = false;
            for (const auto &k : kZones)
                if (z == k.name) offset = k.minutes, known = true;
            if (!known && !(z.size() == 1 && z[0] >= 'a' && z[0] <= 'z')) return false;  // military letters: taken as UTC
        }
        t -= (int64_t)offset * 60;
    }
    *out = t;
    return true;
}

// --- feeds -----------------------------------------------------------------------------------

constexpr size_t kMaxFeedItems = 1000;
constexpr size_t kDefaultFeedItems = 100;
constexpr size_t kMaxSummary = 1000;  // characters of an item's summary
constexpr size_t kMaxTitle = 500;

// HTML in a feed's text as plain words: tags left out (a break or a block where they were), the
// common character references read, runs of white space made one space, cut to `chars`.
std::string Plain(std::string_view s, size_t chars) {
    std::string out;
    out.reserve(std::min(s.size(), chars * 4 + 4));
    bool space = false;
    auto put = [&](std::string_view w) {
        if (space && !out.empty()) out += ' ';
        space = false;
        out.append(w);
    };
    size_t count = 0;
    for (size_t i = 0; i < s.size() && count <= chars;) {
        const char c = s[i];
        if (c == '<' && i + 1 < s.size() &&
            ((s[i + 1] >= 'a' && s[i + 1] <= 'z') || (s[i + 1] >= 'A' && s[i + 1] <= 'Z') || s[i + 1] == '/' || s[i + 1] == '!' || s[i + 1] == '?')) {
            const size_t end = s.find('>', i);
            if (end == std::string_view::npos) break;
            space = true;
            i = end + 1;
            continue;
        }
        if (Space(c)) {
            space = true;
            ++i;
            continue;
        }
        if (c == '&') {
            const size_t semi = s.find(';', i);
            if (semi != std::string_view::npos && semi - i <= 10) {
                const std::string name = Lower(s.substr(i + 1, semi - i - 1));
                static const struct {
                    const char *name;
                    unsigned cp;
                } kNamed[] = {{"amp", '&'},      {"lt", '<'},      {"gt", '>'},       {"quot", '"'},     {"apos", '\''},    {"nbsp", ' '},
                              {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013}, {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201C},
                              {"rdquo", 0x201D}, {"copy", 0xA9},    {"reg", 0xAE},     {"trade", 0x2122}, {"middot", 0xB7},  {"bull", 0x2022}};
                unsigned long cp = 0;
                for (const auto &k : kNamed)
                    if (name == k.name) cp = k.cp;
                if (!cp && name.size() >= 2 && name[0] == '#') {
                    const bool hex = name[1] == 'x';
                    for (size_t k = hex ? 2 : 1; k < name.size() && cp <= 0x10FFFF; ++k) {
                        const char d = name[k];
                        const int v = d >= '0' && d <= '9' ? d - '0' : hex && d >= 'a' && d <= 'f' ? d - 'a' + 10 : -1;
                        if (v < 0) {
                            cp = 0;
                            break;
                        }
                        cp = cp * (hex ? 16 : 10) + v;
                    }
                    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) || cp < 0x20) cp = 0;
                }
                if (cp) {
                    if (cp == ' ') {
                        space = true;
                    } else {
                        std::string ch;
                        AppendUtf8(ch, cp);
                        put(ch);
                        ++count;
                    }
                    i = semi + 1;
                    continue;
                }
            }
        }
        // One character, all its bytes.
        size_t len = 1;
        while (i + len < s.size() && ((unsigned char)s[i + len] & 0xC0) == 0x80) ++len;
        put(s.substr(i, len));
        ++count;
        i += len;
    }
    return Cut(out, chars);
}

// The local part of a name (after any prefix).
std::string_view Local(std::string_view name) {
    const size_t colon = name.find(':');
    return colon == std::string_view::npos ? name : name.substr(colon + 1);
}

class Feed {
public:
    explicit Feed(const std::vector<Element> &all) : all_(all) {}
    const Element &At(size_t i) const { return all_[i]; }
    // The first child of `parent` named `name`; with `local`, by its local name.
    const Element *Child(const Element &parent, std::string_view name, bool local = false) const {
        for (size_t c : parent.children)
            if (local ? Local(all_[c].name) == name : all_[c].name == name) return &all_[c];
        return nullptr;
    }
    std::string_view Attr(const Element &e, std::string_view name) const {
        for (const auto &[k, v] : e.attributes)
            if (k == name) return v;
        return {};
    }

private:
    const std::vector<Element> &all_;
};

void SetString(lua_State *L, const char *field, const std::string &value) {
    if (value.empty()) return;
    lua_pushlstring(L, value.data(), value.size());
    lua_setfield(L, -2, field);
}

std::string Trimmed(std::string_view s) {
    while (!s.empty() && Space(s.front())) s.remove_prefix(1);
    while (!s.empty() && Space(s.back())) s.remove_suffix(1);
    return std::string(s);
}

int RssDecode(lua_State *L) {
    size_t n = 0;
    const char *s = luaL_checklstring(L, 1, &n);
    size_t max = kDefaultFeedItems;
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        if (lua_getfield(L, 2, "max") != LUA_TNIL) {
            if (!lua_isinteger(L, -1) || lua_tointeger(L, -1) < 1 || lua_tointeger(L, -1) > (lua_Integer)kMaxFeedItems)
                return luaL_argerror(L, 2, "max is a whole number from 1 to 1000");
            max = (size_t)lua_tointeger(L, -1);
        }
        lua_pop(L, 1);
    }
    if (n > kMaxDecodeBytes) return Refuse(L, "the text is too long");
    std::vector<Element> all;
    std::string why;
    if (!ReadXml(std::string_view(s, n), &all, &why)) return Refuse(L, why);
    Feed f(all);
    const Element &root = all[0];
    const std::string_view rootName = Local(root.name);
    const bool atom = rootName == "feed";
    if (!atom && root.name != "rss" && rootName != "RDF") return Refuse(L, "not an RSS or Atom feed (its root is <" + root.name + ">)");
    // RSS 2.0 keeps its items in <channel>; RSS 1.0 beside it; Atom in the feed itself.
    const Element *channel = atom ? &root : f.Child(root, "channel", true);
    if (!channel) return Refuse(L, "the feed has no <channel>");
    const Element &itemsIn = root.name == "rss" ? *channel : root;
    auto text = [&](const Element *e) { return e ? Trimmed(e->text) : std::string(); };
    // An Atom link: rel="alternate" (or none) of the type wanted.
    auto atomLink = [&](const Element &e, std::string_view rel, bool image) -> std::string {
        for (size_t c : e.children) {
            const Element &l = all[c];
            if (Local(l.name) != "link") continue;
            const std::string_view r = f.Attr(l, "rel");
            if ((r.empty() ? std::string_view("alternate") : r) != rel) continue;
            if (image && Lower(f.Attr(l, "type")).rfind("image/", 0) != 0) continue;
            return Trimmed(f.Attr(l, "href"));
        }
        return {};
    };
    auto date = [&](const Element *e, bool iso) -> int64_t {
        int64_t t = 0;
        if (!e) return INT64_MIN;
        const std::string v = Trimmed(e->text);
        if (iso ? ParseIsoDate(v, &t) : (ParseRfc822Date(v, &t) || ParseIsoDate(v, &t))) return t;
        return INT64_MIN;
    };
    lua_createtable(L, 0, 6);
    SetString(L, "title", Plain(text(f.Child(*channel, "title", atom)), kMaxTitle));
    SetString(L, "link", atom ? atomLink(*channel, "alternate", false) : text(f.Child(*channel, "link")));
    SetString(L, "description", Plain(text(atom ? f.Child(*channel, "subtitle", true) : f.Child(*channel, "description")), kMaxSummary));
    {
        const int64_t updated = atom ? date(f.Child(*channel, "updated", true), true)
                                     : std::max(date(f.Child(*channel, "lastBuildDate"), false), date(f.Child(*channel, "pubDate"), false));
        if (updated != INT64_MIN) {
            lua_pushinteger(L, (lua_Integer)updated);
            lua_setfield(L, -2, "updated");
        }
    }
    lua_newtable(L);
    lua_Integer count = 0;
    for (size_t c : itemsIn.children) {
        const Element &item = all[c];
        if (Local(item.name) != (atom ? "entry" : "item")) continue;
        if ((size_t)count >= max) break;
        lua_createtable(L, 0, 7);
        SetString(L, "title", Plain(text(f.Child(item, "title", atom)), kMaxTitle));
        std::string link, id, summary, image;
        int64_t when = INT64_MIN;
        if (atom) {
            link = atomLink(item, "alternate", false);
            id = text(f.Child(item, "id", true));
            when = date(f.Child(item, "published", true), true);
            if (when == INT64_MIN) when = date(f.Child(item, "updated", true), true);
            const Element *sum = f.Child(item, "summary", true);
            if (!sum) sum = f.Child(item, "content", true);
            summary = text(sum);
            image = atomLink(item, "enclosure", true);
        } else {
            link = text(f.Child(item, "link"));
            const Element *guid = f.Child(item, "guid");
            id = text(guid);
            if (link.empty() && guid && f.Attr(*guid, "isPermaLink") != "false") link = id;
            when = date(f.Child(item, "pubDate"), false);
            if (when == INT64_MIN) when = date(f.Child(item, "dc:date"), true);
            const Element *sum = f.Child(item, "description");
            if (!sum) sum = f.Child(item, "content:encoded");
            summary = text(sum);
            if (const Element *e = f.Child(item, "enclosure"); e && Lower(f.Attr(*e, "type")).rfind("image/", 0) == 0)
                image = Trimmed(f.Attr(*e, "url"));
        }
        if (image.empty()) {
            if (const Element *t = f.Child(item, "media:thumbnail")) image = Trimmed(f.Attr(*t, "url"));
        }
        if (image.empty())
            for (size_t k : item.children) {
                const Element &m = all[k];
                if (m.name != "media:content") continue;
                if (f.Attr(m, "medium") == "image" || Lower(f.Attr(m, "type")).rfind("image/", 0) == 0) {
                    image = Trimmed(f.Attr(m, "url"));
                    break;
                }
            }
        if (image.empty())
            if (const Element *t = f.Child(item, "itunes:image")) image = Trimmed(f.Attr(*t, "href"));
        SetString(L, "link", link);
        SetString(L, "id", id);
        SetString(L, "summary", Plain(summary, kMaxSummary));
        SetString(L, "image", image);
        if (when != INT64_MIN) {
            lua_pushinteger(L, (lua_Integer)when);
            lua_setfield(L, -2, "date");
        }
        lua_rawseti(L, -2, ++count);
    }
    lua_setfield(L, -2, "items");
    return 1;
}

// --- iCalendar -------------------------------------------------------------------------------

constexpr size_t kMaxIcsLines = 500000;
constexpr size_t kMaxIcsEvents = 20000;
constexpr size_t kMaxIcsDepth = 16;
constexpr size_t kMaxRuleParts = 64;          // values of one BYDAY, BYMONTHDAY, BYMONTH
constexpr size_t kDefaultOccurrences = 200;
constexpr size_t kMaxOccurrences = 2000;
constexpr size_t kMaxCollected = 100000;      // occurrences gathered before the earliest are kept
constexpr int64_t kExpansionBudget = 5000000; // candidate days looked at, all events together
constexpr int64_t kMaxWindow = 366 * 86400;
constexpr size_t kMaxDescription = 2000;

struct Property {
    std::string name;  // upper case
    std::vector<std::pair<std::string, std::string>> params;  // names upper case
    std::string value;
    size_t line = 0;
    std::string Param(const char *key) const {
        for (const auto &[k, v] : params)
            if (k == key) return v;
        return {};
    }
};

struct Component {
    std::string name;
    std::vector<Property> properties;
    std::vector<size_t> children;
    const Property *Find(const char *key) const {
        for (const Property &p : properties)
            if (p.name == key) return &p;
        return nullptr;
    }
};

// A moment as written: a wall-clock time (or a date's midnight) in seconds from 1970-01-01 of that
// clock, and whose clock it is.
struct When {
    int64_t civil = 0;
    bool date = false;
    enum class Zone { Utc, Floating, Named } zone = Zone::Floating;
    std::string tzid;
};

struct Rule {
    enum class Freq { Daily, Weekly, Monthly, Yearly } freq = Freq::Daily;
    int interval = 1;
    int64_t count = 0;  // 0: no COUNT
    bool hasUntil = false;
    When until;
    std::vector<std::pair<int, int>> byday;  // ordinal (0 for every), weekday 0 Monday..6 Sunday
    std::vector<int> bymonthday, bymonth;
    int wkst = 0;
    bool supported = true;  // false: a part this reader does not expand (the first occurrence alone)
};

struct Observance {
    int64_t start = 0;  // civil, in the offset it starts from
    int from = 0, to = 0;  // seconds east of UTC
    bool hasRule = false;
    Rule rule;
    std::vector<int64_t> dates;  // RDATE, civil
};

class Ics {
public:
    explicit Ics(std::string_view s) : s_(s) {}

    bool Read(std::string *why) {
        why_ = why;
        // Lines unfolded: a line that starts with a space or a tab goes on the one before.
        std::vector<std::pair<std::string, size_t>> lines;
        size_t at = 0, number = 0;
        while (at < s_.size()) {
            size_t end = s_.find('\n', at);
            if (end == std::string_view::npos) end = s_.size();
            ++number;
            std::string_view line = s_.substr(at, end - at);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            at = end + 1;
            if (!line.empty() && (line[0] == ' ' || line[0] == '\t')) {
                if (lines.empty()) return Fail("a folded line with nothing before it", number);
                lines.back().first.append(line.substr(1));
                continue;
            }
            if (line.empty()) continue;
            if (lines.size() >= kMaxIcsLines) return Fail("more than 500000 lines", number);
            lines.emplace_back(std::string(line), number);
        }
        std::vector<size_t> open;
        bool calendar = false;
        for (auto &[line, n] : lines) {
            Property p;
            if (!Parse(line, n, &p)) return false;
            if (p.name == "BEGIN") {
                const std::string kind = Upper(p.value);
                if (open.size() >= kMaxIcsDepth) return Fail("components nested too deep", n);
                if (open.empty() && kind != "VCALENDAR") return Fail("the text does not start with BEGIN:VCALENDAR", n);
                if (kind == "VEVENT" && ++events_ > kMaxIcsEvents) return Fail("more than 20000 events", n);
                if (open.empty()) calendar = true;
                const size_t index = components_.size();
                if (!open.empty()) components_[open.back()].children.push_back(index);
                components_.push_back({kind, {}, {}});
                open.push_back(index);
                continue;
            }
            if (p.name == "END") {
                if (open.empty() || components_[open.back()].name != Upper(p.value)) return Fail("END:" + p.value + " ends nothing begun", n);
                open.pop_back();
                continue;
            }
            if (open.empty()) return Fail("a property outside BEGIN:VCALENDAR", n);
            components_[open.back()].properties.push_back(std::move(p));
        }
        if (!open.empty()) return Fail(components_[open.back()].name + " is not ended", number);
        if (!calendar) return Fail("there is no VCALENDAR", number);
        // The time zones the calendar defines, by TZID.
        for (const Component &c : components_)
            if (c.name == "VTIMEZONE" && !Zone(c)) return false;
        return true;
    }

    // The calendar's name, if it says one.
    std::string Name() const {
        for (const Property &p : components_[0].properties)
            if (p.name == "X-WR-CALNAME") return Unescape(p.value);
        return {};
    }

    // Each event's occurrences: inside [from, to) when `window`, else each event once as written.
    struct Occurrence {
        int64_t start = 0, finish = 0;
        bool allDay = false, recurring = false;
        const Component *event = nullptr;
    };
    bool Occurrences(bool window, int64_t from, int64_t to, size_t max, std::vector<Occurrence> *out) {
        // A changed occurrence of a recurring event is an event of its own with the same UID and the
        // RECURRENCE-ID of the occurrence it replaces, which the expansion then leaves out.
        std::map<std::string, std::set<int64_t>> replaced;
        for (const Component &c : components_) {
            if (c.name != "VEVENT") continue;
            const Property *rid = c.Find("RECURRENCE-ID"), *uid = c.Find("UID");
            if (!rid || !uid) continue;
            When w;
            if (!ParseWhen(*rid, rid->value, &w)) return false;
            replaced[uid->value].insert(Utc(w));
        }
        for (const Component &c : components_) {
            if (c.name != "VEVENT") continue;
            const Property *dtstart = c.Find("DTSTART");
            if (!dtstart) continue;  // nothing to place it at
            When start;
            if (!ParseWhen(*dtstart, dtstart->value, &start)) return false;
            if (const Property *status = c.Find("STATUS"); status && Upper(status->value) == "CANCELLED") continue;
            // How long each occurrence lasts.
            int64_t length = start.date ? 86400 : 0;
            if (const Property *dtend = c.Find("DTEND")) {
                When end;
                if (!ParseWhen(*dtend, dtend->value, &end)) return false;
                length = start.date ? (end.civil - start.civil) : Utc(end) - Utc(start);
            } else if (const Property *duration = c.Find("DURATION")) {
                if (!ParseDuration(duration->value, &length)) return Fail("DURATION is not a duration", duration->line);
            }
            length = std::max<int64_t>(length, 0);
            const Property *rrule = c.Find("RRULE"), *uid = c.Find("UID");
            const bool master = !c.Find("RECURRENCE-ID");
            Rule rule;
            bool recurs = false;
            if (rrule && master) {
                if (!ParseRule(rrule->value, start, &rule)) return Fail("RRULE is not a rule this reader takes", rrule->line);
                recurs = rule.supported;
            }
            std::vector<When> extra;  // RDATE
            std::set<int64_t> excluded;
            for (const Property &p : c.properties) {
                if (p.name != "RDATE" && p.name != "EXDATE") continue;
                if (Upper(p.Param("VALUE")) == "PERIOD") continue;
                size_t a = 0;
                while (a <= p.value.size()) {
                    size_t b = p.value.find(',', a);
                    if (b == std::string::npos) b = p.value.size();
                    When w;
                    if (!ParseWhen(p, p.value.substr(a, b - a), &w)) return false;
                    if (p.name == "RDATE") {
                        if (extra.size() < kMaxRuleParts * 16) extra.push_back(w);
                    } else {
                        excluded.insert(Utc(w));
                    }
                    a = b + 1;
                }
            }
            const bool recurring = recurs || !extra.empty();
            auto emit = [&](const When &w) {
                if (out->size() >= kMaxCollected) return;
                const int64_t utcStart = Utc(w);
                if (excluded.count(utcStart)) return;
                if (master && uid && replaced.count(uid->value) && replaced[uid->value].count(utcStart)) return;
                Occurrence o;
                o.event = &c;
                o.allDay = w.date;
                o.recurring = recurring;
                if (w.date) {
                    o.start = LocalMidnight(w.civil);
                    o.finish = LocalMidnight(w.civil + std::max<int64_t>(length, 86400));
                } else {
                    o.start = utcStart;
                    o.finish = utcStart + length;
                }
                if (window && !(o.start < to && (o.finish > from || (o.finish == o.start && o.start >= from)))) return;
                out->push_back(o);
            };
            if (!window || !recurring) {
                emit(start);
                if (!window) continue;
            }
            if (recurs) {
                const size_t before = out->size();
                if (!Expand(rule, start, from - length - 2 * 86400, to + 2 * 86400, max, [&](const When &w) {
                        emit(w);
                        return out->size() - before < max;
                    }))
                    return false;
            } else if (!extra.empty()) {
                emit(start);
            }
            for (const When &w : extra) emit(w);
        }
        std::stable_sort(out->begin(), out->end(), [](const Occurrence &a, const Occurrence &b) { return a.start < b.start; });
        if (out->size() > max) out->resize(max);
        return true;
    }

    static std::string Unescape(std::string_view v) {
        std::string out;
        out.reserve(v.size());
        for (size_t i = 0; i < v.size(); ++i) {
            if (v[i] != '\\' || i + 1 >= v.size()) {
                out += v[i];
                continue;
            }
            const char e = v[++i];
            out += e == 'n' || e == 'N' ? '\n' : e;
        }
        return out;
    }

private:
    bool Fail(const std::string &w, size_t line) {
        if (why_ && why_->empty()) *why_ = w + " (line " + std::to_string(line) + ")";
        return false;
    }
    static std::string Upper(std::string_view s) {
        std::string out(s);
        for (char &c : out)
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        return out;
    }

    // name *(";" param) ":" value, the param values maybe quoted.
    bool Parse(const std::string &line, size_t number, Property *out) {
        size_t i = 0;
        auto nameChar = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'; };
        while (i < line.size() && nameChar(line[i])) ++i;
        if (i == 0 || i > 128) return Fail("a line that is not a property", number);
        out->name = Upper(std::string_view(line).substr(0, i));
        out->line = number;
        while (i < line.size() && line[i] == ';') {
            const size_t start = ++i;
            while (i < line.size() && nameChar(line[i])) ++i;
            if (i == start || i >= line.size() || line[i] != '=') return Fail("a parameter without a value", number);
            const std::string name = Upper(std::string_view(line).substr(start, i - start));
            ++i;
            std::string value;
            for (bool first = true; first || (i < line.size() && line[i] == ','); first = false) {
                if (!first) {
                    value += ',';
                    ++i;
                }
                if (i < line.size() && line[i] == '"') {
                    const size_t close = line.find('"', i + 1);
                    if (close == std::string::npos) return Fail("a quoted parameter is not closed", number);
                    value.append(line, i + 1, close - i - 1);
                    i = close + 1;
                } else {
                    const size_t v = i;
                    while (i < line.size() && line[i] != ';' && line[i] != ':' && line[i] != ',') ++i;
                    value.append(line, v, i - v);
                }
            }
            if (out->params.size() < 32) out->params.emplace_back(name, std::move(value));
        }
        if (i >= line.size() || line[i] != ':') return Fail("':' missing in a property", number);
        out->value = line.substr(i + 1);
        for (char ch : out->value)
            if ((unsigned char)ch < 0x20 && ch != '\t') return Fail("a control character", number);
        return true;
    }

    // A DATE (YYYYMMDD) or DATE-TIME (YYYYMMDDTHHMMSS, Z for UTC) of the property `p`.
    bool ParseWhen(const Property &p, std::string_view text, When *out) {
        while (!text.empty() && Space(text.back())) text.remove_suffix(1);
        const int y = Digits(text, 0, 4), m = Digits(text, 4, 2), d = Digits(text, 6, 2);
        if (y < 0 || m < 0 || d < 0 || !ValidDate(y, m, d)) return Fail(p.name + " is not a date", p.line);
        When w;
        w.civil = DaysFromCivil(y, m, d) * 86400;
        if (text.size() == 8) {
            w.date = true;
            *out = w;
            return true;
        }
        const int hh = Digits(text, 9, 2), mm = Digits(text, 11, 2), ss = Digits(text, 13, 2);
        if (text.size() < 15 || text[8] != 'T' || hh < 0 || mm < 0 || ss < 0 || hh > 23 || mm > 59 || ss > 60)
            return Fail(p.name + " is not a date and time", p.line);
        w.civil += hh * 3600 + mm * 60 + std::min(ss, 59);
        if (text.size() == 16 && text[15] == 'Z') {
            w.zone = When::Zone::Utc;
        } else if (text.size() != 15) {
            return Fail(p.name + " is not a date and time", p.line);
        } else if (const std::string tzid = p.Param("TZID"); !tzid.empty()) {
            w.zone = When::Zone::Named;
            w.tzid = tzid;
        }
        *out = w;
        return true;
    }

    static bool ParseDuration(std::string_view v, int64_t *out) {
        int sign = 1;
        size_t i = 0;
        if (i < v.size() && (v[i] == '+' || v[i] == '-')) sign = v[i++] == '-' ? -1 : 1;
        if (i >= v.size() || v[i++] != 'P') return false;
        int64_t total = 0, number = -1;
        bool time = false, any = false;
        for (; i < v.size(); ++i) {
            const char c = v[i];
            if (c >= '0' && c <= '9') {
                number = (number < 0 ? 0 : number) * 10 + (c - '0');
                if (number > 100000000) return false;
                continue;
            }
            if (c == 'T' && number < 0) {
                time = true;
                continue;
            }
            if (number < 0) return false;
            const int64_t unit = c == 'W' && !time ? 604800 : c == 'D' && !time ? 86400 : c == 'H' && time ? 3600 : c == 'M' && time ? 60 : c == 'S' && time ? 1 : 0;
            if (!unit) return false;
            total += number * unit;
            number = -1;
            any = true;
        }
        if (!any || number >= 0) return false;
        *out = sign * total;
        return true;
    }

    // RRULE's parts. A part this reader does not expand leaves the rule unsupported.
    bool ParseRule(const std::string &text, const When &start, Rule *out) {
        Rule r;
        bool freq = false;
        size_t a = 0;
        while (a < text.size()) {
            size_t b = text.find(';', a);
            if (b == std::string::npos) b = text.size();
            const std::string part = text.substr(a, b - a);
            a = b + 1;
            const size_t eq = part.find('=');
            if (eq == std::string::npos) return false;
            const std::string key = Upper(std::string_view(part).substr(0, eq)), value = Upper(std::string_view(part).substr(eq + 1));
            auto number = [](const std::string &s, int64_t lo, int64_t hi, int64_t *v) {
                if (s.empty() || s.size() > 9) return false;
                size_t i = s[0] == '-' || s[0] == '+' ? 1 : 0;
                if (i == s.size()) return false;
                int64_t x = 0;
                for (; i < s.size(); ++i) {
                    if (s[i] < '0' || s[i] > '9') return false;
                    x = x * 10 + (s[i] - '0');
                }
                if (s[0] == '-') x = -x;
                *v = x;
                return x >= lo && x <= hi;
            };
            auto list = [&](const std::string &s, int64_t lo, int64_t hi, std::vector<int> *v) {
                size_t i = 0;
                while (i <= s.size()) {
                    size_t j = s.find(',', i);
                    if (j == std::string::npos) j = s.size();
                    int64_t x = 0;
                    if (!number(s.substr(i, j - i), lo, hi, &x) || x == 0 || v->size() >= kMaxRuleParts) return false;
                    v->push_back((int)x);
                    i = j + 1;
                }
                return true;
            };
            int64_t x = 0;
            if (key == "FREQ") {
                freq = true;
                if (value == "DAILY") r.freq = Rule::Freq::Daily;
                else if (value == "WEEKLY") r.freq = Rule::Freq::Weekly;
                else if (value == "MONTHLY") r.freq = Rule::Freq::Monthly;
                else if (value == "YEARLY") r.freq = Rule::Freq::Yearly;
                else if (value == "SECONDLY" || value == "MINUTELY" || value == "HOURLY") r.supported = false;
                else return false;
            } else if (key == "INTERVAL") {
                if (!number(value, 1, 1000, &x)) return false;
                r.interval = (int)x;
            } else if (key == "COUNT") {
                if (!number(value, 1, 100000, &x)) return false;
                r.count = x;
            } else if (key == "UNTIL") {
                Property p;
                p.name = "UNTIL";
                if (start.zone == When::Zone::Named) p.params.emplace_back("TZID", start.tzid);
                if (!ParseWhen(p, value, &r.until)) return false;
                r.hasUntil = true;
            } else if (key == "BYMONTH") {
                if (!list(value, 1, 12, &r.bymonth)) return false;
            } else if (key == "BYMONTHDAY") {
                if (!list(value, -31, 31, &r.bymonthday)) return false;
            } else if (key == "BYDAY") {
                size_t i = 0;
                while (i <= value.size()) {
                    size_t j = value.find(',', i);
                    if (j == std::string::npos) j = value.size();
                    const std::string d = value.substr(i, j - i);
                    i = j + 1;
                    if (d.size() < 2 || r.byday.size() >= kMaxRuleParts) return false;
                    static const char *const kDays[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
                    int wd = -1;
                    for (int k = 0; k < 7; ++k)
                        if (d.compare(d.size() - 2, 2, kDays[k]) == 0) wd = k;
                    int64_t ord = 0;
                    if (wd < 0 || (d.size() > 2 && (!number(d.substr(0, d.size() - 2), -53, 53, &ord) || ord == 0))) return false;
                    r.byday.emplace_back((int)ord, wd);
                }
            } else if (key == "WKST") {
                static const char *const kDays[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
                bool known = false;
                for (int k = 0; k < 7; ++k)
                    if (value == kDays[k]) r.wkst = k, known = true;
                if (!known) return false;
            } else if (key == "BYSETPOS" || key == "BYYEARDAY" || key == "BYWEEKNO" || key == "BYHOUR" || key == "BYMINUTE" || key == "BYSECOND") {
                r.supported = false;
            } else if (key.rfind("X-", 0) != 0) {
                return false;
            }
        }
        if (!freq) return false;
        // Ordinals belong to monthly and yearly rules.
        if (r.freq == Rule::Freq::Daily || r.freq == Rule::Freq::Weekly)
            for (const auto &[ord, wd] : r.byday)
                if (ord) return false;
        if (r.freq == Rule::Freq::Weekly && !r.bymonthday.empty()) return false;
        *out = r;
        return true;
    }

    // The days of month m of year y a monthly (or yearly) rule gives, in order; `day` is the start's
    // day of the month, for a rule that names no days.
    static void DaysOf(const Rule &r, int64_t y, int m, int day, std::vector<int64_t> *out) {
        out->clear();
        const int dim = DaysIn(y, m);
        const int64_t first = DaysFromCivil(y, m, 1);
        auto weekdayOk = [&](int64_t d) {
            if (r.byday.empty()) return true;
            for (const auto &[ord, wd] : r.byday)
                if (wd == Weekday(d)) return true;
            return false;
        };
        if (!r.bymonthday.empty()) {
            for (int md : r.bymonthday) {
                const int actual = md > 0 ? md : dim + md + 1;
                if (actual >= 1 && actual <= dim && weekdayOk(first + actual - 1)) out->push_back(first + actual - 1);
            }
        } else if (!r.byday.empty()) {
            for (const auto &[ord, wd] : r.byday) {
                const int offset = (wd - Weekday(first) + 7) % 7;  // the first such weekday
                if (ord == 0) {
                    for (int d = offset; d < dim; d += 7) out->push_back(first + d);
                } else if (ord > 0) {
                    const int d = offset + (ord - 1) * 7;
                    if (d < dim) out->push_back(first + d);
                } else {
                    const int64_t last = first + dim - 1;
                    const int back = (Weekday(last) - wd + 7) % 7;
                    const int64_t d = last - back + (ord + 1) * 7;
                    if (d >= first) out->push_back(d);
                }
            }
        } else if (day <= dim) {
            out->push_back(first + day - 1);
        }
        std::sort(out->begin(), out->end());
        out->erase(std::unique(out->begin(), out->end()), out->end());
    }

    // Calls `take` for each occurrence of `rule` from `start` on, in order: the start first, then what
    // the rule gives after it, until COUNT, UNTIL, the civil time `stop`, or `take` says enough.
    // `skipTo` (civil) lets a rule without COUNT leap over the periods before it.
    template <class Take>
    bool Expand(const Rule &r, const When &start, int64_t skipTo, int64_t stop, size_t max, Take take) {
        (void)max;
        const int64_t tod = start.civil - FloorDiv(start.civil, 86400) * 86400;
        const int64_t d0 = FloorDiv(start.civil, 86400);
        int64_t y0 = 0;
        int m0 = 0, dd0 = 0;
        CivilFromDays(d0, &y0, &m0, &dd0);
        int64_t untilCivil = INT64_MAX;
        if (r.hasUntil) untilCivil = r.until.date ? r.until.civil + 86399 : CivilIn(start, Utc(r.until), r.until);
        // The UTC moments in the zone of the start convert back with the zone's offset of then.
        int64_t emitted = 0;
        bool done = false;
        auto emit = [&](int64_t day) {
            const int64_t t = day * 86400 + tod;
            if (t <= start.civil && emitted > 0) return true;  // the start is taken already
            if (t > untilCivil || t > stop) return false;
            if (r.count && emitted >= r.count) return false;
            ++emitted;
            When w = start;
            w.civil = t;
            if (!take(w)) return false;
            return true;
        };
        if (!emit(d0)) return true;
        auto spend = [&](int64_t n) {
            budget_ -= n;
            if (budget_ < 0) {
                done = true;
                if (why_ && why_->empty()) *why_ = "the calendar's recurring events go on too long to read";
            }
            return !done;
        };
        const int64_t stopDay = FloorDiv(stop, 86400) + 1;
        const bool leap = r.count == 0;
        const int64_t skipDay = FloorDiv(skipTo, 86400);
        auto monthOk = [&](int m) { return r.bymonth.empty() || std::find(r.bymonth.begin(), r.bymonth.end(), m) != r.bymonth.end(); };
        switch (r.freq) {
            case Rule::Freq::Daily: {
                int64_t day = d0;
                if (leap && skipDay > day) day += (skipDay - day) / r.interval * r.interval;
                for (;; day += r.interval) {
                    if (day <= d0) continue;
                    if (day > stopDay || !spend(1)) break;
                    int64_t y;
                    int m, d;
                    CivilFromDays(day, &y, &m, &d);
                    if (!monthOk(m)) continue;
                    if (!r.bymonthday.empty()) {
                        const int dim = DaysIn(y, m);
                        bool ok = false;
                        for (int md : r.bymonthday) ok = ok || (md > 0 ? md : dim + md + 1) == d;
                        if (!ok) continue;
                    }
                    if (!r.byday.empty() && std::none_of(r.byday.begin(), r.byday.end(), [&](const auto &b) { return b.second == Weekday(day); }))
                        continue;
                    if (!emit(day)) break;
                }
                break;
            }
            case Rule::Freq::Weekly: {
                std::vector<int> days;  // offsets from the week's start
                if (r.byday.empty()) days.push_back((Weekday(d0) - r.wkst + 7) % 7);
                for (const auto &[ord, wd] : r.byday) days.push_back((wd - r.wkst + 7) % 7);
                std::sort(days.begin(), days.end());
                days.erase(std::unique(days.begin(), days.end()), days.end());
                int64_t week = d0 - (Weekday(d0) - r.wkst + 7) % 7;
                const int64_t step = 7LL * r.interval;
                if (leap && skipDay > week + step) week += (skipDay - week) / step * step;
                for (bool going = true; going; week += step) {
                    if (week > stopDay || !spend((int64_t)days.size())) break;
                    for (int offset : days) {
                        const int64_t day = week + offset;
                        if (day <= d0) continue;
                        int64_t y;
                        int m, d;
                        CivilFromDays(day, &y, &m, &d);
                        if (!monthOk(m)) continue;
                        if (!emit(day)) {
                            going = false;
                            break;
                        }
                    }
                }
                break;
            }
            case Rule::Freq::Monthly:
            case Rule::Freq::Yearly: {
                const bool monthly = r.freq == Rule::Freq::Monthly;
                std::vector<int64_t> days;
                int64_t index = y0 * 12 + (m0 - 1);  // months from year 0
                const int64_t step = monthly ? r.interval : 12LL * r.interval;
                if (leap) {
                    int64_t sy = 0;
                    int sm = 0, sd = 0;
                    CivilFromDays(skipDay, &sy, &sm, &sd);
                    const int64_t skipIndex = sy * 12 + (sm - 1) - 12;  // a year early: a yearly rule's months come later in it
                    if (skipIndex > index) index += (skipIndex - index) / step * step;
                }
                for (bool going = true; going;) {
                    std::vector<int> months;
                    int64_t y = FloorDiv(index, 12);
                    if (monthly) {
                        months.push_back((int)(index - y * 12) + 1);
                    } else {
                        if (r.bymonth.empty()) months.push_back(m0);
                        else months = r.bymonth, std::sort(months.begin(), months.end());
                    }
                    if (DaysFromCivil(y, months.front(), 1) > stopDay || !spend((int64_t)months.size())) break;
                    for (int m : months) {
                        if (monthly && !monthOk(m)) continue;
                        DaysOf(r, y, m, dd0, &days);
                        for (int64_t day : days) {
                            if (day <= d0) continue;
                            if (!emit(day)) {
                                going = false;
                                break;
                            }
                        }
                        if (!going) break;
                    }
                    index += step;
                    if (FloorDiv(index, 12) > 9999) break;
                }
                break;
            }
        }
        return !done;
    }

    // --- time zones ------------------------------------------------------------------------

    static int ParseOffset(const std::string &v, bool *ok) {
        *ok = false;
        if (v.size() != 5 && v.size() != 7) return 0;
        const int sign = v[0] == '-' ? -1 : v[0] == '+' ? 1 : 0;
        const int h = Digits(v, 1, 2), m = Digits(v, 3, 2), s = v.size() == 7 ? Digits(v, 5, 2) : 0;
        if (!sign || h < 0 || m < 0 || s < 0 || h > 23 || m > 59) return 0;
        *ok = true;
        return sign * (h * 3600 + m * 60 + s);
    }

    bool Zone(const Component &c) {
        const Property *id = c.Find("TZID");
        if (!id || zones_.size() >= 64) return true;  // one without an id, or past the most, is not used
        std::vector<Observance> &obs = zones_[id->value];
        obs.clear();
        for (size_t k : c.children) {
            const Component &o = components_[k];
            if (o.name != "STANDARD" && o.name != "DAYLIGHT") continue;
            const Property *start = o.Find("DTSTART"), *from = o.Find("TZOFFSETFROM"), *to = o.Find("TZOFFSETTO");
            if (!start || !from || !to) return Fail("a time zone's part without DTSTART, TZOFFSETFROM or TZOFFSETTO", c.properties.empty() ? 0 : c.properties[0].line);
            Observance ob;
            When w;
            Property plain = *start;
            plain.params.clear();
            if (!ParseWhen(plain, start->value, &w)) return false;
            bool ok1 = false, ok2 = false;
            ob.start = w.civil;
            ob.from = ParseOffset(from->value, &ok1);
            ob.to = ParseOffset(to->value, &ok2);
            if (!ok1 || !ok2) return Fail("a time zone's offset is not one", from->line);
            if (const Property *rr = o.Find("RRULE")) {
                if (!ParseRule(rr->value, w, &ob.rule) || !ob.rule.supported) return Fail("a time zone's RRULE is not one this reader takes", rr->line);
                ob.hasRule = true;
            }
            for (const Property &p : o.properties)
                if (p.name == "RDATE" && ob.dates.size() < 256) {
                    Property q = p;
                    q.params.clear();
                    When rd;
                    if (ParseWhen(q, p.value.substr(0, std::min<size_t>(p.value.size(), 16)), &rd)) ob.dates.push_back(rd.civil);
                }
            if (obs.size() < 64) obs.push_back(std::move(ob));
        }
        if (obs.empty()) zones_.erase(id->value);
        return true;
    }

    // The latest moment (UTC) at or before `u` that `o` came into force; INT64_MIN for none.
    int64_t Onset(const Observance &o, int64_t u) const {
        int64_t best = INT64_MIN;
        auto consider = [&](int64_t civil) {
            const int64_t t = civil - o.from;
            if (civil >= o.start && t <= u && t > best) best = t;
        };
        consider(o.start);
        for (int64_t d : o.dates) consider(d);
        if (o.hasRule && o.rule.freq == Rule::Freq::Yearly) {
            int64_t y = 0;
            int m = 0, d = 0;
            CivilFromDays(FloorDiv(u + o.from, 86400), &y, &m, &d);
            const int64_t tod = o.start - FloorDiv(o.start, 86400) * 86400;
            int64_t ys = 0;
            int ms = 0, ds = 0;
            CivilFromDays(FloorDiv(o.start, 86400), &ys, &ms, &ds);
            std::vector<int64_t> days;
            for (int64_t year = y - 1; year <= y; ++year) {
                if ((year - ys) % o.rule.interval != 0) continue;
                const std::vector<int> months = o.rule.bymonth.empty() ? std::vector<int>{ms} : o.rule.bymonth;
                for (int month : months) {
                    DaysOf(o.rule, year, month, ds, &days);
                    for (int64_t day : days) {
                        const int64_t civil = day * 86400 + tod;
                        if (o.rule.hasUntil && civil - o.from > (o.rule.until.zone == When::Zone::Utc ? o.rule.until.civil : o.rule.until.civil - o.from))
                            continue;
                        consider(civil);
                    }
                }
            }
        }
        return best;
    }

    // The offset (seconds east of UTC) of `zone` at the UTC moment `u`.
    int OffsetAt(const std::vector<Observance> &zone, int64_t u) const {
        int64_t best = INT64_MIN;
        int offset = zone.front().from, earliest = 0;
        int64_t first = INT64_MAX;
        for (size_t i = 0; i < zone.size(); ++i) {
            const int64_t t = Onset(zone[i], u);
            if (t != INT64_MIN && t >= best) best = t, offset = zone[i].to;
            if (zone[i].start < first) first = zone[i].start, earliest = (int)i;
        }
        if (best == INT64_MIN) offset = zone[earliest].from;
        return offset;
    }

    // The UTC moment of `w`.
    int64_t Utc(const When &w) const {
        if (w.zone == When::Zone::Utc) return w.civil;
        if (w.zone == When::Zone::Named) {
            const auto z = zones_.find(w.tzid);
            if (z != zones_.end()) {
                int offset = OffsetAt(z->second, w.civil - z->second.front().to);
                const int second = OffsetAt(z->second, w.civil - offset);
                if (second != offset) offset = second;
                return w.civil - offset;
            }
        }
        // A floating time, or a zone the calendar does not define: this computer's own.
        return w.date ? LocalMidnight(w.civil) : LocalToUtc(w.civil);
    }

    // The civil time in the zone of `like` of the UTC moment `u`.
    int64_t CivilIn(const When &like, int64_t u, const When &said) const {
        if (said.zone != When::Zone::Utc) return said.civil;  // written in the start's own clock
        if (like.zone == When::Zone::Utc) return u;
        if (like.zone == When::Zone::Named) {
            const auto z = zones_.find(like.tzid);
            if (z != zones_.end()) return u + OffsetAt(z->second, u);
        }
        return UtcToLocal(u);
    }

    static int64_t FromFileTime(const FILETIME &f) {
        const uint64_t ticks = (uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime;
        return (int64_t)(ticks / 10000000ULL) - 11644473600LL;
    }
    static bool ToSystemTime(int64_t civil, SYSTEMTIME *st) {
        const int64_t ticks = (civil + 11644473600LL) * 10000000LL;
        if (ticks < 0) return false;
        FILETIME f{(DWORD)(ticks & 0xFFFFFFFF), (DWORD)(ticks >> 32)};
        return FileTimeToSystemTime(&f, st) != FALSE;
    }
    static int64_t LocalToUtc(int64_t civil) {
        SYSTEMTIME local{}, utc{};
        FILETIME f{};
        if (!ToSystemTime(civil, &local) || !TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc) || !SystemTimeToFileTime(&utc, &f)) return civil;
        return FromFileTime(f);
    }
    static int64_t UtcToLocal(int64_t u) {
        SYSTEMTIME utc{}, local{};
        FILETIME f{};
        if (!ToSystemTime(u, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) || !SystemTimeToFileTime(&local, &f)) return u;
        return FromFileTime(f);
    }
    static int64_t LocalMidnight(int64_t civil) { return LocalToUtc(FloorDiv(civil, 86400) * 86400); }

    std::string_view s_;
    std::string *why_ = nullptr;
    std::vector<Component> components_;
    std::map<std::string, std::vector<Observance>> zones_;
    size_t events_ = 0;
    int64_t budget_ = kExpansionBudget;
};

void SetText(lua_State *L, const char *field, const Component &c, const char *property, size_t chars) {
    const Property *p = c.Find(property);
    if (!p) return;
    const std::string text = Cut(Ics::Unescape(p->value), chars);
    if (text.empty()) return;
    lua_pushlstring(L, text.data(), text.size());
    lua_setfield(L, -2, field);
}

int IcsDecode(lua_State *L) {
    size_t n = 0;
    const char *s = luaL_checklstring(L, 1, &n);
    bool window = false;
    int64_t from = 0, to = 0;
    size_t max = kDefaultOccurrences;
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        const int f = lua_getfield(L, 2, "from"), t = lua_getfield(L, 2, "to");
        if (f != LUA_TNIL || t != LUA_TNIL) {
            if (!lua_isinteger(L, -2) || !lua_isinteger(L, -1)) return luaL_argerror(L, 2, "from and to are whole numbers of seconds (os.time())");
            from = lua_tointeger(L, -2);
            to = lua_tointeger(L, -1);
            if (to <= from || to - from > kMaxWindow) return luaL_argerror(L, 2, "the window from..to is at most a year long and ends after it begins");
            window = true;
        }
        lua_pop(L, 2);
        if (lua_getfield(L, 2, "max") != LUA_TNIL) {
            if (!lua_isinteger(L, -1) || lua_tointeger(L, -1) < 1 || lua_tointeger(L, -1) > (lua_Integer)kMaxOccurrences)
                return luaL_argerror(L, 2, "max is a whole number from 1 to 2000");
            max = (size_t)lua_tointeger(L, -1);
        }
        lua_pop(L, 1);
    }
    if (n > kMaxDecodeBytes) return Refuse(L, "the text is too long");
    const std::string_view text(s, n);
    if (!IsUtf8(text)) return Refuse(L, "the text is not UTF-8");
    std::string why;
    Ics ics(text.substr(text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0));
    if (!ics.Read(&why)) return Refuse(L, why);
    std::vector<Ics::Occurrence> occurrences;
    if (!ics.Occurrences(window, from, to, max, &occurrences)) return Refuse(L, why.empty() ? "the calendar could not be read" : why);
    lua_createtable(L, 0, 2);
    const std::string name = Cut(ics.Name(), kMaxTitle);
    SetString(L, "name", name);
    lua_createtable(L, (int)occurrences.size(), 0);
    lua_Integer i = 0;
    for (const Ics::Occurrence &o : occurrences) {
        lua_createtable(L, 0, 8);
        SetText(L, "summary", *o.event, "SUMMARY", kMaxTitle);
        SetText(L, "location", *o.event, "LOCATION", kMaxTitle);
        SetText(L, "description", *o.event, "DESCRIPTION", kMaxDescription);
        SetText(L, "uid", *o.event, "UID", kMaxTitle);
        lua_pushinteger(L, (lua_Integer)o.start);
        lua_setfield(L, -2, "start");
        lua_pushinteger(L, (lua_Integer)o.finish);
        lua_setfield(L, -2, "finish");
        lua_pushboolean(L, o.allDay);
        lua_setfield(L, -2, "all_day");
        lua_pushboolean(L, o.recurring);
        lua_setfield(L, -2, "recurring");
        lua_rawseti(L, -2, ++i);
    }
    lua_setfield(L, -2, "events");
    return 1;
}

void Open(lua_State *L, const char *name, lua_CFunction decode) {
    lua_createtable(L, 0, 1);
    lua_pushcfunction(L, decode);
    lua_setfield(L, -2, "decode");
    lua_setglobal(L, name);
}

}  // namespace

void OpenDecoders(lua_State *L) {
    Open(L, "xml", &XmlDecode);
    Open(L, "rss", &RssDecode);
    Open(L, "ics", &IcsDecode);
}

}  // namespace animelogon::luaenv
