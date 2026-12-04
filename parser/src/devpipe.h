// The development session's control pipe, by which alc (alc feed, alc call, alc listen, ...) reaches
// a session another terminal started: \\.\pipe\AnimeLogon.Dev.<the first 16 hexadecimal digits of the
// SHA-256 of the folder's full path, in lowercase>. One session has a folder's name: a second
// `parser dev` on the same folder finds it taken, asks the first to come to the front and ends.
//
// Messages are JSON-RPC 2.0, each framed as the Language Server Protocol frames one: a
// "Content-Length: <bytes>" header, an empty line, and that many bytes of UTF-8 JSON. Only the
// person who started the session can open the pipe: its only access entry is theirs, so neither
// another account nor an AppContainer sandbox (where a component's scripts run) can, and it takes no
// clients from other machines. The other way round, a client sends nothing to a pipe of that name
// that another account made first (PipeClient::Connect).
#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace animelogon::devtool {

// The pipe's full name for a component's folder.
std::wstring PipeName(const std::wstring &folder);

// The pipe's security descriptor in SDDL: full access for the user this process runs as, nothing
// for anyone else. False when the process's user cannot be read.
bool PipeSddl(std::wstring *sddl);

// The largest message either side takes: 16 MiB.
constexpr size_t kMaxFrame = 16u << 20;

// "Content-Length: <n>\r\n\r\n" and the body.
std::string Frame(const std::string &body);
// Takes one whole message's body out of `buffer` when it holds one; false otherwise, and with `bad`
// when what it holds cannot become one (no length, or a length over kMaxFrame).
bool Unframe(std::string *buffer, std::string *body, bool *bad);

// The session's end of the pipe: any number of clients at once, each read on a thread of its own.
// What a client sends reaches `onMessage` on that thread; replies and notifications go out from any
// thread. A client that does not take what is written to it within a few seconds is let go, so the
// session never waits on one.
class PipeServer {
public:
    using Handler = std::function<void(uint64_t client, const std::string &body)>;
    using Gone = std::function<void(uint64_t client)>;
    ~PipeServer();

    // Takes the name. False with `taken` when another process has it; with `why` otherwise.
    bool Start(const std::wstring &name, Handler onMessage, Gone onGone, bool *taken, std::wstring *why);
    void Stop();
    bool Send(uint64_t client, const std::string &body);

private:
    struct Client;
    void Accept();
    void Read(std::shared_ptr<Client> client);
    HANDLE Create(bool first, std::wstring *why);

    std::wstring name_;
    Handler onMessage_;
    Gone onGone_;
    HANDLE stop_ = nullptr;
    HANDLE next_ = INVALID_HANDLE_VALUE;  // the instance waiting for the next client
    std::thread accept_;
    std::mutex lock_;
    std::map<uint64_t, std::shared_ptr<Client>> clients_;
    std::vector<std::thread> readers_;
    uint64_t nextId_ = 0;
};

// Whether the process at the other end of `pipe` (a client's end) runs as the same account as this
// one. A process of another account, or one that cannot be looked at, is not.
bool ServedByThisUser(HANDLE pipe);

// A client's end, for alc and the tests: one request at a time, and the messages that come.
class PipeClient {
public:
    ~PipeClient();
    // Opens the pipe, waiting up to `waitMs` while every instance is busy. False when no session has
    // it, or (with `foreign`) when the process that has it runs as another account (ServedByThisUser):
    // then the pipe is closed again before anything is sent.
    bool Connect(const std::wstring &name, DWORD waitMs, bool *foreign = nullptr);
    bool Send(const std::string &body);
    // The next message's body, waiting up to `waitMs` (INFINITE: for as long as it takes); false when
    // the session is gone or the time ran out.
    bool Receive(std::string *body, DWORD waitMs);
    // Lets the pipe go; Connect may open it again.
    void Close();
    HANDLE handle() const { return pipe_; }

private:
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    std::string buffer_;
};

}  // namespace animelogon::devtool
