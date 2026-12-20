// What a program of AnimeLogon's takes from its own folder: a library it loads, a program it starts.
//
// Windows goes by a file's name alone. A copy of one of these programs, put into a folder beside a
// file somebody else made under the expected name, would load or start that file, and with a
// signature on the program it would look like AnimeLogon's doing. So what is taken from the folder
// is first checked to be the file the program was built with.
#pragma once

#include <windows.h>

#include <string>

namespace animelogon::beside {

// The SHA-256 of a 64-bit program's or library's file as Authenticode takes it, as 64 lowercase hex
// digits: of everything but the checksum, the place in the headers that says where the signature
// is, and the signature itself. Signing the file therefore leaves it as it was. Empty when the file
// is no such file, or holds anything after its signature. cmake/program-digest.mjs computes the
// same while building.
std::wstring Digest(HANDLE file);

// Whether the program at `path` carries a signature. Whether Windows trusts it is not asked.
bool CarriesSignature(const std::wstring &path);
// Whether the program at `path` may carry one: false only when it reads as a program that carries
// none. One that cannot be opened or read counts as signed, for those who ask in order to hold a
// signed program to more than an unsigned one.
bool MayCarrySignature(const std::wstring &path);

// A file held open so that nobody can write to it for as long as this lives. It can still be
// renamed or deleted, as an upgrade does to a file in use.
class Held {
public:
    Held() = default;
    ~Held();
    Held(const Held &) = delete;
    Held &operator=(const Held &) = delete;

    // Opens `path` and compares its Digest with `digest`; false with `why` when it is another file.
    bool Open(const std::wstring &path, const std::wstring &digest, std::wstring *why);

private:
    HANDLE file_ = INVALID_HANDLE_VALUE;
};

// Loads the library `name` from this program's own folder if its Digest is `digest`, and what it
// imports from System32 only. Null, with `why`, when it is missing or another file.
HMODULE Load(const wchar_t *name, const std::wstring &digest, std::wstring *why);

}  // namespace animelogon::beside
