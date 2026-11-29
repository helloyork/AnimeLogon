// The lock screen asking things of what plays: the actions, where a seek lands
// (animelogon/alc.h), and what the components show before what plays answers
// (overlay/src/mediaexpect.h).
#include "check.h"

#include "mediaexpect.h"

namespace {

using namespace animelogon;
using alc::MediaAction;
using data::MediaState;

constexpr uint64_t kSecond = 10000000ull;
constexpr uint64_t kT0 = 133000000000000000ull;  // a moment, in FILETIME ticks

MediaAction Parsed(const wchar_t *words) {
    MediaAction a;
    CHECK(alc::ParseMediaAction(words, &a));
    return a;
}

// A track 200 seconds long, at 50 seconds when reported at kT0.
data::Media Track(MediaState state) {
    data::Media m;
    m.state = state;
    m.title = L"Song";
    m.position = 50.0;
    m.duration = 200.0;
    m.at = kT0;
    return m;
}

}  // namespace

TEST(MediaActionsAreWords) {
    CHECK(Parsed(L"media.toggle").what == MediaAction::What::Toggle && Parsed(L"media.play").what == MediaAction::What::Play);
    CHECK(Parsed(L"media.pause").what == MediaAction::What::Pause && Parsed(L"media.next").what == MediaAction::What::Next);
    CHECK(Parsed(L"media.previous").what == MediaAction::What::Previous);
    const MediaAction back = Parsed(L"media.seek:-10");
    CHECK(back.what == MediaAction::What::Seek && back.amount == -10);
    CHECK(Parsed(L"media.seek:+3600").amount == 3600);
    const MediaAction to = Parsed(L"media.progress.set:0");
    CHECK(to.what == MediaAction::What::Progress && !to.relative && to.amount == 0);
    const MediaAction on = Parsed(L"media.progress.step:+5");
    CHECK(on.relative && on.amount == 5);
    for (const wchar_t *bad : {L"media.seek:10", L"media.seek:+0", L"media.seek:+3601", L"media.seek:+010", L"media.progress.set:101",
                               L"media.progress.set:+5", L"media.progress.step:5", L"media.stop", L"media", L"media.toggle "})
        CHECK(!alc::ParseMediaAction(bad, nullptr) && !alc::IsAction(bad, 1));
    CHECK(alc::IsAction(L"media.next", 1) && alc::IsBindable(L"media.progress") && !alc::IsBindable(L"media.position"));
}

TEST(MediaSeeksLandInTheTrack) {
    CHECK(alc::SeekTo(Parsed(L"media.seek:+10"), 50.0, 200.0) == 60.0);
    CHECK(alc::SeekTo(Parsed(L"media.seek:-60"), 50.0, 200.0) == 0.0);
    CHECK(alc::SeekTo(Parsed(L"media.seek:+300"), 50.0, 200.0) == 200.0);
    CHECK(alc::SeekTo(Parsed(L"media.seek:+300"), 50.0, 0.0) == 350.0);  // no known end
    CHECK(alc::SeekTo(Parsed(L"media.progress.set:25"), 50.0, 200.0) == 50.0);
    CHECK(alc::SeekTo(Parsed(L"media.progress.step:-10"), 50.0, 200.0) == 30.0);
    CHECK(alc::SeekTo(Parsed(L"media.progress.set:25"), 50.0, 0.0) < 0.0);  // a share of nothing known
    CHECK(alc::SeekTo(Parsed(L"media.toggle"), 50.0, 200.0) < 0.0);
}

TEST(MediaAskedIsShownUntilItAnswers) {
    const data::Media playing = Track(MediaState::Playing);
    // Paused at once, where it was when pressed, and still from then on.
    const mediaexpect::Expect paused = mediaexpect::After(Parsed(L"media.toggle"), playing, playing, kT0 + 2 * kSecond);
    data::Media shown = mediaexpect::Show(playing, paused, kT0 + 3 * kSecond);
    CHECK(shown.state == MediaState::Paused && mediaexpect::PositionAt(shown, kT0 + 3 * kSecond) == 52.0);
    // Toggled again before it answered: playing again, from there.
    const mediaexpect::Expect again = mediaexpect::After(Parsed(L"media.toggle"), shown, playing, kT0 + 3 * kSecond);
    shown = mediaexpect::Show(playing, again, kT0 + 4 * kSecond);
    CHECK(shown.state == MediaState::Playing && mediaexpect::PositionAt(shown, kT0 + 4 * kSecond) == 53.0);
    // A seek: the new place at once, moving on while it plays.
    const mediaexpect::Expect seek = mediaexpect::After(Parsed(L"media.progress.set:75"), playing, playing, kT0 + kSecond);
    CHECK(mediaexpect::PositionAt(mediaexpect::Show(playing, seek, kT0 + 2 * kSecond), kT0 + 2 * kSecond) == 151.0);
    // The answer, any new report, ends it; so do a few seconds without one.
    data::Media answer = playing;
    answer.position = 150.0;
    answer.at = kT0 + 2 * kSecond;
    CHECK(mediaexpect::Same(mediaexpect::Show(answer, seek, kT0 + 2 * kSecond), answer));
    CHECK(mediaexpect::Same(mediaexpect::Show(playing, seek, kT0 + 5 * kSecond), playing));
    // Nothing playing, or a skip to another track: nothing to show ahead.
    const data::Media none;
    CHECK(!mediaexpect::After(Parsed(L"media.toggle"), none, none, kT0).asked);
    CHECK(!mediaexpect::After(Parsed(L"media.next"), playing, playing, kT0).asked);
    // A share of a track of no known length moves nothing.
    data::Media stream = playing;
    stream.duration = 0.0;
    CHECK(!mediaexpect::After(Parsed(L"media.progress.set:10"), stream, stream, kT0).asked);
}
