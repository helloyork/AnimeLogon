// scene_preview --live: a scene changed while the sandboxed renderer draws it (scenelive.h), as a
// script says, without the settings app. It prints what happened and judges nothing. Usage and the
// script's lines are in kUsage below.
#include "scene_live.h"
#include <windows.h>
#include <mmsystem.h>
#include <psapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include "animelogon/image.h"
#include "animelogon/scenelive.h"
#include "animelogon/text.h"
#include "animelogon/xml.h"
using namespace animelogon;
using Microsoft::WRL::ComPtr;
namespace sd = animelogon::scenedraft;
namespace fs = std::filesystem;
namespace {
const wchar_t kUsage[] =
    L"usage: scene_preview --live <script.txt> <output directory> [--width N] [--height N]\n"
    L"A script is lines of:\n"
    L"  open <folder>            a package folder: scene.xml, its pictures and masks (PNG, JPEG)\n"
    L"  open generated <w> <h>   a made-up draft w x h: a background, a cut-out figure 'hero' whose hair\n"
    L"                           moves and is coloured where the mask 'hair' lets it, and two marks\n"
    L"  play on|off              whether the scene's time runs (on from the start)\n"
    L"  time <seconds>           the moment shown while it does not\n"
    L"  wait <ms>\n"
    L"  run <n> at <rate>: <change>; <change>...   n times, `rate` a second, each of\n"
    L"      set <id> <attribute> <from> [to]   on the node, effect or bone of that id, evenly to `to`; a bone's\n"
    L"                            sway as sway.<attribute>\n"
    L"      mark                  the two marks of a generated draft take the colour of this turn's number\n"
    L"      paint <mask> <size>   a round dab on the mask, along a path, sent as a patch alone\n"
    L"      settle <mask>         the mask as painted so far becomes part of the draft's state\n"
    L"      replace <image>       the picture is given other pixels of the same size\n"
    L"  document <file>          the document becomes the file's; it may well be refused\n"
    L"  refuse unknown|pixels|nodes   a document with an unknown element, an image with no pixels, 65 nodes\n"
    L"  save <name.png>          the frame that shows everything so far\n"
    L"  record <n>               from here on every nth frame is kept, small, and written to frames\\\n"
    L"  compare                  the frame now against one of a new renderer opened on the same state\n"
    L"  memory <label>           the renderer's video memory, after a second and a half of rest\n"
    L"  report <label>           the delays and the checks of the frames since the last report\n"
    L"  kill                     ends the renderer's process, and waits to be told it failed\n";

struct Stop { std::wstring why; };
[[noreturn]] void Refuse(const std::wstring &why) { throw Stop{why}; }

double Now() {
    static const double frequency = [] { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return (double)f.QuadPart; }();
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000 / frequency;
}

std::vector<uint8_t> ReadAll(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) Refuse(L"cannot read " + path.wstring());
    return {std::istreambuf_iterator<char>(in), {}};
}

// A picture's pixels as a draft holds them.
sd::PixelsRef Decode(const fs::path &path, sd::Format format) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT w = 0, h = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || w > (UINT)sd::kMaxSide || h > (UINT)sd::kMaxSide ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        Refuse(L"cannot decode " + path.wstring());
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    if (FAILED(converter->CopyPixels(nullptr, w * 4, (UINT)bgra.size(), bgra.data()))) Refuse(L"cannot decode " + path.wstring());
    auto p = std::make_shared<sd::Pixels>();
    p->format = format;
    p->width = (int)w; p->height = (int)h;
    if (format == sd::Format::Color) p->bytes = std::move(bgra);
    else {
        // How strongly a mask lets through: its brightness times its alpha, as the importer reads it.
        p->bytes.resize((size_t)w * h);
        for (size_t i = 0; i < p->bytes.size(); ++i) {
            const uint8_t *q = &bgra[i * 4];
            p->bytes[i] = (uint8_t)(((q[0] + q[1] + q[2]) * q[3] + 382) / 765);
        }
    }
    return p;
}

std::wstring Difference(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
    if (a.size() != b.size()) return L"of different sizes";
    int most = 0;
    size_t differ = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const int d = std::abs(a[i] - b[i]);
        most = std::max(most, d);
        differ += d != 0;
    }
    return Format(L"largest difference %d/255, %zu of %zu values differ", most, differ, a.size());
}

struct Samples {
    std::vector<double> ms;
    void Print(const wchar_t *what) {
        if (ms.empty()) return;
        std::sort(ms.begin(), ms.end());
        const auto at = [&](double share) { return ms[std::min(ms.size() - 1, (size_t)std::ceil(ms.size() * share))]; };
        std::wprintf(L"  %-34s %5zu   median %6.1f   p95 %6.1f   worst %6.1f ms\n", what, ms.size(), at(.5), at(.95), ms.back());
        ms.clear();
    }
};

class Session {
public:
    Session(const fs::path &output, int width, int height) : output_(output), width_(width), height_(height) {}

    void Run(const fs::path &script) {
        std::ifstream in(script);
        if (!in) Refuse(L"cannot read " + script.wstring());
        base_ = script.parent_path();
        std::string line;
        for (int n = 1; std::getline(in, line); ++n) {
            if (const size_t hash = line.find('#'); hash != std::string::npos) line.resize(hash);
            std::wistringstream words(FromUtf8(line));
            std::wstring word;
            if (!(words >> word)) continue;
            std::wprintf(L"%s\n", FromUtf8(line).c_str());
            if (!Line(word, words)) Refuse(Format(L"line %d cannot be read", n));
        }
        // What was recorded, once nothing is being timed any more.
        if (!recorded_.empty()) fs::create_directories(output_ / L"frames");
        for (size_t i = 0; i < recorded_.size(); ++i)
            Png(output_ / L"frames" / Format(L"%06zu-r%ld.png", i, recorded_[i].revision), recorded_[i]);
        if (!recorded_.empty()) std::wprintf(L"wrote %zu recorded frames\n", recorded_.size());
    }

private:
    struct Change { std::wstring what, id, attribute; double from = 0, to = 0; bool text = false; std::wstring value; };

    bool Line(const std::wstring &word, std::wistringstream &in) {
        std::wstring a;
        if (word == L"open") {
            if (!(in >> a)) return false;
            if (a == L"generated") {
                int w = 0, h = 0;
                if (!(in >> w >> h) || w < 64 || h < 64 || w > sd::kMaxSide || h > sd::kMaxSide) return false;
                Generate(w, h);
            } else Load(base_ / a);
            Open();
            return true;
        }
        if (word == L"play") { if (!(in >> a)) return false; playing_ = a == L"on"; return true; }
        if (word == L"time") { playing_ = false; return (bool)(in >> time_); }
        if (word == L"wait") { double ms = 0; if (!(in >> ms)) return false; Spin(Now() + ms); return true; }
        if (word == L"run") return RunChanges(in);
        if (word == L"document") {
            if (!(in >> a)) return false;
            const auto bytes = ReadAll(base_ / a);
            Offer(std::string(bytes.begin(), bytes.end()), state_.pixels);
            return true;
        }
        if (word == L"refuse") {
            if (!(in >> a)) return false;
            std::string text = state_.document;
            const size_t end = text.rfind("</scene>");
            if (a == L"unknown") text.insert(end, "<hologram/>");
            else if (a == L"nodes") { for (int i = 0; i < 65; ++i) text.insert(end, "<fill width=\"1\" height=\"1\"/>"); }
            else if (a == L"pixels") text.insert(text.find("<assets>") + 8, "<image id=\"nowhere\" file=\"nowhere.png\"/>");
            else return false;
            Offer(text, state_.pixels);
            return true;
        }
        if (word == L"save") {
            if (!(in >> a)) return false;
            Settled();
            Png(output_ / a, last_);
            return true;
        }
        if (word == L"record") return (bool)(in >> every_);
        if (word == L"compare") { Compare(); return true; }
        if (word == L"memory") {
            std::getline(in, a);
            Settled();
            Spin(Now() + 1500);
            uint64_t pictures = 0;
            const uint64_t used = live_->VideoMemory(&pictures);
            PROCESS_MEMORY_COUNTERS_EX memory{};
            if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid_)) {
                GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof(memory));
                CloseHandle(h);
            }
            std::wprintf(L"  video memory of the renderer%s: %.1f MB, of it pictures and masks %.1f MB; its private memory %.1f MB, at most %.1f MB\n",
                         a.c_str(), used / 1048576.0, pictures / 1048576.0, memory.PrivateUsage / 1048576.0, memory.PeakPagefileUsage / 1048576.0);
            return true;
        }
        if (word == L"report") { std::getline(in, a); Settled(); Report(); return true; }
        if (word == L"kill") { Kill(); return true; }
        return false;
    }

    // --- The draft -------------------------------------------------------------------------------
    std::wstring Keep(sd::PixelsRef p) {
        // Names only have to differ where pixels do. A count does that without the time a hash of them
        // takes, which the settings app spends outside what is timed here.
        const std::wstring name = Format(L"%064d", ++names_);
        store_[name] = std::move(p);
        return name;
    }
    void Load(const fs::path &folder) {
        const auto xml = ReadAll(folder / L"scene.xml");
        scenegraph::Document d;
        std::wstring why;
        state_ = {};
        state_.document.assign(xml.begin(), xml.end());
        if (!scenegraph::Parse(state_.document, scenegraph::Mode::Package, &d, &why)) Refuse(why);
        for (const auto &a : d.assets)
            if (a.kind == scenegraph::AssetKind::Image || a.kind == scenegraph::AssetKind::Mask)
                state_.pixels[a.id] = Keep(Decode(folder / a.files[0], a.kind == scenegraph::AssetKind::Mask ? sd::Format::Mask : sd::Format::Color));
            else if (a.kind == scenegraph::AssetKind::Rig) {
                auto p = std::make_shared<sd::Pixels>();
                p->format = sd::Format::Rig;
                p->bytes = ReadAll(folder / a.files[0]);
                p->width = (int)p->bytes.size(); p->height = 1;
                state_.pixels[a.id] = Keep(std::move(p));
            }
    }
    // No pixel of the background or the figure is near black, so that a black part of a frame is one
    // that was not drawn.
    static sd::PixelsRef Background(int w, int h, int turn) {
        auto p = std::make_shared<sd::Pixels>();
        p->width = w; p->height = h;
        p->bytes.resize((size_t)w * h * 4);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                uint8_t *q = &p->bytes[((size_t)y * w + x) * 4];
                const int check = (((x * 16 / w) + (y * 9 / h) + turn) & 1) * 24;
                q[0] = (uint8_t)(120 + 100 * y / h - check); q[1] = (uint8_t)(90 + 80 * x / w + check); q[2] = (uint8_t)(70 + (turn * 37) % 100); q[3] = 255;
            }
        return p;
    }
    static sd::PixelsRef Figure(int w, int h, int turn) {
        auto p = std::make_shared<sd::Pixels>();
        p->width = w; p->height = h;
        p->bytes.assign((size_t)w * h * 4, 0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                // An ellipse with a soft edge.
                const double dx = (x - w / 2.0) / (w / 2.0), dy = (y - h / 2.0) / (h / 2.0), r = std::sqrt(dx * dx + dy * dy);
                const double a = std::clamp((1 - r) * 12, 0.0, 1.0);
                if (a <= 0) continue;
                uint8_t *q = &p->bytes[((size_t)y * w + x) * 4];
                const int stripe = (x / std::max(1, w / 24)) & 1 ? 40 : 0;
                q[0] = (uint8_t)(150 + stripe); q[1] = (uint8_t)(170 + stripe); q[2] = (uint8_t)(200 + (turn * 11) % 40); q[3] = (uint8_t)std::lround(a * 255);
            }
        return p;
    }
    void Generate(int w, int h) {
        const int hw = w * 2 / 5, hh = h * 9 / 10;
        auto hair = std::make_shared<sd::Pixels>();
        hair->format = sd::Format::Mask;
        hair->width = w; hair->height = h;  // as large as the whole picture
        hair->bytes.assign((size_t)w * h, 0);
        state_ = {};
        state_.pixels[L"back"] = Keep(Background(w, h, 0));
        state_.pixels[L"hero"] = Keep(Figure(hw, hh, 0));
        state_.pixels[L"hair"] = Keep(hair);
        const int mark = std::max(16, h / 27);
        state_.document = ToUtf8(Format(
            L"<scene format=\"2\" name=\"Live\" width=\"%d\" height=\"%d\">"
            L"<assets><image id=\"back\" file=\"back.png\"/><image id=\"hero\" file=\"hero.png\"/><mask id=\"hair\" file=\"hair.png\"/></assets>"
            L"<layer id=\"back\" source=\"back\" full=\"true\" depth=\"0\"/>"
            L"<layer id=\"hero\" source=\"hero\" x=\"%d\" y=\"%d\" depth=\"0\">"
            L"<effect id=\"sway\" type=\"bend\" mask=\"hair\" strength=\"0.4\"/><effect id=\"dye\" type=\"tint\" mask=\"hair\" color=\"#FF70B0\"/></layer>"
            L"<fill id=\"mark-top\" width=\"%d\" height=\"%d\" color=\"#400000\" depth=\"0\"/>"
            L"<fill id=\"mark-bottom\" x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\" color=\"#400000\" depth=\"0\"/></scene>",
            w, h, w * 3 / 10, h / 20, mark, mark, w - mark, h - mark, mark, mark));
        marks_ = true;
    }

    sd::Source Source() {
        return [this](const std::wstring &name) {
            const auto it = store_.find(name);
            return it == store_.end() ? nullptr : it->second;
        };
    }

    void Open() {
        live_ = std::make_unique<scene::Live>();
        std::wstring why;
        began_ = Now();
        if (!live_->Open(state_, Source(), width_, height_, &why)) Refuse(why);
        pid_ = live_->ProcessId();
        ticks_.clear();
        ticks_[live_->Revision()] = 0;
        Settled();
        std::wprintf(L"  renderer %lu, first frame after %.0f ms\n", pid_, Now() - began_);
        documents_.ms.clear(); patches_.ms.clear(); calls_.ms.clear(); frames_.ms.clear();
        seen_ = 0;
    }
    // Offers a document that may be refused: what it says, and that the picture and the session stand.
    void Offer(const std::string &document, const std::map<std::wstring, std::wstring> &pixels) {
        Settled();
        const std::vector<uint8_t> before = last_.bgra;
        sd::State next{document, pixels};
        std::wstring why;
        const bool taken = live_->Update(next, Source(), &why);
        if (taken) state_ = next;
        Spin(Now() + 200);
        Inputs(true);
        Settled();
        std::wprintf(L"  %s%s; the picture before and after: %s; renderer %lu %s\n", taken ? L"taken" : L"refused: ", taken ? L"" : why.c_str(),
                     Difference(before, last_.bgra).c_str(), live_->ProcessId(), live_->Failed(nullptr) ? L"failed" : L"runs");
    }

    // --- Changes ---------------------------------------------------------------------------------
    static xml::Element *Find(xml::Element *e, const std::wstring &id) {
        for (auto &c : e->children) {
            if (c.name != L"assets") {
                if (const auto *own = c.Find(L"id"); own && *own == id) return &c;
                if (auto *found = Find(&c, id)) return found;
            }
        }
        return nullptr;
    }
    static void Set(xml::Element *root, const std::wstring &id, const std::wstring &attribute, const std::wstring &value) {
        xml::Element *e = Find(root, id);
        if (!e) Refuse(L"the document has no " + id);
        std::wstring name = attribute;
        if (name.rfind(L"sway.", 0) == 0) {
            name.erase(0, 5);
            const auto sway = std::find_if(e->children.begin(), e->children.end(), [](const xml::Element &c) { return c.name == L"sway"; });
            if (sway == e->children.end()) Refuse(id + L" has no sway");
            e = &*sway;
        }
        for (auto &[k, v] : e->attributes) if (k == name) { v = value; return; }
        e->attributes.push_back({name, value});
    }
    bool RunChanges(std::wistringstream &in) {
        int count = 0; double rate = 0; std::wstring at, rest;
        if (!(in >> count >> at >> rate) || at != L"at" || count < 1 || rate <= 0 || !std::getline(in, rest)) return false;
        const size_t colon = rest.find(L':');
        if (colon == std::wstring::npos) return false;
        std::vector<Change> changes;
        std::wistringstream list(rest.substr(colon + 1));
        for (std::wstring one; std::getline(list, one, L';');) {
            std::wistringstream words(one);
            Change c;
            if (!(words >> c.what)) continue;
            if (c.what == L"set") {
                std::wstring from, to;
                if (!(words >> c.id >> c.attribute >> from)) return false;
                if (words >> to) { c.from = wcstod(from.c_str(), nullptr); c.to = wcstod(to.c_str(), nullptr); }
                else { c.text = true; c.value = from; }
            } else if (c.what == L"paint") { if (!(words >> c.id >> c.from)) return false; }
            else if (c.what == L"settle" || c.what == L"replace") { if (!(words >> c.id)) return false; }
            else if (c.what != L"mark") return false;
            changes.push_back(c);
        }
        const double start = Now();
        for (int i = 0; i < count; ++i) {
            Spin(start + i * 1000 / rate);
            ++turn_;
            One(changes, count > 1 ? (double)i / (count - 1) : 1);
        }
        std::wprintf(L"  %d turns in %.2f s, renderer %lu\n", count, (Now() - start) / 1000, live_->ProcessId());
        return true;
    }
    void One(const std::vector<Change> &changes, double along) {
        std::wstring why;
        xml::Element root;
        bool read = false, update = false;
        const auto document = [&]() -> xml::Element * {
            // As deep as a scene may be: a key of a bone of a layer in groups.
            xml::Limits limits;
            limits.bytes = scenegraph::kMaxTextBytes;
            limits.depth = 10;
            limits.elements = 4096;
            if (!read && !xml::Parse(state_.document, &root, &why, limits)) Refuse(why);
            read = update = true;
            return &root;
        };
        for (const Change &c : changes) {
            if (c.what == L"set") Set(document(), c.id, c.attribute, c.text ? c.value : Format(L"%.4f", c.from + (c.to - c.from) * along));
            else if (c.what == L"mark") {
                for (const wchar_t *id : {L"mark-top", L"mark-bottom"}) Set(document(), id, L"color", Format(L"#%06X", Colour(turn_)));
            } else if (c.what == L"replace") {
                const auto was = store_.at(state_.pixels.at(c.id));
                store_.erase(state_.pixels.at(c.id));
                state_.pixels[c.id] = Keep(c.id == L"hero" ? Figure(was->width, was->height, turn_) : Background(was->width, was->height, turn_));
                update = true;
            } else if (c.what == L"settle") {
                const auto it = painted_.find(c.id);
                if (it == painted_.end()) continue;
                store_.erase(state_.pixels.at(c.id));
                state_.pixels[c.id] = Keep(std::make_shared<sd::Pixels>(*it->second));
                update = true;
            }
        }
        if (update) {
            if (read) state_.document = xml::Write(root);
            const double t = Now();
            if (!live_->Update(state_, Source(), &why)) Refuse(L"an update was refused: " + why);
            calls_.ms.push_back(Now() - t);
            waiting_.push_back({live_->Revision(), t, true});
            // Which turn's mark a frame of this update shows.
            ticks_[live_->Revision()] = MarkOf();
        }
        for (const Change &c : changes) if (c.what == L"paint") Paint(c.id, (int)c.from);
    }
    void Paint(const std::wstring &mask, int size) {
        auto &p = painted_[mask];
        if (!p) p = std::make_shared<sd::Pixels>(*store_.at(state_.pixels.at(mask)));
        // Round and round, inwards.
        const double a = turn_ * .07, r = .42 - .0006 * (turn_ % 600);
        const int cx = (int)(p->width * (.5 + r * std::cos(a))), cy = (int)(p->height * (.5 + r * std::sin(a)));
        RECT area{std::max(0, cx - size / 2), std::max(0, cy - size / 2), std::min(p->width, cx + size / 2), std::min(p->height, cy + size / 2)};
        if (area.right <= area.left || area.bottom <= area.top) return;
        for (int y = area.top; y < area.bottom; ++y)
            for (int x = area.left; x < area.right; ++x) {
                const double d = std::hypot(x - cx, y - cy) / (size / 2.0);
                uint8_t &v = p->bytes[(size_t)y * p->width + x];
                v = std::max(v, (uint8_t)std::lround(255 * std::clamp((1 - d) * 3, 0.0, 1.0)));
            }
        std::wstring why;
        const double t = Now();
        if (!live_->PatchMask(mask, area, p->bytes.data() + (size_t)area.top * p->width + area.left, (size_t)p->width, &why)) Refuse(why);
        calls_.ms.push_back(Now() - t);
        waiting_.push_back({live_->Revision(), t, false});
    }
    static uint32_t Colour(int turn) { return 0x400000u | ((uint32_t)(turn % 4096) >> 6 << 10) | ((uint32_t)(turn % 64) << 2); }
    // The turn the document's marks show now.
    uint32_t MarkOf() {
        const size_t at = state_.document.find("mark-top");
        const size_t color = at == std::string::npos ? at : state_.document.find("color=\"#", at);
        return color == std::string::npos ? 0 : (uint32_t)strtoul(state_.document.substr(color + 8, 6).c_str(), nullptr, 16);
    }

    // --- Frames ----------------------------------------------------------------------------------
    void Inputs(bool again) {
        // Another frame of the same moment is drawn for an input no draft here reads.
        if (again) inputs_.data.progress = inputs_.data.progress == .5 ? .25 : .5;
        inputs_.data.time = playing_ ? (Now() - began_) / 1000 : time_;
    }
    bool Step() {
        std::wstring why;
        Inputs(false);
        const double t = Now();
        const bool got = live_->Frame(inputs_, playing_, &last_, &why);
        const double took = Now() - t;
        calls_.ms.push_back(took);
        if (!got) {
            if (live_->Failed(&why)) Refuse(L"the renderer failed: " + why);
            if (const std::wstring refused = live_->Refused(); !refused.empty()) std::wprintf(L"  the renderer refused an update: %s\n", refused.c_str());
            return false;
        }
        frames_.ms.push_back(took);
        for (auto it = waiting_.begin(); it != waiting_.end();) {
            if (it->revision > last_.revision) { ++it; continue; }
            (it->document ? documents_ : patches_).ms.push_back(Now() - it->at);
            it = waiting_.erase(it);
        }
        Check();
        if (every_ && seen_ % every_ == 0) {
            scene::LiveFrame thumb;
            const int k = std::max(1, last_.width / 480);
            thumb.width = last_.width / k; thumb.height = last_.height / k; thumb.revision = last_.revision;
            thumb.bgra.resize((size_t)thumb.width * thumb.height * 4);
            for (int y = 0; y < thumb.height; ++y)
                for (int x = 0; x < thumb.width; ++x)
                    memcpy(&thumb.bgra[((size_t)y * thumb.width + x) * 4], &last_.bgra[((size_t)y * k * last_.width + (size_t)x * k) * 4], 4);
            recorded_.push_back(std::move(thumb));
        }
        ++seen_;
        return true;
    }
    uint32_t Pixel(double x, double y) const {
        const uint8_t *p = &last_.bgra[((size_t)(y * last_.height) * last_.width + (size_t)(x * last_.width)) * 4];
        return (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
    }
    // Looks over a frame: points that are black, where nothing in a generated draft is; the two marks,
    // in opposite corners, showing two updates at once; and marks that are not those of the update the
    // frame says it shows.
    void Check() {
        bool black = last_.bgra.empty();
        for (int y = 0; y < 36 && !black; ++y)
            for (int x = 0; x < 64; ++x) {
                const uint32_t c = Pixel((x + .5) / 64, (y + .5) / 36);
                if ((c >> 16) < 24 && (c >> 8 & 255) < 24 && (c & 255) < 24) { black = true; break; }
            }
        black_ += black;
        if (last_.revision < newest_) ++backwards_;
        newest_ = std::max(newest_, last_.revision);
        if (!marks_) return;
        const double inset = .25 / 27;
        const uint32_t top = Pixel(inset * 9 / 16, inset), bottom = Pixel(1 - inset * 9 / 16, 1 - inset);
        torn_ += top != bottom;
        auto it = ticks_.upper_bound(last_.revision);
        if (it != ticks_.begin() && std::prev(it)->second && std::prev(it)->second != top) ++wrong_;
    }
    void Spin(double until) {
        // Once at least: turns that take longer than they should still let frames through.
        do {
            Step();
            if (until - Now() > 1) Sleep(1);
        } while (Now() < until);
    }
    void Settled() {
        const double limit = Now() + 30000;
        const bool played = playing_;
        // Time stands while the frame that shows everything is awaited.
        if (playing_) { time_ = (Now() - began_) / 1000; playing_ = false; }
        Inputs(true);
        do {
            if (!Step()) Sleep(1);
            if (Now() > limit) Refuse(L"no frame in 30 s");
        } while (!last_.current || last_.revision != live_->Revision());
        playing_ = played;
    }
    void Report() {
        std::wprintf(L"  %ld frames: %d with black parts, %d torn, %d of another update than they say, %d older than the one before\n",
                     seen_, black_, torn_, wrong_, backwards_);
        documents_.Print(L"document update to frame");
        patches_.Print(L"mask patch to frame");
        frames_.Print(L"calls of Frame that gave one");
        calls_.Print(L"all calls");
        seen_ = 0; black_ = torn_ = wrong_ = backwards_ = 0;
    }
    void Compare() {
        // What was painted is part of the state compared.
        for (const auto &[mask, p] : painted_) state_.pixels[mask] = Keep(std::make_shared<sd::Pixels>(*p));
        std::wstring why;
        if (!live_->Update(state_, Source(), &why)) Refuse(why);
        ticks_[live_->Revision()] = MarkOf();
        playing_ = false;
        Settled();
        const scene::LiveFrame here = last_;
        scene::Live fresh;
        scene::LiveFrame other;
        if (!fresh.Open(state_, Source(), width_, height_, &why)) Refuse(why);
        for (const double limit = Now() + 30000; !other.current;) {
            if (!fresh.Frame(inputs_, false, &other, &why)) Sleep(1);
            if (fresh.Failed(&why) || Now() > limit) Refuse(L"the second renderer gave no frame: " + why);
        }
        Png(output_ / L"compare-live.png", here);
        Png(output_ / L"compare-fresh.png", other);
        std::wprintf(L"  renderer %lu after every change against %lu opened on the same state, %dx%d: %s\n",
                     live_->ProcessId(), fresh.ProcessId(), here.width, here.height, Difference(here.bgra, other.bgra).c_str());
    }
    void Kill() {
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid_);
        if (!h) Refuse(L"the renderer's process cannot be opened");
        // In the middle of changes: one more is on its way, and others follow.
        std::wstring why;
        const double t = Now();
        TerminateProcess(h, 1);
        CloseHandle(h);
        double longest = 0;
        for (int i = 0;; ++i) {
            const double c = Now();
            const bool failed = live_->Failed(&why);
            sd::State next = state_;
            next.document += std::string((size_t)(i % 3), '\n');
            live_->Update(next, Source(), nullptr);
            live_->Frame(inputs_, true, &last_, nullptr);
            longest = std::max(longest, Now() - c);
            if (failed) break;
            if (Now() - t > 30000) Refuse(L"not told within 30 s");
            Sleep(1);
        }
        std::wprintf(L"  Failed said so after %.1f ms: %s; longest call meanwhile %.1f ms\n", Now() - t, why.c_str(), longest);
        const double c = Now();
        live_.reset();
        std::wprintf(L"  closed in %.1f ms\n", Now() - c);
    }
    void Png(const fs::path &path, const scene::LiveFrame &f) {
        std::vector<uint8_t> png;
        std::wstring why;
        if (!image::EncodePng(f.width, f.height, f.bgra.data(), f.bgra.size(), &png, &why)) Refuse(why);
        std::ofstream(path, std::ios::binary).write((const char *)png.data(), (std::streamsize)png.size());
    }

    struct Waiting { LONG revision; double at; bool document; };
    fs::path output_, base_;
    int width_, height_;
    sd::State state_;
    std::map<std::wstring, sd::PixelsRef> store_;
    std::map<std::wstring, std::shared_ptr<sd::Pixels>> painted_;
    std::unique_ptr<scene::Live> live_;
    DWORD pid_ = 0;
    scene::Inputs inputs_;
    scene::LiveFrame last_;
    std::vector<Waiting> waiting_;
    std::map<LONG, uint32_t> ticks_;
    std::vector<scene::LiveFrame> recorded_;
    Samples documents_, patches_, frames_, calls_;
    bool playing_ = true, marks_ = false;
    double time_ = 0, began_ = 0;
    int names_ = 0, turn_ = 0, black_ = 0, torn_ = 0, wrong_ = 0, backwards_ = 0;
    long seen_ = 0, every_ = 0;
    LONG newest_ = 0;
};
}  // namespace

int SceneLive(int argc, wchar_t **argv) {
    int width = 1920, height = 1080;
    if (argc < 4) { std::fwprintf(stderr, L"%s", kUsage); return 2; }
    for (int i = 4; i + 1 < argc; i += 2) {
        const std::wstring option = argv[i];
        const int n = _wtoi(argv[i + 1]);
        if (option == L"--width" && n >= 16 && n <= 7680) width = n;
        else if (option == L"--height" && n >= 16 && n <= 4320) height = n;
        else { std::fwprintf(stderr, L"%s", kUsage); return 2; }
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    timeBeginPeriod(1);
    int result = 0;
    try {
        const fs::path output = fs::absolute(argv[3]);
        fs::create_directories(output);
        Session(output, width, height).Run(fs::absolute(argv[2]));
    } catch (const Stop &stop) {
        std::fwprintf(stderr, L"stopped: %s\n", stop.why.c_str());
        result = 1;
    } catch (const fs::filesystem_error &) {
        std::fwprintf(stderr, L"stopped: the output directory cannot be written\n");
        result = 1;
    }
    timeEndPeriod(1);
    CoUninitialize();
    return result;
}
