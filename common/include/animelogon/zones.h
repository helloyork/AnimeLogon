// Time zones, as Windows knows them: the time somewhere else at a moment, daylight saving included,
// for a format 2 component's Time.at(zone) and Time.offset (in its markup and in both its scripts).
//
// A zone is named by its Windows id ("Tokyo Standard Time", the registry's key under Time Zones,
// in any case) or by its IANA name ("Asia/Tokyo"), which Windows' own ICU (icu.dll) turns into a
// Windows id. Everything is worked out with Windows' time zone data
// (EnumDynamicTimeZoneInformation, SystemTimeToTzSpecificLocalTimeEx), so a zone's rules are the
// ones Windows Update keeps current, for the year in question.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "animelogon/clock.h"
#include "animelogon/expr.h"

namespace animelogon::zones {

// Windows' id of `zone`, a Windows id in any case or an IANA name; empty for a zone Windows does
// not know.
std::wstring WindowsId(std::wstring_view zone);

// The time in `zone` at the moment `utc` (FILETIME ticks), and the zone's offset from UTC then, in
// minutes (east of Greenwich positive); false for a zone Windows does not know.
bool TimeIn(std::wstring_view zone, uint64_t utc, SYSTEMTIME *local, int *offset);

// This computer's offset from UTC at the moment `utc`, in minutes, as its time zone has it then.
int LocalOffset(uint64_t utc);

// The minutes between `local`, a time on this computer's clock, and the moment `utc`: its offset
// from UTC, as the two say it, to the nearest minute.
int OffsetOf(const SYSTEMTIME &local, uint64_t utc);

// The moment a time on this computer's clock is: `utc` when that is the same minute (as it is on
// a lock screen, where both are read from the system clock), else `local` as this computer's time
// zone turns it into UTC (a preview drawn at a time of its own choosing).
uint64_t MomentOf(const SYSTEMTIME &local, uint64_t utc);

// Time.at(zone) as a component reads it: the time in `zone` at the moment `utc`, a table
//   hour, minute, second   numbers
//   text, ampm, dayname    words, as Time's own are written: in `format` (the clock's, already in
//                          the lock screen's language, FormatFor) and as `style` says (FillText)
//   offset                 the zone's offset from UTC then, in minutes
//   day                    its date against `local`'s (this computer's): -1 a day behind, 0 the same
//                          day, 1 a day ahead (2 apart only between the farthest zones)
// nil for anything but the name of a zone Windows knows.
expr::Value At(const expr::Value &zone, uint64_t utc, const SYSTEMTIME &local, const RegionalFormat &format,
               const ClockStyle &style);

// The clock's format and style as one table, for a sandboxed script that writes times as the clock
// does (Time.at's words), and read back; what the table lacks is the default.
expr::Value ClockValue(const RegionalFormat &format, const ClockStyle &style);
void ClockFrom(const expr::Value &value, RegionalFormat *format, ClockStyle *style);

}  // namespace animelogon::zones
