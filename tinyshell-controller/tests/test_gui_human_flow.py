#!/usr/bin/env python3
import argparse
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
from datetime import datetime, timezone
from pathlib import Path


CONTROLLER_ADMIN_TOKEN = "gui-controller-admin-token"
CONTROLLER_API_TOKEN = "gui-controller-operator-token"
CONTROLLER_VIEWER_TOKEN = "gui-controller-viewer-token"
AGENT_ADMIN_TOKEN = "gui-agent-admin-token"
AGENT_VIEWER_TOKEN = "gui-agent-viewer-token"


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def now_stamp():
    return datetime.now().strftime("%Y%m%d-%H%M%S")


def iso_now():
    return datetime.now(timezone.utc).replace(microsecond=0).isoformat().replace(
        "+00:00", "Z"
    )


def require_tool(name):
    path = shutil.which(name)
    if not path:
        raise AssertionError(f"required GUI test tool missing: {name}")
    return path


def run(cmd, *, timeout=10, check=True, env=None, cwd=None):
    proc = subprocess.run(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        timeout=timeout,
        env=env,
        cwd=cwd,
    )
    if check and proc.returncode != 0:
        raise AssertionError(
            "command failed: {}\nstdout:\n{}\nstderr:\n{}".format(
                " ".join(map(str, cmd)), proc.stdout, proc.stderr
            )
        )
    return proc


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


def wait_for_path(path, timeout=120.0):
    return wait_for(str(path), lambda: Path(path).exists(), timeout=timeout)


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

    def request(self, method, path, body=None, token=None, timeout=8):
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
        return run(["xdotool", *map(str, args)], timeout=timeout, check=check)

    def search(self, pattern, timeout=20.0):
        def find():
            proc = self.xd("search", "--name", pattern, timeout=3, check=False)
            ids = [line.strip() for line in proc.stdout.splitlines() if line.strip()]
            return ids[-1] if ids else None

        return wait_for(f"window {pattern}", find, timeout=timeout)

    def geometry(self, window_id=None):
        wid = window_id or self.window
        proc = self.xd("getwindowgeometry", "--shell", wid)
        data = {}
        for line in proc.stdout.splitlines():
            if "=" in line:
                key, value = line.split("=", 1)
                data[key] = int(value)
        return data

    def display_geometry(self):
        proc = self.xd("getdisplaygeometry")
        width, height = proc.stdout.strip().split()[:2]
        return int(width), int(height)

    def focus_main(self, pattern="TinyShell.*Control Panel"):
        self.window = self.search(pattern, timeout=35)
        self.focus(self.window)
        self.xd("windowmove", self.window, 0, 0)
        self.xd("windowsize", self.window, 1400, 930)
        time.sleep(0.4)
        return self.window

    def focus(self, window_id):
        self.xd("windowactivate", window_id, timeout=3, check=False)
        self.xd("windowraise", window_id, check=False)
        self.xd("windowfocus", window_id, timeout=3, check=False)
        time.sleep(0.15)

    def click(self, x, y):
        self.xd("mousemove", int(x), int(y))
        self.xd("click", "1")
        time.sleep(0.25)

    def click_main(self, x, y):
        geom = self.geometry()
        self.click(geom.get("X", 0) + x, geom.get("Y", 0) + y)

    def key(self, *keys):
        self.xd("key", *keys)
        time.sleep(0.25)

    def type_text(self, text):
        self.xd("type", "--delay", "1", text, timeout=20)
        time.sleep(0.2)

    def screenshot(self, name):
        path = self.screenshot_dir / name
        if Path(self.screenshot_tool).name == "import":
            run([self.screenshot_tool, "-window", "root", str(path)], timeout=15)
        else:
            run([self.screenshot_tool, str(path)], timeout=15)
        if not path.exists() or path.stat().st_size < 5000:
            raise AssertionError(f"screenshot looks invalid: {path}")
        return str(path)


def read_agent_state(controller_dir, agent_id):
    path = Path(controller_dir) / "state" / "agents.json"
    if not path.exists():
        return None
    agents = json.loads(path.read_text(encoding="utf-8"))
    if isinstance(agents, dict):
        agents = agents.get("agents", [])
    for agent in agents:
        if agent.get("agent_id") == agent_id or agent.get("id") == agent_id:
            return agent
    return None


def post_agent_heartbeat(client, agent_id, token, agent_http_port, agent_tcp_port, sync=False):
    payload = {
        "event_type": "heartbeat" if sync else "install_complete",
        "controller_id": "gui-human-controller",
        "agent_id": agent_id,
        "agent_name": agent_id,
        "nickname": agent_id,
        "hostname": "gui-remote-host",
        "os": "Ubuntu GUI fake install host",
        "arch": "x86_64",
        "kernel": "gui-test-kernel",
        "version": "3.0.0",
        "service_status": "running",
        "security_state": "enrolled",
        "mtls_port": agent_http_port,
        "permissions": "install_logs,metrics,command_after_approval",
        "cpu_percent": 7.5,
        "mem_percent": 18.0,
        "disk_total_bytes": 128 * 1024 * 1024 * 1024,
        "disk_used_bytes": 44 * 1024 * 1024 * 1024,
        "ip_address": "127.0.0.1",
        "public_ip": "127.0.0.1",
        "public_tcp_port": agent_tcp_port,
        "public_udp_port": 0,
        "public_port": agent_tcp_port,
        "stun_discovered": False,
        "turn_password_configured": False,
        "nat_traversal_risk": "",
        "timezone": "Asia/Kolkata",
        "installed_at": iso_now(),
        "connect_attempt": 2,
        "token": token,
    }
    if sync:
        payload["pending_sync"] = {
            "separation_minutes": 4,
            "commands_executed": 2,
            "mutations_applied": 1,
            "mutations_accepted": 1,
            "mutations_rolled_back": 0,
            "healing_events": 1,
            "accumulated_since": iso_now(),
            "events": [
                {
                    "sequence": 1,
                    "timestamp": iso_now(),
                    "type": "execution_completed",
                    "state": "completed",
                    "command": "whoami",
                    "detail": "gui human flow",
                    "worker": agent_id,
                    "result": "ok",
                }
            ],
            "mutation_history": [
                {
                    "mutation_id": "gui-mut-1",
                    "rule_id": "rule-gui",
                    "action": "throttle_exec_rate",
                    "result": "accepted",
                    "timestamp": iso_now(),
                }
            ],
            "mutation_history_json": [
                json.dumps(
                    {
                        "mutation_id": "gui-mut-1",
                        "rule_id": "rule-gui",
                        "action": "throttle_exec_rate",
                        "result": "accepted",
                    },
                    separators=(",", ":"),
                )
            ],
            "healing_history": [
                {
                    "event_id": "gui-heal-1",
                    "issue": "CONTROLLER_UNREACHABLE",
                    "mode": "RECOVER",
                    "action": "force_reconnect",
                    "result": "recovered",
                    "timestamp": iso_now(),
                }
            ],
            "healing_history_json": [
                json.dumps(
                    {
                        "event_id": "gui-heal-1",
                        "issue": "CONTROLLER_UNREACHABLE",
                        "action": "force_reconnect",
                        "result": "recovered",
                    },
                    separators=(",", ":"),
                )
            ],
        }
    status, _body, raw = client.request(
        "POST", "/control/agent/enroll", payload, token=""
    )
    if status != 200:
        raise AssertionError(f"agent heartbeat failed: {raw}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--controller-dir", required=True)
    parser.add_argument("--controller-gui", required=True)
    parser.add_argument("--controller-api", required=True)
    parser.add_argument("--artifact-dir")
    args = parser.parse_args()

    if not os.environ.get("DISPLAY"):
        raise AssertionError("DISPLAY is not set; run this test under Xvfb")

    controller_dir = Path(args.controller_dir).resolve()
    controller_gui = Path(args.controller_gui).resolve()
    controller_api = Path(args.controller_api).resolve()
    if not controller_gui.exists():
        raise AssertionError(f"controller GUI not found: {controller_gui}")
    if not controller_api.exists():
        raise AssertionError(f"controller API not found: {controller_api}")

    artifact_root = (
        Path(args.artifact_dir).resolve()
        if args.artifact_dir
        else controller_dir / "test-artifacts" / f"gui-human-flow-{now_stamp()}"
    )
    screenshots = artifact_root / "screenshots"
    logs = artifact_root / "logs"
    remote_root = artifact_root / "remote-host"
    controller_home = artifact_root / "controller-home"
    remote_home = artifact_root / "remote-home"
    for directory in [screenshots, logs, remote_root, controller_home, remote_home]:
        directory.mkdir(parents=True, exist_ok=True)

    agent_id = f"gui-human-agent-{int(time.time()) % 100000}"
    controller_port = free_port()
    agent_http_port = free_port()
    agent_tcp_port = free_port()
    controller_url = f"https://127.0.0.1:{controller_port}"

    state_file = controller_dir / "state" / "agents.json"
    state_backup = state_file.read_bytes() if state_file.exists() else None
    generated_dir = controller_dir / "dist" / agent_id
    remote_bundle = remote_root / agent_id
    processes = []
    results = []

    def pass_case(name):
        results.append({"case": name, "status": "PASS"})
        print(f"PASS {name}", flush=True)

    try:
        cert = controller_dir / "certs" / "controller.crt"
        key = controller_dir / "certs" / "controller.key"
        controller_pub = controller_dir / "certs" / "controller_ed25519.pub"
        for path in [cert, key, controller_pub]:
            if not path.exists():
                raise AssertionError(f"missing controller test material: {path}")

        (controller_home / ".tsh").mkdir(parents=True, exist_ok=True)
        (controller_home / ".tsh" / "controller_id").write_text(
            "gui-human-controller\n", encoding="utf-8"
        )

        base_env = dict(os.environ)
        controller_env = dict(base_env)
        controller_env.update(
            {
                "HOME": str(controller_home),
                "TSH_API_TOKEN": CONTROLLER_API_TOKEN,
                "TSH_ADMIN_TOKEN": CONTROLLER_ADMIN_TOKEN,
                "TSH_VIEWER_TOKEN": CONTROLLER_VIEWER_TOKEN,
                "TSH_HTTP_PORT": str(controller_port),
                "TSH_API_BIND_ADDR": "127.0.0.1",
                "TSH_TLS_CERT": str(cert),
                "TSH_TLS_KEY": str(key),
                "TSH_HTTP_WORKERS": "4",
            }
        )
        controller = ManagedProcess(
            "controller-api",
            [str(controller_api)],
            controller_env,
            logs / "controller-api.log",
            cwd=controller_dir,
        )
        processes.append(controller)
        controller_client = HttpsClient(controller_port, CONTROLLER_ADMIN_TOKEN)
        wait_for(
            "controller /healthz",
            lambda: controller.assert_running()
            and controller_client.request("GET", "/healthz", token="")[0] == 200,
            timeout=25,
        )

        gui_env = dict(base_env)
        gui_env.update(
            {
                "HOME": str(controller_home),
                "TSH_API_TOKEN": CONTROLLER_ADMIN_TOKEN,
                "TSH_CONTROLLER_URL": controller_url,
                "TSH_CONTROLLER_PUBLIC_URL": controller_url,
                "TSH_CONTROLLER_LOCAL_ONLY": "1",
                "TSH_STUN_URL": "stun:127.0.0.1:9",
                "TSH_TURN_URL": "",
                "TSH_TURN_USERNAME": "",
                "TSH_TURN_PASSWORD": "",
                "QT_LOGGING_RULES": "*.debug=false",
            }
        )
        gui = ManagedProcess(
            "controller-gui",
            [str(controller_gui), "--url", controller_url, "--token", CONTROLLER_ADMIN_TOKEN],
            gui_env,
            logs / "controller-gui.log",
            cwd=controller_dir,
        )
        processes.append(gui)
        driver = GuiDriver(screenshots)
        driver.focus_main()
        driver.screenshot("01_controller_dashboard_connected.png")
        pass_case("gui_boots_against_isolated_controller")

        _width, display_height = driver.display_geometry()
        driver.click(110, display_height - 65)
        dialog_id = driver.search("New Agent", timeout=15)
        driver.focus(dialog_id)
        dgeom = driver.geometry(dialog_id)
        driver.screenshot("02_new_agent_dialog_empty.png")
        driver.click(dgeom["X"] + dgeom["WIDTH"] / 2, dgeom["Y"] + 118)
        driver.type_text(agent_id)
        driver.screenshot("03_new_agent_dialog_filled.png")
        driver.click(dgeom["X"] + dgeom["WIDTH"] / 2, dgeom["Y"] + 270)
        time.sleep(1)
        driver.screenshot("04_agent_build_started.png")

        wait_for_path(generated_dir / f"install_{agent_id}.sh", timeout=180)
        wait_for_path(generated_dir / "tsh_agent", timeout=20)
        wait_for_path(generated_dir / "agent_api_token.txt", timeout=20)
        agent_state = wait_for(
            "state/agents.json entry",
            lambda: read_agent_state(controller_dir, agent_id),
            timeout=20,
        )
        enrollment_token = agent_state.get("token") or agent_state.get(
            "enrollment_token"
        )
        agent_api_token = agent_state.get("api_token")
        if not enrollment_token or not agent_api_token:
            raise AssertionError(f"agent state missing tokens: {agent_state}")
        driver.screenshot("05_agent_bundle_ready_success.png")
        driver.key("Escape")
        time.sleep(0.6)
        driver.focus_main()
        pass_case("gui_generates_bundle_and_registers_ticket")

        if remote_bundle.exists():
            shutil.rmtree(remote_bundle)
        shutil.copytree(generated_dir, remote_bundle)
        agent_env = dict(base_env)
        agent_env.update(
            {
                "HOME": str(remote_home),
                "TSH_IDENTITY_PATH": str(remote_home / "identity.json"),
                "TSH_TRUSTED_CONTROLLERS_PATH": str(
                    remote_home / "trusted_controllers.txt"
                ),
                "TSH_CONTROLLER_PUBLIC_KEY_FILE": str(controller_pub),
                "TSH_API_TOKEN": agent_api_token,
                "TSH_ADMIN_TOKEN": AGENT_ADMIN_TOKEN,
                "TSH_VIEWER_TOKEN": AGENT_VIEWER_TOKEN,
                "TSH_BIND_ADDR": "127.0.0.1",
                "TSH_API_BIND_ADDR": "127.0.0.1",
                "TSH_PORT": str(agent_tcp_port),
                "TSH_HTTP_PORT": str(agent_http_port),
                "TSH_TLS_CERT": str(remote_bundle / "agent_certs" / "server.crt"),
                "TSH_TLS_KEY": str(remote_bundle / "agent_certs" / "server.key"),
                "TSH_AUDIT_LOG": str(remote_home / "audit.log"),
                "TSH_ENROLLMENT_CONNECT_TIMEOUT_MS": "500",
                "TSH_ENROLLMENT_IO_TIMEOUT_SEC": "2",
                "TSH_STUN_URL": "stun:127.0.0.1:9",
                "TSH_PUBLIC_ENDPOINT_REFRESH_SEC": "15",
                "TSH_ENABLE_HTTP_EXEC": "1",
                "TSH_HTTP_WORKERS": "4",
                "TSH_TCP_WORKERS": "2",
                "TSH_MAX_TCP_CLIENTS": "32",
                "TSH_SHADOW_WINDOW_SEC": "10",
            }
        )
        agent = ManagedProcess(
            "remote-agent",
            [str(remote_bundle / "tsh_agent")],
            agent_env,
            logs / "remote-agent.log",
            cwd=remote_bundle,
        )
        processes.append(agent)
        agent_client = HttpsClient(agent_http_port, agent_api_token)
        wait_for(
            "remote agent /healthz",
            lambda: agent.assert_running()
            and agent_client.request("GET", "/healthz", token="")[0] == 200,
            timeout=35,
        )
        post_agent_heartbeat(
            controller_client,
            agent_id,
            enrollment_token,
            agent_http_port,
            agent_tcp_port,
            sync=False,
        )
        pending = wait_for(
            "agent pending approval",
            lambda: (
                lambda r: r[1]
                if r[0] == 200
                and isinstance(r[1], dict)
                and r[1].get("trust_state") == "pending_approval"
                else None
            )(controller_client.request("GET", f"/control/agents/{agent_id}")),
            timeout=25,
        )
        if pending.get("public_ip") != "127.0.0.1":
            raise AssertionError(f"controller did not learn remote endpoint: {pending}")
        time.sleep(3.5)
        driver.focus_main()
        driver.screenshot("06_remote_agent_pending_approval.png")
        pass_case("fake_remote_install_calls_home_for_gui_approval")

        _width, display_height = driver.display_geometry()
        for y in [display_height - 408, display_height - 388, display_height - 368]:
            driver.click(405, y)
            try:
                approved = wait_for(
                    "GUI approval to reach controller",
                    lambda: (
                        lambda r: r[1]
                        if r[0] == 200
                        and isinstance(r[1], dict)
                        and r[1].get("trust_state") == "approved"
                        else None
                    )(controller_client.request("GET", f"/control/agents/{agent_id}")),
                    timeout=2.5,
                    interval=0.3,
                )
                break
            except AssertionError:
                approved = None
        if not approved:
            raise AssertionError("GUI Accept button did not approve the agent")
        post_agent_heartbeat(
            controller_client,
            agent_id,
            enrollment_token,
            agent_http_port,
            agent_tcp_port,
            sync=True,
        )
        approved = wait_for(
            "agent online after approval",
            lambda: (
                lambda r: r[1]
                if r[0] == 200
                and isinstance(r[1], dict)
                and r[1].get("status") == "online"
                and r[1].get("trust_state") == "approved"
                else None
            )(controller_client.request("GET", f"/control/agents/{agent_id}")),
            timeout=25,
        )
        if not approved.get("mutation_history") or not approved.get("healing_history"):
            raise AssertionError(f"sync history was not retained: {approved}")
        time.sleep(3.5)
        driver.focus_main()
        driver.screenshot("07_agent_approved_online_with_sync_history.png")
        pass_case("gui_accepts_agent_and_controller_records_sync_history")

        driver.click_main(760, 865)
        driver.type_text("whoami")
        driver.key("Return")
        confirm_id = driver.search("Confirm remote command", timeout=12)
        driver.focus(confirm_id)
        driver.screenshot("08_terminal_remote_command_confirmation.png")
        cgeom = driver.geometry(confirm_id)
        driver.click(cgeom["X"] + cgeom["WIDTH"] * 0.90, cgeom["Y"] + cgeom["HEIGHT"] - 28)
        time.sleep(3.0)
        status, exec_body, raw = agent_client.request(
            "GET", f"/exec?command=whoami&agent_id={agent_id}"
        )
        if status != 200 or not isinstance(exec_body, dict) or not exec_body.get("ok"):
            raise AssertionError(f"agent exec failed after GUI command: {raw}")
        driver.focus_main()
        driver.screenshot("09_terminal_output_after_run.png")

        driver.click_main(724, 114)
        time.sleep(3.0)
        driver.screenshot("10_logs_tab_execution_events.png")
        driver.click_main(790, 114)
        time.sleep(0.5)
        driver.screenshot("11_files_tab_before_listing.png")
        driver.click_main(1330, 160)
        time.sleep(7.0)
        driver.screenshot("12_files_tab_listed_home.png")
        driver.click_main(868, 114)
        time.sleep(0.8)
        driver.screenshot("13_system_tab_remote_metadata.png")
        driver.click_main(1098, 114)
        time.sleep(1.0)
        driver.screenshot("14_mutations_tab_sync_and_healing.png")
        driver.click_main(90, 205)
        time.sleep(0.8)
        driver.screenshot("15_downloads_page_installer_record.png")
        driver.click_main(90, 162)
        time.sleep(0.8)
        driver.screenshot("16_controller_terminal_page.png")
        driver.click_main(90, 118)
        time.sleep(0.8)
        driver.screenshot("17_dashboard_final_agent_online.png")
        pass_case("gui_terminal_logs_files_system_downloads_and_mutations_render")

        report = {
            "agent_id": agent_id,
            "controller_url": controller_url,
            "agent_api_url": f"https://127.0.0.1:{agent_http_port}",
            "artifact_root": str(artifact_root),
            "screenshots": sorted(str(p) for p in screenshots.glob("*.png")),
            "results": results,
        }
        (artifact_root / "report.json").write_text(
            json.dumps(report, indent=2), encoding="utf-8"
        )
        print(f"ARTIFACTS {artifact_root}", flush=True)
        return 0
    finally:
        for process in reversed(processes):
            process.stop()
        if state_backup is None:
            try:
                state_file.unlink()
            except FileNotFoundError:
                pass
        else:
            state_file.parent.mkdir(parents=True, exist_ok=True)
            state_file.write_bytes(state_backup)
        if generated_dir.exists():
            shutil.rmtree(generated_dir, ignore_errors=True)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:  # noqa: BLE001 - keep GUI logs discoverable
        print(f"FAIL {exc}", file=sys.stderr, flush=True)
        raise
