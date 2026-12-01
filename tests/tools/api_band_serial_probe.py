#!/usr/bin/env python3
"""Exercise a band-scoped durable grant through the running local API."""
import json, os, pathlib, socket, sqlite3, struct, subprocess, sys, tempfile, time
import urllib.error, urllib.request

with tempfile.TemporaryDirectory(prefix="decolog-band-api-") as temp:
    root = pathlib.Path(temp)
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0)); port = sock.getsockname()[1]
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1",0)); udp_port=sock.getsockname()[1]
    settings = root / "settings" / "Decodium"; settings.mkdir(parents=True)
    token = "0123456789abcdef0123456789abcdef"
    (settings / "DecoDXLog.ini").write_text(f"[api]\nport={port}\ntoken={token}\n[backup]\nenabled=false\n[net]\nenabled=false\nid=client\n")
    env = os.environ.copy(); env.update(QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", DECODXLOG_TEST_SILENT="1", DECODXLOG_DATA_ROOT=str(root / "data"), DECODXLOG_GRAB_MS="30000")
    dbpath = root / "log.sqlite"
    logpath=root / "app.log"; log=logpath.open("wb")
    proc = subprocess.Popen([sys.argv[1], "--software-renderer", "--settings", str(root / "settings"), "--db", str(dbpath), "--port", str(udp_port), "--show", "apibandserialprobe", "--grab", str(root / "screen.png")], env=env, stdout=log, stderr=subprocess.STDOUT)
    def api(path, body=None, key=None):
        headers = {"X-DecoDXLog-Token": token, "X-App": "fixture"}
        if body is not None: headers.update({"Content-Type":"application/json", "Idempotency-Key":key})
        req = urllib.request.Request(f"http://127.0.0.1:{port}" + path, data=body, headers=headers)
        try:
            with urllib.request.urlopen(req,timeout=3) as response: return response.status, json.load(response)
        except urllib.error.HTTPError as error: return error.code, json.load(error)
    try:
        deadline = time.monotonic()+20
        while True:
            if proc.poll() is not None: raise RuntimeError("application stopped")
            try:
                with sqlite3.connect(dbpath,timeout=1) as db:
                    row=db.execute("SELECT uuid FROM activation_run WHERE ended_at IS NULL").fetchone()
                    bound=row and db.execute("SELECT value FROM app_setting WHERE key=?", ("contest.bandSerialEvent."+row[0],)).fetchone()
                    if bound:
                        # Deliberately restore legacy mode for the A/B fixture; production
                        # event changes are guarded by the application.
                        db.execute("DELETE FROM app_setting WHERE key=?", ("contest.bandSerialEvent."+row[0],))
                if bound: break
            except sqlite3.Error: pass
            if time.monotonic()>deadline: raise RuntimeError("session did not start")
            time.sleep(.1)
        def send_udp(call,serial):
            data=f"<CALL:{len(call)}>{call}<QSO_DATE:8>20261201<TIME_ON:6>115900<BAND:3>40m<MODE:2>CW<STX:1>{serial}<EOR>".encode()
            client=b"WSJT-X"; packet=struct.pack('>IIII',0xadbccbda,3,12,len(client))+client+struct.pack('>I',len(data))+data
            with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as udp: udp.sendto(packet,('127.0.0.1',udp_port))
        time.sleep(.4); send_udp("K1OLD",3); deadline=time.monotonic()+5
        while True:
            with sqlite3.connect(dbpath,timeout=3) as db:
                if db.execute("SELECT count(*) FROM qso WHERE call='K1OLD'").fetchone()==(1,): break
            if time.monotonic()>deadline: raise RuntimeError("legacy UDP QSO was not received")
            time.sleep(.05)
        scope="band-v1:event:20m"
        with sqlite3.connect(dbpath,timeout=3) as db:
            db.execute("INSERT INTO app_setting(key,value) VALUES(?,?)",("contest.bandSerialEvent."+row[0],"event"))
            db.execute("INSERT INTO contest_serial_request(scope,requester,request_id,authority,minimum,serial,state,created_at,updated_at) VALUES(?,?,?,?,1,1,'granted','2026','2026')",(scope,"client","req","authority"))
            db.execute("INSERT INTO contest_serial_activation(scope,requester,request_id,activation_session) VALUES(?,?,?,?)",(scope,"client","req",row[0]))
        send_udp("K1UDP",4); deadline=time.monotonic()+5
        while True:
            lines=logpath.read_text(errors="replace").splitlines()
            incoming=[line.split("PROBE band incoming ",1)[1] for line in lines if "PROBE band incoming " in line]
            if any(json.loads(line).get("call")=="K1UDP" and json.loads(line).get("status")=="error" for line in incoming): break
            if time.monotonic()>deadline: raise RuntimeError("rejected UDP QSO was not reported")
            time.sleep(.05)
        with sqlite3.connect(dbpath,timeout=3) as db:
            assert db.execute("SELECT count(*) FROM qso WHERE call='K1UDP'").fetchone()==(0,)
        deadline=time.monotonic()+5
        while True:
            try:
                status, result=api("/api/v1/contest/serial-grant")
                if result.get("available"): break
            except (OSError,ValueError): pass
            if time.monotonic()>deadline: raise RuntimeError("grant unavailable")
            time.sleep(.1)
        grant=result["grant"]; assert grant["band"]=="20m" and grant["bandEvent"]=="event",grant
        supplied=json.dumps({"adif":"<CALL:7>K1BYPAS<QSO_DATE:8>20261201<TIME_ON:6>115900<BAND:3>40m<MODE:2>CW<STX:1>1<EOR>"}).encode()
        bypass=api("/api/v1/qso",supplied,"supplied-without-grant")
        assert bypass[0]!=201,bypass
        with sqlite3.connect(dbpath,timeout=3) as db:
            assert db.execute("SELECT count(*) FROM qso WHERE call='K1BYPAS'").fetchone()==(0,)
        def body(call,band):
            adif=f"<CALL:{len(call)}>{call}<QSO_DATE:8>20261201<TIME_ON:6>120000<BAND:3>{band}<MODE:2>CW<EOR>"
            return json.dumps({"adif":adif,"serialGrant":grant}).encode()
        mixed=json.dumps({"adif":"<CALL:5>K1ONE<QSO_DATE:8>20261201<TIME_ON:6>115900<BAND:3>40m<MODE:2>CW<STX:1>2<EOR><CALL:5>K1TWO<QSO_DATE:8>20261201<TIME_ON:6>120000<BAND:3>20m<MODE:2>CW<EOR>","serialGrant":grant}).encode()
        assert api("/api/v1/qso",mixed,"mixed")[0]==400
        wrong=api("/api/v1/qso",body("K1WRONG","40m"),"wrong")
        assert wrong[0]!=201,wrong
        with sqlite3.connect(dbpath,timeout=3) as db:
            assert db.execute("SELECT state FROM contest_serial_request WHERE request_id='req'").fetchone()==("granted",)
        payload=body("K1RIGHT","20m")
        with sqlite3.connect(dbpath,timeout=3) as db:
            db.execute("CREATE TRIGGER band_api_fault BEFORE UPDATE ON api_idempotency BEGIN SELECT RAISE(FAIL,'injected'); END")
        failed=api("/api/v1/qso",payload,"right"); assert failed[0]==503 and failed[1].get("retrySafe") is True,failed
        with sqlite3.connect(dbpath,timeout=3) as db:
            assert db.execute("SELECT count(*) FROM qso WHERE call='K1RIGHT'").fetchone()==(0,)
            assert db.execute("SELECT state FROM contest_serial_request WHERE request_id='req'").fetchone()==("granted",)
            assert db.execute("SELECT count(*) FROM api_idempotency WHERE key='right'").fetchone()==(0,)
            db.execute("DROP TRIGGER band_api_fault")
        first=api("/api/v1/qso",payload,"right"); assert first[0]==201,first
        assert api("/api/v1/qso",payload,"right")==first
        with sqlite3.connect(dbpath,timeout=3) as db:
            assert db.execute("SELECT call FROM qso WHERE call IN ('K1RIGHT','K1WRONG')").fetchall()==[("K1RIGHT",)]
            assert db.execute("SELECT state FROM contest_serial_request WHERE request_id='req'").fetchone()==("consumed",)
    finally:
        proc.terminate(); proc.wait(timeout=10); log.close()
