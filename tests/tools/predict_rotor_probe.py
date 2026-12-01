#!/usr/bin/env python3
"""Exercise explicit satellite pointing against local simulated peers."""
import datetime
import os
import pathlib
import socketserver
import subprocess
import sys
import tempfile
import threading
import time


def checksum(line):
    assert len(line) == 69
    return line[:68] + str(sum(int(c) if c.isdigit() else 1 if c == '-' else 0 for c in line[:68]) % 10)


class Tracker(socketserver.BaseRequestHandler):
    def handle(self):
        data, sock = self.request
        command = data.decode('ascii').strip()
        if command == 'GET_MODE':
            reply = 'MULTI\n'
        elif command == 'GET_SAT OSCAR-7':
            reply = f'OSCAR-7\n151.79\n-70.04\n203.75\n{self.server.elevation}\n1800000000\n5988\n11881\n773\n7.47\n6292\nD\n279\n-32\n360\n'
        elif command == 'GET_DOPPLER OSCAR-7':
            reply = '961.742249\n'
        elif command == 'GET_TLE OSCAR-7':
            now = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(days=1)
            epoch = f'{now.year % 100:02}{now.timetuple().tm_yday:03}.00000000' if self.server.fresh else '18126.90857181'
            first = checksum(f'1 07530U 74089B   {epoch} -.00000043  00000-0  11708-4 0  9999')
            second = checksum('2 07530 101.6842  94.8539 0012518  56.0919 329.7963 12.53632314989425')
            reply = f'OSCAR-7\n{first}\n{second}\n'
        else:
            reply = 'Huh?\n'
        sock.sendto(reply.encode('ascii'), self.client_address)


class Rotor(socketserver.StreamRequestHandler):
    def handle(self):
        for line in self.rfile:
            command = line.decode('ascii').strip()
            self.server.commands.append(command)
            if command == '+p' and self.server.has_elevation == 'extended_split':
                self.wfile.write(b'get_pos:\nAzimuth: 90.00\n'); self.wfile.flush(); time.sleep(0.7)
                self.wfile.write(b'Elevation: 5.00\nRPRT 0\n'); self.wfile.flush(); continue
            if command == 'p' and self.server.has_elevation == 'silent' and self.server.commands.count('p') > 1:
                continue
            if command == 'p' and self.server.has_elevation == 'coalesced':
                self.wfile.write(b'RPRT 0\n90\n5\n'); self.wfile.flush(); continue
            if command == 'p' and self.server.has_elevation == 'split':
                self.wfile.write(b'90\n'); self.wfile.flush(); time.sleep(0.10); self.wfile.write(b'5\n'); self.wfile.flush(); continue
            self.wfile.write((b'90\ninvalid\n' if self.server.has_elevation == 'invalid' else b'90\n5\n' if self.server.has_elevation else b'90\n') if command == 'p' else b'RPRT 0\n')
            self.wfile.flush()


class ThreadedTCP(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


for action, elevation, fresh, follow, has_elevation, expected in (
        (False, 10, True, False, True, False), (True, 10, True, False, True, True),
        (True, -10, True, False, True, False), (True, 10, False, False, True, False),
        (True, 10, True, True, True, False), (True, 10, True, False, False, False),
        (True, 10, True, False, 'invalid', False), (True, 10, True, False, 'split', True),
        (True, 10, True, False, 'silent', False), (True, 10, True, False, 'steady_slow', True),
        (True, 10, True, False, 'coalesced', True), (True, 10, True, False, 'extended_split', True)):
    if os.environ.get('DECODXLOG_TEST_EXTENDED_ONLY') == '1' and has_elevation not in ('split','extended_split'):
        continue
    if os.environ.get('DECODXLOG_TEST_SPLIT_ONLY') == '1' and has_elevation != 'split':
        continue
    if os.environ.get('DECODXLOG_TEST_TIMEOUT_ONLY') == '1' and has_elevation not in ('silent', 'steady_slow'):
        continue
    if os.environ.get('DECODXLOG_TEST_COALESCED_ONLY') == '1' and has_elevation != 'coalesced':
        continue
    with tempfile.TemporaryDirectory(prefix='decolog-predict-rotor-') as tmp, \
            ThreadedTCP(('127.0.0.1', 0), Rotor) as rotor, \
            socketserver.ThreadingUDPServer(('127.0.0.1', 0), Tracker) as tracker:
        rotor.commands = []
        rotor.has_elevation = has_elevation
        tracker.elevation, tracker.fresh = elevation, fresh
        threading.Thread(target=rotor.serve_forever, daemon=True).start()
        threading.Thread(target=tracker.serve_forever, daemon=True).start()
        root = pathlib.Path(tmp)
        env = os.environ.copy()
        env.update(QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software', DECODXLOG_TEST_SILENT='1',
                   DECODXLOG_DATA_ROOT=str(root/'data'), DECODXLOG_GRAB_MS='8000' if has_elevation in ('silent', 'steady_slow') else '5000')
        probe = 'predictrotorslowprobe' if has_elevation in ('silent', 'steady_slow') else 'predictrotorfollowprobe' if follow else 'predictrotorprobe' if action else 'predictprobe'
        args = [sys.argv[1], '--software-renderer', '--settings', str(root/'settings'), '--db', str(root/'test.sqlite'),
                '--port', '0', '--rotor', f'rotctld@127.0.0.1:{rotor.server_address[1]}', '--show',
                f'{probe}:127.0.0.1:{tracker.server_address[1]}:OSCAR-7', '--grab', str(root/'screen.png')]
        result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=25)
        output = result.stdout + result.stderr
        commands = [c for c in rotor.commands if c.startswith('P ')]
        if result.returncode or bool(commands) != expected or (action and f'PROBE satellite rotor sent={str(expected).lower()}' not in output):
            raise SystemExit(f'FAIL action={action} elevation={elevation} fresh={fresh}: commands={commands}\n{output}')
        if expected and commands != ['P 203.8 10.0']:
            raise SystemExit(f'Wrong pointing: {commands}')
        if follow and not any(text in output for text in ('Turn off Follow DX on rotor 1', 'Disattiva Segui DX sul rotore 1')):
            raise SystemExit(f'Follow DX guard not reported: {output}')
        if (not has_elevation or has_elevation in ('invalid', 'silent')) and not any(text in output for text in ('Rotor 1 must be connected and support azimuth and elevation', 'Il rotore 1 deve essere collegato e supportare azimut ed elevazione')):
            raise SystemExit(f'Elevation guard not reported: {output}')
        print(f'PASS action={action} elevation={elevation} fresh={fresh} follow={follow} rotor_elevation={has_elevation} commands={commands}')
        rotor.shutdown()
        tracker.shutdown()
