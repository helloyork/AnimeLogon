#include "lsp.h"

#include <windows.h>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "animelogon/text.h"
#include "devpipe.h"
#include "json.h"
#include "lspservice.h"

namespace animelogon::lsp {

namespace {

double Now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

int Run(Docs docs, const std::wstring &version) {
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    Service service(std::move(docs), version);
    std::mutex lock;
    std::condition_variable arrived;
    std::deque<std::string> inbox;
    bool ended = false;
    // Messages are read on a thread of their own, so that a check falls due while none comes.
    std::thread reader([&] {
        std::string buffer, body;
        char chunk[65536];
        for (;;) {
            bool bad = false;
            while (devtool::Unframe(&buffer, &body, &bad)) {
                std::lock_guard<std::mutex> hold(lock);
                inbox.push_back(std::move(body));
                arrived.notify_one();
            }
            DWORD got = 0;
            if (bad || !ReadFile(in, chunk, sizeof(chunk), &got, nullptr) || !got) break;
            buffer.append(chunk, got);
        }
        std::lock_guard<std::mutex> hold(lock);
        ended = true;
        arrived.notify_one();
    });
    auto send = [out](const std::wstring &body) {
        const std::string frame = devtool::Frame(ToUtf8(body));
        DWORD wrote = 0;
        WriteFile(out, frame.data(), (DWORD)frame.size(), &wrote, nullptr);
    };
    for (;;) {
        std::string body;
        bool have = false, closed = false;
        {
            std::unique_lock<std::mutex> hold(lock);
            const double due = service.NextDue();
            const auto ready = [&] { return !inbox.empty() || ended; };
            if (std::isinf(due)) arrived.wait(hold, ready);
            else arrived.wait_for(hold, std::chrono::duration<double>(std::max(0.0, due - Now())), ready);
            if (!inbox.empty()) {
                body = std::move(inbox.front());
                inbox.pop_front();
                have = true;
            }
            closed = ended && inbox.empty();
        }
        if (have) {
            json::Value message;
            if (json::Parse(FromUtf8(body), &message))
                for (const std::wstring &reply : service.Handle(message, Now())) send(reply);
            if (service.exited()) break;
        }
        for (const std::wstring &note : service.RunDue(Now())) send(note);
        if (closed) break;
    }
    // The reader may be waiting on stdin still; the process ends with it.
    reader.detach();
    return service.exitCode();
}

}  // namespace animelogon::lsp
