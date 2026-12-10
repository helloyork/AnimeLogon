// Answers to the page's requests made on a thread of their own, so that the window's thread is not held while
// they are made: a large picture drawn or encoded (host.cpp OnResource), the weights of a layer's bones worked out
// and written (host_rig.cpp). The request waits meanwhile, and the window is told, with a message posted to it,
// that answers are there to be taken.
//
// What is made there may use nothing of the window's: a job takes copies of what it needs. The thread is in the
// multithreaded apartment, for WIC. Jobs are made one after another, in the order given, so answers to the same
// question come in the order it was asked.
#pragma once

#include <windows.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace app {

// `T` is what an answer is: the bytes of a response, the text of a message.
template <class T>
class Aside {
public:
    using Body = std::shared_ptr<const T>;
    using Make = std::function<T()>;

    // Posts `message` to `window` whenever answers have been made.
    Aside(HWND window, UINT message);
    // Waits for the job being made; those queued are dropped.
    ~Aside();
    Aside(const Aside &) = delete;
    Aside &operator=(const Aside &) = delete;

    // Makes the answer numbered `id`. False when there is no thread to make it on: it is made here then, and
    // the window told as ever.
    bool Run(uint64_t id, Make make);
    // The answers made since, by their numbers, in the order they were asked for; a null body for one that
    // could not be made.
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

// The bodies of responses to the page's requests for resources.
using Answering = Aside<std::vector<uint8_t>>;
// Messages to the page, as JSON text.
using Messaging = Aside<std::wstring>;

extern template class Aside<std::vector<uint8_t>>;
extern template class Aside<std::wstring>;

}  // namespace app
