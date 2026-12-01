#!/usr/bin/env python3
"""Compare a completed pass schedule with a later tracker snapshot."""
import datetime
import os
import pathlib
import json
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request


def checksum(line):
    return line[:68] + str(sum(int(c) if c.isdigit() else c == '-' for c in line[:68]) % 10)


class Tracker(socketserver.BaseRequestHandler):
    def handle(self):
        data, sock = self.request
        cmd = data.decode('ascii').strip()
        if cmd.startswith('GET_TLE '):
            self.server.tles += 1
            if self.server.reverse and self.server.tles == 3:
                self.server.continue_schedule.wait(8)
            first = '1 07530U 74089B   18126.90857181 -.00000043  00000-0  11708-4 0  9999'
            if self.server.change and self.server.tles > self.server.threshold:
                first = first[:25] + ('2' if first[25] != '2' else '3') + first[26:]
            second = '2 07530 101.6842  94.8539 0012518  56.0919 329.7963 12.53632314989425'
            reply = f'OSCAR-7\n{checksum(first)}\n{checksum(second)}\n'.encode()
        elif cmd.startswith('PREDICT '):
            start = int(cmd.rsplit(' ', 1)[1]); base = 1800000000 if start <= 1800000000 else 1800000600
            reply = (f'{base} Fri 15Jan27 08:00:00 0 183\n{base+60} Fri 15Jan27 08:01:00 30 174\n'
                     f'{base+120} Fri 15Jan27 08:02:00 0 160\n\x1a\n').encode()
        elif cmd == 'GET_MODE': reply = b'MULTI\n'
        elif cmd.startswith('GET_SAT '): reply = b'OSCAR-7\n151.79\n-70.04\n203.75\n10.00\n1800000000\n5988\n11881\n773\n7.47\n6292\nD\n279\n-32\n360\n'
        elif cmd.startswith('GET_DOPPLER '): reply = b'961.742249\n'
        else: reply = b'Huh?\n'
        sock.sendto(reply, self.client_address)


for reverse, change in ((False, False), (False, True), (True, False), (True, True)):
    with tempfile.TemporaryDirectory(prefix='decolog-predict-comparison-') as tmp:
        root = pathlib.Path(tmp)
        with socketserver.ThreadingUDPServer(('127.0.0.1', 0), Tracker) as server:
            server.tles = 0; server.change = change; server.threshold = 2 if reverse else 4
            server.reverse = reverse; server.continue_schedule = threading.Event()
            threading.Thread(target=server.serve_forever, daemon=True).start()
            with socket.socket() as probe:
                probe.bind(('127.0.0.1',0)); api_port=probe.getsockname()[1]
            token='fedcba9876543210fedcba9876543210'
            settings=root/'settings'/'Decodium'; settings.mkdir(parents=True)
            (settings/'DecoDXLog.ini').write_text(f'[api]\nport={api_port}\nreadOnlyToken={token}\ntoken=0123456789abcdef0123456789abcdef\n[backup]\nenabled=false\n')
            env = os.environ.copy()
            env.update(QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software', DECODXLOG_TEST_SILENT='1',
                       DECODXLOG_DATA_ROOT=str(root/'data'), DECODXLOG_GRAB_MS='4500')
            command = [sys.argv[1], '--software-renderer', '--settings', str(root/'settings'), '--db', str(root/'test.sqlite'),
                       '--port', '0', '--show', f'{"predictsnapshotcheck" if reverse else "predictschedulecheck"}:127.0.0.1:{server.server_address[1]}:OSCAR-7',
                       '--grab', str(root/'screen.png')]
            app = subprocess.Popen(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            before = after = None
            def status():
                request=urllib.request.Request(f'http://127.0.0.1:{api_port}/api/v1/tracker',headers={'X-DecoDXLog-Token':token})
                with urllib.request.urlopen(request,timeout=1) as response: return json.load(response)
            try:
                if reverse:
                    deadline=time.monotonic()+4
                    while time.monotonic()<deadline:
                        try:
                            before=status()
                            if before.get('available'): break
                        except (OSError,ValueError): pass
                        time.sleep(0.05)
                    assert before and before.get('available'), before
                    server.continue_schedule.set()
                    deadline=time.monotonic()+3
                    while time.monotonic()<deadline:
                        after=status()
                        if server.tles>=6 and after.get('available') is (not change): break
                        time.sleep(0.05)
                    assert after and after.get('available') is (not change), after
                output,_=app.communicate(timeout=20)
            finally:
                server.continue_schedule.set()
                if app.poll() is None: app.terminate(); app.communicate(timeout=5)
            expected = (f'PROBE snapshot schedule success=true valid={str(not change).lower()} visible=true available={str(not change).lower()}' if reverse else
                        f'PROBE schedule snapshot success=true visible={str(not change).lower()} pass={str(not change).lower()}')
            if app.returncode or expected not in output or 'TypeError' in output:
                raise SystemExit(f'FAIL changed={change}: {output}')
            server.shutdown()
            print(f'PASS reverse={reverse} changed={change}')
