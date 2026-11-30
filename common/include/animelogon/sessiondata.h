// What the signed-in person's own session tells their lock screen besides what plays: their
// notifications, the next event in their calendars, and Windows' focus (data.h Notifications,
// Calendar, Focus).
//
// That session's agent reads them as that person, with Windows' own documented interfaces
// (UserNotificationListener, AppointmentStore, FocusSessionManager and the notification mode),
// only while a theme in use has a component that reads them, and sends them down the agent's pipe
// (live::kPipeName) as one text message of their own whenever they change:
//   sessiondata=1
//   session=<id>                         in the service's file only; the service writes it
//   notifications.count=<n>              0 to 9999, absent when not known
//   notification.<i>.app=, .title=, .text=   text, cleaned (data::CleanText); i from 1, newest first
//   notification.<i>.at=                 UTC FILETIME ticks
//   calendar.title=, calendar.location=  text, cleaned; title present when there is an event
//   calendar.start=, calendar.end=       UTC FILETIME ticks
//   calendar.all-day=0|1
//   focus.active=0|1, focus.dnd=0|1      absent when not known
// UTF-8, every key at most once, at most live::kMaxBytes; anything else is refused. The service
// tells it from live.h's text ("format=") and pictures ("picture=") by its start, checks it with
// Parse, and keeps what it took in Path(session), readable by SYSTEM and administrators only, beside
// live.ini and under the same rules: written only for the console session's own user, deleted as
// soon as it no longer belongs to them. The lock screen reads that file with the same reader and
// shows it only on that session's own lock screen.
#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

#include "animelogon/data.h"

namespace animelogon::sessiondata {

struct SessionData {
    DWORD session = 0xFFFFFFFF;  // 0xFFFFFFFF: none given
    data::Notifications notifications;
    data::Calendar calendar;
    data::Focus focus;
};

// Whether a message down the agent's pipe is this one.
bool IsMessage(std::string_view message);
// `withSession`: the service writing its file. The agent's messages leave it out. Notifications
// that would make it longer than live::kMaxBytes are left out, the oldest first.
std::string Serialize(const SessionData &data, bool withSession);
// Texts are cleaned again whatever their source.
bool Parse(std::string_view text, SessionData *out, std::wstring *why = nullptr);

// %ProgramData%\AnimeLogon\live-session-<session>.ini
std::wstring Path(DWORD session);
// Every such file there is now, whichever session's, for the service to delete.
std::vector<std::wstring> Files();

}  // namespace animelogon::sessiondata
