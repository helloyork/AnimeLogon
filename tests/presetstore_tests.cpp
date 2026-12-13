// An author's own presets (app/src/presetstore.h): the file they go from person to person in, written and read back,
// refused for what it may not say and for any byte changed, damaged at random and never read past; and the folder they
// are kept in, with two Editors at it and files in it that cannot be read.
#include "check.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "animelogon/scenedraft.h"
#include "animelogon/text.h"
#include "json.h"
#include "presetstore.h"

using namespace app::presets;
using animelogon::FromUtf8;
using animelogon::ToUtf8;
using animelogon::xml::Element;
namespace sd = animelogon::scenedraft;

namespace {

Element Key(const wchar_t *at, const wchar_t *value) { return {L"key", {{L"at", at}, {L"value", value}}, {}, 0}; }

sd::Pixels Noise(int w, int h, uint32_t seed) {
    std::mt19937 random(seed);
    sd::Pixels p{sd::Format::Color, w, h, {}};
    for (int i = 0; i < w * h * 4; ++i) p.bytes.push_back((uint8_t)random());
    // Wholly transparent ones too, whose colours are kept.
    for (size_t i = 3; i < p.bytes.size(); i += 28) p.bytes[i] = 0;
    return p;
}

Preset Wind() {
    Preset p;
    p.name = L"发丝风 & \"gust\"";
    p.type = L"flow";
    p.as = L"wind";
    p.length = L"12";
    p.values = {{L"speed", L"0.4"}, {L"direction", L"75"}, {L"mix", L"0.8"}};
    p.clips = {{L"clip", {{L"id", L"c1"}, {L"name", L"阵风"}, {L"length", L"4"}, {L"gap", L"1-3"}, {L"seed", L"5"}}, {}, 0}};
    p.motions = {{L"keys", {{L"property", L"amount"}, {L"clip", L"c1"}}, {Key(L"0", L"0.01"), Key(L"2", L"0.03"), Key(L"4", L"0.01")}, 0},
                 {L"keys", {{L"property", L"amount"}, {L"add", L"true"}, {L"id", L"t1"}, {L"name", L"附加"}, {L"weight", L"0.5"}}, {Key(L"0", L"0"), Key(L"12", L"0.01")}, 0},
                 {L"wave", {{L"property", L"t1.weight"}, {L"amplitude", L"0.2"}, {L"period", L"3"}}, {}, 0},
                 {L"drive", {{L"property", L"speed"}, {L"by", L"audio.bass"}, {L"from", L"0.2"}, {L"to", L"0.9"}, {L"smoothing", L"0.5"}}, {}, 0}};
    return p;
}
Preset Petals() {
    Preset p;
    p.kind = Kind::Particles;
    p.name = L"Petals";
    p.values = {{L"preset", L"petals"}, {L"rate", L"30"}, {L"seed", L"7"}, {L"size-random", L"0.4 1.6"}, {L"vortex-center", L"0.2 0.8"}, {L"blend", L"add"}, {L"opacity", L"0.9"}};
    p.lives = {{L"over-life", {{L"property", L"size"}}, {Key(L"0", L"0.2"), Key(L"0.5", L"1"), Key(L"1", L"0")}, 0}};
    p.motions = {{L"wander", {{L"property", L"wind"}, {L"amplitude", L"40"}, {L"period", L"5"}}, {}, 0}};
    for (int i = 0; i < 3; ++i) {
        Picture picture;
        CHECK(Encode(Noise(256, 120 + i, 3u + i), &picture));
        p.pictures.push_back(std::move(picture));
    }
    return p;
}
Preset Sway() {
    Preset p;
    p.kind = Kind::Sway;
    p.name = L"Breeze";
    p.values = {{L"strength", L"14"}, {L"period", L"5"}, {L"lag", L"0.4"}};
    p.motions = {{L"wave", {{L"property", L"strength"}, {L"amplitude", L"4"}, {L"period", L"9"}}, {}, 0}};
    return p;
}
Preset Physics() {
    Preset p;
    p.kind = Kind::Physics;
    p.name = L"Heavy";
    p.values = {{L"elasticity", L"0.2"}, {L"damping", L"0.4"}, {L"gravity", L"1.5"}, {L"direction", L"90"}, {L"inertia", L"1"}};
    return p;
}
Preset Camera() {
    Preset p;
    p.kind = Kind::Camera;
    p.name = L"Drift";
    p.width = L"1920";
    p.height = L"1080";
    p.motions = {{L"wander", {{L"property", L"x"}, {L"amplitude", L"12"}, {L"period", L"9"}}, {}, 0}, {L"wave", {{L"property", L"scale"}, {L"amplitude", L"0.02"}, {L"period", L"14"}}, {}, 0}};
    return p;
}
std::vector<Preset> All() { return {Wind(), Petals(), Sway(), Physics(), Camera()}; }

bool ReadText(const std::string &text, std::vector<Preset> *out, Refusal *why) { return Read(reinterpret_cast<const uint8_t *>(text.data()), text.size(), out, why); }
// The text with the digest of what it says now, as whoever makes a file of their own would write it.
std::string Signed(std::string text) {
    const std::string mark = "sha256=\"";
    const size_t at = text.find(mark);
    if (at == std::string::npos || text.size() < at + mark.size() + 64) return text;
    const std::wstring digest = DigestOf(text, at + mark.size());
    for (size_t i = 0; i < digest.size(); ++i) text[at + mark.size() + i] = (char)digest[i];
    return text;
}
std::string File(const std::string &body) { return Signed("<presets format=\"1\" sha256=\"" + std::string(64, '0') + "\">" + body + "</presets>"); }

// How a file that says `body` is refused; None for one that is read.
Refusal Refuses(const std::string &body) {
    std::vector<Preset> out;
    Refusal why;
    const bool ok = ReadText(File(body), &out, &why);
    CHECK(ok == (why.why == Refused::None) && ok != out.empty());
    return why;
}

// A folder of the test's own, gone when it ends.
struct Folder {
    std::wstring dir;
    Folder() {
        wchar_t temp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, temp);
        dir = std::wstring(temp) + L"animelogon-presets-" + animelogon::RandomHex(6);
    }
    ~Folder() {
        for (const std::wstring &d : {dir + L"\\deleted", dir}) {
            WIN32_FIND_DATAW f{};
            HANDLE find = FindFirstFileW((d + L"\\*").c_str(), &f);
            if (find != INVALID_HANDLE_VALUE) {
                do DeleteFileW((d + L"\\" + f.cFileName).c_str());
                while (FindNextFileW(find, &f));
                FindClose(find);
            }
            RemoveDirectoryW(d.c_str());
        }
    }
};
void Put(const std::wstring &path, const std::string &text) { std::ofstream(path, std::ios::binary).write(text.data(), (std::streamsize)text.size()); }
std::string Get(const std::wstring &path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
size_t Files(const std::wstring &pattern) {
    size_t n = 0;
    WIN32_FIND_DATAW f{};
    HANDLE find = FindFirstFileW(pattern.c_str(), &f);
    if (find == INVALID_HANDLE_VALUE) return 0;
    do ++n;
    while (FindNextFileW(find, &f));
    FindClose(find);
    return n;
}
void Age(const std::wstring &path, int days) {
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    FILETIME t{};
    GetSystemTimeAsFileTime(&t);
    const uint64_t at = ((uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime) - (uint64_t)days * 24 * 3600 * 10000000;
    t = {(DWORD)at, (DWORD)(at >> 32)};
    CHECK(h != INVALID_HANDLE_VALUE && SetFileTime(h, nullptr, nullptr, &t));
    CloseHandle(h);
}
std::wstring NameOf(const Store &store, const std::wstring &id) {
    const auto p = store.Find(id);
    return p ? p->name : std::wstring();
}

}  // namespace

TEST(PresetsAreReadAsTheyWereWritten) {
    const std::vector<Preset> all = All();
    const std::string text = Write(all);
    std::vector<Preset> back;
    Refusal why;
    CHECK(ReadText(text, &back, &why) && back.size() == all.size() && why.why == Refused::None);
    if (back.size() != all.size()) {
        std::printf("  %ls: %ls\n", why.name.c_str(), why.detail.c_str());
        return;
    }
    for (size_t i = 0; i < all.size(); ++i)
        CHECK(back[i].kind == all[i].kind && back[i].name == all[i].name && back[i].values == all[i].values && back[i].pictures == all[i].pictures &&
              back[i].motions.size() == all[i].motions.size() && back[i].clips.size() == all[i].clips.size() && back[i].lives.size() == all[i].lives.size());
    CHECK(Write(back) == text);
    CHECK(Write({}).empty());
    // The pictures are the very pixels, with the colours of what is wholly transparent.
    for (int i = 0; i < 3; ++i) {
        const sd::PixelsRef p = Decode(back[1].pictures[i]);
        const sd::Pixels was = Noise(256, 120 + i, 3u + i);
        CHECK(p && p->width == was.width && p->height == was.height && p->bytes == was.bytes);
    }
    // One too large to wear is not taken.
    Picture picture;
    CHECK(!Encode(Noise(257, 4, 1), &picture));
}

TEST(PresetsGoToThePageAndBack) {
    for (Preset p : All()) {
        json::Writer w;
        w.BeginObject();
        WriteJson(w, p);
        w.EndObject();
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        Preset back = FromJson(v);
        CHECK(v[L"pictures"].size() == p.pictures.size());
        back.pictures = p.pictures;  // the page has only their sizes
        std::vector<Preset> read;
        Refusal why;
        CHECK(ReadText(Write({back}), &read, &why) && read.size() == 1);
        // The same but for the order the page's objects have their values in.
        json::Writer again;
        again.BeginObject();
        if (!read.empty()) WriteJson(again, FromJson(v));
        again.EndObject();
        json::Value u;
        CHECK(json::Parse(again.text(), &u) && u[L"values"].Members().size() == p.values.size() && u[L"motions"].size() == p.motions.size());
    }
}

TEST(PresetFileWithAnyByteChangedIsRefused) {
    const std::string text = Write({Wind(), Physics(), Camera()});
    std::vector<Preset> out;
    size_t read = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        for (const int bit : {0, 5}) {
            std::string bad = text;
            bad[i] ^= (char)(1 << bit);
            Refusal why;
            if (ReadText(bad, &out, &why)) ++read;
            else CHECK(why.why == Refused::Damaged || (i < 20 && why.why == Refused::NotPresets));
        }
    }
    CHECK(read == 0);
    for (size_t size = 0; size < text.size(); size += 7) {
        Refusal why;
        CHECK(!ReadText(text.substr(0, size), &out, &why) && (why.why == Refused::Damaged || (size < 20 && why.why == Refused::NotPresets)));
    }
    Refusal why;
    CHECK(!ReadText(text + "\n", &out, &why) && why.why == Refused::Damaged);
}

TEST(PresetFileOfANewerVersionSaysSo) {
    std::string text = Write({Physics()});
    text.replace(text.find("format=\"1\""), 10, "format=\"2\"");
    std::vector<Preset> out;
    Refusal why;
    CHECK(!ReadText(text, &out, &why) && why.why == Refused::Damaged);  // no version wrote that
    CHECK(!ReadText(Signed(text), &out, &why) && why.why == Refused::Newer);
    const std::string later = Signed("<presets format=\"30\" sha256=\"" + std::string(64, '0') + "\" author=\"x\"><what-is-to-come/></presets>");
    CHECK(!ReadText(later, &out, &why) && why.why == Refused::Newer);
    CHECK(!ReadText(Signed("<presets format=\"0\" sha256=\"" + std::string(64, '0') + "\"><preset/></presets>"), &out, &why) && why.why == Refused::Unknown);
    CHECK(!ReadText("PK\x03\x04", &out, &why) && why.why == Refused::NotPresets);
    CHECK(!ReadText("", &out, &why) && why.why == Refused::NotPresets);
}

TEST(PresetFileSaysNothingItMayNot) {
    const std::string wind = "<preset kind=\"effect\" name=\"a\" type=\"flow\">", end = "</preset>", one = "<key at=\"0\" value=\"0.01\"/>";
    CHECK(Refuses(wind + "<values speed=\"1\"/>" + end).why == Refused::None);
    CHECK(Refuses(wind + end).why == Refused::None);
    const struct {
        std::string body;
        const wchar_t *says;
    } bad[] = {
        {"", L"expected presets"},
        {"<thing/>", L"unknown element thing"},
        {"<preset kind=\"effect\" type=\"flow\"/>", L"needs a name"},
        {"<preset kind=\"effect\" type=\"flow\" name=\" a\"/>", L"needs a name"},
        {"<preset kind=\"effect\" type=\"flow\" name=\"" + std::string(65, 'a') + "\"/>", L"needs a name"},
        {"<preset kind=\"shader\" name=\"a\"/>", L"unknown kind of preset shader"},
        {"<preset kind=\"effect\" name=\"a\" type=\"explode\"/>", L"unknown effect explode"},
        {"<preset kind=\"effect\" name=\"a\" source=\"fx\"/>", L"does not take source"},
        {"<preset kind=\"effect\" name=\"a\" type=\"flow\" as=\"W1\"/>", L"invalid as"},
        // Nothing that is another picture's, a setting's or a file's.
        {wind + "<values mask=\"m\"/>" + end, L"does not take mask"},
        {wind + "<values when=\"power.source\"/>" + end, L"does not take when"},
        {wind + "<values speed=\"$fast\"/>" + end, L"unknown setting"},
        {"<preset kind=\"effect\" name=\"a\" type=\"rays\"><values center=\"0.5 0.5\"/></preset>", L"does not take center"},
        {"<preset kind=\"particles\" name=\"a\"><values source=\"p\"/></preset>", L"does not take source"},
        {"<preset kind=\"particles\" name=\"a\"><values x=\"4\"/></preset>", L"does not take x"},
        {"<preset kind=\"particles\" name=\"a\"><values emit=\"mask\"/></preset>", L"emit-mask"},
        {"<preset kind=\"particles\" name=\"a\"><wave property=\"x\" amplitude=\"1\" period=\"1\"/></preset>", L"does not move x"},
        {"<preset kind=\"sway\" name=\"a\"><values seed=\"4\"/></preset>", L"does not take seed"},
        {"<preset kind=\"sway\" name=\"a\"><wave property=\"phase\" amplitude=\"1\" period=\"1\"/></preset>", L"does not move phase"},
        {"<preset kind=\"camera\" name=\"a\" width=\"1920\" height=\"1080\"><values x=\"4\"/></preset>", L"does not take x"},
        // Values out of their range, of no kind there is, or that move what cannot.
        {wind + "<values speed=\"11\"/>" + end, L"speed"},
        {wind + "<values speed=\"nan\"/>" + end, L"speed"},
        {wind + "<values strength=\"1\"/>" + end, L"does not take strength"},
        {wind + "<wave property=\"direction\" amplitude=\"1\" period=\"1\"/>" + end, L"direction"},
        {wind + "<drive property=\"speed\" by=\"$x\" from=\"0\" to=\"1\"/>" + end, L"drive by"},
        {wind + "<drive property=\"speed\" by=\"secret.data\" from=\"0\" to=\"1\"/>" + end, L"drive by"},
        {wind + "<run property=\"speed\"/>" + end, L"cannot hold run"},
        {wind + "<param slot=\"0\" value=\"1\"/>" + end, L"cannot hold param"},
        {wind + "<over-life property=\"size\">" + one + "</over-life>" + end, L"cannot hold over-life"},
        {wind + "<picture png=\"AAAA\"/>" + end, L"cannot hold picture"},
        // Tracks that follow nothing there is, and what nothing follows.
        {wind + "<keys property=\"amount\">" + one + "</keys>" + end, L"need its length"},
        {"<preset kind=\"effect\" name=\"a\" type=\"flow\" length=\"4\"/>", L"a length goes with"},
        {wind + "<keys property=\"amount\" clip=\"c\">" + one + "</keys>" + end, L"unknown clip c"},
        {wind + "<clip id=\"c\" length=\"4\"/>" + end, L"a clip no keys follow"},
        {wind + "<clip id=\"c\" name=\"\" length=\"4\"/><keys property=\"amount\" clip=\"c\">" + one + "</keys>" + end, L"invalid name"},
        {wind + "<keys property=\"amount\" duration=\"4\" name=\"x\">" + one + "</keys>" + end, L"invalid name"},
        {wind + "<keys property=\"amount\" duration=\"4\" add=\"true\">" + one + "</keys>" + end, L"need an id"},
        {wind + "<keys property=\"amount\" duration=\"4\"/>" + end, L"keys hold 1 to"},
        {wind + "<values/><values/>" + end, L"one <values>"},
        {"<preset kind=\"physics\" name=\"a\"><values elasticity=\"0.2\" damping=\"0.4\" gravity=\"1.5\" direction=\"90\"/></preset>", L"physics has"},
        {"<preset kind=\"physics\" name=\"a\"><values elasticity=\"2\" damping=\"0.4\" gravity=\"1.5\" direction=\"90\" inertia=\"1\"/></preset>", L"out of its range"},
        {"<preset kind=\"physics\" name=\"a\"><values elasticity=\"x\" damping=\"0.4\" gravity=\"1.5\" direction=\"90\" inertia=\"1\"/></preset>", L"elasticity"},
        {"<preset kind=\"camera\" name=\"a\" width=\"1920\" height=\"1080\"/>", L"holds motions"},
        {"<preset kind=\"camera\" name=\"a\"><wave property=\"x\" amplitude=\"1\" period=\"1\"/></preset>", L"the width and the height"},
        {"<preset kind=\"camera\" name=\"a\" width=\"1920\" height=\"1e9\"><wave property=\"x\" amplitude=\"1\" period=\"1\"/></preset>", L"stage size"},
    };
    for (const auto &b : bad) {
        const Refusal why = Refuses(b.body);
        const bool said = why.why == Refused::Unknown && why.detail.find(b.says) != std::wstring::npos;
        if (!said) std::printf("  %s: %ls\n", b.body.c_str(), why.detail.c_str());
        CHECK(said);
    }
    std::string many = wind;
    for (int i = 0; i < 65; ++i) many += "<wave property=\"speed\" amplitude=\"0.1\" period=\"2\"/>";
    CHECK(Refuses(many + end).why == Refused::Unknown);
    many.clear();
    for (size_t i = 0; i <= kMaxInFile; ++i) many += wind + end;
    CHECK(Refuses(many).why == Refused::TooMany);
    // Text that is no such XML at all.
    for (const char *body : {"<preset", "text", "<!DOCTYPE x><preset/>", "<preset kind=\"effect\" kind=\"effect\"/>", "<preset><a><b><c/></b></a></preset>", "\xFF\xFE"})
        CHECK(Refuses(body).why == Refused::Unknown);
    const std::string huge(kMaxFileBytes + 1, ' ');
    std::vector<Preset> out;
    Refusal why;
    CHECK(!ReadText(huge, &out, &why) && why.why == Refused::TooLarge);
}

TEST(PresetPicturesAreSmallPngs) {
    Picture good;
    CHECK(Encode(Noise(40, 30, 9), &good));
    const auto with = [&](std::vector<uint8_t> png) {
        Preset p = Petals();
        Picture picture;
        picture.png = std::move(png);
        p.pictures = {picture};
        std::vector<Preset> out;
        Refusal why;
        ReadText(Write({p}), &out, &why);
        return why;
    };
    CHECK(with(good.png).why == Refused::None);
    CHECK(with({1, 2, 3}).why == Refused::BadPicture && with({1, 2, 3}).name == L"Petals");
    std::vector<uint8_t> cut(good.png.begin(), good.png.begin() + 60), wide = good.png, bmp = good.png;
    CHECK(with(cut).why == Refused::BadPicture);
    wide[16 + 2] = 2;  // 552 pixels wide, it says
    CHECK(with(wide).why == Refused::BadPicture);
    bmp[0] = 'B';
    CHECK(with(bmp).why == Refused::BadPicture);
    Preset nine = Petals();
    nine.pictures.assign(9, good);
    std::vector<Preset> out;
    Refusal why;
    CHECK(!ReadText(Write({nine}), &out, &why) && why.why == Refused::Unknown);
}

// With ANIMELOGON_PRESET_SEEDS=<folder>, the files written here are kept there, for a fuzzer to begin with.
TEST(PresetFilesDamagedAtRandomAreRefusedOrRead) {
    Preset small = Petals();
    small.pictures.clear();
    for (int i = 0; i < 2; ++i) {
        Picture picture;
        CHECK(Encode(Noise(12 + i, 9, 5u + i), &picture));
        small.pictures.push_back(std::move(picture));
    }
    const std::vector<std::string> seeds = {Write({Wind(), Sway(), Physics(), Camera()}), Write({small}), Write({Wind()})};
    wchar_t folder[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"ANIMELOGON_PRESET_SEEDS", folder, MAX_PATH))
        for (size_t i = 0; i < seeds.size(); ++i) Put(std::wstring(folder) + L"\\" + std::to_wstring(i) + kExtension, seeds[i]);
    std::mt19937 random(17);
    size_t read = 0, refused = 0;
    const std::string marks = "\"<>/=&;$ .-0129ae";
    for (int round = 0; round < 1500; ++round) {
        std::string bad = seeds[round % seeds.size()];
        const size_t body = bad.find("\">") + 2;
        for (int n = 1 + (int)(random() % 4); n > 0; --n) {
            const size_t at = body + random() % (bad.size() - body);
            switch (random() % 5) {
                case 0: bad[at] = (char)random(); break;
                case 1: bad[at] = marks[random() % marks.size()]; break;
                case 2: bad.erase(at, 1 + random() % 40); break;
                case 3: bad.insert(at, bad.substr(body + random() % (bad.size() - body), 1 + random() % 60)); break;
                case 4: bad.insert(at, 1, marks[random() % marks.size()]); break;
            }
            if (bad.size() <= body + 1) break;
        }
        std::vector<Preset> out;
        Refusal why;
        // As whoever made it on purpose would: with the digest of what it says.
        if (!ReadText(Signed(bad), &out, &why)) {
            ++refused;
            CHECK(out.empty() && why.why != Refused::None);
            continue;
        }
        ++read;
        // Whatever is read can be written, read again and shown.
        std::vector<Preset> again;
        CHECK(ReadText(Write(out), &again, &why) && again.size() == out.size());
        for (const Preset &p : out)
            for (const Picture &picture : p.pictures) CHECK(Decode(picture) != nullptr);
    }
    CHECK(read > 20 && refused > 500);
}

TEST(PresetStoreKeepsRenamesDeletesAndBringsBack) {
    Folder f;
    Store store(f.dir);
    Refusal why;
    std::vector<std::wstring> ids, more;
    CHECK(store.now().kept.empty() && !store.Refresh());
    CHECK(store.Add(All(), false, &ids, &why) && ids.size() == 5 && store.now().kept.size() == 5);
    if (ids.size() != 5) return;
    CHECK(Files(f.dir + L"\\*.new") == 0);
    // Another program start finds the same.
    Store later(f.dir);
    later.Take(Scan(f.dir));
    CHECK(later.now().kept.size() == 5 && NameOf(later, ids[0]) == Wind().name && later.Find(ids[1])->pictures == Petals().pictures);
    // The same name again gets a number, among those of its kind.
    Preset other = Physics();
    other.values[0].second = L"0.9";
    CHECK(store.Add({other, Physics()}, false, &more, &why) && more.size() == 2 && NameOf(store, more[0]) == L"Heavy 2" && NameOf(store, more[1]) == L"Heavy 3");
    Preset named = Sway();
    named.name = L"Heavy";
    CHECK(store.Add({named}, false, &more, &why) && NameOf(store, more[0]) == L"Heavy");
    // What is there already is not kept twice, whatever it is called.
    Preset again = Wind();
    again.name = L"Another name";
    CHECK(store.Add({again, Camera()}, true, &more, &why) && more.empty() && store.now().kept.size() == 8);

    CHECK(store.Rename(ids[0], L"  New\nname  ", &why) && NameOf(store, ids[0]) == L"New name" && store.Rename(ids[0], L" ", &why) && NameOf(store, ids[0]) == L"New name");
    CHECK(store.Rename(ids[0], std::wstring(80, L'a'), &why) && NameOf(store, ids[0]).size() == kMaxName);
    CHECK(!store.Rename(L"0123456789abcdef", L"x", &why) && why.why == Refused::Gone);
    CHECK(!store.Delete(L"..\\..\\projects", &why) && !store.Restore(L"", &why));

    CHECK(store.Delete(ids[0], &why) && !store.Find(ids[0]) && store.now().deleted.size() == 1 && store.now().deleted[0].id == ids[0] && store.now().deleted[0].preset);
    CHECK(!store.Delete(ids[0], &why) && why.why == Refused::Gone);
    CHECK(store.Restore(ids[0], &why) && store.Find(ids[0]) && store.now().deleted.empty());
    // One deleted long ago goes for good, as does what was left half written; what is kept stays.
    CHECK(store.Delete(ids[0], &why) && store.Delete(ids[1], &why));
    Age(f.dir + L"\\deleted\\" + ids[0] + kExtension, kDeletedDays + 1);
    Age(f.dir + L"\\" + ids[2] + kExtension, 400);
    const std::wstring left = f.dir + L"\\" + ids[2] + kExtension + L".01234567.new";
    Put(left, "half");
    Put(f.dir + L"\\mine.new", "not of the store");
    Tidy(f.dir);
    CHECK(Files(left) == 1);  // another Editor may be writing it now
    Age(left, 2);
    Age(f.dir + L"\\mine.new", 2);
    Tidy(f.dir);
    CHECK(Files(left) == 0 && Files(f.dir + L"\\mine.new") == 1);
    store.Refresh();
    CHECK(store.now().deleted.size() == 1 && store.now().deleted[0].id == ids[1] && store.Find(ids[2]));
}

TEST(PresetStoreLeavesWhatItCannotRead) {
    Folder f;
    Store store(f.dir);
    Refusal why;
    std::vector<std::wstring> ids;
    CHECK(store.Add({Wind(), Physics(), Camera()}, false, &ids, &why) && ids.size() == 3);
    if (ids.size() != 3) return;
    const auto path = [&](const std::wstring &id) { return f.dir + L"\\" + id + kExtension; };
    std::string broken = Get(path(ids[0]));
    broken[broken.size() / 2] ^= 1;
    Put(path(ids[0]), broken);
    std::string newer = Get(path(ids[1]));
    newer.replace(newer.find("format=\"1\""), 10, "format=\"7\"");
    newer = Signed(newer);
    Put(path(ids[1]), newer);
    Put(f.dir + L"\\readme.txt", "not of the store");
    Put(f.dir + L"\\My presets.alpreset", Write(All()));  // brought in by hand: that is what importing is for
    CHECK(store.Refresh() && store.now().kept.size() == 3);
    std::map<std::wstring, Refused> said;
    for (const Entry &e : store.now().kept) said[e.id] = e.why.why;
    CHECK(said[ids[0]] == Refused::Damaged && said[ids[1]] == Refused::Newer && said[ids[2]] == Refused::None);
    CHECK(!store.Find(ids[0]) && !store.Find(ids[1]) && store.Find(ids[2]));
    // Nothing done here touches them, and they can be deleted like any other.
    CHECK(!store.Rename(ids[0], L"x", &why) && store.Add(All(), true, &ids, &why));
    CHECK(Get(path(store.now().kept[0].id)).size() > 0);
    size_t same = 0;
    for (const Entry &e : store.now().kept) same += Get(path(e.id)) == broken || Get(path(e.id)) == newer;
    CHECK(same == 2);
    for (const Entry &e : std::vector<Entry>(store.now().kept))
        if (!e.preset) CHECK(store.Delete(e.id, &why) && store.Restore(e.id, &why));
    CHECK(!store.Refresh());
}

TEST(PresetStoreOfTwoEditorsLosesNothing) {
    Folder f;
    Store one(f.dir), two(f.dir);
    Refusal why;
    std::vector<std::wstring> a, b;
    CHECK(one.Add({Wind()}, false, &a, &why) && two.Add({Physics()}, false, &b, &why));
    CHECK(a.size() == 1 && b.size() == 1 && two.now().kept.size() == 2 && one.now().kept.size() == 1 && one.Refresh() && one.now().kept.size() == 2);
    if (a.empty() || b.empty()) return;
    // Renamed there, it is found by its new name here; deleted there, it is gone here.
    CHECK(two.Rename(a[0], L"Renamed", &why) && one.Refresh() && NameOf(one, a[0]) == L"Renamed");
    CHECK(one.Delete(b[0], &why) && !two.Rename(b[0], L"x", &why) && why.why == Refused::Gone && two.now().kept.size() == 1);
    CHECK(two.Restore(b[0], &why) && one.Refresh() && one.now().kept.size() == 2);
    // Many at once from both.
    std::vector<std::wstring> ids;
    for (int i = 0; i < 20; ++i) {
        Preset p = Physics();
        p.values[0].second = L"0." + std::to_wstring(10 + i);
        CHECK((i % 2 ? one : two).Add({p}, false, &ids, &why));
    }
    one.Refresh();
    two.Refresh();
    CHECK(one.now().kept.size() == 22 && two.now().kept.size() == 22);
    std::set<std::wstring> names;
    for (const Entry &e : one.now().kept) names.insert(e.preset->name);
    CHECK(names.size() == 22);
}
