#include "animelogon/backendlink.h"

#include <algorithm>

namespace animelogon::backend {

Link::Link() {
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    arrived_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

Link::~Link() {
    Stop();
    for (HANDLE h : {stop_, wake_, arrived_})
        if (h) CloseHandle(h);
}

void Link::Start(HANDLE pipe) {
    Stop();
    ResetEvent(stop_);
    pipe_ = pipe;
    {
        std::lock_guard<std::mutex> hold(lock_);
        outbox_.clear();
        inbox_.clear();
        inboxBytes_ = 0;
        open_ = true;
    }
    thread_ = std::thread([this] { Run(); });
}

void Link::Send(const Message &message) {
    std::string payload = Encode(message);
    if (payload.size() > kMaxMessage) return;
    std::string frame;
    for (int i = 0; i < 4; ++i) frame += (char)((uint32_t)payload.size() >> (8 * i));
    frame += payload;
    std::lock_guard<std::mutex> hold(lock_);
    if (!open_) return;
    outbox_.push_back(std::move(frame));
    SetEvent(wake_);
}

std::vector<Message> Link::Take() {
    std::lock_guard<std::mutex> hold(lock_);
    std::vector<Message> out(std::make_move_iterator(inbox_.begin()), std::make_move_iterator(inbox_.end()));
    inbox_.clear();
    inboxBytes_ = 0;
    return out;
}

bool Link::Open() const {
    std::lock_guard<std::mutex> hold(lock_);
    return open_;
}

void Link::Stop() {
    if (stop_) SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    std::lock_guard<std::mutex> hold(lock_);
    open_ = false;
}

void Link::Run() {
    OVERLAPPED readOv{}, writeOv{};
    readOv.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    writeOv.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::vector<char> buffer(64 * 1024);
    std::string pending;  // bytes read and not yet a whole frame
    bool reading = false, ok = readOv.hEvent && writeOv.hEvent;
    // Issues a read; false when the pipe broke.
    auto read = [&] {
        ResetEvent(readOv.hEvent);
        DWORD got = 0;
        if (ReadFile(pipe_, buffer.data(), (DWORD)buffer.size(), &got, &readOv) || GetLastError() == ERROR_IO_PENDING ||
            GetLastError() == ERROR_MORE_DATA) {
            reading = true;
            return true;
        }
        return false;
    };
    // Takes whole frames out of what was read; false when one breaks the rules.
    auto frames = [&] {
        for (;;) {
            if (pending.size() < 4) return true;
            const uint32_t n = (uint8_t)pending[0] | (uint8_t)pending[1] << 8 | (uint8_t)pending[2] << 16 | (uint32_t)(uint8_t)pending[3] << 24;
            if (n > kMaxMessage) return false;
            if (pending.size() < 4 + (size_t)n) return true;
            Message m;
            if (!Decode(std::string_view(pending).substr(4, n), &m)) return false;
            pending.erase(0, 4 + (size_t)n);
            {
                std::lock_guard<std::mutex> hold(lock_);
                // More than the owner takes: the other end is not to be kept up with.
                if (inbox_.size() >= kMaxInbox || inboxBytes_ + n > kMaxInboxBytes) return false;
                inbox_.push_back(std::move(m));
                inboxBytes_ += n;
            }
            SetEvent(arrived_);
        }
    };
    ok = ok && read();
    while (ok) {
        HANDLE events[] = {stop_, readOv.hEvent, wake_};
        const DWORD r = WaitForMultipleObjects(3, events, FALSE, INFINITE);
        if (r == WAIT_OBJECT_0) break;
        if (r == WAIT_OBJECT_0 + 1) {
            DWORD got = 0;
            const BOOL done = GetOverlappedResult(pipe_, &readOv, &got, FALSE);
            if (!done && GetLastError() != ERROR_MORE_DATA) break;
            reading = false;
            pending.append(buffer.data(), got);
            if (pending.size() > kMaxMessage + 4 + buffer.size() || !frames()) break;
            ok = read();
            continue;
        }
        if (r != WAIT_OBJECT_0 + 2) break;
        // Something to write: each frame whole, before the next.
        for (;;) {
            std::string frame;
            {
                std::lock_guard<std::mutex> hold(lock_);
                if (outbox_.empty()) break;
                frame = std::move(outbox_.front());
                outbox_.pop_front();
            }
            size_t at = 0;
            while (ok && at < frame.size()) {
                ResetEvent(writeOv.hEvent);
                DWORD wrote = 0;
                const DWORD chunk = (DWORD)std::min<size_t>(frame.size() - at, 1 << 20);
                if (!WriteFile(pipe_, frame.data() + at, chunk, &wrote, &writeOv)) {
                    if (GetLastError() != ERROR_IO_PENDING) {
                        ok = false;
                        break;
                    }
                    HANDLE waits[] = {stop_, writeOv.hEvent};
                    const DWORD w = WaitForMultipleObjects(2, waits, FALSE, kWriteMs);
                    if (w != WAIT_OBJECT_0 + 1) {
                        // Stopping, or the other end is not reading: given up.
                        CancelIoEx(pipe_, &writeOv);
                        GetOverlappedResult(pipe_, &writeOv, &wrote, TRUE);
                        ok = false;
                        break;
                    }
                    if (!GetOverlappedResult(pipe_, &writeOv, &wrote, FALSE)) {
                        ok = false;
                        break;
                    }
                }
                at += wrote;
            }
            if (!ok) break;
        }
    }
    if (reading) {
        DWORD ignored = 0;
        CancelIoEx(pipe_, &readOv);
        GetOverlappedResult(pipe_, &readOv, &ignored, TRUE);
    }
    for (HANDLE h : {readOv.hEvent, writeOv.hEvent})
        if (h) CloseHandle(h);
    {
        std::lock_guard<std::mutex> hold(lock_);
        open_ = false;
        outbox_.clear();
    }
    SetEvent(arrived_);
}

bool ServedByService(HANDLE pipe) {
    ULONG session = 1;
    return GetNamedPipeServerSessionId(pipe, &session) && session == 0;
}

HANDLE OpenServicePipe(const wchar_t *name) {
    // Whoever serves the pipe may learn who this is, not act as it: the overlay that opens it is SYSTEM.
    HANDLE h = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    if (!ServedByService(h)) {
        CloseHandle(h);
        return nullptr;
    }
    return h;
}

}  // namespace animelogon::backend
