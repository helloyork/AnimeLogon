#include "animelogon/package.h"

#include <algorithm>
#include <cstring>

#include "animelogon/alc.h"
#include "animelogon/files.h"
#include "animelogon/image.h"
#include "animelogon/manifest.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/scenegraph.h"
#include "animelogon/websettings.h"

namespace animelogon::package {

static_assert(kMaxPictureBytes == image::kMaxSourceBytes, "a packed picture must be one the importer accepts");
static_assert(scenegraph::kMaxBundleBytes == kMaxArchiveBytes, "whatever a scene's archive holds can be handed to the renderer");
static_assert(kMaxXmlBytes == theme::kMaxBytes, "a packed theme.xml must be one the parser accepts");
static_assert(kMaxLayers == theme::kMaxLayers, "a package carries as many shapes as a theme has layers");
static_assert(kMaxGreetingSounds == kGreetingSoundsMax, "a package carries as many greeting sounds as a greeting plays from");

namespace {

constexpr uint32_t kLocalSig = 0x04034b50;
constexpr uint32_t kCentralSig = 0x02014b50;
constexpr uint32_t kEndSig = 0x06054b50;
constexpr uint32_t kZip64LocatorSig = 0x07064b50;
constexpr uint32_t kDescriptorSig = 0x08074b50;
constexpr size_t kLocalBytes = 30;
constexpr size_t kCentralBytes = 46;
constexpr size_t kEndBytes = 22;
constexpr size_t kZip64LocatorBytes = 20;
// 256 bytes for each of as many entries as any package has (kMaxSceneEntries): its header, its
// whitelisted name, and room for the extra fields zip tools add.
constexpr uint32_t kMaxCentralDirectory = 1024 * 1024;

constexpr uint16_t kFlagEncrypted = 0x0001;
constexpr uint16_t kFlagDescriptor = 0x0008;
constexpr uint16_t kFlagStrongEncryption = 0x0040;
constexpr uint16_t kFlagUtf8 = 0x0800;
constexpr uint16_t kFlagMaskedHeaders = 0x2000;
constexpr uint16_t kZip64ExtraId = 0x0001;

// What the writer puts in every entry: nothing that depends on the machine or the time.
constexpr uint16_t kVersionMadeBy = 20;  // 2.0, MS-DOS attributes (all zero)
constexpr uint16_t kVersionNeeded = 10;  // 1.0 is enough for stored entries
constexpr uint16_t kDosTime = 0;         // 00:00:00
constexpr uint16_t kDosDate = (1 << 5) | 1;  // 1980-01-01, the first day DOS dates can say

constexpr size_t kChunk = 1 << 20;

uint16_t U16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t U32(const uint8_t *p) { return (uint32_t)U16(p) | ((uint32_t)U16(p + 2) << 16); }

void Put16(std::vector<uint8_t> &out, uint32_t v) {
    out.push_back((uint8_t)v);
    out.push_back((uint8_t)(v >> 8));
}

void Put32(std::vector<uint8_t> &out, uint32_t v) {
    Put16(out, v & 0xFFFF);
    Put16(out, v >> 16);
}

// Slicing by eight: eight bytes per step through eight tables, several times faster than a
// byte at a time, which matters when a whole archive of up to 1 GiB is checked.
struct CrcTables {
    uint32_t t[8][256];
    CrcTables() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
            t[0][i] = c;
        }
        for (uint32_t i = 0; i < 256; ++i)
            for (int s = 1; s < 8; ++s) t[s][i] = (t[s - 1][i] >> 8) ^ t[0][t[s - 1][i] & 0xFF];
    }
};

const CrcTables &Tables() {
    static const CrcTables tables;
    return tables;
}

// For the log: the name as the archive spells it, printable ASCII only, not too long.
std::wstring Shown(std::string_view name) {
    std::wstring out = L"entry \"";
    for (char c : name.substr(0, 80)) {
        const unsigned char u = (unsigned char)c;
        out += (u >= 32 && u < 127) ? (wchar_t)u : L'?';
    }
    return out + (name.size() > 80 ? L"...\"" : L"\"");
}

bool SameNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
    for (size_t i = 0; i < a.size(); ++i)
        if (fold(a[i]) != fold(b[i])) return false;
    return true;
}

// What is wrong with a name in itself, before the list of allowed names is consulted.
// The list alone would refuse all of these; saying which makes the log useful.
const wchar_t *NameProblem(std::string_view name) {
    if (name.empty()) return L" has no name";
    for (char c : name)
        if ((unsigned char)c < 32 || c == 127) return L" has a control character in its name";
    if (name.find('\\') != std::string_view::npos) return L" uses a backslash";
    if (name.front() == '/' || (name.size() >= 2 && name[1] == ':')) return L" is an absolute path";
    for (size_t start = 0;;) {
        const size_t end = name.find('/', start);
        const std::string_view part = name.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (part == "..") return L" climbs out of the archive with \"..\"";
        // Windows 10 opens the device for a file so named (con, nul.png): refused here, by name,
        // rather than as a file that cannot be written once unpacking has begun.
        if (alc::IsDeviceName(std::wstring(part.begin(), part.end())))
            return L" has a name Windows keeps for a device (con, prn, aux, nul, com1 to com9, lpt1 to lpt9), which no file may have";
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    if (name.back() == '/') return L" is a directory";
    return nullptr;
}

// Extra fields are a run of (id, size, data). Refuses a malformed run and zip64's field.
const wchar_t *ExtraProblem(const uint8_t *p, size_t n) {
    for (size_t at = 0; at < n;) {
        if (n - at < 4 || n - at - 4 < U16(p + at + 2)) return L" has a malformed extra field";
        if (U16(p + at) == kZip64ExtraId) return L" uses zip64";
        at += 4 + U16(p + at + 2);
    }
    return nullptr;
}

// External attributes: MS-DOS attributes in the low half, and a Unix mode in the high half
// when the writer filled one in.
const wchar_t *AttributeProblem(uint32_t external) {
    if (external & FILE_ATTRIBUTE_DIRECTORY) return L" is marked as a directory";
    if (external & FILE_ATTRIBUTE_REPARSE_POINT) return L" is marked as a link";
    const uint32_t type = (external >> 16) & 0xF000;
    if (type == 0xA000) return L" is marked as a link";
    if (type == 0x4000) return L" is marked as a directory";
    if (type != 0 && type != 0x8000) return L" is not marked as a plain file";
    return nullptr;
}

std::string_view ExtensionOf(std::string_view name) {
    const size_t dot = name.rfind('.');
    return dot == std::string_view::npos ? std::string_view() : name.substr(dot + 1);
}

uint64_t CapFor(Kind kind, std::string_view extension) {
    switch (kind) {
    case Kind::Theme: return kMaxXmlBytes;
    case Kind::Component: return extension == "alcomp" ? kMaxPackedComponentBytes : kMaxXmlBytes;
    case Kind::Scene: return scenegraph::kMaxTextBytes;
    case Kind::Preview: return kMaxPreviewBytes;
    case Kind::Wallpaper: return extension == "mp4" || extension == "alweb" || extension == "alscene" ? kMaxArchiveBytes : kMaxPictureBytes;
    case Kind::Music: return kMaxMusicBytes;
    case Kind::Greeting: return kMaxGreetingBytes;
    case Kind::Layer: return kMaxLayerBytes;
    case Kind::Font: return files::kMaxFontBytes;
    case Kind::Picture: return kMaxPictureBytes;
    case Kind::Alc: return alc::kMaxBytes;
    case Kind::Part: return extension == "lua" ? kMaxLuaBytes : extension == "alc" ? alc::kMaxBytes : kMaxPartBytes;
    case Kind::Manifest: return manifest::kMaxBytes;
    case Kind::Asset:
        if (extension == "hlsl") return scenegraph::kMaxShaderBytes;
        if (extension == "json") return scenegraph::kMaxLottieBytes;
        if (extension == "tex") return scenegraph::kMaxTextureBytes;
        if (extension == "rig") return rig::kMaxBytes;
        if (extension == "wav" || extension == "mp3" || extension == "m4a" || extension == "flac") return scenegraph::kMaxSoundBytes;
        return extension == "mp4" || extension == "mov" || extension == "mkv" || extension == "webm" ? kMaxArchiveBytes : scenegraph::kMaxPictureBytes;
    case Kind::PluginManifest: return kMaxPluginManifestBytes;
    case Kind::PluginSignature: return kPluginSignatureBytes;
    case Kind::PluginFile: return kMaxPluginFileBytes;
    case Kind::WebPak: return kMaxArchiveBytes;
    case Kind::WebSettings: return websettings::kMaxBytes;
    }
    return 0;
}

int Rank(Kind kind) {
    switch (kind) {
    case Kind::Theme: return 0;
    case Kind::Wallpaper: return 1;
    case Kind::Component: return 2;
    case Kind::Preview: return 3;
    case Kind::Music: return 4;
    case Kind::Font: return 5;
    case Kind::Picture: return 6;
    case Kind::Greeting: return 7;
    case Kind::Layer: return 8;
    case Kind::Scene: return 0;
    case Kind::Asset: return 1;
    case Kind::Alc: return 0;
    case Kind::Manifest: return 0;
    case Kind::Part: return 1;
    case Kind::PluginManifest: return 0;
    case Kind::PluginSignature: return 1;
    case Kind::PluginFile: return 2;
    case Kind::WebPak: return 0;
    case Kind::WebSettings: return 1;
    }
    return 4;
}

// A name in a plugin archive: plugin.xml, plugin.sig, or one of the files plugin.xml lists, which
// the plugin's own reader matches against that list. Printable ASCII without spaces, so a name
// widens to the same path on every machine.
bool ClassifyPlugin(std::string_view name, Kind *kind) {
    if (name.empty() || name.size() > 64) return false;
    for (char c : name)
        if ((unsigned char)c <= 32 || (unsigned char)c > 126) return false;
    *kind = name == "plugin.xml" ? Kind::PluginManifest : name == "plugin.sig" ? Kind::PluginSignature : Kind::PluginFile;
    return true;
}

// Checks one name as a path in itself and against everything before it, which every archive asks of
// its names.
bool AdmitPath(std::string_view name, const std::vector<std::string> &earlier, std::wstring *why) {
    if (const wchar_t *p = NameProblem(name)) {
        *why = Shown(name) + p;
        return false;
    }
    for (const std::string &e : earlier) {
        if (SameNoCase(e, name)) {
            *why = Shown(name) + L" is a duplicate of " + Shown(e);
            return false;
        }
    }
    return true;
}

// Checks one name as AdmitPath does, then against the list; both the reader and the writer go
// through here. `plugin` reads it by the plugin archive's rules instead.
bool Admit(std::string_view name, const std::vector<std::string> &earlier, Kind *kind, std::wstring *why,
           bool plugin = false) {
    if (!AdmitPath(name, earlier, why)) return false;
    if (plugin ? !ClassifyPlugin(name, kind) : !Classify(name, kind)) {
        *why = Shown(name) + (plugin ? L" is not a name a plugin package may use" : L" is not a file a theme package may hold");
        return false;
    }
    return true;
}

bool CountsFit(const std::vector<Kind> &kinds, std::wstring *why, bool plugin = false) {
    if (plugin) {
        const auto count = [&](Kind k) { return (size_t)std::count(kinds.begin(), kinds.end(), k); };
        if (kinds.size() > kMaxPluginEntries) *why = Format(L"has %zu entries, more than %zu", kinds.size(), kMaxPluginEntries);
        else if (count(Kind::PluginManifest) != 1) *why = L"has no plugin.xml";
        else if (count(Kind::PluginSignature) > 1) *why = L"has more than one plugin.sig";
        else return true;
        return false;
    }
    size_t themes = 0, wallpapers = 0, components = 0, scenes = 0, assets = 0, music = 0, alcs = 0, parts = 0, fonts = 0, manifests = 0,
           pictures = 0, greetings = 0, layers = 0;
    for (Kind k : kinds) {
        layers += k == Kind::Layer;
        pictures += k == Kind::Picture;
        greetings += k == Kind::Greeting;
        alcs += k == Kind::Alc;
        manifests += k == Kind::Manifest;
        parts += k == Kind::Part;
        themes += k == Kind::Theme;
        wallpapers += k == Kind::Wallpaper;
        components += k == Kind::Component;
        scenes += k == Kind::Scene;
        assets += k == Kind::Asset;
        music += k == Kind::Music;
        fonts += k == Kind::Font;
    }
    const size_t webPaks = (size_t)std::count(kinds.begin(), kinds.end(), Kind::WebPak);
    const size_t webSettings = (size_t)std::count(kinds.begin(), kinds.end(), Kind::WebSettings);
    if (webPaks || webSettings) {
        if (webPaks == 1 && webSettings == 1 && kinds.size() == 2) return true;
        *why = L"a web wallpaper archive holds only web.pak and settings.xml";
        return false;
    }
    if (alcs || parts || manifests) {
        const size_t previews = (size_t)std::count(kinds.begin(), kinds.end(), Kind::Preview);
        if (alcs == 1 && previews <= 1 && manifests <= 1 && alcs + parts + previews + manifests == kinds.size() &&
            kinds.size() <= kMaxComponentEntries)
            return true;
        *why = alcs != 1 ? L"component files require one component.alc"
               : kinds.size() > kMaxComponentEntries ? Format(L"has %zu entries, more than %zu", kinds.size(), kMaxComponentEntries)
                                                     : L"a component archive holds only component.alc, the .alc files it imports, assets/, lib/, "
                                                       L"manifest.json and preview.png";
        return false;
    }
    if (scenes == 1 && themes == 0 && components == 0 && fonts == 0 && pictures == 0 && layers == 0) return true;
    if (kinds.size() > kMaxEntries) { *why = Format(L"has %zu entries, more than %zu",kinds.size(),kMaxEntries); return false; }
    if (scenes || assets) *why = L"scene assets require a standalone scene.xml archive";
    else if (themes != 1) *why = L"has no theme.xml";
    else if (wallpapers > 1) *why = L"has more than one wallpaper";
    else if (music > kMaxMusicTracks) *why = Format(L"has %zu music files, more than %zu", music, kMaxMusicTracks);
    else if (components > kMaxComponents) *why = Format(L"has %zu components, more than %zu", components, kMaxComponents);
    else if (fonts > kMaxFonts) *why = Format(L"has %zu font files, more than %zu", fonts, kMaxFonts);
    else if (pictures > kMaxPictures) *why = Format(L"has %zu pictures, more than %zu", pictures, kMaxPictures);
    else if (greetings > kMaxGreetingSounds) *why = Format(L"has %zu greeting sounds, more than %zu", greetings, kMaxGreetingSounds);
    else if (layers > kMaxLayers) *why = Format(L"has %zu layers, more than %zu", layers, kMaxLayers);
    else return true;
    return false;
}

Entry Describe(std::string_view name, Kind kind) {
    Entry e;
    e.name = name;
    e.kind = kind;
    e.extension = ExtensionOf(name);
    if (kind == Kind::Component) e.component = name.substr(11, name.rfind('.') - 11);  // components/<name>.xml or .alcomp
    return e;
}

std::vector<uint8_t> LocalHeader(const std::string &name, uint32_t crc, uint32_t size) {
    std::vector<uint8_t> h;
    Put32(h, kLocalSig);
    Put16(h, kVersionNeeded);
    Put16(h, 0);  // flags
    Put16(h, 0);  // method: stored
    Put16(h, kDosTime);
    Put16(h, kDosDate);
    Put32(h, crc);
    Put32(h, size);  // compressed
    Put32(h, size);  // uncompressed
    Put16(h, (uint32_t)name.size());
    Put16(h, 0);  // extra field
    h.insert(h.end(), name.begin(), name.end());
    return h;
}

void CentralHeader(std::vector<uint8_t> &h, const std::string &name, uint32_t crc, uint32_t size, uint32_t offset) {
    Put32(h, kCentralSig);
    Put16(h, kVersionMadeBy);
    Put16(h, kVersionNeeded);
    Put16(h, 0);  // flags
    Put16(h, 0);  // method: stored
    Put16(h, kDosTime);
    Put16(h, kDosDate);
    Put32(h, crc);
    Put32(h, size);
    Put32(h, size);
    Put16(h, (uint32_t)name.size());
    Put16(h, 0);  // extra field
    Put16(h, 0);  // comment
    Put16(h, 0);  // disk
    Put16(h, 0);  // internal attributes
    Put32(h, 0);  // external attributes
    Put32(h, offset);
    h.insert(h.end(), name.begin(), name.end());
}

// Where the writer's bytes go: appended in order, and a CRC patched in afterwards.
class Sink {
public:
    virtual ~Sink() = default;
    virtual bool Append(const void *bytes, size_t size) = 0;
    virtual bool Patch(uint64_t at, const void *bytes, size_t size) = 0;
    uint64_t Size() const { return size_; }

protected:
    uint64_t size_ = 0;
};

class MemorySink : public Sink {
public:
    explicit MemorySink(std::vector<uint8_t> *out) : out_(out) { out_->clear(); }
    bool Append(const void *bytes, size_t size) override {
        const auto *p = static_cast<const uint8_t *>(bytes);
        out_->insert(out_->end(), p, p + size);
        size_ += size;
        return true;
    }
    bool Patch(uint64_t at, const void *bytes, size_t size) override {
        if (at + size > out_->size()) return false;
        std::memcpy(out_->data() + at, bytes, size);
        return true;
    }

private:
    std::vector<uint8_t> *out_;
};

class FileSink : public Sink {
public:
    explicit FileSink(HANDLE file) : file_(file) {}
    bool Append(const void *bytes, size_t size) override {
        const auto *p = static_cast<const uint8_t *>(bytes);
        while (size) {
            const DWORD want = (DWORD)std::min(size, kChunk);
            DWORD wrote = 0;
            if (!WriteFile(file_, p, want, &wrote, nullptr) || wrote != want) return false;
            p += want;
            size -= want;
            size_ += want;
        }
        return true;
    }
    bool Patch(uint64_t at, const void *bytes, size_t size) override {
        LARGE_INTEGER there{}, back{};
        there.QuadPart = (LONGLONG)at;
        back.QuadPart = (LONGLONG)size_;
        DWORD wrote = 0;
        return SetFilePointerEx(file_, there, nullptr, FILE_BEGIN) &&
               WriteFile(file_, bytes, (DWORD)size, &wrote, nullptr) && wrote == size &&
               SetFilePointerEx(file_, back, nullptr, FILE_BEGIN);
    }

private:
    HANDLE file_;
};

// Which names the writer takes: a theme package's (and the other kinds the list allows), a plugin
// archive's, or any name that is a plain relative path (WriteLoose).
enum class Rules { Package, Plugin, Loose };

struct Planned {
    const Item *item;
    Kind kind;
    uint64_t cap;  // the most bytes the entry may have
};

bool Plan(const std::vector<Item> &items, std::vector<Planned> *plan, std::wstring *why, Rules rules) {
    if (items.size() > kMaxSceneEntries) {
        *why = Format(L"has %zu entries, more than %zu", items.size(), kMaxSceneEntries);
        return false;
    }
    std::vector<std::string> names;
    std::vector<Kind> kinds;
    for (const Item &item : items) {
        if (rules == Rules::Loose) {
            // Any file, as large as the archive allows; the kind is not used.
            if (!AdmitPath(item.name, names, why)) return false;
            names.push_back(item.name);
            plan->push_back({&item, Kind::PluginFile, kMaxArchiveBytes});
            continue;
        }
        Kind kind = Kind::Theme;
        if (!Admit(item.name, names, &kind, why, rules == Rules::Plugin)) return false;
        names.push_back(item.name);
        kinds.push_back(kind);
        plan->push_back({&item, kind, CapFor(kind, ExtensionOf(item.name))});
    }
    // Loose entries stay in the order given.
    if (rules == Rules::Loose) return true;
    if (!CountsFit(kinds, why, rules == Rules::Plugin)) return false;
    std::sort(plan->begin(), plan->end(), [](const Planned &a, const Planned &b) {
        return Rank(a.kind) != Rank(b.kind) ? Rank(a.kind) < Rank(b.kind) : a.item->name < b.item->name;
    });
    return true;
}

// One entry's header and bytes. A file is read once: its CRC is patched into the header
// after the copy, and its size must not change while it is copied.
bool WriteEntry(const Planned &p, Sink &sink, uint32_t *crcOut, uint32_t *sizeOut, std::wstring *why) {
    const Item &item = *p.item;
    const std::wstring who = Shown(item.name);
    const uint64_t cap = p.cap;
    HANDLE source = INVALID_HANDLE_VALUE;
    uint64_t size = item.bytes.size();
    if (!item.file.empty()) {
        source = CreateFileW(item.file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        LARGE_INTEGER length{};
        if (source == INVALID_HANDLE_VALUE || !GetFileSizeEx(source, &length)) {
            *why = who + Format(L": %s cannot be read (%lu)", item.file.c_str(), GetLastError());
            if (source != INVALID_HANDLE_VALUE) CloseHandle(source);
            return false;
        }
        size = (uint64_t)length.QuadPart;
    }
    const uint64_t offset = sink.Size();
    bool ok = true;
    if (size > cap) {
        *why = who + Format(L" is %llu bytes, more than allowed", size);
        ok = false;
    } else if (offset + kLocalBytes + item.name.size() + size > kMaxArchiveBytes) {
        *why = who + L" would make the archive larger than allowed";
        ok = false;
    }
    uint32_t crc = source == INVALID_HANDLE_VALUE ? Crc32(item.bytes.data(), item.bytes.size()) : 0;
    if (ok) {
        const std::vector<uint8_t> header = LocalHeader(item.name, crc, (uint32_t)size);
        ok = sink.Append(header.data(), header.size());
        if (!ok) *why = Format(L"could not be written (%lu)", GetLastError());
    }
    if (ok && source == INVALID_HANDLE_VALUE) {
        ok = sink.Append(item.bytes.data(), item.bytes.size());
        if (!ok) *why = Format(L"could not be written (%lu)", GetLastError());
    } else if (ok) {
        std::vector<uint8_t> buffer(kChunk);
        uint64_t done = 0;
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(source, buffer.data(), (DWORD)buffer.size(), &got, nullptr)) {
                *why = who + Format(L": %s could not be read (%lu)", item.file.c_str(), GetLastError());
                ok = false;
                break;
            }
            if (!got) break;
            done += got;
            if (done > size) break;
            crc = Crc32(buffer.data(), got, crc);
            if (!sink.Append(buffer.data(), got)) {
                *why = Format(L"could not be written (%lu)", GetLastError());
                ok = false;
                break;
            }
        }
        if (ok && done != size) {
            *why = who + L": " + item.file + L" changed while it was being copied";
            ok = false;
        }
        uint8_t le[4] = {(uint8_t)crc, (uint8_t)(crc >> 8), (uint8_t)(crc >> 16), (uint8_t)(crc >> 24)};
        if (ok && !sink.Patch(offset + 14, le, sizeof(le))) {
            *why = Format(L"could not be written (%lu)", GetLastError());
            ok = false;
        }
    }
    if (source != INVALID_HANDLE_VALUE) CloseHandle(source);
    *crcOut = crc;
    *sizeOut = (uint32_t)size;
    return ok;
}

bool WriteArchive(const std::vector<Item> &items, Sink &sink, std::wstring *why, Rules rules = Rules::Package) {
    std::vector<Planned> plan;
    if (!Plan(items, &plan, why, rules)) return false;
    std::vector<uint8_t> directory;
    for (const Planned &p : plan) {
        const uint32_t offset = (uint32_t)sink.Size();
        uint32_t crc = 0, size = 0;
        if (!WriteEntry(p, sink, &crc, &size, why)) return false;
        CentralHeader(directory, p.item->name, crc, size, offset);
    }
    const uint64_t directoryAt = sink.Size();
    // As the reader holds it to.
    if (directory.size() > kMaxCentralDirectory || directoryAt + directory.size() + kEndBytes > kMaxArchiveBytes) {
        *why = L"would be larger than allowed";
        return false;
    }
    std::vector<uint8_t> end;
    Put32(end, kEndSig);
    Put16(end, 0);  // this disk
    Put16(end, 0);  // the directory's disk
    Put16(end, (uint32_t)plan.size());
    Put16(end, (uint32_t)plan.size());
    Put32(end, (uint32_t)directory.size());
    Put32(end, (uint32_t)directoryAt);
    Put16(end, 0);  // comment
    if (!sink.Append(directory.data(), directory.size()) || !sink.Append(end.data(), end.size())) {
        *why = Format(L"could not be written (%lu)", GetLastError());
        return false;
    }
    return true;
}

}  // namespace

// lib/<name>.lua: a module a component's scripts require.
bool IsModuleName(const std::wstring &name) {
    if (name.size() < 9 || name.compare(0, 4, L"lib/") != 0 || name.compare(name.size() - 4, 4, L".lua") != 0) return false;
    const std::wstring stem = name.substr(4, name.size() - 8);
    if (stem.empty() || stem.size() > 32) return false;
    for (wchar_t c : stem)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'_')) return false;
    return true;
}

// What a scene package may carry besides scene.xml: pictures (or textures exported from the
// library), Lottie files, shader sources, rigs, one video and sounds.
bool IsSceneFile(std::string_view extension) {
    std::string e(extension);
    for (char &c : e) c = (char)tolower((unsigned char)c);
    for (const char *ok : {"png", "jpg", "jpeg", "tex", "json", "hlsl", "rig", "mp4", "mov", "mkv", "webm", "wav", "mp3", "m4a", "flac"})
        if (e == ok) return true;
    return false;
}

bool Classify(std::string_view name, Kind *kind) {
    // Every allowed name is printable ASCII, so widening byte by byte is exact, and the
    // wallpaper and component names are checked by the same functions that check theme.xml's
    // refs: an entry is allowed exactly when a package theme could name it.
    if (name.empty() || name.size() > 200) return false;
    for (char c : name)
        if ((unsigned char)c < 32 || (unsigned char)c > 126) return false;
    const std::wstring wide(name.begin(), name.end());
    Kind k = Kind::Theme;
    if (alc::IsAssetPath(wide)) k = Kind::Part;  // a component archive's, the only names past 64 but fonts' and pictures'
    else if (IsFontEntry(name)) k = Kind::Font;
    else if (IsPictureEntry(name)) k = Kind::Picture;
    else if (name.size() > 64) return false;
    else if (wide == L"component.alc") k = Kind::Alc;
    else if (wide == L"manifest.json") k = Kind::Manifest;
    else if (alc::IsImportName(wide)) k = Kind::Part;
    else if (IsModuleName(wide)) k = Kind::Part;
    else if (wide == L"theme.xml") k = Kind::Theme;
    else if (wide == L"scene.xml") k = Kind::Scene;
    else if (wide == L"web.pak") k = Kind::WebPak;
    else if (wide == L"settings.xml") k = Kind::WebSettings;
    else if (theme::IsPackageWallpaperRef(wide)) k = Kind::Wallpaper;
    else if (wide == L"preview.png") k = Kind::Preview;
    else if (theme::IsPackageComponentRef(wide)) k = Kind::Component;
    else if (theme::IsPackageMusicRef(wide) || theme::IsPackageTrackRef(wide)) k = Kind::Music;
    else if (theme::IsPackageGreetingRef(wide)) k = Kind::Greeting;
    else if (theme::IsPackageShapeRef(wide)) k = Kind::Layer;
    else if (scenegraph::IsPackagePath(wide) && IsSceneFile(ExtensionOf(name))) k = Kind::Asset;
    else return false;
    if (kind) *kind = k;
    return true;
}

bool IsFontEntry(std::string_view name, std::wstring *id, std::wstring *format) {
    constexpr std::string_view kDir = "fonts/";
    if (name.size() != kDir.size() + 64 + 4 || name.substr(0, kDir.size()) != kDir) return false;
    const std::wstring hex(name.begin() + kDir.size(), name.begin() + kDir.size() + 64);
    const std::string_view extension = name.substr(kDir.size() + 64);
    if (!files::IsFileId(hex) || (extension != ".ttf" && extension != ".otf" && extension != ".ttc")) return false;
    if (id) *id = hex;
    if (format) *format = std::wstring(extension.begin() + 1, extension.end());
    return true;
}

bool IsPictureEntry(std::string_view name, std::wstring *id) {
    constexpr std::string_view kDir = "pictures/", kExtension = ".png";
    if (name.size() != kDir.size() + 64 + kExtension.size() || name.substr(0, kDir.size()) != kDir ||
        name.substr(kDir.size() + 64) != kExtension)
        return false;
    const std::wstring hex(name.begin() + kDir.size(), name.begin() + kDir.size() + 64);
    if (!files::IsFileId(hex)) return false;
    if (id) *id = hex;
    return true;
}

uint32_t Crc32(const void *bytes, size_t size, uint32_t crc) {
    const auto &t = Tables().t;
    const auto *p = static_cast<const uint8_t *>(bytes);
    crc = ~crc;
    for (; size >= 8; p += 8, size -= 8) {
        const uint32_t a = crc ^ U32(p);
        const uint32_t b = U32(p + 4);
        crc = t[7][a & 0xFF] ^ t[6][(a >> 8) & 0xFF] ^ t[5][(a >> 16) & 0xFF] ^ t[4][a >> 24] ^ t[3][b & 0xFF] ^
              t[2][(b >> 8) & 0xFF] ^ t[1][(b >> 16) & 0xFF] ^ t[0][b >> 24];
    }
    for (; size; ++p, --size) crc = (crc >> 8) ^ t[0][(crc ^ *p) & 0xFF];
    return ~crc;
}

Reader::~Reader() { Close(); }

void Reader::Close() {
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
    std::vector<uint8_t>().swap(memory_);
    size_ = 0;
    entries_.clear();
}

bool Reader::Open(const std::wstring &path, std::wstring *why) {
    plugin_ = false;
    return OpenFile(path, why);
}

bool Reader::OpenPlugin(const std::wstring &path, std::wstring *why) {
    plugin_ = true;
    return OpenFile(path, why);
}

bool Reader::OpenBytes(std::vector<uint8_t> bytes, std::wstring *why) {
    plugin_ = false;
    return OpenMemory(std::move(bytes), why);
}

bool Reader::OpenPluginBytes(std::vector<uint8_t> bytes, std::wstring *why) {
    plugin_ = true;
    return OpenMemory(std::move(bytes), why);
}

bool Reader::OpenPluginHandle(HANDLE file, std::wstring *why) {
    plugin_ = true;
    return OpenHandle(file, why);
}

bool Reader::OpenFile(const std::wstring &path, std::wstring *why) {
    // Others may read it too, but no one may change it while it is open.
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                                    nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        Close();
        compressed_ = false;
        tooLarge_ = {};
        refusedTheme_.clear();
        if (why) *why = Format(L"cannot be opened (%lu)", error);
        return false;
    }
    return OpenHandle(file, why);
}

bool Reader::OpenHandle(HANDLE file, std::wstring *why) {
    Close();
    compressed_ = false;
    tooLarge_ = {};
    refusedTheme_.clear();
    std::wstring local;
    if (!why) why = &local;
    if (file == INVALID_HANDLE_VALUE || !file) {
        *why = L"cannot be opened";
        return false;
    }
    file_ = file;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file_, &size)) {
        *why = Format(L"size unreadable (%lu)", GetLastError());
        Close();
        return false;
    }
    size_ = (uint64_t)size.QuadPart;
    if (!Check(why)) {
        KeepTheme();
        Close();
        return false;
    }
    return true;
}

bool Reader::OpenMemory(std::vector<uint8_t> bytes, std::wstring *why) {
    Close();
    refusedTheme_.clear();
    std::wstring local;
    if (!why) why = &local;
    memory_ = std::move(bytes);
    size_ = memory_.size();
    if (!Check(why)) {
        KeepTheme();
        Close();
        return false;
    }
    return true;
}

bool Reader::ReadAt(uint64_t offset, void *buffer, size_t size) const {
    if (offset > size_ || size > size_ - offset) return false;
    if (file_ == INVALID_HANDLE_VALUE) {
        if (size) std::memcpy(buffer, memory_.data() + offset, size);
        return true;
    }
    auto *p = static_cast<uint8_t *>(buffer);
    while (size) {
        OVERLAPPED at{};
        at.Offset = (DWORD)offset;
        at.OffsetHigh = (DWORD)(offset >> 32);
        const DWORD want = (DWORD)std::min(size, kChunk);
        DWORD got = 0;
        if (!ReadFile(file_, p, want, &got, &at) || got != want) return false;
        p += got;
        offset += got;
        size -= got;
    }
    return true;
}

bool Reader::CrcOf(const Entry &entry, uint32_t *crc) const {
    std::vector<uint8_t> buffer(std::min<size_t>(entry.size, kChunk));
    uint32_t c = 0;
    for (uint64_t done = 0; done < entry.size;) {
        const size_t n = (size_t)std::min<uint64_t>(entry.size - done, kChunk);
        if (!ReadAt(entry.offset + done, buffer.data(), n)) return false;
        c = Crc32(buffer.data(), n, c);
        done += n;
    }
    *crc = c;
    return true;
}

void Reader::KeepTheme() {
    uint8_t end[kEndBytes];
    if (plugin_ || size_ < kEndBytes || !ReadAt(size_ - kEndBytes, end, sizeof(end)) || U32(end) != kEndSig) return;
    const uint32_t directorySize = U32(end + 12), directoryAt = U32(end + 16);
    if (directorySize > kMaxCentralDirectory || (uint64_t)directoryAt + directorySize > size_ - kEndBytes) return;
    std::vector<uint8_t> dir(directorySize);
    if (!ReadAt(directoryAt, dir.data(), dir.size())) return;
    constexpr std::string_view kTheme = "theme.xml";
    for (size_t at = 0; dir.size() - at >= kCentralBytes && U32(&dir[at]) == kCentralSig;) {
        const uint8_t *c = &dir[at];
        const size_t nameBytes = U16(c + 28), more = nameBytes + U16(c + 30) + U16(c + 32);
        if (dir.size() - at - kCentralBytes < more) return;
        at += kCentralBytes + more;
        if (std::string_view((const char *)c + kCentralBytes, nameBytes) != kTheme) continue;
        const uint32_t crc = U32(c + 16), size = U32(c + 24), start = U32(c + 42);
        uint8_t h[kLocalBytes];
        if (U16(c + 10) != 0 || U32(c + 20) != size || !size || size > kMaxXmlBytes || !ReadAt(start, h, sizeof(h)) || U32(h) != kLocalSig) return;
        std::vector<uint8_t> bytes(size);
        if (ReadAt((uint64_t)start + kLocalBytes + U16(h + 26) + U16(h + 28), bytes.data(), size) && Crc32(bytes.data(), size) == crc)
            refusedTheme_ = std::move(bytes);
        return;
    }
}

bool Reader::Check(std::wstring *why) {
    entries_.clear();
    compressed_ = false;
    tooLarge_ = {};
    if (size_ > kMaxArchiveBytes) {
        tooLarge_.limit = kMaxArchiveBytes;
        *why = Format(L"is %llu bytes, more than allowed", size_);
        return false;
    }
    if (size_ < kEndBytes) {
        *why = L"is too short to be a zip archive";
        return false;
    }

    // The end record, which must be the last 22 bytes: no archive comment, nothing after.
    const uint64_t endAt = size_ - kEndBytes;
    uint8_t end[kEndBytes];
    if (!ReadAt(endAt, end, sizeof(end))) {
        *why = L"could not be read";
        return false;
    }
    if (U32(end) != kEndSig || U16(end + 20) != 0) {
        *why = L"does not end with a zip end record (not a zip archive, or one with a comment or trailing data)";
        return false;
    }
    const uint16_t disk = U16(end + 4), directoryDisk = U16(end + 6), here = U16(end + 8), total = U16(end + 10);
    const uint32_t directorySize = U32(end + 12), directoryAt = U32(end + 16);
    if (here == 0xFFFF || total == 0xFFFF || directorySize == 0xFFFFFFFF || directoryAt == 0xFFFFFFFF) {
        *why = L"uses zip64";
        return false;
    }
    if (disk || directoryDisk || here != total) {
        *why = L"spans more than one disk";
        return false;
    }
    if (!total) {
        *why = L"has no entries";
        return false;
    }
    if (total > kMaxSceneEntries) {
        *why = Format(L"has %u entries, more than %zu", (unsigned)total, kMaxSceneEntries);
        return false;
    }
    if ((uint64_t)directoryAt + directorySize != endAt) {
        uint8_t sig[4];
        if (endAt >= kZip64LocatorBytes && ReadAt(endAt - kZip64LocatorBytes, sig, 4) && U32(sig) == kZip64LocatorSig)
            *why = L"uses zip64";
        else
            *why = L"has a central directory that does not end where the end record begins";
        return false;
    }
    if (directorySize > kMaxCentralDirectory) {
        *why = L"has a central directory larger than allowed";
        return false;
    }

    // The central directory: what the archive says it holds.
    std::vector<uint8_t> dir(directorySize);
    if (!ReadAt(directoryAt, dir.data(), dir.size())) {
        *why = L"could not be read";
        return false;
    }
    std::vector<std::string> names;
    std::vector<Kind> kinds;
    std::vector<uint16_t> flagsOf;
    std::vector<uint32_t> localAt;
    size_t at = 0;
    for (unsigned i = 0; i < total; ++i) {
        if (dir.size() - at < kCentralBytes || U32(&dir[at]) != kCentralSig) {
            *why = L"has a damaged central directory";
            return false;
        }
        const uint8_t *c = &dir[at];
        const uint16_t flags = U16(c + 8), method = U16(c + 10), nameBytes = U16(c + 28), extraBytes = U16(c + 30),
                       commentBytes = U16(c + 32), diskStart = U16(c + 34);
        const uint32_t crc = U32(c + 16), packed = U32(c + 20), unpacked = U32(c + 24), external = U32(c + 38),
                       local = U32(c + 42);
        if (dir.size() - at - kCentralBytes < (size_t)nameBytes + extraBytes + commentBytes) {
            *why = L"has a damaged central directory";
            return false;
        }
        const std::string name((const char *)c + kCentralBytes, nameBytes);
        const std::wstring who = Shown(name);
        at += kCentralBytes + nameBytes + extraBytes + commentBytes;

        if (flags & (kFlagEncrypted | kFlagStrongEncryption | kFlagMaskedHeaders)) {
            *why = who + L" is encrypted";
            return false;
        }
        if (flags & ~(kFlagDescriptor | kFlagUtf8)) {
            *why = who + Format(L" uses flags 0x%04x", (unsigned)flags);
            return false;
        }
        if (method != 0) {
            *why = who + Format(L" is compressed (method %u); entries must be stored", (unsigned)method);
            compressed_ = true;
            return false;
        }
        if (packed == 0xFFFFFFFF || unpacked == 0xFFFFFFFF || local == 0xFFFFFFFF || diskStart == 0xFFFF) {
            *why = who + L" uses zip64";
            return false;
        }
        if (diskStart != 0) {
            *why = who + L" is on another disk";
            return false;
        }
        if (packed != unpacked) {
            *why = who + L" has sizes that disagree";
            return false;
        }
        if (const wchar_t *p = ExtraProblem(c + kCentralBytes + nameBytes, extraBytes)) {
            *why = who + p;
            return false;
        }
        Kind kind = Kind::Theme;
        if (!Admit(name, names, &kind, why, plugin_)) return false;
        if (const wchar_t *p = AttributeProblem(external)) {
            *why = who + p;
            return false;
        }
        Entry e = Describe(name, kind);
        e.size = unpacked;
        e.crc = crc;
        if (const uint64_t cap = CapFor(kind, e.extension); e.size > cap) {
            tooLarge_ = {FromUtf8(e.name), cap};
            *why = who + Format(L" is %u bytes, more than allowed", e.size);
            return false;
        }
        names.push_back(name);
        kinds.push_back(kind);
        flagsOf.push_back(flags);
        localAt.push_back(local);
        entries_.push_back(std::move(e));
    }
    if (at != dir.size()) {
        *why = L"has a damaged central directory";
        return false;
    }
    if (!CountsFit(kinds, why, plugin_)) return false;

    // Each local header must agree with the directory, and the entries, directory and end
    // record must cover the file exactly.
    struct Span {
        uint64_t start, end;
    };
    std::vector<Span> spans;
    for (size_t i = 0; i < entries_.size(); ++i) {
        Entry &e = entries_[i];
        const std::wstring who = Shown(e.name);
        const uint64_t start = localAt[i];
        uint8_t h[kLocalBytes];
        if (start + kLocalBytes > directoryAt || !ReadAt(start, h, sizeof(h)) || U32(h) != kLocalSig) {
            *why = who + L" has no local header where the directory says";
            return false;
        }
        const uint16_t flags = U16(h + 6), method = U16(h + 8), nameBytes = U16(h + 26), extraBytes = U16(h + 28);
        const uint32_t crc = U32(h + 14), packed = U32(h + 18), unpacked = U32(h + 22);
        const bool descriptor = (flagsOf[i] & kFlagDescriptor) != 0;
        const bool same = crc == e.crc && packed == e.size && unpacked == e.size;
        const bool deferred = descriptor && !crc && !packed && !unpacked;
        if (flags != flagsOf[i] || method != 0 || !(same || deferred) || nameBytes != e.name.size()) {
            *why = who + L" has a local header that disagrees with the directory";
            return false;
        }
        const uint64_t nameAt = start + kLocalBytes;
        std::vector<uint8_t> tail((size_t)nameBytes + extraBytes);
        if (nameAt + tail.size() > directoryAt || !ReadAt(nameAt, tail.data(), tail.size()) ||
            std::memcmp(tail.data(), e.name.data(), nameBytes) != 0) {
            *why = who + L" has a local header that disagrees with the directory";
            return false;
        }
        if (const wchar_t *p = ExtraProblem(tail.data() + nameBytes, extraBytes)) {
            *why = who + p;
            return false;
        }
        e.offset = nameAt + tail.size();
        uint64_t stop = e.offset + e.size;
        if (stop > directoryAt) {
            *why = who + L" runs into the central directory";
            return false;
        }
        if (descriptor) {
            // 12 bytes (CRC, sizes), or 16 with the optional signature first; both must
            // repeat the directory's values.
            uint8_t d[16] = {};
            const size_t room = (size_t)std::min<uint64_t>(sizeof(d), directoryAt - stop);
            if (room >= 12 && ReadAt(stop, d, room)) {
                if (room == 16 && U32(d) == kDescriptorSig && U32(d + 4) == e.crc && U32(d + 8) == e.size &&
                    U32(d + 12) == e.size)
                    stop += 16;
                else if (U32(d) == e.crc && U32(d + 4) == e.size && U32(d + 8) == e.size)
                    stop += 12;
            }
            if (stop == e.offset + e.size) {
                *why = who + L" has a data descriptor that disagrees with the directory";
                return false;
            }
        }
        spans.push_back({start, stop});
    }
    std::sort(spans.begin(), spans.end(), [](const Span &a, const Span &b) { return a.start < b.start; });
    uint64_t expect = 0;
    for (const Span &s : spans) {
        if (s.start != expect) {
            *why = s.start < expect ? L"has entries that overlap" : L"has bytes that belong to no entry";
            return false;
        }
        expect = s.end;
    }
    if (expect != directoryAt) {
        *why = L"has bytes that belong to no entry";
        return false;
    }

    // Last, every byte of every entry against its CRC.
    for (const Entry &e : entries_) {
        uint32_t crc = 0;
        if (!CrcOf(e, &crc)) {
            *why = Shown(e.name) + L" could not be read";
            return false;
        }
        if (crc != e.crc) {
            *why = Shown(e.name) + L" fails its CRC check";
            return false;
        }
    }
    return true;
}

const Entry *Reader::Find(std::string_view name) const {
    for (const Entry &e : entries_)
        if (e.name == name) return &e;
    return nullptr;
}

const Entry &Reader::Theme() const {
    static const Entry none;
    for (const Entry &e : entries_)
        if (e.kind == Kind::Theme) return e;
    return none;
}

const Entry *Reader::Wallpaper() const {
    for (const Entry &e : entries_)
        if (e.kind == Kind::Wallpaper) return &e;
    return nullptr;
}

std::vector<const Entry *> Reader::Fonts() const {
    std::vector<const Entry *> out;
    for (const Entry &e : entries_)
        if (e.kind == Kind::Font) out.push_back(&e);
    return out;
}

std::vector<const Entry *> Reader::Pictures() const {
    std::vector<const Entry *> out;
    for (const Entry &e : entries_)
        if (e.kind == Kind::Picture) out.push_back(&e);
    return out;
}

std::vector<const Entry *> Reader::Greetings() const {
    std::vector<const Entry *> out;
    for (const Entry &e : entries_)
        if (e.kind == Kind::Greeting) out.push_back(&e);
    return out;
}

std::vector<const Entry *> Reader::Layers() const {
    std::vector<const Entry *> out;
    for (const Entry &e : entries_)
        if (e.kind == Kind::Layer) out.push_back(&e);
    return out;
}

const Entry *Reader::Music() const {
    for (const Entry &e : entries_)
        if (e.kind == Kind::Music) return &e;
    return nullptr;
}

std::vector<const Entry *> Reader::Musics() const {
    std::vector<const Entry *> out;
    for (const Entry &e : entries_)
        if (e.kind == Kind::Music) out.push_back(&e);
    return out;
}

bool Reader::Read(const Entry &entry, size_t limit, std::vector<uint8_t> *bytes, std::wstring *why) const {
    std::wstring local;
    if (!why) why = &local;
    bytes->clear();
    if (entry.size > limit) {
        *why = Shown(entry.name) + Format(L" is %u bytes, more than %zu", entry.size, limit);
        return false;
    }
    std::vector<uint8_t> out(entry.size);
    if (!ReadAt(entry.offset, out.data(), out.size())) {
        *why = Shown(entry.name) + L" could not be read";
        return false;
    }
    if (Crc32(out.data(), out.size()) != entry.crc) {
        *why = Shown(entry.name) + L" fails its CRC check";
        return false;
    }
    *bytes = std::move(out);
    return true;
}

bool Reader::Extract(const Entry &entry, const std::wstring &file, std::wstring *why) const {
    std::wstring local;
    if (!why) why = &local;
    std::vector<uint8_t> buffer(std::min<size_t>(entry.size, kChunk));  // before the file is open, which nothing would close
    HANDLE out = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        *why = Format(L"%s cannot be created (%lu)", file.c_str(), GetLastError());
        return false;
    }
    uint32_t crc = 0;
    bool ok = true;
    for (uint64_t done = 0; ok && done < entry.size;) {
        const size_t n = (size_t)std::min<uint64_t>(entry.size - done, kChunk);
        DWORD wrote = 0;
        if (!ReadAt(entry.offset + done, buffer.data(), n)) {
            *why = Shown(entry.name) + L" could not be read";
            ok = false;
        } else if (!WriteFile(out, buffer.data(), (DWORD)n, &wrote, nullptr) || wrote != n) {
            *why = Format(L"%s could not be written (%lu)", file.c_str(), GetLastError());
            ok = false;
        }
        crc = Crc32(buffer.data(), n, crc);
        done += n;
    }
    if (ok && crc != entry.crc) {
        *why = Shown(entry.name) + L" fails its CRC check";
        ok = false;
    }
    CloseHandle(out);
    if (!ok) DeleteFileW(file.c_str());
    return ok;
}

namespace {

bool WriteFileAs(const std::vector<Item> &items, const std::wstring &path, std::wstring *why, Rules rules) {
    std::wstring local;
    if (!why) why = &local;
    std::wstring staging;
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 8 && h == INVALID_HANDLE_VALUE; ++attempt) {
        staging = path + L"." + RandomHex(6) + L".tmp";
        h = CreateFileW(staging.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS) break;
    }
    if (h == INVALID_HANDLE_VALUE) {
        *why = Format(L"%s cannot be created (%lu)", staging.c_str(), GetLastError());
        return false;
    }
    FileSink sink(h);
    bool ok = WriteArchive(items, sink, why, rules);
    if (ok && !FlushFileBuffers(h)) {
        *why = Format(L"%s could not be written (%lu)", staging.c_str(), GetLastError());
        ok = false;
    }
    CloseHandle(h);
    if (ok && !MoveFileExW(staging.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        *why = Format(L"%s cannot be replaced (%lu)", path.c_str(), GetLastError());
        ok = false;
    }
    if (!ok) DeleteFileW(staging.c_str());
    return ok;
}

bool WriteMemoryAs(const std::vector<Item> &items, std::vector<uint8_t> *out, std::wstring *why, Rules rules) {
    std::wstring local;
    if (!why) why = &local;
    MemorySink sink(out);
    if (WriteArchive(items, sink, why, rules)) return true;
    out->clear();
    return false;
}

}  // namespace

bool Write(const std::vector<Item> &items, const std::wstring &path, std::wstring *why) {
    return WriteFileAs(items, path, why, Rules::Package);
}

bool WriteToMemory(const std::vector<Item> &items, std::vector<uint8_t> *out, std::wstring *why) {
    return WriteMemoryAs(items, out, why, Rules::Package);
}

bool WritePluginToMemory(const std::vector<Item> &items, std::vector<uint8_t> *out, std::wstring *why) {
    return WriteMemoryAs(items, out, why, Rules::Plugin);
}

bool WriteLoose(const std::vector<Item> &items, const std::wstring &path, std::wstring *why) {
    return WriteFileAs(items, path, why, Rules::Loose);
}

bool WriteLooseToMemory(const std::vector<Item> &items, std::vector<uint8_t> *out, std::wstring *why) {
    return WriteMemoryAs(items, out, why, Rules::Loose);
}

}  // namespace animelogon::package
