// What the lock screen shows of what plays right after a component asked something of it
// (alc::MediaAction), before what plays has answered: the agent carries the action out in the
// signed-in person's session and reports back through the service, which takes a second or so.
// Until then, or until a few seconds pass, the components show what was asked for -- playing or
// paused, the new position -- so a press is seen at once.
#pragma once

#include <algorithm>
#include <string>

#include "animelogon/alc.h"
#include "animelogon/data.h"

namespace mediaexpect {

// How long what was asked for is shown without an answer.
constexpr double kSeconds = 3.0;

// What is shown was worked out from what was shown: one action after another adds up.
struct Expect {
    animelogon::data::MediaState playing = animelogon::data::MediaState::None;
    double seconds = 0.0;  // where in the track, at `asked`
    uint64_t asked = 0;    // when, as UTC FILETIME ticks; 0: nothing is expected
    // What was shown when it was asked: a report that differs from it is the answer.
    animelogon::data::Media before;
};

// Where `m` says playback is at `now`.
inline double PositionAt(const animelogon::data::Media &m, uint64_t now) {
    double p = m.position;
    if (m.state == animelogon::data::MediaState::Playing && now > m.at) p += (double)(now - m.at) / 1e7 * m.rate;
    return m.duration > 0.0 ? std::min(p, m.duration) : p;
}

// Whether two reports of what plays say the same.
inline bool Same(const animelogon::data::Media &a, const animelogon::data::Media &b) {
    return a.state == b.state && a.title == b.title && a.artist == b.artist && a.position == b.position && a.at == b.at &&
           a.duration == b.duration;
}

// What to expect after asking `a` of what is shown as `shown` (reported as `live`) at `now`. Skipping
// to another track promises nothing to show.
inline Expect After(const animelogon::alc::MediaAction &a, const animelogon::data::Media &shown,
                    const animelogon::data::Media &live, uint64_t now) {
    using What = animelogon::alc::MediaAction::What;
    using animelogon::data::MediaState;
    Expect e;
    if (shown.state == MediaState::None || a.what == What::Next || a.what == What::Previous) return e;
    e.playing = shown.state;
    e.seconds = PositionAt(shown, now);
    if (a.what == What::Toggle || a.what == What::Play || a.what == What::Pause) {
        e.playing = a.what == What::Play    ? MediaState::Playing
                    : a.what == What::Pause ? MediaState::Paused
                    : shown.state == MediaState::Playing ? MediaState::Paused
                                                         : MediaState::Playing;
    } else {
        const double to = animelogon::alc::SeekTo(a, e.seconds, shown.duration);
        if (to < 0.0) return Expect{};
        e.seconds = to;
    }
    e.asked = now;
    e.before = live;
    return e;
}

// `live`, the last report, as the components should show it at `now`.
inline animelogon::data::Media Show(const animelogon::data::Media &live, const Expect &e, uint64_t now) {
    using animelogon::data::MediaState;
    if (!e.asked || live.state == MediaState::None || !Same(live, e.before) || now < e.asked ||
        (double)(now - e.asked) / 1e7 > kSeconds)
        return live;
    // From where it was asked to be, then on: still while paused, moving while playing.
    animelogon::data::Media m = live;
    m.state = e.playing;
    m.position = e.seconds;
    m.at = e.asked;
    return m;
}

}  // namespace mediaexpect
