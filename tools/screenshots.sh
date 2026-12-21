#!/usr/bin/env bash
# Retake every image in README.md and on the store page, from one command.
#
# WHY A SCRATCH DATA DIRECTORY
#
# The shots have to be of a KNOWN install, not of this machine's. A developer's
# data/ has their saves in the world browser, their mods in the mod menu and
# their signed-in name on the account screen -- so shots taken against it vary
# by whoever ran it last, and one of them eventually publishes a screenshot with
# their own account in the corner. This builds a throwaway data directory
# instead: bulk assets symlinked, everything a screenshot can see set up here.
#
# It also means the mod menu has mods in it. An empty mod menu is a truthful
# picture of a feature nobody can see working, which is the least useful
# possible image of the thing the SDK exists for.
#
#   tools/screenshots.sh                images -> docs/img
#   tools/screenshots.sh out/           images -> out/
#   tools/screenshots.sh --clean        throw the scratch directory away
#
# The world the in-game shots are taken in is simulated, not hand-played, so
# re-running this produces the same kind of picture rather than whatever
# happened to be on screen. See --simulate in main.cpp.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
work="$root/.screenshots"
out="${1:-$root/docs/img}"

if [ "${1:-}" = "--clean" ]; then
    rm -rf "$work"
    echo "removed $work"
    exit 0
fi
mkdir -p "$out"
out="$(cd "$out" && pwd)"

# Newest build wins, same rule and same reason as tools/playtest.sh: preferring
# a directory by name silently photographs a binary that predates the change.
game=""
for candidate in "$root/cmake-build-debug/OpenDoctrines.app/Contents/MacOS/OpenDoctrines" \
                 "$root/build/OpenDoctrines.app/Contents/MacOS/OpenDoctrines" \
                 "$root/build/OpenDoctrines" \
                 "$root/cmake-build-debug/OpenDoctrines"; do
    [ -x "$candidate" ] || continue
    [ -z "$game" ] || [ "$candidate" -nt "$game" ] && game="$candidate"
done
[ -n "$game" ] && [ -x "$game" ] || { echo "build the game first: cmake --build build" >&2; exit 1; }
echo "using $game"

# ---- the scratch install ----------------------------------------------------
data="$work/data"
mkdir -p "$data/saves" "$data/mods"
for entry in "$root/data"/*; do
    base="$(basename "$entry")"
    case "$base" in account.json|config.json|servers.json|saves|mods|mods.json|tools) continue ;; esac
    # ai/ is COPIED, never symlinked. The world below is built with --simulate,
    # and --simulate writes data/ai/model.bin even when asked for a read-only
    # model -- so a symlink here points a screenshot run at the real model and
    # lets it overwrite weeks of training with whatever twelve turns taught it.
    # That has already happened once. A copy costs a few megabytes per run.
    if [ "$base" = "ai" ]; then
        [ -e "$data/ai" ] || cp -R "$entry" "$data/ai"
        continue
    fi
    [ -e "$data/$base" ] || ln -s "$entry" "$data/$base"
done

# Signed out, on no account service, with the music silent -- the "now playing"
# toast is charming in the game and clutter in a screenshot.
#
# gdtl is on because the tour's five translation-layer shots skip themselves
# when it is off, and a skip here looks exactly like a feature with no images.
# A build made without -DOD_ENABLE_GDTL=ON still skips them, which is right:
# there is nothing to photograph.
#
# THE SIZE IS ASKED FOR HERE AND IS NOT WHAT YOU GET. Steam's store page wants
# screenshots at 16:9 and AT LEAST 1920x1080, and these come out 1600x900, so
# the whole press kit is unusable for the one place it is most needed.
#
# Setting screenW/screenH does NOT fix it -- measured, twice. The window is
# created at the point size the config asks for and the capture is
# TakeScreenshot() on that framebuffer, so the ceiling is the panel: a 16"
# MacBook Pro is about 1728 points wide, a 1920-point window does not fit, and
# the shot lands back at the 1600x900 default. The keys are left in because
# they are right on a machine with the room; they are not the answer here.
#
# What would be: capture into an off-screen RenderTexture at a fixed
# 1920x1080 rather than reading the window, which also makes every shot the
# same size on every developer's display instead of whatever panel took it.
cat > "$data/config.json" <<'EOF'
{
  "screenW": 1920,
  "screenH": 1080,
  "accountIssuer": "",
  "accountAgreed": true,
  "fullscreen": false,
  "musicVolume": 0,
  "nowPlayingToast": false,
  "showFps": false,
  "showZoom": false,
  "debugMode": false,
  "gdtl": true
}
EOF
# OD_SHOT_LANG=uk (any data/lang code) takes the tour in that language, to see
# how a translation fits the screens it was written for.
if [ -n "${OD_SHOT_LANG:-}" ]; then
    python3 - "$data/config.json" "$OD_SHOT_LANG" <<'PY'
import json, sys
p, lang = sys.argv[1], sys.argv[2]
c = json.load(open(p)); c["language"] = lang
json.dump(c, open(p, "w"), indent=2)
PY
fi
# OD_SHOT_THEME=Classic takes the tour in another menu theme (data/menus/), so
# the screens a theme draws its own way can be checked in it.
if [ -n "${OD_SHOT_THEME:-}" ]; then
    python3 - "$data/config.json" "$OD_SHOT_THEME" <<'PY'
import json, sys
p, theme = sys.argv[1], sys.argv[2]
c = json.load(open(p)); c["menuTheme"] = theme
json.dump(c, open(p, "w"), indent=2)
PY
fi

# ---- mods, so the mod menu has something in it ------------------------------
# The SDK's own examples, which the test suite already rebuilds from source, so
# these are the same artefacts a modder would get rather than props.
mods=0
for m in "$root/sdk/examples/hello-panel/hello-panel.odmod" \
         "$root/sdk/rust/examples/hello_panel/hello-panel-rust.odmod" \
         "$root/sdk/zig/examples/hello-panel/hello-panel-zig.odmod" \
         "$root/sdk/go/examples/hello-panel/hello-panel-go.odmod"; do
    [ -f "$m" ] || continue
    cp "$m" "$data/mods/"
    mods=$((mods + 1))
done
if [ "$mods" -eq 0 ]; then
    echo "note: no example .odmod found -- the mod menu will photograph empty." >&2
    echo "      build them first:  tests/run_all.sh" >&2
fi

# ---- the world the in-game shots are taken in -------------------------------
# Simulated rather than played: a hand-played save is whatever the last session
# left behind, and these images are meant to be reproducible.
save_name="Screenshot World"
if [ ! -f "$data/saves/$save_name.odsv" ]; then
    turns="${OD_SHOT_TURNS:-12}"
    echo "simulating $turns turns for the in-game shots (a few minutes)..."
    OD_DATA_DIR="$data" "$game" --simulate "$root/data/STDmaps/1939.odmap" "$turns" "$save_name" \
        2>&1 | awk 'index($0, "[SIM]") == 1' || true
    [ -f "$data/saves/$save_name.odsv" ] || {
        echo "the simulation did not leave a save behind" >&2; exit 1; }
else
    echo "reusing $data/saves/$save_name.odsv"
fi

# ---- the tour ---------------------------------------------------------------
OD_DATA_DIR="$data" "$game" --screenshots "$out" "$save_name.odsv" 2>&1 | awk 'index($0, "[SHOT]") == 1 { print; f = 1 } END { exit !f }'

echo
echo "images in $out:"
ls -1 "$out"/*.png 2>/dev/null | awk '{print "  " $0}'
