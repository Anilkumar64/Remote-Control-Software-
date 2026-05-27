# TinyShell (tsh)

> A remote agent management system — generate a birth-locked agent, install it on any machine, and control it from your controller over a secure encrypted channel.

---

## What is TinyShell?

TinyShell is a remote agent and controller system written in C++. The controller lives on your machine. You generate a lightweight agent binary from it, copy it to any target machine, run the installer, and from that point forward you have a live secure connection into that machine — a terminal, system metrics, logs, and full remote access.

The agent is **birth-locked** — the controller URL, certificate fingerprint, and enrollment token are compiled directly into the binary at generation time. The agent knows exactly one controller and will never talk to anything else. It calls home through firewalls and NAT using STUN discovery, and it keeps itself alive automatically.

In plain terms: it is a compact, auditable remote management platform that a student built from scratch starting with a single socket.

---

## Why I Built This

I started this as a socket programming exercise — just a client sending a string to a server and printing the response. Over six months it turned into this. Every component was added because I hit a real problem: I needed auth, so I added tokens. Agents kept dying, so I added self-healing. They were behind NAT, so I added STUN. I wanted to track what ran, so I added an audit log. I never planned for it to be this — it just grew. Looking back, it taught me more about systems programming than anything I have read.

---

## Screenshots

### Controller Dashboard
The main control panel showing connected agents, network activity, and recent events.

![Controller Dashboard](screenshots/01_controller_dashboard_connected.png)

---

### Multi-Agent View
Controller managing multiple agents simultaneously — each with its own status and connection state.

![Multi Agent View](screenshots/manual-phase0-20260527/screenshots/controller_gui_main.png)

---

### Creating a New Agent — Empty Dialog
Click **+ New Agent**, give it a nickname, and the controller compiles a birth-locked binary for that specific machine.

![New Agent Dialog Empty](screenshots/02_new_agent_dialog_empty.png)

---

### Creating a New Agent — Filled
Agent nickname entered, ready to build.

![New Agent Dialog Filled](screenshots/03_new_agent_dialog_filled.png)

---

### Agent Build in Progress
The controller compiles the agent binary in real time. The build log streams live into the dialog.

![Agent Build Started](screenshots/04_agent_build_started.png)

---

### Agent Bundle Ready
Build complete. The controller shows the exact command to run on the target machine to install the agent.

![Agent Bundle Ready](screenshots/05_agent_bundle_ready_success.png)

---

### Agent Connected — Pending Approval
The agent installed on the remote machine, called home, and is now waiting for the controller to approve it. The controller sees live CPU, RAM, and disk stats even before approval.

![Agent Pending Approval](screenshots/06_remote_agent_pending_approval.png)

---

### Agent Approved and Online
Agent approved. Status changes to **ONLINE**. The Terminal, Logs, Files, System, and Mutations tabs are now active.

![Agent Approved Online](screenshots/07_agent_approved_online_with_sync_history.png)

---

### Remote Command Confirmation
Before any command runs on the remote machine, the controller asks for explicit confirmation. The agent name and command are shown clearly.

![Terminal Remote Command Confirmation](screenshots/08_terminal_remote_command_confirmation.png)

---

### Agent Panel (Agent Side)
The agent exposes its own local panel showing identity, controller link, command audit history, and live events.

![Agent Panel Main](screenshots/manual-phase0-20260527/screenshots/agent_panel_main.png)

---

## Architecture

```mermaid
flowchart LR
    Controller["Controller\n(GUI + API)"]
    Agent["Agent\n(target machine)"]
    STUN["STUN Server\n(NAT discovery)"]
    DB["Agent Registry\n(enrollment tickets)"]

    Controller -->|"generate birth-locked binary"| Agent
    Agent -->|"STUN discover public IP"| STUN
    Agent -->|"POST /control/agent/enroll\n(TLS + cert pin)"| Controller
    Controller -->|"approve / deny"| DB
    Controller -->|"shell / commands / metrics"| Agent
    Agent -->|"heartbeat every N seconds"| Controller
```

**Enrollment flow:** agent starts → discovers public IP via STUN → posts enrollment heartbeat to `/control/agent/enroll` with cert-pinned TLS → controller validates token → marks agent as pending → operator approves → agent is live.

**Command flow:** controller GUI sends command → HTTP API authorizes by role → command dispatched to agent → agent parses, risk-scores, executes under sandbox → result returned and logged.

**NAT traversal:** agent runs STUN discovery at startup and on a refresh interval. Public IP and port go into every heartbeat. If the agent is behind hard NAT, TURN relay credentials can be baked into the birth config.

---

## Components

| Component | What it does |
|---|---|
| **Controller** | Qt GUI + HTTPS API. Hosts the agent registry, issues enrollment tickets, manages agent lifecycle, streams terminal sessions. |
| **Agent** | The generated, birth-locked runtime. Enrolls, heartbeats, executes commands, runs mutations, persists offline events. |
| **SecureChannel** | TLS channel with nonce-based replay protection. Wraps TCP/UDP transports for the command channel between controller and agent. |
| **AgentEnrollment** | The call-home loop. Birth-locked to one controller URL. Pins the controller cert by SHA-256. Persists pending sync packages when offline and flushes them on reconnect. |
| **SelfHealingEngine** | Watches the agent process, network connection, and storage. Heals components automatically. In emergency mode calls `execv()` to replace the process image with a fresh copy of itself. |
| **MutationGene** | Evaluates performance rules, triggers `PendingMutation` objects, submits them to `ShadowRunner`, applies cooldowns, and records outcomes back to the controller. |
| **ShadowRunner** | Applies a config mutation and runs a measured before/after performance window. Promotes the change if metrics improve, rolls back via `RollbackStack` if they do not. |
| **NatTraversal** | STUN discovery + TURN integration. Discovers the agent's public endpoint before first enrollment beacon. |
| **HttpApi** | Embedded HTTPS API used by both controller and agent. Handles enrollment, reachout, mutation submission, healing history, execution events, and registry management. |
| **GUI Dashboard** | Qt-based controller UI. Issue enrollment tickets, approve agents, view traces and audit logs, open terminal sessions, monitor system metrics. |

---

## Key Features

- **Birth-locked agents** — controller URL, controller ID, and cert SHA-256 are compiled into `AgentBirthConfig.h` at generation time. Cannot be changed at runtime.
- **Certificate pinning on enrollment** — agent verifies the controller's TLS cert SHA-256 before accepting any response.
- **Pending sync persistence** — offline events (mutations, heal actions, commands) persist in `~/.tsh/pending_sync.json` and are flushed on next successful enrollment.
- **Shadow-window mutation testing** — `ShadowRunner` runs a measured before/after window and promotes or rolls back config changes based on real performance data.
- **`execv()` self-restart** — `SelfHealingEngine` can replace its own process image in-place using `execv()` after verifying binary integrity via SHA-256.
- **STUN/TURN NAT traversal** — agents work behind firewalls and NAT without inbound port forwarding.
- **Three-role HTTP auth** — `viewer`, `operator`, `admin` bearer tokens with constant-time comparison and per-token rate limiting.
- **Nonce replay protection** — `NonceGate` generates timestamped UUID nonces and keeps a replay cache with TTL to block replays and clock-skew attacks.
- **Structured audit log** — all execution, security, and healing events are written to structured files and exposed to the GUI.
- **Permission confirmation dialog** — controller must confirm before any command runs on a remote agent. Approval is remembered per-session per-agent.
- **Clean remote uninstall** — controller can trigger a full self-removal: closes sessions, stops services, deletes binary, config, systemd unit, logs, and calls `exit(0)`.

---

## Tech Stack

- **Language:** C++17
- **Build:** CMake
- **Crypto:** OpenSSL (TLS, SHA-256, Ed25519 via EVP)
- **Networking:** BSD sockets, custom STUN client, optional TURN
- **UI:** Qt (controller GUI and agent panel)
- **Platform:** Linux

---

## Project Structure

```
.
├── common/                  # Shared libraries used by both controller and agent
│   ├── SecureChannel.h/cpp  # TLS channel + nonce replay protection
│   ├── NonceGate.h/cpp      # Nonce generation and replay cache
│   ├── Parser.h/cpp         # Command parser and AST
│   ├── AstSigner.h          # AST signing helpers
│   ├── FastFileLoader.h     # Efficient file reading
│   ├── ProcReader.h/cpp     # /proc reader for system metrics
│   └── transport/           # ITransport, TCP, UDP, STUN, TURN, NAT traversal
├── config/
│   ├── tsh_config.h         # All environment variable config with defaults
│   └── AgentBirthConfig.h.template  # Birth-lock template (filled at agent generation)
├── server/                  # Agent runtime
│   ├── main.cpp             # Agent entry point
│   ├── Server.h/cpp         # Main server loop
│   ├── HttpApi.h            # Full HTTPS API (routing, auth, handlers)
│   ├── AgentEnrollment.h    # Call-home loop and heartbeat
│   ├── AgentIdentity.h/cpp  # Agent UUID and metadata
│   ├── SelfHealingEngine.h/cpp  # Process/network/storage watchdog
│   ├── MutationGene.h/cpp   # Mutation rule evaluator
│   ├── ShadowRunner.h/cpp   # Shadow-window mutation tester
│   ├── RollbackStack.h/cpp  # Config snapshot and rollback
│   ├── PerformanceSampler.h/cpp  # CPU/RAM/IO metrics from /proc
│   ├── RiskScorer.h         # Command risk scoring
│   ├── ExecutionSandbox.h   # seccomp + resource limits for child processes
│   ├── RootShell.h/cpp      # Admin PTY session
│   ├── PtySession.h/cpp     # Standard PTY session
│   ├── StructuredAuditLogger.h/cpp  # Audit log writer
│   ├── ExecutionEventBus.h/cpp      # Internal event bus
│   ├── UninstallSequence.h/cpp      # Remote self-removal
│   └── controller_api_main.cpp      # Controller-mode API entry point
└── gui/                     # Qt controller GUI
    ├── main_server_gui.cpp  # GUI entry point
    ├── ApiClient.h          # HTTP client wrapping QNetworkAccessManager
    ├── ServerControlPanel.h # Main controller window
    ├── AgentOverviewWidget.h
    ├── AuditLogPanel.h
    ├── ConnectionRequestWidget.h
    ├── ExecutionEventStreamWidget.h
    ├── ServerSysinfoWidget.h
    ├── TrafficGraphWidget.h
    ├── MetricCard.h
    └── TshStyle.h
```

---

## Build and Run

**Prerequisites:** CMake, GCC or Clang, OpenSSL dev headers, Qt5/Qt6 dev headers.

```bash
# Clone and build
git clone <your-repo-url>
cd tinyshell
mkdir -p build && cd build
cmake ..
cmake --build . --target all -- -j$(nproc)
```

**Run the controller:**
```bash
export TSH_API_TOKEN=your-secret-token
export TSH_ADMIN_TOKEN=your-admin-token
./tsh_controller_gui
```

**Generate an agent from the controller GUI:**
1. Click **+ New Agent**
2. Enter a nickname for the target machine
3. Wait for the build log to complete
4. Copy the generated `dist/<agent-name>/` folder to the target machine
5. On the target machine run:
```bash
sudo bash install_<agent-name>.sh
```

The agent installs, starts, and calls home. Approve it in the controller GUI.

---

## Configuration

All configuration is via environment variables. No config files on disk.

| Variable | Default | Purpose |
|---|---|---|
| `TSH_PORT` | `4444` | Agent TCP port |
| `TSH_HTTP_PORT` | `8080` | Agent HTTPS API port |
| `TSH_BIND_ADDR` | `0.0.0.0` | Agent TCP bind address |
| `TSH_API_BIND_ADDR` | `0.0.0.0` | HTTPS API bind address |
| `TSH_API_TOKEN` | *(required)* | Primary API bearer token |
| `TSH_ADMIN_TOKEN` | `""` | Admin role bearer token |
| `TSH_VIEWER_TOKEN` | `""` | Read-only bearer token |
| `TSH_AUDIT_LOG` | `/var/log/tsh/audit.log` | Audit log path |
| `TSH_RISK_THRESHOLD` | `70` | Risk score above which commands are blocked |
| `TSH_EXEC_TIMEOUT_MS` | `5000` | Command execution timeout |
| `TSH_MAX_TCP_CLIENTS` | `256` | Max simultaneous TCP connections |
| `TSH_TCP_IO_TIMEOUT_SEC` | `30` | TCP I/O timeout |
| `TSH_DISABLE_HTTP_EXEC` | `false` | Disable the `/exec` HTTP endpoint |

---

## API Reference

All endpoints require a Bearer token. Roles: `viewer` (read-only), `operator` (normal ops), `admin` (full access).

| Method | Path | Role | Description |
|---|---|---|---|
| GET | `/healthz` | none | Health check |
| GET | `/agent-info` | viewer+ | Agent identity and metadata |
| GET | `/metrics` | viewer+ | Prometheus-format metrics |
| GET | `/audit-log` | viewer+ | Structured audit log |
| GET | `/control/health` | viewer+ | Agent uptime and active request count |
| GET | `/control/events` | viewer+ | Execution event stream |
| GET | `/control/workers` | viewer+ | Worker thread status |
| GET | `/control/sysinfo` | viewer+ | Full system info (CPU, RAM, disk, network) |
| GET | `/control/security` | viewer+ | Security events log |
| GET | `/control/traces` | viewer+ | Execution traces |
| GET | `/control/connected` | viewer+ | Currently connected controllers |
| GET | `/control/agents` | viewer+ | List all registered agents |
| GET | `/control/agents/{id}` | viewer+ | Single agent record |
| GET | `/control/mutation/status` | viewer+ | Current mutation runtime status |
| GET | `/control/healing/history` | operator+ | Self-healing event history |
| GET | `/control/agent/source` | operator+ | Download agent source archive |
| POST | `/exec` | operator+ | Execute a command on the agent |
| POST | `/control/agent/enroll` | agent | Agent enrollment and heartbeat |
| POST | `/control/bond/reachout` | operator+ | Force agent to reconnect immediately |
| POST | `/control/agents/approve` | operator+ | Approve a pending agent |
| POST | `/control/agents/delete` | operator+ | Remove an agent from registry |
| POST | `/control/agents/{id}/rename` | operator+ | Rename an agent |
| POST | `/control/agent/uninstall` | admin | Trigger remote self-uninstall |
| POST | `/control/mutate` | admin | Submit a signed mutation |
| POST | `/control/trust` | admin | Add a trusted controller |
| POST | `/control/enrollment/create` | admin | Create a new enrollment ticket |
| POST | `/control/turn/credentials` | admin | Issue TURN credentials |

---

## Security Model

**Three token roles:** `viewer`, `operator`, `admin`. Each maps to a different `TSH_*_TOKEN` environment variable. Token comparison uses constant-time SHA-256 comparison to prevent timing attacks. Role permissions are enforced inside the API by `role_has_permission()`.

**Birth-locking:** the controller URL, controller ID, and controller certificate SHA-256 are compiled into `AgentBirthConfig.h` at agent generation time. The agent exits immediately if these are empty. No runtime config file can redirect an agent to a different controller.

**Certificate pinning:** during TLS enrollment the agent verifies the controller's certificate SHA-256 against the compiled pin. A MITM with a different cert is rejected.

**Nonce replay protection:** `NonceGate` generates timestamped UUID nonces signed with Ed25519, keeps an in-memory replay cache with TTL, and rejects replays and requests with large clock skews.

**Rate limiting:** the HTTP API enforces separate per-IP and per-token rate limits for reads, writes, and auth attempts.

**Execution sandboxing:** child processes forked for command execution run under Linux seccomp filters and `RLIMIT_*` resource limits (CPU, memory, file size, process count, open files).

**Audit trail:** all execution, security violation, and healing events are written to a structured audit log and exposed to the controller GUI.

---

## What I Learned

Six months of building this taught me things I could not have learned any other way. I learned that certificate pinning is three lines of OpenSSL but getting it right matters completely. I learned that offline sync and bounded payloads are not optional — they are the difference between a system that works over a real network and one that falls apart. I learned that `execv()` can replace a running process in-place and that this is one of the most useful things Linux lets you do. I learned that a project that grows organically like this one did will eventually become harder to understand than one designed upfront — and that is a lesson worth having learned on a personal project rather than on a team.

---

## Future Improvements

1. Strict seccomp policy around all execution paths and the mutation shadow runner.
2. Mutual TLS (client certificates) for controller → agent reachout to reduce reliance on bearer tokens for sensitive operations.
3. Move mutation and healing history into a compact binary journal instead of growing JSON files.
4. Automated integration tests with a network-simulated NAT environment and a TURN server emulator for reliable CI coverage.

---

## License

Personal / student project. All rights reserved.
