// The command line of the settings app's elevated child (animelogon.exe run again with these
// arguments): what the unelevated window runs to change the administrators-only stores (store.h)
// and the on/off switch.
//
//   --commit-wallpaper <id> <dir>    install a staged wallpaper as wallpapers\<id>
//   --remove-wallpaper <id>
//   --commit-component <id> <dir>    install a staged component as components\<id>
//   --update-component <id> <dir>    the same for a newer version of the installed component <id>,
//                                    which takes its place and keeps its data (componentdata.h): what
//                                    was filled in for it, its secrets, what its scripts keep
//   --remove-component <id>
//   --commit-theme <id> <dir>        install a staged theme (installed form) as themes\<id>
//   --remove-theme <id>
//   --commit-package <dir>           install a staged theme package under new ids
//   --commit-file <dir> audio|font|image|video|picture|shape
//                                    keep a staged sound, font file, picture or video for a web
//                                    wallpaper's page, picture for a component's <picture> setting, or
//                                    shape of a theme's layer, in the library's files\ (files.h)
//   --remove-file <id>               remove a file from files\ (its id is 64 lowercase hex digits)
//   --commit-plugin <dir>            install a staged plugin as wallpapers\<its id> (plugin.h);
//                                    a plugin is removed with --remove-wallpaper
//   --switch-on, --switch-off        turn the logon screen overlay on or off
//   --lock-feed, --unlock-feed       lock the Feed page, so that the settings app opens it only
//                                    once an administrator approves, or unlock it. Locking a page
//                                    that is locked changes nothing: the window asks for that
//                                    approval by running --lock-feed (app/src/host_feed.cpp)
//   --retry-wallpaper <id>           let the logon screen try a scene, web wallpaper or plugin again
//                                    that it stopped after failing on locks in a row: its failures in
//                                    scene-health.ini (animelogon/wallhealth.h), or plugin-health.ini
//                                    and plugin-runs.ini (animelogon/plugin.h), are forgotten
//
// <dir> is an import directory (store::IsImportDir), and the account's that asked for the command:
// the window's, or that of the program that started the one-time child (StagedBy). One command line
// may hold several commands one after another, so that one prompt covers, for example, removing a
// theme together with the wallpaper and components only it used. Every command is checked before any
// runs; they then run in order, and the first failure stops the rest.
//
//   --serve <token>                  stay, elevated, for the window that started this: run each
//                                    command line it sends down the pipe <token> names, and answer
//                                    with the exit code that command line would have had; leave
//                                    when the window closes the pipe or its process ends, whichever
//                                    is first. <token> is 32 lowercase hex
//                                    digits. It is never one of several commands on a line. It
//                                    stays only for a window of its own account; for another's it
//                                    answers one command line and leaves. It never installs a
//                                    plugin (ServeLine). Not for anyone but the settings window.
//
// The settings window asks for administrator rights once, the first time it needs them, and starts
// the helper with --serve: whatever else it changes until it closes is done by that same helper,
// with no further prompt (RunElevated). Two things still take a prompt each, through the one-time
// command line: installing a plugin, whose program runs as SYSTEM on the logon screen, and
// everything a window asks for once its helper turned out to run as another account than the
// window does (a standard user who typed an administrator's password): an administrator's
// approval, then, is for that one change, not for whatever the window's account does next.
#pragma once

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace store {
class Target;
}

namespace commit {

// Exit codes the elevated child returns; the window turns them into a sentence.
enum Code { kOk = 0, kFailed = 1, kDeclined = 2, kBadArgs = 3, kNotElevated = 4 };

struct Command {
    std::wstring name;               // e.g. --commit-package
    std::vector<std::wstring> args;  // its arguments
};

// Splits the arguments after the program name into commands. kBadArgs, with `out` left empty,
// for an unknown command, a missing argument, or an id or directory of the wrong shape.
int Parse(const std::vector<std::wstring> &args, std::vector<Command> *out);

// Runs one parsed command against `target` (store::Disk() for the real stores).
int Execute(const Command &command, const store::Target &target);

// The elevated child's whole run: parse, refuse unless running with administrator rights,
// then execute in order; or, with --serve, the same for each command line the window sends.
// Logs to config.log. When it runs out of memory it says so there and leaves with kFailed, whatever it was
// serving: what a command had written by then is not taken back, as it is when the command itself fails, so it
// goes on with nothing more. The window starts another helper for the next change, on a prompt of its own.
int Run(const std::vector<std::wstring> &args);
// What `helper` gives, or kFailed and a line in the log when there is not the memory for it, or for a thread of it: what Run ends on.
int Contained(const std::function<int()> &helper);

// One command line, as the arguments after the program name (`args` of RunElevated), parsed and
// executed against `target` in order: kOk, or the first failure's code. `accounts` are those of the
// program that asked (AccountsOf): an import directory the line names that is not theirs (StagedBy)
// is refused with kBadArgs, before anything runs. Empty when who asked could not be read: then the
// import directories are not checked, and the log says so.
int RunLine(const std::wstring &line, const store::Target &target, const std::vector<std::wstring> &accounts);

// Whether a command line installs a plugin (--commit-plugin, alone or among other commands).
bool InstallsPlugin(const std::wstring &line);

// A command line that came down the pipe to the helper that stays: as RunLine, except that one that
// installs a plugin is refused with kBadArgs, nothing in it run. The window never sends one; a line
// written into the pipe by any other program of the window's account must not install a program
// that runs as SYSTEM.
int ServeLine(const std::wstring &line, const store::Target &target, const std::vector<std::wstring> &accounts);

// Whether the elevated helper stays for its window: only when the two run as the same account, each
// given as a SID string (secure::ProcessUser). An account that could not be read ("") matches none.
bool StaysFor(const std::wstring &helperAccount, const std::wstring &windowAccount);

// Who the directories a process makes belong to, as SID strings: its account, and the owner its token
// gives what it makes when that is another (Administrators, for an elevated administrator). `process`
// needs PROCESS_QUERY_LIMITED_INFORMATION; empty when its token cannot be read, as an administrator
// who typed a password for a standard user cannot read that user's (secure::ProcessUser).
std::vector<std::wstring> AccountsOf(HANDLE process);

// Whether `dir` is a directory, not a link, owned by one of `accounts`. The elevated side reads what
// an import directory holds with rights the account that asked may not have; one it did not make,
// such as another account's in that account's profile, is not taken. False, saying why, otherwise,
// and when `accounts` is empty.
bool StagedBy(const std::wstring &dir, const std::vector<std::wstring> &accounts, std::wstring *why = nullptr);

// An argument as CommandLineToArgvW reads it back: quoted when it has spaces or quotes.
std::wstring Quote(const std::wstring &arg);

// Has the elevated helper run `args` and waits, returning their exit code, or kDeclined if the
// user declined the prompt. The first call in a process starts the helper with --serve, which
// takes the one prompt; later calls hand their command lines to it with none, for as long as this
// process (the settings window) runs. A helper that has gone is started again, with a prompt. A
// command line that installs a plugin is run by a one-time elevated child of its own, with its own
// prompt, whether a helper is there or not; so is every command line once a helper has said it runs
// as another account than this process (it answers that first line and leaves). Calls from several
// threads take turns; a call on a thread that is already inside one (a window message let through
// while the prompt is up) is refused with kFailed.
int RunElevated(HWND owner, const std::wstring &args);

// How RunElevated runs a command line: through the helper that stays, or a one-time elevated child
// with a prompt of its own (`helperRefused`: a helper has said it will not stay for this window).
enum class Route { Helper, OneTime };
Route RouteFor(const std::wstring &args, bool helperRefused);

// Whether RunElevated is under way. While it waits for the prompt, the window that called it still
// receives its messages; one that may ask for administrator rights should wait until this is false.
bool Elevating();

// How the window and its helper talk, apart from starting the helper; the tests use it on its own.
// The helper speaks first, four bytes saying whether it stays (Greet). Then one command line goes as
// one message of UTF-16 text, and its exit code comes back as four bytes.
namespace wire {

// The most a command line may take, in bytes.
constexpr unsigned long kMaxLineBytes = 65536;

// Whether `token` has the shape --serve takes.
bool IsToken(const std::wstring &token);
// The pipe `token` names: on this machine only.
std::wstring PipeName(const std::wstring &token);

// Who may open the pipe: SYSTEM and administrators, and its owner (the window's account) nothing
// beyond that, not even the right to read or change this list that an owner otherwise has.
constexpr const wchar_t *kPipeSddl = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;;;;OW)";

// The window's end of a new pipe for the token, opened for overlapped I/O. Only SYSTEM and an
// elevated administrator may open the other end: the person's other programs, though they run as
// the window does, cannot pose as its helper. INVALID_HANDLE_VALUE when the name is taken.
HANDLE Listen(const std::wstring &token);
// The helper's end of the pipe the token names, opened for overlapped I/O so that the window may
// learn who it is but never act as it. INVALID_HANDLE_VALUE when it cannot be opened.
HANDLE Dial(const std::wstring &token);

// The helper's first words down `pipe` (its end), once it has made sure of its window: whether it
// stays for every command line the window sends until it closes, or answers one and leaves.
bool Greet(HANDLE pipe, bool stays);
// The window's end: waits up to `ms` for the helper's first words, unless `helper`, its process, goes
// first. False when none came, or they were not a greeting.
bool AwaitGreeting(HANDLE pipe, HANDLE helper, unsigned long ms, bool *stays);

// Sends the command line `line` down `pipe` (the window's end) and waits for the exit code. False
// when it could not be sent or no answer came: the helper has gone, or `helper`, its process (or
// whatever else stands for it), was signalled first.
bool Ask(HANDLE pipe, HANDLE helper, const std::wstring &line, int *code);
// Answers each command line that comes down `pipe` (the helper's end, as Dial opens it) with `run`,
// one after another, until the other end is closed, or after `most` of them when that is not 0. A
// message too long to be a command line is answered kBadArgs, and counts. With `window`, the
// window's process (or whatever else stands for it), it also stops as soon as that is signalled,
// even with the other end still open, and runs nothing that comes after.
void Answer(HANDLE pipe, const std::function<int(const std::wstring &)> &run, unsigned most = 0, HANDLE window = nullptr);

}  // namespace wire

}  // namespace commit
