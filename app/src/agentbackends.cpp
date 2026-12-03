#include "agentbackends.h"

#include <map>
#include <memory>
#include <string>

#include "animelogon/backendhost.h"
#include "animelogon/backendlink.h"
#include "animelogon/netclient.h"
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
    // A component's log is the file named after its id, and nothing else: what names the component may
    // be a sandbox's word (the network process's), so the name is checked here again.
    auto log = [&](const std::wstring &component, const std::wstring &text) {
        if (IsComponentId(component) && paths::CreateDirectories(logs)) backend::AppendLog(logs + L"\\" + component + L".log", text);
    };
    // The network process, while this person's lock screen is up and components may use the
    // network; it runs from this person's token, as their backends do.
    // While it does not run, every request is answered "offline" by the client itself.
    backend::NetworkClient net({});
    backend::Manager::Options options;
    options.locked = true;
    options.user = AccountName();
    options.net = [&](const std::wstring &component, const Message &m) { net.Request(component, m); };
    backend::Manager manager(options, [&](const Message &m) {
        switch (m.kind) {
            case Kind::Log:
                if (m.ok) ALOG(L"agent: backend %s: %s", m.component.c_str(), m.text.c_str());
                log(m.component, m.text);
                break;
            case Kind::Strike:
                // The service counts them; this person's log says why, for the settings app's Last crash.
                log(m.component, backend::FailureLine(L"backend", 0, m.text));
                link.Send(m);
                break;
            case Kind::Write:
            case Kind::Reply:
            case Kind::Ready:
            case Kind::Clean:
            case Kind::Signal:
            case Kind::Emit:
            case Kind::Picture:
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
                net.Stop();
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
        HANDLE waits[] = {stop_, link.Arrived(), net.Arrived()};
        if (WaitForMultipleObjects(3, waits, FALSE, 100) == WAIT_OBJECT_0) break;
        for (Message &m : link.Take()) {
            switch (m.kind) {
                case Kind::Run: {
                    backend::Run &r = runs[m.component];
                    r.component = m.component;
                    r.directory = ComponentDir(m.component);
                    r.store = std::move(m.store);
                    r.priv = std::move(m.priv);
                    r.instances = std::move(m.instances);
                    r.network = m.network;
                    r.secrets = std::move(m.secrets);
                    r.locale = std::move(m.locale);
                    r.clock = std::move(m.clock);
                    break;
                }
                case Kind::Cover: {
                    std::vector<backend::Run> shown;
                    bool network = false;
                    for (auto &[component, r] : runs) {
                        network = network || r.network;
                        shown.push_back(std::move(r));
                    }
                    runs.clear();
                    // The network process runs while a lock screen with components that may use the
                    // network is up, and not otherwise.
                    if (network && !net.Running()) {
                        std::wstring why;
                        if (net.Start(&why)) ALOG(L"agent: the network process for components started");
                        else ALOG(L"agent: the network process for components could not be started -- %s", why.c_str());
                    } else if (!network && net.Running()) {
                        net.Stop();
                    }
                    manager.Cover(shown);
                    break;
                }
                case Kind::Uncover:
                    manager.Uncover();
                    if (net.Running()) {
                        net.Stop();
                        ALOG(L"agent: the network process for components ended with the lock screen");
                    }
                    break;
                case Kind::StopAll:
                    if (m.component.empty()) {
                        manager.StopAll();
                        net.Stop();
                    } else {
                        manager.StopOne(m.component);
                    }
                    break;
                case Kind::Policy: net.Policy(m.component, m.policy); break;
                case Kind::Secrets: manager.Secrets(m.component, m.secrets); break;
                case Kind::Call: manager.Call(m.id, m.component, m.function, m.values, m.caller); break;
                case Kind::Changed: manager.Changed(m.component, m.block, m.changes, m.from); break;
                case Kind::Refused: manager.Refused(m.component, m.block, m.whole, m.text); break;
                default: break;
            }
        }
        manager.Tick();
        net.Tick();
        for (auto &[component, m] : net.Take()) {
            if (m.kind == Kind::Log) {
                if (component.empty()) ALOG(L"agent: %s", m.text.c_str());
                log(component, m.text);
            } else {
                manager.Deliver(component, m);
            }
        }
    }
    net.Stop();
    link.Stop();
    if (pipe) CloseHandle(pipe);
}

}  // namespace app
