// The lock screen asking things of what plays: the actions, where a seek lands
// (animelogon/alc.h), what the components show before what plays answers
// (overlay/src/mediaexpect.h), and whether the service took an action sent to it
// (overlay/src/mediacontrol.h).
#include "check.h"

#include <string>

#include "mediacontrol.h"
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
                               L"media.progress.set:+5", L"media.progress.step:5", L"Media.stop", L"media", L"media.toggle "})
        CHECK(!alc::ParseMediaAction(bad, nullptr) && !alc::IsAction(bad, 1));
    CHECK(alc::IsAction(L"media.next", 1) && alc::IsBindable(L"Media.progress") && !alc::IsBindable(L"Media.position"));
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

// Play/pause pressed again and again faster than what plays answers: each press goes as what it
// meant of what is shown -- a pause, then a play, then a pause -- and what is shown stays the last
// press's while the reports of the earlier ones come in, until one says it, or a few seconds pass.
// The agent then carries out only the last of the plays and pauses still waiting.
TEST(MediaPressedQuicklyEndsWhereTheLastPressLeftIt) {
    const data::Media playing = Track(MediaState::Playing);
    MediaAction meant = mediaexpect::Intent(Parsed(L"media.toggle"), playing);
    CHECK(meant.what == MediaAction::What::Pause && std::wstring(mediaexpect::Words(meant)) == L"media.pause");
    const mediaexpect::Expect first = mediaexpect::After(meant, playing, playing, kT0 + kSecond);
    data::Media shown = mediaexpect::Show(playing, first, kT0 + kSecond);
    CHECK(shown.state == MediaState::Paused);
    // Pressed again before the app answered: a play.
    meant = mediaexpect::Intent(Parsed(L"media.toggle"), shown);
    CHECK(meant.what == MediaAction::What::Play && std::wstring(mediaexpect::Words(meant)) == L"media.play");
    const mediaexpect::Expect second = mediaexpect::After(meant, shown, playing, kT0 + kSecond + kSecond / 5);
    // The first press's answer comes in, paused: still shown playing, as the last press asked.
    data::Media paused = playing;
    paused.state = MediaState::Paused;
    paused.position = 51.0;
    paused.at = kT0 + kSecond + kSecond / 2;
    CHECK(mediaexpect::Show(paused, second, kT0 + kSecond + kSecond / 2).state == MediaState::Playing);
    // The second's answer, playing: shown as reported.
    data::Media again = playing;
    again.position = 51.0;
    again.at = kT0 + 2 * kSecond;
    CHECK(mediaexpect::Same(mediaexpect::Show(again, second, kT0 + 2 * kSecond), again));
    // A press the app never answers: the report again after a few seconds.
    CHECK(mediaexpect::Same(mediaexpect::Show(paused, second, kT0 + 6 * kSecond), paused));
    // Another track ends it at once.
    data::Media other = paused;
    other.title = L"Another";
    CHECK(mediaexpect::Same(mediaexpect::Show(other, second, kT0 + 2 * kSecond), other));
    // A toggle of nothing known stays a toggle.
    CHECK(mediaexpect::Intent(Parsed(L"media.toggle"), data::Media{}).what == MediaAction::What::Toggle);
    CHECK(mediaexpect::Words(Parsed(L"media.next")) == nullptr);

    // Waiting together: pause, play, next, pause, toggle, toggle -- the two plays and pauses before the
    // last are moot; skips and toggles are all carried out.
    std::vector<MediaAction> asked;
    for (const wchar_t *w : {L"media.pause", L"media.play", L"media.next", L"media.pause", L"media.toggle", L"media.toggle"})
        asked.push_back(Parsed(w));
    CHECK(alc::MediaActionsToCarry(asked) == (std::vector<size_t>{2, 3, 4, 5}));
    CHECK(alc::MediaActionsToCarry({Parsed(L"media.play")}) == std::vector<size_t>{0});
    CHECK(alc::MediaActionsToCarry({}).empty());
}

// The service lets go of its pipe as soon as it has read an action. When that comes before the lock
// screen's flush, the flush finds the pipe no longer connected: the action was taken all the same,
// and is not logged as lost.
TEST(MediaActionsTheServiceReadAreTaken) {
    const std::wstring name = L"\\\\.\\pipe\\AnimeLogon.Tests.Control." + std::to_wstring(GetCurrentProcessId());
    const char action[] = "media.play";
    const DWORD size = sizeof(action) - 1;
    char buffer[64];
    DWORD done = 0;
    for (const bool letGo : {true, false}) {
        HANDLE service = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_INBOUND, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, 1, 0,
                                          256, 0, nullptr);
        CHECK(service != INVALID_HANDLE_VALUE);
        HANDLE lock = CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(lock != INVALID_HANDLE_VALUE);
        CHECK(ConnectNamedPipe(service, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED);
        CHECK(WriteFile(lock, action, size, &done, nullptr) && done == size);
        CHECK(ReadFile(service, buffer, sizeof(buffer), &done, nullptr) && done == size);
        if (letGo) CHECK(DisconnectNamedPipe(service));
        CHECK(MediaControl::Taken(lock) == ERROR_SUCCESS);
        CloseHandle(lock);
        CloseHandle(service);
    }
    // Anything else is a failure, with its reason.
    CHECK(MediaControl::Taken(nullptr) == ERROR_INVALID_HANDLE);
}
