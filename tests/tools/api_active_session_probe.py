#!/usr/bin/env python3
"""Exercise keyed API writes while a serial-enabled contest is active."""
import datetime
from contextlib import closing
import json
import os
import pathlib
import socket
import struct
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

app = sys.argv[1]
serial_enabled = '--without-serial' not in sys.argv[2:]
shared_serial = '--shared-serial' in sys.argv[2:]
exhausted = '--exhausted' in sys.argv[2:]
supplied = '--supplied' in sys.argv[2:]
unkeyed = '--unkeyed' in sys.argv[2:]
udp_supplied = '--udp-supplied' in sys.argv[2:]
supplied_fault = '--supplied-fault' in sys.argv[2:]
postcommit_fault = '--postcommit-fault' in sys.argv[2:]
supplied_batch = '--supplied-batch' in sys.argv[2:]
mixed_fault = '--mixed-fault' in sys.argv[2:]
mixed_crash = '--mixed-crash' in sys.argv[2:]
durable_mixed = '--durable-mixed' in sys.argv[2:]
shared_peer = '--shared-peer' in sys.argv[2:]
token = '0123456789abcdef0123456789abcdef'
with tempfile.TemporaryDirectory(prefix='decolog-active-api-') as tmp:
    root = pathlib.Path(tmp)
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        port = sock.getsockname()[1]
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as sock:
        sock.bind(('127.0.0.1',0))
        udp_port=sock.getsockname()[1]
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as sock:
        sock.bind(('127.0.0.1',0)); net_port=sock.getsockname()[1]
    settings = root / 'settings' / 'Decodium'
    settings.mkdir(parents=True)
    (settings / 'DecoDXLog.ini').write_text(f'[api]\nport={port}\ntoken={token}\n[backup]\nenabled=false\n[net]\nenabled=false\nid=a-authority\ngroup=FIELD\nport={net_port}\n')
    env = os.environ.copy()
    env.update(QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software', DECODXLOG_DATA_ROOT=str(root/'data'), DECODXLOG_GRAB_MS='30000')
    if shared_peer: env['DECODXLOG_TEST_LOOPBACK']='1'
    dbpath = root/'log.sqlite'
    args = [app, '--software-renderer', '--settings', str(root/'settings'), '--db', str(dbpath), '--port', str(udp_port) if udp_supplied else '0',
            '--show', 'apishareddurableprobe' if durable_mixed else 'apisharedserialnetprobe' if shared_peer else 'apisharedserialmaxprobe' if exhausted else 'apisharedserialprobe' if shared_serial else 'contestserialpanelprobe' if serial_enabled else 'apinoserialprobe', '--grab', str(root/'screen.png')]
    proc = subprocess.Popen(args, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    def request(body, key):
        headers={'X-DecoDXLog-Token':token,'X-App':'fixture','Content-Type':'application/json' if durable_mixed else 'text/plain'}
        if key is not None: headers['Idempotency-Key']=key
        req = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/qso', data=body, method='POST',
              headers=headers)
        try:
            with urllib.request.urlopen(req, timeout=3) as response: return response.status, json.load(response)
        except urllib.error.HTTPError as error: return error.code, json.load(error)
    try:
        deadline=time.monotonic()+20
        while True:
            if proc.poll() is not None: raise RuntimeError('application stopped before session started')
            try:
                with closing(sqlite3.connect(dbpath, timeout=1)) as db, db:
                    active=db.execute('SELECT count(*) FROM activation_run WHERE ended_at IS NULL').fetchone()[0]
                if active: break
            except sqlite3.Error: pass
            if time.monotonic()>deadline: raise RuntimeError('contest session did not start')
            time.sleep(.1)
        now=datetime.datetime.now(datetime.timezone.utc)
        req=urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/status',headers={'X-DecoDXLog-Token':token})
        with urllib.request.urlopen(req,timeout=3) as response: current_status=json.load(response)
        expected_policy='shared_volatile' if shared_serial else 'local' if serial_enabled else 'disabled'
        assert current_status.get('contestSerialPolicy')==expected_policy, current_status
        def contact(call, seconds):
            at=now+datetime.timedelta(seconds=seconds)
            return f'<CALL:{len(call)}>{call}<QSO_DATE:8>{at:%Y%m%d}<TIME_ON:6>{at:%H%M%S}<BAND:3>20m<MODE:2>CW<EOR>'.encode()
        if durable_mixed:
            req=urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/capabilities',headers={'X-DecoDXLog-Token':token})
            with urllib.request.urlopen(req,timeout=3) as response: caps=json.load(response)
            assert caps.get('experimentalDurableGrantBatchV1') is True,caps
            assert caps.get('experimentalDurableGrantReadV1') is True,caps
            def get_grant():
                req=urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/contest/serial-grant',headers={'X-DecoDXLog-Token':token})
                with urllib.request.urlopen(req,timeout=3) as response: return json.load(response)
            assert get_grant()=={'available':False}
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                db.execute("INSERT INTO contest_serial_request(scope,requester,request_id,authority,minimum,serial,state,created_at,updated_at) VALUES('event','a-authority','req','authority',78,78,'granted','2026-01-01T00:00:00Z','2026-01-01T00:00:00Z')")
                db.execute("INSERT INTO contest_serial_activation(scope,requester,request_id,activation_session) SELECT 'event','a-authority','req',uuid FROM activation_run WHERE ended_at IS NULL")
                db.execute("CREATE TRIGGER durable_api_fault BEFORE UPDATE ON api_idempotency BEGIN SELECT RAISE(FAIL,'injected'); END")
            grant={'scope':'event','requester':'a-authority','requestId':'req','authority':'authority','serial':78}
            assert get_grant()=={'available':True,'grant':grant}
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                db.execute("UPDATE contest_serial_activation SET activation_session='different-session' WHERE request_id='req'")
            assert get_grant()=={'available':False}
            wrong_session=json.dumps({'adif':contact('K1BAD',0).decode(),'serialGrant':grant}).encode()
            assert request(wrong_session,'wrong-session')[0]==409
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                assert db.execute("SELECT count(*) FROM qso WHERE call='K1BAD'").fetchone()==(0,)
                db.execute("UPDATE contest_serial_activation SET activation_session=(SELECT uuid FROM activation_run WHERE ended_at IS NULL) WHERE request_id='req'")
            assert get_grant()=={'available':True,'grant':grant}
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                db.execute('ALTER TABLE contest_serial_request RENAME TO contest_serial_request_hidden')
            try:
                get_grant()
                raise AssertionError('storage failure was reported as no grant')
            except urllib.error.HTTPError as error:
                assert error.code==503,error.code
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                db.execute('ALTER TABLE contest_serial_request_hidden RENAME TO contest_serial_request')
            assert get_grant()=={'available':True,'grant':grant}
            duplicate_adif=(contact('K1DUP',0).replace(b'<EOR>',b'<STX:2>78<EOR>')+contact('K1DUR',1)).decode()
            duplicate_body=json.dumps({'adif':duplicate_adif,'serialGrant':grant}).encode()
            assert request(duplicate_body,'duplicate-serial')[0]==400
            repeated=(contact('K1DUP',0).replace(b'<EOR>',b'<STX:2>77<EOR>')+contact('K1DUQ',1).replace(b'<EOR>',b'<STX:3>077<EOR>')+contact('K1DUR',2)).decode()
            assert request(json.dumps({'adif':repeated,'serialGrant':grant}).encode(),'repeated-supplied')[0]==400
            assert get_grant()=={'available':True,'grant':grant}
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                assert db.execute("SELECT count(*) FROM qso WHERE call IN ('K1DUP','K1DUQ','K1DUR')").fetchone()==(0,)
            adif=(contact('K1MIX',0).replace(b'<EOR>',b'<STX:2>77<EOR>')+contact('K1NIL',1)).decode()
            body=json.dumps({'adif':adif,'serialGrant':grant},separators=(',',':')).encode()
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                db.execute('ALTER TABLE contest_serial_request RENAME TO contest_serial_request_hidden')
            assert request(body,'lookup-fault')[0]==503
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                assert db.execute("SELECT count(*) FROM api_idempotency WHERE key='lookup-fault'").fetchone()==(0,)
                assert db.execute("SELECT count(*) FROM qso WHERE call IN ('K1MIX','K1NIL')").fetchone()==(0,)
                db.execute('ALTER TABLE contest_serial_request_hidden RENAME TO contest_serial_request')
            wrong=json.dumps({'adif':adif,'serialGrant':dict(grant,serial=79)},separators=(',',':')).encode()
            assert request(wrong,'wrong-grant')[0]==409
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                db.execute("UPDATE contest_serial_request SET request_id='replacement',serial=79 WHERE request_id='req'")
                db.execute("UPDATE contest_serial_activation SET request_id='replacement' WHERE request_id='req'")
            assert request(body,'stale-grant')[0]==409
            assert get_grant()=={'available':True,'grant':dict(grant,requestId='replacement',serial=79)}
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                assert db.execute("SELECT count(*) FROM qso WHERE call IN ('K1MIX','K1NIL')").fetchone()==(0,)
                assert db.execute("SELECT count(*) FROM api_idempotency WHERE key='stale-grant'").fetchone()==(0,)
                db.execute("UPDATE contest_serial_request SET request_id='req',serial=78 WHERE request_id='replacement'")
                db.execute("UPDATE contest_serial_activation SET request_id='req' WHERE request_id='replacement'")
            too_many=json.dumps({'adif':(contact('K1MIX',0)+contact('K1NIL',1)).decode(),'serialGrant':grant}).encode()
            assert request(too_many,'two-missing')[0]==400
            failed=request(body,'durable-mixed'); assert failed[0]==503 and failed[1].get('retrySafe') is True,failed
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                assert db.execute("SELECT count(*) FROM qso WHERE call IN ('K1MIX','K1NIL')").fetchone()==(0,)
                assert db.execute("SELECT state FROM contest_serial_request WHERE request_id='req'").fetchone()==('granted',)
                assert db.execute("SELECT count(*) FROM api_idempotency WHERE key='durable-mixed'").fetchone()==(0,)
                db.execute('DROP TRIGGER durable_api_fault')
                db.execute("CREATE TRIGGER durable_grant_fault BEFORE UPDATE OF state ON contest_serial_request WHEN NEW.state='consumed' BEGIN SELECT RAISE(FAIL,'injected'); END")
            failed=request(body,'durable-mixed'); assert failed[0]==503 and failed[1].get('retrySafe') is True,failed
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                assert db.execute("SELECT count(*) FROM qso WHERE call IN ('K1MIX','K1NIL')").fetchone()==(0,)
                assert db.execute("SELECT state FROM contest_serial_request WHERE request_id='req'").fetchone()==('granted',)
                assert db.execute("SELECT count(*) FROM api_idempotency WHERE key='durable-mixed'").fetchone()==(0,)
                db.execute('DROP TRIGGER durable_grant_fault')
                db.execute("CREATE TRIGGER durable_marker_fault BEFORE INSERT ON api_postcommit_pending BEGIN SELECT RAISE(FAIL,'injected'); END")
            failed=request(body,'durable-mixed'); assert failed[0]==503 and failed[1].get('retrySafe') is True,failed
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                assert db.execute("SELECT count(*) FROM qso WHERE call IN ('K1MIX','K1NIL')").fetchone()==(0,)
                assert db.execute("SELECT state FROM contest_serial_request WHERE request_id='req'").fetchone()==('granted',)
                assert db.execute("SELECT count(*) FROM api_idempotency WHERE key='durable-mixed'").fetchone()==(0,)
                db.execute('DROP TRIGGER durable_marker_fault')
            result=request(body,'durable-mixed'); assert result[0]==201,result
            assert request(body,'durable-mixed')==result
            assert get_grant()=={'available':False}
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                assert db.execute("SELECT call,json_extract(adif_extra,'$.STX') FROM qso WHERE call IN ('K1MIX','K1NIL') ORDER BY id").fetchall()==[('K1MIX','77'),('K1NIL','78')]
                assert db.execute("SELECT state FROM contest_serial_request WHERE request_id='req'").fetchone()==('consumed',)
            print('PASS durable mixed batch: rollback, commit and replay'); sys.exit(0)
        if mixed_crash:
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                db.execute("CREATE TRIGGER mixed_crash_barrier BEFORE INSERT ON qso WHEN NEW.call='K1NIL' BEGIN SELECT sum(x) FROM (WITH RECURSIVE c(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM c WHERE x<100000000) SELECT x FROM c); END")
            body=contact('K1MIX',0).replace(b'<EOR>',b'<STX:2>77<EOR>')+contact('K1NIL',1)
            errors=[]
            def send_interrupted():
                try: request(body,'mixed-crash')
                except (OSError,urllib.error.URLError) as error: errors.append(type(error).__name__)
            sender=threading.Thread(target=send_interrupted,daemon=True); sender.start()
            deadline=time.monotonic()+10; observed=False
            while time.monotonic()<deadline:
                with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                    row=db.execute("SELECT count(*) FROM qso WHERE call='K1MIX'").fetchone()
                    key=db.execute("SELECT status FROM api_idempotency WHERE key='mixed-crash'").fetchone()
                if row==(1,) and key==(0,): observed=True; break
                time.sleep(.02)
            assert observed and proc.poll() is None, 'first QSO and unresolved key were not observed'
            proc.kill(); proc.wait(timeout=10); sender.join(5); assert not sender.is_alive()
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                assert db.execute("SELECT call FROM qso WHERE call IN ('K1MIX','K1NIL') ORDER BY id").fetchall()==[('K1MIX',)]
                assert db.execute("SELECT status FROM api_idempotency WHERE key='mixed-crash'").fetchone()==(0,)
                db.execute('DROP TRIGGER mixed_crash_barrier')
            restart=[app,'--software-renderer','--settings',str(root/'settings'),'--db',str(dbpath),'--port','0','--grab',str(root/'restart.png')]
            proc=subprocess.Popen(restart,env=env,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            deadline=time.monotonic()+15
            while True:
                if proc.poll() is not None: raise RuntimeError('application stopped during restart')
                try:
                    result=request(body,'mixed-crash'); break
                except (OSError,urllib.error.URLError):
                    if time.monotonic()>deadline: raise
                    time.sleep(.1)
            assert result[0]==503 and result[1].get('retrySafe') is False, result
            with closing(sqlite3.connect(dbpath,timeout=3)) as db, db:
                assert db.execute("SELECT call FROM qso WHERE call IN ('K1MIX','K1NIL') ORDER BY id").fetchall()==[('K1MIX',)]
            print('PASS mixed crash: partial QSO and unresolved key survive restart; retry rejected')
            sys.exit(0)
        if udp_supplied:
            client=b'Decodium' if '--udp-decodium' in sys.argv[2:] else b'WSJT-X'
            def send_adif(data):
                packet=struct.pack('>IIII',0xadbccbda,3,12,len(client))+client+struct.pack('>I',len(data))+data
                with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as udp: udp.sendto(packet,('127.0.0.1',udp_port))
            def wait_call(call):
                deadline=time.monotonic()+10
                while time.monotonic()<deadline:
                    with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                        row=db.execute("SELECT json_extract(adif_extra,'$.STX') FROM qso WHERE call=? AND deleted=0",(call,)).fetchone()
                    if row is not None: return row[0]
                    time.sleep(.05)
                raise RuntimeError('UDP QSO was not received: '+call)
            time.sleep(.3)
            send_adif(contact('K1SNT',0).replace(b'<EOR>',b'<STX:2>77<EOR>'))
            assert wait_call('K1SNT')=='77'
            send_adif(contact('K1NXT',1))
            assert wait_call('K1NXT')=='78'
            print('PASS UDP supplied serial from '+client.decode()+': preserved and next counter follows')
            sys.exit(0)
        if exhausted:
            status,response=request(contact('K1OVR',0),'serial-exhausted')
            assert status==409 and response['results'][0]['status']=='error', (status,response)
            assert ('serial unavailable or exhausted' in response['results'][0]['message'] or
                    'Progressivo contest non disponibile o esaurito' in response['results'][0]['message']), response
            with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                assert db.execute('SELECT count(*) FROM qso WHERE deleted=0').fetchone()==(0,)
            print('PASS exhausted shared serial: manual and API QSO not saved')
            sys.exit(0)
        if shared_peer:
            duplicate=(contact('K1DPA',0)+contact('K1DPB',1)).replace(b'<EOR>',b'<STX:2>77<EOR>')
            rejected=request(duplicate,'shared-peer-duplicate'); assert rejected[0]==400, rejected
            with closing(sqlite3.connect(dbpath,timeout=2)) as db:
                assert db.execute("SELECT COUNT(*) FROM qso WHERE call IN ('K1DPA','K1DPB')").fetchone()==(0,)
            distinct=(contact('K1DPA',0).replace(b'<EOR>',b'<STX:1>1<EOR>')+
                      contact('K1DPB',1).replace(b'<EOR>',b'<STX:1>2<EOR>'))
            accepted=request(distinct,'shared-peer-distinct'); assert accepted[0]==201, accepted
            assert [row['status'] for row in accepted[1]['results']]==['logged','logged'], accepted
            assert request(distinct,'shared-peer-distinct')==accepted
            with closing(sqlite3.connect(dbpath,timeout=2)) as db:
                assert db.execute("SELECT COUNT(*) FROM qso WHERE call IN ('K1DPA','K1DPB')").fetchone()==(2,)
            sent=contact('K1SNT',0).replace(b'<EOR>',b'<STX:2>77<EOR>')
            result=request(sent,'shared-peer-supplied'); assert result[0]==201, result
            repeated=contact('K1RPT',2).replace(b'<EOR>',b'<STX:3>077<EOR>')
            conflict=request(repeated,'shared-peer-used-serial'); assert conflict[0]==409, conflict
            assert conflict[1]['results'][0]['status']=='error', conflict
            duplicate_same=request(sent,'shared-peer-duplicate-contact'); assert duplicate_same[0]==409, duplicate_same
            assert duplicate_same[1]['results'][0]['status']=='duplicate', duplicate_same
            with closing(sqlite3.connect(dbpath,timeout=2)) as db:
                assert db.execute("SELECT COUNT(*) FROM qso WHERE call='K1RPT'").fetchone()==(0,)
            deadline=time.monotonic()+10; row=None; seq=0
            with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as udp:
                while time.monotonic()<deadline:
                    seq+=1
                    body={'_v':1,'_net':'FIELD','_from':'z-client','_type':'serialreq','seq':seq,'session':'fixture'}
                    udp.sendto(b'DXLNET '+json.dumps(body,separators=(',',':')).encode(),('127.0.0.1',net_port))
                    time.sleep(.1)
                    with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                        row=db.execute("SELECT serial FROM contest_serial_reservation WHERE requester='z-client' ORDER BY serial LIMIT 1").fetchone()
                    if row: break
            assert row==(78,), row
            print('PASS committed API serial advances local peer authority to 78')
            sys.exit(0)
        if mixed_fault:
            body=contact('K1MIX',0).replace(b'<EOR>',b'<STX:2>77<EOR>')+contact('K1NIL',1)
            with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                db.execute("CREATE TRIGGER mixed_finish_fault BEFORE UPDATE ON api_idempotency BEGIN SELECT RAISE(FAIL,'injected fault'); END")
            result=request(body,'mixed-fault'); assert result[0]==503 and result[1].get('retrySafe') is False, result
            with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                rows=db.execute("SELECT call,json_extract(adif_extra,'$.STX') FROM qso WHERE call IN ('K1MIX','K1NIL') ORDER BY id").fetchall()
                key=db.execute("SELECT status FROM api_idempotency WHERE key='mixed-fault'").fetchone()
            assert rows==[('K1MIX','77'),('K1NIL','78')] and key==(0,), (rows,key)
            retry=request(body,'mixed-fault'); assert retry[0]==503 and retry[1].get('retrySafe') is False, retry
            print('PASS mixed supplied and allocator batch remains explicitly unresolved after failure')
            sys.exit(0)
        if supplied_batch:
            def with_serial(call,seconds,number):
                return contact(call,seconds).replace(b'<EOR>',b'<STX:'+str(len(number)).encode()+b'>'+number+b'<EOR>')
            body=with_serial('K1ONE',0,b'77')+with_serial('K1BAD',1,b'0')+with_serial('K1ONE',2,b'78')+with_serial('K1TWO',3,b'5')
            status,response=request(body,'supplied-batch')
            assert status==201 and [r['status'] for r in response['results']]==['logged','error','duplicate','logged'], (status,response)
            assert request(body,'supplied-batch')==(status,response)
            with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                rows=db.execute("SELECT call,json_extract(adif_extra,'$.STX') FROM qso WHERE call IN ('K1ONE','K1TWO','K1BAD') ORDER BY id").fetchall()
                next_serial=db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()
            assert rows==[('K1ONE','77'),('K1TWO','5')], rows
            assert next_serial==((79,) if shared_serial else (78,)), next_serial
            print('PASS supplied batch: invalid and duplicate do not advance counter; replay is stable')
            sys.exit(0)
        if supplied_fault or postcommit_fault:
            sent=contact('K1FLT',0).replace(b'<EOR>',b'<STX:2>77<EOR>')
            with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                target='INSERT ON api_postcommit_pending' if postcommit_fault else 'UPDATE ON api_idempotency'
                db.execute("CREATE TRIGGER supplied_api_finish_fault BEFORE "+target+" BEGIN SELECT RAISE(FAIL,'injected fault'); END")
            result=request(sent,'supplied-fault')
            assert result[0]==503 and result[1].get('retrySafe') is True, result
            with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                rows=db.execute("SELECT json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1FLT'").fetchall()
                keys=db.execute("SELECT status FROM api_idempotency WHERE key='supplied-fault'").fetchall()
                pending=db.execute("SELECT count(*) FROM api_postcommit_pending WHERE key='supplied-fault'").fetchone()
                serial=db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()
            assert (rows,keys)==([],[]), (rows,keys)
            assert pending==(0,) and serial==(1,), (pending,serial)
            with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                db.execute('DROP TRIGGER supplied_api_finish_fault')
            retry=request(sent,'supplied-fault'); assert retry[0]==201, retry
            assert request(sent,'supplied-fault')==retry
            print('PASS supplied serial '+('postcommit marker' if postcommit_fault else 'finish')+' failure: rolled back and retried')
            sys.exit(0)
        if supplied:
            conflict=contact('K1BAD',0).replace(b'<EOR>',b'<STX:2>77<STX_STRING:2>78<EOR>')
            rejected=request(conflict,'conflicting-serial')
            assert rejected[0]==409 and rejected[1]['results'][0]['status']=='error', rejected
            if not shared_serial:
                for number in (b'0', b'2147483647', b'notnumeric'):
                    invalid=contact('K1INV',0).replace(b'<EOR>',b'<STX:'+str(len(number)).encode()+b'>'+number+b'<EOR>')
                    rejected=request(invalid,None if unkeyed else 'invalid-serial-'+number.decode())
                    assert rejected[0]==409 and rejected[1]['results'][0]['status']=='error', rejected
            sent=contact('K1SNT',0).replace(b'<EOR>',b'<STX:2>77<EOR>')
            if not unkeyed:
                with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                    db.execute("CREATE TRIGGER supplied_serial_fault BEFORE UPDATE ON app_setting WHEN OLD.key='activation.session' BEGIN SELECT RAISE(FAIL,'injected serial fault'); END")
                failed=request(sent,'supplied-serial')
                assert failed[0]==503 and failed[1].get('retrySafe') is True, failed
                with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                    assert db.execute("SELECT count(*) FROM qso WHERE call='K1SNT'").fetchone()==(0,)
                    assert db.execute("SELECT count(*) FROM api_idempotency WHERE key='supplied-serial'").fetchone()==(0,)
                    assert db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()==(1,)
                    db.execute('DROP TRIGGER supplied_serial_fault')
            status,response=request(sent,None if unkeyed else 'supplied-serial')
            assert status==201 and response['results'][0]['status']=='logged', (status,response)
            if not unkeyed: assert request(sent,'supplied-serial')==(status,response)
            after=request(contact('K1NXT',1),'after-supplied')
            assert after[0]==201, after
            with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                rows=db.execute("SELECT call,json_extract(adif_extra,'$.STX') FROM qso WHERE call IN ('K1SNT','K1NXT') ORDER BY id").fetchall()
            assert rows==[('K1SNT','77'),('K1NXT','78')], rows
            print('PASS supplied serial: preserved and next counter follows')
            sys.exit(0)
        if shared_serial:
            with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                db.execute("INSERT INTO qso(uuid,call,band,mode,qso_datetime_on,source,created_at,updated_at,adif_extra) VALUES(?,?,?,?,?,?,?,?,?)",
                           ('foreign-qso','K1ZZZ','20m','CW',now.strftime('%Y-%m-%dT%H:%M:%SZ'),'fixture','2020-01-01T00:00:00Z','2020-01-01T00:00:00Z','{}'))
        invalid=(f'<CALL:5>K1BAD<QSO_DATE:8>{now:%Y%m%d}<TIME_ON:6>{now:%H%M%S}<BAND:3>20m<EOR>'.encode() if shared_serial else b'')
        first=invalid+(contact('K1ZZZ',0) if shared_serial else b'')+contact('K1AAX',0)+contact('K1AAY',1)+contact('K1AAX',2)
        status, response=request(first,'active-batch')
        assert status==201 and len(response['results'])==(5 if shared_serial else 3), (status,response)
        assert [row['status'] for row in response['results']]==(['error','duplicate'] if shared_serial else [])+['logged','logged','duplicate'], response
        with closing(sqlite3.connect(dbpath, timeout=2)) as db, db:
            rows=db.execute("SELECT call,json_extract(adif_extra,'$.STX') FROM qso WHERE call IN ('K1AAX','K1AAY') ORDER BY id").fetchall()
        expected = [('K1AAX','1'),('K1AAY','2')] if serial_enabled else [('K1AAX',None),('K1AAY',None)]
        assert rows==expected, rows
        if not serial_enabled:
            with closing(sqlite3.connect(dbpath, timeout=2)) as db, db:
                active_uuid=db.execute('SELECT uuid FROM activation_run WHERE ended_at IS NULL').fetchone()[0]
                saved=db.execute("SELECT json_extract(adif_extra,'$.APP_DECOLOG_ACTIVATION_UUID') FROM qso WHERE call IN ('K1AAX','K1AAY')").fetchall()
            assert len(saved)==2 and all(row==(active_uuid,) for row in saved), saved
        assert request(first,'active-batch')==(status,response)
        with closing(sqlite3.connect(dbpath, timeout=2)) as db, db:
            db.execute("CREATE TRIGGER active_api_fault BEFORE UPDATE ON api_idempotency BEGIN SELECT RAISE(FAIL,'injected fault'); END")
        status, response=request(contact('K1AAZ',2),'active-fault')
        assert status==503 and response.get('retrySafe') is (not shared_serial), (status,response)
        if shared_serial:
            with closing(sqlite3.connect(dbpath, timeout=2)) as db, db:
                assert db.execute("SELECT json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1AAZ'").fetchone()==('3',)
                assert db.execute("SELECT status FROM api_idempotency WHERE key='active-fault'").fetchone()==(0,)
            assert request(contact('K1AAZ',2),'active-fault')[0]==503
            print('PASS active shared serial: legacy unresolved-fault handling')
            sys.exit(0)
        with closing(sqlite3.connect(dbpath, timeout=2)) as db, db:
            rows=db.execute("SELECT call,json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1AAZ'").fetchall()
            pending=db.execute("SELECT status FROM api_idempotency WHERE key='active-fault'").fetchone()
            serial=db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()
        assert not rows and pending is None, (rows,pending)
        if serial_enabled: assert serial==(3,), serial
        with closing(sqlite3.connect(dbpath, timeout=2)) as db, db:
            db.execute('DROP TRIGGER active_api_fault')
        retry=request(contact('K1AAZ',2),'active-fault')
        assert retry[0]==201 and request(contact('K1AAZ',2),'active-fault')==retry, retry
        with closing(sqlite3.connect(dbpath, timeout=2)) as db, db:
            rows=db.execute("SELECT json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1AAZ'").fetchall()
            serial=db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()
        assert rows==[('3' if serial_enabled else None,)], rows
        if serial_enabled:
            assert serial==(4,), serial
            with closing(sqlite3.connect(dbpath, timeout=2)) as db, db:
                db.execute("CREATE TRIGGER serial_fault BEFORE UPDATE ON app_setting WHEN OLD.key='activation.session' BEGIN SELECT RAISE(FAIL,'injected serial fault'); END")
            status, result=request(contact('K1ABA',3),'serial-fault')
            assert status==503 and result.get('retrySafe') is True, (status,result)
            with closing(sqlite3.connect(dbpath, timeout=2)) as db, db:
                assert db.execute("SELECT count(*) FROM qso WHERE call='K1ABA'").fetchone()[0]==0
                assert db.execute("SELECT count(*) FROM api_idempotency WHERE key='serial-fault'").fetchone()[0]==0
                assert db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()==(4,)
                db.execute('DROP TRIGGER serial_fault')
            assert request(contact('K1ABA',3),'serial-fault')[0]==201
            with closing(sqlite3.connect(dbpath, timeout=2)) as db, db:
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
            with closing(sqlite3.connect(dbpath,timeout=2)) as db, db:
                assert db.execute("SELECT json_extract(adif_extra,'$.STX') FROM qso WHERE call='K1ABB'").fetchone()==('5',)
                assert db.execute("SELECT json_extract(value,'$.nextSerial') FROM app_setting WHERE key='activation.session'").fetchone()==(6,)
        print('PASS active session: rollback, serial state, retry, replay and restart')
    finally:
        proc.terminate()
        try: proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill(); proc.wait(timeout=5)
