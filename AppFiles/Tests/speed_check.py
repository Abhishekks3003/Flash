"""Compare the real Flash engine in Single and Auto modes on the same fixture.
Run check.ps1 -Benchmark. No desktop, user history, or external server needed.
"""
import hashlib
import re
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

exe = Path(sys.argv[1]).resolve()
payload = hashlib.shake_256(b'Flash speed comparison').digest(64 << 20)

class Server(ThreadingHTTPServer):
    request_queue_size = 64

class Source(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def handle(self):
        try:
            super().handle()
        except (ConnectionResetError, ConnectionAbortedError, BrokenPipeError):
            # WinINet closes a keep-alive socket when a probe process exits.
            return

    def log_message(self, *args):
        pass

    def do_GET(self):
        size, latency, delay = map(int, self.path[1:].split('/'))
        size <<= 20
        bounds = self.headers.get('Range')
        start, end = 0, size-1
        if bounds:
            first, last = re.fullmatch(r'bytes=(\d+)-(\d*)', bounds).groups()
            start, end = int(first), int(last or end)
        time.sleep(latency/1000)
        self.send_response(206 if bounds else 200)
        if bounds:
            self.send_header('Content-Range', f'bytes {start}-{end}/{size}')
        self.send_header('Content-Length', str(end+1-start))
        self.send_header('ETag', '"speed-v1"')
        self.send_header('Accept-Ranges', 'bytes')
        self.end_headers()
        try:
            for at in range(start, end+1, 65536):
                self.wfile.write(memoryview(payload)[at:min(at+65536,end+1)])
                if delay:
                    time.sleep(delay/1000)
        except OSError:
            pass  # A reassigned response is closed early.

with tempfile.TemporaryDirectory() as temp, Server(('127.0.0.1',0), Source) as server:
    threading.Thread(target=server.serve_forever,daemon=True).start()
    try:
        for size, latency, delay in [(16,70,0), (64,50,0), (32,5,8)]:
            url=f'http://127.0.0.1:{server.server_port}/{size}/{latency}/{delay}'
            expected=hashlib.sha256(payload[:size<<20]).digest()
            results={'single':[], 'auto':[]}
            for i in range(3):
                for mode in (list(results) if i%2==0 else reversed(results)):
                    path=Path(temp)/f'{size}-{i}-{mode}.bin'
                    log=subprocess.check_output([exe,mode,url,path],text=True,timeout=60)
                    assert hashlib.sha256(path.read_bytes()).digest()==expected
                    path.unlink()
                    results[mode].append(dict(re.findall(r'(\w+)=(\d+)',log)))
            for mode,rows in results.items():
                ms=statistics.median(int(r['elapsed_ms']) for r in rows)
                counts=[int(r['requests']) for r in rows]
                print(f'{size} MiB, latency {latency} ms, delay per 64 KiB {delay} ms, '
                      f'{mode}: median {ms} ms ({1000*size/ms:.2f} MiB/s), requests {counts}, SHA-256 OK',flush=True)
    finally:
        server.shutdown()
