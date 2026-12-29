#!/usr/bin/env python3
"""Release util. Two pipelines, one command.

    tools/release.py game [--new-update] [--switch-state a|b|r|snapshot]
                          [--notes FILE] [--dry-run] [--no-push]

    tools/release.py sdk  [--major] [--notes FILE] [--dry-run] [--no-push]

WHY TWO PIPELINES

The game and the SDK live in one repository but do not ship together. A player
on an old build still needs the SDK docs for the ABI that build implements, and
a modder should not be told to update the game because the SDK moved. So they
version, tag and release independently:

    game tags   v1.0.3a          -> GitHub release + itch.io
    sdk tags    gearbox-v1.1     -> GitHub release only

WHAT THIS DOES NOT DO

It does not build for Windows or Linux, and it does not run the confirmation
gate. Those live in .github/workflows/, because they need machines this script
is not running on. What this does is get the repository into the exact state
that triggers them: version bumped, notes written, committed, tagged, pushed.

SECRETS

Nothing here reads, writes or logs a credential. The itch.io push happens in CI
from an encrypted secret. If that secret is absent the workflow warns and
carries on -- a missing itch key is not a reason to fail a release.
"""

import argparse
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import odver  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The commit identity every release is authored as, per project convention.
#
# NOT EMPTY. This was `AUTHOR_EMAIL = ""`, commented "deliberately empty",
# which contradicted the line above it: the convention is the noreply address,
# and every ordinary commit in this repository uses it. An author with no email
# is one GitHub cannot attribute, so the release commits -- the most looked-at
# commits here -- were the only ones showing as an unlinked name. Four of them
# already do: 1.1.1a, 1.2.1a, 1.2.2a and gearbox-v1.3, plus gearbox-v1.4, which
# is what turned this up. They stay that way; rewriting a pushed main to fix a
# cosmetic field would leave more residue than it cleared, and the superseded
# commits would remain fetchable anyway. Release 1.3.0b has it right, so this
# restores what that did rather than inventing a new identity.
AUTHOR_NAME = "Pr1nted"
AUTHOR_EMAIL = "111568178+Pr1nted@users.noreply.github.com"

# What a shipped copy of data/ is allowed to contain.
#
# An ALLOWLIST, not a denylist: the failure mode of a denylist is that a new
# kind of user file -- a new export folder, a new cache -- ships to players
# because nobody remembered to exclude it. Here anything unlisted is simply
# absent, and adding shipped content is a deliberate edit.
#
# The cost of that shape is the opposite mistake, and this list has made it:
# content that is missing is also simply absent, and the game does not complain.
#
# Most map content genuinely does live INSIDE the .odmap archives under STDmaps/
# -- starting_policies.json, country_compass.json and the rest are read from
# m_odmJsonData, not from here. A top-level "policies.json" was once listed for
# that reason, matched no file, and was removed.
#
# It is back, and this time it matches one. The doctrine CATALOGUE is a rule
# set rather than map content: every shipped map carries a byte-identical copy,
# and maps that carry none at all -- every procedurally generated map, which is
# every map the AI trains on -- had no doctrines whatsoever until
# data/policies.json existed as the fallback. Removing it again would silently
# switch the whole doctrine system off for generated worlds.
DATA_ALLOWLIST = [
    "STDmaps",        # the shipped maps
    "menus",          # built-in menu themes; Classic is the root every theme builds on
    "audio",          # music and sfx. Its absence did not fail anything: the
                      # game starts, reports "Audio ready (0 sounds, 0 tracks)"
                      # and plays in silence, so every release before this line
                      # existed shipped a silent game.
    "flags",
    "fonts",
    "icons",
    "symbols",
    "licenses",
    "certs",          # Mozilla's root certificates (MPL-2.0, see NOTICE.md).
                      # Only the PS Vita reads them -- it has no store a program
                      # can open -- but its .vpk is built from this staging, so
                      # leaving them out leaves the console unable to verify
                      # any TLS server. Desktop builds use the system's store.
    "ai/model.bin",   # the trained model is game content. NAMED FILE, not the
                      # directory: data/ai/ is also the trainer's workspace, and
                      # listing "ai" made this one entry a denylist-shaped hole
                      # in an otherwise allowlisted list -- whatever training
                      # left lying about shipped with it. A staged install grew
                      # to 125 MB against the 12 MB the game reads: four
                      # per-worker model.wN.bin, model.bin.prev, two hand-made
                      # checkpoints and a folder of superseded workers. The game
                      # loads model.bin and nothing else, so name it.
    "lang",           # the interface in every language but English.
                      # od::i18n::setLanguage() opens data/lang/<code>.json and
                      # returns false when it is missing, so a release without
                      # this had a language picker in which every entry failed
                      # and the game stayed English for everyone.
    "dialog",         # the .oddlg scripts the tutorial and the character
                      # exchanges are written in, one directory per language.
                      # Absent, Game_TutorialWalk finds no route it can open
                      # and the tutorial does nothing at all.
    "tips.json",
    "splashes.json",  # the line beside the title on the menu, and its seasonal
                      # ones. Absent, odsplash::pick() draws from an empty list
                      # and returns nothing, so the menu is silently plain --
                      # the feature does not fail, it just is not there. This
                      # list is exactly the gate for that, and it caught this
                      # on a FreeBSD job before any tag did.
    "credits.txt",
    "district_laws.json",  # the regional laws a district can run. Absent, the
                      # Districts tab lists none and says nothing: 1.2.2a
                      # shipped exactly that, because this line did not exist.
    "parties.json",   # the political parties. Missing from 1.2.2a too.
    "comms",          # the dialogue cast (cast.json) and its portraits.
                      # Missing from 1.2.2a, like the two above -- all three
                      # were only ever reported as a warning, which a release
                      # log does not stop for. package.py now refuses instead.
    "menu_bg.png",    # the menu's land silhouette (tools/make_menu_bg.py).
                      # Absent, the menu still draws -- by decoding the full
                      # 8192x4096 map out of STDmaps/map.odmap, which is the
                      # 187 MB of freed-but-counted memory this file exists
                      # to avoid.
    "policies.json",  # the doctrine catalogue. Shipped maps carry their own
                      # copy inside the .odmap; this is the fallback every
                      # other map uses, including generated ones, which is
                      # every map the AI trains on.
    "events",         # random events (experimental, off by default): the game
                      # reads data/events/<set>.json at turn time. Ships so a
                      # world that enables the feature finds a set. The CMake
                      # list, this list and OdState's kShipped must agree --
                      # check_shipped_data.py fails when they do not.
    "docs",           # the Pledges & Information screen (src/Game_Docs.cpp)
                      # reads byte-for-byte copies of the repository's
                      # documents from here; absent, every page is empty.
]

# Present in a working copy, never in a release. Listed only so the packaging
# step can say what it left out, which is how you notice a mistake.
KNOWN_USER_DATA = [
    "account.json",   # a signed session token for the multiplayer account
                      # service. Excluded because it is a credential, and named
                      # here so the packaging step stops flagging it as
                      # unclassified -- a warning that fires on every release is
                      # a warning nobody reads when it matters.
    "config.json",    # the developer's own settings
    "saves",          # the developer's own saves
    "custom_maps",    # worlds made or imported locally
    "exports",
    "projects",
    "timelapses",
    "mods",           # locally installed mods, and their storage
    "mods.json",      # which mods were enabled, and their grants
    "tools",          # cloudflared, which the game downloads for itself when a
                      # host asks for a tunnel (src/net/TunnelInstall.cpp). It
                      # is fetched per-platform and verified on arrival, so
                      # shipping one machine's copy would add ~37 MB to every
                      # download and be the wrong binary for most of them.
    "llm",            # the local advisor runtime (ollama and a model), which
                      # the game downloads for itself -- hundreds of MB and
                      # per-platform, like tools/ below.
    "tor",            # a developer's copy of the Tor bundle. Releases get theirs
                      # from tools/fetch_tor.py (package.py --tor), pinned by
                      # checksum, never from whatever is in this directory.
    "tor-client",     # the game's own Tor's cache (src/net/TorClient.cpp)
    "onion-service",  # an onion host's keys -- the address itself. Never ship.
    ".DS_Store",      # macOS leaves these everywhere
    "Icon\r",         # macOS custom-folder-icon marker; the name really does
    "Icon",           # end in a carriage return, so both spellings are listed
]


# ------------------------------------------------------------------ shell ---

def run(cmd, check=True, capture=False, cwd=ROOT):
    if capture:
        r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
        if check and r.returncode != 0:
            fail(f"{' '.join(cmd)}\n{r.stdout}{r.stderr}")
        return r.stdout.strip()
    r = subprocess.run(cmd, cwd=cwd)
    if check and r.returncode != 0:
        fail(f"command failed: {' '.join(cmd)}")
    return r.returncode


def say(msg):  print(f"  {msg}")
def step(msg): print(f"\n=== {msg} ===")
def warn(msg): print(f"  WARNING: {msg}")


def fail(msg):
    print(f"\nFAILED: {msg}", file=sys.stderr)
    sys.exit(1)


# ------------------------------------------------------------ shared bits ---

def require_clean_tree(dry_run):
    dirty = run(["git", "status", "--porcelain"], capture=True)
    if not dirty:
        return
    if dry_run:
        warn("working tree is dirty; a real run would refuse")
        return
    fail("working tree is not clean. Commit or stash first -- a release should\n"
         "        be reproducible from the tag, and it cannot be if it was cut\n"
         "        from uncommitted work.\n\n" + dirty)


def read_notes(path, version, kind):
    """Patch notes. Required for a real release: a version with no notes is one
    nobody can tell apart from the last one."""
    if path == "-":
        print(f"Enter patch notes for {kind} {version}. End with Ctrl-D.")
        return sys.stdin.read().strip()
    if path:
        if not os.path.exists(path):
            fail(f"no such notes file: {path}")
        with open(path) as f:
            return f.read().strip()
    return ""


def write_changelog(kind, version, notes):
    """Prepends to CHANGELOG.md. Newest first, so the top of the file is
    always the current release."""
    path = os.path.join(ROOT, "CHANGELOG.md")
    header = f"## {kind} {version}\n\n{notes}\n"
    existing = ""
    if os.path.exists(path):
        with open(path) as f:
            existing = f.read()
        if existing.startswith("# Changelog\n"):
            existing = existing[len("# Changelog\n"):].lstrip("\n")
    with open(path, "w") as f:
        f.write("# Changelog\n\n" + header + "\n" + existing)
    say(f"changelog updated: {path}")


def commit_and_tag(paths, message, tag, dry_run, no_push):
    if dry_run:
        say(f"[dry-run] would commit {paths} as {AUTHOR_NAME}")
        say(f"[dry-run] would tag {tag}")
        say("[dry-run] would push" if not no_push else "[dry-run] push disabled")
        return

    run(["git", "add"] + paths)
    # The angle brackets are not optional: git will not take --author="Pr1nted"
    # without them, whatever is inside.
    run(["git", "commit",
         "--author", f"{AUTHOR_NAME} <{AUTHOR_EMAIL}>",
         "-m", message])
    run(["git", "tag", "-a", tag, "-m", message])
    say(f"committed and tagged {tag}")

    if no_push:
        warn("--no-push: nothing was pushed, so no workflow will run")
        return
    run(["git", "push"])
    run(["git", "push", "origin", tag])
    say(f"pushed {tag}; the release workflow takes over from here")


# ------------------------------------------------------------------- game ---

def cmd_game(args):
    step("game release")
    current = odver.read()
    # BUMP ONLY IF WHAT THE TREE SAYS IS ALREADY OUT -- the same rule, and the
    # same reason, as cmd_sdk below.
    #
    # VERSION is bumped and committed by this tool, so after a release that had
    # to be withdrawn the tree says 1.3.1b with no v1.3.1b tag. Bumping from
    # there releases 1.3.2b, and 1.3.1b never exists: the notes, the launch
    # copy, CHANGELOG.md and AIVersion.h's RULES history all name a version
    # nobody can download. That is how a retagging turns into a hole in the
    # numbering, and it is the whole reason this is automated rather than done
    # by hand. 1.3.1b was tagged, found to fail on OpenBSD and linux-x64,
    # untagged, and would have come back as 1.3.2b without this.
    #
    # --new-update and --switch-state are explicit requests to move, so they
    # still move.
    if args.new_update or args.switch_state or game_tag_exists(current):
        nxt = current.bump(new_update=args.new_update, state=args.switch_state)
        say(f"version {current} -> {nxt}")
    else:
        nxt = current
        say(f"{current} is in the tree and has no tag: releasing it as it "
            f"stands rather than bumping past it")
    if args.switch_state:
        say(f"state {odver.STATE_NAMES[current.state]} -> "
            f"{odver.STATE_NAMES[nxt.state]}")

    require_clean_tree(args.dry_run)

    notes = read_notes(args.notes, nxt, "game")
    if not notes and not args.dry_run:
        fail("patch notes are required for a game release (--notes FILE, or "
             "--notes - to type them)")

    # The build gate. A release that does not compile is not a release, and
    # finding that out in CI after the tag is pushed is too late.
    step("build")
    if args.skip_build:
        warn("--skip-build: the build gate was skipped")
    else:
        run(["cmake", "-S", ".", "-B", "build"], capture=True)
        rc = run(["cmake", "--build", "build", "--target", "OpenDoctrines",
                  "-j", str(os.cpu_count() or 4)], check=False)
        if rc != 0:
            fail("the game does not build. Nothing was bumped, committed or "
                 "tagged.")
        say("game builds")

    step("tests")
    if args.skip_tests:
        warn("--skip-tests: the test gate was skipped")
    else:
        rc = run([os.path.join(ROOT, "tests", "run_all.sh")], check=False)
        if rc != 0:
            fail("tests failed. Nothing was bumped, committed or tagged.")
        say("tests pass")

    step("bump")
    if args.dry_run:
        say(f"[dry-run] would write VERSION = {nxt}")
        say("[dry-run] would regenerate templeos/Sync.HH")
    else:
        odver.write(nxt)
        write_changelog("game", nxt, notes)
        say(f"VERSION = {nxt}")
        # AND EVERYTHING GENERATED FROM VERSION. templeos/Sync.HH carries
        # SY_VERSION, and tests/templeos_sync_test.sh compares it with the
        # C++ -- so bumping VERSION without regenerating it makes the release
        # commit the one commit that cannot pass its own test suite. 1.3.1b
        # was tagged that way and linux-x64 went red on "templeos in sync with
        # C++" minutes later, with nothing wrong except the order of two steps
        # in here.
        run(["python3", os.path.join(ROOT, "tools", "templeos_sync.py")], capture=True)
        say("regenerated templeos/Sync.HH")

    step("commit")
    commit_and_tag(["VERSION", "CHANGELOG.md", "templeos/Sync.HH"],
                   f"Release {nxt}\n\n{notes}", f"v{nxt}",
                   args.dry_run, args.no_push)

    step("next")
    say("The GitHub Actions release workflow now:")
    say("  1. builds macOS, Windows and Linux")
    say("  2. uploads artifacts and WAITS for you to play each one")
    say("  3. publishes only after you approve, then pushes to itch.io")
    say("  4. uploads Windows and Linux to Steam, if Steam is configured --")
    say("     to the app, not to a branch. Promoting it is still a button")
    say("     you press. See docs/steam/README.md.")
    say("")
    say("AFTER the artifacts are published, and not before, because it pins")
    say("their SHA-256 and the download 404s until then:")
    say(f"  python3 tools/update_flatpak_release.py --set {nxt}")
    say("That is why the suite's 'flatpak release pins' check warns rather")
    say("than fails -- it cannot be satisfied at this point in a release.")
    if not os.environ.get("BUTLER_API_KEY"):
        warn("BUTLER_API_KEY is not set locally. That is fine -- the itch.io "
             "push uses the repository secret, and is skipped with a warning "
             "if that is absent too. The same is true of the Steam step.")


# -------------------------------------------------------------------- sdk ---

def sdk_version():
    """Gearbox MAJOR.MINOR, read from the ABI rather than a second file."""
    import json
    with open(os.path.join(ROOT, "sdk", "abi.json")) as f:
        abi = json.load(f)
    c = abi["constants"]
    return int(c["GEARBOX_MAJOR"]), int(c["GEARBOX_MINOR"])


def constant_values(src, name):
    """[(start, end)] of the digits in every `name = 123` in src."""
    spans = []
    i = src.find(name)
    while i >= 0:
        j = i + len(name)
        while j < len(src) and src[j].isspace():
            j += 1
        nxt = i + 1
        if src[j:j + 1] == "=":
            j += 1
            while j < len(src) and src[j].isspace():
                j += 1
            k = j
            while k < len(src) and src[k].isdecimal():
                k += 1
            if k > j:
                spans.append((j, k))
                nxt = k
        i = src.find(name, nxt)
    return spans


def set_constant(src, name, value):
    """src with every `name = 123` set to value."""
    for a, b in reversed(constant_values(src, name)):
        src = src[:a] + str(value) + src[b:]
    return src


def set_sdk_version(major, minor, dry_run):
    """The Gearbox version appears in three places that must agree: abi.json's
    constants, the ABI's own "gearbox" field, and the host's compatibility
    check in ModPackage.cpp. ModAbiTest pins the first two together; the third
    is what decides whether a mod loads, so it is updated here too."""
    import json
    changed = []

    ap = os.path.join(ROOT, "sdk", "abi.json")
    with open(ap) as f:
        abi = json.load(f)
    abi["constants"]["GEARBOX_MAJOR"] = major
    abi["constants"]["GEARBOX_MINOR"] = minor
    abi["gearbox"] = f"{major}.{minor}"
    if not dry_run:
        with open(ap, "w") as f:
            json.dump(abi, f, indent=2)
            f.write("\n")
    changed.append("sdk/abi.json")

    # BOTH candidates, and a hard failure if neither matched. This used to name
    # ModPackage.cpp alone; the constants moved to the header for Gearbox 1.1
    # and the substitution silently stopped matching anything. It happened to be
    # harmless that once because the value was already right, but a bump that
    # quietly updates abi.json and not the host is precisely the drift this
    # function exists to prevent -- and it would have looked like a clean
    # release.
    hit = False
    for rel in ("src/mods/ModPackage.h", "src/mods/ModPackage.cpp"):
        mp = os.path.join(ROOT, rel)
        if not os.path.exists(mp):
            continue
        with open(mp) as f:
            src = f.read()
        if not constant_values(src, "kHostGearboxMinor"):
            continue
        hit = True
        src2 = set_constant(src, "kHostGearboxMajor", major)
        src2 = set_constant(src2, "kHostGearboxMinor", minor)
        if src2 != src:
            if not dry_run:
                with open(mp, "w") as f:
                    f.write(src2)
            changed.append(rel)

    if not hit:
        fail("could not find kHostGearboxMinor in src/mods/ModPackage.{h,cpp}. "
             "The host's compatibility constants moved; point set_sdk_version "
             "at their new home before releasing, or the SDK ships a version "
             "the game does not implement.")

    return changed


def sdk_tag_exists(major, minor):
    """Whether gearbox-vMAJOR.MINOR has already been tagged."""
    out = run(["git", "tag", "--list", f"gearbox-v{major}.{minor}"], capture=True)
    return bool(out.strip())


def game_tag_exists(version):
    """Whether vVERSION has already been tagged."""
    out = run(["git", "tag", "--list", f"v{version}"], capture=True)
    return bool(out.strip())


def cmd_sdk(args):
    step("sdk release")
    major, minor = sdk_version()

    # ── RELEASE THE VERSION IN THE TREE IF IT WAS NEVER RELEASED ──
    #
    # This used to bump unconditionally, on the assumption that the version in
    # abi.json is the one already published. That assumption breaks the moment
    # a bump lands without a tag -- which is where this repository sat: the
    # tree said Gearbox 1.3, 41 imports had been added since 1.2, every example
    # manifest and the whole of docs/gearbox-custom-policy.md said 1.3, and the
    # last tag was gearbox-v1.2. Bumping would have published that exact ABI as
    # 1.4, left no gearbox-v1.3 in existence, and made every "gearbox": "1.3"
    # in the tree one behind the host for no reason a modder could see.
    #
    # So: bump only if the current version is already out. --major still bumps,
    # because that is an explicit request to break compatibility.
    if args.major:
        nmajor, nminor = major + 1, 0
    elif not sdk_tag_exists(major, minor):
        nmajor, nminor = major, minor
        say(f"Gearbox {major}.{minor} is in the tree and has no tag: "
            f"releasing it as it stands rather than bumping past it")
    else:
        nmajor, nminor = major, minor + 1
    say(f"Gearbox {major}.{minor} -> {nmajor}.{nminor}")
    if args.major:
        say("major bump: every existing mod targeting the old major will be "
            "refused at load, by design")

    require_clean_tree(args.dry_run)

    notes = read_notes(args.notes, f"{nmajor}.{nminor}", "sdk")
    if not notes and not args.dry_run:
        fail("patch notes are required for an SDK release (--notes FILE, or "
             "--notes - to type them)")

    # Every SDK, every test, before anything is bumped. This is the whole point
    # of a separate pipeline: the SDK ships when the SDKs are green, not when
    # the game happens to be.
    step("sdk tests")
    if args.skip_tests:
        warn("--skip-tests: the test gate was skipped")
    else:
        rc = run([os.path.join(ROOT, "tests", "run_all.sh")], check=False)
        if rc != 0:
            fail("SDK tests failed. Nothing was bumped, committed or tagged.")
        say("all SDKs pass")

    step("bump")
    changed = set_sdk_version(nmajor, nminor, args.dry_run)
    for c in changed:
        say(("[dry-run] would update " if args.dry_run else "updated ") + c)

    if not args.dry_run:
        # Regenerate so the bindings and docs carry the new version.
        run(["python3", os.path.join(ROOT, "tools", "gen_bindings.py")], capture=True)
        run(["python3", os.path.join(ROOT, "tools", "gen_abi_docs.py")], capture=True)
        # AND THE WIKI. It is generated from abi.json like the other two, it
        # carries the version on two pages, and publish-wiki.yml gates on it
        # being current -- so leaving it out did not go unnoticed, it turned
        # the very next push to main red. Gearbox 1.1 shipped and the wiki
        # publish failed on Home.md and API-Reference.md still saying 1.0.
        run(["python3", os.path.join(ROOT, "tools", "gen_wiki.py")], capture=True)
        say("regenerated bindings, ABI docs and wiki")
        write_changelog("sdk", f"{nmajor}.{nminor}", notes)
        changed += ["CHANGELOG.md", "docs/gearbox-abi.md", "sdk/", "wiki/"]

    step("commit")
    commit_and_tag(list(dict.fromkeys(changed)),
                   f"Gearbox SDK {nmajor}.{nminor}\n\n{notes}",
                   f"gearbox-v{nmajor}.{nminor}",
                   args.dry_run, args.no_push)

    step("next")
    say("The SDK workflow publishes a GitHub release with the SDK sources,")
    say("the generated bindings and the ABI reference. GitHub only -- the SDK")
    say("is not an itch.io artifact.")


# ------------------------------------------------------------------- main ---

def main():
    ap = argparse.ArgumentParser(
        description="Release the game or the SDK.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__)
    sub = ap.add_subparsers(dest="which", required=True)

    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--notes", metavar="FILE",
                        help="patch notes file, or - to type them")
    common.add_argument("--dry-run", action="store_true",
                        help="say what would happen and change nothing")
    common.add_argument("--no-push", action="store_true",
                        help="commit and tag locally, do not push")
    common.add_argument("--skip-tests", action="store_true",
                        help="skip the test gate (do not use for a real release)")

    g = sub.add_parser("game", parents=[common], help="release the game")
    g.add_argument("--new-update", action="store_true",
                   help="bump MINOR (1.0.2a -> 1.1.2a) instead of PATCH")
    g.add_argument("-switch-state", "--switch-state", dest="switch_state",
                   choices=sorted(odver.STATES.keys()),
                   help="change the state letter: alpha/a, beta/b, release/r, snapshot/s")
    g.add_argument("--skip-build", action="store_true",
                   help="skip the build gate (do not use for a real release)")
    g.set_defaults(fn=cmd_game)

    s = sub.add_parser("sdk", parents=[common], help="release the Gearbox SDK")
    s.add_argument("-major", "--major", dest="major", action="store_true",
                   help="bump Gearbox MAJOR and reset MINOR to 0")
    s.set_defaults(fn=cmd_sdk)

    args = ap.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
