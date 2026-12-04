// The messages around a format 2 component's backend, in one strict binary form read only by the
// decoder here. They go over four links, each a stream of frames (a 4-byte little-endian length,
// then a message of at most kMaxMessage bytes):
//
//   backend.exe <-> its parent (the agent, or the service on the start-up screen), over the two
//                   anonymous pipes the sandbox gives it
//       parent -> host   Start, Instances, Call, Changed, Refused, Push, Stop
//       host -> parent   Ready, Failed, Write, Reply, Log, Timeout, Emit, Stopped, Signal, Picture
//   agent <-> service, over kAgentPipe
//       service -> agent Run, Instances, Uncover, StopAll, Call, Changed, Refused, Push
//       agent -> service Write, Reply, Ready, Strike, Clean, Emit, Signal, Picture
//   overlay <-> service, over kScreenPipe
//       overlay -> service  Cover, Call
//       service -> overlay  Ready, Reply, Store, Signal
//   A Signal is the backend's signal("name", value, placement) for the frontend scripts: `function`
//   the name, values[0] the value, `caller` the placement's id and `text` its theme (both empty: every
//   placement of the component).
//   A Picture is a picture the backend made (picture(), a <fetch type="image">): `bytes` the canonical
//   bitmap its host decoded, `text` its id in 16 hex digits; it goes before the Write that names it.
//
// The network (fetch, ws.connect) goes the agent's way: a backend never touches it, nor the network
// process (fetcher.exe) the backend. The agent relays, naming the component itself:
//       host -> agent       Fetch, WsOpen, WsSend, WsClose   (`id` the backend's own number)
//       agent -> host       Fetched, WsMessage, WsClosed, Secrets
//       service -> agent    Policy (the addresses a component may reach), Secrets
//       agent -> fetcher    Policy, Fetch, WsOpen, WsSend, WsClose, StopAll (a component's backend
//                           ended: its sockets close)
//       fetcher -> agent    Fetched, WsMessage, WsClosed, Log
//
// A message:
//   kind     one byte (Kind)
//   fields   by kind, as Encode writes them: text as a length and UTF-8, numbers as LEB128 or an
//            8-byte double, values (expr.h) as
//              '0' nil | 'T' true | 'F' false | 'N' double | 'S' text | 'X' list count, values,
//              field count, (key, value) by key
//            at most kMaxValueDepth deep.
#pragma once

#include <windows.h>

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/expr.h"

namespace animelogon::backend {

constexpr size_t kMaxMessage = 8ull * 1024 * 1024;
// The most a backend may send in one message: a whole block (1 MiB as the store keeps it), or a picture
// of 1024 x 1024 (4 MiB), and room around it. Its parent reads nothing longer.
constexpr size_t kMaxFromHost = 6ull * 1024 * 1024;
constexpr int kMaxValueDepth = 64;
constexpr size_t kMaxValues = 1000000;  // values in one message, all told
// The agent's link to the service: signed-in people may connect, the service checks it is the
// console's agent. The overlay's: SYSTEM alone.
constexpr const wchar_t *kAgentPipe = L"\\\\.\\pipe\\AnimeLogon.Backend";
constexpr const wchar_t *kAgentPipeSddl = L"D:P(A;;GA;;;SY)(A;;0x12019f;;;IU)";
constexpr const wchar_t *kScreenPipe = L"\\\\.\\pipe\\AnimeLogon.Backend.Screen";
constexpr const wchar_t *kScreenPipeSddl = L"D:P(A;;GA;;;SY)";

enum class Kind : uint8_t {
    // to a host
    Start = 1, Instances = 2, Call = 3, Changed = 4, Refused = 5, Stop = 6,
    // from a host
    Ready = 20, Failed = 21, Write = 22, Reply = 23, Log = 24, Timeout = 25, Stopped = 26,
    // An event the backend sends with Events.<name>(text) (its <namespace>'s): `function` is the
    // event's name, `values` the text alone. Also agent -> service.
    Emit = 27,
    // signal("name", value, placement) for the frontend scripts (see above). Also agent -> service and
    // service -> overlay.
    Signal = 28,
    // A picture the backend made (see above). Also agent -> service.
    Picture = 29,
    // service -> agent
    Run = 40, Uncover = 41, StopAll = 42,
    // agent -> service
    Strike = 50, Clean = 51,
    // overlay <-> service
    Cover = 60, Store = 61,
    // the network: a backend's requests and what comes back (see the top of this file)
    Fetch = 70, Fetched = 71, WsOpen = 72, WsSend = 73, WsClose = 74, WsMessage = 75, WsClosed = 76,
    Policy = 77, Secrets = 78,
};

// The two blocks of a component's data (the store design): the store its markup reads, and its
// backend's private block.
enum class Block : uint8_t { Store = 0, Private = 1 };
// Who wrote to a block.
enum class Source : uint8_t { Feed = 0, Backend = 1, Screen = 3 };

// A key set to a value, or removed.
struct Change {
    std::wstring key;
    bool remove = false;
    expr::Value value;
};

// One placement of a component on the screen.
struct Instance {
    std::wstring component;  // the component's id
    std::wstring id;         // the instance's id within its theme
    std::wstring theme;      // the theme it is in
    std::wstring display;    // the display it is on (its monitor key)
    std::map<std::wstring, std::wstring> values;  // its settings as settings.ini keeps them
    expr::Value settings;    // the same as the markup reads them (backendhost.h SettingsOf), for a host
};

// A component's secrets the person filled in on the Feed page: id -> value.
using SecretValues = std::map<std::wstring, std::wstring>;

struct Message {
    Kind kind = Kind::Start;
    std::wstring component;   // Run, Call, Changed, Refused, Write, Ready, Strike, Clean, Store; a host's Start
    // Start
    std::wstring name;        // the component's name
    bool locked = false;      // Start, Cover: whose screen it is: a locked person's, or the start-up screen
    std::wstring user;        // Start, Cover: session.user, the person's account name while locked
    std::string source;       // Start: the backend script, UTF-8
    int line = 1;             // Start: the file's line the script starts on
    std::wstring file;        // Start: that file, empty for component.alc (one it imports: "feed.alc")
    std::map<std::string, std::string> modules;  // Start: lib\ modules by require name
    uint64_t memory = 0;      // Start: the script's memory limit in bytes
    int64_t instructions = 0; // Start: a callback's instruction budget
    expr::Value store, priv;  // Start, Run: the blocks as they are
    std::vector<Instance> instances;  // Start, Instances, Run, Cover
    // Call, Reply
    uint64_t id = 0;
    std::wstring function;    // Call: the service function's name
    std::wstring caller;      // Call: the instance that called
    std::vector<expr::Value> values;  // Call: its arguments; Reply: what the function returned
    bool ok = false;          // Reply: it returned; Ready: the backend is up
    std::wstring text;        // Reply: why it failed; Failed, Log, Timeout, Strike, Refused: words
    // Write, Changed, Refused, Store
    Block block = Block::Store;
    Source from = Source::Backend;  // Changed
    std::vector<Change> changes;    // Write, Changed
    expr::Value whole;              // Refused, Store: the block as it is now
    // The network. Fetch, WsOpen: `id` the request's or the socket's number, `text` the address,
    // `values` {options}; WsSend: `id`, `text` what to send; WsClose: `id`. Fetched: `id` and what
    // fetch (or ws.connect) answers, as `values`. WsMessage: `id`, `text` what came. WsClosed: `id`,
    // `text` why. Log from the network process: `component`, `text`.
    bool network = false;              // Start, Run: fetch and ws.connect may reach the network
    SecretValues secrets;              // Start, Run, Secrets: the component's secrets filled in
    // Policy: {allow = {address pattern...}}, the Feed addresses already put in as patterns
    // (netallow.h).
    expr::Value policy;
    // Start, Run: what the script reads as Locale, the lock screen's language and its regional ways
    // (alc::LocaleValue without a component: the sandbox works out `resolved` itself); nil for none.
    expr::Value locale;
    // Start, Run: the clock's format and style (zones::ClockValue), which Time.at writes its words in;
    // nil for the standard format of Locale's language.
    expr::Value clock;
    // Bytes that are not text. Start: component.alc as installed, for its <fetch>es; Picture: the
    // picture as a canonical bitmap (componentdata.h); Fetched: the body of a fetch asked for as
    // binary (its `body` left out of `values`).
    std::string bytes;
};

std::string Encode(const Message &message);
// Reads exactly what Encode writes; false with `why` for anything else.
bool Decode(std::string_view bytes, Message *out, std::wstring *why = nullptr);

// Frames on a byte stream. Blocking; false when the stream broke or broke the rules.
bool WriteFrame(HANDLE handle, const std::string &payload);
bool ReadFrame(HANDLE handle, std::string *payload, size_t max = kMaxMessage);

}  // namespace animelogon::backend
