// Themes, wallpapers, plugins and Wallpaper Engine's wallpapers brought into the library: picked or given,
// staged on a thread of their own (staging.h), and installed through the elevated helper (commit.h).
#include "host.h"
#include "host_shared.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <set>
#include <utility>

#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"

#include "arguments.h"
#include "commit.h"
#include "sceneimport.h"
#include "stagedcapabilities.h"
#include "steam_authors.h"
#include "webimport.h"

using namespace animelogon;

namespace app {

namespace {

// A command line for the elevated helper is kept short; installing more packages than fit on one
// takes another line, on the same helper and with no further prompt.
constexpr size_t kMaxElevatedArgs = 2000;

std::wstring FileStem(const std::wstring &path) {
    const size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of(L'.');
    return dot == std::wstring::npos ? name : name.substr(0, dot);
}

// The entries of themes\ by id, loadable or not.
std::set<std::wstring> InstalledThemeIds() {
    std::set<std::wstring> ids;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((ThemesDir() + L"\\*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return ids;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && IsWallpaperId(fd.cFileName)) ids.insert(fd.cFileName);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return ids;
}

}  // namespace

void Host::Import(bool wallpaper, importable::Kind kind) {
    if (RefuseWhileBusy()) return;
    const std::vector<importable::Filter> filters = wallpaper ? importable::WallpaperFilters() : importable::ThemeFilters(kind);
    ALOG(L"import: %s, file dialog opens on %s", wallpaper ? L"wallpaper" : importable::NameOf(kind), filters[0].patterns.c_str());
    const std::wstring source = PickFile(hwnd_, FiltersOf(filters).c_str(), nullptr, false, L"");
    if (source.empty()) return;
    StartImport({{source, L"", L""}}, wallpaper);
}

void Host::ImportWebFolder(bool interactive) {
    if (RefuseWhileBusy()) return;
    // Its own memory of where it was last, apart from the program's other file dialogs.
    static constexpr GUID kWebFolder = {0x3b8e6a41, 0x27d4, 0x4f19, {0x8c, 0x52, 0x6e, 0x0d, 0x93, 0xa7, 0x1f, 0x48}};
    const std::wstring folder = PickFolder(hwnd_, i18n::Tr("web_import.pick_folder"), kWebFolder, FOLDERID_Downloads);
    if (folder.empty()) return;
    ALOG(L"import: %s, picked as a web wallpaper%s", folder.c_str(), interactive ? L" that takes clicks" : L"");
    ImportJob j{folder, L"", L""};
    j.web = true;
    j.interactive = interactive;
    StartImport({std::move(j)}, false);
}

void Host::OpenPackages() {
    std::vector<std::wstring> given = std::move(opening_);
    opening_.clear();
    const bool asked = std::exchange(openAsked_, false);
    if (given.empty()) return;
    for (const std::wstring &p : given) ALOG(L"import: %s, from the command line", p.c_str());
    if (RefuseWhileBusy()) return;
    // The library, where an imported theme shows up, put in use, as after the library's own import;
    // when only plugins are given, the settings page, where they are installed from and listed; when
    // only component packages are, the component library, where they are listed.
    const auto only = [&](bool (*is)(std::wstring_view)) { return std::all_of(given.begin(), given.end(), [&](const std::wstring &p) { return is(p); }); };
    const bool onlyPlugins = only(IsPluginPath), onlyComponents = only(IsComponentPackagePath);
    json::Writer w;
    w.BeginObject().Member(L"type", L"show").Member(L"what", onlyPlugins ? L"plugins" : onlyComponents ? L"components" : L"library").EndObject();
    Send(w);
    // A file not named as a theme package, a plugin or a component package is refused unread, with
    // the message the import gives a file that is not a theme package. A component is confirmed and
    // installed on its own, one at a time: a double click opens one file, and any other component
    // given with it, or with themes, is left as an import still running leaves what it is given.
    std::vector<ImportJob> jobs;
    std::wstring component, problems;
    const std::wstring invalid = i18n::Tr("package.error.invalid");
    const auto refuse = [&](const std::wstring &p, const std::wstring &why) {
        if (given.size() == 1) problems = why;
        else problems += L"\n" + i18n::Tr("msg.not_imported.item", {{L"name", p.substr(p.find_last_of(L"\\/") + 1)}, {L"why", why}});
    };
    for (const std::wstring &p : given) {
        if (IsPackagePath(p)) jobs.push_back({p, L"", L""});
        else if (IsPluginPath(p)) {
            ImportJob j{p, L"", L""};
            j.plugin = true;
            jobs.push_back(std::move(j));
        } else if (!IsComponentPackagePath(p)) refuse(p, invalid);
    }
    for (const std::wstring &p : given)
        if (IsComponentPackagePath(p)) {
            if (component.empty() && jobs.empty()) component = p;
            else refuse(p, i18n::Tr("msg.import_busy"));
        }
    const size_t taken = jobs.size() + (component.empty() ? 0 : 1);
    if (!problems.empty())
        Problem(given.size() == 1 ? problems : i18n::Tr("msg.not_imported", {{L"n", std::to_wstring(given.size() - taken)}}) + problems);
    if (!taken) return;
    // Running as an administrator (a window that could not start itself again without, main.cpp),
    // the import asks nothing, and the window takes requests from programs running with less (Create):
    // what another program asked for is confirmed here instead, in this window, which programs
    // running with less cannot click.
    if (asked && paths::Sandbox().empty() && machine::IsElevated()) {
        std::vector<std::wstring> files;
        for (const ImportJob &j : jobs) files.push_back(j.source);
        if (!component.empty()) files.push_back(component);
        if (!ConfirmOpen(files)) {
            ALOG(L"import: declined");
            return;
        }
    }
    if (!component.empty()) return ImportComponentFile(component, false);
    StartImport(std::move(jobs), false);
}

bool Host::ConfirmOpen(const std::vector<std::wstring> &files) {
    std::wstring list;
    for (const std::wstring &f : files) list += (list.empty() ? L"" : L"\n") + f;
    const std::wstring instruction = i18n::Tr("app.open_asked"), detail = i18n::Tr("app.open_asked.detail", {{L"files", list}});
    const std::wstring import = i18n::Tr("dialog.import.title"), cancel = i18n::Tr("button.cancel");
    constexpr int kImport = 100, kCancel = 101;
    const TASKDIALOG_BUTTON buttons[] = {{kImport, import.c_str()}, {kCancel, cancel.c_str()}};
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof config;
    config.hwndParent = hwnd_;
    // Esc and the title bar's close button cancel, as Cancel does, which is also the default.
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"AnimeLogon";
    config.pszMainIcon = TD_SHIELD_ICON;
    config.pszMainInstruction = instruction.c_str();
    config.pszContent = detail.c_str();
    config.cButtons = ARRAYSIZE(buttons);
    config.pButtons = buttons;
    config.nDefaultButton = kCancel;
    int pressed = kCancel;
    const HRESULT hr = TaskDialogIndirect(&config, &pressed, nullptr, nullptr);
    if (FAILED(hr)) ALOG(L"import: the question could not be asked (0x%08lX)", (unsigned long)hr);
    return SUCCEEDED(hr) && pressed == kImport;
}

void Host::PickPlugin(const std::wstring &expect) {
    if (RefuseWhileBusy()) return;
    if (!expect.empty() && !library_.IsPlugin(expect)) return;
    // Only plugins are listed: whatever is picked here is installed as one.
    const std::wstring source = PickFile(hwnd_, Filters({{i18n::Tr("filter.plugins"), L"*.alplugin"}}).c_str(), nullptr, false, L"");
    if (source.empty()) return;
    ALOG(L"import: %s, picked as a plugin%s%s", source.c_str(), expect.empty() ? L"" : L" to update ", expect.c_str());
    ImportJob j{source, L"", L""};
    j.plugin = true;
    expectPlugin_ = expect;
    StartImport({std::move(j)}, false);
}

void Host::StartImport(std::vector<ImportJob> jobs, bool wallpaper) {
    if (jobs.empty() || RefuseWhileBusy()) return;
    for (ImportJob &j : jobs) {
        // A web wallpaper's staging is as large as its folder, and a theme package may hold one (its
        // wallpaper.alweb is known only once the package is open): on the install drive where it can be.
        j.dir = staging::NewImportDir(j.web || IsPackagePath(j.source));
        if (j.dir.empty()) {
            for (const ImportJob &made : jobs)
                if (!made.dir.empty()) secure::RemoveTree(made.dir);
            Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
            return;
        }
    }
    // A scene brought in for a theme's wallpaper comes as a theme of its own.
    // So does a web wallpaper.
    importWallpaper_ = wallpaper && jobs.size() == 1 && !EndsWith(jobs[0].source, L".alscene") && !jobs[0].web;
    importJobs_ = jobs;
    importResults_.clear();
    cancel_ = false;
    importing_ = true;
    importPermille_ = 0;
    importIndex_ = 0;
    Busy(ImportLabel(), 0);
    // Made here, so that the thread has them whatever it runs out of: each says why it was not staged, or nothing.
    std::vector<staging::Result> results(jobs.size());
    worker_ = std::thread([this, jobs = std::move(jobs), results = std::move(results), wallpaper]() mutable {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        // Nothing thrown leaves this thread, which would end the program and leave what was staged behind: each file's
        // staging is a failed import when there is not the memory for it, and so is all that was not reached.
        const staging::Result ran = staging::Guarded([&] {
            // Who made the Workshop items among them, asked of Steam once for all: a theme of one names its
            // author, and goes in without the name when Steam does not say it in time.
            std::vector<std::wstring> items;
            for (const ImportJob &j : jobs)
                if (!j.origin.credit.workshop.empty()) items.push_back(j.origin.credit.workshop);
            if (!items.empty() && !wallpaper && !cancel_) {
                importAsking_ = true;
                PostMessageW(hwnd_, kImportProgress, 0, 0);
                const std::map<std::wstring, std::wstring> names = steam_authors::Names(items, cancel_);
                for (ImportJob &j : jobs) {
                    const auto name = names.find(j.origin.credit.workshop);
                    if (name != names.end()) j.origin.author = name->second;
                }
                importAsking_ = false;
            }
            for (size_t i = 0; i < jobs.size() && !cancel_; ++i) {
                const ImportJob &j = jobs[i];
                importIndex_ = (int)i;
                // The bar goes once across for all of them.
                auto progressed = [this, i, n = jobs.size()](double f) {
                    importPermille_ = (int)((i + std::clamp(f, 0.0, 1.0)) * 1000 / n);
                    PostMessageW(hwnd_, kImportProgress, 0, 0);
                };
                progressed(0);
                if (FAILED(co)) {
                    results[i].error = i18n::Tr("msg.com");
                    continue;
                }
                const bool scene = EndsWith(j.source, L".alscene");
                const bool package = !wallpaper && EndsWith(j.source, L".altheme");
                results[i] = staging::Guarded([&] {
                    return j.plugin      ? staging::Plugin(j.source, j.dir)
                           : j.component ? staging::Component(j.source, j.dir, j.replaces, {}, &cancel_)
                           : j.web       ? staging::Web(j.source, j.wallpaperEngine, j.dir, cancel_, progressed, j.name, j.origin)
                           : scene       ? staging::Scene(j.source, j.dir, cancel_, progressed)
                           : package     ? staging::Package(j.source, j.dir, cancel_, progressed, j.name)
                           : wallpaper   ? staging::Wallpaper(j.source, j.dir, cancel_, progressed, j.name)
                                         : staging::Media(j.source, j.dir, cancel_, progressed, j.name, j.origin);
                });
                // The page shows the message; the log keeps it, with the transcoder's lines before it.
                if (!results[i].ok && !cancel_)
                    ALOG(L"import: %s was not staged: %s", j.source.c_str(), results[i].error.c_str());
            }
            return staging::Result{};
        });
        importAsking_ = false;
        if (!ran.error.empty())
            for (staging::Result &r : results)
                if (!r.ok && r.error.empty()) r.error = ran.error;
        if (SUCCEEDED(co)) CoUninitialize();
        importResults_ = std::move(results);
        PostMessageW(hwnd_, kImportDone, 0, 0);
    });
}

// What the busy bar says: the file being staged now, and which of how many when there are several.
std::wstring Host::ImportLabel() const {
    if (importJobs_.empty()) return L"";
    if (importAsking_) return i18n::Tr("busy.asking_steam");
    const size_t i = std::min<size_t>((size_t)importIndex_.load(), importJobs_.size() - 1);
    const ImportJob &j = importJobs_[i];
    const std::wstring name = j.name.empty() ? FileStem(j.source) : j.name;
    std::wstring label = i18n::Tr(j.plugin                                             ? "busy.checking_plugin"
                                  : j.component || (!importWallpaper_ && EndsWith(j.source, L".altheme")) ? "busy.reading"
                                  : j.web || EndsWith(j.source, L".alscene") || staging::LooksLikePicture(j.source) ? "busy.processing"
                                                                                       : "busy.transcoding",
                                  {{L"name", name}});
    if (importJobs_.size() > 1)
        label += i18n::Tr("busy.count", {{L"i", std::to_wstring(i + 1)}, {L"n", std::to_wstring(importJobs_.size())}});
    return label;
}

void Host::ImportStaged() {
    if (worker_.joinable()) worker_.join();
    if (!cancel_.load() && !importWallpaper_) {
        // The themes staged, plugins aside: the components they bring are what may need confirming.
        // One with a component of which that cannot be told is not installed, and says so.
        std::vector<ComponentCapabilities> list;
        int count = 0;
        bool components = true;  // nothing but components, from the Workshop
        for (size_t i = 0; i < importJobs_.size() && i < importResults_.size(); ++i) {
            if (!importResults_[i].ok || importJobs_[i].plugin) continue;
            if (!StagedCapabilities(importJobs_[i].dir, &list)) {
                importResults_[i] = {};
                importResults_[i].error = i18n::Tr("component.error.capabilities");
                continue;
            }
            ++count;
            components = components && importJobs_[i].component;
        }
        if (AskCapabilities(list, components ? L"component" : L"theme", count)) {
            // Still an import under way, so nothing else starts; the bar goes while the page asks.
            pendingThemes_ = true;
            Busy(L"", 0);
            ALOG(L"import: %d package(s) wait for what their components can do to be confirmed", count);
            return;
        }
    }
    FinishImport();
}

int Host::RunGroups(const std::vector<std::wstring> &groups) {
    int code = commit::kOk;
    std::wstring args;
    size_t commands = 0, runs = 0;
    for (size_t k = 0; k < groups.size() && code == commit::kOk; ++k) {
        args += (args.empty() ? L"" : L" ") + groups[k];
        ++commands;
        const bool last = k + 1 == groups.size();
        if (last || args.size() + 1 + groups[k + 1].size() > kMaxElevatedArgs) {
            ALOG(L"import: %zu package(s) on elevated command line %zu", commands, ++runs);
            code = commit::RunElevated(hwnd_, args);
            args.clear();
            commands = 0;
        }
    }
    return code;
}

void Host::FinishImport() {
    if (worker_.joinable()) worker_.join();
    importing_ = false;
    Busy(L"", 0);
    std::vector<staging::Result> results = std::move(importResults_);
    results.resize(importJobs_.size());
    bool edited = false;
    if (cancel_.load()) {
        // Stopped from the busy bar: nothing staged so far is installed.
        Toast(i18n::Tr("msg.import_cancelled"));
    } else if (importWallpaper_) {
        const staging::Result &r = results[0];
        if (r.ok) {
            const std::wstring id = NewWallpaperId();
            const int code = commit::RunElevated(hwnd_, L"--commit-wallpaper " + id + L" " + commit::Quote(importJobs_[0].dir));
            if (code == commit::kOk) {
                library_.Reload();
                pictures_.Forget();
                // Brought in from a theme's page, for that theme.
                if (!library_.open().empty()) {
                    const Rechosen rechosen = Rechoose(id);
                    edited = library_.SetWallpaper(id, &rechosen);
                }
                Toast(i18n::Tr("msg.imported_wallpaper", {{L"name", r.name}}));
                // What the person should know about what came in (a picture taken in as SDR, say).
                if (!r.warning.empty()) Problem(r.warning);
            } else if (code == commit::kDeclined) {
                Toast(i18n::Tr("msg.import_cancelled"));
            } else {
                Problem(i18n::Tr("msg.import_write.wallpaper", {{L"log", paths::LogPath(L"config.log")}}));
            }
        } else {
            Problem(r.error.empty() ? i18n::Tr("msg.import_failed") : r.error);
        }
    } else {
        std::vector<size_t> staged, plugins, components;
        std::wstring problems;  // what could not be staged, a line each
        for (size_t i = 0; i < results.size(); ++i) {
            if (results[i].ok) {
                (importJobs_[i].plugin ? plugins : importJobs_[i].component ? components : staged).push_back(i);
                continue;
            }
            const std::wstring why = results[i].error.empty() ? i18n::Tr("msg.import_failed") : results[i].error;
            // A Workshop item's card says it too, until it is tried again.
            if (!importJobs_[i].item.empty() && !cancel_.load()) steamProblems_[importJobs_[i].item] = why;
            if (results.size() == 1) problems = why;
            else {
                const ImportJob &j = importJobs_[i];
                problems += L"\n" + i18n::Tr("msg.not_imported.item", {{L"name", j.name.empty() ? FileStem(j.source) : j.name}, {L"why", why}});
            }
        }
        if (!plugins.empty()) InstallPlugins(plugins, results);
        if (!components.empty()) InstallComponents(components, results);
        if (!staged.empty()) {
            const std::set<std::wstring> before = InstalledThemeIds();
            // All of them on one prompt, unless they are more than one command line holds. An
            // update goes in together with taking away the theme it replaces, on the same line.
            std::vector<std::wstring> groups;
            const steam_workshop::Reuse reuse = StagedReuse(staged);
            for (size_t k = 0; k < staged.size(); ++k) {
                const ImportJob &j = importJobs_[staged[k]];
                groups.push_back(L"--commit-package " + commit::Quote(j.dir) + ReplaceCommands(j, reuse));
            }
            const int code = RunGroups(groups);
            // The new themes are the entries that were not there before.
            std::vector<std::wstring> added;
            for (const std::wstring &id : InstalledThemeIds())
                if (!before.count(id)) added.push_back(id);
            library_.Reload();
            pictures_.Forget();
            // A web wallpaper brought in to take clicks: each new theme of one does. One import
            // asks once, for all it brings in.
            if (std::any_of(staged.begin(), staged.end(), [&](size_t k) { return importJobs_[k].web && importJobs_[k].interactive; })) {
                for (const std::wstring &id : added)
                    if (IsWeb(library_, library_.Edited(id).wallpaper)) library_.MakeInteractive(id);
                Save();
            }
            const bool fromSteam = !importJobs_[staged[0]].item.empty();
            const int updates = fromSteam ? RecordSteamInstalls(staged, added, results) : 0;
            if (fromSteam) {
                // Brought in from the Workshop, many or one: what is shown stays as it is, but for an
                // update of a theme in use, which has taken its place.
                if (added.size() == 1) {
                    const ThemeEntry *e = library_.Entry(added[0]);
                    Toast(i18n::Tr(updates ? "msg.steam.updated" : "msg.steam.installed", {{L"name", e ? e->name : results[staged[0]].name}}));
                } else if (!added.empty())
                    Toast(i18n::Tr("msg.imported_many", {{L"n", std::to_wstring(added.size())}}));
            } else if (importJobs_.size() == 1) {
                // What was just imported is what the person wants to see next.
                if (code == commit::kOk) {
                    // One theme is put in use at once.
                    const bool applied = added.size() == 1 && library_.Apply(added[0], L"all");
                    if (applied) Save();
                    Toast(i18n::Tr(applied ? "msg.imported_applied" : "msg.imported", {{L"name", results[staged[0]].name}}));
                }
            } else if (!added.empty()) {
                Toast(i18n::Tr("msg.imported_many", {{L"n", std::to_wstring(added.size())}}));
            }
            // What the person should know about what came in, which did not keep it out (a web
            // wallpaper's video it cannot play, say).
            if (code == commit::kOk) {
                std::wstring notes;
                for (size_t k : staged)
                    if (!results[k].warning.empty())
                        notes += (notes.empty() ? L"" : L"\n") + (staged.size() > 1 ? results[k].name + L": " : L"") + results[k].warning;
                if (!notes.empty()) Problem(notes);
            }
            if (code == commit::kDeclined) {
                if (added.empty()) Toast(i18n::Tr("msg.import_cancelled"));
            } else if (code != commit::kOk) {
                Problem(i18n::Tr("msg.import_write.theme", {{L"log", paths::LogPath(L"config.log")}}));
            }
        }
        if (!problems.empty())
            Problem(results.size() == 1 ? problems : i18n::Tr("msg.not_imported", {{L"n", std::to_wstring(results.size() - staged.size() - components.size())}}) + problems);
    }
    // Best effort; each holds only its own staging. A plugin waiting for its warning keeps its own.
    for (const ImportJob &j : importJobs_)
        if (!j.dir.empty()) secure::RemoveTree(j.dir);
    importJobs_.clear();
    expectPlugin_.clear();
    if (steam_ && !steamShown_.empty()) SendSteamItems();
    if (edited) Edited(true, false, 0);
    else SendState();
}

// The installed wallpaper of `id`, or null.
static const WallpaperInfo *InstalledWallpaper(const Library &library, const std::wstring &id) {
    for (const WallpaperInfo &w : library.wallpapers())
        if (w.id == id) return &w;
    return nullptr;
}

void Host::InstallPlugins(const std::vector<size_t> &which, const std::vector<staging::Result> &results) {
    std::vector<std::wstring> notes;
    std::wstring problems;
    auto problem = [&](const std::wstring &text) { problems += (problems.empty() ? L"" : L"\n") + text; };
    for (size_t i : which) {
        const staging::Result &r = results[i];
        // Picked as the update of one installed plugin: a file of another is not taken for it.
        if (!expectPlugin_.empty() && r.plugin != expectPlugin_) {
            ALOG(L"import: plugin %s is not %s, whose update was picked", r.plugin.c_str(), expectPlugin_.c_str());
            problem(i18n::Tr("msg.plugin.not_this", {{L"name", r.name}, {L"expected", library_.WallpaperName(expectPlugin_)}}));
            continue;
        }
        // Each plugin is installed once, as the wallpaper of its own id: a newer version replaces
        // it, the same version is left as it is, and an older one is not taken. The elevated helper
        // decides the same again; this spares the warning and the prompt where nothing would be written.
        const WallpaperInfo *have = InstalledWallpaper(library_, r.plugin);
        if (have && have->kind != WallpaperKind::Plugin) {
            ALOG(L"import: plugin %s: the id is another wallpaper's", r.plugin.c_str());
            problem(i18n::Tr("plugin.error.invalid"));
            continue;
        }
        if (have) {
            const int order = plugin::CompareVersions(r.version, have->pluginVersion);
            if (order == 0) {
                ALOG(L"import: plugin %s %s is installed already", r.plugin.c_str(), r.version.c_str());
                notes.push_back(i18n::Tr("msg.plugin.same", {{L"name", r.name}, {L"version", r.version}}));
                continue;
            }
            if (order < 0) {
                ALOG(L"import: plugin %s %s is older than the installed %s", r.plugin.c_str(), r.version.c_str(), have->pluginVersion.c_str());
                problem(i18n::Tr("msg.plugin.older", {{L"name", r.name}, {L"version", r.version}, {L"installed", have->pluginVersion}}));
                continue;
            }
        }
        // Kept staged for the warning: FinishImport leaves a job whose directory is taken.
        pendingPlugins_.push_back({importJobs_[i].dir, r, have ? have->pluginVersion : L""});
        importJobs_[i].dir.clear();
    }
    pendingAlone_ = importJobs_.size() == 1;
    std::wstring said;
    for (const std::wstring &n : notes) said += (said.empty() ? L"" : L"\n") + n;
    if (!said.empty()) Toast(said);
    if (!problems.empty()) Problem(problems);
    if (pendingPlugins_.empty()) return;
    // Whatever brings a plugin's program in is warned of first, every time -- a new install and an
    // update alike -- with what the plugin says of itself, and whether AnimeLogon's maintainer signed
    // it. Signed or not, it is the same confirmation, so that confirming one does not become a habit.
    // The administrator's prompt comes only once the person has confirmed it.
    json::Writer &w = asking_ = {};
    w.BeginObject().Member(L"type", L"pluginWarning").Key(L"plugins").BeginArray();
    for (const PendingPlugin &p : pendingPlugins_) {
        w.BeginObject().Member(L"id", p.result.plugin).Member(L"name", p.result.name).Member(L"version", p.result.version);
        w.Member(L"author", p.result.author).Member(L"previous", p.previous).Member(L"verified", p.result.vouched).EndObject();
    }
    w.EndArray().EndObject();
    Send(w);
    ALOG(L"import: %zu plugin(s) wait for the warning to be confirmed", pendingPlugins_.size());
}

namespace {

// `from`, a folder of a staging, moved to be an import directory of its own, which is what one
// elevated command takes (store.h); added to `dirs`. Empty when it cannot be.
std::wstring OwnImportDir(const std::wstring &from, std::vector<std::wstring> *dirs) {
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty()) return L"";
    if (!RemoveDirectoryW(dir.c_str()) || !MoveFileExW(from.c_str(), dir.c_str(), 0)) {
        ALOG(L"import: %s could not be moved to %s (%lu)", from.c_str(), dir.c_str(), GetLastError());
        secure::RemoveTree(dir);
        return L"";
    }
    dirs->push_back(dir);
    return dir;
}

// A --commit-file command for each font file a staging left in stage\fonts\<id>\, each moved to an
// import directory of its own (added to `dirs`), added to `args`; `count` receives how many. False,
// with `bad` the one, when a font cannot be moved.
bool StagedFontArgs(const std::wstring &stage, std::vector<std::wstring> *dirs, std::wstring *args, size_t *count,
                    std::wstring *bad) {
    *count = 0;
    WIN32_FIND_DATAW found{};
    const HANDLE h = FindFirstFileW((stage + L"\\fonts\\*").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return true;
    std::vector<std::wstring> names;
    do
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && files::IsFileId(found.cFileName)) names.push_back(found.cFileName);
    while (FindNextFileW(h, &found));
    FindClose(h);
    for (const std::wstring &id : names) {
        const std::wstring dir = OwnImportDir(stage + L"\\fonts\\" + id, dirs);
        if (dir.empty()) return *bad = id, false;
        *args += L" --commit-file " + commit::Quote(dir) + L" font";
        ++*count;
    }
    return true;
}

// The elevated commands that put the components a plugin brings to the library (plugin.h,
// staging::PluginComponents) there, on its first install and on each update: each under its
// PluginComponentId, after removing the copy an earlier version put there, so that themes using it go
// on using it; then the font files their font settings default to. The import directories they read
// are added to `dirs`, and `ids` receives the components' ids. Empty when it brings none, or they do not
// stage: the plugin is installed all the same, without them.
std::wstring PluginComponentArgs(const std::wstring &pluginDir, const staging::Result &r, std::vector<std::wstring> *dirs,
                                 std::vector<std::wstring> *ids) {
    ids->clear();
    const std::wstring stage = staging::NewImportDir();
    if (stage.empty()) return L"";
    dirs->push_back(stage);
    bool has = false;
    std::vector<std::wstring> names;
    const staging::Result s =
        staging::Guarded([&] { return staging::PluginComponents(pluginDir + L"\\plugin.alplugin", stage, &names, &has); });
    if (!has && s.error.empty()) return L"";
    auto none = [&](const std::wstring &why) {
        ALOG(L"import: plugin %s: the components it brings are not installed (%s)", r.plugin.c_str(), why.c_str());
        ids->clear();
        return std::wstring();
    };
    if (!s.ok) return none(s.error);
    std::wstring args;
    size_t replaced = 0;
    for (const std::wstring &name : names) {
        const std::wstring dir = OwnImportDir(stage + L"\\components\\" + name, dirs);
        if (dir.empty()) return none(L"components/" + name + L".alcomp could not be staged apart");
        const std::wstring id = PluginComponentId(r.plugin, name);
        if (GetFileAttributesW(ComponentDir(id).c_str()) != INVALID_FILE_ATTRIBUTES) {
            args += L" --remove-component " + id;
            ++replaced;
        }
        args += L" --commit-component " + id + L" " + commit::Quote(dir);
        ids->push_back(id);
    }
    size_t fonts = 0;
    std::wstring bad;
    if (!StagedFontArgs(stage, dirs, &args, &fonts, &bad)) return none(L"font " + bad + L" could not be staged apart");
    ALOG(L"import: plugin %s brings %zu component(s) to the library, %zu in place of an earlier version's, and %zu font file(s)",
         r.plugin.c_str(), ids->size(), replaced, fonts);
    return args;
}

// The elevated commands that make a newly installed plugin's theme `themeId` from the one it comes
// with (plugin.h, staging::PluginTheme): each of its components and font files, then the theme, with
// the plugin as its wallpaper and the plugin's name. The import directories they read are added to
// `dirs`, and `made` receives the theme's id. Empty when the plugin comes with no theme, or the one it
// comes with does not stage, so that it gets the theme with the clock instead.
std::wstring PluginThemeArgs(const std::wstring &pluginDir, const staging::Result &r, const std::wstring &themeId,
                             std::vector<std::wstring> *dirs, std::wstring *made) {
    const std::wstring stage = staging::NewImportDir();
    if (stage.empty()) return L"";
    dirs->push_back(stage);
    bool has = false;
    const staging::Result s = staging::Guarded([&] { return staging::PluginTheme(pluginDir + L"\\plugin.alplugin", stage, r.name, &has); });
    if (!has && s.error.empty()) return L"";
    auto none = [&](const std::wstring &why) {
        ALOG(L"import: plugin %s: the theme it comes with is not used (%s) -- it gets the clock", r.plugin.c_str(), why.c_str());
        return std::wstring();
    };
    if (!s.ok) return none(s.error);
    std::vector<uint8_t> bytes;
    theme::Theme t;
    std::wstring why;
    if (!secure::ReadFileBytes(stage + L"\\theme.xml", &bytes, theme::kMaxBytes) ||
        !theme::Parse(std::string_view((const char *)bytes.data(), bytes.size()), theme::Form::Package, &t, &why))
        return none(L"its staged theme.xml does not read: " + why);
    std::wstring args;
    std::map<std::wstring, std::wstring> ids;
    for (const std::wstring &file : theme::PackageFiles(t)) {
        if (!theme::IsPackageComponentRef(file) || ids.count(file)) continue;
        const std::wstring leaf = file.substr(file.find(L'/') + 1), name = leaf.substr(0, leaf.rfind(L'.'));
        std::wstring dir;
        if (theme::IsPackageFormat2Ref(file)) {
            dir = OwnImportDir(stage + L"\\components\\" + name, dirs);
        } else {
            dir = staging::NewImportDir();
            if (!dir.empty()) {
                dirs->push_back(dir);
                if (!MoveFileExW((stage + L"\\components\\" + leaf).c_str(), (dir + L"\\component.xml").c_str(), 0)) dir.clear();
            }
        }
        if (dir.empty()) return none(file + L" could not be staged apart");
        ids[file] = NewComponentId();
        args += L" --commit-component " + ids[file] + L" " + commit::Quote(dir);
    }
    size_t fonts = 0;
    std::wstring bad;
    if (!StagedFontArgs(stage, dirs, &args, &fonts, &bad)) return none(L"font " + bad + L" could not be staged apart");
    if (!theme::ToInstalled(&t, L"", ids, &why)) return none(why);
    t.wallpaper = r.plugin;
    t.name = r.name.substr(0, 40);
    const std::string text = theme::Normalize(t);
    theme::Theme check;
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty()) return none(L"no import directory");
    dirs->push_back(dir);
    if (!theme::Parse(text, theme::Form::Installed, &check, &why) || !WriteBytes(dir + L"\\theme.xml", text)) return none(why);
    ALOG(L"import: plugin %s comes with a theme: %zu component(s), %zu font file(s)", r.plugin.c_str(), ids.size(), fonts);
    *made = themeId;
    return args + L" --commit-theme " + themeId + L" " + commit::Quote(dir);
}

}  // namespace

void Host::ConfirmPlugins(bool accepted) {
    asking_ = {};
    const std::vector<PendingPlugin> pending = std::move(pendingPlugins_);
    pendingPlugins_.clear();
    if (pending.empty()) return;
    if (!accepted) {
        ALOG(L"import: the plugin warning was not confirmed -- nothing installed");
        for (const PendingPlugin &p : pending) secure::RemoveTree(p.dir);
        Toast(i18n::Tr("msg.plugin.not_installed"));
        return;
    }
    ALOG(L"import: the plugin warning was confirmed for %zu plugin(s)", pending.size());
    struct Planned {
        size_t at;           // in `pending`
        std::wstring theme;  // the id of the theme that comes with it, if one does
        std::vector<std::wstring> components;  // the ids of the components it brings to the library
    };
    std::vector<Planned> planned;
    std::vector<std::wstring> themeDirs, notes;
    std::wstring args, problems;
    auto problem = [&](const std::wstring &text) { problems += (problems.empty() ? L"" : L"\n") + text; };
    for (size_t k = 0; k < pending.size(); ++k) {
        const staging::Result &r = pending[k].result;
        Planned p{k, L"", {}};
        args += (args.empty() ? L"" : L" ") + std::wstring(L"--commit-plugin ") + commit::Quote(pending[k].dir);
        // A theme to put it to use, unless one does already (an update keeps the person's themes).
        bool used = false;
        for (const ThemeEntry &e : library_.themes())
            if (library_.PluginOf(e.id) == r.plugin) used = true;
        // The theme the plugin comes with, when it brings one that stages; otherwise the clock.
        const std::wstring own = used ? L"" : PluginThemeArgs(pending[k].dir, r, NewThemeId(), &themeDirs, &p.theme);
        if (!own.empty()) {
            args += own;
        } else if (!used) {
            theme::Theme t;
            t.name = r.name.substr(0, 40);
            t.wallpaper = r.plugin;
            t.components.push_back({kClockComponent, kClockComponent, true, {}});
            const std::string text = theme::Normalize(t);
            theme::Theme check;
            std::wstring error;
            const std::wstring dir = staging::NewImportDir();
            if (theme::Parse(text, theme::Form::Installed, &check, &error) && !dir.empty() && WriteBytes(dir + L"\\theme.xml", text)) {
                themeDirs.push_back(dir);
                p.theme = NewThemeId();
                args += L" --commit-theme " + p.theme + L" " + commit::Quote(dir);
            } else {
                ALOG(L"import: plugin %s: no theme staged for it (%s)", r.plugin.c_str(), error.c_str());
                if (!dir.empty()) secure::RemoveTree(dir);
            }
        }
        // The components it brings to the library, on an update as on the first install.
        args += PluginComponentArgs(pending[k].dir, r, &themeDirs, &p.components);
        planned.push_back(std::move(p));
    }
    ALOG(L"import: %zu plugin(s) on an elevated command line", planned.size());
    const int code = commit::RunElevated(hwnd_, args);
    for (const std::wstring &dir : themeDirs) secure::RemoveTree(dir);
    for (const PendingPlugin &p : pending) secure::RemoveTree(p.dir);
    library_.Reload();
    pictures_.Forget();
    // The components plugins brought are the library's own, as one imported on its own is: deleting a
    // theme -- the plugin's own, which uninstalls it, included -- never takes them.
    bool marked = false;
    for (const Planned &p : planned)
        for (const std::wstring &id : p.components)
            if (GetFileAttributesW(ComponentDir(id).c_str()) != INVALID_FILE_ATTRIBUTES && library_.MarkStandalone(id)) marked = true;
    if (marked) Save();
    // What is installed now says how it went, whatever the helper's code.
    for (const Planned &p : planned) {
        const staging::Result &r = pending[p.at].result;
        const WallpaperInfo *now = InstalledWallpaper(library_, r.plugin);
        if (!now || now->kind != WallpaperKind::Plugin || now->pluginVersion != r.version) continue;
        if (!pending[p.at].previous.empty()) {
            notes.push_back(i18n::Tr("msg.plugin.updated", {{L"name", r.name}, {L"version", r.version}, {L"previous", pending[p.at].previous}}));
            continue;
        }
        // Brought in alone, it is what the person wants to see next, as an imported theme is.
        const bool applied = !p.theme.empty() && ThemeExists(p.theme) && pendingAlone_ && library_.Apply(p.theme, L"all");
        if (applied) Save();
        notes.push_back(i18n::Tr(applied ? "msg.plugin.installed_applied" : "msg.plugin.installed", {{L"name", r.name}, {L"version", r.version}}));
    }
    if (code == commit::kDeclined) notes.push_back(i18n::Tr("msg.import_cancelled"));
    else if (code != commit::kOk) problem(i18n::Tr("msg.import_write.plugin", {{L"log", paths::LogPath(L"config.log")}}));
    std::wstring said;
    for (const std::wstring &n : notes) said += (said.empty() ? L"" : L"\n") + n;
    if (!said.empty()) Toast(said);
    if (!problems.empty()) Problem(problems);
    SendState();
}

void Host::RemovePlugin(const std::wstring &id) {
    if (!library_.IsPlugin(id)) return;
    // Bound to a theme, it goes with that theme, as deleting the theme takes it.
    for (const ThemeEntry &e : library_.themes())
        if (library_.PluginOf(e.id) == id) return RemoveTheme(e.id);
    const std::wstring name = library_.WallpaperName(id);
    // The components it brought to the library go with it, those a theme uses excepted.
    const std::vector<std::wstring> components = library_.PluginComponentsUnused(id);
    std::wstring args = L"--remove-wallpaper " + id;
    for (const std::wstring &c : components) args += L" --remove-component " + c;
    const int code = commit::RunElevated(hwnd_, args);
    library_.Reload();
    pictures_.Forget();
    bool changed = library_.DropRemovedPlugins();
    for (const std::wstring &c : components)
        if (GetFileAttributesW(ComponentDir(c).c_str()) == INVALID_FILE_ATTRIBUTES && library_.ForgetComponent(c)) changed = true;
    if (changed) Save();
    if (code == commit::kOk) Toast(i18n::Tr("msg.plugin.removed", {{L"name", name}}));
    else if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else Problem(i18n::Tr("msg.delete_failed"));
    SendState();
}

void Host::ShowPluginLog(const std::wstring &id) {
    if (!IsWallpaperId(id)) return;
    // Written by the program itself, where the logon screen told it to (overlay/src/plugins.cpp).
    const std::wstring log = paths::LogPath((L"plugin-" + id + L".log").c_str());
    if (GetFileAttributesW(log.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Toast(i18n::Tr("msg.plugin.no_log"));
        return;
    }
    ShellExecuteW(hwnd_, L"open", log.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void Host::FindWorkshop() {
    if (scanning_) return;
    scanning_ = true;
    scanner_ = std::thread([this, folders = workshopFolders_] {
        scanned_ = workshop::Scan(folders);
        PostMessageW(hwnd_, kWorkshopFound, 0, 0);
    });
}

void Host::FoundWorkshop() {
    if (scanner_.joinable()) scanner_.join();
    scanning_ = false;
    workshop_ = std::move(scanned_);
    json::Writer w;
    w.BeginObject().Member(L"type", L"workshop").Member(L"folders", (int)workshop_.folders.size());
    // Web wallpapers are among those that cannot be imported until this build takes them.
    w.Member(L"others", workshop_.others + (staging::kTakesWeb ? 0 : (int)workshop_.webs.size())).Key(L"items").BeginArray();
    auto item = [&](const workshop::Item &v) {
        w.BeginObject().Member(L"id", v.id).Member(L"title", v.title).Member(L"kind", v.web ? L"web" : L"video");
        w.Member(L"base", L"https://" + WorkshopHost(v.folder) + L"/").Member(L"dir", v.dir);
        w.Member(L"video", v.video).Member(L"preview", v.preview).Member(L"bytes", (double)v.bytes);
        if (v.web) w.Member(L"page", v.page);
        w.Member(L"source", workshop_.folders[v.folder].source == workshop::Source::Mine ? L"mine" : L"workshop");
        w.EndObject();
    };
    // Videos and web wallpapers together, in title order as each of them is.
    std::vector<const workshop::Item *> all;
    for (const workshop::Item &v : workshop_.videos) all.push_back(&v);
    if (staging::kTakesWeb)
        for (const workshop::Item &v : workshop_.webs) all.push_back(&v);
    std::stable_sort(all.begin(), all.end(), [](const workshop::Item *a, const workshop::Item *b) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, a->title.c_str(), -1, b->title.c_str(), -1, nullptr,
                               nullptr, 0) == CSTR_LESS_THAN;
    });
    for (const workshop::Item *v : all) item(*v);
    w.EndArray().EndObject();
    Send(w);
}

void Host::ImportWorkshop(const json::Value &ids, bool wallpaper, bool interactive) {
    // Only what the last look found: the page names wallpapers, never paths.
    std::vector<ImportJob> jobs;
    for (const json::Value &id : ids.Items()) {
        bool found = false;
        // Its title and Workshop item go into the theme's credit, as it was named there.
        for (const workshop::Item &v : workshop_.videos)
            if (v.id == id.Str()) {
                ImportJob j{workshop_.folders[v.folder].path + L"\\" + v.dir + L"\\" + v.video, v.title, L""};
                j.origin.credit = {v.title, v.workshop};
                jobs.push_back(std::move(j));
                found = true;
                break;
            }
        // A web wallpaper: its whole folder.
        for (const workshop::Item &v : workshop_.webs)
            if (!found && staging::kTakesWeb && v.id == id.Str()) {
                ImportJob j{workshop_.folders[v.folder].path + L"\\" + v.dir, v.title, L""};
                j.web = j.wallpaperEngine = true;
                j.interactive = interactive;
                j.origin.credit = {v.title, v.workshop};
                jobs.push_back(std::move(j));
                break;
            }
        if (wallpaper && !jobs.empty()) break;
    }
    if (jobs.empty()) {
        Problem(i18n::Tr("msg.workshop_missing"));
        return;
    }
    StartImport(std::move(jobs), wallpaper);
}

}  // namespace app
