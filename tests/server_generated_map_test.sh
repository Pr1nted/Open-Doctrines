#!/usr/bin/env bash
# A world the dedicated server GENERATES has its provinces.
#
#   tests/server_generated_map_test.sh [build-dir]
#
# The server links its own raylib (src/server/ServerRaylib*.cpp), and for a
# long time MemAlloc there was a stub that returned nullptr. Loading a shipped
# map never calls it, so every server test passed. The map generator does --
# ProvinceMap::loadFromPixels allocates through it -- so every world the server
# generated (--train-ai on a headless box, which is what it is for) came out
# with almost no province raster: 4 provinces in 300 had a neighbour, half the
# countries had nothing to play, and nobody could reach anybody.
#
# This generates one world through the server, plays a turn, and asks how much
# of it is connected. A generated world is mostly land provinces with
# neighbours, so the bar is low on purpose: at least half of the provinces that
# start owned must have a neighbour. Broken, it was about 2%.
#
# Sandboxed: training writes its model and its generated map, so the data
# directory is a copy, and nothing in the real data/ is touched.
set -u
root="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:-$root/build}"
srv="$build/OpenDoctrinesServer"
[ -x "$srv" ] || { echo "missing $srv -- build OpenDoctrinesServer"; exit 1; }

work="$build/server-generated-map"
rm -rf "$work" && mkdir -p "$work/data/ai" "$work/data/custom_maps" "$work/data/saves"
for e in "$root/data"/*; do
    b="$(basename "$e")"
    case "$b" in ai|custom_maps|saves|config.json|account.json|servers.json) continue ;; esac
    ln -s "$e" "$work/data/$b"
done
cp "$root/data/ai/model.bin" "$work/data/ai/model.bin"
echo '{"accountAgreed": true}' > "$work/data/config.json"

OD_EXILE=1 OD_EXILE_TRACE=1 "$srv" --train-ai 1 1 0 777 --data "$work/data/" \
    < /dev/null > "$work/server.log" 2>&1
rc=$?
line="$(grep -m1 -F 'EXILE-TRACE] turn 0:' "$work/server.log")"
if [ -z "$line" ]; then
    echo "  the server generated and played a world                         FAILED"
    # The exit status is the only witness when the log stops dead: on Windows
    # it ended after the [PLATFORM] lines with nothing else said (Dec 2026).
    echo "  (server exit status $rc; last lines of its log follow)"
    grep -avF '[PLATFORM]' "$work/server.log" | tail -30
    # Bash keeps only the low byte of a Windows exit code, and 127 there can be
    # 0xC000007F as easily as "not found". Ask once more for the whole of it.
    case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*)
        PYBIN="$("$root/tools/find_python.sh" 2>/dev/null || echo python)"
        OD_EXILE=1 "$PYBIN" -c 'import subprocess, sys
rc = subprocess.call(sys.argv[1:], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
print("  (full exit code: 0x%08X)" % (rc & 0xFFFFFFFF))' \
            "$srv" --train-ai 1 1 0 777 --data "$work/data/" ;;
    esac
    exit 1
fi
# The digits between <prefix> and <suffix>, at their last such pair on the line.
number_between() {   # <prefix> <suffix>
    P="$1" T="$2" awk '{ p = ENVIRON["P"]; t = ENVIRON["T"]; v = ""; ok = 0; from = 0
        while ((i = index(substr($0, from + 1), t)) > 0) {
            from += i; j = from
            while (j > 1 && index("0123456789", substr($0, j - 1, 1))) j--
            if (j > length(p) && substr($0, j - length(p), length(p)) == p) { v = substr($0, j, from - j); ok = 1 }
        }
        if (ok) print v }'
}
linked="$(echo "$line" | number_between ': ' ' provinces with neighbours')"
owned="$(echo "$line" | number_between ', ' ' homes')"
echo "  generated world: $linked provinces with neighbours, $owned owned at the start"
if [ -n "$linked" ] && [ -n "$owned" ] && [ "$owned" -gt 0 ] && [ $((linked * 2)) -ge "$owned" ]; then
    echo "  a generated world is connected                                   ok"
    rm -rf "$work"
    exit 0
fi
echo "  a generated world is connected                                   FAILED"
exit 1
