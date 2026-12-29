#!/bin/sh
# Boot an RTEMS image of the server in QEMU and check that it played:
#
#   tools/rtems/smoke.sh <OpenDoctrinesServer image> [log] [timeout seconds]
#
# The image runs what it was built to run (OD_RTEMS_ARGS; by default three
# turns of 1939 with every country AI-driven) and prints over the serial
# console. QEMU's xlnx-zcu102 is the zynqmp_qemu board the image is built for.
# Passes when the simulation reached its last turn and main() returned 0.
set -u
img=$1
log=${2:-rtems-sim.log}
limit=${3:-1200}
: > "$log"
qemu-system-aarch64 -no-reboot -nographic -monitor none \
    -serial "file:$log" -machine xlnx-zcu102 -m 4096 -kernel "$img" </dev/null &
pid=$!
# macOS has no timeout(1): a watchdog instead.
( sleep "$limit"; kill "$pid" 2>/dev/null ) &
dog=$!
while kill -0 "$pid" 2>/dev/null; do
    if grep -F -q -e "OpenDoctrines: exit" -e "*** FATAL ***" "$log"; then
        sleep 2
        kill "$pid" 2>/dev/null
        break
    fi
    sleep 5
done
wait "$pid" 2>/dev/null
kill "$dog" 2>/dev/null
cat "$log"
grep -F -q "[SIM] turn " "$log" || { echo "RTEMS: no turn was played" >&2; exit 1; }
# The console ends its lines CR LF.
tr -d '\r' < "$log" | grep -F -x -q "OpenDoctrines: exit 0" || { echo "RTEMS: the server did not exit 0" >&2; exit 1; }
echo "RTEMS: PASS"
