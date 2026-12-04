// The parser program's knowledge (parser/src/checker.h): where the readers say a problem is, an
// author's own files in a folder passed over, packing that gives the same bytes every time, the
// built-in components and the templates as AnimeLogon reads them, the schema; and how alc and the
// parser agree on a protocol version (alcprotocol.h).
#include "check.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <vector>
#include <string>

#include "animelogon/alcprotocol.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "checker.h"
#include "devpipe.h"
#include "json.h"

using namespace animelogon;
using namespace animelogon::checker;
namespace fs = std::filesystem;

namespace {

// A folder of its own under the temporary folder, removed when the test ends.
struct Folder {
    fs::path path;
    Folder() {
        std::error_code ec;
        path = fs::temp_directory_path(ec) / (L"animelogon-parser-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                              std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++Count()));
        fs::create_directories(path, ec);
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    static int &Count() {
        static int n = 0;
        return n;
    }
};

void Write(const fs::path &file, const std::string &text) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream(file, std::ios::binary | std::ios::trunc).write(text.data(), (std::streamsize)text.size());
}

std::wstring HashOf(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return Sha256Of(bytes.data(), bytes.size());
}

const Diagnostic *FirstError(const Result &r) {
    for (const Diagnostic &d : r.report.items())
        if (d.severity == Severity::Error) return &d;
    return nullptr;
}

}  // namespace

TEST(AlcAndTheParserMeetOnTheNewestVersionBothSpeak) {
    using namespace animelogon::alcprotocol;
    int version = 0;
    CHECK(Meet(1, 3, 2, 5, &version) == Meeting::Agreed && version == 3);
    CHECK(Meet(2, 5, 1, 3, &version) == Meeting::Agreed && version == 3);
    CHECK(Meet(1, 1, 1, 1, &version) == Meeting::Agreed && version == 1);
    // A parser that no longer serves what alc speaks: alc has to be updated.
    CHECK(Meet(1, 2, 3, 4, &version) == Meeting::AlcTooOld);
    // A parser older than anything alc speaks: AnimeLogon has to be updated.
    CHECK(Meet(3, 4, 1, 2, &version) == Meeting::ParserTooOld);
    // This alc and this parser, built together, always meet.
    CHECK(Meet(kAlcOldest, kAlcNewest, kParserOldest, kParserNewest, &version) == Meeting::Agreed);
}

TEST(ParserReportTakesThePlaceOutOfWhatTheReadersSay) {
    Report r;
    r.Error(L"component.alc", L"line 12: <span> takes no attribute fade");
    r.Error(L"component.alc", L"lib/feed.alc:3: the file ended early");
    r.Error(L"component.alc", L"the backend script does not compile: line 4: unexpected symbol");
    r.Error(L"component.alc", L"the frontend script does not compile: feed.alc:7: '=' expected");
    r.Note(L"assets/a.png", L"assets/a.png plays 3 frames at 10x10, 0.30 seconds round");
    r.Warning(L"component.alc", L"its <fetch> wx fetches JSON from https://example.com:8443/x every 30m");
    const auto &d = r.items();
    CHECK(d.size() == 6);
    CHECK(d[0].file == L"component.alc" && d[0].line == 12 && d[0].message == L"<span> takes no attribute fade");
    CHECK(d[1].file == L"lib/feed.alc" && d[1].line == 3 && d[1].message == L"the file ended early");
    CHECK(d[2].file == L"component.alc" && d[2].line == 4 && d[2].message == L"the backend script does not compile: unexpected symbol");
    CHECK(d[3].file == L"feed.alc" && d[3].line == 7 && d[3].message == L"the frontend script does not compile: '=' expected");
    CHECK(d[4].file == L"assets/a.png" && d[4].line == 0);
    CHECK(d[5].line == 0 && d[5].message.find(L"example.com:8443") != std::wstring::npos);
    CHECK(r.Refused());

    // What an .alcomp a theme package carries says is said of files inside it.
    Report outer;
    outer.Take(L"components/clock.alcomp", r);
    CHECK(outer.items()[0].file == L"components/clock.alcomp/component.alc" && outer.items()[0].line == 12);
    Report notes;
    notes.Note(L"", L"the install confirmation lists: plays sounds");
    CHECK(!notes.Refused());
}

TEST(ParserPassesOverAnAuthorsOwnFilesInAFolder) {
    Folder f;
    std::wstring why;
    CHECK(WriteTemplate(L"clock", f.path, &why));
    // What alc and the author's other tools keep beside what they make.
    Write(f.path / L".alc" / L"dev" / L"store.data", "not part of the component");
    Write(f.path / L".alc" / L"build" / L"clock.alcomp", "not an archive");
    Write(f.path / L".git" / L"lib" / L"broken.lua", "this = = is not Lua");
    Write(f.path / L".gitignore", ".alc/\n");
    const Result r = Check(f.path);
    CHECK(r.ok() && r.kind == Kind::Component && r.format == 2);

    // A theme package's folder: only its own entries are looked at; anything else is still refused.
    Folder t;
    CHECK(WriteTemplate(L"theme", t.path, &why));
    Write(t.path / L".alc" / L"build" / L"theme.altheme", "not an archive");
    Write(t.path / L".vscode" / L"settings.json", "{}");
    Write(t.path / L"components" / L".keep", "");
    CHECK(Check(t.path).ok());
    Write(t.path / L"notes" / L"todo.txt", "an author's notes");
    const Result refused = Check(t.path);
    CHECK(!refused.ok());
    const Diagnostic *e = FirstError(refused);
    CHECK(e && e->message.find(L"notes\\ is not part of a theme package") != std::wstring::npos);
}

TEST(ParserPacksTheSameFolderIntoTheSameBytes) {
    Folder f;
    std::wstring why;
    CHECK(WriteTemplate(L"todo", f.path / L"todo", &why));
    const Result one = Pack(f.path / L"todo", f.path / L"todo" / L".alc" / L"build" / L"todo.alcomp");
    CHECK(one.ok() && one.kind == Kind::Component);
    Sleep(1100);  // a timestamp in the archive would differ now
    const Result two = Pack(f.path / L"todo", f.path / L"again.alcomp");
    CHECK(two.ok());
    CHECK(HashOf(f.path / L"todo" / L".alc" / L"build" / L"todo.alcomp") == HashOf(f.path / L"again.alcomp"));
    // What is packed is what the importer accepts, and the work folder is not in it.
    const Result packed = Check(f.path / L"again.alcomp");
    CHECK(packed.ok() && packed.summary == one.summary);

    CHECK(WriteTemplate(L"theme", f.path / L"theme", &why));
    CHECK(Pack(f.path / L"theme", f.path / L"a.altheme").ok());
    CHECK(Pack(f.path / L"theme", f.path / L"b.altheme").ok());
    CHECK(HashOf(f.path / L"a.altheme") == HashOf(f.path / L"b.altheme"));
    CHECK(Check(f.path / L"a.altheme").ok());

    // Each folder goes into its own kind of archive.
    CHECK(!Pack(f.path / L"theme", f.path / L"wrong.alcomp").ok());
    CHECK(!Pack(f.path / L"todo", f.path / L"wrong.altheme").ok());
    CHECK(!Pack(f.path, f.path / L"none.alcomp").ok());
}

TEST(ParserTemplatesAreWhatAnimeLogonReads) {
    CHECK(Templates().size() >= 5);
    for (const Template &t : Templates()) {
        Folder f;
        std::wstring why;
        CHECK(WriteTemplate(t.name, f.path, &why));
        const Result r = Check(f.path);
        if (!r.ok()) std::printf("  template %ls: %ls\n", t.name.c_str(), FirstError(r) ? FirstError(r)->message.c_str() : L"");
        CHECK(r.ok() && r.kind == t.kind);
        // Nothing of the author's is written over.
        CHECK(!WriteTemplate(t.name, f.path, &why) && why.find(L"is already there") != std::wstring::npos);
    }
    std::wstring why;
    Folder f;
    CHECK(!WriteTemplate(L"no-such-template", f.path, &why));
}

TEST(ParserBuiltInsReadWithNothingToNote) {
    const std::vector<Result> results = CheckBuiltIns();
    CHECK(results.size() >= 5);
    for (const Result &r : results) CHECK(r.ok() && BuiltInIsClean(r));
}

TEST(ParserSchemaIsJsonNamingWhatTheReadersTake) {
    json::Value schema;
    CHECK(json::Parse(Schema(), &schema));
    const json::Value &two = schema[L"component"][L"2"];
    bool div = false, slider = false;
    for (const json::Value &e : two[L"elements"].Items()) {
        div = div || e.Str() == L"div";
        slider = slider || e.Str() == L"input";
    }
    CHECK(div && slider);
    CHECK(two[L"css"][L"properties"].size() > 50);
    bool volume = false;
    for (const json::Value &m : two[L"methods"].Items())
        if (m[L"name"].Str() == L"System.setVolume") volume = m[L"arguments"].Num() == 1 && !m[L"declare"].Str().empty();
    CHECK(volume);
    CHECK(schema[L"component"][L"1"][L"elements"].size() >= 7);
    CHECK(schema[L"builtins"].size() >= 5);
}

// --- the development session's control pipe ----------------------------------------------------------

TEST(DevPipeFramesMessagesAsTheLanguageServerProtocolDoes) {
    using namespace animelogon::devtool;
    std::string buffer = Frame("{\"a\":1}") + Frame("{}") + "Content-Length: 7\r\n\r\n{\"b\"";
    std::string body;
    bool bad = false;
    CHECK(Unframe(&buffer, &body, &bad) && body == "{\"a\":1}");
    CHECK(Unframe(&buffer, &body, &bad) && body == "{}");
    CHECK(!Unframe(&buffer, &body, &bad) && !bad);  // the third has not all come yet
    buffer += ":2}";
    CHECK(Unframe(&buffer, &body, &bad) && body == "{\"b\":2}" && buffer.empty());
    std::string noLength = "X-Other: 1\r\n\r\n{}";
    CHECK(!Unframe(&noLength, &body, &bad) && bad);
    std::string tooLong = "Content-Length: 99999999999\r\n\r\n";
    CHECK(!Unframe(&tooLong, &body, &bad) && bad);
}

TEST(DevPipeIsTheFoldersAndOnlyItsUsersOwn) {
    using namespace animelogon::devtool;
    // One name for a folder however it is written; another for another folder.
    CHECK(PipeName(L"C:\\Work\\Clock") == PipeName(L"c:\\work\\clock\\"));
    CHECK(PipeName(L"C:\\Work\\Clock") != PipeName(L"C:\\Work\\Weather"));
    CHECK(PipeName(L"C:\\Work\\Clock").rfind(L"\\\\.\\pipe\\AnimeLogon.Dev.", 0) == 0);
    // One access entry, for this process's user: no other account, no AppContainer (S-1-15-2-1).
    std::wstring sddl;
    CHECK(PipeSddl(&sddl));
    CHECK(sddl.rfind(L"D:P(A;;GA;;;S-1-5-", 0) == 0 && sddl.find(L")(") == std::wstring::npos);
    CHECK(sddl.find(L"S-1-15-2-1") == std::wstring::npos && sddl.find(L";WD)") == std::wstring::npos);
}

TEST(DevPipeTakesOneSessionAFolderAndCarriesMessagesBothWays) {
    using namespace animelogon::devtool;
    const std::wstring name = PipeName(L"C:\\animelogon-tests\\pipe-" +std::to_wstring(GetCurrentProcessId()));
    PipeServer server;
    std::mutex lock;
    std::vector<std::pair<uint64_t, std::string>> got;
    bool taken = false;
    std::wstring why;
    CHECK(server.Start(
        name,
        [&](uint64_t client, const std::string &body) {
            std::lock_guard<std::mutex> hold(lock);
            got.emplace_back(client, body);
        },
        nullptr, &taken, &why));
    // A second session on the same folder finds the name taken.
    PipeServer second;
    CHECK(!second.Start(name, [](uint64_t, const std::string &) {}, nullptr, &taken, &why) && taken);

    PipeClient a, b;
    bool foreign = true;
    CHECK(a.Connect(name, 2000, &foreign) && !foreign && b.Connect(name, 2000));
    // The session is this account's own: what alc sends, secrets included, goes to no one else.
    CHECK(ServedByThisUser(a.handle()) && ServedByThisUser(b.handle()));
    CHECK(!ServedByThisUser(INVALID_HANDLE_VALUE));
    CHECK(a.Send("{\"from\":\"a\"}") && b.Send("{\"from\":\"b\"}"));
    const ULONGLONG until = GetTickCount64() + 5000;
    for (;;) {
        {
            std::lock_guard<std::mutex> hold(lock);
            if (got.size() >= 2 || GetTickCount64() > until) break;
        }
        Sleep(10);
    }
    uint64_t fromA = 0;
    {
        std::lock_guard<std::mutex> hold(lock);
        CHECK(got.size() == 2);
        for (const auto &[client, body] : got)
            if (body == "{\"from\":\"a\"}") fromA = client;
    }
    CHECK(fromA != 0);
    // An answer reaches the client that asked, and only it.
    CHECK(server.Send(fromA, "{\"to\":\"a\"}"));
    std::string answer;
    CHECK(a.Receive(&answer, 5000) && answer == "{\"to\":\"a\"}");
    CHECK(!b.Receive(&answer, 200));
    server.Stop();
    CHECK(!a.Receive(&answer, 1000));
}
