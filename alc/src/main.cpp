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
#include <string>
#include <vector>

#include "animelogon/alcprotocol.h"
#include "animelogon/text.h"
#include "devconsole.h"
#include "json.h"
#include "parserlink.h"
#include "project.h"
#include "session.h"
#include "update.h"

using namespace alc;
namespace fs = std::filesystem;
namespace protocol = animelogon::alcprotocol;
using animelogon::Format;
using animelogon::FromUtf8;
using animelogon::ToUtf8;

namespace {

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
    std::wstring parser;             // --parser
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
    {L"pack", L"alc pack [<path>] [-o <out>] [--json]",
     L"Checks and packs the project into .alc\\build\\<name>.alcomp, .altheme or .alplugin, or <out>."},
    {L"files", L"alc files [<path>] [--json]",
     L"Prints the <files> element of a plugin's plugin.xml: every file in its folder with its size and SHA-256, to paste in."},
    {L"dev", L"alc dev [<path>] [--startup] [--display WxH] [--wallpaper <image>] [--user <name>] [<setting>=<value>...]",
     L"Runs the component on the desktop as the lock screen does, with its scripts, and loads it again on every save. In a terminal it "
     L"then takes the session's commands (help lists them there); quit or Ctrl+C ends it. From another terminal, alc dev <command> "
     L"gives one to the session running for the project there: feed, secret, call, listen, reload, shot or quit."},
    // The session's commands, as alc dev takes them from another terminal: alc help dev lists them
    // under alc dev, and they are not commands of their own.
    {L"dev feed", L"alc dev feed get [<key>] | set <key> <json|-> | remove <key> | samples",
     L"Reads or fills in the component's Feed, as the Component data page does."},
    {L"dev secret", L"alc dev secret <module> <value|-> | --clear", L"Fills in a token for one of its modules, kept in .alc\\dev."},
    {L"dev call", L"alc dev call <namespace> <action> [<text>|-]", L"Calls one of its actions and prints the answer."},
    {L"dev listen", L"alc dev listen <namespace> <event> [--once]", L"Prints each such event it sends, until Ctrl+C (or the first, --once)."},
    {L"dev reload", L"alc dev reload", L"Loads it again, as saving a file does."},
    {L"dev shot", L"alc dev shot [<out.png>]", L"Saves what its window shows (.alc\\build\\shot.png by default)."},
    {L"dev quit", L"alc dev quit", L"Ends the session, as closing its window does: its scripts get their on_stop."},
    {L"shot", L"alc shot [<path>] [-o <out.png>] [--seconds <n>] [--wait <n>] [--store <file.json>] and the options of dev",
     L"Runs the component unseen for a few seconds (3, or --seconds), and up to --wait more (15) until each <fetch>'s first request has "
     L"ended, then saves what it shows (.alc\\build\\shot.png by default)."},
    {L"app", L"alc app [<path>] [--app <animelogon.exe>]",
     L"Packs the project and opens it in the AnimeLogon app's sandbox (.alc\\app), as a person would import it."},
    {L"builtin", L"alc builtin [<id> [--lang <tag>]]",
     L"Lists the built-in components, or prints one's component.alc to start from: with --lang (en, ja, zh-Hant), its words in that "
     L"language alone."},
    {L"schema", L"alc schema", L"Prints, as JSON, what the installed AnimeLogon's formats take, for editors."},
    {L"lsp", L"alc lsp",
     L"Runs the installed AnimeLogon's language server on stdin and stdout, for an editor: problems as you type, completion, "
     L"descriptions, going to definitions, an outline."},
    {L"info", L"alc info [--json]", L"Says what alc found: AnimeLogon, its parser, the protocol, WebView2, the project, where updates come from."},
    {L"update", L"alc update [--mirror <https://...>]",
     L"Replaces alc with the newest release, from GitHub, or only from a mirror of the release alc-latest when one is given (--mirror, "
     L"or the ALC_MIRROR environment variable)."},
};

// A command under another (alc dev feed): listed only in its own command's help.
bool Under(const Help &h) { return wcschr(h.command, L' ') != nullptr; }

int ShowHelp(const std::wstring &command) {
    for (const Help &h : kHelp)
        if (command == h.command) {
            Print(L"usage: " + std::wstring(h.usage));
            Print(L"");
            Print(h.about);
            bool first = true;
            for (const Help &sub : kHelp)
                if (Under(sub) && std::wstring(sub.command).rfind(command + L" ", 0) == 0) {
                    if (first) Print(L"");
                    first = false;
                    Print(Format(L"  %s\n      %s", sub.usage, sub.about));
                }
            return kOk;
        }
    if (!command.empty()) {
        Complain(L"alc has no command \"" + command + L"\"; alc help lists them.");
        return kUsage;
    }
    Print(L"alc " ALC_VERSION L": develop AnimeLogon components, theme packages and plugins.");
    Print(L"");
    for (const Help &h : kHelp)
        if (!Under(h)) Print(Format(L"  %-12s %s", h.command, h.about));
    Print(L"");
    Print(L"alc help <command> says more. Every command can be given --parser <parser.exe>; alc uses the installed AnimeLogon's otherwise.");
    Print(L"First steps: alc info, then alc new my-component.");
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

int DevSessionCommand(const Args &a);
bool IsSessionCommand(const Args &a);

int DevCommand(Args a, bool shot) {
    if (!shot && IsSessionCommand(a)) return DevSessionCommand(a);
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
    // In a terminal, alc dev keeps it for the session's commands. With its output or its input
    // elsewhere (an editor's task, a script, an agent), it runs the session as it is, Ctrl+C ending it.
    if (!shot && !a.json) {
        const int ran = DevConsole(link.parser.path, Command(link, L"dev", args), p.root);
        if (ran >= 0) return ran;
    }
    return Pass(link, shot ? L"shot" : L"dev", args);
}

int AppCommand(Args a) {
    const std::wstring given = Take(&a.rest, L"--app");
    const Project p = ProjectOf(&a.rest);
    if (!a.rest.empty()) return ShowHelp(L"app"), kUsage;
    if (!NeedProject(p)) return kRefused;
    if (p.kind == ProjectKind::Plugin) {
        Complain(L"alc app opens components and theme packages. A plugin runs as SYSTEM and is installed only from the AnimeLogon app's "
                 L"Import > Plugin, with an administrator's approval: pack it with alc pack and import the .alplugin there.");
        return kRefused;
    }
    const Found app = FindApp(given);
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

// --- the running session (alc dev) ---------------------------------------------------------------

const Out kOut = {Print, Complain};

// Whether alc dev's first argument names one of the session's commands rather than a project's path
// (a folder called so is given as .\feed).
bool IsSessionCommand(const Args &a) {
    static const wchar_t *const kNames[] = {L"feed", L"secret", L"call", L"listen", L"reload", L"shot", L"quit"};
    if (a.rest.empty()) return false;
    for (const wchar_t *name : kNames)
        if (a.rest[0] == name) return true;
    return false;
}

int Listen(Session &s, std::vector<std::wstring> args, bool json) {
    const bool once = TakeFlag(&args, L"--once");
    if (args.size() != 2) return kUsage;
    if (int code = s.Ask(L"listen", ListenParams(args[0], args[1])); code != kOk) return code;
    for (;;) {
        std::string body;
        if (!s.client().Receive(&body, INFINITE)) {
            Complain(L"the session ended");
            return kOk;
        }
        std::wstring line;
        if (!EventLine(body, json, &line)) continue;
        Print(line);
        std::fflush(stdout);
        if (once) return kOk;
    }
}

// alc dev <command> from another terminal: the session's commands, as its console takes them, given
// to the session alc dev runs for the project here.
int DevSessionCommand(const Args &a) {
    const std::wstring command = a.rest[0];
    const std::vector<std::wstring> args(a.rest.begin() + 1, a.rest.end());
    const std::wstring help = L"dev " + command;
    const bool bare = command == L"reload" || command == L"quit";
    if ((bare && !args.empty()) || (command == L"shot" && args.size() > 1) || (!bare && command != L"shot" && args.empty()))
        return ShowHelp(help), kUsage;
    const fs::path root = FindProject(fs::current_path()).root;
    Session s;
    if (!s.Open(root, kOut)) return kRefused;
    int code = kOk;
    if (command == L"feed") {
        code = Feed(s, args, kOut, false);
    } else if (command == L"secret") {
        code = Secret(s, args, kOut, false);
    } else if (command == L"call") {
        code = Call(s, args, kOut, false);
    } else if (command == L"listen") {
        code = Listen(s, args, a.json);
    } else if (command == L"reload") {
        code = s.Ask(L"reload", L"{}");
    } else if (command == L"shot") {
        const fs::path out = args.empty() ? WorkFolder(root, L"build") / L"shot.png" : fs::absolute(args[0]);
        json::Value r;
        code = s.Ask(L"shot", L"{\"out\":" + JsonString(out.wstring()) + L"}", &r);
        if (code == kOk) Print(L"The picture is in " + r[L"out"].Str() + L".");
    } else {
        json::Value ignored;
        code = s.Ask(L"close", L"{}", &ignored);
    }
    if (code == kUsage) ShowHelp(help);
    return code;
}

// --- info and version ---------------------------------------------------------------------------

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

int Info(const Args &a) {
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
    a.json = TakeFlag(&all, L"--json");
    CleanUpAfterUpdate();
    if (all.empty()) return ShowHelp(L"");
    a.command = all[0];
    a.rest.assign(all.begin() + 1, all.end());
    const std::wstring &c = a.command;
    if (c == L"help" || c == L"--help" || c == L"-h") {
        std::wstring command;  // alc help dev feed: the command under alc dev
        for (const std::wstring &word : a.rest) command += (command.empty() ? L"" : L" ") + word;
        return ShowHelp(command);
    }
    if (c == L"--version" || c == L"version") return Version(a);
    if (c == L"info") return Info(a);
    if (c == L"new") return NewCommand(a);
    if (c == L"check") return CheckCommand(a);
    if (c == L"pack") return PackCommand(a);
    if (c == L"files") return FilesCommand(a);
    if (c == L"dev") return DevCommand(a, false);
    if (c == L"shot") return DevCommand(a, true);
    if (c == L"app") return AppCommand(a);
    if (c == L"update") {
        const std::wstring mirror = Take(&a.rest, L"--mirror");
        if (!a.rest.empty()) return ShowHelp(L"update"), kUsage;
        return Update(mirror);
    }
    if (c == L"lsp") {
        if (!a.rest.empty()) return ShowHelp(L"lsp"), kUsage;
        Link link;
        int code = kOk;
        if (!Linked(a, &link, &code)) return code;
        if (!link.hello.lsp) {
            Complain(L"The parser of AnimeLogon " + link.hello.animelogon + L" has no language server: update AnimeLogon to use it.");
            return kNoParser;
        }
        // The editor's pipes are the parser's: alc says nothing on stdout, and waits for it.
        return Pass(link, L"lsp", {});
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
