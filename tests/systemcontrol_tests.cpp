// What the logon screen sets for components (overlay/src/systemcontrol.h): how a level moves, and
// the volume and brightness read back from this machine, changing nothing.
#include "check.h"

#include "systemcontrol.h"

namespace {

using How = animelogon::alc::SystemAction::How;

}  // namespace

TEST(SystemControlStepsAndSetsLevels) {
    CHECK(SystemControl::LevelAfter(40, How::Step, 5) == 45 && SystemControl::LevelAfter(98, How::Step, 5) == 100);
    CHECK(SystemControl::LevelAfter(3, How::Step, -5) == 0 && SystemControl::LevelAfter(-1, How::Step, 5) == -1);
    CHECK(SystemControl::LevelAfter(-1, How::Set, 30) == 30 && SystemControl::LevelAfter(40, How::Toggle, 0) == 40);
}

TEST(SystemControlReadsWithoutChangingAnything) {
    // Whatever this machine has -- a sound device or none, a built-in screen or none -- what comes
    // back is a level from 0 to 1, or unknown.
    SystemControl system;
    system.Start();
    // The thread's first look takes a moment; what it has after two seconds.
    animelogon::data::System read;
    bool got = false;
    for (int i = 0; i < 40; ++i) {
        got = system.Read(&read) || got;
        Sleep(50);
    }
    system.Stop();
    CHECK(got);
    CHECK(read.volume == -1.0f || (read.volume >= 0.0f && read.volume <= 1.0f));
    CHECK(read.brightness == -1.0f || (read.brightness >= 0.0f && read.brightness <= 1.0f));
    CHECK(read.volume >= 0.0f || read.device.empty());
    std::printf("  volume %.2f%s (%ls), brightness %.2f\n", read.volume, read.mute ? " muted" : "", read.device.c_str(), read.brightness);
}
