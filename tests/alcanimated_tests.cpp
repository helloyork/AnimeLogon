// A format 2 component's animated images: APNG and animated WebP taken apart into frames as GIFs
// are, Lottie animations drawn into frames (here, and in the sandboxed renderer the import uses),
// the parts an <img> plays (segment, loop), what the import keeps and what the elevated helper
// lets in.
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <string>

#include "animelogon/alcrender.h"
#include "animelogon/bitmap.h"
#include "animelogon/componentimages.h"
#include "animelogon/image.h"
#include "animelogon/lottiebake.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/scenehost.h"
#include "animelogon/secure.h"
#include "animelogon/skinview.h"
#include "animelogon/text.h"
#include "check.h"
#include "checker.h"

#include "commit.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"

using namespace animelogon;
using Microsoft::WRL::ComPtr;

namespace {

const std::wstring kMeta = L"<meta format=\"2\" name=\"Test\"/>\n";
const RegionalFormat kUs{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};

std::shared_ptr<const alc::Component> Compile(const std::wstring &markup, std::wstring *error = nullptr) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(kMeta + markup), c.get(), &why)) {
        if (error) *error = why;
        else std::printf("  %ls\n", why.c_str());
        return nullptr;
    }
    return c;
}

bool Fails(const std::wstring &markup, const std::wstring &part) {
    std::wstring error;
    if (Compile(markup, &error)) return false;
    if (error.find(part) == std::wstring::npos) std::printf("  unexpected error: %ls\n", error.c_str());
    return error.find(part) != std::wstring::npos;
}

// --- a Lottie animation of its own -----------------------------------------------------------

// Two seconds at 30 frames a second, 64 x 64: a square red for the first second and blue for the
// next, with a marker for each, one of them written with spaces around it, and two that cannot be
// parts (a control character; a name that comes again).
const std::string kLottie = R"({"v":"5.7.0","fr":30,"ip":0,"op":60,"w":64,"h":64,"nm":"test","ddd":0,"assets":[],
"markers":[{"cm":"red","tm":0,"dr":30},{"cm":"  blue ","tm":30,"dr":30},{"cm":"bad\u0001","tm":0,"dr":10},{"cm":"red","tm":40,"dr":5}],
"layers":[{"ddd":0,"ind":1,"ty":4,"nm":"box","sr":1,
"ks":{"o":{"a":0,"k":100},"r":{"a":0,"k":0},"p":{"a":0,"k":[32,32,0]},"a":{"a":0,"k":[0,0,0]},"s":{"a":0,"k":[100,100,100]}},
"ao":0,"ip":0,"op":60,"st":0,"bm":0,
"shapes":[{"ty":"gr","nm":"g","it":[
{"ty":"rc","nm":"r","d":1,"s":{"a":0,"k":[64,64]},"p":{"a":0,"k":[0,0]},"r":{"a":0,"k":0}},
{"ty":"fl","nm":"f","c":{"a":1,"k":[{"t":0,"s":[1,0,0,1],"h":1},{"t":30,"s":[0,0,1,1],"h":1}]},"o":{"a":0,"k":100},"r":1},
{"ty":"tr","p":{"a":0,"k":[0,0]},"a":{"a":0,"k":[0,0]},"s":{"a":0,"k":[100,100]},"r":{"a":0,"k":0},"o":{"a":0,"k":100}}
]}]}]})";

std::vector<uint8_t> Bytes(const std::string &s) { return std::vector<uint8_t>(s.begin(), s.end()); }

// The pixel at x, y of a picture, B G R A.
const uint8_t *At(const image::Picture &p, int x, int y) { return &p.bgra[((size_t)y * p.width + x) * 4]; }
bool Near(const uint8_t *px, int b, int g, int r, int a, int tolerance = 2) {
    return std::abs(px[0] - b) <= tolerance && std::abs(px[1] - g) <= tolerance && std::abs(px[2] - r) <= tolerance &&
           std::abs(px[3] - a) <= tolerance;
}

// --- an animated PNG built from PNGs ---------------------------------------------------------

struct PngChunk {
    std::string type;
    std::vector<uint8_t> data;
};

std::vector<PngChunk> ChunksOf(const std::vector<uint8_t> &png) {
    std::vector<PngChunk> out;
    for (size_t at = 8; at + 12 <= png.size();) {
        const uint32_t size = (uint32_t)png[at] << 24 | (uint32_t)png[at + 1] << 16 | (uint32_t)png[at + 2] << 8 | png[at + 3];
        out.push_back({std::string((const char *)&png[at + 4], 4), {png.begin() + at + 8, png.begin() + at + 8 + size}});
        at += 12 + size;
    }
    return out;
}

void Put32(std::vector<uint8_t> &out, uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) out.push_back((uint8_t)(v >> s));
}

void PutChunk(std::vector<uint8_t> &out, const std::string &type, const std::vector<uint8_t> &data) {
    Put32(out, (uint32_t)data.size());
    const size_t start = out.size();
    out.insert(out.end(), type.begin(), type.end());
    out.insert(out.end(), data.begin(), data.end());
    Put32(out, package::Crc32(out.data() + start, out.size() - start));
}

std::vector<uint8_t> SolidPng(int w, int h, uint8_t b, uint8_t g, uint8_t r) {
    std::vector<uint8_t> pixels;
    for (int i = 0; i < w * h; ++i) pixels.insert(pixels.end(), {b, g, r, 255});
    std::vector<uint8_t> png;
    std::wstring why;
    image::EncodePng(w, h, pixels.data(), pixels.size(), &png, &why);
    return png;
}

struct ApngFrame {
    std::vector<uint8_t> png;
    uint32_t x = 0, y = 0;
    uint16_t num = 1, den = 10;
    uint8_t dispose = 0, blend = 0;
};

// An APNG whose canvas is the first frame's size; `hidden` is a default image that does not play.
std::vector<uint8_t> Apng(const std::vector<ApngFrame> &frames, const std::vector<uint8_t> &hidden = {}) {
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    const std::vector<PngChunk> first = ChunksOf(frames.front().png);
    PutChunk(out, "IHDR", first.front().data);
    std::vector<uint8_t> actl;
    Put32(actl, (uint32_t)frames.size());
    Put32(actl, 0);
    PutChunk(out, "acTL", actl);
    uint32_t sequence = 0;
    if (!hidden.empty())
        for (const PngChunk &c : ChunksOf(hidden))
            if (c.type == "IDAT") PutChunk(out, "IDAT", c.data);
    for (size_t i = 0; i < frames.size(); ++i) {
        const ApngFrame &f = frames[i];
        const std::vector<PngChunk> chunks = ChunksOf(f.png);
        std::vector<uint8_t> fctl;
        Put32(fctl, sequence++);
        fctl.insert(fctl.end(), chunks.front().data.begin(), chunks.front().data.begin() + 8);  // its width and height
        Put32(fctl, f.x);
        Put32(fctl, f.y);
        fctl.insert(fctl.end(), {(uint8_t)(f.num >> 8), (uint8_t)f.num, (uint8_t)(f.den >> 8), (uint8_t)f.den, f.dispose, f.blend});
        PutChunk(out, "fcTL", fctl);
        for (const PngChunk &c : chunks) {
            if (c.type != "IDAT") continue;
            if (i == 0 && hidden.empty()) {
                PutChunk(out, "IDAT", c.data);
            } else {
                std::vector<uint8_t> fdat;
                Put32(fdat, sequence++);
                fdat.insert(fdat.end(), c.data.begin(), c.data.end());
                PutChunk(out, "fdAT", fdat);
            }
        }
    }
    PutChunk(out, "IEND", {});
    return out;
}

// --- animated WebP, made with libwebp's animation encoder (tools: Pillow 10.4) ----------------

// 4 x 4: the left half red with its top left pixel half transparent, then the bottom right quarter
// blue drawn over it, 100 and 200 ms; each frame only the rectangle it changes.
// VP8X ANIM ANMF(0,0 2x4 100ms no blend VP8L) ANMF(2,2 2x2 200ms VP8L)
const std::vector<uint8_t> kLosslessWebp = {
    0x52, 0x49, 0x46, 0x46, 0x8C, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x58, 0x0A, 0x00, 0x00, 0x00,
    0x12, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x41, 0x4E, 0x49, 0x4D, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x41, 0x4E, 0x4D, 0x46, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x03, 0x00, 0x00, 0x64, 0x00, 0x00, 0x02, 0x56, 0x50, 0x38, 0x4C, 0x17, 0x00, 0x00, 0x00, 0x2F, 0x01, 0xC0, 0x00,
    0x10, 0x0F, 0x10, 0xF3, 0x1F, 0xFF, 0x03, 0x8C, 0x81, 0x42, 0x00, 0x01, 0x50, 0xD0, 0x44, 0xF4, 0x3F, 0xFA, 0x01, 0x00,
    0x41, 0x4E, 0x4D, 0x46, 0x28, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00,
    0xC8, 0x00, 0x00, 0x00, 0x56, 0x50, 0x38, 0x4C, 0x0F, 0x00, 0x00, 0x00, 0x2F, 0x01, 0x40, 0x00, 0x00, 0x07, 0x10, 0xD1,
    0xFF, 0xFE, 0x07, 0x22, 0xA2, 0xFF, 0x01, 0x00,
};
// The same, lossy: its first frame's transparency in an ALPH chunk beside the VP8 one.
const std::vector<uint8_t> kLossyWebp = {
    0x52, 0x49, 0x46, 0x46, 0xF2, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x58, 0x0A, 0x00, 0x00, 0x00,
    0x12, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x41, 0x4E, 0x49, 0x4D, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x41, 0x4E, 0x4D, 0x46, 0x68, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x03, 0x00, 0x00, 0x64, 0x00, 0x00, 0x02, 0x41, 0x4C, 0x50, 0x48, 0x09, 0x00, 0x00, 0x00, 0x00, 0x80, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x56, 0x50, 0x38, 0x20, 0x3E, 0x00, 0x00, 0x00, 0xB0, 0x01, 0x00, 0x9D, 0x01, 0x2A,
    0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x25, 0xA0, 0x00, 0x03, 0x5F, 0x14, 0x16, 0x97, 0x00, 0x00, 0xFE, 0xFF, 0xFE,
    0xB5, 0x99, 0x41, 0xFF, 0xFF, 0xCB, 0x10, 0xFF, 0xFF, 0x2C, 0x43, 0xFF, 0xFC, 0xB1, 0x0F, 0xFE, 0x58, 0x87, 0xFF, 0xFF,
    0xF1, 0x3D, 0x3F, 0xFF, 0xFC, 0x4F, 0x4F, 0xFF, 0xFF, 0x13, 0xD3, 0xFF, 0xF8, 0x99, 0x00, 0x00, 0x41, 0x4E, 0x4D, 0x46,
    0x56, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0xC8, 0x00, 0x00, 0x00,
    0x56, 0x50, 0x38, 0x20, 0x3E, 0x00, 0x00, 0x00, 0xB4, 0x01, 0x00, 0x9D, 0x01, 0x2A, 0x02, 0x00, 0x02, 0x00, 0x00, 0x00,
    0x00, 0x25, 0xA0, 0x00, 0x03, 0x5F, 0x14, 0x16, 0x97, 0x00, 0x00, 0xFE, 0xFF, 0xFF, 0x98, 0xCC, 0x3C, 0xFF, 0xFF, 0xFE,
    0x27, 0xA7, 0xFF, 0xFF, 0x89, 0xE9, 0xFF, 0xFF, 0xE2, 0x7A, 0x7F, 0xFF, 0x13, 0xD3, 0xFF, 0xFF, 0x87, 0x29, 0xFF, 0xF8,
    0x72, 0x9F, 0xFF, 0x87, 0x29, 0xFF, 0x0B, 0xF8, 0x00, 0x00,
};

// --- the lock screen's drawing ---------------------------------------------------------------

// Six frames a tenth of a second each, frame i's green 20 + 30 i, all opaque but frame 4 at 200 in
// 255 elsewhere -- frame 4 covers the most; parts "a" (frames 0 to 1) and "b" (3 to 5).
struct Six : alc::Images {
    bool Load(const std::wstring &asset, int *w, int *h, std::vector<uint8_t> *bgra) const override { return LoadFrame(asset, 0, w, h, bgra); }
    std::vector<int> Delays(const std::wstring &) const override { return std::vector<int>(6, 100); }
    std::vector<alc::Segment> Segments(const std::wstring &) const override { return {{L"a", 0, 1}, {L"b", 3, 5}}; }
    bool LoadFrame(const std::wstring &, size_t index, int *w, int *h, std::vector<uint8_t> *bgra) const override {
        if (index >= 6) return false;
        *w = *h = 4;
        const uint8_t a = index == 4 ? 255 : 200, g = (uint8_t)(20 + 30 * index);
        bgra->clear();
        for (int i = 0; i < 16; ++i) bgra->insert(bgra->end(), {0, g, 0, a});
        return true;
    }
};

data::Snapshot Battery(int percent) {
    data::Snapshot s;
    s.battery.state = data::BatteryState::Discharging;
    s.battery.percent = percent;
    return s;
}

SYSTEMTIME Friday() {
    SYSTEMTIME t{};
    t.wYear = 2026, t.wMonth = 11, t.wDay = 27, t.wDayOfWeek = 5, t.wHour = 21, t.wMinute = 5, t.wSecond = 30;
    return t;
}

// A SkinView drawing onto a black picture of its own, on a clock the test turns.
class Canvas {
public:
    static constexpr UINT kWidth = 320, kHeight = 180;
    double clock = 0.0;
    SkinView view;

    bool Show(const std::wstring &markup, int percent = 80) {
        const auto c = Compile(markup);
        if (!c || !Ready()) return false;
        view.SetData(Battery(percent));
        view.Set(std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}, std::make_shared<Six>()), ClockStyle{}, kUs);
        view.Tick(Friday(), 1);
        return true;
    }
    void SetBattery(int percent) {
        view.SetData(Battery(percent));
        view.Tick(Friday(), 1);
    }
    // Which of the six frames shows in the middle; -1 for none.
    int Frame() {
        ID2D1DeviceContext *dc = view.context();
        dc->SetTarget(target_.Get());
        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(0, 0, 0, 1));
        dc->EndDraw();
        dc->SetTarget(nullptr);
        if (!view.Draw(target_.Get(), kWidth, kHeight, 0)) return -1;
        context_->CopyResource(staging_.Get(), texture_.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &map))) return -1;
        const uint8_t *px = (const uint8_t *)map.pData + (size_t)(kHeight / 2) * map.RowPitch + (kWidth / 2) * 4;
        const int g = px[1];
        context_->Unmap(staging_.Get(), 0);
        for (int i = 0; i < 6; ++i)
            if (std::abs(g - (20 + 30 * i)) <= 4) return i;
        return -1;
    }

private:
    bool Ready() {
        if (target_) return true;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<ID2D1Factory1> factory;
        ComPtr<ID2D1Device> d2d;
        const D2D1_FACTORY_OPTIONS options{};
        for (D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
            if (SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                            device_.ReleaseAndGetAddressOf(), nullptr, context_.ReleaseAndGetAddressOf())))
                break;
        if (!device_ || FAILED(device_.As(&dxgi)) ||
            FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                                     reinterpret_cast<void **>(factory.GetAddressOf()))) ||
            FAILED(factory->CreateDevice(dxgi.Get(), &d2d)) || !view.Init(d2d.Get()))
            return false;
        view.SetClock([this] { return clock; });
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = kWidth, desc.Height = kHeight, desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<IDXGISurface> surface;
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture_)) || FAILED(texture_.As(&surface)) ||
            FAILED(view.context()->CreateBitmapFromDxgiSurface(surface.Get(), &props, &target_)))
            return false;
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, &staging_));
    }

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11Texture2D> texture_, staging_;
    ComPtr<ID2D1Bitmap1> target_;
};

// --- scratch space ---------------------------------------------------------------------------

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-test-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::vector<uint8_t> ReadAll(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(path, &bytes, 64 * 1024 * 1024);
    return bytes;
}

// Whether a failure says the sandboxed renderer could not be started here at all (a machine that
// does not let it make its AppContainer or window station), rather than that it refused the file.
bool SandboxMissing(const std::wstring &why) {
    for (const wchar_t *part : {L"isolated renderer could not start", L"creating the", L"restricting the", L"setting the", L"starting scene.exe",
                                L"selecting the private"})
        if (why.find(part) != std::wstring::npos) return true;
    return false;
}

}  // namespace

TEST(alcanimated_segment_values_read) {
    skin::Segment s;
    CHECK(skin::ParseSegment(L"", &s) && s.kind == skin::Segment::Kind::Whole);
    CHECK(skin::ParseSegment(L"play", &s) && s.kind == skin::Segment::Kind::Name && s.name == L"play");
    CHECK(skin::ParseSegment(L"hover in", &s) && s.kind == skin::Segment::Kind::Name);
    CHECK(skin::ParseSegment(L"intro-2", &s) && s.kind == skin::Segment::Kind::Name && s.name == L"intro-2");
    CHECK(skin::ParseSegment(L"12-30", &s) && s.kind == skin::Segment::Kind::Frames && s.from == 12 && s.to == 30);
    CHECK(skin::ParseSegment(L"4", &s) && s.kind == skin::Segment::Kind::Frames && s.from == 4 && s.to == 4);
    CHECK(skin::ParseSegment(L"0.5s-1.25s", &s) && s.kind == skin::Segment::Kind::Seconds && s.from == 0.5 && s.to == 1.25);
    CHECK(skin::ParseSegment(L"2s", &s) && s.kind == skin::Segment::Kind::Seconds && s.from == 2 && s.to == 2);
    for (const wchar_t *wrong : {L"30-12", L"1s-30", L"1.5", L"1.5-2", L".5s", L"2s-1s", L" play", L"play ", L"a\tb", L"100000", L"3601s", L"-3"})
        CHECK(!skin::ParseSegment(wrong, nullptr));
    CHECK(!skin::ParseSegment(std::wstring(65, L'a'), nullptr) && skin::ParseSegment(std::wstring(64, L'a'), nullptr));

    // The reader takes them on an <img>, written or computed; nothing else takes them.
    CHECK(Compile(L"<div><img src=\"assets/a.json\" segment=\"play\" loop=\"false\"/></div>"));
    CHECK(Compile(L"<div><img src=\"assets/a.gif\" segment={Time.second % 10 < 5 and \"a\" or \"b\"} loop={true}/></div>"));
    CHECK(Fails(L"<div><img src=\"assets/a.gif\" segment=\"30-12\"/></div>", L"is not a value for segment"));
    CHECK(Fails(L"<div><img src=\"assets/a.gif\" loop=\"once\"/></div>", L"is not a value for loop"));
    CHECK(Fails(L"<div><span segment=\"a\">x</span></div>", L"has no attribute segment"));
    CHECK(Fails(L"<div><img src=\"assets/a.lottie\"/></div>", L"an <img>'s src is a picture in assets/"));

    // What the element holds; a computed value it cannot be keeps the default.
    skin::Text t;
    skin::ReadText(L"image", {{L"src", L"assets/a.json"}, {L"segment", L"b"}, {L"loop", L"false"}}, &t);
    CHECK(t.segment == L"b" && !t.loop);
    skin::ReadText(L"image", {{L"src", L"assets/a.json"}, {L"segment", L"9-1"}}, &t);
    CHECK(t.segment.empty() && t.loop);
}

TEST(alcanimated_parts_are_kept_beside_the_frames) {
    CHECK(alc::IsImagePath(L"assets/icons/eq.json") && alc::IsLottiePath(L"assets/icons/EQ.JSON") && alc::IsAssetPath(L"assets/eq.json"));
    CHECK(!alc::IsLottiePath(L"assets/eq.png") && !alc::IsImagePath(L"assets/eq.lottie") && !alc::IsLottiePath(L"lib/eq.json"));
    CHECK(alc::SegmentsFile(L"D:\\c", L"assets/x/a.json") == L"D:\\c\\images\\x\\a.json.segments");
    CHECK(alc::ImagePartOf(L"images/a.json.segments") == alc::ImagePart::Segments);
    CHECK(alc::ImagePartOf(L"images/a.json.bmp") == alc::ImagePart::Image);
    CHECK(alc::ImagePartOf(L"images/a.json.3.bmp") == alc::ImagePart::Frame);
    CHECK(alc::ImagePartOf(L"images/a.txt.segments") == alc::ImagePart::None);
    CHECK(alc::ImagePartOf(L"images/.segments") == alc::ImagePart::None);

    std::vector<alc::Segment> parts;
    CHECK(alc::ParseSegments("0 29 red\n30 59 blue\n", 60, &parts) && parts.size() == 2);
    CHECK(parts.size() == 2 && parts[1].name == L"blue" && parts[1].first == 30 && parts[1].last == 59);
    CHECK(alc::WriteSegments(parts) == "0 29 red\n30 59 blue\n");
    CHECK(alc::ParseSegments("0 0 hover in\n", 2, &parts) && parts[0].name == L"hover in");
    const std::string chinese = "0 1 \xE6\x92\xAD\xE6\x94\xBE\n";  // 播放
    CHECK(alc::ParseSegments(chinese, 2, &parts) && parts[0].name == L"\u64AD\u653E" && alc::WriteSegments(parts) == chinese);
    for (const char *wrong : {"0 29 red\n", "5 2 x\n", "01 2 x\n", "0 2 x", "0 2  x\n", "0 2 x \n", "0 2 x\n0 3 x\n", "0 2 \n",
                              "0 2 \xFF\n", "0 2 a\tb\n", "0 2 x\r\n", "0  2 x\n", "256 256 x\n", "-1 2 x\n", ""})
        CHECK(!alc::ParseSegments(wrong, 20, &parts));
    std::string many;
    for (int i = 0; i < 65; ++i) many += "0 0 p" + std::to_string(i) + "\n";
    CHECK(!alc::ParseSegments(many, 2, &parts));
}

TEST(alcanimated_lottie_is_drawn_as_large_as_it_is_shown) {
    const auto c = Compile(L"<div size=\"4\"><img src=\"assets/a.json\" style:height=\"1.5em\"/></div>"
                           L"<div><p><img src=\"assets/b.json\" style:width=\"3em\"/></p></div>");
    // CSS sizes an image, so each is taken as up to four of its panel's em: 4 em of a panel of size 4
    // is 16 % of the display's height.
    CHECK(c && alc::ImageShare(*c, L"assets/a.json") == 16.0f && alc::ImageShare(*c, L"assets/b.json") == 40.0f &&
          alc::ImageShare(*c, L"assets/c.json") == 0.0f);
    // An image whose src is computed may show any of them; a computed panel size counts as 10.
    const auto d = Compile(L"<div size={4 + 2}><img src=\"assets/{Time.second}.json\" style:height={(2) .. 'em'}/></div>"
                           L"<div size=\"4\"><img src=\"assets/a.json\" style:height=\"1.5em\"/></div>");
    CHECK(d && alc::ImageShare(*d, L"assets/a.json") == 40.0f && alc::ImageShare(*d, L"assets/z.json") == 40.0f);
    CHECK(LottieSide(0.0f) == kLottieSideUnseen && LottieSide(4.0f) == 130 && LottieSide(1.0f) == kMinLottieSide &&
          LottieSide(100.0f) == alc::kMaxImageSide);
}

TEST(alcanimated_apng_plays_as_browsers_show_it) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // Red across the canvas, then cleared; blue in a corner, then put back; white over the top left.
    ApngFrame red{SolidPng(4, 4, 0, 0, 255)}, blue{SolidPng(2, 2, 255, 0, 0)}, white{SolidPng(2, 2, 255, 255, 255)};
    red.dispose = 1;
    blue.x = blue.y = 2, blue.num = 20, blue.den = 100, blue.dispose = 2;
    white.num = 0, white.den = 0, white.blend = 1;
    Animation a;
    std::wstring why;
    CHECK(DecodeFrames(L"assets/a.png", Apng({red, blue, white}), &a, &why) && a.frames.size() == 3);
    CHECK(a.delays == std::vector<int>({100, 200, 100}) && a.segments.empty());
    if (a.frames.size() == 3) {
        CHECK(Near(At(a.frames[0], 0, 0), 0, 0, 255, 255) && Near(At(a.frames[0], 3, 3), 0, 0, 255, 255));
        CHECK(Near(At(a.frames[1], 0, 0), 0, 0, 0, 0) && Near(At(a.frames[1], 3, 3), 255, 0, 0, 255));
        CHECK(Near(At(a.frames[2], 0, 0), 255, 255, 255, 255) && Near(At(a.frames[2], 3, 3), 0, 0, 0, 0));
    }
    // A default image before the first frame control does not play.
    ApngFrame one{SolidPng(4, 4, 0, 0, 255)}, two{SolidPng(4, 4, 255, 0, 0)};
    CHECK(DecodeFrames(L"assets/b.png", Apng({one, two}, SolidPng(4, 4, 0, 255, 0)), &a, &why) && a.frames.size() == 2);
    if (a.frames.size() == 2) CHECK(Near(At(a.frames[0], 1, 1), 0, 0, 255, 255) && Near(At(a.frames[1], 1, 1), 255, 0, 0, 255));
    // A frame outside its canvas is refused; a PNG without an animation is a still image.
    ApngFrame outside{SolidPng(2, 2, 255, 0, 0)};
    outside.x = 3;
    CHECK(!DecodeFrames(L"assets/c.png", Apng({red, outside}), &a, &why) && why.find(L"outside its canvas") != std::wstring::npos);
    CHECK(DecodeFrames(L"assets/d.png", SolidPng(4, 4, 0, 0, 255), &a, &why) && a.frames.size() == 1 && a.delays.empty());
    // A large one is kept no larger than a component's image may be, every frame alike.
    ApngFrame wide{SolidPng(3000, 1000, 0, 0, 255)}, wider{SolidPng(3000, 1000, 255, 0, 0)};
    CHECK(DecodeFrames(L"assets/e.png", Apng({wide, wider}), &a, &why) && a.frames.size() == 2);
    if (a.frames.size() == 2)
        CHECK(a.frames[0].width == alc::kMaxImageSide && a.frames[1].width == alc::kMaxImageSide && a.frames[1].height == 682 &&
              Near(At(a.frames[1], 100, 100), 255, 0, 0, 255));
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(alcanimated_animated_webp_plays_as_browsers_show_it) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Animation a;
    std::wstring why;
    if (!DecodeFrames(L"assets/a.webp", kLosslessWebp, &a, &why) && why.find(L"WebP Image Extension") != std::wstring::npos) {
        std::printf("  skipped: Windows has no WebP decoder here\n");
        if (SUCCEEDED(co)) CoUninitialize();
        return;
    }
    CHECK(a.frames.size() == 2 && a.delays == std::vector<int>({100, 200}));
    if (a.frames.size() == 2) {
        CHECK(a.frames[0].width == 4 && a.frames[0].height == 4);
        CHECK(Near(At(a.frames[0], 1, 1), 0, 0, 255, 255) && Near(At(a.frames[0], 0, 0), 0, 0, 128, 128, 3) &&
              Near(At(a.frames[0], 3, 0), 0, 0, 0, 0));
        CHECK(Near(At(a.frames[1], 3, 3), 255, 0, 0, 255) && Near(At(a.frames[1], 1, 1), 0, 0, 255, 255) &&
              Near(At(a.frames[1], 3, 0), 0, 0, 0, 0));
    }
    // Lossy, its transparency apart from its colour.
    CHECK(DecodeFrames(L"assets/b.webp", kLossyWebp, &a, &why) && a.frames.size() == 2);
    if (a.frames.size() == 2) {
        CHECK(Near(At(a.frames[0], 1, 2), 0, 0, 255, 255, 40) && Near(At(a.frames[0], 0, 0), 0, 0, 128, 128, 40) &&
              Near(At(a.frames[0], 3, 0), 0, 0, 0, 0));
        CHECK(Near(At(a.frames[1], 3, 3), 255, 0, 0, 255, 40) && Near(At(a.frames[1], 3, 0), 0, 0, 0, 0));
    }
    // A frame chunk cut short is refused.
    std::vector<uint8_t> cut = kLosslessWebp;
    cut.resize(cut.size() - 20);
    cut[4] = (uint8_t)(cut.size() - 8);
    CHECK(!DecodeFrames(L"assets/c.webp", cut, &a, &why) || a.frames.size() < 2);
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(alcanimated_lottie_is_drawn_into_frames) {
    scene::LottiePlan p = scene::PlanLottie(2.0, 30.0, 64, 64, 128);
    CHECK(p.rate == 30.0 && p.frames == 60 && p.width == 128 && p.height == 128);
    // At 60 frames a second and large, first 30 a second, then smaller, within the pixels.
    p = scene::PlanLottie(2.0, 60.0, 100, 50, 2048);
    CHECK(p.rate == 30.0 && p.frames == 60 && (double)p.frames * p.width * p.height <= (double)alc::kMaxAnimatedPixels &&
          std::abs(p.width - 2 * p.height) <= 2 && p.width > 800);
    // Long: fewer frames a second, at least ten, the rest left out.
    p = scene::PlanLottie(60.0, 30.0, 10, 10, 100);
    CHECK(p.rate == 10.0 && p.frames == alc::kMaxFrames);
    p = scene::PlanLottie(20.0, 30.0, 10, 10, 100);
    CHECK(p.frames == alc::kMaxFrames && std::abs(p.rate - 12.8) < 1e-9);
    CHECK(scene::PlanLottie(0.01, 30.0, 10, 10, 100).frames == 1);

    scene::LottieFrames f;
    std::wstring why;
    CHECK(scene::DrawLottie(Bytes(kLottie), 32, &f, &why));
    CHECK(f.frames.size() == 60 && f.delays.size() == 60);
    int total = 0;
    for (int d : f.delays) {
        total += d;
        CHECK(d == 33 || d == 34);
    }
    CHECK(total == 2000);
    CHECK(f.segments.size() == 2);
    if (f.segments.size() == 2) {
        CHECK(f.segments[0].name == L"red" && f.segments[0].first == 0 && f.segments[0].last == 29);
        CHECK(f.segments[1].name == L"blue" && f.segments[1].first == 30 && f.segments[1].last == 59);
    }
    if (f.frames.size() == 60) {
        CHECK(f.frames[0].width == 32 && f.frames[0].height == 32);
        CHECK(Near(At(f.frames[0], 16, 16), 0, 0, 255, 255) && Near(At(f.frames[29], 16, 16), 0, 0, 255, 255));
        CHECK(Near(At(f.frames[30], 16, 16), 255, 0, 0, 255) && Near(At(f.frames[59], 16, 16), 255, 0, 0, 255));
    }
    // What the scene renderer refuses, this refuses.
    std::string expression = kLottie;
    expression.replace(expression.find("\"o\":{\"a\":0,\"k\":100}"), 19, "\"o\":{\"a\":0,\"k\":100,\"x\":\"time\"}");
    scene::LottieFrames refused;
    CHECK(!scene::DrawLottie(Bytes(expression), 32, &refused, &why) && why.find(L"expressions") != std::wstring::npos);
    CHECK(!scene::DrawLottie(Bytes("{\"w\":10}"), 32, &refused, &why));

    // As the renderer and its parent pass it, and read back without trusting it.
    scene::Files files;
    CHECK(scene::DrawLottieFiles({{L"lottie.json", Bytes(kLottie)}}, 32, &files, &why) && files.size() == 62);
    scene::LottieFrames back;
    CHECK(scene::ReadLottieFiles(files, &back, &why) && back.frames.size() == 60 && back.delays == f.delays &&
          back.segments.size() == 2);
    CHECK(back.frames.size() == 60 && f.frames.size() == 60 && back.frames[45].bgra == f.frames[45].bgra);
    auto without = [&](const std::wstring &name) {
        scene::Files out;
        for (const auto &file : files)
            if (file.name != name) out.push_back(file);
        return out;
    };
    CHECK(!scene::ReadLottieFiles(without(L"frames.txt"), &back, &why));
    CHECK(!scene::ReadLottieFiles(without(L"frames/59.bmp"), &back, &why));  // times for a frame not there
    CHECK(!scene::ReadLottieFiles(without(L"frames/0.bmp"), &back, &why));
    scene::Files changed = files;
    changed.push_back({L"extra.txt", Bytes("x")});
    CHECK(!scene::ReadLottieFiles(changed, &back, &why));
    changed = files;
    for (auto &file : changed)
        if (file.name == L"frames/3.bmp") file.bytes.resize(file.bytes.size() - 4);
    CHECK(!scene::ReadLottieFiles(changed, &back, &why));
    changed = files;
    for (auto &file : changed)
        if (file.name == L"segments.txt") file.bytes = Bytes("0 60 red\n");
    CHECK(!scene::ReadLottieFiles(changed, &back, &why));
    changed = files;
    for (auto &file : changed)
        if (file.name == L"frames/7.bmp") {
            std::vector<uint8_t> px((size_t)16 * 16 * 4, 255);
            file.bytes = bitmap::BuildPremultiplied(16, 16, px.data(), px.size());
        }
    CHECK(!scene::ReadLottieFiles(changed, &back, &why));
}

// A stroke's dash entries were counted in a byte: the 255th made the array they are kept in empty and
// the ones before it were copied past its end. A stroke now keeps its first 254.
TEST(alcanimated_lottie_with_hundreds_of_dashes_on_a_stroke_is_drawn) {
    std::string dashes;
    for (int i = 0; i < 300; ++i) dashes += std::string(i ? "," : "") + "{\"n\":\"" + (i % 2 ? "g" : "d") + "\",\"nm\":\"d\",\"v\":{\"a\":0,\"k\":2}}";
    const std::string stroke = "{\"ty\":\"st\",\"nm\":\"s\",\"c\":{\"a\":0,\"k\":[0,1,0,1]},\"o\":{\"a\":0,\"k\":100},\"w\":{\"a\":0,\"k\":4},"
                               "\"lc\":1,\"lj\":1,\"ml\":4,\"d\":[" + dashes + "]},";
    std::string dashed = kLottie;
    const size_t fill = dashed.find("{\"ty\":\"fl\"");
    CHECK(fill != std::string::npos);
    if (fill == std::string::npos) return;
    dashed.insert(fill, stroke);
    for (int again = 0; again < 8; ++again) {
        scene::LottieFrames f;
        std::wstring why;
        CHECK(scene::DrawLottie(Bytes(dashed), 32, &f, &why));
        CHECK(f.frames.size() == 60);
        // The square under the stroke is as it is without it.
        if (f.frames.size() == 60) CHECK(Near(At(f.frames[0], 16, 16), 0, 0, 255, 255) && Near(At(f.frames[59], 16, 16), 255, 0, 0, 255));
    }
}

TEST(alcanimated_lottie_is_drawn_in_the_sandboxed_renderer) {
    scene::LottieFrames in, here;
    std::wstring why;
    if (!scene::BakeLottie(Bytes(kLottie), 32, &in, &why) && SandboxMissing(why)) {
        std::printf("  skipped: the sandboxed renderer cannot start here (%ls)\n", why.c_str());
        return;
    }
    CHECK(why.empty() || in.frames.size() == 60);
    if (!why.empty() && in.frames.empty()) std::printf("  %ls\n", why.c_str());
    CHECK(scene::DrawLottie(Bytes(kLottie), 32, &here, &why));
    CHECK(in.frames.size() == here.frames.size() && in.delays == here.delays && in.segments.size() == here.segments.size());
    for (size_t i = 0; i < std::min(in.frames.size(), here.frames.size()); ++i) CHECK(in.frames[i].bgra == here.frames[i].bgra);
    // What it refuses comes back as why.
    std::string expression = kLottie;
    expression.replace(expression.find("\"o\":{\"a\":0,\"k\":100}"), 19, "\"o\":{\"a\":0,\"k\":100,\"x\":\"time\"}");
    why.clear();
    CHECK(!scene::BakeLottie(Bytes(expression), 32, &in, &why) && why.find(L"expressions") != std::wstring::npos);
}

TEST(alcanimated_checks_draw_lottie_in_the_sandboxed_renderer) {
    // The checks read a component somebody else may have written, so its Lottie animation is drawn
    // where the import draws it, and what that renderer refuses is what the check says.
    const std::wstring src = ScratchDir();
    paths::CreateDirectories(src + L"\\assets");
    const std::string alc = "<meta format=\"2\" name=\"Moving\"/>\n<div size=\"1\"><p><img src=\"assets/eq.json\" segment=\"red\"/></p></div>\n";
    scratch::WriteFileBytes(src + L"\\component.alc", alc.data(), alc.size());
    scratch::WriteFileBytes(src + L"\\assets\\eq.json", kLottie.data(), kLottie.size());
    const checker::Result drawn = checker::Check(src);
    bool missing = false, plays = false;
    for (const checker::Diagnostic &d : drawn.report.items()) {
        if (d.severity == checker::Severity::Error && SandboxMissing(d.message)) missing = true;
        if (d.message.find(L"plays 60 frames") != std::wstring::npos) plays = true;
        if (d.severity == checker::Severity::Error) std::printf("  %ls\n", d.message.c_str());
    }
    if (missing) {
        // Nothing else draws it: where the renderer cannot start, the check fails.
        CHECK(!drawn.ok());
        std::printf("  skipped: the sandboxed renderer cannot start here\n");
        secure::RemoveTree(src);
        return;
    }
    CHECK(drawn.ok() && plays);
    std::string expression = kLottie;
    expression.replace(expression.find("\"o\":{\"a\":0,\"k\":100}"), 19, "\"o\":{\"a\":0,\"k\":100,\"x\":\"time\"}");
    scratch::WriteFileBytes(src + L"\\assets\\eq.json", expression.data(), expression.size());
    const checker::Result refused = checker::Check(src);
    bool said = false;
    for (const checker::Diagnostic &d : refused.report.items())
        if (d.severity == checker::Severity::Error && d.file == L"assets/eq.json" && d.message.find(L"expressions") != std::wstring::npos) said = true;
    CHECK(!refused.ok() && said);
    secure::RemoveTree(src);
}

TEST(alcanimated_segments_play_on_the_clock) {
    // A part chosen by the data: the battery over half plays "b", else "a", round and round, from
    // when it began.
    Canvas c;
    CHECK(c.Show(L"<div anchor=\"center\" size=\"20\"><img src=\"assets/six.gif\" style:height=\"2em\" "
                 L"segment={Battery.level > 0.5 and \"b\" or \"a\"}/></div>"));
    c.clock = 10.0;
    CHECK(c.Frame() == 3 && !c.view.Animating());
    c.clock = 10.15;
    CHECK(c.view.Animating() && c.Frame() == 4);
    c.clock = 10.35;  // three tenths round: a twentieth into it again
    CHECK(c.Frame() == 3);
    c.SetBattery(20);
    c.clock = 11.0;
    CHECK(c.Frame() == 0);
    c.clock = 11.15;
    CHECK(c.Frame() == 1);
    c.clock = 11.25;
    CHECK(c.Frame() == 0);

    // Once, then its last frame, still.
    Canvas once;
    CHECK(once.Show(L"<div anchor=\"center\" size=\"20\"><img src=\"assets/six.gif\" style:height=\"2em\" segment=\"b\" loop=\"false\"/></div>"));
    once.clock = 5.0;
    CHECK(once.Frame() == 3);
    once.clock = 5.25;
    CHECK(once.Frame() == 5);
    once.clock = 6.0;
    CHECK(!once.view.Animating() && once.Frame() == 5);

    // By frames and by seconds; a name it does not have plays all of it.
    Canvas frames;
    CHECK(frames.Show(L"<div anchor=\"center\" size=\"20\"><img src=\"assets/six.gif\" style:height=\"2em\" segment=\"1-2\"/></div>"));
    frames.clock = 1.0;
    CHECK(frames.Frame() == 1);
    frames.clock = 1.15;
    CHECK(frames.Frame() == 2);
    frames.clock = 1.25;
    CHECK(frames.Frame() == 1);
    Canvas seconds;
    CHECK(seconds.Show(L"<div anchor=\"center\" size=\"20\"><img src=\"assets/six.gif\" style:height=\"2em\" segment=\"0.3s-0.5s\"/></div>"));
    seconds.clock = 2.0;
    CHECK(seconds.Frame() == 3);
    seconds.clock = 2.15;
    CHECK(seconds.Frame() == 4);
    seconds.clock = 2.25;
    CHECK(seconds.Frame() == 3);
    Canvas unknown;
    CHECK(unknown.Show(L"<div anchor=\"center\" size=\"20\"><img src=\"assets/six.gif\" style:height=\"2em\" segment=\"nosuch\"/></div>"));
    unknown.clock = 3.0;
    CHECK(unknown.Frame() == 0);
    unknown.clock = 3.55;
    CHECK(unknown.Frame() == 5);

    // Posters: the frame of its part that covers the most.
    Canvas poster;
    poster.view.SetPosters(true);
    CHECK(poster.Show(L"<div anchor=\"center\" size=\"20\"><img src=\"assets/six.gif\" style:height=\"2em\"/></div>"));
    poster.clock = 0.0;
    CHECK(poster.Frame() == 4);
    poster.clock = 0.25;
    CHECK(poster.Frame() == 4 && !poster.view.Animating());
    CHECK(poster.Show(L"<div anchor=\"center\" size=\"20\"><img src=\"assets/six.gif\" style:height=\"2em\" segment=\"a\"/></div>"));
    CHECK(poster.Frame() == 0);
}

TEST(alcanimated_import_keeps_frames_and_parts_the_elevated_helper_checks) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const std::wstring scratch = ScratchDir();
    scratch::PlainTarget t(scratch + L"\\data");
    const std::wstring src = scratch + L"\\src";
    paths::CreateDirectories(src + L"\\assets");
    const std::string alc =
        "<meta format=\"2\" name=\"Moving\"/>\n"
        "<div size=\"1\"><p><img src=\"assets/eq.json\" segment={Time.second % 10 < 5 and \"red\" or \"blue\"}/>"
        "<img src=\"assets/a.png\"/></p></div>\n";
    ApngFrame red{SolidPng(4, 4, 0, 0, 255)}, blue{SolidPng(4, 4, 255, 0, 0)};
    const std::vector<uint8_t> apng = Apng({red, blue});
    scratch::WriteFileBytes(src + L"\\component.alc", alc.data(), alc.size());
    scratch::WriteFileBytes(src + L"\\assets\\eq.json", kLottie.data(), kLottie.size());
    scratch::WriteFileBytes(src + L"\\assets\\a.png", apng.data(), apng.size());
    const std::wstring staged = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(staged);
    const staging::Result r = staging::Component(src + L"\\component.alc", staged);
    if (!r.ok && SandboxMissing(r.error)) {
        std::printf("  skipped: the sandboxed renderer cannot start here (%ls)\n", r.error.c_str());
        secure::RemoveTree(scratch);
        if (SUCCEEDED(co)) CoUninitialize();
        return;
    }
    CHECK(r.ok);
    if (!r.ok) std::printf("  %ls\n", r.error.c_str());
    // The Lottie animation as frames 130 pixels square (an image is taken as up to 4 em: 4 % of a 4K
    // display's height in a panel of size 1, half again),
    // its times and its markers; the APNG's two frames and times, no parts.
    std::vector<uint8_t> first = ReadAll(staged + L"\\images\\eq.json.bmp");
    int w = 0, h = 0;
    CHECK(bitmap::ReadSize(first.data(), first.size(), first.size(), &w, &h) && w == 130 && h == 130);
    CHECK(Exists(staged + L"\\images\\eq.json.59.bmp") && !Exists(staged + L"\\images\\eq.json.60.bmp"));
    const std::vector<uint8_t> parts = ReadAll(staged + L"\\images\\eq.json.segments");
    CHECK(std::string(parts.begin(), parts.end()) == "0 29 red\n30 59 blue\n");
    CHECK(Exists(staged + L"\\images\\eq.json.frames") && Exists(staged + L"\\assets\\eq.json"));
    CHECK(Exists(staged + L"\\images\\a.png.1.bmp") && Exists(staged + L"\\images\\a.png.frames") &&
          !Exists(staged + L"\\images\\a.png.segments"));

    // The elevated helper takes it, the parts with it.
    const std::wstring id = L"0123456789abcdef";
    CHECK(store::CommitComponent(t, id, staged) == commit::kOk);
    CHECK(Exists(store::In(t, ComponentDir(id)) + L"\\images\\eq.json.segments"));
    // Parts past the frames there are, parts without times, or parts that do not read, are refused.
    auto refused = [&](const std::string &segments, bool dropTimes) {
        const std::wstring again = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
        paths::CreateDirectories(again);
        if (!staging::Component(src + L"\\component.alc", again).ok) return false;
        DeleteFileW((again + L"\\images\\eq.json.segments").c_str());
        scratch::WriteFileBytes(again + L"\\images\\eq.json.segments", segments.data(), segments.size());
        if (dropTimes) DeleteFileW((again + L"\\images\\eq.json.frames").c_str());
        return store::CommitComponent(t, L"fedcba9876543210", again) == commit::kFailed;
    };
    CHECK(refused("0 60 red\n", false));
    CHECK(refused("0 29 red\n", true));
    CHECK(refused("0 29 red\n0 29 red\n", false));
    secure::RemoveTree(scratch);
    if (SUCCEEDED(co)) CoUninitialize();
}
