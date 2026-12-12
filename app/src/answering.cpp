#include "answering.h"

#include <objbase.h>

#include <algorithm>
#include <exception>
#include <system_error>

namespace app {

template <class T>
Aside<T>::Aside(HWND window, UINT message, int threads) : window_(window), message_(message) {
    try {
        for (int n = 0; n < std::max(1, threads); ++n) threads_.emplace_back([this] { Loop(); });
    } catch (const std::system_error &) {
        // Run makes each answer where it is asked for, when there is no thread at all.
    }
}

template <class T>
Aside<T>::~Aside() {
    {
        std::lock_guard<std::mutex> hold(m_);
        stop_ = true;
    }
    cv_.notify_all();
    for (std::thread &t : threads_) t.join();
    // Those queued go only now: what they hold may be in use by the one being made until it ends.
}

template <class T>
bool Aside<T>::Run(uint64_t id, Make make, const std::wstring &key) {
    if (threads_.empty()) {
        Body body;
        try {
            body = std::make_shared<const T>(make());
        } catch (const std::exception &) {
        }
        std::lock_guard<std::mutex> hold(m_);
        made_.emplace_back(id, std::move(body));
        PostMessageW(window_, message_, 0, 0);
        return false;
    }
    Make replaced;  // let go of after the lock
    {
        std::lock_guard<std::mutex> hold(m_);
        const auto same = key.empty() ? queue_.end() : std::find_if(queue_.begin(), queue_.end(), [&](const Job &j) { return j.key == key; });
        if (same != queue_.end()) {
            same->ids.push_back(id);
            replaced = std::exchange(same->make, std::move(make));
        } else {
            queue_.push_back({{id}, std::move(make), key});
        }
    }
    cv_.notify_all();
    return true;
}

template <class T>
std::vector<std::pair<uint64_t, typename Aside<T>::Body>> Aside<T>::Take() {
    std::lock_guard<std::mutex> hold(m_);
    return std::exchange(made_, {});
}

template <class T>
void Aside<T>::Loop() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::unique_lock<std::mutex> hold(m_);
    // The first job queued whose key no other thread is making.
    const auto next = [&] {
        return std::find_if(queue_.begin(), queue_.end(), [&](const Job &j) {
            return j.key.empty() || std::find(making_.begin(), making_.end(), j.key) == making_.end();
        });
    };
    for (;;) {
        cv_.wait(hold, [&] { return stop_ || next() != queue_.end(); });
        if (stop_) break;
        const auto at = next();
        Job job = std::move(*at);
        queue_.erase(at);
        if (!job.key.empty()) making_.push_back(job.key);
        hold.unlock();
        Body body;
        try {
            body = std::make_shared<const T>(job.make());
        } catch (const std::exception &) {
            // Not made, as one that could not be drawn: the request is answered without it.
        }
        // What the job held goes here, not on the window's thread.
        job.make = nullptr;
        hold.lock();
        if (!job.key.empty()) making_.erase(std::find(making_.begin(), making_.end(), job.key));
        for (const uint64_t id : job.ids) made_.emplace_back(id, body);
        PostMessageW(window_, message_, 0, 0);
        // A job of the same key may begin now.
        cv_.notify_all();
    }
    hold.unlock();
    if (SUCCEEDED(com)) CoUninitialize();
}

template class Aside<std::vector<uint8_t>>;
template class Aside<std::wstring>;

}  // namespace app
