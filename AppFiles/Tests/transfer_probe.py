"""Run with the compiled transfer_probe.cpp path. Uses loopback only."""
import hashlib, re, subprocess, sys, tempfile, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

exe=Path(sys.argv[1]).resolve()
data=bytes(range(256))*(32*4096)
lock=threading.Lock()
active=peak=0
seen=[]
class Handler(BaseHTTPRequestHandler):
    def log_message(self,*args): pass
    def do_GET(self):
        global active,peak
        r=self.headers.get('Range','')
        with lock: seen.append((self.path,r,self.headers.get('If-Range')))
        if self.path=='/item.mp4?token=old':
            self.send_error(403)
            return
        if self.path=='/page':
            base=f'http://127.0.0.1:{self.server.server_port}'
            body=f'<a href="{base}/ad.mp4"></a><a href="{base}/item.mp4?token=new"></a>'.encode()
            self.send_response(200)
            self.send_header('Content-Type','text/html')
            self.send_header('Content-Length',str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        size=262144 if self.path.startswith('/item') else len(data)
        start,end=0,size-1
        if r:
            a,b=re.fullmatch(r'bytes=(\d+)-(\d*)',r).groups()
            start,end=int(a),int(b or end)
        self.send_response(206 if r else 200)
        if r:self.send_header('Content-Range',f'bytes {start}-{end}/{size}')
        self.send_header('Content-Length',str(end-start+1))
        self.send_header('ETag','"stable"')
        self.send_header('Accept-Ranges','bytes')
        self.end_headers()
        if self.path=='/large' and r:
            with lock:
                active+=1
                peak=max(active,peak)
        try:
            for pos in range(start,end+1,65536):
                self.wfile.write(data[pos:min(pos+65536,end+1)])
                if size==len(data):time.sleep(.026)
        except OSError: pass
        finally:
            if self.path=='/large' and r:
                with lock:active-=1

with tempfile.TemporaryDirectory() as root,ThreadingHTTPServer(('127.0.0.1',0),Handler) as server:
    threading.Thread(target=server.serve_forever,daemon=True).start()
    base=f'http://127.0.0.1:{server.server_port}'
    try:
        def check(mode,url,size):
            dest=Path(root)/mode
            subprocess.run([exe,mode,url,dest],check=True,timeout=50)
            assert hashlib.sha256(dest.read_bytes()).digest()==hashlib.sha256(data[:size]).digest()
        check('refresh',base,262144)
        assert [x[0] for x in seen]==['/item.mp4?token=old','/page','/item.mp4?token=new'],seen
        print('PASS 403 -> page discovery -> new link, unrelated ad excluded, SHA-256',flush=True)
        check('large',base+'/large',len(data))
        print('32 MiB SHA-256 OK, peak simultaneous range responses',peak,flush=True)
        assert 4<=peak<=16
        dest=Path(root)/'restart'
        child=subprocess.Popen([exe,'restart',base+'/restart',dest])
        part=Path(str(dest)+'.part')
        try:
            for _ in range(400):
                if part.exists() and part.stat().st_size>=1048576:break
                time.sleep(.01)
            else:raise AssertionError('No checkpoint')
        finally:
            child.kill()
            child.wait()
        saved=part.stat().st_size
        pos=len(seen)
        check('restart',base+'/restart',len(data))
        assert ('/restart',f'bytes={saved}-','"stable"') in seen[pos:]
        print('PASS process restart at',saved,'bytes, If-Range + SHA-256')
    finally:server.shutdown()
