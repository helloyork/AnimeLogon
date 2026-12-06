#include "devpipe.h"

#include <sddl.h>

#include <algorithm>
#include <cstring>

#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

namespace animelogon::devtool {

std::wstring PipeName(const std::wstring &folder) {
    wchar_t full[MAX_PATH * 4]{};
    const DWORD n = GetFullPathNameW(folder.c_str(), ARRAYSIZE(full), full, nullptr);
    std::wstring path = n && n < ARRAYSIZE(full) ? std::wstring(full, n) : folder;
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    for (wchar_t &c : path) c = (wchar_t)towlower(c);
    const std::string utf8 = ToUtf8(path);
    return L"\\\\.\\pipe\\AnimeLogon.Dev." + Sha256Of(utf8.data(), utf8.size()).substr(0, 16);
}

bool PipeSddl(std::wstring *sddl) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    std::vector<uint8_t> info;
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    info.resize(size ? size : 1);
    const bool read = size && GetTokenInformation(token, TokenUser, info.data(), size, &size);
    CloseHandle(token);
    if (!read) return false;
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER *>(info.data())->User.Sid, &text)) return false;
    // Protected, so nothing is inherited; one entry, the user's. No entry for ALL APPLICATION
    // PACKAGES, so no AppContainer opens it.
    *sddl = L"D:P(A;;GA;;;" + std::wstring(text) + L")";
    LocalFree(text);
    return true;
}

std::string Frame(const std::string &body) { return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body; }

bool Unframe(std::string *buffer, std::string *body, bool *bad) {
    *bad = false;
    const size_t end = buffer->find("\r\n\r\n");
    if (end == std::string::npos) {
        *bad = buffer->size() > 4096;  // a header that long is not one
        return false;
    }
    size_t length = std::string::npos;
    for (size_t at = 0; at < end;) {
        size_t eol = buffer->find("\r\n", at);
        if (eol == std::string::npos || eol > end) eol = end;
        const std::string line = buffer->substr(at, eol - at);
        static const char kLength[] = "content-length:";
        if (line.size() > sizeof(kLength) - 1 && _strnicmp(line.c_str(), kLength, sizeof(kLength) - 1) == 0) {
            size_t i = sizeof(kLength) - 1;
            while (i < line.size() && line[i] == ' ') ++i;
            size_t value = 0, digits = 0;
            while (i < line.size() && line[i] >= '0' && line[i] <= '9' && digits < 10) value = value * 10 + (line[i++] - '0'), ++digits;
            if (digits && i == line.size()) length = value;
        }
        at = eol + 2;
    }
    if (length == std::string::npos || length > kMaxFrame) {
        *bad = true;
        return false;
    }
    if (buffer->size() < end + 4 + length) return false;
    *body = buffer->substr(end + 4, length);
    buffer->erase(0, end + 4 + length);
    return true;
}

// --- the session's end -----------------------------------------------------------------------------

struct PipeServer::Client {
    uint64_t id = 0;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    std::mutex write;
    std::thread thread;
    std::atomic<bool> done{false};
};

PipeServer::~PipeServer() { Stop(); }

HANDLE PipeServer::Create(bool first, std::wstring *why) {
    std::wstring sddl;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!PipeSddl(&sddl) || !ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
        if (why) *why = L"the pipe's access could not be set up";
        return INVALID_HANDLE_VALUE;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    const HANDLE pipe = CreateNamedPipeW(name_.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                                         PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES,
                                         64 * 1024, 64 * 1024, 0, &sa);
    const DWORD error = GetLastError();
    LocalFree(sd);
    if (pipe == INVALID_HANDLE_VALUE && why) *why = Format(L"the pipe could not be made (%lu)", error);
    SetLastError(error);
    return pipe;
}

bool PipeServer::Start(const std::wstring &name, Handler onMessage, Gone onGone, bool *taken, std::wstring *why) {
    *taken = false;
    name_ = name;
    onMessage_ = std::move(onMessage);
    onGone_ = std::move(onGone);
    // The first instance is made here, so that a name another session has is known at once.
    next_ = Create(true, why);
    if (next_ == INVALID_HANDLE_VALUE) {
        *taken = GetLastError() == ERROR_ACCESS_DENIED || GetLastError() == ERROR_PIPE_BUSY;
        return false;
    }
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    accept_ = std::thread(&PipeServer::Accept, this);
    return true;
}

void PipeServer::Stop() {
    if (!stop_) return;
    SetEvent(stop_);
    if (accept_.joinable()) accept_.join();
    std::map<uint64_t, std::shared_ptr<Client>> clients;
    {
        std::lock_guard<std::mutex> hold(lock_);
        clients = clients_;
    }
    for (auto &[id, c] : clients)
        if (c->thread.joinable()) c->thread.join();
    {
        std::lock_guard<std::mutex> hold(lock_);
        clients_.clear();
    }
    if (next_ != INVALID_HANDLE_VALUE) CloseHandle(next_), next_ = INVALID_HANDLE_VALUE;
    CloseHandle(stop_);
    stop_ = nullptr;
}

void PipeServer::Accept() {
    for (;;) {
        HANDLE pipe = next_;
        next_ = INVALID_HANDLE_VALUE;
        if (pipe == INVALID_HANDLE_VALUE) {
            pipe = Create(false, nullptr);
            if (pipe == INVALID_HANDLE_VALUE) {
                if (WaitForSingleObject(stop_, 1000) == WAIT_OBJECT_0) return;
                continue;
            }
        }
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool connected = ConnectNamedPipe(pipe, &ov) != FALSE;
        if (!connected) {
            const DWORD error = GetLastError();
            if (error == ERROR_PIPE_CONNECTED) {
                connected = true;
            } else if (error == ERROR_IO_PENDING) {
                const HANDLE waits[] = {ov.hEvent, stop_};
                if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0) {
                    DWORD n = 0;
                    CancelIoEx(pipe, &ov);
                    GetOverlappedResult(pipe, &ov, &n, TRUE);
                    CloseHandle(ov.hEvent);
                    CloseHandle(pipe);
                    return;
                }
                DWORD n = 0;
                connected = GetOverlappedResult(pipe, &ov, &n, FALSE) != FALSE;
            }
        }
        CloseHandle(ov.hEvent);
        if (!connected) {
            CloseHandle(pipe);
            continue;
        }
        auto c = std::make_shared<Client>();
        c->pipe = pipe;
        std::lock_guard<std::mutex> hold(lock_);
        // Readers that have ended are let go as new clients come.
        for (auto it = clients_.begin(); it != clients_.end();) {
            if (it->second->done && it->second->thread.joinable()) it->second->thread.join();
            it = it->second->done ? clients_.erase(it) : std::next(it);
        }
        c->id = ++nextId_;
        clients_[c->id] = c;
        c->thread = std::thread(&PipeServer::Read, this, c);
    }
}

void PipeServer::Read(std::shared_ptr<Client> c) {
    std::string buffer;
    char chunk[8192];
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    for (bool reading = true; reading;) {
        ResetEvent(ov.hEvent);
        DWORD got = 0;
        if (!ReadFile(c->pipe, chunk, sizeof(chunk), nullptr, &ov) && GetLastError() != ERROR_IO_PENDING) break;
        const HANDLE waits[] = {ov.hEvent, stop_};
        if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0) {
            CancelIoEx(c->pipe, &ov);
            GetOverlappedResult(c->pipe, &ov, &got, TRUE);
            break;
        }
        if (!GetOverlappedResult(c->pipe, &ov, &got, FALSE)) break;
        buffer.append(chunk, got);
        for (;;) {
            std::string body;
            bool bad = false;
            if (!Unframe(&buffer, &body, &bad)) {
                reading = !bad;
                break;
            }
            onMessage_(c->id, body);
        }
    }
    CloseHandle(ov.hEvent);
    {
        std::lock_guard<std::mutex> hold(c->write);
        DisconnectNamedPipe(c->pipe);
        CloseHandle(c->pipe);
        c->pipe = INVALID_HANDLE_VALUE;
    }
    if (onGone_) onGone_(c->id);
    c->done = true;
}

bool PipeServer::Send(uint64_t client, const std::string &body) {
    std::shared_ptr<Client> c;
    {
        std::lock_guard<std::mutex> hold(lock_);
        const auto it = clients_.find(client);
        if (it == clients_.end()) return false;
        c = it->second;
    }
    std::lock_guard<std::mutex> hold(c->write);
    if (c->pipe == INVALID_HANDLE_VALUE) return false;
    const std::string frame = Frame(body);
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD wrote = 0;
    bool ok = WriteFile(c->pipe, frame.data(), (DWORD)frame.size(), nullptr, &ov) != FALSE || GetLastError() == ERROR_IO_PENDING;
    if (ok && WaitForSingleObject(ov.hEvent, 3000) != WAIT_OBJECT_0) {
        // A client that takes nothing: let go, rather than the session waiting on it. Its reader ends.
        CancelIoEx(c->pipe, &ov);
        GetOverlappedResult(c->pipe, &ov, &wrote, TRUE);
        DisconnectNamedPipe(c->pipe);
        ok = false;
    } else if (ok) {
        ok = GetOverlappedResult(c->pipe, &ov, &wrote, FALSE) != FALSE && wrote == frame.size();
    }
    CloseHandle(ov.hEvent);
    return ok;
}

// --- a client's end --------------------------------------------------------------------------------

PipeClient::~PipeClient() { Close(); }

void PipeClient::Close() {
    if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
    buffer_.clear();
}

bool ServedByThisUser(HANDLE pipe) {
    ULONG server = 0;
    if (!GetNamedPipeServerProcessId(pipe, &server)) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, server);
    if (!process) return false;
    const std::wstring theirs = secure::ProcessUser(process);
    CloseHandle(process);
    return !theirs.empty() && theirs == secure::ProcessUser(GetCurrentProcess());
}

bool PipeClient::Connect(const std::wstring &name, DWORD waitMs, bool *foreign) {
    if (foreign) *foreign = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        // The session never acts as its client: identification is all it may have.
        pipe_ = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                            nullptr);
        if (pipe_ != INVALID_HANDLE_VALUE) {
            // The name follows from the folder's path, so another account could have made the pipe
            // first: nothing is sent to it, not a request and not a secret.
            if (ServedByThisUser(pipe_)) return true;
            CloseHandle(pipe_);
            pipe_ = INVALID_HANDLE_VALUE;
            if (foreign) *foreign = true;
            return false;
        }
        if (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeW(name.c_str(), waitMs)) return false;
    }
    return false;
}

bool PipeClient::Send(const std::string &body) {
    const std::string frame = Frame(body);
    DWORD wrote = 0;
    return WriteFile(pipe_, frame.data(), (DWORD)frame.size(), &wrote, nullptr) && wrote == frame.size();
}

bool PipeClient::Receive(std::string *body, DWORD waitMs) {
    const ULONGLONG until = waitMs == INFINITE ? ~0ull : GetTickCount64() + waitMs;
    for (;;) {
        bool bad = false;
        if (Unframe(&buffer_, body, &bad)) return true;
        if (bad) return false;
        DWORD available = 0;
        if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &available, nullptr)) return false;
        if (!available) {
            if (GetTickCount64() >= until) return false;
            Sleep(10);
            continue;
        }
        char chunk[8192];
        DWORD got = 0;
        if (!ReadFile(pipe_, chunk, std::min<DWORD>(available, sizeof(chunk)), &got, nullptr) || !got) return false;
        buffer_.append(chunk, got);
    }
}

}  // namespace animelogon::devtool
