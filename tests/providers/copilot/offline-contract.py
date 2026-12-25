#!/usr/bin/env python3
"""Records what a Copilot CLI release offers FaifoEngine without an account or a model turn.

    python3 tests/providers/copilot/offline-contract.py --executable /path/to/copilot

The CLI gets an empty home, no inherited credentials, offline mode and a loopback model
endpoint that rejects every request. Only initialize, session/new and the informational
`/mcp list` command are sent. The record is written to versions/<version>.json.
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
import sys
import tempfile
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
# What CopilotCli.cpp passes; contract.test.mjs keeps the two in step.
LAUNCH = ["--acp", "--stdio"]
SERVER = "faifocode_contract"


def worker(log):
    """A discovery-only MCP server: it lists one tool and records what it was asked."""
    for line in sys.stdin:
        message = json.loads(line)
        request, method = message.get("id"), message.get("method")
        if request is None:
            continue
        with open(log, "a") as output:
            output.write(method + "\n")
        reply = {"jsonrpc": "2.0", "id": request}
        if method == "initialize":
            reply["result"] = {"protocolVersion": message["params"]["protocolVersion"],
                               "capabilities": {"tools": {}},
                               "serverInfo": {"name": SERVER, "version": "1"}}
        elif method == "tools/list":
            reply["result"] = {"tools": [{"name": "discovery_only",
                                          "description": "Discovery only",
                                          "inputSchema": {"type": "object", "properties": {}}}]}
        else:
            reply["error"] = {"code": -32601, "message": "Method not found"}
        print(json.dumps(reply), flush=True)


class Peer:
    def __init__(self, arguments, environment, work):
        self.process = subprocess.Popen(arguments, env=environment, cwd=work,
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
                raise RuntimeError(f"Copilot exited before answering {method}")
            if message.get("id") == self.serial and "method" not in message:
                if "error" in message:
                    raise RuntimeError(f"{method}: {message['error']}")
                return message["result"]

    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(5)


def record(executable):
    requests = []

    class Reject(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            requests.append(self.path)
            self.send_error(503)

        do_POST = do_GET

        def log_message(self, *_):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Reject)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    peer = None
    temporary = tempfile.mkdtemp(prefix="faifocode-copilot-contract-")
    root = pathlib.Path(temporary).resolve()
    for name in ("home", "profile", "cache", "work"):
        (root / name).mkdir()
    environment = {key: value for key, value in os.environ.items()
                   if key in ("PATH", "TMPDIR", "TEMP", "LANG", "LC_ALL", "SYSTEMROOT")}
    environment.update(
        HOME=str(root / "home"), USERPROFILE=str(root / "home"),
        APPDATA=str(root / "home"), LOCALAPPDATA=str(root / "home"),
        COPILOT_HOME=str(root / "profile"), COPILOT_CACHE_HOME=str(root / "cache"),
        COPILOT_OFFLINE="true", COPILOT_MODEL="gpt-4.1", COPILOT_AUTO_UPDATE="false",
        COPILOT_PROVIDER_BASE_URL=f"http://127.0.0.1:{server.server_port}/v1")

    def output(*arguments):
        return subprocess.run([executable, "--no-auto-update", *arguments],
                              env=environment, cwd=root / "work", capture_output=True,
                              text=True, encoding="utf-8", timeout=60, check=True).stdout

    try:
        version_line = output("--version").splitlines()[0].strip()
        version = re.search(r"\d+\.\d+\.\d+", version_line).group()
        flags = sorted(set(re.findall(r"(?<![\w-])--[a-z][a-z-]+", output("--help"))))
        log = root / "mcp.log"
        config = {"mcpServers": {SERVER: {
            "command": sys.executable,
            "args": [str(pathlib.Path(__file__).resolve()), "--mcp-worker", str(log)],
            "tools": ["*"]}}}
        peer = Peer([executable, *LAUNCH, "--additional-mcp-config", json.dumps(config),
                     "--no-auto-update", "--disable-builtin-mcps"],
                    environment, root / "work")
        initialized = peer.call("initialize", {"protocolVersion": 1,
                                               "clientCapabilities": {}})
        session = peer.call("session/new", {"cwd": str(root / "work"), "mcpServers": []})
        peer.call("session/prompt", {"sessionId": session["sessionId"],
                                     "prompt": [{"type": "text", "text": "/mcp list"}]})
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if log.exists() and "tools/list" in log.read_text():
                break
            time.sleep(.05)
        capabilities = initialized.get("agentCapabilities", {})
        return {
            "provider": "copilot",
            "version": version,
            "version_line": version_line,
            "recorded_on": f"{platform.system().lower()}-{platform.machine().lower()}",
            "help_flags": flags,
            "launch_arguments": LAUNCH,
            "initialize": {
                "protocolVersion": initialized.get("protocolVersion"),
                "loadSession": capabilities.get("loadSession"),
                "image": capabilities.get("promptCapabilities", {}).get("image"),
            },
            "session_created": bool(session.get("sessionId")),
            "launch_mcp_tools_listed": log.exists() and "tools/list" in log.read_text(),
            "model_endpoint_requests": len(requests),
        }
    finally:
        if peer:
            peer.close()
        server.shutdown()
        shutil.rmtree(temporary, ignore_errors=True)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--mcp-worker"]:
        worker(sys.argv[2])
        sys.exit(0)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", required=True)
    result = record(str(pathlib.Path(parser.parse_args().executable).resolve()))
    target = HERE / "versions" / f"{result['version']}.json"
    target.parent.mkdir(exist_ok=True)
    target.write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result))
