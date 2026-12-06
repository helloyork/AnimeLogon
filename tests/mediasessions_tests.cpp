// Which media session is what plays (animelogon/mediasessions.h): the one playing rather than the one
// Windows calls current, kept while another plays too, and the last track held between two tracks.
#include "check.h"

#include <string>
#include <vector>

#include "animelogon/mediasessions.h"

namespace {

using namespace animelogon;
using data::MediaState;
using mediasessions::Choose;
using mediasessions::Hold;
using mediasessions::Seen;

Seen S(const wchar_t *app, MediaState state, bool current = false) { return Seen{app, state, current}; }

data::Media Track(const wchar_t *title, MediaState state = MediaState::Playing) {
    data::Media m;
    m.state = state;
    m.title = title;
    return m;
}

}  // namespace

// A music app playing while Windows calls a browser tab paused long ago current: the music app is
// what plays. Windows' current one wins only among those doing the same.
TEST(MediaIsWhatPlaysNotWhatWindowsCallsCurrent) {
    CHECK(Choose({S(L"msedge", MediaState::Paused, true), S(L"Spotify.exe", MediaState::Playing)}, L"") == 1);
    CHECK(Choose({S(L"msedge", MediaState::None, true), S(L"Spotify.exe", MediaState::Paused)}, L"") == 1);
    CHECK(Choose({S(L"msedge", MediaState::Playing), S(L"Spotify.exe", MediaState::Playing, true)}, L"") == 1);
    CHECK(Choose({S(L"msedge", MediaState::Paused), S(L"Spotify.exe", MediaState::Paused, true)}, L"") == 1);
    // Nothing playing or paused: none of them.
    CHECK(Choose({S(L"msedge", MediaState::None, true)}, L"") == -1);
    CHECK(Choose({}, L"Spotify.exe") == -1);
}

// Two playing at once, neither current: the one shown stays shown instead of the two taking turns;
// a new one is the first in Windows' list.
TEST(MediaKeepsTheSessionShownWhileAnotherPlaysToo) {
    const std::vector<Seen> both = {S(L"QQMusic.exe", MediaState::Playing), S(L"Spotify.exe", MediaState::Playing)};
    CHECK(Choose(both, L"Spotify.exe") == 1);
    CHECK(Choose(both, L"QQMusic.exe") == 0);
    CHECK(Choose(both, L"") == 0);
    // The one shown last, paused now, gives way to one that plays.
    CHECK(Choose({S(L"QQMusic.exe", MediaState::Playing), S(L"Spotify.exe", MediaState::Paused)}, L"Spotify.exe") == 0);
}

// Between two tracks the app says for a moment that nothing plays: the last track is shown on through
// that gap, and the next one replaces it as soon as it is read. Nothing read for longer than the hold
// is nothing.
TEST(MediaHoldsTheLastTrackBetweenTwoTracks) {
    Hold hold;
    bool held = true;
    CHECK(hold.Next(data::Media{}, 1000, &held).state == MediaState::None && !held);
    CHECK(hold.Next(Track(L"A"), 2000, &held).title == L"A" && !held);
    CHECK(hold.Next(data::Media{}, 3000, &held).title == L"A" && held);
    CHECK(hold.Next(data::Media{}, 3000 + Hold::kHoldMs - 1, &held).title == L"A" && held);
    CHECK(hold.Next(Track(L"B"), 3000 + Hold::kHoldMs - 1, &held).title == L"B" && !held);
    // Paused tracks are held the same way.
    CHECK(hold.Next(Track(L"B", MediaState::Paused), 10000).state == MediaState::Paused);
    CHECK(hold.Next(data::Media{}, 11000, &held).state == MediaState::Paused && held);
    // A gap that goes on: nothing, and nothing held from then on.
    CHECK(hold.Next(data::Media{}, 11000 + Hold::kHoldMs, &held).state == MediaState::None && !held);
    CHECK(hold.Next(data::Media{}, 11000 + Hold::kHoldMs + 100, &held).state == MediaState::None && !held);
    // A new gap starts its own hold.
    CHECK(hold.Next(Track(L"C"), 20000).title == L"C");
    CHECK(hold.Next(data::Media{}, 25000, &held).title == L"C" && held);
}
