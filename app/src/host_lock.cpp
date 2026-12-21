// The lock-screen preview's data, as the logon screen would read it, and its components that take input
// (locksession.h).
#include "host.h"
#include "host_shared.h"

#include "animelogon/alc.h"
#include "animelogon/log.h"
#include "animelogon/text.h"

#include "machinefeed.h"

using namespace animelogon;

namespace app {

data::Snapshot Host::LockData(bool *ready) {
    lockAsked_ = GetTickCount64();
    data::Snapshot s;
    unsigned known = data::kBatteryPart | data::kMediaPart | data::kCoverPart | data::kKeyboardPart | data::kPicturePart;
    s.battery = data::ReadBattery();
    bool mediaRead = true;
    s.media = previewMedia_.Get(library_.settings().media, &mediaRead, &s.cover);
    // The keyboard as typing in this window would find it: Caps Lock, and its input language (the
    // logon screen reads that of the box the password is typed into).
    s.keyboard.caps = (GetKeyState(VK_CAPITAL) & 1) ? 1 : 0;
    wchar_t language[LOCALE_NAME_MAX_LENGTH] = L"";
    if (const HKL layout = GetKeyboardLayout(0);
        layout && LCIDToLocaleName(MAKELCID(LOWORD((UINT_PTR)layout), SORT_DEFAULT), language, ARRAYSIZE(language), 0) > 0)
        s.keyboard.language = language;
    // The person's own account picture, as their lock screen has it (user.picture), read again when
    // its file changes.
    const userpictures::Stamp stamp = userpictures::AccountPicture();
    if (!(stamp == accountStamp_)) {
        accountStamp_ = stamp;
        accountPicture_ = userpictures::ReadAccountPicture(stamp, nullptr);
    }
    s.picture = accountPicture_;
    // The machine's counters, when Windows started and the network, as the theme reads them, once
    // each has been read: the first processor reading needs a second one to compare with.
    if (machineFeed_) {
        machineFeed_->Read(&s.machine, &s.network);
        if (readsMachine_ && s.machine.cpu >= 0.0f) machineKnown_ |= data::kMachinePart;
        if ((readsMachine_ || readsBoot_) && s.machine.bootAt) machineKnown_ |= data::kBootPart;
        if (readsNetwork_ && machineFeed_->NetworkRead()) machineKnown_ |= data::kNetworkPart;
        known |= machineKnown_;
    }
    if (ready) {
        unsigned wanted = 0;
        if (readsMachine_) wanted |= data::kMachinePart | data::kBootPart;
        if (readsBoot_) wanted |= data::kBootPart;
        if (readsNetwork_) wanted |= data::kNetworkPart;
        *ready = mediaRead && (machineKnown_ & wanted) == wanted;
    }
    // The rest -- the volume, the brightness and the wallpaper's music, a picture of a slider; the
    // notifications, the calendar and focus -- as the samples have them (host.h).
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    return LockSnapshot(s, known, (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime);
}

void Host::LockReads(bool machine, bool network, bool boot) {
    if (machineFeed_ && machine == readsMachine_ && network == readsNetwork_ && boot == readsBoot_) return;
    // A feed only ever adds to what it reads: one that reads something else starts again.
    machineFeed_.reset();
    machineKnown_ = 0;
    readsMachine_ = machine, readsNetwork_ = network, readsBoot_ = boot;
    if (!machine && !network && !boot) return;
    machineFeed_ = std::make_unique<MachineFeed>();
    machineFeed_->Want(machine, network, boot);
}

LockSession *Host::LockFor(const std::wstring &id, const std::wstring &query) {
    if (!library_.Entry(id) || !library_.settings().components || !library_.settings().componentInput) return nullptr;
    const UINT w = ParamSize(query, L"w", 960, 3840);
    UINT h = ParamSize(query, L"h", 0, 3840);
    const bool shaped = h == 0;
    if (shaped) Shape(id, w, &h);
    const std::wstring key = id + L"|" + std::to_wstring(w) + L"x" + std::to_wstring(h) + (shaped ? L"|wall|" : L"|one|") + Param(query, L"r");
    const ULONGLONG now = GetTickCount64();
    if (!lock_ || key != lockKey_) {
        lock_.reset();
        lockKey_.clear();
        // Each visible placement of a component that takes input, with the values it takes, as the
        // logon screen sets it up; the others stay pictures.
        std::vector<LivePlacement> placements;
        for (const theme::Instance &i : library_.Edited(id).components) {
            skin::Skin skin;
            if (!i.visible || !library_.LoadSkin(i.ref, &skin) || !skin.format2 || !TakesInput(*skin.format2)) continue;
            skin::Values values;
            for (const auto &[k, v] : i.sets)
                if (skin::Accepts(skin, k, v)) values[k] = v;
            LivePlacement placed;
            placed.instance = i.id;
            placed.component = i.ref;
            placed.drawing = std::make_shared<const alc::Instance>(skin.format2, values,
                                                                   skin.folder.empty() ? nullptr : alc::FolderImages(skin.folder));
            if (placed.drawing->reads().store && !skin.folder.empty()) placed.store = feedCache_.ForFolder(skin.folder);
            placements.push_back(std::move(placed));
        }
        auto session = std::make_unique<LockSession>();
        if (!session->Open(std::move(placements), w, h, shaped ? Wall(w, h) : std::vector<Screen>(), library_.settings().clock,
                           UserFormat(), AccountName()))
            return nullptr;
        lock_ = std::move(session);
        lockKey_ = key;
        lockDataAt_ = 0;
    }
    lockUsed_ = now;
    if (now - lockDataAt_ >= 500) {
        lockDataAt_ = now;
        lock_->SetData(LockData(nullptr));
    }
    lock_->SetRates([this](alc::Paused paused) {
        return ComponentFrameRateNow(library_.settings().render, onBattery_, energySaver_, paused);
    });
    return lock_.get();
}

void Host::LockInput(const json::Value &m) {
    const std::wstring id = m[L"theme"].Str(), kind = m[L"kind"].Str();
    LockSession *session = LockFor(id, m[L"query"].Str());
    LockSession::Answer a;
    if (!session) {
        // Nothing takes input: a press or a key wakes the screen.
        a.wake = kind == L"down" || kind == L"key";
    } else if (kind == L"key") {
        a = session->Key((unsigned)m[L"vk"].Num());
    } else {
        using Input = LockSession::Input;
        const Input input = kind == L"down"    ? Input::Down
                            : kind == L"up"    ? Input::Up
                            : kind == L"wheel" ? Input::Wheel
                            : kind == L"leave" ? Input::Leave
                            : kind == L"cancel" ? Input::Cancel
                                               : Input::Move;
        const std::wstring device = m[L"device"].Str();
        a = session->Pointer(input,
                             device == L"pen" ? LockSession::Device::Pen : device == L"touch" ? LockSession::Device::Touch : LockSession::Device::Mouse,
                             (float)(m[L"x"].Num() * session->width()), (float)(m[L"y"].Num() * session->height()), (int)m[L"wheel"].Num());
    }
    json::Writer w;
    w.BeginObject().Member(L"type", L"lockInput").Member(L"seq", m[L"seq"].Num()).Member(L"wake", a.wake);
    w.Member(L"took", a.took).EndObject();
    Send(w);
}

}  // namespace app
