#include "feeddata.h"

#include <vector>

#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"

namespace app::feeddata {
namespace {

using namespace animelogon;

constexpr DWORD kBusyMs = 2000;    // how long to wait for the pipe while another window uses it
constexpr DWORD kAnswerMs = 5000;  // how long to wait for the service's answer
constexpr auto kFresh = std::chrono::seconds(3);  // how long a store read for previews is used

// Waits for an overlapped call on `h` at most `ms`; false (then cancelled) when it does not finish.
bool Finish(HANDLE h, OVERLAPPED *ov, DWORD ms, DWORD *done, DWORD *error) {
    if (WaitForSingleObject(ov->hEvent, ms) != WAIT_OBJECT_0) {
        CancelIoEx(h, ov);
        GetOverlappedResult(h, ov, done, TRUE);
        *error = ERROR_TIMEOUT;
        return false;
    }
    const BOOL ok = GetOverlappedResult(h, ov, done, FALSE);
    *error = ok ? ERROR_SUCCESS : GetLastError();
    return ok || *error == ERROR_MORE_DATA;
}

}  // namespace

bool Ask(const componentdata::Request &request, componentdata::Answer *answer, std::wstring *why, bool *reachable) {
    if (reachable) *reachable = true;
    // A sandbox's copy, here and now, as the service would.
    if (!paths::Sandbox().empty()) {
        *answer = componentdata::Serve(request, false);
        return true;
    }
    HANDLE h = INVALID_HANDLE_VALUE;
    const ULONGLONG until = GetTickCount64() + kBusyMs;
    while (true) {
        h = CreateFileW(componentdata::kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            // Only the service, in session 0, serves it. A pipe of that name made by anything else
            // (another person's program, while the service restarts) is told nothing: not the
            // Feed page's writes, and not the secrets they may carry.
            ULONG server = 1;
            if (!GetNamedPipeServerSessionId(h, &server) || server != 0) {
                CloseHandle(h);
                if (reachable) *reachable = false;
                if (why) *why = L"the pipe is not the service's";
                return false;
            }
            break;
        }
        const DWORD e = GetLastError();
        const ULONGLONG now = GetTickCount64();
        if (e != ERROR_PIPE_BUSY || now >= until || !WaitNamedPipeW(componentdata::kPipeName, (DWORD)(until - now))) {
            if (reachable) *reachable = e == ERROR_PIPE_BUSY;
            if (why) *why = e == ERROR_PIPE_BUSY ? L"the service is busy" : Format(L"the service is not there (%lu)", e);
            return false;
        }
    }
    DWORD mode = PIPE_READMODE_MESSAGE;
    SetNamedPipeHandleState(h, &mode, nullptr, nullptr);
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const std::string message = componentdata::EncodeRequest(request);
    DWORD done = 0, e = ERROR_SUCCESS;
    bool ok = WriteFile(h, message.data(), (DWORD)message.size(), &done, &ov) != FALSE;
    if (!ok && GetLastError() == ERROR_IO_PENDING) ok = Finish(h, &ov, kAnswerMs, &done, &e);
    else if (!ok) e = GetLastError();
    std::string reply;
    std::vector<char> chunk(64 * 1024);
    while (ok) {
        ResetEvent(ov.hEvent);
        const BOOL read = ReadFile(h, chunk.data(), (DWORD)chunk.size(), &done, &ov);
        e = read ? ERROR_SUCCESS : GetLastError();
        if (!read && e == ERROR_IO_PENDING) ok = Finish(h, &ov, kAnswerMs, &done, &e);
        else ok = read || e == ERROR_MORE_DATA;
        if (!ok) break;
        reply.append(chunk.data(), done);
        if (e != ERROR_MORE_DATA) break;
        if (reply.size() > componentdata::kMaxMessage) {
            ok = false;
            e = ERROR_INVALID_DATA;
        }
    }
    CloseHandle(ov.hEvent);
    CloseHandle(h);
    if (!ok) {
        if (why) *why = Format(L"the service did not answer (%lu)", e);
        return false;
    }
    std::wstring bad;
    if (!componentdata::DecodeAnswer(reply, request.op, answer, &bad)) {
        if (why) *why = L"the service's answer could not be read: " + bad;
        return false;
    }
    return true;
}

std::shared_ptr<const expr::Value> Cache::ForFolder(const std::wstring &folder) {
    const size_t slash = folder.find_last_of(L'\\');
    const std::wstring id = slash == std::wstring::npos ? folder : folder.substr(slash + 1);
    // An installed component's folder, or a built-in one's data folder (components.h).
    if (!IsComponentId(id) || _wcsicmp(ComponentDir(id).c_str(), folder.c_str()) != 0) return nullptr;
    return Get(id);
}

std::shared_ptr<const expr::Value> Cache::Get(const std::wstring &component) {
    // A sandbox reads its stores here, in this process, and reading one loads its component, which
    // asks for stores again (a choice from the store): that second asking gets none.
    static thread_local bool asking = false;
    if (asking) return nullptr;
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> hold(lock_);
        const auto it = entries_.find(component);
        if (it != entries_.end() && now - it->second.at < kFresh) return it->second.store;
    }
    struct Asking {
        Asking() { asking = true; }
        ~Asking() { asking = false; }
    } scope;
    componentdata::Request q;
    q.op = componentdata::Request::Op::Read;
    q.component = component;
    componentdata::Answer a;
    std::shared_ptr<const expr::Value> store;
    if (Ask(q, &a, nullptr) && a.ok) store = std::make_shared<const expr::Value>(a.block);
    std::lock_guard<std::mutex> hold(lock_);
    entries_[component] = {store, now};
    return store;
}

void Cache::Put(const std::wstring &component, const expr::Value &store) {
    std::lock_guard<std::mutex> hold(lock_);
    entries_[component] = {std::make_shared<const expr::Value>(store), std::chrono::steady_clock::now()};
}

void Cache::Forget() {
    std::lock_guard<std::mutex> hold(lock_);
    entries_.clear();
}

}  // namespace app::feeddata
