#include "screenoff.h"

#include <dwmapi.h>

#include <vector>

#include "animelogon/childjobs.h"

namespace screenoff {
namespace {

BOOL CALLBACK Own(HWND hwnd, LPARAM list) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(hwnd)) reinterpret_cast<std::vector<HWND> *>(list)->push_back(hwnd);
    return TRUE;
}

}  // namespace

Result Now() {
    Result r;
    LARGE_INTEGER frequency{}, start{}, end{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    // The list is read whole first: the window manager answers this from its own tables.
    std::vector<HWND> windows;
    windows.reserve(16);
    EnumWindows(Own, reinterpret_cast<LPARAM>(&windows));
    for (HWND hwnd : windows) {
        const BOOL cloak = TRUE;
        if (SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak)))) ++r.windows;
        else ++r.failed;
    }
    // A thread adding or removing a job holds the list only for that; one stuck there would be odd,
    // and is not waited for long.
    r.jobs = animelogon::childjobs::EndAll(50);
    QueryPerformanceCounter(&end);
    r.ms = (double)(end.QuadPart - start.QuadPart) * 1000.0 / (double)frequency.QuadPart;
    return r;
}

}  // namespace screenoff
