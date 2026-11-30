#include "agentbackends.h"

#include <map>
#include <memory>
#include <string>

#include "animelogon/backendhost.h"
#include "animelogon/backendlink.h"
#include "animelogon/components.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"

namespace app {
namespace {

using namespace animelogon;
using backend::Kind;
using backend::Message;

std::wstring AccountName() {
    wchar_t name[257]{};
    DWORD n = ARRAYSIZE(name);
    return GetUserNameW(name, &n) ? std::wstring(name) : std::wstring();
}

}  // namespace

AgentBackends::~AgentBackends() {
    if (stop_) SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    if (stop_) CloseHandle(stop_);
}

void AgentBackends::Start() {
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = std::thread([this] { Run(); });
}

void AgentBackends::Run() {
    backend::Link link;
    HANDLE pipe = nullptr;
    const std::wstring logs = paths::UserDataDir() + L"\\backends";
    backend::Manager::Options options;
    options.locked = true;
    options.user = AccountName();
    backend::Manager manager(options, [&](const Message &m) {
        switch (m.kind) {
            case Kind::Log:
                if (m.ok) ALOG(L"agent: backend %s: %s", m.component.c_str(), m.text.c_str());
                if (paths::CreateDirectories(logs)) backend::AppendLog(logs + L"\\" + m.component + L".log", m.text);
                break;
            case Kind::Write:
            case Kind::Reply:
            case Kind::Ready:
            case Kind::Strike:
            case Kind::Clean:
            case Kind::Signal:
            case Kind::Emit:
                link.Send(m);
                break;
            default: break;
        }
    });
    // What the service said to run, until it says which are on the screen.
    std::map<std::wstring, backend::Run> runs;
    ULONGLONG triedAt = 0;
    bool linked = false;
    while (WaitForSingleObject(stop_, 0) == WAIT_TIMEOUT) {
        if (!link.Open()) {
            if (linked) {
                // The service went away: what runs lingers, as after the screen goes.
                link.Stop();
                if (pipe) CloseHandle(pipe);
                pipe = nullptr;
                linked = false;
                runs.clear();
                manager.Uncover();
                ALOG(L"agent: the service's backend link ended");
            }
            const ULONGLONG now = GetTickCount64();
            if (!triedAt || now - triedAt >= 2000) {
                triedAt = now;
                if ((pipe = backend::OpenServicePipe(backend::kAgentPipe)) != nullptr) {
                    link.Start(pipe);
                    linked = true;
                    ALOG(L"agent: linked to the service for components' backends");
                }
            }
        }
        HANDLE waits[] = {stop_, link.Arrived()};
        if (WaitForMultipleObjects(2, waits, FALSE, 100) == WAIT_OBJECT_0) break;
        for (Message &m : link.Take()) {
            switch (m.kind) {
                case Kind::Run: {
                    backend::Run &r = runs[m.component];
                    r.component = m.component;
                    r.directory = ComponentDir(m.component);
                    r.store = std::move(m.store);
                    r.priv = std::move(m.priv);
                    r.instances = std::move(m.instances);
                    r.channels = std::move(m.channels);
                    break;
                }
                case Kind::Cover: {
                    std::vector<backend::Run> shown;
                    for (auto &[component, r] : runs) shown.push_back(std::move(r));
                    runs.clear();
                    manager.Cover(shown);
                    break;
                }
                case Kind::Uncover: manager.Uncover(); break;
                case Kind::StopAll:
                    if (m.component.empty()) manager.StopAll();
                    else manager.StopOne(m.component);
                    break;
                case Kind::Call: manager.Call(m.id, m.component, m.function, m.values, m.caller); break;
                case Kind::Changed: manager.Changed(m.component, m.block, m.changes, m.from); break;
                case Kind::Refused: manager.Refused(m.component, m.block, m.whole, m.text); break;
                case Kind::Push: manager.Push(m.component, m.function, m.values.empty() ? expr::Value() : m.values[0]); break;
                default: break;
            }
        }
        manager.Tick();
    }
    link.Stop();
    if (pipe) CloseHandle(pipe);
}

}  // namespace app
