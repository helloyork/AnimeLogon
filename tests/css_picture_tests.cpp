// Pictures from data as CSS background images: url({Media.cover}), url({User.picture}), a photo the
// person chose (url({Settings.photo})) and a picture a backend made (url({Store.art})) are drawn as an
// <img>'s src would draw them, through a var() too; a component that may not read the data does not
// compile, and a picture from data written out in the markup is refused wherever it is written.
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/css.h"
#include "animelogon/data.h"
#include "animelogon/skinpreview.h"
#include "animelogon/text.h"
#include "boxes.h"
#include "check.h"

using namespace animelogon;

namespace {

const std::wstring kMeta = L"<meta format=\"2\" name=\"Backgrounds\"/>\n";
const std::wstring kBoth = L"<permissions><media allow=\"cover\" description=\"What plays\"/>"
                           L"<user allow=\"picture\" description=\"Your picture\"/></permissions>\n";
const RegionalFormat kUs{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};

std::shared_ptr<const alc::Component> Compile(const std::wstring &text, std::wstring *error = nullptr) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(kMeta + text), c.get(), &why)) {
        if (error) *error = why;
        else std::printf("  %ls\n", why.c_str());
        return nullptr;
    }
    return c;
}

// Why `text` does not compile; empty when it does.
std::wstring Refused(const std::wstring &text) {
    std::wstring error;
    return Compile(text, &error) ? std::wstring() : error;
}

// A picture of one colour, premultiplied and opaque.
data::Picture Solid(int w, int h, uint8_t b, uint8_t g, uint8_t r) {
    std::vector<uint8_t> px((size_t)w * h * 4);
    for (size_t i = 0; i < px.size(); i += 4) px[i] = b, px[i + 1] = g, px[i + 2] = r, px[i + 3] = 255;
    data::Picture p;
    p.width = w;
    p.height = h;
    p.id = data::PictureId(w, h, px.data(), px.size());
    p.bgra = std::make_shared<const std::vector<uint8_t>>(std::move(px));
    return p;
}

SYSTEMTIME Friday() {
    SYSTEMTIME t{};
    t.wYear = 2026;
    t.wMonth = 12;
    t.wDay = 4;
    t.wDayOfWeek = 5;
    t.wHour = 21;
    t.wMinute = 5;
    return t;
}

// Something plays with a red cover; the account picture is green.
data::Snapshot Playing() {
    data::Snapshot s;
    s.media.state = data::MediaState::Playing;
    s.media.title = L"Song";
    s.cover = Solid(64, 64, 0, 0, 255);
    s.picture = Solid(32, 48, 0, 255, 0);
    return s;
}

alc::Moment At(const data::Snapshot *data, bool locked = true) {
    alc::Moment m;
    m.local = Friday();
    m.data = data;
    m.format = kUs;
    m.locked = locked;
    m.user = L"someone";
    return m;
}

// The url of the first background layer of the first element `tag`; "(none)" without one.
std::wstring BackgroundOf(const skin::Resolved &r, const std::wstring &tag) {
    const std::vector<const skin::Box *> all = boxes::All(r, tag);
    if (all.empty()) return L"(no element)";
    const css::Style &s = all.front()->style;
    return s.backgroundImage.empty() || s.backgroundImage[0].kind != css::Image::Kind::Url ? L"(none)" : s.backgroundImage[0].url;
}

}  // namespace

// Each kind of picture from data, written as an expression in url(): in style="...", in a style:
// directive, and through a custom property a rule of the sheet reads. The evaluation carries the
// pixels of each and says it read the cover and the account picture, as for an <img>.
TEST(ACssBackgroundTakesEachPictureFromData) {
    const auto c = Compile(kBoth + LR"x(<settings><picture id="photo" label="Photo"/></settings>
<style>
.via { background-image: var(--art); }
</style>
<div anchor="center" size="20">
  <p style="width: 2em; height: 2em; background: url({Media.cover}) center / cover"></p>
  <b style="width: 1em; height: 1em; background-image: url('{User.picture}')">a</b>
  <i style="background-image: url({Settings.photo})">a</i>
  <em style:background-image="url({Media.cover})">a</em>
  <div style="--art: url({Media.cover})"><span class="via">x</span></div>
  <s style="background: url({Media.cover}) center / cover, linear-gradient(red, blue)">a</s>
  <small style="background-image: url({Media.cover or 'assets/note.svg'})">a</small>
</div>)x");
    CHECK(c != nullptr);
    if (!c) return;
    const std::wstring id(64, L'a');
    const alc::Instance instance(c, {{L"photo", id}});
    CHECK(instance.reads().cover && instance.reads().picture);
    const data::Snapshot playing = Playing();
    const std::wstring cover = alc::DataPictureValue(L"media.cover", playing.cover.id);
    const std::wstring picture = alc::DataPictureValue(L"user.picture", playing.picture.id);
    const std::wstring photo = alc::PictureValue(id);
    std::map<std::wstring, data::Picture> carried{{photo, Solid(8, 8, 255, 0, 0)}};
    alc::Moment m = At(&playing);
    m.pictures = &carried;
    skin::Resolved r = instance.Render(m);
    CHECK(BackgroundOf(r, L"p") == cover);
    CHECK(BackgroundOf(r, L"b") == picture);
    CHECK(BackgroundOf(r, L"i") == photo);
    CHECK(BackgroundOf(r, L"em") == cover);
    CHECK(BackgroundOf(r, L"span") == cover);
    CHECK(BackgroundOf(r, L"s") == cover);
    CHECK(BackgroundOf(r, L"small") == cover);
    CHECK(r.pictures.size() == 3 && r.pictures.count(cover) && r.pictures.count(picture) && r.pictures.count(photo));
    CHECK(r.pictures.count(cover) && r.pictures.at(cover).width == 64);

    // Nothing plays: the cover is nil, and as with any value missing the style that names it is as if
    // it were not written; the account picture still shows.
    data::Snapshot stopped = playing;
    stopped.media = data::Media{};
    r = instance.Render(At(&stopped));
    CHECK(BackgroundOf(r, L"p") == L"(none)" && BackgroundOf(r, L"span") == L"(none)" && BackgroundOf(r, L"em") == L"(none)");
    CHECK(BackgroundOf(r, L"b") == picture && !r.pictures.count(cover));
    // An expression that gives an asset in its place: the asset.
    CHECK(BackgroundOf(r, L"small") == L"assets/note.svg");
    // The start-up screen has no account picture, and a photo whose pixels are not there is nil.
    r = instance.Render(At(&playing, false));
    CHECK(BackgroundOf(r, L"b") == L"(none)" && BackgroundOf(r, L"i") == L"(none)" && BackgroundOf(r, L"p") == cover);
    // A new cover is a new value, so the screen draws again.
    data::Snapshot next = playing;
    next.cover = Solid(64, 64, 255, 0, 0);
    CHECK(BackgroundOf(instance.Render(At(&next)), L"p") == alc::DataPictureValue(L"media.cover", next.cover.id));
}

// What a component's evaluation reads follows the pictures its styles show, so the screen evaluates
// it again when the cover changes even where the markup names the cover only in a style.
TEST(ACssBackgroundFromDataIsReadForTheScreenToFollow) {
    const auto c = Compile(kBoth + L"<div><div style=\"width: 1em; height: 1em; background-image: url({Media.cover})\"></div></div>");
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Instance instance(c, {});
    const data::Snapshot playing = Playing();
    alc::Reads read;
    instance.Render(At(&playing), &read);
    CHECK(read.cover && read.media && !read.picture);
}

// A picture a backend made is a value of the store, "picture#...": drawn as a background for the
// component whose store holds it, while the screen carries its pixels.
TEST(ACssBackgroundTakesAPictureFromTheStore) {
    const auto c = Compile(L"<store><text id=\"art\"/></store><div><p style=\"width: 1em; height: 1em; background: url({Store.art}) center / cover\"></p></div>");
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Instance instance(c, {});
    const std::wstring art = L"picture#00000000000000aa";
    expr::Table t;
    t.fields[L"art"] = expr::Value::String(art);
    const expr::Value store = expr::Value::Of(std::make_shared<expr::Table>(std::move(t)));
    std::map<std::wstring, data::Picture> carried{{art, Solid(4, 4, 0, 0, 255)}};
    alc::Moment m = At(nullptr);
    m.store = &store;
    m.pictures = &carried;
    skin::Resolved r = instance.Render(m);
    CHECK(BackgroundOf(r, L"p") == art && r.pictures.count(art));
    // Pixels not there yet: the value is taken, nothing is carried, and nothing is drawn for it.
    m.pictures = nullptr;
    r = instance.Render(m);
    CHECK(BackgroundOf(r, L"p") == art && r.pictures.empty());
}

// Only a component that may read the data compiles; a picture from data written out is refused in a
// style="...", a style: directive, the sheet and its custom properties, and in part.
TEST(ACssBackgroundFromDataIsRefusedWhereNotAllowed) {
    std::wstring why = Refused(L"<div><div style=\"background: url({Media.cover}) center / cover\"></div></div>");
    CHECK(why.find(L"Media.cover is not declared: add cover to <media allow>") != std::wstring::npos);
    why = Refused(L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>"
                  L"<div><div style=\"background-image: url({Media.cover})\"></div></div>");
    CHECK(why.find(L"Media.cover is not declared") != std::wstring::npos);
    why = Refused(L"<div><div style=\"--art: url({User.picture})\"></div></div>");
    CHECK(why.find(L"User.picture is not declared: add picture to <user allow>") != std::wstring::npos);
    // Written out: in a style, in the sheet, in a custom property of either, in a directive.
    why = Refused(kBoth + L"<div><div style=\"background: url(media.cover#0123456789abcdef) center / cover\"></div></div>");
    CHECK(why.find(L"a picture from data is never written out") != std::wstring::npos);
    why = Refused(kBoth + L"<style>.a { background-image: url(media.cover#0123456789abcdef); }</style><div><div class=\"a\"></div></div>");
    CHECK(why.find(L"a picture from data is never written out") != std::wstring::npos);
    why = Refused(kBoth + L"<style>.a { --art: url(user.picture#0123456789abcdef); }</style><div><div class=\"a\"></div></div>");
    CHECK(why.find(L"writes out a picture from data") != std::wstring::npos);
    why = Refused(kBoth + L"<style>@keyframes k { to { --art: url('file#sample'); } }</style><div><div></div></div>");
    CHECK(why.find(L"writes out a picture from data") != std::wstring::npos);
    why = Refused(kBoth + L"<div><div style=\"--art: url(picture#0123456789abcdef)\"></div></div>");
    CHECK(why.find(L"writes out a picture from data") != std::wstring::npos);
    why = Refused(kBoth + L"<div><div style:background-image=\"url(media.cover#0123456789abcdef)\"></div></div>");
    CHECK(why.find(L"a picture from data is never written out") != std::wstring::npos);
    why = Refused(kBoth + L"<div><div style:background-image=\"url(user.picture#{Time.hour})\"></div></div>");
    CHECK(why.find(L"style:background-image: url(user.picture#{...}) writes out a picture from data") != std::wstring::npos);
    // In part: the expression gives the whole picture or nothing.
    why = Refused(kBoth + L"<div><div style=\"background-image: url(media.cover#{Media.title})\"></div></div>");
    CHECK(why.find(L"holds one expression that gives a picture from data") != std::wstring::npos);
    why = Refused(kBoth + L"<div><div style=\"--art: url(media.cover#{Media.title})\"></div></div>");
    CHECK(why.find(L"url(media.cover#{...}) writes out a picture from data") != std::wstring::npos);
    // An asset, and a gradient's url(#id) in an SVG's paint, are as they were.
    CHECK(Compile(L"<style>.a { --paint: url(#shine); }</style><div><div class=\"a\" style=\"background: url(assets/a.png)\"></div></div>") != nullptr);
}

// The style module itself: a url() of one expression is taken at import, a picture from data only
// once computed and only where the evaluation's expressions gave it.
TEST(CssTakesAPictureFromDataOnlyAsGiven) {
    const std::wstring cover = L"media.cover#0123456789abcdef";
    CHECK(css::IsValue(L"background-image", std::wstring(L"url(") + css::kPlaceholder + L")"));
    CHECK(css::IsValue(L"background", std::wstring(L"url('") + css::kPlaceholder + L"') center / cover, red"));
    CHECK(!css::IsValue(L"background-image", L"url(" + cover + L")"));
    CHECK(!css::IsValue(L"background-image", std::wstring(L"url(media.cover#") + css::kPlaceholder + L")"));
    const css::Declaration d{L"background-image", L"url(" + cover + L")", 1, false};
    css::Style s = css::InitialStyle();
    CHECK(!css::Apply(&s, d, css::InitialStyle()));
    const std::set<std::wstring> given{cover};
    CHECK(css::Apply(&s, d, css::InitialStyle(), nullptr, &given) && s.backgroundImage.size() == 1 &&
          s.backgroundImage[0].kind == css::Image::Kind::Url && s.backgroundImage[0].url == cover);
    // Computed, an expression's url is never taken unfilled.
    css::Style t = css::InitialStyle();
    CHECK(!css::Apply(&t, css::Declaration{L"background-image", std::wstring(L"url(") + css::kPlaceholder + L")", 1, false},
                      css::InitialStyle(), nullptr, &given));
    CHECK((css::Urls(L"url(a) , url( 'b' ) linear-gradient(red, blue) url(\"c#d\")") == std::vector<std::wstring>{L"a", L"b", L"c#d"}));
}

// Drawn: the cover cut to a circle, the account picture and a photo beside it, and the cover again
// through a custom property, as the settings app's previews and the lock screen draw them.
TEST(SkinViewDrawsPicturesFromDataAsBackgrounds) {
    const auto c = Compile(kBoth + LR"x(<settings><picture id="photo" label="Photo"/></settings>
<style>
.via { display: block; width: 2em; height: 2em; background: var(--art) center / cover; }
</style>
<div anchor="center" size="10" style="display: flex; gap: 0.5em">
  <div style="width: 2em; height: 2em; background: url({Media.cover}) center / cover; border-radius: 50%"></div>
  <div style="width: 2em; height: 2em; background: url({User.picture}) center / cover"></div>
  <div style="width: 2em; height: 2em; background: url({Settings.photo}) center / cover"></div>
</div>
<div anchor="top-left" size="10" style="--art: url({Media.cover})"><span class="via"></span></div>)x");
    CHECK(c != nullptr);
    if (!c) return;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    const data::Snapshot playing = Playing();
    const std::wstring id(64, L'c');
    auto pictures = std::make_shared<std::map<std::wstring, data::Picture>>();
    (*pictures)[alc::PictureValue(id)] = Solid(40, 30, 255, 0, 0);
    auto render = [&](const data::Snapshot &data, bool locked, Picture *out) {
        SkinPreview preview;
        preview.SetPictures(pictures);
        return preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{{L"photo", id}}), locked,
                              ClockStyle{}, kUs, Friday(), out, nullptr, false, &data);
    };
    Picture out;
    CHECK(render(playing, true, &out));
    if (out.bgra.size() != (size_t)640 * 360 * 4) return;
    // Red in the centred row and in the top-left corner, counted apart; green; blue.
    auto at = [&](int x, int y) { return out.bgra.data() + ((size_t)y * 640 + x) * 4; };
    auto is = [&](int x, int y, int channel) {
        const uint8_t *p = at(x, y);
        return p[channel] > 200 && p[(channel + 1) % 3] < 40 && p[(channel + 2) % 3] < 40;
    };
    int red = 0, corner = 0, green = 0, blue = 0, minX = 640, maxX = 0, minY = 360, maxY = 0;
    for (int y = 0; y < 360; ++y)
        for (int x = 0; x < 640; ++x) {
            if (is(x, y, 2)) {
                if (x < 150 && y < 120) {
                    ++corner;
                    continue;
                }
                ++red;
                minX = std::min(minX, x), maxX = std::max(maxX, x), minY = std::min(minY, y), maxY = std::max(maxY, y);
            }
            green += is(x, y, 1);
            blue += is(x, y, 0);
        }
    const float em = 36.0f;  // a tenth of 360
    const float circle = 3.14159f * em * em, square = 4 * em * em;
    CHECK(std::abs(red - circle) < 0.05f * circle);
    CHECK(std::abs(green - square) < 0.05f * square);
    CHECK(std::abs(blue - square) < 0.05f * square);
    CHECK(std::abs(corner - square) < 0.05f * square);
    if (red > 1000) CHECK(is((minX + maxX) / 2, (minY + maxY) / 2, 2) && !is(minX + 2, minY + 2, 2));
    // Nothing plays: no cover anywhere; on the start-up screen no account picture either.
    data::Snapshot stopped = playing;
    stopped.media = data::Media{};
    CHECK(render(stopped, false, &out));
    int reds = 0, greens = 0;
    for (int y = 0; y < 360; ++y)
        for (int x = 0; x < 640; ++x) reds += is(x, y, 2), greens += is(x, y, 1);
    CHECK(reds == 0 && greens == 0);
}

// A picture that fills a box to its border meets the border, whatever part of a pixel the border's inside is
// on: no line of the box's background between them, round or square, cut by the box or not. The border stays
// as wide as it is written.
TEST(APictureMeetsTheBorderOfTheBoxItFills) {
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    const data::Snapshot playing = Playing();  // a red cover
    for (const wchar_t *shape : {L"border-radius: 50%; overflow: hidden", L"overflow: hidden", L"overflow: visible"})
        for (const double border : {0.1, 0.13, 0.15, 0.18, 0.2}) {  // of 36 pixels
            const auto c = Compile(kBoth + Format(LR"x(<div anchor="center" size="10">
  <div style="position: relative; box-sizing: border-box; width: 4.01em; height: 4.01em; background: #0000FF; border: %.3fem solid #FFFFFF; %s">
    <img src={Media.cover} style="position: absolute; left: 0; top: 0; width: 100%%; height: 100%%; object-fit: cover"/>
  </div>
</div>)x", border, shape));
            CHECK(c != nullptr);
            if (!c) return;
            Picture out;
            SkinPreview preview;
            CHECK(preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true, ClockStyle{}, kUs, Friday(), &out,
                                 nullptr, false, &playing));
            if (out.bgra.size() != (size_t)640 * 360 * 4) return;
            auto at = [&](int x, int y) { return out.bgra.data() + ((size_t)y * 640 + x) * 4; };
            // Across its middle and down it: from the first white pixel to the last, white, red and what lies
            // between them, all of which are fully red; the background would take from that.
            double white = 0;
            for (const bool down : {false, true}) {
                int first = -1, last = -1;
                const int length = down ? 360 : 640;
                auto px = [&](int i) { return down ? at(320, i) : at(i, 180); };
                for (int i = 0; i < length; ++i)
                    if (px(i)[0] > 250 && px(i)[2] > 250) first = first < 0 ? i : first, last = i;
                CHECK(first > 0 && last > first + 100);
                int darkest = 255;
                for (int i = std::max(first, 0); i <= last; ++i) darkest = std::min<int>(darkest, px(i)[2]);
                // The border's width, with the part of a pixel it covers at either edge: green is its alone.
                for (int i = std::max(first - 3, 0); i < (first + last) / 2; ++i) white += px(i)[1] / 255.0 / 2;
                if (darkest < 250) std::printf("  border %.2f, %s: red %d beside it\n", border, ToUtf8(shape).c_str(), darkest);
                CHECK(darkest >= 250);
            }
            if (std::fabs(white - border * 36) >= 0.3) std::printf("  border %.2f, %s: %.2f pixels of %.2f\n", border, ToUtf8(shape).c_str(), white, border * 36);
            CHECK(std::fabs(white - border * 36) < 0.3);
        }
}
