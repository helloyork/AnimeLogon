// Plugins (skills/animelogon-plugins) as the parser checks and packs them: the manifest read by the
// reader AnimeLogon itself uses, a folder's files held to the sizes and SHA-256 values plugin.xml
// lists, an .alplugin checked as the settings app and its elevated helper check one before installing
// it, and the theme a plugin comes with (theme/) staged as installing the plugin stages it.
//
// The staging is the settings app's own (config/src/staging.cpp), which whatever links this library
// compiles in: parser.exe and the tests.
#include "checker.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <fstream>

#include "animelogon/package.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

#include "staging.h"

namespace animelogon::checker {
namespace fs = std::filesystem;

namespace {

constexpr const wchar_t *kManifest = L"plugin.xml";
constexpr const wchar_t *kTheme = L"theme/theme.xml";
constexpr const wchar_t *kComponents = L"components/";

bool EndsWithNoCase(const std::wstring &s, std::wstring_view suffix) {
    return s.size() >= suffix.size() && EqualsNoCase(std::wstring_view(s).substr(s.size() - suffix.size()), suffix);
}

// What begins with a dot in an author's folder is theirs (.alc\, .git\, .vscode\, .gitignore), as in
// a component's or a theme package's folder: passed over in a folder, refused in an archive.
bool IsAuthorsOwn(const fs::path &p) {
    const std::wstring n = p.filename().wstring();
    return !n.empty() && n[0] == L'.';
}

bool ReadAll(const fs::path &path, std::vector<uint8_t> *out, uint64_t limit) {
    std::error_code ec;
    const uintmax_t size = fs::file_size(path, ec);
    if (ec || size > limit) return false;
    std::ifstream in(path, std::ios::binary);
    out->resize((size_t)size);
    return (bool)in.read((char *)out->data(), (std::streamsize)out->size()) || out->empty();
}

// A plugin folder's files by their archive names ('/' between folders), but plugin.xml, plugin.sig
// and the author's own. False, with `why`, for a link or a name an archive could not hold.
bool FilesOf(const fs::path &dir, std::vector<std::pair<std::string, fs::path>> *out, std::wstring *why) {
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (IsAuthorsOwn(it->path())) {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_symlink(ec)) return *why = fs::relative(it->path(), dir, ec).generic_wstring() + L" is a link", false;
        if (!it->is_regular_file(ec)) continue;
        const std::wstring rel = fs::relative(it->path(), dir, ec).generic_wstring();
        if (rel == plugin::kManifestName || rel == plugin::kSignatureName) continue;
        for (wchar_t c : rel)
            if (c <= 32 || c > 126) return *why = rel + L": a plugin's file names are printable ASCII without spaces", false;
        out->emplace_back(ToUtf8(rel), it->path());
    }
    if (ec) return *why = L"cannot read the folder: " + FromUtf8(ec.message()), false;
    std::sort(out->begin(), out->end());
    return true;
}

// What the manifest says, as the warning before installing shows it.
std::wstring Describe(const plugin::Manifest &m) {
    std::wstring engines;
    for (const auto &[arch, exe] : m.engines) engines += (engines.empty() ? L"" : L", ") + arch + L" " + FromUtf8(exe);
    return L"plugin \"" + m.Name(L"en") + L"\" " + m.version + L" (" + m.id + L") by " + (m.author.empty() ? L"no one stated" : m.author) +
           Format(L", %dx%d, %zu setting(s), %zu part(s), %zu file(s); engines: ", m.width, m.height, m.settings.size(), m.parts.size(),
                  m.files.size()) +
           (engines.empty() ? L"none" : engines);
}

// Reads plugin.xml (`bytes`) into `m`: refused when the reader refuses it or it was made for another
// contract than this AnimeLogon speaks.
bool ReadManifest(const std::vector<uint8_t> &bytes, plugin::Manifest *m, Report *r) {
    std::wstring why;
    if (!plugin::ParseManifest(std::string_view((const char *)bytes.data(), bytes.size()), m, &why)) {
        r->Error(kManifest, why);
        return false;
    }
    if (m->contract != plugin::kContract) {
        r->Error(kManifest, Format(L"made for plugin contract %d; this AnimeLogon speaks contract %d", m->contract, plugin::kContract));
        return false;
    }
    return true;
}

bool ReadManifestFile(const fs::path &xml, plugin::Manifest *m, std::vector<uint8_t> *bytes, Report *r) {
    if (!ReadAll(xml, bytes, package::kMaxPluginManifestBytes)) {
        r->Error(kManifest, L"plugin.xml cannot be read, or is larger than 256 KB");
        return false;
    }
    return ReadManifest(*bytes, m, r);
}

// AnimeLogon on this architecture refuses a plugin with no engine for it.
void NeedEngine(const plugin::Manifest &m, Report *r) {
    if (m.engine.empty())
        r->Error(kManifest, std::wstring(L"no <engine> for ") + plugin::Architecture() + L": AnimeLogon on " + plugin::Architecture() +
                                L" refuses the plugin");
}

// A folder of this run's own under %TEMP%, or empty when none can be made.
std::wstring ScratchFolder() {
    wchar_t temp[MAX_PATH + 1];
    const DWORD n = GetTempPathW(MAX_PATH + 1, temp);
    if (!n || n > MAX_PATH) return L"";
    static unsigned made = 0;
    for (int tries = 0; tries < 16; ++tries) {
        const std::wstring dir = std::wstring(temp, n) + Format(L"animelogon-parser-%lu-%u", GetCurrentProcessId(), ++made);
        if (CreateDirectoryW(dir.c_str(), nullptr)) return dir;
    }
    return L"";
}

// The theme the .alplugin at `archive` comes with (theme/), staged as the settings app stages it when
// it installs the plugin (staging::PluginTheme), into a scratch folder removed afterwards. The settings
// app installs a plugin whose theme does not stage all the same, with a theme of the clock alone in its
// place, so its author would find out only on the lock screen: here it is refused, with the reason.
void CheckTheme(const std::wstring &archive, Report *r) {
    const std::wstring dir = ScratchFolder();
    if (dir.empty()) return r->Error(kTheme, L"no folder could be made under %TEMP% to stage the theme the plugin comes with in");
    // Staging reads the theme's pictures and fonts, which want COM on this thread; a thread that has
    // it already keeps what it has.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool has = false;
    const staging::Result staged = staging::PluginTheme(archive, dir, L"", &has);
    if (SUCCEEDED(com)) CoUninitialize();
    secure::RemoveTree(dir);
    if (!has) return;
    if (staged.ok) r->Note(kTheme, L"the theme the plugin comes with stages as installing the plugin stages it");
    else
        r->Error(kTheme, L"installing the plugin would leave out the theme it comes with, and give it the clock alone: " + staged.error);
}

// The components the .alplugin at `archive` brings to the component library (components/), staged as
// the settings app stages them when it installs or updates the plugin (staging::PluginComponents),
// into a scratch folder removed afterwards. The plugin is installed without them when they do not
// stage, so here that is refused, with the reason.
void CheckComponents(const std::wstring &archive, Report *r) {
    const std::wstring dir = ScratchFolder();
    if (dir.empty()) return r->Error(kComponents, L"no folder could be made under %TEMP% to stage the components the plugin brings in");
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool has = false;
    std::vector<std::wstring> names;
    const staging::Result staged = staging::PluginComponents(archive, dir, &names, &has);
    if (SUCCEEDED(com)) CoUninitialize();
    secure::RemoveTree(dir);
    if (!has) return;
    if (staged.ok) r->Note(kComponents, Format(L"the %zu component(s) the plugin brings to the component library stage as installing it stages them", names.size()));
    else r->Error(kComponents, L"installing the plugin would leave out the components it brings to the component library: " + staged.error);
}

// A plugin folder read as packing it would: plugin.xml and every file it lists, nothing else (but the
// author's own), each the size and SHA-256 listed. `items` receives the archive's entries.
bool FromFolder(const fs::path &dir, plugin::Manifest *m, std::vector<package::Item> *items, Report *r) {
    std::vector<uint8_t> xml;
    if (!ReadManifestFile(dir / kManifest, m, &xml, r)) return false;
    std::vector<std::pair<std::string, fs::path>> files;
    std::wstring why;
    if (!FilesOf(dir, &files, &why)) {
        r->Error(L"", why);
        return false;
    }
    items->push_back({"plugin.xml", L"", std::move(xml)});
    for (const auto &[name, path] : files) {
        const std::wstring wide = FromUtf8(name);
        const plugin::File *f = m->Find(name);
        if (!f) {
            r->Error(wide, wide + L" is not listed in plugin.xml's <files> (alc files prints the element for the folder)");
            continue;
        }
        std::vector<uint8_t> bytes;
        if (!ReadAll(path, &bytes, package::kMaxPluginFileBytes)) {
            r->Error(wide, wide + L" cannot be read, or is larger than 256 MB");
            continue;
        }
        if (bytes.size() != f->bytes || Sha256Of(bytes.data(), bytes.size()) != f->sha256)
            r->Error(wide, wide + L" is not the size and SHA-256 plugin.xml lists (alc files prints them again)");
        items->push_back({name, L"", std::move(bytes)});
    }
    for (const plugin::File &f : m->files)
        if (std::none_of(files.begin(), files.end(), [&](const auto &p) { return p.first == f.path; }))
            r->Error(kManifest, FromUtf8(f.path) + L" is listed in <files>, but is not in the folder");
    NeedEngine(*m, r);
    return !r->Refused();
}

// The plugin folder's entries (`items`) written as an .alplugin at `out`, then checked as the archive
// it is.
bool WriteArchive(const std::vector<package::Item> &items, const std::wstring &out, Report *r) {
    std::vector<uint8_t> bytes;
    std::wstring why;
    if (!package::WritePluginToMemory(items, &bytes, &why)) {
        r->Error(L"", L"cannot pack: " + why);
        return false;
    }
    std::error_code ec;
    fs::create_directories(fs::absolute(out, ec).parent_path(), ec);
    std::ofstream f(out, std::ios::binary | std::ios::trunc);
    if (!f.write((const char *)bytes.data(), (std::streamsize)bytes.size())) {
        r->Error(L"", L"cannot write " + out);
        return false;
    }
    return true;
}

void CheckArchiveFile(const std::wstring &archive, Report *r, std::wstring *summary) {
    plugin::Checked c;
    std::wstring why;
    if (!plugin::CheckArchive(archive, &c, &why)) return r->Error(L"", why);
    if (c.manifest.contract != plugin::kContract)
        return r->Error(kManifest, Format(L"made for plugin contract %d; this AnimeLogon speaks contract %d", c.manifest.contract, plugin::kContract));
    NeedEngine(c.manifest, r);
    *summary = Describe(c.manifest);
    CheckTheme(archive, r);
    CheckComponents(archive, r);
}

}  // namespace

bool IsPlugin(const fs::path &path) {
    std::error_code ec;
    if (fs::is_directory(path, ec))
        return fs::is_regular_file(path / kManifest, ec) && !fs::exists(path / L"component.alc", ec) && !fs::exists(path / L"theme.xml", ec);
    const std::wstring name = path.filename().wstring();
    return EqualsNoCase(name, kManifest) || EndsWithNoCase(name, L".alplugin");
}

Result CheckPlugin(const fs::path &path) {
    Result result;
    result.path = path.wstring();
    result.kind = Kind::Plugin;
    result.format = plugin::kContract;
    Report *r = &result.report;
    std::error_code ec;
    if (fs::is_directory(path, ec)) {
        // Checked as the archive packing it would make: the folder's files, then the theme and the
        // components staged from that archive.
        plugin::Manifest m;
        std::vector<package::Item> items;
        if (!FromFolder(path, &m, &items, r)) return result;
        result.summary = Describe(m);
        const bool theme = std::any_of(items.begin(), items.end(), [](const package::Item &i) { return i.name == plugin::kThemeFile; });
        const bool components = std::any_of(items.begin(), items.end(), [](const package::Item &i) {
            return i.name.rfind(plugin::kComponentsDir, 0) == 0;
        });
        if (!theme && !components) return result;
        const std::wstring scratch = ScratchFolder();
        if (scratch.empty()) {
            r->Error(kTheme, L"no folder could be made under %TEMP% to stage the theme the plugin comes with in");
            return result;
        }
        const std::wstring archive = scratch + L"\\plugin.alplugin";
        if (WriteArchive(items, archive, r)) {
            if (theme) CheckTheme(archive, r);
            if (components) CheckComponents(archive, r);
        }
        secure::RemoveTree(scratch);
    } else if (EndsWithNoCase(path.filename().wstring(), L".alplugin")) {
        if (!fs::is_regular_file(path, ec)) r->Error(L"", L"there is no such file");
        else CheckArchiveFile(path.wstring(), r, &result.summary);
    } else {
        // plugin.xml on its own: the manifest only, its elements, settings and limits.
        plugin::Manifest m;
        std::vector<uint8_t> xml;
        if (ReadManifestFile(path, &m, &xml, r)) {
            NeedEngine(m, r);
            result.summary = Describe(m);
        }
    }
    return result;
}

Result PackPlugin(const fs::path &folder, const fs::path &out) {
    Result result;
    result.path = folder.wstring();
    result.kind = Kind::Plugin;
    result.format = plugin::kContract;
    Report *r = &result.report;
    if (!EndsWithNoCase(out.filename().wstring(), L".alplugin")) {
        r->Error(L"", L"a plugin is packed into an .alplugin, not " + out.filename().wstring());
        return result;
    }
    plugin::Manifest m;
    std::vector<package::Item> items;
    if (!FromFolder(folder, &m, &items, r) || !WriteArchive(items, out.wstring(), r)) return result;
    // What was written, checked as AnimeLogon checks it before installing it.
    CheckArchiveFile(out.wstring(), r, &result.summary);
    return result;
}

bool PluginFiles(const fs::path &folder, std::vector<PluginFile> *out, std::wstring *why) {
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return *why = folder.wstring() + L" is not a folder", false;
    std::vector<std::pair<std::string, fs::path>> files;
    if (!FilesOf(folder, &files, why)) return false;
    for (const auto &[name, path] : files) {
        std::vector<uint8_t> bytes;
        if (!ReadAll(path, &bytes, package::kMaxPluginFileBytes)) return *why = FromUtf8(name) + L" cannot be read, or is larger than 256 MB", false;
        out->push_back({name, bytes.size(), Sha256Of(bytes.data(), bytes.size())});
    }
    return true;
}

std::wstring FilesElement(const std::vector<PluginFile> &files) {
    std::wstring xml = L"  <files>\n";
    for (const PluginFile &f : files)
        xml += Format(L"    <file path=\"%s\" bytes=\"%llu\" sha256=\"%s\"/>\n", FromUtf8(f.path).c_str(), (unsigned long long)f.bytes, f.sha256.c_str());
    return xml + L"  </files>\n";
}

}  // namespace animelogon::checker
