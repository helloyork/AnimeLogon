#include "animelogon/channels.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <memory>

#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"

namespace animelogon::channels {
namespace {

using expr::Value;
using T = Value::Type;

bool Refuse(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}

Value TableOf(expr::Table t) { return Value::Of(std::make_shared<const expr::Table>(std::move(t))); }

// --- JSON ------------------------------------------------------------------------------------

// RFC 8259 over the text already turned into UTF-16 (which proves it was UTF-8).
class JsonReader {
public:
    explicit JsonReader(std::wstring_view s) : s_(s) {}

    bool Read(Value *out, std::wstring *why) {
        Space();
        bool null = false;
        if (!Element(out, 0, &null)) return Refuse(why, why_);
        Space();
        if (pos_ != s_.size()) return Refuse(why, Where(L"something follows the value"));
        if (null) *out = Value();
        return true;
    }

private:
    std::wstring Where(const std::wstring &what) const {
        // The line the problem is on, counted the way an editor counts them.
        size_t line = 1;
        for (size_t i = 0; i < pos_ && i < s_.size(); ++i) line += s_[i] == L'\n';
        return Format(L"line %zu: %s", line, what.c_str());
    }
    bool Fail(const std::wstring &what) {
        if (why_.empty()) why_ = Where(what);
        return false;
    }
    void Space() {
        while (pos_ < s_.size() && (s_[pos_] == L' ' || s_[pos_] == L'\t' || s_[pos_] == L'\n' || s_[pos_] == L'\r')) ++pos_;
    }
    bool Word(const wchar_t *word) {
        const size_t n = std::wcslen(word);
        if (s_.substr(pos_, n) != word) return Fail(L"this is not JSON");
        pos_ += n;
        return true;
    }
    // A value; `null` says it was null, which only the top level may be.
    bool Element(Value *out, int depth, bool *null) {
        if (++values_ > componentdata::kMaxValues) return Fail(L"the JSON holds more than 100000 values");
        if (pos_ >= s_.size()) return Fail(L"the JSON ends early");
        const wchar_t c = s_[pos_];
        if (c == L'{' || c == L'[') {
            if (depth >= kMaxJsonDepth) return Fail(L"arrays and objects nest more than 15 deep");
            return c == L'{' ? Object(out, depth + 1) : Array(out, depth + 1);
        }
        if (c == L'"') {
            std::wstring text;
            if (!String(&text)) return false;
            *out = Value::String(std::move(text));
            return true;
        }
        if (c == L't') {
            if (!Word(L"true")) return false;
            *out = Value::Boolean(true);
            return true;
        }
        if (c == L'f') {
            if (!Word(L"false")) return false;
            *out = Value::Boolean(false);
            return true;
        }
        if (c == L'n') {
            if (!Word(L"null")) return false;
            if (!null) return Fail(L"null is not a value a component's data holds: leave the key out");
            *null = true;
            *out = Value();
            return true;
        }
        if (c == L'-' || (c >= L'0' && c <= L'9')) return Number(out);
        if (c == L']' || c == L'}') return Fail(L"a value is expected before this; JSON has no ',' after the last item");
        return Fail(L"this is not JSON");
    }
    bool Object(Value *out, int depth) {
        ++pos_;
        expr::Table t;
        Space();
        if (pos_ < s_.size() && s_[pos_] == L'}') {
            ++pos_;
            *out = TableOf(std::move(t));
            return true;
        }
        while (true) {
            Space();
            if (pos_ >= s_.size() || s_[pos_] != L'"') return Fail(L"an object's key is a string");
            std::wstring key;
            if (!String(&key)) return false;
            if (t.fields.count(key)) return Fail(L"the key \"" + key.substr(0, 64) + L"\" is written twice");
            Space();
            if (pos_ >= s_.size() || s_[pos_] != L':') return Fail(L"':' is expected after a key");
            ++pos_;
            Space();
            Value v;
            if (!Element(&v, depth, nullptr)) return false;
            t.fields.emplace(std::move(key), std::move(v));
            if (t.fields.size() > componentdata::kMaxItems) return Fail(L"an object holds more than 10000 keys");
            Space();
            if (pos_ < s_.size() && s_[pos_] == L',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == L'}') {
                ++pos_;
                break;
            }
            return Fail(L"',' or '}' is expected");
        }
        *out = TableOf(std::move(t));
        return true;
    }
    bool Array(Value *out, int depth) {
        ++pos_;
        expr::Table t;
        Space();
        if (pos_ < s_.size() && s_[pos_] == L']') {
            ++pos_;
            *out = TableOf(std::move(t));
            return true;
        }
        while (true) {
            Space();
            Value v;
            if (!Element(&v, depth, nullptr)) return false;
            t.list.push_back(std::move(v));
            if (t.list.size() > componentdata::kMaxItems) return Fail(L"an array holds more than 10000 values");
            Space();
            if (pos_ < s_.size() && s_[pos_] == L',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == L']') {
                ++pos_;
                break;
            }
            return Fail(L"',' or ']' is expected");
        }
        *out = TableOf(std::move(t));
        return true;
    }
    static int Hex(wchar_t c) {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'a' && c <= L'f') return c - L'a' + 10;
        if (c >= L'A' && c <= L'F') return c - L'A' + 10;
        return -1;
    }
    bool Unit(unsigned *out) {
        if (s_.size() - pos_ < 4) return Fail(L"\\u needs four hex digits");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const int h = Hex(s_[pos_ + i]);
            if (h < 0) return Fail(L"\\u needs four hex digits");
            v = v * 16 + (unsigned)h;
        }
        pos_ += 4;
        *out = v;
        return true;
    }
    bool String(std::wstring *out) {
        ++pos_;
        out->clear();
        while (true) {
            if (pos_ >= s_.size()) return Fail(L"a string is not closed");
            const wchar_t c = s_[pos_++];
            if (c == L'"') break;
            if (c < 0x20) return Fail(L"a string holds a control character; write it as an escape");
            if (c != L'\\') {
                out->push_back(c);
            } else {
                if (pos_ >= s_.size()) return Fail(L"a string is not closed");
                const wchar_t e = s_[pos_++];
                switch (e) {
                case L'"': out->push_back(L'"'); break;
                case L'\\': out->push_back(L'\\'); break;
                case L'/': out->push_back(L'/'); break;
                case L'b': out->push_back(L'\b'); break;
                case L'f': out->push_back(L'\f'); break;
                case L'n': out->push_back(L'\n'); break;
                case L'r': out->push_back(L'\r'); break;
                case L't': out->push_back(L'\t'); break;
                case L'u': {
                    unsigned u = 0;
                    if (!Unit(&u)) return false;
                    if (u == 0) return Fail(L"a string holds \\u0000, which the data cannot keep");
                    if (u >= 0xDC00 && u <= 0xDFFF) return Fail(L"a string holds half of a surrogate pair");
                    if (u >= 0xD800 && u <= 0xDBFF) {
                        unsigned low = 0;
                        if (s_.substr(pos_, 2) != L"\\u") return Fail(L"a string holds half of a surrogate pair");
                        pos_ += 2;
                        if (!Unit(&low)) return false;
                        if (low < 0xDC00 || low > 0xDFFF) return Fail(L"a string holds half of a surrogate pair");
                        out->push_back((wchar_t)u);
                        out->push_back((wchar_t)low);
                    } else {
                        out->push_back((wchar_t)u);
                    }
                    break;
                }
                default: return Fail(L"a string holds an escape JSON does not have");
                }
            }
            if (out->size() > componentdata::kMaxString) return Fail(L"a string is longer than 64 KB");
        }
        return true;
    }
    bool Number(Value *out) {
        const size_t start = pos_;
        auto digit = [&] { return pos_ < s_.size() && s_[pos_] >= L'0' && s_[pos_] <= L'9'; };
        if (s_[pos_] == L'-') ++pos_;
        if (!digit()) return Fail(L"a number is written as JSON writes it");
        if (s_[pos_] == L'0') {
            ++pos_;
            if (digit()) return Fail(L"a number has no leading zeros");
        } else {
            while (digit()) ++pos_;
        }
        if (pos_ < s_.size() && s_[pos_] == L'.') {
            ++pos_;
            if (!digit()) return Fail(L"a number's fraction needs digits");
            while (digit()) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == L'e' || s_[pos_] == L'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == L'+' || s_[pos_] == L'-')) ++pos_;
            if (!digit()) return Fail(L"a number's exponent needs digits");
            while (digit()) ++pos_;
        }
        if (pos_ - start > 400) return Fail(L"a number is too long");
        std::string text;
        for (size_t i = start; i < pos_; ++i) text.push_back((char)s_[i]);
        double d = 0;
        const auto r = std::from_chars(text.data(), text.data() + text.size(), d);
        if (r.ec != std::errc() || r.ptr != text.data() + text.size() || !std::isfinite(d))
            return Fail(L"the number " + std::wstring(text.begin(), text.end()) + L" is too large");
        *out = Value::Number(d == 0 ? 0.0 : d);
        return true;
    }

    std::wstring_view s_;
    size_t pos_ = 0;
    size_t values_ = 0;
    std::wstring why_;
};

void Escape(std::string *out, std::wstring_view s) {
    out->push_back('"');
    static const char kHex[] = "0123456789abcdef";
    for (wchar_t c : s) {
        switch (c) {
        case L'"': *out += "\\\""; break;
        case L'\\': *out += "\\\\"; break;
        case L'\b': *out += "\\b"; break;
        case L'\f': *out += "\\f"; break;
        case L'\n': *out += "\\n"; break;
        case L'\r': *out += "\\r"; break;
        case L'\t': *out += "\\t"; break;
        default:
            if (c >= 0x20 && c < 0x7F) {
                out->push_back((char)c);
            } else {
                const unsigned u = (unsigned)c;
                *out += "\\u";
                for (int shift = 12; shift >= 0; shift -= 4) out->push_back(kHex[(u >> shift) & 0xF]);
            }
        }
    }
    out->push_back('"');
}

void Json(std::string *out, const Value &v) {
    switch (v.type()) {
    case T::Nil: *out += "null"; break;
    case T::Boolean: *out += v.boolean() ? "true" : "false"; break;
    case T::Number: {
        const double d = v.number();
        if (!std::isfinite(d)) {
            *out += "null";
        } else if (d == std::floor(d) && std::fabs(d) < 9007199254740992.0) {
            *out += std::to_string((long long)d);
        } else {
            char buf[64];
            const auto r = std::to_chars(buf, buf + sizeof(buf), d);
            out->append(buf, r.ptr);
        }
        break;
    }
    case T::String: Escape(out, v.string()); break;
    case T::Table: {
        const expr::Table &t = *v.table();
        if (!t.fields.empty()) {
            out->push_back('{');
            bool first = true;
            for (const auto &[key, item] : t.fields) {
                if (!first) out->push_back(',');
                first = false;
                Escape(out, key);
                out->push_back(':');
                Json(out, item);
            }
            out->push_back('}');
        } else {
            out->push_back('[');
            for (size_t i = 0; i < t.list.size(); ++i) {
                if (i) out->push_back(',');
                Json(out, t.list[i]);
            }
            out->push_back(']');
        }
        break;
    }
    }
}

// --- the wire --------------------------------------------------------------------------------

constexpr char kMagic[] = "ALPC";

// A value as the wire carries it: a store block, {v = value}, or the empty block for nil.
std::string ValueBytes(const Value &v) {
    expr::Table t;
    if (!v.nil()) t.fields.emplace(L"v", v);
    return componentdata::Serialize(TableOf(std::move(t)));
}

bool ValueOf(std::string_view bytes, Value *out, std::wstring *why) {
    Value block;
    if (!componentdata::Deserialize(bytes, &block, why)) return false;
    const expr::Table &t = *block.table();
    if (t.fields.empty()) {
        *out = Value();
        return true;
    }
    if (t.fields.size() != 1 || t.fields.begin()->first != L"v") return Refuse(why, L"a value is carried as {v = value}");
    *out = t.fields.begin()->second;
    return true;
}

class Writer {
public:
    void Byte(char c) { out_.push_back(c); }
    void Count(uint64_t n) {
        do {
            uint8_t b = n & 0x7F;
            n >>= 7;
            if (n) b |= 0x80;
            out_.push_back((char)b);
        } while (n);
    }
    void Text(const std::wstring &s) { Blob(ToUtf8(s)); }
    void Blob(const std::string &bytes) {
        Count(bytes.size());
        out_ += bytes;
    }
    void Raw(const char *s, size_t n) { out_.append(s, n); }
    std::string &out() { return out_; }

private:
    std::string out_;
};

class Reader {
public:
    explicit Reader(std::string_view bytes) : s_(bytes) {}
    bool Fail(const wchar_t *what) {
        if (why_.empty()) why_ = what;
        return false;
    }
    const std::wstring &why() const { return why_; }
    bool AtEnd() const { return pos_ == s_.size(); }
    bool Byte(char *out) {
        if (pos_ >= s_.size()) return Fail(L"the message ends early");
        *out = s_[pos_++];
        return true;
    }
    bool Magic() {
        if (s_.size() - pos_ < 4 || std::memcmp(s_.data() + pos_, kMagic, 4) != 0) return Fail(L"the message does not start as it should");
        pos_ += 4;
        return true;
    }
    bool Count(uint64_t *out, uint64_t most) {
        uint64_t n = 0;
        for (int shift = 0; shift < 63; shift += 7) {
            char c;
            if (!Byte(&c)) return false;
            const uint8_t b = (uint8_t)c;
            n |= (uint64_t)(b & 0x7F) << shift;
            if (!(b & 0x80)) {
                if (shift && !b) return Fail(L"a count is not written in its shortest form");
                if (n > most) return Fail(L"a count is beyond the limits");
                *out = n;
                return true;
            }
        }
        return Fail(L"a count is too long");
    }
    bool Blob(std::string_view *out, size_t most) {
        uint64_t n = 0;
        if (!Count(&n, most)) return false;
        if (s_.size() - pos_ < n) return Fail(L"the message ends early");
        *out = s_.substr(pos_, (size_t)n);
        pos_ += (size_t)n;
        return true;
    }
    bool Text(std::wstring *out, size_t most) {
        std::string_view bytes;
        if (!Blob(&bytes, most * 4)) return false;
        out->clear();
        if (bytes.empty()) return true;
        const int w = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), (int)bytes.size(), nullptr, 0);
        if (w <= 0) return Fail(L"a text is not UTF-8");
        out->resize((size_t)w);
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), (int)bytes.size(), out->data(), w);
        if (out->size() > most || out->find(L'\0') != std::wstring::npos) return Fail(L"a text is too long or holds a null character");
        return true;
    }
    bool Item(expr::Value *out) {
        std::string_view bytes;
        if (!Blob(&bytes, componentdata::kMaxBlockBytes)) return false;
        std::wstring bad;
        if (!ValueOf(bytes, out, &bad)) {
            if (why_.empty()) why_ = L"a value is not as it should be: " + bad;
            return false;
        }
        return true;
    }

private:
    std::string_view s_;
    size_t pos_ = 0;
    std::wstring why_;
};

// A SID as text: S-1- and then digits and dashes.
bool IsSidText(const std::wstring &s) {
    if (s.size() < 5 || s.size() > 200 || s.compare(0, 4, L"S-1-") != 0) return false;
    for (wchar_t c : s)
        if (!(c == L'S' || c == L'-' || (c >= L'0' && c <= L'9'))) return false;
    return true;
}

bool Whole(const Value &v, double least) {
    return v.type() == T::Number && v.number() == std::floor(v.number()) && v.number() >= least && v.number() < 9007199254740992.0;
}

}  // namespace

bool DecodeJson(std::string_view utf8, Value *out, std::wstring *why) {
    if (utf8.size() > kMaxJsonBytes) return Refuse(why, L"the JSON is larger than 1 MB");
    if (utf8.size() >= 3 && (uint8_t)utf8[0] == 0xEF && (uint8_t)utf8[1] == 0xBB && (uint8_t)utf8[2] == 0xBF) utf8.remove_prefix(3);
    if (utf8.empty()) return Refuse(why, L"the file is empty");
    std::wstring text;
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), (int)utf8.size(), nullptr, 0);
    if (n <= 0) return Refuse(why, L"the file is not UTF-8 text");
    text.resize((size_t)n);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), (int)utf8.size(), text.data(), n);
    JsonReader reader(text);
    Value v;
    if (!reader.Read(&v, why)) return false;
    if (!v.nil()) {
        // What the store checks of a key's value: string lengths, keys, counts.
        expr::Table t;
        t.fields.emplace(L"v", v);
        std::wstring inner;
        if (!componentdata::IsValue(TableOf(std::move(t)), &inner)) return Refuse(why, inner);
    }
    *out = std::move(v);
    return true;
}

std::string EncodeJson(const Value &value) {
    std::string out;
    Json(&out, value);
    return out;
}

std::string EncodeRequest(const Request &request) {
    Writer w;
    w.Raw(kMagic, 4);
    if (request.kind == Request::Kind::Push) {
        w.Byte('P');
        w.Text(request.push.channel);
        w.Blob(ValueBytes(request.push.value));
    } else {
        w.Byte('L');
        w.Text(request.listen.channel);
        w.Byte(request.listen.once ? 1 : 0);
    }
    return std::move(w.out());
}

bool DecodeRequest(std::string_view bytes, Request *out, std::wstring *why) {
    if (bytes.size() > kMaxMessage) return Refuse(why, L"the request is too large");
    Reader r(bytes);
    char kind;
    if (!r.Magic() || !r.Byte(&kind)) return Refuse(why, r.why());
    Request q;
    if (kind == 'P') {
        q.kind = Request::Kind::Push;
        if (!r.Text(&q.push.channel, alc::kMaxChannelName) || !r.Item(&q.push.value)) return Refuse(why, r.why());
        if (!alc::IsChannelName(q.push.channel)) return Refuse(why, L"the request names no channel");
    } else if (kind == 'L') {
        q.kind = Request::Kind::Listen;
        char once;
        if (!r.Text(&q.listen.channel, alc::kMaxChannelName) || !r.Byte(&once)) return Refuse(why, r.why());
        if (!alc::IsChannelName(q.listen.channel)) return Refuse(why, L"the request names no channel");
        if (once != 0 && once != 1) return Refuse(why, L"once is 0 or 1");
        q.listen.once = once == 1;
    } else {
        return Refuse(why, L"the request asks for nothing known");
    }
    if (!r.AtEnd()) return Refuse(why, L"the request goes on after its end");
    *out = std::move(q);
    return true;
}

std::string EncodePushAnswer(const PushAnswer &answer) {
    Writer w;
    w.Byte('R');
    w.Byte((char)answer.status);
    if (answer.status == PushStatus::Refused) w.Text(answer.why.substr(0, 1000));
    if (answer.status == PushStatus::Delivered) {
        w.Count(answer.deliveries.size());
        for (const Delivery &d : answer.deliveries) {
            w.Text(d.component);
            w.Text(d.name.substr(0, 256));
            w.Byte(d.ok ? 1 : 0);
            if (!d.ok) w.Text(d.why.substr(0, 1000));
        }
    }
    return std::move(w.out());
}

bool DecodePushAnswer(std::string_view bytes, PushAnswer *out, std::wstring *why) {
    if (bytes.size() > kMaxMessage) return Refuse(why, L"the answer is too large");
    Reader r(bytes);
    char tag, status;
    if (!r.Byte(&tag) || tag != 'R' || !r.Byte(&status)) return Refuse(why, L"the answer is not a push's");
    PushAnswer a;
    if (status < 0 || status > 3) return Refuse(why, L"the answer's status is unknown");
    a.status = (PushStatus)status;
    if (a.status == PushStatus::Refused && !r.Text(&a.why, 1000)) return Refuse(why, r.why());
    if (a.status == PushStatus::Delivered) {
        uint64_t n = 0;
        if (!r.Count(&n, 100000)) return Refuse(why, r.why());
        for (uint64_t i = 0; i < n; ++i) {
            Delivery d;
            char ok;
            if (!r.Text(&d.component, 64) || !r.Text(&d.name, 256) || !r.Byte(&ok)) return Refuse(why, r.why());
            if (ok != 0 && ok != 1) return Refuse(why, L"a delivery is neither taken nor refused");
            d.ok = ok == 1;
            if (!d.ok && !r.Text(&d.why, 1000)) return Refuse(why, r.why());
            a.deliveries.push_back(std::move(d));
        }
    }
    if (!r.AtEnd()) return Refuse(why, L"the answer goes on after its end");
    *out = std::move(a);
    return true;
}

std::string EncodeServiceMessage(const ServiceMessage &m) {
    Writer w;
    switch (m.kind) {
    case ServiceMessage::Kind::Hello:
        w.Byte('H');
        w.Count(m.emitters);
        break;
    case ServiceMessage::Kind::Event:
        w.Byte('V');
        w.Count(m.seq);
        w.Blob(ValueBytes(m.value));
        break;
    case ServiceMessage::Kind::Refused:
        w.Byte('E');
        w.Text(m.why.substr(0, 1000));
        break;
    }
    return std::move(w.out());
}

bool DecodeServiceMessage(std::string_view bytes, ServiceMessage *out, std::wstring *why) {
    if (bytes.size() > kMaxMessage) return Refuse(why, L"the message is too large");
    Reader r(bytes);
    char tag;
    if (!r.Byte(&tag)) return Refuse(why, r.why());
    ServiceMessage m;
    if (tag == 'H') {
        m.kind = ServiceMessage::Kind::Hello;
        if (!r.Count(&m.emitters, 100000)) return Refuse(why, r.why());
    } else if (tag == 'V') {
        m.kind = ServiceMessage::Kind::Event;
        if (!r.Count(&m.seq, ~0ull >> 1) || !r.Item(&m.value)) return Refuse(why, r.why());
    } else if (tag == 'E') {
        m.kind = ServiceMessage::Kind::Refused;
        if (!r.Text(&m.why, 1000)) return Refuse(why, r.why());
    } else {
        return Refuse(why, L"the message is of no kind known");
    }
    if (!r.AtEnd()) return Refuse(why, L"the message goes on after its end");
    *out = std::move(m);
    return true;
}

std::string EncodeAck(uint64_t seq) {
    Writer w;
    w.Byte('A');
    w.Count(seq);
    return std::move(w.out());
}

bool DecodeAck(std::string_view bytes, uint64_t *seq) {
    Reader r(bytes);
    char tag;
    return r.Byte(&tag) && tag == 'A' && r.Count(seq, ~0ull >> 1) && r.AtEnd();
}

int ExitCodeOf(const PushAnswer &answer) {
    switch (answer.status) {
    case PushStatus::Delivered: {
        const size_t ok = (size_t)std::count_if(answer.deliveries.begin(), answer.deliveries.end(), [](const Delivery &d) { return d.ok; });
        if (answer.deliveries.empty()) return kExitNobody;
        return ok == answer.deliveries.size() ? kExitDone : ok == 0 ? kExitRefused : kExitPartly;
    }
    case PushStatus::Nobody: return kExitNobody;
    case PushStatus::TooMany: return kExitTooMany;
    default: return kExitFailed;
    }
}

// --- installed components --------------------------------------------------------------------

void Directory::Refresh() {
    std::set<std::wstring> seen;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((ComponentsDir() + L"\\*").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring id = fd.cFileName;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                !IsComponentId(id) || IsBuiltInComponent(id))
                continue;
            WIN32_FILE_ATTRIBUTE_DATA a;
            if (!GetFileAttributesExW(ComponentAlcPath(id).c_str(), GetFileExInfoStandard, &a)) continue;  // format 1, or gone
            seen.insert(id);
            const uint64_t size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
            auto it = kept_.find(id);
            if (it != kept_.end() && CompareFileTime(&it->second.written, &a.ftLastWriteTime) == 0 && it->second.size == size) continue;
            Kept k;
            k.written = a.ftLastWriteTime;
            k.size = size;
            skin::Skin s;
            if (LoadComponent(id, &s) && s.format2) {
                k.format2 = true;
                k.entry.id = id;
                k.entry.name = s.format2->name;
                k.entry.channels = s.format2->channels;
            }
            kept_[id] = std::move(k);
        } while (FindNextFileW(find, &fd) && seen.size() < 100000);
        FindClose(find);
    }
    for (auto it = kept_.begin(); it != kept_.end();) it = seen.count(it->first) ? std::next(it) : kept_.erase(it);
}

std::vector<std::pair<const Directory::Entry *, const alc::Channel *>> Directory::Declaring(alc::Channel::Kind kind,
                                                                                           const std::wstring &name) const {
    std::vector<std::pair<const Entry *, const alc::Channel *>> out;
    for (const auto &[id, k] : kept_) {
        if (!k.format2) continue;
        for (const alc::Channel &c : k.entry.channels)
            if (c.kind == kind && c.name == name) out.emplace_back(&k.entry, &c);
    }
    return out;
}

const Directory::Entry *Directory::Find(const std::wstring &id) const {
    const auto it = kept_.find(id);
    return it != kept_.end() && it->second.format2 ? &it->second.entry : nullptr;
}

PushAnswer Deliver(const Directory &directory, const Push &push, const WriteFn &write, const TellFn &tell) {
    PushAnswer a;
    const auto listening = directory.Declaring(alc::Channel::Kind::Listen, push.channel);
    if (listening.empty()) {
        a.status = PushStatus::Nobody;
        return a;
    }
    a.status = PushStatus::Delivered;
    for (const auto &[entry, channel] : listening) {
        Delivery d;
        d.component = entry->id;
        d.name = entry->name;
        if (channel->into.empty()) {
            d.ok = true;
        } else {
            componentdata::Write w;
            w.source = componentdata::Source::Push;
            w.block = componentdata::Block::Store;
            componentdata::Change c;
            c.key = channel->into;
            c.remove = push.value.nil();
            c.value = push.value;
            w.changes.push_back(std::move(c));
            d.ok = write && write(entry->id, w, &d.why);
            if (!d.ok && d.why.empty()) d.why = L"the data could not be kept";
        }
        if (d.ok && tell) tell(entry->id, push.channel, push.value);
        a.deliveries.push_back(std::move(d));
    }
    return a;
}

// --- limits ----------------------------------------------------------------------------------

bool RateLimiter::Take(const std::wstring &key, double now) {
    if (buckets_.size() > 4096) {
        // Buckets that have filled up again say nothing a new one would not.
        for (auto it = buckets_.begin(); it != buckets_.end();)
            it = it->second.tokens + (now - it->second.at) / kEvery >= kBurst ? buckets_.erase(it) : std::next(it);
    }
    auto [it, fresh] = buckets_.try_emplace(key);
    Bucket &b = it->second;
    if (fresh) b.at = now;
    b.tokens = std::min(kBurst, b.tokens + std::max(0.0, now - b.at) / kEvery);
    b.at = now;
    if (b.tokens < 1) return false;
    b.tokens -= 1;
    return true;
}

void LastValues::Keep(const std::wstring &user, const std::wstring &channel, const Value &value) {
    const auto key = std::make_pair(user, channel);
    if (auto it = kept_.find(key); it != kept_.end()) {
        bytes_ -= it->second.bytes;
        kept_.erase(it);
    }
    if (value.nil()) return;
    Kept k;
    k.value = value;
    k.bytes = ValueBytes(value).size();
    k.order = ++order_;
    bytes_ += k.bytes;
    kept_.emplace(key, std::move(k));
    while (!kept_.empty() && (kept_.size() > kMaxLast || bytes_ > kMaxLastBytes)) {
        auto oldest = std::min_element(kept_.begin(), kept_.end(), [](const auto &a, const auto &b) { return a.second.order < b.second.order; });
        bytes_ -= oldest->second.bytes;
        kept_.erase(oldest);
    }
}

Value LastValues::Last(const std::wstring &user, const std::wstring &channel) const {
    if (!user.empty()) {
        const auto it = kept_.find(std::make_pair(user, channel));
        return it == kept_.end() ? Value() : it->second.value;
    }
    const Kept *latest = nullptr;
    for (const auto &[key, k] : kept_)
        if (key.second == channel && (!latest || k.order > latest->order)) latest = &k;
    return latest ? latest->value : Value();
}

// --- events ----------------------------------------------------------------------------------

namespace {

size_t EventBytes(const Event &e) { return ValueBytes(e.value).size() + e.user.size() + e.channel.size() + e.component.size() + 64; }

}  // namespace

bool EventQueue::Add(Event event, std::wstring *why) {
    const std::string bytes = ValueBytes(event.value);
    if (bytes.empty() || bytes.size() > kMaxEventBytes) return Refuse(why, L"an event's value is larger than 16 KB");
    event.seq = next_++;
    bytes_ += EventBytes(event);
    events_.push_back(std::move(event));
    const std::wstring &user = events_.back().user;
    size_t mine = (size_t)std::count_if(events_.begin(), events_.end(), [&](const Event &e) { return e.user == user; });
    for (auto it = events_.begin(); mine > kMaxQueued && it != events_.end();) {
        if (it->user == user) {
            bytes_ -= EventBytes(*it);
            it = events_.erase(it);
            --mine;
        } else {
            ++it;
        }
    }
    while (bytes_ > kMaxQueuedBytes && events_.size() > 1) {
        bytes_ -= EventBytes(events_.front());
        events_.erase(events_.begin());
    }
    return true;
}

const Event *EventQueue::Next(const std::wstring &user, const std::wstring &channel, const std::set<uint64_t> &busy) const {
    for (const Event &e : events_)
        if (e.channel == channel && (e.user.empty() || e.user == user) && !busy.count(e.seq)) return &e;
    return nullptr;
}

bool EventQueue::Remove(uint64_t seq) {
    for (auto it = events_.begin(); it != events_.end(); ++it)
        if (it->seq == seq) {
            bytes_ -= EventBytes(*it);
            events_.erase(it);
            return true;
        }
    return false;
}

Value EventQueue::ToBlock() const {
    expr::Table list;
    for (const Event &e : events_) {
        expr::Table t;
        t.fields.emplace(L"seq", Value::Number((double)e.seq));
        t.fields.emplace(L"user", Value::String(e.user));
        t.fields.emplace(L"channel", Value::String(e.channel));
        t.fields.emplace(L"component", Value::String(e.component));
        t.fields.emplace(L"at", Value::Number((double)(e.at / 10000000ull)));
        if (!e.value.nil()) t.fields.emplace(L"value", e.value);
        list.list.push_back(TableOf(std::move(t)));
    }
    expr::Table block;
    block.fields.emplace(L"next", Value::Number((double)next_));
    if (!list.list.empty()) block.fields.emplace(L"events", TableOf(std::move(list)));
    return TableOf(std::move(block));
}

bool EventQueue::FromBlock(const Value &block, EventQueue *out, std::wstring *why) {
    EventQueue q;
    if (!block.table()) return Refuse(why, L"the events are not a block");
    const expr::Table &t = *block.table();
    if (t.fields.empty()) {
        *out = std::move(q);
        return true;
    }
    for (const auto &[key, v] : t.fields)
        if (key != L"next" && key != L"events") return Refuse(why, L"the events hold an unknown key");
    const Value next = t.Field(L"next");
    if (!Whole(next, 1)) return Refuse(why, L"the events' next number is not one");
    const Value events = t.Field(L"events");
    if (!events.nil() && (!events.table() || !events.table()->fields.empty())) return Refuse(why, L"the events are not a list");
    uint64_t last = 0;
    if (events.table()) {
        for (const Value &item : events.table()->list) {
            if (!item.table() || item.table()->list.size()) return Refuse(why, L"an event is not a table");
            const expr::Table &f = *item.table();
            for (const auto &[key, v] : f.fields)
                if (key != L"seq" && key != L"user" && key != L"channel" && key != L"component" && key != L"at" && key != L"value")
                    return Refuse(why, L"an event holds an unknown key");
            Event e;
            const Value seq = f.Field(L"seq"), at = f.Field(L"at");
            if (!Whole(seq, 1) || (uint64_t)seq.number() <= last || seq.number() >= next.number()) return Refuse(why, L"an event's number is out of order");
            if (!Whole(at, 0) || at.number() > 1e12) return Refuse(why, L"an event's time is not one");
            if (f.Field(L"user").type() != T::String || f.Field(L"channel").type() != T::String || f.Field(L"component").type() != T::String)
                return Refuse(why, L"an event lacks its person, channel or component");
            e.seq = (uint64_t)seq.number();
            e.at = (uint64_t)at.number() * 10000000ull;
            e.user = f.Field(L"user").string();
            e.channel = f.Field(L"channel").string();
            e.component = f.Field(L"component").string();
            e.value = f.Field(L"value");
            if ((!e.user.empty() && !IsSidText(e.user)) || !alc::IsChannelName(e.channel) || !IsComponentId(e.component) || IsBuiltInComponent(e.component))
                return Refuse(why, L"an event names no person, channel or component it could");
            if (ValueBytes(e.value).size() > kMaxEventBytes) return Refuse(why, L"an event's value is too large");
            last = e.seq;
            q.bytes_ += EventBytes(e);
            q.events_.push_back(std::move(e));
        }
    }
    if (q.events_.size() > kMaxQueued * 64 || q.bytes_ > kMaxQueuedBytes * 2) return Refuse(why, L"the events are beyond the limits");
    q.next_ = (uint64_t)next.number();
    *out = std::move(q);
    return true;
}

std::wstring EventsPath() { return paths::DataDir() + L"\\events.data"; }

}  // namespace animelogon::channels
