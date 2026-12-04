#include "systemcontrol.h"

#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wbemcli.h>
#include <wrl/client.h>
// PKEY_Device_FriendlyName, defined here (DEFINE_PROPERTYKEY under INITGUID is selectany).
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "animelogon/log.h"
#include "audio.h"

using Microsoft::WRL::ComPtr;
namespace al = animelogon;
using How = al::alc::SystemAction::How;
using What = al::alc::SystemAction::What;

namespace {

// How often the thread looks again without being asked: the volume (a change also wakes it), which
// device that is, and the brightness; and how long a machine with no brightness to set waits before
// WMI is asked again.
constexpr DWORD kLookMs = 1000;
constexpr ULONGLONG kDeviceMs = 3000, kBrightnessMs = 2000, kNoBrightnessMs = 60000;

int PercentOf(float level) { return level < 0.0f ? -1 : (int)std::lround(std::clamp(level, 0.0f, 1.0f) * 100.0f); }

// Wakes the thread when the device's volume or mute changes, whoever changed it: a volume key, the
// mixer, an action.
class VolumeNotice : public IAudioEndpointVolumeCallback {
public:
    explicit VolumeNotice(HANDLE wake) : wake_(wake) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IAudioEndpointVolumeCallback)) {
            *out = static_cast<IAudioEndpointVolumeCallback *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) override {
        SetEvent(wake_);
        return S_OK;
    }

private:
    virtual ~VolumeNotice() = default;
    std::atomic<ULONG> refs_{1};
    HANDLE wake_;
};

// The output device's volume, opened for a device (empty: the system's default).
struct Endpoint {
    std::wstring name;
    ComPtr<IAudioEndpointVolume> volume;
    ComPtr<VolumeNotice> notice;

    void Close() {
        if (volume && notice) volume->UnregisterControlChangeNotify(notice.Get());
        volume.Reset();
        notice.Reset();
        name.clear();
    }

    void Open(const std::wstring &id, HANDLE wake) {
        Close();
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> device;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return;
        const HRESULT found = id.empty() ? en->GetDefaultAudioEndpoint(eRender, eConsole, &device) : en->GetDevice(id.c_str(), &device);
        if (FAILED(found) || FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &volume))) {
            volume.Reset();
            return;
        }
        ComPtr<IPropertyStore> props;
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)) && SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) &&
            v.vt == VT_LPWSTR && v.pwszVal)
            name = al::data::CleanText(v.pwszVal);
        PropVariantClear(&v);
        notice.Attach(new VolumeNotice(wake));
        if (FAILED(volume->RegisterControlChangeNotify(notice.Get()))) notice.Reset();
    }
};

// A BSTR for as long as it lives.
class Bstr {
public:
    explicit Bstr(const wchar_t *s) : s_(SysAllocString(s)) {}
    ~Bstr() { SysFreeString(s_); }
    Bstr(const Bstr &) = delete;
    Bstr &operator=(const Bstr &) = delete;
    operator BSTR() const { return s_; }

private:
    BSTR s_;
};

// The built-in screen's brightness through WMI (root\WMI: WmiMonitorBrightness to read it,
// WmiMonitorBrightnessMethods.WmiSetBrightness to set it), in percent.
class Brightness {
public:
    bool Connect() {
        wmi_.Reset();
        ComPtr<IWbemLocator> locator;
        if (FAILED(CoCreateInstance(__uuidof(WbemLocator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locator))) ||
            FAILED(locator->ConnectServer(Bstr(L"ROOT\\WMI"), nullptr, nullptr, nullptr, 0, nullptr, nullptr, &wmi_)) ||
            FAILED(CoSetProxyBlanket(wmi_.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                                     RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE))) {
            wmi_.Reset();
            return false;
        }
        return true;
    }
    bool connected() const { return wmi_ != nullptr; }
    void Forget() { wmi_.Reset(); }

    // 0..100, -1 when there is no screen whose brightness WMI sets.
    int Read() {
        ComPtr<IWbemClassObject> o = First(L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active=TRUE");
        if (!o) return -1;
        VARIANT v;
        VariantInit(&v);
        int level = -1;
        if (SUCCEEDED(o->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr))) {
            if (v.vt == VT_UI1) level = v.bVal;
            else if (v.vt == VT_I4) level = v.lVal;
            else if (v.vt == VT_UI4) level = (int)v.ulVal;
        }
        VariantClear(&v);
        return level >= 0 && level <= 100 ? level : -1;
    }

    bool Set(int level) {
        ComPtr<IWbemClassObject> target = First(L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
        ComPtr<IWbemClassObject> cls, inDef, in;
        if (!target || FAILED(wmi_->GetObject(Bstr(L"WmiMonitorBrightnessMethods"), 0, nullptr, &cls, nullptr)) ||
            FAILED(cls->GetMethod(L"WmiSetBrightness", 0, &inDef, nullptr)) || !inDef || FAILED(inDef->SpawnInstance(0, &in)))
            return false;
        VARIANT path, timeout, brightness;
        VariantInit(&path);
        VariantInit(&timeout);
        VariantInit(&brightness);
        timeout.vt = VT_I4;  // uint32 seconds; 0 keeps it
        timeout.lVal = 0;
        brightness.vt = VT_UI1;
        brightness.bVal = (BYTE)std::clamp(level, 0, 100);
        bool ok = SUCCEEDED(target->Get(L"__PATH", 0, &path, nullptr, nullptr)) && path.vt == VT_BSTR &&
                  SUCCEEDED(in->Put(L"Timeout", 0, &timeout, 0)) && SUCCEEDED(in->Put(L"Brightness", 0, &brightness, 0));
        ok = ok && SUCCEEDED(wmi_->ExecMethod(path.bstrVal, Bstr(L"WmiSetBrightness"), 0, nullptr, in.Get(), nullptr, nullptr));
        VariantClear(&path);
        return ok;
    }

private:
    ComPtr<IWbemClassObject> First(const wchar_t *query) {
        ComPtr<IEnumWbemClassObject> e;
        ComPtr<IWbemClassObject> o;
        ULONG n = 0;
        if (!wmi_ || FAILED(wmi_->ExecQuery(Bstr(L"WQL"), Bstr(query), WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                            nullptr, &e)) ||
            e->Next(2000, 1, &o, &n) != WBEM_S_NO_ERROR || n != 1)
            return nullptr;
        return o;
    }

    ComPtr<IWbemServices> wmi_;
};

}  // namespace

int SystemControl::LevelAfter(int level, How how, int amount) {
    if (how == How::Set) return std::clamp(amount, 0, 100);
    if (how == How::Step) return level < 0 ? -1 : std::clamp(level + amount, 0, 100);
    return level;
}

void SystemControl::Start() {
    if (thread_.joinable()) return;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!wake_) return;
    stop_ = false;
    thread_ = std::thread([this] { Run(); });
}

void SystemControl::Stop() {
    if (thread_.joinable()) {
        stop_ = true;
        SetEvent(wake_);
        thread_.join();
    }
    if (wake_) CloseHandle(wake_);
    wake_ = nullptr;
}

void SystemControl::Do(const al::alc::SystemAction &a) {
    std::lock_guard<std::mutex> hold(lock_);
    auto ask = [&](int *set, int *step, float *level) {
        if (a.how == How::Set) {
            *set = a.amount;
            *step = 0;
        } else if (*set >= 0) {
            *set = LevelAfter(*set, How::Step, a.amount);
        } else {
            *step = std::clamp(*step + a.amount, -100, 100);
        }
        const int after = LevelAfter(PercentOf(*level), a.how, a.amount);
        if (after >= 0) *level = after / 100.0f;
    };
    if (a.what == What::Volume) {
        ask(&volumeSet_, &volumeStep_, &now_.volume);
        // Turning the volume up or down unmutes it, as Windows' own slider does.
        muteWanted_ = 0;
        now_.mute = false;
    } else if (a.what == What::Mute) {
        now_.mute = !now_.mute;
        muteWanted_ = now_.mute ? 1 : 0;
    } else if (a.what == What::Brightness) {
        ask(&brightnessSet_, &brightnessStep_, &now_.brightness);
    } else {
        return;
    }
    ++asked_;
    changed_ = true;
    if (wake_) SetEvent(wake_);
}

bool SystemControl::Read(al::data::System *out) {
    std::lock_guard<std::mutex> hold(lock_);
    if (!changed_) return false;
    changed_ = false;
    *out = now_;
    return true;
}

void SystemControl::Run() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Endpoint endpoint;
    Brightness brightness;
    ULONGLONG deviceAt = 0, brightnessAt = 0, wmiAt = 0;
    bool firstDevice = true;
    std::wstring wanted;     // the device asked for last
    std::wstring saidVolume;  // what was last logged of each, so a lasting state is logged once
    int saidBrightness = -2;
    int bright = -1;
    while (!stop_) {
        const ULONGLONG now = GetTickCount64();
        if (firstDevice || now - deviceAt >= kDeviceMs) {
            deviceAt = now;
            const std::wstring id = AudioSystem::ListeningDevice();
            if (firstDevice || id != wanted || !endpoint.volume) {
                wanted = id;
                endpoint.Open(id, wake_);
                if (!endpoint.volume && !id.empty()) endpoint.Open(L"", wake_);  // gone: the system's default
                const std::wstring said = endpoint.volume ? L"the volume is " + endpoint.name + L"'s" : L"there is no output device to set the volume of";
                if (said != saidVolume) ALOG(L"system: %s", said.c_str());
                saidVolume = said;
            }
            firstDevice = false;
        }
        if (!brightness.connected() && (!wmiAt || now - wmiAt >= kNoBrightnessMs)) {
            wmiAt = now;
            bright = brightness.Connect() ? brightness.Read() : -1;
            if (bright < 0) brightness.Forget();  // no built-in screen: asked again in a while
            if ((bright >= 0) != (saidBrightness >= 0) || saidBrightness == -2)
                ALOG(L"system: %s", bright >= 0 ? L"the built-in screen's brightness can be set" : L"there is no screen whose brightness can be set");
            saidBrightness = bright;
            brightnessAt = now;
        }

        int volumeSet, volumeStep, brightnessSet, brightnessStep, muteWanted;
        unsigned asked;
        {
            std::lock_guard<std::mutex> hold(lock_);
            volumeSet = volumeSet_, volumeStep = volumeStep_, brightnessSet = brightnessSet_, brightnessStep = brightnessStep_;
            muteWanted = muteWanted_;
            volumeSet_ = -1, volumeStep_ = 0, brightnessSet_ = -1, brightnessStep_ = 0, muteWanted_ = -1;
            asked = asked_;
        }

        int volume = -1;
        bool mute = false;
        if (endpoint.volume) {
            float level = 0.0f;
            BOOL muted = FALSE;
            if (SUCCEEDED(endpoint.volume->GetMasterVolumeLevelScalar(&level))) volume = PercentOf(level);
            if (volumeSet >= 0 || (volumeStep != 0 && volume >= 0)) {
                const int to = volumeSet >= 0 ? volumeSet : LevelAfter(volume, How::Step, volumeStep);
                endpoint.volume->SetMasterVolumeLevelScalar(to / 100.0f, nullptr);
            }
            if (muteWanted >= 0) endpoint.volume->SetMute(muteWanted ? TRUE : FALSE, nullptr);
            if (SUCCEEDED(endpoint.volume->GetMasterVolumeLevelScalar(&level))) volume = PercentOf(level);
            if (SUCCEEDED(endpoint.volume->GetMute(&muted))) mute = muted != FALSE;
        }
        if (brightness.connected()) {
            if (brightnessSet >= 0 || (brightnessStep != 0 && bright >= 0)) {
                const int to = brightnessSet >= 0 ? brightnessSet : LevelAfter(bright, How::Step, brightnessStep);
                if (brightness.Set(to)) bright = to;
                brightnessAt = now;
            } else if (now - brightnessAt >= kBrightnessMs) {
                bright = brightness.Read();
                brightnessAt = now;
            }
        }
        {
            std::lock_guard<std::mutex> hold(lock_);
            // An action asked for while Windows was being asked is done on the next turn; until then
            // what it put stays.
            if (asked == asked_) {
                al::data::System read;
                read.volume = volume >= 0 ? volume / 100.0f : -1.0f;
                read.mute = mute;
                read.device = volume >= 0 ? endpoint.name : L"";
                read.brightness = bright >= 0 ? bright / 100.0f : -1.0f;
                if (read.volume != now_.volume || read.mute != now_.mute || read.device != now_.device ||
                    read.brightness != now_.brightness) {
                    now_ = read;
                    changed_ = true;
                }
            } else {
                SetEvent(wake_);
            }
        }
        WaitForSingleObject(wake_, kLookMs);
    }
    endpoint.Close();
    brightness.Forget();
    if (SUCCEEDED(com)) CoUninitialize();
}
