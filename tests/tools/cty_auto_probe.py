#!/usr/bin/env python3
"""Optional online startup check using a completely isolated app data directory."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory(prefix="decolog-cty-auto-") as directory:
    root = Path(directory)
    env = dict(os.environ, DECODXLOG_DATA_ROOT=str(root / "data"), DECODXLOG_GRAB_MS="12000",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software")
    app = Path(sys.argv[1]).resolve()
    args = [str(app), "--software-renderer", "--settings", str(root / "settings"),
            "--db", str(root / "log.sqlite"), "--port", "0", "--grab", str(root / "screen.png")]
    result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=40)
    dat = root / "data" / "Decodium" / "DecoDXLog" / "cty.dat"
    assert result.returncode == 0, result.stderr
    assert dat.exists() and dat.stat().st_size > 20000, "Automatic CTY.DAT download did not complete"
    assert b"=VP0SG" in dat.read_bytes(), "Downloaded CTY.DAT did not contain the expected current exception"
    print("PASS: isolated application downloaded official CTY.DAT automatically")
