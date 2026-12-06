// A line editor on the console alc runs on, for alc dev's console: what the session prints goes above
// the line being typed, which is drawn again beneath it. It needs a console for both input and
// output, and one that takes VT sequences (Windows 10 and later, Windows Terminal, the terminal of VS
// Code); Open says when there is none, and alc dev then runs without a console as before.
#pragma once

#include <windows.h>

#include <mutex>
#include <string>
#include <vector>

#include "lineedit.h"

namespace alc {

class Console {
public:
    ~Console() { Close(); }
    // Takes the console: keys come one at a time, Ctrl+C among them. False, changing nothing, when
    // alc's input or output is not a console, or the console takes no VT sequences.
    bool Open(const std::wstring &prompt, const std::vector<std::wstring> &commands);
    // The console's modes as they were.
    void Close();

    // Prints `text` (any number of lines) above the line being typed. From any thread.
    void Print(const std::wstring &text);
    // Prints it in the colour of what went wrong.
    void Complain(const std::wstring &text);
    // Empties the screen.
    void Clear();

    // The next line typed. False when Ctrl+C was pressed, the console has no more input, or Stop was
    // called from another thread.
    bool Read(std::wstring *line);
    // Makes Read give up: the session ended.
    void Stop();

private:
    void Key(const KEY_EVENT_RECORD &key, bool *done, bool *cancel);
    // What draws the prompt and the line in place of what was drawn before, and what takes it away
    // again; lock_ held.
    std::wstring Drawn();
    std::wstring Erased();
    void Write(const std::wstring &s);
    int Width();

    HANDLE in_ = nullptr, out_ = nullptr;
    DWORD inMode_ = 0, outMode_ = 0;
    bool open_ = false;
    HANDLE stop_ = nullptr;
    std::mutex lock_;
    LineEdit edit_;
    std::wstring prompt_;
    std::vector<std::wstring> commands_;
    bool reading_ = false;  // the line is on the screen
    int row_ = 0;           // the row the cursor is on, counted from the prompt's
    wchar_t high_ = 0;      // the first half of a surrogate pair typed
    std::vector<INPUT_RECORD> pending_;  // what was typed after the last line's Enter, as a paste is
};

}  // namespace alc
