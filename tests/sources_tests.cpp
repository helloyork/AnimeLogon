// What format 2 components fetch (<fetch>) and what it rests on: the decoders scripts get (xml, rss,
// ics), hostile text included; <fetch> as component.alc declares it, its addresses and keys;
// AnimeLogon's program for them in a backend, fetching on a schedule and keeping the last values on
// failure; and pictures, from a binary fetch's bytes through the backend's decoder to the service's
// files and the markup, also in the real sandbox.
#include "boxes.h"
#include "check.h"

#include <windows.h>

#include <memory>
#include <string>
#include <vector>

#include "lauxlib.h"
#include "lua.h"

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/backendhost.h"
#include "animelogon/bitmap.h"
#include "animelogon/backendruntime.h"
#include "animelogon/backendwire.h"
#include "animelogon/componentdata.h"
#include "animelogon/components.h"
#include "animelogon/image.h"
#include "animelogon/luaenv.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"

using namespace animelogon;
using backend::Kind;
using backend::Message;

namespace {

// Runs `code` in a fresh state: "" when it ran, otherwise the error; `result` gets what it returned.
std::string Lua(const std::string &code, std::string *result = nullptr, size_t memory = 128ull * 1024 * 1024) {
    luaenv::State state(memory);
    std::string error;
    if (!state.Load(code, "test", 1, &error)) return "compile: " + error;
    state.Arm(200'000'000);
    lua_State *L = state.L();
    const int status = lua_pcall(L, 0, 1, 0);
    state.Disarm();
    if (status != LUA_OK) return lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "?";
    if (result) {
        size_t n = 0;
        const char *s = luaL_tolstring(L, -1, &n);
        result->assign(s, n);
    }
    return "";
}

// What `code` returns, as text, or "error: ...".
std::string Says(const std::string &code) {
    std::string out;
    const std::string error = Lua(code, &out);
    return error.empty() ? out : "error: " + error;
}

// Whether `code` returns `want`; what it returned instead is printed.
bool Gives(const std::string &code, const std::string &want) {
    const std::string got = Says(code);
    if (got != want) std::printf("  got: %s\n", got.c_str());
    return got == want;
}

// A Lua string literal of any bytes.
std::string Quoted(const std::string &bytes) {
    std::string out = "\"";
    for (unsigned char c : bytes) out += "\\" + std::to_string((int)c);
    return out + "\"";
}

expr::Value Num(double n) { return expr::Value::Number(n); }
expr::Value Str(const std::wstring &s) { return expr::Value::String(s); }
expr::Value Record(std::initializer_list<std::pair<const wchar_t *, expr::Value>> fields) {
    auto t = std::make_shared<expr::Table>();
    for (const auto &[k, v] : fields) t->fields[k] = v;
    return expr::Value::Of(std::move(t));
}

std::shared_ptr<alc::Component> Parse(const std::wstring &body, std::wstring *error = nullptr) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(L"<meta format=\"2\" name=\"t\" author=\"t\"/>\n" + body), c.get(), &why)) {
        if (error) *error = why;
        return nullptr;
    }
    return c;
}

std::string Png(int w, int h) {
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t *p = &bgra[((size_t)y * w + x) * 4];
            p[0] = (uint8_t)(x * 255 / w), p[1] = (uint8_t)(y * 255 / h), p[2] = 128, p[3] = 255;
        }
    std::vector<uint8_t> png;
    std::wstring why;
    image::EncodePng(w, h, bgra.data(), bgra.size(), &png, &why);
    return std::string(png.begin(), png.end());
}

// A runtime driven by hand, on a lock screen with the network: what it sends, and its clock.
struct Bench {
    std::vector<Message> sent;
    double now = 100.0;
    backend::Runtime runtime{[this](const Message &m) { sent.push_back(m); }, [this] { return now; }};

    backend::SecretValues secrets;  // what Start gives the backend

    bool Start(const std::wstring &alc, std::vector<backend::Instance> instances, expr::Value store = {}, bool locked = true) {
        alc::Component c;
        std::wstring why;
        const std::string bytes = ToUtf8(L"<meta format=\"2\" name=\"t\" author=\"t\"/>\n" + alc);
        if (!alc::Parse(bytes, &c, &why)) {
            std::printf("  %ls\n", why.c_str());
            return false;
        }
        for (backend::Instance &i : instances) i.settings = backend::SettingsOf(c, i.values);
        Message m;
        m.kind = Kind::Start;
        m.component = L"c1";
        if (c.backend) {
            m.source = ToUtf8(c.backend->source);
            m.line = c.backend->line;
        }
        if (!c.sources.empty()) m.bytes = bytes;
        m.store = store;
        m.secrets = secrets;
        m.instances = std::move(instances);
        m.instructions = 20'000'000;
        m.memory = 64ull * 1024 * 1024;
        m.locked = locked;
        m.network = true;
        return runtime.Start(m);
    }
    std::vector<Message> Of(Kind kind) const {
        std::vector<Message> out;
        for (const Message &m : sent)
            if (m.kind == kind) out.push_back(m);
        return out;
    }
    // The next request it has not been answered, or null.
    const Message *Asked(size_t *from) {
        for (; *from < sent.size(); ++*from)
            if (sent[*from].kind == Kind::Fetch) return &sent[(*from)++];
        return nullptr;
    }
    void Answer(uint64_t id, std::vector<expr::Value> values, std::string bytes = {}) {
        Message m;
        m.kind = Kind::Fetched;
        m.id = id;
        m.values = std::move(values);
        m.bytes = std::move(bytes);
        runtime.Take(m);
        runtime.Advance();
    }
    const expr::Value &Store() const { return runtime.Snapshot(backend::Block::Store); }
};

expr::Value Ok(const std::wstring &body) {
    return Record({{L"ok", expr::Value::Boolean(true)}, {L"status", Num(200)}, {L"body", Str(body)}, {L"url", Str(L"x")}});
}

std::wstring Box(const wchar_t *name) {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring box = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!box.empty() && box.back() == L'\\') box.pop_back();
    return box + L"\\animelogon-" + name + L"-" + std::to_wstring(GetCurrentProcessId());
}

ULONGLONG Since(ULONGLONG start) { return GetTickCount64() - start; }

}  // namespace

// --- xml.decode --------------------------------------------------------------------------------

TEST(XmlDecodeReadsADocumentIntoElements) {
    CHECK(Gives(R"(local r = xml.decode([==[<?xml version="1.0"?>
<!-- a comment --><feed a="1" b='x &amp; y'>
  <t>Tom &lt;&#65;&#x42;&gt;</t><e/><c><![CDATA[<raw> & </raw>]]></c><?pi x?>
</feed>]==])
return r.name .. "|" .. r.attr.a .. "|" .. r.attr.b .. "|" .. #r.children .. "|" .. r.children[1].text .. "|" ..
       r.children[2].name .. "|" .. r.children[3].text .. "|[" .. r.text .. "]")",
                "feed|1|x & y|3|Tom <AB>|e|<raw> & </raw>|[]"));
    // Latin-1 that says so is read as such; attribute line ends are spaces.
    CHECK(Gives("local a = xml.decode('<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><a x=\"1\\n2\">caf\\233</a>') return a.text .. a.attr.x",
                "caf\xC3\xA9" "1 2"));
    CHECK(Gives("return xml.decode('<?xml version=\"1.0\" encoding=\"windows-1252\"?><a>\\147q\\148</a>').text", "\xE2\x80\x9Cq\xE2\x80\x9D"));
    CHECK(Gives("return #xml.decode(string.rep('<a>', 64) .. string.rep('</a>', 64)).children", "1"));
}

TEST(XmlDecodeRefusesWhatIsNotWellFormed) {
    auto refused = [](const std::string &text, const char *words) {
        std::string out;
        const std::string error = Lua("local v, why = xml.decode(" + Quoted(text) + ") return v == nil and why or 'read'", &out);
        if (!error.empty() || out.find(words) == std::string::npos) {
            std::printf("  %s -> %s%s\n", text.substr(0, 40).c_str(), out.c_str(), error.c_str());
            return false;
        }
        return true;
    };
    CHECK(refused("<!DOCTYPE x [<!ENTITY a 'b'>]><x>&a;</x>", "DTD"));
    CHECK(refused("<a>&foo;</a>", "not one XML has"));
    CHECK(refused("<a><b></a>", "closes nothing"));
    CHECK(refused("<a/><b/>", "second root"));
    CHECK(refused("<a x=\"1\" x=\"2\"/>", "twice"));
    CHECK(refused("<a x=1/>", "not quoted"));
    CHECK(refused("<a>\x01</a>", "control"));
    CHECK(refused("<a>&#0;</a>", "does not have"));
    CHECK(refused("\xFF\xFE<\0a\0", "UTF-16"));
    CHECK(refused("<a>\xC3</a>", "not UTF-8"));
    CHECK(refused("<?xml version=\"1.0\" encoding=\"Shift_JIS\"?><a/>", "shift_jis"));
    CHECK(refused("<a>", "not closed"));
    CHECK(refused("text", "outside the root"));
    CHECK(refused("<a><!-- open", "comment is not closed"));
    std::string deep;
    for (int i = 0; i < 65; ++i) deep += "<a>";
    CHECK(refused(deep, "too deep"));
    std::string many = "<r>";
    for (int i = 0; i < 100001; ++i) many += "<b/>";
    CHECK(refused(many + "</r>", "100000"));
}

TEST(XmlDecodeTakesLinearTimeOnLargeAndHostileText) {
    std::string big = "<r>";
    for (int i = 0; i < 50000; ++i) big += "<i k=\"v\">t&amp;u</i>";
    big += "</r>";
    ULONGLONG start = GetTickCount64();
    CHECK(Says("return #xml.decode(" + Quoted(big) + ").children") == "50000");
    CHECK(Since(start) < 5000);
    // Long runs that a careless reader would walk again and again.
    start = GetTickCount64();
    std::string spaces = "<a" + std::string(2'000'000, ' ') + "/>";
    std::string amps = "<a>";
    for (int i = 0; i < 300000; ++i) amps += "&amp;";
    amps += "</a>";
    std::string comment = "<a><!--" + std::string(2'000'000, '-') + "</a>";
    for (const std::string &text : {spaces, amps, comment}) {
        luaenv::State state(256ull * 1024 * 1024);
        lua_State *L = state.L();
        lua_getglobal(L, "xml");
        lua_getfield(L, -1, "decode");
        lua_pushlstring(L, text.data(), text.size());
        CHECK(lua_pcall(L, 1, 2, 0) == LUA_OK);
    }
    CHECK(Since(start) < 5000);
    // Over the limit: refused before reading.
    CHECK(Says("local v, why = xml.decode(string.rep('a', 8 * 1024 * 1024 + 1)) return why") == "the text is too long");
}

// --- rss.decode --------------------------------------------------------------------------------

TEST(RssDecodeReadsRssAndAtomFeeds) {
    const std::string rss = R"(<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0" xmlns:media="http://search.yahoo.com/mrss/"><channel>
<title>News &amp; more</title><link>https://example.com/</link><description>Daily</description>
<item><title>First</title><link>https://example.com/1</link><pubDate>Sun, 29 Nov 2026 10:00:00 +0100</pubDate>
<description><![CDATA[<p>Hello <b>world</b>&nbsp;&amp; friends</p>]]></description>
<enclosure url="https://example.com/1.jpg" type="image/jpeg" length="1"/></item>
<item><title>Second</title><guid>https://example.com/2</guid><media:thumbnail url="https://example.com/2.png"/></item>
<item><title>Third</title></item>
</channel></rss>)";
    CHECK(Says("local f = rss.decode(" + Quoted(rss) + ", {max = 2}) local a, b = f.items[1], f.items[2]\n"
               "return f.title .. '|' .. f.link .. '|' .. #f.items .. '|' .. a.date .. '|' .. a.summary .. '|' .. a.image .. '|' .. "
               "b.link .. '|' .. b.image .. '|' .. tostring(b.date)") ==
          "News & more|https://example.com/|2|1795942800|Hello world & friends|https://example.com/1.jpg|https://example.com/2|"
          "https://example.com/2.png|nil");
    const std::string atom = R"(<feed xmlns="http://www.w3.org/2005/Atom"><title type="html">Blog &lt;b&gt;x&lt;/b&gt;</title>
<link href="https://b.example/feed" rel="self"/><link href="https://b.example/"/><updated>2026-11-28T10:30:00Z</updated>
<entry><title>Post</title><link href="https://b.example/p"/><id>tag:1</id><published>2026-11-28T12:30:00+02:00</published>
<summary>Short</summary></entry></feed>)";
    CHECK(Says("local f = rss.decode(" + Quoted(atom) + ") local e = f.items[1]\n"
               "return f.title .. '|' .. f.link .. '|' .. f.updated .. '|' .. e.title .. '|' .. e.link .. '|' .. e.id .. '|' .. e.date .. '|' .. e.summary") ==
          "Blog x|https://b.example/|1795861800|Post|https://b.example/p|tag:1|1795861800|Short");
    const std::string rdf = R"(<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns="http://purl.org/rss/1.0/">
<channel><title>Old</title></channel><item><title>One</title><link>https://o.example/1</link></item></rdf:RDF>)";
    CHECK(Says("local f = rss.decode(" + Quoted(rdf) + ") return f.title .. '|' .. f.items[1].link") == "Old|https://o.example/1");
    CHECK(Says("local f, why = rss.decode('<html/>') return why").find("not an RSS or Atom feed") != std::string::npos);
    CHECK(Says("local f, why = rss.decode('<rss><channel>') return why").find("not closed") != std::string::npos);
}

// --- ics.decode --------------------------------------------------------------------------------

namespace {

const char *const kCalendar = R"(BEGIN:VCALENDAR
VERSION:2.0
X-WR-CALNAME:Home
BEGIN:VTIMEZONE
TZID:Europe/Berlin
BEGIN:DAYLIGHT
TZOFFSETFROM:+0100
TZOFFSETTO:+0200
DTSTART:19700329T020000
RRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=-1SU
END:DAYLIGHT
BEGIN:STANDARD
TZOFFSETFROM:+0200
TZOFFSETTO:+0100
DTSTART:19701025T030000
RRULE:FREQ=YEARLY;BYMONTH=10;BYDAY=-1SU
END:STANDARD
END:VTIMEZONE
BEGIN:VEVENT
UID:summer
SUMMARY:Summer\, in Berlin
DTSTART;TZID=Europe/Berlin:20260715T090000
DTEND;TZID=Europe/Berlin:20260715T100000
END:VEVENT
BEGIN:VEVENT
UID:winter
SUMMARY:Winter
DTSTART;TZID=Europe/Berlin:20260115T090000
DURATION:PT30M
END:VEVENT
BEGIN:VEVENT
UID:weekly
SUMMARY:Weekly
DTSTART:20261201T100000Z
DTEND:20261201T110000Z
RRULE:FREQ=WEEKLY;BYDAY=TU,TH;COUNT=4
EXDATE:20261203T100000Z
BEGIN:VALARM
TRIGGER:-PT15M
END:VALARM
END:VEVENT
BEGIN:VEVENT
UID:weekly
RECURRENCE-ID:20261208T100000Z
SUMMARY:Moved
DTSTART:20261205T110000Z
DTEND:20261205T120000Z
END:VEVENT
BEGIN:VEVENT
UID:allday
SUMMARY:Away
LOCATION:Somewhere
DTSTART;VALUE=DATE:20261202
DTEND;VALUE=DATE:20261204
END:VEVENT
BEGIN:VEVENT
UID:monthly
SUMMARY:Rent
DTSTART:20260131T120000Z
RRULE:FREQ=MONTHLY;BYMONTHDAY=-1
END:VEVENT
BEGIN:VEVENT
UID:gone
SUMMARY:Gone
STATUS:CANCELLED
DTSTART:20261201T080000Z
END:VEVENT
BEGIN:VEVENT
UID:other
SUMMARY:Every other 
 day
DTSTART:19900101T080000Z
RRULE:FREQ=DAILY;INTERVAL=2
END:VEVENT
END:VCALENDAR
)";

}  // namespace

TEST(IcsDecodeReadsEventsInTheirTimeZones) {
    // Without a window: each event once, as written; times in UTC, Berlin's summer and winter apart.
    CHECK(Says(std::string("local c = ics.decode(") + Quoted(kCalendar) + ") local by = {}\n"
               "for _, e in ipairs(c.events) do by[e.uid .. (e.summary == 'Moved' and '*' or '')] = e end\n"
               "return c.name .. '|' .. #c.events .. '|' .. by.summer.start .. '|' .. (by.summer.finish - by.summer.start) .. '|' .. "
               "by.summer.summary .. '|' .. by.winter.start .. '|' .. (by.winter.finish - by.winter.start) .. '|' .. tostring(by.weekly.recurring) .. "
               "'|' .. tostring(by.summer.recurring) .. '|' .. tostring(by.gone)") ==
          "Home|7|1784098800|3600|Summer, in Berlin|1768464000|1800|true|false|nil");
}

TEST(IcsDecodeExpandsRecurringEventsInsideTheWindow) {
    // Monday 30 November to Monday 7 December 2026, UTC.
    std::string out;
    CHECK(Lua(std::string("local c = ics.decode(") + Quoted(kCalendar) + ", {from = 1795996800, to = 1796601600})\n"
                  "local list = {}\n"
                  "for _, e in ipairs(c.events) do\n"
                  "  if e.allDay then\n"
                  "    local a, b = os.date('*t', e.start), os.date('*t', e.finish)\n"
                  "    list[#list + 1] = e.summary .. '@' .. a.day .. '-' .. b.day .. ':' .. a.hour\n"
                  "  else list[#list + 1] = e.summary .. '@' .. e.start end\n"
                  "end\n"
                  "return table.concat(list, ',')",
              &out)
              .empty());
    // In order of start; the all-day event sits at this computer's midnight, so its place varies.
    CHECK(out.find("Rent@1796040000") != std::string::npos);
    CHECK(out.find("Weekly@1796119200") != std::string::npos);
    CHECK(out.find("Moved@1796468400") != std::string::npos);
    CHECK(out.find("Weekly@1796292000") == std::string::npos);  // 3 December, taken out
    CHECK(out.find("Weekly@1796637600") == std::string::npos);  // 8 December, moved
    CHECK(out.find("Away@2-4:0") != std::string::npos);
    CHECK(out.find("Gone") == std::string::npos);
    size_t others = 0;
    for (size_t at = 0; (at = out.find("Every other day@", at)) != std::string::npos; ++at) ++others;
    CHECK(others == 4);  // 30 November, 2, 4 and 6 December
    CHECK(out.find("Every other day@1796025600") != std::string::npos);
    // At most `max`, the earliest.
    CHECK(Says(std::string("local c = ics.decode(") + Quoted(kCalendar) + ", {from = 1795996800, to = 1796601600, max = 2})\n"
               "return #c.events .. ':' .. c.events[1].start") == "2:1796025600");
    // The window is checked.
    CHECK(Says("local ok = pcall(ics.decode, 'x', {from = 10, to = 5}) return ok") == "false");
    CHECK(Says("local ok = pcall(ics.decode, 'x', {from = 0, to = 400 * 86400}) return ok") == "false");
}

TEST(IcsDecodeRefusesBrokenCalendarsAndBoundsItsWork) {
    auto why = [](const std::string &text, const std::string &options = "nil") {
        std::string out;
        const std::string error = Lua("local c, why = ics.decode(" + Quoted(text) + ", " + options + ") return c == nil and why or 'read'", &out);
        return error.empty() ? out : "error: " + error;
    };
    CHECK(why("BEGIN:VEVENT\nEND:VEVENT\n").find("BEGIN:VCALENDAR") != std::string::npos);
    CHECK(why("BEGIN:VCALENDAR\nBEGIN:VEVENT\nEND:VCALENDAR\n").find("ends nothing") != std::string::npos);
    CHECK(why("BEGIN:VCALENDAR\nnot a line\nEND:VCALENDAR\n").find("':' missing") != std::string::npos);
    CHECK(why("BEGIN:VCALENDAR\n;x=1:y\nEND:VCALENDAR\n").find("not a property") != std::string::npos);
    CHECK(why("BEGIN:VCALENDAR\nBEGIN:VEVENT\nDTSTART:2026130\nEND:VEVENT\nEND:VCALENDAR\n").find("not a date") != std::string::npos);
    CHECK(why("BEGIN:VCALENDAR\nBEGIN:VEVENT\nDTSTART:20261201T100000Z\nRRULE:FREQ=FORTNIGHTLY\nEND:VEVENT\nEND:VCALENDAR\n").find("RRULE") !=
          std::string::npos);
    CHECK(why("BEGIN:VCALENDAR\n").find("not ended") != std::string::npos);
    CHECK(why("BEGIN:VCALENDAR\n\xC3\nEND:VCALENDAR\n").find("UTF-8") != std::string::npos);
    // A rule with parts not expanded gives its first occurrence alone.
    CHECK(Says("local c = ics.decode('BEGIN:VCALENDAR\\nBEGIN:VEVENT\\nSUMMARY:x\\nDTSTART:20261201T100000Z\\n"
               "RRULE:FREQ=MONTHLY;BYDAY=MO,TU,WE,TH,FR;BYSETPOS=-1\\nEND:VEVENT\\nEND:VCALENDAR\\n', {from = 1795996800, to = 1796601600})"
               " return #c.events .. ':' .. tostring(c.events[1].recurring)") == "1:false");
    // Thousands of events counted from 1900 to now: refused once the work runs past its bound, quickly.
    std::string many = "BEGIN:VCALENDAR\n";
    for (int i = 0; i < 2000; ++i) many += "BEGIN:VEVENT\nDTSTART:19000101T080000Z\nRRULE:FREQ=DAILY;COUNT=100000\nEND:VEVENT\n";
    many += "END:VCALENDAR\n";
    const ULONGLONG start = GetTickCount64();
    CHECK(why(many, "{from = 1795996800, to = 1796601600}").find("too long") != std::string::npos);
    CHECK(Since(start) < 5000);
    std::string tooMany = "BEGIN:VCALENDAR\n";
    for (int i = 0; i < 20001; ++i) tooMany += "BEGIN:VEVENT\nEND:VEVENT\n";
    CHECK(why(tooMany + "END:VCALENDAR\n").find("20000") != std::string::npos);
}

// --- <fetch> -----------------------------------------------------------------------------------

namespace {

const wchar_t *const kWeather = LR"(<settings><place id="where" label="Place" default="31.23,121.47"/></settings>
<feed><text id="city" label="City"/><secret id="key" label="Key"/></feed>
<permissions><http url="https://api.example.com/v1/*" description="Weather"/></permissions>
<var>
  <fetch id="wx" type="json" every="30m" url="https://api.example.com/v1/{Settings.where.lat}/{Settings.where.lon}?q={Feed.city}">
    <header name="Authorization" value="Bearer {Secret.key}"/>
  </fetch>
  <fetch id="news" type="rss" url="https://api.example.com/v1/feed.xml" every="1h" max="1"/>
</var>
<div><p><span>{wx and wx.current.temp}</span> <span>{Fetch.wx.error}</span></p></div>
)";

}  // namespace

TEST(FetchesAreReadAndCheckedAgainstTheRestOfTheFile) {
    std::wstring why;
    const auto c = Parse(kWeather, &why);
    CHECK(c && c->sources.size() == 2);
    if (!c || c->sources.size() != 2) {
        std::printf("  %ls\n", why.c_str());
        return;
    }
    const alc::Source &wx = c->sources[0];
    CHECK(wx.kind == alc::SourceKind::Json && wx.every == 1800 && wx.headers.size() == 1);
    CHECK(c->sources[1].kind == alc::SourceKind::Rss && c->sources[1].items == 1);
    CHECK(alc::UsesSettings(wx) && !alc::UsesSettings(c->sources[1]));
    CHECK(alc::HasBackend(*c) && !c->backend);
    CHECK(alc::FindSource(*c, L"news") == &c->sources[1] && !alc::FindSource(*c, L"Store"));
    // Written in <var>, each is a variable the markup reads by its id, with Fetch, and with no
    // frontend script to hold them; none has a handler, and <var> holds no entries of its own.
    CHECK(wx.variable && c->sources[1].variable && wx.handler.empty() && c->vars.empty() && !c->frontend);
    CHECK(c->variables.empty() && alc::ReadsOf(*c).store);
    auto refused = [](const std::wstring &body, const wchar_t *words) {
        std::wstring why;
        if (Parse(body, &why)) return false;
        if (why.find(words) == std::wstring::npos) std::printf("  %ls\n", why.c_str());
        return why.find(words) != std::wstring::npos;
    };
    const std::wstring list = L"<permissions><http url=\"https://api.example.com/v1/*\" description=\"x\"/></permissions>\n";
    const std::wstring panel = L"<div><span>a</span></div>\n";
    auto one = [&](const std::wstring &attributes, const std::wstring &inside = L"") {
        return list + L"<fetch " + attributes + (inside.empty() ? L"/>" : L">" + inside + L"</fetch>") + panel;
    };
    CHECK(refused(one(L"id=\"n\" type=\"rss\" url=\"https://other.example.com/x\""), L"is not an address the component declares"));
    CHECK(refused(one(L"id=\"n\" type=\"rss\" url=\"https://api.example.com/v1/{Settings.city}\""), L"names no setting"));
    CHECK(refused(L"<settings><text id=\"h\" label=\"h\"/></settings>" + one(L"id=\"n\" type=\"rss\" url=\"https://{Settings.h}.example.com/v1/x\""),
                  L"host written out"));
    CHECK(refused(one(L"id=\"n\" type=\"rss\" url=\"https://api.example.com/v1/x\" every=\"1m\""), L"from 5m to 7d"));
    CHECK(refused(one(L"id=\"n\" url=\"https://api.example.com/v1/x\""), L"a <fetch> says what it fetches: type=\"json\""));
    CHECK(refused(one(L"id=\"n\" type=\"csv\" url=\"https://api.example.com/v1/x\""), L"a <fetch> says what it fetches"));
    CHECK(refused(one(L"id=\"n\" type=\"json\" url=\"https://api.example.com/v1/x\" max=\"3\""), L"<fetch> has no attribute max"));
    CHECK(refused(one(L"id=\"n\" type=\"text\" url=\"https://api.example.com/v1/x\" max=\"70000\""), L"max is a whole number from 1 to 65536"));
    CHECK(refused(one(L"id=\"n\" type=\"image\" url=\"https://api.example.com/v1/x\" size=\"4096\""), L"size is a whole number from 16 to 1024"));
    CHECK(refused(one(L"id=\"Wx\" type=\"json\" url=\"https://api.example.com/v1/x\""), L"a <fetch> needs an id"));
    CHECK(refused(one(L"id=\"json\" type=\"json\" url=\"https://api.example.com/v1/x\""), L"not a reserved name"));
    CHECK(refused(one(L"id=\"end\" type=\"json\" url=\"https://api.example.com/v1/x\""), L"a <fetch> needs an id"));
    CHECK(refused(one(L"id=\"n\" type=\"json\" url={x}"), L"<fetch url> is written out, not computed"));
    CHECK(refused(one(L"id=\"n\" type=\"json\" url=\"https://api.example.com/v1/x\"", L"<number id=\"a\" json=\"a\"/>"), L"<fetch> holds <header>s alone"));
    CHECK(refused(list + L"<fetch id=\"n\" type=\"rss\" url=\"https://api.example.com/v1/x\"/><fetch id=\"n\" type=\"rss\" url=\"https://api.example.com/v1/y\"/>" +
                      panel,
                  L"two <fetch>es are called n"));
    CHECK(refused(L"<feed><text id=\"n\" label=\"n\"/></feed>" + one(L"id=\"n\" type=\"rss\" url=\"https://api.example.com/v1/x\""),
                  L"the Feed has a module n too"));
    CHECK(refused(L"<store><text id=\"n\"/></store>" + one(L"id=\"n\" type=\"rss\" url=\"https://api.example.com/v1/x\""), L"<store> has a key n too"));
    CHECK(refused(L"<var><number id=\"n\"/></var><script lang=\"lua\">\n</script>" + one(L"id=\"n\" type=\"rss\" url=\"https://api.example.com/v1/x\""),
                  L"<var> has a variable n too"));
    CHECK(refused(one(L"id=\"n\" type=\"json\" url=\"https://api.example.com/v1/x\"", L"<header name=\"Host\" value=\"x\"/>"), L"AnimeLogon's to send"));
    CHECK(refused(L"<feed><host id=\"ha\" label=\"HA\"/></feed>" + one(L"id=\"n\" type=\"rss\" url=\"{Feed.ha}/x\""),
                  L"which <permissions> does not declare: <http host={Feed.ha}"));
    CHECK(refused(list + L"<sources><rss id=\"n\" url=\"https://api.example.com/v1/x\"/></sources>" + panel, L"what a component fetches is written <fetch"));
    CHECK(refused(list + L"<div><span>{Fetch.nothing.error}</span></div>", L"there is no <fetch id=\"nothing\">"));
    // What a fetch brings goes to its handler, its variable or the backend script; one nothing reads
    // is refused, and an id outside <var> is no name.
    const std::wstring fetch = L"<fetch id=\"n\" type=\"json\" url=\"https://api.example.com/v1/x\"";
    const std::wstring frontend = L"<script lang=\"lua\">\nfunction got(v) end\n</script>\n";
    CHECK(refused(one(L"id=\"n\" type=\"json\" url=\"https://api.example.com/v1/x\""), L"<fetch id=\"n\">: nothing reads what it fetches"));
    CHECK(refused(one(L"id=\"n\" type=\"json\" url=\"https://api.example.com/v1/x\" handler={got}"),
                  L"its handler got is a function of the frontend script: the component needs <script lang=\"lua\">"));
    CHECK(refused(frontend + one(L"id=\"n\" type=\"json\" url=\"https://api.example.com/v1/x\" handler=\"got\""), L"a <fetch>'s handler is a function"));
    CHECK(refused(frontend + one(L"id=\"n\" type=\"json\" url=\"https://api.example.com/v1/x\" handler={got(1)}"), L"a <fetch>'s handler is a function"));
    CHECK(refused(frontend + one(L"id=\"n\" type=\"json\" url=\"https://api.example.com/v1/x\" handler={Store}"), L"a <fetch>'s handler is a function"));
    CHECK(refused(frontend + list + fetch + L" handler={got}/><div><span>{n}</span></div>", L"n is a <fetch>'s id, which is not read as a name"));
    CHECK(refused(frontend + list + L"<var>" + fetch + L"/></var><div><input type=\"range\" bind:value={n}/></div>",
                  L"a <slider> cannot set n, which its <fetch> fills"));
    CHECK(refused(list + L"<var>" + fetch + L"/>" + fetch + L"/></var>" + panel, L"two <fetch>es are called n"));
    CHECK(refused(list + L"<var>" + fetch + L"/><number id=\"n\"/></var>" + frontend + panel, L"<var> has a variable n too"));
    const auto handled = Parse(frontend + list + fetch + L" handler={got}/>" + panel);
    CHECK(handled && handled->sources[0].handler == L"got" && !handled->sources[0].variable);
    const auto both = Parse(frontend + list + L"<var>" + fetch + L" handler={got}/></var><div><span>{n}</span></div>");
    CHECK(both && both->sources[0].handler == L"got" && both->sources[0].variable && both->vars.empty() && both->variables.empty());
    CHECK(Parse(L"<script lang=\"lua\" context=\"service\">\n</script>\n" + list + fetch + L"/>" + panel));
    // A Feed address with its entry, and a private link that is a secret alone, are taken.
    CHECK(Parse(L"<feed><host id=\"ha\" label=\"HA\"/></feed><permissions><http host={Feed.ha} description=\"HA\"/></permissions>"
                L"<var><fetch id=\"n\" type=\"json\" url=\"{Feed.ha}/api/states\"/></var>" + panel));
    const auto ics = Parse(L"<feed><secret id=\"ics\" label=\"Link\"/></feed>"
                           L"<permissions><http url=\"https://calendar.example.com/*\" description=\"c\"/></permissions>"
                           L"<var><fetch id=\"cal\" type=\"ics\" url=\"{Secret.ics}\" days=\"14\"/></var>" + panel);
    CHECK(ics != nullptr);
    if (!ics) return;
    // A secret that is the whole address goes in as the person wrote it, not encoded.
    std::wstring url, said;
    std::vector<std::pair<std::wstring, std::wstring>> headers;
    CHECK(alc::ExpandSource(ics->sources[0], expr::Value(), Record({}), {{L"ics", L"https://calendar.example.com/u/ab%2Fc.ics?k=1"}}, &url, &headers, &said) &&
          url == L"https://calendar.example.com/u/ab%2Fc.ics?k=1");
    CHECK(!alc::ExpandSource(ics->sources[0], expr::Value(), Record({}), {}, &url, &headers, &said) && said == L"Secret.ics is not filled in");
}

TEST(FetchesPutValuesIntoTheirAddressesAndKeepAKeyPerSetting) {
    const auto c = Parse(kWeather);
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Source &wx = c->sources[0];
    const expr::Value shanghai = backend::SettingsOf(*c, {{L"where", L"31.23,121.47"}});
    const expr::Value tokyo = backend::SettingsOf(*c, {{L"where", L"35.68,139.69"}});
    const expr::Value store = Record({{L"city", Str(L"S\u00e3o Paulo & co")}});
    std::wstring url, why;
    std::vector<std::pair<std::wstring, std::wstring>> headers;
    const backend::SecretValues secrets = {{L"key", L"k3y"}};
    CHECK(alc::ExpandSource(wx, shanghai, store, secrets, &url, &headers, &why));
    CHECK(url == L"https://api.example.com/v1/31.23/121.47?q=S%C3%A3o%20Paulo%20%26%20co");
    // {Secret.key} filled in by the backend, with the value itself.
    CHECK(headers.size() == 1 && headers[0].second == L"Bearer k3y");
    CHECK(!alc::ExpandSource(wx, shanghai, Record({}), secrets, &url, &headers, &why) && why.find(L"Feed.city") != std::wstring::npos);
    CHECK(!alc::ExpandSource(wx, shanghai, store, {}, &url, &headers, &why) && why == L"Secret.key is not filled in");
    const std::wstring a = alc::SourceKey(wx, shanghai), b = alc::SourceKey(wx, tokyo);
    CHECK(a.size() == 16 && b.size() == 16 && a != b && a == alc::SourceKey(wx, backend::SettingsOf(*c, {})));
    CHECK(alc::SourceKey(c->sources[1], shanghai).empty());
    // Each placement reads its own entry's value as wx, and how its fetching went as Fetch.wx.
    auto entry = [](double temp, const wchar_t *error) {
        return Record({{L"value", Record({{L"current", Record({{L"temp", Num(temp)}})}})}, {L"updated", Num(5)}, {L"checked", Num(6)},
                       {L"error", error ? Str(error) : expr::Value()}});
    };
    const expr::Value kept = Record({{L"wx", Record({{a.c_str(), entry(21, nullptr)}, {b.c_str(), entry(9, L"status 500")}})},
                                     {L"news", Record({{L"value", Record({{L"title", Str(L"N")}})}, {L"checked", Num(6)}})}});
    expr::Value results, status;
    alc::FetchView(*c, alc::StoreView(kept, alc::SourceKeys(c->sources, tokyo)), &results, &status);
    CHECK(results.table()->Field(L"wx").table()->Field(L"current").table()->Field(L"temp").number() == 9);
    CHECK(results.table()->Field(L"news").table()->Field(L"title").string() == L"N");
    CHECK(status.table()->Field(L"wx").table()->Field(L"error").string() == L"status 500" &&
          status.table()->Field(L"wx").table()->Field(L"updated").number() == 5 && status.table()->Field(L"wx").table()->Field(L"value").nil());
    // Unpicked, as a backend holds it: a fetch made per setting has neither.
    alc::FetchView(*c, kept, &results, &status);
    CHECK(results.table()->Field(L"wx").nil() && status.table()->Field(L"wx").nil() && !results.table()->Field(L"news").nil());
    alc::Instance placed(c, {{L"where", L"35.68,139.69"}});
    alc::Moment m;
    m.store = &kept;
    const skin::Resolved drawn = placed.Render(m);
    const std::vector<const skin::Box *> spans = boxes::All(drawn, L"span");
    CHECK(spans.size() == 2 && boxes::TextOf(*spans[0]) == L"9" && boxes::TextOf(*spans[1]) == L"status 500");
    // The fetches are not in the Store.
    expr::Value feed, own;
    alc::SplitStore(*c, kept, &feed, &own);
    CHECK(own.table()->fields.empty());
}

// A fetch that names a setting whose default follows another setting is made for the value the
// markup reads, and the markup finds what it fetched.
TEST(FetchesTakeTheSettingInEffectAsTheMarkupReadsIt) {
    const std::wstring text = LR"(<settings><text id="city" label="City" default="a"/><text id="town" label="Town" default={Settings.city}/></settings>
<permissions><http url="https://api.example.com/v1/*" description="Weather"/></permissions>
<var><fetch id="wx" type="text" url="https://api.example.com/v1/{Settings.town}"/></var>
<div><p><span>{wx}</span></p></div>
)";
    Bench b;
    const std::vector<backend::Instance> placements = {{L"c1", L"i1", L"t1", L"d1", {{L"city", L"b"}}, {}}};
    CHECK(b.Start(text, placements));
    b.now += 1.5;
    b.runtime.Advance();
    size_t from = 0;
    const Message *asked = b.Asked(&from);
    CHECK(asked && asked->text == L"https://api.example.com/v1/b");
    if (!asked) return;
    b.Answer(asked->id, {Ok(L"sunny in b")});
    const auto c = Parse(text);
    CHECK(c != nullptr);
    if (!c) return;
    alc::Instance placed(c, placements[0].values);
    alc::Moment m;
    m.store = &b.Store();
    CHECK(boxes::Words(placed.Render(m)) == L"sunny in b");
}

TEST(TheFetchProgramFetchesForEachSettingAndKeepsWhatItRead) {
    Bench b;
    std::vector<backend::Instance> placements = {{L"c1", L"i1", L"t1", L"d1", {{L"where", L"31.23,121.47"}}, {}},
                                                  {L"c1", L"i2", L"t1", L"d2", {{L"where", L"35.68,139.69"}}, {}},
                                                  {L"c1", L"i3", L"t2", L"d1", {{L"where", L"31.23,121.47"}}, {}}};
    b.secrets = {{L"key", L"k3y"}};
    CHECK(b.Start(kWeather, placements, Record({{L"city", Str(L"x")}})));
    CHECK(b.Of(Kind::Fetch).empty());  // the first check comes a second after it starts
    b.now += 1.5;
    b.runtime.Advance();
    size_t from = 0;
    const Message *first = b.Asked(&from);
    CHECK(first && first->text == L"https://api.example.com/v1/31.23/121.47?q=x");
    if (!first) return;
    CHECK(first->values.size() == 1 && first->values[0].table()->Field(L"headers").table()->Field(L"Authorization").string() == L"Bearer k3y");
    b.Answer(first->id, {Ok(LR"({"current":{"temp":21.5,"sky":"clear"},"hourly":[1,2,3]})")});
    const Message *second = b.Asked(&from);
    CHECK(second && second->text == L"https://api.example.com/v1/35.68/139.69?q=x");
    if (!second) return;
    b.Answer(second->id, {Ok(LR"({"current":{"temp":9}})")});
    const Message *third = b.Asked(&from);
    CHECK(third && third->text == L"https://api.example.com/v1/feed.xml");
    if (!third) return;
    b.Answer(third->id, {Ok(LR"(<rss><channel><title>T</title><item><title>A</title></item><item><title>B</title></item></channel></rss>)")});
    CHECK(b.Asked(&from) == nullptr);
    const auto c = Parse(kWeather);
    const std::wstring keyA = alc::SourceKey(c->sources[0], backend::SettingsOf(*c, placements[0].values));
    const std::wstring keyB = alc::SourceKey(c->sources[0], backend::SettingsOf(*c, placements[1].values));
    const expr::Value wx = b.Store().table()->Field(L"wx");
    CHECK(wx.table() && wx.table()->fields.size() == 2);
    if (!wx.table() || wx.table()->fields.size() != 2) return;
    // The whole answer is kept.
    const expr::Value one = wx.table()->Field(keyA), two = wx.table()->Field(keyB);
    const expr::Value answer = one.table()->Field(L"value");
    CHECK(answer.table()->Field(L"current").table()->Field(L"temp").number() == 21.5 && answer.table()->Field(L"current").table()->Field(L"sky").string() == L"clear");
    CHECK(answer.table()->Field(L"hourly").table()->list.size() == 3);
    CHECK(one.table()->Field(L"updated").type() == expr::Value::Type::Number && one.table()->Field(L"error").nil());
    CHECK(two.table()->Field(L"value").table()->Field(L"current").table()->Field(L"temp").number() == 9);
    const expr::Value news = b.Store().table()->Field(L"news").table()->Field(L"value");
    CHECK(news.table()->Field(L"title").string() == L"T" && news.table()->Field(L"items").table()->list.size() == 1);
    // Not again until `every` has passed, though the check comes round every 30 seconds.
    b.now += 31;
    b.runtime.Advance();
    CHECK(b.Asked(&from) == nullptr);
}

TEST(TheFetchProgramKeepsTheLastValuesWhenAFetchFails) {
    const wchar_t *alcText = LR"(<permissions><http url="https://api.example.com/*" description="x"/></permissions>
<var><fetch id="wx" type="json" url="https://api.example.com/now"/></var>
<div><span>{wx.t}</span></div>)";
    // Tried long ago: due at once.
    const expr::Value before = Record({{L"wx", Record({{L"value", Record({{L"t", Num(7)}})}, {L"updated", Num(1)}, {L"checked", Num(1)}})}});
    Bench b;
    CHECK(b.Start(alcText, {{L"c1", L"i1", L"t1", L"d1", {}, {}}}, before));
    b.now += 1.5;
    b.runtime.Advance();
    size_t from = 0;
    const Message *asked = b.Asked(&from);
    CHECK(asked != nullptr);
    if (!asked) return;
    b.Answer(asked->id, {expr::Value(), Str(L"offline"), Str(L"there is no network here")});
    const expr::Value wx = b.Store().table()->Field(L"wx");
    CHECK(wx.table()->Field(L"value").table()->Field(L"t").number() == 7 && wx.table()->Field(L"updated").number() == 1);
    CHECK(wx.table()->Field(L"error").string() == L"offline: there is no network here" && wx.table()->Field(L"checked").number() > 1);
    // A status that is not success, an answer that is not JSON, and one too large to keep, keep the
    // value too.
    for (const std::wstring &body : {std::wstring(L"not json"), L"[\"" + std::wstring(70000, L'a') + L"\"]"}) {
        Bench c;
        CHECK(c.Start(alcText, {{L"c1", L"i1", L"t1", L"d1", {}, {}}}, before));
        c.now += 1.5;
        c.runtime.Advance();
        from = 0;
        asked = c.Asked(&from);
        CHECK(asked != nullptr);
        if (!asked) return;
        c.Answer(asked->id, {Ok(body)});
        const std::wstring error = c.Store().table()->Field(L"wx").table()->Field(L"error").string();
        CHECK(error.rfind(body == L"not json" ? L"not JSON" : L"too large to keep", 0) == 0);
        CHECK(c.Store().table()->Field(L"wx").table()->Field(L"value").table()->Field(L"t").number() == 7);
    }
    // The start-up screen fetches nothing: the store keeps what it has.
    Bench s;
    CHECK(s.Start(alcText, {{L"c1", L"i1", L"t1", L"d1", {}, {}}}, before, false));
    s.now += 60;
    s.runtime.Advance();
    CHECK(s.Of(Kind::Fetch).empty() && s.Of(Kind::Write).empty());
    // A component with a script of its own runs both, in one backend; the script reads a placement's
    // result with Fetch.<id>.of(), and a fetch's id is no name there: the script's own global wx is
    // nil until it sets it.
    Bench both;
    CHECK(both.Start(std::wstring(alcText) +
                         L"<store><text id=\"mine\"/><number id=\"t\"/><number id=\"of\"/><text id=\"set\"/><text id=\"store\"/></store>\n"
                         L"<script lang=\"lua\" context=\"service\">\n"
                         L"Store.mine = 'yes'\nStore.t = wx == nil and 0 or 1\nStore.of = Fetch.wx.of(Instances[1]).t\n"
                         L"wx = 1\nStore.set = tostring(wx)\n"
                         L"Store.store = select(2, pcall(function() Store.wx = 1 end))\n</script>\n",
                     {{L"c1", L"i1", L"t1", L"d1", {}, {}}}, before));
    CHECK(both.Store().table()->Field(L"mine").string() == L"yes");
    CHECK(both.Store().table()->Field(L"t").number() == 0 && both.Store().table()->Field(L"of").number() == 7);
    CHECK(both.Store().table()->Field(L"set").string() == L"1");
    CHECK(both.Store().table()->Field(L"store").string().find(L"Store has no key wx: wx is a <fetch>'s id; read what it fetched with Fetch.wx.of(instance)") !=
          std::wstring::npos);
    both.now += 1.5;
    both.runtime.Advance();
    CHECK(both.Of(Kind::Fetch).size() == 1);
}

// --- pictures ----------------------------------------------------------------------------------

TEST(ABackendMakesPicturesFromBinaryBytesAndOnlyPixelsLeave) {
    const std::string png = Png(300, 150);
    Bench b;
    CHECK(b.Start(LR"(<permissions><http url="https://img.example.com/*" description="x"/></permissions>
<script lang="lua" context="service">
function Service.get()
  local res = fetch("https://img.example.com/a.png", {binary = true})
  local p, w, h = picture(res.body, 64)
  Store.pic, Store.w, Store.h = p, w, h
  Store.bad = select(2, picture("not an image"))
  return true
end
</script>
<div><img src={Store.pic}/></div>)",
                  {{L"c1", L"i1", L"t1", L"d1", {}, {}}}));
    Message call;
    call.kind = Kind::Call;
    call.id = 5;
    call.function = L"get";
    b.runtime.Take(call);
    size_t from = 0;
    const Message *asked = b.Asked(&from);
    CHECK(asked && asked->values[0].table()->Field(L"binary").boolean());
    if (!asked) return;
    b.Answer(asked->id, {Record({{L"ok", expr::Value::Boolean(true)}, {L"status", Num(200)}})}, png);
    int picture = -1, write = -1;
    for (size_t i = 0; i < b.sent.size(); ++i) {
        if (b.sent[i].kind == Kind::Picture && picture < 0) picture = (int)i;
        if (b.sent[i].kind == Kind::Write && write < 0) write = (int)i;
    }
    CHECK(picture >= 0 && write > picture);
    if (picture < 0) return;
    const Message &p = b.sent[picture];
    data::Picture read;
    std::wstring why;
    CHECK(componentdata::ReadPictureFile((const uint8_t *)p.bytes.data(), p.bytes.size(), &read, &why));
    CHECK(read.width == 64 && read.height == 32 && Format(L"%016llx", (unsigned long long)read.id) == p.text);
    const expr::Value &store = b.Store();
    CHECK(store.table()->Field(L"pic").string() == L"picture#" + p.text);
    CHECK(store.table()->Field(L"w").number() == 64 && store.table()->Field(L"h").number() == 32);
    CHECK(store.table()->Field(L"bad").string().find(L"not a picture") != std::wstring::npos);
}

TEST(TheServiceKeepsPicturesTheStoreNamesAndTheMarkupShowsThem) {
    const std::wstring box = Box(L"pictures");
    paths::UseSandbox(box + L"\\");
    struct Leave {
        std::wstring dir;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(dir);
        }
    } leave{box};
    const std::wstring id = L"00000000000000aa";
    CHECK(paths::CreateDirectories(ComponentDir(id)));
    std::vector<uint8_t> bgra(8 * 4 * 4, 0x40);
    for (size_t i = 3; i < bgra.size(); i += 4) bgra[i] = 0x80;
    const std::vector<uint8_t> file = bitmap::BuildPremultiplied(8, 4, bgra.data(), bgra.size());
    const std::string bytes(file.begin(), file.end());
    const uint64_t pid = data::PictureId(8, 4, file.data() + bitmap::kHeaderBytes, bgra.size());
    std::wstring why;
    CHECK(!componentdata::KeepPicture(id, bytes, pid + 1, false, &why) && why.find(L"not the one") != std::wstring::npos);
    std::string wrong = bytes;
    wrong[bitmap::kHeaderBytes] = static_cast<char>(0xFF);  // a colour above its alpha
    CHECK(!componentdata::KeepPicture(id, wrong, pid, false, &why));
    CHECK(!componentdata::KeepPicture(id, bytes.substr(0, 60), pid, false, &why));
    CHECK(componentdata::KeepPicture(id, bytes, pid, false, &why));
    data::Picture loaded;
    CHECK(componentdata::LoadPicture(id, pid, &loaded, &why) && loaded.width == 8 && loaded.id == pid);
    const std::wstring value = alc::DataPictureValue(L"picture", pid);
    const expr::Value store = Record({{L"pic", Str(value)}});
    std::set<uint64_t> named;
    componentdata::PicturesIn(store, &named);
    CHECK(named.size() == 1 && *named.begin() == pid);
    // Named: kept, however old. Not named: kept while young, then let go.
    componentdata::CollectPictures(id, store, Record({}), 0);
    CHECK(GetFileAttributesW(componentdata::PicturePath(id, pid).c_str()) != INVALID_FILE_ATTRIBUTES);
    componentdata::CollectPictures(id, Record({}), Record({}));
    CHECK(GetFileAttributesW(componentdata::PicturePath(id, pid).c_str()) != INVALID_FILE_ATTRIBUTES);
    // The markup shows the picture the store names, from what the screen read.
    const auto c = Parse(L"<store><text id=\"pic\"/></store><div><img src={Store.pic} style=\"height: 2em\"/></div>");
    CHECK(c != nullptr);
    if (c) {
        alc::Instance placed(c, {});
        std::map<std::wstring, data::Picture> pictures{{value, loaded}};
        alc::Moment m;
        m.store = &store;
        m.pictures = &pictures;
        const skin::Resolved drawn = placed.Render(m);
        CHECK(drawn.pictures.count(value) == 1);
        const skin::Box *img = boxes::First(drawn, L"img");
        CHECK(img && img->item && img->item->value == value);
        m.pictures = nullptr;
        const skin::Resolved none = placed.Render(m);
        CHECK(none.pictures.empty());
    }
    componentdata::CollectPictures(id, Record({}), Record({}), 0);
    CHECK(GetFileAttributesW(componentdata::PicturePath(id, pid).c_str()) == INVALID_FILE_ATTRIBUTES);
}

TEST(ASandboxedBackendDecodesPicturesAndRunsItsFetches) {
    const std::wstring dir = Box(L"sandboxed-sources");
    CreateDirectoryW(dir.c_str(), nullptr);
    struct Leave {
        std::wstring dir;
        ~Leave() { secure::RemoveTree(dir); }
    } leave{dir};
    const std::string png = Png(120, 60);
    const std::string alcText = "<meta format=\"2\" name=\"Pictures\" author=\"t\"/>\n"
                                "<permissions><http url=\"https://api.example.com/*\" description=\"x\"/></permissions>\n"
                                "<fetch id=\"news\" type=\"rss\" url=\"https://api.example.com/feed\"/>\n"
                                "<store><text id=\"pic\"/><number id=\"w\"/><text id=\"parsed\"/></store>\n"
                                "<script lang=\"lua\" context=\"service\">\n"
                                "local p, w, h = picture(" + Quoted(png) + ", 32)\n"
                                "Store.pic, Store.w = p, w\n"
                                "Store.parsed = xml.decode('<a b=\"c\"/>').attr.b\n"
                                "</script>\n<div><img src={Store.pic}/></div>\n";
    HANDLE h = CreateFileW((dir + L"\\component.alc").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD wrote = 0;
    WriteFile(h, alcText.data(), (DWORD)alcText.size(), &wrote, nullptr);
    CloseHandle(h);
    std::vector<Message> got;
    backend::Manager::Options o;
    o.locked = false;
    o.trusted = false;
    backend::Manager m(o, [&](const Message &x) { got.push_back(x); });
    backend::Run run;
    run.component = L"c1";
    run.directory = dir;
    run.instances = {{L"c1", L"i1", L"t1", L"d1", {}, {}}};
    m.Cover({run});
    for (const Message &x : got)
        if (x.kind == Kind::Log && (x.text.find(L"starting backend.exe") != std::wstring::npos || x.text.find(L"creating the") != std::wstring::npos)) {
            std::printf("  skipped: the backend's sandbox cannot start here (%ls)\n", x.text.c_str());
            return;
        }
    const ULONGLONG until = GetTickCount64() + 20000;
    auto where = [&](Kind kind) {
        for (size_t i = 0; i < got.size(); ++i)
            if (got[i].kind == kind) return (int)i;
        return -1;
    };
    while (where(Kind::Write) < 0 && where(Kind::Strike) < 0 && GetTickCount64() < until) {
        m.Tick();
        Sleep(10);
    }
    const int picture = where(Kind::Picture), write = where(Kind::Write);
    if (picture < 0)
        for (const Message &x : got)
            if (x.kind == Kind::Log || x.kind == Kind::Strike) std::printf("  backend: %ls\n", x.text.c_str());
    CHECK(picture >= 0 && write > picture);
    if (picture >= 0 && write >= 0) {
        data::Picture read;
        CHECK(componentdata::ReadPictureFile((const uint8_t *)got[picture].bytes.data(), got[picture].bytes.size(), &read));
        CHECK(read.width == 32 && read.height == 16);
        bool named = false, parsed = false;
        for (const backend::Change &c : got[write].changes) {
            named = named || (c.key == L"pic" && c.value.string() == L"picture#" + got[picture].text);
            parsed = parsed || (c.key == L"parsed" && c.value.string() == L"c");
        }
        CHECK(named && parsed);
    }
    // On the start-up screen nothing is fetched.
    for (int i = 0; i < 150; ++i) {
        m.Tick();
        Sleep(10);
    }
    m.StopAll();
    const ULONGLONG stopBy = GetTickCount64() + 10000;
    while (m.Any() && GetTickCount64() < stopBy) {
        m.Tick();
        Sleep(10);
    }
}

TEST(FetchesAloneStartNoBackendOnTheStartUpScreen) {
    const std::wstring dir = Box(L"fetches-alone");
    CreateDirectoryW(dir.c_str(), nullptr);
    struct Leave {
        std::wstring dir;
        ~Leave() { secure::RemoveTree(dir); }
    } leave{dir};
    const std::string alcText = "<meta format=\"2\" name=\"Alone\" author=\"t\"/>\n"
                                "<permissions><http url=\"https://api.example.com/*\" description=\"x\"/></permissions>\n"
                                "<var><fetch id=\"news\" type=\"rss\" url=\"https://api.example.com/feed\"/></var>\n"
                                "<div><span>{news and news.title}</span></div>\n";
    HANDLE h = CreateFileW((dir + L"\\component.alc").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD wrote = 0;
    WriteFile(h, alcText.data(), (DWORD)alcText.size(), &wrote, nullptr);
    CloseHandle(h);
    backend::Script script;
    std::wstring why;
    CHECK(backend::LoadScript(dir, false, &script, &why) && script.source.empty() && !script.alc.empty());
    std::vector<Message> got;
    backend::Manager::Options o;
    o.locked = false;
    o.trusted = false;
    backend::Manager m(o, [&](const Message &x) { got.push_back(x); });
    backend::Run run;
    run.component = L"c1";
    run.directory = dir;
    run.instances = {{L"c1", L"i1", L"t1", L"d1", {}, {}}};
    m.Cover({run});
    m.Tick();
    CHECK(!m.Any() && got.empty());
}
