#!/usr/bin/env bash
# Population arithmetic over a long game, asserted every turn.
#
# AGENTS.md "Verify turn 5+ stability" had two halves. The crash half was
# settled by 25 simulated turns; the arithmetic half was not -- nothing
# asserted that a migration wave cannot overflow a province, drive one
# negative, corrupt the minority shares or create people out of nothing.
#
# This plays three of the shipped worlds on the dedicated server with
# OD_POP_AUDIT=1, which runs Game::auditPopulation after every turn (see
# Game_TurnLogic.cpp for the invariants), and fails on:
#
#   * any "[POPAUDIT] FAIL" line;
#   * a run that does not print its turn-N summary -- a run that never reached
#     the audit says nothing, and silence is not a pass;
#   * a server that exits non-zero.
#
# It also asks once, with Game::auditMonumentMoves, that a monument and the
# order to move it survive being saved, and that the turn carries it out.
#
# "[POPAUDIT] SURGE" lines (a province more than doubling in one turn) are
# counted and shown but do not fail: they are the refugee surge after a
# conquest, which is a designed rule.
#
#   tests/pop_audit_test.sh [build-dir] [turns]
set -u
root="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:-$root/build}"
turns="${2:-40}"

srv="$build/OpenDoctrinesServer"
[ -x "$srv" ] || srv="$build/Release/OpenDoctrinesServer.exe"
[ -x "$srv" ] || srv="$build/Release/OpenDoctrinesServer"
if [ ! -x "$srv" ]; then
    echo "  no dedicated server binary under $build -- skipping"
    exit 0
fi
model="$root/data/ai/model.bin"
if [ ! -f "$model" ]; then
    echo "  no data/ai/model.bin -- skipping"
    exit 0
fi
PYBIN="$("$root/tools/find_python.sh" 2>/dev/null || echo python3)"

# Turns are audited 0..turns-1, so the last summary is the multiple of ten below that.
want=$(( (turns - 1) / 10 * 10 ))
work="$build/popaudit"
mkdir -p "$work"
fail=0
for seat in 1914:FRA 1939:GER modern:CHN; do
    log="$work/${seat/:/_}.log"
    # OD_EVAL_MODEL makes the evaluation read-only: the shipped model is
    # loaded and never written back.
    OD_POP_AUDIT=1 OD_EVAL_MODEL="$model" OD_DATA_DIR="$root/data/" \
        "$PYBIN" "$root/tools/odlock.py" -- "$srv" --eval-ai 1 "$turns" 4242 2 \
        --scenarios --bench-seat "$seat" > "$log" 2>&1
    rc=$?
    fails=$(grep -ac '^\[POPAUDIT\] FAIL' "$log")
    surges=$(grep -ac '^\[POPAUDIT\] SURGE' "$log")
    last=$(grep -a "^\[POPAUDIT\] turn $want:" "$log" | tail -1)
    if [ "$rc" -ne 0 ]; then
        echo "  $seat: the server exited $rc  (log: $log)"; fail=1
    elif [ -z "$last" ]; then
        echo "  $seat: no turn-$want summary -- the audit did not run to the end  (log: $log)"; fail=1
    elif [ "$fails" -ne 0 ]; then
        echo "  $seat: $fails invariant failure(s):"
        grep -a '^\[POPAUDIT\] FAIL' "$log" | head -5 | sed 's/^/    /'
        fail=1
    elif ! grep -aq '^\[MONAUDIT\] ok' "$log"; then
        echo "  $seat: a monument's move order did not survive a save and a turn:"
        grep -a '^\[MONAUDIT\]' "$log" | head -2 | sed 's/^/    /'
        fail=1
    else
        echo "  $seat: $turns turns, every invariant held ($surges refugee surge(s))"
        echo "    $last"
    fi
done
exit $fail
