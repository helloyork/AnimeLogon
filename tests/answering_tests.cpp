// Answers to the settings page's requests made on a thread of their own (app/src/answering.h): made one
// after another in the order asked, off the asking thread, and the window told by a message each time.
#include "check.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <new>
#include <set>
#include <string>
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

// Messages to the page are made the same way, as text: those that could not be made come with nothing, in their place.
TEST(MessagesAreMadeAsideInTheOrderAsked) {
    const HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    CHECK(window != nullptr);
    if (!window) return;
    std::vector<std::pair<uint64_t, app::Messaging::Body>> made;
    {
        app::Messaging messaging(window, kMade);
        for (uint64_t id = 1; id <= 4; ++id)
            CHECK(messaging.Run(id, [id]() -> std::wstring {
                if (id == 3) throw std::bad_alloc();
                return L"{\"seq\":" + std::to_wstring(id) + L"}";
            }));
        const ULONGLONG start = GetTickCount64();
        while (made.size() < 4 && GetTickCount64() - start < 5000) {
            MSG m;
            while (PeekMessageW(&m, window, kMade, kMade, PM_REMOVE))
                for (auto &one : messaging.Take()) made.push_back(std::move(one));
            Sleep(5);
        }
    }
    CHECK(made.size() == 4);
    for (size_t i = 0; i < made.size(); ++i) {
        CHECK(made[i].first == i + 1);
        if (i == 2) CHECK(!made[i].second);
        else CHECK(made[i].second && *made[i].second == L"{\"seq\":" + std::to_wstring(i + 1) + L"}");
    }
    DestroyWindow(window);
}

// On several threads, with keys: a newer job of a key not begun yet is made in the older one's place and answers both,
// and a job never begins while another of its key is being made.
TEST(AnswersOfTheSameKeyAreMadeOnceAndOneAtATime) {
    const HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    CHECK(window != nullptr);
    if (!window) return;
    const HANDLE gate = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<int> replacedMade{0};
    std::atomic<bool> firstDone{false}, sameKeyOverlapped{false};
    std::mutex m;
    std::set<DWORD> threads;
    std::map<uint64_t, std::vector<uint8_t>> made;
    {
        app::Answering answering(window, kMade, 2);
        const auto note = [&] {
            std::lock_guard<std::mutex> hold(m);
            threads.insert(GetCurrentThreadId());
        };
        // Both threads held, on two keys, until the gate opens (which it does below, however long it takes a
        // busy machine to get there).
        CHECK(answering.Run(1, [&] {
            note();
            WaitForSingleObject(gate, 60000);
            Sleep(30);
            firstDone = true;
            return std::vector<uint8_t>{1};
        }, L"x"));
        CHECK(answering.Run(2, [&] {
            note();
            WaitForSingleObject(gate, 60000);
            return std::vector<uint8_t>{2};
        }, L"y"));
        // Once each thread has taken its own: at once, or a while later when every processor is busy.
        for (const ULONGLONG until = GetTickCount64() + 30000; GetTickCount64() < until; Sleep(10)) {
            std::lock_guard<std::mutex> hold(m);
            if (threads.size() == 2) break;
        }
        // Queued: the first of "z" is taken over by the second; the second of "x" waits for the first.
        CHECK(answering.Run(3, [&] {
            ++replacedMade;
            return std::vector<uint8_t>{3};
        }, L"z"));
        CHECK(answering.Run(4, [&] {
            note();
            return std::vector<uint8_t>{4};
        }, L"z"));
        CHECK(answering.Run(5, [&] {
            note();
            if (!firstDone) sameKeyOverlapped = true;
            return std::vector<uint8_t>{5};
        }, L"x"));
        SetEvent(gate);
        const ULONGLONG start = GetTickCount64();
        while (made.size() < 5 && GetTickCount64() - start < 30000) {
            MSG msg;
            while (PeekMessageW(&msg, window, kMade, kMade, PM_REMOVE))
                for (auto &[id, body] : answering.Take()) made[id] = body ? *body : std::vector<uint8_t>();
            Sleep(5);
        }
    }
    CHECK(made.size() == 5);
    CHECK(made[1] == std::vector<uint8_t>{1} && made[2] == std::vector<uint8_t>{2} && made[5] == std::vector<uint8_t>{5});
    CHECK(made[3] == std::vector<uint8_t>{4} && made[4] == std::vector<uint8_t>{4});
    CHECK(replacedMade == 0 && !sameKeyOverlapped);
    CHECK(threads.size() == 2 && !threads.count(GetCurrentThreadId()));
    CloseHandle(gate);
    DestroyWindow(window);
}
