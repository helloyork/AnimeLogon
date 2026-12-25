// The project open in this window (projects.h): Host's members for the page's messages about it.
//
// From the page, each answered by `projectAnswer` unless said otherwise:
//   projectNew {from, name, theme, example, choose}
//                                            a new project, opened: `from` "picture" or "video", a file the
//                                            person picks, a picture being also a layered Photoshop file whose
//                                            layers become the scene's (psdproject.h); "example", the installed
//                                            example `example` (examples.h); "theme", the installed theme `theme`;
//                                            or "empty". In Documents, or with `choose` in a folder they pick.
//   projectOpen {folder}                     one that was open before, or without `folder` one they pick
//   projectListRename {folder, name}, projectListRemove {folder}, projectListShow {folder}
//                                            one of the recent projects, none of them open here: renamed; taken off
//                                            the list, its folder as it is; its folder opened in File Explorer.
//                                            `projectRecent` comes first, with the list as it is then
//   projectClose, projectRename {name}
//   projectAnimate                           its picture becomes a scene
//   projectEdit {edits, gesture, live, loops, fresh} edits to the scene, made together (sceneedit::Apply); with
//                                            `live`, not written until `commit` or the next edit; with `loops`, what
//                                            goes round smoothly is kept so (sceneedit::LoopsKept)
//   projectPicture {parent, at, asset, wear} a picture they pick: a new layer, in place of `asset`, or one more the
//                                            particles layer `wear` wear
//   projectBuild                             its theme goes into the library
//   projectExport {pictures}                 its theme goes into an .altheme they name
//   projectPublish                           the publish dialog for it (host_publish.cpp); not answered
//   projectCatalog, projectRecent            answered by messages of those names
//   projectHit, projectTry                   on the stage: host_stage.cpp
//   projectArea, projectBrush, projectPick, projectShape, projectCut
//                                            areas of its picture: host_area.cpp
//   projectRig, projectBones, projectWeights, projectSculpt, projectEyes
//                                            the bones of a layer, its shapes and its eyes: host_rig.cpp
// Everything else a theme's page sends works on the project while its theme is the one open
// (`open {theme: <the project's id>}`), `undo` and `redo` on the project's own steps. Any message may have
// `step`, what the page calls what it does, which undo and redo then say of the step it makes (Projects::Gesture).
//
// To the page:
//   project {project}                        the project whenever it changed, or null
//   projectAnswer {op, seq, ok, why, made}   `why` is a sentence for the person, empty when they did it
//                                            themselves (declined, picked nothing)
//   projectCatalog {...}
//   projectRecent {projects}                 the last opened first: {folder, name, built, picture}, the
//                                            picture a path of the page's origin, empty when there is none
#include "host.h"

#include <commdlg.h>
#include <knownfolders.h>
#include <shellapi.h>

#include <algorithm>

#include "animelogon/i18n.h"
#include "animelogon/layers.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"

#include "builtthemes.h"
#include "commit.h"
#include "examples.h"
#include "importable.h"
#include "psdproject.h"

using namespace animelogon;

namespace app {

namespace {

const GUID kProjectFolder = {0x5d0c5a0e, 0x7a53, 0x4b0f, {0x9a, 0x35, 0x3f, 0x8a, 0x51, 0x0c, 0x27, 0x64}};

// A sandbox has no administrator's prompt to decline; a file of this name in its folder stands for it.
bool SandboxDeclines() {
    return !paths::Sandbox().empty() && GetFileAttributesW((paths::Sandbox() + L"\\decline").c_str()) != INVALID_FILE_ATTRIBUTES;
}

// A path the page names itself. Only a sandbox's page may, to be driven without dialogs.
std::wstring SandboxPath(const json::Value &v) { return !paths::Sandbox().empty() && paths::IsPlainAbsolute(v.Str()) ? v.Str() : std::wstring(); }

// Whether `dir` is a project this program had open, as the page was told of it.
bool KnownProject(const std::wstring &dir) {
    const std::vector<std::wstring> known = Projects::Known();
    return std::find(known.begin(), known.end(), dir) != known.end();
}

std::wstring PickFile(HWND owner, const std::wstring &label, const std::wstring &patterns, const wchar_t *extension, bool save, const std::wstring &name) {
    std::wstring filter = label;
    filter.push_back(L'\0');
    filter += patterns;
    filter.append(2, L'\0');
    wchar_t path[32768]{};
    if (name.size() < 260) wcscpy_s(path, name.c_str());
    OPENFILENAMEW o{sizeof(o)};
    o.hwndOwner = owner;
    o.lpstrFilter = filter.c_str();
    o.lpstrFile = path;
    o.nMaxFile = ARRAYSIZE(path);
    o.lpstrDefExt = extension;
    o.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o)) ? path : std::wstring();
}

std::wstring Stem(const std::wstring &path) {
    const std::wstring leaf = path.substr(path.find_last_of(L'\\') + 1);
    return leaf.substr(0, leaf.rfind(L'.'));
}

}  // namespace

bool Host::OnProjectMessage(const std::wstring &op, const json::Value &m) {
    // An area or a rig being made is a step of its own, before anything done after it.
    static constexpr const wchar_t *kAsks[] = {L"projectHit", L"projectBones", L"projectCatalog", L"projectRecent", L"projectEyes", L"projectEyesReach", L"projectTry", L"projectSolo"};
    if ((op.rfind(L"project", 0) == 0 && std::none_of(std::begin(kAsks), std::end(kAsks), [&](const wchar_t *k) { return op == k; })) || op == L"undo" || op == L"redo" || op == L"cancel") {
        if (op != L"projectBrush") EndBrush();
        FinishArea();
        FinishRig();
    }
    if (op == L"commit") projects_.Commit();
    else projects_.Gesture((int)m[L"gesture"].Num(), m[L"step"].Str(), m[L"live"].Bool());
    const int seq = (int)m[L"seq"].Num();
    const std::wstring id = projects_.id();
    if (op.rfind(L"project", 0) != 0) {
        if (id.empty()) return false;
        // What is done to a theme in the library is not done to a project.
        static constexpr const wchar_t *kLibrarys[] = {L"apply", L"copy", L"rename", L"credit", L"remove", L"export", L"exportPreview"};
        if (m[L"theme"].Str() == id &&
            (op.rfind(L"steam", 0) == 0 || std::any_of(std::begin(kLibrarys), std::end(kLibrarys), [&](const wchar_t *k) { return op == k; }))) {
            ALOG(L"project: %s asked of project %s -- refused", op.c_str(), id.c_str());
            return true;
        }
        // A slider let go of: what it moved may reach further than before.
        if (op == L"commit") CheckRigs();
        if (library_.open() != id || (op != L"undo" && op != L"redo" && op != L"cancel")) return false;
        const bool ok = op == L"undo" ? projects_.Undo(library_) : op == L"redo" ? projects_.Redo(library_) : projects_.Cancel(library_, (int)m[L"gesture"].Num());
        if (ok && !projects_.Save()) Problem(i18n::Tr("project.refused.disk"));
        ShowStage();
        SendState();
        if (ok) RenderPreview();
        SendPreview(seq);
        CheckRigs();
        return true;
    }
    std::vector<std::wstring> made;
    std::wstring why;
    // What the library holds of the project open now that was not saved, before another takes its place.
    if (projects_.open() && (op == L"projectNew" || op == L"projectOpen" || op == L"projectClose")) {
        Save();
        KeepProjectPicture();
    }
    // The stage reads the folder of the project it shows.
    if (op == L"projectNew" || op == L"projectOpen" || op == L"projectClose") {
        StopArea();
        StopStage();
        solo_.clear();
        ForgetEffectThumbs();
    }
    if (op == L"projectNew") {
        NewProject(m, seq);
    } else if (op == L"projectOpen") {
        // One the page was told of; anywhere else the person shows the way.
        std::wstring dir = m[L"folder"].Str();
        if (dir.empty()) dir = PickFolder(hwnd_, i18n::Tr("project.pick_open"), kProjectFolder, FOLDERID_Documents);
        else if (!KnownProject(dir) && (dir = SandboxPath(m[L"folder"])).empty()) why = i18n::Tr("project.refused.moved_folder");
        const bool ok = !dir.empty() && !importing_ && projects_.Open(dir, &why);
        ProjectOpened(op, ok, seq, why);
        // Moved or deleted since the page was told of it, it is on the list no longer.
        if (!ok) SendRecentProjects();
    } else if (op == L"projectClose") {
        if (library_.open() == id) library_.Close();
        projects_.Close();
        library_.Reload();
        ProjectEdited(op, true, true, seq, made, L"");
        SendState();
    } else if (op == L"projectRename") {
        const bool ok = projects_.Rename(m[L"name"].Str(), &why);
        if (ok) library_.Reload();
        ProjectEdited(op, ok, false, seq, made, why);
    } else if (op == L"projectAnimate") {
        const bool ok = projects_.Animate(library_, &why);
        ProjectEdited(op, ok, false, seq, made, why);
    } else if (op == L"projectEdit") {
        const bool ok = projects_.Edit(library_, m[L"edits"].Items(), &made, &why, StageCanvas(), m[L"loops"].Bool(), m[L"fresh"].Bool());
        ProjectEdited(op, ok, m[L"live"].Bool(), seq, made, why);
    } else if (op == L"projectPicture") {
        std::wstring file = SandboxPath(m[L"file"]);
        if (file.empty() && projects_.open()) file = PickPicture(hwnd_);
        // Decoded here, as the person: a large picture takes a moment, during which the window waits.
        const HCURSOR was = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        const scenedraft::PixelsRef pixels = file.empty() ? nullptr : projectbuild::ReadPicture(file, &why);
        const sceneedit::Place place{m[L"parent"].Str(), m[L"at"].IsNumber() ? (int)std::clamp(m[L"at"].Num(), -1.0, 1000.0) : -1};
        const bool ok = pixels && projects_.Picture(library_, *pixels, place, m[L"asset"].Str(), &made, &why, m[L"wear"].Str(), StageCanvas());
        SetCursor(was);
        ProjectEdited(op, ok, false, seq, made, why);
    } else if (op == L"projectHit") {
        ProjectHit(m, seq);
    } else if (op == L"projectTry") {
        ProjectTry(m);
    } else if (op == L"projectSolo") {
        ProjectSolo(m);
    } else if (op == L"projectArea") {
        ProjectArea(m);
    } else if (op == L"projectBrush") {
        ProjectBrush(m, seq);
    } else if (op == L"projectPick") {
        ProjectPick(m, seq);
    } else if (op == L"projectShape") {
        ProjectShape(m, seq);
    } else if (op == L"projectCut") {
        ProjectCut(m, seq);
    } else if (op == L"projectRig") {
        ProjectRig(m, seq);
    } else if (op == L"projectBones") {
        ProjectBones(m);
    } else if (op == L"projectWeights") {
        ProjectWeights(m, seq);
    } else if (op == L"projectSculpt") {
        ProjectSculpt(m, seq);
    } else if (op == L"projectEyes") {
        ProjectEyes(m, seq);
    } else if (op == L"projectEyesReach") {
        ProjectEyesReach(m, seq);
    } else if (op == L"projectEyesMake") {
        ProjectEyesMake(m, seq);
    } else if (op == L"projectBuild") {
        BuildProject(L"", true, seq);
    } else if (op == L"projectExport") {
        std::wstring path = SandboxPath(m[L"file"]);
        if (path.empty() && projects_.open())
            path = PickFile(hwnd_, i18n::Tr("filter.themes"), importable::Patterns(importable::kPackages), L"altheme", true,
                            Stem(Projects::NewDir(projects_.folder()->info().name) + L".altheme") + L".altheme");
        if (path.empty()) AnswerProject(op, seq, false, L"", made);
        else BuildProject(path, m[L"pictures"].Bool(), seq);
    } else if (op == L"projectPublish") {
        OpenPublishProject();
    } else if (op == L"projectCatalog") {
        json::Writer w;
        w.BeginObject().Member(L"type", L"projectCatalog");
        sceneedit::WriteCatalog(w);
        w.EndObject();
        Send(w);
    } else if (op == L"projectRecent") {
        SendRecentProjects();
    } else if (op == L"projectListRename" || op == L"projectListRemove" || op == L"projectListShow") {
        const std::wstring dir = m[L"folder"].Str();
        bool ok = true;
        if (op == L"projectListRemove") Projects::Unlist(dir);
        else if (!KnownProject(dir)) ok = false, why = i18n::Tr("project.refused.moved_folder");
        else if (op == L"projectListRename") ok = projects_.Rename(dir, m[L"name"].Str(), &why);
        else ShellExecuteW(hwnd_, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        SendRecentProjects();
        AnswerProject(op, seq, ok, why, made);
    } else {
        return false;
    }
    return true;
}

void Host::SendRecentProjects() {
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectRecent").Key(L"projects").BeginArray();
    recent_ = Projects::Recent();
    for (size_t n = 0; n < recent_.size(); ++n) {
        project::Info info;
        project::ReadInfo(recent_[n], &info);
        // Named by when it was drawn, so that a newer one is loaded.
        WIN32_FILE_ATTRIBUTE_DATA file{};
        std::wstring picture;
        if (GetFileAttributesExW((recent_[n] + kProjectPicture).c_str(), GetFileExInfoStandard, &file))
            picture = L"recent/" + std::to_wstring(n) + L".png?r=" + std::to_wstring(file.ftLastWriteTime.dwHighDateTime) + L"." +
                      std::to_wstring(file.ftLastWriteTime.dwLowDateTime);
        w.BeginObject().Member(L"folder", recent_[n]).Member(L"name", info.name).Member(L"built", info.built);
        w.Member(L"picture", picture).EndObject();
    }
    w.EndArray().EndObject();
    Send(w);
}

void Host::AnswerProject(const std::wstring &op, int seq, bool ok, const std::wstring &why, const std::vector<std::wstring> &made) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectAnswer").Member(L"op", op).Member(L"seq", seq).Member(L"ok", ok).Member(L"why", why);
    w.Key(L"made").BeginArray();
    for (const std::wstring &id : made) w.String(id);
    w.EndArray().EndObject();
    Send(w);
}

void Host::SendProject(bool dragging) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"project").Key(L"project");
    projects_.Write(w, dragging);
    w.EndObject();
    if (w.text() == projectSent_ || (projectSent_.empty() && !projects_.open())) return;
    projectSent_ = w.text();
    Send(w);
}

void Host::ProjectEdited(const std::wstring &op, bool ok, bool live, int seq, const std::vector<std::wstring> &made, std::wstring why,
                         bool aside) {
    // Written as it is, an unsaved slider on its components with it.
    if (ok && !live && !(aside ? projects_.SaveAside(SaveFailed()) : projects_.Save())) {
        why = i18n::Tr("project.refused.disk");
        // A stroke that could not be kept is not shown as if it had been.
        stage_.TakeBack();
    }
    ShowProject();
    SendProject(live);
    AnswerProject(op, seq, ok, why, made);
    // The layers of the scene are the theme's, and the components lie among them.
    if (projects_.StackChanged() && library_.open() == projects_.id()) {
        SendState();
        RenderPreview();
        SendPreview(seq);
    }
    if (ok && !live) CheckRigs();
}

std::function<void()> Host::SaveFailed() const {
    return [window = hwnd_] { PostMessageW(window, kSaveFailed, 0, 0); };
}

void Host::ProjectOpened(const std::wstring &op, bool ok, int seq, const std::wstring &why) {
    if (ok) {
        library_.Reload();
        library_.Open(projects_.id());
        KeepProjectPicture();
        Reshow();
    }
    AnswerProject(op, seq, ok, why, {});
}

bool Host::ForProject(const std::wstring &id, const steam_workshop::Records &records) const {
    const ThemeEntry *e = library_.Entry(id);
    steam_workshop::ThemeSource theme;
    theme.id = id;
    theme.builtIn = !e || e->builtIn || id == projects_.id();
    theme.plugin = !library_.PluginOf(id).empty();
    return steam_workshop::RefusalFor(theme, records) == steam_workshop::Refusal::None;
}

void Host::KeepProjectPicture() {
    const std::wstring id = projects_.id();
    if (id.empty() || !library_.Entry(id)) return;
    constexpr UINT kWidth = 640;
    UINT height = 0;
    Shape(id, kWidth, &height);
    const std::vector<Screen> wall = Wall(kWidth, height);
    Picture p;
    const theme::Theme t = library_.Edited(id);
    const Draw draw = library_.settings().components ? Draw::Everything : Draw::WallpaperOnly;
    if (ProjectAnimated(id)) {
        const std::vector<std::wstring> between = draw == Draw::Everything ? DivisionOf(library_, id, t).Layers() : std::vector<std::wstring>();
        const std::shared_ptr<const plugin::Layers> f = stage_.Last();
        std::shared_ptr<Parts> parts;
        // Not while the stage leaves out what lies over a layer that is worked on.
        if (f && !alone_ && (between.empty() || (stage_.LastPieces() == between && f->pieces.size() == between.size())))
            parts = std::make_shared<Parts>(PartsOf(f->width, f->height, f->back, f->pieces));
        if (parts && parts->back.width) {
            if (between.empty()) {
                for (const Picture &piece : parts->pieces) layers::LayOver(parts->back.bgra.data(), piece.bgra.data(), piece.bgra.size() / 4);
                parts->pieces.clear();
            }
            parts->placed = true;
            pictures_.Show(id, std::move(parts));
        } else if (GetFileAttributesW((projects_.folder()->dir() + kProjectPicture).c_str()) != INVALID_FILE_ATTRIBUTES) {
            return;
        }
    }
    const bool drawn = pictures_.Theme(t, kWidth, height, draw, &p, nullptr, &wall, L"", nullptr, id);
    pictures_.Show(L"", nullptr);
    if (!drawn) return;
    const std::vector<uint8_t> png = Png(p);
    // Without one the list shows an empty frame: nothing to trouble the person with.
    if (!projects_.folder()->WritePicture(png)) ALOG(L"project: the picture of %s could not be written", projects_.folder()->dir().c_str());
}

void Host::NewProject(const json::Value &m, int seq) {
    const std::wstring from = m[L"from"].Str(), op = L"projectNew";
    if (RefuseWhileBusy()) return AnswerProject(op, seq, false, L"", {});
    const bool video = from == L"video", example = from == L"example", file = video || from == L"picture";
    std::wstring why, source, name = m[L"name"].Str(), id = m[L"theme"].Str();
    project::Moment moment;
    if (file) {
        source = SandboxPath(m[L"file"]);
        if (source.empty())
            source = video ? PickFile(hwnd_, i18n::Tr("filter.videos"), importable::Patterns(importable::kVideos), nullptr, false, L"")
                           : PickFile(hwnd_, i18n::Tr("filter.project_pictures"),
                                      importable::Patterns(importable::kPictures) + L";" + importable::Patterns(importable::kLayered), nullptr, false, L"");
        if (source.empty()) return AnswerProject(op, seq, false, L"", {});
        if (name.empty()) name = Stem(source);
    } else if (example) {
        id = m[L"example"].Str();
        if (name.empty()) name = examples::Name(id);
        if (name.empty()) name = i18n::Tr("project.unnamed");
    } else if (from == L"theme") {
        if (!ForProject(id, steam_workshop::LoadRecords(steam_workshop::RecordsPath())))
            return AnswerProject(op, seq, false, i18n::Tr("project.refused.theme"), {});
        if (name.empty()) name = library_.Entry(id)->name;
        moment = Projects::FromTheme(library_, id);
    } else {
        if (name.empty()) name = i18n::Tr("project.unnamed");
        moment = Projects::Plain();
    }
    std::wstring dir = SandboxPath(m[L"folder"]);
    if (dir.empty()) dir = m[L"choose"].Bool() ? PickFolder(hwnd_, i18n::Tr("project.pick_new"), kProjectFolder, FOLDERID_Documents) : Projects::NewDir(name);
    if (dir.empty()) return AnswerProject(op, seq, false, L"", {});
    std::unique_ptr<project::Folder> folder = project::Folder::New(dir);
    if (!folder) return AnswerProject(op, seq, false, i18n::Tr("project.refused.folder"), {});
    if (!file && !example) {
        const bool ok = projects_.Begin(std::move(folder), moment, name, &why);
        return ProjectOpened(op, ok, seq, why);
    }
    // The file is brought in as an import is, only into the project: a video may take minutes.
    const std::wstring staged = folder->Staging();
    if (staged.empty()) {
        project::Folder::Discard(std::move(folder));
        return AnswerProject(op, seq, false, i18n::Tr("project.refused.disk"), {});
    }
    newProject_ = std::move(folder);
    newProjectName_ = name;
    newProjectScene_ = nullptr;
    newProjectNotes_.clear();
    if (example) {
        // Its pictures and masks go into the folder's pixels, and the lowest picture is staged as a picture is.
        project::Folder *into = newProject_.get();
        return ProjectWork(L"projectNew", i18n::Tr("busy.processing", {{L"name", name}}), seq, [this, id, staged, name, into](const staging::Progress &progress) {
            staging::Result r;
            examples::Made made;
            const sceneedit::Keep keep = [into](const scenedraft::Pixels &p) { return into->Put(p); };
            if (!examples::Make(examples::Dir(), id, name, keep, &made, &r.error)) return r;
            progress(0.8);
            r = staging::MediaOf(made.picture, L"", staged, name);
            if (r.ok) newProjectScene_ = made.scene.moment;
            return r;
        });
    }
    if (!video && psdproject::IsPsd(source)) {
        // Its layers are drawn into the folder's pixels here, as the person; the picture of them all is staged as
        // a picture is.
        project::Folder *into = newProject_.get();
        return ProjectWork(L"projectNew", i18n::Tr("busy.processing", {{L"name", name}}), seq, [this, source, staged, name, into](const staging::Progress &progress) {
            staging::Result r;
            psdproject::Made made;
            const sceneedit::Keep keep = [into](const scenedraft::Pixels &p) { return into->Put(p); };
            if (!psdproject::Make(source, name, keep, &cancel_, [&progress](double f) { progress(f * 0.95); }, &made, &r.error)) return r;
            r = staging::MediaOf(made.picture, source, staged, name);
            if (r.ok) {
                newProjectScene_ = made.scene.moment;
                newProjectNotes_ = std::move(made.notes);
            }
            return r;
        });
    }
    ProjectWork(L"projectNew", i18n::Tr("busy.processing", {{L"name", name}}), seq, [this, source, staged, name](const staging::Progress &progress) {
        return staging::Media(source, staged, cancel_, progress, name);
    });
}

void Host::ProjectWork(const std::wstring &op, const std::wstring &label, int seq, std::function<staging::Result(const staging::Progress &)> work) {
    projectOp_ = op;
    projectLabel_ = label;
    projectSeq_ = seq;
    cancel_ = false;
    importing_ = true;
    Busy(label, 0);
    worker_ = std::thread([this, work = std::move(work)] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        // A PSD of 8K with groups in groups takes a canvas of 130 MB for each of them.
        try {
            projectResult_ = work([this](double f) { PostMessageW(hwnd_, kProjectProgress, (WPARAM)(std::clamp(f, 0.0, 1.0) * 100), 0); });
        } catch (const std::bad_alloc &) {
            ALOG(L"project: there is not the memory for %s", projectOp_.c_str());
            projectResult_ = {};
            projectResult_.error = i18n::Tr("error.memory");
        }
        if (SUCCEEDED(co)) CoUninitialize();
        PostMessageW(hwnd_, kProjectDone, 0, 0);
    });
}

void Host::BuildProject(const std::wstring &path, bool pictures, int seq) {
    const std::wstring op = path.empty() ? L"projectBuild" : L"projectExport";
    if (!projects_.open() || RefuseWhileBusy()) return AnswerProject(op, seq, false, L"", {});
    if (!projects_.Save()) return AnswerProject(op, seq, false, i18n::Tr("project.refused.disk"), {});
    projectTaken_ = projectbuild::Take(*projects_.folder(), projects_.now(), library_.settings());
    projectDir_ = path.empty() ? staging::NewImportDir() : std::wstring();
    if (!projectTaken_ || (path.empty() && projectDir_.empty())) {
        projectTaken_.reset();
        return AnswerProject(op, seq, false, i18n::Tr("error.temp_dir"), {});
    }
    const std::wstring name = projectTaken_->info.name;
    buildAsks_.clear();
    buildReplaces_.clear();
    buildReplaceAsked_ = false;
    ProjectWork(op, i18n::Tr("busy.packing", {{L"name", name}}), seq, [this, path, pictures](const staging::Progress &progress) {
        staging::Result r;
        if (path.empty()) {
            r = projectbuild::Stage(*projectTaken_, projectDir_, cancel_, progress);
            // What the components it brings can do is confirmed before they are installed, as a theme package's is;
            // one of which that cannot be told is not installed.
            if (r.ok && !BuildCapabilities(projectDir_, &buildAsks_, cancel_) && !cancel_) {
                r = {};
                r.error = i18n::Tr("component.error.capabilities");
            }
            return r;
        }
        r.ok = projectbuild::WriteTheme(*projectTaken_, path, pictures, cancel_, &r.error);
        return r;
    });
}

void Host::ProjectDone() {
    if (worker_.joinable()) worker_.join();
    if (projectOp_.empty()) return;
    if (projectOp_ == L"projectBuild" && projectResult_.ok && !cancel_ && AskCapabilities(std::exchange(buildAsks_, {}), L"theme", 1)) {
        // Still under way, so nothing else starts; the bar goes while the page asks, and ConfirmCapabilities comes back here.
        pendingBuild_ = true;
        Busy(L"", 0);
        ALOG(L"project: what its components can do waits to be confirmed");
        return;
    }
    if (projectOp_ == L"projectBuild" && projectResult_.ok && !cancel_ && !std::exchange(buildReplaceAsked_, true)) {
        theme::Theme t;
        pendingReplace_ = projectbuild::FromAnotherFolder(projectTaken_->folder->dir());
        if (!pendingReplace_.empty() && LoadTheme(pendingReplace_, &t, nullptr)) {
            // Waits as the question before it does; ConfirmReplace comes back here.
            asking_ = {};
            asking_.BeginObject().Member(L"type", L"replaceTheme").Member(L"name", t.name).EndObject();
            Send(asking_);
            Busy(L"", 0);
            ALOG(L"project: whether it replaces theme %s, built in another folder, waits to be answered", pendingReplace_.c_str());
            return;
        }
        pendingReplace_.clear();
    }
    importing_ = false;
    Busy(L"", 0);
    const std::wstring op = std::exchange(projectOp_, L"");
    const staging::Result r = std::exchange(projectResult_, {});
    bool ok = r.ok && !cancel_;
    std::wstring why = cancel_ ? std::wstring() : r.error;
    if (!r.ok && !cancel_ && why.empty()) why = i18n::Tr("project.build.failed");
    if (op == L"projectNew") {
        if (ok) ok = projects_.BeginStaged(std::move(newProject_), newProjectName_, &why, std::exchange(newProjectScene_, nullptr));
        else project::Folder::Discard(std::move(newProject_));
        newProjectScene_ = nullptr;
        ProjectOpened(op, ok, projectSeq_, why);
        // What of a Photoshop file's layers the scene could not have as they were.
        const std::vector<std::wstring> notes = std::exchange(newProjectNotes_, {});
        if (ok && !notes.empty()) {
            std::wstring text;
            for (const std::wstring &n : notes) text += (text.empty() ? L"" : L"\n") + n;
            Problem(text, i18n::Tr("psd.notes.title"));
        }
        return;
    }
    // A project closed meanwhile, or another opened, is opened once more to say what it was built as.
    if (ok && op == L"projectBuild") {
        std::unique_ptr<project::Folder> closed;
        std::wstring link;
        project::Folder *folder = projects_.id() == projectTaken_->info.id ? projects_.folder() : nullptr;
        if (!folder) {
            const std::wstring dir = projectTaken_->folder->dir();
            projectTaken_->folder.reset();
            closed = project::Folder::Open(dir, &link);
            folder = closed.get();
        }
        projectbuild::Window window;
        window.elevated = [this](const std::wstring &args) { return SandboxDeclines() ? (int)commit::kDeclined : commit::RunElevated(hwnd_, args); };
        window.save = [this] { return Save(); };
        window.replaces = buildReplaces_;
        std::wstring theme, old;  // `old`: the theme it takes the place of
        const projectbuild::Outcome outcome = folder && folder->writable() ? projectbuild::Commit(library_, *folder, projectDir_, window, &theme, &old) : projectbuild::Outcome::Failed;
        ok = outcome == projectbuild::Outcome::Done;
        if (outcome == projectbuild::Outcome::Failed) why = link.empty() ? i18n::Tr("msg.write_failed") : i18n::Tr("project.refused.link", {{L"name", link}});
        if (ok) {
            // The Workshop item the theme was published as is the new one's, as when a theme is renamed. So is
            // the project's own, published while the library had no theme of it.
            steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
            if (workshop_publish::MoveItems(folder->info().id, builtthemes::RealFolder(folder->dir()), old, theme, builtthemes::Load(), &records) &&
                !steam_workshop::SaveRecords(steam_workshop::RecordsPath(), records))
                ALOG(L"steam: %s could not be written", steam_workshop::RecordsPath().c_str());
        }
        pictures_.Forget();
        KeepProjectPicture();
        Reshow();
    }
    projectTaken_.reset();
    if (!projectDir_.empty()) secure::RemoveTree(projectDir_);
    projectDir_.clear();
    SendProject();
    AnswerProject(op, projectSeq_, ok, why, {});
}

void Host::ConfirmReplace(bool accepted) {
    if (pendingReplace_.empty()) return;
    asking_ = {};
    if (accepted) buildReplaces_ = pendingReplace_;
    pendingReplace_.clear();
    ProjectDone();
}

void Host::StopProject() {
    StopArea();
    FinishRig();
    weighedRig_ = nullptr;
    StopStage();
    solo_.clear();
    ForgetEffectThumbs();
    // Closed while a file was brought into a new project, which is none yet.
    project::Folder::Discard(std::move(newProject_));
    if (!projectDir_.empty()) secure::RemoveTree(projectDir_);
    projectTaken_.reset();
    KeepProjectPicture();
    projects_.Close();
}

}  // namespace app
