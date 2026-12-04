// Listens to what an output device plays, for the components' spectra (animelogon/spectrum.h):
// on the logon screen, and in the settings app's previews.
//
// It takes WASAPI's loopback of a device: the one `device` names when given (the logon screen asks
// for the output its music plays on: the one chosen in the settings while it is there, else the
// signed-in person's own, AudioSystem::ListeningDevice), otherwise the default
// output of whoever runs it. A thread keeps the latest second of samples, mixed to one channel, in
// memory only; nothing is recorded or written. While the device plays nothing Windows hands over
// no samples at all, and the thread counts that time as silence.
//
// On the logon screen while nobody has signed in since the machine started, Windows hands a loopback
// only silence, however loud the device plays; on a signed-in person's locked screen it hands over
// what is playing. Giving the loopback the SoundEffects category -- the one that lets the logon
// screen's own sound through then -- is no way round it: a loopback takes no category but Other
// (Initialize fails with E_INVALIDARG). The logon screen reads its own sound track instead
// (AudioSystem::Recent).
#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace animelogon {

// How much each of a device's channels counts in the one channel a spectrum reads, in the device's
// own order: half of each channel but the low-frequency one, so that stereo sound reads as loud on a
// 5.1 or 7.1 device, whose other channels Windows leaves silent for it, as on a stereo one; a mono
// device's one channel counts whole. `mask` is the format's channel mask (WAVEFORMATEXTENSIBLE
// dwChannelMask), 0 when it gives none -- then a sixth channel or more is taken to follow Windows' own
// order, the low-frequency one fourth.
std::vector<float> MonoWeights(unsigned channels, uint32_t mask);

class AudioCapture {
public:
    AudioCapture() = default;
    ~AudioCapture() { Stop(); }
    AudioCapture(const AudioCapture &) = delete;
    AudioCapture &operator=(const AudioCapture &) = delete;

    // Starts listening in the background. `device` gives the id of the device wanted, asked again
    // each time the device is opened; empty, or no function, is the default output. Opening takes
    // a moment, and is tried again every few seconds when it fails or the device goes away.
    void Start(std::function<std::wstring()> device = {});
    // Stops listening. It waits a second at most: a device that hangs does not hold up the caller,
    // and its thread ends on its own when it can.
    void Stop();
    bool Listening() const { return shared_ != nullptr; }

    // The latest samples, oldest first -- as many as spectrum::Analyzer takes at the device's rate
    // -- and that rate. False until the device is open.
    bool Latest(std::vector<float> *samples, float *rate);
    // The latest `count` samples of the left and the right channel apart (a mono device's one channel
    // is both), oldest first, and their rate: what a web wallpaper's page hears (webhost.h Hearing).
    // False until the device is open.
    bool Channels(size_t count, std::vector<float> *left, std::vector<float> *right, float *rate);

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

}  // namespace animelogon
