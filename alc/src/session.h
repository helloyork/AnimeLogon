// The session alc dev runs for a project, reached through its pipe (parser/src/devpipe.h), and the
// commands that work on it: alc dev feed, alc dev secret and alc dev call from another terminal, and
// the same typed into alc dev's console (devconsole.h).
#pragma once

#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "devpipe.h"
#include "json.h"

namespace alc {

// alc's exit codes: done; refused, or the parser's own refusal; the command line; no parser alc can
// work with (not installed, too old or too new).
constexpr int kOk = 0, kRefused = 1, kUsage = 2, kNoParser = 3;

// Where a command's words go: what it answers, and what it says went wrong.
struct Out {
    std::function<void(const std::wstring &)> print, complain;
};

// What is piped in. Windows PowerShell puts a byte-order mark before what it pipes to a program, and
// may send UTF-16: both are read as the text they carry.
std::wstring Stdin();

// A JSON string holding `s`.
std::wstring JsonString(const std::wstring &s);
// A value as JSON text.
std::wstring Dump(const json::Value &v);

class Session {
public:
    // Opens the pipe of the session alc dev runs for `root`; false, having said why, when there is none
    // or another account's program holds its name.
    bool Open(const std::filesystem::path &root, const Out &out);
    // Opens it only when the session at the other end is the process `server`: one alc dev has just
    // started, and not another that had the folder open already. False while it has not opened the pipe.
    bool OpenServedBy(const std::filesystem::path &root, DWORD server, const Out &out);
    // Sends a request and waits for the answer: kOk with its result, or kRefused, having said why.
    int Ask(const std::wstring &method, const std::wstring &params, json::Value *result = nullptr);

    animelogon::devtool::PipeClient &client() { return client_; }

private:
    int Send(const std::wstring &method, const std::wstring &params);
    bool Answer(int id, json::Value *result, std::wstring *why);

    animelogon::devtool::PipeClient client_;
    Out out_;
    int next_ = 0;
};

// alc dev feed, secret and call, given the arguments after the command's name: the exit code,
// what they print said through `out`. kUsage, having said nothing, when the arguments are not the
// command's. `console`: typed into alc dev's console, where nothing is read from stdin ("-").
int Feed(Session &s, const std::vector<std::wstring> &args, const Out &out, bool console);
int Secret(Session &s, const std::vector<std::wstring> &args, const Out &out, bool console);
int Call(Session &s, const std::vector<std::wstring> &args, const Out &out, bool console);

// The request alc dev listen sends, for `listen <namespace> <event>`.
std::wstring ListenParams(const std::wstring &space, const std::wstring &event);
// What alc dev listen prints for one message from the session: the event's text, or with `json` all of
// it; and the event's name, when `event` is given. False for a message that is not an event.
bool EventLine(const std::string &body, bool json, std::wstring *line, std::wstring *event = nullptr);

}  // namespace alc
