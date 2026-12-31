// What the parser program (parser.exe) knows of the formats: components and theme packages checked
// with the readers AnimeLogon itself uses, packed, the built-in components, the generated references,
// the schema an editor reads and the templates a new project starts from. The parser's commands
// (main.cpp) and the tests use it; nothing here prints.
#pragma once

#include <filesystem>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/componentimages.h"

namespace animelogon::checker {

enum class Severity { Error, Warning, Note };
const wchar_t *SeverityName(Severity severity);

// One thing said of what was checked.
struct Diagnostic {
    Severity severity = Severity::Error;
    // The file it is about, by its name within what was checked ("component.alc", "lib/util.lua",
    // "theme.xml", "components/clock.alcomp/component.alc"); empty when it is about the whole.
    std::wstring file;
    int line = 0;    // from 1; 0 when no line is known
    int column = 0;  // from 1, in UTF-16 code units; 0 when no column is known (most readers know none)
    std::wstring message;
};

// What is said while one thing is checked. The readers say where a problem is at the start of what
// they say ("line 12: ...", or "lib/util.lua:3: ..." for a file component.alc imports), sometimes
// after a few words ("the backend script does not compile: line 4: ..."): that place is taken out
// into the diagnostic's file and line.
class Report {
public:
    void Error(const std::wstring &file, const std::wstring &said) { Add(Severity::Error, file, said); }
    void Warning(const std::wstring &file, const std::wstring &said) { Add(Severity::Warning, file, said); }
    void Note(const std::wstring &file, const std::wstring &said) { Add(Severity::Note, file, said); }
    void Add(Severity severity, const std::wstring &file, const std::wstring &said);
    // One whose place is known apart from the words.
    void AddAt(Severity severity, const std::wstring &file, int line, int column, const std::wstring &message);
    // Everything `inner` says, of files inside `file` (an .alcomp a theme package carries).
    void Take(const std::wstring &file, const Report &inner);

    bool Refused() const;
    const std::vector<Diagnostic> &items() const { return items_; }

private:
    std::vector<Diagnostic> items_;
};

enum class Kind { Unknown, Component, Theme, Plugin };
const wchar_t *KindName(Kind kind);

struct Result {
    std::wstring path;  // as it was given
    Kind kind = Kind::Unknown;
    int format = 0;  // a component's format, 1 or 2; a theme package's, 1; a plugin's contract
    Report report;
    std::wstring summary;  // what it is, when it reads
    bool ok() const { return !report.Refused(); }
};

// Checks `path`: a format 1 component (an .xml whose root is <component>); a format 2 component, as
// its folder, its component.alc or an .alcomp; a theme package, as its folder, its theme.xml or an
// .altheme; or a plugin (IsPlugin). Each is read as the settings app's importer reads it, its images
// decoded (a theme's wallpaper and music only when it is imported).
//
// A folder is the author's own: what begins with a dot in it (.alc\, where the developer's tools keep
// their work, .git\, .vscode\, .gitignore) is passed over. In an archive it is refused, as the
// importer refuses it.
Result Check(const std::filesystem::path &path);

// Checks a format 2 component's folder as an editor holds it, for the language server (lsp.cpp):
// each file of `edited` (by its name in the folder as a package names it, "component.alc",
// "lib/util.lua", "feed.alc", with its text in UTF-8) in place of what is saved. A file that is not
// saved yet is not part of the component, as it would not be packed.
Result CheckEdited(const std::filesystem::path &folder, const std::map<std::string, std::string> &edited);

// Checks a format 2 component's folder, a theme package's folder or a plugin's folder and, when it is
// accepted, packs it into `out` (.alcomp, .altheme or .alplugin): a zip of stored entries in name
// order with fixed times, so the same folder always gives the same bytes.
Result Pack(const std::filesystem::path &folder, const std::filesystem::path &out);

// Plugins (plugins.cpp): whether `path` is one, as an .alplugin, a plugin.xml, or a folder holding
// plugin.xml and neither component.alc nor theme.xml. A plugin.xml alone is checked as a manifest
// (its elements, settings, limits and contract); a folder as the archive packing it would make, every
// file the size and SHA-256 plugin.xml lists and nothing else in it (what begins with a dot passed
// over); an .alplugin as the settings app and its elevated helper check one before installing it.
// The theme a plugin comes with (theme/) is staged as installing the plugin stages it.
bool IsPlugin(const std::filesystem::path &path);
Result CheckPlugin(const std::filesystem::path &path);
Result PackPlugin(const std::filesystem::path &folder, const std::filesystem::path &out);
// A plugin folder's files as plugin.xml's <files> lists them: every file but plugin.xml, plugin.sig
// and what begins with a dot, in name order. FilesElement writes them as that element.
struct PluginFile {
    std::string path;  // as in the archive, '/' between folders
    uint64_t bytes = 0;
    std::wstring sha256;
};
bool PluginFiles(const std::filesystem::path &folder, std::vector<PluginFile> *out, std::wstring *why);
std::wstring FilesElement(const std::vector<PluginFile> &files);

// Each built-in component (BuiltInComponents) checked as a component.alc alone in a folder, and refused
// when it would use the network, which built-in components may not yet. One is ok only with nothing to
// say beyond what the install confirmation lists, and that it has data on the Feed page, a backend or
// a frontend script: they are what others start from.
std::vector<Result> CheckBuiltIns();
bool BuiltInIsClean(const Result &result);

// `source`, a component.alc that imports no files, with its words in `language` (a BCP 47 tag) where they
// are written and without its <strings> tables, but for the plural forms of that language
// (onelanguage.cpp): what it draws in that language is the same. False, with `why`, for a language it
// has no words in.
bool InOneLanguage(const std::string &source, const std::wstring &language, std::string *out, std::wstring *why);

// The attribute reference of format 1 components (skills/animelogon-components/reference/
// attributes.md) and the CSS reference of format 2 components (css.md), generated from the readers.
// False, with what has no description in `missing`, when one falls behind its reader.
bool AttributeReference(std::wstring *out, std::vector<std::wstring> *missing);
bool CssReference(std::wstring *out, std::vector<std::wstring> *missing);

// What an editor needs to know of the formats this parser reads, as JSON text: format 1's elements
// and attributes and its data; format 2's elements, CSS properties, the data and the reserved names
// its markup reads, and the methods its markup and frontend scripts may call.
std::wstring Schema();

// The folders a new project starts from, made from the component skill's examples.
struct TemplateFile {
    std::string name;  // within the folder, with forward slashes
    std::string_view bytes;
};
struct Template {
    std::wstring name;
    Kind kind = Kind::Component;
    std::wstring about;
    std::vector<TemplateFile> files;
};
const std::vector<Template> &Templates();
// Writes template `name` into `folder`, which must not hold any of its files yet.
bool WriteTemplate(const std::wstring &name, const std::filesystem::path &folder, std::wstring *why);

// Draws a component's Lottie animation in the sandboxed scene renderer beside the program
// (scene::BakeLottie), as the settings app's import draws it, one at a time. The file may be one
// somebody else wrote, so no part of this program reads it: where the renderer cannot start, the
// animation is not drawn and `why` says so.
LottieBaker SandboxedLottie();

}  // namespace animelogon::checker
