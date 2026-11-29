#!/usr/bin/env python3
"""Exercise the cloud password review action in an isolated offscreen app."""
import hashlib
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

app = sys.argv[1]
with tempfile.TemporaryDirectory(prefix='decolog-password-review-') as temporary:
    root = Path(temporary)
    settings = root / 'settings' / 'Decodium'
    settings.mkdir(parents=True)
    (settings / 'DecoDXLog.ini').write_text('[cloud]\ncallsign=K1TEST\nauto=manual\n[backup]\nenabled=false\n')
    env = dict(os.environ, QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software',
               DECODXLOG_DATA_ROOT=str(root / 'data'), DECODXLOG_GRAB_MS='1500')
    dbpath = root / 'log.sqlite'
    common = [app, '--software-renderer', '--settings', str(root / 'settings'), '--db', str(dbpath), '--port', '0']
    def run(show, image):
        args = common + (['--show', show] if show else []) + ['--grab', str(root / image)]
        return subprocess.run(args, env=env, capture_output=True, text=True, timeout=25, check=True).stderr
    run('', 'init.png')
    key = 'cloud.passwordImportPending.' + hashlib.sha256(b'K1TEST').hexdigest()
    with sqlite3.connect(dbpath) as db:
        db.execute('INSERT OR REPLACE INTO app_setting(key,value) VALUES(?,?)', (key, '7'))
        db.execute('INSERT OR REPLACE INTO app_setting(key,value) VALUES(?,?)', ('fixture.sentinel', 'unchanged'))
    view = run('cloudpasswordviewprobe', 'view.png')
    assert 'PROBE password review before=true visible=true enabled=true' in view, view
    assert 'PROBE password review after=true visible=true' in view, view
    with sqlite3.connect(dbpath) as db:
        assert db.execute('SELECT value FROM app_setting WHERE key=?', (key,)).fetchone() == ('7',)
    approved = run('cloudpasswordapproveprobe', 'approved.png')
    assert 'PROBE password review before=true visible=true enabled=true' in approved, approved
    assert 'PROBE password review after=false visible=false' in approved, approved
    with sqlite3.connect(dbpath) as db:
        assert db.execute('SELECT value FROM app_setting WHERE key=?', (key,)).fetchone() == ('',)
        assert db.execute("SELECT value FROM app_setting WHERE key='fixture.sentinel'").fetchone() == ('unchanged',)
        assert db.execute('SELECT count(*) FROM qso').fetchone() == (0,)
    print('PASS desktop cloud password review: view preserves checkpoint; explicit action clears it')
