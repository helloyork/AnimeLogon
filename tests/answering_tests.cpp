// Answers to the settings page's requests made on a thread of their own (app/src/answering.h): made one
// after another in the order asked, off the asking thread, and the window told by a message each time.
#include "check.h"

#include <windows.h>

#include <cstdint>
#include <vector>

#include "answering.h"

namespace {

constexpr UINT kMade = WM_APP + 1;

}  // namespace

TEST(AnswersAreMadeAsideInTheOrderAsked) {
    const HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    CHECK(window != nullptr);
    if (!window) return;
    const DWORD here = GetCurrentThreadId();
    std::vector<DWORD> threads;
    {
        app::Answering answering(window, kMade);
        for (uint64_t id = 1; id <= 3; ++id)
            CHECK(answering.Run(id, [id, &threads] {
                threads.push_back(GetCurrentThreadId());
                Sleep(20);
                // The second cannot be made: it is answered with nothing.
                return id == 2 ? std::vector<uint8_t>() : std::vector<uint8_t>(id * 10, (uint8_t)id);
            }));
        std::vector<std::pair<uint64_t, app::Answering::Body>> made;
        int told = 0;
        const ULONGLONG start = GetTickCount64();
        while (made.size() < 3 && GetTickCount64() - start < 5000) {
            MSG m;
            while (PeekMessageW(&m, window, kMade, kMade, PM_REMOVE)) {
                ++told;
                for (auto &one : answering.Take()) made.push_back(std::move(one));
            }
            Sleep(5);
        }
        CHECK(told >= 1 && made.size() == 3);
        for (size_t i = 0; i < made.size(); ++i) {
            const uint64_t id = i + 1;
            CHECK(made[i].first == id && made[i].second);
            if (made[i].second) CHECK(made[i].second->size() == (id == 2 ? 0 : id * 10));
        }
        CHECK(answering.Take().empty());
    }
    CHECK(threads.size() == 3);
    for (const DWORD t : threads) CHECK(t != here && t == threads.front());
    DestroyWindow(window);
}
