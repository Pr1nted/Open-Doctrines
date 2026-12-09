#!/usr/bin/env python3
"""Cut a font down to the characters the game actually draws.

WHY: data/fonts/unifont.ttf is 11 MB because Unifont covers essentially the
whole Basic Multilingual Plane -- every CJK ideograph, every script the game has
no text in. Game::init() then rasterises about six hundred codepoints out of it
(Latin, Latin Extended-A, Cyrillic and a dozen punctuation marks) into one
atlas, and every glyph outside that list is unreachable at runtime whatever the
file contains. On desktop that waste is disk. On the web it is 11 MB of a
download the player waits on before the menu draws, for glyphs no draw call can
ever ask for.

So the web build subsets it. The ranges below are deliberately WIDER than the
list in Game.cpp -- whole Unicode blocks rather than the exact codepoints -- so
that adding a character to that list does not silently produce a box on the web
and nowhere else. The whole set is still about a thousand glyphs.

Used from CMakeLists.txt at configure time, against the STAGED web copy only;
data/fonts/unifont.ttf itself is never modified and desktop builds keep the full
file. Needs fontTools (pip install fonttools). If it is missing this exits
non-zero without writing anything and the build falls back to the full font, so
a machine without it produces a fat page rather than a broken one.

    python3 tools/subset_font.py in.ttf out.ttf
"""

import sys

# Whole blocks, matching the SCRIPTS the interface uses rather than the exact
# characters. See the module docstring for why this is wider than Game.cpp's
# list. Keep in step with that list only in the sense that every codepoint it
# names must fall inside one of these.
BLOCKS = [
    # Latin-1 unbroken, controls included. Nothing draws U+007F-U+009F, but
    # Game.cpp asks LoadFontEx for 32..255 as one range and the cheapest way to
    # guarantee this file is a strict superset of what it asks for is not to
    # carve a hole in the middle of it. Thirty-three glyphs.
    (0x0020, 0x00FF),   # Basic Latin + Latin-1 Supplement
    (0x0100, 0x017F),   # Latin Extended-A
    (0x0180, 0x024F),   # Latin Extended-B
    (0x0370, 0x03FF),   # Greek and Coptic
    (0x0400, 0x04FF),   # Cyrillic
    (0x0500, 0x052F),   # Cyrillic Supplement
    (0x2000, 0x206F),   # General Punctuation (the dashes and quotes)
    (0x20A0, 0x20BF),   # Currency Symbols
    (0x2190, 0x21FF),   # Arrows
    (0x2500, 0x257F),   # Box Drawing
    (0x25A0, 0x25FF),   # Geometric Shapes
]

# ── AND EVERY LANGUAGE'S OWN NAME ──
#
# The picker writes each language in its own script, and the blocks above hold
# none of 日本語, 中文, 한국어, العربية, हिन्दी, ქართული or Հայերեն -- so on the
# web those rows were BLANK until the language was chosen, which is the one
# moment the name is needed. (Vietnamese and Azerbaijani lost single letters
# the same way: ế and ə are outside Latin Extended-A.)
#
# The full font arrives on demand and fixes it afterwards; what it cannot fix
# is choosing. These are a few dozen glyphs, taken from the table itself so a
# language added later brings its own, and they cost about 3 KB.
LOCALE_SOURCE = "src/i18n/Locale.cpp"


def endonym_codepoints(root):
    """Every codepoint in the endonyms in src/i18n/Locale.cpp."""
    import os
    path = os.path.join(root, LOCALE_SOURCE)
    try:
        text = open(path, encoding="utf-8").read()
    except OSError:
        # Subsetting a font outside the tree: the blocks above still apply and
        # the on-demand full font still covers the rest.
        print("subset_font: no %s, so language names are not added" % LOCALE_SOURCE,
              file=sys.stderr)
        return []
    out = set()
    for name in _endonyms(text):
        for ch in name:
            out.add(ord(ch))
    return sorted(out)


def _endonyms(text):
    """The second string of every '{ "xx", "..."' row, in order."""
    def ws(i):
        while i < len(text) and text[i].isspace():
            i += 1
        return i
    i = text.find("{")
    while i != -1:
        j = ws(i + 1)
        code = text[j + 1:j + 3]
        if (text.startswith('"', j) and len(code) == 2
                and all("a" <= c <= "z" for c in code)
                and text.startswith('"', j + 3)):
            j = ws(j + 4)
            if text.startswith(",", j):
                j = ws(j + 1)
                if text.startswith('"', j):
                    end = text.find('"', j + 1)
                    if end != -1:
                        yield text[j + 1:end]
                        i = text.find("{", end + 1)
                        continue
        i = text.find("{", i + 1)


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    src, dst = argv[1], argv[2]

    try:
        from fontTools import subset
    except ImportError:
        print("subset_font: fontTools is not installed "
              "(pip install fonttools)", file=sys.stderr)
        return 1

    unicodes = []
    for lo, hi in BLOCKS:
        unicodes.extend(range(lo, hi + 1))

    import os
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    names = endonym_codepoints(root)
    unicodes.extend(names)
    print("subset_font: %d block codepoints + %d from language names"
          % (len(unicodes) - len(names), len(names)))

    options = subset.Options()
    # The game rasterises glyphs itself and never asks the font for shaping,
    # kerning or layout, so everything that supports those is dead weight here.
    options.layout_features = []
    options.name_IDs = []
    options.notdef_outline = True     # the box IS the fallback; keep it drawable
    options.recalc_bounds = True
    options.drop_tables += ["DSIG"]

    font = subset.load_font(src, options)
    subsetter = subset.Subsetter(options=options)
    subsetter.populate(unicodes=unicodes)
    subsetter.subset(font)
    subset.save_font(font, dst, options)
    font.close()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
