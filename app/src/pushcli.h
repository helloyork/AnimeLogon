// animelogon.exe push and listen: the command line of push channels (animelogon/channels.h), for
// any program in a signed-in person's session.
//
//   animelogon.exe push <channel> <file.json | ->
//       Reads the JSON (from standard input for -), sends it to the AnimeLogon service and says
//       which components took it. Exit codes: channels::kExit*.
//   animelogon.exe listen <channel> [--once]
//       Prints each event components emit on the channel as one line of JSON on standard output,
//       taking first those that waited; with --once, exits after the first. Runs until it is ended;
//       when the service goes away (restarted, updated) it connects again for a minute.
//   animelogon.exe --sandbox <dir> push <channel> <file.json | ->
//       The same push into a sandbox's components (paths.h), in this process.
//
// animelogon.exe is a Windows program, not a console one: it writes to the standard output and
// error it was given, or else to the console of the program that started it. PowerShell 5.1 waits
// for it, and sets $LASTEXITCODE, only when its output is piped (`& animelogon.exe push ... |
// Out-Host`); assigned to a variable alone, it is started and not waited for.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace app::pushcli {

struct Command {
    enum class Verb { Push, Listen } verb = Verb::Push;
    std::wstring channel;
    std::wstring file;  // Push: a path, or "-" for standard input
    bool once = false;  // Listen
};

// The arguments from the verb on (push ..., listen ...). False, with why in English, when they are
// not as the command takes them.
bool ParseCommand(const std::vector<std::wstring> &args, Command *out, std::wstring *why);

// Where the commands write: `out` takes standard output's lines (an event's JSON), `err` what is
// said to the person. Each gets one line without its line break, and returns false when it could
// not be written.
struct Io {
    std::function<bool(const std::string &ascii)> out;
    std::function<bool(const std::wstring &line)> say;  // the push's results: standard output
    std::function<bool(const std::wstring &line)> err;  // problems: standard error
};

// How the commands reach the service. Tests give their own pipe.
struct Link {
    const wchar_t *pipe = nullptr;  // null: channels::kPipeName
    bool serviceOnly = true;        // only a server in session 0, where services run
    int reconnectSeconds = 60;      // listen: how long it tries to connect again once connected
};

// A push of `json` (UTF-8 text) on `channel`. Returns the exit code.
int Push(const std::wstring &channel, const std::string &json, const std::wstring &source, const Io &io, const Link &link);
// Listens on `channel`. Returns the exit code.
int Listen(const std::wstring &channel, bool once, const Io &io, const Link &link);

// animelogon.exe [--sandbox <dir>] push|listen ...: `args` from the verb on. Writes to the standard
// handles or the parent's console, in the person's language. Returns the exit code.
int Run(const std::vector<std::wstring> &args, const std::wstring &sandbox);

}  // namespace app::pushcli
