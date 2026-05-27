#!/usr/bin/env bash
set -euo pipefail

DOMAIN=""
EMAIL=""
EXPIRY_DAYS=30
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

usage() {
  cat >&2 <<EOF
Usage: $0 [--domain domain --email email] [--expiry-days N]
EOF
}

is_ipv4() {
  local ip="$1"
  [[ "$ip" =~ ^([0-9]{1,3}\.){3}[0-9]{1,3}$ ]] || return 1
  local IFS=.
  local -a octets
  read -r -a octets <<<"$ip"
  local octet
  for octet in "${octets[@]}"; do
    [[ "$octet" =~ ^[0-9]+$ ]] || return 1
    ((octet >= 0 && octet <= 255)) || return 1
  done
}

detect_public_ip() {
  local endpoint ip
  for endpoint in https://api.ipify.org https://ifconfig.me https://icanhazip.com; do
    ip="$(curl -fsS --max-time 8 "$endpoint" 2>/dev/null | tr -d '[:space:]' || true)"
    if is_ipv4 "$ip"; then
      printf '%s\n' "$ip"
      return 0
    fi
  done
  return 1
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --domain) DOMAIN="${2:-}"; shift 2 ;;
    --email) EMAIL="${2:-}"; shift 2 ;;
    --expiry-days) EXPIRY_DAYS="${2:-30}"; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage; exit 1 ;;
  esac
done

if [[ -n "$DOMAIN" && -z "$EMAIL" ]]; then
  echo "ERROR: --email is required when --domain is used" >&2
  exit 1
fi
if ! [[ "$EXPIRY_DAYS" =~ ^[0-9]+$ ]] || ((EXPIRY_DAYS < 1)); then
  echo "ERROR: --expiry-days must be a positive integer" >&2
  exit 1
fi
if [[ "${EUID}" -ne 0 ]]; then
  echo "ERROR: run as root on the TURN VM" >&2
  exit 1
fi

PUBLIC_IP="$(detect_public_ip || true)"
if [[ -z "$PUBLIC_IP" ]] || ! is_ipv4 "$PUBLIC_IP"; then
  echo "ERROR: could not detect a valid public IPv4 address" >&2
  exit 1
fi
echo "Detected public IP: $PUBLIC_IP"

apt-get update -y
apt-get install -y coturn certbot openssl curl ca-certificates netcat-openbsd
command -v turnserver >/dev/null || { echo "ERROR: coturn installation failed" >&2; exit 1; }

if [[ -n "$DOMAIN" ]]; then
  certbot certonly --standalone -d "$DOMAIN" --non-interactive \
    --agree-tos --email "$EMAIL"
  CERT_PATH="/etc/letsencrypt/live/$DOMAIN/fullchain.pem"
  KEY_PATH="/etc/letsencrypt/live/$DOMAIN/privkey.pem"
else
  install -d -m 0755 /etc/coturn
  openssl req -x509 -newkey rsa:2048 \
    -keyout /etc/coturn/tsh-turn.key \
    -out /etc/coturn/tsh-turn.crt \
    -days 3650 -nodes \
    -subj "/CN=$PUBLIC_IP/O=TinyShell/OU=TURN"
  CERT_PATH="/etc/coturn/tsh-turn.crt"
  KEY_PATH="/etc/coturn/tsh-turn.key"
fi

[[ -r "$CERT_PATH" && -r "$KEY_PATH" ]] || {
  echo "ERROR: TURN TLS certificate/key were not created" >&2
  exit 1
}

TURN_SECRET="$(openssl rand -hex 32)"
TURN_REALM="tinyshell.turn"
EXPIRY=$(($(date +%s) + 86400 * EXPIRY_DAYS))
TURN_USERNAME="${EXPIRY}:tinyshell"
TURN_PASSWORD="$(echo -n "$TURN_USERNAME" | openssl dgst -sha1 -hmac "$TURN_SECRET" -binary | base64)"

echo "TURN_USERNAME=$TURN_USERNAME"
echo "TURN_PASSWORD=$TURN_PASSWORD"
echo "TURN_SECRET=$TURN_SECRET"
echo "TURN_REALM=$TURN_REALM"

install -d -m 0755 /var/log/coturn
cat > /etc/turnserver.conf <<EOF
listening-port=3478
tls-listening-port=5349
listening-ip=0.0.0.0
external-ip=$PUBLIC_IP
relay-ip=$PUBLIC_IP
realm=$TURN_REALM
server-name=$TURN_REALM
lt-cred-mech
use-auth-secret
static-auth-secret=$TURN_SECRET
min-port=49152
max-port=65535
cert=$CERT_PATH
pkey=$KEY_PATH
log-file=/var/log/coturn/turnserver.log
no-stdout-log
syslog
fingerprint
no-multicast-peers
denied-peer-ip=10.0.0.0-10.255.255.255
denied-peer-ip=172.16.0.0-172.31.255.255
denied-peer-ip=192.168.0.0-192.168.255.255
denied-peer-ip=127.0.0.0-127.255.255.255
EOF

if [[ -f /etc/default/coturn ]]; then
  if grep -q '^#TURNSERVER_ENABLED=1' /etc/default/coturn; then
    sed -i 's/#TURNSERVER_ENABLED=1/TURNSERVER_ENABLED=1/' /etc/default/coturn
  elif grep -q '^TURNSERVER_ENABLED=' /etc/default/coturn; then
    sed -i 's/^TURNSERVER_ENABLED=.*/TURNSERVER_ENABLED=1/' /etc/default/coturn
  else
    echo 'TURNSERVER_ENABLED=1' >> /etc/default/coturn
  fi
fi
systemctl enable coturn
systemctl restart coturn
sleep 3
if ! systemctl is-active --quiet coturn; then
  systemctl status --no-pager --full coturn || true
  journalctl -u coturn --no-pager -n 200 || true
  exit 1
fi
systemctl is-active coturn

if command -v ufw >/dev/null 2>&1; then
  ufw allow 3478/tcp comment "STUN TCP"
  ufw allow 3478/udp comment "STUN UDP"
  ufw allow 5349/tcp comment "TURNS TCP"
  ufw allow 5349/udp comment "TURNS UDP"
  ufw allow 49152:65535/udp comment "TURN relay range"
  ufw --force enable
fi

apt-get install -y stun-client || true
if command -v stun >/dev/null 2>&1; then
  stun localhost 3478 || true
elif command -v stunclient >/dev/null 2>&1; then
  stunclient localhost 3478 || true
fi
nc -zu -w 2 localhost 3478 && echo "STUN UDP: PASS" || echo "STUN UDP: FAIL"
nc -z -w 2 localhost 3478 && echo "STUN TCP: PASS" || echo "STUN TCP: FAIL"
curl -s --max-time 5 http://localhost:3478 || true

install -d -m 0700 /etc/tsh
cat > /etc/tsh/turn_config.env <<EOF
TSH_STUN_URL=stun:$PUBLIC_IP:3478
TSH_TURN_URL=turn:$PUBLIC_IP:3478
TSH_TURN_USERNAME=$TURN_USERNAME
TSH_TURN_PASSWORD=$TURN_PASSWORD
TSH_TURN_SECRET=$TURN_SECRET
TSH_TURN_REALM=$TURN_REALM
TSH_TURN_CERT=$CERT_PATH
TSH_TURN_EXPIRY=$(date -d "@$EXPIRY" -u +%Y-%m-%dT%H:%M:%SZ)
EOF
chmod 600 /etc/tsh/turn_config.env
echo "Config written to /etc/tsh/turn_config.env"
echo "Source this file before running TinyShell controller"
echo "  source /etc/tsh/turn_config.env"

if [[ -x "$SCRIPT_DIR/rotate_turn_credentials.sh" ]]; then
  install -m 0755 "$SCRIPT_DIR/rotate_turn_credentials.sh" \
    /usr/local/sbin/tsh-rotate-turn-credentials.sh
  cat > /etc/cron.d/tsh-turn-rotate <<EOF
0 0 */25 * * root /usr/local/sbin/tsh-rotate-turn-credentials.sh
EOF
  chmod 644 /etc/cron.d/tsh-turn-rotate
  echo "TURN credential rotation cron installed: /etc/cron.d/tsh-turn-rotate"
else
  echo "WARNING: rotate_turn_credentials.sh not found next to setup script; cron not installed" >&2
fi

echo "════════════════════════════════════════"
echo " coturn STUN/TURN Server Ready"
echo "════════════════════════════════════════"
echo " STUN: stun:$PUBLIC_IP:3478"
echo " TURN: turn:$PUBLIC_IP:3478"
echo " Username: $TURN_USERNAME"
echo " Password: $TURN_PASSWORD"
echo " Expires:  $(date -d "@$EXPIRY")"
echo " Config:   /etc/tsh/turn_config.env"
echo "════════════════════════════════════════"
echo " Next step: on your controller machine:"
echo "   source /etc/tsh/turn_config.env"
echo "   ./tsh_controller_gui"
echo " Then click New Agent — credentials"
echo " are auto-configured in every agent."
echo "════════════════════════════════════════"
