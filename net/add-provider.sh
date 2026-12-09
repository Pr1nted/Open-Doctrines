#!/usr/bin/env bash
#
# Add a sign-in provider to the deployed account service.
#
#   ./add-provider.sh github
#   ./add-provider.sh google
#   ./add-provider.sh discord
#
# Prompts for the client id and secret, uploads both, then WAITS UNTIL THE
# SERVICE ACTUALLY OFFERS THE PROVIDER. That last part is the point: two
# `wrangler secret put` calls succeed whether or not the values are right, and
# without this you would find out at the consent screen instead.
#
# The secret is read with `read -s` and piped, so it never reaches your shell
# history nor a command line that `ps` could show.

set -euo pipefail
cd "$(dirname "$0")"

bold() { printf '\033[1m%s\033[0m\n' "$1"; }
info() { printf '  %s\n' "$1"; }
warn() { printf '\033[33m  %s\033[0m\n' "$1"; }
die()  { printf '\033[31mError: %s\033[0m\n' "$1" >&2; exit 1; }

PROVIDER="${1:-}"
case "$PROVIDER" in
    google|discord|github|itch) ;;
    *) die "usage: ./add-provider.sh google|discord|github|itch" ;;
esac
UPPER="$(printf '%s' "$PROVIDER" | tr '[:lower:]' '[:upper:]')"

wrangler() { npx --no-install wrangler "$@"; }

# The string in `key = "value"` lines: from the quote after the last "=" that
# one opens, to the last quote, and whatever follows that. A line with no such
# pair is passed through whole.
toml_value() {
    awk '{
        s = $0; at = 0
        for (p = 1; p <= length(s); p++) if (substr(s, p, 1) == "=") {
            q = p + 1; while (substr(s, q, 1) == " ") q++
            if (substr(s, q, 1) == "\"" && index(substr(s, q + 1), "\"")) at = q
        }
        if (!at) { print; next }
        for (k = at + 1; k <= length(s); k++) if (substr(s, k, 1) == "\"") last = k
        print substr(s, at + 1, last - at - 1) substr(s, last + 1)
    }'
}

ISSUER="$(awk 'index($0, "ISSUER") == 1 { print; f = 1 } END { exit !f }' wrangler.toml | toml_value)"
[ -n "$ISSUER" ] || die "no ISSUER in wrangler.toml"

bold "Adding $PROVIDER to $ISSUER"
echo
info "Its redirect URI must be registered as EXACTLY:"
info "  $ISSUER/auth/callback/$PROVIDER"
echo
info "And the scopes must stay as src/auth/providers.ts sets them:"
info "  google: openid only   discord: identify only   github: none"
info "  itch:   profile:me only"
info "Widening them would collect data PRIVACY.md says we do not have."
echo

# itch.io has NO CLIENT SECRET. It offers only the implicit flow, so there is
# nothing to exchange a code at and nothing to authenticate the exchange with.
# Asking for one and storing an empty string would look like a misconfiguration
# later; not asking says what is true.
if [ "$PROVIDER" = "itch" ]; then
    info "itch.io is implicit-flow only: there is no client secret to set."
    info "It can be LINKED to an existing account but cannot create one --"
    info "its profile carries no creation date, so it cannot be age-gated."
    echo
    read -r -p "  ${UPPER}_CLIENT_ID: " CID
    CID="$(printf '%s' "$CID" | tr -d '[:space:]')"
    [ -n "$CID" ] || die "no client id given"
    printf '%s' "$CID" | wrangler secret put "${UPPER}_CLIENT_ID" >/dev/null 2>&1 \
        || die "could not set the client id"
    info "Uploaded (${#CID} chars)."
    printf '  Waiting for the service to offer it'
    for _ in $(seq 1 20); do
        if curl -s -m 8 "$ISSUER/" 2>/dev/null | grep -Fq '"id":"itch"'; then
            echo; bold "  itch.io is live."
            info "It appears under Account as a provider to link."
            exit 0
        fi
        printf '.'
        sleep 5
    done
    echo
    warn "Set, but the service is not offering itch yet. Check the client id."
    exit 1
fi

read -r -p "  ${UPPER}_CLIENT_ID: " CID
read -r -s -p "  ${UPPER}_CLIENT_SECRET: " CSEC; echo

# Trim whitespace. A trailing space or newline picked up while copying makes a
# secret that is wrong in a way nothing displays -- the provider simply answers
# "incorrect_client_credentials" much later, at the token exchange.
trim() { printf '%s' "$1" | tr -d '[:space:]'; }
CID="$(trim "$CID")"
CSEC="$(trim "$CSEC")"

[ -n "$CID" ]  || die "no client id given"
[ -n "$CSEC" ] || die "no client secret given"
info "client id ${#CID} chars, secret ${#CSEC} chars"

printf '%s' "$CID"  | wrangler secret put "${UPPER}_CLIENT_ID"     >/dev/null 2>&1 || die "could not set the client id"
printf '%s' "$CSEC" | wrangler secret put "${UPPER}_CLIENT_SECRET" >/dev/null 2>&1 || die "could not set the client secret"
info "Uploaded."

# Secrets apply without a redeploy, but the edge takes a moment to pick them up.
printf '  Waiting for the service to offer it'
for _ in $(seq 1 20); do
    if curl -s -m 8 "$ISSUER/" 2>/dev/null | grep -Fq "\"id\":\"$PROVIDER\""; then
        echo
        bold "  $PROVIDER is live."
        info "Open the game > Account and it will be on the sign-in list."
        exit 0
    fi
    printf '.'
    sleep 5
done

echo
warn "Set, but the service still is not offering $PROVIDER."
warn "Check the id and secret are from the same OAuth app, then re-run this."
exit 1
