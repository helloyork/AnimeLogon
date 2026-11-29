// What the logon screen does to the machine for format 2 components (alc::SystemAction) and reads
// back for them (data::System): the output device's volume and mute, and the built-in screen's
// brightness. Turning the display off is the window's to do (overlay.cpp).
//
// The volume is the device the spectrum listens to (AudioSystem::ListeningDevice): the signed-in
// person's default output, else the one remembered from the last sign-in, else the system's. The
// brightness is the built-in screen's, through WMI's WmiMonitorBrightness; a machine without one
// (a desktop with external monitors, a virtual machine) has none, and its actions do nothing.
//
// A thread of its own talks to Windows, so the render thread never waits on audio or WMI: actions
// are queued for it, and what is read back moves at once to where an action puts it, so a slider
// follows the pointer before Windows answers.
#pragma once

#include <windows.h>

#include <atomic>
#include <mutex>
#include <thread>

#include "animelogon/alc.h"
#include "animelogon/data.h"

class SystemControl {
public:
    SystemControl() = default;
    SystemControl(const SystemControl &) = delete;
    SystemControl &operator=(const SystemControl &) = delete;
    ~SystemControl() { Stop(); }

    void Start();
    void Stop();

    // Queues a volume, mute or brightness action; display.off is not one of these.
    void Do(const animelogon::alc::SystemAction &action);
    // What components read now. True, setting `out`, when it changed since the last call.
    bool Read(animelogon::data::System *out);

    // Where a level ends up after `amount` (a step or a level, alc::SystemAction) from `level`, both
    // in percent; -1 when `level` is not known and the action is a step.
    static int LevelAfter(int level, animelogon::alc::SystemAction::How how, int amount);

private:
    void Run();

    std::thread thread_;
    HANDLE wake_ = nullptr;  // auto reset: something to do
    std::atomic<bool> stop_{false};

    std::mutex lock_;
    animelogon::data::System now_;  // what components read
    bool changed_ = true;
    // Asked for and not yet done, each in percent: a level to set (-1: none), or steps to add.
    int volumeSet_ = -1, volumeStep_ = 0, brightnessSet_ = -1, brightnessStep_ = 0;
    int muteWanted_ = -1;  // muted (1) or not (0) asked for; -1: neither
    unsigned asked_ = 0;  // counts actions, so what the thread reads back never undoes a newer one
};
