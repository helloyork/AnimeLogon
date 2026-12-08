// How a scene being made reaches the renderer that is drawing it: a ring of records in the section
// scene.exe is given as its input, which the parent writes and the renderer only reads. The renderer
// says in its status how far it has read (protocol.h Status::taken), and the parent writes no further
// than that.
//
// - A record is a fixed header and up to kMaxPayload bytes. It holds no pointers; its lengths are
//   checked against the ring before anything is read by them.
// - What belongs together is one group: the parent publishes it whole, by moving `written` once every
//   byte of it is in place, and the renderer draws nothing between two records of one group. A parent
//   that dies while writing leaves nothing half written to read.
// - Pictures and masks are textures the parent numbers. A new one is made and filled over several
//   groups while the old picture goes on being drawn; a document then names the ones it shows.
#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include "animelogon/scenegraph.h"

namespace animelogon::scene::ipc {

enum class UpdateKind : uint32_t {
    Pass = 0,  // nothing: room left at the ring's end, or an update with nothing to send
    Make = 1,  // texture `texture`, `width` x `height`, a mask when `mask`
    Fill = 2,  // the payload's rows into its x, y, width, height: 4 bytes a pixel (B G R A, straight), or 1 for a mask
    Drop = 3,  // the texture, or the rig, is not needed any more
    Show = 4,  // a document: `bindings` bytes naming its pictures' textures, then scene.xml
    Rig = 5,   // the payload is a rig's file, numbered as textures are
};
struct UpdateRecord {
    UpdateKind kind = UpdateKind::Pass;
    uint32_t bytes = 0;     // of payload after this header
    uint32_t more = 0;      // the next record belongs to the same group
    LONG revision = 0;      // the update a group completes, on its last record; 0 for none
    uint32_t texture = 0, mask = 0;
    int32_t x = 0, y = 0, width = 0, height = 0;
    uint32_t bindings = 0;
    uint32_t unused[5]{};
};
// Records start at multiples of their header's size, so a header is never cut by the ring's end.
static_assert(sizeof(UpdateRecord) == 64);
constexpr size_t kRing = 64 * 1024 * 1024;
constexpr size_t kMaxPayload = 16 * 1024 * 1024;
struct UpdateSection {
    volatile LONG64 written = 0;  // bytes ever written; the ring holds the last kRing of them
    uint8_t unused[56]{};
    uint8_t ring[kRing];
};

// The parent's side.
class UpdateWriter {
public:
    explicit UpdateWriter(UpdateSection *section) : section_(section) {}
    // How far the renderer says it has read. False when that cannot be: less than before, or more
    // than was written.
    bool Taken(LONG64 taken);
    // Whether a group of `payload` bytes in records of at most kMaxPayload surely has room now.
    bool Room(size_t payload) const;
    // Adds a record to the group being made: where its payload goes, or null when the ring has no
    // room for it now, which gives up the whole group.
    uint8_t *Add(const UpdateRecord &record);
    // Hands the group over.
    void Publish();
    bool Unread() const { return taken_ != written_; }

private:
    void Cancel();
    UpdateSection *section_;
    LONG64 written_ = 0, taken_ = 0, next_ = 0;
    UpdateRecord *last_ = nullptr;
};

// The renderer's side.
class UpdateReader {
public:
    enum class Result { None, Record, Broken };
    explicit UpdateReader(const UpdateSection *section) : section_(section) {}
    // The next record, copied, and its payload, which stays as it is until taken() is reported.
    Result Next(UpdateRecord *record, const uint8_t **payload);
    LONG64 taken() const { return taken_; }

private:
    const UpdateSection *section_;
    LONG64 taken_ = 0;
};

// A document's pictures, masks and rigs: asset id to number, as Show carries them.
using Bindings = std::map<std::wstring, uint32_t>;
std::string WriteBindings(const Bindings &bindings);
bool ReadBindings(std::string_view text, Bindings *out);

// The most video memory a live scene's pictures and masks may take together, uncompressed with their
// mipmaps: some twenty of 3840 x 2160, or five of 8192 x 4608. While another state takes its place,
// the pictures of both are there. Windows counts them in the process's own memory, which its job
// holds to kLiveMemory: both states', and what effects, frames and pictures on their way need.
constexpr uint64_t kMaxLiveBytes = 1ull << 30, kLiveMemory = 3ull << 30;
uint64_t LiveBytes(int width, int height, bool mask);
// Whether a live scene can show a document: its files are pictures, masks and rigs (a sound is not drawn).
// Frame sequences, videos, Lottie animations and shaders are not part of a draft.
bool CheckLive(const scenegraph::Document &document, std::wstring *why);

}  // namespace animelogon::scene::ipc
