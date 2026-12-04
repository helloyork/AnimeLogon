// alc dev with a console: the session runs as before, its window and panel on the desktop and what it
// says printed in the terminal, and the terminal takes the commands alc has for a running session
// (feed, secret, call, listen) typed without "alc", with a few of its own (reload, shot, quit).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace alc {

// Runs the parser with `command` (its whole command line after the program: dev, --protocol and the
// rest) for the component in `root`, with a console for the commands. Its exit code once the session
// has ended; -1, having started nothing, when alc's input or output is not a console that can have a
// line edited on it (alc dev then runs the parser without one).
int DevConsole(const std::filesystem::path &parser, const std::vector<std::wstring> &command, const std::filesystem::path &root);

}  // namespace alc
