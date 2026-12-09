#!/usr/bin/env bash
# A server that plays a long campaign without growing, crashing or slowing.
#
#   tests/campaign_soak_test.sh [build-dir] [turns]     (default 120 turns)
#
# A month of daily turns is thirty; two months is sixty. What breaks a server
# over that span is not one turn, it is what each turn LEAVES BEHIND: a list
# that only grows, a snapshot that gets bigger every turn until it no longer
# fits in a frame, a roster that remembers every passer-by. None of those show
# up in a test that plays three turns.
#
# So this plays `turns` turns as fast as the server can resolve them -- two
# players who submit the moment each turn opens, which makes the turn resolve
# immediately -- while strangers drop in to spectate and leave every few
# turns. It samples the server's memory as it goes and fails if:
#
#   - the server stops, or stops advancing;
#   - resident memory keeps climbing (last sample more than 25% and 150 MB over
#     the sample taken once the world was warm), or ever passes 256 MB -- half
#     of what a free container host allows;
#   - the world a late joiner is sent grows past what a relay will carry;
#   - the roster keeps every spectator who ever looked in.
#
# Default 120 turns is four months of a turn a day. Set more to go further.

set -u
. "$(dirname "$0")/campaign_lib.sh"
campaign_setup "${1:-$campaign_root/build}" campaignsoak
turns="${2:-120}"
campaign_config turn-seconds=60 auto.start-at-players=2 auto.start-min-players=2 \
    late-join='"spectate"'

echo "=== $turns turns, played as fast as they resolve ==="
start_server "$work/server.log" || { bad "the server opens a session"; tail -20 "$work/server.log"; exit 1; }
ok "the server opens a session"

client dev-alice --claim-index 0 --submit --seconds 100000 > "$work/alice.log" 2>&1 &
pids+=("$!")
wait_for_line "$work/alice.log" 'ROSTER me=[1-9]*' 100
client dev-bob --claim-index 1 --submit --seconds 100000 > "$work/bob.log" 2>&1 &
pids+=("$!")

samples=()
warm=0
last_turn=0
stall=0
drive_by=0
max_snapshot=0
max_projected=0   # the world's size per turn, scaled to $turns turns
max_peers=0
started=$(date +%s)
while :; do
    sleep 1
    if ! kill -0 "$server_pid" 2>/dev/null; then
        bad "the server is still running" "it exited at turn $last_turn"
        tail -20 "$work/server.log"
        break
    fi
    # Lines saying "turn <digits> resolved" anywhere.
    t="$(awk '{ s = $0
                while ((i = index(s, "turn ")) > 0) {
                    s = substr(s, i + 5); n = 0
                    while (n < length(s) && index("0123456789", substr(s, n + 1, 1))) n++
                    if (index(substr(s, n + 1), " resolved") == 1) { c++; next }
                } } END { print c + 0 }' "$work/server.log")"
    if [ "$t" = "$last_turn" ]; then
        stall=$((stall + 1))
        if [ "$stall" -ge 120 ]; then bad "turns keep advancing" "stuck at turn $t for 2 minutes"; break; fi
        continue
    fi
    stall=0
    last_turn="$t"

    # A stranger looks in every 10 turns and leaves again. Non-dev tokens get a
    # fresh pseudonym from the stand-in issuer every time: a new person.
    if [ $((t / 10)) -gt "$drive_by" ]; then
        drive_by=$((t / 10))
        client "visitor-$t" --seconds 30 --until SNAPSHOT > "$work/visitor.log" 2>&1
        b="$(lines_like 'SNAPSHOT turn=* bytes=*' "$work/visitor.log" | field bytes | tail -1)"
        bt="$(lines_like 'SNAPSHOT turn=* *' "$work/visitor.log" | field turn | tail -1)"
        [ -n "$b" ] && [ "$b" -gt "$max_snapshot" ] && max_snapshot="$b"
        # PER TURN PLAYED, NOT PER SAMPLE. The visitor waits up to 30 s for its
        # world while the two players keep resolving turns in well under a
        # second each, so on a slow runner a sample "at turn 20" can land at
        # turn 211 -- windows-arm64 did, and its 211-turn world was held to a
        # 60-turn line. The world grows by about the same 20 KB a turn on every
        # platform; that rate, over this test's own horizon, is the question.
        if [ -n "$b" ] && [ -n "$bt" ] && [ "$bt" -gt 0 ]; then
            proj=$(( b * turns / bt ))
            [ "$proj" -gt "$max_projected" ] && max_projected="$proj"
        fi
        rss="$(rss_mb "$server_pid")"
        samples+=("$t:$rss")
        [ "$warm" = 0 ] && [ "$t" -ge 20 ] && warm="$rss"
        size=$(( $(wc -c < "$save") / 1024 ))
        peers="$(value_after "peers=" < "$work/bob.log" | leading_digits | tail -1)"
        [ -n "$peers" ] && [ "$peers" -gt "$max_peers" ] && max_peers="$peers"
        printf '    turn %4d  rss %4s MB  save %6d KB  snapshot %7s B  roster %s\n' \
               "$t" "$rss" "$size" "${b:-?}" "${peers:-?}"
    fi
    [ "$t" -ge "$turns" ] && break
done
elapsed=$(( $(date +%s) - started ))

check "it played $turns turns" "[ '$last_turn' -ge '$turns' ]" "reached $last_turn"
# A free container host gives 512 MB. Since the map rasters are held compact
# (ProvinceMap::compact) a 1914 server sits near 100 MB; half the host is the
# line that must never be crossed, so a regression shows here, not as an
# out-of-memory kill in the third week of somebody's tournament.
peak=0
for sample in "${samples[@]}"; do v="${sample#*:}"; [ -n "$v" ] && [ "$v" -gt "$peak" ] && peak="$v"; done
final="$(rss_mb "$server_pid")"

# AN UNMEASURABLE NUMBER IS NOT A PASSING ONE. If rss_mb could not get a figure
# -- which is what happens where neither ps -o rss= nor PowerShell will answer
# for this process -- then `[ '' -le 256 ]` is a syntax error that the check
# would report as a failure about memory, and a default of 0 would report it as
# a triumph. Neither is true, so it is said plainly instead and counted as
# neither pass nor failure.
if [ -z "$final" ] || [ "$peak" = 0 ]; then
    printf '  %-64s %s\n' "resident size is not measurable here" "skip"
    printf '  %-64s %s\n' "  (rss_mb returned nothing; the two memory checks did not run)" ""
else
    # The cap is for the hosts a server is deployed on. macOS on Apple silicon
    # reports ~275 MB resident (CI) to ~320 MB (an M-series desktop) for the
    # same server that is ~110 MB on Linux, Windows and Intel macOS -- flat from
    # turn 10 to 60 on both, so it is the baseline, not growth, and the check
    # below still sees growth.
    cap=256
    [ "$(uname -s)-$(uname -m)" = Darwin-arm64 ] && cap=384
    check "it never used more than ${cap} MB (peak ${peak} MB)" "[ '$peak' -le $cap ]"
    check "memory did not keep climbing (warm ${warm} MB, now ${final} MB)" \
          "[ '$warm' -gt 0 ] && [ '$final' -le \$(( warm + warm / 4 + 150 )) ]"
fi
# The relay carries frames up to 8 MB; a world that outgrows it is a campaign
# nobody can join late. Half of that is the line a long game must stay under.
check "a late joiner's world stays well under the relay's 8 MB (${max_projected} B at $turns turns, largest seen $max_snapshot B)" \
      "[ '$max_projected' -gt 0 ] && [ '$max_projected' -lt 4194304 ]"
check "the roster did not keep every passer-by (max $max_peers)" \
      "[ '$max_peers' -le 40 ]"
check "no turn was reported unsaved" "! grep -qF 'appendTurn failed' '$work/server.log'"
echo "    $last_turn turns in ${elapsed}s"

od_stop_server "$server_pid" "$work/commands.txt"; wait "$server_pid"; rc=$?
check "and it still stops cleanly" "[ '$rc' -eq 0 ]" "exit $rc"

echo
if [ "$fail" = 0 ]; then echo "campaign soak: all checks passed"; else echo "campaign soak: FAILED"; fi
exit "$fail"
