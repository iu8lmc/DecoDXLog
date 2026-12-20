#!/usr/bin/env python3
"""Exercise network proposal application and restart using isolated app data."""
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

app = str(Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory(prefix="decolog-network-review-") as temporary:
    base = Path(temporary)

    def fixture(name):
        root = base / name
        settings = root / "settings" / "Decodium"
        settings.mkdir(parents=True)
        (root / ".decodxlog-bulk-test").write_text("synthetic-test-only\n")
        (settings / "DecoDXLog.ini").write_text(
            "[udp]\nport=0\nimportedPort=42347\n"
            "importedMulticastGroup=239.1.1.1\nimportedForward=127.0.0.1:42348\n"
            "[n1mm]\nport=0\nimportedPort=42349\n[api]\nport=0\nimportedPort=42350\n"
            "[backup]\nenabled=false\n")
        db = root / "log.sqlite"
        sqlite3.connect(db).close()
        return root, db

    def run(root, db, probe):
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software",
                   DECODXLOG_TEST_SILENT="1", DECODXLOG_BULK_TEST_MODE="1",
                   DECODXLOG_DATA_ROOT=str(root), DECODXLOG_GRAB_MS="1500")
        args = [app, "--software-renderer", "--settings", str(root / "settings"),
                "--db", str(db), "--show", probe, "--grab", str(root / (probe + ".png"))]
        result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=40, check=True)
        return result.stdout + result.stderr

    root, db = fixture("all")
    output = run(root, db, "settingsnetworkapplyprobe")
    assert "PROBE apply network ok=true old=false udp=42347 n1mm=42349 api=42350 pending=0,false,false" in output, output
    output = run(root, db, "settingsnetworkrestartprobe")
    assert "udp=42347 group=239.1.1.1 forward=127.0.0.1:42348 n1mm=42349 api=42350 pending=0,-1,-1" in output, output

    root, db = fixture("partial")
    output = run(root, db, "settingsnetworkpartialprobe")
    assert "PROBE partial network ok=true udp=42347 n1mm=42349 api=0 pending=0,false,42350" in output, output
    output = run(root, db, "settingsnetworkrestartprobe")
    assert "udp=42347 group=239.1.1.1 forward=127.0.0.1:42348 n1mm=42349 api=0 pending=0,-1,42350" in output, output

    # POSIX directory permissions make QSettings' atomic replacement fail.
    # Windows ACLs have different semantics; do not report this case as tested
    # there, or when the current user can bypass permissions.
    readonly_checked = False
    if os.name == "posix":
        root, db = fixture("readonly")
        folder = root / "settings" / "Decodium"
        ini = folder / "DecoDXLog.ini"
        try:
            ini.chmod(0o400)
            folder.chmod(0o500)
            if not os.access(folder, os.W_OK):
                output = run(root, db, "settingsnetworkapplyprobe")
                assert ("PROBE apply network ok=false old=true udp=0 n1mm=0 api=0 "
                        "pending=3,true,true error=Could not save network settings") in output, output
                folder.chmod(0o700)
                ini.chmod(0o600)
                output = run(root, db, "settingsnetworkapplyprobe")
                assert ("PROBE apply network ok=true old=false udp=42347 n1mm=42349 api=42350 "
                        "pending=0,false,false") in output, output
                output = run(root, db, "settingsnetworkrestartprobe")
                assert "udp=42347 group=239.1.1.1 forward=127.0.0.1:42348 n1mm=42349 api=42350 pending=0,-1,-1" in output, output
                readonly_checked = True
        finally:
            folder.chmod(0o700)
            ini.chmod(0o600)
    print("PASS network settings: full and partial review persist across restart")
    print("PASS write failure and retry" if readonly_checked else "SKIP write failure: POSIX permissions unavailable")
