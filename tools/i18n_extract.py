#!/usr/bin/env python3
"""Collect every English string the game draws, into data/lang/en.json.

WHY THIS EXISTS. There is no string table in this codebase: the words are
written where they are drawn, as literals, across nine hundred and seventy
DrawText calls. That is fine for one language and impossible for ten -- nobody
can translate a game by grepping it, and nobody can tell what still needs
translating.

So the English text IS the key. `T("New World")` looks "New World" up in the
active language and falls back to itself, which means the English build is the
identity function and a missing translation is English rather than a blank.
This script builds the list of keys by reading the source, so the list is a
consequence of the code rather than a second thing to maintain.

WHAT IT TAKES. String literals that reach a drawing or labelling call --
DrawText, MeasureText, the settings tables, the menu item lists -- and nothing
else. A literal that is a filename, a format specifier, a JSON key or a log
line is not something a player reads, and putting those in front of a
translator is how you end up with a translated "%s/%d" and a crash.

    python3 tools/i18n_extract.py            # write data/lang/en.json
    python3 tools/i18n_extract.py --check    # exit 1 if it is out of date
"""

import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, "src")
OUT = os.path.join(ROOT, "data", "lang", "en.json")

# Calls whose string arguments are read by a player.
DRAWING_CALLS = (
    "DrawText", "DrawTextEx", "MeasureText", "MeasureTextEx",
    "drawHybridText", "addNotification", "T", "tr",
    # HELPERS THAT DRAW A LABEL THEY WERE HANDED.
    #
    # A literal passed to drawButton() never appears on a DrawText line, so
    # none of these were collected and none of them were translated -- which is
    # every button in multiplayer, the map editor, the account screen and the
    # economy breakdown, ninety-nine strings that looked done because the
    # report said 100%. The helpers now apply T() themselves; this is the other
    # half, so the literals reach en.json to be translated at all.
    "drawButton", "drawButtonCol", "drawActBtn", "drawBreakdownRow",
    # The economy screen's three charts and three lists take their heading the
    # same way, and translate it themselves. "Expenses", "Top Gross Income",
    # "Top Net Income" and "Top Expenses" were English on that screen for
    # exactly this reason -- while "Gross Income" and "Net Income" beside them
    # were translated, because those two also appear on a drawBreakdownRow line
    # and so had reached en.json by another route.
    "drawGraph", "drawScrollableList",
    # The loading screen's thirty-three phases. setLoadingProgress translates
    # what it is handed, so the literals only need to reach en.json.
    "setLoadingProgress",
    # The mod menu's three action bars, same arrangement again.
    "bar",
)

# Tables of literals that are drawn later rather than at the call site. Each is
# a name in the source followed by a braced list.
LABEL_TABLES = (
    "MAIN_MENU_ITEMS", "TAB_NAMES", "PAUSE_MENU_ITEMS", "MENU_ITEMS",
    # The patterns a breakaway state's name is built from. See Locale.cpp.
    "kForms", "kDirections",
    # THE SETTINGS SCREEN, every tab of it.
    #
    # These are `const Setting X[] = {{"Fullscreen", false, -1}, ...}` -- a
    # struct table, which the shape rule below cannot read, and one that lives
    # at namespace scope, where wrapping the labels in T() would run before a
    # language is loaded and freeze English in. So the labels are collected
    # here and looked up when the row is built, in makeSettingLabel().
    "DISPLAY_ITEMS", "CONTROLS_ITEMS", "AUDIO_ITEMS", "KEYBINDS_ITEMS",
    "ADVANCED_ITEMS", "EXPERIMENTAL_ITEMS", "ACCESSIBILITY_ITEMS", "AI_DIFFICULTY_NAMES",
    "COLOURBLIND_NAMES",
    # The keybind rows name the ACTION, and KEYBINDS_ITEMS holds references to
    # this table rather than literals -- so the section headers around them
    # were collected and the nineteen actions between them were not.
    "ACTION_NAMES",
    # The Load World browser's sort-order labels, drawn via T(kSaveSortLabels[i]).
    "kSaveSortLabels",
    # The kinds of troops, drawn via T(TROOP_TYPES[t].name).
    "TROOP_TYPES",
)

# Rule headers whose every prose literal is drawn, through T(), somewhere else.
# See collect().
RULE_HEADERS = ("AirParts.h", "AirMissions.h", "Monuments.cpp")

# Part of a file, for the same reason: everything between these two lines. For
# text that is built into a table or returned, and translated where it is drawn.
REGION_BEGIN, REGION_END = "i18n-begin", "i18n-end"


def is_word(c):
    return c.isalnum() or c == "_"


def skip_space(s, j):
    while j < len(s) and s[j].isspace():
        j += 1
    return j


def marker_end(text, i, word):
    """If text[i:] is `//`, spaces, then word as a whole word: where it ends."""
    if not text.startswith("//", i):
        return -1
    j = skip_space(text, i + 2)
    k = j + len(word)
    if text.startswith(word, j) and (k >= len(text) or not is_word(text[k])):
        return k
    return -1


def regions(text):
    """(start, text) of every // i18n-begin ... // i18n-end region, markers
    included, each ending at the first end marker after its begin."""
    found = []
    i = text.find("//")
    while i >= 0:
        j = marker_end(text, i, REGION_BEGIN)
        end = -1
        if j >= 0:
            e = text.find("//", j)
            while e >= 0:
                end = marker_end(text, e, REGION_END)
                if end >= 0:
                    break
                e = text.find("//", e + 1)
        if end >= 0:
            found.append((i, text[i:end]))
            i = text.find("//", end)
        else:
            i = text.find("//", i + 1)
    return found

# A literal that is one of these is not prose.
# THINGS THAT LOOK LIKE PROSE AND ARE NOT.
#
# Collecting whole `const char*[]` tables found the labels it was meant to find
# and also swept up every id that happens to live in one: "tab.economy" and
# "view.army" are the UI-target names a .oddlg points at, "waitUntil" is a
# scripting keyword, "GBR" is a country code and "MIT" is a licence. None of
# them is ever drawn, but a key invites a translation, and a translated id is a
# tutorial that cannot find what it is pointing at.
LOWER = frozenset("abcdefghijklmnopqrstuvwxyz")
UPPER = frozenset("ABCDEFGHIJKLMNOPQRSTUVWXYZ")
DIGITS = frozenset("0123456789")
LETTERS = LOWER | UPPER


def _line(s):
    """s as a whole-line shape test sees it: one trailing newline allowed."""
    return s[:-1] if s.endswith("\n") else s


def _joined(s, sep, chars, first=None):
    """Two or more non-empty runs of chars joined by sep; the very first
    character also in first, if given."""
    parts = s.split(sep)
    return (len(parts) >= 2 and all(p and all(c in chars for c in p) for p in parts)
            and (first is None or s[0] in first))


def _dotted(s):                      # tab.economy, view.army
    s = _line(s)
    return _joined(s, ".", LOWER | DIGITS | {"_"}, LOWER)


def _camel(s):                       # waitUntil, camelCase
    s = _line(s)
    return (s[:1] in LOWER and all(c in LETTERS for c in s)
            and any(c in UPPER for c in s))


def _kebab(s):                       # opendoctrines-turn-seal
    return _joined(_line(s), "-", LOWER | DIGITS)


def _screaming(s):                   # OD_DEV_VIEW, GEARBOX_MODS_DIR
    return _joined(_line(s), "_", UPPER | DIGITS, UPPER)


def _path(s):                        # STDmaps/1939.odmap
    s = _line(s)
    return "/" in s and not any(c.isspace() for c in s)


def _extensions(s):                  # .ogg;.mp3;.qoa;.wav
    s = _line(s)
    return ";" in s and all(c in LOWER | DIGITS | {".", ";"} for c in s)


def _json_object(s):                 # {"turns":[]}
    return s.startswith("{") and s[skip_space(s, 1):].startswith('"')


def _json_array(s):                  # [], [{...
    return s.startswith("[") and s[skip_space(s, 1):][:1] in ("]", "{", '"')


_ID_PATTERNS = (
    _dotted,
    _camel,
    # THE SHAPES THE `const char*` RULE BELOW WOULD OTHERWISE SWEEP IN.
    _kebab,
    # SCREAMING_SNAKE, which is an environment variable or a macro and never a
    # label. The note above already says env-var names are meant to be turned
    # away here; the shape was simply missing, so the first one written -- a
    # development switch -- was offered for translation.
    _screaming,
    _path,
    _extensions,
    # JSON, not a sentence -- and matched TIGHTLY. `^[{[]` alone also caught
    # "{month} {year} {era}", the one key whose whole point is that a language
    # may put the parts in another order, and dropped it silently.
    _json_object,
    _json_array,
)
_NOT_PROSE = {
    # ISO country codes that appear in example/debug tables.
    "GBR", "FRA", "ITA", "POL", "USA", "FR",
    # SPDX licence identifiers -- names of licences, not words.
    "MIT", "GPL-3.0", "CC-BY-4.0", "CC-BY-SA-4.0", "CC0-1.0",
    # Log levels, printed to a console rather than drawn.
    "ERROR", "WARN", "INFO", "TRACE",
    # The product's name. It is the same name on every store page in every
    # country, and a translated one is a different program.
    "OpenDoctrines",
}


def is_identifier(s):
    if s in _NOT_PROSE:
        return True
    return any(p(s) for p in _ID_PATTERNS)


def join_wrapped_literals(text):
    """Source lines with C++ adjacent string literals joined onto the first.

    Yields exactly as many entries as the file has lines, so a caller's
    enumerate() still reports the line a literal STARTS on. Continuation lines
    are blanked rather than removed, for the same reason.
    """
    lines = text.split("\n")
    out = list(lines)
    i = 0
    while i < len(out):
        # Does this line end inside nothing, with a closing quote as its last
        # non-space character? Then a next line starting with a quote is a
        # continuation of the same literal.
        j = i + 1
        while j < len(out):
            # Past the lines already folded into this one, or a three-line
            # literal stops after two -- which is what the first version of
            # this did, because it looked at the blank it had just written.
            if not out[j].strip():
                j += 1
                continue
            cur = out[i].rstrip()
            nxt = out[j].lstrip()
            if not cur.endswith('"') or not nxt.startswith('"'):
                break
            if cur.endswith('\\"'):      # an escaped quote, not a terminator
                break
            out[i] = cur[:-1] + nxt[1:]   # drop the two inner quotes
            out[j] = ""                   # keep the line count, and the numbers
            j += 1
        i += 1
    return out


# Characters a format string, path, key or punctuation run is made of -- word
# characters aside, which are tested separately.
_PUNCT_KEY = frozenset("%./\\:_-+#*(){}[]<>|@!?,;'\"= ")
_FILE_EXTS = ("png", "svg", "ttf", "json", "odmap", "odsv", "ogg", "wav", "txt", "md")
_FILE_CHARS = LOWER | DIGITS | frozenset("_.-/")
_SPEC_FLAGS = frozenset("-+0123456789.*")


def has_word_pair(s):
    """True if s has two ASCII letters in a row."""
    return any(a in LETTERS and b in LETTERS for a, b in zip(s, s[1:]))


def strip_specifiers(s):
    """s with every printf specifier (%d, %-5.2f, %lld, %zu, %%) replaced by a space."""
    out, i = [], 0
    while i < len(s):
        end = -1
        if s[i] == "%":
            j = i + 1
            while j < len(s) and s[j] in _SPEC_FLAGS:
                j += 1
            conv = LETTERS | {"%"}
            if s.startswith("ll", j) and s[j + 2:j + 3] and s[j + 2] in conv:
                end = j + 3
            elif s[j:j + 1] in ("z", "h") and s[j + 1:j + 2] and s[j + 1] in conv:
                end = j + 2
            elif s[j:j + 1] and s[j] in conv:
                end = j + 1
        if end < 0:
            out.append(s[i])
            i += 1
        else:
            out.append(" ")
            i = end
    return "".join(out)


def is_prose(s):
    if len(s.strip()) < 2:
        return False
    # AN ALPHABET, not a word: "0123456789abcdef" and the base64url set are
    # the character pools two id generators draw from. What gives them away is
    # that no character repeats -- real prose of this length repeats letters in
    # every language there is.
    if len(s) >= 16 and " " not in s and len(set(s)) == len(s):
        return False
    if is_identifier(s):
        return False
    # Format specifiers, paths, keys, identifiers, punctuation runs.
    if all(is_word(c) or c in _PUNCT_KEY for c in s) and not has_word_pair(s):
        return False
    if s.startswith(("data/", "./", "/", "http", "res://")):
        return False
    if any(s.endswith("." + ext) and len(s) > len(ext) + 1
           and all(c in _FILE_CHARS for c in s[:-len(ext) - 1]) for ext in _FILE_EXTS):
        return False
    # A bare identifier with no space is usually a key, not a sentence -- but
    # single words ARE drawn all over the interface ("Economy", "Back"), so the
    # test is the shape of the word rather than the absence of a space.
    if s[:1] in LOWER and all(c in LOWER or c in DIGITS or c == "_" for c in s):
        return False
    # A FORMAT STRING IS TRANSLATABLE, and has to be: "%s accepted your offer
    # of %s" is the whole point of restructuring the glued-together sentences.
    # What is NOT translatable is a string that is mostly specifier -- "%d ms",
    # "%s/%s" -- where there is no sentence to translate and a translator can
    # only break it. The test is whether real words survive with the
    # specifiers removed.
    if "%" in s:
        # THE LENGTH MODIFIERS COUNT AS PART OF THE SPECIFIER. Without ll/z/h
        # here, "%lld" strips to "ld" -- two letters, which the rule below
        # calls a word -- and a bare specifier became a key for twenty
        # translators to stare at. This is the same pattern tools/i18n_sync.py
        # lints with, and they have to agree.
        bare = strip_specifiers(s)
        # TWO LETTERS COUNT AS A WORD.
        #
        # This asked for three, and three quietly dropped "by %s" -- the line
        # under a song's title in the now-playing toast -- along with "%d RP",
        # "ID: %d" and "$%.0f of $%.0f". Every one of those is a real sentence
        # fragment that a translator has to be given: "by" is "van" in
        # Afrikaans, "RP" is an English abbreviation of Research Points and is
        # nothing in Hindi.
        #
        # Lowering it was checked against the whole tree rather than assumed
        # safe: those four strings and "by %s" are the ONLY things the change
        # admits, and no unit abbreviation came with them.
        # One real word is enough. Requiring two quietly threw away "Republic
        # of %s" and "Northern %s" -- the patterns a breakaway state's name is
        # built from. What is being excluded here is a string with NO word in
        # it at all: "%s/%s", a bare specifier with punctuation around it.
        if not has_word_pair(bare):
            return False
    return any(c in LETTERS for c in s)


# C++ escapes, resolved. The KEY has to be the string the program actually
# holds at runtime: `"No doctrine matches \"%s\""` is eleven characters shorter
# in memory than it is in the source, and tr() is handed the memory one. Left
# escaped, that key sat in en.json looking correct and never matched anything.
_ESCAPES = {"n": "\n", "t": "\t", "r": "\r", '"': '"', "\\": "\\", "0": "\0"}


def unescape(lit):
    out = []
    i = 0
    while i < len(lit):
        if lit[i] == "\\" and i + 1 < len(lit):
            nxt = lit[i + 1]
            out.append(_ESCAPES.get(nxt, nxt))
            i += 2
        else:
            out.append(lit[i])
            i += 1
    return "".join(out)


def literal_end(text, i):
    """Index just past the C string literal whose opening quote is text[i],
    or -1. A backslash escapes any character but a newline."""
    if text[i:i + 1] != '"':
        return -1
    j = i + 1
    while j < len(text):
        if text[j] == '"':
            return j + 1
        if text[j] == "\\":
            if j + 1 >= len(text) or text[j + 1] == "\n":
                return -1
            j += 2
        else:
            j += 1
    return -1


def raw_literals(text):
    """(start, end) of every C string literal in text, quotes included."""
    spans = []
    i = text.find('"')
    while i >= 0:
        end = literal_end(text, i)
        if end >= 0:
            spans.append((i, end))
            i = text.find('"', end)
        else:
            i = text.find('"', i + 1)
    return spans


def literals_in(line):
    """Every double-quoted literal on a line, as the program will hold it."""
    return [unescape(line[a + 1:b - 1]) for a, b in raw_literals(line)]


def word_start(text, i):
    """True if a word may begin at text[i]: nothing word-like before it."""
    return i == 0 or not is_word(text[i - 1])


def call_open(text, i, names):
    """If a word at text[i] is one of names followed by `(`: (name, index
    after the paren), trying names in order. Spaces before the paren are
    allowed. Otherwise None."""
    if not word_start(text, i):
        return None
    for name in names:
        if text.startswith(name, i):
            j = skip_space(text, i + len(name))
            if text[j:j + 1] == "(":
                return name, j + 1
    return None


def has_drawing_call(line):
    """True if line calls any of DRAWING_CALLS."""
    for name in DRAWING_CALLS:
        i = line.find(name)
        while i >= 0:
            if call_open(line, i, (name,)):
                return True
            i = line.find(name, i + 1)
    return False


def bare_t_keys(line):
    """The key in every T("lowercasekey") on the line, three letters or more."""
    keys = []
    i = line.find('T("')
    while i >= 0:
        k = i + 3
        while k < len(line) and line[k] in LOWER:
            k += 1
        if word_start(line, i) and k - i - 3 >= 3 and line.startswith('")', k):
            keys.append(line[i + 3:k])
            i = line.find('T("', k + 2)
        else:
            i = line.find('T("', i + 1)
    return keys


def mask_calls(text, names):
    """text with every NAME("literal") call, NAME one of names, replaced by
    a space."""
    firsts = {n[0] for n in names}
    out, done = [], 0
    i = 0
    while i < len(text):
        end = -1
        hit = call_open(text, i, names) if text[i] in firsts else None
        if hit:
            a = skip_space(text, hit[1])
            b = literal_end(text, a)
            if b >= 0:
                c = skip_space(text, b)
                if text[c:c + 1] == ")":
                    end = c + 1
        if end < 0:
            i += 1
            continue
        out.append(text[done:i] + " ")
        done = i = end
    out.append(text[done:])
    return "".join(out)


def _const_char_star(text, j):
    """After `const char *` (spaces as C allows) at text[j]: the index after
    the `*`, or -1."""
    if not text.startswith("const", j):
        return -1
    k = skip_space(text, j + len("const"))
    if k == j + len("const") or not text.startswith("char", k):
        return -1
    k = skip_space(text, k + len("char"))
    return k + 1 if text[k:k + 1] == "*" else -1


def _declared_names(text, j):
    """Where the declared name can start after `const char *` at text[j]: past
    an optional `const `, and also right here, in the order C reads them."""
    j = skip_space(text, j)
    starts = []
    if text.startswith("const", j):
        k = skip_space(text, j + len("const"))
        if k > j + len("const"):
            starts.append(k)
    starts.append(j)
    return starts


def label_tables(text):
    """(start, body) for every `const char* [const] name[] = { body };`."""
    found = []
    i = text.find("const")
    while i >= 0:
        hit = None
        star = _const_char_star(text, i) if word_start(text, i) else -1
        if star >= 0:
            for n in _declared_names(text, star):
                k = n
                while k < len(text) and is_word(text[k]):
                    k += 1
                if k == n:
                    continue
                k = skip_space(text, k)
                if text[k:k + 1] != "[":
                    continue
                k = skip_space(text, k + 1)
                if text[k:k + 1] != "]":
                    continue
                k = skip_space(text, k + 1)
                if text[k:k + 1] != "=":
                    continue
                k = skip_space(text, k + 1)
                if text[k:k + 1] != "{":
                    continue
                # The body holds no ';' and ends at the '}' that only spaces
                # separate from the first ';'.
                semi = text.find(";", k + 1)
                if semi < 0:
                    continue
                close = semi - 1
                while close > k and text[close].isspace():
                    close -= 1
                if close > k and text[close] == "}":
                    hit = (i, text[k + 1:close]), semi + 1
                    break
        if hit:
            found.append(hit[0])
            i = text.find("const", hit[1])
        else:
            i = text.find("const", i + 1)
    return found


def label_variables(text):
    """(start, rhs) for every `const char* [const] name = rhs;` that opens a
    line (after spaces or tabs, and an optional `static`). start is the
    newline before it, or 0 for the first line; rhs runs to the first ';'."""
    found = []
    i = 0
    while i < len(text):
        if i == 0:
            heads = [0] + ([1] if text.startswith("\n") else [])
        elif text[i] == "\n":
            heads = [i + 1]
        else:
            i = text.find("\n", i)
            if i < 0:
                break
            continue
        hit = None
        for j in heads:
            while j < len(text) and text[j] in " \t":
                j += 1
            starts = [j]
            if text.startswith("static", j):
                k = skip_space(text, j + len("static"))
                if k > j + len("static"):
                    starts.insert(0, k)
            for s in starts:
                star = _const_char_star(text, s)
                if star < 0:
                    continue
                for n in _declared_names(text, star):
                    k = n
                    while k < len(text) and is_word(text[k]):
                        k += 1
                    if k == n:
                        continue
                    k = skip_space(text, k)
                    if text[k:k + 1] != "=":
                        continue
                    k = skip_space(text, k + 1)
                    semi = text.find(";", k)
                    if semi >= 0:
                        hit = (i, text[k:semi]), semi + 1
                        break
                if hit:
                    break
            if hit:
                break
        if hit:
            found.append(hit[0])
            i = hit[1]
        else:
            i += 1
    return found


def research_nodes(text):
    """(start, name literal, sentence literal) -- quotes included -- for every
    add/intel/air/part("id", "name", "sentence" call."""
    found = []
    i = 0
    while i < len(text):
        hit = None
        name = None
        if text[i] in "aip" and word_start(text, i):
            # The paren straight after the name: no space allowed here.
            name = next((n for n in ("add", "intel", "air", "part")
                         if text.startswith(n + "(", i)), None)
        if name:
            k = skip_space(text, i + len(name) + 1)
            lits = []
            for n in range(3):
                end = literal_end(text, k)
                if end < 0:
                    break
                lits.append(text[k:end])
                k = end
                if n < 2:
                    k = skip_space(text, k)
                    if text[k:k + 1] != ",":
                        break
                    k = skip_space(text, k + 1)
            if len(lits) == 3:
                hit = (i, lits[1], lits[2]), k
        if hit:
            found.append(hit[0])
            i = hit[1]
        else:
            i += 1
    return found


def named_table(text, table):
    """(start, body) of the first `table ... = { body };`, or None."""
    i = text.find(table)
    while i >= 0:
        eq = text.find("=", i + len(table))
        if eq < 0:
            return None
        k = skip_space(text, eq + 1)
        if text[k:k + 1] == "{":
            end = text.find("};", k + 1)
            if end >= 0:
                return i, text[k + 1:end]
        i = text.find(table, i + 1)
    return None


# The category headings on the achievements screen. Kept beside the catalog's
# reader so the two cannot disagree about what a category is called.
CATEGORY_LABELS = {
    "meta": "Head of State", "war": "Warfare", "artillery": "Artillery",
    "diplomacy": "Diplomacy", "economy": "Economy", "empire": "Empire",
    "science": "Science", "society": "Society", "navy": "Navy", "air": "Air Power",
    "social": "Multiplayer", "creator": "Creator",
}


def data_strings():
    """Visible text that lives in data files rather than in the source.

    A doctrine's name and description, and the loading-screen tips, are read
    from JSON at runtime and drawn straight onto the screen. They are as
    player-facing as any label, and none of them appear in a DrawText call for
    the source scanner to find -- so a game "fully translated" by that scanner
    still shows forty-five English doctrines.
    """
    out = {}
    pol = os.path.join(ROOT, "data", "policies.json")
    if os.path.exists(pol):
        d = json.load(open(pol, encoding="utf-8"))
        for entry in d.get("policies", []):
            for field in ("name", "description"):
                v = entry.get(field)
                if v:
                    out.setdefault(v, []).append("data/policies.json")
    # Regional law: its own file, and its names and descriptions are drawn on
    # the Districts tab exactly the way a doctrine's are drawn on the Politics
    # one, so they are translated the same way.
    laws = os.path.join(ROOT, "data", "district_laws.json")
    if os.path.exists(laws):
        d = json.load(open(laws, encoding="utf-8"))
        for entry in d.get("laws", []):
            for field in ("name", "description"):
                v = entry.get(field)
                if v:
                    out.setdefault(v, []).append("data/district_laws.json")
    # THE CREDITS ROLL, which is a text file the menu draws line by line.
    #
    # Only the HEADINGS. A credits file is mostly proper names -- people, song
    # titles, the libraries and fonts the game links -- and a name is the same
    # name in every language; offering "Pr1nted" and "Parade Uniform" to twenty
    # translators invites twenty different spellings of them. The "@" lines are
    # the roles those names sit under ("Lead programmer", "Original music",
    # "Fonts"), and those are words.
    credits = os.path.join(ROOT, "data", "credits.txt")
    if os.path.exists(credits):
        for line in open(credits, encoding="utf-8"):
            line = line.strip()
            if not line.startswith("@"):
                continue
            heading = line[1:].strip()
            if heading:
                out.setdefault(heading, []).append("data/credits.txt")

    # Achievements. Their names and descriptions are compiled into the game from
    # tools/achievements/catalog.json (so editing a shipped file cannot change
    # one), which puts them out of the source scanner's sight: the generated
    # table is a struct of literals, the shape this extractor cannot read.
    ach = os.path.join(ROOT, "tools", "achievements", "catalog.json")
    if os.path.exists(ach):
        d = json.load(open(ach, encoding="utf-8"))
        for entry in d.get("achievements", []):
            for field in ("name", "desc"):
                v = entry.get(field)
                if v:
                    out.setdefault(v, []).append("tools/achievements/catalog.json")
        for v in CATEGORY_LABELS.values():
            out.setdefault(v, []).append("tools/achievements/catalog.json")

    tips = os.path.join(ROOT, "data", "tips.json")
    if os.path.exists(tips):
        d = json.load(open(tips, encoding="utf-8"))
        for t in d.get("tips", []):
            if t:
                out.setdefault(t, []).append("data/tips.json")
    return out


def collect():
    found = {}          # string -> [where]
    for dirpath, _dirs, files in os.walk(SRC):
        for fn in sorted(files):
            if not fn.endswith((".cpp", ".h")):
                continue
            # Third-party headers vendored into src/ are not ours to translate.
            if fn in ("json.hpp", "nanosvg.h", "nanosvgrast.h", "miniz.h"):
                continue
            # Headless self-play prints a telemetry log -- "alive %d wars %lld
            # ceasefire offers %lld" and a dozen like it. Nobody reads that as
            # a player, and a translated column header would only make the
            # numbers harder to line up.
            if fn == "Game_AITrain.cpp":
                continue
            # Same reasoning for the hand-run --llm-letter diagnostic: its one
            # long literal is the letter it SENDS to a model, not text drawn to
            # anybody, and it is written in English on purpose because that is
            # what the check is about.
            if fn == "Game_LlmLetter.cpp":
                continue
            path = os.path.join(dirpath, fn)
            rel = os.path.relpath(path, ROOT)
            text = open(path, encoding="utf-8", errors="replace").read()

            # Drawing calls, line by line -- but a C++ literal can itself span
            # lines, because adjacent string literals concatenate:
            #
            #     T("the first half "
            #       "and the second")
            #
            # is ONE string. Reading this line by line took the first half and
            # dropped the rest, and --check still said ok, so the string shipped
            # half translatable and nothing reported it. A long format string is
            # exactly the kind a programmer wraps, which is to say the longest
            # and most valuable ones are the ones that were silently truncated.
            #
            # So joined first, reporting the line the literal STARTS on. Only a
            # quote-to-quote break is joined: `"a",\n "b"` has a comma between
            # them and stays two separate arguments, which is what it is.
            for n, line in enumerate(join_wrapped_literals(text), 1):
                # Comments explain the code and sometimes quote it. A doc
                # comment showing `T("New World")` as an example is not a
                # string the game draws, and putting it in front of a
                # translator wastes their time on a sentence nobody sees.
                stripped = line.lstrip()
                if stripped.startswith(("//", "*", "/*")):
                    continue
                if not has_drawing_call(line):
                    continue
                for lit in literals_in(line):
                    if is_prose(lit):
                        found.setdefault(lit, []).append(f"{rel}:{n}")
                # A bare lower-case word is usually a key. Inside T() it is not:
                # "none" and "idle" were wrapped and never collected.
                for lit in bare_t_keys(line):
                    found.setdefault(lit, []).append(f"{rel}:{n}")

            # Marked regions: see REGION.
            for start, region in regions(text):
                n0 = text[:start].count("\n") + 1
                for n, line in enumerate(join_wrapped_literals(region), n0):
                    if not line.lstrip().startswith("//"):
                        for lit in literals_in(line):
                            if is_prose(lit):
                                found.setdefault(lit, []).append(f"{rel}:{n}")

            # ANY LOCAL TABLE OF LABELS, not just the named ones above.
            #
            # DELIBERATELY `const char*[]` AND NOT ANY BRACED TABLE. Widening
            # this to every `T name[] = {...}` was tried and reverted: it swept
            # in WASM signatures like "(iiii)i", Gearbox permission ids, the
            # screenshot tour's shot names and whole pages of scripting
            # documentation -- four hundred keys, most of which must never be
            # translated. A struct table that does hold real labels is handled
            # by wrapping those labels in T() where they are written.
            #
            # `const char* tabs[] = {"Available", "Implementing", ...}` is drawn
            # later as tabs[i], so no literal ever appears on a drawing line and
            # LABEL_TABLES only helps if somebody remembered to add the name.
            # The policy tabs, the analysis columns and several settings rows
            # were all missed that way. Matching the SHAPE rather than the name
            # means a new table is collected the day it is written.
            # A TABLE THE PROGRAM READS RATHER THAN SHOWS.
            #
            # Some of these tables are English VOCABULARY, matched against
            # English data: the forms PoliticalIdentity.cpp strips off a
            # country name before applying a new one, the direction words the
            # breakaway namer takes off a region, the templates it builds an
            # internal name FROM. Translating those does nothing -- the
            # comparison is against the English source string either way -- and
            # collecting them put ninety keys in front of every translator that
            # could not appear on screen whatever they wrote.
            #
            # The names those tables BUILD are translated, as patterns, in
            # src/i18n/Locale.cpp. `// i18n-ignore` on the line above a table
            # says so, and it has to be written down rather than inferred:
            # nothing about the shape of the table distinguishes vocabulary
            # from labels.
            for start, body in label_tables(text):
                n = text[:start].count("\n") + 1
                if "i18n-ignore" in "\n".join(text[:start].split("\n")[-3:]):
                    continue
                for lit in literals_in(body):
                    if is_prose(lit):
                        found.setdefault(lit, []).append(f"{rel}:{n}")

            # A LABEL PARKED IN A VARIABLE ON THE WAY TO BEING DRAWN.
            #
            #   const char* hint = page == Hub ? "Esc  back to menu" : "Esc  back";
            #   DrawText(hint, ...);
            #
            # The literal is nowhere near a drawing call, so the scan above
            # never saw it -- and the shadowed DrawText translates whatever it
            # is handed, so the ONLY thing standing between these and a
            # translation was their absence from this file. A hundred and six
            # of them: the multiplayer title, every confirmation dialogue, the
            # map editor's pickers, "You have unsaved changes!".
            #
            # Narrow on purpose, and narrower than it looks: `const char*`
            # only, so a std::string built at runtime is not mistaken for a
            # label, and every id-shaped literal the pattern does reach --
            # env-var names, kebab ids, paths, extension lists, JSON -- is
            # turned away by _ID_PATTERNS above rather than by a list of
            # exceptions that would go stale. A label that IS id-shaped
            # ("ON", "OFF") is wrapped in T() where it is written, which the
            # scan above already collects.
            #
            # ANCHORED TO THE START OF A LINE, which is not cosmetic: without
            # it the pattern matches the declaration inside `if (const char*
            # why = warGoalText(goal))`, whose condition has no semicolon, and
            # then runs on into the NEXT statement and collects a fragment of
            # it. Two of those got in -- '\n\nThey declare it ' and 'rejected
            # entry "' -- both halves of a sentence built with +, neither
            # translatable on its own.
            for start, rhs in label_variables(text):
                # MASK the T()/tr() calls rather than skipping the whole
                # declaration. Skipping it was wrong the moment one branch of a
                # ternary was already wrapped and the other was not:
                #
                #   const char* r = !can ? "Revert (no snapshot for this turn)"
                #                        : TextFormat(T("Revert to turn %d"), n);
                #
                # -- the first branch is as drawn as the second, and it silently
                # left en.json when the second was wrapped. What is already
                # inside a T() is collected by the scan above; what is beside it
                # still has to be collected here.
                rhs = mask_calls(rhs, ("T", "tr"))
                # An environment variable's NAME, which is the one other thing
                # that reaches this rule looking like a label. Masked by the
                # call it sits in rather than by its shape: excluding every
                # SCREAMING_CASE literal also excluded "AD", "BC", "ON", "OFF"
                # and "ALWAYS", and the date on every screen went back to
                # English because of it.
                rhs = mask_calls(rhs, ("getenv",))
                n = text[:start].count("\n") + 1
                # `i18n-ignore` above the declaration, same as for the tables:
                # the no-window message is four adjacent literals that C++ joins
                # into one paragraph, and it is printed before a font exists.
                if "i18n-ignore" in "\n".join(text[:start].split("\n")[-3:]):
                    continue
                for lit in literals_in(rhs):
                    if is_prose(lit):
                        found.setdefault(lit, []).append(f"{rel}:{n}")

            # The research tree is built by calls to a local add() helper,
            # whose second and third arguments are the node's name and the
            # sentence shown under it. Eighty-three nodes, none of which any
            # DrawText call mentions.
            if fn == "Game_Research.cpp":
                # intel() is add() for the fog-only nodes, and air() and part()
                # for the air force's: the same three leading arguments, so
                # the same pattern. Missing air() and part() left all 35 air
                # nodes English in every language for the whole of Phase 6.
                for start, name, sentence in research_nodes(text):
                    n = text[:start].count("\n") + 1
                    for lit in (unescape(name[1:-1]), unescape(sentence[1:-1])):
                        if is_prose(lit):
                            found.setdefault(lit, []).append(f"{rel}:{n}")

            # RULE HEADERS WHOSE STRINGS ARE ALL FOR SHOWING. The air force's
            # rules are pure headers with no T() in them -- they are unit-tested
            # without a font -- and hand their names and refusals ("No engine",
            # "Out of range") to code that draws them through T(). They live in
            # sized tables (`N[R_COUNT]`), a part catalogue of structs and
            # `return "..."` lines, none of which any rule above reads, so every
            # one of them shipped English. Every prose literal in these files is
            # collected; comments and #include lines are not.
            if fn in RULE_HEADERS:
                for n, line in enumerate(join_wrapped_literals(text), 1):
                    st = line.lstrip()
                    if st.startswith(("//", "*", "/*", "#")) or "static_assert" in line:
                        continue
                    line = line.split("//")[0]
                    for lit in literals_in(line):
                        if is_prose(lit):
                            found.setdefault(lit, []).append(f"{rel}:{n}")

            # Label tables.
            for table in LABEL_TABLES:
                # Up to the closing "};", not the first "}": a table whose
                # rows are themselves braced would otherwise yield row one.
                m = named_table(text, table)
                if not m:
                    continue
                n = text[:m[0]].count("\n") + 1
                for lit in literals_in(m[1]):
                    if is_prose(lit):
                        found.setdefault(lit, []).append(f"{rel}:{n}")
    return found



# The cast: a speaker's KEY is an id a .oddlg branches on and never changes,
# but the `display` beside it and the `role` under it are prose the player
# reads -- "lazy advisor" has no business staying English on a translated
# screen. Only those two fields are taken; the key is deliberately not.
def cast_strings(found):
    path = os.path.join(ROOT, "data", "comms", "cast.json")
    if not os.path.exists(path):
        return
    rel = os.path.relpath(path, ROOT)
    d = json.load(open(path, encoding="utf-8"))
    for name, c in (d.get("characters") or {}).items():
        if not isinstance(c, dict):
            continue
        for field in ("display", "role"):
            v = c.get(field)
            if isinstance(v, str) and is_prose(v):
                found.setdefault(v, []).append(f"{rel}:{name}.{field}")


def main():
    found = collect()
    for k, where in data_strings().items():
        found.setdefault(k, []).extend(where)
    cast_strings(found)
    # The file is the keys in source order of first sighting, with English as
    # its own value: en.json is what every other language is diffed against.
    data = {k: k for k in sorted(found)}
    os.makedirs(os.path.dirname(OUT), exist_ok=True)

    if "--check" in sys.argv:
        if not os.path.exists(OUT):
            print("data/lang/en.json does not exist; run tools/i18n_extract.py")
            return 1
        have = json.load(open(OUT, encoding="utf-8"))
        missing = [k for k in data if k not in have]
        extra = [k for k in have if k not in data]
        if missing or extra:
            print(f"data/lang/en.json is out of date: "
                  f"{len(missing)} new string(s), {len(extra)} no longer drawn")
            for k in missing[:10]:
                print(f"  + {k}   ({found[k][0]})")
            for k in extra[:10]:
                print(f"  - {k}")
            return 1
        print(f"ok    {len(have)} strings, en.json matches the source")
        return 0

    with open(OUT, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False, indent=1, sort_keys=True)
        f.write("\n")
    print(f"wrote {OUT}: {len(data)} strings")
    counts = {}
    for k, where in found.items():
        for w in where:
            counts[w.split(":")[0]] = counts.get(w.split(":")[0], 0) + 1
    for f_, c in sorted(counts.items(), key=lambda kv: -kv[1])[:12]:
        print(f"  {c:5d}  {f_}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
