// When the wallpaper's sound track gives way to other programs' sound (video_audio_yield), and how a
// program that only repeats AnimeLogon's own sound is told from one making sound of its own.
//
// The logon screen (overlay/src/audio.cpp) and the settings app's previews (app/src/previewyield.h)
// look at the output device's audio sessions five times a second. Another program's session peaking
// above silence mutes the track at once; the track comes back once every such session has been quiet
// for kQuietMs, longer than the pause between two songs.
//
// A program that listens to the output -- a WASAPI loopback: a spectrum visualiser, a screen
// recorder, a desktop widget -- has a session on the device as well, and its meter reads what the
// device plays, our sound among it. Taken for a program making sound, it mutes the track, falls
// silent with it, lets it back kQuietMs later and mutes it again as soon as it is heard: the track
// comes and goes every four seconds for as long as the program listens.
//
// Our sound is the track, and whatever a plugin's engine plays itself (Session::ours): its music,
// which gives way as the track does, and its characters' voice, which does not and so goes on over
// the mute. The track's comings and goings are known here; the engine's are read off its own meter.
//
// A listener is known by both of its edges following our sound's own: heard as our sound ended, it
// fell quiet within kFellMs of that, stayed quiet for as long as our sound did -- kSilenceMs at
// least, so that the pauses within speech say nothing -- and was heard again within kEchoMs of our
// sound coming back. One edge alone is not enough -- a song that ends, or a chime, just as the track
// gives way to it, also falls quiet then. Both edges can still meet by chance once -- a chat
// program's chime that stops just after the track gave way to it and chimes again just after the
// track came back -- so a session has to follow our sound through kEchoRuns silences in a row: a
// listener costs one mute more before it is left out, and a program that happened to match once is
// not ignored for good (its calls and messages would never mute the track again). Once found, the
// session never counts again for as long as it exists, on later screens too (Restart).
//
// AnimeLogon's own programs (the settings app's previews listen to the output) never count.
#pragma once

#include <windows.h>

#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace soundyield {

// What a look at the device found of one audio session.
struct Session {
    std::wstring id;       // its instance identifier: unique to one session of one process
    DWORD pid = 0;         // its process, for the log; 0 when it spans several
    bool audible = false;  // active and peaking above silence
    bool own = false;      // one of AnimeLogon's own programs
    bool ours = false;     // ... and one that plays sound here, never only listens: a plugin's engine
};

class Rule {
public:
    // How long the others must have been quiet before the track comes back.
    static constexpr ULONGLONG kQuietMs = 3000;
    // A session that only repeats our sound falls quiet this long at most after it ended or was
    // muted: the 0.5 s fade, the output's latency and a look every 200 ms come to 0.6-0.9 s.
    static constexpr ULONGLONG kFellMs = 1500;
    // ... and is heard again this long at most after it came back (0.1-0.3 s seen).
    static constexpr ULONGLONG kEchoMs = 1000;
    // How long our sound must have been silent for its ends to say anything: longer than the pauses
    // within and between a character's lines, shorter than any mute, which lasts kQuietMs and more.
    static constexpr ULONGLONG kSilenceMs = 2000;
    // How long before our sound ended a session may have been heard last and still have been heard
    // with it: a look can fall into a pause.
    static constexpr ULONGLONG kWithMs = 1000;
    // How many silences in a row a session must follow our sound through to be taken for a listener.
    static constexpr int kEchoRuns = 2;

    // What one step changed, for the log.
    struct Step {
        bool changed = false;              // yielding() changed
        DWORD pid = 0;                     // when it began to yield: the program heard
        std::vector<Session> echoes;       // sessions found just now to repeat our sound
        std::vector<Session> ownHeard;     // AnimeLogon's own programs, heard for the first time
    };

    // One step at `now` (milliseconds), every frame. `look` is what the latest look at the device
    // found -- every session on it apart from the overlay's own and Windows' system sounds -- or
    // null when there has been no new look since the last step. `sounding` is whether the track is
    // playing now (not paused with the screen, not fading out), muted or not.
    Step Advance(ULONGLONG now, const std::vector<Session> *look, bool sounding) {
        Step out;
        if (look) See(now, *look, sounding, &out);
        if (!looked_) return out;
        const bool yield = loud_ || (heardAt_ && now - heardAt_ < kQuietMs);
        if (yield == yielding_) return out;
        yielding_ = yield;
        out.changed = true;
        if (yield) out.pid = loudPid_;
        return out;
    }

    // The output is closed, and may be opened again for a later screen: the rule starts afresh but for
    // what it has learnt of each session, which holds for as long as the session exists. A listener
    // running all day is found once, not at every lock.
    void Restart() {
        std::map<std::wstring, State> known;
        for (const auto &[id, s] : sessions_) {
            if (!s.echo && !s.runs) continue;
            State &k = known[id];
            k.echo = s.echo;
            k.runs = s.runs;
        }
        *this = Rule{};
        sessions_ = std::move(known);
    }

    bool yielding() const { return yielding_; }
    bool looked() const { return looked_; }

private:
    struct State {
        bool own = false;
        bool ownReported = false;
        bool echo = false;       // found to repeat our sound: never counts again
        ULONGLONG heardAt = 0;   // the latest look that heard it, 0 for none
        bool follows = false;    // heard as our sound ended, and since then only as a listener would be
        bool fell = false;       // ... and it has fallen quiet
        bool ahead = false;      // heard in the latest look though our sound was not yet
        int runs = 0;            // silences in a row it has followed our sound through
    };

    void See(ULONGLONG now, const std::vector<Session> &look, bool sounding, Step *out) {
        looked_ = true;
        // A session that is gone is forgotten; a new one, even of the same program, starts afresh.
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            bool present = false;
            for (const Session &s : look) present = present || s.id == it->first;
            it = present ? std::next(it) : sessions_.erase(it);
        }
        // Our sound, and the edges of it that a listener's are held against.
        bool ours = sounding && !yielding_;
        for (const Session &s : look) ours = ours || (s.ours && s.audible);
        const bool ended = ours_ && !ours, began = !ours_ && ours;
        if (ended) endedAt_ = now;
        if (began) {
            beganAt_ = now;
            silence_ = endedAt_ && now - endedAt_ >= kSilenceMs;
        }
        ours_ = ours;

        loud_ = false;
        loudPid_ = 0;
        for (const Session &seen : look) {
            State &s = sessions_[seen.id];
            s.own = seen.own;
            if (s.own) {
                if (seen.audible && !s.ownReported) {
                    s.ownReported = true;
                    out->ownHeard.push_back(seen);
                }
                continue;
            }
            if (s.echo) continue;
            if (ended) {
                s.follows = seen.audible || (s.heardAt && now - s.heardAt <= kWithMs);
                s.fell = s.ahead = false;
            }
            if (seen.audible) s.heardAt = now;
            if (Follow(now, seen.audible, s)) {
                s.echo = true;
                out->echoes.push_back(seen);
                continue;
            }
            if (seen.audible && !loud_) {
                loud_ = true;
                loudPid_ = seen.pid;
            }
        }
        if (loud_) heardAt_ = now;
    }

    // One look at a session that counts, against our sound: true once it has followed our sound through
    // enough silences to be a listener.
    bool Follow(ULONGLONG now, bool audible, State &s) {
        const auto own = [&s] {  // it makes sound of its own: any run it was on is over
            s.follows = s.fell = s.ahead = false;
            s.runs = 0;
        };
        if (!ours_) {
            if (!audible) {
                // Heard alone in the look before, and our sound did not come after it.
                if (s.ahead) own();
                else s.fell = s.follows;
            } else if (now - endedAt_ <= kFellMs) {
                s.fell = false;  // still the tail of our sound
            } else if (s.follows && s.fell && !s.ahead) {
                // Past the tail: a sound of its own, unless ours is heard by the next look -- the two
                // meters are not read at the same instant.
                s.ahead = true;
            } else {
                own();
            }
            return false;
        }
        if (!s.follows) return false;
        // Our sound is back. After a silence too short to tell, the next one is waited for.
        if (!silence_) {
            s.follows = s.fell = s.ahead = false;
            return false;
        }
        if (!s.fell || now - beganAt_ > kEchoMs) {
            own();
            return false;
        }
        if (!audible && !s.ahead) return false;  // not heard yet, and still in time
        s.follows = s.fell = s.ahead = false;
        return ++s.runs >= kEchoRuns;
    }

    std::map<std::wstring, State> sessions_;
    bool looked_ = false;
    bool loud_ = false;   // a session that counts was heard in the latest look
    DWORD loudPid_ = 0;
    ULONGLONG heardAt_ = 0;
    bool yielding_ = false;
    bool ours_ = false;                     // our sound was heard in the latest look
    ULONGLONG endedAt_ = 0, beganAt_ = 0;   // when it last ended and began
    bool silence_ = false;                  // the silence it last began after was long enough to tell
};

}  // namespace soundyield
