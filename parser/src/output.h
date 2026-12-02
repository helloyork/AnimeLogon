// How the parser prints what a check says: lines for a person, or JSON for alc and editors. The
// commands (main.cpp) and the development session (dev.cpp) print the same way.
#pragma once

#include <string>
#include <vector>

#include "checker.h"
#include "json.h"

namespace animelogon::checker {

// Where a diagnostic is, for a person: file:line, or the file when nothing else says it. Without a
// line, component.alc and theme.xml stand for the whole, and a message that begins with its file
// names it already.
std::wstring Where(const Diagnostic &d);

// The lines a person reads: one for each diagnostic, then "ok, <summary>" when it was accepted.
std::vector<std::wstring> Lines(const Result &r, bool withOk = true);

// The result as JSON: path, kind, format, ok, diagnostics (severity, file, line, column, message,
// code) and summary; what is not known is null.
void WriteResult(json::Writer *w, const Result &r);

}  // namespace animelogon::checker
