// The agent's reading of the person's notifications, next calendar event and focus (sessiondata.h),
// on a thread of its own so that a slow answer from Windows never holds up what plays or what the
// lock screen asks of it. Each is read only while a theme in use reads it, with Windows' documented
// interfaces, as this person:
//   notifications  UserNotificationListener: the toasts in the notification centre, newest first
//                  -- each one's app, its first line of text as the title, the rest as the text --
//                  every few seconds. Windows answers only where Settings > Privacy & security >
//                  Notifications lets apps (desktop apps among them) read them; otherwise not known.
//   calendar       AppointmentStore (all calendars, read only): the first event that has not ended,
//                  from a day back to a week ahead, every minute. Likewise under Privacy > Calendar.
//   focus          FocusSessionManager (a focus session runs) and the notification mode (Do not
//                  disturb holds notifications back to priority ones or alarms), every two seconds.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "animelogon/sessiondata.h"

namespace app {

class SessionReader {
public:
    SessionReader();
    ~SessionReader();
    SessionReader(const SessionReader &) = delete;
    SessionReader &operator=(const SessionReader &) = delete;

    // What the themes in use read; what is not wanted becomes unknown.
    void Want(bool notifications, bool calendar, bool focus);
    // What was read, when it differs from what Take last gave; false when it does not.
    bool Take(animelogon::sessiondata::SessionData *out);

    // The first text element of a toast is its title, the rest its body (tests).
    static void Split(const std::vector<std::wstring> &texts, std::wstring *title, std::wstring *text);

private:
    struct State;
    std::unique_ptr<State> s_;
};

}  // namespace app
