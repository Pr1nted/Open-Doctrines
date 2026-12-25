#!/usr/bin/env python3
"""No thread can start in the browser build.

    tools/check_threads.py            check src/; exit 1 on a hit
    tools/check_threads.py PATH ...   check only these files

THE RULE. The web build is single-threaded on purpose (ASYNCIFY, see
CMakeLists.txt). Constructing a std::thread there does not fail politely: it
aborts the module and the tab dies. So every place that starts one must be
shut out of the web build AT COMPILE TIME, by one of:

  - sitting in the #else of `#if defined(__EMSCRIPTEN__) ...`, or under
    `#if !defined(__EMSCRIPTEN__)` / `#ifndef __EMSCRIPTEN__`
  - sitting under a macro CMake never defines for the web build (NATIVE_MACROS)
  - being in a file the web build does not compile (NATIVE_FILES)

A runtime guard is not enough. Three places relied on one -- learningThreads()
returning 1, canSelfInstall() being false, the tunnel screen being hidden -- and
each was one refactor from killing the tab. Hosting from a browser was blocked
for a year by exactly this: NetHost::open started two threads and nothing said
so until the tab aborted.

Work that must not block the frame and has to run in the browser too goes
through odasync::run (src/util/Async.h): a thread on desktop, a job pumped from
the main loop in the browser. Long-lived workers (audio, sockets) cannot be
jobs, so those are guarded instead.

The scan reads preprocessor nesting with a small hand-written loop. It is
deliberately conservative: a false alarm costs a guard, a miss costs a tab.
"""

import os
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

# Compiled into native targets only. Verified against build-web's object files.
NATIVE_FILES = {
    "src/Game_Server.cpp":         "dedicated server only",
    "src/server/ServerConsole.cpp": "dedicated server only",
    "src/util/Async.cpp":          "the implementation of the rule itself",
}

# Macros CMakeLists.txt sets only when NOT building with emscripten.
NATIVE_MACROS = {
    "OD_ENABLE_ODMCL": "set only under `if(OD_ENABLE_ODMCL AND NOT EMSCRIPTEN)`",
}

STARTS = ("std::thread(", "std::thread([", "std::thread{", "make_unique<std::thread>",
          "make_shared<std::thread>", ".emplace_back([")


def starts_thread(code, pool_names):
    for s in STARTS[:-1]:
        if s in code:
            return True
    # `std::thread progress([...])` -- a start written as a declaration.
    rest = code
    while "std::thread " in rest:
        rest = rest.split("std::thread ", 1)[1]
        name = ""
        for ch in rest:
            if ch.isalnum() or ch == "_":
                name += ch
            else:
                break
        after = rest[len(name):].lstrip()
        if name and after[:1] in ("(", "{"):
            return True
    # `pool.emplace_back([...])` on a std::vector<std::thread>
    if STARTS[-1] in code:
        head = code.split(STARTS[-1], 1)[0].strip()
        name = head.split()[-1] if head else ""
        return name in pool_names
    # `worker = std::thread(...)` is caught above; a declaration alone is not a start.
    return False


def strip_comment(line, in_block):
    out = []
    i = 0
    while i < len(line):
        if in_block:
            j = line.find("*/", i)
            if j < 0:
                return "".join(out), True
            i = j + 2
            in_block = False
            continue
        if line.startswith("//", i):
            break
        if line.startswith("/*", i):
            in_block = True
            i += 2
            continue
        if line[i] == '"':
            j = i + 1
            while j < len(line) and line[j] != '"':
                j += 2 if line[j] == "\\" else 1
            out.append('""')
            i = j + 1
            continue
        out.append(line[i])
        i += 1
    return "".join(out), in_block


def words(cond):
    return cond.replace("(", " ").replace(")", " ").replace("!", " ! ").split()


def excludes_web(cond, in_else):
    """Does this branch of an #if chain exclude the web build?"""
    w = words(cond)
    if not w:
        return False
    d = w[0]
    if d == "#ifndef":
        return "__EMSCRIPTEN__" in w and not in_else
    if d == "#ifdef":
        if "__EMSCRIPTEN__" in w:
            return in_else
        return any(m in w for m in NATIVE_MACROS) and not in_else
    # #if / #elif: negated emscripten in a branch we are inside...
    if not in_else:
        for k, tok in enumerate(w):
            if tok == "__EMSCRIPTEN__" and k >= 2 and w[k - 2] == "!" and w[k - 1] == "defined":
                if "||" not in w:
                    return True
        if any(m in w for m in NATIVE_MACROS) and "||" not in w and "!" not in w:
            return True
        return False
    # ...or the #else of a chain whose earlier branch caught emscripten.
    return False


def check_file(path):
    rel = os.path.relpath(path, ROOT).replace(os.sep, "/")
    if rel in NATIVE_FILES:
        return []
    try:
        lines = open(path, encoding="utf-8", errors="replace").read().split("\n")
    except OSError:
        return []

    # stack of [branch conditions so far, current condition, in_else]
    stack = []
    in_block = False
    pools = set()
    hits = []
    for n, raw in enumerate(lines, 1):
        code, in_block = strip_comment(raw, in_block)
        t = code.strip()
        if t.startswith("#"):
            d = t.split()[0] if t.split() else "#"
            if d in ("#if", "#ifdef", "#ifndef"):
                stack.append({"prior": [t], "cur": t, "else": False})
            elif d == "#elif" and stack:
                stack[-1]["prior"].append(t)
                stack[-1]["cur"] = t
            elif d == "#else" and stack:
                stack[-1]["cur"] = "#else"
                stack[-1]["else"] = True
            elif d == "#endif" and stack:
                stack.pop()
            continue
        if "std::vector<std::thread>" in code:
            name = code.split("std::vector<std::thread>", 1)[1].strip().split()[0:1]
            if name:
                pools.add(name[0].rstrip(";"))
        if not starts_thread(code, pools):
            continue
        guarded = False
        for fr in stack:
            if fr["else"]:
                # In an #else: excluded if an earlier branch matched emscripten.
                for c in fr["prior"]:
                    w = words(c)
                    if c.startswith("#ifdef") and "__EMSCRIPTEN__" in w:
                        guarded = True
                    elif (c.startswith("#if ") or c.startswith("#elif")) and "__EMSCRIPTEN__" in w:
                        k = w.index("__EMSCRIPTEN__")
                        if not (k >= 2 and w[k - 2] == "!"):
                            guarded = True
            elif excludes_web(fr["cur"], False):
                guarded = True
            else:
                # An #elif reached only after an earlier branch caught emscripten.
                for c in fr["prior"][:-1]:
                    w = words(c)
                    if "__EMSCRIPTEN__" in w:
                        k = w.index("__EMSCRIPTEN__")
                        if not (k >= 2 and w[k - 2] == "!"):
                            guarded = True
        if not guarded:
            hits.append((rel, n, raw.strip()))
    return hits


def main(argv):
    paths = argv[1:]
    if not paths:
        for base, _, files in os.walk(os.path.join(ROOT, "src")):
            for f in files:
                if f.endswith((".cpp", ".cc", ".h", ".hpp")):
                    paths.append(os.path.join(base, f))
    hits = []
    for p in sorted(paths):
        hits.extend(check_file(os.path.abspath(p)))
    if hits:
        print("A thread can start in the browser build, which aborts the tab:")
        for rel, n, text in hits:
            print(f"    {rel}:{n}: {text}")
        print("\nShut it out at compile time (#if !defined(__EMSCRIPTEN__)), or run the")
        print("work through odasync::run (src/util/Async.h). See tools/check_threads.py.")
        return 1
    print(f"ok    no thread can start in the browser build ({len(paths)} files)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
