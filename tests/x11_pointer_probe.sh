#!/usr/bin/env bash
# Does a click land where the pointer is, in the native Linux (X11) build?
#
#   tests/x11_pointer_probe.sh [path/to/OpenDoctrines]
#
# The desktop twin of tests/web_pointer/probe.mjs. Under Xvfb, at Xft.dpi 96
# and 144, it clicks known spots in the game window with xdotool and reads the
# game's [POINTER] line (OD_POINTER_PROBE). CAVEAT, measured on Ubuntu 24.04:
# at 144 the game still came up at scale 1 (same window, dpi=1 ui=1), so that
# leg does not yet exercise HIGHDPI mouse scaling -- it is a second scale-1
# run until the 1.5 content scale is made to reach GLFW. The click in
# the game's screen pixels is  window_px * screen_w / window_w ; the game's
# interpretation is getMouse() * ui. They must agree to within a pixel.
#
# Needs: Xvfb, xdotool, xrdb (x11-xserver-utils). Exit 0 = every click landed.

set -u
GAME=$(realpath "${1:-build/OpenDoctrines}")
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DATA=$(mktemp -d); cp -R "$ROOT/data/." "$DATA/"
POINTS="80,300 300,600 1000,400 200,150 900,650"
TOL=1.5
fail=0; checks=0

for DPI in 96 144; do
    DISP=:$((90 + DPI % 7))
    Xvfb "$DISP" -screen 0 1920x1200x24 -nolisten tcp >/dev/null 2>&1 &
    XPID=$!
    sleep 1
    export DISPLAY=$DISP
    echo "Xft.dpi: $DPI" | xrdb -merge

    LOG=$(mktemp)
    OD_POINTER_PROBE=1 OD_DATA_DIR="$DATA" stdbuf -oL "$GAME" >"$LOG" 2>&1 &
    GPID=$!

    WIN=$(timeout 60 xdotool search --sync --onlyvisible --pid "$GPID" 2>/dev/null | head -1)
    if [ -z "$WIN" ]; then
        echo "  FAIL dpi $DPI: no game window appeared"; tail -20 "$LOG"
        fail=$((fail+1)); kill $GPID $XPID 2>/dev/null; wait 2>/dev/null; continue
    fi
    eval "$(xdotool getwindowgeometry --shell "$WIN")"   # WIDTH HEIGHT X Y
    xdotool windowactivate --sync "$WIN" 2>/dev/null || xdotool windowfocus "$WIN" 2>/dev/null

    click() {   # window-relative x y
        xdotool mousemove --window "$WIN" "$1" "$2"; sleep 0.15
        xdotool mousedown 1; sleep 0.2; xdotool mouseup 1; sleep 0.3
    }
    n_lines() { grep -c '^\[POINTER\]' "$LOG"; }

    # Wait for the main loop: click a harmless spot until it answers.
    t0=$SECONDS
    while [ "$(n_lines)" -eq 0 ] && [ $((SECONDS - t0)) -lt 120 ]; do click 80 300; done
    if [ "$(n_lines)" -eq 0 ]; then
        echo "  FAIL dpi $DPI: the game never logged a [POINTER] line"; tail -20 "$LOG"
        fail=$((fail+1)); kill $GPID $XPID 2>/dev/null; wait 2>/dev/null; continue
    fi

    for p in $POINTS; do
        # Points are given against a 1280x720 reference, scaled into this window.
        px=$(( ${p%,*} * WIDTH / 1280 )); py=$(( ${p#*,} * HEIGHT / 720 ))
        before=$(n_lines)
        for _ in 1 2 3; do click "$px" "$py"; [ "$(n_lines)" -gt "$before" ] && break; done
        checks=$((checks+1))
        line=$(grep '^\[POINTER\]' "$LOG" | tail -1)
        if [ "$(n_lines)" -le "$before" ]; then
            echo "  FAIL dpi $DPI win ($px,$py): no [POINTER] line"; fail=$((fail+1)); continue
        fi
        verdict=$(echo "$line" | awk -v px="$px" -v py="$py" -v ww="$WIDTH" -v wh="$HEIGHT" -v tol="$TOL" '{
            for (i = 1; i <= NF; i++) { split($i, kv, "="); v[kv[1]] = kv[2] }
            split(v["got"], g, ","); split(v["screen"], s, "x")
            ex = px * s[1] / ww; ey = py * s[2] / wh
            gx = g[1] * v["ui"]; gy = g[2] * v["ui"]
            ok = (gx - ex <= tol && ex - gx <= tol && gy - ey <= tol && ey - gy <= tol)
            printf "%s expected (%.1f,%.1f) game (%.1f,%.1f)", ok ? "ok  " : "FAIL", ex, ey, gx, gy }')
        case "$verdict" in FAIL*) fail=$((fail+1));; esac
        echo "  ${verdict%% *} dpi $DPI win ($px,$py) ${WIDTH}x${HEIGHT} -> ${verdict#* }  $line"
    done
    kill $GPID 2>/dev/null; sleep 1; kill -9 $GPID 2>/dev/null
    kill $XPID 2>/dev/null; wait 2>/dev/null
    rm -f "$LOG"
done

rm -rf "$DATA"
echo "$checks click(s) checked, $fail failure(s)"
[ "$fail" -eq 0 ] && [ "$checks" -gt 0 ]
