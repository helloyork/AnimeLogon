// The service's side of the signed-in person's agent (app/src/agent.h): it keeps the agent of the
// person at the console running -- which keeps their lock screen picture, the sign-in background, to
// the theme shown (animelogon/signin.h) -- takes its messages down the pipe while settings.ini's
// `media` allows them, and keeps live.ini (animelogon/live.h) -- written here, readable by SYSTEM and
// administrators only, and deleted as soon as it no longer belongs to the person at the console.
// It also takes what the lock screen's components ask of what plays (alc::MediaAction) from the
// overlay and passes it down to that agent, only while the console session is locked. The pictures
// the agent sends -- the cover of what plays, the person's account picture -- are checked and kept
// beside live.ini under the same rules (animelogon/livepicture.h), as is the person's default output
// (animelogon/liveoutput.h), which the lock screen's sound plays on.
#pragma once

#include <windows.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "agentlogon.h"

class LiveData {
public:
    ~LiveData() { Stop(); }

    // Starts taking messages. False if the pipe could not be made: nothing playing is shown.
    bool Start();
    // Ends the agent and the pipe, and deletes live.ini.
    void Stop();

    // From the service's loop, as often as it likes; it looks once a second. Starts the agent
    // in the console session's signed-in user's session when it should run, ends it when it
    // should not.
    void Tick(DWORD consoleSession);
    // Ends the agent and starts none again: AnimeLogon is putting back what it changed, and the
    // agent would set its picture again.
    void Hold();

private:
    void Serve();
    // The overlay's pipe (live::kControlPipeName): one action a connection.
    void Control();
    // Passes `action` down to the agent linked for `session`; false when there is none.
    bool Pass(const std::string &action, DWORD session);
    // Whether the pipe's client is the agent in the console session, run by that session's
    // user. `session` is set to its session.
    bool Trusted(HANDLE pipe, DWORD *session);
    void Write(const std::string &message, DWORD session);
    // A picture message (animelogon/livepicture.h): kept, or deleted when there is none now.
    void WritePicture(const std::string &message, DWORD session);
    // The notifications, calendar and focus (animelogon/sessiondata.h): kept for the lock screen.
    void WriteSession(const std::string &message, DWORD session);
    // The person's default output (animelogon/liveoutput.h): kept for the lock screen's sound.
    void WriteOutput(const std::string &message, DWORD session);
    void Forget(const wchar_t *why);
    void EndAgent();

    std::thread thread_, controlThread_;
    HANDLE pipe_ = INVALID_HANDLE_VALUE, control_ = INVALID_HANDLE_VALUE;
    // Whether an agent is connected, checked, and for which session; held while writing to it, and
    // while it is disconnected, so neither happens during the other.
    std::mutex linkLock_;
    bool linked_ = false;
    DWORD linkSession_ = 0xFFFFFFFF;
    ULONGLONG passedAt_ = 0;
    HANDLE stop_ = nullptr;  // manual reset: the pipe thread leaves
    std::mutex lock_;         // live.ini, and which session may write it
    DWORD allowed_ = 0xFFFFFFFF;  // the session whose agent runs, 0xFFFFFFFF: none
    std::vector<unsigned char> userSid_;  // that session's user

    HANDLE agent_ = nullptr;
    DWORD agentSession_ = 0xFFFFFFFF;
    std::vector<unsigned char> agentSid_;  // the user the agent runs as
    bool held_ = false;
    uint64_t agentLogon_ = 0;
    AgentLogonGuard logonGuard_;
    ULONGLONG agentAt_ = 0, nextTry_ = 0, settingsAt_ = 0, tickAt_ = 0;
    DWORD backoff_ = 0;
    // settings.ini's `media`: what plays, its cover and control of what plays are taken from the
    // agent only while it is on. The account picture is taken either way.
    std::atomic<bool> media_{true};
};
