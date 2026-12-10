#include "answering.h"

#include <objbase.h>

#include <exception>
#include <system_error>

namespace app {

Answering::Answering(HWND window, UINT message) : window_(window), message_(message) {
    try {
        thread_ = std::thread([this] { Loop(); });
    } catch (const std::system_error &) {
        // Run makes each answer where it is asked for.
    }
}

Answering::~Answering() {
    {
        std::lock_guard<std::mutex> hold(m_);
        stop_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

bool Answering::Run(uint64_t id, Make make) {
    if (!thread_.joinable()) {
        Body body;
        try {
            body = std::make_shared<const std::vector<uint8_t>>(make());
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

std::vector<std::pair<uint64_t, Answering::Body>> Answering::Take() {
    std::lock_guard<std::mutex> hold(m_);
    return std::exchange(made_, {});
}

void Answering::Loop() {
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
            body = std::make_shared<const std::vector<uint8_t>>(make());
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

}  // namespace app
