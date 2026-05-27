# TinyShell Production Runbook

## Required Environment Variables

| Variable | Default | Range | Notes |
|---|---:|---:|---|
| `TSH_API_TOKEN` / `TSH_API_TOKEN_FILE` | none | secret | Required bearer token for the agent HTTPS API. |
| `TSH_ZK_SECRET` / `TSH_ZK_SECRET_FILE` | none | 32+ bytes | Required audit/ledger secret. |
| `TSH_ADMIN_TOKEN` / `TSH_ADMIN_TOKEN_FILE` | none | secret | Full admin API access. Store in a secrets manager and rotate every 90 days. |
| `TSH_VIEWER_TOKEN` / `TSH_VIEWER_TOKEN_FILE` | none | secret | Read-only API/Prometheus access. |
| `TSH_JOB_SIGNING_KEY` / `TSH_JOB_SIGNING_KEY_FILE` | none | secret | Job signing material. |
| `TSH_EXEC_TIMEOUT_MS` | `5000` | `100..30000` | TCP command execution timeout. Recommended production value: `10000`. |
| `TSH_RISK_THRESHOLD` | `70` | `0..100` | Commands scoring at or above this risk are blocked before execution. |
| `TSH_AUDIT_LOG` | `/var/log/tsh/tsh_security_audit.log` | path | Audit log location. |
| `TSH_TLS_CERT` | `certs/server.crt` or `/etc/tsh/server.crt` | path | Agent HTTPS/mTLS certificate depending on component. |
| `TSH_TLS_KEY` | `certs/server.key` or `/etc/tsh/server.key` | path | Matching private key. |

## Certificate Lifecycle

Run `./generate_certs.sh` on the controller before generating agents. The default self-signed certificate is valid for 730 days. Set a calendar reminder 60 days before expiry; certificate rotation changes the SHA-256 pin baked into each agent, so every agent must be rebuilt and redeployed.

For PCI, HIPAA, SOC 2, and similar environments, use a CA-signed certificate from internal PKI or Let's Encrypt instead of the self-signed default.

## Secrets

Generated installers create root-only files under `/etc/tsh/secrets` and load them with systemd credentials:

`api_token`, `zk_secret`, `admin_token`, `viewer_token`, and `job_signing_key`.

`state/agents.json` is a secrets file because it contains enrollment tokens. Do not copy it to shared drives, source control, or unencrypted backups.

## Agent Deletion

Deleting an agent in the controller removes registry and trust state, but the remote process may continue running until stopped. After deleting an agent, stop it on the target host:

```bash
sudo systemctl stop tsh-agent
sudo systemctl disable tsh-agent
```

The planned medium-term improvement is an authenticated `POST /control/agents/{id}/shutdown` flow that asks the agent to terminate before registry deletion.

## Audit Logs

Installers create `/etc/logrotate.d/tsh-agent` for `/var/log/tsh/tsh_security_audit.log`. Ship audit logs off-host with rsyslog/syslog-ng, Filebeat, CloudWatch Logs, or Vector.

Alert on:

| Event | Alert |
|---|---|
| `action=register status=denied` | More than 3 in 60 seconds from one IP. |
| `action=exec_blocked` | Any occurrence. |
| `action=pty_session_start` | Any occurrence in production. |
| `status=error` | More than 10 percent of commands in a 5-minute window. |

## Monitoring

Use `ops/prometheus-scrape.yml` and `ops/prometheus-alerts.yml`. The `/healthz` endpoint is intentionally minimal and unauthenticated; detailed health is available at `/control/health` behind bearer-token RBAC.

Grafana should include panels for active connections, command OK/error rate, p99 latency, and auth failures by IP.

## Backups and Disaster Recovery

Install `ops/tsh-backup` as `/etc/cron.daily/tsh-backup` on the controller and set `TSH_BACKUP_PUBKEY` to your age backup public key.

Recovery procedure:

1. Restore `state/agents.json` and `~/.tsh/trusted_controllers`.
2. Restore or regenerate TLS certificates.
3. Rebuild agents whose certificate pin or token changed.
4. Start the controller and wait for agents to reconnect on their next heartbeat.

## Dependency Patching

Subscribe to OpenSSL security advisories, Qt security bulletins, and your OS security mailing list.

Patch SLA:

| Severity | Action |
|---|---|
| High/Critical | Rebuild and redeploy within 48 hours. |
| Medium | Rebuild at the next scheduled maintenance window. |

Check the build machine with `openssl version -a`. Use OpenSSL 3.0.x LTS or newer; OpenSSL 1.1.1 is end-of-life.

## Access Control

Store `TSH_ADMIN_TOKEN` in a secrets manager with access limited to named individuals. Use `TSH_VIEWER_TOKEN` for dashboards and read-only on-call workflows. Review admin-token access and rotate the token every 90 days.

## Penetration Test Scope

Before production exposure, run a 2-3 day test covering port scanning, TLS protocol/cipher review, token brute force, pairing-code entropy, replay attempts, viewer-token authorization boundaries, parser and HTTP body fuzzing, fake-controller registration, and redirect attempts.

## Fleet Updates

Agent versions are reported in `/control/agents`. To rebuild an existing agent without changing its enrollment token:

```bash
./generate_agent.sh --update --name <agent-name> --url https://<controller>:8080
```

Redeploy the generated package and confirm the reported version in the controller GUI.
