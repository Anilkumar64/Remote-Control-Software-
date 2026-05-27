# TinyShell GUI Acceptance Test Report

Date: 2026-05-27
Tester: Codex
Build: `tinyshell-controller/build-user/tsh_controller_gui` present; GUI not launched
Agent Host: local loopback used for reachability precheck (`127.0.0.1`)

## Pre-Test Results

| ID | Result | Evidence |
|---|---|---|
| P1 | FAIL | `./start.sh --gui --no-build` exited before GUI launch with `./start.sh: line 205: /home/anilreddy/Desktop/Remote Software/tinyshell-controller/state/controller_id: Permission denied`. |
| P2 | FAIL | `state` is `drwx------ root root`; current user cannot list it. `controller_api.log` was not readable or not present from the current user context. |
| P3 | FAIL | `ss -tlnp | grep 8080` returned no LISTEN entry. |
| P4 | PASS | `ping -c 3 127.0.0.1` succeeded with 3 transmitted, 3 received, 0% packet loss. |

Screenshot evidence: `pretest_failure_terminal.png`

## Module Results

| Module | Result | Evidence |
|---|---|---|
| M1 Application Launch | FAIL | Blocked by P1 startup failure; no window appeared. |
| M2 Dashboard | SKIP | Dependent on controller GUI launch. |
| M3 Agent Creation | SKIP | Dependent on controller GUI launch. |
| M4 Agent Connection | SKIP | Dependent on agent creation/deployment. |
| M5 Terminal | SKIP | Dependent on connected agent. |
| M6 Servers / Agents List | SKIP | Dependent on connected/enrolled agent. |
| M7 Audit Log | SKIP | Dependent on GUI/API startup and prior actions. |
| M8 Security Events | SKIP | Dependent on enrollment. |
| M9 Mutation / Pipeline | SKIP | Dependent on GUI/API startup. |
| M10 Offline Resilience | SKIP | Dependent on connected agent. |
| M11 Controller Settings | SKIP | Dependent on controller GUI launch. |

## Overall Verdict

FAIL

## Failures Found

- P1 / M1: Controller launch failed with exact error: `./start.sh: line 205: /home/anilreddy/Desktop/Remote Software/tinyshell-controller/state/controller_id: Permission denied`.
- P2: Controller state directory ownership prevents current-user access: `drwx------ root root state`.
- P3: Controller API was not listening on port 8080 after failed launch.

## Notes

- This is consistent with prior sudo/root-owned runtime state. The cert directory itself is readable by `anilreddy`, but `state` is not.
- Per the supplied protocol, dependent GUI modules were not continued after the startup failure.
