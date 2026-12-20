#include "pipes.h"

#include <windows.h>

#include <cstring>
#include <string>

namespace animelogon::web {
namespace {

constexpr wchar_t kPrefix[] = L"\\\\.\\pipe\\";
constexpr size_t kPrefixLength = 9;

// The name under LOCAL\, or empty when it is no pipe name or is there already.
std::wstring Local(LPCWSTR name) {
    if (!name || _wcsnicmp(name, kPrefix, kPrefixLength) != 0 || _wcsnicmp(name + kPrefixLength, L"LOCAL\\", 6) == 0) return {};
    return std::wstring(kPrefix) + L"LOCAL\\" + (name + kPrefixLength);
}

HANDLE WINAPI CreateLocalPipe(LPCWSTR name, DWORD open, DWORD mode, DWORD instances, DWORD out, DWORD in, DWORD timeout,
                         LPSECURITY_ATTRIBUTES sa) {
    const std::wstring local = Local(name);
    return CreateNamedPipeW(local.empty() ? name : local.c_str(), open, mode, instances, out, in, timeout, sa);
}

HANDLE WINAPI OpenLocalPipe(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags,
                       HANDLE templ) {
    const std::wstring local = Local(name);
    return CreateFileW(local.empty() ? name : local.c_str(), access, share, sa, disposition, flags, templ);
}

// The overlay's to ask for (pipes.h): taken, and not passed on.
BOOL WINAPI KeepPowerRequest(HANDLE, POWER_REQUEST_TYPE) { return TRUE; }
BOOL WINAPI KeepPowerClear(HANDLE, POWER_REQUEST_TYPE) { return TRUE; }
EXECUTION_STATE WINAPI KeepExecutionState(EXECUTION_STATE) { return ES_CONTINUOUS; }

// Points `module`'s KERNEL32 imports of the functions above at the wrappers.
void Patch(HMODULE module) {
    auto base = reinterpret_cast<BYTE *>(module);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return;
    for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<const char *>(base + imp->Name), "KERNEL32.dll") != 0) continue;
        auto names = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imp->OriginalFirstThunk);
        auto slots = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const char *fn = reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData)->Name;
            const ULONG_PTR to = !strcmp(fn, "CreateNamedPipeW")          ? reinterpret_cast<ULONG_PTR>(&CreateLocalPipe)
                                 : !strcmp(fn, "CreateFileW")              ? reinterpret_cast<ULONG_PTR>(&OpenLocalPipe)
                                 : !strcmp(fn, "PowerSetRequest")          ? reinterpret_cast<ULONG_PTR>(&KeepPowerRequest)
                                 : !strcmp(fn, "PowerClearRequest")        ? reinterpret_cast<ULONG_PTR>(&KeepPowerClear)
                                 : !strcmp(fn, "SetThreadExecutionState") ? reinterpret_cast<ULONG_PTR>(&KeepExecutionState)
                                                                           : 0;
            if (!to) continue;
            DWORD old = 0;
            if (!VirtualProtect(&slots->u1.Function, sizeof(ULONG_PTR), PAGE_READWRITE, &old)) continue;
            slots->u1.Function = to;
            VirtualProtect(&slots->u1.Function, sizeof(ULONG_PTR), old, &old);
        }
    }
}

}  // namespace

bool PipesUnderLocal() {
    // From this program's folder, as what it imports in turn; not from the current directory or PATH.
    HMODULE cef = LoadLibraryExW(L"libcef.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!cef) return false;
    Patch(cef);
    return true;
}

}  // namespace animelogon::web
