#include "webimport.h"

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <map>

#include "animelogon/autocolor.h"
#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/gpu.h"
#include "animelogon/i18n.h"
#include "animelogon/image.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "animelogon/webhost.h"
#include "animelogon/webpak.h"

#include "json.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;
namespace ws = animelogon::websettings;

namespace staging {
namespace {

constexpr size_t kMaxProjectBytes = 1024 * 1024;
constexpr size_t kMaxNameChars = 40;  // a theme's name (theme.h)
// How long the trial waits for the page to draw.
constexpr ULONGLONG kTrialMs = 15000;
// The largest still drawn: a 4K screen. A larger display (a wall of them) gets it scaled up.
constexpr int kMaxTrialWidth = 3840, kMaxTrialHeight = 2160;

// Wallpaper Engine's codes for AnimeLogon's languages, in its project.json's general.localization.
struct WeLanguage {
    const wchar_t *code;
    i18n::Lang lang;
};
constexpr WeLanguage kWeLanguages[] = {{L"en-us", i18n::Lang::En}, {L"zh-chs", i18n::Lang::ZhHans},
                                       {L"zh-cht", i18n::Lang::ZhHant}, {L"ja-jp", i18n::Lang::Ja}};

size_t IndexOf(i18n::Lang lang) {
    for (size_t i = 0; i < std::size(i18n::kLanguages); ++i)
        if (i18n::kLanguages[i] == lang) return i;
    return 0;
}

Result Error(const std::wstring &message) {
    Result r;
    r.error = i18n::Tr("web_import.error", {{L"why", message}});
    return r;
}

std::wstring Lower(std::wstring text) {
    for (wchar_t &c : text) c = (wchar_t)std::towlower(c);
    return text;
}

// At most `max` characters, never cut inside a pair.
std::wstring Cut(std::wstring text, size_t max) {
    if (text.size() > max) {
        size_t cut = max;
        if (cut && IS_HIGH_SURROGATE(text[cut - 1])) --cut;
        text.resize(cut);
    }
    return text;
}

// One line: control characters as spaces, the ends trimmed.
std::wstring OneLine(const std::wstring &text) {
    std::wstring out;
    for (wchar_t c : text) out += (c < 0x20 || c == 0x7F) ? L' ' : c;
    return std::wstring(Trim(out));
}

// The words a label shows: Wallpaper Engine's labels are HTML, so tags are dropped, the common
// entities read, and runs of white space made one space.
std::wstring PlainText(const std::wstring &html, size_t max) {
    std::wstring text;
    for (size_t i = 0; i < html.size(); ++i) {
        const wchar_t c = html[i];
        if (c == L'<') {
            const size_t end = html.find(L'>', i);
            if (end == std::wstring::npos) break;
            text += L' ';
            i = end;
        } else if (c == L'&') {
            // Its end is looked for only as far as the longest one read here goes: text that is all '&' would
            // otherwise be gone through again for each.
            const size_t length = std::wstring_view(html).substr(i, 11).find(L';');
            const size_t end = i + length;
            const std::wstring entity = length == std::wstring_view::npos ? L"" : html.substr(i + 1, length - 1);
            wchar_t decoded = 0;
            if (entity == L"amp") decoded = L'&';
            else if (entity == L"lt") decoded = L'<';
            else if (entity == L"gt") decoded = L'>';
            else if (entity == L"quot") decoded = L'"';
            else if (entity == L"apos" || entity == L"#39") decoded = L'\'';
            else if (entity == L"nbsp") decoded = L' ';
            else if (entity.size() > 1 && entity[0] == L'#') {
                const unsigned long n = entity[1] == L'x' || entity[1] == L'X' ? wcstoul(entity.c_str() + 2, nullptr, 16)
                                                                              : wcstoul(entity.c_str() + 1, nullptr, 10);
                if (n >= 0x20 && n < 0xD800) decoded = (wchar_t)n;
            }
            if (decoded) {
                text += decoded;
                i = end;
            } else {
                text += c;
            }
        } else {
            text += c;
        }
    }
    std::wstring out;
    for (wchar_t c : text) {
        const bool space = c <= 0x20 || c == 0x7F || c == 0x3000;
        if (space) {
            if (!out.empty() && out.back() != L' ') out += L' ';
        } else {
            out += c;
        }
    }
    return Cut(std::wstring(Trim(out)), max);
}

// A label from a property's `text`: the words general.localization has for that key in AnimeLogon's
// languages, or the text itself.
ws::Label LabelOf(const json::Value &localization, const std::wstring &text) {
    ws::Label label;
    if (text.empty()) return label;
    bool keyed = false;
    for (const WeLanguage &we : kWeLanguages) {
        const json::Value &words = localization[we.code][text];
        if (!words.IsString()) continue;
        label.byLanguage[IndexOf(we.lang)] = PlainText(words.Str(), ws::kMaxLabel);
        keyed = true;
    }
    if (keyed) {
        // English where it has it, else the first language that has words: the label for the others.
        for (const WeLanguage &we : kWeLanguages)
            if (label.fallback.empty()) label.fallback = label.byLanguage[IndexOf(we.lang)];
        return label;
    }
    // The one key Wallpaper Engine fills in itself, and which pages use without a translation.
    if (text == L"ui_browse_properties_scheme_color") {
        label.fallback = L"Scheme color";
        label.byLanguage[IndexOf(i18n::Lang::ZhHans)] = L"方案颜色";
        label.byLanguage[IndexOf(i18n::Lang::ZhHant)] = L"方案顏色";
        label.byLanguage[IndexOf(i18n::Lang::Ja)] = L"スキームカラー";
        return label;
    }
    label.fallback = PlainText(text, ws::kMaxLabel);
    return label;
}

bool IsPropertyName(const std::wstring &name) {
    if (name.empty() || name.size() > ws::kMaxName) return false;
    for (wchar_t c : name)
        if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_' || c == L'$'))
            return false;
    return true;
}

// A JSON value as the text a setting keeps: a string as it is, a number as settings.xml writes one.
bool ValueText(const json::Value &v, std::wstring *out) {
    if (v.IsString()) {
        *out = OneLine(v.Str());
        return out->size() <= ws::kMaxText && out->size() == v.Str().size();
    }
    if (v.IsNumber() && std::isfinite(v.Num()) && std::fabs(v.Num()) <= 1e9) {
        *out = ws::NumberText(v.Num());
        return true;
    }
    return false;
}

double Bounded(double v) { return std::isfinite(v) ? std::clamp(v, -1e9, 1e9) : 0; }

// One of general.properties as a setting; false for a kind there is none for.
bool SettingOf(const std::wstring &type, const json::Value &p, const json::Value &localization, ws::Setting *s) {
    s->label = LabelOf(localization, p[L"text"].Str());
    const json::Value &value = p[L"value"];
    if (type == L"bool") {
        s->kind = ws::Kind::Toggle;
        const bool on = value.IsBool() ? value.Bool() : value.IsNumber() ? value.Num() != 0 : Lower(value.Str()) == L"true";
        s->fallback = on ? L"true" : L"false";
    } else if (type == L"slider") {
        s->kind = ws::Kind::Number;
        s->min = Bounded(p[L"min"].Num(0));
        s->max = Bounded(p[L"max"].Num(100));
        if (s->min > s->max) std::swap(s->min, s->max);
        if (s->min == s->max) s->max = s->min + 1;
        const json::Value &precision = p[L"precision"];
        s->precision = precision.IsNumber() ? std::clamp((int)std::lround(precision.Num()), 0, 6) : p[L"fraction"].Bool() ? 2 : 0;
        s->step = Bounded(p[L"step"].Num(0));
        if (!(s->step > 0)) s->step = s->precision ? std::pow(10.0, -s->precision) : 1;
        s->step = std::min(s->step, s->max - s->min);
        double v = value.IsNumber() ? value.Num() : s->min;
        if (value.IsString()) v = wcstod(value.Str().c_str(), nullptr);
        s->fallback = ws::NumberText(std::clamp(Bounded(v), s->min, s->max));
    } else if (type == L"combo") {
        s->kind = ws::Kind::Choice;
        s->numeric = true;
        for (const json::Value &o : p[L"options"].Items()) {
            ws::Option option;
            if (!ValueText(o[L"value"], &option.value) ||
                std::any_of(s->options.begin(), s->options.end(), [&](const ws::Option &e) { return e.value == option.value; }))
                continue;
            s->numeric = s->numeric && o[L"value"].IsNumber();
            option.label = LabelOf(localization, o[L"label"].Str());
            if (option.label.empty()) option.label.fallback = option.value;
            s->options.push_back(std::move(option));
            if (s->options.size() == ws::kMaxOptions) break;
        }
        if (s->options.empty()) return false;
        std::wstring chosen;
        const bool named = ValueText(value, &chosen);
        s->fallback = s->options.front().value;
        for (const ws::Option &o : s->options)
            if (named && o.value == chosen) s->fallback = o.value;
    } else if (type == L"color") {
        s->kind = ws::Kind::Color;
        s->fallback = ws::ColorFrom(value.Str());
        if (s->fallback.empty()) s->fallback = L"#FFFFFF";
    } else if (type == L"textinput") {
        s->kind = ws::Kind::Text;
        s->fallback = Cut(OneLine(value.Str()), ws::kMaxText);
    } else if (type == L"file") {
        s->kind = ws::Kind::File;
        const std::wstring accept = Lower(p[L"fileType"].Str());
        if (accept == L"image" || accept == L"video") s->accept = accept;
    } else {
        return false;
    }
    return true;
}

HANDLE OpenRead(const std::wstring &path) {
    return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}

bool ReadAt(HANDLE h, uint64_t at, void *out, DWORD bytes) {
    OVERLAPPED o{};
    o.Offset = (DWORD)at;
    o.OffsetHigh = (DWORD)(at >> 32);
    DWORD got = 0;
    return ReadFile(h, out, bytes, &got, &o) && got == bytes;
}

uint32_t Be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// How far one file's boxes are looked through: a file is the user's choice but its boxes are not to be
// trusted, and a gigabyte of empty 8-byte boxes would take a hundred million reads. A real MP4 has a
// handful at each level (a fragmented one, a pair a second or so); one past this many is taken as
// playable, as one that cannot be read is.
constexpr size_t kMaxBoxes = 100000;

struct BoxScan {
    size_t boxes = 0;
    const std::atomic<bool> *cancel = nullptr;  // the import's: it stops the scan as well
    bool Going() const { return boxes < kMaxBoxes && !(cancel && cancel->load()); }
};

// Whether an MP4 or QuickTime file has a track in a format Chromium as CEF builds it cannot decode:
// the sample entries (stsd) of its tracks, found by walking the boxes down to them.
bool HasUnplayableTrack(HANDLE h, uint64_t start, uint64_t end, int depth, BoxScan *scan) {
    static const uint32_t kUnplayable[] = {0x61766331 /*avc1*/, 0x61766333 /*avc3*/, 0x68766331 /*hvc1*/,
                                           0x68657631 /*hev1*/, 0x6D703461 /*mp4a*/};
    for (uint64_t at = start; at + 8 <= end && depth < 8 && scan->Going(); ++scan->boxes) {
        uint8_t head[16];
        if (!ReadAt(h, at, head, 8)) return false;
        uint64_t size = Be32(head);
        const uint32_t type = Be32(head + 4);
        uint64_t header = 8;
        if (size == 1) {
            if (!ReadAt(h, at + 8, head + 8, 8)) return false;
            size = (uint64_t)Be32(head + 8) << 32 | Be32(head + 12);
            header = 16;
        } else if (size == 0) {
            size = end - at;
        }
        if (size < header || size > end - at) return false;
        switch (type) {
        case 0x6D6F6F76:  // moov
        case 0x7472616B:  // trak
        case 0x6D646961:  // mdia
        case 0x6D696E66:  // minf
        case 0x7374626C:  // stbl
            if (HasUnplayableTrack(h, at + header, at + size, depth + 1, scan)) return true;
            break;
        case 0x73747364: {  // stsd: version and flags, a count, then the entries
            uint8_t count[8];
            if (!ReadAt(h, at + header, count, 8)) return false;
            uint64_t entry = at + header + 8;
            for (uint32_t i = 0, n = std::min<uint32_t>(Be32(count + 4), 8); i < n && entry + 8 <= at + size; ++i) {
                uint8_t e[8];
                if (!ReadAt(h, entry, e, 8)) return false;
                if (std::find(std::begin(kUnplayable), std::end(kUnplayable), Be32(e + 4)) != std::end(kUnplayable)) return true;
                entry += std::max<uint32_t>(Be32(e), 8);
            }
            break;
        }
        default: break;
        }
        at += size;
    }
    return false;
}

// The largest display, or the wall of them when the theme spans them (what the logon screen draws
// at), scaled down to kMaxTrial*, and how many device pixels a CSS pixel is there.
void TrialSize(int *width, int *height, float *scale) {
    RECT wall{};
    int w = 1920, h = 1080;
    int64_t area = 0;
    DISPLAY_DEVICEW display{};
    display.cb = sizeof(display);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &display, 0); ++i) {
        if (!(display.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(display.DeviceName, ENUM_CURRENT_SETTINGS, &mode)) continue;
        const int mw = (int)mode.dmPelsWidth, mh = (int)mode.dmPelsHeight;
        RECT rect{mode.dmPosition.x, mode.dmPosition.y, mode.dmPosition.x + mw, mode.dmPosition.y + mh};
        UnionRect(&wall, &wall, &rect);
        if ((int64_t)mw * mh > area) w = mw, h = mh, area = (int64_t)mw * mh;
    }
    if (LoadSettings(false).monitorMode == MonitorMode::Span && area) w = wall.right - wall.left, h = wall.bottom - wall.top;
    const double fit = std::min({1.0, (double)kMaxTrialWidth / std::max(w, 1), (double)kMaxTrialHeight / std::max(h, 1)});
    *width = std::max(1, (int)std::lround(w * fit));
    *height = std::max(1, (int)std::lround(h * fit));
    *scale = (float)(std::max(1u, GetDpiForSystem()) / 96.0 * fit);
}

// The page drawn by web.exe in the sandbox, as the logon screen starts it: its first frame with
// something on it once it has loaded (web::Sight), as a video wallpaper's still is its first frame, so
// that the lock screen fading from the still into the page shows no jump; a page that shows one colour
// all over, once it has kept it for web::Sight::kSteadyMs; or, when neither comes before kTrialMs, the
// last frame it drew.
// `drawn` (and the result) say whether it drew a frame at all, and `missed` why not, for the person
// importing it.
enum class Missed { Nothing, Runtime, Device, Stopped };
bool Trial(const std::wstring &pak, const std::wstring &page, const std::string &properties, int width, int height,
           float scale, const std::atomic<bool> &cancel, std::vector<uint8_t> *still, bool *drawn, Missed *missed, std::wstring *why) {
    *missed = Missed::Nothing;
    // A build without the runtime (web.exe beside the settings app is what draws the page).
    const std::wstring program = web::Program();
    const std::wstring runtime = program.substr(0, program.find_last_of(L'\\')) + L"\\libcef.dll";
    if (GetFileAttributesW(program.c_str()) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(runtime.c_str()) == INVALID_FILE_ATTRIBUTES) {
        *missed = Missed::Runtime;
        return *why = L"the web wallpaper runtime is not installed: " + program, false;
    }
    ComPtr<ID3D11Device> device;
    *missed = Missed::Device;
    // On the card the lock screen will draw the page on, so that the trial says how it does there.
    if (FAILED(gpu::DeviceForThisPerson(false, &device))) return *why = L"no graphics device", false;
    // Windows' own software device cannot share textures with the sandbox.
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC description{};
    if (FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&description)) ||
        (description.VendorId == 0x1414 && description.DeviceId == 0x8c))
        return *why = L"only the Basic Render Driver", false;
    // The run's own directory, on the install drive, where there is room for it.
    *missed = Missed::Stopped;
    const std::wstring scratch = NewImportDir(true);
    if (scratch.empty()) return *why = L"no directory to run in", false;
    // Removed however this ends, after the host below has stopped the program that runs in it.
    const struct Remove {
        const std::wstring &dir;
        ~Remove() { secure::RemoveTree(dir); }
    } remove{scratch};
    web::Options options;
    options.pak = pak;
    options.page = ToUtf8(page);
    options.properties = properties;
    options.scratch = scratch;
    options.width = width;
    options.height = height;
    options.scale = scale;
    const i18n::Lang lang = i18n::Current();
    options.locale = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant ? web::kChinese : web::kEnglish;
    options.language = web::PageLanguage(lang);
    web::Host host;
    std::vector<uint8_t> latest;
    bool settled = false, stopped = true;
    if (host.Start(device.Get(), options, why)) {
        stopped = false;
        const ULONGLONG start = GetTickCount64();
        web::Sight sight;
        for (;;) {
            const ULONGLONG now = GetTickCount64();
            if (cancel || now - start > kTrialMs) break;
            // Chromium's first start on a machine takes a while to answer.
            if (host.Failed(why, 5000) != web::Failure::None) {
                stopped = true;
                break;
            }
            host.Poll();
            // A frame with something on it is kept; one of a single colour only until one has come.
            std::vector<uint8_t> bmp;
            const web::Sight::Saw saw = sight.Look(host, now, &bmp, web::Sight::kStillLookMs);
            if (saw == web::Sight::Saw::Content || (saw == web::Sight::Saw::OneColour && !sight.content()))
                latest = std::move(bmp);
            if (sight.content() || sight.Steady(now)) {
                settled = true;
                break;
            }
            Sleep(10);
        }
        const std::wstring said = latest.empty() ? host.Said() : std::wstring();
        ALOG(L"import: web trial %s after %llu ms, %ld frame(s)%s%s%s",
             latest.empty()   ? L"drew nothing"
             : !settled       ? L"ran out of time"
             : sight.content() ? L"settled"
                              : L"settled on one colour",
             GetTickCount64() - start, host.Frames(), host.SoftwareFrames() ? L", drawn without the graphics card" : L"",
             said.empty() ? L"" : L": ", said.c_str());
    }
    host.Stop();
    // Any frame is the page as it shows: when it has not settled in time, the last one.
    *drawn = !latest.empty();
    *missed = *drawn ? Missed::Nothing : stopped ? Missed::Stopped : Missed::Nothing;
    *still = std::move(latest);
    return *drawn;
}

// A picture the size of the still, covering it: the project's preview when it has one Windows can
// read, otherwise a dark grey.
std::vector<uint8_t> StandIn(const std::wstring &folder, const std::wstring &preview, int width, int height) {
    image::Picture p;
    std::wstring why;
    std::vector<uint8_t> bgra((size_t)width * height * 4);
    if (!preview.empty() && image::Normalize(folder + L"\\" + preview, &p, &why) == image::Status::Ok && p.width && p.height) {
        const double s = std::max((double)width / p.width, (double)height / p.height);
        const double ox = (p.width * s - width) / 2, oy = (p.height * s - height) / 2;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const int sx = std::clamp((int)((x + ox) / s), 0, p.width - 1), sy = std::clamp((int)((y + oy) / s), 0, p.height - 1);
                memcpy(&bgra[((size_t)y * width + x) * 4], &p.bgra[((size_t)sy * p.width + sx) * 4], 4);
            }
    } else {
        for (size_t i = 0; i < bgra.size(); i += 4) bgra[i] = bgra[i + 1] = bgra[i + 2] = 0x20, bgra[i + 3] = 0xFF;
    }
    return bitmap::Build(width, height, bgra.data(), bgra.size());
}

bool WriteNew(const std::wstring &path, const void *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const auto *p = static_cast<const uint8_t *>(bytes);
    bool ok = true;
    for (size_t done = 0; ok && done < size;) {
        const DWORD want = (DWORD)std::min<size_t>(size - done, 1u << 24);
        DWORD wrote = 0;
        ok = WriteFile(h, p + done, want, &wrote, nullptr) && wrote == want;
        done += wrote;
    }
    ok = CloseHandle(h) && ok;
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

bool WriteNew(const std::wstring &path, const std::string &text) { return WriteNew(path, text.data(), text.size()); }

std::wstring Now() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return Format(L"%04u-%02u-%02uT%02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

// A theme name: one line, at most 40 characters.
std::wstring ThemeName(const std::wstring &text) {
    const std::wstring name = std::wstring(Trim(Cut(OneLine(text), kMaxNameChars)));
    return name.empty() ? i18n::Tr("theme.untitled") : name;
}

// How many of the files `paths` names are video or sound web.exe cannot play: MP4 and QuickTime files
// with an H.264, HEVC or AAC track, which `track` says of the file it is given, and ADTS .aac files.
template <typename Track>
size_t CountUnplayable(const std::vector<std::string> &paths, const Track &track) {
    size_t found = 0;
    for (const std::string &path : paths) {
        const std::string ext = path.substr(path.find_last_of('.') + 1);
        std::string lower;
        for (char c : ext) lower += (char)((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
        const bool mp4 = lower == "mp4" || lower == "m4v" || lower == "m4a" || lower == "mov" || lower == "3gp" || lower == "f4v";
        if (lower == "aac") ++found;
        else if (mp4 && track(path)) ++found;
    }
    return found;
}

// The rest of a web wallpaper's staging once wallpaperDir\web.pak is there and `index` is its index,
// the page `entry` in it: the warning for media it cannot play, its settings (settings.xml), its still
// drawn by web.exe with them (or `standIn`'s picture, when the page draws nothing), and wallpaper.ini.
Result StagePack(const std::wstring &wallpaperDir, const webpak::Index &index, const webpak::Entry &entry,
                 const ws::Document &settings, const std::wstring &name, const std::wstring &sourceName, const wchar_t *origin,
                 const std::function<std::vector<uint8_t>(int, int)> &standIn, const std::atomic<bool> &cancel,
                 const Progress &progress) {
    std::wstring why;
    std::vector<std::wstring> warnings;
    const std::wstring pak = wallpaperDir + L"\\web.pak";
    {
        HANDLE h = OpenRead(pak);
        if (h == INVALID_HANDLE_VALUE) return Error(i18n::Tr("error.temp_file"));
        std::vector<std::string> paths;
        for (const webpak::Entry &e : index.entries) paths.push_back(e.path);
        const size_t n = CountUnplayable(paths, [&](const std::string &path) {
            const webpak::Entry *e = webpak::Find(index, path);
            BoxScan scan;
            scan.cancel = &cancel;
            return e && HasUnplayableTrack(h, e->offset, e->offset + e->size, 0, &scan);
        });
        CloseHandle(h);
        if (n) {
            ALOG(L"import: %s has %zu video or sound file(s) web.exe cannot play", sourceName.c_str(), n);
            warnings.push_back(i18n::Tr("web_import.codecs", {{L"n", std::to_wstring(n)}}));
        }
    }

    // Its settings, written as the elevated side will read them.
    const std::string settingsXml = ws::Write(settings);
    ws::Document check;
    if (!ws::Parse(settingsXml, &check, &why)) {
        ALOG(L"import: %s: its settings do not read back: %s", sourceName.c_str(), why.c_str());
        return Error(i18n::Tr("web_import.project"));
    }
    if (!WriteNew(wallpaperDir + L"\\settings.xml", settingsXml)) return Error(i18n::Tr("error.temp_file"));

    // The still: the page with every setting at its default.
    int width = 0, height = 0;
    float scale = 1;
    TrialSize(&width, &height, &scale);
    std::vector<uint8_t> still;
    bool drawn = false;
    Missed missed = Missed::Nothing;
    if (!Trial(pak, FromUtf8(entry.path), ws::Properties(check, {}), width, height, scale, cancel, &still, &drawn, &missed, &why))
        ALOG(L"import: %s was not drawn: %s", sourceName.c_str(), why.c_str());
    if (cancel) return Error(i18n::Tr("error.cancelled"));
    if (!drawn) {
        if (still.empty()) still = standIn(width, height);
        // Why, as it is: the runtime missing, no graphics card to draw with, web.exe stopping, or the
        // page drawing nothing in time.
        warnings.push_back(i18n::Tr(missed == Missed::Runtime  ? "web_import.no_still_runtime"
                                    : missed == Missed::Device ? "web_import.no_still_device"
                                    : missed == Missed::Stopped ? "web_import.no_still_stopped"
                                                                : "web_import.no_still"));
    }
    if (still.empty() || !WriteNew(wallpaperDir + L"\\still.bmp", still.data(), still.size()))
        return Error(i18n::Tr("error.temp_file"));
    if (progress) progress(0.9);

    WallpaperInfo info;
    info.kind = WallpaperKind::Web;
    info.name = name;
    info.sourceName = sourceName;
    info.importedAt = Now();
    info.width = width;
    info.height = height;
    info.webEntry = FromUtf8(entry.path);
    info.webFiles = (uint32_t)index.entries.size();
    info.webBytes = index.bytes;
    info.webOrigin = origin;
    if (!WriteNew(wallpaperDir + L"\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(info)))) return Error(i18n::Tr("error.temp_file"));
    ALOG(L"import: web wallpaper %s: %u file(s), %llu bytes, page %s, %zu setting(s), still %dx%d%s", sourceName.c_str(),
         info.webFiles, (unsigned long long)info.webBytes, info.webEntry.c_str(), check.settings.size(), width, height,
         drawn ? L"" : L" (not the page)");
    Result r;
    r.ok = true;
    r.name = name;
    for (const std::wstring &w : warnings) r.warning += (r.warning.empty() ? L"" : L" ") + w;
    return r;
}

Result WebOf(const std::wstring &folder, bool fromWallpaperEngine, const std::wstring &dir, const std::atomic<bool> &cancel,
             const Progress &progress, const std::wstring &named, const Origin &origin) {
    std::wstring why;
    const DWORD attributes = GetFileAttributesW(folder.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
        return Error(i18n::Tr("web_import.no_page", {{L"page", L"index.html"}}));
    const std::wstring folderName = folder.substr(folder.find_last_of(L"\\/") + 1);

    // project.json: Wallpaper Engine's projects all have one; a folder of one's own may not.
    WebProject project;
    std::vector<uint8_t> bytes;
    const std::wstring projectPath = folder + L"\\project.json";
    if (GetFileAttributesW(projectPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::wstring type;
        if (!secure::ReadFileBytes(projectPath, &bytes, kMaxProjectBytes) ||
            !ReadWebProject(std::string_view((const char *)bytes.data(), bytes.size()), &project, &type, &why)) {
            ALOG(L"import: %s: %s", projectPath.c_str(), why.c_str());
            return Error(type.empty() ? i18n::Tr("web_import.project") : i18n::Tr("web_import.not_web", {{L"type", type}}));
        }
    } else if (fromWallpaperEngine) {
        return Error(i18n::Tr("web_import.project"));
    } else {
        project.page = L"index.html";
    }
    std::wstring native = project.page;
    std::replace(native.begin(), native.end(), L'/', L'\\');
    const DWORD page = GetFileAttributesW((folder + L"\\" + native).c_str());
    if (page == INVALID_FILE_ATTRIBUTES || (page & FILE_ATTRIBUTE_DIRECTORY))
        return Error(i18n::Tr("web_import.no_page", {{L"page", project.page}}));
    if (cancel) return Error(i18n::Tr("error.cancelled"));
    if (progress) progress(0.05);

    // The folder as one file.
    const std::wstring wallpaperDir = dir + L"\\wallpaper";
    if (!paths::CreateDirectories(wallpaperDir)) return Error(i18n::Tr("error.temp_file"));
    webpak::Index index;
    if (!webpak::Pack(folder, wallpaperDir + L"\\web.pak", &index, &why)) {
        ALOG(L"import: %s cannot be packed: %s", folder.c_str(), why.c_str());
        return Error(i18n::Tr("web_import.pack", {{L"why", why}}));
    }
    const webpak::Entry *entry = webpak::Find(index, ToUtf8(project.page));
    if (!entry) return Error(i18n::Tr("web_import.no_page", {{L"page", project.page}}));
    if (cancel) return Error(i18n::Tr("error.cancelled"));
    if (progress) progress(0.4);

    const std::wstring name = ThemeName(!named.empty() ? named : !project.title.empty() ? project.title : folderName);
    Result staged = StagePack(wallpaperDir, index, *entry, project.settings, name, folderName,
                              fromWallpaperEngine || project.wallpaperEngine ? kWebFromWallpaperEngine : kWebFromFolder,
                              [&](int width, int height) { return StandIn(folder, project.preview, width, height); }, cancel, progress);
    if (!staged.ok) return staged;

    // A theme of its own, with the clock coloured for the still as Media colours it for a picture.
    theme::Theme t;
    t.name = name;
    Credit(origin, &t);
    t.wallpaper = L"wallpaper.alweb";
    t.fit = Scaling::Fill;
    t.components.push_back({kClockComponent, kClockComponent, true, {}});
    const std::vector<animelogon::Picture> frames = WallpaperFrames(wallpaperDir + L"\\still.bmp", false);
    if (!frames.empty()) {
        animelogon::SkinPreview preview;
        autocolor::ForTheme(preview, &t, frames, autocolor::PrimaryShape(),
                            [](const std::wstring &id, skin::Skin *s) { return BuiltInComponent(id, s); });
    }
    if (!WriteNew(dir + L"\\theme.xml", theme::Normalize(t))) return Error(i18n::Tr("error.temp_file"));
    if (progress) progress(1.0);
    return staged;
}

}  // namespace

bool ReadWebProject(std::string_view text, WebProject *out, std::wstring *type, std::wstring *why) {
    type->clear();
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
        text.remove_prefix(3);
    json::Value v;
    if (!json::Parse(FromUtf8(text), &v) || !v.IsObject()) return *why = L"project.json is not a JSON object", false;
    // Wallpaper Engine writes the type as "web" or "Web".
    const std::wstring projectType = Lower(v[L"type"].Str());
    if (!projectType.empty() && projectType != L"web") {
        *type = Cut(OneLine(v[L"type"].Str()), 32);
        return *why = L"its type is " + *type, false;
    }
    WebProject p;
    p.title = OneLine(v[L"title"].Str());
    p.page = v[L"file"].Str().empty() ? L"index.html" : v[L"file"].Str();
    std::replace(p.page.begin(), p.page.end(), L'\\', L'/');
    while (p.page.compare(0, 2, L"./") == 0) p.page.erase(0, 2);
    if (!webpak::IsPath(ToUtf8(p.page))) return *why = L"its file is not a page in the folder", false;
    const std::wstring preview = v[L"preview"].Str();
    if (!preview.empty() && preview.find_first_of(L"\\/:") == std::wstring::npos && preview != L"." && preview != L"..")
        p.preview = preview;
    const json::Value &workshop = v[L"workshopid"];
    p.wallpaperEngine = (workshop.IsString() && !workshop.Str().empty()) || workshop.IsNumber();

    // general.properties, in Wallpaper Engine's order: by `order`, then `index`, then name.
    const json::Value &general = v[L"general"];
    const json::Value &localization = general[L"localization"];
    struct Property {
        double order, index;
        std::wstring name;
        const json::Value *value;
    };
    std::vector<Property> properties;
    for (const auto &[name, value] : general[L"properties"].Members())
        if (value.IsObject()) properties.push_back({value[L"order"].Num(1e9), value[L"index"].Num(1e9), name, &value});
    std::stable_sort(properties.begin(), properties.end(), [](const Property &a, const Property &b) {
        return a.order != b.order ? a.order < b.order : a.index != b.index ? a.index < b.index : a.name < b.name;
    });

    // The settings with their ids first, so that a condition may name one further down.
    ws::Document &d = p.settings;
    std::vector<std::wstring> conditions;       // per setting
    std::vector<std::wstring> groupConditions;  // per group
    std::vector<std::wstring> taken;
    std::map<std::wstring, std::wstring> ids;   // property name -> setting id
    for (const Property &each : properties) {
        if (d.settings.size() + d.groups.size() >= ws::kMaxSettings) break;
        const json::Value &prop = *each.value;
        const std::wstring kind = Lower(prop[L"type"].Str());
        if (kind == L"group") {
            ws::Group g;
            g.label = LabelOf(localization, prop[L"text"].Str());
            if (g.label.empty()) g.label.fallback = Cut(each.name, ws::kMaxLabel);
            d.groups.push_back(std::move(g));
            groupConditions.push_back(prop[L"condition"].Str());
            continue;
        }
        ws::Setting s;
        s.group = (int)d.groups.size() - 1;
        if (kind == L"text") {
            s.kind = ws::Kind::Note;
            s.label = LabelOf(localization, prop[L"text"].Str());
            if (s.label.empty()) continue;  // a blank line between settings
        } else {
            if (!IsPropertyName(each.name) || !SettingOf(kind, prop, localization, &s)) continue;
            s.name = each.name;
            if (s.label.empty()) s.label.fallback = each.name;
            s.id = ws::IdFor(each.name, taken);
            taken.push_back(s.id);
            ids[each.name] = s.id;
        }
        d.settings.push_back(std::move(s));
        conditions.push_back(prop[L"condition"].Str());
    }
    // Conditions over the settings there are. A setting's own name is left out of what it may name:
    // one that names itself is then not understood, and the setting always shown.
    for (size_t i = 0; i < d.settings.size(); ++i) {
        if (conditions[i].empty()) continue;
        std::map<std::wstring, std::wstring> others = ids;
        others.erase(d.settings[i].name);
        d.settings[i].when = ws::ConditionFrom(conditions[i], others);
    }
    for (size_t i = 0; i < d.groups.size(); ++i)
        if (!groupConditions[i].empty()) d.groups[i].when = ws::ConditionFrom(groupConditions[i], ids);
    // Groups that hold nothing go, and the rest are numbered again.
    std::vector<int> renumbered(d.groups.size(), -1);
    std::vector<ws::Group> kept;
    for (size_t g = 0; g < d.groups.size(); ++g)
        if (std::any_of(d.settings.begin(), d.settings.end(), [&](const ws::Setting &s) { return s.group == (int)g; })) {
            renumbered[g] = (int)kept.size();
            kept.push_back(std::move(d.groups[g]));
        }
    d.groups = std::move(kept);
    for (ws::Setting &s : d.settings)
        if (s.group >= 0) s.group = renumbered[(size_t)s.group];
    *out = std::move(p);
    return true;
}

size_t UnplayableMedia(const std::wstring &folder, const std::vector<std::string> &paths) {
    return CountUnplayable(paths, [&](const std::string &path) {
        std::wstring native = FromUtf8(path);
        std::replace(native.begin(), native.end(), L'/', L'\\');
        HANDLE h = OpenRead(folder + L"\\" + native);
        if (h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER size{};
        BoxScan scan;
        const bool found = GetFileSizeEx(h, &size) && HasUnplayableTrack(h, 0, (uint64_t)size.QuadPart, 0, &scan);
        CloseHandle(h);
        return found;
    });
}

Result WebFromPackage(const package::Reader &reader, const package::Entry &entry, const std::wstring &dir,
                      const std::wstring &name, const std::atomic<bool> &cancel, const Progress &progress) {
    std::wstring why;
    const std::wstring wallpaperDir = dir + L"\\wallpaper", archive = dir + L"\\wallpaper.alweb";
    if (!paths::CreateDirectories(wallpaperDir)) return Error(i18n::Tr("error.temp_file"));
    // Its archive taken out of the package, then its two files out of that, which is removed again:
    // the staging holds only what is committed.
    ws::Document settings;
    {
        package::Reader inner;
        std::vector<uint8_t> xml;
        const package::Entry *pak = nullptr, *xmlEntry = nullptr;
        const bool read = reader.Extract(entry, archive, &why) && inner.Open(archive, &why) &&
                          (pak = inner.Find("web.pak")) != nullptr && (xmlEntry = inner.Find("settings.xml")) != nullptr &&
                          inner.Read(*xmlEntry, ws::kMaxBytes, &xml, &why) &&
                          ws::Parse(std::string_view((const char *)xml.data(), xml.size()), &settings, &why) &&
                          (!cancel && inner.Extract(*pak, wallpaperDir + L"\\web.pak", &why));
        inner.Close();
        DeleteFileW(archive.c_str());
        if (cancel) return Error(i18n::Tr("error.cancelled"));
        if (!read) {
            ALOG(L"import: wallpaper.alweb: %s", why.c_str());
            return Error(i18n::Tr("package.error.web", {{L"why", why.empty() ? L"web.pak or settings.xml is missing" : why}}));
        }
    }
    if (progress) progress(0.4);

    // The pack's index, and the page it opens.
    webpak::Index index;
    WebProject project;
    project.page = L"index.html";
    {
        HANDLE h = OpenRead(wallpaperDir + L"\\web.pak");
        if (h == INVALID_HANDLE_VALUE) return Error(i18n::Tr("error.temp_file"));
        bool ok = webpak::ReadIndex(h, &index, &why);
        if (const webpak::Entry *json = ok ? webpak::Find(index, "project.json") : nullptr) {
            std::vector<uint8_t> text((size_t)std::min<uint64_t>(json->size, kMaxProjectBytes));
            uint32_t got = 0;
            std::wstring type;
            WebProject read;
            if (json->size <= kMaxProjectBytes && webpak::ReadAt(h, json->offset, text.data(), (uint32_t)text.size(), &got) &&
                got == text.size() && ReadWebProject(std::string_view((const char *)text.data(), text.size()), &read, &type, &why))
                project = std::move(read);
            else
                ok = false, why = L"its project.json cannot be read: " + why;
        }
        CloseHandle(h);
        if (!ok) {
            ALOG(L"import: wallpaper.alweb: web.pak: %s", why.c_str());
            return Error(i18n::Tr("package.error.web", {{L"why", why}}));
        }
    }
    const webpak::Entry *page = webpak::Find(index, ToUtf8(project.page));
    if (!page) return Error(i18n::Tr("web_import.no_page", {{L"page", project.page}}));
    return StagePack(wallpaperDir, index, *page, settings, name, L"wallpaper.alweb",
                     project.wallpaperEngine ? kWebFromWallpaperEngine : kWebFromFolder,
                     [](int width, int height) { return StandIn(L"", L"", width, height); }, cancel, progress);
}

Result Web(const std::wstring &folder, bool fromWallpaperEngine, const std::wstring &dir, const std::atomic<bool> &cancel,
           const Progress &progress, const std::wstring &name, const Origin &origin) {
    if (!kTakesWeb) {
        Result r;
        r.error = i18n::Tr("web_import.unsupported");
        return r;
    }
    return WebOf(folder, fromWallpaperEngine, dir, cancel, progress, name, origin);
}

Result WebForTests(const std::wstring &folder, bool fromWallpaperEngine, const std::wstring &dir,
                   const std::atomic<bool> &cancel, const Progress &progress, const std::wstring &name, const Origin &origin) {
    return WebOf(folder, fromWallpaperEngine, dir, cancel, progress, name, origin);
}

}  // namespace staging
