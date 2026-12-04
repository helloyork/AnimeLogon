// The parser's development session (dev.cpp): parser dev, a window with the component drawn as the
// lock screen draws it and a panel beside it, reached by alc through its control pipe (devpipe.h);
// and parser shot, the same session unseen for a few seconds, then a picture of it.
#pragma once

#include <map>
#include <string>

namespace animelogon::devtool {

struct DevArgs {
    std::wstring folder;   // the component's own folder (component.alc)
    std::wstring scratch;  // where the session keeps the store, crash counts, secrets, pictures
    std::wstring wallpaper, user;
    unsigned width = 0, height = 0;  // the display; the primary display's when 0
    bool startup = false;            // the sign-in screen at startup rather than a lock screen
    bool json = false;               // every line printed is a JSON object
    std::map<std::wstring, std::wstring> values;  // settings, by id
    // parser shot: no window shown, no panel, no pipe; after `seconds` the picture is written to
    // `shot` and the session ends. `store`: a JSON file whose object is the store to start with.
    // A component with <fetch>es is given up to `wait` seconds more for the first request of each
    // to end, and a second after the last for what it brought to be drawn.
    std::wstring shot, store;
    double seconds = 3;
    double wait = 15;
};

// Runs a session to its end; the exit code (alcprotocol.h). A second `parser dev` on a folder that
// has a session asks that one to come to the front, and ends with 0.
int RunDev(const DevArgs &args);

}  // namespace animelogon::devtool
