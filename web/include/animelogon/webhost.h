// The parent's side of a web wallpaper: starts web.exe in the sandbox (sandbox.h) on a web.pak,
// takes its frames, sound and clickable regions, and gives it pointer input, the frame rate, the
// audio levels and the wallpaper's properties (web/src/protocol.h).
//
// web.exe is several processes (Chromium's): the job holds up to Options::processes of them and
// Options::memory for all together. The container may write only in a directory of its own, made
// for the run under Options::scratch and removed when it ends.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace animelogon::web {

// Locale codes web.exe knows; anything else is taken as English.
constexpr const char *kEnglish = "en-US";
constexpr const char *kChinese = "zh-CN";

struct Options {
    std::wstring pak;               // the wallpaper's web.pak
    std::string page = "index.html";  // the page in it
    std::string properties = "{}";  // a JSON object for wallpaperPropertyListener.applyUserProperties
    std::wstring scratch;           // where the run's own directory is made (and removed)
    int width = 0, height = 0;      // device pixels
    float scale = 1;                // device pixels per CSS pixel
    int fps = 60;                   // the frame rate cap, 1..60
    std::string locale = kEnglish;
    bool ignoreGpuBlocklist = false;  // use the graphics card even where Chromium refuses it
    int processes = 10;
    unsigned long long memory = 3ull << 30;
    std::wstring program;           // web.exe; empty: web\web.exe beside the running program
};

struct Region {
    float x = 0, y = 0, width = 0, height = 0;  // CSS pixels
};

// What happened to a run that failed (Host::Failed).
enum class Failure { None, Exited, Refused, Stopped, Crashed, Gone, Unresponsive, Limit };

class Host {
public:
    Host();
    ~Host();
    Host(const Host &) = delete;
    Host &operator=(const Host &) = delete;

    bool Start(ID3D11Device *device, const Options &options, std::wstring *why);
    // Ends web.exe and its processes and removes the run's directory.
    void Stop();

    // Takes the newest frame, if web.exe has drawn one since; non-blocking.
    bool Poll();
    // The last frame taken, in a texture web.exe cannot reach; null before the first.
    ID3D11ShaderResourceView *View() const;
    ID3D11Texture2D *Texture() const;
    // The last frame as a canonical bitmap (bitmap.h); empty before the first.
    std::vector<uint8_t> Bitmap(std::wstring *why) const;
    LONG Frames() const;          // frames taken
    bool Drawing() const;         // web.exe has handed over a frame
    bool SoftwareFrames() const;  // Chromium is drawing without the graphics card
    // Whether the run has failed, and how; `why` says what web.exe or the job reported.
    // `heartbeatMs`: how long web.exe's main thread may stay silent once it has started.
    Failure Failed(std::wstring *why, unsigned heartbeatMs = 2000);

    void SetPaused(bool paused);
    void SetFps(int fps);
    // Pointer input in CSS pixels; ipc kinds (protocol.h).
    void Pointer(uint32_t kind, float x, float y, float delta = 0);
    // 128 levels between 0 and 1, the first 64 the left channel.
    void Spectrum(const float *levels);
    // Properties that changed: a JSON object.
    void SetProperties(const std::string &json);
    // Sound written since the last call, interleaved stereo float at Rate(); at most `frames`.
    size_t Audio(float *out, size_t frames);
    int Rate() const;
    std::vector<Region> Regions() const;
    int width() const;
    int height() const;

private:
    struct State;
    std::unique_ptr<State> s_;
};

// Where web.exe is installed beside a program: <its folder>\web\web.exe.
std::wstring Program();

}  // namespace animelogon::web
