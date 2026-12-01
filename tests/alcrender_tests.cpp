// Drawing format 2 components: markup evaluated into panels, lines and texts (alcrender.h), and
// drawn by the component renderer.
#include <algorithm>
#include <memory>
#include <string>

#include <fstream>

#include "animelogon/alcrender.h"
#include "animelogon/bitmap.h"
#include "animelogon/componentimages.h"
#include "animelogon/image.h"
#include "animelogon/secure.h"
#include "animelogon/skinpreview.h"
#include "animelogon/text.h"
#include "check.h"

using namespace animelogon;

namespace {

const std::wstring kMeta = L"<meta format=\"2\" name=\"Test\"/>\n";
const RegionalFormat kUs{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};

std::shared_ptr<const alc::Component> Compile(const std::wstring &text) {
    auto c = std::make_shared<alc::Component>();
    std::wstring error;
    if (!alc::Parse(ToUtf8(text), c.get(), &error)) {
        std::printf("  %ls\n", error.c_str());
        return nullptr;
    }
    return c;
}

// 2026-11-27 (a Friday) at 21:05:30.
SYSTEMTIME Friday() {
    SYSTEMTIME t{};
    t.wYear = 2026;
    t.wMonth = 11;
    t.wDay = 27;
    t.wDayOfWeek = 5;
    t.wHour = 21;
    t.wMinute = 5;
    t.wSecond = 30;
    return t;
}

alc::Moment At(const data::Snapshot *data = nullptr, bool locked = true) {
    alc::Moment m;
    m.local = Friday();
    m.utc = 0;
    m.data = data;
    m.format = kUs;
    m.locked = locked;
    m.user = L"someone";
    return m;
}

skin::Resolved Render(const std::wstring &markup, const alc::Moment &moment = At(),
                      const std::map<std::wstring, std::wstring> &values = {}) {
    const auto c = Compile(kMeta + markup);
    if (!c) return {};
    return alc::Instance(c, values).Render(moment);
}

// The words of every text, line by line, panel by panel: "a b|c" for two lines.
std::wstring Words(const skin::Resolved &r) {
    std::wstring out;
    for (const skin::Panel &p : r.panels) {
        if (!out.empty()) out += L"||";
        for (size_t l = 0; l < p.lines.size(); ++l) {
            if (l) out += L"|";
            for (size_t t = 0; t < p.lines[l].texts.size(); ++t) out += (t ? L" " : L"") + p.lines[l].texts[t].value;
        }
    }
    return out;
}

}  // namespace

TEST(alcrender_reads_the_time_and_the_session) {
    const alc::Moment m = At();
    const skin::Resolved r = Render(L"<panel anchor=\"top-right\" size=\"5\"><line><text weight=\"bold\">{Time.text}</text>"
                                    L"<text size=\"0.4\" hang>{Time.ampm}</text></line>"
                                    L"<line><text>{Time.hour}:{string.format('%02d', Time.minute)} {Time.weekday}</text></line>"
                                    L"<line><text>{Session.state} {Session.user}</text></line></panel>");
    CHECK(r.panels.size() == 1);
    const skin::Panel &p = r.panels[0];
    CHECK(p.anchor == 2 && p.size == 5.0f);
    CHECK(p.lines.size() == 3);
    CHECK(p.lines[0].texts[0].value == FillText(L"{time}", kUs, ClockStyle{}, m.local));
    CHECK(p.lines[0].texts[0].weight == 700 && p.lines[0].texts[0].literal);
    CHECK(p.lines[0].texts[1].value == L"PM" && p.lines[0].texts[1].hang && p.lines[0].texts[1].size == 0.4f);
    CHECK(p.lines[1].texts[0].value == L"21:05 5");
    CHECK(p.lines[2].texts[0].value == L"locked someone");
    CHECK(Words(Render(L"<panel><text>{Session.state}{Session.user}</text></panel>", At(nullptr, false))) == L"startup");
}

TEST(alcrender_blocks_choose_and_repeat) {
    const std::wstring markup =
        L"<panel>{#if Session.state == 'locked'}<line><text>in</text></line>{:else}<line><text>out</text></line>{/if}"
        L"{#each {'a', 'b', 'c'} as x, i}<line><text>{i}{x}</text></line>{/each}"
        L"{#each Store.nothing as x}<line/>{:else}<line><text>none</text></line>{/each}"
        L"{@const n = 2 * 3}<line><text>{n}</text></line></panel>";
    CHECK(Words(Render(markup)) == L"in|1a|2b|3c|none|6");
    CHECK(Words(Render(markup, At(nullptr, false))) == L"out|1a|2b|3c|none|6");
    // A panel left with nothing to say is not drawn.
    CHECK(Render(L"{#if false}<panel><text>x</text></panel>{/if}<panel>{#if false}<text>y</text>{/if}</panel>").panels.empty());
}

TEST(alcrender_nil_draws_nothing) {
    const skin::Resolved r = Render(L"<panel><line><text>{Store.missing}</text><text>{Store.missing or '--'}°</text>"
                                    L"<text>a{Store.missing}b</text></line></panel>");
    CHECK(Words(r) == L" --° ab");
    CHECK(r.panels[0].lines[0].texts[0].value.empty());  // the renderer leaves an empty text out
}

TEST(alcrender_inline_elements_in_a_panel_share_a_line) {
    CHECK(Words(Render(L"<panel><text>a</text>{#each {1, 2} as n}<text>{n}</text>{/each}<line><text>b</text></line>"
                       L"<text>c</text></panel>")) == L"a 1 2|b|c");
}

TEST(alcrender_attributes_are_evaluated_and_checked) {
    const std::wstring markup = L"<settings><number id=\"big\" label=\"大小\" default=\"6\" min=\"1\" max=\"20\"/>"
                                L"<color id=\"ink\" label=\"颜色\" default=\"#FF8000\"/></settings>"
                                L"<panel size={Settings.big} opacity={0.5} margin={'lots'}>"
                                L"<shadow blur=\"0.2\" opacity={0.6}/><backdrop opacity=\"0.4\" shape=\"plate\"/>"
                                L"<line gap={1 + 0.5}><text color={Settings.ink} size=\"{1 / 2}\" strike={true}>x</text></line></panel>";
    skin::Resolved r = Render(markup);
    CHECK(r.panels.size() == 1);
    const skin::Panel &p = r.panels[0];
    CHECK(p.size == 6.0f && p.opacity == 0.5f);
    CHECK(p.margin == 7.0f);  // "lots" is not a margin: the default
    CHECK(p.shadows.size() == 1 && p.shadows[0].blur == 0.2f && p.shadows[0].opacity == 0.6f);
    CHECK(p.backdrop == 0.4f && p.backdropShape == skin::Shape::Plate);
    CHECK(p.lines[0].gap == 1.5f);
    const skin::Text &t = p.lines[0].texts[0];
    CHECK(t.color == 0xFFFF8000u && t.size == 0.5f && t.strike);
    r = Render(markup, At(), {{L"big", L"12"}, {L"ink", L"#00FF00"}});
    CHECK(r.panels[0].size == 12.0f && r.panels[0].lines[0].texts[0].color == 0xFF00FF00u);
    r = Render(markup, At(), {{L"big", L"99"}});  // out of range: the default
    CHECK(r.panels[0].size == 6.0f);
}

TEST(alcrender_bars_take_a_fraction) {
    data::Snapshot s;
    s.battery.state = data::BatteryState::Discharging;
    s.battery.percent = 76;
    const std::wstring markup = L"<panel><line><text>{Battery.percent}%</text><bar value={Battery.level} length=\"4\"/>"
                                L"<text>{Battery.state}</text></line></panel>";
    skin::Resolved r = Render(markup, At(&s));
    CHECK(Words(r) == L"76%  discharging");
    const skin::Text &bar = r.panels[0].lines[0].texts[1];
    CHECK(bar.bar && bar.literal && std::fabs(bar.fraction - 0.76f) < 1e-6f && bar.length == 4.0f);
    r = Render(markup, At(nullptr));
    CHECK(r.panels[0].lines[0].texts[1].fraction < 0.0f);  // no battery: no bar
    CHECK(Words(r) == L"%  none");
}

TEST(alcrender_reads_what_it_names) {
    auto reads = [](const std::wstring &markup) { return alc::Instance(Compile(kMeta + markup), {}).reads(); };
    alc::Reads r = reads(L"<panel><text>{Time.text}</text></panel>");
    CHECK(!r.seconds && !r.battery && !r.media && !r.playback && !r.audio);
    CHECK(reads(L"<panel><text>{Time.second}</text></panel>").seconds);
    CHECK(reads(L"<panel>{@const t = Time}<text>{t.second}</text></panel>").seconds);
    r = reads(L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>" L"<panel><bar value={Media.progress}/><text>{Media.title}</text></panel>");
    CHECK(r.media && r.playback && !r.seconds);
    CHECK(!reads(L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>" L"<panel><text>{Media.title}</text></panel>").playback);
    CHECK(reads(L"<panel><text>{Power.status}</text></panel>").battery);
    CHECK(reads(L"<panel>{#if true}<spectrum/>{/if}</panel>").audio);
}

TEST(alcrender_limits_a_runaway_component) {
    // An {#each} over many items stops at the most one line holds.
    const skin::Resolved r = Render(L"<panel><line>{#each {1,2,3,4,5,6,7,8,9,10} as a}{#each {1,2,3,4,5,6,7,8,9,10} as b}"
                                    L"<text>{a * b}</text>{/each}{/each}</line></panel>");
    CHECK(r.panels.size() == 1 && r.panels[0].lines[0].texts.size() == alc::kMaxItems);
}

TEST(alcrender_draws_on_a_picture) {
    const auto c = Compile(kMeta + L"<panel anchor=\"center\" size=\"10\"><line><text color=\"#FF0000\">{Time.hour}</text>"
                                   L"<bar value={0.5} length=\"3\" color=\"#00FF00\"/></line></panel>");
    CHECK(c != nullptr);
    if (!c) return;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    Picture out;
    SkinPreview preview;
    std::vector<SkinView::Bound> bounds;
    CHECK(preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true,
                         ClockStyle{}, kUs, Friday(), &out, &bounds));
    int red = 0, green = 0;
    for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) {
        red += out.bgra[i + 2] > 180 && out.bgra[i + 1] < 60;
        green += out.bgra[i + 1] > 180 && out.bgra[i + 2] < 60;
    }
    CHECK(red > 50);    // "21" in red
    CHECK(green > 20);  // half a bar in green
    CHECK(!bounds.empty() && bounds[0].key == L"p1");
}

TEST(alcrender_asset_paths) {
    CHECK(alc::IsAssetPath(L"assets/sun.png"));
    CHECK(alc::IsAssetPath(L"assets/icons/Weather-01.SVG"));
    CHECK(!alc::IsAssetPath(L"assets/../secret.png"));
    CHECK(!alc::IsAssetPath(L"assets/.hidden.png"));
    CHECK(!alc::IsAssetPath(L"assets//sun.png"));
    CHECK(!alc::IsAssetPath(L"lib/sun.png"));
    CHECK(!alc::IsAssetPath(L"assets/sun.exe"));
    CHECK(!alc::IsAssetPath(L"assets/sun"));
    CHECK(!alc::IsAssetPath(L"assets\\sun.png"));
    CHECK(!alc::IsAssetPath(L"C:/assets/sun.png"));
    CHECK(alc::ImageFile(L"D:\\c", L"assets/icons/sun.png") == L"D:\\c\\images\\icons\\sun.png.bmp");
    // Sounds are assets too, but not images; they are kept decoded under sounds\.
    CHECK(alc::IsAssetPath(L"assets/click.wav") && alc::IsSoundPath(L"assets/bells/Hour.MP3") && !alc::IsImagePath(L"assets/click.wav"));
    CHECK(alc::IsImagePath(L"assets/sun.png") && !alc::IsSoundPath(L"assets/sun.png"));
    for (const wchar_t *e : {L"wav", L"mp3", L"m4a", L"aac", L"flac", L"wma"}) CHECK(alc::IsSoundPath(std::wstring(L"assets/a.") + e));
    CHECK(!alc::IsSoundPath(L"assets/a.ogg") && !alc::IsSoundPath(L"assets/../a.wav") && !alc::IsSoundPath(L"sounds/a.wav"));
    CHECK(alc::ImageFile(L"D:\\c", L"assets/click.wav").empty());
    CHECK(alc::SoundFile(L"D:\\c", L"assets/bells/hour.mp3") == L"D:\\c\\sounds\\bells\\hour.mp3.wav");
    CHECK(alc::SoundFile(L"D:\\c", L"assets/sun.png").empty());
    CHECK(alc::IsSoundFile(L"sounds/bells/hour.mp3.wav") && alc::IsSoundFile(L"sounds/click.wav.wav"));
    CHECK(!alc::IsSoundFile(L"sounds/click.wav") && !alc::IsSoundFile(L"sounds/sun.png.wav") && !alc::IsSoundFile(L"images/a.wav.wav"));
    CHECK(alc::ImagePartOf(L"images/click.wav.bmp") == alc::ImagePart::None);
    CHECK(alc::ImageFile(L"D:\\c", L"assets/../x.png").empty());
}

TEST(alcrender_images_and_shapes) {
    data::Snapshot s;
    s.battery.state = data::BatteryState::Discharging;
    s.battery.percent = 75;
    const skin::Resolved r =
        Render(L"<panel><line><image src=\"assets/sun.png\" size=\"1.5\" radius=\"0.2\"/>"
               L"<shape kind=\"ring\" width=\"1\" height=\"1\" sweep={Battery.level * 360} thickness=\"0.2\" stroke=\"#808080\"/>"
               L"<image src={'assets/../x.png'}/><shape/></line></panel>",
               At(&s));
    CHECK(r.panels.size() == 1 && r.panels[0].lines[0].texts.size() == 4);
    const auto &t = r.panels[0].lines[0].texts;
    CHECK(t[0].image && t[0].value == L"assets/sun.png" && t[0].size == 1.5f && t[0].radius == 0.2f && t[0].name == L"i1");
    CHECK(t[1].shape && t[1].figure == L"ring" && t[1].sweep == 270.0f && t[1].thickness == 0.2f && t[1].stroke == 0xFF808080u);
    CHECK(t[2].image && t[2].value.empty());  // not an asset: nothing to draw
    CHECK(t[3].shape && t[3].figure == L"rect" && t[3].length == 1.0f && t[3].name == L"s2");
    alc::Component c;
    std::wstring error;
    CHECK(!alc::Parse(ToUtf8(kMeta + L"<panel><image/></panel>"), &c, &error) && error.find(L"needs a src") != std::wstring::npos);
    CHECK(!alc::Parse(ToUtf8(kMeta + L"<panel><image src=\"x.png\"/></panel>"), &c, &error));
    CHECK(!alc::Parse(ToUtf8(kMeta + L"<panel><shape kind=\"star\"/></panel>"), &c, &error));
}

TEST(alcrender_premultiplied_bitmaps_keep_alpha) {
    const uint8_t pixels[] = {200, 100, 50, 128, 10, 20, 30, 255};
    const std::vector<uint8_t> file = bitmap::BuildPremultiplied(2, 1, pixels, sizeof pixels);
    CHECK(file.size() == bitmap::kHeaderBytes + 8);
    CHECK(file[bitmap::kHeaderBytes + 0] == 128 && file[bitmap::kHeaderBytes + 1] == 100 && file[bitmap::kHeaderBytes + 3] == 128);
    CHECK(file[bitmap::kHeaderBytes + 4] == 10 && file[bitmap::kHeaderBytes + 7] == 255);
    int w = 0, h = 0;
    CHECK(bitmap::ReadSize(file.data(), file.size(), file.size(), &w, &h) && w == 2 && h == 1);
}

TEST(alcrender_draws_images_from_its_folder) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring dir = std::wstring(temp) + L"alc-images-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW((dir + L"\\assets").c_str(), nullptr);
    // A red square as a PNG, and a green circle as an SVG.
    std::vector<uint8_t> red((size_t)16 * 16 * 4);
    for (size_t i = 0; i < red.size(); i += 4) red[i] = 0, red[i + 1] = 0, red[i + 2] = 255, red[i + 3] = 255;
    std::vector<uint8_t> png;
    std::wstring why;
    CHECK(image::EncodePng(16, 16, red.data(), red.size(), &png, &why));
    std::ofstream(dir + L"\\assets\\red.png", std::ios::binary).write((const char *)png.data(), (std::streamsize)png.size());
    std::ofstream(dir + L"\\assets\\dot.svg", std::ios::binary)
        << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10\"><circle cx=\"5\" cy=\"5\" r=\"5\" fill=\"#00FF00\"/></svg>";

    const auto images = SourceImages(dir);
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    CHECK(images->Load(L"assets/dot.svg", &w, &h, &px) && w == kSvgSide && h == kSvgSide);
    if (px.size() == (size_t)w * h * 4) {
        const size_t middle = ((size_t)(h / 2) * w + w / 2) * 4, corner = 0;
        CHECK(px[middle + 1] > 240 && px[middle + 3] > 240);  // green inside
        CHECK(px[corner + 3] == 0);                           // clear outside the circle
    }
    CHECK(!images->Load(L"assets/missing.png", &w, &h, &px));

    const auto c = Compile(kMeta + L"<panel anchor=\"center\" size=\"20\"><line><image src=\"assets/red.png\"/>"
                                   L"<image src=\"assets/dot.svg\" space=\"0.5\"/><shape kind=\"ellipse\" color=\"#0000FF\" space=\"0.5\"/></line></panel>");
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    Picture out;
    SkinPreview preview;
    CHECK(c && preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}, images), true,
                              ClockStyle{}, kUs, Friday(), &out));
    int reds = 0, greens = 0, blues = 0;
    for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) {
        reds += out.bgra[i + 2] > 200 && out.bgra[i + 1] < 40 && out.bgra[i] < 40;
        greens += out.bgra[i + 1] > 200 && out.bgra[i + 2] < 40 && out.bgra[i] < 40;
        blues += out.bgra[i] > 200 && out.bgra[i + 1] < 40 && out.bgra[i + 2] < 40;
    }
    CHECK(reds > 1000 && greens > 1000 && blues > 1000);
    secure::RemoveTree(dir);
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(alcrender_reads_the_machine_network_and_keyboard_apart) {
    auto reads = [](const std::wstring &markup) { return alc::Instance(Compile(kMeta + markup), {}).reads(); };
    alc::Reads r = reads(L"<panel><text>{System.cpu} {System.uptime}</text></panel>");
    CHECK(r.machine && !r.system && !r.network && !r.keyboard);
    r = reads(L"<panel><text>{System.volume}</text></panel>");
    CHECK(r.system && !r.machine);
    r = reads(L"<panel>{@const s = System}<text>{s.gpu}</text></panel>");
    CHECK(r.system && r.machine);
    r = reads(L"<panel><text>{Network.name} {Keyboard.caps}</text></panel>");
    CHECK(r.network && r.keyboard && !r.machine && !r.system);
}

TEST(alcrender_shows_the_machine_network_and_keyboard) {
    data::Snapshot s;
    s.machine.cpu = 0.234f;
    s.machine.memory = 0.58f;
    s.machine.memoryUsed = 9.0 * (1ull << 30);
    s.machine.memoryTotal = 16.0 * (1ull << 30);
    s.machine.disk = 0.62f;
    s.machine.diskFree = 1000.7;
    s.machine.diskTotal = 4000.0;
    s.machine.bootAt = 1000ull * 10000000ull;
    s.machine.restart = true;
    s.network.state = data::NetworkState::Internet;
    s.network.kind = data::NetworkKind::Wifi;
    s.network.name = L"Home";
    s.network.signal = 0.8f;
    s.keyboard.caps = 1;
    s.keyboard.language = L"zh-CN";
    alc::Moment m = At(&s);
    m.utc = (1000ull + 3 * 3600 + 7) * 10000000ull;
    const std::wstring markup =
        L"<panel><line><text>{System.cpu} {System.memory} {string.format('%.0f', System.memoryUsed / 2^30)}/"
        L"{string.format('%.0f', System.memoryTotal / 2^30)} {System.disk} {System.diskFree}/{System.diskTotal}</text></line>"
        L"<line><text>{System.gpu or 'nogpu'} {System.uptime} {System.restart}</text></line>"
        L"<line><text>{Network.state} {Network.kind} {Network.name} {Network.signal}</text></line>"
        L"<line><text>{Keyboard.caps} {Keyboard.language}</text></line></panel>";
    CHECK(Words(Render(markup, m)) == L"0.23 0.58 9/16 0.62 1000/4000|nogpu 10807 true|internet wifi Home 0.8|true zh-CN");
    // Nothing read yet: no values, the network none, Caps Lock not known.
    data::Snapshot none;
    CHECK(Words(Render(L"<panel><text>{System.cpu}/{System.uptime}/{System.restart}/{Network.state}/{Network.name}/"
                       L"{Keyboard.caps}/{Keyboard.language}</text></panel>",
                       At(&none))) == L"///none///");
    CHECK(Words(Render(L"<panel><text>{Network.state} {Network.kind}</text></panel>", At(nullptr))) == L"none none");
}

TEST(alcrender_charts_take_a_list_or_words) {
    data::Snapshot s;
    s.machine.cpuHistory = {0.1f, 0.25f, 0.5f};
    s.machine.bootAt = 1;
    skin::Resolved r = Render(L"<panel><line><chart values={System.cpuHistory} kind=\"area\" min=\"0\" max=\"1\" count=\"60\"/>"
                              L"<chart values={ {1, true, 3.123456} }/><chart values=\"4 - 5\"/>"
                              L"<chart values={System.memoryHistory}/></line></panel>",
                              At(&s));
    CHECK(r.panels.size() == 1 && r.panels[0].lines.size() == 1);
    const auto &texts = r.panels[0].lines[0].texts;
    // No memory history yet: that chart keeps its room and draws nothing, as a bar with no value.
    CHECK(texts.size() == 4);
    if (texts.size() < 4) return;
    CHECK(texts[3].chart && texts[3].series.empty());
    CHECK(texts[0].chart && texts[0].plot == L"area" && texts[0].series == std::vector<float>({0.1f, 0.25f, 0.5f}) &&
          texts[0].low == 0.0f && texts[0].high == 1.0f && texts[0].slots == 60);
    CHECK(texts[1].series.size() == 3 && texts[1].series[1] == skin::kChartGap && std::fabs(texts[1].series[2] - 3.1235f) < 1e-4f);
    CHECK(texts[2].series == std::vector<float>({4.0f, skin::kChartGap, 5.0f}));
    // A list longer than a chart draws keeps its newest values.
    std::wstring list = L"{ {";
    for (size_t i = 0; i < skin::kMaxSeries + 10; ++i) list += std::to_wstring(i) + L",";
    list += L"} }";
    r = Render(L"<panel><line><chart values=" + list + L"/></line></panel>");
    CHECK(!r.panels.empty() && !r.panels[0].lines.empty() && r.panels[0].lines[0].texts.size() == 1);
    if (!r.panels.empty() && !r.panels[0].lines.empty() && !r.panels[0].lines[0].texts.empty()) {
        const std::vector<float> &kept = r.panels[0].lines[0].texts[0].series;
        CHECK(kept.size() == skin::kMaxSeries && kept.front() == 10.0f && kept.back() == (float)(skin::kMaxSeries + 9));
    }
    auto reads = [](const std::wstring &markup) { return alc::Instance(Compile(kMeta + markup), {}).reads(); };
    CHECK(reads(L"<panel><line><chart values={System.gpuHistory}/></line></panel>").machine);
}

TEST(alcrender_draws_a_chart) {
    // Two bars: nothing at 0, all the way up at 1, so all the green is in the right half.
    const auto c = Compile(kMeta + L"<panel anchor=\"center\" size=\"10\"><line>"
                                   L"<chart kind=\"bar\" values=\"0 1\" min=\"0\" max=\"1\" gap=\"0\" width=\"4\" color=\"#00FF00\"/>"
                                   L"</line></panel>");
    CHECK(c != nullptr);
    if (!c) return;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    Picture out;
    SkinPreview preview;
    CHECK(preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true,
                         ClockStyle{}, kUs, Friday(), &out, nullptr));
    int left = 0, right = 0;
    for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) {
        if (!(out.bgra[i + 1] > 180 && out.bgra[i + 2] < 60)) continue;
        ((i / 4) % 640 < 320 ? left : right)++;
    }
    CHECK(right > 500);
    CHECK(left == 0);
}
