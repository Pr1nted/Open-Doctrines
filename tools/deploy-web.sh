#!/usr/bin/env bash
# Build the web version and put it on Cloudflare Pages.
#
#   tools/deploy-web.sh [project-name] [branch]
#
# Authentication is wrangler's own: it opens a browser the first time and keeps
# the token itself. Nothing here reads, prints or stores a credential -- which
# is also why this is a script you run rather than something CI does until you
# have decided to give CI a token.
#
# WHY PAGES. The account service is already a Worker on the same account, so
# the Activity's one URL mapping and its API end up on infrastructure you
# already administer. Any static host with HTTPS would do.

set -euo pipefail
cd "$(dirname "$0")/.."

project="${1:-opendoctrines}"

# ── NAME THE BRANCH, BECAUSE WRANGLER GUESSES IT FROM GIT ──
#
# Left to itself, `wrangler pages deploy` reads the current git branch and
# deploys a PREVIEW for anything that is not the project's production branch.
# Run from a detached worktree -- which is the right way to build a release,
# since it cannot pick up whatever is half-finished in the working tree -- the
# branch reads as "HEAD", and the deploy lands at head.opendoctrines.pages.dev
# while production sits untouched. It reports complete success either way.
#
# That is exactly what happened on the first deploy of the press kit: every
# file uploaded, every check failed, and the site was fine -- because the
# checks were asking production about a build that had gone somewhere else.
#
# So it is stated rather than inferred. Pass a second argument to deploy a
# preview on purpose.
branch="${2:-main}"

command -v emcmake >/dev/null || {
    echo "emcmake not found. Install and activate emsdk first." >&2; exit 1; }

# Named once. Both of these are also stamped into the page's Discord Activity
# prologue by CMake, so a deploy that pointed the game at one service and the
# proxy mapping at another is not a thing that can be typed by accident.
issuer="https://opendoctrines-net.opendoctrines.workers.dev"
app_id="1547303703370014830"

echo "== building =="
# The same flags the release workflow uses, so what is deployed is what is
# shipped -- including the account service, without which sign-in is missing,
# and the Discord application id, without which there is no rich presence.
# And the key achievement grants verify against. Without it the site builds and
# runs perfectly, and tells every player it cannot confirm anything, so its
# absence stops the deploy rather than shipping that.
achievement_keys="${OD_ACHIEVEMENT_KEYS:-$(gh variable get OD_ACHIEVEMENT_KEYS --repo Pr1nted/Open-Doctrines 2>/dev/null || true)}"
if [ -z "$achievement_keys" ]; then
    echo "No achievement keys: set OD_ACHIEVEMENT_KEYS, or sign in to gh." >&2
    exit 1
fi
emcmake cmake -B build-web -DCMAKE_BUILD_TYPE=Release \
    -DOD_ACCOUNT_ISSUER="$issuer" \
    -DOD_ACHIEVEMENT_KEYS="$achievement_keys" \
    -DOD_DISCORD_APP_ID="$app_id"
emmake cmake --build build-web -j "$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

echo "== staging =="
out=build-web/_deploy
rm -rf "$out" && mkdir -p "$out/play"

# ── THE GAME IS AT /play/, AND THE SITE IS AT THE ROOT ──
#
# It used to be the other way round. The cost of moving it is one thing and it
# is worth naming: Discord's URL mapping points / at this host, so an Activity
# launched from a voice channel loads the ROOT -- which is now a landing page,
# not the game. The site's index.html forwards it on when it sees both
# frame_id and instance_id, using the same test entry.mjs uses, so no mapping
# in anybody's developer portal has to change. If that script is ever removed,
# the Activity breaks and nothing here will say so.
cp build-web/index.html \
   build-web/OpenDoctrines.js \
   build-web/OpenDoctrines.wasm \
   build-web/OpenDoctrines.data "$out/play/"
cp packaging/web/_headers "$out/_headers"
[ -f packaging/web/favicon.png ] && cp packaging/web/favicon.png "$out/"
[ -f packaging/web/favicon.png ] && cp packaging/web/favicon.png "$out/play/"

# The site itself: a handful of static pages sharing one stylesheet.
cp packaging/web/site/index.html packaging/web/site/classroom.html \
   packaging/web/site/cookies.html packaging/web/site/press.html \
   packaging/web/site/download.html \
   packaging/web/site/benchmark.html \
   packaging/web/site/mods.html packaging/web/site/publish.html \
   packaging/web/site/site.css \
   packaging/web/site/analytics.js packaging/web/site/robots.txt \
   packaging/web/site/sitemap.xml packaging/web/site/llms.txt \
   packaging/web/site/unifico.png "$out/"

# ── THE VERSION THE SITE STATES IS THE VERSION BEING DEPLOYED ──
#
# index.html (the structured data search engines read) and press.html ("Current
# version") carried the version as typed text, and nothing bumped it: the site
# went on saying 1.2.1a through the 1.2.2a release. Stamped here from VERSION,
# so a deploy cannot state a version other than the one it ships. Fails if a
# marker is missing rather than deploying a page that states nothing.
ver=$(tr -d '[:space:]' < VERSION)
python3 - "$out" "$ver" <<'STAMP'
import pathlib, sys
out, ver = pathlib.Path(sys.argv[1]), sys.argv[2]

def stamp(s, lead, gap, stop, close, value):
    """Every `lead`, then `gap` -- whitespace and an opening quote, if any --,
    then a value running to the first `stop`, which must open `close`: the value
    becomes `value`. Returns (s, how many)."""
    out, i, n = [], 0, 0
    while True:
        j = s.find(lead, i)
        if j < 0:
            break
        k = j + len(lead)
        if gap:
            while k < len(s) and s[k].isspace():
                k += 1
            ok = s.startswith('"', k)
            k += 1
        else:
            ok = True
        e = s.find(stop, k) if ok else -1
        if e < 0 or not s.startswith(close, e):
            out.append(s[i:j + 1]); i = j + 1
            continue
        out.append(s[i:k] + value + close); i = e + len(close); n += 1
    out.append(s[i:])
    return "".join(out), n

marks = {
    "index.html": ('"softwareVersion":', True, '"', '"'),
    "press.html": ("<dt>Current version</dt><dd><strong>", False, "<", "</strong>"),
}
for name, (lead, gap, stop, close) in marks.items():
    p = out / name
    s = p.read_text(encoding="utf-8")
    s2, n = stamp(s, lead, gap, stop, close, ver)
    if n != 1:
        raise SystemExit(f"{name}: expected one version marker, found {n}")
    p.write_text(s2, encoding="utf-8")
print(f"  stamped version {ver} into index.html and press.html")
STAMP

# ── THE DOWNLOAD PAGE'S RELEASE LIST ──
#
# From CHANGELOG.md, not from the GitHub API: no network at deploy time, no
# per-visitor rate limit, and the list cannot disagree with the changelog
# because it IS the changelog. /releases/latest is no use either -- every game
# release is flagged pre-release, so it resolves to the TempleOS build.
python3 - "$out" <<'RELS'
import json, pathlib, sys
out = pathlib.Path(sys.argv[1])
text = pathlib.Path("CHANGELOG.md").read_text(encoding="utf-8")

def game_headings(text):
    """(version, end) for each line "## game <version>" with nothing after the
    version but whitespace. `end` is where the heading's trailing whitespace
    stops at a line end -- possibly past blank lines below it."""
    pos = 0
    while True:
        nl = text.find("\n", pos)
        if text.startswith("## game ", pos):
            a = pos + len("## game ")
            v = a
            while v < len(text) and not text[v].isspace():
                v += 1
            p = v
            while p < len(text) and text[p].isspace():
                p += 1
            end = p if p == len(text) else text.rfind("\n", v, p)
            if v > a and end >= 0:
                yield text[a:v], end
        if nl < 0:
            return
        pos = nl + 1

def unwrap(s, mark):
    """`mark`text`mark` -> text, left to right; the text is at least one
    character and runs to the nearest closing mark."""
    out, i = [], 0
    while True:
        j = s.find(mark, i)
        if j < 0:
            break
        e = s.find(mark, j + len(mark) + 1)
        if e < 0:
            break
        out.append(s[i:j]); out.append(s[j + len(mark):e]); i = e + len(mark)
    out.append(s[i:])
    return "".join(out)

def replace_list(s, marker, value):
    """`marker[ ... ];` -> `marker` + value + `;`, up to the first "];"."""
    out, i, n = [], 0, 0
    while True:
        j = s.find(marker + "[", i)
        if j < 0:
            break
        e = s.find("];", j + len(marker) + 1)
        if e < 0:
            break
        out.append(s[i:j]); out.append(marker + value + ";"); i = e + 2; n += 1
    out.append(s[i:])
    return "".join(out), n

# "## game 1.2.2a", then the first non-empty prose line under it. sdk and
# server headings are skipped: they are not things anybody downloads here.
rels = []
for ver, end in game_headings(text):
    body = text[end: end + 1200].lstrip("\n")
    # Most releases open straight into a bulleted list, so a prose-only rule
    # left eleven of twelve rows reading "--". Prose first where there is any;
    # otherwise the first bullet's bolded lead, which is written as a sentence
    # and is exactly the summary the column wants.
    note = ""
    for line in body.splitlines():
        line = line.strip()
        if not line:
            continue
        if line.startswith(("#", ">", "|")):
            break
        if line.startswith(("-", "*")):
            # "- **Lead sentence.** more": the bolded lead.
            k = 1
            while k < len(line) and line[k].isspace():
                k += 1
            e = line.find("**", k + 3) if k > 1 and line.startswith("**", k) else -1
            if e >= 0:
                note = line[k + 2:e].rstrip(".")
            break
        note = unwrap(line, "**")
        note = unwrap(note, "`")
        break
    rels.append({"tag": "v" + ver, "ver": ver, "note": note})
if not rels:
    raise SystemExit("no '## game <version>' headings in CHANGELOG.md")
p = out / "download.html"
s = p.read_text(encoding="utf-8")
s2, n = replace_list(s, "/*__RELEASES__*/", json.dumps(rels, ensure_ascii=False))
if n != 1:
    raise SystemExit(f"download.html: expected one release marker, found {n}")
p.write_text(s2, encoding="utf-8")
print(f"  stamped {len(rels)} release(s) into download.html, newest {rels[0]['ver']}")
RELS

# ── WHICH ASSETS THE RELEASES ACTUALLY CARRY ──
#
# So a download card is shown only when there is a file behind it. FreeBSD and
# OpenBSD are authored hidden and turn themselves on the day bsd-game.yml's
# output is attached to a release; nothing on the page has to change to let
# them in. Needs gh and network -- if either is missing the list is left empty
# and the page keeps the visibility it was written with, which is the safe way
# round.
assets=""
if command -v gh >/dev/null 2>&1; then
    for t in "v$ver" "templeos-v$ver"; do
        a=$(gh release view "$t" --json assets -q '.assets[].name' 2>/dev/null) || continue
        assets="$assets$a
"
    done
fi
python3 - "$out" "$assets" <<'ASSETS'
import json, pathlib, sys
out, raw = pathlib.Path(sys.argv[1]), sys.argv[2]
names = sorted({l.strip() for l in raw.splitlines() if l.strip()})
p = out / "download.html"
s = p.read_text(encoding="utf-8")
# `/*__ASSETS__*/[ ... ];`, up to the first "];", becomes the list.
j = s.find("/*__ASSETS__*/[")
e = s.find("];", j + len("/*__ASSETS__*/[")) if j >= 0 else -1
n = 0
s2 = s
while j >= 0 and e >= 0:
    n += 1
    if n == 1:
        s2 = s[:j] + "/*__ASSETS__*/" + json.dumps(names) + ";" + s[e + 2:]
    j = s.find("/*__ASSETS__*/[", e + 2)
    e = s.find("];", j + len("/*__ASSETS__*/[")) if j >= 0 else -1
if n != 1:
    raise SystemExit(f"download.html: expected one asset marker, found {n}")
p.write_text(s2, encoding="utf-8")
print(f"  stamped {len(names)} release asset(s) into download.html"
      + ("" if names else "  (gh unavailable -- cards keep their authored visibility)"))
ASSETS

# ANALYTICS ARE SITE-ONLY, AND THAT IS A PROMISE MADE IN WRITING. The cookie
# policy and net/PRIVACY.md both say /play/ is excluded, so a stray copy of
# analytics.js into the game directory would make a published policy false.
test ! -e "$out/play/analytics.js" || {
    echo "analytics.js must not be staged into play/ -- the policies say it is not there" >&2
    exit 1
}
mkdir -p "$out/img"
cp docs/img/timelapse-political.gif "$out/img/timelapse.gif"

# ── OPEN FLY IS A SEPARATE SITE, AND MAY NOT BE UP YET ──
#
# index.html carries a section that frames https://open-fly.pages.dev, and
# every page's nav links to it. That site is its own Cloudflare Pages project
# on its own release trigger, so the two can fall out of step in the direction
# that matters: this site can ship the section before Open Fly exists, leaving
# a button on the front page that opens a 404.
#
# Open-Fly/docs/website.md handles that with a checklist item -- "merge the
# website section after confirming Open Fly is live". A checklist is a thing to
# forget, and this site has fixes queued that must be deployable TODAY, before
# Open Fly goes live. So the decision is made mechanically, on every deploy,
# rather than remembered once.
#
# ASK WHAT THE PAGE IS, NOT WHETHER IT ANSWERS. Cloudflare Pages replies 200
# with index.html for paths it does not have, and an empty project answers too
# -- this script already carries two scars from exactly that, above. So the
# test is the title a real Open Fly deploy serves (Open-Fly/web/index.html),
# not the status code.
fly_body=$(curl -fsS --max-time 15 "https://open-fly.pages.dev/" 2>/dev/null || true)
# "<title>", any whitespace, "Open Fly" -- in any case.
if printf '%s' "$fly_body" | awk '{ s = tolower($0); while ((i = index(s, "<title>")) > 0) { s = substr(s, i + 7); t = s; while (t != "" && index(" \t\r\f\v", substr(t, 1, 1))) t = substr(t, 2); if (substr(t, 1, 8) == "open fly") { f = 1; exit } } } END { exit !f }'; then
    echo "  open fly: live -- keeping the section"
    # Fail loudly rather than ship the section with a broken still: a missing
    # image here is invisible in testing and obvious to a visitor.
    [ -f docs/img/open-fly-thumbnail.webp ] || {
        echo "the Open Fly section is being kept, but docs/img/open-fly-thumbnail.webp is missing" >&2
        exit 1
    }
    cp docs/img/open-fly-thumbnail.webp "$out/img/open-fly-thumbnail.webp"
else
    echo "  open fly: not serving yet -- stripping the section and its nav links"
    python3 - "$out" <<'STRIP'
import pathlib, sys
out = pathlib.Path(sys.argv[1])
BEGIN, END = "<!-- OPEN-FLY:BEGIN -->", "<!-- OPEN-FLY:END -->"

def strip_blocks(s):
    """Each BEGIN ... END block, with the spaces and tabs before it and one
    newline after it, removed. Returns (s, how many)."""
    out, i, n = [], 0, 0
    while True:
        b = s.find(BEGIN, i)
        if b < 0:
            break
        e = s.find(END, b + len(BEGIN))
        if e < 0:
            break
        a = b
        while a > i and s[a - 1] in " \t":
            a -= 1
        end = e + len(END)
        if s.startswith("\n", end):
            end += 1
        out.append(s[i:a]); i = end; n += 1
    out.append(s[i:])
    return "".join(out), n

for p in sorted(out.glob("*.html")):
    s = p.read_text(encoding="utf-8")
    s2, n = strip_blocks(s)
    if n:
        p.write_text(s2, encoding="utf-8")
        print(f"     stripped {n} block(s) from {p.name}")
    if "OPEN-FLY" in s2:
        raise SystemExit(f"an OPEN-FLY marker survived the strip in {p.name}")
STRIP
fi

# ── THE ANIMAL STAGE STILL ──
#
# AFTER the Open Fly if/else and outside both of its branches. That block is
# stripped when open-fly.pages.dev is not serving, and the stage does not
# depend on it: the stage links to itch.io, which is up whether the fly's own
# page is or not. Putting the copy inside the "live" branch would have made
# one side project's outage hide the other's picture.
if [ -f docs/img/open-animal-stage-thumbnail.webp ]; then
    mkdir -p "$out/img"
    cp docs/img/open-animal-stage-thumbnail.webp "$out/img/open-animal-stage-thumbnail.webp"
else
    echo "docs/img/open-animal-stage-thumbnail.webp is missing" >&2
    exit 1
fi

# ── THE LINK CARD, SERVED FROM THE ROOT FOR EVERY PAGE ──
#
# One image for the whole site: the og:image tags in every page point at this
# absolute URL, including /play/, so a join link pasted into a chat draws the
# same card as the front page. Copied from docs/itch/ rather than kept a second
# time under packaging/ -- it is 590 KB and one copy is enough.
#
# Fail loudly. A missing card is invisible in testing (the card still renders,
# just blank) and would only show up as links that quietly look broken.
# ── THE CARD IS GENERATED ART, AND IS NOT IN THE REPOSITORY ──
#
# .gitignore excludes docs/itch/banner-*.png on purpose: tools/banner.py
# rebuilds any of it from the game's own map rasters, and the animated variants
# run to 13 MB. That is the right call and it bit this script anyway -- the
# first deploy from a clean checkout failed here, because the file every page's
# og:image points at existed only on the machine that happened to have run the
# generator.
#
# So build it rather than require it. 23 seconds, no arguments, no network.
if [ ! -f docs/itch/banner-github-social.png ]; then
    echo "  the link card is not built yet; running tools/banner.py"
    python3 tools/banner.py --size github-social >/dev/null || {
        echo "could not build the link card with tools/banner.py" >&2
        exit 1
    }
fi
[ -f docs/itch/banner-github-social.png ] || {
    echo "tools/banner.py ran but produced no docs/itch/banner-github-social.png" >&2
    exit 1
}
cp docs/itch/banner-github-social.png "$out/card.png"

# ── THE PRESS KIT'S ASSETS ──
#
# Curated, not the whole of docs/img: menu screens sell nothing and a press kit
# that leads with a black screen and three buttons reads as carelessness. The
# names here are the names /press links to, so a rename in one place has to be a
# rename in both -- hence the loop failing loudly rather than skipping.
mkdir -p "$out/press"
for shot in world-map province economy research policies comms tutorial \
            multiplayer mods; do
    [ -f "docs/img/$shot.png" ] || {
        echo "press kit: docs/img/$shot.png is missing but /press links to it" >&2
        exit 1
    }
    cp "docs/img/$shot.png" "$out/press/$shot.png"
done
for reel in timelapse-political timelapse-population timelapse-troops; do
    [ -f "docs/img/$reel.gif" ] || {
        echo "press kit: docs/img/$reel.gif is missing but /press links to it" >&2
        exit 1
    }
    cp "docs/img/$reel.gif" "$out/press/$reel.gif"
done
cp docs/itch/banner-github-social.png "$out/press/logo-wide.png"
cp docs/itch/cover-titled.png          "$out/press/cover.png"
echo "  press kit: $(du -sh "$out/press" | cut -f1) of images"

# ── THE STREAMED HALF OF THE GAME, WHICH THIS SCRIPT USED TO LEAVE BEHIND ──
#
# Not everything is inside OpenDoctrines.data. The maps, the music, the AI
# model and the full fonts are served as ordinary files NEXT TO the page and
# fetched on demand -- that is deliberate, and it is why the preload is 10 MB
# instead of 70. This script copied four files and the headers, so every
# deploy until now put a menu online with no maps behind it.
#
# It was invisible for the worst possible reason: Cloudflare Pages answers a
# missing path with index.html and status 200, so the game asked for a 1.2 MB
# map, was handed 10 KB of HTML, and reported that the download had failed.
# Nothing was down. The file had never been uploaded.
cp -R build-web/data "$out/play/data"

# Which is also why this is here. With a 404.html at the root, Pages returns a
# real 404 for a path it does not have, and a missing file fails as a missing
# file rather than as mysteriously corrupt data.
cp packaging/web/404.html "$out/404.html"

# Name the file whose absence broke it, rather than trusting the copy above.
test -s "$out/play/data/STDmaps/map.odmap" || {
    echo "the default map is not in the upload -- the game would have no world to start" >&2
    exit 1
}

# ── THE POLICY PAGES ──
#
# Discord refuses a workers.dev URL for an application's privacy policy or
# terms -- it is a shared suffix, so anyone can hold one -- and pages.dev it
# accepts. The account service still serves both documents to the game as
# markdown; these are the same text rendered for people, generated from the
# same files, so the two cannot drift.
echo "== policy pages =="
( cd packaging/web/policies && npm ci --no-audit --no-fund && npm run build ) \
    || { echo "could not render the policy pages" >&2; exit 1; }
# The benchmark snapshot the /benchmark page fetches. Committed rather than
# fetched from the OJH checkout at deploy time: that repository is private,
# so the numbers have to be in this one to be servable at all.
[ -f docs/ojh/latest.json ] && cp docs/ojh/latest.json "$out/ojh.json"

cp packaging/web/policies/privacy.html packaging/web/policies/terms.html \
   packaging/web/policies/dmca.html packaging/web/policies/eula.html "$out/"
# /mods/guidelines, the path the game and MOD_GUIDELINES itself already name.
# NOT $out/mods/index.html: /mods is the mod DIRECTORY, served from mods.html
# above and asserted by its own check below, and a mods/index.html would
# collide with it. Pages serves foo.html at /foo, so this lands at
# /mods/guidelines without touching /mods.
mkdir -p "$out/mods"
cp packaging/web/policies/guidelines.html "$out/mods/guidelines.html"

# Discord's Embedded App SDK, bundled from the pinned version rather than
# committed as a minified blob nobody can read. The page fetches it ONLY when
# it is running inside an Activity, so this costs the itch.io and plain-web
# players nothing -- but it is staged unconditionally, because the alternative
# is a deploy that works everywhere except the one place it was built for.
#
# A failure here stops the deploy. Without this file the Activity loads, plays
# its own loading screen forever, and every network call it makes is refused
# by the proxy: a break that is invisible from here and obvious to a player.
echo "== discord sdk =="
( cd packaging/web/discord && npm ci --no-audit --no-fund && npm run build ) \
    || { echo "could not build the Discord SDK bundle" >&2; exit 1; }
cp packaging/web/discord/discord-sdk.js "$out/play/"
echo "  discord-sdk.js: $(( $(wc -c < "$out/play/discord-sdk.js") / 1024 )) KB"

# What a player actually downloads, which is not what `ls` says.
raw=$(du -ck "$out"/play/OpenDoctrines.* | tail -1 | cut -f1)
echo "  raw: $((raw / 1024)) MB (compressed on the wire; see the README note)"

echo "== deploying to $project, branch $branch =="
npx wrangler pages deploy "$out" --project-name "$project" --branch "$branch"

# ── CHECK THE SITE, NOT THE UPLOAD ──
#
# A deploy that reports success and serves a broken game is exactly what
# happened here, twice over: the staging was wrong, and the host's 200-for-
# everything hid it. Both are only visible from outside, so ask the live URL
# for the two things a player needs and look at what actually comes back.
echo "== checking the deployed site =="
site="https://${project}.pages.dev"
fail=0

# RETRY, because a deploy is not instantly everywhere. The first version of
# these checks read each URL exactly once, moments after wrangler said
# "Deploying...", and reported the privacy policy missing while the terms were
# fine -- purely because the larger file had not propagated yet. The page was
# correct the whole time. A check that fails at random on a legal document is
# worse than no check: it is one people learn to skip past.
#
# Prints nothing until it has an answer, and gives up after ~20s so a genuinely
# broken deploy still fails rather than hanging.
# ── THE WINDOW IS PER-CALL, BECAUSE 400 BYTES SILENTLY FAILED A GOOD DEPLOY ──
#
# This read a fixed first 400 bytes. The Activity-redirect check looks for
# `frame_id`, which lives at byte 1249 of a correct index.html -- so that check
# reported the redirect missing against a site that was serving it perfectly,
# and the whole deploy exited 1 on a deploy with nothing wrong with it.
#
# Kept small by DEFAULT rather than made large for everyone: the map probe
# asserts a zip's leading PK, and every local file header inside a zip is also
# PK, so widening that one would turn "starts with a zip" into "contains the
# letters PK somewhere", which a truncated file would still pass. Callers that
# need to see further into a page ask for it.
probe() {                       # probe <url> [--bytes N] <grep-args...>
    local url="$1"; shift
    local window=400
    if [ "${1:-}" = "--bytes" ]; then window="$2"; shift 2; fi
    local tmp i
    tmp=$(mktemp)
    for i in 1 2 3 4 5 6 7 8 9 10; do
        # TO A FILE, NOT THROUGH A PIPE INTO head.
        #
        # `curl | head -c 400` looks equivalent and is not. head closes the
        # pipe after 400 bytes, curl dies of EPIPE, and `set -o pipefail` makes
        # the whole pipeline fail even though grep matched. It only bites above
        # the pipe buffer, so the 23 KB policy pages passed and the 1.2 MB map
        # failed -- a check that reported a missing map against a site that was
        # serving it perfectly. Testing the pipeline by hand did not reproduce
        # it, because an interactive shell has no pipefail.
        if curl -fsS -o "$tmp" "$url" 2>/dev/null; then
            # -a because a map is binary, and BSD grep silently reports "no
            # match" on binary input rather than an error.
            if head -c "$window" "$tmp" | grep -qaiF "$@"; then rm -f "$tmp"; return 0; fi
        fi
        sleep 2
    done
    rm -f "$tmp"
    return 1
}

# The map, and specifically NOT the page wearing the map's name.
# A map is a zip, so it starts PK. Asserting what it IS rather than what it is
# not: "does not look like HTML" would also pass on an empty body or a
# truncated one.
# The root is the SITE now, and /play/ is the game. Both are worth asking for
# by name: a staging mistake that swapped them would leave the game reachable
# and the landing page a 404, or worse, the Activity redirect missing from a
# root that looks fine in a browser.
if probe "$site/" 'OpenDoctrines' && probe "$site/" --bytes 8192 'frame_id'; then
    echo "  ok    the root serves the site, with the Activity redirect in it"
else
    echo "  FAIL  the root is not the landing page, or the Activity redirect is missing" >&2
    echo "        an Activity launched from Discord would land on a page that never forwards it" >&2
    fail=1
fi

# The version, read back from the live page: the check that would have caught
# the site advertising 1.2.1a after 1.2.2a shipped.
if probe "$site/" --bytes 16384 "\"softwareVersion\": \"$ver\""; then
    echo "  ok    the site states version $ver"
else
    echo "  FAIL  the live site does not state version $ver" >&2; fail=1
fi

if probe "$site/play/" 'OpenDoctrines'; then
    echo "  ok    /play/ serves the game"
else
    echo "  FAIL  /play/ is not serving the game shell" >&2; fail=1
fi

# ── THE LINK CARD, CHECKED WHERE IT IS EASIEST TO LOSE ──
#
# /play/ is the one that matters and the one that breaks. Its tags live in
# shell.html, which reaches the site only through a web RELINK -- so editing the
# shell and redeploying without rebuilding leaves the site fine, the game fine,
# and every join link pasted into a chat still bare text. Nothing else in this
# script would notice.
for page in "" "play/" "classroom" "press" "mods"; do
    if probe "$site/$page" --bytes 8192 'og:image'; then
        echo "  ok    /$page has a link card"
    else
        echo "  FAIL  /$page has no og:image -- links to it render as bare text" >&2
        [ -n "$page" ] || echo "        (if only /play/ fails: the web build is stale, relink it)" >&2
        fail=1
    fi
done

# ── THE MOD DIRECTORY, ASSERTED BY SOMETHING ONLY IT HAS ──
#
# The og:image loop above does NOT prove /mods shipped. A missing path answers
# 200 with index.html, which has an og:image of its own -- so if mods.html were
# left out of the cp list, that check would pass wearing the front page's card
# and the only symptom would be a nav link that quietly goes home.
#
# The API origin appears on no other page, so it is the marker.
if probe "$site/mods" --bytes 32768 'opendoctrines-net.opendoctrines.workers.dev/mods'; then
    echo "  ok    /mods is the directory, and points at the registry"
else
    echo "  FAIL  /mods is not the mod directory -- it is probably serving index.html" >&2
    echo "        (check mods.html is in the cp list above)" >&2
    fail=1
fi

# The publish form, asserted by the dropzone -- the one thing no other page has.
if probe "$site/publish" --bytes 32768 'Drop your'; then
    echo "  ok    /publish serves the publishing form"
else
    echo "  FAIL  /publish is not the publishing form -- probably serving index.html" >&2
    echo "        (check publish.html is in the cp list above)" >&2
    fail=1
fi

# The card itself, asserted to BE a PNG rather than merely to exist: Pages
# answers 200 with index.html for anything missing, so "it downloads" proves
# nothing at all here.
if probe "$site/card.png" -e 'PNG'; then
    echo "  ok    the link card image is served as a PNG"
else
    echo "  FAIL  /card.png is not a PNG -- every card will draw blank" >&2; fail=1
fi

if probe "$site/classroom" '<!doctype html'; then
    echo "  ok    /classroom renders"
else
    echo "  FAIL  /classroom is not being served" >&2; fail=1
fi

# The press kit, and one of the images it links to. The page rendering proves
# nothing about the images: they are copied by a separate loop above, and a
# press kit whose screenshots are all broken is worse than no press kit.
if probe "$site/press" '<!doctype html'; then
    echo "  ok    /press renders"
else
    echo "  FAIL  /press is not being served" >&2; fail=1
fi

# llms.txt, asserted by its own first line rather than by "it downloads" --
# Pages answers 200 with index.html for anything missing, so a typo in the
# staging list above would otherwise read as a perfectly healthy text file.
if probe "$site/llms.txt" '# OpenDoctrines'; then
    echo "  ok    /llms.txt is served"
else
    echo "  FAIL  /llms.txt is missing or is the site's index page" >&2; fail=1
fi
if probe "$site/press/world-map.png" -e 'PNG'; then
    echo "  ok    the press screenshots are served as images"
else
    echo "  FAIL  /press/world-map.png is not a PNG -- the press kit images are missing" >&2; fail=1
fi

if probe "$site/play/data/STDmaps/map.odmap" -e 'PK'; then
    echo "  ok    the default map is served as map data"
else
    echo "  FAIL  the map URL is not returning map data -- is data/ in the upload?" >&2; fail=1
fi

# The policy pages, at the extensionless URLs given to Discord. Checked because
# a link on a public application profile that 404s is worse than no link, and
# because "does Pages serve /privacy from privacy.html" is a host behaviour
# rather than something this script can know.
for doc in privacy terms; do
    if probe "$site/$doc" '<!doctype html'; then
        echo "  ok    /$doc renders as a page"
    else
        echo "  FAIL  /$doc is not serving a rendered policy" >&2; fail=1
    fi
done

# A path that cannot exist. If this is a 200 the host is still lying, and the
# check above is the only thing standing between a bad deploy and a player.
code=$(curl -s -o /dev/null -w '%{http_code}' "$site/od-deploy-check-$$" || true)
if [ "$code" = "404" ]; then
    echo "  ok    a missing file answers 404"
else
    echo "  FAIL  a missing file answers $code, so nothing can tell one from a real file" >&2; fail=1
fi

[ "$fail" = 0 ] || { echo "the deploy went up but the site is not right" >&2; exit 1; }
echo "  the site is serving a playable build"
