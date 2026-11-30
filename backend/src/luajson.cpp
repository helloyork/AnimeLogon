// json.decode and json.encode for component scripts (luaenv.h). The decoder reads RFC 8259 JSON
// straight into Lua values: objects become tables with string keys, arrays lists from 1, numbers
// integers when they are whole and fit, null nil. Both refuse more than kMaxJsonDepth levels and
// kMaxJsonBytes of text, and give nil and why instead of raising an error.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "lauxlib.h"
#include "lua.h"

#include "animelogon/luaenv.h"

namespace animelogon::luaenv {
namespace {

class Decoder {
public:
    Decoder(lua_State *L, const char *s, size_t n) : L_(L), s_(s), n_(n) {}

    // Pushes the value; false with why_.
    bool Run() {
        Space();
        if (!Value(0)) return false;
        Space();
        if (at_ != n_) return Fail("text after the value");
        return true;
    }
    std::string why() const { return why_ + " at byte " + std::to_string(at_ + 1); }

private:
    bool Fail(const char *w) {
        if (why_.empty()) why_ = w;
        return false;
    }
    void Space() {
        while (at_ < n_ && (s_[at_] == ' ' || s_[at_] == '\t' || s_[at_] == '\n' || s_[at_] == '\r')) ++at_;
    }
    bool Word(const char *w) {
        const size_t k = std::strlen(w);
        if (n_ - at_ < k || std::memcmp(s_ + at_, w, k) != 0) return Fail("not JSON");
        at_ += k;
        return true;
    }
    bool Value(int depth) {
        if (depth > kMaxJsonDepth) return Fail("nested too deep");
        if (!lua_checkstack(L_, 4)) return Fail("nested too deep");
        if (at_ >= n_) return Fail("the text ends where a value should be");
        switch (s_[at_]) {
            case '{': return Object(depth);
            case '[': return Array(depth);
            case '"': return String();
            case 't': return Word("true") && (lua_pushboolean(L_, 1), true);
            case 'f': return Word("false") && (lua_pushboolean(L_, 0), true);
            case 'n': return Word("null") && (lua_pushnil(L_), true);
            default: return Number();
        }
    }
    bool Object(int depth) {
        ++at_;
        lua_newtable(L_);
        Space();
        if (at_ < n_ && s_[at_] == '}') return ++at_, true;
        for (;;) {
            Space();
            if (at_ >= n_ || s_[at_] != '"') return Fail("an object's key is not a string");
            if (!String()) return false;
            Space();
            if (at_ >= n_ || s_[at_] != ':') return Fail("':' missing after a key");
            ++at_;
            Space();
            if (!Value(depth + 1)) return false;
            lua_rawset(L_, -3);
            Space();
            if (at_ < n_ && s_[at_] == ',') {
                ++at_;
                continue;
            }
            if (at_ < n_ && s_[at_] == '}') return ++at_, true;
            return Fail("',' or '}' missing in an object");
        }
    }
    bool Array(int depth) {
        ++at_;
        lua_newtable(L_);
        Space();
        if (at_ < n_ && s_[at_] == ']') return ++at_, true;
        for (lua_Integer i = 1;; ++i) {
            Space();
            if (!Value(depth + 1)) return false;
            lua_rawseti(L_, -2, i);
            Space();
            if (at_ < n_ && s_[at_] == ',') {
                ++at_;
                continue;
            }
            if (at_ < n_ && s_[at_] == ']') return ++at_, true;
            return Fail("',' or ']' missing in an array");
        }
    }
    static int Hex(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    bool Four(unsigned *out) {
        if (n_ - at_ < 4) return Fail("a \\u escape is cut short");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const int h = Hex(s_[at_ + i]);
            if (h < 0) return Fail("a \\u escape is not hexadecimal");
            v = v << 4 | (unsigned)h;
        }
        at_ += 4;
        *out = v;
        return true;
    }
    static void Utf8(std::string &out, unsigned long cp) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) out += (char)(0xC0 | cp >> 6), out += (char)(0x80 | (cp & 0x3F));
        else if (cp < 0x10000)
            out += (char)(0xE0 | cp >> 12), out += (char)(0x80 | (cp >> 6 & 0x3F)), out += (char)(0x80 | (cp & 0x3F));
        else
            out += (char)(0xF0 | cp >> 18), out += (char)(0x80 | (cp >> 12 & 0x3F)), out += (char)(0x80 | (cp >> 6 & 0x3F)),
                out += (char)(0x80 | (cp & 0x3F));
    }
    bool String() {
        ++at_;
        std::string out;
        for (;;) {
            if (at_ >= n_) return Fail("a string is not closed");
            const unsigned char c = (unsigned char)s_[at_];
            if (c == '"') {
                ++at_;
                break;
            }
            if (c < 0x20) return Fail("a control character in a string");
            if (c != '\\') {
                out += (char)c;
                ++at_;
                continue;
            }
            if (++at_ >= n_) return Fail("a string is not closed");
            const char e = s_[at_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned hi = 0;
                    if (!Four(&hi)) return false;
                    unsigned long cp = hi;
                    if (hi >= 0xD800 && hi <= 0xDBFF) {
                        unsigned lo = 0;
                        if (n_ - at_ < 2 || s_[at_] != '\\' || s_[at_ + 1] != 'u') return Fail("a lone surrogate");
                        at_ += 2;
                        if (!Four(&lo)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) return Fail("a lone surrogate");
                        cp = 0x10000 + ((unsigned long)(hi - 0xD800) << 10) + (lo - 0xDC00);
                    } else if (hi >= 0xDC00 && hi <= 0xDFFF) {
                        return Fail("a lone surrogate");
                    }
                    Utf8(out, cp);
                    break;
                }
                default: return Fail("an unknown escape in a string");
            }
        }
        lua_pushlstring(L_, out.data(), out.size());
        return true;
    }
    bool Number() {
        const size_t start = at_;
        if (at_ < n_ && s_[at_] == '-') ++at_;
        if (at_ >= n_) return Fail("not JSON");
        if (s_[at_] == '0') {
            ++at_;
        } else if (s_[at_] >= '1' && s_[at_] <= '9') {
            while (at_ < n_ && s_[at_] >= '0' && s_[at_] <= '9') ++at_;
        } else {
            return Fail("not JSON");
        }
        bool whole = true;
        if (at_ < n_ && s_[at_] == '.') {
            whole = false;
            if (++at_ >= n_ || s_[at_] < '0' || s_[at_] > '9') return Fail("a number has no digits after '.'");
            while (at_ < n_ && s_[at_] >= '0' && s_[at_] <= '9') ++at_;
        }
        if (at_ < n_ && (s_[at_] == 'e' || s_[at_] == 'E')) {
            whole = false;
            ++at_;
            if (at_ < n_ && (s_[at_] == '+' || s_[at_] == '-')) ++at_;
            if (at_ >= n_ || s_[at_] < '0' || s_[at_] > '9') return Fail("a number's exponent has no digits");
            while (at_ < n_ && s_[at_] >= '0' && s_[at_] <= '9') ++at_;
        }
        const std::string text(s_ + start, at_ - start);
        if (whole && text.size() <= 18) {
            lua_pushinteger(L_, (lua_Integer)std::strtoll(text.c_str(), nullptr, 10));
            return true;
        }
        const double v = std::strtod(text.c_str(), nullptr);
        if (!std::isfinite(v)) return Fail("a number too large");
        lua_pushnumber(L_, v);
        return true;
    }

    lua_State *L_;
    const char *s_;
    size_t n_, at_ = 0;
    std::string why_;
};

class Encoder {
public:
    explicit Encoder(lua_State *L) : L_(L) {}
    bool Run(int index) { return Value(lua_absindex(L_, index), 0); }
    const std::string &text() const { return out_; }
    const std::string &why() const { return why_; }

private:
    bool Fail(const std::string &w) {
        if (why_.empty()) why_ = w;
        return false;
    }
    bool Value(int index, int depth) {
        if (out_.size() > kMaxJsonBytes) return Fail("the text would be too long");
        switch (lua_type(L_, index)) {
            case LUA_TNIL: out_ += "null"; return true;
            case LUA_TBOOLEAN: out_ += lua_toboolean(L_, index) ? "true" : "false"; return true;
            case LUA_TNUMBER: {
                char buffer[64];
                if (lua_isinteger(L_, index)) {
                    std::snprintf(buffer, sizeof(buffer), "%lld", (long long)lua_tointeger(L_, index));
                } else {
                    const double v = lua_tonumber(L_, index);
                    if (!std::isfinite(v)) return Fail("a number that is not finite");
                    std::snprintf(buffer, sizeof(buffer), "%.17g", v);
                }
                out_ += buffer;
                return true;
            }
            case LUA_TSTRING: {
                size_t n = 0;
                const char *s = lua_tolstring(L_, index, &n);
                String(s, n);
                return true;
            }
            case LUA_TTABLE: return Table(index, depth);
            default: return Fail(std::string("a ") + luaL_typename(L_, index) + " has no JSON form");
        }
    }
    void String(const char *s, size_t n) {
        out_ += '"';
        for (size_t i = 0; i < n; ++i) {
            const unsigned char c = (unsigned char)s[i];
            switch (c) {
                case '"': out_ += "\\\""; break;
                case '\\': out_ += "\\\\"; break;
                case '\n': out_ += "\\n"; break;
                case '\r': out_ += "\\r"; break;
                case '\t': out_ += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buffer[8];
                        std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                        out_ += buffer;
                    } else {
                        out_ += (char)c;
                    }
            }
        }
        out_ += '"';
    }
    bool Table(int index, int depth) {
        if (depth >= kMaxJsonDepth) return Fail("tables nested too deep");
        if (!lua_checkstack(L_, 4)) return Fail("tables nested too deep");
        const void *self = lua_topointer(L_, index);
        for (const void *p : open_)
            if (p == self) return Fail("a table holds itself");
        open_.push_back(self);
        // A list when its keys are exactly 1..n (an empty table is an empty list), an object when
        // they are all strings.
        size_t entries = 0, strings = 0;
        lua_Integer largest = 0;
        lua_pushnil(L_);
        while (lua_next(L_, index)) {
            ++entries;
            if (lua_type(L_, -2) == LUA_TSTRING) ++strings;
            else if (lua_isinteger(L_, -2) && lua_tointeger(L_, -2) >= 1) largest = std::max(largest, lua_tointeger(L_, -2));
            lua_pop(L_, 1);
        }
        bool ok = true;
        if (strings == 0 && (size_t)largest == entries) {
            out_ += '[';
            for (lua_Integer i = 1; ok && i <= largest; ++i) {
                if (i > 1) out_ += ',';
                lua_rawgeti(L_, index, i);
                ok = Value(lua_gettop(L_), depth + 1);
                lua_pop(L_, 1);
            }
            out_ += ']';
        } else if (strings == entries) {
            out_ += '{';
            bool first = true;
            lua_pushnil(L_);
            while (ok && lua_next(L_, index)) {
                if (!first) out_ += ',';
                first = false;
                size_t n = 0;
                const char *k = lua_tolstring(L_, -2, &n);
                String(k, n);
                out_ += ':';
                ok = Value(lua_gettop(L_), depth + 1);
                lua_pop(L_, 1);
            }
            if (!ok) lua_pop(L_, 1);
            out_ += '}';
        } else {
            ok = Fail("a table is neither a list nor an object with string keys");
        }
        open_.pop_back();
        return ok;
    }

    lua_State *L_;
    std::string out_, why_;
    std::vector<const void *> open_;
};

int Decode(lua_State *L) {
    size_t n = 0;
    const char *s = luaL_checklstring(L, 1, &n);
    if (n > kMaxJsonBytes) {
        lua_pushnil(L);
        lua_pushliteral(L, "the text is too long");
        return 2;
    }
    const int top = lua_gettop(L);
    Decoder d(L, s, n);
    if (d.Run()) return 1;
    lua_settop(L, top);
    lua_pushnil(L);
    lua_pushstring(L, d.why().c_str());
    return 2;
}

int Encode(lua_State *L) {
    luaL_checkany(L, 1);
    Encoder e(L);
    const int top = lua_gettop(L);
    if (e.Run(1)) {
        lua_settop(L, top);
        lua_pushlstring(L, e.text().data(), e.text().size());
        return 1;
    }
    lua_settop(L, top);
    lua_pushnil(L);
    lua_pushstring(L, e.why().c_str());
    return 2;
}

}  // namespace

void OpenJson(lua_State *L) {
    lua_newtable(L);
    lua_pushcfunction(L, &Decode);
    lua_setfield(L, -2, "decode");
    lua_pushcfunction(L, &Encode);
    lua_setfield(L, -2, "encode");
    lua_setglobal(L, "json");
}

}  // namespace animelogon::luaenv
