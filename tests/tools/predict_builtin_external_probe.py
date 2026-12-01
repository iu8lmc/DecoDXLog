#!/usr/bin/env python3
"""Exercise satellite tracking with the simulated built-in gateway and an external WebSocket."""
import base64
import json
import os
import pathlib
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request

from predict_rotor_auto_probe import Tracker


def ports():
    sockets=[]
    for _ in range(3):
        sock=socket.socket(); sock.bind(('127.0.0.1',0)); sockets.append(sock)
    result=[sock.getsockname()[1] for sock in sockets]
    for sock in sockets: sock.close()
    return result


def external_websocket(port, limits=False):
    sock=socket.create_connection(('127.0.0.1',port),timeout=3)
    key=base64.b64encode(os.urandom(16)).decode('ascii')
    sock.sendall((f'GET / HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\n'
                  f'Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n').encode('ascii'))
    response=b''
    while b'\r\n\r\n' not in response: response+=sock.recv(4096)
    if b' 101 ' not in response.split(b'\r\n',1)[0]: raise RuntimeError('WebSocket handshake failed')
    payload=json.dumps({'cmd':'config_set','values':{'limits':{'az_min':0,'az_max':180,'el_min':0,'el_max':90}}} if limits else {'cmd':'goto','az':300,'el':20}).encode('utf-8'); mask=os.urandom(4)
    assert len(payload)<126
    sock.sendall(bytes([0x81,0x80|len(payload)])+mask+bytes(byte ^ mask[i%4] for i,byte in enumerate(payload)))
    return sock


for external in ('none','websocket','rotctld','http','limits','local_limits'):
    if os.environ.get('DECODXLOG_TEST_CASE') and external not in os.environ['DECODXLOG_TEST_CASE'].split(','):
        continue
    with tempfile.TemporaryDirectory(prefix='decolog-builtin-sat-') as tmp, socketserver.ThreadingUDPServer(('127.0.0.1',0),Tracker) as tracker:
        tracker.modes=0; tracker.snapshots=0; tracker.tles=0; tracker.scenario='normal'
        threading.Thread(target=tracker.serve_forever,daemon=True).start()
        ws,http,rotctld=ports(); root=pathlib.Path(tmp); settings=root/'settings'/'Decodium'/'DecoDXLog.ini'
        settings.parent.mkdir(parents=True)
        settings.write_text(f'[rotor]\nhttpPort={http}\n[rotorGateway]\nmodel=d_azel\nbind=127.0.0.1\nrotctldPort={rotctld}\n')
        env=os.environ.copy(); env.update(QT_QPA_PLATFORM='offscreen',QT_QUICK_BACKEND='software',DECODXLOG_TEST_SILENT='1',
                                          DECODXLOG_DATA_ROOT=str(root/'data'),DECODXLOG_GRAB_MS='12500')
        probe={'limits':'predictrotorautolimitprobe','local_limits':'predictrotorautolocallimitprobe'}.get(external,'predictrotorautoprobe')
        args=[sys.argv[1],'--software-renderer','--settings',str(root/'settings'),'--db',str(root/'test.sqlite'),
              '--port','0','--rotor',f'builtin@sim:{ws}','--show',
              f'{probe}:127.0.0.1:{tracker.server_address[1]}:OSCAR-7','--grab',str(root/'screen.png')]
        proc=subprocess.Popen(args,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
        control=None
        try:
            time.sleep(4.5)
            if external in ('websocket','limits'): control=external_websocket(ws,external=='limits')
            elif external == 'rotctld':
                control=socket.create_connection(('127.0.0.1',rotctld),timeout=3)
                control.sendall(b'P 300 20\n')
                if b'RPRT 0' not in control.recv(128): raise RuntimeError('rotctld command rejected')
            elif external == 'http':
                request=urllib.request.Request(f'http://127.0.0.1:{http}/api/goto',data=b'{"az":300,"el":20}',headers={'Content-Type':'application/json'},method='POST')
                with urllib.request.urlopen(request,timeout=3) as reply:
                    if not json.load(reply).get('ok'): raise RuntimeError('HTTP command rejected')
            time.sleep(2.5)
            with urllib.request.urlopen(f'http://127.0.0.1:{http}/api/state',timeout=3) as reply:
                state=json.load(reply)
            output=proc.communicate(timeout=20)[0]
            expected='true' if external == 'none' else 'false'
            if proc.returncode or 'PROBE satellite auto started=true' not in output or 'PROBE satellite external warning=false' not in output or f'PROBE satellite auto beforeStop={expected}' not in output:
                raise RuntimeError(f'tracking state mismatch: {output}')
            if external in ('limits','local_limits') and 'PROBE satellite limit rejected=true max=180 invalid=false' not in output:
                raise RuntimeError(f'Updated limit was not enforced: {output}')
            target=state.get('az_target')
            expected_targets=(203.75,205.75) if external == 'none' else (300,)
            if (external in ('limits','local_limits') and target is not None) or (external not in ('limits','local_limits') and (target is None or not any(abs(target-want)<0.2 for want in expected_targets))):
                raise RuntimeError(f'unexpected target {target}, expected one of {expected_targets}; state={state}; {output}')
            print(f'PASS external={external} target={target}',flush=True)
        finally:
            if proc.poll() is None: proc.kill(); proc.wait()
            if control: control.close()
            tracker.shutdown()
