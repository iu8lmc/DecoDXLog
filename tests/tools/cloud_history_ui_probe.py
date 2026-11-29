#!/usr/bin/env python3
"""Exercise paged, read-only Cloud QSO history with an isolated local server."""
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

app = sys.argv[1]
requests = []
class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args): pass
    def reply(self, value):
        data = json.dumps(value).encode()
        self.send_response(200); self.send_header('Content-Type', 'application/json'); self.send_header('Content-Length', str(len(data))); self.end_headers(); self.wfile.write(data)
    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers.get('Content-Length', '0'))) or b'{}')
        if self.path == '/v1/auth/token': return self.reply({'token':'fixture-token','callsign':'K1TEST'})
        if self.path == '/v1/sync/push':
            qsos = [{'uuid':x['uuid'],'revision':x['revision'],'status':'applied'} for x in body.get('qsos', [])]
            docs = [{'kind':x['kind'],'key':x['key'],'revision':x['revision'],'status':'applied'} for x in body.get('docs', [])]
            return self.reply({'results':qsos,'docResults':docs,'cursor':0})
        self.reply({})
    def do_GET(self):
        url = urlsplit(self.path); requests.append(self.path)
        if url.path == '/v1/sync/pull': return self.reply({'qsos':[],'docs':[],'cursor':0,'more':False})
        if url.path == '/v1/sync/status': return self.reply({'callsign':'K1TEST','qsos':0,'deleted':0,'cursor':0})
        if url.path.startswith('/v1/sync/history/'):
            uuid = url.path.rsplit('/',1)[-1]; after = int(parse_qs(url.query).get('afterId',['0'])[0])
            if after == 0:
                fields={'CALL':'K1HIST','COMMENT':"<img src='http://127.0.0.1:%d/trap'>" % self.server.server_port + 'x'*6000}
                row={'id':1,'revision':1,'recordedAt':'2026-01-01T12:00:00Z','deleted':False,'fields':fields,'metadata':{'device':'fixture'}}
                return self.reply({'uuid':uuid,'history':[row],'more':True,'nextAfterId':1})
            row={'id':2,'revision':2,'recordedAt':'2026-01-02T12:00:00Z','deleted':None,'fields':{'CALL':'K1HIST','NAME':'legacy'},'metadata':None}
            return self.reply({'uuid':uuid,'history':[row],'more':False,'nextAfterId':2})
        self.reply({})

server = ThreadingHTTPServer(('127.0.0.1',0),Handler)
thread = threading.Thread(target=server.serve_forever,daemon=True); thread.start()
try:
    with tempfile.TemporaryDirectory(prefix='decolog-cloud-history-ui-') as temporary:
        root=Path(temporary); settings=root/'settings'/'Decodium'; settings.mkdir(parents=True)
        (settings/'DecoDXLog.ini').write_text('[cloud]\nauto=manual\n[backup]\nenabled=false\n')
        adi=root/'fixture.adi'; adi.write_text('<ADIF_VER:5>3.1.4<EOH>\n<CALL:6>K1HIST<QSO_DATE:8>20260101<TIME_ON:6>120000<BAND:3>20m<MODE:2>CW<EOR>\n')
        env=dict(os.environ,QT_QPA_PLATFORM='offscreen',QT_QUICK_BACKEND='software',DECODXLOG_DATA_ROOT=str(root/'data'),DECODXLOG_GRAB_MS='2300')
        db=root/'log.sqlite'; base=[app,'--software-renderer','--settings',str(root/'settings'),'--db',str(db),'--port','0','--cloud',f'http://127.0.0.1:{server.server_port}']
        subprocess.run(base+['--import',str(adi),'--grab',str(root/'init.png')],env=env,capture_output=True,text=True,timeout=25,check=True)
        with sqlite3.connect(db) as connection:
            assert connection.execute('select count(*) from qso where deleted=0').fetchone()==(1,)
            before=connection.execute('select uuid,revision,deleted from qso').fetchone()
        env['DECODXLOG_GRAB_MS']='5500'
        result=subprocess.run(base+['--show','cloudhistoryuiprobe','--grab',str(root/'history.png')],env=env,capture_output=True,text=True,timeout=25,check=True)
        stderr=result.stderr
        assert 'PROBE cloud history open enabled=true' in stderr, stderr
        assert 'PROBE cloud history first rows=1 more=true visible=true plain=true truncated=true' in stderr, stderr
        assert 'PROBE cloud history second rows=1 page=1 legacy=true previous=true' in stderr, stderr
        assert 'PROBE cloud history returned rows=1 page=0 plain=true more=true' in stderr, stderr
        assert any('afterId=1' in path for path in requests), requests
        assert sum('afterId=0' in path for path in requests) >= 2, requests
        assert not any('/trap' in path for path in requests), requests
        with sqlite3.connect(db) as connection:
            assert connection.execute('select uuid,revision,deleted from qso').fetchone()==before
        if len(sys.argv)>2:
            import shutil
            captures=list(root.glob('history-*.png'))
            assert captures
            shutil.copy(captures[-1],sys.argv[2])
        print('PASS local desktop cloud history: paged, read-only, legacy and plain-text rendering')
finally:
    server.shutdown(); server.server_close(); thread.join(timeout=5)
