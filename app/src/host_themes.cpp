// The theme library's actions on a theme -- copy, rename, credit, delete, export -- and the components' colours
// chosen again for another wallpaper; the diagnostics; AnimeLogon switched on and off.
#include "host.h"
#include "host_shared.h"

#include <mfapi.h>
#include <shlobj.h>

#include <algorithm>
#include <utility>

#include "animelogon/autocolor.h"
#include "animelogon/background.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/others.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"

#include "commit.h"
#include "diagnostics.h"
#include "exporter.h"
#include "lockscreen.h"

using namespace animelogon;

namespace app {

std::wstring Host::CommitTheme(const theme::Theme &t, const std::wstring &then) {
    // Written and read back as the elevated helper will read it.
    const std::string text = theme::Normalize(t);
    theme::Theme check;
    std::wstring error;
    if (!theme::Parse(text, theme::Form::Installed, &check, &error)) {
        Problem(i18n::Tr("msg.save_theme_failed", {{L"why", error}}));
        return L"";
    }
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty() || !WriteBytes(dir + L"\\theme.xml", text)) {
        if (!dir.empty()) secure::RemoveTree(dir);
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return L"";
    }
    const std::wstring id = NewThemeId();
    const int code = commit::RunElevated(hwnd_, L"--commit-theme " + id + L" " + commit::Quote(dir) + then);
    secure::RemoveTree(dir);
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else if (code != commit::kOk && !ThemeExists(id)) Problem(i18n::Tr("msg.write_failed"));
    return ThemeExists(id) ? id : L"";
}

const std::vector<Picture> &Host::FramesOf(const std::wstring &ref) {
    for (const auto &[id, frames] : frames_)
        if (id == ref) return frames;
    std::vector<Picture> frames;
    if (ref == kDefaultWallpaper) {
        Picture p;
        p.width = 480;
        p.height = 270;
        p.bgra = background::Pixels((int)p.width, (int)p.height);
        frames.push_back(std::move(p));
    } else if (ref != kNoWallpaper) {
        for (const WallpaperInfo &w : library_.wallpapers())
            if (w.id == ref && !w.builtIn)
                // An HDR video's: its still, or its SDR copy's frames.
                frames = w.kind == WallpaperKind::Video && (HdrVideoOf(w) == HdrTransfer::None || w.imagePath.empty())
                             ? staging::WallpaperFrames(SdrVideoPath(w), true)
                             : staging::WallpaperFrames(w.imagePath, false);
    }
    if (frames_.size() >= 4) frames_.erase(frames_.begin());
    frames_.emplace_back(ref, std::move(frames));
    return frames_.back().second;
}

Rechosen Host::Rechoose(const std::wstring &ref) {
    Rechosen out;
    const std::wstring id = library_.open();
    if (id.empty()) return out;
    const theme::Theme edited = library_.Edited(id), own = library_.Own(id);
    const std::vector<Picture> mine = FramesOf(own.wallpaper), was = FramesOf(edited.wallpaper), now = FramesOf(ref);
    // The new wallpaper's focal point, as SetWallpaper gives it.
    const Focus focus = ref == own.wallpaper ? own.focus : Focus{};
    const autocolor::Shape shape = autocolor::PrimaryShape();
    SkinPreview preview;
    for (const theme::Instance &i : edited.components) {
        skin::Skin skin;
        if (!i.visible || !library_.LoadSkin(i.ref, &skin)) continue;
        skin::Values values;
        for (const auto &[key, value] : i.sets)
            if (skin::Accepts(skin, key, value)) values[key] = value;
        // Chosen from what the choice does not touch, as when the theme was made.
        const skin::Values base = autocolor::Untouched(skin, values);
        out.instances[i.id] = {autocolor::ForComponent(preview, skin, base, mine, shape, own.fit, own.focus),
                               autocolor::ForComponent(preview, skin, base, was, shape, edited.fit, edited.focus),
                               autocolor::ForComponent(preview, skin, base, now, shape, edited.fit, focus)};
    }
    return out;
}

void Host::CopyTheme(const std::wstring &id, const std::wstring &name) {
    // A plugin's theme is the plugin's one theme (Library::PluginOf).
    if (!library_.Entry(id) || !library_.PluginOf(id).empty()) return;
    // The copy is the theme as it shows now, with its edits made part of it.
    theme::Theme t = library_.Edited(id);
    const ThemeOverrides edits = library_.settings().OverridesFor(id);
    t.name = name;
    const std::wstring added = CommitTheme(t);
    if (added.empty()) return;
    // Read again before it is saved: other windows may have saved while the prompt was up.
    library_.Reload();
    // The edits theme.xml has no place for -- the greeting, the wallpaper's values and whether it takes
    // clicks -- stay in settings.ini, for the copy as for the theme.
    if (library_.CarrySettingsOnly(edits, added)) Save();
    Toast(i18n::Tr("msg.created", {{L"name", name}}));
    SendState();
}

void Host::RenameTheme(const std::wstring &id, const std::wstring &name) {
    const ThemeEntry *e = library_.Entry(id);
    if (!e || e->builtIn) return;
    theme::Theme t = library_.Own(id);
    t.name = name;
    Rewrite(id, t, i18n::Tr("msg.renamed", {{L"name", name}}));
}

void Host::CreditTheme(const std::wstring &id, const std::wstring &author, const theme::Credit &credit) {
    const ThemeEntry *e = library_.Entry(id);
    if (!e || e->builtIn) return;
    // What the page sends is the person's to say, but must still be what theme.xml holds.
    const std::wstring who(Trim(author));
    const theme::Credit where{std::wstring(Trim(credit.name)), std::wstring(Trim(credit.workshop))};
    if ((!who.empty() && !theme::IsLabel(who)) || !theme::IsCredit(where)) return;
    theme::Theme t = library_.Own(id);
    if (t.author == who && t.credit == where) return;
    t.author = who;
    t.credit = where;
    Rewrite(id, t, i18n::Tr("msg.credited", {{L"name", t.name}}));
}

void Host::Rewrite(const std::wstring &id, const theme::Theme &t, const std::wstring &done) {
    // What theme.xml says is in the protected file, and installed entries are never written over:
    // the theme goes in again under a new id, and the old entry goes, on one prompt.
    const std::wstring added = CommitTheme(t, L" --remove-theme " + id);
    if (added.empty()) return;
    // What other windows saved while the prompt was up is read before the overrides move, so that
    // saving them does not put back what this window read before.
    library_.RereadSettings();
    if (!ThemeExists(id)) {
        library_.Move(id, added);
        // The Workshop item it was installed from, or published as, is the new entry's.
        steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
        if (records.Move(steam_workshop::Kind::Theme, id, added) && !steam_workshop::SaveRecords(steam_workshop::RecordsPath(), records))
            ALOG(L"steam: %s could not be written", steam_workshop::RecordsPath().c_str());
    }
    Save();
    library_.Reload();
    Toast(done);
    if (library_.open() == added) RenderPreview();
    SendState();
    if (library_.open() == added) SendPreview(0);
}

void Host::RemoveTheme(const std::wstring &id) {
    const ThemeEntry *e = library_.Entry(id);
    if (!e || e->builtIn) return;
    const std::wstring name = e->name;
    std::vector<std::wstring> wallpapers, components;
    library_.OnlyUsedBy(id, &wallpapers, &components);
    // One prompt for all of it; the theme goes first, so nothing is left naming what goes after.
    std::wstring args = L"--remove-theme " + id;
    for (const std::wstring &w : wallpapers) args += L" --remove-wallpaper " + w;
    for (const std::wstring &c : components) args += L" --remove-component " + c;
    const int code = commit::RunElevated(hwnd_, args);
    const bool gone = code != commit::kDeclined && !ThemeExists(id);
    if (gone) {
        // As when a theme is renamed: what others saved meanwhile is read first.
        library_.RereadSettings();
        library_.Forget(id);
        // A component that went is no longer one installed on its own (a plugin's, which went with it).
        for (const std::wstring &c : components)
            if (GetFileAttributesW(ComponentDir(c).c_str()) == INVALID_FILE_ATTRIBUTES) library_.ForgetComponent(c);
        Save();
    }
    library_.Reload();
    pictures_.Forget();
    // A plugin that went with it is no longer listed as turned off.
    if (library_.DropRemovedPlugins()) Save();
    if (code == commit::kOk) Toast(i18n::Tr("msg.deleted", {{L"name", name}}));
    else if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else if (gone) Problem(i18n::Tr("msg.deleted_partly", {{L"name", name}}));
    else Problem(i18n::Tr("msg.delete_failed"));
    SendState();
    // A theme from the Workshop that goes is no longer installed there.
    if (gone && steam_ && !steamShown_.empty()) SendSteamItems();
}

void Host::ExportTheme(const std::wstring &id, const json::Value &pictures, bool fonts) {
    if (RefuseWhileBusy()) return;
    const ThemeEntry *e = library_.Entry(id);
    // A package cannot carry a plugin, which comes only as the .alplugin file it was installed from.
    if (!e || !library_.PluginOf(id).empty()) return;
    // The pictures the person chose for its components may be their own photos, or someone else's:
    // whether they go with it is asked each time, and only when the library has any to carry. Without
    // them their settings go empty in the package (exporter.h). In the same dialog, whether the font
    // files it uses are copied beside it.
    const std::vector<files::File> used = exporter::FontsOf(id, library_.settings(), DiskStore());
    if (!pictures.IsBool()) {
        const size_t kept = library_.PicturesKept(id);
        if (kept || !used.empty()) {
            json::Writer w;
            w.BeginObject().Member(L"type", L"export").Member(L"theme", id).Member(L"pictures", (int)kept);
            w.Member(L"fonts", !used.empty()).EndObject();
            Send(w);
            return;
        }
    }
    const bool withPictures = pictures.Bool();
    const std::wstring name = e->builtIn ? i18n::Label(e->name) : e->name;
    const std::wstring path = PickFile(hwnd_, Filters({{i18n::Tr("filter.theme_export"), L"*.altheme"}, {i18n::Tr("filter.all"), L"*.*"}}).c_str(), L"altheme",
                                       true, FileNameFor(name) + L".altheme");
    if (path.empty() || RefuseWhileBusy()) return;
    // Putting the sound back into a video and packing it can take a while for a long one, which
    // the window does not wait for. The exporter says nothing of how far it is, so the bar only
    // says that it is under way.
    exportPath_ = path;
    exportError_.clear();
    exportFonts_ = {};
    exportOk_ = false;
    exportCancel_ = false;
    exporting_ = true;
    Busy(i18n::Tr("busy.exporting", {{L"name", name}}), -1);
    ALOG(L"export: %s to %s%s%s", id.c_str(), path.c_str(), withPictures ? L", with its pictures" : L"", fonts ? L", its fonts beside it" : L"");
    // The theme as it is now: the settings are copied, and the stores are only read.
    exporter_ = std::thread([this, id, path, withPictures, fonts, used, settings = library_.settings()] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::wstring error;
        // A cancel stops it between gathering the files (the sound encoded into the video) and packing them.
        const bool ok = exporter::Export(id, settings, DiskStore(), path, &error, withPictures, exportCancel_);
        if (ok && fonts) exportFonts_ = exporter::CopyFonts(used, path, exportCancel_);
        if (SUCCEEDED(co)) CoUninitialize();
        exportError_ = error;
        exportOk_ = ok;
        PostMessageW(hwnd_, kExportDone, 0, 0);
    });
}

void Host::FinishExport() {
    if (exporter_.joinable()) exporter_.join();
    exporting_ = false;
    Busy(L"", 0);
    if (exportCancel_.load()) {
        // Cancelled from the busy bar, perhaps after the archive was written: nothing is left there.
        DropExport();
        ALOG(L"export: cancelled");
        Toast(i18n::Tr("msg.export_cancelled"));
    } else if (exportOk_) {
        const exporter::FontsCopied &f = exportFonts_;
        ALOG(L"export: done; fonts: %zu copied, %zu failed", f.count, f.failed.size());
        std::wstring text = i18n::Tr("msg.exported", {{L"path", exportPath_}});
        if (f.count) {
            std::wstring folder = exportPath_.substr(0, exportPath_.find_last_of(L"\\/") + 1);
            if (folder.size() > 3) folder.pop_back();  // C:\ keeps its backslash
            text = i18n::Tr(f.count == 1 ? "msg.exported_fonts.one" : "msg.exported_fonts", {{L"n", std::to_wstring(f.count)}, {L"folder", folder}});
        }
        if (f.failed.empty()) {
            Toast(text);
            return;
        }
        // Files that could not be written are named in a dialog, which stays until it is read.
        std::wstring names;
        for (const std::wstring &n : f.failed) names += (names.empty() ? L"" : i18n::Tr("list.join")) + n;
        Problem(text + L"\n\n" + i18n::Tr("msg.fonts_failed", {{L"names", names}}), i18n::Tr("msg.exported.title"));
    } else {
        Problem(exportError_.empty() ? i18n::Tr("export.error.failed") : exportError_);
    }
}

void Host::DropExport() {
    if (!exportOk_) return;
    DeleteFileW(exportPath_.c_str());
    exporter::TakeBack(exportFonts_);
    exportFonts_ = {};
    exportOk_ = false;
}

void Host::ExportDiagnostics() {
    if (diagnosing_) return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const std::wstring suggested = Format(L"AnimeLogon-diagnostics-%04u%02u%02u-%02u%02u%02u.zip", now.wYear, now.wMonth, now.wDay,
                                          now.wHour, now.wMinute, now.wSecond);
    const std::wstring path = PickFile(hwnd_, Filters({{i18n::Tr("filter.zip"), L"*.zip"}, {i18n::Tr("filter.all"), L"*.*"}}).c_str(),
                                       L"zip", true, suggested);
    if (path.empty() || diagnosing_) return;
    // What the page shows, as it is now: each theme with the person's changes, and which are on the
    // logon screen. The worker reads everything else itself.
    diagnostics::Inputs inputs;
    const Settings &set = library_.settings();
    const std::wstring current = library_.Current();
    for (const ThemeEntry &e : library_.themes()) {
        diagnostics::ThemeRow row;
        row.id = e.id;
        row.builtIn = e.builtIn;
        row.plugin = !library_.PluginOf(e.id).empty();
        row.inUse = e.id == current;
        if (set.monitorMode == MonitorMode::PerMonitor)
            for (const auto &[monitor, theme] : set.screens) row.inUse = row.inUse || theme == e.id;
        const theme::Theme shown = library_.Edited(e.id);
        row.wallpaper = shown.wallpaper;
        row.components = (size_t)std::count_if(shown.components.begin(), shown.components.end(),
                                               [](const theme::Instance &i) { return i.visible; });
        inputs.themes.push_back(std::move(row));
    }
    inputs.wallpapers = library_.wallpapers();
    if (diagnoser_.joinable()) diagnoser_.join();
    diagnosticsPath_ = path;
    diagnosticsError_.clear();
    diagnosticsOk_ = false;
    diagnosing_ = true;
    SendDiagnosing();
    ALOG(L"diagnostics: to %s", path.c_str());
    diagnoser_ = std::thread([this, path, inputs = std::move(inputs)] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
        std::wstring why;
        const bool ok = diagnostics::Write(inputs, path, &why);
        if (mf) MFShutdown();
        if (SUCCEEDED(co)) CoUninitialize();
        diagnosticsError_ = why;
        diagnosticsOk_ = ok;
        PostMessageW(hwnd_, kDiagnosticsDone, 0, 0);
    });
}

void Host::FinishDiagnostics() {
    if (diagnoser_.joinable()) diagnoser_.join();
    diagnosing_ = false;
    SendDiagnosing();
    if (diagnosticsOk_) {
        ALOG(L"diagnostics: written");
        Toast(i18n::Tr("msg.diagnostics_saved", {{L"path", diagnosticsPath_}}), i18n::Tr("msg.diagnostics_show"), L"showDiagnostics");
    } else {
        ALOG(L"diagnostics: not written: %s", diagnosticsError_.c_str());
        Problem(i18n::Tr("msg.diagnostics_failed", {{L"path", diagnosticsPath_}}));
    }
}

// File Explorer, open at the diagnostics last written with the file selected.
void Host::ShowDiagnostics() {
    if (diagnosticsPath_.empty() || GetFileAttributesW(diagnosticsPath_.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    PIDLIST_ABSOLUTE item = ILCreateFromPathW(diagnosticsPath_.c_str());
    if (!item) return;
    const HRESULT hr = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    if (FAILED(hr)) ALOG(L"diagnostics: File Explorer did not open (0x%08lX)", (unsigned long)hr);
    ILFree(item);
}

void Host::SendDiagnosing() {
    json::Writer w;
    w.BeginObject().Member(L"type", L"diagnostics").Member(L"busy", diagnosing_.load()).EndObject();
    Send(w);
}

void Host::Switch(bool on) {
    if (!paths::Sandbox().empty()) {
        Problem(i18n::Tr("msg.sandbox.switch"));
        SendEnvironment();
        return;
    }
    // Switching on switches these off (others.h).
    std::wstring stopping;
    for (const others::Program &p : others::Installed())
        if (on && p.on) stopping += (stopping.empty() ? L"" : i18n::Tr("list.join")) + p.name;
    const int code = commit::RunElevated(hwnd_, on ? L"--switch-on" : L"--switch-off");
    // The service puts back the lock screen picture of the person at the console as it goes; this
    // window's person may be another (an administrator approving for them is not this person).
    if (code == commit::kOk && !on && lockscreen::RestorePending()) lockscreen::Restore();
    if (code == commit::kOk && !on) Toast(i18n::Tr("msg.off"));
    else if (code == commit::kOk) Toast(stopping.empty() ? i18n::Tr("msg.on") : i18n::Tr("msg.on_others", {{L"names", stopping}}));
    else if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else Problem(i18n::Tr("msg.switch_failed"));
    SendEnvironment();
}

}  // namespace app
