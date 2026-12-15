// Every way a project's scene is edited (projectfolder.h), each a function from one moment of it to the next, or a
// reason it is refused: a sentence for the person, in the window's language. What comes out has been read
// back by the reader the importer uses (scenegraph::Parse), so no project ever holds a scene that could not
// be built, and the moment that went in is left as it was.
//
// Layers are what the person sees of the scene's nodes: pictures, fills, particles and groups. Everything
// is named by its id, which it keeps: "layer-2", "group-1", "bend-1", "mask-3". A picture, a mask or a rig that
// nothing has any more goes with whatever had it last. A layer's bones go wherever the layer goes; a copy of it
// is bent by the same rig.
#pragma once

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/scenedraft.h"

#include "json.h"
#include "projectfolder.h"
#include "rigedit.h"
#include "scenedrag.h"

namespace app::sceneedit {

using Moment = project::Animation;
using MomentRef = project::AnimationRef;

struct Result {
    MomentRef moment;                // null when refused
    std::wstring why;                // why, then
    std::vector<std::wstring> made;  // the ids of what the edit made, for the page to select
    explicit operator bool() const { return moment != nullptr; }
};

// Where a layer goes: in a group, or at the top level when `parent` is empty; `at` counts the layers
// there from the bottom, and -1 is over all of them.
struct Place {
    std::wstring parent;
    int at = -1;
};
// Values by name; one without a value goes back to what it is unwritten.
using Values = std::vector<std::pair<std::wstring, std::optional<std::wstring>>>;
// A motion as the format has it: its element ("keys", "wave", "wander", "drive"), its attributes, and the
// attributes of each <key>.
struct Motion {
    std::wstring kind;
    std::vector<std::pair<std::wstring, std::wstring>> attributes;
    std::vector<std::vector<std::pair<std::wstring, std::wstring>>> keys;
};

// A scene that shows one picture just as the picture wallpaper shows it: a stage of its shape, 1080 points
// on the shorter side as the sizes of effects and particles are meant for, and one layer that fills it.
Result FromPicture(const std::wstring &name, const std::wstring &pixels, int width, int height);

// A layer cut out of the picture, over it: where `mask` has it, or `picture`, as large as the whole one, by
// itself. `id` is the id it gets unless the scene cannot use it.
struct Cut {
    std::wstring id, name, mask, picture;
};
Result FromPicture(const std::wstring &name, const std::wstring &pixels, int width, int height, const std::vector<Cut> &cuts);

// A layer of a picture that came with layers of its own (psdproject.h): a picture, or a group of more.
// Places are in pixels of the `width` x `height` picture the scene is made for.
struct Brought {
    std::wstring name;  // what the person called it; one too long is cut, one empty takes a name of its kind
    bool group = false;
    std::wstring pixels;  // a picture's: the name of its pixels
    double x = 0, y = 0, width = 0, height = 0;  // a picture's
    double opacity = 1;
    std::wstring blend;  // "multiply", "screen", "add", or empty for normal
    bool hidden = false;
    std::vector<Brought> children;  // a group's, from the bottom up
};
// A scene of that shape, as FromPicture makes one, with `background` filling it and the layers over it.
Result FromLayers(const std::wstring &name, const std::wstring &background, int width, int height, const std::vector<Brought> &layers);

// A whole scene that came as a document (examples.h): `document` as a package has it, its pictures and masks in
// `pixels` by their ids. It gets the name `name` and no author, being the person's from now on; what `called` says for
// the id of a layer or an effect is what it is called, unless that is empty.
Result FromDocument(const std::string &document, const std::wstring &name, std::map<std::wstring, std::wstring> pixels,
                    const std::function<std::wstring(const std::wstring &id)> &called);

// The layers that are in no group, from the bottom up; the first is the background. Each has the name the
// page shows.
struct Top {
    std::wstring id, name;
    bool hidden = false;
    bool operator==(const Top &o) const { return id == o.id && name == o.name && hidden == o.hidden; }
};
std::vector<Top> Tops(const Moment &m);
// Another id for each of those that has one of `taken`.
Result GiveIds(const Moment &m, const std::set<std::wstring> &taken);

// Layers. `pixels` is the name of pixels the project has (project::Folder::Put).
Result AddPicture(const Moment &m, const std::wstring &pixels, const Place &place);
Result AddFill(const Moment &m, const std::wstring &color, const Place &place);
Result AddGroup(const Moment &m, const Place &place);
Result AddParticles(const Moment &m, const std::wstring &preset, const Place &place);
// What was attached to one that goes stays where it is with everything at rest, attached to nothing; and so wherever
// else a layer, its rig or a bone of it goes.
Result Remove(const Moment &m, const std::vector<std::wstring> &ids, const scenedrag::Canvas &canvas = {});
Result Duplicate(const Moment &m, const std::wstring &id);  // over the one it copies
// Moves layers, kept in the order they are drawn in, so that they come just over what is under `at` now. Into a
// group or out of one they stay where they are on the picture, and so does everything else; it is refused where
// they could not.
Result Move(const Moment &m, const std::vector<std::wstring> &ids, const Place &place, const scenedrag::Canvas &canvas = {});
// Layers of one parent put into a new group where the topmost was; and a group's layers put back in its
// place. Both leave the picture as it was, and are refused where they could not.
Result Group(const Moment &m, const std::vector<std::wstring> &ids);
Result Ungroup(const Moment &m, const std::wstring &id);
// Another place or size typed in leaves what is in a group with the layer where it is, as a drag does. Attached to a
// layer or a bone (`attach`), to another or to none, a layer stays where it is with everything at rest.
Result Set(const Moment &m, const std::wstring &id, const Values &values, const scenedrag::Canvas &canvas = {});
// A layer's, an effect's, a clip's or an additive track's name, a chain of bones' ("<rig>/<chain>"), or with no `id` the scene's. An empty one takes a name away again.
Result Rename(const Moment &m, const std::wstring &id, const std::wstring &name);

// Effects, by their own ids. `at` counts them in the order they are applied; -1 is after the others. `as` is
// what its id begins with, its type when empty: what it was added as is known by that for good.
Result AddEffect(const Moment &m, const std::wstring &id, const std::wstring &type, int at, const Values &values, const std::wstring &as = L"");
Result RemoveEffect(const Moment &m, const std::wstring &effect);  // and what moves its parameters
Result MoveEffect(const Moment &m, const std::wstring &effect, int at);
Result SetEffect(const Moment &m, const std::wstring &effect, const Values &values);

// Motions of a layer, of a bone ("<layer>/<bone>"), or with no `id` of the camera, by their place among them.
Result AddMotion(const Moment &m, const std::wstring &id, const Motion &motion);
Result SetMotion(const Moment &m, const std::wstring &id, int at, const Motion &motion);
Result RemoveMotion(const Moment &m, const std::wstring &id, int at);

// --- Keyframes ---
// A track is one <keys>: of a layer, of a bone ("<layer>/<bone>") or with no `on` of the camera, moving `property`
// ("x", "<effect>.<parameter>", "sway.strength", "<track>.weight"). Without `add` it is the one that sets the
// property; with it, the additive track of that id, which adds to what sets it.
struct Track {
    std::wstring on, property, add;
};
// A key is found by where it is on its track: its time in seconds, or along an input the input's value. Keys of a
// track are never nearer to one another than kKeyApart, and a key is found within that of where it is asked for.
constexpr double kKeyApart = 0.001;
struct KeyAt {
    double at = 0;
    std::optional<std::wstring> value;  // a literal or $setting; none leaves the value of a key there is
    // How the curve runs on from it: an ease, and with "bezier" its control points as `bezier` or as `handles`
    // (scenegraph::Key). All empty: as it was; or for a new key as the key before it (after it, if first), and where
    // that one's stretch has handles, the stretch is cut in two there, so that the curve keeps its shape.
    std::wstring ease, bezier, handles;
};
// Keys of one track, by where they are.
struct Keys {
    Track track;
    std::vector<double> at;
};

// One key set: added where there is none, else changed. A track that sets the property is made for it if there is
// none (one that is driven is refused); a key's time is within what the track follows.
Result SetKey(const Moment &m, const Track &track, const KeyAt &key);
// Keys taken away. A track without keys goes, and an additive one's weight with it.
Result RemoveKeys(const Moment &m, const Track &track, const std::vector<double> &at);
// Keys of several tracks moved together, as one drag moves them, reckoned from `before`, the scene when the gesture
// began: their times scaled by `scale` about `pivot`, then shifted by `by`; their values, those that are numbers,
// shifted by `value`. What would take a key past the ends of what its track follows, or two of them nearer than
// kKeyApart, is held back as a wall holds a drag; a key moved onto one that is not moved takes its place.
struct Shift {
    double by = 0, scale = 1, pivot = 0, value = 0;
};
Result MoveKeys(const Moment &m, const Moment &before, const std::vector<Keys> &keys, const Shift &shift);
// How the curve runs from each of the keys to the next: "linear", "smooth", "in", "out", "step", "auto", or "bezier"
// with `bezier` or `handles` its four numbers.
Result EaseKeys(const Moment &m, const std::vector<Keys> &keys, const std::wstring &ease, const std::wstring &bezier,
                const std::wstring &handles = {});

// What a track follows: a clip, or with an empty `clip` the scene's main timeline. With `fit` its keys are spread
// over that as they were over what it followed (from start to end, or an input's lowest to highest); without, they stay
// where they are, and it is refused where one would be past its end.
Result PutInClip(const Moment &m, const Track &track, const std::wstring &clip, bool fit);
// A track that adds to a property, times `weight` (a number from 0 to 1 or a $setting; empty for 1), with `keys` or
// one that adds nothing, on the main timeline or in `clip`, called `name` where that is given. Its id is in `made`.
Result AddTrack(const Moment &m, const Track &on, const std::wstring &weight, const std::vector<KeyAt> &keys, const std::wstring &clip = L"",
                const std::wstring &name = L"");
// Additive tracks, by their ids, that are there and add nothing, or add again. The scene format has no word for it: the
// project keeps it (project::Animation::muted), and the theme built is without them.
Result MuteTracks(const Moment &m, const std::vector<std::wstring> &tracks, bool muted);
// The scene as it is drawn: with nothing of the muted tracks; and of what an additive track in `solo` moves, that track
// alone over the value as written - nothing else that moves it, and for the rotation of a bone no sway of its layer. The
// scene itself, the same object, where that is no other.
animelogon::scenedraft::StateRef Drawn(const MomentRef &m, const std::set<std::wstring> &solo);
// A track's own values: "weight" of an additive one, "smoothing" of one along the sound.
Result SetTrack(const Moment &m, const Track &track, const Values &values);
Result RemoveTrack(const Moment &m, const Track &track);

// Clips: a run of time several tracks share ("length", "repeat", "delay", "gap", "seed") or an input they follow
// ("by", "smoothing"). One added has an id of its own, in `made`; set to follow an input it no longer has a length,
// and the other way round. Taken away, its tracks go back to the main timeline. `fit` as PutInClip's.
Result AddClip(const Moment &m, const Values &values);
Result SetClip(const Moment &m, const std::wstring &clip, const Values &values, bool fit);
Result RemoveClip(const Moment &m, const std::wstring &clip, bool fit);
// The main timeline's length in seconds; `fit` as PutInClip's, for the tracks that follow it.
Result SetLength(const Moment &m, double length, bool fit);
// The moment of the scene, in seconds, its still picture and thumbnail are taken at: 0 to an hour.
Result SetStill(const Moment &m, double still);

// Everything that moves a property without keys made keys, in one step. Waves and wanders become keys with handles that
// come round smoothly, as few as stay within kBakedPart of how far they move it. A drive, where there are none, becomes
// keys along its input, the lowest of its range at its `from` and the highest at its `to`.
//
// `property` "sway" of the bone a chain begins at is its sway: keys of the rotation of every bone it turns, as few as keep
// every point of the layer's mesh within kBakedWithin points of the scene of where the sway has it (`canvas` has the rig).
//
// Refused for what is another at every moment for other reasons than the time: a sway whose own numbers are moved, and
// whatever takes a setting's value.
struct Baking {
    // Into an additive track, or keys that set the property, which is refused where something does. Not given, what
    // waves and wanders come to sets the property where nothing else does, and a sway is added.
    std::optional<bool> add;
    // In a clip as long as what is baked takes to come round, which then is as it was; else on the main timeline, into
    // which its period is made to fit a whole number of times. A wander never comes round: it is always on the main
    // timeline, and fades at the end into how it began.
    bool clip = false;
    std::wstring name;  // of the additive tracks, and of the clip
};
constexpr double kBakedPart = 0.005, kBakedWithin = 0.25;
Result Bake(const Moment &m, const std::wstring &on, const std::wstring &property, const Baking &how = {}, const scenedrag::Canvas &canvas = {});

// --- Bone physics ---
// How a chain of bones, "<layer>/<the bone it begins at>", takes being moved, worked out as physics (strand.h) over the
// main timeline and kept as keys: an additive track of the rotation of each of its bones, called `name` at first, which is
// all the scene has of it. The project keeps the rest (project::Animation::physics). So the lock screen plays keys, and
// the end of the timeline goes on into its start.
//
// What carries the chain moves it: the bones it hangs from, posed by keys and swaying, the layer, the groups that is in,
// and what any of them is attached to; and the chain's own keys, which it is a moment late to follow. Its own sway stays
// as it is, over this. Not the camera, nor what chance, the sound or data move. What goes by time but does not come round
// with the main timeline is taken as it is in the first run of it, and goes over at the seam into how it began.
//
// `values`: "stiffness", "air", "gravity", "inertia" and "wind" (project::BonePhysics), those not given staying as
// they are; the tracks are made in the same step, in place of those made before and of no others, which keep their names,
// their weights and whatever moves those. With none they are made anew as they are set, changed by hand or not.
Result SetPhysics(const Moment &m, const std::wstring &bone, const Values &values, const std::wstring &name, const scenedrag::Canvas &canvas);
// The numbers of a chain's physics set by their names, one without a value as it is by itself: refused, with `why`, for a
// name it does not have, what is no number, and one out of its range. Nothing else says which names there are.
Result PhysicsValues(const Values &values, project::BonePhysics *of);
// Takes it away with the tracks made of it; or with `keep` leaves those as tracks like any others.
Result RemovePhysics(const Moment &m, const std::wstring &bone, bool keep);
// The scene an edit came to, with the tracks of every chain made anew where what they were worked out from is another now.
// Not those the person has changed by hand, nor where they would be too many keys: they are marked as old instead. The
// same object where nothing is to do, and without a canvas that has the rigs.
MomentRef PhysicsKept(const MomentRef &m, const scenedrag::Canvas &canvas);

// --- Loops that come round smoothly ---
// What goes round - the main timeline, a clip or a track's own run that loops - comes to its end as it began when the
// last key of a track is at the end and has the first one's value. Where its first key is at the start as well, the
// curve may go through the end at the slope it has there, as an automatic ease does at any other key: an ease="auto"
// is flat at the ends of its keys (scenegraph.cpp Slope), so the stretches before the end and after the start are then
// written with the `handles` that make it so.
//
// `m` with those stretches written "auto" again, so that edits find every automatic ease as one; `m` itself where
// there is none.
MomentRef LoopsOpened(const MomentRef &m);
// The scene an edit came to, its tracks that changed kept round as they were: the last key follows the first, or the
// first the last where that is the one that was set; a key at the end that was moved away is there again, but not one
// deleted alone, which leaves the track open. A track that had one key or none, and has more now, gets its last key
// unless it was given one. Then what goes through the end is made so (above). `now` is the scene before the edit, as
// which tracks it did not change are left, and `from` the one the edit reckoned its keys from: `now`, or the scene
// before the gesture where it moves them (MoveKeys). The scene as it is where the keys would be too many.
MomentRef LoopsKept(const MomentRef &edited, const MomentRef &now, const MomentRef &from);

// How a bone, "<layer>/<bone>", is held: "rotation" ...; and how it sways: "sway.strength" ... A value for "sway"
// itself makes it sway; without one it no longer does, and what moves the sway goes with it.
Result SetBone(const Moment &m, const std::wstring &id, const Values &values);
// Puts what became of a layer's bones into the scene: `rig` is the name of made.rig's file among the pixels.
Result Bend(const Moment &m, const std::wstring &layer, const std::wstring &rig, const rigedit::Made &made, const scenedrag::Canvas &canvas = {});
// How the mesh of the rig that bends a layer is made: "detail" and "margin" (project::MeshSetup), a value without one going
// back to how it is by itself. Refused for a layer without bones. What it makes is made when the rig is made again
// (Host::CheckRigs).
Result SetMesh(const Moment &m, const std::wstring &layer, const Values &values);
// How the mesh of a layer's rig is made; as by itself for one without a rig.
project::MeshSetup MeshOf(const Moment &m, const std::wstring &layer);

// The eyes framed on a layer's picture (project::Eye), in place of those it had; none takes them away. Refused for a
// layer that shows no picture, and for more than a pair. They are kept on the picture and to what a state keeps.
Result SetEyes(const Moment &m, const std::wstring &layer, std::vector<project::Eye> eyes);
std::vector<project::Eye> EyesOf(const Moment &m, const std::wstring &layer);
// What the eyes of a layer are made of now, in a word: its picture and the lines, and with `gaze` the irises. EyeParts::from
// says what it was when they were made.
std::wstring EyesOfNow(const Moment &m, const std::wstring &layer, bool gaze);

// The closing eyes of a layer (project::EyeParts): what eyemaker.h made of them, kept by these names among the project's
// pixels. The first time they come as a group just over the layer and attached to its mesh, its layers the eye, the skin
// and the lashes, with a clip in which they blink; made again, only the pictures and the rigs are others, and whatever the
// person did to the layers, their tracks and the clip stays. Going over to shapes of the layer's own rig (`whole`, which
// Bend has put into it by then) or back, the tracks go along. `was` is the scene before all this.
//
// Where they look about (EyeStyle::gaze) the iris is a layer between the eye and the skin, and two clips move its gaze;
// made without, it goes again with the clips nothing else is in.
struct EyesMade {
    std::wstring layer;
    bool whole = false;
    std::wstring eye, skin, lashes, skinRig, lashesRig, iris, irisRig;
    std::array<double, 4> part{};      // where on the layer's picture they lie: left, top, right, bottom
    std::vector<std::wstring> shapes;  // the rigs' shapes, one for each eye
    std::wstring finer;                // a mask for the mesh of the layer's own rig (project::MeshSetup::finer), or empty
    std::vector<project::Eye::Iris> irises;  // one for each eye, which an eye without its own has from now on; or none
    project::EyeStyle style;
    std::wstring repair;
    int repairX = 0, repairY = 0;
};
Result PutEyes(const Moment &m, const Moment &was, const EyesMade &made, const scenedrag::Canvas &canvas);
// `ids` with the closing eyes of each layer in them, which go where it goes, where they are beside it.
std::vector<std::wstring> WithEyes(const Moment &m, const std::vector<std::wstring> &ids);
// The closing eyes follow the layer they are made of in what attaching them does not do: they are hidden and seen through
// as it is once that changes, and the effects that push or colour the layer where the eyes are work on them too. `reaches`
// says whether a mask, by the name of its pixels, lets anything through there: [left, top, right, bottom] of the picture.
using Reaching = std::function<bool(const std::wstring &pixels, const std::array<double, 4> &part)>;
Result FollowEyes(const Moment &m, const Moment &was, const Reaching &reaches);

// An eye as the page has it, and back: {box: [left, top, right, bottom], corners: [[x, y], [x, y]], upper, lash and
// lower: Eye::kPoints of [x, y] each}, and where it has one iris: [middle, side, under]. EyesFrom is false for anything
// else, or for more than a pair.
void WriteEye(json::Writer &w, const project::Eye &eye);
bool EyesFrom(const json::Value &v, std::vector<project::Eye> *out);

// A new mask over a layer or an effect, or where particles are born ("<layer>#emit", AreaId), in place of the one it had. `area` is the ready-made shape it was
// made with (AreaOf), which it is known by until it is painted on.
Result AddMask(const Moment &m, const std::wstring &id, const std::wstring &pixels, const std::wstring &area = L"");
// A mask in one of the ready-made shapes: "whole", "lower", "upper", "left", "right" or "middle", or not valid for
// any other word. The four at a side begin at `edge`, in percent of the way across or down the picture, and
// are full a fifth of the picture farther; nothing of them is beyond it.
constexpr int kAreaEdge = 50;
animelogon::scenedraft::Pixels AreaOf(const std::wstring &area, int width, int height, int edge = kAreaEdge);
// The area of a layer or an effect: its mask; with `on` "<layer>#emit", the mask a particles layer's particles are
// born on (its emit-mask, which makes it emit="mask"); with `chosen`, what is being chosen of a layer to be cut out
// of it (project::Chosen); or with `mesh`, "finer" or "still", one of the masks the mesh of the rig that bends a layer
// is made with (project::MeshSetup).
struct AreaId {
    std::wstring on;
    bool chosen = false;
    std::wstring mesh;
    bool operator==(const AreaId &o) const { return on == o.on && chosen == o.chosen && mesh == o.mesh; }
};
// The name of its pixels, and of the mask among the scene's; empty without one. `shared`: something else has the
// same mask.
std::wstring AreaPixels(const Moment &m, const AreaId &id, std::wstring *mask = nullptr, bool *shared = nullptr);
// The picture an area lies over, by the name of its pixels, and the layer that shows it; no pixels for a layer that
// is no picture. False when there is no such layer or effect.
bool PictureUnder(const Moment &m, const AreaId &id, std::wstring *layer, std::wstring *pixels);
// Other pixels for an area, of which `clicks` say how it was picked. What had no mask gets one, and one shared with
// something else becomes its own. With empty pixels the area is none again.
Result SetArea(const Moment &m, const AreaId &id, const std::wstring &pixels, const project::Clicks &clicks = {});

// Part of a layer's picture made a layer of its own, just over it and lying where it lay. `front` is the part's
// pixels, from `part` of the picture, which is `width` by `height`; the part may reach past its sides. `behind` is the
// picture without it, or empty to leave that as it is. What was chosen is cut out with that, and no longer chosen.
struct CutPart {
    std::wstring layer, front, behind;
    RECT part{};
    int width = 0, height = 0;
};
Result CutOut(const Moment &m, const CutPart &cut, const scenedrag::Canvas &canvas);

// A picture made small enough for particles to wear: its longer side at most 256 pixels.
animelogon::scenedraft::Pixels Worn(const animelogon::scenedraft::Pixels &picture);
// The picture a layer of particles wears; with `add`, one more beside those it wears (at most
// scenegraph::kMaxParticleSources). A picture the scene has already is not taken in twice.
Result Wear(const Moment &m, const std::wstring &id, const std::wstring &pixels, bool add = false);
// A curve over the particles' lives for "size", "opacity" or "color" (an <over-life>): the attributes of each of its
// keys, in their order; none takes the curve away. It takes the place of the property's -end attribute.
Result SetLife(const Moment &m, const std::wstring &id, const std::wstring &property,
               const std::vector<std::vector<std::pair<std::wstring, std::wstring>>> &keys);

// What whoever uses the theme can set (scenegraph::Setting): a number within a range, a colour, a switch or a
// choice, its words in the settings app's other languages (a <tr> each), the group it is in, and the setting it is
// shown under. A setting is kept while nothing takes its value, as the settings to come are made before what
// takes them; the theme built has only those something takes (Built).
struct SettingOption {
    std::wstring value, label;
    std::map<std::wstring, std::wstring> words;  // the label by language
};
struct Setting {
    std::wstring id;    // empty for a new one, which gets an id no setting of this project had before
    std::wstring kind;  // "number", "color", "toggle" or "choice"; an existing one's own, or empty for it
    // What is not given stays as it is; a new one needs a label, a default, a number its range and a choice its options.
    std::optional<std::wstring> label, fallback;
    std::optional<double> min, max, step;
    std::optional<std::map<std::wstring, std::wstring>> words;  // the label by language; a language left out has none
    std::optional<std::vector<SettingOption>> options;
    // Shown in the settings app only while this holds: "$id" (a switch on), "!$id" (off), "$id=value" (an option
    // chosen); empty for always.
    std::optional<std::wstring> when;
    std::wstring group;  // a new one's group, by its label; empty for none
    // The property that takes its value: an attribute of a layer, a bone, or a parameter of an effect. Empty to
    // leave what takes it as it is.
    std::wstring on, name;
};
Result PutSetting(const Moment &m, const Setting &setting);
// Takes a setting away: wherever its value stood, its default stands; a layer or an effect shown only while it
// said so is shown, or hidden, as at its default; a setting shown only under it is always shown.
Result RemoveSetting(const Moment &m, const std::wstring &id);
// Where a setting is in the list the settings app shows: in the group of that label, or out of any for an empty
// one, `at` counting the settings there (-1 after the last). Those in no group come before every group.
Result MoveSetting(const Moment &m, const std::wstring &id, const std::wstring &group, int at);
// A group: a new one, named `to`, after the others for an empty `label`; else that one renamed, with its words by
// language when `words` is given. Two groups do not have one name.
Result PutSettingGroup(const Moment &m, const std::wstring &label, const std::wstring &to,
                       const std::optional<std::map<std::wstring, std::wstring>> &words);
// Takes a group away; the settings in it go after those in none.
Result RemoveSettingGroup(const Moment &m, const std::wstring &label);
Result MoveSettingGroup(const Moment &m, const std::wstring &label, int at);
// Another place takes a setting's value: the property `name` of `on` (a layer, an effect or "<layer>/<bone>"), or,
// without `name`, `on` is shown only while the setting has the value `show`: "on" or "off" for a switch, one of
// its options' for a choice.
Result PlaceSetting(const Moment &m, const std::wstring &id, const std::wstring &on, const std::wstring &name, const std::wstring &show);
// That place no longer takes it: it has the value it came to at the default, or is shown as it was then. With
// `drop`, a setting left without a place goes too.
Result UnplaceSetting(const Moment &m, const std::wstring &id, const std::wstring &on, const std::wstring &name, bool drop);

// The scene as it is built: without what is hidden, and the pictures and settings only that used. What is left
// is drawn just as it was. One that draws nothing stands where a hidden layer made room in a group, or counted
// among the layers that chance is drawn by, or was the background, which the next one does not become.
animelogon::scenedraft::State Built(const Moment &m, const animelogon::scenegraph::OwnSize &own);
// Other pixels for a picture or a mask, wherever it is used. A rig is none of them, and is refused. With the `size` of the
// picture, what is attached to a layer that shows it goes on covering the same part of that layer.
Result Replace(const Moment &m, const std::wstring &asset, const std::wstring &pixels, const scenedrag::Canvas &canvas = {}, animelogon::scenegraph::Size size = {});
// Takes a mask off everything it is over, a picture with the layers that show it, or a rig with the bones of the
// layers it bends, which stay.
Result RemoveAsset(const Moment &m, const std::wstring &asset, const scenedrag::Canvas &canvas = {});

// Moves, sizes or turns layers by the pointer (scenedrag.h). The drag is reckoned from `before`, the scene as
// it was when the pointer was pressed, and what it comes to set in `m`.
Result Drag(const Moment &m, const Moment &before, const scenedrag::Canvas &canvas, const scenedrag::Drag &drag);

// What an edit needs besides the scene. `keep` keeps pixels an edit makes and returns their name, or empty
// when they could not be written; `before` is the scene when the gesture the edit is part of began, and
// `canvas` what the pointer is over.
using Keep = std::function<std::wstring(const animelogon::scenedraft::Pixels &)>;
struct With {
    Keep keep;
    MomentRef before;
    scenedrag::Canvas canvas;
    std::optional<int> at = {};  // the place at the top level that the edit's `over` comes to (projects.h)
};
// An edit as the page sends it, an object whose `do` names it (the list is in the function).
Result Apply(const Moment &m, const json::Value &edit, const With &with);

// The scene for the page, as members of the object being written: `name`, `width`, `height`, `length` (of the
// main timeline) and `still`; `clips`, each with its `id`, `name` and its attributes as written; `physics`, by the bone a
// chain begins at (project::BonePhysics), `changed` when its tracks were changed by hand; `layers`,
// bottom to top, each with its `id`, `kind`, `name`, `attributes` as written, `effects`, `motions`,
// `mask` and a group's own `layers`; `camera`, its motions; `assets`, the pictures and masks, a mask with
// its ready-made `area` and that one's `edge` until it is painted on; `eyes`, each layer's by its id (WriteEye);
// `settings`, each with where it is used, and `settingGroups`.
using SizeOf = std::function<bool(const std::wstring &pixels, int *width, int *height)>;
void Write(json::Writer &w, const Moment &m, const SizeOf &size);
// What everything takes, from the reader's own tables: for each kind of layer and each effect, every
// attribute with its type, range, step, words, default and whether it can be moved; the particle presets;
// the data that can drive a motion; and how many there may be of each thing.
void WriteCatalog(json::Writer &w);

}  // namespace app::sceneedit
