// The wallpaper's sound track giving way to other programs' sound (soundyield.h): a program that only
// repeats AnimeLogon's own sound -- one listening to the output -- is found within two mutes and left
// out, while real sound, however it starts and stops, still mutes the track. The same holds for the
// sound a plugin's engine plays itself, whose voice goes on over the mute.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <climits>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/soundyield.h"

using soundyield::Session;
using soundyield::Rule;

namespace {

constexpr ULONGLONG kFrameMs = 16, kLookMs = 200;
constexpr ULONGLONG kStart = 1000000;  // the clock when the simulation starts

// A program with a session on the output device.
struct Program {
    std::wstring id;
    DWORD pid = 0;
    std::vector<std::pair<ULONGLONG, ULONGLONG>> on;  // when it makes sound: [from, to) in ms
    bool echo = false;    // listens to the output instead: heard whenever the device plays anything
    bool own = false;     // one of AnimeLogon's own programs
    ULONGLONG gone = ULLONG_MAX;  // when its session ends
    // A plugin's engine: `on` is its voice, which no mute reaches; its music plays from here on and
    // fades as the yield says.
    bool engine = false;
    ULONGLONG music = ULLONG_MAX;

    bool On(ULONGLONG t) const {
        for (const auto &[from, to] : on)
            if (t >= from && t < to) return true;
        return false;
    }
};

// The overlay's side: a frame every 16 ms, a look at the device every 200 ms, the track fading as
// the yield says (0.5 s down, 1.5 s up). A program that listens to the output hears the track
// 100 ms late, while it is above -60 dBFS: playing at -20 dBFS, above 1 % of its level.
class Sim {
public:
    std::vector<Program> programs;
    bool sounding = true;  // the track is playing

    struct Change {
        ULONGLONG at;
        bool yielding;
        DWORD pid;
    };
    std::vector<Change> changes;
    std::vector<std::pair<ULONGLONG, std::wstring>> echoes;
    std::vector<std::wstring> ownHeard;

    void Run(ULONGLONG until) {
        for (; t_ <= until; t_ += kFrameMs) {
            const float k = duckMs_ ? (float)std::min<ULONGLONG>(t_ - duckAt_, duckMs_) / (float)duckMs_ : 1.0f;
            duck_ = duckFrom_ + (duckTo_ - duckFrom_) * k;
            bool playing = sounding && duck_ > 0.01f;
            for (const Program &p : programs) playing = playing || (p.engine && t_ < p.gone && Heard(p));
            history_.push_back(playing);
            std::vector<Session> look;
            const bool fresh = t_ >= nextLook_;
            if (fresh) {
                nextLook_ = t_ + kLookMs;
                for (const Program &p : programs)
                    if (t_ < p.gone) look.push_back({p.id, p.pid, Heard(p), p.own, p.engine});
            }
            const Rule::Step step = yield.Advance(kStart + t_, fresh ? &look : nullptr, sounding);
            for (const Session &s : step.echoes) echoes.push_back({t_, s.id});
            for (const Session &s : step.ownHeard) ownHeard.push_back(s.id);
            if (step.changed) {
                changes.push_back({t_, yield.yielding(), step.pid});
                duckFrom_ = duck_;
                duckTo_ = yield.yielding() ? 0.0f : 1.0f;
                duckAt_ = t_;
                duckMs_ = yield.yielding() ? 500 : 1500;
            }
        }
    }

    // The output closed and opened again for the next screen.
    void NextScreen() {
        yield.Restart();
        duck_ = duckFrom_ = duckTo_ = 1.0f;
        duckMs_ = 0;
    }

    int Mutes() const {
        int n = 0;
        for (const Change &c : changes) n += c.yielding;
        return n;
    }
    // How long the track was muted for between `from` and `to`.
    ULONGLONG MutedMs(ULONGLONG from, ULONGLONG to) const {
        ULONGLONG total = 0, since = 0;
        bool muted = false;
        for (const Change &c : changes) {
            if (c.yielding && !muted) since = c.at;
            if (!c.yielding && muted) total += Overlap(since, c.at, from, to);
            muted = c.yielding;
        }
        if (muted) total += Overlap(since, to, from, to);
        return total;
    }

    Rule yield;

private:
    static ULONGLONG Overlap(ULONGLONG a, ULONGLONG b, ULONGLONG from, ULONGLONG to) {
        const ULONGLONG lo = std::max(a, from), hi = std::min(b, to);
        return hi > lo ? hi - lo : 0;
    }
    bool Heard(const Program &p) const {
        if (p.engine && t_ >= p.music && duck_ > 0.01f) return true;
        if (!p.echo) return p.On(t_);
        const size_t late = (size_t)((t_ >= 100 ? t_ - 100 : 0) / kFrameMs);
        if (history_[std::min(late, history_.size() - 1)]) return true;
        for (const Program &q : programs)
            if (!q.echo && !q.engine && t_ < q.gone && q.On(t_)) return true;
        return false;
    }

    ULONGLONG t_ = 0, nextLook_ = 0;
    std::vector<bool> history_;  // whether AnimeLogon's own sound was above silence, by frame
    float duck_ = 1.0f, duckFrom_ = 1.0f, duckTo_ = 1.0f;
    ULONGLONG duckAt_ = 0, duckMs_ = 0;
};

Program Plays(const wchar_t *id, DWORD pid, std::vector<std::pair<ULONGLONG, ULONGLONG>> on) {
    Program p;
    p.id = id;
    p.pid = pid;
    p.on = std::move(on);
    return p;
}

Program Listens(const wchar_t *id, DWORD pid) {
    Program p;
    p.id = id;
    p.pid = pid;
    p.echo = true;
    return p;
}

// A plugin's engine: its music from `music` on, its voice as `lines` has it.
Program Engine(ULONGLONG music, std::vector<std::pair<ULONGLONG, ULONGLONG>> lines) {
    Program p = Plays(L"engine", 51, std::move(lines));
    p.own = p.engine = true;
    p.music = music;
    return p;
}

}  // namespace

// A program listening to the output mutes the track, falls quiet with it, and is heard again the
// moment the track comes back -- twice in a row: found then, it never mutes the track again.
TEST(YieldFindsAProgramThatRepeatsTheTrackWithinTwoMutes) {
    Sim sim;
    sim.programs = {Listens(L"loopback", 7)};
    sim.Run(60000);
    CHECK(sim.echoes.size() == 1 && sim.echoes[0].second == L"loopback");
    CHECK(sim.Mutes() == Rule::kEchoRuns);
    CHECK(sim.changes.size() == 2 * (size_t)Rule::kEchoRuns && sim.changes[0].pid == 7);
    // Each mute: the quiet hold after the program fell silent with the track, and no more.
    if (sim.changes.size() == 2 * (size_t)Rule::kEchoRuns) {
        for (size_t i = 0; i + 1 < sim.changes.size(); i += 2) {
            const ULONGLONG muted = sim.changes[i + 1].at - sim.changes[i].at;
            CHECK(muted >= Rule::kQuietMs && muted <= Rule::kQuietMs + Rule::kFellMs);
        }
        const ULONGLONG back = sim.changes.back().at;
        CHECK(sim.echoes[0].first > back && sim.echoes[0].first - back <= Rule::kEchoMs);
    }
    CHECK(!sim.yield.yielding());
    CHECK(sim.MutedMs(15000, 60000) == 0);
}

// A song that plays for ten seconds and stops: the track is muted while it plays and comes back
// three seconds after. A song that stops just as the track gives way to it, and plays again much
// later, is no echo either: the track gives way to it again.
TEST(YieldTakesASoundThatStopsOnItsOwnForRealSound) {
    Sim song;
    song.programs = {Plays(L"player", 11, {{2000, 12000}})};
    song.Run(30000);
    CHECK(song.echoes.empty());
    CHECK(song.Mutes() == 1);
    CHECK(song.changes.size() == 2);
    if (song.changes.size() == 2) {
        CHECK(song.changes[0].at >= 2000 && song.changes[0].at <= 2000 + kLookMs + kFrameMs);
        CHECK(song.changes[0].pid == 11);
        CHECK(song.changes[1].at >= 12000 + Rule::kQuietMs - kLookMs &&
              song.changes[1].at <= 12000 + Rule::kQuietMs + kLookMs + kFrameMs);
    }

    Sim ends;
    ends.programs = {Plays(L"player", 11, {{2000, 2400}, {20000, 25000}})};
    ends.Run(40000);
    CHECK(ends.echoes.empty());
    CHECK(ends.Mutes() == 2);
    CHECK(ends.MutedMs(21000, 25000) == 4000);
    CHECK(!ends.yield.yielding());
}

// A notification's chime, and the same chime every ten seconds: each mutes the track and lets it
// back three seconds later, and none is taken for an echo though it fell quiet just after the mute.
TEST(YieldTakesAShortChimeForRealSound) {
    Sim once;
    once.programs = {Plays(L"chat", 21, {{5000, 5300}})};
    once.Run(20000);
    CHECK(once.echoes.empty());
    CHECK(once.Mutes() == 1);
    CHECK(once.changes.size() == 2);
    if (once.changes.size() == 2) CHECK(once.changes[1].at - once.changes[0].at <= Rule::kQuietMs + 2 * kLookMs);

    Sim again;
    again.programs = {Plays(L"chat", 21, {{5000, 5300}, {15000, 15300}, {25000, 25300}})};
    again.Run(40000);
    CHECK(again.echoes.empty());
    CHECK(again.Mutes() == 3);
    CHECK(!again.yield.yielding());
}

// A program that plays on keeps the track muted the whole time.
TEST(YieldKeepsTheTrackMutedForAProgramThatKeepsPlaying) {
    Sim sim;
    sim.programs = {Plays(L"player", 11, {{0, 120000}})};
    sim.Run(60000);
    CHECK(sim.echoes.empty());
    CHECK(sim.Mutes() == 1 && sim.changes.size() == 1);
    CHECK(sim.yield.yielding());
    CHECK(sim.MutedMs(0, 60000) >= 60000 - kFrameMs);
}

// Two programs at once: the track comes back three seconds after the last one stops, and the one
// that stopped first -- just after the mute -- is not taken for an echo.
TEST(YieldWaitsForTwoProgramsAtOnce) {
    Sim both;
    both.programs = {Plays(L"a", 31, {{2000, 8000}}), Plays(L"b", 32, {{4000, 12000}})};
    both.Run(30000);
    CHECK(both.echoes.empty());
    CHECK(both.Mutes() == 1 && both.changes.size() == 2);
    if (both.changes.size() == 2) {
        CHECK(both.changes[0].pid == 31);
        CHECK(both.changes[1].at >= 12000 + Rule::kQuietMs - kLookMs);
    }

    Sim early;
    early.programs = {Plays(L"a", 31, {{2000, 2300}}), Plays(L"b", 32, {{2000, 10000}})};
    early.Run(30000);
    CHECK(early.echoes.empty());
    CHECK(early.Mutes() == 1);
    CHECK(!early.yield.yielding());
}

// A program listening to the output beside one playing music: while the music plays, the listener
// repeats it and so seems to make sound of its own; it is found once the music has stopped, and the
// music still mutes the track afterwards.
TEST(YieldFindsAListenerBesideARealProgram) {
    Sim sim;
    sim.programs = {Listens(L"loopback", 7), Plays(L"player", 11, {{2000, 10000}, {30000, 34000}})};
    sim.Run(50000);
    CHECK(sim.echoes.size() == 1 && sim.echoes[0].second == L"loopback");
    if (!sim.echoes.empty()) CHECK(sim.echoes[0].first < 25000);
    CHECK(!sim.changes.empty() && sim.changes.back().at >= 34000 && !sim.changes.back().yielding);
    // The music's second time mutes the track, for as long as it plays and three seconds more.
    CHECK(sim.MutedMs(30000 + kLookMs + kFrameMs, 34000) == 4000 - kLookMs - kFrameMs);
    bool mutedForMusic = false;
    for (const Sim::Change &c : sim.changes) mutedForMusic = mutedForMusic || (c.yielding && c.at >= 30000 && c.pid == 11);
    CHECK(mutedForMusic);
    CHECK(sim.MutedMs(22000, 30000) == 0);
}

// AnimeLogon's own programs never mute the track, whatever they play; each is reported once.
TEST(YieldNeverCountsAnimeLogonsOwnPrograms) {
    Sim sim;
    Program settings = Plays(L"settings", 41, {{0, 30000}});
    settings.own = true;
    sim.programs = {settings};
    sim.Run(30000);
    CHECK(sim.Mutes() == 0);
    CHECK(sim.ownHeard.size() == 1);
    CHECK(sim.echoes.empty());
}

// A listener found to repeat the track is left out only while its session lasts: a new session of
// the same program that plays real sound mutes the track.
TEST(YieldForgetsAListenerWhenItsSessionEnds) {
    Sim sim;
    Program listener = Listens(L"loopback-1", 7);
    listener.gone = 30000;
    Program later = Plays(L"loopback-2", 7, {{40000, 45000}});
    sim.programs = {listener, later};
    sim.Run(60000);
    CHECK(sim.echoes.size() == 1 && sim.echoes[0].second == L"loopback-1");
    bool mutedLater = false;
    for (const Sim::Change &c : sim.changes) mutedLater = mutedLater || (c.yielding && c.at >= 40000);
    CHECK(mutedLater);
    CHECK(sim.MutedMs(41000, 45000) == 4000);
}

// With the track silent -- paused with the screen -- a sound falling quiet after the mute and heard
// again after the return says nothing about the track, and is not taken for an echo.
TEST(YieldTellsNoEchoWhileTheTrackIsSilent) {
    Sim silent;
    silent.sounding = false;
    silent.programs = {Plays(L"chat", 21, {{1000, 1300}, {4400, 5000}})};
    silent.Run(15000);
    CHECK(silent.echoes.empty());
    CHECK(silent.Mutes() == 2);
}

// A chat program's chime that stops just after the track gave way to it and chimes again just after
// the track came back meets both edges by chance. Once is not enough to leave it out for good: its
// next message still mutes the track. Only the same chance twice in a row is taken for an echo -- the
// price of finding a listener within two mutes.
TEST(YieldDoesNotIgnoreAProgramForOneChanceMatch) {
    Sim once;
    once.programs = {Plays(L"chat", 21, {{1000, 1300}, {4400, 5000}, {20000, 20300}})};
    once.Run(30000);
    CHECK(once.echoes.empty());
    CHECK(once.Mutes() == 3);
    bool mutedLater = false;
    for (const Sim::Change &c : once.changes) mutedLater = mutedLater || (c.yielding && c.at >= 20000 && c.pid == 21);
    CHECK(mutedLater);

    Sim twice;
    twice.programs = {Plays(L"chat", 21, {{1000, 1300}, {4400, 5000}, {8000, 8400}})};
    twice.Run(20000);
    CHECK(twice.echoes.size() == 1);
}

// A plugin's engine plays the music, not the track, and its characters talk on over the mute: the
// listener repeats both. It is still found within two silences, and the music then stays.
TEST(YieldFindsAListenerBehindAPluginsMusicAndVoice) {
    Sim sim;
    sim.sounding = false;
    sim.programs = {Engine(1500, {{3000, 6000}, {6500, 10000}, {40000, 43000}}), Listens(L"loopback", 7)};
    sim.Run(90000);
    CHECK(sim.echoes.size() == 1 && sim.echoes[0].second == L"loopback");
    if (!sim.echoes.empty()) CHECK(sim.echoes[0].first < 20000);
    CHECK(sim.Mutes() == Rule::kEchoRuns);
    CHECK(sim.ownHeard.size() == 1);
    CHECK(sim.MutedMs(20000, 90000) == 0);

    // The listener's session there before the first sound and the voice first: the same.
    Sim voiceFirst;
    voiceFirst.sounding = false;
    voiceFirst.programs = {Listens(L"loopback", 7), Engine(2600, {{2000, 5200}, {30000, 33000}, {60000, 62500}})};
    voiceFirst.Run(90000);
    CHECK(voiceFirst.echoes.size() == 1);
    CHECK(voiceFirst.Mutes() == Rule::kEchoRuns);
    CHECK(voiceFirst.MutedMs(20000, 90000) == 0);
}

// Music another program plays still mutes a plugin's music for as long as it plays, with a listener
// beside it or without, and whatever the characters say meanwhile.
TEST(YieldGivesWayToRealMusicOverAPluginsSound) {
    for (const bool listener : {false, true}) {
        Sim sim;
        sim.sounding = false;
        sim.programs = {Engine(1500, {{6000, 9000}, {20000, 23000}, {50000, 53000}}), Plays(L"player", 11, {{30000, 60000}})};
        if (listener) sim.programs.push_back(Listens(L"loopback", 7));
        sim.Run(80000);
        for (const auto &[at, id] : sim.echoes) CHECK(id == L"loopback");
        CHECK(sim.MutedMs(30000 + kLookMs + kFrameMs, 60000) == 30000 - kLookMs - kFrameMs);
        CHECK(sim.MutedMs(60000 + Rule::kQuietMs + kLookMs + kFrameMs, 80000) == 0);
    }
}

// Two people talking at once -- a video's speech, pauses and all, over a plugin's characters -- are
// never taken for each other's echo, though their pauses meet now and then.
TEST(YieldTakesSpeechOverAPluginsVoiceForRealSound) {
    for (ULONGLONG shift = 0; shift < 4000; shift += 100) {
        Sim sim;
        sim.sounding = false;
        std::vector<std::pair<ULONGLONG, ULONGLONG>> lines, speech;
        for (ULONGLONG t = 2000; t < 110000; t += 7300) {
            lines.push_back({t, t + 1400});
            lines.push_back({t + 1700, t + 3100});
        }
        for (ULONGLONG t = 1000 + shift; t < 110000; t += 1900) speech.push_back({t, t + 1300});
        sim.programs = {Engine(1500, lines), Plays(L"video", 61, speech)};
        sim.Run(120000);
        CHECK(sim.echoes.empty());
        CHECK(sim.Mutes() == 1);
    }
}

// What was learnt of a session holds on the next screen: a listener found at one lock costs the next
// nothing, and one half found at a short lock is found at the next after one mute.
TEST(YieldKnowsAListenerAtTheNextScreen) {
    Sim sim;
    sim.programs = {Listens(L"loopback", 7), Plays(L"player", 11, {{50000, 60000}})};
    sim.Run(30000);
    CHECK(sim.echoes.size() == 1 && sim.Mutes() == Rule::kEchoRuns);
    sim.NextScreen();
    CHECK(!sim.yield.yielding() && !sim.yield.looked());
    sim.Run(45000);
    CHECK(sim.echoes.size() == 1 && sim.Mutes() == Rule::kEchoRuns);
    sim.Run(70000);  // and real music mutes the track as ever
    CHECK(sim.Mutes() == Rule::kEchoRuns + 1 && sim.changes[sim.changes.size() - 2].pid == 11);

    Sim brief;
    brief.programs = {Listens(L"loopback", 7)};
    brief.Run(5000);  // one mute, the track's return, and the mute that follows it
    CHECK(brief.echoes.empty() && brief.Mutes() == 2);
    brief.NextScreen();
    brief.Run(30000);
    CHECK(brief.echoes.size() == 1 && brief.Mutes() == 3);
}
