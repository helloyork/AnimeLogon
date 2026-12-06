#include "console.h"

#include <algorithm>
#include <cstdio>

#include "animelogon/text.h"

using animelogon::Format;

namespace alc {

namespace {

constexpr const wchar_t *kPromptColour = L"\x1b[36m", *kComplaintColour = L"\x1b[31m", *kPlain = L"\x1b[0m";

// Lines as the console writes them: each ending in CR LF, the last one too.
std::wstring Lines(const std::wstring &text) {
    std::wstring s;
    s.reserve(text.size() + 8);
    for (wchar_t c : text) {
        if (c == L'\r') continue;
        if (c == L'\n') s += L'\r';
        s += c;
    }
    if (s.empty() || s.back() != L'\n') s += L"\r\n";
    return s;
}

bool Ctrl(DWORD state) { return (state & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0; }
bool Alt(DWORD state) { return (state & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0; }

}  // namespace

bool Console::Open(const std::wstring &prompt, const std::vector<std::wstring> &commands) {
    in_ = GetStdHandle(STD_INPUT_HANDLE);
    out_ = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!GetConsoleMode(in_, &inMode_) || !GetConsoleMode(out_, &outMode_)) return false;
    if (!SetConsoleMode(out_, outMode_ | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) return false;
    // Keys one at a time, not echoed; Ctrl+C as a key rather than a signal, so that the session is
    // closed as its window's close button closes it. Quick Edit stays as it was, for copying.
    const DWORD keys = (inMode_ | ENABLE_WINDOW_INPUT) &
                       ~(DWORD)(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT | ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_MOUSE_INPUT);
    if (!SetConsoleMode(in_, keys)) {
        SetConsoleMode(out_, outMode_);
        return false;
    }
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    prompt_ = prompt;
    commands_ = commands;
    open_ = true;
    std::fflush(stdout);
    std::fflush(stderr);
    return true;
}

void Console::Close() {
    if (!open_) return;
    SetConsoleMode(in_, inMode_);
    SetConsoleMode(out_, outMode_);
    CloseHandle(stop_);
    stop_ = nullptr;
    open_ = false;
}

void Console::Write(const std::wstring &s) {
    DWORD wrote = 0;
    WriteConsoleW(out_, s.data(), (DWORD)s.size(), &wrote, nullptr);
}

int Console::Width() {
    // Text wraps at the buffer's width, which is the window's in Windows Terminal, the terminal of VS
    // Code, and conhost when it wraps text on resize.
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(out_, &info) && info.dwSize.X > 0) return info.dwSize.X;
    return 80;
}

std::wstring Console::Erased() {
    std::wstring s;
    if (row_ > 0) s += Format(L"\x1b[%dA", row_);
    s += L"\r\x1b[J";
    row_ = 0;
    return s;
}

std::wstring Console::Drawn() {
    const int cols = std::max(Width(), 1);
    std::wstring s = Erased();
    s += kPromptColour + prompt_ + kPlain + edit_.text();
    const int before = Columns(prompt_);
    const int total = before + Columns(edit_.text());
    const int endRow = total / cols;
    // At the end of a full row the cursor waits there for the next character: a space moves it onto
    // the row below, where the counting has it.
    if (total > 0 && total % cols == 0) s += L" \r";
    const int at = before + Columns(edit_.text().substr(0, edit_.cursor()));
    const int atRow = at / cols;
    if (endRow > atRow) s += Format(L"\x1b[%dA", endRow - atRow);
    s += Format(L"\x1b[%dG", at % cols + 1);
    row_ = atRow;
    return s;
}

void Console::Print(const std::wstring &text) {
    std::lock_guard<std::mutex> hold(lock_);
    if (!open_) {
        std::fwprintf(stdout, L"%s", Lines(text).c_str());
        std::fflush(stdout);
        return;
    }
    Write(reading_ ? Erased() + Lines(text) + Drawn() : Lines(text));
}

void Console::Complain(const std::wstring &text) {
    std::lock_guard<std::mutex> hold(lock_);
    if (!open_) {
        std::fwprintf(stderr, L"%s", Lines(text).c_str());
        return;
    }
    const std::wstring said = kComplaintColour + Lines(text) + kPlain;
    Write(reading_ ? Erased() + said + Drawn() : said);
}

void Console::Clear() {
    std::lock_guard<std::mutex> hold(lock_);
    if (open_) Write(L"\x1b[2J\x1b[3J\x1b[H");
    row_ = 0;
}

void Console::Stop() {
    if (stop_) SetEvent(stop_);
}

void Console::Key(const KEY_EVENT_RECORD &key, bool *done, bool *cancel) {
    const WORD vk = key.wVirtualKeyCode;
    const wchar_t c = key.uChar.UnicodeChar;
    const DWORD state = key.dwControlKeyState;
    // Ctrl with a letter, not AltGr (Ctrl+Alt), which types characters on many keyboards.
    const bool ctrl = Ctrl(state) && !Alt(state);
    for (WORD n = 0; n < std::max<WORD>(key.wRepeatCount, 1); ++n) {
        switch (vk) {
            case VK_RETURN: *done = true; return;
            case VK_BACK: ctrl ? edit_.DeleteWordLeft() : edit_.Backspace(); continue;
            case VK_DELETE: edit_.Delete(); continue;
            case VK_LEFT: ctrl ? edit_.WordLeft() : edit_.Left(); continue;
            case VK_RIGHT: ctrl ? edit_.WordRight() : edit_.Right(); continue;
            case VK_HOME: edit_.Home(); continue;
            case VK_END: edit_.End(); continue;
            case VK_UP: edit_.Older(); continue;
            case VK_DOWN: edit_.Newer(); continue;
            case VK_ESCAPE: edit_.Clear(); continue;
            case VK_TAB: edit_.Complete(commands_); continue;
            default: break;
        }
        if (c == 3 || (ctrl && vk == 'C')) {
            *cancel = true;
            return;
        }
        if (ctrl && vk == 'A') {
            edit_.Home();
            continue;
        }
        if (ctrl && vk == 'E') {
            edit_.End();
            continue;
        }
        if (c >= 0xD800 && c <= 0xDBFF) {
            high_ = c;
            continue;
        }
        if (c >= 0xDC00 && c <= 0xDFFF) {
            if (high_) edit_.Insert(std::wstring{high_, c});
            high_ = 0;
            continue;
        }
        if (c >= 0x20 && c != 0x7F) edit_.Insert(std::wstring(1, c));
    }
}

bool Console::Read(std::wstring *line) {
    {
        std::lock_guard<std::mutex> hold(lock_);
        if (!open_) return false;
        reading_ = true;
        Write(Drawn());
    }
    for (;;) {
        if (pending_.empty()) {
            const HANDLE waits[] = {in_, stop_};
            if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0) {
                std::lock_guard<std::mutex> hold(lock_);
                Write(Erased());
                reading_ = false;
                return false;
            }
            INPUT_RECORD records[128];
            DWORD got = 0;
            if (!ReadConsoleInputW(in_, records, (DWORD)std::size(records), &got) || !got) {
                std::lock_guard<std::mutex> hold(lock_);
                Write(Erased());
                reading_ = false;
                return false;
            }
            pending_.assign(records, records + got);
        }
        std::lock_guard<std::mutex> hold(lock_);
        bool done = false, cancel = false;
        size_t used = 0;
        while (used < pending_.size() && !done && !cancel) {
            const INPUT_RECORD &r = pending_[used++];
            if (r.EventType == KEY_EVENT && r.Event.KeyEvent.bKeyDown) Key(r.Event.KeyEvent, &done, &cancel);
        }
        pending_.erase(pending_.begin(), pending_.begin() + (ptrdiff_t)used);
        if (cancel) {
            Write(Erased() + kPromptColour + prompt_ + kPlain + edit_.text() + L"^C\r\n");
            edit_.Clear();
            reading_ = false;
            return false;
        }
        if (done) {
            // The line stays on the screen as typed, and what comes next goes below it.
            Write(Erased() + kPromptColour + prompt_ + kPlain + edit_.text() + L"\r\n");
            *line = edit_.Take();
            reading_ = false;
            return true;
        }
        Write(Drawn());
    }
}

}  // namespace alc
