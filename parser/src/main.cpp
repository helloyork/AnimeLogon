// parser: AnimeLogon's readers of components and theme packages, for alc and for anyone at a
// terminal. Every command takes --json, for what alc reads, and --protocol <n>, the protocol version
// alc agreed with `parser hello` (alcprotocol.h). Without --json what is printed is for a person.
//
//   parser hello
//       The protocol versions this parser speaks, the AnimeLogon it belongs to, the formats it reads
//       and the folder its programs are in.
//   parser check <path>...
//       Checks each path as the settings app's importer reads it: a format 1 component (.xml), a
//       format 2 component (its folder, its component.alc, or an .alcomp), a theme package (its
//       folder, its theme.xml, or an .altheme), or a plugin (its folder, its plugin.xml, or an
//       .alplugin). In a folder, what begins with a dot is passed over.
//   parser pack <folder> <out.alcomp | out.altheme | out.alplugin>
//       Checks a format 2 component's, a theme package's or a plugin's folder and packs it: the same
//       folder always gives the same bytes.
//   parser files <plugin folder>
//       The <files> element of the folder's plugin.xml: every file but plugin.xml, each with its
//       size and SHA-256, to paste in.
//   parser builtin [<id> [--lang <tag>] | --check]
//       Lists the built-in components, prints one's component.alc to start from, or checks them all.
//   parser schema
//       What an editor needs to know of the formats, as JSON.
//   parser reference [--css] [--check] <file>
//       Writes the component skill's attribute reference (with --css, its CSS reference), or checks
//       that <file> is the one generated now, line endings aside.
//   parser templates
//   parser template <name> <folder>
//       Lists the templates a new project starts from, or writes one into a folder.
//   parser dev <folder> [--scratch <dir>] [--startup] [--display WxH] [--wallpaper <image>]
//              [--user <name>] [<setting>=<value>...]
//       A development session (dev.cpp): the component drawn as the lock screen draws it, its
//       scripts in the lock screen's sandboxes, a panel beside it, and a control pipe for alc
//       (devpipe.h). It keeps its work in <folder>\.alc\dev unless --scratch says otherwise. A
//       <picture> setting takes an image file, <setting>=<image>, decoded here as the settings app
//       decodes a picture chosen (files.h).
//   parser lsp
//       The language server for an editor, on stdin and stdout (lsp.h); alc lsp starts it.
//   parser shot <folder> <out.png> [--seconds <n>] [--wait <n>] [--store <file.json>] [the options of dev]
//       The same session unseen, for a few seconds, then a picture of it (in <folder>\.alc\shot). A
//       component with <fetch>es is given up to --wait seconds more (15 by default) for the first
//       request of each to end, so that the picture shows what they brought.
//
// Exit codes: 0 done and accepted; 1 something was refused or differs, and what is said; 2 the
// command line is not one the parser takes; 4 the parser does not speak the protocol version asked.
#include <windows.h>

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "animelogon/alcprotocol.h"
#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/text.h"
#include "animelogon/version.h"
#include "checker.h"
#include "dev.h"
#include "json.h"
#include "lsp.h"
#include "output.h"

using namespace animelogon;
using namespace animelogon::checker;
namespace fs = std::filesystem;
namespace protocol = animelogon::alcprotocol;

namespace {

// The resources docs.rc.in builds in.
constexpr int kReferenceResource = 102, kCssReferenceResource = 103;

void Print(const std::wstring &line) { std::fwprintf(stdout, L"%s\n", line.c_str()); }

// --- what is printed --------------------------------------------------------------------------

void PrintDiagnostics(const Result &r) {
    for (const std::wstring &line : Lines(r, false)) Print(line);
}

void PrintResult(const Result &r) {
    for (const std::wstring &line : Lines(r)) Print(line);
}

void StringOrNull(json::Writer *w, std::wstring_view key, const std::wstring &value) {
    if (value.empty()) w->Key(key).Null();
    else w->Member(key, value);
}

void PrintJson(const json::Writer &w) { std::fwprintf(stdout, L"%s\n", w.text().c_str()); }

bool AllOk(const std::vector<Result> &results) {
    for (const Result &r : results)
        if (!r.ok()) return false;
    return true;
}

// --- the commands -----------------------------------------------------------------------------

struct Options {
    bool json = false;
    std::vector<std::wstring> args;  // after the command, without --json and --protocol
};

int Usage() {
    std::fwprintf(stderr,
                  L"usage: parser hello\n"
                  L"       parser check <path>...\n"
                  L"       parser pack <folder> <out.alcomp | out.altheme | out.alplugin>\n"
                  L"       parser files <plugin folder>\n"
                  L"       parser builtin [<id> [--lang <tag>] | --check]\n"
                  L"       parser schema\n"
                  L"       parser reference [--css] [--check] <file>\n"
                  L"       parser templates\n"
                  L"       parser template <name> <folder>\n"
                  L"       parser dev <folder> [--scratch <dir>] [--startup] [--display WxH] [--wallpaper <image>] [--user <name>]\n"
                  L"                  [<setting>=<value>...]  (a <picture> setting takes an image file)\n"
                  L"       parser shot <folder> <out.png> [--seconds <n>] [--wait <n>] [--store <file.json>] and the options of dev\n"
                  L"       parser lsp\n"
                  L"Every command takes --json, and --protocol <n> for the version alc agreed.\n");
    return protocol::kExitUsage;
}

// parser dev and parser shot: a session (dev.cpp). Without --scratch the session keeps its work in
// the folder's .alc\dev (a picture's in .alc\shot), as alc does.
int DevCommand(const Options &o, bool shot) {
    devtool::DevArgs a;
    a.json = o.json;
    std::vector<std::wstring> positional;
    for (size_t i = 0; i < o.args.size(); ++i) {
        const std::wstring &arg = o.args[i];
        const bool more = i + 1 < o.args.size();
        if (arg == L"--startup") {
            a.startup = true;
        } else if (arg == L"--display" && more) {
            if (swscanf_s(o.args[++i].c_str(), L"%ux%u", &a.width, &a.height) != 2 || a.width < 320 || a.height < 240 || a.width > 7680 ||
                a.height > 4320)
                return Usage();
        } else if ((arg == L"--wallpaper" || arg == L"--background") && more) {
            a.wallpaper = o.args[++i];
        } else if (arg == L"--scratch" && more) {
            a.scratch = o.args[++i];
        } else if (arg == L"--user" && more) {
            a.user = o.args[++i];
        } else if (shot && arg == L"--seconds" && more) {
            a.seconds = std::wcstod(o.args[++i].c_str(), nullptr);
            if (!(a.seconds >= 0 && a.seconds <= 3600)) return Usage();
        } else if (shot && arg == L"--store" && more) {
            a.store = o.args[++i];
        } else if (shot && arg == L"--wait" && more) {
            a.wait = std::wcstod(o.args[++i].c_str(), nullptr);
            if (!(a.wait >= 0 && a.wait <= 600)) return Usage();
        } else if (!arg.empty() && arg[0] == L'-') {
            return Usage();
        } else if (arg.find(L'=') != std::wstring::npos && positional.size() >= (shot ? 2u : 1u)) {
            const size_t eq = arg.find(L'=');
            a.values[arg.substr(0, eq)] = arg.substr(eq + 1);
        } else {
            positional.push_back(arg);
        }
    }
    if (positional.size() != (shot ? 2u : 1u)) return Usage();
    a.folder = fs::absolute(positional[0]).wstring();
    if (fs::path(a.folder).filename() == L"component.alc") a.folder = fs::path(a.folder).parent_path().wstring();
    if (shot) a.shot = fs::absolute(positional[1]).wstring();
    if (a.scratch.empty()) a.scratch = (fs::path(a.folder) / L".alc" / (shot ? L"shot" : L"dev")).wstring();
    return devtool::RunDev(a);
}

const wchar_t *Arch() {
#if defined(_M_ARM64)
    return L"arm64";
#else
    return L"x64";
#endif
}

int Hello(const Options &o) {
    if (!o.args.empty()) return Usage();
    const std::wstring version = FromUtf8(ANIMELOGON_VERSION);
    const std::wstring programs = paths::ModuleDir();
    if (o.json) {
        json::Writer w;
        w.BeginObject();
        w.Key(L"protocol").BeginObject().Member(L"oldest", protocol::kParserOldest).Member(L"newest", protocol::kParserNewest).EndObject();
        w.Member(L"animelogon", version).Member(L"build", ANIMELOGON_BUILD).Member(L"arch", Arch());
        w.Key(L"formats").BeginObject();
        w.Key(L"component").BeginArray().Int(1).Int(2).EndArray();
        w.Key(L"theme").BeginArray().Int(1).EndArray();
        // The plugin contract this AnimeLogon speaks; a parser without this member reads no plugins.
        w.Key(L"plugin").BeginArray().Int(plugin::kContract).EndArray();
        w.EndObject();
        // A parser without this member has no language server (parser lsp).
        w.Member(L"lsp", true);
        w.Member(L"programs", programs);
        w.EndObject();
        PrintJson(w);
        return protocol::kExitOk;
    }
    Print(L"AnimeLogon " + version + Format(L" (build %d), %s", ANIMELOGON_BUILD, Arch()));
    Print(Format(L"alc protocol %d to %d", protocol::kParserOldest, protocol::kParserNewest));
    Print(Format(L"reads components of formats 1 and 2, theme packages of formats 1 to 3 and plugins of contract %d", plugin::kContract));
    Print(L"programs in " + programs);
    return protocol::kExitOk;
}

int CheckCommand(const Options &o) {
    if (o.args.empty()) return Usage();
    std::vector<Result> results;
    for (const std::wstring &path : o.args) results.push_back(Check(path));
    const bool ok = AllOk(results);
    if (o.json) {
        json::Writer w;
        w.BeginObject().Member(L"ok", ok).Key(L"items").BeginArray();
        for (const Result &r : results) WriteResult(&w, r);
        w.EndArray().EndObject();
        PrintJson(w);
    } else {
        for (const Result &r : results) PrintResult(r);
    }
    return ok ? protocol::kExitOk : protocol::kExitRefused;
}

int PackCommand(const Options &o) {
    if (o.args.size() != 2) return Usage();
    const std::wstring out = fs::absolute(o.args[1]).wstring();
    const Result r = Pack(o.args[0], out);
    if (o.json) {
        json::Writer w;
        w.BeginObject().Member(L"ok", r.ok());
        StringOrNull(&w, L"out", r.ok() ? out : L"");
        w.Key(L"item");
        WriteResult(&w, r);
        w.EndObject();
        PrintJson(w);
    } else {
        PrintDiagnostics(r);
        if (r.ok()) Print(out + L": packed, " + r.summary);
    }
    return r.ok() ? protocol::kExitOk : protocol::kExitRefused;
}

int FilesCommand(const Options &o) {
    if (o.args.size() != 1) return Usage();
    std::vector<PluginFile> files;
    std::wstring why;
    const bool ok = PluginFiles(o.args[0], &files, &why);
    if (o.json) {
        json::Writer w;
        w.BeginObject().Member(L"ok", ok);
        StringOrNull(&w, L"error", why);
        w.Key(L"files").BeginArray();
        for (const PluginFile &f : files)
            w.BeginObject().Member(L"path", FromUtf8(f.path)).Key(L"bytes").Int((long long)f.bytes).Member(L"sha256", f.sha256).EndObject();
        w.EndArray();
        StringOrNull(&w, L"xml", ok ? FilesElement(files) : L"");
        w.EndObject();
        PrintJson(w);
    } else if (ok) {
        std::fwprintf(stdout, L"%s", FilesElement(files).c_str());
    } else {
        Print(why);
    }
    return ok ? protocol::kExitOk : protocol::kExitRefused;
}

int BuiltinCommand(Options o) {
    // --lang <tag>: its words in one language alone.
    std::wstring language;
    if (const auto at = std::find(o.args.begin(), o.args.end(), L"--lang"); at != o.args.end()) {
        if (at + 1 == o.args.end()) return Usage();
        language = at[1];
        o.args.erase(at, at + 2);
        if (o.args.size() != 1 || o.args[0] == L"--check") return Usage();
    }
    if (o.args.size() > 1) return Usage();
    if (o.args.empty()) {
        if (o.json) {
            json::Writer w;
            w.BeginObject().Key(L"builtins").BeginArray();
            for (const std::wstring &id : BuiltInComponents()) w.String(id);
            w.EndArray().EndObject();
            PrintJson(w);
        } else {
            for (const std::wstring &id : BuiltInComponents()) Print(id);
        }
        return protocol::kExitOk;
    }
    if (o.args[0] == L"--check") {
        const std::vector<Result> results = CheckBuiltIns();
        bool clean = true;
        for (const Result &r : results) clean = clean && BuiltInIsClean(r);
        if (o.json) {
            json::Writer w;
            w.BeginObject().Member(L"ok", clean).Key(L"items").BeginArray();
            for (const Result &r : results) WriteResult(&w, r);
            w.EndArray().EndObject();
            PrintJson(w);
        } else {
            for (const Result &r : results) {
                PrintResult(r);
                if (r.ok() && !BuiltInIsClean(r))
                    Print(r.path + L": a built-in component has nothing to note but what it reads, its data and its scripts");
            }
        }
        return clean ? protocol::kExitOk : protocol::kExitRefused;
    }
    std::string source;
    if (!BuiltInSource(o.args[0], &source)) {
        std::fwprintf(stderr, L"there is no built-in component \"%s\" (parser builtin lists them)\n", o.args[0].c_str());
        return protocol::kExitUsage;
    }
    if (!language.empty()) {
        std::string one;
        std::wstring why;
        if (!InOneLanguage(source, language, &one, &why)) {
            std::fwprintf(stderr, L"%s: %s\n", o.args[0].c_str(), why.c_str());
            return protocol::kExitUsage;
        }
        source = std::move(one);
    }
    if (o.json) {
        json::Writer w;
        w.BeginObject().Member(L"id", o.args[0]).Member(L"source", FromUtf8(source)).EndObject();
        PrintJson(w);
    } else {
        // Standard output ends its lines itself, as Windows does: the source's own '\r' would be a second.
        source.erase(std::remove(source.begin(), source.end(), '\r'), source.end());
        std::fwprintf(stdout, L"%s", FromUtf8(source).c_str());
    }
    return protocol::kExitOk;
}

int SchemaCommand(const Options &o) {
    if (!o.args.empty()) return Usage();
    Print(Schema());
    return protocol::kExitOk;
}

int ReferenceCommand(const Options &o) {
    bool css = false, check = false;
    std::wstring file;
    for (const std::wstring &a : o.args) {
        if (a == L"--css") css = true;
        else if (a == L"--check") check = true;
        else if (file.empty() && (a.empty() || a[0] != L'-')) file = a;
        else return Usage();
    }
    if (file.empty()) return Usage();
    std::wstring text;
    std::vector<std::wstring> missing;
    const bool described = css ? CssReference(&text, &missing) : AttributeReference(&text, &missing);
    for (const std::wstring &m : missing) Print(L"no description for " + m + L" in parser/src/reference.cpp");
    if (!described) return protocol::kExitRefused;
    if (check) {
        std::ifstream in(fs::path(file), std::ios::binary);
        if (!in) {
            Print(L"cannot read " + file);
            return protocol::kExitRefused;
        }
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::wstring found;
        for (wchar_t c : FromUtf8(bytes))
            if (c != L'\r') found += c;
        if (found != text) {
            Print(file + L" is out of date: run parser reference " + (css ? L"--css " : L"") + file);
            return protocol::kExitRefused;
        }
        Print(file + L": up to date");
        return protocol::kExitOk;
    }
    std::wstring crlf;
    for (wchar_t c : text) crlf += c == L'\n' ? std::wstring(L"\r\n") : std::wstring(1, c);
    const std::string bytes = ToUtf8(crlf);
    std::ofstream out(fs::path(file), std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), (std::streamsize)bytes.size());
    if (!out) {
        Print(L"cannot write " + file);
        return protocol::kExitRefused;
    }
    Print(L"wrote " + file);
    return protocol::kExitOk;
}

int TemplatesCommand(const Options &o) {
    if (!o.args.empty()) return Usage();
    if (o.json) {
        json::Writer w;
        w.BeginObject().Key(L"templates").BeginArray();
        for (const Template &t : Templates()) {
            w.BeginObject().Member(L"name", t.name).Member(L"kind", KindName(t.kind)).Member(L"about", t.about);
            w.Key(L"files").BeginArray();
            for (const TemplateFile &f : t.files) w.String(FromUtf8(f.name));
            w.EndArray().EndObject();
        }
        w.EndArray().EndObject();
        PrintJson(w);
    } else {
        for (const Template &t : Templates()) Print(Format(L"%-8s %-9s %s", t.name.c_str(), KindName(t.kind), t.about.c_str()));
    }
    return protocol::kExitOk;
}

int TemplateCommand(const Options &o) {
    if (o.args.size() != 2) return Usage();
    std::wstring why;
    const bool ok = WriteTemplate(o.args[0], o.args[1], &why);
    std::vector<std::wstring> written;
    if (ok)
        for (const Template &t : Templates())
            if (t.name == o.args[0])
                for (const TemplateFile &f : t.files) written.push_back(FromUtf8(f.name));
    if (o.json) {
        json::Writer w;
        w.BeginObject().Member(L"ok", ok).Member(L"folder", fs::absolute(o.args[1]).wstring());
        StringOrNull(&w, L"error", why);
        w.Key(L"files").BeginArray();
        for (const std::wstring &f : written) w.String(f);
        w.EndArray().EndObject();
        PrintJson(w);
    } else if (ok) {
        for (const std::wstring &f : written) Print(L"wrote " + (fs::path(o.args[1]) / f).wstring());
    } else {
        Print(why);
    }
    return ok ? protocol::kExitOk : protocol::kExitRefused;
}

// The component skill's reference, which the parser carries for the language server's words
// (docs.rc.in): format-2.md and css.md.
std::string Resource(int id) {
    const HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
    const void *bytes = loaded ? LockResource(loaded) : nullptr;
    return bytes ? std::string(static_cast<const char *>(bytes), SizeofResource(nullptr, found)) : std::string();
}

int LspCommand(const Options &o) {
    if (!o.args.empty()) return Usage();
    // Messages go out as bytes, not through the console's text mode.
    _setmode(_fileno(stdout), _O_BINARY);
    return lsp::Run(lsp::ReadDocs(Resource(kReferenceResource), Resource(kCssReferenceResource)), FromUtf8(ANIMELOGON_VERSION));
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    if (argc < 2) return Usage();
    const std::wstring command = argv[1];
    Options o;
    int asked = 0;
    for (int i = 2; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--json") {
            o.json = true;
        } else if (a == L"--protocol") {
            if (i + 1 >= argc) return Usage();
            asked = _wtoi(argv[++i]);
            if (asked <= 0) return Usage();
        } else {
            o.args.push_back(a);
        }
    }
    if (asked && (asked < protocol::kParserOldest || asked > protocol::kParserNewest)) {
        if (o.json) {
            json::Writer w;
            w.BeginObject().Member(L"ok", false).Member(L"error", L"protocol");
            w.Key(L"protocol").BeginObject().Member(L"oldest", protocol::kParserOldest).Member(L"newest", protocol::kParserNewest).EndObject();
            w.EndObject();
            PrintJson(w);
        }
        std::fwprintf(stderr, L"this parser speaks alc protocol %d to %d, not %d\n", protocol::kParserOldest, protocol::kParserNewest, asked);
        return protocol::kExitProtocol;
    }
    if (command == L"hello") return Hello(o);
    if (command == L"check") return CheckCommand(o);
    if (command == L"pack") return PackCommand(o);
    if (command == L"files") return FilesCommand(o);
    if (command == L"builtin") return BuiltinCommand(o);
    if (command == L"schema") return SchemaCommand(o);
    if (command == L"reference") return ReferenceCommand(o);
    if (command == L"templates") return TemplatesCommand(o);
    if (command == L"template") return TemplateCommand(o);
    if (command == L"dev") return DevCommand(o, false);
    if (command == L"shot") return DevCommand(o, true);
    if (command == L"lsp") return LspCommand(o);
    return Usage();
}
