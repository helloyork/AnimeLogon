#include "animelogon/lockrestore.h"

#include <windows.h>

#include <vector>

#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"

namespace animelogon::lockrestore {
namespace {

constexpr const wchar_t *kProfileList = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList";
constexpr const wchar_t *kRecordKey = L"Software\\AnimeLogon\\LockScreen";
constexpr const wchar_t *kRunOnceKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce";
constexpr const wchar_t *kRunOnceValue = L"AnimeLogon.RestoreLockScreen";

constexpr const wchar_t *kUserKey = L"Software\\AnimeLogon";

// The script's head: what it is, and its one parameter, which PowerShell takes only before anything else.
constexpr const char kScriptHead[] = R"PS(# AnimeLogon was removed from this computer. This puts back the lock screen picture this account
# had before AnimeLogon set one, and Windows Spotlight if it was on. It runs once, at sign-in, as this
# account, from its RunOnce key, and deletes itself first. With -Purge (AnimeLogon was removed with
# its themes and settings) it also deletes what AnimeLogon left in this account: its settings, its
# folder and the profiles of its sandboxes.
param([switch] $Purge)
)PS";

// Deletes a file or a folder with what is in it, as the account running it, but for `$keep` (the full
// path of something in it) when given. A link -- a junction, a symbolic link, any reparse point -- goes
// as a link, never what it leads to: the entry's own attributes are read, and a link's folder is removed
// without being listed. In full language mode .NET's [IO.File] and [IO.Directory] do it. In constrained
// language mode (WDAC or AppLocker enforcing script rules), which allows no .NET calls, Get-Item reads
// the attributes, Remove-Item deletes files, links to files and folders emptied first, and cmd's rmdir
// a link to a folder, which Remove-Item would want to list first; its path goes through an environment
// variable, so that nothing in it is read as cmd syntax. 0x400 is FILE_ATTRIBUTE_REPARSE_POINT, 0x10
// FILE_ATTRIBUTE_DIRECTORY. ASCII.
constexpr const char kRemoveEntry[] = R"PS(function Remove-Entry([string] $path, [string] $keep = '') {
    if ($keep -and $path -eq $keep) { return }
    try {
        if ($ExecutionContext.SessionState.LanguageMode -eq 'FullLanguage') {
            $a = [int][IO.File]::GetAttributes($path)
            if ($a -band 0x400) {
                if ($a -band 0x10) { [IO.Directory]::Delete($path, $false) } else { [IO.File]::Delete($path) }
            } elseif ($a -band 0x10) {
                foreach ($child in [IO.Directory]::GetFileSystemEntries($path)) { Remove-Entry $child $keep }
                [IO.Directory]::Delete($path, $false)
            } else {
                [IO.File]::SetAttributes($path, [IO.FileAttributes]::Normal)
                [IO.File]::Delete($path)
            }
        } else {
            $a = [int](Get-Item -LiteralPath $path -Force -ErrorAction Stop).Attributes
            if (($a -band 0x400) -and ($a -band 0x10)) {
                $env:ANIMELOGON_REMOVE = $path
                Start-Process -FilePath "$env:SystemRoot\System32\cmd.exe" -ArgumentList '/d /c rmdir "%ANIMELOGON_REMOVE%"' -NoNewWindow -Wait
            } elseif ($a -band 0x400) {
                Remove-Item -LiteralPath $path -Force -ErrorAction Stop
            } elseif ($a -band 0x10) {
                # Each child by the folder's path as given and its own name, as GetFileSystemEntries above
                # gives it: FullName spells out a short (8.3) name in the path, which $keep would not match.
                foreach ($child in @(Get-ChildItem -LiteralPath $path -Force -ErrorAction Stop)) { Remove-Entry ($path + '\' + $child.Name) $keep }
                if (-not @(Get-ChildItem -LiteralPath $path -Force -ErrorAction Stop)) { Remove-Item -LiteralPath $path -Force -ErrorAction Stop }
            } else {
                Remove-Item -LiteralPath $path -Force -ErrorAction Stop
            }
        }
    } catch {}
}
)PS";

// Runs as the account, once, at its sign-in, after the head and Remove-Entry. Windows deletes the RunOnce
// value before running it.
constexpr const char kScriptBody[] = R"PS($ErrorActionPreference = 'SilentlyContinue'
# This file goes first, so that none of it stays whatever happens below.
Remove-Entry $PSCommandPath
$record = 'HKCU:\Software\AnimeLogon\LockScreen'
$r = Get-ItemProperty -Path $record
# Installed again since: the record, and everything else, stays for that install.
$installed = Test-Path 'HKLM:\SOFTWARE\AnimeLogon'
# The copy of the picture that a record which could not be put back still names.
$kept = $null
if ((-not $installed) -and $r -and $r.Recorded -eq 1) {
    $from = $null
    if ($r.File -and ($r.File -notmatch '\\AnimeLogon\\signin\\') -and (Test-Path -LiteralPath $r.File)) { $from = $r.File }
    elseif ($r.Copy -and (Test-Path -LiteralPath $r.Copy)) { $from = $r.Copy }
    $done = $true
    if ($from) {
        $done = $false
        Add-Type -AssemblyName System.Runtime.WindowsRuntime
        $ext = [System.WindowsRuntimeSystemExtensions].GetMethods()
        $op = ($ext | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
        $act = ($ext | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncAction' })[0]
        [void][Windows.Storage.StorageFile, Windows.Storage, ContentType = WindowsRuntime]
        [void][Windows.System.UserProfile.LockScreen, Windows.System.UserProfile, ContentType = WindowsRuntime]
        # Right after sign-in the lock screen settings may not answer yet.
        for ($i = 0; $i -lt 6 -and -not $done; $i++) {
            try {
                $t = $op.MakeGenericMethod([Windows.Storage.StorageFile]).Invoke($null, @([Windows.Storage.StorageFile]::GetFileFromPathAsync($from)))
                $t.Wait(-1) | Out-Null
                $a = $act.Invoke($null, @([Windows.System.UserProfile.LockScreen]::SetImageFileAsync($t.Result)))
                $a.Wait(-1) | Out-Null
                $done = $true
            } catch { Start-Sleep -Seconds 5 }
        }
    }
    if ($done) {
        # After the picture: setting it turned Spotlight off.
        if ($null -ne $r.Spotlight) {
            New-ItemProperty -Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager' -Name 'RotatingLockScreenEnabled' -Value ([int]$r.Spotlight) -PropertyType DWord -Force | Out-Null
        }
        if ($r.Copy) { Remove-Item -LiteralPath $r.Copy -Force }
        Remove-Item -Path $record -Recurse -Force
        $left = Get-Item -Path 'HKCU:\Software\AnimeLogon'
        if ($left -and $left.SubKeyCount -eq 0 -and $left.ValueCount -eq 0) { Remove-Item -Path 'HKCU:\Software\AnimeLogon' -Force }
    } elseif ($r.Copy) { $kept = $r.Copy }
}
if ($Purge -and -not $installed) {
    # The AppContainer profiles AnimeLogon's sandboxes ran in, which only this account can delete.
    Add-Type -Namespace AnimeLogon -Name Profiles -MemberDefinition '[DllImport("userenv.dll", CharSet = CharSet.Unicode)] public static extern int DeleteAppContainerProfile(string name);'
    $mappings = 'HKCU:\Software\Classes\Local Settings\Software\Microsoft\Windows\CurrentVersion\AppContainer\Mappings'
    $names = @(Get-ChildItem -Path $mappings | ForEach-Object { (Get-ItemProperty -Path $_.PSPath).Moniker } | Where-Object { $_ -like 'animelogon.*' })
    foreach ($name in $names) { [void][AnimeLogon.Profiles]::DeleteAppContainerProfile($name) }
    # Its settings, all but a record still waiting to be put back.
    $key = 'HKCU:\Software\AnimeLogon'
    if ($kept) {
        Get-ChildItem -Path $key | Where-Object { $_.PSChildName -ne 'LockScreen' } | Remove-Item -Recurse -Force
        Remove-ItemProperty -Path $key -Name * -Force
    } else {
        Remove-Item -Path $key -Recurse -Force
    }
    # Its folder, %LOCALAPPDATA%\AnimeLogon, where this file was, but for a copy still named by that
    # record. A folder that is itself a link goes as a link.
    # Both spelled out in full first, so that a short (8.3) name on one side and not the other cannot
    # hide the copy from Remove-Entry.
    $dir = (Get-Item -LiteralPath (Split-Path -Parent $PSCommandPath) -Force).FullName
    if ($kept) { $k = Get-Item -LiteralPath $kept -Force -ErrorAction SilentlyContinue; if ($k) { $kept = $k.FullName } }
    if ($dir) { Remove-Entry $dir $kept }
}
)PS";

// SeRestorePrivilege and SeBackupPrivilege, which loading and unloading another account's settings
// need, on for the life of this object only and then put back as they were: while they are on, a
// file this process opens for backup passes every permission it has.
class HivePrivileges {
public:
    HivePrivileges() {
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token_)) return;
        Two want{};
        for (const wchar_t *name : {SE_RESTORE_NAME, SE_BACKUP_NAME}) {
            LUID luid{};
            if (!LookupPrivilegeValueW(nullptr, name, &luid)) continue;
            want.p[want.count].Luid = luid;
            want.p[want.count].Attributes = SE_PRIVILEGE_ENABLED;
            ++want.count;
        }
        DWORD got = sizeof(previous_);
        adjusted_ = want.count && AdjustTokenPrivileges(token_, FALSE, reinterpret_cast<PTOKEN_PRIVILEGES>(&want), sizeof(previous_),
                                                        reinterpret_cast<PTOKEN_PRIVILEGES>(&previous_), &got);
    }
    ~HivePrivileges() {
        // PreviousState lists only what this changed: each goes back to what it was.
        if (adjusted_) AdjustTokenPrivileges(token_, FALSE, reinterpret_cast<PTOKEN_PRIVILEGES>(&previous_), 0, nullptr, nullptr);
        if (token_) CloseHandle(token_);
    }
    HivePrivileges(const HivePrivileges &) = delete;
    HivePrivileges &operator=(const HivePrivileges &) = delete;

private:
    struct Two {
        DWORD count;
        LUID_AND_ATTRIBUTES p[2];
    };
    HANDLE token_ = nullptr;
    bool adjusted_ = false;
    Two previous_{};
};

std::wstring ReadString(HKEY root, const wchar_t *key, const wchar_t *name) {
    wchar_t buffer[MAX_PATH * 2];
    DWORD size = sizeof(buffer);
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) return {};
    return buffer;
}

// The account's settings: HKU\<sid> while it is signed in, else its NTUSER.DAT loaded under a name
// of ours, unloaded again when this goes. A hive loaded here is a registry trust class of its own,
// so a symbolic link in it cannot lead into any other hive (HKLM's included); a signed-in account's
// can lead only into its own classes.
class Hive {
public:
    Hive(const std::wstring &sid, const std::wstring &profile) {
        if (RegOpenKeyExW(HKEY_USERS, sid.c_str(), 0, KEY_READ | KEY_WRITE, &root_) == ERROR_SUCCESS) return;
        root_ = nullptr;
        loaded_ = L"AnimeLogon." + sid;
        {
            const HivePrivileges privileges;
            error_ = (DWORD)RegLoadKeyW(HKEY_USERS, loaded_.c_str(), (profile + L"\\NTUSER.DAT").c_str());
        }
        if (error_ != ERROR_SUCCESS) {
            loaded_.clear();
            return;
        }
        error_ = (DWORD)RegOpenKeyExW(HKEY_USERS, loaded_.c_str(), 0, KEY_READ | KEY_WRITE, &root_);
        if (error_ != ERROR_SUCCESS) root_ = nullptr;
    }
    ~Hive() {
        if (root_) RegCloseKey(root_);
        if (!loaded_.empty()) {
            const HivePrivileges privileges;
            RegUnLoadKeyW(HKEY_USERS, loaded_.c_str());
        }
    }
    Hive(const Hive &) = delete;
    Hive &operator=(const Hive &) = delete;
    HKEY root() const { return root_; }
    DWORD error() const { return error_; }

private:
    HKEY root_ = nullptr;
    std::wstring loaded_;
    DWORD error_ = ERROR_SUCCESS;
};

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// With --purge: deletes AnimeLogon's key in the account's settings at once, but for a record still to
// be put back (`waiting`), which the one-time step needs. Its folder is not touched from here: the
// account deletes it itself, in that step.
void ClearAccount(HKEY root, bool waiting) {
    if (!waiting) {
        RegDeleteTreeW(root, kUserKey);
        RegDeleteKeyW(root, kUserKey);
    } else if (HKEY key = nullptr; RegOpenKeyExW(root, kUserKey, 0, KEY_READ | KEY_WRITE, &key) == ERROR_SUCCESS) {
        // Read first and deleted after: deleting changes what is being read.
        std::vector<std::wstring> subkeys, values;
        wchar_t name[256];
        for (DWORD i = 0;; ++i) {
            DWORD length = ARRAYSIZE(name);
            if (RegEnumKeyExW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            if (_wcsicmp(name, L"LockScreen") != 0) subkeys.emplace_back(name, length);
        }
        for (DWORD i = 0;; ++i) {
            DWORD length = ARRAYSIZE(name);
            if (RegEnumValueW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            values.emplace_back(name, length);
        }
        for (const std::wstring &s : subkeys) {
            RegDeleteTreeW(key, s.c_str());
            RegDeleteKeyW(key, s.c_str());
        }
        for (const std::wstring &v : values) RegDeleteValueW(key, v.c_str());
        RegCloseKey(key);
    }
}

LSTATUS SetString(HKEY root, const wchar_t *key, const wchar_t *name, const std::wstring &text) {
    HKEY h = nullptr;
    LSTATUS e = RegCreateKeyExW(root, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr);
    if (e != ERROR_SUCCESS) return e;
    e = RegSetValueExW(h, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(text.c_str()), (DWORD)((text.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
    return e;
}

}  // namespace

std::string Script() { return std::string(kScriptHead) + kRemoveEntry + kScriptBody; }

const char *RemoveEntryFunction() { return kRemoveEntry; }

std::wstring CommandFor(const std::wstring &scriptPath, bool purge) {
    wchar_t system[MAX_PATH];
    const UINT n = GetSystemDirectoryW(system, MAX_PATH);
    const std::wstring dir = n && n < MAX_PATH ? std::wstring(system, n) : std::wstring(L"C:\\Windows\\System32");
    return L"\"" + dir + L"\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoProfile -NonInteractive -WindowStyle Hidden "
           L"-ExecutionPolicy Bypass -File \"" + scriptPath + L"\"" + (purge ? L" -Purge" : L"");
}

DWORD PlaceStep(const std::wstring &profile, bool purge, const std::function<DWORD(const std::wstring &command)> &schedule,
                std::wstring *why) {
    // The profile folder itself is in a folder the account cannot change (C:\Users); everything below it
    // is the account's own, and each is opened by its name relative to the one above.
    const wchar_t *const folders[] = {L"AppData", L"Local", L"AnimeLogon"};
    std::vector<HANDLE> held;  // the profile folder, then each below it: held until the end
    std::wstring at = profile, w;
    DWORD e = ERROR_SUCCESS;
    HANDLE h = secure::OpenPlainDirectory(profile, &w);
    if (h == INVALID_HANDLE_VALUE) {
        e = GetLastError();
        *why = profile + L" " + w;
    } else {
        held.push_back(h);
    }
    bool made = false;  // AnimeLogon, made here
    for (const wchar_t *folder : folders) {
        if (e != ERROR_SUCCESS) break;
        at += L"\\";
        at += folder;
        const bool last = folder == folders[ARRAYSIZE(folders) - 1];
        h = secure::OpenPlainDirectoryIn(held.back(), folder, last, last ? &made : nullptr, &w);
        if (h == INVALID_HANDLE_VALUE) {
            e = GetLastError();
            *why = at + L" " + w;
        } else {
            held.push_back(h);
        }
    }
    const std::wstring path = at + L"\\" + kScriptName;
    // Whatever has the script's name there goes as it is, and the script is made new, never opened.
    if (e == ERROR_SUCCESS && (e = secure::DeleteEntryIn(held.back(), kScriptName, &w)) != ERROR_SUCCESS)
        *why = path + L" " + w;
    HANDLE file = INVALID_HANDLE_VALUE;
    if (e == ERROR_SUCCESS) {
        file = secure::CreateFileIn(held.back(), kScriptName);
        if (file == INVALID_HANDLE_VALUE) {
            e = GetLastError();
            *why = path + (e == ERROR_FILE_EXISTS ? std::wstring(L" was made again before the script could be")
                                                 : L" cannot be made (" + std::to_wstring(e) + L")");
        }
    }
    if (e == ERROR_SUCCESS) {
        const std::string script = Script();
        DWORD wrote = 0;
        if (!WriteFile(file, script.data(), (DWORD)script.size(), &wrote, nullptr) || wrote != script.size() || !FlushFileBuffers(file)) {
            e = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
            *why = path + L" cannot be written (" + std::to_wstring(e) + L")";
        }
    }
    if (e == ERROR_SUCCESS && (e = schedule(CommandFor(path, purge))) != ERROR_SUCCESS)
        *why = L"its RunOnce value cannot be written (" + std::to_wstring(e) + L")";
    // Nothing is left of a step that is not scheduled: the file goes, and the folder if it was made here.
    if (file != INVALID_HANDLE_VALUE) {
        if (e != ERROR_SUCCESS) secure::DeleteOpen(file);
        CloseHandle(file);
    }
    if (e != ERROR_SUCCESS && made && held.size() == ARRAYSIZE(folders) + 1) secure::DeleteOpen(held.back());
    for (auto it = held.rbegin(); it != held.rend(); ++it) CloseHandle(*it);
    return e;
}

int ScheduleForAccounts(int *unreachable, bool purge) {
    *unreachable = 0;
    HKEY list = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kProfileList, 0, KEY_READ | KEY_WOW64_64KEY, &list) != ERROR_SUCCESS) return 0;
    int scheduled = 0;
    wchar_t name[256];
    for (DWORD i = 0;; ++i) {
        DWORD length = ARRAYSIZE(name);
        if (RegEnumKeyExW(list, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        const std::wstring sid(name, length);
        if (sid.rfind(L"S-1-5-21-", 0) != 0) continue;  // people's accounts only
        std::wstring profile = ReadString(list, sid.c_str(), L"ProfileImagePath");
        wchar_t expanded[MAX_PATH * 2];
        if (!profile.empty() && ExpandEnvironmentStringsW(profile.c_str(), expanded, ARRAYSIZE(expanded))) profile = expanded;
        if (profile.empty() || GetFileAttributesW(profile.c_str()) == INVALID_FILE_ATTRIBUTES) continue;

        Hive hive(sid, profile);
        if (!hive.root()) {
            ALOG(L"lock screen: the settings of %s cannot be read (%lu)", sid.c_str(), hive.error());
            ++*unreachable;
            continue;
        }
        DWORD recorded = 0, size = sizeof(recorded);
        const bool waiting =
            RegGetValueW(hive.root(), kRecordKey, L"Recorded", RRF_RT_REG_DWORD, nullptr, &recorded, &size) == ERROR_SUCCESS && recorded;
        HKEY own = nullptr;
        const bool hasKey = RegOpenKeyExW(hive.root(), kUserKey, 0, KEY_READ, &own) == ERROR_SUCCESS;
        if (own) RegCloseKey(own);
        // Anything of AnimeLogon's left: the AppContainer profiles of its sandboxes, which only the
        // account can delete and which are not looked for here, may be among it. Whether the account's
        // folder is there is only asked here; nothing in it is deleted from here.
        const bool left = purge && (hasKey || Exists(profile + L"\\AppData\\Local\\AnimeLogon"));
        if (!waiting && !left) continue;  // nothing of AnimeLogon's set, or already put back
        if (left) ClearAccount(hive.root(), waiting);
        // The script into the account's %LOCALAPPDATA%\AnimeLogon, never through a link, and while it is
        // held there, the command that runs it into the account's RunOnce. An account whose way there is
        // not plain gets neither, and keeps a record still to be put back for a later install.
        std::wstring why;
        const DWORD e = PlaceStep(profile, purge, [&](const std::wstring &command) {
            return (DWORD)SetString(hive.root(), kRunOnceKey, kRunOnceValue, command);
        }, &why);
        if (left)
            ALOG(L"uninstall: AnimeLogon's settings in %s deleted%s", sid.c_str(),
                 waiting ? L", but for its lock screen record" : L"");
        if (e == ERROR_SUCCESS) {
            ++scheduled;
            if (waiting) ALOG(L"lock screen: %s gets its own picture back at its next sign-in", sid.c_str());
            if (left) ALOG(L"uninstall: the rest of what AnimeLogon left in %s goes at its next sign-in", sid.c_str());
        } else {
            ++*unreachable;
            ALOG(L"lock screen: %s is given no one-time step: %s (%lu)", sid.c_str(), why.c_str(), e);
        }
    }
    RegCloseKey(list);
    return scheduled;
}

}  // namespace animelogon::lockrestore
