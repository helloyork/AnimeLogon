// The data the components show besides the clock, as the logon screen may see it: the
// battery, read here, what is playing, from live.ini (animelogon/live.h) -- the service's
// copy of what the signed-in person's own session reported -- and the volume and brightness,
// from SystemControl when a component reads or sets them -- how busy the machine is and its
// network, from MachineFeed when a component reads them -- the keyboard, read here when a
// component reads it -- the wallpaper as components have changed it, from the screen itself -- and the
// cover of what plays and the person's account picture, from the service's copies of what their own
// session sent (animelogon/livepicture.h), when a component reads them -- and their notifications,
// calendar and focus likewise (animelogon/sessiondata.h).
#pragma once

#include <windows.h>

#include <string>

#include "animelogon/data.h"
#include "animelogon/livepicture.h"
#include "machinefeed.h"
#include "mediacontrol.h"
#include "systemcontrol.h"

class DataFeed {
public:
    // `session` is this overlay's. `media` is the settings' switch: off, nothing playing is shown.
    DataFeed(DWORD session, bool media) : session_(session), media_(media) {}

    // Reads what is due -- the battery each second, live.ini when it changed -- and returns true
    // when the snapshot differs from the last one returned.
    bool Poll(animelogon::data::Snapshot *out);
    // Where the volume and brightness come from; null (the default) leaves them unknown.
    void SetSystem(SystemControl *system) { system_ = system; }
    // Where the machine's readings and its network come from; null (the default) leaves them unknown.
    void SetMachine(MachineFeed *machine) { machine_ = machine; }
    // Reads the keyboard (Caps Lock, the input language) from now on.
    void ReadKeyboard() { keyboard_ = true; }
    // Reads the pictures from the signed-in person's session from now on, as the service kept them
    // (animelogon/livepicture.h): the cover of what plays, their account picture.
    void ReadPictures(bool cover, bool picture) {
        cover_.wanted = cover_.wanted || cover;
        picture_.wanted = picture_.wanted || picture;
    }
    // Reads the notifications, calendar and focus from the signed-in person's session from now on, as
    // the service kept them (animelogon/sessiondata.h).
    void ReadSessionData() { sessionData_.wanted = true; }
    // What was asked of what plays, shown until it answers (MediaControl::Shown); null: nothing.
    void SetMediaControl(MediaControl *control) { control_ = control; }
    // The wallpaper as it is now (data::Wallpaper), for the next Poll.
    void SetWallpaper(const animelogon::data::Wallpaper &wallpaper) { wallpaper_ = wallpaper; }

private:
    animelogon::data::Media ReadMedia();
    // A picture's file, looked at as live.ini is: read again when it comes, goes or is written.
    struct PictureFile {
        bool wanted = false, seen = false;
        FILETIME written{};
        ULONGLONG at = 0;
        std::wstring said;  // the last reason logged, so a lasting one is logged once
    };
    // Reads the picture of `kind` again if its file changed; true when it did.
    bool PollPicture(animelogon::live::PictureKind kind, PictureFile &file, ULONGLONG now, animelogon::data::Picture *out);
    // Reads the notifications, calendar and focus again if their file changed.
    void PollSessionData(ULONGLONG now, animelogon::data::Snapshot *out);

    DWORD session_;
    PictureFile cover_, picture_, sessionData_;
    bool media_;
    SystemControl *system_ = nullptr;
    MachineFeed *machine_ = nullptr;
    MediaControl *control_ = nullptr;
    bool keyboard_ = false;
    ULONGLONG keyboardAt_ = 0;
    animelogon::data::Wallpaper wallpaper_;
    ULONGLONG batteryAt_ = 0, liveAt_ = 0;
    FILETIME liveWritten_{};
    bool liveSeen_ = false;
    bool first_ = true;
    animelogon::data::Snapshot now_;    // as read
    animelogon::data::Snapshot shown_;  // as last returned
};
