// A theme's background music of several files, drawn at random: theme.<id>.music naming several,
// <music> holding <sound>s, which of them play (music.h), what is drawn remembered from one screen to
// the next (draw.h Memory), how the overlay plays one file after another (overlay/src/sequence.h),
// and the package and the elevated helper carrying several music files.
#include "check.h"

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "animelogon/draw.h"
#include "animelogon/files.h"
#include "animelogon/music.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "commit.h"
#include "looping.h"
#include "scratch.h"
#include "sequence.h"
#include "store.h"

using namespace animelogon;

namespace {

const std::wstring kA(64, L'a'), kB(64, L'b'), kC(64, L'c');
const std::string kAs(64, 'a'), kBs(64, 'b');
constexpr auto npos = std::string::npos;

std::string ThemeText(const std::string &body) {
    return "<theme format=\"2\" name=\"T\"><wallpaper ref=\"default\" fit=\"fill\"/>" + body + "</theme>";
}

bool Parses(const std::string &text, theme::Form form, theme::Theme *out = nullptr) {
    theme::Theme t;
    std::wstring why;
    const bool ok = theme::Parse(text, form, &t, &why);
    if (out) *out = t;
    return ok;
}

std::string Sound(const std::string &ref, const std::string &extra = "") { return "<sound ref=\"" + ref + "\"" + extra + "/>"; }

// The n-th of many library file ids.
std::wstring Id(int n) {
    wchar_t tail[8];
    swprintf_s(tail, L"%02x", n);
    return std::wstring(62, L'0') + tail;
}

// kA and kB are in the library, kC is not.
bool LookUp(const std::wstring &id, files::File *f) {
    if (id != kA && id != kB) return false;
    f->id = id;
    f->name = id == kA ? L"Rain" : L"Sea";
    f->seconds = id == kA ? 180 : 200;
    f->path = L"C:\\library\\files\\" + id + L".wav";
    return true;
}

// A file of `frames` stereo frames whose every sample is its frame's number times `step`, plus `base`.
struct Counting {
    uint64_t frames = 0;
    int step = 1;
    int base = 0;
    bool Read(uint64_t at, uint64_t count, int16_t *dst) const {
        if (at + count > frames) return false;
        for (uint64_t i = 0; i < count; ++i) dst[i * 2] = dst[i * 2 + 1] = (int16_t)(base + (int64_t)(at + i) * step);
        return true;
    }
};

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-playlist-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring ImportDir(const std::wstring &scratch) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

bool WriteAll(const std::wstring &path, const void *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes, (DWORD)size, &wrote, nullptr) && wrote == size;
    CloseHandle(h);
    return ok;
}
bool WriteAll(const std::wstring &path, const std::vector<uint8_t> &bytes) { return WriteAll(path, bytes.data(), bytes.size()); }
bool WriteAll(const std::wstring &path, const std::string &text) { return WriteAll(path, text.data(), text.size()); }

}  // namespace

TEST(MusicOfSeveralFilesInSettings) {
    const std::wstring id = L"0123456789abcdef";
    std::vector<std::wstring> problems;
    const Settings s = ParseSettings(L"theme = default\r\ntheme." + id + L".music = " + kA + L"," + kB + L"\r\n", &problems);
    const ThemeOverrides &o = s.OverridesFor(id);
    CHECK(problems.empty() && o.music && *o.music == kA + L"," + kB);
    CHECK(SerializeSettings(s).find(L"theme." + id + L".music = " + kA + L"," + kB + L"\r\n") != std::wstring::npos);
    // Each once, each a library file, 1 to 32 of them; "video" and "none" alone.
    std::wstring most;
    for (int n = 0; n < 32; ++n) most += (n ? L"," : L"") + Id(n);
    CHECK(IsMusicRef(kA + L"," + kB) && IsMusicRef(most) && IsMusicRef(kA));
    for (const std::wstring &bad : {kA + L"," + kA, kA + L",", L"," + kA, std::wstring(L"video,") + kA, kA + L",none",
                                    most + L"," + Id(32), kA + L", " + kB, kA + L";" + kB}) {
        CHECK(!IsMusicRef(bad));
        problems.clear();
        CHECK(!ParseSettings(L"theme = default\r\ntheme." + id + L".music = " + bad + L"\r\n", &problems).OverridesFor(id).music);
        CHECK(!problems.empty());
    }
    CHECK(MusicFiles(kA + L"," + kB) == (std::vector<std::wstring>{kA, kB}));
    CHECK(MusicFiles(L"video").empty() && MusicFiles(L"none").empty() && MusicFiles(kA + L"," + kA).empty());
    CHECK(MusicRefOf({}) == L"none" && MusicRefOf({kA}) == kA && MusicRefOf({kB, kA}) == kB + L"," + kA);
}

TEST(MusicOfSeveralFilesInThemes) {
    theme::Theme t;
    // Installed: library files, played drawn at random.
    CHECK(Parses(ThemeText("<music volume=\"0.6\" crossfade=\"2\">" + Sound(kAs) + Sound(kBs) + "</music>"), theme::Form::Installed, &t));
    CHECK(t.music == kA + L"," + kB && std::abs(t.musicVolume - 0.6f) < 1e-6 && t.musicCrossfade == 2.0f && t.musicNames.empty());
    std::string text = theme::Normalize(t);
    CHECK(text.find("format=\"2\"") != npos && text.find("<music volume=\"0.6\" crossfade=\"2\">") != npos);
    CHECK(text.find("<sound ref=\"" + kAs + "\"/>") < text.find("<sound ref=\"" + kBs + "\"/>") &&
          text.find("<sound ref=\"" + kBs + "\"/>") < text.find("</music>") && text.find("<music ref") == npos);
    theme::Theme back;
    CHECK(Parses(text, theme::Form::Installed, &back) && back.music == t.music);
    // One file is written as a ref, as AnimeLogon before several reads it.
    CHECK(Parses(ThemeText("<music>" + Sound(kAs) + "</music>"), theme::Form::Installed, &t) && t.music == kA);
    CHECK(theme::Normalize(t).find("<music ref=\"" + kAs + "\"/>") != npos);
    // In a package: music/<name>.<ext>, each with what it is shown as once imported.
    CHECK(Parses(ThemeText("<music>" + Sound("music/rain.m4a", " name=\"Rain at night\"") + Sound("music/2.flac") + "</music>"),
                 theme::Form::Package, &t));
    CHECK(t.music == L"music/rain.m4a,music/2.flac" && t.musicNames == (std::vector<std::wstring>{L"Rain at night", L""}));
    CHECK(theme::PackageFiles(t) == (std::vector<std::wstring>{L"music/rain.m4a", L"music/2.flac"}));
    text = theme::Normalize(t);
    CHECK(text.find("<sound ref=\"music/rain.m4a\" name=\"Rain at night\"/>") < text.find("<sound ref=\"music/2.flac\"/>") &&
          text.find("<sound ref=\"music/2.flac\"/>") != npos);
    CHECK(Parses(text, theme::Form::Package, &back) && back.musicNames == t.musicNames);
    // One of several package files stays a <sound>, which a ref may not name.
    CHECK(Parses(ThemeText("<music>" + Sound("music/rain.m4a") + "</music>"), theme::Form::Package, &t));
    CHECK(Parses(theme::Normalize(t), theme::Form::Package, &back) && back.music == L"music/rain.m4a");
    // Refused.
    std::string tooMany;
    for (int n = 0; n < 33; ++n) tooMany += Sound(ToUtf8(Id(n)));
    for (const std::string &bad : {
             "<music ref=\"none\">" + Sound(kAs) + "</music>",
             std::string("<music/>"),
             "<music>" + Sound(kAs) + Sound(kAs) + "</music>",
             "<music ref=\"" + kAs + "," + kBs + "\"/>",
             "<music>" + Sound(kAs, " name=\"Rain\"") + "</music>",
             "<music>" + Sound("video") + "</music>",
             "<music>" + tooMany + "</music>",
             std::string("<music><set key=\"a\" value=\"1\"/></music>"),
             "<music><sound ref=\"" + kAs + "\"><sound ref=\"" + kBs + "\"/></sound></music>",
             "<music>" + Sound(kAs, " volume=\"1\"") + "</music>",
         })
        CHECK(!Parses(ThemeText(bad), theme::Form::Installed));
    for (const std::string &bad : {"<music>" + Sound("music.m4a") + "</music>", std::string("<music ref=\"music/rain.m4a\"/>"),
                                   "<music>" + Sound("music/Rain.m4a") + "</music>", "<music>" + Sound("music/rain.ogg") + "</music>",
                                   "<music>" + Sound(kAs) + "</music>"})
        CHECK(!Parses(ThemeText(bad), theme::Form::Package));
    CHECK(Parses(ThemeText("<music>" + tooMany.substr(0, tooMany.size() - Sound(ToUtf8(Id(32))).size()) + "</music>"),
                 theme::Form::Installed, &t) &&
          MusicFiles(t.music).size() == 32);
}

TEST(MusicOfSeveralFilesBetweenPackageAndLibrary) {
    theme::Theme t;
    std::wstring why;
    CHECK(Parses(ThemeText("<music>" + Sound("music/a.m4a", " name=\"A\"") + Sound("music/b.mp3") + Sound("music/c.flac") + "</music>"),
                 theme::Form::Package, &t));
    theme::Theme in = t;
    CHECK(!theme::ToInstalled(&in, L"", {}, &why, {{L"music/a.m4a", kA}, {L"music/b.mp3", kB}}));
    CHECK(in.music == t.music);
    // Two files of one sound are one library file, played as one track; the names stay with the library.
    CHECK(theme::ToInstalled(&in, L"", {}, &why, {{L"music/a.m4a", kA}, {L"music/b.mp3", kB}, {L"music/c.flac", kA}}));
    CHECK(in.music == kA + L"," + kB && in.musicNames.empty());
    CHECK(Parses(theme::Normalize(in), theme::Form::Installed));
    // Back to a package: one file is music.<ext>, several music/<name>.<ext> each.
    theme::Theme out = in;
    CHECK(!theme::ToPackage(&out, L"", {}, &why, {{kA, L"music/1.m4a"}}));
    CHECK(!theme::ToPackage(&out, L"", {}, &why, {{kA, L"music.m4a"}, {kB, L"music/2.m4a"}}));
    CHECK(!theme::ToPackage(&out, L"", {}, &why, {{kA, L"music/1.m4a"}, {kB, L"music/1.m4a"}}));
    CHECK(theme::ToPackage(&out, L"", {}, &why, {{kA, L"music/1.m4a"}, {kB, L"music/2.m4a"}}) && out.music == L"music/1.m4a,music/2.m4a");
    out.musicNames = {L"Rain", L"Sea"};
    theme::Theme check;
    CHECK(Parses(theme::Normalize(out), theme::Form::Package, &check) && check.musicNames == out.musicNames);
    theme::Theme one = in;
    one.music = kA;
    CHECK(theme::ToPackage(&one, L"", {}, &why, {{kA, L"music.m4a"}}) && one.music == L"music.m4a");
    // settings.ini's choice in place of the theme's own, names and all.
    ThemeOverrides o;
    o.music = kB;
    const theme::Theme edited = theme::Edited(t, o);
    CHECK(edited.music == kB && edited.musicNames.empty());
}

TEST(MusicOfSeveralFilesWhichPlay) {
    theme::Theme t;
    t.music = kA + L"," + kC + L"," + kB;
    std::vector<std::wstring> problems;
    music::Music m = music::Resolve(t, nullptr, nullptr, LookUp, &problems);
    // The files that are there, in their order; the one that is not is left out.
    CHECK(m.source == music::Source::File && m.Plays() && m.tracks.size() == 2 && problems.size() == 1);
    CHECK(m.tracks[0].file == kA && m.tracks[0].label == L"Rain" && m.tracks[1].file == kB && m.tracks[1].seconds == 200);
    CHECK(m.ownTracks.size() == 2 && m.Find(kB) && !m.Find(kC) && m.path.empty());
    // The user's, none of which is there, passes on to the theme's.
    ThemeOverrides o;
    o.music = kC;
    m = music::Resolve(t, &o, nullptr, LookUp);
    CHECK(m.source == music::Source::File && m.tracks.size() == 2 && m.chosen == kC);
    o.music = kB + L"," + kA;
    m = music::Resolve(t, &o, nullptr, LookUp);
    CHECK(m.tracks.size() == 2 && m.tracks[0].file == kB && m.tracks[1].file == kA);
    // The theme's, none of which is there, to the wallpaper's sound track.
    t.music = kC;
    WallpaperInfo w;
    w.kind = WallpaperKind::Video;
    w.hasAudio = true;
    w.audioPath = L"C:\\library\\wallpapers\\1111111111111111\\audio.wav";
    m = music::Resolve(t, nullptr, &w, LookUp);
    CHECK(m.source == music::Source::Video && m.path == w.audioPath && m.tracks.empty() && m.ownTracks.empty());
}

TEST(MusicDrawsAreRememberedFromOneScreenToTheNext) {
    const std::vector<std::wstring> items{L"a", L"b", L"c"};
    draw::Source source(7);
    std::wstring text, last;
    std::vector<std::wstring> drawn;
    for (int i = 0; i < 30; ++i) {
        // Each draw on a screen of its own: what the one before remembered, read back.
        draw::Memory m = draw::Memory::Parse(text);
        const std::wstring d = m.Next(L"0123456789abcdef", items, source);
        CHECK(d != last);
        last = d;
        drawn.push_back(d);
        text = m.Serialize();
    }
    // Every file once a round.
    for (size_t round = 0; round + 3 <= drawn.size(); round += 3)
        CHECK((std::set<std::wstring>(drawn.begin() + round, drawn.begin() + round + 3).size() == 3));
    // The same seed draws the same way.
    draw::Source again(7);
    draw::Memory m;
    for (int i = 0; i < 6; ++i) CHECK(m.Next(L"0123456789abcdef", items, again) == drawn[i]);
    // Themes apart; one file is always that file.
    CHECK(m.Next(L"fedcba9876543210", {L"x"}, again) == L"x" && m.Next(L"fedcba9876543210", {L"x"}, again) == L"x");
    const draw::Memory read = draw::Memory::Parse(m.Serialize());
    CHECK(read.keys.size() == 2 && read.keys.at(L"fedcba9876543210").last == L"x");
    CHECK(read.keys.at(L"0123456789abcdef").last == m.keys.at(L"0123456789abcdef").last);
    // Lines out of shape are passed over.
    const draw::Memory odd = draw::Memory::Parse(L"nothing\r\n|a|b\r\n" + std::wstring(65, L'k') + L"|a|\r\nt|b|a,c\r\n");
    CHECK(odd.keys.size() == 1 && odd.keys.at(L"t").last == L"b" && odd.keys.at(L"t").bag == (std::vector<std::wstring>{L"a", L"c"}));
}

TEST(MusicFilesPlayOneAfterAnother) {
    constexpr uint32_t kRate = 48000;
    // One file again and again is exactly its loop, sample for sample, whatever the crossfade.
    for (uint64_t length : {9600ull, 48000ull, 50001ull}) {
        for (double wanted : {0.0, 0.00002, 0.01, 0.5, 1.0, 5.0}) {
            const Counting file{length, 3, -20000};
            looping::Sound loop;
            loop.file = loop.loop = length;
            const double fade = looping::CrossfadeSeconds(wanted, (double)length / kRate, 1.0 / kRate);
            loop.fade = std::min<uint64_t>((uint64_t)std::llround(fade * kRate), length / 3);
            const uint64_t crossfade = sequence::CrossfadeFrames(wanted, length, length, kRate);
            CHECK(crossfade == loop.fade);
            // As many times round as cover what is filled, and one more.
            const uint64_t total = length * 6;
            std::vector<sequence::Piece> pieces;
            while (pieces.empty() || pieces.back().start <= total)
                pieces.push_back(sequence::After(pieces.empty() ? nullptr : &pieces.back(), length, crossfade));
            std::vector<int16_t> a(total * 2), b(total * 2);
            bool ok = true;
            for (uint64_t at = 0; at < total; at += 4801) {
                const uint64_t n = std::min<uint64_t>(4801, total - at);
                ok = ok && looping::Fill(a.data() + at * 2, n, at, loop, [&](uint64_t f, uint64_t c, int16_t *d) { return file.Read(f, c, d); });
                ok = ok && sequence::Fill(b.data() + at * 2, n, at, pieces, [&](size_t, uint64_t f, uint64_t c, int16_t *d) {
                         return file.Read(f, c, d);
                     });
            }
            CHECK(ok && a == b);
        }
    }
    // Two files: the second fades in over the end of the first, at most a third of either, and after
    // the last there is silence.
    const Counting first{9600, 1, 0}, second{4800, -1, 0};
    const uint64_t fade = sequence::CrossfadeFrames(0.05, first.frames, second.frames, kRate);
    CHECK(fade == 1600);
    std::vector<sequence::Piece> pieces{sequence::After(nullptr, first.frames, 0)};
    pieces.push_back(sequence::After(&pieces[0], second.frames, fade));
    CHECK(pieces[0].start == 0 && pieces[1].start == 8000 && pieces[1].fade == 1600 && pieces[1].end() == 12800);
    std::vector<int16_t> out(14000 * 2);
    std::set<size_t> asked;
    CHECK(sequence::Fill(out.data(), 14000, 0, pieces, [&](size_t k, uint64_t f, uint64_t c, int16_t *d) {
        asked.insert(k);
        return (k == 0 ? first : second).Read(f, c, d);
    }));
    CHECK(asked == (std::set<size_t>{0, 1}));
    CHECK(out[7999 * 2] == 7999 && out[9600 * 2] == -1600 && out[12799 * 2] == -4799 && out[12800 * 2] == 0 && out[13999 * 2 + 1] == 0);
    for (uint64_t into : {0ull, 800ull, 1599ull}) {
        const double angle = ((double)into + 0.5) * (1.5707963267948966 / 1600.0);
        const long want = std::lround(-(double)into * std::sin(angle) + (double)(8000 + into) * std::cos(angle));
        CHECK(out[(8000 + into) * 2] == want);
    }
    // Asked from the middle, it is the same.
    std::vector<int16_t> part(3000 * 2);
    CHECK(sequence::Fill(part.data(), 3000, 7900, pieces, [&](size_t k, uint64_t f, uint64_t c, int16_t *d) {
        return (k == 0 ? first : second).Read(f, c, d);
    }));
    CHECK(std::equal(part.begin(), part.end(), out.begin() + 7900 * 2));
    // A short file keeps a part of its own: no more than two ever sound together.
    CHECK(sequence::CrossfadeFrames(5.0, 48000 * 60, 300, kRate) == 100 && sequence::CrossfadeFrames(1.0, 4, 4, kRate) == 0);
}

TEST(MusicOfSeveralFilesInAPackageIsKept) {
    const std::wstring root = ScratchDir();
    scratch::PlainTarget t(root + L"\\store");
    std::vector<uint8_t> one(48000 * 4, 3), two(48000 * 4 * 2, 5);
    const std::vector<uint8_t> wavA = CanonicalWav(one.data(), one.size()), wavB = CanonicalWav(two.data(), two.size());
    const std::wstring idA = Sha256Of(wavA.data(), wavA.size()), idB = Sha256Of(wavB.data(), wavB.size());
    // A package of two music files, staged each in music\<n>\, the n-th of theme.xml's <sound>s.
    auto stage = [&](const std::vector<const std::vector<uint8_t> *> &wavs, size_t named) {
        const std::wstring dir = ImportDir(root);
        theme::Theme th;
        th.name = L"Rain";
        std::wstring music;
        for (size_t n = 1; n <= named; ++n) music += (music.empty() ? L"" : L",") + (L"music/" + std::to_wstring(n) + L".flac");
        th.music = music;
        WriteAll(dir + L"\\theme.xml", theme::Normalize(th));
        for (size_t n = 0; n < wavs.size(); ++n) {
            const std::wstring at = dir + L"\\music\\" + std::to_wstring(n + 1);
            paths::CreateDirectories(at);
            files::File f;
            f.name = n ? L"Sea" : L"Rain";
            f.seconds = 1;  // worked out again from the sound
            WriteAll(at + L"\\sound.wav", *wavs[n]);
            WriteAll(at + L"\\file.ini", files::Serialize(f));
        }
        return dir;
    };
    store::PackageResult r;
    CHECK(store::CommitPackage(t, stage({&wavA, &wavB}, 2), &r) == commit::kOk);
    CHECK(r.musicIds == (std::vector<std::wstring>{idA, idB}) && r.musicId == idA);
    theme::Theme back;
    CHECK(theme::Parse(scratch::ReadText(store::In(t, ThemeFilePath(r.themeId)), theme::kMaxBytes), theme::Form::Installed, &back, nullptr));
    CHECK(back.music == idA + L"," + idB);
    files::File f;
    CHECK(files::Parse(scratch::ReadText(store::In(t, files::InfoPath(idB)), files::kMaxInfoBytes), &f) && f.name == L"Sea");
    // The same sound twice is one track.
    CHECK(store::CommitPackage(t, stage({&wavA, &wavA}, 2), &r) == commit::kOk && r.musicIds == std::vector<std::wstring>{idA});
    CHECK(theme::Parse(scratch::ReadText(store::In(t, ThemeFilePath(r.themeId)), theme::kMaxBytes), theme::Form::Installed, &back, nullptr));
    CHECK(back.music == idA);
    // One missing, or one more than theme.xml names, is refused.
    CHECK(store::CommitPackage(t, stage({&wavA}, 2)) == commit::kFailed);
    CHECK(store::CommitPackage(t, stage({&wavA, &wavB}, 1)) == commit::kFailed);
    // Tidying keeps every file a theme names among several.
    CHECK(WriteAll(root + L"\\store\\settings.ini", std::string("theme = default\r\n")));
    store::RemoveUnnamedFiles(t);
    CHECK(GetFileAttributesW(store::In(t, files::SoundPath(idB)).c_str()) != INVALID_FILE_ATTRIBUTES);
    secure::RemoveTree(root);
}
