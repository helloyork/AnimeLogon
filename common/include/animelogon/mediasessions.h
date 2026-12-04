// Which of the media sessions Windows' media controls know of is what plays, for the lock screen's
// media.* (the agent, app/src/agent.cpp) and the settings app's lock-screen preview, and what is shown
// while the one playing changes tracks.
//
// Windows names one session "current", the one it guesses a person most wants to control. That guess
// is often a session that does not play: a browser tab paused an hour ago while a music app plays, or
// a player that has stopped. So the one shown is picked by what each session says it is doing
// (Choose), and kept while another plays too, so that two playing at once do not take turns.
//
// Between two tracks most apps say for a moment that they are changing, or give no title, before the
// next one is known; read as "nothing plays", what is shown would vanish and come back with every
// track. The last track is held over such a gap (Hold).
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "animelogon/data.h"

namespace animelogon::mediasessions {

// What a session says, as far as choosing goes.
struct Seen {
    std::wstring app;                                // its app's AppUserModelID
    data::MediaState state = data::MediaState::None; // None: stopped, closed, opened or changing
    bool current = false;                            // the one Windows calls current
};

// The session to show and to steer, as an index into `seen`, or -1 for none. Of the sessions playing:
// Windows' current one, else the one shown last (`last`, its app's id), else the first. With none
// playing, the same order among the paused ones.
inline int Choose(const std::vector<Seen> &seen, const std::wstring &last) {
    for (data::MediaState state : {data::MediaState::Playing, data::MediaState::Paused}) {
        int first = -1, lastOne = -1;
        for (size_t i = 0; i < seen.size(); ++i) {
            if (seen[i].state != state) continue;
            if (seen[i].current) return (int)i;
            if (lastOne < 0 && !last.empty() && seen[i].app == last) lastOne = (int)i;
            if (first < 0) first = (int)i;
        }
        if (lastOne >= 0) return lastOne;
        if (first >= 0) return first;
    }
    return -1;
}

// What is shown of what plays: what is read, except that once something has been shown, a moment in
// which nothing is read -- kHoldMs at most -- shows it still. After that, nothing.
class Hold {
public:
    static constexpr ULONGLONG kHoldMs = 3000;

    // What to show at `now` (milliseconds) of what was just `read`; `held` (optional) says whether it
    // is the last track held over a gap.
    data::Media Next(const data::Media &read, ULONGLONG now, bool *held = nullptr) {
        if (held) *held = false;
        if (read.state != data::MediaState::None) {
            last_ = read;
            lostAt_ = 0;
            return read;
        }
        if (last_.state == data::MediaState::None) return read;
        if (!lostAt_) lostAt_ = now;
        if (now - lostAt_ < kHoldMs) {
            if (held) *held = true;
            return last_;
        }
        last_ = {};
        return read;
    }

private:
    data::Media last_;
    ULONGLONG lostAt_ = 0;  // when nothing was first read after something was, 0 while something is
};

}  // namespace animelogon::mediasessions
