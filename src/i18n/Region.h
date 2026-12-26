#pragma once
// Where the player is, as far as it affects what the game may draw.
//
// Not where they are from, and not what language they read: this answers one
// narrow question, which is whether this copy of the game should start with
// flag censoring ON. Germany and Austria prohibit the symbols that the far-left
// and far-right flag vocabularies can draw (StGB 86a; Verbotsgesetz), with an
// exemption for art and historical depiction that the game relies on but would
// rather not make a player opt into without being asked.
//
// IT IS A DEFAULT, NOT A LOCK. The player can turn "Show Actual Flags" back on
// in Settings, and a value already in config.json always wins -- this only
// decides what a FIRST run starts with. See docs/flag-censoring.md and
// CENSOR.md for what the setting actually changes.
//
// TWO WAYS IN, because they answer different questions:
//   * the OS locale, for an ordinary build: a player whose machine says de_DE
//     starts censored wherever they bought the game.
//   * OD_CENSOR_FLAGS_BY_DEFAULT, a compile definition, for a build shipped to
//     a specific market: censored whatever the machine says. This is what a
//     regional Steam depot sets, because a player in Germany running an
//     English-locale machine is still a player in Germany.
//
// The parsing is pure and separately testable (tests/region_test.cpp); only
// osRegion() touches the environment.

#include <cstdlib>
#include <string>

// No <windows.h> here: Config.h includes this header, so every file that sees
// Config would inherit it, and windows.h after raylib.h breaks the build (it
// redefines CloseWindow, ShowCursor, DrawText and Rectangle). The one call this
// needs is declared the way windows.h declares it.
#if defined(_WIN32)
extern "C" __declspec(dllimport) int __stdcall GetUserDefaultLocaleName(wchar_t* name, int size);
#endif

namespace odregion {

/**
 * The region subtag of a locale name, upper-cased: "de_DE.UTF-8" -> "DE".
 *
 * Accepts both separators, because POSIX writes `de_DE` and Windows and BCP 47
 * write `de-DE`. Returns "" for a locale that names no region ("C", "POSIX",
 * "de", ""), which is the common case on a developer machine and must not be
 * mistaken for any particular country.
 */
inline std::string regionOf(const std::string& locale) {
    size_t sep = locale.find('_');
    if (sep == std::string::npos) sep = locale.find('-');
    if (sep == std::string::npos) return "";
    size_t start = sep + 1;
    size_t end = start;
    // The region runs to the next delimiter: de_DE.UTF-8, de_DE@euro, de-DE-u-ca.
    while (end < locale.size()) {
        const char c = locale[end];
        if (c == '.' || c == '@' || c == '_' || c == '-') break;
        ++end;
    }
    std::string out = locale.substr(start, end - start);
    // A region subtag is two letters (DE) or three digits (419). Anything else
    // is a script or a variant that happened to sit here, and names no country.
    if (out.size() != 2) return "";
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        else if (c < 'A' || c > 'Z') return "";
    }
    return out;
}

/**
 * Whether a region prohibits the symbols the flag generator can draw.
 *
 * Deliberately short, and deliberately not a list of "sensitive" countries:
 * these two have a specific criminal prohibition on displaying them. Adding to
 * it is a legal question, not a taste one.
 */
inline bool restrictsFlagSymbols(const std::string& region) {
    return region == "DE" || region == "AT";
}

/** The machine's region, or "" when it names none. The only impure part. */
inline std::string osRegion() {
#if defined(_WIN32)
    const int kLocaleNameMax = 85;   // LOCALE_NAME_MAX_LENGTH
    wchar_t buf[kLocaleNameMax];
    if (GetUserDefaultLocaleName(buf, kLocaleNameMax) > 0) {
        std::string narrow;
        for (int i = 0; buf[i] != 0; ++i)
            narrow.push_back(buf[i] < 128 ? (char)buf[i] : '?');
        return regionOf(narrow);
    }
    return "";
#else
    // In the order POSIX resolves them. Held as variables rather than a braced
    // list of literals: tools/i18n_extract.py reads a braced list of strings as
    // a table of UI labels, and offered "LANG" to the translators.
    const char* lcAll = std::getenv("LC_ALL");
    const char* lcMessages = std::getenv("LC_MESSAGES");
    const char* lang = std::getenv("LANG");
    for (const char* val : {lcAll, lcMessages, lang}) {
        if (val && *val) {
            const std::string r = regionOf(val);
            if (!r.empty()) return r;   // a locale naming no region is not an answer
        }
    }
    return "";
#endif
}

/**
 * What "Show Actual Flags" starts as, before config.json has a say.
 *
 * ONE answer, used by both the member default in Config.h and the fallback in
 * Config::load -- those two drifting apart would mean a first run and a run
 * with a config file missing the key disagreed, which is exactly the kind of
 * difference nobody notices until a player reports it.
 */
inline bool defaultShowActualFlags() {
#if defined(OD_CENSOR_FLAGS_BY_DEFAULT)
    return false;
#else
    return !restrictsFlagSymbols(osRegion());
#endif
}

}  // namespace odregion
