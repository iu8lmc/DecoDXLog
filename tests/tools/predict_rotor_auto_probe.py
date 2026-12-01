#!/usr/bin/env python3
"""Opt-in satellite tracking against isolated local peers."""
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
        cmd = data.decode('ascii').strip()
        if cmd == 'GET_MODE':
            self.server.modes += 1
            reply = 'NONE\n' if self.server.scenario == 'failure' and self.server.modes > 2 else 'MULTI\n'
        elif cmd == 'GET_SAT OSCAR-7':
            self.server.snapshots += 1
            elevation = -10 if self.server.scenario == 'below' and self.server.snapshots > 1 else 10
            azimuth = 205.75 if self.server.scenario == 'normal' and self.server.snapshots >= 3 else 203.75
            reply = f'OSCAR-7\n151.79\n-70.04\n{azimuth}\n{elevation}\n1800000000\n5988\n11881\n773\n7.47\n6292\nD\n279\n-32\n360\n'
        elif cmd == 'GET_DOPPLER OSCAR-7':
            reply = '961.742249\n'
        elif cmd == 'GET_TLE OSCAR-7':
            self.server.tles += 1
            now = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(days=2 if self.server.scenario == 'tle' and self.server.tles > 2 else 1)
            epoch = f'{now.year % 100:02}{now.timetuple().tm_yday:03}.00000000'
            one = checksum(f'1 07530U 74089B   {epoch} -.00000043  00000-0  11708-4 0  9999')
            two = checksum('2 07530 101.6842  94.8539 0012518  56.0919 329.7963 12.53632314989425')
            reply = f'OSCAR-7\n{one}\n{two}\n'
        else:
            reply = 'Huh?\n'
        sock.sendto(reply.encode('ascii'), self.client_address)


class Rotor(socketserver.StreamRequestHandler):
    def handle(self):
        for line in self.rfile:
            cmd = line.decode('ascii').strip()
            self.server.commands.append(cmd)
            if cmd == '+p' and self.server.extended:
                self.wfile.write(b'get_pos:\nAzimuth: 90.00\n'); self.wfile.flush(); time.sleep(0.7)
                self.wfile.write(b'Elevation: 5.00\nRPRT 0\n'); self.wfile.flush(); continue
            if cmd.startswith('P ') and self.server.reject:
                self.wfile.write(b'RPRT -8\n'); self.wfile.flush(); continue
            self.wfile.write(b'90\n5\n' if cmd == 'p' else b'RPRT 0\n')
            self.wfile.flush()


class TCP(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


if __name__ == '__main__':
    for scenario in ('normal', 'stationary', 'failure', 'below', 'tle', 'manual', 'follow', 'rejected'):
        if os.environ.get('DECODXLOG_TEST_SCENARIO') and scenario not in os.environ['DECODXLOG_TEST_SCENARIO'].split(','):
            continue
        with tempfile.TemporaryDirectory(prefix='decolog-predict-auto-') as tmp, TCP(('127.0.0.1', 0), Rotor) as rotor, \
                socketserver.ThreadingUDPServer(('127.0.0.1', 0), Tracker) as tracker:
            rotor.commands=[]; rotor.extended=os.environ.get('DECODXLOG_TEST_EXTENDED_ROTOR') == '1' or scenario == 'rejected'; rotor.reject=scenario == 'rejected'; tracker.modes=0; tracker.snapshots=0; tracker.tles=0; tracker.scenario=scenario
            threading.Thread(target=rotor.serve_forever, daemon=True).start()
            threading.Thread(target=tracker.serve_forever, daemon=True).start()
            root=pathlib.Path(tmp); env=os.environ.copy()
            env.update(QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software', DECODXLOG_TEST_SILENT='1',
                       DECODXLOG_DATA_ROOT=str(root/'data'), DECODXLOG_GRAB_MS='12500')
            probe='predictrotorautomanualprobe' if scenario == 'manual' else 'predictrotorautofollowprobe' if scenario == 'follow' else 'predictrotorautoprobe'
            args=[sys.argv[1], '--software-renderer', '--settings', str(root/'settings'), '--db', str(root/'test.sqlite'),
                  '--port', '0', '--rotor', f'rotctld@127.0.0.1:{rotor.server_address[1]}', '--show',
                  f'{probe}:127.0.0.1:{tracker.server_address[1]}:OSCAR-7', '--grab', str(root/'screen.png')]
            result=subprocess.run(args,env=env,capture_output=True,text=True,timeout=25)
            output=result.stdout+result.stderr
            moves=[cmd for cmd in rotor.commands if cmd.startswith('P ')]
            stops=[cmd for cmd in rotor.commands if cmd == 'S']
            expected=2 if scenario in ('normal','manual') else 1
            expected_moves=['P 203.8 10.0', 'P 205.8 10.0'] if scenario == 'normal' else ['P 203.8 10.0','P 300.0 20.0'] if scenario == 'manual' else ['P 203.8 10.0']
            if result.returncode or 'PROBE satellite auto started=true' not in output or len(moves)!=expected or moves!=expected_moves:
                raise SystemExit(f'FAIL scenario={scenario} moves={moves}\n{output}')
            if 'PROBE satellite external warning=true' not in output:
                raise SystemExit(f'FAIL missing external-server warning: {output}')
            if f'PROBE satellite auto beforeStop={str(scenario in ("normal", "stationary")).lower()}' not in output:
                raise SystemExit(f'FAIL tracking state scenario={scenario}: {output}')
            if stops != ([] if scenario in ('manual','follow') else ['S']):
                raise SystemExit(f'FAIL stop scenario={scenario} commands={rotor.commands}\n{output}')
            if scenario == 'follow' and not any(text in output for text in ('No stop command was sent', 'Nessun comando di stop inviato')):
                raise SystemExit(f'FAIL missing no-stop notice: {output}')
            if scenario == 'normal' and not any(text in output for text in ('Stop requested. Verify', 'Stop richiesto. Verifica')):
                raise SystemExit(f'FAIL missing stop-requested notice: {output}')
            if scenario == 'rejected' and not any(text in output for text in ('rotor reported an error', 'rotore ha segnalato un errore')):
                raise SystemExit(f'FAIL missing rejection explanation: {output}')
            print(f'PASS scenario={scenario} moves={moves} stops={stops}', flush=True)
            rotor.shutdown(); tracker.shutdown()
