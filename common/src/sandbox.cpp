#include "animelogon/sandbox.h"

#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>

#include <algorithm>
#include <atomic>
#include <mutex>

#include "animelogon/childjobs.h"
#include "animelogon/log.h"
#include "animelogon/making.h"
#include "animelogon/text.h"

namespace animelogon::sandbox {
namespace {

// Whether `acl` has an entry allowing `sid` anything.
bool Allows(PACL acl, PSID sid) {
    for (DWORD i = 0; acl && i < acl->AceCount; ++i) {
        void *ace = nullptr;
        if (GetAce(acl, i, &ace) && static_cast<ACE_HEADER *>(ace)->AceType == ACCESS_ALLOWED_ACE_TYPE &&
            EqualSid(&static_cast<ACCESS_ALLOWED_ACE *>(ace)->SidStart, sid))
            return true;
    }
    return false;
}

// Gives what the processes of `token` create to its own account: an elevated administrator's
// token gives those objects, the child's own process and thread among them, to the Administrators
// group alone, which the child holds only to be denied, so it could not open itself and Windows
// ended it with 0xC0000142 while it loaded. Such a token's account becomes the owner and gains full
// access beside the rest of its default access list. A token whose default access list already
// allows its account, as a standard user's and the system's do, is unchanged.
bool OwnedByItsAccount(HANDLE token) {
    DWORD n = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &n);
    std::vector<BYTE> user(n);
    if (!n || !GetTokenInformation(token, TokenUser, user.data(), n, &n)) return false;
    PSID sid = reinterpret_cast<TOKEN_USER *>(user.data())->User.Sid;
    n = 0;
    GetTokenInformation(token, TokenDefaultDacl, nullptr, 0, &n);
    std::vector<BYTE> current(n);
    if (!n || !GetTokenInformation(token, TokenDefaultDacl, current.data(), n, &n)) return false;
    if (Allows(reinterpret_cast<TOKEN_DEFAULT_DACL *>(current.data())->DefaultDacl, sid)) return true;
    TOKEN_OWNER owner{sid};
    if (!SetTokenInformation(token, TokenOwner, &owner, sizeof(owner))) return false;
    EXPLICIT_ACCESSW grant{};
    grant.grfAccessPermissions = GENERIC_ALL;
    grant.grfAccessMode = GRANT_ACCESS;
    grant.grfInheritance = NO_INHERITANCE;
    grant.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    grant.Trustee.TrusteeType = TRUSTEE_IS_USER;
    grant.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
    PACL dacl = nullptr;
    if (SetEntriesInAclW(1, &grant, reinterpret_cast<TOKEN_DEFAULT_DACL *>(current.data())->DefaultDacl, &dacl) != ERROR_SUCCESS)
        return false;
    TOKEN_DEFAULT_DACL given{dacl};
    const bool ok = SetTokenInformation(token, TokenDefaultDacl, &given, sizeof(given)) != FALSE;
    LocalFree(dacl);
    return ok;
}

// A token restricted to the SIDs a child without a container keeps (see sandbox.h) checks every
// object twice, the second time against those alone: what its processes create must allow
// RESTRICTED as well, or the child could not open its own process, threads and events.
bool OpenToRestricted(HANDLE token) {
    DWORD n = 0;
    GetTokenInformation(token, TokenDefaultDacl, nullptr, 0, &n);
    std::vector<BYTE> current(n);
    if (!n || !GetTokenInformation(token, TokenDefaultDacl, current.data(), n, &n)) return false;
    BYTE restricted[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(restricted);
    if (!CreateWellKnownSid(WinRestrictedCodeSid, nullptr, restricted, &size)) return false;
    EXPLICIT_ACCESSW grant{};
    grant.grfAccessPermissions = GENERIC_ALL;
    grant.grfAccessMode = GRANT_ACCESS;
    grant.grfInheritance = NO_INHERITANCE;
    grant.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    grant.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    grant.Trustee.ptstrName = reinterpret_cast<LPWSTR>(restricted);
    PACL dacl = nullptr;
    if (SetEntriesInAclW(1, &grant, reinterpret_cast<TOKEN_DEFAULT_DACL *>(current.data())->DefaultDacl, &dacl) != ERROR_SUCCESS)
        return false;
    TOKEN_DEFAULT_DACL given{dacl};
    const bool ok = SetTokenInformation(token, TokenDefaultDacl, &given, sizeof(given)) != FALSE;
    LocalFree(dacl);
    return ok;
}

// Lets the container `sid` read and write `dir` and what is made in it.
bool GrantWriting(const std::wstring &dir, PSID sid) {
    PACL current = nullptr, updated = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(dir.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &current, nullptr, &sd) !=
        ERROR_SUCCESS)
        return false;
    EXPLICIT_ACCESSW grant{};
    grant.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE;
    grant.grfAccessMode = GRANT_ACCESS;
    grant.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    grant.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    grant.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    grant.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
    bool ok = SetEntriesInAclW(1, &grant, current, &updated) == ERROR_SUCCESS &&
              SetNamedSecurityInfoW(const_cast<LPWSTR>(dir.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                    updated, nullptr) == ERROR_SUCCESS;
    if (updated) LocalFree(updated);
    LocalFree(sd);
    return ok;
}

// Whether a process with this id runs now. One Windows cannot open for want of rights runs; one
// that has ended but is still held open by somebody does not.
bool Runs(DWORD pid) {
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return GetLastError() != ERROR_INVALID_PARAMETER;
    DWORD code = 0;
    const bool running = !GetExitCodeProcess(p, &code) || code == STILL_ACTIVE;
    CloseHandle(p);
    return running;
}

// Where Windows keeps the account's AppContainer profiles: one key per container, named by its SID,
// whose Moniker value is the profile's name.
constexpr const wchar_t *kMappings = L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Mappings";

HRESULT MakeProfile(const std::wstring &name, const std::wstring &displayName, const std::wstring &description) {
    PSID sid = nullptr;  // what DeriveAppContainerSidFromAppContainerName gives for the name
    const HRESULT made = CreateAppContainerProfile(name.c_str(), displayName.c_str(), description.c_str(), nullptr, 0, &sid);
    if (sid) FreeSid(sid);
    return made;
}

// Until when a refusal may only mean that Windows is still starting: in its first minutes, half a minute
// from now. Later on it means what it says.
ULONGLONG StartsUntil() {
    constexpr ULONGLONG kWindowsStarts = 3 * 60000, kMost = 30000;
    const ULONGLONG now = GetTickCount64();
    return now < kWindowsStarts ? now + kMost : 0;
}

std::atomic<unsigned> serial{0};
// Making a desktop selects another window station for the whole process for a moment.
std::mutex stationMutex;

}  // namespace

std::wstring SharedSddl() {
    HANDLE token = nullptr;
    DWORD n = 0;
    std::wstring sid;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        GetTokenInformation(token, TokenUser, nullptr, 0, &n);
        std::vector<BYTE> bytes(n);
        if (GetTokenInformation(token, TokenUser, bytes.data(), n, &n)) {
            LPWSTR text = nullptr;
            if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(bytes.data())->User.Sid, &text)) {
                sid = text;
                LocalFree(text);
            }
        }
        CloseHandle(token);
    }
    return L"D:(A;;GA;;;SY)(A;;GA;;;" + sid + L")(A;;GA;;;AC)S:(ML;;NW;;;LW)";
}

DWORD MakerOf(const std::wstring &profile) {
    static const std::wstring kPrefix = L"animelogon.";
    if (profile.size() <= kPrefix.size() || _wcsnicmp(profile.c_str(), kPrefix.c_str(), kPrefix.size()) != 0) return 0;
    // The last two parts are the process id and the serial; a kind of at least one character
    // stands between them and the prefix.
    const size_t serialAt = profile.rfind(L'.') + 1;
    if (serialAt <= kPrefix.size() + 2) return 0;
    const size_t pidAt = profile.rfind(L'.', serialAt - 2) + 1;
    if (pidAt <= kPrefix.size() + 1) return 0;
    auto digits = [&](size_t from, size_t to) {
        if (from >= to || to - from > 10) return false;
        for (size_t i = from; i < to; ++i)
            if (profile[i] < L'0' || profile[i] > L'9') return false;
        return true;
    };
    if (!digits(pidAt, serialAt - 1) || !digits(serialAt, profile.size())) return 0;
    const unsigned long long pid = std::stoull(profile.substr(pidAt, serialAt - 1 - pidAt));
    return pid <= 0xFFFFFFFFull ? (DWORD)pid : 0;
}

HRESULT OnceAnswered(const std::function<HRESULT()> &call, ULONGLONG until, const std::atomic<bool> *given) {
    for (;;) {
        const HRESULT said = call();
        const bool nobody = said == HRESULT_FROM_WIN32(EPT_S_NOT_REGISTERED) || said == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) ||
                            said == HRESULT_FROM_WIN32(RPC_S_UNKNOWN_IF);
        if (!nobody || GetTickCount64() >= until || (given && given->load())) return said;
        Sleep(100);
    }
}

int SweepLeftovers() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kMappings, 0, KEY_READ, &key) != ERROR_SUCCESS) return 0;
    // Read first and deleted after: deleting a profile removes its key from the list being read.
    std::vector<std::wstring> left;
    for (DWORD i = 0;; ++i) {
        wchar_t container[256];
        DWORD length = (DWORD)std::size(container);
        const LSTATUS e = RegEnumKeyExW(key, i, container, &length, nullptr, nullptr, nullptr, nullptr);
        if (e == ERROR_NO_MORE_ITEMS) break;
        if (e != ERROR_SUCCESS) continue;
        wchar_t moniker[256]{};
        DWORD bytes = sizeof(moniker);
        if (RegGetValueW(key, container, L"Moniker", RRF_RT_REG_SZ, nullptr, moniker, &bytes) != ERROR_SUCCESS) continue;
        const DWORD maker = MakerOf(moniker);
        if (maker && !Runs(maker)) left.push_back(moniker);
    }
    RegCloseKey(key);
    int deleted = 0;
    for (const std::wstring &name : left) {
        if (Runs(MakerOf(name))) continue;  // deleting takes time: the id may be a new process's by now
        const HRESULT e = OnceAnswered([&] { return DeleteAppContainerProfile(name.c_str()); }, StartsUntil());
        if (SUCCEEDED(e)) ++deleted;
        else ALOG(L"sandbox: %s, left behind, could not be deleted (0x%08lX)", name.c_str(), (unsigned long)e);
    }
    return deleted;
}

// The attribute list points at what stands beside it here, so all of it stays put until the child has
// been made. What may take its time is done in Make: while Windows starts, not only making the process
// has been seen to take seconds, but also making the container's profile, which waits for services that
// are still starting.
struct Process::Birth {
    std::wstring program, line, desktop, environment;
    std::wstring profile, displayName, description;  // the container's, if it has one
    std::vector<std::wstring> writable;
    const wchar_t *failed = nullptr;  // the stage Make failed at, if not at the process itself
    wchar_t directory[MAX_PATH]{};
    DWORD flags = 0;
    HANDLE token = nullptr, job = nullptr;
    PSID package = nullptr;
    std::vector<PSID> capabilitySids;
    std::vector<SID_AND_ATTRIBUTES> capabilities;
    SECURITY_CAPABILITIES caps{};
    std::vector<HANDLE> inherit;
    std::vector<BYTE> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    std::atomic<bool> unwanted{false};  // nobody waits for the child any more
    Making making;

    bool MakeContainer() {
        failed = L"creating the AppContainer profile";
        const ULONGLONG began = GetTickCount64();
        int tries = 0;
        const HRESULT made = OnceAnswered([&] {
            ++tries;
            const HRESULT e = MakeProfile(profile, displayName, description);
            if (e != HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) return e;
            // A profile of this very name can only have been left by an earlier process that had this
            // process's id and ended without deleting it (SweepLeftovers), or by the try before: it
            // goes, and this one is made.
            if (tries == 1) ALOG(L"sandbox: %s was left behind by an earlier process with this id -- made again", profile.c_str());
            const HRESULT gone = DeleteAppContainerProfile(profile.c_str());
            return FAILED(gone) ? gone : MakeProfile(profile, displayName, description);
        }, StartsUntil(), &unwanted);
        if (tries > 1)
            ALOG(L"sandbox: %s %s after %d tries in %llu ms, as Windows was starting", profile.c_str(), SUCCEEDED(made) ? L"made" : L"not made",
                 tries, GetTickCount64() - began);
        if (FAILED(made)) {
            SetLastError(HRESULT_CODE(made));
            return false;
        }
        failed = L"letting the container write in its directory";
        for (const std::wstring &dir : writable)
            if (!GrantWriting(dir, package)) return false;
        failed = nullptr;
        return true;
    }
    bool Make(PROCESS_INFORMATION *made) {
        if (package && !MakeContainer()) return false;
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.lpDesktop = desktop.data();
        si.lpAttributeList = list;
        return CreateProcessAsUserW(token, program.c_str(), line.data(), nullptr, nullptr, TRUE, flags, environment.data(), directory,
                                    &si.StartupInfo, made) != FALSE;
    }
    ~Birth() {
        unwanted = true;
        making.End();  // first: it uses the rest
        if (list) DeleteProcThreadAttributeList(list);
        if (package) FreeSid(package);
        for (PSID sid : capabilitySids) LocalFree(sid);
        if (token) CloseHandle(token);
    }
};

Process::Process() = default;

Process::~Process() {
    End(0);
    if (desktop_) CloseDesktop(desktop_);
    if (station_) CloseWindowStation(station_);
    if (!profile_.empty()) DeleteAppContainerProfile(profile_.c_str());
}

void Process::End(DWORD ms) {
    birth_.reset();
    if (process_ && WaitForSingleObject(process_, ms) != WAIT_OBJECT_0) TerminateProcess(process_, 0);
    if (process_) WaitForSingleObject(process_, 1000);
    // The processes the child started go with the job (it kills them when it closes); waiting for
    // them lets the parent remove the directories they wrote in.
    if (job_) {
        TerminateJobObject(job_, 0);
        for (int i = 0; i < 100; ++i) {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION a{};
            if (!QueryInformationJobObject(job_, JobObjectBasicAccountingInformation, &a, sizeof(a), nullptr) ||
                !a.ActiveProcesses)
                break;
            Sleep(10);
        }
        childjobs::Let(job_);
        CloseHandle(job_);
    }
    job_ = nullptr;
    if (port_) CloseHandle(port_);
    port_ = nullptr;
    if (process_) CloseHandle(process_);
    process_ = nullptr;
}

bool Process::Running() const { return process_ && WaitForSingleObject(process_, 0) == WAIT_TIMEOUT; }

unsigned long long Process::PeakMemory() const {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    if (!job_ || !QueryInformationJobObject(job_, JobObjectExtendedLimitInformation, &info, sizeof(info), nullptr)) return 0;
    return std::max<unsigned long long>(info.PeakProcessMemoryUsed, info.PeakJobMemoryUsed);
}

DWORD Process::ExitCode() const {
    DWORD code = STILL_ACTIVE;
    if (process_) GetExitCodeProcess(process_, &code);
    return code;
}

bool Process::Suspend(bool suspend) {
    if (!job_) return false;
    // Windows' own calls for a whole process, all its threads at once.
    using Call = LONG(NTAPI *)(HANDLE);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto call = ntdll ? reinterpret_cast<Call>(GetProcAddress(ntdll, suspend ? "NtSuspendProcess" : "NtResumeProcess")) : nullptr;
    if (!call) return false;
    // The ids the job holds, with room for more than it may hold.
    struct {
        JOBOBJECT_BASIC_PROCESS_ID_LIST list;
        ULONG_PTR more[255];
    } ids{};
    ids.list.NumberOfAssignedProcesses = 256;
    if (!QueryInformationJobObject(job_, JobObjectBasicProcessIdList, &ids, sizeof(ids), nullptr)) return false;
    bool all = true;
    for (DWORD i = 0; i < ids.list.NumberOfProcessIdsInList && i < 256; ++i) {
        const HANDLE p = OpenProcess(PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)ids.list.ProcessIdList[i]);
        // Still the job's: an id may have gone to another process since it was listed.
        BOOL inJob = FALSE;
        if (!p || !IsProcessInJob(p, job_, &inJob) || !inJob || call(p) < 0) all = false;
        if (p) CloseHandle(p);
    }
    return all;
}

JobEvents Process::Events() {
    DWORD message = 0;
    ULONG_PTR key = 0;
    LPOVERLAPPED value = nullptr;
    while (port_ && GetQueuedCompletionStatus(port_, &message, &key, &value, 0)) {
        switch (message) {
        case JOB_OBJECT_MSG_ABNORMAL_EXIT_PROCESS: {
            ++events_.crashed;
            // The message carries the process id; its exit code is read while the handle opens.
            HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)(ULONG_PTR)value);
            DWORD code = 0;
            if (p && GetExitCodeProcess(p, &code)) events_.crashCode = code;
            if (p) CloseHandle(p);
            break;
        }
        case JOB_OBJECT_MSG_ACTIVE_PROCESS_LIMIT: ++events_.processLimit; break;
        case JOB_OBJECT_MSG_JOB_MEMORY_LIMIT:
        case JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT: ++events_.memoryLimit; break;
        }
    }
    return events_;
}

bool Process::Start(const Options &options, std::wstring *why) {
    if (started_) {
        if (why) *why = L"a sandbox starts one process";
        return false;
    }
    started_ = true;
    auto birth = std::make_unique<Birth>();
    std::wstring failure;
    auto record = [&](bool ok, const wchar_t *stage) {
        if (!ok && failure.empty()) failure = Format(L"%s (%lu)", stage, GetLastError());
    };
    HANDLE own = nullptr;
    HANDLE &token = birth->token;
    PSID &package = birth->package;
    PSID low = nullptr;
    BYTE admin[SECURITY_MAX_SID_SIZE];
    DWORD n = sizeof(admin);
    CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admin, &n);
    SID_AND_ATTRIBUTES deny{admin, 0};
    // Without a container, the token itself keeps the child from what only the person's account
    // may open, their profile above all: every access is checked again against these SIDs alone.
    // Authenticated Users is among them because WinHTTP refuses to send anything without it.
    BYTE everyone[SECURITY_MAX_SID_SIZE], users[SECURITY_MAX_SID_SIZE], authenticated[SECURITY_MAX_SID_SIZE],
        restrictedCode[SECURITY_MAX_SID_SIZE];
    DWORD sizes[4] = {sizeof(everyone), sizeof(users), sizeof(authenticated), sizeof(restrictedCode)};
    CreateWellKnownSid(WinWorldSid, nullptr, everyone, &sizes[0]);
    CreateWellKnownSid(WinBuiltinUsersSid, nullptr, users, &sizes[1]);
    CreateWellKnownSid(WinAuthenticatedUserSid, nullptr, authenticated, &sizes[2]);
    CreateWellKnownSid(WinRestrictedCodeSid, nullptr, restrictedCode, &sizes[3]);
    std::vector<SID_AND_ATTRIBUTES> restricting = {{everyone, 0}, {users, 0}, {authenticated, 0}, {restrictedCode, 0}};
    bool ok = OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &own) != FALSE;
    record(ok, L"opening the parent token");
    if (ok)
        ok = CreateRestrictedToken(own, DISABLE_MAX_PRIVILEGE, 1, &deny, 0, nullptr, options.container ? 0 : (DWORD)restricting.size(),
                                   options.container ? nullptr : restricting.data(), &token) != FALSE;
    record(ok, L"restricting the parent token");
    if (own) CloseHandle(own);
    if (ok) ok = ConvertStringSidToSidW(L"S-1-16-4096", &low) != FALSE;
    if (ok) {
        TOKEN_MANDATORY_LABEL label{{low, SE_GROUP_INTEGRITY}};
        ok = SetTokenInformation(token, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid(low)) != FALSE;
    }
    if (low) LocalFree(low);
    if (ok) ok = OwnedByItsAccount(token);
    if (ok && !options.container) ok = OpenToRestricted(token);
    record(ok, L"creating a restricted low-integrity token");
    const std::wstring unique = std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(++serial);
    if (options.container) profile_ = options.profile + L"." + unique;
    if (ok && options.container) {
        // The container's SID comes from its name alone; its profile is made with the child.
        const HRESULT named = DeriveAppContainerSidFromAppContainerName(profile_.c_str(), &package);
        ok = SUCCEEDED(named);
        if (!ok) SetLastError(HRESULT_CODE(named));
        record(ok, L"naming the AppContainer");
        birth->profile = profile_;
        birth->displayName = options.displayName;
        birth->description = options.description;
        birth->writable = options.writable;
    }
    // The capabilities it is given, if any.
    std::vector<SID_AND_ATTRIBUTES> &capabilities = birth->capabilities;
    for (const std::wstring &text : options.container ? options.capabilities : std::vector<std::wstring>{}) {
        PSID sid = nullptr;
        if (!ConvertStringSidToSidW(text.c_str(), &sid)) {
            ok = false;
            record(false, L"reading a capability");
            break;
        }
        birth->capabilitySids.push_back(sid);
        capabilities.push_back({sid, SE_GROUP_ENABLED});
    }
    SECURITY_CAPABILITIES &caps = birth->caps;
    caps.AppContainerSid = package;
    caps.Capabilities = capabilities.empty() ? nullptr : capabilities.data();
    caps.CapabilityCount = (DWORD)capabilities.size();
    SIZE_T size = 0;
    const DWORD attributes = options.container ? 3 : 2;
    InitializeProcThreadAttributeList(nullptr, attributes, 0, &size);
    birth->storage.resize(size);
    auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(birth->storage.data());
    if (InitializeProcThreadAttributeList(list, attributes, 0, &size)) birth->list = list;
    std::vector<HANDLE> &inherit = birth->inherit;
    inherit = options.inherit;
    ok = ok && birth->list && !inherit.empty() &&
         UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit.data(), inherit.size() * sizeof(HANDLE), nullptr,
                                   nullptr) &&
         (!options.container ||
          UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps, sizeof(caps), nullptr, nullptr));
    record(ok, L"setting inherited handles and AppContainer attributes");
    job_ = CreateJobObjectW(nullptr, nullptr);
    childjobs::Hold(job_);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limit.BasicLimitInformation.ActiveProcessLimit = (DWORD)std::max(1, options.processes);
    if (options.memory && options.memoryForWholeJob) {
        limit.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_JOB_MEMORY;
        limit.JobMemoryLimit = (SIZE_T)options.memory;
    } else if (options.memory) {
        limit.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limit.ProcessMemoryLimit = (SIZE_T)options.memory;
    }
    ok = ok && job_ && SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
    record(ok, L"setting the job limits");
    // In its job from the moment it is made: a parent that goes while a child is being made aside takes
    // it along, rather than leaving it suspended for good.
    birth->job = job_;
    ok = ok && UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &birth->job, sizeof(HANDLE), nullptr, nullptr);
    record(ok, L"putting the child in its job");
    if (ok && options.processes > 1) {
        // A job of several processes says when one of them crashes or a limit is reached.
        port_ = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
        JOBOBJECT_ASSOCIATE_COMPLETION_PORT association{job_, port_};
        if (!port_ || !SetInformationJobObject(job_, JobObjectAssociateCompletionPortInformation, &association, sizeof(association)))
            ALOG(L"sandbox: the job's reports could not be had (%lu)", GetLastError());
    }
    if (ok && options.cpuPercent > 0 && options.cpuPercent < 100) {
        // A hard cap: a script that spins never takes more than this of the machine. A Windows
        // that refuses the cap (an older or nested job) still runs the child, without it.
        JOBOBJECT_CPU_RATE_CONTROL_INFORMATION cpu{};
        cpu.ControlFlags = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
        cpu.CpuRate = (DWORD)options.cpuPercent * 100;
        if (!SetInformationJobObject(job_, JobObjectCpuRateControlInformation, &cpu, sizeof(cpu)))
            ALOG(L"sandbox: the processor cap could not be set (%lu) -- running without it", GetLastError());
    }
    PSECURITY_DESCRIPTOR sd = nullptr;
    // A child without a container reaches its station and desktop through RESTRICTED as well.
    std::wstring stationSddl = SharedSddl();
    if (!options.container) stationSddl.insert(stationSddl.find(L"S:"), L"(A;;GA;;;RC)");
    ConvertStringSecurityDescriptorToSecurityDescriptorW(stationSddl.c_str(), SDDL_REVISION_1, &sd, nullptr);
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    std::wstring stationName = options.stationPrefix + unique;
    const std::wstring desktopName = options.desktopPrefix + unique;
    std::unique_lock<std::mutex> stationLock(stationMutex);
    HWINSTA original = GetProcessWindowStation();
    BOOL adminMember = FALSE;
    CheckTokenMembership(nullptr, admin, &adminMember);
    // Windows permits only administrators to choose a station name. Ordinary users get a
    // noninteractive station named by their authentication ID, plus a private desktop.
    station_ = CreateWindowStationW(adminMember ? stationName.c_str() : nullptr, 0, WINSTA_ALL_ACCESS, &sa);
    record(station_ != nullptr, L"creating the private window station");
    if (station_) {
        DWORD nameBytes = 0;
        GetUserObjectInformationW(station_, UOI_NAME, nullptr, 0, &nameBytes);
        std::vector<wchar_t> name(nameBytes / sizeof(wchar_t) + 1);
        if (GetUserObjectInformationW(station_, UOI_NAME, name.data(), nameBytes, &nameBytes)) stationName = name.data();
    }
    if (station_ && SetProcessWindowStation(station_)) {
        desktop_ = CreateDesktopW(desktopName.c_str(), nullptr, nullptr, 0, GENERIC_ALL, &sa);
        record(desktop_ != nullptr, L"creating the private desktop");
        if (!SetProcessWindowStation(original)) ok = false;
    } else {
        record(false, L"selecting the private window station");
    }
    stationLock.unlock();
    if (sd) LocalFree(sd);
    ok = ok && desktop_;
    record(ok, L"creating a private window station and desktop");
    if (!ok) {
        if (why) *why = failure.empty() ? Format(L"the isolated renderer could not start (%lu)", GetLastError()) : failure;
        return false;
    }
    birth->desktop = stationName + L"\\" + desktopName;
    birth->program = options.program;
    birth->line = L"\"" + options.program + L"\"";
    if (!options.arguments.empty()) birth->line += L" " + options.arguments;
    wchar_t *const system = birth->directory;
    GetWindowsDirectoryW(system, MAX_PATH);
    std::wstring &environment = birth->environment;
    // The LowBox launcher expands the standard profile directories. No application environment,
    // credentials or custom PATH entries are inherited.
    for (const wchar_t *name : {L"ALLUSERSPROFILE", L"APPDATA", L"LOCALAPPDATA", L"PATH", L"ProgramData", L"PUBLIC", L"SystemDrive",
                                L"SystemRoot", L"TEMP", L"TMP", L"USERDOMAIN", L"USERNAME", L"USERPROFILE", L"WINDIR"}) {
        wchar_t value[32768]{};
        if (!wcscmp(name, L"PATH")) wcscpy_s(value, (std::wstring(system) + L"\\System32").c_str());
        else if (!GetEnvironmentVariableW(name, value, (DWORD)std::size(value))) continue;
        environment += name;
        environment += L'=';
        environment += value;
        environment += L'\0';
    }
    environment += L'\0';
    birth->flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | options.priorityClass;
    birth_ = std::move(birth);
    birth_->making.Begin([b = birth_.get()](PROCESS_INFORMATION *made) { return b->Make(made); }, options.aside);
    return options.aside || Arrive(why) == Arrival::Here;
}

Process::Arrival Process::Arrive(std::wstring *why) {
    if (!birth_) return process_ ? Arrival::Here : Arrival::Failed;
    if (birth_->making.Pending()) return Arrival::Waiting;
    PROCESS_INFORMATION made{};
    DWORD error = 0;
    const bool there = birth_->making.Take(&made, &error);
    const std::wstring stage =
        birth_->failed ? birth_->failed : L"starting " + birth_->program.substr(birth_->program.find_last_of(L"\\/") + 1);
    birth_.reset();
    if (!there) {
        if (why) *why = Format(L"%s (%lu)", stage.c_str(), error);
        return Arrival::Failed;
    }
    process_ = made.hProcess;
    id_ = made.dwProcessId;
    const bool runs = ResumeThread(made.hThread) != (DWORD)-1;
    if (!runs) {
        if (why) *why = Format(L"the isolated renderer could not start (%lu)", GetLastError());
        TerminateProcess(process_, 0);
    }
    CloseHandle(made.hThread);
    return runs ? Arrival::Here : Arrival::Failed;
}

}  // namespace animelogon::sandbox
