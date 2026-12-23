#pragma once
// A value pasted into JavaScript source, for emscripten_run_script.
//
// ONE HOME, because three call sites built a download script by gluing a file
// name between single quotes, and only one of them escaped it. A save named
// `x';fetch(...)//` is a name a player can be sent, and on the web build that
// script runs on the game's own origin, beside the account token.
//
// The result goes between SINGLE quotes. Backslash and quote are escaped,
// line breaks (which end a string literal) become spaces, and the rest of the
// C0 controls are dropped. Prefer EM_ASM with arguments where a call site can
// take them; this is for the run_script calls that already exist.

#include <string>

inline std::string odJsQuote(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        const unsigned char u = (unsigned char)c;
        if (c == '\\' || c == '\'') { out += '\\'; out += c; continue; }
        if (c == '\n' || c == '\r') { out += ' '; continue; }
        if (u < 0x20 || u == 0x7F) continue;
        out += c;
    }
    return out;
}
