// What alc knows of the author's folders, without the parser: where a project's root is, the work
// folder it keeps there (.alc\), the .gitignore line for it, and how a command line is written.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace alc {

enum class ProjectKind { None, Component, Theme, Plugin };

struct Project {
    std::filesystem::path root;  // the folder alc works on
    ProjectKind kind = ProjectKind::None;
};

// The project `start` is in (a folder or a file in it): the nearest folder upwards holding
// component.alc, theme.xml or plugin.xml, so that alc run in assets\ works on the same project. The
// theme a plugin comes with (its theme\ folder) belongs to the plugin. The search stops at a folder
// holding .git, and at the drive's root; without one, `start` itself (its folder, for a file).
Project FindProject(const std::filesystem::path &start);

// <root>\.alc, made if missing, with a README.txt saying what it is. `sub` (dev, shot, app, build) is
// made inside it too when given.
std::filesystem::path WorkFolder(const std::filesystem::path &root, const wchar_t *sub = nullptr);

// Adds ".alc/" to the .gitignore in `folder` (making it when there is none) unless a line already
// says it. True when the file says it afterwards.
bool IgnoreWorkFolder(const std::filesystem::path &folder);

// One argument as CommandLineToArgvW reads it back, quoted when it needs to be.
std::wstring Quote(const std::wstring &argument);
std::wstring CommandLine(const std::filesystem::path &program, const std::vector<std::wstring> &arguments);

}  // namespace alc
