#!/usr/bin/env bash
# A hosted game's players see the game the server is playing, and only the
# countries nobody plays are played by the server's AI.
#
#   tests/campaign_turnstate_test.sh [build-dir]
#
# WHAT IT PROVES
#
#   1. Every turn, after its delta, each player is sent the state a delta does
#      not carry (NetMsg::TurnState): relations, identities, the rebel states.
#      Before it, a war declared on turn 2 never reached anybody's Relations
#      screen, and rebel states arrived as "Rebel State N" with no flag.
#   2. That state carries no letters -- they are private.
#   3. A war the server declares is in the next state players are sent.
#   4. Rebel states arrive named and flagged.
#   5. A late joiner gets the same state with their snapshot.
#   6. A seated player who SUBMITS is not played by the AI. A dedicated server
#      holds no country, so "skip the player" skipped nobody and the AI took
#      every human's whole turn on top of their orders -- declared their wars,
#      sent their orders. The AI moves a country's research budget on almost
#      every turn it plays, so alice's must never move.
#   7. And a seated player who does NOT submit still is, under "absent: AI":
#      carol's budget must move. Without this the check in 6 could pass on a
#      server whose AI plays nobody at all.
#
# Local only: the stand-in issuer, no account, no network.

set -u
. "$(dirname "$0")/campaign_lib.sh"
campaign_setup "${1:-$campaign_root/build}" campaignturnstate
campaign_config map='"map"' turn-seconds=12 auto.start-at-players=3 auto.start-min-players=3

start_server "$work/server.log" || { bad "the server opens"; tail -20 "$work/server.log"; exit 1; }
ok "the server opens"

turns=6
alog="$work/alice.log" clog="$work/carol.log" blog="$work/bob.log"
client dev-alice --claim-index 0 --submit --submit-after 1 --seconds 400 \
       --until "TURNSTATE turn=$turns" > "$alog" 2>&1 &
a=$!; pids+=("$a")
client dev-carol --claim-index 1 --seconds 400 --until "TURNSTATE turn=$turns" > "$clog" 2>&1 &
c=$!; pids+=("$c")
# Dave never submits either, but has said "leave me idle if I miss a turn".
dlog="$work/dave.log"
client dev-dave --claim-index 2 --away-idle --seconds 400 --until "TURNSTATE turn=$turns" > "$dlog" 2>&1 &
d=$!; pids+=("$d")

# Bob arrives mid-game, as a spectator, once a few turns have been played.
wait_for_line "$alog" 'TURNSTATE turn=3*' 2400 "$a"
client dev-bob --seconds 60 --until "TURNSTATE" > "$blog" 2>&1
wait "$a" "$c" "$d" 2>/dev/null

echo "=== every turn, the state with it ==="
deltas="$(count_lines 'DELTA*' "$alog")"
# Turn 0's came with the world at the start; every turn after has its own.
states="$(count_lines 'TURNSTATE turn=[1-9]*' "$alog")"
check "alice played $turns turns" "[ '$deltas' -ge $turns ]" "deltas=$deltas: $(tail -3 "$alog")"
check "a state followed every turn" "[ '$states' = '$deltas' ]" "deltas=$deltas states=$states"
check "no letters in any state" "! lines_like 'TURNSTATE*' '$alog' '$clog' '$blog' | grep -qF 'mail=1'"
U='[ABCDEFGHIJKLMNOPQRSTUVWXYZ]'   # spelled out: [A-Z] follows the locale's collation
check "the map's starting wars came with the world" "has_line 'TURNSTATE turn=0 *wars=$U$U$U-$U$U$U*' '$alog'" \
      "$(lines_like 'TURNSTATE turn=0 *' "$alog")"

# A war the server declared during turn k must be in the state for turn k.
python3 - "$work/server.log" "$alog" <<'PY' > "$work/declared.txt"
import sys
log, alog = sys.argv[1], sys.argv[2]

def run(s, i, ok):
    """The end of the run of characters from i on that satisfy ok."""
    while i < len(s) and ok(s[i]):
        i += 1
    return i

def word(c):
    return c.isalnum() or c == "_"

def resolved_turn(line):          # "... turn <n> resolved ..." -> n
    i = line.find("turn ")
    while i >= 0:
        e = run(line, i + 5, str.isdecimal)
        if e > i + 5 and line.startswith(" resolved", e):
            return int(line[i + 5:e])
        i = line.find("turn ", i + 1)
    return None

def war_declared(line):           # "[WAR] A declares war on B..." -> (A, B)
    if not line.startswith("[WAR] "):
        return None
    e = run(line, 6, word)
    if e == 6 or not line.startswith(" declares war on ", e):
        return None
    b = e + len(" declares war on ")
    f = run(line, b, word)
    return (line[6:e], line[b:f]) if f > b else None

def turn_state(line):             # "TURNSTATE turn=<n> ... wars=W riso=R..." -> (n, W, R)
    if not line.startswith("TURNSTATE turn="):
        return None
    e = run(line, 15, str.isdecimal)
    if e == 15 or line[e:e + 1] != " ":
        return None
    nonspace = lambda c: not c.isspace()
    w = line.rfind("wars=")
    while w > e:                  # the last wars= that a riso= follows
        we = run(line, w + 5, nonspace)
        if line.startswith(" riso=", we):
            return (int(line[15:e]), line[w + 5:we], line[we + 6:run(line, we + 6, nonspace)])
        w = line.rfind("wars=", 0, w)
    return None

turn, found = 1, []
for line in open(log, errors="replace"):
    t = resolved_turn(line)
    if t is not None: turn = t + 1; continue
    m = war_declared(line)
    if m: found.append((turn, "-".join(sorted(m))))
states = {}
for line in open(alog):
    m = turn_state(line)
    if m: states[m[0]] = (set(m[1].split(",")), set(m[2].split(",")))
# A war on a rebel state that was crushed in the same turn ended with it, and
# rightly is not there: only wars whose rebel side still exists are owed.
def rebel_id(s):                  # R followed by digits only
    return len(s) > 1 and s[0] == "R" and s[1:].isdecimal()
def alive(t, w):
    return all(not rebel_id(s) or s in states[t][1] for s in w.split("-"))
checked = [(t, w) for t, w in found if t in states and alive(t, w)]
missing = [(t, w) for t, w in checked if w not in states[t][0]]
print(len(checked), len(missing), " ".join("%d:%s" % x for x in missing[:5]))
PY
read -r nwars nmissing why < "$work/declared.txt"
check "the server declared wars to check against" "[ '$nwars' -gt 0 ]"
check "every war it declared reached the players ($nwars)" "[ '$nmissing' = 0 ]" "missing: $why"

echo "=== rebel states ==="
last="$(lines_like 'TURNSTATE*' "$alog" | tail -1)"
rebels="$(printf '%s' "$last" | field rebels)"
named="$(printf '%s' "$last" | field named)"
if [ "${rebels:-0}" -gt 0 ]; then
    check "every rebel state arrives named and flagged ($rebels)" "[ '$named' = '$rebels' ]" "$last"
else
    echo "  (no rebellion in $turns turns on this seed; naming not checked)"
fi

echo "=== a late joiner ==="
check "bob got the world" "has_line 'SNAPSHOT*' '$blog'" "$(tail -3 "$blog")"
check "and the state with it" "has_line 'TURNSTATE*' '$blog'" "$(tail -3 "$blog")"

echo "=== who the AI plays ==="
amine="$(lines_like 'TURNSTATE*' "$alog" | field my | sort -u)"
cmine="$(lines_like 'TURNSTATE*' "$clog" | field my | sort -u)"
check "alice and carol each hold a country" "[ -n '$amine' ] && [ '$amine' != 0 ] && [ -n '$cmine' ] && [ '$cmine' != 0 ]" \
      "alice=$amine carol=$cmine"
# " alloc=X active=Y" from each state in a log: this seat's research, as sent.
research_of() {
    lines_like 'TURNSTATE*' "$1" | awk '{
        at = 0; from = 0
        while ((i = index(substr($0, from + 1), " alloc=")) > 0) { at = from + i; from = at }
        if (!at) next
        r = substr($0, at + 7); sp = index(r, " "); if (!sp) next
        alloc = substr(r, 1, sp - 1); r = substr(r, sp)
        if (index(r, " active=") != 1) next
        r = substr(r, 9); sp = index(r, " "); if (sp) r = substr(r, 1, sp - 1)
        print " alloc=" alloc " active=" r
    }'
}
aseen="$(research_of "$alog" | sort -u | wc -l | tr -d ' ')"
cseen="$(research_of "$clog" | sort -u | wc -l | tr -d ' ')"
check "alice submitted, so the AI never touched her research" "[ '$aseen' = 1 ]" \
      "$(research_of "$alog" | sort -u | tr '\n' '|')"
check "carol did not, so the AI played her (absent: AI)" "[ '$cseen' -gt 1 ]" \
      "$(research_of "$clog" | sort -u | tr '\n' '|')"
dseen="$(research_of "$dlog" | sort -u | wc -l | tr -d ' ')"
check "dave did not either, but asked to be left idle -- and was" "[ '$dseen' = 1 ]" \
      "$(research_of "$dlog" | sort -u | tr '\n' '|')"

# Money lives on the country record, which no delta carried: a player's own
# treasury sat at its join-time value for the whole game.
moneys="$(lines_like 'TURNSTATE turn=[1-9]*' "$alog" | field money | sort -u | wc -l | tr -d ' ')"
check "alice's treasury reaches her, and moves with the turns" "[ '$moneys' -gt 1 ]" \
      "$(lines_like 'TURNSTATE*' "$alog" | field money | awk '{ print " money=" $0 }' | tr '\n' ' ')"

kill -TERM "$server_pid"; wait "$server_pid" 2>/dev/null
echo
if [ "$fail" = 0 ]; then echo "campaign turnstate: all checks passed"; else echo "campaign turnstate: FAILED"; fi
exit "$fail"
