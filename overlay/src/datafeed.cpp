#include "datafeed.h"

#include <string>
#include <vector>

#include "animelogon/live.h"
#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/sessiondata.h"
#include "screen.h"

namespace {

using namespace animelogon;

constexpr ULONGLONG kBatteryMs = 1000, kLiveMs = 500, kKeyboardMs = 250;

// The keyboard as the password box takes it: Caps Lock, and the input language of LogonUI's window
// (the one the password is typed into), or of this thread while LogonUI has none.
data::Keyboard ReadKeyboardNow() {
    data::Keyboard k;
    k.caps = (GetKeyState(VK_CAPITAL) & 1) ? 1 : 0;
    const HWND logon = screen::LogonWindow();
    const HKL layout = GetKeyboardLayout(logon ? GetWindowThreadProcessId(logon, nullptr) : 0);
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = L"";
    if (layout && LCIDToLocaleName(MAKELCID(LOWORD((UINT_PTR)layout), SORT_DEFAULT), name, ARRAYSIZE(name), 0) > 0)
        k.language = name;
    return k;
}

}  // namespace

data::Media DataFeed::ReadMedia() {
    static std::wstring said;  // the last reason logged, so a lasting one is logged once
    auto refuse = [&](const std::wstring &why) {
        if (why != said) ALOG(L"data: nothing playing is shown -- %s", why.c_str());
        said = why;
        return data::Media{};
    };
    const std::wstring path = live::Path();
    std::wstring why;
    std::vector<uint8_t> bytes;
    if (!secure::IsTrusted(path, &why)) return refuse(L"live.ini " + why);
    if (!secure::ReadFileBytes(path, &bytes, live::kMaxBytes)) return refuse(L"live.ini could not be read");
    live::Live l;
    if (!live::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &l, &why))
        return refuse(L"live.ini " + why);
    // Only on the lock screen of the session that reported it, with somebody signed in to it.
    if (l.session != session_) return refuse(L"live.ini is another session's");
    if (!screen::ReadSession(session_).signedIn) return refuse(L"nobody is signed in to this session");
    if (said != L"shown") ALOG(L"data: what is playing comes from live.ini");
    said = L"shown";
    return l.media;
}

bool DataFeed::PollPicture(live::PictureKind kind, PictureFile &file, ULONGLONG now, data::Picture *out) {
    if (!file.wanted || !media_ || (file.at && now - file.at < kLiveMs)) return false;
    file.at = now;
    const std::wstring path = live::PicturePath(kind, session_);
    WIN32_FILE_ATTRIBUTE_DATA a{};
    const bool exists = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) != FALSE;
    if (exists == file.seen && (!exists || CompareFileTime(&a.ftLastWriteTime, &file.written) == 0)) return false;
    file.seen = exists;
    file.written = exists ? a.ftLastWriteTime : FILETIME{};
    *out = {};
    if (!exists) return true;
    auto refuse = [&](const std::wstring &why) {
        if (why != file.said) ALOG(L"data: %s is not shown -- %s", live::PictureName(kind), why.c_str());
        file.said = why;
        return true;
    };
    std::wstring why;
    std::vector<uint8_t> bytes;
    if (!secure::IsTrusted(path, &why)) return refuse(L"its file " + why);
    if (!secure::ReadFileBytes(path, &bytes, live::kMaxPictureFileBytes)) return refuse(L"its file could not be read");
    // Read again here with the service's own reader: pixels in the one layout, nothing to decode.
    data::Picture p;
    if (!live::ReadPicture(bytes.data(), bytes.size(), &p, &why)) return refuse(why);
    // Only on the lock screen of the session that sent it, with somebody signed in to it.
    if (!screen::ReadSession(session_).signedIn) return refuse(L"nobody is signed in to this session");
    if (file.said != L"shown") ALOG(L"data: %s comes from the service, %dx%d", live::PictureName(kind), p.width, p.height);
    file.said = L"shown";
    *out = std::move(p);
    return true;
}

void DataFeed::PollSessionData(ULONGLONG now, data::Snapshot *out) {
    PictureFile &file = sessionData_;
    if (!file.wanted || (file.at && now - file.at < kLiveMs)) return;
    file.at = now;
    const std::wstring path = sessiondata::Path(session_);
    WIN32_FILE_ATTRIBUTE_DATA a{};
    const bool exists = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) != FALSE;
    if (exists == file.seen && (!exists || CompareFileTime(&a.ftLastWriteTime, &file.written) == 0)) return;
    file.seen = exists;
    file.written = exists ? a.ftLastWriteTime : FILETIME{};
    out->notifications = {};
    out->calendar = {};
    out->focus = {};
    if (!exists) return;
    auto refuse = [&](const std::wstring &why) {
        if (why != file.said) ALOG(L"data: the notifications, calendar and focus are not shown -- %s", why.c_str());
        file.said = why;
    };
    std::wstring why;
    std::vector<uint8_t> bytes;
    if (!secure::IsTrusted(path, &why)) return refuse(L"their file " + why);
    if (!secure::ReadFileBytes(path, &bytes, live::kMaxBytes)) return refuse(L"their file could not be read");
    sessiondata::SessionData d;
    if (!sessiondata::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &d, &why)) return refuse(why);
    // Only on the lock screen of the session that sent them, with somebody signed in to it.
    if (d.session != session_) return refuse(L"they are another session's");
    if (!screen::ReadSession(session_).signedIn) return refuse(L"nobody is signed in to this session");
    if (file.said != L"shown")
        ALOG(L"data: the notifications, calendar and focus come from the service (%d notification(s), %s event, focus %d, do not disturb %d)",
             d.notifications.count, d.calendar.has ? L"an" : L"no", d.focus.active, d.focus.dnd);
    file.said = L"shown";
    out->notifications = std::move(d.notifications);
    out->calendar = std::move(d.calendar);
    out->focus = d.focus;
}

bool DataFeed::Poll(data::Snapshot *out) {
    const ULONGLONG now = GetTickCount64();
    data::Snapshot next = now_;
    PollPicture(live::PictureKind::Cover, cover_, now, &next.cover);
    PollPicture(live::PictureKind::User, picture_, now, &next.picture);
    PollSessionData(now, &next);
    if (first_ || now - batteryAt_ >= kBatteryMs) {
        batteryAt_ = now;
        next.battery = data::ReadBattery();
    }
    if (media_ && (first_ || now - liveAt_ >= kLiveMs)) {
        liveAt_ = now;
        WIN32_FILE_ATTRIBUTE_DATA a{};
        const bool exists = GetFileAttributesExW(live::Path().c_str(), GetFileExInfoStandard, &a) != FALSE;
        const bool changed = exists != liveSeen_ || (exists && CompareFileTime(&a.ftLastWriteTime, &liveWritten_) != 0);
        if (first_ || changed) {
            liveSeen_ = exists;
            liveWritten_ = exists ? a.ftLastWriteTime : FILETIME{};
            next.media = exists ? ReadMedia() : data::Media{};
        }
    }
    if (system_) system_->Read(&next.system);
    if (machine_) machine_->Read(&next.machine, &next.network);
    if (keyboard_ && (first_ || !keyboardAt_ || now - keyboardAt_ >= kKeyboardMs)) {
        keyboardAt_ = now;
        next.keyboard = ReadKeyboardNow();
    }
    next.wallpaper = wallpaper_;
    now_ = next;
    if (control_) {
        FILETIME utc{};
        GetSystemTimeAsFileTime(&utc);
        next.media = control_->Shown(next.media, (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime);
    }
    const bool differs = first_ || data::Differences(next, shown_) != 0;
    first_ = false;
    shown_ = next;
    if (differs) *out = shown_;
    return differs;
}
