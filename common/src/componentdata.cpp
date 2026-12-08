#include "animelogon/componentdata.h"

#include <wincrypt.h>

#include <algorithm>
#include <functional>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <set>

#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"

namespace animelogon::componentdata {
namespace {

using expr::Value;
using T = Value::Type;

bool Refuse(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}

Value TableOf(expr::Table t) { return Value::Of(std::make_shared<const expr::Table>(std::move(t))); }

// UTF-8, or false for a string with a lone surrogate or a null character.
bool Utf8Of(const std::wstring &s, std::string *out) {
    out->clear();
    if (s.empty()) return true;
    if (s.find(L'\0') != std::wstring::npos) return false;
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return false;
    out->resize((size_t)n);
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), (int)s.size(), out->data(), n, nullptr, nullptr);
    return true;
}

bool IsKey(const std::wstring &key) {
    if (key.empty() || key.size() > kMaxKey) return false;
    for (wchar_t c : key)
        if (c < 0x20 || c == 0x7F) return false;
    std::string utf8;
    return Utf8Of(key, &utf8);
}

bool Check(const Value &v, int depth, size_t *count, std::wstring *why) {
    if (++*count > kMaxValues) return Refuse(why, L"the data holds too many values");
    switch (v.type()) {
    case T::Nil: return Refuse(why, L"a value cannot be nil");
    case T::Boolean: return true;
    case T::Number: return std::isfinite(v.number()) ? true : Refuse(why, L"a number must be finite");
    case T::String: {
        std::string utf8;
        if (!Utf8Of(v.string(), &utf8)) return Refuse(why, L"a string holds a null character or a lone surrogate");
        return utf8.size() <= kMaxString ? true : Refuse(why, L"a string is longer than 64 KB");
    }
    case T::Table: {
        if (depth >= kMaxDepth) return Refuse(why, L"lists and tables nest more than 16 deep");
        const expr::Table &t = *v.table();
        if (!t.list.empty() && !t.fields.empty()) return Refuse(why, L"a table holds a list or keys, not both");
        if (t.list.size() > kMaxItems || t.fields.size() > kMaxItems) return Refuse(why, L"a list or table holds more than 10000 values");
        for (const Value &item : t.list)
            if (!Check(item, depth + 1, count, why)) return false;
        for (const auto &[key, item] : t.fields) {
            if (!IsKey(key)) return Refuse(why, L"a key is 1 to 128 characters without control characters");
            if (!Check(item, depth + 1, count, why)) return false;
        }
        return true;
    }
    }
    return false;
}

// Two values alike all the way down.
bool Same(const Value &a, const Value &b) {
    if (a.type() != b.type()) return false;
    switch (a.type()) {
    case T::Nil: return true;
    case T::Boolean: return a.boolean() == b.boolean();
    case T::Number: return a.number() == b.number();
    case T::String: return a.string() == b.string();
    case T::Table: {
        if (a.table() == b.table()) return true;
        const expr::Table &x = *a.table(), &y = *b.table();
        if (x.list.size() != y.list.size() || x.fields.size() != y.fields.size()) return false;
        for (size_t i = 0; i < x.list.size(); ++i)
            if (!Same(x.list[i], y.list[i])) return false;
        for (auto i = x.fields.begin(), j = y.fields.begin(); i != x.fields.end(); ++i, ++j)
            if (i->first != j->first || !Same(i->second, j->second)) return false;
        return true;
    }
    }
    return false;
}

// --- the binary form ----------------------------------------------------------------------

constexpr char kFileMagic[] = "ALS1";
constexpr char kRequestMagic[] = "ALCD";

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
    void Text(const std::wstring &s) {
        std::string utf8;
        Utf8Of(s, &utf8);
        Count(utf8.size());
        out_ += utf8;
    }
    void Raw(const char *s, size_t n) { out_.append(s, n); }
    void Put(const Value &v) {
        switch (v.type()) {
        case T::Boolean: Byte(v.boolean() ? 'T' : 'F'); break;
        case T::Number: {
            Byte('N');
            double d = v.number();
            if (d == 0) d = 0;  // -0 is written as 0
            uint64_t bits;
            std::memcpy(&bits, &d, 8);
            for (int i = 0; i < 8; ++i) out_.push_back((char)((bits >> (8 * i)) & 0xFF));
            break;
        }
        case T::String:
            Byte('S');
            Text(v.string());
            break;
        case T::Table: {
            const expr::Table &t = *v.table();
            if (!t.fields.empty()) {
                Byte('M');
                Count(t.fields.size());
                for (const auto &[key, item] : t.fields) {
                    Text(key);
                    Put(item);
                }
            } else {
                Byte('L');
                Count(t.list.size());
                for (const Value &item : t.list) Put(item);
            }
            break;
        }
        default: break;
        }
    }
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
        if (pos_ >= s_.size()) return Fail(L"the data ends early");
        *out = s_[pos_++];
        return true;
    }
    bool Magic(const char *magic) {
        if (s_.size() - pos_ < 4 || std::memcmp(s_.data() + pos_, magic, 4) != 0) return Fail(L"the data does not start as it should");
        pos_ += 4;
        return true;
    }
    bool Count(uint64_t *out, uint64_t most) {
        uint64_t n = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            char c;
            if (!Byte(&c)) return false;
            const uint8_t b = (uint8_t)c;
            n |= (uint64_t)(b & 0x7F) << shift;
            if (!(b & 0x80)) {
                // The shortest form: no last byte of 0 after the first.
                if (shift && !b) return Fail(L"a count is not written in its shortest form");
                if (n > most) return Fail(L"a count is beyond the limits");
                *out = n;
                return true;
            }
        }
        return Fail(L"a count is too long");
    }
    bool Text(std::wstring *out, size_t most) {
        uint64_t n = 0;
        if (!Count(&n, most)) return false;
        if (s_.size() - pos_ < n) return Fail(L"the data ends early");
        out->clear();
        if (n) {
            const int w = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s_.data() + pos_, (int)n, nullptr, 0);
            if (w <= 0) return Fail(L"a string is not UTF-8");
            out->resize((size_t)w);
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s_.data() + pos_, (int)n, out->data(), w);
            if (out->find(L'\0') != std::wstring::npos) return Fail(L"a string holds a null character");
        }
        pos_ += (size_t)n;
        return true;
    }
    bool Get(Value *out, int depth = 0) {
        if (++values_ > kMaxValues) return Fail(L"the data holds too many values");
        char tag;
        if (!Byte(&tag)) return false;
        switch (tag) {
        case 'T': *out = Value::Boolean(true); return true;
        case 'F': *out = Value::Boolean(false); return true;
        case 'N': {
            if (s_.size() - pos_ < 8) return Fail(L"the data ends early");
            uint64_t bits = 0;
            for (int i = 0; i < 8; ++i) bits |= (uint64_t)(uint8_t)s_[pos_ + i] << (8 * i);
            pos_ += 8;
            double d;
            std::memcpy(&d, &bits, 8);
            if (!std::isfinite(d)) return Fail(L"a number is not finite");
            if (d == 0 && std::signbit(d)) return Fail(L"a number is written as -0");
            *out = Value::Number(d);
            return true;
        }
        case 'S': {
            std::wstring s;
            if (!Text(&s, kMaxString)) return false;
            *out = Value::String(std::move(s));
            return true;
        }
        case 'L':
        case 'M': {
            if (depth >= kMaxDepth) return Fail(L"lists and tables nest too deeply");
            uint64_t n = 0;
            if (!Count(&n, kMaxItems)) return false;
            expr::Table t;
            if (tag == 'L') {
                t.list.reserve((size_t)n);
                for (uint64_t i = 0; i < n; ++i) {
                    Value item;
                    if (!Get(&item, depth + 1)) return false;
                    t.list.push_back(std::move(item));
                }
            } else {
                if (!n) return Fail(L"an empty table is written as a list");
                std::wstring last;
                for (uint64_t i = 0; i < n; ++i) {
                    std::wstring key;
                    if (!Text(&key, kMaxKey * 4)) return false;
                    if (!IsKey(key)) return Fail(L"a key is 1 to 128 characters without control characters");
                    if (i && !(last < key)) return Fail(L"keys are not in order, or one is written twice");
                    Value item;
                    if (!Get(&item, depth + 1)) return false;
                    last = key;
                    t.fields.emplace_hint(t.fields.end(), std::move(key), std::move(item));
                }
            }
            *out = TableOf(std::move(t));
            return true;
        }
        default: return Fail(L"a value of an unknown kind");
        }
    }

private:
    std::string_view s_;
    size_t pos_ = 0;
    size_t values_ = 0;
    std::wstring why_;
};

const wchar_t *SourceName(Source s) {
    return s == Source::Feed ? L"the Feed page" : s == Source::Backend ? L"the backend" : L"the frontend script";
}

}  // namespace

Value EmptyBlock() { return TableOf({}); }

bool IsValue(const Value &v, std::wstring *why) {
    size_t count = 0;
    return Check(v, 0, &count, why);
}

std::string Serialize(const Value &block) {
    size_t count = 0;
    if (!block.table() || !block.table()->list.empty() || !Check(block, 0, &count, nullptr)) return {};
    Writer w;
    w.Raw(kFileMagic, 4);
    w.Put(block);
    if (w.out().size() > kMaxBlockBytes) return {};
    return std::move(w.out());
}

bool Deserialize(std::string_view bytes, Value *out, std::wstring *why) {
    if (bytes.size() > kMaxBlockBytes) return Refuse(why, L"the data is larger than 1 MB");
    Reader r(bytes);
    Value v;
    if (!r.Magic(kFileMagic) || !r.Get(&v)) return Refuse(why, r.why());
    if (!r.AtEnd()) return Refuse(why, L"the data goes on after its block");
    if (!v.table() || !v.table()->list.empty()) return Refuse(why, L"a block is a table of keys");
    *out = std::move(v);
    return true;
}

bool Apply(const alc::Component &component, const Value &current, const Write &write, Value *next,
           std::vector<std::wstring> *changed, std::wstring *why) {
    if (write.block == Block::Private && write.source != Source::Backend)
        return Refuse(why, L"only the component's backend writes its private data");
    const bool store = write.block == Block::Store;
    std::set<std::wstring> keys;
    for (const Change &c : write.changes) {
        if (!IsKey(c.key)) return Refuse(why, L"a key is 1 to 128 characters without control characters");
        if (!keys.insert(c.key).second) return Refuse(why, L"the key " + c.key + L" is written twice in one change");
        const alc::FeedModule *module = store ? alc::FindModule(component.feed, c.key) : nullptr;
        const alc::Entry *entry = store && !module ? alc::FindEntry(component.store, c.key) : nullptr;
        const bool source = store && !module && !entry &&
                            std::any_of(component.sources.begin(), component.sources.end(), [&](const alc::Source &s) { return s.id == c.key; });
        // A secret never sits in the store, whoever writes; a host is the person's alone, since
        // the addresses <permissions> declares may name it.
        if (module && module->kind == alc::ModuleKind::Secret) return Refuse(why, c.key + L" is a secret, kept apart from the store");
        if (module && module->kind == alc::ModuleKind::Host && write.source != Source::Feed)
            return Refuse(why, L"Feed." + c.key + L" is an address the person fills in on the Feed page, and nothing else writes it");
        if (write.source == Source::Feed) {
            if (!module) return Refuse(why, c.key + L" is not one of the component's Feed modules");
            if (module->kind == alc::ModuleKind::Status || module->readonly)
                return Refuse(why, c.key + L" is filled in by the component, not on the Feed page");
        }
        if (store && !module && !entry && !(source && write.source == Source::Backend))
            return Refuse(why, source ? c.key + L" is kept by the component's source: its backend writes it"
                                      : L"Store has no key " + c.key + L": the component declares its keys in <store>");
        if (c.remove) {
            if (module && module->required) return Refuse(why, c.key + L" cannot be empty");
            continue;
        }
        std::wstring inner;
        if (!IsValue(c.value, &inner)) return Refuse(why, c.key + L": " + inner);
        if (module && !alc::IsModuleValue(*module, c.value, why)) return false;
        if (entry && !alc::IsEntryValue(*entry, c.value, L"Store." + c.key, why)) return false;
    }
    expr::Table t;
    if (current.table()) t.fields = current.table()->fields;
    std::vector<std::wstring> moved;
    for (const Change &c : write.changes) {
        const auto it = t.fields.find(c.key);
        if (c.remove) {
            if (it == t.fields.end()) continue;
            t.fields.erase(it);
        } else {
            if (it != t.fields.end() && Same(it->second, c.value)) continue;
            t.fields[c.key] = c.value;
        }
        moved.push_back(c.key);
    }
    Value result = TableOf(std::move(t));
    size_t count = 0;
    if (!Check(result, 0, &count, why)) return false;
    if (Serialize(result).empty())
        return Refuse(why, Format(L"the data %s writes would be larger than 1 MB", SourceName(write.source)));
    *next = std::move(result);
    if (changed) *changed = std::move(moved);
    return true;
}

std::wstring StorePath(const std::wstring &component) { return ComponentDir(component) + L"\\store.data"; }
std::wstring PrivatePath(const std::wstring &component) { return ComponentDir(component) + L"\\private.data"; }

bool ReadBlock(const std::wstring &file, Value *out, std::wstring *why) {
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) {
            *out = EmptyBlock();
            return true;
        }
        return Refuse(why, Format(L"its data cannot be read (%lu)", e));
    }
    std::wstring trust;
    if (!secure::IsTrusted(file, &trust)) return Refuse(why, L"its data is not administrators' alone: " + trust);
    std::vector<uint8_t> bytes;
    if (!secure::ReadFileBytes(file, &bytes, kMaxBlockBytes)) return Refuse(why, L"its data cannot be read");
    std::wstring bad;
    if (!Deserialize(std::string_view((const char *)bytes.data(), bytes.size()), out, &bad)) return Refuse(why, L"its data is damaged: " + bad);
    return true;
}

DWORD WriteBlock(const std::wstring &file, const Value &block, bool systemOnly) {
    if (block.table() && block.table()->fields.empty() && block.table()->list.empty()) {
        if (DeleteFileW(file.c_str())) return ERROR_SUCCESS;
        const DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? ERROR_SUCCESS : e;
    }
    const std::string bytes = Serialize(block);
    if (bytes.empty()) return ERROR_INVALID_DATA;
    if (systemOnly) {
        // The lock screen may be reading the file the moment it is replaced; it lets go at once.
        DWORD e = ERROR_SUCCESS;
        for (int attempt = 0; attempt < 10; ++attempt) {
            e = secure::WriteBytes(file, bytes.data(), bytes.size(), kFileSddl);
            if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED) break;
            Sleep(30);
        }
        return e;
    }
    // A sandbox's or a test's: through a file beside it, renamed over it.
    const std::wstring temporary = file + L".new";
    HANDLE h = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
    const DWORD e = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(temporary.c_str());
        return e;
    }
    if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD m = GetLastError();
        DeleteFileW(temporary.c_str());
        return m;
    }
    return ERROR_SUCCESS;
}

namespace {

// The installed or built-in format 2 component `id`, as its component.alc reads.
bool ComponentOf(const std::wstring &id, alc::Component *out, std::wstring *why) {
    if (!IsComponentId(id)) return Refuse(why, L"there is no such component");
    skin::Skin s;
    std::wstring reason;
    if (!LoadComponent(id, &s, &reason)) return Refuse(why, L"the component cannot be read: " + reason);
    if (!s.format2) return Refuse(why, L"only format 2 components keep data");
    *out = *s.format2;
    return true;
}

// Its Feed modules alone.
bool ModulesOf(const std::wstring &id, std::vector<alc::FeedModule> *out, std::wstring *why) {
    alc::Component c;
    if (!ComponentOf(id, &c, why)) return false;
    *out = std::move(c.feed);
    return true;
}

}  // namespace

Value Fitting(const alc::Component &component, const Value &block) {
    expr::Table t;
    if (block.table())
        for (const auto &[key, value] : block.table()->fields) {
            Value held;
            if (const alc::FeedModule *m = alc::FindModule(component.feed, key)) held = alc::FittingValue(*m, value);
            else if (const alc::Entry *e = alc::FindEntry(component.store, key)) held = alc::IsEntryValue(*e, value, L"", nullptr) ? value : Value();
            else if (alc::FindSource(component, key)) held = value;
            if (!held.nil()) t.fields[key] = held;
        }
    return TableOf(std::move(t));
}

bool ReadStore(const std::wstring &component, Value *out, std::wstring *why) {
    alc::Component c;
    Value block;
    if (!ComponentOf(component, &c, why) || !ReadBlock(StorePath(component), &block, why)) return false;
    *out = Fitting(c, block);
    return true;
}

bool Commit(const std::wstring &component, const Write &write, bool systemOnly, Value *after, std::wstring *why) {
    alc::Component c;
    if (!ComponentOf(component, &c, why)) return false;
    const std::wstring file = write.block == Block::Store ? StorePath(component) : PrivatePath(component);
    Value current;
    if (!ReadBlock(file, &current, why)) return false;
    // What an earlier version kept and this one does not take goes with its first write.
    if (write.block == Block::Store) current = Fitting(c, current);
    Value next;
    std::vector<std::wstring> changed;
    if (!Apply(c, current, write, &next, &changed, why)) return false;
    if (!changed.empty()) {
        DWORD e = MakeDataFolder(component, systemOnly);
        if (e == ERROR_SUCCESS) e = WriteBlock(file, next, systemOnly);
        if (e != ERROR_SUCCESS) return Refuse(why, Format(L"the data could not be kept (%lu)", e));
    }
    if (after) *after = std::move(next);
    return true;
}

DWORD MakeDataFolder(const std::wstring &component, bool systemOnly) {
    const std::wstring dir = ComponentDir(component);
    const DWORD attributes = GetFileAttributesW(dir.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) return attributes & FILE_ATTRIBUTE_DIRECTORY ? ERROR_SUCCESS : ERROR_DIRECTORY;
    if (!IsBuiltInComponent(component)) return ERROR_PATH_NOT_FOUND;
    if (systemOnly) return secure::SecureDirectory(dir);
    return paths::CreateDirectories(dir) ? ERROR_SUCCESS : GetLastError();
}

// --- secrets --------------------------------------------------------------------------------

namespace {

// Mixed into the encryption, so that another program's blob protected under the same account does
// not pass for this one.
const char kSecretEntropy[] = "AnimeLogon component secrets 1";

bool Protect(const std::string &plain, std::string *out) {
    DATA_BLOB in{(DWORD)plain.size(), (BYTE *)plain.data()}, entropy{(DWORD)sizeof(kSecretEntropy) - 1, (BYTE *)kSecretEntropy}, result{};
    if (!CryptProtectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &result)) return false;
    out->assign((const char *)result.pbData, result.cbData);
    SecureZeroMemory(result.pbData, result.cbData);
    LocalFree(result.pbData);
    return true;
}

bool Unprotect(const std::vector<uint8_t> &blob, std::string *out) {
    DATA_BLOB in{(DWORD)blob.size(), (BYTE *)blob.data()}, entropy{(DWORD)sizeof(kSecretEntropy) - 1, (BYTE *)kSecretEntropy}, result{};
    if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &result)) return false;
    out->assign((const char *)result.pbData, result.cbData);
    SecureZeroMemory(result.pbData, result.cbData);
    LocalFree(result.pbData);
    return true;
}

// The component's Feed modules, as ModulesOf, for a secret.
bool SecretModule(const std::wstring &component, const std::wstring &id, alc::FeedModule *out, std::wstring *why) {
    std::vector<alc::FeedModule> feed;
    if (!ModulesOf(component, &feed, why)) return false;
    const alc::FeedModule *m = alc::FindModule(feed, id);
    if (!m || m->kind != alc::ModuleKind::Secret) return Refuse(why, id + L" is not one of the component's secrets");
    *out = *m;
    return true;
}

}  // namespace

std::wstring SecretPath(const std::wstring &component) { return ComponentDir(component) + L"\\secret.data"; }

bool ReadSecrets(const std::wstring &component, Secrets *out, std::wstring *why) {
    out->clear();
    const std::wstring file = SecretPath(component);
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return true;
        return Refuse(why, Format(L"its secrets cannot be read (%lu)", e));
    }
    std::wstring trust;
    if (!secure::IsTrusted(file, &trust)) return Refuse(why, L"its secrets are not administrators' alone: " + trust);
    std::vector<uint8_t> blob;
    if (!secure::ReadFileBytes(file, &blob, 4 * kMaxBlockBytes)) return Refuse(why, L"its secrets cannot be read");
    std::string plain;
    if (!Unprotect(blob, &plain)) return Refuse(why, Format(L"its secrets cannot be decrypted (%lu)", GetLastError()));
    Value block;
    std::wstring bad;
    const bool ok = Deserialize(plain, &block, &bad);
    SecureZeroMemory(plain.data(), plain.size());
    if (!ok) return Refuse(why, L"its secrets are damaged: " + bad);
    for (const auto &[id, v] : block.table()->fields) {
        if (v.type() != T::String) return Refuse(why, L"its secrets are damaged: " + id + L" is not a text");
        (*out)[id] = v.string();
    }
    return true;
}

DWORD WriteSecrets(const std::wstring &component, const Secrets &secrets, bool systemOnly) {
    const std::wstring file = SecretPath(component);
    if (secrets.empty()) {
        if (DeleteFileW(file.c_str())) return ERROR_SUCCESS;
        const DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? ERROR_SUCCESS : e;
    }
    expr::Table t;
    for (const auto &[id, value] : secrets) t.fields[id] = Value::String(value);
    std::string plain = Serialize(TableOf(std::move(t)));
    if (plain.empty()) return ERROR_INVALID_DATA;
    std::string blob;
    const bool ok = Protect(plain, &blob);
    SecureZeroMemory(plain.data(), plain.size());
    if (!ok) return GetLastError() ? GetLastError() : ERROR_ENCRYPTION_FAILED;
    if (const DWORD made = MakeDataFolder(component, systemOnly); made != ERROR_SUCCESS) return made;
    if (systemOnly) return secure::WriteBytes(file, blob.data(), blob.size(), kFileSddl);
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD wrote = 0;
    const bool written = WriteFile(h, blob.data(), (DWORD)blob.size(), &wrote, nullptr) && wrote == blob.size();
    const DWORD e = written ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);
    return e;
}

bool SetSecret(const std::wstring &component, const std::wstring &module, const std::wstring &value, bool remove, bool systemOnly,
               std::vector<std::wstring> *filled, std::wstring *why) {
    alc::FeedModule m;
    if (!SecretModule(component, module, &m, why)) return false;
    if (!remove && !alc::IsModuleValue(m, Value::String(value), why)) return false;
    Secrets secrets;
    if (!ReadSecrets(component, &secrets, why)) {
        // A file that cannot be read any more (another machine's, a restored copy) gives way to the
        // new value rather than keeping every secret of the component from being written again.
        secrets.clear();
    }
    if (remove) secrets.erase(module);
    else secrets[module] = value;
    const DWORD e = WriteSecrets(component, secrets, systemOnly);
    if (e != ERROR_SUCCESS) return Refuse(why, Format(L"the secret could not be kept (%lu)", e));
    if (filled) *filled = FilledSecrets(component);
    return true;
}

Secrets FilledSecretValues(const std::wstring &component, std::wstring *why) {
    std::vector<alc::FeedModule> feed;
    Secrets secrets, out;
    if (!ModulesOf(component, &feed, nullptr) || !ReadSecrets(component, &secrets, why)) return out;
    for (auto &[id, value] : secrets) {
        const alc::FeedModule *m = alc::FindModule(feed, id);
        if (m && m->kind == alc::ModuleKind::Secret && !value.empty()) out[id] = std::move(value);
    }
    return out;
}

std::vector<std::wstring> FilledSecrets(const std::wstring &component) {
    std::vector<std::wstring> out;
    for (const auto &[id, value] : FilledSecretValues(component)) out.push_back(id);
    return out;
}

std::string EncodeRequest(const Request &request) {
    Writer w;
    w.Raw(kRequestMagic, 4);
    switch (request.op) {
    case Request::Op::Read:
        w.Byte('R');
        w.Text(request.component);
        break;
    case Request::Op::Write:
        w.Byte('W');
        w.Text(request.component);
        w.Count(request.changes.size());
        for (const Change &c : request.changes) {
            w.Text(c.key);
            w.Byte(c.remove ? 1 : 0);
            if (!c.remove) w.Put(c.value);
        }
        break;
    case Request::Op::List: w.Byte('L'); break;
    case Request::Op::Secret: {
        w.Byte('S');
        w.Text(request.component);
        const Change c = request.changes.empty() ? Change{} : request.changes[0];
        w.Text(c.key);
        w.Byte(c.remove ? 1 : 0);
        if (!c.remove) w.Text(c.value.type() == T::String ? c.value.string() : std::wstring());
        break;
    }
    case Request::Op::Secrets:
        w.Byte('Q');
        w.Text(request.component);
        break;
    }
    return std::move(w.out());
}

bool DecodeRequest(std::string_view bytes, Request *out, std::wstring *why) {
    if (bytes.size() > kMaxMessage) return Refuse(why, L"the request is too large");
    Reader r(bytes);
    char op;
    if (!r.Magic(kRequestMagic) || !r.Byte(&op)) return Refuse(why, r.why());
    Request q;
    if (op == 'L') {
        q.op = Request::Op::List;
    } else if (op == 'R' || op == 'W' || op == 'S' || op == 'Q') {
        q.op = op == 'R' ? Request::Op::Read : op == 'W' ? Request::Op::Write : op == 'S' ? Request::Op::Secret : Request::Op::Secrets;
        if (!r.Text(&q.component, 64)) return Refuse(why, r.why());
        if (!IsComponentId(q.component)) return Refuse(why, L"the request names no component");
        if (op == 'S') {
            Change c;
            char remove;
            std::wstring value;
            if (!r.Text(&c.key, kMaxKey * 4) || !r.Byte(&remove)) return Refuse(why, r.why());
            if (remove != 0 && remove != 1) return Refuse(why, L"a change neither sets nor removes");
            c.remove = remove == 1;
            if (!c.remove) {
                if (!r.Text(&value, alc::kMaxSecret * 4)) return Refuse(why, r.why());
                c.value = Value::String(std::move(value));
            }
            q.changes.push_back(std::move(c));
        }
        if (op == 'W') {
            uint64_t n = 0;
            if (!r.Count(&n, 256)) return Refuse(why, r.why());
            for (uint64_t i = 0; i < n; ++i) {
                Change c;
                char remove;
                if (!r.Text(&c.key, kMaxKey * 4) || !r.Byte(&remove)) return Refuse(why, r.why());
                if (remove != 0 && remove != 1) return Refuse(why, L"a change neither sets nor removes");
                c.remove = remove == 1;
                if (!c.remove && !r.Get(&c.value)) return Refuse(why, r.why());
                q.changes.push_back(std::move(c));
            }
        }
    } else {
        return Refuse(why, L"the request asks for nothing known");
    }
    if (!r.AtEnd()) return Refuse(why, L"the request goes on after its end");
    *out = std::move(q);
    return true;
}

std::string EncodeAnswer(Request::Op op, const Answer &answer) {
    Writer w;
    if (!answer.ok) {
        w.Byte('E');
        w.Text(answer.why.substr(0, 1000));
        return std::move(w.out());
    }
    w.Byte('K');
    if (op == Request::Op::List || op == Request::Op::Secret || op == Request::Op::Secrets) {
        w.Count(answer.components.size());
        for (const std::wstring &c : answer.components) w.Text(c);
    } else {
        w.Put(answer.block.table() ? answer.block : EmptyBlock());
    }
    return std::move(w.out());
}

bool DecodeAnswer(std::string_view bytes, Request::Op op, Answer *out, std::wstring *why) {
    if (bytes.size() > kMaxMessage) return Refuse(why, L"the answer is too large");
    Reader r(bytes);
    char tag;
    if (!r.Byte(&tag)) return Refuse(why, r.why());
    Answer a;
    if (tag == 'E') {
        if (!r.Text(&a.why, 4000)) return Refuse(why, r.why());
    } else if (tag == 'K') {
        a.ok = true;
        if (op == Request::Op::List || op == Request::Op::Secret || op == Request::Op::Secrets) {
            uint64_t n = 0;
            if (!r.Count(&n, 100000)) return Refuse(why, r.why());
            for (uint64_t i = 0; i < n; ++i) {
                std::wstring id;
                if (!r.Text(&id, 64)) return Refuse(why, r.why());
                a.components.push_back(std::move(id));
            }
        } else {
            if (!r.Get(&a.block)) return Refuse(why, r.why());
            if (!a.block.table() || !a.block.table()->list.empty()) return Refuse(why, L"a block is a table of keys");
        }
    } else {
        return Refuse(why, L"the answer is neither yes nor no");
    }
    if (!r.AtEnd()) return Refuse(why, L"the answer goes on after its end");
    *out = std::move(a);
    return true;
}

Answer Serve(const Request &request, bool systemOnly) {
    Answer a;
    switch (request.op) {
    case Request::Op::Read:
        a.ok = ReadStore(request.component, &a.block, &a.why);
        break;
    case Request::Op::Write: {
        Write w;
        w.source = Source::Feed;
        w.block = Block::Store;
        w.changes = request.changes;
        a.ok = Commit(request.component, w, systemOnly, &a.block, &a.why);
        break;
    }
    case Request::Op::Secret: {
        const Change c = request.changes.empty() ? Change{} : request.changes[0];
        a.ok = SetSecret(request.component, c.key, c.value.type() == T::String ? c.value.string() : std::wstring(), c.remove, systemOnly,
                         &a.components, &a.why);
        break;
    }
    case Request::Op::Secrets: {
        std::vector<alc::FeedModule> feed;
        a.ok = ModulesOf(request.component, &feed, &a.why);
        if (a.ok) a.components = FilledSecrets(request.component);
        break;
    }
    case Request::Op::List: {
        a.ok = true;
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileW((ComponentsDir() + L"\\*").c_str(), &fd);
        if (find == INVALID_HANDLE_VALUE) break;
        do {
            const std::wstring id = fd.cFileName;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !IsComponentId(id))
                continue;
            if (GetFileAttributesW(StorePath(id).c_str()) != INVALID_FILE_ATTRIBUTES) a.components.push_back(id);
        } while (FindNextFileW(find, &fd) && a.components.size() < 100000);
        FindClose(find);
        break;
    }
    }
    if (!a.ok) a.block = Value();
    return a;
}

// --- pictures -------------------------------------------------------------------------------

namespace {

std::wstring Hex(uint64_t id) { return Format(L"%016llx", (unsigned long long)id); }

// The id of a kept picture's file name ("<16 hex>.bmp"); false for any other name.
bool IdOfFile(const std::wstring &name, uint64_t *id) {
    if (name.size() != 20 || name.compare(16, 4, L".bmp") != 0) return false;
    uint64_t v = 0;
    for (size_t i = 0; i < 16; ++i) {
        const wchar_t c = name[i];
        const int d = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1;
        if (d < 0) return false;
        v = v << 4 | (uint64_t)d;
    }
    *id = v;
    return true;
}

struct Kept {
    uint64_t id = 0;
    uint64_t pixels = 0;
    double age = 0;  // seconds since it was written
};

std::vector<Kept> KeptPicturesIn(const std::wstring &dir) {
    std::vector<Kept> out;
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    const uint64_t now = (uint64_t)nowFt.dwHighDateTime << 32 | nowFt.dwLowDateTime;
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileExW((dir + L"\\*.bmp").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return out;
    do {
        Kept k;
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || !IdOfFile(fd.cFileName, &k.id)) continue;
        const uint64_t size = (uint64_t)fd.nFileSizeHigh << 32 | fd.nFileSizeLow;
        k.pixels = size > 54 ? (size - 54) / 4 : 0;
        const uint64_t written = (uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32 | fd.ftLastWriteTime.dwLowDateTime;
        k.age = now > written ? (double)(now - written) / 1e7 : 0;
        out.push_back(k);
    } while (FindNextFileW(find, &fd) && out.size() < 4096);
    FindClose(find);
    return out;
}

void Named(const Value &v, std::set<uint64_t> *ids, int depth) {
    if (depth > kMaxDepth + 1) return;
    switch (v.type()) {
        case Value::Type::String: {
            std::wstring name;
            const std::wstring &s = v.string();
            if (s.size() == 24 && alc::IsDataPicture(s, &name) && name == L"picture") ids->insert(_wcstoui64(s.c_str() + 8, nullptr, 16));
            break;
        }
        case Value::Type::Table:
            for (const Value &item : v.table()->list) Named(item, ids, depth + 1);
            for (const auto &[key, item] : v.table()->fields) Named(item, ids, depth + 1);
            break;
        default: break;
    }
}

}  // namespace

std::wstring PicturesDir(const std::wstring &component) { return ComponentDir(component) + L"\\pictures"; }
std::wstring PicturePath(const std::wstring &component, uint64_t id) { return PicturesDir(component) + L"\\" + Hex(id) + L".bmp"; }

bool ReadPictureFile(const uint8_t *bytes, size_t size, data::Picture *out, std::wstring *why) {
    if (!bytes || size > kMaxPictureFileBytes) return Refuse(why, L"the picture is too large");
    int w = 0, h = 0;
    if (!bitmap::ReadSize(bytes, size, size, &w, &h)) return Refuse(why, L"the picture is not a canonical bitmap of its size");
    if (w < 1 || h < 1 || w > alc::kMaxPictureSide || h > alc::kMaxPictureSide) return Refuse(why, L"the picture is too large");
    const uint8_t *pixels = bytes + bitmap::kHeaderBytes;
    const size_t count = (size_t)w * h * 4;
    for (size_t at = 0; at < count; at += 4)
        if (pixels[at] > pixels[at + 3] || pixels[at + 1] > pixels[at + 3] || pixels[at + 2] > pixels[at + 3])
            return Refuse(why, L"the picture's colours are not premultiplied");
    if (out) {
        out->width = w;
        out->height = h;
        out->bgra = std::make_shared<const std::vector<uint8_t>>(pixels, pixels + count);
        out->id = data::PictureId(w, h, pixels, count);
    }
    return true;
}

void PicturesIn(const Value &block, std::set<uint64_t> *ids) { Named(block, ids, 0); }

void CollectPicturesIn(const std::wstring &dir, const Value &store, const Value &priv, double grace) {
    std::set<uint64_t> named;
    PicturesIn(store, &named);
    PicturesIn(priv, &named);
    for (const Kept &k : KeptPicturesIn(dir))
        if (!named.count(k.id) && k.age >= grace) DeleteFileW((dir + L"\\" + Hex(k.id) + L".bmp").c_str());
}

void CollectPictures(const std::wstring &component, const Value &store, const Value &priv, double grace) {
    CollectPicturesIn(PicturesDir(component), store, priv, grace);
}

void PicturesKeptIn(const std::wstring &dir, size_t *count, uint64_t *pixels) {
    const std::vector<Kept> kept = KeptPicturesIn(dir);
    if (count) *count = kept.size();
    if (pixels) {
        *pixels = 0;
        for (const Kept &k : kept) *pixels += k.pixels;
    }
}

namespace {

// KeepPicture's work for the folder `dir`: `collect` lets go of what nothing names when the limits are
// reached.
bool KeepInto(const std::wstring &dir, const std::string &bytes, uint64_t id, bool systemOnly, const std::function<void()> &collect,
              std::wstring *why) {
    data::Picture p;
    if (!ReadPictureFile((const uint8_t *)bytes.data(), bytes.size(), &p, why)) return false;
    if (p.id != id) return Refuse(why, L"the picture is not the one it says it is");
    std::vector<Kept> kept = KeptPicturesIn(dir);
    if (std::any_of(kept.begin(), kept.end(), [&](const Kept &k) { return k.id == id; })) return true;
    auto over = [&](const std::vector<Kept> &list) {
        uint64_t pixels = (uint64_t)p.width * p.height;
        for (const Kept &k : list) pixels += k.pixels;
        return list.size() + 1 > kMaxPictures || pixels > kMaxPicturePixels;
    };
    if (over(kept)) {
        // Those nothing names any more go first.
        collect();
        if (over(KeptPicturesIn(dir)))
            return Refuse(why, Format(L"a component keeps at most %zu pictures, %llu pixels in all", kMaxPictures, (unsigned long long)kMaxPicturePixels));
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring file = dir + L"\\" + Hex(id) + L".bmp";
    DWORD e = ERROR_SUCCESS;
    if (systemOnly) {
        e = secure::WriteBytes(file, bytes.data(), bytes.size(), kFileSddl);
    } else {
        HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wrote = 0;
        if (h == INVALID_HANDLE_VALUE || !WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) || wrote != bytes.size()) e = GetLastError();
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    if (e != ERROR_SUCCESS) return Refuse(why, Format(L"the picture could not be kept (%lu)", e));
    return true;
}

}  // namespace

bool KeepPicture(const std::wstring &component, const std::string &bytes, uint64_t id, bool systemOnly, std::wstring *why) {
    if (const DWORD made = MakeDataFolder(component, systemOnly); made != ERROR_SUCCESS)
        return Refuse(why, Format(L"the picture could not be kept (%lu)", made));
    return KeepInto(PicturesDir(component), bytes, id, systemOnly, [&] {
        Value store, priv;
        ReadBlock(StorePath(component), &store);
        ReadBlock(PrivatePath(component), &priv);
        CollectPictures(component, store, priv);
    }, why);
}

bool KeepPictureIn(const std::wstring &dir, const std::string &bytes, uint64_t id, const Value &store, const Value &priv, std::wstring *why) {
    return KeepInto(dir, bytes, id, false, [&] { CollectPicturesIn(dir, store, priv); }, why);
}

bool LoadPictureFrom(const std::wstring &dir, uint64_t id, data::Picture *out, std::wstring *why) {
    std::vector<uint8_t> bytes;
    if (!secure::ReadFileBytes(dir + L"\\" + Hex(id) + L".bmp", &bytes, kMaxPictureFileBytes)) return Refuse(why, L"the picture cannot be read");
    if (!ReadPictureFile(bytes.data(), bytes.size(), out, why)) return false;
    if (out->id != id) return Refuse(why, L"the picture is not the one its name says");
    return true;
}

bool LoadPicture(const std::wstring &component, uint64_t id, data::Picture *out, std::wstring *why) {
    const std::wstring file = PicturePath(component, id);
    std::wstring trust;
    if (!secure::IsTrusted(file, &trust)) return Refuse(why, L"the picture is not administrators' alone: " + trust);
    std::vector<uint8_t> bytes;
    if (!secure::ReadFileBytes(file, &bytes, kMaxPictureFileBytes)) return Refuse(why, L"the picture cannot be read");
    if (!ReadPictureFile(bytes.data(), bytes.size(), out, why)) return false;
    if (out->id != id) return Refuse(why, L"the picture is not the one its name says");
    return true;
}

}  // namespace animelogon::componentdata
