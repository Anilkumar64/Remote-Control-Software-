#!/usr/bin/env bash

# Auto-load TURN config if available.
for config_path in "/etc/tsh/turn_config.env" \
                   "${HOME:-}/.tsh/turn_config.env"; do
  if [[ -n "$config_path" && -f "$config_path" ]]; then
    set -a
    # shellcheck disable=SC1090
    source "$config_path"
    set +a
    echo "[generate_agent] Loaded TURN config from $config_path"
    break
  fi
done

# Defaults if nothing configured.
TSH_STUN_URL="${TSH_STUN_URL:-stun:stun.l.google.com:19302}"
TSH_TURN_URL="${TSH_TURN_URL:-}"
TSH_TURN_USERNAME="${TSH_TURN_USERNAME:-}"
TSH_TURN_PASSWORD="${TSH_TURN_PASSWORD:-}"

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
AGENT_SRC="$(cd "$SCRIPT_DIR/../tinyshell-agent" && pwd)"
BUILD_ROOT=""

cleanup() {
  if [[ -n "${BUILD_ROOT:-}" && -d "$BUILD_ROOT" ]]; then
    rm -rf "$BUILD_ROOT"
  fi
}
trap cleanup EXIT

CONTROLLER_URL="${TSH_CONTROLLER_PUBLIC_URL:-${TSH_CONTROLLER_URL:-}}"
CONTROLLER_URL_EXPLICIT=0
ENROLLMENT_TOKEN=""
TSH_STUN_URL="${STUN_SERVER_URL:-$TSH_STUN_URL}"
TSH_TURN_URL="${TURN_SERVER_URL:-$TSH_TURN_URL}"
TSH_TURN_USERNAME="${TURN_USERNAME:-$TSH_TURN_USERNAME}"
TSH_TURN_PASSWORD="${TURN_PASSWORD:-$TSH_TURN_PASSWORD}"
AGENT_NAME="agent"
OUTPUT_DIR="./generated_agent"
CONTROLLER_ID="${TSH_CONTROLLER_ID:-}"
CONTROLLER_CERT_SHA256=""
MUTATION_RULEBOOK_JSON=""

usage() {
  cat >&2 <<EOF
Usage: $0 \\
  --controller-id ID \\
  [--controller-url URL|auto] \\
  [--enrollment-token TOKEN] \\
  [--stun-url URL] \\
  [--turn-url URL] \\
  [--turn-username USERNAME] \\
  [--turn-password PASSWORD] \\
  [--agent-name NAME] \\
  [--mutation-rulebook PATH] \\
  [--output-dir DIR]
EOF
}

sed_escape() {
  printf '%s' "$1" | sed -e 's/[\/&|]/\\&/g'
}

cxx_string_escape_file() {
  local path="$1"
  perl -0777 -pe 's/\\/\\\\/g; s/"/\\"/g; s/\n/\\n/g' "$path"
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

url_port() {
  local url_no_scheme="${1#https://}"
  url_no_scheme="${url_no_scheme#http://}"
  local hostport="${url_no_scheme%%/*}"
  if [[ "$hostport" == \[*\]*:* ]]; then
    printf '%s\n' "${hostport##*:}"
  elif [[ "$hostport" == *:* ]]; then
    printf '%s\n' "${hostport##*:}"
  else
    printf ''
  fi
}

is_local_controller_url() {
  local host
  host="$(url_host "$1")"
  case "$host" in
    ""|"localhost"|"127."*|"0.0.0.0"|"::1")
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

detect_public_ip() {
  command -v curl >/dev/null 2>&1 || return 1
  local endpoint ip
  for endpoint in https://api.ipify.org https://ifconfig.me https://icanhazip.com; do
    ip="$(curl -fsS --max-time 5 "$endpoint" 2>/dev/null | tr -d '[:space:]' || true)"
    if is_ipv4 "$ip"; then
      printf '%s\n' "$ip"
      return 0
    fi
  done
  return 1
}

detect_local_ip() { # FIX: generated agent TLS cert needs an IP SAN for strict reachout.
  hostname -I 2>/dev/null | awk '{print $1}' || true # FIX: best-effort LAN IP for controller-to-agent HTTPS.
}

controller_api_port() {
  local parsed=""
  if [[ -n "${TSH_CONTROLLER_URL:-}" ]]; then
    parsed="$(url_port "$TSH_CONTROLLER_URL")"
  elif [[ -n "$CONTROLLER_URL" ]]; then
    parsed="$(url_port "$CONTROLLER_URL")"
  fi
  if [[ -n "$parsed" ]]; then
    printf '%s\n' "$parsed"
  else
    printf '%s\n' "${TSH_API_PORT:-${TSH_HTTP_PORT:-8080}}"
  fi
}

detect_controller_url() {
  local candidate
  for candidate in "${TSH_CONTROLLER_PUBLIC_URL:-}" "${TSH_CONTROLLER_URL:-}"; do
    if [[ -n "$candidate" && "$candidate" =~ ^https:// ]] &&
       ! is_local_controller_url "$candidate"; then
      printf '%s\n' "$candidate"
      return 0
    fi
  done

  local ip
  ip="$(detect_public_ip || true)"
  if [[ -n "$ip" ]]; then
    printf 'https://%s:%s\n' "$ip" "$(controller_api_port)"
    return 0
  fi
  return 1
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --controller-url) CONTROLLER_URL="${2:-}"; CONTROLLER_URL_EXPLICIT=1; shift 2 ;;
    --url) CONTROLLER_URL="${2:-}"; CONTROLLER_URL_EXPLICIT=1; shift 2 ;;
    --enrollment-token) ENROLLMENT_TOKEN="${2:-}"; shift 2 ;;
    --controller-id) CONTROLLER_ID="${2:-}"; shift 2 ;;
    --stun-url) TSH_STUN_URL="${2:-}"; shift 2 ;;
    --stun-server) TSH_STUN_URL="${2:-}"; shift 2 ;;
    --turn-url) TSH_TURN_URL="${2:-}"; shift 2 ;;
    --turn-server) TSH_TURN_URL="${2:-}"; shift 2 ;;
    --turn-username) TSH_TURN_USERNAME="${2:-}"; shift 2 ;;
    --turn-password) TSH_TURN_PASSWORD="${2:-}"; shift 2 ;;
    --agent-name) AGENT_NAME="${2:-agent}"; shift 2 ;;
    --name) AGENT_NAME="${2:-agent}"; shift 2 ;;
    --mutation-rulebook)
      if [[ ! -r "${2:-}" ]]; then
        echo "ERROR: --mutation-rulebook file is not readable: ${2:-}" >&2
        exit 1
      fi
      MUTATION_RULEBOOK_JSON="$(cxx_string_escape_file "$2")"
      shift 2
      ;;
    --output-dir) OUTPUT_DIR="${2:-./generated_agent}"; shift 2 ;;
    --update) shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage; exit 1 ;;
  esac
done

if [[ -z "$ENROLLMENT_TOKEN" ]]; then
  ENROLLMENT_TOKEN="$(openssl rand -hex 32)"
fi

AUTO_CONTROLLER_URL=0
if [[ -z "$CONTROLLER_URL" || "$CONTROLLER_URL" == "auto" ]]; then
  AUTO_CONTROLLER_URL=1
elif [[ "$CONTROLLER_URL_EXPLICIT" -eq 0 ]] && \
     is_local_controller_url "$CONTROLLER_URL"; then
  AUTO_CONTROLLER_URL=1
fi

if [[ "$AUTO_CONTROLLER_URL" -eq 1 ]]; then
  CONTROLLER_URL="$(detect_controller_url || true)"
fi

missing=0
for required in CONTROLLER_URL ENROLLMENT_TOKEN; do
  if [[ -z "${!required}" ]]; then
    echo "Missing required parameter: ${required}" >&2
    missing=1
  fi
done
if [[ "$missing" -ne 0 ]]; then
  usage
  exit 1
fi

if [[ ! "$CONTROLLER_URL" =~ ^https:// ]]; then
  echo "ERROR: --controller-url must start with https://" >&2
  exit 1
fi

if [[ -z "$CONTROLLER_ID" ]]; then
  echo "ERROR: --controller-id is required. The GUI reads this from ~/.tsh/controller_id." >&2
  exit 1
fi

# Locate the controller certificate locally.
# generate_certs.sh writes it to $SCRIPT_DIR/certs/controller.crt
CONTROLLER_CERT_PATH=""
for cert_candidate in \
      "$SCRIPT_DIR/certs/controller.crt" \
      "/etc/tsh/certs/controller.crt"; do
  if [[ -r "$cert_candidate" ]]; then
    CONTROLLER_CERT_PATH="$cert_candidate"
    break
  fi
done

if [[ -z "$CONTROLLER_CERT_PATH" ]]; then
  echo "ERROR: Controller certificate not found." >&2
  echo "Run ./generate_certs.sh first." >&2
  exit 1
fi

CONTROLLER_CERT_SHA256="$(openssl x509 \
  -in "$CONTROLLER_CERT_PATH" \
  -outform DER \
  | openssl dgst -sha256 -hex \
  | awk '{print $2}')"

if [[ -z "$CONTROLLER_CERT_SHA256" ]]; then
  echo "ERROR: Could not compute SHA-256 of controller cert." >&2
  exit 1
fi

mkdir -p "$OUTPUT_DIR"
rm -rf "$OUTPUT_DIR"/* "$OUTPUT_DIR"/.[!.]* "$OUTPUT_DIR"/..?*

BUILD_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/tsh-agent-build.XXXXXX")"
BUILD_SRC="$BUILD_ROOT/src"
BUILD_DIR="$BUILD_ROOT/build"
mkdir -p "$BUILD_SRC"
cp -a "$AGENT_SRC"/. "$BUILD_SRC"/
rm -rf "$BUILD_SRC/build"

TEMPLATE="$BUILD_SRC/config/AgentBirthConfig.h.template"
TARGET="$BUILD_SRC/config/AgentBirthConfig.h"
if [[ ! -f "$TEMPLATE" ]]; then
  echo "ERROR: template not found: $TEMPLATE" >&2
  exit 1
fi

sed \
  -e "s/%%CONTROLLER_URL%%/$(sed_escape "$CONTROLLER_URL")/g" \
  -e "s/%%ENROLLMENT_TOKEN%%/$(sed_escape "$ENROLLMENT_TOKEN")/g" \
  -e "s/%%CONTROLLER_ID%%/$(sed_escape "$CONTROLLER_ID")/g" \
  -e "s/%%CONTROLLER_CERT_SHA256%%/$(sed_escape "$CONTROLLER_CERT_SHA256")/g" \
  -e "s|@STUN_SERVER_URL@|$(sed_escape "$TSH_STUN_URL")|g" \
  -e "s|@TURN_SERVER_URL@|$(sed_escape "$TSH_TURN_URL")|g" \
  -e "s|@TURN_USERNAME@|$(sed_escape "$TSH_TURN_USERNAME")|g" \
  -e "s|@TURN_PASSWORD@|$(sed_escape "$TSH_TURN_PASSWORD")|g" \
  -e "s|@MUTATION_RULEBOOK_JSON@|$(sed_escape "$MUTATION_RULEBOOK_JSON")|g" \
  -e "s/%%AGENT_DISPLAY_NAME%%/$(sed_escape "$AGENT_NAME")/g" \
  "$TEMPLATE" > "$TARGET"

if ! cmake -S "$BUILD_SRC" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF; then
  echo "ERROR: cmake failed" >&2
  exit 1
fi
if ! cmake --build "$BUILD_DIR" --target tsh_agent \
  -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)"; then
  echo "ERROR: build failed" >&2
  exit 1
fi

BINARY_PATH="$BUILD_DIR/tsh_agent"
if [[ ! -x "$BINARY_PATH" ]]; then
  echo "ERROR: output binary not found: $BINARY_PATH" >&2
  exit 1
fi
DEPLOY_BINARY_PATH="$OUTPUT_DIR/tsh_agent"
install -m 0755 "$BINARY_PATH" "$DEPLOY_BINARY_PATH"

# Generate a self-signed TLS certificate for this agent's HTTPS API
# and SecureChannel server socket.
AGENT_CERT_DIR="$OUTPUT_DIR/agent_certs"
mkdir -p "$AGENT_CERT_DIR"
chmod 700 "$AGENT_CERT_DIR"
LOCAL_IP="$(detect_local_ip)" # FIX: include the agent host IP in the generated HTTPS certificate SAN.
SAN_VALUE="DNS:${AGENT_NAME},IP:127.0.0.1" # FIX: local integration reachout validates by loopback IP.
if is_ipv4 "$LOCAL_IP"; then # FIX: only add syntactically valid IPv4 SANs.
  SAN_VALUE="${SAN_VALUE},IP:${LOCAL_IP}" # FIX: strict TLS reachout by LAN IP can validate.
fi

openssl req -x509 \
  -newkey ec -pkeyopt ec_paramgen_curve:P-384 \
  -keyout "$AGENT_CERT_DIR/server.key" \
  -out "$AGENT_CERT_DIR/server.crt" \
  -days 730 -nodes \
  -subj "/CN=tsh-agent-${AGENT_NAME}" \
  -addext "subjectAltName=${SAN_VALUE}" # FIX: add IP SANs for strict controller reachout.

chmod 600 "$AGENT_CERT_DIR/server.key"
chmod 644 "$AGENT_CERT_DIR/server.crt"

AGENT_SERVER_PUBKEY_SHA256="$(openssl x509 \
  -in "$AGENT_CERT_DIR/server.crt" \
  -pubkey -noout \
  | openssl pkey -pubin -outform DER \
  | openssl dgst -sha256 -hex \
  | awk '{print $2}')"

if [[ -z "$AGENT_SERVER_PUBKEY_SHA256" ]]; then
  echo "ERROR: Could not compute SHA-256 of agent server public key." >&2
  exit 1
fi
printf '%s\n' "$AGENT_SERVER_PUBKEY_SHA256" \
  > "$OUTPUT_DIR/agent_server_pubkey_sha256.txt"
chmod 0644 "$OUTPUT_DIR/agent_server_pubkey_sha256.txt"

# Read the controller's Ed25519 public key for authorized_keys.
CONTROLLER_ED25519_PUB=""
for pubkey_candidate in \
      "$SCRIPT_DIR/certs/controller_ed25519.pub" \
      "/etc/tsh/certs/controller_ed25519.pub"; do
  if [[ -r "$pubkey_candidate" ]]; then
    CONTROLLER_ED25519_PUB="$(tr -d '[:space:]' < "$pubkey_candidate")"
    break
  fi
done

if [[ -z "$CONTROLLER_ED25519_PUB" ]]; then
  echo "ERROR: controller_ed25519.pub not found." >&2
  echo "Run ./generate_certs.sh first." >&2
  exit 1
fi

# Generate all per-agent secrets at build time so the controller can store
# them without waiting for installation.
AGENT_API_TOKEN="$(openssl rand -hex 32)"
AGENT_ADMIN_TOKEN="$(openssl rand -hex 32)"
AGENT_VIEWER_TOKEN="$(openssl rand -hex 32)"
AGENT_ZK_SECRET="$(openssl rand -hex 32)"

printf '%s\n' "$AGENT_API_TOKEN" > "$OUTPUT_DIR/agent_api_token.txt"
chmod 0600 "$OUTPUT_DIR/agent_api_token.txt"

INSTALLER_PATH="$OUTPUT_DIR/install_${AGENT_NAME}.sh"
cat > "$INSTALLER_PATH" <<'INSTALLER_EOF'
#!/usr/bin/env bash
set -euo pipefail
umask 077

if [[ "${EUID}" -ne 0 ]]; then
    echo "Run as root: sudo bash ./install_<NAME>.sh" >&2
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
INSTALL_DIR="/opt/tsh-agent"
SERVICE_USER="tsh-agent"
ENV_FILE="/etc/tsh/agent.env"
CERT_DIR="/etc/tsh/certs"
SECRETS_DIR="/etc/tsh/secrets"
STATE_DIR="/var/lib/tsh-agent"

require_command() {
    command -v "$1" >/dev/null 2>&1 || {
        echo "[install] Required command missing: $1" >&2
        exit 1
    }
}

require_file() {
    [[ -r "$1" ]] || {
        echo "[install] Required bundle file missing or unreadable: $1" >&2
        echo "[install] Copy the entire generated agent folder, not just one file." >&2
        exit 1
    }
}

require_command getent
require_command groupadd
require_command useradd
require_command install
require_command systemctl
require_file "${SCRIPT_DIR}/tsh_agent"
require_file "${SCRIPT_DIR}/agent_certs/server.crt"
require_file "${SCRIPT_DIR}/agent_certs/server.key"
require_file "${SCRIPT_DIR}/controller_ed25519.pub" # FIX: mutation verifier needs the controller public key file.

echo "[install] Installing TinyShell agent AGENT_NAME_PLACEHOLDER"

# Create service account and matching group.
getent group "${SERVICE_USER}" >/dev/null 2>&1 \
    || groupadd --system "${SERVICE_USER}"
id -u "${SERVICE_USER}" >/dev/null 2>&1 \
    || useradd --system --no-create-home --gid "${SERVICE_USER}" \
        --shell /usr/sbin/nologin "${SERVICE_USER}"

# Create directories.
install -d -m 0755 "${INSTALL_DIR}"
install -d -m 0755 /etc/tsh
install -d -m 0750 -o root -g "${SERVICE_USER}" "${CERT_DIR}"
install -d -m 0700 "${SECRETS_DIR}"
install -d -m 0755 -o "${SERVICE_USER}" -g "${SERVICE_USER}" /var/log/tsh
install -d -m 0750 -o "${SERVICE_USER}" -g "${SERVICE_USER}" "${STATE_DIR}"

# Deploy TLS cert and key (generated per-agent at build time).
install -m 0644 "${SCRIPT_DIR}/agent_certs/server.crt" "${CERT_DIR}/server.crt"
install -m 0640 -o root -g "${SERVICE_USER}" \
    "${SCRIPT_DIR}/agent_certs/server.key" "${CERT_DIR}/server.key"
install -m 0640 -o root -g "${SERVICE_USER}" \
    "${SCRIPT_DIR}/controller_ed25519.pub" "${CERT_DIR}/controller_ed25519.pub" # FIX: install key at mutation verifier path.

# Deploy authorized_keys (controller's Ed25519 public key). The agent's
# SecureChannel SERVER verifies connecting controllers against this file.
printf '%s\n' "CONTROLLER_ED25519_PUB_PLACEHOLDER" \
    > /etc/tsh/authorized_keys
chown root:"${SERVICE_USER}" /etc/tsh/authorized_keys
chmod 0640 /etc/tsh/authorized_keys

# Per-agent secrets were generated by generate_agent.sh so the controller can
# store the API token before the installer is copied to the target machine.
API_TOKEN="AGENT_API_TOKEN_PLACEHOLDER"
ADMIN_TOKEN="AGENT_ADMIN_TOKEN_PLACEHOLDER"
VIEWER_TOKEN="AGENT_VIEWER_TOKEN_PLACEHOLDER"
ZK_SECRET="AGENT_ZK_SECRET_PLACEHOLDER"

# Persist secrets as root-only files, loaded into the daemon via EnvironmentFile.
printf '%s' "${API_TOKEN}"    > "${SECRETS_DIR}/api_token";    chmod 0600 "${SECRETS_DIR}/api_token"
printf '%s' "${ADMIN_TOKEN}"  > "${SECRETS_DIR}/admin_token";  chmod 0600 "${SECRETS_DIR}/admin_token"
printf '%s' "${VIEWER_TOKEN}" > "${SECRETS_DIR}/viewer_token"; chmod 0600 "${SECRETS_DIR}/viewer_token"
printf '%s' "${ZK_SECRET}"    > "${SECRETS_DIR}/zk_secret";    chmod 0600 "${SECRETS_DIR}/zk_secret"

cat > "${ENV_FILE}" <<ENV
TSH_API_TOKEN=${API_TOKEN}
TSH_ADMIN_TOKEN=${ADMIN_TOKEN}
TSH_VIEWER_TOKEN=${VIEWER_TOKEN}
TSH_ZK_SECRET=${ZK_SECRET}
TSH_BIND_ADDR=0.0.0.0
TSH_API_BIND_ADDR=0.0.0.0
TSH_PORT=4444
TSH_HTTP_PORT=8080
TSH_TLS_CERT=${CERT_DIR}/server.crt
TSH_TLS_KEY=${CERT_DIR}/server.key
TSH_AUTHORIZED_KEYS=/etc/tsh/authorized_keys
TSH_CONTROLLER_PUBLIC_KEY_FILE=${CERT_DIR}/controller_ed25519.pub
TSH_AUDIT_LOG=/var/log/tsh/audit.log
HOME=${STATE_DIR}
ENV
chmod 0600 "${ENV_FILE}"

if command -v logrotate >/dev/null 2>&1; then # FIX: install audit log rotation when logrotate exists.
cat > /etc/logrotate.d/tsh-agent <<LOGROTATE
/var/log/tsh/audit.log {
    daily
    rotate 30
    compress
    missingok
    notifempty
    create 0640 ${SERVICE_USER} ${SERVICE_USER}
}
LOGROTATE
chmod 0644 /etc/logrotate.d/tsh-agent
fi

# Write the generated api_token to a separate file the controller can read back
# to configure per-agent API access.
printf '%s\n' "${API_TOKEN}" > "${SCRIPT_DIR}/agent_api_token.txt"
chmod 0600 "${SCRIPT_DIR}/agent_api_token.txt"

# Deploy the agent binary.
install -m 0755 "${SCRIPT_DIR}/tsh_agent" "${INSTALL_DIR}/tsh_agent"

cat > /etc/systemd/system/tsh-agent.service <<SERVICE
[Unit]
Description=TinyShell Agent
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
User=${SERVICE_USER}
Group=${SERVICE_USER}
EnvironmentFile=${ENV_FILE}
ExecStart=${INSTALL_DIR}/tsh_agent
Restart=always
RestartSec=3
NoNewPrivileges=true
PrivateTmp=true
ProtectHome=true
ProtectKernelTunables=true
ProtectKernelModules=true
ProtectControlGroups=true
RestrictSUIDSGID=true
LockPersonality=true
SystemCallArchitectures=native
ReadWritePaths=/etc/tsh /var/log/tsh ${STATE_DIR}

[Install]
WantedBy=multi-user.target
SERVICE

systemctl daemon-reload
systemctl enable tsh-agent
systemctl restart tsh-agent
systemctl --no-pager --full status tsh-agent || true
echo "[install] TinyShell agent service installed and started."
INSTALLER_EOF
sed -i \
  -e "s|AGENT_NAME_PLACEHOLDER|$(sed_escape "$AGENT_NAME")|g" \
  -e "s|CONTROLLER_ED25519_PUB_PLACEHOLDER|$(sed_escape "$CONTROLLER_ED25519_PUB")|g" \
  -e "s|AGENT_API_TOKEN_PLACEHOLDER|$(sed_escape "$AGENT_API_TOKEN")|g" \
  -e "s|AGENT_ADMIN_TOKEN_PLACEHOLDER|$(sed_escape "$AGENT_ADMIN_TOKEN")|g" \
  -e "s|AGENT_VIEWER_TOKEN_PLACEHOLDER|$(sed_escape "$AGENT_VIEWER_TOKEN")|g" \
  -e "s|AGENT_ZK_SECRET_PLACEHOLDER|$(sed_escape "$AGENT_ZK_SECRET")|g" \
  "$INSTALLER_PATH"
chmod 0755 "$INSTALLER_PATH"
cp "$INSTALLER_PATH" "$OUTPUT_DIR/tsh_agent_install.sh"
chmod 0755 "$OUTPUT_DIR/tsh_agent_install.sh"
printf '%s\n' "$CONTROLLER_ED25519_PUB" > "$OUTPUT_DIR/controller_ed25519.pub" # FIX: bundle key for installer deployment to verifier path.
chmod 0644 "$OUTPUT_DIR/controller_ed25519.pub" # FIX: public key is readable but not writable.

echo "Agent generated successfully."
echo "Binary: $DEPLOY_BINARY_PATH"
echo "Installer: $INSTALLER_PATH"
echo "Pairing code: $ENROLLMENT_TOKEN"
