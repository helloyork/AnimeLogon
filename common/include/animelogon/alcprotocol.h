// The protocol between alc, the component developer's command line, and the parser program an
// installed AnimeLogon carries (parser.exe). alc holds no knowledge of the formats: it finds the
// parser, asks it which protocol versions it speaks (parser hello --json), picks the newest both
// sides speak and passes it to every command as --protocol <n>.
//
// What changes the protocol, so that kAlcProtocolNewest goes up (and kAlcProtocolOldest too when an
// older alc can no longer be served): a command, option or pipe method removed or renamed; a JSON
// field whose type or meaning changes; an exit code whose meaning changes. Adding a command, an
// option, a field, a method or a notification does not: each side ignores fields it does not know.
// The formats growing (a new element or attribute) does not either; the schema says since when.
//
// Versions:
//   1  hello, check, pack, builtin, schema, reference, templates and template, with --json.
//      Added since, without a new version: plugins in check and pack, files, and formats.plugin in
//      hello's answer, which says whether a parser reads plugins at all.
#pragma once

namespace animelogon::alcprotocol {

// The oldest and newest protocol this parser speaks.
constexpr int kParserOldest = 1;
constexpr int kParserNewest = 1;

// The oldest and newest protocol alc speaks.
constexpr int kAlcOldest = 1;
constexpr int kAlcNewest = 1;

// How two ranges of versions meet.
enum class Meeting {
    Agreed,     // `version` is the newest both speak
    AlcTooOld,  // the parser's oldest is newer than anything alc speaks: alc has to be updated
    ParserTooOld,  // the parser's newest is older than anything alc speaks: AnimeLogon has to be updated
};

// The newest version in both ranges.
inline Meeting Meet(int alcOldest, int alcNewest, int parserOldest, int parserNewest, int *version) {
    if (parserOldest > alcNewest) return Meeting::AlcTooOld;
    if (parserNewest < alcOldest) return Meeting::ParserTooOld;
    *version = parserNewest < alcNewest ? parserNewest : alcNewest;
    return Meeting::Agreed;
}

// Exit codes the parser's commands end with.
constexpr int kExitOk = 0;           // done, everything accepted
constexpr int kExitRefused = 1;      // something was refused or differs; what is said
constexpr int kExitUsage = 2;        // the command line is not one the parser takes
constexpr int kExitProtocol = 4;     // the parser does not speak the protocol version asked for

}  // namespace animelogon::alcprotocol
