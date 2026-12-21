// The logon screen's audio system: the theme's background music (animelogon/music.h), one track at a
// time, on one output device -- the wallpaper's sound track, in step with its video, or music files
// in their own time. Everything plays through XAudio2 in the SoundEffects category, the only kind
// Windows lets through before anybody signs in.
#pragma once

#include <windows.h>
#include <xaudio2.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/settings.h"
#include "animelogon/soundyield.h"

class AudioSystem {
public:
    AudioSystem();
    ~AudioSystem();
    AudioSystem(const AudioSystem &) = delete;
    AudioSystem &operator=(const AudioSystem &) = delete;

    // Starts opening the output device in the background; it may wait a few seconds for a
    // USB device at boot. An output that goes away while it plays -- a display's speakers as the
    // display sleeps, a Bluetooth headset that drops, a USB device pulled out -- is opened afresh,
    // whatever plays starting again on what is the output then (Tick); so it is again as the display
    // lights, if the one it was meant for is back, and every so often while there is none and
    // something waits to play (a USB device plugged back in). `engineSounds`: a plugin's engine plays its own
    // sound on the screen, which gives way to other programs' as the music does (EngineLevel), so
    // they are watched for even with the music off.
    void Open(const animelogon::AudioSettings &settings, bool engineSounds = false);
    // A plugin's engine is coming onto a screen that was opened without one (Open's `engineSounds`).
    void ExpectEngineSounds();
    void Close();
    bool ready() const { return engine_ != nullptr; }
    // Whether a track is playing or fading out, or waiting for the output to open.
    bool Sounding() const { return track_ != nullptr || wantPlay_; }
    // The same, short of fading out.
    bool Playing() const { return wantPlay_ || (track_ && !TrackStopping()); }

    // The music plays -- and is followed by the spectrum -- whatever its volumes, 0 among them, while
    // the settings have the sound and the music on.
    //
    // Loops the video's sound track, a 48 kHz, 16-bit stereo WAV file, from `position` seconds,
    // fading in, every `loopSeconds` -- the video's own length, so the two stay together
    // (soundloop.h); 0 for the file's own length. With `crossfadeSeconds` the start of each time
    // round is mixed over the end of the one before, as the video blends its frames (looping.h);
    // given the video's crossfade, the two meet at every seam together. The video then follows its
    // clock (TrackClock).
    // Before the output is open it is only remembered, and starts once it is from where the picture
    // is then (Tick). While other programs make sound and the settings say video_audio_yield, it
    // plays muted, and comes back once they have been quiet for a few seconds; a program that only
    // repeats it, listening to the output, does not count (soundyield.h). `volume` is the theme's
    // own for its music, 0..1, under the music's volume in the settings.
    bool PlayVideoTrack(const std::wstring &wavPath, double position, float fadeInSeconds, double loopSeconds,
                        double crossfadeSeconds, float volume);
    // Plays music files of the same form one after another, each from its start to its end (sequence.h),
    // fading in, as the video's sound track plays but in their own time: nothing follows their clock.
    // `next` names each file as it is due, the first at once: the same one again and again for one
    // that loops. Each next one fades in over the end of the one before across `crossfadeSeconds`
    // (0 for a cut, at most a third of either). A file that cannot be read is passed over for the
    // next; when `next` names none, or none of many that will open, the music ends with the one
    // playing. Before the output is open it is only remembered, and starts once it is. On an output
    // opened afresh the file playing starts again from its start.
    using NextFile = std::function<std::wstring()>;
    bool PlayMusic(NextFile next, float fadeInSeconds, double crossfadeSeconds, float volume);
    // A web wallpaper's sound as its page makes it (overlay/src/webwalls.h), played as the wallpaper's
    // sound track is -- the theme's volume, the music's in the settings, muted while other programs
    // make sound, faded in and out -- but in its own time: `pull` hands over what the page has played
    // since it was last asked, interleaved stereo float at 48 kHz, at most `frames`. Nothing follows
    // its clock. Before the output is open it is only remembered.
    using Pull = std::function<size_t(float *out, size_t frames)>;
    bool PlayStream(Pull pull, float fadeInSeconds, float volume);
    void FadeOut(float seconds);
    void Pause();
    void Resume();
    // The display is dark (or lit again): the engine stops, so that no stream stays open on the
    // output device -- Windows counts an open one as sound in use, which keeps the machine from
    // sleeping -- and starts again as it lights.
    void SetDark(bool dark);
    // How loud the music is for as long as the screen is up, 0..1 of what the theme and the settings
    // give it (a component's wallpaper.volume): whatever plays now or starts later. 1 until set.
    void SetLevel(float level);
    float level() const { return level_; }

    // How loud a plugin's engine may play its own sound, 0..1 of what its own settings make it
    // (pluginipc.h Command::soundLevel): 0 with the sound switched off in the settings, its volume
    // otherwise, faded to 0 while other programs make sound and back once they have stopped, as the
    // music is (video_audio_yield).
    float EngineLevel() const;
    // How loud its voice may be, a character speaking (pluginipc.h Command::voiceLevel): as
    // EngineLevel, but never faded for other programs' sound -- the person hears a voice over whatever
    // else plays.
    float EngineVoiceLevel() const;
    // The engine's process: its own sound never counts as another program's.
    void SetOwnProcess(DWORD pid);

    // A component's short sound (alc::SoundFile: a 48 kHz 16-bit stereo WAV of at most
    // alc::kMaxSoundSeconds), played once over whatever music plays, at `volume` (0..1) under the
    // components' own volume in the settings. Nothing while the output is not open or the settings
    // keep components quiet (EffectsOn); at most kMaxEffects at once, and the same sound not again
    // within kEffectGapMs of its start. False when it does not play.
    bool PlayEffect(const std::wstring &wavPath, float volume);
    // Whether components' sounds are heard at all with these settings (component_audio).
    bool EffectsOn() const;
    static constexpr size_t kMaxEffects = 4;
    static constexpr ULONGLONG kEffectGapMs = 80;

    // Seconds of the video's sound track played since it started (its own clock), if it plays. A
    // music file has no clock the picture follows.
    bool TrackClock(double *seconds) const;
    // What the music is playing now while it is what is heard: its last `count` samples as the track
    // has them -- faded in and out, but under none of the volumes, the theme's, the settings', a
    // component's or Windows' -- mixed to one channel and, optionally, the left and the right apart,
    // and their rate. False when no track plays, it is paused or fading out, or it gives way to other
    // programs' sound. While it plays the spectrum follows it, however loud it is turned (overlayliveframe.cpp);
    // and before anybody has signed in Windows hands a loopback only silence anyway.
    bool Recent(size_t count, std::vector<float> *mono, std::vector<float> *left, std::vector<float> *right, float *rate);

    // Called every frame: finishes opening, feeds buffers, applies fades. `pictureClock` is the
    // video's own clock, in seconds: where a remembered track starts once the output is open.
    void Tick(double pictureClock);

    // Remembers the signed-in user's default output for the boot screen.
    static void RememberConsoleDefault();
    // Where the signed-in user's sound goes: their default output as their own session reports it
    // (animelogon/liveoutput.h; never asked for as them), else the one remembered from the last
    // sign-in; empty for the system's default. What a spectrum listens to (animelogon/audiocapture.h).
    // Needs COM.
    static std::wstring ListeningDevice();
    // The same, but the output device chosen in the settings (`audio_device`) while it is there:
    // where the lock screen's own music plays, so that what is heard is what plays.
    static std::wstring ListeningDevice(const std::wstring &chosen);

private:
    struct Track;
    struct Watch;
    struct Lost;
    void Opened(double pictureClock);
    bool TrackStopping() const;
    // Opens the output afresh, whatever plays starting again once it is (Opened), from where the
    // picture is for the video's sound track.
    void Reopen(const wchar_t *why);

    animelogon::AudioSettings settings_;
    struct Pending;
    std::shared_ptr<Pending> pending_;
    // Set by XAudio2 when the output went away (OnCriticalError); and the device the output was
    // opened on, empty for the system's default.
    std::shared_ptr<Lost> lost_;
    std::wstring openedOn_;
    // With no output while something waits to play, it is tried again after retryMs_, doubling up to
    // a minute; back to the start once one opens.
    ULONGLONG reopenedAt_ = 0, retryMs_ = 0;
    HMODULE dll_ = nullptr;
    IXAudio2 *engine_ = nullptr;
    IXAudio2MasteringVoice *master_ = nullptr;
    std::unique_ptr<Track> track_;
    std::wstring wantTrack_;
    double wantLoop_ = 0.0, wantCrossfade_ = 0.0;
    float wantFade_ = 0.0f, wantVolume_ = 1.0f;
    bool wantPlay_ = false;
    bool wantFollows_ = true;  // the remembered track is the video's sound track
    Pull wantStream_;          // the remembered track is a web wallpaper's sound
    NextFile wantNext_;        // the remembered track is music files
    bool paused_ = false;  // a track that starts now starts paused
    bool dark_ = false;    // the display is dark: the engine is stopped (SetDark)
    float level_ = 1.0f;   // SetLevel
    // The components' sounds playing, the samples of those played lately by file, and when each file
    // last started.
    struct Effect;
    std::vector<std::unique_ptr<Effect>> effects_;
    std::map<std::wstring, std::shared_ptr<const std::vector<uint8_t>>> effectSamples_;
    std::map<std::wstring, ULONGLONG> effectStarted_;
    // Other programs' sound on the device (video_audio_yield), watched by the opening thread, and
    // when the track gives way to it (soundyield.h).
    std::shared_ptr<Watch> watch_;
    soundyield::Rule yield_;
    uint64_t looksTaken_ = 0;  // the watch's looks seen so far
    // The engine's sound giving way to other programs' (EngineLevel), faded as the track is.
    float engineDuck_ = 1.0f, engineDuckFrom_ = 1.0f, engineDuckTo_ = 1.0f;
    ULONGLONG engineDuckAt_ = 0, engineDuckMs_ = 0;
    DWORD ownProcess_ = 0;
    bool engineSounds_ = false;  // Open's
};
