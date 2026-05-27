#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CERT_DIR="$SCRIPT_DIR/certs"
mkdir -p "$CERT_DIR"
chmod 700 "$CERT_DIR"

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

is_ipv6() {
  [[ "$1" == *:* ]]
}

url_host() {
  local url_no_scheme="${1#https://}"
  url_no_scheme="${url_no_scheme#http://}"
  local hostport="${url_no_scheme%%/*}"
  if [[ "$hostport" == \[*\]* ]]; then
    local host="${hostport#\[}"
    printf '%s\n' "${host%%\]*}"
  elif [[ "$hostport" == *:* ]]; then
    printf '%s\n' "${hostport%%:*}"
  else
    printf '%s\n' "$hostport"
  fi
}

add_san_host() {
  local host="$1"
  [[ -n "$host" ]] || return 0
  [[ "$host" == "0.0.0.0" || "$host" == "::" ]] && return 0
  local entry
  if is_ipv4 "$host" || is_ipv6 "$host"; then
    entry="IP:${host}"
  else
    entry="DNS:${host}"
  fi
  case ",$SAN," in
    *",$entry,"*) ;;
    *) SAN="${SAN:+$SAN,}$entry" ;;
  esac
}

HOST_DNS="${TSH_CERT_DNS:-$(hostname -f 2>/dev/null || hostname)}"
SAN=""
add_san_host "$HOST_DNS"
add_san_host "$(hostname 2>/dev/null || true)"
add_san_host "localhost"
add_san_host "127.0.0.1"

for configured_url in "${TSH_CONTROLLER_PUBLIC_URL:-}" \
                      "${TSH_CONTROLLER_URL:-}" \
                      "${TSH_API_URL:-}"; do
  add_san_host "$(url_host "$configured_url")"
done

for candidate_ip in "${TSH_CERT_IP:-}" \
                    "$(curl -fsS --max-time 5 https://api.ipify.org 2>/dev/null || true)" \
                    "$(curl -fsS --max-time 5 https://icanhazip.com 2>/dev/null | tr -d '[:space:]' || true)"; do
  add_san_host "$candidate_ip"
done

openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-384 \
  -keyout "$CERT_DIR/controller.key" \
  -out "$CERT_DIR/controller.crt" \
  -days 730 -nodes \
  -subj "/CN=tinyshell-controller" \
  -addext "subjectAltName=${SAN}"

chmod 600 "$CERT_DIR/controller.key"
chmod 644 "$CERT_DIR/controller.crt"

FINGERPRINT=$(openssl x509 -in "$CERT_DIR/controller.crt" -outform DER \
  | openssl dgst -sha256 -hex \
  | awk '{print $2}')

# Ed25519 signing key for nonce handshake (controller CLIENT side)
if [[ ! -f "$CERT_DIR/controller_ed25519.key" ]]; then
  openssl genpkey -algorithm ed25519 \
    -outform PEM \
    -out "$CERT_DIR/controller_ed25519_pkcs8.pem"
  chmod 600 "$CERT_DIR/controller_ed25519_pkcs8.pem"

  # Extract raw 32-byte private seed and raw 32-byte public key in hex.
  # SecureChannel reads a hex file, not PEM.
  openssl pkey -in "$CERT_DIR/controller_ed25519_pkcs8.pem" \
    -outform DER | tail -c 32 | xxd -p -c 64 \
    > "$CERT_DIR/controller_ed25519.key"
  chmod 600 "$CERT_DIR/controller_ed25519.key"

  openssl pkey -in "$CERT_DIR/controller_ed25519_pkcs8.pem" \
    -pubout -outform DER | tail -c 32 | xxd -p -c 64 \
    > "$CERT_DIR/controller_ed25519.pub"
  chmod 644 "$CERT_DIR/controller_ed25519.pub"
fi

cat > "$CERT_DIR/controller_env.snippet" <<EOF
# Add to /etc/tsh/agent.env on this controller machine:
TSH_CLIENT_ED25519_KEY=${CERT_DIR}/controller_ed25519.key
EOF
chmod 644 "$CERT_DIR/controller_env.snippet"

echo "Controller certificate: $CERT_DIR/controller.crt"
echo "Controller private key: $CERT_DIR/controller.key"
echo "Ed25519 key:  $CERT_DIR/controller_ed25519.key"
echo "Ed25519 pub:  $CERT_DIR/controller_ed25519.pub"
echo "Cert fingerprint: $FINGERPRINT"
echo "Set a renewal reminder for 60 days before expiry; cert rotation requires rebuilding and redeploying agents."
