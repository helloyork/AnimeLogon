// A stream of backend messages (backendwire.h frames) over a named pipe opened for overlapped I/O,
// read and written on a thread of its own: the overlay's and the agent's links to the service.
// The owner opens or connects the pipe and lets go of it after Stop.
#pragma once

#include <windows.h>

#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/backendwire.h"

namespace animelogon::backend {

class Link {
public:
    Link();
    ~Link();
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;

    // Starts reading and writing `pipe`. The link never closes the handle.
    void Start(HANDLE pipe);
    // Queued; written in order. Nothing happens once the link is closed.
    void Send(const Message &message);
    // What arrived since this was last asked, in order.
    std::vector<Message> Take();
    // Whether it still runs: false once the other end went away, broke the rules, stopped reading,
    // sent more than is taken (kMaxInbox), or Stop was called.
    bool Open() const;
    // Set when a message arrives or the link closes.
    HANDLE Arrived() const { return arrived_; }
    // Ends the thread; the pipe's I/O is cancelled. Then the owner disconnects or closes it.
    void Stop();

    // How long a message may wait to be taken by the other end before the link gives up.
    static constexpr DWORD kWriteMs = 5000;
    // What may have arrived and not been taken yet: messages, and their bytes as sent. The owner takes
    // them as they come (each frame of the overlay, each wake of the service's and the agent's
    // threads); an end that sends past either has broken the rules, and the link closes, so that the
    // other end cannot make this process hold more and more. A link carries every backend of a
    // screen, so it holds more than one backend's own pipe does (host.cpp: 4096).
    static constexpr size_t kMaxInbox = 16384;
    static constexpr size_t kMaxInboxBytes = 256ull * 1024 * 1024;

private:
    void Run();

    HANDLE pipe_ = nullptr, stop_ = nullptr, wake_ = nullptr, arrived_ = nullptr;
    std::thread thread_;
    mutable std::mutex lock_;
    std::deque<std::string> outbox_;
    std::deque<Message> inbox_;
    size_t inboxBytes_ = 0;
    bool open_ = false;
};

// Whether the server of the pipe `pipe` (a client's handle) is the AnimeLogon service: in session 0,
// running this installation's launcher.exe.
bool ServedByService(HANDLE pipe);
// Opens the pipe `name` as a client for a Link; null when it is not there or not the service's.
HANDLE OpenServicePipe(const wchar_t *name);

}  // namespace animelogon::backend
