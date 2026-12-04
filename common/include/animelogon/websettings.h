// A web wallpaper's settings: settings.xml beside its web.pak (wallpaper.h). They describe the
// properties its page takes through Wallpaper Engine's wallpaperPropertyListener.applyUserProperties,
// for the settings app's theme page, and say what values each one takes.
//
// The importer writes settings.xml from the project.json of the folder brought in; the elevated
// helper reads it again as untrusted, and writes what it read afresh (Write). Everything here
// reads it the same way.
//
// settings.xml, UTF-8:
//   <web-settings>
//     (item | <group label... [when]> item+ </group>)*
//   </web-settings>
// where an item is one of
//   <toggle id name default="true|false" .../>
//   <number id name min max step precision default .../>
//   <choice id name default [numeric="true"] ...> <option value label.../>+ </choice>
//   <color id name default="#RRGGBB" .../>
//   <text id name default .../>            a line the person types, at most kMaxText characters
//   <file id name [accept="image|video"] .../>  a file the person picks from the library's files
//   <note .../>                            words the page shows among its settings; nothing to set
// in the order they are shown. `id` is the setting's key in settings.ini
// (theme.<theme>.wallpaper.<id>, skin::IsSettingId) and `name` the property's name as the page
// knows it. Each element may carry `label` (shown when there is none for the interface language),
// label.zh-Hans, label.zh-Hant, label.en and label.ja, and `when`: a condition on other settings,
//   or  := and ('||' and)*      and := not ('&&' not)*
//   not := '!' not | '(' or ')' | <id> [('==' | '!=') literal] | literal
//   literal := true | false | a number | 'text'
// compared as the page's script would compare the values (== loosely, as JavaScript's == does).
// A setting is shown while its own condition and its group's hold.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/i18n.h"

namespace animelogon::websettings {

constexpr size_t kMaxSettings = 256;    // items, notes and groups together
constexpr size_t kMaxOptions = 100;     // of one choice
constexpr size_t kMaxLabel = 300;       // characters of a label
constexpr size_t kMaxText = 128;        // characters of a text setting's value (settings.ini's limit)
constexpr size_t kMaxName = 64;         // characters of a property's name
constexpr size_t kMaxCondition = 512;   // characters of a `when`
constexpr size_t kMaxBytes = 1024 * 1024;

enum class Kind { Toggle, Number, Choice, Color, Text, File, Note };

// A label in each language AnimeLogon has (i18n::kLanguages' order), and the one to show where a
// language has none. All empty: no label.
struct Label {
    std::wstring fallback;
    std::wstring byLanguage[4];
    std::wstring In(i18n::Lang lang) const;
    bool empty() const;
};

struct Option {
    std::wstring value;
    Label label;
};

// A condition, parsed. Opaque; Shown evaluates it.
struct Condition;

struct Setting {
    Kind kind = Kind::Toggle;
    std::wstring id, name;  // empty for a note
    Label label;
    std::wstring when;      // as written, normalised; empty: always
    int group = -1;         // index into Document::groups, or -1
    std::wstring fallback;  // the default value, in the form settings.ini keeps (Accepts)
    // Number.
    double min = 0, max = 100, step = 1;
    int precision = 0;      // decimals, 0..6
    // Choice. `numeric`: the page is given its values as numbers.
    std::vector<Option> options;
    bool numeric = false;
    // File: "image", "video" or empty for any.
    std::wstring accept;
    std::shared_ptr<const Condition> condition;
};

struct Group {
    Label label;
    std::wstring when;
    std::shared_ptr<const Condition> condition;
};

struct Document {
    std::vector<Setting> settings;  // in the order shown; a group's are next to each other
    std::vector<Group> groups;
    const Setting *Find(std::wstring_view id) const;
};

// Values by setting id, as settings.ini keeps them.
using Values = std::map<std::wstring, std::wstring>;

bool Parse(std::string_view utf8, Document *out, std::wstring *why);
// The canonical text of a document Parse accepted (or one built to its rules).
std::string Write(const Document &document);

// Whether `value` is one the setting takes: "true" or "false" for a toggle; a number from min to
// max for a number; one of the options' values for a choice; #RRGGBB for a colour; a line of at
// most kMaxText characters for a text; a library file id (files.h) or empty for a file.
bool Accepts(const Setting &setting, const std::wstring &value);
// The setting's value: the given one when it takes it, otherwise its default.
std::wstring ValueOf(const Setting &setting, const Values &values);
// Whether the theme page shows the setting with these values.
bool Shown(const Document &document, const Values &values, const Setting &setting);
// The values among `values` that a setting takes and that differ from its default: what a theme
// changes of the page. `rejected` receives the ids of the others.
Values Changed(const Document &document, const Values &values, std::vector<std::wstring> *rejected = nullptr);
// The document with each setting's default made its value among `values`, where it takes one: what a
// theme package carries of a web wallpaper, so that the theme's values come with it as defaults. A
// file setting keeps its own: the library file a value names is not the package's to carry.
Document Baked(const Document &document, const Values &values);

// The properties as applyUserProperties hands them to the page, a JSON object (UTF-8):
// {"<name>": {"value": ...}, ...} for every setting but notes, with the values given, where taken,
// and the defaults otherwise. A toggle's value is a boolean, a number's and a numeric choice's a
// number, a colour's "r g b" with each channel from 0 to 1, as Wallpaper Engine gives it. A file's is
// what `file` makes of its value (the library file id, or empty): what the page can open it by.
using FileUrl = std::wstring (*)(const std::wstring &fileId);
std::string Properties(const Document &document, const Values &values, FileUrl file = nullptr);

// A condition in this format from one Wallpaper Engine's project.json writes, a JavaScript
// expression over `<name>.value`: the same expression over the settings' ids, normalised; empty
// when it uses anything else, or a property that is not in `ids` (name -> id).
std::wstring ConditionFrom(std::wstring_view javascript, const std::map<std::wstring, std::wstring> &ids);

// A setting id made from a property's name, which settings.ini takes (skin::IsSettingId): lower
// case, '_' as '-', other characters dropped, and a number after it where `taken` has it already.
std::wstring IdFor(std::wstring_view name, const std::vector<std::wstring> &taken);

// "r g b", channels from 0 to 1, as #RRGGBB; empty when it is no such colour.
std::wstring ColorFrom(std::wstring_view rgb);

// A number as settings.xml writes it and a number setting's value reads: the shortest decimal that
// reads back as the same number, without an exponent.
std::wstring NumberText(double value);

}  // namespace animelogon::websettings
