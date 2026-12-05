// A theme's background music: <music> in theme.xml, settings.ini's theme.<id>.music and .music-volume,
// which of them plays (music.h), the package entry that carries it, and the elevated helper keeping a
// package's music in the library and tidying it away once no theme names it.
#include "check.h"

#include <windows.h>

#include <cmath>
#include <string>
#include <vector>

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
#include "scratch.h"
#include "store.h"

using namespace animelogon;

namespace {

const std::wstring kFile(64, L'a'), kOther(64, L'b');
constexpr auto npos = std::string::npos;

std::string ThemeText(const std::string &format, const std::string &body) {
    return "<theme format=\"" + format + "\" name=\"T\"><wallpaper ref=\"default\" fit=\"fill\"/>" + body + "</theme>";
}

bool Parses(const std::string &text, theme::Form form, theme::Theme *out = nullptr) {
    theme::Theme t;
    std::wstring why;
    const bool ok = theme::Parse(text, form, &t, &why);
    if (out) *out = t;
    return ok;
}

WallpaperInfo Video(bool sound) {
    WallpaperInfo w;
    w.id = L"1111111111111111";
    w.kind = WallpaperKind::Video;
    w.hasAudio = sound;
    w.videoPath = L"C:\\library\\wallpapers\\1111111111111111\\video.mp4";
    if (sound) w.audioPath = L"C:\\library\\wallpapers\\1111111111111111\\audio.wav";
    return w;
}

bool LookUp(const std::wstring &id, files::File *f) {
    if (id != kFile) return false;
    f->id = id;
    f->name = L"Rain.mp3";
    f->seconds = 180;
    f->path = L"C:\\library\\files\\" + id + L".wav";
    return true;
}

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-music-" + RandomHex(6);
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

std::vector<uint8_t> ReadAll(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(path, &bytes, 64 * 1024 * 1024);
    return bytes;
}

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// Makes a file look as if it had been written years ago, as the tidying counts age.
void Age(const std::wstring &path) {
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    FILETIME old{};
    old.dwHighDateTime = 0x01D00000;
    SetFileTime(h, nullptr, nullptr, &old);
    CloseHandle(h);
}

}  // namespace

TEST(MusicInTheThemeFormat) {
    theme::Theme t;
    const std::string file = ToUtf8(kFile);
    // In a theme of format 2, at most once: a library file, none, or the wallpaper's sound track.
    CHECK(Parses(ThemeText("2", "<music ref=\"" + file + "\" volume=\"0.6\"/>"), theme::Form::Installed, &t));
    CHECK(t.music == kFile && std::abs(t.musicVolume - 0.6f) < 1e-6);
    CHECK(Parses(ThemeText("2", "<music ref=\"none\"/>"), theme::Form::Installed, &t) && t.music == L"none");
    CHECK(Parses(ThemeText("2", "<music ref=\"video\" volume=\"0\"/>"), theme::Form::Installed, &t) && t.music == L"video" &&
          t.musicVolume == 0.0f);
    // Without one: the wallpaper's sound track at full volume.
    CHECK(Parses(ThemeText("1", ""), theme::Form::Installed, &t) && t.music == L"video" && t.musicVolume == 1.0f);
    CHECK(Parses(ThemeText("2", ""), theme::Form::Installed, &t) && t.music == L"video");
    // Refused: in format 1, twice, a ref of the other form or of no form, a volume out of range, no
    // ref, anything else on it or in it.
    CHECK(!Parses(ThemeText("1", "<music ref=\"none\"/>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<music ref=\"none\"/><music ref=\"video\"/>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<music ref=\"music.mp3\"/>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<music ref=\"" + file + "\"/>"), theme::Form::Package));
    CHECK(!Parses(ThemeText("2", "<music ref=\"music.ogg\"/>"), theme::Form::Package));
    CHECK(!Parses(ThemeText("2", "<music ref=\"" + file.substr(1) + "\"/>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<music ref=\"none\" volume=\"1.5\"/>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<music/>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<music ref=\"none\" loop=\"true\"/>"), theme::Form::Installed));
    CHECK(!Parses(ThemeText("2", "<music ref=\"none\"><set key=\"a\" value=\"1\"/></music>"), theme::Form::Installed));
    for (const char *name : {"music.wav", "music.mp3", "music.m4a", "music.flac"}) {
        CHECK(Parses(ThemeText("2", std::string("<music ref=\"") + name + "\"/>"), theme::Form::Package, &t));
        CHECK(!theme::PackageFiles(t).empty() && theme::PackageFiles(t).back() == FromUtf8(name));
    }
    // Written as format 2 only with music, so that an AnimeLogon from before <music> reads the rest.
    theme::Theme plain;
    CHECK(Parses(ThemeText("2", ""), theme::Form::Installed, &plain));
    CHECK(theme::Normalize(plain).find("format=\"1\"") != npos && theme::Normalize(plain).find("<music") == npos);
    CHECK(Parses(ThemeText("2", "<music ref=\"video\" volume=\"0.5\"/>"), theme::Form::Installed, &t));
    const std::string text = theme::Normalize(t);
    CHECK(text.find("format=\"2\"") != npos && text.find("<music ref=\"video\" volume=\"0.5\"") != npos);
    theme::Theme back;
    CHECK(Parses(text, theme::Form::Installed, &back) && back.music == L"video" && std::abs(back.musicVolume - 0.5f) < 1e-6);
    // A format after this one asks for a newer AnimeLogon.
    bool newer = false;
    std::wstring why;
    CHECK(!theme::Parse(ThemeText("3", ""), theme::Form::Installed, &t, &why, &newer) && newer);
}

TEST(MusicRefsBetweenPackageAndLibrary) {
    theme::Theme t;
    std::wstring why;
    CHECK(Parses(ThemeText("2", "<music ref=\"music.m4a\" volume=\"0.8\"/>"), theme::Form::Package, &t));
    theme::Theme in = t;
    CHECK(!theme::ToInstalled(&in, L"", {}, &why));  // no library file for it
    CHECK(!theme::ToInstalled(&in, L"", {}, &why, {{L"music.m4a", L"video"}}));
    CHECK(in.music == L"music.m4a");
    CHECK(theme::ToInstalled(&in, L"", {}, &why, {{L"music.m4a", kFile}}) && in.music == kFile && std::abs(in.musicVolume - 0.8f) < 1e-6);
    CHECK(Parses(theme::Normalize(in), theme::Form::Installed));
    theme::Theme out = in;
    CHECK(!theme::ToPackage(&out, L"", {}, &why));
    CHECK(theme::ToPackage(&out, L"", {}, &why, {{kFile, L"music.m4a"}}) && out.music == L"music.m4a");
    // The built-in refs mean the same in both forms.
    theme::Theme none;
    CHECK(Parses(ThemeText("2", "<music ref=\"none\"/>"), theme::Form::Package, &none));
    CHECK(theme::ToInstalled(&none, L"", {}, &why) && none.music == L"none");
    CHECK(theme::ToPackage(&none, L"", {}, &why) && none.music == L"none");
}

TEST(MusicInSettings) {
    const std::wstring id = L"0123456789abcdef";
    std::vector<std::wstring> problems;
    Settings s = ParseSettings(L"theme = default\r\ntheme." + id + L".music = " + kFile + L"\r\ntheme." + id +
                                   L".music-volume = 0.4\r\n",
                               &problems);
    const ThemeOverrides &o = s.OverridesFor(id);
    CHECK(problems.empty() && o.music && *o.music == kFile && o.musicVolume && std::abs(*o.musicVolume - 0.4f) < 1e-6);
    const std::wstring text = SerializeSettings(s);
    CHECK(text.find(L"theme." + id + L".music = " + kFile) != std::wstring::npos);
    CHECK(text.find(L"theme." + id + L".music-volume = 0.4") != std::wstring::npos);
    for (const std::wstring &bad : {std::wstring(L"music.mp3"), std::wstring(L"Video"), std::wstring(L"../x"), kFile.substr(1)}) {
        problems.clear();
        const Settings refused = ParseSettings(L"theme = default\r\ntheme." + id + L".music = " + bad + L"\r\n", &problems);
        CHECK(!refused.OverridesFor(id).music && !problems.empty());
    }
    problems.clear();
    CHECK(!ParseSettings(L"theme = default\r\ntheme." + id + L".music-volume = 1.5\r\n", &problems).OverridesFor(id).musicVolume);
    // In place of the theme's own.
    theme::Theme own;
    CHECK(Parses(ThemeText("2", "<music ref=\"none\"/>"), theme::Form::Installed, &own));
    const theme::Theme edited = theme::Edited(own, o);
    CHECK(edited.music == kFile && std::abs(edited.musicVolume - 0.4f) < 1e-6);
    // How loud: AnimeLogon's volume x the music's x the theme's.
    AudioSettings a;
    a.enabled = true;
    a.volume = 50;
    a.music.volume = 80;
    CHECK(std::abs(MusicGain(a, 0.5) - 0.2f) < 1e-6);
    a.music.enabled = false;
    CHECK(MusicGain(a, 1.0) == 0.0f);
    // The keys keep their names from when a video's sound track was all the music there was.
    const Settings kept = ParseSettings(L"theme = default\r\nvideo_audio = false\r\nvideo_audio_volume = 30\r\nvideo_audio_yield = false\r\n");
    CHECK(!kept.audio.music.enabled && kept.audio.music.volume == 30 && !kept.audio.musicYields);
    CHECK(IsMusicRef(L"video") && IsMusicRef(L"none") && IsMusicRef(kFile) && !IsMusicRef(L"") && !IsMusicRef(L"music.wav"));
}

TEST(MusicWhichPlays) {
    theme::Theme t;  // says nothing: the wallpaper's sound track
    const WallpaperInfo sound = Video(true), silent = Video(false);
    music::Music m = music::Resolve(t, nullptr, &sound, LookUp);
    CHECK(m.source == music::Source::Video && m.path == sound.audioPath && m.Plays() && m.videoHasSound);
    m = music::Resolve(t, nullptr, &silent, LookUp);
    CHECK(m.source == music::Source::None && !m.Plays() && !m.videoHasSound);
    CHECK(!music::Resolve(t, nullptr, nullptr, LookUp).Plays());
    // The theme's own file, in place of the sound track.
    t.music = kFile;
    t.musicVolume = 0.7f;
    m = music::Resolve(t, nullptr, &sound, LookUp);
    CHECK(m.source == music::Source::File && m.tracks.size() == 1 && m.tracks[0].file == kFile &&
          m.tracks[0].path == L"C:\\library\\files\\" + kFile + L".wav" && m.path.empty());
    CHECK(m.tracks[0].label == L"Rain.mp3" && m.tracks[0].seconds == 180 && std::abs(m.volume - 0.7f) < 1e-6 &&
          m.ownTracks.size() == 1 && m.ownTracks[0].label == L"Rain.mp3");
    // The user's choice over the theme's: the sound track, or none.
    ThemeOverrides o;
    o.music = L"video";
    o.musicVolume = 0.3f;
    m = music::Resolve(t, &o, &sound, LookUp);
    CHECK(m.source == music::Source::Video && std::abs(m.volume - 0.3f) < 1e-6 && m.chosen == L"video" && m.own == kFile);
    o.music = L"none";
    CHECK(!music::Resolve(t, &o, &sound, LookUp).Plays());
    // A file that is not in the library passes on: the user's to the theme's, the theme's to the
    // sound track.
    o.music = kOther;
    std::vector<std::wstring> problems;
    m = music::Resolve(t, &o, &sound, LookUp, &problems);
    CHECK(m.source == music::Source::File && m.tracks.size() == 1 && m.tracks[0].file == kFile && problems.size() == 1);
    t.music = kOther;
    o = ThemeOverrides{};
    CHECK(music::Resolve(t, &o, &sound, LookUp).source == music::Source::Video);
    // At volume 0 it is there but silent.
    t.music = L"video";
    o.musicVolume = 0.0f;
    m = music::Resolve(t, &o, &sound, LookUp);
    CHECK(m.source == music::Source::Video && !m.Plays());
    // A scene's video counts, with its sound; a scene without a video has none.
    WallpaperInfo scene;
    scene.kind = WallpaperKind::Scene;
    scene.sceneVideo = true;
    scene.hasAudio = true;
    scene.audioPath = L"C:\\library\\wallpapers\\2222222222222222\\audio.wav";
    CHECK(music::Resolve(theme::Theme{}, nullptr, &scene, LookUp).path == scene.audioPath);
    scene.sceneVideo = false;
    CHECK(!music::Resolve(theme::Theme{}, nullptr, &scene, LookUp).Plays());
}

TEST(MusicPackageEntry) {
    package::Kind k = package::Kind::Theme;
    for (const char *name : {"music.wav", "music.mp3", "music.m4a", "music.flac"})
        CHECK(package::Classify(name, &k) && k == package::Kind::Music);
    CHECK(!package::Classify("music.ogg", &k));
    const std::string xml = ThemeText("2", "<music ref=\"music.m4a\"/>");
    const std::vector<uint8_t> sound(4096, 1);
    std::vector<uint8_t> zip;
    std::wstring why;
    CHECK(package::WriteToMemory({{"theme.xml", L"", std::vector<uint8_t>(xml.begin(), xml.end())}, {"music.m4a", L"", sound}}, &zip, &why));
    package::Reader reader;
    CHECK(reader.OpenBytes(zip, &why) && reader.Music() && reader.Music()->name == "music.m4a" && !reader.Wallpaper());
    // Up to 32 music files, music/<name>.<ext> beside it; that theme.xml names each is the importer's check.
    std::vector<package::Item> items{{"theme.xml", L"", std::vector<uint8_t>(xml.begin(), xml.end())}, {"music.m4a", L"", sound}};
    for (int n = 1; n < 32; ++n) items.push_back({"music/" + std::to_string(n) + ".flac", L"", sound});
    std::vector<uint8_t> many;
    package::Reader again;
    CHECK(package::WriteToMemory(items, &many, &why) && again.OpenBytes(many, &why) && again.Musics().size() == 32);
    items.push_back({"music/32.flac", L"", sound});
    const bool written = package::WriteToMemory(items, &many, &why);
    package::Reader tooMany;
    CHECK(!written || !tooMany.OpenBytes(many, &why));
    for (const char *name : {"music/Rain.m4a", "music/a/b.m4a", "music/a.ogg", "music/.m4a"})
        CHECK(!package::Classify(name, &k) || k != package::Kind::Music);
    CHECK(package::Classify("music/rain-2.m4a", &k) && k == package::Kind::Music);
}

TEST(MusicCommitKeepsAPackagesMusicInTheLibrary) {
    const std::wstring root = ScratchDir();
    scratch::PlainTarget t(root + L"\\store");
    std::vector<uint8_t> samples(48000 * 4 * 2, 3);  // two seconds
    const std::vector<uint8_t> wav = CanonicalWav(samples.data(), samples.size());
    const std::wstring id = Sha256Of(wav.data(), wav.size());
    auto stage = [&](bool namesMusic, bool holdsMusic) {
        const std::wstring dir = ImportDir(root);
        theme::Theme th;
        th.name = L"Rain";
        if (namesMusic) th.music = L"music.mp3", th.musicVolume = 0.5f;
        WriteAll(dir + L"\\theme.xml", theme::Normalize(th));
        if (holdsMusic) {
            CreateDirectoryW((dir + L"\\music").c_str(), nullptr);
            files::File f;
            f.name = L"Rain";
            f.seconds = 2;  // worked out again from the sound
            WriteAll(dir + L"\\music\\sound.wav", wav);
            WriteAll(dir + L"\\music\\file.ini", files::Serialize(f));
        }
        return dir;
    };
    store::PackageResult r;
    CHECK(store::CommitPackage(t, stage(true, true), &r) == commit::kOk && r.musicId == id);
    theme::Theme back;
    CHECK(Parses(scratch::ReadText(store::In(t, ThemeFilePath(r.themeId)), theme::kMaxBytes), theme::Form::Installed, &back));
    CHECK(back.music == id && std::abs(back.musicVolume - 0.5f) < 1e-6);
    const std::wstring kept = store::In(t, files::SoundPath(id)), info = store::In(t, files::InfoPath(id));
    CHECK(ReadAll(kept) == wav);
    files::File f;
    CHECK(files::Parse(scratch::ReadText(info, files::kMaxInfoBytes), &f) && f.name == L"Rain" && std::abs(f.seconds - 2.0) < 1e-6);
    // The same music again is the same file.
    store::PackageResult again;
    CHECK(store::CommitPackage(t, stage(true, true), &again) == commit::kOk && again.musicId == id && again.themeId != r.themeId);
    // Music named but not staged, or staged but not named, is refused.
    CHECK(store::CommitPackage(t, stage(true, false)) == commit::kFailed);
    CHECK(store::CommitPackage(t, stage(false, true)) == commit::kFailed);
    // An installed theme naming a file the library does not have is refused.
    const std::wstring loose = ImportDir(root);
    theme::Theme missing;
    missing.name = L"Missing";
    missing.music = kOther;
    WriteAll(loose + L"\\theme.xml", theme::Normalize(missing));
    CHECK(store::CommitTheme(t, L"2222222222222222", loose) == commit::kFailed);
    missing.music = id;
    WriteAll(loose + L"\\theme.xml", theme::Normalize(missing));
    CHECK(store::CommitTheme(t, L"2222222222222222", loose) == commit::kOk);
    // A file a theme names stays though settings.ini names none; once no theme does, it goes.
    Age(kept);
    Age(info);
    CHECK(WriteAll(root + L"\\store\\settings.ini", std::string("theme = default\r\n")));
    store::RemoveUnnamedFiles(t);
    CHECK(Exists(kept));
    CHECK(store::RemoveTheme(t, r.themeId) == commit::kOk && Exists(kept));
    CHECK(store::RemoveTheme(t, again.themeId) == commit::kOk && Exists(kept));
    CHECK(store::RemoveTheme(t, L"2222222222222222") == commit::kOk && !Exists(kept) && !Exists(info));
    secure::RemoveTree(root);
}
