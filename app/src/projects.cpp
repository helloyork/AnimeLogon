#include "projects.h"

#include <shlobj.h>
#include <knownfolders.h>
#include <winnetwk.h>

#include <algorithm>
#include <map>
#include <set>

#include "animelogon/data.h"
#include "animelogon/i18n.h"
#include "animelogon/library.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"

#include "builtthemes.h"
#include "projectbuild.h"
#include "scratch.h"

#pragma comment(lib, "mpr.lib")

using namespace animelogon;

namespace app {
namespace {

// Painting takes many small steps, each a few names beside the scene's text.
constexpr size_t kMostSteps = 1000, kMostRecent = 20, kMostKnown = 200, kMostGone = 50;
// The id the changes are written under on their way through settings.ini's form.
const std::wstring kAnyTheme = L"0000000000000000";

bool RefuseMemory(std::wstring *why) {
    *why = i18n::Tr("project.refused.video_memory", {{L"n", std::to_wstring(scenedraft::kMaxVideoBytes >> 20)}});
    return false;
}

// Why project::Folder::Open opened nothing: `link` as it said.
bool RefuseLink(const std::wstring &link, std::wstring *why) {
    *why = link.empty() ? i18n::Tr("project.refused.none") : i18n::Tr("project.refused.link", {{L"name", link}});
    return false;
}
bool Refuse(const char *key, std::wstring *why) {
    *why = i18n::Tr(key);
    return false;
}

std::vector<std::wstring> FoldersIn(const std::wstring &dir) {
    std::vector<std::wstring> ids;
    WIN32_FIND_DATAW found{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return ids;
    do
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && IsWallpaperId(found.cFileName)) ids.push_back(found.cFileName);
    while (FindNextFileW(h, &found));
    FindClose(h);
    return ids;
}

// Whether two paths are one path, whatever its letters' case.
bool SamePath(const std::wstring &a, const std::wstring &b) { return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL; }

// Whether two paths lead to one folder, whatever each is written like.
bool SameFolder(const std::wstring &a, const std::wstring &b) {
    FILE_ID_INFO ids[2]{};
    const std::wstring *paths[] = {&a, &b};
    for (int i = 0; i < 2; ++i) {
        HANDLE h = CreateFileW(paths[i]->c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        const bool read = h != INVALID_HANDLE_VALUE && GetFileInformationByHandleEx(h, FileIdInfo, &ids[i], sizeof(ids[i]));
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        // A file system without ids: by name.
        if (!read) return SamePath(a, b);
    }
    return ids[0].VolumeSerialNumber == ids[1].VolumeSerialNumber && !memcmp(&ids[0].FileId, &ids[1].FileId, sizeof(ids[0].FileId));
}

}  // namespace

std::string EditsOf(const ThemeOverrides &overrides) {
    Settings s;
    s.themeOverrides[kAnyTheme] = overrides;
    const std::string text = ToUtf8(SerializeSettings(s)), prefix = "theme." + ToUtf8(kAnyTheme) + ".";
    std::string edits;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::string line = text.substr(at, end - at);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, prefix.size(), prefix) == 0) edits += line.substr(prefix.size()) + "\n";
        at = end + 1;
    }
    return edits;
}

ThemeOverrides OverridesOf(const std::string &edits) {
    std::string text = "theme = default\n";
    for (size_t at = 0; at < edits.size();) {
        const size_t end = std::min(edits.find('\n', at), edits.size());
        text += "theme." + ToUtf8(kAnyTheme) + "." + edits.substr(at, end - at) + "\n";
        at = end + 1;
    }
    return ParseSettings(FromUtf8(text)).OverridesFor(kAnyTheme);
}

// --- the stack --------------------------------------------------------------------------------------

namespace {

std::vector<std::wstring> Ids(const std::vector<sceneedit::Top> &layers) {
    std::vector<std::wstring> ids;
    for (const sceneedit::Top &l : layers) ids.push_back(l.id);
    return ids;
}

// The project's own theme, the layers of its scene among it: under its components until an order says
// otherwise. A name is cut to what a theme takes, not within a character.
bool ThemeOf(const std::string &text, const std::vector<sceneedit::Top> *layers, theme::Theme *out, std::wstring *why) {
    if (!theme::Parse(text, theme::Form::Installed, out, why)) return false;
    if (!layers) return true;
    out->layers.clear();
    for (size_t n = 1; n < layers->size(); ++n) {
        std::wstring name = (*layers)[n].name.substr(0, theme::kMaxLabel);
        if (IS_HIGH_SURROGATE(name.back())) name.pop_back();
        theme::Layer l;
        l.id = (*layers)[n].id;
        l.name = std::move(name);
        out->layers.push_back(std::move(l));
    }
    return true;
}

// The order in `stack`, the background first, among the changes of `m`; none where the theme has it anyway.
void PutOrder(project::Moment *m, const std::vector<std::wstring> &stack) {
    const std::vector<sceneedit::Top> layers = LayersOf(*m);
    theme::Theme t;
    if (!ThemeOf(*m->theme, m->animation ? &layers : nullptr, &t, nullptr)) return;
    ThemeOverrides o = OverridesOf(*m->edits);
    o.order.reset();
    std::vector<std::wstring> order(stack.begin() + 1, stack.end());
    if (order != theme::Edited(t, o).Stack()) o.order = std::move(order);
    m->edits = project::Text(EditsOf(o));
}

// The picture a project shows is its theme's own once it is animated: what the author had chosen in its place
// is written into the theme, which the scene's layers are then of.
void TakeIn(project::Moment *m) {
    theme::Theme t;
    ThemeOverrides o = OverridesOf(*m->edits);
    if (!theme::Parse(*m->theme, theme::Form::Installed, &t, nullptr) || (!o.wallpaper && t.layers.empty())) return;
    t.wallpaper = theme::Edited(t, o).wallpaper;
    t.layers.clear();
    o.wallpaper.reset();
    m->theme = project::Text(theme::Normalize(t));
    m->edits = project::Text(EditsOf(o));
}

}  // namespace

std::vector<sceneedit::Top> LayersOf(const project::Moment &m) {
    if (m.animation) return sceneedit::Tops(*m.animation);
    std::vector<sceneedit::Top> layers{{L"", L"", false}};
    theme::Theme t;
    if (theme::Parse(*m.theme, theme::Form::Installed, &t, nullptr))
        for (const theme::Layer &l : theme::Edited(t, OverridesOf(*m.edits)).layers) layers.push_back({l.id, l.name, false});
    return layers;
}

std::vector<std::wstring> Restacked(const std::vector<std::wstring> &stack, const std::vector<std::wstring> &was, const std::vector<std::wstring> &now) {
    // The components directly over each layer.
    const size_t a = was.size(), b = now.size();
    std::vector<std::vector<std::wstring>> over(a);
    size_t under = 0;
    for (const std::wstring &item : stack)
        if (const auto layer = std::find(was.begin(), was.end(), item); layer != was.end()) under = (size_t)(layer - was.begin());
        else if (a) over[under].push_back(item);
    // The layers that stay where they are: the longest run of them in the same order before and after.
    std::vector<size_t> longest((a + 1) * (b + 1), 0);
    const auto at = [&](size_t i, size_t j) -> size_t & { return longest[i * (b + 1) + j]; };
    for (size_t i = a; i-- > 0;)
        for (size_t j = b; j-- > 0;) at(i, j) = was[i] == now[j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
    std::vector<std::wstring> out, held;  // `held`, the components over the last that stayed or went
    const auto append = [&out](std::vector<std::wstring> *items) {
        out.insert(out.end(), items->begin(), items->end());
        items->clear();
    };
    for (size_t i = 0, j = 0; i < a || j < b;) {
        std::vector<std::wstring> come;
        while ((i < a || j < b) && !(i < a && j < b && was[i] == now[j])) {
            if (j >= b || (i < a && at(i + 1, j) >= at(i, j + 1))) {
                // One that goes leaves its components where they are.
                append(&held);
                held = over[i++];
            } else {
                come.push_back(now[j++]);
            }
        }
        append(&come);
        append(&held);
        if (i < a && j < b) {
            out.push_back(was[i]);
            held = over[i];
            ++i, ++j;
        }
    }
    append(&held);
    // Nothing lies under the background.
    if (b) {
        const auto ground = std::find(out.begin(), out.end(), now.front());
        std::rotate(out.begin(), ground, ground + 1);
    }
    return out;
}

// --- ProjectStore ----------------------------------------------------------------------------------

ProjectStore::ProjectStore(std::wstring dir, const project::Info &info, const project::Moment &moment)
    : dir_(std::move(dir)), id_(info.id), name_(info.name), theme_(moment.theme) {
    if (moment.animation) layers_ = LayersOf(moment);
}

bool ProjectStore::LoadTheme(const std::wstring &id, theme::Theme *out, std::wstring *why) const {
    if (id != id_) return DiskStore().LoadTheme(id, out, why);
    if (!ThemeOf(*theme_, layers_ ? &*layers_ : nullptr, out, why)) return false;
    out->name = name_;
    return true;
}
// An id is never used again in the library: where both have it, they have the same.
bool ProjectStore::LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *why) const {
    if (DiskStore().LoadWallpaper(id, info, why)) return true;
    const scratch::PlainTarget own(dir_);
    return IsWallpaperId(id) && scratch::ScratchStore(own).LoadWallpaper(id, info, why);
}
bool ProjectStore::LoadComponent(const std::wstring &id, skin::Skin *component, std::wstring *why) const {
    if (DiskStore().LoadComponent(id, component, why)) return true;
    const scratch::PlainTarget own(dir_);
    return IsWallpaperId(id) && scratch::ScratchStore(own).LoadComponent(id, component, why);
}
bool ProjectStore::OwnFile(const std::wstring &id, files::Kind kind, files::File *out) const {
    if (!files::IsFileId(id) || !files::Parse(scratch::ReadText(dir_ + L"\\files\\" + id + L".ini", files::kMaxInfoBytes), out) || out->kind != kind) return false;
    out->id = id;
    out->path = dir_ + L"\\files\\" + id + (kind == files::Kind::Audio     ? L".wav"
                                                         : kind == files::Kind::Picture ? L".picture"
                                                         : kind == files::Kind::Shape   ? L".shape"
                                                                                        : L"." + out->format);
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(out->path.c_str(), GetFileExInfoStandard, &a)) return false;
    out->bytes = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    return true;
}
bool ProjectStore::LoadSound(const std::wstring &id, files::File *file, std::wstring *why) const {
    return DiskStore().LoadSound(id, file, why) || OwnFile(id, files::Kind::Audio, file);
}
bool ProjectStore::LoadFont(const std::wstring &id, files::File *file, std::wstring *why) const {
    return DiskStore().LoadFont(id, file, why) || OwnFile(id, files::Kind::Font, file);
}
bool ProjectStore::LoadPicture(const std::wstring &id, data::Picture *picture, std::wstring *why) const {
    if (DiskStore().LoadPicture(id, picture, why)) return true;
    files::File f;
    std::vector<uint8_t> bytes;
    int w = 0, h = 0;
    if (!OwnFile(id, files::Kind::Picture, &f) || !secure::ReadFileBytes(f.path, &bytes, (size_t)files::kMaxPictureFileBytes) ||
        !files::IsPictureFile(bytes.data(), bytes.size(), &w, &h, why))
        return false;
    auto pixels = std::make_shared<std::vector<uint8_t>>(bytes.begin() + (bytes.size() - (size_t)w * h * 4), bytes.end());
    picture->width = w;
    picture->height = h;
    picture->id = data::PictureId(w, h, pixels->data(), pixels->size());
    picture->bgra = std::move(pixels);
    return true;
}
bool ProjectStore::LoadShape(const std::wstring &id, files::File *file, std::wstring *why) const {
    if (DiskStore().LoadShape(id, file, why)) return true;
    files::Shape shape;
    if (!OwnFile(id, files::Kind::Shape, file) || !files::ReadShape(file->path, &shape, why, false)) return false;
    file->own = shape.own;
    return true;
}
bool ProjectStore::HasPicture(const std::wstring &path) const { return DiskStore().HasPicture(path); }
bool ProjectStore::PluginRoom(const std::wstring &pluginId, const std::wstring &themeId, long *revision) const {
    return DiskStore().PluginRoom(pluginId, themeId, revision);
}
bool ProjectStore::LoadStill(const std::wstring &id, std::wstring *path) const { return DiskStore().LoadStill(id, path); }

std::vector<WallpaperInfo> ProjectStore::Wallpapers() const {
    std::vector<WallpaperInfo> list;
    for (const std::wstring &id : FoldersIn(dir_ + L"\\wallpapers")) {
        WallpaperInfo w;
        std::wstring why;
        if (LoadWallpaper(id, &w, &why)) list.push_back(std::move(w));
        else ALOG(L"project: wallpaper %s: %s", id.c_str(), why.c_str());
    }
    return list;
}
std::vector<ComponentEntry> ProjectStore::Components() const {
    std::vector<ComponentEntry> list;
    for (const std::wstring &id : FoldersIn(dir_ + L"\\components")) {
        skin::Skin s;
        std::wstring why;
        if (LoadComponent(id, &s, &why)) list.push_back({id, s.name, s.author, false});
        else ALOG(L"project: component %s: %s", id.c_str(), why.c_str());
    }
    return list;
}

// --- as the library's stores --------------------------------------------------------------------------

const ThemeStore &Projects::Store() const { return open_ ? static_cast<const ThemeStore &>(*open_->store) : disk_.Store(); }

std::vector<ThemeEntry> Projects::Themes() const {
    std::vector<ThemeEntry> list = disk_.Themes();
    theme::Theme t;
    if (open_ && open_->store->LoadTheme(id(), &t, nullptr)) list.push_back({id(), t.name, t.author, false});
    return list;
}

namespace {
template <class T> void Join(std::vector<T> *list, std::vector<T> own) {
    for (T &o : own)
        if (std::none_of(list->begin(), list->end(), [&](const T &t) { return t.id == o.id; })) list->push_back(std::move(o));
}
}  // namespace

std::vector<WallpaperInfo> Projects::Wallpapers() const {
    std::vector<WallpaperInfo> list = disk_.Wallpapers();
    if (open_) Join(&list, open_->store->Wallpapers());
    return list;
}
std::vector<ComponentEntry> Projects::Components() const {
    std::vector<ComponentEntry> list = disk_.Components();
    if (open_) Join(&list, open_->store->Components());
    return list;
}
bool Projects::LoadFile(const std::wstring &id, files::File *out) const {
    return disk_.LoadFile(id, out) || (open_ && open_->store->OwnFile(id, files::Kind::Audio, out));
}
bool Projects::LoadFont(const std::wstring &id, files::File *out) const {
    return disk_.LoadFont(id, out) || (open_ && open_->store->OwnFile(id, files::Kind::Font, out));
}
bool Projects::LoadPicture(const std::wstring &id, files::File *out) const {
    return disk_.LoadPicture(id, out) || (open_ && open_->store->OwnFile(id, files::Kind::Picture, out));
}

Settings Projects::ReadSettings() const {
    Settings s;
    TryReadSettings(&s, nullptr);
    return s;
}

// Whether settings.ini has the theme somewhere: on a display, in a list of themes, as the one used.
static bool NamesTheme(const Settings &s, const std::wstring &id) {
    const auto in = [&](const std::vector<std::wstring> &list) { return std::find(list.begin(), list.end(), id) != list.end(); };
    return s.theme == id || in(s.recent) || in(s.favorites) || in(s.themeOrder) || in(s.rotationThemes) ||
           std::any_of(s.screens.begin(), s.screens.end(), [&](const auto &screen) { return screen.second == id; }) ||
           std::any_of(s.rotationPeriods.begin(), s.rotationPeriods.end(), [&](const RotationPeriod &p) { return in(p.themes); });
}

bool Projects::TryReadSettings(Settings *out, std::wstring *why) const {
    std::wstring reason;
    const bool read = disk_.TryReadSettings(out, why ? why : &reason);
    if (!open_) return read;
    written_ = SerializeSettings(*out);
    // What the file has under the project's id is not the project's (Open): it is not shown as if it were, and stays there.
    const auto theirs = out->themeOverrides.find(id());
    theirs_ = theirs == out->themeOverrides.end() ? std::nullopt : std::optional(theirs->second);
    if (open_->now.edits->empty()) out->themeOverrides.erase(id());
    else out->themeOverrides[id()] = OverridesOf(*open_->now.edits);
    return read;
}

bool Projects::WriteSettings(const std::wstring &text) const {
    if (!open_) return disk_.WriteSettings(text);
    Settings s = ParseSettings(text);
    Take(EditsOf(s.OverridesFor(id())));
    if (theirs_) s.themeOverrides[id()] = *theirs_;
    else s.themeOverrides.erase(id());
    bool ok = Save();
    const std::wstring rest = SerializeSettings(s);
    if (rest == written_) return ok;
    // A project is no theme to put on the logon screen, or anywhere else settings.ini names one.
    if (NamesTheme(s, id())) {
        ALOG(L"project: settings.ini would name project %s -- not written", id().c_str());
        return false;
    }
    if (!disk_.WriteSettings(rest)) return false;
    written_ = rest;
    return ok;
}

// --- the project -----------------------------------------------------------------------------------

namespace {
// Whether this version reads the theme and the scene of a project's state. A later one may have written what
// this one does not know, and everything past Open takes both as read.
bool Reads(const project::Moment &m, std::wstring *why) {
    theme::Theme t;
    if (!theme::Parse(*m.theme, theme::Form::Installed, &t, why)) return false;
    scenegraph::Document d;
    return !m.animation || scenegraph::Parse(m.animation->scene.document, scenegraph::Mode::Package, &d, why);
}
}  // namespace

bool Projects::Open(const std::wstring &dir, std::wstring *why) {
    if (open_ && SamePath(open_->folder->dir(), dir)) return true;
    std::wstring link;
    std::unique_ptr<project::Folder> f = project::Folder::Open(dir, &link);
    if (!f) return RefuseLink(link, why);
    if (!f->writable()) return Refuse("project.refused.elsewhere", why);
    if (std::wstring unread; !Reads(f->state(), &unread)) {
        ALOG(L"project: %s is not one this version reads: %s", dir.c_str(), unread.c_str());
        return Refuse("project.refused.none", why);
    }
    const std::vector<std::wstring> known = Known();
    // Before this folder is one of them; where that cannot be kept, it does not become one now.
    const bool filled = builtthemes::FillOnce(known);
    // The one things here were built or published from is the original, though a copy was opened while it could not be read.
    const builtthemes::Record built = builtthemes::Load();
    const auto home = built.homes.find(f->info().id);
    const bool original = home != built.homes.end() && builtthemes::SameFolder(home->second, builtthemes::RealFolder(dir));
    const bool copy = !original && std::any_of(known.begin(), known.end(), [&](const std::wstring &d) {
        project::Info other;
        return project::ReadInfo(d, &other) && other.id == f->info().id && !SameFolder(d, dir);
    });
    if (copy) {
        project::Info info = f->info();
        ALOG(L"project: %s is a copy of %s", dir.c_str(), info.id.c_str());
        info.id = RandomHex(8);
        info.built.clear();
        info.old.clear();
        if (!f->Change(info)) return Refuse("project.refused.disk", why);
    }
    // Ids are made at random, so only a folder somebody prepared has an installed theme's. In the window it would pass
    // for that theme, whose adjustments and Workshop item would be taken for the project's: it becomes one of its own,
    // and names no item either, as the one it names may be that theme's. A theme settings.ini still knows is one too: its
    // folder may be on a drive that is off.
    Settings set;
    disk_.TryReadSettings(&set, nullptr);
    if (ThemeExists(f->info().id) || set.themeOverrides.count(f->info().id) || NamesTheme(set, f->info().id)) {
        project::Info info = f->info();
        ALOG(L"project: %s has the id of theme %s of the library -- it gets another", dir.c_str(), info.id.c_str());
        info.id = RandomHex(8);
        info.built.clear();
        info.old.clear();
        info.item.clear();
        info.itemOf.clear();
        if (!f->Change(info)) return Refuse("project.refused.disk", why);
    }
    Close();
    theirs_.reset();
    open_ = std::make_unique<Opened>();
    open_->now = f->state();
    if (open_->now.animation) TakeIn(&open_->now);
    open_->folder = std::move(f);
    Stand(true);
    if (filled) Remember(dir);
    ALOG(L"project: %s is open (%s)", id().c_str(), dir.c_str());
    return true;
}

bool Projects::Begin(std::unique_ptr<project::Folder> f, const project::Moment &moment, const std::wstring &name, std::wstring *why) {
    if (!f) return Refuse("project.refused.folder", why);
    project::Info info;
    info.id = RandomHex(8);
    info.name = project::CleanName(name);
    if (info.name.empty()) info.name = i18n::Tr("project.unnamed");
    const std::wstring dir = f->dir();
    if (f->Gather(moment, library::Dir()) && f->Write(moment) && f->Change(info)) {
        f.reset();
        return Open(dir, why);
    }
    project::Folder::Discard(std::move(f));
    return Refuse("project.refused.disk", why);
}

bool Projects::BeginStaged(std::unique_ptr<project::Folder> f, const std::wstring &name, std::wstring *why, project::AnimationRef animation) {
    // What an import stages for a new theme: the wallpaper, and theme.xml with the clock's colours chosen
    // for it.
    const std::wstring staged = f->dir() + L"\\new", id = NewWallpaperId();
    theme::Theme t;
    if (!theme::Parse(scratch::ReadText(staged + L"\\theme.xml", theme::kMaxBytes), theme::Form::Package, &t, why) ||
        !f->TakeStaged(id)) {
        project::Folder::Discard(std::move(f));
        return Refuse("project.refused.disk", why);
    }
    secure::RemoveTree(staged);
    t.wallpaper = id;
    return Begin(std::move(f), {project::Text(theme::Normalize(t)), project::Text(""), std::move(animation)}, name, why);
}

project::Moment Projects::Plain() {
    theme::Theme t;
    t.name = L"-";
    t.wallpaper = kNoWallpaper;
    t.components.push_back({kClockComponent, kClockComponent, true, {}});
    return {project::Text(theme::Normalize(t)), project::Text(""), nullptr};
}

project::Moment Projects::FromTheme(const Library &library, const std::wstring &id) {
    return {project::Text(theme::Normalize(library.Own(id))), project::Text(EditsOf(library.settings().OverridesFor(id))), nullptr};
}

std::shared_ptr<scenedraft::Pixels> Projects::BeginStroke(Library &library, const sceneedit::AreaId &id, int width, int height, bool full,
                                                          std::wstring *mask, std::wstring *why) {
    const auto refuse = [&](const char *key) {
        Refuse(key, why);
        return nullptr;
    };
    if (!open_ || !open_->now.animation) return refuse("project.refused.gone");
    if (!EndStroke()) return refuse("project.refused.disk");
    Take(library);
    std::wstring layer, picture;
    if (!sceneedit::PictureUnder(*open_->now.animation, id, &layer, &picture)) return refuse("project.refused.gone");
    bool shared = false;
    std::wstring name = sceneedit::AreaPixels(*open_->now.animation, id, mask, &shared);
    std::shared_ptr<scenedraft::Pixels> pixels;
    if (name.empty()) {
        if (width < 1 || height < 1 || width > scenedraft::kMaxSide || height > scenedraft::kMaxSide) return refuse("project.refused.value");
        pixels = std::make_shared<scenedraft::Pixels>(
            scenedraft::Pixels{scenedraft::Format::Mask, width, height, std::vector<uint8_t>((size_t)width * height, full ? 255 : 0)});
    } else if (const scenedraft::PixelsRef was = open_->folder->Get(name); was && was->format == scenedraft::Format::Mask) {
        pixels = std::make_shared<scenedraft::Pixels>(*was);
    } else {
        return refuse("project.refused.gone");
    }
    // What is chosen, and a mask a mesh is made with, are in no scene: nothing shows them but the page.
    if (!id.chosen && id.mesh.empty() && (name.empty() || shared)) {
        // It gets a mask of its own first, in the same step: the scene shows the stroke on that.
        if (name.empty()) name = open_->folder->Put(*pixels);
        if (name.empty()) return refuse("project.refused.disk");
        if (!Set(library, sceneedit::SetArea(*open_->now.animation, id, name), nullptr, why)) return nullptr;
        sceneedit::AreaPixels(*open_->now.animation, id, mask);
    }
    open_->stroke = {id, pixels, open_->asked};
    return pixels;
}

bool Projects::EndStroke() const {
    if (!open_ || !open_->stroke.pixels) return true;
    const auto stroke = std::exchange(open_->stroke, {});
    const std::wstring name = open_->folder->Put(*stroke.pixels);
    const sceneedit::Result r = name.empty() || !open_->now.animation ? sceneedit::Result{} : sceneedit::SetArea(*open_->now.animation, stroke.on, name);
    if (!r) return false;
    project::Moment next = open_->now;
    next.animation = r.moment;
    const int asked = std::exchange(open_->asked, stroke.gesture);
    Step(std::move(next));
    open_->asked = asked;
    return true;
}

bool Projects::SetArea(Library &library, const sceneedit::AreaId &id, const scenedraft::Pixels *pixels, const project::Clicks &clicks, std::wstring *why) {
    if (!open_ || !open_->now.animation) return Refuse("project.refused.gone", why);
    if (!EndStroke()) return Refuse("project.refused.disk", why);
    Take(library);
    const std::wstring name = pixels ? open_->folder->Put(*pixels) : std::wstring();
    if (pixels && name.empty()) return Refuse("project.refused.disk", why);
    return Set(library, sceneedit::SetArea(*open_->now.animation, id, name, clicks), nullptr, why);
}

bool Projects::CutOut(Library &library, const sceneedit::CutPart &cut, const scenedrag::Canvas &canvas, std::vector<std::wstring> *made, std::wstring *why) {
    if (!open_ || !open_->now.animation) return Refuse("project.refused.gone", why);
    if (!EndStroke()) return Refuse("project.refused.disk", why);
    Take(library);
    return Set(library, sceneedit::CutOut(*open_->now.animation, cut, canvas), made, why);
}

void Projects::Close() {
    if (!open_) return;
    Save();
    // What only undoing could have brought back goes with the steps.
    open_->folder->Tidy();
    open_.reset();
}

bool Projects::Rename(const std::wstring &name, std::wstring *why) {
    project::Info info = open_ ? open_->folder->info() : project::Info{};
    info.name = project::CleanName(name);
    if (!open_ || info.name.empty()) return Refuse("project.refused.name", why);
    if (!open_->folder->Change(info)) return Refuse("project.refused.disk", why);
    Stand(true);
    return true;
}

bool Projects::Rename(const std::wstring &dir, const std::wstring &name, std::wstring *why) {
    if (open_ && SameFolder(open_->folder->dir(), dir)) return Rename(name, why);
    std::wstring link;
    const std::unique_ptr<project::Folder> f = project::Folder::Open(dir, &link);
    if (!f) return RefuseLink(link, why);
    if (!f->writable()) return Refuse("project.refused.elsewhere", why);
    project::Info info = f->info();
    info.name = project::CleanName(name);
    if (info.name.empty()) return Refuse("project.refused.name", why);
    return f->Change(info) || Refuse("project.refused.disk", why);
}

// The stores for the project as it is now, made anew when its theme or its picture's layers are others.
bool Projects::Stand(bool anew) const {
    std::vector<sceneedit::Top> layers = LayersOf(open_->now);
    if (!anew && open_->theme == open_->now.theme && layers == open_->layers) return false;
    open_->theme = open_->now.theme;
    open_->layers = std::move(layers);
    open_->store = std::make_unique<ProjectStore>(open_->folder->dir(), open_->folder->info(), open_->now);
    ++stamp_;
    return true;
}

// The background, and over it the theme's stack.
std::vector<std::wstring> Projects::Stack() const {
    theme::Theme t;
    std::vector<std::wstring> stack{open_->layers.front().id};
    if (!open_->store->LoadTheme(id(), &t, nullptr)) return stack;
    for (std::wstring &item : theme::Edited(t, OverridesOf(*open_->now.edits)).Stack()) stack.push_back(std::move(item));
    return stack;
}

bool Projects::Save() const {
    if (!open_) return true;
    const bool painted = EndStroke();
    // First what the state will name.
    const bool gathered = open_->folder->Gather(open_->now, library::Dir());
    return open_->folder->Write(open_->now) && gathered && painted;
}

bool Projects::SaveAside(std::function<void()> failed) const {
    if (!open_) return true;
    const bool painted = EndStroke();
    const bool gathered = open_->folder->Gather(open_->now, library::Dir());
    open_->folder->WriteAside(open_->now, std::move(failed));
    return gathered && painted;
}

void Projects::Gesture(int gesture, const std::wstring &step, bool live) {
    if (!open_) return;
    open_->asked = gesture;
    open_->live = live ? gesture : 0;
    open_->said = step.substr(0, 200);
    if (!gesture || step.empty()) return;
    open_->steps[gesture] = open_->said;
    // Gestures are numbered as they begin: the earliest go first.
    while (open_->steps.size() > 64) open_->steps.erase(open_->steps.begin());
}

// What the step being made is called: what its gesture was called, or the message being answered.
std::wstring Projects::StepName() const {
    const auto named = open_->asked ? open_->steps.find(open_->asked) : open_->steps.end();
    return named != open_->steps.end() ? named->second : open_->said;
}

void Projects::Step(project::Moment next) const {
    if (next == open_->now) return;
    if (!open_->asked || open_->asked != open_->gesture) {
        open_->undo.push_back({open_->now, StepName(), open_->moment});
        open_->moment = ++open_->moments;
        if (open_->undo.size() > kMostSteps) open_->undo.erase(open_->undo.begin());
        open_->dropped = std::exchange(open_->redo, {});
        open_->gesture = open_->asked;
    } else if (!open_->undo.empty() && open_->undo.back().step.empty()) {
        // A picture made a scene first is one step with what is then done to it, and is called that.
        open_->undo.back().step = StepName();
    }
    open_->now = std::move(next);
}

void Projects::Take(const std::string &edits) const {
    if (edits == *open_->now.edits) return;
    EndStroke();
    project::Moment next = open_->now;
    next.edits = project::Text(edits);
    // Another wallpaper takes the scene's place: the scene was made from the one before.
    theme::Theme t;
    open_->store->LoadTheme(id(), &t, nullptr);
    if (theme::Edited(t, OverridesOf(edits)).wallpaper != theme::Edited(t, OverridesOf(*open_->now.edits)).wallpaper) next.animation = nullptr;
    Step(std::move(next));
    Stand();
}

void Projects::Take(const Library &library) const { Take(EditsOf(library.settings().OverridesFor(id()))); }

bool Projects::Go(Library &library, std::vector<Kept> *from, std::vector<Kept> *to) {
    if (!open_) return false;
    open_->asked = 0;
    EndStroke();
    Take(library);
    if (from->empty()) return false;
    // What was done between the two goes with the other: it is what is made again, or taken back again.
    to->push_back({open_->now, from->back().step, open_->moment});
    open_->moment = from->back().moment;
    open_->now = std::move(static_cast<project::Moment &>(from->back()));
    from->pop_back();
    open_->gesture = 0;
    Stand();
    library.RereadSettings();
    library.Redraw(id());
    return true;
}

bool Projects::Cancel(Library &library, int gesture) {
    if (!open_ || !gesture) return false;
    open_->asked = gesture;
    EndStroke();
    Take(library);
    if (open_->gesture != gesture || !Go(library, &open_->undo, &open_->redo)) return false;
    open_->redo = std::exchange(open_->dropped, {});
    return true;
}

bool Projects::Animate(Library &library, std::wstring *why) {
    if (!open_) return Refuse("project.refused.none", why);
    Take(library);
    WallpaperInfo w;
    if (open_->now.animation || !open_->store->LoadWallpaper(library.Edited(id()).wallpaper, &w, nullptr) || w.kind != WallpaperKind::Image)
        return Refuse("project.refused.not_picture", why);
    const scenedraft::PixelsRef pixels = projectbuild::ReadWallpaper(w);
    if (!pixels) return Refuse("project.refused.picture", why);
    const std::wstring name = open_->folder->Put(*pixels);
    if (name.empty()) return Refuse("project.refused.disk", why);
    std::vector<sceneedit::Cut> cuts;
    for (const theme::Layer &l : library.Edited(id()).layers) {
        files::File file;
        files::Shape shape;
        std::wstring reason;
        scenedraft::Pixels cut;
        if (!open_->store->LoadShape(l.shape, &file, &reason) || !files::ReadShape(file.path, &shape, &reason)) {
            ALOG(L"project: layer %s is left out of the scene: %s", l.id.c_str(), reason.c_str());
            continue;
        }
        cut.width = shape.width;
        cut.height = shape.height;
        if (!shape.own) {
            cut.format = scenedraft::Format::Mask;
            cut.bytes = std::move(shape.pixels);
        } else {
            // Weighted by what it covers, which a project's pictures are not.
            cut.bytes.assign((size_t)cut.width * cut.height * 4, 0);
            for (int y = 0; y < shape.areaHeight; ++y)
                for (int x = 0; x < shape.areaWidth; ++x) {
                    const uint8_t *from = &shape.pixels[((size_t)y * shape.areaWidth + x) * 4];
                    uint8_t *to = &cut.bytes[((size_t)(shape.top + y) * cut.width + shape.left + x) * 4];
                    const unsigned a = std::max({from[0], from[1], from[2], from[3]});
                    for (int c = 0; a && c < 3; ++c) to[c] = (uint8_t)((from[c] * 255u + a / 2) / a);
                    to[3] = (uint8_t)a;
                }
        }
        const std::wstring kept = open_->folder->Put(cut);
        if (kept.empty()) return Refuse("project.refused.disk", why);
        cuts.push_back({l.id, l.name, shape.own ? L"" : kept, shape.own ? kept : L""});
    }
    const sceneedit::Result r = Apart(sceneedit::FromPicture(open_->folder->info().name, name, pixels->width, pixels->height, cuts));
    if (!r) return Refuse("project.refused.picture", why);
    if (TooMuch(*r.moment)) return RefuseMemory(why);
    project::Moment next = open_->now;
    TakeIn(&next);
    next.animation = r.moment;
    Put(library, std::move(next), Restacked(Stack(), Ids(open_->layers), Ids(sceneedit::Tops(*r.moment))));
    return true;
}

// In one stack no layer has the id of a component.
sceneedit::Result Projects::Apart(sceneedit::Result r) const {
    if (!r) return r;
    theme::Theme t;
    std::set<std::wstring> taken;
    if (theme::Parse(*open_->now.theme, theme::Form::Installed, &t, nullptr))
        for (const theme::Instance &i : t.components) taken.insert(i.id);
    for (const auto &[id, i] : OverridesOf(*open_->now.edits).instances) taken.insert(id);
    const std::vector<std::wstring> was = Ids(sceneedit::Tops(*r.moment));
    if (std::none_of(was.begin(), was.end(), [&](const std::wstring &id) { return taken.count(id) > 0; })) return r;
    sceneedit::Result given = sceneedit::GiveIds(*r.moment, taken);
    if (!given) return given;
    const std::vector<std::wstring> now = Ids(sceneedit::Tops(*given.moment));
    given.made = std::move(r.made);
    for (size_t n = 0; n < was.size(); ++n) std::replace(given.made.begin(), given.made.end(), was[n], now[n]);
    return given;
}

// Whether the pictures and masks of `next` take more than a draft may, and more than those of now: one that has
// too much already can still be made smaller.
bool Projects::TooMuch(const project::Animation &next) const {
    const project::Animation *now = open_->now.animation.get();
    if (now && now->scene.pixels == next.scene.pixels) return false;
    const auto bytes = [this](const project::Animation &of) {
        uint64_t all = 0;
        for (const auto &[asset, name] : of.scene.pixels) all += open_->folder->VideoBytes(name);
        return all;
    };
    const uint64_t all = bytes(next);
    return all > scenedraft::kMaxVideoBytes && (!now || all > bytes(*now));
}

bool Projects::TooMuch() const {
    if (!open_ || !open_->now.animation) return false;
    if (open_->weighed.first != open_->now.animation) {
        uint64_t all = 0;
        for (const auto &[asset, name] : open_->now.animation->scene.pixels) all += open_->folder->VideoBytes(name);
        open_->weighed = {open_->now.animation, all > scenedraft::kMaxVideoBytes};
    }
    return open_->weighed.second;
}

bool Projects::Reaches(const std::wstring &pixels, const std::array<double, 4> &part) const {
    const auto [it, unknown] = open_->reaches.try_emplace({pixels, part}, true);
    const scenedraft::PixelsRef mask = unknown ? open_->folder->Get(pixels) : nullptr;
    if (!mask || mask->format != scenedraft::Format::Mask) return it->second;
    const int left = std::clamp((int)(part[0] * mask->width), 0, mask->width), right = std::clamp((int)std::ceil(part[2] * mask->width), 0, mask->width);
    it->second = false;
    for (int y = std::max(0, (int)(part[1] * mask->height)); y < std::min(mask->height, (int)std::ceil(part[3] * mask->height)) && !it->second; ++y) {
        const uint8_t *row = &mask->bytes[(size_t)y * mask->width];
        // A part in two hundred and fifty-five is nothing that is seen.
        it->second = std::any_of(row + left, row + std::max(left, right), [](uint8_t v) { return v > 1; });
    }
    return it->second;
}

scenedrag::Canvas Projects::Bare(const sceneedit::MomentRef &m) const {
    scenedrag::Canvas c;
    c.own = [folder = open_->folder.get(), m, sizes = std::make_shared<std::map<std::wstring, scenegraph::Size>>()](const scenegraph::Placed &p) {
        const auto [it, unknown] = sizes->try_emplace(p.source);
        const auto named = m->scene.pixels.find(p.source);
        int width = 0, height = 0;
        if (unknown && named != m->scene.pixels.end() && folder->SizeOf(named->second, &width, &height)) it->second = {(double)width, (double)height};
        return it->second;
    };
    c.rig = [this, m](const std::wstring &asset) -> std::shared_ptr<const rig::Rig> {
        const auto named = m->scene.pixels.find(asset);
        if (named == m->scene.pixels.end()) return nullptr;
        const auto [it, unknown] = open_->rigs.try_emplace(named->second);
        if (const scenedraft::PixelsRef file = unknown ? open_->folder->Get(named->second) : nullptr; file && file->format == scenedraft::Format::Rig) {
            auto r = std::make_shared<rig::Rig>();
            if (rig::Read(file->bytes.data(), file->bytes.size(), r.get(), nullptr)) it->second = std::move(r);
        }
        return it->second;
    };
    return c;
}

bool Projects::Set(Library &library, const sceneedit::Result &result, std::vector<std::wstring> *made, std::wstring *why,
                   const std::vector<std::wstring> *stack) {
    sceneedit::Result r = stack ? result : Apart(result);
    // Eyes that close go with the layer they were made of.
    if (r && open_->now.animation && !r.moment->lids.empty()) {
        sceneedit::Result followed = sceneedit::FollowEyes(*r.moment, *open_->now.animation, [this](const std::wstring &pixels, const std::array<double, 4> &part) { return Reaches(pixels, part); });
        if (followed) r.moment = followed.moment;
        else r = std::move(followed);
    }
    // And the physics of bones with what carries them.
    if (r && !r.moment->physics.empty()) {
        r.moment = sceneedit::PhysicsKept(r.moment, Bare(r.moment));
        std::set<std::wstring> named;
        for (const auto &[asset, pixels] : r.moment->scene.pixels) named.insert(pixels);
        for (auto it = open_->rigs.begin(); it != open_->rigs.end();) it = named.count(it->first) ? std::next(it) : open_->rigs.erase(it);
    }
    if (!r) {
        *why = r.why;
        return false;
    }
    if (TooMuch(*r.moment)) return RefuseMemory(why);
    project::Moment next = open_->now;
    next.animation = r.moment;
    Put(library, std::move(next), stack ? *stack : Restacked(Stack(), Ids(open_->layers), Ids(sceneedit::Tops(*r.moment))));
    if (made) *made = r.made;
    return true;
}

void Projects::Put(Library &library, project::Moment next, const std::vector<std::wstring> &stack) {
    const std::shared_ptr<const std::string> edits = open_->now.edits;
    if (stack != Stack()) PutOrder(&next, stack);
    Step(std::move(next));
    if (!Stand() && *edits == *open_->now.edits) return;
    // The library has what the project had before.
    restacked_ = true;
    library.RereadSettings();
    library.Redraw(id());
}

bool Projects::Edit(Library &library, const std::vector<json::Value> &edits, std::vector<std::wstring> *made, std::wstring *why,
                    const scenedrag::Canvas &canvas, bool loops, bool fresh) {
    if (!open_ || !open_->now.animation) return Refuse("project.refused.gone", why);
    if (!EndStroke()) return Refuse("project.refused.disk", why);
    Take(library);
    // The scene when the gesture began: the last step's, once the gesture has made it.
    const bool begun = open_->asked && open_->asked == open_->gesture && !open_->undo.empty() && open_->undo.back().animation;
    const sceneedit::MomentRef was = fresh && begun ? open_->undo.back().animation : open_->now.animation, before = begun ? open_->undo.back().animation : was;
    const auto plain = [loops](const sceneedit::MomentRef &m) { return loops ? sceneedit::LoopsOpened(m) : m; };
    sceneedit::Result all{plain(was), L"", {}};
    sceneedit::With with{[this](const scenedraft::Pixels &p) { return open_->folder->Put(p); }, before == was ? all.moment : plain(before), canvas};
    std::vector<std::wstring> stack = Stack(), layers = Ids(open_->layers);
    for (const json::Value &edit : edits) {
        const json::Value &over = edit[L"over"];
        std::vector<std::wstring> moving;
        for (const json::Value &id : edit[L"ids"].Items()) moving.push_back(id.Str());
        moving = sceneedit::WithEyes(*all.moment, moving);
        const auto moves = [&moving](const std::wstring &id) { return std::find(moving.begin(), moving.end(), id) != moving.end(); };
        // Where in the scene the place in the stack is: under the next layer over it that stays.
        std::wstring under = over.Str().empty() ? stack.front() : over.Str();
        with.at.reset();
        if (over.IsString()) {
            auto it = std::find(stack.begin(), stack.end(), under);
            if (it == stack.end()) return Refuse("project.refused.gone", why);
            while (it != stack.begin() && moves(*it)) --it;
            under = moves(*it) ? L"" : *it;
            with.at = -1;
            for (; it != stack.end() && *with.at < 0; ++it)
                if (const auto layer = std::find(layers.begin(), layers.end(), *it); *it != under && !moves(*it) && layer != layers.end())
                    with.at = (int)(layer - layers.begin());
        }
        sceneedit::Result r = Apart(sceneedit::Apply(*all.moment, edit, with));
        if (!r) return Set(library, r, made, why);
        std::vector<std::wstring> now = Ids(sceneedit::Tops(*r.moment));
        stack = Restacked(stack, layers, now);
        layers = std::move(now);
        if (over.IsString()) {
            if (moving.empty()) moving = r.made;
            std::vector<std::wstring> taken;
            for (const std::wstring &id : layers)
                if (moves(id)) taken.push_back(id);
            stack.erase(std::remove_if(stack.begin(), stack.end(), moves), stack.end());
            const auto at = std::find(stack.begin(), stack.end(), under);
            stack.insert(at == stack.end() ? stack.begin() : at + 1, taken.begin(), taken.end());
            const auto ground = std::find(stack.begin(), stack.end(), layers.front());
            std::rotate(stack.begin(), ground, ground + 1);
        }
        r.made.insert(r.made.begin(), all.made.begin(), all.made.end());
        all = std::move(r);
    }
    if (loops) {
        const bool moved = std::any_of(edits.begin(), edits.end(), [](const json::Value &e) { return e[L"do"].Str() == L"keysMove"; });
        all.moment = sceneedit::LoopsKept(all.moment, was, moved ? before : was);
    }
    // One thing shown in place of another: the step is called what the last one is.
    if (fresh && begun) open_->undo.back().step = StepName();
    return Set(library, all, made, why, &stack);
}

bool Projects::MoveTo(Library &library, const std::wstring &layer, size_t to) {
    if (!open_) return false;
    Take(library);
    std::vector<std::wstring> stack = Stack();
    const auto at = std::find(stack.begin() + 1, stack.end(), layer);
    if (at == stack.end() || !open_->now.animation) return false;
    const size_t from = (size_t)(at - stack.begin()) - 1;
    stack.erase(at);
    to = std::min(to, stack.size() - 1);
    if (to == from) return false;
    json::Value edit;
    std::wstring why;
    return json::Parse(LR"([{"do":"move","ids":[")" + layer + LR"("],"over":")" + stack[to] + LR"("}])", &edit) && Edit(library, edit.Items(), nullptr, &why);
}

bool Projects::Bend(Library &library, const std::wstring &layer, const rigedit::Made &rig, bool again, std::wstring *file,
                    std::vector<std::wstring> *made, std::wstring *why, const std::wstring &kept, const scenedrag::Canvas &canvas) {
    if (!open_ || !open_->now.animation) return Refuse("project.refused.gone", why);
    if (!EndStroke()) return Refuse("project.refused.disk", why);
    Take(library);
    file->clear();
    if (rig.rig && !kept.empty()) {
        *file = kept;
    } else if (rig.rig) {
        std::vector<uint8_t> bytes = rig::Write(*rig.rig);
        const int size = (int)bytes.size();
        *file = open_->folder->Put({scenedraft::Format::Rig, size, 1, std::move(bytes)});
        if (file->empty()) return Refuse("project.refused.disk", why);
    }
    const sceneedit::Result r = sceneedit::Bend(*open_->now.animation, layer, *file, rig, canvas);
    if (!again || !r) return Set(library, r, made, why);
    open_->now.animation = r.moment;
    return true;
}

bool Projects::PutEyes(Library &library, const sceneedit::EyesMade &eyes, const rigedit::Made *rig, const std::wstring &kept, const scenedrag::Canvas &canvas,
                       std::vector<std::wstring> *made, std::wstring *why) {
    if (!open_ || !open_->now.animation) return Refuse("project.refused.gone", why);
    if (!EndStroke()) return Refuse("project.refused.disk", why);
    Take(library);
    const sceneedit::Moment &was = *open_->now.animation;
    const sceneedit::Result bent = rig ? sceneedit::Bend(was, eyes.layer, kept, *rig, canvas) : sceneedit::Result{open_->now.animation, L"", {}};
    if (!bent) return Set(library, bent, made, why);
    return Set(library, sceneedit::PutEyes(*bent.moment, was, eyes, canvas), made, why);
}

bool Projects::Picture(Library &library, const scenedraft::Pixels &pixels, const sceneedit::Place &place, const std::wstring &asset,
                       std::vector<std::wstring> *made, std::wstring *why, const std::wstring &wear, const scenedrag::Canvas &canvas) {
    if (!open_ || !open_->now.animation) return Refuse("project.refused.gone", why);
    // A mask is no picture: it is replaced by what is painted. Nor is a rig (sceneedit::Replace).
    if (asset.compare(0, 5, L"mask-") == 0) return Refuse("project.refused.value", why);
    if (!EndStroke()) return Refuse("project.refused.disk", why);
    Take(library);
    const std::wstring name = open_->folder->Put(wear.empty() ? pixels : sceneedit::Worn(pixels));
    if (name.empty()) return Refuse("project.refused.disk", why);
    const sceneedit::Moment &scene = *open_->now.animation;
    if (!wear.empty()) return Set(library, sceneedit::Wear(scene, wear, name, true), made, why);
    return Set(library, asset.empty() ? sceneedit::AddPicture(scene, name, place) : sceneedit::Replace(scene, asset, name, canvas, {(double)pixels.width, (double)pixels.height}), made, why);
}

void Projects::Write(json::Writer &w, bool dragging) const {
    if (!open_) {
        w.Null();
        return;
    }
    const project::Info &info = open_->folder->info();
    w.BeginObject().Member(L"id", info.id).Member(L"name", info.name).Member(L"folder", open_->folder->dir());
    w.Member(L"built", info.built).Member(L"canUndo", CanUndo()).Member(L"canRedo", CanRedo());
    w.Member(L"undoStep", UndoStep()).Member(L"redoStep", RedoStep()).Member(L"moment", open_->moment);
    // Whether its theme has a scene, which decides whether it can be published.
    if (!dragging || !open_->asScene) open_->asScene = projectbuild::BuiltAsScene(*open_->folder, open_->now);
    const projectbuild::AsScene as = *open_->asScene;
    w.Member(L"asScene", as == projectbuild::AsScene::No ? L"" : as == projectbuild::AsScene::Moves ? L"moves" : L"other");
    w.Key(L"scene");
    if (open_->now.animation) {
        w.BeginObject();
        sceneedit::Write(w, *open_->now.animation, [this](const std::wstring &name, int *width, int *height) { return open_->folder->SizeOf(name, width, height); });
        const sceneedit::Moment &scene = *open_->now.animation;
        w.Key(L"rigs").BeginObject();
        std::vector<std::pair<std::wstring, rig::Rig>> shaped;
        for (const auto &[id, name] : scene.scene.pixels) {
            int size = 0, rows = 0;
            if (!open_->folder->SizeOf(name, &size, &rows) || rows != 1) continue;
            const scenedraft::PixelsRef file = open_->folder->Get(name);
            rig::Rig r;
            if (!file || file->format != scenedraft::Format::Rig || !rig::Read(file->bytes.data(), file->bytes.size(), &r, nullptr)) continue;
            w.Key(id);
            rigedit::Write(w, r, id, scene.names);
            if (!r.shapes.empty()) shaped.emplace_back(id, std::move(r));
        }
        w.EndObject();
        // And the shapes each has (rigedit::WriteShapes).
        w.Key(L"shapes").BeginObject();
        for (const auto &[id, r] : shaped) {
            w.Key(id);
            rigedit::WriteShapes(w, r, id, scene.names);
        }
        w.EndObject();
        w.EndObject();
    } else {
        w.Null();
    }
    w.EndObject();
}

bool Projects::OnlyHere(const theme::Theme &shown) const {
    if (!open_) return false;
    const std::wstring own = open_->folder->dir() + L"\\files\\";
    const auto there = [](const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; };
    return std::any_of(shown.components.begin(), shown.components.end(), [&](const theme::Instance &i) {
        skin::Skin s;
        if (!open_->store->LoadComponent(i.ref, &s, nullptr)) return false;
        return !disk_.Store().LoadComponent(i.ref, &s, nullptr) || std::any_of(i.sets.begin(), i.sets.end(), [&](const auto &value) {
            return files::IsFileId(value.second) && there(own + value.second + L".ini") && !there(files::InfoPath(value.second));
        });
    });
}

// --- where projects are ----------------------------------------------------------------------------

static std::wstring RecentPath() { return paths::UserDataDir() + L"\\projects.txt"; }

std::vector<std::wstring> Projects::Recent() {
    std::vector<std::wstring> dirs;
    for (Listed &p : ReadList())
        if (p.there && p.listed && dirs.size() < kMostRecent) dirs.push_back(std::move(p.dir));
    return dirs;
}

std::vector<std::wstring> Projects::Known() {
    std::vector<std::wstring> dirs;
    for (Listed &p : ReadList())
        if (p.there) dirs.push_back(std::move(p.dir));
    return dirs;
}

// Whether the drive a path is on can be looked at, without waiting for one that is off: a network drive that is not
// connected, or a letter nothing has. One whose server does not answer is waited for once.
static bool DriveThere(wchar_t letter) {
    const wchar_t upper = (wchar_t)towupper(letter), root[] = {upper, L':', L'\\', 0}, name[] = {upper, L':', 0};
    if (upper < L'A' || upper > L'Z' || !(GetLogicalDrives() & (1u << (upper - L'A')))) return false;
    if (GetDriveTypeW(root) == DRIVE_REMOTE) {
        wchar_t share[1024];
        DWORD size = ARRAYSIZE(share);
        if (WNetGetConnectionW(name, share, &size) == ERROR_CONNECTION_UNAVAIL) return false;
    }
    // A card reader without a card is no reason for Windows to ask for one.
    DWORD mode = 0;
    const BOOL quiet = SetThreadErrorMode(SEM_FAILCRITICALERRORS, &mode);
    // Somebody may be let into a folder there and not see its root.
    const bool there = GetFileAttributesW(root) != INVALID_FILE_ATTRIBUTES || GetLastError() == ERROR_ACCESS_DENIED;
    if (quiet) SetThreadErrorMode(mode, nullptr);
    return there;
}

std::vector<Projects::Listed> Projects::ReadList() {
    std::vector<Listed> list;
    std::map<wchar_t, bool> drives;
    const std::wstring text = FromUtf8(scratch::ReadText(RecentPath(), 256 * 1024));
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find(L'\n', at), text.size());
        std::wstring_view line = Trim(std::wstring_view(text).substr(at, end - at));
        const bool listed = line.empty() || line.front() != L'-';
        if (!listed) line.remove_prefix(1);
        const std::wstring dir(line);
        project::Info info;
        // One that has been moved or deleted, or is on a drive that is not there, is kept: it comes back if that does.
        if (paths::IsPlainAbsolute(dir)) {
            const auto [drive, unknown] = drives.try_emplace((wchar_t)towupper(dir[0]), false);
            if (unknown) drive->second = DriveThere(dir[0]);
            list.push_back({dir, listed, drive->second && project::ReadInfo(dir, &info)});
        }
        at = end + 1;
    }
    return list;
}

void Projects::Remember(const std::wstring &dir) {
    std::vector<Listed> list = ReadList();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Listed &p) { return SamePath(p.dir, dir); }), list.end());
    list.insert(list.begin(), {dir, true});
    // Those that are not there go first, the longest ago opened first; many of them are kept by nobody's wish.
    for (size_t gone = std::count_if(list.begin(), list.end(), [](const Listed &p) { return !p.there; }); gone > kMostGone || list.size() > kMostKnown;) {
        const auto last = std::find_if(list.rbegin(), list.rend(), [](const Listed &p) { return !p.there; });
        if (last != list.rend()) --gone;
        list.erase(last == list.rend() ? std::prev(list.end()) : std::prev(last.base()));
    }
    WriteList(list);
}

void Projects::Unlist(const std::wstring &dir) {
    std::vector<Listed> list = ReadList();
    for (Listed &p : list)
        if (SamePath(p.dir, dir)) p.listed = false;
    WriteList(list);
}

void Projects::WriteList(const std::vector<Listed> &list) {
    std::wstring text;
    for (const Listed &p : list) text += (p.listed ? L"" : L"-") + p.dir + L"\r\n";
    const std::string bytes = ToUtf8(text);
    if (!paths::CreateDirectories(paths::UserDataDir()) || !scratch::WriteFileBytes(RecentPath(), bytes.data(), bytes.size()))
        ALOG(L"project: %s could not be written", RecentPath().c_str());
}

std::wstring Projects::NewDir(const std::wstring &name) {
    std::wstring root;
    if (!paths::Sandbox().empty()) {
        root = paths::Sandbox() + L"\\Documents";
    } else {
        wchar_t *documents = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &documents)) && documents) root = documents;
        CoTaskMemFree(documents);
        if (root.empty()) return L"";
    }
    // As Windows takes a folder's name: no characters it has another use for, no dot at either end.
    std::wstring leaf = project::CleanName(name);
    for (wchar_t &c : leaf)
        if (wcschr(L"\\/:*?\"<>|", c)) c = L' ';
    leaf = Trim(leaf);
    while (!leaf.empty() && (leaf.back() == L'.' || leaf.back() == L' ')) leaf.pop_back();
    if (leaf.empty() || leaf.front() == L'.') leaf = L"Project" + leaf;
    const std::wstring dir = root + L"\\AnimeLogon\\Projects\\" + leaf;
    for (int n = 1; n < 1000; ++n) {
        const std::wstring free = n == 1 ? dir : dir + L" (" + std::to_wstring(n) + L")";
        if (GetFileAttributesW(free.c_str()) == INVALID_FILE_ATTRIBUTES) return free;
    }
    return L"";
}

}  // namespace app
