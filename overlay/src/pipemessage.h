// One message from the agent's pipe (animelogon/live.h), a pipe in message mode read overlapped: a
// text message is at most live::kMaxBytes, and a picture (animelogon/livepicture.h), which is longer,
// is read on to its end as far as live::kMaxPictureMessageBytes. Header-only, so that a test reads
// from a pipe of its own as the service reads from the agent's.
#pragma once

#include <windows.h>

#include <algorithm>
#include <functional>
#include <string>

#include "animelogon/live.h"
#include "animelogon/livepicture.h"

namespace pipemessage {

enum class Result {
    Message,   // `out` holds a whole message
    Gone,      // the other end went away, or the read failed
    TooLong,   // longer than a message of its kind may be: the rest of it is left unread
    Stopping,  // `wait` said to stop; the read in progress has been cancelled
};

// Reads the next message from `pipe` into `out`. `wait` waits for the overlapped call in progress on
// `ov` (its event) and returns false when the reader is stopping, having cancelled that call.
inline Result Read(HANDLE pipe, OVERLAPPED &ov, const std::function<bool()> &wait, std::string *out) {
    using namespace animelogon;
    out->clear();
    size_t limit = live::kMaxBytes;
    DWORD e = ERROR_MORE_DATA;
    while (e == ERROR_MORE_DATA) {
        const size_t at = out->size();
        if (at >= limit) return Result::TooLong;
        const DWORD chunk = (DWORD)std::min<size_t>(at ? 64 * 1024 : live::kMaxBytes, limit - at);
        out->resize(at + chunk);
        ResetEvent(ov.hEvent);
        DWORD got = 0;
        BOOL ok = ReadFile(pipe, out->data() + at, chunk, nullptr, &ov);
        e = ok ? ERROR_SUCCESS : GetLastError();
        if (e == ERROR_IO_PENDING && !wait()) return Result::Stopping;
        // Finished at once or since: how many bytes came, and whether more of the message waits.
        if (e == ERROR_SUCCESS || e == ERROR_MORE_DATA || e == ERROR_IO_PENDING) {
            ok = GetOverlappedResult(pipe, &ov, &got, FALSE);
            e = ok ? ERROR_SUCCESS : GetLastError();
        }
        out->resize(at + (e == ERROR_SUCCESS || e == ERROR_MORE_DATA ? got : 0));
        // A picture goes on past a text's length.
        if (e == ERROR_MORE_DATA && at == 0 && live::IsPictureMessage(*out)) limit = live::kMaxPictureMessageBytes;
    }
    return e == ERROR_SUCCESS ? Result::Message : Result::Gone;
}

}  // namespace pipemessage
