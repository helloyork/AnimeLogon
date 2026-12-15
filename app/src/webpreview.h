// A web wallpaper as the settings app's previews show it: web.exe in the sandbox, run as the person
// signed in rather than as the logon screen runs it (overlay/src/webwalls.h), on a graphics device of
// its own, at the size the page shows the preview. Its frames come back as bitmaps, and the page's
// pointer and the theme's values go to it, with the library's files its file properties name.
//
// Nothing here waits for web.exe: it is started on a thread of its own -- its device, its directory and
// the process -- and so is ending it, which takes up to two seconds (web::Host::Stop). Until it has
// started, the preview has no frame to give and has not failed.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "animelogon/wallpaper.h"
#include "animelogon/webhost.h"
#include "animelogon/websettings.h"

namespace app {

class WebPreview {
public:
    // The rate the page asks for frames at, which web.exe need not exceed.
    static constexpr int kFps = 30;

    WebPreview();
    ~WebPreview();
    WebPreview(const WebPreview &) = delete;
    WebPreview &operator=(const WebPreview &) = delete;

    // Deletes what pages stored in this account's previews (wallpaper.h UserPageStoragePath) for
    // wallpapers the library no longer has.
    static void ForgetRemoved();

    // Starts web.exe on the web wallpaper `wallpaper`, whose settings are `document`, at `width` x
    // `height` device pixels, `scale` of them to a CSS pixel, with `values` given to its properties.
    // False, saying why, when it cannot be started at all; what goes wrong while it starts, on its own
    // thread, Failed says later.
    bool Open(const animelogon::WallpaperInfo &wallpaper, const animelogon::websettings::Document &document,
              const animelogon::websettings::Values &values, int width, int height, float scale, std::wstring *why);
    // The theme's values now: the properties whose value changed are given to the page. False when they
    // name other library files than web.exe was handed, which it can only be given at its start: the
    // preview is to be opened again.
    bool SetValues(const animelogon::websettings::Values &values);
    // The pointer, in fractions of the frame (x below 0: it left), and whether a button is down: a
    // move, or a press or a release where `down` differs from the last.
    void Point(float x, float y, bool down);
    // The newest frame web.exe has drawn, as a canonical bitmap (bitmap.h), when one has come since the
    // last this gave; `fresh` says whether it did. False before the first, or when it cannot be read.
    bool Frame(std::vector<uint8_t> *bitmap, bool *fresh, std::wstring *why);
    // The same frame as its pixels alone, `width` x `height`, B G R A rows top to bottom: what the
    // settings window hands the page through memory they share, without a bitmap's copy.
    bool Pixels(std::vector<uint8_t> *bgra, int *width, int *height, bool *fresh, std::wstring *why);
    // Whether web.exe has stopped, failed or not drawn anything in time; `why` says how.
    bool Failed(std::wstring *why);
    // The areas the page takes clicks in, in fractions of the frame: left, top, right, bottom. None
    // when it declares none (Wallpaper Engine's pages, which take them anywhere).
    std::vector<float> Regions() const;
    // Plays the page's sound on the default output at `volume`, 0..1 (the lock-screen preview's, as the
    // logon screen would play it); 0 stops it. False, saying why, when there is no output to play on.
    bool Hear(float volume, std::wstring *why);
    // Whether the page listens to what plays (Wallpaper Engine's audio listener); then Listen gives it
    // the levels of what this computer plays (livepanels.h), the latest `count` samples of each
    // channel at `rate`, as the logon screen gives it what it hears (web::Hearing). While it is given
    // nothing it hears silence.
    bool Listens() const;
    void Listen(const float *left, const float *right, size_t count, float rate);
    // Paused while nobody looks at the preview, as the logon screen pauses a page on a dark display:
    // the page is told (Wallpaper Engine's setPaused), Chromium stops drawing it, and its sound stops.
    // Asked again while paused (the window's timer does), the page is frozen once it has been paused
    // for half a second (web::Host::Tend).
    void SetPaused(bool paused);
    // What plays, for the page's media listeners (web::Playing).
    void SetMedia(const std::string &json);
    // The last frame the page drew, as a canonical bitmap (bitmap.h): what the preview shows now.
    bool Still(std::vector<uint8_t> *bitmap, std::wstring *why) const;
    bool paused() const { return paused_; }
    bool open() const { return host_ != nullptr || opening_ != nullptr; }

private:
    struct Sound;
    // web.exe being started on a thread of its own, and what that thread made, once it is done.
    struct Opening {
        std::mutex mutex;
        bool done = false;
        bool abandoned = false;  // closed meanwhile: the thread ends what it made
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        std::unique_ptr<animelogon::web::Host> host;
        std::unique_ptr<animelogon::web::PageStorage> storage;
        std::wstring scratch;
        std::wstring why;
    };

    void Close();
    void Quiet();
    // Takes what the thread made once it is done: web.exe and its device, or why it did not start.
    void Settle();
    // Gives the page the properties whose value `now` differs from `was`.
    void Give(const animelogon::websettings::Values &was, const animelogon::websettings::Values &now);
    // Ends web.exe, its storage, device and directory on a thread of its own.
    static void End(std::unique_ptr<animelogon::web::Host> host, std::unique_ptr<animelogon::web::PageStorage> storage,
                    Microsoft::WRL::ComPtr<ID3D11Device> device, std::wstring scratch);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    std::unique_ptr<animelogon::web::Host> host_;
    std::unique_ptr<animelogon::web::PageStorage> storage_;  // the page's localStorage, this account's previews'
    std::unique_ptr<Sound> sound_;  // while the page's sound plays; ends before host_ does
    animelogon::web::Hearing hearing_;
    std::wstring scratch_;
    animelogon::websettings::Document document_;
    animelogon::websettings::Values values_;
    animelogon::websettings::Values startedValues_;  // what web.exe is started with, until it has started
    animelogon::web::Files files_;  // what web.exe was handed
    std::shared_ptr<Opening> opening_;
    int width_ = 0, height_ = 0;
    float scale_ = 1;
    unsigned long long started_ = 0;
    long sent_ = -1;       // the frame count of the frame last given
    bool down_ = false;    // the button, as the page last said
    bool inside_ = false;  // the pointer is over the frame
    bool failed_ = false;
    bool paused_ = false;
    std::wstring why_;
};

}  // namespace app
