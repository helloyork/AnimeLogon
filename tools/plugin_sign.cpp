// Signs plugins as AnimeLogon's maintainer (common/include/animelogon/plugin.h Vouched): makes the key,
// and adds a plugin.sig to an .alplugin. Not installed, and not part of any release: only the maintainer
// runs it, on their own computer.
//
//   plugin_sign new-key <key file>
//       Makes an ECDSA P-256 key and writes it to <key file>, which must not exist yet: the public half
//       as it is, the private half encrypted with a password typed twice. Prints the public half, as
//       plugin.h's Maintainer() lists it.
//   plugin_sign public <key file>
//       Prints the public half again. Asks for no password.
//   plugin_sign sign <in.alplugin> <out.alplugin> <key file>
//       Checks <in> as AnimeLogon checks a plugin it installs, asks for the password, signs its
//       plugin.xml and writes the same plugin with that plugin.sig to <out> (any plugin.sig <in> had is
//       replaced), then checks <out> against the key.
//
// The password is read from the console, with what is typed not shown, and from nowhere else: no
// argument, environment variable or pipe carries it, so that it is typed by a person each time.
//
// The key file: "AnimeLogon plugin key 1\n" (24 bytes), the iterations (4 bytes, little-endian), a
// salt (16), the public key's x and y (32 each), a nonce (12), the private key's d encrypted with
// AES-256-GCM (32) and its tag (16). The AES key is PBKDF2-HMAC-SHA256 of the password and the salt;
// everything before the nonce is authenticated with it, so neither the public half nor the
// iterations can be changed unnoticed.
#include <windows.h>
#include <bcrypt.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "animelogon/package.h"
#include "animelogon/plugin.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

using namespace animelogon;

namespace {

constexpr char kMagic[] = "AnimeLogon plugin key 1\n";
constexpr size_t kMagicBytes = sizeof(kMagic) - 1;  // 24
constexpr uint32_t kIterations = 2000000;
constexpr size_t kSaltBytes = 16, kNonceBytes = 12, kTagBytes = 16;
constexpr size_t kHeaderBytes = kMagicBytes + 4 + kSaltBytes + 64;  // what the tag also covers
constexpr size_t kFileBytes = kHeaderBytes + kNonceBytes + 32 + kTagBytes;
constexpr size_t kMinPassword = 12;

int Fail(const wchar_t *what) {
    fwprintf(stderr, L"plugin_sign: %s\n", what);
    return 1;
}
int Fail(const std::wstring &what) { return Fail(what.c_str()); }

// Holds secret bytes and wipes them when it goes.
struct Secret {
    std::vector<uint8_t> b;
    explicit Secret(size_t n = 0) : b(n) {}
    ~Secret() {
        if (!b.empty()) SecureZeroMemory(b.data(), b.size());
    }
    Secret(const Secret &) = delete;
    Secret &operator=(const Secret &) = delete;
};

struct Alg {
    BCRYPT_ALG_HANDLE h = nullptr;
    Alg(const wchar_t *id, ULONG flags = 0) {
        if (BCryptOpenAlgorithmProvider(&h, id, nullptr, flags) != 0) h = nullptr;
    }
    ~Alg() {
        if (h) BCryptCloseAlgorithmProvider(h, 0);
    }
};

struct KeyHandle {
    BCRYPT_KEY_HANDLE h = nullptr;
    ~KeyHandle() {
        if (h) BCryptDestroyKey(h);
    }
};

// A password from the console, with echo off. False when the input is not a console.
bool AskPassword(const wchar_t *prompt, Secret *out) {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (in == INVALID_HANDLE_VALUE || !GetConsoleMode(in, &mode)) return false;
    fwprintf(stderr, L"%s", prompt);
    fflush(stderr);
    SetConsoleMode(in, (mode & ~ENABLE_ECHO_INPUT) | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
    wchar_t buffer[256];
    DWORD got = 0;
    const BOOL read = ReadConsoleW(in, buffer, ARRAYSIZE(buffer) - 1, &got, nullptr);
    SetConsoleMode(in, mode);
    fwprintf(stderr, L"\n");
    if (!read) return false;
    while (got && (buffer[got - 1] == L'\r' || buffer[got - 1] == L'\n')) --got;
    const std::string utf8 = ToUtf8(std::wstring_view(buffer, got));
    SecureZeroMemory(buffer, sizeof(buffer));
    out->b.assign(utf8.begin(), utf8.end());
    SecureZeroMemory((void *)utf8.data(), utf8.size());
    return true;
}

bool Random(uint8_t *p, size_t n) { return BCryptGenRandom(nullptr, p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0; }

bool DeriveKey(const Secret &password, const uint8_t *salt, uint32_t iterations, Secret *key) {
    Alg hmac(BCRYPT_SHA256_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    key->b.assign(32, 0);
    return hmac.h && BCryptDeriveKeyPBKDF2(hmac.h, (PUCHAR)password.b.data(), (ULONG)password.b.size(), (PUCHAR)salt, (ULONG)kSaltBytes,
                                           iterations, key->b.data(), 32, 0) == 0;
}

// AES-256-GCM over `in` into `out`, with `aad` authenticated; `tag` written (encrypt) or checked (decrypt).
bool Gcm(bool encrypt, const Secret &key, const uint8_t *nonce, const uint8_t *aad, size_t aadBytes, const uint8_t *in, uint8_t *out,
         size_t n, uint8_t *tag) {
    Alg aes(BCRYPT_AES_ALGORITHM);
    if (!aes.h || BCryptSetProperty(aes.h, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof(BCRYPT_CHAIN_MODE_GCM), 0) != 0) return false;
    KeyHandle k;
    if (BCryptGenerateSymmetricKey(aes.h, &k.h, nullptr, 0, (PUCHAR)key.b.data(), 32, 0) != 0) return false;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = (PUCHAR)nonce;
    info.cbNonce = (ULONG)kNonceBytes;
    info.pbAuthData = (PUCHAR)aad;
    info.cbAuthData = (ULONG)aadBytes;
    info.pbTag = tag;
    info.cbTag = (ULONG)kTagBytes;
    ULONG done = 0;
    const NTSTATUS s = encrypt ? BCryptEncrypt(k.h, (PUCHAR)in, (ULONG)n, &info, nullptr, 0, out, (ULONG)n, &done, 0)
                               : BCryptDecrypt(k.h, (PUCHAR)in, (ULONG)n, &info, nullptr, 0, out, (ULONG)n, &done, 0);
    return s == 0 && done == n;
}

std::wstring Hex(const uint8_t *p, size_t n) {
    std::wstring s;
    for (size_t i = 0; i < n; ++i) s += Format(L"%02x", p[i]);
    return s;
}

void PrintPublic(const uint8_t *xy) {
    const std::wstring fingerprint = Sha256Of(xy, 64);
    wprintf(L"public key, SHA-256 of x then y: %s\n", fingerprint.c_str());
    wprintf(L"as plugin.h's Maintainer() lists it:\n");
    for (int half = 0; half < 2; ++half) {
        wprintf(L"    {");
        for (int i = 0; i < 32; ++i) wprintf(L"%s0x%02x", i == 0 ? L"" : i == 16 ? L",\n     " : L", ", xy[half * 32 + i]);
        wprintf(L"}%s\n", half == 0 ? L"," : L"");
    }
}

bool ReadAll(const std::wstring &path, std::vector<uint8_t> *out, size_t max) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out->assign(std::istreambuf_iterator<char>(f), {});
    return out->size() <= max;
}

bool WriteNew(const std::wstring &path, const std::vector<uint8_t> &bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
    CloseHandle(h);
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

int NewKey(const std::wstring &path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return Fail(path + L" exists already; a key is never overwritten");
    Secret password, again;
    if (!AskPassword(L"password for the new key: ", &password)) return Fail(L"the password is read from a console only");
    if (password.b.size() < kMinPassword) return Fail(Format(L"the password needs at least %zu characters", kMinPassword));
    if (!AskPassword(L"the same password again: ", &again)) return Fail(L"the password is read from a console only");
    if (again.b != password.b) return Fail(L"the two passwords differ; nothing written");

    Alg ecdsa(BCRYPT_ECDSA_P256_ALGORITHM);
    KeyHandle k;
    if (!ecdsa.h || BCryptGenerateKeyPair(ecdsa.h, &k.h, 256, 0) != 0 || BCryptFinalizeKeyPair(k.h, 0) != 0)
        return Fail(L"no key could be made");
    Secret blob(sizeof(BCRYPT_ECCKEY_BLOB) + 96);
    ULONG n = 0;
    if (BCryptExportKey(k.h, nullptr, BCRYPT_ECCPRIVATE_BLOB, blob.b.data(), (ULONG)blob.b.size(), &n, 0) != 0 || n != blob.b.size())
        return Fail(L"the key could not be exported");
    const uint8_t *xy = blob.b.data() + sizeof(BCRYPT_ECCKEY_BLOB), *d = xy + 64;

    std::vector<uint8_t> file(kFileBytes);
    uint8_t *p = file.data();
    memcpy(p, kMagic, kMagicBytes);
    memcpy(p + kMagicBytes, &kIterations, 4);
    uint8_t *salt = p + kMagicBytes + 4, *pub = salt + kSaltBytes, *nonce = p + kHeaderBytes, *sealed = nonce + kNonceBytes,
            *tag = sealed + 32;
    memcpy(pub, xy, 64);
    Secret aesKey;
    if (!Random(salt, kSaltBytes) || !Random(nonce, kNonceBytes)) return Fail(L"no random bytes");
    fwprintf(stderr, L"deriving the key from the password...\n");
    if (!DeriveKey(password, salt, kIterations, &aesKey)) return Fail(L"the password could not be turned into a key");
    if (!Gcm(true, aesKey, nonce, p, kHeaderBytes, d, sealed, 32, tag)) return Fail(L"the key could not be encrypted");
    if (!WriteNew(path, file)) return Fail(L"cannot write " + path);
    wprintf(L"wrote %s\n", path.c_str());
    PrintPublic(pub);
    return 0;
}

// The key file's public half, checked to be one.
bool ReadKeyFile(const std::wstring &path, std::vector<uint8_t> *file, std::wstring *why) {
    if (!ReadAll(path, file, kFileBytes) || file->size() != kFileBytes || memcmp(file->data(), kMagic, kMagicBytes) != 0)
        return *why = path + L" is not a plugin key file", false;
    return true;
}

int Public(const std::wstring &path) {
    std::vector<uint8_t> file;
    std::wstring why;
    if (!ReadKeyFile(path, &file, &why)) return Fail(why);
    PrintPublic(file.data() + kMagicBytes + 4 + kSaltBytes);
    return 0;
}

int Sign(const std::wstring &in, const std::wstring &out, const std::wstring &keyPath) {
    std::vector<uint8_t> file;
    std::wstring why;
    if (!ReadKeyFile(keyPath, &file, &why)) return Fail(why);
    if (GetFileAttributesW(out.c_str()) != INVALID_FILE_ATTRIBUTES) return Fail(out + L" exists already");
    const uint8_t *p = file.data(), *salt = p + kMagicBytes + 4, *pub = salt + kSaltBytes, *nonce = p + kHeaderBytes,
                  *sealed = nonce + kNonceBytes;
    uint32_t iterations = 0;
    memcpy(&iterations, p + kMagicBytes, 4);
    if (iterations < 100000) return Fail(keyPath + L" asks for too few iterations");
    plugin::Key key;
    memcpy(key.x, pub, 32);
    memcpy(key.y, pub + 32, 32);

    // The plugin, checked as an AnimeLogon that installs it checks it, before anything is signed.
    plugin::Checked c;
    if (!plugin::CheckArchive(in, &c, &why, plugin::Trust{})) return Fail(in + L" " + why);
    std::vector<package::Item> items;
    items.push_back({"plugin.xml", L"", c.xml});
    for (const package::Entry &e : c.reader->Entries()) {
        if (e.kind != package::Kind::PluginFile) continue;
        std::vector<uint8_t> bytes;
        if (!c.reader->Read(e, package::kMaxPluginFileBytes, &bytes, &why)) return Fail(FromUtf8(e.name) + L" " + why);
        items.push_back({e.name, L"", std::move(bytes)});
    }

    Secret password, aesKey;
    if (!AskPassword(L"password for the key: ", &password)) return Fail(L"the password is read from a console only");
    fwprintf(stderr, L"deriving the key from the password...\n");
    if (!DeriveKey(password, salt, iterations, &aesKey)) return Fail(L"the password could not be turned into a key");
    uint8_t tag[kTagBytes];
    memcpy(tag, sealed + 32, kTagBytes);
    Secret blob(sizeof(BCRYPT_ECCKEY_BLOB) + 96);
    auto *header = reinterpret_cast<BCRYPT_ECCKEY_BLOB *>(blob.b.data());
    header->dwMagic = BCRYPT_ECDSA_PRIVATE_P256_MAGIC;
    header->cbKey = 32;
    memcpy(blob.b.data() + sizeof(BCRYPT_ECCKEY_BLOB), pub, 64);
    if (!Gcm(false, aesKey, nonce, p, kHeaderBytes, sealed, blob.b.data() + sizeof(BCRYPT_ECCKEY_BLOB) + 64, 32, tag))
        return Fail(L"the password is not this key's");

    Alg ecdsa(BCRYPT_ECDSA_P256_ALGORITHM), sha(BCRYPT_SHA256_ALGORITHM);
    KeyHandle k;
    if (!ecdsa.h || BCryptImportKeyPair(ecdsa.h, nullptr, BCRYPT_ECCPRIVATE_BLOB, &k.h, blob.b.data(), (ULONG)blob.b.size(), 0) != 0)
        return Fail(L"the key does not load");
    uint8_t digest[32];
    if (!sha.h || BCryptHash(sha.h, nullptr, 0, c.xml.data(), (ULONG)c.xml.size(), digest, sizeof(digest)) != 0)
        return Fail(L"plugin.xml could not be hashed");
    std::vector<uint8_t> signature(64);
    ULONG n = 0;
    if (BCryptSignHash(k.h, nullptr, digest, sizeof(digest), signature.data(), 64, &n, 0) != 0 || n != 64)
        return Fail(L"plugin.xml could not be signed");
    if (!plugin::Signs(key, c.xml.data(), c.xml.size(), signature.data(), signature.size()))
        return Fail(L"the signature made does not check against the key's public half");

    items.insert(items.begin() + 1, package::Item{"plugin.sig", L"", signature});
    std::vector<uint8_t> archive;
    if (!package::WritePluginToMemory(items, &archive, &why)) return Fail(L"cannot pack: " + why);
    if (!WriteNew(out, archive)) return Fail(L"cannot write " + out);
    // Read back as AnimeLogon would, trusting this key alone.
    plugin::Checked back;
    plugin::Trust trust;
    trust.keys.push_back(key);
    if (!plugin::CheckArchive(out, &back, &why, trust) || !back.vouched || back.sha256 != c.sha256) {
        back.reader.reset();
        DeleteFileW(out.c_str());
        return Fail(L"the signed plugin did not check out; nothing kept");
    }
    wprintf(L"signed %s %s\n  plugin.xml %s\n  key        %s\n  wrote      %s\n", c.manifest.id.c_str(), c.manifest.version.c_str(),
            c.sha256.c_str(), Sha256Of(pub, 64).c_str(), out.c_str());
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    const std::wstring verb = argc > 1 ? argv[1] : L"";
    if (verb == L"new-key" && argc == 3) return NewKey(argv[2]);
    if (verb == L"public" && argc == 3) return Public(argv[2]);
    if (verb == L"sign" && argc == 5) return Sign(argv[2], argv[3], argv[4]);
    fwprintf(stderr,
             L"usage: plugin_sign new-key <key file>\n"
             L"       plugin_sign public <key file>\n"
             L"       plugin_sign sign <in.alplugin> <out.alplugin> <key file>\n");
    return 2;
}
