// Push channels (alc::Channel): how programs in a signed-in person's session hand data to format 2
// components and hear back from them.
//
//   animelogon.exe push <channel> <file.json | ->   reads JSON, sends it to the service, which
//       writes it into the store key every installed component listening on the channel names
//       (`into`), and hands it to their backends while they run (on_push)
//   animelogon.exe listen <channel> [--once]        prints the events components' backends emit on
//       the channel, one JSON line each; events wait in the service until a listener takes them
//
// The command line talks to the AnimeLogon service directly, over kPipeName, which programs in
// signed-in sessions may open. It does not go through the agent: the service checks and keeps
// every push whoever sends it, any program in a person's session may push anyway (the agent adds
// no authority), a push should work while the agent is not running, and the events a backend on
// the start-up screen emits have to wait somewhere that outlives the agent. Nothing goes through
// files, so a program whose writes to AppData Windows redirects into a package's own folder can
// push too.
//
// JSON is read here, in the pushing person's own process, by DecodeJson; the service is handed a
// value in componentdata.h's strict binary form, never JSON. It decodes that with the same strict
// decoder as the store's files, checks the channel name, and writes through the store's one write
// path (componentdata::Apply) with Source::Push: a push only ever reaches the store, never a
// component's private block, and a key that is a Feed module takes only what the module takes.
//
// Messages on the pipe, each one pipe message:
//   client -> service
//     "ALPC" 'P' channel value          a push; value is a block {v = value}, or the empty block
//                                       for JSON null: remove the key
//     "ALPC" 'L' channel once           a listener; once is 0 or 1
//     'A' seq                           a listener has printed event seq
//   service -> client
//     'R' status [why] [count deliveries]   the push's answer (PushAnswer)
//     'H' emitters                       a listener is registered; how many installed components
//                                        emit on the channel
//     'V' seq value                      an event; value is a block {v = value}, empty for none
//     'E' why                            refused
// Texts are a length and UTF-8, counts and seq LEB128, the shortest that writes them; a value is a
// length and componentdata::Serialize's bytes.
#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/componentdata.h"
#include "animelogon/expr.h"

namespace animelogon::channels {

// --- JSON ------------------------------------------------------------------------------------

// The most bytes of JSON a push takes.
constexpr size_t kMaxJsonBytes = 1024 * 1024;
// The deepest arrays and objects nest in it: a store key's value may nest one less than the store.
constexpr int kMaxJsonDepth = componentdata::kMaxDepth - 1;

// Reads RFC 8259 JSON, UTF-8 with or without a byte order mark, into a store value: an array is a
// list, an object a table (keys each once), a number a finite double. `null` alone is read as nil
// (the push removes the key); null anywhere inside is refused, as the store holds no nil. Refused
// too: anything beyond kMaxJsonBytes or kMaxJsonDepth, strings or keys the store would not take
// (componentdata::IsValue), invalid UTF-8, lone surrogates, \u0000, and anything after the value.
bool DecodeJson(std::string_view utf8, expr::Value *out, std::wstring *why = nullptr);
// A store value as JSON on one line, in ASCII alone: every other character is a \u escape, so the
// text reads the same whatever code page the reader assumes. nil is null; a table with keys is an
// object, keys in order; any other table an array; a whole number below 2^53 has no fraction.
std::string EncodeJson(const expr::Value &value);

// --- the pipe --------------------------------------------------------------------------------

constexpr const wchar_t *kPipeName = L"\\\\.\\pipe\\AnimeLogon.Push";
// Signed-in people may connect, read and write; nobody else.
constexpr const wchar_t *kPipeSddl = L"D:P(A;;GA;;;SY)(A;;0x12019f;;;IU)";
// The longest message either way: a value and what goes around it.
constexpr size_t kMaxMessage = componentdata::kMaxBlockBytes + 4096;
// The most connections the service serves at once, listeners included.
constexpr DWORD kMaxConnections = 16;

// A push: the value pushed on `channel`; nil removes the key.
struct Push {
    std::wstring channel;
    expr::Value value;
};
// A listener's first message.
struct Listen {
    std::wstring channel;
    bool once = false;
};

struct Request {
    enum class Kind { Push, Listen } kind = Kind::Push;
    Push push;
    Listen listen;
};
std::string EncodeRequest(const Request &request);
bool DecodeRequest(std::string_view bytes, Request *out, std::wstring *why = nullptr);

// What became of a push for one component listening on its channel.
struct Delivery {
    std::wstring component;  // its id
    std::wstring name;       // its name, as it calls itself
    bool ok = false;
    std::wstring why;        // refused: why, in English
};

enum class PushStatus : uint8_t {
    Delivered = 0,  // `deliveries` says what each listening component did with it
    Nobody = 1,     // no installed component listens on the channel
    TooMany = 2,    // too many pushes on the channel lately (RateLimiter)
    Refused = 3,    // the request itself was refused (`why`)
};
struct PushAnswer {
    PushStatus status = PushStatus::Refused;
    std::wstring why;
    std::vector<Delivery> deliveries;
};
std::string EncodePushAnswer(const PushAnswer &answer);
bool DecodePushAnswer(std::string_view bytes, PushAnswer *out, std::wstring *why = nullptr);

// What the service sends a listener, and what it answers.
struct ServiceMessage {
    enum class Kind { Hello, Event, Refused } kind = Kind::Refused;
    uint64_t emitters = 0;  // Hello
    uint64_t seq = 0;       // Event
    expr::Value value;      // Event: nil for none
    std::wstring why;       // Refused
};
std::string EncodeServiceMessage(const ServiceMessage &message);
bool DecodeServiceMessage(std::string_view bytes, ServiceMessage *out, std::wstring *why = nullptr);
std::string EncodeAck(uint64_t seq);
bool DecodeAck(std::string_view bytes, uint64_t *seq);

// What a push or listen's exit code is (README, format-2.md): see push.cpp in the app.
// push
constexpr int kExitDone = 0;         // every component listening took it; listen --once: an event printed
constexpr int kExitFailed = 1;       // the service could not be reached, or the connection was lost
constexpr int kExitUsage = 2;        // the command line is not as the command takes it
constexpr int kExitBadJson = 3;      // the file could not be read, or is not JSON a push takes
constexpr int kExitNobody = 4;       // no installed component listens on the channel
constexpr int kExitRefused = 5;      // every component listening refused the value
constexpr int kExitPartly = 6;       // some took it, some refused it
constexpr int kExitTooMany = 7;      // too many pushes on the channel lately; try again in a moment
// The exit code for a push's answer.
int ExitCodeOf(const PushAnswer &answer);

// --- installed components' channels ------------------------------------------------------------

// The installed format 2 components and their channels, read again only when a component.alc
// changes (by its last write time and size). Not thread-safe: the service keeps one under a lock.
class Directory {
public:
    struct Entry {
        std::wstring id, name;
        std::vector<alc::Channel> channels;
    };
    // Reads components\ again: entries whose component.alc changed are parsed again, and those
    // gone are dropped.
    void Refresh();
    // The components that declare a channel of `kind` named `name`, by id.
    std::vector<std::pair<const Entry *, const alc::Channel *>> Declaring(alc::Channel::Kind kind, const std::wstring &name) const;
    const Entry *Find(const std::wstring &id) const;

private:
    struct Kept {
        FILETIME written{};
        uint64_t size = 0;
        Entry entry;
        bool format2 = false;
    };
    std::map<std::wstring, Kept> kept_;
};

// Carries out a push against `directory` (refreshed by the caller): every component listening on
// the channel takes it, those with `into` through `write` (its key set to the value, or removed for
// nil, as Source::Push), the rest only being told (`tell`, for their backends). Every component
// that listens gets a Delivery; `tell` is also called for each one that took it with `into`, after
// the write. `write` returns false with why when the store refused it.
using WriteFn = std::function<bool(const std::wstring &component, const componentdata::Write &write, std::wstring *why)>;
using TellFn = std::function<void(const std::wstring &component, const std::wstring &channel, const expr::Value &value)>;
PushAnswer Deliver(const Directory &directory, const Push &push, const WriteFn &write, const TellFn &tell);

// --- limits ----------------------------------------------------------------------------------

// How often one person may push on one channel: kBurst pushes at once, then one every kEvery
// seconds. A token bucket by key; `now` in seconds from any start.
class RateLimiter {
public:
    static constexpr double kBurst = 10;
    static constexpr double kEvery = 1.0;
    bool Take(const std::wstring &key, double now);

private:
    struct Bucket {
        double tokens = kBurst, at = 0;
    };
    std::map<std::wstring, Bucket> buckets_;
};

// The last value each person pushed on each channel, kept while the service runs, for a backend
// starting later (channels.<name>). Only channels a component listens on are kept, kMaxLast values
// and kMaxLastBytes in all, the oldest dropped first.
class LastValues {
public:
    static constexpr size_t kMaxLast = 256;
    static constexpr size_t kMaxLastBytes = 16u * 1024 * 1024;
    // `user` is the person's SID; nil removes what was kept.
    void Keep(const std::wstring &user, const std::wstring &channel, const expr::Value &value);
    // The last value `user` pushed on `channel`; for the start-up screen (`user` empty), the last
    // anybody did. nil for none.
    expr::Value Last(const std::wstring &user, const std::wstring &channel) const;

private:
    struct Kept {
        expr::Value value;
        size_t bytes = 0;
        uint64_t order = 0;
    };
    std::map<std::pair<std::wstring, std::wstring>, Kept> kept_;
    uint64_t order_ = 0;
    size_t bytes_ = 0;
};

// --- events ----------------------------------------------------------------------------------

// The most bytes one event's value takes (componentdata::Serialize of {v = value}).
constexpr size_t kMaxEventBytes = 16 * 1024;
// The most events kept for one person (the start-up screen's count as one person's), and in all.
constexpr size_t kMaxQueued = 256;
constexpr size_t kMaxQueuedBytes = 768 * 1024;

// An event a component's backend emitted, waiting for a listener.
struct Event {
    uint64_t seq = 0;          // given by EventQueue::Add, rising
    std::wstring user;         // the SID of the person whose lock screen emitted it; empty: the start-up screen
    std::wstring channel;
    std::wstring component;    // the component's id
    expr::Value value;         // nil for none
    uint64_t at = 0;           // when, as UTC FILETIME ticks
};

// The events waiting for listeners, oldest first. A listener of `user` takes events of that user
// and of the start-up screen, each by one listener only: Next skips those already handed to a
// listener that has not printed them yet (`busy`), and Remove takes one away once printed. Kept
// in a file between runs of the service (ToBlock, FromBlock).
class EventQueue {
public:
    // Adds `event` with the next seq; false with why when its value is too large. The oldest of its
    // person's events, then the oldest of all, go when the limits are passed.
    bool Add(Event event, std::wstring *why = nullptr);
    const Event *Next(const std::wstring &user, const std::wstring &channel, const std::set<uint64_t> &busy) const;
    bool Remove(uint64_t seq);
    size_t size() const { return events_.size(); }
    const std::vector<Event> &events() const { return events_; }

    // The queue as a store block, and back; FromBlock refuses a block that is not one ToBlock wrote.
    expr::Value ToBlock() const;
    static bool FromBlock(const expr::Value &block, EventQueue *out, std::wstring *why = nullptr);

private:
    std::vector<Event> events_;
    uint64_t next_ = 1;
    size_t bytes_ = 0;
};

// %ProgramData%\AnimeLogon\events.data: the queue, readable by SYSTEM alone (componentdata::kFileSddl).
std::wstring EventsPath();

}  // namespace animelogon::channels
