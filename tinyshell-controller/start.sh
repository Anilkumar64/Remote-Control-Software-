#!/usr/bin/env bash
set -Eeuo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
export TSH_CLIENT_ED25519_KEY="${TSH_CLIENT_ED25519_KEY:-$SCRIPT_DIR/certs/controller_ed25519.key}"

usage() {
  cat <<'USAGE'
TinyShell controller starter

Usage:
  ./start.sh [--gui|--cli] [options] [-- extra-args]

Options:
  --gui                 Start the Qt controller GUI (default)
  --cli                 Start the CLI controller
  --no-api              Do not start the local controller HTTPS API for GUI mode
  --api-bind ADDR       Bind address for the local controller API (default: auto)
  --install-deps        Install build/runtime dependencies on supported Linux distros
  --build               Always configure and build before starting
  --no-build            Do not build; require an existing binary
  --build-type TYPE     CMake build type (default: Release)
  --url URL             GUI API URL (default: https://127.0.0.1:8080)
  --token TOKEN         GUI bearer token (default: TSH_API_TOKEN)
  --host HOST           CLI target agent host (default: 127.0.0.1)
  --port PORT           CLI target agent port (default: 4444)
  -h, --help            Show this help

Environment:
  TSH_API_TOKEN         Bearer token passed to the GUI when --token is omitted
  TSH_CONTROLLER_URL    GUI API URL when --url is omitted
  TSH_CONTROLLER_PUBLIC_URL
                        Public URL embedded into generated agents when set
  TSH_CONTROLLER_LOCAL_ONLY=1
                        Keep the controller API bound to localhost in auto mode
  TSH_HOST              CLI target host when --host is omitted
  TSH_PORT              CLI target port when --port is omitted
  TSH_CLIENT_ED25519_KEY
                        Controller Ed25519 key for SecureChannel client auth
  TSH_DEV_TLS=1         Disable GUI TLS verification for local development only
  TSH_BUILD_DIR         Build directory (default: ./build)
  TSH_CONTROLLER_API_BUILD_DIR
                        Build directory for the local controller API helper
  TSH_BUILD_TYPE        CMake build type (default: Release)
  TSH_BUILD_JOBS        Parallel build jobs (default: detected CPU count)

If tinyshell-controller/.env exists, it is sourced before reading defaults.
USAGE
}

if [[ -f "$SCRIPT_DIR/.env" ]]; then
  set -a
  # shellcheck source=/dev/null
  source "$SCRIPT_DIR/.env"
  set +a
fi

MODE="${TSH_START_MODE:-gui}"
BUILD_MODE="${TSH_START_BUILD:-auto}"
START_API="${TSH_START_API:-auto}"
INSTALL_DEPS=0
BUILD_DIR="${TSH_BUILD_DIR:-$SCRIPT_DIR/build}"
if [[ -z "${TSH_BUILD_DIR:-}" && -d "$BUILD_DIR" && ! -w "$BUILD_DIR" ]]; then
  BUILD_DIR="$SCRIPT_DIR/build-user"
fi
BUILD_TYPE="${TSH_BUILD_TYPE:-Release}"
API_URL="${TSH_CONTROLLER_URL:-${TSH_API_URL:-https://127.0.0.1:${TSH_API_PORT:-8080}}}"
API_BIND_ADDR="${TSH_API_BIND_ADDR:-auto}"
API_TOKEN="${TSH_API_TOKEN:-}"
if [[ -z "$API_TOKEN" && -f "$SCRIPT_DIR/state/api_token" ]]; then
  API_TOKEN="$(tr -d '[:space:]' < "$SCRIPT_DIR/state/api_token")"
fi
CLI_HOST="${TSH_HOST:-127.0.0.1}"
CLI_PORT="${TSH_PORT:-4444}"
EXTRA_ARGS=()

while [[ $# -gt 0 ]]; do
  case "$1" in
    --gui)
      MODE="gui"
      shift
      ;;
    --cli)
      MODE="cli"
      shift
      ;;
    --build)
      BUILD_MODE="always"
      shift
      ;;
    --no-api)
      START_API="never"
      shift
      ;;
    --api-bind)
      API_BIND_ADDR="${2:?--api-bind requires a value}"
      export TSH_API_BIND_ADDR="$API_BIND_ADDR"
      shift 2
      ;;
    --install-deps)
      INSTALL_DEPS=1
      shift
      ;;
    --no-build)
      BUILD_MODE="never"
      shift
      ;;
    --build-type)
      BUILD_TYPE="${2:?--build-type requires a value}"
      shift 2
      ;;
    --url)
      API_URL="${2:?--url requires a value}"
      shift 2
      ;;
    --token)
      API_TOKEN="${2:?--token requires a value}"
      shift 2
      ;;
    --host)
      CLI_HOST="${2:?--host requires a value}"
      shift 2
      ;;
    --port)
      CLI_PORT="${2:?--port requires a value}"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    --)
      shift
      EXTRA_ARGS+=("$@")
      break
      ;;
    *)
      echo "Unknown option: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

detect_jobs() {
  if [[ -n "${TSH_BUILD_JOBS:-}" ]]; then
    printf '%s\n' "$TSH_BUILD_JOBS"
  elif command -v nproc >/dev/null 2>&1; then
    nproc
  else
    getconf _NPROCESSORS_ONLN 2>/dev/null || printf '2\n'
  fi
}

install_dependencies() {
  if [[ "$INSTALL_DEPS" -ne 1 ]]; then
    return
  fi
  if command -v apt-get >/dev/null 2>&1; then
    sudo apt-get update
    sudo apt-get install -y cmake build-essential libssl-dev qt6-base-dev curl
  elif command -v dnf >/dev/null 2>&1; then
    sudo dnf install -y cmake gcc-c++ openssl-devel qt6-qtbase-devel curl
  elif command -v pacman >/dev/null 2>&1; then
    sudo pacman -Sy --needed cmake base-devel openssl qt6-base curl
  else
    echo "Unsupported package manager. Install cmake, a C++ compiler, OpenSSL dev headers, Qt6 base dev files, and curl." >&2
    exit 1
  fi
}

build_controller() {
  if ! command -v cmake >/dev/null 2>&1; then
    echo "cmake is required to build TinyShell controller." >&2
    exit 1
  fi

  cmake -S "$SCRIPT_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
  cmake --build "$BUILD_DIR" -j"$(detect_jobs)"
}

ensure_openssl() {
  if ! command -v openssl >/dev/null 2>&1; then
    echo "openssl is required. Run ./start.sh --install-deps or install OpenSSL first." >&2
    exit 1
  fi
}

ensure_controller_identity() {
  ensure_openssl
  local home_state="${HOME:?HOME is required}/.tsh"
  mkdir -p "$home_state" "$SCRIPT_DIR/state"
  chmod 700 "$home_state" "$SCRIPT_DIR/state" 2>/dev/null || true

  local id=""
  if [[ -f "$home_state/controller_id" ]]; then
    id="$(tr -d '[:space:]' < "$home_state/controller_id")"
  elif [[ -f "$SCRIPT_DIR/state/controller_id" ]]; then
    id="$(tr -d '[:space:]' < "$SCRIPT_DIR/state/controller_id")"
  fi
  if [[ -z "$id" ]]; then
    id="ctrl-$(openssl rand -hex 16)"
  fi
  printf '%s\n' "$id" > "$home_state/controller_id"
  printf '%s\n' "$id" > "$SCRIPT_DIR/state/controller_id"
  chmod 600 "$home_state/controller_id" "$SCRIPT_DIR/state/controller_id" 2>/dev/null || true
  export TSH_CONTROLLER_ID="${TSH_CONTROLLER_ID:-$id}"
}

ensure_secret() {
  local var_name="$1"
  local file_path="$2"
  local bytes="$3"
  local value="${!var_name:-}"
  ensure_openssl
  if [[ -z "$value" && -f "$file_path" ]]; then
    value="$(tr -d '[:space:]' < "$file_path")"
  fi
  if [[ -z "$value" ]]; then
    value="$(openssl rand -hex "$bytes")"
  fi
  printf '%s\n' "$value" > "$file_path"
  chmod 600 "$file_path" 2>/dev/null || true
  export "$var_name=$value"
}

# FIX: repair root-owned cert files that were generated with sudo.
# generate_certs.sh does not need sudo; if it was run with sudo, all cert
# files end up owned by root and unreadable by the normal user that runs
# start.sh, which causes the TLS handshake to fail silently.
fix_cert_ownership() {
  local cert_dir="$SCRIPT_DIR/certs"
  [[ -d "$cert_dir" ]] || return 0

  # Check if any cert file is owned by root and unreadable by us.
  local needs_fix=0
  local f
  for f in "$cert_dir/controller.crt" \
            "$cert_dir/controller.key" \
            "$cert_dir/controller_ed25519.key" \
            "$cert_dir/controller_ed25519.pub"; do
    [[ -e "$f" ]] || continue
    if [[ ! -r "$f" ]]; then
      needs_fix=1
      break
    fi
  done

  if [[ "$needs_fix" -eq 1 ]]; then
    echo "[start] WARNING: cert files in $cert_dir are not readable (likely generated with sudo)." >&2
    echo "[start] Attempting to fix ownership with sudo chown ..." >&2
    if sudo chown -R "$(id -u):$(id -g)" "$cert_dir"; then
      echo "[start] Cert ownership fixed." >&2
    else
      echo "[start] ERROR: Could not fix cert ownership. Run manually:" >&2
      echo "  sudo chown -R $(id -un):$(id -gn) $cert_dir" >&2
      exit 1
    fi
  fi
}

ensure_controller_certs() {
  # FIX: repair ownership before readability check so the -r tests below
  # reflect the real state rather than a permission-denied false negative.
  fix_cert_ownership

  if [[ -r "$SCRIPT_DIR/certs/controller.crt" &&
        -r "$SCRIPT_DIR/certs/controller.key" &&
        -r "$SCRIPT_DIR/certs/controller_ed25519.key" &&
        -r "$SCRIPT_DIR/certs/controller_ed25519.pub" ]]; then
    local required_hosts=()
    local required_host
    required_hosts+=("$(api_host_from_url)")
    if [[ -n "${TSH_CONTROLLER_PUBLIC_URL:-}" ]]; then
      local url_no_scheme="${TSH_CONTROLLER_PUBLIC_URL#https://}"
      url_no_scheme="${url_no_scheme#http://}"
      local hostport="${url_no_scheme%%/*}"
      if [[ "$hostport" == \[*\]* ]]; then
        required_host="${hostport#\[}"
        required_host="${required_host%%\]*}"
      elif [[ "$hostport" == *:* ]]; then
        required_host="${hostport%%:*}"
      else
        required_host="$hostport"
      fi
      required_hosts+=("$required_host")
    fi
    local cert_sans
    cert_sans="$(openssl x509 -in "$SCRIPT_DIR/certs/controller.crt" -noout -ext subjectAltName 2>/dev/null || true)"
    local missing_host=""
    for required_host in "${required_hosts[@]}"; do
      if [[ -z "$required_host" || "$required_host" == "0.0.0.0" ||
            "$required_host" == "127."* || "$required_host" == "localhost" ||
            "$required_host" == "::1" ]]; then
        continue
      fi
      if ! grep -Fq "$required_host" <<<"$cert_sans"; then
        missing_host="$required_host"
        break
      fi
    done
    if [[ -z "$missing_host" ]]; then
      return
    fi
    echo "[start] Existing controller certificate is missing SAN for $missing_host; regenerating." >&2
  fi

  # FIX: generate_certs.sh must NOT be called with sudo. Running it as root
  # makes the resulting files owned by root, breaking subsequent reads by the
  # normal user.  Warn loudly if we are currently root.
  if [[ "$(id -u)" -eq 0 ]]; then
    echo "[start] ERROR: Running as root. Do not run start.sh or generate_certs.sh with sudo." >&2
    echo "[start] Run as your normal user account instead." >&2
    exit 1
  fi

  export TSH_API_URL="$API_URL"
  "$SCRIPT_DIR/generate_certs.sh"

  # FIX: verify generation actually produced readable files before continuing.
  local missing=()
  for f in "$SCRIPT_DIR/certs/controller.crt" \
            "$SCRIPT_DIR/certs/controller.key" \
            "$SCRIPT_DIR/certs/controller_ed25519.key" \
            "$SCRIPT_DIR/certs/controller_ed25519.pub"; do
    [[ -r "$f" ]] || missing+=("$f")
  done
  if [[ "${#missing[@]}" -gt 0 ]]; then
    echo "[start] ERROR: Certificate generation failed. Missing or unreadable files:" >&2
    printf '  %s\n' "${missing[@]}" >&2
    exit 1
  fi
}

api_port_from_url() {
  local url_no_scheme="${API_URL#https://}"
  local hostport="${url_no_scheme%%/*}"
  if [[ "$hostport" == *:* ]]; then
    printf '%s\n' "${hostport##*:}"
  else
    printf '443\n'
  fi
}

api_host_from_url() {
  local url_no_scheme="${API_URL#https://}"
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

ensure_controller_public_url() {
  if [[ "$MODE" != "gui" || -n "${TSH_CONTROLLER_PUBLIC_URL:-}" ]]; then
    return
  fi
  if [[ "${TSH_CONTROLLER_LOCAL_ONLY:-0}" == "1" ]]; then
    export TSH_CONTROLLER_PUBLIC_URL="$API_URL"
    echo "[start] Controller public URL: $TSH_CONTROLLER_PUBLIC_URL (local-only)"
    return
  fi
  local public_ip
  public_ip="$(detect_public_ip || true)"
  if [[ -n "$public_ip" ]]; then
    export TSH_CONTROLLER_PUBLIC_URL="https://${public_ip}:$(api_port_from_url)"
    echo "[start] Controller public URL: $TSH_CONTROLLER_PUBLIC_URL"
  else
    echo "[start] Public IP auto-detection unavailable; generated agents will require --url or TSH_CONTROLLER_PUBLIC_URL." >&2
  fi
}

api_bind_addr() {
  if [[ "$API_BIND_ADDR" != "auto" ]]; then
    printf '%s\n' "$API_BIND_ADDR"
    return
  fi
  if [[ "${TSH_CONTROLLER_LOCAL_ONLY:-0}" != "1" ]]; then
    printf '0.0.0.0\n'
    return
  fi
  local host
  host="$(api_host_from_url)"
  case "$host" in
    ""|"localhost"|"127."*|"::1")
      printf '127.0.0.1\n'
      ;;
    *)
      printf '0.0.0.0\n'
      ;;
  esac
}

build_controller_api() {
  local agent_dir
  agent_dir="$(cd "$SCRIPT_DIR/../tinyshell-agent" && pwd)"
  local api_build_dir="${TSH_CONTROLLER_API_BUILD_DIR:-$agent_dir/build-controller-api}"
  local api_bin="$api_build_dir/tsh_controller_api"

  if [[ "$BUILD_MODE" == "always" || ( "$BUILD_MODE" == "auto" && ! -x "$api_bin" ) ]]; then
    if ! command -v cmake >/dev/null 2>&1; then
      echo "cmake is required to build TinyShell controller API." >&2
      exit 1
    fi
    cmake -S "$agent_dir" -B "$api_build_dir" \
      -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
      -DBUILD_TESTING=OFF \
      -DTSH_REQUIRE_AGENT_PANEL=OFF >&2
    cmake --build "$api_build_dir" --target tsh_controller_api \
      -j"$(detect_jobs)" >&2
  fi

  if [[ ! -x "$api_bin" ]]; then
    echo "Controller API binary not found at $api_bin. Run ./start.sh --build." >&2
    exit 1
  fi
  printf '%s\n' "$api_bin"
}

port_open() {
  local host="$1"
  local port="$2"
  (exec 3<>"/dev/tcp/$host/$port") >/dev/null 2>&1
}

start_controller_api() {
  if [[ "$MODE" != "gui" || "$START_API" == "never" ]]; then
    return
  fi

  ensure_controller_certs
  local api_port="${TSH_API_PORT:-$(api_port_from_url)}"
  local bind_addr
  bind_addr="$(api_bind_addr)"
  local check_host="$bind_addr"
  if [[ "$check_host" == "0.0.0.0" || "$check_host" == "::" ]]; then
    check_host="127.0.0.1"
  fi

  if port_open "$check_host" "$api_port"; then
    echo "[start] Controller API already listening on $check_host:$api_port"
    return
  fi

  local api_bin
  api_bin="$(build_controller_api)"
  local log_path="$SCRIPT_DIR/state/controller_api.log"

  export TSH_HTTP_PORT="$api_port"
  export TSH_API_BIND_ADDR="$bind_addr"

  # FIX: resolve cert paths to absolute paths and verify they are readable
  # before exporting them to the controller API process.  In the original
  # code the variables were set unconditionally even when the files did not
  # exist or were root-owned, so the API binary received a path it could not
  # open, which caused the TLS context to fail and the SSL handshake to fail
  # on every incoming connection.
  local default_tls_cert="$SCRIPT_DIR/certs/controller.crt"
  local default_tls_key="$SCRIPT_DIR/certs/controller.key"
  local tls_cert="${TSH_CONTROLLER_TLS_CERT:-${TSH_TLS_CERT:-$default_tls_cert}}"
  local tls_key="${TSH_CONTROLLER_TLS_KEY:-${TSH_TLS_KEY:-$default_tls_key}}"

  if [[ ! -r "$tls_cert" && -r "$default_tls_cert" ]]; then
    echo "[start] WARNING: Ignoring unreadable controller TLS cert override: $tls_cert" >&2
    tls_cert="$default_tls_cert"
  fi
  if [[ ! -r "$tls_key" && -r "$default_tls_key" ]]; then
    echo "[start] WARNING: Ignoring unreadable controller TLS key override: $tls_key" >&2
    tls_key="$default_tls_key"
  fi

  if [[ ! -r "$tls_cert" ]]; then
    echo "[start] ERROR: TLS certificate not readable: $tls_cert" >&2
    echo "[start] Run ./generate_certs.sh (without sudo) or fix ownership with:" >&2
    echo "  sudo chown -R $(id -un):$(id -gn) $SCRIPT_DIR/certs" >&2
    exit 1
  fi
  if [[ ! -r "$tls_key" ]]; then
    echo "[start] ERROR: TLS private key not readable: $tls_key" >&2
    echo "[start] Run ./generate_certs.sh (without sudo) or fix ownership with:" >&2
    echo "  sudo chown -R $(id -un):$(id -gn) $SCRIPT_DIR/certs" >&2
    exit 1
  fi

  export TSH_TLS_CERT="$tls_cert"
  export TSH_TLS_KEY="$tls_key"
  export TSH_AUDIT_LOG="${TSH_AUDIT_LOG:-$SCRIPT_DIR/state/controller_audit.log}"

  "$api_bin" >>"$log_path" 2>&1 &
  CONTROLLER_API_PID=$!
  echo "[start] Controller API pid $CONTROLLER_API_PID, log: $log_path"

  # FIX: print the log tail on startup failure so the operator sees the
  # actual error (e.g. SSL_CTX_use_PrivateKey_file failed) instead of just
  # "did not become ready".
  local ready=0
  for _ in $(seq 1 50); do
    if port_open "$check_host" "$api_port"; then
      ready=1
      break
    fi
    sleep 0.1
  done

  if [[ "$ready" -eq 0 ]]; then
    echo "[start] ERROR: Controller API did not become ready on $check_host:$api_port." >&2
    echo "[start] Last log lines:" >&2
    tail -20 "$log_path" >&2 || true
    exit 1
  fi
}

cleanup_controller_api() {
  if [[ -n "${CONTROLLER_API_PID:-}" ]]; then
    kill "$CONTROLLER_API_PID" >/dev/null 2>&1 || true
    wait "$CONTROLLER_API_PID" >/dev/null 2>&1 || true
  fi
}

prepare_state() {
  mkdir -p "$SCRIPT_DIR/state" "$SCRIPT_DIR/dist"
  chmod 700 "$SCRIPT_DIR/state" 2>/dev/null || true
  ensure_controller_identity
  ensure_controller_public_url
  ensure_secret API_TOKEN "$SCRIPT_DIR/state/api_token" 32
  export TSH_API_TOKEN="$API_TOKEN"
  ensure_secret TSH_ADMIN_TOKEN "$SCRIPT_DIR/state/admin_token" 32
  ensure_secret TSH_VIEWER_TOKEN "$SCRIPT_DIR/state/viewer_token" 32
  if [[ -f "$SCRIPT_DIR/state/controller_id" ]]; then
    chmod 600 "$SCRIPT_DIR/state/controller_id" 2>/dev/null || true
  fi
  if [[ -f "$SCRIPT_DIR/state/agents.json" ]]; then
    chmod 600 "$SCRIPT_DIR/state/agents.json" 2>/dev/null || true
  fi
}

binary_for_mode() {
  case "$MODE" in
    gui) printf '%s/tsh_controller_gui\n' "$BUILD_DIR" ;;
    cli) printf '%s/tsh_controller\n' "$BUILD_DIR" ;;
    *)
      echo "Invalid mode: $MODE" >&2
      exit 2
      ;;
  esac
}

# FIX: warn early if running as root so the user understands why cert
# ownership problems occur before they hit a cryptic SSL error later.
if [[ "$(id -u)" -eq 0 ]]; then
  echo "[start] WARNING: Running as root. This will cause cert files to be" >&2
  echo "[start] owned by root, making them unreadable by the normal user." >&2
  echo "[start] Run start.sh as your normal user account (without sudo)." >&2
fi

install_dependencies
prepare_state

BIN="$(binary_for_mode)"
if [[ "$BUILD_MODE" == "always" || ( "$BUILD_MODE" == "auto" && ! -x "$BIN" ) ]]; then
  build_controller
fi

if [[ ! -x "$BIN" ]]; then
  if [[ "$MODE" == "gui" ]]; then
    echo "GUI binary not found at $BIN. Install Qt development packages, then run ./start.sh --build." >&2
  else
    echo "CLI binary not found at $BIN. Run ./start.sh --build --cli." >&2
  fi
  exit 1
fi

case "$MODE" in
  gui)
    CONTROLLER_API_PID=""
    trap cleanup_controller_api EXIT
    start_controller_api
    GUI_ARGS=(--url "$API_URL")
    if [[ -n "$API_TOKEN" ]]; then
      GUI_ARGS+=(--token "$API_TOKEN")
    fi
    "$BIN" "${GUI_ARGS[@]}" "${EXTRA_ARGS[@]}"
    ;;
  cli)
    export TSH_HOST="$CLI_HOST"
    export TSH_PORT="$CLI_PORT"
    exec "$BIN" "${EXTRA_ARGS[@]}"
    ;;
esac
