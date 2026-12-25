// transcode::RunApart and the child it starts (transcode.h).
//
// The parent hands the child, by inheritance and nothing else: the write end of a pipe for the
// child's standard output, an event it sets to cancel, and, for a video read where it lies in a
// theme package, a read-only handle to that file. The child reports on its standard output, one
// UTF-8 line each:
//   p <0..1000>   how far it has come
//   hw            the picture was encoded on the graphics card
//   copied        the picture was copied as it is
//   w <message>   something the person should know about what was made (Result::warning)
//   ok            done; outputDir holds what Run writes
//   e <message>   failed, with what the person is to read
// A child that ends without "ok" or "e" has crashed, or was ended. A graphics card's driver can take
// the whole process down inside its encoder, where the conversion can no longer fall back to the
// processor itself, so the parent then starts a second child that converts on the processor only.
// The child is in a job object that ends it when the parent's handle to the job closes, so it never
// outlives the settings app.
#include "transcode.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "hdrimport.h"

using namespace animelogon;

namespace transcode {
namespace {

// How long a cancelled child has to stop on its own before it is ended.
constexpr DWORD kCancelGraceMs = 10000;

// One argument as CommandLineToArgvW reads it back.
std::wstring Quote(const std::wstring &arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}

std::wstring HandleText(HANDLE h) { return std::to_wstring((unsigned long long)(uintptr_t)h); }

HANDLE HandleFrom(const std::wstring &text) {
    long long v = 0;
    return ParseInt(text, &v) && v > 0 ? (HANDLE)(uintptr_t)v : nullptr;
}

std::wstring ThisProgram() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
        if (!n) return L"";
        if (n < path.size()) return path.substr(0, n);
        path.resize(path.size() * 2);
    }
}

void Say(HANDLE out, const std::string &line) {
    const std::string bytes = line + "\n";
    DWORD wrote = 0;
    WriteFile(out, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr);
}

struct Owned {
    HANDLE h = nullptr;
    Owned() = default;
    explicit Owned(HANDLE handle) : h(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
    Owned(const Owned &) = delete;
    Owned &operator=(const Owned &) = delete;
    ~Owned() { Close(); }
    void Close() {
        if (h) CloseHandle(h);
        h = nullptr;
    }
};

Result Failed(const std::wstring &why) {
    Result r;
    r.error = why.empty() ? i18n::Tr("transcode.error.failed") : why;
    return r;
}

// One child, converting the way `path` says. `ended` is set when it ended without a result and
// was not cancelled: it crashed, or something other than this process ended it.
Result Attempt(const Source &source, const std::wstring &outputDir, const std::wstring &displayName,
               const std::atomic<bool> &cancel, const std::function<void(double)> &progress,
               const std::wstring &exe, Path path, bool hdr, bool forHere, bool *ended) {
    *ended = false;
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    if (exe.empty() || !CreatePipe(&readEnd, &writeEnd, &inherit, 0)) {
        ALOG(L"transcode: no pipe for the child (%lu)", GetLastError());
        return Failed(L"");
    }
    Owned reader(readEnd), writer(writeEnd);
    SetHandleInformation(reader.h, HANDLE_FLAG_INHERIT, 0);
    Owned stop(CreateEventW(&inherit, TRUE, FALSE, nullptr));
    Owned file;
    const bool inPlace = source.file != INVALID_HANDLE_VALUE && source.file != nullptr;
    if (inPlace && !DuplicateHandle(GetCurrentProcess(), source.file, GetCurrentProcess(), &file.h, 0, TRUE,
                                    DUPLICATE_SAME_ACCESS)) {
        file.h = nullptr;
        ALOG(L"transcode: the source's handle cannot be handed on (%lu)", GetLastError());
        return Failed(L"");
    }
    if (!stop.h) return Failed(L"");

    // Only these handles go to the child, whatever else this process has open and inheritable.
    std::vector<HANDLE> handed{writer.h, stop.h};
    if (file.h) handed.push_back(file.h);
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<uint8_t> listBytes(size);
    auto *list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(listBytes.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return Failed(L"");
    const bool listed = UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handed.data(),
                                                  handed.size() * sizeof(HANDLE), nullptr, nullptr);

    std::wstring command = Quote(exe) + L" " + kChildSwitch;
    for (const std::wstring &a :
         {std::wstring(i18n::Tag(i18n::Current())), log::Path(), outputDir, displayName,
          !source.name.empty() ? source.name : source.path.substr(source.path.find_last_of(L"\\/") + 1), source.path,
          file.h ? HandleText(file.h) : std::wstring(L"0"), std::to_wstring(inPlace ? source.offset : 0),
          std::to_wstring(inPlace ? source.size : 0), HandleText(stop.h),
          std::wstring(hdr && !forHere ? (path == Path::Cpu ? L"hdr-try-cpu" : L"hdr-try-auto")
                       : hdr ? (path == Path::Cpu ? L"hdr-cpu" : L"hdr-auto") : (path == Path::Cpu ? L"cpu" : L"auto"))})
        command += L" " + Quote(a.empty() ? L"-" : a);

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = writer.h;
    si.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    const BOOL started =
        listed && CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                 BELOW_NORMAL_PRIORITY_CLASS | CREATE_SUSPENDED | CREATE_NO_WINDOW |
                                     EXTENDED_STARTUPINFO_PRESENT,
                                 nullptr, nullptr, &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(list);
    if (!started) {
        ALOG(L"transcode: the child cannot be started (%lu)", GetLastError());
        return Failed(L"");
    }
    Owned process(pi.hProcess), thread(pi.hThread);
    // Ended with this process, or when this process closes the job.
    Owned job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.h || !SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
        !AssignProcessToJobObject(job.h, process.h)) {
        ALOG(L"transcode: the child cannot be put in a job (%lu)", GetLastError());
        TerminateProcess(process.h, 1);
        return Failed(L"");
    }
    // Cancelled already: the child stops before it starts.
    if (cancel.load()) SetEvent(stop.h);
    ResumeThread(thread.h);
    thread.Close();
    // This process keeps no copy of what the child writes to, so the pipe ends when the child does.
    writer.Close();
    file.Close();

    std::atomic<bool> finished{false};
    std::thread watcher([&] {
        ULONGLONG cancelledAt = 0;
        while (!finished.load()) {
            if (cancel.load() && !cancelledAt) {
                SetEvent(stop.h);
                cancelledAt = GetTickCount64();
            }
            if (cancelledAt && GetTickCount64() - cancelledAt > kCancelGraceMs) {
                ALOG(L"transcode: the child did not stop when asked; ending it");
                TerminateJobObject(job.h, 1);
                return;
            }
            Sleep(50);
        }
    });
    // Waited for however this ends, a want of memory while the child is heard among them.
    const struct Join {
        std::atomic<bool> &finished;
        std::thread &watcher;
        ~Join() {
            finished = true;
            if (watcher.joinable()) watcher.join();
        }
    } join{finished, watcher};

    Result r;
    bool answered = false;
    std::string pending;
    char buffer[4096];
    DWORD got = 0;
    while (ReadFile(reader.h, buffer, sizeof(buffer), &got, nullptr) && got) {
        pending.append(buffer, got);
        for (size_t end; (end = pending.find('\n')) != std::string::npos; pending.erase(0, end + 1)) {
            const std::string line = pending.substr(0, end);
            if (line.rfind("p ", 0) == 0) {
                if (progress) progress(std::clamp(std::atoi(line.c_str() + 2), 0, 1000) / 1000.0);
            } else if (line == "copied") {
                r.copied = true;
            } else if (line == "hw") {
                r.hardware = true;
            } else if (line.rfind("w ", 0) == 0) {
                r.warning = FromUtf8(line.substr(2));
            } else if (line == "ok") {
                r.ok = answered = true;
            } else if (line.rfind("e ", 0) == 0) {
                r.ok = false;
                r.error = FromUtf8(line.substr(2));
                answered = true;
            }
        }
    }
    WaitForSingleObject(process.h, INFINITE);
    finished = true;
    watcher.join();
    DWORD code = 0;
    GetExitCodeProcess(process.h, &code);
    if (cancel.load()) return Failed(i18n::Tr("error.cancelled"));
    if (!answered) {
        ALOG(L"transcode: the child ended (exit code 0x%08lX) without a result", code);
        *ended = true;
        return Failed(L"");
    }
    if (!r.ok) return Failed(r.error);
    std::vector<uint8_t> ini;
    if (!secure::ReadFileBytes(outputDir + L"\\wallpaper.ini", &ini, 64 * 1024) ||
        !ParseWallpaperInfo(FromUtf8(std::string(ini.begin(), ini.end())), &r.info)) {
        ALOG(L"transcode: the child's wallpaper.ini cannot be read back");
        return Failed(L"");
    }
    return r;
}

}  // namespace

Result RunApart(const Source &source, const std::wstring &outputDir, const std::wstring &displayName,
                const std::atomic<bool> &cancel, const std::function<void(double)> &progress,
                const std::wstring &program, bool hdr, bool forHere) {
    const std::wstring exe = program.empty() ? ThisProgram() : program;
    bool ended = false;
    Result r = Attempt(source, outputDir, displayName, cancel, progress, exe, Path::Auto, hdr, forHere, &ended);
    if (!ended) return r;
    // Whatever the first child left half written goes; outputDir holds only what Run writes, or what an HDR
    // video's staging writes (hdrimport.h) and works with.
    for (const wchar_t *name : {L"video.mp4", L"video.mp4.encoded.mp4", L"audio.wav", L"wallpaper.ini", L"hdr.mp4", L"still.bmp",
                                L"fallback.mp4", L"fallback.mp4.encoded.mp4", L"hevc.av1.mp4"})
        DeleteFileW((outputDir + L"\\" + name).c_str());
    ALOG(L"transcode: converting again on the processor, in a new child");
    if (progress) progress(0.0);
    return Attempt(source, outputDir, displayName, cancel, progress, exe, Path::Cpu, hdr, forHere, &ended);
}

int RunChild(const std::vector<std::wstring> &args) {
    const std::wstring &mode = args.size() == 11 ? args[10] : std::wstring();
    if (mode != L"auto" && mode != L"cpu" && mode != L"hdr-auto" && mode != L"hdr-cpu" && mode != L"hdr-try-auto" && mode != L"hdr-try-cpu") return 2;
    // A crash in a codec or driver ends this child quietly, without Windows' "stopped working"
    // window; the settings app converts again or tells the person itself.
    SetErrorMode(SetErrorMode(0) | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    auto value = [&](size_t i) { return args[i] == L"-" ? std::wstring() : args[i]; };
    i18n::Lang lang;
    if (i18n::FromTag(args[0], &lang)) i18n::Use(lang);
    if (!value(1).empty()) log::Open(value(1));
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    const HANDLE stop = HandleFrom(args[9]);
    if (!out || out == INVALID_HANDLE_VALUE || !stop) return 2;

    Source source;
    source.name = value(4);
    source.path = value(5);
    if (const HANDLE file = HandleFrom(args[6])) {
        long long offset = 0, size = 0;
        if (!ParseInt(args[7], &offset) || !ParseInt(args[8], &size) || offset < 0 || size <= 0) return 2;
        source.file = file;
        source.offset = (uint64_t)offset;
        source.size = (uint64_t)size;
    }
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::atomic<bool> cancel{WaitForSingleObject(stop, 0) == WAIT_OBJECT_0}, done{false};
    std::thread watcher([&] {
        while (!done.load())
            if (WaitForSingleObject(stop, 100) == WAIT_OBJECT_0) {
                cancel = true;
                return;
            }
    });
    int last = -1;
    Options options;
    if (mode == L"cpu" || mode == L"hdr-cpu" || mode == L"hdr-try-cpu") options.path = Path::Cpu;
    const auto progress = [&](double f) {
        const int permille = (int)(std::clamp(f, 0.0, 1.0) * 1000);
        if (permille == last) return;
        last = permille;
        Say(out, "p " + std::to_string(permille));
    };
    const Result r = mode.rfind(L"hdr-", 0) == 0 ? hdrimport::Import(source, value(2), value(3), cancel, progress, options.path, mode.rfind(L"hdr-try-", 0) != 0)
                                                 : Run(source, value(2), value(3), cancel, progress, options);
    done = true;
    watcher.join();
    if (r.hardware) Say(out, "hw");
    if (r.copied) Say(out, "copied");
    if (!r.warning.empty()) {
        std::string warning = ToUtf8(r.warning);
        for (char &c : warning)
            if (c == 10 || c == 13) c = 32;
        Say(out, "w " + warning);
    }
    std::string why = ToUtf8(r.error);
    for (char &c : why)
        if (c == 10 || c == 13) c = 32;  // one line per message
    Say(out, r.ok ? std::string("ok") : "e " + why);
    if (SUCCEEDED(co)) CoUninitialize();
    return r.ok ? 0 : cancel.load() ? 3 : 1;
}

}  // namespace transcode
