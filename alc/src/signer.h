// Who signed a program, for alc update: an alc that carries a signature replaces itself only with a
// file Windows trusts the signature of, signed under the same name. One that carries none (a build
// from source) takes what its source lists, as before.
#pragma once

#include <windows.h>

#include <string>

namespace alc {

// The name on the certificate that signed the program at `path`, when Windows trusts the signature
// (the file as it is, its chain, its timestamp); empty with `why` when it carries none or Windows
// does not trust it. `file`, when given, is the file held open, so that what is checked is what is
// used afterwards.
std::wstring TrustedSigner(const std::wstring &path, HANDLE file, std::wstring *why);

// What alc update decides from the two signatures. `signedNow` says whether the running alc
// carries a signature at all; `ours` and `theirs` are TrustedSigner's answers for it and for the
// download named `asset`, with `oursWhy` and `theirsWhy` where they are empty. False with `why`
// when the download must not replace the running alc.
bool UpdateMayReplace(bool signedNow, const std::wstring &ours, const std::wstring &oursWhy, const std::wstring &theirs,
                      const std::wstring &theirsWhy, const std::wstring &asset, std::wstring *why);

}  // namespace alc
