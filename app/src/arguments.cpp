#include "arguments.h"

#include <cwchar>

namespace app {

namespace {

bool IsAppArgument(const std::wstring &a) { return a == L"--sandbox" || a == L"--show" || a == L"--tray" || a == L"--after"; }

// A process id, in digits alone.
bool ProcessIdOf(const std::wstring &text, unsigned long *out) {
    if (text.empty() || text.size() > 10) return false;
    unsigned long long v = 0;
    for (wchar_t c : text) {
        if (c < L'0' || c > L'9') return false;
        v = v * 10 + (unsigned)(c - L'0');
    }
    if (!v || v > 0xFFFFFFFFull) return false;
    *out = (unsigned long)v;
    return true;
}

}  // namespace

Role ReadArguments(const std::vector<std::wstring> &args, Arguments *out) {
    if (args.size() == 1 && args[0] == L"--agent") return Role::Agent;
    if (args.size() == 1 && args[0] == L"--restore-lock-screen") return Role::RestoreLockScreen;
    // push and listen, with nothing but a sandbox before them. A file the shell passes is a full
    // path, never these words.
    const size_t verb = args.size() >= 3 && args[0] == L"--sandbox" ? 2 : 0;
    if (args.size() > verb && (args[verb] == L"push" || args[verb] == L"listen")) {
        if (verb) {
            out->sandbox = true;
            out->dir = args[1];
        }
        out->command.assign(args.begin() + (std::ptrdiff_t)verb, args.end());
        return Role::Command;
    }
    // The elevated helper's commands all start with '-' (--commit-package, --switch-on...). A file
    // the shell passes is a full path, which never does.
    if (!args.empty() && !args[0].empty() && args[0][0] == L'-' && !IsAppArgument(args[0])) return Role::Helper;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring &a = args[i];
        if (a == L"--tray" && !out->tray) {
            out->tray = true;
        } else if (a == L"--sandbox" && !out->sandbox && i + 1 < args.size()) {
            out->sandbox = true;
            out->dir = args[++i];
        } else if (a == L"--show" && out->show.empty() && i + 1 < args.size() && !args[i + 1].empty() && IsShowTarget(args[i + 1])) {
            out->show = args[++i];
        } else if (a == L"--after" && !out->after && i + 1 < args.size() && ProcessIdOf(args[i + 1], &out->after)) {
            ++i;
        } else if (a.empty()) {
            // An empty argument (a script's "") asks for nothing.
        } else if (a[0] != L'-' && out->open.empty()) {
            out->open = a;
        } else {
            return Role::Unrecognized;
        }
    }
    // The icon opens no file, and an imported theme is shown in the library, not at a setting.
    if (!out->open.empty() && (out->tray || !out->show.empty())) return Role::Unrecognized;
    return Role::App;
}

bool IsShowTarget(std::wstring_view what) { return what.empty() || what == L"switch" || what == L"lock" || what == L"feed"; }

static bool EndsWithExtension(std::wstring_view path, std::wstring_view extension) {
    return path.size() > extension.size() &&
           _wcsnicmp(path.data() + path.size() - extension.size(), extension.data(), extension.size()) == 0;
}

bool IsPackagePath(std::wstring_view path) { return EndsWithExtension(path, L".altheme"); }

bool IsPluginPath(std::wstring_view path) { return EndsWithExtension(path, L".alplugin"); }

bool IsComponentPackagePath(std::wstring_view path) { return EndsWithExtension(path, L".alcomponent"); }

}  // namespace app
