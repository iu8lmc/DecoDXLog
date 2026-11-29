#!/usr/bin/env python3
"""Exercise keyed API writes while a serial-enabled contest is active."""
import datetime
import json
import os
import pathlib
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

app = sys.argv[1]
serial_enabled = '--without-serial' not in sys.argv[2:]
shared_serial = '--shared-serial' in sys.argv[2:]
token = '0123456789abcdef0123456789abcdef'
with tempfile.TemporaryDirectory(prefix='decolog-active-api-') as tmp:
    root = pathlib.Path(tmp)
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        port = sock.getsockname()[1]
    settings = root / 'settings' / 'Decodium'
    settings.mkdir(parents=True)
    (settings / 'DecoDXLog.ini').write_text(f'[api]\nport={port}\ntoken={token}\n[backup]\nenabled=false\n')
    env = os.environ.copy()
    env.update(QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software', DECODXLOG_DATA_ROOT=str(root/'data'), DECODXLOG_GRAB_MS='30000')
    dbpath = root/'log.sqlite'
    args = [app, '--software-renderer', '--settings', str(root/'settings'), '--db', str(dbpath), '--port', '0',
            '--show', 'apisharedserialprobe' if shared_serial else 'contestserialpanelprobe' if serial_enabled else 'apinoserialprobe', '--grab', str(root/'screen.png')]
    proc = subprocess.Popen(args, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    def request(body, key):
        req = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/qso', data=body, method='POST',
              headers={'X-DecoDXLog-Token':token,'X-App':'fixture','Idempotency-Key':key,'Content-Type':'text/plain'})
        try:
            with urllib.request.urlopen(req, timeout=3) as response: return response.status, json.load(response)
        except urllib.error.HTTPError as error: return error.code, json.load(error)
    try:
        deadline=time.monotonic()+20
        while True:
            if proc.poll() is not None: raise RuntimeError('application stopped before session started')
            try:
                with sqlite3.connect(dbpath, timeout=1) as db:
                    active=db.execute('SELECT count(*) FROM activation_run WHERE ended_at IS NULL').fetchone()[0]
                if active: break
            except sqlite3.Error: pass
            if time.monotonic()>deadline: raise RuntimeError('contest session did not start')
            time.sleep(.1)
        now=datetime.datetime.now(datetime.timezone.utc)
        def contact(call, seconds):
            at=now+datetime.timedelta(seconds=seconds)
            return f'<CALL:{len(call)}>{call}<QSO_DATE:8>{at:%Y%m%d}<TIME_ON:6>{at:%H%M%S}<BAND:3>20m<MODE:2>CW<EOR>'.encode()
        first=contact('K1AAX',0)+contact('K1AAY',1)+contact('K1AAX',2)
        status, response=request(first,'active-batch')
        assert status==201 and len(response['results'])==3, (status,response)
        assert [row['status'] for row in response['results']]==['logged','logged','duplicate'], response
        with sqlite3.connect(dbpath, timeout=2) as db:
            rows=db.execute("SELECT call,json_extract(adif_extra,'$.STX') FROM qso WHERE call IN ('K1AAX','K1AAY') ORDER BY id").fetchall()
        expected = [('K1AAX','1'),('K1AAY','2')] if serial_enabled else [('K1AAX',None),('K1AAY',None)]
        assert rows==expected, rows
        if not serial_enabled:
            with sqlite3.connect(dbpath, timeout=2) as db:
                active_uuid=db.execute('SELECT uuid FROM activation_run WHERE ended_at IS NULL').fetchone()[0]
                saved=db.execute("SELECT json_extract(adif_extra,'$.APP_DECOLOG_ACTIVATION_UUID') FROM qso WHERE call IN ('K1AAX','K1AAY')").fetchall()
            assert len(saved)==2 and all(row==(active_uuid,) for row in saved), saved
        assert request(first,'active-batch')==(status,response)
        with sqlite3.connect(dbpath, timeout=2) as db:
            db.execute("CREATE TRIGGER active_api_fault BEFORE UPDATE ON api_idempotency BEGIN SELECT RAISE(FAIL,'injected fault'); END")
        status, response=request(contact('K1AAZ',2),'active-fault')
        assert status==503 and response.get('retrySafe') is (not shared_serial), (status,response)
        if shared_serial:
            with sqlite3.connect(dbpath, timeout=2) as db:
                assert db.execute("SELECT json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1AAZ'").fetchone()==('3',)
                assert db.execute("SELECT status FROM api_idempotency WHERE key='active-fault'").fetchone()==(0,)
            assert request(contact('K1AAZ',2),'active-fault')[0]==503
            print('PASS active shared serial: legacy unresolved-fault handling')
            sys.exit(0)
        with sqlite3.connect(dbpath, timeout=2) as db:
            rows=db.execute("SELECT call,json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1AAZ'").fetchall()
            pending=db.execute("SELECT status FROM api_idempotency WHERE key='active-fault'").fetchone()
            serial=db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()
        assert not rows and pending is None, (rows,pending)
        if serial_enabled: assert serial==(3,), serial
        with sqlite3.connect(dbpath, timeout=2) as db:
            db.execute('DROP TRIGGER active_api_fault')
        retry=request(contact('K1AAZ',2),'active-fault')
        assert retry[0]==201 and request(contact('K1AAZ',2),'active-fault')==retry, retry
        with sqlite3.connect(dbpath, timeout=2) as db:
            rows=db.execute("SELECT json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1AAZ'").fetchall()
            serial=db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()
        assert rows==[('3' if serial_enabled else None,)], rows
        if serial_enabled:
            assert serial==(4,), serial
            with sqlite3.connect(dbpath, timeout=2) as db:
                db.execute("CREATE TRIGGER serial_fault BEFORE UPDATE ON app_setting WHEN OLD.key='activation.session' BEGIN SELECT RAISE(FAIL,'injected serial fault'); END")
            status, result=request(contact('K1ABA',3),'serial-fault')
            assert status==503 and result.get('retrySafe') is True, (status,result)
            with sqlite3.connect(dbpath, timeout=2) as db:
                assert db.execute("SELECT count(*) FROM qso WHERE call='K1ABA'").fetchone()[0]==0
                assert db.execute("SELECT count(*) FROM api_idempotency WHERE key='serial-fault'").fetchone()[0]==0
                assert db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()==(4,)
                db.execute('DROP TRIGGER serial_fault')
            assert request(contact('K1ABA',3),'serial-fault')[0]==201
            with sqlite3.connect(dbpath, timeout=2) as db:
                assert db.execute("SELECT json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1ABA'").fetchone()==('4',)
                assert db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()==(5,)
            # A real process restart must recover the committed next serial.
            proc.terminate(); proc.wait(timeout=10)
            restart_args=[app,'--software-renderer','--settings',str(root/'settings'),'--db',str(dbpath),'--port','0',
                          '--grab',str(root/'restart.png')]
            proc=subprocess.Popen(restart_args,env=env,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            deadline=time.monotonic()+20
            while True:
                if proc.poll() is not None: raise RuntimeError('application stopped during restart')
                try:
                    req=urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/capabilities',headers={'X-DecoDXLog-Token':token})
                    with urllib.request.urlopen(req,timeout=1) as response:
                        if response.status==200: break
                except (OSError,urllib.error.URLError): pass
                if time.monotonic()>deadline: raise RuntimeError('API did not restart')
                time.sleep(.1)
            assert request(contact('K1ABB',4),'after-restart')[0]==201
            with sqlite3.connect(dbpath,timeout=2) as db:
                assert db.execute("SELECT json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1ABB'").fetchone()==('5',)
                assert db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()==(6,)
        print('PASS active session: rollback, serial state, retry, replay and restart')
    finally:
        proc.terminate()
        try: proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill(); proc.wait(timeout=5)
