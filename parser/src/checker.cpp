#include "checker.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <sstream>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/alcmanifest.h"
#include "animelogon/capabilities.h"
#include "animelogon/componentimages.h"
#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/image.h"
#include "animelogon/lottiebake.h"
#include "animelogon/luascan.h"
#include "animelogon/netallow.h"
#include "animelogon/package.h"
#include "animelogon/scriptcheck.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/xml.h"

#include "fonts.h"
#include "recovery.h"

namespace animelogon::checker {
namespace fs = std::filesystem;

// --- what is said ------------------------------------------------------------------------------

const wchar_t *SeverityName(Severity severity) {
    switch (severity) {
        case Severity::Error: return L"error";
        case Severity::Warning: return L"warning";
        default: return L"note";
    }
}

const wchar_t *KindName(Kind kind) {
    switch (kind) {
        case Kind::Component: return L"component";
        case Kind::Theme: return L"theme";
        case Kind::Plugin: return L"plugin";
        default: return L"unknown";
    }
}

namespace {

// Digits at `at` in `s`, read into `value`; how many there were.
size_t Digits(const std::wstring &s, size_t at, int *value) {
    size_t n = 0;
    int v = 0;
    while (at + n < s.size() && s[at + n] >= L'0' && s[at + n] <= L'9' && n < 9) v = v * 10 + (s[at + n++] - L'0');
    *value = v;
    return n;
}

// A place at the start of `said` as the readers write one, "line N: " or "<file>:N: ", with what
// follows it.
bool PlaceAtStart(const std::wstring &said, std::wstring *file, int *line, std::wstring *rest) {
    if (said.compare(0, 5, L"line ") == 0) {
        const size_t n = Digits(said, 5, line);
        if (!n || said.compare(5 + n, 2, L": ") != 0) return false;
        file->clear();
        *rest = said.substr(5 + n + 2);
        return true;
    }
    const size_t colon = said.find(L':');
    if (colon == std::wstring::npos || colon == 0) return false;
    const std::wstring name = said.substr(0, colon);
    if (name.find(L' ') != std::wstring::npos || name.find(L'.') == std::wstring::npos) return false;
    const size_t n = Digits(said, colon + 1, line);
    if (!n || said.compare(colon + 1 + n, 2, L": ") != 0) return false;
    *file = name;
    *rest = said.substr(colon + 1 + n + 2);
    return true;
}

}  // namespace

void Report::Add(Severity severity, const std::wstring &file, const std::wstring &said) {
    Diagnostic d{severity, file, 0, 0, said};
    std::wstring named, rest;
    int line = 0;
    if (PlaceAtStart(said, &named, &line, &rest)) {
        d.line = line;
        if (!named.empty()) d.file = named;
        d.message = rest;
    } else {
        // "<words>: line N: ..." -- the place after a few words, which stay.
        for (size_t at = said.find(L": "); at != std::wstring::npos; at = said.find(L": ", at + 2)) {
            if (!PlaceAtStart(said.substr(at + 2), &named, &line, &rest)) continue;
            d.line = line;
            if (!named.empty()) d.file = named;
            d.message = said.substr(0, at) + L": " + rest;
            break;
        }
    }
    items_.push_back(std::move(d));
}

void Report::AddAt(Severity severity, const std::wstring &file, int line, int column, const std::wstring &message) {
    items_.push_back(Diagnostic{severity, file, line, column, message});
}

void Report::Take(const std::wstring &file, const Report &inner) {
    for (Diagnostic d : inner.items_) {
        d.file = d.file.empty() ? file : file + L"/" + d.file;
        items_.push_back(std::move(d));
    }
}

bool Report::Refused() const {
    return std::any_of(items_.begin(), items_.end(), [](const Diagnostic &d) { return d.severity == Severity::Error; });
}

namespace {

bool ReadFile(const fs::path &path, size_t limit, std::string *out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return in.good() || in.eof() ? out->size() <= limit : false;
}

// Something in an author's folder that is theirs, not part of what they make: .alc\ (where the
// developer's tools keep their work), .git\, .vscode\, .gitignore.
bool IsAuthorsOwn(const fs::path &name) {
    const std::wstring n = name.filename().wstring();
    return !n.empty() && n[0] == L'.';
}

// Says `note` as a warning when it begins "warning: ", without those words; otherwise as a note.
void Say(Report *r, const std::wstring &file, const std::wstring &note) {
    if (note.compare(0, 9, L"warning: ") == 0) r->Warning(file, note.substr(9));
    else r->Note(file, note);
}

// --- theme packages ---------------------------------------------------------------------------

// A theme package's entries, from an .altheme or a folder laid out as one.
struct Contents {
    std::map<std::string, std::string> xml;                 // theme.xml and components/<name>.xml, by entry name
    std::map<std::string, std::vector<uint8_t>> packed;     // components/<name>.alcomp, by entry name
    std::map<std::string, fs::path> files;                  // every entry, and where it is when it is a file on disk
    std::string wallpaper;                                  // its entry name, if there is one
    std::set<std::string> music;                            // music.<ext> or music/<name>.<ext>, by entry name
    std::map<std::string, std::vector<uint8_t>> fonts;      // fonts/<sha256>.<format>, by entry name
    std::map<std::string, std::vector<uint8_t>> pictures;   // pictures/<library id>.png, by entry name
    std::set<std::string> greeting;                         // greeting/<name>.<ext>, by entry name
    std::map<std::string, std::vector<uint8_t>> shapes;     // layers/<name>.png, by entry name
};

bool FromFolder(const fs::path &folder, Contents *c, Report *r) {
    std::error_code ec;
    for (const fs::directory_entry &e : fs::directory_iterator(folder, ec)) {
        if (IsAuthorsOwn(e.path())) continue;
        const std::wstring name = e.path().filename().wstring();
        if (e.is_directory()) {
            if (name != L"components" && name != L"fonts" && name != L"pictures" && name != L"greeting" && name != L"music" &&
                name != L"layers") {
                r->Error(name + L"\\", name + L"\\ is not part of a theme package");
                continue;
            }
            for (const fs::directory_entry &f : fs::directory_iterator(e.path(), ec)) {
                if (IsAuthorsOwn(f.path())) continue;
                const std::wstring inner = name + L"\\" + f.path().filename().wstring();
                if (f.is_directory()) r->Error(inner + L"\\", inner + L"\\ is not part of a theme package");
                else c->files[ToUtf8(name + L"/" + f.path().filename().wstring())] = f.path();
            }
        } else {
            c->files[ToUtf8(name)] = e.path();
        }
    }
    if (ec) {
        r->Error(L"", L"cannot read the folder: " + FromUtf8(ec.message()));
        return false;
    }
    for (const auto &[name, path] : c->files) {
        const std::wstring wide = FromUtf8(name);
        package::Kind kind = package::Kind::Theme;
        if (!package::Classify(name, &kind) || kind == package::Kind::Scene || kind == package::Kind::Asset) {
            r->Error(wide, wide + L" is not part of a theme package (names are lowercase: theme.xml, "
                                  L"components/<name>.xml or .alcomp, wallpaper.<ext>, music.<ext> or music/<name>.<ext>, "
                                  L"greeting/<name>.<ext>, "
                                  L"fonts/<sha256>.<ttf|otf|ttc>, pictures/<library id>.png, layers/<name>.png, preview.png)");
            continue;
        }
        if (kind == package::Kind::Greeting) {
            std::error_code size;
            if (fs::file_size(path, size) > package::kMaxGreetingBytes || size) r->Error(wide, wide + L" cannot be read, or is larger than 32 MB");
            c->greeting.insert(name);
        }
        if (kind == package::Kind::Font) {
            std::string bytes;
            if (!ReadFile(path, (size_t)files::kMaxFontBytes, &bytes)) r->Error(wide, wide + L" cannot be read, or is larger than 32 MB");
            else c->fonts[name] = std::vector<uint8_t>(bytes.begin(), bytes.end());
        }
        if (kind == package::Kind::Picture) {
            std::string bytes;
            if (!ReadFile(path, package::kMaxPictureBytes, &bytes)) r->Error(wide, wide + L" cannot be read, or is larger than 256 MB");
            else c->pictures[name] = std::vector<uint8_t>(bytes.begin(), bytes.end());
        }
        if (kind == package::Kind::Layer) {
            std::string bytes;
            if (!ReadFile(path, package::kMaxLayerBytes, &bytes)) r->Error(wide, wide + L" cannot be read, or is larger than 64 MB");
            else c->shapes[name] = std::vector<uint8_t>(bytes.begin(), bytes.end());
        }
        if (kind == package::Kind::Wallpaper) {
            if (!c->wallpaper.empty()) r->Error(wide, L"more than one wallpaper file");
            c->wallpaper = name;
        }
        if (kind == package::Kind::Music) {
            std::error_code size;
            if (fs::file_size(path, size) > package::kMaxMusicBytes || size) r->Error(wide, wide + L" cannot be read, or is larger than 256 MB");
            c->music.insert(name);
        }
        if (kind == package::Kind::Component && theme::IsPackageFormat2Ref(wide)) {
            std::string bytes;
            if (!ReadFile(path, package::kMaxPackedComponentBytes, &bytes)) r->Error(wide, wide + L" cannot be read, or is too large");
            else c->packed[name] = std::vector<uint8_t>(bytes.begin(), bytes.end());
        } else if (kind == package::Kind::Theme || kind == package::Kind::Component) {
            std::string bytes;
            if (!ReadFile(path, package::kMaxXmlBytes, &bytes)) r->Error(wide, wide + L" cannot be read, or is larger than 64 KB");
            else c->xml[name] = std::move(bytes);
        }
    }
    if (!c->files.count("theme.xml")) r->Error(L"theme.xml", L"theme.xml is missing");
    return !r->Refused();
}

bool FromArchive(const fs::path &file, Contents *c, Report *r) {
    package::Reader reader;
    std::wstring why;
    if (!reader.Open(file.wstring(), &why)) {
        r->Error(L"", why);
        if (reader.Compressed()) r->Note(L"", L"an .altheme must be a zip of stored (uncompressed) entries: pack its folder with alc pack");
        return false;
    }
    for (const package::Entry &e : reader.Entries()) {
        const std::wstring wide = FromUtf8(e.name);
        if (e.kind == package::Kind::Scene || e.kind == package::Kind::Asset) {
            r->Error(wide, wide + L" is not part of a theme package");
            continue;
        }
        c->files[e.name] = fs::path();
        if (e.kind == package::Kind::Wallpaper) c->wallpaper = e.name;
        if (e.kind == package::Kind::Music) c->music.insert(e.name);
        if (e.kind == package::Kind::Greeting) c->greeting.insert(e.name);
        if (e.kind == package::Kind::Font) {
            std::vector<uint8_t> bytes;
            if (!reader.Read(e, (size_t)files::kMaxFontBytes, &bytes, &why)) r->Error(wide, why);
            else c->fonts[e.name] = std::move(bytes);
        }
        if (e.kind == package::Kind::Picture) {
            std::vector<uint8_t> bytes;
            if (!reader.Read(e, package::kMaxPictureBytes, &bytes, &why)) r->Error(wide, why);
            else c->pictures[e.name] = std::move(bytes);
        }
        if (e.kind == package::Kind::Layer) {
            std::vector<uint8_t> bytes;
            if (!reader.Read(e, package::kMaxLayerBytes, &bytes, &why)) r->Error(wide, why);
            else c->shapes[e.name] = std::move(bytes);
        }
        if (e.kind == package::Kind::Component && theme::IsPackageFormat2Ref(wide)) {
            std::vector<uint8_t> bytes;
            if (!reader.Read(e, package::kMaxPackedComponentBytes, &bytes, &why)) r->Error(wide, why);
            else c->packed[e.name] = std::move(bytes);
        } else if (e.kind == package::Kind::Theme || e.kind == package::Kind::Component) {
            std::vector<uint8_t> bytes;
            if (!reader.Read(e, package::kMaxXmlBytes, &bytes, &why)) r->Error(wide, why);
            else c->xml[e.name] = std::string(bytes.begin(), bytes.end());
        }
    }
    return !r->Refused();
}

using Files = std::map<std::string, std::vector<uint8_t>>;

void CheckFormat2Files(const Files &files, Report *r, std::wstring *summary, std::shared_ptr<alc::Component> *out = nullptr);
void CheckPackedManifest(const Files &files, const alc::Component &c, Report *r);

// What staging::Package (config/src/staging.cpp) checks before it stages a package, the wallpaper
// itself aside, and then the values theme.xml sets against the components it places.
void CheckContents(const Contents &c, Report *r, std::wstring *summary) {
    const auto themeXml = c.xml.find("theme.xml");
    if (themeXml == c.xml.end()) return;
    theme::Theme t;
    std::wstring why;
    bool newer = false;
    if (!theme::Parse(themeXml->second, theme::Form::Package, &t, &why, &newer)) {
        r->Error(L"theme.xml", newer ? L"its format is newer than this version of AnimeLogon reads" : why);
        return;
    }
    if (t.wallpaper == L"wallpaper.alscene")
        r->Note(L"theme.xml", L"theme.xml names a scene wallpaper, which this version of AnimeLogon does not import");

    const bool namesWallpaper = theme::IsPackageWallpaperRef(t.wallpaper);
    if (namesWallpaper && c.wallpaper.empty()) r->Error(L"theme.xml", L"theme.xml names " + t.wallpaper + L", which is missing");
    if (namesWallpaper && !c.wallpaper.empty() && FromUtf8(c.wallpaper) != t.wallpaper)
        r->Error(FromUtf8(c.wallpaper), L"the wallpaper is " + FromUtf8(c.wallpaper) + L" but theme.xml names " + t.wallpaper);
    if (!namesWallpaper && !c.wallpaper.empty())
        r->Error(FromUtf8(c.wallpaper), FromUtf8(c.wallpaper) + L" is not used: theme.xml names the wallpaper \"" + t.wallpaper + L"\"");
    if (namesWallpaper) r->Note(t.wallpaper, t.wallpaper + L" is decoded only when AnimeLogon imports the package");
    // The music files: exactly those its <music> names.
    const std::vector<std::wstring> musicFiles = theme::MusicTracks(t.music);
    for (const std::wstring &file : musicFiles) {
        if (!c.music.count(ToUtf8(file))) r->Error(L"theme.xml", L"theme.xml names " + file + L", which is missing");
        else r->Note(file, file + L" is decoded only when AnimeLogon imports the package (at most 20 minutes)");
    }
    for (const std::string &name : c.music)
        if (std::find(musicFiles.begin(), musicFiles.end(), FromUtf8(name)) == musicFiles.end())
            r->Error(FromUtf8(name), FromUtf8(name) + L" is not used: theme.xml's <music> does not name it");
    // The greeting's sound files: exactly those its <sound>s name.
    for (const theme::GreetingSound &s : t.greeting.sounds) {
        if (!c.greeting.count(ToUtf8(s.ref))) r->Error(L"theme.xml", L"theme.xml names " + s.ref + L", which is missing");
        else r->Note(s.ref, s.ref + L" is decoded only when AnimeLogon imports the package (at most 30 seconds)");
    }
    for (const std::string &name : c.greeting)
        if (std::none_of(t.greeting.sounds.begin(), t.greeting.sounds.end(),
                         [&](const theme::GreetingSound &s) { return ToUtf8(s.ref) == name; }))
            r->Error(FromUtf8(name), FromUtf8(name) + L" is not used: theme.xml's <greeting> does not name it");

    // Font files: each one a value of theme.xml's components names, holding the bytes its name says,
    // of the format its extension says, and read by DirectWrite. A font a value names that the
    // package leaves out is drawn in the default font on a PC whose library lacks it.
    std::set<std::wstring> namedFonts;
    for (const theme::Instance &i : t.components)
        for (const auto &[key, value] : i.sets)
            if (files::IsFileId(value)) namedFonts.insert(value);
    std::set<std::wstring> carried;
    for (const auto &[name, bytes] : c.fonts) {
        const std::wstring wide = FromUtf8(name);
        std::wstring id, format;
        package::IsFontEntry(name, &id, &format);
        carried.insert(id);
        if (!namedFonts.count(id)) r->Error(wide, wide + L" is not used: no value in theme.xml names " + id);
        if (Sha256Of(bytes.data(), bytes.size()) != id)
            r->Error(wide, wide + L": its name must be the SHA-256 of its bytes, " + Sha256Of(bytes.data(), bytes.size()));
        else if (files::FontFormat(bytes.data(), bytes.size()) != format)
            r->Error(wide, wide + L" is not a ." + format + L" file");
        else if (const std::wstring family = fonts::FamilyOf(bytes.data(), bytes.size()); family.empty())
            r->Error(wide, wide + L": DirectWrite reads no font family from it");
        else
            r->Note(wide, wide + L" holds the font family " + family);
    }
    // Pictures for <picture> settings: each one a value names, and a picture Windows decodes; it is
    // decoded only when AnimeLogon imports the package, as the person importing it.
    for (const auto &[name, bytes] : c.pictures) {
        const std::wstring wide = FromUtf8(name);
        std::wstring id;
        package::IsPictureEntry(name, &id);
        carried.insert(id);
        if (!namedFonts.count(id)) r->Error(wide, wide + L" is not used: no value in theme.xml names " + id);
        image::Picture p;
        std::wstring problem;
        if (image::DecodeImage(bytes.data(), bytes.size(), files::kMaxPictureSide, &p, &problem) != image::Status::Ok)
            r->Error(wide, wide + L" is not a picture Windows decodes: " + problem);
        else
            r->Note(wide, wide + Format(L" is a picture of %dx%d, decoded only when AnimeLogon imports the package", p.width, p.height));
    }
    for (const std::wstring &id : namedFonts)
        if (!carried.count(id))
            r->Note(L"theme.xml", L"theme.xml names the library file " + id + L", which the package does not carry: a PC whose "
                                   L"library lacks it draws that text in the default font, or shows no picture there");

    // The layers' shapes: exactly those its <layer>s name, each a picture Windows decodes.
    const std::vector<std::wstring> namedFiles = theme::PackageFiles(t);
    for (const std::wstring &file : namedFiles) {
        if (!theme::IsPackageShapeRef(file)) continue;
        const auto found = c.shapes.find(ToUtf8(file));
        if (found == c.shapes.end()) {
            r->Error(L"theme.xml", L"theme.xml names " + file + L", which is missing");
            continue;
        }
        files::Shape shape;
        std::vector<uint8_t> kept;
        std::wstring problem;
        if (image::DecodeShape(found->second.data(), found->second.size(), &kept, nullptr, &shape, &problem) != image::Status::Ok)
            r->Error(file, file + L" is not a picture Windows decodes: " + problem);
        else r->Note(file, file + Format(L" is a shape of %dx%d, laid over the whole of the wallpaper", shape.width, shape.height));
    }
    for (const auto &[name, bytes] : c.shapes)
        if (std::find(namedFiles.begin(), namedFiles.end(), FromUtf8(name)) == namedFiles.end())
            r->Error(FromUtf8(name), FromUtf8(name) + L" is not used: no <layer> of theme.xml names it");
    if (!t.layers.empty() && !namesWallpaper)
        r->Note(L"theme.xml", L"its layers are not drawn: the wallpaper \"" + t.wallpaper + L"\" takes none");

    std::vector<std::wstring> named;
    for (const std::wstring &file : namedFiles)
        if (theme::IsPackageComponentRef(file)) named.push_back(file);
    for (const auto &[name, bytes] : c.xml)
        if (name != "theme.xml" && std::find(named.begin(), named.end(), FromUtf8(name)) == named.end())
            r->Error(FromUtf8(name), FromUtf8(name) + L" is not used by theme.xml");
    for (const auto &[name, bytes] : c.packed)
        if (std::find(named.begin(), named.end(), FromUtf8(name)) == named.end())
            r->Error(FromUtf8(name), FromUtf8(name) + L" is not used by theme.xml");
    std::map<std::wstring, skin::Skin> components;
    for (const std::wstring &file : named) {
        if (theme::IsPackageFormat2Ref(file)) {
            // Its own archive, checked as an .alcomp imported on its own would be.
            const auto packed = c.packed.find(ToUtf8(file));
            if (packed == c.packed.end()) {
                r->Error(L"theme.xml", L"theme.xml names " + file + L", which is missing");
                continue;
            }
            package::Reader inner;
            if (!inner.OpenBytes(packed->second, &why)) {
                r->Error(file, why);
                continue;
            }
            Files files;
            bool read = true;
            for (const package::Entry &e : inner.Entries()) {
                std::vector<uint8_t> bytes;
                if (!inner.Read(e, package::kMaxPartBytes, &bytes, &why)) {
                    r->Error(file, why);
                    read = false;
                    break;
                }
                files[e.name] = std::move(bytes);
            }
            if (!read) continue;
            Report own;
            std::wstring ownSummary;
            std::shared_ptr<alc::Component> parsed;
            CheckFormat2Files(files, &own, &ownSummary, &parsed);
            if (parsed) CheckPackedManifest(files, *parsed, &own);
            r->Take(file, own);
            if (parsed && !own.Refused()) components[file] = skin::FromFormat2(parsed, L"");
            continue;
        }
        const auto found = c.xml.find(ToUtf8(file));
        if (found == c.xml.end()) {
            r->Error(L"theme.xml", L"theme.xml names " + file + L", which is missing");
            continue;
        }
        skin::Skin parsed;
        if (!skin::Parse(found->second, &parsed, &why)) r->Error(file, why);
        else components[file] = std::move(parsed);
    }

    for (const theme::Instance &i : t.components) {
        skin::Skin builtIn;
        const skin::Skin *s = BuiltInComponent(i.ref, &builtIn) ? &builtIn : nullptr;
        if (!s) {
            const auto found = components.find(i.ref);
            if (found == components.end()) continue;  // already said
            s = &found->second;
        }
        // A built-in component's values under the keys AnimeLogon 1.0 kept them under are read under
        // its own, as the lock screen reads them.
        for (const auto &[key, value] : Migrated(i.ref, i.sets))
            if (!skin::Accepts(*s, key, value))
                r->Error(L"theme.xml", L"component \"" + i.id + L"\" sets " + key + L"=\"" + value + L"\", which " + i.ref +
                                           L" does not take (it would be ignored)");
    }
    *summary = Format(L"theme \"%s\", %zu component(s)", t.name.c_str(), t.components.size()) +
               (t.layers.empty() ? std::wstring() : Format(L", %zu layer(s)", t.layers.size()));
}

// --- format 2 components ----------------------------------------------------------------------

// A format 2 component's files by their names in an .alcomp: from the archive, or from the folder
// (component.alc, assets/..., lib/<name>.lua and the files it imports). `path` is the archive, the
// folder, or a component.alc standing for its folder.
bool Format2Files(const fs::path &path, Files *files, Report *r) {
    std::wstring why;
    if (_wcsicmp(path.extension().c_str(), L".alcomp") == 0) {
        package::Reader reader;
        if (!reader.Open(path.wstring(), &why)) {
            r->Error(L"", why);
            if (reader.Compressed()) r->Note(L"", L"an .alcomp must be a zip of stored entries: pack its folder with alc pack");
            return false;
        }
        for (const package::Entry &e : reader.Entries()) {
            std::vector<uint8_t> bytes;
            if (!reader.Read(e, package::kMaxPartBytes, &bytes, &why)) {
                r->Error(FromUtf8(e.name), why);
                return false;
            }
            (*files)[e.name] = std::move(bytes);
        }
        return true;
    }
    std::error_code ec;
    const bool folderGiven = fs::is_directory(path, ec);
    const fs::path folder = folderGiven ? path : fs::absolute(path, ec).parent_path();
    for (auto it = fs::recursive_directory_iterator(folder, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (IsAuthorsOwn(it->path())) {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        const std::wstring rel = fs::relative(it->path(), folder, ec).generic_wstring();
        std::string name;
        for (wchar_t c : rel) name.push_back(c >= 0x20 && c <= 0x7E ? (char)c : '?');
        package::Kind kind;
        if (package::Classify(name, &kind) && kind == package::Kind::Manifest) {
            r->Error(L"manifest.json", L"manifest.json is written when the component is packed, from what component.alc says: a "
                                       L"component's folder holds none (take it out)");
            continue;
        }
        if (!package::Classify(name, &kind) || (kind != package::Kind::Alc && kind != package::Kind::Part && kind != package::Kind::Preview))
            continue;  // the folder may hold notes and sources besides
        if (kind == package::Kind::Alc && !folderGiven) continue;  // the file given stands for it
        std::string bytes;
        if (!ReadFile(it->path(), package::kMaxPartBytes, &bytes)) {
            r->Error(FromUtf8(name), FromUtf8(name) + L" cannot be read");
            return false;
        }
        (*files)[name] = std::vector<uint8_t>(bytes.begin(), bytes.end());
    }
    if (!folderGiven) {
        std::string bytes;
        if (!ReadFile(path, alc::kMaxBytes, &bytes)) {
            r->Error(L"component.alc", L"component.alc cannot be read, or is larger than 512 KB");
            return false;
        }
        files->insert_or_assign("component.alc", std::vector<uint8_t>(bytes.begin(), bytes.end()));
    }
    return true;
}

void CheckReadComponent(const Files &files, const std::shared_ptr<alc::Component> &c, Report *r, std::wstring *summary);

// A file of a format 2 component as text, without the byte order mark the reader passes over, so that
// its columns are the reader's.
std::wstring TextOfFile(const std::vector<uint8_t> &bytes) {
    std::string utf8(bytes.begin(), bytes.end());
    if (utf8.compare(0, 3, "\xEF\xBB\xBF") == 0) utf8.erase(0, 3);
    return FromUtf8(utf8);
}

// Checks a format 2 component's files (by their names in an .alcomp) as the importer would, and
// says what it is; `out` (optional) receives it when it reads.
//
// What the reader refuses is set aside and the rest read again (recovery.h), up to kMostRefusals
// refusals, so an author sees each mistake at once. Once the rest reads, the checks that follow
// still run on what was read, and only the errors they find are kept: their notes would describe a
// component with parts missing.
void CheckFormat2Files(const Files &files, Report *r, std::wstring *summary, std::shared_ptr<alc::Component> *out) {
    constexpr int kMostRefusals = 20, kMostReadings = 64;
    const auto alcFile = files.find("component.alc");
    if (alcFile == files.end()) return r->Error(L"component.alc", L"there is no component.alc");
    std::map<std::wstring, std::wstring> setAside;  // the .alc files with parts set aside, by name
    const alc::Imports imports = [&files, &setAside](const std::wstring &name, std::string *utf8, std::wstring *said) {
        if (const auto mended = setAside.find(name); mended != setAside.end()) {
            *utf8 = ToUtf8(mended->second);
            return true;
        }
        const auto it = files.find(ToUtf8(name));
        if (it == files.end()) {
            if (said) *said = L"there is no such file beside component.alc";
            return false;
        }
        utf8->assign(it->second.begin(), it->second.end());
        return true;
    };
    Recovery recovery;
    std::shared_ptr<alc::Component> c;
    std::vector<Diagnostic> refused;
    int refusals = 0;
    for (int reading = 0;; ++reading) {
        auto read = std::make_shared<alc::Component>();
        std::wstring why;
        alc::ParseFailure failure;
        const auto main = setAside.find(L"component.alc");
        const std::string text = main != setAside.end() ? ToUtf8(main->second) : std::string(alcFile->second.begin(), alcFile->second.end());
        if (alc::Parse(text, read.get(), &why, imports, nullptr, &failure)) {
            c = std::move(read);
            break;
        }
        const std::wstring file = failure.file.empty() ? L"component.alc" : failure.file;
        const auto bytes = files.find(ToUtf8(file));
        if (bytes == files.end() || failure.line <= 0) {
            // Said of no place that can be set aside: the last thing said.
            if (failure.line > 0) {
                refused.push_back({Severity::Error, file, failure.line, failure.column, failure.message});
            } else if (!recovery.Echoes(file, L"", 0, 0, why)) {
                Report one;  // which takes a place written into the words out of them
                one.Error(L"component.alc", why);
                refused.insert(refused.end(), one.items().begin(), one.items().end());
            }
            break;
        }
        if (!setAside.count(file)) setAside[file] = TextOfFile(bytes->second);
        std::wstring &written = setAside[file];
        const bool again = std::any_of(refused.begin(), refused.end(), [&](const Diagnostic &d) {
            return d.file == file && d.line == failure.line && d.column == failure.column && d.message == failure.message;
        });
        if (!again && !recovery.Echoes(file, written, failure.line, failure.column, failure.message)) {
            refused.push_back({Severity::Error, file, failure.line, failure.column, failure.message});
            ++refusals;
        }
        if (refusals >= kMostRefusals || reading + 1 >= kMostReadings) break;
        if (!recovery.SetAside(file, &written, failure.line, failure.column, failure.message)) break;
    }
    // In the order of the files and their lines, whatever order the reader came to them in.
    std::stable_sort(refused.begin(), refused.end(), [](const Diagnostic &x, const Diagnostic &y) {
        if (x.file != y.file) return x.file == L"component.alc" || (y.file != L"component.alc" && x.file < y.file);
        return x.line != y.line ? x.line < y.line : x.column < y.column;
    });
    for (const Diagnostic &d : refused) r->AddAt(d.severity, d.file, d.line, d.column, d.message);
    if (!c) return;
    if (!recovery.any()) {
        CheckReadComponent(files, c, r, summary);
        if (out) *out = c;
        return;
    }
    Report rest;
    std::wstring unused;
    CheckReadComponent(files, c, &rest, &unused);
    for (const Diagnostic &d : rest.items())
        // A file beside component.alc may be one an <import> set aside named.
        if (d.severity == Severity::Error && d.message.find(L"which does not import it") == std::wstring::npos)
            r->AddAt(d.severity, d.file, d.line, d.column, d.message);
}

// The checks of a component that reads, beyond its reading: its files, its scripts, its addresses, and
// what it is, in `summary`.
void CheckReadComponent(const Files &files, const std::shared_ptr<alc::Component> &c, Report *r, std::wstring *summary) {
    std::wstring why;
    for (const auto &[name, bytes] : files)
        if (alc::IsImportName(FromUtf8(name)) && std::find(c->imports.begin(), c->imports.end(), FromUtf8(name)) == c->imports.end())
            r->Error(FromUtf8(name), FromUtf8(name) + L" is beside component.alc, which does not import it: the import refuses it");
    size_t images = 0, sounds = 0;
    // A Lottie animation drawn here, as the import draws it in the sandboxed renderer.
    const LottieBaker lottie = [](const std::vector<uint8_t> &json, int side, Animation *into, std::wstring *problem) {
        std::lock_guard<std::mutex> hold(LottieLock());
        scene::LottieFrames f;
        if (!scene::DrawLottie(json, side, &f, problem)) return false;
        into->frames = std::move(f.frames);
        into->delays = std::move(f.delays);
        into->segments = std::move(f.segments);
        return true;
    };
    std::map<std::wstring, Animation> decoded;  // the images, for what the markup plays of them
    for (const auto &[name, bytes] : files) {
        const std::wstring wide = FromUtf8(name);
        // A sound is decoded as it is imported, by Windows' own decoders, and must last no longer than
        // alc::kMaxSoundSeconds; here it is only counted.
        if (alc::IsSoundPath(wide)) {
            if (bytes.empty()) r->Error(wide, wide + L" is empty");
            ++sounds;
            continue;
        }
        if (!alc::IsImagePath(wide)) continue;
        Animation a;
        if (!DecodeFrames(wide, bytes, &a, &why, lottie, LottieSide(alc::ImageShare(*c, wide)))) {
            r->Error(wide, wide + L" " + why);
            continue;
        }
        ++images;
        if (a.frames.size() > 1) {
            int total = 0;
            for (int d : a.delays) total += d;
            r->Note(wide, Format(L"%s plays %zu frames at %dx%d, %.2f seconds round", wide.c_str(), a.frames.size(), a.frames[0].width,
                                 a.frames[0].height, total / 1000.0));
            std::wstring parts;
            for (const alc::Segment &s : a.segments)
                parts += Format(L"%s\"%s\" (frames %zu to %zu)", parts.empty() ? L"" : L", ", s.name.c_str(), s.first, s.last);
            if (!parts.empty()) r->Note(wide, wide + L" names the parts " + parts);
        } else if (alc::IsLottiePath(wide)) {
            r->Note(wide, wide + L" is a Lottie animation shorter than a frame: it shows still");
        }
        decoded.emplace(wide, std::move(a));
    }
    // Images the markup names outright must be there; a name built from data is checked when drawn.
    // Sounds are always named outright.
    bool plays = false;
    std::function<void(const std::vector<alc::Node> &)> scan = [&](const std::vector<alc::Node> &nodes) {
        for (const alc::Node &n : nodes) {
            if (n.kind == alc::Node::Kind::Element && n.name == L"image")
                if (const alc::Attribute *src = n.Find(L"src");
                    src && src->kind == alc::Attribute::Kind::Literal && !files.count(ToUtf8(src->literal)))
                    r->Error(L"component.alc", L"<image src=\"" + src->literal + L"\"> names an asset that is not there");
            // A part named outright must be one the image has; a still image plays nothing.
            if (n.kind == alc::Node::Kind::Element && n.name == L"image")
                if (const alc::Attribute *src = n.Find(L"src"), *segment = n.Find(L"segment");
                    src && segment && src->kind == alc::Attribute::Kind::Literal && segment->kind == alc::Attribute::Kind::Literal)
                    if (const auto image = decoded.find(src->literal); image != decoded.end()) {
                        skin::Segment s;
                        skin::ParseSegment(segment->literal, &s);
                        const bool named = std::any_of(image->second.segments.begin(), image->second.segments.end(),
                                                       [&](const alc::Segment &p) { return p.name == s.name; });
                        if (image->second.frames.size() < 2)
                            r->Note(L"component.alc", L"<image src=\"" + src->literal + L"\"> is a still image: its segment plays nothing");
                        else if (s.kind == skin::Segment::Kind::Name && !named)
                            r->Error(L"component.alc", L"<image src=\"" + src->literal + L"\" segment=\"" + segment->literal +
                                                           L"\">: the image has no part of that name");
                    }
            if (n.kind == alc::Node::Kind::Element && (n.name == L"sound" || n.name == L"button"))
                if (const alc::Attribute *a = n.Find(n.name == L"sound" ? L"src" : L"sound"); a && a->kind == alc::Attribute::Kind::Literal) {
                    plays = true;
                    if (!files.count(ToUtf8(a->literal)))
                        r->Error(L"component.alc", L"<" + n.name + L" " + a->name + L"=\"" + a->literal + L"\"> names a sound that is not there");
                }
            scan(n.children);
            for (const auto &b : n.branches) scan(b);
            scan(n.otherwise);
        }
    };
    scan(c->markup);
    // Ready-made groups: by convention in <properties>, where every component's shadows and
    // reflections are found in the same place; and named by a panel's extend, without which
    // AnimeLogon draws nothing with them and only the component's own markup reads them.
    std::set<std::wstring> extended;
    std::function<void(const std::vector<alc::Node> &)> extends = [&](const std::vector<alc::Node> &nodes) {
        for (const alc::Node &n : nodes) {
            const bool panel = n.name == L"div";
            if (const alc::Attribute *x = n.kind == alc::Node::Kind::Element && panel ? n.Find(L"extend") : nullptr) {
                std::wistringstream words(x->literal);
                for (std::wstring id; words >> id;) extended.insert(id);
            }
            extends(n.children);
            for (const auto &b : n.branches) extends(b);
            extends(n.otherwise);
        }
    };
    extends(c->markup);
    for (const alc::Group &g : c->groups) {
        if (g.preset == alc::Preset::None) continue;
        const std::wstring tag =
            L"<" + std::wstring(alc::PresetName(g.preset)) + (g.id != alc::PresetName(g.preset) ? L" id=\"" + g.id + L"\"" : L"") + L"/>";
        if (!g.properties && g.preset != alc::Preset::Animation)
            r->Note(L"component.alc", tag + L" is outside <properties>: ready-made shadows, reflections and backdrops go in <properties> by "
                                            L"convention, so that they show under Properties as every component's do");
        if (!extended.count(g.id))
            r->Warning(L"component.alc", tag + L" is named by no panel's extend: AnimeLogon draws nothing with it, and only the "
                                               L"component's markup reads it");
    }
    // The component library: its kind, and the picture it shows in place of drawing it.
    if (c->category.empty())
        r->Note(L"component.alc", L"<meta> gives no category: the component library lists it under Other");
    else if (!IsComponentCategory(c->category))
        r->Warning(L"component.alc", L"category \"" + c->category +
                                         L"\" is not one this version knows (time, weather, media, tasks, system, text, picture, "
                                         L"control): the component library lists it under Other");
    if (!c->preview.empty() && !decoded.count(c->preview))
        r->Error(L"component.alc", L"<meta preview=\"" + c->preview + L"\"> names an image that is not there");
    const alc::Reads reads = alc::Instance(c, {}).reads();
    std::wstring what;
    auto add = [&](bool yes, const wchar_t *word) {
        if (yes) what += (what.empty() ? L"" : L", ") + std::wstring(word);
    };
    add(reads.seconds, L"seconds");
    add(reads.battery, L"the battery");
    add(reads.media, L"what is playing");
    add(reads.session, L"the session");
    add(reads.audio, L"the sound playing");
    add(reads.system, L"the volume and brightness");
    add(reads.machine, L"how busy the machine is");
    add(reads.uptime, L"how long Windows has been running");
    add(reads.restart, L"whether a restart waits to finish updates");
    add(reads.network, L"the network");
    add(reads.keyboard, L"the keyboard");
    add(reads.store, L"its store");
    add(reads.cover, L"the cover of what is playing (Media.cover)");
    add(reads.picture, L"the signed-in person's account picture (User.picture)");
    add(reads.notifications, L"the signed-in person's notifications (Notifications.*)");
    add(reads.calendar, L"their next calendar event (Calendar.*)");
    add(reads.focus, L"Focus and Do not disturb (Focus.*)");
    *summary = Format(L"format 2 component \"%s\", %zu setting(s), %zu image(s)", c->name.c_str(), c->settings.size(), images);
    if (sounds) *summary += Format(L", %zu sound(s)", sounds);
    if (!what.empty()) *summary += L"; reads " + what;
    // What the AnimeLogon app lists before it is installed (capabilities.h), in English: one line each.
    static const std::map<std::string, std::wstring> kListed = {
        {"media", L"what is playing in the signed-in person's session"},
        {"cover", L"the cover of what is playing"},
        {"picture", L"the signed-in person's account picture"},
        {"notifications", L"the signed-in person's notifications"},
        {"calendar", L"the signed-in person's next calendar event"},
        {"focus", L"whether Focus or Do not disturb is on"},
        {"media_control", L"controls what is playing"},
        {"volume", L"changes the system volume"},
        {"brightness", L"changes the built-in display's brightness"},
        {"keys", L"takes keys"},
        {"sounds", L"plays sounds"},
        {"feed", L"data shared on the Feed page"},
        {"backend", L"runs a background script"},
        {"network", L"connects to the internet:"},
        {"network_lan", L"connects to the local network:"},
        {"network_loopback", L"connects to programs on this computer:"},
        {"network_feed", L"connects to an address the person fills in:"},
        {"secret", L"uses tokens the person fills in:"},
        {"call", L"may be called by any program in a signed-in session:"},
        {"events", L"sends events any program in a signed-in session can listen to:"},
        {"frontend", L"runs an interface script"},
    };
    std::wstring listed;
    for (const alc::Capability &cap : alc::CapabilitiesOf(*c)) {
        const auto about = kListed.find(cap.id);
        std::wstring line = about == kListed.end() ? FromUtf8(cap.id) : about->second;
        for (size_t i = 0; i < cap.details.size(); ++i) {
            // A detail is "<address>\t<words>" or "<key>\t<words>", or the author's words alone.
            std::wstring d = cap.details[i];
            const size_t tab = d.find(L'\t');
            d = tab != std::wstring::npos ? d.substr(0, tab) + L" (" + d.substr(tab + 1) + L")" : L"(" + d + L")";
            line += (i ? L", " : L" ") + d;
        }
        listed += (listed.empty() ? L"" : L"; ") + line;
    }
    if (!listed.empty()) r->Note(L"", L"the install confirmation lists: " + listed);
    // Its scripts and modules compile, as the import requires; nothing runs here.
    std::vector<std::pair<std::wstring, std::string>> libs;
    for (const auto &[name, bytes] : files)
        if (name.compare(0, 4, "lib/") == 0) libs.emplace_back(FromUtf8(name), std::string(bytes.begin(), bytes.end()));
    if (!scriptcheck::Compiles(*c, libs, &why)) {
        std::wstring file = L"component.alc";
        for (const auto &[name, text] : libs)
            if (why.compare(0, name.size() + 19, name + L" does not compile: ") == 0) file = name;
        r->Error(file, why);
    }
    if (c->backend) {
        r->Note(L"component.alc", c->network.empty()
                                      ? L"it has a backend: it runs, sandboxed, while a lock screen or the start-up screen shows it, without network"
                                      : L"it has a backend: it runs, sandboxed, while a lock screen or the start-up screen shows it; on a "
                                        L"lock screen it may reach the addresses <permissions> declares (fetch, ws.connect), never on the "
                                        L"start-up screen");
        // Functions the markup calls that the script does not define, as far as reading it shows.
        const std::set<std::wstring> defined = scriptcheck::Defined(c->backend->source);
        for (const std::wstring &name : scriptcheck::Called(*c))
            if (!defined.count(name))
                r->Warning(L"component.alc", L"the markup calls Service." + name +
                                                 L", which the backend script does not seem to define (a call of it answers \"undefined\")");
    }
    if (c->frontend) {
        r->Note(L"component.alc", L"it has a frontend script: each placement's runs, sandboxed, while the lock screen or the start-up screen shows it");
        // Variables the markup reads that the script never seems to set: nil until it does. A local of
        // that name is the likeliest mistake, as the markup sees only the script's globals.
        const std::set<std::wstring> globals = luascan::Globals(c->frontend->source);
        const std::set<std::wstring> locals = luascan::Locals(c->frontend->source);
        for (const std::wstring &name : c->variables) {
            if (globals.count(name)) continue;
            if (locals.count(name))
                r->Warning(L"component.alc", L"the markup reads " + name + L", which the frontend script declares local: the markup reads only "
                                                 L"its globals, so it is always nil there");
            else
                r->Warning(L"component.alc", L"the markup reads " + name + L", which the frontend script does not seem to set: it reads as nil "
                                                 L"until the script sets it");
        }
        // The methods it may call beyond those that need nothing declared, as <permissions> declares;
        // and those it writes out that <permissions> does not declare, which fail where they run.
        std::wstring may;
        const std::set<std::wstring> calls = luascan::DottedCalls(c->frontend->source);
        for (const std::wstring &method : alc::MethodNames()) {
            std::wstring refused;
            const bool allowed = alc::MayCall(*c, method, &refused);
            if (allowed && c->permissions.Needs(method)) may += (may.empty() ? L"" : L", ") + method;
            if (!allowed && calls.count(method))
                r->Warning(L"component.alc", L"the frontend script calls " + method + L"(), which fails there: " + refused);
        }
        if (!may.empty()) r->Note(L"component.alc", L"its frontend script may call " + may + L" (what <permissions> declares)");
    }
    if (!c->feed.empty()) {
        // What the person fills in on the Feed page, as the page lists it.
        static const wchar_t *const kKinds[] = {L"list", L"text", L"number", L"toggle", L"choice", L"date",
                                                L"time", L"place", L"status", L"note", L"secret", L"host"};
        std::wstring modules;
        size_t notesOnly = 0;
        for (const alc::FeedModule &m : c->feed) {
            if (m.kind == alc::ModuleKind::Note) {
                ++notesOnly;
                continue;
            }
            std::wstring one = m.id + L" (" + kKinds[(int)m.kind];
            if (m.kind == alc::ModuleKind::List) {
                std::wstring fields;
                for (const alc::FeedModule &f : m.fields) fields += (fields.empty() ? L"" : L", ") + f.id;
                one += L" of " + fields;
            }
            if (m.readonly || m.kind == alc::ModuleKind::Status) one += L", the component's to fill";
            modules += (modules.empty() ? L"" : L"; ") + one + L")";
        }
        r->Note(L"component.alc", L"its data on the Feed page: " + (modules.empty() ? std::wstring(L"notes only") : modules) +
                                      (notesOnly ? Format(L"; %zu note(s)", notesOnly) : L"") +
                                      L". What is filled in there is shared by every person on the computer and shows on the start-up "
                                      L"screen too");
    }
    // Keys the markup reads from the Feed and the Store that neither <feed> nor <store> declares:
    // nothing can write them, so they always read as nil.
    {
        std::set<std::wstring> read;  // as written: Feed.<id> or Store.<key>
        for (const expr::Expression &e : c->expressions)
            for (const std::wstring &path : e.paths())
                for (const wchar_t *root : {L"Feed.", L"Store."}) {
                    const size_t n = wcslen(root);
                    if (path.compare(0, n, root) == 0) read.insert(path.substr(0, path.find(L'.', n)));
                }
        for (const alc::Setting &s : c->settings)
            if (!s.from.empty()) read.insert(s.from.substr(0, s.from.find(L'.', 5)));
        for (const alc::FeedModule &m : c->feed) read.erase(L"Feed." + m.id);
        for (const alc::Entry &e : c->store) read.erase(L"Store." + e.id);
        for (const std::wstring &name : read)
            r->Warning(L"component.alc", L"the markup reads " + name + L", which neither <feed> nor <store> declares: it is always nil");
    }
    // The addresses it declares keep to the rules, public suffixes and all, as the import requires.
    if (!netallow::CheckComponent(*c, &why)) r->Error(L"component.alc", why);
    if (!c->network.empty() && !alc::HasBackend(*c))
        r->Warning(L"component.alc", L"it declares <http> or <websocket> addresses but has no backend or <fetch>: only a backend's fetch "
                                         L"and ws.connect, and <fetch>, reach the network");
    // What it fetches, as AnimeLogon's own backend program fetches it.
    for (const alc::Source &src : c->sources) {
        static const wchar_t *const kKinds[] = {L"JSON", L"text", L"XML", L"an RSS or Atom feed", L"an iCalendar file", L"a picture"};
        const double every = src.every;
        const std::wstring often = every >= 86400 && std::fmod(every, 86400) == 0 ? Format(L"%gd", every / 86400)
                                   : every >= 3600 && std::fmod(every, 3600) == 0  ? Format(L"%gh", every / 3600)
                                                                                   : Format(L"%gm", every / 60);
        // Where what it fetched goes: its variable, its handler, the backend script.
        std::wstring to;
        if (src.variable) to = L"read as " + src.id;
        if (!src.handler.empty()) to += (to.empty() ? L"given to " : L" and given to ") + src.handler;
        if (to.empty()) to = L"read by the backend script with Fetch." + src.id + L".of(instance)";
        std::wstring line = L"its <fetch> " + src.id + L" fetches " + kKinds[(int)src.kind] + L" from " + src.url + L" every " + often +
                            L" while a person's lock screen is up (never on the start-up screen), " + to;
        if (alc::UsesSettings(src)) line += L", once for each different setting among the placements (each placement reads its own)";
        r->Note(L"component.alc", line + L"; Fetch." + src.id + L" says when it was updated and checked, and why it failed");
    }
    // Its namespace, as a program that calls it needs to know it.
    for (const alc::Namespace::Action &a : c->space.actions)
        r->Note(L"component.alc", L"`animelogon.exe call " + c->space.name + L" " + a.name + L" <text>` calls its backend's Service." +
                                      a.handler + L" while it runs (on a lock screen or the start-up screen that shows it), and prints what "
                                                  L"it answers");
    for (const alc::Namespace::Event &e : c->space.events)
        r->Note(L"component.alc", L"its backend may send Events." + e.name + L"(text), which `animelogon.exe listen " + c->space.name + L" " +
                                      e.name + L"` prints");
    if (c->backend)
        for (const alc::Namespace::Action &a : c->space.actions)
            if (!scriptcheck::Defined(c->backend->source).count(a.handler))
                r->Warning(L"component.alc", L"the action " + a.name + L" calls Service." + a.handler +
                                                 L", which the backend script does not seem to define (a call of it fails with \"undefined\")");
    if (plays)
        r->Note(L"component.alc", L"it plays sounds, heard only where the AnimeLogon app lets components make sound (off until switched "
                                      L"on); each is decoded as it is imported and may last 10 seconds");
    if (!c->keys.empty()) {
        std::wstring keys;
        for (const alc::KeyTake &k : c->keys) keys += (keys.empty() ? L"" : L", ") + k.key;
        r->Note(L"component.alc", L"it takes the key(s) " + keys +
                                      L" on the lock screen: one key press in all each time the screen comes up goes to a component");
    }
}

bool HasFile(const fs::path &folder, const wchar_t *name) {
    std::error_code ec;
    return fs::is_regular_file(folder / name, ec);
}

// A packed component's manifest.json, which the import requires and compares with the component it
// reads (alctext.h CheckManifest).
void CheckPackedManifest(const Files &files, const alc::Component &c, Report *r) {
    const auto alcFile = files.find("component.alc");
    const auto manifest = files.find("manifest.json");
    if (alcFile == files.end()) return;
    if (manifest == files.end())
        return r->Error(L"manifest.json", L"the package has no manifest.json, which packing writes into it: the import refuses it (pack "
                                          L"the component's folder with alc pack)");
    std::wstring why;
    if (!alc::CheckManifest(c, std::string_view((const char *)alcFile->second.data(), alcFile->second.size()),
                            std::string_view((const char *)manifest->second.data(), manifest->second.size()), &why))
        r->Error(L"manifest.json", why + L": the import refuses the package (pack it again with alc pack)");
}

}  // namespace

std::mutex &LottieLock() {
    static std::mutex lock;
    return lock;
}

Result CheckEdited(const fs::path &folder, const std::map<std::string, std::string> &edited) {
    Result result;
    result.path = folder.wstring();
    result.kind = Kind::Component;
    result.format = 2;
    Files files;
    if (!Format2Files(folder, &files, &result.report)) return result;
    for (const auto &[name, text] : edited) {
        const auto it = files.find(name);
        if (it != files.end()) it->second.assign(text.begin(), text.end());
    }
    CheckFormat2Files(files, &result.report, &result.summary);
    return result;
}

Result Check(const fs::path &path) {
    Result result;
    result.path = path.wstring();
    Report *r = &result.report;
    std::error_code ec;
    const std::wstring ext = path.extension().wstring();
    const bool folder = fs::is_directory(path, ec);
    if (!folder && !fs::exists(path, ec)) {
        r->Error(L"", L"there is no such file or folder");
        return result;
    }
    if (IsPlugin(path)) return CheckPlugin(path);
    if (_wcsicmp(ext.c_str(), L".alc") == 0 || _wcsicmp(ext.c_str(), L".alcomp") == 0 || (folder && HasFile(path, L"component.alc"))) {
        result.kind = Kind::Component;
        result.format = 2;
        Files files;
        std::shared_ptr<alc::Component> parsed;
        if (Format2Files(path, &files, r)) CheckFormat2Files(files, r, &result.summary, &parsed);
        if (parsed && _wcsicmp(ext.c_str(), L".alcomp") == 0) CheckPackedManifest(files, *parsed, r);
    } else if (folder || path.filename() == L"theme.xml") {
        // A theme.xml is checked with the folder it is in, as the package it belongs to.
        const fs::path dir = folder ? path : fs::absolute(path, ec).parent_path();
        if (folder && !HasFile(dir, L"theme.xml")) {
            r->Error(L"", L"the folder holds none of component.alc, theme.xml and plugin.xml");
            return result;
        }
        result.kind = Kind::Theme;
        result.format = 1;
        Contents c;
        if (FromFolder(dir, &c, r)) CheckContents(c, r, &result.summary);
    } else if (_wcsicmp(ext.c_str(), L".altheme") == 0) {
        result.kind = Kind::Theme;
        result.format = 1;
        Contents c;
        if (FromArchive(path, &c, r)) CheckContents(c, r, &result.summary);
    } else {
        result.kind = Kind::Component;
        result.format = 1;
        const std::wstring file = path.filename().wstring();
        std::string bytes;
        skin::Skin s;
        std::wstring why;
        if (!ReadFile(path, xml::Limits{}.bytes, &bytes)) r->Error(file, file + L" cannot be read, or is larger than 64 KB");
        else if (!skin::Parse(bytes, &s, &why)) r->Error(file, why);
        else {
            size_t panels = 0;
            for (const xml::Element &e : s.document.children) panels += e.name == L"panel";
            result.summary = Format(L"component \"%s\", %zu setting(s), %zu panel(s)", s.name.c_str(), s.settings.size(), panels);
        }
    }
    return result;
}

Result Pack(const fs::path &folder, const fs::path &out) {
    Result result;
    result.path = folder.wstring();
    Report *r = &result.report;
    std::error_code ec;
    const std::wstring ext = out.extension().wstring();
    std::vector<package::Item> items;
    if (!fs::is_directory(folder, ec)) {
        r->Error(L"", L"only a folder is packed: a format 2 component's (with component.alc), a theme package's (with theme.xml) or a "
                      L"plugin's (with plugin.xml)");
        return result;
    }
    if (IsPlugin(folder)) return PackPlugin(folder, out);
    if (HasFile(folder, L"component.alc")) {
        result.kind = Kind::Component;
        result.format = 2;
        if (_wcsicmp(ext.c_str(), L".alcomp") != 0) {
            r->Error(L"", L"a component is packed into an .alcomp, not " + out.filename().wstring());
            return result;
        }
        Files files;
        std::shared_ptr<alc::Component> parsed;
        if (Format2Files(folder, &files, r)) CheckFormat2Files(files, r, &result.summary, &parsed);
        if (r->Refused() || !parsed) return result;
        // What the component says of itself, for whatever shows the package without reading it.
        const std::vector<uint8_t> &alcBytes = files.at("component.alc");
        const std::string manifest = alc::PackageManifest(*parsed, std::string_view((const char *)alcBytes.data(), alcBytes.size()));
        items.push_back({"manifest.json", L"", std::vector<uint8_t>(manifest.begin(), manifest.end())});
        for (auto &[name, bytes] : files) items.push_back({name, L"", std::move(bytes)});
    } else if (HasFile(folder, L"theme.xml")) {
        result.kind = Kind::Theme;
        result.format = 1;
        if (_wcsicmp(ext.c_str(), L".altheme") != 0) {
            r->Error(L"", L"a theme package is packed into an .altheme, not " + out.filename().wstring());
            return result;
        }
        Contents c;
        if (FromFolder(folder, &c, r)) CheckContents(c, r, &result.summary);
        if (r->Refused()) return result;
        for (const auto &[name, path] : c.files) items.push_back({name, path.wstring(), {}});
    } else {
        r->Error(L"", L"the folder holds none of component.alc, theme.xml and plugin.xml");
        return result;
    }
    fs::create_directories(fs::absolute(out, ec).parent_path(), ec);
    std::wstring why;
    if (!package::Write(items, out.wstring(), &why)) r->Error(L"", out.wstring() + L": " + why);
    return result;
}

std::vector<Result> CheckBuiltIns() {
    std::vector<Result> results;
    for (const std::wstring &id : BuiltInComponents()) {
        std::string source;
        if (!BuiltInSource(id, &source)) continue;
        Result result;
        result.path = id;
        result.kind = Kind::Component;
        result.format = 2;
        const Files files = {{"component.alc", std::vector<uint8_t>(source.begin(), source.end())}};
        std::shared_ptr<alc::Component> parsed;
        CheckFormat2Files(files, &result.report, &result.summary, &parsed);
        // A built-in component works without the network for now: AnimeLogon would have to ask before a
        // networked one is first added to a theme, as it asks before such a component is installed, and
        // it does not yet.
        if (parsed) {
            std::wstring what;
            if (!parsed->network.empty()) what = L"<http> or <websocket> addresses in <permissions>";
            else if (!parsed->sources.empty()) what = L"a <fetch>";
            for (const alc::FeedModule &m : parsed->feed)
                if (what.empty() && (m.kind == alc::ModuleKind::Secret || m.kind == alc::ModuleKind::Host))
                    what = L"a Feed <" + std::wstring(m.kind == alc::ModuleKind::Secret ? L"secret" : L"host") + L"> (" + m.id + L")";
            if (!what.empty())
                result.report.Error(L"component.alc", L"a built-in component may not use the network yet, and this one declares " + what +
                                                          L": AnimeLogon does not yet ask before a networked built-in component is added to a "
                                                          L"theme, as it asks before such a component is installed");
        }
        results.push_back(std::move(result));
    }
    return results;
}

bool BuiltInIsClean(const Result &result) {
    // What the install confirmation would list is said of any component that reads the person's data,
    // which a built-in one may need to (what is playing), and of one with data on the Feed page or
    // scripts, which a built-in one may have as any other; anything else is to be fixed.
    static const wchar_t *const kSaid[] = {L"the install confirmation lists", L"its data on the Feed page:", L"it has a backend:",
                                           L"it has a frontend script:", L"its frontend script may call "};
    for (const Diagnostic &d : result.report.items()) {
        if (d.severity != Severity::Note) return false;
        if (std::none_of(std::begin(kSaid), std::end(kSaid), [&](const wchar_t *said) { return d.message.rfind(said, 0) == 0; })) return false;
    }
    return true;
}

}  // namespace animelogon::checker
