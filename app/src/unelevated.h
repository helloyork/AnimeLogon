// The settings app started with an administrator's rights ("Run as administrator", or by another
// elevated program). Its window needs none: whatever it changes that does is done by the elevated
// helper (commit.h), on a prompt. Elevated, the window's browser would run elevated too, from an
// environment and a profile that the person's other programs can write: an elevated process takes
// its environment from the person's HKEY_CURRENT_USER\Environment, where WEBVIEW2_* variables choose
// the browser that runs and the arguments it is given. So the window starts itself again as the
// person at the desktop and leaves (main.cpp); when it cannot, it goes on without those variables.
#pragma once

#include <string>
#include <vector>

namespace app::unelevated {

// Whether the desktop's shell runs elevated itself (User Account Control off, or the shell started
// that way): then a program it starts is elevated too, and starting again through it changes nothing.
// False when there is no shell, or it is another account's, which this process cannot look at.
bool ShellIsElevated();

// Starts `program` with the command line `args` (after its name) as the person signed in at the
// desktop, in this process's current folder: through Explorer, which runs as that person, as a
// program started from the desktop is. False when there is no shell on this desktop (a service's
// session) or it did not start it.
bool StartAsDesktopUser(const std::wstring &program, const std::wstring &args);

// Takes every variable whose name begins with WEBVIEW2_ (in any case) out of this process's
// environment, which the browser and the processes it starts inherit. Their names, in the order the
// environment had them.
std::vector<std::wstring> ForgetBrowserVariables();

}  // namespace app::unelevated
