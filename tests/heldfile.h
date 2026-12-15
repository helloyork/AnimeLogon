// A program whose start waits: while a HeldFile holds the file, CreateProcess of it does not return, as
// it has been seen not to for seconds while Windows starts. The file is held with an opportunistic lock,
// which makes whoever opens it wait until the holder lets go.
//
// The holder is a process of its own (fake_engine.cpp, --hold), which lets go after half a minute
// whatever happens: a process waiting for a lock it holds itself could not even be ended.
#pragma once

#include <windows.h>

#include <string>

#include "animelogon/text.h"

class HeldFile {
public:
    explicit HeldFile(const std::wstring &path) {
        SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
        for (HANDLE *e : {&held_, &wanted_, &release_}) *e = CreateEventW(&inheritable, TRUE, FALSE, nullptr);
        std::wstring line = animelogon::Format(L"\"%s\" --hold \"%s\" %llu %llu %llu", ANIMELOGON_FAKE_ENGINE, path.c_str(),
                                               (unsigned long long)(uintptr_t)held_, (unsigned long long)(uintptr_t)wanted_,
                                               (unsigned long long)(uintptr_t)release_);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(ANIMELOGON_FAKE_ENGINE, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return;
        CloseHandle(pi.hThread);
        holder_ = pi.hProcess;
        const HANDLE either[] = {held_, holder_};
        holds_ = WaitForMultipleObjects(2, either, FALSE, 15000) == WAIT_OBJECT_0;
    }
    ~HeldFile() {
        Release();
        if (holder_) CloseHandle(holder_);
        for (HANDLE e : {held_, wanted_, release_}) CloseHandle(e);
    }
    HeldFile(const HeldFile &) = delete;
    HeldFile &operator=(const HeldFile &) = delete;

    bool held() const { return holds_ && WaitForSingleObject(holder_, 0) == WAIT_TIMEOUT; }
    // Somebody waits to open the file.
    bool Wanted(DWORD ms) const { return WaitForSingleObject(wanted_, ms) == WAIT_OBJECT_0 && held(); }
    void Release() {
        SetEvent(release_);
        if (holder_) WaitForSingleObject(holder_, 10000);
        holds_ = false;
    }

private:
    HANDLE held_ = nullptr, wanted_ = nullptr, release_ = nullptr, holder_ = nullptr;
    bool holds_ = false;
};
