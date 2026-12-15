// The folders a new project starts from. Each is one of the component skill's examples
// (skills/animelogon-components/examples, under the MIT licence so that what an author makes from one
// is theirs), carried in the parser so that what it writes is what the installed AnimeLogon reads.
#include "checker.h"

#include <cwchar>
#include <fstream>

namespace animelogon::checker {
namespace {

struct TemplateEntry {
    const wchar_t *name;
    const char *file;
    const unsigned char *bytes;
    size_t size;
};

#include "parser_templates.inc"

struct About {
    const wchar_t *name;
    Kind kind;
    const wchar_t *about;
};

// In the order they are listed; the files come from parser/CMakeLists.txt.
const About kAbout[] = {
    {L"minimal", Kind::Component, L"Words of the person's own in a colour they pick: the smallest component to start from."},
    {L"clock", Kind::Component, L"The time and date in a corner, with settings for the seconds, the colour and the corner."},
    {L"adjustable-clock", Kind::Component,
     L"The time and date, each with a text style of its own, and text effects, a shadow and a backdrop: the ready-made groups."},
    {L"picture-ring", Kind::Component, L"A picture the person chooses, with the sound that plays as bars around it."},
    {L"todo", Kind::Component,
     L"Tasks filled in on the Feed page and ticked on the lock screen, with a backend script that keeps the store."},
    {L"weather", Kind::Component, L"The temperature from a public weather service, fetched by a <fetch> without a script."},
    {L"theme", Kind::Theme, L"A theme package folder: the built-in wallpaper and clock, and a component of the package's own."},
};

}  // namespace

const std::vector<Template> &Templates() {
    static const std::vector<Template> all = [] {
        std::vector<Template> out;
        for (const About &a : kAbout) {
            Template t{a.name, a.kind, a.about, {}};
            for (const TemplateEntry &e : kTemplateFiles)
                if (std::wcscmp(e.name, a.name) == 0) t.files.push_back({e.file, std::string_view((const char *)e.bytes, e.size)});
            if (!t.files.empty()) out.push_back(std::move(t));
        }
        return out;
    }();
    return all;
}

bool WriteTemplate(const std::wstring &name, const std::filesystem::path &folder, std::wstring *why) {
    const Template *found = nullptr;
    for (const Template &t : Templates())
        if (t.name == name) found = &t;
    if (!found) {
        *why = L"there is no template \"" + name + L"\" (parser templates lists them)";
        return false;
    }
    // Nothing of the author's is written over: every file is checked before any is written.
    std::error_code ec;
    for (const TemplateFile &f : found->files)
        if (std::filesystem::exists(folder / std::filesystem::path(f.name), ec)) {
            *why = (folder / std::filesystem::path(f.name)).wstring() + L" is already there";
            return false;
        }
    for (const TemplateFile &f : found->files) {
        const std::filesystem::path path = folder / std::filesystem::path(f.name);
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(f.bytes.data(), (std::streamsize)f.bytes.size());
        if (!out) {
            *why = L"cannot write " + path.wstring();
            return false;
        }
    }
    return true;
}

}  // namespace animelogon::checker
