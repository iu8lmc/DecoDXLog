#!/usr/bin/env python3
"""Verify an invalid loopback response cannot replace a previously valid DAT."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time

payload = Path(sys.argv[2]).read_bytes()
assert b"=VP0SG" in payload
requests = []
class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args): pass
    def do_GET(self):
        requests.append(self.path)
        body = b"<html>invalid country file</html>"
        self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)

server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
thread = threading.Thread(target=server.serve_forever, daemon=True); thread.start()
try:
    with tempfile.TemporaryDirectory(prefix="decolog-cty-invalid-") as directory:
        root = Path(directory); data = root / "data" / "Decodium" / "DecoDXLog"; data.mkdir(parents=True)
        dat = data / "cty.dat"; dat.write_bytes(payload); old = time.time() - 40 * 86400; os.utime(dat, (old, old))
        env = dict(os.environ, DECODXLOG_DATA_ROOT=str(root / "data"), DECODXLOG_GRAB_MS="9000",
                   DECODXLOG_TEST_CTY_URL=f"http://127.0.0.1:{server.server_port}/cty.dat",
                   QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software")
        args = [str(Path(sys.argv[1]).resolve()), "--software-renderer", "--settings", str(root / "settings"),
                "--db", str(root / "log.sqlite"), "--port", "0", "--grab", str(root / "screen.png")]
        result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=35)
        assert result.returncode == 0, result.stderr
        assert requests, "The stale DAT did not trigger an update"
        assert dat.read_bytes() == payload, "An invalid response replaced the valid DAT"
        print("PASS: invalid update left the existing CTY.DAT untouched")
finally:
    server.shutdown(); server.server_close(); thread.join(timeout=5)
