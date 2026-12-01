// animelogon.exe call and listen: the command line of namespaces (animelogon/channels.h), for any
// program in a signed-in person's session.
//
//   animelogon.exe call <namespace> <action> <text | ->
//       Sends the text (from standard input for -) to the AnimeLogon service, which hands it to the
//       action's handler in the backend of the component whose namespace it is, while that backend
//       runs, and prints the handler's answer on standard output. Exit codes: channels::kExit*.
//   animelogon.exe listen <namespace> <event> [--once]
//       Prints each text the component's backend sends as the event, as one JSON string a line on
//       standard output, taking first those that waited; with --once, exits after the first. Runs
//       until it is ended; when the service goes away (restarted, updated) it connects again for a
//       minute.
//
// animelogon.exe is a Windows program, not a console one: it writes to the standard output and
// error it was given, or else to the console of the program that started it. PowerShell 5.1 waits
// for it, and sets $LASTEXITCODE, only when its output is piped (`& animelogon.exe call ... |
// Out-Host`); assigned to a variable alone, it is started and not waited for.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace app::callcli {

struct Command {
    enum class Verb { Call, Listen } verb = Verb::Call;
    std::wstring space;   // the namespace
    std::wstring name;    // Call: the action; Listen: the event
    std::wstring text;    // Call: the text, or "-" for standard input
    bool once = false;    // Listen
};

// The arguments from the verb on (call ..., listen ...). False, with why in English, when they are
// not as the command takes them.
bool ParseCommand(const std::vector<std::wstring> &args, Command *out, std::wstring *why);

// Where the commands write: `out` takes standard output's lines (an answer, an event's JSON), `err`
// what is said to the person. Each gets one line without its line break, and returns false when it
// could not be written.
struct Io {
    std::function<bool(const std::string &utf8)> out;
    std::function<bool(const std::wstring &line)> err;  // problems: standard error
};

// How the commands reach the service. Tests give their own pipe.
struct Link {
    const wchar_t *pipe = nullptr;  // null: channels::kPipeName
    bool serviceOnly = true;        // only a server in session 0, where services run
    int reconnectSeconds = 60;      // listen: how long it tries to connect again once connected
};

// A call of `action` in `space` with `text`. Returns the exit code.
int Call(const std::wstring &space, const std::wstring &action, const std::wstring &text, const Io &io, const Link &link);
// Listens to `event` in `space`. Returns the exit code.
int Listen(const std::wstring &space, const std::wstring &event, bool once, const Io &io, const Link &link);

// animelogon.exe [--sandbox <dir>] call|listen ...: `args` from the verb on. Writes to the standard
// handles or the parent's console, in the person's language. Returns the exit code.
int Run(const std::vector<std::wstring> &args, const std::wstring &sandbox);

}  // namespace app::callcli
