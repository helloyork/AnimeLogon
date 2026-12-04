// Checks AnimeLogon plugins with the reader AnimeLogon itself uses, lists a plugin folder's files as
// plugin.xml lists them, and packs a plugin folder into an .alplugin (skills/animelogon-plugins).
// Not installed.
//
//   plugin_check <path>...
//       Checks each path: a plugin.xml on its own (the manifest only: its elements, settings and
//       limits, and that this AnimeLogon speaks its contract), a plugin folder (plugin.xml and every
//       file it lists, with nothing else in the folder), or an .alplugin, which is checked as the
//       settings app and its elevated helper check one before installing it. The theme a folder or
//       an .alplugin comes with (theme/) is staged as installing the plugin stages it.
//   plugin_check --files <folder>
//       Prints the <files> element for every file in the folder but plugin.xml (and plugin.sig, which
//       is ignored), to put into its plugin.xml.
//   plugin_check --pack <folder> <out.alplugin>
//       Checks the folder as above and writes it as an .alplugin (a zip of stored entries), which is
//       then checked again as an archive.
//
// Exit codes: 0 all good, 1 something was refused (and what is printed), 2 usage.
#include <windows.h>
#include <objbase.h>

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "animelogon/package.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

#include "../config/src/staging.h"

using namespace animelogon;
namespace fs = std::filesystem;

namespace {

void Print(const std::wstring &line) { std::fwprintf(stdout, L"%s\n", line.c_str()); }

// Whether `path` ends in `suffix`, ignoring case.
bool EndsWith(const std::wstring &path, std::wstring_view suffix) {
    return path.size() >= suffix.size() && EqualsNoCase(std::wstring_view(path).substr(path.size() - suffix.size()), suffix);
}

bool ReadAll(const fs::path &path, std::vector<uint8_t> *out, uint64_t limit) {
    std::error_code ec;
    const uintmax_t size = fs::file_size(path, ec);
    if (ec || size > limit) return false;
    std::ifstream in(path, std::ios::binary);
    out->resize((size_t)size);
    return in.read((char *)out->data(), (std::streamsize)out->size()) || out->empty();
}

// The folder's files by their archive names ('/' between directories), but plugin.xml and
// plugin.sig. False, with `why`, for a link or a name an archive could not hold.
bool FilesOf(const fs::path &dir, std::vector<std::pair<std::string, fs::path>> *out, std::wstring *why) {
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (it->is_symlink()) return *why = it->path().wstring() + L" is a link", false;
        if (!it->is_regular_file()) continue;
        std::wstring rel = fs::relative(it->path(), dir).wstring();
        std::replace(rel.begin(), rel.end(), L'\\', L'/');
        if (rel == plugin::kManifestName || rel == plugin::kSignatureName) continue;
        for (wchar_t c : rel)
            if (c <= 32 || c > 126) return *why = rel + L": a plugin's file names are printable ASCII without spaces", false;
        out->emplace_back(ToUtf8(rel), it->path());
    }
    if (ec) return *why = dir.wstring() + L" cannot be read", false;
    std::sort(out->begin(), out->end());
    return true;
}

bool ReadManifest(const fs::path &xmlPath, plugin::Manifest *m, std::vector<uint8_t> *bytes) {
    if (!ReadAll(xmlPath, bytes, package::kMaxPluginManifestBytes)) {
        Print(xmlPath.wstring() + L": cannot be read, or is larger than 256 KB");
        return false;
    }
    std::wstring why;
    if (!plugin::ParseManifest(std::string_view((const char *)bytes->data(), bytes->size()), m, &why)) {
        Print(xmlPath.wstring() + L": " + why);
        return false;
    }
    if (m->contract != plugin::kContract) {
        Print(xmlPath.wstring() + Format(L": made for contract %d; this AnimeLogon speaks contract %d", m->contract, plugin::kContract));
        return false;
    }
    return true;
}

// What the manifest says, as the warning before installing shows it.
void Describe(const plugin::Manifest &m) {
    std::wstring engines;
    for (const auto &[arch, exe] : m.engines) engines += (engines.empty() ? L"" : L", ") + arch + L" " + FromUtf8(exe);
    Print(L"  " + m.Name(L"en") + L" " + m.version + L" (" + m.id + L"), by " + (m.author.empty() ? L"no one stated" : m.author));
    Print(Format(L"  %dx%d, %zu settings, %zu files; engines: ", m.width, m.height, m.settings.size(), m.files.size()) + engines);
}

bool CheckFolder(const fs::path &dir, std::vector<package::Item> *items) {
    plugin::Manifest m;
    std::vector<uint8_t> xml;
    if (!ReadManifest(dir / L"plugin.xml", &m, &xml)) return false;
    std::vector<std::pair<std::string, fs::path>> files;
    std::wstring why;
    if (!FilesOf(dir, &files, &why)) {
        Print(why);
        return false;
    }
    bool ok = true;
    if (items) items->push_back({"plugin.xml", L"", xml});
    for (const auto &[name, path] : files) {
        const plugin::File *f = m.Find(name);
        if (!f) {
            Print(FromUtf8(name) + L": not listed in plugin.xml (plugin_check --files lists them)");
            ok = false;
            continue;
        }
        std::vector<uint8_t> bytes;
        if (!ReadAll(path, &bytes, package::kMaxPluginFileBytes)) {
            Print(FromUtf8(name) + L": cannot be read, or is larger than 256 MB");
            ok = false;
            continue;
        }
        if (bytes.size() != f->bytes || Sha256Of(bytes.data(), bytes.size()) != f->sha256) {
            Print(FromUtf8(name) + L": not the size and SHA-256 plugin.xml lists");
            ok = false;
        }
        if (items) items->push_back({name, L"", std::move(bytes)});
    }
    for (const plugin::File &f : m.files)
        if (std::none_of(files.begin(), files.end(), [&](const auto &p) { return p.first == f.path; })) {
            Print(FromUtf8(f.path) + L": listed in plugin.xml, but not in the folder");
            ok = false;
        }
    if (m.engine.empty()) Print(std::wstring(L"note: no engine for ") + plugin::Architecture() + L", so this build of AnimeLogon would refuse it");
    if (ok) Describe(m);
    return ok && !m.engine.empty();
}

// A folder of this run's own under %TEMP%, or empty when none can be made.
std::wstring ScratchFolder() {
    wchar_t temp[MAX_PATH + 1];
    const DWORD n = GetTempPathW(MAX_PATH + 1, temp);
    if (!n || n > MAX_PATH) return L"";
    static unsigned made = 0;
    const std::wstring dir = std::wstring(temp, n) + Format(L"plugin_check-%lu-%u", GetCurrentProcessId(), ++made);
    return CreateDirectoryW(dir.c_str(), nullptr) ? dir : L"";
}

// The theme the .alplugin at `archive` comes with (theme/), staged as the settings app stages it when
// it installs the plugin (staging::PluginTheme), into a scratch folder removed afterwards. The settings
// app installs a plugin whose theme does not stage all the same, with a theme of the clock alone in its
// place, so its author would find out only on the lock screen: here it is refused, with the reason.
// True for a plugin without a theme. `shown` names the plugin in what is printed.
bool CheckTheme(const std::wstring &archive, const std::wstring &shown) {
    const std::wstring dir = ScratchFolder();
    if (dir.empty()) {
        Print(shown + L": no folder could be made under %TEMP% to stage the theme it comes with in");
        return false;
    }
    bool has = false;
    const staging::Result r = staging::PluginTheme(archive, dir, L"", &has);
    secure::RemoveTree(dir);
    if (!has) return true;
    if (r.ok) {
        Print(L"  theme/: stages as installing the plugin stages it");
        return true;
    }
    Print(shown + L": theme/: installing the plugin would leave out the theme it comes with, and give it the clock alone: " + r.error);
    return false;
}

// The theme a plugin folder comes with, checked as its archive's: `items`, the folder's files as
// CheckFolder gathers them, packed into a scratch .alplugin as --pack would write it.
bool CheckFolderTheme(const fs::path &dir, const std::vector<package::Item> &items) {
    if (std::none_of(items.begin(), items.end(), [](const package::Item &i) { return i.name == plugin::kThemeFile; })) return true;
    const std::wstring scratch = ScratchFolder();
    std::vector<uint8_t> bytes;
    std::wstring why;
    if (scratch.empty() || !package::WritePluginToMemory(items, &bytes, &why)) {
        Print(dir.wstring() + L": the theme it comes with could not be staged: " + (why.empty() ? L"no folder under %TEMP%" : why));
        if (!scratch.empty()) secure::RemoveTree(scratch);
        return false;
    }
    const std::wstring archive = scratch + L"\\plugin.alplugin";
    bool ok = false;
    {
        std::ofstream f(archive, std::ios::binary | std::ios::trunc);
        ok = (bool)f.write((const char *)bytes.data(), (std::streamsize)bytes.size());
    }
    if (!ok) Print(dir.wstring() + L": the theme it comes with could not be staged: " + archive + L" could not be written");
    ok = ok && CheckTheme(archive, dir.wstring());
    secure::RemoveTree(scratch);
    return ok;
}

bool CheckPath(const std::wstring &path) {
    std::error_code ec;
    bool ok = false;
    if (fs::is_directory(path, ec)) {
        std::vector<package::Item> items;
        ok = CheckFolder(path, &items) && CheckFolderTheme(path, items);
    } else if (EndsWith(path, L".alplugin")) {
        {
            plugin::Checked c;
            std::wstring why;
            ok = plugin::CheckArchive(path, &c, &why);
            if (!ok) Print(path + L": " + why);
            else Describe(c.manifest);
        }
        ok = ok && CheckTheme(path, path);
    } else {
        plugin::Manifest m;
        std::vector<uint8_t> xml;
        ok = ReadManifest(path, &m, &xml);
        if (ok) Describe(m);
    }
    Print((ok ? L"ok      " : L"refused ") + path);
    return ok;
}

int Files(const fs::path &dir) {
    std::vector<std::pair<std::string, fs::path>> files;
    std::wstring why;
    if (!FilesOf(dir, &files, &why)) {
        Print(why);
        return 1;
    }
    Print(L"  <files>");
    for (const auto &[name, path] : files) {
        std::vector<uint8_t> bytes;
        if (!ReadAll(path, &bytes, package::kMaxPluginFileBytes)) {
            Print(FromUtf8(name) + L": cannot be read, or is larger than 256 MB");
            return 1;
        }
        Print(Format(L"    <file path=\"%s\" bytes=\"%zu\" sha256=\"%s\"/>", FromUtf8(name).c_str(), bytes.size(),
                     Sha256Of(bytes.data(), bytes.size()).c_str()));
    }
    Print(L"  </files>");
    return 0;
}

int Pack(const fs::path &dir, const fs::path &out) {
    std::vector<package::Item> items;
    if (!CheckFolder(dir, &items)) {
        Print(L"refused " + dir.wstring());
        return 1;
    }
    std::vector<uint8_t> bytes;
    std::wstring why;
    if (!package::WritePluginToMemory(items, &bytes, &why)) {
        Print(L"cannot pack: " + why);
        return 1;
    }
    {
        std::ofstream f(out, std::ios::binary | std::ios::trunc);
        if (!f.write((const char *)bytes.data(), (std::streamsize)bytes.size())) {
            Print(L"cannot write " + out.wstring());
            return 1;
        }
    }
    return CheckPath(out.wstring()) ? 0 : 1;
}

int Usage() {
    std::fwprintf(stderr, L"usage: plugin_check <plugin.xml | plugin folder | plugin.alplugin>...\n"
                          L"       plugin_check --files <plugin folder>\n"
                          L"       plugin_check --pack <plugin folder> <out.alplugin>\n");
    return 2;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    if (argc < 2) return Usage();
    // Staging a theme reads its components' pictures and its fonts, which want COM.
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const std::wstring first = argv[1];
    if (first == L"--files") return argc == 3 ? Files(argv[2]) : Usage();
    if (first == L"--pack") return argc == 4 ? Pack(argv[2], argv[3]) : Usage();
    if (first.size() > 1 && first[0] == L'-') return Usage();
    bool ok = true;
    for (int i = 1; i < argc; ++i) ok = CheckPath(argv[i]) && ok;
    return ok ? 0 : 1;
}
