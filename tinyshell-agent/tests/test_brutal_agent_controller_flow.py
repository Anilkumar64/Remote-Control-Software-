#!/usr/bin/env python3
import argparse
import base64
import hashlib
import http.client
import json
import os
import shutil
import signal
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import urllib.parse
from pathlib import Path


CONTROLLER_ADMIN_TOKEN = "brutal-controller-admin-token"
CONTROLLER_API_TOKEN = "brutal-controller-operator-token"
CONTROLLER_VIEWER_TOKEN = "brutal-controller-viewer-token"
AGENT_API_TOKEN = "brutal-agent-operator-token"
AGENT_ADMIN_TOKEN = "brutal-agent-admin-token"
AGENT_VIEWER_TOKEN = "brutal-agent-viewer-token"


def run_checked(cmd, **kwargs):
    kwargs.setdefault("text", True)
    kwargs.setdefault("stdout", subprocess.PIPE)
    kwargs.setdefault("stderr", subprocess.PIPE)
    proc = subprocess.run(cmd, **kwargs)
    if proc.returncode != 0:
        raise AssertionError(
            "command failed: {}\nstdout:\n{}\nstderr:\n{}".format(
                " ".join(map(str, cmd)), proc.stdout, proc.stderr
            )
        )
    return proc


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def tail(path, max_chars=12000):
    try:
        return Path(path).read_text(errors="replace")[-max_chars:]
    except OSError:
        return ""


def wait_for(description, predicate, timeout=30.0, interval=0.5):
    deadline = time.monotonic() + timeout
    last_error = None
    while time.monotonic() < deadline:
        try:
            value = predicate()
            if value:
                return value
        except Exception as exc:  # noqa: BLE001 - test diagnostics need detail
            last_error = exc
        time.sleep(interval)
    raise AssertionError(f"timed out waiting for {description}; last={last_error}")


def generate_cert(cert_dir, name, common_name):
    cert_dir.mkdir(parents=True, exist_ok=True)
    key = cert_dir / f"{name}.key"
    cert = cert_dir / f"{name}.crt"
    run_checked(
        [
            "openssl",
            "req",
            "-x509",
            "-newkey",
            "ec",
            "-pkeyopt",
            "ec_paramgen_curve:P-384",
            "-keyout",
            str(key),
            "-out",
            str(cert),
            "-days",
            "3",
            "-nodes",
            "-subj",
            f"/CN={common_name}",
            "-addext",
            "subjectAltName=IP:127.0.0.1,DNS:localhost",
        ]
    )
    key.chmod(0o600)
    cert.chmod(0o644)
    der = subprocess.check_output(["openssl", "x509", "-in", str(cert), "-outform", "DER"])
    return key, cert, hashlib.sha256(der).hexdigest()


def generate_ed25519(cert_dir):
    private_pem = cert_dir / "controller_ed25519_pkcs8.pem"
    public_hex = cert_dir / "controller_ed25519.pub"
    run_checked(["openssl", "genpkey", "-algorithm", "ed25519", "-out", str(private_pem)])
    der = subprocess.check_output(
        ["openssl", "pkey", "-in", str(private_pem), "-pubout", "-outform", "DER"]
    )
    public_hex.write_text(der[-32:].hex() + "\n", encoding="utf-8")
    public_hex.chmod(0o644)
    private_pem.chmod(0o600)
    return private_pem, public_hex


def copy_agent_source(agent_source, destination):
    def ignore(_dir, names):
        ignored = set()
        for name in names:
            if (
                name in {".git", "__pycache__"}
                or name == "build"
                or name.startswith("build-")
                or name.endswith(".o")
            ):
                ignored.add(name)
        return ignored

    shutil.copytree(agent_source, destination, ignore=ignore)


def render_birth_config(agent_src, controller_url, controller_id, cert_sha, token, agent_id):
    template = agent_src / "config" / "AgentBirthConfig.h.template"
    if template.exists():
        text = template.read_text(encoding="utf-8")
    else:
        text = """
#pragma once
namespace tsh { namespace birth {
constexpr const char *CONTROLLER_URL = "%%CONTROLLER_URL%%";
constexpr const char *ENROLLMENT_TOKEN = "%%ENROLLMENT_TOKEN%%";
constexpr const char *STUN_SERVER_URL = "@STUN_SERVER_URL@";
constexpr const char *TURN_SERVER_URL = "@TURN_SERVER_URL@";
constexpr const char *TURN_USERNAME = "@TURN_USERNAME@";
constexpr const char *TURN_PASSWORD = "@TURN_PASSWORD@";
constexpr const char *AGENT_DISPLAY_NAME = "%%AGENT_DISPLAY_NAME%%";
constexpr const char *CONTROLLER_ID = "%%CONTROLLER_ID%%";
constexpr const char *CONTROLLER_CERT_SHA256 = "%%CONTROLLER_CERT_SHA256%%";
constexpr const char *MUTATION_RULEBOOK_JSON = "@MUTATION_RULEBOOK_JSON@";
} }
"""
    replacements = {
        "%%CONTROLLER_URL%%": controller_url,
        "%%ENROLLMENT_TOKEN%%": token,
        "%%CONTROLLER_ID%%": controller_id,
        "%%CONTROLLER_CERT_SHA256%%": cert_sha,
        "%%AGENT_DISPLAY_NAME%%": agent_id,
        "@STUN_SERVER_URL@": "",
        "@TURN_SERVER_URL@": "",
        "@TURN_USERNAME@": "",
        "@TURN_PASSWORD@": "",
        "@MUTATION_RULEBOOK_JSON@": "",
    }
    for key, value in replacements.items():
        text = text.replace(key, value.replace("\\", "\\\\").replace('"', '\\"'))
    (agent_src / "config" / "AgentBirthConfig.h").write_text(text, encoding="utf-8")


def build_generated_agent(agent_source, workspace, controller_url, controller_id, cert_sha, token, agent_id):
    generated_src = workspace / "generated-agent-src"
    build_dir = workspace / "generated-agent-build"
    copy_agent_source(agent_source, generated_src)
    render_birth_config(generated_src, controller_url, controller_id, cert_sha, token, agent_id)
    run_checked(
        [
            "cmake",
            "-S",
            str(generated_src),
            "-B",
            str(build_dir),
            "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
            "-DBUILD_TESTING=OFF",
            "-DTSH_REQUIRE_AGENT_PANEL=OFF",
        ]
    )
    jobs = str(max(2, os.cpu_count() or 2))
    run_checked(["cmake", "--build", str(build_dir), "--target", "tsh_agent", "-j", jobs])
    binary = build_dir / "tsh_agent"
    if not binary.exists():
        raise AssertionError("generated tsh_agent binary was not produced")
    return binary


class HttpsClient:
    def __init__(self, port, default_token=None):
        self.port = int(port)
        self.default_token = default_token
        self.context = ssl._create_unverified_context()

    def request(self, method, path, body=None, token=None, timeout=5):
        data = None
        headers = {}
        if body is not None:
            data = json.dumps(body, separators=(",", ":")).encode("utf-8")
            headers["Content-Type"] = "application/json"
            headers["Content-Length"] = str(len(data))
        use_token = self.default_token if token is None else token
        if use_token:
            headers["Authorization"] = f"Bearer {use_token}"
        conn = http.client.HTTPSConnection(
            "127.0.0.1", self.port, timeout=timeout, context=self.context
        )
        try:
            conn.request(method, path, body=data, headers=headers)
            response = conn.getresponse()
            raw = response.read().decode("utf-8", errors="replace")
        finally:
            conn.close()
        try:
            parsed = json.loads(raw) if raw else None
        except json.JSONDecodeError:
            parsed = raw
        return response.status, parsed, raw


class ManagedProcess:
    def __init__(self, name, argv, env, log_path, cwd=None):
        self.name = name
        self.log_path = Path(log_path)
        self.log_path.parent.mkdir(parents=True, exist_ok=True)
        self.log_file = self.log_path.open("w", encoding="utf-8")
        self.proc = subprocess.Popen(
            argv,
            cwd=cwd,
            env=env,
            stdout=self.log_file,
            stderr=subprocess.STDOUT,
            text=True,
            start_new_session=True,
        )

    def assert_running(self):
        code = self.proc.poll()
        if code is not None:
            raise AssertionError(
                f"{self.name} exited with {code}\nlog:\n{tail(self.log_path)}"
            )

    def stop(self):
        if self.proc.poll() is None:
            try:
                os.killpg(os.getpgid(self.proc.pid), signal.SIGTERM)
            except ProcessLookupError:
                pass
            try:
                self.proc.wait(timeout=8)
            except subprocess.TimeoutExpired:
                try:
                    os.killpg(os.getpgid(self.proc.pid), signal.SIGKILL)
                except ProcessLookupError:
                    pass
                self.proc.wait(timeout=8)
        self.log_file.close()


def agent_env(base_env, agent_home, agent_install, agent_http_port, agent_tcp_port, public_key_file):
    env = dict(base_env)
    env.update(
        {
            "HOME": str(agent_home),
            "TSH_IDENTITY_PATH": str(agent_home / "identity.json"),
            "TSH_TRUSTED_CONTROLLERS_PATH": str(agent_home / "trusted_controllers.txt"),
            "TSH_CONTROLLER_PUBLIC_KEY_FILE": str(public_key_file),
            "TSH_API_TOKEN": AGENT_API_TOKEN,
            "TSH_ADMIN_TOKEN": AGENT_ADMIN_TOKEN,
            "TSH_VIEWER_TOKEN": AGENT_VIEWER_TOKEN,
            "TSH_BIND_ADDR": "127.0.0.1",
            "TSH_API_BIND_ADDR": "127.0.0.1",
            "TSH_PORT": str(agent_tcp_port),
            "TSH_HTTP_PORT": str(agent_http_port),
            "TSH_TLS_CERT": str(agent_install / "certs" / "agent.crt"),
            "TSH_TLS_KEY": str(agent_install / "certs" / "agent.key"),
            "TSH_AUDIT_LOG": str(agent_home / "audit.log"),
            "TSH_ENROLLMENT_CONNECT_TIMEOUT_MS": "500",
            "TSH_ENROLLMENT_IO_TIMEOUT_SEC": "2",
            "TSH_PUBLIC_ENDPOINT_REFRESH_SEC": "15",
            "TSH_OFFLINE_RECOVERY_INTERVAL_SEC": "5",
            "TSH_HTTP_WORKERS": "4",
            "TSH_TCP_WORKERS": "2",
            "TSH_MAX_TCP_CLIENTS": "32",
            "TSH_SHADOW_WINDOW_SEC": "10",
            "TSH_MAX_THREADS": "1",
        }
    )
    return env


def sign_mutation(private_pem, payload, workspace):
    payload_file = workspace / "mutation-payload.txt"
    payload_file.write_text(payload, encoding="utf-8")
    sig = subprocess.check_output(
        [
            "openssl",
            "pkeyutl",
            "-sign",
            "-rawin",
            "-inkey",
            str(private_pem),
            "-in",
            str(payload_file),
        ]
    )
    return base64.b64encode(sig).decode("ascii")


def first_agent(controller_client, agent_id):
    status, body, _raw = controller_client.request(
        "GET", f"/control/agents/{agent_id}", token=CONTROLLER_ADMIN_TOKEN
    )
    if status != 200:
        return None
    return body


def agent_with_status(controller_client, agent_id, status_name):
    agent = first_agent(controller_client, agent_id)
    if agent and agent.get("status") == status_name:
        return agent
    return None


def mutation_status_for_id(agent_client, mutation_id):
    status, body, raw = agent_client.request("GET", "/control/mutation/status")
    if status != 200:
        raise AssertionError(raw)
    if body.get("current_mutation_id") == mutation_id:
        return body
    return None


def read_json_file(path):
    try:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None


def agent_exec_get(agent_client, command):
    query = urllib.parse.urlencode({"agent_id": "local", "command": command})
    return agent_client.request("GET", f"/exec?{query}")


def run_case(name, fn):
    fn()
    print(f"PASS {name}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--agent-source", required=True)
    parser.add_argument("--controller-api", required=True)
    args = parser.parse_args()

    agent_source = Path(args.agent_source).resolve()
    controller_api = Path(args.controller_api).resolve()
    if not controller_api.exists():
        raise AssertionError(f"controller API binary not found: {controller_api}")

    base_env = dict(os.environ)
    processes = []
    with tempfile.TemporaryDirectory(prefix="tsh-brutal-flow-") as tmp:
        workspace = Path(tmp)
        controller_home = workspace / "controller-home"
        controller_install = workspace / "controller-install"
        agent_home = workspace / "agent-home"
        agent_install = workspace / "agent-install"
        for directory in [controller_home, controller_install, agent_home, agent_install]:
            directory.mkdir(parents=True, exist_ok=True)

        controller_port = free_port()
        agent_http_port = free_port()
        agent_tcp_port = free_port()
        controller_id = "brutal-controller"
        agent_id = "brutal-agent"
        enrollment_token = "brutal-" + hashlib.sha256(str(time.time()).encode()).hexdigest()
        controller_url = f"https://127.0.0.1:{controller_port}"

        state = {}

        def case_build_isolated_install():
            _key, controller_cert, cert_sha = generate_cert(
                controller_install / "certs", "controller", "tinyshell-controller"
            )
            private_pem, public_hex = generate_ed25519(controller_install / "certs")
            generated_binary = build_generated_agent(
                agent_source,
                workspace,
                controller_url,
                controller_id,
                cert_sha,
                enrollment_token,
                agent_id,
            )
            (agent_install / "certs").mkdir(parents=True, exist_ok=True)
            agent_key, agent_cert, _agent_cert_sha = generate_cert(
                agent_install / "certs", "agent", "tinyshell-agent"
            )
            installed_binary = agent_install / "tsh_agent"
            shutil.copy2(generated_binary, installed_binary)
            installed_binary.chmod(0o755)

            assert installed_binary.exists() and os.access(installed_binary, os.X_OK)
            assert controller_cert.exists() and len(cert_sha) == 64
            assert agent_key.exists() and agent_cert.exists()
            assert public_hex.exists() and len(public_hex.read_text().strip()) == 64
            state.update(
                {
                    "controller_cert": controller_cert,
                    "controller_key": controller_install / "certs" / "controller.key",
                    "agent_binary": installed_binary,
                    "private_pem": private_pem,
                    "public_hex": public_hex,
                }
            )

        def case_call_home_enroll_and_approve():
            env = agent_env(
                base_env,
                agent_home,
                agent_install,
                agent_http_port,
                agent_tcp_port,
                state["public_hex"],
            )
            agent = ManagedProcess(
                "agent-offline-first",
                [str(state["agent_binary"])],
                env,
                workspace / "logs" / "agent-offline-first.log",
            )
            processes.append(agent)
            agent_client = HttpsClient(agent_http_port, AGENT_API_TOKEN)
            state["agent_client"] = agent_client
            state["agent_env"] = env
            state["agent"] = agent

            wait_for(
                "agent /healthz while controller is offline",
                lambda: agent.assert_running()
                or agent_client.request("GET", "/healthz", token="")[0] == 200,
                timeout=20,
            )

            pending_sync_file = agent_home / ".tsh" / "pending_sync.json"
            wait_for(
                "agent detects offline controller and creates pending sync",
                lambda: (
                    data
                    if (data := read_json_file(pending_sync_file))
                    and data.get("separation_minutes", 0) >= 1
                    else None
                ),
                timeout=14,
                interval=0.5,
            )

            status, body, raw = agent_client.request("GET", "/control/health")
            assert status == 200 and body["status"] == "ok", raw
            status, body, raw = agent_exec_get(agent_client, "whoami")
            assert status == 200 and body.get("ok") is True, raw
            status, body, raw = agent_exec_get(agent_client, "uname -a")
            assert status == 200 and body.get("ok") is True, raw

            status, _body, raw = agent_client.request(
                "POST",
                "/control/mutate",
                {
                    "mutation_id": "offline-bad-mut",
                    "rule_id": "rule_001",
                    "action": "increase_workers",
                    "delta": 2.0,
                },
                token=AGENT_ADMIN_TOKEN,
            )
            assert status == 400, raw

            offline_mutation_id = "offline-mut-1"
            signature = sign_mutation(
                state["private_pem"],
                f"{offline_mutation_id}|increase_workers|2.000000",
                workspace,
            )
            status, body, raw = agent_client.request(
                "POST",
                "/control/mutate",
                {
                    "mutation_id": offline_mutation_id,
                    "rule_id": "rule_001",
                    "action": "increase_workers",
                    "delta": 2.0,
                    "signature": signature,
                },
                token=AGENT_ADMIN_TOKEN,
            )
            assert status == 202 and body["status"] == "queued", raw
            seen = wait_for(
                "offline signed mutation enters shadow runner",
                lambda: mutation_status_for_id(agent_client, offline_mutation_id),
                timeout=6,
                interval=0.2,
            )
            assert seen["state"] == "shadow_running"

            wait_for(
                "self-healing records thread pressure while controller is offline",
                lambda: (
                    body
                    if (
                        (status := agent_client.request(
                            "GET", "/control/healing/history"
                        )[0])
                        == 200
                        and isinstance(
                            (body := agent_client.request(
                                "GET", "/control/healing/history"
                            )[1]),
                            list,
                        )
                        and any(
                            event.get("issue") == "THREAD_LEAK_SUSPECTED"
                            for event in body
                        )
                    )
                    else None
                ),
                timeout=28,
                interval=1.0,
            )

            wait_for(
                "offline pending sync includes command and healing evidence",
                lambda: (
                    data
                    if (data := read_json_file(pending_sync_file))
                    and data.get("commands_executed", 0) >= 2
                    and data.get("healing_events", 0) >= 1
                    else None
                ),
                timeout=18,
                interval=1.0,
            )

            controller_env = dict(base_env)
            controller_env.update(
                {
                    "HOME": str(controller_home),
                    "TSH_API_TOKEN": CONTROLLER_API_TOKEN,
                    "TSH_ADMIN_TOKEN": CONTROLLER_ADMIN_TOKEN,
                    "TSH_VIEWER_TOKEN": CONTROLLER_VIEWER_TOKEN,
                    "TSH_HTTP_PORT": str(controller_port),
                    "TSH_API_BIND_ADDR": "127.0.0.1",
                    "TSH_TLS_CERT": str(state["controller_cert"]),
                    "TSH_TLS_KEY": str(state["controller_key"]),
                    "TSH_HTTP_WORKERS": "4",
                }
            )
            controller = ManagedProcess(
                "controller-api",
                [str(controller_api)],
                controller_env,
                workspace / "logs" / "controller.log",
            )
            processes.append(controller)
            controller_client = HttpsClient(controller_port, CONTROLLER_ADMIN_TOKEN)
            state["controller_client"] = controller_client

            wait_for(
                "controller /healthz",
                lambda: controller.assert_running()
                or controller_client.request("GET", "/healthz", token="")[0] == 200,
                timeout=20,
            )
            ticket = {
                "agent_id": agent_id,
                "agent_name": agent_id,
                "token": enrollment_token,
                "expires_at": "2999-01-01T00:00:00Z",
                "permissions": "admin",
            }
            status, body, raw = controller_client.request(
                "POST", "/control/enrollment/create", ticket
            )
            assert status == 200, raw
            assert body["agent_id"] == agent_id

            status, body, raw = agent_client.request(
                "POST",
                "/control/bond/reachout",
                {
                    "from_controller": controller_id,
                    "message": "controller is online; reconnect and sync now",
                    "controller_endpoint": controller_url,
                },
                token=AGENT_ADMIN_TOKEN,
            )
            assert status == 200 and body["status"] == "reconnecting", raw

            pending = wait_for(
                "agent pending approval at controller",
                lambda: first_agent(controller_client, agent_id),
                timeout=30,
            )
            assert pending["agent_id"] == agent_id
            assert pending["status"] in {"requesting_auth", "online", "awaiting_install"}

            sync_log = controller_home / ".tsh-controller" / "sync_log.txt"
            try:
                sync_summary = wait_for(
                    "controller receives offline command/healing sync",
                    lambda: (
                        text
                        if sync_log.exists()
                        and "healing records"
                        in (text := sync_log.read_text(encoding="utf-8"))
                        and "events" in text
                        else None
                    ),
                    timeout=45,
                    interval=0.5,
                )
            except AssertionError as exc:
                raise AssertionError(
                    f"{exc}\n"
                    f"pending_sync={read_json_file(pending_sync_file)}\n"
                    f"controller_agent={first_agent(controller_client, agent_id)}\n"
                    f"sync_log={tail(sync_log)}\n"
                    f"agent_log={tail(workspace / 'logs' / 'agent-offline-first.log')}\n"
                    f"controller_log={tail(workspace / 'logs' / 'controller.log')}"
                ) from exc
            assert "mutations" in sync_summary

            status, _body, raw = controller_client.request(
                "POST",
                "/control/agents/approve",
                {"agent_id": agent_id, "action": "approve"},
            )
            assert status == 200, raw
            approved = wait_for(
                "agent online after approval",
                lambda: agent_with_status(controller_client, agent_id, "online"),
                timeout=18,
            )
            assert approved["trust_state"] == "approved"
            assert approved["mtls_port"] == agent_http_port
            assert "turn_password" not in approved

            before_reachout_attempt = int(approved.get("connect_attempt", 0))
            status, body, raw = agent_client.request(
                "POST",
                "/control/bond/reachout",
                {
                    "from_controller": controller_id,
                    "message": "controller is online; reconnect now",
                    "controller_endpoint": controller_url,
                },
                token=AGENT_ADMIN_TOKEN,
            )
            assert status == 200 and body["status"] == "reconnecting", raw
            reached = wait_for(
                "controller reachout forces agent call-home",
                lambda: (
                    online
                    if (
                        (online := agent_with_status(
                            controller_client, agent_id, "online"
                        ))
                        and int(online.get("connect_attempt", 0))
                        > before_reachout_attempt
                    )
                    else None
                ),
                timeout=10,
                interval=0.5,
            )
            assert reached["trust_state"] == "approved"
            assert "controller_reachout" in (agent_home / "audit.log").read_text(
                encoding="utf-8"
            )

        def case_controller_ingests_pending_sync():
            controller_client = state["controller_client"]
            sync_payload = {
                "event_type": "heartbeat",
                "controller_id": controller_id,
                "agent_id": agent_id,
                "agent_name": agent_id,
                "hostname": "brutal-host",
                "os": "brutal-os",
                "arch": "x86_64",
                "kernel": "test-kernel",
                "version": "3.0.0",
                "service_status": "running",
                "security_state": "enrolled",
                "mtls_port": agent_http_port,
                "permissions": "admin",
                "active_connections": 0,
                "cpu_percent": 1,
                "mem_percent": 2,
                "disk_total_bytes": 1000,
                "disk_used_bytes": 100,
                "ip_address": "127.0.0.1",
                "public_ip": "127.0.0.1",
                "public_tcp_port": agent_tcp_port,
                "public_udp_port": 0,
                "stun_discovered": False,
                "stun_server": "",
                "turn_server": "",
                "turn_username": "",
                "turn_password_configured": False,
                "nat_traversal_risk": "none",
                "timezone": "UTC",
                "uptime_seconds": 1,
                "timestamp_utc": "2026-01-01T00:00:00Z",
                "connect_attempt": 99,
                "token": enrollment_token,
                "pending_sync": {
                    "separation_minutes": 7,
                    "commands_executed": 1,
                    "mutations_applied": 1,
                    "mutations_accepted": 1,
                    "mutations_rolled_back": 0,
                    "healing_events": 1,
                    "accumulated_since": "2026-01-01T00:00:00Z",
                    "events": [
                        {
                            "sequence": 1,
                            "timestamp": "2026-01-01T00:00:01Z",
                            "type": "ExecutionCompleted",
                            "request_id": "brutal-sync",
                            "user": "agent",
                            "client_ip": "127.0.0.1",
                            "command": "true",
                            "worker": agent_id,
                            "state": "complete",
                            "detail": "offline sync",
                            "result": "ok",
                            "duration_ms": 1,
                        }
                    ],
                    "mutation_history": [
                        {
                            "mutation_id": "sync-mut-1",
                            "rule_id": "rule_001",
                            "action": "increase_workers",
                            "result": "accepted",
                        }
                    ],
                    "mutation_history_json": [
                        '{"mutation_id":"sync-mut-1","result":"accepted"}'
                    ],
                    "healing_history": [
                        {
                            "event_id": "sync-heal-1",
                            "component": "network",
                            "issue": "CONTROLLER_UNREACHABLE",
                            "action": "healed",
                            "resolved": True,
                        }
                    ],
                    "healing_history_json": [
                        '{"event_id":"sync-heal-1","issue":"CONTROLLER_UNREACHABLE"}'
                    ],
                },
            }
            status, body, raw = controller_client.request(
                "POST", "/control/agent/enroll", sync_payload, token=""
            )
            assert status == 200, raw
            assert body["sync_ack"] is True
            agent_record = first_agent(controller_client, agent_id)
            assert agent_record["connect_attempt"] == 99
            assert agent_record["mutation_history"][0]["mutation_id"] == "sync-mut-1"
            assert agent_record["healing_history"][0]["event_id"] == "sync-heal-1"
            sync_log = controller_home / ".tsh-controller" / "sync_log.txt"
            assert "healing records" in sync_log.read_text(encoding="utf-8")

        def case_agent_api_health_healing_mutation_status():
            agent_client = state["agent_client"]
            status, body, raw = agent_client.request("GET", "/control/health")
            assert status == 200, raw
            assert body["status"] == "ok"
            status, body, raw = agent_client.request("GET", "/control/healing/history")
            assert status == 200, raw
            assert isinstance(body, list)
            status, body, raw = agent_client.request("GET", "/control/mutation/status")
            assert status == 200, raw
            assert body["state"] in {"idle", "shadow_running", "rolling_back", "promoting"}
            status, text, raw = agent_client.request("GET", "/metrics")
            assert status == 200, raw
            assert "tsh_active_connections" in (text if isinstance(text, str) else raw)

        def case_signed_mutation_and_restart_reconnect():
            agent_client = state["agent_client"]
            status, _body, raw = agent_client.request(
                "POST",
                "/control/mutate",
                {"mutation_id": "bad-mut", "rule_id": "rule_001", "action": "increase_workers", "delta": 2.0},
                token=AGENT_ADMIN_TOKEN,
            )
            assert status == 400, raw

            mutation_id = "brutal-mut-1"
            signature = sign_mutation(
                state["private_pem"],
                f"{mutation_id}|increase_workers|2.000000",
                workspace,
            )
            status, body, raw = agent_client.request(
                "POST",
                "/control/mutate",
                {
                    "mutation_id": mutation_id,
                    "rule_id": "rule_001",
                    "action": "increase_workers",
                    "delta": 2.0,
                    "signature": signature,
                },
                token=AGENT_ADMIN_TOKEN,
            )
            assert status == 202, raw
            assert body["status"] == "queued"
            seen = wait_for(
                "mutation status to show queued mutation",
                lambda: mutation_status_for_id(agent_client, mutation_id),
                timeout=5,
                interval=0.2,
            )
            assert seen["state"] == "shadow_running"

            old_agent = state["agent"]
            old_agent.stop()
            processes.remove(old_agent)
            restarted = ManagedProcess(
                "agent-restarted",
                [str(state["agent_binary"])],
                state["agent_env"],
                workspace / "logs" / "agent-restarted.log",
            )
            processes.append(restarted)
            state["agent"] = restarted
            restarted_client = HttpsClient(agent_http_port, AGENT_API_TOKEN)
            state["agent_client"] = restarted_client
            wait_for(
                "restarted agent /healthz",
                lambda: restarted.assert_running()
                or restarted_client.request("GET", "/healthz", token="")[0] == 200,
                timeout=20,
            )
            online = wait_for(
                "restarted agent online at controller",
                lambda: agent_with_status(
                    state["controller_client"], agent_id, "online"
                ),
                timeout=18,
            )
            assert online["agent_id"] == agent_id
            assert online["trust_state"] == "approved"
            assert online["mutation_history"][0]["mutation_id"] == "sync-mut-1"

        try:
            run_case("builds_isolated_generated_agent_install", case_build_isolated_install)
            run_case("controller_call_home_enrolls_and_approves_agent", case_call_home_enroll_and_approve)
            run_case("controller_ingests_pending_sync_histories", case_controller_ingests_pending_sync)
            run_case("agent_api_exposes_health_healing_and_mutation_status", case_agent_api_health_healing_mutation_status)
            run_case("signed_mutation_accepts_and_restart_reconnects", case_signed_mutation_and_restart_reconnect)
        finally:
            for process in reversed(processes):
                process.stop()


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:  # noqa: BLE001 - CTest should show a crisp failure
        print(f"FAIL brutal_agent_controller_flow: {exc}", file=sys.stderr)
        raise
