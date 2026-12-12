// Drawing format 2 components: markup evaluated into panels and the boxes they hold (alcrender.h), and
// drawn by the component renderer.
#include <algorithm>
#include <chrono>
#include <cstdio>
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
#include "boxes.h"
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

using boxes::Words;

// What the <img>s show, in order.
std::vector<std::wstring> Shown(const skin::Resolved &r) {
    std::vector<std::wstring> out;
    for (const skin::Box *b : boxes::All(r, L"img")) out.push_back(b->item ? b->item->value : L"(none)");
    return out;
}

}  // namespace

TEST(alcrender_reads_the_time_and_the_session) {
    const alc::Moment m = At();
    const skin::Resolved r = Render(L"<div anchor=\"top-right\" size=\"5\"><p><b>{Time.text}</b> <small>{Time.ampm}</small></p>"
                                    L"<p>{Time.hour}:{string.format('%02d', Time.minute)} {Time.weekday}</p>"
                                    L"<p>{Session.state} {Session.user}</p></div>");
    CHECK(r.panels.size() == 1);
    const skin::Panel &p = r.panels[0];
    CHECK(p.anchor == 2 && p.size == 5.0f);
    CHECK(Words(r) == FillText(L"{time}", kUs, ClockStyle{}, m.local) + L" PM|21:05 5|locked someone");
    const skin::Box *b = boxes::First(r, L"b");
    CHECK(b && b->style.fontWeight == 700 && boxes::TextOf(*b) == FillText(L"{time}", kUs, ClockStyle{}, m.local));
    CHECK(Words(Render(L"<div>{Session.state}{Session.user}</div>", At(nullptr, false))) == L"startup");
}

TEST(alcrender_blocks_choose_and_repeat) {
    const std::wstring markup =
        L"<div>{#if Session.state == 'locked'}<p>in</p>{:else}<p>out</p>{/if}"
        L"{#each {'a', 'b', 'c'} as x, i}<p>{i}{x}</p>{/each}"
        L"{#each Store.nothing as x}<p></p>{:else}<p>none</p>{/each}"
        L"{@const n = 2 * 3}<p>{n}</p></div>";
    CHECK(Words(Render(markup)) == L"in|1a|2b|3c|none|6");
    CHECK(Words(Render(markup, At(nullptr, false))) == L"out|1a|2b|3c|none|6");
    // A <div> a block leaves out is no panel; one left empty is a panel with nothing in it, as CSS
    // would still paint its background.
    const skin::Resolved empty = Render(L"{#if false}<div>x</div>{/if}<div>{#if false}y{/if}</div>");
    CHECK(empty.panels.size() == 1 && empty.panels[0].root && empty.panels[0].root->children.empty());
}

TEST(alcrender_nil_draws_nothing) {
    const skin::Resolved r = Render(L"<div><p><span>{Store.missing}</span><span>{Store.missing or '--'}°</span>"
                                    L"<span>a{Store.missing}b</span></p></div>");
    CHECK(Words(r) == L"--°ab");
    CHECK(boxes::All(r, L"span").size() == 3 && boxes::TextOf(*boxes::All(r, L"span")[0]).empty());
}

TEST(alcrender_words_straight_in_a_panel_are_its_own_row) {
    CHECK(Words(Render(L"<div>a {#each {1, 2} as n}<span>{n} </span>{/each}<p>b</p>c</div>")) == L"a 1 2 c|b");
}

TEST(alcrender_attributes_and_styles_are_evaluated_and_checked) {
    const std::wstring markup = L"<settings><number id=\"big\" label=\"大小\" default=\"6\" min=\"1\" max=\"20\"/>"
                                L"<color id=\"ink\" label=\"颜色\" default=\"#FF8000\"/></settings>"
                                L"<div size={Settings.big} margin={'lots'} style:opacity={0.5}>"
                                L"<p style=\"margin-top: {1 + 0.5}em\"><span style:color={Settings.ink} style:font-size=\"{1 / 2}em\" "
                                L"style=\"text-decoration: line-through\">x</span></p></div>";
    skin::Resolved r = Render(markup);
    CHECK(r.panels.size() == 1);
    const skin::Panel &p = r.panels[0];
    CHECK(p.size == 6.0f && p.root && p.root->style.opacity == 0.5f);
    CHECK(p.margin == 7.0f);  // "lots" is not a margin: the default
    const skin::Box *row = boxes::First(r, L"p");
    CHECK(row && row->style.margin[0].rem == 1.5f);
    const skin::Box *t = boxes::First(r, L"span");
    CHECK(t && t->style.color.Argb() == 0xFFFF8000u && t->style.lineThrough);
    CHECK(t && t->style.fontSize.rem == 0.5f);
    r = Render(markup, At(), {{L"big", L"12"}, {L"ink", L"#00FF00"}});
    t = boxes::First(r, L"span");
    CHECK(r.panels[0].size == 12.0f && t && t->style.color.Argb() == 0xFF00FF00u);
    r = Render(markup, At(), {{L"big", L"99"}});  // out of range: the default
    CHECK(r.panels[0].size == 6.0f);
}

TEST(alcrender_a_bar_is_a_track_and_a_fill) {
    data::Snapshot s;
    s.battery.state = data::BatteryState::Discharging;
    s.battery.percent = 76;
    const std::wstring markup = L"<div><p>{Battery.percent}% "
                                L"{#if Battery.level}<span class=\"track\"><span class=\"fill\" style:width={Battery.level * 100 .. '%'}></span></span>{/if}"
                                L" {Battery.state}</p></div>";
    skin::Resolved r = Render(markup, At(&s));
    CHECK(Words(r) == L"76% discharging");
    const std::vector<const skin::Box *> spans = boxes::All(r, L"span");
    CHECK(spans.size() == 2 && std::fabs(spans[1]->style.width.pct - 76.0f) < 1e-4f);
    r = Render(markup, At(nullptr));
    CHECK(boxes::All(r, L"span").empty());  // no battery: no bar
    CHECK(Words(r) == L"% none");
}

TEST(alcrender_reads_what_it_names) {
    auto reads = [](const std::wstring &markup) { return alc::Instance(Compile(kMeta + markup), {}).reads(); };
    alc::Reads r = reads(L"<div>{Time.text}</div>");
    CHECK(!r.seconds && !r.battery && !r.media && !r.playback && !r.audio);
    CHECK(reads(L"<div>{Time.second}</div>").seconds);
    CHECK(reads(L"<div>{@const t = Time}{t.second}</div>").seconds);
    r = reads(L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>"
              L"<div><span style:width={Media.progress * 100 .. '%'}></span>{Media.title}</div>");
    CHECK(r.media && r.playback && !r.seconds);
    CHECK(!reads(L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>" L"<div>{Media.title}</div>").playback);
    CHECK(reads(L"<div>{Power.status}</div>").battery);
    CHECK(reads(L"<div>{#if true}<spectrum/>{/if}</div>").audio);
}

TEST(alcrender_limits_a_runaway_component) {
    // An {#each} over many items stops at the most boxes one evaluation makes.
    const skin::Resolved r = Render(L"<div><p>{#each {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40} as a}"
                                    L"{#each {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40} as b}"
                                    L"<span>{a * b}</span>{/each}{/each}</p></div>");
    const size_t spans = boxes::All(r, L"span").size();
    CHECK(r.panels.size() == 1 && spans > 0 && spans < 1600);
}

namespace {

// A list of `n` ones, as an expression.
std::wstring Ones(size_t n) {
    std::wstring list = L"{";
    for (size_t i = 0; i < n; ++i) list += i ? L",1" : L"1";
    return list + L"}";
}

// Seconds `f` takes.
template <class F>
double Seconds(F &&f) {
    const auto start = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

}  // namespace

// Each time an {#each} goes round and each element or words it reaches cost a step of the
// evaluation's budget, as an expression's steps do: loops inside loops with nothing to evaluate in
// them (a thousand times a thousand times a thousand) stop when the budget does, instead of going
// round for minutes.
TEST(alcrender_each_counts_against_the_budget) {
    const std::wstring list = L"{@const L = " + Ones(1000) + L"}";
    skin::Resolved r;
    double took = Seconds([&] { r = Render(L"<div><p>" + list + L"{#each L as a}{#each L as b}{#each L as c}x{/each}{/each}{/each}</p></div>"); });
    std::printf("  three loops of words: %.3f s\n", took);
    CHECK(took < 2.0);
    const std::wstring words = Words(r);
    CHECK(r.panels.size() == 1 && !words.empty() && words.size() <= 2048);  // at most the boxes of one evaluation
    // An element as the body, and panels made in a loop: the same.
    took = Seconds([&] { r = Render(L"<div><p>" + list + L"{#each L as a}{#each L as b}{#each L as c}<span>x</span>{/each}{/each}{/each}</p></div>"); });
    std::printf("  three loops of elements: %.3f s\n", took);
    CHECK(took < 2.0 && r.panels.size() == 1 && !boxes::All(r, L"span").empty());
    took = Seconds([&] { r = Render(list + L"{#each L as a}{#each L as b}{#each L as c}<div><p>x</p></div>{/each}{/each}{/each}"); });
    std::printf("  three loops of panels: %.3f s\n", took);
    CHECK(took < 2.0 && r.panels.size() == alc::kMaxPanels);
    // What fits the budget is all drawn: a thousand rounds of an element with words in it.
    r = Render(L"<div><p>" + list + L"{#each L as a, i}<span>{i}</span>{/each}</p></div>");
    const std::vector<const skin::Box *> spans = boxes::All(r, L"span");
    CHECK(spans.size() == 1000 && boxes::TextOf(*spans.back()) == L"1000");
}

// Selectors whose combinators look at many elements for each of many elements stop matching once the
// evaluation's matching budget (css::kMatchSteps) is spent: sixteen parts joined by ~ over a thousand
// siblings took seconds even with each part tried once a match.
TEST(alcrender_matching_selectors_is_bounded) {
    std::wstring spans, rule = L".a";
    for (int i = 0; i < 2000; ++i) spans += L"<span>x</span>";
    for (int i = 0; i < 15; ++i) rule += L" ~ span";
    skin::Resolved r;
    const double took = Seconds([&] { r = Render(L"<div><p>" + spans + L"</p></div>\n<style>\n" + rule + L" { color: red; }\n</style>\n"); });
    std::printf("  sixteen parts joined by ~ over the siblings: %.3f s\n", took);
    CHECK(took < 2.0 && r.panels.size() == 1 && !boxes::All(r, L"span").empty());
}

// A sheet of twenty thousand declarations over a thousand elements, words of four thousand
// characters a thousand times: styling stops when the evaluation's style budget (css::kStyleSteps)
// is spent, and the words laid out stop at kMaxAllWords characters.
TEST(alcrender_styles_and_words_are_bounded) {
    std::wstring spans, declarations;
    for (int i = 0; i < 1000; ++i) spans += L"<span>x</span>";
    for (int i = 0; i < 20000; ++i) declarations += L"color: red; ";
    skin::Resolved r;
    double took = Seconds([&] { r = Render(L"<div><p>" + spans + L"</p></div>\n<style>\nspan { " + declarations + L"}\n</style>\n"); });
    std::printf("  twenty thousand declarations over a thousand spans: %.3f s\n", took);
    const std::vector<const skin::Box *> styled = boxes::All(r, L"span");
    CHECK(took < 2.0 && styled.size() == 1000);
    CHECK(styled.front()->style.color.Argb() == 0xFFFF0000u && styled.back()->style.color.Argb() != 0xFFFF0000u);
    took = Seconds([&] {
        r = Render(L"<div><p>{@const W = \"" + std::wstring(4000, L'w') + L"\"}{@const L = " + Ones(1000) + L"}{#each L as a}<span>{W}</span>{/each}</p></div>");
    });
    std::printf("  a thousand words of four thousand characters: %.3f s\n", took);
    CHECK(took < 2.0 && Words(r).size() == alc::kMaxAllWords);
}

// t() makes a string as .. and string.format do: past 4096 characters it is nil. Placeholders filled
// with what another t() made (each a hundred times over) no longer build tens of millions of them.
TEST(alcrender_long_words_from_t_are_nil) {
    std::wstring key;
    for (int i = 0; i < 100; ++i) key += L"{a}";
    const std::wstring markup = L"<div><p>{@const K = \"" + key + L"\"}{@const W = \"" + std::wstring(4000, L'x') + L"\"}"
                                L"[{len(t(K, {a = t(K, {a = W})}))}][{len(t(K, {a = \"xy\"}))}][{len(t(\"{a}{a}\", {a = sub(W, 1, 2048)}))}]"
                                L"[{len(t(\"{a}{a}x\", {a = sub(W, 1, 2048)}))}]</p></div>";
    skin::Resolved r;
    const double took = Seconds([&] { r = Render(markup); });
    std::printf("  t() inside t(): %.3f s\n", took);
    CHECK(took < 2.0);
    // The inner t() is nil, so the outer one leaves its placeholders as written: 300 characters.
    CHECK(Words(r) == L"[300][200][4096][]");
}

TEST(alcrender_draws_on_a_picture) {
    const auto c = Compile(kMeta + L"<div anchor=\"center\" size=\"10\"><p><span style=\"color: #FF0000\">{Time.hour}</span>"
                                   L"<span style=\"display: inline-block; width: 1.5em; height: 0.3em; background: #00FF00\"></span></p></div>");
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
    CHECK(green > 20);  // a green bar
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

TEST(alcrender_images_and_drawings) {
    data::Snapshot s;
    s.battery.state = data::BatteryState::Discharging;
    s.battery.percent = 75;
    const skin::Resolved r =
        Render(L"<div><p><img src=\"assets/sun.png\" style=\"height: 1.5em; border-radius: 0.2em\"/>"
               L"<svg viewBox=\"0 0 24 24\" style=\"width: 1em; height: 1em\"><circle cx=\"12\" cy=\"12\" r=\"10\" fill=\"none\" stroke=\"#808080\" "
               L"stroke-width=\"2\" pathLength=\"100\" stroke-dasharray=\"{Battery.level * 100} 100\"/></svg>"
               L"<img src={'assets/../x.png'}/></p></div>",
               At(&s));
    CHECK(Shown(r) == std::vector<std::wstring>({L"assets/sun.png", L""}));  // not an asset: nothing to draw
    const skin::Box *sun = boxes::First(r, L"img");
    CHECK(sun && sun->style.height.rem == 1.5f && sun->style.radius[0][0].rem == 0.2f);
    const skin::Box *ring = boxes::First(r, L"svg");
    CHECK(ring && ring->svg);
    alc::Component c;
    std::wstring error;
    CHECK(!alc::Parse(ToUtf8(kMeta + L"<div><img/></div>"), &c, &error) && error.find(L"needs a src") != std::wstring::npos);
    CHECK(!alc::Parse(ToUtf8(kMeta + L"<div><img src=\"x.png\"/></div>"), &c, &error));
    CHECK(!alc::Parse(ToUtf8(kMeta + L"<div><svg><star/></svg></div>"), &c, &error));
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

    const auto c = Compile(kMeta + L"<div anchor=\"center\" size=\"20\"><p><img src=\"assets/red.png\"/>"
                                   L"<img src=\"assets/dot.svg\" style=\"margin-left: 0.5em\"/>"
                                   L"<span style=\"display: inline-block; width: 1em; height: 1em; margin-left: 0.5em; border-radius: 50%; background: #0000FF\">"
                                   L"</span></p></div>");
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
    alc::Reads r = reads(L"<div>{System.cpu} {System.uptime}</div>");
    CHECK(r.machine && !r.system && !r.network && !r.keyboard);
    r = reads(L"<div>{System.volume}</div>");
    CHECK(r.system && !r.machine);
    r = reads(L"<div>{@const s = System}{s.gpu}</div>");
    CHECK(r.system && r.machine);
    r = reads(L"<div>{Network.name} {Keyboard.caps}</div>");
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
        L"<div><p>{System.cpu} {System.memory} {string.format('%.0f', System.memoryUsed / 2^30)}/"
        L"{string.format('%.0f', System.memoryTotal / 2^30)} {System.disk} {System.diskFree}/{System.diskTotal}</p>"
        L"<p>{System.gpu or 'nogpu'} {System.uptime} {System.restart}</p>"
        L"<p>{Network.state} {Network.kind} {Network.name} {Network.signal}</p>"
        L"<p>{Keyboard.caps} {Keyboard.language}</p></div>";
    CHECK(Words(Render(markup, m)) == L"0.23 0.58 9/16 0.62 1000/4000|nogpu 10807 true|internet wifi Home 0.8|true zh-CN");
    // Nothing read yet: no values, the network none, Caps Lock not known.
    data::Snapshot none;
    CHECK(Words(Render(L"<div>{System.cpu}/{System.uptime}/{System.restart}/{Network.state}/{Network.name}/"
                       L"{Keyboard.caps}/{Keyboard.language}</div>",
                       At(&none))) == L"///none///");
    CHECK(Words(Render(L"<div>{Network.state} {Network.kind}</div>", At(nullptr))) == L"none none");
}

TEST(alcrender_charts_take_a_list_or_words) {
    data::Snapshot s;
    s.machine.cpuHistory = {0.1f, 0.25f, 0.5f};
    s.machine.bootAt = 1;
    skin::Resolved r = Render(L"<div><p><chart values={System.cpuHistory} kind=\"area\" min=\"0\" max=\"1\" count=\"60\"/>"
                              L"<chart values={ {1, true, 3.123456} }/><chart values=\"4 - 5\"/>"
                              L"<chart values={System.memoryHistory}/></p></div>",
                              At(&s));
    const std::vector<const skin::Box *> charts = boxes::All(r, L"chart");
    // No memory history yet: that chart keeps its room and draws nothing.
    CHECK(charts.size() == 4);
    if (charts.size() < 4 || !charts[0]->item || !charts[1]->item || !charts[2]->item || !charts[3]->item) return;
    CHECK(charts[3]->item->chart && charts[3]->item->series.empty());
    const skin::Text &area = *charts[0]->item;
    CHECK(area.chart && area.plot == L"area" && area.series == std::vector<float>({0.1f, 0.25f, 0.5f}) && area.low == 0.0f &&
          area.high == 1.0f && area.slots == 60);
    CHECK(charts[1]->item->series.size() == 3 && charts[1]->item->series[1] == skin::kChartGap &&
          std::fabs(charts[1]->item->series[2] - 3.1235f) < 1e-4f);
    CHECK(charts[2]->item->series == std::vector<float>({4.0f, skin::kChartGap, 5.0f}));
    // A list longer than a chart draws keeps its newest values.
    std::wstring list = L"{ {";
    for (size_t i = 0; i < skin::kMaxSeries + 10; ++i) list += std::to_wstring(i) + L",";
    list += L"} }";
    r = Render(L"<div><chart values=" + list + L"/></div>");
    const skin::Box *chart = boxes::First(r, L"chart");
    CHECK(chart && chart->item);
    if (chart && chart->item) {
        const std::vector<float> &kept = chart->item->series;
        CHECK(kept.size() == skin::kMaxSeries && kept.front() == 10.0f && kept.back() == (float)(skin::kMaxSeries + 9));
    }
    // A chart's stroke-width and fill-opacity, and a spectrum's stroke, are their own: the line's width
    // and the fill's opacity, not SVG's properties of the same names for CSS.
    r = Render(L"<div><chart values=\"1 2\" stroke-width=\"0.2\" fill-opacity=\"0.7\"/><spectrum stroke=\"0.15\"/></div>");
    const skin::Box *drawn = boxes::First(r, L"chart"), *bands = boxes::First(r, L"spectrum");
    CHECK(drawn && drawn->item && drawn->item->strokeWidth == 0.2f && drawn->item->fillOpacity == 0.7f);
    CHECK(bands && bands->item && bands->item->audio.stroke == 0.15f);
    auto reads = [](const std::wstring &markup) { return alc::Instance(Compile(kMeta + markup), {}).reads(); };
    CHECK(reads(L"<div><chart values={System.gpuHistory}/></div>").machine);
}

TEST(alcrender_draws_a_chart) {
    // Two bars: nothing at 0, all the way up at 1, so all the green is in the right half.
    const auto c = Compile(kMeta + L"<div anchor=\"center\" size=\"10\">"
                                   L"<chart kind=\"bar\" values=\"0 1\" min=\"0\" max=\"1\" gap=\"0\" style=\"width: 4em; color: #00FF00\"/>"
                                   L"</div>");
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
