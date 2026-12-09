#!/usr/bin/env python3
"""Every tool an advisor is OFFERED must be a tool the game can ANSWER.

A tool declared in src/llm/Advisor.cpp's catalogue but never answered in
Game_Llm.cpp is offered to the model, called by it, and then answered with
nothing -- the model spends a round of its budget and learns it cannot ask.
That is the same shape as this project's recurring defect, where a validity
mask offers an action the executor refuses; it is invisible at compile time and
shows up as a counter reading zero.

Recording tools (the ones with a `records` flag) are exempt: they are written
down rather than answered, and they take the steering path instead.

Run by tests/run_all.sh. Exits non-zero and names the offenders.
"""
import sys
import pathlib

LOWER = set("abcdefghijklmnopqrstuvwxyz_")


def skip_ws(text, i):
    while i < len(text) and text[i].isspace():
        i += 1
    return i


def closes_entry(text, i):
    """True if what follows a '}' at i-1 ends an entry: a comma then the next
    entry, a // comment or the end, or nothing but whitespace."""
    if skip_ws(text, i) == len(text):
        return True
    if text.startswith(",", i):
        j = skip_ws(text, i + 1)
        return j == len(text) or text.startswith("{", j) or text.startswith("//", j)
    return False


def tool_entries(catalogue):
    """(name, body) for each {"name", body} entry, body running to the first
    '}' that closes the entry."""
    out, i = [], catalogue.find('{"')
    while i >= 0:
        j = k = i + 2
        while k < len(catalogue) and catalogue[k] in LOWER:
            k += 1
        if k > j and catalogue.startswith('",', k):
            e = catalogue.find("}", k + 2)
            while e >= 0 and not closes_entry(catalogue, e + 1):
                e = catalogue.find("}", e + 1)
            if e >= 0:
                out.append((catalogue[j:k], catalogue[k + 2:e]))
                i = catalogue.find('{"', e + 1)
                continue
        i = catalogue.find('{"', i + 1)
    return out


def answered_tools(src):
    """Every name in `tool == "name"`."""
    out, key = [], 'tool == "'
    i = src.find(key)
    while i >= 0:
        j = k = i + len(key)
        while k < len(src) and src[k] in LOWER:
            k += 1
        if k > j and src.startswith('"', k):
            out.append(src[j:k])
            i = src.find(key, k + 1)
        else:
            i = src.find(key, i + 1)
    return out


def ends_with_true(body):
    b = body.strip()
    return b.endswith("true") and (len(b) == 4 or not (b[-5].isalnum() or b[-5] == "_"))


root = pathlib.Path(__file__).resolve().parent.parent
adv = (root / "src/llm/Advisor.cpp").read_text(encoding="utf-8", errors="replace")
llm = (root / "src/Game_Llm.cpp").read_text(encoding="utf-8", errors="replace")

start = adv.find("kTools[]")
end = adv.find("\n};", start)
if start < 0 or end < 0:
    print("check_llm_tools: could not find the kTools catalogue", file=sys.stderr)
    sys.exit(2)
catalogue = adv[start:end]

# One entry per {"name", ... } block. A trailing `true` marks a recording tool.
entries = tool_entries(catalogue)
if len(entries) < 5:
    print(f"check_llm_tools: parsed only {len(entries)} tools, the format moved", file=sys.stderr)
    sys.exit(2)

answered = set(answered_tools(llm))
missing = [name for name, body in entries
           if not ends_with_true(body) and name not in answered]

if missing:
    print("These tools are offered to the model and nothing answers them:", file=sys.stderr)
    for m in missing:
        print(f"    {m}   (add `if (tool == \"{m}\")` to Game_Llm.cpp, or mark it recording)",
              file=sys.stderr)
    sys.exit(1)

print(f"llm tools: {len(entries)} declared, every answering one is answered")
