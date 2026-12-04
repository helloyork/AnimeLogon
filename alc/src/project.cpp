#include "project.h"

#include <fstream>
#include <iterator>
#include <sstream>

namespace alc {
namespace fs = std::filesystem;

namespace {

bool Has(const fs::path &dir, const wchar_t *name) {
    std::error_code ec;
    return fs::exists(dir / name, ec);
}

}  // namespace

Project FindProject(const fs::path &start) {
    std::error_code ec;
    fs::path from = fs::absolute(start, ec);
    if (!fs::is_directory(from, ec)) from = from.parent_path();
    for (fs::path dir = from;;) {
        if (Has(dir, L"component.alc")) return {dir, ProjectKind::Component};
        if (Has(dir, L"theme.xml")) {
            if (dir.filename() == L"theme" && Has(dir.parent_path(), L"plugin.xml")) return {dir.parent_path(), ProjectKind::Plugin};
            return {dir, ProjectKind::Theme};
        }
        if (Has(dir, L"plugin.xml")) return {dir, ProjectKind::Plugin};
        // A repository's root holds many projects, or none: the search goes no higher.
        if (Has(dir, L".git") || dir == dir.root_path() || !dir.has_parent_path() || dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    return {from, ProjectKind::None};
}

fs::path WorkFolder(const fs::path &root, const wchar_t *sub) {
    std::error_code ec;
    const fs::path work = root / L".alc";
    fs::create_directories(work, ec);
    const fs::path readme = work / L"README.txt";
    if (!fs::exists(readme, ec))
        std::ofstream(readme, std::ios::binary)
            << "The work folder of alc, the AnimeLogon component developer's command line: previews (dev, shot, app)\r\n"
               "and packages (build). It can be deleted whole, and is not to be committed.\r\n";
    if (!sub) return work;
    fs::create_directories(work / sub, ec);
    return work / sub;
}

bool IgnoreWorkFolder(const fs::path &folder) {
    const fs::path file = folder / L".gitignore";
    std::string text;
    {
        std::ifstream in(file, std::ios::binary);
        if (in) text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        if (line == ".alc" || line == ".alc/" || line == "/.alc" || line == "/.alc/") return true;
    }
    const bool crlf = text.find("\r\n") != std::string::npos || text.empty();
    std::string add;
    if (!text.empty() && text.back() != '\n') add += crlf ? "\r\n" : "\n";
    add += std::string(".alc/") + (crlf ? "\r\n" : "\n");
    std::ofstream out(file, std::ios::binary | std::ios::app);
    out << add;
    return out.good();
}

std::wstring Quote(const std::wstring &a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        // Backslashes before a quote are doubled, and the quote escaped; elsewhere they are as written.
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');  // before the closing quote
    return out + L"\"";
}

std::wstring CommandLine(const fs::path &program, const std::vector<std::wstring> &arguments) {
    std::wstring line = Quote(program.wstring());
    for (const std::wstring &a : arguments) line += L" " + Quote(a);
    return line;
}

}  // namespace alc
