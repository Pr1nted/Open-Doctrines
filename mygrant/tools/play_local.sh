#!/bin/sh
# Start a local cross-play game: OD hosts (host plays Canada), the Mygrant
# bridge seats a GD5 client as the United States of America.
#
#   mygrant/tools/play_local.sh            start everything
#   mygrant/tools/play_local.sh stop       stop what this script started
#
# Logs: /tmp/od_host.log /tmp/bridge_gdmcl.log /tmp/gd5_client.log
# Needs the converted GD5 map bundle in /tmp/mygrant_gd5_map.

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
GD5_DIR=${GD5_DIR:-$ROOT/../bench-competitors/gd5-release}
GD5_PY=${GD5_PY:-$ROOT/../bench-competitors/gd5-venv/bin/python3}
HOST_COUNTRY=${HOST_COUNTRY:-2}      # OD country id for the OD player: Canada
GD5_COUNTRY=${GD5_COUNTRY:-USA}      # ISO code for the GD5 player

PIDS=/tmp/mygrant_play_local.pids

# Only what this script started, by pid: a name pattern would also hit an OD
# or GD5 someone is playing in another window.
stop() {
    if [ -f "$PIDS" ]; then
        for p in $(cat "$PIDS"); do kill "$p" 2>/dev/null; done
        rm -f "$PIDS"
    fi
}

[ "$1" = stop ] && { stop; exit 0; }
stop; sleep 3
cd "$ROOT" || exit 1

python3 -I mygrant/tools/make_nation_map.py || exit 1
# The GD5 client's world: Dragoman's map plus cores, research and stocks from OD's
# data. The OD host sends armies and ships itself, so the bundle carries none.
python3 mygrant/tools/make_gd5_match.py --gd5 "$GD5_DIR" --no-units --out /tmp/mygrant_gd5_match_od || exit 1
export MYGRANT_GD5_MAP_DIR=/tmp/mygrant_gd5_match_od

OD_MP_HOST=27015 OD_MP_COUNTRY=$HOST_COUNTRY OD_MP_WAIT=1 \
    nohup ./cmake-build-debug/OpenDoctrines.app/Contents/MacOS/OpenDoctrines \
    > /tmp/od_host.log 2>&1 < /dev/null &
echo $! >> "$PIDS"

# The OD log is block-buffered; the port opening is the reliable signal.
i=0
while ! lsof -nP -iTCP:27015 -sTCP:LISTEN >/dev/null 2>&1; do
    i=$((i + 1)); [ $i -gt 120 ] && { echo "OD never listened"; exit 1; }
    sleep 2
done
sleep 20   # let the world finish loading and the lobby open

MYGRANT_COUNTRY=$GD5_COUNTRY nohup ./mygrant/build/odmcl gdmcl \
    --od-host localhost --od-port 27015 > /tmp/bridge_gdmcl.log 2>&1 < /dev/null &
echo $! >> "$PIDS"
i=0
until grep -qF "Certificate fingerprint" /tmp/bridge_gdmcl.log 2>/dev/null; do
    i=$((i + 1)); [ $i -gt 60 ] && { echo "bridge never listened"; exit 1; }
    sleep 1
done
# The fingerprint is logged before the socket accepts; GD5 does not retry.
i=0
while ! lsof -nP -iTCP:38475 -sTCP:LISTEN >/dev/null 2>&1; do
    i=$((i + 1)); [ $i -gt 30 ] && { echo "bridge port never opened"; exit 1; }
    sleep 1
done
sleep 2
FP=$(grep -F "Certificate fingerprint:" /tmp/bridge_gdmcl.log | awk '{print $NF}')
JSON="{\"v\":1,\"host\":\"127.0.0.1\",\"port\":38475,\"session\":\"mygrant-bridge\",\"fingerprint\":\"$FP\"}"
INVITE="gd5rt:$(printf '%s' "$JSON" | python3 -I -c "import sys,base64; print(base64.urlsafe_b64encode(sys.stdin.buffer.read()).decode())")"

[ -n "$NO_GD5" ] && { echo "started without GD5; bridge fingerprint in /tmp/bridge_gdmcl.log"; exit 0; }
cd "$GD5_DIR" || exit 1
GD5_AUTO_INVITE="$INVITE" nohup "$GD5_PY" main.py > /tmp/gd5_client.log 2>&1 < /dev/null &
echo $! >> "$PIDS"
echo "started; GD5 pid $!"
