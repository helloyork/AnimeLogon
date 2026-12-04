// alc: the command line for developing AnimeLogon components, theme packages and plugins. It knows
// nothing of the formats itself: every check, pack, picture and preview is the work of the parser of the
// AnimeLogon installed on the machine (parser.exe), so that what alc accepts is what that AnimeLogon
// accepts. alc finds it, agrees on a protocol version with it (animelogon/alcprotocol.h), works out
// the project and its .alc work folder, and passes the work on.
//
// Exit codes: 0 done; 1 refused, or the parser's own refusal; 2 the command line; 3 no parser alc
// can work with (not installed, too old or too new).
#include <windows.h>

#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "animelogon/alcprotocol.h"
#include "animelogon/text.h"
#include "devpipe.h"
#include "json.h"
#include "parserlink.h"
#include "project.h"
#include "update.h"

using namespace alc;
namespace fs = std::filesystem;
namespace protocol = animelogon::alcprotocol;
using animelogon::Format;
using animelogon::FromUtf8;
using animelogon::ToUtf8;

namespace {

constexpr int kOk = 0, kRefused = 1, kUsage = 2, kNoParser = 3;

void Print(const std::wstring &line) { std::fwprintf(stdout, L"%s\n", line.c_str()); }
void Complain(const std::wstring &line) { std::fwprintf(stderr, L"%s\n", line.c_str()); }

const wchar_t *Arch() {
#if defined(_M_ARM64)
    return L"arm64";
#else
    return L"x64";
#endif
}

// --- the command line ---------------------------------------------------------------------------

struct Args {
    std::wstring command;
    std::vector<std::wstring> rest;  // after the command, without alc's own options
    std::wstring parser, app;        // --parser, --app
    bool json = false;
};

// The value after `name` in `rest`, taken out; empty when not there.
std::wstring Take(std::vector<std::wstring> *rest, const wchar_t *name, bool *found = nullptr) {
    for (size_t i = 0; i < rest->size(); ++i)
        if ((*rest)[i] == name && i + 1 < rest->size()) {
            const std::wstring value = (*rest)[i + 1];
            rest->erase(rest->begin() + (ptrdiff_t)i, rest->begin() + (ptrdiff_t)i + 2);
            if (found) *found = true;
            return value;
        }
    return L"";
}

bool TakeFlag(std::vector<std::wstring> *rest, const wchar_t *name) {
    for (size_t i = 0; i < rest->size(); ++i)
        if ((*rest)[i] == name) {
            rest->erase(rest->begin() + (ptrdiff_t)i);
            return true;
        }
    return false;
}

// The first argument that is not an option, taken out: a project's path.
std::wstring TakePath(std::vector<std::wstring> *rest) {
    for (size_t i = 0; i < rest->size(); ++i) {
        const std::wstring &a = (*rest)[i];
        if (a.empty() || a[0] == L'-' || a.find(L'=') != std::wstring::npos) continue;
        // An option's value is not a path.
        if (i > 0 && (*rest)[i - 1].size() > 2 && (*rest)[i - 1][0] == L'-' && (*rest)[i - 1] != L"--startup") continue;
        const std::wstring path = a;
        rest->erase(rest->begin() + (ptrdiff_t)i);
        return path;
    }
    return L"";
}

// What is piped in. Windows PowerShell puts a byte-order mark before what it pipes to a program, and
// may send UTF-16: both are read as the text they carry.
std::wstring Stdin() {
    _setmode(_fileno(stdin), _O_BINARY);
    std::string bytes((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
    if (bytes.size() >= 2 && (uint8_t)bytes[0] == 0xFF && (uint8_t)bytes[1] == 0xFE)
        return std::wstring(reinterpret_cast<const wchar_t *>(bytes.data() + 2), (bytes.size() - 2) / 2);
    if (bytes.size() >= 3 && (uint8_t)bytes[0] == 0xEF && (uint8_t)bytes[1] == 0xBB && (uint8_t)bytes[2] == 0xBF) bytes.erase(0, 3);
    return FromUtf8(bytes);
}

// --- help ---------------------------------------------------------------------------------------

struct Help {
    const wchar_t *command, *usage, *about;
};
const Help kHelp[] = {
    {L"new", L"alc new <name> [--template <template>]",
     L"Makes the folder <name> from a template (alc templates lists them; minimal by default) and a .gitignore that leaves out .alc/."},
    {L"templates", L"alc templates", L"Lists the templates the installed AnimeLogon offers."},
    {L"check", L"alc check [<path>...] [--json]",
     L"Checks the project (the folder with component.alc, theme.xml or plugin.xml, here or above), or each path, as AnimeLogon's import "
     L"does."},
    {L"pack", L"alc pack [<path>] [-o <out>]",
     L"Checks and packs the project into .alc\\build\\<name>.alcomp, .altheme or .alplugin, or <out>."},
    {L"files", L"alc files [<path>] [--json]",
     L"Prints the <files> element of a plugin's plugin.xml: every file in its folder with its size and SHA-256, to paste in."},
    {L"dev", L"alc dev [<path>] [--startup] [--display WxH] [--wallpaper <image>] [--user <name>] [<setting>=<value>...]",
     L"Runs the component on the desktop as the lock screen does, with its scripts, and loads it again on every save. Ctrl+C ends it."},
    {L"shot", L"alc shot [<path>] [-o <out.png>] [--seconds <n>] [--wait <n>] [--store <file.json>] and the options of dev",
     L"Runs the component unseen for a few seconds (3, or --seconds), and up to --wait more (15) until each <fetch>'s first request has "
     L"ended, then saves what it shows (.alc\\build\\shot.png by default)."},
    {L"app", L"alc app [<path>]", L"Packs the project and opens it in the AnimeLogon app's sandbox (.alc\\app), as a person would import it."},
    {L"feed", L"alc feed get [<key>] | set <key> <json|-> | remove <key> | samples",
     L"Reads or fills in the Feed of the component alc dev is running, as the Component data page does."},
    {L"secret", L"alc secret <module> <value|-> | --clear", L"Fills in a token for the component alc dev is running, kept in .alc\\dev."},
    {L"call", L"alc call <namespace> <action> [<text>|-]", L"Calls an action of the component alc dev is running and prints its answer."},
    {L"listen", L"alc listen <namespace> <event> [--once]", L"Prints each event the component alc dev is running sends."},
    {L"builtin", L"alc builtin [<id>]", L"Lists the built-in components, or prints one's component.alc to start from."},
    {L"schema", L"alc schema", L"Prints, as JSON, what the installed AnimeLogon's formats take, for editors."},
    {L"doctor", L"alc doctor [--json]", L"Says what alc found: AnimeLogon, its parser, the protocol, WebView2, the project."},
    {L"update", L"alc update [--mirror <https://...>]",
     L"Replaces alc with the newest release, from GitHub, or only from a mirror of the release alc-latest when one is given (--mirror, "
     L"or the ALC_MIRROR environment variable)."},
};

int ShowHelp(const std::wstring &command) {
    for (const Help &h : kHelp)
        if (command == h.command) {
            Print(L"usage: " + std::wstring(h.usage));
            Print(L"");
            Print(h.about);
            return kOk;
        }
    if (!command.empty()) {
        Complain(L"alc has no command \"" + command + L"\"; alc help lists them.");
        return kUsage;
    }
    Print(L"alc " ALC_VERSION L": develop AnimeLogon components, theme packages and plugins.");
    Print(L"");
    for (const Help &h : kHelp) Print(Format(L"  %-12s %s", h.command, h.about));
    Print(L"");
    Print(L"alc help <command> says more. Every command can be given --parser <parser.exe>; alc uses the installed AnimeLogon's otherwise.");
    Print(L"First steps: alc doctor, then alc new my-component.");
    return kOk;
}

// --- the parser ---------------------------------------------------------------------------------

// The parser at an agreed version, or the exit code for why there is none (said already).
bool Linked(const Args &a, Link *link, int *code) {
    *link = Connect(a.parser);
    if (link->ok()) return true;
    Complain(link->problem);
    *code = kNoParser;
    return false;
}

int Pass(const Link &link, const std::wstring &command, std::vector<std::wstring> arguments) {
    std::wstring why;
    const int code = Run(link.parser.path, Command(link, command, std::move(arguments)), &why);
    if (code < 0) {
        Complain(why);
        return kNoParser;
    }
    return code;
}

// The project a command works on: the path given, or the folder alc runs in.
Project ProjectOf(std::vector<std::wstring> *rest) {
    const std::wstring given = TakePath(rest);
    return FindProject(given.empty() ? fs::current_path() : fs::path(given));
}

bool NeedProject(const Project &p) {
    if (p.kind != ProjectKind::None) return true;
    Complain(p.root.wstring() + L" holds none of component.alc, theme.xml and plugin.xml, nor does any folder above it (alc new makes a "
                                L"component or a theme package).");
    return false;
}

// What a project is packed into.
const wchar_t *PackageExtension(ProjectKind kind) {
    switch (kind) {
        case ProjectKind::Component: return L".alcomp";
        case ProjectKind::Plugin: return L".alplugin";
        default: return L".altheme";
    }
}

// Whether `path`, as given to alc check, is a plugin: an .alplugin, a plugin.xml, or a plugin's folder.
bool IsPluginPath(const fs::path &path) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) {
        const Project p = FindProject(path);
        return p.kind == ProjectKind::Plugin && fs::equivalent(p.root, path, ec);
    }
    const std::wstring name = path.filename().wstring();
    return _wcsicmp(name.c_str(), L"plugin.xml") == 0 || _wcsicmp(path.extension().c_str(), L".alplugin") == 0;
}

// Parsers of AnimeLogon 1.1.0 read no plugins: said in words, rather than as their refusal of a folder
// that holds neither component.alc nor theme.xml.
bool NeedPlugins(const Link &link, int *code) {
    if (link.hello.plugins) return true;
    Complain(L"The parser of AnimeLogon " + link.hello.animelogon + L" reads no plugins: update AnimeLogon to check and pack them.");
    *code = kNoParser;
    return false;
}

// --- the commands -------------------------------------------------------------------------------

int NewCommand(Args a) {
    std::wstring templateName = Take(&a.rest, L"--template");
    if (templateName.empty()) templateName = L"minimal";
    if (a.rest.size() != 1) return ShowHelp(L"new"), kUsage;
    const fs::path folder = fs::absolute(a.rest[0]);
    std::error_code ec;
    if (fs::exists(folder, ec) && !fs::is_empty(folder, ec)) {
        Complain(folder.wstring() + L" is there already, and not empty.");
        return kRefused;
    }
    Link link;
    int code = kOk;
    if (!Linked(a, &link, &code)) return code;
    code = Pass(link, L"template", {templateName, folder.wstring()});
    if (code != kOk) return code;
    IgnoreWorkFolder(folder);
    Print(L"");
    Print(L"Next: cd " + Quote(folder.filename().wstring()) + L", then alc dev to see it, alc check, and alc pack to share it.");
    return kOk;
}

int CheckCommand(Args a) {
    Link link;
    int code = kOk;
    if (!Linked(a, &link, &code)) return code;
    std::vector<std::wstring> paths;
    for (const std::wstring &r : a.rest)
        if (!r.empty() && r[0] == L'-') return ShowHelp(L"check"), kUsage;
    for (const std::wstring &r : a.rest) paths.push_back(r);
    if (paths.empty()) {
        const Project p = FindProject(fs::current_path());
        if (!NeedProject(p)) return kRefused;
        paths.push_back(p.root.wstring());
    }
    for (const std::wstring &path : paths)
        if (IsPluginPath(path) && !NeedPlugins(link, &code)) return code;
    if (a.json) paths.push_back(L"--json");
    return Pass(link, L"check", paths);
}

int PackCommand(Args a) {
    const std::wstring out = Take(&a.rest, L"-o");
    const Project p = ProjectOf(&a.rest);
    if (!a.rest.empty()) return ShowHelp(L"pack"), kUsage;
    if (!NeedProject(p)) return kRefused;
    Link link;
    int code = kOk;
    if (!Linked(a, &link, &code)) return code;
    if (p.kind == ProjectKind::Plugin && !NeedPlugins(link, &code)) return code;
    const fs::path to = out.empty() ? WorkFolder(p.root, L"build") / (p.root.filename().wstring() + PackageExtension(p.kind)) : fs::absolute(out);
    std::vector<std::wstring> args = {p.root.wstring(), to.wstring()};
    if (a.json) args.push_back(L"--json");
    return Pass(link, L"pack", args);
}

int FilesCommand(Args a) {
    const Project p = ProjectOf(&a.rest);
    if (!a.rest.empty()) return ShowHelp(L"files"), kUsage;
    if (!NeedProject(p)) return kRefused;
    if (p.kind != ProjectKind::Plugin) {
        Complain(L"alc files lists a plugin's files (a folder with plugin.xml); " + p.root.wstring() + L" is not one.");
        return kRefused;
    }
    Link link;
    int code = kOk;
    if (!Linked(a, &link, &code)) return code;
    if (!NeedPlugins(link, &code)) return code;
    std::vector<std::wstring> args = {p.root.wstring()};
    if (a.json) args.push_back(L"--json");
    return Pass(link, L"files", args);
}

int DevCommand(Args a, bool shot) {
    const std::wstring out = shot ? Take(&a.rest, L"-o") : L"";
    const Project p = ProjectOf(&a.rest);
    if (!NeedProject(p)) return kRefused;
    if (p.kind != ProjectKind::Component) {
        Complain(L"alc " + std::wstring(shot ? L"shot" : L"dev") + L" runs a format 2 component (a folder with component.alc).");
        return kRefused;
    }
    Link link;
    int code = kOk;
    if (!Linked(a, &link, &code)) return code;
    std::vector<std::wstring> args = {p.root.wstring()};
    if (shot) args.push_back(out.empty() ? (WorkFolder(p.root, L"build") / L"shot.png").wstring() : fs::absolute(out).wstring());
    args.push_back(L"--scratch");
    args.push_back(WorkFolder(p.root, shot ? L"shot" : L"dev").wstring());
    args.insert(args.end(), a.rest.begin(), a.rest.end());
    if (a.json) args.push_back(L"--json");
    return Pass(link, shot ? L"shot" : L"dev", args);
}

int AppCommand(Args a) {
    const Project p = ProjectOf(&a.rest);
    if (!a.rest.empty()) return ShowHelp(L"app"), kUsage;
    if (!NeedProject(p)) return kRefused;
    if (p.kind == ProjectKind::Plugin) {
        Complain(L"alc app opens components and theme packages. A plugin runs as SYSTEM and is installed only from the AnimeLogon app's "
                 L"Import > Plugin, with an administrator's approval: pack it with alc pack and import the .alplugin there.");
        return kRefused;
    }
    const Found app = FindApp(a.app);
    if (app.path.empty()) {
        Complain(L"AnimeLogon is not installed: alc app opens the package in its app. Set ALC_APP to an animelogon.exe to use another.");
        return kNoParser;
    }
    Link link;
    int code = kOk;
    if (!Linked(a, &link, &code)) return code;
    const fs::path package = WorkFolder(p.root, L"build") / (p.root.filename().wstring() + PackageExtension(p.kind));
    code = Pass(link, L"pack", {p.root.wstring(), package.wstring()});
    if (code != kOk) return code;
    // The app's sandbox: its own themes, components and settings, imports without administrator
    // approval, nothing the lock screen uses. An app already open on it takes the file.
    const fs::path sandbox = WorkFolder(p.root, L"app");
    std::wstring why;
    if (!Start(app.path, {L"--sandbox", sandbox.wstring(), package.wstring()}, &why)) {
        Complain(why);
        return kRefused;
    }
    Print(L"Opened " + package.filename().wstring() + L" in the AnimeLogon app's sandbox (" + sandbox.wstring() + L").");
    return kOk;
}

// --- the session's pipe -------------------------------------------------------------------------

// One request to the session alc dev runs for the project, and its answer.
struct Session {
    animelogon::devtool::PipeClient client;
    fs::path root;
    int next = 0;

    bool Open(const Project &p) {
        root = p.root;
        bool foreign = false;
        if (client.Connect(animelogon::devtool::PipeName(p.root.wstring()), 3000, &foreign)) return true;
        if (foreign)
            Complain(L"The alc dev pipe for " + p.root.wstring() +
                     L" is held by a program of another account; nothing was sent to it. Close that program, then run alc dev again.");
        else
            Complain(L"No alc dev session is running for " + p.root.wstring() + L": run alc dev first.");
        return false;
    }
    int Send(const std::wstring &method, const std::wstring &params) {
        const int id = ++next;
        json::Writer head;
        head.String(method);
        client.Send(ToUtf8(Format(L"{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":", id) + head.text() + L",\"params\":" + params + L"}"));
        return id;
    }
    // The answer to request `id`; false with the session's words when it refused.
    bool Answer(int id, json::Value *result, std::wstring *why) {
        for (;;) {
            std::string body;
            json::Value m;
            if (!client.Receive(&body, INFINITE) || !json::Parse(FromUtf8(body), &m)) {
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
    int Ask(const std::wstring &method, const std::wstring &params, json::Value *result = nullptr) {
        json::Value r;
        std::wstring why;
        if (Answer(Send(method, params), &r, &why)) {
            if (result) *result = r;
            return kOk;
        }
        Complain(why);
        return kRefused;
    }
};

std::wstring JsonString(const std::wstring &s) {
    json::Writer w;
    w.String(s);
    return w.text();
}

// A value written in JSON, from the command line or from stdin ("-").
bool JsonArgument(const std::wstring &given, std::wstring *json) {
    *json = given == L"-" ? Stdin() : given;
    json::Value v;
    if (json::Parse(*json, &v)) return true;
    Complain(L"not JSON: " + *json);
    return false;
}

std::wstring Dump(const json::Value &v);
std::wstring DumpInto(const json::Value &v, json::Writer *w) {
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
    return w->text();
}
std::wstring Dump(const json::Value &v) {
    json::Writer w;
    return DumpInto(v, &w);
}

int FeedCommand(Args a) {
    if (a.rest.empty()) return ShowHelp(L"feed"), kUsage;
    const std::wstring verb = a.rest[0];
    a.rest.erase(a.rest.begin());
    Session s;
    if (!s.Open(FindProject(fs::current_path()))) return kRefused;
    if (verb == L"get" && a.rest.size() <= 1) {
        json::Value r;
        if (int code = s.Ask(L"feed.get", L"{}", &r); code != kOk) return code;
        Print(Dump(a.rest.empty() ? r[L"feed"] : r[L"feed"][a.rest[0]]));
        return kOk;
    }
    if (verb == L"set" && a.rest.size() == 2) {
        std::wstring value;
        if (!JsonArgument(a.rest[1], &value)) return kUsage;
        return s.Ask(L"feed.set", L"{\"key\":" + JsonString(a.rest[0]) + L",\"json\":" + value + L"}");
    }
    if (verb == L"remove" && a.rest.size() == 1) return s.Ask(L"feed.set", L"{\"key\":" + JsonString(a.rest[0]) + L",\"json\":null}");
    if (verb == L"samples" && a.rest.empty()) return s.Ask(L"feed.samples", L"{}");
    return ShowHelp(L"feed"), kUsage;
}

int SecretCommand(Args a) {
    const bool clear = TakeFlag(&a.rest, L"--clear");
    if (a.rest.size() != (clear ? 1u : 2u)) return ShowHelp(L"secret"), kUsage;
    std::wstring value = clear ? L"" : a.rest[1] == L"-" ? Stdin() : a.rest[1];
    while (!value.empty() && (value.back() == L'\n' || value.back() == L'\r')) value.pop_back();
    Session s;
    if (!s.Open(FindProject(fs::current_path()))) return kRefused;
    return s.Ask(L"secret.set", L"{\"module\":" + JsonString(a.rest[0]) + L",\"value\":" + JsonString(value) + L"}");
}

int CallCommand(Args a) {
    if (a.rest.size() < 2 || a.rest.size() > 3) return ShowHelp(L"call"), kUsage;
    const std::wstring text = a.rest.size() == 3 ? (a.rest[2] == L"-" ? Stdin() : a.rest[2]) : L"";
    Session s;
    if (!s.Open(FindProject(fs::current_path()))) return kRefused;
    json::Value r;
    const int code = s.Ask(L"call", L"{\"namespace\":" + JsonString(a.rest[0]) + L",\"action\":" + JsonString(a.rest[1]) +
                                        L",\"text\":" + JsonString(text) + L"}",
                           &r);
    if (code != kOk) return code;
    // What the backend answered, as animelogon.exe call prints it: its text, or its JSON.
    json::Value answer;
    const std::wstring said = r[L"answer"].Str();
    Print(json::Parse(said, &answer) && answer.IsString() ? answer.Str() : said);
    return kOk;
}

int ListenCommand(Args a) {
    const bool once = TakeFlag(&a.rest, L"--once");
    if (a.rest.size() != 2) return ShowHelp(L"listen"), kUsage;
    Session s;
    if (!s.Open(FindProject(fs::current_path()))) return kRefused;
    if (int code = s.Ask(L"listen", L"{\"namespace\":" + JsonString(a.rest[0]) + L",\"event\":" + JsonString(a.rest[1]) + L"}");
        code != kOk)
        return code;
    for (;;) {
        std::string body;
        json::Value m;
        if (!s.client.Receive(&body, INFINITE) || !json::Parse(FromUtf8(body), &m)) {
            Complain(L"the session ended");
            return kOk;
        }
        if (m[L"method"].Str() != L"event") continue;
        Print(a.json ? Dump(m[L"params"]) : m[L"params"][L"text"].Str());
        std::fflush(stdout);
        if (once) return kOk;
    }
}

// --- doctor and version -------------------------------------------------------------------------

std::wstring WebView2Version() {
    const wchar_t *const keys[] = {L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
                                   L"SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"};
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER})
        for (const wchar_t *key : keys) {
            wchar_t value[64]{};
            DWORD size = sizeof(value);
            if (RegGetValueW(root, key, L"pv", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS && value[0] && wcscmp(value, L"0.0.0.0"))
                return value;
        }
    return L"";
}

int Doctor(const Args &a) {
    const Link link = Connect(a.parser);
    const std::wstring dir = InstallDir();
    const std::wstring webview = WebView2Version();
    const Project p = FindProject(fs::current_path());
    bool mirror = false;
    std::wstring mirrorProblem;
    const std::wstring updates = UpdateSource(L"", &mirror, &mirrorProblem);
    const wchar_t *kind = p.kind == ProjectKind::Component ? L"component"
                          : p.kind == ProjectKind::Theme   ? L"theme"
                          : p.kind == ProjectKind::Plugin  ? L"plugin"
                                                           : L"none";
    if (a.json) {
        json::Writer w;
        w.BeginObject().Member(L"alc", ALC_VERSION).Member(L"arch", Arch());
        w.Key(L"protocol").BeginObject().Member(L"oldest", protocol::kAlcOldest).Member(L"newest", protocol::kAlcNewest).EndObject();
        w.Key(L"animelogon").BeginObject().Member(L"installed", !dir.empty()).Member(L"folder", dir).Member(L"version", link.parser.version).EndObject();
        w.Key(L"parser").BeginObject().Member(L"path", link.parser.path.wstring()).Member(L"from", link.parser.from);
        w.Member(L"animelogon", link.hello.animelogon).Member(L"oldest", link.hello.oldest).Member(L"newest", link.hello.newest);
        w.Member(L"protocol", link.protocol).Member(L"problem", link.problem).EndObject();
        w.Key(L"webview2").BeginObject().Member(L"version", webview).EndObject();
        w.Key(L"update").BeginObject().Member(L"from", updates).Member(L"mirror", mirror).Member(L"problem", mirrorProblem).EndObject();
        w.Key(L"project").BeginObject().Member(L"root", p.root.wstring()).Member(L"kind", kind).EndObject();
        w.Member(L"ok", link.ok()).EndObject();
        Print(w.text());
        return link.ok() ? kOk : kNoParser;
    }
    Print(Format(L"alc %s (%s), protocol %d to %d", ALC_VERSION, Arch(), protocol::kAlcOldest, protocol::kAlcNewest));
    Print(dir.empty() ? L"AnimeLogon: not installed" : L"AnimeLogon: " + (link.parser.version.empty() ? L"?" : link.parser.version) + L" in " + dir);
    if (link.ok()) {
        Print(L"parser: " + link.parser.path.wstring() + L" (from " + link.parser.from + L"), AnimeLogon " + link.hello.animelogon +
              Format(L", protocol %d to %d: using %d", link.hello.oldest, link.hello.newest, link.protocol));
    } else {
        Print(L"parser: " + link.problem);
    }
    Print(webview.empty() ? L"WebView2 runtime: not found; alc dev shows no panel without it (https://developer.microsoft.com/microsoft-edge/webview2/)"
                          : L"WebView2 runtime: " + webview);
    Print(L"project: " + p.root.wstring() + L" (" + kind + L")");
    Print(L"alc update: " + (updates.empty() ? mirrorProblem : (mirror ? L"from the mirror " : L"from ") + updates));
    return link.ok() ? kOk : kNoParser;
}

int Version(const Args &a) {
    Print(Format(L"alc %s (%s)", ALC_VERSION, Arch()));
    const Link link = Connect(a.parser);
    Print(link.ok() ? L"parser: AnimeLogon " + link.hello.animelogon + L" (" + link.parser.path.wstring() + L")" : L"parser: " + link.problem);
    return kOk;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    Args a;
    std::vector<std::wstring> all(argv + 1, argv + argc);
    a.parser = Take(&all, L"--parser");
    a.app = Take(&all, L"--app");
    a.json = TakeFlag(&all, L"--json");
    CleanUpAfterUpdate();
    if (all.empty()) return ShowHelp(L"");
    a.command = all[0];
    a.rest.assign(all.begin() + 1, all.end());
    const std::wstring &c = a.command;
    if (c == L"help" || c == L"--help" || c == L"-h") return ShowHelp(a.rest.empty() ? L"" : a.rest[0]);
    if (c == L"--version" || c == L"version") return Version(a);
    if (c == L"doctor") return Doctor(a);
    if (c == L"new") return NewCommand(a);
    if (c == L"check") return CheckCommand(a);
    if (c == L"pack") return PackCommand(a);
    if (c == L"files") return FilesCommand(a);
    if (c == L"dev") return DevCommand(a, false);
    if (c == L"shot") return DevCommand(a, true);
    if (c == L"app") return AppCommand(a);
    if (c == L"feed") return FeedCommand(a);
    if (c == L"secret") return SecretCommand(a);
    if (c == L"call") return CallCommand(a);
    if (c == L"listen") return ListenCommand(a);
    if (c == L"update") {
        const std::wstring mirror = Take(&a.rest, L"--mirror");
        if (!a.rest.empty()) return ShowHelp(L"update"), kUsage;
        return Update(mirror);
    }
    if (c == L"templates" || c == L"builtin" || c == L"schema") {
        Link link;
        int code = kOk;
        if (!Linked(a, &link, &code)) return code;
        if (a.json) a.rest.push_back(L"--json");
        return Pass(link, c, a.rest);
    }
    return ShowHelp(c);
}
