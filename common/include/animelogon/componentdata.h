// A format 2 component's own data, its store (alc.h): what its markup reads as store.<key>, what the
// person fills in on the AnimeLogon app's Feed page, and later what its backend and frontend scripts
// write. One copy for each component on the machine, the same on every person's lock screen and on
// the start-up screen.
//
// Each component has two blocks, each a table of keys:
//   store    what its markup reads, and what the Feed page shows and changes
//   private  its backend's alone (sync cursors and the like); nothing writes it yet
//
// A value is a number, a string, true or false, a list of values or a table of values by key; never
// nil. A table and a list are told apart by what they hold (an empty one is a list).
//
// The AnimeLogon service is the only writer: it takes each write -- whose it is, the Feed page's, the
// backend's or a frontend script's, and the keys it sets or removes -- checks it against the limits and
// the component's Feed modules (Apply), and keeps each block in the component's folder in the
// library, readable by SYSTEM alone (StorePath, PrivatePath), so it goes when the component goes, and
// stays when an update takes its place (kDataNames). A
// built-in component's data goes the same ways into a folder of its own (components.h ComponentDir),
// made when it is first written (MakeDataFolder). The
// lock screen reads the store file itself; the settings app reads and writes through the service's
// pipe (kPipeName), which signed-in people may open, the service answering each request.
//
// The files and the pipe carry values in one strict binary form, read only by the decoder here:
//   file      "ALS1", then the block as a table
//   value     'T' true | 'F' false | 'N' 8 bytes of a finite IEEE double, little-endian
//             | 'S' length, UTF-8 | 'L' count, values | 'M' count, (length, UTF-8 key, value) by key
//             in ascending order with no key twice
//   length, count  LEB128, the shortest that writes it
#pragma once

#include <windows.h>

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/data.h"
#include "animelogon/expr.h"

namespace animelogon::componentdata {

// The limits of a block. Values beyond them are refused whole.
constexpr size_t kMaxBlockBytes = 1024 * 1024;  // a block as written (Serialize), its header included
constexpr int kMaxDepth = 16;                   // lists and tables inside one another
constexpr size_t kMaxString = 65536;            // bytes of a string, in UTF-8
constexpr size_t kMaxKey = 128;                 // characters of a key
constexpr size_t kMaxItems = 10000;             // values of one list or table
constexpr size_t kMaxValues = 100000;           // values of one block, all told

enum class Block { Store, Private };
// Who writes: the person on the Feed page, the component's backend, or its frontend script on the
// lock screen.
enum class Source { Feed, Backend, Screen };

// A key set to a value, or removed.
struct Change {
    std::wstring key;
    bool remove = false;
    expr::Value value;
};

struct Write {
    Source source = Source::Feed;
    Block block = Block::Store;
    std::vector<Change> changes;
};

// An empty block.
expr::Value EmptyBlock();

// Whether `v` is a value a block may hold, within the limits but the total size. A block is a table.
bool IsValue(const expr::Value &v, std::wstring *why = nullptr);

// A block written in the binary form above; empty when it is not a block within the limits.
std::string Serialize(const expr::Value &block);
// Reads a block back; false, with `why`, for anything but exactly what Serialize writes.
bool Deserialize(std::string_view bytes, expr::Value *out, std::wstring *why = nullptr);

// Applies `write` to `current`, the block as it is, into `next`; `changed` gets the keys that
// changed. Every change is checked first, and none is applied unless all pass:
//   - Feed: only the store, only keys that are the component's Feed modules the person fills in --
//     not a status, not a module marked readonly.
//   - Backend: the store or its private block. Push and Screen: the store.
//   - In the store, a key is a Feed module, a key the component's <store> declares, or (written by
//     its backend alone) one of its sources' keys; any other is refused. A Feed module's value must
//     be one the module takes (alc::IsModuleValue), a declared key's one its entry takes
//     (alc::IsEntryValue); a required module's key cannot be removed. A secret is never in the
//     store, and a host only the Feed page writes.
//   - The private block is the backend's own: any key, any value within the limits.
//   - Every value within the limits, the block as written at most kMaxBlockBytes.
// A key set to what it already holds changes nothing. Pure: nothing is read or written.
bool Apply(const alc::Component &component, const expr::Value &current, const Write &write, expr::Value *next,
           std::vector<std::wstring> *changed, std::wstring *why);

// --- where the blocks are kept --------------------------------------------------------------

// <the component's folder>\store.data and \private.data (components.h ComponentDir).
std::wstring StorePath(const std::wstring &component);
std::wstring PrivatePath(const std::wstring &component);
// What a component's folder holds of its data, beside the files it was installed with: the two blocks,
// its secrets, what its scripts keep (frontend/src/fronthost.cpp) and its pictures. Each is kept when an
// update takes the component's place (config/src/store.cpp UpdateComponent).
constexpr const wchar_t *kDataNames[] = {L"store.data", L"private.data", L"secret.data", L"keep.data", L"pictures"};
// SYSTEM alone may read or change a block's file; it is made by the service, which is SYSTEM.
constexpr const wchar_t *kFileSddl = L"O:SYD:P(A;;FA;;;SY)";

// The folder `component`'s data is kept in (ComponentDir), made when it is not there yet: a built-in
// component, which has no folder of files, gets one in the library under its id when its data is first
// written -- administrators' and SYSTEM's to change, as an imported component's folder is
// (secure::kDirSddl), or a plain folder when not `systemOnly`. An imported component's folder is made
// when it is installed: one that is not there is not made again (ERROR_PATH_NOT_FOUND).
DWORD MakeDataFolder(const std::wstring &component, bool systemOnly);

// The block kept in `file`: an empty block when there is no file. False, with `why`, when the file
// is there but could not be read, is not administrators' (secure::IsTrusted), or is not a block.
bool ReadBlock(const std::wstring &file, expr::Value *out, std::wstring *why = nullptr);
// `block`, a component's store kept by an earlier version of it, as `component` takes it now: without the
// keys it does not declare and the values that are no longer ones they take (alc::FittingValue). One that
// this version wrote comes back as it is.
expr::Value Fitting(const alc::Component &component, const expr::Value &block);
// The store kept for the installed component `component`, as its version installed now takes it.
bool ReadStore(const std::wstring &component, expr::Value *out, std::wstring *why = nullptr);
// Keeps `block` in `file`, replacing it whole; an empty block removes the file. `systemOnly`: the
// service's own file (kFileSddl); otherwise a plain file, for a sandbox and tests.
DWORD WriteBlock(const std::wstring &file, const expr::Value &block, bool systemOnly);

// The whole write path, as the service takes a write for an installed component `component`: its
// Feed modules from its component.alc, the block as kept, Apply, and the block kept again when
// something changed. `after` gets the block as it is now (null: not wanted). `systemOnly` as for
// WriteBlock.
bool Commit(const std::wstring &component, const Write &write, bool systemOnly, expr::Value *after, std::wstring *why);

// --- secrets --------------------------------------------------------------------------------
//
// The values of a component's <secret> modules (alc.h ModuleKind::Secret): personal tokens, private
// links. Never in its store: the service keeps them in <the component's folder>\secret.data, one
// copy for the machine like the store, readable by SYSTEM alone (kFileSddl), and encrypted with
// SYSTEM's own data protection key (DPAPI, the account's scope, not the machine's), so that the file
// copied off the machine, or read by anything that is not SYSTEM, says nothing. The Feed page writes
// them through the pipe and only ever learns which are filled in; the backend's script can read them
// (Secret.<id>:read()); the service hands the values to the signed-in person's agent for that person's network process, which
// alone puts them into requests (backend/src/fetcher.cpp). Not a vault: whoever is SYSTEM, or can
// change AnimeLogon's own programs, can read them, and so can each signed-in person whose lock screen
// shows the component, since the agent that is handed them runs as that person.

using Secrets = std::map<std::wstring, std::wstring>;  // module id -> value

std::wstring SecretPath(const std::wstring &component);
// The secrets kept for `component`: none when there is no file. False, with `why`, when the file is
// there but is not administrators', cannot be decrypted or is not what WriteSecrets writes.
bool ReadSecrets(const std::wstring &component, Secrets *out, std::wstring *why = nullptr);
// Keeps `secrets` for `component`, replacing them whole; none removes the file. `systemOnly` as for
// WriteBlock.
DWORD WriteSecrets(const std::wstring &component, const Secrets &secrets, bool systemOnly);
// Sets one secret of the installed component `component` (`remove`: empties it), checked against its
// module; `filled` gets the ids of its secrets filled in now.
bool SetSecret(const std::wstring &component, const std::wstring &module, const std::wstring &value, bool remove, bool systemOnly,
               std::vector<std::wstring> *filled, std::wstring *why);
// The ids of the component's secrets that are filled in, of those its modules declare now.
std::vector<std::wstring> FilledSecrets(const std::wstring &component);
// Those secrets with their values; none, with `why`, when they cannot be read.
Secrets FilledSecretValues(const std::wstring &component, std::wstring *why = nullptr);

// --- the service's pipe ---------------------------------------------------------------------

// Signed-in people may connect, read and write; nobody else, and nobody may make another instance.
constexpr const wchar_t *kPipeName = L"\\\\.\\pipe\\AnimeLogon.ComponentData";
constexpr const wchar_t *kPipeSddl = L"D:P(A;;GA;;;SY)(A;;0x12019f;;;IU)";
// The longest request or answer: a block and what goes around it.
constexpr size_t kMaxMessage = kMaxBlockBytes + 64 * 1024;

// One request a connection, one answer:
//   "ALCD" 'R' id         the component's store block
//   "ALCD" 'W' id changes a Feed write of the store: count, (key, 0 and a value | 1 to remove)...
//   "ALCD" 'L'            the components that have a store: count, ids
//   "ALCD" 'S' id module  a Feed write of a secret: module id, then 0 and its value | 1 to empty it
//   "ALCD" 'Q' id         which of the component's secrets are filled in
// id is the component's id (16 hex digits, or a built-in component's word), as a length and UTF-8.
// An answer is 'K' and what was asked for (R and W: the store block as it is now; S and Q: count, the
// ids of the secrets filled in), or 'E' and why it was refused, in UTF-8. Writes through the pipe are
// the Feed's: the service takes the backend's and the frontend scripts' from them, not from here. No
// request reads a secret's value.
struct Request {
    enum class Op { Read, Write, List, Secret, Secrets } op = Op::Read;
    std::wstring component;
    std::vector<Change> changes;  // Write; Secret: one, its value a string unless removed
};
struct Answer {
    bool ok = false;
    std::wstring why;                     // refused
    expr::Value block;                    // Read, Write
    std::vector<std::wstring> components; // List; Secret, Secrets: the secrets filled in
};
std::string EncodeRequest(const Request &request);
bool DecodeRequest(std::string_view bytes, Request *out, std::wstring *why = nullptr);
std::string EncodeAnswer(const Request::Op op, const Answer &answer);
bool DecodeAnswer(std::string_view bytes, Request::Op op, Answer *out, std::wstring *why = nullptr);

// The answer the service gives `request`. `systemOnly` as for WriteBlock. The components that have a
// store are those of components\ with a store file, built-in ones included.
Answer Serve(const Request &request, bool systemOnly);

// --- pictures -------------------------------------------------------------------------------
//
// Pictures a component's backend made from bytes it fetched (picture(), a <fetch type="image">). The
// backend's sandboxed process decodes them (image.h DecodeImage: the decoder and rules of an imported
// image) into a canonical bitmap with its transparency (bitmap.h), and only that crosses: the service
// checks it with the reader here and keeps it in <the component's folder>\pictures\<16 hex>.bmp,
// readable by SYSTEM alone like the store, named by the hash of its pixels (data::PictureId). The
// store names it "picture#<those digits>" (alc.h IsDataPicture), and the screen reads the files the
// store names with the same reader: no encoded image is ever read as SYSTEM. A picture neither block
// names is deleted once it is kPictureGrace seconds old; all of them go with the component, and none
// is exported.
constexpr size_t kMaxPictures = 64;                          // kept for one component
constexpr uint64_t kMaxPicturePixels = 16ull * 1024 * 1024;  // all of one component's together
constexpr double kPictureGrace = 120;  // seconds a new picture may wait for the store to name it
constexpr size_t kMaxPictureFileBytes = 54 + (size_t)alc::kMaxPictureSide * alc::kMaxPictureSide * 4;

std::wstring PicturesDir(const std::wstring &component);
std::wstring PicturePath(const std::wstring &component, uint64_t id);
// Whether `bytes` are a picture as kept: exactly the canonical layout, each side 1 to
// alc::kMaxPictureSide, every colour at most its alpha. `out` (optional) gets its pixels and id.
bool ReadPictureFile(const uint8_t *bytes, size_t size, data::Picture *out, std::wstring *why = nullptr);
// The ids of the pictures `block` names ("picture#..." strings), at any depth.
void PicturesIn(const expr::Value &block, std::set<uint64_t> *ids);
// Keeps a picture `component`'s backend sent: `bytes` as above, `id` the id it says it has (it must be
// the pixels' own). Within kMaxPictures and kMaxPicturePixels, after letting go of those nothing
// names; false, with `why`, when it is refused. `systemOnly` as for WriteBlock.
bool KeepPicture(const std::wstring &component, const std::string &bytes, uint64_t id, bool systemOnly, std::wstring *why = nullptr);
// Deletes `component`'s pictures that neither `store` nor `priv` names and that are older than
// `grace` seconds.
void CollectPictures(const std::wstring &component, const expr::Value &store, const expr::Value &priv, double grace = kPictureGrace);
// The picture `id` of `component` as kept (an administrators' file, read with ReadPictureFile); false
// when there is none or it is not one.
bool LoadPicture(const std::wstring &component, uint64_t id, data::Picture *out, std::wstring *why = nullptr);
// The same in a folder of one's own rather than a component's (the parser's development session keeps
// the pictures of the component it runs in its own folder): plain files, the same reader, the same limits and the same
// letting go. KeepPictureIn lets go of what `store` and `priv` no longer name when the limits are
// reached; LoadPictureFrom reads a file of that folder with ReadPictureFile, checking its id, without
// asking whose it is.
bool KeepPictureIn(const std::wstring &dir, const std::string &bytes, uint64_t id, const expr::Value &store, const expr::Value &priv,
                   std::wstring *why = nullptr);
void CollectPicturesIn(const std::wstring &dir, const expr::Value &store, const expr::Value &priv, double grace = kPictureGrace);
bool LoadPictureFrom(const std::wstring &dir, uint64_t id, data::Picture *out, std::wstring *why = nullptr);
// How many pictures `dir` holds and their pixels, all told.
void PicturesKeptIn(const std::wstring &dir, size_t *count, uint64_t *pixels);

}  // namespace animelogon::componentdata
