// The agent's side of format 2 components' backends (animelogon/backendhost.h): while this person's
// computer is locked, the service asks it, over backend::kAgentPipe, to run the backends of the
// components on their lock screen. It starts them from this person's token, in the zero-capability
// sandbox, keeps them the minute after the screen goes and in between, passes on the calls, and sends
// back what they write, answer and fail at. What they print goes to <user data>\backends\<id>.log.
#pragma once

#include <windows.h>

#include <atomic>
#include <thread>

namespace app {

class AgentBackends {
public:
    ~AgentBackends();
    // Starts the thread that does it all.
    void Start();

private:
    void Run();

    std::thread thread_;
    HANDLE stop_ = nullptr;
};

}  // namespace app
