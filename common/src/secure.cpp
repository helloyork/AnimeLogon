#include "animelogon/secure.h"

#include <aclapi.h>
#include <sddl.h>
#include <winternl.h>

#include <cwchar>

#include "animelogon/library.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"

namespace animelogon::secure {
namespace {

// Rights that change a file, or who may change it.
constexpr ACCESS_MASK kFileWriters =
    FILE_WRITE_DATA | FILE_APPEND_DATA | WRITE_DAC | WRITE_OWNER | DELETE | GENERIC_WRITE | GENERIC_ALL;
// Rights that add, remove or replace a name in a directory, or change who may.
constexpr ACCESS_MASK kDirWriters = FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_DELETE_CHILD | WRITE_DAC |
                                    WRITE_OWNER | DELETE | GENERIC_WRITE | GENERIC_ALL;

// FileDispositionInfoEx (Windows 10 1607), which the SDK hides at this _WIN32_WINNT, and its
// flags: delete, POSIX semantics (the name goes at once), ignore the read-only attribute.
constexpr auto kDispositionInfoEx = static_cast<FILE_INFO_BY_HANDLE_CLASS>(21);
constexpr DWORD kDeleteNow = 0x1 | 0x2 | 0x10;

constexpr int kMaxDepth = 64;

bool IsAdminClass(PSID sid) {
    if (!sid || !IsValidSid(sid)) return false;
    if (IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid))
        return true;
    PSID ti = nullptr;
    bool same = false;
    if (ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &ti)) {
        same = EqualSid(sid, ti) != FALSE;
        LocalFree(ti);
    }
    return same;
}

bool IsOwnerPlaceholder(PSID sid) {
    return IsWellKnownSid(sid, WinCreatorOwnerSid) || IsWellKnownSid(sid, WinCreatorOwnerRightsSid);
}

std::wstring SidText(PSID sid) {
    wchar_t *s = nullptr;
    std::wstring out = L"?";
    if (ConvertSidToStringSidW(sid, &s) && s) {
        out = s;
        LocalFree(s);
    }
    return out;
}

// Does an account outside SYSTEM/Administrators/TrustedInstaller hold any of `mask`?
bool GrantsOutside(PACL dacl, ACCESS_MASK mask, std::wstring *who) {
    if (!dacl) {
        *who = L"everyone (no DACL)";
        return true;
    }
    ACL_SIZE_INFORMATION info{};
    if (!GetAclInformation(dacl, &info, sizeof(info), AclSizeInformation)) {
        *who = L"an unreadable DACL";
        return true;
    }
    for (DWORD i = 0; i < info.AceCount; ++i) {
        ACE_HEADER *h = nullptr;
        if (!GetAce(dacl, i, reinterpret_cast<void **>(&h)) || !h) {
            *who = L"an unreadable entry";
            return true;
        }
        if (h->AceFlags & INHERIT_ONLY_ACE) continue;
        switch (h->AceType) {
        case ACCESS_DENIED_ACE_TYPE:
        case ACCESS_DENIED_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
            continue;
        case ACCESS_ALLOWED_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_ACE_TYPE: {
            const auto *a = reinterpret_cast<const ACCESS_ALLOWED_ACE *>(h);
            if (!(a->Mask & mask)) continue;
            PSID sid = (PSID)&a->SidStart;
            if (IsAdminClass(sid) || IsOwnerPlaceholder(sid)) continue;
            *who = SidText(sid);
            return true;
        }
        default:
            *who = L"an entry of type " + std::to_wstring(h->AceType);
            return true;
        }
    }
    return false;
}

bool OwnedByAdmins(HANDLE h, std::wstring *why) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD e = GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd);
    if (e != ERROR_SUCCESS) {
        *why = L"security unreadable (" + std::to_wstring(e) + L")";
        return false;
    }
    const bool ok = IsAdminClass(owner);
    if (!ok) *why = L"is owned by " + SidText(owner);
    LocalFree(sd);
    return ok;
}

bool HeldByAdmins(HANDLE h, bool directory, std::wstring *why) {
    BY_HANDLE_FILE_INFORMATION fi{};
    if (!GetFileInformationByHandle(h, &fi)) {
        *why = L"attributes unreadable (" + std::to_wstring(GetLastError()) + L")";
        return false;
    }
    if (fi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        *why = L"is a reparse point";
        return false;
    }
    const bool isDir = (fi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (isDir != directory) {
        *why = directory ? L"is not a directory" : L"is a directory";
        return false;
    }
    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD e = GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                    &owner, nullptr, &dacl, nullptr, &sd);
    if (e != ERROR_SUCCESS) {
        *why = L"security unreadable (" + std::to_wstring(e) + L")";
        return false;
    }
    bool ok = true;
    std::wstring who;
    if (!IsAdminClass(owner)) {
        *why = L"is owned by " + SidText(owner);
        ok = false;
    } else if (GrantsOutside(dacl, directory ? kDirWriters : kFileWriters, &who)) {
        *why = directory ? L"lets " + who + L" change its contents" : L"lets " + who + L" write it";
        ok = false;
    }
    LocalFree(sd);
    return ok;
}

std::wstring ParentOf(const std::wstring &path) {
    const size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

HANDLE OpenToLook(const std::wstring &path, bool directory) {
    return CreateFileW(path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);
}

// Enough to take an entry over, rename it and delete it; an unelevated caller gets just the latter two.
HANDLE OpenToTake(const std::wstring &path) {
    constexpr DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS;
    HANDLE h = CreateFileW(path.c_str(),
                           READ_CONTROL | WRITE_DAC | WRITE_OWNER | DELETE | FILE_READ_ATTRIBUTES |
                               FILE_WRITE_ATTRIBUTES,
                           kShareAll, nullptr, OPEN_EXISTING, flags, nullptr);
    if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED)
        h = CreateFileW(path.c_str(), DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, kShareAll, nullptr,
                        OPEN_EXISTING, flags, nullptr);
    return h;
}

bool IsMissing(DWORD e) { return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND; }

// --- One name at a time, inside a directory already open -------------------------------------
//
// Emptying a tree by full paths looks every directory on the way up again for each entry, so a
// directory renamed away and replaced by a junction after it was checked would be followed. Here
// every entry is opened by its own name relative to its parent's handle (OBJECT_ATTRIBUTES's
// RootDirectory), never by a path, and with FILE_OPEN_REPARSE_POINT, so a link is the entry itself:
// it is deleted as a link and what it leads to is never opened.

constexpr ULONG kOpenReparsePoint = 0x00200000;  // FILE_OPEN_REPARSE_POINT
constexpr ULONG kOpenForBackup = 0x00004000;     // FILE_OPEN_FOR_BACKUP_INTENT
constexpr ULONG kNonDirectoryFile = 0x00000040;  // FILE_NON_DIRECTORY_FILE
constexpr ULONG kCreateNew = 2;                  // FILE_CREATE

using NtCreateFileCall = NTSTATUS(NTAPI *)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER,
                                           ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
using NtSetInformationFileCall = NTSTATUS(NTAPI *)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
using StatusToErrorCall = ULONG(NTAPI *)(NTSTATUS);

struct NtCalls {
    NtCreateFileCall create = nullptr;
    NtSetInformationFileCall set = nullptr;
    StatusToErrorCall error = nullptr;
};

const NtCalls &Nt() {
    static const NtCalls calls = [] {
        NtCalls c;
        if (const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
            c.create = reinterpret_cast<NtCreateFileCall>(GetProcAddress(ntdll, "NtCreateFile"));
            c.set = reinterpret_cast<NtSetInformationFileCall>(GetProcAddress(ntdll, "NtSetInformationFile"));
            c.error = reinterpret_cast<StatusToErrorCall>(GetProcAddress(ntdll, "RtlNtStatusToDosError"));
        }
        return c;
    }();
    return calls;
}

// NtCreateFile on `name`, relative to `root` when it is not null (then `name` is one name) or an NT path
// ("\??\C:\..."), never following it if it is a link. `disposition` is FILE_OPEN or FILE_CREATE.
// INVALID_HANDLE_VALUE with the last error set when it cannot be opened or made.
HANDLE NtOpen(HANDLE root, const std::wstring &name, ACCESS_MASK access, ULONG share, ULONG disposition, ULONG options,
              ULONG attributes = 0) {
    const NtCalls &nt = Nt();
    if (!nt.create || !nt.error) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    if (name.size() > 32000) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return INVALID_HANDLE_VALUE;
    }
    UNICODE_STRING u{};
    u.Length = u.MaximumLength = (USHORT)(name.size() * sizeof(wchar_t));
    u.Buffer = const_cast<PWSTR>(name.c_str());
    OBJECT_ATTRIBUTES oa{};
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE, root, nullptr);
    IO_STATUS_BLOCK io{};
    HANDLE h = nullptr;
    const NTSTATUS s = nt.create(&h, access | SYNCHRONIZE, &oa, &io, nullptr, attributes, share, disposition,
                                 options | kOpenReparsePoint | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
    if (s < 0) {
        SetLastError(nt.error(s));
        return INVALID_HANDLE_VALUE;
    }
    return h;
}

// NtOpen for `name` -- one name, no separators -- in the directory `parent` is open on. An empty `name`
// opens `parent`'s own object again.
HANDLE CreateIn(HANDLE parent, const std::wstring &name, ACCESS_MASK access, ULONG share, ULONG disposition, ULONG options,
                ULONG attributes = 0) {
    if (name.size() > 255 || name.find_first_of(L"\\/") != std::wstring::npos || name == L"." || name == L"..") {
        SetLastError(ERROR_INVALID_NAME);
        return INVALID_HANDLE_VALUE;
    }
    return NtOpen(parent, name, access, share, disposition, options, attributes);
}

// Opens `name` in the directory `parent` is open on, without following it if it is a link, sharing
// everything. Elevated callers holding the backup and restore privileges are not stopped by the
// entry's permissions.
HANDLE OpenIn(HANDLE parent, const std::wstring &name, ACCESS_MASK access, ULONG options = 0) {
    return CreateIn(parent, name, access, kShareAll, FILE_OPEN, options | kOpenForBackup);
}

// The names in the directory `dir` is open on (with FILE_LIST_DIRECTORY), but "." and "..".
DWORD ListOpen(HANDLE dir, std::vector<std::wstring> *names) {
    std::vector<uint64_t> buffer(64 * 1024 / sizeof(uint64_t));  // FILE_FULL_DIR_INFO is 8-byte aligned
    for (FILE_INFO_BY_HANDLE_CLASS how = FileFullDirectoryRestartInfo;; how = FileFullDirectoryInfo) {
        if (!GetFileInformationByHandleEx(dir, how, buffer.data(), (DWORD)(buffer.size() * sizeof(uint64_t)))) {
            const DWORD e = GetLastError();
            return e == ERROR_NO_MORE_FILES ? ERROR_SUCCESS : e;
        }
        const auto *at = reinterpret_cast<const uint8_t *>(buffer.data());
        for (;;) {
            const auto *f = reinterpret_cast<const FILE_FULL_DIR_INFO *>(at);
            std::wstring name(f->FileName, f->FileNameLength / sizeof(wchar_t));
            if (name != L"." && name != L"..") names->push_back(std::move(name));
            if (!f->NextEntryOffset) break;
            at += f->NextEntryOffset;
        }
    }
}

// The name MoveAside gives an entry named `leaf`: "<leaf>.<12 lowercase hex digits>.old".
constexpr size_t kAsideHex = 12;
std::wstring AsideName(const std::wstring &leaf) { return leaf + L"." + RandomHex(kAsideHex / 2) + L".old"; }
bool IsAsideName(const std::wstring &name, const std::wstring &leaf) {
    const size_t n = leaf.size();
    if (!n || name.size() != n + 1 + kAsideHex + 4) return false;
    if (CompareStringOrdinal(name.c_str(), (int)n, leaf.c_str(), (int)n, TRUE) != CSTR_EQUAL || name[n] != L'.') return false;
    for (size_t i = n + 1; i < n + 1 + kAsideHex; ++i)
        if (!((name[i] >= L'0' && name[i] <= L'9') || (name[i] >= L'a' && name[i] <= L'f'))) return false;
    return name.compare(n + 1 + kAsideHex, 4, L".old") == 0;
}

// Renames what `h` is open on to "<its name>.<random>.old" in the directory it is in, that name in
// `*aside`. Being renamed through its handle, it is the very object that was checked that moves,
// wherever its name leads now.
DWORD MoveAside(HANDLE h, const std::wstring &path, std::wstring *aside) {
    const NtCalls &nt = Nt();
    if (!nt.set || !nt.error) return ERROR_PROC_NOT_FOUND;
    const size_t slash = path.find_last_of(L'\\');
    const std::wstring leaf = slash == std::wstring::npos ? path : path.substr(slash + 1);
    for (int attempt = 0; attempt < 8; ++attempt) {
        // A bare name, no RootDirectory: the entry is renamed within the directory it is in.
        *aside = AsideName(leaf);
        std::vector<uint64_t> buffer((sizeof(FILE_RENAME_INFO) + aside->size() * sizeof(wchar_t)) / sizeof(uint64_t) + 1);
        auto *rename = reinterpret_cast<FILE_RENAME_INFO *>(buffer.data());
        rename->ReplaceIfExists = FALSE;
        rename->RootDirectory = nullptr;
        rename->FileNameLength = (DWORD)(aside->size() * sizeof(wchar_t));
        memcpy(rename->FileName, aside->data(), rename->FileNameLength);
        IO_STATUS_BLOCK io{};
        constexpr ULONG kFileRenameInformation = 10;
        const NTSTATUS s = nt.set(h, &io, rename, (ULONG)(buffer.size() * sizeof(uint64_t)), kFileRenameInformation);
        if (s >= 0) return ERROR_SUCCESS;
        const DWORD e = nt.error(s);
        if (e != ERROR_ALREADY_EXISTS && e != ERROR_FILE_EXISTS) return e;
    }
    return ERROR_ALREADY_EXISTS;
}

class Descriptor {
public:
    explicit Descriptor(const wchar_t *sddl) {
        ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd_, nullptr);
    }
    ~Descriptor() {
        if (sd_) LocalFree(sd_);
    }
    Descriptor(const Descriptor &) = delete;
    Descriptor &operator=(const Descriptor &) = delete;
    PSECURITY_DESCRIPTOR get() const { return sd_; }

private:
    PSECURITY_DESCRIPTOR sd_ = nullptr;
};

// Take-ownership, restore and backup, enabled for the life of the object.
class Privileges {
public:
    Privileges() {
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token_)) return;
        Set want{};
        const wchar_t *names[3] = {SE_TAKE_OWNERSHIP_NAME, SE_RESTORE_NAME, SE_BACKUP_NAME};
        for (const wchar_t *n : names) {
            LUID luid{};
            if (!LookupPrivilegeValueW(nullptr, n, &luid)) continue;
            want.p[want.count].Luid = luid;
            want.p[want.count].Attributes = SE_PRIVILEGE_ENABLED;
            ++want.count;
        }
        DWORD got = sizeof(prev_);
        adjusted_ = want.count && AdjustTokenPrivileges(token_, FALSE, (PTOKEN_PRIVILEGES)&want, sizeof(prev_),
                                                        (PTOKEN_PRIVILEGES)&prev_, &got);
    }
    ~Privileges() {
        if (adjusted_) AdjustTokenPrivileges(token_, FALSE, (PTOKEN_PRIVILEGES)&prev_, 0, nullptr, nullptr);
        if (token_) CloseHandle(token_);
    }
    Privileges(const Privileges &) = delete;
    Privileges &operator=(const Privileges &) = delete;

private:
    struct Set {
        DWORD count;
        LUID_AND_ATTRIBUTES p[3];
    };
    HANDLE token_ = nullptr;
    bool adjusted_ = false;
    Set prev_{};
};

// Owner first: an owner may always rewrite the DACL. Applied to this one object; nothing
// beneath it is visited, so a link inside cannot carry the change anywhere else.
DWORD Hold(HANDLE h, const Descriptor &d) {
    if (!SetKernelObjectSecurity(h, OWNER_SECURITY_INFORMATION, d.get())) return GetLastError();
    if (!SetKernelObjectSecurity(h, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, d.get()))
        return GetLastError();
    return ERROR_SUCCESS;
}

DWORD DeleteByHandle(HANDLE h) {
    DWORD flags = kDeleteNow;
    if (SetFileInformationByHandle(h, kDispositionInfoEx, &flags, sizeof(flags))) return ERROR_SUCCESS;
    // Before Windows 10 1809: clear read-only by hand, then delete on close.
    FILE_BASIC_INFO basic{};
    if (GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof(basic)) &&
        (basic.FileAttributes & FILE_ATTRIBUTE_READONLY)) {
        basic.FileAttributes &= ~FILE_ATTRIBUTE_READONLY;
        if (!basic.FileAttributes) basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        SetFileInformationByHandle(h, FileBasicInfo, &basic, sizeof(basic));
    }
    FILE_DISPOSITION_INFO dispose{TRUE};
    return SetFileInformationByHandle(h, FileDispositionInfo, &dispose, sizeof(dispose)) ? ERROR_SUCCESS
                                                                                         : GetLastError();
}

DWORD RemoveOpen(HANDLE h, int depth);

// Deletes everything inside the directory `dir` is open on, each entry opened by its own name in it.
DWORD EmptyOpen(HANDLE dir, int depth) {
    if (depth > kMaxDepth) return ERROR_CANT_RESOLVE_FILENAME;
    HANDLE list = OpenIn(dir, L"", FILE_LIST_DIRECTORY, FILE_DIRECTORY_FILE);
    if (list == INVALID_HANDLE_VALUE) return GetLastError();
    std::vector<std::wstring> names;
    DWORD first = ListOpen(list, &names);
    for (const std::wstring &name : names) {
        HANDLE h = OpenIn(list, name, DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES);
        if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED)
            h = OpenIn(list, name, DELETE | FILE_READ_ATTRIBUTES);
        DWORD e = ERROR_SUCCESS;
        if (h == INVALID_HANDLE_VALUE) {
            e = GetLastError();
            if (IsMissing(e)) e = ERROR_SUCCESS;  // gone meanwhile
        } else {
            e = RemoveOpen(h, depth + 1);
            CloseHandle(h);
        }
        if (e != ERROR_SUCCESS && first == ERROR_SUCCESS) first = e;
    }
    CloseHandle(list);
    return first;
}

// The entry `h` is open on (with DELETE, not followed if it is a link): a file or a link of any kind
// goes as it is; a real directory is emptied first, through its own handle.
DWORD RemoveOpen(HANDLE h, int depth) {
    FILE_ATTRIBUTE_TAG_INFO tag{};
    DWORD e = GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof(tag)) ? ERROR_SUCCESS : GetLastError();
    if (e == ERROR_SUCCESS && (tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        e = EmptyOpen(h, depth);
    if (e == ERROR_SUCCESS) e = DeleteByHandle(h);
    return e;
}

// A new administrators-only file next to `file`. Returns its handle and name. In a sandbox (paths.h), which is the
// person's own copy, the file is theirs as the directory makes it: a process that is not elevated cannot give it to
// the administrators.
HANDLE CreateStaging(const std::wstring &file, std::wstring *staging, const wchar_t *sddl = kFileSddl) {
    const Descriptor sd(sddl);
    if (!sd.get()) return INVALID_HANDLE_VALUE;
    const bool sandbox = !paths::Sandbox().empty() && paths::IsWithin(file, paths::Sandbox());
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd.get(), FALSE};
    for (int attempt = 0; attempt < 8; ++attempt) {
        const std::wstring p = file + L"." + RandomHex(6) + L".tmp";
        HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE | WRITE_OWNER | WRITE_DAC | READ_CONTROL | DELETE, 0, sandbox ? nullptr : &sa,
                               CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) continue;
            return INVALID_HANDLE_VALUE;
        }
        // The creator's default owner may be the account rather than the group.
        if (!sandbox) Hold(h, sd);
        *staging = p;
        return h;
    }
    SetLastError(ERROR_FILE_EXISTS);
    return INVALID_HANDLE_VALUE;
}

DWORD Commit(HANDLE h, const std::wstring &staging, const std::wstring &file, bool ok, DWORD error) {
    if (ok && !FlushFileBuffers(h)) {
        ok = false;
        error = GetLastError();
    }
    CloseHandle(h);
    if (ok && !MoveFileExW(staging.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        ok = false;
        error = GetLastError();
    }
    if (!ok) {
        DeleteFileW(staging.c_str());
        return error ? error : ERROR_WRITE_FAULT;
    }
    std::wstring why;
    return IsTrusted(file, &why) ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}

// One directory on its own: administrators own it and nobody else may change its names.
bool DirectoryHeld(const std::wstring &dir, std::wstring *why) {
    HANDLE d = OpenToLook(dir, true);
    if (d == INVALID_HANDLE_VALUE) {
        *why = L"cannot be opened (" + std::to_wstring(GetLastError()) + L")";
        return false;
    }
    const bool ok = HeldByAdmins(d, true, why);
    CloseHandle(d);
    return ok;
}

}  // namespace

// In a sandbox (paths.h) the window's own copy stands in for the machine's data, which only
// administrators can change; the copy is the person's own, so it is taken as it is.
static bool InSandbox(const std::wstring &path) {
    const std::wstring &root = paths::Sandbox();
    return !root.empty() && paths::IsWithin(path, root);
}

bool IsTrustedDirectory(const std::wstring &dir, std::wstring *why) {
    if (!paths::IsPlainAbsolute(dir)) {
        *why = L"is not a plain absolute path";
        return false;
    }
    if (InSandbox(dir)) return true;
    std::wstring root = paths::DataDir();
    if (!paths::IsWithin(dir, root)) {
        // The library on a drive of its own: the directories in it as below, and what holds it
        // there (the drive, the directory's identity, the directory above, the root).
        const std::wstring library = library::Dir();
        if (!library::Elsewhere() || !paths::IsWithin(dir, library)) return DirectoryHeld(dir, why);
        std::wstring w;
        if (!library::Verify(&w)) {
            *why = L"is in a library that " + w;
            return false;
        }
        root = library;
    }
    // Inside the data directory every directory above counts too: any of them could
    // otherwise be renamed away and replaced, contents and all.
    for (std::wstring at = dir;; at = ParentOf(at)) {
        std::wstring w;
        if (!DirectoryHeld(at, &w)) {
            *why = at.size() == dir.size() ? w : at + L" " + w;
            return false;
        }
        if (at.size() <= root.size()) return true;
    }
}

bool IsTrusted(const std::wstring &file, std::wstring *why) {
    if (!paths::IsPlainAbsolute(file)) {
        *why = L"is not a plain absolute path";
        return false;
    }
    if (InSandbox(file)) {
        const DWORD a = GetFileAttributesW(file.c_str());
        if (a != INVALID_FILE_ATTRIBUTES && !(a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return true;
        *why = a == INVALID_FILE_ATTRIBUTES ? L"does not exist" : L"is not a plain file";
        return false;
    }
    std::wstring w;
    if (!IsTrustedDirectory(ParentOf(file), &w)) {
        *why = L"its directory " + w;
        return false;
    }
    HANDLE f = OpenToLook(file, false);
    if (f == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        *why = e == ERROR_FILE_NOT_FOUND ? std::wstring(L"does not exist")
                                         : L"cannot be opened (" + std::to_wstring(e) + L")";
        return false;
    }
    const bool ok = HeldByAdmins(f, false, why);
    CloseHandle(f);
    return ok;
}

bool RootIsOpen(const std::wstring &root, std::wstring *who) {
    HANDLE h = OpenToLook(root, true);
    if (h == INVALID_HANDLE_VALUE) {
        *who = L"anyone (the root cannot be opened: " + std::to_wstring(GetLastError()) + L")";
        return true;
    }
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD e = GetSecurityInfo(h, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, &sd);
    CloseHandle(h);
    if (e != ERROR_SUCCESS) {
        *who = L"anyone (its security is unreadable: " + std::to_wstring(e) + L")";
        return true;
    }
    // Adding files and folders to a root is ordinary (Authenticated Users may, on a drive Windows
    // formatted); deleting a child or taking over the root is what would let a directory in it go.
    const bool open = GrantsOutside(dacl, FILE_DELETE_CHILD | WRITE_DAC | WRITE_OWNER | GENERIC_ALL, who);
    LocalFree(sd);
    return open;
}

bool IsAdminOwnedFile(const std::wstring &file, std::wstring *why) {
    HANDLE f = OpenToLook(file, false);
    if (f == INVALID_HANDLE_VALUE) {
        *why = L"cannot be opened (" + std::to_wstring(GetLastError()) + L")";
        return false;
    }
    BY_HANDLE_FILE_INFORMATION fi{};
    bool ok = false;
    if (!GetFileInformationByHandle(f, &fi)) *why = L"attributes unreadable (" + std::to_wstring(GetLastError()) + L")";
    else if (fi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) *why = L"is a reparse point";
    else if (fi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) *why = L"is a directory";
    else if (fi.nNumberOfLinks != 1) *why = L"has more than one name";
    else ok = OwnedByAdmins(f, why);
    CloseHandle(f);
    return ok;
}

std::wstring ProcessUser(HANDLE process) {
    HANDLE token = nullptr;
    if (!process || !OpenProcessToken(process, TOKEN_QUERY, &token)) return {};
    std::vector<uint8_t> info;
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    info.resize(size ? size : 1);
    const bool read = size && GetTokenInformation(token, TokenUser, info.data(), size, &size);
    CloseHandle(token);
    LPWSTR text = nullptr;
    if (!read || !ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER *>(info.data())->User.Sid, &text)) return {};
    std::wstring sid = text;
    LocalFree(text);
    return sid;
}

DWORD GrantUsersWrite(const std::wstring &file) {
    Privileges priv;
    // Opened once, not following a link, and the grant made on that handle: what was checked is what
    // changes, whatever the name leads to by then.
    HANDLE f = CreateFileW(file.c_str(), READ_CONTROL | WRITE_DAC | FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (f == INVALID_HANDLE_VALUE) return GetLastError();
    // A plain file with one name, an administrator's: a second name, a link or another owner would
    // carry the grant to something settings.ini is not.
    BY_HANDLE_FILE_INFORMATION fi{};
    std::wstring why;
    DWORD e = GetFileInformationByHandle(f, &fi) ? ERROR_SUCCESS : GetLastError();
    if (e == ERROR_SUCCESS && ((fi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
                               fi.nNumberOfLinks != 1 || !OwnedByAdmins(f, &why)))
        e = ERROR_ACCESS_DENIED;
    PACL oldDacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (e == ERROR_SUCCESS)
        e = GetSecurityInfo(f, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &oldDacl, nullptr, &sd);
    PSID users = nullptr;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    if (e == ERROR_SUCCESS && !AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0,
                                                        0, 0, &users))
        e = GetLastError();
    PACL newDacl = nullptr;
    if (e == ERROR_SUCCESS) {
        EXPLICIT_ACCESSW ea{};
        ea.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_WRITE;
        ea.grfAccessMode = GRANT_ACCESS;
        ea.grfInheritance = NO_INHERITANCE;
        ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType = TRUSTEE_IS_GROUP;
        ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(users);
        e = SetEntriesInAclW(1, &ea, oldDacl, &newDacl);
    }
    if (e == ERROR_SUCCESS) {
        // A protected DACL stays protected: the file must not start inheriting from its directory.
        SECURITY_DESCRIPTOR_CONTROL control = 0;
        DWORD revision = 0;
        const bool isProtected = GetSecurityDescriptorControl(sd, &control, &revision) && (control & SE_DACL_PROTECTED);
        e = SetSecurityInfo(f, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | (isProtected ? PROTECTED_DACL_SECURITY_INFORMATION : 0),
                            nullptr, nullptr, newDacl, nullptr);
    }
    if (newDacl) LocalFree(newDacl);
    if (users) FreeSid(users);
    if (sd) LocalFree(sd);
    CloseHandle(f);
    return e;
}

DWORD SecureDirectory(const std::wstring &dir, const wchar_t *sddl) {
    Privileges priv;
    const Descriptor sd(sddl);
    if (!sd.get()) return ERROR_INVALID_SECURITY_DESCR;
    const std::wstring parent = ParentOf(dir);
    if (!parent.empty() && GetFileAttributesW(parent.c_str()) == INVALID_FILE_ATTRIBUTES)
        paths::CreateDirectories(parent);
    // What an earlier call set aside here and could not delete then.
    RemoveSetAside(dir);
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd.get(), FALSE};
    // Each round either makes the directory or clears the name; somebody who takes the name again
    // each time it is cleared gets a failure after a few.
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (CreateDirectoryW(dir.c_str(), &sa)) {
            // Administrators' from the moment it exists: nobody else can have opened it, or replace it.
            HANDLE d = OpenToTake(dir);
            if (d == INVALID_HANDLE_VALUE) return GetLastError();
            const DWORD e = Hold(d, sd);  // the creator's default owner may be the account
            CloseHandle(d);
            return e;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS) return GetLastError();
        HANDLE d = OpenToTake(dir);
        if (d == INVALID_HANDLE_VALUE) {
            const DWORD e = GetLastError();
            if (IsMissing(e)) continue;
            return e;
        }
        BY_HANDLE_FILE_INFORMATION fi{};
        if (!GetFileInformationByHandle(d, &fi)) {
            const DWORD e = GetLastError();
            CloseHandle(d);
            return e;
        }
        if (!(fi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            // A file or a link squatting on the name: the name goes, and the directory is made.
            const DWORD e = DeleteByHandle(d);
            CloseHandle(d);
            if (e != ERROR_SUCCESS) return e;
            continue;
        }
        std::wstring why;
        if (HeldByAdmins(d, true, &why)) {
            // Administrators' alone already: kept, with what is in it, and given `sddl`.
            const DWORD e = Hold(d, sd);
            CloseHandle(d);
            return e;
        }
        // A directory somebody else made or may change is not used, not even taken back: a handle
        // they opened on it before keeps the rights it was opened with (WRITE_DAC, DELETE), whoever
        // owns it afterwards. It is renamed aside and deleted with what is in it, and a new one made.
        ALOG(L"secure: %s %s -- set aside and deleted, and made again", dir.c_str(), why.c_str());
        std::wstring aside;
        DWORD e = MoveAside(d, dir, &aside);
        if (e == ERROR_SUCCESS) {
            // Under its new name, what cannot be deleted now (a program running from it) no
            // longer stands in the way; it is deleted the next time this directory is secured, or at
            // uninstall (RemoveSetAside).
            if (const DWORD left = RemoveOpen(d, 0); left != ERROR_SUCCESS)
                ALOG(L"secure: %s\\%s, set aside, is not deleted yet (%lu)", parent.c_str(), aside.c_str(), left);
        } else {
            e = RemoveOpen(d, 0);
        }
        CloseHandle(d);
        if (e != ERROR_SUCCESS) return e;
    }
    return ERROR_CANT_ACCESS_FILE;
}

DWORD WriteBytes(const std::wstring &file, const void *bytes, size_t size, const wchar_t *sddl) {
    Privileges priv;
    std::wstring staging;
    HANDLE h = CreateStaging(file, &staging, sddl);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    const auto *p = static_cast<const uint8_t *>(bytes);
    size_t done = 0;
    bool ok = true;
    DWORD error = ERROR_SUCCESS;
    while (ok && done < size) {
        const DWORD want = (DWORD)((size - done) > (1u << 24) ? (1u << 24) : (size - done));
        DWORD wrote = 0;
        ok = ::WriteFile(h, p + done, want, &wrote, nullptr) && wrote == want;
        if (!ok) error = GetLastError();
        done += wrote;
    }
    return Commit(h, staging, file, ok, error);
}

HANDLE OpenPlainFile(const std::wstring &path, std::wstring *why) {
    if (!paths::IsPlainAbsolute(path)) {
        *why = L"is not a plain absolute path";
        SetLastError(ERROR_BAD_PATHNAME);
        return INVALID_HANDLE_VALUE;
    }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        *why = IsMissing(e) ? std::wstring(L"does not exist") : L"cannot be opened (" + std::to_wstring(e) + L")";
        SetLastError(e);
        return INVALID_HANDLE_VALUE;
    }
    BY_HANDLE_FILE_INFORMATION fi{};
    if (!GetFileInformationByHandle(h, &fi)) {
        *why = L"attributes unreadable (" + std::to_wstring(GetLastError()) + L")";
    } else if (fi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        *why = L"is a reparse point";
    } else if (fi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        *why = L"is a directory";
    } else if (fi.nNumberOfLinks != 1) {
        *why = L"has more than one name";
    } else {
        // Where the handle really is. A junction or link in any directory on the way shows
        // up as a different path.
        std::vector<wchar_t> buf(32768);
        const DWORD n = GetFinalPathNameByHandleW(h, buf.data(), (DWORD)buf.size(), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        std::wstring resolved(buf.data(), n < buf.size() ? n : 0);
        if (resolved.compare(0, 4, L"\\\\?\\") == 0) resolved.erase(0, 4);
        if (resolved.size() == path.size() &&
            CompareStringOrdinal(resolved.c_str(), (int)resolved.size(), path.c_str(), (int)path.size(), TRUE) ==
                CSTR_EQUAL)
            return h;
        *why = L"resolves to " + (resolved.empty() ? std::wstring(L"an unknown path") : resolved);
    }
    CloseHandle(h);
    SetLastError(ERROR_ACCESS_DENIED);
    return INVALID_HANDLE_VALUE;
}

DWORD CopyInto(HANDLE in, const std::wstring &file, const std::function<bool(uint64_t, uint64_t)> &progress) {
    Privileges priv;
    LARGE_INTEGER size{}, at{}, zero{};
    if (!GetFileSizeEx(in, &size) || !SetFilePointerEx(in, zero, &at, FILE_CURRENT)) return GetLastError();
    const uint64_t total = size.QuadPart > at.QuadPart ? (uint64_t)(size.QuadPart - at.QuadPart) : 0;
    std::wstring staging;
    HANDLE h = CreateStaging(file, &staging);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    std::vector<uint8_t> buf(1u << 20);
    uint64_t done = 0;
    bool ok = true;
    DWORD error = ERROR_SUCCESS;
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(in, buf.data(), (DWORD)buf.size(), &got, nullptr)) {
            ok = false;
            error = GetLastError();
            break;
        }
        if (!got) break;
        DWORD wrote = 0;
        if (!::WriteFile(h, buf.data(), got, &wrote, nullptr) || wrote != got) {
            ok = false;
            error = GetLastError();
            break;
        }
        done += got;
        if (progress && !progress(done, total)) {
            ok = false;
            error = ERROR_CANCELLED;
            break;
        }
    }
    return Commit(h, staging, file, ok, error);
}

DWORD RemoveTree(const std::wstring &dir) {
    Privileges priv;
    // `dir` itself by its path, not followed if it is a link; everything under it through handles.
    HANDLE h = CreateFileW(dir.c_str(), DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED)
        h = CreateFileW(dir.c_str(), DELETE | FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        return IsMissing(e) ? ERROR_SUCCESS : e;
    }
    const DWORD e = RemoveOpen(h, 0);
    CloseHandle(h);
    return e;
}

DWORD RemoveSetAside(const std::wstring &dir) {
    const std::wstring parent = ParentOf(dir);
    if (parent.empty() || parent.size() + 1 >= dir.size()) return ERROR_SUCCESS;
    const std::wstring leaf = dir.substr(parent.size() + 1);
    // The pattern finds candidates; only names exactly as MoveAside makes them are taken.
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW f;
    HANDLE find = FindFirstFileExW((dir + L".*.old").c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return ERROR_SUCCESS;
    do {
        if (IsAsideName(f.cFileName, leaf)) names.push_back(f.cFileName);
    } while (FindNextFileW(find, &f));
    FindClose(find);
    DWORD first = ERROR_SUCCESS;
    for (const std::wstring &name : names) {
        const DWORD e = RemoveTree(parent + L"\\" + name);
        if (e == ERROR_SUCCESS) ALOG(L"secure: %s\\%s, set aside earlier, deleted", parent.c_str(), name.c_str());
        else ALOG(L"secure: %s\\%s, set aside earlier, is still not deleted (%lu)", parent.c_str(), name.c_str(), e);
        if (e != ERROR_SUCCESS && first == ERROR_SUCCESS) first = e;
    }
    return first;
}

namespace {

// What a held directory is opened with. FILE_LIST_DIRECTORY (and FILE_TRAVERSE) take part in share
// checks, so a handle with them that leaves out FILE_SHARE_DELETE keeps anybody from opening the
// directory with DELETE -- to rename or delete it -- while it is open; rights that take no part in share
// checks (READ_CONTROL, FILE_READ_ATTRIBUTES) would hold nothing.
constexpr ACCESS_MASK kHoldDirectory = FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES;
constexpr ULONG kShareHold = FILE_SHARE_READ | FILE_SHARE_WRITE;

// A directory that is no link: ERROR_SUCCESS, or the error and why not.
DWORD PlainDirectoryOpen(HANDLE h, std::wstring *why) {
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if (!GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof(tag))) {
        const DWORD e = GetLastError();
        *why = L"attributes unreadable (" + std::to_wstring(e) + L")";
        return e;
    }
    if (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        *why = L"is a link (a reparse point)";
        return ERROR_REPARSE_POINT_ENCOUNTERED;
    }
    if (!(tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        *why = L"is not a directory";
        return ERROR_DIRECTORY;
    }
    return ERROR_SUCCESS;
}

std::wstring Unopened(DWORD e) {
    if (IsMissing(e)) return L"does not exist";
    if (e == ERROR_DIRECTORY) return L"is not a directory";
    if (e == ERROR_SHARING_VIOLATION) return L"is in use (32)";
    return L"cannot be opened (" + std::to_wstring(e) + L")";
}

}  // namespace

HANDLE OpenPlainDirectory(const std::wstring &dir, std::wstring *why) {
    if (!paths::IsPlainAbsolute(dir)) {
        *why = L"is not a plain absolute path";
        SetLastError(ERROR_BAD_PATHNAME);
        return INVALID_HANDLE_VALUE;
    }
    // An NT path, not CreateFileW's: a directory opened that way would carry backup intent.
    HANDLE d = NtOpen(nullptr, L"\\??\\" + dir, kHoldDirectory, kShareHold, FILE_OPEN, FILE_DIRECTORY_FILE);
    if (d == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        *why = Unopened(e);
        SetLastError(e);
        return INVALID_HANDLE_VALUE;
    }
    if (const DWORD e = PlainDirectoryOpen(d, why)) {
        CloseHandle(d);
        SetLastError(e);
        return INVALID_HANDLE_VALUE;
    }
    return d;
}

HANDLE OpenPlainDirectoryIn(HANDLE parent, const std::wstring &name, bool create, bool *created, std::wstring *why) {
    if (created) *created = false;
    // Two rounds: a name made by somebody else between finding it missing and making it is opened as it is.
    for (int round = 0; round < 2; ++round) {
        HANDLE d = CreateIn(parent, name, kHoldDirectory, kShareHold, FILE_OPEN, FILE_DIRECTORY_FILE);
        bool made = false;
        if (d == INVALID_HANDLE_VALUE && create && IsMissing(GetLastError())) {
            d = CreateIn(parent, name, kHoldDirectory | DELETE, kShareHold, kCreateNew, FILE_DIRECTORY_FILE);
            if (d == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ALREADY_EXISTS) continue;
            made = d != INVALID_HANDLE_VALUE;
        }
        if (d == INVALID_HANDLE_VALUE) {
            const DWORD e = GetLastError();
            *why = Unopened(e);
            SetLastError(e);
            return INVALID_HANDLE_VALUE;
        }
        if (const DWORD e = PlainDirectoryOpen(d, why)) {
            if (made) DeleteByHandle(d);
            CloseHandle(d);
            SetLastError(e);
            return INVALID_HANDLE_VALUE;
        }
        if (created) *created = made;
        return d;
    }
    *why = L"was made and taken away again meanwhile";
    SetLastError(ERROR_ALREADY_EXISTS);
    return INVALID_HANDLE_VALUE;
}

HANDLE CreateFileIn(HANDLE dir, const std::wstring &name) {
    HANDLE f = CreateIn(dir, name, FILE_GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES, 0, kCreateNew, kNonDirectoryFile,
                        FILE_ATTRIBUTE_NORMAL);
    if (f == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ALREADY_EXISTS) SetLastError(ERROR_FILE_EXISTS);
    return f;
}

DWORD DeleteEntryIn(HANDLE dir, const std::wstring &name, std::wstring *why) {
    HANDLE h = CreateIn(dir, name, DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, kShareAll, FILE_OPEN, 0);
    if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED)
        h = CreateIn(dir, name, DELETE | FILE_READ_ATTRIBUTES, kShareAll, FILE_OPEN, 0);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        if (IsMissing(e)) return ERROR_SUCCESS;
        *why = Unopened(e);
        return e;
    }
    FILE_ATTRIBUTE_TAG_INFO tag{};
    DWORD e = GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof(tag)) ? ERROR_SUCCESS : GetLastError();
    if (e != ERROR_SUCCESS) {
        *why = L"attributes unreadable (" + std::to_wstring(e) + L")";
    } else if ((tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        *why = L"is a directory";
        e = ERROR_DIRECTORY_NOT_SUPPORTED;
    } else if ((e = DeleteByHandle(h)) != ERROR_SUCCESS) {
        *why = L"cannot be deleted (" + std::to_wstring(e) + L")";
    }
    CloseHandle(h);
    return e;
}

DWORD DeleteOpen(HANDLE h) { return DeleteByHandle(h); }

bool ReadHandleBytes(HANDLE h, std::vector<uint8_t> *bytes, size_t limit) {
    LARGE_INTEGER size{}, at{}, zero{};
    if (!GetFileSizeEx(h, &size) || !SetFilePointerEx(h, zero, &at, FILE_CURRENT)) return false;
    const uint64_t left = size.QuadPart > at.QuadPart ? (uint64_t)(size.QuadPart - at.QuadPart) : 0;
    if (left > limit) return false;
    bytes->resize((size_t)left);
    size_t done = 0;
    bool ok = true;
    while (ok && done < bytes->size()) {
        DWORD got = 0;
        const DWORD want = (DWORD)((bytes->size() - done) > (1u << 24) ? (1u << 24) : (bytes->size() - done));
        ok = ReadFile(h, bytes->data() + done, want, &got, nullptr) && got;
        done += got;
    }
    return ok;
}

bool ReadFileBytes(const std::wstring &file, std::vector<uint8_t> *bytes, size_t limit) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    // Closed however this ends: there may not be the memory for what the file holds.
    const struct Close {
        HANDLE h;
        ~Close() { CloseHandle(h); }
    } close{h};
    BY_HANDLE_FILE_INFORMATION fi{};
    return GetFileInformationByHandle(h, &fi) && !(fi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && ReadHandleBytes(h, bytes, limit);
}

}  // namespace animelogon::secure
