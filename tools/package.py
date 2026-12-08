#!/usr/bin/env python3
"""Assemble a clean, shippable copy of the game.

    tools/package.py --binary build/OpenDoctrines --out dist/OpenDoctrines-macos
    tools/package.py --binary build/OpenDoctrines --out dist/x --zip

WHAT "CLEAN" MEANS AND WHY IT IS AN ALLOWLIST

A working copy of data/ accumulates the developer's own saves, the worlds they
imported, the mods they installed and enabled, their config, AI training
exports. None of that belongs in a release: at best it is confusing, at worst
it leaks local paths and play history to everyone who downloads the game.

So what ships is an explicit allowlist. A denylist fails the wrong way -- the
day someone adds data/telemetry/ or data/scratch/, a denylist ships it because
nobody remembered to add it, while an allowlist simply leaves it out. Adding
shipped content should be a deliberate edit to this file.

Anything excluded is reported, not silently dropped, so an accidental omission
is visible in the build log.
"""

import argparse
import os
import platform
import shutil
import subprocess
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import release as rel   # reuse the one allowlist, do not restate it
import odver
from zopfli_zip import available as zopfli_available, zopfli_deflate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def human(n):
    for unit in ("B", "KB", "MB", "GB"):
        if n < 1024 or unit == "GB":
            return f"{n:.0f} {unit}" if unit == "B" else f"{n:.1f} {unit}"
        n /= 1024.0


def strip_symbols(path):
    """Drop the debug symbol table from a copied binary. Returns (before, after).

    A release build carries a symbol table nobody downloading it can use: it is
    a megabyte of function names for a binary that is not code-signed and whose
    crashes are not collected. Stripping is not a compression trick and it is
    not lossy in any sense the player can observe -- the machine code, and so
    the behaviour, is byte for byte what it was. What is lost is the ability to
    symbolicate a crash log after the fact, which is why the developer's own
    build is untouched and only the packaged copy is stripped.

    Silent about anything it cannot do. MSVC keeps symbols in a separate .pdb
    that was never in the zip anyway, so there is nothing to strip on Windows
    and no `strip` to do it with; that is not a packaging failure.
    """
    exe = path
    if os.path.isdir(path):                       # macOS .app bundle
        macos = os.path.join(path, "Contents", "MacOS")
        names = sorted(os.listdir(macos)) if os.path.isdir(macos) else []
        if not names:
            return 0, 0
        exe = os.path.join(macos, names[0])
    if not os.path.isfile(exe):
        return 0, 0
    before = os.path.getsize(exe)
    # -S drops debug symbols, -x the non-global ones. Deliberately NOT a full
    # strip: the dynamic symbol table has to survive or the loader cannot bind.
    cmd = ["strip", "-S", "-x", exe] if platform.system() == "Darwin" else \
          ["strip", "--strip-unneeded", exe]
    try:
        subprocess.run(cmd, check=True, capture_output=True)
    except (OSError, subprocess.CalledProcessError):
        return 0, 0
    return before, os.path.getsize(exe)


def verify_zip(zpath, base):
    """Every member is byte-for-byte the file it came from. '' when all is well.

    Not optional politeness. Substituting the compressor is exactly the kind of
    change that can produce an archive which looks right, reports the right
    sizes, and holds something else -- so the archive is opened again and read
    back against the tree it was made from.
    """
    with zipfile.ZipFile(zpath) as z:
        broken = z.testzip()
        if broken:
            return f"CRC failure in {broken}"
        for info in z.infolist():
            if info.is_dir():
                continue
            src = os.path.join(base, info.filename)
            if not os.path.isfile(src):
                return f"{info.filename} is in the zip but not on disk"
            with open(src, "rb") as f:
                if f.read() != z.read(info.filename):
                    return f"{info.filename} differs from the file it came from"
    return ""


def tree_size(path):
    if os.path.isfile(path):
        return os.path.getsize(path)
    total = 0
    for dirpath, _, files in os.walk(path):
        for f in files:
            fp = os.path.join(dirpath, f)
            if os.path.exists(fp):
                total += os.path.getsize(fp)
    return total


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", required=True,
                    help="the built game (a file, or a .app bundle on macOS)")
    ap.add_argument("--out", required=True, help="output directory")
    ap.add_argument("--zip", action="store_true", help="also produce <out>.zip")
    ap.add_argument("--no-strip", action="store_true",
                    help="keep the packaged binary's debug symbols")
    ap.add_argument("--tor", action="store_true",
                    help="carry the Tor Project's tor in data/tor (tools/fetch_tor.py)")
    ap.add_argument("--add", action="append", default=[], metavar="FILE",
                    help="also put FILE beside the binary (repeatable): the DOS "
                         "build's DPMI host and its notes, for one")
    args = ap.parse_args()

    version = odver.read()
    src_data = os.path.join(ROOT, "data")
    out = os.path.abspath(args.out)

    if not os.path.exists(args.binary):
        print(f"FAILED: no such binary: {args.binary}", file=sys.stderr)
        return 1

    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(out)

    print(f"packaging OpenDoctrines {version}")

    # --- the binary ---
    base = os.path.basename(args.binary.rstrip("/"))
    dst_bin = os.path.join(out, base)
    bundle = os.path.isdir(args.binary)     # macOS .app bundle
    if bundle:
        shutil.copytree(args.binary, dst_bin, symlinks=True)
        # A built bundle's Contents/data is a SYMLINK to the source tree, so
        # that a developer can edit data without relinking (see CMakeLists.txt).
        # symlinks=True above copies it as a symlink, which is right for
        # everything else in the bundle and wrong for this one: the link holds
        # an absolute path into the machine that built it, so a zip built on CI
        # ships an app pointing at a checkout under /Users/runner. Drop the
        # link; the real data is written over the same name below.
        link = os.path.join(dst_bin, "Contents", "data")
        if os.path.islink(link):
            os.unlink(link)
    else:
        shutil.copy2(args.binary, dst_bin)
        os.chmod(dst_bin, 0o755)
    stripped = ""
    if not args.no_strip:
        was, now = strip_symbols(dst_bin)
        if now and now < was:
            stripped = f", stripped {human(was - now)} of symbols"
    print(f"  binary   {base}  ({human(tree_size(dst_bin))}{stripped})")

    # --- how to start it, in the folder they are already looking at ---
    #
    # The installer has always carried README.md; the zip carried nothing at
    # all. That gap has a cost: the most common way a zip-shipped Windows game
    # fails is a player double-clicking the .exe INSIDE the archive, which
    # Explorer happily runs by extracting that one file to a temporary folder
    # and leaving data/ behind. The game then starts, draws a menu, and has no
    # scenarios -- which is indistinguishable from a broken game and is exactly
    # what one review said before going quiet.
    #
    # A file named so it sorts first, saying the one thing that matters.
    readme = os.path.join(out, "READ ME FIRST.txt")
    with open(readme, "w", encoding="utf-8") as f:
        f.write(
            "OpenDoctrines\n"
            "=============\n\n"
            "EXTRACT THIS WHOLE FOLDER FIRST, then run the game from where you\n"
            "extracted it.\n\n"
            "Running the program directly from inside the .zip does not work.\n"
            "Windows copies only that one file to a temporary folder, leaving\n"
            "the data folder behind, and the game starts with no scenarios in\n"
            "it.\n\n"
            "The program and the 'data' folder must stay together. If you move\n"
            "the game, move the whole folder.\n\n"
            "This build is not code-signed, so Windows SmartScreen and macOS\n"
            "Gatekeeper will warn the first time you run it.\n\n"
            "Full documentation, and where to report a problem:\n"
            "  https://github.com/Pr1nted/Open-Doctrines\n"
        )
    print(f"  readme   READ ME FIRST.txt")

    # --- data, allowlisted ---
    # Beside the executable, which is where the game looks for it (Game::init)
    # and the only shape the updater accepts (GameUpdates::runUpdate). In a
    # bundle the executable is in Contents/MacOS/, so its data is Contents/data.
    dst_data = os.path.join(dst_bin, "Contents", "data") if bundle \
               else os.path.join(out, "data")
    os.makedirs(dst_data)
    shipped, missing = [], []
    for name in rel.DATA_ALLOWLIST:
        s = os.path.join(src_data, name)
        if not os.path.exists(s):
            missing.append(name)
            continue
        d = os.path.join(dst_data, name)
        # An entry may name a path inside data/, not just a top-level item --
        # "ai/model.bin" ships one file out of the trainer's workspace. Its
        # parent has to exist first, and copytree/copy2 will not make it.
        os.makedirs(os.path.dirname(d), exist_ok=True)
        if os.path.isdir(s):
            shutil.copytree(s, d, symlinks=False,
                            ignore=shutil.ignore_patterns(".DS_Store", "Icon*"))
        else:
            shutil.copy2(s, d)
        shipped.append((name, tree_size(d)))

    print("  data shipped:")
    for name, size in shipped:
        print(f"    {name:16s} {human(size)}")
    if missing:
        # Loud, because a missing allowlisted item means a broken release, not
        # a smaller one.
        print("  MISSING from data/ (release will be incomplete):")
        for m in missing:
            print(f"    {m}")

    # --- what was deliberately left out ---
    present = set(os.listdir(src_data)) if os.path.isdir(src_data) else set()
    # Compare top-level names against top-level names. An entry like
    # "ai/model.bin" contributes "ai", or data/ai would be reported as excluded
    # -- and flagged as unclassified -- while it was in fact partly shipped.
    allowed_top = {name.split("/", 1)[0] for name in rel.DATA_ALLOWLIST}
    excluded = sorted(present - allowed_top)
    if excluded:
        print("  excluded (user data / local state):")
        for e in excluded:
            tag = "" if e in rel.KNOWN_USER_DATA else "   <- not in the known list, check it"
            print(f"    {e}{tag}")

    # AN UNCLASSIFIED ENTRY STOPS THE PACKAGE. This used to be the tag above and
    # nothing else, and 1.2.2a shipped without district_laws.json, parties.json
    # and comms/ -- each one printed "check it" into a release log that nobody
    # stops to read. Every entry in data/ is either shipped (DATA_ALLOWLIST) or
    # deliberately not (KNOWN_USER_DATA) in tools/release.py; decide there.
    unclassified = [e for e in excluded if e not in rel.KNOWN_USER_DATA]
    if unclassified:
        print("\nFAILED: data/ has entries that are neither shipped nor known to be local:",
              file=sys.stderr)
        for e in unclassified:
            print(f"    {e}", file=sys.stderr)
        print("  Add each to DATA_ALLOWLIST (ships) or KNOWN_USER_DATA (does not) "
              "in tools/release.py.", file=sys.stderr)
        return 1

    # --- Tor, for onion hosting and "hide my IP" ---
    # Fetched from the Tor Project and checked against a pinned sha256, never
    # copied from this machine's data/ (where a developer's tor/ may be
    # anything). Optional: without it the game uses an installed tor.
    if args.tor:
        import fetch_tor
        # The binary's own architecture, not the build machine's: see
        # fetch_tor.target_platform. A 32-bit or cross-compiled release must
        # carry the tor that runs where it runs.
        plat = fetch_tor.target_platform(args.binary)
        if fetch_tor.pinned(plat):
            fetch_tor.fetch(dst_data, plat)
            print(f"  tor      data/tor  ({human(tree_size(os.path.join(dst_data, 'tor')))})")
        else:
            print(f"  tor      none: the Tor Project publishes no bundle for {plat}; "
                  "players there use an installed tor")

    # A release that still contains a save or a mod is a bug in this script, so
    # it is checked rather than assumed.
    leaked = []
    # A menu theme's screens/mods.json is the Mods SCREEN's layout, not the
    # player's list of installed mods, so .odmenu folders are not user data.
    for dirpath, dirnames, files in os.walk(out):
        dirnames[:] = [d for d in dirnames if not d.endswith(".odmenu")]
        for f in files:
            if f.endswith((".odsv", ".odmod", ".kv")) or f == "mods.json" or f == "config.json":
                leaked.append(os.path.relpath(os.path.join(dirpath, f), out))
    if leaked:
        print("\nFAILED: user data reached the package:", file=sys.stderr)
        for l in leaked:
            print(f"    {l}", file=sys.stderr)
        return 1

    # Where the game will write the player's own files. Created empty so a
    # fresh install has somewhere to put them without needing to mkdir at
    # runtime as a first action.
    for d in ("saves", "custom_maps", "mods", "exports"):
        os.makedirs(os.path.join(dst_data, d), exist_ok=True)

    # --- would the game find any of this? ---
    # Mirrors Game::init(): data/ beside the executable, else one level up, and
    # whichever has fonts/ in it wins. Asserted here rather than discovered by a
    # player, because a package whose data is in the wrong place still STARTS --
    # with the stock font, no audio and no maps, and no error saying so. That is
    # what shipped for as long as the packaged layout and the resolution rule
    # disagreed, and a check that runs on every package is what stops it
    # happening again quietly.
    exe_dir = os.path.join(dst_bin, "Contents", "MacOS") if bundle else out
    found = None
    for where in ("data", os.path.join("..", "data")):
        cand = os.path.normpath(os.path.join(exe_dir, where))
        if os.path.isdir(os.path.join(cand, "fonts")):
            found = cand
            break
    if found != os.path.normpath(dst_data):
        print("\nFAILED: the game would not find this package's data", file=sys.stderr)
        print(f"    packaged into:  {os.path.normpath(dst_data)}", file=sys.stderr)
        print(f"    game would use: {found}", file=sys.stderr)
        return 1

    with open(os.path.join(out, "VERSION"), "w") as f:
        f.write(str(version) + "\n")

    for extra in args.add:
        if not os.path.isfile(extra):
            print(f"FAILED: --add {extra}: no such file", file=sys.stderr)
            return 1
        shutil.copy2(extra, os.path.join(out, os.path.basename(extra)))
        print(f"  added    {os.path.basename(extra)}")

    total = tree_size(out)
    print(f"\n  {out}  ({human(total)})")

    if args.zip:
        zpath = out + ".zip"
        if not zopfli_available():
            print("  note: zopfli is not installed, the zip will be ~1 MB larger.\n"
                  "        python3 -m pip install zopfli", file=sys.stderr)
        with zopfli_deflate():
            with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
                for dirpath, _, files in os.walk(out):
                    for f in files:
                        fp = os.path.join(dirpath, f)
                        z.write(fp, os.path.relpath(fp, os.path.dirname(out)))
        bad = verify_zip(zpath, os.path.dirname(out))
        if bad:
            print(f"FAILED: {zpath} does not match what went into it: {bad}", file=sys.stderr)
            return 1
        print(f"  {zpath}  ({human(os.path.getsize(zpath))}, contents verified)")

    return 0


if __name__ == "__main__":
    sys.exit(main())
