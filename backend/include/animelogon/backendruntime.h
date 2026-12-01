// A format 2 component's backend as it runs inside backend.exe: its script (<script lang="lua"
// context="service">) in a luaenv State, with the API the script gets, driven by the messages its
// parent sends (backendwire.h) and the clock. It has no window, no files and no network; it only
// answers its parent.
//
// What the script gets (beside luaenv.h's libraries):
//   Feed, Store, Private the component's data, plain tables: Feed the store block's keys its Feed
//                        modules fill, Store the block's other keys, Private its private block. At
//                        the end of each run of the script (a handler finishing, or waiting) what
//                        changed in them is sent to the parent as a Write, key by key; the service
//                        checks and keeps it.
//   Instances            the component's placements on the screen: {id, theme, display, settings}
//   onInstances(fn)      fn(Instances) when they change
//   Service.<name>       functions the markup calls: function Service.finish(i, caller) ... end;
//                        what it returns is the answer, `return nil, "why"` a failure. `caller` is
//                        the placement that called ({id, theme, display, settings}) or nil.
//   every(s, fn), after(s, fn)   fn every s seconds, or once after s seconds (s at least 1)
//   onChange(fn)         fn(keys, from) when the Feed page or a push channel changed the store while
//                        the backend runs; `from` is "feed" or "push"
//   onStop(fn)           fn() as the backend ends; it has 5 seconds
//   on_push("name", fn)  fn(value, name) for each value pushed on the channel `name` while the
//                        backend runs (a channel it declares with <channel listen>); a push that
//                        goes into the store reaches onChange first, as "push"
//   channels             the last value pushed on each channel it listens on, by name: those the
//                        locked person pushed since the computer started (on the start-up screen,
//                        the last anybody pushed), kept up as pushes arrive
//   emit("name", value)  sends an event on `name` (a channel it declares with <channel emit>), which
//                        waits in the service for a program listening to it (animelogon.exe
//                        listen); goes out after what the same run wrote to the store
//   Session              {state = "locked" | "startup", user = the person's account name or nil}
//   json.decode/encode, xml.decode, rss.decode, ics.decode   (luaenv.h)
//   picture(bytes [, side])   decodes an image's bytes (a fetch with binary = true) here, in the
//                        sandbox, as an imported image is decoded (image.h DecodeImage), at most `side`
//                        pixels on its longer side (512; 16 to 1024): "picture#<id>", width, height,
//                        a value the store keeps and an <image src> shows; or nil, why. Its pixels go
//                        to the parent as a Picture, before the run's writes.
//   secret               {<id> = true} for each of the component's secrets filled in; never a value
//   fetch(url, options)  an HTTP request, waiting for the answer: {ok, status, headers, body, url},
//                        the body as bytes when options.binary is true,
//                        or nil, why, detail. Only while the parent says the backend may use the
//                        network (Start's network: a lock screen, the setting on); otherwise nil,
//                        "offline" at once, as always on the start-up screen. The request goes to
//                        the parent as a Fetch; the network process checks and sends it.
//   ws.connect(url, options)  a WebSocket, waiting until it is open: a connection with :send(text),
//                        :close(), :on_message(fn(text)), :on_close(fn(why)); or nil, why, detail
//   signal(name, value, placement)   a one-time word to the frontend scripts (frontruntime.h's
//                        on_signal): to the placement given (one of Instances, or its id), or to every
//                        placement of the component without one; at most kMaxSignalsPerSecond a second
//
// A component with <fetch>es (alc.h) runs AnimeLogon's own program for them first
// (backend/src/sources.cpp) in the same state, then its own script, if any: one backend for both.
//
// What may go wrong with a request is the network process's to say (backend/src/fetcher.cpp); here
// only the shape of the arguments is looked at.
//
// Every handler runs in a coroutine of its own with its own instruction budget, so a handler that
// waits (fetch, later) holds nothing else up. A handler over its budget is abandoned (Timeout); one
// that fails is logged, and a call it was answering fails with "error".
#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/backendwire.h"
#include "animelogon/luaenv.h"

namespace animelogon::backend {

// The most of each kind of thing a script may set up.
constexpr size_t kMaxTimers = 256;
constexpr size_t kMaxHandlers = 32;  // on_change, on_instances, on_stop: each
constexpr size_t kMaxReturns = 16;   // values a service function answers with
constexpr size_t kMaxWaiting = 256;  // handlers waiting at once
constexpr size_t kMaxEmits = 16;     // events one run of the script emits
constexpr double kShortestTimer = 1.0;
constexpr int kMaxLogLines = 100;    // lines one run may print
constexpr size_t kMaxSockets = 8;          // WebSockets one backend has open at once
constexpr size_t kMaxSocketBacklog = 64;   // messages kept for a socket until it has on_message
constexpr int kMaxSignalsPerSecond = 20;
constexpr size_t kMaxSignalBytes = 64 * 1024;  // a signal as its message is written
constexpr int kMaxPicturesPerRun = 24;         // pictures one run of the script makes
constexpr uint64_t kMaxPictureSourcePixels = 24ull * 1024 * 1024;  // an image's pixels before it is made smaller

class Runtime {
public:
    // `send` gets every message for the parent, in order. `clock` gives seconds from any start
    // (tests give their own); by default the machine's steady clock.
    explicit Runtime(std::function<void(const Message &)> send, std::function<double()> clock = {});
    ~Runtime();
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;

    // A Start message: makes the state and runs the script once. Sends Ready and returns true, or
    // sends Failed (it does not compile, or its first run fails) and returns false.
    bool Start(const Message &start);
    // Instances, Call, Changed or Refused.
    void Take(const Message &message);
    // Runs what is due: timers, and handlers whose wait is over.
    void Advance();
    // Seconds until the next timer is due; negative when none is.
    double Due() const;
    // Runs the on_stop handlers, then sends Stopped.
    void Stop();

    // A function `name` the script may call that waits: `begin` gets a token and the arguments,
    // and the handler waits until Finish(token, results). Only from a handler, not a coroutine
    // of the script's own. (The network will be such a function.)
    void AddWaiting(const char *name, std::function<void(uint64_t token, const std::vector<expr::Value> &args)> begin);
    void Finish(uint64_t token, const std::vector<expr::Value> &results);

    // For a watchdog on another thread: GetTickCount64 when the script started running, 0 while it
    // is not running; and the state, to Interrupt it.
    const std::atomic<ULONGLONG> &busy() const { return busy_; }
    luaenv::State *state() { return state_.get(); }
    bool started() const { return started_; }

    // The blocks as the runtime believes the service has them (tests).
    const expr::Value &Snapshot(Block block) const { return block == Block::Store ? store_ : priv_; }

private:
    struct Task;
    enum class What { Main, Call, Timer, Change, Instances, Stop, Push, Socket };

    struct Timer {
        uint64_t id = 0;
        double due = 0, period = 0;  // period 0: once
        int ref = 0;                 // the function
    };

    // Starts a handler: `push` pushes its function and arguments and says how many arguments, or
    // -1 when there is nothing to run. False when it did not start.
    bool Run(What what, uint64_t call, const std::function<int(lua_State *)> &push);
    void Step(Task *task, int args);
    void End(Task *task);
    void Flush();
    void FlushBlock(Block block);
    void SetBlock(Block block, const expr::Value &whole);
    // Which part of the store block a key is in: a Feed module's, the Store's, or a <fetch>'s (what
    // AnimeLogon's program for them writes, never a script of the author's).
    enum class Part { Feed, Store, Fetch };
    Part PartOf(const std::wstring &key) const;
    // The tables a block is to the script, each with its part: the Feed's, the Store's and the
    // fetches' (registry references) for the store block; LUA_NOREF for Private, a plain global.
    std::vector<std::pair<int, Part>> Tables(Block block) const;
    // The store block as the scripts read it, its parts together: alc::SplitStore's defaults in, keys
    // nothing declares left out, the fetches' entries as they are. The block itself without a
    // component.alc.
    expr::Value View(const expr::Value &block) const;
    // Whether `key` of `part` may be set to `value` (null: nil), as the component declares; `why`
    // when not.
    bool CheckWrite(Part part, const std::wstring &key, const expr::Value *value, std::wstring *why) const;
    // Sets the globals of the fetches' results, each by its id, and Fetch, from the store block.
    void SetFetches();
    void SetInstances(const std::vector<Instance> &instances);
    void PushInstance(lua_State *L, const Instance &i);
    void Log(const std::string &line);
    void OpenApi();
    void Handlers(std::vector<int> &list, What what, const std::function<int(lua_State *)> &push);

    int AddTimerFrom(lua_State *L, bool repeat);
    int AddHandler(lua_State *L, std::vector<int> &list, const char *name);
    static int Every(lua_State *L);
    static int After(lua_State *L);
    static int OnChange(lua_State *L);
    static int OnInstances(lua_State *L);
    static int OnStop(lua_State *L);
    static int OnPush(lua_State *L);
    static int Emit(lua_State *L);
    static int Offline(lua_State *L);
    static int Picture(lua_State *L);
    static int Requests(lua_State *L);
    static int Fits(lua_State *L);
    static int FetchOf(lua_State *L);
    static int Waiting(lua_State *L);
    static int Signal(lua_State *L);
    static Runtime *Of(lua_State *L);

    std::function<void(const Message &)> send_;
    std::function<double()> clock_;
    std::unique_ptr<luaenv::State> state_;
    int64_t instructions_ = luaenv::kDefaultInstructions;
    bool started_ = false;
    std::wstring component_;
    bool locked_ = false;
    std::wstring user_;
    std::wstring mainError_;  // why the script's first run failed, empty while it has not
    expr::Value store_, priv_;  // as the service has them
    std::map<std::wstring, std::wstring> unkept_;  // keys that could not be sent, and why (logged once)
    std::vector<Instance> instances_;
    std::vector<Timer> timers_;
    uint64_t timerId_ = 0;
    std::vector<int> onChange_, onInstances_, onStop_;
    // Push channels: handlers by the channel they listen to, the channels it declares, and the
    // events this run emitted, sent once its writes have gone.
    std::map<std::string, std::vector<int>> onPush_;
    size_t pushHandlers_ = 0;
    std::set<std::string> listens_, emits_;
    std::vector<Message> emitted_;
    std::map<lua_State *, std::unique_ptr<Task>> tasks_;
    std::map<uint64_t, Task *> waiting_;
    std::map<uint64_t, std::vector<expr::Value>> finished_;
    uint64_t token_ = 0;
    std::vector<std::unique_ptr<std::function<void(uint64_t, const std::vector<expr::Value> &)>>> waits_;
    std::atomic<ULONGLONG> busy_{0};
    // Declared sources (alc.h), from the component.alc its Start carried; the pictures this run made,
    // sent before its writes.
    std::vector<alc::Source> sources_;
    // The component as its component.alc reads, when its Start carried it; and the Feed's and the
    // Store's tables with the checks of their writes.
    std::optional<alc::Component> decl_;
    int feedRef_ = -2, storeRef_ = -2, fetchRef_ = -2;  // LUA_NOREF until OpenApi
    luaenv::WriteCheck feedCheck_, storeCheck_, fetchCheck_;
    std::vector<Message> pictures_;
    int madePictures_ = 0;
    bool StartSources();
    int logged_ = 0;  // lines printed in the run going on

    // --- the network (fetch, ws.connect) -------------------------------------------------------
    // A WebSocket by its number (the token its opening waited for): open once the parent said so,
    // with the handlers the script gave it (registry references; 0 none) and what came before it had
    // an on_message.
    struct Socket {
        bool open = false;
        int onMessage = 0, onClose = 0;
        std::vector<std::wstring> backlog;
    };
    void OpenNetwork();
    void SetSecrets(const std::vector<std::wstring> &names);
    void TakeNetwork(const Message &message);
    void Deliver();  // backlogs of sockets that have an on_message now
    void Forget(uint64_t socket);
    void PushWaiting(lua_State *L, std::function<void(uint64_t, const std::vector<expr::Value> &)> begin);
    static int SocketSend(lua_State *L);
    static int SocketClose(lua_State *L);
    static int SocketOn(lua_State *L);
    bool network_ = false;
    std::vector<std::wstring> secrets_;
    std::map<uint64_t, Socket> sockets_;
    // Fetches asked for as binary, by token, and the bodies that came for them until they are handed on.
    std::set<uint64_t> binary_;
    std::map<uint64_t, std::string> bodies_;
    double signalsSince_ = 0;  // the second signals are counted in, and how many so far
    int signalled_ = 0;
    std::vector<Message> signals_;  // signals of the run going on, sent as it ends
};

}  // namespace animelogon::backend
