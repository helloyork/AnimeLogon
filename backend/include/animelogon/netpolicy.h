// What the network process (fetcher.exe) is told of a component and what it does with a request
// before anything goes out: the component's network list and secrets (its policy), a request's
// options, putting the secrets in where the script wrote {secret.<id>}, and taking them out again of
// whatever comes back. Pure: nothing here sends or reads anything, so that the rules are tested as
// they are run.
//
// The policy is made by the service, which alone has the secrets and the store with the Feed
// addresses (MakePolicy, policy.cpp), sent to the signed-in person's agent and on to the network
// process (backendwire.h Policy), and read there again from scratch (ReadPolicy, netpolicy.cpp):
// every pattern parsed and checked against the public suffixes once more.
#pragma once

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/expr.h"
#include "animelogon/netallow.h"

namespace animelogon::backend::net {

// --- the limits of the network process ----------------------------------------------------------

constexpr double kDeadline = 8.0;              // seconds a request may take, redirects and all; fewer
                                               // than the 10 a call to the backend waits
constexpr size_t kMaxBody = 4 * 1024 * 1024;   // bytes of a response's body
constexpr size_t kMaxRequestBody = 1024 * 1024;  // characters of a request's body
constexpr size_t kMaxHeaders = 32;             // a request's headers
constexpr size_t kMaxHeaderName = 64, kMaxHeaderValue = 8192;
constexpr int kMaxRedirects = 5;
constexpr size_t kMaxActive = 4;               // requests and socket openings of one component at once
constexpr size_t kMaxActiveAll = 16;           // all components' together
constexpr size_t kMaxPerMinute = 60;           // requests and socket openings of one component a minute
constexpr size_t kMaxSocketsAll = 16;          // sockets open, all components together
constexpr size_t kMaxMessage = 1024 * 1024;    // bytes of one WebSocket message either way
constexpr double kMessagesPerSecond = 20;      // messages a socket passes on, on average...
constexpr double kMessageBurst = 100;          // ...and at most in one burst; the rest are dropped

// --- the policy ------------------------------------------------------------------------------

// The policy value for `component`: its <allow url> entries as written; each <allow host="feed.x">
// as the two patterns of the address the person filled in (netallow::ParseOrigin), left out while it
// is empty; and each secret filled in, with the patterns its bind stands for. `store` is the
// component's store block, `secrets` its secrets' values.
expr::Value MakePolicy(const alc::Component &component, const expr::Value &store, const std::map<std::wstring, std::wstring> &secrets);

struct Secret {
    std::wstring value;
    std::vector<netallow::Pattern> bind;
};
struct Policy {
    std::vector<netallow::Pattern> allow;
    std::map<std::wstring, Secret> secrets;
};

// Reads a policy value; false, with `why`, for anything malformed or a pattern that breaks the rules.
bool ReadPolicy(const expr::Value &value, Policy *out, std::wstring *why = nullptr);

// The entry of the list `url` matches; null for none.
const netallow::Pattern *Allowed(const Policy &policy, const netallow::Url &url);

// `text` with each {secret.<id>} replaced by the secret's value; `used` gets the ids put in. False,
// with `why`, for an id the component has no secret of, or one not filled in.
bool Expand(const Policy &policy, const std::wstring &text, std::wstring *out, std::set<std::wstring> *used, std::wstring *why);
// Whether every secret of `used` may go to `url`: it matches one of the secret's patterns.
bool MayCarry(const Policy &policy, const std::set<std::wstring> &used, const netallow::Url &url, std::wstring *why);
// `text` with every secret's value put back as {secret.<id>}: what comes back to the script, and any
// words about a request, never hold a value it could not read itself.
std::wstring Scrub(const Policy &policy, std::wstring text);
// The same for bytes (a binary body): each secret's value as UTF-8 put back as {secret.<id>}.
std::string ScrubBytes(const Policy &policy, std::string bytes);

// --- a request -------------------------------------------------------------------------------

struct Options {
    std::wstring method = L"GET";
    std::vector<std::pair<std::wstring, std::wstring>> headers;  // as written, values unexpanded
    std::wstring body;
    bool hasBody = false;
    double timeout = kDeadline;
    bool binary = false;  // fetch: the body comes back as the bytes it is, not as text
};
// fetch's options -- {method, headers = {name = value}, body, timeout, binary} -- or ws.connect's ({headers,
// timeout}). Methods GET, HEAD, POST, PUT, PATCH, DELETE, OPTIONS; header names of token
// characters, values on one line; no Host, Content-Length, Transfer-Encoding, Connection, Upgrade,
// Keep-Alive, TE, Trailer, Expect, Accept-Encoding, Proxy-* or Sec-WebSocket-*; a body for any method but GET and
// HEAD; a timeout of 1 to kDeadline seconds.
bool ReadOptions(const expr::Value &options, bool socket, Options *out, std::wstring *why);

// Where a redirect leads: `location` taken against `base` (an absolute address, one from the
// host's root, or a path beside base's).
bool Resolve(const netallow::Url &base, const std::wstring &location, netallow::Url *out, std::wstring *why);

}  // namespace animelogon::backend::net
