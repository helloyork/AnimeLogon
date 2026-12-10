#include "answering.h"

#include <objbase.h>

#include <exception>
#include <system_error>

namespace app {

template <class T>
Aside<T>::Aside(HWND window, UINT message) : window_(window), message_(message) {
    try {
        thread_ = std::thread([this] { Loop(); });
    } catch (const std::system_error &) {
        // Run makes each answer where it is asked for.
    }
}

template <class T>
Aside<T>::~Aside() {
    {
        std::lock_guard<std::mutex> hold(m_);
        stop_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

template <class T>
bool Aside<T>::Run(uint64_t id, Make make) {
    if (!thread_.joinable()) {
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
    {
        std::lock_guard<std::mutex> hold(m_);
        queue_.emplace_back(id, std::move(make));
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
    for (;;) {
        cv_.wait(hold, [&] { return stop_ || !queue_.empty(); });
        if (stop_) break;
        auto [id, make] = std::move(queue_.front());
        queue_.pop_front();
        hold.unlock();
        Body body;
        try {
            body = std::make_shared<const T>(make());
        } catch (const std::exception &) {
            // Not made, as one that could not be drawn: the request is answered without it.
        }
        // What the job held goes here, not on the window's thread.
        make = nullptr;
        hold.lock();
        made_.emplace_back(id, std::move(body));
        PostMessageW(window_, message_, 0, 0);
    }
    hold.unlock();
    if (SUCCEEDED(com)) CoUninitialize();
}

template class Aside<std::vector<uint8_t>>;
template class Aside<std::wstring>;

}  // namespace app
