// Namespaces (alc::Namespace): how programs in a signed-in person's session call format 2 components'
// backends and hear back from them, always in text.
//
//   animelogon.exe call <namespace> <action> <text | ->   sends the text (from standard input for
//       -) to the service, which hands it to the handler of the installed component whose namespace
//       it is, while that component's backend runs, and prints the handler's answer. A call made
//       while it does not run is answered so at once: nothing waits for a backend to start.
//   animelogon.exe listen <namespace> <event> [--once]     prints each text the component's backend
//       sends with Events.<event>(text), as one JSON string a line; events wait in the service
//       until a listener takes them
//
// The command line talks to the AnimeLogon service directly, over kPipeName, which programs in
// signed-in sessions may open. It does not go through the agent: the service checks every call
// whoever makes it, any program in a person's session may call anyway (the agent adds no
// authority), and the events a backend on the start-up screen sends have to wait somewhere that
// outlives the agent. Nothing goes through files, so a program whose writes to AppData Windows
// redirects into a package's own folder can call too.
//
// Messages on the pipe, each one pipe message:
//   client -> service
//     "ALPC" 'C' namespace action text   a call
//     "ALPC" 'L' channel once            a listener of the channel <namespace>.<event>; once is 0 or 1
//     'A' seq                            a listener has printed event seq
//   service -> client
//     'R' status [text]                  the call's answer (CallAnswer)
//     'H' emitters                       a listener is registered; 1 when an installed component
//                                        sends the event, else 0
//     'V' seq value                      an event; value is a block {v = text}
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

// A store value as JSON on one line, in ASCII alone: every other character is a \u escape, so the
// text reads the same whatever code page the reader assumes. nil is null; a table with keys is an
// object, keys in order; any other table an array; a whole number below 2^53 has no fraction.
std::string EncodeJson(const expr::Value &value);

// --- the pipe --------------------------------------------------------------------------------

constexpr const wchar_t *kPipeName = L"\\\\.\\pipe\\AnimeLogon.Calls";
// Signed-in people may connect, read and write; nobody else. They may not make an instance of the
// pipe of their own, which a program of somebody else's could connect to in the service's place:
// that right, FILE_CREATE_PIPE_INSTANCE (the bit FILE_APPEND_DATA is on a file), is left out of
// what they are given. A program connecting may still ask for GENERIC_WRITE, which includes the
// bit: Windows does not count it when a program connects to a pipe.
constexpr const wchar_t *kPipeSddl = L"D:P(A;;GA;;;SY)(A;;0x12019b;;;IU)";
// The longest message either way: a value and what goes around it.
constexpr size_t kMaxMessage = componentdata::kMaxBlockBytes + 4096;
// The most connections the service serves at once, listeners included.
constexpr DWORD kMaxConnections = 16;

// The most a call's text and its answer take, in UTF-8 bytes.
constexpr size_t kMaxText = 64 * 1024;

// A call of `action` in `space` (a namespace's name), with its text.
struct Call {
    std::wstring space, action;
    std::wstring text;
};
// A listener's first message: the event's channel is "<namespace>.<event>".
struct Listen {
    std::wstring channel;
    bool once = false;
};
// The channel of `event` in `space`, and back: false when `channel` is not one.
std::wstring ChannelOf(const std::wstring &space, const std::wstring &event);
bool IsChannel(const std::wstring &channel);

struct Request {
    enum class Kind { Call, Listen } kind = Kind::Call;
    Call call;
    Listen listen;
};
std::string EncodeRequest(const Request &request);
bool DecodeRequest(std::string_view bytes, Request *out, std::wstring *why = nullptr);

enum class CallStatus : uint8_t {
    Answered = 0,    // `text` is the handler's answer
    Failed = 1,      // the handler failed: `text` says why
    NotRunning = 2,  // the component's backend is not running now
    Nobody = 3,      // no installed component has the namespace, or its namespace has no such action
    TooMany = 4,     // too many calls of the namespace lately (RateLimiter)
    Timeout = 5,     // the backend did not answer in time
    Refused = 6,     // the request itself was refused (`text` says why)
};
struct CallAnswer {
    CallStatus status = CallStatus::Refused;
    std::wstring text;
};
std::string EncodeCallAnswer(const CallAnswer &answer);
bool DecodeCallAnswer(std::string_view bytes, CallAnswer *out, std::wstring *why = nullptr);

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

// What a call or listen's exit code is (documentation/command-line.md, format-2.md): see callcli.cpp in the app.
constexpr int kExitDone = 0;        // the handler answered; listen --once: an event printed
constexpr int kExitFailed = 1;      // the service could not be reached, or the connection was lost
constexpr int kExitUsage = 2;       // the command line is not as the command takes it
constexpr int kExitBadText = 3;     // the text could not be read, or is longer than kMaxText
constexpr int kExitNobody = 4;      // no installed component has the namespace or the action
constexpr int kExitHandler = 5;     // the handler failed, and said why
constexpr int kExitNotRunning = 6;  // the component's backend is not running now; try again later
constexpr int kExitTooMany = 7;     // too many calls of the namespace lately; try again in a moment
constexpr int kExitTimeout = 8;     // the backend did not answer in time
// The exit code for a call's answer.
int ExitCodeOf(const CallAnswer &answer);

// --- installed components' namespaces ----------------------------------------------------------

// The installed format 2 components and the built-in ones, and their namespaces; an installed one is
// read again only when its component.alc changes (by its last write time and size), a built-in one
// once. Not thread-safe: the service keeps one under a lock.
class Directory {
public:
    struct Entry {
        std::wstring id, name;
        alc::Namespace space;
    };
    // Reads components\ again: entries whose component.alc changed are parsed again, and those
    // gone are dropped. The built-in components are read from their sources as built in.
    void Refresh();
    // The component whose namespace `space` is, or null.
    const Entry *Owner(const std::wstring &space) const;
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

// --- limits ----------------------------------------------------------------------------------

// How often one person may call one namespace, or one component send events: kBurst at once, then
// one every kEvery seconds. A token bucket by key; `now` in seconds from any start.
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

// --- events ----------------------------------------------------------------------------------

// The most bytes one event's value takes (componentdata::Serialize of {v = text}).
constexpr size_t kMaxEventBytes = 16 * 1024;
// The most events kept for one person (the start-up screen's count as one person's), and in all.
constexpr size_t kMaxQueued = 256;
constexpr size_t kMaxQueuedBytes = 768 * 1024;

// An event a component's backend sent (Events.<name>), waiting for a listener.
struct Event {
    uint64_t seq = 0;          // given by EventQueue::Add, rising
    std::wstring user;         // the SID of the person whose lock screen sent it; empty: the start-up screen
    std::wstring channel;      // <namespace>.<event>
    std::wstring component;    // the component's id
    expr::Value value;         // its text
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
