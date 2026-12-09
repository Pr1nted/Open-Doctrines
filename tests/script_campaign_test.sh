#!/usr/bin/env bash
# The campaign statements of OD/MapEngine/6, end to end.
#
# tests/data/script_campaign.txt goes into a copy of the Modern Day map with a
# one-question dialogue beside it, and runs in the dedicated server. Headless,
# so the dialogue answers itself with its first option -- which is the
# behaviour under test there, along with objectives, meters, pay, truce, cede
# and peace with terms. Fails on any FAIL, any script error, or a script that
# did not reach its final "done".
#
#   tests/script_campaign_test.sh [build-dir]
set -u
root="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:-$root/build}"
build="$(cd "$build" 2>/dev/null && pwd || echo "$build")"

srv="$build/OpenDoctrinesServer"
[ -x "$srv" ] || srv="$build/Release/OpenDoctrinesServer.exe"
[ -x "$srv" ] || srv="$build/Release/OpenDoctrinesServer"
if [ ! -x "$srv" ]; then
    echo "  no dedicated server binary under $build -- skipping"
    exit 0
fi
if [ ! -e "$root/data/STDmaps/map.odmap" ]; then
    echo "  no map.odmap under $root/data/STDmaps -- skipping"
    exit 0
fi
PYBIN="$("$root/tools/find_python.sh" 2>/dev/null || echo python3)"

work="$build/scriptcampaign"
rm -rf "$work" && mkdir -p "$work/data/saves" "$work/data/STDmaps"
for entry in "$root/data"/*; do
    name="$(basename "$entry")"
    case "$name" in saves|STDmaps) continue ;; esac
    ln -s "$entry" "$work/data/$name" 2>/dev/null || true
done

"$PYBIN" - "$root" "$work/data/STDmaps/script_campaign.odmap" <<'PY'
import sys, zipfile, json
root, out = sys.argv[1], sys.argv[2]
script = open(f"{root}/tests/data/script_campaign.txt", encoding="utf-8").read()
talks = """@Envoy
Our terms are simple.
> Refuse them -> refuse
> Give up the east -> cede
> Promise neutrality -> neutral
"""
with zipfile.ZipFile(f"{root}/data/STDmaps/map.odmap") as zin, \
     zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zout:
    for item in zin.infolist():
        if item.filename.startswith("scripts/") and item.filename != "scripts/":
            continue
        data = zin.read(item.filename)
        if item.filename == "metadata.json":
            meta = json.loads(data)
            meta["has_scripts"] = True
            data = json.dumps(meta).encode()
        zout.writestr(item, data)
    zout.writestr("scripts/script_campaign.txt", script)
    zout.writestr("dialog/en/talks.oddlg", talks)
PY

out="$work/server.log"
"$srv" --data "$work/data" --map script_campaign --check > "$out" 2>&1
status=$?
if [ "$status" -ge 128 ]; then
    echo "  FAIL  the server was killed (status $status)"
    tail -20 "$out"
    exit 1
fi

fail=0
# script_line(s, name): s is "[SCRIPT] <name>: ..." or "[SCRIPT] <name> [tag]: ...",
# the tag holding no "]". Leaves what follows the ": " in R.
SCRIPT_AWK='
function script_line(s, name,    t, j) {
    t = "[SCRIPT] " name
    if (index(s, t) != 1) return 0
    s = substr(s, length(t) + 1)
    if (substr(s, 1, 2) == " [") {
        j = index(substr(s, 3), "]")
        if (j > 0 && substr(s, 3 + j, 2) == ": ") { R = substr(s, 5 + j); return 1 }
    }
    if (substr(s, 1, 2) == ": ") { R = substr(s, 3); return 1 }
    return 0
}'
oks=$(awk "$SCRIPT_AWK"' script_line($0, "script_campaign") && index(R, "ok") == 1 { n++ } END { print n + 0 }' "$out")
awk "$SCRIPT_AWK"' script_line($0, "script_campaign") { print "  " R }' "$out"
if awk "$SCRIPT_AWK"' script_line($0, "script_campaign") && index(R, "FAIL") == 1 { f = 1 } END { exit !f }' "$out"; then fail=1; fi
if awk 'index($0, "[SCRIPT] Failed to load") == 1 || index($0, "[SCRIPT] Error in") == 1 { f = 1 } END { exit !f }' "$out"; then
    echo "  FAIL  the script reported errors:"
    awk 'index($0, "[SCRIPT] Failed to load") == 1 || index($0, "[SCRIPT] Error in") == 1' "$out" | awk '{print "        " $0}'
    fail=1
fi
if ! grep -Fqx '[SCRIPT] script_campaign: done' "$out"; then
    echo "  FAIL  the script did not run to the end"
    tail -15 "$out"
    fail=1
fi
for want in "ok a task spawned before a wait still runs" "ok a jump inside an if leaves at once" "ok a stop inside an if"; do
    if ! awk -v want="$want" "$SCRIPT_AWK"' script_line($0, "script_campaign") && index(R, want) == 1 { f = 1 } END { exit !f }' "$out"; then echo "  FAIL  missing: $want"; fail=1; fi
done
if ! awk "$SCRIPT_AWK"' script_line($0, "script_campaign") && index(R, "ok a task spawned before a wait still runs") == 1 { f = 1 } END { exit !f }' "$out"; then
    echo "  FAIL  a task spawned by a flow that then waits never ran"
    fail=1
fi
echo "  $oks checks passed"

# ── A campaign survives a save ──
#
# Three turns through the game binary (the server cannot play turns on a given
# map), then the save is reopened in the server. The script parks on a wait,
# moves on at turn 2 and parks again; reopened, it must come back parked at
# the SECOND wait with its variable, not re-run to the first. Needs a window,
# so it is skipped where the game binary cannot open one.
game="$build/OpenDoctrines.app/Contents/MacOS/OpenDoctrines"
[ -x "$game" ] || game="$build/OpenDoctrines"
if [ ! -x "$game" ]; then
    echo "  no game binary -- the save round trip is skipped"
    exit $fail
fi
"$PYBIN" - "$root" "$work/data/STDmaps/campaign_save.odmap" <<'PY'
import sys, zipfile, json
root, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(f"{root}/data/STDmaps/map.odmap") as z:
    provs = json.loads(z.read("provinces.json"))
mex = min(int(k) for k, v in provs.items() if v.get("iso_a3") == "MEX")
script = f"""#OD/MapEngine/6
secede {mex} as TST "Testland" in peace
neutral MEX
aid USA CAN 1 turns 50
objective survive "Survive two turns"
meter time "Turns left" 2 2
set var.stage = 1
wait 2 turns
set var.stage = 2
meter time 0
objective survive done
waitUntil map.turn >= 99
print "never"
"""
with zipfile.ZipFile(f"{root}/data/STDmaps/map.odmap") as zin, \
     zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zout:
    for item in zin.infolist():
        if item.filename.startswith("scripts/") and item.filename != "scripts/":
            continue
        data = zin.read(item.filename)
        if item.filename == "metadata.json":
            meta = json.loads(data)
            meta["has_scripts"] = True
            data = json.dumps(meta).encode()
        zout.writestr(item, data)
    zout.writestr("scripts/campaign_save.txt", script)
PY
rm -f "$work/data/saves/CampaignSave.odsv"
( cd "$work" && OD_DATA_DIR="$work/data/" "$game" --simulate "$work/data/STDmaps/campaign_save.odmap" 3 CampaignSave ) \
    > "$work/sim.log" 2>&1
save="$work/data/saves/CampaignSave.odsv"
if [ ! -f "$save" ]; then
    if awk 'index($0, "[SIM]") == 1 { f = 1 } END { exit !f }' "$work/sim.log"; then
        echo "  FAIL  the simulation made no save"; tail -10 "$work/sim.log"; exit 1
    fi
    echo "  the game binary could not run here -- the save round trip is skipped"
    exit $fail
fi
if "$PYBIN" - "$save" <<'PY'
import sys, zipfile, json
j = json.loads(zipfile.ZipFile(sys.argv[1]).read("state.json"))
c, s = j.get("campaign", {}), j.get("script", {})
ok = (c.get("objectives", [{}])[0].get("state") == 1
      and c.get("meters", [{}])[0].get("value") == 0
      and s.get("globals", {}).get("stage") == {"i": 2}
      and [f.get("text") for f in s.get("suspended", [])] == ["waitUntil map.turn >= 99"]
      and c.get("aid", [{}])[0].get("amount") == 1
      and len(c.get("neutral", [])) == 1
      and "TST" in zipfile.ZipFile(sys.argv[1]).read("rebels.json").decode())
sys.exit(0 if ok else 1)
PY
then echo "  ok the save holds the campaign, its standing terms, and where its script had got to"
else echo "  FAIL  the save's campaign state is wrong"; fail=1
fi
"$srv" --data "$work/data" --load "$save" --check > "$work/load.log" 2>&1
# The re-run at load executes turn 0 again -- the secession included -- before
# the save's own state replaces it. It must not trip over its own country.
if awk 'index($0, "[SCRIPT] Failed to load") == 1 || index($0, "[SCRIPT] Error in") == 1 { f = 1 } END { exit !f }' "$work/load.log"; then
    echo "  FAIL  reopening the save reported script errors:"
    awk 'index($0, "[SCRIPT] Failed to load") == 1 || index($0, "[SCRIPT] Error in") == 1' "$work/load.log" | awk '{print "        " $0}'
    fail=1
fi
if grep -Fqx '[SCRIPT] restored 1 waiting flow(s), 1 variable(s)' "$work/load.log"; then
    echo "  ok reopened, the script resumes where it was"
else
    echo "  FAIL  reopened, the script did not resume where it was"
    grep -F SCRIPT "$work/load.log" | awk '{print "        " $0}'
    fail=1
fi
exit $fail
