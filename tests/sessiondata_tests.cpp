// The signed-in person's notifications, next calendar event and focus on their way to the lock
// screen: the agent's message and the service's file, read as strictly as live.ini; what changed
// between two snapshots; what format 2 markup reads of them, only on that person's own lock screen;
// and what the install confirmation lists.
#include <windows.h>

#include <memory>
#include <string>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/capabilities.h"
#include "animelogon/clock.h"
#include "animelogon/data.h"
#include "animelogon/live.h"
#include "animelogon/livepicture.h"
#include "animelogon/sessiondata.h"
#include "animelogon/text.h"
#include "check.h"

using namespace animelogon;

namespace {

const uint64_t kNow = 134000000000000000ull;  // some moment in 2025, as UTC FILETIME ticks
const uint64_t kMinute = 60ull * 10000000ull;

sessiondata::SessionData Full() {
    sessiondata::SessionData d;
    d.notifications.count = 7;
    d.notifications.latest = {{L"Mail", L"Agenda updated", L"See section 3", kNow - 4 * kMinute},
                              {L"\u65e5\u5386", L"\u63d0\u9192", L"", kNow - 40 * kMinute}};
    d.calendar.has = true;
    d.calendar.title = L"Weekly meeting";
    d.calendar.location = L"Room 3";
    d.calendar.start = kNow + 25 * kMinute;
    d.calendar.end = kNow + 55 * kMinute;
    d.focus.active = 0;
    d.focus.dnd = 1;
    return d;
}

std::wstring ParseError(const std::string &text, sessiondata::SessionData *out = nullptr) {
    sessiondata::SessionData d;
    std::wstring why;
    return sessiondata::Parse(text, out ? out : &d, &why) ? std::wstring() : (why.empty() ? L"?" : why);
}

std::shared_ptr<const alc::Component> Compile(const std::wstring &text) {
    auto c = std::make_shared<alc::Component>();
    std::wstring error;
    if (!alc::Parse(ToUtf8(L"<meta format=\"2\" name=\"t\"/>\n" + text), c.get(), &error)) {
        std::printf("  %ls\n", error.c_str());
        return nullptr;
    }
    return c;
}

std::wstring Words(const skin::Resolved &r) {
    std::wstring out;
    for (const skin::Panel &p : r.panels)
        for (size_t l = 0; l < p.lines.size(); ++l) {
            if (l) out += L"|";
            for (size_t t = 0; t < p.lines[l].texts.size(); ++t) out += (t ? L" " : L"") + p.lines[l].texts[t].value;
        }
    return out;
}

}  // namespace

TEST(SessionDataRoundTripsBetweenAgentServiceAndLockScreen) {
    sessiondata::SessionData d = Full();
    const std::string message = sessiondata::Serialize(d, false);
    CHECK(sessiondata::IsMessage(message) && !live::IsPictureMessage(message));
    CHECK(message.find("session=") == std::string::npos);
    sessiondata::SessionData back;
    CHECK(ParseError(message, &back).empty());
    CHECK(back.session == 0xFFFFFFFF && back.notifications.count == 7 && back.notifications.latest.size() == 2);
    CHECK(back.notifications.latest[1].app == L"\u65e5\u5386" && back.notifications.latest[1].text.empty());
    CHECK(back.calendar.has && back.calendar.location == L"Room 3" && back.calendar.end == kNow + 55 * kMinute && !back.calendar.allDay);
    CHECK(back.focus.active == 0 && back.focus.dnd == 1);
    d.session = 3;
    CHECK(ParseError(sessiondata::Serialize(d, true), &back).empty() && back.session == 3);
    // Nothing known: the header alone.
    CHECK(sessiondata::Serialize({}, false) == "sessiondata=1\n");
    CHECK(ParseError("sessiondata=1\n", &back).empty() && back.notifications.count == -1 && !back.calendar.has && back.focus.active == -1);
    // Text from other programs is cleaned on both sides.
    d.notifications.latest[0].title = L"a\u202eb\r\nc";
    CHECK(ParseError(sessiondata::Serialize(d, false), &back).empty() && back.notifications.latest[0].title == L"ab c");
    // At most five notifications, and the message never longer than a text message may be.
    d.notifications.latest.assign(9, {std::wstring(200, L'\u725b'), std::wstring(200, L'\u5976'), std::wstring(200, L'\u4e73'), kNow});
    d.calendar.title = d.calendar.location = std::wstring(200, L'\u4f1a');
    const std::string big = sessiondata::Serialize(d, true);
    CHECK(big.size() <= live::kMaxBytes);
    CHECK(ParseError(big, &back).empty() && back.notifications.latest.size() == data::kMaxLatest);
}

TEST(SessionDataIsReadAsStrictlyAsLiveIni) {
    const std::string h = "sessiondata=1\n";
    for (const char *bad : {"", "format=1\n", "sessiondata=2\n"}) CHECK(!ParseError(bad).empty());
    for (const std::string body : {"unknown=1\n", "focus.active=2\n", "focus.dnd=yes\n", "focus.active=1\nfocus.active=1\n",
                                   "notifications.count=01\n", "notifications.count=10000\n", "notifications.count=-1\n",
                                   "notifications.count=1\nnotification.1.title=x\n",                    // no time
                                   "notifications.count=1\nnotification.2.title=x\nnotification.2.at=1\n",  // a gap
                                   "notifications.count=1\nnotification.0.at=1\n", "notifications.count=1\nnotification.6.at=1\n",
                                   "notification.1.at=1\n",                                              // no count
                                   "notifications.count=1\nnotification.1.at=1\nnotification.1.icon=x\n",
                                   "notifications.count=1\nnotification.1.at=1\nnotification.1.title=\n",
                                   "calendar.title=x\n", "calendar.start=5\n", "calendar.location=x\ncalendar.start=5\n",
                                   "calendar.title=x\ncalendar.start=9\ncalendar.end=5\n", "calendar.title=x\ncalendar.start=5\ncalendar.all-day=2\n",
                                   "session=x\n", "focus.active=1", "focus.active\n", "\n"})
        if (ParseError(h + body).empty()) {
            std::printf("  taken: %s\n", body.c_str());
            CHECK(false);
        }
    CHECK(!ParseError(h + std::string(live::kMaxBytes, 'x')).empty());
    CHECK(ParseError(h + "calendar.title=x\ncalendar.start=5\ncalendar.all-day=1\n").empty());
}

TEST(SnapshotsTellSessionDataApart) {
    data::Snapshot a, b;
    CHECK(data::Differences(a, b) == 0);
    b.notifications.count = 1;
    CHECK(data::Differences(a, b) == data::kNotificationsPart);
    b = a;
    b.notifications.count = a.notifications.count = 1;
    b.notifications.latest = {{L"a", L"b", L"c", 1}};
    CHECK(data::Differences(a, b) == data::kNotificationsPart);
    b = a;
    b.calendar.has = true;
    CHECK(data::Differences(a, b) == data::kCalendarPart);
    b = a;
    b.focus.dnd = 1;
    CHECK(data::Differences(a, b) == data::kFocusPart);
}

TEST(MarkupReadsSessionDataOnlyOnItsPersonsLockScreen) {
    const auto c = Compile(L"<permissions><notifications allow=\"read\" description=\"n\"/><calendar allow=\"read\" description=\"c\"/><focus allow=\"read\" description=\"f\"/></permissions>"
                           L"<panel><line><text>{Notifications.count} {Notifications.latest[1].app} {Notifications.latest[1].title} "
                           L"{Notifications.latest[1].minutesAgo} {0 + #Notifications.latest}</text></line>"
                           L"<line><text>{Calendar.title} @ {Calendar.location} in {Calendar.minutes} {Calendar.ongoing and 'now' or 'later'} "
                           L"{Calendar.today and 'today' or Calendar.dayname} {Calendar.time}</text></line>"
                           L"<line><text>{Focus.active and 'focus' or 'free'} {Focus.doNotDisturb and 'dnd' or 'open'}</text></line></panel>");
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Reads reads = alc::ReadsOf(*c);
    CHECK(reads.notifications && reads.calendar && reads.focus && reads.sessionData() && !reads.media && !reads.picture);
    data::Snapshot s;
    const sessiondata::SessionData d = Full();
    s.notifications = d.notifications;
    s.calendar = d.calendar;
    s.focus = d.focus;
    alc::Moment m;
    m.utc = kNow;
    FILETIME ft{(DWORD)(kNow & 0xFFFFFFFFu), (DWORD)(kNow >> 32)};
    SYSTEMTIME u{};
    FileTimeToSystemTime(&ft, &u);
    SystemTimeToTzSpecificLocalTime(nullptr, &u, &m.local);
    m.format = RegionalFormat{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    m.data = &s;
    m.locked = true;
    const std::wstring words = Words(alc::Instance(c, {}).Render(m));
    // The start, 25 minutes on, in the clock's style.
    SYSTEMTIME start{};
    const uint64_t at = kNow + 25 * kMinute;
    FILETIME sf{(DWORD)(at & 0xFFFFFFFFu), (DWORD)(at >> 32)};
    FileTimeToSystemTime(&sf, &u);
    SystemTimeToTzSpecificLocalTime(nullptr, &u, &start);
    const bool sameDay = start.wDay == m.local.wDay;
    const std::wstring expected = L"7 Mail Agenda updated 4 2|Weekly meeting @ Room 3 in 25 later " +
                                  std::wstring(sameDay ? L"today" : FillText(L"{weekday}", m.format, m.style, start)) + L" " +
                                  FillText(L"{time}", m.format, m.style, start) + L"|free dnd";
    CHECK(words == expected);
    if (words != expected) std::printf("  %ls\n  %ls\n", words.c_str(), expected.c_str());
    // On the start-up screen, and while nothing is known, there is nothing.
    auto nothing = [](const std::wstring &w) {
        return w.find(L"Mail") == std::wstring::npos && w.find(L"Weekly") == std::wstring::npos && w.find(L"7") == std::wstring::npos &&
               w.find(L"free open") != std::wstring::npos;
    };
    m.locked = false;
    CHECK(nothing(Words(alc::Instance(c, {}).Render(m))));
    m.locked = true;
    data::Snapshot none;
    m.data = &none;
    CHECK(nothing(Words(alc::Instance(c, {}).Render(m))));
    // An event under way: no minutes left; an all-day one has no time.
    s.calendar.start = kNow - kMinute;
    s.calendar.allDay = true;
    m.data = &s;
    const std::wstring underway = Words(alc::Instance(c, {}).Render(m));
    CHECK(underway.find(L"in 0 now") != std::wstring::npos);
    // The sample previews show has some of each.
    const data::Snapshot sample = data::Sample(kNow);
    CHECK(sample.notifications.count > 0 && !sample.notifications.latest.empty() && sample.calendar.has && sample.calendar.start > kNow &&
          sample.focus.active == 0 && sample.focus.dnd == 0);
}

TEST(TheInstallConfirmationListsSessionData) {
    const auto c = Compile(L"<permissions><notifications allow=\"read\" description=\"n\"/><calendar allow=\"read\" description=\"c\"/><focus allow=\"read\" description=\"f\"/></permissions>" L"<panel><line><text>{Notifications.count} {Calendar.title} {Focus.active}</text></line></panel>");
    CHECK(c != nullptr);
    if (!c) return;
    std::vector<std::string> ids;
    for (const alc::Capability &cap : alc::CapabilitiesOf(*c)) ids.push_back(cap.id);
    CHECK((ids == std::vector<std::string>{"notifications", "calendar", "focus"}));
    const auto only = Compile(L"<permissions><focus allow=\"read\" description=\"f\"/></permissions><panel><line><text>{Focus.doNotDisturb}</text></line></panel>");
    ids.clear();
    for (const alc::Capability &cap : alc::CapabilitiesOf(*only)) ids.push_back(cap.id);
    CHECK((ids == std::vector<std::string>{"focus"}));
}
