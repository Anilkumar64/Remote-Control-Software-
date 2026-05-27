# TinyShell — Agent

**DO NOT build this manually.**

This package is compiled by your controller using `generate_agent.sh`.
The build process bakes your controller's URL and certificate fingerprint
directly into the binary. The resulting agent:

- Calls home ONLY to your controller
- Rejects any other controller that tries to connect
- Cannot be redirected by editing config files
- Runs as a locked-down systemd service
- Writes audit logs to `/var/log/tsh/tsh_security_audit.log`
- Disables interactive PTY support unless built with `-DTSH_ALLOW_PTY=ON`

---

## How to deploy a new agent

On YOUR controller machine:

```bash
cd tinyshell-controller/
./generate_agent.sh --name prod-server-01
```

This produces:
```
dist/prod-server-01/
  ├── tsh_agent           ← compiled binary, locked to your controller
  ├── install_prod-server-01.sh
  ├── agent_certs/        ← per-agent TLS certificate and key
  └── agent_api_token.txt ← copied back into the controller registry
```

Copy that folder to the target machine, then:

```bash
sudo bash install_prod-server-01.sh
```

The agent installs as a systemd service and immediately starts calling home to you.

---

## What's included

```
tinyshell-agent/
├── server/          # Agent daemon (listen, execute, report)
├── gui/             # Local status panel (optional, needs Qt)
├── common/          # SecureChannel, Parser, ProcReader
│   └── transport/
├── config/
│   ├── tsh_config.h
│   └── AgentBirthConfig.h   ← compile-time lock (never edit manually)
└── CMakeLists.txt           ← requires birth defines from generate_agent.sh
```

## Security guarantees

| Property | How it's enforced |
|---|---|
| Calls home to one controller only | URL baked in at compile time via `-DTSH_CONTROLLER_URL` |
| Rejects other controllers | `ControllerTrust::is_trusted()` checks birth ID only |
| Cert pinning | TLS cert SHA-256 baked in, verified on every connection |
| No runtime redirect | `AgentEnrollment` ignores `controller_enrollment.json` entirely |
| Locked service account | systemd runs agent as `tsh-agent` user, no shell, no home |
| Command risk gate | `RiskScorer` blocks commands at `TSH_RISK_THRESHOLD` before execution |
