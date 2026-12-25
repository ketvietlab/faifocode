#!/usr/bin/env python3
"""Records what a Cursor or Antigravity CLI release offers FaifoEngine without an account.

    python3 tests/providers/acp-offline-contract.py --provider cursor \\
        --executable /path/to/cursor-agent
    python3 tests/providers/acp-offline-contract.py --provider antigravity \\
        --executable /path/to/agy

The CLI gets an empty home and configuration, no inherited credentials, its updater switched off
where it documents a way, and a loopback proxy that rejects every request. On macOS it also runs
under sandbox-exec with no network beyond loopback, no Keychain and no access to the caller's
home. Only --version, --help, ACP initialize and ACP session/new are used, never a prompt or
authentication. The record is written to <provider>/versions/<version>.json.
"""
import argparse
import http.server
import json
import os
import pathlib
import platform
import queue
import re
import shutil
import subprocess
import tempfile
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
# What CursorAdapter.cpp and AntigravityAdapter.cpp pass; contract.test.mjs keeps them in step.
PROVIDERS = {
    "cursor": {"launch": ["acp"], "commands": ["acp", "models"], "environment": {}},
    "antigravity": {"launch": ["acp"], "commands": ["acp", "models", "usage"],
                    "environment": {"AGY_CLI_DISABLE_AUTO_UPDATE": "true"}},
}
SANDBOX = """(version 1)
(allow default)
(deny network-outbound (remote ip))
(allow network-outbound (remote ip "localhost:*"))
(deny mach-lookup (global-name "com.apple.SecurityServer")
    (global-name "com.apple.securityd.xpc") (global-name "com.apple.security.agent"))
(deny file-read-data file-write* (subpath (param "CALLER_HOME")))
"""


class Peer:
    def __init__(self, command, environment, work):
        self.process = subprocess.Popen(command, env=environment, cwd=work,
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.DEVNULL, text=True, encoding="utf-8")
        self.messages = queue.Queue()
        self.serial = 0

        def read():
            for line in self.process.stdout:
                try:
                    self.messages.put(json.loads(line))
                except ValueError:
                    pass
            self.messages.put(None)

        threading.Thread(target=read, daemon=True).start()

    def call(self, method, params):
        self.serial += 1
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.serial,
                                             "method": method, "params": params}) + "\n")
        self.process.stdin.flush()
        deadline = time.monotonic() + 30
        while True:
            message = self.messages.get(timeout=max(.01, deadline - time.monotonic()))
            if message is None:
                raise RuntimeError(f"the CLI exited before answering {method}")
            if message.get("id") == self.serial and "method" not in message:
                return message

    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(5)


def record(provider, executable):
    spec = PROVIDERS[provider]
    requests = []

    class Reject(http.server.BaseHTTPRequestHandler):
        def reject(self):
            requests.append(self.command)
            self.send_error(503)

        do_GET = do_POST = do_CONNECT = reject

        def log_message(self, *_):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Reject)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    peer = None
    temporary = tempfile.mkdtemp(prefix="faifocode-acp-contract-")
    root = pathlib.Path(temporary).resolve()
    for name in ("home", "config", "data", "work", "tmp"):
        (root / name).mkdir()
    home = str(root / "home")
    proxy = f"http://127.0.0.1:{server.server_port}"
    environment = {key: value for key, value in os.environ.items()
                   if key in ("PATH", "LANG", "LC_ALL", "SYSTEMROOT")}
    environment.update(
        HOME=home, USERPROFILE=home, APPDATA=home, LOCALAPPDATA=home,
        XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"),
        CURSOR_CONFIG_DIR=str(root / "config"), CURSOR_DATA_DIR=str(root / "data"),
        TMPDIR=str(root / "tmp"), TEMP=str(root / "tmp"), NO_BROWSER="1",
        HTTP_PROXY=proxy, HTTPS_PROXY=proxy, http_proxy=proxy, https_proxy=proxy,
        **spec["environment"])
    wrapper = []
    if platform.system() == "Darwin":
        wrapper = ["/usr/bin/sandbox-exec", "-D",
                   f"CALLER_HOME={pathlib.Path.home().resolve()}", "-p", SANDBOX]

    def run(*arguments):
        result = subprocess.run([*wrapper, executable, *arguments], env=environment,
                                cwd=root / "work", capture_output=True, text=True,
                                encoding="utf-8", timeout=90, check=True)
        return result.stdout + result.stderr

    try:
        version_line = run("--version").strip().splitlines()[0].strip()
        version = re.search(r"\d+\.\d+\.\d+", version_line).group()
        help_text = run("--help")
        flags = sorted(set(re.findall(r"(?<![\w-])--[a-z][a-z-]+", help_text)))
        commands = [name for name in spec["commands"]
                    if re.search(rf"(?m)^\s+{name}\b", help_text)]
        peer = Peer([*wrapper, executable, *spec["launch"]], environment, root / "work")
        answer = peer.call("initialize", {"protocolVersion": 1, "clientCapabilities": {}})
        initialized = answer["result"]
        capabilities = initialized.get("agentCapabilities", {})
        session = peer.call("session/new", {"cwd": str(root / "work"), "mcpServers": []})
        created = bool(session.get("result", {}).get("sessionId"))
        return {
            "provider": provider,
            "version": version,
            "version_line": version_line,
            "recorded_on": f"{platform.system().lower()}-{platform.machine().lower()}",
            "help_flags": flags,
            "help_commands": commands,
            "launch_arguments": spec["launch"],
            "initialize": {
                "protocolVersion": initialized.get("protocolVersion"),
                "loadSession": capabilities.get("loadSession"),
                "image": capabilities.get("promptCapabilities", {}).get("image"),
                "sessionCapabilities": sorted(capabilities.get("sessionCapabilities", {})),
            },
            "session_created": created,
            "session_error_code": None if created else session.get("error", {}).get("code"),
            "proxy_requests": len(requests),
        }
    finally:
        if peer:
            peer.close()
        server.shutdown()
        shutil.rmtree(temporary, ignore_errors=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--provider", required=True, choices=sorted(PROVIDERS))
    parser.add_argument("--executable", required=True)
    arguments = parser.parse_args()
    result = record(arguments.provider, str(pathlib.Path(arguments.executable).resolve()))
    target = HERE / arguments.provider / "versions" / f"{result['version']}.json"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result))
