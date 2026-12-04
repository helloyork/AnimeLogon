// The clock's regional format: the signed-in person's, as the taskbar clock uses it. SYSTEM's
// own "user default" is the one set at Windows setup, so the format is read from the console
// user's hive and remembered for the boot screen.
#pragma once

#include <string>

#include "animelogon/clock.h"

namespace clocktext {

// The SID of the person signed in at the console, as their hive is named under HKU; false when
// nobody is. Also what the graphics card is chosen by (lockgpu.h).
bool ConsoleUserSid(std::wstring *out);

// The console user's regional format, else the remembered one, else the system's.
animelogon::RegionalFormat UserFormat();

// The language whose forms the screen's Han characters take where its own language writes none
// (animelogon/hanforms.h): the first Chinese, Japanese or Korean language in the console user's
// language list; with nobody signed in, the first in the list the welcome screen was given
// (HKU\.DEFAULT), else among the machine's preferred UI languages; else Simplified Chinese.
std::wstring HanLanguage();

}  // namespace clocktext
