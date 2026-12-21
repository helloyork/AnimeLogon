// The signed-in person's default output on its way to the lock screen (animelogon/liveoutput.h): the
// agent's message and the service's file, read as strictly as live.ini, and an endpoint id's shape --
// nothing a path, a device interface or a class could be written with gets through.
#include <windows.h>

#include <string>

#include "animelogon/live.h"
#include "animelogon/livepicture.h"
#include "animelogon/liveoutput.h"
#include "animelogon/sessiondata.h"
#include "check.h"

using namespace animelogon;

namespace {

const std::wstring kSpeakers = L"{0.0.0.00000000}.{ea109acb-36db-42bd-8131-5fc4b43e721b}";

std::wstring OutputError(const std::string &text, live::Output *out = nullptr) {
    live::Output o;
    std::wstring why;
    return live::ParseOutput(text, out ? out : &o, &why) ? std::wstring() : (why.empty() ? L"?" : why);
}

bool EndsWith(const std::wstring &s, const std::wstring &tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

}  // namespace

TEST(LiveOutputTakesOnlyAnEndpointIdsShape) {
    CHECK(live::IsEndpointId(kSpeakers));
    CHECK(live::IsEndpointId(L"{0.0.0.00000000}.{EA109ACB-36DB-42BD-8131-5FC4B43E721B}"));
    CHECK(!live::IsEndpointId(L""));
    CHECK(live::IsEndpointId(std::wstring(live::kMaxEndpointId, L'0')));
    CHECK(!live::IsEndpointId(std::wstring(live::kMaxEndpointId + 1, L'0')));
    // A path, a device interface, a class's name, a share: none is an endpoint id.
    for (const wchar_t *not_id : {L"C:\\Users\\Public\\x.dll", L"\\\\?\\SWD#MMDEVAPI#{0.0.0.00000000}.{ea109acb-36db-42bd-8131-5fc4b43e721b}",
                                  L"\\\\server\\share", L"{0.0.0.00000000}.{ea109acb}/..", L"{0.0.0.00000000} .{e}",
                                  L"{0.0.0.00000000}.{ea109acb}\n", L"MMDeviceEnumerator", L"%TEMP%", L"{0.0.0.0}:x"})
        CHECK(!live::IsEndpointId(not_id));
    CHECK(!live::IsEndpointId(std::wstring(L"{0.0.0.0}") + L'\0' + L"x"));
    CHECK(!live::IsEndpointId(L"{0.0.0.00000000}.{\u0661}"));  // a digit, but not an ASCII one
}

TEST(LiveOutputMessagesSayTheDefaultOutputOrNone) {
    // The agent's message, without a session; the service's file, with one.
    live::Output o;
    o.device = kSpeakers;
    const std::string message = live::SerializeOutput(o, false);
    CHECK(message == "output=1\ndevice={0.0.0.00000000}.{ea109acb-36db-42bd-8131-5fc4b43e721b}\n");
    CHECK(live::IsOutputMessage(message));
    live::Output back;
    CHECK(OutputError(message, &back).empty() && back.device == kSpeakers && back.session == 0xFFFFFFFF);
    o.session = 3;
    const std::string file = live::SerializeOutput(o, true);
    CHECK(OutputError(file, &back).empty() && back.device == kSpeakers && back.session == 3);
    // None: the person has no output.
    live::Output none;
    CHECK(live::SerializeOutput(none, false) == "output=1\n");
    CHECK(OutputError("output=1\n", &back).empty() && back.device.empty());
    // A device not in the shape is sent as none, never as it is.
    live::Output odd;
    odd.device = L"C:\\x.dll";
    CHECK(live::SerializeOutput(odd, false) == "output=1\n");
    // The other messages down the agent's pipe are not this one, nor this one any of them.
    CHECK(!live::IsOutputMessage("format=1\nmedia.state=none\n"));
    CHECK(!live::IsOutputMessage("picture=media.cover\n"));
    CHECK(!live::IsOutputMessage(sessiondata::Serialize(sessiondata::SessionData{}, false)));
    CHECK(!live::IsPictureMessage(message) && !sessiondata::IsMessage(message));
    CHECK(EndsWith(live::OutputPath(3), L"\\live-output-3.ini"));
}

TEST(LiveOutputRefusesWhatIsNotExactlyItsShape) {
    CHECK(!OutputError("").empty());
    CHECK(!OutputError("format=1\nmedia.state=none\n").empty());
    CHECK(!OutputError("output=2\ndevice={0.0.0.0}\n").empty());
    CHECK(!OutputError("output=1\ndevice=C:\\x.dll\n").empty());
    CHECK(!OutputError("output=1\ndevice=\\\\?\\C:\\x\n").empty());
    CHECK(!OutputError("output=1\ndevice=\n").empty());
    CHECK(!OutputError("output=1\ndevice={0.0.0.0}\r\n").empty());
    CHECK(!OutputError("output=1\ndevice={0.0.0.0}").empty());  // the last line has no end
    CHECK(!OutputError("output=1\ndevice={0.0.0.0}\ndevice={0.0.0.1}\n").empty());
    CHECK(!OutputError("output=1\nsession=x\n").empty());
    CHECK(!OutputError("output=1\nsession=4294967295\n").empty());
    CHECK(!OutputError("output=1\nsession=01\n").empty());
    CHECK(!OutputError("output=1\nname=Speakers\n").empty());
    CHECK(!OutputError("output=1\n\n").empty());
    CHECK(!OutputError(std::string("output=1\ndevice={0.0.0.0}\xC2\xA0\n")).empty());
    std::string longest = "output=1\n";
    longest.resize(live::kMaxOutputBytes + 1, '\n');
    CHECK(OutputError(longest) == L"too long");
}
