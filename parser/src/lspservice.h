// The language server's work, apart from how its messages travel (lsp.cpp): the documents the editor
// has open, the checks of the projects they are in, and the answers to completion, hover, definition
// and outline requests. Messages in and out are JSON-RPC 2.0 bodies of the Language Server Protocol.
//
// What is accepted is the readers' to say: a component is checked by CheckEdited with the text as the
// editor holds it, a theme package and a plugin by Check as they are saved. Completion and hover take
// their names from the readers (alc.h, css.h), their words from the skill's reference (lspdocs.h),
// and what each element takes and what the scripts have from the vocabulary (vocabulary.h), which
// the tests hold to the readers. Diagnostics carry a code where a quick fix can mend them.
#pragma once

#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "json.h"
#include "lspdocs.h"

namespace animelogon::lsp {

// A file: URI as editors send them ("file:///d%3A/Work/clock/component.alc") as a path, and back.
std::filesystem::path PathOf(const std::wstring &uri);
std::wstring UriOf(const std::filesystem::path &path);

class Service {
public:
    // `version` is the AnimeLogon the parser belongs to, said in the answer to initialize.
    Service(Docs docs, std::wstring version);

    // Handles one message; what goes back, responses and notifications, each a JSON text. `now` is
    // the time in seconds, for when a changed document's project is checked.
    std::vector<std::wstring> Handle(const json::Value &message, double now);
    // When the next check is due (infinity for none), and the checks due by `now`: the diagnostics
    // they publish.
    double NextDue() const;
    std::vector<std::wstring> RunDue(double now);

    bool exited() const { return exited_; }
    int exitCode() const { return shutdown_ ? 0 : 1; }

    // How long after the last change a project is checked again.
    static constexpr double kQuiet = 0.4;

private:
    struct Document {
        std::filesystem::path path;
        std::wstring text;
        std::wstring language;
    };

    void Schedule(const std::filesystem::path &file, double at);
    std::vector<std::wstring> Diagnose(const std::filesystem::path &root);
    std::wstring TextOf(const std::filesystem::path &file) const;

    std::wstring Complete(const Document &d, const json::Value &params) const;
    std::wstring Hover(const Document &d, const json::Value &params) const;
    std::wstring Definition(const Document &d, const json::Value &params) const;
    std::wstring Symbols(const Document &d) const;
    std::wstring Signature(const Document &d, const json::Value &params) const;
    // The quick fixes for the diagnostics the editor sends back (each carries its code and data).
    std::wstring Actions(const Document &d, const json::Value &params) const;
    // Where a setting, a Feed module or a Store key is declared and read, across the component's files
    // (component.alc, the .alc files beside it, lib/*.lua); renaming one changes them all.
    std::wstring References(const Document &d, const json::Value &params) const;
    std::wstring PrepareRename(const Document &d, const json::Value &params) const;
    // The workspace edit, or false with `why` when what is at the place cannot be renamed to that.
    bool Rename(const Document &d, const json::Value &params, std::wstring *edit, std::wstring *why) const;
    // The edits that indent an .alc file (lspsource.h Indentation).
    std::wstring Formatting(const Document &d, const json::Value &params) const;
    // The URI the editor knows a file by: an open document's own, else one made from the path.
    std::wstring UriFor(const std::filesystem::path &file) const;

    Docs docs_;
    std::wstring version_;
    std::map<std::wstring, Document> documents_;                    // by URI
    std::map<std::filesystem::path, double> due_;                   // project root -> when to check it
    std::map<std::filesystem::path, std::set<std::wstring>> published_;  // project root -> URIs with diagnostics
    bool shutdown_ = false, exited_ = false;
};

}  // namespace animelogon::lsp
