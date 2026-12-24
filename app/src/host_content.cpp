// Components, sounds, fonts and pictures brought into the library for a theme, and taken out of it, through
// the elevated helper (commit.h); a component's logs; the lock-screen preview's next music file.
#include "host.h"
#include "host_shared.h"

#include <commdlg.h>

#include <algorithm>
#include <utility>

#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"

#include "commit.h"
#include "componentlogs.h"
#include "stagedcapabilities.h"

using namespace animelogon;

namespace app {

namespace {

// Files picked to open, any number at once: each one's full path, none when nothing was picked.
std::vector<std::wstring> PickFiles(HWND owner, const wchar_t *filter) {
    std::vector<wchar_t> buf(32768, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = (DWORD)buf.size();
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    std::vector<std::wstring> paths;
    if (!GetOpenFileNameW(&ofn)) return paths;
    // One file: its path. Several: the folder, then each name, each ending in a NUL, then another.
    const std::wstring first = buf.data();
    const wchar_t *name = buf.data() + first.size() + 1;
    if (!*name) return {first};
    for (; *name; name += wcslen(name) + 1) paths.push_back(first + (first.back() == L'\\' ? L"" : L"\\") + name);
    return paths;
}

}  // namespace

void Host::SendComponentLog(const std::wstring &id) {
    // A megabyte or two of reading at most: on this thread, as the page asks for it.
    const componentlogs::Report r = componentlogs::Read(id);
    json::Writer w;
    w.BeginObject().Member(L"type", L"componentLog").Member(L"component", id);
    w.Key(L"logs").BeginArray();
    for (const componentlogs::Log &log : r.logs) {
        w.BeginObject().Member(L"side", componentlogs::NameOf(log.side)).Member(L"path", log.path);
        w.Member(L"trimmed", log.trimmed).Member(L"unreadable", log.unreadable);
        w.Key(L"lines").BeginArray();
        for (const std::wstring &line : log.lines) w.String(line);
        w.EndArray().EndObject();
    }
    w.EndArray();
    w.Key(L"crash");
    if (r.crashed)
        w.BeginObject()
            .Member(L"side", componentlogs::NameOf(r.crashSide))
            .Member(L"when", r.crash.when.substr(0, 16))
            .Member(L"why", r.crash.why)
            .EndObject();
    else
        w.Null();
    w.Key(L"backend").BeginObject().Member(L"strikes", r.backend.strikes).Member(L"disabled", r.backend.disabled).EndObject();
    w.Key(L"frontend").BeginObject().Member(L"strikes", r.frontend.strikes).Member(L"disabled", r.frontend.disabled).EndObject();
    w.EndObject();
    Send(w);
}

void Host::ImportComponent(bool add) {
    if (RefuseWhileBusy()) return;
    const std::wstring path = PickFile(hwnd_, FiltersOf(importable::ComponentFilters()).c_str(), L"xml", false, L"");
    if (path.empty()) return;
    ImportComponentFile(path, add);
}

void Host::ImportComponentFile(const std::wstring &path, bool add) {
    if (RefuseWhileBusy()) return;
    ALOG(L"import: component %s", path.c_str());
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty()) {
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return;
    }
    const staging::Result r = staging::Guarded([&] { return staging::Component(path, dir); });
    if (!r.ok) {
        secure::RemoveTree(dir);
        Problem(i18n::Tr("msg.component_invalid", {{L"why", r.error}}));
        return;
    }
    // What it can do beyond showing things is confirmed first, while it waits staged; one of which that
    // cannot be told is not installed.
    std::vector<ComponentCapabilities> list;
    if (!StagedCapabilities(dir, &list)) {
        secure::RemoveTree(dir);
        Problem(i18n::Tr("msg.component_invalid", {{L"why", i18n::Tr("component.error.capabilities")}}));
        return;
    }
    if (AskCapabilities(list, L"component", 1)) {
        pendingComponent_ = {dir, r.name, add};
        ALOG(L"import: component %s waits for what it can do to be confirmed", r.name.c_str());
        return;
    }
    CommitComponent({dir, r.name, add});
}

bool Host::AskCapabilities(const std::vector<ComponentCapabilities> &list, const std::wstring &what, int count) {
    if (list.empty()) return false;
    asking_ = {};
    WriteCapabilities(asking_, what, count, list);
    Send(asking_);
    return true;
}

void Host::ConfirmCapabilities(bool accepted) {
    asking_ = {};
    if (!pendingComponent_.dir.empty()) {
        const PendingComponent pending = std::move(pendingComponent_);
        pendingComponent_ = {};
        if (accepted) return CommitComponent(pending);
        ALOG(L"import: what component %s can do was not confirmed -- nothing installed", pending.name.c_str());
        secure::RemoveTree(pending.dir);
        Toast(i18n::Tr("msg.import_cancelled"));
        SendState();
        return;
    }
    if (pendingBuild_) {
        pendingBuild_ = false;
        // Not confirmed: the building ends as one declined at the administrator's prompt does.
        if (!accepted) {
            ALOG(L"project: what its components can do was not confirmed -- nothing installed");
            cancel_ = true;
        }
        return ProjectDone();
    }
    if (!pendingThemes_) return;
    pendingThemes_ = false;
    // Not confirmed: the import ends as the busy bar's Cancel ends it, with nothing installed.
    if (!accepted) {
        ALOG(L"import: what the themes' components can do was not confirmed -- nothing installed");
        cancel_ = true;
    }
    FinishImport();
}

void Host::CommitComponent(const PendingComponent &pending) {
    const std::wstring &dir = pending.dir;
    const bool add = pending.add;
    const std::wstring id = NewComponentId();
    const int code = commit::RunElevated(hwnd_, L"--commit-component " + id + L" " + commit::Quote(dir));
    secure::RemoveTree(dir);
    if (code == commit::kOk) {
        library_.Reload();
        // Installed on its own: deleting a theme never takes it (settings.h standalone_components).
        if (library_.MarkStandalone(id)) Save();
        Toast(i18n::Tr("msg.imported_component", {{L"name", pending.name}}));
        if (add && !library_.open().empty()) {
            const std::wstring instance = library_.AddInstance(id);
            if (!instance.empty()) {
                json::Writer w;
                w.BeginObject().Member(L"type", L"added").Member(L"instance", instance).EndObject();
                Send(w);
            }
            Edited(!instance.empty(), false, 0);
            return;
        }
    } else if (code == commit::kDeclined) {
        Toast(i18n::Tr("msg.import_cancelled"));
    } else {
        Problem(i18n::Tr("msg.import_write.component"));
    }
    SendState();
}

void Host::RemoveComponent(const std::wstring &id) {
    if (RefuseWhileBusy() || IsBuiltInComponent(id)) return;
    const auto entry = std::find_if(library_.components().begin(), library_.components().end(),
                                    [&](const ComponentEntry &c) { return c.id == id; });
    if (entry == library_.components().end()) return;
    const std::wstring name = entry->name;
    const int code = commit::RunElevated(hwnd_, L"--remove-component " + id);
    library_.Reload();
    const bool gone = std::none_of(library_.components().begin(), library_.components().end(),
                                   [&](const ComponentEntry &c) { return c.id == id; });
    // The themes that showed it show it as missing until it is installed again; it is no longer
    // one the person installed on their own.
    if (gone && library_.ForgetComponent(id)) Save();
    pictures_.Forget();
    if (code == commit::kOk && gone) Toast(i18n::Tr("msg.component_deleted", {{L"name", name}}));
    else if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else Problem(i18n::Tr("msg.component_delete_failed", {{L"name", name}}));
    if (!library_.open().empty()) RenderPreview();
    SendState();
    if (!library_.open().empty()) SendPreview(0);
}

void Host::AddComponentTo(const std::wstring &component, const std::wstring &theme) {
    const ThemeEntry *e = library_.Entry(theme);
    if (!e) return;
    const std::wstring name = e->builtIn ? i18n::Label(e->name) : e->name;
    if (library_.AddInstanceTo(theme, component).empty()) {
        Problem(i18n::Tr("msg.component_no_room", {{L"name", name}}));
        return;
    }
    Save();
    Toast(i18n::Tr("msg.component_added", {{L"name", name}}));
    if (library_.open() == theme) RenderPreview();
    SendState();
    if (library_.open() == theme) SendPreview(0);
}

void Host::ImportSound(bool music, const std::wstring &setting) {
    if (RefuseWhileBusy() || library_.open().empty()) return;
    if (!setting.empty()) music = true;  // as long as music may be
    const std::wstring filter =
        Filters({{i18n::Tr("filter.sounds"), L"*.wav;*.mp3;*.m4a;*.aac;*.flac;*.wma;*.ogg;*.opus"}, {i18n::Tr("filter.all"), L"*.*"}});
    // The theme's music takes several files at once, added after those it plays.
    const bool several = music && setting.empty();
    std::vector<std::wstring> picked;
    if (several) picked = PickFiles(hwnd_, filter.c_str());
    else if (std::wstring one = PickFile(hwnd_, filter.c_str(), nullptr, false, L""); !one.empty()) picked.push_back(std::move(one));
    if (picked.empty()) return;
    std::vector<std::wstring> kept;  // the library files they are now, in the order picked
    std::wstring keptName;            // the name of the last of them
    int code = commit::kOk;
    for (const std::wstring &path : picked) {
        const std::wstring dir = staging::NewImportDir();
        if (dir.empty()) {
            Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
            break;
        }
        std::wstring id;
        double seconds = 0;
        // A greeting is a short sound; music may last as long as the library keeps any (files.h).
        // Decoding minutes of it takes a moment, during which the window waits.
        const HCURSOR was = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        const staging::Result r = staging::Guarded(
            [&] { return staging::Sound(path, dir, music ? files::kMaxSoundSeconds : scenegraph::kMaxSoundSeconds, &id, &seconds); });
        SetCursor(was);
        if (!r.ok) {
            secure::RemoveTree(dir);
            Problem(r.error);
            continue;  // the others still come in
        }
        // Kept by its content: a file the library has already needs no prompt.
        files::File known;
        code = library_.stores().LoadFile(id, &known) ? commit::kOk
                                                       : commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" audio");
        secure::RemoveTree(dir);
        if (code != commit::kOk) break;
        kept.push_back(id);
        keptName = r.name;
    }
    if (!kept.empty() && !setting.empty()) {
        Toast(i18n::Tr("msg.sound_set", {{L"name", keptName}}));
        Edited(library_.SetValue(L"wallpaper", setting, kept.front(), 0), false, 0);
        return;
    }
    if (!kept.empty() && music) {
        // Those that came in before one was declined or could not be written are added all the same.
        Toast(kept.size() == 1 ? i18n::Tr("msg.music_added", {{L"name", keptName}})
                               : i18n::Tr("msg.music_added_several", {{L"n", std::to_wstring(kept.size())}}));
        Edited(library_.AddMusic(kept), false, 0);
        if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
        else if (code != commit::kOk) Problem(i18n::Tr("msg.import_write.sound"));
        return;
    }
    if (!kept.empty()) {
        Toast(i18n::Tr("msg.greeting_added", {{L"name", keptName}}));
        Edited(library_.AddGreetingSound(kept.front()), false, 0);
        return;
    }
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
    else if (code != commit::kOk) Problem(i18n::Tr("msg.import_write.sound"));
    SendState();  // nothing came in; a file that could not be read has said why already
}

void Host::NextPreviewMusic(const std::wstring &theme) {
    // The next of the theme's music files for its lock-screen preview, drawn as the logon screen draws
    // (overlay.cpp DrawMusicFiles) from what this person's previews have drawn of it before, kept
    // beside the app's own data: never the one just played while there are two or more.
    if (!library_.Entry(theme)) return;
    const music::Music m = library_.Music(theme);
    if (m.source != music::Source::File || m.tracks.empty()) return;
    std::vector<std::wstring> ids;
    for (const music::Track &t : m.tracks) ids.push_back(t.file);
    const std::wstring path = paths::UserDataDir() + L"\\music-preview.txt";
    std::vector<uint8_t> bytes;
    draw::Memory memory;
    if (secure::ReadFileBytes(path, &bytes, 256 * 1024))
        memory = draw::Memory::Parse(FromUtf8(std::string_view((const char *)bytes.data(), bytes.size())));
    static draw::Source source = draw::Source::Fresh();
    const std::wstring drawn = memory.Next(theme, ids, source);
    const std::string text = ToUtf8(memory.Serialize());
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0;
        WriteFile(f, text.data(), (DWORD)text.size(), &wrote, nullptr);
        CloseHandle(f);
    }
    json::Writer w;
    w.BeginObject().Member(L"type", L"musicNext").Member(L"theme", theme).Member(L"file", drawn).EndObject();
    Send(w);
}

void Host::ChooseStill() {
    if (RefuseWhileBusy() || library_.open().empty()) return;
    // The preview of the open theme's web wallpaper looked at last: the theme page's, or the lock
    // screen preview's, at whatever size it is drawn.
    const std::wstring prefix = library_.open() + L"/web/";
    SceneEntry *seen = nullptr;
    for (auto &[key, entry] : scenePreviews_)
        if (key.compare(0, prefix.size(), prefix) == 0 && entry.web && !entry.failed && (!seen || entry.used > seen->used)) seen = &entry;
    std::vector<uint8_t> still;
    std::wstring why;
    if (!seen || !seen->web->Still(&still, &why)) {
        Problem(i18n::Tr("msg.still_none"));
        return;
    }
    // Staged as a picture for a page is (staging.h PageFile), from a file of its own beside it.
    const std::wstring source = staging::NewImportDir(), dir = staging::NewImportDir();
    if (source.empty() || dir.empty()) {
        if (!source.empty()) secure::RemoveTree(source);
        if (!dir.empty()) secure::RemoveTree(dir);
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return;
    }
    std::wstring id, kind;
    staging::Result r;
    const std::wstring file = source + L"\\still.bmp";
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    const bool written = h != INVALID_HANDLE_VALUE && WriteFile(h, still.data(), (DWORD)still.size(), &wrote, nullptr) && wrote == still.size();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (written) r = staging::Guarded([&] { return staging::PageFile(file, dir, true, false, &id, &kind); });
    else r.error = i18n::Tr("error.temp_file");
    secure::RemoveTree(source);
    if (!r.ok) {
        secure::RemoveTree(dir);
        Problem(r.error);
        return;
    }
    files::File known;
    const int code = library_.stores().LoadMedia(id, &known) ? commit::kOk
                                                             : commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" image");
    secure::RemoveTree(dir);
    if (code == commit::kOk) {
        ALOG(L"web wallpaper: the preview's frame is %s's still", library_.open().c_str());
        Toast(i18n::Tr("msg.still_set"));
        Edited(library_.SetStill(id), false, 0);
        return;
    }
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
    else Problem(i18n::Tr("msg.import_write.still"));
    SendState();
}

void Host::ImportPageFile(const std::wstring &key) {
    if (RefuseWhileBusy() || library_.open().empty()) return;
    websettings::Document d;
    const websettings::Setting *s = library_.LoadWeb(library_.open(), &d) ? d.Find(key) : nullptr;
    if (!s || s->kind != websettings::Kind::File) return;
    // A setting for a video takes a sound as well: pages play their music through one.
    const bool images = s->accept != L"video", videos = s->accept != L"image";
    constexpr const wchar_t *kPictures = L"*.png;*.jpg;*.jpeg;*.gif;*.webp;*.bmp";
    constexpr const wchar_t *kVideos = L"*.mp4;*.webm;*.wav;*.mp3;*.m4a;*.aac;*.flac;*.wma;*.ogg;*.opus";
    const std::wstring both = std::wstring(kPictures) + L";" + kVideos;
    const std::wstring filters = images && videos ? Filters({{i18n::Tr("filter.page_files"), both.c_str()},
                                                             {i18n::Tr("filter.pictures"), kPictures},
                                                             {i18n::Tr("filter.videos_sounds"), kVideos},
                                                             {i18n::Tr("filter.all"), L"*.*"}})
                                 : images ? Filters({{i18n::Tr("filter.pictures"), kPictures}, {i18n::Tr("filter.all"), L"*.*"}})
                                          : Filters({{i18n::Tr("filter.videos_sounds"), kVideos}, {i18n::Tr("filter.all"), L"*.*"}});
    const std::wstring path = PickFile(hwnd_, filters.c_str(), nullptr, false, L"");
    if (path.empty()) return;
    // A video may be large: staged on the install drive where it can be, as a web wallpaper is.
    const std::wstring dir = staging::NewImportDir(videos);
    if (dir.empty()) {
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return;
    }
    // A sound is kept as the library keeps every sound; a picture or a video as it is.
    std::wstring id, kind;
    std::wstring ext = path.substr(path.find_last_of(L'.') + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
    const bool sound = videos && (ext == L"wav" || ext == L"mp3" || ext == L"m4a" || ext == L"aac" || ext == L"flac" || ext == L"wma" ||
                                  ext == L"ogg" || ext == L"opus");
    const HCURSOR was = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    double seconds = 0;
    const staging::Result r = staging::Guarded([&] {
        return sound ? staging::Sound(path, dir, files::kMaxSoundSeconds, &id, &seconds) : staging::PageFile(path, dir, images, videos, &id, &kind);
    });
    SetCursor(was);
    if (sound) kind = L"audio";
    if (!r.ok) {
        secure::RemoveTree(dir);
        Problem(r.error);
        return;
    }
    // Kept by its content: a file the library has already needs no prompt.
    files::File known;
    const bool have = sound ? library_.stores().LoadFile(id, &known) : library_.stores().LoadMedia(id, &known);
    const int code = have ? commit::kOk : commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" " + kind);
    secure::RemoveTree(dir);
    if (code == commit::kOk) {
        ALOG(L"web wallpaper: %s is setting %s's %s", r.name.c_str(), library_.open().c_str(), key.c_str());
        Toast(i18n::Tr("msg.page_file_set", {{L"name", r.name}}));
        Edited(library_.SetValue(L"wallpaper", key, id, 0), false, 0);
        return;
    }
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
    else Problem(i18n::Tr("msg.import_write.page_file"));
    SendState();
}

void Host::ImportFont(const std::wstring &instance, const std::wstring &key) {
    if (RefuseWhileBusy() || (!instance.empty() && library_.open().empty())) return;
    const std::wstring path =
        PickFile(hwnd_, Filters({{i18n::Tr("filter.fonts"), L"*.ttf;*.otf;*.ttc"}, {i18n::Tr("filter.all"), L"*.*"}}).c_str(),
                 nullptr, false, L"");
    if (path.empty()) return;
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty()) {
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return;
    }
    std::wstring id, family;
    const staging::Result r = staging::Guarded([&] { return staging::Font(path, dir, &id, &family); });
    if (!r.ok) {
        secure::RemoveTree(dir);
        Problem(r.error);
        return;
    }
    // Kept by its content: a file the library has already needs no prompt.
    files::File known;
    const int code = library_.stores().LoadFont(id, &known) ? commit::kOk
                                                           : commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" font");
    secure::RemoveTree(dir);
    if (code == commit::kOk) {
        Toast(i18n::Tr("msg.font_set", {{L"name", family}}));
        // Themes may have named it before it was here, imported without the font files exported beside
        // them: what was drawn of those in the default font is drawn again.
        pictures_.ForgetFonts();
        live_.Forget();
        const std::map<std::wstring, std::vector<std::wstring>> users = library_.FileUsers();
        if (const auto named = users.find(id); named != users.end())
            for (const std::wstring &theme : named->second) library_.Redraw(theme);
        // The state that follows lists the new font beside the value that names it.
        if (!instance.empty()) {
            Edited(library_.SetValue(instance, key, id, 0), false, 0);
            return;
        }
        if (!library_.open().empty()) {
            RenderPreview(false);
            SendPreview(0);
        }
        SendState();
        return;
    }
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
    else Problem(i18n::Tr("msg.import_write.font"));
    SendState();
}

void Host::ImportPicture(const std::wstring &instance, const std::wstring &key) {
    if (RefuseWhileBusy() || library_.open().empty()) return;
    // Only a <picture> setting of one of the open theme's instances.
    const theme::Theme shown = library_.Edited(library_.open());
    const theme::Instance *placed = shown.Find(instance);
    skin::Skin skin;
    const skin::Setting *setting = placed && library_.LoadSkin(placed->ref, &skin) ? skin.Find(key) : nullptr;
    if (!setting || setting->kind != skin::SettingKind::Picture) return;
    // The types the wallpaper import takes as pictures (importable.h).
    const std::wstring path = PickFile(
        hwnd_,
        Filters({{i18n::Tr("filter.pictures"), importable::Patterns(importable::kPictures).c_str()}, {i18n::Tr("filter.all"), L"*.*"}}).c_str(),
        nullptr, false, L"");
    if (path.empty()) return;
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty()) {
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return;
    }
    // Decoded here, as the person: a large photo takes a moment, during which the window waits.
    std::wstring id;
    const HCURSOR was = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    const staging::Result r = staging::Guarded([&] { return staging::Picture(path, dir, &id); });
    SetCursor(was);
    if (!r.ok) {
        secure::RemoveTree(dir);
        Problem(r.error);
        return;
    }
    if (!library_.RoomForPicture(instance, key, id)) {
        secure::RemoveTree(dir);
        ALOG(L"picture: %s would be theme %s's picture number %zu -- refused", r.name.c_str(), library_.open().c_str(),
             package::kMaxPictures + 1);
        Problem(i18n::Tr("msg.picture_limit", {{L"n", std::to_wstring(package::kMaxPictures)}}));
        return;
    }
    // Kept by its content: a picture the library has already needs no prompt.
    files::File known;
    const int code = library_.stores().LoadPicture(id, &known) ? commit::kOk
                                                              : commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" picture");
    secure::RemoveTree(dir);
    if (code == commit::kOk) {
        ALOG(L"picture: %s is setting %s's %s.%s", r.name.c_str(), library_.open().c_str(), instance.c_str(), key.c_str());
        Toast(i18n::Tr("msg.picture_set", {{L"name", r.name}}));
        Edited(library_.SetValue(instance, key, id, 0), false, 0);
        return;
    }
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
    else Problem(i18n::Tr("msg.import_write.picture"));
    SendState();
}

const std::vector<uint8_t> &Host::PictureThumbnail(const std::wstring &id) {
    static const std::vector<uint8_t> none;
    if (!files::IsFileId(id)) return none;
    if (const auto it = thumbnails_.find(id); it != thumbnails_.end()) return it->second;
    data::Picture whole;
    Picture shrunk;  // not `small`, which rpcndr.h defines as a macro
    if (!files::LoadPicture(id, &whole) || !Thumbnail(whole, kThumbnailSide, &shrunk)) return none;
    if (thumbnails_.size() >= 64) thumbnails_.clear();
    return thumbnails_[id] = Png(shrunk);
}

void Host::MovePictures() {
    const std::set<std::wstring> now = library_.NamedFiles();
    if (!namedKnown_) {
        named_ = now;
        namedKnown_ = true;
        return;
    }
    const PictureMoves moves = PicturesMoved(named_, now, [this](const std::wstring &id) {
        files::File f;
        return library_.stores().LoadPicture(id, &f);
    }, bin_);
    named_ = now;
    // Put back first: an undo that brings one picture back often lets go of the one chosen after it.
    for (const std::wstring &id : moves.restore) {
        const std::wstring dir = staging::NewImportDir();
        const int code = !dir.empty() && bin_.Stage(id, dir) ? commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" picture")
                                                              : commit::kFailed;
        if (!dir.empty()) secure::RemoveTree(dir);
        if (code == commit::kOk) bin_.Drop(id);
        ALOG(L"picture: %s, named again, %s", id.c_str(), code == commit::kOk ? L"is back in the library" : L"could not be put back");
    }
    for (const std::wstring &id : moves.remove) {
        if (!bin_.Keep(id)) ALOG(L"picture: %s could not be read before it goes -- undoing will not bring it back", id.c_str());
        const int code = commit::RunElevated(hwnd_, L"--remove-file " + id);
        if (code == commit::kOk) thumbnails_.erase(id);
        else bin_.Drop(id);
        ALOG(L"picture: %s, which nothing names any more, %s", id.c_str(),
             code == commit::kOk          ? L"is removed from the library"
             : code == commit::kDeclined ? L"stays: the prompt was declined"
                                         : L"could not be removed");
    }
}

void Host::RemoveFont(const std::wstring &id) {
    files::File font;
    if (RefuseWhileBusy() || !library_.stores().LoadFont(id, &font)) return;
    // The file goes first: were the prompt declined, nothing would have changed. The previews let go
    // of the font they drew with, so that the file is not held open while it is removed.
    pictures_.Forget();
    const int code = commit::RunElevated(hwnd_, L"--remove-file " + id);
    files::File left;
    if (code == commit::kDeclined) {
        Toast(i18n::Tr("msg.cancelled"));
    } else if (library_.stores().LoadFont(id, &left)) {
        Problem(i18n::Tr("msg.font_remove_failed", {{L"name", font.family}}));
    } else {
        // Gone, whatever the code said: the themes that showed it show the default font now.
        if (library_.ForgetFont(id) > 0) Save();
        Toast(i18n::Tr("msg.font_removed", {{L"name", font.family}}));
        if (!library_.open().empty()) {
            RenderPreview(false);
            SendPreview(0);
        }
    }
    SendState();
}

// A scene, web wallpaper or plugin the logon screen stopped after failing there: its failures are forgotten,
// and the next lock tries it again.
void Host::RetryWallpaper(const std::wstring &id) {
    if (RefuseWhileBusy() || !IsWallpaperId(id)) return;
    const int code = commit::RunElevated(hwnd_, L"--retry-wallpaper " + id);
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else if (code == commit::kOk) Toast(i18n::Tr("msg.wallpaper_retry"));
    else Problem(i18n::Tr("msg.wallpaper_retry_failed"));
    SendState();
}

}  // namespace app
