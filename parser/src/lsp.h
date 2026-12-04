// parser lsp: the language server, on this process's stdin and stdout. Messages travel as the Language
// Server Protocol has them, each a "Content-Length" header and a JSON-RPC 2.0 body (devpipe.h frames
// them the same way); lspservice.h does the work. alc lsp starts it for an editor.
#pragma once

#include <string>

#include "lspdocs.h"

namespace animelogon::lsp {

// Serves until the editor says exit or closes stdin: 0 after a shutdown request, 1 otherwise, as the
// protocol has it.
int Run(Docs docs, const std::wstring &version);

}  // namespace animelogon::lsp
