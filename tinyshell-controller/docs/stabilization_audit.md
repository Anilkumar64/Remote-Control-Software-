# TinyShell Stabilization Audit

## Scope

This pass focused on authorized controller-agent reliability: public controller
reachability, generated-agent controller URL embedding, enrollment/reconnect
behavior, stale NAT metadata, sync acknowledgment integrity, and regression
coverage for recurring hidden bugs.

## Root Causes Found

- Generated agents could be pointed at `127.0.0.1` when created from a GUI using
  the local controller URL. The generator now auto-detects a public controller
  URL unless an explicit URL is supplied.
- `start.sh` could bind the controller API to localhost while generated agents
  used a public URL. Auto mode now binds the API to `0.0.0.0`; set
  `TSH_CONTROLLER_LOCAL_ONLY=1` for local-only operation.
- Agent enrollment used blocking TCP connects. A blackholed controller endpoint
  could freeze the enrollment loop and hide reconnect bugs. Enrollment now uses
  bounded TCP connect and socket I/O timeouts.
- Enrollment writes used a single `SSL_write`, allowing partial request writes
  under pressure. Requests are now written fully.
- Offline duration was inflated by retry count rather than wall-clock time. This
  caused false absence thresholds and misleading sync summaries. Duration now
  derives from `offline_since_`.
- Public STUN/NAT metadata was discovered once at startup and could become stale
  after IP changes. The enrollment loop and self-healing engine now refresh and
  propagate endpoint changes.
- Controller sync ACKs were computed before enrollment token validation. Invalid
  enrollment requests can no longer create sync acknowledgments or sync log
  entries.
- Controller registry fields such as `public_ip` and TURN metadata could remain
  stale when an agent later reported empty values. The controller now clears
  those fields when the current heartbeat includes empty values.

## Regression Coverage

`test_enrollment_resilience` guards:

- bounded enrollment connect and I/O behavior,
- full SSL request writes,
- wall-clock offline-duration tracking,
- periodic public endpoint refresh,
- token validation before sync ACK,
- clearing stale public endpoint metadata.

## Remaining Production Validation

The automated suite validates source contracts and local builds. Full production
sign-off still requires a live environment with a reachable public controller
IP, firewall/NAT rules, agent deployment hosts, controller restart drills,
network interruption tests, and GUI screenshots from those live workflows.
