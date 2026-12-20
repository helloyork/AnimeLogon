// The messages between the lock screen (the overlay, which runs as SYSTEM) and a format 2 component's
// frontend sandbox (frontend.exe), over the two anonymous pipes the sandbox gives it, each a stream of
// frames (backendwire.h's WriteFrame and ReadFrame: a 4-byte length, then a message). One frontend
// process runs every placement of one component on the screen, each in a Lua state of its own; a
// message about one placement names it by `instance`, the overlay's index for it.
//
//   overlay -> host   Start (the script, the placements, the store and the data as they are), Add
//                     (more placements), Event (a function of the script a <button>'s handler or a
//                     key its <permissions> declares calls), Bind (a <slider> on one of its
//                     variables), Store, Data, Session, Ready, Reply (a backend call's answer), Signal
//                     (from the backend), Remove (a placement leaves, the others go on), Stop
//   host -> overlay   Up, Failed, Vars (the globals the markup reads, as changed), Keep (its <var>
//                     variables, as changed), Call (of the backend), Act (a built-in method's action,
//                     which the overlay checks again), Write (keys of the Feed and the Store
//                     it set, which the overlay hands to the service), Log, Timeout, Removed
//                     (nothing more comes from that placement), Stopped
//
// The overlay decodes what a host sends with this decoder alone, strictly: one kind of message from
// the second list, every field in its place, values no deeper than kMaxValueDepth and no more than
// kMaxValues of them, no byte left over. Anything else and the host is ended.
//
// A message:
//   kind     one byte (Kind)
//   fields   every field of Message in the order Encode writes them: text as a length and UTF-8,
//            numbers as LEB128 written as short as they go (or an 8-byte finite double), values
//            (expr.h) as '0' nil | 'T' true | 'F' false | 'N' double | 'S' text | 'X' list count,
//            values, field count, (key, value) by key in ascending order
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/expr.h"

namespace animelogon::front {

// From the overlay: the script, its lib\ modules and the store (a megabyte) with room to spare.
constexpr size_t kMaxToHost = 8ull * 1024 * 1024;
// From a host: one message at most this long, or it is ended.
constexpr size_t kMaxFromHost = 1024 * 1024 + 64 * 1024;
constexpr int kMaxValueDepth = 20;      // a script's own tables go 16 deep (luaenv::kMaxDepth)
constexpr size_t kMaxValues = 200000;   // values in one message, all told
constexpr size_t kMaxNames = 64;        // names a placement's markup watches
constexpr size_t kMaxText = 4096;       // characters of one message's words

enum class Kind : uint8_t {
    // overlay -> host
    Start = 1, Add = 2, Event = 3, Bind = 5, Store = 6, Data = 7, Session = 8, Ready = 9, Reply = 10, Signal = 11, Stop = 12,
    Remove = 13,
    // host -> overlay
    Up = 30, Failed = 31, Vars = 32, Keep = 33, Call = 35, Act = 36, Log = 37, Timeout = 38, Stopped = 39, Write = 40,
    Removed = 41,
};
// Whether a host may send a message of `kind`.
bool FromHost(Kind kind);

// A global set to a value, or gone (nil).
struct Change {
    std::wstring name;
    bool remove = false;
    expr::Value value;
};

// One placement's script, as Start and Add carry it.
struct PlacementScript {
    uint32_t instance = 0;           // the overlay's index for it
    std::vector<std::wstring> watch; // the globals its markup reads (alc::Component::variables)
    expr::Value settings;            // its settings as its markup reads them, a table
    expr::Value kept;                // what its keep() kept last time, a table by name
};

struct Message {
    Kind kind = Kind::Start;
    uint32_t instance = 0;           // the placement a message is about
    bool all = false;                // Signal: for every placement
    // Start
    std::wstring component, name;    // the component's id and name
    std::string source;              // the frontend script, UTF-8
    std::string alc;                 // Start: the component's component.alc as read, imports in place, read again in the sandbox
    int line = 1;                    // the file's line it starts on
    std::wstring file;               // that file: empty for component.alc, or one it imports
    std::map<std::string, std::string> modules;  // lib\ modules by require name
    uint64_t memory = 0;             // each placement's memory limit in bytes
    int64_t instructions = 0;        // a callback's instruction budget
    std::vector<PlacementScript> placements;  // Start, Add
    expr::Value store;               // Start, Store: the component's store block
    expr::Value data;                // Start, Data: what the script reads as data (alc::DataOf)
    bool locked = false;             // Start, Session: a locked person's screen, or the start-up screen
    std::wstring user;               // Start, Session: session.user while locked
    bool ready = false;              // Start, Ready: service.ready
    // Start: what the script reads as Locale, the lock screen's language and its regional ways
    // (alc::LocaleValue without a component: the sandbox works out `resolved` itself); nil for none.
    expr::Value locale;
    // Start: the clock's format and style (zones::ClockValue), which Time.at writes its words in; nil
    // for the standard format of Locale's language.
    expr::Value clock;
    // Event: the function; Key: the key; Bind: the variable; Signal: its name; Call: the backend's
    // function; Act: the action; Reply: why it failed; Failed, Log, Timeout: words.
    std::wstring text;
    uint64_t token = 0;              // Call, Reply
    bool ok = false;                 // Reply
    std::vector<expr::Value> values; // Event, Call: arguments; Reply: what it returned; Bind, Signal: the value
    std::vector<Change> changes;     // Vars, Keep; Write: the keys of the store block the script set
};

std::string Encode(const Message &message);
// Reads exactly what Encode writes; false with `why` for anything else.
bool Decode(std::string_view bytes, Message *out, std::wstring *why = nullptr);

}  // namespace animelogon::front
