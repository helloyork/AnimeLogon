// Where the signed-in person's sound goes -- the endpoint id of their default output -- for their
// lock screen's own sound, its spectrum and its volume (overlay/src/audio.cpp).
//
// Which output is the default is each person's own: Windows answers for whoever asks. The lock screen
// runs as SYSTEM and does not take on the person's identity to ask, because a privileged thread never
// activates COM, loads a library or opens a path while impersonating a less-privileged user: what it
// activated, loaded or opened would be looked up in that person's view -- their own class
// registrations, their own drive letters -- and could put code of theirs into the SYSTEM process.
//
// So that session's agent (animelogon.exe --agent) asks, as that person, and sends the answer down the
// agent's pipe (live::kPipeName) whenever it changes, and again after the link broke, as one text
// message of its own:
//   output=1
//   session=<id>      in the service's file only; the service writes it
//   device=<id>       their default output's endpoint id (IMMDevice::GetId, eRender, eConsole);
//                     absent when they have none
// UTF-8, every key at most once, at most kMaxOutputBytes, every line ended; anything else is refused,
// and so is a device that is not in an endpoint id's shape (IsEndpointId). The service tells it from
// the other messages by its start, checks it with ParseOutput, and keeps what it took in
// OutputPath(session), readable by SYSTEM and administrators only, beside live.ini and under the same
// rules: written only for the console session's own user, deleted as soon as it no longer belongs to
// them. The lock screen reads that file with the same reader, only for its own session, and takes the
// id only once its own enumerator, as SYSTEM, finds an active output by it: the id is a name to look
// up, never a path or a class.
#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

namespace animelogon::live {

// The longest message or file.
constexpr size_t kMaxOutputBytes = 512;
// The longest endpoint id taken. Windows' are "{0.0.0.00000000}.{<a GUID>}", 55 characters.
constexpr size_t kMaxEndpointId = 128;

struct Output {
    DWORD session = 0xFFFFFFFF;  // 0xFFFFFFFF: none given
    std::wstring device;         // empty: the person has no default output
};

// Whether a message down the agent's pipe is this one.
bool IsOutputMessage(std::string_view message);
// Whether `id` has an endpoint id's shape: 1 to kMaxEndpointId characters, each a hexadecimal digit,
// a brace, a dot or a dash -- nothing a path, a device interface or a class could be written with.
bool IsEndpointId(std::wstring_view id);
// `withSession`: the service writing its file. The agent's messages leave it out. A device not in an
// endpoint id's shape is left out, as none.
std::string SerializeOutput(const Output &output, bool withSession);
bool ParseOutput(std::string_view text, Output *out, std::wstring *why = nullptr);

// %ProgramData%\AnimeLogon\live-output-<session>.ini
std::wstring OutputPath(DWORD session);
// Every such file there is now, whichever session's, for the service to delete.
std::vector<std::wstring> OutputFiles();

}  // namespace animelogon::live
