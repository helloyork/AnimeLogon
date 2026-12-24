#include "workshop_publish.h"

#include <windows.h>

#include <algorithm>
#include <iterator>
#include <string_view>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/files.h"
#include "animelogon/greeting.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/music.h"
#include "animelogon/package.h"
#include "animelogon/scenegraph.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/version.h"
#include "animelogon/wallpaper.h"
#include "animelogon/websettings.h"

#include "exporter.h"
#include "scratch.h"
#include "steam_client.h"

using namespace animelogon;

namespace app::workshop_publish {

namespace {

constexpr const wchar_t *kVisibilities[] = {L"public", L"friends", L"unlisted", L"private"};
// The page's names for the answers, in the order of steam_workshop::Sexual and Violence.
constexpr const wchar_t *kSexual[] = {L"none", L"suggestive", L"nudity", L"explicit"};
constexpr const wchar_t *kViolence[] = {L"none", L"mild", L"severe"};
constexpr const wchar_t *kPreviews[] = {L"drawn", L"own", L"kept"};  // in the order of Preview

template <size_t N>
bool IndexOf(const wchar_t *const (&names)[N], const std::wstring &name, int *index) {
    const auto it = std::find_if(std::begin(names), std::end(names), [&](const wchar_t *n) { return name == n; });
    *index = (int)(it - std::begin(names));
    return it != std::end(names);
}

// A text of several lines as Steam keeps it: lines end in '\n'.
std::wstring Lines(std::wstring text) {
    text.erase(std::remove(text.begin(), text.end(), L'\r'), text.end());
    return std::wstring(Trim(text));
}

// Reads what both forms have; `rated`: with the answers to the two questions.
bool Parse(const json::Value &m, steam_workshop::Kind kind, bool rated, Form *out) {
    Form f;
    f.kind = kind;
    f.rated = rated;
    f.item = m[L"item"].Str();
    if (!f.item.empty() && !steam::IsItemId(f.item)) return false;
    f.title = std::wstring(Trim(m[L"title"].Str()));
    f.description = Lines(m[L"description"].Str());
    f.changeNote = Lines(m[L"changeNote"].Str());
    f.visibility = m[L"visibility"].Str();
    if (kind == steam_workshop::Kind::Theme) f.genre = m[L"genre"].Str();
    f.pictures = m[L"pictures"].Bool();
    int visibility = 0, sexual = 0, violence = 0, preview = 0;
    if ((kind == steam_workshop::Kind::Theme && !steam_workshop::IsGenre(f.genre)) || !IndexOf(kVisibilities, f.visibility, &visibility) ||
        (rated && (!IndexOf(kSexual, m[L"sexual"].Str(), &sexual) || !IndexOf(kViolence, m[L"violence"].Str(), &violence))) ||
        !IndexOf(kPreviews, m[L"preview"].Str(), &preview) || (preview == (int)Preview::Kept && f.item.empty()) ||
        ToUtf8(f.changeNote).size() > workshop_item::kMaxDescriptionBytes)
        return false;
    f.sexual = (steam_workshop::Sexual)sexual;
    f.violence = (steam_workshop::Violence)violence;
    f.preview = (Preview)preview;
    // The title and description must be what workshop.json takes.
    workshop_item::Description d;
    d.title = f.title;
    d.description = f.description;
    d.app = L"" ANIMELOGON_VERSION;
    if (workshop_item::Write(d).empty()) return false;
    *out = std::move(f);
    return true;
}

}  // namespace

bool PublishedFrom(const project::Info &project, const std::wstring &folder, const std::wstring &item, const steam_workshop::Records &records,
                   const builtthemes::Record &built) {
    const auto it = records.published.find(item);
    return it != records.published.end() && it->second.kind == steam_workshop::Kind::Theme &&
           (built.PublishedIn(project.id, item, folder) || built.BuiltIn(project.id, it->second.id, folder));
}

ProjectItem ItemOfProject(const project::Info &project, const std::wstring &folder, const steam_workshop::Records &records,
                          const builtthemes::Record &built) {
    if (project.OwnItem() && PublishedFrom(project, folder, project.item, records, built)) return {project.item};
    // Its folder does not name one whose first upload failed, or that was published as the theme from the library.
    ProjectItem own, asked{project.item, true};
    long long latest = -1, latestAsked = -1;
    for (const auto &[item, published] : records.published) {
        if (published.kind != steam_workshop::Kind::Theme) continue;
        if (PublishedFrom(project, folder, item, records, built)) {
            if (published.time > latest) own.item = item, latest = published.time;
        } else if (project.item.empty() && (published.id == project.id || built.Has(project.id, published.id)) && published.time > latestAsked) {
            asked.item = item, latestAsked = published.time;
        }
    }
    return !own.item.empty() || asked.item.empty() ? own : asked;
}

bool MoveItems(const std::wstring &project, const std::wstring &folder, const std::wstring &replaced, const std::wstring &theme,
               const builtthemes::Record &built, steam_workshop::Records *records) {
    bool moved = !replaced.empty() && records->Move(steam_workshop::Kind::Theme, replaced, theme);
    for (auto &[item, published] : records->published)
        if (published.kind == steam_workshop::Kind::Theme && published.id != theme && built.PublishedIn(project, item, folder)) {
            published.id = theme;
            moved = true;
        }
    return moved;
}

bool ParseForm(const json::Value &m, Form *out, steam_workshop::Kind kind) { return m[L"rights"].Bool() && Parse(m, kind, true, out); }

bool ParseDetails(const json::Value &m, Form *out, steam_workshop::Kind kind) {
    Form f;
    if (!Parse(m, kind, m[L"rerate"].Bool(), &f) || f.item.empty() || f.preview == Preview::Drawn) return false;
    f.pictures = false;
    *out = std::move(f);
    return true;
}

std::vector<std::wstring> Retagged(const std::vector<std::wstring> &tags, const Form &form) {
    std::vector<std::wstring> out;
    for (const std::wstring &t : tags)
        if (!steam_workshop::IsGenre(t) && !(form.rated && steam_workshop::IsRating(t))) out.push_back(t);
    if (form.kind == steam_workshop::Kind::Theme) out.push_back(form.genre);
    if (form.rated) out.push_back(steam_workshop::RatingFor(form.sexual, form.violence).rating);
    return out;
}

steam_workshop::ThemeFacts FactsOf(const std::wstring &id, const Settings &settings, const ThemeStore &store) {
    steam_workshop::ThemeFacts facts;
    theme::Theme own;
    if (!store.LoadTheme(id, &own, nullptr)) return facts;
    const ThemeOverrides &overrides = settings.OverridesFor(id);
    const theme::Theme t = theme::Edited(own, overrides);
    WallpaperInfo w;
    const bool wallpaper = IsWallpaperId(t.wallpaper) && store.LoadWallpaper(t.wallpaper, &w, nullptr);
    if (wallpaper) {
        facts.width = w.width;
        facts.height = w.height;
        if (w.kind == WallpaperKind::Video) facts.wallpaper = steam_workshop::Wallpaper::Video;
        if (w.kind == WallpaperKind::Image) facts.wallpaper = steam_workshop::Wallpaper::Picture;
        if (w.kind == WallpaperKind::Web) {
            facts.wallpaper = steam_workshop::Wallpaper::Web;
            std::vector<uint8_t> xml;
            websettings::Document d;
            facts.customizable = secure::ReadFileBytes(w.webSettingsPath, &xml, websettings::kMaxBytes) &&
                                 websettings::Parse(std::string_view((const char *)xml.data(), xml.size()), &d, nullptr) && !d.settings.empty();
        }
        if (w.kind == WallpaperKind::Scene) {
            facts.wallpaper = steam_workshop::Wallpaper::Scene;
            scenegraph::Document d;
            std::wstring why;
            facts.customizable = scenegraph::Parse(scratch::ReadText(w.scenePath, scenegraph::kMaxTextBytes), scenegraph::Mode::Stored, &d, &why) && !d.settings.empty();
        }
    }
    const music::Music m = music::Resolve(own, &overrides, wallpaper ? &w : nullptr, [&store](const std::wstring &file, files::File *f) {
        return store.LoadSound(file, f, nullptr);
    });
    // Any page may make sound, and whether this one does is not known: only music counts with it.
    facts.sound = m.Plays() && !(m.source == music::Source::Video && facts.wallpaper == steam_workshop::Wallpaper::Web);
    const greeting::Greeting g = greeting::ForTheme(settings, id, store);
    facts.greeting = g.on && !g.sounds.empty();
    facts.components = std::any_of(t.components.begin(), t.components.end(), [](const theme::Instance &i) { return i.visible; });
    return facts;
}

namespace {

Made Failed(const std::wstring &message, const std::wstring &detail) {
    ALOG(L"publish: %s", detail.c_str());
    Made made;
    made.error = message;
    return made;
}

// Describes the package in `folder` as the author's answers and `tags` say, with `cover` as its preview.
Made Describe(const std::wstring &folder, const Form &form, const std::wstring &cover, std::vector<std::wstring> tags) {
    Made made;
    workshop_item::Description &d = made.item;
    d.kind = form.kind;
    d.title = form.title;
    d.description = form.description;
    if (!cover.empty()) d.preview = L"preview" + cover.substr(cover.find_last_of(L'.'));
    d.app = L"" ANIMELOGON_VERSION;
    d.descriptors = steam_workshop::RatingFor(form.sexual, form.violence).descriptors;
    d.tags = std::move(tags);
    const std::wstring preview = folder + L"\\" + d.preview;
    if (!cover.empty() && !CopyFileW(cover.c_str(), preview.c_str(), TRUE))
        return Failed(i18n::Tr("export.error.write", {{L"path", preview}}), Format(L"%s cannot be copied (%lu)", cover.c_str(), GetLastError()));
    const std::string text = workshop_item::Write(d);
    const std::wstring json = folder + L"\\" + workshop_item::kFileName;
    if (text.empty() || !scratch::WriteFileBytes(json, text.data(), text.size()))
        return Failed(i18n::Tr("export.error.write", {{L"path", json}}), L"workshop.json cannot be written");
    made.folder = folder;
    made.ok = true;
    return made;
}

// With what the form says among the facts about a theme.
std::vector<std::wstring> TagsOf(steam_workshop::ThemeFacts facts, bool ownComponents, const Form &form) {
    facts.customComponents = ownComponents;
    facts.genre = form.genre;
    facts.rating = steam_workshop::RatingFor(form.sexual, form.violence).rating;
    return steam_workshop::TagsFor(facts);
}

}  // namespace

Made MakeFolder(const std::wstring &id, const Form &form, const Settings &settings, const ThemeStore &store, const std::wstring &cover,
                const std::wstring &workDir, const std::atomic<bool> &cancel) {
    // The exporter's own files beside the item's, which alone are uploaded.
    const std::wstring parts = workDir + L"\\parts", folder = workDir + L"\\item";
    for (const std::wstring &dir : {parts, folder})
        if (!CreateDirectoryW(dir.c_str(), nullptr)) return Failed(i18n::Tr("error.temp_dir"), dir + L" cannot be made");
    std::vector<package::Item> items;
    Made made;
    if (!exporter::Build(id, settings, store, parts, &items, &made.error, true, form.pictures)) return made;
    if (cancel) return made;
    const std::wstring package = folder + L"\\" + workshop_item::PackageName(workshop_item::Kind::Theme);
    std::wstring why;
    if (!package::Write(items, package, &why)) return Failed(i18n::Tr("export.error.write", {{L"path", package}}), why);
    return Describe(folder, form, cover, TagsOf(FactsOf(id, settings, store), steam_workshop::CarriesOwnComponents(items), form));
}

Made MakeProjectFolder(const projectbuild::Packed &packed, const Form &form, const Settings &settings, const std::wstring &cover,
                       const std::wstring &workDir) {
    const std::wstring folder = workDir + L"\\item", package = folder + L"\\" + workshop_item::PackageName(workshop_item::Kind::Theme);
    if (!CreateDirectoryW(folder.c_str(), nullptr)) return Failed(i18n::Tr("error.temp_dir"), folder + L" cannot be made");
    if (!MoveFileExW(packed.package.c_str(), package.c_str(), 0))
        return Failed(i18n::Tr("export.error.write", {{L"path", package}}), Format(L"%s cannot be moved (%lu)", packed.package.c_str(), GetLastError()));
    const scratch::PlainTarget library(projectbuild::DataIn(packed.root));
    return Describe(folder, form, cover, TagsOf(FactsOf(packed.theme, settings, scratch::ScratchStore(library)), packed.ownComponents, form));
}

Made MakeComponentFolder(const std::wstring &id, const Form &form, const ThemeStore &store, const std::wstring &cover, const std::wstring &workDir) {
    const std::wstring folder = workDir + L"\\item";
    if (!CreateDirectoryW(folder.c_str(), nullptr)) return Failed(i18n::Tr("error.temp_dir"), folder + L" cannot be made");
    skin::Skin component;
    std::vector<package::Item> items;
    std::wstring why;
    if (!store.LoadComponent(id, &component, &why) || !exporter::ComponentParts(component, &items, &why))
        return Failed(i18n::Tr("export.error.component"), L"component " + id + L": " + why);
    const std::wstring package = folder + L"\\" + workshop_item::PackageName(workshop_item::Kind::Component);
    if (!package::Write(items, package, &why)) return Failed(i18n::Tr("export.error.write", {{L"path", package}}), why);
    return Describe(folder, form, cover,
                    steam_workshop::ComponentTagsFor(component.format2->category, steam_workshop::RatingFor(form.sexual, form.violence).rating));
}

}  // namespace app::workshop_publish
