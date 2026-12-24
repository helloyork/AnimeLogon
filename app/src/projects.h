// The project open in a window (projectfolder.h), as the window's library sees it: one more theme, which is in
// no store. Everything a theme's page can do (library.h) then works on the project as it does on an
// installed theme, with nothing written twice: Projects stands between the library and the stores on
// disk, gives it the project's theme and the author's changes among settings.ini's, and, when the library
// saves, keeps the project's part for the project and passes settings.ini only the rest -- nothing at all
// when the rest has not changed. With no project open it passes everything straight through.
//
// The project has an undo of its own. A step is the whole project (project::Moment), so that changes to
// its components and to its scene are undone in the order they were made; the library's own steps, which
// an installed theme is undone by, hold nothing of it.
//
// Once its picture is animated, the picture's layers are the theme's: each of the scene that is in no group,
// but for the lowest, which is the background, is a layer of the theme (theme.h) with the same id and the
// name it has, and they lie with the components in one stack, the author's `order`. The scene alone says
// which layers there are and how they follow one another, and the project's theme is given them as it is
// read; what an edit of the scene changes is where the components lie among them, which the same step sets
// (Restacked). A layer moved past another in the stack is moved in the scene.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "animelogon/resolve.h"
#include "animelogon/settings.h"

#include "json.h"
#include "library.h"
#include "projectbuild.h"
#include "projectfolder.h"
#include "sceneedit.h"

namespace app {

// The stores on disk with one project's theme among the themes, and what the project keeps for itself
// beside what the library has. Nothing it holds changes, so a thread building the project may have its own.
class ProjectStore : public animelogon::ThemeStore {
public:
    ProjectStore(std::wstring dir, const project::Info &info, const project::Moment &moment);
    bool LoadTheme(const std::wstring &id, animelogon::theme::Theme *theme, std::wstring *why) const override;
    bool LoadWallpaper(const std::wstring &id, animelogon::WallpaperInfo *info, std::wstring *why) const override;
    bool LoadComponent(const std::wstring &id, animelogon::skin::Skin *component, std::wstring *why) const override;
    bool LoadSound(const std::wstring &id, animelogon::files::File *file, std::wstring *why) const override;
    bool LoadFont(const std::wstring &id, animelogon::files::File *file, std::wstring *why) const override;
    bool LoadPicture(const std::wstring &id, animelogon::data::Picture *picture, std::wstring *why) const override;
    bool LoadShape(const std::wstring &id, animelogon::files::File *file, std::wstring *why) const override;
    bool HasPicture(const std::wstring &path) const override;
    bool PluginRoom(const std::wstring &pluginId, const std::wstring &themeId, long *revision) const override;
    bool LoadStill(const std::wstring &id, std::wstring *path) const override;

    // The wallpapers and components only the project has, and what it says of a file of its own.
    std::vector<animelogon::WallpaperInfo> Wallpapers() const;
    std::vector<animelogon::ComponentEntry> Components() const;
    bool OwnFile(const std::wstring &id, animelogon::files::Kind kind, animelogon::files::File *out) const;

private:
    std::wstring dir_, id_, name_;
    std::shared_ptr<const std::string> theme_;
    std::optional<std::vector<sceneedit::Top>> layers_;  // of its picture, once that is animated
};

// A person's or an author's changes to a theme as a project holds them (project::Moment::edits), and back.
std::string EditsOf(const animelogon::ThemeOverrides &overrides);
animelogon::ThemeOverrides OverridesOf(const std::string &edits);

// The layers of a project's picture from the bottom up, the background first: those of its scene, or, of a
// picture not animated, the picture itself without an id and the layers the theme has.
std::vector<sceneedit::Top> LayersOf(const project::Moment &moment);
// The stack of a project, the background first, once its layers have gone from `was` to `now`: each
// component stays beside the layers it was beside. A new layer comes directly over the one under it, and
// one that takes the place of others, as a group does and what it held, where the topmost of those was.
std::vector<std::wstring> Restacked(const std::vector<std::wstring> &stack, const std::vector<std::wstring> &was, const std::vector<std::wstring> &now);

class Projects : public Stores {
public:
    explicit Projects(const Stores &disk) : disk_(disk) {}
    ~Projects() override { Close(); }

    // --- as the library's stores
    const animelogon::ThemeStore &Store() const override;
    std::vector<animelogon::ThemeEntry> Themes() const override;
    std::vector<animelogon::WallpaperInfo> Wallpapers() const override;
    std::vector<animelogon::ComponentEntry> Components() const override;
    animelogon::Settings ReadSettings() const override;
    bool TryReadSettings(animelogon::Settings *out, std::wstring *why) const override;
    bool WriteSettings(const std::wstring &text) const override;
    uint64_t SettingsStamp() const override { return disk_.SettingsStamp(); }
    uint64_t ThemeStamp(const std::wstring &theme) const override { return open_ && theme == id() ? stamp_ : 0; }
    bool LayersPass(const std::wstring &theme) const override { return open_ && open_->now.animation && theme == id(); }
    animelogon::rotation::State ReadRotation() const override { return disk_.ReadRotation(); }
    bool LoadFile(const std::wstring &id, animelogon::files::File *out) const override;
    bool LoadFont(const std::wstring &id, animelogon::files::File *out) const override;
    bool LoadMedia(const std::wstring &id, animelogon::files::File *out) const override { return disk_.LoadMedia(id, out); }
    bool LoadPicture(const std::wstring &id, animelogon::files::File *out) const override;
    std::vector<animelogon::files::File> Fonts() const override { return disk_.Fonts(); }
    std::map<std::wstring, animelogon::plugin::Run> PluginRuns() const override { return disk_.PluginRuns(); }
    std::map<std::wstring, animelogon::wallhealth::Entry> WallpaperHealth() const override { return disk_.WallpaperHealth(); }

    // --- the project open here: one at a time. The library is to Reload after each of these.
    // Each returns false, with a sentence for the person, when it cannot; a project open stays open then.
    // One with the id of another that is still where it was last opened is a copy of that: it gets an id of
    // its own, and is built and published apart from it.
    bool Open(const std::wstring &dir, std::wstring *why);
    // Makes a project in `folder` (project::Folder::New) and opens it: of `moment`, Plain or FromTheme; or
    // of a picture or a video, once staging::Media has put it in the folder's new\ -- with `animation`, the scene
    // its picture is already, whose pixels the folder has (a Photoshop file's layers, psdproject.h).
    bool Begin(std::unique_ptr<project::Folder> folder, const project::Moment &moment, const std::wstring &name, std::wstring *why);
    bool BeginStaged(std::unique_ptr<project::Folder> folder, const std::wstring &name, std::wstring *why,
                     project::AnimationRef animation = nullptr);
    static project::Moment Plain();  // a clock over nothing
    static project::Moment FromTheme(const Library &library, const std::wstring &id);
    void Close();
    bool Rename(const std::wstring &name, std::wstring *why);

    bool open() const { return open_ != nullptr; }
    // Its id, which is its theme's in the library; empty when none is open.
    std::wstring id() const { return open_ ? open_->folder->info().id : std::wstring(); }
    project::Folder *folder() const { return open_ ? open_->folder.get() : nullptr; }
    const project::Moment &now() const { return open_->now; }

    // --- editing it. `library` is the one over these stores: what it holds that was not saved yet (a
    // slider still moving) is taken first, so that the order is the order things were done in.
    // The gesture the page's message is part of: changes in one gesture are one step, as in the library.
    // `step` is what the page calls what the message does ("Add “Petals”"), which undo and redo say of the
    // step it makes: also of one a later message of the same gesture makes. `live`: the message is a change still
    // being made (a slider held), which the library keeps until it is let go of: Commit.
    void Gesture(int gesture, const std::wstring &step = L"", bool live = false);
    // A slider let go of: what the library kept of it becomes a step now, the step of the gesture it was moved in
    // when that was the message just before, and called what that was called.
    void Commit() { if (open_) Gesture(open_->live); }
    // Library::Cancel for whatever was changed in a gesture, a stroke that is not ended included.
    bool Cancel(Library &library, int gesture);
    // Its picture becomes a scene, and layers cut out of it become layers of that.
    bool Animate(Library &library, std::wstring *why);
    // Edits to the scene as the page sends them (sceneedit::Apply), made together or not at all; `canvas` is
    // what those by the pointer are over. One with `over` names an item of the stack, which what it moves or
    // makes goes directly over. With `loops`, tracks of keys that go round and come to their ends as they began are kept so
    // (sceneedit::LoopsKept). With `fresh` they are made to the scene as it was when the gesture began, not as the gesture
    // has made it since: for one that shows one thing in place of another, and neither makes nor takes a layer.
    bool Edit(Library &library, const std::vector<json::Value> &edits, std::vector<std::wstring> *made, std::wstring *why,
              const scenedrag::Canvas &canvas = {}, bool loops = false, bool fresh = false);
    // Library::MoveTo for a layer of the scene, which may pass the others.
    bool MoveTo(Library &library, const std::wstring &layer, size_t to);
    // Whether the stack has another item, name or order since this was last asked.
    bool StackChanged() { return std::exchange(restacked_, false); }
    // What came of an edit to the bones of a layer; `file` is the name its rig is kept by, empty without one.
    // With `again` the bones are as they were, and it belongs to the step there is. `kept`: the name the rig was
    // kept by already, on the thread that made it (project::Folder::Put); empty to keep it here.
    bool Bend(Library &library, const std::wstring &layer, const rigedit::Made &rig, bool again, std::wstring *file,
              std::vector<std::wstring> *made, std::wstring *why, const std::wstring &kept = L"", const scenedrag::Canvas &canvas = {});
    // The closing eyes made of a layer (sceneedit::PutEyes), as one step, with `rig`, what came of its own rig when that
    // is another for them, kept by the name `kept`; null when it is as it was.
    bool PutEyes(Library &library, const sceneedit::EyesMade &eyes, const rigedit::Made *rig, const std::wstring &kept, const scenedrag::Canvas &canvas,
                 std::vector<std::wstring> *made, std::wstring *why);
    // Painting on an area, in the gesture asked: its pixels, for the caller to paint on until EndStroke, which
    // anything else done to the project calls first. Nothing is a step, or written, before that. What has no area
    // yet gets one of `width` x `height`, all of it or nothing. `mask` is the scene's that shows it, empty for one
    // that is only chosen. Null, with a sentence for the person, when it cannot be.
    std::shared_ptr<animelogon::scenedraft::Pixels> BeginStroke(Library &library, const sceneedit::AreaId &id, int width, int height, bool full,
                                                                std::wstring *mask, std::wstring *why);
    // Whether these are the pixels being painted on.
    bool Strokes(const animelogon::scenedraft::Pixels *pixels) const { return pixels && open_ && open_->stroke.pixels.get() == pixels; }
    // False when what was painted could not be kept: the area is as it was before.
    bool EndStroke() const;
    // An area picked or changed as a whole, as one step; without pixels it is none again.
    bool SetArea(Library &library, const sceneedit::AreaId &id, const animelogon::scenedraft::Pixels *pixels, const project::Clicks &clicks, std::wstring *why);
    // A part of a layer's picture becomes a layer of its own (sceneedit::CutOut); the pixels are the project's already.
    bool CutOut(Library &library, const sceneedit::CutPart &cut, const scenedrag::Canvas &canvas, std::vector<std::wstring> *made, std::wstring *why);
    // A picture as a new layer, or with `asset` in place of one the scene has, or with `wear` one more that the
    // particles layer of that id wear, made small enough for them.
    bool Picture(Library &library, const animelogon::scenedraft::Pixels &pixels, const sceneedit::Place &place, const std::wstring &asset,
                 std::vector<std::wstring> *made, std::wstring *why, const std::wstring &wear = L"", const scenedrag::Canvas &canvas = {});
    bool Undo(Library &library) { return open_ && Go(library, &open_->undo, &open_->redo); }
    bool Redo(Library &library) { return open_ && Go(library, &open_->redo, &open_->undo); }
    bool CanUndo() const { return open_ && !open_->undo.empty(); }
    bool CanRedo() const { return open_ && !open_->redo.empty(); }
    // What the step Undo or Redo would take back or make again is called; empty when the page did not say.
    std::wstring UndoStep() const { return CanUndo() ? open_->undo.back().step : std::wstring(); }
    std::wstring RedoStep() const { return CanRedo() ? open_->redo.back().step : std::wstring(); }
    // Writes the project as it is. False when it could not: it stays as it was on disk, and as it is here.
    bool Save() const;
    // Save, with the state written on a thread of its own (project::Folder::WriteAside) once what it names has been
    // written here; `failed` is called on that thread when the state could not be written. False when what it
    // names could not be.
    bool SaveAside(std::function<void()> failed) const;

    // The project for the page: an object, or null. During a drag what its theme would be is said as it was
    // before, since finding that out reads the whole scene again at every step.
    void Write(json::Writer &w, bool dragging = false) const;
    // Whether the pictures and masks of the project's scene take more than they may, by their headers alone. No edit makes
    // such a scene (scenedraft::kMaxVideoBytes), but one may be opened: it can still be made smaller, and is not drawn.
    bool TooMuch() const;
    // Whether components of `shown`, the project's theme as it is seen, are only in the project's folder, or show files that
    // are: another theme that was given them would have nothing to draw. What is nowhere is not counted.
    bool OnlyHere(const animelogon::theme::Theme &shown) const;

    // --- projects the person had open, the last first: %LOCALAPPDATA%\AnimeLogon\projects.txt, a folder a
    // line. It has more than are listed, those taken off the list after a `-`, and those that cannot be read for now, for
    // a copy to be told by.
    static std::vector<std::wstring> Recent();  // those listed
    static std::vector<std::wstring> Known();   // every one that is still where it was
    static void Remember(const std::wstring &dir);
    // Takes a project off the list, until it is opened again. Nothing in its folder is touched.
    static void Unlist(const std::wstring &dir);
    // Rename, for a project that need not be open here. False, with a sentence for the person, when it cannot
    // be: another window has it open, say.
    bool Rename(const std::wstring &dir, const std::wstring &name, std::wstring *why);
    // Where a new project called `name` goes when the person does not say: Documents\AnimeLogon\Projects\
    // <name>, or with a number when that is taken.
    static std::wstring NewDir(const std::wstring &name);

private:
    // A step to undo or redo: the project as it was, or is to be again, and what was done between that and the
    // project next to it, as the page called it. Kept here only, never written.
    struct Kept : project::Moment {
        std::wstring step;
        int moment = 0;
    };
    struct Opened {
        std::unique_ptr<project::Folder> folder;
        project::Moment now;
        std::vector<Kept> undo, redo;
        std::vector<Kept> dropped;  // what could be redone before the last step
        // Which of the project's moments `now` is, numbered as steps make them: undo and redo come back to the same number,
        // by which the page finds again what was selected then.
        int moment = 0, moments = 0;
        int gesture = 0, asked = 0;  // the last step's, and the message's being answered
        int live = 0;                // the gesture of the message before, when that was a live change
        std::wstring said;                // what the message being answered does, as the page called it
        std::map<int, std::wstring> steps;  // the same of the latest gestures
        struct {
            sceneedit::AreaId on;
            std::shared_ptr<animelogon::scenedraft::Pixels> pixels;
            int gesture = 0;
        } stroke;
        std::pair<project::AnimationRef, bool> weighed;  // what TooMuch last said, and of which scene
        std::optional<projectbuild::AsScene> asScene;  // as the page was last told
        // For `now`: what its picture's layers are, and the stores as the library sees them.
        std::vector<sceneedit::Top> layers;
        std::shared_ptr<const std::string> theme;
        std::unique_ptr<ProjectStore> store;
        std::map<std::pair<std::wstring, std::array<double, 4>>, bool> reaches;  // what Reaches found: a mask of a name never changes
        std::map<std::wstring, std::shared_ptr<const animelogon::rig::Rig>> rigs;  // those Bare has read, by name, of the scene as it is
    };
    struct Listed {
        std::wstring dir;
        bool listed = true;
        bool there = true;  // it could be read
    };
    static std::vector<Listed> ReadList();
    static void WriteList(const std::vector<Listed> &list);
    bool Stand(bool anew = false) const;
    std::vector<std::wstring> Stack() const;
    sceneedit::Result Apart(sceneedit::Result result) const;
    bool TooMuch(const project::Animation &next) const;
    // Whether a mask lets anything through in a part of the picture it is over (sceneedit::Reaching).
    bool Reaches(const std::wstring &pixels, const std::array<double, 4> &part) const;
    // What places the layers of `m` without a stage: the sizes of their pictures and their rigs.
    scenedrag::Canvas Bare(const sceneedit::MomentRef &m) const;
    void Step(project::Moment next) const;
    void Take(const std::string &edits) const;
    void Take(const Library &library) const;
    bool Go(Library &library, std::vector<Kept> *from, std::vector<Kept> *to);
    std::wstring StepName() const;
    bool Set(Library &library, const sceneedit::Result &result, std::vector<std::wstring> *made, std::wstring *why,
             const std::vector<std::wstring> *stack = nullptr);
    void Put(Library &library, project::Moment next, const std::vector<std::wstring> &stack);

    const Stores &disk_;
    std::unique_ptr<Opened> open_;
    mutable uint64_t stamp_ = 0;
    bool restacked_ = false;
    // What settings.ini has under the project's id all the same: written back as it was.
    mutable std::optional<animelogon::ThemeOverrides> theirs_;
    mutable std::wstring written_;  // settings.ini as it was last read or written, without the project
};

}  // namespace app
