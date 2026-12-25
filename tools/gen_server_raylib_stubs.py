#!/usr/bin/env python3
"""
Generate the no-op half of the dedicated server's raylib implementation.

    python3 tools/gen_server_raylib_stubs.py           # rewrite the file
    python3 tools/gen_server_raylib_stubs.py --check   # fail if it is stale

WHY GENERATED

src/server/ServerRaylib.cpp implements, by hand, every raylib function the
SIMULATION reads data through -- images, files, text, colour, time. This
generates the other half: the drawing, texture, shader, window, input and audio
entry points, as functions that do nothing.

There are over a hundred of them and they carry no decisions, so writing them
by hand would be a hundred chances to typo a signature for no benefit. They are
derived from raylib.h itself, which is the only thing that can be authoritative
about what raylib's API is.

The generated file is COMMITTED, not built on the fly: the server must build on
a machine with no Python, and a code generator in the build path is a build that
fails differently on every platform. --check keeps it honest, and runs in
tests/run_all.sh.

Nothing here is load-bearing for correctness. If a stub is missing the server
fails to LINK, naming the symbol -- which is the design: nothing can silently
reach a graphics layer that is not in the binary.
"""

import argparse
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "src", "server", "ServerRaylibStubs.cpp")

# Where raylib.h might be. NOT in preference order -- find_header() below
# chooses by version, because these are NOT all the same release: a build tree
# left over from before a raylib bump still holds the old one, and Homebrew's
# copy is whatever Homebrew last shipped.
#
# A SYSTEM raylib counts too. This used to look only under build/, which meant
# the check failed outright on a machine that builds against Homebrew's raylib
# (CMakeLists prefers a system copy and never fetches one) or that simply keeps
# its build tree somewhere else. A generator that cannot find its input has to
# say so, but it should look everywhere the build itself would first.
CANDIDATES = [
    os.path.join(ROOT, b, d, "_deps", "raylib-src", "src", "raylib.h")
    for b in ("build", "cmake-build-debug", "build-release", "build-web", "build-android")
    for d in ("macos", "linux", "windows", "emscripten", "")
] + [
    "/opt/homebrew/include/raylib.h",
    "/usr/local/include/raylib.h",
    "/usr/include/raylib.h",
]


CMAKELISTS = os.path.join(ROOT, "CMakeLists.txt")


def is_word(c):
    return c.isalnum() or c == "_"


def skip_space(s, j):
    while j < len(s) and s[j].isspace():
        j += 1
    return j


def word_end(s, j):
    while j < len(s) and is_word(s[j]):
        j += 1
    return j


def version_after(s, j):
    """A version number ("6.2", "v5.5") at s[j], without the v, or None."""
    if s[j:j + 1] == "v" and "0" <= s[j + 1:j + 2] <= "9" and s[j + 1:j + 2]:
        j += 1
    if not (s[j:j + 1] and "0" <= s[j] <= "9"):
        return None
    k = j + 1
    while k < len(s) and s[k] in "0123456789.":
        k += 1
    return s[j:k]


def call_open(text, i, func, arg):
    """If text[i:] is `func ( arg`, the index after arg, else -1."""
    if not text.startswith(func, i):
        return -1
    j = skip_space(text, i + len(func))
    if text[j:j + 1] != "(":
        return -1
    j = skip_space(text, j + 1)
    return j + len(arg) if text.startswith(arg, j) else -1


def pinned_version():
    """The raylib release CMakeLists.txt builds against, or None.

    `FetchContent_Declare(raylib ... GIT_TAG 6.2)` is the authority: a system
    copy is only used when find_package accepts that same version.
    """
    try:
        text = open(CMAKELISTS, encoding="utf-8", errors="ignore").read()
    except OSError:
        return None
    # FetchContent_Declare(raylib ... ): the first one, up to its first ')'.
    body = None
    i = text.find("FetchContent_Declare")
    while i >= 0 and body is None:
        j = call_open(text, i, "FetchContent_Declare", "raylib")
        if j >= 0 and (j >= len(text) or not is_word(text[j])):
            close = text.find(")", j)
            if close >= 0:
                body = text[j:close]
        i = text.find("FetchContent_Declare", i + 1)
    if body is not None:
        # GIT_TAG <spaces> [v]6.2 -- the first that has a version after it.
        i = body.find("GIT_TAG")
        while i >= 0:
            j = skip_space(body, i + len("GIT_TAG"))
            tag = version_after(body, j) if j > i + len("GIT_TAG") else None
            if tag:
                return tag
            i = body.find("GIT_TAG", i + 1)
    # find_package(raylib <spaces> [v]6.2
    i = text.find("find_package")
    while i >= 0:
        j = call_open(text, i, "find_package", "raylib")
        if j >= 0:
            k = skip_space(text, j)
            ver = version_after(text, k) if k > j else None
            if ver:
                return ver
        i = text.find("find_package", i + 1)
    return None


def header_version(path):
    text = open(path, encoding="utf-8", errors="ignore").read()
    i = text.find("#define")
    while i >= 0:
        j = skip_space(text, i + len("#define"))
        if j > i + len("#define") and text.startswith("RAYLIB_VERSION", j):
            k = j + len("RAYLIB_VERSION")
            q = skip_space(text, k)
            if q > k and text[q:q + 1] == '"':
                close = text.find('"', q + 1)
                if close > q + 1:
                    return text[q + 1:close]
        i = text.find("#define", i + 1)
    return None


def find_header():
    """The raylib.h matching the version CMakeLists.txt pins.

    NOT simply the first one that exists. This machine had three -- a 6.0
    FetchContent tree under build/, the pinned 6.2 under cmake-build-debug/,
    and Homebrew's 6.0 -- and taking the first by directory order read 6.0,
    which regenerated the COMMITTED AND CORRECT file backwards into a stale
    API: ChangeDirectory back to bool, ComputeCRC32 losing its const,
    DrawCircleLinesEx and three siblings deleted outright. The server would
    then have failed to link naming symbols that raylib does export.

    A generator is only as authoritative as its input, so this one refuses to
    guess: if nothing on disk is the pinned version it says what it found and
    stops, rather than emitting a wrong file that --check then enforces.
    """
    want = pinned_version()
    found = [(p, header_version(p)) for p in CANDIDATES if os.path.exists(p)]
    if not found:
        sys.exit("no raylib.h found -- configure a build directory, or install raylib")
    if want is None:
        return found[0][0]
    for p, ver in found:
        if ver == want:
            return p
    lines = [f"no raylib {want} header found, and CMakeLists.txt pins {want}.",
             "Found instead:"]
    lines += [f"  {ver or 'unversioned'}  {p}" for p, ver in found]
    lines.append("Configure a build tree so FetchContent checks out the pinned "
                 "release, then re-run.")
    sys.exit("\n".join(lines))


def rlapi_declaration(line):
    """(return type, name, arguments) of `RLAPI <ret> name(<args>);`, or None.

    The return type is the shortest text after RLAPI that leaves a whole word
    and a '(' after it; the arguments run to the last ')' before a ';'."""
    if not line.startswith("RLAPI"):
        return None
    s = skip_space(line, len("RLAPI"))
    if s == len("RLAPI"):
        return None

    def rest(r):
        x = skip_space(line, r)
        if x >= len(line) or not is_word(line[x]) or (x > 0 and is_word(line[x - 1])):
            return None
        name_end = word_end(line, x)
        paren = skip_space(line, name_end)
        if line[paren:paren + 1] != "(":
            return None
        # The type and the arguments never cross a line break; the spaces may.
        args_stop = line.find("\n", paren + 1)
        p = line.rfind(")", paren + 1, len(line) if args_stop < 0 else args_stop)
        while p >= 0:
            if line[skip_space(line, p + 1):].startswith(";"):
                return line[x:name_end], line[paren + 1:p]
            p = line.rfind(")", paren + 1, p)
        return None

    type_stop = line.find("\n", s)
    for r in range(s + 1, (len(line) if type_stop < 0 else type_stop) + 1):
        got = rest(r)
        if got:
            return (line[s:r],) + got
    # A return type made of nothing but one space character: only when RLAPI
    # is followed by two or more, so one can stand in for the type -- the last
    # of them that is not a line break.
    got = rest(s)
    if got:
        for t in range(s - 1, len("RLAPI"), -1):
            if line[t] != "\n":
                return (line[t],) + got
    return None


def defined_functions(text):
    """Names of the functions text defines: a line that opens with words,
    '*' and spaces, then name(args) -- args on that line, no ';' -- and '{'."""
    names = []
    start = 0
    while start <= len(text):
        prefix_end = start
        while prefix_end < len(text) and (is_word(text[prefix_end]) or text[prefix_end] in "* "):
            prefix_end += 1
        end = None
        for r in range(start + 1, prefix_end):
            if text[r - 1] not in "* " or not is_word(text[r]):
                continue
            name_end = word_end(text, r)
            paren = skip_space(text, name_end)
            if text[paren:paren + 1] != "(":
                continue
            stop = paren + 1
            while stop < len(text) and text[stop] not in ";\n":
                stop += 1
            p = text.rfind(")", paren + 1, stop)
            while p >= 0:
                brace = skip_space(text, p + 1)
                if text[brace:brace + 1] == "{":
                    names.append(text[r:name_end])
                    end = brace + 1
                    break
                p = text.rfind(")", paren + 1, p)
            if end is not None:
                break
        nl = text.find("\n", end if end is not None else start)
        if nl < 0:
            break
        start = nl + 1
    return names


def declarations(header_text):
    """name -> (return type, argument list), from raylib.h's RLAPI lines."""
    out = {}
    for line in header_text.splitlines():
        line = line.split("//")[0].strip()
        if not line.startswith("RLAPI "):
            continue
        m = rlapi_declaration(line)
        if not m:
            continue
        ret, name, args = m[0].strip(), m[1], m[2].strip()
        out[name] = (ret, args or "void")
    return out


def implemented(path):
    """Function names ServerRaylib.cpp defines by hand.

    The argument list is matched WITHOUT newlines or ';' on purpose (see
    defined_functions). Allowing them lets the match run on to the last `) {`
    in the file, swallow every definition in between, and report one function
    as implemented where there were thirty -- which shows up as a
    duplicate-symbol link error naming whichever one happened to survive, and
    nothing pointing at this scan.
    """
    text = open(path).read()
    return set(defined_functions(text))


def zero(ret):
    r = ret.replace("const", "").strip()
    if r == "void":
        return None
    if r.endswith("*"):
        return "nullptr"
    if r == "bool":
        return "false"
    if r in ("int", "unsigned int", "long", "float", "double", "char",
             "unsigned char", "unsigned short", "size_t"):
        return "0"
    return f"{r}{{}}"      # every raylib struct is aggregate-initialisable


# Entry points this project PATCHES into raylib (patch_raylib_*.py edit rtext.c
# etc.) that raylib.h does NOT declare, so declarations() above cannot see them.
# The server links the same Game.cpp that calls them and so needs the stub.
# Emitted with `extern "C"` because that is the linkage rtext.c gives them and
# the linkage Game.cpp references them by -- without it the stub is C++-mangled
# and the server fails to link naming the symbol.
PATCHED = [
    # (declaration-with-body, name)
    ('extern "C" void SetFontDefault(Font font) { (void)font; }', "SetFontDefault"),
]

# Entry points that must NOT be no-ops even on the server, emitted in their
# sorted place with a real body. They used to be hand-edited into the generated
# file, which --check then reported as stale on every run and a regeneration
# would have silently undone (Dec 2026) -- so they live here.
REAL = {
    "MemAlloc": [
        "// NOT stubs: real allocation, as raylib's own (RL_CALLOC/RL_REALLOC/RL_FREE).",
        "// ProvinceMap::loadFromPixels allocates its raster with MemAlloc, and the map",
        "// generator goes through it -- a nullptr here made every generated world on",
        "// the server load with almost no province raster, so --train-ai on the server",
        "// played on maps where 4 provinces in 300 had neighbours. Paired with free(),",
        "// which is what this server's UnloadImage uses.",
        "void * MemAlloc(unsigned int size) { return calloc(size, 1); }",
    ],
    "MemFree": ["void MemFree(void *ptr) { free(ptr); }"],
    "MemRealloc": ["void * MemRealloc(void *ptr, unsigned int size) { return realloc(ptr, size); }"],
}

# Patched-in entry points with their own block at the end of the file:
# tools/patch_raylib_audio_device.py adds these to raudio.c, which the server
# does not link.
TAIL = [
    "// tools/patch_raylib_audio_device.py adds these to raudio.c; with no raudio",
    "// here they answer \"no device\", which src/Audio.cpp already handles.",
    'extern "C" void        OdAudioSetBackend(const char*) { }',
    'extern "C" void        OdAudioSetDevice(const char*) { }',
    'extern "C" const char* OdAudioBackendName(void) { return ""; }',
    'extern "C" const char* OdAudioDeviceName(void) { return ""; }',
    'extern "C" int         OdAudioListDevices(char*, int, int) { return 0; }',
    'extern "C" int         OdAudioListBackends(char*, int, int) { return 0; }',
    'extern "C" const char* OdAudioLog(void) { return ""; }',
    "",
    "// rlgl immediate mode, which the battle replay uses to draw a textured",
    "// province shape (Game_BattleReplay.cpp). raylib.h does not declare these, so",
    "// the list above never had them, and the server stopped linking the day the",
    "// replay landed. Nothing draws here.",
    'extern "C" void rlBegin(int) { }',
    'extern "C" void rlEnd(void) { }',
    'extern "C" void rlColor4ub(unsigned char, unsigned char, unsigned char, unsigned char) { }',
    'extern "C" void rlSetTexture(unsigned int) { }',
    'extern "C" void rlTexCoord2f(float, float) { }',
    'extern "C" void rlVertex2f(float, float) { }',
    "",
]


def render(decls, skip):
    lines = [
        "// Generated by tools/gen_server_raylib_stubs.py -- do not edit by hand.",
        "//",
        "// The half of raylib the dedicated server does not do: drawing, textures,",
        "// shaders, windows, input, audio. Each entry point is present so the game's",
        "// source links, and does nothing when called.",
        "//",
        "// The hand-written half -- images, files, text, colour, time, everything the",
        "// simulation reads its own data through -- is in ServerRaylib.cpp, and the two",
        "// files together are the whole of raylib as far as the server is concerned. No",
        "// GL, no GLFW and no audio device is linked into the server binary at all.",
        "//",
        "// Regenerate after a raylib upgrade:  python3 tools/gen_server_raylib_stubs.py",
        "",
        '#include "raylib.h"',
        "#include <cstdlib>",
        "",
    ]
    n = 0
    for name in sorted(decls):
        if name in skip:
            continue
        if name in REAL:
            lines.extend(REAL[name])
            n += 1
            continue
        ret, args = decls[name]
        z = zero(ret)
        body = "" if z is None else f" return {z};"
        lines.append(f"{ret} {name}({args}) {{{body} }}")
        n += 1
    for decl, name in PATCHED:
        if name in skip or name in decls:
            continue
        lines.append(decl)
        n += 1
    lines.append("")
    lines.append(f"// {n} entry points.")
    lines.append("")
    lines.extend(TAIL)
    return "\n".join(lines), n


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true",
                    help="exit non-zero if the committed file is out of date")
    args = ap.parse_args()

    decls = declarations(open(find_header(), errors="ignore").read())
    skip = implemented(os.path.join(ROOT, "src", "server", "ServerRaylib.cpp"))
    text, n = render(decls, skip)

    if args.check:
        have = open(OUT).read() if os.path.exists(OUT) else ""
        if have != text:
            print("src/server/ServerRaylibStubs.cpp is stale.\n"
                  "Regenerate: python3 tools/gen_server_raylib_stubs.py")
            return 1
        print(f"ok    {n} raylib stubs match raylib.h")
        return 0

    open(OUT, "w").write(text)
    print(f"wrote {os.path.relpath(OUT, ROOT)} ({n} entry points, "
          f"{len(skip)} implemented by hand)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
