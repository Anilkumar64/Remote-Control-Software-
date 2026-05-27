#!/usr/bin/env bash
set -euo pipefail

CONFIG_FILE="${TSH_TURN_CONFIG_FILE:-/etc/tsh/turn_config.env}"
EXPIRY_DAYS="${TSH_TURN_EXPIRY_DAYS:-30}"
SCRIPT_PATH="$(readlink -f "$0")"

if [[ "${EUID}" -ne 0 ]]; then
  echo "ERROR: run as root on the TURN VM" >&2
  exit 1
fi
if [[ ! -r "$CONFIG_FILE" ]]; then
  echo "ERROR: TURN config not readable: $CONFIG_FILE" >&2
  exit 1
fi
if ! [[ "$EXPIRY_DAYS" =~ ^[0-9]+$ ]] || ((EXPIRY_DAYS < 1)); then
  echo "ERROR: TSH_TURN_EXPIRY_DAYS must be a positive integer" >&2
  exit 1
fi

set -a
# shellcheck disable=SC1090
source "$CONFIG_FILE"
set +a

if [[ -z "${TSH_TURN_SECRET:-}" ]]; then
  echo "ERROR: TSH_TURN_SECRET is missing from $CONFIG_FILE" >&2
  exit 1
fi

EXPIRY=$(($(date +%s) + 86400 * EXPIRY_DAYS))
TURN_USERNAME="${EXPIRY}:tinyshell"
TURN_PASSWORD="$(echo -n "$TURN_USERNAME" | openssl dgst -sha1 -hmac "$TSH_TURN_SECRET" -binary | base64)"
TURN_EXPIRY_ISO="$(date -d "@$EXPIRY" -u +%Y-%m-%dT%H:%M:%SZ)"

tmp="$(mktemp "${CONFIG_FILE}.tmp.XXXXXX")"
trap 'rm -f "$tmp"' EXIT
awk -v user="$TURN_USERNAME" -v pass="$TURN_PASSWORD" -v expiry="$TURN_EXPIRY_ISO" '
  BEGIN { seen_user=0; seen_pass=0; seen_expiry=0 }
  /^TSH_TURN_USERNAME=/ { print "TSH_TURN_USERNAME=" user; seen_user=1; next }
  /^TSH_TURN_PASSWORD=/ { print "TSH_TURN_PASSWORD=" pass; seen_pass=1; next }
  /^TSH_TURN_EXPIRY=/ { print "TSH_TURN_EXPIRY=" expiry; seen_expiry=1; next }
  { print }
  END {
    if (!seen_user) print "TSH_TURN_USERNAME=" user
    if (!seen_pass) print "TSH_TURN_PASSWORD=" pass
    if (!seen_expiry) print "TSH_TURN_EXPIRY=" expiry
  }
' "$CONFIG_FILE" > "$tmp"
chmod 600 "$tmp"
mv "$tmp" "$CONFIG_FILE"
trap - EXIT

if [[ -n "${TSH_ADMIN_TOKEN:-}" ]]; then
  curl -sk -X POST \
    -H "Authorization: Bearer $TSH_ADMIN_TOKEN" \
    -H "Content-Type: application/json" \
    -d "{\"turn_username\":\"$TURN_USERNAME\",\"turn_password\":\"$TURN_PASSWORD\",\"expiry\":\"$TURN_EXPIRY_ISO\"}" \
    https://localhost:8080/control/turn/credentials || true
fi

cat > /etc/cron.d/tsh-turn-rotate <<EOF
0 0 */25 * * root $SCRIPT_PATH
EOF
chmod 644 /etc/cron.d/tsh-turn-rotate

echo "TURN credentials rotated. Valid until: $(date -d "@$EXPIRY")"
