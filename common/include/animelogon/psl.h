// The Public Suffix List (vendor/psl): the names under which anybody may register a name of their
// own -- com, co.uk, github.io -- so that the addresses a component declares (netallow.h) cannot cover one
// whole with a wildcard. The list is kept inside the program, built from the vendored file.
#pragma once

#include <string_view>

namespace animelogon::psl {

// Whether `host` -- lowercase ASCII, an IDN in its punycode form, no trailing dot -- is a public
// suffix: the list's rules as publicsuffix.org gives them, wildcards and exceptions included, and a
// name of one label that no rule names is one (the default rule "*").
bool IsPublicSuffix(std::wstring_view host);

}  // namespace animelogon::psl
