// alc's side of the parser: finding the parser of the AnimeLogon installed on the machine, agreeing
// on a protocol version with it (animelogon/alcprotocol.h), and running its commands.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace alc {

// Where a program was found, and why there.
struct Found {
    std::filesystem::path path;  // empty when none
    std::wstring from;           // "--parser", "ALC_PARSER", "AnimeLogon", or what was looked at
    std::wstring version;        // the installed AnimeLogon's version, when one is installed
};

// The installed AnimeLogon's folder (HKLM\SOFTWARE\AnimeLogon InstallDir), empty when there is none.
std::wstring InstallDir();
// The file version of a program, "1.1.0", or empty.
std::wstring FileVersion(const std::filesystem::path &program);

// The parser: `given` (--parser) first, then ALC_PARSER, then the installed AnimeLogon's parser.exe.
Found FindParser(const std::wstring &given);
// The settings app, for alc app: `given` (--app), then ALC_APP, then the installed animelogon.exe.
Found FindApp(const std::wstring &given);

// What `parser hello --json` said.
struct Hello {
    int oldest = 0, newest = 0;
    std::wstring animelogon, arch, programs;
    int build = 0;
    // Whether it reads plugins (formats.plugin): parsers of AnimeLogon 1.1.0 do not.
    bool plugins = false;
    // Whether it has a language server (lsp): parsers of AnimeLogon 1.1.0 do not.
    bool lsp = false;
};

// A parser ready to take commands at the agreed version; or why it is not, in words for the person,
// with the exit code alc ends with (3).
struct Link {
    Found parser;
    Hello hello;
    int protocol = 0;
    std::wstring problem;
    bool ok() const { return protocol > 0; }
};
Link Connect(const std::wstring &given);

// Runs a program with these arguments, its output going where alc's goes; its exit code, or -1 with
// `why` when it could not be started. Ctrl+C reaches it as it reaches alc, and alc waits for it.
int Run(const std::filesystem::path &program, const std::vector<std::wstring> &arguments, std::wstring *why);
// The same with what it prints to stdout captured (UTF-8, as the parser writes).
int Capture(const std::filesystem::path &program, const std::vector<std::wstring> &arguments, std::string *out, std::wstring *why);
// Starts a program and does not wait for it.
bool Start(const std::filesystem::path &program, const std::vector<std::wstring> &arguments, std::wstring *why);

// A parser command at the agreed version: `parser <command> --protocol <n> <arguments>`.
std::vector<std::wstring> Command(const Link &link, const std::wstring &command, std::vector<std::wstring> arguments);

}  // namespace alc
