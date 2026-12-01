#!/usr/bin/env python3
"""Exercise PREDICT tracking against a local simulated DecoRotor gateway."""
import json
import os
import pathlib
import socketserver
import subprocess
import sys
import tempfile
import threading

try:
    from websockets.sync.server import serve
except ImportError:
    raise SystemExit("SKIP: optional Python websockets.sync package is unavailable")

from predict_rotor_auto_probe import Tracker


for rejected in (False, True):
    commands = []

    def handle(connection):
        try:
            for text in connection:
                command = json.loads(text)
                commands.append(command)
                name = command.get('cmd')
                if name == 'state':
                    connection.send(json.dumps({'type': 'state', 'connected': True, 'has_az': True,
                                                'has_el': True, 'az': 90, 'el': 5}))
                elif name == 'goto' and rejected:
                    connection.send(json.dumps({'type': 'error', 'message': ''}))
                else:
                    connection.send(json.dumps({'type': 'ack', 'cmd': name}))
        except Exception:
            pass  # The application closes the isolated connection on shutdown.

    with tempfile.TemporaryDirectory(prefix='decolog-predict-gateway-') as tmp, \
            socketserver.ThreadingUDPServer(('127.0.0.1', 0), Tracker) as tracker, \
            serve(handle, '127.0.0.1', 0) as gateway:
        tracker.modes = tracker.snapshots = tracker.tles = 0
        tracker.scenario = 'normal'
        threading.Thread(target=tracker.serve_forever, daemon=True).start()
        threading.Thread(target=gateway.serve_forever, daemon=True).start()
        root = pathlib.Path(tmp)
        env = os.environ.copy()
        env.update(QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software', DECODXLOG_TEST_SILENT='1',
                   DECODXLOG_DATA_ROOT=str(root/'data'), DECODXLOG_GRAB_MS='12500')
        args = [sys.argv[1], '--software-renderer', '--settings', str(root/'settings'), '--db', str(root/'test.sqlite'),
                '--port', '0', '--rotor', f'decorotor@127.0.0.1:{gateway.socket.getsockname()[1]}', '--show',
                f'predictrotorautoprobe:127.0.0.1:{tracker.server_address[1]}:OSCAR-7', '--grab', str(root/'screen.png')]
        result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=25)
        output = result.stdout + result.stderr
        moves = [c for c in commands if c.get('cmd') == 'goto']
        stops = [c for c in commands if c.get('cmd') == 'stop']
        expected = 1 if rejected else 2
        if result.returncode or 'PROBE satellite auto started=true' not in output or len(moves) != expected or len(stops) != 1:
            raise SystemExit(f'FAIL rejected={rejected} commands={commands}\n{output}')
        if f'PROBE satellite auto beforeStop={str(not rejected).lower()}' not in output:
            raise SystemExit(f'FAIL tracking state rejected={rejected}\n{output}')
        if rejected and not any(s in output for s in ('rotor reported an error', 'rotore ha segnalato un errore')):
            raise SystemExit(f'FAIL rejection explanation\n{output}')
        print(f'PASS rejected={rejected} moves={len(moves)} stops={len(stops)}', flush=True)
        gateway.shutdown()
        tracker.shutdown()
