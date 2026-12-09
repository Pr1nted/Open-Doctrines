#!/usr/bin/env bash
# Does a click land where the pointer is, in the native Linux (X11) build?
#
#   tests/x11_pointer_probe.sh [path/to/OpenDoctrines]
#
# The desktop twin of tests/web_pointer/probe.mjs. Under Xvfb it clicks known
# spots in the game window with xdotool and reads the game's [POINTER] line
# (OD_POINTER_PROBE). The click in framebuffer pixels is
# window_px * render_w / window_w ; the game's interpretation is getMouse() * ui.
# render, not screen: with ui > 1 GetScreenWidth() is the LOGICAL size (2560
# wide at ui 1.5 reports 1706), so it is the wrong reference for a physical click.
# They must agree to within a pixel.
#
# Three legs, because there are three ways the numbers can differ:
#   scale1   1920x1200, content scale 1           -- the baseline
#   scale15  1920x1200, content scale 1.5         -- a 150% Linux desktop
#   full15   2560x1440 fullscreen, content scale 1.5, uiScale 1.5 so ui > 1.
#            Fullscreen is forced the way the Steam Deck step does it
#            (XDG_CURRENT_DESKTOP=gamescope); there is no WM under Xvfb.
#
# THE BACKEND IS SDL3, NOT GLFW (OD_DESKTOP_SDL=ON on Linux). An earlier
# version set Xft.dpi through xrdb and assumed GLFW would read it; nothing
# read it, and the "1.5" leg silently ran at scale 1. SDL3's own knob,
# SDL_VIDEO_X11_SCALING_FACTOR, does reach the game -- each leg checks the
# [DPI] line reports the scale it asked for, so it cannot go hollow again.
#
# Needs: Xvfb, xdotool. Exit 0 = every click landed.

set -u
GAME=$(realpath "${1:-build/OpenDoctrines}")
ROOT=$(cd "$(dirname "$0")/.." && pwd)
POINTS="80,300 300,600 1000,400 200,150 900,650"
TOL=1.5
fail=0; checks=0

LEGS="scale1:1920x1200:1:KDE scale15:1920x1200:1.5:KDE full15:2560x1440:1.5:gamescope"

for leg in $LEGS; do
    IFS=: read -r NAME SCREEN SCALE DESK <<<"$leg"
    DATA=$(mktemp -d); cp -R "$ROOT/data/." "$DATA/"
    # On desktop the UI scale is the player's own setting (base 1.0, see
    # Game::init), so the fullscreen leg raises it to get ui > 1.
    # config.json is not tracked, so a CI checkout has none: write one rather
    # than edit one (an earlier sed found nothing to edit and the leg ran at 1).
    [ "$DESK" = gamescope ] && printf '{\n  "uiScale": 1.5\n}\n' > "$DATA/config.json"

    DISP=:97
    Xvfb "$DISP" -screen 0 "${SCREEN}x24" -nolisten tcp >/dev/null 2>&1 &
    XPID=$!
    sleep 2
    export DISPLAY=$DISP

    LOG=$(mktemp)
    XDG_CURRENT_DESKTOP=$DESK SDL_VIDEO_X11_SCALING_FACTOR=$SCALE OD_DPI_PROBE=1 OD_POINTER_PROBE=1 \
        OD_DATA_DIR="$DATA" stdbuf -oL "$GAME" >"$LOG" 2>&1 &
    GPID=$!

    finish() { kill $GPID 2>/dev/null; sleep 1; kill -9 $GPID 2>/dev/null
               kill $XPID 2>/dev/null; wait 2>/dev/null; rm -rf "$LOG" "$DATA"; }

    WIN=$(timeout 60 xdotool search --sync --onlyvisible --pid "$GPID" 2>/dev/null | head -1)
    if [ -z "$WIN" ]; then
        echo "  FAIL $NAME: no game window appeared"; tail -20 "$LOG"
        fail=$((fail+1)); finish; continue
    fi
    eval "$(xdotool getwindowgeometry --shell "$WIN")"   # WIDTH HEIGHT X Y
    xdotool windowactivate --sync "$WIN" 2>/dev/null || xdotool windowfocus "$WIN" 2>/dev/null

    click() {   # window-relative x y
        xdotool mousemove --window "$WIN" "$1" "$2"; sleep 0.15
        xdotool mousedown 1; sleep 0.2; xdotool mouseup 1; sleep 0.3
    }
    n_lines() { grep -aF '[POINTER]' "$LOG" | cut -c1-9 | grep -Fxc '[POINTER]'; }

    # Wait for the main loop: click a harmless spot until it answers.
    t0=$SECONDS
    while [ "$(n_lines)" -eq 0 ] && [ $((SECONDS - t0)) -lt 120 ]; do click 80 300; done
    if [ "$(n_lines)" -eq 0 ]; then
        echo "  FAIL $NAME: the game never logged a [POINTER] line"; tail -20 "$LOG"
        fail=$((fail+1)); finish; continue
    fi
    # Read the geometry again now the loop is running: the fullscreen switch
    # happens after the window first maps, and clicks scaled to the first
    # 1600x900 reading land in the wrong place.
    eval "$(xdotool getwindowgeometry --shell "$WIN")"

    # The leg must be what it says it is, or it proves nothing.
    dpi=$(grep -aF '[DPI]' "$LOG" | awk 'index($0, "[DPI]") == 1 { print; exit }')
    # The digits and dots between the last "scale=" and a comma.
    got_scale=$(echo "$dpi" | awk '{ s = $0; hit = 0; while ((i = index(s, "scale=")) > 0) { s = substr(s, i + 6); n = 0; while (n < length(s) && index("0123456789.", substr(s, n + 1, 1))) n++; if (substr(s, n + 1, 1) == ",") { r = substr(s, 1, n); hit = 1 } } if (hit) print r }')
    checks=$((checks+1))
    if awk -v a="$got_scale" -v b="$SCALE" 'BEGIN { exit !(a - b < 0.01 && b - a < 0.01) }'; then
        echo "  ok   $NAME: content scale $got_scale, window ${WIDTH}x${HEIGHT}  $dpi"
    else
        echo "  FAIL $NAME: asked for content scale $SCALE, the game reports '$got_scale'  $dpi"
        fail=$((fail+1))
    fi
    if [ "$DESK" = gamescope ]; then
        ui=$(grep -aF '[POINTER]' "$LOG" | awk 'index($0, "[POINTER]") == 1' | tail -1 | awk '{ s = $0; hit = 0; while ((i = index(s, " ui=")) > 0) { s = substr(s, i + 4); hit = 1 } if (hit) { n = 0; while (n < length(s) && index("0123456789.", substr(s, n + 1, 1))) n++; print substr(s, 1, n) } }')
        checks=$((checks+1))
        if awk -v u="$ui" 'BEGIN { exit !(u > 1.05) }'; then
            echo "  ok   $NAME: fullscreen ${WIDTH}x${HEIGHT}, ui scale $ui"
        else
            echo "  FAIL $NAME: expected a fullscreen window with ui > 1, got ${WIDTH}x${HEIGHT} ui '$ui'"
            fail=$((fail+1))
        fi
    fi

    for p in $POINTS; do
        # Points are given against a 1280x720 reference, scaled into this window.
        px=$(( ${p%,*} * WIDTH / 1280 )); py=$(( ${p#*,} * HEIGHT / 720 ))
        before=$(n_lines)
        for _ in 1 2 3; do click "$px" "$py"; [ "$(n_lines)" -gt "$before" ] && break; done
        checks=$((checks+1))
        if [ "$(n_lines)" -le "$before" ]; then
            echo "  FAIL $NAME win ($px,$py): no [POINTER] line"; fail=$((fail+1)); continue
        fi
        line=$(grep -aF '[POINTER]' "$LOG" | awk 'index($0, "[POINTER]") == 1' | tail -1)
        verdict=$(echo "$line" | awk -v px="$px" -v py="$py" -v ww="$WIDTH" -v wh="$HEIGHT" -v tol="$TOL" '{
            for (i = 1; i <= NF; i++) { split($i, kv, "="); v[kv[1]] = kv[2] }
            split(v["got"], g, ","); split(v["render"], s, "x")
            ex = px * s[1] / ww; ey = py * s[2] / wh
            gx = g[1] * v["ui"]; gy = g[2] * v["ui"]
            ok = (gx - ex <= tol && ex - gx <= tol && gy - ey <= tol && ey - gy <= tol)
            printf "%s expected (%.1f,%.1f) game (%.1f,%.1f)", ok ? "ok  " : "FAIL", ex, ey, gx, gy }')
        case "$verdict" in FAIL*) fail=$((fail+1));; esac
        echo "  ${verdict%% *} $NAME win ($px,$py) -> ${verdict#* }  $line"
    done
    finish
done

echo "$checks check(s), $fail failure(s)"
[ "$fail" -eq 0 ] && [ "$checks" -gt 0 ]
