// component_dev's screen without its window: a format 2 component from a folder of its author's,
// with its backend and frontend scripts run as AnimeLogon runs them -- backend.exe and frontend.exe
// in their sandboxes, its requests through the network process (fetcher.exe) with the same network
// list and secret substitution -- but on the author's own desktop, from their own token, as a tool
// rather than a lock screen. Its declared sources run as on a lock screen too, in the same backend.
// Nothing here is installed or reaches AnimeLogon's own data: the component's store, the pictures its
// backend makes, what its frontend keeps, the crash counts and the secrets entered for development all
// live in the tool's own folder for the component (Options::scratch).
//
// What it pretends, at a click (Situation): the sign-in screen at startup or a person's lock screen;
// the backend not there (never started: service.ready false, every call "unavailable"); the machine
// off the network (every request fails). Besides those it fills in the Feed modules as the Feed page
// would, pushes on the channels the component listens to as a program would, edits the store, empties
// it, and keeps a log of everything the scripts print and do: each call with how long its answer took,
// each request with its outcome -- sent, or refused by the network list -- and what the screen would
// do for the actions it is asked.
#pragma once

#include <windows.h>

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/backendhost.h"
#include "animelogon/componentdata.h"
#include "animelogon/componentimages.h"
#include "animelogon/data.h"
#include "animelogon/fronthost.h"
#include "animelogon/netclient.h"
#include "press.h"

namespace animelogon::devtool {

// The placement the tool shows, as its scripts see it (instances, the caller of a call).
constexpr const wchar_t *kInstance = L"dev";
constexpr const wchar_t *kTheme = L"component_dev";
constexpr const wchar_t *kDisplay = L"display1";
// The most lines and records kept; older ones are let go.
constexpr size_t kMaxLog = 20000;
constexpr size_t kMaxRecords = 2000;

// Who is at the screen, and what is made to go wrong.
struct Situation {
    bool locked = true;        // a person's lock screen; false: the sign-in screen at startup
    bool backendDown = false;  // the backend is not run: service.ready is false, calls "unavailable"
    bool networkOff = false;   // the machine has no network: each request fails, network.* says none
    bool operator==(const Situation &o) const { return locked == o.locked && backendDown == o.backendDown && networkOff == o.networkOff; }
};

// A line of the log: what a script printed, or (notable) what the tool, a sandbox's parent or the
// network process said, or what the screen would do.
struct LogLine {
    uint64_t seq = 0;
    double at = 0;          // seconds since the tool started
    std::wstring source;    // backend, frontend, network, screen, push, tool
    std::wstring text;
    bool notable = false;
};

// A call of the backend: from a button (its key) or the frontend script, its arguments and answer as
// JSON, and how long the answer took.
struct CallRecord {
    uint64_t seq = 0, rev = 0;
    std::wstring function, from, args;
    double started = 0, ended = -1;
    bool ok = false;
    std::wstring answer;  // the values returned, or why it failed
};

// A request the backend made: fetch, or ws.connect's opening; a declared source's fetch too.
struct RequestRecord {
    uint64_t seq = 0, rev = 0;
    std::wstring kind, method, url;  // url as the script wrote it, {secret.x} and all
    std::wstring source;   // the declared source it is for (its id), when it is one's
    bool binary = false;   // fetch(url, {binary = true}): the body comes back as bytes
    double started = 0, ended = -1;
    std::wstring outcome;  // "" while waiting; ok, or fetch's reason: blocked, secret, invalid, failed, timeout, too large, offline
    int status = 0;        // ok: the HTTP status
    size_t bytes = 0;      // ok: the body's size (a text body's in UTF-8)
    std::wstring detail;   // a failure's words
};

class DevHost {
public:
    struct Options {
        std::wstring folder;     // the component's own folder: component.alc, its assets and lib modules
        std::wstring scratch;    // the tool's folder for it, made if missing
        std::wstring user;       // session.user on a lock screen; the account's name by default
        std::map<std::wstring, std::wstring> values;  // its settings, by id, as a theme would give them
        Situation situation;
        LottieBaker lottie;      // draws its Lottie images; none: they are not drawn
        std::wstring programs;   // where backend.exe, frontend.exe and fetcher.exe are; beside this program by default
        std::function<void(const LogLine &)> echo;  // each line as it is logged
        // Answers the backend's requests (Fetch, WsOpen) in place of the network process, which is
        // then never started: true with the answer, made as fetcher.exe makes one (a Fetched with
        // the backend's id; a binary body in `bytes`). For tests, which never reach the network.
        std::function<bool(const backend::Message &request, backend::Message *answer)> network;
    };
    explicit DevHost(Options options);
    ~DevHost();
    DevHost(const DevHost &) = delete;
    DevHost &operator=(const DevHost &) = delete;

    // Reads component.alc and its images again. On success the screen comes up afresh with it (its
    // scripts started anew, the store kept); otherwise `why` says what is wrong and the last good one
    // stays on the screen.
    bool Load(std::wstring *why);
    // The screen comes up again: the backend and frontend start afresh, the entrance plays, the one
    // key a component may take is there to take again. `forget`: the crash counts start from nothing.
    void Restart(bool forget);
    // Takes what the scripts and the network process sent: as often as one likes, every frame.
    void Tick();
    // Ends every script (each gets its on_stop) and waits a moment for them.
    void Stop();

    const Situation &situation() const { return situation_; }
    void SetSituation(const Situation &s);

    // --- what the screen draws ---
    const std::wstring &id() const { return id_; }  // the component's, here
    const alc::Component *component() const { return component_.get(); }  // null until one has loaded
    std::shared_ptr<const alc::Instance> instance() const { return instance_; }
    const std::wstring &problem() const { return problem_; }  // why the last Load failed; empty when it did not
    const std::wstring &user() const { return user_; }
    // A new instance, or the screen came up again: the screen sets itself up again.
    unsigned instanceVersion() const { return instanceVersion_; }
    const expr::Value &store() const { return store_; }
    const expr::Value &priv() const { return private_; }
    unsigned storeVersion() const { return storeVersion_; }
    bool ready() const { return ready_; }
    std::vector<std::wstring> pending() const;  // the buttons whose call waits, by key
    unsigned pendingVersion() const { return pendingVersion_; }
    expr::Value variables() const;              // the frontend script's, that the markup reads
    unsigned variablesVersion() const { return variablesVersion_; }
    const data::Snapshot &data() const { return data_; }
    unsigned dataVersion() const { return dataVersion_; }
    double coveredAt() const { return coveredAt_; }  // on Now's clock: the entrance counts from it
    double Now() const;
    const std::map<std::wstring, std::wstring> &values() const { return values_; }
    std::vector<std::wstring> FilledSecrets() const;
    // Where the pictures its backend made are kept (<scratch>\pictures), read with the strict reader
    // as the lock screen reads the service's (componentdata::LoadPictureFrom); how many there are and
    // their pixels, all told.
    const std::wstring &picturesDir() const { return pictures_; }
    void PictureStats(size_t *count, uint64_t *pixels) const;
    // Which entry of each declared source that names a setting the placement reads (alc::SourceKeys):
    // (source id, key).
    std::vector<std::pair<std::wstring, std::wstring>> PlacementKeys() const;
    // The keys the component takes now, with their virtual-key codes; whether this screen's one key
    // has gone to it.
    std::vector<std::pair<unsigned, std::wstring>> Keys() const;
    bool keySpent() const { return keySpent_; }

    // --- what happens on the screen ---
    // What a press, release, wheel or long press came to (press::Router). A page to turn comes back for
    // the screen to turn (alc::PageAfter); everything else is done here.
    std::wstring Press(const press::Outcome &outcome);
    // Pages the frontend script asked to turn (act), since this was last asked.
    std::vector<std::wstring> TakeTurns();
    // A key pressed on the screen.
    void Key(unsigned vk);

    // --- what the author changes ---
    // Replaces a block, as far as anything that writes it could: a backend's write (values a Feed
    // module takes where the key is one). A running backend hears of it as a Feed change.
    bool SetBlock(componentdata::Block block, const expr::Value &value, std::wstring *why);
    // A Feed module filled in or cleared as the Feed page does it.
    bool WriteFeed(const std::wstring &module, const std::optional<expr::Value> &value, std::wstring *why);
    // A secret module's value for development (empty clears it), kept in the scratch folder only.
    bool SetSecret(const std::wstring &module, const std::wstring &value, std::wstring *why);
    // A value pushed on a channel the component listens on, as animelogon.exe push would; none removes
    // the key it goes into.
    bool Push(const std::wstring &channel, const std::optional<expr::Value> &value, std::wstring *why);
    // Both blocks emptied, as for a component just installed, and the screen up again.
    void EmptyStore();
    // The Feed modules' sample values (<feed> sample) written into the store.
    bool FillSamples(std::wstring *why);
    // A setting's value for the placement; the backend hears of it (on_instances), the frontend
    // starts again with it.
    bool SetValue(const std::wstring &setting, const std::wstring &value, std::wstring *why);

    // --- what happened ---
    const std::deque<LogLine> &logs() const { return logs_; }
    const std::deque<CallRecord> &calls() const { return calls_; }
    const std::deque<RequestRecord> &requests() const { return requests_; }
    // Grows with every change to any of these, the store and the situation.
    uint64_t revision() const { return revision_; }
    void ClearLog();

private:
    struct Generation;
    struct Waiting {
        uint64_t record = 0;  // the CallRecord's seq
        std::wstring button;  // a button's key; empty for the frontend script's
        bool script = false;
        uint64_t frontId = 0;
    };

    void Cover();
    void Retire();
    void StartBackend();
    void StartFrontend();
    void StartNetwork();
    void Reported(Generation &g, const backend::Message &m);
    void Relay(Generation &g, const std::wstring &name, const backend::Message &m);
    void Delivered(const std::wstring &name, const backend::Message &m);
    void BackendWrote(Generation &g, const backend::Message &m);
    void KeepPicture(const backend::Message &m);
    void Answered(uint64_t id, bool ok, const std::vector<expr::Value> &values, const std::wstring &why);
    void Call(const std::wstring &function, const std::vector<expr::Value> &args, const std::wstring &button, bool script, uint64_t frontId);
    void Act(const std::wstring &action, const wchar_t *who);
    void StoreChanged(componentdata::Block block, const std::vector<componentdata::Change> &changes, backend::Source from);
    void SendPolicies();
    Generation *Current();
    Generation *Named(const std::wstring &name);
    backend::Run RunFor(const Generation &g) const;
    void Log(const std::wstring &source, const std::wstring &text, bool notable);
    CallRecord *CallOf(uint64_t seq);
    RequestRecord *RequestOf(uint64_t seq);
    void SaveBlocks();
    void LoadSecrets();
    void SaveSecrets();
    std::wstring Json(const expr::Value &v) const;

    Options options_;
    std::wstring id_, user_, hash_, problem_, pictures_;
    Situation situation_;
    std::shared_ptr<const alc::Component> component_;
    std::shared_ptr<const alc::Images> images_;
    std::shared_ptr<const alc::Instance> instance_;
    std::map<std::wstring, std::wstring> values_;
    expr::Value store_, private_;
    std::map<std::wstring, std::wstring> secrets_;
    std::map<std::wstring, expr::Value> lastPushed_;
    data::Snapshot data_;
    backend::Health health_;

    std::vector<std::unique_ptr<Generation>> generations_;
    unsigned generationCount_ = 0;
    std::unique_ptr<backend::NetworkClient> net_;
    std::unique_ptr<front::Screen> fronts_;

    bool ready_ = false, keySpent_ = false;
    double coveredAt_ = 0, started_ = 0;
    std::map<uint64_t, Waiting> waiting_;  // by call id
    uint64_t nextCall_ = 0;
    std::map<std::pair<std::wstring, uint64_t>, uint64_t> openRequests_;  // (generation, backend's id) -> RequestRecord seq
    std::vector<std::wstring> turns_;

    unsigned instanceVersion_ = 0, storeVersion_ = 0, pendingVersion_ = 0, variablesVersion_ = 0, dataVersion_ = 0;
    uint64_t revision_ = 0, seq_ = 0;
    std::deque<LogLine> logs_;
    std::deque<CallRecord> calls_;
    std::deque<RequestRecord> requests_;
};

// The tool's own folder, %LOCALAPPDATA%\AnimeLogonDev, which nothing of AnimeLogon's reads or writes;
// and its folder for the component in `folder`: <that>\<folder's name>-<8 hexadecimal digits of the
// hash of its path>.
std::wstring ToolDir();
std::wstring ScratchFor(const std::wstring &folder);

}  // namespace animelogon::devtool
