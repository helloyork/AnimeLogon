// Files that only administrators can change, and the check the logon screen makes before
// it reads one. Everything the SYSTEM overlay reads from disk goes through IsTrusted.
#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace animelogon::secure {

// Administrators and SYSTEM: full control. Users: read. Owner: Administrators. Protected.
constexpr const wchar_t *kDirSddl = L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;BU)";
constexpr const wchar_t *kFileSddl = L"O:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FR;;;BU)";
// The same without the Users read: for what somebody's own session reported (live.ini).
constexpr const wchar_t *kPrivateFileSddl = L"O:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)";
// The same with Users read and execute: a program a signed-in user may run from where it is (a
// plugin's engine, which the settings app starts for its preview). Still nobody but
// Administrators and SYSTEM may change it.
constexpr const wchar_t *kProgramFileSddl = L"O:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;BU)";
// A directory Users may make folders in and do nothing else with: not list it, not open what
// another made. Each folder made in it is its maker's alone, and administrators' (CREATOR OWNER).
// 0x1000a4 is SYNCHRONIZE, FILE_READ_ATTRIBUTES, FILE_TRAVERSE and FILE_ADD_SUBDIRECTORY. For
// library::ImportIn.
constexpr const wchar_t *kImportDirSddl = L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;;0x1000a4;;;BU)(A;OICIIO;FA;;;CO)";

// True when the owner is SYSTEM, Administrators or TrustedInstaller, no other account may
// write the file or replace it, and none of it is a reparse point. For anything inside
// paths::DataDir() or the library (library.h), every directory up to and including that root is
// checked too, and a library on a drive of its own must pass library::Verify.
bool IsTrusted(const std::wstring &file, std::wstring *why);
bool IsTrustedDirectory(const std::wstring &dir, std::wstring *why);

// Whether a drive's root (such as L"D:\\") lets anyone but administrators delete what is in it,
// or change its owner or permissions; `who` names the first such account. A directory in a root
// that does not cannot be taken away and replaced by them, whatever lies beside it. An unreadable
// root counts as open.
bool RootIsOpen(const std::wstring &root, std::wstring *who);

// A plain file (no link, a single name) owned by SYSTEM, Administrators or TrustedInstaller,
// whatever its DACL. For settings.ini, which Users may rewrite but never create.
bool IsAdminOwnedFile(const std::wstring &file, std::wstring *why);

// The account a process runs as, as a SID string ("S-1-5-21-..."), or "" when it cannot be read.
// `process` needs PROCESS_QUERY_LIMITED_INFORMATION; its token is read only if this process may query
// it, which its own account and an elevated administrator may, and another standard account may not.
// For telling whether the program at the other end of a pipe is the same person's.
std::wstring ProcessUser(HANDLE process);

// Elevated callers only. Creates `dir` (and parents) with `sddl` from the start, or keeps the
// directory there when only administrators hold it already and applies `sddl` to it. One that
// somebody else made or may change is never reused: it is renamed aside through its handle and
// deleted with what is in it, without following links, and a new one is made -- with
// kImportDirSddl, which lets Users add to it, every time. A name taken again each time it is
// cleared fails after a few rounds. What was set aside and could not be deleted, because
// something in it was in use (a program running from it), stays beside it until the next call
// (RemoveSetAside).
DWORD SecureDirectory(const std::wstring &dir, const wchar_t *sddl = kDirSddl);

// Adds a Users read+write ACE to an existing file, so the unelevated settings app can edit
// it. For settings.ini only, which holds ids and enums the SYSTEM side never treats as a
// path, so IsTrusted is deliberately not asked of it. The file is opened without following a
// link and changed through that handle, and only when it is a plain file with one name that
// SYSTEM, Administrators or TrustedInstaller owns; ERROR_ACCESS_DENIED otherwise.
DWORD GrantUsersWrite(const std::wstring &file);

// Writes `bytes` to `file` through a new administrators-only file in the same directory,
// then renames it over `file`. `sddl` is the new file's security descriptor.
DWORD WriteBytes(const std::wstring &file, const void *bytes, size_t size, const wchar_t *sddl = kFileSddl);

// Opens an existing file for reading and keeps writers out until it is closed. Refuses
// reparse points, directories, files with more than one name, and a path that resolves
// anywhere else (a link in one of its directories). `path` must be plain absolute.
HANDLE OpenPlainFile(const std::wstring &path, std::wstring *why);

// Copies the rest of `source`, from its current position, into `file` the same way as
// WriteBytes. `progress` receives bytes copied so far and may return false to cancel.
DWORD CopyInto(HANDLE source, const std::wstring &file,
               const std::function<bool(uint64_t done, uint64_t total)> &progress = {});

// Deletes `dir` and everything under it without following links. Only `dir` is looked up by its
// path; each entry under it is opened by its own name relative to its directory's handle, so a
// directory swapped for a link meanwhile is not followed, and a link -- a junction, a symbolic link,
// any reparse point -- is deleted as a link, never what it leads to.
DWORD RemoveTree(const std::wstring &dir);

// Deletes what SecureDirectory set aside in place of `dir` and could not delete then, because something
// in it was in use, such as a program running from it: "<name of dir>.<12 hex digits>.old" beside it,
// each with RemoveTree. SecureDirectory does this for its own directory first; the uninstaller for the
// folders it removes. Logs each; the first error, ERROR_SUCCESS when there was none or nothing to delete.
DWORD RemoveSetAside(const std::wstring &dir);

// --- Writing into a folder somebody else controls, never through a link ------------------------
//
// For an elevated caller writing where another account may make, rename or replace names (its own
// profile, %ProgramData%). Each directory is opened once and held: by its path only at the top, every
// name below relative to its parent's handle, never followed if it is a link, and each handle has
// FILE_LIST_DIRECTORY and does not share delete -- so while it is open nobody can open that directory to
// rename or delete it, and what was checked is what is written into. The callers' own rights decide what
// they may do (no backup intent): an account's denial stands.

// Opens the directory `dir` by its path, refusing a reparse point (a junction, a symbolic link) or
// anything that is not a directory: INVALID_HANDLE_VALUE with the last error set and `why`. Whoever owns it.
HANDLE OpenPlainDirectory(const std::wstring &dir, std::wstring *why);

// The same for `name` (one name, no separators) in the directory `parent` is open on, opened relative to
// that handle. With `create` it is made when missing, with the security it inherits, and `*created` says
// so; the handle then also has DELETE, to take it away again (DeleteOpen) while it is empty.
HANDLE OpenPlainDirectoryIn(HANDLE parent, const std::wstring &name, bool create, bool *created, std::wstring *why);

// A new file `name` in the directory `dir` is open on, made relative to that handle with FILE_CREATE: an
// entry already there, a link included, is never opened (ERROR_FILE_EXISTS). Open for writing and
// deleting, shared with nobody; the security it inherits.
HANDLE CreateFileIn(HANDLE dir, const std::wstring &name);

// Deletes the entry `name` in the directory `dir` is open on as it is: a link -- a junction, a symbolic
// link -- as the link, never what it leads to; a file with several names loses this one only. A directory
// that is no link is not deleted (ERROR_DIRECTORY_NOT_SUPPORTED). ERROR_SUCCESS when there is none.
DWORD DeleteEntryIn(HANDLE dir, const std::wstring &name, std::wstring *why);

// Deletes what `h` is open on, opened with DELETE (a directory only when it is empty).
DWORD DeleteOpen(HANDLE h);

// Reads a whole file, refusing reparse points and anything larger than `limit`.
bool ReadFileBytes(const std::wstring &file, std::vector<uint8_t> *bytes, size_t limit);
// The same from an open handle, from its current position to the end.
bool ReadHandleBytes(HANDLE h, std::vector<uint8_t> *bytes, size_t limit);

}  // namespace animelogon::secure
