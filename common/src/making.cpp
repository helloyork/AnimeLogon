#include "animelogon/making.h"

#include <system_error>
#include <utility>

namespace animelogon {

void Making::End() {
    PROCESS_INFORMATION left{};
    if (!Take(&left, nullptr)) return;
    TerminateProcess(left.hProcess, 0);
    CloseHandle(left.hProcess);
    CloseHandle(left.hThread);
}

void Making::Run(const Make &make) {
    PROCESS_INFORMATION made{};
    if (make(&made)) {
        process_ = made;
    } else {
        error_ = GetLastError();
    }
    done_.store(true, std::memory_order_release);
}

void Making::Begin(Make make, bool aside) {
    if (begun_) return;
    begun_ = true;
    if (aside) {
        try {
            thread_ = std::thread([this, make] { Run(make); });
            return;
        } catch (const std::system_error &) {
            // No thread to be had: made here, as without `aside`.
        }
    }
    Run(make);
}

bool Making::Take(PROCESS_INFORMATION *process, DWORD *error) {
    if (thread_.joinable()) thread_.join();
    if (error) *error = error_;
    *process = std::exchange(process_, PROCESS_INFORMATION{});
    return process->hProcess != nullptr;
}

}  // namespace animelogon
