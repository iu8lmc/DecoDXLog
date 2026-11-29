#!/usr/bin/env python3
"""Run the campaign sync fixture against an isolated loopback Cloud server."""
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
from urllib.request import urlopen

root = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix="decolog-cloud-campaign-") as temporary:
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    url = f"http://127.0.0.1:{port}"
    env = dict(os.environ, PYTHONPATH=str(root / "server"), DECOLOG_APPROVAL="0",
               DECOLOG_DATABASE_URL="sqlite:///" + str(Path(temporary) / "server.sqlite"))
    server = subprocess.Popen([sys.executable, "-m", "uvicorn", "decolog_cloud.main:app",
                               "--host", "127.0.0.1", "--port", str(port), "--log-level", "warning"],
                              cwd=root, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        for _ in range(100):
            if server.poll() is not None:
                raise RuntimeError("Local server exited: " + server.stdout.read().decode(errors="replace"))
            try:
                with urlopen(url + "/v1/health", timeout=0.25) as response:
                    if response.status == 200:
                        break
            except OSError:
                time.sleep(0.1)
        else:
            raise RuntimeError("Local server did not become ready")
        test_env = dict(env, DECOLOG_TEST_CLOUD_URL=url, XDG_CONFIG_HOME=str(Path(temporary) / "config"))
        subprocess.run([sys.argv[1], "campaignSyncAgainstLocalCloudServer"], env=test_env, cwd=root, check=True, timeout=90)
    finally:
        server.terminate()
        try:
            server.wait(timeout=5)
        except subprocess.TimeoutExpired:
            server.kill()
            server.wait()
