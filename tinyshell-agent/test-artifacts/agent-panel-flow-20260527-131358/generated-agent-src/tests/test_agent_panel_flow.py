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
import time
import urllib.parse
from datetime import datetime, timezone
from pathlib import Path


AGENT_API_TOKEN = "agent-panel-operator-token"
AGENT_ADMIN_TOKEN = "agent-panel-admin-token"
AGENT_VIEWER_TOKEN = "agent-panel-viewer-token"


def now_stamp():
    return datetime.now().strftime("%Y%m%d-%H%M%S")


def iso_now():
    return datetime.now(timezone.utc).replace(microsecond=0).isoformat().replace(
        "+00:00", "Z"
    )


def run_checked(cmd, *, timeout=30, env=None, cwd=None):
    proc = subprocess.run(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        timeout=timeout,
        env=env,
        cwd=cwd,
    )
    if proc.returncode != 0:
        raise AssertionError(
            "command failed: {}\nstdout:\n{}\nstderr:\n{}".format(
                " ".join(map(str, cmd)), proc.stdout, proc.stderr
            )
        )
    return proc


def require_tool(name):
    path = shutil.which(name)
    if not path:
        raise AssertionError(f"required GUI test tool missing: {name}")
    return path


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def tail(path, max_chars=16000):
    try:
        return Path(path).read_text(errors="replace")[-max_chars:]
    except OSError:
        return ""


def wait_for(description, predicate, timeout=30.0, interval=0.4):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        try:
            value = predicate()
            if value:
                return value
            last = value
        except Exception as exc:  # noqa: BLE001 - diagnostics are intentional
            last = exc
        time.sleep(interval)
    raise AssertionError(f"timed out waiting for {description}; last={last}")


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
        ],
        timeout=20,
    )
    key.chmod(0o600)
    cert.chmod(0o644)
    der = subprocess.check_output(["openssl", "x509", "-in", str(cert), "-outform", "DER"])
    return key, cert, hashlib.sha256(der).hexdigest()


def generate_ed25519(cert_dir):
    cert_dir.mkdir(parents=True, exist_ok=True)
    private_pem = cert_dir / "controller_ed25519_pkcs8.pem"
    public_hex = cert_dir / "controller_ed25519.pub"
    run_checked(["openssl", "genpkey", "-algorithm", "ed25519", "-out", str(private_pem)])
    der = subprocess.check_output(
        ["openssl", "pkey", "-in", str(private_pem), "-pubout", "-outform", "DER"]
    )
    public_hex.write_text(der[-32:].hex() + "\n", encoding="utf-8")
    private_pem.chmod(0o600)
    public_hex.chmod(0o644)
    return private_pem, public_hex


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


def copy_executable(src, dst):
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)
    dst.chmod(0o755)
    return dst


def copy_agent_source(agent_source, destination):
    if destination.exists():
        shutil.rmtree(destination)

    def ignore(directory, names):
        ignored = set()
        for name in names:
            if (
                name == ".git"
                or name == "build"
                or name.startswith("build-")
                or name == "test-artifacts"
                or name.endswith(".o")
            ):
                ignored.add(name)
        return ignored

    shutil.copytree(agent_source, destination, ignore=ignore)


def render_birth_config(agent_src, controller_url, controller_id, cert_sha, token, agent_id):
    template = agent_src / "config" / "AgentBirthConfig.h.template"
    text = template.read_text(encoding="utf-8")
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
        ],
        timeout=60,
    )
    run_checked(
        [
            "cmake",
            "--build",
            str(build_dir),
            "--target",
            "tsh_agent",
            "-j",
            str(max(2, os.cpu_count() or 2)),
        ],
        timeout=180,
    )
    binary = build_dir / "tsh_agent"
    if not binary.exists():
        raise AssertionError("generated tsh_agent binary was not produced")
    return binary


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
        return True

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


class HttpsClient:
    def __init__(self, port, default_token=None):
        self.port = int(port)
        self.default_token = default_token
        self.context = ssl._create_unverified_context()

    def request(self, method, path, body=None, form=None, token=None, timeout=8):
        data = None
        headers = {}
        if form is not None:
            data = urllib.parse.urlencode(form).encode("utf-8")
            headers["Content-Type"] = "application/x-www-form-urlencoded"
            headers["Content-Length"] = str(len(data))
        elif body is not None:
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


class GuiDriver:
    def __init__(self, screenshot_dir):
        require_tool("xdotool")
        self.screenshot_dir = Path(screenshot_dir)
        self.screenshot_dir.mkdir(parents=True, exist_ok=True)
        self.screenshot_tool = shutil.which("import") or shutil.which("scrot")
        if not self.screenshot_tool:
            raise AssertionError("required screenshot tool missing: import or scrot")
        self.window = None

    def xd(self, *args, timeout=8, check=True):
        return run_checked(["xdotool", *map(str, args)], timeout=timeout) if check else subprocess.run(
            ["xdotool", *map(str, args)],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=timeout,
        )

    def search(self, pattern, timeout=25.0):
        def find():
            proc = self.xd("search", "--name", pattern, timeout=3, check=False)
            ids = [line.strip() for line in proc.stdout.splitlines() if line.strip()]
            return ids[-1] if ids else None

        return wait_for(f"window {pattern}", find, timeout=timeout)

    def focus_main(self, pattern="TinyShell Agent Panel"):
        self.window = self.search(pattern, timeout=35)
        self.focus(self.window)
        self.xd("windowmove", self.window, 0, 0)
        self.xd("windowsize", self.window, 1500, 930)
        time.sleep(0.6)
        return self.window

    def focus(self, window_id):
        self.xd("windowactivate", "--sync", window_id, check=False)
        self.xd("windowraise", window_id, check=False)
        self.xd("windowfocus", "--sync", window_id, check=False)
        time.sleep(0.15)

    def click(self, x, y):
        self.xd("mousemove", int(x), int(y))
        self.xd("click", "1")
        time.sleep(0.35)

    def screenshot(self, name):
        path = self.screenshot_dir / name
        if Path(self.screenshot_tool).name == "import":
            run_checked([self.screenshot_tool, "-window", "root", str(path)], timeout=15)
        else:
            run_checked([self.screenshot_tool, str(path)], timeout=15)
        if not path.exists() or path.stat().st_size < 5000:
            raise AssertionError(f"screenshot looks invalid: {path}")
        return str(path)


def save_exchange(request_dir, name, method, path, status, parsed, raw):
    request_dir.mkdir(parents=True, exist_ok=True)
    payload = {
        "captured_at": iso_now(),
        "method": method,
        "path": path,
        "status": status,
        "body": parsed,
        "raw": raw[:200000],
    }
    target = request_dir / f"{name}.json"
    target.write_text(json.dumps(payload, indent=2, sort_keys=True), encoding="utf-8")
    return str(target)


def request_json(client, request_dir, name, method, path, *, body=None, form=None, token=None):
    status, parsed, raw = client.request(method, path, body=body, form=form, token=token)
    save_exchange(request_dir, name, method, path, status, parsed, raw)
    return status, parsed, raw


def assert_status(status, raw, expected=200):
    if status != expected:
        raise AssertionError(f"expected HTTP {expected}, got {status}: {raw}")


def assert_dict(value, label):
    if not isinstance(value, dict):
        raise AssertionError(f"{label} was not a JSON object: {value!r}")
    return value


def assert_list(value, label):
    if not isinstance(value, list):
        raise AssertionError(f"{label} was not a JSON list: {value!r}")
    return value


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--agent-dir", required=True)
    parser.add_argument("--agent-bin", required=True)
    parser.add_argument("--agent-panel", required=True)
    parser.add_argument("--artifact-dir")
    args = parser.parse_args()

    if "DISPLAY" not in os.environ:
        raise AssertionError("agent panel GUI test requires DISPLAY; run it through xvfb-run")
    require_tool("openssl")

    agent_dir = Path(args.agent_dir).resolve()
    agent_bin = Path(args.agent_bin).resolve()
    agent_panel = Path(args.agent_panel).resolve()
    if not agent_bin.exists():
        raise AssertionError(f"agent binary not found: {agent_bin}")
    if not agent_panel.exists():
        raise AssertionError(f"agent panel binary not found: {agent_panel}")

    artifact_root = (
        Path(args.artifact_dir).resolve()
        if args.artifact_dir
        else agent_dir / "test-artifacts" / f"agent-panel-flow-{now_stamp()}"
    )
    screenshots = artifact_root / "screenshots"
    logs = artifact_root / "logs"
    request_dir = artifact_root / "controller-workstation" / "requests"
    remote_agent = artifact_root / "remote-agent-system"
    agent_home = remote_agent / "home"
    xdg_runtime = artifact_root / "xdg-runtime"
    for directory in [screenshots, logs, request_dir, remote_agent, agent_home, xdg_runtime]:
        directory.mkdir(parents=True, exist_ok=True)
    xdg_runtime.chmod(0o700)

    installed_panel = copy_executable(agent_panel, remote_agent / "bin" / "tsh_agent_panel")
    agent_key, agent_cert, cert_sha = generate_cert(
        remote_agent / "certs", "agent", "tinyshell-agent-panel-flow"
    )
    private_pem, public_hex = generate_ed25519(artifact_root / "controller-workstation" / "certs")

    agent_http_port = free_port()
    agent_tcp_port = free_port()
    controller_stub_port = free_port()
    generated_agent = build_generated_agent(
        agent_dir,
        artifact_root,
        f"https://127.0.0.1:{controller_stub_port}",
        "agent-panel-flow-controller",
        cert_sha,
        "agent-panel-flow-enrollment-token",
        "agent-panel-flow-agent",
    )
    installed_agent = copy_executable(generated_agent, remote_agent / "bin" / "tsh_agent")
    base_env = dict(os.environ)
    base_env.update(
        {
            "HOME": str(agent_home),
            "XDG_RUNTIME_DIR": str(xdg_runtime),
            "TSH_IDENTITY_PATH": str(agent_home / "identity.json"),
            "TSH_TRUSTED_CONTROLLERS_PATH": str(agent_home / "trusted_controllers.txt"),
            "TSH_CONTROLLER_PUBLIC_KEY_FILE": str(public_hex),
            "TSH_API_TOKEN": AGENT_API_TOKEN,
            "TSH_ADMIN_TOKEN": AGENT_ADMIN_TOKEN,
            "TSH_VIEWER_TOKEN": AGENT_VIEWER_TOKEN,
            "TSH_BIND_ADDR": "127.0.0.1",
            "TSH_API_BIND_ADDR": "127.0.0.1",
            "TSH_PORT": str(agent_tcp_port),
            "TSH_HTTP_PORT": str(agent_http_port),
            "TSH_TLS_CERT": str(agent_cert),
            "TSH_TLS_KEY": str(agent_key),
            "TSH_AUDIT_LOG": str(agent_home / "audit.log"),
            "TSH_ENABLE_HTTP_EXEC": "1",
            "TSH_HTTP_WORKERS": "4",
            "TSH_TCP_WORKERS": "2",
            "TSH_MAX_TCP_CLIENTS": "32",
            "TSH_RATE_LIMIT_RPM": "300",
            "TSH_READ_RATE_LIMIT_RPM": "2000",
            "TSH_AUTH_RATE_LIMIT_RPM": "300",
            "TSH_EXEC_TIMEOUT_MS": "6000",
            "TSH_EXEC_OUTPUT_LIMIT": "262144",
            "TSH_SHADOW_WINDOW_SEC": "10",
            "TSH_MAX_THREADS": "1",
            "QT_QPA_PLATFORM": "xcb",
        }
    )

    processes = []
    cases = []
    gui = GuiDriver(screenshots)
    client = HttpsClient(agent_http_port, AGENT_API_TOKEN)

    def run_case(name, fn):
        started = time.monotonic()
        fn()
        elapsed_ms = int((time.monotonic() - started) * 1000)
        cases.append({"name": name, "status": "passed", "elapsed_ms": elapsed_ms})
        print(f"PASS {name}")

    def agent_health():
        processes[0].assert_running()
        status, parsed, raw = client.request("GET", "/healthz", token="")
        return status == 200 and isinstance(parsed, dict) and parsed.get("status") == "ok"

    try:
        agent = ManagedProcess(
            "fake-installed-agent",
            [str(installed_agent)],
            base_env,
            logs / "agent.log",
            cwd=str(remote_agent),
        )
        processes.append(agent)
        wait_for("agent /healthz", agent_health, timeout=25)

        panel = ManagedProcess(
            "agent-panel",
            [
                str(installed_panel),
                "--url",
                f"https://127.0.0.1:{agent_http_port}",
                "--token",
                AGENT_API_TOKEN,
            ],
            base_env,
            logs / "agent-panel.log",
            cwd=str(remote_agent),
        )
        processes.append(panel)
        gui.focus_main()
        time.sleep(2.5)

        state = {
            "exec_commands": [],
            "events": [],
            "mutation_id": "",
            "healing_history": [],
            "screenshots": [],
        }

        def case_agent_panel_boots_from_fake_install():
            agent.assert_running()
            panel.assert_running()
            status, body, raw = request_json(
                client, request_dir, "01_healthz", "GET", "/healthz", token=""
            )
            assert_status(status, raw)
            assert_dict(body, "/healthz")
            status, body, raw = request_json(
                client, request_dir, "02_control_health", "GET", "/control/health"
            )
            assert_status(status, raw)
            body = assert_dict(body, "/control/health")
            if body.get("status") != "ok":
                raise AssertionError(f"agent health was not ok: {body}")
            state["screenshots"].append(gui.screenshot("01_agent_panel_overview_initial.png"))

        def case_controller_reads_sysinfo_and_connection_state():
            status, body, raw = request_json(
                client, request_dir, "03_control_sysinfo", "GET", "/control/sysinfo"
            )
            assert_status(status, raw)
            body = assert_dict(body, "/control/sysinfo")
            for key in ["agent_id", "agent_name", "hostname", "kernel", "cpu_cores", "mem_total_kb"]:
                if key not in body:
                    raise AssertionError(f"/control/sysinfo missing {key}: {body}")
            if not body["agent_id"] or int(body["cpu_cores"]) <= 0 or int(body["mem_total_kb"]) <= 0:
                raise AssertionError(f"/control/sysinfo returned weak host data: {body}")
            assert_list(body.get("disks", []), "/control/sysinfo disks")
            assert_list(body.get("interfaces", []), "/control/sysinfo interfaces")

            status, connected, raw = request_json(
                client, request_dir, "04_control_connected", "GET", "/control/connected"
            )
            assert_status(status, raw)
            connected = assert_dict(connected, "/control/connected")
            assert_list(connected.get("clients"), "/control/connected clients")

        def case_controller_executes_commands_and_agent_emits_events():
            commands = ["whoami", "uname -a", "df -h", "ls -la /home"]
            responses = []
            for index, command in enumerate(commands, start=1):
                status, body, raw = request_json(
                    client,
                    request_dir,
                    f"05_exec_{index}",
                    "POST",
                    "/exec",
                    form={"agent_id": "local", "command": command},
                )
                assert_status(status, raw)
                body = assert_dict(body, f"/exec {command}")
                if body.get("ok") is not True:
                    raise AssertionError(f"command failed unexpectedly: {command}: {body}")
                if not str(body.get("output", "")).strip():
                    raise AssertionError(f"command produced no output: {command}: {body}")
                responses.append(body)
            state["exec_commands"] = commands

            def completed_events():
                status, body, raw = client.request("GET", "/control/events?since_sequence=0")
                save_exchange(
                    request_dir,
                    "06_control_events_after_exec",
                    "GET",
                    "/control/events?since_sequence=0",
                    status,
                    body,
                    raw,
                )
                assert_status(status, raw)
                body = assert_dict(body, "/control/events")
                events = assert_list(body.get("events"), "/control/events events")
                completed = {
                    event.get("command")
                    for event in events
                    if event.get("type") == "execution_completed"
                }
                if all(command in completed for command in commands):
                    state["events"] = events
                    return events
                return None

            wait_for("execution_completed events for controller commands", completed_events, timeout=10)

        def case_mutation_self_healing_audit_and_metrics_are_live():
            status, body, raw = request_json(
                client,
                request_dir,
                "07_bad_mutation_rejected",
                "POST",
                "/control/mutate",
                body={
                    "mutation_id": "bad-panel-mut",
                    "rule_id": "rule_001",
                    "action": "increase_workers",
                    "delta": 2.0,
                },
                token=AGENT_ADMIN_TOKEN,
            )
            assert_status(status, raw, expected=400)
            body = assert_dict(body, "bad mutation response")
            if body.get("error") != "bad_request":
                raise AssertionError(f"bad mutation was not rejected cleanly: {body}")

            mutation_id = "agent-panel-mut-1"
            signature = sign_mutation(
                private_pem,
                f"{mutation_id}|increase_workers|2.000000",
                artifact_root / "controller-workstation",
            )
            status, body, raw = request_json(
                client,
                request_dir,
                "08_signed_mutation_queued",
                "POST",
                "/control/mutate",
                body={
                    "mutation_id": mutation_id,
                    "rule_id": "rule_001",
                    "action": "increase_workers",
                    "delta": 2.0,
                    "signature": signature,
                },
                token=AGENT_ADMIN_TOKEN,
            )
            assert_status(status, raw, expected=202)
            body = assert_dict(body, "signed mutation response")
            if body.get("status") != "queued":
                raise AssertionError(f"signed mutation did not queue: {body}")
            state["mutation_id"] = mutation_id

            def mutation_status_visible():
                status, body, raw = client.request("GET", "/control/mutation/status")
                save_exchange(
                    request_dir,
                    "09_mutation_status_shadow",
                    "GET",
                    "/control/mutation/status",
                    status,
                    body,
                    raw,
                )
                assert_status(status, raw)
                body = assert_dict(body, "/control/mutation/status")
                return body if body.get("current_mutation_id") == mutation_id else None

            wait_for("mutation status for signed controller mutation", mutation_status_visible, timeout=8, interval=0.2)

            def healing_event_visible():
                status, body, raw = client.request("GET", "/control/healing/history")
                save_exchange(
                    request_dir,
                    "10_healing_history",
                    "GET",
                    "/control/healing/history",
                    status,
                    body,
                    raw,
                )
                assert_status(status, raw)
                history = assert_list(body, "/control/healing/history")
                if any(event.get("issue") == "THREAD_LEAK_SUSPECTED" for event in history):
                    state["healing_history"] = history
                    return history
                return None

            wait_for("self-healing history event", healing_event_visible, timeout=28, interval=1.0)

            status, body, raw = request_json(
                client, request_dir, "11_audit_log", "GET", "/audit-log"
            )
            assert_status(status, raw)
            body = assert_dict(body, "/audit-log")
            entries = assert_list(body.get("entries"), "/audit-log entries")
            if not entries or "mutate_rejected" not in raw:
                raise AssertionError(f"audit log did not include mutation evidence: {raw[:1000]}")

            status, metrics, raw = request_json(
                client, request_dir, "12_metrics", "GET", "/metrics"
            )
            assert_status(status, raw)
            text = metrics if isinstance(metrics, str) else raw
            if "tsh_active_connections" not in text or "tsh_commands_total" not in text:
                raise AssertionError(f"metrics did not expose expected counters: {text[:1000]}")

        def case_agent_panel_renders_controller_requests():
            panel.assert_running()
            time.sleep(2.5)
            state["screenshots"].append(
                gui.screenshot("02_overview_after_controller_requests.png")
            )
            gui.click(100, 244)
            time.sleep(2.2)
            state["screenshots"].append(gui.screenshot("03_host_telemetry_sysinfo.png"))
            gui.click(100, 288)
            time.sleep(2.2)
            state["screenshots"].append(gui.screenshot("04_command_audit_exec_evidence.png"))
            gui.click(100, 332)
            time.sleep(2.2)
            state["screenshots"].append(gui.screenshot("05_live_events_controller_requests.png"))
            gui.click(100, 200)
            time.sleep(1.6)
            state["screenshots"].append(gui.screenshot("06_controller_access_page.png"))

        run_case("agent_panel_boots_from_fake_install", case_agent_panel_boots_from_fake_install)
        run_case("controller_reads_sysinfo_and_connection_state", case_controller_reads_sysinfo_and_connection_state)
        run_case("controller_executes_commands_and_agent_emits_events", case_controller_executes_commands_and_agent_emits_events)
        run_case("mutation_self_healing_audit_and_metrics_are_live", case_mutation_self_healing_audit_and_metrics_are_live)
        run_case("agent_panel_renders_controller_requests", case_agent_panel_renders_controller_requests)

        report = {
            "generated_at": iso_now(),
            "artifact_dir": str(artifact_root),
            "agent_api": f"https://127.0.0.1:{agent_http_port}",
            "fake_locations": {
                "remote_agent_system": str(remote_agent),
                "installed_agent": str(installed_agent),
                "installed_agent_panel": str(installed_panel),
                "controller_workstation": str(artifact_root / "controller-workstation"),
            },
            "cert_sha256": cert_sha,
            "cases": cases,
            "executed_commands": state["exec_commands"],
            "mutation_id": state["mutation_id"],
            "event_count_seen": len(state["events"]),
            "healing_events_seen": len(state["healing_history"]),
            "screenshots": [str(path) for path in sorted(screenshots.glob("*.png"))],
            "controller_request_transcripts": [
                str(path) for path in sorted(request_dir.glob("*.json"))
            ],
            "logs": [str(path) for path in sorted(logs.glob("*.log"))],
        }
        (artifact_root / "report.json").write_text(
            json.dumps(report, indent=2, sort_keys=True), encoding="utf-8"
        )
        print(f"ARTIFACTS {artifact_root}")
    finally:
        for process in reversed(processes):
            process.stop()


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:  # noqa: BLE001 - CTest should show a crisp failure
        print(f"FAIL agent_panel_flow: {exc}", file=sys.stderr)
        raise
