#include "session.h"

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <iostream>
#include <iterator>

#include "animelogon/text.h"

namespace fs = std::filesystem;
using animelogon::Format;
using animelogon::FromUtf8;
using animelogon::ToUtf8;
namespace devtool = animelogon::devtool;

namespace alc {

std::wstring Stdin() {
    _setmode(_fileno(stdin), _O_BINARY);
    std::string bytes((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
    if (bytes.size() >= 2 && (uint8_t)bytes[0] == 0xFF && (uint8_t)bytes[1] == 0xFE)
        return std::wstring(reinterpret_cast<const wchar_t *>(bytes.data() + 2), (bytes.size() - 2) / 2);
    if (bytes.size() >= 3 && (uint8_t)bytes[0] == 0xEF && (uint8_t)bytes[1] == 0xBB && (uint8_t)bytes[2] == 0xBF) bytes.erase(0, 3);
    return FromUtf8(bytes);
}

std::wstring JsonString(const std::wstring &s) {
    json::Writer w;
    w.String(s);
    return w.text();
}

namespace {

void DumpInto(const json::Value &v, json::Writer *w) {
    switch (v.type()) {
        case json::Value::Type::Null: w->Null(); break;
        case json::Value::Type::Bool: w->Bool(v.Bool()); break;
        case json::Value::Type::Number: w->Number(v.Num()); break;
        case json::Value::Type::String: w->String(v.Str()); break;
        case json::Value::Type::Array:
            w->BeginArray();
            for (const json::Value &i : v.Items()) DumpInto(i, w);
            w->EndArray();
            break;
        case json::Value::Type::Object:
            w->BeginObject();
            for (const auto &[k, m] : v.Members()) {
                w->Key(k);
                DumpInto(m, w);
            }
            w->EndObject();
            break;
    }
}

// What an argument holds: itself, or what is piped in for "-". In the console there is no stdin to
// read: the text is typed on the line.
bool Given(const std::wstring &arg, bool console, const Out &out, std::wstring *text) {
    if (arg != L"-") {
        *text = arg;
        return true;
    }
    if (console) {
        out.complain(L"Type it on the line: in the console nothing is read from stdin.");
        return false;
    }
    *text = Stdin();
    return true;
}

// A value written in JSON, from the command line, the console or stdin ("-").
bool JsonArgument(const std::wstring &arg, bool console, const Out &out, std::wstring *text) {
    if (!Given(arg, console, out, text)) return false;
    json::Value v;
    if (json::Parse(*text, &v)) return true;
    out.complain(L"not JSON: " + *text);
    return false;
}

}  // namespace

std::wstring Dump(const json::Value &v) {
    json::Writer w;
    DumpInto(v, &w);
    return w.text();
}

bool Session::Open(const fs::path &root, const Out &out) {
    out_ = out;
    bool foreign = false;
    if (client_.Connect(devtool::PipeName(root.wstring()), 3000, &foreign)) return true;
    if (foreign)
        out.complain(L"The alc dev pipe for " + root.wstring() +
                     L" is held by a program of another account; nothing was sent to it. Close that program, then run alc dev again.");
    else
        out.complain(L"No alc dev session is running for " + root.wstring() + L": run alc dev first.");
    return false;
}

bool Session::OpenServedBy(const fs::path &root, DWORD server, const Out &out) {
    out_ = out;
    if (!client_.Connect(devtool::PipeName(root.wstring()), 200)) return false;
    ULONG pid = 0;
    if (GetNamedPipeServerProcessId(client_.handle(), &pid) && pid == server) return true;
    client_.Close();
    return false;
}

int Session::Send(const std::wstring &method, const std::wstring &params) {
    const int id = ++next_;
    client_.Send(ToUtf8(Format(L"{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":", id) + JsonString(method) + L",\"params\":" + params + L"}"));
    return id;
}

bool Session::Answer(int id, json::Value *result, std::wstring *why) {
    for (;;) {
        std::string body;
        json::Value m;
        if (!client_.Receive(&body, INFINITE) || !json::Parse(FromUtf8(body), &m)) {
            *why = L"the session ended";
            return false;
        }
        if (m[L"id"].Num(-1) != id) continue;
        if (m[L"error"].IsObject()) {
            *why = m[L"error"][L"message"].Str();
            return false;
        }
        *result = m[L"result"];
        return true;
    }
}

int Session::Ask(const std::wstring &method, const std::wstring &params, json::Value *result) {
    json::Value r;
    std::wstring why;
    if (Answer(Send(method, params), &r, &why)) {
        if (result) *result = r;
        return kOk;
    }
    out_.complain(why);
    return kRefused;
}

int Feed(Session &s, const std::vector<std::wstring> &args, const Out &out, bool console) {
    if (args.empty()) return kUsage;
    const std::wstring &verb = args[0];
    const size_t n = args.size() - 1;
    if (verb == L"get" && n <= 1) {
        json::Value r;
        if (int code = s.Ask(L"feed.get", L"{}", &r); code != kOk) return code;
        out.print(Dump(n == 0 ? r[L"feed"] : r[L"feed"][args[1]]));
        return kOk;
    }
    if (verb == L"set" && n == 2) {
        std::wstring value;
        if (!JsonArgument(args[2], console, out, &value)) return kRefused;
        return s.Ask(L"feed.set", L"{\"key\":" + JsonString(args[1]) + L",\"json\":" + value + L"}");
    }
    if (verb == L"remove" && n == 1) return s.Ask(L"feed.set", L"{\"key\":" + JsonString(args[1]) + L",\"json\":null}");
    if (verb == L"samples" && n == 0) return s.Ask(L"feed.samples", L"{}");
    return kUsage;
}

int Secret(Session &s, const std::vector<std::wstring> &given, const Out &out, bool console) {
    std::vector<std::wstring> args = given;
    const auto flag = std::find(args.begin(), args.end(), L"--clear");
    const bool clear = flag != args.end();
    if (clear) args.erase(flag);
    if (args.size() != (clear ? 1u : 2u)) return kUsage;
    std::wstring value;
    if (!clear && !Given(args[1], console, out, &value)) return kRefused;
    while (!value.empty() && (value.back() == L'\n' || value.back() == L'\r')) value.pop_back();
    return s.Ask(L"secret.set", L"{\"module\":" + JsonString(args[0]) + L",\"value\":" + JsonString(value) + L"}");
}

int Call(Session &s, const std::vector<std::wstring> &args, const Out &out, bool console) {
    if (args.size() < 2 || args.size() > 3) return kUsage;
    std::wstring text;
    if (args.size() == 3 && !Given(args[2], console, out, &text)) return kRefused;
    json::Value r;
    const int code = s.Ask(L"call", L"{\"namespace\":" + JsonString(args[0]) + L",\"action\":" + JsonString(args[1]) + L",\"text\":" + JsonString(text) + L"}",
                           &r);
    if (code != kOk) return code;
    // What the backend answered, as animelogon.exe call prints it: its text, or its JSON.
    json::Value answer;
    const std::wstring said = r[L"answer"].Str();
    out.print(json::Parse(said, &answer) && answer.IsString() ? answer.Str() : said);
    return kOk;
}

std::wstring ListenParams(const std::wstring &space, const std::wstring &event) {
    return L"{\"namespace\":" + JsonString(space) + L",\"event\":" + JsonString(event) + L"}";
}

bool EventLine(const std::string &body, bool json, std::wstring *line, std::wstring *event) {
    json::Value m;
    if (!json::Parse(FromUtf8(body), &m) || m[L"method"].Str() != L"event") return false;
    *line = json ? Dump(m[L"params"]) : m[L"params"][L"text"].Str();
    if (event) *event = m[L"params"][L"event"].Str();
    return true;
}

}  // namespace alc
