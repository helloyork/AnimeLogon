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

std::string EncodeJson(const Value &value) {
    std::string out;
    Json(&out, value);
    return out;
}

std::wstring ChannelOf(const std::wstring &space, const std::wstring &event) { return space + L"." + event; }

bool IsChannel(const std::wstring &channel) {
    const size_t dot = channel.rfind(L'.');
    return dot != std::wstring::npos && alc::IsNamespaceName(channel.substr(0, dot)) && expr::IsName(channel.substr(dot + 1)) &&
           channel.size() - dot - 1 <= alc::kMaxActionName;
}

std::string EncodeRequest(const Request &request) {
    Writer w;
    w.Raw(kMagic, 4);
    if (request.kind == Request::Kind::Call) {
        w.Byte('C');
        w.Text(request.call.space);
        w.Text(request.call.action);
        w.Text(request.call.text);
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
    if (kind == 'C') {
        q.kind = Request::Kind::Call;
        if (!r.Text(&q.call.space, alc::kMaxNamespaceName) || !r.Text(&q.call.action, alc::kMaxActionName) || !r.Text(&q.call.text, kMaxText))
            return Refuse(why, r.why());
        if (!alc::IsNamespaceName(q.call.space)) return Refuse(why, L"the request names no namespace");
        if (!alc::IsActionName(q.call.action)) return Refuse(why, L"the request names no action");
        if (ToUtf8(q.call.text).size() > kMaxText) return Refuse(why, L"the text is longer than 64 KB");
    } else if (kind == 'L') {
        q.kind = Request::Kind::Listen;
        char once;
        if (!r.Text(&q.listen.channel, alc::kMaxNamespaceName + 1 + alc::kMaxActionName) || !r.Byte(&once)) return Refuse(why, r.why());
        if (!IsChannel(q.listen.channel)) return Refuse(why, L"the request names no event");
        if (once != 0 && once != 1) return Refuse(why, L"once is 0 or 1");
        q.listen.once = once == 1;
    } else {
        return Refuse(why, L"the request asks for nothing known");
    }
    if (!r.AtEnd()) return Refuse(why, L"the request goes on after its end");
    *out = std::move(q);
    return true;
}

std::string EncodeCallAnswer(const CallAnswer &answer) {
    Writer w;
    w.Byte('R');
    w.Byte((char)answer.status);
    std::wstring text = answer.text;
    while (ToUtf8(text).size() > kMaxText) text.resize(text.size() / 2);
    w.Text(text);
    return std::move(w.out());
}

bool DecodeCallAnswer(std::string_view bytes, CallAnswer *out, std::wstring *why) {
    if (bytes.size() > kMaxMessage) return Refuse(why, L"the answer is too large");
    Reader r(bytes);
    char tag, status;
    if (!r.Byte(&tag) || tag != 'R' || !r.Byte(&status)) return Refuse(why, L"the answer is not a call's");
    if (status < 0 || status > (char)CallStatus::Refused) return Refuse(why, L"the answer's status is unknown");
    CallAnswer a;
    a.status = (CallStatus)status;
    if (!r.Text(&a.text, kMaxText)) return Refuse(why, r.why());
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

int ExitCodeOf(const CallAnswer &answer) {
    switch (answer.status) {
    case CallStatus::Answered: return kExitDone;
    case CallStatus::Failed: return kExitHandler;
    case CallStatus::NotRunning: return kExitNotRunning;
    case CallStatus::Nobody: return kExitNobody;
    case CallStatus::TooMany: return kExitTooMany;
    case CallStatus::Timeout: return kExitTimeout;
    default: return kExitFailed;
    }
}

// --- installed components --------------------------------------------------------------------

void Directory::Refresh() {
    std::set<std::wstring> seen;
    // The built-in components, as built in: they do not change while the program runs.
    for (const std::wstring &id : BuiltInComponents()) {
        seen.insert(id);
        if (kept_.count(id)) continue;
        Kept k;
        skin::Skin s;
        if (LoadComponent(id, &s) && s.format2) {
            k.format2 = true;
            k.entry.id = id;
            k.entry.name = s.format2->name;
            k.entry.space = s.format2->space;
        }
        kept_[id] = std::move(k);
    }
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((ComponentsDir() + L"\\*").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring id = fd.cFileName;
            // A built-in component's folder holds its data alone: it is read above.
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
                k.entry.space = s.format2->space;
            }
            kept_[id] = std::move(k);
        } while (FindNextFileW(find, &fd) && seen.size() < 100000);
        FindClose(find);
    }
    for (auto it = kept_.begin(); it != kept_.end();) it = seen.count(it->first) ? std::next(it) : kept_.erase(it);
}

const Directory::Entry *Directory::Owner(const std::wstring &space) const {
    for (const auto &[id, k] : kept_)
        if (k.format2 && !space.empty() && k.entry.space.name == space) return &k.entry;
    return nullptr;
}

const Directory::Entry *Directory::Find(const std::wstring &id) const {
    const auto it = kept_.find(id);
    return it != kept_.end() && it->second.format2 ? &it->second.entry : nullptr;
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
            if ((!e.user.empty() && !IsSidText(e.user)) || !IsChannel(e.channel) || !IsComponentId(e.component))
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
