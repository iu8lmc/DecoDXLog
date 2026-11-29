#!/usr/bin/env python3
"""Kill the app after an API QSO insert but before its transaction can commit."""
import datetime
import json
import os
import pathlib
import queue
import socket
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

app=sys.argv[1]
token='0123456789abcdef0123456789abcdef'
with tempfile.TemporaryDirectory(prefix='decolog-api-crash-') as tmp:
    root=pathlib.Path(tmp)
    with socket.socket() as sock:
        sock.bind(('127.0.0.1',0)); port=sock.getsockname()[1]
    settings=root/'settings'/'Decodium'; settings.mkdir(parents=True)
    (settings/'DecoDXLog.ini').write_text(f'[api]\nport={port}\ntoken={token}\n[backup]\nenabled=false\n')
    env=os.environ.copy(); env.update(QT_QPA_PLATFORM='offscreen',QT_QUICK_BACKEND='software',
        DECODXLOG_DATA_ROOT=str(root/'data'),DECODXLOG_GRAB_MS='30000',DECODXLOG_TRACE_STARTUP='1')
    dbpath=root/'log.sqlite'
    base=[app,'--software-renderer','--settings',str(root/'settings'),'--db',str(dbpath),'--port','0']
    lines=queue.Queue()
    def launch(show):
        args=base+(['--show',show] if show else [])+['--grab',str(root/'screen.png')]
        child=subprocess.Popen(args,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,bufsize=1)
        def read():
            for line in child.stdout: lines.put(line)
        threading.Thread(target=read,daemon=True).start()
        deadline=time.monotonic()+20
        while True:
            if child.poll() is not None: raise RuntimeError('application stopped during startup')
            try:
                req=urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/capabilities',headers={'X-DecoDXLog-Token':token})
                with urllib.request.urlopen(req,timeout=1) as response: ready=response.status==200
                with sqlite3.connect(dbpath,timeout=1) as db:
                    active=db.execute('SELECT count(*) FROM activation_run WHERE ended_at IS NULL').fetchone()[0]
                if ready and active: return child
            except (OSError,urllib.error.URLError,sqlite3.Error): pass
            if time.monotonic()>deadline: child.kill(); raise RuntimeError('API or contest session not ready')
            time.sleep(.1)
    def post(body,key):
        req=urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/qso',data=body,method='POST',
            headers={'X-DecoDXLog-Token':token,'X-App':'fixture','Idempotency-Key':key,'Content-Type':'text/plain'})
        try:
            with urllib.request.urlopen(req,timeout=25) as response: return response.status,json.load(response)
        except urllib.error.HTTPError as error: return error.code,json.load(error)
    now=datetime.datetime.now(datetime.timezone.utc)
    def contact(call,offset):
        at=now+datetime.timedelta(seconds=offset)
        return f'<CALL:{len(call)}>{call}<QSO_DATE:8>{at:%Y%m%d}<TIME_ON:6>{at:%H%M%S}<BAND:3>20m<MODE:2>CW<EOR>'.encode()
    child=launch('contestserialpanelprobe')
    try:
        with sqlite3.connect(dbpath,timeout=3) as db:
            db.execute("CREATE TRIGGER crash_barrier BEFORE UPDATE ON app_setting WHEN OLD.key='activation.session' BEGIN SELECT sum(x) FROM (WITH RECURSIVE c(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM c WHERE x<100000000) SELECT x FROM c); END")
        while not lines.empty(): lines.get_nowait()
        body=contact('K1CRS',0); failures=[]
        def send():
            try: post(body,'crash-key')
            except (OSError,urllib.error.URLError) as error: failures.append(type(error).__name__)
        thread=threading.Thread(target=send,daemon=True); thread.start()
        deadline=time.monotonic()+15; found=False
        while time.monotonic()<deadline:
            try: line=lines.get(timeout=.2)
            except queue.Empty:
                if child.poll() is not None: break
                continue
            if 'done: Incoming QSO: SQLite insert' in line: found=True; break
        assert found and child.poll() is None, 'did not reach successful QSO insertion before termination'
        child.kill(); child.wait(timeout=10); thread.join(5)
        assert not thread.is_alive(), 'interrupted HTTP client did not finish'
        with sqlite3.connect(dbpath,timeout=5) as db:
            assert db.execute("SELECT count(*) FROM qso WHERE call='K1CRS'").fetchone()==(0,)
            assert db.execute("SELECT count(*) FROM api_idempotency WHERE key='crash-key'").fetchone()==(0,)
            assert db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()==(1,)
            db.execute('DROP TRIGGER crash_barrier')
        child=launch(False)
        first=post(body,'crash-key'); assert first[0]==201,first
        assert post(body,'crash-key')==first
        second=post(contact('K1CRT',1),'next-key'); assert second[0]==201,second
        with sqlite3.connect(dbpath,timeout=5) as db:
            rows=db.execute("SELECT call,json_extract(adif_extra,'$.STX') FROM qso WHERE call IN ('K1CRS','K1CRT') ORDER BY id").fetchall()
            assert rows==[('K1CRS','1'),('K1CRT','2')],rows
            assert db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()==(3,)
        # Discard the response after the server commits, then kill and restart.
        # The client must replay the recorded response, not allocate another serial.
        lost_body=contact('K1CRU',2)
        with sqlite3.connect(dbpath,timeout=3) as db:
            db.execute("CREATE TRIGGER dispatch_barrier BEFORE DELETE ON api_postcommit_pending BEGIN SELECT sum(x) FROM (WITH RECURSIVE c(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM c WHERE x<100000000) SELECT x FROM c); END")
        with socket.create_connection(('127.0.0.1',port),timeout=3) as client:
            wire=(f"POST /api/v1/qso HTTP/1.1\r\nHost: localhost\r\nX-DecoDXLog-Token: {token}\r\n"
                  f"X-App: fixture\r\nIdempotency-Key: lost-response\r\nContent-Type: text/plain\r\n"
                  f"Content-Length: {len(lost_body)}\r\n\r\n").encode()+lost_body
            client.sendall(wire)
            deadline=time.monotonic()+10; committed=False
            while time.monotonic()<deadline:
                with sqlite3.connect(dbpath,timeout=2) as db:
                    row=db.execute("SELECT status FROM api_idempotency WHERE key='lost-response'").fetchone()
                    pending=db.execute("SELECT count(*) FROM api_postcommit_pending WHERE key='lost-response'").fetchone()
                if row==(201,) and pending==(1,): committed=True; break
                time.sleep(.02)
            assert committed, 'request did not commit while client discarded response'
            # Intentionally close without reading the response.
        child.kill(); child.wait(timeout=10)
        with sqlite3.connect(dbpath,timeout=5) as db:
            db.execute('DROP TRIGGER dispatch_barrier')
            db.execute("UPDATE api_idempotency SET created_at='2020-01-01T00:00:00Z' WHERE key='lost-response'")
        while not lines.empty(): lines.get_nowait()
        child=launch('apidispatchprobe')
        deadline=time.monotonic()+10; ui_found=False
        while time.monotonic()<deadline:
            try: line=lines.get(timeout=.2)
            except queue.Empty: continue
            if 'PROBE API dispatch rows=1 row=true contacts=1 canMark=true call=K1CRU state=current' in line: ui_found=True; break
        assert ui_found, 'pending dispatch was not displayed in setup'
        inspect=urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/idempotency',
            headers={'X-DecoDXLog-Token':token,'Idempotency-Key':'lost-response'})
        with urllib.request.urlopen(inspect,timeout=3) as response: detail=json.load(response)
        assert detail['state']=='completed' and detail['postCommitDispatchPending'] is True and detail['postCommitQsoCount']==1,detail
        replay=post(lost_body,'lost-response')
        assert replay[0]==201 and replay[1]['results'][0]['status']=='logged',replay
        with sqlite3.connect(dbpath,timeout=5) as db:
            assert db.execute("SELECT count(*),min(json_extract(adif_extra,'$.STX')) FROM qso WHERE call='K1CRU'").fetchone()==(1,'3')
            assert db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()==(4,)
            assert db.execute("SELECT count(*) FROM api_postcommit_pending WHERE key='lost-response'").fetchone()==(1,)
        fourth=post(contact('K1CRV',3),'fourth-key'); assert fourth[0]==201,fourth
        with sqlite3.connect(dbpath,timeout=5) as db:
            assert db.execute("SELECT json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1CRV'").fetchone()==('4',)
        print('PASS precommit kill and discarded response: restart, retry and serials 1/2/3/4')
    finally:
        if child.poll() is None:
            child.terminate()
            try: child.wait(timeout=10)
            except subprocess.TimeoutExpired: child.kill(); child.wait(timeout=5)
