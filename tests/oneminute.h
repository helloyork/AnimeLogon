// For tests that draw the time more than once and compare the pictures.
#pragma once

#include <windows.h>

// What shows the time reads it to the minute, so something drawn just before a minute turns and again just
// after is two pictures. Waits, if less than a quarter of this minute is left, for the next one to begin.
inline void InOneMinute() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    if (t.wSecond >= 45) Sleep((DWORD)((60 - t.wSecond) * 1000 - t.wMilliseconds + 100));
}
