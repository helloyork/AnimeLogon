#include "assoc.h"

#include <shlobj.h>

namespace assoc {

namespace {

std::wstring OpenWith(const Type &type) { return std::wstring(type.extension) +L"\\OpenWithProgids"; }

bool Same(const std::wstring &a, const std::wstring &b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }

// The registry under `root`\`base`, in its 64-bit view (KEY_WOW64_64KEY means nothing where a key
// is not redirected).
class Registry final : public Classes {
public:
    Registry(HKEY root, std::wstring base) : root_(root), base_(std::move(base)) {}

    bool Get(const std::wstring &key, const std::wstring &name, std::wstring *data) override {
        const DWORD flags = RRF_RT_ANY | RRF_NOEXPAND | RRF_SUBKEY_WOW6464KEY;
        DWORD type = 0, size = 0;
        if (RegGetValueW(root_, Path(key).c_str(), name.c_str(), flags, &type, nullptr, &size) != ERROR_SUCCESS) return false;
        std::wstring text(size / sizeof(wchar_t) + 1, L'\0');
        size = (DWORD)(text.size() * sizeof(wchar_t));
        if (RegGetValueW(root_, Path(key).c_str(), name.c_str(), flags, &type, text.data(), &size) != ERROR_SUCCESS ||
            (type != REG_SZ && type != REG_EXPAND_SZ)) {
            *data = L"?";
            return true;
        }
        text.resize(wcsnlen(text.c_str(), text.size()));
        *data = text;
        return true;
    }

    DWORD Set(const std::wstring &key, const std::wstring &name, const std::wstring &data) override {
        HKEY k = nullptr;
        DWORD e = RegCreateKeyExW(root_, Path(key).c_str(), 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &k, nullptr);
        if (e != ERROR_SUCCESS) return e;
        e = RegSetValueExW(k, name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE *>(data.c_str()),
                           (DWORD)((data.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(k);
        return e;
    }

    DWORD DeleteValue(const std::wstring &key, const std::wstring &name) override {
        HKEY k = nullptr;
        DWORD e = RegOpenKeyExW(root_, Path(key).c_str(), 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &k);
        if (e == ERROR_SUCCESS) {
            e = RegDeleteValueW(k, name.c_str());
            RegCloseKey(k);
        }
        return e == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : e;
    }

    DWORD DeleteTree(const std::wstring &key) override {
        HKEY base = nullptr;
        DWORD e = RegOpenKeyExW(root_, base_.c_str(), 0,
                                DELETE | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY, &base);
        if (e == ERROR_SUCCESS) {
            e = RegDeleteTreeW(base, key.c_str());
            RegCloseKey(base);
        }
        return e == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : e;
    }

    DWORD DeleteIfEmpty(const std::wstring &key) override {
        HKEY k = nullptr;
        DWORD e = RegOpenKeyExW(root_, Path(key).c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &k);
        if (e == ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;
        if (e != ERROR_SUCCESS) return e;
        DWORD subkeys = 0, values = 0;
        e = RegQueryInfoKeyW(k, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
        RegCloseKey(k);
        if (e != ERROR_SUCCESS || subkeys || values) return e;
        e = RegDeleteKeyExW(root_, Path(key).c_str(), KEY_WOW64_64KEY, 0);
        return e == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : e;
    }

private:
    std::wstring Path(const std::wstring &key) const { return base_ + L"\\" + key; }

    HKEY root_;
    std::wstring base_;
};

}  // namespace

std::vector<Entry> Entries(const std::wstring &installDir, const std::wstring &typeName, const Type &type) {
    const std::wstring app = L"\"" + installDir + L"\\animelogon.exe\"";
    const std::wstring progId = type.progId;
    return {
        {progId, L"", typeName},
        {progId + L"\\DefaultIcon", L"", app + L",0"},
        // The settings app imports the package, or installs the plugin, it is given, in the window
        // already open if there is one.
        {progId + L"\\shell\\open\\command", L"", app + L" \"%1\""},
        {type.extension, L"", progId, true},
        // Offered under Open with even where another program is the default.
        {OpenWith(type), progId, L""},
    };
}

std::unique_ptr<Classes> MachineClasses() { return RegistryClasses(HKEY_LOCAL_MACHINE, L"Software\\Classes"); }

std::unique_ptr<Classes> RegistryClasses(HKEY root, const std::wstring &base) { return std::make_unique<Registry>(root, base); }

DWORD Register(Classes &classes, const std::wstring &installDir, const std::wstring &typeName, const Type &type) {
    DWORD first = ERROR_SUCCESS;
    auto note = [&](DWORD e) {
        if (e != ERROR_SUCCESS && first == ERROR_SUCCESS) first = e;
    };
    note(classes.DeleteTree(type.progId));
    for (const Entry &entry : Entries(installDir, typeName, type)) {
        std::wstring have;
        if (entry.ifFree && classes.Get(entry.key, entry.name, &have) && !have.empty() && !Same(have, entry.data)) continue;
        note(classes.Set(entry.key, entry.name, entry.data));
    }
    return first;
}

DWORD Unregister(Classes &classes, const Type &type) {
    DWORD first = ERROR_SUCCESS;
    auto note = [&](DWORD e) {
        if (e != ERROR_SUCCESS && first == ERROR_SUCCESS) first = e;
    };
    note(classes.DeleteTree(type.progId));
    note(classes.DeleteValue(OpenWith(type), type.progId));
    note(classes.DeleteIfEmpty(OpenWith(type)));
    if (IsDefault(classes, type)) note(classes.DeleteValue(type.extension, L""));
    note(classes.DeleteIfEmpty(type.extension));
    return first;
}

bool IsDefault(Classes &classes, const Type &type) {
    std::wstring have;
    return classes.Get(type.extension, L"", &have) && Same(have, type.progId);
}

void Notify() { SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr); }

}  // namespace assoc
