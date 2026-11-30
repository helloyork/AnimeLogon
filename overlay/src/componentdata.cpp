#include "componentdata.h"

#include <sddl.h>

#include <string>
#include <vector>

#include "animelogon/log.h"

namespace {

using namespace animelogon;

constexpr DWORD kReadMs = 3000;   // the longest a request may take to arrive once connected
constexpr DWORD kWriteMs = 5000;  // and its answer to be taken

const wchar_t *OpName(componentdata::Request::Op op) {
    switch (op) {
    case componentdata::Request::Op::Read: return L"read";
    case componentdata::Request::Op::Write: return L"write";
    case componentdata::Request::Op::Secret: return L"write a secret of";
    case componentdata::Request::Op::Secrets: return L"read which secrets are filled in of";
    default: return L"list";
    }
}

}  // namespace

bool ComponentData::Start() {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(componentdata::kPipeSddl, SDDL_REVISION_1, &sd, nullptr)) return false;
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    pipe_ = CreateNamedPipeW(componentdata::kPipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                             PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 64 * 1024,
                             64 * 1024, 0, &sa);
    const DWORD e = GetLastError();
    LocalFree(sd);
    if (pipe_ == INVALID_HANDLE_VALUE) {
        ALOG(L"componentdata: cannot make the pipe (%lu) -- the Feed page cannot read or write components' data", e);
        return false;
    }
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = std::thread([this] { Serve(); });
    return true;
}

void ComponentData::Stop() {
    if (stop_) SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
    if (stop_) CloseHandle(stop_);
    stop_ = nullptr;
}

bool ComponentData::Write(const std::wstring &component, const componentdata::Write &write, expr::Value *after, std::wstring *why) {
    expr::Value now;
    {
        std::lock_guard<std::mutex> hold(lock_);
        if (!componentdata::Commit(component, write, true, &now, why)) return false;
    }
    // A backend's own writes are told to the other backends by whoever took them.
    if (observer_ && write.source != componentdata::Source::Backend) observer_(component, write, now);
    if (after) *after = std::move(now);
    return true;
}

void ComponentData::Serve() {
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    // Waits for the overlapped call in progress, at most `ms`; false when it did not finish (then
    // cancelled) or the service is stopping.
    bool stopping = false;
    auto wait = [&](DWORD ms) {
        HANDLE both[] = {ov.hEvent, stop_};
        const DWORD r = WaitForMultipleObjects(2, both, FALSE, ms);
        if (r == WAIT_OBJECT_0) return true;
        stopping = stopping || r == WAIT_OBJECT_0 + 1;
        CancelIoEx(pipe_, &ov);
        DWORD ignored = 0;
        GetOverlappedResult(pipe_, &ov, &ignored, TRUE);
        return false;
    };
    std::vector<char> chunk(64 * 1024);
    while (!stopping) {
        ResetEvent(ov.hEvent);
        DWORD done = 0;
        BOOL ok = ConnectNamedPipe(pipe_, &ov);
        DWORD e = ok ? ERROR_SUCCESS : GetLastError();
        if (e == ERROR_IO_PENDING) {
            if (!wait(INFINITE)) break;
            ok = GetOverlappedResult(pipe_, &ov, &done, FALSE);
            e = ok ? ERROR_SUCCESS : GetLastError();
        }
        if (e != ERROR_SUCCESS && e != ERROR_PIPE_CONNECTED) {
            DisconnectNamedPipe(pipe_);
            if (WaitForSingleObject(stop_, 1000) == WAIT_OBJECT_0) break;
            continue;
        }
        // The whole request, one message, however many reads it takes.
        std::string request;
        bool whole = false;
        while (!stopping && request.size() <= componentdata::kMaxMessage) {
            ResetEvent(ov.hEvent);
            ok = ReadFile(pipe_, chunk.data(), (DWORD)chunk.size(), &done, &ov);
            e = ok ? ERROR_SUCCESS : GetLastError();
            if (e == ERROR_IO_PENDING) {
                if (!wait(kReadMs)) break;
                ok = GetOverlappedResult(pipe_, &ov, &done, FALSE);
                e = ok ? ERROR_SUCCESS : GetLastError();
            }
            if (e != ERROR_SUCCESS && e != ERROR_MORE_DATA) break;
            request.append(chunk.data(), done);
            if (e == ERROR_SUCCESS) {
                whole = true;
                break;
            }
        }
        if (!whole || stopping) {
            DisconnectNamedPipe(pipe_);
            continue;
        }
        ULONG session = 0;
        GetNamedPipeClientSessionId(pipe_, &session);
        componentdata::Request q;
        componentdata::Answer a;
        std::wstring why;
        componentdata::Request::Op op = componentdata::Request::Op::Read;
        if (!componentdata::DecodeRequest(request, &q, &why)) {
            a.why = L"the request is not one the service takes: " + why;
            ALOG(L"componentdata: a request from session %lu was refused -- %s", session, a.why.c_str());
        } else {
            op = q.op;
            {
                std::lock_guard<std::mutex> hold(lock_);
                a = componentdata::Serve(q, true);
            }
            if (q.op == componentdata::Request::Op::Write && a.ok && observer_)
                observer_(q.component, componentdata::Write{componentdata::Source::Feed, componentdata::Block::Store, q.changes}, a.block);
            // A secret's value is never logged nor passed on here: only that the component's changed.
            if (q.op == componentdata::Request::Op::Secret) {
                ALOG(L"componentdata: the Feed page in session %lu %s a secret of %s%s%s", session, a.ok ? L"wrote" : L"could not write",
                     q.component.c_str(), a.ok ? L"" : L" -- ", a.ok ? L"" : a.why.c_str());
                if (a.ok && secretsObserver_) secretsObserver_(q.component);
            }
            // What was written is not logged, only that it was: the Feed holds people's own words.
            if (q.op == componentdata::Request::Op::Write)
                ALOG(L"componentdata: the Feed page in session %lu %s %zu key(s) of %s%s%s", session, a.ok ? L"wrote" : L"could not write",
                     q.changes.size(), q.component.c_str(), a.ok ? L"" : L" -- ", a.ok ? L"" : a.why.c_str());
            else if (!a.ok)
                ALOG(L"componentdata: the Feed page in session %lu could not %s %s -- %s", session, OpName(q.op), q.component.c_str(), a.why.c_str());
        }
        const std::string answer = componentdata::EncodeAnswer(op, a);
        ResetEvent(ov.hEvent);
        ok = WriteFile(pipe_, answer.data(), (DWORD)answer.size(), &done, &ov);
        e = ok ? ERROR_SUCCESS : GetLastError();
        if (e == ERROR_IO_PENDING && wait(kWriteMs)) GetOverlappedResult(pipe_, &ov, &done, FALSE);
        // The client closes its end once it has the answer, which ends this read; disconnecting
        // before then would throw away what it has not read. One that does neither is let go
        // after a while rather than waited for.
        if (e == ERROR_SUCCESS || e == ERROR_IO_PENDING) {
            ResetEvent(ov.hEvent);
            char spare;
            ok = ReadFile(pipe_, &spare, 1, &done, &ov);
            if (!ok && GetLastError() == ERROR_IO_PENDING) wait(kWriteMs);
        }
        DisconnectNamedPipe(pipe_);
    }
    CloseHandle(ov.hEvent);
}
