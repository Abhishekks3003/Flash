"""Run with the compiled transfer_probe.cpp path. Uses loopback only."""
import hashlib, re, subprocess, sys, tempfile, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

exe=Path(sys.argv[1]).resolve()
data=hashlib.shake_256(b'Flash range probe').digest(32<<20)
lock=threading.Lock()
active=peak=0
seen=[]
class Handler(BaseHTTPRequestHandler):
    def log_message(self,*args): pass
    def do_GET(self):
        global active,peak
        r=self.headers.get('Range','')
        with lock:
            first_range = r and not any(p==self.path and v for p,v,_ in seen)
            seen.append((self.path,r,self.headers.get('If-Range')))
        if self.path=='/limited' and sum(p==self.path for p,_,_ in seen)==1:
            self.send_response(429)
            self.send_header('Retry-After','1')
            self.end_headers()
            return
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
        size=262144 if self.path.startswith('/item') or self.path=='/limited' else len(data)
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
            # Stall only the first bounded range. Healthy peers should take
            # its tail before the reorder buffer fills, then reopen the prefix.
            if self.path in ('/slow','/gap') and first_range:
                time.sleep(4.5)
            for pos in range(start,end+1,65536):
                self.wfile.write(data[pos:min(pos+65536,end+1)])
                if size==len(data) and self.path!='/fast':time.sleep(.026)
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
        start=time.monotonic()
        check('limited',base+'/limited',262144)
        assert time.monotonic()-start>=1
        print('PASS Retry-After on 429',flush=True)
        check('fast',base+'/fast',len(data))
        print('Fast GET requests',sum(p=='/fast' for p,_,_ in seen),flush=True)
        check('large',base+'/large',len(data))
        print('32 MiB SHA-256 OK, peak simultaneous range responses',peak,flush=True)
        assert 4<=peak<=16
        check('slow',base+'/slow',len(data))
        ranges=[tuple(map(int,r[6:].split('-'))) for path,r,tag in seen
                if path=='/slow' and r and tag=='"stable"']
        print("slow ranges",ranges[:10],flush=True)
        first,last=ranges[0]
        cut=next(a for a,b in ranges if first<a<last and b==last)
        assert any(first<=a<cut and b==cut-1 for a,b in ranges),ranges
        print('PASS slow worker suffix reassignment, validated prefix recovery and SHA-256',flush=True)
        gap=Path(root)/'gap'
        subprocess.run([exe,'pause-gap',base+'/gap',gap],check=True,timeout=20)
        prefix=Path(str(gap)+'.part').stat().st_size
        old=len(seen)
        check('gap',base+'/gap',len(data))
        assert seen[old]==('/gap',f'bytes={prefix}-','"stable"')
        assert not Path(str(gap)+'.part.state').exists()
        print('PASS saved out-of-order ranges, resume and SHA-256',flush=True)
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
