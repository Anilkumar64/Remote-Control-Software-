# TinyShell — Controller

This is YOUR software. Only you run this.

The controller lets you:
- Manage all your agents from one GUI
- Generate new agents locked permanently to you
- Run commands on any agent
- View metrics, audit logs, terminals per agent

---

## Dependencies

```bash
# Ubuntu/Debian
sudo apt install cmake build-essential libssl-dev qt6-base-dev
sudo apt install curl

# Fedora/RHEL
sudo dnf install cmake gcc-c++ openssl-devel qt6-qtbase-devel
```

## Build

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

Produces:
- `build/tsh_gui`          ← Qt control panel (main interface)
- `build/tsh_controller`   ← CLI client

## Run

```bash
./build/tsh_gui
```

Or CLI:
```bash
./build/tsh_controller <agent-ip> 4444
```

`start.sh` starts the controller API on `0.0.0.0` in auto mode so generated
agents can reach it from outside the controller host. Set
`TSH_CONTROLLER_LOCAL_ONLY=1` when you intentionally want localhost-only
controller API access.

---

## Creating a new agent

```bash
./generate_certs.sh
./generate_agent.sh \
  --name <agent-name> \
  --controller-id "$(tr -d '[:space:]' < ~/.tsh/controller_id)" \
  --output-dir "dist/<agent-name>"
```

When `--url`/`--controller-url` is omitted, the generator uses
`TSH_CONTROLLER_PUBLIC_URL` when set, otherwise it detects this controller's
public IPv4 address and embeds `https://<public-ip>:8080`. Pass
`--url https://host:port` to override that explicitly.

This compiles a new agent binary hardcoded to call home to YOU only.
Output goes to `dist/<agent-name>/` — copy that folder to the target machine
and run `install_<agent-name>.sh` from inside it.
To rebuild an existing agent without changing its enrollment token, add `--update`.

For public internet enrollment, the URL baked into the agent must be a public
HTTPS endpoint for the controller API, and TCP port `8080` must be reachable
from the agent. CLI command-channel connections still require direct TCP
reachability to the agent's `4444` port; TCP relay/reverse-tunnel support is
not implemented yet.

**Example: deploy to 5 machines**
```bash
CONTROLLER_ID="$(tr -d '[:space:]' < ~/.tsh/controller_id)"
./generate_agent.sh --name web-server-1 --url https://10.0.0.1:8080 --controller-id "$CONTROLLER_ID" --output-dir dist/web-server-1
./generate_agent.sh --name db-server-1  --url https://10.0.0.1:8080 --controller-id "$CONTROLLER_ID" --output-dir dist/db-server-1
./generate_agent.sh --name staging-box  --url https://10.0.0.1:8080 --controller-id "$CONTROLLER_ID" --output-dir dist/staging-box
# Each gets a unique token but all lock to the same controller (you)
```

---

## Structure

```
tinyshell-controller/
├── client/               # CLI client source
├── gui/                  # Full Qt control panel
│   ├── MainWindow.h      # Main window — agent sidebar + tabs
│   ├── AgentTabWidget.h  # Per-agent panel (terminal, metrics, logs)
│   ├── DashboardWidget.h # Overview dashboard
│   └── ...
├── common/               # SecureChannel, ControllerIdentity
│   └── transport/
├── config/
├── generate_agent.sh     # ← CREATE NEW AGENTS HERE
├── generate_certs.sh     # Controller TLS cert generation
├── docs/                 # Production runbooks and incident response
├── ops/                  # Prometheus, alerts, backup helper
├── dist/                 # Generated agent packages (git-ignored)
├── state/                # controller_id, agents.json (git-ignored)
└── CMakeLists.txt
```

## How the lock works

When you run `generate_agent.sh`, it:
1. Reads your TLS cert and computes its SHA-256 fingerprint
2. Generates a random enrollment token unique to this agent
3. Compiles the agent with those values **baked into the binary**:
   ```
   -DTSH_CONTROLLER_URL="https://you:8080"
   -DTSH_CONTROLLER_CERT_SHA256="abc123..."
   -DTSH_AGENT_ENROLLMENT_TOKEN="random..."
   -DTSH_CONTROLLER_ID="your-id"
   ```
4. The agent's `ControllerTrust::is_trusted()` returns true for your ID only
5. The agent's `AgentEnrollment` ignores any config file — uses compiled values
6. Anyone trying to redirect the agent to a different controller is silently rejected
