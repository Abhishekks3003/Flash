import hashlib
import os
import argparse
import subprocess
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

exe = Path(__file__).with_name("download.exe").resolve()
parser = argparse.ArgumentParser()
parser.add_argument("--demo", action="store_true", help="Serve a slow file for a manual resume test")
parser.add_argument("--app", type=Path, default=exe.parents[2] / "DownloadManager.exe")
parser.add_argument('--gui', action='store_true', help='Test the desktop Start, Pause and Resume buttons')
args = parser.parse_args()
demo = args.demo
payload = bytes(range(256)) * (65536 if demo else 4096)
etag = '"' + hashlib.sha256(payload).hexdigest() + '"'
requests = []

class Server(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/redirect":
            self.send_response(301)
            self.send_header("Location", "/file")
            self.end_headers()
            return
        start = int(self.headers.get("Range", "bytes=0-")[6:-1])
        requests.append((start, self.headers.get("If-Range")))
        self.send_response(206 if start else 200)
        self.send_header("ETag", etag)
        self.send_header("Content-Length", str(len(payload) - start))
        if start:
            self.send_header("Content-Range", f"bytes {start}-{len(payload)-1}/{len(payload)}")
        self.end_headers()
        for i in range(start, len(payload), 16384):
            try:
                self.wfile.write(payload[i:i+16384])
            except OSError:
                return
            time.sleep(0.0625 if demo else 0.015)

def test_download(command, dest):
    first = subprocess.Popen(command)
    part = Path(str(dest) + ".part")
    try:
        for _ in range(200):
            if part.exists() and part.stat().st_size >= 65536:
                break
            time.sleep(0.025)
        else:
            raise AssertionError("No partial download")
    finally:
        first.kill()
        first.wait()
    saved = part.stat().st_size
    subprocess.run(command, check=True, timeout=15)
    assert requests[-1] == (saved, etag), requests
    assert hashlib.sha256(dest.read_bytes()).digest() == hashlib.sha256(payload).digest()
    print(f"PASS: resumed from {saved} bytes and verified SHA-256")

def test_gui(command, dest):
    import ctypes
    ui = ctypes.windll.user32
    def wait_for(read):
        for _ in range(500):
            result = read()
            if result:
                return result
            time.sleep(0.02)
        raise AssertionError("Timed out waiting for the download window")

    app = subprocess.Popen([args.app.resolve()], env=dict(os.environ, DOWNLOAD_MANAGER_LIBRARY_DIR=str(dest.parent)))
    window = 0
    try:
        def find_window():
            window = ui.FindWindowW("DownloadManagerLibrary", None)
            pid = ctypes.c_ulong()
            ui.GetWindowThreadProcessId(window, ctypes.byref(pid))
            return window if pid.value == app.pid else 0
        window = wait_for(find_window)
        url = ui.FindWindowExW(window, 0, "Edit", None)
        output = ui.FindWindowExW(window, url, "Edit", None)
        ui.SendMessageW(url, 12, 0, command[1])
        ui.SendMessageW(output, 12, 0, str(dest))
        def click(label):
            button = wait_for(lambda: ui.FindWindowExW(window, 0, "Button", label))
            ui.SendMessageW(button, 0xF5, 0, 0)
        click("+ Add URL")
        partial = Path(str(dest) + ".part")
        wait_for(lambda: partial.exists() and partial.stat().st_size >= 65536)
        click("Pause")
        wait_for(lambda: ui.IsWindowEnabled(ui.FindWindowExW(window, 0, "Button", "Resume")))
        saved = partial.stat().st_size
        click("Resume")
        second = dest.with_name("second.bin")
        ui.SendMessageW(url, 12, 0, command[1])
        ui.SendMessageW(output, 12, 0, str(second))
        click("+ Add URL")
        wait_for(dest.exists)
        wait_for(second.exists)
        assert second.read_bytes() == payload
        assert (saved, etag) in requests
        assert dest.read_bytes() == payload
        print("PASS: GUI Start, Pause, Resume and file integrity")
    finally:
        if window:
            ui.PostMessageW(window, 16, 0, 0)
        try:
            app.wait(timeout=3)
        except subprocess.TimeoutExpired:
            app.kill()
            app.wait()
if demo:
    with ThreadingHTTPServer(("127.0.0.1", 0), Server) as server:
        print("Run this command in a second CMD in the project folder:", flush=True)
        print(f'.\\AppFiles\\Tests\\download.exe "http://127.0.0.1:{server.server_port}/file" "resume-demo.bin"', flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
    raise SystemExit
with ThreadingHTTPServer(("127.0.0.1", 0), Server) as server, tempfile.TemporaryDirectory() as directory:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    dest = Path(directory) / "result.bin"
    command = [exe, f"http://127.0.0.1:{server.server_port}/redirect", dest]
    try:
        if args.gui:
            test_gui(command, dest)
        else:
            test_download(command, dest)
    finally:
        server.shutdown()




