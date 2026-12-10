// Answers to the page's requests made on a thread of their own, so that the window's thread is not held while a
// large picture is drawn or encoded (host.cpp OnResource): the request waits meanwhile, and the window is told,
// with a message posted to it, that answers are there to be taken.
//
// What is made there may use nothing of the window's: a job takes copies of what it needs. The thread is in the
// multithreaded apartment, for WIC. Jobs are made one after another, in the order given.
#pragma once

#include <windows.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace app {

class Answering {
public:
    using Body = std::shared_ptr<const std::vector<uint8_t>>;
    using Make = std::function<std::vector<uint8_t>()>;

    // Posts `message` to `window` whenever answers have been made.
    Answering(HWND window, UINT message);
    // Waits for the job being made; those queued are dropped.
    ~Answering();
    Answering(const Answering &) = delete;
    Answering &operator=(const Answering &) = delete;

    // Makes the answer numbered `id`. False when there is no thread to make it on: it is made here then, and
    // the window told as ever.
    bool Run(uint64_t id, Make make);
    // The answers made since, by their numbers; an empty body for one that could not be made.
    std::vector<std::pair<uint64_t, Body>> Take();

private:
    void Loop();

    HWND window_;
    UINT message_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::pair<uint64_t, Make>> queue_;
    std::vector<std::pair<uint64_t, Body>> made_;
    bool stop_ = false;
    std::thread thread_;
};

}  // namespace app
