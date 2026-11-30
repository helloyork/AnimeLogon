// Reads and writes the components' own data (animelogon/componentdata.h) the way the settings app's
// Feed page does: through the AnimeLogon service's pipe, which checks every write against the
// component's Feed modules. For trying a component without the window, and for test machines.
//
//   feed_cli [--sandbox <dir>] list                     the components that have data
//   feed_cli [--sandbox <dir>] read <id>                a component's store, as JSON
//   feed_cli [--sandbox <dir>] write <id> <key> <json>  sets one Feed module's value; <json> may be
//                                                       @file to read it from a UTF-8 file
//   feed_cli [--sandbox <dir>] remove <id> <key>        removes it
//   feed_cli [--sandbox <dir>] secret <id> <module> <value>|--clear   sets or empties a secret, as the
//                                                       Feed page does; nothing reads a value back
//   feed_cli [--sandbox <dir>] secrets <id>             which of its secrets are filled in, one id a line
//   feed_cli --sandbox <dir> --backend write|remove ...  the same as the component's backend would:
//                                                       any key of its store, by the same rules
//
// The pipe lets in signed-in people and SYSTEM. With --sandbox it works on that sandbox's copy
// directly, as a sandbox's window does; there --backend stands in for a backend, which nothing
// else can (the pipe takes the Feed page's writes only). Exit codes: 0 done, 1 refused (why on
// stderr), 2 bad arguments, 3 the service could not be asked.
#include <windows.h>

#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "animelogon/componentdata.h"
#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"
#include "feeddata.h"
#include "storejson.h"

using namespace animelogon;

namespace {

int Usage() {
    std::fwprintf(stderr, L"usage: feed_cli [--sandbox <dir>] list | read <id> | write <id> <key> <json|@file> | remove <id> <key> | "
                          L"secret <id> <module> <value>|--clear | secrets <id>\n");
    return 2;
}

int Ask(const componentdata::Request &q) {
    componentdata::Answer a;
    std::wstring why;
    if (!app::feeddata::Ask(q, &a, &why)) {
        std::fwprintf(stderr, L"the service could not be asked: %s\n", why.c_str());
        return 3;
    }
    if (!a.ok) {
        std::fwprintf(stderr, L"refused: %s\n", a.why.c_str());
        return 1;
    }
    if (q.op == componentdata::Request::Op::List || q.op == componentdata::Request::Op::Secret || q.op == componentdata::Request::Op::Secrets) {
        for (const std::wstring &id : a.components) std::wprintf(L"%s\n", id.c_str());
        return 0;
    }
    // An empty store is written as a list in the store's own form; here it is the object it stands for.
    if (!a.block.table() || a.block.table()->fields.empty()) {
        std::wprintf(L"{}\n");
        return 0;
    }
    json::Writer w;
    app::WriteStoreValue(w, a.block);
    std::wprintf(L"%s\n", w.text().c_str());
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    std::vector<std::wstring> args(argv + 1, argv + argc);
    bool sandbox = false, backend = false;
    if (args.size() >= 2 && args[0] == L"--sandbox") {
        paths::UseSandbox(args[1]);
        args.erase(args.begin(), args.begin() + 2);
        sandbox = true;
    }
    if (sandbox && !args.empty() && args[0] == L"--backend") {
        args.erase(args.begin());
        backend = true;
    }
    if (args.empty()) return Usage();
    componentdata::Request q;
    const std::wstring &verb = args[0];
    if (verb == L"list" && args.size() == 1) {
        q.op = componentdata::Request::Op::List;
    } else if (verb == L"read" && args.size() == 2) {
        q.op = componentdata::Request::Op::Read;
        q.component = args[1];
    } else if ((verb == L"write" && args.size() == 4) || (verb == L"remove" && args.size() == 3)) {
        q.op = componentdata::Request::Op::Write;
        q.component = args[1];
        componentdata::Change c;
        c.key = args[2];
        c.remove = verb == L"remove";
        if (!c.remove) {
            std::wstring text = args[3];
            if (!text.empty() && text[0] == L'@') {
                std::ifstream in(text.substr(1), std::ios::binary);
                text = FromUtf8(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
            }
            json::Value j;
            if (!json::Parse(text, &j) || !app::StoreValueOf(j, &c.value)) {
                std::fwprintf(stderr, L"not a value: JSON without null\n");
                return 2;
            }
        }
        q.changes.push_back(std::move(c));
    } else if (verb == L"secret" && args.size() == 4) {
        q.op = componentdata::Request::Op::Secret;
        q.component = args[1];
        componentdata::Change c;
        c.key = args[2];
        c.remove = args[3] == L"--clear";
        if (!c.remove) c.value = expr::Value::String(args[3]);
        q.changes.push_back(std::move(c));
    } else if (verb == L"secrets" && args.size() == 2) {
        q.op = componentdata::Request::Op::Secrets;
        q.component = args[1];
    } else {
        return Usage();
    }
    if (q.op != componentdata::Request::Op::List && (!IsComponentId(q.component) || IsBuiltInComponent(q.component))) {
        std::fwprintf(stderr, L"%s is not an installed component's id (16 hex digits)\n", q.component.c_str());
        return 2;
    }
    if (backend) {
        if (q.op != componentdata::Request::Op::Write) return Usage();
        componentdata::Write w;
        w.source = componentdata::Source::Backend;
        w.changes = q.changes;
        std::wstring why;
        if (!componentdata::Commit(q.component, w, false, nullptr, &why)) {
            std::fwprintf(stderr, L"refused: %s\n", why.c_str());
            return 1;
        }
        q.op = componentdata::Request::Op::Read;
    }
    return Ask(q);
}
