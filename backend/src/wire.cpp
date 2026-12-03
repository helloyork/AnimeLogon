#include "animelogon/backendwire.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#include "animelogon/alc.h"
#include "animelogon/text.h"

namespace animelogon::backend {
namespace {

// The most room a list is given before its values are read; past it the list grows as they arrive.
constexpr size_t kReserveAtMost = 64;

bool KnownKind(uint8_t k) {
    switch ((Kind)k) {
        case Kind::Start: case Kind::Instances: case Kind::Call: case Kind::Changed: case Kind::Refused: case Kind::Stop:
        case Kind::Ready: case Kind::Failed: case Kind::Write: case Kind::Reply: case Kind::Log: case Kind::Timeout:
        case Kind::Stopped: case Kind::Run: case Kind::Uncover: case Kind::StopAll: case Kind::Strike: case Kind::Clean:
        case Kind::Cover: case Kind::Store: case Kind::Emit: case Kind::Signal:
        case Kind::Fetch: case Kind::Fetched: case Kind::WsOpen: case Kind::WsSend: case Kind::WsClose: case Kind::WsMessage:
        case Kind::WsClosed: case Kind::Policy: case Kind::Secrets: case Kind::Picture:
            return true;
    }
    return false;
}

class Writer {
public:
    void Byte(uint8_t b) { out_ += (char)b; }
    void Number(uint64_t v) {
        do {
            uint8_t b = v & 0x7F;
            v >>= 7;
            if (v) b |= 0x80;
            Byte(b);
        } while (v);
    }
    void Bytes(std::string_view s) {
        Number(s.size());
        out_.append(s);
    }
    void Text(const std::wstring &s) { Bytes(ToUtf8(s)); }
    void Double(double d) {
        uint64_t bits = 0;
        std::memcpy(&bits, &d, 8);
        for (int i = 0; i < 8; ++i) Byte((uint8_t)(bits >> (8 * i)));
    }
    void Value(const expr::Value &v) {
        switch (v.type()) {
            case expr::Value::Type::Nil: Byte('0'); return;
            case expr::Value::Type::Boolean: Byte(v.boolean() ? 'T' : 'F'); return;
            case expr::Value::Type::Number: Byte('N'); Double(v.number()); return;
            case expr::Value::Type::String: Byte('S'); Text(v.string()); return;
            case expr::Value::Type::Table: {
                Byte('X');
                const expr::Table *t = v.table();
                Number(t->list.size());
                for (const expr::Value &item : t->list) Value(item);
                Number(t->fields.size());
                for (const auto &[key, value] : t->fields) {
                    Text(key);
                    Value(value);
                }
                return;
            }
        }
        Byte('0');
    }
    std::string take() { return std::move(out_); }

private:
    std::string out_;
};

class Reader {
public:
    explicit Reader(std::string_view s) : s_(s) {}
    bool Fail(const wchar_t *w) {
        if (why_.empty()) why_ = w;
        return false;
    }
    bool Byte(uint8_t *b) {
        if (at_ >= s_.size()) return Fail(L"the message ends early");
        *b = (uint8_t)s_[at_++];
        return true;
    }
    bool Flag(bool *f) {
        uint8_t b = 0;
        if (!Byte(&b) || b > 1) return Fail(L"a flag is neither 0 nor 1");
        *f = b == 1;
        return true;
    }
    bool Number(uint64_t *v) {
        uint64_t r = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            uint8_t b = 0;
            if (!Byte(&b)) return false;
            if (shift == 63 && b > 1) return Fail(L"a number is too large");
            r |= (uint64_t)(b & 0x7F) << shift;
            if (!(b & 0x80)) {
                if (b == 0 && shift) return Fail(L"a number is written longer than it needs");
                *v = r;
                return true;
            }
        }
        return Fail(L"a number is too large");
    }
    bool Count(size_t *n) {
        uint64_t v = 0;
        if (!Number(&v)) return false;
        if (v > s_.size() - at_) return Fail(L"a count is larger than the message");
        *n = (size_t)v;
        return true;
    }
    // A count of values still to come, which the values left in this message's budget must cover.
    bool ValueCount(size_t *n) {
        if (!Count(n)) return false;
        if (*n > kMaxValues - values_) return Fail(L"too many values");
        return true;
    }
    bool Bytes(std::string *out) {
        size_t n = 0;
        if (!Count(&n)) return false;
        out->assign(s_.substr(at_, n));
        at_ += n;
        return true;
    }
    bool Text(std::wstring *out) {
        std::string bytes;
        if (!Bytes(&bytes)) return false;
        const std::wstring w = FromUtf8(bytes);
        if (ToUtf8(w) != bytes) return Fail(L"text is not UTF-8");
        *out = w;
        return true;
    }
    bool Double(double *d) {
        if (s_.size() - at_ < 8) return Fail(L"the message ends early");
        uint64_t bits = 0;
        for (int i = 0; i < 8; ++i) bits |= (uint64_t)(uint8_t)s_[at_ + i] << (8 * i);
        at_ += 8;
        std::memcpy(d, &bits, 8);
        if (!std::isfinite(*d)) return Fail(L"a number is not finite");
        return true;
    }
    bool Value(expr::Value *out, int depth = 0) {
        if (depth > kMaxValueDepth) return Fail(L"values are nested too deep");
        if (++values_ > kMaxValues) return Fail(L"too many values");
        uint8_t tag = 0;
        if (!Byte(&tag)) return false;
        switch (tag) {
            case '0': *out = expr::Value(); return true;
            case 'T': *out = expr::Value::Boolean(true); return true;
            case 'F': *out = expr::Value::Boolean(false); return true;
            case 'N': {
                double d = 0;
                if (!Double(&d)) return false;
                *out = expr::Value::Number(d);
                return true;
            }
            case 'S': {
                std::wstring s;
                if (!Text(&s)) return false;
                *out = expr::Value::String(std::move(s));
                return true;
            }
            case 'X': {
                auto t = std::make_shared<expr::Table>();
                size_t n = 0;
                if (!ValueCount(&n)) return false;
                // The list grows as its values are read and is never sized from the count, which is only
                // the sender's word: a table at every level asking for as many values as the message has
                // bytes would otherwise ask for gigabytes before one value was read.
                t->list.reserve(std::min(n, kReserveAtMost));
                for (size_t i = 0; i < n; ++i) {
                    expr::Value item;
                    if (!Value(&item, depth + 1)) return false;
                    t->list.push_back(std::move(item));
                }
                if (!ValueCount(&n)) return false;
                std::wstring last;
                for (size_t i = 0; i < n; ++i) {
                    std::wstring key;
                    expr::Value v;
                    if (!Text(&key) || !Value(&v, depth + 1)) return false;
                    if (i && !(last < key)) return Fail(L"a table's keys are not in order, or one is there twice");
                    last = key;
                    t->fields.emplace(std::move(key), std::move(v));
                }
                *out = expr::Value::Of(std::move(t));
                return true;
            }
            default: return Fail(L"not a value");
        }
    }
    bool End() { return at_ == s_.size() || Fail(L"bytes after the message"); }
    const std::wstring &why() const { return why_; }

private:
    std::string_view s_;
    size_t at_ = 0, values_ = 0;
    std::wstring why_;
};

}  // namespace

std::string Encode(const Message &m) {
    Writer w;
    w.Byte((uint8_t)m.kind);
    w.Text(m.component);
    w.Text(m.name);
    w.Byte(m.locked ? 1 : 0);
    w.Text(m.user);
    w.Bytes(m.source);
    w.Number((uint64_t)std::max(0, m.line));
    w.Text(m.file);
    w.Number(m.modules.size());
    for (const auto &[name, text] : m.modules) {
        w.Bytes(name);
        w.Bytes(text);
    }
    w.Number(m.memory);
    w.Number((uint64_t)std::max<int64_t>(0, m.instructions));
    w.Value(m.store);
    w.Value(m.priv);
    w.Number(m.instances.size());
    for (const Instance &i : m.instances) {
        w.Text(i.component);
        w.Text(i.id);
        w.Text(i.theme);
        w.Text(i.display);
        w.Number(i.values.size());
        for (const auto &[k, v] : i.values) {
            w.Text(k);
            w.Text(v);
        }
        w.Value(i.settings);
    }
    w.Number(m.id);
    w.Text(m.function);
    w.Text(m.caller);
    w.Number(m.values.size());
    for (const expr::Value &v : m.values) w.Value(v);
    w.Byte(m.ok ? 1 : 0);
    w.Text(m.text);
    w.Byte((uint8_t)m.block);
    w.Byte((uint8_t)m.from);
    w.Number(m.changes.size());
    for (const Change &c : m.changes) {
        w.Text(c.key);
        w.Byte(c.remove ? 1 : 0);
        w.Value(c.value);
    }
    w.Value(m.whole);
    // The network's.
    w.Byte(m.network ? 1 : 0);
    w.Number(m.secrets.size());
    for (const auto &[id, value] : m.secrets) {
        w.Text(id);
        w.Text(value);
    }
    w.Value(m.policy);
    w.Value(m.locale);
    w.Value(m.clock);
    w.Bytes(m.bytes);
    return w.take();
}

bool Decode(std::string_view bytes, Message *out, std::wstring *why) {
    Reader r(bytes);
    Message m;
    uint8_t kind = 0, block = 0, from = 0;
    uint64_t number = 0;
    size_t n = 0;
    auto done = [&](bool ok) {
        if (!ok && why) *why = r.why().empty() ? L"not a backend message" : r.why();
        return ok;
    };
    if (!r.Byte(&kind) || !KnownKind(kind)) return done(r.Fail(L"not a kind of message"));
    m.kind = (Kind)kind;
    if (!r.Text(&m.component) || !r.Text(&m.name) || !r.Flag(&m.locked) || !r.Text(&m.user) || !r.Bytes(&m.source) ||
        !r.Number(&number))
        return done(false);
    if (number > 100000000) return done(r.Fail(L"a line number is too large"));
    m.line = (int)number;
    if (!r.Text(&m.file)) return done(false);
    if (!m.file.empty() && !alc::IsImportName(m.file)) return done(r.Fail(L"not a file a component imports"));
    if (!r.Count(&n)) return done(false);
    for (size_t i = 0; i < n; ++i) {
        std::string name, text;
        if (!r.Bytes(&name) || !r.Bytes(&text)) return done(false);
        if (!m.modules.emplace(std::move(name), std::move(text)).second) return done(r.Fail(L"a module is there twice"));
    }
    if (!r.Number(&m.memory) || !r.Number(&number)) return done(false);
    if (number > (uint64_t)INT64_MAX) return done(r.Fail(L"a budget is too large"));
    m.instructions = (int64_t)number;
    if (!r.Value(&m.store) || !r.Value(&m.priv) || !r.Count(&n)) return done(false);
    for (size_t i = 0; i < n; ++i) {
        Instance inst;
        size_t values = 0;
        if (!r.Text(&inst.component) || !r.Text(&inst.id) || !r.Text(&inst.theme) || !r.Text(&inst.display) || !r.Count(&values))
            return done(false);
        for (size_t k = 0; k < values; ++k) {
            std::wstring key, value;
            if (!r.Text(&key) || !r.Text(&value)) return done(false);
            inst.values[key] = value;
        }
        if (!r.Value(&inst.settings)) return done(false);
        m.instances.push_back(std::move(inst));
    }
    if (!r.Number(&m.id) || !r.Text(&m.function) || !r.Text(&m.caller) || !r.ValueCount(&n)) return done(false);
    m.values.reserve(std::min(n, kReserveAtMost));  // grown as read, as a table's list is
    for (size_t i = 0; i < n; ++i) {
        expr::Value v;
        if (!r.Value(&v)) return done(false);
        m.values.push_back(std::move(v));
    }
    if (!r.Flag(&m.ok) || !r.Text(&m.text) || !r.Byte(&block) || !r.Byte(&from)) return done(false);
    if (block > 1 || from > 3 || from == 2) return done(r.Fail(L"not a block or source"));
    m.block = (Block)block;
    m.from = (Source)from;
    if (!r.Count(&n)) return done(false);
    for (size_t i = 0; i < n; ++i) {
        Change c;
        if (!r.Text(&c.key) || !r.Flag(&c.remove) || !r.Value(&c.value)) return done(false);
        m.changes.push_back(std::move(c));
    }
    if (!r.Value(&m.whole)) return done(false);
    // The network's.
    if (!r.Flag(&m.network) || !r.Count(&n)) return done(false);
    if (n > 256) return done(r.Fail(L"too many secrets"));
    for (size_t i = 0; i < n; ++i) {
        std::wstring id, value;
        if (!r.Text(&id) || !r.Text(&value)) return done(false);
        m.secrets[std::move(id)] = std::move(value);
    }
    if (!r.Value(&m.policy) || !r.Value(&m.locale) || !r.Value(&m.clock) || !r.Bytes(&m.bytes) || !r.End()) return done(false);

    *out = std::move(m);
    return true;
}

bool WriteFrame(HANDLE handle, const std::string &payload) {
    if (payload.size() > kMaxMessage) return false;
    const uint32_t n = (uint32_t)payload.size();
    std::string frame;
    frame.reserve(4 + payload.size());
    for (int i = 0; i < 4; ++i) frame += (char)(n >> (8 * i));
    frame += payload;
    size_t at = 0;
    while (at < frame.size()) {
        DWORD wrote = 0;
        const DWORD chunk = (DWORD)std::min<size_t>(frame.size() - at, 1 << 20);
        if (!WriteFile(handle, frame.data() + at, chunk, &wrote, nullptr) || wrote == 0) return false;
        at += wrote;
    }
    return true;
}

namespace {
bool ReadAll(HANDLE handle, char *to, size_t n) {
    size_t at = 0;
    while (at < n) {
        DWORD got = 0;
        const DWORD chunk = (DWORD)std::min<size_t>(n - at, 1 << 20);
        if (!ReadFile(handle, to + at, chunk, &got, nullptr) || got == 0) return false;
        at += got;
    }
    return true;
}
}  // namespace

bool ReadFrame(HANDLE handle, std::string *payload, size_t max) {
    unsigned char head[4];
    if (!ReadAll(handle, reinterpret_cast<char *>(head), 4)) return false;
    const uint32_t n = head[0] | head[1] << 8 | head[2] << 16 | (uint32_t)head[3] << 24;
    if (n > kMaxMessage || n > max) return false;
    payload->resize(n);
    return n == 0 || ReadAll(handle, payload->data(), n);
}

}  // namespace animelogon::backend
