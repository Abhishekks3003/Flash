"""Exercise the extracted Flash ZIP with only Windows on PATH. No user settings."""
from pathlib import Path
from functools import partial
import http.server
import os
import subprocess
import threading
import tempfile
import zipfile
import hashlib
import struct
import json

app = Path(__file__).resolve().parents[1]
archive = app / "Releases/Flash-Windows-x64.zip"
with archive.open("rb") as stream:
    assert hashlib.file_digest(stream, "sha256").hexdigest() == archive.with_suffix(".zip.sha256").read_text().split()[0]
with tempfile.TemporaryDirectory(prefix="Flash Test ") as name:
    temp = Path(name)
    root = temp / "Flash"
    with zipfile.ZipFile(archive) as z:
        assert not any(p.endswith((".cpp", ".h", ".dat", ".ini", ".part")) for p in z.namelist())
        z.extractall(temp)
    probe = root / "portable-check.exe"
    subprocess.run(["g++", "-std=gnu++14", "-O1", "-DDOWNLOAD_GUI", app / "Source/download.cpp",
                    app / "Tests/engine_check.cpp", "-o", probe, "-lgdi32", "-lwininet", "-lcomctl32",
                    "-lcomdlg32", "-lole32", "-loleaut32", "-static"], check=True)
    env = dict(os.environ, PATH=os.environ["SystemRoot"] + r"\System32",
               DOWNLOAD_MANAGER_LIBRARY_DIR=name, NO_PROXY="127.0.0.1")
    def run(*cmd, data=None):
        return subprocess.run(cmd, check=True, timeout=60, env=env, cwd=temp, input=data, stdout=subprocess.PIPE).stdout

    bridge = root / "AppFiles/Browser/VideoBridge.exe"
    request = b'{"hex":"494e56414c4944"}'
    reply = run(bridge, data=struct.pack("<I", len(request)) + request)
    assert len(reply) == 4 + struct.unpack("<I", reply[:4])[0] and json.loads(reply[4:]) == {"ok": False}
    tools = root / "AppFiles/tools"
    print(run(tools / "node.exe", "--version").decode().strip(), flush=True)
    run(tools / "ffmpeg.exe", "-v", "error", "-f", "lavfi", "-i", "color=s=160x90:d=1",
        "-c:v", "mpeg4", "sample.mp4")
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0),
            partial(http.server.SimpleHTTPRequestHandler, directory=temp)) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            url = f"http://127.0.0.1:{server.server_port}/sample.mp4"
            run(probe, "file", url, temp / "direct.mp4")
            assert (temp / "direct.mp4").read_bytes() == (temp / "sample.mp4").read_bytes()
            run(probe, "portable", url, temp / "video.mp4")
        finally:
            server.shutdown()
    print("PASS ZIP, bridge response, direct transfer, local video extraction, download and resolution")
