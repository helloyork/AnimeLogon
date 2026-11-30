// What the settings app shows of how a format 2 component's scripts have run: their logs, and their
// last crash. Read-only, and only what a signed-in person may read already:
//   its backend on a lock screen     %LOCALAPPDATA%\AnimeLogon\backends\<id>.log, the agent's, this
//                                    person's own (another person's lock screens are in theirs)
//   its backend at startup           %ProgramData%\AnimeLogon\logs\backends\<id>.log, the service's
//   its frontend scripts             %ProgramData%\AnimeLogon\logs\frontends\<id>.log, the overlay's
//   how many crashes in a row        %ProgramData%\AnimeLogon\backend-health.ini, frontend-health.ini
// The logs folder and the health files are readable by Users as they are made (secure.h kDirSddl,
// kFileSddl); nothing here changes who may read them. Each log is read with the one before it
// (<file>.old, backendhost.h AppendLog), so a crash before the last turnover is still found.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "animelogon/backendhost.h"

namespace app::componentlogs {

constexpr size_t kMaxLines = 1000;               // shown of one log: its newest
constexpr size_t kMaxRead = 1024 * 1024;         // bytes read of one log and the one before it

// Where a line comes from: the backend on a lock screen, at startup, or the frontend scripts.
enum class Side { Locked, Startup, Frontend };
const wchar_t *NameOf(Side side);

struct Log {
    Side side = Side::Locked;
    std::wstring path;                 // the file (its .old is read before it)
    std::vector<std::wstring> lines;   // its newest kMaxLines lines, oldest first
    bool trimmed = false;              // older lines were left out
    bool unreadable = false;           // a file is there but could not be read
};

// A health file's count for one component: crashes and timeouts in a row, and whether that keeps its
// script from being started until the component changes.
struct Health {
    int strikes = 0;
    bool disabled = false;
};

struct Report {
    std::vector<Log> logs;             // the sides the component has, in Side order
    bool crashed = false;              // a failure line was found in one of them
    Side crashSide = Side::Locked;
    animelogon::backend::LoggedFailure crash;  // the newest, by its time
    Health backend, frontend;
};

// The lines of `text` (UTF-8, lines ended by CRLF or LF; a last line without one counts), its last
// `most`, oldest first; `trimmed` says whether there were more.
std::vector<std::wstring> LastLines(std::string_view text, size_t most, bool *trimmed);
// The newest failure line of `lines` (backendhost.h ReadFailureLine), by its place: the last one.
bool LastFailure(const std::vector<std::wstring> &lines, animelogon::backend::LoggedFailure *out);
// A log as Read reads it: <file>.old then <file>, together at most `most` bytes from their end, from
// the start of a line. Neither there is an empty log; `unreadable` when one is there but cannot be
// opened, `cut` when more was there than was read.
std::string ReadLogBytes(const std::wstring &file, size_t most, bool *unreadable, bool *cut);

// Everything for the format 2 component `id`, installed in the library: the logs of the sides it has
// (a backend: the lock screen's and the startup one's; a frontend script: the frontend's), its last
// crash among them, and the health files' counts, `disabled` only while the count is of the scripts
// as they are now. Nothing for a component that is not one with a script.
Report Read(const std::wstring &id);

}  // namespace app::componentlogs
