#include "agentsession.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma warning(push)
#pragma warning(disable : 4265 4946 5205)
#include <winrt/Windows.ApplicationModel.Appointments.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.UI.Shell.h>
#pragma warning(pop)

#include "animelogon/log.h"

namespace app {
namespace {

using namespace animelogon;
namespace wn = winrt::Windows::UI::Notifications;
namespace wa = winrt::Windows::ApplicationModel::Appointments;

constexpr ULONGLONG kNotificationsMs = 5000, kCalendarMs = 60000, kFocusMs = 2000;

uint64_t Ticks(const winrt::Windows::Foundation::DateTime &t) {
    const FILETIME ft = winrt::clock::to_file_time(t);
    return (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
}

bool Same(const sessiondata::SessionData &a, const sessiondata::SessionData &b) {
    return sessiondata::Serialize(a, false) == sessiondata::Serialize(b, false);
}

}  // namespace

void SessionReader::Split(const std::vector<std::wstring> &texts, std::wstring *title, std::wstring *text) {
    title->clear();
    text->clear();
    for (size_t i = 0; i < texts.size(); ++i) {
        if (i == 0) {
            *title = texts[0];
        } else if (!texts[i].empty()) {
            if (!text->empty()) *text += L" ";
            *text += texts[i];
        }
    }
}

struct SessionReader::State {
    std::mutex mutex;
    bool notifications = false, calendar = false, focus = false;  // wanted
    sessiondata::SessionData read, given;
    bool fresh = true;  // `read` has not been given yet
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread worker;

    State() {
        worker = std::thread([this] { Run(); });
    }
    ~State() {
        SetEvent(stop);
        worker.join();
        CloseHandle(stop);
    }

    // Says once what kept a part from being read, and once that it is read again.
    struct Said {
        std::wstring last;
        void Say(const wchar_t *what, const std::wstring &why) {
            if (why == last) return;
            last = why;
            if (why.empty()) ALOG(L"agent: %s read again", what);
            else ALOG(L"agent: %s cannot be read -- %s", what, why.c_str());
        }
    };

    data::Notifications ReadNotifications(Said &said) {
        data::Notifications out;
        try {
            const wn::Management::UserNotificationListener listener = wn::Management::UserNotificationListener::Current();
            auto access = listener.GetAccessStatus();
            if (access == wn::Management::UserNotificationListenerAccessStatus::Unspecified) access = listener.RequestAccessAsync().get();
            if (access != wn::Management::UserNotificationListenerAccessStatus::Allowed) {
                said.Say(L"the notifications", L"Windows does not let apps read them (Settings > Privacy & security > Notifications)");
                return out;
            }
            const auto list = listener.GetNotificationsAsync(wn::NotificationKinds::Toast).get();
            std::vector<data::Notification> all;
            for (const auto &u : list) {
                data::Notification n;
                try {
                    n.app = data::CleanText(std::wstring(u.AppInfo().DisplayInfo().DisplayName()));
                } catch (const winrt::hresult_error &) {
                }
                n.at = Ticks(u.CreationTime());
                try {
                    const auto binding = u.Notification().Visual().GetBinding(wn::KnownNotificationBindings::ToastGeneric());
                    if (binding) {
                        std::vector<std::wstring> texts;
                        for (const auto &t : binding.GetTextElements()) texts.emplace_back(t.Text());
                        std::wstring title, text;
                        Split(texts, &title, &text);
                        n.title = data::CleanText(title);
                        n.text = data::CleanText(text);
                    }
                } catch (const winrt::hresult_error &) {
                }
                all.push_back(std::move(n));
            }
            std::stable_sort(all.begin(), all.end(), [](const data::Notification &a, const data::Notification &b) { return a.at > b.at; });
            out.count = (int)std::min<size_t>(all.size(), 9999);
            if (all.size() > data::kMaxLatest) all.resize(data::kMaxLatest);
            out.latest = std::move(all);
            said.Say(L"the notifications", L"");
        } catch (const winrt::hresult_error &e) {
            said.Say(L"the notifications", std::wstring(e.message()));
            out = {};
        }
        return out;
    }

    data::Calendar ReadCalendar(Said &said, wa::AppointmentStore &store) {
        data::Calendar out;
        try {
            if (!store) store = wa::AppointmentManager::RequestStoreAsync(wa::AppointmentStoreAccessType::AllCalendarsReadOnly).get();
            if (!store) {
                said.Say(L"the calendar", L"Windows gives no calendar store (Settings > Privacy & security > Calendar)");
                return out;
            }
            wa::FindAppointmentsOptions options;
            for (const winrt::hstring &p : {wa::AppointmentProperties::Subject(), wa::AppointmentProperties::Location(),
                                            wa::AppointmentProperties::StartTime(), wa::AppointmentProperties::Duration(),
                                            wa::AppointmentProperties::AllDay(), wa::AppointmentProperties::IsCanceledMeeting()})
                options.FetchProperties().Append(p);
            options.MaxCount(200);
            // From a day back, for an event that started earlier and has not ended, to a week ahead.
            const auto now = winrt::clock::now();
            const auto list = store.FindAppointmentsAsync(now - std::chrono::hours(24), std::chrono::hours(24 * 8), options).get();
            const uint64_t nowTicks = Ticks(now);
            for (const auto &a : list) {
                if (a.IsCanceledMeeting()) continue;
                const uint64_t start = Ticks(a.StartTime());
                const uint64_t end = start + (uint64_t)std::max<int64_t>(0, a.Duration().count());
                if (end <= nowTicks) continue;
                const std::wstring title = data::CleanText(std::wstring(a.Subject()));
                if (title.empty()) continue;
                if (out.has && start >= out.start) continue;
                out.has = true;
                out.title = title;
                out.location = data::CleanText(std::wstring(a.Location()));
                out.start = start;
                out.end = end > start ? end : 0;
                out.allDay = a.AllDay();
            }
            said.Say(L"the calendar", L"");
        } catch (const winrt::hresult_error &e) {
            said.Say(L"the calendar", std::wstring(e.message()));
            store = nullptr;
            out = {};
        }
        return out;
    }

    data::Focus ReadFocus(Said &said) {
        data::Focus out;
        try {
            if (winrt::Windows::UI::Shell::FocusSessionManager::IsSupported())
                out.active = winrt::Windows::UI::Shell::FocusSessionManager::GetDefault().IsFocusActive() ? 1 : 0;
        } catch (const winrt::hresult_error &e) {
            said.Say(L"focus", std::wstring(e.message()));
        }
        try {
            out.dnd = wn::ToastNotificationManager::GetDefault().NotificationMode() != wn::ToastNotificationMode::Unrestricted ? 1 : 0;
        } catch (const winrt::hresult_error &e) {
            said.Say(L"Do not disturb", std::wstring(e.message()));
        }
        return out;
    }

    void Run() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        wa::AppointmentStore store{nullptr};
        Said saidNotifications, saidCalendar, saidFocus;
        ULONGLONG notificationsAt = 0, calendarAt = 0, focusAt = 0;
        sessiondata::SessionData current;
        while (WaitForSingleObject(stop, 1000) == WAIT_TIMEOUT) {
            bool wantNotifications, wantCalendar, wantFocus;
            {
                std::lock_guard<std::mutex> hold(mutex);
                wantNotifications = notifications;
                wantCalendar = calendar;
                wantFocus = focus;
            }
            const ULONGLONG now = GetTickCount64();
            if (!wantNotifications) {
                current.notifications = {};
                notificationsAt = 0;
            } else if (!notificationsAt || now - notificationsAt >= kNotificationsMs) {
                notificationsAt = now;
                current.notifications = ReadNotifications(saidNotifications);
            }
            if (!wantCalendar) {
                current.calendar = {};
                calendarAt = 0;
                store = nullptr;
            } else if (!calendarAt || now - calendarAt >= kCalendarMs) {
                calendarAt = now;
                current.calendar = ReadCalendar(saidCalendar, store);
            }
            if (!wantFocus) {
                current.focus = {};
                focusAt = 0;
            } else if (!focusAt || now - focusAt >= kFocusMs) {
                focusAt = now;
                current.focus = ReadFocus(saidFocus);
            }
            std::lock_guard<std::mutex> hold(mutex);
            read = current;
        }
        store = nullptr;
        winrt::uninit_apartment();
    }
};

SessionReader::SessionReader() : s_(std::make_unique<State>()) {}
SessionReader::~SessionReader() = default;

void SessionReader::Want(bool notifications, bool calendar, bool focus) {
    std::lock_guard<std::mutex> hold(s_->mutex);
    s_->notifications = notifications;
    s_->calendar = calendar;
    s_->focus = focus;
}

bool SessionReader::Take(sessiondata::SessionData *out) {
    std::lock_guard<std::mutex> hold(s_->mutex);
    if (!s_->fresh && Same(s_->read, s_->given)) return false;
    s_->fresh = false;
    s_->given = s_->read;
    *out = s_->read;
    return true;
}

}  // namespace app
