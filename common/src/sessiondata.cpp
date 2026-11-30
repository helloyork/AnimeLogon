#include "animelogon/sessiondata.h"

#include <set>

#include "animelogon/live.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"

namespace animelogon::sessiondata {
namespace {

constexpr char kHeader[] = "sessiondata=1\n";
constexpr size_t kMaxLine = 1024;
constexpr unsigned long long kMaxCount = 9999;

bool Digits(std::string_view s, unsigned long long max, unsigned long long *out) {
    if (s.empty() || s.size() > 20 || (s.size() > 1 && s[0] == '0')) return false;
    unsigned long long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        const unsigned long long d = (unsigned long long)(c - '0');
        if (d > max || v > (max - d) / 10) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}

void Text(std::string *out, const std::string &key, const std::wstring &value) {
    const std::wstring clean = data::CleanText(value);
    if (!clean.empty()) *out += key + "=" + ToUtf8(clean) + "\n";
}

std::string Body(const SessionData &d, size_t notifications) {
    std::string out;
    if (d.notifications.count >= 0)
        out += "notifications.count=" + std::to_string(std::min<long long>(d.notifications.count, (long long)kMaxCount)) + "\n";
    for (size_t i = 0; i < notifications; ++i) {
        const data::Notification &n = d.notifications.latest[i];
        const std::string k = "notification." + std::to_string(i + 1) + ".";
        Text(&out, k + "app", n.app);
        Text(&out, k + "title", n.title);
        Text(&out, k + "text", n.text);
        out += k + "at=" + std::to_string(n.at) + "\n";
    }
    const data::Calendar &c = d.calendar;
    if (c.has && !data::CleanText(c.title).empty()) {
        Text(&out, "calendar.title", c.title);
        Text(&out, "calendar.location", c.location);
        out += "calendar.start=" + std::to_string(c.start) + "\n";
        if (c.end) out += "calendar.end=" + std::to_string(c.end) + "\n";
        out += std::string("calendar.all-day=") + (c.allDay ? "1" : "0") + "\n";
    }
    if (d.focus.active >= 0) out += std::string("focus.active=") + (d.focus.active ? "1" : "0") + "\n";
    if (d.focus.dnd >= 0) out += std::string("focus.dnd=") + (d.focus.dnd ? "1" : "0") + "\n";
    return out;
}

}  // namespace

bool IsMessage(std::string_view message) { return message.substr(0, sizeof(kHeader) - 1) == kHeader; }

std::string Serialize(const SessionData &data, bool withSession) {
    const std::string head = std::string(kHeader) + (withSession ? "session=" + std::to_string(data.session) + "\n" : "");
    size_t n = std::min(data.notifications.latest.size(), data::kMaxLatest);
    std::string out = head + Body(data, n);
    while (out.size() > live::kMaxBytes && n > 0) out = head + Body(data, --n);
    return out;
}

bool Parse(std::string_view text, SessionData *out, std::wstring *why) {
    auto fail = [&](const wchar_t *what) {
        if (why) *why = what;
        return false;
    };
    if (text.size() > live::kMaxBytes) return fail(L"too long");
    if (!IsMessage(text)) return fail(L"not session data");
    SessionData d;
    std::set<std::string> seen;
    size_t i = sizeof(kHeader) - 1;
    // Each notification's parts, by its number; numbered from 1 with none missing.
    std::vector<data::Notification> notes(data::kMaxLatest);
    std::vector<bool> noted(data::kMaxLatest, false), timed(data::kMaxLatest, false);
    bool calendarStart = false;
    while (i < text.size()) {
        size_t end = text.find('\n', i);
        if (end == std::string_view::npos) return fail(L"the last line has no end");
        const std::string_view line = text.substr(i, end - i);
        i = end + 1;
        if (line.empty() || line.size() > kMaxLine) return fail(L"a line is empty or too long");
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) return fail(L"a line is not key=value");
        const std::string key(line.substr(0, eq));
        const std::string_view value = line.substr(eq + 1);
        if (!seen.insert(key).second) return fail(L"a key is repeated");
        unsigned long long n = 0;
        if (key == "session") {
            if (!Digits(value, 0xFFFFFFFEull, &n)) return fail(L"a bad session");
            d.session = (DWORD)n;
        } else if (key == "notifications.count") {
            if (!Digits(value, kMaxCount, &n)) return fail(L"a bad count");
            d.notifications.count = (int)n;
        } else if (key.compare(0, 13, "notification.") == 0) {
            const size_t dot = key.find('.', 13);
            if (dot == std::string::npos || !Digits(key.substr(13, dot - 13), data::kMaxLatest, &n) || n == 0) return fail(L"a bad notification");
            const size_t at = (size_t)n - 1;
            const std::string part = key.substr(dot + 1);
            data::Notification &note = notes[at];
            noted[at] = true;
            if (part == "app" || part == "title" || part == "text") {
                const std::wstring clean = data::CleanText(FromUtf8(value));
                if (clean.empty()) return fail(L"an empty text");
                (part == "app" ? note.app : part == "title" ? note.title : note.text) = clean;
            } else if (part == "at") {
                if (!Digits(value, ~0ull, &n)) return fail(L"a bad time");
                note.at = n;
                timed[at] = true;
            } else {
                return fail(L"an unknown key");
            }
        } else if (key == "calendar.title" || key == "calendar.location") {
            const std::wstring clean = data::CleanText(FromUtf8(value));
            if (clean.empty()) return fail(L"an empty text");
            (key == "calendar.title" ? d.calendar.title : d.calendar.location) = clean;
        } else if (key == "calendar.start" || key == "calendar.end") {
            if (!Digits(value, ~0ull, &n)) return fail(L"a bad time");
            (key == "calendar.start" ? d.calendar.start : d.calendar.end) = n;
            calendarStart = calendarStart || key == "calendar.start";
        } else if (key == "calendar.all-day" || key == "focus.active" || key == "focus.dnd") {
            if (value != "0" && value != "1") return fail(L"a flag is 0 or 1");
            if (key == "calendar.all-day") d.calendar.allDay = value == "1";
            else (key == "focus.active" ? d.focus.active : d.focus.dnd) = value == "1" ? 1 : 0;
        } else {
            return fail(L"an unknown key");
        }
    }
    // Notifications come in order from the first, each with its time.
    for (size_t k = 0; k < data::kMaxLatest; ++k) {
        if (!noted[k]) {
            for (size_t later = k + 1; later < data::kMaxLatest; ++later)
                if (noted[later]) return fail(L"a notification is missing");
            break;
        }
        if (!timed[k]) return fail(L"a notification has no time");
        d.notifications.latest.push_back(std::move(notes[k]));
    }
    if (!d.notifications.latest.empty() && d.notifications.count < 0) return fail(L"notifications without a count");
    // An event is a title and a start; the other parts only with them.
    const bool anyCalendar = !d.calendar.location.empty() || d.calendar.end || seen.count("calendar.all-day");
    if (d.calendar.title.empty() != !calendarStart || (d.calendar.title.empty() && anyCalendar)) return fail(L"an event without a title or start");
    if (d.calendar.end && d.calendar.end < d.calendar.start) return fail(L"an event that ends before it starts");
    d.calendar.has = !d.calendar.title.empty();
    *out = std::move(d);
    return true;
}

std::wstring Path(DWORD session) { return paths::DataDir() + L"\\live-session-" + std::to_wstring(session) + L".ini"; }

std::vector<std::wstring> Files() {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW found{};
    HANDLE h = FindFirstFileW((paths::DataDir() + L"\\live-session-*.ini").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.push_back(paths::DataDir() + L"\\" + found.cFileName);
    } while (FindNextFileW(h, &found));
    FindClose(h);
    return out;
}

}  // namespace animelogon::sessiondata
