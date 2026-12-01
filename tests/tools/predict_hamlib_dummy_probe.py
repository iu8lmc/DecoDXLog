#!/usr/bin/env python3
"""Opt-in desktop satellite tracking against real Hamlib and a dummy rotor."""
import os
import pathlib
import select
import shutil
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import time

from predict_rotor_auto_probe import TCP, Tracker


class Proxy(socketserver.BaseRequestHandler):
    def handle(self):
        with socket.create_connection(('127.0.0.1', self.server.target), timeout=3) as upstream:
            self.request.setblocking(False)
            upstream.setblocking(False)
            pending = b''
            while True:
                ready, _, _ = select.select([self.request, upstream], [], [], 1)
                for source in ready:
                    try:
                        data = source.recv(4096)
                    except (ConnectionError, OSError):
                        return
                    if not data:
                        return
                    if source is self.request:
                        pending += data
                        while b'\n' in pending:
                            line, pending = pending.split(b'\n', 1)
                            self.server.commands.append(line.decode('ascii').strip())
                    (upstream if source is self.request else self.request).sendall(data)


def main(app):
    binary = shutil.which('rotctld')
    if not binary:
        raise SystemExit('rotctld not found')
    for scenario in ('normal', 'stationary', 'below', 'failure', 'tle', 'manual'):
        with tempfile.TemporaryDirectory(prefix='decolog-hamlib-dummy-') as tmp:
            with socket.socket() as reserve:
                reserve.bind(('127.0.0.1', 0))
                port = reserve.getsockname()[1]
            rotor = subprocess.Popen([binary, '-m', '1', '-T', '127.0.0.1', '-t', str(port)],
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                deadline = time.monotonic() + 5
                while True:
                    try:
                        with socket.create_connection(('127.0.0.1', port), timeout=.2):
                            break
                    except OSError:
                        if rotor.poll() is not None or time.monotonic() > deadline:
                            raise RuntimeError('rotctld did not start')
                        time.sleep(.05)
                with TCP(('127.0.0.1', 0), Proxy) as proxy, socketserver.ThreadingUDPServer(('127.0.0.1', 0), Tracker) as tracker:
                    proxy.target = port
                    proxy.commands = []
                    tracker.modes = tracker.snapshots = tracker.tles = 0
                    tracker.scenario = scenario
                    threading.Thread(target=proxy.serve_forever, daemon=True).start()
                    threading.Thread(target=tracker.serve_forever, daemon=True).start()
                    root = pathlib.Path(tmp)
                    env = os.environ.copy()
                    env.update(QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software', DECODXLOG_TEST_SILENT='1',
                               DECODXLOG_DATA_ROOT=str(root/'data'), DECODXLOG_GRAB_MS='12500')
                    probe = 'predictrotorautomanualprobe' if scenario == 'manual' else 'predictrotorautoprobe'
                    args = [app, '--software-renderer', '--settings', str(root/'settings'), '--db', str(root/'test.sqlite'),
                            '--port', '0', '--rotor', f'rotctld@127.0.0.1:{proxy.server_address[1]}', '--show',
                            f'{probe}:127.0.0.1:{tracker.server_address[1]}:OSCAR-7', '--grab', str(root/'screen.png')]
                    result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=25)
                    output = result.stdout + result.stderr
                    moves = [c for c in proxy.commands if c.startswith('P ')]
                    expected = (['P 203.8 10.0', 'P 205.8 10.0'] if scenario == 'normal'
                                else ['P 203.8 10.0', 'P 300.0 20.0'] if scenario == 'manual' else ['P 203.8 10.0'])
                    active = 'true' if scenario in ('normal', 'stationary') else 'false'
                    if (result.returncode or 'PROBE satellite auto started=true' not in output or moves != expected
                            or ('S' in proxy.commands) != (scenario != 'manual')
                            or f'PROBE satellite auto beforeStop={active}' not in output):
                        raise RuntimeError(f'{scenario}: moves={moves} commands={proxy.commands}\n{output}')
                    print(f'PASS {scenario}: moves={moves}, stop={"S" in proxy.commands}', flush=True)
                    proxy.shutdown()
                    tracker.shutdown()
            finally:
                rotor.terminate()
                try:
                    rotor.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    rotor.kill()
                    rotor.wait(timeout=3)


if __name__ == '__main__':
    main(sys.argv[1])
