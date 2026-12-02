// A web wallpaper's settings.xml (websettings.h): read as untrusted, written canonically, its values
// checked, its conditions evaluated as the page's script would, and the properties handed to the page.
#include "check.h"

#include <string>

#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "animelogon/websettings.h"

using namespace animelogon;
namespace ws = animelogon::websettings;

namespace {

const char kEvery[] = R"(<web-settings format="1">
  <note label="Made for the lock screen" label.zh-Hans="为锁屏而作"/>
  <toggle id="clock" name="showClock" label="Clock" default="true"/>
  <group label="Look" when="clock">
    <number id="speed" name="speed" label="Speed" min="0" max="10" step="0.5" precision="1" default="2.5"/>
    <choice id="mode" name="Mode" label="Mode" default="2" numeric="true">
      <option value="1" label="One"/>
      <option value="2" label="Two" label.ja="二"/>
    </choice>
    <choice id="theme" name="colortheme" label="Theme" default="dark" when="mode == 2 || !clock">
      <option value="dark" label="Dark"/>
      <option value="light" label="Light"/>
    </choice>
    <color id="tint" name="schemecolor" label="Tint" default="#AB47BC"/>
  </group>
  <text id="title" name="title" label="Title" default="Hello"/>
  <file id="picture" name="picture" label="Picture" accept="image" when="theme == 'light' &amp;&amp; speed != 0"/>
</web-settings>
)";

bool Reads(const std::string &text, std::wstring *why = nullptr) {
    ws::Document d;
    std::wstring ignored;
    return ws::Parse(text, &d, why ? why : &ignored);
}

// kEvery with `from` replaced by `to`, once.
std::string Changed(const std::string &from, const std::string &to) {
    std::string s = kEvery;
    const size_t at = s.find(from);
    if (at == std::string::npos) return "";
    return s.replace(at, from.size(), to);
}

}  // namespace

TEST(WebSettingsReadAndWriteEveryKind) {
    ws::Document d;
    std::wstring why;
    CHECK(ws::Parse(kEvery, &d, &why));
    if (!why.empty()) std::printf("  %ls\n", why.c_str());
    CHECK(d.settings.size() == 8 && d.groups.size() == 1);
    if (d.settings.size() != 8) return;
    CHECK(d.settings[0].kind == ws::Kind::Note && d.settings[0].label.In(i18n::Lang::ZhHans) == L"为锁屏而作" &&
          d.settings[0].label.In(i18n::Lang::Ja) == L"Made for the lock screen");
    CHECK(d.settings[1].kind == ws::Kind::Toggle && d.settings[1].name == L"showClock" && d.settings[1].group == -1);
    CHECK(d.settings[2].kind == ws::Kind::Number && d.settings[2].group == 0 && d.settings[2].step == 0.5 && d.settings[2].precision == 1);
    CHECK(d.settings[3].kind == ws::Kind::Choice && d.settings[3].numeric && d.settings[3].options.size() == 2 &&
          d.settings[3].options[1].label.In(i18n::Lang::Ja) == L"二" && d.settings[3].options[1].label.In(i18n::Lang::En) == L"Two");
    CHECK(d.settings[5].kind == ws::Kind::Color && d.settings[5].fallback == L"#AB47BC");
    CHECK(d.settings[6].kind == ws::Kind::Text && d.settings[6].group == -1);
    CHECK(d.Find(L"picture") && d.Find(L"picture")->accept == L"image" && d.Find(L"picture")->when == L"theme == 'light' && speed != 0");
    // Written as read, and read again as written.
    const std::string written = ws::Write(d);
    ws::Document again;
    CHECK(ws::Parse(written, &again, &why) && ws::Write(again) == written);
    CHECK(written.find("<group label=\"Look\" when=\"clock\">") != std::string::npos);
}

TEST(WebSettingsRefuseWhatTheyCannotHold) {
    CHECK(Reads(kEvery));
    CHECK(!Reads(Changed("format=\"1\"", "format=\"2\"")));
    CHECK(!Reads(Changed("<toggle id=\"clock\"", "<toggle id=\"Clock\"")));           // not a settings.ini key
    CHECK(!Reads(Changed("id=\"speed\"", "id=\"clock\"")));                           // the same id twice
    CHECK(!Reads(Changed("name=\"speed\"", "name=\"showClock\"")));                    // the same name twice
    CHECK(!Reads(Changed("name=\"speed\"", "name=\"sp-eed\"")));                       // not a property name
    CHECK(!Reads(Changed("label=\"Clock\"", "label=\"Clock\" colour=\"red\"")));      // an unknown attribute
    CHECK(!Reads(Changed("default=\"2.5\"", "default=\"11\"")));                       // outside the range
    CHECK(!Reads(Changed("max=\"10\"", "max=\"0\"")));                                 // no range
    CHECK(!Reads(Changed("max=\"10\"", "max=\"10.0\"")));                              // not written as it reads
    CHECK(!Reads(Changed("step=\"0.5\"", "step=\"20\"")));                             // a step wider than the range
    CHECK(!Reads(Changed("precision=\"1\"", "precision=\"7\"")));
    CHECK(!Reads(Changed("<option value=\"1\" label=\"One\"/>", "<option value=\"one\" label=\"One\"/>")));  // numeric
    CHECK(!Reads(Changed("<option value=\"dark\" label=\"Dark\"/>", "<option value=\"light\" label=\"Dark\"/>")));
    CHECK(!Reads(Changed("default=\"dark\"", "default=\"grey\"")));
    CHECK(!Reads(Changed("default=\"#AB47BC\"", "default=\"#AB47B\"")));
    CHECK(!Reads(Changed("accept=\"image\"", "accept=\"audio\"")));
    CHECK(!Reads(Changed("when=\"clock\"", "when=\"nothing\"")));                      // names no setting
    CHECK(!Reads(Changed("when=\"clock\"", "when=\"clock==true\"")));                  // not written as it reads
    CHECK(!Reads(Changed("when=\"clock\"", "when=\"clock.value == true\"")));          // Wallpaper Engine's words
    CHECK(!Reads(Changed("when=\"mode == 2 || !clock\"", "when=\"theme == 'dark'\""))); // depends on itself
    CHECK(!Reads(Changed("<note label=\"Made for the lock screen\" label.zh-Hans=\"为锁屏而作\"/>", "<note/>")));
    CHECK(!Reads(Changed("  <text id=\"title\" name=\"title\" label=\"Title\" default=\"Hello\"/>\n",
                         "  <group label=\"Empty\"></group>\n")));
    // Groups do not nest.
    CHECK(!Reads(Changed("<color id=\"tint\"", "<group label=\"In\"><color id=\"in\" name=\"in\" default=\"#000000\"/></group><color id=\"tint\"")));
    // At most kMaxSettings items.
    std::string many = "<web-settings format=\"1\">";
    for (size_t i = 0; i <= ws::kMaxSettings; ++i)
        many += "<toggle id=\"t" + std::to_string(i) + "\" name=\"t" + std::to_string(i) + "\" default=\"true\"/>";
    CHECK(!Reads(many + "</web-settings>"));
}

TEST(WebSettingsValuesConditionsAndProperties) {
    ws::Document d;
    std::wstring why;
    CHECK(ws::Parse(kEvery, &d, &why));
    const ws::Setting *clock = d.Find(L"clock"), *speed = d.Find(L"speed"), *mode = d.Find(L"mode"), *theme = d.Find(L"theme"),
                      *tint = d.Find(L"tint"), *title = d.Find(L"title"), *picture = d.Find(L"picture");
    CHECK(clock && speed && mode && theme && tint && title && picture);
    if (!(clock && speed && mode && theme && tint && title && picture)) return;
    CHECK(ws::Accepts(*clock, L"false") && !ws::Accepts(*clock, L"no"));
    CHECK(ws::Accepts(*speed, L"10") && ws::Accepts(*speed, L"0.25") && !ws::Accepts(*speed, L"10.5") && !ws::Accepts(*speed, L"1e1") &&
          !ws::Accepts(*speed, L" 1"));
    CHECK(ws::Accepts(*mode, L"1") && !ws::Accepts(*mode, L"3"));
    CHECK(ws::Accepts(*tint, L"#00ff00") && !ws::Accepts(*tint, L"green"));
    CHECK(ws::Accepts(*title, L"") && !ws::Accepts(*title, L"a\nb") && !ws::Accepts(*title, std::wstring(ws::kMaxText + 1, L'x')));
    CHECK(ws::Accepts(*picture, L"") && ws::Accepts(*picture, std::wstring(64, L'a')) && !ws::Accepts(*picture, L"C:\\a.png"));
    CHECK(ws::ValueOf(*speed, {{L"speed", L"7"}}) == L"7" && ws::ValueOf(*speed, {{L"speed", L"70"}}) == L"2.5");

    // The group shows while the clock is on; the theme while the mode is 2 (a number, compared with
    // the choice's "2" as == compares them) or the clock is off.
    CHECK(ws::Shown(d, {}, *speed) && !ws::Shown(d, {{L"clock", L"false"}}, *speed));
    CHECK(ws::Shown(d, {}, *theme) && !ws::Shown(d, {{L"mode", L"1"}}, *theme));
    CHECK(!ws::Shown(d, {}, *picture) && !ws::Shown(d, {{L"theme", L"light"}, {L"speed", L"0"}}, *picture) &&
          ws::Shown(d, {{L"theme", L"light"}}, *picture));
    CHECK(ws::Shown(d, {}, *title));

    // What the page is given: every setting but the note, with the theme's values where taken.
    const std::string json = ws::Properties(d, {{L"clock", L"false"}, {L"speed", L"99"}, {L"tint", L"#FF0000"}, {L"picture", std::wstring(64, L'b')}},
                                            [](const std::wstring &id) { return L"alfile:///" + id.substr(0, 4); });
    CHECK(json == "{\"showClock\":{\"value\":false},\"speed\":{\"value\":2.5},\"Mode\":{\"value\":2},\"colortheme\":{\"value\":\"dark\"},"
                  "\"schemecolor\":{\"value\":\"1 0 0\"},\"title\":{\"value\":\"Hello\"},\"picture\":{\"value\":\"alfile:///bbbb\"}}");
    if (json.find("1 0 0") == std::string::npos) std::printf("  %s\n", json.c_str());
    // What a theme changes: the values that differ from the defaults; the others are dropped.
    std::vector<std::wstring> rejected;
    const ws::Values changed = ws::Changed(d, {{L"clock", L"true"}, {L"speed", L"3"}, {L"speed2", L"1"}, {L"mode", L"5"}}, &rejected);
    CHECK(changed.size() == 1 && changed.count(L"speed") && rejected.size() == 2);
}

TEST(WebSettingsComeFromWallpaperEngine) {
    const std::map<std::wstring, std::wstring> ids = {{L"desktopmode", L"desktopmode"}, {L"showmodebutton", L"showmodebutton"},
                                                      {L"audioreactive", L"audioreactive"}, {L"ColorMode", L"colormode"},
                                                      {L"MuiscModel", L"muiscmodel"}, {L"selectmusic", L"selectmusic"}};
    CHECK(ws::ConditionFrom(L"(desktopmode.value == 'workbench' || showmodebutton.value == true) && audioreactive.value == true", ids) ==
          L"(desktopmode == 'workbench' || showmodebutton == true) && audioreactive == true");
    CHECK(ws::ConditionFrom(L"MuiscModel.value != 0 || selectmusic.value != '' ", ids) == L"muiscmodel != 0 || selectmusic != ''");
    CHECK(ws::ConditionFrom(L"ColorMode.value===2", ids) == L"colormode == 2");
    CHECK(ws::ConditionFrom(L"!(ColorMode.value == 1)", ids) == L"!(colormode == 1)");
    CHECK(ws::ConditionFrom(L"false", ids) == L"false");
    CHECK(ws::ConditionFrom(L"other.value == true", ids).empty());       // a property it does not have
    CHECK(ws::ConditionFrom(L"ColorMode.value > 2", ids).empty());       // not a plain comparison
    CHECK(ws::ConditionFrom(L"ColorMode == 2", ids).empty());            // not <name>.value
    CHECK(ws::ConditionFrom(L"ColorMode.value == 2 &&", ids).empty());
    CHECK(ws::IdFor(L"particles_isParticles", {}) == L"particles-isparticles");
    CHECK(ws::IdFor(L"_imgDir", {}) == L"imgdir" && ws::IdFor(L"imgDir", {L"imgdir"}) == L"imgdir-2" &&
          ws::IdFor(L"IMGDIR", {L"imgdir", L"imgdir-2"}) == L"imgdir-3");
    CHECK(ws::IdFor(L"ref", {}) == L"property-ref" && ws::IdFor(L"$$", {}) == L"property");
    CHECK(ws::IdFor(L"a_really_long_property_name_that_goes_on", {}).size() <= 28);
    CHECK(ws::ColorFrom(L"0.67 0.278 0.737") == L"#AB47BC" && ws::ColorFrom(L"1 1 1") == L"#FFFFFF" && ws::ColorFrom(L"2 -1 0") == L"#FF0000");
    CHECK(ws::ColorFrom(L"1 1").empty() && ws::ColorFrom(L"a b c").empty() && ws::ColorFrom(L"1 1 1 1").empty());
    CHECK(ws::NumberText(0.1) == L"0.1" && ws::NumberText(-3) == L"-3" && ws::NumberText(1e-7) == L"0.0000001" &&
          ws::NumberText(123456789) == L"123456789");
}

TEST(WallpaperIniDescribesAWebWallpaper) {
    WallpaperInfo w;
    w.kind = WallpaperKind::Web;
    w.name = L"Arona";
    w.sourceName = L"2959252463";
    w.importedAt = L"2026-12-02T12:00:00";
    w.width = 2560;
    w.height = 1440;
    w.webEntry = L"web/index.html";
    w.webFiles = 879;
    w.webBytes = 123456789;
    w.webOrigin = kWebFromWallpaperEngine;
    w.sha256 = std::wstring(64, L'a');
    const std::wstring text = SerializeWallpaperInfo(w);
    CHECK(text.find(L"type = web\r\n") != std::wstring::npos && text.find(L"web_origin = wallpaper engine\r\n") != std::wstring::npos);
    WallpaperInfo back;
    std::wstring why;
    CHECK(ParseWallpaperInfo(text, &back, &why));
    CHECK(back.kind == WallpaperKind::Web && back.webEntry == w.webEntry && back.webFiles == 879 && back.webBytes == 123456789 &&
          back.webOrigin == kWebFromWallpaperEngine && back.width == 2560 && back.sha256 == w.sha256 && SerializeWallpaperInfo(back) == text);
    auto without = [&](const std::wstring &key) {
        std::wstring t = text;
        const size_t at = t.find(key + L" = ");
        t.erase(at, t.find(L"\r\n", at) + 2 - at);
        return t;
    };
    for (const wchar_t *key : {L"web_entry", L"web_files", L"web_bytes", L"web_origin"}) CHECK(!ParseWallpaperInfo(without(key), &back, &why));
    std::wstring bad = text;
    bad.replace(bad.find(L"web/index.html"), 14, L"../index.html");
    CHECK(!ParseWallpaperInfo(bad, &back, &why));
    bad = text;
    bad.replace(bad.find(L"wallpaper engine"), 16, L"the internet");
    CHECK(!ParseWallpaperInfo(bad, &back, &why));
    bad = text;
    bad.replace(bad.find(L"width = 2560"), 12, L"width = 9000");
    CHECK(!ParseWallpaperInfo(bad, &back, &why));
}
