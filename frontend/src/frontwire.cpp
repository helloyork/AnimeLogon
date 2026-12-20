#include "animelogon/frontwire.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#include "animelogon/alc.h"
#include "animelogon/text.h"

namespace animelogon::front {
namespace {

constexpr size_t kMaxName = 64;          // characters of a variable's, key's or kept name
constexpr size_t kMaxPlacements = 64;    // placements in one Start or Add
constexpr size_t kMaxModules = 64;
constexpr size_t kMaxListed = 64;        // values in one message's list of arguments or answers
constexpr size_t kMaxChanges = 256;      // changes in one Vars or Keep
constexpr size_t kReserveAtMost = 64;    // room a table's list is given before its values are read

bool Known(uint8_t k) {
    switch ((Kind)k) {
        case Kind::Start: case Kind::Add: case Kind::Event: case Kind::Bind: case Kind::Store: case Kind::Data:
        case Kind::Session: case Kind::Ready: case Kind::Reply: case Kind::Signal: case Kind::Stop: case Kind::Up: case Kind::Failed:
        case Kind::Vars: case Kind::Keep: case Kind::Call: case Kind::Act: case Kind::Log: case Kind::Timeout: case Kind::Stopped:
        case Kind::Write: case Kind::Remove: case Kind::Removed:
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
            case expr::Value::Type::Number: Byte('N'); Double(std::isfinite(v.number()) ? v.number() : 0.0); return;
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
    // A count of things still to come, each at least one byte, and at most `most` of them.
    bool Count(size_t *n, size_t most) {
        uint64_t v = 0;
        if (!Number(&v)) return false;
        if (v > s_.size() - at_) return Fail(L"a count is larger than the message");
        if (v > most) return Fail(L"too many of something in one message");
        *n = (size_t)v;
        return true;
    }
    bool Bytes(std::string *out, size_t most) {
        size_t n = 0;
        if (!Count(&n, most)) return false;
        out->assign(s_.substr(at_, n));
        at_ += n;
        return true;
    }
    // Text of at most `most` characters (each at most 4 bytes of UTF-8), valid UTF-8, no NUL.
    bool Text(std::wstring *out, size_t most) {
        std::string bytes;
        if (!Bytes(&bytes, most * 4)) return false;
        const std::wstring w = FromUtf8(bytes);
        if (ToUtf8(w) != bytes) return Fail(L"text is not UTF-8");
        if (w.size() > most) return Fail(L"text is too long");
        if (w.find(L'\0') != std::wstring::npos) return Fail(L"text holds a null character");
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
                if (!Text(&s, kMaxFromHost)) return false;
                *out = expr::Value::String(std::move(s));
                return true;
            }
            case 'X': {
                auto t = std::make_shared<expr::Table>();
                size_t n = 0;
                if (!Count(&n, kMaxValues - values_)) return false;
                // The list grows as its values are read and is never sized from the count, which is only
                // the sender's word: a table at every level asking for as many values as the message has
                // bytes would otherwise ask for hundreds of megabytes before one value was read.
                t->list.reserve(std::min(n, kReserveAtMost));
                for (size_t i = 0; i < n; ++i) {
                    expr::Value item;
                    if (!Value(&item, depth + 1)) return false;
                    t->list.push_back(std::move(item));
                }
                if (!Count(&n, kMaxValues - values_)) return false;
                std::wstring last;
                for (size_t i = 0; i < n; ++i) {
                    std::wstring key;
                    expr::Value v;
                    if (!Text(&key, 1024) || !Value(&v, depth + 1)) return false;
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
    bool Name(std::wstring *out) {
        if (!Text(out, kMaxName)) return false;
        return out->empty() || expr::IsName(*out) || Fail(L"a name is not a Lua name");
    }
    bool End() { return at_ == s_.size() || Fail(L"bytes after the message"); }
    const std::wstring &why() const { return why_; }

private:
    std::string_view s_;
    size_t at_ = 0, values_ = 0;
    std::wstring why_;
};

}  // namespace

bool FromHost(Kind k) {
    switch (k) {
        case Kind::Up: case Kind::Failed: case Kind::Vars: case Kind::Keep: case Kind::Call: case Kind::Act:
        case Kind::Log: case Kind::Timeout: case Kind::Stopped: case Kind::Write:
        case Kind::Removed:
            return true;
        default: return false;
    }
}

std::string Encode(const Message &m) {
    Writer w;
    w.Byte((uint8_t)m.kind);
    w.Number(m.instance);
    w.Byte(m.all ? 1 : 0);
    w.Text(m.component);
    w.Text(m.name);
    w.Bytes(m.source);
    w.Bytes(m.alc);
    w.Number((uint64_t)std::max(0, m.line));
    w.Text(m.file);
    w.Number(m.modules.size());
    for (const auto &[name, text] : m.modules) {
        w.Bytes(name);
        w.Bytes(text);
    }
    w.Number(m.memory);
    w.Number((uint64_t)std::max<int64_t>(0, m.instructions));
    w.Number(m.placements.size());
    for (const PlacementScript &p : m.placements) {
        w.Number(p.instance);
        w.Number(p.watch.size());
        for (const std::wstring &name : p.watch) w.Text(name);
        w.Value(p.settings);
        w.Value(p.kept);
    }
    w.Value(m.store);
    w.Value(m.data);
    w.Byte(m.locked ? 1 : 0);
    w.Text(m.user);
    w.Byte(m.ready ? 1 : 0);
    w.Value(m.locale);
    w.Value(m.clock);
    w.Text(m.text);
    w.Number(m.token);
    w.Byte(m.ok ? 1 : 0);
    w.Number(m.values.size());
    for (const expr::Value &v : m.values) w.Value(v);
    w.Number(m.changes.size());
    for (const Change &c : m.changes) {
        w.Text(c.name);
        w.Byte(c.remove ? 1 : 0);
        w.Value(c.value);
    }
    return w.take();
}

bool Decode(std::string_view bytes, Message *out, std::wstring *why) {
    Reader r(bytes);
    Message m;
    uint8_t kind = 0;
    uint64_t number = 0;
    size_t n = 0;
    auto done = [&](bool ok) {
        if (!ok && why) *why = r.why().empty() ? L"not a frontend message" : r.why();
        return ok;
    };
    if (!r.Byte(&kind) || !Known(kind)) return done(r.Fail(L"not a kind of message"));
    m.kind = (Kind)kind;
    if (!r.Number(&number)) return done(false);
    if (number > UINT32_MAX) return done(r.Fail(L"a placement's number is too large"));
    m.instance = (uint32_t)number;
    if (!r.Flag(&m.all) || !r.Text(&m.component, 64) || !r.Text(&m.name, 256) || !r.Bytes(&m.source, kMaxToHost) ||
        !r.Bytes(&m.alc, alc::kMaxBytes) || !r.Number(&number))
        return done(false);
    if (number > 100000000) return done(r.Fail(L"a line number is too large"));
    m.line = (int)number;
    if (!r.Text(&m.file, 64)) return done(false);
    if (!m.file.empty() && !alc::IsImportName(m.file)) return done(r.Fail(L"not a file a component imports"));
    if (!r.Count(&n, kMaxModules)) return done(false);
    for (size_t i = 0; i < n; ++i) {
        std::string name, text;
        if (!r.Bytes(&name, 64) || !r.Bytes(&text, kMaxToHost)) return done(false);
        if (!m.modules.emplace(std::move(name), std::move(text)).second) return done(r.Fail(L"a module is there twice"));
    }
    if (!r.Number(&m.memory) || !r.Number(&number)) return done(false);
    if (number > (uint64_t)INT64_MAX) return done(r.Fail(L"a budget is too large"));
    m.instructions = (int64_t)number;
    if (!r.Count(&n, kMaxPlacements)) return done(false);
    for (size_t i = 0; i < n; ++i) {
        PlacementScript p;
        size_t names = 0;
        if (!r.Number(&number)) return done(false);
        if (number > UINT32_MAX) return done(r.Fail(L"a placement's number is too large"));
        p.instance = (uint32_t)number;
        if (!r.Count(&names, kMaxNames)) return done(false);
        p.watch.resize(names);
        for (std::wstring &name : p.watch)
            if (!r.Name(&name)) return done(false);
        if (!r.Value(&p.settings) || !r.Value(&p.kept)) return done(false);
        m.placements.push_back(std::move(p));
    }
    if (!r.Value(&m.store) || !r.Value(&m.data) || !r.Flag(&m.locked) || !r.Text(&m.user, 256) || !r.Flag(&m.ready) ||
        !r.Value(&m.locale) || !r.Value(&m.clock) || !r.Text(&m.text, kMaxText) || !r.Number(&m.token) || !r.Flag(&m.ok) || !r.Count(&n, kMaxListed))
        return done(false);
    m.values.reserve(n);  // at most kMaxListed
    for (size_t i = 0; i < n; ++i) {
        expr::Value v;
        if (!r.Value(&v)) return done(false);
        m.values.push_back(std::move(v));
    }
    if (!r.Count(&n, kMaxChanges)) return done(false);
    for (size_t i = 0; i < n; ++i) {
        Change c;
        if (!r.Name(&c.name) || c.name.empty() || !r.Flag(&c.remove) || !r.Value(&c.value)) return done(r.Fail(L"a change is not one"));
        m.changes.push_back(std::move(c));
    }
    if (!r.End()) return done(false);
    *out = std::move(m);
    return true;
}

}  // namespace animelogon::front
