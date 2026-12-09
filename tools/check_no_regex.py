#!/usr/bin/env python3
"""No regular expressions in this codebase.

    tools/check_no_regex.py              check every tracked file; exit 1 on a hit
    tools/check_no_regex.py PATH ...     check only these files
    tools/check_no_regex.py --summary    counts per file instead of every line

THE RULE. Regex is banned. Parse with string methods (split, partition,
startswith, find, isdigit, a small loop), match literal text with grep -F,
match file names with fnmatch/globs. A regex is allowed only where nothing else
will do, and then the line itself or the line just above it must say so, in
that language's comment syntax:

    // can't change regex here, still hate it though
    #  can't change regex here, still hate it though

This checker finds regex without using any: Python is read through `ast`, the
other languages with small hand-written scanners. They are deliberately
conservative -- a false alarm costs one comment, a miss costs the rule.

What counts as regex, per language:
  Python      import re / regex, and every re.<anything>
  JS/TS/HTML  regex literals /.../, RegExp(...), .match( .matchAll( .search(
              (the last three turn a string argument into a regex)
  C/C++       <regex>, std::regex, regcomp/regexec
  CMake       REGEX, MATCHES, CMAKE_MATCH_
  Shell/YAML  grep/rg without -F, egrep, sed with a pattern, awk with ~ match
              sub gsub or a /pattern/, [[ =~ ]], find -regex
  PowerShell  -match -notmatch -replace -split [regex] switch -regex,
              Select-String without -SimpleMatch
  Go/Java/Rust  regexp, java.util.regex, .matches/.replaceAll/.split, regex::
"""
import ast
import os
import subprocess
import sys

MARK = "can't change regex here"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Not ours, not code, or generated from something this checks anyway.
SKIP_PREFIXES = ("third_party/", "data/", "docs/", "wiki/", "art/")
SKIP_SUFFIXES = (".md", ".txt", ".json", ".png", ".svg", ".webp", ".gif",
                 ".xml", ".pyc", ".kra", ".oddlg", ".odmap", ".odsv", ".a",
                 ".lib", ".zip", ".ttf", ".otf", ".wav", ".ogg", ".mp3")
SELF = "tools/check_no_regex.py"


def allowed(lines, i):
    return MARK in lines[i] or (i > 0 and MARK in lines[i - 1])


# ------------------------------------------------------------------ python --

def check_python(text):
    try:
        tree = ast.parse(text)
    except SyntaxError:
        return [(n, "import re (unparsed file)") for n, l in enumerate(text.splitlines())
                if l.strip().startswith(("import re", "from re "))]
    names = set()
    hits = []
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for a in node.names:
                if a.name in ("re", "regex"):
                    names.add(a.asname or a.name)
                    hits.append((node.lineno - 1, "import " + a.name))
        elif isinstance(node, ast.ImportFrom) and node.module in ("re", "regex"):
            hits.append((node.lineno - 1, "from " + node.module + " import"))
            for a in node.names:
                names.add(a.asname or a.name)
    for node in ast.walk(tree):
        if (isinstance(node, ast.Attribute) and isinstance(node.value, ast.Name)
                and node.value.id in names):
            hits.append((node.lineno - 1, node.value.id + "." + node.attr))
        elif isinstance(node, ast.Name) and node.id in names and not isinstance(node.ctx, ast.Store):
            hits.append((node.lineno - 1, node.id))
    return hits


# ---------------------------------------------------------------------- js --

JS_BEFORE_REGEX = set("(,=:[!&|?{};+-*%<>~^")
JS_WORDS_BEFORE_REGEX = {"return", "typeof", "case", "do", "else", "in", "of",
                         "void", "throw", "delete", "new", "yield", "await"}


def check_js(text, line_base=0):
    hits = []
    i, n, line = 0, len(text), line_base
    if text.startswith("#!"):          # a shebang is not a regex literal
        i = text.find("\n")
        i = n if i < 0 else i
    prev = ""          # last significant character in code
    word = ""          # last identifier in code
    while i < n:
        c = text[i]
        if c == "\n":
            line += 1
            i += 1
            continue
        if c in " \t\r":
            i += 1
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                i += 1
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            line += text.count("\n", i, j)
            i = j
            continue
        if c in "'\"`":
            q, i = c, i + 1
            while i < n and text[i] != q:
                if text[i] == "\\":
                    i += 1
                elif text[i] == "\n":
                    line += 1
                i += 1
            i += 1
            prev, word = q, ""
            continue
        if c == "/":
            if prev == "" or prev in JS_BEFORE_REGEX or word in JS_WORDS_BEFORE_REGEX:
                hits.append((line, "regex literal"))
                i += 1
                in_class = False
                while i < n and text[i] != "\n":
                    if text[i] == "\\":
                        i += 2
                        continue
                    if text[i] == "[":
                        in_class = True
                    elif text[i] == "]":
                        in_class = False
                    elif text[i] == "/" and not in_class:
                        break
                    i += 1
                i += 1
                while i < n and text[i].isalpha():
                    i += 1
                prev, word = "/", ""
                continue
        if c.isalnum() or c in "_$":
            j = i
            while j < n and (text[j].isalnum() or text[j] in "_$"):
                j += 1
            word = text[i:j]
            if word == "RegExp":
                hits.append((line, "RegExp"))
            if i > 0 and text[i - 1] == "." and word in ("match", "matchAll", "search"):
                k = j
                while k < n and text[k] in " \t":
                    k += 1
                if k < n and text[k] == "(":
                    hits.append((line, "." + word + "("))
            prev = word[-1]
            i = j
            continue
        prev, word = c, ""
        i += 1
    return hits


def check_html(text):
    hits, pos = [], 0
    low = text.lower()
    while True:
        s = low.find("<script", pos)
        if s < 0:
            return hits
        body = low.find(">", s)
        e = low.find("</script", body)
        if body < 0 or e < 0:
            return hits
        hits += check_js(text[body + 1:e], text.count("\n", 0, body + 1))
        pos = e


# --------------------------------------------------------------------- c++ --

def check_cpp(lines):
    out = []
    for i, l in enumerate(lines):
        s = l.split("//", 1)[0]
        for tok in ("<regex>", "std::regex", "std::wregex", "regcomp(", "regexec("):
            if tok in s:
                out.append((i, tok))
                break
    return out


# ------------------------------------------------------------------- cmake --

def strip_hash_comment(l):
    q = None
    for k, c in enumerate(l):
        if q:
            if c == q:
                q = None
        elif c in "'\"":
            q = c
        elif c == "#" and (k == 0 or l[k - 1] in " \t;("):
            return l[:k]
    return l


def words(s):
    out, cur = [], ""
    for c in s:
        if c.isalnum() or c == "_":
            cur += c
        else:
            if cur:
                out.append(cur)
            cur = ""
    if cur:
        out.append(cur)
    return out


def check_cmake(lines):
    out = []
    for i, l in enumerate(lines):
        w = words(strip_hash_comment(l))
        for tok in ("REGEX", "MATCHES", "CMAKE_MATCH_0", "CMAKE_MATCH_1",
                    "CMAKE_MATCH_2", "CMAKE_MATCH_3", "CMAKE_MATCH_COUNT"):
            if tok in w:
                out.append((i, tok))
                break
    return out


# ------------------------------------------------------------------- shell --

SEPARATORS = ("|", "||", "&&", ";", ")", "`")


def shell_tokens(s):
    """Whitespace tokens with quotes kept together; separators split out."""
    toks, cur, q = [], "", None
    k = 0
    while k < len(s):
        c = s[k]
        if q:
            cur += c
            if c == q:
                q = None
        elif c in "'\"":
            q = c
            cur += c
        elif c in " \t":
            if cur:
                toks.append(cur)
            cur = ""
        elif c in "|;&()`":
            if cur:
                toks.append(cur)
            cur = ""
            two = s[k:k + 2]
            if two in ("||", "&&", "$("):
                toks.append(two)
                k += 1
            else:
                toks.append(c)
        else:
            cur += c
        k += 1
    if cur:
        toks.append(cur)
    return toks


def unquote(t):
    if len(t) >= 2 and t[0] == t[-1] and t[0] in "'\"":
        return t[1:-1]
    return t


def command_args(toks, k):
    args = []
    for t in toks[k + 1:]:
        if t in SEPARATORS or t in ("$(",):
            break
        args.append(t)
    return args


def is_env_assignment(t):
    name, eq, _ = t.partition("=")
    return bool(eq) and name != "" and (name[0].isalpha() or name[0] == "_") \
        and all(c.isalnum() or c == "_" for c in name)


def is_command_position(toks, k):
    # `LC_ALL=C grep x` -- assignments in front of a command do not move it.
    j = k
    while j > 0 and is_env_assignment(toks[j - 1]):
        j -= 1
    if j != k:
        return is_command_position(toks, j)
    return k == 0 or toks[k - 1] in SEPARATORS + ("$(", "(", "!", "then", "do",
                                                    "else", "elif", "until", "if", "while", "xargs",
                                                    "sudo", "exec", "time", "command")


def grep_fixed(args):
    for a in args:
        if a == "--":
            break
        if a.startswith("--"):
            if a in ("--fixed-strings",):
                return True
            continue
        if a.startswith("-") and "F" in a[1:]:
            return True
    return False


def sed_has_pattern(args):
    for a in args:
        u = unquote(a)
        if a.startswith("-") and not a.startswith("-e"):
            if "E" in a or "r" in a[1:]:
                return True
            continue
        if "/" in u:
            return True
        if len(u) > 1 and u[0] == "s" and not u[1].isalnum():
            return True
        for piece in u.replace(";", "\n").splitlines():
            p = piece.strip()
            if len(p) > 1 and p[0] == "s" and not p[1].isalnum() and p[1] not in " ":
                return True
    return False


def awk_has_regex(args):
    prog = ""
    it = iter(args)
    for a in it:
        if a in ("-v", "-F", "-f"):
            next(it, None)          # the option's own argument
            continue
        if a.startswith("-"):
            continue
        prog = unquote(a)
        break
    if "~" in prog or "match(" in prog or "sub(" in prog:
        return True
    last = "{"
    for c in prog:
        if c == "/" and last in "{;!(&|,":
            return True
        if c not in " \t\n":
            last = c
    return False


def shell_line_why(s, depth=0):
    """Why this one shell command line uses a regex, or None. Looks inside
    quoted strings and command substitutions too: `"$(grep -E x)"` and
    `check "..." "grep -q ^x f"` run a regex just as surely as a bare grep."""
    if depth > 4:
        return None
    toks = shell_tokens(s)
    for k, t in enumerate(toks):
        base = t.rsplit("/", 1)[-1]
        if t == "=~":
            return "=~"
        if t in ("-regex", "-iregex"):
            return "find " + t
        if is_command_position(toks, k):
            if base == "egrep":
                return "egrep"
            if base in ("grep", "rg", "zgrep") and not grep_fixed(command_args(toks, k)):
                return base + " without -F"
            if base in ("sed", "gsed") and sed_has_pattern(command_args(toks, k)):
                return "sed with a pattern"
            if base in ("awk", "gawk", "mawk") and awk_has_regex(command_args(toks, k)):
                return "awk with a regex"
            if t == "git" and k + 1 < len(toks) and toks[k + 1] == "grep" \
                    and not grep_fixed(command_args(toks, k + 1)):
                return "git grep without -F"
            if base.startswith("python") and k + 2 < len(toks) and toks[k + 1] == "-c":
                code = unquote(toks[k + 2])
                if check_python(code):
                    return "python -c using re"
    # Inside quotes and substitutions: scan the text again as shell.
    for t in toks:
        inner = []
        if len(t) >= 2 and t[0] in "'\"" and t[-1] == t[0]:
            inner.append(t[1:-1])
        pos = 0
        while True:
            a = t.find("$(", pos)
            if a < 0:
                break
            level, b = 0, a + 1
            while b < len(t):
                if t[b] == "(":
                    level += 1
                elif t[b] == ")":
                    level -= 1
                    if level == 0:
                        break
                b += 1
            inner.append(t[a + 2:b])
            pos = b
        for piece in inner:
            if piece and piece != s:
                why = shell_line_why(piece, depth + 1)
                if why:
                    return why
    return None


HEREDOC_LANGS = (("python", "py"), ("bash", "sh"), ("sh ", "sh"), ("node", "js"))


def check_shell(lines):
    out = []
    joined = []
    i = 0
    while i < len(lines):
        start, buf = i, lines[i]
        while buf.rstrip().endswith("\\") and i + 1 < len(lines):
            i += 1
            buf = buf.rstrip()[:-1] + " " + lines[i]
        joined.append((start, buf, i))
        i += 1
    skip_until = -1
    for start, l, last in joined:
        if start <= skip_until:
            continue
        s = l.lstrip()
        if s.startswith("#"):
            continue
        s = strip_hash_comment(l)
        why = shell_line_why(s)
        if why:
            out.append((start, why))
        # A heredoc: its body is another language (python3 - <<EOF) or data.
        h = s.find("<<")
        if h >= 0 and not s[h:].startswith("<<<"):
            rest = s[h + 2:].lstrip("-~ ").split()
            if rest:
                delim = rest[0].strip("'\"")
                body_start = last + 1
                j = body_start
                while j < len(lines) and lines[j].strip() != delim:
                    j += 1
                if j >= len(lines) or not delim or not (delim[0].isalpha() or delim[0] == "_"):
                    # No closing line: that `<<` was a shift or text in a
                    # string, not a heredoc. Skipping to the end of the file
                    # here once hid sixty lines of regex from this checker.
                    continue
                body = lines[body_start:j]
                lang = None
                for key, kind_ in HEREDOC_LANGS:
                    if key in s[:h]:
                        lang = kind_
                        break
                hits = []
                if lang == "py":
                    import textwrap
                    hits = check_python(textwrap.dedent("\n".join(body)))
                elif lang == "js":
                    hits = check_js("\n".join(body))
                elif lang == "sh":
                    hits = check_shell(body)
                for ln, w in hits:
                    out.append((body_start + ln, w + " (in a heredoc)"))
                skip_until = j
    return out


def check_yaml(lines):
    # Workflow `run:` blocks are shell; everything else in YAML is data. Treat
    # the whole file as shell -- keys and values do not look like commands.
    return check_shell(lines)


# -------------------------------------------------------------- powershell --

def check_ps(lines):
    out = []
    for i, l in enumerate(lines):
        s = strip_hash_comment(l).lower()
        toks = shell_tokens(s)
        for k, t in enumerate(toks):
            if t in ("-match", "-notmatch", "-imatch", "-cmatch", "-inotmatch", "-cnotmatch",
                     "-replace", "-ireplace", "-creplace", "-split", "-isplit", "-csplit"):
                out.append((i, t))
                break
            if t.startswith("[regex]") or t.startswith("[system.text.regularexpressions"):
                out.append((i, "[regex]"))
                break
            if t == "switch" and "-regex" in toks[k + 1:k + 3]:
                out.append((i, "switch -regex"))
                break
            if t == "select-string" and "-simplematch" not in toks:
                out.append((i, "Select-String without -SimpleMatch"))
                break
    return out


# ------------------------------------------------------------- go/java/rust --

def check_other(lines, ext):
    toks = {"go": ('"regexp"', "regexp."),
            "java": ("java.util.regex", ".matches(", ".replaceAll(", ".replaceFirst(", ".split("),
            "kt": ("Regex(", "toRegex(", ".matches("),
            "rs": ("regex::", "Regex::"),
            "cs": ("Regex", "RegularExpressions")}.get(ext, ())
    out = []
    for i, l in enumerate(lines):
        s = l.split("//", 1)[0]
        for t in toks:
            if t in s:
                out.append((i, t))
                break
    return out


# -------------------------------------------------------------------- main --

def kind(path, first_line):
    base = os.path.basename(path)
    ext = base.rsplit(".", 1)[1].lower() if "." in base else ""
    if ext == "py":
        return "py"
    if ext in ("js", "mjs", "cjs", "ts", "tsx", "jsx"):
        return "js"
    if ext in ("html", "htm"):
        return "html"
    if ext in ("c", "cc", "cpp", "cxx", "h", "hh", "hpp", "m", "mm"):
        return "cpp"
    if base == "CMakeLists.txt" or ext == "cmake" or base.endswith(".cmake.in"):
        return "cmake"
    if ext in ("sh", "bash", "zsh"):
        return "sh"
    if ext in ("yml", "yaml"):
        return "yaml"
    if ext in ("ps1", "psm1"):
        return "ps"
    if ext in ("go", "java", "kt", "rs", "cs"):
        return ext
    if first_line.startswith("#!") and ("sh" in first_line.split("/")[-1] or "bash" in first_line):
        return "sh"
    if first_line.startswith("#!") and "python" in first_line:
        return "py"
    return None


def scan(path):
    full = os.path.join(ROOT, path)
    try:
        with open(full, encoding="utf-8", errors="replace") as f:
            text = f.read()
    except (IsADirectoryError, FileNotFoundError):
        return []
    lines = text.splitlines() or [""]
    k = kind(path, lines[0])
    if k is None:
        return []
    if k == "py":
        hits = check_python(text)
    elif k == "js":
        hits = check_js(text)
    elif k == "html":
        hits = check_html(text)
    elif k == "cpp":
        hits = check_cpp(lines)
    elif k == "cmake":
        hits = check_cmake(lines)
    elif k == "sh":
        hits = check_shell(lines)
    elif k == "yaml":
        hits = check_yaml(lines)
    elif k == "ps":
        hits = check_ps(lines)
    else:
        hits = check_other(lines, k)
    seen, out = set(), []
    for ln, why in sorted(hits):
        if ln in seen or ln >= len(lines) or allowed(lines, ln):
            continue
        seen.add(ln)
        out.append((ln, why, lines[ln].strip()))
    return out


def tracked():
    out = subprocess.run(["git", "ls-files"], cwd=ROOT, capture_output=True,
                         text=True, check=True).stdout.splitlines()
    return [p for p in out
            if not p.startswith(SKIP_PREFIXES) and p != SELF
            and (os.path.basename(p) == "CMakeLists.txt" or not p.endswith(SKIP_SUFFIXES))]


def main():
    args = sys.argv[1:]
    summary = "--summary" in args
    paths = [a for a in args if a != "--summary"] or tracked()
    total, files = 0, 0
    for p in paths:
        p = os.path.relpath(os.path.abspath(p), ROOT) if os.path.isabs(p) or os.path.exists(p) else p
        hits = scan(p)
        if not hits:
            continue
        files += 1
        total += len(hits)
        if summary:
            print(f"{len(hits):5d}  {p}")
        else:
            for ln, why, src in hits:
                print(f"{p}:{ln + 1}: {why}: {src[:120]}")
    if total:
        print(f"\n{total} regex use(s) in {files} file(s). Regex is banned here: use string "
              f"methods, grep -F or fnmatch instead. Where nothing else will do, put\n"
              f"  can't change regex here, still hate it though\n"
              f"in a comment on that line or the line above.", file=sys.stderr)
        return 1
    print("no regex")
    return 0


if __name__ == "__main__":
    sys.exit(main())
