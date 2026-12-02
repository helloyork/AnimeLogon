// What a test does to run a program from the build tree inside the sandbox, as the installer lets it
// run from the install folder.
#pragma once

#include <windows.h>
#include <aclapi.h>

#include <string>

// Lets every AppContainer read and run what is in `dir`, as the installer lets it in the install
// folder: web.exe loads libcef.dll and the rest from its own folder inside the sandbox.
inline bool LetContainersRead(const std::wstring &dir) {
    BYTE sid[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(sid);
    PACL current = nullptr, updated = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!CreateWellKnownSid(WinBuiltinAnyPackageSid, nullptr, sid, &size) ||
        GetNamedSecurityInfoW(dir.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &current, nullptr, &sd) !=
            ERROR_SUCCESS)
        return false;
    EXPLICIT_ACCESSW grant{};
    grant.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
    grant.grfAccessMode = GRANT_ACCESS;
    grant.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    grant.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    grant.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    grant.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
    const bool ok = SetEntriesInAclW(1, &grant, current, &updated) == ERROR_SUCCESS &&
                    SetNamedSecurityInfoW(const_cast<LPWSTR>(dir.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                          updated, nullptr) == ERROR_SUCCESS;
    if (updated) LocalFree(updated);
    LocalFree(sd);
    return ok;
}
