// What the lock screen's components ask of what plays in the signed-in person's session
// (alc::MediaAction): sent down the service's pipe (live::kControlPipeName), which passes it to that
// person's agent while the computer is locked; nobody signed in, or the computer not locked, and it
// does nothing. A thread of its own sends, so the render thread never waits on the pipe. A place
// dragged to along a slider is sent once the drag rests, not at every step of it.
//
// What the components show moves at once to what was asked (mediaexpect.h).
#pragma once

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "animelogon/alc.h"
#include "animelogon/data.h"
#include "mediaexpect.h"

class MediaControl {
public:
    MediaControl() = default;
    MediaControl(const MediaControl &) = delete;
    MediaControl &operator=(const MediaControl &) = delete;
    ~MediaControl() { Stop(); }

    // Asks for `action` (its words) of what is shown now.
    void Do(const std::wstring &words, const animelogon::alc::MediaAction &action);
    // Once a frame or so: sends a place dragged to once the drag has rested.
    void Tick();
    // What the components show of `live`, the last report, at `now` (UTC FILETIME ticks).
    animelogon::data::Media Shown(const animelogon::data::Media &live, uint64_t now);
    void Stop();

    // How long a place dragged to rests before it is sent.
    static constexpr ULONGLONG kRestMs = 250;

    // Whether the service took an action just written whole to `pipe`: 0 when it did, else why not.
    // FlushFileBuffers waits until the service has read it; but the service lets go of the pipe as
    // soon as it has read an action, and when that comes first the flush finds the pipe no longer
    // connected -- taken all the same. (The service lets go of an action unread only when it refuses
    // it, which it logs itself.)
    static DWORD Taken(HANDLE pipe) {
        if (FlushFileBuffers(pipe)) return ERROR_SUCCESS;
        const DWORD error = GetLastError();
        return error == ERROR_PIPE_NOT_CONNECTED ? ERROR_SUCCESS : error;
    }

private:
    void Run();
    // Sends `action`: 0 when the service took it, else why not.
    static DWORD Send(const std::string &action);

    std::mutex lock_;
    std::condition_variable wake_;
    std::deque<std::string> queue_;
    bool stop_ = false;
    std::thread thread_;

    std::string resting_;  // a place dragged to, not sent yet
    ULONGLONG restingAt_ = 0;
    mediaexpect::Expect expect_;
    animelogon::data::Media live_, shown_;  // as last reported, and as last shown
};
