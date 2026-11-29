// animelogon.exe --agent: runs in the signed-in person's own session, started and ended by the
// service. It keeps the person's lock screen picture -- the sign-in background -- to the picture of
// the theme shown (lockscreen.h). While the theme in use shows what is playing and settings.ini's
// `media` is on, it also reads Windows' media controls (the same ones its volume flyout shows) and
// sends what it finds to the service, which keeps it for the lock screen (animelogon/live.h); while
// the computer is locked, the service may pass down what the lock screen's components ask of what
// plays (play, pause, next, seek: alc::MediaAction), which it carries out with the same controls.
// When the person reaches their desktop from a logon screen whose theme's scene has a greeting, it
// plays it (greeting.h). No window, no network.
#pragma once
#include <memory>
#include "animelogon/data.h"

namespace app {

int RunAgent();
class PreviewMedia {
public:
    PreviewMedia();
    ~PreviewMedia();
    animelogon::data::Media Get(bool enabled, bool *ready = nullptr);
private:
    struct State;
    std::unique_ptr<State> s_;
};

}  // namespace app
