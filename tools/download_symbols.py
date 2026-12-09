#!/usr/bin/env python3
"""
Fetch the flag symbols in data/symbols/ from Wikimedia Commons, and record what
each one is licensed under.

    python3 tools/download_symbols.py            # fetch, convert, write licences
    python3 tools/download_symbols.py anchor gear   # just these

WHY ONLY SOME SYMBOLS COME FROM COMMONS

The game rasterises these with nanosvg (src/renderer/nanosvg.h), which
implements a subset of SVG and IGNORES the rest -- no gradients, no filters, no
<mask>, no <use>, no <text>, no CSS. Nothing errors; the file just renders as
something other than the picture. Measured, at the size a flag symbol is
actually drawn:

    circle_stars  <use>                 rendered COMPLETELY BLANK
    rose          detail                rendered a solid blob, 90% of the canvas
    fasces        gradient + filter     rendered unreadable, from 126 KB of art
    eagle         detail (117 KB)       rendered as noise

So Commons is the right source for GEOMETRIC symbols -- crosses, stars, the
crescent, an anchor -- and the wrong source for PICTORIAL ones. The pictorial
symbols in data/symbols/ are the project's own simplified silhouettes, which is
not a stopgap: a silhouette authored for 32px beats a rasteriser's best attempt
at heraldic linework every time. Anything added to PICKS below must be checked
by rendering it, not by looking at it on Commons.

WHAT IS DONE TO EACH FILE

  * recoloured white   -- the game draws symbols as white silhouettes onto a
                          coloured flag. Fills AND strokes: a black stroke in an
                          otherwise white symbol is the bug this exists to avoid.
  * refitted           -- into viewBox "-100 -100 200 200", scaled to fit and
                          centred, never stretched. Fitted to the ARTWORK, not
                          to the canvas the source declared around it: see
                          refit() for the saltire that spent its life drawing
                          at half the size of every other cross because those
                          are not the same rectangle.
  * sanitised          -- <script> and on* handlers removed. nanosvg would
                          ignore them, but a file in data/ is one other tools may
                          open, and it arrived off the internet.

None of that is authorship, so no licence changes because of it. Obligations are
written to data/licenses/symbols.json; run this and commit the result together.

RATE LIMIT: Commons returns HTTP 429 if asked too quickly, and says so plainly.
PAUSE below is deliberate -- do not remove it to make this faster.
"""

import json
import os
import sys
import time
import urllib.parse
import urllib.request
from xml.etree import ElementTree

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = os.path.dirname(TOOLS_DIR)
SYMBOLS_DIR = os.path.join(PROJECT_ROOT, "data", "symbols")
LICENSES = os.path.join(PROJECT_ROOT, "data", "licenses", "symbols.json")

API = "https://commons.wikimedia.org/w/api.php"
UA = "OpenDoctrines-symbols/1.0 (https://github.com/Pr1nted/OpenDoctrines)"
PAUSE = 1.5
BOX = 200.0

# Licences the project ships, and what each obliges. Same list and same purpose
# as ACCEPTED in tools/audit_flag_licenses.py: to be told about a new obligation
# rather than to accept one quietly.
ACCEPTED = {
    "Public domain": "none",
    "PD": "none",
    "CC0": "none",
    "CC BY 1.0": "attribution", "CC BY 2.0": "attribution",
    "CC BY 2.5": "attribution", "CC BY 3.0": "attribution",
    "CC BY 4.0": "attribution",
    "CC BY-SA 1.0": "attribution + share-alike on the image",
    "CC BY-SA 2.0": "attribution + share-alike on the image",
    "CC BY-SA 2.5": "attribution + share-alike on the image",
    "CC BY-SA 3.0": "attribution + share-alike on the image",
    "CC BY-SA 4.0": "attribution + share-alike on the image",
}

# symbol name in data/symbols  ->  Commons file. Every one of these was checked
# by rendering it through nanosvg first; see the note at the top of this file.
PICKS = {
    "anchor":         "Anchor pictogram.svg",
    "cross_latin":    "Christian cross.svg",
    "cross_maltese":  "Maltese Cross simplest.svg",
    "cross_nordic":   "Nordic cross.svg",
    "cross_pattee":   "Cross-Pattee-Heraldry.svg",
    "cross_saltir":   "Saltire cross icon.svg",
    "crossed_swords": "Crossed swords symbol.svg",
    "star5":          "Five Pointed Star Solid.svg",
    "star6":          "Regular hexagram.svg",
    "star_4":         "Four points star.svg",
    "star_of_david":  "Star of David.svg",
    "sun":            "Sun symbol (bold).svg",
    # Censored in game; see data/symbols/eagle_nazi.svg and Game::buildRebelFlag.
    "eagle_nazi":     "Reichsadler.svg",
}

# Deliberately NOT taken from Commons. Kept as the project's own silhouettes
# because the Commons artwork does not survive nanosvg at symbol size -- the
# measurements are in the docstring above. Listed here so the reason is on the
# record rather than looking like an oversight.
OWN_WORK_ON_PURPOSE = {
    "circle_stars":  "Commons <use> renders blank",
    "rose":          "Commons file renders as a solid blob",
    "fasces":        "Commons file uses gradient+filter, renders unreadable",
    # No generic eagle ships at all. The hand-drawn one did not read as a bird,
    # and every Commons heraldic eagle is 100 KB+ of linework that renders as
    # noise at symbol size, so the symbol was removed rather than shipped
    # looking wrong. eagle_nazi.svg is in PICKS above and does survive, because
    # it is a silhouette. If a generic one is ever wanted it has to be drawn,
    # not downloaded.
    "crescent":      "own path with a real cut-out; Commons version is CC BY-SA for no gain",
    "crescent_star": "as crescent",
    "gear":          "own evenodd path with a real hub hole",
    "diamond":       "trivial shape; Commons version carries <use> and <text>",
    "hammer_sickle": "Commons file uses a gradient",
    "mountain":      "no usable Commons candidate",
    "sword":         "no usable Commons candidate",
    "swastika":      "own simple path; censored in game either way",
    "sun_wavy":      "Commons heraldic suns are detailed linework",
    "torch":         "Commons candidates are detailed linework",
    "tree":          "Commons candidates are detailed linework",
}


def api(params):
    params = dict(params, format="json")
    req = urllib.request.Request(f"{API}?{urllib.parse.urlencode(params)}",
                                 headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.load(r)

# ── text scanning ──────────────────────────────────────────────────────────
#
# String scanning in place of patterns. Case-insensitive matches compare
# against fold(), which lowercases one character at a time so every index
# still lines up with the original text. The four extra characters are the
# ones that also match an ASCII letter case-insensitively: dotted and dotless
# I, long s and the Kelvin sign.

_FOLD_EXTRA = {"İ": "i", "ı": "i", "ſ": "s", "K": "k"}


def _fold(s):
    out = []
    for c in s:
        low = c.lower()
        out.append(_FOLD_EXTRA.get(c) or (low if len(low) == 1 else c))
    return "".join(out)


def _is_word(c):
    return c.isalnum() or c == "_"


def _skip_ws(s, i):
    while i < len(s) and s[i].isspace():
        i += 1
    return i


def _skip_word(s, i):
    while i < len(s) and _is_word(s[i]):
        i += 1
    return i


def _ends_tag(s, i, ws_ok):
    r"""End of `\s*>` (ws_ok) or `>` at s[i:], else -1."""
    if ws_ok:
        i = _skip_ws(s, i)
    return i + 1 if s.startswith(">", i) else -1


def _cut(s, spans):
    """s with each (start, end) span removed; spans ascend and do not overlap."""
    out, at = [], 0
    for a, b in spans:
        out.append(s[at:a])
        at = b
    out.append(s[at:])
    return "".join(out)


def _remove(s, find_at, needle, key=None):
    """Remove every non-overlapping match. find_at(i) -> end or -1, tried at
    each occurrence of `needle` in `key` (s, or its fold) from left to right."""
    key = s if key is None else key
    spans, i = [], key.find(needle)
    while i != -1:
        end = find_at(i)
        if end != -1:
            spans.append((i, end))
            i = key.find(needle, end if end > i else i + 1)
        else:
            i = key.find(needle, i + 1)
    return _cut(s, spans)


def _element_end(s, key, i, name):
    r"""`<name\b.*?</name\s*>` at i (in fold `key`): its end, or -1."""
    j = i + 1 + len(name)
    if j < len(s) and _is_word(s[j]):
        return -1
    close = "</" + name
    q = key.find(close, j)
    while q != -1:
        end = _ends_tag(s, q + len(close), True)
        if end != -1:
            return end
        q = key.find(close, q + 1)
    return -1


def _self_closing_end(s, j):
    """`[^>]*/>` at j: its end, or -1."""
    gt = s.find(">", j)
    return gt + 1 if gt != -1 and gt - 1 >= j and s[gt - 1] == "/" else -1


def _prefixed_name(s, i):
    r"""`<(\w+):(\w+)\b` at i: (prefix, local, end) or None."""
    j = _skip_word(s, i + 1)
    if j == i + 1 or not s.startswith(":", j):
        return None
    k = _skip_word(s, j + 1)
    if k == j + 1:
        return None
    return s[i + 1:j], s[j + 1:k], k


def _quoted_attr_end(s, i):
    r"""`\s*=\s*"[^"]*"` at i: its end, or -1."""
    i = _skip_ws(s, i)
    if not s.startswith("=", i):
        return -1
    i = _skip_ws(s, i + 1)
    if not s.startswith('"', i):
        return -1
    q = s.find('"', i + 1)
    return -1 if q == -1 else q + 1


def _whiten(s, prop, form):
    """Recolour `prop` white unless its value starts with none (any case).

    form "=":  prop = "x"  -> prop="#fff"
    form ":":  prop : x    -> prop:#fff, the value running to ; or "
    """
    key = _fold(s)
    out, at, i = [], 0, key.find(prop)
    while i != -1:
        j = _skip_ws(s, i + len(prop))
        end = -1
        if form == "=" and s.startswith("=", j):
            k = _skip_ws(s, j + 1)
            if s.startswith('"', k) and not key.startswith("none", k + 1):
                q = s.find('"', k + 1)
                if q != -1:
                    end = q + 1
        elif form == ":" and s.startswith(":", j):
            k = _skip_ws(s, j + 1)
            ok = k < len(s) and s[k] not in ';"' and not key.startswith("none", k)
            if not ok and k > j + 1:
                # The space before the value can be taken as the value's own
                # first character, so "fill: none" and "fill: ;" match too.
                k -= 1
                ok = True
            if ok:
                end = k
                while end < len(s) and s[end] not in ';"':
                    end += 1
        if end != -1:
            out.append(s[at:i])
            out.append(prop + ('="#fff"' if form == "=" else ":#fff"))
            at = end
            i = key.find(prop, end)
        else:
            i = key.find(prop, i + 1)
    out.append(s[at:])
    return "".join(out)


def _tag_end(s, j):
    """`[^>]*>` at j: its end, or -1."""
    gt = s.find(">", j)
    return -1 if gt == -1 else gt + 1


def _pi_end(s, i):
    """`<?xml[^>]*?>` at i: its end, or -1."""
    gt = s.find(">", i + 5)
    return gt + 1 if gt != -1 and gt - 1 >= i + 5 and s[gt - 1] == "?" else -1


def _script_end(s, key, i):
    r"""`<script\b.*?</script>` at i (any case): its end, or -1."""
    if i + 7 < len(s) and _is_word(s[i + 7]):
        return -1
    q = key.find("</script>", i + 7)
    return -1 if q == -1 else q + 9


def _comment_end(s, i):
    """`<!--.*?-->` at i: its end, or -1."""
    q = s.find("-->", i + 4)
    return -1 if q == -1 else q + 3


def _empty_defs_end(s, i):
    r"""`<defs\b[^>]*/>` at i: its end, or -1."""
    if i + 5 < len(s) and _is_word(s[i + 5]):
        return -1
    return _self_closing_end(s, i + 5)


def _prefixed_empty_end(s, i):
    r"""`<p:name\b[^>]*?/>` at i: its end, or -1."""
    n = _prefixed_name(s, i)
    return -1 if n is None else _self_closing_end(s, n[2])


def _prefixed_element_end(s, i):
    r"""`<p:name\b.*?</p:name\s*>` at i: its end, or -1."""
    n = _prefixed_name(s, i)
    if n is None:
        return -1
    close = "</" + n[0] + ":" + n[1]
    q = s.find(close, n[2])
    while q != -1:
        end = _ends_tag(s, q + len(close), True)
        if end != -1:
            return end
        q = s.find(close, q + 1)
    return -1


def _remove_ws_led(s, find_at):
    """Remove every non-overlapping match that starts with a whitespace
    character. find_at(i) -> end or -1, tried at each one in turn."""
    spans, i = [], 0
    while i < len(s):
        if s[i].isspace():
            end = find_at(i)
            if end != -1:
                spans.append((i, end))
                i = end
                continue
        i += 1
    return _cut(s, spans)


def _on_attr_end(s, key, i):
    r"""`\son\w+\s*=\s*"[^"]*"` at i (any case): its end, or -1."""
    if not key.startswith("on", i + 1):
        return -1
    j = _skip_word(s, i + 3)
    return -1 if j == i + 3 else _quoted_attr_end(s, j)


def _xmlns_attr_end(s, i):
    r"""`\sxmlns:\w+\s*=\s*"[^"]*"` at i: its end, or -1."""
    if not s.startswith("xmlns:", i + 1):
        return -1
    j = _skip_word(s, i + 7)
    return -1 if j == i + 7 else _quoted_attr_end(s, j)


def _prefixed_attr_end(s, i):
    r"""`\s\w+:\w+\s*=\s*"[^"]*"` at i: its end, or -1."""
    j = _skip_word(s, i + 1)
    if j == i + 1 or not s.startswith(":", j):
        return -1
    k = _skip_word(s, j + 1)
    return -1 if k == j + 1 else _quoted_attr_end(s, k)


def _viewbox(svg):
    """The first non-empty viewBox = "..." value, or None."""
    at = svg.find("viewBox")
    while at != -1:
        i = _skip_ws(svg, at + len("viewBox"))
        if svg.startswith("=", i):
            i = _skip_ws(svg, i + 1)
            if svg.startswith('"', i):
                q = svg.find('"', i + 1)
                if q > i + 1:
                    return svg[i + 1:q]
        at = svg.find("viewBox", at + 1)
    return None


def _split_runs(s, seps):
    """Split at every run of `seps` characters, keeping empty end pieces."""
    out, cur, i = [], 0, 0
    while i < len(s):
        if s[i] in seps:
            j = i
            while j < len(s) and s[j] in seps:
                j += 1
            out.append(s[cur:i])
            cur = i = j
        else:
            i += 1
    out.append(s[cur:])
    return out


def _number_attr(svg, name):
    """The digits-and-dots that open `<space>name = "...`, or None."""
    at = svg.find(name)
    while at != -1:
        if at > 0 and svg[at - 1].isspace():
            i = _skip_ws(svg, at + len(name))
            if svg.startswith("=", i):
                i = _skip_ws(svg, i + 1)
                if svg.startswith('"', i):
                    j = i + 1
                    while j < len(svg) and (svg[j].isdecimal() or svg[j] == "."):
                        j += 1
                    if j > i + 1:
                        return svg[i + 1:j]
        at = svg.find(name, at + 1)
    return None


def strip_html(v):
    v = v or ""
    return _remove(v, lambda i: _tag_end(v, i + 1), "<").strip()


def fetch(title):
    """(svg bytes, licence dict) for one Commons file."""
    d = api({"action": "query", "titles": "File:" + title,
             "prop": "imageinfo", "iiprop": "url|extmetadata"})
    page = next(iter(d["query"]["pages"].values()))
    if "missing" in page:
        raise RuntimeError("no such file on Commons")
    ii = page["imageinfo"][0]
    meta = ii.get("extmetadata", {})
    time.sleep(PAUSE)
    req = urllib.request.Request(ii["url"], headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=40) as r:
        data = r.read()
    return data, {
        "file": title,
        "source": "https://commons.wikimedia.org/wiki/File:" + title.replace(" ", "_"),
        "license": meta.get("LicenseShortName", {}).get("value", "?"),
        "artist": strip_html(meta.get("Artist", {}).get("value", "")),
    }


def viewport(svg):
    """Source width/height, from the viewBox if it has one."""
    vb = _viewbox(svg)
    if vb is not None:
        p = [float(x) for x in _split_runs(vb.strip(), " ,")]
        if len(p) == 4:
            return p[0], p[1], p[2], p[3]
    w = _number_attr(svg, "width")
    h = _number_attr(svg, "height")
    return 0.0, 0.0, float(w) if w else BOX, float(h) if h else BOX


def convert(svg_bytes, name):
    """Commons SVG -> a white, correctly framed game symbol."""
    s = svg_bytes.decode("utf-8", "replace")
    s = _remove(s, lambda i: _pi_end(s, i), "<?xml")
    k = _fold(s)
    s = _remove(s, lambda i: _tag_end(s, i + 9), "<!doctype", k)
    k = _fold(s)
    s = _remove(s, lambda i: _script_end(s, k, i), "<script", k)
    k = _fold(s)
    s = _remove_ws_led(s, lambda i: _on_attr_end(s, k, i))
    s = _remove(s, lambda i: _comment_end(s, i), "<!--")

    minx, miny, w, h = viewport(s)
    inner = s
    at = s.find("<svg")
    if at != -1:
        gt = s.find(">", at + 4)
        if gt != -1:
            inner = s[gt + 1:]
    end = inner.rfind("</svg>")
    if end != -1 and not inner[end + 6:].strip():
        inner = inner[:end]
    inner = inner.strip()

    # Editor cruft, and the reason it cannot simply be carried across: half of
    # Commons is Inkscape output, which uses inkscape: and sodipodi: prefixes
    # bound by xmlns declarations on the <svg> root -- the very element being
    # replaced here. Carried over, those prefixes are unbound and the file is
    # not well-formed XML at all. star_4 shipped exactly that way.
    #
    # <defs> goes too: it holds gradients and symbols for <use>, neither of
    # which nanosvg implements, so it is weight that can only mislead.
    k = _fold(inner)
    inner = _remove(inner, lambda i: _element_end(inner, k, i, "defs"), "<defs", k)
    k = _fold(inner)
    inner = _remove(inner, lambda i: _empty_defs_end(inner, i), "<defs", k)
    k = _fold(inner)
    inner = _remove(inner, lambda i: _element_end(inner, k, i, "metadata"), "<metadata", k)
    # Prefixed ELEMENTS (<inkscape:foo .../>, <sodipodi:bar>...</sodipodi:bar>).
    inner = _remove(inner, lambda i: _prefixed_empty_end(inner, i), "<")
    inner = _remove(inner, lambda i: _prefixed_element_end(inner, i), "<")
    # Prefixed ATTRIBUTES, and the xmlns: declarations that bound them.
    inner = _remove_ws_led(inner, lambda i: _xmlns_attr_end(inner, i))
    inner = _remove_ws_led(inner, lambda i: _prefixed_attr_end(inner, i))

    # Every colour becomes white. fill="none" is left alone -- it means "do not
    # paint this", which is a shape decision, not a colour.
    inner = _whiten(inner, "fill", "=")
    inner = _whiten(inner, "stroke", "=")
    inner = _whiten(inner, "fill", ":")
    inner = _whiten(inner, "stroke", ":")

    scale = BOX / max(w, h)                       # fit, never stretch
    tx = -(w * scale) / 2.0 - minx * scale
    ty = -(h * scale) / 2.0 - miny * scale
    out = (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="-100 -100 200 200">\n'
            f'  <!-- {name}: from Wikimedia Commons, recoloured white and refitted.\n'
            f'       Regenerate with tools/download_symbols.py; licence and source\n'
            f'       are in data/licenses/symbols.json. Do not hand-edit. -->\n'
           f'  <g fill="#fff" transform="translate({tx:.3f},{ty:.3f}) '
           f'scale({scale:.6f})">\n{inner}\n  </g>\n</svg>\n')

    # Parse what is about to be written. A symbol that is not well-formed XML
    # is not a symbol, and the only reason star_4 shipped broken is that
    # nothing checked -- nanosvg fails quietly and the game draws nothing.
    try:
        ElementTree.fromstring(out)
    except ElementTree.ParseError as e:
        raise RuntimeError(f"converted SVG is not well-formed XML: {e}")
    return out


def refit(path):
    """Reframe a just-written symbol around the ink it actually has.

    Returns a short note for the log, or None if the framing was already
    right. A missing measurement is a warning, not a failure: the file that
    was downloaded is still correct in every other way, and refusing to write
    symbols on a machine without a C++ compiler would be a worse trade than
    one that is framed the old way and reported as such.
    """
    if TOOLS_DIR not in sys.path:
        sys.path.insert(0, TOOLS_DIR)
    import svg_fill
    from normalize_symbols import apply_fit
    try:
        info = svg_fill.measure([path]).get(path, {})
        if "error" in info or "bbox" not in info:
            print(f"        cannot measure coverage: {info.get('error', 'no result')}")
            return None
        before = info["fill"]
        changed, why = apply_fit(path, info["bbox"])
        if not changed:
            return None if why == "already framed" else f"NOT reframed: {why}"
        after = svg_fill.measure([path]).get(path, {}).get("fill", 0.0)
        return f"reframed {before * 100:.0f}% -> {after * 100:.0f}% of canvas"
    except svg_fill.Unavailable as e:
        print(f"        coverage unchecked: {e}")
        return None


def main():
    wanted = sys.argv[1:] or list(PICKS)
    unknown = [w for w in wanted if w not in PICKS]
    if unknown:
        print(f"not in PICKS: {', '.join(unknown)}", file=sys.stderr)
        return 2

    records, problems = {}, []
    for name in wanted:
        title = PICKS[name]
        try:
            raw, lic = fetch(title)
        except Exception as e:
            print(f"  FAIL  {name:15s} {e}")
            problems.append(name)
            time.sleep(PAUSE)
            continue

        obligation = ACCEPTED.get(lic["license"])
        if obligation is None:
            # Not a licence the project has agreed to ship. Refuse the file
            # rather than write it and hope somebody notices the JSON later.
            print(f"  STOP  {name:15s} unknown licence {lic['license']!r} -- not written")
            problems.append(name)
            time.sleep(PAUSE)
            continue

        out = convert(raw, name)
        path = os.path.join(SYMBOLS_DIR, name + ".svg")
        with open(path, "w", encoding="utf-8") as f:
            f.write(out)

        # convert() fits the source's DECLARED canvas, which is not the same
        # thing as the artwork on it. "Saltire cross icon.svg" declares 400x400
        # and draws the saltire across the middle 225 of it, so the symbol
        # inherited the source's empty margin and covered 56% of its own box
        # against 90-100% for its siblings -- it just drew small on every flag.
        # Nothing here could see that, because a declared canvas cannot be
        # asked where the ink is. So the file is rasterised and reframed from
        # what it actually contains.
        fitted = refit(path)
        lic["obligation"] = obligation
        lic["modifications"] = ("Recoloured white and refitted to the -100 -100 200 200 "
                                "symbol viewBox, scaled so the artwork spans it. "
                                "None of that is authorship.")
        records[name + ".svg"] = lic
        print(f"  ok    {name:15s} {len(out):6d} B  {lic['license']}"
              + (f"  ({fitted})" if fitted else ""))
        time.sleep(PAUSE)

    if records:
        existing = {}
        if os.path.exists(LICENSES):
            with open(LICENSES) as f:
                existing = json.load(f)
        existing.setdefault("$comment",
            "Provenance for data/symbols/. Regenerate with tools/download_symbols.py. "
            "Symbols listed under own_work are the project's own and carry no third-party "
            "obligation; see that tool for why they are not taken from Commons.")
        existing["source"] = "Wikimedia Commons, where a file is not own work"
        existing.setdefault("symbols", {}).update(records)
        existing["own_work"] = {
            "$comment": "Project's own SVGs. The reason each is not sourced from Commons "
                        "is recorded in tools/download_symbols.py (OWN_WORK_ON_PURPOSE).",
            "files": {k: v for k, v in sorted(OWN_WORK_ON_PURPOSE.items())},
        }
        with open(LICENSES, "w", encoding="utf-8") as f:
            json.dump(existing, f, indent=2, ensure_ascii=False)
            f.write("\n")
        print(f"\nwrote {len(records)} licence record(s) to {LICENSES}")

    if problems:
        print(f"\n{len(problems)} symbol(s) not written: {', '.join(problems)}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
