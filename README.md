TinyShell (tsh)

Project Title and Tagline

TinyShell — small remote agent runtime, designed for safe enrollment, mutation testing, and automated self-healing.

What is TinyShell?

TinyShell (tsh) is a research-grade remote agent and controller system. An operator-run controller issues short-lived management tokens and a generated, "birth-locked" agent binary is installed on a target host. The agent calls home over TLS to the controller, reports health/metrics, receives commands, and can run controlled runtime experiments ("mutations") inside a confined shadow window to validate changes before committing them. The system is designed for demonstrable engineering work: certificate pinning, replay-protected nonces, offline sync of important events, and an audit trail for approvals and self-healing decisions.

In plain terms for a recruiter: this is a compact remote management platform — think a tiny, auditable remote agent that only talks to its controller, can self-recover, and can safely test small runtime changes under observation.

Why I Built This

I started this as a socket programming exercise and over six months it turned into a compact remote agent platform. I needed something small I could understand top-to-bottom: how an agent authenticates, how the controller verifies and records events, and how a live process can safely test small tweaks without risking production. The project grew organically: I added enrollment tokens, cert pinning, mutation shadowing, a self-healing engine, a tiny HTTPS API, and a Qt-based controller GUI as each problem came up.

Architecture

```mermaid
flowchart LR
  ControllerAPI[Controller (API + GUI)] <-->|HTTPS /bearer token| HttpApi
  ControllerAPI <-->|reachout (POST /control/bond/reachout)| Agent
  Agent <-->|enrollment POST /control/agent/enroll| HttpApi
  Agent -- MTLS/STS --> AgentProcess[Agent Runtime]
  AgentProcess -->|commands / pipelines| Executor
  AgentProcess -->|mutation shadow window| ShadowRunner
  Agent -- STUN/TURN --> NatTraversal[STUN/TURN servers]
```

Controller ↔ Agent communication: controller exposes an HTTPS control API (the GUI and background services call it). The controller may also proactively reach out to an agent's public HTTP endpoint to prompt immediate reconnects.

Enrollment flow: the generated agent is "birth-locked" with a controller URL, enrollment token, and controller cert pin (compile-time). On startup the agent posts a JSON heartbeat to `/control/agent/enroll` carrying health, pending syncs and optionally the enrollment token (only on first contact). The controller validates the ticket, stores agent registry state, and returns `sync_ack` to clear pending offline syncs.

Command execution flow: the HTTPS API and controller GUI authorize requests with role-scoped bearer tokens (`viewer` / `operator` / `admin`). Approved commands are dispatched to the target agent which parses pipelines, scores them with the `RiskScorer`, and executes safe commands under timeouts and an execution guard.

NAT traversal: agents run STUN discovery and optionally use TURN credentials baked into the agent birth config. The agent reports discovered public IP/ports in enrollment payloads; if TURN is missing the agent records a `nat_traversal_risk` and the controller may use reachout or TURN-assisted paths.

Components (brief)
- Controller: management API and Qt GUI. Hosts the agent registry, enrollment tickets, and the web endpoints controllers use to reach agents.
- Agent: the generated, birth-locked runtime that performs enrollment, executes commands, runs mutation tests, and records healing history.
- SecureChannel: TLS-based secure channel and handshake helpers; agent enforces controller certificate pinning on enrollment and the controller verifies bearer tokens.
- AgentEnrollment: birth-locked call-home loop that builds heartbeat JSON, pins controller cert by SHA-256, persists pending sync packages, and drives reconnect/offline recovery.
- SelfHealingEngine: periodic integrity checks (process, network, storage), heals components (restart HTTP API) and records healing history for controller sync.
- MutationGene: sampler + evaluator that triggers `PendingMutation` objects according to a birth rulebook, submits them to the `ShadowRunner`, applies cooldowns and records final outcomes into pending syncs.
- NatTraversal: STUN discovery and TURN integration used to discover and report public endpoints and to reduce reachability risk.
- HttpApi: embedded HTTPS/MTLS API used by controller and agent for enrollment, reachout, mutation submission, healing history, and registry management.
- GUI Dashboard: Qt-based controller UI for issuing enrollment tickets, approving agents, viewing traces, and sending commands.

Key Features
- Birth-locked agents: controller URL, controller ID and cert SHA-256 are baked into generated agents at build time via `AgentBirthConfig.h`.
- Enrollment heartbeat with cert pinning: agent posts JSON to `/control/agent/enroll` and verifies the controller cert SHA-256 before accepting the response.
- Pending sync persistence: offline events (mutations/applied/heal events/commands) persist in `~/.tsh/pending_sync.json` and are sent on next successful enrollment.
- Shadow-window mutation testing: `ShadowRunner` runs a measured before/after window and either promotes or rolls back changes; results are recorded and synced back to the controller.
- Rollback stack: `RollbackStack` integration ensures safe reversion when a mutation fails correctness checks.
- Self-healing with execv fallback: `SelfHealingEngine` can restart components and, in emergency, `execv` the agent binary (with integrity check) to attempt a clean restart.
- STUN/TURN NAT support: STUN discovery with TURN credentials optional in the birth config; agent reports `nat_traversal_risk` when TURN is missing.
- Role-based HTTP API auth: three roles (`viewer`, `operator`, `admin`) implemented as separate bearer tokens with constant-time verification and per-token rate limiting.
- Nonce replay protection: `NonceGate` produces and verifies timestamped UUID nonces, rejecting replays and timestamp-skewed requests.
- Audit and tracing: execution events, security violations, and healing/mutation history are written to structured audit files and exposed to the GUI.

Tech Stack
- Language: Modern C++ (C++17/C++20 in places).
- Build: CMake + Ninja/Make.
- Crypto: OpenSSL (TLS, SHA-256, Ed25519 via EVP functions).
- Networking: BSD sockets, STUN client implementation, optional TURN.
- UI: Qt for the controller GUI.

Project Structure

```
./
├── tinyshell-agent/           # Agent runtime (daemon, server-side helpers, tests)
│   ├── config/               # `tsh_config.h`, `AgentBirthConfig.h` (generated)
│   ├── server/               # Agent runtime components (Enrollment, HttpApi, MutationGene, SelfHealing)
│   └── tests/                # Unit and integration tests
├── tinyshell-controller/     # GUI, controller API helpers, bond-keeper
├── common/                   # Shared libs (NonceGate, SecureChannel, Parser, transport)
├── build/                    # build artifacts (CMake outputs)
└── docs/                     # design notes and Doxygen config
```

Refer to `tinyshell-agent/config/AgentBirthConfig.h` for the generated birth-time settings.

Build and Run

Prerequisites: CMake, a C++ toolchain (GCC/Clang), OpenSSL, Qt (for GUI builds).

Build the controller and agent (top-level):

```bash
# from repo root
mkdir -p build && cd build
cmake ..
cmake --build . --target all -- -j$(nproc)
```

Controller: after build, run the controller GUI or API binary in `tinyshell-controller/` (the GUI reads `TSH_API_TOKEN` for controller operations).

Generate an agent (on the controller machine):

```bash
cd tinyshell-controller
./generate_agent.sh --name my-agent-01
# copy dist/my-agent-01/ to the target host and run the provided installer
```

Agent: the generated agent binary contains a compiled `AgentBirthConfig.h` and will fail fast if `CONTROLLER_URL` or `ENROLLMENT_TOKEN` is not set.

Configuration

Environment variables (selection used by core runtimes):

| Variable | Default | Purpose |
|---|---:|---|
| `TSH_PORT` | `4444` | Agent TCP port for shell/mtls services |
| `TSH_HTTP_PORT` | `8080` | HTTPS API port |
| `TSH_API_TOKEN` | (none) | Primary controller API token (required for API startup) |
| `TSH_ADMIN_TOKEN` | `""` | Admin-level bearer token |
| `TSH_VIEWER_TOKEN` | `""` | Read-only bearer token |
| `TSH_TLS_CERT` / `TSH_TLS_KEY` | `certs/server.crt` / `certs/server.key` | HTTPS API cert/key paths |
| `TSH_AUDIT_LOG` | `/var/log/tsh/audit.log` | Audit log path |
| `TSH_ENROLLMENT_CONNECT_TIMEOUT_MS` | `5000` | TCP connect timeout for enrollment |
| `TSH_ENROLLMENT_IO_TIMEOUT_SEC` | `10` | IO timeout for enrollment TLS reads/writes |
| `TSH_PUBLIC_ENDPOINT_REFRESH_SEC` | `60` | STUN refresh interval |
| `TSH_OFFLINE_RECOVERY_INTERVAL_SEC` | `60` | Offline recovery polling |
| `TSH_RATE_LIMIT_RPM` | `60` | Write request rate limit |
| `TSH_READ_RATE_LIMIT_RPM` | `900` | Read request rate limit |
| `TSH_AUTH_RATE_LIMIT_RPM` | `120` | Auth attempts rate limit |

See `tinyshell-agent/config/tsh_config.h` for the loader helpers and other defaults.

API Reference (controller HTTPS API)

Note: all controller API requests use Bearer tokens. Roles: `viewer` (read-only), `operator` (normal ops), `admin` (full access).

| Method | Path | Auth role | What it does |
|---|---|---|---|
| POST | `/control/agent/enroll` | agent (birth) | Agent enrollment / heartbeat. Controller validates token/ticket, ingests pending sync and returns `sync_ack`. |
| POST | `/control/bond/reachout` | controller operator/admin | Controller reaches an agent (via reported public endpoint) to request immediate reconnect. |
| GET | `/control/agents` | viewer/operator/admin | List registered agents and metadata. |
| GET | `/control/agents/{agent_id}` | viewer/operator/admin | Get a single agent record, mutation/healing history. |
| POST | `/control/agents/{agent_id}/exec` | operator/admin | Send a command or pipeline to the agent (rate-limited, risk-scored). |
| POST | `/control/mutation` | operator/admin | Submit a signed mutation for evaluation (controller-side endpoints coordinate this flow). |
| GET | `/control/healing` | viewer/operator/admin | Read healing history exposed by agents. |
| GET | `/control/events` | viewer/operator/admin | Long-poll / fetch execution events / security events |

Security Model

- Three token roles: `viewer`, `operator`, and `admin`. Tokens are compared in constant time (SHA-256 + CRYPTO_memcmp) and map to role-based permissions enforced by `role_has_permission()` inside the HTTPS API.
- Birth-locking: generated agents have controller URL, controller ID and controller certificate fingerprint compiled into `AgentBirthConfig.h`. The agent refuses to enroll if those fields are missing; the controller cannot be changed at runtime.
- Controller cert pinning: during enrollment the agent performs a TLS handshake and verifies the peer certificate's SHA-256 equals the compiled pin.
- Nonce replay protection: `NonceGate` generates timestamped UUID nonces, signs/verifies them with Ed25519, and keeps an in-memory replay cache with TTL to block replays and large clock skews.
- Request rate limits: the `HttpApi` enforces per-IP and per-token rate limiting for reads and writes and separate auth attempt limits.
- Audit trail: all execution/security/healing events are pushed into `ExecutionEventBus`, persisted to audit files, and exposed via the API for operator review.
- Seccomp / sandboxing: the repository includes build-time hooks and dependencies for process sandboxing; however, a full system-wide seccomp policy is not bundled in the generated agent by default. The design anticipates adding strict seccomp filters around command execution and the mutation shadow runner as a next-hardening step.

What I Learned

I learned how many small decisions add up when building a secure remote runtime: certificate pinning is simple but critical, offline sync and bounded payloads prevent surprising 413s, a replay cache plus timestamped nonces are straightforward and effective, and mutation testing needs careful rollback primitives to be useful. Architecturally I learned to prefer small, well-instrumented components that communicate via explicit, versioned JSON instead of ad-hoc shelling.

Future Improvements

1. Implement and ship a strict seccomp policy for execution paths and the shadow runner.
2. Add optional mutual TLS (client certs) for controller → agent reachout to reduce reliance on bearer tokens for sensitive operations.
3. Move large state (mutation/healing history) into a compact binary journal to avoid JSON growth and controller 413 edge cases.
4. Improve test harnesses to include network-simulated NAT scenarios and TURN server emulation for more reliable CI coverage.

---

If you want, I can also run the build locally in this workspace or extract a shorter recruiter-facing one-page summary.
