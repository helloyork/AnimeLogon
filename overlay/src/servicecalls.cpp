#include "servicecalls.h"

#include <algorithm>

#include "animelogon/log.h"

using animelogon::backend::Kind;
using animelogon::backend::Message;

void ServiceCalls::Connect() {
    if (link_.Open()) return;
    if (pipe_) {
        link_.Stop();
        CloseHandle(pipe_);
        pipe_ = nullptr;
    }
    const ULONGLONG now = GetTickCount64();
    if (triedAt_ && now - triedAt_ < 2000) return;
    triedAt_ = now;
    pipe_ = animelogon::backend::OpenServicePipe(animelogon::backend::kScreenPipe);
    if (!pipe_) return;
    link_.Start(pipe_);
    if (covered_) link_.Send(cover_);
}

void ServiceCalls::Cover(bool locked, const std::wstring &user, std::vector<animelogon::backend::Instance> instances) {
    Message m;
    m.kind = Kind::Cover;
    m.locked = locked;
    m.user = locked ? user : L"";
    m.instances = std::move(instances);
    // Nothing to say while nothing with a backend was ever on the screen.
    if (!covered_ && m.instances.empty()) return;
    cover_ = std::move(m);
    covered_ = true;
    if (link_.Open()) link_.Send(cover_);
    else Connect();
}

void ServiceCalls::Call(size_t instance, const std::wstring &button, const std::wstring &component, const std::wstring &caller,
                        const animelogon::skin::Call &call) {
    const uint64_t id = ++next_;
    out_[id] = {instance, button, component, GetTickCount64()};
    changed_.insert(instance);
    Connect();
    if (!link_.Open()) {
        // Nothing to ask: it is answered at once, and the button lets go.
        Answered(id);
        return;
    }
    Message m;
    m.kind = Kind::Call;
    m.id = id;
    m.component = component;
    m.caller = caller;
    m.function = call.function;
    m.values = call.args;
    link_.Send(m);
}

void ServiceCalls::CallScript(uint64_t tag, const std::wstring &component, const std::wstring &caller, const std::wstring &function,
                              const std::vector<animelogon::expr::Value> &args) {
    Connect();
    if (!link_.Open()) {
        Message r;
        r.kind = Kind::Reply;
        r.id = tag;
        r.component = component;
        r.text = L"unavailable";
        unanswered_.push_back(std::move(r));
        return;
    }
    const uint64_t id = ++next_;
    scripted_[id] = {tag, GetTickCount64()};
    Message m;
    m.kind = Kind::Call;
    m.id = id;
    m.component = component;
    m.caller = caller;
    m.function = function;
    m.values = args;
    link_.Send(m);
}

void ServiceCalls::Write(const std::wstring &component, const std::vector<animelogon::front::Change> &changes) {
    Connect();
    if (!link_.Open() || changes.empty()) return;
    Message m;
    m.kind = Kind::Write;
    m.component = component;
    m.block = animelogon::backend::Block::Store;
    for (const animelogon::front::Change &c : changes) m.changes.push_back({c.name, c.remove, c.value});
    link_.Send(m);
}

void ServiceCalls::Answered(uint64_t id) {
    const auto it = out_.find(id);
    if (it == out_.end()) return;
    changed_.insert(it->second.instance);
    out_.erase(it);
}

std::vector<Message> ServiceCalls::Take() {
    std::vector<Message> out = std::move(unanswered_);
    unanswered_.clear();
    // A script's call that is not answered: made here, so its handler is not left waiting.
    auto giveUp = [&](uint64_t tag, const wchar_t *why) {
        Message r;
        r.kind = Kind::Reply;
        r.id = tag;
        r.text = why;
        out.push_back(std::move(r));
    };
    if (covered_ && !link_.Open()) {
        // The link went: no answer is coming for what was asked over it.
        for (auto it = out_.begin(); it != out_.end();) {
            changed_.insert(it->second.instance);
            it = out_.erase(it);
        }
        for (const auto &[id, s] : scripted_) giveUp(s.first, L"unavailable");
        scripted_.clear();
        Connect();
    }
    for (Message &m : link_.Take()) {
        if (m.kind == Kind::Reply && scripted_.count(m.id)) {
            // A script's: its answer, values and all, under the script's tag.
            const auto s = scripted_.find(m.id);
            const uint64_t tag = s->second.first;
            scripted_.erase(s);
            m.id = tag;
            out.push_back(std::move(m));
        } else if (m.kind == Kind::Reply) {
            // A button's: it only stops waiting. What the call changed in the store came before this,
            // as a Store.
            if (!m.ok && out_.count(m.id))
                ALOG(L"components: a call of %s's backend failed -- %s", out_[m.id].component.c_str(), m.text.c_str());
            Answered(m.id);
        } else if (m.kind == Kind::Store || m.kind == Kind::Ready || m.kind == Kind::Signal) {
            out.push_back(std::move(m));
        }
    }
    const ULONGLONG now = GetTickCount64();
    for (auto it = scripted_.begin(); it != scripted_.end();) {
        if (now - it->second.second < kGiveUpMs) {
            ++it;
            continue;
        }
        giveUp(it->second.first, L"timeout");
        it = scripted_.erase(it);
    }
    for (auto it = out_.begin(); it != out_.end();) {
        if (now - it->second.since < kGiveUpMs) {
            ++it;
            continue;
        }
        changed_.insert(it->second.instance);
        it = out_.erase(it);
    }
    return out;
}

std::vector<size_t> ServiceCalls::TakeChanged() {
    std::vector<size_t> out(changed_.begin(), changed_.end());
    changed_.clear();
    return out;
}

std::vector<std::wstring> ServiceCalls::Pending(size_t instance) const {
    std::vector<std::wstring> keys;
    for (const auto &[id, o] : out_)
        if (o.instance == instance && std::find(keys.begin(), keys.end(), o.button) == keys.end()) keys.push_back(o.button);
    return keys;
}

void ServiceCalls::End() {
    link_.Stop();
    if (pipe_) CloseHandle(pipe_);
    pipe_ = nullptr;
    covered_ = false;
    out_.clear();
    scripted_.clear();
    unanswered_.clear();
}
