// The agent's part in a scene's greeting (animelogon/scenegraph.h Greeting): once the person reaches
// their desktop -- after unlocking, or after signing in -- it plays the greeting of the theme the
// logon screen showed (animelogon/shown.h), once per logon screen.
//
// It plays here, in the person's own session and as them, rather than from the logon screen: the sound
// goes to their output device, shows as AnimeLogon in Windows' volume mixer, and is theirs to turn
// down there. It does not play when the audio system or the greeting is off in the settings, while
// Windows has the device muted or at zero, while another program is making sound, or while the person
// is presenting or has a full-screen game up. Every reason is written to agent.log.
#pragma once

#include <atomic>
#include <thread>

namespace app {

class Greeter {
public:
    Greeter() = default;
    ~Greeter();
    Greeter(const Greeter &) = delete;
    Greeter &operator=(const Greeter &) = delete;

    // Watches the session on a thread of its own from now on.
    void Start();

private:
    void Run();
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

}  // namespace app
