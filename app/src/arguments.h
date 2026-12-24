// animelogon.exe's command line: which of its roles it is started in, and the settings app's own
// arguments. Apart from main.cpp so that the tests can read command lines too.
//
// The settings app's arguments, in any order:
//   --sandbox <dir>  a window apart from what is installed, on a copy of the data under <dir> (paths.h)
//   --show <what>    comes up at what the icon asked for (IsShowTarget)
//   --editor         the Editor instead: the app's second window, where an author works on projects (projects.h)
//   --theme <id>     with --editor, has it make a new project of that theme
//   --tray           the icon instead of the window, in the sandbox if one is given (tray.h)
//   --after <pid>    waits for that process to end before it starts: a window started with an
//                    administrator's rights starting itself again without them (main.cpp,
//                    StartAgainLine), which a process given it does not do a second time
//   call, listen     a namespace's command line instead of the window (callcli.h); only
//                    --sandbox <dir> may come before it
//   <file>           a theme package or a component package to import, or a plugin to install, as
//                    a double click on an .altheme, .alcomp or .alplugin file asks for
//                    (installer/src/assoc.h); in the window already open, if there is one
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace app {

enum class Role {
    App,           // the settings app's window, or with `tray` the icon (Arguments)
    Agent,         // --agent, alone: the service's agent in the signed-in person's session (agent.h)
    RestoreLockScreen,  // --restore-lock-screen, alone: puts back the person's own lock screen picture (lockscreen.h)
    Helper,        // the elevated helper: a first argument that starts with '-' and is none of the app's (commit.h)
    Command,       // call or listen, after --sandbox <dir> or not: a namespace's command line (callcli.h)
    Unrecognized,  // the app's arguments, but not as it takes them
};

struct Arguments {
    bool tray = false;
    bool editor = false;
    std::wstring theme;  // the theme the Editor makes a project of
    bool sandbox = false;
    std::wstring dir;   // the sandbox's
    std::wstring show;  // what to come up at
    std::wstring open;  // the file to import or install, as given
    unsigned long after = 0;  // the process to wait for, 0 for none
    std::vector<std::wstring> command;  // Role::Command: the arguments from call or listen on
};

// The arguments after the program's own name. `out` is filled for Role::App.
Role ReadArguments(const std::vector<std::wstring> &args, Arguments *out);

// The command line, after the program's name, that starts the settings app again with the same
// arguments `args` (Role::App, without --after), and --after `process`: each argument as
// CommandLineToArgvW reads it back.
std::wstring StartAgainLine(const std::vector<std::wstring> &args, unsigned long process);

// What the settings app can be asked to show: itself as it is (empty), the switch that turns
// AnimeLogon on and off ("switch"), the lock-screen preview of the theme in use ("lock"), the Feed
// page ("feed"), where the components' data is filled in -- at one component's card, with the theme it
// is in ("feed:<component>:<theme>") -- the component library ("components"), one of the sound
// settings ("sound", "video-sound", "greeting-sound"), the theme library ("library"), and a theme's
// page ("theme:<theme>").
bool IsShowTarget(std::wstring_view what);
// Whether `id` can name a theme or a component: lower-case letters, digits, '-' and '_', 1 to 64 of them.
bool IsPlainId(std::wstring_view id);

// Whether `path` is named as a theme package is: ending in .altheme, in any case. A file given on
// the command line that is not is refused with the import's own message, without being read.
bool IsPackagePath(std::wstring_view path);
// Whether `path` is named as a plugin is: ending in .alplugin, in any case.
bool IsPluginPath(std::wstring_view path);
// Whether `path` is named as a component package is: ending in .alcomp, in any case.
bool IsComponentPackagePath(std::wstring_view path);

}  // namespace app
