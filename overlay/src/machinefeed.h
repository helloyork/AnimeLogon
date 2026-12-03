// How busy the machine is and how it is connected, for format 2 components (data::Machine,
// data::Network): processor time, memory, the space on Windows' drive, the graphics adapters'
// busiest engine, when Windows started, whether a restart waits to finish updates; and whether the
// machine reaches the internet, over what, the network's name and a Wi-Fi signal.
//
// A thread of its own reads them, so the render thread never waits on a performance counter, the
// network list's COM objects or the WLAN service. It runs only while a component on the screen reads
// them, and reads only what is wanted: processor, memory and graphics each second and the drive each
// half minute (the counters); when Windows started once and the restart each half minute, without
// the counters; the network every two seconds.
#pragma once

#include <windows.h>

#include <atomic>
#include <mutex>
#include <thread>

#include "animelogon/data.h"

class MachineFeed {
public:
    MachineFeed() = default;
    MachineFeed(const MachineFeed &) = delete;
    MachineFeed &operator=(const MachineFeed &) = delete;
    ~MachineFeed() { Stop(); }

    // Starts the thread if it is not running and adds to what it reads; never takes away. `machine`:
    // the counters; `network`; `boot`: when Windows started and whether a restart waits.
    void Want(bool machine, bool network, bool boot = false);
    void Stop();

    // What components read now. True, setting both, when either changed since the last call.
    bool Read(animelogon::data::Machine *machine, animelogon::data::Network *network);
    // Whether the network has been read since the thread started: until then Read gives no network,
    // which a machine without one gives as well.
    bool NetworkRead() const { return networkRead_; }

private:
    void Run();

    std::thread thread_;
    HANDLE wake_ = nullptr;  // auto reset: stop, or something more is wanted
    std::atomic<bool> stop_{false};
    std::atomic<bool> wantMachine_{false}, wantNetwork_{false}, wantBoot_{false};
    std::atomic<bool> networkRead_{false};

    std::mutex lock_;
    animelogon::data::Machine machine_;
    animelogon::data::Network network_;
    bool changed_ = false;
};
