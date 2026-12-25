// Pictures from the signed-in person's own session -- the cover of what plays, their account picture
// -- on their way to the lock screen (livepicture.h): the service's strict reader, the agent's
// decoding, the template binding of an image to a picture from data, and the capability list the
// settings app shows before a component comes in (capabilities.h).
#include <windows.h>

#include <algorithm>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "agentpictures.h"
#include "pipemessage.h"
#include "animelogon/alcrender.h"
#include "animelogon/bitmap.h"
#include "animelogon/capabilities.h"
#include "animelogon/i18n.h"
#include "animelogon/image.h"
#include "animelogon/livepicture.h"
#include "animelogon/secure.h"
#include "animelogon/skinpreview.h"
#include "animelogon/text.h"
#include "boxes.h"
#include "check.h"
#include "stagedcapabilities.h"

using namespace animelogon;

namespace {

const std::wstring kMeta = L"<meta format=\"2\" name=\"Test\"/>\n";
const RegionalFormat kUs{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};

std::shared_ptr<const alc::Component> Compile(const std::wstring &text, std::wstring *error = nullptr) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(text), c.get(), &why)) {
        if (error) *error = why;
        else std::printf("  %ls\n", why.c_str());
        return nullptr;
    }
    return c;
}

// A picture of one colour, premultiplied, `alpha` throughout.
data::Picture Solid(int w, int h, uint8_t b, uint8_t g, uint8_t r, uint8_t alpha = 255) {
    std::vector<uint8_t> px((size_t)w * h * 4);
    for (size_t i = 0; i < px.size(); i += 4) px[i] = b, px[i + 1] = g, px[i + 2] = r, px[i + 3] = alpha;
    data::Picture p;
    p.width = w;
    p.height = h;
    p.id = data::PictureId(w, h, px.data(), px.size());
    p.bgra = std::make_shared<const std::vector<uint8_t>>(std::move(px));
    return p;
}

std::vector<uint8_t> FileOf(const data::Picture &p) {
    return bitmap::BuildPremultiplied(p.width, p.height, p.bgra->data(), p.bgra->size());
}

void Put32(std::vector<uint8_t> *b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) (*b)[at + i] = (uint8_t)(v >> (8 * i));
}

SYSTEMTIME Friday() {
    SYSTEMTIME t{};
    t.wYear = 2026;
    t.wMonth = 11;
    t.wDay = 27;
    t.wDayOfWeek = 5;
    t.wHour = 21;
    t.wMinute = 5;
    return t;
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

data::Snapshot Playing() {
    data::Snapshot s;
    s.media.state = data::MediaState::Playing;
    s.media.title = L"Song";
    s.cover = Solid(64, 64, 0, 0, 255);
    s.picture = Solid(32, 48, 0, 255, 0);
    return s;
}

std::vector<std::string> Ids(const std::vector<alc::Capability> &list) {
    std::vector<std::string> out;
    for (const alc::Capability &c : list) out.push_back(c.id);
    return out;
}

std::vector<std::string> IdsOf(const std::wstring &markup) {
    const auto c = Compile(kMeta + markup);
    return c ? Ids(alc::CapabilitiesOf(*c)) : std::vector<std::string>{"(did not compile)"};
}

std::wstring Temp(const wchar_t *prefix) {
    wchar_t temp[MAX_PATH]{}, longer[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    GetLongPathNameW(temp, longer, MAX_PATH);
    const std::wstring dir = std::wstring(longer[0] ? longer : temp) + prefix + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

bool EndsWith(const std::wstring &s, const std::wstring &tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

void WriteText(const std::wstring &path, const std::string &text) {
    std::ofstream(path, std::ios::binary).write(text.data(), (std::streamsize)text.size());
}

}  // namespace

TEST(LivePictureReadsOnlyCanonicalPictures) {
    const data::Picture red = Solid(3, 2, 0, 0, 200, 220);
    std::vector<uint8_t> good = FileOf(red);
    data::Picture read;
    std::wstring why;
    CHECK(live::ReadPicture(good.data(), good.size(), &read, &why));
    CHECK(read.width == 3 && read.height == 2 && read.has() && read.id == red.id && *read.bgra == *red.bgra);
    // The largest side there is, and one pixel more.
    const data::Picture largest = Solid(data::kMaxPictureSide, 1, 1, 1, 1);
    std::vector<uint8_t> big = FileOf(largest);
    CHECK(live::ReadPicture(big.data(), big.size(), nullptr));
    const data::Picture over = Solid(data::kMaxPictureSide + 1, 1, 1, 1, 1);
    std::vector<uint8_t> oversized = FileOf(over);
    CHECK(!oversized.empty() && !live::ReadPicture(oversized.data(), oversized.size(), nullptr, &why));
    const data::Picture tall = Solid(1, data::kMaxPictureSide + 1, 1, 1, 1);
    std::vector<uint8_t> tallFile = FileOf(tall);
    CHECK(!live::ReadPicture(tallFile.data(), tallFile.size(), nullptr));
    // Cut short by a byte; a byte too many.
    CHECK(!live::ReadPicture(good.data(), good.size() - 1, nullptr));
    std::vector<uint8_t> longer = good;
    longer.push_back(0);
    CHECK(!live::ReadPicture(longer.data(), longer.size(), nullptr));
    // Headers that lie: the file's size, the pixels' size, rows bottom up, 24 bits, the width.
    std::vector<uint8_t> lie = good;
    Put32(&lie, 2, (uint32_t)good.size() + 4);
    CHECK(!live::ReadPicture(lie.data(), lie.size(), nullptr));
    lie = good;
    Put32(&lie, 34, 3 * 2 * 4 + 4);
    CHECK(!live::ReadPicture(lie.data(), lie.size(), nullptr));
    lie = good;
    Put32(&lie, 22, 2);
    CHECK(!live::ReadPicture(lie.data(), lie.size(), nullptr));
    lie = good;
    lie[28] = 24;
    CHECK(!live::ReadPicture(lie.data(), lie.size(), nullptr));
    lie = good;
    Put32(&lie, 18, 4);
    CHECK(!live::ReadPicture(lie.data(), lie.size(), nullptr));
    // A colour brighter than its alpha is not premultiplied.
    std::vector<uint8_t> straight = good;
    straight[bitmap::kHeaderBytes + 2] = 250;
    CHECK(!live::ReadPicture(straight.data(), straight.size(), nullptr, &why) && why.find(L"premultiplied") != std::wstring::npos);
    CHECK(!live::ReadPicture(nullptr, 0, nullptr));
    CHECK(!live::ReadPicture(good.data(), 10, nullptr));
}

TEST(LivePictureMessagesSayWhichPictureAndWhatItIs) {
    const data::Picture cover = Solid(5, 4, 10, 20, 30);
    const std::string message = live::PictureMessage(live::PictureKind::Cover, cover);
    CHECK(live::IsPictureMessage(message) && message.rfind("picture=media.cover\n", 0) == 0);
    live::PictureKind kind = live::PictureKind::User;
    std::string_view file;
    CHECK(live::ParsePictureMessage(message, &kind, &file) && kind == live::PictureKind::Cover);
    data::Picture back;
    CHECK(live::ReadPicture((const uint8_t *)file.data(), file.size(), &back) && back.id == cover.id);
    // None now.
    const std::string none = live::PictureMessage(live::PictureKind::User, data::Picture{});
    CHECK(none == "picture=user.picture\n");
    CHECK(live::ParsePictureMessage(none, &kind, &file) && kind == live::PictureKind::User && file.empty());
    // What the service turns away: another picture, a picture that is not one, a text message.
    std::wstring why;
    CHECK(!live::ParsePictureMessage("picture=desktop\n", &kind, &file, &why));
    CHECK(!live::ParsePictureMessage("picture=media.cover\nnot a bitmap", &kind, &file, &why));
    CHECK(!live::ParsePictureMessage("picture=media.cover", &kind, &file));
    CHECK(!live::IsPictureMessage("format=1\nMedia.state=none\n"));
    std::string huge = "picture=media.cover\n";
    huge.resize(live::kMaxPictureMessageBytes + 1, '\0');
    CHECK(!live::ParsePictureMessage(huge, &kind, &file, &why) && why == L"too long");
    // The largest picture fits in a message.
    const data::Picture largest = Solid(data::kMaxPictureSide, data::kMaxPictureSide, 1, 2, 3);
    const std::string most = live::PictureMessage(live::PictureKind::Cover, largest);
    CHECK(most.size() <= live::kMaxPictureMessageBytes && live::ParsePictureMessage(most, &kind, &file));
    CHECK(EndsWith(live::PicturePath(live::PictureKind::Cover, 3), L"\\live-cover-3.bmp"));
    CHECK(EndsWith(live::PicturePath(live::PictureKind::User, 12), L"\\live-picture-12.bmp"));
}

TEST(ServiceReadsAPictureWholeFromAPipeOfTextSizedBuffers) {
    // A pipe made as the service makes the agent's (overlay/src/livedata.cpp): message mode, read
    // overlapped, its buffers sized for text.
    const std::wstring name = L"\\\\.\\pipe\\AnimeLogon.Test." + RandomHex(8);
    HANDLE server = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                     PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
                                     (DWORD)live::kMaxActionBytes * 16, (DWORD)live::kMaxBytes, 0, nullptr);
    CHECK(server != INVALID_HANDLE_VALUE);
    if (server == INVALID_HANDLE_VALUE) return;
    const std::string text = "format=1\nMedia.state=none\n";
    const std::string picture = live::PictureMessage(live::PictureKind::Cover, Solid(data::kMaxPictureSide, data::kMaxPictureSide, 1, 2, 3));
    std::string over = "picture=media.cover\n";
    over.resize(live::kMaxPictureMessageBytes + 100, 'x');
    std::string longText = "format=1\n";
    longText.resize(live::kMaxBytes + 100, 'y');
    // The agent's side, writing each message whole, in turn, as it does.
    std::thread agent([&] {
        HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        DWORD mode = PIPE_READMODE_MESSAGE;
        if (h == INVALID_HANDLE_VALUE || !SetNamedPipeHandleState(h, &mode, nullptr, nullptr)) return;
        for (const std::string *m : std::initializer_list<const std::string *>{&text, &picture, &text, &over}) {
            DWORD wrote = 0;
            if (!WriteFile(h, m->data(), (DWORD)m->size(), &wrote, nullptr)) break;
        }
        CloseHandle(h);
    });
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    auto wait = [&] { return WaitForSingleObject(ov.hEvent, 10000) == WAIT_OBJECT_0; };
    BOOL connected = ConnectNamedPipe(server, &ov);
    DWORD e = connected ? ERROR_SUCCESS : GetLastError();
    DWORD ignored = 0;
    if (e == ERROR_IO_PENDING && wait() && GetOverlappedResult(server, &ov, &ignored, FALSE)) e = ERROR_SUCCESS;
    CHECK(e == ERROR_SUCCESS || e == ERROR_PIPE_CONNECTED);
    std::string got;
    CHECK(pipemessage::Read(server, ov, wait, &got) == pipemessage::Result::Message && got == text);
    CHECK(pipemessage::Read(server, ov, wait, &got) == pipemessage::Result::Message && got == picture);
    live::PictureKind kind;
    std::string_view file;
    CHECK(live::ParsePictureMessage(got, &kind, &file));
    CHECK(pipemessage::Read(server, ov, wait, &got) == pipemessage::Result::Message && got == text);
    // A picture longer than any may be is refused, the rest of it left unread.
    CHECK(pipemessage::Read(server, ov, wait, &got) == pipemessage::Result::TooLong);
    DisconnectNamedPipe(server);
    agent.join();
    // So is a text longer than a text may be. The pipe listens again before the agent's side starts:
    // once disconnected, it turns away whoever opens it (ERROR_PIPE_BUSY) until it does.
    ResetEvent(ov.hEvent);
    connected = ConnectNamedPipe(server, &ov);
    e = connected ? ERROR_SUCCESS : GetLastError();
    std::thread again([&] {
        HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        DWORD mode = PIPE_READMODE_MESSAGE, wrote = 0;
        if (h == INVALID_HANDLE_VALUE || !SetNamedPipeHandleState(h, &mode, nullptr, nullptr)) return;
        WriteFile(h, longText.data(), (DWORD)longText.size(), &wrote, nullptr);
        CloseHandle(h);
    });
    if (e == ERROR_IO_PENDING && wait() && GetOverlappedResult(server, &ov, &ignored, FALSE)) e = ERROR_SUCCESS;
    CHECK(e == ERROR_SUCCESS || e == ERROR_PIPE_CONNECTED);
    CHECK(pipemessage::Read(server, ov, wait, &got) == pipemessage::Result::TooLong);
    DisconnectNamedPipe(server);
    again.join();
    CloseHandle(ov.hEvent);
    CloseHandle(server);
}

TEST(SnapshotsTellPicturesApartByTheirId) {
    data::Snapshot a, b;
    CHECK(data::Differences(a, b) == 0);
    b.cover = Solid(2, 2, 1, 2, 3);
    CHECK(data::Differences(a, b) == data::kCoverPart);
    a.cover = Solid(2, 2, 1, 2, 3);
    CHECK(data::Differences(a, b) == 0);  // the same pixels: the same picture
    b.picture = Solid(2, 2, 9, 9, 9);
    CHECK(data::Differences(a, b) == data::kPicturePart);
    // The previews' pictures are drawn once and the same each time.
    const data::Snapshot s = data::Sample(0), t = data::Sample(1);
    CHECK(s.cover.has() && s.picture.has() && s.cover.id == t.cover.id && s.picture.id == t.picture.id && s.cover.id != s.picture.id);
    CHECK(s.cover.width <= data::kMaxPictureSide && s.picture.height <= data::kMaxPictureSide);
}

TEST(AlcReadsPicturesOnlyWhereTheMarkupNamesThem) {
    auto reads = [](const std::wstring &markup) { return alc::Instance(Compile(kMeta + markup), {}).reads(); };
    alc::Reads r = reads(L"<permissions><media allow=\"cover\" description=\"What plays\"/></permissions>" L"<div><p><img src={Media.cover}/></p></div>");
    CHECK(r.cover && r.media && !r.picture);
    r = reads(L"<permissions><user allow=\"picture\" description=\"Your picture\"/></permissions>" L"<div><p><img src={User.picture or 'assets/me.png'}/></p></div>");
    CHECK(r.picture && !r.cover && !r.media);
    r = reads(L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>" L"<div><span>{Media.title}</span></div>");
    CHECK(r.media && !r.cover && !r.picture);
    // Only where <permissions> says so.
    std::wstring error;
    CHECK(!Compile(kMeta + L"<div><span>{Media.title}</span></div>", &error) &&
          error.find(L"Media.title is not declared: add read to <media allow>") != std::wstring::npos);
    CHECK(!Compile(kMeta + L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>" L"<div><p><img src={Media.cover}/></p></div>", &error) &&
          error.find(L"Media.cover is not declared: add cover to <media allow>") != std::wstring::npos);
    CHECK(!Compile(kMeta + L"<div><p><img src={User.picture}/></p></div>", &error) &&
          error.find(L"User.picture is not declared: add picture to <user allow>") != std::wstring::npos);
    // Data pictures are values from data, never written out.
    CHECK(!Compile(kMeta + L"<div><img src=\"media.cover#0123456789abcdef\"/></div>", &error));
    CHECK(alc::IsDataPicture(L"media.cover#0123456789abcdef") && alc::IsDataPicture(L"user.picture#ffffffffffffffff"));
    CHECK(!alc::IsDataPicture(L"media.cover#0123") && !alc::IsDataPicture(L"store.x#0123456789abcdef") &&
          !alc::IsDataPicture(L"media.cover#0123456789ABCDEF") && !alc::IsDataPicture(L"assets/a.png"));
    CHECK(alc::DataPictureValue(L"media.cover", 0xABCull) == L"media.cover#0000000000000abc");
}

TEST(AlcImageTakesAPictureFromData) {
    const auto c = Compile(kMeta + L"<permissions><media allow=\"cover\" description=\"What plays\"/><user allow=\"picture\" description=\"Your picture\"/></permissions>"
                                   L"<div><p><img src={Media.cover} style=\"height: 2em; border-radius: 50%\"/>"
                                   L"<img src={User.picture} style=\"border-radius: 0.3em\"/>"
                                   L"<img src={Media.cover or 'assets/note.svg'}/>"
                                   L"<span>{Media.cover and 'yes' or 'no'}</span></p></div>");
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Instance instance(c, {});
    const data::Snapshot playing = Playing();
    // What each <img> shows, and the words.
    auto shown = [](const skin::Resolved &res, size_t i) {
        const std::vector<const skin::Box *> imgs = boxes::All(res, L"img");
        return i < imgs.size() && imgs[i]->item ? imgs[i]->item->value : L"(none)";
    };
    skin::Resolved r = instance.Render(At(&playing));
    const std::vector<const skin::Box *> imgs = boxes::All(r, L"img");
    CHECK(r.panels.size() == 1 && imgs.size() == 3);
    if (r.panels.size() != 1 || imgs.size() != 3) return;
    const std::wstring cover = alc::DataPictureValue(L"media.cover", playing.cover.id);
    const std::wstring picture = alc::DataPictureValue(L"user.picture", playing.picture.id);
    CHECK(shown(r, 0) == cover && imgs[0]->style.height.rem == 2.0f && imgs[0]->style.radius[0][0].pct == 50.0f);
    CHECK(shown(r, 1) == picture && imgs[1]->style.radius[0][0].rem == 0.3f);
    CHECK(shown(r, 2) == cover && boxes::Words(r) == L"yes");
    CHECK(r.pictures.size() == 2 && r.pictures.count(cover) && r.pictures.count(picture));
    CHECK(r.pictures.count(cover) && r.pictures.at(cover).width == 64);
    // Nothing plays: no cover, as with any data that has no value, and the fallback shows.
    data::Snapshot stopped = playing;
    stopped.media = data::Media{};
    r = instance.Render(At(&stopped));
    CHECK(shown(r, 0).empty() && shown(r, 2) == L"assets/note.svg");
    CHECK(boxes::Words(r) == L"no" && !r.pictures.count(cover));
    // The account picture is the person's own: none on the start-up screen.
    r = instance.Render(At(&playing, false));
    CHECK(shown(r, 1).empty() && !r.pictures.count(picture));
    // A new cover is a new value, so the renderer knows to draw it again.
    data::Snapshot next = playing;
    next.cover = Solid(64, 64, 255, 0, 0);
    CHECK(!(instance.Render(At(&next)) == instance.Render(At(&playing))));
    CHECK(instance.Render(At(&playing)) == instance.Render(At(&playing)));
}

TEST(SkinViewDrawsAPictureFromDataMaskedAsAnAssetIs) {
    const auto c = Compile(kMeta + L"<permissions><media allow=\"cover\" description=\"What plays\"/></permissions>" L"<div anchor=\"center\" size=\"20\"><p>"
                                   L"<img src={Media.cover} style=\"width: 4em; height: 4em; object-fit: cover; border-radius: 50%\"/>"
                                   L"</p></div>");
    CHECK(c != nullptr);
    if (!c) return;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    const data::Snapshot playing = Playing();
    Picture out;
    SkinPreview preview;
    std::vector<SkinView::Bound> bounds;
    CHECK(preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true, ClockStyle{},
                         kUs, Friday(), &out, &bounds, false, &playing));
    if (out.bgra.size() != (size_t)640 * 360 * 4) return;
    auto red = [&](int x, int y) {
        const uint8_t *p = out.bgra.data() + ((size_t)y * 640 + x) * 4;
        return p[2] > 200 && p[1] < 40 && p[0] < 40;
    };
    int reds = 0, minX = 640, maxX = 0, minY = 360, maxY = 0;
    for (int y = 0; y < 360; ++y)
        for (int x = 0; x < 640; ++x)
            if (red(x, y)) {
                ++reds;
                minX = std::min(minX, x), maxX = std::max(maxX, x), minY = std::min(minY, y), maxY = std::max(maxY, y);
            }
    CHECK(reds > 1000);
    if (reds > 1000) {
        // Cut to a circle: the middle is the cover, the corners of its box are not.
        CHECK(red((minX + maxX) / 2, (minY + maxY) / 2));
        CHECK(!red(minX + 2, minY + 2) && !red(maxX - 2, maxY - 2));
    }
    // With nothing playing there is nothing to draw.
    data::Snapshot stopped = playing;
    stopped.media = data::Media{};
    CHECK(preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true, ClockStyle{},
                         kUs, Friday(), &out, nullptr, false, &stopped));
    int left = 0;
    for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) left += out.bgra[i + 2] > 200;
    CHECK(left == 0);
}

TEST(CapabilitiesComeFromWhatAComponentDoes) {
    CHECK(IdsOf(L"<div><span>{Time.text} {Battery.percent} {System.cpu}</span></div>").empty());
    CHECK(IdsOf(L"<permissions><media allow=\"read\" description=\"What plays\"/></permissions>" L"<div><span>{Media.title}</span></div>") == std::vector<std::string>{"media"});
    CHECK((IdsOf(L"<permissions><media allow=\"read cover\" description=\"What plays\"/></permissions>" L"<div><p><img src={Media.cover}/></p></div>") ==
           std::vector<std::string>{"media", "cover"}));
    CHECK(IdsOf(L"<permissions><user allow=\"picture\" description=\"Your picture\"/></permissions>" L"<div><p><img src={User.picture}/></p></div>") == std::vector<std::string>{"picture"});
    CHECK((IdsOf(L"<permissions><media allow=\"toggle\" description=\"What plays\"/></permissions>" L"<div><button on:click={Media.toggle()}><span>p</span></button></div>") ==
           std::vector<std::string>{"media_control"}));
    CHECK(IdsOf(L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions>" L"<div><button on:click={System.stepVolume(0.05)}><span>+</span></button></div>") ==
          std::vector<std::string>{"volume"});
    CHECK(IdsOf(L"<permissions><system allow=\"volume\" description=\"The machine\"/></permissions>" L"<div><button on:longpress={System.toggleMute()} on:click={Screen.wake()}><span>m</span></button></div>") ==
          std::vector<std::string>{"volume"});
    CHECK(IdsOf(L"<permissions><system allow=\"brightness\" description=\"The machine\"/></permissions>" L"<div><p><input type=\"range\" bind:value={System.brightness}></p></div>") ==
          std::vector<std::string>{"brightness"});
    // What is not declared is not done: the component does not read.
    std::wstring undeclared;
    CHECK(!Compile(kMeta + L"<div><button on:click={Media.toggle()}><span>p</span></button></div>", &undeclared) &&
          undeclared.find(L"Media.toggle is not declared: add toggle to <media allow>") != std::wstring::npos);
    CHECK(IdsOf(L"<div><button on:click={Screen.wake()}><span>o</span></button><button on:click={Component.nextPage()}>"
                L"<span>n</span></button></div>")
              .empty());
    CHECK(IdsOf(L"<div><sound src=\"assets/a.wav\"/><span>x</span></div>") == std::vector<std::string>{"sounds"});
    CHECK(IdsOf(L"<div><button on:click={Screen.wake()} sound=\"assets/c.m4a\"><span>x</span></button></div>") ==
          std::vector<std::string>{"sounds"});
    // Data the person fills in on the Feed page, which every person on the computer shares.
    CHECK(IdsOf(L"<feed><list id=\"tasks\" label=\"Tasks\"><text id=\"title\" label=\"Task\"/></list></feed>"
                L"<div><span>{Feed.tasks}</span></div>") == std::vector<std::string>{"feed"});
    CHECK(IdsOf(L"<feed><note text=\"Only words.\"/></feed><div><span>x</span></div>").empty());
    const auto keyed = Compile(L"<meta format=\"2\" name=\"Test\" pages=\"2\"/>\n<permissions>"
                               L"<keys key=\"space\" action={Component.nextPage()} description=\"Shows the next page\"/>"
                               L"<keys key=\"f5\" action={Media.next()} description=\"Skips to the next track\"/>" 
                               L"<media allow=\"next\" description=\"Skips to the next track\"/></permissions><div><span>x</span></div>");
    CHECK(keyed != nullptr);
    if (keyed) {
        const std::vector<alc::Capability> list = alc::CapabilitiesOf(*keyed);
        CHECK((Ids(list) == std::vector<std::string>{"media_control", "keys"}));
        CHECK(!list.empty() && list.back().details == std::vector<std::wstring>({L"space\tShows the next page", L"f5\tSkips to the next track"}));
    }
    // Every line has its words: the name and what it means.
    const auto all = Compile(kMeta + L"<permissions><keys key=\"a\" action={Media.next()} description=\"a\"/>" L"<media allow=\"read cover next\" description=\"What plays\"/><user allow=\"picture\" description=\"Your picture\"/><system allow=\"volume brightness\" description=\"The machine\"/></permissions>"
                                     L"<div><p><img src={Media.cover}/>"
                                     L"<img src={User.picture}/><input type=\"range\" bind:value={System.volume}>"
                                     L"<input type=\"range\" bind:value={System.brightness}></p><sound src=\"assets/a.wav\"/></div>");
    CHECK(all && Ids(alc::CapabilitiesOf(*all)).size() == 8);
    if (all)
        for (const alc::Capability &cap : alc::CapabilitiesOf(*all)) {
            const std::string key = "capability." + cap.id;
            CHECK(i18n::Tr(key.c_str()) != FromUtf8(key));
            CHECK(i18n::Tr((key + ".detail").c_str()) != FromUtf8(key + ".detail"));
        }
}

TEST(StagedComponentsListWhatTheyCanDoOncePerComponent) {
    const std::wstring dir = Temp(L"staged-caps-");
    // A component's import, and a theme package's with two components, one of them listed.
    const std::wstring cover = L"<meta format=\"2\" name=\"Cover\"/>\n" L"<permissions><media allow=\"read cover\" description=\"What plays\"/></permissions>"
                               L"<div><p><img src={Media.cover}/></p></div>";
    WriteText(dir + L"\\component.alc", ToUtf8(cover));
    const std::wstring package = Temp(L"staged-theme-");
    CreateDirectoryW((package + L"\\components").c_str(), nullptr);
    for (const wchar_t *name : {L"one", L"two"}) CreateDirectoryW((package + L"\\components\\" + name).c_str(), nullptr);
    WriteText(package + L"\\components\\one\\component.alc", ToUtf8(cover));
    WriteText(package + L"\\components\\two\\component.alc", ToUtf8(L"<meta format=\"2\" name=\"Plain\"/>\n<div><span>{Time.text}</span></div>"));
    std::vector<app::ComponentCapabilities> list, none;
    CHECK(app::StagedCapabilities(dir, &list) && app::StagedCapabilities(package, &list));
    CHECK(list.size() == 1 && list[0].name == L"Cover" && Ids(list[0].capabilities) == std::vector<std::string>({"media", "cover"}));
    CHECK(app::StagedCapabilities(package + L"\\components\\two", &none) && none.empty());
    json::Writer w;
    app::WriteCapabilities(w, L"theme", 1, list);
    CHECK(w.text().find(L"\"type\":\"capabilities\"") != std::wstring::npos && w.text().find(L"\"id\":\"cover\"") != std::wstring::npos);
    secure::RemoveTree(dir);
    secure::RemoveTree(package);
}

// A component whose component.alc cannot be read, or is not there, is never passed over: nothing is said of what the
// others staged with it can do either, so that whoever asks refuses the import.
TEST(StagedComponentThatCannotBeReadIsNotPassedOver) {
    const std::string cover = ToUtf8(L"<meta format=\"2\" name=\"Cover\"/>\n<permissions><media allow=\"read cover\" description=\"What plays\"/></permissions>"
                                     L"<div><p><img src={Media.cover}/></p></div>");
    const std::wstring package = Temp(L"staged-unread-"), one = package + L"\\components\\one", two = package + L"\\components\\two";
    CreateDirectoryW((package + L"\\components").c_str(), nullptr);
    CreateDirectoryW(one.c_str(), nullptr);
    CreateDirectoryW(two.c_str(), nullptr);
    WriteText(one + L"\\component.alc", cover);
    std::vector<app::ComponentCapabilities> list;
    CHECK(!app::StagedCapabilities(package, &list) && list.empty());  // no component.alc
    WriteText(two + L"\\component.alc", "<meta format=\"2\" name=\"Two\"/>\n<div><span>{Media.nosuch}</span></div>");
    CHECK(!app::StagedCapabilities(package, &list) && list.empty());  // one that does not parse
    CHECK(!app::StagedCapabilities(two, &list) && list.empty());      // as a component's own import
    WriteText(two + L"\\component.alc", cover);
    {
        // One another program holds.
        const HANDLE held = CreateFileW((two + L"\\component.alc").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(held != INVALID_HANDLE_VALUE && !app::StagedCapabilities(package, &list) && list.empty());
        CloseHandle(held);
    }
    CHECK(app::StagedCapabilities(package, &list) && list.size() == 1);
    // A theme without components has nothing to say.
    list.clear();
    const std::wstring bare = Temp(L"staged-bare-");
    CHECK(app::StagedCapabilities(bare, &list) && list.empty());
    secure::RemoveTree(bare);
    secure::RemoveTree(package);
}

TEST(AgentDecodesPicturesAtMostTheLargestSide) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // A wide picture with a clear half, as a PNG would bring it.
    std::vector<uint8_t> px((size_t)1024 * 600 * 4);
    for (size_t i = 0; i < px.size(); i += 4) px[i] = 0, px[i + 1] = 128, px[i + 2] = 255, px[i + 3] = 255;
    std::vector<uint8_t> png;
    std::wstring why;
    CHECK(image::EncodePng(1024, 600, px.data(), px.size(), &png, &why));
    const data::Picture p = app::userpictures::Decode(png.data(), png.size(), &why);
    CHECK(p.has() && p.width == data::kMaxPictureSide && p.height == 300);
    if (p.has()) {
        // What the service takes, as the agent sends it.
        const std::string message = live::PictureMessage(live::PictureKind::Cover, p);
        live::PictureKind kind;
        std::string_view file;
        CHECK(live::ParsePictureMessage(message, &kind, &file, &why));
    }
    const uint8_t junk[] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(!app::userpictures::Decode(junk, sizeof junk, &why).has());
    CHECK(!app::userpictures::Decode(nullptr, 0, &why).has());
    // This machine's own account picture, read as the person running the tests, changing nothing:
    // where there is one it decodes to a picture the service takes.
    const app::userpictures::Stamp stamp = app::userpictures::AccountPicture();
    if (!stamp.path.empty()) {
        const data::Picture mine = app::userpictures::ReadAccountPicture(stamp, &why);
        CHECK(mine.has() && std::max(mine.width, mine.height) <= data::kMaxPictureSide);
        std::printf("  the account picture: %dx%d from %ls\n", mine.width, mine.height,
                    stamp.path.substr(stamp.path.find_last_of(L'\\') + 1).c_str());
    } else {
        std::printf("  no account picture on this machine\n");
    }
    if (SUCCEEDED(co)) CoUninitialize();
}
