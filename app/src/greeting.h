// The agent's part in a theme's greeting (animelogon/greeting.h): every time the person reaches their
// desktop -- after unlocking, and after signing in -- it plays one of the greeting's sounds, drawn at
// random and never the one played the time before for that theme (animelogon/draw.h), from the theme
// the logon screen showed (animelogon/shown.h) or, when that is not known, the theme it shows now.
//
// It plays here, in the person's own session and as them, rather than from the logon screen: the sound
// goes to their output device, shows as AnimeLogon in Windows' volume mixer, and is theirs to turn
// down there. It plays over other programs' sound. It does not play when sound or greetings are off in
// the settings, when the theme's greeting is off or has no sound, while Windows has the device muted or
// at zero, or once the session locks again. Every reason is written to agent.log.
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
