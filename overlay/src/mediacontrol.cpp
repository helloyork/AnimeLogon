#include "mediacontrol.h"

#include "animelogon/live.h"
#include "animelogon/log.h"
#include "animelogon/text.h"

namespace al = animelogon;

namespace {

uint64_t NowTicks() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
}

}  // namespace

void MediaControl::Do(const std::wstring &words, const al::alc::MediaAction &action) {
    std::lock_guard<std::mutex> hold(lock_);
    // A play/pause press goes as what it meant of what is shown (mediaexpect::Intent).
    const al::alc::MediaAction meant = mediaexpect::Intent(action, shown_);
    expect_ = mediaexpect::After(meant, shown_, live_, NowTicks());
    const wchar_t *intent = mediaexpect::Words(meant);
    const std::string bytes = al::ToUtf8(intent && meant.what != action.what ? std::wstring(intent) : words);
    if (bytes.size() > al::live::kMaxActionBytes) return;
    // A place dragged to is sent once the drag rests; anything else at once.
    if (action.what == al::alc::MediaAction::What::Progress && !action.relative) {
        resting_ = bytes;
        restingAt_ = GetTickCount64();
        return;
    }
    queue_.push_back(bytes);
    if (!thread_.joinable()) thread_ = std::thread([this] { Run(); });
    wake_.notify_one();
}

void MediaControl::Tick() {
    std::lock_guard<std::mutex> hold(lock_);
    if (resting_.empty() || GetTickCount64() - restingAt_ < kRestMs) return;
    queue_.push_back(std::move(resting_));
    resting_.clear();
    if (!thread_.joinable()) thread_ = std::thread([this] { Run(); });
    wake_.notify_one();
}

al::data::Media MediaControl::Shown(const al::data::Media &live, uint64_t now) {
    std::lock_guard<std::mutex> hold(lock_);
    live_ = live;
    shown_ = mediaexpect::Show(live, expect_, now);
    return shown_;
}

void MediaControl::Stop() {
    {
        std::lock_guard<std::mutex> hold(lock_);
        stop_ = true;
    }
    wake_.notify_one();
    if (thread_.joinable()) thread_.join();
}

void MediaControl::Run() {
    for (;;) {
        std::string action;
        {
            std::unique_lock<std::mutex> hold(lock_);
            wake_.wait(hold, [&] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            action = std::move(queue_.front());
            queue_.pop_front();
        }
        if (const DWORD error = Send(action)) ALOG(L"media: the service's pipe could not take %S (error %lu)", action.c_str(), error);
    }
}

DWORD MediaControl::Send(const std::string &action) {
    for (int attempt = 0; attempt < 5; ++attempt) {
        // Whoever serves the pipe may learn who this is, not act as it: this runs as the system account.
        HANDLE pipe = CreateFileW(al::live::kControlPipeName, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                  SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            // Busy with another action, or another overlay's: in a moment.
            const DWORD error = GetLastError();
            if (error != ERROR_PIPE_BUSY) return error;
            WaitNamedPipeW(al::live::kControlPipeName, 200);
            continue;
        }
        DWORD wrote = 0;
        DWORD error = ERROR_SUCCESS;
        if (!WriteFile(pipe, action.data(), (DWORD)action.size(), &wrote, nullptr)) error = GetLastError();
        else if (wrote != action.size()) error = ERROR_WRITE_FAULT;
        // Until the service has read it, so closing the pipe cannot lose it.
        else error = Taken(pipe);
        CloseHandle(pipe);
        return error;
    }
    return ERROR_PIPE_BUSY;
}
