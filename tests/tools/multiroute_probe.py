#!/usr/bin/env python3
"""Exercise the desktop routing controls against local CAT and rotor simulators."""
import argparse
import os
from pathlib import Path
import socket
import socketserver
import struct
import subprocess
import tempfile
import threading
import time
from contextlib import ExitStack


def digital_status(transmitting):
    def utf8(value):
        return struct.pack(">I", len(value)) + value
    return (struct.pack(">III", 0xADBCCBDA, 3, 1) + utf8(b"Decodium") + struct.pack(">Q", 144174000)
            + utf8(b"FT8") + utf8(b"") + utf8(b"") + utf8(b"FT8")
            + struct.pack(">???II", True, transmitting, False, 1500, 1500)
            + utf8(b"9H1SR") + utf8(b"JM75FV") + utf8(b""))


class Handler(socketserver.StreamRequestHandler):
    def handle(self):
        for raw in self.rfile:
            command = raw.decode().strip().removeprefix("+")
            self.server.commands.append(command)
            if command == "t" and self.server.digital_port:
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
                    udp.sendto(digital_status(self.server.digital_tx), ("127.0.0.1", self.server.digital_port))
                time.sleep(0.25)  # deliver the UDP status while CAT is still answering
            if command == "t" and self.server.delay:
                time.sleep(2.1)
            if self.server.kind == "rotor":
                reply = "90\n0\n" if command == "p" else "RPRT 0\n"
            else:
                reply = {
                    "f": "get_freq:\nFrequency: 14074000\nRPRT 0\n",
                    "m": "get_mode:\nMode: USB\nPassband: 2400\nRPRT 0\n",
                    "t": self.server.ptt,
                }.get(command, "RPRT 0\n")
            self.wfile.write(reply.encode())
            self.wfile.flush()


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


cases = ("radio1", "auto-rotor", "bandchange", "disconnect", "same-endpoint", "same-rotor",
         "config", "follow-auto", "follow-manual", "follow-legacy", "follow-default", "late-ptt", "tx1", "tx2", "unknown-ptt", "bad-ptt", "client-rx", "client-tx")
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("binary", type=Path)
group = parser.add_mutually_exclusive_group()
for case in cases:
    group.add_argument("--" + case, dest="case", action="store_const", const=case)
args = parser.parse_args()
case = args.case
destination = 1 if case in ("radio1", "tx1", "follow-default") else 2
follow = bool(case and case.startswith("follow-"))
blocked = case in ("client-tx", "late-ptt", "tx1", "tx2", "unknown-ptt", "bad-ptt", "same-endpoint", "disconnect")


def has_write(commands):
    return any(c.startswith(("F ", "M ", "T ")) for c in commands)


with ExitStack() as stack:
    root = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="decolog-multiroute-")))

    settings = root / "settings" / "Decodium" / "DecoDXLog.ini"
    settings.parent.mkdir(parents=True)
    settings.write_text("[decolink]\nenabled=false\n[hamhublink]\nenabled=false\n", encoding="utf-8")

    def start(kind):
        server = stack.enter_context(Server(("127.0.0.1", 0), Handler))
        server.kind = kind
        server.commands = []
        server.delay = False
        server.digital_port = 0
        server.ptt = "get_ptt:\nPTT: 0\nRPRT 0\n"
        threading.Thread(target=server.serve_forever, daemon=True).start()
        return server

    first, second, rotor1, rotor2 = (start(kind) for kind in ("rig", "rig", "rotor", "rotor"))
    selected, other = (first, second) if destination == 1 else (second, first)
    if case in ("tx1", "tx2"):
        selected.ptt = "get_ptt:\nPTT: 1\nRPRT 0\n"
    elif case == "unknown-ptt":
        selected.ptt = "get_ptt:\nRPRT -4\n"
    elif case == "bad-ptt":
        selected.ptt = "get_ptt:\nPTT: invalid\nRPRT 0\n"

    selected.delay = case == "late-ptt"

    udp_port = 0
    if case in ("client-rx", "client-tx"):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.bind(("127.0.0.1", 0))
            udp_port = sock.getsockname()[1]
        selected.digital_port = udp_port
        selected.digital_tx = case == "client-tx"

    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software",
               DECODXLOG_DATA_ROOT=str(root / "data"), DECODXLOG_GRAB_MS="8000", DECODXLOG_TEST_SILENT="1")
    command = [str(args.binary.resolve()), "--software-renderer", "--settings", str(root / "settings"),
               "--db", str(root / "log.sqlite"), "--port", str(udp_port), "--rig", f"127.0.0.1:{first.server_address[1]}",
               "--grab", str(root / "screen.png")]
    scenario = {"client-tx": "auto", "client-rx": "auto", "auto-rotor": "auto", "tx1": "auto", "tx2": "auto", "unknown-ptt": "bandchange",
                "bad-ptt": "auto", "late-ptt": "auto", "same-rotor": "auto"}.get(case, case or "connected")
    second_port = (first if case == "same-endpoint" else second).server_address[1]
    if follow or case == "same-rotor":
        primary_rotor = rotor2 if case == "same-rotor" else rotor1
        command += ["--rotor", f"rotctld@127.0.0.1:{primary_rotor.server_address[1]}"]

    def run(probe):
        result = subprocess.run(command + ["--show", probe], env=env, capture_output=True, text=True, timeout=28)
        output = result.stdout + result.stderr
        assert result.returncode == 0, output
        return output

    if case == "config":
        assert "PROBE routeconfig radio=2 rotor=2 offset=30" in run("routeconfigprobe")
        assert "PROBE routeconfig persisted radio=2 rotor=2 offset=30" in run("routeconfigviewprobe")
        assert not has_write(first.commands + second.commands)
    else:
        output = run(f"multirouteprobe:{second_port}:{rotor2.server_address[1]}:{destination}:{scenario}")
        assert "PROBE multiroute ready=true focus=1->1" in output, output
        if not follow:
            assert "call=9H1SR" in output, output
        if blocked:
            assert not has_write(selected.commands + other.commands), (selected.commands, other.commands)
            if case not in ("same-endpoint", "disconnect"):
                assert "t" in selected.commands, selected.commands
        else:
            commands = selected.commands
            writes = [c for c in commands if c.startswith(("F ", "M ", "T "))]
            assert "F 144174000" in writes and any(c.startswith("M PKTUSB ") for c in writes), commands
            assert not any(c.startswith("T ") for c in writes), commands
            if case != "follow-default":  # Existing default-radio tuning has no per-radio rule.
                assert "t" in commands[:commands.index(writes[0])], commands
            assert not has_write(other.commands), other.commands
        moves1 = [c for c in rotor1.commands if c.startswith("P ")]
        moves2 = [c for c in rotor2.commands if c.startswith("P ")]
        if case == "follow-legacy":
            assert len(moves1) == 1, moves1
        else:
            assert not moves1, moves1
        if case in ("client-tx", "same-rotor", "follow-manual", "follow-legacy", "late-ptt", "tx1", "tx2", "bad-ptt"):
            assert not moves2, moves2
        elif scenario in ("auto", "follow-auto", "follow-default"):
            assert len(moves2) == 1, moves2
        else:
            assert any(c.startswith("P 123") for c in moves2), moves2
    print(f"PASS: {case or 'radio2'}")
