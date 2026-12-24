// Scene format 2: a bounded, declarative 2D node tree. This file reads, checks and writes the
// document and works out what every node looks like at a moment. Nothing here decodes pictures,
// compiles shaders or draws: content files are only ever opened inside scene.exe.
//
// A frame depends on nothing but the moment, the inputs (clock, battery, media, sound, waking)
// and the user's values, so any moment can be computed directly: the still picture, a preview
// scrubbed to a time, thumbnails and tests all use the same Evaluate().
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include "animelogon/rig.h"
#include "animelogon/skin.h"
#include "animelogon/xml.h"

namespace animelogon::scenegraph {

// The format Write() writes. Parse() also reads format 2, which is format 3 without what came with it (the
// scene's length, clips, automatic eases, additive keys and keys driven by data): read as 3, it means the same.
constexpr int kFormat = 3;
// The format of a scene that says how bright something is past SDR white (`hdr`, Brightest): format 3 with that.
// Write() writes it only for such a scene, so that AnimeLogon 1.4 and earlier, which read format 3 at most, call
// it a scene for a newer AnimeLogon; every other scene stays format 3. Parse() reads 2, 3 and 4 alike.
constexpr int kHighlightFormat = 4;
// The most a node's `hdr` may say: twenty times SDR white, some 4000 nits at BT.2408's reference white.
constexpr double kMaxHdr = 20;
constexpr size_t kMaxNodes = 64, kMaxNesting = 4, kMaxAttached = 4, kMaxEffectsPerNode = 8, kMaxEffects = 32;
constexpr size_t kMaxEmitters = 8, kMaxParticles = 20000, kMaxImages = 32, kMaxFrames = 120;
constexpr size_t kMaxVideos = 1, kMaxLotties = 4, kMaxShaders = 8, kMaxSettings = 64;
// Motions of one node, one bone or the camera; keys in one <keys>, and in the whole scene. A key takes some 40 to
// 60 bytes as Write() lays it out, so the text can hold every key a scene may have.
constexpr size_t kMaxMotionsPerNode = 64, kMaxKeys = 256, kMaxAllKeys = 8192, kMaxClips = 64;
constexpr size_t kMaxTextBytes = 512 * 1024;
constexpr size_t kMaxSounds = 16;
// The main timeline's length in seconds when the scene does not say.
constexpr double kDefaultLength = 12;
constexpr size_t kMaxRigs = 8, kMaxRigVertices = 32768;  // the vertices of all of them together
// Particles: the pictures one emitter can wear, the keys of one curve over a particle's life, and how many places
// along that life a curve is worked out at for the renderer (Placed::life).
constexpr size_t kMaxParticleSources = 8, kMaxLifeKeys = 32, kLifeSamples = 64;
// A sound is short: a greeting, a chime.
constexpr double kMaxSoundSeconds = 30;

// How asset files are named: as an author writes them in a package, or by the canonical names a
// scene has once it is in the library (derived from the asset ids).
enum class Mode { Package, Stored };

enum class AssetKind { Image, Mask, Frames, Video, Lottie, LayerShader, EffectShader, Sound, Rig };
struct Asset {
    std::wstring id;
    AssetKind kind = AssetKind::Image;
    std::vector<std::wstring> files;  // one file, or one per frame in order
    bool exact = false;               // kept uncompressed instead of BC7
    std::wstring label;               // a sound's name in the settings app; empty for its id
    int line = 0;
};

enum class NodeKind { Layer, Fill, Particles, Group };
enum class MotionKind { Keys, Wave, Wander, Drive };
enum class Repeat { Once, Loop, Bounce };
// `Auto` is a curve through the keys with its slope at each key taken from the keys either side, flat at the
// first and last key and where the values turn, and never past either key of a stretch.
enum class Ease { Linear, Smooth, In, Out, Step, Bezier, Auto };

using Attributes = std::vector<std::pair<std::wstring, std::wstring>>;  // in written order

struct Key {
    double at = 0;
    std::wstring value;  // a literal, or $setting
    Ease ease = Ease::Linear;
    // With Ease::Bezier, the two control points of the way to the next key, in one of two forms. `bezier`: x and y as
    // parts of the way across and of the change of value, so between two keys of the same value it is flat. `handles`:
    // x as a part of the way across too, and then an amount of the property's own, the first control point's above
    // this key's value and the second's above the next key's, whatever the change between the two.
    std::array<float, 4> bezier{};
    std::optional<std::array<double, 4>> handles;
};

// <clip>: a run of time that <keys> anywhere in the scene can follow together, so that what they move stays
// in step (two eyelids that blink at once): its own length, repeat, delay and random rests, the same for
// every <keys> in it. One with `by` follows data or a setting instead of time: the `at` of its keys are
// that input's values.
struct Clip {
    std::wstring id;
    double length = 0, delay = 0, gapMin = 0, gapMax = 0;
    Repeat repeat = Repeat::Loop;
    std::wstring by;          // a number data name or $setting; empty for time
    double smoothing = 0.5;   // by the sound, as a drive's
    uint32_t seed = 0;        // picks the rests: from the clip's id and its written `seed`, so it is the clip's alone
    int line = 0;
};

// <keys> and <drive> set a property's value (at most one of them per property); additive <keys add="true">
// add to it, each times its weight, as many as there are; <wave> and <wander> add to that.
//
// Keys follow, by what they say: `by` (an input, whose values their `at` are), `clip` (a <clip>'s time or
// input), `duration` (a run of their own, with `repeat`, `delay` and `gap`), or none of these: the scene's
// main timeline, `length` seconds long and looping.
struct Motion {
    MotionKind kind = MotionKind::Keys;
    std::wstring property;  // "x", "opacity", "<effect id>.<parameter>", "<additive keys id>.weight"
    double duration = 0, delay = 0, gapMin = 0, gapMax = 0;
    Repeat repeat = Repeat::Loop;
    std::vector<Key> keys;
    std::wstring clip;                      // keys: the <clip> they follow
    bool add = false;                       // keys: added to the property, times `weight`
    std::wstring id, weight;                // additive keys: an id to move the weight by, and the weight (0..1, $setting)
    std::wstring amplitude, period, phase;  // wave, wander: literals or $setting
    std::wstring by, from, to;              // drive, keys: a data name or $setting; drive: the values it maps onto
    double inLow = 0, inHigh = 1;           // drive: the input range mapped onto from..to
    double smoothing = 0.5;                 // drive or keys by the sound: 0 as it is heard .. 1
    int line = 0;
};

struct Effect {
    std::wstring id, type, source, mask, when;  // a built-in `type`, or the `source` of an effect shader
    bool hidden = false;                        // not applied, whatever `when` says
    Attributes params;                          // built-in parameters by name; a shader's slots "0".."15"; and "mix"
    int line = 0;
};

// What moves one bone of a layer's rig. Where the bones are, and what hangs from what, is the rig's alone,
// since the weights were made for them: a document only names them (CheckRigs).
struct Bone {
    std::wstring id;
    Attributes pose;              // rotation, x, y, scale-x, scale-y: how it is held besides its motions
    bool sways = false;           // it has a <sway>, which moves all that hangs from it too
    Attributes sway;              // its numbers as written
    std::vector<Motion> motions;  // of the pose's properties, and of the sway's as "sway.strength"
    int line = 0;
};

// How much a layer shows of a shape of its rig: an eyelid closed, a mouth open (rig.h). Which points the shape moves,
// and how far, is the rig's alone: a document only names it and weighs it (CheckRigs).
struct Shape {
    std::wstring id;
    std::wstring weight = L"0";   // 0 for none of it .. 1 for all of it, or $setting
    std::vector<Motion> motions;  // of "weight", and of the weights of its additive keys
    int line = 0;
};

struct Node {
    NodeKind kind = NodeKind::Layer;
    std::wstring id;
    Attributes attributes;  // every attribute but id, already checked against the node's kind
    std::vector<Effect> effects;
    std::vector<Motion> motions;
    std::vector<Node> children;  // groups only
    std::vector<Bone> bones;     // layers with a rig only
    std::vector<Shape> shapes;   // layers with a rig only
    Attributes params;           // a shader layer's <param slot value>, a Lottie layer's <slot id value>
    // Particles only: <over-life property="size|opacity|color"> curves, at most one a property, each as keys whose `at`
    // is how far through its life a particle is, 0 at its birth and 1 at its end, and whose values are multiples of
    // what the emitter says (a colour's of each channel).
    std::vector<Motion> lives;
    int line = 0;
    const std::wstring *Find(std::wstring_view name) const;
    // What it is attached to (attach), by `id`: a layer with a rig, and a bone of that or none, for the layer's mesh.
    // Both are empty for a node that is attached to nothing.
    struct Attached {
        std::wstring layer, bone;
        explicit operator bool() const { return !layer.empty(); }
    };
    Attached AttachedTo() const;
};

// The words of a setting, its group or one of its options in another language, from a <tr lang label [detail]/>
// in it: by language tag (zh-Hans, zh-Hant, en, ja, as the settings app's languages are named).
struct Wording {
    std::wstring label, detail;  // empty where the one written stands
};
using Translations = std::map<std::wstring, Wording>;

struct Setting {
    skin::Setting base;    // for <image>: id, label, detail and the default asset id in `fallback`
    bool image = false;
    std::wstring group;    // the label of the <group> it is in, empty when in none
    std::wstring when;     // shown in the settings only while this holds ("$id", "$id=value", "!$id")
    Translations words;                                // its own label and detail
    Translations groupWords;                           // its group's label
    std::map<std::wstring, Translations> optionWords;  // a choice's options' labels, by option value
};
// What the settings app shows of a setting in a language (an i18n tag): the words given for it, else those written.
std::wstring LabelIn(const Setting &setting, std::wstring_view language);
std::wstring DetailIn(const Setting &setting, std::wstring_view language);
std::wstring GroupIn(const Setting &setting, std::wstring_view language);
std::wstring OptionIn(const Setting &setting, const skin::Option &option, std::wstring_view language);
// The languages a <tr> may name.
bool IsLanguage(std::wstring_view tag);

// <greeting sounds volume>: what the scene suggests for its theme's greeting, which AnimeLogon plays
// once the person reaches their desktop after signing in or unlocking (animelogon/greeting.h). Only
// defaults: the user turns the greeting on or off, sets its volume and chooses its sounds per theme,
// whether or not the scene says anything.
struct Greeting {
    bool declared = false;            // the scene has a <greeting>
    std::vector<std::wstring> sounds; // <sound> asset ids, drawn at random, never one twice in a row
    double volume = 1;                // 0..1
    int line = 0;
};

struct Document {
    Mode mode = Mode::Package;
    std::wstring name, author;
    int width = 1920, height = 1080;
    double still = 0;
    double length = kDefaultLength;  // the main timeline, in seconds
    std::vector<Setting> settings;
    std::vector<Asset> assets;
    std::vector<Clip> clips;
    std::vector<Motion> camera;
    std::vector<Node> nodes;
    Greeting greeting;
    xml::Element xml;  // as read, but with format="3" (or "4", kHighlightFormat) whatever format it was read as
    const Asset *FindAsset(std::wstring_view id) const;
    const Setting *FindSetting(std::wstring_view id) const;
    const Clip *FindClip(std::wstring_view id) const;
};

// `newer` is set when the text is refused only because its format is newer than kHighlightFormat, so the settings app
// can say that this scene needs a newer AnimeLogon.
bool Parse(std::string_view utf8, Mode mode, Document *out, std::wstring *why, bool *newer = nullptr);
// The canonical text of the document as parsed: as format 3, or 4 when anything in it says `hdr`.
std::string Write(const Document &document);
// Whether anything in a scene's text says how bright it is past SDR white: a node's `hdr`, or a motion of it.
bool SaysHdr(const xml::Element &scene);
// Each asset file as written in the package, and the name it has in the library, in a stable order.
std::vector<std::pair<std::wstring, std::wstring>> StoredNames(const Document &document);
// Whether each asset's id can be the name of a file, as the library makes it one: not a name Windows keeps for a
// device, such as "nul" or "com1". `id` (optional) receives the first that cannot. A scene being imported is held
// to it; Parse lets such an id be, for the scenes installed already.
bool IdsAreFileNames(const Document &document, std::wstring *id = nullptr);
// The document as it is kept in the library: file names replaced by their stored names.
bool Stored(const Document &package, Document *out, std::wstring *why);

// The user's values; missing or unacceptable ones fall back to the defaults.
using Values = std::map<std::wstring, std::wstring>;
bool Accepts(const Document &document, const std::wstring &id, const std::wstring &value);
// The values among `values` that the scene takes and that differ from its own defaults: what the
// logon screen draws the scene with, and names a theme's still of it by (wallpaper.h
// SceneStillPath). `rejected` receives the ids of those it does not take.
Values Changed(const Document &document, const Values &values, std::vector<std::wstring> *rejected = nullptr);
std::wstring ValueOf(const Document &document, const Values &values, const std::wstring &id);
// Whether the settings window shows this setting, given the other values: while its `when` holds and the
// setting that names is shown itself.
bool Shown(const Document &document, const Values &values, const Setting &setting);
// The document with each setting's default replaced by the user's value, as a theme exports it.
// An <image> setting keeps its default: the picture the user chose is not part of the scene.
bool Bake(const Document &document, const Values &values, Document *out, std::wstring *why);

// Everything a scene can read at a moment. Fractions are -1 when unknown.
struct Inputs {
    double time = 0;     // seconds since the scene started
    double day = 0;      // 0..1 through the local day
    double wake = 0;     // 0 at rest, 1 when the wake fade has finished
    double battery = -1, progress = -1;
    int month = 1;       // 1..12
    std::array<double, 4> audio{};  // level, bass, mid, treble, 0..1
    std::array<std::array<double, 4>, 2> audioSmoothed{};  // the same at smoothing 0.5 and 1 (spectrum::Sound)
    std::wstring batteryState = L"none", powerSource = L"none", mediaState = L"none";
};
// A number of the inputs by its data name (clock.day, wake, battery.level, audio.bass, ...), read and set: what keys and
// clips that follow it go along. `known` is false where there is no such name or nothing is known of it (no battery). A
// measure of the sound is read as it is followed at `smoothing`, 0 to 1.
double InputNumber(const Inputs &inputs, const std::wstring &name, bool *known = nullptr, double smoothing = 0);
void SetInputNumber(Inputs *inputs, const std::wstring &name, double value);
// clock.period and date.season, worked out from the inputs.
std::wstring Period(const Inputs &inputs);
std::wstring Season(const Inputs &inputs);

enum class Space { Stage, Screen };
// How a node lands on what is below it. The first four are done by the card's own blending; the others need the picture
// below as it is when the node is drawn (Mixes). The formulas, and what transparency does in them, are Photoshop's
// (scene/shaders/mix.hlsli).
enum class Blend {
    Normal, Add, Screen, Multiply,
    Darken, ColorBurn, LinearBurn, Lighten, ColorDodge, Overlay, SoftLight, HardLight, VividLight, LinearLight, Difference, Exclusion,
    Hue, Saturation, Color, Luminosity,
};
constexpr bool Mixes(Blend blend) { return blend > Blend::Multiply; }
enum class Fit { Cover, Contain, Stretch };

struct PlacedEffect {
    const Effect *effect = nullptr;
    std::wstring mask;                                   // resolved asset id, empty for none
    float mix = 1;                                       // how much of it shows: 0 the picture as it was before it .. 1
    std::map<std::wstring, std::array<float, 4>> values; // every parameter, defaults filled in
};

struct PlacedBone {
    const Bone *bone = nullptr;
    rig::BonePose pose;   // without the sway
    bool sways = false;
    rig::Sway sway;
};

struct PlacedShape {
    const Shape *shape = nullptr;
    float weight = 0;     // 0..1
};

// Where a node attached to a layer is taken (scenestage.h).
struct Ride;

// A node as it is at one moment. Positions are in stage points (space=stage) or percent of the
// screen height (space=screen); mapping onto a display is the renderer's job.
struct Placed {
    const Node *node = nullptr;
    std::wstring source, mask;  // resolved asset ids
    float x = 0, y = 0, width = 0, height = 0;  // width/height 0: the source's own size
    float pivotX = .5f, pivotY = .5f, rotation = 0, scaleX = 1, scaleY = 1, opacity = 1, depth = 1;
    int anchor = 0;  // 0..8, top-left to bottom-right
    bool shown = true;  // its condition holds; only AtRest and EvaluateAll have nodes whose does not
    Space space = Space::Stage;
    Blend blend = Blend::Normal;
    Fit fit = Fit::Cover;
    bool full = false;
    int frame = 0;                // which frame of a frame sequence
    double localTime = 0;         // where a Lottie or shader layer is in its own time
    std::map<std::wstring, std::wstring> text;            // every attribute as written, settings substituted
    std::map<std::wstring, std::array<float, 4>> values;  // numeric and color attributes after motions
    std::vector<PlacedEffect> effects;
    std::wstring rig;               // the asset id of what bends a layer, empty for none
    std::vector<PlacedBone> bones;  // those the document names
    // Particles: the pictures they wear, each particle one of them (`source` is the first), and each of the emitter's
    // curves over a particle's life by property, kLifeSamples values evenly from its birth to its end.
    std::vector<std::wstring> sources;
    std::map<std::wstring, std::vector<std::array<float, 4>>> life;
    std::vector<PlacedShape> shapes;  // those the document names
    std::vector<Placed> children;
    // For a node attached to a layer, once Attachments has been over the frame (scenestage.h); null for any other.
    std::shared_ptr<const Ride> ride;
};

struct Frame {
    float cameraX = 0, cameraY = 0, cameraScale = 1, cameraRotation = 0;
    std::vector<Placed> nodes;  // only the visible ones, in drawing order
};
// Each property of each node, effect, bone and the camera is worked out on its own: as written, then replaced by the
// <keys> or <drive> that sets it, plus each additive <keys> times its weight, plus each <wave> and <wander>, in that
// order whatever order they are written in. Keys are first placed along what they follow (Motion).
Frame Evaluate(const Document &document, const Values &values, const Inputs &inputs);
// The same with the nodes whose condition does not hold, which are not drawn (Placed::shown).
Frame EvaluateAll(const Document &document, const Values &values, const Inputs &inputs);
// Every node as it is without its motions, the camera too: as it is written, except that a property set by
// keys has the first one's value, and one driven by data the value it starts `from`.
Frame AtRest(const Document &document, const Values &values = {});
// Where the `index`-th of `motions`, a <keys> of the layer or bone `holder` ("<layer>/<bone>", or empty for the camera),
// is at the scene's time t, as Evaluate places it: seconds into the main timeline, its clip's run or its own; false for
// keys along an input, which no time places.
bool KeysAlong(const Document &document, const std::wstring &holder, const std::vector<Motion> &motions, size_t index, double t, double *along);
// A <keys>' value at a point along it (KeysAlong), as Evaluate works it out between its keys.
std::array<float, 4> KeysValue(const Document &document, const Values &values, const Motion &keys, double along, size_t width);
// A stretch with `handles` (Key) cut in two at the part `u` of its way across, so that a key put there leaves the curve
// as it was: the handles of the stretch up to it and of the one from it, each from its own keys' values. The stretch
// changes by `change` from its first key to its last.
struct HandleHalves {
    std::array<double, 4> before{}, after{};
};
HandleHalves CutHandles(const std::array<double, 4> &handles, double change, double u);

// --- Rigs ------------------------------------------------------------------------------------
// The document's rigs by asset id, as rig::Read gave them.
using Rigs = std::map<std::wstring, std::shared_ptr<const rig::Rig>>;
// Whether the document's rigs are all there, no larger together than a scene may have, and have every
// bone and shape its layers name and every bone a node is attached to. `why` names the line of one that is missing.
bool CheckRigs(const Document &document, const Rigs &rigs, std::wstring *why);
// Reads every rig of the document and checks them so: whoever takes a scene's files, with or without
// rights, reads its rigs by this alone. `bytes` gives a file by its name in the document, or false.
bool ReadRigs(const Document &document, const std::function<bool(const std::wstring &file, std::vector<uint8_t> *bytes)> &bytes, Rigs *out,
              std::wstring *why);
// How the bones of a placed layer's rig are held at `time`: one a bone, in the rig's order.
std::vector<rig::BonePose> PoseOf(const Placed &layer, const rig::Rig &rig, double time);
// How much of each of the rig's shapes a placed layer shows, in the rig's order: 0 for those it does not name.
std::vector<float> ShapesOf(const Placed &layer, const rig::Rig &rig);
// Where every vertex of a placed layer's rig is at `time`, as the renderer draws it: moved by its shapes, then bent by
// its bones (rig::Deform). `out` has room for one a vertex.
void Bent(const Placed &layer, const rig::Rig &rig, double time, rig::Place *out);

// --- Layout ----------------------------------------------------------------------------------
// How big a node's box is, in its parent's units: the rules the renderer draws by.
struct Size {
    double w = 0, h = 0;
};
// A layer's own content size: its picture's (a frame sequence's first frame), its Lottie's or its
// video's; {0, 0} when it has none, as a shader layer does.
using OwnSize = std::function<Size(const Placed &)>;
// The natural size of a node's content: its own, or for a group the extent of its children as
// written; a fill, particles and a layer with no content of its own take the box they are in.
Size Natural(const Placed &node, Size parent, const OwnSize &own);
// A node's box from its width and height (`w`, `h`, 0 when not given) and its natural size: the
// width and height when both are given, one of them and the natural shape, or the natural size; a
// node that is `full` covers or fits its parent instead.
Size BoxOf(const Placed &node, double w, double h, Size parent, const OwnSize &own);
// A group's natural size: from its origin to the farthest corner of its children as written,
// before motions, so that the group does not breathe as its children move. Those attached to a layer are where
// that is and take no room in the group.
Size Extent(const Placed &group, Size parent, const OwnSize &own);

// For each picture file of an image or a frame sequence, as the package names it: the most screen
// pixels one of its own pixels can cover on any of `screens`, at any moment, with any inputs and
// any values of the user's settings, under every node that can show it. A picture with more detail
// than that shows none of it, so the importer keeps no more. It is worked out from the highest each
// node and group above it can be scaled (motions, settings, the camera's zoom by the node's depth)
// and their boxes, and is 0 for a picture it cannot bound that way: one particles wear, one under
// a box that changes size with a motion, a setting or a condition, or one no node shows. `size`
// gives a file's own size: a picture's, a Lottie's, a video's first frame; {0, 0} when unknown.
std::map<std::wstring, double> MostScreenPixels(const Document &document, const std::function<Size(const std::wstring &file)> &size,
                                                const std::vector<Size> &screens);
// The share of a picture's own pixels, across and down, the importer keeps when one of them covers
// at most `most` screen pixels: a tenth more than that, so rounding never shows, or 1 (all of
// them) when `most` is 0 or keeping fewer would save little.
double KeptShare(double most);

// Where a run of `length` seconds is at time t, for keys and frame sequences: starts after `delay`,
// repeats as `repeat` says, and with gapMax > 0 rests at its start between runs for a pseudo-random
// time from gapMin to gapMax (picked from `seed`), worked out directly for any t.
double Local(double t, double length, Repeat repeat, double delay, double gapMin, double gapMax, uint32_t seed);

// Whether any part of the scene changes with time or inputs; a scene that does not can be drawn once.
bool Moves(const Document &document);
// Whether anything in the scene is placed by the display rather than the stage (space="screen", or a setting that can
// say so): where it lands then depends on the display's shape, so a picture of the scene is right only at the shape it
// was drawn for.
bool PlacesByScreen(const Document &document);
// Whether an effect changes from frame to frame by itself: a built-in one that animates (bend, grain
// and the like), or an author's shader, which can read the time and the inputs.
bool EffectMoves(const Effect &effect);
// How bright the scene's light can be, as a multiple of SDR white: 1 for one whose nodes all leave `hdr` at 1,
// which is drawn as every scene was before it (eight bits a colour, nothing past white). Each node's `hdr` at
// its highest -- as written, as a setting can make it, as its motions can take it -- times that of the groups
// it is in, at most kMaxHdr. A display that shows less is given it brought within its range (BT.2390), so this
// is where the range it is brought from ends. `values` are the user's; those not given are the defaults.
double Brightest(const Document &document, const Values &values = {});
// Whether the scene can follow the sound playing: it drives something by audio.*, shows something
// on a condition about it, or has a shader, which can read it.
bool ReadsSound(const Document &document);
// Whether the scene follows what is so at the moment it is shown, and may be otherwise at another: the time of day, the
// date and the battery. A still of such a scene is right only for as long as they are what they were. `scene`: something
// in the document is driven by one of them or shown on a condition about it; `shaders`: a shader reads one, which is found
// by its name in the source `shader` gives for the file a <shader> names (none are looked at without).
struct Moment {
    bool scene = false, shaders = false;
    explicit operator bool() const { return scene || shaders; }
};
Moment FollowsMoment(const Document &document, const std::function<std::string(const std::wstring &file)> &shader = {});
// How far apart the scene is at two moments, its shaders left out: 0 for no difference at all, 1 where a node or an effect
// is there at one and not at the other, or wears another picture; between them by the number furthest off, as a part of
// how large it is. It says when to look, not what is seen: a number may move something nobody sees.
double Apart(const Document &document, const Values &values, const Inputs &a, const Inputs &b);
// What a scene's own still is drawn at -- in the library, inside a theme, of a project: the moment its author chose, at
// noon, since neither the scene nor its author says a time of day and midnight shows little of most. Nothing is known of
// a battery or what plays, and it is silent.
constexpr double kStillDay = 0.5;
Inputs StillInputs(const Document &document);

// Numbers, colors (#RRGGBB[AA]) and two to four space-separated numbers, as floats.
std::vector<float> Components(const std::wstring &literal);

// The names of the built-in effects, in documentation order.
std::vector<std::wstring> EffectTypes();

// What the reader takes, from the same tables it checks against, for the format's reference and for the
// settings app's controls.
struct AttributeInfo {
    // "node" (every node), "layer", "fill", "particles", "over-life", "bone", "sway", "shape", "effect" (every effect), "effect <type>"; and of
    // the timeline, "scene" (its length), "clip", "keys" and "key"
    std::wstring element;
    std::wstring name;
    std::wstring values;   // the values taken, in words
    std::wstring fallback; // the value when the attribute is not written, empty for none
    bool animated = false; // whether a motion can move it
    // `values` for a program: "number", "integer", "bool", "enum" (one of `words`), "color", "colors",
    // "pair", "range", "asset", "assets" (one or more), "attach" or "vector"; and the lowest and highest a number, or each of a pair's or a
    // range's, may be (both 0 for the rest).
    std::wstring type;
    double low = 0, high = 0;
    std::vector<std::wstring> words;
};
std::vector<AttributeInfo> AttributeTable();
struct DataInfo {
    std::wstring name;
    std::vector<std::wstring> words;  // a state's words; empty for a number
};
std::vector<DataInfo> DataNames();
// Every particle preset's values: preset, attribute, value.
std::vector<std::array<std::wstring, 3>> PresetValues();

// --- Files ---------------------------------------------------------------------------------
// A scene's files by name, as they travel to and from scene.exe in one envelope with bounded
// counts, names and lengths and no pointers.
constexpr size_t kMaxFiles = 4096;
// How large a scene may be, at each step on its way:
//   as its author packs it       kMaxBundleBytes, the whole archive, each picture in it kMaxPictureBytes;
//   as the library keeps it      kMaxTextureBytes of textures, kMaxStoredBytes with everything but its
//                                video and its sounds;
//   in the Editor                scenedraft::kMaxVideoBytes, which never makes more than either takes;
//   while it is shown            what the person allows it, by itself kMaxTextureBytes, or half on a card
//                                with little memory: the finest levels of the largest pictures are left out.
constexpr size_t kMaxBundleBytes = 1024ull * 1024 * 1024;   // an envelope of files, as much as package::kMaxArchiveBytes
constexpr size_t kMaxPictureBytes = 272ull * 1024 * 1024;   // the largest picture a draft has, as a PNG that does not get smaller
constexpr size_t kMaxTextureBytes = 512ull * 1024 * 1024;   // every texture together with its mipmaps, as video memory has them
constexpr size_t kMaxStoredBytes = 640ull * 1024 * 1024;
constexpr size_t kMaxShaderBytes = 64 * 1024, kMaxCompiledBytes = 1024 * 1024, kMaxLottieBytes = 16 * 1024 * 1024;
// A sound as a package carries it (WAV, MP3, M4A or FLAC), and as the library keeps it: 48 kHz 16-bit
// stereo PCM in a WAV file (animelogon/wallpaper.h IsCanonicalWav), at most kMaxSoundSeconds long.
constexpr size_t kMaxSoundBytes = 32 * 1024 * 1024;
constexpr size_t kMaxStoredSoundBytes = 44 + (size_t)kMaxSoundSeconds * 48000 * 4;
struct File {
    std::wstring name;
    std::vector<uint8_t> bytes;
};
using Files = std::vector<File>;
const File *Find(const Files &files, std::wstring_view name);
// Empty when the files do not fit an envelope.
std::vector<uint8_t> Pack(const Files &files);
bool Unpack(const uint8_t *bytes, size_t size, Files *files, std::wstring *why);

// A file inside a package: up to four segments of letters, digits, '.', '_' and '-', none
// starting with a dot and none a device name.
bool IsPackagePath(std::wstring_view path);
// The `format` a scene.xml declares: 3 or 2 for this one, 1 for the first scene format, 0 when the text
// is not a scene at all.
int FormatOf(std::string_view utf8);
// The picture the user chose for an <image> setting, as the renderer is handed it beside the scene's
// files: a canonical bitmap of one of the library's picture wallpapers. Nodes bound to the setting
// keep the default picture's box and show the chosen one over it, cropped to cover it; without the
// file they show the default.
std::wstring ChosenName(const std::wstring &settingId);
// Where a shader's compiled form is kept in the library, beside its source.
std::wstring CompiledName(const Asset &asset);
// Every file a stored scene keeps in the library besides scene.xml and still.bmp, in a stable
// order: textures (a video's first frame is one), Lottie files, shader sources with their compiled
// forms, rigs, video.mp4 and sounds. scene.exe is handed none of the sounds.
std::vector<std::wstring> LibraryFiles(const Document &stored);
// Where a sound is kept in the library: sounds/<id>.wav. Only the signed-in person's own session plays
// it; the renderer never reads it.
std::wstring SoundName(const Asset &sound);
bool IsSoundFile(std::wstring_view libraryName);
// A video's first frame, kept as a texture so the renderer knows its shape before frames arrive.
std::wstring PosterName(const Asset &video);

}  // namespace animelogon::scenegraph
