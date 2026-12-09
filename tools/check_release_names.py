#!/usr/bin/env python3
"""Three lists of platform names that must agree, checked as one.

    python3 tools/check_release_names.py

1. GameUpdates::platformKey() (src/GameUpdates.cpp) -- the release asset the
   in-game updater downloads for the build it is running in.
2. The artifacts the release workflows build (release-game.yml, bsd-game.yml,
   other-os-game.yml)
   -- what actually gets attached to a release as OpenDoctrines-<x>.zip.
3. The download page's buttons (packaging/web/site/download.html).
4. The dedicated server's platforms (release-server.yml), which must match the
   game's desktop platforms -- the server is what people run on a Pi or an Arm
   VPS -- apart from the BSDs (FreeBSD, OpenBSD, NetBSD), the other-os
   systems (illumos, Haiku, SerenityOS), DOS and the Wii, which have no server
   build (DOS and the Wii have no network to serve on), and the Raspberry Pi OS
   game builds,
   whose server is the Linux arm64/armv7 one: a server draws nothing, so
   OpenGL ES changes nothing for it.
5. The PS Vita's .vpk, which no updater key names (a .vpk is installed by
   VitaShell, never unpacked over the game -- as the APK): the page's .vpk
   button must name what other-os-game.yml uploads.

WHY. They are maintained by hand in three files, and every way they can drift
is silent. An updater key with no artifact means "no download for this
platform" for every player on it; an artifact no key names is a build no
installed copy can ever update to; a page button for a name nobody builds is a
404 the page hides, so nobody notices. The updater was already wrong this way
before the 32-bit and Arm ports -- every Linux build asked for linux-x64 -- and
nothing caught it.

Exit 0 when the lists agree, 1 with the differences when they do not.
"""
import os
import string
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


# A release name's characters, and the scanners that pick names out of the
# workflow and page sources.
NAME_CHARS = frozenset(string.ascii_letters + string.digits + "_-")
WORD_CHARS = frozenset(string.ascii_letters + string.digits + "_")
LOWER = frozenset(string.ascii_lowercase)
LOWER_DIGITS = LOWER | frozenset(string.digits)
OD = "OpenDoctrines-"
# Platforms with no server build, besides the BSDs.
NO_SERVER = ("illumos", "haiku", "serenity", "raspios", "dos", "wii", "3ds", "riscos")


def _run(s, i, chars):
    while i < len(s) and s[i] in chars:
        i += 1
    return i


def _ws(s, i):
    while i < len(s) and s[i].isspace():
        i += 1
    return i


def _each(text, lead, parse, ws="*"):
    """parse(text, k) after every `lead`, left to right, never overlapping an
    earlier hit. ws: whitespace after lead -- "" none, "*" any, "+" some.
    parse returns (value, end) or None."""
    out, i = [], 0
    while True:
        i = text.find(lead, i)
        if i < 0:
            return out
        j = k = i + len(lead)
        if ws:
            k = _ws(text, j)
        hit = parse(text, k) if ws != "+" or k > j else None
        if hit is None:
            i += 1
        else:
            out.append(hit[0])
            i = hit[1]


def _name(s, k, prefix=OD, least=1):
    """`prefix` and `least` or more name characters at k: (all of it, end) or None."""
    if not s.startswith(prefix, k):
        return None
    e = _run(s, k + len(prefix), NAME_CHARS)
    return (s[k:e], e) if e >= k + len(prefix) + least else None


def _then(hit, s, tail):
    """hit, if `tail` follows it, with the end moved past tail."""
    if hit is not None and s.startswith(tail, hit[1]):
        return hit[0], hit[1] + len(tail)
    return None


def _quoted_name(s, k):
    """`"OpenDoctrines-<name>"` at k, without the quotes."""
    return _then(_name(s, k + 1), s, '"') if s.startswith('"', k) else None


def _bsd_len(s, k):
    """Length of `<lowercase>+bsd-` at k, or 0."""
    e = _run(s, k, LOWER)
    if e - k > 3 and s.startswith("bsd-", e - 3):
        return e + 1 - k
    return 0


def _bsd_name(s, k):
    """`"<lowercase>+bsd-<name chars>+"` at k, without the quotes."""
    n = _bsd_len(s, k + 1) if s.startswith('"', k) else 0
    return _then(_name(s, k + 1, s[k + 1:k + 1 + n]), s, '"') if n else None


def _matrix_name(s, k):
    """`{ name: <a-z0-9>+-<word chars>+ ,` at k: the name."""
    if not s.startswith("{", k):
        return None
    k = _ws(s, k + 1)
    if not s.startswith("name:", k):
        return None
    k = _ws(s, k + len("name:"))
    e = _run(s, k, LOWER_DIGITS)
    if e == k or not s.startswith("-", e):
        return None
    e2 = _run(s, e + 1, WORD_CHARS)
    end = _ws(s, e2)
    return (s[k:e2], end + 1) if e2 > e + 1 and s.startswith(",", end) else None


def _asset(s, k, ext):
    """`OpenDoctrines-<anything but a quote><ext>"` at k: the name with ext."""
    q = s.find('"', k)
    v = s[k:q] if q >= 0 else ""
    if v.startswith(OD) and len(v) > len(OD) + len(ext) and v.endswith(ext):
        return v, q + 1
    return None


def _no_server(n):
    """Whether release name n is a platform with no server build."""
    if not n.startswith(OD):
        return False
    rest = n[len(OD):]
    return bool(_bsd_len(rest, 0)) or rest.startswith(tuple(p + "-" for p in NO_SERVER))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def updater_keys():
    src = read("src/GameUpdates.cpp")
    a = src.index("std::string GameUpdates::platformKey()")
    b = src.index("\n}\n", a)
    names = set(_each(src[a:b], "return", _quoted_name, ws="+"))
    # The keys that deliberately match nothing: unknown architectures and the
    # APK, which is never replaced by unpacking a zip.
    return {n for n in names if not n.endswith(("-unknown", "-none")) and n != "OpenDoctrines-unknown"}


def built_artifacts():
    names = set(_each(read(".github/workflows/release-game.yml"), "artifact:", _name))
    # bsd-game.yml builds its matrix in a plan step, so its names are the
    # entries' "name" fields, released as OpenDoctrines-<name> (the plan step
    # sets "artifact" that way).
    names |= {"OpenDoctrines-" + n for n in
              _each(read(".github/workflows/bsd-game.yml"), '"name":', _bsd_name)}
    # other-os-game.yml names its entries in a YAML matrix, not a JSON plan.
    names |= {"OpenDoctrines-" + n for n in
              _each(read(".github/workflows/other-os-game.yml"), "-", _matrix_name)}
    # The browser build is a page, not an install, and has no updater key.
    return {n for n in names if not n.endswith("-web")}


def edition_zips():
    # Editions with releases of their own (freertos-v* tags): the page offers
    # them, but no build's updater ever replaces itself with one.
    return set(_each(read(".github/workflows/freertos.yml"), "dist/",
                     lambda s, k: _then(_name(s, k), s, ".zip"), ws=""))


def server_platforms():
    names = [n[len("OpenDoctrinesServer-"):] for n in
             _each(read(".github/workflows/release-server.yml"), "artifact:",
                   lambda s, k: _name(s, k, "OpenDoctrinesServer-"))]
    return set(names)


def page_zips():
    html = read("packaging/web/site/download.html")
    return {m[: -len(".zip")] for m in _each(html, 'data-asset="', lambda s, k: _asset(s, k, ".zip"), ws="")}


def page_vpks():
    html = read("packaging/web/site/download.html")
    return {m[: -len(".vpk")] for m in _each(html, 'data-asset="', lambda s, k: _asset(s, k, ".vpk"), ws="")}


def built_vpks():
    # The Vita job's ARTIFACT, uploaded as dist/<ARTIFACT>.vpk.
    wf = read(".github/workflows/other-os-game.yml")
    if ".vpk" not in wf:
        return set()
    return set(_each(wf, "ARTIFACT:",
                     lambda s, k: _name(s, k, OD + "vita", least=0)))


def main():
    keys, built, page = updater_keys(), built_artifacts(), page_zips()
    problems = []
    for n in sorted(page_vpks() - built_vpks()):
        problems.append(f"download page offers {n}.vpk, which no release workflow builds")
    for n in sorted(keys - built):
        problems.append(f"updater asks for {n}.zip, but no release workflow builds it")
    for n in sorted(built - keys):
        problems.append(f"{n}.zip is released, but no build's updater ever asks for it")
    for n in sorted(page - built - edition_zips()):
        problems.append(f"download page offers {n}.zip, which no release workflow builds")
    # The dedicated server ships wherever the game does -- it is what people
    # run on a Pi or an Arm VPS -- except the BSDs, which have no server build.
    game_desktop = {n.replace("OpenDoctrines-", "") for n in built
                    if not _no_server(n)}
    server = server_platforms()
    for p in sorted(game_desktop - server):
        problems.append(f"the game ships for {p}, but release-server.yml has no server for it")
    for p in sorted(server - game_desktop):
        problems.append(f"release-server.yml builds a server for {p}, which the game does not ship")
    if problems:
        print("release names disagree:")
        for p in problems:
            print("  " + p)
        return 1
    print(f"release names agree: {len(keys)} game platforms "
          f"({', '.join(n.replace('OpenDoctrines-', '') for n in sorted(keys))}); "
          f"server on {len(server)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
