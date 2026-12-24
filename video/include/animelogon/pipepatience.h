// Reading a pipe waits for as long as a child holds its other end open and writes nothing, which one stuck in
// someone's file does for ever. A Patience gives up a read of its pipe that has waited too long: the read then
// fails, as it does when the child ends. Whoever reads says when a read begins and ends (Waits); the time a
// reader spends on what it has read does not count, and neither does the time the machine sleeps, during which
// the child does not run either.
#pragma once

#include <windows.h>

#include <atomic>
#include <thread>

namespace animelogon::video {

class Patience {
public:
    // Reads of `pipe`, in this process, that have waited `ms`. The pipe outlives this.
    Patience(HANDLE pipe, ULONGLONG ms)
        : thread_([this, pipe, ms] {
              while (!over_.load()) {
                  // `since` may be a moment ahead of the clock (Waits sets its lowest bit), so the difference
                  // is taken only once the clock has passed it.
                  const ULONGLONG since = waiting_.load(), now = Now();
                  if (since && now > since && (now - since) / 10000 > ms) {
                      ranOut_ = true;
                      // Again every time round: the first may have come before the read was under way.
                      CancelIoEx(pipe, nullptr);
                  }
                  Sleep(50);
              }
          }) {}
    ~Patience() {
        over_ = true;
        thread_.join();
    }
    Patience(const Patience &) = delete;
    Patience &operator=(const Patience &) = delete;

    void Waits(bool reading) { waiting_ = reading ? Now() | 1 : 0; }
    // Whether a read was given up.
    bool RanOut() const { return ranOut_.load(); }

private:
    // The time this machine has run awake, in units of 100 ns.
    static ULONGLONG Now() {
        ULONGLONG now = 0;
        QueryUnbiasedInterruptTime(&now);
        return now;
    }

    // Before the thread, which reads them from its first moment.
    std::atomic<ULONGLONG> waiting_{0};  // when the read under way began; 0: none is
    std::atomic<bool> ranOut_{false}, over_{false};
    std::thread thread_;
};

}  // namespace animelogon::video
