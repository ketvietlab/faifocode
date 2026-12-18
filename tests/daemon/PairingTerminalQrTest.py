"""Exercise faifoctl against a fake daemon. Only synthetic links enter the PTY."""
import argparse
import base64
import errno
import fcntl
import json
import os
from pathlib import Path
import pty
import re
import select
import socket
import struct
import subprocess
import tempfile
import termios
from concurrent.futures import ThreadPoolExecutor

TICKET = "12345678-1234-4321-9abc-123456789abc"
FINGERPRINT = base64.urlsafe_b64encode(bytes(range(32))).rstrip(b"=").decode()
LINK = (
    f"ketplus://pair?ticket={TICKET}&secret=fixture%2B{'a' * 37}"
    f"&machine=87654321-4321-4321-9abc-123456789abc&kv=2&fp={FINGERPRINT}"
)
REPLY = {"ok": True, "ticket": {"id": TICKET}, "pairing_code": LINK}


def serve_once(listener, operation, payload, response):
    with listener.accept()[0] as connection:
        connection.settimeout(5)
        with connection.makefile("rb") as messages:
            for expected_type, result in (("daemon.hello", {"ok": True}), (operation, response)):
                size = struct.unpack(">I", messages.read(4))[0]
                request = json.loads(messages.read(size))
                assert request["message_type"] == expected_type
                if expected_type == operation:
                    assert request["payload"] == payload
                reply = json.dumps({
                    "correlation_id": request["message_id"],
                    "payload": result,
                }).encode()
                connection.sendall(struct.pack(">I", len(reply)) + reply)
            assert messages.read(1) == b"", "CLI sent an extra request after receiving its ticket"


def run_cli(command, columns=None):
    environment = {**os.environ, "TERM": "xterm-256color"}
    if columns is None:
        result = subprocess.run(command, capture_output=True, env=environment, timeout=8)
        return result.returncode, result.stdout, result.stderr

    master, slave = pty.openpty()
    try:
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 60, columns, 0, 0))
        with subprocess.Popen(command, stdout=slave, stderr=subprocess.PIPE, env=environment) as cli:
            os.close(slave)
            slave = None
            try:
                output = bytearray()
                while True:
                    if not select.select([master], [], [], 8)[0]:
                        raise TimeoutError("faifoctl stopped responding")
                    try:
                        chunk = os.read(master, 4096)
                    except OSError as error:
                        if error.errno != errno.EIO:
                            raise
                        break
                    if not chunk:
                        break
                    output.extend(chunk)
                _, error = cli.communicate(timeout=8)
                return cli.returncode, bytes(output), error
            finally:
                if cli.poll() is None:
                    cli.kill()
    finally:
        if slave is not None:
            os.close(slave)
        os.close(master)


def modules_from_terminal(output):
    glyphs = {" ": (255, 255), "▀": (0, 255), "▄": (255, 0), "█": (0, 0)}
    rows = []
    for line in output.decode("utf-8").splitlines():
        rendered = re.fullmatch(r"\x1b\[0;30;107m([ ▀▄█]+)\x1b\[0m", line)
        assert rendered, "Unexpected terminal color or QR cell"
        columns = [glyphs[glyph] for glyph in rendered[1]]
        rows.extend(bytes(row) for row in zip(*columns))
    width = len(rows[0])
    assert len(rows) == width + 1  # Odd module count padded to a complete terminal cell.
    assert all(len(row) == width for row in rows)
    assert all(row == b"\xff" * width for row in rows[:4] + rows[-5:])
    assert all(row[:4] == row[-4:] == b"\xff" * 4 for row in rows)
    return rows


def decode(rows, decoder, directory):
    scale = 6
    image = directory / "synthetic-pairing.pgm"
    image.write_bytes(
        f"P5\n{len(rows[0]) * scale} {len(rows) * scale}\n255\n".encode()
        + b"".join(
            b"".join(bytes([pixel]) * scale for pixel in row) * scale for row in rows
        )
    )
    result = subprocess.run(
        [decoder, "--quiet", "--raw", image], capture_output=True, check=True, timeout=10
    )
    assert result.stdout == LINK.encode() + b"\n", "Decoded QR changed the pairing link bytes"


def verify(binary, decoder):
    with tempfile.TemporaryDirectory(dir="/tmp", prefix="faifoctl-qr-") as temporary:
        directory = Path(temporary)
        token = directory / "token"
        token.touch(mode=0o600)
        token.write_text("t" * 43)
        address = str(directory / "socket")
        command = [binary, "--socket", address, "--token-file", str(token), "--timeout", "3"]
        with socket.socket(socket.AF_UNIX) as listener, ThreadPoolExecutor(max_workers=1) as pool:
            listener.bind(address)
            listener.listen()
            listener.settimeout(5)

            def call(args, response=REPLY, columns=None, operation="remote.pairing.create", payload=None):
                server = pool.submit(serve_once, listener, operation, payload or {}, response)
                result = run_cli(command + args, columns)
                server.result(timeout=8)
                return result

            pair = ["pairing", "create"]
            qr = pair + ["--qr"]
            code, output, error = call(pair)
            assert code == 0 and not error and json.loads(output) == REPLY

            runner = {"ok": True, "token": "fixture-runner"}
            code, output, error = call(
                ["runner", "pair", "create", "--runner", "fixture"],
                runner, operation="runner.pairing.create", payload={"runner_id": "fixture"},
            )
            assert code == 0 and not error and json.loads(output) == runner

            code, output, error = call(qr, columns=100)
            assert code == 0 and not error and LINK.encode() not in output
            rows = modules_from_terminal(output)
            width = len(rows[0])
            assert call(qr, columns=width) == (0, output, b"")
            code, output, error = call(qr, columns=width - 1)
            assert code != 0 and not output and f"{width} terminal columns".encode() in error
            assert b"://" not in error and b"fixture" not in error

            invalid = (
                {key: value for key, value in REPLY.items() if key != "pairing_code"},
                {**REPLY, "pairing_code": LINK.split("&fp=")[0]},
                {**REPLY, "pairing_code": LINK + "&ticket=other"},
                {**REPLY, "ticket": {"id": "other"}},
            )
            for response in invalid:
                code, output, error = call(qr, response, columns=100)
                assert code != 0 and not output and b"valid pairing link" in error
                assert b"://" not in error and b"fixture" not in error
            code, output, error = call(
                qr, {"ok": False, "error_message": "Pairing unavailable"}, columns=100
            )
            assert code != 0 and not output and b"Pairing unavailable" in error

            for args, message in (
                (qr, b"interactive terminal"),
                (["pairing", "status", TICKET, "--qr"], b"only valid with pairing create"),
                (["runner", "pair", "create", "--qr"], b"only valid with pairing create"),
                (["call", "remote.pairing.create", "--qr"], b"only valid with pairing create"),
                (qr + ["extra"], b"only valid with pairing create"),
            ):
                code, output, error = run_cli(command + args)
                assert code == 2 and not output and message in error
            assert not select.select([listener], [], [], 0)[0], "Rejected CLI call opened IPC"

            code, output, error = run_cli(command + ["--help"])
            assert code == 0 and b"--qr" in output
            if decoder:
                decode(rows, decoder, directory)
                print(f"Independent QR decode matched {len(LINK.encode())} bytes ({width} columns).")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("faifoctl")
    parser.add_argument("--decoder", help="Path to zbarimg for independent QR decoding")
    args = parser.parse_args()
    verify(args.faifoctl, args.decoder)
