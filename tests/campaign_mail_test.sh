#!/usr/bin/env bash
# Letters cross the network, and the host's language model answers them.
#
#   tests/campaign_mail_test.sh [build-dir]
#
# WHAT IT PROVES
#
# Mail used to stay on the machine that wrote it, and a dedicated server never
# switched its language model on, so in a hosted game nobody could write to
# anybody. This runs the real OpenDoctrinesServer on the Modern Day map with a
# stand-in model (tests/mock_issuer.mjs answers /v1/chat/completions with one
# fixed sentence) and requires that:
#
#   1. players are told the host's model answers;
#   2. a letter from one player reaches the other, and only after the turn;
#   3. a letter to a country nobody holds reaches the model, and the model's
#      reply comes back to the writer, marked as the model's;
#   4. the model never speaks for a country a PERSON holds -- Bob is written to
#      and must not answer by machine;
#   5. a late joiner's world carries nobody's letters;
#   6. a player who reconnects gets their own correspondence back;
#   7. a model slower than a turn is asked ONCE per letter, not once per turn
#      until it answers -- which piled 45 requests onto one small model.
#
# Local only: the stand-in issuer and model, no account, no network.

set -u
# Slower than a turn here (each resolves in a few seconds once both players
# have submitted), as a model on a CPU is.
export MOCK_LLM_DELAY_MS=20000
# And rate-limited at first, as a free API is: two 429s before it answers.
export MOCK_LLM_429_FIRST=2
# And the main model's DAILY allowance already spent: the fallback must answer.
export MOCK_LLM_DAILY_SPENT=test-model
. "$(dirname "$0")/campaign_lib.sh"
campaign_setup "${1:-$campaign_root/build}" campaignmail
campaign_config map='"map"' turn-seconds=25 resume-grace-seconds=5 \
    auto.start-at-players=2 auto.start-min-players=2

# The server's own game config, where the language model is switched on.
python3 - "$work/data/config.json" "$issuer" <<'EOF'
import json, sys
p, issuer = sys.argv[1], sys.argv[2]
c = json.load(open(p))
c.update({"llmEnabled": True, "llmEndpoint": issuer + "/v1", "llmModel": "test-model",
          "llmFallbackModels": "test-model-2, test-model-3"})
json.dump(c, open(p, "w"))
EOF

echo "=== letters between players, and to the host's model ==="
start_server "$work/server.log" || { bad "the server opens a session"; tail -20 "$work/server.log"; exit 1; }
ok "the server opens a session"
check "the server says its model answers" \
      "grep -qF 'language model: test-model' '$work/server.log'" "$(grep -Fi 'language model' "$work/server.log")"

secret="Alice writes privately to a neighbour nobody plays"
client dev-alice --claim-index 0 --mail-to-index 5 --mail-body "$secret" \
       --submit --submit-after 2 --seconds 180 --until BOTMAIL > "$work/alice.log" 2>&1 &
alice_pid=$!; pids+=("$alice_pid")
wait_for_line "$work/alice.log" 'ROSTER me=[1-9]*' 100
client dev-bob --claim-index 1 --mail-to-index 0 --mail-body "Bob to Alice: hello, neighbour" \
       --submit --submit-after 2 --seconds 240 > "$work/bob.log" 2>&1 &
bob_pid=$!; pids+=("$bob_pid")

wait "$alice_pid"
sleep 3   # anything the model would wrongly have said as Bob arrives with Alice's reply
kill "$bob_pid" 2>/dev/null; wait "$bob_pid" 2>/dev/null

alice_cid="$(lines_like 'ROSTER me=[1-9]*' "$work/alice.log" | head -1 | field me)"
bob_cid="$(lines_like 'ROSTER me=[1-9]*' "$work/bob.log" | head -1 | field me)"
ai_cid="$(lines_like 'MAILSENT to=*' "$work/alice.log" | head -1 | field to)"
check "both hold a country, and Alice wrote to a third" \
      "[ -n '$alice_cid' ] && [ -n '$bob_cid' ] && [ -n '$ai_cid' ] && [ '$ai_cid' != '$bob_cid' ]" \
      "alice=$alice_cid bob=$bob_cid ai=$ai_cid"
check "players are told the host's model answers" "has_line 'SESSION llm=1*' '$work/alice.log'"
check "Bob's letter reaches Alice" \
      "has_line 'MAIL from=$bob_cid to=$alice_cid history=0 status=1 body=Bob to Alice*' '$work/alice.log'" \
      "$(lines_like 'MAIL*' "$work/alice.log")"
check "and not before the turn it was posted on" \
      "awk -v m='MAIL from=$bob_cid' 'index(\$0, \"DELTA\") == 1 { d = 1 } index(\$0, m) == 1 { exit !d }' '$work/alice.log'"
curl -s "$issuer/llm-stats" > "$work/llm-stats.json"
check "Alice's letter reached the host's model" \
      "grep -qF 'Alice writes privately' '$work/llm-stats.json'" "$(head -c 300 "$work/llm-stats.json")"
check "a rate-limited model is waited for, not given up on" \
      "python3 -c \"import json,sys; d=json.load(open('$work/llm-stats.json')); sys.exit(d['refused'] != 2)\" && grep -qF 'is rate-limited; asking again in' '$work/server.log'" \
      "$(python3 -c "import json; print('refused:', json.load(open('$work/llm-stats.json')).get('refused'))")"
check "a model whose day is spent hands the letter to the next" \
      "python3 -c \"import json,sys; d=json.load(open('$work/llm-stats.json')); sys.exit(not (d['dailyRefused'] >= 1 and d['answeredBy'] and set(d['answeredBy']) == {'test-model-2'}))\" && has_line '*test-model has used its daily allowance*trying test-model-2*' '$work/server.log'" \
      "$(python3 -c "import json; d=json.load(open('$work/llm-stats.json')); print('daily refusals:', d.get('dailyRefused'), 'answered by:', d.get('answeredBy'))")"
check "one letter, one request, however many turns it took" \
      "python3 -c \"import json,sys; sys.exit(json.load(open('$work/llm-stats.json'))['requests'] != 1)\"" \
      "$(python3 -c "import json; print('requests:', json.load(open('$work/llm-stats.json'))['requests'])")"
check "and its reply came back to her, as the model's" \
      "has_line 'BOTMAIL from=$ai_cid to=$alice_cid history=0 status=1 body=Our ministry*' '$work/alice.log'" \
      "$(awk 'index($0, "MAIL") == 1 || index($0, "BOTMAIL") == 1' "$work/alice.log")"
check "the model never answered as Bob, whom a person plays" \
      "! has_line 'BOTMAIL from=$alice_cid*' '$work/bob.log' && ! has_line 'BOTMAIL from=$bob_cid*' '$work/alice.log'" \
      "$(grep -F BOTMAIL "$work/bob.log" "$work/alice.log")"
check "nor as Alice, whom Bob wrote to" "! has_line 'BOTMAIL*' '$work/bob.log'" "$(grep -F BOTMAIL "$work/bob.log")"

echo "=== who else sees it ==="
client dev-carol --secret "$secret" --seconds 30 --until SNAPSHOT > "$work/carol.log" 2>&1
check "a late joiner is sent the world" "has_line 'SNAPSHOT*' '$work/carol.log'" "$(tail -3 "$work/carol.log")"
check "and nobody's letters in it" "has_line 'SNAPSHOT * secret=0*' '$work/carol.log'" \
      "$(grep -F SNAPSHOT "$work/carol.log")"
check "nor any letter of anybody's" "! has_line 'MAIL*' '$work/carol.log' && ! has_line 'BOTMAIL*' '$work/carol.log'"

client dev-alice --seconds 30 --until BOTMAIL > "$work/alice2.log" 2>&1
check "Alice reconnecting gets her correspondence back" \
      "has_line 'MAILRESET*' '$work/alice2.log' && has_line 'MAIL from=$alice_cid to=$ai_cid history=1 *body=$secret*' '$work/alice2.log'" \
      "$(grep -F 'MAIL' "$work/alice2.log")"
check "with the model's reply in it" \
      "has_line 'BOTMAIL from=$ai_cid to=$alice_cid history=1*' '$work/alice2.log'"

echo "=== the post survives the server stopping ==="
# A free host restarts whenever it likes. The world was saved at the last turn,
# BEFORE that turn's letters were delivered and answered -- so this is what
# used to come back empty.
kill -TERM "$server_pid"; wait "$server_pid"
start_server "$work/restart1.log" || { bad "the server comes back"; tail -20 "$work/restart1.log"; }
check "the post is read back on resume" "has_line '*restored [1-9]* letter(s)*' '$work/restart1.log'" \
      "$(grep -Fi 'letter' "$work/restart1.log" | tail -2)"
client dev-alice --seconds 30 --until BOTMAIL > "$work/alice3.log" 2>&1
check "after a clean stop, Alice still has her letter and the reply" \
      "has_line 'MAIL from=$alice_cid to=$ai_cid history=1 *body=$secret*' '$work/alice3.log' && has_line 'BOTMAIL from=$ai_cid to=$alice_cid history=1*' '$work/alice3.log'" \
      "$(grep -F 'MAIL' "$work/alice3.log")"
check "and Bob his" "client dev-bob --seconds 30 --until 'MAIL from=$bob_cid' 2>&1 | has_line 'MAIL from=$bob_cid to=$alice_cid history=1*'"
# A crash: no shutdown path runs at all. What is on disk is what the last
# few seconds' saving left.
sleep 6
kill -9 "$server_pid"; wait "$server_pid" 2>/dev/null
start_server "$work/restart2.log" || { bad "the server comes back after SIGKILL"; tail -20 "$work/restart2.log"; }
client dev-alice --seconds 30 --until BOTMAIL > "$work/alice4.log" 2>&1
check "after a crash too" "has_line 'BOTMAIL from=$ai_cid to=$alice_cid history=1*' '$work/alice4.log'" \
      "$(grep -F 'MAIL' "$work/alice4.log")"
check "and the post file stays out of the snapshot's way: still nobody else's letters" \
      "client dev-carol --secret '$secret' --seconds 30 --until SNAPSHOT 2>&1 | has_line 'SNAPSHOT * secret=0*'"

kill -TERM "$server_pid"; wait "$server_pid"
echo
if [ "$fail" = 0 ]; then echo "campaign mail: all checks passed"; else echo "campaign mail: FAILED"; fi
exit "$fail"
