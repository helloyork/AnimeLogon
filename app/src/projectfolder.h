// A project: what an author works on, apart from the themes installed. It holds a whole theme as the
// author has it, and the scene its picture has become once it is animated; building it (projectbuild.h)
// makes a theme. The lock screen never reads one, and settings.ini never names one.
//
// It is a folder the author chooses, to back up, copy or put under version control; nothing in it says
// where it is, so a moved one, or a copy on another computer, opens as it was. A copy beside the first on
// one computer is another project (Projects::Open):
//   project.ini    what it is (Info). Written last when a project is made: a folder without one is none.
//   state          the project as it is now (Moment)
//   pixels\        the pictures, masks and rigs of its scene, each named by what it holds (NameOf)
//   wallpapers\, components\, files\
//                  what its theme names of those, laid out as the library has them: the picture or video
//                  it was made from, and copies of what it took from the library (Folder::Gather), so
//                  that the project stays whole whatever goes from there
//   picture.png    how it looked when it was last opened, built or closed, for the Editor's list of projects
//   lock           held while a window has the project open
//
// Every file is written beside itself as <name>.new, flushed to the disk and then renamed over the one
// it replaces, and what a state names is there before the state is: whenever the program or the machine
// stops, the last state written in full is the one read next. A state may be written on a thread of its
// own (WriteAside), the states in the order they were asked for. A state also starts with the hash of the
// rest of it, checked as it is read. Where another program holds a file -- a folder kept in step with a
// cloud -- the write is tried for half a second; one that fails leaves the old state, and says so.
//
// Nothing in the folder is written or deleted through a link: it may come from somebody else.
//
// Pixels are kept as they are in memory behind a small header, compressed with XPRESS, which Windows
// has (the Compression API): lossless, and quick to write, which matters because a mask is saved after
// each stroke of a brush. A 4K mask of soft strokes takes some 10 ms, where PNG takes four times that,
// and comes to a quarter of its size; a picture that hardly gets smaller is kept uncompressed.
#pragma once

#include <windows.h>

#include <array>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/scenedraft.h"

namespace app::project {

// project.ini's `format`. A project of a later one is left alone.
constexpr int kFormat = 1;
constexpr size_t kMaxStateBytes = 4 * 1024 * 1024;

// An area of a layer's picture that is being chosen, to be cut out of it: a mask over the picture, by the name of
// its pixels. Empty while there is none.
struct Chosen {
    std::wstring layer, pixels;
    bool operator==(const Chosen &o) const { return layer == o.layer && pixels == o.pixels; }
};
// The clicks an area was picked with last, which tell the next one what it does not mean: until the area is
// changed in another way. They are not written to the disk.
struct Clicks {
    struct Click {
        double x = 0, y = 0;  // 0 to 1 across and down the picture
        bool inside = true;
        bool operator==(const Click &o) const { return x == o.x && y == o.y && inside == o.inside; }
    };
    std::wstring on;      // the layer or the effect whose area it is
    bool chosen = false;  // it is the layer's Chosen one, not its mask
    std::wstring after;   // the area as they made it: once it is another, they are over
    std::vector<Click> clicks;
    bool operator==(const Clicks &o) const { return on == o.on && chosen == o.chosen && after == o.after && clicks == o.clicks; }
};

// How the mesh of a rig is made (rigedit.h Make), as the person set it: the scene has only what came of it, the rig's
// file. The masks lie over the picture of the layer the rig bends, as an effect's mask does.
struct MeshSetup {
    double detail = 1;   // how much closer together its points are than they are by themselves: kDetail
    double margin = 0;   // how far it reaches past what the picture shows, as a part of its longer side; 0 as by itself
    std::wstring finer;  // pixels of a mask: where its points lie closer still (rig::MeshOptions::finer); empty for none
    std::wstring still;  // pixels of a mask: what no bone that sways may move; empty for none
    // Locked, it is not made anew: the bones are bound to it again (rigedit::From::locked), and its vertices keep what
    // shapes do to them.
    bool locked = false;
    static constexpr double kLeastDetail = 0.5, kMostDetail = 3, kMostMargin = 0.1;
    bool Plain() const { return detail == 1 && margin == 0 && finer.empty() && still.empty() && !locked; }
    bool operator==(const MeshSetup &o) const {
        return detail == o.detail && margin == o.margin && finer == o.finer && still == o.still && locked == o.locked;
    }
};

// An eye framed on a layer's picture (the Editor's eyes, eyefinder.h): the box it was framed by, and its three lines --
// the top edge of the upper lashes, their bottom edge where they meet the eye, and the lower lid -- each running from
// the left corner through kPoints points of its own to the right corner, which all three share; and its iris, once it has
// been looked for. Places are parts of the picture's width and height, in whole hundred-thousandths (kUnit), which is what
// a state keeps of them.
struct Eye {
    struct Point {
        double x = 0, y = 0;
        bool operator==(const Point &o) const { return x == o.x && y == o.y; }
    };
    static constexpr int kPoints = 3;
    static constexpr double kUnit = 1e-5;
    std::array<double, 4> box{};  // left, top, right, bottom
    std::array<Point, 2> corners{};
    std::array<Point, kPoints> upper{}, lash{}, lower{};
    // An ellipse, which the lids cover part of: its middle, and the ends of its half axes to the right and down. Any two
    // places that are not in line with the middle make one: the middle + (side - middle) cos t + (under - middle) sin t.
    struct Iris {
        Point middle, side, under;
        bool operator==(const Iris &o) const { return middle == o.middle && side == o.side && under == o.under; }
    };
    std::optional<Iris> iris;
    bool operator==(const Eye &o) const {
        return box == o.box && corners == o.corners && upper == o.upper && lash == o.lash && lower == o.lower && iris == o.iris;
    }
};
// How the eyes of a layer close, as the person set it, and whether they look about (eyemaker.h).
struct EyeStyle {
    double closed = 0.85;    // where the closed line lies, from the lashes' bottom edge (0) to the lower lid (1)
    double thickness = 0.7;  // how thick the upper lashes are when closed, of what they are open
    double curve = 0;        // how much more the closed line hangs than from corner to corner, -1 to 1; below 0 it rises
    bool strands = true;     // what lies beside the eye goes on over the eyelid, strands of hair too; else its skin alone, smooth
    bool gaze = false;       // the iris is a layer of its own, which looks about
    double reach = 1;        // how far it goes, of what is usual
    static constexpr double kLeastReach = 0.2, kMostReach = 1.6;
    // Within what a person can set, in whole hundredths, which is what a state keeps of it.
    static bool Fits(const EyeStyle &s) {
        return s.closed >= 0 && s.closed <= 1.2 && s.thickness >= 0.2 && s.thickness <= 1.5 && s.curve >= -1 && s.curve <= 1 && s.reach >= kLeastReach && s.reach <= kMostReach;
    }
    bool operator==(const EyeStyle &o) const {
        return closed == o.closed && thickness == o.thickness && curve == o.curve && strands == o.strands && gaze == o.gaze && reach == o.reach;
    }
};
// A layer has at most its two eyes, left to right on the picture.
constexpr size_t kMostEyes = 2;

// The closing eyes made of a layer's picture (eyemaker.h), beside the scene, which has only what came of it: the layers
// they are, in a group attached to the layer, or shapes of the layer's own rig; and what they were made with.
struct EyeParts {
    std::wstring group, eye, skin, lashes;  // the layers; all empty for shapes of the layer's own rig
    std::wstring iris;                      // with style.gaze the iris's, between the eye and the skin; empty without
    std::wstring from;                      // what picture and lines they were made of (sceneedit::EyesOfNow): others now, they are old
    int count = 0;                          // how many eyes
    double width = 0, height = 0;           // the layer's box in the units the group's layers are placed in
    EyeStyle style;
    std::wstring repair;                    // pixels of what was painted on the skin (eyemaker::Repair), empty for nothing
    int repairX = 0, repairY = 0;           // and where on the picture they begin
    bool whole() const { return group.empty(); }
    bool operator==(const EyeParts &o) const {
        return group == o.group && eye == o.eye && skin == o.skin && lashes == o.lashes && iris == o.iris && from == o.from && count == o.count && width == o.width && height == o.height && style == o.style &&
               repair == o.repair && repairX == o.repairX && repairY == o.repairY;
    }
};

// How a chain of a layer's bones takes being moved (strand.h Nature), as the person set it, and what came of it: additive
// tracks of the turn of its bones (sceneedit::SetPhysics), which are all the scene has of it. Its numbers are kept in
// whole hundredths, the direction in whole degrees.
struct BonePhysics {
    double stiffness = 0.15, air = 0.5, gravity = 1, inertia = 1, wind = 0;
    std::vector<std::wstring> tracks;  // the ids of those made, one a bone
    // What the tracks were worked out from and what was made of it, each in a word: they say whether either is another now.
    std::wstring from, made;
    bool old = false;  // what it was worked out from has changed since, and the tracks have not followed
    // Of what carries the chain, "<holder> <property>" each: what moves by time and does not come round with the main
    // timeline; and what is not counted, because no time says where it is.
    std::vector<std::pair<std::wstring, std::wstring>> loose, left;
    static bool Fits(const BonePhysics &p) {
        return p.stiffness >= 0 && p.stiffness <= 1 && p.air >= 0 && p.air <= 1 && p.gravity >= 0 && p.gravity <= 2 && p.inertia >= 0 && p.inertia <= 2 && p.wind >= 0 &&
               p.wind <= 1;
    }
    bool operator==(const BonePhysics &o) const {
        return stiffness == o.stiffness && air == o.air && gravity == o.gravity && inertia == o.inertia && wind == o.wind && tracks == o.tracks &&
               from == o.from && made == o.made && old == o.old && loose == o.loose && left == o.left;
    }
};

// The scene a project's picture has become. The names the person gave its layers are beside it, as the
// scene format has only ids; they stay in the project.
struct Animation {
    animelogon::scenedraft::State scene;
    std::map<std::wstring, std::wstring> names;  // the id of a layer, a clip, an additive track ... -> what the person calls it
    Chosen chosen;
    Clicks clicks;
    std::map<std::wstring, MeshSetup> meshes;  // a rig's id among the scene's assets -> how its mesh is made; none as by itself
    std::map<std::wstring, std::vector<Eye>> eyes;  // a layer's id -> its eyes; none for a layer without
    std::map<std::wstring, EyeParts> lids;          // a layer's id -> what closes them, once made
    std::set<std::wstring> muted;                   // the ids of additive tracks that are there and add nothing (sceneedit::Drawn)
    std::map<std::wstring, BonePhysics> physics;    // the bone a chain begins at, "<layer>/<bone>" -> its physics
    bool operator==(const Animation &o) const {
        return scene == o.scene && names == o.names && chosen == o.chosen && clicks == o.clicks && meshes == o.meshes && eyes == o.eyes && lids == o.lids &&
               muted == o.muted && physics == o.physics;
    }
};
using AnimationRef = std::shared_ptr<const Animation>;
// The scene alone, for whoever draws it: the same object, kept alive by either.
inline animelogon::scenedraft::StateRef SceneOf(const AnimationRef &a) {
    return a ? animelogon::scenedraft::StateRef(a, &a->scene) : nullptr;
}

// A project at one moment: what one step of undo holds. Moments share what did not change between them.
struct Moment {
    // The theme the project began with, as theme.xml has an installed one (theme.h), and the author's
    // changes to it, as settings.ini has a person's to an installed theme: each line of
    // `theme.<id>.<rest>` as its <rest>. So whatever a theme's page can change, a project holds.
    std::shared_ptr<const std::string> theme, edits;
    // Shown in place of the theme's picture; null until it is animated.
    AnimationRef animation;
    bool operator==(const Moment &o) const {
        return *theme == *o.theme && *edits == *o.edits && (animation == o.animation || (animation && o.animation && *animation == *o.animation));
    }
};
std::shared_ptr<const std::string> Text(std::string text);

// As `state` holds it, and back; false for anything Serialize did not write.
std::string Serialize(const Moment &moment);
bool Parse(std::string_view text, Moment *out);

// What project.ini says.
struct Info {
    // 16 lowercase hex digits. While the project is open it is also the id its theme has in the window,
    // where no installed theme has it: Projects::Open gives a folder that has one's another.
    std::wstring id;
    std::wstring name;              // and the name of the theme built from it
    // The theme it was last built as, in this computer's library, or empty; and earlier ones that could not be removed
    // yet. As the folder says, which may come from somebody else: only to be shown. What changes or removes one asks
    // builtthemes.h as well.
    std::wstring built;
    std::vector<std::wstring> old;
    // The Steam Workshop item a project was published as, and that project's id. A copy that became a
    // project of its own still has the first one's here, until it is published itself. As the folder says, again: what
    // is published over is asked of workshop_publish::ItemOfProject.
    std::wstring item, itemOf;
    bool OwnItem() const { return !item.empty() && itemOf == id; }
    bool operator==(const Info &o) const {
        return id == o.id && name == o.name && built == o.built && old == o.old && item == o.item && itemOf == o.itemOf;
    }
};
// A project's name as a theme takes one: a line of at most theme::kMaxLabel characters, without control characters and those
// that turn the direction of what is written after them. Empty when nothing is left.
std::wstring CleanName(std::wstring_view text);
std::string SerializeInfo(const Info &info);
bool ParseInfo(std::string_view text, Info *out);
// What the folder says it is, without opening it; false when it is no project this program reads.
bool ReadInfo(const std::wstring &dir, Info *out);

// What pixels are named by: the SHA-256 of their format (0 colour, 1 mask, 2 a rig's file), width and height, each four
// bytes, little-endian, and their bytes. Empty when they are not Valid.
std::wstring NameOf(const animelogon::scenedraft::Pixels &pixels);
// Pixels as a file of pixels\, and back (checked against `name`).
std::vector<uint8_t> Pack(const animelogon::scenedraft::Pixels &pixels);
bool Unpack(const std::vector<uint8_t> &file, const std::wstring &name, animelogon::scenedraft::Pixels *out);

// The ids a moment's theme names of what a library keeps: wallpapers and components (16 hex digits) and
// files (64), wherever in it they are.
std::set<std::wstring> Named(const Moment &moment);

// A project opened by this program. The first to open it may write it; the lock goes with the program,
// however it ends.
class Folder {
public:
    // Null when `dir` is no project this program reads. One another program has open is not writable().
    // Nor is one with a link -- a symbolic link or a junction -- among what this program has in it: `link` (optional)
    // receives its path in the folder, and is empty for every other reason. The folder itself may be one, or be under one.
    static std::unique_ptr<Folder> Open(const std::wstring &dir, std::wstring *link = nullptr);
    // The same without looking for links, to read what is already open here (projectbuild::Take).
    static std::unique_ptr<Folder> OpenAsItIs(const std::wstring &dir, std::wstring *link = nullptr);
    // An empty folder for a new project: it is one once its state, then its Info have been written. `dir`
    // is made, and must be empty or not be there. Null when it cannot be.
    static std::unique_ptr<Folder> New(const std::wstring &dir);
    // Takes away what was written of a project that did not come about, and the folder if that leaves
    // nothing in it: anything the person put there meanwhile stays.
    static void Discard(std::unique_ptr<Folder> folder);
    ~Folder();
    Folder(const Folder &) = delete;
    Folder &operator=(const Folder &) = delete;

    const std::wstring &dir() const { return dir_; }
    const Info &info() const { return info_; }
    bool writable() const { return writable_; }
    const Moment &state() const;  // as it was last written
    // Each writes unless the file says just that; false when it could not, and the file is as it was.
    bool Change(const Info &info);
    bool Write(const Moment &moment);
    // Write, on a thread of its own, after whatever was asked to be written before it; one asked for while another
    // waits to be written takes its place. `failed` is called, on that thread, when it could not be written. Write,
    // state(), Tidy and the folder's end wait for what is being written first: the last asked for is the last
    // written, and whatever the state names was written before it was asked for.
    void WriteAside(const Moment &moment, std::function<void()> failed);

    // How the project looks, as a PNG: picture.png.
    bool WritePicture(const std::vector<uint8_t> &png);
    // For what a new project is made from: a folder in this one that an import is staged in (staging::Media), made here;
    // empty when it cannot be. TakeStaged keeps the wallpaper staged there under `id`.
    std::wstring Staging() const;
    bool TakeStaged(const std::wstring &id);

    // Keeps pixels, unless the project has them already: their name, or empty when they could not be written. From any thread.
    std::wstring Put(const animelogon::scenedraft::Pixels &pixels);
    // The pixels of a name, or null: shared with whoever else here has them. From any thread.
    animelogon::scenedraft::PixelsRef Get(const std::wstring &name) const;
    bool SizeOf(const std::wstring &name, int *width, int *height) const;
    // What the pixels of a name take while they are edited (scenedraft::VideoBytes); 0 when there are none.
    uint64_t VideoBytes(const std::wstring &name) const;

    // Copies from `library` (library::Dir()) whatever the moment's theme names that the library has and
    // the project does not. False when something could not be copied.
    bool Gather(const Moment &moment, const std::wstring &library);

    // Removes what `state` does not name: pixels, and what Gather copied. For when no step of undo can
    // bring it back any more. Nothing while anyone else has the project open.
    void Tidy();

private:
    Folder() = default;
    bool Take(const std::wstring &dir);  // the lock
    std::wstring PixelsPath(const std::wstring &name) const { return dir_ + L"\\pixels\\" + name; }
    // What the header of the pixels of a name says: their format (as NameOf numbers it), width and height. What a
    // file of that name holds never changes, so each is read from the disk once.
    bool HeadFor(const std::wstring &name, uint32_t *format, int *width, int *height) const;
    bool WriteNow(const Moment &moment);
    // Waits until no state is being written aside, nor waits to be.
    void Settle() const;
    struct Aside;
    void Writing();  // the thread's
    std::unique_ptr<Aside> aside_;  // once a state is written aside

    std::wstring dir_;
    HANDLE lock_ = INVALID_HANDLE_VALUE;
    bool writable_ = false;
    bool linked_ = false;  // Take found the lock to be a link
    bool infoWritten_ = false, stateWritten_ = false;  // the files are there, and say info_ and state_
    Info info_;
    Moment state_;
    std::set<std::wstring> gathered_;  // ids looked for in the library already
    mutable std::mutex mutex_;         // what follows
    std::set<std::wstring> putting_;   // the names Put is writing now
    std::condition_variable put_;      // one of them is done
    mutable std::map<std::wstring, std::weak_ptr<const animelogon::scenedraft::Pixels>> loaded_;
    mutable std::map<std::wstring, std::array<uint32_t, 3>> heads_;  // HeadFor's, by name
};

}  // namespace app::project
