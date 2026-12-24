#include "livedata.h"

#include <sddl.h>
#include <userenv.h>
#include <wtsapi32.h>

#include "pipemessage.h"
#include "animelogon/alc.h"
#include "animelogon/live.h"
#include "animelogon/liveoutput.h"
#include "animelogon/livepicture.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sessiondata.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"

namespace {

using namespace animelogon;

constexpr DWORD kNoSession = 0xFFFFFFFF;
constexpr ULONGLONG kTickMs = 1000;      // how often the console's user and the agent are looked at
constexpr ULONGLONG kSettingsMs = 5000;  // how often settings.ini's `media` is read again
constexpr ULONGLONG kWriteMs = 250;      // live.ini is written at most this often
// A minimum delay for ordinary exits, in addition to the longer backoff for repeated failures.
constexpr ULONGLONG kRestartMs = 3000;
// Interactive users may connect, write and read; nobody else, and nobody may make another instance.
constexpr const wchar_t *kPipeSddl = L"D:P(A;;GA;;;SY)(A;;0x12019f;;;IU)";
// The overlay's pipe: SYSTEM alone.
constexpr const wchar_t *kControlSddl = L"D:P(A;;GA;;;SY)";
// The least time between two actions passed on, against a lock screen that runs away.
constexpr ULONGLONG kPassMs = 30;

std::wstring AgentPath() { return paths::ModuleDir() + L"animelogon.exe"; }
std::wstring OverlayPath() { return paths::ModuleDir() + L"overlay.exe"; }

// Whether `session` is locked: somebody signed in has locked it, and its logon screen is up.
bool Locked(DWORD session) {
    WTSINFOEXW *info = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, WTSSessionInfoEx, reinterpret_cast<LPWSTR *>(&info), &bytes))
        return false;
    const bool locked = bytes >= sizeof(WTSINFOEXW) && info->Level == 1 && info->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
    WTSFreeMemory(info);
    return locked;
}

uint64_t LogonOf(HANDLE token) {
    TOKEN_STATISTICS statistics{};
    DWORD bytes = 0;
    if (!GetTokenInformation(token, TokenStatistics, &statistics, sizeof(statistics), &bytes)) return 0;
    return (static_cast<uint64_t>(static_cast<uint32_t>(statistics.AuthenticationId.HighPart)) << 32) |
           statistics.AuthenticationId.LowPart;
}

std::vector<unsigned char> SidOf(HANDLE token) {
    std::vector<unsigned char> buffer(256);
    DWORD need = 0;
    if (!GetTokenInformation(token, TokenUser, buffer.data(), (DWORD)buffer.size(), &need)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return {};
        buffer.resize(need);
        if (!GetTokenInformation(token, TokenUser, buffer.data(), (DWORD)buffer.size(), &need)) return {};
    }
    PSID sid = reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid;
    const DWORD length = GetLengthSid(sid);
    const auto *bytes = static_cast<const unsigned char *>(sid);
    return {bytes, bytes + length};
}

// The pictures kept for the lock screen (livepicture.h), the notifications, calendar and focus
// (sessiondata.h) and the default output (liveoutput.h), whichever session's: they go with live.ini.
// `coversOnly`: only the covers of what plays, which go when settings.ini's `media` is turned off while
// the rest stays.
bool DeletePictures(bool coversOnly = false) {
    bool any = false;
    for (const std::wstring &file : live::PictureFiles())
        if (!coversOnly || file.find(L"\\live-cover-") != std::wstring::npos) any = DeleteFileW(file.c_str()) || any;
    if (!coversOnly) {
        for (const std::wstring &file : sessiondata::Files()) any = DeleteFileW(file.c_str()) || any;
        for (const std::wstring &file : live::OutputFiles()) any = DeleteFileW(file.c_str()) || any;
    }
    return any;
}

}  // namespace

bool LiveData::Start() {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(kPipeSddl, SDDL_REVISION_1, &sd, nullptr)) return false;
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    // Both ways: what plays comes up, what the lock screen asks of it goes down.
    HANDLE pipe = CreateNamedPipeW(live::kPipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                   PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
                                   (DWORD)live::kMaxActionBytes * 16, (DWORD)live::kMaxBytes, 0, &sa);
    const DWORD e = GetLastError();
    LocalFree(sd);
    if (pipe == INVALID_HANDLE_VALUE) {
        ALOG(L"live: cannot make the pipe (%lu) -- nothing playing is shown", e);
        return false;
    }
    // Nothing from before the service started belongs to anybody now.
    DeleteFileW(live::Path().c_str());
    DeletePictures();
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    pipe_ = pipe;
    thread_ = std::thread([this] { Serve(); });

    PSECURITY_DESCRIPTOR csd = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(kControlSddl, SDDL_REVISION_1, &csd, nullptr)) {
        SECURITY_ATTRIBUTES csa{sizeof(csa), csd, FALSE};
        control_ = CreateNamedPipeW(live::kControlPipeName, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                    PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0,
                                    (DWORD)live::kMaxActionBytes, 0, &csa);
        LocalFree(csd);
    }
    if (control_ != INVALID_HANDLE_VALUE) controlThread_ = std::thread([this] { Control(); });
    else ALOG(L"live: cannot make the lock screen's pipe (%lu) -- its components cannot control what plays", GetLastError());
    return true;
}

void LiveData::Stop() {
    if (stop_) SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    if (controlThread_.joinable()) controlThread_.join();
    if (control_ != INVALID_HANDLE_VALUE) CloseHandle(control_);
    control_ = INVALID_HANDLE_VALUE;
    if (stop_) CloseHandle(stop_);
    stop_ = nullptr;
    if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
    EndAgent();
    Forget(nullptr);
}

void LiveData::Forget(const wchar_t *why) {
    std::lock_guard<std::mutex> hold(lock_);
    allowed_ = kNoSession;
    userSid_.clear();
    if (DeleteFileW(live::Path().c_str()) && why) ALOG(L"live: live.ini deleted -- %s", why);
    if (DeletePictures() && why) ALOG(L"live: the pictures from the agent deleted -- %s", why);
}

void LiveData::EndAgent() {
    if (!agent_) return;
    TerminateProcess(agent_, 0);
    WaitForSingleObject(agent_, 2000);
    CloseHandle(agent_);
    agent_ = nullptr;
    agentSession_ = kNoSession;
    agentSid_.clear();
}

void LiveData::Hold() {
    held_ = true;
    if (agent_) ALOG(L"live: the agent is ended while AnimeLogon puts things back");
    EndAgent();
    Forget(nullptr);
}

void LiveData::Tick(DWORD consoleSession) {
    const ULONGLONG now = GetTickCount64();
    if (tickAt_ && now - tickAt_ < kTickMs) return;
    tickAt_ = now;
    if (!settingsAt_ || now - settingsAt_ >= kSettingsMs) {
        settingsAt_ = now;
        const bool media = LoadSettings(false).media;
        if (media != media_) ALOG(L"live: what is playing is %s", media ? L"shown again" : L"no longer shown");
        if (!media && media_) {
            // What plays and its cover go at once; the account picture stays.
            std::lock_guard<std::mutex> hold(lock_);
            DeleteFileW(live::Path().c_str());
            DeletePictures(true);
        }
        media_ = media;
    }
    HANDLE token = nullptr;
    const bool signedIn = consoleSession != kNoSession && WTSQueryUserToken(consoleSession, &token);
    const std::vector<unsigned char> sid = signedIn ? SidOf(token) : std::vector<unsigned char>{};
    const uint64_t logon = signedIn ? LogonOf(token) : 0;

    if (agent_ && WaitForSingleObject(agent_, 0) == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(agent_, &code);
        const ULONGLONG lived = now - agentAt_;
        ALOG(L"live: the agent exited (%lu) after %llu ms", code, lived);
        if (logonGuard_.Ended(code, agentLogon_))
            ALOG(L"live: the agent's logon ended -- waiting for a new logon");
        CloseHandle(agent_);
        agent_ = nullptr;
        agentSession_ = kNoSession;
        agentSid_.clear();
        // One that ends quickly and again and again is broken: back off.
        backoff_ = lived < 10000 ? (backoff_ ? (backoff_ * 2 > 300000 ? 300000 : backoff_ * 2) : 5000) : 0;
        nextTry_ = now + (backoff_ > kRestartMs ? backoff_ : kRestartMs);
        Forget(L"the agent ended");
    }
    // The agent runs for whoever is signed in at the console, and what it sends is taken from it;
    // what plays and its cover only while settings.ini's `media` allows it (Write, WritePicture).
    const bool want = signedIn && !sid.empty() && logonGuard_.CanStart(logon) && !held_;
    const bool accept = want;
    if (agent_ && (!want || agentSession_ != consoleSession || agentLogon_ != logon || sid != agentSid_)) {
        EndAgent();
        backoff_ = 0;
        nextTry_ = 0;
    }
    bool allowed = false;
    {
        std::lock_guard<std::mutex> hold(lock_);
        allowed = allowed_ != kNoSession;
    }
    if (!accept && allowed)
        Forget(!signedIn ? L"nobody is signed in at the console" : L"the agent is not to run now");
    // Taken again from an agent already running.
    if (accept && agent_ && !allowed) {
        std::lock_guard<std::mutex> hold(lock_);
        allowed_ = consoleSession;
        userSid_ = sid;
    }

    if (want && !agent_ && now >= nextTry_) {
        if (accept) {
            std::lock_guard<std::mutex> hold(lock_);
            allowed_ = consoleSession;
            userSid_ = sid;
        }
        LPVOID env = nullptr;
        CreateEnvironmentBlock(&env, token, FALSE);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.lpDesktop = const_cast<wchar_t *>(L"WinSta0\\Default");
        std::wstring cmd = L"\"" + AgentPath() + L"\" --agent";
        PROCESS_INFORMATION pi{};
        if (CreateProcessAsUserW(token, nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                 CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, env, nullptr,
                                 &si, &pi)) {
            ALOG(L"live: agent pid %lu in session %lu", pi.dwProcessId, consoleSession);
            CloseHandle(pi.hThread);
            agent_ = pi.hProcess;
            agentSession_ = consoleSession;
            agentSid_ = sid;
            agentLogon_ = logon;
            agentAt_ = now;
        } else {
            ALOG(L"live: cannot start the agent (%lu)", GetLastError());
            backoff_ = backoff_ ? (backoff_ * 2 > 300000 ? 300000 : backoff_ * 2) : 5000;
            nextTry_ = now + backoff_;
        }
        if (env) DestroyEnvironmentBlock(env);
    }
    if (token) CloseHandle(token);
}

bool LiveData::Trusted(HANDLE pipe, DWORD *session) {
    ULONG pid = 0, clientSession = 0;
    if (!GetNamedPipeClientProcessId(pipe, &pid) || !GetNamedPipeClientSessionId(pipe, &clientSession)) return false;
    std::vector<unsigned char> sid;
    {
        std::lock_guard<std::mutex> hold(lock_);
        if (allowed_ == kNoSession || clientSession != allowed_) return false;
        sid = userSid_;
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t image[MAX_PATH * 2];
    DWORD length = ARRAYSIZE(image);
    bool ok = QueryFullProcessImageNameW(process, 0, image, &length) && _wcsicmp(image, AgentPath().c_str()) == 0;
    HANDLE token = nullptr;
    ok = ok && OpenProcessToken(process, TOKEN_QUERY, &token) && SidOf(token) == sid;
    if (token) CloseHandle(token);
    CloseHandle(process);
    if (ok) *session = clientSession;
    return ok;
}

void LiveData::WritePicture(const std::string &message, DWORD session) {
    live::PictureKind kind = live::PictureKind::Cover;
    std::string_view file;
    std::wstring why;
    if (!live::ParsePictureMessage(message, &kind, &file, &why)) {
        ALOG(L"live: a picture was refused -- %s", why.c_str());
        return;
    }
    // The cover is of what plays, which settings.ini's `media` can turn off; the account picture is not.
    if (kind == live::PictureKind::Cover && !media_) return;
    std::lock_guard<std::mutex> hold(lock_);
    if (allowed_ != session) return;  // the console has changed hands since
    const std::wstring path = live::PicturePath(kind, session);
    if (file.empty()) {
        if (DeleteFileW(path.c_str())) ALOG(L"live: %s from the agent: none now", live::PictureName(kind));
        return;
    }
    int w = 0, h = 0;
    bitmap::ReadSize((const uint8_t *)file.data(), file.size(), file.size(), &w, &h);
    const DWORD e = secure::WriteBytes(path, file.data(), file.size(), secure::kPrivateFileSddl);
    if (e != ERROR_SUCCESS) ALOG(L"live: cannot keep %s (%lu)", live::PictureName(kind), e);
    else ALOG(L"live: kept %s from the agent, %dx%d", live::PictureName(kind), w, h);
}

void LiveData::WriteSession(const std::string &message, DWORD session) {
    sessiondata::SessionData d;
    std::wstring why;
    if (!sessiondata::Parse(message, &d, &why)) {
        ALOG(L"live: the notifications, calendar and focus were refused -- %s", why.c_str());
        return;
    }
    std::lock_guard<std::mutex> hold(lock_);
    if (allowed_ != session) return;  // the console has changed hands since
    d.session = session;
    const std::string bytes = sessiondata::Serialize(d, true);
    const DWORD e = secure::WriteBytes(sessiondata::Path(session), bytes.data(), bytes.size(), secure::kPrivateFileSddl);
    if (e != ERROR_SUCCESS) ALOG(L"live: cannot keep the notifications, calendar and focus (%lu)", e);
}

void LiveData::WriteOutput(const std::string &message, DWORD session) {
    live::Output output;
    std::wstring why;
    if (!live::ParseOutput(message, &output, &why)) {
        ALOG(L"live: the default output was refused -- %s", why.c_str());
        return;
    }
    // What the lock screen's own sound plays on, whatever settings.ini's `media` says.
    std::lock_guard<std::mutex> hold(lock_);
    if (allowed_ != session) return;  // the console has changed hands since
    output.session = session;
    const std::string bytes = live::SerializeOutput(output, true);
    const DWORD e = secure::WriteBytes(live::OutputPath(session), bytes.data(), bytes.size(), secure::kPrivateFileSddl);
    if (e != ERROR_SUCCESS) ALOG(L"live: cannot keep the default output (%lu)", e);
    else ALOG(L"live: kept the default output from the agent: %s", output.device.empty() ? L"none" : output.device.c_str());
}

void LiveData::Write(const std::string &message, DWORD session) {
    if (live::IsPictureMessage(message)) return WritePicture(message, session);
    if (sessiondata::IsMessage(message)) return WriteSession(message, session);
    if (live::IsOutputMessage(message)) return WriteOutput(message, session);
    live::Live l;
    std::wstring why;
    if (!live::Parse(message, &l, &why)) {
        ALOG(L"live: a message was refused -- %s", why.c_str());
        return;
    }
    if (!media_) return;  // what plays is not shown: settings.ini says media = false
    std::lock_guard<std::mutex> hold(lock_);
    if (allowed_ != session) return;  // the console has changed hands since
    l.session = session;
    const std::string bytes = live::Serialize(l, true);
    const DWORD e = secure::WriteBytes(live::Path(), bytes.data(), bytes.size(), secure::kPrivateFileSddl);
    if (e != ERROR_SUCCESS) ALOG(L"live: cannot write live.ini (%lu)", e);
}

void LiveData::Serve() {
    HANDLE pipe = pipe_;
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    // Waits for the overlapped call in progress; false when the service is stopping.
    auto wait = [&] {
        HANDLE both[] = {ov.hEvent, stop_};
        if (WaitForMultipleObjects(2, both, FALSE, INFINITE) == WAIT_OBJECT_0) return true;
        CancelIoEx(pipe, &ov);
        DWORD ignored = 0;
        GetOverlappedResult(pipe, &ov, &ignored, TRUE);
        return false;
    };
    for (;;) {
        ResetEvent(ov.hEvent);
        DWORD done = 0;
        BOOL ok = ConnectNamedPipe(pipe, &ov);
        DWORD e = ok ? ERROR_SUCCESS : GetLastError();
        if (e == ERROR_IO_PENDING) {
            if (!wait()) break;
            ok = GetOverlappedResult(pipe, &ov, &done, FALSE);
            e = ok ? ERROR_SUCCESS : GetLastError();
        }
        if (e != ERROR_SUCCESS && e != ERROR_PIPE_CONNECTED) {
            DisconnectNamedPipe(pipe);
            if (WaitForSingleObject(stop_, 1000) == WAIT_OBJECT_0) break;
            continue;
        }
        DWORD session = kNoSession;
        if (!Trusted(pipe, &session)) {
            ALOG(L"live: a connection that is not the console's agent was refused");
            DisconnectNamedPipe(pipe);
            continue;
        }
        {
            std::lock_guard<std::mutex> hold(linkLock_);
            linked_ = true;
            linkSession_ = session;
        }
        ULONGLONG wrote = 0;
        bool stopping = false;
        for (;;) {
            // A text, or a picture (livepicture.h), which is read on past a text's length.
            std::string message;
            const pipemessage::Result read = pipemessage::Read(pipe, ov, wait, &message);
            if (read == pipemessage::Result::Stopping) {
                stopping = true;
                break;
            }
            if (read == pipemessage::Result::TooLong)
                ALOG(L"live: a message longer than %zu bytes was refused",
                     live::IsPictureMessage(message) ? live::kMaxPictureMessageBytes : live::kMaxBytes);
            if (read != pipemessage::Result::Message) break;  // the agent went away, or broke the rules
            const ULONGLONG since = GetTickCount64() - wrote;
            if (wrote && since < kWriteMs && WaitForSingleObject(stop_, (DWORD)(kWriteMs - since)) == WAIT_OBJECT_0) {
                stopping = true;
                break;
            }
            Write(message, session);
            wrote = GetTickCount64();
        }
        {
            std::lock_guard<std::mutex> hold(linkLock_);
            linked_ = false;
            linkSession_ = kNoSession;
            DisconnectNamedPipe(pipe);
        }
        // What a gone agent reported is no longer known to be true.
        {
            std::lock_guard<std::mutex> hold(lock_);
            DeleteFileW(live::Path().c_str());
            DeletePictures();
        }
        if (stopping) break;
    }
    CloseHandle(ov.hEvent);
}

bool LiveData::Pass(const std::string &action, DWORD session) {
    std::lock_guard<std::mutex> hold(linkLock_);
    if (!linked_ || linkSession_ != session) return false;
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    DWORD wrote = 0;
    BOOL ok = WriteFile(pipe_, action.data(), (DWORD)action.size(), nullptr, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        // An agent that has stopped reading is not waited for.
        if (WaitForSingleObject(ov.hEvent, 500) != WAIT_OBJECT_0) CancelIoEx(pipe_, &ov);
        ok = TRUE;
    }
    ok = ok && GetOverlappedResult(pipe_, &ov, &wrote, TRUE) && wrote == action.size();
    CloseHandle(ov.hEvent);
    return ok != FALSE;
}

void LiveData::Control() {
    HANDLE pipe = control_;
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    char buffer[live::kMaxActionBytes];
    std::wstring said;  // the last refusal logged, so a lasting one is logged once
    auto refuse = [&](const std::wstring &why) {
        if (why != said) ALOG(L"live: the lock screen's action was not passed on -- %s", why.c_str());
        said = why;
    };
    // Waits for the overlapped call in progress, at most `ms`; false when it did not finish (then
    // cancelled) or the service is stopping.
    auto wait = [&](DWORD ms, bool *stopping) {
        HANDLE both[] = {ov.hEvent, stop_};
        const DWORD r = WaitForMultipleObjects(2, both, FALSE, ms);
        if (r == WAIT_OBJECT_0) return true;
        *stopping = r == WAIT_OBJECT_0 + 1;
        CancelIoEx(pipe, &ov);
        DWORD ignored = 0;
        GetOverlappedResult(pipe, &ov, &ignored, TRUE);
        return false;
    };
    bool stopping = false;
    while (!stopping) {
        ResetEvent(ov.hEvent);
        DWORD done = 0;
        BOOL ok = ConnectNamedPipe(pipe, &ov);
        DWORD e = ok ? ERROR_SUCCESS : GetLastError();
        if (e == ERROR_IO_PENDING) {
            if (!wait(INFINITE, &stopping)) break;
            ok = GetOverlappedResult(pipe, &ov, &done, FALSE);
            e = ok ? ERROR_SUCCESS : GetLastError();
        }
        if (e != ERROR_SUCCESS && e != ERROR_PIPE_CONNECTED) {
            DisconnectNamedPipe(pipe);
            if (WaitForSingleObject(stop_, 1000) == WAIT_OBJECT_0) break;
            continue;
        }
        // Only this installation's overlay, as SYSTEM, on the console's session.
        ULONG pid = 0, session = 0;
        bool trusted = GetNamedPipeClientProcessId(pipe, &pid) && GetNamedPipeClientSessionId(pipe, &session) &&
                       session == WTSGetActiveConsoleSessionId();
        if (trusted) {
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            wchar_t image[MAX_PATH * 2];
            DWORD length = ARRAYSIZE(image);
            trusted = process && QueryFullProcessImageNameW(process, 0, image, &length) && _wcsicmp(image, OverlayPath().c_str()) == 0;
            HANDLE token = nullptr;
            const std::vector<unsigned char> sid = trusted && OpenProcessToken(process, TOKEN_QUERY, &token) ? SidOf(token) : std::vector<unsigned char>{};
            trusted = trusted && !sid.empty() && IsWellKnownSid((PSID)sid.data(), WinLocalSystemSid);
            if (token) CloseHandle(token);
            if (process) CloseHandle(process);
        }
        if (!trusted) {
            refuse(L"it did not come from the lock screen");
            DisconnectNamedPipe(pipe);
            continue;
        }
        ResetEvent(ov.hEvent);
        ok = ReadFile(pipe, buffer, sizeof(buffer), &done, &ov);
        e = ok ? ERROR_SUCCESS : GetLastError();
        if (e == ERROR_IO_PENDING) {
            ok = wait(1000, &stopping) && GetOverlappedResult(pipe, &ov, &done, FALSE);
            e = ok ? ERROR_SUCCESS : GetLastError();
        }
        DisconnectNamedPipe(pipe);
        if (e != ERROR_SUCCESS) continue;
        const std::string action(buffer, done);
        const ULONGLONG now = GetTickCount64();
        if (!alc::ParseMediaAction(FromUtf8(action), nullptr)) refuse(L"it is not an action on what plays");
        else if (!media_) refuse(L"settings.ini says media = false");
        else if (!Locked(session)) refuse(L"the computer is not locked");
        else if (passedAt_ && now - passedAt_ < kPassMs) refuse(L"too many at once");
        else if (!Pass(action, session)) refuse(L"no agent of the person at the console is connected");
        else {
            passedAt_ = now;
            said.clear();
            ALOG(L"live: passed %S to the agent", action.c_str());
        }
    }
    CloseHandle(ov.hEvent);
}
