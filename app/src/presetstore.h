// An author's own presets: what an effect, a layer of particles, a chain's sway or physics, or the camera was set to,
// kept under a name to be used again in any project; and the file presets go from person to person in, *.alpreset.
//
// The file is UTF-8 XML, written by this program and not by hand:
//
//   <presets format="1" sha256="...">
//     <preset kind="effect" name="Hair wind" type="flow" as="wind">
//       <values strength="0.4" speed="0.2"/>
//       <clip id="c1" name="Gust" length="4"/>
//       <keys property="strength" clip="c1"><key at="0" value="0.2"/>...</keys>
//       <wave property="speed" amplitude="0.1" period="3"/>
//     </preset>
//   </presets>
//
// sha256 is of the whole file without those 64 digits, so that a file damaged on its way is told from one that says
// what this version does not know. It proves nothing about who made the file: whatever a file says is checked as a
// scene from anyone is. Each preset is made into a small scene of its own, and what the scene format refuses there
// (scenegraph.h) is refused here. Nothing in a file names another file, a setting or a program: values are written
// out, and pictures are small PNGs inside it.
//
// The store is a folder of such files, one preset each, so that two Editors, or one that stops in the middle of
// writing, can lose nothing but the file being written, which then is as it was. A file that cannot be read, or that a
// newer version made, stays where it is and is said to be there.
//
// Nothing here depends on the settings app's window.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/scenedraft.h"
#include "animelogon/xml.h"
#include "json.h"

namespace app::presets {

// The formats this version reads. What a later one adds is written with a higher number, and only where it is used:
// a preset that says nothing new stays readable here.
constexpr int kFormat = 1;
constexpr size_t kMaxFileBytes = 32 * 1024 * 1024;
constexpr size_t kMaxKept = 500;    // presets in the store
constexpr size_t kMaxInFile = kMaxKept;
constexpr size_t kMaxName = 64;     // characters
constexpr int kMaxPictureSide = 256;
constexpr int kDeletedDays = 7;     // how long one that was deleted can be had back
inline constexpr wchar_t kExtension[] = L".alpreset";

enum class Kind { Effect, Particles, Sway, Physics, Camera };
const wchar_t *Word(Kind kind);  // as a file and the page have it
bool KindOf(const std::wstring &word, Kind *kind);

struct Picture {
    int width = 0, height = 0;
    std::vector<uint8_t> png;
    std::wstring pixels;  // the name a project keeps the same pixels by (projectfolder.h NameOf)
    bool operator==(const Picture &o) const { return width == o.width && height == o.height && png == o.png && pixels == o.pixels; }
};

// What one preset holds. Values, motions and curves are as the scene format writes them; a motion's `property` is one
// of the preset's own values, or "<id of an additive track>.weight".
struct Preset {
    Kind kind = Kind::Effect;
    std::wstring name;
    std::wstring type;           // an effect's
    std::wstring as;             // what an effect was added as, letters a to z; empty where it has no such name
    std::wstring length;         // seconds of the main timeline its keys are on; empty without such keys
    std::wstring width, height;  // the stage a camera's motions are in points of
    std::vector<std::pair<std::wstring, std::wstring>> values;
    std::vector<animelogon::xml::Element> clips;    // <clip>
    std::vector<animelogon::xml::Element> motions;  // <keys>, <wave>, <wander>, <drive>
    std::vector<animelogon::xml::Element> lives;    // <over-life>, of particles
    std::vector<Picture> pictures;                  // those particles wear
};

// Why a file or a preset was refused: what happened, the preset it is about, and the reader's own words, in English.
enum class Refused { None, Unreadable, NotPresets, Damaged, Newer, TooLarge, Unknown, BadPicture, TooMany, Disk, Gone };
struct Refusal {
    Refused why = Refused::None;
    std::wstring name, detail;
};

// The file that holds them.
std::string Write(const std::vector<Preset> &presets);
// Reads a file from anyone: all of it or nothing.
bool Read(const uint8_t *bytes, size_t size, std::vector<Preset> *presets, Refusal *why);
// The SHA-256 a file's header names: of `text` without the 64 digits that begin at `at`.
std::wstring DigestOf(const std::string &text, size_t at);

// A picture of a project as a preset has it, and back to the same pixels: colours not weighted by their alpha.
bool Encode(const animelogon::scenedraft::Pixels &pixels, Picture *picture);
animelogon::scenedraft::PixelsRef Decode(const Picture &picture);

// For the page: a preset's members into the object being written, of its pictures only their sizes and names; and back, as it
// asks for one to be kept, without pictures. What FromJson makes is only as good as the message: Store::Add checks it.
void WriteJson(json::Writer &w, const Preset &preset);
Preset FromJson(const json::Value &v);

// --- the store ---

// A file of the store: what it holds, or why it cannot be read.
struct Entry {
    std::wstring id;                       // its name without the extension
    uint64_t size = 0, time = 0;           // as the folder says, so that it is read again only when it is another
    std::shared_ptr<const Preset> preset;  // null for one that could not be read, which `why` says
    Refusal why;
};
struct Contents {
    std::vector<Entry> kept, deleted;  // by id
};
// What the folder holds now, by the names this program gives; files that are in `before` as they are, are not read again.
Contents Scan(const std::wstring &dir, const Contents &before = {});
// Takes away for good what was deleted more than kDeletedDays ago, and what was left half written.
void Tidy(const std::wstring &dir);

// On one thread; what Scan made on another is handed to it (Take). Each change is written before it is here, and
// first looks at the folder again, which another Editor may have changed.
class Store {
public:
    explicit Store(std::wstring dir) : dir_(std::move(dir)) {}

    const std::wstring &dir() const { return dir_; }
    const Contents &now() const { return now_; }
    void Take(Contents contents) { now_ = std::move(contents), Refresh(); }
    // Whether the folder held anything else than before.
    bool Refresh();
    // Null when there is none, or it cannot be read.
    std::shared_ptr<const Preset> Find(const std::wstring &id) const;

    // Keeps them, each under its name or, where one of its kind has that, the name with a number. With `unlessThere`
    // one whose values are there already is not kept again; `added` gets the ids of those that were. All or none.
    bool Add(std::vector<Preset> presets, bool unlessThere, std::vector<std::wstring> *added, Refusal *why);
    bool Rename(const std::wstring &id, const std::wstring &name, Refusal *why);
    // Puts it among the deleted, and back.
    bool Delete(const std::wstring &id, Refusal *why);
    bool Restore(const std::wstring &id, Refusal *why);

private:
    std::wstring dir_;
    Contents now_;
};

}  // namespace app::presets
