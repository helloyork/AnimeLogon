#include "arguments.h"

#include <cwchar>

#include "commit.h"

namespace app {

namespace {

bool IsAppArgument(const std::wstring &a) { return a == L"--sandbox" || a == L"--show" || a == L"--tray" || a == L"--after" || a == L"--editor" || a == L"--theme"; }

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
    // call and listen, with nothing but a sandbox before them. A file the shell passes is a full
    // path, never these words.
    const size_t verb = args.size() >= 3 && args[0] == L"--sandbox" ? 2 : 0;
    if (args.size() > verb && (args[verb] == L"call" || args[verb] == L"listen")) {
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
        } else if (a == L"--editor" && !out->editor) {
            out->editor = true;
        } else if (a == L"--theme" && out->theme.empty() && i + 1 < args.size() && IsPlainId(args[i + 1])) {
            out->theme = args[++i];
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
    if (!out->open.empty() && (out->tray || out->editor || !out->show.empty())) return Role::Unrecognized;
    if (out->editor ? out->tray || !out->show.empty() : !out->theme.empty()) return Role::Unrecognized;
    return Role::App;
}

std::wstring StartAgainLine(const std::vector<std::wstring> &args, unsigned long process) {
    std::wstring line;
    for (const std::wstring &a : args) line += commit::Quote(a) + L" ";
    return line + L"--after " + std::to_wstring(process);
}

bool IsShowTarget(std::wstring_view what) {
    constexpr std::wstring_view kCard = L"feed:";
    if (what.substr(0, kCard.size()) == kCard) {
        const std::wstring_view rest = what.substr(kCard.size());
        const size_t colon = rest.find(L':');
        return colon != std::wstring_view::npos && IsPlainId(rest.substr(0, colon)) && IsPlainId(rest.substr(colon + 1));
    }
    constexpr std::wstring_view kTheme = L"theme:";
    if (what.substr(0, kTheme.size()) == kTheme) return IsPlainId(what.substr(kTheme.size()));
    for (const wchar_t *known : {L"", L"switch", L"lock", L"feed", L"components", L"sound", L"video-sound", L"greeting-sound", L"library"})
        if (what == known) return true;
    return false;
}

bool IsPlainId(std::wstring_view id) {
    if (id.empty() || id.size() > 64) return false;
    for (wchar_t c : id)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'_')) return false;
    return true;
}

static bool EndsWithExtension(std::wstring_view path, std::wstring_view extension) {
    return path.size() > extension.size() &&
           _wcsnicmp(path.data() + path.size() - extension.size(), extension.data(), extension.size()) == 0;
}

bool IsPackagePath(std::wstring_view path) { return EndsWithExtension(path, L".altheme"); }

bool IsPluginPath(std::wstring_view path) { return EndsWithExtension(path, L".alplugin"); }

bool IsComponentPackagePath(std::wstring_view path) { return EndsWithExtension(path, L".alcomp"); }

}  // namespace app
