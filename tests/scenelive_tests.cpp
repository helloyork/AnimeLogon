// A scene changed while it is drawn (scenelive.h): the ring its updates go through, the renderer
// taking them, here in the test process on WARP, and the two together with the real sandbox where the
// machine has a graphics card.
#include "check.h"
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include "animelogon/scenelive.h"
#include "animelogon/text.h"
#include "animelogon/texture.h"
#include "renderer.h"
#include "liveupdates.h"
using namespace animelogon;
using namespace animelogon::scene;
using Microsoft::WRL::ComPtr;
namespace sd = animelogon::scenedraft;
namespace {
std::unique_ptr<ipc::UpdateSection, void (*)(ipc::UpdateSection *)> Section() {
    auto *p = static_cast<ipc::UpdateSection *>(VirtualAlloc(nullptr, sizeof(ipc::UpdateSection), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    return {p, [](ipc::UpdateSection *s) { VirtualFree(s, 0, MEM_RELEASE); }};
}
ipc::UpdateRecord Fill(uint32_t bytes, uint32_t number) {
    ipc::UpdateRecord r;
    r.kind = ipc::UpdateKind::Fill;
    r.bytes = bytes;
    r.texture = number;
    return r;
}

sd::PixelsRef Solid(int w, int h, uint32_t argb) {
    auto p = std::make_shared<sd::Pixels>();
    p->width = w; p->height = h;
    p->bytes.resize((size_t)w * h * 4);
    for (size_t i = 0; i < p->bytes.size(); i += 4) {
        p->bytes[i] = (uint8_t)argb; p->bytes[i + 1] = (uint8_t)(argb >> 8); p->bytes[i + 2] = (uint8_t)(argb >> 16); p->bytes[i + 3] = (uint8_t)(argb >> 24);
    }
    return p;
}
std::shared_ptr<sd::Pixels> FlatMask(int w, int h, uint8_t value) {
    auto p = std::make_shared<sd::Pixels>();
    p->format = sd::Format::Mask;
    p->width = w; p->height = h;
    p->bytes.assign((size_t)w * h, value);
    return p;
}
std::string Scene(const std::string &body, const std::string &assets = {}) {
    return "<scene format=\"2\" name=\"t\" width=\"200\" height=\"100\">" + (assets.empty() ? "" : "<assets>" + assets + "</assets>") + body + "</scene>";
}

// The renderer as scene.exe has it, without the process.
struct Stage {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> output, staging;
    Renderer renderer;
    std::wstring why;
    uint32_t numbers = 0;
    bool Open() {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                     &device, nullptr, &context))) return false;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = 200; d.Height = 100; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &output))) return false;
        d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging)) && renderer.OpenDraft(device.Get(), 200, 100, &why);
    }
    uint32_t Put(const sd::Pixels &p) {
        const uint32_t n = ++numbers;
        CHECK(renderer.MakePicture(n, p.format == sd::Format::Mask, p.width, p.height, &why));
        CHECK(renderer.FillPicture(n, {0, 0, p.width, p.height}, p.bytes.data(), p.bytes.size(), &why));
        return n;
    }
    std::vector<uint8_t> Draw(double time = 0) {
        Inputs in;
        in.data.time = time;
        float ms = 0;
        CHECK(renderer.Draw(in, nullptr, output.Get(), 1, &ms, &why));
        context->CopyResource(staging.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        std::vector<uint8_t> out(200 * 100 * 4);
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return out;
        for (int y = 0; y < 100; ++y) memcpy(&out[(size_t)y * 800], (uint8_t *)m.pData + (size_t)y * m.RowPitch, 800);
        context->Unmap(staging.Get(), 0);
        return out;
    }
};
uint32_t At(const std::vector<uint8_t> &bgra, int x, int y, int width = 200) {
    const size_t i = ((size_t)y * width + x) * 4;
    return i + 2 < bgra.size() ? (uint32_t)bgra[i + 2] << 16 | (uint32_t)bgra[i + 1] << 8 | bgra[i] : 0xDEADBEEF;
}
int Furthest(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
    if (a.size() != b.size()) return 256;
    int most = 0;
    for (size_t i = 0; i < a.size(); ++i) most = std::max(most, std::abs(a[i] - b[i]));
    return most;
}

// Whether this machine can run scene.exe: a display adapter that is no software one.
bool HasCard() {
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter1> adapter1;
    DXGI_ADAPTER_DESC1 d{};
    if (Device(&device, nullptr) && SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&adapter1)) &&
        SUCCEEDED(adapter1->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && !(d.VendorId == 0x1414 && d.DeviceId == 0x8c))
        return true;
    std::printf("  skipped: no hardware adapter for the sandboxed renderer\n");
    return false;
}

// A draft in memory, and how often its pixels were asked for.
struct Draft {
    std::map<std::wstring, sd::PixelsRef> store;
    int asked = 0;
    sd::Source source = [this](const std::wstring &name) {
        ++asked;
        const auto it = store.find(name);
        return it == store.end() ? nullptr : it->second;
    };
};
// The frame that shows everything given so far.
bool Current(Live *live, LiveFrame *frame, double time = 0, bool running = false) {
    Inputs in;
    in.data.time = time;
    std::wstring why;
    for (const ULONGLONG end = GetTickCount64() + 40000; GetTickCount64() < end;) {
        if (live->Frame(in, running, frame, &why) && frame->current) return true;
        if (live->Failed(&why)) break;
        Sleep(1);
    }
    std::wprintf(L"    no frame: %s\n", why.c_str());
    return false;
}
// Whether the card has `bytes` of memory of its own, so that a test of the limits tests those and not it.
bool HasMemory(uint64_t bytes) {
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC d{};
    if (Device(&device, nullptr) && SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&d)) &&
        d.DedicatedVideoMemory >= bytes) return true;
    std::printf("  skipped: the graphics card has too little memory\n");
    return false;
}
// The most private memory a process has had, in MB: what its job's limit is held against.
double PeakMemory(DWORD process) {
    PROCESS_MEMORY_COUNTERS m{};
    if (const HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process)) {
        K32GetProcessMemoryInfo(h, &m, sizeof(m));
        CloseHandle(h);
    }
    return m.PeakPagefileUsage / 1048576.0;
}
void ForThreads(DWORD process, DWORD(WINAPI *act)(HANDLE)) {
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 t{sizeof(t)};
    for (BOOL more = Thread32First(all, &t); more; more = Thread32Next(all, &t)) {
        if (t.th32OwnerProcessID != process) continue;
        if (const HANDLE h = OpenThread(THREAD_SUSPEND_RESUME, FALSE, t.th32ThreadID)) {
            act(h);
            CloseHandle(h);
        }
    }
    CloseHandle(all);
}
}  // namespace

TEST(SceneUpdatesGoRoundTheRingInOrder) {
    const auto section = Section();
    ipc::UpdateWriter writer(section.get());
    ipc::UpdateReader reader(section.get());
    ipc::UpdateRecord r;
    const uint8_t *payload = nullptr;
    CHECK(reader.Next(&r, &payload) == ipc::UpdateReader::Result::None);
    // Sizes that do not divide the ring, several times round it, read a few records behind.
    uint32_t put = 0, got = 0;
    size_t total = 0;
    bool right = true;
    while (total < 5 * ipc::kRing) {
        const uint32_t bytes = (put * 1234577u) % 9'000'000u + 2;
        if (uint8_t *to = writer.Add(Fill(bytes, put))) {
            to[0] = (uint8_t)put;
            to[bytes - 1] = (uint8_t)(put + 1);
            writer.Publish();
            total += bytes;
            ++put;
            continue;
        }
        // Full: one is read, and there is room again.
        do {
            if (reader.Next(&r, &payload) != ipc::UpdateReader::Result::Record) { right = false; break; }
        } while (r.kind == ipc::UpdateKind::Pass);
        right = right && r.texture == got && r.bytes == (got * 1234577u) % 9'000'000u + 2 && payload[0] == (uint8_t)got && payload[r.bytes - 1] == (uint8_t)(got + 1);
        ++got;
        if (!right) break;
        CHECK(writer.Taken(reader.taken()));
    }
    CHECK(right && got > 10);
}

TEST(SceneUpdatesAreSeenWholeOrNotAtAll) {
    const auto section = Section();
    ipc::UpdateWriter writer(section.get());
    ipc::UpdateReader reader(section.get());
    ipc::UpdateRecord r;
    const uint8_t *payload = nullptr;
    // Not before the whole group is there.
    CHECK(writer.Add(Fill(10, 1)) != nullptr);
    CHECK(writer.Add(Fill(10, 2)) != nullptr);
    CHECK(reader.Next(&r, &payload) == ipc::UpdateReader::Result::None);
    writer.Publish();
    CHECK(reader.Next(&r, &payload) == ipc::UpdateReader::Result::Record && r.texture == 1 && r.more == 1);
    CHECK(reader.Next(&r, &payload) == ipc::UpdateReader::Result::Record && r.texture == 2 && r.more == 0);
    CHECK(reader.Next(&r, &payload) == ipc::UpdateReader::Result::None);
    CHECK(writer.Taken(reader.taken()));
    // A group with no room for its last record leaves nothing of itself.
    int fits = 0;
    while (writer.Add(Fill(ipc::kMaxPayload, 3))) ++fits;
    CHECK(fits >= 3);
    CHECK(writer.Add(Fill(10, 4)) != nullptr);
    writer.Publish();
    do CHECK(reader.Next(&r, &payload) == ipc::UpdateReader::Result::Record);
    while (r.kind == ipc::UpdateKind::Pass);
    CHECK(r.texture == 4 && r.more == 0);
    // What the renderer says it has read is believed only within what was written.
    CHECK(!writer.Taken(reader.taken() + 64));
    CHECK(writer.Taken(reader.taken()));
    CHECK(!writer.Taken(0));
    // Longer than a record may be.
    CHECK(writer.Add(Fill(ipc::kMaxPayload + 1, 5)) == nullptr);
}

TEST(SceneUpdatesThatCannotBeAreNotFollowed) {
    const auto attempt = [](auto spoil) {
        const auto section = Section();
        ipc::UpdateWriter writer(section.get());
        ipc::UpdateReader reader(section.get());
        writer.Add(Fill(100, 1));
        writer.Publish();
        spoil(section.get(), reinterpret_cast<ipc::UpdateRecord *>(section->ring));
        ipc::UpdateRecord r;
        const uint8_t *payload = nullptr;
        return reader.Next(&r, &payload);
    };
    using Result = ipc::UpdateReader::Result;
    CHECK(attempt([](auto *, auto *) {}) == Result::Record);
    CHECK(attempt([](auto *, auto *r) { r->bytes = 1000; }) == Result::Broken);        // past what is written
    CHECK(attempt([](auto *, auto *r) { r->bytes = 0xFFFFFFFF; }) == Result::Broken);  // past the ring
    CHECK(attempt([](auto *s, auto *) { s->written = 100; }) == Result::Broken);       // not at a record's start
    CHECK(attempt([](auto *s, auto *) { s->written = -64; }) == Result::Broken);
    CHECK(attempt([](auto *s, auto *) { s->written = (LONG64)ipc::kRing * 3; }) == Result::Broken);
    ipc::Bindings b;
    CHECK(ipc::ReadBindings(ipc::WriteBindings({{L"a", 1}, {L"b", 4294967295u}}), &b) && b.size() == 2 && b[L"b"] == 4294967295u);
    for (const char *bad : {"a=1", "a=\n", "=1\n", "a=x\n", "a=1\na=2\n", "a=4294967296\n", "a=99999999999999999999\n"}) CHECK(!ipc::ReadBindings(bad, &b));
}

TEST(SceneRendererTakesAnotherDocumentWhileItRuns) {
    Stage s;
    if (!s.Open()) { CHECK(false); return; }
    const uint32_t red = s.Put(*Solid(50, 50, 0xFFFF0000)), blue = s.Put(*Solid(50, 50, 0xFF0000FF));
    const std::string assets = "<image id=\"a\" file=\"a.png\"/>";
    CHECK(s.renderer.Show(Scene("<layer source=\"a\" x=\"0\"/>", assets), {{L"a", red}}, &s.why));
    const auto first = s.Draw();
    CHECK(At(first, 25, 25) == 0xFF0000 && At(first, 125, 25) == 0);
    // Moved; then another picture under the same id.
    CHECK(s.renderer.Show(Scene("<layer source=\"a\" x=\"100\"/>", assets), {{L"a", red}}, &s.why));
    auto p = s.Draw();
    CHECK(At(p, 25, 25) == 0 && At(p, 125, 25) == 0xFF0000);
    CHECK(s.renderer.Show(Scene("<layer source=\"a\" x=\"100\"/>", assets), {{L"a", blue}}, &s.why));
    p = s.Draw();
    CHECK(At(p, 125, 25) == 0x0000FF);
    // Refused, each for its reason: the picture stands, and the next document is taken.
    std::string many;
    for (int i = 0; i < 65; ++i) many += "<fill width=\"1\" height=\"1\"/>";
    CHECK(!s.renderer.Show(Scene("<hologram/>"), {}, &s.why) && s.why.find(L"hologram") != std::wstring::npos);
    CHECK(!s.renderer.Show(Scene(many), {}, &s.why) && s.why.find(L"too many nodes") != std::wstring::npos);
    CHECK(!s.renderer.Show(Scene("<layer source=\"a\"/>", assets), {}, &s.why) && s.why.find(L"no pixels") != std::wstring::npos);
    CHECK(!s.renderer.Show(Scene("<layer source=\"a\"/>", assets), {{L"a", 77}}, &s.why));
    CHECK(!s.renderer.Show(Scene("<layer source=\"a\"/>", "<video id=\"a\" file=\"a.mp4\"/>"), {{L"a", red}}, &s.why) && s.why.find(L"video") != std::wstring::npos);
    const uint32_t mask = s.Put(*FlatMask(50, 50, 255));
    CHECK(!s.renderer.Show(Scene("<layer source=\"a\"/>", assets), {{L"a", mask}}, &s.why));
    CHECK(Furthest(s.Draw(), p) == 0);
    // A picture let go of while it is shown is shown on.
    CHECK(s.renderer.DropPicture(blue, &s.why) && !s.renderer.DropPicture(blue, &s.why));
    CHECK(Furthest(s.Draw(1), p) == 0);
    CHECK(s.renderer.Show(Scene("<layer source=\"a\" x=\"0\"/>", assets), {{L"a", red}}, &s.why));
    CHECK(Furthest(s.Draw(), first) == 0);
    // Pixels outside their picture, or too few of them.
    const std::vector<uint8_t> bytes(50 * 50 * 4);
    CHECK(!s.renderer.FillPicture(red, {10, 10, 51, 20}, bytes.data(), 41 * 10 * 4, &s.why));
    CHECK(!s.renderer.FillPicture(red, {0, 0, 10, 10}, bytes.data(), 399, &s.why));
    CHECK(!s.renderer.MakePicture(red, false, 10, 10, &s.why) && !s.renderer.MakePicture(99, false, 8193, 10, &s.why));
}

TEST(SceneRendererEditedLooksAsIfOpenedSo) {
    Stage edited, fresh;
    if (!edited.Open() || !fresh.Open()) { CHECK(false); return; }
    // A picture twice its size on the stage, so that its smaller levels are used, with effects under a
    // mask, inside a group drawn apart; and one that moves with the time.
    const std::string assets = "<image id=\"a\" file=\"a.png\"/><mask id=\"m\" file=\"m.png\"/>";
    const auto document = [&](int i) {
        return Scene("<fill color=\"#203040\" depth=\"0\"/><group opacity=\"0.8\"><layer id=\"a\" source=\"a\" x=\"" + std::to_string(i) + "\" width=\"" +
                     std::to_string(60 + i) + "\"><effect type=\"tint\" mask=\"m\" color=\"#00FF00\"/><effect type=\"glow\" threshold=\"0.1\" radius=\"0.1\"/></layer></group>" +
                     (i % 3 ? "<layer source=\"a\" x=\"150\" width=\"30\" mask=\"m\"><effect type=\"bend\" strength=\"1\"/></layer>" : ""), assets);
    };
    auto picture = std::make_shared<sd::Pixels>(*Solid(203, 121, 0x80FF8040));
    for (size_t i = 0; i < picture->bytes.size(); i += 4 * 7) picture->bytes[i + 3] = (uint8_t)i;
    auto mask = FlatMask(203, 121, 0);
    const uint32_t a = edited.Put(*picture), m = edited.Put(*mask);
    for (int i = 0; i < 40; ++i) {
        CHECK(edited.renderer.Show(document(i), {{L"a", a}, {L"m", m}}, &edited.why));
        edited.Draw(i * .1);
        // A dab, without another document: drawn at once.
        const RECT area{i * 4, i * 2, i * 4 + 37, i * 2 + 23};
        std::vector<uint8_t> dab(37 * 23, (uint8_t)(100 + i));
        for (int y = 0; y < 23; ++y) std::fill_n(&mask->bytes[(size_t)(area.top + y) * 203 + area.left], 37, (uint8_t)(100 + i));
        const auto before = edited.Draw(i * .1);
        CHECK(edited.renderer.FillPicture(m, area, dab.data(), dab.size(), &edited.why));
        CHECK(Furthest(edited.Draw(i * .1), before) > 0);
    }
    const uint32_t fa = fresh.Put(*picture), fm = fresh.Put(*mask);
    CHECK(fresh.renderer.Show(document(39), {{L"a", fa}, {L"m", fm}}, &fresh.why));
    CHECK(Furthest(edited.Draw(3.9), fresh.Draw(3.9)) <= 1);
    CHECK(Furthest(edited.Draw(4.2), fresh.Draw(4.2)) <= 1);
}

TEST(LiveSceneChangesWithoutAnotherRenderer) {
    if (!HasCard()) return;
    Draft draft;
    draft.store[L"red"] = Solid(100, 100, 0xFFFF0000);
    draft.store[L"blue"] = Solid(100, 100, 0xFF0000FF);
    const auto none = FlatMask(100, 100, 0), all = FlatMask(100, 100, 255);
    draft.store[L"none"] = none;
    draft.store[L"all"] = all;
    sd::State state;
    const std::string assets = "<image id=\"a\" file=\"a.png\"/><mask id=\"m\" file=\"m.png\"/><mask id=\"n\" file=\"n.png\"/>";
    state.document = Scene("<fill color=\"#FFFFFF\" depth=\"0\"/><layer source=\"a\" mask=\"m\"/><layer source=\"a\" x=\"100\" mask=\"n\"/>", assets);
    state.pixels = {{L"a", L"red"}, {L"m", L"none"}, {L"n", L"none"}};
    Live live;
    LiveFrame f;
    std::wstring why;
    CHECK(!live.Update(state, draft.source, &why) && live.Failed(&why));
    if (!live.Open(state, draft.source, 200, 100, &why)) { std::wprintf(L"    %s\n", why.c_str()); CHECK(false); return; }
    const DWORD pid = live.ProcessId();
    CHECK(draft.asked == 2);
    if (!Current(&live, &f)) { CHECK(false); return; }
    CHECK(f.width == 200 && f.height == 100 && At(f.bgra, 50, 50) == 0xFFFFFF && At(f.bgra, 150, 50) == 0xFFFFFF);
    // Painted ahead of a state, on one mask of two that hold the same pixels.
    std::vector<uint8_t> dab(40 * 40, 255);
    CHECK(live.PatchMask(L"m", {30, 30, 70, 70}, dab.data(), 40, &why));
    CHECK(Current(&live, &f) && At(f.bgra, 50, 50) == 0xFF0000 && At(f.bgra, 10, 10) == 0xFFFFFF && At(f.bgra, 150, 50) == 0xFFFFFF);
    // The state after it says what the mask holds: without the stroke, then with another one's.
    CHECK(live.Update(state, draft.source, &why));
    CHECK(Current(&live, &f) && At(f.bgra, 50, 50) == 0xFFFFFF);
    state.pixels[L"m"] = L"all";
    CHECK(live.Update(state, draft.source, &why));
    CHECK(Current(&live, &f) && At(f.bgra, 10, 10) == 0xFF0000 && At(f.bgra, 150, 50) == 0xFFFFFF);
    // Another picture, and only it is asked for.
    draft.asked = 0;
    state.pixels[L"a"] = L"blue";
    CHECK(live.Update(state, draft.source, &why) && draft.asked == 1);
    CHECK(Current(&live, &f) && At(f.bgra, 10, 10) == 0x0000FF);
    const LONG revision = live.Revision();
    CHECK(live.Update(state, draft.source, &why) && live.Revision() == revision && draft.asked == 1);
    // Refused: no pixels, the wrong pixels, a patch outside. The picture stands.
    const std::vector<uint8_t> stands = f.bgra;
    sd::State bad = state;
    bad.pixels.erase(L"a");
    CHECK(!live.Update(bad, draft.source, &why) && why.find(L"no pixels") != std::wstring::npos);
    bad.pixels[L"a"] = L"nowhere";
    CHECK(!live.Update(bad, draft.source, &why) && why.find(L"no pixels") != std::wstring::npos);
    bad.pixels[L"a"] = L"all";
    CHECK(!live.Update(bad, draft.source, &why));
    bad = state;
    bad.document = Scene("<hologram/>");
    CHECK(!live.Update(bad, draft.source, &why) && why.find(L"hologram") != std::wstring::npos);
    CHECK(!live.PatchMask(L"m", {90, 90, 101, 100}, dab.data(), 40, &why) && !live.PatchMask(L"a", {0, 0, 1, 1}, dab.data(), 40, &why));
    CHECK(Current(&live, &f, 1) && f.bgra == stands && live.Refused().empty());
    // Many states at once, none waited for: the last is what shows, whole pictures and all.
    for (int i = 0; i < 200; ++i) {
        const std::wstring name = L"p" + std::to_wstring(i);
        draft.store[name] = Solid(700 + i, 500, 0xFF000000 | (uint32_t)i << 8 | 255);
        state.pixels[L"a"] = name;
        state.document = Scene("<layer source=\"a\" x=\"" + std::to_string(i % 100) + "\" width=\"100\" height=\"100\"/>", "<image id=\"a\" file=\"a.png\"/>" + std::string(i % 2 ? "<mask id=\"m\" file=\"m.png\"/>" : ""));
        CHECK(live.Update(state, draft.source, &why));
    }
    CHECK(Current(&live, &f) && At(f.bgra, 150, 50) == (199u << 8 | 255) && At(f.bgra, 50, 50) == 0);
    CHECK(live.ProcessId() == pid);
    uint64_t pictures = 0;
    for (int i = 0; i < 300 && pictures != sd::VideoBytes(899, 500, sd::Format::Color) + sd::VideoBytes(100, 100, sd::Format::Mask); ++i, Sleep(10)) live.VideoMemory(&pictures);
    CHECK(pictures == sd::VideoBytes(899, 500, sd::Format::Color) + sd::VideoBytes(100, 100, sd::Format::Mask));
    // And it is there still, after the last frame looked at.
    CHECK(!live.Failed(&why));
}

// Opened aside, as the Editor's stage reopens its renderer: Open does not wait for the process, and what
// is changed before it runs is what it draws first.
TEST(LiveSceneOpenedAsideTakesWhatCameBeforeItRan) {
    if (!HasCard()) return;
    Draft draft;
    draft.store[L"red"] = Solid(100, 100, 0xFFFF0000);
    draft.store[L"none"] = FlatMask(100, 100, 0);
    sd::State state;
    state.document = Scene("<fill color=\"#FFFFFF\" depth=\"0\"/><layer source=\"a\" mask=\"m\"/>",
                           "<image id=\"a\" file=\"a.png\"/><mask id=\"m\" file=\"m.png\"/>");
    state.pixels = {{L"a", L"red"}, {L"m", L"none"}};
    Live live;
    std::wstring why;
    if (!live.Open(state, draft.source, 200, 100, &why, RenderQuality::High, true)) { std::wprintf(L"    %s\n", why.c_str()); CHECK(false); return; }
    CHECK(!live.Failed(&why));
    std::vector<uint8_t> dab(20 * 20, 255);
    CHECK(live.PatchMask(L"m", {40, 40, 60, 60}, dab.data(), 20, &why));
    LiveFrame f;
    if (!Current(&live, &f)) { CHECK(false); return; }
    CHECK(!live.Arriving() && live.ProcessId() != 0);
    CHECK(At(f.bgra, 50, 50) == 0xFF0000 && At(f.bgra, 10, 10) == 0xFFFFFF);
}

TEST(LiveSceneShowsWhatWasDraggedSinceTheFrameBefore) {
    if (!HasCard()) return;
    sd::State state;
    state.document = Scene("<fill color=\"#000000\"/>");
    Live live;
    std::wstring why;
    CHECK(live.Open(state, {}, 320, 160, &why));
    LiveFrame f;
    Inputs in;
    if (!Current(&live, &f)) { CHECK(false); return; }
    // A step of the pointer every few milliseconds, and a frame asked for after every eighth: it shows one of
    // those eight, not only what there was when the frame before it was asked for.
    int since = 0, given = 0;
    LONG before = live.Revision();
    for (int frame = 0; frame < 40; ++frame) {
        for (int i = 0; i < 8; ++i) {
            state.document = Scene("<fill color=\"#000000\" x=\"" + std::to_string(frame * 8 + i) + "\"/>");
            CHECK(live.Update(state, {}, &why));
            Sleep(3);
        }
        in.data.time = frame + 1;
        if (live.Frame(in, false, &f, &why)) ++given, since += f.revision > before;
        before = live.Revision();
    }
    std::printf("    %d of %d frames show a step made since the frame before\n", since, given);
    CHECK(given >= 30 && since * 2 > given);
}

TEST(LiveSceneSaysWhenItsRendererIsGone) {
    if (!HasCard()) return;
    Draft draft;
    sd::State state;
    state.document = Scene("<fill color=\"#FF0000\"/>");
    std::wstring why;
    LiveFrame f;
    for (const bool killed : {true, false}) {
        Live live;
        if (!live.Open(state, draft.source, 200, 100, &why) || !Current(&live, &f)) { CHECK(false); return; }
        const HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, live.ProcessId());
        CHECK(process != nullptr);
        if (!process) return;
        if (killed) TerminateProcess(process, 1);
        else ForThreads(live.ProcessId(), SuspendThread);
        const ULONGLONG start = GetTickCount64();
        ULONGLONG longest = 0;
        int i = 0;
        while (!live.Failed(&why) && GetTickCount64() - start < 40000) {
            const ULONGLONG call = GetTickCount64();
            sd::State next;
            next.document = Scene("<fill color=\"#00FF00\" x=\"" + std::to_string(++i % 100) + "\"/>");
            live.Update(next, draft.source, nullptr);
            live.Frame({}, true, &f, nullptr);
            longest = std::max(longest, GetTickCount64() - call);
            Sleep(5);
        }
        const ULONGLONG took = GetTickCount64() - start;
        CHECK(live.Failed(&why) && !why.empty() && !live.Update(state, draft.source, &why));
        std::printf("  %s: told after %llu ms, longest call %llu ms\n", killed ? "ended" : "stopped", took, longest);
        CHECK(took < (killed ? 2000u : 30000u) && longest < 1500);
        if (!killed) TerminateProcess(process, 1);
        CloseHandle(process);
    }
}

// A process whose job has no memory left does not only fail to make textures: a thread whose stack
// cannot grow ends it, as a stack overflow (0xC00000FD) after a few KiB. So the limits on a scene's
// pictures must leave it room, at their largest.
TEST(LiveSceneHasRoomToChangeEverythingAtItsLargest) {
    if (!HasCard() || !HasMemory(6ull << 30)) return;
    Draft draft;
    const auto one = Solid(8192, 4608, 0xFFFF0000), other = Solid(8192, 4608, 0xFF0000FF);
    const uint64_t each = sd::VideoBytes(8192, 4608, sd::Format::Color);
    const int count = (int)(sd::kMaxVideoBytes / each);
    const auto state = [&](int turn, int pictures) {
        sd::State st;
        std::string assets, nodes;
        for (int i = 0; i < pictures; ++i) {
            const std::string id = "p" + std::to_string(i);
            const std::wstring name = std::to_wstring(turn) + L"-" + std::to_wstring(i);
            assets += "<image id=\"" + id + "\" file=\"" + id + ".png\"/>";
            nodes += "<layer source=\"" + id + "\" x=\"" + std::to_string(i * 10) + "\" width=\"150\"><effect type=\"glow\"/></layer>";
            st.pixels[FromUtf8(id)] = name;
            draft.store[name] = turn % 2 ? other : one;
        }
        st.document = Scene(nodes, assets);
        return st;
    };
    Live live;
    LiveFrame f;
    std::wstring why;
    // One too many is refused, and those after it are not read.
    int read = 0;
    bool refused_ = false;
    const sd::Source counted = [&](const std::wstring &name) { return ++read, draft.source(name); };
    CHECK(!live.Open(state(0, count + 4), counted, 2560, 1440, &why, RenderQuality::High, false, &refused_) && why.find(L"video memory") != std::wstring::npos);
    CHECK(read == count + 1 && refused_);
    if (!live.Open(state(0, count), draft.source, 2560, 1440, &why) || !Current(&live, &f)) { CHECK(false); return; }
    const DWORD pid = live.ProcessId();
    for (int turn = 1; turn <= 8; ++turn) {
        CHECK(live.Update(state(turn, count), draft.source, &why));
        // Every other one follows the one before it without waiting for it.
        if (turn % 2 == 0 && !Current(&live, &f)) break;
    }
    const double peak = PeakMemory(pid);
    std::printf("  %d pictures of 8192 x 4608: at most %.0f MB of %llu\n", count, peak, ipc::kLiveMemory >> 20);
    const std::wstring refused = live.Refused();
    if (live.Failed(&why) || !refused.empty()) std::wprintf(L"    %s %s\n", why.c_str(), refused.c_str());
    CHECK(!live.Failed(&why) && refused.empty() && f.current && live.ProcessId() == pid);
    CHECK(peak < (ipc::kLiveMemory >> 20) * .9);
}

TEST(SceneOfTheLargestTexturesHasRoom) {
    if (!HasCard() || !HasMemory(4ull << 30)) return;
    ComPtr<ID3D11Device> device;
    std::wstring why;
    CHECK(Device(&device, &why));
    // Textures as the library keeps them, as many as a scene may bring: three as large as they get on
    // a wide picture, and one that fills what is left.
    std::string assets, nodes;
    Files files(1);
    uint64_t total = 0;
    for (const uint32_t height : {4608u, 4608u, 4608u, 2560u}) {
        texture::Info info;
        info.format = texture::Format::Rgba8;
        info.width = info.usedWidth = 8192;
        info.height = info.usedHeight = height;
        const auto layout = texture::Layout(info);
        std::vector<uint8_t> file = texture::Header(info);
        file.resize(layout.back().offset + layout.back().bytes, 255);
        total += layout.back().bytes;
        const std::string id = "p" + std::to_string(files.size());
        assets += "<image id=\"" + id + "\" file=\"textures/" + id + ".tex\" exact=\"true\"/>";
        nodes += "<layer source=\"" + id + "\" x=\"" + std::to_string(files.size() * 10) + "\" width=\"150\"><effect type=\"glow\"/></layer>";
        files.push_back({L"textures/" + FromUtf8(id) + L".tex", std::move(file)});
    }
    CHECK(total == scenegraph::kMaxTextureBytes);
    const std::string xml = Scene(nodes, assets);
    files[0] = {L"scene.xml", {xml.begin(), xml.end()}};
    Host host;
    Options options;
    options.tier = {true, 60, 1};
    if (!host.Start(device.Get(), files, 3840, 2160, options, &why)) { std::wprintf(L"    %s\n", why.c_str()); CHECK(false); return; }
    Inputs in;
    int frames = 0;
    for (const ULONGLONG end = GetTickCount64() + 20000; frames < 30 && GetTickCount64() < end && !host.Failed(&why);) {
        in.data.time += .016;
        host.SetRunning(true, in, 60, true);
        frames += host.Poll();
        Sleep(5);
    }
    const double peak = PeakMemory(host.ProcessId());
    std::printf("  %llu MB of textures: %d frames, at most %.0f MB of 1024\n", total >> 20, frames, peak);
    if (host.Failed(&why)) std::wprintf(L"    %s\n", why.c_str());
    CHECK(frames == 30 && !host.Failed(&why) && peak < 1024 * .9);
}
