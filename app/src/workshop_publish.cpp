#include "workshop_publish.h"

#include <windows.h>

#include <algorithm>
#include <iterator>
#include <string_view>
#include <vector>

#include "animelogon/files.h"
#include "animelogon/greeting.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/music.h"
#include "animelogon/package.h"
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
bool Parse(const json::Value &m, bool rated, Form *out) {
    Form f;
    f.rated = rated;
    f.item = m[L"item"].Str();
    if (!f.item.empty() && !steam::IsItemId(f.item)) return false;
    f.title = std::wstring(Trim(m[L"title"].Str()));
    f.description = Lines(m[L"description"].Str());
    f.changeNote = Lines(m[L"changeNote"].Str());
    f.visibility = m[L"visibility"].Str();
    f.genre = m[L"genre"].Str();
    f.pictures = m[L"pictures"].Bool();
    int visibility = 0, sexual = 0, violence = 0, preview = 0;
    if (!steam_workshop::IsGenre(f.genre) || !IndexOf(kVisibilities, f.visibility, &visibility) ||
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

bool ParseForm(const json::Value &m, Form *out) { return m[L"rights"].Bool() && Parse(m, true, out); }

bool ParseDetails(const json::Value &m, Form *out) {
    Form f;
    if (!Parse(m, m[L"rerate"].Bool(), &f) || f.item.empty() || f.preview == Preview::Drawn) return false;
    f.pictures = false;
    *out = std::move(f);
    return true;
}

std::vector<std::wstring> Retagged(const std::vector<std::wstring> &tags, const Form &form) {
    std::vector<std::wstring> out;
    for (const std::wstring &t : tags)
        if (!steam_workshop::IsGenre(t) && !(form.rated && steam_workshop::IsRating(t))) out.push_back(t);
    out.push_back(form.genre);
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

Made MakeFolder(const std::wstring &id, const Form &form, const Settings &settings, const ThemeStore &store, const std::wstring &cover,
                const std::wstring &workDir, const std::atomic<bool> &cancel) {
    Made made;
    auto fail = [&made](const std::wstring &message, const std::wstring &detail) {
        ALOG(L"publish: %s", detail.c_str());
        made.error = message;
        return made;
    };
    // The exporter's own files beside the item's, which alone are uploaded.
    const std::wstring parts = workDir + L"\\parts", folder = workDir + L"\\item";
    for (const std::wstring &dir : {parts, folder})
        if (!CreateDirectoryW(dir.c_str(), nullptr)) return fail(i18n::Tr("error.temp_dir"), dir + L" cannot be made");
    std::vector<package::Item> items;
    if (!exporter::Build(id, settings, store, parts, &items, &made.error, true, form.pictures)) return made;
    if (cancel) return made;
    const std::wstring package = folder + L"\\" + workshop_item::PackageName(workshop_item::Kind::Theme);
    std::wstring why;
    if (!package::Write(items, package, &why)) return fail(i18n::Tr("export.error.write", {{L"path", package}}), why);

    workshop_item::Description &d = made.item;
    d.kind = workshop_item::Kind::Theme;
    d.title = form.title;
    d.description = form.description;
    if (!cover.empty()) d.preview = L"preview" + cover.substr(cover.find_last_of(L'.'));
    d.app = L"" ANIMELOGON_VERSION;
    const steam_workshop::Rated rated = steam_workshop::RatingFor(form.sexual, form.violence);
    d.descriptors = rated.descriptors;
    steam_workshop::ThemeFacts facts = FactsOf(id, settings, store);
    facts.customComponents = steam_workshop::CarriesOwnComponents(items);
    facts.genre = form.genre;
    facts.rating = rated.rating;
    d.tags = steam_workshop::TagsFor(facts);

    const std::wstring preview = folder + L"\\" + d.preview;
    if (!cover.empty() && !CopyFileW(cover.c_str(), preview.c_str(), TRUE))
        return fail(i18n::Tr("export.error.write", {{L"path", preview}}), Format(L"%s cannot be copied (%lu)", cover.c_str(), GetLastError()));
    const std::string text = workshop_item::Write(d);
    const std::wstring json = folder + L"\\" + workshop_item::kFileName;
    if (text.empty() || !scratch::WriteFileBytes(json, text.data(), text.size()))
        return fail(i18n::Tr("export.error.write", {{L"path", json}}), L"workshop.json cannot be written");
    made.folder = folder;
    made.ok = true;
    return made;
}

}  // namespace app::workshop_publish
