// theme.xml, components and wallpaper.ini: parsing, normalising, refusing, and the built-ins.
#include "check.h"
#include "format1_builtins.h"

#include <cmath>
#include <string>
#include <vector>

#include "animelogon/components.h"
#include "animelogon/settings.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "trial.h"

using namespace animelogon;

namespace {

const std::string kWallpaper = "<wallpaper ref=\"default\" fit=\"fill\"/>";
const std::string kClock = "<component id=\"clock\" ref=\"clock\"/>";

std::string Theme(const std::string &body, const std::string &attributes = "format=\"1\" name=\"t\"") {
    return "<theme " + attributes + ">" + body + "</theme>";
}

bool Parses(const std::string &text, theme::Form form = theme::Form::Installed, std::wstring *error = nullptr) {
    theme::Theme t;
    std::wstring e;
    const bool ok = theme::Parse(text, form, &t, &e);
    if (error) *error = e;
    return ok;
}

std::string Sets(size_t count, size_t valueLength = 1, size_t first = 0) {
    std::string out;
    for (size_t i = first; i < first + count; ++i)
        out += "<set key=\"s" + std::to_string(i) + "\" value=\"" + std::string(valueLength, 'v') + "\"/>";
    return out;
}

bool ParsesComponent(const std::string &text) {
    skin::Skin s;
    return skin::Parse(text, &s, nullptr);
}

const std::string kPanel = "<panel><line><text value=\"{time}\"/></line></panel>";

}  // namespace

TEST(ThemeParsesAndNormalizes) {
    const std::string text =
        "\xEF\xBB\xBF<?xml version=\"1.0\"?>\n<!-- a theme -->\n"
        "<theme format=\"1\" name=\"\xE5\xA4\x8F\xE6\x97\xA5\" author=\"Nomen\">\n"
        "  <component id=\"clock\" ref=\"clock\">\n"
        "    <set key=\"p1.offset-x\" value=\"4\"/>\n"
        "    <set key=\"p1.anchor\" value=\"bottom-left\"/>\n"
        "  </component>\n"
        "  <wallpaper ref=\"3f2a9c0d11e4b7a8\" fit=\"fit\"/>\n"
        "  <component id=\"clock-2\" ref=\"0123456789abcdef\" visible=\"false\"><set key=\"color\" value=\"#FFD27F\"/></component>\n"
        "</theme>\n";
    theme::Theme t;
    std::wstring error;
    CHECK(theme::Parse(text, theme::Form::Installed, &t, &error));
    CHECK(error.empty());
    CHECK(t.name == L"\x590F\x65E5" && t.author == L"Nomen");
    CHECK(t.wallpaper == L"3f2a9c0d11e4b7a8" && t.fit == Scaling::Fit);
    CHECK(t.components.size() == 2);
    const theme::Instance *clock = t.Find(L"clock");
    CHECK(clock && clock->ref == L"clock" && clock->visible && clock->sets.size() == 2);
    CHECK(clock && clock->sets.at(L"p1.anchor") == L"bottom-left");
    const theme::Instance *second = t.Find(L"clock-2");
    CHECK(second && second->ref == L"0123456789abcdef" && !second->visible && second->sets.at(L"color") == L"#FFD27F");
    CHECK(!t.Find(L"nothing"));

    // Normalised: the wallpaper first, the instances in their order, the sets by key; and stable.
    const std::string normal = theme::Normalize(t);
    CHECK(normal.find("<wallpaper") < normal.find("<component"));
    CHECK(normal.find("p1.anchor") < normal.find("p1.offset-x"));
    CHECK(normal.find("visible=\"false\"") != std::string::npos);
    theme::Theme again;
    CHECK(theme::Parse(normal, theme::Form::Installed, &again, nullptr));
    CHECK(theme::Normalize(again) == normal);
    CHECK(again.name == t.name && again.author == t.author && again.wallpaper == t.wallpaper && again.fit == t.fit);
    CHECK(again.components.size() == 2 && again.components[1].id == L"clock-2" && !again.components[1].visible);
    CHECK(again.components[0].sets == clock->sets);

    // No author is written as none.
    theme::Theme anonymous;
    CHECK(theme::Parse(Theme(kWallpaper), theme::Form::Installed, &anonymous, nullptr));
    CHECK(anonymous.author.empty() && anonymous.components.empty() && anonymous.fit == Scaling::Fill);
    CHECK(theme::Normalize(anonymous).find("author") == std::string::npos);
}

TEST(ThemeRefusesBadStructure) {
    CHECK(Parses(Theme(kWallpaper + kClock)));
    // The root and its attributes.
    CHECK(!Parses("<skin format=\"1\" name=\"t\">" + kWallpaper + "</skin>"));
    CHECK(!Parses(Theme(kWallpaper, "name=\"t\"")));
    CHECK(!Parses(Theme(kWallpaper, "format=\"1\"")));
    CHECK(!Parses(Theme(kWallpaper, "format=\"1\" name=\"\"")));
    CHECK(!Parses(Theme(kWallpaper, "format=\"1\" name=\"" + std::string(41, 'n') + "\"")));
    CHECK(Parses(Theme(kWallpaper, "format=\"1\" name=\"" + std::string(40, 'n') + "\"")));
    CHECK(!Parses(Theme(kWallpaper, "format=\"1\" name=\"a&#9;b\"")));
    CHECK(!Parses(Theme(kWallpaper, "format=\"1\" name=\"t\" author=\"a&#9;b\"")));
    CHECK(!Parses(Theme(kWallpaper, "format=\"1\" name=\"t\" version=\"2\"")));
    // Elements.
    CHECK(!Parses(Theme(kWallpaper + "<image/>")));
    CHECK(!Parses(Theme(kWallpaper + "text")));
    CHECK(!Parses(Theme("")));
    CHECK(!Parses(Theme(kClock)));
    CHECK(!Parses(Theme(kWallpaper + kWallpaper)));
    // The wallpaper.
    CHECK(!Parses(Theme("<wallpaper ref=\"default\"/>")));
    CHECK(!Parses(Theme("<wallpaper fit=\"fill\"/>")));
    CHECK(!Parses(Theme("<wallpaper ref=\"default\" fit=\"cover\"/>")));
    CHECK(!Parses(Theme("<wallpaper ref=\"../x\" fit=\"fill\"/>")));
    CHECK(!Parses(Theme("<wallpaper ref=\"0123456789ABCDEF\" fit=\"fill\"/>")));
    CHECK(!Parses(Theme("<wallpaper ref=\"wallpaper.mp4\" fit=\"fill\"/>")));
    CHECK(!Parses(Theme("<wallpaper ref=\"default\" fit=\"fill\" loop=\"true\"/>")));
    CHECK(!Parses(Theme("<wallpaper ref=\"default\" fit=\"fill\"><set key=\"a\" value=\"b\"/></wallpaper>")));
    CHECK(Parses(Theme("<wallpaper ref=\"none\" fit=\"stretch\"/>")));
    CHECK(Parses(Theme("<wallpaper ref=\"0123456789abcdef\" fit=\"fit\"/>")));
}

TEST(ThemeRefusesBadInstances) {
    auto with = [](const std::string &components) { return Parses(Theme(kWallpaper + components)); };
    CHECK(!with("<component ref=\"clock\"/>"));
    CHECK(!with("<component id=\"clock\"/>"));
    for (const char *id : {"Clock", "1clock", "-clock", "a_b", "a.b", "", "wallpaper", "fit", "abcdefghijklmnopq"})
        CHECK(!with("<component id=\"" + std::string(id) + "\" ref=\"clock\"/>"));
    CHECK(with("<component id=\"abcdefghijklmnop\" ref=\"clock\"/>"));
    CHECK(with("<component id=\"a-1\" ref=\"clock\"/>"));
    CHECK(!with(kClock + kClock));
    CHECK(with(kClock + "<component id=\"again\" ref=\"clock\"/>"));
    // Refs: an installed component id; not the old skin name, nor a package file.
    CHECK(!with("<component id=\"c\" ref=\"default\"/>"));
    CHECK(!with("<component id=\"c\" ref=\"components/a.xml\"/>"));
    CHECK(!with("<component id=\"c\" ref=\"weather\"/>"));
    CHECK(with("<component id=\"c\" ref=\"battery\"/>"));  // built in
    CHECK(with("<component id=\"c\" ref=\"0123456789abcdef\"/>"));
    CHECK(!with("<component id=\"c\" ref=\"clock\" visible=\"yes\"/>"));
    CHECK(with("<component id=\"c\" ref=\"clock\" visible=\"true\"/>"));
    CHECK(!with("<component id=\"c\" ref=\"clock\" x=\"1\"/>"));
    CHECK(!with("<component id=\"c\" ref=\"clock\"><panel/></component>"));
    // At most 8 instances in format 1, 64 in format 2.
    auto instances = [](int from, int to) {
        std::string s;
        for (int i = from; i < to; ++i) s += "<component id=\"c" + std::to_string(i) + "\" ref=\"clock\"/>";
        return s;
    };
    CHECK(with(instances(0, 8)));
    CHECK(!with(instances(0, 9)));
    auto second = [](const std::string &components) {
        return Parses(Theme(kWallpaper + components, "format=\"2\" name=\"t\""));
    };
    CHECK(second(instances(0, 9)));
    CHECK(second(instances(0, 64)));
    CHECK(!second(instances(0, 65)));
}

TEST(ThemeRefusesBadSets) {
    auto set = [](const std::string &sets) {
        return Parses(Theme(kWallpaper + "<component id=\"clock\" ref=\"clock\">" + sets + "</component>"));
    };
    CHECK(set("<set key=\"color\" value=\"#FFFFFF\"/><set key=\"p1.l1.t1.weight\" value=\"600\"/>"));
    CHECK(set("<set key=\"p1.b.opacity\" value=\"\"/>"));  // typed values are checked when resolved
    CHECK(!set("<set key=\"color\"/>"));
    CHECK(!set("<set value=\"x\"/>"));
    CHECK(!set("<set key=\"color\" value=\"#FFFFFF\" extra=\"1\"/>"));
    CHECK(!set("<set key=\"color\" value=\"#FFFFFF\"><set key=\"a\" value=\"b\"/></set>"));
    CHECK(!set("<value key=\"color\" value=\"#FFFFFF\"/>"));
    CHECK(set("<set key=\"p1.l1.t2.hang\" value=\"false\"/>"));
    for (const char *key : {"ref", "visible", "Color", "a b", "p1.l1.t1.value", "p1.l1.t1.label", "p0.size", "p1.q1.size", ""})
        CHECK(!set("<set key=\"" + std::string(key) + "\" value=\"1\"/>"));
    CHECK(!set("<set key=\"color\" value=\"a&#9;b\"/>"));
    CHECK(set("<set key=\"color\" value=\"" + std::string(128, 'x') + "\"/>"));
    CHECK(!set("<set key=\"color\" value=\"" + std::string(129, 'x') + "\"/>"));
    CHECK(!set("<set key=\"color\" value=\"#FFFFFF\"/><set key=\"color\" value=\"#000000\"/>"));
    // At most 128 per instance.
    CHECK(set(Sets(128)));
    CHECK(!set(Sets(129)));
}

TEST(ThemeLimits) {
    // Eight instances of 128 sets each fit the element limit.
    std::string full;
    for (int i = 0; i < 8; ++i)
        full += "<component id=\"c" + std::to_string(i) + "\" ref=\"clock\">" + Sets(128, 1) + "</component>";
    std::wstring error;
    CHECK(Parses(Theme(kWallpaper + full), theme::Form::Installed, &error));
    // The file is at most 64 KB.
    const std::string padded = Theme(kWallpaper) + "<!--" + std::string(theme::kMaxBytes, ' ') + "-->";
    CHECK(!Parses(padded));
    // And so is what it normalises to: compact sets grow by their indentation when written out.
    std::string compact;
    for (int i = 0; i < 8; ++i)
        compact += "<component id=\"c" + std::to_string(i) + "\" ref=\"clock\">" + Sets(128, 36) + "</component>";
    const std::string tight = Theme(kWallpaper + compact);
    CHECK(tight.size() <= theme::kMaxBytes);
    CHECK(!Parses(tight, theme::Form::Installed, &error));
    CHECK(error.find(L"normalised") != std::wstring::npos);
}

TEST(ThemeMaterialIsOfFormat4) {
    const std::string four = "format=\"4\" name=\"t\"", kLiquid = "<material ref=\"liquid\"/>";
    theme::Theme t;
    std::wstring error;
    CHECK(theme::Parse(Theme(kWallpaper + kLiquid + kClock, four), theme::Form::Installed, &t, &error) && t.material == L"liquid");
    // An earlier format has none, so that an AnimeLogon that reads no format 4 says the theme needs a newer one.
    for (const char *n : {"1", "2", "3"})
        CHECK(!Parses(Theme(kWallpaper + kLiquid, std::string("format=\"") + n + "\" name=\"t\""), theme::Form::Installed, &error) && error.find(L"format 4") != std::wstring::npos);
    CHECK(Parses(Theme(kWallpaper + kClock, four)) && Parses(Theme(kWallpaper + kLiquid, four), theme::Form::Installed));
    // A name this version has no material of is kept; what is no name is refused, as are two of them.
    CHECK(theme::Parse(Theme(kWallpaper + "<material ref=\"brushed-steel-2\"/>", four), theme::Form::Installed, &t, &error) && t.material == L"brushed-steel-2");
    CHECK(theme::Normalize(t).find("<material ref=\"brushed-steel-2\"/>") != std::string::npos);
    for (const std::string &bad : {std::string("<material/>"), std::string("<material ref=\"\"/>"), std::string("<material ref=\"Liquid\"/>"), std::string("<material ref=\"2\"/>"),
                                   std::string("<material ref=\"a b\"/>"), "<material ref=\"" + std::string(33, 'a') + "\"/>", std::string("<material ref=\"liquid\" blur=\"1\"/>"),
                                   std::string("<material ref=\"liquid\"><set key=\"a\" value=\"b\"/></material>"), kLiquid + kLiquid})
        CHECK(!Parses(Theme(kWallpaper + bad, four)));

    // It is written back, and the theme says format 4 only where it has one.
    t = {};
    CHECK(theme::Parse(Theme(kWallpaper + kLiquid + kClock, four), theme::Form::Installed, &t, &error));
    const std::string written = theme::Normalize(t);
    theme::Theme again;
    CHECK(written.find("format=\"4\"") != std::string::npos && theme::Parse(written, theme::Form::Installed, &again, &error) && again.material == L"liquid");
    CHECK(theme::Normalize(again) == written);

    // As edited, each component has it among its values, and theme.xml does not.
    const theme::Theme edited = theme::Edited(t, {});
    CHECK(!edited.components.empty() && edited.components[0].sets.at(skin::kThemeMaterial) == L"liquid" && theme::Normalize(edited).find('@') == std::string::npos);
    ThemeOverrides o;
    o.material = L"clear";
    CHECK(theme::Edited(t, o).material == L"clear" && theme::Edited(t, o).components[0].sets.at(skin::kThemeMaterial) == L"clear");
    o.material = L"";
    const theme::Theme none = theme::Edited(edited, o);
    CHECK(none.material.empty() && !none.components[0].sets.count(skin::kThemeMaterial) && theme::Normalize(none).find("format=\"4\"") == std::string::npos);
}

TEST(ThemeNewerFormat) {
    theme::Theme t;
    std::wstring error;
    bool newer = false;
    CHECK(!theme::Parse(Theme(kWallpaper + "<scene/>", "format=\"7\" name=\"t\""), theme::Form::Installed, &t, &error, &newer));
    CHECK(newer);
    CHECK(!theme::Parse(Theme(kWallpaper, "format=\"x\" name=\"t\""), theme::Form::Installed, &t, &error, &newer));
    CHECK(!newer);
    CHECK(!theme::Parse(Theme(kWallpaper, "format=\"0\" name=\"t\""), theme::Form::Installed, &t, &error, &newer));
    CHECK(!newer);
}

TEST(ThemeCreditsWhereItsWallpaperComesFrom) {
    const std::string two = "format=\"2\" name=\"t\" author=\"清梦\"";
    theme::Theme t;
    CHECK(theme::Parse(Theme("<credit name=\"Mirror Sky\" workshop=\"3847536123\"/>" + kWallpaper, two), theme::Form::Installed, &t, nullptr));
    CHECK(t.author == L"清梦" && t.credit.name == L"Mirror Sky" && t.credit.workshop == L"3847536123");
    // Written where it was, and only by a theme that says format 2; in package form alike.
    const std::string normal = theme::Normalize(t);
    CHECK(normal.find("format=\"2\"") != std::string::npos &&
          normal.find("<credit name=\"Mirror Sky\" workshop=\"3847536123\"/>") != std::string::npos);
    theme::Theme again;
    CHECK(theme::Parse(normal, theme::Form::Package, &again, nullptr) && again.credit == t.credit && again.author == t.author);
    CHECK(theme::ToPackage(&again, L"wallpaper.mp4", {}, nullptr) && again.credit == t.credit);
    // Either part alone.
    CHECK(theme::Parse(Theme("<credit workshop=\"1\"/>" + kWallpaper, two), theme::Form::Installed, &t, nullptr) && t.credit.name.empty());
    CHECK(theme::Parse(Theme("<credit name=\"" + std::string(128, 'n') + "\"/>" + kWallpaper, two), theme::Form::Installed, &t, nullptr) &&
          t.credit.workshop.empty());
    // Refused: format 1, twice, empty, with children, unknown attributes, a name too long or with a control
    // character, and an id that is not one.
    CHECK(!Parses(Theme("<credit workshop=\"1\"/>" + kWallpaper)));
    CHECK(!Parses(Theme("<credit workshop=\"1\"/><credit workshop=\"2\"/>" + kWallpaper, two)));
    CHECK(!Parses(Theme("<credit/>" + kWallpaper, two)));
    CHECK(!Parses(Theme("<credit workshop=\"1\"><set key=\"a\" value=\"b\"/></credit>" + kWallpaper, two)));
    CHECK(!Parses(Theme("<credit workshop=\"1\" url=\"https://example.com/\"/>" + kWallpaper, two)));
    CHECK(!Parses(Theme("<credit name=\"" + std::string(129, 'n') + "\"/>" + kWallpaper, two)));
    CHECK(!Parses(Theme("<credit name=\"\"/>" + kWallpaper, two)));
    CHECK(!Parses(Theme("<credit name=\"a&#9;b\"/>" + kWallpaper, two)));
    for (const char *id : {"0", "012", "-1", "1.5", "1e9", " 1", "18446744073709551616", "99999999999999999999", "123456789012345678901"})
        CHECK(!Parses(Theme(std::string("<credit workshop=\"") + id + "\"/>" + kWallpaper, two)));
    CHECK(Parses(Theme("<credit workshop=\"18446744073709551615\"/>" + kWallpaper, two)));
    CHECK(theme::IsWorkshopId(L"884307090") && !theme::IsWorkshopId(L"") && !theme::IsWorkshopId(L"\uFF11"));
    CHECK(theme::IsCredit({}) && theme::IsCredit({L"", L"5"}) && !theme::IsCredit({L"", L"05"}) && !theme::IsCredit({L"a\n", L""}));
    // A theme without one says format 1 as before, and writes no <credit>.
    CHECK(theme::Parse(Theme(kWallpaper), theme::Form::Installed, &t, nullptr) && t.credit.Empty());
    CHECK(theme::Normalize(t).find("<credit") == std::string::npos && theme::Normalize(t).find("format=\"1\"") != std::string::npos);
}

TEST(ThemePackageForm) {
    const std::string text = Theme(
        "<wallpaper ref=\"wallpaper.webp\" fit=\"stretch\"/>"
        "<component id=\"bat-a\" ref=\"components/battery.xml\"><set key=\"p1.anchor\" value=\"top-right\"/></component>"
        "<component id=\"bat-b\" ref=\"components/battery.xml\"/>"
        "<component id=\"clock\" ref=\"clock\"/>"
        "<component id=\"np\" ref=\"components/now_playing-2.xml\"/>");
    theme::Theme t;
    CHECK(theme::Parse(text, theme::Form::Package, &t, nullptr));
    CHECK(!Parses(text, theme::Form::Installed));
    // Installed refs are not package refs, but the built-ins are both.
    CHECK(!Parses(Theme("<wallpaper ref=\"0123456789abcdef\" fit=\"fill\"/>"), theme::Form::Package));
    CHECK(!Parses(Theme(kWallpaper + "<component id=\"c\" ref=\"0123456789abcdef\"/>"), theme::Form::Package));
    CHECK(Parses(Theme(kWallpaper + kClock), theme::Form::Package));
    CHECK(Parses(Theme("<wallpaper ref=\"none\" fit=\"fill\"/>"), theme::Form::Package));
    for (const char *name : {"wallpaper.mp4", "wallpaper.png", "wallpaper.jpg", "wallpaper.webp"})
        CHECK(theme::IsPackageWallpaperRef(FromUtf8(name)));
    for (const char *name : {"wallpaper.gif", "Wallpaper.mp4", "wallpaper.MP4", "media/wallpaper.mp4", "wallpaper"})
        CHECK(!theme::IsPackageWallpaperRef(FromUtf8(name)));
    CHECK(theme::IsPackageComponentRef(L"components/a.xml"));
    CHECK(theme::IsPackageComponentRef(L"components/" + std::wstring(32, L'a') + L".xml"));
    for (const wchar_t *name : {L"components/Battery.xml", L"components/../x.xml", L"components/.xml", L"components/a/b.xml",
                                L"components/_a.xml", L"components/-a.xml", L"components\\a.xml", L"a.xml", L"components/a.XML"})
        CHECK(!theme::IsPackageComponentRef(name));
    CHECK(!theme::IsPackageComponentRef(L"components/" + std::wstring(33, L'a') + L".xml"));
    // A name Windows keeps for a device cannot be a file on Windows 10: refused with that said, not
    // as a file that cannot be written once the theme is being imported.
    for (const wchar_t *name : {L"components/con.alcomp", L"components/nul.xml", L"components/com1.alcomp", L"components/lpt9.xml"})
        CHECK(!theme::IsPackageComponentRef(name));
    CHECK(theme::IsPackageComponentRef(L"components/console.alcomp") && theme::IsPackageComponentRef(L"components/com10.alcomp") &&
          theme::IsPackageComponentRef(L"components/com0.xml"));
    std::wstring refused;
    CHECK(!Parses(Theme(kWallpaper + "<component id=\"c\" ref=\"components/aux.alcomp\"/>"), theme::Form::Package, &refused));
    CHECK(refused.find(L"aux is a name Windows keeps for a device") != std::wstring::npos);

    // The files it names, each once.
    const std::vector<std::wstring> files = theme::PackageFiles(t);
    CHECK(files.size() == 3 && files[0] == L"wallpaper.webp" && files[1] == L"components/battery.xml" &&
          files[2] == L"components/now_playing-2.xml");

    // Installing rewrites the file refs to the ids they were installed as, and nothing else.
    const std::map<std::wstring, std::wstring> ids = {{L"components/battery.xml", L"0a7b0a7b0a7b0a7b"},
                                                      {L"components/now_playing-2.xml", L"1111222233334444"}};
    theme::Theme installed = t;
    std::wstring error;
    CHECK(!theme::ToInstalled(&installed, L"", ids, &error));
    CHECK(installed.wallpaper == L"wallpaper.webp");  // left alone on failure
    CHECK(!theme::ToInstalled(&installed, L"9c1d9c1d9c1d9c1d", {{L"components/battery.xml", L"0a7b0a7b0a7b0a7b"}}, &error));
    CHECK(installed.components[0].ref == L"components/battery.xml");
    CHECK(!theme::ToInstalled(&installed, L"9c1d9c1d9c1d9c1d",
                              {{L"components/battery.xml", L"../x"}, {L"components/now_playing-2.xml", L"1111222233334444"}},
                              &error));
    CHECK(theme::ToInstalled(&installed, L"9c1d9c1d9c1d9c1d", ids, &error));
    CHECK(installed.wallpaper == L"9c1d9c1d9c1d9c1d" && installed.fit == Scaling::Stretch);
    CHECK(installed.components[0].ref == L"0a7b0a7b0a7b0a7b" && installed.components[1].ref == L"0a7b0a7b0a7b0a7b");
    CHECK(installed.components[2].ref == L"clock" && installed.components[3].ref == L"1111222233334444");
    CHECK(installed.components[0].sets.at(L"p1.anchor") == L"top-right");
    CHECK(Parses(theme::Normalize(installed), theme::Form::Installed));
    CHECK(theme::PackageFiles(installed).empty());

    // Exporting goes back.
    theme::Theme packed = installed;
    CHECK(!theme::ToPackage(&packed, L"wallpaper.gif", {}, &error));
    CHECK(!theme::ToPackage(&packed, L"wallpaper.webp", {{L"0a7b0a7b0a7b0a7b", L"components/battery.xml"}}, &error));
    CHECK(packed.wallpaper == L"9c1d9c1d9c1d9c1d");
    CHECK(theme::ToPackage(&packed, L"wallpaper.webp",
                           {{L"0a7b0a7b0a7b0a7b", L"components/battery.xml"},
                            {L"1111222233334444", L"components/now_playing-2.xml"}},
                           &error));
    CHECK(theme::Normalize(packed) == theme::Normalize(t));

    // A theme on a built-in wallpaper packs without a wallpaper file.
    theme::Theme plain = theme::Default();
    plain.wallpaper = L"default";
    CHECK(theme::ToPackage(&plain, L"", {}, &error) && plain.wallpaper == L"default");
    CHECK(theme::PackageFiles(plain).empty());
}

TEST(ThemeEditedByOverrides) {
    theme::Theme t;
    CHECK(theme::Parse(Theme("<wallpaper ref=\"0123456789abcdef\" fit=\"fit\"/>"
                             "<component id=\"clock\" ref=\"clock\"><set key=\"color\" value=\"#111111\"/>"
                             "<set key=\"size\" value=\"12\"/></component>"
                             "<component id=\"other\" ref=\"0a7b0a7b0a7b0a7b\" visible=\"false\"><set key=\"x\" value=\"1\"/></component>"),
                       theme::Form::Installed, &t, nullptr));
    ThemeOverrides o;
    o.wallpaper = L"none";
    o.fit = Scaling::Stretch;
    o.instances[L"clock"].values[L"color"] = L"#222222";
    o.instances[L"clock"].values[L"p1.l1.t1.weight"] = L"600";
    o.instances[L"other"].visible = true;
    o.instances[L"other"].ref = L"1111222233334444";
    o.instances[L"added"].ref = L"clock";
    o.instances[L"added"].values[L"size"] = L"8";  // 1.0's key for p1.size
    o.instances[L"ghost"].values[L"size"] = L"8";
    std::vector<std::wstring> problems;
    const theme::Theme e = theme::Edited(t, o, &problems);
    CHECK(e.wallpaper == L"none" && e.fit == Scaling::Stretch);
    CHECK(e.components.size() == 3);
    // The clock's values that 1.0 kept under keys of its format 1 file are its own now: size is p1.size,
    // p1.l1.t1.weight the time's weight.
    const theme::Instance *clock = e.Find(L"clock");
    CHECK(clock && clock->sets == (skin::Values{{L"color", L"#222222"}, {L"p1.size", L"12"}, {L"time.weight", L"600"}}));
    const theme::Instance *other = e.Find(L"other");
    CHECK(other && other->visible && other->ref == L"1111222233334444" && other->sets.empty());
    const theme::Instance *added = e.Find(L"added");
    CHECK(added && added->ref == L"clock" && added->visible && added->sets == (skin::Values{{L"p1.size", L"8"}}));
    CHECK(!e.Find(L"ghost"));
    CHECK(problems.size() == 1);
    // No overrides: the theme itself, the clock's size that 1.0 kept under its own key.
    theme::Theme renamed = t;
    renamed.components[0].sets = {{L"color", L"#111111"}, {L"p1.size", L"12"}};
    CHECK(theme::Normalize(theme::Edited(t, ThemeOverrides{})) == theme::Normalize(renamed));
    // Never more than 64 instances.
    ThemeOverrides many;
    for (int i = 0; i < 65; ++i) many.instances[L"n" + std::to_wstring(i)].ref = L"clock";
    problems.clear();
    const theme::Theme crowded = theme::Edited(t, many, &problems);
    CHECK(crowded.components.size() == 64 && problems.size() == 3);
    // Up to 8 are written as format 1, more as format 2, and read back.
    CHECK(theme::Normalize(t).find("format=\"1\"") != std::string::npos);
    const std::string text = theme::Normalize(crowded);
    theme::Theme back;
    CHECK(text.find("format=\"2\"") != std::string::npos);
    CHECK(theme::Parse(text, theme::Form::Installed, &back, nullptr) && back.components.size() == 64);
}

// Versions before 1.3 call a theme with a panel key they do not know damaged, whatever the key: one with a key
// 1.3 added says format 3, so that they say it needs a newer AnimeLogon instead.
TEST(ThemeSaysFormat3WhereverAPanelHasWhat13Added) {
    auto format = [](const std::wstring &key, const std::wstring &value) {
        theme::Theme t;
        t.name = L"tilted";
        t.wallpaper = L"wallpaper.png";
        t.components = {theme::Instance{L"one", L"components/new.alcomp", true, {{key, value}}}};
        const std::string text = theme::Normalize(t);
        theme::Theme back;
        // Without a layer, too, it is read back as it was.
        CHECK(theme::Parse(text, theme::Form::Package, &back, nullptr) && theme::Normalize(back) == text);
        return text.find("format=\"3\"") != std::string::npos ? 3 : text.find("format=\"2\"") != std::string::npos ? 2 : 0;
    };
    CHECK(format(L"p1.rotate-x", L"15") == 3);
    CHECK(format(L"p1.rotate-y", L"-40") == 3);
    CHECK(format(L"p12.perspective", L"0.5") == 3);
    CHECK(format(L"p1.plane", L"0") == 3);
    CHECK(format(L"p1.reflection-plane", L"0") == 3);
    CHECK(format(L"p2.delay", L"1.5") == 3);
    // What 1.2 knows goes on saying 2, and so does a setting of the component's own that only looks like one.
    CHECK(format(L"p1.rotate", L"15") == 2);
    CHECK(format(L"p1.width", L"20") == 2);
    CHECK(format(L"panel.delay", L"1.5") == 2);
    CHECK(format(L"delay", L"1.5") == 2);
}

// Versions through 1.5.1 call a theme with a panel pinned to its anchor damaged: it says format 6, so that they
// say it needs a newer AnimeLogon instead. What else a theme has does not make it an earlier one.
TEST(ThemeSaysFormat6WhereAPanelIsPinned) {
    theme::Theme t;
    t.name = L"pinned";
    t.wallpaper = L"wallpaper.png";
    t.material = L"liquid";
    t.components = {theme::Instance{L"one", L"components/new.alcomp", true, {{L"p1.delay", L"1"}, {L"p2.pin", L"true"}}}};
    const std::string text = theme::Normalize(t);
    theme::Theme back;
    std::wstring error;
    CHECK(text.find("format=\"6\"") != std::string::npos);
    CHECK(theme::Parse(text, theme::Form::Package, &back, &error) && theme::Normalize(back) == text && back.material == L"liquid");
    t.components[0].sets.erase(L"p2.pin");
    CHECK(theme::Normalize(t).find("format=\"4\"") != std::string::npos);
    // A setting of the component's own that only looks like it says nothing.
    t.components[0].sets = {{L"panel.pin", L"true"}, {L"pin", L"true"}};
    t.material.clear();
    CHECK(theme::Normalize(t).find("format=\"2\"") != std::string::npos);
    CHECK(!Parses(Theme(kWallpaper + kClock, "format=\"7\" name=\"t\""), theme::Form::Installed, &error) && error.find(L"newer") != std::wstring::npos);
}

// AnimeLogon 1.0 reads format 1 alone, and calls anything else in theme.xml damaged: a theme it cannot
// read says format 2, so that it says the theme needs a newer AnimeLogon instead.
TEST(ThemeSaysFormat2WhereverOneDotZeroCannotReadIt) {
    auto format = [](const theme::Theme &t, theme::Form form = theme::Form::Package) {
        const std::string text = theme::Normalize(t);
        theme::Theme back;
        // Whatever it says, it is read back as it was.
        CHECK(theme::Parse(text, form, &back, nullptr) && theme::Normalize(back) == text);
        return text.find("format=\"2\"") != std::string::npos ? 2 : text.find("format=\"1\"") != std::string::npos ? 1 : 0;
    };
    auto instance = [](const std::wstring &id, const std::wstring &ref, skin::Values sets = {}) {
        return theme::Instance{id, ref, true, std::move(sets)};
    };
    // What 1.0 reads: its five built-in components, a format 1 component file, an installed one, and
    // keys that are setting ids or adjustment keys of a format 1 component.
    theme::Theme plain;
    plain.name = L"plain";
    plain.wallpaper = L"wallpaper.png";
    plain.components = {instance(L"clock", L"clock", {{L"color", L"#FFFFFF"}, {L"shade", L"off"}, {L"p1.anchor", L"top"},
                                                      {L"p1.l1.t1.size", L"1.2"}, {L"p1.s1.blur", L"0.1"}, {L"p1.b.padding-x", L"1"},
                                                      {L"p12.l3.r2.track-opacity", L"0.5"}, {L"p1.l1.a1.idle-opacity", L"0"},
                                                      {L"p1.l2.gap", L"1"}, {L"size", L"8"}, {L"position", L"bottom-left"}}),
                        instance(L"battery", L"battery"), instance(L"media", L"media"), instance(L"countdown", L"countdown"),
                        instance(L"spectrum", L"spectrum"), instance(L"mine", L"components/mine.xml", {{L"words-2", L"x"}})};
    CHECK(format(plain) == 1);
    // The scene 1.0 refuses with a message of its own, and goes on saying 1.
    theme::Theme scene = plain;
    scene.wallpaper = L"wallpaper.alscene";
    CHECK(format(scene) == 1);

    // A web wallpaper.
    theme::Theme web = plain;
    web.wallpaper = L"wallpaper.alweb";
    CHECK(format(web) == 2);
    // A format 2 component.
    theme::Theme alcomp = plain;
    alcomp.components.push_back(instance(L"new", L"components/new.alcomp"));
    CHECK(format(alcomp) == 2);
    // Every built-in component but 1.0's five.
    int others = 0;
    for (const std::wstring &id : BuiltInComponents()) {
        theme::Theme t = plain;
        t.components = {instance(L"one", id)};
        const bool known = id == L"clock" || id == L"battery" || id == L"media" || id == L"countdown" || id == L"spectrum";
        CHECK(format(t) == (known ? 1 : 2));
        others += !known;
    }
    CHECK(others > 0);
    // A key 1.0 does not take: format 2's setting keys, with a group before them or a `_` in them, and a
    // format 2 panel's box and turn, which are all a theme takes that 1.0 does not.
    for (const wchar_t *key : {L"time.size", L"shade_strength", L"shadow.opacity", L"animation.delay", L"q1.size",
                               L"backdrop.padding_x", L"a_b", L"p1.width", L"p1.height", L"p1.rotate"}) {
        CHECK(theme::IsSetKey(key));
        theme::Theme t = plain;
        t.components[0].sets[key] = L"1";
        CHECK(format(t) == 2);
        // The same key on a component that is not built in.
        t = plain;
        t.components[5].sets[key] = L"1";
        CHECK(format(t) == 2);
    }
    // What 1.0 refused as a key no theme holds now either.
    const std::wstring tooLong(33, L'a');
    for (const wchar_t *key : {L"p1.l1.t1.outline", L"p1.b.blur", L"p1.l1.t1.value", L"p1.when", L"p0.size",
                               L"p100.size", L"p1.l1.x1.size", L"p1.s1.spread", L"Size", L"p1.l1.t1.size.x", tooLong.c_str()})
        CHECK(!theme::IsSetKey(key));
    theme::Theme longest = plain;
    longest.components[0].sets[std::wstring(32, L'a')] = L"1";
    CHECK(format(longest) == 1);
    // The theme that comes with AnimeLogon, which sets the clock's shadow, and so any copy of it.
    CHECK(format(theme::Default(), theme::Form::Installed) == 2);
    // Format 1 itself is not narrowed: a theme that says 1 with any of these is read as before.
    CHECK(Parses(Theme(kWallpaper + "<component id=\"c\" ref=\"clock\"><set key=\"time.size\" value=\"1\"/></component>")));
}

// 1.0 kept a panel's place and size as the settings `position` and `size`, and the adjustments p1.anchor
// and p1.size over them. Where both are kept together -- 1.0 copied a component's values to another theme
// so, and a theme.xml may say both -- the adjustments are what 1.0 showed, and what is shown now.
TEST(ThemeKeepsThePanelsAdjustedPlaceOverItsOldSettings) {
    for (const wchar_t *id : {L"clock", L"spectrum", L"battery", L"media", L"countdown"}) {
        const skin::Values both = {{L"position", L"top"}, {L"p1.anchor", L"bottom-left"}, {L"size", L"6"}, {L"p1.size", L"14"},
                                   {L"color", L"#FFFFFF"}};
        CHECK(Migrated(id, both) == (skin::Values{{L"p1.anchor", L"bottom-left"}, {L"p1.size", L"14"}, {L"color", L"#FFFFFF"}}));
        // Alone, the old settings are the place and size.
        CHECK(Migrated(id, {{L"position", L"top"}, {L"size", L"6"}}) == (skin::Values{{L"p1.anchor", L"top"}, {L"p1.size", L"6"}}));
        // One of each.
        CHECK(Migrated(id, {{L"position", L"top"}, {L"p1.size", L"14"}, {L"size", L"6"}}) ==
              (skin::Values{{L"p1.anchor", L"top"}, {L"p1.size", L"14"}}));
    }
    // In a theme and in the person's values alike; the person's still win over the theme's.
    theme::Theme t;
    CHECK(theme::Parse(Theme(kWallpaper + "<component id=\"clock\" ref=\"clock\"><set key=\"size\" value=\"6\"/>"
                                          "<set key=\"p1.size\" value=\"14\"/><set key=\"position\" value=\"top\"/></component>"),
                       theme::Form::Installed, &t, nullptr));
    CHECK(theme::Edited(t, {}).components[0].sets == (skin::Values{{L"p1.anchor", L"top"}, {L"p1.size", L"14"}}));
    ThemeOverrides o;
    o.instances[L"clock"].values = {{L"size", L"9"}, {L"p1.size", L"11"}};
    CHECK(theme::Edited(t, o).components[0].sets == (skin::Values{{L"p1.anchor", L"top"}, {L"p1.size", L"11"}}));
}

// theme.<id>.order puts a theme's instances in another order, the one drawn at the bottom first.
TEST(ThemeEditedDrawsInstancesInTheOrderGiven) {
    theme::Theme t;
    CHECK(theme::Parse(Theme(kWallpaper + kClock + "<component id=\"b\" ref=\"0a7b0a7b0a7b0a7b\"/>"
                             "<component id=\"c\" ref=\"0a7b0a7b0a7b0a7b\" visible=\"false\"/>"),
                       theme::Form::Installed, &t, nullptr));
    auto ids = [](const theme::Theme &e) {
        std::wstring s;
        for (const theme::Instance &i : e.components) s += (s.empty() ? L"" : L",") + i.id;
        return s;
    };
    ThemeOverrides o;
    o.instances[L"added"].ref = L"clock";
    // Without an order: the theme's own as written, added ones after them in id order.
    CHECK(ids(theme::Edited(t, o)) == L"clock,b,c,added");
    // Hidden ones are ordered too; an id that names nothing is passed over.
    o.order = std::vector<std::wstring>{L"c", L"added", L"gone", L"clock", L"b"};
    const theme::Theme e = theme::Edited(t, o);
    CHECK(ids(e) == L"c,added,clock,b");
    CHECK(e.Find(L"c") && !e.Find(L"c")->visible && e.Find(L"added")->ref == L"clock");
    // Those it does not name go over those it names, in the theme's order.
    o.order = std::vector<std::wstring>{L"b"};
    CHECK(ids(theme::Edited(t, o)) == L"b,clock,c,added");
    // Written into theme.xml as it is drawn: exported, a later one still covers an earlier one.
    theme::Theme back;
    CHECK(theme::Parse(theme::Normalize(theme::Edited(t, o)), theme::Form::Installed, &back, nullptr));
    CHECK(ids(back) == L"b,clock,c,added");

    // In settings.ini: ids, each once, at most as many as a theme's 64 components and 64 layers.
    const std::wstring id = L"0123456789abcdef", key = L"theme." + id + L".order = ";
    std::vector<std::wstring> problems;
    Settings s = ParseSettings(L"theme = default\r\n" + key + L"c,added,clock\r\n", &problems);
    CHECK(problems.empty() && s.OverridesFor(id).order == (std::vector<std::wstring>{L"c", L"added", L"clock"}));
    CHECK(SerializeSettings(s).find(key + L"c,added,clock\r\n") != std::wstring::npos);
    std::wstring tooMany;
    for (int n = 0; n < 129; ++n) tooMany += (n ? L"," : L"") + (L"i" + std::to_wstring(n));
    for (const std::wstring bad : {L"", L"c,,clock", L"c,clock,c", L"c,Clock", L"c,", tooMany.c_str()}) {
        problems.clear();
        s = ParseSettings(L"theme = default\r\n" + key + bad + L"\r\n", &problems);
        CHECK(!s.OverridesFor(id).order && problems.size() == 1);
    }
}

TEST(ThemeDefaultIsBuiltIn) {
    const theme::Theme &d = theme::Default();
    // The bundled wallpaper install.exe writes, and the clock.
    CHECK(!d.name.empty() && d.wallpaper == kBundledWallpaper && d.fit == Scaling::Fill);
    CHECK(IsWallpaperId(kBundledWallpaper) && IsWallpaperRef(kBundledWallpaper));
    CHECK(d.components.size() == 1 && d.components[0].id == L"clock" && d.components[0].ref == L"clock");
    // On its light wallpaper the clock's shade is off and a soft indigo shadow lifts the strokes.
    CHECK(d.components[0].visible && d.components[0].sets.size() == 5);
    CHECK(d.components[0].sets.count(L"shade") && d.components[0].sets.at(L"shade") == L"off");
    CHECK(d.components[0].sets.count(L"shadow.opacity") && d.components[0].sets.at(L"shadow.opacity") == L"0.5");
    CHECK(d.components[0].sets.count(L"shadow.color") && d.components[0].sets.at(L"shadow.color") == L"#34285F");
    skin::Skin builtIn;
    CHECK(BuiltInComponent(kClockComponent, &builtIn));
    for (const auto &[key, value] : d.components[0].sets) CHECK(skin::Accepts(builtIn, key, value));
    std::wstring error;
    theme::Theme parsed;
    CHECK(theme::Parse(theme::DefaultText(), theme::Form::Installed, &parsed, &error) && error.empty());
    // Exported, the bundled wallpaper travels as the package's video like any other.
    theme::Theme packed = d;
    CHECK(theme::ToPackage(&packed, L"wallpaper.mp4", {}, &error) && packed.wallpaper == L"wallpaper.mp4");
    theme::Theme loaded;
    CHECK(LoadTheme(L"default", &loaded) && theme::Normalize(loaded) == theme::Normalize(d));
    CHECK(!LoadTheme(L"../x", &loaded) && !LoadTheme(L"Default", &loaded));
    CHECK(ThemeExists(L"default"));
    CHECK(IsThemeId(L"default") && IsThemeId(L"0123456789abcdef") && IsThemeId(NewThemeId()));
    CHECK(!IsThemeId(L"Default") && !IsThemeId(L"0123456789ABCDEF") && !IsThemeId(L"..\\x") && !IsThemeId(L""));
    const std::vector<ThemeEntry> themes = ListThemes();
    CHECK(!themes.empty() && themes[0].id == L"default" && themes[0].builtIn && themes[0].name == d.name);
    CHECK(ThemeFilePath(L"0123456789abcdef").size() > 40 &&
          ThemeFilePath(L"0123456789abcdef").find(L"\\themes\\0123456789abcdef\\theme.xml") != std::wstring::npos);

    // The built-in wallpaper has no files; "none" is not a wallpaper.
    WallpaperInfo w;
    CHECK(LoadWallpaper(L"default", &w) && w.builtIn && w.kind == WallpaperKind::Image && w.id == L"default");
    CHECK(w.videoPath.empty() && w.audioPath.empty() && w.imagePath.empty());
    CHECK(!LoadWallpaper(L"none", &w) && !LoadWallpaper(L"../x", &w));
    const std::vector<WallpaperInfo> wallpapers = ListWallpapers();
    CHECK(!wallpapers.empty() && wallpapers[0].builtIn);

    // The built-in component is the clock; "default", its name from before themes, names nothing.
    skin::Skin clock;
    CHECK(LoadComponent(L"clock", &clock) && clock.format2 && clock.name == L"\x65F6\x949F");  // 时钟
    std::wstring why;
    CHECK(!LoadComponent(L"default", &clock, &why) && !why.empty());
    CHECK(!LoadComponent(L"Clock", &clock) && !LoadComponent(L"..\\x", &clock));
    CHECK(IsComponentId(L"clock") && IsComponentId(L"0123456789abcdef") && IsComponentId(NewComponentId()));
    CHECK(!IsComponentId(L"default") && !IsComponentId(L"Clock") && !IsComponentId(L""));
    const std::vector<ComponentEntry> components = ListComponents();
    CHECK(!components.empty() && components[0].id == L"clock" && components[0].builtIn && components[0].category == L"time");
}

TEST(ComponentRootIsRenamed) {
    CHECK(ToUtf8(kFormat1Clock).find("<component ") != std::string::npos);
    CHECK(ToUtf8(kFormat1Clock).find("<skin") == std::string::npos);
    CHECK(ParsesComponent("<component format=\"1\" name=\"t\">" + kPanel + "</component>"));
    // <skin>, the root's name from before themes, is refused like any other.
    CHECK(!ParsesComponent("<skin format=\"1\" name=\"t\">" + kPanel + "</skin>"));
    CHECK(!ParsesComponent("<widget format=\"1\" name=\"t\">" + kPanel + "</widget>"));
    CHECK(!ParsesComponent("<component format=\"1\">" + kPanel + "</component>"));
    skin::Skin read;
    CHECK(skin::Parse("<component format=\"1\" name=\"t\">" + kPanel + "</component>", &read, nullptr));
    const std::string normal = skin::Normalize(read);
    CHECK(normal.find("<component ") != std::string::npos && normal.find("</component>") != std::string::npos);
    CHECK(normal.find("skin") == std::string::npos);
    CHECK(ParsesComponent(normal));
    // settings.ini gives "ref" and "visible" to the instance, so no component may use them.
    for (const char *id : {"ref", "visible"})
        CHECK(!ParsesComponent("<component format=\"1\" name=\"t\"><settings><toggle id=\"" + std::string(id) +
                               "\" label=\"T\" default=\"on\" on=\"1\" off=\"0\"/></settings>" + kPanel + "</component>"));
    CHECK(ParsesComponent("<component format=\"1\" name=\"t\"><settings><toggle id=\"shown\" label=\"T\" default=\"on\" "
                          "on=\"1\" off=\"0\"/></settings>" + kPanel + "</component>"));
}

TEST(ComponentAcceptsWhatItHas) {
    const skin::Skin &s = Format1Clock();
    CHECK(skin::Accepts(s, L"color", L"#12ABEF"));
    CHECK(!skin::Accepts(s, L"color", L"blue"));
    CHECK(skin::Accepts(s, L"size", L"20") && !skin::Accepts(s, L"size", L"30"));
    CHECK(skin::Accepts(s, L"shade", L"off") && !skin::Accepts(s, L"shade", L"0"));
    CHECK(!skin::Accepts(s, L"nosuch", L"1"));
    CHECK(skin::Accepts(s, L"p1.size", L"12"));
    CHECK(skin::Accepts(s, L"p1.l1.t1.weight", L"600") && skin::Accepts(s, L"p1.l1.t2.weight", L"bold"));
    CHECK(!skin::Accepts(s, L"p1.l1.t1.weight", L"heavy"));
    CHECK(!skin::Accepts(s, L"p1.l1.t3.weight", L"600"));  // the first line has two texts
    CHECK(!skin::Accepts(s, L"p1.l3.t1.weight", L"600"));  // and the panel two lines
    CHECK(skin::Accepts(s, L"p1.l2.gap", L"0.3") && skin::Accepts(s, L"p1.l1.gap", L"0.3"));
    CHECK(skin::Accepts(s, L"p1.s1.opacity", L"0.5") && !skin::Accepts(s, L"p1.s2.opacity", L"0.5"));
    CHECK(skin::Accepts(s, L"p1.b.opacity", L"0.5") && !skin::Accepts(s, L"p1.b.opacity", L"2"));
    CHECK(!skin::Accepts(s, L"p2.size", L"10"));
    CHECK(!skin::Accepts(s, L"p1.l1.t1.value", L"{date}"));
}

// An import's trial: what it makes of the times it is given, in turn.
TEST(SceneTrialTimesASlowRunAgainAndTakesTheShorter) {
    struct Case { std::vector<float> times; float milliseconds, scale, fps; size_t runs, waits; };
    for (const Case &c : std::vector<Case>{
             {{0.7f}, 0.7f, 1, 60, 1, 0},                          // quick
             {{11.77f, 0.7f}, 0.7f, 1, 60, 2, 1},                  // the PC busy for a moment
             {{0.7f, 11.77f}, 0.7f, 1, 60, 1, 0},
             {{40, 0.9f}, 0.9f, 1, 60, 2, 1},                      // busier still: neither the rate nor the scale comes down
             {{12, 11}, 11, 1, 30, 2, 1},                          // slow both times: held at 30
             {{9, 14}, 9, 1, 30, 2, 1},
             {{25, 30, 12}, 12, .8f, 30, 3, 1},                    // too slow at full size, quick enough at a smaller one
             {{25, 30, 40, 15}, 15, .8f, 30, 4, 2},                // the same, busy for a moment at that size
             {{200, 200, 60, 60}, 60, .5f, 0, 4, 2}}) {            // too slow at half the size: the still picture
        size_t runs = 0, waits = 0;
        scene::Trial found;
        const auto time = [&](float, int frames, float *milliseconds) {
            CHECK(frames == (runs < 2 && found.scale == 1 ? 32 : 16));
            *milliseconds = runs < c.times.size() ? c.times[runs] : 1000;
            ++runs;
            return true;
        };
        CHECK(scene::RunTrial(time, [&] { ++waits; }, &found));
        const bool as = found.milliseconds == c.milliseconds && std::abs(found.scale - c.scale) < 1e-3f && found.fps == c.fps && runs == c.runs && waits == c.waits;
        if (!as) std::printf("    %g ms first: %g ms, scale %g, %g fps after %zu runs\n", c.times[0], found.milliseconds, found.scale, found.fps, runs);
        CHECK(as);
    }
    // Stopped, it finds nothing.
    scene::Trial found;
    CHECK(!scene::RunTrial([](float, int, float *) { return false; }, [] {}, &found));
}
TEST(SceneTrialProfileRejectsInvalidBudgetAndDimensions) {
    WallpaperInfo w; w.kind = WallpaperKind::Scene; w.width = 1920; w.height = 1080;
    w.sceneTrialWidth = 3840; w.sceneTrialHeight = 2160; w.sceneFps = 30; w.sceneScale = 50; w.sceneP95Us = 12345;
    WallpaperInfo again; std::wstring why;
    const auto text = SerializeWallpaperInfo(w);
    CHECK(ParseWallpaperInfo(text,&again,&why));
    CHECK(again.sceneTrialWidth == 3840 && again.sceneTrialHeight == 2160 && again.sceneFps == 30 && again.sceneScale == 50);
    CHECK(!ParseWallpaperInfo(text+L"scene_fps=59\n",&again,&why));
    CHECK(!ParseWallpaperInfo(text+L"scene_scale=49\n",&again,&why));
    CHECK(!ParseWallpaperInfo(text+L"scene_p95_us=nan\n",&again,&why));
    CHECK(!ParseWallpaperInfo(text+L"scene_trial_width=0\n",&again,&why));
}
TEST(WallpaperInfoRoundTrip) {
    WallpaperInfo v;
    v.kind = WallpaperKind::Video;
    v.name = L"\x665A\x971E\r\nsecond line";
    v.sourceName = L"clip.mkv";
    v.importedAt = L"2026-10-02T12:00:00";
    v.width = 1920;
    v.height = 1080;
    v.frameRateNum = 30000;
    v.frameRateDen = 1001;
    v.durationMs = 12345;
    v.hasAudio = true;
    v.sha256 = std::wstring(64, L'a');
    WallpaperInfo w;
    std::wstring why;
    CHECK(ParseWallpaperInfo(SerializeWallpaperInfo(v), &w, &why));
    CHECK(w.kind == WallpaperKind::Video && w.name == L"\x665A\x971E  second line" && w.sourceName == L"clip.mkv");
    CHECK(w.importedAt == v.importedAt && w.width == 1920 && w.height == 1080);
    CHECK(w.frameRateNum == 30000 && w.frameRateDen == 1001 && w.durationMs == 12345 && w.hasAudio);
    CHECK(w.sha256 == v.sha256);
    CHECK(w.videoPath.empty() && w.bytes == 0 && !w.builtIn);

    WallpaperInfo image;
    image.kind = WallpaperKind::Image;
    image.name = L"sea";
    image.width = 3840;
    image.height = 2160;
    image.sha256 = L"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const std::wstring text = SerializeWallpaperInfo(image);
    CHECK(text.find(L"type = image") != std::wstring::npos && text.find(L"frame_rate") == std::wstring::npos);
    CHECK(ParseWallpaperInfo(text, &w) && w.kind == WallpaperKind::Image && w.width == 3840 && w.height == 2160);
    CHECK(w.sha256 == image.sha256 && !w.hasAudio && w.durationMs == 0);
    // Video fields mean nothing for an image.
    CHECK(ParseWallpaperInfo(L"type = image\nwidth = 10\nheight = 10\naudio = true\n", &w) && !w.hasAudio);
    // Without a hash it still loads; unknown keys are ignored.
    CHECK(ParseWallpaperInfo(L"type = image\nwidth = 10\nheight = 10\nfuture = 1\n", &w) && w.sha256.empty());

    CHECK(ParseWallpaperInfo(L"type = scene\nwidth = 10\nheight = 10\n", &w, &why));
    CHECK(w.kind == WallpaperKind::Scene && !w.sceneVideo);
    CHECK(!ParseWallpaperInfo(L"width = 10\nheight = 10\n", &w));
    CHECK(!ParseWallpaperInfo(L"type = gif\nwidth = 10\nheight = 10\n", &w));
    CHECK(!ParseWallpaperInfo(L"type = image\nwidth = 10\n", &w));
    CHECK(!ParseWallpaperInfo(L"type = image\nwidth = 7681\nheight = 10\n", &w));
    CHECK(ParseWallpaperInfo(L"type = image\nwidth = 7680\nheight = 4320\n", &w));
    CHECK(!ParseWallpaperInfo(L"type = video\nwidth = 10\nheight = 10\nduration_ms = 5\n", &w));
    CHECK(!ParseWallpaperInfo(L"type = video\nwidth = 10\nheight = 10\nframe_rate = 30/1\n", &w));
    CHECK(ParseWallpaperInfo(L"type = video\nwidth = 10\nheight = 10\nframe_rate = 30/1\nduration_ms = 5\n", &w));
    CHECK(!ParseWallpaperInfo(L"type = image\nwidth = 10\nheight = 10\nsha256 = " + std::wstring(63, L'a') + L"\n", &w));
    CHECK(!ParseWallpaperInfo(L"type = image\nwidth = 10\nheight = 10\nsha256 = " + std::wstring(64, L'A') + L"\n", &w));

    CHECK(IsWallpaperId(NewWallpaperId()) && !IsWallpaperId(L"default") && !IsWallpaperId(L"0123456789ABCDEF"));
    CHECK(IsWallpaperRef(L"default") && IsWallpaperRef(L"none") && IsWallpaperRef(L"0123456789abcdef"));
    CHECK(!IsWallpaperRef(L"wallpaper.mp4") && !IsWallpaperRef(L""));
    const std::wstring dir = L"\\wallpapers\\0123456789abcdef\\";
    CHECK(WallpaperVideoPath(L"0123456789abcdef").find(dir + L"video.mp4") != std::wstring::npos);
    CHECK(WallpaperAudioPath(L"0123456789abcdef").find(dir + L"audio.wav") != std::wstring::npos);
    CHECK(WallpaperImagePath(L"0123456789abcdef").find(dir + L"image.bmp") != std::wstring::npos);
    CHECK(WallpaperInfoPath(L"0123456789abcdef").find(dir + L"wallpaper.ini") != std::wstring::npos);
}
