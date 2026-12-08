// The drives the library can go on: Windows' own (in ProgramData) or another local drive (in
// <drive>:\AnimeLogon; library.h). The programs are in Program Files either way. What makes a drive
// unsuitable is decided by library::Judge from the facts gathered here.
#pragma once

#include <string>
#include <vector>

#include "animelogon/library.h"

namespace drives {

// Facts about drive `letter` as library::Judge wants them. BitLocker's state is asked of WMI,
// which answers administrators; elsewhere (the preview tool) a drive is taken as unlocking itself.
animelogon::library::DriveFacts Probe(wchar_t letter);

struct Drive {
    wchar_t letter = 0;
    std::wstring label;               // the volume's own name, may be empty
    std::wstring folder;              // its folder, <drive>:\AnimeLogon; empty for Windows' own
    unsigned long long freeBytes = 0, totalBytes = 0;
    bool system = false;
    animelogon::library::Refusal refusal = animelogon::library::Refusal::None;
    bool keptLibrary = false;         // themes an earlier install left there
};

// Every drive with a letter, Windows' own first. Network drives and the like are listed with
// their refusal, so that the person sees why they are not offered.
std::vector<Drive> List();

// The drive Windows is on, as a letter.
wchar_t SystemLetter();

}  // namespace drives
